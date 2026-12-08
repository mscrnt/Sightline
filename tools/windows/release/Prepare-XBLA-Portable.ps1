<# Prepare artwork from the player's own ROM and XBLA archive for portable Sightline. #>
[CmdletBinding()]
param([string]$Rom, [string]$Archive)

$ErrorActionPreference = 'Stop'
$portable = Split-Path -Parent $PSScriptRoot
$playerData = Join-Path $portable 'player-data'
$converter = Join-Path $portable 'tools\xbla\tools\windows\prepare-xbla.ps1'

function Pick-File([string]$Title, [string]$Filter) {
    Add-Type -AssemblyName System.Windows.Forms
    $dialog = New-Object System.Windows.Forms.OpenFileDialog
    $dialog.Title = $Title
    $dialog.Filter = $Filter
    $dialog.CheckFileExists = $true
    try {
        if ($dialog.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) {
            throw 'No file was selected; artwork was not changed.'
        }
        return $dialog.FileName
    } finally { $dialog.Dispose() }
}

if (-not $Rom) { $Rom = Pick-File 'Choose your GoldenEye 007 USA .z64 file' 'GoldenEye ROM (*.z64)|*.z64' }
if (-not $Archive) { $Archive = Pick-File 'Choose your XBLA artwork .7z archive' 'XBLA archive (*.7z)|*.7z' }
$Rom = (Resolve-Path -LiteralPath $Rom).ProviderPath
$Archive = (Resolve-Path -LiteralPath $Archive).ProviderPath
if ([IO.Path]::GetExtension($Rom) -ine '.z64' -or [IO.Path]::GetExtension($Archive) -ine '.7z') {
    throw 'Choose a .z64 ROM and a .7z XBLA archive.'
}
if (-not (Test-Path -LiteralPath $converter -PathType Leaf)) { throw 'The bundled XBLA converter is missing.' }
if ((Test-Path -LiteralPath $playerData) -and
    (((Get-Item -LiteralPath $playerData -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0)) {
    throw 'player-data is a linked folder; artwork preparation refused.'
}
New-Item -ItemType Directory -Force -Path $playerData | Out-Null
foreach ($relative in @('cache', 'cache\xbla-portable-control')) {
    $part = Join-Path $playerData $relative
    if ((Test-Path -LiteralPath $part) -and
        (((Get-Item -LiteralPath $part -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0)) {
        throw "A linked cache folder is in the way: $part"
    }
}
$token = [guid]::NewGuid().ToString('N')
$control = Join-Path $playerData ("cache\xbla-portable-control\run-$token")
New-Item -ItemType Directory -Force -Path $control | Out-Null
[IO.File]::WriteAllText((Join-Path $control 'promotion.token'), $token)
$powershell = Join-Path $PSHOME 'powershell.exe'
$arguments = @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File',
    $converter, '-Rom', $Rom, '-Archive', $Archive, '-PlayerData', $playerData,
    '-ControlDir', $control, '-Token', $token)
$controller = $null
$complete = $false
try {
    Write-Host 'Preparing XBLA artwork. This may take several minutes; the original files stay in place.'
    # Start-Process joins ArgumentList entries; quote every value so paths with
    # spaces survive as one argument in the child process.
    $quoted = @($arguments | ForEach-Object { '"' + $_ + '"' })
    $controller = Start-Process -FilePath $powershell -ArgumentList $quoted -PassThru -WindowStyle Hidden
    $lastStatus = ''
    while (-not $controller.HasExited) {
        $statusPath = Join-Path $control 'status.txt'
        if (Test-Path -LiteralPath $statusPath -PathType Leaf) {
            $status = @{}
            foreach ($line in (Get-Content -LiteralPath $statusPath)) {
                $parts = $line -split '\|', 2
                if ($parts.Count -eq 2) { $status[$parts[0]] = $parts[1] }
            }
            $summary = @($status.title, $status.detail, $status.eta, $status.elapsed) |
                Where-Object { $_ } | ForEach-Object { $_.Trim() }
            $summary = $summary -join ' | '
            if ($summary -and $summary -ne $lastStatus) { Write-Host $summary; $lastStatus = $summary }
        }
        Start-Sleep -Seconds 1
        $controller.Refresh()
    }
    $controller.WaitForExit()
    if ($controller.ExitCode -ne 0) {
        $log = Join-Path $control 'log.txt'
        if (Test-Path -LiteralPath $log) { Get-Content -LiteralPath $log -Tail 10 | ForEach-Object { Write-Host $_ } }
        throw "XBLA preparation failed (exit $($controller.ExitCode)). Details: $control"
    }
    $complete = $true
    Write-Host 'XBLA artwork is ready. Open Sightline.exe and choose XBLA in Starting presentation.'
} finally {
    if (-not $complete) {
        $promotion = Join-Path $control 'promotion.token'
        if (Test-Path -LiteralPath $promotion) {
            Move-Item -LiteralPath $promotion -Destination (Join-Path $control 'promotion.portable') -ErrorAction SilentlyContinue
        }
        [IO.File]::WriteAllText((Join-Path $control 'skip.request'), 'skip')
        if ($controller -and -not $controller.HasExited) { [void]$controller.WaitForExit(30000) }
    }
    if ($controller) { $controller.Dispose() }
}
