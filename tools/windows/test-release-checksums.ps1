<#
.SYNOPSIS
    Offline checks of write-release-checksums.ps1 with small synthetic assets.

.DESCRIPTION
    Creates three synthetic release assets (a byte blob named as the installer
    and two small ZIPs with a release-candidate VERSION.txt) under -WorkDir,
    a new folder below build\diag, and runs write-release-checksums.ps1 in
    fresh non-interactive child processes. It checks the written files against
    hashes computed here with Get-FileHash, the byte format of the published
    v0.5.0 checksum files (lowercase hex, two spaces, name, LF, no BOM, sorted
    by name), reproducibility, refusals before anything is written, and that
    -VerifyDir catches a tampered asset and edited, extra or missing checksum
    files. Nothing is signed, published, built or launched. Exit 0 when every
    check passes.
#>
[CmdletBinding()]
param([string]$WorkDir)

$ErrorActionPreference = 'Continue'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$buildRoot = (Resolve-Path -LiteralPath (Join-Path $repo 'build')).ProviderPath.TrimEnd('\')
if (-not $WorkDir) { $WorkDir = Join-Path $buildRoot ('diag\release-checksums-test-' + [guid]::NewGuid().ToString('N')) }
$WorkDir = [IO.Path]::GetFullPath($WorkDir).TrimEnd('\')
if (-not $WorkDir.StartsWith($buildRoot + '\diag\', [StringComparison]::OrdinalIgnoreCase)) {
    throw 'WorkDir must be below this repository build\diag folder.'
}
if (Test-Path -LiteralPath $WorkDir) { throw "WorkDir already exists; choose a fresh one: $WorkDir" }
New-Item -ItemType Directory -Path $WorkDir | Out-Null
Add-Type -AssemblyName System.IO.Compression.FileSystem
$utf8 = New-Object Text.UTF8Encoding($false)

$script:failed = 0
$script:passed = 0
function Check {
    param([string]$Name, [bool]$Ok, [string]$Detail)
    if ($Ok) { $script:passed++; Write-Host "ok    $Name" }
    else { $script:failed++; Write-Host "FAIL  $Name"; if ($Detail) { Write-Host ($Detail -replace '(?m)^', '      ') } }
}
# -Asset is an array, which -File cannot pass, so the child gets a -Command
# line with every value single-quoted; $Arguments alternates name and value,
# and a value holding commas is the -Asset list.
function Invoke-Sums {
    param([string[]]$Arguments)
    $q = { param($s) "'" + $s.Replace("'", "''") + "'" }
    $parts = @("& " + (& $q (Join-Path $PSScriptRoot 'write-release-checksums.ps1')))
    for ($i = 0; $i -lt $Arguments.Count; $i += 2) {
        $value = if ($Arguments[$i] -eq '-Asset') {
            (@($Arguments[$i + 1] -split ',') | ForEach-Object { & $q $_ }) -join ','
        } else { & $q $Arguments[$i + 1] }
        $parts += "$($Arguments[$i]) $value"
    }
    $command = ($parts -join ' ') + '; exit $LASTEXITCODE'
    $shell = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
    $text = & $shell -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command $command 2>&1 |
        ForEach-Object { "$_" } | Out-String
    return [pscustomobject]@{ Code = $LASTEXITCODE; Text = $text }
}
function New-Zip {
    param([string]$Path, [string]$Folder, [string]$VersionText)
    $tmp = Join-Path $WorkDir ('zipsrc-' + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Force -Path (Join-Path $tmp $Folder) | Out-Null
    [IO.File]::WriteAllText((Join-Path $tmp "$Folder\VERSION.txt"), $VersionText, $utf8)
    [IO.File]::WriteAllText((Join-Path $tmp "$Folder\README.txt"), "synthetic`n", $utf8)
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Path) | Out-Null
    [IO.Compression.ZipFile]::CreateFromDirectory($tmp, $Path)
}
function Hex { param([string]$P) return (Get-FileHash -LiteralPath $P -Algorithm SHA256).Hash.ToLowerInvariant() }

$v = '0.6.0'
$release = "Sightline release provenance`nversion            $v`npackage-mode       release candidate`n"
$preview = "Sightline release provenance`nversion            $v`npackage-mode       LOCAL PREVIEW - not a release`n"
$a = Join-Path $WorkDir 'assets'
New-Item -ItemType Directory -Path $a | Out-Null
$setup = Join-Path $a "Sightline-v$v-setup.exe"
$bytes = New-Object byte[] 4096
for ($i = 0; $i -lt $bytes.Length; $i++) { $bytes[$i] = [byte](($i * 37 + 11) % 256) }
[IO.File]::WriteAllBytes($setup, $bytes)
$portable = Join-Path $a "Sightline-v$v-win64-portable.zip"
New-Zip $portable "Sightline-v$v-win64-portable" $release
$raw = Join-Path $a "Sightline-v$v-win64.zip"
New-Zip $raw "Sightline-v$v-win64" $release
$assets = @($setup, $portable, $raw)

# ------------------------------------------------------------------ write --

$out1 = Join-Path $WorkDir 'out1'
$r = Invoke-Sums (@('-Version', $v, '-Asset') + @($assets -join ',') + @('-OutDir', $out1))
Check 'three correct assets are written' ($r.Code -eq 0 -and $r.Text -match 'wrote 4 files') $r.Text
$names = @("Sightline-v$v-setup.exe", "Sightline-v$v-win64-portable.zip", "Sightline-v$v-win64.zip")
$sums = -join ($names | ForEach-Object { "$(Hex (Join-Path $a $_))  $_`n" })
$sumsPath = Join-Path $out1 'SHA256SUMS.txt'
$written = if (Test-Path -LiteralPath $sumsPath) { [IO.File]::ReadAllBytes($sumsPath) } else { [byte[]]@() }
Check 'SHA256SUMS.txt holds the Get-FileHash hashes, sorted, LF, no BOM' (
    [Convert]::ToBase64String($written) -ceq [Convert]::ToBase64String($utf8.GetBytes($sums))) (
    "expected:`n$sums`nactual:`n" + $utf8.GetString($written))
$each = $true
foreach ($n in $names) {
    $p = Join-Path $out1 "$n.sha256"
    $want = "$(Hex (Join-Path $a $n))  $n`n"
    if (-not (Test-Path -LiteralPath $p) -or [IO.File]::ReadAllText($p) -cne $want) { $each = $false }
}
Check 'each <asset>.sha256 is one exact line' $each
Check 'the directory holds exactly four files' (@(Get-ChildItem -LiteralPath $out1 -Force).Count -eq 4)
$lens = $names | ForEach-Object { (Get-Item -LiteralPath (Join-Path $out1 "$_.sha256")).Length }
Check 'line format matches v0.5.0 (64 hex + 2 spaces + name + LF)' (
    (@($lens) -join ',') -eq (@($names | ForEach-Object { 64 + 2 + $_.Length + 1 }) -join ','))

$out2 = Join-Path $WorkDir 'out2'
$reordered = @($raw, $setup, $portable)
$r = Invoke-Sums (@('-Version', $v, '-Asset') + @($reordered -join ',') + @('-OutDir', $out2))
$same = $r.Code -eq 0
if ($same) {
    foreach ($f in Get-ChildItem -LiteralPath $out1) {
        if ((Hex $f.FullName) -cne (Hex (Join-Path $out2 $f.Name))) { $same = $false }
    }
}
Check 'a second run, assets in another order, is byte-identical' $same $r.Text

$sentinel = Join-Path $out1 'SHA256SUMS.txt'
$before = Hex $sentinel
$r = Invoke-Sums (@('-Version', $v, '-Asset') + @($assets -join ',') + @('-OutDir', $out1))
Check 'an existing output directory is refused and left as it was' ($r.Code -eq 1 -and
    $r.Text -match 'already exists; choose a fresh output directory' -and (Hex $sentinel) -ceq $before -and
    @(Get-ChildItem -LiteralPath $out1 -Force).Count -eq 4) $r.Text

# ---------------------------------------------------------------- refusals --

function Test-Refusal {
    param([string]$Name, [string[]]$AssetList, [string]$Pattern, [string]$Ver = $v)
    $o = Join-Path $WorkDir ('refused-' + [guid]::NewGuid().ToString('N'))
    $res = Invoke-Sums (@('-Version', $Ver, '-Asset') + @($AssetList -join ',') + @('-OutDir', $o))
    Check $Name ($res.Code -eq 1 -and $res.Text -match $Pattern -and -not (Test-Path -LiteralPath $o)) $res.Text
}

Test-Refusal 'a path that names no file is refused' @($setup, $portable, (Join-Path $a 'nothing-here.zip')) "no file at '.*nothing-here\.zip'"
Test-Refusal 'a missing asset is refused' @($setup, $portable) "'Sightline-v0\.6\.0-win64\.zip' is missing"
Test-Refusal 'the same file twice is refused' @($setup, $setup, $portable, $raw) "'Sightline-v0\.6\.0-setup\.exe' is given twice"
$dupDir = Join-Path $WorkDir 'dup'
New-Item -ItemType Directory -Path $dupDir | Out-Null
Copy-Item -LiteralPath $raw -Destination $dupDir
Test-Refusal 'two files with one basename are refused' @($setup, $portable, $raw, (Join-Path $dupDir "Sightline-v$v-win64.zip")) "'Sightline-v0\.6\.0-win64\.zip' is given twice"

$odd = Join-Path $WorkDir 'odd'
New-Item -ItemType Directory -Path $odd | Out-Null
$wrongVer = Join-Path $odd 'Sightline-v0.5.9-setup.exe'
[IO.File]::WriteAllBytes($wrongVer, $bytes)
Test-Refusal 'another version''s name is refused' @($wrongVer, $portable, $raw) "'Sightline-v0\.5\.9-setup\.exe' is not a release asset name for 0\.6\.0"
$previewName = Join-Path $odd "Sightline-v$v-preview-win64-portable.zip"
Copy-Item -LiteralPath $portable -Destination $previewName
Test-Refusal 'a preview name is refused' @($setup, $previewName, $raw) "'Sightline-v0\.6\.0-preview-win64-portable\.zip' is not a release asset name"
$win32Name = Join-Path $odd "Sightline-v$v-win32.zip"
Copy-Item -LiteralPath $raw -Destination $win32Name
Test-Refusal 'a Win32 name is refused' @($setup, $portable, $win32Name) "'Sightline-v0\.6\.0-win32\.zip' is not a release asset name"
$renamed = Join-Path $odd 'renamed'
New-Zip (Join-Path $renamed "Sightline-v$v-win64-portable.zip") "Sightline-v$v-preview-win64-portable" $preview
Test-Refusal 'a local preview renamed to the release name is refused' @($setup, (Join-Path $renamed "Sightline-v$v-win64-portable.zip"), $raw) 'is a local preview \(its VERSION\.txt says package-mode LOCAL PREVIEW\)'
$empty = Join-Path $odd 'empty'
New-Item -ItemType Directory -Path $empty | Out-Null
[IO.File]::WriteAllBytes((Join-Path $empty "Sightline-v$v-setup.exe"), [byte[]]@())
Test-Refusal 'an empty asset is refused' @((Join-Path $empty "Sightline-v$v-setup.exe"), $portable, $raw) "'Sightline-v0\.6\.0-setup\.exe' is empty"
$notZip = Join-Path $odd 'notzip'
New-Item -ItemType Directory -Path $notZip | Out-Null
[IO.File]::WriteAllBytes((Join-Path $notZip "Sightline-v$v-win64.zip"), $bytes)
Test-Refusal 'a .zip that is not a ZIP is refused' @($setup, $portable, (Join-Path $notZip "Sightline-v$v-win64.zip")) "'Sightline-v0\.6\.0-win64\.zip' cannot be read as a ZIP"
Test-Refusal 'a version below 0.6.0 is refused' @($setup, $portable, $raw) 'is below 0\.6\.0' '0.5.0'
Test-Refusal 'a malformed version is refused' @($setup, $portable, $raw) '-Version must be X\.Y\.Z' '0.6'

# ----------------------------------------------------------------- verify --

$r = Invoke-Sums (@('-Version', $v, '-Asset') + @($assets -join ',') + @('-VerifyDir', $out1))
Check 'the written directory verifies' ($r.Code -eq 0 -and $r.Text -match 'VERIFIED') $r.Text

$tamperDir = Join-Path $WorkDir 'tamper'
New-Item -ItemType Directory -Path $tamperDir | Out-Null
$tSetup = Join-Path $tamperDir "Sightline-v$v-setup.exe"
Copy-Item -LiteralPath $setup -Destination $tSetup
$tb = [IO.File]::ReadAllBytes($tSetup); $tb[100] = [byte]($tb[100] -bxor 1); [IO.File]::WriteAllBytes($tSetup, $tb)
$r = Invoke-Sums (@('-Version', $v, '-Asset') + @((@($tSetup, $portable, $raw)) -join ',') + @('-VerifyDir', $out1))
Check 'a one-bit change to an asset fails verification, naming its files' ($r.Code -eq 1 -and
    $r.Text -match "MISMATCH: 'Sightline-v0\.6\.0-setup\.exe\.sha256'" -and $r.Text -match "MISMATCH: 'SHA256SUMS\.txt'" -and
    $r.Text -notmatch "MISMATCH: 'Sightline-v0\.6\.0-win64\.zip\.sha256'") $r.Text

function Copy-Out([string]$Name) {
    $d = Join-Path $WorkDir $Name
    Copy-Item -LiteralPath $out1 -Destination $d -Recurse
    return $d
}
$edited = Copy-Out 'edited-name'
$p = Join-Path $edited 'SHA256SUMS.txt'
[IO.File]::WriteAllText($p, ([IO.File]::ReadAllText($p)).Replace("Sightline-v$v-win64.zip", "Sightline-v$v-win32.zip"), $utf8)
$r = Invoke-Sums (@('-Version', $v, '-Asset') + @($assets -join ',') + @('-VerifyDir', $edited))
Check 'a renamed line in SHA256SUMS.txt fails verification' ($r.Code -eq 1 -and $r.Text -match "MISMATCH: 'SHA256SUMS\.txt'") $r.Text

$extra = Copy-Out 'extra-line'
$p = Join-Path $extra 'SHA256SUMS.txt'
[IO.File]::AppendAllText($p, ('0' * 64) + "  Sightline-v$v-win32.zip`n", $utf8)
$r = Invoke-Sums (@('-Version', $v, '-Asset') + @($assets -join ',') + @('-VerifyDir', $extra))
Check 'an extra line in SHA256SUMS.txt fails verification' ($r.Code -eq 1 -and $r.Text -match "MISMATCH: 'SHA256SUMS\.txt'") $r.Text

$crlf = Copy-Out 'crlf'
$p = Join-Path $crlf "Sightline-v$v-win64.zip.sha256"
[IO.File]::WriteAllText($p, ([IO.File]::ReadAllText($p)).Replace("`n", "`r`n"), $utf8)
$r = Invoke-Sums (@('-Version', $v, '-Asset') + @($assets -join ',') + @('-VerifyDir', $crlf))
Check 'a CRLF line end fails verification' ($r.Code -eq 1 -and $r.Text -match "MISMATCH: 'Sightline-v0\.6\.0-win64\.zip\.sha256'") $r.Text

$missing = Copy-Out 'missing-file'
Remove-Item -LiteralPath (Join-Path $missing "Sightline-v$v-win64-portable.zip.sha256")
New-Item -ItemType File -Path (Join-Path $missing 'notes.txt') | Out-Null
$r = Invoke-Sums (@('-Version', $v, '-Asset') + @($assets -join ',') + @('-VerifyDir', $missing))
Check 'a missing checksum file and an unexpected file fail verification' ($r.Code -eq 1 -and
    $r.Text -match "MISMATCH: 'Sightline-v0\.6\.0-win64-portable\.zip\.sha256' is missing" -and
    $r.Text -match "MISMATCH: unexpected file 'notes\.txt'") $r.Text

Write-Host ''
Write-Host ("release checksums test: {0} passed, {1} failed (work dir {2})" -f $script:passed, $script:failed, $WorkDir)
if ($script:failed -gt 0) { exit 1 }
exit 0
