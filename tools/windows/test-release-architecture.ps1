<#
.SYNOPSIS
    Offline checks that release packaging cannot mix or default its architecture.

.DESCRIPTION
    Builds synthetic Sightline-v0.6.0-win32 / -win64 package folders from two
    trivial compiled programs and the MSYS2 SDL2 / winpthread DLLs, then runs
    validate-package.ps1, package-release.ps1, build-portable-preview.ps1,
    build-installer-preview.ps1 and seal-signed-package.ps1 against them in
    fresh child processes. It checks that:

      - a package whose every .exe / .dll matches -Architecture passes, as a
        folder and as a ZIP, for x64 and for the x86 default;
      - one swapped DLL, or a non-PE file named .dll, is rejected;
      - -ImageOnly accepts a launcher of the package width and rejects the
        other width;
      - -ImageOnly checks Python extension modules (.pyd) too: an x86 .pyd
        beside an x64 interpreter is rejected by its path, an x64 one is
        counted and passes, a folder of x86 .pyd passes the x86 default, and
        the installer refuses an XBLA toolkit that vendors an x86 .pyd;
      - the preprocessed Win64 installer script (release, signed, preview and
        test identity) carries exactly one ArchitecturesAllowed=x64compatible
        and one ArchitecturesInstallIn64BitMode=x64compatible in [Setup], the
        x86 script carries neither, and mutated copies of the script (the
        directive deleted, commented out, given another value or overridden,
        the allow rule deleted) are each rejected for that reason;
      - release paths refuse an omitted -Architecture before creating their
        output, while -Preview packaging keeps its default;
      - the installer refuses an XBLA toolkit whose vendor 7z.exe (or any
        other vendor image) is not x64, before creating its output;
      - the seal step requires -Architecture, derives the folder name from it,
        and refuses a mixed payload before creating its output;
      - with -SignedX64Sample (any validly Authenticode-signed x64 .exe), the
        privacy scan's certificate-table exclusion applies to a PE32+ game.

    Nothing is signed, installed, launched or published, and no game or
    installer is built: the installer script is only preprocessed (ISPP),
    by a wrapper that saves the result and stops before compiling.
    Everything is written under -WorkDir, a new folder below build\diag.
    Exit 0 when every check passes.
#>
[CmdletBinding()]
param(
    [string]$WorkDir,
    [string]$Msys2Root = 'C:\msys64',
    [string]$SignedX64Sample,
    [string]$InnoCompiler = 'C:\Program Files (x86)\Inno Setup 6\ISCC.exe'
)

