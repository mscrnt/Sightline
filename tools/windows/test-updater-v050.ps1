<#
.SYNOPSIS
    Run the exact v0.5.0-tagged update checker against offline release fixtures.

.DESCRIPTION
    Installed v0.5.0 copies run the updater shipped at the v0.5.0 tag, not the
    working tree's. This test exports that script from Git by its pinned blob
    id, checks that the tag still resolves to the same blob, and runs it in a
    child PowerShell under build\updater-test with:
      - Invoke-RestMethod and Invoke-WebRequest replaced by functions that read
        a local release record and copy a local installer, logging each URI;
      - Start-Process replaced by a function that only records its arguments;
      - the default .NET proxy pointed at a closed local port, so an HTTP call
        that escaped the stubs would fail instead of reaching the network;
      - LOCALAPPDATA redirected, per case, to a fresh folder inside the scratch
        folder. The harness creates folders and files only; it deletes nothing.
    The child refuses to start the updater unless all three commands resolve to
    the stub functions. Authenticode checks are real, so the launcher and
    installer fixtures must be validly signed by one publisher; the signed
    v0.5.0 setup stands in for a v0.6.0 installer.

    This is offline evidence for the tagged script's release-record decisions.
    It is not a signed v0.6.0 upgrade, does not start any installer, and is not
    the network smoke test against a published release. Windows' own
    certificate chain and revocation lookups during Get-AuthenticodeSignature
    are not intercepted.

    -MutationControl applies one named edit to the exported script after the
    pin check. Every mutation must make the run fail; a mutated run is a
    control for this harness, never evidence for the shipped script.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$SignedLauncherPath,
    [Parameter(Mandatory = $true)][string]$SignedInstallerPath,
    [ValidateSet('', 'accept-draft', 'accept-prerelease', 'skip-digest', 'skip-url', 'ignore-version', 'name-ignore-case')]
    [string]$MutationControl = ''
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$tagPath = 'v0.5.0:tools/windows/launcher/update-sightline.ps1'
$pinnedBlob = '9a09d12d0f0c0c107d70b9344f8fe1ef487e1cb2'
$installed = '0.5.0'
$next = '0.6.0'

function Invoke-Git([string[]]$GitArgs) {
    $out = & git -C $repo @GitArgs
    if ($LASTEXITCODE -ne 0) { throw "git $($GitArgs -join ' ') failed with exit $LASTEXITCODE." }
    return "$out".Trim()
}

$launcher = (Resolve-Path -LiteralPath $SignedLauncherPath).ProviderPath
$installer = (Resolve-Path -LiteralPath $SignedInstallerPath).ProviderPath
$launcherSig = Get-AuthenticodeSignature -LiteralPath $launcher
$installerSig = Get-AuthenticodeSignature -LiteralPath $installer
if ($launcherSig.Status -ne 'Valid' -or $installerSig.Status -ne 'Valid' -or
    -not $launcherSig.SignerCertificate -or
    $launcherSig.SignerCertificate.Subject -cne $installerSig.SignerCertificate.Subject) {
    throw 'The test needs a valid, same-publisher launcher and installer.'
}

$tagBlob = Invoke-Git @('rev-parse', '--verify', $tagPath)
if ($tagBlob -cne $pinnedBlob) { throw "$tagPath is $tagBlob, not the pinned $pinnedBlob." }

$root = Join-Path $repo ('build\updater-test\v050-' + [guid]::NewGuid().ToString('N'))
if (Test-Path -LiteralPath $root) { throw "Scratch folder $root already exists." }
$app = Join-Path $root 'app'
$tools = Join-Path $app 'tools'
New-Item -ItemType Directory -Path $tools | Out-Null
$updater = Join-Path $tools 'update-sightline.ps1'

