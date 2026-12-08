<#
.SYNOPSIS
    Stage the private XBLA converter for graphical setup.

.DESCRIPTION
    Copies a hash-checked runtime plus only tracked converter code and the
    source tables it reads. No ROM, XBLA archive, texture or converted model
    enters the stage. The output stays under ignored build/ until reviewed.
#>
[CmdletBinding()]
param([Parameter(Mandatory = $true)][string]$RuntimeDir)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$runtime = (Resolve-Path -LiteralPath $RuntimeDir).ProviderPath
foreach ($item in @('python\python.exe', '7z.exe', 'licenses\7zip\License.txt')) {
    if (-not (Test-Path -LiteralPath (Join-Path $runtime $item) -PathType Leaf)) {
        throw "XBLA runtime is incomplete: $item"
    }
}
# The runtime (embedded amd64 Python, its wheels and the 7-Zip helper) is
# x64 for every installer; a runtime with any other image width, such as an
# older stage with the x86 7zr helper, is refused.
& (Join-Path $PSScriptRoot 'validate-package.ps1') -Path $runtime -Architecture x64 -ImageOnly
if ($LASTEXITCODE -ne 0) { throw 'XBLA runtime holds an image that is not x64; rebuild it with build-xbla-runtime.ps1.' }
$outRoot = Join-Path $repo 'build\xbla-toolkit'
New-Item -ItemType Directory -Force -Path $outRoot | Out-Null
$stage = Join-Path $outRoot ('stage-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $stage | Out-Null
Copy-Item -LiteralPath $runtime -Destination (Join-Path $stage 'vendor') -Recurse

$paths = @('src/bondconstants.h', 'src/bondaicommands.h', 'src/aicommands2.h',
           'src/sl_chr_asset.h', 'src/game/bg.c', 'src/game/bgfog.c',
           'src/game/bondinv.c', 'src/game/chr.c', 'src/game/chraidata.c',
           'src/native/sl_chr_asset.c', 'src/native/sl_vm_asset.c',
           'src/native/sl_world_assets.c', 'src/platform/sl_presentation.c',
           'src/gfx/sl_gfx_worldasset.h',
           'data/overrides', 'tools/texpack', 'tools/worldasset',
           'tools/trace/sltrace/levelboot.py', 'scripts/filelist.u.csv',
           'assets/obseg/chr', 'assets/obseg/gun', 'assets/obseg/prop',
           'assets/obseg/setup', 'assets/embedded/skeletons')
$tracked = @(& git -C $repo ls-files -- $paths)
if ($LASTEXITCODE -ne 0 -or $tracked.Count -lt 100) { throw 'Could not enumerate XBLA source tables.' }
foreach ($relative in $tracked) {
    $ext = [System.IO.Path]::GetExtension($relative).ToLowerInvariant()
    if ($ext -notin @('.c', '.h', '.inc', '.def', '.py', '.json', '.txt', '.csv', '.ps1')) { continue }
    $source = Join-Path $repo $relative
    $target = Join-Path $stage $relative
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
    Copy-Item -LiteralPath $source -Destination $target
}
# This source comment names a local checkout path. The converter ignores
# comments, so neutralize that reference in the packaged copy.
$fog = Join-Path $stage 'src\game\bgfog.c'
$fogText = [System.IO.File]::ReadAllText($fog)
$localPathMarker = 'D:\Pro' + 'jects'
if (-not $fogText.Contains($localPathMarker)) { throw 'Fog source reference changed; review the package copy.' }
[System.IO.File]::WriteAllText($fog, $fogText.Replace($localPathMarker, 'reference checkout'))
New-Item -ItemType Directory -Force -Path (Join-Path $stage 'tools\windows') | Out-Null
foreach ($name in @('prepare-textures.ps1', 'prepare-xbla-assets.ps1')) {
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot $name) `
        -Destination (Join-Path (Join-Path $stage 'tools\windows') $name)
}
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'installer\prepare-xbla.ps1') `
    -Destination (Join-Path $stage 'tools\windows\prepare-xbla.ps1')

# Check the actual stage, including mistakes in the file list. Vendor has the
# Python stdlib ZIP and converter DLLs; project source may contain code only.
$sourceRoot = (Resolve-Path -LiteralPath $stage).ProviderPath.TrimEnd('\') + '\'
$privateTokens = @(('Ken' + 'neth'), ('Clau' + 'de'), ('Anth' + 'ropic'),
                   ('Open' + 'AI'), ('D:\Pro' + 'jects'), ('C:\Us' + 'ers'))
$privatePattern = '(?i)' + (($privateTokens | ForEach-Object { [regex]::Escape($_) }) -join '|')
foreach ($file in (Get-ChildItem -LiteralPath $stage -Recurse -File)) {
    $relative = $file.FullName.Substring($sourceRoot.Length).Replace('\', '/')
    if ($relative -match '(?i)(^|/)__pycache__/|\.pyc$') {
        throw "Python bytecode cache in XBLA toolkit: $relative"
    }
    if ($relative.StartsWith('vendor/', [StringComparison]::OrdinalIgnoreCase)) { continue }
    if ($relative -match '(?i)\.(?:z64|n64|v64|7z|png|jpg|jpeg|webp|sltx|slwa|rba|bin|dll|exe|zip)$') {
        throw "Forbidden asset in XBLA toolkit: $relative"
    }
}
$python = Join-Path $stage 'vendor\python\python.exe'
foreach ($test in @('tools\texpack\selftest.py', 'tools\worldasset\selftest.py')) {
    & $python -B (Join-Path $stage $test)
    if ($LASTEXITCODE -ne 0) { throw "Isolated XBLA toolkit failed $test" }
}
foreach ($testFile in @('tools\texpack\selftest.py', 'tools\worldasset\selftest.py',
                       'tools\texpack\get-textures.ps1')) {
    Remove-Item -LiteralPath (Join-Path $stage $testFile)
}
foreach ($file in (Get-ChildItem -LiteralPath $stage -Recurse -File)) {
    $relative = $file.FullName.Substring($sourceRoot.Length).Replace('\', '/')
    if ($relative.StartsWith('vendor/', [StringComparison]::OrdinalIgnoreCase)) { continue }
    $body = [System.IO.File]::ReadAllText($file.FullName, [System.Text.Encoding]::GetEncoding(28591))
    if ($body -match $privatePattern) {
        throw "Private reference in XBLA toolkit: $relative"
    }
}
# The installer checks this exact list and every digest before opening the
# stage. A later test run may add logs or artwork to a copy of the toolkit,
# but a polluted stage can never be accepted for packaging.
$manifest = Join-Path $stage 'xbla-toolkit-files.sha256'
$lines = New-Object System.Collections.Generic.List[string]
foreach ($file in (Get-ChildItem -LiteralPath $stage -Recurse -File | Sort-Object FullName)) {
    $relative = $file.FullName.Substring($sourceRoot.Length).Replace('\', '/')
    $hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    $lines.Add("$hash  $relative")
}
[System.IO.File]::WriteAllLines($manifest, $lines, (New-Object System.Text.UTF8Encoding($false)))
Write-Output "Verified XBLA installer toolkit: $stage"
