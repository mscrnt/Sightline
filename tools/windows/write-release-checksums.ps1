<#
.SYNOPSIS
    Write, or verify, the SHA-256 files that sit beside a Win64 release's assets.

.DESCRIPTION
    Run from an ordinary Windows PowerShell prompt:

        .\tools\windows\write-release-checksums.ps1 -Version X.Y.Z `
            -Asset <setup.exe>, <win64-portable.zip>, <win64.zip> -OutDir <new dir>

        .\tools\windows\write-release-checksums.ps1 -Version X.Y.Z `
            -Asset <the same three files> -VerifyDir <dir written above>

    THIS IS CHECKSUM GENERATION ONLY. It does not validate, sign, upload or
    approve anything; the packagers, validate-package.ps1 and
    verify-release-signatures.ps1 remain the gates for what the files contain.

    -Asset names exactly the three finished assets of a Win64 release, by path,
    and each basename must be exactly one of:

        Sightline-vX.Y.Z-setup.exe
        Sightline-vX.Y.Z-win64-portable.zip
        Sightline-vX.Y.Z-win64.zip

    Every one must be present once, as a non-empty file; a path that names no
    file, a second file with the same basename, a basename of another version,
    a preview name (for example Sightline-vX.Y.Z-preview-win64-portable.zip),
    or a Win32 name is refused before anything is written. A ZIP whose
    VERSION.txt records "package-mode LOCAL PREVIEW" is refused too, so a
    renamed local preview cannot be given release checksums. The installer is
    not opened. Versions below 0.6.0 are refused: v0.5.0 shipped Win32 asset
    names.

    WRITE (-OutDir) creates that directory, which must not exist yet, and
    writes into it, each file created new (never overwritten), UTF-8 without a
    BOM, LF line ends - the format of the published v0.5.0 files:

        <name>.sha256      one line: "<sha256>  <name>"
        SHA256SUMS.txt     one such line per asset, sorted by name (ordinal)

    Hashes are lowercase hex. The assets are hashed again after the files are
    written; if any changed meanwhile, the new directory is removed and the
    run fails. The same three files always produce the same bytes.

    VERIFY (-VerifyDir) recomputes every hash and checks that the directory
    holds exactly the four files WRITE would produce, byte for byte. Any
    difference - a changed asset, an edited line, an extra or missing line or
    file - is named and the exit code is 1.

    Exit 0 on success, 1 on any refusal or mismatch.
#>
[CmdletBinding(DefaultParameterSetName = 'Write')]
param(
    [Parameter(Mandatory = $true)][string]$Version,
    [Parameter(Mandatory = $true)][string[]]$Asset,
    [Parameter(Mandatory = $true, ParameterSetName = 'Write')][string]$OutDir,
    [Parameter(Mandatory = $true, ParameterSetName = 'Verify')][string]$VerifyDir
)

$ErrorActionPreference = 'Stop'
$utf8 = New-Object System.Text.UTF8Encoding($false)

function Stop-Checksums([string]$Why) {
    Write-Host "write-release-checksums: $Why"
    exit 1
}

function Get-Sha256Hex([string]$File) {
    $sha = [System.Security.Cryptography.SHA256]::Create()
    $fs = [System.IO.File]::OpenRead($File)
    try { $bytes = $sha.ComputeHash($fs) } finally { $fs.Dispose(); $sha.Dispose() }
    return (-join ($bytes | ForEach-Object { $_.ToString('x2') }))
}

# The VERSION.txt of a release ZIP's single top-level folder, or $null.
function Get-ZipVersionText([string]$File) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [System.IO.Compression.ZipFile]::OpenRead($File)
    try {
        foreach ($entry in $zip.Entries) {
            $name = $entry.FullName.Replace('\', '/')
            if ($name -match '^[^/]+/VERSION\.txt$') {
                $reader = New-Object System.IO.StreamReader($entry.Open())
                try { return $reader.ReadToEnd() } finally { $reader.Dispose() }
            }
        }
    } finally { $zip.Dispose() }
    return $null
}

# ------------------------------------------------------------- the inputs --

if ($Version -notmatch '^\d+\.\d+\.\d+$') { Stop-Checksums "-Version must be X.Y.Z (got '$Version')." }
if ([version]$Version -lt [version]'0.6.0') {
    Stop-Checksums "-Version $Version is below 0.6.0; this tool names only the Win64 release assets."
}
$expected = @("Sightline-v$Version-setup.exe", "Sightline-v$Version-win64-portable.zip", "Sightline-v$Version-win64.zip")