# Export the blob byte for byte (PowerShell's own pipeline would re-encode it).
$psi = New-Object System.Diagnostics.ProcessStartInfo 'git'
$psi.Arguments = "-C `"$repo`" cat-file blob $pinnedBlob"
$psi.UseShellExecute = $false
$psi.RedirectStandardOutput = $true
$gitProc = [System.Diagnostics.Process]::Start($psi)
$sink = [System.IO.File]::Create($updater)
try { $gitProc.StandardOutput.BaseStream.CopyTo($sink) } finally { $sink.Dispose() }
$gitProc.WaitForExit()
if ($gitProc.ExitCode -ne 0) { throw "git cat-file exited $($gitProc.ExitCode)." }
$exported = Invoke-Git @('hash-object', '--no-filters', '--', $updater)
if ($exported -cne $pinnedBlob) { throw "The exported updater hashes to $exported, not $pinnedBlob." }
Write-Output "tagged updater: $tagPath = $pinnedBlob, exported byte-exact"

if ($MutationControl) {
    $mutations = @{
        'accept-draft'      = @('$release.draft -or ', '')
        'accept-prerelease' = @('$release.prerelease -or ', '')
        'skip-digest'       = @('if ($actualHash -ine $expectedHash) {', 'if ($false) {')
        'skip-url'          = @('$asset.browser_download_url -cne $expectedUrl -or', '$false -or')
        'ignore-version'    = @('if ($next -le $current) {', 'if ($false) {')
        'name-ignore-case'  = @('$_.name -ceq $assetName', '$_.name -ieq $assetName')
    }
    $text = [System.IO.File]::ReadAllText($updater)
    $from, $to = $mutations[$MutationControl]
    if (-not $text.Contains($from)) { throw "Mutation anchor for $MutationControl not found." }
    [System.IO.File]::WriteAllText($updater, $text.Replace($from, $to))
    Write-Output "MUTATION CONTROL $MutationControl applied: this run must fail and is not evidence."
}

Copy-Item -LiteralPath $launcher -Destination (Join-Path $app 'Sightline.exe')
[System.IO.File]::WriteAllText((Join-Path $app 'VERSION.txt'), "version            $installed`n")
$fixtureInstaller = Join-Path $root 'signed-installer.fixture'
Copy-Item -LiteralPath $installer -Destination $fixtureInstaller
$hash = (Get-FileHash -LiteralPath $fixtureInstaller -Algorithm SHA256).Hash.ToLowerInvariant()

$child = Join-Path $root 'run-case.ps1'
@'
param($Updater, $ReleaseFixture, $InstallerFixture, $CallLog, $LocalData)
$env:LOCALAPPDATA = $LocalData
[System.Net.WebRequest]::DefaultWebProxy = New-Object System.Net.WebProxy('http://127.0.0.1:9')
function Invoke-RestMethod {
    param($Uri, $Headers, $TimeoutSec)
    Add-Content -LiteralPath $CallLog -Value "rest $Uri"
    Get-Content -LiteralPath $ReleaseFixture -Raw | ConvertFrom-Json
}
function Invoke-WebRequest {
    param($Uri, $OutFile, $Headers, $TimeoutSec)
    Add-Content -LiteralPath $CallLog -Value "web $Uri"
    Copy-Item -LiteralPath $InstallerFixture -Destination $OutFile
}
function Start-Process {
    param($FilePath, $WorkingDirectory)
    Add-Content -LiteralPath $CallLog -Value "start $FilePath"
}
foreach ($name in 'Invoke-RestMethod', 'Invoke-WebRequest', 'Start-Process') {
    if ((Get-Command $name).CommandType -ne 'Function') { exit 99 }
}
& $Updater -Quiet -AcceptUpdate
exit $LASTEXITCODE
'@ | Set-Content -LiteralPath $child -Encoding UTF8

$apiUrl = 'https://api.github.com/repos/mscrnt/Sightline/releases/latest'
$setupName = "Sightline-v$next-setup.exe"
$setupUrl = "https://github.com/mscrnt/Sightline/releases/download/v$next/$setupName"
$failures = New-Object System.Collections.Generic.List[string]

function New-Asset([string]$Name, [string]$Url, [string]$Digest) {
    @{ name = $Name; browser_download_url = $Url; digest = $Digest }
}
$decoys = @(
    (New-Asset "Sightline-v$next-win64.zip" "https://github.com/mscrnt/Sightline/releases/download/v$next/Sightline-v$next-win64.zip" ('sha256:' + 'a' * 64)),
    (New-Asset "Sightline-v$next-win64-portable.zip" "https://github.com/mscrnt/Sightline/releases/download/v$next/Sightline-v$next-win64-portable.zip" ('sha256:' + 'b' * 64)),
    (New-Asset "sightline-v$next-SETUP.exe" "https://github.com/mscrnt/Sightline/releases/download/v$next/sightline-v$next-SETUP.exe" ('sha256:' + 'c' * 64)),
    (New-Asset 'SHA256SUMS.txt' "https://github.com/mscrnt/Sightline/releases/download/v$next/SHA256SUMS.txt" ('sha256:' + 'd' * 64))
)
$goodSetup = New-Asset $setupName $setupUrl "sha256:$hash"

function Get-ScratchProcesses {
    @(Get-CimInstance Win32_Process | Where-Object { $_.ExecutablePath -and $_.ExecutablePath.StartsWith($root, [StringComparison]::OrdinalIgnoreCase) })
}

