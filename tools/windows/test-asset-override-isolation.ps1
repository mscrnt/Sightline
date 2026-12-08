<#
.SYNOPSIS
    Prove that an isolated launcher's game resolves model overrides from that
    launcher's own player-data folder, never from the installed release's.

.DESCRIPTION
    Builds the real launcher for three isolated variants - a disposable
    TestIdentity installed preview, the portable preview and the portable
    release - and starts each, with the launcher window off (ShowLauncher=0),
    against a stand-in game (launcher\asset_override_probe.c). The stand-in
    links the game's own src/native/sl_asset_override.c and sl_texref.c,
    unchanged, so what it records is what the game's lookup resolves in the
    environment the launcher prepared.

    The game's fallback is %LOCALAPPDATA%\sightline\assets. The launcher is
    started with LOCALAPPDATA pointing at a DECOY folder inside this test's
    scratch directory, holding a model at exactly that fallback location. A
    launch that does not pin the override folder therefore resolves the decoy
    and fails here; the real installed release's folder is never involved.
    (The TestIdentity launcher finds its own data folder through the shell
    folder API, which does not read the LOCALAPPDATA variable, so its data
    folder is the real %LOCALAPPDATA%\sightline-test-<id>.)

    Scenarios per variant:
      own       a model in <data>\assets and in the decoy: the game loads the
                one in <data>\assets
      none      a model only in the decoy: the game never names the decoy
      external  an inherited SL_ASSET_OVERRIDE_DIR (a deliberate override) is
                passed through unchanged and its model is loaded

    The refusal of an over-long value and the installed preview's (Software\
    SightlinePreview) environment are covered by optionstest.c through
    test-launcher-options.ps1; this test never runs that identity's launcher,
    because its data folder and registry key belong to an installed copy.

    The ROM is only read (the launcher checks it). The model fixture is a
    BUILD OUTPUT of the committed sources (build_repo_assets.py, run by
    build.ps1), never anything extracted from the ROM.

    Writes only: a scratch folder under build\asset-override-isolation, a new
    TestIdentity's %LOCALAPPDATA%\sightline-test-<id>, its
    HKCU\Software\SightlineTest-<id> key and its launcher build folder. The
    test refuses to start if any of those already exists, and removes them
    on success. It fails if the installed release's player folder metadata
    or its HKCU\Software\Sightline values change while it runs.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Rom,
    [ValidateSet('x86', 'x64')][string]$Architecture = 'x64',
    [string]$Msys2Root,
    [switch]$KeepScratch
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$romPath = (Resolve-Path -LiteralPath $Rom).ProviderPath

$roots = if ($Msys2Root) { @($Msys2Root) }
         elseif ($env:SL_MSYS2_ROOT) { @($env:SL_MSYS2_ROOT) }
         else { @("$env:SystemDrive\msys64", 'C:\msys64', 'C:\msys32', "$env:ProgramFiles\msys64") }
$mingwArch = if ($Architecture -eq 'x64') { 'mingw64' } else { 'mingw32' }
$compilerName = if ($Architecture -eq 'x64') { 'x86_64-w64-mingw32-gcc.exe' } else { 'i686-w64-mingw32-gcc.exe' }
$mingwBin = $null
foreach ($root in $roots) {
    $candidate = Join-Path $root "$mingwArch\bin"
    if (Test-Path -LiteralPath (Join-Path $candidate $compilerName)) { $mingwBin = $candidate; break }
}
if (-not $mingwBin) { throw "No MSYS2 $Architecture compiler found. Run tools/windows/setup.ps1." }
$gcc = Join-Path $mingwBin $compilerName

# The model fixture: a .slmodel built from data/asset-overrides/source.
$model = $null
foreach ($b in 'win64', 'win32') {
    $p = Join-Path $repo "build\$b\data\asset-overrides\boot\goldeneye_logo.slmodel"
    if (Test-Path -LiteralPath $p -PathType Leaf) { $model = $p; break }
}
if (-not $model) { throw 'No built boot\goldeneye_logo.slmodel under build\win64 or build\win32. Run tools/windows/build.ps1 first.' }
$modelRel = 'boot\goldeneye_logo.slmodel'
$modelId = 2   # boot.goldeneye_logo, the third id in sl_aov_relpath
# The game joins its relative path, forward slash included, onto the folder.
$modelGameRel = 'boot/goldeneye_logo.slmodel'

