<#
.SYNOPSIS
    Check the portable XBLA helper's two-step pickers without showing a dialog.

.DESCRIPTION
    The helper asks for two files in a fixed order, and a title that named no
    step made the first picker indistinguishable from the second. These checks
    hold that wording in place and prove the explicit -Rom / -Archive path
    still skips both dialogs.

    Nothing here opens a window, and nothing reads a real ROM or a real XBLA
    archive: the argument paths are driven with small synthetic stand-ins whose
    only relevant property is their file extension. The dialog configuration is
    read by building the real dialog objects through the helper's own internal
    function, taken from the helper's source by its AST, and never showing
    them.

    Checks that assert the ABSENCE of something are only worth as much as
    their ability to fail, so -HelperPath points the same checks at a
    deliberately broken copy as a control. It changes nothing about the helper
    itself and is not a parameter of the helper.
#>
[CmdletBinding()]
param([string]$OutDir, [string]$HelperPath)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$helper = if ($HelperPath) { (Resolve-Path -LiteralPath $HelperPath).ProviderPath }
          else { Join-Path $PSScriptRoot 'release\Prepare-XBLA-Portable.ps1' }
$shim = Join-Path $PSScriptRoot 'release\Prepare-XBLA-Portable.cmd'
$packager = Join-Path $PSScriptRoot 'build-portable-preview.ps1'

