<#
.SYNOPSIS
    Checks the XBLA 7-Zip helper's width and the exact commands Sightline runs.

.DESCRIPTION
    -SevenZip is the helper under test: a runtime or toolkit stage's
    vendor\7z.exe, or the copy an installed test identity holds under
    tools\xbla\vendor. The script checks that it is an x64 image, builds
    synthetic .7z archives (no game data; paths with spaces, nested bundle
    folders, .bin/.rba members and a default.xex), and runs the command lines
    Sightline uses, each in a fresh child process:

      - setup's listing check, the command string 'l "<archive>" -ba'
        (sightline.iss), from a 64-bit and from a 32-bit (WoW64) parent, as
        the 32-bit Inno Setup process starts it; an unreadable and a missing
        archive must exit non-zero;
      - the converters' index, 'l <archive> -slt -ba' parsed for 'Path = '
        (prepare-textures.ps1, prepare-xbla-assets.ps1);
      - the converters' list extraction, 'x <archive> -o<dir> @<ascii list>
        -y -bso0 -bsp0' (prepare-textures.ps1, prepare-xbla-assets.ps1 and
        the same argument vector in tools\worldasset\stagechars.py); an
        unreadable archive must exit non-zero;
      - the single-member extraction, 'x <archive> -o<dir> <member> -y -bso0
        -bsp0' (prepare-xbla-assets.ps1), and 'e <archive> -o<dir> <member>
        -y -bso0 -bsp0' (build-xbla-runtime.ps1).

    Extracted bytes must equal the synthetic sources, and only the requested
    members may appear. With -Reference (another 7-Zip console program, such
    as the pinned 7zr), the archives are created by the reference and every
    listing and extraction result must equal the reference's.

    Nothing is installed or downloaded. Everything is written under -WorkDir,
    a new folder below build\diag. Exit 0 when every check passes.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$SevenZip,
    [string]$Reference,
    [string]$WorkDir
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$buildRoot = (Resolve-Path -LiteralPath (Join-Path $repo 'build')).ProviderPath.TrimEnd('\')
if (-not $WorkDir) {
    $WorkDir = Join-Path $buildRoot ('diag\xbla-sevenzip-test-' + [guid]::NewGuid().ToString('N'))
}
$WorkDir = [IO.Path]::GetFullPath($WorkDir).TrimEnd('\')
if (-not $WorkDir.StartsWith($buildRoot + '\diag\', [StringComparison]::OrdinalIgnoreCase)) {
    throw 'WorkDir must be below this repository build\diag folder.'
}
if (Test-Path -LiteralPath $WorkDir) { throw "WorkDir already exists; choose a fresh one: $WorkDir" }
$SevenZip = (Resolve-Path -LiteralPath $SevenZip).ProviderPath
if ($Reference) { $Reference = (Resolve-Path -LiteralPath $Reference).ProviderPath }
New-Item -ItemType Directory -Path $WorkDir | Out-Null
# Refusal cases write to stderr; in Windows PowerShell 5.1 that must not
# become a terminating error, so failures are counted by the checks instead.
$ErrorActionPreference = 'Continue'

$script:failed = 0
$script:passed = 0
function Check {
    param([string]$Name, [bool]$Ok, [string]$Detail)
    if ($Ok) { $script:passed++; Write-Host "ok    $Name" }
    else { $script:failed++; Write-Host "FAIL  $Name"; if ($Detail) { Write-Host ($Detail -replace '(?m)^', '      ') } }
}

# Runs Program with one literal command-line string, as Inno's Exec does, and
# returns the exit code and standard output.
$runCount = 0
function Invoke-Line {
    param([string]$Program, [string]$Line)
    $script:runCount++
    $out = Join-Path $WorkDir ("run-{0:d3}.out" -f $script:runCount)
    $p = Start-Process -FilePath $Program -ArgumentList $Line -NoNewWindow -Wait -PassThru `
        -RedirectStandardOutput $out -RedirectStandardError ($out + '.err')
    return [pscustomobject]@{ Code = $p.ExitCode; Text = [IO.File]::ReadAllText($out) }
}

# Runs Program with an argument vector through PowerShell's call operator,
# exactly as the converters write it.
function Invoke-Call {
    param([string]$Program, [string[]]$Arguments)
    $text = & $Program @Arguments 2>&1 | ForEach-Object { "$_" } | Out-String
    return [pscustomobject]@{ Code = $LASTEXITCODE; Text = $text }
}

function Get-TreeDigest {
    param([string]$Root)
    if (-not (Test-Path -LiteralPath $Root)) { return @() }
    $prefix = (Resolve-Path -LiteralPath $Root).ProviderPath.TrimEnd('\') + '\'
    @(Get-ChildItem -LiteralPath $Root -Recurse -File | Sort-Object FullName | ForEach-Object {
        "$((Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant())  $($_.FullName.Substring($prefix.Length))"
    })
}

# ------------------------------------------------------------------ width --
$r = Invoke-Call 'powershell.exe' @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File',
    (Join-Path $PSScriptRoot 'validate-package.ps1'), '-Path', $SevenZip, '-Architecture', 'x64', '-ImageOnly')
Check 'helper is an x64 image (machine 0x8664, PE32+)' ($r.Code -eq 0 -and $r.Text -match 'image architecture PASS \(1 image\(s\), x64\)') $r.Text
$banner = Invoke-Line $SevenZip 'i'
$version = ([regex]::Match($banner.Text, '7-Zip[^\r\n]*')).Value
Check 'helper starts on its own and names its build' ($banner.Code -eq 0 -and $version -ne '') $banner.Text
Write-Host "      $version"

# ----------------------------------------------------- synthetic sources --
$srcRoot = Join-Path $WorkDir 'source'
$members = [ordered]@{
    'Synthetic Source\Media\Bundle One\tex_a.bin' = 4096
    'Synthetic Source\Media\Bundle One\tex_b.rba' = 1500
    'Synthetic Source\Media\Bundle Two\tex_c.bin' = 70000
    'Synthetic Source\Media\Other\notes.txt'      = 64
    'Synthetic Source\Game\default.xex'           = 9000
}
$rng = New-Object System.Random 196
foreach ($m in $members.Keys) {
    $path = Join-Path $srcRoot $m
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $path) | Out-Null
    $bytes = New-Object byte[] $members[$m]
    $rng.NextBytes($bytes)
    [IO.File]::WriteAllBytes($path, $bytes)
}
$creator = if ($Reference) { $Reference } else { $SevenZip }
$archiveDir = Join-Path $WorkDir 'archive folder'
New-Item -ItemType Directory -Path $archiveDir | Out-Null
$archive = Join-Path $archiveDir 'Synthetic Remaster.7z'
Push-Location -LiteralPath $srcRoot
try { $r = Invoke-Call $creator @('a', '-t7z', $archive, 'Synthetic Source', '-bso0', '-bsp0') } finally { Pop-Location }
Check "synthetic archive created by $(Split-Path -Leaf $creator)" ($r.Code -eq 0 -and (Test-Path -LiteralPath $archive)) $r.Text
$bad = Join-Path $archiveDir 'Not An Archive.7z'
[IO.File]::WriteAllText($bad, ("plain text, not a 7z archive`n" * 40), (New-Object Text.UTF8Encoding($false)))
$missing = Join-Path $archiveDir 'Missing.7z'

# Every run below is repeated for the reference when one is given; results
# are compared afterwards.
$programs = [ordered]@{ helper = $SevenZip }
if ($Reference) { $programs.reference = $Reference }
$results = @{}
foreach ($name in $programs.Keys) {
    $sz = $programs[$name]
    $res = @{}

    # setup: Exec('{tmp}\7z.exe', 'l "<archive>" -ba') must exit 0 only for a readable archive
    $res.setupGood = Invoke-Line $sz ('l "' + $archive + '" -ba')
    $res.setupBad = Invoke-Line $sz ('l "' + $bad + '" -ba')
    $res.setupMissing = Invoke-Line $sz ('l "' + $missing + '" -ba')

    # converters: index
    $index = & $sz l $archive -slt -ba | Select-String -SimpleMatch 'Path = '
    $res.indexCode = $LASTEXITCODE
    $res.paths = @($index | ForEach-Object { $_.Line.Substring($_.Line.IndexOf('Path = ') + 7) } | Sort-Object)

    # converters: list extraction of the bundle members
    $wanted = @($res.paths | Where-Object { $_.EndsWith('.bin') -or $_.EndsWith('.rba') })
    $res.wanted = $wanted
    $list = Join-Path $WorkDir "include-$name.txt"
    ($wanted | Sort-Object -Unique) | Set-Content -LiteralPath $list -Encoding ascii
    $scratch = Join-Path $WorkDir "x-list-$name"
    New-Item -ItemType Directory -Force -Path $scratch | Out-Null
    & $sz x $archive "-o$scratch" "@$list" -y -bso0 -bsp0 | Out-Null
    $res.listCode = $LASTEXITCODE
    $res.listTree = Get-TreeDigest $scratch
    $badScratch = Join-Path $WorkDir "x-list-bad-$name"
    New-Item -ItemType Directory -Force -Path $badScratch | Out-Null
    & $sz x $bad "-o$badScratch" "@$list" -y -bso0 -bsp0 2>$null | Out-Null
    $res.listBadCode = $LASTEXITCODE

    # converters: the one executable, extracted with its path
    $exes = @($res.paths | Where-Object { $_.ToLowerInvariant().EndsWith('\default.xex') -or $_.ToLowerInvariant() -eq 'default.xex' })
    $res.exeCount = $exes.Count
    $envScratch = Join-Path $WorkDir "x-one-$name"
    New-Item -ItemType Directory -Force -Path $envScratch | Out-Null
    if ($exes.Count -eq 1) {
        & $sz x $archive "-o$envScratch" $exes[0] -y -bso0 -bsp0 | Out-Null
        $res.oneCode = $LASTEXITCODE
        $res.oneExists = Test-Path -LiteralPath (Join-Path $envScratch $exes[0])
    } else { $res.oneCode = -1; $res.oneExists = $false }
    $res.oneTree = Get-TreeDigest $envScratch

    # runtime builder form: e (flat) of one member
    $eDir = Join-Path $WorkDir "e-one-$name"
    New-Item -ItemType Directory -Force -Path $eDir | Out-Null
    & $sz e $archive "-o$eDir" 'Synthetic Source\Media\Other\notes.txt' -y -bso0 -bsp0 | Out-Null
    $res.eCode = $LASTEXITCODE
    $res.eTree = Get-TreeDigest $eDir
    $results[$name] = $res
}

$h = $results.helper
$expectedFiles = @($members.Keys | Sort-Object)
$expectedDirs = @('Synthetic Source', 'Synthetic Source\Game', 'Synthetic Source\Media', 'Synthetic Source\Media\Bundle One',
                  'Synthetic Source\Media\Bundle Two', 'Synthetic Source\Media\Other')
$srcDigest = @{}
foreach ($m in $members.Keys) { $srcDigest[$m] = (Get-FileHash -LiteralPath (Join-Path $srcRoot $m) -Algorithm SHA256).Hash.ToLowerInvariant() }
function Get-Expected { param([string[]]$Names, [switch]$Flat)
    @($Names | Sort-Object | ForEach-Object { "$($srcDigest[$_])  $(if ($Flat) { Split-Path -Leaf $_ } else { $_ })" }) }

Check "setup listing check: readable archive exits 0" ($h.setupGood.Code -eq 0 -and $h.setupGood.Text -match 'tex_c\.bin') "exit $($h.setupGood.Code)`n$($h.setupGood.Text)"
Check "setup listing check: unreadable .7z exits non-zero" ($h.setupBad.Code -ne 0) "exit $($h.setupBad.Code)"
Check "setup listing check: missing file exits non-zero" ($h.setupMissing.Code -ne 0) "exit $($h.setupMissing.Code)"
Check 'converter index: exit 0 and every file and folder named once' ($h.indexCode -eq 0 -and
    (($h.paths -join '|') -ceq ((@($expectedFiles + $expectedDirs) | Sort-Object) -join '|'))) ($h.paths -join "`n")
Check 'converter list extraction: exit 0, exactly the 3 bundle members, bytes equal' ($h.listCode -eq 0 -and $h.wanted.Count -eq 3 -and
    (($h.listTree -join '|') -ceq ((Get-Expected $h.wanted) -join '|'))) ($h.listTree -join "`n")
Check 'converter list extraction: unreadable archive exits non-zero' ($h.listBadCode -ne 0) "exit $($h.listBadCode)"
Check 'converter single extraction: default.xex at its archive path, bytes equal, nothing else' ($h.exeCount -eq 1 -and $h.oneCode -eq 0 -and
    $h.oneExists -and (($h.oneTree -join '|') -ceq ((Get-Expected @('Synthetic Source\Game\default.xex')) -join '|'))) ($h.oneTree -join "`n")
Check 'runtime-builder e: one member, flat, bytes equal' ($h.eCode -eq 0 -and
    (($h.eTree -join '|') -ceq ((Get-Expected @('Synthetic Source\Media\Other\notes.txt') -Flat) -join '|'))) ($h.eTree -join "`n")

# setup is a 32-bit process: start the listing check from a WoW64 parent
$wow = Join-Path $env:SystemRoot 'SysWOW64\WindowsPowerShell\v1.0\powershell.exe'
$child = Join-Path $WorkDir 'wow64-parent.ps1'
[IO.File]::WriteAllText($child, @'
param([string]$Program, [string]$Archive, [string]$Out)
$p = Start-Process -FilePath $Program -ArgumentList ('l "' + $Archive + '" -ba') -NoNewWindow -Wait -PassThru -RedirectStandardOutput $Out -RedirectStandardError ($Out + '.err')
"parent64=$([Environment]::Is64BitProcess) exit=$($p.ExitCode)"
'@, (New-Object Text.UTF8Encoding($false)))
foreach ($case in @(@{ Name = 'readable'; Archive = $archive; Zero = $true }, @{ Name = 'unreadable'; Archive = $bad; Zero = $false })) {
    $o = Join-Path $WorkDir "wow64-$($case.Name).out"
    $text = & $wow -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $child -Program $SevenZip -Archive $case.Archive -Out $o 2>&1 | Out-String
    $m = [regex]::Match($text, 'parent64=(\w+) exit=(-?\d+)')
    $ok = $m.Success -and $m.Groups[1].Value -eq 'False' -and (($m.Groups[2].Value -eq '0') -eq $case.Zero)
    Check "setup listing check from a 32-bit parent: $($case.Name) archive exits $(if ($case.Zero) { '0' } else { 'non-zero' })" $ok $text
}

if ($Reference) {
    $f = $results.reference
    Check 'reference agrees: setup listing exit codes' (($h.setupGood.Code -eq $f.setupGood.Code) -and
        (($h.setupBad.Code -ne 0) -eq ($f.setupBad.Code -ne 0)) -and (($h.setupMissing.Code -ne 0) -eq ($f.setupMissing.Code -ne 0))) (
        "helper $($h.setupGood.Code)/$($h.setupBad.Code)/$($h.setupMissing.Code) reference $($f.setupGood.Code)/$($f.setupBad.Code)/$($f.setupMissing.Code)")
    Check 'reference agrees: setup listing text' ($h.setupGood.Text -ceq $f.setupGood.Text) "helper:`n$($h.setupGood.Text)`nreference:`n$($f.setupGood.Text)"
    Check 'reference agrees: converter index paths' (($h.paths -join '|') -ceq ($f.paths -join '|')) ''
    Check 'reference agrees: list, single and e extraction trees' ((($h.listTree -join '|') -ceq ($f.listTree -join '|')) -and
        (($h.oneTree -join '|') -ceq ($f.oneTree -join '|')) -and (($h.eTree -join '|') -ceq ($f.eTree -join '|'))) ''
    Check 'reference agrees: unreadable archive refused by list extraction' (($h.listBadCode -ne 0) -eq ($f.listBadCode -ne 0)) ''
}

Write-Host ''
Write-Host ("xbla 7-Zip helper test: {0} passed, {1} failed (helper {2}; work dir {3})" -f $script:passed, $script:failed, $SevenZip, $WorkDir)
if ($script:failed -gt 0) { exit 1 }
exit 0
