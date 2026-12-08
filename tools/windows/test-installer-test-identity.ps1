<#
.SYNOPSIS
    Check the boundaries of the disposable installed-preview test identity.

.DESCRIPTION
    The -TestIdentity option (build-launcher.ps1, build-installer-preview.ps1,
    installer\sightline.iss, launcher SL_TEST_IDENTITY) must give an installed
    test copy identities of its own, and must never reach a release, a signed
    build or a portable build. This test checks, without building or
    installing anything:
      1. both scripts refuse a malformed identity, and every pairing with
         -Release, signing inputs, a missing -PreviewIsolated or -Portable,
         before anything is built;
      2. the launcher source refuses SL_TEST_IDENTITY outside the isolated
         installed preview, resolves the test data folder and registry key
         with it, and the four ordinary variants contain no test identity;
      3. the installer script refuses the identity when signed, when not a
         preview, or when not 8 characters; with it, every identity value is
         the test one and no desktop shortcut or task remains; without it, the
         production and preview scripts contain no test identity.
    Scratch lives in build\installer-test-identity-check\<guid> and is
    removed when the test passes.
#>
[CmdletBinding()]
param(
    [string]$InnoCompiler = 'C:\Program Files (x86)\Inno Setup 6\ISCC.exe',
    [string]$Msys2Root = 'C:\msys64'
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$base = [IO.Path]::GetFullPath((Join-Path $repo 'build\installer-test-identity-check'))
$scratch = Join-Path $base ([guid]::NewGuid().ToString('N'))
if (-not $scratch.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Scratch escaped its root.' }
New-Item -ItemType Directory -Force -Path $scratch | Out-Null
$failures = New-Object System.Collections.Generic.List[string]
$checks = 0
function Check([bool]$ok, [string]$what) {
    $script:checks++
    if ($ok) { Write-Output "  ok    $what" } else { Write-Output "  FAIL  $what"; $script:failures.Add($what) }
}
$id = '0123abcd'
$shell = "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe"

# ---- 1. script refusals (child processes; each must fail before any build)
function Refused([string]$scriptName, [string[]]$arguments, [string]$expect) {
    $log = Join-Path $scratch ('refusal-' + [guid]::NewGuid().ToString('N') + '.txt')
    $all = @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $PSScriptRoot $scriptName)) + $arguments
    $p = Start-Process -FilePath $shell -ArgumentList $all -NoNewWindow -Wait -PassThru `
        -RedirectStandardOutput $log -RedirectStandardError ($log + '.err')
    $text = (Get-Content -LiteralPath $log -Raw) + (Get-Content -LiteralPath ($log + '.err') -Raw)
    return ($p.ExitCode -ne 0) -and $text.Contains($expect)
}
Write-Output '1. script refusals'
$fake = Join-Path $scratch 'no-such-package'
$common = @('-PackageDir', $fake, '-PackageVersion', '0.6.0', '-XblaToolkitDir', $fake, '-Architecture', 'x64')
$unsigned = 'TestIdentity is an unsigned preview only'
Check (Refused 'build-installer-preview.ps1' ($common + @('-TestIdentity', $id, '-Release')) $unsigned) 'installer: -TestIdentity with -Release refused'
Check (Refused 'build-installer-preview.ps1' ($common + @('-TestIdentity', $id, '-SignReleaseInstaller')) $unsigned) 'installer: -TestIdentity with -SignReleaseInstaller refused'
Check (Refused 'build-installer-preview.ps1' ($common + @('-TestIdentity', $id, '-SignedLauncherPath', 'x.exe')) $unsigned) 'installer: -TestIdentity with -SignedLauncherPath refused'
Check (Refused 'build-installer-preview.ps1' ($common + @('-TestIdentity', $id, '-ExpectedPublisherSubject', 'CN=x')) $unsigned) 'installer: -TestIdentity with -ExpectedPublisherSubject refused'
Check (Refused 'build-installer-preview.ps1' ($common + @('-TestIdentity', $id, '-ExpectedProfileEkuOid', '1.2.3')) $unsigned) 'installer: -TestIdentity with -ExpectedProfileEkuOid refused'
foreach ($bad in @('0123ABCD', '0123abc', '0123abcde', '0123abcg', '0123-abc')) {
    Check (Refused 'build-installer-preview.ps1' ($common + @('-TestIdentity', $bad)) '8 lowercase hexadecimal') "installer: malformed identity '$bad' refused"
    Check (Refused 'build-launcher.ps1' @('-Architecture', 'x64', '-PreviewIsolated', '-TestIdentity', $bad) '8 lowercase hexadecimal') "launcher: malformed identity '$bad' refused"
}
# The valid identity passes both scripts' identity checks: the installer then
# stops at the missing package, the launcher is not built (-WhatIf is not
# supported, so only the installer side is exercised here).
Check (Refused 'build-installer-preview.ps1' ($common + @('-TestIdentity', $id)) 'no-such-package') 'installer: a valid identity passes its checks (stops later, at the missing package)'
Check (Refused 'build-launcher.ps1' @('-Architecture', 'x64', '-TestIdentity', $id) 'needs -PreviewIsolated') 'launcher: -TestIdentity without -PreviewIsolated refused'
Check (Refused 'build-launcher.ps1' @('-Architecture', 'x64', '-PreviewIsolated', '-Portable', '-TestIdentity', $id) 'cannot be portable') 'launcher: -TestIdentity with -Portable refused'

# ---- 2. launcher source
Write-Output '2. launcher source'
$bin = Join-Path $Msys2Root 'mingw64\bin'
$gcc = Join-Path $bin 'x86_64-w64-mingw32-gcc.exe'
$sdlRaw = (& (Join-Path $bin 'pkgconf.exe') --cflags sdl2) -join ' '
$sdl = @($sdlRaw -split '\s+' | Where-Object { $_ -ne '' -and $_ -ne '-Dmain=SDL_main' }) + '-DSDL_MAIN_HANDLED'
$src = Join-Path $PSScriptRoot 'launcher\sightline_launcher.c'
$oldPath = $env:PATH
$env:PATH = "$bin;$oldPath"
function Pre([string[]]$defines, [string]$name) {
    $out = Join-Path $scratch "$name.i"
    $err = Join-Path $scratch "$name.err"
    $p = Start-Process -FilePath $gcc -ArgumentList (@('-std=c11', '-municode', '-E', '-P') + $defines + $sdl + @("`"$src`"", '-o', "`"$out`"")) `
        -NoNewWindow -Wait -PassThru -RedirectStandardError $err
    return @{ Code = $p.ExitCode; Text = $(if (Test-Path -LiteralPath $out) { [IO.File]::ReadAllText($out) } else { '' }); Err = [IO.File]::ReadAllText($err) }
}
try {
    $r = Pre @("-DSL_TEST_IDENTITY=$id") 'test-alone'
    Check ($r.Code -ne 0 -and $r.Err.Contains('only for the isolated installed preview')) 'SL_TEST_IDENTITY without SL_PREVIEW_ISOLATED is a compile error'
    $r = Pre @('-DSL_PREVIEW_ISOLATED', '-DSL_PORTABLE', "-DSL_TEST_IDENTITY=$id") 'test-portable'
    Check ($r.Code -ne 0 -and $r.Err.Contains('only for the isolated installed preview')) 'SL_TEST_IDENTITY with SL_PORTABLE is a compile error'
    $r = Pre @('-DSL_PREVIEW_ISOLATED', "-DSL_TEST_IDENTITY=$id") 'test'
    Check ($r.Code -eq 0 -and $r.Text.Contains("L`"sightline-test-`" L`"$id`"") -and $r.Text.Contains("L`"Software\\SightlineTest-`" L`"$id`"")) 'test build resolves sightline-test-<id> and Software\SightlineTest-<id>'
    Check (-not $r.Text.Contains('L"sightline-preview"') -and -not $r.Text.Contains('SightlinePreview')) 'test build names no preview data folder or key'
    foreach ($v in @(@{ N = 'production'; D = @() }, @{ N = 'preview'; D = @('-DSL_PREVIEW_ISOLATED') },
                     @{ N = 'portable'; D = @('-DSL_PORTABLE') }, @{ N = 'portable-preview'; D = @('-DSL_PREVIEW_ISOLATED', '-DSL_PORTABLE') })) {
        $r = Pre $v.D $v.N
        Check ($r.Code -eq 0 -and -not $r.Text.Contains('SightlineTest') -and -not $r.Text.Contains('sightline-test-')) "$($v.N) launcher contains no test identity"
    }
} finally { $env:PATH = $oldPath }

