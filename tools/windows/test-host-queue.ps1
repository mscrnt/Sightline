<#
.SYNOPSIS
    Build and run the host audio queue fixture against a real SDL device.

.DESCRIPTION
    Compiles tools/native/hostqueue_test.c against src/platform/sl_audio.c with
    the platform class's own flags and runs it on SDL's `dummy` audio backend,
    which has a real drain thread at the real period. Each case asserts on the
    PRODUCTION report text - the `HOSTQUEUE` lines sl_audio_report writes - so a
    pass proves the shipped log says what a reader of a run archive will see.

    Three properties are under test, each with a control that must break it:

      the first-audible bound    removes only queued startup silence once,
                                 before the first audible block enters SDL.
                                 Control: SL_AUDIO_ONSET_TRIM=0 leaves the
                                 same cold-start burst queued.

      the pre-audible queue bound  OFF unless SL_AUDIO_PRIME is set, and the
                                   first case asserts exactly that. Set, it
                                   acts only while every submitted sample has
                                   been zero, so it can never remove audible
                                   audio. Control: SL_AUDIO_PRIME=0 must let
                                   the queue grow without bound.
      the latency cap              drops blocks above SL_AUDIO_LAT_CAP. Control:
                                   unset, nothing is dropped.
      the start-up reserve         the device is held stopped until the queue
                                   first reaches the rate loop's target, or at
                                   the latest until the first non-zero sample.
                                   Asserted on an arm that submits silence
                                   first, as production does while a level
                                   loads. Controls: SL_AUDIO_PREROLL=0 must
                                   leave audible content arriving on a thin
                                   queue, and with the correction off there is
                                   no target, so the hold must be inert and say
                                   which of the two reasons applied. The dump
                                   must be byte-identical across all three.

      the excursion record      the per-submit AUDIOEV / AUDIOEVSUM lines. Two
                                arms form a matched pair: `seeded` starts the
                                device queue at the depth the loop steers at
                                and must produce NO episode over ~12000
                                examined submits, and `hitch` adds one
                                commanded producer stall that must be reported
                                as a `gap` episode inside the commanded window
                                and at least as long as the stall. The
                                uncorrected `drift` arm and the device-stall
                                `burst` arm supply the two `deep` shapes.
                                Controls: SL_AUDIO_EV=0 must sample and print
                                nothing while still saying so, and
                                SL_AUDIO_EV_MAX=2 must print two lines and
                                account for the rest as suppressed. The
                                documented line budget is measured on every
                                line the binary emitted, not assumed.

    Also asserted: the SL_AUDIO_DUMP bytes are identical under every one of
    those settings. The dump is written before the device path, so no host-side
    queue policy may change what a parity comparison reads.

    The MASTER VOLUME is covered the same way, and it is the one thing this
    path applies of its own:

      the gain's arithmetic  sl_audio_master_apply over crafted samples - 0,
                             full, intermediate, both signs, both s16 end
                             points - plus the invariants it rests on: no
                             percent raises a sample's magnitude (so it cannot
                             clip) and a higher percent is never quieter.
      end to end             five percents through the real submit path and a
                             real device. The expected output peak is computed
                             in this script from the peak the fixture
                             generated, never from the code under test and
                             never as a ratio of the submit-side peak.
                             Control: the submit-side figures and the dump
                             must be identical at every percent.
      applied live           the percent changed between two submits in one
                             process: a value read once at start-up passes the
                             case above and fails this one.
      a refused block        a block SDL would not take must count as a
                             refusal and not as output. SDL cannot be made to
                             refuse on demand, so the fixture installs the
                             sink seam sl_audio.h documents; the control is
                             the same seam accepting.

    Endpoint selection is covered too, because it is the other way this path
    goes quietly wrong:

      the resolver          SL_AUDIO_DEVICE must name EXACTLY ONE endpoint.
                            Driven against fixed device lists, since the real
                            list belongs to the host and the dummy backend
                            enumerates a single output.
      refusing end to end   an unmatched name must leave NO device open. The
                            run is silent and prints no HOSTQUEUE line; it is
                            not pointed at another endpoint.

    Writes only inside its own timestamped run folder under
    build\hostqueue-test\<arch>, and never deletes a previous run.
