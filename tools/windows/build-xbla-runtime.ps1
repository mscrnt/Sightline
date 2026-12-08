<#
.SYNOPSIS
    Assemble private conversion tools used only for XBLA artwork preparation.

.DESCRIPTION
    Supply the three pinned upstream archives in -InputDir. This script does
    not download them, add game artwork, or install anything on the PC. Its
    output is an ignored build artifact; the release packager must include it
    only after the graphical XBLA flow and full release validation are ready.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$InputDir
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$inputRoot = (Resolve-Path -LiteralPath $InputDir).ProviderPath
$sources = @(
    @{ Name = 'python-3.13.17-embed-amd64.zip'; Sha256 = '9e35319bffedab8b36ad44d8f377cb4f1733bcec257a0b6d04d94f01486ddb38' },
    @{ Name = 'pillow-12.3.0-cp313-cp313-win_amd64.whl'; Sha256 = '1cca606cd25738df4ed873d5ad46bbdb3d83b5cbca291f6b4ff13a4df6b0bbe8' },
    @{ Name = 'numpy-2.5.3-cp313-cp313-win_amd64.whl'; Sha256 = '71cad2b2a7451ab79d8f5e71b453485b6775963d5cf794179144a7463fe6e8ec' },
    @{ Name = '7zr-26.06.exe'; Sha256 = 'e80db2dad715a6c5adabe292d31ed54e11f4e9b99ca349827b50573b175891bc' },
    @{ Name = '7z2606-extra.7z'; Sha256 = '396c180f12d2247c24b0b1fcd482c6fc2a2700f61211ffede1061dd971f5e104' }
)
foreach ($source in $sources) {
    $file = Join-Path $inputRoot $source.Name
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing pinned runtime input: $file" }
    $actual = (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($actual -cne $source.Sha256) { throw "SHA-256 mismatch for $file" }
}

$outRoot = Join-Path $repo 'build\xbla-runtime'
New-Item -ItemType Directory -Force -Path $outRoot | Out-Null
$stage = Join-Path $outRoot ('stage-' + [guid]::NewGuid().ToString('N'))
$pythonDir = Join-Path $stage 'python'
$sitePackages = Join-Path $pythonDir 'Lib\site-packages'
New-Item -ItemType Directory -Force -Path $sitePackages | Out-Null
Expand-Archive -LiteralPath (Join-Path $inputRoot $sources[0].Name) -DestinationPath $pythonDir
Add-Type -AssemblyName System.IO.Compression.FileSystem
foreach ($source in $sources[1..2]) {
    [System.IO.Compression.ZipFile]::ExtractToDirectory(
        (Join-Path $inputRoot $source.Name), $sitePackages)
}

# The embedded distribution stays isolated from system Python and user site
# packages. The one added path contains only the two hash-checked wheels.
[System.IO.File]::WriteAllText((Join-Path $pythonDir 'python313._pth'),
    "python313.zip`r`n.`r`nLib\site-packages`r`n", [System.Text.Encoding]::ASCII)
$python = Join-Path $pythonDir 'python.exe'
$versions = & $python -B -I -c 'import sys,numpy,PIL;print(sys.version_info[:3],numpy.__version__,PIL.__version__)'
if ($LASTEXITCODE -ne 0 -or $versions -cne '(3, 13, 17) 2.5.3 12.3.0') {
    throw 'The isolated Python runtime could not import the pinned converters.'
}

foreach ($test in @('tools\texpack\selftest.py', 'tools\worldasset\selftest.py')) {
    & $python -B (Join-Path $repo $test)
    if ($LASTEXITCODE -ne 0) { throw "The isolated runtime failed $test" }
}

foreach ($license in @('LICENSE.txt', 'Lib\site-packages\numpy-2.5.3.dist-info\licenses\LICENSE.txt',
                       'Lib\site-packages\pillow-12.3.0.dist-info\licenses\LICENSE')) {
    if (-not (Test-Path -LiteralPath (Join-Path $pythonDir $license) -PathType Leaf)) {
        throw "Private runtime lacks license notice: $license"
    }
}

# The shipped helper is 7za, the official standalone console program from
# the pinned 7-Zip Extra archive, in its x64 build; it needs no DLL and takes
# the same commands and switches as 7zr. It keeps the name vendor\7z.exe that
# setup and the converters use. The x86 7zr runs here only, at build time, to
# open that archive, and is not shipped.
$sevenX64 = @{ Member = 'x64\7za.exe'; Sha256 = 'dd3757f31c97e33776f2590317d4fb12f2da075db3dbb1e3f94d0f2a01d84ffa' }
$sevenTemp = Join-Path $stage 'sevenzip-extract'
New-Item -ItemType Directory -Force -Path $sevenTemp | Out-Null
& (Join-Path $inputRoot $sources[3].Name) e (Join-Path $inputRoot $sources[4].Name) "-o$sevenTemp" $sevenX64.Member -y -bso0 -bsp0 | Out-Null
$sevenExtracted = Join-Path $sevenTemp (Split-Path -Leaf $sevenX64.Member)
if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $sevenExtracted -PathType Leaf)) {
    throw "The pinned 7-Zip Extra archive did not yield $($sevenX64.Member)."
}
if ((Get-FileHash -LiteralPath $sevenExtracted -Algorithm SHA256).Hash.ToLowerInvariant() -cne $sevenX64.Sha256) {
    throw "SHA-256 mismatch for $($sevenX64.Member) from the pinned 7-Zip Extra archive."
}
& (Join-Path $PSScriptRoot 'validate-package.ps1') -Path $sevenExtracted -Architecture x64 -ImageOnly
if ($LASTEXITCODE -ne 0) { throw "$($sevenX64.Member) is not an x64 image." }
$seven = Join-Path $stage '7z.exe'
Move-Item -LiteralPath $sevenExtracted -Destination $seven
Remove-Item -LiteralPath $sevenTemp
$sevenLicenses = Join-Path $stage 'licenses\7zip'
New-Item -ItemType Directory -Force -Path $sevenLicenses | Out-Null
& $seven e (Join-Path $inputRoot $sources[4].Name) "-o$sevenLicenses" 'License.txt' -y -bso0 -bsp0 | Out-Null
if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath (Join-Path $sevenLicenses 'License.txt'))) {
    throw 'The official 7-Zip license notice could not be extracted.'
}
[System.IO.File]::WriteAllText((Join-Path $sevenLicenses 'NOTICE.txt'),
    "Sightline uses 7za, the standalone x64 console program from 7-Zip Extra 26.06, as 7z.exe for player-supplied XBLA archives.`r`n7za.exe is licensed under the GNU LGPL, with some code under the BSD 3-clause and BSD 2-clause licenses; see License.txt.`r`nSource code: https://www.7-zip.org/`r`n",
    [System.Text.Encoding]::ASCII)
& $seven l (Join-Path $inputRoot $sources[4].Name) -ba | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'The private 7-Zip reader failed its archive smoke test.' }
if (@(Get-ChildItem -LiteralPath $stage -Recurse -File -Filter '*.pyc').Count -gt 0 -or
    @(Get-ChildItem -LiteralPath $stage -Recurse -Directory -Filter '__pycache__').Count -gt 0) {
    throw 'The private runtime contains Python bytecode caches.'
}
Write-Output "Verified isolated XBLA tools: $stage"