function Run-Case {
    param([string]$Name, [string]$Tag, [bool]$Draft = $false, [bool]$Prerelease = $false,
          [object[]]$Assets, [int]$ExpectedExit, [string[]]$ExpectedWeb = @(), [bool]$ExpectStart = $false)
    $log = Join-Path $root "$Name.calls.txt"
    $releaseFile = Join-Path $root "$Name.release.json"
    # Each case gets its own fresh LOCALAPPDATA, so nothing from an earlier case
    # is reused and the harness never deletes anything.
    $caseData = Join-Path $root "local-data-$Name"
    if (Test-Path -LiteralPath $caseData) { throw "Case folder $caseData already exists." }
    New-Item -ItemType Directory -Path $caseData | Out-Null
    $updates = Join-Path $caseData 'sightline\updates'
    @{ tag_name = $Tag; draft = $Draft; prerelease = $Prerelease; assets = @($Assets) } |
        ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $releaseFile -Encoding UTF8
    & "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -NonInteractive `
        -ExecutionPolicy Bypass -File $child $updater $releaseFile $fixtureInstaller $log $caseData
    $exit = $LASTEXITCODE
    $calls = @(if (Test-Path -LiteralPath $log) { Get-Content -LiteralPath $log })
    $problems = New-Object System.Collections.Generic.List[string]
    if ($exit -eq 99) { $problems.Add('a stub did not shadow its command; the updater was not run') }
    if ($exit -ne $ExpectedExit) { $problems.Add("exit $exit, expected $ExpectedExit") }
    $rest = @($calls | Where-Object { $_ -like 'rest *' })
    if ($rest.Count -ne 1 -or $rest[0] -cne "rest $apiUrl") { $problems.Add("release query calls: [$($rest -join '; ')]") }
    $web = @($calls | Where-Object { $_ -like 'web *' } | ForEach-Object { $_.Substring(4) })
    if (($web -join '|') -cne ($ExpectedWeb -join '|')) { $problems.Add("downloads: [$($web -join '; ')], expected [$($ExpectedWeb -join '; ')]") }
    $starts = @($calls | Where-Object { $_ -like 'start *' } | ForEach-Object { $_.Substring(6) })
    $expectedSetup = Join-Path $updates $setupName
    if ($ExpectStart) {
        if ($starts.Count -ne 1 -or $starts[0] -cne $expectedSetup) {
            $problems.Add("installer start: [$($starts -join '; ')], expected $expectedSetup")
        } elseif ((Get-FileHash -LiteralPath $expectedSetup -Algorithm SHA256).Hash.ToLowerInvariant() -cne $hash) {
            $problems.Add('the started installer is not the fixture installer')
        }
    } elseif ($starts.Count -ne 0) {
        $problems.Add("installer start requested: [$($starts -join '; ')]")
    }
    $left = @(if (Test-Path -LiteralPath $updates) { Get-ChildItem -LiteralPath $updates -File | ForEach-Object { $_.Name } })
    $expectedLeft = if ($ExpectStart) { @($setupName) } else { @() }
    if (($left -join '|') -cne ($expectedLeft -join '|')) { $problems.Add("files left in updates: [$($left -join '; ')]") }
    $procs = Get-ScratchProcesses
    if ($procs.Count) { $problems.Add("processes running from the scratch folder: $($procs.Count)") }
    if ($problems.Count) {
        $failures.Add($Name)
        Write-Output "$Name`: FAIL - $($problems -join '; ')"
    } else {
        Write-Output "$Name`: pass (exit $exit, downloads $($web.Count), installer starts $($starts.Count))"
    }
}

Run-Case -Name 'stable-offer' -Tag "v$next" -Assets ($decoys + $goodSetup) -ExpectedExit 10 -ExpectedWeb @($setupUrl) -ExpectStart $true
Run-Case -Name 'bad-digest' -Tag "v$next" -Assets ($decoys + (New-Asset $setupName $setupUrl ('sha256:' + '0' * 64))) -ExpectedExit 1 -ExpectedWeb @($setupUrl)
Run-Case -Name 'missing-asset' -Tag "v$next" -Assets $decoys -ExpectedExit 0
Run-Case -Name 'already-current' -Tag "v$installed" -Assets @((New-Asset "Sightline-v$installed-setup.exe" "https://github.com/mscrnt/Sightline/releases/download/v$installed/Sightline-v$installed-setup.exe" "sha256:$hash")) -ExpectedExit 0
Run-Case -Name 'draft' -Tag "v$next" -Draft $true -Assets ($decoys + $goodSetup) -ExpectedExit 1
Run-Case -Name 'prerelease' -Tag "v$next" -Prerelease $true -Assets ($decoys + $goodSetup) -ExpectedExit 1
Run-Case -Name 'wrong-url' -Tag "v$next" -Assets ($decoys + (New-Asset $setupName "https://example.invalid/v$next/$setupName" "sha256:$hash")) -ExpectedExit 1

Write-Output "Fixtures: $root"
if ($failures.Count) { throw "v0.5.0 updater fixture: $($failures.Count) case(s) failed: $($failures -join ', ')." }
Write-Output 'v0.5.0 updater fixture (offline decision logic): pass'