#>
[CmdletBinding()]
param(
    [string]$Msys2Root,
    [ValidateSet('x86', 'x64')][string]$Architecture = 'x64'
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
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
$pkgconf = Join-Path $mingwBin 'pkgconf.exe'
$sdlRaw = (& $pkgconf --cflags sdl2) -join ' '
if ($LASTEXITCODE -ne 0 -or -not $sdlRaw) { throw 'pkgconf could not describe sdl2.' }
$sdlFlags = @($sdlRaw -split '\s+' | Where-Object { $_ -ne '' -and $_ -ne '-Dmain=SDL_main' }) + '-DSDL_MAIN_HANDLED'

# EVIDENCE IS NEVER DELETED. Every run gets its own timestamped directory and
# refuses to start unless that directory is new and empty, so the logs, dumps
# and binary an earlier run was reported from stay exactly where they were.
# This script contains no delete and no recursive move: an earlier version
# cleared this tree at startup, and a verification re-run of it destroyed the
# output a result had already been published from.
$scratchRoot = Join-Path $repo "build\hostqueue-test\$Architecture"
New-Item -ItemType Directory -Force -Path $scratchRoot | Out-Null
$stamp = (Get-Date).ToString('yyyyMMdd-HHmmss')
$scratch = Join-Path $scratchRoot $stamp
$bump = 0
while (Test-Path -LiteralPath $scratch) {
    $bump++
    if ($bump -gt 99) { throw "test-host-queue.ps1: no free run directory under $scratchRoot." }
    $scratch = Join-Path $scratchRoot ('{0}-{1:d2}' -f $stamp, $bump)
}
# No -Force: creation must fail rather than adopt an existing directory.
New-Item -ItemType Directory -Path $scratch | Out-Null
if ((Get-ChildItem -LiteralPath $scratch -Force | Measure-Object).Count -ne 0) {
    throw "test-host-queue.ps1: run directory is not empty: $scratch"
}
$exe = Join-Path $scratch 'hostqueue_test.exe'

# The platform class's own flags, as tools/windows/build.ps1 applies them to
# src/platform: -Werror=implicit-function-declaration is load-bearing here (a
# missing prototype truncates a pointer on x64 silently under -w).
$flags = @('-w', '-mno-ms-bitfields', '-Werror=implicit-function-declaration',
           '-msse2', '-mfpmath=sse', '-O2', '-fno-strict-aliasing') + $sdlFlags
# sl_settings.c comes in because the MASTER VOLUME row lives in the settings
# store and sl_audio.c reads it at every submit. The store is never activated
# here (sl_settings_init is not called), so it answers from memory and writes
# no file; each case also points SL_CONFIG at its own directory, so the
# player's config cannot be read or written even if that changed.
$sources = @((Join-Path $repo 'tools\native\hostqueue_test.c'),
             (Join-Path $repo 'src\platform\sl_audio.c'),
             (Join-Path $repo 'src\platform\sl_settings.c'))
# cc1.exe resolves its own DLLs from PATH and dies silently without the MinGW
# bin directory on it, so the directory goes on PATH and not only on argv.
$priorPath = $env:PATH
try {
    $env:PATH = "$mingwBin;$priorPath"
    & $gcc @flags @sources '-o' $exe '-lmingw32' '-lSDL2'
    if ($LASTEXITCODE -ne 0) { throw "test-host-queue.ps1: compile failed ($LASTEXITCODE)." }
}
finally { $env:PATH = $priorPath }

# The game's own SDL2.dll, so the fixture runs against the shipped library.
$dllDir = Join-Path $repo ("build\win" + $(if ($Architecture -eq 'x64') { '64' } else { '32' }))
foreach ($dll in @('SDL2.dll', 'libwinpthread-1.dll')) {
    $src = Join-Path $dllDir $dll
    if (Test-Path -LiteralPath $src) { Copy-Item -LiteralPath $src -Destination $scratch }
    else {
        $src = Join-Path $mingwBin $dll
        if (Test-Path -LiteralPath $src) { Copy-Item -LiteralPath $src -Destination $scratch }
    }
}

$fails = 0
$checks = 0
function Confirm-Case {
    param([string]$What, [bool]$Ok, [string]$Detail)
    $script:checks++
    if ($Ok) { Write-Host ("  {0,-58} ok    {1}" -f $What, $Detail) }
    else { $script:fails++; Write-Host ("  {0,-58} FAIL  {1}" -f $What, $Detail) }
}

# Absent fields read back as -1 rather than throwing: the device cases open no
# device on purpose, so for them the absence of a HOSTQUEUE line is the result.
function Get-Num {
    param([string]$Text, [string]$Pattern)
    $m = [regex]::Match($Text, $Pattern)
    if ($m.Success) { return [double]$m.Groups[1].Value }
    return -1
}
function Get-Str {
    param([string]$Text, [string]$Pattern)
    $m = [regex]::Match($Text, $Pattern)
    if ($m.Success) { return $m.Groups[1].Value }
    return ''
}

function Invoke-Case {
    param([string]$Name, [string]$Mode, [hashtable]$Env, [string]$Extra,
          [string[]]$ExtraArgs)

    $dir = Join-Path $scratch $Name
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    $dump = Join-Path $dir 'audio.s16'
    $outFile = Join-Path $dir 'out.txt'
    $errFile = Join-Path $dir 'err.txt'
    $vars = @{
        'SL_AUDIO'        = '1'
        'SDL_AUDIODRIVER' = 'dummy'
        'SL_AUDIO_DUMP'   = $dump
        'SL_AUDIO_STATS'  = '1'
        # The settings store is never activated here, but the override is set
        # regardless so no case can reach the player's own config.
        'SL_CONFIG'       = (Join-Path $dir 'config.ini')
        # THE RATE CORRECTION IS PINNED, NEVER INHERITED. Every case states
        # which path it is testing, and the value comes from this table or from
        # the case's own Env, never from the environment the script was started
        # in - a gate that passed or failed depending on the caller's shell is
        # not a gate. The DEFAULT here is 0, the uncorrected path, because the
        # gain and identity cases below assert byte-exact host output, which is
        # a property of that path alone: with the correction on, the steady
        # ratio is near unity but not at it, so the device gets a resampling of
        # the submitted block rather than a copy of it (sl_audio.h). The cases
        # that exercise the correction set it to 1 explicitly and assert
        # properties suited to it.
        'SL_AUDIO_RATE'   = '0'
        # Most fixtures assert the established direct-rate output. Pin that
        # route; the default-output case below tests an ordinary launch.
        'SL_AUDIO_OUTPUT_RATE' = '22047'
    }
    foreach ($k in $Env.Keys) { $vars[$k] = $Env[$k] }
    $saved = @{}
    foreach ($k in $vars.Keys) { $saved[$k] = [Environment]::GetEnvironmentVariable($k) }
    foreach ($k in @('SL_AUDIO_PRIME', 'SL_AUDIO_ONSET_TRIM',
                     'SL_AUDIO_OUTPUT_RATE',
                     'SL_AUDIO_LAT_CAP', 'SL_AUDIO_DEVICE',
                     'SL_MASTER_VOLUME', 'SL_AUDIO_RATE_CAP_PPM',
                     'SL_AUDIO_QUEUE_TARGET', 'SL_AUDIO_PREROLL',
                     # The excursion record's controls, cleared for the same
                     # reason: a gate that passed or failed depending on the
                     # caller's shell is not a gate.
                     'SL_AUDIO_EV', 'SL_AUDIO_EV_MAX', 'SL_AUDIO_EV_SPAN',
                     'SL_AUDIO_EV_DEEP', 'SL_AUDIO_EV_GAP',
                     # The post-gap device hold, cleared so the cases exercise
                     # the scoped default rather than inheriting an override.
                     'SL_AUDIO_GAP_HOLD', 'SL_AUDIO_GAP_HOLD_MIN',
                     # The per-window record's controls, cleared for the same
                     # reason: it is ON by default, so a case that inherited
                     # SL_AUDIO_WIN=0 from the shell would assert the absence of
                     # lines the product does print.
                     'SL_AUDIO_WIN', 'SL_AUDIO_WIN_MAX', 'SL_AUDIO_WIN_S')) {
        if (-not $saved.ContainsKey($k)) { $saved[$k] = [Environment]::GetEnvironmentVariable($k) }
        if (-not $vars.ContainsKey($k)) { [Environment]::SetEnvironmentVariable($k, $null) }
    }
    try {
        foreach ($k in $vars.Keys) { [Environment]::SetEnvironmentVariable($k, $vars[$k]) }
        # ExtraArgs carries the positional layouts the fake-device and onset
        # modes take (hostqueue_test.c's usage line); Extra stays for the
        # single-argument modes so no existing case changes.
        $argList = if ($ExtraArgs) { @($Mode) + $ExtraArgs }
                   elseif ($Extra) { @($Mode, $Extra) }
                   else { @($Mode) }
        $p = Start-Process -FilePath $exe -ArgumentList $argList -NoNewWindow -PassThru `
                           -WorkingDirectory $scratch `
                           -RedirectStandardOutput $outFile -RedirectStandardError $errFile
        # Touch Handle before waiting: Start-Process -PassThru otherwise loses
        # ExitCode on this host.
        $null = $p.Handle
        $p.WaitForExit()
        $code = $p.ExitCode
    }
    finally {
        foreach ($k in $saved.Keys) { [Environment]::SetEnvironmentVariable($k, $saved[$k]) }
    }
    $text = (Get-Content -Raw -LiteralPath $errFile) + "`n" + (Get-Content -Raw -LiteralPath $outFile)
    [pscustomobject]@{
        Name = $Name; Exit = $code; Text = $text; Dump = $dump; Dir = $dir
        Clears   = [int](Get-Num $text 'prime_clears=(\d+)')
        Dropped  = [int](Get-Num $text 'prime_dropped=(\d+)B')
        OnsetBefore = [int](Get-Num $text 'HOSTONSET before=(\d+)B')
        OnsetAfter  = [int](Get-Num $text 'HOSTONSET before=\d+B after=(\d+)B')
        OnsetTrim   = [int](Get-Num $text 'HOSTONSET[^\r\n]*? trimmed=(\d+)B')
        PacedLast   = [double](Get-Num $text 'PACEDSUM[^\r\n]*? q_last=([0-9.]+)')
        CapDrops = [int](Get-Num $text 'cap_drops=(\d+)')
        LatMax   = [double](Get-Num $text 'lat_max=([0-9.]+)s')
        # empty_at_submit, NOT "dry": the count is taken at a game submit, and
        # the device's own current buffer may have covered every one of them.
        #
        # ANCHORED TO THE HOSTQUEUE LINE, and that anchor is load-bearing. The
        # once-a-second AUDIOLAT line carries fields of the same four names
        # while they are still being accumulated, and Get-Num takes the FIRST
        # match in the combined output - so an unanchored pattern reads the
        # RUN TOTAL only for as long as no AUDIOLAT line happens to precede it.
        # These patterns were unanchored and read the right number by luck: the
        # fake-device arms raced through their virtual seconds faster than
        # AUDIOLAT's one-second gate, so none was printed. Once the fixture drove
        # the clock seam those arms printed one per virtual second, the first
        # with every counter still at zero, and six cases began reporting
        # "of 0 sampled" - an assertion that was reading a different line, not
        # a product that had changed. The run total lives on HOSTQUEUE and
        # nowhere else, so that is what is matched.
        EmptyAtSubmit = [int](Get-Num $text 'HOSTQUEUE empty_at_submit=(\d+)')
        BelowPeriod   = [int](Get-Num $text 'HOSTQUEUE empty_at_submit=\d+ below_period=(\d+)')
        Sampled       = [int](Get-Num $text 'HOSTQUEUE[^\r\n]*? sampled=(\d+)')
        QFail    = [int](Get-Num $text 'HOSTQUEUE[^\r\n]*? qfail=(\d+)')
        # THE RATE STAGE, from the production HOSTRATE line, so a case can
        # assert on what the shipped log reports rather than on its own idea of
        # what the stage did. RateOn is read back rather than assumed: it is
        # how each case proves which path it actually ran.
        RateOn      = [int](Get-Num $text 'HOSTRATE on=(\d+)')
        RateApplied = [double](Get-Num $text 'HOSTRATE on=\d+ target=[0-9.]+s cap=\d+ppm applied=([+-][0-9.]+)ppm')
        RateCap     = [int](Get-Num $text 'HOSTRATE on=\d+ target=[0-9.]+s cap=(\d+)ppm')
        RateFramesIn  = [double](Get-Num $text 'frames_in=(\d+)')
        RateFramesOut = [double](Get-Num $text 'frames_out=(\d+)')
        RateClipped   = [int](Get-Num $text 'clipped=(\d+)')
        RateBypassed  = [int](Get-Num $text 'bypassed=(\d+)')
        RateResets    = [int](Get-Num $text 'resets=(\d+)')
        RateShort     = [int](Get-Num $text 'short=(\d+)')
        RateCfgOn     = [int](Get-Num $text 'HOSTRATECFG on=(\d+)')
        RateEnvValue  = (Get-Str $text 'HOSTRATEENV SL_AUDIO_RATE=(\S+)')
        RateFloored   = [int](Get-Num $text 'floored=(\d+)')
        # The fake-device arms and the self-test modes.
        VerdictPass   = [int](Get-Num $text 'pass=(\d+) inconclusive=\d+')
        VerdictIncon  = [int](Get-Num $text 'pass=\d+ inconclusive=(\d+)')
        WorstDevMs    = [double](Get-Num $text 'worst_dev_ms=([0-9.]+)')
        SlopeMsMin    = [double](Get-Num $text 'slope_ms_per_min=([+-]?[0-9.]+)')
        Windows       = [int](Get-Num $text 'complete_windows=(\d+)')
        Starve        = [int](Get-Num $text 'starve=(\d+)')
        KernelFails   = [int](Get-Num $text 'KERNEL failures=(\d+)')
        VerdictFails  = [int](Get-Num $text 'VERDICTCASES failures=(\d+)')
        OnsetFails    = [int](Get-Num $text 'ONSETSUM blocks=\d+ in_samples=\d+ out_samples=\d+ failures=(\d+)')
        LowResBlocks  = [int](Get-Num $text 'blocks_under_one_period_while_removing=(\d+)')
        LowResFrames  = [int](Get-Num $text 'frames_still_removed_there=(\d+)')
        # THE START-UP RESERVE. Two sources, deliberately: the production
        # HOSTPREROLL line (what a reader of a run archive sees) and the
        # fixture's own FAKEPREROLL line (what the model measured at the first
        # audible submit). Every pattern is anchored to its own line because
        # both carry a why="..." field, and an unanchored match would read one
        # line's reason off the other.
        PreTarget     = [int](Get-Num $text 'HOSTPREROLL target=(\d+)B')
        PreTargetS    = [double](Get-Num $text 'HOSTPREROLL target=\d+B target_s=([0-9.]+)')
        PreHeld       = [int](Get-Num $text 'HOSTPREROLL[^\n]*? held=(\d+)')
        PreAt         = [int](Get-Num $text 'HOSTPREROLL[^\n]*? at=(\d+)B')
        PreAtS        = [double](Get-Num $text 'HOSTPREROLL[^\n]*? at=\d+B at_s=([0-9.]+)')
        PrePaused     = [int](Get-Num $text 'HOSTPREROLL[^\n]*? still_paused=(\d+)')
        PreWhy        = (Get-Str $text 'HOSTPREROLL[^\n]*? why="([^"]*)"')
        FakeSilenceS  = [double](Get-Num $text 'FAKEPREROLL[^\n]*? silence_s=([0-9.]+)')
        FakeAudibleAt = [double](Get-Num $text 'FAKEPREROLL[^\n]*? audible_at=([0-9.-]+)')
        FakeAudibleQ  = [int](Get-Num $text 'FAKEPREROLL[^\n]*? audible_q=(\d+)B')
        FakeAudibleQS = [double](Get-Num $text 'FAKEPREROLL[^\n]*? audible_q=\d+B=([0-9.]+)s')
        FakeOnePeriod = [double](Get-Num $text 'FAKEPREROLL[^\n]*? one_period=([0-9.]+)s')
        FakeHeldBlocks= [int](Get-Num $text 'FAKEPREROLL[^\n]*? model_held_blocks=(\d+)')
        FakePaused    = [int](Get-Num $text 'FAKEPREROLL[^\n]*? still_paused=(\d+)')
        FakeWhy       = (Get-Str $text 'FAKEPREROLL[^\n]*? why="([^"]*)"')
        # THE EXCURSION RECORD, from the production AUDIOEVSUM line - so a case
        # asserts on what a reader of a run archive sees, not on a counter this
        # script could have read through an accessor. EvObserved is the
        # DENOMINATOR: every zero below is paired with it, because episodes=0
        # means "no excursion" only when something was looked at.
        EvOn        = [int](Get-Num $text 'AUDIOEVSUM on=(\d+)')
        EvSubmits   = [int](Get-Num $text 'AUDIOEVSUM on=\d+ submits=(\d+)')
        EvObserved  = [int](Get-Num $text 'AUDIOEVSUM[^\n]*? observed=(\d+)')
        EvEpisodes  = [int](Get-Num $text 'AUDIOEVSUM[^\n]*? episodes=(\d+)')
        EvEmitted   = [int](Get-Num $text 'AUDIOEVSUM[^\n]*? emitted=(\d+)')
        EvSuppressed= [int](Get-Num $text 'AUDIOEVSUM[^\n]*? suppressed=(\d+)')
        EvCap       = [int](Get-Num $text 'AUDIOEVSUM[^\n]*? cap=(\d+)')
        EvTrigEmpty = [int](Get-Num $text 'AUDIOEVSUM[^\n]*? trig_empty=(\d+)')
        EvTrigLow   = [int](Get-Num $text 'AUDIOEVSUM[^\n]*? trig_low=(\d+)')
        EvTrigDeep  = [int](Get-Num $text 'AUDIOEVSUM[^\n]*? trig_deep=(\d+)')
        EvTrigGap   = [int](Get-Num $text 'AUDIOEVSUM[^\n]*? trig_gap=(\d+)')
        EvTrigSat   = [int](Get-Num $text 'AUDIOEVSUM[^\n]*? trig_sat=(\d+)')
        EvGapWorst  = [double](Get-Num $text 'AUDIOEVSUM[^\n]*? gap_worst=([0-9.]+)s')
        EvGapWorstOrd = [int](Get-Num $text 'AUDIOEVSUM[^\n]*? gap_worst_ord=(\d+)')
        EvGapWorstWall= [double](Get-Num $text 'AUDIOEVSUM[^\n]*? gap_worst_wall=([0-9.]+)')
        EvQHighest  = [double](Get-Num $text 'AUDIOEVSUM[^\n]*? q_highest=\d+B=([0-9.]+)s')
        EvQHighWall = [double](Get-Num $text 'AUDIOEVSUM[^\n]*? q_highest_ord=\d+ q_highest_wall=([0-9.]+)')
        EvThrDeep   = [double](Get-Num $text 'AUDIOEVSUM[^\n]*? thr_deep=\d+B=([0-9.]+)s')
        EvClock     = (Get-Str $text 'AUDIOEVSUM[^\n]*? clock=(\S+)')
        EvBytes     = [int](Get-Num $text 'AUDIOEVSUM[^\n]*? bytes=(\d+)')
        # Every AUDIOEV episode line, whole, so a case can read the FIRST
        # episode's kind and window rather than a run total.
        EvLines     = @([regex]::Matches($text, '(?m)^AUDIOEV #\d+ [^\r\n]*') |
                        ForEach-Object { $_.Value })
        EvSumLine   = (Get-Str $text '(?m)^(AUDIOEVSUM [^\r\n]*)')
        # THE DRAIN-SERVICE ATTRIBUTION, from the production AUDIODRAIN line.
        # Every pattern is anchored to that line for the reason the HOSTQUEUE
        # patterns are: `observed=`, `gap_worst=` and `gap_worst_ord=` are also
        # AUDIOEVSUM field names, and an unanchored match would read one line's
        # figures off the other.
        DrObserved  = [int](Get-Num $text 'AUDIODRAIN observed=(\d+)')
        DrDrains    = [int](Get-Num $text 'AUDIODRAIN[^\n]*? drains=(\d+)')
        DrSpan      = [int](Get-Num $text 'AUDIODRAIN[^\n]*? span=(\d+)')
        DrWindow    = [double](Get-Num $text 'AUDIODRAIN[^\n]*? window=([0-9.]+)s')
        DrPerSubmit = [double](Get-Num $text 'AUDIODRAIN[^\n]*? per_submit=([0-9.]+)')
        DrSvcMean   = [double](Get-Num $text 'AUDIODRAIN[^\n]*? svc_mean=([0-9.]+)s')
        DrSvcMax    = [double](Get-Num $text 'AUDIODRAIN[^\n]*? svc_max=([0-9.]+)s')
        DrSvcMaxOrd = [int](Get-Num $text 'AUDIODRAIN[^\n]*? svc_max_ord=(\d+)')
        DrSvcMaxWall= [double](Get-Num $text 'AUDIODRAIN[^\n]*? svc_max_wall=([0-9.]+)')
        DrSvcMaxGap = [double](Get-Num $text 'AUDIODRAIN[^\n]*? svc_max_gap=([0-9.]+)s')
        DrSvcMaxDr  = [int](Get-Num $text 'AUDIODRAIN[^\n]*? svc_max_drains=(\d+)')
        DrSvcRatio  = [double](Get-Num $text 'AUDIODRAIN[^\n]*? svc_ratio=([0-9.]+)')
        DrGapWorst  = [double](Get-Num $text 'AUDIODRAIN[^\n]*? gap_worst=([0-9.]+)s')
        DrGapWorstDr= [int](Get-Num $text 'AUDIODRAIN[^\n]*? gap_worst_drains=(\d+)')
        DrLine      = (Get-Str $text '(?m)^(AUDIODRAIN [^\r\n]*)')
        DrBlockedSaid= ($text -match 'which is a BLOCKED FRAME and not a device')
        DrNothingSaid= ($text -match 'the drain service was not observed across two')
        # THE POST-GAP DEVICE HOLD. Two sources for the same reason the
        # pre-roll has two: the production HOSTGAPHOLD line is what a reader of
        # an archive sees, and the fixture's FAKEHOLD line is what the model
        # honoured. One without the other is a fixture measuring a transport
        # that is not the one under test.
        HoldOn        = [int](Get-Num $text 'HOSTGAPHOLD on=(\d+)')
        HoldCeiling   = [double](Get-Num $text 'HOSTGAPHOLD[^\n]*? ceiling=([0-9.]+)s')
        Holds         = [int](Get-Num $text 'HOSTGAPHOLD[^\n]*? holds=(\d+)')
        HoldSubmits   = [int](Get-Num $text 'HOSTGAPHOLD[^\n]*? held_submits=(\d+)')
        HoldHeldS     = [double](Get-Num $text 'HOSTGAPHOLD[^\n]*? held_s=([0-9.]+)')
        HoldLongestS  = [double](Get-Num $text 'HOSTGAPHOLD[^\n]*? longest_s=([0-9.]+)')
        HoldCeilHits  = [int](Get-Num $text 'HOSTGAPHOLD[^\n]*? ceiling_hits=(\d+)')
        HoldMinGap    = [double](Get-Num $text 'HOSTGAPHOLD[^\n]*? min_gap=([0-9.]+)s')
        HoldFloorSkip = [int](Get-Num $text 'HOSTGAPHOLD[^\n]*? floor_skips=(\d+)')
        HoldStill     = [int](Get-Num $text 'HOSTGAPHOLD[^\n]*? still_held=(\d+)')
        HoldWhy       = (Get-Str $text 'HOSTGAPHOLD[^\n]*? why="([^"]*)"')
        HoldLine      = (Get-Str $text '(?m)^(HOSTGAPHOLD [^\r\n]*)')
        FakeHolds     = [int](Get-Num $text 'FAKEHOLD[^\n]*? holds=(\d+)')
        FakeHoldBlocks= [int](Get-Num $text 'FAKEHOLD[^\n]*? model_held_blocks=(\d+)')
        FakeHoldHeldS = [double](Get-Num $text 'FAKEHOLD[^\n]*? held_s=([0-9.]+)')
        FakeHolding   = [int](Get-Num $text 'FAKEHOLD[^\n]*? still_holding=(\d+)')
        # The fixture's own commanded values, for the cross-check.
        FakeEvObserved = [int](Get-Num $text 'FAKEEV[^\n]*? observed=(\d+)')
        FakeEvEpisodes = [int](Get-Num $text 'FAKEEV[^\n]*? episodes=(\d+)')
        FakeEvEmitted  = [int](Get-Num $text 'FAKEEV[^\n]*? emitted=(\d+)')
        FakeEvSupp     = [int](Get-Num $text 'FAKEEV[^\n]*? suppressed=(\d+)')
        FakeSeedQ      = [double](Get-Num $text 'FAKEEV[^\n]*? seed_q=\d+B=([0-9.]+)s')
        FakeHitchS     = [double](Get-Num $text 'FAKEEV[^\n]*? hitch_s=([0-9.]+)')
        FakeHitchAt    = [double](Get-Num $text 'FAKEEV[^\n]*? hitch_at=([0-9.-]+)')
        FakeHitchDone  = [double](Get-Num $text 'FAKEEV[^\n]*? hitch_done=([0-9.-]+)')
        # The arm's own commanded length, so a case's window can be derived
        # from it instead of repeating it as a constant.
        FakeSeconds    = [double](Get-Num $text 'FAKE arm=[^\n]*? seconds=([0-9.]+)')
        # THE PER-WINDOW TRANSPORT RECORD. Every pattern is anchored to its own
        # line for the reason the HOSTQUEUE and AUDIODRAIN patterns are:
        # `observed=`, `span=`, `emitted=`, `suppressed=` and `cap=` are also
        # AUDIOEVSUM field names and `nodrain_max=` appears on both AUDIOWIN and
        # AUDIOWINSUM, so an unanchored match would read one line's figures off
        # another's.
        WinOn        = [int](Get-Num $text 'AUDIOWINSUM on=(\d+)')
        WinWindows   = [int](Get-Num $text 'AUDIOWINSUM[^\n]*? windows=(\d+)')
        WinEmitted   = [int](Get-Num $text 'AUDIOWINSUM[^\n]*? emitted=(\d+)')
        WinSupp      = [int](Get-Num $text 'AUDIOWINSUM[^\n]*? suppressed=(\d+)')
        WinCap       = [int](Get-Num $text 'AUDIOWINSUM[^\n]*? cap=(\d+)')
        WinSpanS     = [double](Get-Num $text 'AUDIOWINSUM[^\n]*? win_s=([0-9.]+)')
        WinObserved  = [int](Get-Num $text 'AUDIOWINSUM[^\n]*? observed=(\d+)')
        WinRunSpan   = [double](Get-Num $text 'AUDIOWINSUM[^\n]*? run_span=([0-9.]+)s')
        WinRunProd   = [double](Get-Num $text 'AUDIOWINSUM[^\n]*? run_prod=([0-9.]+)s')
        WinProdRate  = [double](Get-Num $text 'AUDIOWINSUM[^\n]*? run_prod_rate=([0-9.]+)')
        WinRunCons   = [double](Get-Num $text 'AUDIOWINSUM[^\n]*? run_cons=([0-9.]+)s')
        WinConsRate  = [double](Get-Num $text 'AUDIOWINSUM[^\n]*? run_cons_rate=([0-9.]+)')
        WinRunCorr   = [double](Get-Num $text 'AUDIOWINSUM[^\n]*? run_corr=([+-][0-9.]+)s')
        WinRunDq     = [double](Get-Num $text 'AUDIOWINSUM[^\n]*? run_dq=([+-][0-9.]+)s')
        WinRunQMin   = [double](Get-Num $text 'AUDIOWINSUM[^\n]*? run_q_min=([0-9.]+)s')
        WinFedS      = [double](Get-Num $text 'AUDIOWINSUM[^\n]*? run_fed_s=([0-9.]+)s')
        WinFedRuns   = [int](Get-Num $text 'AUDIOWINSUM[^\n]*? run_fed_runs=(\d+)')
        # The rate the verdict and the sentence actually use, read by its own
        # name: run_cons_rate above is the whole-span figure the identity needs.
        WinConsFed   = [double](Get-Num $text 'AUDIOWINSUM[^\n]*? run_cons_fed_rate=([0-9.]+)')
        WinTolProd   = [double](Get-Num $text 'AUDIOWINSUM[^\n]*? tol_prod=([0-9.]+)')
        WinTolCons   = [double](Get-Num $text 'AUDIOWINSUM[^\n]*? tol_cons=([0-9.]+)')
        WinNeither   = [int](Get-Num $text 'AUDIOWINSUM[^\n]*? n_neither=(\d+)')
        WinProducer  = [int](Get-Num $text 'AUDIOWINSUM[^\n]*? n_producer=(\d+)')
        WinDrain     = [int](Get-Num $text 'AUDIOWINSUM[^\n]*? n_drain=(\d+)')
        WinBoth      = [int](Get-Num $text 'AUDIOWINSUM[^\n]*? n_both=(\d+)')
        WinUnmeas    = [int](Get-Num $text 'AUDIOWINSUM[^\n]*? n_unmeasured=(\d+)')
        WinNdMax     = [int](Get-Num $text 'AUDIOWINSUM[^\n]*? nodrain_max=(\d+)')
        WinNdS       = [double](Get-Num $text 'AUDIOWINSUM[^\n]*? nodrain_s=([0-9.]+)s')
        WinClock     = (Get-Str $text 'AUDIOWINSUM[^\n]*? clock=(\S+)')
        WinBytes     = [int](Get-Num $text 'AUDIOWINSUM[^\n]*? bytes=(\d+)')
        WinSumLine   = (Get-Str $text '(?m)^(AUDIOWINSUM [^\r\n]*)')
        # Every AUDIOWIN line, whole, so a case can read the window the fixture
        # actually moved rather than a run total.
        WinLines     = @([regex]::Matches($text, '(?m)^AUDIOWIN #\d+ [^\r\n]*') |
                         ForEach-Object { $_.Value })
        WinExclSaid    = ($text -match 'intervals that began with the queue ALREADY EMPTY')
        WinNothingSaid = ($text -match 'the per-window record measured NOTHING')
        WinDrainSaid   = ($text -match 'over the whole run the DRAIN SIDE took')
        WinProdSaid    = ($text -match 'over the whole run the GAME PRODUCED')
        # The fixture's own commanded sides, for the cross-check that the
        # SHIPPED emitter named the side the fixture drove.
        FakeWinProdPpm = [double](Get-Num $text 'FAKEWIN[^\n]*? cmd_prod_ppm=([+-][0-9.]+)')
        FakeWinDevPpm  = [double](Get-Num $text 'FAKEWIN[^\n]*? cmd_dev_ppm=([+-][0-9.]+)')
        FakeWinPbBlocks= [int](Get-Num $text 'FAKEWIN[^\n]*? cmd_pburst_blocks=(\d+)')
        FakeWinPbDone  = [int](Get-Num $text 'FAKEWIN[^\n]*? cmd_pburst_done=(\d+)')
        FakeWinPbFrom  = [double](Get-Num $text 'FAKEWIN[^\n]*? cmd_pburst_from=([0-9.-]+)')
        FakeWinPbTo    = [double](Get-Num $text 'FAKEWIN[^\n]*? cmd_pburst_to=([0-9.-]+)')
        FakeWinStFrom  = [double](Get-Num $text 'FAKEWIN[^\n]*? cmd_stall_from=([0-9.-]+)')
        FakeWinStTo    = [double](Get-Num $text 'FAKEWIN[^\n]*? cmd_stall_to=([0-9.-]+)')
        FakeWinWindows = [int](Get-Num $text 'FAKEWIN[^\n]*? windows=(\d+)')
        FakeWinProducer= [int](Get-Num $text 'FAKEWIN[^\n]*? n_producer=(\d+)')
        FakeWinDrain   = [int](Get-Num $text 'FAKEWIN[^\n]*? n_drain=(\d+)')
        FakeWinNeither = [int](Get-Num $text 'FAKEWIN[^\n]*? n_neither=(\d+)')
        FakeWinBoth    = [int](Get-Num $text 'FAKEWIN[^\n]*? n_both=(\d+)')
        FakeWinProdRate= [double](Get-Num $text 'FAKEWIN[^\n]*? run_prod_rate=([0-9.]+)')
        FakeWinConsRate= [double](Get-Num $text 'FAKEWIN[^\n]*? run_cons_fed_rate=([0-9.]+)')
        Driver   = (Get-Str $text 'HOSTQUEUE driver=(\S+)')
        Device   = (Get-Str $text 'HOSTQUEUE driver=\S+ device="([^"]*)"')
        Opened   = ($text -match 'HOSTQUEUE driver=')
        # THE MASTER VOLUME. Master/OutPeak/OutNonzero come from the
        # production HOSTGAIN line; GenPeak is the fixture's own count of the
        # samples it generated, so the expected output peak is computed from a
        # known input rather than from the code under test.
        Master     = [int](Get-Num $text 'HOSTGAIN master=(\d+)%')
        OutPeak    = [int](Get-Num $text 'HOSTGAIN master=\d+% out_peak=(\d+)')
        OutLast    = [int](Get-Num $text 'out_last_peak=(\d+)')
        OutNonzero = [int](Get-Num $text 'out_nonzero=(\d+)/')
        OutSamples = [int](Get-Num $text 'out_nonzero=\d+/(\d+)')
        GenPeak    = [int](Get-Num $text 'GENERATED peak=(\d+)')
        GenLast    = [int](Get-Num $text 'GENERATED peak=\d+ last=(\d+)')
        BeforeGen  = [int](Get-Num $text 'OUTBLOCK phase=before .*gen_last=(\d+)')
        Peak       = [int](Get-Num $text 'sightline audio: submits=\d+ bytes=\d+ frames=\d+ peak=(\d+)')
        SinkBytes  = [int](Get-Num $text 'sink_bytes=(\d+)')
        BeforeLast = [int](Get-Num $text 'OUTBLOCK phase=before block=\d+ master=\d+ last_peak=(\d+)')
    }
}

Write-Host "host audio queue fixture ($Architecture, SDL dummy backend)"

# The ordinary launch now requests 48 kHz output. Assert that path with no
# override; the explicit 48 kHz case also exercises the conversion contract.
$defaultOutputRate = Invoke-Case -Name 'output-rate-default' -Mode 'outputrate' -Env @{
    'SL_AUDIO_OUTPUT_RATE' = $null
}
Confirm-Case 'ordinary launch requests 48 kHz output' `
    ($defaultOutputRate.Exit -eq 0 -and
     $defaultOutputRate.Text -match 'HOSTOUTPUT source_hz=22047 output_hz=48000 conversion=1') `
    "exit=$($defaultOutputRate.Exit)"
# Its source PCM stays at the game's DAC rate; the captured device-side tone
# must retain one second of duration and its 1 kHz pitch after conversion.
$outputRate = Invoke-Case -Name 'output-rate-48000' -Mode 'outputrate' -Env @{
    'SL_AUDIO_OUTPUT_RATE' = '48000'
}
Confirm-Case '48 kHz output preserves duration and pitch' ($outputRate.Exit -eq 0) "exit=$($outputRate.Exit)"
Confirm-Case 'output report names the game and device rates' `
    ($outputRate.Text -match 'HOSTOUTPUT source_hz=22047 output_hz=48000 conversion=1') `
    'source=22047 output=48000 conversion=1'
Confirm-Case 'output converter reported no malformed blocks' `
    ($outputRate.Text -match 'HOSTOUTPUT source_hz=22047 output_hz=48000 source_frames=\d+ converted_frames=\d+ queued_frames=\d+ invalid_blocks=0') `
    'invalid_blocks=0'
Confirm-Case '48 kHz output leaves the raw recording at game rate' `
    ((Test-Path -LiteralPath $outputRate.Dump) -and
     (Get-Item -LiteralPath $outputRate.Dump).Length -eq (60 * 2940)) `
    '60 source blocks of 2940 bytes'

# A two-second conversion cannot reveal a fractional frame lost on every
# submitted block. Ten virtual minutes previously accumulated 105 ms of
# missing output even though the short pitch/duration probe passed. This
# accelerated run takes seconds and keeps no large PCM dump in the gate.
$outputStress = Invoke-Case -Name 'output-rate-48000-stress' -Mode 'outputstress' `
    -Extra '600' -Env @{
        'SL_AUDIO_OUTPUT_RATE' = '48000'
        'SL_AUDIO_DUMP' = $null
        'SL_AUDIO_EV' = '0'
        'SL_AUDIO_WIN' = '0'
        'SL_AUDIO_STATS' = '0'
    }
Confirm-Case '48 kHz output holds duration, pitch and channels for 10 minutes' `
    ($outputStress.Exit -eq 0 -and
     $outputStress.Text -match 'OUTPUTSTRESS seconds=600 [^\r\n]*pass=1') `
    "exit=$($outputStress.Exit)"
Confirm-Case 'long output conversion reports no malformed blocks' `
    ($outputStress.Text -match 'HOSTOUTPUT source_hz=22047 output_hz=48000 source_frames=\d+ converted_frames=\d+ queued_frames=\d+ invalid_blocks=0') `
    'invalid_blocks=0'

$blockBytes = 2940
$blocks = 90
$submitted = $blockBytes * $blocks

# DEFAULT FIRST, because the default is what ships: with SL_AUDIO_PRIME unset
# nothing may be trimmed at all, however much silence is submitted.
$silentDefault = Invoke-Case -Name 'silent-default' -Mode 'silent' -Env @{}
Confirm-Case 'silent run exits 0' ($silentDefault.Exit -eq 0) "exit=$($silentDefault.Exit)"
Confirm-Case 'the report names the backend in force' ($silentDefault.Driver -eq 'dummy') "driver=$($silentDefault.Driver)"
# The default path is unchanged by the selection rule: with SL_AUDIO_DEVICE
# absent nothing is resolved and SDL's own default endpoint is opened.
Confirm-Case 'DEFAULT (no SL_AUDIO_DEVICE): system default endpoint' `
    ($silentDefault.Device -eq '(system default)') "device=$($silentDefault.Device)"
# The census is taken only once a non-zero sample has been submitted: before
# that the queue depth says nothing about playback. An all-silent run therefore
# samples nothing, and must not report a starvation count it never measured.
Confirm-Case 'census ignores the pre-audible phase entirely' `
    ($silentDefault.Sampled -eq 0 -and $silentDefault.EmptyAtSubmit -eq 0 -and
     $silentDefault.BelowPeriod -eq 0) `
    "empty_at_submit=$($silentDefault.EmptyAtSubmit) sampled=$($silentDefault.Sampled)"
Confirm-Case 'SDL_QueueAudio reported no failures' ($silentDefault.QFail -eq 0) "qfail=$($silentDefault.QFail)"
Confirm-Case 'DEFAULT (unset): the bound never acts' ($silentDefault.Clears -eq 0) "prime_clears=$($silentDefault.Clears)"
Confirm-Case 'DEFAULT (unset): nothing dropped' ($silentDefault.Dropped -eq 0) "prime_dropped=$($silentDefault.Dropped)"
Confirm-Case 'DEFAULT (unset): queue grows past 1 s' ($silentDefault.LatMax -gt 1.0) "lat_max=$($silentDefault.LatMax)"

$silent = Invoke-Case -Name 'silent-prime-on' -Mode 'silent' -Env @{ 'SL_AUDIO_PRIME' = '0.08' }
Confirm-Case 'SL_AUDIO_PRIME=0.08, all silent: the bound acted' ($silent.Clears -gt 0) "prime_clears=$($silent.Clears)"
Confirm-Case 'SL_AUDIO_PRIME=0.08, all silent: queue held under 0.2 s' ($silent.LatMax -lt 0.2) "lat_max=$($silent.LatMax)"
Confirm-Case 'SL_AUDIO_PRIME=0.08: only silence was dropped' ($silent.Dropped -le $submitted) "prime_dropped=$($silent.Dropped)"

$silentOff = Invoke-Case -Name 'silent-prime-off' -Mode 'silent' -Env @{ 'SL_AUDIO_PRIME' = '0' }
Confirm-Case 'CONTROL SL_AUDIO_PRIME=0: no clears' ($silentOff.Clears -eq 0) "prime_clears=$($silentOff.Clears)"
Confirm-Case 'CONTROL SL_AUDIO_PRIME=0: queue grows past 1 s' ($silentOff.LatMax -gt 1.0) "lat_max=$($silentOff.LatMax)"

$mixed = Invoke-Case -Name 'mixed' -Mode 'mixed' -Env @{ 'SL_AUDIO_PRIME' = '0.08' }
Confirm-Case 'mixed run: the bound acted during the silence' ($mixed.Clears -gt 0) "prime_clears=$($mixed.Clears)"
Confirm-Case 'mixed run: nothing trimmed once audio began' ($mixed.LatMax -gt 1.0) "lat_max=$($mixed.LatMax)"
Confirm-Case 'mixed run: dropped bytes bounded by the silent blocks' `
    ($mixed.Dropped -le (10 * $blockBytes)) "prime_dropped=$($mixed.Dropped)"

$loud = Invoke-Case -Name 'loud' -Mode 'loud' -Env @{ 'SL_AUDIO_PRIME' = '0.08' }
Confirm-Case 'audible from the first block: the bound never acts' ($loud.Clears -eq 0) "prime_clears=$($loud.Clears)"
Confirm-Case 'audible from the first block: nothing dropped' ($loud.Dropped -eq 0) "prime_dropped=$($loud.Dropped)"
Confirm-Case 'audible from the first block: queue grows past 1 s' ($loud.LatMax -gt 1.0) "lat_max=$($loud.LatMax)"
Confirm-Case 'no cap set: nothing capped' ($loud.CapDrops -eq 0) "cap_drops=$($loud.CapDrops)"

# A paced real SDL queue receives twelve silent blocks before wall time moves,
# then two seconds of silence before the first non-zero source block. Output
# gain is zero, so the case cannot make sound on the test machine. The gate
# compares the shipped default with its explicit off control on one backend.
$warmOn = Invoke-Case -Name 'onset-default' -Mode 'paced' `
    -ExtraArgs @('8', 'corrected', 'warmstart') `
    -Env @{ 'SL_AUDIO_RATE' = '1'; 'SL_AUDIO_PRIME' = '0' }
$warmOff = Invoke-Case -Name 'onset-off-control' -Mode 'paced' `
    -ExtraArgs @('8', 'corrected', 'warmstart') `
    -Env @{ 'SL_AUDIO_RATE' = '1'; 'SL_AUDIO_PRIME' = '0';
            'SL_AUDIO_ONSET_TRIM' = '0' }
$warmTarget = [double](Get-Num $warmOn.Text 'HOSTRATECFG[^\r\n]*? target_s=([0-9.]+)')
$warmRate = [double](Get-Num $warmOn.Text 'PACEDTARGET[^\r\n]*? byte_rate=(\d+)')
Confirm-Case 'startup trim: silence was removed before first audible block' `
    ($warmOn.Exit -eq 0 -and $warmOn.OnsetTrim -gt 0 -and
     $warmOn.OnsetBefore -gt $warmOn.OnsetAfter) `
    "before=$($warmOn.OnsetBefore)B after=$($warmOn.OnsetAfter)B trimmed=$($warmOn.OnsetTrim)B"
Confirm-Case 'startup trim: first audible block keeps the target reserve' `
    ($warmRate -gt 0 -and $warmOn.OnsetAfter -ge [int](($warmTarget - 0.001) * $warmRate) -and
     $warmOn.OnsetAfter -le [int](($warmTarget + 0.001) * $warmRate)) `
    "after=$($warmOn.OnsetAfter)B target=$warmTarget s rate=$warmRate B/s"
Confirm-Case 'startup trim: no queue underrun or failed submit followed' `
    ($warmOn.EmptyAtSubmit -eq 0 -and $warmOn.BelowPeriod -eq 0 -and
     $warmOn.QFail -eq 0 -and $warmOn.Sampled -gt 0) `
    "empty=$($warmOn.EmptyAtSubmit) below=$($warmOn.BelowPeriod) qfail=$($warmOn.QFail) sampled=$($warmOn.Sampled)"
Confirm-Case 'CONTROL startup trim off: cold-start excess remains queued' `
    ($warmOff.Exit -eq 0 -and $warmOff.OnsetTrim -eq 0 -and
     $warmOff.PacedLast -gt $warmOn.PacedLast + 0.15) `
    "off_last=$($warmOff.PacedLast)s on_last=$($warmOn.PacedLast)s"
# The count is reported with the denominator it was taken over: on its own it
# would read as a count of audible dropouts, which it is not - the sample is
# taken at a submit, and the device's own current buffer may cover the gap.
Confirm-Case 'empty_at_submit is reported over its own sample count' `
    ($loud.Sampled -gt 0 -and $loud.EmptyAtSubmit -ge 0 -and
     $loud.EmptyAtSubmit -le $loud.Sampled -and
     $loud.BelowPeriod -le $loud.Sampled) `
    "empty_at_submit=$($loud.EmptyAtSubmit) below_period=$($loud.BelowPeriod) sampled=$($loud.Sampled)"
# A queue that grew past a second cannot have been short of one device buffer
# at every sample: a cushion warning that fires anyway would be meaningless.
#
# BOUNDED, NOT ZERO, and the bound is measured. This arm submits as fast as it
# can against the dummy backend's REAL drain thread, and the FIRST SAMPLED
# submit is the second one - at which instant the device holds at most one
# 2940 B block against a 4096 B period. So below_period is 1 by arithmetic,
# and empty_at_submit is 1 whenever that thread happened to take the block
# first. MEASURED over 25 runs of each binary (build/diag/r032-flake): at HEAD
# below_period was 1 in 25 of 25 and empty_at_submit was 1 in 13 of 25; with
# the per-submit excursion record added, 25 of 25 and 19 of 25. The record
# reads the queue once more per submit, which widens the window between the
# first two submits and makes the race land more often - it does not create it.
# An `-eq 0` here was therefore a coin toss that happened to be passing, and
# tightening the emitter to hide it would be the wrong repair. What the arm can
# establish is that a deep queue is short ONLY across the start-up pair, which
# is what is asserted: at most one of each, and both negligible against the
# sample count.
Confirm-Case 'a deep queue is short only across the start-up pair' `
    ($loud.EmptyAtSubmit -le 1 -and $loud.BelowPeriod -le 1 -and
     $loud.Sampled -gt 20 -and
     $loud.BelowPeriod -lt (0.05 * $loud.Sampled)) `
    "empty_at_submit=$($loud.EmptyAtSubmit) below_period=$($loud.BelowPeriod) of $($loud.Sampled) sampled"

$capped = Invoke-Case -Name 'loud-capped' -Mode 'loud' `
    -Env @{ 'SL_AUDIO_LAT_CAP' = '0.20'; 'SL_AUDIO_PRIME' = '0.08' }
Confirm-Case 'SL_AUDIO_LAT_CAP: blocks were dropped' ($capped.CapDrops -gt 0) "cap_drops=$($capped.CapDrops)"
Confirm-Case 'SL_AUDIO_LAT_CAP: queue held near the cap' ($capped.LatMax -lt 0.35) "lat_max=$($capped.LatMax)"
Confirm-Case 'SL_AUDIO_LAT_CAP: the bound still never acts on audio' ($capped.Clears -eq 0) "prime_clears=$($capped.Clears)"

# ENDPOINT SELECTION. The decision first, against fixed device lists, because
# the names a real backend offers belong to the host: the dummy backend
# enumerates exactly one output, so neither "answers twice" nor "exact name is
# also a fragment of a longer one" can be reached through it.
$resolve = Invoke-Case -Name 'resolve' -Mode 'resolve' -Env @{}
$resolveFails = [int](Get-Num $resolve.Text 'RESOLVE cases=\d+ failures=(\d+)')
$resolveCases = [int](Get-Num $resolve.Text 'RESOLVE cases=(\d+)')
Confirm-Case 'resolver: every fixed-list case decided as specified' `
    ($resolve.Exit -eq 0 -and $resolveFails -eq 0 -and $resolveCases -ge 14) `
    "cases=$resolveCases failures=$resolveFails exit=$($resolve.Exit)"

# ...and end to end, where refusing has to mean silence rather than some other
# endpoint. The resolver can only return -1; that it is not quietly turned into
# a default open is a property of the call site.
$devOpen = Invoke-Case -Name 'device-exact' -Mode 'devcheck' -Extra 'open' `
    -Env @{ 'SL_AUDIO_DEVICE' = 'System audio output device' }
Confirm-Case 'SL_AUDIO_DEVICE exact: that endpoint opened' `
    ($devOpen.Exit -eq 0 -and $devOpen.Device -eq 'System audio output device') `
    "exit=$($devOpen.Exit) device=$($devOpen.Device)"
Confirm-Case 'SL_AUDIO_DEVICE exact: matched by exact name, not fragment' `
    ($devOpen.Text -match 'matched output 0, uniquely and by exact name') ''

$devFrag = Invoke-Case -Name 'device-fragment' -Mode 'devcheck' -Extra 'open' `
    -Env @{ 'SL_AUDIO_DEVICE' = 'System audio' }
Confirm-Case 'SL_AUDIO_DEVICE unique fragment: that endpoint opened' `
    ($devFrag.Exit -eq 0 -and $devFrag.Device -eq 'System audio output device') `
    "exit=$($devFrag.Exit) device=$($devFrag.Device)"

$devNone = Invoke-Case -Name 'device-unmatched' -Mode 'devcheck' -Extra 'refused' `
    -Env @{ 'SL_AUDIO_DEVICE' = 'sl-no-such-endpoint-zzz' }
Confirm-Case 'SL_AUDIO_DEVICE unmatched: refused, no device active' `
    ($devNone.Exit -eq 0) "exit=$($devNone.Exit) (fixture asserts sl_audio_active()==0)"
Confirm-Case 'SL_AUDIO_DEVICE unmatched: refusal is stated loudly' `
    ($devNone.Text -match 'REFUSING to open any device') ''
Confirm-Case 'SL_AUDIO_DEVICE unmatched: NO other endpoint was opened' `
    ((-not $devNone.Opened) -and ($devNone.Text -match 'no device open')) `
    "opened=$($devNone.Opened)"

# THE MODULE HINT IS A HINT, and it must not carry an account name into a
# pasted report. USERPROFILE is pointed at the repo for this case alone, so the
# fixture's own module path falls inside it; the part that says which copy ran
# has to survive the substitution, and the prefix has to be gone.
$devRedact = Invoke-Case -Name 'identity-redaction' -Mode 'devcheck' -Extra 'open' `
    -Env @{ 'USERPROFILE' = $repo }
Confirm-Case 'module hint: user profile prefix replaced, rest intact' `
    ($devRedact.Exit -eq 0 -and
     $devRedact.Text -like '*module hint %USERPROFILE%\build\hostqueue-test*' -and
     $devRedact.Text -notlike "*module hint $repo\build*") ''
Confirm-Case 'module hint: says it is not an identity' `
    ($devRedact.Text -match 'NOT an identity - hash the file to establish that') ''

# Nothing above may have changed the default: the control is that with the
# variable absent a device still opens, which the first case already showed.
Confirm-Case 'CONTROL: the default path still opens a device' `
    ($silentDefault.Opened -and $silentDefault.Exit -eq 0) `
    "opened=$($silentDefault.Opened)"

# THE MASTER VOLUME. The gain's arithmetic first, as a pure function over
# crafted samples - 0, full, intermediate, both signs, both s16 end points -
# plus the invariants it rests on: no percent may raise a sample's magnitude
# (so it cannot clip) and a higher percent may never be quieter.
$gain = Invoke-Case -Name 'master-gain' -Mode 'gain' -Env @{}
$gainFails = [int](Get-Num $gain.Text 'GAIN cases=\d+ failures=(\d+)')
$gainCases = [int](Get-Num $gain.Text 'GAIN cases=(\d+)')
$gainClip  = [int](Get-Num $gain.Text 'clip_or_sign_failures=(\d+)')
$gainMono  = [int](Get-Num $gain.Text 'monotonicity_failures=(\d+)')
Confirm-Case 'gain: every crafted sample scaled as specified' `
    ($gain.Exit -eq 0 -and $gainFails -eq 0 -and $gainCases -ge 15) `
    "cases=$gainCases failures=$gainFails exit=$($gain.Exit)"
Confirm-Case 'gain: |out| <= |in| and the sign is kept at every percent' `
    ($gainClip -eq 0) "clip_or_sign_failures=$gainClip"
Confirm-Case 'gain: monotonic in the percent' ($gainMono -eq 0) "monotonicity_failures=$gainMono"
Confirm-Case 'gain: a block scales the same in place as out of place' `
    ($gain.Text -match 'GAIN block in-place == out-of-place and the source is unmodified: ok') ''
Confirm-Case 'gain: the UI step stays on the grid and clamps at both ends' `
    ($gain.Text -match 'GAIN step grid, clamps, refusals: ok') ''

# ...and END TO END through the real submit path and a real device. The
# expected output peak is computed HERE from the peak the fixture generated,
# by the documented rule (round to nearest, away from zero on a tie), so the
# assertion does not restate the implementation and does not read the output
# peak as a ratio of the submit-side peak - those are maxima over a whole run
# and are not a gain. Each case holds ONE percent for every block, which is
# what makes a single expected peak correct.
function Get-Expected-Peak {
    param([int]$In, [int]$Pct)
    if ($Pct -ge 100) { return $In }
    if ($Pct -le 0) { return 0 }
    return [int][math]::Floor(($In * $Pct + 50) / 100)
}
$masterCases = @()
foreach ($pct in @(100, 50, 25, 5, 0)) {
    $c = Invoke-Case -Name "master-$pct" -Mode 'master' -Extra "$pct" -Env @{}
    $masterCases += $c
    $want = Get-Expected-Peak -In $c.GenPeak -Pct $pct
    Confirm-Case "master=$pct%: the device was given exactly the scaled peak" `
        ($c.Exit -eq 0 -and $c.Master -eq $pct -and $c.GenPeak -gt 0 -and $c.OutPeak -eq $want) `
        "generated=$($c.GenPeak) out_peak=$($c.OutPeak) expected=$want master=$($c.Master)"
    # The SUBMIT side must be untouched at every percent: those figures are
    # what the game produced, and a parity reader uses them.
    Confirm-Case "master=$pct%: the submit-side peak is unchanged" `
        ($c.Peak -eq $c.GenPeak) "peak=$($c.Peak) generated=$($c.GenPeak)"
}
# THE TWO ENDS, stated as their own checks because they are the contract: 0 is
# silence out of a run that produced audio, and 100 is the bytes themselves.
$m0 = $masterCases[4]
$m100 = $masterCases[0]
Confirm-Case 'master=0%: the device was given digital silence' `
    ($m0.OutPeak -eq 0 -and $m0.OutNonzero -eq 0 -and $m0.OutSamples -gt 0 -and $m0.Peak -gt 0) `
    "out_nonzero=$($m0.OutNonzero)/$($m0.OutSamples) peak=$($m0.Peak)"
Confirm-Case 'master=0%: the report says the game produced audio and the device did not get it' `
    ($m0.Text -match 'the game produced audio and the DEVICE WAS SENT SILENCE') ''
Confirm-Case 'master=100%: every output sample is the submitted sample' `
    ($m100.OutPeak -eq $m100.Peak -and $m100.OutNonzero -eq $m100.OutSamples -and
     $m100.OutSamples -gt 0) `
    "out_nonzero=$($m100.OutNonzero)/$($m100.OutSamples) out_peak=$($m100.OutPeak)"
# THE CHECK THAT FAILS ON THE OLD BEHAVIOUR. Before this round there was no
# master volume: the submit path queued the bytes it was handed at every
# setting, so out_peak would have equalled the submitted peak in all five
# cases above and both of the next two comparisons would be equalities.
Confirm-Case 'OLD BEHAVIOUR WOULD FAIL: 50% is quieter than 100%' `
    ($masterCases[1].OutPeak -lt $m100.OutPeak -and $masterCases[1].OutPeak -gt 0) `
    "out_peak 50%=$($masterCases[1].OutPeak) 100%=$($m100.OutPeak)"
Confirm-Case 'OLD BEHAVIOUR WOULD FAIL: the percents are strictly ordered' `
    ($m0.OutPeak -lt $masterCases[3].OutPeak -and
     $masterCases[3].OutPeak -lt $masterCases[2].OutPeak -and
     $masterCases[2].OutPeak -lt $masterCases[1].OutPeak) `
    "0=$($m0.OutPeak) 5=$($masterCases[3].OutPeak) 25=$($masterCases[2].OutPeak) 50=$($masterCases[1].OutPeak)"

# NO ENVIRONMENT CONTROL FOR THIS VALUE, by design: the stored row is its
# single source, because one of its three surfaces is a separate process and a
# per-launch override could leave the row the player set there disagreeing
# with the gain the game applied. The check is that setting the variable
# changes nothing at all.
$mNoEnv = Invoke-Case -Name 'master-no-env' -Mode 'master' -Extra '100' `
    -Env @{ 'SL_MASTER_VOLUME' = '20' }
Confirm-Case 'SL_MASTER_VOLUME is not a control: the stored row governs' `
    ($mNoEnv.Exit -eq 0 -and $mNoEnv.Master -eq 100 -and
     $mNoEnv.OutPeak -eq $mNoEnv.GenPeak) `
    "master=$($mNoEnv.Master) out_peak=$($mNoEnv.OutPeak) generated=$($mNoEnv.GenPeak)"

# A CHANGED VALUE APPLIES LIVE. Half the blocks at full scale, then the value
# is changed in the SAME process with the device already running. The blocks
# before the change must be unattenuated and the one after must follow the new
# value, which only a value re-read at each submit can do.
$live = Invoke-Case -Name 'master-live' -Mode 'live' -Extra '0' -Env @{}
Confirm-Case 'live: the block before the change was unattenuated' `
    ($live.Exit -eq 0 -and $live.BeforeLast -gt 0 -and
     $live.BeforeLast -eq $live.BeforeGen) `
    "last_peak_before=$($live.BeforeLast) generated_in_that_block=$($live.BeforeGen)"
Confirm-Case 'live: the change took effect on the next block, not the next launch' `
    ($live.Master -eq 0 -and $live.OutLast -eq 0 -and $live.GenLast -gt 0) `
    "master=$($live.Master) out_last_peak=$($live.OutLast) generated_in_that_block=$($live.GenLast)"
$liveHalf = Invoke-Case -Name 'master-live-50' -Mode 'live' -Extra '50' -Env @{}
Confirm-Case 'live: a change to 50% halves the blocks that follow it' `
    ($liveHalf.Master -eq 50 -and
     $liveHalf.OutLast -eq (Get-Expected-Peak -In $liveHalf.GenLast -Pct 50) -and
     $liveHalf.OutLast -gt 0 -and $liveHalf.BeforeLast -eq $liveHalf.BeforeGen) `
    ("after=$($liveHalf.OutLast) of $($liveHalf.GenLast); " +
     "before=$($liveHalf.BeforeLast) of $($liveHalf.BeforeGen)")

# A BLOCK THE DEVICE REFUSED IS NOT COUNTED AS GIVEN TO IT. SDL cannot be made
# to refuse on demand, so the sink seam stands in for it (sl_audio.h) - and the
# control is the same seam accepting, which must count exactly as SDL does.
$qRef = Invoke-Case -Name 'queue-refused' -Mode 'qfail' -Extra 'refuse' -Env @{}
Confirm-Case 'a refused block is counted as a refusal, not as output' `
    ($qRef.Exit -eq 0 -and $qRef.QFail -eq 10 -and $qRef.OutSamples -eq 0 -and
     $qRef.OutNonzero -eq 0 -and $qRef.Peak -gt 0) `
    "qfail=$($qRef.QFail) out_nonzero=$($qRef.OutNonzero)/$($qRef.OutSamples) peak=$($qRef.Peak)"
$qAcc = Invoke-Case -Name 'queue-accepted' -Mode 'qfail' -Extra 'accept' -Env @{}
Confirm-Case 'CONTROL: the same seam accepting counts every sample' `
    ($qAcc.Exit -eq 0 -and $qAcc.QFail -eq 0 -and
     $qAcc.OutSamples -eq (10 * $blockBytes / 2) -and $qAcc.SinkBytes -eq (10 * $blockBytes)) `
    "out_samples=$($qAcc.OutSamples) sink_bytes=$($qAcc.SinkBytes)"

# THE HOST RATE CORRECTION, as its OWN set of cases.
#
# Every case above runs with SL_AUDIO_RATE pinned to 0, because every one of
# them asserts byte-exact host output and that is a property of the uncorrected
# path. The correction is ON by default in the shipped build, so the cases that
# establish it have to be separate and have to assert things that are true of a
# resampled stream. The pinned value is read back off the production HOSTRATE
# line rather than trusted, so this set also proves the isolation above is real
# and not merely intended.
Confirm-Case 'ISOLATION: the legacy cases really ran the uncorrected path' `
    ($m100.RateOn -eq 0 -and $m100.RateEnvValue -eq '0' -and
     $gain.RateOn -le 0) `
    "master-100 HOSTRATE on=$($m100.RateOn) SL_AUDIO_RATE=$($m100.RateEnvValue)"

# AT A PINNED UNITY RATIO THE STAGE IS TRANSPARENT, and that is testable
# exactly. SL_AUDIO_RATE_CAP_PPM=0 leaves the correction ENABLED - the kernel
# runs on every block - but bounds it to zero, where it is an exact identity.
# So the same arithmetic the legacy cases assert must hold with the stage in
# the path, which is what separates "the kernel is transparent at unity" from
# "the kernel was skipped".
$rateUnity = @()
foreach ($pct in @(100, 50, 0)) {
    $c = Invoke-Case -Name "rate-unity-$pct" -Mode 'master' -Extra "$pct" `
        -Env @{ 'SL_AUDIO_RATE' = '1'; 'SL_AUDIO_RATE_CAP_PPM' = '0' }
    $rateUnity += $c
    $want = Get-Expected-Peak -In $c.GenPeak -Pct $pct
    Confirm-Case "rate on, cap=0, master=$pct%: identity, so the scaled peak exactly" `
        ($c.Exit -eq 0 -and $c.RateOn -eq 1 -and $c.RateCap -eq 0 -and
         $c.RateApplied -eq 0 -and $c.OutPeak -eq $want -and $c.GenPeak -gt 0) `
        ("on=$($c.RateOn) cap=$($c.RateCap)ppm applied=$($c.RateApplied)ppm " +
         "out_peak=$($c.OutPeak) expected=$want")
}
Confirm-Case 'rate on, cap=0: the frame count is the input less one holdback' `
    ($rateUnity[0].RateFramesIn -gt 0 -and
     ($rateUnity[0].RateFramesIn - $rateUnity[0].RateFramesOut) -eq 16) `
    "frames_in=$($rateUnity[0].RateFramesIn) frames_out=$($rateUnity[0].RateFramesOut)"

# AND WITH THE SHIPPED CAP the stage is no longer transparent - that is the
# point of it - so what is asserted is what must hold of a resampled stream:
# the frame count stays within the bound the cap allows, nothing is clipped,
# nothing is bypassed or reset, and the gain still behaves.
$rateOn = @()
foreach ($pct in @(100, 50, 0)) {
    $c = Invoke-Case -Name "rate-on-$pct" -Mode 'master' -Extra "$pct" `
        -Env @{ 'SL_AUDIO_RATE' = '1' }
    $rateOn += $c
    # The bound, computed here from the cap the run REPORTED: a correction of
    # at most cap ppm over frames_in frames, plus the single 16-frame holdback.
    $bound = [math]::Ceiling($c.RateFramesIn * $c.RateCap / 1e6) + 32
    $net = [math]::Abs($c.RateFramesIn - $c.RateFramesOut)
    Confirm-Case "rate on, master=$pct%: frame count within the cap's own bound" `
        ($c.Exit -eq 0 -and $c.RateOn -eq 1 -and $c.RateCap -eq 3500 -and
         $c.RateFramesIn -gt 0 -and $net -le $bound) `
        "frames_in=$($c.RateFramesIn) frames_out=$($c.RateFramesOut) net=$net bound=$bound cap=$($c.RateCap)ppm"
    Confirm-Case "rate on, master=$pct%: no clipping, bypass, reset or short block" `
        ($c.RateClipped -eq 0 -and $c.RateBypassed -eq 0 -and
         $c.RateResets -eq 0 -and $c.RateShort -eq 0) `
        ("clipped=$($c.RateClipped) bypassed=$($c.RateBypassed) " +
         "resets=$($c.RateResets) short=$($c.RateShort)")
    Confirm-Case "rate on, master=$pct%: the applied correction stays inside the cap" `
        ([math]::Abs($c.RateApplied) -le $c.RateCap) `
        "applied=$($c.RateApplied)ppm cap=$($c.RateCap)ppm"
}
# THE TWO ENDS AGAIN, because the master volume's contract must not depend on
# whether the correction is running. 0 is still exactly digital silence - the
# gain is applied after the resampler, so a resampled block scaled by zero is
# still zero - and 50 is still strictly quieter than 100.
Confirm-Case 'rate on, master=0%: still exactly digital silence' `
    ($rateOn[2].OutNonzero -eq 0 -and $rateOn[2].OutSamples -gt 0 -and
     $rateOn[2].Peak -gt 0) `
    "out_nonzero=$($rateOn[2].OutNonzero)/$($rateOn[2].OutSamples) peak=$($rateOn[2].Peak)"
Confirm-Case 'rate on: 50% is strictly quieter than 100% and both carry audio' `
    ($rateOn[1].OutPeak -gt 0 -and $rateOn[1].OutPeak -lt $rateOn[0].OutPeak) `
    "out_peak 50%=$($rateOn[1].OutPeak) 100%=$($rateOn[0].OutPeak)"
# The submit side is upstream of all of this and must be untouched, which is
# what a parity reader depends on.
Confirm-Case 'rate on: the submit-side peak is unchanged at every percent' `
    ($rateOn[0].Peak -eq $rateOn[0].GenPeak -and
     $rateOn[1].Peak -eq $rateOn[1].GenPeak -and
     $rateOn[2].Peak -eq $rateOn[2].GenPeak) `
    "peaks=$($rateOn[0].Peak),$($rateOn[1].Peak),$($rateOn[2].Peak) generated=$($rateOn[0].GenPeak),$($rateOn[1].GenPeak),$($rateOn[2].GenPeak)"
# THE CONTROL THAT WOULD CATCH A SILENT DEFAULT FLIP: with the variable absent
# altogether the stage must be ON, because that is the shipped default. If a
# future change turned it off by default, every case above would still pass and
# only this one would fail.
$rateDefault = Invoke-Case -Name 'rate-default' -Mode 'master' -Extra '100' `
    -Env @{ 'SL_AUDIO_RATE' = $null }
Confirm-Case 'CONTROL: with the variable unset the correction is ON by default' `
    ($rateDefault.Exit -eq 0 -and $rateDefault.RateOn -eq 1 -and
     $rateDefault.RateCap -eq 3500) `
    "on=$($rateDefault.RateOn) cap=$($rateDefault.RateCap)ppm env=$($rateDefault.RateEnvValue)"

# A recorded Dam run produced eight catch-up submits in under 0.1 s after a
# long first draw. That left about 0.2 s of excess queue. The old 1500 ppm
# bound held the queue deep for more than two minutes. Exercise that same burst
# against the old bound and the shipped default, without relying on a fixed
# overall fixture verdict that includes the deliberate transient.
$burstOld = Invoke-Case -Name 'rate-recovery-old' -Mode 'pburst' `
    -ExtraArgs @('8', '240') `
    -Env @{ 'SL_AUDIO_RATE' = '1'; 'SL_AUDIO_RATE_CAP_PPM' = '1500' }
$burstNew = Invoke-Case -Name 'rate-recovery-default' -Mode 'pburst' `
    -ExtraArgs @('8', '240') -Env @{ 'SL_AUDIO_RATE' = '1' }
$old140 = Get-Num $burstOld.Text 'WINDOW arm=pburst from=140s n=\d+ mean=([0-9.]+)s'
$new140 = Get-Num $burstNew.Text 'WINDOW arm=pburst from=140s n=\d+ mean=([0-9.]+)s'
$burstDone = Get-Num $burstNew.Text 'FAKEWIN arm=pburst[^\r\n]*? cmd_pburst_done=(\d+)'
Confirm-Case 'recorded eight-block burst: default recovers without losing reserve' `
    ($burstOld.Exit -eq 0 -and $burstNew.Exit -eq 0 -and
     $burstOld.RateCap -eq 1500 -and $burstNew.RateCap -eq 3500 -and
     $burstDone -eq 8 -and $old140 -gt 0.16 -and $new140 -gt 0.08 -and
     $new140 -lt 0.145 -and $burstNew.EmptyAtSubmit -eq 0 -and
     $burstNew.BelowPeriod -eq 0 -and $burstNew.QFail -eq 0) `
    "mean at 140s old=$old140 s new=$new140 s, burst=$burstDone, empty=$($burstNew.EmptyAtSubmit), below=$($burstNew.BelowPeriod)"

# THE CORRECTION'S OWN BEHAVIOUR, through the fixture's self-test modes and its
# virtual-clock device. These run in virtual time - twenty simulated minutes
# take about a second - so the gate can afford the long arms that a queue
# trajectory actually needs.
$kern = Invoke-Case -Name 'rate-kernel' -Mode 'kernel' -Env @{ 'SL_AUDIO_RATE' = '1' }
Confirm-Case 'kernel: identity, impulse, ratios, flatness, continuity, clamp, alias' `
    ($kern.Exit -eq 0 -and $kern.KernelFails -eq 0) `
    "failures=$($kern.KernelFails) exit=$($kern.Exit)"
Confirm-Case 'kernel: a REAL alias is detected by the same probe (positive control)' `
    ($kern.Text -match 'alias CONTROL .*ok \(a real alias IS detected\)') ''
Confirm-Case 'kernel: full-scale overshoot saturates and does not wrap' `
    ($kern.Text -match 'KERNEL clip .*linearity_mismatches=0 master_applied=after_resampler  ok') ''

$verd = Invoke-Case -Name 'rate-verdict' -Mode 'verdict' -Env @{ 'SL_AUDIO_RATE' = '1' }
Confirm-Case 'verdict: the acceptance rule passes flat, fails creep, gaps inconclusive' `
    ($verd.Exit -eq 0 -and $verd.VerdictFails -eq 0) `
    "failures=$($verd.VerdictFails)"

$onset = Invoke-Case -Name 'rate-onset' -Mode 'onset' -ExtraArgs @('6', '6') `
    -Env @{ 'SL_AUDIO_RATE' = '1' }
Confirm-Case 'onset: exact unity, then a smooth transition with the holdback paid once' `
    ($onset.Exit -eq 0 -and $onset.OnsetFails -eq 0) `
    "failures=$($onset.OnsetFails) exit=$($onset.Exit)"
Confirm-Case 'onset: the exact-unity stretch is an identity through the submit path' `
    ($onset.Text -match 'ONSET phase1 .*identity_differing=0 .*worst_applied_ppm=0\.000000') ''

# THE ARM THAT FAILS ON THE OLD CODE AND PASSES ON THE NEW. A persistent slow
# drain is the defect that started this work; the uncorrected path has nothing
# that answers it, so its queue grows for as long as the arm runs. Both arms are
# judged by the same rule against the same depth.
$driftOn = Invoke-Case -Name 'rate-drift-on' -Mode 'drift' `
    -ExtraArgs @('330', '1200') -Env @{ 'SL_AUDIO_RATE' = '1' }
Confirm-Case 'drift 330ppm, correction ON: the queue holds the target' `
    ($driftOn.Exit -eq 0 -and $driftOn.VerdictPass -eq 1 -and
     $driftOn.VerdictIncon -eq 0 -and $driftOn.Starve -eq 0) `
    "worst_dev=$($driftOn.WorstDevMs)ms slope=$($driftOn.SlopeMsMin)ms/min windows=$($driftOn.Windows) starve=$($driftOn.Starve)"
$driftOff = Invoke-Case -Name 'rate-drift-off' -Mode 'drift' `
    -ExtraArgs @('330', '1200') -Env @{ 'SL_AUDIO_RATE' = '0' }
Confirm-Case 'CONTROL: the same arm with the correction OFF must NOT hold it' `
    ($driftOff.Exit -eq 0 -and $driftOff.VerdictPass -eq 0 -and
     $driftOff.VerdictIncon -eq 0 -and $driftOff.SlopeMsMin -gt 3.0) `
    "pass=$($driftOff.VerdictPass) worst_dev=$($driftOff.WorstDevMs)ms slope=$($driftOff.SlopeMsMin)ms/min"

# AN EQUAL CLOCK IS THE OTHER WAY TO GET IT WRONG: with nothing to correct, the
# correction must still bring the queue UP to the target and hold it there,
# because the measured early-run reserve was the thin end of the problem.
$equalOn = Invoke-Case -Name 'rate-equal-on' -Mode 'equal' -ExtraArgs @('1200') `
    -Env @{ 'SL_AUDIO_RATE' = '1' }
Confirm-Case 'equal clock, correction ON: the target is reached and held, with reserve' `
    ($equalOn.Exit -eq 0 -and $equalOn.VerdictPass -eq 1 -and
     $equalOn.EmptyAtSubmit -eq 0 -and $equalOn.Starve -eq 0) `
    "worst_dev=$($equalOn.WorstDevMs)ms empty_at_submit=$($equalOn.EmptyAtSubmit) starve=$($equalOn.Starve)"
$equalOff = Invoke-Case -Name 'rate-equal-off' -Mode 'equal' -ExtraArgs @('1200') `
    -Env @{ 'SL_AUDIO_RATE' = '0' }
Confirm-Case 'CONTROL: with it OFF an equal clock sits under one period instead' `
    ($equalOff.Exit -eq 0 -and $equalOff.VerdictPass -eq 0 -and
     $equalOff.EmptyAtSubmit -gt 0) `
    "pass=$($equalOff.VerdictPass) empty_at_submit=$($equalOff.EmptyAtSubmit) worst_dev=$($equalOff.WorstDevMs)ms"

# A DEVICE STALL MUST RECOVER WITHOUT DROPPING AUDIBLE AUDIO.
$burstOn = Invoke-Case -Name 'rate-burst-on' -Mode 'burst' -ExtraArgs @('8', '1200') `
    -Env @{ 'SL_AUDIO_RATE' = '1' }
Confirm-Case 'an 8-period stall recovers to the target with nothing dropped' `
    ($burstOn.Exit -eq 0 -and $burstOn.VerdictPass -eq 1 -and
     $burstOn.CapDrops -eq 0 -and $burstOn.Starve -eq 0 -and
     $burstOn.EmptyAtSubmit -eq 0) `
    "worst_dev=$($burstOn.WorstDevMs)ms cap_drops=$($burstOn.CapDrops) starve=$($burstOn.Starve)"
# THE PERTURBATION PHASE ALSO ANSWERS A PRE-ROLL QUESTION: the start-up hold is
# one-shot, so a stall long after the device has started must not re-arm it. An
# arm that is audible from its first block releases on that block, holds nothing
# back, and must still read released at the end of a run with a stall in it.
Confirm-Case 'a mid-run stall never re-arms the start-up hold' `
    ($burstOn.PrePaused -eq 0 -and $burstOn.PreHeld -eq 0 -and
     $burstOn.FakeHeldBlocks -eq 0 -and
     $burstOn.PreWhy -eq 'the first non-zero sample arrived') `
    "still_paused=$($burstOn.PrePaused) held=$($burstOn.PreHeld) model_held=$($burstOn.FakeHeldBlocks) why=$($burstOn.PreWhy)"

# ================= THE START-UP PHASE =====================================
#
# WHAT IS BEING TESTED, and why none of the arms above reach it. Every arm so
# far is audible from its first block, so each one starts with an empty queue
# and is judged on where the queue ENDS UP. Production does not start that way:
# it submits digital silence while a level loads - measured at 40 blocks,
# 1.3501 s, on the 335 s run this arm is modelled on - and the correction, which
# may add at most 1500 ppm, needs about 33 s to walk the reserve up from where
# those first submits leave it. On that run the queue was under one device
# period on 394 submits and empty on 8, every one of them inside the first
# 20.3 s, and above a period with no further thin submits for the remaining
# 315 s. That is the shape these cases pin.
#
# The `startup` arm reproduces it: silence for a commanded stretch, then audible
# content, with the device consuming at exactly the rate it was opened at - so
# nothing in the result comes from a commanded clock mismatch. The number it is
# judged on is what the device held at the moment audible content first arrived.
$startOn = Invoke-Case -Name 'startup-preroll-on' -Mode 'startup' `
    -ExtraArgs @('2.0', '600') -Env @{ 'SL_AUDIO_RATE' = '1' }
Confirm-Case 'startup: the case ran the path it says it ran' `
    ($startOn.Exit -eq 0 -and $startOn.RateOn -eq 1 -and
     $startOn.FakeSilenceS -eq 2.0 -and $startOn.FakeAudibleAt -gt 0) `
    "exit=$($startOn.Exit) rate_on=$($startOn.RateOn) silence=$($startOn.FakeSilenceS)s audible_at=$($startOn.FakeAudibleAt)s"
Confirm-Case 'startup: the hold ended on the threshold, not on the audible rail' `
    ($startOn.PrePaused -eq 0 -and $startOn.PreHeld -gt 0 -and
     $startOn.PreWhy -eq 'the queue reached the threshold') `
    "held=$($startOn.PreHeld) submit(s) why=$($startOn.PreWhy) at=$($startOn.PreAtS)s"
Confirm-Case 'startup: the device started at the depth the loop steers at' `
    ($startOn.PreAt -ge $startOn.PreTarget -and $startOn.PreTargetS -gt 0) `
    "at=$($startOn.PreAt)B target=$($startOn.PreTarget)B=$($startOn.PreTargetS)s"
# THE RESULT THAT MATTERS, and it is the fixture's own measurement rather than
# a production counter: what the device had in hand at the first audible submit.
Confirm-Case 'startup: audible content arrives with the full reserve behind it' `
    ($startOn.FakeAudibleQ -ge $startOn.PreTarget -and
     $startOn.FakeAudibleQS -gt $startOn.FakeOnePeriod) `
    "audible_q=$($startOn.FakeAudibleQS)s of a $($startOn.FakeOnePeriod)s period, target $($startOn.PreTargetS)s"
Confirm-Case 'startup: no thin or empty submit once audio is audible' `
    ($startOn.EmptyAtSubmit -eq 0 -and $startOn.BelowPeriod -eq 0 -and
     $startOn.Starve -eq 0 -and $startOn.Sampled -gt 0) `
    "empty=$($startOn.EmptyAtSubmit) below_period=$($startOn.BelowPeriod) of $($startOn.Sampled) sampled, starve=$($startOn.Starve)"
Confirm-Case 'startup: and the steady state is still held afterwards' `
    ($startOn.VerdictPass -eq 1 -and $startOn.VerdictIncon -eq 0 -and
     $startOn.QFail -eq 0 -and $startOn.CapDrops -eq 0) `
    "worst_dev=$($startOn.WorstDevMs)ms slope=$($startOn.SlopeMsMin)ms/min windows=$($startOn.Windows)"

# THE POSITIVE CONTROL, in the same binary and on the same arm: with the hold
# disabled the device starts on the first silent submit, the queue is drained as
# fast as it is filled, and audible content arrives with nothing behind it. This
# case must FAIL the assertions above - that is what makes them measurements.
$startOff = Invoke-Case -Name 'startup-preroll-off' -Mode 'startup' `
    -ExtraArgs @('2.0', '600') `
    -Env @{ 'SL_AUDIO_RATE' = '1'; 'SL_AUDIO_PREROLL' = '0' }
Confirm-Case 'CONTROL startup, hold disabled: the run says so in the report' `
    ($startOff.Exit -eq 0 -and $startOff.RateOn -eq 1 -and
     $startOff.PreHeld -eq 0 -and $startOff.FakeHeldBlocks -eq 0 -and
     $startOff.PreWhy -eq 'disabled by SL_AUDIO_PREROLL') `
    "why=$($startOff.PreWhy) held=$($startOff.PreHeld)"
Confirm-Case 'CONTROL startup, hold disabled: audible content arrives on a thin queue' `
    ($startOff.FakeAudibleQS -lt $startOff.FakeOnePeriod) `
    "audible_q=$($startOff.FakeAudibleQS)s of a $($startOff.FakeOnePeriod)s period"
Confirm-Case 'CONTROL startup, hold disabled: thin submits are counted while audible' `
    ($startOff.BelowPeriod -gt 0) `
    "below_period=$($startOff.BelowPeriod) of $($startOff.Sampled) sampled, empty=$($startOff.EmptyAtSubmit)"
# AND THE BOUNDARY, stated as a case rather than as a comment: the threshold is
# the rate loop's own target, so on the uncorrected path there is no threshold
# and the mechanism is inert. Every legacy case in this file runs with
# SL_AUDIO_RATE=0, so this is also the proof that none of them changed.
$startRateOff = Invoke-Case -Name 'startup-rate-off' -Mode 'startup' `
    -ExtraArgs @('2.0', '600') -Env @{ 'SL_AUDIO_RATE' = '0' }
Confirm-Case 'BOUNDARY: with the correction off the hold is inert, by that reason' `
    ($startRateOff.Exit -eq 0 -and $startRateOff.RateOn -eq 0 -and
     $startRateOff.PreHeld -eq 0 -and $startRateOff.FakeHeldBlocks -eq 0 -and
     $startRateOff.PreTarget -eq 0 -and
     $startRateOff.PreWhy -eq 'no threshold (rate loop off)') `
    "rate_on=$($startRateOff.RateOn) why=$($startRateOff.PreWhy) target=$($startRateOff.PreTarget)B"

# THE LOW-RESERVE REGIME, recorded as a MEASUREMENT rather than as a guarantee.
# The guard under one device period changes the loop's target, not the applied
# ratio, so frames are still removed while the ratio slews back. What the gate
# pins is the SIZE of that: far below one device period, so it cannot be the
# cause of a starvation. See the guard in sl_audio.c for why it is documented as
# unvalidated - removing it changes no other observable in this arm.
$gulp = Invoke-Case -Name 'rate-gulp' -Mode 'gulp' -ExtraArgs @('1400', '4', '600') `
    -Env @{ 'SL_AUDIO_RATE' = '1' }
$gulpFrameMs = if ($gulp.LowResFrames -gt 0) { $gulp.LowResFrames / 22.047 } else { 0 }
Confirm-Case 'low reserve: the frames still removed stay far under one period' `
    ($gulp.Exit -eq 0 -and $gulp.LowResBlocks -gt 0 -and $gulpFrameMs -lt 10.0) `
    ("blocks=$($gulp.LowResBlocks) frames=$($gulp.LowResFrames) " +
     "= $([math]::Round($gulpFrameMs,2))ms of a 46.4ms period, floored=$($gulp.RateFloored)")
Confirm-Case 'low reserve: the arm reaches the guard at all (else it tests nothing)' `
    ($gulp.RateFloored -gt 0) "floored=$($gulp.RateFloored)"

# ================= THE PER-SUBMIT EXCURSION RECORD ========================
#
# WHAT IS BEING TESTED AND WHY THE ARMS ABOVE CANNOT TEST IT. AUDIOLAT samples
# once a second and the HOSTQUEUE counters are run totals, so between them they
# can say that the reserve ran thin 394 times somewhere in a 335 s session and
# nothing about when it started, how long it lasted, or which side of the
# transport caused it. The record under test collapses runs of triggered
# submits into one line each, bounded by a hard cap.
#
# Two arms, and they are a matched pair rather than one assertion and a hope:
#
#   seeded  the NEGATIVE control. The device queue STARTS at the depth the loop
#           steers at, so there is no fill transient, and nothing is done to it
#           afterwards. A steady stream must produce NO episode - and the zero
#           is only a measurement next to the submits that were looked at, so
#           both numbers are asserted. Every other arm in this file starts with
#           an empty queue and spends its first half minute thin, which is why
#           none of them can be this control.
#   hitch   the POSITIVE control, same seeded start plus ONE commanded producer
#           stall of a known length at a known instant. The record must place
#           it: an episode opened by the `gap` trigger, inside the commanded
#           window, with a gap at least as large as the stall.
#
# The fixture installs the clock seam (sl_audio.h) for every fake-device arm,
# so the gap under test is the commanded one and not this host's scheduling of
# the fixture's own loop. AUDIOEVSUM reports clock=seam, and that is asserted -
# a case that silently fell back to the OS clock would measure nothing and pass.
$evSteady = Invoke-Case -Name 'ev-seeded' -Mode 'seeded' -ExtraArgs @('400') `
    -Env @{ 'SL_AUDIO_RATE' = '1' }
Confirm-Case 'ev: the negative control ran the path it says it ran' `
    ($evSteady.Exit -eq 0 -and $evSteady.EvOn -eq 1 -and $evSteady.RateOn -eq 1 -and
     $evSteady.EvClock -eq 'seam' -and $evSteady.FakeSeedQ -gt 0) `
    "on=$($evSteady.EvOn) clock=$($evSteady.EvClock) seed_q=$($evSteady.FakeSeedQ)s"
# THE NEGATIVE CONTROL ASSERTS ITS OWN REASON: not "no line matched" but
# "11998 submits were examined and none of them tripped a trigger". The
# denominator is what makes the zero a result.
Confirm-Case 'NEGATIVE CONTROL: steady playback produces NO episode, over a real sample' `
    ($evSteady.EvEpisodes -eq 0 -and $evSteady.EvEmitted -eq 0 -and
     $evSteady.EvLines.Count -eq 0 -and $evSteady.EvObserved -gt 10000) `
    "episodes=$($evSteady.EvEpisodes) lines=$($evSteady.EvLines.Count) over observed=$($evSteady.EvObserved) submits"
Confirm-Case 'NEGATIVE CONTROL: and the census agrees nothing was thin' `
    ($evSteady.EvTrigEmpty -eq 0 -and $evSteady.EvTrigLow -eq 0 -and
     $evSteady.EvTrigDeep -eq 0 -and $evSteady.EvTrigGap -eq 0 -and
     $evSteady.EmptyAtSubmit -eq 0 -and $evSteady.BelowPeriod -eq 0) `
    "trig_low=$($evSteady.EvTrigLow) below_period=$($evSteady.BelowPeriod) trig_deep=$($evSteady.EvTrigDeep)"
# AND THE REASON THE ZERO IS NOT AN ACCIDENT OF AN INERT EMITTER: the rate
# correction saturated on hundreds of blocks in this very arm and no episode
# was opened, because saturation is the loop working and is recorded rather
# than reported as an excursion. An emitter that opened episodes on it would
# have spent its budget here.
Confirm-Case 'ev: saturation is recorded but never opens an episode' `
    ($evSteady.EvTrigSat -gt 0 -and $evSteady.EvEpisodes -eq 0) `
    "trig_sat=$($evSteady.EvTrigSat) with episodes=$($evSteady.EvEpisodes)"
Confirm-Case 'ev: a quiet run still reports its extremes, not a row of zeros' `
    ($evSteady.EvQHighest -gt 0 -and $evSteady.EvGapWorst -gt 0 -and
     $evSteady.EvThrDeep -gt 0) `
    "q_highest=$($evSteady.EvQHighest)s gap_worst=$($evSteady.EvGapWorst)s thr_deep=$($evSteady.EvThrDeep)s"

$hitchMs = 120
$evHitch = Invoke-Case -Name 'ev-hitch' -Mode 'hitch' -ExtraArgs @("$hitchMs", '400') `
    -Env @{ 'SL_AUDIO_RATE' = '1' }
Confirm-Case 'ev: the positive control commanded exactly one stall' `
    ($evHitch.Exit -eq 0 -and $evHitch.EvClock -eq 'seam' -and
     [math]::Abs($evHitch.FakeHitchS - ($hitchMs / 1000.0)) -lt 1e-6 -and
     $evHitch.FakeHitchDone -gt 0) `
    "hitch_s=$($evHitch.FakeHitchS) window $($evHitch.FakeHitchAt)..$($evHitch.FakeHitchDone)"
Confirm-Case 'POSITIVE CONTROL: the stall is detected, and detected as a GAP' `
    ($evHitch.EvEpisodes -ge 1 -and $evHitch.EvTrigGap -ge 1 -and
     $evHitch.EvLines.Count -ge 1 -and $evHitch.EvLines[0] -match 'kind=gap') `
    "episodes=$($evHitch.EvEpisodes) trig_gap=$($evHitch.EvTrigGap) first kind=$(Get-Str $evHitch.EvLines[0] 'kind=(\S+)')"
# PLACED IN TIME, which is the whole point: the worst gap must be reported at
# the instant the stall was commanded, not merely somewhere in the run.
$evFirstFrom = [double](Get-Num $evHitch.EvLines[0] 'from_wall=([0-9.]+)')
$evFirstGap = [double](Get-Num $evHitch.EvLines[0] 'gap_max=([0-9.]+)s')
Confirm-Case 'POSITIVE CONTROL: the gap is reported inside the commanded window' `
    ($evFirstFrom -ge $evHitch.FakeHitchAt -and
     $evFirstFrom -le ($evHitch.FakeHitchDone + 0.2) -and
     $evHitch.EvGapWorstWall -ge $evHitch.FakeHitchAt -and
     $evHitch.EvGapWorstWall -le ($evHitch.FakeHitchDone + 0.2)) `
    "episode from_wall=$evFirstFrom gap_worst_wall=$($evHitch.EvGapWorstWall) commanded $($evHitch.FakeHitchAt)..$($evHitch.FakeHitchDone)"
# AND SIZED: the reported gap must be at least the stall. It is LARGER by the
# one block period that would have elapsed anyway and by the drain's period
# quantisation, so the assertion is a floor, not an equality - an equality here
# would be asserting the fixture's arithmetic rather than the emitter's.
Confirm-Case 'POSITIVE CONTROL: the reported gap is at least the commanded stall' `
    ($evFirstGap -ge $evHitch.FakeHitchS -and
     $evHitch.EvGapWorst -ge $evHitch.FakeHitchS -and
     $evHitch.EvGapWorst -lt (10 * $evHitch.FakeHitchS)) `
    "gap_max=$($evFirstGap)s gap_worst=$($evHitch.EvGapWorst)s against a commanded $($evHitch.FakeHitchS)s"
# THE DURATION OF THE EXCURSION, not only its start: the stall empties the
# reserve and the loop can only walk it back at its ppm limit, so the record
# must carry the recovery as further episodes after the gap one. That is the
# field a 1 Hz line cannot supply.
Confirm-Case 'POSITIVE CONTROL: the recovery after the stall is recorded too' `
    ($evHitch.EvEpisodes -ge 2 -and $evHitch.EvTrigLow -gt 0 -and
     $evHitch.EvLines.Count -ge 2) `
    "episodes=$($evHitch.EvEpisodes) trig_low=$($evHitch.EvTrigLow) lines=$($evHitch.EvLines.Count)"
# THE EMITTER AND THE OLDER CENSUS MUST AGREE, submit for submit. They are
# counted at the same gate in the same call, so a difference means one of them
# is sampling something else - and that would make every figure here
# incomparable with the HOSTQUEUE line beside it in the same archive.
Confirm-Case 'ev: observed/trig_low/trig_empty reconcile with the HOSTQUEUE census' `
    ($evHitch.EvObserved -eq $evHitch.Sampled -and
     $evHitch.EvTrigLow -eq $evHitch.BelowPeriod -and
     $evHitch.EvTrigEmpty -eq $evHitch.EmptyAtSubmit) `
    ("observed=$($evHitch.EvObserved)/sampled=$($evHitch.Sampled) " +
     "trig_low=$($evHitch.EvTrigLow)/below_period=$($evHitch.BelowPeriod) " +
     "trig_empty=$($evHitch.EvTrigEmpty)/empty_at_submit=$($evHitch.EmptyAtSubmit)")
Confirm-Case 'ev: the fixture and the production counters saw the same run' `
    ($evHitch.FakeEvObserved -eq $evHitch.EvObserved -and
     $evHitch.FakeEvEpisodes -eq $evHitch.EvEpisodes -and
     $evHitch.FakeEvEmitted -eq $evHitch.EvEmitted) `
    "fixture $($evHitch.FakeEvObserved)/$($evHitch.FakeEvEpisodes) vs report $($evHitch.EvObserved)/$($evHitch.EvEpisodes)"

# ---- THE DRAIN-SERVICE ATTRIBUTION (AUDIODRAIN) --------------------------
#
# WHAT IT ADDS OVER THE GAP TRIGGER, which is the only reason it exists: a gap
# says the device went hungry and cannot say whether the PRODUCER ran. The
# drain service runs once per retrace on the thread that produces and submits,
# so wall-seconds-per-service separates "ran and had nothing to hand over" from
# "was not running at all". The two arms above are already the matched pair for
# it - the commanded stall advances the fixture's clock WITHOUT calling the
# drain service, which is exactly what a blocked frame does in production.
#
# EVERY FIGURE HERE IS READ OFF THE PRODUCTION AUDIODRAIN LINE, not through an
# accessor: it is what a reader of a run archive gets.
Confirm-Case 'drain: the steady arm MEASURED the service, with its denominators' `
    ($evSteady.DrLine -and $evSteady.DrSpan -gt 10000 -and
     $evSteady.DrWindow -gt 100 -and $evSteady.DrObserved -gt 10000 -and
     $evSteady.DrPerSubmit -gt 0 -and $evSteady.DrSvcMean -gt 0 -and
     -not $evSteady.DrNothingSaid) `
    ("span=$($evSteady.DrSpan) over window=$($evSteady.DrWindow)s " +
     "observed=$($evSteady.DrObserved) per_submit=$($evSteady.DrPerSubmit) " +
     "svc_mean=$($evSteady.DrSvcMean)s")
# NEGATIVE CONTROL, and it asserts its own reason: steady playback must not be
# reported as a blocked frame, over a span that was actually measured.
Confirm-Case 'NEGATIVE CONTROL: steady playback is NOT attributed to a blocked frame' `
    ($evSteady.DrSvcRatio -lt 4.0 -and -not $evSteady.DrBlockedSaid) `
    ("svc_ratio=$($evSteady.DrSvcRatio) (svc_max=$($evSteady.DrSvcMax)s against " +
     "svc_mean=$($evSteady.DrSvcMean)s) over span=$($evSteady.DrSpan) service(s)")
# POSITIVE CONTROL: the commanded stall must raise the service interval, be
# placed inside the commanded window, and be said in words. The floor is the
# commanded stall divided by the services the submit after it carried - an
# equality here would be asserting the fixture's own arithmetic.
Confirm-Case 'POSITIVE CONTROL: the commanded stall raises wall-per-service' `
    ($evHitch.DrSvcRatio -ge 4.0 -and $evHitch.DrSvcMaxDr -gt 0 -and
     $evHitch.DrSvcMax -ge ($evHitch.FakeHitchS / $evHitch.DrSvcMaxDr) -and
     $evHitch.DrBlockedSaid) `
    ("svc_max=$($evHitch.DrSvcMax)s over $($evHitch.DrSvcMaxDr) service(s) of a " +
     "$($evHitch.DrSvcMaxGap)s gap, ratio=$($evHitch.DrSvcRatio) against a " +
     "commanded $($evHitch.FakeHitchS)s")
Confirm-Case 'POSITIVE CONTROL: and it is placed inside the commanded window' `
    ($evHitch.DrSvcMaxWall -ge $evHitch.FakeHitchAt -and
     $evHitch.DrSvcMaxWall -le ($evHitch.FakeHitchDone + 0.2)) `
    "svc_max_wall=$($evHitch.DrSvcMaxWall) commanded $($evHitch.FakeHitchAt)..$($evHitch.FakeHitchDone)"
# THE TWO LINES MUST AGREE ON THE SAME RUN. gap_worst and observed appear on
# both AUDIOEVSUM and AUDIODRAIN; if they disagree, one of them is sampling a
# different stream and neither can be read beside the other in an archive.
Confirm-Case 'drain: AUDIODRAIN and AUDIOEVSUM report the same run' `
    ($evHitch.DrObserved -eq $evHitch.EvObserved -and
     [math]::Abs($evHitch.DrGapWorst - $evHitch.EvGapWorst) -lt 1e-9 -and
     $evHitch.DrGapWorstDr -gt 0) `
    ("observed $($evHitch.DrObserved)/$($evHitch.EvObserved) " +
     "gap_worst $($evHitch.DrGapWorst)/$($evHitch.EvGapWorst) " +
     "gap_worst_drains=$($evHitch.DrGapWorstDr)")

# ---- THE POST-GAP DEVICE HOLD (SL_AUDIO_GAP_HOLD) -------------------------
#
# A 510 ms commanded stall rather than the 120 ms one above, because that is
# the magnitude measured on the reported run (build/diag/r033-evidence): a
# producer gap of 0.5106 s that emptied the device queue and left it under one
# device period for 219 submits. The pair below is the same arm with the
# mechanism off and on.
$holdMs = 510
$holdOff = Invoke-Case -Name 'hold-off' -Mode 'hitch' -ExtraArgs @("$holdMs", '400') `
    -Env @{ 'SL_AUDIO_RATE' = '1'; 'SL_AUDIO_GAP_HOLD' = '0' }
# An explicit opt out on the same late-producer arm is the control. The queue
# empties, so zero holds is an effect of the override, not an absent trigger.
Confirm-Case 'OPT OUT: the post-gap hold is OFF on an eligible gap' `
    ($holdOff.Exit -eq 0 -and $holdOff.HoldOn -eq 0 -and $holdOff.Holds -eq 0 -and
     $holdOff.FakeHoldBlocks -eq 0 -and $holdOff.EvTrigEmpty -gt 0 -and
     $holdOff.EvTrigGap -ge 1 -and
     $holdOff.HoldWhy -eq 'off (SL_AUDIO_GAP_HOLD=0)') `
    ("on=$($holdOff.HoldOn) holds=$($holdOff.Holds) model_held=$($holdOff.FakeHoldBlocks) " +
     "with trig_empty=$($holdOff.EvTrigEmpty) trig_gap=$($holdOff.EvTrigGap) " +
     "why=`"$($holdOff.HoldWhy)`"")
$holdOn = Invoke-Case -Name 'hold-on' -Mode 'hitch' -ExtraArgs @("$holdMs", '400') `
    -Env @{ 'SL_AUDIO_RATE' = '1' }
Confirm-Case 'DEFAULT: the scoped hold fires on the emptied queue, once' `
    ($holdOn.Exit -eq 0 -and $holdOn.HoldOn -eq 1 -and $holdOn.Holds -ge 1 -and
     $holdOn.HoldHeldS -gt 0 -and $holdOn.HoldStill -eq 0 -and
     $holdOn.HoldCeiling -gt 0) `
    ("holds=$($holdOn.Holds) held_s=$($holdOn.HoldHeldS) longest=$($holdOn.HoldLongestS)s " +
     "ceiling=$($holdOn.HoldCeiling)s ceiling_hits=$($holdOn.HoldCeilHits) " +
     "still_held=$($holdOn.HoldStill)")
# AND THE MODEL HONOURED IT. One without the other is the failure sl_audio.h
# names: a model that kept draining through the pause would report the hold as
# having no effect, which is a wrong answer rather than a failed assertion.
Confirm-Case 'the fixture model withheld the device while the hold was on' `
    ($holdOn.FakeHoldBlocks -gt 0 -and $holdOn.FakeHolds -eq $holdOn.Holds -and
     [math]::Abs($holdOn.FakeHoldHeldS - $holdOn.HoldHeldS) -lt 1e-6) `
    ("model_held_blocks=$($holdOn.FakeHoldBlocks) fixture holds=$($holdOn.FakeHolds) " +
     "vs report holds=$($holdOn.Holds), held_s $($holdOn.FakeHoldHeldS)/$($holdOn.HoldHeldS)")
# WHAT CHANGED, as a difference between the pair and not as an absolute: the
# thin-queue window after the stall is what the player hears, and the hold
# exists to end it. Both counters come from the same production census.
Confirm-Case 'WHAT CHANGED: the thin-queue window after the stall shrinks' `
    ($holdOn.BelowPeriod -lt $holdOff.BelowPeriod -and
     $holdOn.EmptyAtSubmit -le $holdOff.EmptyAtSubmit -and
     $holdOff.BelowPeriod -gt 0) `
    ("below_period $($holdOff.BelowPeriod) -> $($holdOn.BelowPeriod), " +
     "empty_at_submit $($holdOff.EmptyAtSubmit) -> $($holdOn.EmptyAtSubmit), " +
     "over sampled $($holdOff.Sampled)/$($holdOn.Sampled)")
# AND WHAT IT COST, recorded rather than left out: the hold is a contiguous
# silence of about the reserve it is refilling. The case asserts the cost is
# bounded by the ceiling, which is the only promise the mechanism makes.
Confirm-Case 'the hold cost is bounded by its own ceiling' `
    ($holdOn.HoldLongestS -le ($holdOn.HoldCeiling + 1e-6) -and
     $holdOn.HoldHeldS -le ($holdOn.HoldCeiling * $holdOn.Holds + 1e-6)) `
    ("longest=$($holdOn.HoldLongestS)s held_s=$($holdOn.HoldHeldS)s over " +
     "$($holdOn.Holds) hold(s), ceiling=$($holdOn.HoldCeiling)s")
# NEGATIVE CONTROL: armed and never fires on steady playback. The zero carries
# its denominator - 11998 submits were examined and not one armed it.
$holdSteady = Invoke-Case -Name 'hold-steady' -Mode 'seeded' -ExtraArgs @('400') `
    -Env @{ 'SL_AUDIO_RATE' = '1'; 'SL_AUDIO_GAP_HOLD' = '1' }
Confirm-Case 'NEGATIVE CONTROL: armed, steady playback never arms the hold' `
    ($holdSteady.Exit -eq 0 -and $holdSteady.HoldOn -eq 1 -and
     $holdSteady.Holds -eq 0 -and $holdSteady.FakeHoldBlocks -eq 0 -and
     $holdSteady.EvObserved -gt 10000) `
    ("on=$($holdSteady.HoldOn) holds=$($holdSteady.Holds) over " +
     "observed=$($holdSteady.EvObserved) submits, model_held=$($holdSteady.FakeHoldBlocks)")
# AND THE STEADY ARM'S OWN QUEUE IS UNTOUCHED by arming it, which is the
# "preserve steady-state behaviour" property stated as a number: the same arm
# with the mechanism on must report the same census as with it off.
Confirm-Case 'ARMED CHANGES NOTHING IN STEADY STATE: the census is identical' `
    ($holdSteady.BelowPeriod -eq $evSteady.BelowPeriod -and
     $holdSteady.EmptyAtSubmit -eq $evSteady.EmptyAtSubmit -and
     $holdSteady.Sampled -eq $evSteady.Sampled -and
     $holdSteady.EvEpisodes -eq $evSteady.EvEpisodes) `
    ("below_period $($evSteady.BelowPeriod)/$($holdSteady.BelowPeriod) " +
     "empty $($evSteady.EmptyAtSubmit)/$($holdSteady.EmptyAtSubmit) " +
     "sampled $($evSteady.Sampled)/$($holdSteady.Sampled) " +
     "episodes $($evSteady.EvEpisodes)/$($holdSteady.EvEpisodes)")
# BOUNDARY: the hold releases on the start-up pre-roll's threshold, so with the
# rate loop off there is no depth to wait for and it refuses to arm. The arm is
# the SAME stall as the firing arm above, so holds=0 here is a refusal and not a
# missing condition - the record still reports the gap and the emptied queue, and
# the why= says which of the two zeros this is.
$holdNoThr = Invoke-Case -Name 'hold-no-threshold' -Mode 'hitch' `
    -ExtraArgs @("$holdMs", '400') `
    -Env @{ 'SL_AUDIO_RATE' = '0'; 'SL_AUDIO_GAP_HOLD' = '1' }
Confirm-Case 'BOUNDARY: armed with no reserve threshold, the hold refuses to arm' `
    ($holdNoThr.Exit -eq 0 -and $holdNoThr.HoldOn -eq 1 -and
     $holdNoThr.Holds -eq 0 -and $holdNoThr.FakeHoldBlocks -eq 0 -and
     $holdNoThr.HoldStill -eq 0 -and
     $holdNoThr.EvTrigGap -ge 1 -and $holdNoThr.EvTrigEmpty -gt 0 -and
     $holdNoThr.HoldWhy -like 'inert*') `
    ("on=$($holdNoThr.HoldOn) holds=$($holdNoThr.Holds) " +
     "model_held=$($holdNoThr.FakeHoldBlocks) with the gap still recorded " +
     "(trig_gap=$($holdNoThr.EvTrigGap) trig_empty=$($holdNoThr.EvTrigEmpty)) " +
     "why=`"$($holdNoThr.HoldWhy)`"")

# ---- SCOPING THE HOLD BY GAP SIZE (SL_AUDIO_GAP_HOLD_MIN) -----------------
#
# The two gap populations measured in one recorded session are a stage-load
# transition (0.4002 s and 0.3567 s) and an in-mission frame stall (0.1321 s,
# 0.1071 s, 0.0803 s), the second of which the frame-cadence sidecar shows to be
# a blocked frame that stopped the picture as well. The arms below are sized to
# those two populations, 400 ms and 160 ms, and the floor is the 250 ms that
# separates them. THE THREE ARE A SET: the load arm must still hold, the
# in-mission arm must not, and the in-mission arm WITHOUT the floor must hold -
# otherwise the middle zero would prove nothing about the floor.
$floorS = '0.25'
$holdFloorLoad = Invoke-Case -Name 'hold-floor-load' -Mode 'hitch' `
    -ExtraArgs @('400', '400') `
    -Env @{ 'SL_AUDIO_RATE' = '1'; 'SL_AUDIO_GAP_HOLD' = '1';
            'SL_AUDIO_GAP_HOLD_MIN' = $floorS }
Confirm-Case 'SCOPED: a load-sized gap still arms the hold under the floor' `
    ($holdFloorLoad.Exit -eq 0 -and $holdFloorLoad.HoldOn -eq 1 -and
     $holdFloorLoad.Holds -ge 1 -and $holdFloorLoad.FakeHoldBlocks -gt 0 -and
     $holdFloorLoad.HoldFloorSkip -eq 0 -and
     [math]::Abs($holdFloorLoad.HoldMinGap - [double]$floorS) -lt 1e-6) `
    ("min_gap=$($holdFloorLoad.HoldMinGap)s holds=$($holdFloorLoad.Holds) " +
     "model_held=$($holdFloorLoad.FakeHoldBlocks) " +
     "floor_skips=$($holdFloorLoad.HoldFloorSkip)")
$holdFloorMiss = Invoke-Case -Name 'hold-floor-mission' -Mode 'hitch' `
    -ExtraArgs @('160', '400') `
    -Env @{ 'SL_AUDIO_RATE' = '1'; 'SL_AUDIO_GAP_HOLD' = '1';
            'SL_AUDIO_GAP_HOLD_MIN' = $floorS }
Confirm-Case 'SCOPED: an in-mission-sized gap does NOT arm it, and says why' `
    ($holdFloorMiss.Exit -eq 0 -and $holdFloorMiss.HoldOn -eq 1 -and
     $holdFloorMiss.Holds -eq 0 -and $holdFloorMiss.FakeHoldBlocks -eq 0 -and
     $holdFloorMiss.HoldFloorSkip -ge 1 -and
     $holdFloorMiss.HoldWhy -like 'scoped out*') `
    ("holds=$($holdFloorMiss.Holds) floor_skips=$($holdFloorMiss.HoldFloorSkip) " +
     "model_held=$($holdFloorMiss.FakeHoldBlocks) " +
     "why=`"$($holdFloorMiss.HoldWhy)`"")
$holdFloorCtl = Invoke-Case -Name 'hold-floor-control' -Mode 'hitch' `
    -ExtraArgs @('160', '400') `
    -Env @{ 'SL_AUDIO_RATE' = '1'; 'SL_AUDIO_GAP_HOLD' = '1';
            'SL_AUDIO_GAP_HOLD_MIN' = '0' }
Confirm-Case 'POSITIVE CONTROL: the same short gap DOES arm it with no floor' `
    ($holdFloorCtl.Exit -eq 0 -and $holdFloorCtl.HoldOn -eq 1 -and
     $holdFloorCtl.Holds -ge 1 -and $holdFloorCtl.FakeHoldBlocks -gt 0 -and
     $holdFloorCtl.HoldMinGap -eq 0 -and $holdFloorCtl.HoldFloorSkip -eq 0) `
    ("min_gap=$($holdFloorCtl.HoldMinGap)s holds=$($holdFloorCtl.Holds) " +
     "model_held=$($holdFloorCtl.FakeHoldBlocks), so the middle arm's zero is " +
     "the floor's doing and not a missing condition")
# AND IT CHANGED NO PCM. The two 160 ms arms submit the same bytes - same mode,
# same arguments - so the floor's whole effect must be on the device. The dump
# is written before the host stage, so an identical hash is the direct proof.
Confirm-Case 'the floor changes the device, not the PCM: the dumps hash alike' `
    ((Get-FileHash -Algorithm SHA256 -LiteralPath $holdFloorMiss.Dump).Hash -eq
     (Get-FileHash -Algorithm SHA256 -LiteralPath $holdFloorCtl.Dump).Hash) `
    ((Get-FileHash -Algorithm SHA256 -LiteralPath $holdFloorCtl.Dump).Hash.Substring(0, 16) +
     " over $((Get-Item -LiteralPath $holdFloorCtl.Dump).Length) B")
Confirm-Case 'DEFAULT: the report names the 0.25-second minimum gap' `
    ($holdOn.HoldMinGap -eq 0.25 -and $holdOn.HoldFloorSkip -eq 0 -and
     $holdOff.HoldMinGap -eq 0.25 -and $holdSteady.HoldMinGap -eq 0.25) `
    ("hold-on min_gap=$($holdOn.HoldMinGap)s skips=$($holdOn.HoldFloorSkip), " +
     "hold-off min_gap=$($holdOff.HoldMinGap)s, " +
     "hold-steady min_gap=$($holdSteady.HoldMinGap)s")

# A DEEP STANDING QUEUE IS THE OTHER EXCURSION, and it is the shape a recorded
# v0.6.0 session shows: an uncorrected path whose queue rises for as long as the
# process runs. The record must name it `deep` and say where it got worst.
$evDeep = Invoke-Case -Name 'ev-deep' -Mode 'drift' -ExtraArgs @('330', '600') `
    -Env @{ 'SL_AUDIO_RATE' = '0' }
Confirm-Case 'POSITIVE CONTROL: an uncorrected rising queue is recorded as deep' `
    ($evDeep.Exit -eq 0 -and $evDeep.EvTrigDeep -gt 0 -and
     $evDeep.EvQHighest -gt $evDeep.EvThrDeep -and
     $evDeep.EvEpisodes -ge 1) `
    "trig_deep=$($evDeep.EvTrigDeep) q_highest=$($evDeep.EvQHighest)s over thr_deep=$($evDeep.EvThrDeep)s at wall $($evDeep.EvQHighWall)"
Confirm-Case 'CONTROL: the corrected arm of the same drift never goes deep' `
    ($driftOn.EvTrigDeep -eq 0 -and $driftOn.EvObserved -gt 10000) `
    "trig_deep=$($driftOn.EvTrigDeep) over observed=$($driftOn.EvObserved) submits"
# A DEVICE STALL is the third shape, and the record must place that one too.
# The arm stalls the device a THIRD of the way in (hostqueue_test.c), so the
# window is derived from that arm's own commanded length rather than written
# here as a constant - a case whose bounds are a constant silently stops
# testing anything when the arm's length changes.
$burstDeepWall = $burstOn.EvQHighWall
$burstStallAt = $burstOn.FakeSeconds / 3.0
Confirm-Case 'POSITIVE CONTROL: a device stall is placed at the instant it happened' `
    ($burstOn.FakeSeconds -gt 0 -and $burstOn.EvTrigDeep -gt 0 -and
     $burstDeepWall -ge $burstStallAt -and
     $burstDeepWall -lt (2.0 * $burstStallAt)) `
    "trig_deep=$($burstOn.EvTrigDeep) q_highest=$($burstOn.EvQHighest)s at wall $burstDeepWall (stall commanded at $burstStallAt)"

# THE HARD CAP, asserted rather than trusted: it is the only thing bounding
# this emitter's contribution to a log, and an uncapped diagnostic in a
# playthrough recording is the defect it was written to avoid. The same arm with
# the cap set to 2 must print 2 lines and ACCOUNT for the rest.
$evCapped = Invoke-Case -Name 'ev-capped' -Mode 'hitch' -ExtraArgs @("$hitchMs", '400') `
    -Env @{ 'SL_AUDIO_RATE' = '1'; 'SL_AUDIO_EV_MAX' = '2' }
Confirm-Case 'ev: the line cap is enforced and the loss is accounted' `
    ($evCapped.Exit -eq 0 -and $evCapped.EvCap -eq 2 -and
     $evCapped.EvEmitted -eq 2 -and $evCapped.EvLines.Count -eq 2 -and
     $evCapped.EvEpisodes -eq $evHitch.EvEpisodes -and
     $evCapped.EvSuppressed -eq ($evHitch.EvEpisodes - 2)) `
    "cap=2 emitted=$($evCapped.EvEmitted) lines=$($evCapped.EvLines.Count) suppressed=$($evCapped.EvSuppressed) of episodes=$($evCapped.EvEpisodes)"
# The documented line width is asserted at the END of this script, over every
# line every arm emitted, because the record is on by default and so the widest
# line is produced by an arm that is not one of the ev-* cases.
# AND THE REPORTED BYTE COUNT MUST MATCH WHAT WAS WRITTEN, so the volume figure
# in an archive is a measurement of this emitter and not an estimate. The
# summary line itself is written after the count, so it is excluded.
$evHitchWritten = (@($evHitch.EvLines) | Measure-Object -Property Length -Sum).Sum +
                  $evHitch.EvLines.Count    # one newline each
Confirm-Case 'ev: the reported bytes= equals the bytes actually written' `
    ($evHitch.EvBytes -eq $evHitchWritten) `
    "bytes=$($evHitch.EvBytes) against $evHitchWritten measured over $($evHitch.EvLines.Count) line(s)"

# OFF IS OFF, and it still says so. SL_AUDIO_EV=0 must emit no episode line at
# all, and the summary must remain - an archive has to be able to tell a run
# with no excursions from a run that was not watching for them.
$evOff = Invoke-Case -Name 'ev-off' -Mode 'hitch' -ExtraArgs @("$hitchMs", '400') `
    -Env @{ 'SL_AUDIO_RATE' = '1'; 'SL_AUDIO_EV' = '0' }
Confirm-Case 'CONTROL SL_AUDIO_EV=0: nothing is sampled and nothing is printed' `
    ($evOff.Exit -eq 0 -and $evOff.EvOn -eq 0 -and $evOff.EvObserved -eq 0 -and
     $evOff.EvLines.Count -eq 0 -and $evOff.EvBytes -eq 0 -and
     $evOff.EvSubmits -gt 10000) `
    "on=$($evOff.EvOn) observed=$($evOff.EvObserved) bytes=$($evOff.EvBytes) of submits=$($evOff.EvSubmits)"
# ...and the two zeros are told apart IN WORDS, because a reader scanning for a
# number will not weigh a denominator. This is the check that would have caught
# the false pass where a 0 count meant "nothing measured".
Confirm-Case 'CONTROL SL_AUDIO_EV=0: the report says the zeros are an absence of measurement' `
    ($evOff.Text -match 'the excursion record measured NOTHING') ''
Confirm-Case 'ev: and a watched run does NOT carry that warning' `
    ($evSteady.Text -notmatch 'the excursion record measured NOTHING') ''
# THE SAME TWO ZEROS ON THE DRAIN LINE. With the record off nothing observes
# the service either, so span= is 0 - and that zero means "not measured", which
# the line says in words. The watched arm must NOT carry the sentence, which is
# what stops it from being a sentence that is always printed.
Confirm-Case 'CONTROL SL_AUDIO_EV=0: AUDIODRAIN reports its zeros as unmeasured' `
    ($evOff.DrLine -and $evOff.DrObserved -eq 0 -and $evOff.DrSpan -eq 0 -and
     $evOff.DrSvcMax -eq 0 -and $evOff.DrNothingSaid) `
    "observed=$($evOff.DrObserved) span=$($evOff.DrSpan) svc_max=$($evOff.DrSvcMax)s, said in words"
Confirm-Case 'drain: and a watched run does NOT carry that warning' `
    (-not $evSteady.DrNothingSaid -and $evSteady.DrSpan -gt 0) `
    "span=$($evSteady.DrSpan)"

# ================= THE PER-WINDOW TRANSPORT RECORD =======================
#
# WHAT IS BEING TESTED, AND WHY NO ARM ABOVE TESTS IT. Every arm above drives
# the mismatch from the DEVICE's side, because until now the fixture's producer
# was real time by construction. So the one question the record exists to answer
# - a queue is moving, which SIDE moved it - had a positive control on one side
# only. These arms command both, at magnitudes chosen from the measured
# captures, and the assertion in every case is that the SHIPPED emitter named
# the side the fixture drove.
#
# THE PAIR THAT MATTERS is `rate-drift-off` above and `win-pdrift` below: 330
# ppm of mismatch, 1200 s, the queue growing at the same rate in both, and the
# cause opposite. Nothing in the queue depth distinguishes them.
Confirm-Case 'win: the record ran, on by default, on the clock seam' `
    ($evSteady.WinOn -eq 1 -and $evSteady.WinClock -eq 'seam' -and
     $evSteady.WinSpanS -eq 10.0 -and $evSteady.WinCap -eq 256 -and
     $evSteady.WinLines.Count -gt 30) `
    ("on=$($evSteady.WinOn) clock=$($evSteady.WinClock) win_s=$($evSteady.WinSpanS) " +
     "cap=$($evSteady.WinCap) lines=$($evSteady.WinLines.Count)")
# THE NEGATIVE CONTROL, and it asserts its own reason: not "no verdict matched"
# but "every one of 39 windows over 11998 submits was examined and named
# NEITHER side". The denominators are what make the two zeros a result.
$winSteadyNeither = @($evSteady.WinLines | Where-Object { $_ -match ' attrib=neither ' }).Count
Confirm-Case 'NEGATIVE CONTROL: a steady transport names NEITHER side, on every window' `
    ($evSteady.WinNeither -eq $evSteady.WinWindows -and $evSteady.WinProducer -eq 0 -and
     $evSteady.WinDrain -eq 0 -and $evSteady.WinBoth -eq 0 -and
     $evSteady.WinUnmeas -eq 0 -and $evSteady.WinWindows -ge 39 -and
     $winSteadyNeither -eq $evSteady.WinLines.Count) `
    ("neither=$($evSteady.WinNeither) of windows=$($evSteady.WinWindows) over " +
     "observed=$($evSteady.WinObserved) submit(s); producer=$($evSteady.WinProducer) " +
     "drain=$($evSteady.WinDrain) both=$($evSteady.WinBoth)")
Confirm-Case 'NEGATIVE CONTROL: and it attributes the run to neither side either' `
    (-not $evSteady.WinProdSaid -and -not $evSteady.WinDrainSaid -and
     -not $evSteady.WinNothingSaid -and
     [math]::Abs($evSteady.WinProdRate - 1.0) -lt $evSteady.WinTolProd -and
     [math]::Abs($evSteady.WinConsFed - 1.0) -lt $evSteady.WinTolCons -and
     -not $evSteady.WinExclSaid -and
     [math]::Abs($evSteady.WinFedS - $evSteady.WinRunSpan) -lt 0.01) `
    ("run_prod_rate=$($evSteady.WinProdRate) run_cons_fed_rate=$($evSteady.WinConsFed) " +
     "tol_prod=$($evSteady.WinTolProd) tol_cons=$($evSteady.WinTolCons), no sentence, " +
     "fed for all $($evSteady.WinFedS)s of $($evSteady.WinRunSpan)s")
# THE IDENTITY IS CHECKABLE ON THE LINE, which is the whole claim that the
# consumption figure is a measurement and not an estimate: over the run,
# queue change = correction + produced - consumed, to within one period of
# sampling phase. Asserted on the production summary's own fields.
$winIdent = $evSteady.WinRunDq - ($evSteady.WinRunCorr + $evSteady.WinRunProd - $evSteady.WinRunCons)
Confirm-Case 'win: dq = corr + prod - cons closes on the run, to a rounding' `
    ([math]::Abs($winIdent) -lt 0.005 -and $evSteady.WinRunProd -gt 300) `
    ("residual=$([math]::Round($winIdent,5))s over run_prod=$($evSteady.WinRunProd)s " +
     "(dq=$($evSteady.WinRunDq) corr=$($evSteady.WinRunCorr) cons=$($evSteady.WinRunCons))")
# THE DEVICE SIDE, at the realistic magnitude, with the correction OFF and ON.
# 330 ppm is 0.033 per cent - far below the per-window tolerance at a 10 s
# window and far above it over 1200 s - so this arm is also the measured
# statement of the resolution limit documented in sl_audio.h: the per-window
# verdict says `neither` throughout and the RUN-WIDE rate names the drain side.
Confirm-Case 'POSITIVE CONTROL: a 330ppm slow drain is attributed to the DRAIN side' `
    ($driftOff.WinConsFed -lt 1.0 - $driftOff.WinTolCons -and
     [math]::Abs($driftOff.WinProdRate - 1.0) -lt $driftOff.WinTolProd -and
     $driftOff.WinDrainSaid -and -not $driftOff.WinProdSaid) `
    ("run_cons_fed_rate=$($driftOff.WinConsFed) run_prod_rate=$($driftOff.WinProdRate) " +
     "tol_cons=$($driftOff.WinTolCons), named in words")
Confirm-Case 'win: and the per-window verdict CANNOT see it, which is the stated limit' `
    ($driftOff.WinNeither -eq $driftOff.WinWindows -and $driftOff.WinDrain -eq 0 -and
     $driftOff.WinTolCons -lt 0.0005 -and $driftOff.WinWindows -ge 100) `
    ("windows=$($driftOff.WinWindows) all neither; run tol_cons=$($driftOff.WinTolCons) " +
     "against a 10 s window's 0.0046")
Confirm-Case 'win: the correction hides the queue depth but NOT the attribution' `
    ($driftOn.VerdictPass -eq 1 -and $driftOn.WinDrainSaid -and
     $driftOn.WinConsFed -lt 1.0 - $driftOn.WinTolCons -and
     -not $driftOn.WinProdSaid) `
    ("queue held (pass=$($driftOn.VerdictPass)) with run_cons_fed_rate=$($driftOn.WinConsFed) " +
     "still outside tol_cons=$($driftOn.WinTolCons)")
# THE PRODUCER SIDE, the same 330 ppm and the same length, so the two arms differ
# in nothing a queue depth can see.
$winPDrift = Invoke-Case -Name 'win-pdrift' -Mode 'pdrift' -ExtraArgs @('330', '1200') `
    -Env @{ 'SL_AUDIO_RATE' = '0' }
Confirm-Case 'POSITIVE CONTROL: a 330ppm fast PRODUCER is attributed to the PRODUCER' `
    ($winPDrift.Exit -eq 0 -and $winPDrift.FakeWinProdPpm -eq 330 -and
     $winPDrift.FakeWinDevPpm -eq 0 -and
     $winPDrift.WinProdRate -gt 1.0 + $winPDrift.WinTolProd -and
     $winPDrift.WinProdSaid -and -not $winPDrift.WinDrainSaid) `
    ("commanded prod=+$($winPDrift.FakeWinProdPpm)ppm dev=$($winPDrift.FakeWinDevPpm)ppm -> " +
     "run_prod_rate=$($winPDrift.WinProdRate) run_cons_rate=$($winPDrift.WinConsRate)")
# AND THE TWO ARMS ARE INDISTINGUISHABLE AT THE QUEUE. This is the case that
# would fail on any attribution that read the queue alone: both arms grew the
# queue by the same amount over the same run, and the two verdicts are opposite.
Confirm-Case 'win: the two 330ppm arms grew the queue alike and were attributed APART' `
    ([math]::Abs($winPDrift.WinRunDq - $driftOff.WinRunDq) -lt
     0.25 * [math]::Abs($driftOff.WinRunDq) -and
     [math]::Abs($driftOff.WinRunDq) -gt 0.1 -and
     $winPDrift.WinProdSaid -and -not $winPDrift.WinDrainSaid -and
     $driftOff.WinDrainSaid -and -not $driftOff.WinProdSaid) `
    ("dq producer-arm=$($winPDrift.WinRunDq)s drain-arm=$($driftOff.WinRunDq)s; " +
     "verdicts PRODUCER vs DRAIN")
# A BURST ON EACH SIDE, large enough for ONE WINDOW to name it. The device-side
# one is a commanded consumption pause; the producer-side one is a catch-up burst
# at the rate the production pacer can actually make (SL_VI_CATCHUP_MAX).
$winBurst = Invoke-Case -Name 'win-burst' -Mode 'burst' -ExtraArgs @('40', '400') `
    -Env @{ 'SL_AUDIO_RATE' = '1' }
$winBurstDrainLines = @($winBurst.WinLines | Where-Object { $_ -match ' attrib=drain ' })
Confirm-Case 'POSITIVE CONTROL: a commanded drain PAUSE names the drain side, per window' `
    ($winBurst.Exit -eq 0 -and $winBurst.WinDrain -ge 1 -and $winBurst.WinProducer -eq 0 -and
     $winBurst.WinBoth -eq 0 -and $winBurstDrainLines.Count -eq $winBurst.WinDrain -and
     $winBurst.FakeWinStFrom -gt 0) `
    ("drain=$($winBurst.WinDrain) producer=$($winBurst.WinProducer) of " +
     "windows=$($winBurst.WinWindows), stall commanded $($winBurst.FakeWinStFrom)-$($winBurst.FakeWinStTo)s")
$winPBurst = Invoke-Case -Name 'win-pburst' -Mode 'pburst' -ExtraArgs @('60', '400') `
    -Env @{ 'SL_AUDIO_RATE' = '1' }
$winPBurstProdLines = @($winPBurst.WinLines | Where-Object { $_ -match ' attrib=producer ' })
Confirm-Case 'POSITIVE CONTROL: a producer CATCH-UP burst names the producer, per window' `
    ($winPBurst.Exit -eq 0 -and $winPBurst.WinProducer -ge 1 -and
     $winPBurst.WinDrain -eq 0 -and $winPBurst.WinBoth -eq 0 -and
     $winPBurstProdLines.Count -eq $winPBurst.WinProducer -and
     $winPBurst.FakeWinPbDone -eq 60) `
    ("producer=$($winPBurst.WinProducer) drain=$($winPBurst.WinDrain) of " +
     "windows=$($winPBurst.WinWindows), $($winPBurst.FakeWinPbDone) block(s) commanded " +
     "over $($winPBurst.FakeWinPbFrom)-$($winPBurst.FakeWinPbTo)s")
# A PRODUCER STALL IS ALSO THE PRODUCER, and that is not automatic: a stall deep
# enough to empty the queue drags the measured consumption down with it, so
# without the starved-queue rule in sl_audio.c this arm reports `both`. It did,
# before that rule. The window that names it is the one the stall is in.
$winHitchProd = @($evHitch.WinLines | Where-Object { $_ -match ' attrib=producer ' })
Confirm-Case 'POSITIVE CONTROL: a commanded producer STALL names the producer, not both' `
    ($evHitch.WinProducer -ge 1 -and $evHitch.WinBoth -eq 0 -and
     $evHitch.WinDrain -eq 0 -and $winHitchProd.Count -eq $evHitch.WinProducer) `
    ("producer=$($evHitch.WinProducer) both=$($evHitch.WinBoth) drain=$($evHitch.WinDrain) " +
     "of windows=$($evHitch.WinWindows), stall $($evHitch.FakeHitchS)s")
# ...and the window it named carries the stall, which is what makes the verdict
# a placement in time and not a run total wearing a window's clothes.
$winHitchGapOk = $false
foreach ($l in $winHitchProd) {
    $g = [double](Get-Num $l ' gap_max=([0-9.]+)s')
    $qm = [double](Get-Num $l ' q_min=([0-9.]+)s')
    if ($g -ge $evHitch.FakeHitchS * 0.9 -and $qm -eq 0.0) { $winHitchGapOk = $true }
}
Confirm-Case 'win: the named window carries the commanded gap and an emptied queue' `
    ($winHitchGapOk) `
    "a producer window with gap_max >= $([math]::Round($evHitch.FakeHitchS * 0.9,3))s and q_min=0"
# AND THE SENTENCE AGREES WITH THE VERDICT, which is a separate obligation and
# was a separate defect: the summary's run-wide rates are not window verdicts,
# so with the starved-queue rule applied only per window this arm named the
# producer on the window and the DRAIN SIDE in words - a measured
# mis-attribution in the one part of the record a reader acts on directly.
#
# EACH FIGURE IS JUDGED AGAINST ITS OWN TOLERANCE. The whole-span rate is
# judged against one device period over the whole span, which is what a reader
# who had never heard of the fed subset would have used; the fed rate is judged
# against the printed tol_cons, which is wider by its fed_runs factor. Comparing
# the whole-span figure against the FED tolerance mixes the two and makes the
# case turn on how fragmented the arm was - which is how this clause failed once
# that factor was introduced. The last clause states the finding directly: the
# fed figure is closer to unity than the whole-span one.
Confirm-Case 'POSITIVE CONTROL: a producer STALL is not blamed on the drain side in WORDS either' `
    ($evHitch.WinProdSaid -and -not $evHitch.WinDrainSaid -and
     $evHitch.WinExclSaid -and $evHitch.WinRunQMin -eq 0.0 -and
     $evHitch.WinFedS -lt $evHitch.WinRunSpan -and
     $evHitch.WinConsRate -lt 1.0 - ($evHitch.FakeOnePeriod / $evHitch.WinRunSpan) -and
     [math]::Abs($evHitch.WinConsFed - 1.0) -lt $evHitch.WinTolCons -and
     [math]::Abs($evHitch.WinConsFed - 1.0) -lt [math]::Abs($evHitch.WinConsRate - 1.0)) `
    ("whole-span run_cons_rate=$($evHitch.WinConsRate) is below " +
     "1-$([math]::Round($evHitch.FakeOnePeriod / $evHitch.WinRunSpan, 6)) (one period over the span) " +
     "while the FED rate is $($evHitch.WinConsFed), inside tol_cons=$($evHitch.WinTolCons), " +
     "over $($evHitch.WinFedS)s of $($evHitch.WinRunSpan)s, and the exclusion is said in words")
# AND THE FED SUBSET IS NOT A BLANKET SILENCE. Three controls, because a rule
# that excluded a whole window or a whole run whose queue ever emptied would
# pass the case above while destroying the record's only positive finding - and
# a real session empties its queue during start-up and the level load.
Confirm-Case 'win: a drain that is genuinely slow is STILL named, over its fed span' `
    ($driftOff.WinDrainSaid -and -not $driftOff.WinExclSaid -and
     $driftOff.WinRunQMin -gt 0.0 -and $winBurst.WinDrainSaid -and
     $winBurst.WinRunQMin -gt 0.0 -and
     [math]::Abs($driftOff.WinFedS - $driftOff.WinRunSpan) -lt 0.01 -and
     [math]::Abs($winBurst.WinFedS - $winBurst.WinRunSpan) -lt 0.01) `
    ("slow-drain arm fed $($driftOff.WinFedS)s of $($driftOff.WinRunSpan)s, paused-drain " +
     "arm fed $($winBurst.WinFedS)s of $($winBurst.WinRunSpan)s; both name the drain side")
Confirm-Case 'win: and the stalled arm still counts its drain windows in n_drain' `
    ($evHitch.WinDrain -eq 0 -and $winBurst.WinDrain -ge 1 -and
     -not $evSteady.WinExclSaid) `
    ("stall arm n_drain=$($evHitch.WinDrain), pause arm n_drain=$($winBurst.WinDrain), " +
     "steady arm excluded nothing")
# THE EXCLUSION IS LOCAL TO THE INTERVALS THAT RAN DRY, which is what keeps a
# single empty moment from costing the whole run its attribution: the stalled
# arm loses only about the stall itself out of 400 s and still measures the rest.
Confirm-Case 'win: a dry spell costs only its own seconds, not the run' `
    ($evHitch.WinRunSpan - $evHitch.WinFedS -lt 5.0 -and
     $evHitch.WinRunSpan - $evHitch.WinFedS -gt 0.0 -and
     $evHitch.WinFedS -gt 0.9 * $evHitch.WinRunSpan) `
    ("excluded $([math]::Round($evHitch.WinRunSpan - $evHitch.WinFedS,3))s of " +
     "$($evHitch.WinRunSpan)s, so the drain side is still measured over " +
     "$($evHitch.WinFedS)s")
# THE TOLERANCE FOLLOWS THE FRAGMENTATION, which is what makes the documented
# one-period figure true rather than optimistic: the phase error telescopes away
# inside a contiguous fed stretch and not across one, so an ordinary arm must be
# a SINGLE stretch carrying exactly one period over its fed span, while the
# stalled arm is several and is honestly less resolving. Measured the other way
# round first: with a single period assumed over a fragmented fed span the
# stalled arm's window read `both`.
$wnOnePeriod = $evSteady.WinTolCons * $evSteady.WinFedS
Confirm-Case 'win: an ordinary arm is ONE fed stretch, so it keeps the one-period tolerance' `
    ($evSteady.WinFedRuns -eq 1 -and $driftOff.WinFedRuns -eq 1 -and
     $winBurst.WinFedRuns -eq 1 -and $winPDrift.WinFedRuns -eq 1 -and
     $wnOnePeriod -gt 0.04 -and $wnOnePeriod -lt 0.05) `
    ("fed_runs steady=$($evSteady.WinFedRuns) drift=$($driftOff.WinFedRuns) " +
     "burst=$($winBurst.WinFedRuns) pdrift=$($winPDrift.WinFedRuns); one period = " +
     "$([math]::Round($wnOnePeriod,4))s")
Confirm-Case 'win: and a stalled arm is several, so its tolerance widens with it' `
    ($evHitch.WinFedRuns -gt 1 -and
     $evHitch.WinTolCons -gt $evSteady.WinTolCons) `
    ("stall arm fed_runs=$($evHitch.WinFedRuns) tol_cons=$($evHitch.WinTolCons) " +
     "against the steady arm's 1 and $($evSteady.WinTolCons)")
# THE DISCRIMINATOR INSIDE THE DRAIN SIDE: a drain that STOPPED against one that
# is uniformly slow. Both are `drain`; only nodrain_max tells them apart, and
# the reference it is read against is on the line.
Confirm-Case 'win: a stopped drain and a slow drain are told apart by nodrain_max' `
    ($winBurst.WinNdMax -ge 20 -and $winBurst.WinNdS -gt 0.5 -and
     $driftOff.WinNdMax -le 4 -and $driftOn.WinNdMax -le 4) `
    ("paused drain nodrain_max=$($winBurst.WinNdMax) over $($winBurst.WinNdS)s; " +
     "slow drain nodrain_max=$($driftOff.WinNdMax) (off) / $($driftOn.WinNdMax) (on)")
# AND THE PRODUCER-SIDE ARMS DO NOT LOOK LIKE A STOPPED DRAIN, which is what
# keeps nodrain_max from being a number that is always large.
Confirm-Case 'win: a producer-side fault leaves nodrain_max near the sawtooth' `
    ($winPDrift.WinNdMax -le 4 -and $evSteady.WinNdMax -le 4) `
    ("fast producer nodrain_max=$($winPDrift.WinNdMax), steady=$($evSteady.WinNdMax), " +
     "sawtooth reference nodrain_exp=2")
# THE CAP IS ON THE RUN, not on a rate: a long arm with the cap at 2 prints two
# lines, counts the rest, and keeps measuring the whole run.
$winCapped = Invoke-Case -Name 'win-capped' -Mode 'drift' -ExtraArgs @('330', '1200') `
    -Env @{ 'SL_AUDIO_RATE' = '1'; 'SL_AUDIO_WIN_MAX' = '2' }
Confirm-Case 'win: the cap bounds the LINES and not the measurement' `
    ($winCapped.Exit -eq 0 -and $winCapped.WinLines.Count -eq 2 -and
     $winCapped.WinEmitted -eq 2 -and $winCapped.WinSupp -ge 100 -and
     $winCapped.WinWindows -eq $winCapped.WinEmitted + $winCapped.WinSupp -and
     $winCapped.WinDrainSaid) `
    ("lines=$($winCapped.WinLines.Count) emitted=$($winCapped.WinEmitted) " +
     "suppressed=$($winCapped.WinSupp) of windows=$($winCapped.WinWindows), " +
     "run still attributed")
# OFF IS OFF, and its zeros say in words that they are an absence of measurement
# - the check that would have caught a 0 that meant "nothing measured". The
# excursion record must still be running, which is what makes the two emitters
# independent rather than one switch with two names.
$winOff = Invoke-Case -Name 'win-off' -Mode 'hitch' -ExtraArgs @("$hitchMs", '400') `
    -Env @{ 'SL_AUDIO_RATE' = '1'; 'SL_AUDIO_WIN' = '0' }
Confirm-Case 'CONTROL SL_AUDIO_WIN=0: nothing is sampled and nothing is printed' `
    ($winOff.Exit -eq 0 -and $winOff.WinOn -eq 0 -and $winOff.WinLines.Count -eq 0 -and
     $winOff.WinObserved -eq 0 -and $winOff.WinBytes -eq 0 -and
     $winOff.WinNothingSaid -and -not $winOff.WinDrainSaid -and
     -not $winOff.WinProdSaid) `
    ("on=$($winOff.WinOn) observed=$($winOff.WinObserved) bytes=$($winOff.WinBytes), " +
     "said in words")
Confirm-Case 'CONTROL SL_AUDIO_WIN=0: the excursion record is UNAFFECTED' `
    ($winOff.EvOn -eq 1 -and $winOff.EvEpisodes -ge 1 -and $winOff.EvObserved -gt 10000) `
    "ev on=$($winOff.EvOn) episodes=$($winOff.EvEpisodes) observed=$($winOff.EvObserved)"
Confirm-Case 'CONTROL SL_AUDIO_EV=0: the per-window record is UNAFFECTED' `
    ($evOff.WinOn -eq 1 -and $evOff.WinWindows -ge 39 -and $evOff.WinObserved -gt 10000) `
    "win on=$($evOff.WinOn) windows=$($evOff.WinWindows) observed=$($evOff.WinObserved)"
Confirm-Case 'win: and a watched run does NOT carry the unmeasured warning' `
    (-not $evSteady.WinNothingSaid -and $evSteady.WinObserved -gt 10000) `
    "observed=$($evSteady.WinObserved)"
# THE FIXTURE AND THE PRODUCT AGREE, read from the production accessors rather
# than from the fixture's own bookkeeping: one without the other is a fixture
# measuring a transport that is not the one under test.
Confirm-Case 'win: the fixture and the emitter report one run' `
    ($winPDrift.FakeWinWindows -eq $winPDrift.WinWindows -and
     $winPDrift.FakeWinProducer -eq $winPDrift.WinProducer -and
     $winPDrift.FakeWinDrain -eq $winPDrift.WinDrain -and
     [math]::Abs($winPDrift.FakeWinProdRate - $winPDrift.WinProdRate) -lt 0.000002 -and
     [math]::Abs($winPDrift.FakeWinConsRate - $winPDrift.WinConsFed) -lt 0.000002) `
    ("windows $($winPDrift.FakeWinWindows)/$($winPDrift.WinWindows), " +
     "prod_rate $($winPDrift.FakeWinProdRate)/$($winPDrift.WinProdRate), " +
     "cons_fed_rate $($winPDrift.FakeWinConsRate)/$($winPDrift.WinConsFed)")

# (The proof that none of this reached the PCM is asserted on bytes in the
# PARITY section at the end of this file, where Get-Sha is defined.)

# PARITY. Every case submitted the same bytes for its mode, and no host-side
# policy may change the dump: it is written before the device path, and it is
# what an audio parity comparison reads.
function Get-Sha {
    param([string]$Path)
    (Get-FileHash -Algorithm SHA256 -LiteralPath $Path).Hash
}
$hSilent = Get-Sha $silent.Dump
$hSilentOff = Get-Sha $silentOff.Dump
$hLoud = Get-Sha $loud.Dump
$hCapped = Get-Sha $capped.Dump
Confirm-Case 'dump unchanged by the bound (silent on vs off)' ($hSilent -eq $hSilentOff) $hSilent.Substring(0, 16)
Confirm-Case 'dump unchanged by the cap (loud capped vs not)' ($hLoud -eq $hCapped) $hLoud.Substring(0, 16)
Confirm-Case 'dump holds every submitted byte' `
    ((Get-Item -LiteralPath $loud.Dump).Length -eq $submitted) `
    "$((Get-Item -LiteralPath $loud.Dump).Length) of $submitted"
# AND THE MASTER VOLUME CHANGES NOTHING THE RECORDER SEES, which is the
# property that keeps recorded and replayed audio bytes independent of it: the
# dump is written before the gain, so all five percents must hash the same.
$hMaster = @{}
foreach ($c in $masterCases) { $hMaster[$c.Name] = Get-Sha $c.Dump }
$masterHashes = @($hMaster.Values | Sort-Object -Unique)
Confirm-Case 'dump unchanged by the master volume (0, 5, 25, 50, 100%)' `
    ($masterHashes.Count -eq 1 -and $masterHashes[0] -eq $hLoud) `
    "$($masterHashes.Count) distinct hash(es), $($masterHashes[0].Substring(0,16))"
Confirm-Case 'dump at master=0% still holds every submitted byte' `
    ((Get-Item -LiteralPath $m0.Dump).Length -eq $submitted) `
    "$((Get-Item -LiteralPath $m0.Dump).Length) of $submitted"

# AND THE RATE CORRECTION CHANGES NOTHING THE RECORDER SEES EITHER. This is the
# load-bearing parity property of the whole change: the correction alters the
# NUMBER of samples handed to the device, so if the recorder could see it, every
# audio parity comparison and every replay would move with the host's clock. It
# cannot, because the tap is upstream of this stage - and that is asserted on
# bytes rather than argued from the call order. The same mode submits the same
# bytes, so the hash must match the uncorrected run of that mode exactly.
$hRateOn = Get-Sha $rateOn[0].Dump
$hRateUnity = Get-Sha $rateUnity[0].Dump
$hRateDefault = Get-Sha $rateDefault.Dump
$hMaster100 = Get-Sha $m100.Dump
Confirm-Case 'dump byte-identical with the correction ON and OFF' `
    ($hRateOn -eq $hMaster100) `
    "on=$($hRateOn.Substring(0,16)) off=$($hMaster100.Substring(0,16))"
Confirm-Case 'dump byte-identical with the correction pinned at unity' `
    ($hRateUnity -eq $hMaster100) "$($hRateUnity.Substring(0,16))"
Confirm-Case 'dump byte-identical with the correction at its shipped default' `
    ($hRateDefault -eq $hMaster100) "$($hRateDefault.Substring(0,16))"
# AND THE START-UP HOLD CHANGES NOTHING THE RECORDER SEES. The hold inserts no
# samples - it delays the device's start and nothing else - and the recorder tap
# is upstream of the host stage in any case. Both halves of that are asserted on
# bytes here: the three start-up runs submit the identical block sequence (the
# model's clock advances whether the device is pulling or not, exactly as
# production's own clock does), so all three dumps must hash the same.
$hStartOn = Get-Sha $startOn.Dump
$hStartOff = Get-Sha $startOff.Dump
$hStartRateOff = Get-Sha $startRateOff.Dump
Confirm-Case 'dump byte-identical with the start-up hold on, disabled and inert' `
    ($hStartOn -eq $hStartOff -and $hStartOn -eq $hStartRateOff) `
    "on=$($hStartOn.Substring(0,16)) off=$($hStartOff.Substring(0,16)) inert=$($hStartRateOff.Substring(0,16))"
# AND THE EXCURSION RECORD CANNOT REACH THE PCM EITHER. It reads counters and
# prints, so it has no path to a sample buffer - and that is asserted on bytes
# rather than argued from the call order, exactly as the three properties above
# are. The hitch arm with the record on, with it capped to two lines, and with
# it switched off entirely submits the identical block sequence, so all three
# dumps must hash the same.
$hEvHitch = Get-Sha $evHitch.Dump
$hEvCapped = Get-Sha $evCapped.Dump
$hEvOff = Get-Sha $evOff.Dump
Confirm-Case 'dump byte-identical with the excursion record on, capped and off' `
    ($hEvHitch -eq $hEvCapped -and $hEvHitch -eq $hEvOff) `
    "on=$($hEvHitch.Substring(0,16)) capped=$($hEvCapped.Substring(0,16)) off=$($hEvOff.Substring(0,16))"
# AND THE POST-GAP HOLD CHANGES NOTHING THE RECORDER SEES. Same argument as the
# start-up hold's, and it is the load-bearing property of that mechanism: it
# pauses the device and inserts, drops and reorders nothing, so the identical
# 510 ms-stall arm with it off and on must hash the same. The model's clock
# advances whether the device is pulling or not, exactly as production's does,
# so the block sequence is identical by construction.
$hHoldOff = Get-Sha $holdOff.Dump
$hHoldOn = Get-Sha $holdOn.Dump
Confirm-Case 'dump byte-identical with the post-gap hold off and on' `
    ($hHoldOff -eq $hHoldOn) `
    "off=$($hHoldOff.Substring(0,16)) on=$($hHoldOn.Substring(0,16))"
Confirm-Case 'dump with the post-gap hold on holds every byte the off run submitted' `
    ((Get-Item -LiteralPath $holdOn.Dump).Length -eq
     (Get-Item -LiteralPath $holdOff.Dump).Length -and
     (Get-Item -LiteralPath $holdOn.Dump).Length -gt 0) `
    ("$((Get-Item -LiteralPath $holdOn.Dump).Length) of " +
     "$((Get-Item -LiteralPath $holdOff.Dump).Length)")
Confirm-Case 'dump byte-identical with the per-window record on and off' `
    ((Get-Sha $evHitch.Dump) -eq (Get-Sha $winOff.Dump) -and
     (Get-Item -LiteralPath $winOff.Dump).Length -gt 0) `
    ("on=$((Get-Sha $evHitch.Dump).Substring(0,16)) " +
     "off=$((Get-Sha $winOff.Dump).Substring(0,16)), " +
     "$((Get-Item -LiteralPath $winOff.Dump).Length) B")
Confirm-Case 'dump with the correction on still holds every submitted byte' `
    ((Get-Item -LiteralPath $rateOn[0].Dump).Length -eq
     (Get-Item -LiteralPath $m100.Dump).Length) `
    ("$((Get-Item -LiteralPath $rateOn[0].Dump).Length) of " +
     "$((Get-Item -LiteralPath $m100.Dump).Length)")

# THE DOCUMENTED LINE WIDTH, measured on every AUDIOEV and AUDIOEVSUM line
# EVERY arm of this run wrote, rather than assumed: the ~129 KiB whole-run
# worst case stated in sl_audio.h is the episode cap times this number, so if a
# field is widened past it that stated bound silently stops holding.
#
# This sweep is last, and it reads the arms' captured stderr off disk instead of
# a hand-listed set of cases, because the record is ON BY DEFAULT: the widest
# line in the run comes from the uncorrected drift arm, whose queue climbs until
# every q_* and ppm_* field is at full width and whose summary carries
# six-figure trigger totals - not from any of the ev-* cases. A hand-listed set
# measured 453 B and missed it. Measured 2026-12-11 over 46 arms, the same on
# both architectures: 416 episode lines, widest 430 B; 41 summary lines, widest
# 457 B. The floors below are what make a sweep that found nothing fail.
$evWidest = 0
$evWidestLine = ''
$evLineCount = 0
$evArmCount = 0
foreach ($armDir in @(Get-ChildItem -LiteralPath $scratch -Directory -ErrorAction SilentlyContinue)) {
    $armErr = Join-Path $armDir.FullName 'err.txt'
    if (-not (Test-Path -LiteralPath $armErr)) { continue }
    $evArmCount++
    foreach ($line in [IO.File]::ReadAllLines($armErr)) {
        # AUDIODRAIN and HOSTGAPHOLD are swept with them: both are one line per
        # run rather than per episode, so they move the worst case by two lines
        # and not by the cap - but a field widened on either of them would
        # otherwise escape the only width check in this file.
        if ($line -match '^(AUDIOEV(SUM)?|AUDIODRAIN|HOSTGAPHOLD) ') {
            $evLineCount++
            if ($line.Length -gt $evWidest) {
                $evWidest = $line.Length
                $evWidestLine = $line
            }
        }
    }
}
Confirm-Case 'ev: every emitted line is inside the documented 512-byte budget' `
    ($evArmCount -ge 40 -and $evLineCount -ge 300 -and
     $evWidest -gt 0 -and $evWidest -lt 512) `
    ("$evLineCount line(s) over $evArmCount arm(s), widest $evWidest B " +
     "($(if ($evWidestLine) { ($evWidestLine -split ' ')[0] } else { 'none' })); " +
     "worst case $(512 * 259) B at the default cap")

# THE SAME SWEEP FOR THE PER-WINDOW RECORD, and a SEPARATE budget because it has
# a separate cap: 256 windows plus one summary at 640 B is the ~161 KiB whole-run
# worst case stated in sl_audio.h, and that bound stops holding silently if a
# field is widened past it. Swept over every arm's captured stderr for the reason
# the sweep above is: the record is on by default, so the widest line in the run
# comes from whichever arm drove every q_*, ppm_* and rate field to full width,
# which is not any of the win-* cases. The floors are what make a sweep that
# found nothing fail rather than pass.
$wnWidest = 0
$wnWidestLine = ''
$wnLineCount = 0
$wnSumCount = 0
$wnArmCount = 0
foreach ($armDir in @(Get-ChildItem -LiteralPath $scratch -Directory -ErrorAction SilentlyContinue)) {
    $armErr = Join-Path $armDir.FullName 'err.txt'
    if (-not (Test-Path -LiteralPath $armErr)) { continue }
    $wnArmCount++
    foreach ($line in [IO.File]::ReadAllLines($armErr)) {
        if ($line -match '^AUDIOWIN ') {
            $wnLineCount++
            if ($line.Length -gt $wnWidest) { $wnWidest = $line.Length; $wnWidestLine = $line }
        }
        elseif ($line -match '^AUDIOWINSUM ') {
            $wnSumCount++
            if ($line.Length -gt $wnWidest) { $wnWidest = $line.Length; $wnWidestLine = $line }
        }
    }
}
Confirm-Case 'win: every emitted line is inside the documented 640-byte budget' `
    ($wnArmCount -ge 40 -and $wnLineCount -ge 300 -and $wnSumCount -ge 40 -and
     $wnWidest -gt 0 -and $wnWidest -lt 640) `
    ("$wnLineCount window line(s) and $wnSumCount summary line(s) over " +
     "$wnArmCount arm(s), widest $wnWidest B " +
     "($(if ($wnWidestLine) { ($wnWidestLine -split ' ')[0] } else { 'none' })); " +
     "worst case $(640 * 257) B at the default cap")

Write-Host ''
if ($fails -gt 0) {
    Write-Host "FIXTURE FAILED: $fails of $checks check(s) failed. Scratch kept at $scratch"
    exit 1
}
Write-Host "fixture passed: $checks check(s). Scratch at $scratch"
exit 0
