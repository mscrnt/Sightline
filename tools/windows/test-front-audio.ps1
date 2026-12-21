<#
.SYNOPSIS
    Check the front end's AUDIO tab on the game's own compiled objects: the
    volume levels applied over the menu-entry force, the volume-only save
    commit, and the measured tab strip.

.DESCRIPTION
    Links build\win64's (x64) or build\win32's (x86)
    src_native_sl_front_options.o, src_game_options.o, src_game_file2.o,
    src_game_crc.o, src_game_sl_ported_asm.o and src_game_textrelated.o - build
    them with tools/windows/build.ps1 first - with
    tools/windows/test-front-audio.c and test-front-audio-fixture.c (built here
    with the game's headers and flags). See test-front-audio.c for the
    scenarios; each runs in its own process under a 60 s watchdog.

    The objects reference the rest of the game. Every symbol the link reports
    undefined is given a placeholder: a function that returns its first
    argument when the objects CALL it (found from their call relocations) and
    zeroed storage otherwise. The test supplies the functions whose results the
    checks depend on - the two volume appliers, the music track appliers, the
    EEPROM writer and its probe, selected_folder_num, and the native settings
    sync, so a check can prove the commit path never reaches it.

    It also reads, from src_game_front.o, that menu_init really calls
    sl_front_audio_restore: the lifecycle the scenarios check is wired in by
    that call, and a scenario cannot see a call site.

    The scratch folder is removed after a pass and kept after a failure. No
    game data is read or written and the game is not started.
#>
[CmdletBinding()]
param(
    [string]$Msys2Root,
    [ValidateSet('x86', 'x64')][string]$Architecture = 'x64',
    [string]$ObjectDir
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$roots = if ($Msys2Root) { @($Msys2Root) }
         elseif ($env:SL_MSYS2_ROOT) { @($env:SL_MSYS2_ROOT) }
         else { @("$env:SystemDrive\msys64", 'C:\msys64', 'C:\msys32', "$env:ProgramFiles\msys64") }
$mingwArch = if ($Architecture -eq 'x64') { 'mingw64' } else { 'mingw32' }
$prefix = if ($Architecture -eq 'x64') { 'x86_64-w64-mingw32' } else { 'i686-w64-mingw32' }
$mingwBin = $null
foreach ($root in $roots) {
    $candidate = Join-Path $root "$mingwArch\bin"
    if (Test-Path -LiteralPath (Join-Path $candidate "$prefix-gcc.exe")) { $mingwBin = $candidate; break }
}
if (-not $mingwBin) { throw "No MSYS2 $Architecture compiler found. Run tools/windows/setup.ps1." }
$gcc = Join-Path $mingwBin "$prefix-gcc.exe"
$objdump = Join-Path $mingwBin 'objdump.exe'
$archFlag = if ($Architecture -eq 'x64') { '-m64' } else { '-m32' }

$out = if ($ObjectDir) { $ObjectDir } else { Join-Path $repo ('build\' + $(if ($Architecture -eq 'x64') { 'win64' } else { 'win32' })) }
$names = @('src_native_sl_front_options.o', 'src_game_options.o', 'src_game_file2.o',
           'src_game_crc.o', 'src_game_sl_ported_asm.o', 'src_game_textrelated.o')
$objs = @($names | ForEach-Object { Join-Path $out $_ })
foreach ($o in ($objs + @(Join-Path $out 'src_game_front.o'))) {
    if (-not (Test-Path -LiteralPath $o)) { throw "No $o. Build the game with tools/windows/build.ps1 -Architecture $Architecture first." }
}

# THE TARGET SYMBOLS: the functions the scenarios drive, and the game functions
# they drive them through. Each must be DEFINED by one of the linked objects.
#
# This list is a guard, not documentation. The placeholder loop below answers
# every unresolved symbol with a stub - a function returning its first argument
# if the objects call it, zeroed storage otherwise - which is right for the rest
# of the game and WRONG for anything under test: a stale object silently turns
# a tested function into zeroed .bss, and the scenario then faults or, worse,
# passes against a stub. Measured: an object five minutes older than its source
# lacked sl_front_settings_tab_selected, which became a data placeholder, and
# the tab scenarios died at 0xC0000005 with no explanation. So the symbols are
# checked against the objects' own symbol tables before the link, and the
# freshness of every object is checked against its source.
$targets = @(
    'sl_front_audio_restore', 'sl_front_audio_edited',
    'sl_front_audio_dragged', 'sl_front_audio_flush',
    'sl_front_settings_tab_count', 'sl_front_settings_tab_geometry',
    'sl_front_settings_tab_at', 'sl_front_settings_tab_label',
    'sl_front_settings_tab_strip_fits',
    'sl_front_settings_tab_selected', 'sl_init_menu_settings',
    'sl_game_volume_pct', 'sl_game_volume_step', 'sl_game_volume_set_pct',
    'sl_game_volume_set_fraction', 'sl_game_volume_fraction',
    'get_mTrack2Vol', 'set_mTrack2Vol', 'call_sndGetSfxSlotFirstNaturalVolume',
    'sub_GAME_7F0A91A0', 'fileGetSaveForFoldernum',
    'fileOverwriteSaveSlotWithNewSave', 'fileWriteSave',
    'fileClearSavefileForFolder', 'fileSaveSettingsForFolder',
    'fileGenerateCRC', 'textMeasure'
)

$base = [IO.Path]::GetFullPath((Join-Path $repo 'build\front-audio-test'))
New-Item -ItemType Directory -Force -Path $base | Out-Null
$dir = [IO.Path]::GetFullPath((Join-Path $base ("$Architecture-" + [guid]::NewGuid().ToString('N'))))
if (-not $dir.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Scratch folder resolved outside the test root.' }
New-Item -ItemType Directory -Path $dir | Out-Null

$priorPath = $env:PATH
$code = 1
$priorLocation = Get-Location
try {
    $env:PATH = "$mingwBin;$priorPath"
    Set-Location -LiteralPath $repo

    # the fixture: the game's headers and decomp flags (tools/windows/build.ps1)
    $fixture = Join-Path $dir 'fixture.o'
    $gameFlags = @($archFlag, '-g', '-mno-ms-bitfields', '-std=gnu89', '-fno-toplevel-reorder',
                   '-fms-extensions', '-fno-builtin', '-fno-common', '-w', '-msse2', '-mfpmath=sse',
                   '-DVERSION_US', '-DLANG_US', '-DREFRESH_NTSC', '-DLEFTOVERDEBUG', '-DLEFTOVERSPECTRUM',
                   '-DBUGFIX_R0', '-DBYTEMATCH', '-DTARGET_N64', '-D_LANGUAGE_C',
                   '-I.', '-Iinclude', '-Iinclude/PR', '-Isrc', '-Isrc/game', '-Isrc/inflate', '-Isrc/libultra')
    & $gcc $gameFlags -c (Join-Path $PSScriptRoot 'test-front-audio-fixture.c') -o $fixture
    if ($LASTEXITCODE -ne 0) { throw 'The fixture did not compile.' }
    $objs += @($fixture)

    # THE SHIPPED FONT's own tables. assets/font/fontZurichBold.c is the
    # fontzurichbold segment ge007.ld links into the ROM, so its character
    # table is the authority for the widths the page is drawn with. Compiled
    # here rather than taken from build\win64 because the native build does not
    # produce an object for it.
    $font = Join-Path $dir 'font.o'
    & $gcc $gameFlags -c (Join-Path $repo 'assets\font\fontZurichBold.c') -o $font
    if ($LASTEXITCODE -ne 0) { throw 'The shipped font table did not compile.' }
    $objs += @($font)

    # ---- the guard: fresh objects, and every target symbol really defined ----

    # FRESHNESS. An object older than its source is the one failure this whole
    # harness cannot diagnose from its own output, so it is refused by name and
    # the timestamps are printed either way.
    $stale = @()
    foreach ($n in $names) {
        # the object name is the source path with / as _, so the split is
        # ambiguous for a file whose own name holds an underscore: find the
        # source by trying the candidates rather than guessing one.
        $cands = @()
        $stem = ($n -replace '\.o$', '')
        for ($i = 0; $i -lt $stem.Length; $i++) {
            if ($stem[$i] -ne '_') { continue }
            $cands += (Join-Path $repo (($stem.Substring(0, $i) -replace '_', '/') + '/' + $stem.Substring($i + 1) + '.c'))
        }
        $src = @($cands | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1)
        $obj = Join-Path $out $n
        if (-not $src) { Write-Output ("  ??    freshness: no source found for $n"); continue }
        $ot = (Get-Item -LiteralPath $obj).LastWriteTimeUtc
        $st = (Get-Item -LiteralPath $src[0]).LastWriteTimeUtc
        $fresh = $st -le $ot
        if (-not $fresh) { $stale += "$n (object $($ot.ToString('o')), source $($st.ToString('o')))" }
        Write-Output ("  {0}  freshness: {1} object {2} source {3}" -f `
            $(if ($fresh) { 'ok  ' } else { 'FAIL' }), $n, $ot.ToString('yyyy-MM-ddTHH:mm:ssZ'), $st.ToString('yyyy-MM-ddTHH:mm:ssZ'))
    }
    if ($stale.Count) {
        throw ("test-front-audio: these objects are older than their sources - rebuild with " +
               "tools/windows/build.ps1 -Architecture $Architecture first:`n  " + ($stale -join "`n  "))
    }

    # DEFINED SYMBOLS, from the objects' own symbol tables. objdump -t marks an
    # undefined symbol with the *UND* section; anything else with a name in the
    # last column is a definition this link will use.
    $defined = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::Ordinal)
    foreach ($o in $objs) {
        foreach ($l in @(& $objdump -t $o)) {
            if ($l -match '^\s*$' -or $l -match '\*UND\*') { continue }
            if ($l -match '\s(\S+)\s*$') { [void]$defined.Add(($Matches[1] -replace '^_', '')) }
        }
    }
    function Get-MissingTargets {
        param([string[]]$Names, $Defined)
        return @($Names | Where-Object { -not $Defined.Contains($_) })
    }

    # THE GUARD's OWN NEGATIVE TEST: a name no object defines must come back as
    # missing. Without this the guard could pass by never looking.
    $probe = 'sl_front_audio_symbol_that_does_not_exist'
    $probeMissing = @(Get-MissingTargets -Names @($probe) -Defined $defined)
    if ($probeMissing.Count -ne 1) {
        throw "test-front-audio: the target-symbol guard did not report a deliberately missing symbol ($probe). The guard is not working; fix it before trusting this run."
    }
    Write-Output "  ok    guard: a deliberately missing target symbol is reported ($probe)"

    $missing = @(Get-MissingTargets -Names $targets -Defined $defined)
    if ($missing.Count) {
        throw ("test-front-audio: these target symbols are not defined by the linked objects, " +
               "so the link would answer them with placeholders and the checks would be " +
               "meaningless. Rebuild with tools/windows/build.ps1 -Architecture $Architecture, " +
               "or correct the target list:`n  " + ($missing -join "`n  "))
    }
    Write-Output "  ok    guard: all $($targets.Count) target symbols are defined by the objects"

    # functions = what the objects call
    $called = New-Object 'System.Collections.Generic.HashSet[string]'
    foreach ($o in $objs) {
        $lines = @(& $objdump -d -r $o)
        for ($i = 0; $i -lt $lines.Count - 1; $i++) {
            if ($lines[$i] -match '\scall\s' -and $lines[$i + 1] -match '(?:IMAGE_REL_AMD64_REL32|IMAGE_REL_I386_REL32|DISP32)\s+(\S+)') {
                [void]$called.Add(($Matches[1] -replace '^_', ''))
            }
        }
    }
    $test = Join-Path $PSScriptRoot 'test-front-audio.c'
    $exe = Join-Path $dir 'test-front-audio.exe'
    $common = @($archFlag, '-std=c11', '-O2', '-Wall', '-Wextra', '-no-pie', '-mconsole')
    # The placeholder set grows until the link succeeds; the failing links'
    # errors are the data, so they must not stop the script.
    # EVERY PROTOTYPE DECLARED. An implicit declaration under this file's own
    # flags would give a game function a wrong signature silently - and on x64
    # a returned pointer would be truncated to int. Checked on the driver alone
    # (syntax only), before the link, where -w would otherwise hide it.
    $ErrorActionPreference = 'Continue'
    $protoLog = & $gcc @($archFlag, '-std=c11', '-Wall', '-Wextra',
                         '-Werror=implicit-function-declaration',
                         '-Werror=implicit-int', '-fsyntax-only', $test) 2>&1 | Out-String
    $protoRc = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    if ($protoRc -ne 0) {
        Write-Output $protoLog
        throw 'test-front-audio: the driver does not compile with implicit declarations as errors.'
    }
    Write-Output '  ok    prototypes: the driver compiles with implicit declarations as errors'

    $stub = Join-Path $dir 'placeholders.c'
    $set = New-Object 'System.Collections.Generic.SortedSet[string]'
    $linked = $false
    $fn = @(); $data = @()
    for ($round = 0; $round -lt 14 -and -not $linked; $round++) {
        $fn = @($set | Where-Object { $called.Contains($_) })
        $data = @($set | Where-Object { -not $called.Contains($_) })
        $text = "/* placeholders for game symbols the objects reference */`n" +
                (($fn | ForEach-Object { "long long $_(long long a) { return a; }" }) -join "`n") + "`n" +
                (($data | ForEach-Object { "char $_[1 << 16] __attribute__((aligned(64)));" }) -join "`n") + "`n"
        [IO.File]::WriteAllText($stub, $text)
        $ErrorActionPreference = 'Continue'
        $log = & $gcc ($common + @('-w')) $test $stub @objs -o $exe 2>&1 | Out-String
        $rc = $LASTEXITCODE
        $ErrorActionPreference = 'Stop'
        if ($rc -eq 0) { $linked = $true; break }
        $flat = $log -replace '\s+', ' '
        $new = @([regex]::Matches($flat, "undefined reference to ``([^']+)'") | ForEach-Object { $_.Groups[1].Value })
        # A target symbol must never be answered with a placeholder, even if
        # the pre-link guard above somehow let it through.
        $bad = @($new | Where-Object { $targets -contains $_ })
        if ($bad.Count) {
            Write-Output $log
            throw ("test-front-audio: the link reported a TARGET symbol undefined: " +
                   ($bad -join ', ') + ". It will not be stubbed. Rebuild the objects.")
        }
        $before = $set.Count
        foreach ($n in $new) { [void]$set.Add($n) }
        if ($set.Count -eq $before) { Write-Output $log; throw "test-front-audio ($Architecture) did not link." }
    }
    if (-not $linked) { throw "test-front-audio ($Architecture) did not link." }
    Write-Output "== $Architecture front audio: $($fn.Count) function and $($data.Count) data placeholders"

    $bad = 0
    $scen = @(@('entry'), @('mission'), @('reentry'), @('nosave'), @('commit'),
              @('drag'), @('isolation'), @('nochange'), @('oldpath'),
              @('tabs', '0'), @('tabs', '6'), @('tabs', '8'), @('tabs', '10'), @('tabs', '12'))

    # THE SCENARIO SET, against the driver's own dispatch. A scenario added to
    # test-front-audio.c and not to this list would simply never run, and
    # nothing else here would notice: the list and the dispatch are compared,
    # and a mismatch either way is a failure. The dispatch is the authority -
    # it is where a scenario becomes reachable.
    $dispatched = @([regex]::Matches([IO.File]::ReadAllText($test), 'strcmp\(s,\s*"([a-z]+)"\)') |
                    ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique)
    $listed = @($scen | ForEach-Object { $_[0] } | Sort-Object -Unique)
    $onlyDispatched = @($dispatched | Where-Object { $listed -notcontains $_ })
    $onlyListed = @($listed | Where-Object { $dispatched -notcontains $_ })
    if ($dispatched.Count -eq 0) {
        $bad++
        Write-Output "  FAIL  scenarios: no dispatch was found in test-front-audio.c, so the set could not be compared"
    } elseif ($onlyDispatched.Count -or $onlyListed.Count) {
        $bad++
        Write-Output ("  FAIL  scenarios: the runner's list and the driver's dispatch differ - only dispatched: " +
                      $(if ($onlyDispatched.Count) { $onlyDispatched -join ', ' } else { '(none)' }) +
                      "; only listed: " + $(if ($onlyListed.Count) { $onlyListed -join ', ' } else { '(none)' }))
    } else {
        Write-Output ("  ok    scenarios: all $($dispatched.Count) scenarios the driver dispatches are run (" + ($dispatched -join ', ') + ")")
    }
    foreach ($s in $scen) {
        $label = ($s -join ' ')
        $o = Join-Path $dir (($s -join '-') + '.out')
        $run = Start-Process -FilePath $exe -ArgumentList $s -NoNewWindow -PassThru `
                             -RedirectStandardOutput $o -RedirectStandardError "$o.err"
        $null = $run.Handle
        if (-not $run.WaitForExit(60000)) {
            $run.Kill(); $run.WaitForExit()
            $rc = 'killed after 60 s'
        } else { $rc = $run.ExitCode }
        Get-Content -LiteralPath $o | ForEach-Object { Write-Output $_ }
        $err = (Get-Content -LiteralPath "$o.err" -Raw)
        if ($err) { Write-Output ("  stderr: " + $err.Trim()) }
        $ok = ($rc -is [int] -and $rc -eq 0)
        if (-not $ok) { $bad++ }
        $shown = if ($rc -is [int]) { '0x{0:X8}' -f $rc } else { $rc }
        Write-Output ("  {0}  scenario {1}: exit {2}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $label, $shown)
    }

    # THE LIFECYCLE WIRING, read from the object's own call relocations. The
    # scenarios drive these functions DIRECTLY, so a passing scenario says
    # nothing about whether the game still calls them - and each one is the
    # whole behaviour:
    #
    #   menu_init        -> sl_front_audio_restore   the entry re-apply
    #   frontChangeMenu  -> sl_front_audio_flush     the transition flush, which
    #                                                is what keeps a value set
    #                                                by a drag from being lost
    #                                                when the page is left
    $front = Join-Path $out 'src_game_front.o'
    $lines = @(& $objdump -d -r --no-show-raw-insn $front)
    function Measure-Wiring {
        param([string[]]$Lines, [string]$Caller, [string]$Callee)
        $inFn = $false; $hits = 0; $seen = $false
        foreach ($l in $Lines) {
            # i686 PE decorates every symbol with a leading underscore, x86_64
            # does not, so the function name is compared undecorated.
            if ($l -match '^[0-9a-f]+ <([^>]+)>:') { $inFn = (($Matches[1] -replace '^_', '') -eq $Caller); if ($inFn) { $seen = $true }; continue }
            if (-not $inFn) { continue }
            # The relocation type differs by target - IMAGE_REL_AMD64_REL32 on
            # x86_64, IMAGE_REL_I386_DISP32 on i686 - and the symbol carries the
            # same leading underscore as the function label. Anchored at both
            # ends (whitespace before the name, end of line after it) so a
            # longer symbol merely containing the name cannot match.
            if ($l -match ('(?:REL32|DISP32)\s+_?' + [regex]::Escape($Callee) + '\s*$')) { $hits++ }
        }
        return [pscustomobject]@{ Seen = $seen; Hits = $hits }
    }
    $wiring = @(@('menu_init', 'sl_front_audio_restore'), @('frontChangeMenu', 'sl_front_audio_flush'))
    foreach ($w in $wiring) {
        $m = Measure-Wiring -Lines $lines -Caller $w[0] -Callee $w[1]
        $ok = ($m.Seen -and $m.Hits -ge 1)
        if (-not $ok) { $bad++ }
        Write-Output ("  {0}  wiring: {1} calls {2} ({3} call(s), function {4})" -f `
            $(if ($ok) { 'ok  ' } else { 'FAIL' }), $w[0], $w[1], $m.Hits, $(if ($m.Seen) { 'found' } else { 'NOT FOUND' }))
    }

    # THE WIRING CHECK's OWN NEGATIVE TEST. A relocation check that never
    # answers 0 proves nothing, so the same reader runs over a SCRATCH MUTANT of
    # front.c with the flush call removed, compiled into the scratch folder with
    # the build's own flags. The repository's object is untouched.
    $frontSrc = Join-Path $repo 'src\game\front.c'
    $mutantSrc = Join-Path $dir 'front-mutant.c'
    $text = [IO.File]::ReadAllText($frontSrc)
    $callText = 'sl_front_audio_flush();'
    if ($text.IndexOf($callText) -lt 0) {
        $bad++
        Write-Output "  FAIL  mutant: the flush call was not found in src/game/front.c, so the negative test could not be built"
    } else {
        # the LAST occurrence is the call; the extern declaration above it stays,
        # so the only difference is the call itself
        $i = $text.LastIndexOf($callText)
        [IO.File]::WriteAllText($mutantSrc, $text.Substring(0, $i) + '(void) 0;' + $text.Substring($i + $callText.Length))
        $mutantObj = Join-Path $dir 'front-mutant.o'
        $ErrorActionPreference = 'Continue'
        $mlog = & $gcc $gameFlags -c $mutantSrc -o $mutantObj 2>&1 | Out-String
        $mrc = $LASTEXITCODE
        $ErrorActionPreference = 'Stop'
        if ($mrc -ne 0) {
            # A HARNESS ERROR, not a caught mutant: a mutant that does not
            # compile proves nothing, and reporting it as a failing check would
            # read as "the check caught it".
            Write-Output $mlog
            throw 'test-front-audio: the scratch front.c mutant did not COMPILE, so the wiring check has no negative control. Fix the harness.'
        } else {
            $mlines = @(& $objdump -d -r --no-show-raw-insn $mutantObj)
            $m = Measure-Wiring -Lines $mlines -Caller 'frontChangeMenu' -Callee 'sl_front_audio_flush'
            $mok = ($m.Seen -and $m.Hits -eq 0)
            if (-not $mok) { $bad++ }
            Write-Output ("  {0}  mutant: with the flush call removed the wiring check reports it missing ({1} call(s), function {2})" -f `
                $(if ($mok) { 'ok  ' } else { 'FAIL' }), $m.Hits, $(if ($m.Seen) { 'found' } else { 'NOT FOUND' }))
        }
    }

    $code = if ($bad) { 1 } else { 0 }
} finally {
    $env:PATH = $priorPath
    Set-Location -LiteralPath $priorLocation
}
if ($code -ne 0) { throw "Front audio test failed ($Architecture, kept at $dir)." }
$item = Get-Item -LiteralPath $dir -Force
if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -eq 0 -and
    $item.FullName.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) {
    Remove-Item -LiteralPath $dir -Recurse -Force
}
Write-Output "front audio ($Architecture): pass"
