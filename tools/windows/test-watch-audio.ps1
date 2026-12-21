<#
.SYNOPSIS
    Check the watch's AUDIO child page on the game's own compiled objects: its
    navigation, the three slider rows at their boundaries, what one edit
    applies live, and where each value is persisted.

.DESCRIPTION
    Links build\win64's (x64) or build\win32's (x86) src_game_options.o,
    src_game_file2.o, src_game_crc.o, src_game_sl_ported_asm.o,
    src_platform_sl_settings.o and src_platform_sl_audio.o - build them with
    tools/windows/build.ps1 first - with tools/windows/test-watch-audio.c and
    the shared test-front-audio-fixture.c (built here with the game's headers
    and flags). See test-watch-audio.c for the scenarios; each runs in its own
    process under a 60 s watchdog.

    The objects reference the rest of the game and of SDL. Every symbol the
    link reports undefined is given a placeholder: a function that returns its
    first argument when the objects CALL it (found from their call relocations)
    and zeroed storage otherwise. The test supplies the functions whose results
    the checks depend on - the two volume appliers, the music track appliers,
    the EEPROM writer and its probe, selected_folder_num, and the native
    settings sync.

    A TARGET SYMBOL IS NEVER STUBBED. The placeholder rule is right for the
    rest of the game and wrong for anything under test: a stale object would
    turn a tested function into zeroed storage and the scenario would fault or,
    worse, pass against a stub. So every object's freshness is checked against
    its source, every target symbol is checked against the objects' own symbol
    tables before the link, and the guard has its own negative test.

    SL_CONFIG names a scratch settings file under the test folder, so the
    player's own configuration is never read or written. No save data is read
    or written and the game is not started. The scratch folder is removed after
    a pass and kept after a failure.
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
$names = @('src_game_options.o', 'src_game_file2.o', 'src_game_crc.o',
           'src_game_sl_ported_asm.o', 'src_platform_sl_settings.o', 'src_platform_sl_audio.o')
$objs = @($names | ForEach-Object { Join-Path $out $_ })
foreach ($o in $objs) {
    if (-not (Test-Path -LiteralPath $o)) { throw "No $o. Build the game with tools/windows/build.ps1 -Architecture $Architecture first." }
}

# THE TARGET SYMBOLS: the page's own interface, the values it drives, and the
# persistence paths the checks follow. Each must be DEFINED by one of the
# linked objects (see the note in .DESCRIPTION).
$targets = @(
    'sl_sightline_view', 'sl_sightline_row_count', 'sl_sightline_row_kind',
    'sl_sightline_row_label', 'sl_sightline_click', 'sl_sightline_slide',
    'sl_sightline_back', 'sl_sightline_child_open', 'sl_reset_sightline_row_index',
    'sl_game_volume_pct', 'sl_game_volume_set_pct', 'sl_game_volume_fraction',
    'sl_game_volume_set_fraction', 'sl_game_volume_step',
    'sl_master_volume', 'sl_master_volume_set', 'sl_master_volume_fraction',
    'sl_master_volume_set_fraction', 'sl_master_volume_step',
    'sl_settings_init', 'sl_settings_active', 'sl_settings_get', 'sl_settings_set',
    'sl_settings_path',
    'set_mTrack2Vol', 'get_mTrack2Vol', 'sub_GAME_7F0A91A0',
    'fileClearSavefileForFolder', 'fileSaveSettingsForFolder',
    'fileLoadSettingsForFolder', 'fileGetSaveForFoldernum', 'fileWriteSave',
    'fileGenerateCRC',
    'sl_sightline_slide_release', 'sl_master_volume_hold', 'sl_master_volume_release',
    'sl_settings_batch_begin', 'sl_settings_batch_end'
)