# ------------------------------------------------- installed release guard --
$realLocal = [Environment]::GetFolderPath('LocalApplicationData')
$prodData = Join-Path $realLocal 'sightline'
function Get-ProductionState {
    $rows = New-Object System.Collections.Generic.List[string]
    foreach ($leaf in 'config.ini', 'eeprom.bin', 'assets') {
        $p = Join-Path $prodData $leaf
        if (Test-Path -LiteralPath $p) {
            $i = Get-Item -LiteralPath $p -Force
            $len = if ($i.PSIsContainer) { 'dir' } else { $i.Length }
            $rows.Add("$leaf $len $($i.LastWriteTimeUtc.ToString('o'))")
        } else { $rows.Add("$leaf absent") }
    }
    $key = 'HKCU:\Software\Sightline'
    if (Test-Path -LiteralPath $key) {
        $k = Get-Item -LiteralPath $key
        foreach ($n in ($k.GetValueNames() | Sort-Object)) {
            $v = [string]$k.GetValue($n)
            $sha = [Security.Cryptography.SHA256]::Create()
            $h = -join ($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($v)) | ForEach-Object { $_.ToString('x2') })
            $rows.Add("reg $n $($h.Substring(0, 16))")
        }
    } else { $rows.Add('reg absent') }
    return ($rows -join "`n")
}
$prodBefore = Get-ProductionState