$byName = @{}
$named = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::Ordinal)
$problems = New-Object System.Collections.Generic.List[string]
foreach ($path in $Asset) {
    if (-not $path -or -not (Test-Path -LiteralPath $path -PathType Leaf)) {
        $problems.Add("no file at '$path'")
        continue
    }
    $item = Get-Item -LiteralPath $path
    $name = $item.Name
    if ($expected -cnotcontains $name) {
        $problems.Add(("'{0}' is not a release asset name for {1}; expected one of: {2}" -f $name, $Version, ($expected -join ', ')))
        continue
    }
    [void]$named.Add($name)
    if ($byName.ContainsKey($name)) {
        $problems.Add(("'{0}' is given twice ({1} and {2})" -f $name, $byName[$name].FullName, $item.FullName))
        continue
    }
    if ($item.Length -le 0) {
        $problems.Add("'$name' is empty")
        continue
    }
    $byName[$name] = $item
}
foreach ($name in $expected) {
    if (-not $named.Contains($name)) { $problems.Add("'$name' is missing") }
}
foreach ($name in @($byName.Keys)) {
    if ($name -notlike '*.zip') { continue }
    try {
        $text = Get-ZipVersionText $byName[$name].FullName
    } catch {
        $problems.Add("'$name' cannot be read as a ZIP: $($_.Exception.Message)")
        continue
    }
    if ($null -ne $text -and $text -match '(?m)^package-mode\s+LOCAL PREVIEW') {
        $problems.Add("'$name' is a local preview (its VERSION.txt says package-mode LOCAL PREVIEW)")
    }
}
if ($problems.Count -gt 0) {
    foreach ($p in $problems) { Write-Host "  refused: $p" }
    Stop-Checksums ("{0} problem(s) with -Asset; nothing written." -f $problems.Count)
}

# ------------------------------------------------------- the file content --

$names = [string[]]@($expected)
[Array]::Sort($names, [StringComparer]::Ordinal)
$hashes = @{}
foreach ($name in $names) { $hashes[$name] = Get-Sha256Hex $byName[$name].FullName }
$contents = [ordered]@{}
foreach ($name in $names) { $contents["$name.sha256"] = "$($hashes[$name])  $name`n" }
$contents['SHA256SUMS.txt'] = -join ($names | ForEach-Object { "$($hashes[$_])  $_`n" })

# ------------------------------------------------------------------ verify --

if ($PSCmdlet.ParameterSetName -eq 'Verify') {
    if (-not (Test-Path -LiteralPath $VerifyDir -PathType Container)) { Stop-Checksums "no directory at '$VerifyDir'." }
    $mismatch = New-Object System.Collections.Generic.List[string]
    $present = @(Get-ChildItem -LiteralPath $VerifyDir -Force | ForEach-Object Name)
    foreach ($extra in ($present | Where-Object { -not $contents.Contains($_) })) { $mismatch.Add("unexpected file '$extra'") }
    foreach ($file in $contents.Keys) {
        $p = Join-Path $VerifyDir $file
        if (-not (Test-Path -LiteralPath $p -PathType Leaf)) { $mismatch.Add("'$file' is missing"); continue }
        $actual = [Convert]::ToBase64String([System.IO.File]::ReadAllBytes($p))
        $want = [Convert]::ToBase64String($utf8.GetBytes($contents[$file]))
        if ($actual -cne $want) {
            $mismatch.Add(("'{0}' does not match the assets; expected:`n{1}" -f $file, $contents[$file].TrimEnd("`n")))
        }
    }
    if ($mismatch.Count -gt 0) {
        foreach ($m in $mismatch) { Write-Host "  MISMATCH: $m" }
        Stop-Checksums ("{0} mismatch(es) in {1}." -f $mismatch.Count, $VerifyDir)
    }
    foreach ($name in $names) { Write-Host "  $($hashes[$name])  $name" }
    Write-Host "write-release-checksums: VERIFIED $VerifyDir against $($names.Count) assets."
    exit 0
}

# ------------------------------------------------------------------- write --

$target = [System.IO.Path]::GetFullPath($OutDir)
if (Test-Path -LiteralPath $target) { Stop-Checksums "'$target' already exists; choose a fresh output directory." }
New-Item -ItemType Directory -Path $target | Out-Null
foreach ($file in $contents.Keys) {
    $bytes = $utf8.GetBytes($contents[$file])
    $fs = New-Object System.IO.FileStream((Join-Path $target $file), [System.IO.FileMode]::CreateNew,
                                          [System.IO.FileAccess]::Write)
    try { $fs.Write($bytes, 0, $bytes.Length) } finally { $fs.Dispose() }
}
$changed = @($names | Where-Object { (Get-Sha256Hex $byName[$_].FullName) -cne $hashes[$_] })
if ($changed.Count -gt 0) {
    Remove-Item -LiteralPath $target -Recurse -Force
    Stop-Checksums ("asset(s) changed while being hashed: {0}; the new directory was removed." -f ($changed -join ', '))
}
foreach ($name in $names) { Write-Host "  $($hashes[$name])  $name" }
Write-Host "write-release-checksums: wrote $($contents.Count) files to $target"
exit 0