$ErrorActionPreference = 'Continue'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$buildRoot = (Resolve-Path -LiteralPath (Join-Path $repo 'build')).ProviderPath.TrimEnd('\')
if (-not $WorkDir) {
    $WorkDir = Join-Path $buildRoot ('diag\release-architecture-test-' + [guid]::NewGuid().ToString('N'))
}
$WorkDir = [IO.Path]::GetFullPath($WorkDir).TrimEnd('\')
if (-not $WorkDir.StartsWith($buildRoot + '\diag\', [StringComparison]::OrdinalIgnoreCase)) {
    throw 'WorkDir must be below this repository build\diag folder.'
}
if (Test-Path -LiteralPath $WorkDir) { throw "WorkDir already exists; choose a fresh one: $WorkDir" }
New-Item -ItemType Directory -Path $WorkDir | Out-Null

$script:failed = 0
$script:passed = 0
function Check {
    param([string]$Name, [bool]$Ok, [string]$Detail)
    if ($Ok) { $script:passed++; Write-Host "ok    $Name" }
    else { $script:failed++; Write-Host "FAIL  $Name"; if ($Detail) { Write-Host ($Detail -replace '(?m)^', '      ') } }
}

# Runs a tool script in a fresh, non-interactive Windows PowerShell and
# returns its exit code and combined output as one string.
function Invoke-Tool {
    param([string]$Script, [string[]]$Arguments)
    $shell = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
    $text = & $shell -NoProfile -NonInteractive -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot $Script) @Arguments 2>&1 |
        ForEach-Object { "$_" } | Out-String
    return [pscustomobject]@{ Code = $LASTEXITCODE; Text = $text }
}

function Get-DirState {
    param([string]$P)
    if (Test-Path -LiteralPath $P) { return 'present ' + (Get-Item -LiteralPath $P).LastWriteTimeUtc.Ticks }
    return 'absent'
}

# ---------------------------------------------------------------- inputs --

$bins = @{ x86 = Join-Path $Msys2Root 'mingw32\bin'; x64 = Join-Path $Msys2Root 'mingw64\bin' }
$gccNames = @{ x86 = 'i686-w64-mingw32-gcc.exe'; x64 = 'x86_64-w64-mingw32-gcc.exe' }
foreach ($a in 'x86', 'x64') {
    foreach ($f in @($gccNames[$a], 'objdump.exe', 'SDL2.dll', 'libwinpthread-1.dll')) {
        if (-not (Test-Path -LiteralPath (Join-Path $bins[$a] $f) -PathType Leaf)) {
            throw "MSYS2 $a input is missing: $(Join-Path $bins[$a] $f)"
        }
    }
}

if (-not (Test-Path -LiteralPath $InnoCompiler -PathType Leaf)) { throw "Inno Setup compiler is missing: $InnoCompiler" }

$src = Join-Path $WorkDir 'tiny.c'
[IO.File]::WriteAllText($src, "int main(void) { return 0; }`n", (New-Object Text.UTF8Encoding($false)))
# A Python extension module is a DLL with a .pyd name; this one exports a
# single function, which is all an architecture check reads.
$modSrc = Join-Path $WorkDir 'tinymod.c'
[IO.File]::WriteAllText($modSrc, "__declspec(dllexport) int sl_tinymod(void) { return 0; }`n", (New-Object Text.UTF8Encoding($false)))
$tiny = @{}
$pyd = @{}
foreach ($a in 'x86', 'x64') {
    $out = Join-Path $WorkDir "tiny-$a.exe"
    $mod = Join-Path $WorkDir "tinymod-$a.pyd"
    $oldPath = $env:PATH
    try {
        $env:PATH = "$($bins[$a]);$oldPath"
        & (Join-Path $bins[$a] $gccNames[$a]) -O2 -s -o $out $src
        if ($LASTEXITCODE -ne 0) { throw "Compiling the $a test program failed." }
        & (Join-Path $bins[$a] $gccNames[$a]) -O2 -s -shared -o $mod $modSrc
        if ($LASTEXITCODE -ne 0) { throw "Compiling the $a test module failed." }
    } finally { $env:PATH = $oldPath }
    $tiny[$a] = $out
    $pyd[$a] = $mod
}

function New-Package {
    param([string]$Parent, [string]$Arch, [string]$Exe, [hashtable]$DllFrom)
    $suffix = if ($Arch -eq 'x64') { 'win64' } else { 'win32' }
    $root = Join-Path $Parent "Sightline-v0.6.0-$suffix"
    foreach ($d in @('', 'LICENSES', 'tools', 'tools\mapping', 'data\asset-overrides\boot')) {
        New-Item -ItemType Directory -Force -Path (Join-Path $root $d) | Out-Null
    }
    Copy-Item -LiteralPath $Exe -Destination (Join-Path $root 'sightline.exe')
    foreach ($dll in 'SDL2.dll', 'libwinpthread-1.dll') {
        Copy-Item -LiteralPath (Join-Path $DllFrom[$dll] $dll) -Destination (Join-Path $root $dll)
    }
    $text = @{
        'Sightline.cmd' = "@echo off`n"
        'README.txt' = "Synthetic package for the release architecture test.`n"
        'VERSION.txt' = "Sightline release provenance`nversion            0.6.0`n"
        'LICENSES\README.md' = "licenses`n"
        'LICENSES\Sightline-Code-0BSD.txt' = "0BSD`n"
        'LICENSES\Sightline-Assets-CC0-1.0.txt' = "CC0`n"
        'LICENSES\asset-overrides-LICENSE.md' = "asset overrides`n"
        'Get-Textures.cmd' = "@echo off`n"
        'tools\get-textures.ps1' = "# fetcher`n"
        'tools\community-source.json' = "{}`n"
        'tools\mapping\community.json' = "{}`n"
        'data\asset-overrides\boot\synthetic.slmodel' = "synthetic boot model bytes`n"
    }
    foreach ($k in $text.Keys) {
        [IO.File]::WriteAllText((Join-Path $root $k), $text[$k], (New-Object Text.UTF8Encoding($false)))
    }
    return $root
}

$x64Dlls = @{ 'SDL2.dll' = $bins.x64; 'libwinpthread-1.dll' = $bins.x64 }
$x86Dlls = @{ 'SDL2.dll' = $bins.x86; 'libwinpthread-1.dll' = $bins.x86 }
$mixedDlls = @{ 'SDL2.dll' = $bins.x86; 'libwinpthread-1.dll' = $bins.x64 }
$good64 = New-Package (Join-Path $WorkDir 'good64') 'x64' $tiny.x64 $x64Dlls
$good86 = New-Package (Join-Path $WorkDir 'good86') 'x86' $tiny.x86 $x86Dlls
$mixed64 = New-Package (Join-Path $WorkDir 'mixed64') 'x64' $tiny.x64 $mixedDlls
$fake64 = New-Package (Join-Path $WorkDir 'fake64') 'x64' $tiny.x64 $x64Dlls
[IO.File]::WriteAllText((Join-Path $fake64 'SDL2.dll'), ("not an image, only text long enough to pass the DOS header length check`n" * 2),
    (New-Object Text.UTF8Encoding($false)))
$obj = @{ x86 = Join-Path $bins.x86 'objdump.exe'; x64 = Join-Path $bins.x64 'objdump.exe' }

# --------------------------------------------------------- the validator --

$r = Invoke-Tool 'validate-package.ps1' @('-Path', $good64, '-Version', '0.6.0', '-Architecture', 'x64', '-Objdump', $obj.x64)
Check 'x64 package of x64 images passes' ($r.Code -eq 0 -and $r.Text -match 'image architecture: 3 \.exe/\.dll file\(s\) checked against x64') $r.Text

$r = Invoke-Tool 'validate-package.ps1' @('-Path', $good86, '-Version', '0.6.0', '-Objdump', $obj.x86)
Check 'x86 package passes with the default architecture (v0.5.0 use)' ($r.Code -eq 0) $r.Text

$r = Invoke-Tool 'validate-package.ps1' @('-Path', $mixed64, '-Version', '0.6.0', '-Architecture', 'x64', '-Objdump', $obj.x64)
Check 'x64 package with an x86 SDL2.dll is rejected' ($r.Code -eq 1 -and $r.Text -match 'pe-architecture: SDL2\.dll is x86; this x64 package needs machine 0x8664 with a PE32\+ header' -and
    $r.Text -notmatch 'pe-architecture: (sightline\.exe|libwinpthread)') $r.Text

$r = Invoke-Tool 'validate-package.ps1' @('-Path', $good64, '-Version', '0.6.0', '-Architecture', 'x86', '-Objdump', $obj.x86)
Check 'x64 images validated as x86 are all rejected' ($r.Code -eq 1 -and
    ([regex]::Matches($r.Text, 'pe-architecture: ')).Count -eq 3) $r.Text

$r = Invoke-Tool 'validate-package.ps1' @('-Path', $fake64, '-Version', '0.6.0', '-Architecture', 'x64', '-Objdump', $obj.x64)
Check 'a non-PE file named .dll is rejected' ($r.Code -eq 1 -and $r.Text -match 'pe-architecture: SDL2\.dll is not a PE image \(no MZ header\)') $r.Text

$zipGood = Join-Path $WorkDir 'zips\good\Sightline-v0.6.0-win64.zip'
$zipMixed = Join-Path $WorkDir 'zips\mixed\Sightline-v0.6.0-win64.zip'
New-Item -ItemType Directory -Force -Path (Split-Path $zipGood), (Split-Path $zipMixed) | Out-Null
Compress-Archive -LiteralPath $good64 -DestinationPath $zipGood
Compress-Archive -LiteralPath $mixed64 -DestinationPath $zipMixed
$r = Invoke-Tool 'validate-package.ps1' @('-Path', $zipGood, '-Version', '0.6.0', '-Architecture', 'x64', '-Objdump', $obj.x64)
Check 'x64 ZIP of x64 images passes' ($r.Code -eq 0) $r.Text
$r = Invoke-Tool 'validate-package.ps1' @('-Path', $zipMixed, '-Version', '0.6.0', '-Architecture', 'x64', '-Objdump', $obj.x64)
Check 'x64 ZIP with an x86 SDL2.dll is rejected' ($r.Code -eq 1 -and $r.Text -match 'pe-architecture: SDL2\.dll is x86') $r.Text

$r = Invoke-Tool 'validate-package.ps1' @('-Path', $tiny.x64, '-Architecture', 'x64', '-ImageOnly')
Check 'x64 launcher image passes -ImageOnly x64' ($r.Code -eq 0 -and $r.Text -match 'image architecture PASS \(1 image\(s\), x64\)') $r.Text
$r = Invoke-Tool 'validate-package.ps1' @('-Path', $tiny.x86, '-Architecture', 'x64', '-ImageOnly')
Check 'x86 launcher image is rejected by -ImageOnly x64' ($r.Code -eq 1 -and $r.Text -match 'is x86; this x64 package needs') $r.Text
$r = Invoke-Tool 'validate-package.ps1' @('-Path', $tiny.x86, '-ImageOnly')
Check 'x86 launcher image passes -ImageOnly with the default' ($r.Code -eq 0) $r.Text
$r = Invoke-Tool 'validate-package.ps1' @('-Path', $mixed64, '-Architecture', 'x64', '-ImageOnly')
Check '-ImageOnly over a mixed folder names the x86 DLL' ($r.Code -eq 1 -and $r.Text -match 'SDL2\.dll is x86' -and
    ([regex]::Matches($r.Text, 'FAIL: ')).Count -eq 1) $r.Text

# Python extension modules: the XBLA runtime vendors an amd64 Python whose
# wheels carry .pyd modules, which python.exe loads as DLLs. The module name
# below carries the amd64 wheel tag even in the x86 copy: only the image
# header decides.
$modRel = 'python\Lib\site-packages\synthetic\_core.cp313-win_amd64.pyd'
function New-RuntimeLike {
    param([string]$Root, [string]$Module)
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent (Join-Path $Root $modRel)) | Out-Null
    Copy-Item -LiteralPath $tiny.x64 -Destination (Join-Path $Root 'python\python.exe')
    Copy-Item -LiteralPath $tiny.x64 -Destination (Join-Path $Root '7z.exe')
    if ($Module) { Copy-Item -LiteralPath $Module -Destination (Join-Path $Root $modRel) }
    return $Root
}
$runtime64 = New-RuntimeLike (Join-Path $WorkDir 'runtime-pyd-x64') $pyd.x64
$runtime86 = New-RuntimeLike (Join-Path $WorkDir 'runtime-pyd-x86') $pyd.x86
$runtimeFake = New-RuntimeLike (Join-Path $WorkDir 'runtime-pyd-fake') $null
[IO.File]::WriteAllText((Join-Path $runtimeFake $modRel), ("not an image, only text long enough to pass the DOS header length check`n" * 2),
    (New-Object Text.UTF8Encoding($false)))
$r = Invoke-Tool 'validate-package.ps1' @('-Path', $runtime64, '-Architecture', 'x64', '-ImageOnly')
Check '-ImageOnly x64 counts an x64 .pyd with the .exe images and passes' ($r.Code -eq 0 -and
    $r.Text -match 'image architecture PASS \(3 image\(s\), x64\)') $r.Text
$r = Invoke-Tool 'validate-package.ps1' @('-Path', $runtime86, '-Architecture', 'x64', '-ImageOnly')
Check '-ImageOnly x64 rejects an x86 .pyd beside x64 images and names its path' ($r.Code -eq 1 -and
    $r.Text -match ('FAIL: pe-architecture: ' + [regex]::Escape((Join-Path $runtime86 $modRel)) + ' is x86; this x64 package needs') -and
    ([regex]::Matches($r.Text, 'FAIL: ')).Count -eq 1 -and $r.Text -match 'image architecture REJECTED - 1 failure') $r.Text
$r = Invoke-Tool 'validate-package.ps1' @('-Path', $runtimeFake, '-Architecture', 'x64', '-ImageOnly')
Check '-ImageOnly rejects a non-PE file named .pyd' ($r.Code -eq 1 -and
    $r.Text -match ([regex]::Escape((Join-Path $runtimeFake $modRel)) + ' is not a PE image \(no MZ header\)')) $r.Text
$modOnly = @{}
foreach ($a in 'x86', 'x64') {
    $modOnly[$a] = Join-Path $WorkDir "pyd-only-$a"
    New-Item -ItemType Directory -Force -Path $modOnly[$a] | Out-Null
    Copy-Item -LiteralPath $pyd[$a] -Destination (Join-Path $modOnly[$a] '_core.pyd')
}
$r = Invoke-Tool 'validate-package.ps1' @('-Path', $modOnly.x64, '-Architecture', 'x64', '-ImageOnly')
Check '-ImageOnly finds a folder holding only an x64 .pyd and passes it' ($r.Code -eq 0 -and
    $r.Text -match 'image architecture PASS \(1 image\(s\), x64\)') $r.Text
$r = Invoke-Tool 'validate-package.ps1' @('-Path', $modOnly.x86, '-ImageOnly')
Check '-ImageOnly passes an x86 .pyd with the x86 default' ($r.Code -eq 0 -and
    $r.Text -match 'image architecture PASS \(1 image\(s\), x86\)') $r.Text

if ($SignedX64Sample) {
    $signed = New-Package (Join-Path $WorkDir 'signed64') 'x64' $SignedX64Sample $x64Dlls
    $sig = Get-AuthenticodeSignature -LiteralPath (Join-Path $signed 'sightline.exe')
    if ($sig.Status -ne 'Valid') {
        Check 'signed x64 sample keeps a valid embedded signature' $false "status $($sig.Status)"
    } else {
        $r = Invoke-Tool 'validate-package.ps1' @('-Path', $signed, '-Version', '0.6.0', '-Architecture', 'x64')
        Check 'signed PE32+ game: the certificate table is excluded from the privacy scan' (
            $r.Text -match 'privacy scan excludes the verified Authenticode certificate table only') $r.Text
    }
} else {
    Write-Host 'skip  signed PE32+ certificate exclusion (no -SignedX64Sample)'
}

# ------------------------------------------- release paths need a width --

$outF = Join-Path $WorkDir 'package-release-out'
$r = Invoke-Tool 'package-release.ps1' @('-Version', '0.6.0', '-SourceDir', $WorkDir, '-OutDir', $outF)
Check 'package-release without -Architecture refuses before staging' ($r.Code -eq 1 -and
    $r.Text -match 'a release ZIP needs an explicit -Architecture x86 or -Architecture x64' -and
    -not (Test-Path -LiteralPath $outF)) $r.Text
$r = Invoke-Tool 'package-release.ps1' @('-Version', '0.6.0', '-SourceDir', $WorkDir, '-OutDir', $outF, '-Preview')
Check 'package-release -Preview keeps its default (gate not applied)' ($r.Code -eq 1 -and
    $r.Text -notmatch 'needs an explicit -Architecture' -and $r.Text -match 'build\\win32\\sightline\.exe' -and
    -not (Test-Path -LiteralPath $outF)) $r.Text
$r = Invoke-Tool 'package-release.ps1' @('-Version', '0.6.0', '-SourceDir', $WorkDir, '-OutDir', $outF, '-Architecture', 'x64')
Check 'package-release with explicit x64 passes the gate' ($r.Code -eq 1 -and
    $r.Text -notmatch 'needs an explicit -Architecture' -and $r.Text -match 'build\\win64\\sightline\.exe' -and
    -not (Test-Path -LiteralPath $outF)) $r.Text

$watched = @('portable-release', 'portable-release-win64', 'installer-release', 'installer-release-win64',
             'launcher-portable-preview', 'launcher-preview') | ForEach-Object { Join-Path $buildRoot $_ }
$before = $watched | ForEach-Object { Get-DirState $_ }
$r = Invoke-Tool 'build-portable-preview.ps1' @('-PackageDir', $good64, '-PackageVersion', '0.6.0', '-Release')
Check 'portable -Release without -Architecture refuses' ($r.Code -ne 0 -and
    $r.Text -match 'release portable package needs an explicit -Architecture') $r.Text
$r = Invoke-Tool 'build-installer-preview.ps1' @('-PackageDir', $good64, '-PackageVersion', '0.6.0',
    '-XblaToolkitDir', $WorkDir, '-Release')
Check 'installer -Release without -Architecture refuses' ($r.Code -ne 0 -and
    $r.Text -match 'release installer needs an explicit -Architecture') $r.Text

# A verified XBLA toolkit stage: the installer's required files and its
# digest manifest, with the vendor 7-Zip helper of the given width.
function New-Toolkit {
    param([string]$Root, [string]$SevenZip, [string]$Module)
    foreach ($f in @('tools\windows\prepare-xbla.ps1', 'tools\worldasset\prepare.py', 'tools\texpack\prepare.py')) {
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent (Join-Path $Root $f)) | Out-Null
        [IO.File]::WriteAllText((Join-Path $Root $f), "# synthetic`n", (New-Object Text.UTF8Encoding($false)))
    }
    New-Item -ItemType Directory -Force -Path (Join-Path $Root 'vendor\python') | Out-Null
    Copy-Item -LiteralPath $tiny.x64 -Destination (Join-Path $Root 'vendor\python\python.exe')
    Copy-Item -LiteralPath $SevenZip -Destination (Join-Path $Root 'vendor\7z.exe')
    if ($Module) {
        $target = Join-Path (Join-Path $Root 'vendor') $modRel
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
        Copy-Item -LiteralPath $Module -Destination $target
    }
    $prefix = $Root.TrimEnd('\') + '\'
    $rows = foreach ($file in (Get-ChildItem -LiteralPath $Root -Recurse -File | Sort-Object FullName)) {
        "$((Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant())  $($file.FullName.Substring($prefix.Length).Replace('\', '/'))"
    }
    [IO.File]::WriteAllLines((Join-Path $Root 'xbla-toolkit-files.sha256'), [string[]]$rows, (New-Object Text.UTF8Encoding($false)))
    return $Root
}
$toolkit86 = New-Toolkit (Join-Path $WorkDir 'toolkit-7z-x86') $tiny.x86
$toolkit64 = New-Toolkit (Join-Path $WorkDir 'toolkit-7z-x64') $tiny.x64
$installerArgs = @('-PackageDir', $good64, '-PackageVersion', '0.6.0', '-Architecture', 'x64', '-Release')
$r = Invoke-Tool 'build-installer-preview.ps1' ($installerArgs + @('-XblaToolkitDir', $toolkit86))
Check 'installer refuses an XBLA toolkit whose vendor 7z.exe is x86' ($r.Code -ne 0 -and
    $r.Text -match 'vendor\\7z\.exe is x86' -and $r.Text -match 'image architecture REJECTED' -and
    $r.Text -notmatch 'ROM-derived') $r.Text
$r = Invoke-Tool 'build-installer-preview.ps1' ($installerArgs + @('-XblaToolkitDir', $toolkit64))
Check 'installer accepts an x64 toolkit helper, then refuses the release without -Rom' ($r.Code -ne 0 -and
    $r.Text -match 'image architecture PASS \(2 image\(s\), x64\)' -and $r.Text -match 'ROM-derived') $r.Text
$toolkitPyd86 = New-Toolkit (Join-Path $WorkDir 'toolkit-pyd-x86') $tiny.x64 $pyd.x86
$toolkitPyd64 = New-Toolkit (Join-Path $WorkDir 'toolkit-pyd-x64') $tiny.x64 $pyd.x64
$r = Invoke-Tool 'build-installer-preview.ps1' ($installerArgs + @('-XblaToolkitDir', $toolkitPyd86))
Check 'installer refuses an XBLA toolkit that vendors an x86 .pyd, naming it' ($r.Code -ne 0 -and
    $r.Text -match ([regex]::Escape('vendor\' + $modRel) + ' is x86') -and $r.Text -match 'image architecture REJECTED - 1 failure' -and
    $r.Text -notmatch 'ROM-derived') $r.Text
$r = Invoke-Tool 'build-installer-preview.ps1' ($installerArgs + @('-XblaToolkitDir', $toolkitPyd64))
Check 'installer counts an x64 vendored .pyd, then refuses the release without -Rom' ($r.Code -ne 0 -and
    $r.Text -match 'image architecture PASS \(3 image\(s\), x64\)' -and $r.Text -match 'ROM-derived') $r.Text
$after = $watched | ForEach-Object { Get-DirState $_ }
Check 'refused release builders created or changed no build output' ((@($before) -join '|') -ceq (@($after) -join '|')) (
    "before: $($before -join ', ')`nafter:  $($after -join ', ')")

# ------------------------------------------ the installer's 64-bit mode --

# Inno Setup expands {sys} to the 64-bit System32 folder only in 64-bit
# install mode; otherwise a [Code] Exec of {sys}\...\powershell.exe runs the
# 32-bit SysWOW64 PowerShell, measured with probe setups that install
# nothing (docs/decisions/win64-port.md, "Image width of the installed
# program"). Setup prepares the XBLA assets through exactly that call, so the
# Win64 script must reach the compiler with the mode set. The script is read
# after ISPP, with the defines build-installer-preview.ps1 passes, so a
# directive moved under another #ifdef, commented out, overridden later or
# misspelt is seen the way the compiler sees it.

# Values of one [Setup] directive in preprocessed script text, in order.
# Section names and directive names are case-insensitive; ';' starts a
# comment line.
function Get-SetupDirective {
    param([string]$Text, [string]$Name)
    $section = ''
    foreach ($line in ($Text -split "`r?`n")) {
        $t = $line.Trim()
        if ($t -match '^\[([^\]]+)\]$') { $section = $Matches[1]; continue }
        if ($section -ine 'Setup' -or $t -eq '' -or $t.StartsWith(';')) { continue }
        $eq = $t.IndexOf('=')
        if ($eq -gt 0 -and $t.Substring(0, $eq).Trim() -ieq $Name) { $t.Substring($eq + 1).Trim() }
    }
}

# Every reason the preprocessed text does not install in 64-bit mode on x64
# Windows only; empty when it does.
function Get-Win64ModeProblem {
    param([string]$Text)
    foreach ($name in 'ArchitecturesInstallIn64BitMode', 'ArchitecturesAllowed') {
        $values = @(Get-SetupDirective $Text $name)
        if ($values.Count -ne 1 -or $values[0] -ine 'x64compatible') {
            "[Setup] $name is [$($values -join ' | ')]; a Win64 installer needs exactly one $name=x64compatible"
        }
    }
}

# The Finish-page start must show the launcher even when an older installed
# preference hides it, and must be selected by default for test previews too.
function Test-FinishLauncherStart {
    param([string]$Text)
    if (-not $Text) { return $false }
    $section = ''
    $entries = @()
    foreach ($line in ($Text -split "`r?`n")) {
        $t = $line.Trim()
        if ($t -match '^\[([^\]]+)\]$') { $section = $Matches[1]; continue }
        if ($section -ieq 'Run' -and $t -match '^Filename:\s*"\{app\}\\Sightline\.exe";') {
            $entries += $t
        }
    }
    return $entries.Count -eq 1 -and
        $entries[0] -match 'Parameters:\s*"--settings"' -and
        $entries[0] -match 'Flags:.*\bpostinstall\b' -and
        $entries[0] -notmatch '\bunchecked\b'
}

# Preprocesses <InstallerDir>\sightline.iss with the given defines through a
# wrapper that saves ISPP's output and stops with #error before compiling.
function Invoke-Ispp {
    param([string]$InstallerDir, [string[]]$Defines, [string]$Name)
    $dir = Join-Path $WorkDir 'iss'
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    $pp = Join-Path $dir "$Name.pp.iss"
    $wrap = Join-Path $dir "$Name.wrap.iss"
    $iss = Join-Path $InstallerDir 'sightline.iss'
    [IO.File]::WriteAllText($wrap, "#include `"$iss`"`r`n#expr SaveToFile(`"$pp`")`r`n#error STOP_AFTER_PREPROCESS`r`n",
        (New-Object Text.UTF8Encoding($false)))
    $all = @('/O-', "/I$InstallerDir", '/DPayloadDir=P', '/DLauncherPath=L', '/DPreviewVersion=0.0.0',
             '/DCommunityUrl=U', '/DCommunitySha=S', '/DCommunityProjectUrl=P', '/DXblaToolkitDir=X') + $Defines + @($wrap)
    $text = & $InnoCompiler @all 2>&1 | ForEach-Object { "$_" } | Out-String
    return [pscustomobject]@{
        Code = $LASTEXITCODE; Text = $text
        Pp = $(if (Test-Path -LiteralPath $pp) { [IO.File]::ReadAllText($pp) } else { $null })
    }
}

$innoDir = Join-Path $PSScriptRoot 'installer'
$win64Variants = @(
    @{ N = 'release-x64'; D = @('/DWin64Payload=1') },
    @{ N = 'signed-release-x64'; D = @('/DSignReleaseInstaller=1', '/DWin64Payload=1') },
    @{ N = 'preview-x64'; D = @('/DPreviewIsolated=1', '/DWin64Payload=1') },
    @{ N = 'test-identity-x64'; D = @('/DPreviewIsolated=1', '/DTestIdentity=0123abcd', '/DWin64Payload=1') }
)
foreach ($v in $win64Variants) {
    $p = Invoke-Ispp $innoDir $v.D $v.N
    $problems = @(if ($null -ne $p.Pp) { Get-Win64ModeProblem $p.Pp })
    Check "preprocessed $($v.N) script installs in 64-bit mode on x64 Windows only" ($null -ne $p.Pp -and
        $p.Text.Contains('STOP_AFTER_PREPROCESS') -and $problems.Count -eq 0) (($problems -join "`n") + "`n" + $p.Text)
    Check "preprocessed $($v.N) Finish action opens the launcher by default" (Test-FinishLauncherStart $p.Pp) $p.Text
}
foreach ($v in @(@{ N = 'release-x86'; D = @() }, @{ N = 'preview-x86'; D = @('/DPreviewIsolated=1') })) {
    $p = Invoke-Ispp $innoDir $v.D $v.N
    Check "preprocessed $($v.N) script names no architecture (32-bit install mode, any Windows)" ($null -ne $p.Pp -and
        @(Get-SetupDirective $p.Pp 'ArchitecturesInstallIn64BitMode').Count -eq 0 -and
        @(Get-SetupDirective $p.Pp 'ArchitecturesAllowed').Count -eq 0) $p.Text
    Check "preprocessed $($v.N) Finish action opens the launcher by default" (Test-FinishLauncherStart $p.Pp) $p.Text
}

# Mutation controls: copies of the installer scripts, each with one change to
# the Win64 [Setup] lines, must fail the same check for the expected reason.
$issSource = [IO.File]::ReadAllText((Join-Path $innoDir 'sightline.iss'))
$modeLine = 'ArchitecturesInstallIn64BitMode=x64compatible'
$allowLine = 'ArchitecturesAllowed=x64compatible'
$mutants = @(
    @{ N = 'mode-deleted'; From = "$modeLine`n"; To = ''; Expect = 'ArchitecturesInstallIn64BitMode is \[\]' },
    @{ N = 'mode-commented'; From = $modeLine; To = ";$modeLine"; Expect = 'ArchitecturesInstallIn64BitMode is \[\]' },
    @{ N = 'mode-x64os'; From = $modeLine; To = 'ArchitecturesInstallIn64BitMode=x64os'; Expect = 'ArchitecturesInstallIn64BitMode is \[x64os\]' },
    @{ N = 'mode-overridden'; From = "#endif`nAppPublisher="; To = "#endif`nArchitecturesInstallIn64BitMode=`nAppPublisher=";
       Expect = 'ArchitecturesInstallIn64BitMode is \[x64compatible \| \]' },
    @{ N = 'allow-deleted'; From = "$allowLine`n"; To = ''; Expect = 'ArchitecturesAllowed is \[\]' }
)
foreach ($m in $mutants) {
    $dir = Join-Path $WorkDir "iss-mutant-$($m.N)"
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    foreach ($f in 'romplace.iss', 'playerdata.iss', 'xblaprep.iss', 'upgradecleanup.iss') {
        Copy-Item -LiteralPath (Join-Path $innoDir $f) -Destination (Join-Path $dir $f)
    }
    $occurrences = ($issSource.Length - $issSource.Replace($m.From, '').Length) / $m.From.Length
    [IO.File]::WriteAllText((Join-Path $dir 'sightline.iss'), $issSource.Replace($m.From, $m.To), (New-Object Text.UTF8Encoding($false)))
    $p = Invoke-Ispp $dir @('/DWin64Payload=1') "mutant-$($m.N)"
    $problems = @(if ($null -ne $p.Pp) { Get-Win64ModeProblem $p.Pp })
    Check "mutated script ($($m.N)) fails the 64-bit mode check" ($occurrences -eq 1 -and $null -ne $p.Pp -and
        $problems.Count -eq 1 -and $problems[0] -match $m.Expect) (
        "occurrences of the mutated text: $occurrences`n" + ($problems -join "`n") + "`n" + $p.Text)
}

# ------------------------------------------------------------- the seal --

$sealArgs = @('-Version', '0.6.0', '-Rom', (Join-Path $WorkDir 'no-rom.z64'),
    '-ExpectedPublisherSubject', 'CN=Synthetic', '-ExpectedProfileEkuOid', '1.3.6.1.4.1.311.97.0')
$sealOut = Join-Path $WorkDir 'seal-out'
$r = Invoke-Tool 'seal-signed-package.ps1' (@('-SignedPackageDir', $good64, '-OutDir', $sealOut) + $sealArgs)
Check 'seal without -Architecture refuses' ($r.Code -ne 0 -and $r.Text -match 'Architecture' -and
    -not (Test-Path -LiteralPath $sealOut)) $r.Text
$r = Invoke-Tool 'seal-signed-package.ps1' (@('-SignedPackageDir', $good64, '-OutDir', $sealOut, '-Architecture', 'x86') + $sealArgs)
# An error record is wrapped at the console width, so match its parts.
Check 'seal x86 of a -win64 folder refuses by name' ($r.Code -ne 0 -and
    $r.Text -match 'does not match version 0\.6\.0 and architecture x86' -and $r.Text -match "'Sightline-v0\.6\.0-win32'" -and
    -not (Test-Path -LiteralPath $sealOut)) $r.Text
$r = Invoke-Tool 'seal-signed-package.ps1' (@('-SignedPackageDir', $mixed64, '-OutDir', $sealOut, '-Architecture', 'x64') + $sealArgs)
Check 'seal x64 of a mixed payload refuses before any output' ($r.Code -ne 0 -and
    $r.Text -match 'SDL2\.dll is x86' -and $r.Text -match 'holds an image that is not x64; refusing to seal' -and
    -not (Test-Path -LiteralPath $sealOut)) $r.Text
$r = Invoke-Tool 'seal-signed-package.ps1' (@('-SignedPackageDir', $good64, '-OutDir', $sealOut, '-Architecture', 'x64') + $sealArgs)
Check 'seal x64 of x64 images passes the width check, then the signature gate refuses the unsigned game' (
    $r.Code -ne 0 -and $r.Text -match 'image architecture PASS \(3 image\(s\), x64\)' -and
    $r.Text -notmatch 'Sealed signed package' -and -not (Test-Path -LiteralPath $sealOut)) $r.Text

Write-Host ''
Write-Host ("release architecture test: {0} passed, {1} failed (work dir {2})" -f $script:passed, $script:failed, $WorkDir)
if ($script:failed -gt 0) { exit 1 }
exit 0
