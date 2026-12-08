<#
Checks the public stable release and hands a verified installer to Windows.
The launcher runs this script; players do not need a command prompt.
An update is installable only when both this launcher and the downloaded
installer have valid Authenticode signatures from the same publisher.

-ResultFile names an EXISTING file that receives one line saying how the check
stands: "unsigned", "current <version>", "no-installer <version>", "asking
<version>" (while the question is open), "declined <version>", "downloading
<version> <partial file>" (after the player accepted), "started <version>" or
"error". The launcher shows it on its Updates page and uses the phase to
decide what closing or cancelling may stop. The file is never created here: a
launcher that has let go of the check deletes it, and nothing more is written.
The exit codes are unchanged: 10 when a verified installer was started, 1 on
an error, 0 otherwise.
#>
[CmdletBinding()]
param([switch]$Quiet, [switch]$AcceptUpdate, [string]$ResultFile)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms

function Tell([string]$message, [string]$title = 'Sightline Updates') {
    if (-not $Quiet) {
        [System.Windows.Forms.MessageBox]::Show(
            $message, $title, 'OK', 'Information',
            [System.Windows.Forms.MessageBoxOptions]::DefaultDesktopOnly) | Out-Null
    }
}

function Report([string]$line) {
    if ($ResultFile) {
        try {
            $stream = [System.IO.File]::Open($ResultFile, 'Open', 'Write', 'ReadWrite, Delete')
            try {
                $bytes = [System.Text.Encoding]::UTF8.GetBytes($line)
                $stream.SetLength(0)
                $stream.Write($bytes, 0, $bytes.Length)
            } finally { $stream.Dispose() }
        } catch { }
    }
}

try {
    $app = Split-Path -Parent $PSScriptRoot
    $launcher = Join-Path $app 'Sightline.exe'
    $localSignature = Get-AuthenticodeSignature -LiteralPath $launcher
    if ($localSignature.Status -ne 'Valid' -or -not $localSignature.SignerCertificate) {
        Report 'unsigned'
        Tell 'Automatic installation is available after a signed Sightline installer is published. This local preview is unsigned.'
        exit 0
    }
    $versionFile = Join-Path $app 'VERSION.txt'
    $versionRow = @(Get-Content -LiteralPath $versionFile | Where-Object { $_ -match '^version\s+(\d+\.\d+\.\d+)\s*$' })
    if ($versionRow.Count -ne 1 -or $versionRow[0] -notmatch '^version\s+(\d+\.\d+\.\d+)\s*$') {
        throw 'The installed version record is missing or invalid.'
    }
    $current = [version]$Matches[1]

    $headers = @{ 'User-Agent' = 'Sightline-Updater'; 'Accept' = 'application/vnd.github+json' }
    $release = Invoke-RestMethod -Uri 'https://api.github.com/repos/mscrnt/Sightline/releases/latest' `
        -Headers $headers -TimeoutSec 12
    if ($release.draft -or $release.prerelease -or $release.tag_name -notmatch '^v(\d+\.\d+\.\d+)$') {
        throw 'The public release record is not a stable Sightline version.'
    }
    $next = [version]$release.tag_name.Substring(1)
    if ($next -le $current) {
        Report "current $current"
        Tell "Sightline $current is up to date."
        exit 0
    }
    $assetName = "Sightline-v$next-setup.exe"
    $assets = @($release.assets | Where-Object { $_.name -ceq $assetName })
    if ($assets.Count -ne 1) {
        Report "no-installer $next"
        Tell "Sightline $next is available, but it has no installer yet. Please check again later."
        exit 0
    }
    $asset = $assets[0]
    $expectedUrl = "https://github.com/mscrnt/Sightline/releases/download/v$next/$assetName"
    if ($asset.browser_download_url -cne $expectedUrl -or
        $asset.digest -notmatch '^sha256:([a-fA-F0-9]{64})$') {
        throw 'The public installer record has an unexpected URL or checksum.'
    }
    $expectedHash = $asset.digest.Substring(7)
    $answer = if ($AcceptUpdate) { 'Yes' } else {
        Report "asking $next"
        [System.Windows.Forms.MessageBox]::Show(
            "Sightline $next is available. Download and install it now? Your game file and saves stay in place.",
            'Sightline Updates', 'YesNo', 'Question',
            [System.Windows.Forms.MessageBoxOptions]::DefaultDesktopOnly)
    }
    if ($answer -ne 'Yes') {
        Report "declined $next"
        exit 0
    }

    $updates = Join-Path $env:LOCALAPPDATA 'sightline\updates'
    New-Item -ItemType Directory -Force -Path $updates | Out-Null
    $installer = Join-Path $updates $assetName
    $partial = Join-Path $updates ("Sightline-$([guid]::NewGuid().ToString('N')).download.exe")
    # Named before it exists, so a launcher that stops the download can
    # remove what was written.
    Report "downloading $next $partial"
    try {
        Invoke-WebRequest -Uri $expectedUrl -OutFile $partial -Headers $headers -TimeoutSec 120
        $actualHash = (Get-FileHash -LiteralPath $partial -Algorithm SHA256).Hash
        if ($actualHash -ine $expectedHash) { throw 'The downloaded installer failed its checksum check.' }
        $candidateSignature = Get-AuthenticodeSignature -LiteralPath $partial
        if ($candidateSignature.Status -ne 'Valid' -or -not $candidateSignature.SignerCertificate -or
            $candidateSignature.SignerCertificate.Subject -cne $localSignature.SignerCertificate.Subject) {
            throw 'The downloaded installer is not signed by the installed Sightline publisher.'
        }
        Move-Item -LiteralPath $partial -Destination $installer -Force
    } finally {
        if (Test-Path -LiteralPath $partial) { Remove-Item -LiteralPath $partial -Force }
    }
    Start-Process -FilePath $installer -WorkingDirectory $updates
    Report "started $next"
    exit 10
} catch {
    Report 'error'
    if (-not $Quiet) {
        [System.Windows.Forms.MessageBox]::Show(
            "Sightline could not check or install an update. $($_.Exception.Message)",
            'Sightline Updates', 'OK', 'Error',
            [System.Windows.Forms.MessageBoxOptions]::DefaultDesktopOnly) | Out-Null
    }
    exit 1
}