$base = [IO.Path]::GetFullPath((Join-Path $repo 'build\watch-audio-test'))
New-Item -ItemType Directory -Force -Path $base | Out-Null
$dir = [IO.Path]::GetFullPath((Join-Path $base ("$Architecture-" + [guid]::NewGuid().ToString('N'))))
if (-not $dir.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Scratch folder resolved outside the test root.' }
New-Item -ItemType Directory -Path $dir | Out-Null

$priorPath = $env:PATH
$priorConfig = $env:SL_CONFIG
$code = 1
$priorLocation = Get-Location
try {
    $env:PATH = "$mingwBin;$priorPath"
    Set-Location -LiteralPath $repo

    # the fixture: the game's headers and decomp flags (tools/windows/build.ps1).
    # The SAME fixture the front-end audio test uses - one set of save-record
    # and live-volume accessors, two drivers.
    $fixture = Join-Path $dir 'fixture.o'
    $gameFlags = @($archFlag, '-g', '-mno-ms-bitfields', '-std=gnu89', '-fno-toplevel-reorder',
                   '-fms-extensions', '-fno-builtin', '-fno-common', '-w', '-msse2', '-mfpmath=sse',
                   '-DVERSION_US', '-DLANG_US', '-DREFRESH_NTSC', '-DLEFTOVERDEBUG', '-DLEFTOVERSPECTRUM',
                   '-DBUGFIX_R0', '-DBYTEMATCH', '-DTARGET_N64', '-D_LANGUAGE_C',
                   '-I.', '-Iinclude', '-Iinclude/PR', '-Isrc', '-Isrc/game', '-Isrc/inflate', '-Isrc/libultra')
    & $gcc $gameFlags -c (Join-Path $PSScriptRoot 'test-front-audio-fixture.c') -o $fixture
    if ($LASTEXITCODE -ne 0) { throw 'The fixture did not compile.' }
    $objs += @($fixture)

    # ---- the guard: fresh objects, and every target symbol really defined ----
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
        throw ("test-watch-audio: these objects are older than their sources - rebuild with " +
               "tools/windows/build.ps1 -Architecture $Architecture first:`n  " + ($stale -join "`n  "))
    }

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

    $probe = 'sl_watch_audio_symbol_that_does_not_exist'
    $probeMissing = @(Get-MissingTargets -Names @($probe) -Defined $defined)
    if ($probeMissing.Count -ne 1) {
        throw "test-watch-audio: the target-symbol guard did not report a deliberately missing symbol ($probe). The guard is not working; fix it before trusting this run."
    }
    Write-Output "  ok    guard: a deliberately missing target symbol is reported ($probe)"

    $missing = @(Get-MissingTargets -Names $targets -Defined $defined)
    if ($missing.Count) {
        throw ("test-watch-audio: these target symbols are not defined by the linked objects, " +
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
    $test = Join-Path $PSScriptRoot 'test-watch-audio.c'
    $exe = Join-Path $dir 'test-watch-audio.exe'
    $common = @($archFlag, '-std=c11', '-O2', '-Wall', '-Wextra', '-no-pie', '-mconsole')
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
        throw 'test-watch-audio: the driver does not compile with implicit declarations as errors.'
    }
    Write-Output '  ok    prototypes: the driver compiles with implicit declarations as errors'

    $stub = Join-Path $dir 'placeholders.c'
    $set = New-Object 'System.Collections.Generic.SortedSet[string]'
    $linked = $false
    $fn = @(); $data = @()
    for ($round = 0; $round -lt 14 -and -not $linked; $round++) {
        $fn = @($set | Where-Object { $called.Contains($_) })
        $data = @($set | Where-Object { -not $called.Contains($_) })
        $text = "/* placeholders for game and SDL symbols the objects reference */`n" +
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
        $bad = @($new | Where-Object { $targets -contains $_ })
        if ($bad.Count) {
            Write-Output $log
            throw ("test-watch-audio: the link reported a TARGET symbol undefined: " +
                   ($bad -join ', ') + ". It will not be stubbed. Rebuild the objects.")
        }
        $before = $set.Count
        foreach ($n in $new) { [void]$set.Add($n) }
        if ($set.Count -eq $before) { Write-Output $log; throw "test-watch-audio ($Architecture) did not link." }
    }
    if (-not $linked) { throw "test-watch-audio ($Architecture) did not link." }
    Write-Output "== $Architecture watch audio: $($fn.Count) function and $($data.Count) data placeholders"

    $bad = 0
    $scen = @('selfcheck', 'nav', 'sliders', 'live', 'hold', 'click', 'persist')

    # THE SCENARIO SET, against the driver's own dispatch: a scenario added to
    # the driver and not here would simply never run.
    $dispatched = @([regex]::Matches([IO.File]::ReadAllText($test), 'strcmp\(s,\s*"([a-z]+)"\)') |
                    ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique)
    $listed = @($scen | Sort-Object -Unique)
    $onlyDispatched = @($dispatched | Where-Object { $listed -notcontains $_ })
    $onlyListed = @($listed | Where-Object { $dispatched -notcontains $_ })
    if ($dispatched.Count -eq 0) {
        $bad++
        Write-Output "  FAIL  scenarios: no dispatch was found in test-watch-audio.c, so the set could not be compared"
    } elseif ($onlyDispatched.Count -or $onlyListed.Count) {
        $bad++
        Write-Output ("  FAIL  scenarios: the runner's list and the driver's dispatch differ - only dispatched: " +
                      $(if ($onlyDispatched.Count) { $onlyDispatched -join ', ' } else { '(none)' }) +
                      "; only listed: " + $(if ($onlyListed.Count) { $onlyListed -join ', ' } else { '(none)' }))
    } else {
        Write-Output ("  ok    scenarios: all $($dispatched.Count) scenarios the driver dispatches are run (" + ($dispatched -join ', ') + ")")
    }

    foreach ($s in $scen) {
        $o = Join-Path $dir ($s + '.out')
        # A SCRATCH SETTINGS FILE PER SCENARIO: sl_settings.c resolves
        # SL_CONFIG to its store, so the player's own configuration is never
        # opened, read or replaced by this test.
        $env:SL_CONFIG = Join-Path $dir ("settings-$s.ini")
        $run = Start-Process -FilePath $exe -ArgumentList @($s) -NoNewWindow -PassThru `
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
        Write-Output ("  {0}  scenario {1}: exit {2}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $s, $shown)
    }

    # THE PAGE's WIRING, read from the object's own call relocations: the watch
    # pointer layer must reach the page through these two entry points. The
    # scenarios call them directly and cannot see a call site.
    # i686 PE decorates every symbol with a leading underscore and names the
    # relocation DISP32; x86_64 uses neither. Both are accepted, anchored at
    # both ends so a longer symbol merely containing the name cannot match.
    function Measure-Calls {
        param([string[]]$Lines, [string]$Caller, [string]$Callee)
        $inFn = $false; $hits = 0; $seen = $false
        foreach ($l in $Lines) {
            if ($l -match '^[0-9a-f]+ <([^>]+)>:') { $inFn = (($Matches[1] -replace '^_', '') -eq $Caller); if ($inFn) { $seen = $true }; continue }
            if (-not $inFn) { continue }
            if ($l -match ('(?:REL32|DISP32)\s+_?' + [regex]::Escape($Callee) + '\s*$')) { $hits++ }
        }
        return [pscustomobject]@{ Seen = $seen; Hits = $hits }
    }

    # THE WIRING, per CALLER, from the object's own call relocations. The
    # scenarios call the page's functions directly, so only this can show that
    # the pointer layer still reaches them - and, for the release, that EVERY
    # path a held edit can end by still has its call:
    #
    #   sl_watch_pointer_release   mouse-up
    #   go_to_page                 the page change
    #   sl_watch_pointer_frame     TWO paths share this caller - the watch
    #                              closing (the not-interactive branch) and the
    #                              quick click after apply_click. A relocation
    #                              check cannot tell them apart inside one
    #                              function, so the COUNT is what stands for
    #                              them: at least two calls.
    $ptr = Join-Path $out 'src_native_sl_watch_pointer.o'
    $wiring = @(@('apply_click', 'sl_sightline_click', 1),
                @('apply_click', 'sl_sightline_slide', 1),
                @('sl_watch_pointer_release', 'sl_sightline_slide_release', 1),
                @('go_to_page', 'sl_sightline_slide_release', 1),
                @('sl_watch_pointer_frame', 'sl_sightline_slide_release', 2))
    if (-not (Test-Path -LiteralPath $ptr)) {
        $bad++
        Write-Output "  FAIL  wiring: no src_native_sl_watch_pointer.o to read"
    } else {
        $lines = @(& $objdump -d -r --no-show-raw-insn $ptr)
        foreach ($w in $wiring) {
            $m = Measure-Calls -Lines $lines -Caller $w[0] -Callee $w[1]
            $ok = ($m.Seen -and $m.Hits -ge $w[2])
            if (-not $ok) { $bad++ }
            Write-Output ("  {0}  wiring: {1} calls {2} ({3} call(s), at least {4}, function {5})" -f `
                $(if ($ok) { 'ok  ' } else { 'FAIL' }), $w[0], $w[1], $m.Hits, $w[2],
                $(if ($m.Seen) { 'found' } else { 'NOT FOUND' }))
        }

        # THE WIRING CHECK's OWN NEGATIVE TEST: a SCRATCH MUTANT of
        # sl_watch_pointer.c with the WATCH-CLOSE release removed, compiled
        # here with the build's flags. The check must report that caller short.
        # The repository's own object is untouched.
        $ptrSrc = Join-Path $repo 'src\native\sl_watch_pointer.c'
        $mutSrc = Join-Path $dir 'watch-pointer-mutant.c'
        $text = [IO.File]::ReadAllText($ptrSrc)
        $closeCall = @"
        /* THE WATCH CLOSING (or not yet interactive): a drag held into the
         * close ends here, and what it deferred is written. */
        sl_sightline_slide_release();
"@
        $closeCall = $closeCall -replace "`r`n", "`n"
        $flat = $text -replace "`r`n", "`n"
        if ($flat.IndexOf($closeCall) -lt 0) {
            $bad++
            Write-Output '  FAIL  mutant: the watch-close release call was not found verbatim, so the negative test could not be built'
        } else {
            [IO.File]::WriteAllText($mutSrc, $flat.Replace($closeCall, "`n"))
            $mutObj = Join-Path $dir 'watch-pointer-mutant.o'
            $ErrorActionPreference = 'Continue'
            # -Isrc/native as well: the mutant lives in the scratch folder, so
            # the source's own directory is not on the quoted-include path.
            $mlog = & $gcc $gameFlags '-Isrc/native' -c $mutSrc -o $mutObj 2>&1 | Out-String
            $mrc = $LASTEXITCODE
            $ErrorActionPreference = 'Stop'
            if ($mrc -ne 0) {
                # A HARNESS ERROR, not a caught mutant: a mutant that does not
                # compile proves nothing, and reporting it as a failing check
                # would read as "the check caught it".
                Write-Output $mlog
                throw 'test-watch-audio: the scratch sl_watch_pointer.c mutant did not COMPILE, so the wiring check has no negative control. Fix the harness.'
            } else {
                $mlines = @(& $objdump -d -r --no-show-raw-insn $mutObj)
                $m = Measure-Calls -Lines $mlines -Caller 'sl_watch_pointer_frame' -Callee 'sl_sightline_slide_release'
                $mok = ($m.Seen -and $m.Hits -lt 2)
                if (-not $mok) { $bad++ }
                Write-Output ("  {0}  mutant: with the watch-close release removed the wiring check reports sl_watch_pointer_frame short ({1} call(s), function {2})" -f `
                    $(if ($mok) { 'ok  ' } else { 'FAIL' }), $m.Hits, $(if ($m.Seen) { 'found' } else { 'NOT FOUND' }))
            }
        }
    }

    $code = if ($bad) { 1 } else { 0 }
} finally {
    $env:PATH = $priorPath
    $env:SL_CONFIG = $priorConfig
    Set-Location -LiteralPath $priorLocation
}
if ($code -ne 0) { throw "Watch audio test failed ($Architecture, kept at $dir)." }
$item = Get-Item -LiteralPath $dir -Force
if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -eq 0 -and
    $item.FullName.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) {
    Remove-Item -LiteralPath $dir -Recurse -Force
}
Write-Output "watch audio ($Architecture): pass"