# ---- 3. installer script (preprocessor only: the wrapper saves ISPP's result
# and stops; a refusal stops earlier with its own #error and saves nothing)
Write-Output '3. installer script'
$iss = Join-Path $PSScriptRoot 'installer\sightline.iss'
function Ispp([string[]]$defines, [string]$name) {
    $pp = Join-Path $scratch "$name.pp.iss"
    $wrap = Join-Path $scratch "$name.wrap.iss"
    [IO.File]::WriteAllText($wrap, "#include `"$iss`"`r`n#expr SaveToFile(`"$pp`")`r`n#error STOP_AFTER_PREPROCESS`r`n")
    $log = Join-Path $scratch "$name.iscc.txt"
    $all = @('/O-', "/I$(Split-Path -Parent $iss)", '/DPayloadDir=P', '/DLauncherPath=L', '/DPreviewVersion=0.0.0',
             '/DCommunityUrl=U', '/DCommunitySha=S', '/DCommunityProjectUrl=P', '/DXblaToolkitDir=X') + $defines + @("`"$wrap`"")
    $p = Start-Process -FilePath $InnoCompiler -ArgumentList $all -NoNewWindow -Wait -PassThru -RedirectStandardOutput $log -RedirectStandardError ($log + '.err')
    $text = (Get-Content -LiteralPath $log -Raw) + (Get-Content -LiteralPath ($log + '.err') -Raw)
    return @{ Code = $p.ExitCode; Log = $text; Pp = $(if (Test-Path -LiteralPath $pp) { [IO.File]::ReadAllText($pp) } else { $null }) }
}
$r = Ispp @('/DPreviewIsolated=1', "/DTestIdentity=$id", '/DSignReleaseInstaller=1') 'signed'
Check ($r.Code -ne 0 -and $r.Log.Contains('TestIdentity is never signed') -and $null -eq $r.Pp) 'iss: TestIdentity with SignReleaseInstaller refused'
$r = Ispp @("/DTestIdentity=$id") 'release'
Check ($r.Code -ne 0 -and $r.Log.Contains('TestIdentity is only for the isolated preview') -and $null -eq $r.Pp) 'iss: TestIdentity without PreviewIsolated refused'
$r = Ispp @('/DPreviewIsolated=1', '/DTestIdentity=0123abc') 'short'
Check ($r.Code -ne 0 -and $r.Log.Contains('TestIdentity must be 8 hexadecimal characters') -and $null -eq $r.Pp) 'iss: 7-character TestIdentity refused'
$r = Ispp @('/DPreviewIsolated=1', "/DTestIdentity=$id", '/DWin64Payload=1') 'test'
$t = $r.Pp
Check ($null -ne $t -and $r.Log.Contains('STOP_AFTER_PREPROCESS')) 'iss: test identity preprocesses'
if ($null -ne $t) {
    Check ($t.Contains("AppId=SightlineTestPreview-$id") -and $t.Contains("AppName=Sightline Test $id")) 'iss: test AppId and AppName'
    Check ($t.Contains("DefaultDirName={localappdata}\Programs\Sightline Test $id") -and $t.Contains("DefaultGroupName=Sightline Test $id")) 'iss: test install folder and Start menu group'
    Check ($t.Contains("{localappdata}\sightline-test-$id") -and $t.Contains("'Software\SightlineTest-$id'")) 'iss: test data folder and registry key'
    Check (-not $t.Contains('{autodesktop}') -and -not $t.Contains('[Tasks]') -and -not $t.Contains('desktopicon')) 'iss: no desktop shortcut or task'
    Check (-not $t.Contains('CA7682B8') -and -not $t.Contains('740259D3') -and -not $t.Contains('SightlinePreview') -and
           -not $t.Contains('sightline-preview') -and -not $t.Contains("'Software\Sightline'")) 'iss: no preview or production identity'
}
foreach ($v in @(@{ N = 'pp-preview'; D = @('/DPreviewIsolated=1', '/DWin64Payload=1') }, @{ N = 'pp-production'; D = @('/DWin64Payload=1') })) {
    $r = Ispp $v.D $v.N
    Check ($null -ne $r.Pp -and -not $r.Pp.Contains('SightlineTest') -and -not $r.Pp.Contains('Sightline Test') -and
           $r.Pp.Contains('{autodesktop}\Sightline') -and $r.Pp.Contains('[Tasks]')) "iss: $($v.N.Substring(3)) has no test identity and keeps its desktop task"
}

if ($failures.Count) {
    Write-Output "installer test identity: $($failures.Count) of $checks FAILED (scratch kept at $scratch)"
    exit 1
}
$item = Get-Item -LiteralPath $scratch -Force
if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -eq 0 -and $item.FullName.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) {
    Remove-Item -LiteralPath $scratch -Recurse -Force
}
Write-Output "installer test identity: $checks checks pass"