# ------------------------------------------------------- scratch identity --
$id = -join ((1..8) | ForEach-Object { '0123456789abcdef'[(Get-Random -Maximum 16)] })
$idData = Join-Path $realLocal "sightline-test-$id"
$idKey = "HKCU:\Software\SightlineTest-$id"
$idBuild = Join-Path $repo ("build\launcher-test-$id" + $(if ($Architecture -eq 'x64') { '-win64' } else { '' }))
foreach ($p in $idData, $idKey, $idBuild) {
    if (Test-Path -LiteralPath $p) { throw "Scratch TestIdentity $id already exists at $p; refusing." }
}
$base = [IO.Path]::GetFullPath((Join-Path $repo 'build\asset-override-isolation')).TrimEnd('\')
New-Item -ItemType Directory -Force -Path $base | Out-Null
$scratch = [IO.Path]::GetFullPath((Join-Path $base ("$Architecture-" + [guid]::NewGuid().ToString('N'))))
if (-not $scratch.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Scratch folder resolved outside the test root.' }
New-Item -ItemType Directory -Path $scratch | Out-Null
[IO.File]::WriteAllText((Join-Path $scratch '.asset-override-isolation'), "owned by test-asset-override-isolation.ps1, identity $id")
Write-Output "scratch $scratch; TestIdentity $id ($Architecture)"

# ------------------------------------------------------------- the probe --
$gameFlags = @('-DVERSION_US', '-DLANG_US', '-DREFRESH_NTSC', '-DLEFTOVERDEBUG', '-DLEFTOVERSPECTRUM',
    '-DBUGFIX_R0', '-DBYTEMATCH', '-DTARGET_N64', '-D_LANGUAGE_C', '-mno-ms-bitfields', '-std=gnu89',
    '-fms-extensions', '-fno-builtin', '-fno-common', '-w', '-O1', '-fno-strict-aliasing') +
    (@('.', 'include', 'include\PR', 'src', 'src\game', 'src\inflate', 'src\libultra') | ForEach-Object { '-I' + (Join-Path $repo $_) })
$priorPath = $env:PATH
$probe = Join-Path $scratch 'probe\sightline-game.exe'
New-Item -ItemType Directory -Path (Split-Path -Parent $probe) | Out-Null
try {
    $env:PATH = "$mingwBin;$priorPath"
    $objs = @()
    # The game's two files with the game's own flags and headers; the probe's
    # main with the C library's (the game's include\stdlib.h declares no
    # getenv, and an implicit one truncates the pointer on x64).
    foreach ($src in 'src\native\sl_asset_override.c', 'src\native\sl_texref.c', 'tools\windows\launcher\asset_override_probe.c') {
        $o = Join-Path (Split-Path -Parent $probe) ([IO.Path]::GetFileNameWithoutExtension($src) + '.o')
        $flags = if ($src -like 'tools\*') { @('-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-I' + (Join-Path $repo 'src')) } else { $gameFlags }
        & $gcc @flags -c (Join-Path $repo $src) -o $o
        if ($LASTEXITCODE -ne 0) { throw "$src did not compile for the probe." }
        $objs += $o
    }
    & $gcc -mconsole -static-libgcc @objs -o $probe
    if ($LASTEXITCODE -ne 0) { throw 'Probe link failed.' }
} finally { $env:PATH = $priorPath }

# ------------------------------------------------------------- launchers --
$build = Join-Path $PSScriptRoot 'build-launcher.ps1'
$variants = @(
    @{ Name = 'test-identity'; Args = @{ PreviewIsolated = $true; TestIdentity = $id }; Out = $idBuild; Portable = $false },
    @{ Name = 'portable-preview'; Args = @{ PreviewIsolated = $true; Portable = $true }; Portable = $true
       Out = Join-Path $repo ('build\launcher-portable-preview' + $(if ($Architecture -eq 'x64') { '-win64' } else { '' })) },
    @{ Name = 'portable'; Args = @{ Portable = $true }; Portable = $true
       Out = Join-Path $repo ('build\launcher-portable' + $(if ($Architecture -eq 'x64') { '-win64' } else { '' })) }
)
foreach ($v in $variants) {
    $a = @{ Architecture = $Architecture } + $v.Args
    if ($Msys2Root) { $a.Msys2Root = $Msys2Root }
    & $build @a | Out-Null
    if (-not (Test-Path -LiteralPath (Join-Path $v.Out 'Sightline.exe'))) { throw "$($v.Name) launcher build failed." }
}

$failures = New-Object System.Collections.Generic.List[string]
function Check([bool]$ok, [string]$what) {
    if ($ok) { Write-Output "  pass  $what" } else { Write-Output "  FAIL  $what"; $failures.Add($what) }
}

function Invoke-Launch($app, $dataDir, $decoyLocal, $inherit) {
    $result = Join-Path $app ('probe-' + [guid]::NewGuid().ToString('N') + '.txt')
    $saved = @{}
    foreach ($n in 'SL_ROM', 'SL_PROBE_OUT', 'LOCALAPPDATA', 'SL_ASSET_OVERRIDE_DIR') { $saved[$n] = [Environment]::GetEnvironmentVariable($n, 'Process') }
    try {
        $env:SL_ROM = $romPath
        $env:SL_PROBE_OUT = $result
        $env:LOCALAPPDATA = $decoyLocal
        if ($inherit) { $env:SL_ASSET_OVERRIDE_DIR = $inherit } else { Remove-Item Env:\SL_ASSET_OVERRIDE_DIR -ErrorAction SilentlyContinue }
        $p = Start-Process -FilePath (Join-Path $app 'Sightline.exe') -WindowStyle Hidden -PassThru
        if (-not $p.WaitForExit(30000)) { $p.Kill(); throw 'Launcher did not exit within 30 s.' }
        $code = $p.ExitCode
    } finally {
        foreach ($n in $saved.Keys) { [Environment]::SetEnvironmentVariable($n, $saved[$n], 'Process') }
    }
    $deadline = (Get-Date).AddSeconds(15)
    while (-not (Test-Path -LiteralPath $result) -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 100 }
    $rows = @{ exit = "$code" }
    if (Test-Path -LiteralPath $result) {
        Start-Sleep -Milliseconds 200
        foreach ($line in [IO.File]::ReadAllLines($result)) {
            $at = $line.IndexOf('=')
            if ($at -gt 0) { $rows[$line.Substring(0, $at)] = $line.Substring($at + 1) }
        }
        $rows['stderr'] = if (Test-Path -LiteralPath "$result.stderr") { [IO.File]::ReadAllText("$result.stderr") } else { '' }
        $rows['raw'] = [IO.File]::ReadAllText($result)
    }
    return $rows
}

function Copy-ModelFixture([string]$dir) {
    $dst = Join-Path $dir $modelRel
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
    Copy-Item -LiteralPath $model -Destination $dst
    return $dst
}

try {
    foreach ($v in $variants) {
        Write-Output "== $Architecture $($v.Name)"
        # app\ two levels below the scratch root, so the game's source-tree
        # candidate (<exe>\..\..\data\asset-overrides) is inside the scratch
        # folder and empty.
        $app = Join-Path $scratch "$($v.Name)\app"
        New-Item -ItemType Directory -Path $app | Out-Null
        Copy-Item -LiteralPath (Join-Path $v.Out 'Sightline.exe') -Destination (Join-Path $app 'Sightline.exe')
        Copy-Item -LiteralPath $probe -Destination (Join-Path $app 'sightline-game.exe')
        if ($v.Portable) {
            $dataDir = Join-Path $app 'player-data'
            New-Item -ItemType Directory -Path $dataDir | Out-Null
            [IO.File]::WriteAllText((Join-Path $dataDir 'launcher.ini'), "[Launcher]`r`nShowLauncher=0`r`n")
        } else {
            $dataDir = $idData
            New-Item -Path $idKey -Force | Out-Null
            New-ItemProperty -LiteralPath $idKey -Name ShowLauncher -Value 0 -PropertyType DWord -Force | Out-Null
        }
        $decoyLocal = Join-Path $scratch "$($v.Name)\decoy-localappdata"
        $decoyAssets = Join-Path $decoyLocal 'sightline\assets'
        $null = Copy-ModelFixture $decoyAssets
        $ownAssets = Join-Path $dataDir 'assets'
        $wantDir = $ownAssets

        # own: a model in <data>\assets and one in the decoy.
        $ownModel = Copy-ModelFixture $ownAssets
        $ownGame = "$ownAssets\$modelGameRel"
        $r = Invoke-Launch $app $dataDir $decoyLocal $null
        Check ($r.exit -eq '0') "$($v.Name) own: launcher exit 0"
        Check ($r['env.LOCALAPPDATA'] -ceq $decoyLocal) "$($v.Name) own: the game saw the decoy LOCALAPPDATA"
        Check ($r['env.SL_ASSET_OVERRIDE_DIR'] -ceq $wantDir) "$($v.Name) own: SL_ASSET_OVERRIDE_DIR = <data>\assets ($($r['env.SL_ASSET_OVERRIDE_DIR']))"
        Check ($r['dir'] -ceq $wantDir) "$($v.Name) own: the game's override folder = <data>\assets ($($r['dir']))"
        Check ($r["path.$modelId"] -ceq $ownGame) "$($v.Name) own: boot.goldeneye_logo resolves to <data>\assets ($($r["path.$modelId"]))"
        Check ($r["loaded.$modelId"] -eq '1' -and $r['stderr'].Contains("loaded from $ownGame")) "$($v.Name) own: the game's loader loaded the model from <data>\assets"
        Check (-not $r['raw'].Contains($decoyAssets) -and -not $r['stderr'].Contains($decoyAssets)) "$($v.Name) own: the decoy (installed release's fallback) is never named"
        Remove-Item -LiteralPath $ownModel

        # none: a model only in the decoy.
        $r = Invoke-Launch $app $dataDir $decoyLocal $null
        Check ($r.exit -eq '0' -and $r['dir'] -ceq $wantDir) "$($v.Name) none: override folder still <data>\assets"
        Check ($r["loaded.$modelId"] -eq '0') "$($v.Name) none: no model loaded (nothing in <data>\assets or the packaged folders)"
        Check ($r.ContainsKey('raw') -and -not $r['raw'].Contains($decoyAssets) -and -not $r['stderr'].Contains($decoyAssets)) "$($v.Name) none: the decoy model is never resolved or opened"

        # external: a deliberate inherited override is kept.
        $external = Join-Path $scratch "$($v.Name)\external-overrides"
        $extModel = Copy-ModelFixture $external
        $r = Invoke-Launch $app $dataDir $decoyLocal $external
        Check ($r.exit -eq '0' -and $r['env.SL_ASSET_OVERRIDE_DIR'] -ceq $external -and $r['dir'] -ceq $external) "$($v.Name) external: an inherited SL_ASSET_OVERRIDE_DIR is passed through"
        Check ($r["loaded.$modelId"] -eq '1' -and $r['stderr'].Contains("loaded from $external\$modelGameRel")) "$($v.Name) external: the model is loaded from the inherited folder"

        Check ($r['env.SL_CONFIG'] -ceq (Join-Path $dataDir 'config.ini') -and
               $r['env.SL_TEXPACK_ROOT'] -ceq (Join-Path $dataDir 'assets\texpacks') -and
               $r['env.SL_WORLDASSET_ROOT'] -ceq (Join-Path $dataDir 'assets\worldassets')) "$($v.Name): config and pack roots unchanged (the launcher's data folder)"
    }
} finally {
    $prodAfter = Get-ProductionState
    Check ($prodAfter -ceq $prodBefore) 'installed release player folder metadata and HKCU\Software\Sightline values unchanged'
    if ($failures.Count -eq 0 -and -not $KeepScratch) {
        foreach ($p in @($idData, $scratch, $idBuild)) {
            if (-not (Test-Path -LiteralPath $p)) { continue }
            $item = Get-Item -LiteralPath $p -Force
            if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) { throw "Cleanup target $p is a reparse point; refusing." }
            Remove-Item -LiteralPath $p -Recurse -Force
        }
        if (Test-Path -LiteralPath $idKey) { Remove-Item -LiteralPath $idKey -Recurse -Force }
    } else {
        Write-Output "kept for inspection: $scratch, $idData, $idKey, $idBuild"
    }
}
if ($failures.Count) { throw ("Asset override isolation ($Architecture) failed: " + ($failures -join '; ')) }
Write-Output "asset override isolation ($Architecture, 3 launcher variants): pass"