if (-not $OutDir) {
    $OutDir = Join-Path $repo ('build\diag\r021-prepare-xbla\' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
}
# A fresh folder per run: earlier evidence is never written over or removed.
if (Test-Path -LiteralPath $OutDir) { throw "Refusing to reuse an existing run folder: $OutDir" }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$OutDir = (Resolve-Path -LiteralPath $OutDir).ProviderPath

$script:checks = 0
$script:failed = 0
function Test-Claim([string]$What, [bool]$Ok) {
    $script:checks++
    if ($Ok) { Write-Host "  ok   $What" }
    else { Write-Host "  FAIL $What"; $script:failed++ }
}

# ---------------------------------------------------------------- source/AST
$tokens = $null
$parseErrors = $null
$ast = [System.Management.Automation.Language.Parser]::ParseFile($helper, [ref]$tokens, [ref]$parseErrors)
Test-Claim 'the helper parses with no syntax errors' (@($parseErrors).Count -eq 0)
$text = [IO.File]::ReadAllText($helper)

$parameters = @($ast.ParamBlock.Parameters | ForEach-Object { $_.Name.VariablePath.UserPath })
Test-Claim 'the helper takes exactly -Rom and -Archive (no test-only switch)' (
    $parameters.Count -eq 2 -and $parameters -contains 'Rom' -and $parameters -contains 'Archive')

$wantedVars = @('ROM_STEP', 'ROM_FILTER', 'ARCHIVE_STEP', 'ARCHIVE_FILTER')
$assignments = @($ast.FindAll({
            param($node)
            $node -is [System.Management.Automation.Language.AssignmentStatementAst] -and
            $node.Left -is [System.Management.Automation.Language.VariableExpressionAst] -and
            $wantedVars -contains $node.Left.VariablePath.UserPath
        }, $true))
Test-Claim 'the four title and filter constants are defined once each' ($assignments.Count -eq 4)

$functions = @($ast.FindAll({
            param($node) $node -is [System.Management.Automation.Language.FunctionDefinitionAst] }, $true))
$newDialog = @($functions | Where-Object { $_.Name -eq 'New-PickerDialog' })
$pickFile = @($functions | Where-Object { $_.Name -eq 'Pick-File' })
Test-Claim 'building a dialog is a function of its own, separate from showing it' (
    $newDialog.Count -eq 1 -and $pickFile.Count -eq 1)
Test-Claim 'only the showing function calls ShowDialog' (
    $newDialog.Count -eq 1 -and $newDialog[0].Extent.Text -notmatch 'ShowDialog' -and
    $pickFile.Count -eq 1 -and $pickFile[0].Extent.Text -match 'ShowDialog')

# The pickers must be reached in the documented order, each bound to its own
# step's constants.
$pickCalls = @($ast.FindAll({
            param($node)
            $node -is [System.Management.Automation.Language.CommandAst] -and
            $node.GetCommandName() -eq 'Pick-File'
        }, $true) | Sort-Object { $_.Extent.StartOffset })
Test-Claim 'the helper shows exactly two pickers' ($pickCalls.Count -eq 2)
if ($pickCalls.Count -eq 2) {
    $first = @($pickCalls[0].CommandElements | ForEach-Object { $_.Extent.Text })
    $second = @($pickCalls[1].CommandElements | ForEach-Object { $_.Extent.Text })
    Test-Claim 'the first picker is the ROM step' (
        $first.Count -eq 3 -and $first[1] -eq '$ROM_STEP' -and $first[2] -eq '$ROM_FILTER')
    Test-Claim 'the second picker is the archive step' (
        $second.Count -eq 3 -and $second[1] -eq '$ARCHIVE_STEP' -and $second[2] -eq '$ARCHIVE_FILTER')
}

$writeHosts = @($ast.FindAll({
            param($node)
            $node -is [System.Management.Automation.Language.CommandAst] -and
            $node.GetCommandName() -eq 'Write-Host'
        }, $true) | Sort-Object { $_.Extent.StartOffset })
Test-Claim 'console text is printed before the first picker opens' (
    $writeHosts.Count -gt 0 -and $pickCalls.Count -gt 0 -and
    $writeHosts[0].Extent.StartOffset -lt $pickCalls[0].Extent.StartOffset)
$preamble = ($writeHosts | ForEach-Object { $_.Extent.Text }) -join "`n"
Test-Claim 'the console text announces two files in order' (
    $preamble -match 'two files' -and
    $preamble.IndexOf('Step 1 of 2') -ge 0 -and
    $preamble.IndexOf('Step 1 of 2') -lt $preamble.IndexOf('Step 2 of 2'))
Test-Claim 'the console text names the ROM extension for step 1 and .7z for step 2' (
    $preamble -match 'Step 1 of 2[^\r\n]*\.z64' -and $preamble -match 'Step 2 of 2[^\r\n]*\.7z')
Test-Claim 'the console text says nothing is read until both files are chosen' (
    $preamble -match 'Nothing is read')

# No folder is preselected, and no developer or account-scoped path appears.
Test-Claim 'no picker preselects a folder' ($text -notmatch 'InitialDirectory')
Test-Claim 'no CI or developer asset folder is named' ($text -notmatch 'SightlineCI')
Test-Claim 'no account-scoped path is named' (
    $text.IndexOf('Users\', [StringComparison]::OrdinalIgnoreCase) -lt 0)

# The accepted formats must be exactly what they were.
Test-Claim 'the accepted formats are still .z64 and .7z' (
    $text -match "-ine\s+'\.z64'" -and $text -match "-ine\s+'\.7z'")

# ------------------------------------------------- the real dialogs, unshown
# Dot-source the helper's own constants and dialog builder, taken verbatim from
# its source, so the objects under test are the ones a player would be shown.
$seam = (@($assignments + $newDialog | ForEach-Object { $_.Extent.Text }) -join "`r`n")
. ([scriptblock]::Create($seam))

foreach ($spec in @(
        @{ step = 'ROM'; title = $ROM_STEP; filter = $ROM_FILTER; number = 'Step 1 of 2'; ext = '*.z64' },
        @{ step = 'archive'; title = $ARCHIVE_STEP; filter = $ARCHIVE_FILTER; number = 'Step 2 of 2'; ext = '*.7z' })) {
    $dialog = New-PickerDialog $spec.title $spec.filter
    try {
        Test-Claim ("the $($spec.step) dialog title carries $($spec.number)") (
            $dialog.Title -like "*$($spec.number)*")
        Test-Claim ("the $($spec.step) dialog title names the file type") (
            $dialog.Title -like "*$($spec.ext.Substring(1))*")
        $fields = @($dialog.Filter -split '\|')
        Test-Claim ("the $($spec.step) filter label shows $($spec.ext)") (
            $fields.Count -eq 2 -and $fields[0] -like "*$($spec.ext)*")
        Test-Claim ("the $($spec.step) filter pattern is $($spec.ext)") (
            $fields.Count -eq 2 -and $fields[1] -eq $spec.ext)
        Test-Claim ("the $($spec.step) picker offers no all-files option") (
            $dialog.Filter -notmatch '\*\.\*')
        Test-Claim ("the $($spec.step) picker requires an existing file") ($dialog.CheckFileExists)
        Test-Claim ("the $($spec.step) picker opens in no particular folder") (
            [string]::IsNullOrEmpty($dialog.InitialDirectory))
    } finally { $dialog.Dispose() }
}

# ------------------------------------------------------- the argument paths
# Synthetic stand-ins. These are a few bytes of text whose only relevant
# property is the extension; no real ROM or archive is read anywhere here.
$synthetic = Join-Path $OutDir 'synthetic'
New-Item -ItemType Directory -Force -Path $synthetic | Out-Null
$standIns = @{}
foreach ($name in @('stand-in.z64', 'stand-in.7z', 'stand-in.txt')) {
    $path = Join-Path $synthetic $name
    [IO.File]::WriteAllText($path, 'synthetic stand-in; not game content')
    $standIns[$name] = $path
}

function Invoke-Helper([string]$CaseName, [string[]]$Arguments, [scriptblock]$Setup) {
    $case = Join-Path $OutDir $CaseName
    New-Item -ItemType Directory -Force -Path (Join-Path $case 'portable\tools') | Out-Null
    $staged = Join-Path $case 'portable\tools\Prepare-XBLA.ps1'
    Copy-Item -LiteralPath $helper -Destination $staged
    if ($Setup) { & $Setup $case }
    $stdout = Join-Path $case 'stdout.txt'
    $stderr = Join-Path $case 'stderr.txt'
    $all = @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', $staged) + $Arguments
    $quoted = @($all | ForEach-Object { '"' + $_ + '"' })
    $process = Start-Process -FilePath (Join-Path $PSHOME 'powershell.exe') -ArgumentList $quoted `
        -RedirectStandardOutput $stdout -RedirectStandardError $stderr -WindowStyle Hidden -PassThru
    # Cache the handle before waiting, or ExitCode reads back as $null.
    $null = $process.Handle
    if (-not $process.WaitForExit(60000)) {
        $process.Kill()
        throw "The helper did not exit within 60 s in case $CaseName; a dialog may have been shown."
    }
    $result = [pscustomobject]@{
        Exit   = $process.ExitCode
        Out    = if (Test-Path -LiteralPath $stdout) { [IO.File]::ReadAllText($stdout) } else { '' }
        Err    = if (Test-Path -LiteralPath $stderr) { [IO.File]::ReadAllText($stderr) } else { '' }
        Folder = Join-Path $case 'portable'
    }
    $process.Dispose()
    return $result
}

$both = Invoke-Helper 'case-both-arguments' @('-Rom', $standIns['stand-in.z64'], '-Archive', $standIns['stand-in.7z'])
Test-Claim 'explicit -Rom and -Archive fail only at the missing converter' (
    $both.Exit -ne 0 -and $both.Err -match 'bundled XBLA converter is missing')
Test-Claim 'explicit arguments print no picker instructions' ($both.Out -notmatch 'XBLA artwork needs two files')
Test-Claim 'explicit arguments reach no extension complaint' ($both.Err -notmatch 'Choose a \.z64 ROM')
Test-Claim 'no player data is created when the converter is missing' (
    -not (Test-Path -LiteralPath (Join-Path $both.Folder 'player-data')))

$wrong = Invoke-Helper 'case-wrong-extensions' @('-Rom', $standIns['stand-in.txt'], '-Archive', $standIns['stand-in.txt'])
Test-Claim 'a non-.z64 and non-.7z pair is still refused' (
    $wrong.Exit -ne 0 -and $wrong.Err -match 'Choose a \.z64 ROM and a \.7z XBLA archive')
Test-Claim 'the refusal happens before the converter is looked for' (
    $wrong.Err -notmatch 'bundled XBLA converter is missing')
Test-Claim 'no player data is created when the formats are wrong' (
    -not (Test-Path -LiteralPath (Join-Path $wrong.Folder 'player-data')))

# The converter replaces status.txt while the portable helper polls it. Hold
# that file exclusively across two polls: progress may be missed, but the
# conversion must continue and report the controller's successful exit.
$locked = Invoke-Helper 'case-locked-progress' @('-Rom', $standIns['stand-in.z64'],
    '-Archive', $standIns['stand-in.7z']) {
    param($case)
    $converterDir = Join-Path $case 'portable\tools\xbla\tools\windows'
    New-Item -ItemType Directory -Force -Path $converterDir | Out-Null
    $fakeConverter = @'
param([string]$ControlDir)
$statusPath = Join-Path $ControlDir 'status.txt'
[IO.File]::WriteAllText($statusPath, "title|Converting`r`n")
$lock = [IO.File]::Open($statusPath, [IO.FileMode]::Open,
    [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
try { Start-Sleep -Seconds 3 } finally { $lock.Dispose() }
'@
    [IO.File]::WriteAllText((Join-Path $converterDir 'prepare-xbla.ps1'), $fakeConverter)
}
Test-Claim 'a locked progress file does not stop XBLA preparation' (
    $locked.Exit -eq 0 -and $locked.Out -match 'XBLA artwork is ready' -and
    $locked.Err -notmatch 'GetContentReaderIOError')

# --------------------------------------------------------------- packaging
$packagerText = [IO.File]::ReadAllText($packager)
Test-Claim 'the portable package stages the helper as tools\Prepare-XBLA.ps1' (
    $packagerText -match "release\\Prepare-XBLA-Portable\.ps1'\)\s*``?\s*[\r\n]*\s*-Destination \(Join-Path \`$folder 'tools\\Prepare-XBLA\.ps1'\)")
Test-Claim 'the portable package stages the shim as Prepare-XBLA.cmd' (
    $packagerText -match "release\\Prepare-XBLA-Portable\.cmd'\)\s*``?\s*[\r\n]*\s*-Destination \(Join-Path \`$folder 'Prepare-XBLA\.cmd'\)")
Test-Claim 'the portable ZIP requires both staged names' (
    $packagerText -match "'Prepare-XBLA\.cmd'" -and $packagerText -match "'tools/Prepare-XBLA\.ps1'")

$readme = Join-Path $PSScriptRoot 'release\Portable-README.txt'
$readmeText = [IO.File]::ReadAllText($readme)
Test-Claim 'the portable README says two pickers open in order' (
    $readmeText -match 'Two file pickers open' -and
    $readmeText.IndexOf('step 1') -ge 0 -and
    $readmeText.IndexOf('step 1') -lt $readmeText.IndexOf('step 2'))
Test-Claim 'the portable README keeps its version placeholder' ($readmeText.Contains('{{VERSION}}'))
Test-Claim 'the portable README is ASCII' (
    @([IO.File]::ReadAllBytes($readme) | Where-Object { $_ -gt 126 }).Count -eq 0)

$shimText = [IO.File]::ReadAllText($shim)
Test-Claim 'the shim runs the staged helper with -STA' (
    $shimText -match '-STA' -and $shimText -match 'tools\\Prepare-XBLA\.ps1')
Test-Claim 'the shim forwards its own arguments' ($shimText -match 'Prepare-XBLA\.ps1" %\*')

Write-Host ''
Write-Host ("helper   " + (Get-FileHash -LiteralPath $helper -Algorithm SHA256).Hash.ToLowerInvariant())
Write-Host ("shim     " + (Get-FileHash -LiteralPath $shim -Algorithm SHA256).Hash.ToLowerInvariant())
Write-Host ("run folder $OutDir")
Write-Host ("prepare-xbla portable: $script:checks check(s), $script:failed failed")
if ($script:failed -gt 0) { exit 1 }
exit 0
