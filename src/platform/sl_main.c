#define _GNU_SOURCE
/**
 * sl_main.c - native entry, and the crash/hang diagnostic system.
 *
 * WHY THIS IS SELF-SUFFICIENT. The obvious answer to "capture crashes" is core
 * dumps, and on this box it does not work: core_pattern pipes to WSL's own
 * handler, nothing lands in /var/lib/systemd/coredump or /var/crash, and
 * changing it needs root. Measured, not assumed. So the process has to report
 * on itself.
 *
 * THREE FAILURE MODES, and the reason each is covered:
 *
 *   CRASH   SIGSEGV. Handled below. Was previously _exit(5), which threw the
 *           evidence away - that is why no core ever appeared.
 *   HANG    The one that actually bit. The game's own allocator spins on
 *           `while (1);` when a pool is exhausted (memp.c), so a hang is a
 *           NORMAL failure here, not an exotic one. A wall-clock deadline
 *           cannot tell a hang from a long session, so the watchdog watches
 *           FRAME PROGRESS instead and only fires when the pump has stalled.
 *   SCRIBBLE  Memory corruption far from its symptom. Not signals at all -
 *           that is the SL_ASAN build (sl_asan.h).
 *
 * THE PTRACE LINE IS THE IMPORTANT ONE. With ptrace_scope=1 - the default here
 * - only a parent may attach, so a hung game window cannot be inspected after
 * the fact by anyone. PR_SET_PTRACER_ANY lifts that for this process, so
 * `gdb -p <pid>` works on a stuck window from any shell. One syscall at
 * startup, zero cost, and it is the difference between diagnosing a hang and
 * being told "the window is still open" with nothing to show for it.
 *
 * Env:
 *   SL_HANG_SECONDS=n  stalled frames before the watchdog fires (default 30,
 *                      0 disables). "Stalled" means sl_frame did not move.
 *   SL_CRASH_LOG=path  where the report is written (default
 *                      /tmp/sightline-crash-<pid>.txt). stderr always gets it
 *                      too, but stderr is easily lost to a closed terminal.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <signal.h>
#include <unistd.h>
#ifdef _WIN32
/* No ucontext and no prctl on Win32. The fault/stall reporters below are
 * rebuilt on the Windows equivalents (a vectored exception handler and a
 * watchdog thread) rather than stubbed out - they are the project's primary
 * diagnostic surface and a silent one would be worse than none. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbghelp.h>
/* SDL_MAIN_HANDLED: this file keeps its own main(). See the block at the
 * top of main() for why, and for the SDL_SetMainReady() that goes with it. */
#define SDL_MAIN_HANDLED 1
#include <SDL.h>
#else
#include <ucontext.h>
#include <sys/prctl.h>
#endif
#include <fcntl.h>
#include <string.h>
#include <errno.h>
#include <sys/stat.h>
#include <dirent.h>
#include <time.h>
#ifdef _WIN32
#include <direct.h>
#include <wchar.h>
/* Thin spellings for the handful of POSIX calls the run-capture path uses.
 * Each is a genuine equivalent, not a stub, except symlink() - Windows needs
 * a privilege for that, and the call site already treats failure as fine
 * ("a plain dir listing still finds it"). */
#define mkdir(p, m)        _mkdir(p)
#define localtime_r(t, tm) (*(tm) = *localtime(t), (tm))
#define symlink(tgt, lnk)  (-1)
#define setenv(k, v, ow)   _putenv_s((k), (v))
#endif
typedef unsigned char u8;

/* Frames completed, from the shim's pump - via an accessor, NOT an extern on
 * the counter itself: sl_frame is static there, and an extern of that name
 * binds to an unrelated function symbol without a murmur from the linker. */
extern unsigned sl_frames_completed(void);

void sl_shim_configure(void);
int  sl_ucode_tables_derive(void);
int  sl_gfx_init(void);
void sl_gfx_begin_frame(void);
void mainproc(void *args);

static void sl_dump_pc_chain(unsigned long ip, unsigned long bp)
{
    int i;
    fprintf(stderr, "  pc 0x%lx\n", ip);
    /* -O0 keeps frame pointers: [ebp]=saved ebp, [ebp+4]=return address */
    for (i = 0; i < 10 && bp > 0x1000 && bp < 0xffffe000ul; i++) {
        unsigned long *f = (unsigned long *) bp;
        fprintf(stderr, "  ra 0x%lx\n", f[1]);
        if (f[0] <= bp) break;
        bp = f[0];
    }
}

int sl_pager_fault(unsigned long addr);
void sl_pager_init(void);

/* SL_EARLY_FAULT_DIAG: the opt-in early first-chance observer, which covers the
 * interval between sl_crash_open below and the product handler's registration -
 * an interval no handler of this program's reaches today. Its whole surface
 * here is two calls and the emit definition beside sl_say; every decision, every
 * line of its text and every Win32 call it makes live in
 * src/platform/sl_early_fault.c. */
#include "sl_early_fault.h"

/* Async-signal-safe enough: write(2) only, no allocation, no stdio locks. The
 * report goes to a FILE as well as stderr because a crash in a windowed
 * session usually takes the terminal's scrollback with it. */
static int  g_crash_fd = -1;
#ifdef _WIN64
static HANDLE g_crash_win_log = INVALID_HANDLE_VALUE;
static wchar_t g_player_crash_report[768];
#endif

/* ---- run capture ---------------------------------------------------------
 *
 * Every launch gets its own directory holding the input stream, the stderr log
 * and the crash report, with no flag to remember.
 *
 * This is the SL_HANG_SECONDS lesson again, three lines down in main(): a
 * facility that must be switched on is never on when it is wanted. The
 * requirement is exactly this - the playthrough always on disk, the log out of
 * the way but kept for diagnosis. So stderr LEAVES the terminal (one line on
 * stdout says where it went) and the recording is automatic.
 *
 * Replays are not re-recorded: SL_INPUT in means a copy of its own input out,
 * which would bury the human-played runs in the rotation.
 *
 *   SL_RUN=0        disable entirely
 *   SL_RUN_DIR=...  where runs live (default $HOME/.sightline/runs)
 *   SL_RUN_KEEP=n   how many to keep (default 5)
 */
static char g_run_dir[512];
/* The stream this run is RECORDING, whether it named itself or took the run
 * directory's default. Every sidecar is named from this, so that a stream and
 * the things it cannot be replayed without stay together wherever it is
 * written. Empty when the run records nothing (a replay). */
static char g_rec_stream[560];

/* Keep the small starting files that can change during play. A later copy of
 * player-data/eeprom.bin is the END state, not the state a replay booted with.
 * These stay inside the private, rotating run directory. */
static void sl_run_copy_start_file(const char *source, const char *name,
                                   size_t limit)
{
    char path[600];
    unsigned char block[4096];
    FILE *in, *out;
    size_t n, total = 0;
    int ok = 1;

    if (source == NULL || *source == '\0') return;
    in = fopen(source, "rb");
    if (in == NULL) return; /* a new player has no save yet */
    snprintf(path, sizeof path, "%s/%s", g_run_dir, name);
    out = fopen(path, "wb");
    if (out == NULL) { fclose(in); return; }
    while ((n = fread(block, 1, sizeof block, in)) != 0) {
        if (n > limit - total || fwrite(block, 1, n, out) != n) {
            ok = 0;
            break;
        }
        total += n;
    }
    if (ferror(in)) ok = 0;
    if (fclose(out) != 0) ok = 0;
    fclose(in);
    if (!ok) {
        unlink(path);
        fprintf(stderr, "sightline native: could not capture starting %s\n", name);
    }
}

/* Only ever delete directories this code created - a fixed stamp shape, no
 * separators, no dots. The alternative is a recursive delete steered by
 * whatever happens to be sitting in the directory. */
static int sl_run_name_ok(const char *n)
{
    int i;
    if (n[0] != '2' || n[1] != '0') return 0;
    for (i = 0; n[i]; i++)
        if (!((n[i] >= '0' && n[i] <= '9') || n[i] == '-' ||
              (n[i] >= 'a' && n[i] <= 'z')))
            return 0;
    return i > 8;
}

static void sl_run_rotate(const char *root, int keep)
{
    char names[64][64];
    int n = 0, i, j;
    DIR *d;
    struct dirent *e;

    if (keep < 1) keep = 1;
    if ((d = opendir(root)) == NULL) return;
    while ((e = readdir(d)) != NULL && n < 64) {
        if (!sl_run_name_ok(e->d_name)) continue;
        snprintf(names[n], sizeof names[n], "%s", e->d_name);
        n++;
    }
    closedir(d);

    /* the stamp is fixed-width, so lexicographic order IS chronological */
    for (i = 0; i < n; i++)
        for (j = i + 1; j < n; j++)
            if (strcmp(names[i], names[j]) > 0) {
                char t[64];
                memcpy(t, names[i], sizeof t);
                memcpy(names[i], names[j], sizeof t);
                memcpy(names[j], t, sizeof t);
            }

    for (i = 0; i < n - keep; i++) {
        char dir[600];
        DIR *sub;
        snprintf(dir, sizeof dir, "%s/%s", root, names[i]);
        if ((sub = opendir(dir)) != NULL) {
            while ((e = readdir(sub)) != NULL) {
                char f[700];
                if (e->d_name[0] == '.') continue;
                snprintf(f, sizeof f, "%s/%s", dir, e->d_name);
                unlink(f);
            }
            closedir(sub);
        }
        rmdir(dir);
    }
}

static void sl_run_open(void)
{
    const char *off  = getenv("SL_RUN");
    const char *root = getenv("SL_RUN_DIR");
    const char *keep = getenv("SL_RUN_KEEP");
    const char *lvl  = getenv("SL_BOOT_LEVEL");
    char rootbuf[512], path[600], stamp[64];
    time_t now;
    struct tm tmv;
    FILE *f;

    if (off != NULL && *off == '0') return;

    /* ONLY A PERSON'S RUN IS CAPTURED, and it took two tries to get the test
     * right. The rotation exists to hold what cannot be recreated: a human
     * playthrough. Everything else - replays, bootsweep, probe runs, trace
     * work - is reproducible by re-running the script that produced it.
     *
     * Filtering on "is this a replay" was too narrow. It caught SL_INPUT and
     * missed bootsweep, which drives twenty levels with no SL_INPUT at all, so
     * twenty automated runs six seconds apart evicted a human playthrough
     * a second time - after the first fix, from the same rotation, for a
     * different reason.
     *
     * A terminal is the thing automation does not have. Scripts redirect their
     * streams; a person at a prompt does not. So: no tty, no capture. A replay
     * is skipped even from a terminal, since the input stream it would record
     * is a copy of the one it was handed. SL_RUN=1 overrides all of it. */
    if (off == NULL || *off != '1') {
        if (getenv("SL_INPUT") != NULL) return;
        if (!isatty(2) && !isatty(1)) return;
    }

    if (root == NULL) {
#ifdef _WIN32
        const char *home = getenv("USERPROFILE");
        if (home == NULL) home = getenv("HOME");
        if (home == NULL) home = ".";
#else
        const char *home = getenv("HOME");
        if (home == NULL) home = "/tmp";
#endif
        snprintf(path, sizeof path, "%s/.sightline", home);
        mkdir(path, 0755);
        snprintf(rootbuf, sizeof rootbuf, "%s/.sightline/runs", home);
        root = rootbuf;
    }
    if (mkdir(root, 0755) != 0 && errno != EEXIST) {
        fprintf(stderr, "sightline native: no run dir at %s\n", root);
        return;
    }

    now = time(NULL);
    localtime_r(&now, &tmv);
    snprintf(stamp, sizeof stamp, "%04d%02d%02d-%02d%02d%02d-lvl%s",
             tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
             tmv.tm_hour, tmv.tm_min, tmv.tm_sec, lvl != NULL ? lvl : "boot");
    snprintf(g_run_dir, sizeof g_run_dir, "%s/%s", root, stamp);
    if (mkdir(g_run_dir, 0755) != 0) { g_run_dir[0] = 0; return; }

    /* A recorded playthrough can include the pointer-free state stream.
     * Name it after the new run directory so each launch keeps its own trace. */
    if (getenv("SL_RUN_TRACE") != NULL &&
        strcmp(getenv("SL_RUN_TRACE"), "1") == 0 &&
        getenv("SL_TRACE_OUT") == NULL) {
        snprintf(path, sizeof path, "%s/state.bin", g_run_dir);
        setenv("SL_TRACE_OUT", path, 1);
    }
    if (getenv("SL_RUN_TRACE") != NULL &&
        strcmp(getenv("SL_RUN_TRACE"), "1") == 0) {
        /* Preserve what the mixer actually produced during a player's run.
         * This is raw game audio in the private run folder; it does not
         * claim to measure when the speakers played each sample. */
        if (getenv("SL_AUDIO_DUMP") == NULL) {
            snprintf(path, sizeof path, "%s/audio.s16", g_run_dir);
            setenv("SL_AUDIO_DUMP", path, 1);
        }
        if (getenv("SL_AUDIO_STATS") == NULL)
            setenv("SL_AUDIO_STATS", "1", 1);
    }

    sl_run_rotate(root, keep != NULL ? atoi(keep) : 5);

    /* A stable name for "the run that just happened", so a diagnosis never
     * depends on anyone reading a timestamp back by hand. */
    snprintf(path, sizeof path, "%s/latest", root);
    unlink(path);
    if (symlink(stamp, path) != 0) { /* a plain dir listing still finds it */ }

    /* How it was launched. Every SL_ knob that shaped the run, recorded with
     * the run - otherwise the log and the input stream describe a
     * configuration nobody wrote down. */
    snprintf(path, sizeof path, "%s/env", g_run_dir);
    if ((f = fopen(path, "w")) != NULL) {
        extern char **environ;
        char **ep;
        for (ep = environ; *ep != NULL; ep++)
            if (strncmp(*ep, "SL_", 3) == 0)
                fprintf(f, "%s\n", *ep);
        fclose(f);
    }
    sl_run_copy_start_file(getenv("SL_CONFIG"), "start-config.ini", 65536);
    sl_run_copy_start_file(getenv("SL_EEPROM_RW") != NULL
                           ? getenv("SL_EEPROM_RW") : getenv("SL_EEPROM"),
                           "start-eeprom.bin", 4096);

    if (getenv("SL_CRASH_LOG") == NULL) {
        snprintf(path, sizeof path, "%s/crash.txt", g_run_dir);
        setenv("SL_CRASH_LOG", path, 1);
    }
    /* THE SIDECARS BELONG TO THE STREAM, NOT TO THE RUN DIRECTORY.
     *
     * This block used to be entered only when SL_INPUT_RECORD was UNSET, so
     * everything below hung off the default `<run>/input` name. Naming the
     * stream yourself - which is the obvious thing to do when the recording is
     * meant to be kept, and exactly what the playtest recordings did -
     * silently opted out of every sidecar the stream cannot be replayed without.
     *
     * MEASURED 2026-09-08. The two Dam witnesses were recorded with an
     * explicit SL_INPUT_RECORD=tools/trace/inputs/dam-{fid,pad}.input and an
     * explicit SL_MOVE_RECORD beside it. Their `env` sidecars carry no
     * SL_VIS_RECORD line and no dam-*.vis exists, so the VI/frame
     * correspondence was never written. Replayed, both diverged where the
     * intro camera cuts - not because the input was wrong but because the
     * simulation ran at a cadence the recording never had: 1.22 VI per frame
     * recorded, 1.00 replayed headless, 1.90 replayed windowed.
     *
     * So the stream path is decided FIRST, and the three sidecars are named
     * from it whatever it is. `<stream>.vis`, `<stream>.move` and
     * `<stream>.spec` are the same names the replay side looks for beside
     * SL_INPUT, and for the default `<run>/input` they are byte-for-byte the
     * names this wrote before - `input.vis`, `input.move`, `input.spec`.
     */
    if (getenv("SL_INPUT") == NULL) {
        const char *stream = getenv("SL_INPUT_RECORD");
        if (stream == NULL) {
            snprintf(path, sizeof path, "%s/input", g_run_dir);
            setenv("SL_INPUT_RECORD", path, 1);
            stream = getenv("SL_INPUT_RECORD");
        }
        snprintf(g_rec_stream, sizeof g_rec_stream, "%s", stream);
        /* The input stream alone is NOT enough to replay a live session: it is
         * indexed by VI retraces while the sim advances per frame, so a replay
         * running at a different VI-per-frame ratio applies it out of step and
         * drifts.  Capture the correspondence beside it - see SL_VIS_RECORD in
         * sl_ultra_shim.c.  Runs recorded before 2026-08-26 have no .vis and
         * cannot be replayed faithfully; nothing reconstructs it after the
         * fact for a native session. */
        if (getenv("SL_VIS_RECORD") == NULL) {
            snprintf(path, sizeof path, "%s.vis", g_rec_stream);
            setenv("SL_VIS_RECORD", path, 1);
        }
        /* Record the exact simulation tick count as well as the VI target.
         * Inferring it from VI boundaries can differ during a level load. */
        if (getenv("SL_TICKS_RECORD") == NULL) {
            snprintf(path, sizeof path, "%s.ticks", g_rec_stream);
            setenv("SL_TICKS_RECORD", path, 1);
        }
        /* AND THE MOVEMENT SIDECAR, unconditionally, for the same reason the
         * .vis is written here rather than asked for: the person whose session
         * is worth keeping is not going to set an environment variable first.
         *
         * MEASURED 2026-09-08: without it a session played with keyboard and
         * mouse records a stream in which the stick is (0,0) on every single
         * record, because native keyboard and mouse do not drive the N64 stick
         * - they drive four channels and a look pair that nothing wrote down.
         * The two playtest Dam witnesses were both recorded that way and both
         * replay with Bond standing still. See the SL_MOVE block in
         * sl_ultra_shim.c. The name is `<stream>.move` so that
         * SL_INPUT=<stream> finds it with no second variable to remember. */
        if (getenv("SL_MOVE_RECORD") == NULL) {
            snprintf(path, sizeof path, "%s.move", g_rec_stream);
            setenv("SL_MOVE_RECORD", path, 1);
        }
        /* AND THE ACTION SIDECAR, on exactly the same argument. The four
         * movement channels say where the player walked; they say nothing
         * about a HELD action, so a session played with Sprint or crouch held
         * records a stream that replays with the action never held. The same
         * person who will not set SL_MOVE_RECORD will not set this one
         * either, so an ordinary recording has to capture it by default or it
         * will not exist when it is needed. `<stream>.act`, the name
         * SL_INPUT=<stream> looks for beside the others. See the SL_ACT block
         * in sl_ultra_shim.c. */
        if (getenv("SL_ACT_RECORD") == NULL) {
            snprintf(path, sizeof path, "%s.act", g_rec_stream);
            setenv("SL_ACT_RECORD", path, 1);
        }
        /* Menu selection also depends on the absolute pointer and its motion
         * serial. Capture it beside the pad and movement streams so the next
         * live run can replay menu navigation without guessing cursor motion. */
        if (getenv("SL_POINTER_RECORD") == NULL) {
            snprintf(path, sizeof path, "%s.pointer", g_rec_stream);
            setenv("SL_POINTER_RECORD", path, 1);
        }
        /* The weapon wheel's committed equips. They are decided from a pointer
         * position on the SDL thread and accepted by the game thread only
         * against the inventory of that instant, so no byte of the pad,
         * movement or pointer streams determines them: a session that used the
         * wheel replays with the hands it would have had WITHOUT it unless the
         * results themselves are written down. Named `<stream>.wheel` so that
         * SL_INPUT=<stream> finds it with no second variable to remember, and
         * written unconditionally for the same reason .vis and .move are: the
         * person whose session is worth keeping is not going to set an
         * environment variable first. The file is opened on the first action,
         * so a session that never used the wheel leaves no sidecar at all -
         * which is exactly the "absent means no wheel actions" rule the
         * replay side reads it by. */
        if (getenv("SL_WHEEL_LOG_RECORD") == NULL) {
            snprintf(path, sizeof path, "%s.wheel", g_rec_stream);
            setenv("SL_WHEEL_LOG_RECORD", path, 1);
        }
    }

    /* Say where it went on the TERMINAL, before stderr stops being one. */
    printf("sightline: this run -> %s\n", g_run_dir);
    fflush(stdout);

    /* Take stderr ONLY when it is a terminal. If it is a pipe or a file the
     * caller is already capturing it deliberately, and stealing it produces
     * an empty log with no error - which is exactly what this did to a
     * measurement pipeline on 2026-08-26, silently, for five runs. The point
     * was ever only to keep the player's terminal quiet; a script's redirect
     * is not a terminal and was never the target. */
    if (isatty(2)) {
        snprintf(path, sizeof path, "%s/log", g_run_dir);
        if (freopen(path, "w", stderr) != NULL)
            setvbuf(stderr, NULL, _IOLBF, 0);  /* a crash must not eat the tail */
    } else {
        fprintf(stderr, "sightline native: run dir %s (stderr left alone - "
                        "not a terminal)\n", g_run_dir);
    }
}

/* The RNG state this run will actually use, recorded the moment the game has
 * committed to it.
 *
 * WHY THE RUN NEEDS IT AT ALL. boss.c seeds the game RNG at boss start and
 * every draw from the level load onward - intro camera, spawn look angle, AI
 * reaction timers - hangs off that one state. A recording that carries only
 * the input stream therefore does not describe its own run: replay it against
 * a different boot seed and the same buttons produce a different game.
 *
 * It goes in the `env` sidecar rather than a new file because that sidecar
 * already IS this run's metadata - "every SL_ knob that shaped the run" - and
 * SL_RNG_SEED is exactly such a knob, just one the game picks rather than the
 * launcher. Written as an assignment so the file stays literally what it
 * claims to be: the environment that reproduces this run.
 *
 * APPENDED, not written by sl_run_open(), because the seed does not exist yet
 * at launch. sl_run_open() runs from main() before mainproc(); boss.c chooses
 * the seed well after that.
 *
 * A run with no run directory - a replay, or anything without a terminal, see
 * sl_run_open() - has nowhere to append, and that is correct: such a run is
 * reproducible from the script that started it. The state is printed to stderr
 * in every case regardless, so it is never unrecoverable.
 *
 * COMPATIBILITY: a run directory recorded before this existed has no
 * SL_RNG_SEED line. Nothing reconstructs it after the fact - the state is not
 * derivable from the frame count or the input stream - so such a recording
 * replays on the default boot seed, which is what it was recorded on. See
 * sl_rng_seed_override() in sl_ultra_shim.c, which is where that promise is
 * kept.
 */
void sl_run_note_rng_seed(unsigned long long state)
{
    char path[600];
    const char *lvl, *diff;
    FILE *f;

    if (g_run_dir[0] == 0) return;
    snprintf(path, sizeof path, "%s/env", g_run_dir);
    if ((f = fopen(path, "a")) != NULL) {
        fprintf(f, "SL_RNG_SEED=%016llx\n", state);
        fclose(f);
    }

    /* AND BESIDE THE STREAM ITSELF, in the .spec convention this repository
     * already uses for recordings (tools/trace/inputs/*.spec).
     *
     * A stream is NOT replayable without the RNG state it was recorded under:
     * boss.c seeds the game RNG at boss start and every draw from the level
     * load onward hangs off it - the intro camera pick, the spawn look angle,
     * AI reaction timers. Until now that state was written ONLY to the run's
     * `env` file, so a stream copied out of a run directory and committed
     * arrived without it and replayed under the deterministic boot default
     * instead. That artefact LOOKS reproducible and is not, which is the
     * expensive shape: it replays cleanly, it just replays a different run.
     *
     * MEASURED 2026-09-08: the three Dam recordings each carried a DIFFERENT
     * state - 000000007a91b2e1, 00000000527d4edd, 0000000000000004 - visible
     * nowhere but their own run directories. Writing it here means the stream
     * and the one number it cannot be replayed without travel together by
     * default, with nothing for anyone to remember.
     *
     * SEED= is an ADDITION to the existing key=value line, alongside LEVEL and
     * DIFFICULTY so the sidecar says what it is. Nothing reads these files
     * positionally, so every existing .spec stays valid and this one is a
     * superset of them. */
    /* BESIDE THE STREAM, not beside the run directory. Same defect as the .vis
     * and for the same reason: a stream that names itself
     * (SL_INPUT_RECORD=tools/trace/inputs/dam-fid.input) used to leave its
     * SEED= behind in a run directory nobody copies, so the two Dam witnesses
     * arrived in the tree with no .spec at all and replayed on the boot
     * default. For the run directory's own default stream `<run>/input` this
     * writes `<run>/input.spec` - the identical path it always did.
     *
     * A TRAILING `.input` IS STRIPPED, and that is not cosmetic. This
     * repository's .spec convention is `<base>.spec` beside `<base>.input`,
     * and tools/trace/rebuild_roms.py globs `*.spec` and takes the recording's
     * NAME from the file's stem (:81,:90). Writing `dam-pad.input.spec` would
     * hand it the name "dam-pad.input" and it would try to build a direct-boot
     * ROM for a level of that name. sl_rng_seed_override reads both shapes -
     * it tries `<stream>.spec` first and then strips `.input` - so the stripped
     * form is found on replay either way, and `<run>/input` does not end in
     * `.input` and so keeps the exact path it always had. */
    if (g_rec_stream[0] == 0) return;    /* records nothing: nothing to stamp */
    {
        size_t sn = strlen(g_rec_stream);
        if (sn > 6 && strcmp(g_rec_stream + sn - 6, ".input") == 0)
            snprintf(path, sizeof path, "%.*s.spec", (int) (sn - 6), g_rec_stream);
        else
            snprintf(path, sizeof path, "%s.spec", g_rec_stream);
    }
    if ((f = fopen(path, "w")) == NULL) return;
    lvl  = getenv("SL_BOOT_LEVEL");
    diff = getenv("SL_BOOT_DIFFICULTY");
    fprintf(f, "LEVEL=%s DIFFICULTY=%s SEED=%016llx\n",
            lvl != NULL ? lvl : "boot", diff != NULL ? diff : "", state);
    fclose(f);
}

/* THE EVENT LOG: what the GAME did, not what the renderer drew.
 *
 * The run log was ~13000 lines of renderer telemetry - textures, render modes,
 * matrices, triangles - and not one game event. You could not tell from a
 * recording whether the player reached the gas, died, or changed level, which
 * made every question about a playthrough depend on replaying it with probes
 * compiled in. The requirement was the obvious one: see when fog gets
 * triggered in the actual session.
 *
 * This WATCHES rather than instruments. It reads a few game globals at the
 * frame boundary and writes a line when one changes, so it needs no call sites
 * in src/game - nothing to keep in sync, nothing to guard with #ifdef __sgi,
 * and no risk to the matching build.
 *
 * g_ScaledFarFogIntensity is the gas signal: facility runs at ~5000 and the
 * tank explosion lerps it to ~1000, which is also what pulls the far clip
 * plane in. A transition in it IS the gas starting.
 *
 * Cost is one float compare and one int compare per frame. Events are stamped
 * with the record index, the same coordinate marks use, so an event and a mark
 * can be read against each other directly. */
void sl_watch_frame(unsigned record_index)
{
    extern float g_ScaledFarFogIntensity;
    extern int   g_GlobalTimer;
    extern void  sl_gfx_invalidate_texture_cache(void);
    static FILE *ev;
    static int   tried;
    static float prev_fog = -1.0f;
    static int   prev_timer = -1;
    int old_timer = prev_timer;
    char path[600];

    /* The renderer's decoded textures outlive the stage image bank. Observe
     * the same timer rollback with or without run capture so a normal game
     * session cannot reuse decoded pixels from a previous level. */
    if (g_GlobalTimer < old_timer)
        sl_gfx_invalidate_texture_cache();
    prev_timer = g_GlobalTimer;
    if (g_run_dir[0] == 0) return;
    if (!tried) {
        tried = 1;
        snprintf(path, sizeof path, "%s/events", g_run_dir);
        ev = fopen(path, "w");
        if (ev != NULL)
            fprintf(ev, "# record  event\n");
    }
    if (ev == NULL) return;

    /* the level restarting shows up as the timer going backwards */
    if (g_GlobalTimer < old_timer)
        fprintf(ev, "%8u  level-restart (timer %d -> %d)\n",
                record_index, old_timer, g_GlobalTimer);

    /* The environment COLOUR is what the ROM was measured lerping: Facility
     * runs at (16,32,16) and the gas walks it toward the alt row's (64,128,64)
     * over thousands of frames. bgfog.c feeds these three bytes straight to
     * gDPSetFogColor, so this is the fog colour itself. Logging it makes our
     * run directly comparable with romprobe's dump of the same symbol. */
    {
        extern u8 g_CurrentEnvironment[];
        static int pr = -1, pg = -1, pb = -1;
        /* Offsets 8,9,10. The ROM dump reads 00 10 20 10 from env+8, i.e. a
         * pad byte then R,G,B - reading 9,10,11 logged G,B,pad and printed
         * "32,16,0" for what is really (16,32,16). */
        int r = g_CurrentEnvironment[8];
        int g = g_CurrentEnvironment[9];
        int b = g_CurrentEnvironment[10];
        if (r != pr || g != pg || b != pb) {
            fprintf(ev, "%8u  env-rgb %3d,%3d,%3d\n", record_index, r, g, b);
            pr = r; pg = g; pb = b;
            fflush(ev);
        }
    }

    /* The far clip plane the world is actually drawn with. The cartridge runs
     * 5000 and lerps toward 1000 during the gas (measured live with
     * tools/native/romprobe.py); our NDC depths were pinned at exactly 1.00,
     * which is what a far plane of ~300 looks like with a room deeper than
     * that. If these disagree we clip away most of the room and show backdrop
     * where the ROM shows fogged geometry. */
    {
        extern void *g_ViBackData;
        static float prev_zf = -1.0f;
        /* VideoSettings_s: 4 x 1-byte, then s16 x,y, then f32 fovy,
         * aspect, znear, zfar - so zfar sits at byte 20. */
        float zf = g_ViBackData
                 ? *(float *)((char *)g_ViBackData + 20) : -1.0f;
        if (zf != prev_zf) {
            fprintf(ev, "%8u  zfar %.1f -> %.1f\n", record_index, prev_zf, zf);
            prev_zf = zf;
            fflush(ev);
        }
    }

    if (g_ScaledFarFogIntensity != prev_fog) {
        fprintf(ev, "%8u  far-fog %.1f -> %.1f%s\n", record_index,
                prev_fog, g_ScaledFarFogIntensity,
                (prev_fog > 2000.0f && g_ScaledFarFogIntensity < 2000.0f)
                    ? "   <-- GAS" : "");
        prev_fog = g_ScaledFarFogIntensity;
        fflush(ev);
    }
}

/* A MARK is the player pointing at something.
 *
 * Diagnosis kept stalling on "which moment?" - two five-minute recordings
 * reached neither the tanks nor a room anyone could identify, and the science
 * lab's room index was still unknown after three rounds of measurement. The
 * person playing knows exactly when they see it; they just had no way to say
 * so. F9 writes the read index they saw it at, next to the recording, and the
 * replay can go straight there.
 *
 * The read index is the right coordinate because it is what replay is indexed
 * by - not wall time, not a frame counter that direct boot and replay disagree
 * about. Marks only exist for captured runs, which are the human ones. */
/* SIGUSR1 marks as well as F9 does.
 *
 * Two reasons, and the second is why it exists at all. It lets a replay be
 * marked from outside with `kill -USR1`, which F9 cannot do. And it makes the
 * mark path testable with no X server, no window manager and no focus - the
 * first attempt to verify F9 under xvfb failed with BadWindow because there is
 * no window manager to give the window keyboard focus, which proved nothing
 * about the feature and everything about the harness.
 *
 * A handler may not call fopen or fprintf, so it only raises a flag; the pad
 * read path takes it on the next controller read and does the writing. */
static volatile sig_atomic_t g_mark_pending;

static void sl_on_mark_signal(int sig)
{
    (void) sig;
    g_mark_pending = 1;
}

int sl_mark_pending_take(void)
{
    if (!g_mark_pending) return 0;
    g_mark_pending = 0;
    return 1;
}

void sl_run_mark(unsigned read_index)
{
    static unsigned n;
    char path[600];
    FILE *f;

    if (g_run_dir[0] == 0) return;        /* not a captured run */
    snprintf(path, sizeof path, "%s/marks", g_run_dir);
    if ((f = fopen(path, "a")) == NULL) return;
    n++;
    fprintf(f, "mark %u read %u\n", n, read_index);
    fclose(f);
    printf("sightline: mark %u recorded at read %u\n", n, read_index);
    fflush(stdout);
}

/* ---- LIVE BUG MARK (F8) -------------------------------------------------
 *
 * F9 already records "seen at read index N" - one integer, next to the
 * recording, so a replay can jump there. That was built on the assumption
 * that the replay would then reproduce what was seen live. It does not: the
 * measured divergence between a native recording and its replay reaches 202
 * world units by sample 4201 and 26464 at worst, so a mark that only names a
 * MOMENT points into a run that never happened.
 *
 * F8 therefore captures the moment itself, in the run that is happening, and
 * needs no replay to be readable:
 *
 *   <run>/mark-NNN.txt   camera, rooms, projection, and the draws that
 *                        projected onto the centre of the screen
 *   <run>/mark-NNN.bmp   the framebuffer of THAT SAME FRAME
 *
 * The frame correspondence is structural rather than hoped for: the renderer
 * arms its capture at the top of one display list (sl_gfx_frame_dl) and this
 * is called from the backend's end_frame BEFORE SDL_GL_SwapWindow, so the
 * back buffer being read is the one the walk just filled.
 *
 * BMP rather than PPM. The existing SL_SHOT path writes PPM, which nothing on
 * Windows opens by double-clicking; a capture nobody can open is a
 * capture that does not get looked at. BMP is bottom-up 24-bit BGR, which is
 * exactly what glReadPixels hands back with the rows already in the right
 * order - so it costs one channel swap and no dependency.
 *
 * NUMBERED, NOT TIMESTAMPED, and the number is allocated here so the .txt and
 * the .bmp cannot drift apart. The F9 `marks` file keeps its own numbering and
 * is untouched.
 */
static unsigned g_mark_full_n;

const char *sl_run_dir(void);
const char *sl_run_dir(void)
{
    return g_run_dir[0] != 0 ? g_run_dir : NULL;
}

/* Called from the graphics backend at the frame boundary. Does nothing at all
 * unless a capture is waiting, so both call sites can invoke it blind. */
void sl_run_mark_full(int (*shoot)(const char *path),
                      int (*probe)(char *out, int n));
void sl_run_mark_full(int (*shoot)(const char *path),
                      int (*probe)(char *out, int n))
{
    extern int  sl_mark_ready(void);
    extern void sl_mark_consume(void);
    extern int  sl_mark_render(char *out, int n,
                               int (*resolve)(unsigned addr, int *kind));
    extern int  sl_mark_game_render(char *out, int n);
    extern int  sl_mark_room_of_dl(unsigned addr, int *kindout);
    extern int  sl_mark_subs_render(char *out, int n,
                                    int (*resolve)(unsigned addr, int *kind));
    static char buf[640 * 1024];
    char txt[600], img[600];
    unsigned num;
    int at = 0, shot = 0, k;
    FILE *f;

    extern void sl_mark_point_fill(unsigned mark_number, unsigned pumped,
                                   unsigned vi);
    extern int  sl_markpt_write(const char *path);
    extern void sl_markpt_release(void);
    extern int  sl_markpt_report(char *out, int n, const char *path,
                                 int written);
    extern void sl_markpt_set_env(int presentation, const char *pres_name,
                                  int optimized_rendering, int aspect_id,
                                  const char *aspect_name, float aspect_value);
    char pt[600];
    int ptok = 0;

    if (!sl_mark_ready()) return;
    sl_mark_consume();

    if (g_run_dir[0] == 0) {
        /* No run directory means an automated run (see sl_run_open) - there is
         * nowhere this belongs. Say so rather than write nothing: a mark that
         * silently does not appear is indistinguishable from a key that is not
         * bound, and this repository has six recorded silent instruments. */
        fprintf(stderr, "sl_mark: F8 pressed but this run has no run directory"
                        " (not a terminal session, or SL_RUN=0) - nothing"
                        " written\n");
        /* The point-inspection catalog armed with the walk and holds its
         * allocation until it is written or released. Nothing is going to be
         * written on this path, so it is released here rather than left held
         * until the next mark happens to arm. */
        sl_markpt_release();
        return;
    }

    num = ++g_mark_full_n;
    snprintf(txt, sizeof txt, "%s/mark-%03u.txt", g_run_dir, num);
    snprintf(img, sizeof img, "%s/mark-%03u.bmp", g_run_dir, num);
    snprintf(pt,  sizeof pt,  "%s/mark-%03u.pt",  g_run_dir, num);

    if (shoot != NULL)
        shot = shoot(img);

    {
        extern unsigned sl_frames_completed(void);
        extern unsigned sl_record_index(void);
        k = snprintf(buf, sizeof buf,
            "sightline bug mark %u\n"
            "=====================\n"
            "\n[mark]\n"
            "mark-number         %u\n"
            "run-dir             %s\n"
            "screenshot          %s\n"
            "pumped-frame        %u   (sl_frames_completed)\n"
            "vi-retrace-index    %u   (sl_record_index - the unit F9 marks and\n"
            "                          the unit an input recording is indexed by)\n"
            "sections            [mark] [camera] [projection] [rooms]\n"
            "                    [submitted-lists] [provenance-integrity]\n"
            "                    [centre-pixel] [renderer] [candidate-draws]\n"
            "                    [point-inspection] [memp] [rzip]"
            " [load-window]\n"
            "\n",
            num, num, g_run_dir,
            shot ? img : "NONE (no window backend, or the read-back failed)",
            sl_frames_completed(), sl_record_index());
        at = (k > 0) ? k : 0;
    }

    /* [camera] [projection] [rooms] - the simulation's half. */
    at += sl_mark_game_render(buf + at, (int) sizeof buf - at);

    /* ...and the SUBMISSION PROVENANCE only the RENDERER can supply, resolved
     * against the game's rooms here.
     *
     * THE JOIN. The renderer names lists and does not know what a room is; the
     * game names rooms and cannot see which list was submitted. Resolving here
     * keeps both halves honest about what they know, and an unresolved list is
     * printed as unresolved rather than guessed at.
     *
     * The table used to be assembled in this function out of six scalar
     * accessors, and it described only the submissions the FRAME LIST made -
     * so it stopped at the first list that carried the rest of the frame
     * inside it, which in the playtest Dam marks is the trailing heap list
     * holding the props, the characters and the viewmodel. The renderer now
     * prints the whole tree itself, where the ucode05 call/branch semantics
     * live, and takes this resolver as a callback. */
    if (at < (int) sizeof buf - 4096) {
        if (at < (int) sizeof buf - 2) { buf[at++] = '\n'; buf[at] = 0; }
        at += sl_mark_subs_render(buf + at, (int) sizeof buf - at,
                                  sl_mark_room_of_dl);
    }

    /* [centre-pixel] - what the marked framebuffer actually holds there. */
    if (at < (int) sizeof buf - 4096) {
        int got = 0;
        k = snprintf(buf + at, sizeof buf - at, "\n");
        if (k > 0) at += k;
        if (probe != NULL)
            got = probe(buf + at, (int) sizeof buf - at);
        if (got > 0) {
            at += got;
        } else {
            k = snprintf(buf + at, sizeof buf - at,
                "[centre-pixel]\n"
                "UNAVAILABLE - no window backend on this run, or the framebuffer\n"
                "read-back failed. No colour and no depth are reported rather than\n"
                "a plausible-looking zero.\n");
            if (k > 0) at += k;
        }
    }

    /* [renderer] [candidate-draws] - the interpreter's half, with the room
     * resolver handed in so each candidate can be classified where it is
     * printed. */
    if (at < (int) sizeof buf - 2) { buf[at++] = '\n'; buf[at] = 0; }
    at += sl_mark_render(buf + at, (int) sizeof buf - at, sl_mark_room_of_dl);

#ifdef _WIN64
    /* A visual anomaly may never crash. Keep the same bounded model-pointer
     * history with the exact F8 frame and its draw provenance. */
    if (at < (int) sizeof buf - 8192) {
        extern int sl_model_watch_recent(char *out, int capacity);
        int got = sl_model_watch_recent(buf + at, (int) sizeof buf - at);
        if (got > 0) at += got;
    }
#endif

    /* [point-inspection] - THE SIDECAR, and the one section that makes this
     * mark answerable away from the screen centre.
     *
     * WRITTEN HERE, NOT IN THE RENDERER, for the same reason the room
     * resolution is: this is the join. The renderer holds the triangles and the
     * depth plane and cannot name a room; the game holds the room table and
     * cannot see a submission; the player-facing selections the frame was
     * rendered under (presentation, OPTIMIZED RENDERING, the aspect) live in
     * this layer and in no other. Recording them INSIDE the mark is what stops
     * a report later being read next to a guess about which build state
     * produced it - the Dam, Surface and Bunker marks that prompted this were
     * all 1920x1080 16:9 ORIGINAL with optimized rendering on, and that had to
     * be reconstructed from outside the files.
     *
     * The ORDER matters: the sidecar is written before its own report is
     * appended, so the report states what was actually written rather than what
     * was intended, and a failed write reads as a failed write. */
    {
        extern unsigned sl_frames_completed(void);
        extern unsigned sl_record_index(void);
        extern int  sl_presentation(void);
        extern const char *sl_presentation_name(int presentation);
        extern int  sl_perf_opt(void);
        extern int  sl_aspect_ratio(void);
        extern const char *sl_aspect_name(int aspect);
        extern double sl_aspect_value(int aspect);
        int asp = sl_aspect_ratio();
        int pres = sl_presentation();

        sl_mark_point_fill(num, sl_frames_completed(), sl_record_index());
        sl_markpt_set_env(pres, sl_presentation_name(pres), sl_perf_opt(),
                          asp, sl_aspect_name(asp),
                          (float) sl_aspect_value(asp));
        ptok = sl_markpt_write(pt);
        if (at < (int) sizeof buf - 4096) {
            if (at < (int) sizeof buf - 2) { buf[at++] = '\n'; buf[at] = 0; }
            at += sl_markpt_report(buf + at, (int) sizeof buf - at, pt, ptok);
        }
        sl_markpt_release();
    }

    /* [memp] [rzip] [load-window] - the pool state, the live decompression
     * stream and the last eight load setups. A mark taken while the session
     * still advances is the only place these are recorded BEFORE a fault, so a
     * mark late in a long session says whether the overflow latch has already
     * been set, how full each bank is, and which sizing path each recent load
     * window came from. */
    if (at < (int) sizeof buf - 8192) {
        extern int sl_memp_state_report(char *out, int capacity);
        int got = sl_memp_state_report(buf + at, (int) sizeof buf - at);
        if (got > 0) at += got;
    }

    if ((f = fopen(txt, "w")) == NULL) {
        fprintf(stderr, "sl_mark: cannot write %s\n", txt);
        return;
    }
    fwrite(buf, 1, (size_t) at, f);
    fclose(f);

    /* On the TERMINAL, not just in the log: stderr has been redirected into
     * the run directory by now, so a message there is invisible to somebody
     * playing. The player needs to see that the key did something. */
    printf("sightline: bug mark %u -> %s%s%s\n", num, txt,
           shot ? " (+ .bmp)" : " (no screenshot)",
           ptok ? " (+ .pt, any-pixel inspection)" : " (no .pt sidecar)");
    fflush(stdout);
}

#ifdef _WIN64
static void sl_win_clean_empty_report(void)
{
    LARGE_INTEGER size;
    if (g_crash_win_log == INVALID_HANDLE_VALUE) return;
    size.QuadPart = -1;
    (void) GetFileSizeEx(g_crash_win_log, &size);
    CloseHandle(g_crash_win_log);
    g_crash_win_log = INVALID_HANDLE_VALUE;
    if (size.QuadPart == 0) (void) DeleteFileW(g_player_crash_report);
}
#endif

static void sl_crash_open(void)
{
    const char *p = getenv("SL_CRASH_LOG");
    char buf[64];

#ifdef _WIN64
    if (p == NULL && g_player_crash_report[0] != L'\0') {
        g_crash_win_log = CreateFileW(g_player_crash_report, GENERIC_WRITE,
                                     FILE_SHARE_READ, NULL, CREATE_NEW,
                                     FILE_ATTRIBUTE_NORMAL, NULL);
        if (g_crash_win_log != INVALID_HANDLE_VALUE)
            (void) atexit(sl_win_clean_empty_report);
        fprintf(stderr, "sightline native: crash reports -> player crash folder\n");
        return;
    }
#endif

    if (p == NULL) {
        /* no snprintf in a handler; build it once, here, before any fault */
        char *q = buf;
        const char *pre = "/tmp/sightline-crash-";
        int pid = (int) getpid();
        char num[16];
        int n = 0;
        while (*pre) *q++ = *pre++;
        if (pid == 0) num[n++] = '0';
        while (pid > 0) { num[n++] = (char) ('0' + pid % 10); pid /= 10; }
        while (n > 0) *q++ = num[--n];
        *q++ = '.'; *q++ = 't'; *q++ = 'x'; *q++ = 't'; *q = 0;
        p = buf;
    }
    g_crash_fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    fprintf(stderr, "sightline native: crash reports -> %s\n", p);
}

static void sl_say(const char *s)
{
    unsigned long n = 0;
    while (s[n]) n++;
    if (write(2, s, n) < 0) { /* stderr may be gone; the file still matters */ }
    if (g_crash_fd >= 0 && write(g_crash_fd, s, n) < 0) { }
#ifdef _WIN64
    if (g_crash_win_log != INVALID_HANDLE_VALUE) {
        DWORD written;
        (void) WriteFile(g_crash_win_log, s, (DWORD) n, &written, NULL);
    }
#endif
}

/* SL_EARLY_FAULT_DIAG's sink. The early observer reuses THIS write path rather
 * than implementing a second one: it is already the async-safe route this file
 * relies on under a fault - write(2) plus the crash fd, no stdio, no
 * allocation, no locks - and a diagnostic that needed its own would be a second
 * thing to get right. Deliberately literal-free: all of that diagnostic's text
 * is assembled in src/platform/sl_early_fault.c. */
void sl_early_fault_emit(const char *s)
{
    sl_say(s);
}

#ifdef SL_ALHEAP_TRACE
/* EVERYTHING below is measurement scaffolding - the reporters AND their
 * storage. It was previously unguarded: all ten symbols, including four
 * 512-entry arrays, shipped in the production skeleton as dead code. Nothing
 * called them so behaviour was unaffected and the gates passed, which is
 * exactly why reading the source was not enough - `nm` on the built artefact
 * was. A guard that covers the callers but not the definitions is not a guard.
 */
/* Audio-heap demand records, filled by src/libultra/audio/heapalloc.c under
 * -DSL_ALHEAP_TRACE. Defined here because the decomp side cannot include
 * <stdio.h> (the repo shadows it), and printed from the crash handler so a
 * fault still yields the demand table that explains it. */
long sl_alheap_n = 0;
long sl_alheap_req[512], sl_alheap_used[512], sl_alheap_len[512], sl_alheap_line[512];
unsigned char sl_alheap_ok[512];
const char *sl_alheap_file[512];
void sl_audio_initreport(int seqCount, void *t1, void *t2, void *t3)
{
    if (seqCount >= 0)
        fprintf(stderr, "AUDIOINIT seqCount=%d\n", seqCount);
    else
        fprintf(stderr, "AUDIOINIT seqPlayers t1=%p t2=%p t3=%p (non-null: %d of 3)\n",
                t1, t2, t3, (t1 != 0) + (t2 != 0) + (t3 != 0));
}
void sl_seq_proof(const void *raw, unsigned entsz, unsigned rawsize, unsigned aligned)
{
    const unsigned char *b = (const unsigned char *) raw;
    unsigned nat, be; int i;
    nat = *(const unsigned short *) raw;              /* current native read */
    be  = (unsigned)((b[0] << 8) | b[1]);             /* documented big-endian */
    fprintf(stderr, "SEQPROOF raw16:");
    for (i = 0; i < 16; i++) fprintf(stderr, " %02x", b[i]);
    fprintf(stderr, "\n  first two bytes %02x %02x\n", b[0], b[1]);
    fprintf(stderr, "  native direct read = %u\n", nat);
    fprintf(stderr, "  big-endian decode  = %u\n", be);
    fprintf(stderr, "  entry size %u ; raw table size %u ; aligned request %u\n",
            entsz, rawsize, aligned);
    fprintf(stderr, "  bad-if-raw would be %u (aligned %u); correct %u (aligned %u)\n",
            entsz * nat + 4, ((entsz * nat + 4) + 15) & ~15u,
            entsz * be  + 4, ((entsz * be  + 4) + 15) & ~15u);
}
/* Native ACMD stream capture. Writes a flat task-indexed stream so the native
 * and cartridge populations can be counted BEFORE any word is compared. */
/* Characterise the earliest playback failure: what the table says, what was
 * fetched, and whether the decompressed bytes look like sequence data at all,
 * tested against the documented container (a 32-bit offset to the music data,
 * documented as usually 0x44) rather than against plausibility. */
/* SEAM IDENTITY. Anchored on event identity - which track, which sequence entry,
 * and that entry's two lengths - not on frame number, because frames can drift
 * for reasons unrelated to the sequence data while track and entry cannot. Both
 * sides must report the same tuple before any content byte is compared. */
/* Native side of the buffer comparison. Same sanity checks as the cartridge
 * capture: all-zero, single-valued or short is an instrument failure and must
 * say so rather than be compared. */
/* The parser's own view of the header - the earliest differing state. division
 * is documented as 0x180; trackOffset[0] as the header size 0x44. */
void sl_poll_balance_report(void)
{
    extern unsigned long sl_retrace_n, sl_joypoll_n, sl_viadv_n;
    /* joyPoll is NOT the input-stream consumer - the controller handshake
     * stand-in also calls it, legitimately, without advancing the stream.
     * sl_input_vi_advance IS the consumer, and that is what must be exactly
     * once per retrace. Both are reported so the difference stays visible. */
    { extern unsigned long sl_pace_calls, sl_pace_skips, sl_pace_resync, sl_pace_slept;
      extern double sl_pace_slept_s; extern unsigned long sl_fadv_calls;
      { extern int currentFrameCounter; extern unsigned int g_AudioFrameCount;
        fprintf(stderr, "CLOCKS retraces=%lu currentFrameCounter=%d "
                        "frameBoundaries=%lu audioTasks=%u\n",
                sl_retrace_n, currentFrameCounter, sl_fadv_calls, g_AudioFrameCount); }
      fprintf(stderr, "PACE calls=%lu skipped=%lu resync=%lu slept=%lu total=%.2fs"
                      "  frameAdvance(sim ticks)=%lu\n",
              sl_pace_calls, sl_pace_skips, sl_pace_resync, sl_pace_slept,
              sl_pace_slept_s, sl_fadv_calls); }
    fprintf(stderr, "POLLBALANCE retraces=%lu inputAdvance=%lu  %s\n",
            sl_retrace_n, sl_viadv_n,
            sl_retrace_n == sl_viadv_n ? "INPUT ADVANCED EXACTLY ONCE PER RETRACE"
                                       : "*** IMBALANCED ***");
    fprintf(stderr, "  joyPoll calls=%lu (excess %ld is the handshake stand-in, "
                    "which does not advance the stream)\n",
            sl_joypoll_n, (long) sl_joypoll_n - (long) sl_retrace_n);
}

/* AUDIO LIFECYCLE REPORT. Reads counters kept by audi.c (the decomp side has no
 * host stdio) and prints them here. Every assertion below is stated together
 * with the population it was taken over, and a control over an EMPTY population
 * is reported as VACUOUS, never as a pass - the first version of this report
 * called three controls "passed" while sl_audio_step had run zero times. */
/* Envelope sanity, first few only. ALMicroTime is microseconds. */
void sl_env_probe(int at, int dt, int rt, int av, int dv)
{
    static int n = 0, bad = 0;
    if (rt < 0 || rt > 60000000 || at < 0 || at > 60000000) bad++;
    if (n++ < 6)
        fprintf(stderr, "ENV[%d] attack=%d decay=%d release=%d us  "
                        "attackVol=%d decayVol=%d\n", n - 1, at, dt, rt, av, dv);
    if (n == 200)
        fprintf(stderr, "ENVPROBE %d envelopes, %d with an implausible time "
                        "(>60s or negative)\n", n, bad);
}
/* NOTE-OFF PARTITION report. Decides between not-generated, generated-and-
 * dropped, and generated-late, rather than leaving "notes sustain too long"
 * as an undifferentiated symptom. */
/* The sequence's own track table. A track is live iff its offset is non-zero
 * (cseq.c:64-68), so this says which tracks the player will actually walk and
 * where each one starts - the two facts a per-track divergence needs. */
void sl_seq_tracks(const unsigned *off, unsigned valid)
{
    static int n = 0; int i;
    if (n++ > 0) return;
    fprintf(stderr, "SEQTRACKS validTracks=%#06x  offsets:", valid);
    for (i = 0; i < 16; i++) fprintf(stderr, " %u:%#x", i, off[i]);
    fprintf(stderr, "\n");
}
void sl_sfx_report(void)
{
    extern unsigned long sl_sfx_handler_n, sl_sfx_clients, sl_sfx_registered,
                         sl_sfx_init_ran;
    extern void sl_sfx_probe(void);
    sl_sfx_probe();
    fprintf(stderr, "SFXPLAYER initRan=%lu onDriverList=%lu of %lu client(s) "
                    "handlerCalls=%lu\n",
            sl_sfx_init_ran, sl_sfx_registered, sl_sfx_clients, sl_sfx_handler_n);
    if (!sl_sfx_init_ran)
        fprintf(stderr, "  INERT: sndNewPlayerInit never reached alSynAddPlayer.\n");
    else if (sl_sfx_registered != 1)
        fprintf(stderr, "  INERT: the effects player is not on the driver's "
                        "client list exactly once.\n");
    else if (sl_sfx_handler_n == 0)
        fprintf(stderr, "  INERT: registered but its handler never ran.\n");
    else
        fprintf(stderr, "  LIVE: registered once and ticked %lu time(s).\n",
                sl_sfx_handler_n);
    { extern unsigned long sl_sfx_play_evt, sl_sfx_voice_ok, sl_sfx_voice_fail;
      /* ticked is not the same as producing sound: a live player with nothing
       * asked of it is a different gap from an inert one, so count the PLAY
       * events the game raises and the voices they actually take. */
      fprintf(stderr, "  playEvents=%lu voicesAllocated=%lu allocFailed=%lu\n",
              sl_sfx_play_evt, sl_sfx_voice_ok, sl_sfx_voice_fail);
      { extern unsigned long sl_sfx_call, sl_sfx_bootsw, sl_sfx_idx0, sl_sfx_nobank;
        fprintf(stderr, "  sndPlaySfx calls=%lu  refused: bootswitch=%lu "
                        "soundIndex0=%lu nullBank=%lu\n",
                sl_sfx_call, sl_sfx_bootsw, sl_sfx_idx0, sl_sfx_nobank);
        if (sl_sfx_call == 0)
            fprintf(stderr, "  sndPlaySfx IS NEVER CALLED - the gap is upstream "
                            "of the audio system, in whatever requests effects.\n");
        else if (sl_sfx_play_evt == 0)
            fprintf(stderr, "  called but no PLAY event was ever posted - the "
                            "refusal is inside sndPlaySfx.\n"); } }
}
void sl_pvoice_report(void)
{
    extern unsigned long sl_pv_lame, sl_pv_free, sl_pv_steal, sl_pv_stealfail;
    fprintf(stderr, "PVOICE fromLameList=%lu fromFreeList=%lu stealAttempts=%lu\n",
            sl_pv_lame, sl_pv_free, sl_pv_steal);
    if (sl_pv_lame + sl_pv_free + sl_pv_steal == 0)
        fprintf(stderr, "  VACUOUS: no physical voice was allocated.\n");
    else if (sl_pv_steal == 0)
        fprintf(stderr, "  the pool was NEVER exhausted - stealing never ran\n");
}
/* NOTE-ON ORACLE. One fixed record per parsed note-on, in order, written to
 * SL_NOTEON_OUT. Not a ring: the whole ordered population is the oracle, and a
 * ring that wrapped would silently discard the tail. Cursors are recorded as
 * OFFSETS from the first cursor seen, never as raw pointers - absolute
 * addresses differ between builds and arms and must never be compared. */
void sl_noteon_record(unsigned trk, unsigned status, unsigned key, unsigned vel,
                      unsigned long curBefore, unsigned long curAfter,
                      unsigned bytes, unsigned long dur, unsigned fromBackup)
{
    static FILE *f = 0; static int opened = 0; static unsigned long base = 0;
    static unsigned long ord = 0;
    if (!opened) {
        const char *p = getenv("SL_NOTEON_OUT");
        opened = 1;
        if (p) { f = fopen(p, "w"); }
    }
    if (!f) return;
    if (base == 0) base = curBefore;
    fprintf(f, "%lu trk=%u ch=%u key=%u vel=%u curB=+%ld curA=+%ld bytes=%u "
               "dur=%lu backupBytes=%u\n",
            ord++, trk, status & 0x0F, key, vel,
            (long) (curBefore - base), (long) (curAfter - base),
            bytes, dur, fromBackup);
    fflush(f);
}
void sl_duration_report(void)
{
    extern unsigned long sl_dur_hist[10], sl_dur_by_track[16], sl_dur_big_by_track[16];
    extern unsigned long sl_dur_bad_bu, sl_dur_blockcode, sl_dur_esc, sl_vl_frombu;
    int i; unsigned long tot = 0, big = 0;
    for (i = 0; i < 16; i++) { tot += sl_dur_by_track[i]; big += sl_dur_big_by_track[i]; }
    fprintf(stderr, "DURATION noteOnDurations=%lu  over1536ticks=%lu\n", tot, big);
    if (tot == 0) { fprintf(stderr, "  VACUOUS: no duration was read.\n"); return; }
    fprintf(stderr, "  per track (total/over1536):");
    for (i = 0; i < 16; i++)
        if (sl_dur_by_track[i])
            fprintf(stderr, " t%d=%lu/%lu", i, sl_dur_by_track[i], sl_dur_big_by_track[i]);
    fprintf(stderr, "\n  bytes per varlen:");
    for (i = 1; i < 10; i++)
        if (sl_dur_hist[i]) fprintf(stderr, " %d->%lu", i, sl_dur_hist[i]);
    fprintf(stderr, "\n  back-reference path taken %lu time(s), of which escaped "
                    "literals %lu; total bytes served from the backup buffer %lu\n",
            sl_dur_blockcode, sl_dur_esc, sl_vl_frombu);
    fprintf(stderr, "  large durations whose varlen used a backup byte: %lu of %lu\n",
            sl_dur_bad_bu, big);
    { extern unsigned long sl_dur_val[64], sl_dur_trk[64], sl_dur_n;
      unsigned long j;
      /* the values themselves - a chosen threshold is not evidence, the
       * distribution is. 384 ticks is a quarter note (the measured division). */
      fprintf(stderr, "  durations (track:ticks:quarterNotes):");
      for (j = 0; j < sl_dur_n; j++)
          fprintf(stderr, " %lu:%lu:%.2f", sl_dur_trk[j], sl_dur_val[j],
                  sl_dur_val[j] / 384.0);
      fprintf(stderr, "\n"); }
}
void sl_noteoff_report(void)
{
    extern unsigned long sl_np_on, sl_np_off_sched, sl_np_zero_dur;
    extern unsigned long sl_np_off_proc, sl_np_off_nullvoice;
    extern unsigned long sl_np_uspt, sl_np_dur_min, sl_np_dur_max;
    extern unsigned long sl_np_dt_min, sl_np_dt_max;

    { extern unsigned long sl_mus_play_af, sl_mus_play_n, sl_np_first_af, sl_np_first_set;
      fprintf(stderr, "MUSICSTART musicTrack1Play calls=%lu firstAtAudioFrame=%lu"
                      "   firstNoteOnAtAudioFrame=%lu\n",
              sl_mus_play_n, sl_mus_play_af,
              sl_np_first_set ? sl_np_first_af : 0);
      fprintf(stderr, "  cartridge's first VOICE is at audio frame 110 "
                      "(measured); both counters start at amCreateAudioManager\n"); }
    fprintf(stderr, "NOTEOFF noteOn=%lu scheduled=%lu zeroDuration=%lu "
                    "processed=%lu noVoiceToStop=%lu\n",
            sl_np_on, sl_np_off_sched, sl_np_zero_dur,
            sl_np_off_proc, sl_np_off_nullvoice);
    if (sl_np_on == 0) {
        fprintf(stderr, "  VACUOUS: no note-on was processed - nothing is "
                        "asserted about note-offs.\n");
        return;
    }
    if (sl_np_off_sched == 0)
        fprintf(stderr, "  NOT GENERATED: every note-on carried duration 0.\n");
    else
        fprintf(stderr, "  uspt=%lu us/tick  duration ticks %lu..%lu  "
                        "scheduled delay %lu..%lu us (%lu..%lu ms)\n",
                sl_np_uspt, sl_np_dur_min, sl_np_dur_max,
                sl_np_dt_min, sl_np_dt_max,
                sl_np_dt_min / 1000, sl_np_dt_max / 1000);
    if (sl_np_off_sched > sl_np_off_proc)
        fprintf(stderr, "  %lu scheduled note-off(s) never processed\n",
                sl_np_off_sched - sl_np_off_proc);
}
void sl_audio_lifecycle_report(void)
{
    extern unsigned long sl_am_steps, sl_am_frames, sl_am_completions, sl_am_slotadv;
    extern unsigned long sl_am_qual_n, sl_am_qual_enq, sl_am_nonqual_n, sl_am_nonqual_enq;
    extern unsigned long sl_am_notify_bad, sl_am_lastinfo_adv, sl_am_missing_completion;
    extern unsigned long sl_am_reg_hits, sl_am_reg_clients, sl_am_reg_nextword;
    extern unsigned long sl_am_ctl_fired;
    extern unsigned long sl_am_slot_seq[32], sl_am_slot_seq_n;
    extern unsigned long sl_am_evt_seq[32];
    extern long sl_am_lastinfo_seq[32];
    extern unsigned int  sl_am_first_slot_bad;
    extern void sl_audio_registration_probe(void);
    unsigned long i;

    sl_audio_registration_probe();
    fprintf(stderr, "AUDIOREG clientsOnSchedulerList=%lu audioClientOccurrences=%lu "
                    "notifyWord=%lu\n",
            sl_am_reg_clients, sl_am_reg_hits, sl_am_reg_nextword);
    if (sl_am_reg_hits != 1) {
        fprintf(stderr, "  FAIL: the audio client is not on the scheduler's list "
                        "exactly once - everything below is vacuous.\n");
        return;
    }
    fprintf(stderr, "AUDIONOTIFY qualifying=%lu ofWhichEnqueued=%lu | "
                    "nonQualifying=%lu ofWhichSilent=%lu | violations=%lu\n",
            sl_am_qual_n, sl_am_qual_enq, sl_am_nonqual_n, sl_am_nonqual_enq,
            sl_am_notify_bad);
    if (sl_am_qual_n == 0 || sl_am_nonqual_n == 0)
        fprintf(stderr, "  VACUOUS: one of the two retrace classes never "
                        "occurred - the condition was not exercised.\n");

    fprintf(stderr, "AUDIOLIFE steps=%lu frames=%lu completions=%lu "
                    "slotAdvancedByHandler=%lu lastInfoAdvances=%lu "
                    "missingCompletions=%lu ctlFired=%lu\n",
            sl_am_steps, sl_am_frames, sl_am_completions, sl_am_slotadv,
            sl_am_lastinfo_adv, sl_am_missing_completion, sl_am_ctl_fired);
    if (sl_am_steps == 0) {
        fprintf(stderr, "  VACUOUS: sl_audio_step never ran - no audio client "
                        "message was ever queued. Nothing is asserted.\n");
        return;
    }
    fprintf(stderr, "  slot advance is by the handler on %s frame%s\n",
            sl_am_slotadv == sl_am_frames ? "EVERY" : "NOT every",
            sl_am_first_slot_bad ? " (first exception at step above)" : "");
    /* ORDERED SEQUENCES. A control is accepted on a change of ORDER here, not
     * on a total moving: these are what "first downstream divergence" is read
     * from. SLOTSEQ is the triple-buffer slot, EVTSEQ the scheduler frameCount
     * the step ran on (the event identity, in the native event domain, never
     * compared against a cartridge frame number), LASTINFOSEQ the slot of the
     * lastInfo handed to osAiSetNextBuffer. */
    fprintf(stderr, "  SLOTSEQ    ");
    for (i = 0; i < sl_am_slot_seq_n; i++) fprintf(stderr, " %lu", sl_am_slot_seq[i]);
    fprintf(stderr, "\n  EVTSEQ     ");
    for (i = 0; i < sl_am_slot_seq_n; i++) fprintf(stderr, " %lu", sl_am_evt_seq[i]);
    fprintf(stderr, "\n  LASTINFOSEQ");
    for (i = 0; i < sl_am_slot_seq_n; i++) fprintf(stderr, " %ld", sl_am_lastinfo_seq[i]);
    fprintf(stderr, "\n");
}
void sl_seq_hdrstate(unsigned div, unsigned off0, unsigned off1)
{
    static int n = 0;
    if (n++ > 0) return;
    fprintf(stderr, "HDRSTATE division=%#x (documented 0x180)  "
                    "trackOffset[0]=%#x (documented 0x44)  trackOffset[1]=%#x\n",
            div, off0, off1);
}
void sl_seq_buffer(const void *buf, unsigned ulen)
{
    const unsigned char *b = (const unsigned char *) buf;
    static int n = 0; unsigned i, nz = 0; int distinct = 0; unsigned char seen0;
    const char *out = getenv("SL_SEQ_DUMP");
    if (n++ > 0) return;
    if (!b || !ulen) { fprintf(stderr, "SEQBUF CAPTURE FAILED: null or zero length\n"); return; }
    seen0 = b[0];
    for (i = 0; i < ulen; i++) { if (b[i]) nz++; if (b[i] != seen0) distinct = 1; }
    if (!nz)      { fprintf(stderr, "SEQBUF CAPTURE FAILED: entirely zero\n"); return; }
    if (!distinct){ fprintf(stderr, "SEQBUF CAPTURE FAILED: single repeated byte\n"); return; }
    fprintf(stderr, "SEQBUF len=%u nonzero=%u first16:", ulen, nz);
    for (i = 0; i < 16 && i < ulen; i++) fprintf(stderr, " %02x", b[i]);
    fprintf(stderr, "\n");
    if (out) { FILE *f = fopen(out, "wb");
               if (f) { fwrite(b, 1, ulen, f); fclose(f);
                        fprintf(stderr, "SEQBUF written to %s\n", out); } }
}
void sl_seam_identity(const char *side, int trk, const void *entryaddr,
                      unsigned ulen, unsigned clen)
{
    static int n = 0;
    if (n++ > 3) return;
    fprintf(stderr, "SEAM[%s] invocation=%d track=%d entryAddr=%p ulen=%u clen=%u\n",
            side, n - 1, trk, entryaddr, ulen, clen);
}
void sl_seq_predecomp(int trk, const void *rom, unsigned ulen, unsigned clen,
                      const void *comp)
{
    const unsigned char *c = (const unsigned char *) comp;
    static int n = 0;
    if (n++ > 2) return;
    fprintf(stderr, "SEQPLAY track=%d romAddr=%p ulen=%u clen=%u\n",
            trk, rom, ulen, clen);
    fprintf(stderr, "  compressed first 16:");
    { int i; for (i = 0; i < 16; i++) fprintf(stderr, " %02x", c[i]); }
    fprintf(stderr, "\n");
}
void sl_seq_postdecomp(const void *seq, unsigned ulen)
{
    const unsigned char *b = (const unsigned char *) seq;
    unsigned be, le; static int n = 0;
    if (n++ > 2) return;
    be = (unsigned)((b[0]<<24)|(b[1]<<16)|(b[2]<<8)|b[3]);
    le = *(const unsigned *) b;
    fprintf(stderr, "  decompressed first 16:");
    { int i; for (i = 0; i < 16; i++) fprintf(stderr, " %02x", b[i]); }
    fprintf(stderr, "\n  ulen=%u  offset-to-data: big-endian=%#x little-endian=%#x"
                    "  (documented: usually 0x44)\n", ulen, be, le);
    /* second documented predicate: the long immediately before the music data
     * is always 0x180. If that holds big-endian too, the container layout is
     * confirmed independently of the first offset. */
    if (be >= 8 && be <= 0x400) {
        const unsigned char *t = b + be - 4;
        unsigned tbe = (unsigned)((t[0]<<24)|(t[1]<<16)|(t[2]<<8)|t[3]);
        unsigned tle = *(const unsigned *) t;
        unsigned k, asc = 1, prev = 0;
        fprintf(stderr, "  long before data: big-endian=%#x little-endian=%#x"
                        "  (documented: always 0x180)\n", tbe, tle);
        for (k = 0; k < be / 4; k++) {
            const unsigned char *e = b + 4 * k;
            unsigned v = (unsigned)((e[0]<<24)|(e[1]<<16)|(e[2]<<8)|e[3]);
            if (k && v < prev) asc = 0;
            prev = v;
        }
        fprintf(stderr, "  %u big-endian longs before data, ascending: %s\n",
                be / 4, asc ? "yes" : "no");
    }
}
/* SLNATV02 carries the EVENT IDENTITY alongside the words, because parity is
 * established on the scheduler/audio event domain before any command word is
 * compared: audioFrame is g_AudioFrameCount (the cartridge census keys on the
 * same counter) and listSlot is g_CurrentAcmdList before its post-dispatch
 * flip. Without those a capture is an unordered bag of command lists and
 * "task 12" means nothing on either side. */
/* Per-task frameSamples, printed HERE because audi.c cannot do I/O (the repo
 * shadows <stdio.h> with a minimal N64 one). Off unless SL_FS_REPORT asks. */
void sl_fs_note(unsigned af, int n)
{
    static int v = -1;
    if (v < 0) { const char *p = getenv("SL_FS_REPORT"); v = (p && *p != '0'); }
    if (v) { extern unsigned int sl_audio_get_length(void);
        fprintf(stderr, "FRAMESAMPLES af=%u n=%d fifo=%u\n",
                af, n, sl_audio_get_length()); }
}
/* WHEN the stage's music is requested, in BOTH clocks at once. music.c can no
 * more do I/O than audi.c can (the repo shadows <stdio.h>), so it hands the
 * values over, exactly as sl_fs_note exists for.
 *
 * Two clocks because one of them cannot separate the candidates. The audio
 * frame is the domain both sides share, and it already says the request is
 * late (cartridge 109, native 249). It cannot say WHY: the audio frame is
 * driven by the pump at a fixed one-per-two-retraces, so "the load spans more
 * retraces" and "the load spans more audio frames" are the same statement.
 * Printing the pumped frame alongside makes the ratio checkable rather than
 * assumed. */
void sl_music_note(unsigned track, unsigned af)
{
    static int v = -1;
    if (v < 0) { const char *p = getenv("SL_MUSIC_REPORT"); v = (p && *p != '0'); }
    if (v) { extern unsigned sl_frames_completed(void);
        fprintf(stderr, "MUSICREQ track=%u audioFrame=%u pumpedFrame=%u\n",
                track, af, sl_frames_completed()); }
}
void sl_acmd_capture(const void *list, int ncmds, unsigned audioFrame,
                     unsigned listSlot)
{
    static FILE *f = 0; static int opened = 0; static long tasks = 0;
    unsigned int hdr[4];
    if (!opened) {
        const char *p = getenv("SL_ACMD_OUT");
        opened = 1;
        if (p) { f = fopen(p, "wb"); if (f) fwrite("SLNATV02", 1, 8, f); }
    }
    if (!f || ncmds < 0) return;
    hdr[0] = (unsigned int) tasks++;
    hdr[1] = (unsigned int) ncmds;
    hdr[2] = audioFrame;
    hdr[3] = listSlot;
    fwrite(hdr, 4, 4, f);
    if (ncmds > 0) fwrite(list, 8, (size_t) ncmds, f);
    fflush(f);
}
void sl_audio_counts(int seq, void *a, void *b, void *c)
{
    fprintf(stderr, "AUDIOCOUNTS sequences=%d seqPlayers=%d of 3\n",
            seq, (a != 0) + (b != 0) + (c != 0));
}
void sl_seq_entries(const void *tbl, int n)
{
    /* first, middle and last entries, as the table stands after whatever
     * normalisation mode ran. Ranges are checkable against the documented
     * table description; "looks plausible" is not an oracle. */
    const unsigned char *b = (const unsigned char *) tbl;
    int idx[3], k;
    fprintf(stderr, "SEQENTRIES count=%d\n", n);
    if (n <= 0) return;
    idx[0] = 0; idx[1] = n / 2; idx[2] = n - 1;
    for (k = 0; k < 3; k++) {
        const unsigned char *e = b + 4 + 8 * idx[k];
        unsigned addr = *(const unsigned *) e;
        unsigned ulen = *(const unsigned short *) (e + 4);
        unsigned clen = *(const unsigned short *) (e + 6);
        fprintf(stderr, "  entry %-3d addr=%-12u ulen=%-8u clen=%-8u\n",
                idx[k], addr, ulen, clen);
    }
}
void sl_alheap_report(void)
{
    long i, tot = 0;
    if (!sl_alheap_n) return;
    fprintf(stderr, "\n=== AUDIO HEAP DEMAND (%ld requests) ===\n", sl_alheap_n);
    for (i = 0; i < sl_alheap_n; i++) {
        tot += sl_alheap_req[i];
        fprintf(stderr, "  %-3s req %8ld  used %8ld  len %8ld  free %8ld  cum %8ld  %s:%ld\n",
                sl_alheap_ok[i] ? "ok" : "REF", sl_alheap_req[i], sl_alheap_used[i],
                sl_alheap_len[i], sl_alheap_len[i] - sl_alheap_used[i], tot,
                sl_alheap_file[i], sl_alheap_line[i]);
    }
    fprintf(stderr, "  TOTAL REQUESTED %ld bytes across %ld requests\n", tot, sl_alheap_n);
}
#endif /* SL_ALHEAP_TRACE */

static void sl_say_hex(const char *label, uintptr_t v)
{
    static const char hex[] = "0123456789abcdef";
    char b[32];
    int i, n = 0;
    sl_say(label);
    b[n++] = '0'; b[n++] = 'x';
    for (i = (int) (sizeof v * 8) - 4; i >= 0; i -= 4)
        b[n++] = hex[(v >> i) & 0xf];
    b[n++] = '\n'; b[n] = 0;
    sl_say(b);
}

#ifdef _WIN32
/* PE32 and PE32+ have different optional-header layouts. IMAGE_NT_HEADERS
 * selects the mapped image format of this executable's build. */
#ifdef _WIN64
typedef IMAGE_NT_HEADERS64 sl_win_nt_headers;
#define SL_WIN_OPTIONAL_MAGIC IMAGE_NT_OPTIONAL_HDR64_MAGIC
#define SL_WIN_PC(c) ((uintptr_t) (c)->Rip)
#define SL_WIN_SP(c) ((uintptr_t) (c)->Rsp)
#define SL_WIN_BP(c) ((uintptr_t) (c)->Rbp)
#define SL_WIN_PC_LABEL "rip"
#define SL_WIN_SP_LABEL "rsp"
#define SL_WIN_BP_LABEL "rbp"
#else
typedef IMAGE_NT_HEADERS32 sl_win_nt_headers;
#define SL_WIN_OPTIONAL_MAGIC IMAGE_NT_OPTIONAL_HDR32_MAGIC
#define SL_WIN_PC(c) ((uintptr_t) (c)->Eip)
#define SL_WIN_SP(c) ((uintptr_t) (c)->Esp)
#define SL_WIN_BP(c) ((uintptr_t) (c)->Ebp)
#define SL_WIN_PC_LABEL "eip"
#define SL_WIN_SP_LABEL "esp"
#define SL_WIN_BP_LABEL "ebp"
#endif
#define SL_WIN_ADDR_FMT "0x%0*llx"
#define SL_WIN_ADDR(v) (int) (sizeof(uintptr_t) * 2), (unsigned long long) (uintptr_t) (v)

/* CRASH-REPORT SAFETY AND DETAIL. Added 2026-09-02 while diagnosing B-063.
 *
 * MEASURED, and the reason this exists: the reporter was destroying the report
 * it exists to produce. sl_report walks the Ebp chain guarded only by a range
 * test, which says nothing about whether the memory is mapped. On the B-063
 * fault Ebp did not belong to a live frame, the walk printed one garbage value
 * and then faulted at sl_report+0x66 - and that second fault was reported as a
 * second CRASH, which read like a second defect in the game. It was the
 * instrument breaking, not the subject.
 */
static int sl_win_readable(const void *p, unsigned long n)
{
    MEMORY_BASIC_INFORMATION mbi;
    uintptr_t b = (uintptr_t) p;
    uintptr_t base;
    if (VirtualQuery(p, &mbi, sizeof mbi) != sizeof mbi)
        return 0;
    if (mbi.State != MEM_COMMIT)
        return 0;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))
        return 0;
    base = (uintptr_t) mbi.BaseAddress;
    if (b < base || b - base > mbi.RegionSize ||
        (size_t) n > mbi.RegionSize - (b - base))
        return 0;
    return 1;
}

/* NO LOADER CALL ON THE FAULT PATH. Everything this reporter does while
 * handling an access violation is either a memory read or a VirtualQuery.
 *
 * WHY THE RULE EXISTS. GetModuleHandle and GetModuleFileName acquire the
 * loader lock ("Dynamic-Link Library Best Practices", Microsoft Win32 docs,
 * which lists GetModuleHandle among the calls that take it). A fault raised
 * while any thread holds that lock would then stall the reporter in the middle
 * of the report it exists to produce - the same failure mode as the 2026-09-02
 * second-fault bug above, with a hang instead of a crash. The handler must
 * therefore name modules without asking the loader anything.
 *
 * WHAT REPLACES IT. The memory manager already answers the only question that
 * matters: VirtualQuery of any address inside a mapped image returns that
 * image's AllocationBase, which for a PE mapping is its base address. Asking
 * about this function's own address yields this image's base without naming
 * it. VirtualQuery is a memory-management call, and this handler's entire
 * readability discipline (sl_win_readable) already rests on it.
 *
 * The header walk below is bounds-checked at every step, because a crash
 * report that faults while parsing headers is worth less than no header walk
 * at all. sizeof(sl_win_nt_headers) spans the whole 16-entry DataDirectory,
 * so one readability probe on the NT headers covers every directory entry
 * read by callers. */
static sl_win_nt_headers *sl_win_pe_nt(const unsigned char *base)
{
    IMAGE_DOS_HEADER *dos;
    sl_win_nt_headers *nt;
    unsigned long lfa;

    if (base == NULL || !sl_win_readable(base, sizeof *dos))
        return NULL;
    dos = (IMAGE_DOS_HEADER *) base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        return NULL;
    /* Unsigned, so a negative e_lfanew becomes a huge value and is rejected by
     * the upper bound rather than indexing backwards from the base. */
    lfa = (unsigned long) dos->e_lfanew;
    if (lfa < sizeof *dos || lfa > 0x1000ul)   /* inside the header page */
        return NULL;
    nt = (sl_win_nt_headers *) (base + lfa);
    if (!sl_win_readable(nt, sizeof *nt))
        return NULL;
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return NULL;
    if (nt->OptionalHeader.Magic != SL_WIN_OPTIONAL_MAGIC)
        return NULL;
    return nt;
}

static int sl_win_image_range(uintptr_t *lo, uintptr_t *hi)
{
    MEMORY_BASIC_INFORMATION mbi;
    const unsigned char *base;
    sl_win_nt_headers *nt;

    /* This function's own address, not GetModuleHandle(NULL): see above. */
    if (VirtualQuery((void *) &sl_win_image_range, &mbi, sizeof mbi) != sizeof mbi)
        return 0;
    if (mbi.State != MEM_COMMIT || mbi.Type != MEM_IMAGE ||
        mbi.AllocationBase == NULL)
        return 0;
    base = (const unsigned char *) mbi.AllocationBase;
    nt = sl_win_pe_nt(base);
    if (nt == NULL)
        return 0;
    *lo = (uintptr_t) base;
    if (nt->OptionalHeader.SizeOfImage > UINTPTR_MAX - *lo)
        return 0;
    *hi = *lo + nt->OptionalHeader.SizeOfImage;
    return 1;
}

/* WHERE THE FAULTING PC ACTUALLY LIVES, and which module owns it.
 *
 * MEASURED, and the reason this exists: a RUNWAY access violation reported
 * eip 0x65139441, which lies outside this executable's own preferred image
 * interval (PE ImageBase 0x00400000, SizeOfImage 0x02280000) and outside both
 * shipped DLLs' preferred intervals. The report named the fault address's
 * region but said nothing about the pc's, so it established no module at all -
 * and the Ebp walk printed below was then read as evidence about game source
 * the faulting instruction may not belong to. An Ebp chain cannot answer
 * "whose code is this"; the kernel can, for one VirtualQuery.
 *
 * HOW THE MODULE IS NAMED, AND WHY NOT THE OBVIOUS WAY. The obvious call is
 * GetModuleHandleEx + GetModuleFileName, and it is wrong here: both acquire
 * the loader lock ("Dynamic-Link Library Best Practices", Microsoft Win32
 * docs), so a fault raised while any thread holds that lock would stall this
 * reporter mid-report. Instead the name comes from the mapped image itself -
 * the export directory's Name field, which the PE specification defines as
 * "the address of the ASCII string that contains the name of the DLL"
 * (Microsoft PE Format, Export Directory Table). Reaching it is memory reads
 * plus VirtualQuery probes and no loader API at all.
 *
 * WHAT THAT NAME IS AND IS NOT. It is the name the module was LINKED with, not
 * the file it was loaded from, and it exists only for images that export
 * something - so most executables resolve to "no export Name" and say so. The
 * printed line states its provenance for that reason. A name is still decisive
 * evidence for the question this block exists to answer: whether the faulting
 * pc belongs to this executable, to a shipped DLL, or to a third-party module
 * mapped into the process.
 *
 * BOUNDED ON PURPOSE:
 *   - no heap allocation, no loader call, no full path, no environment value,
 *     and no unbounded read. Every header and name byte is probed with the
 *     handler's own readability predicate first and bounded by the image's own
 *     SizeOfImage, so a corrupt or partially unmapped image yields an
 *     unresolved line rather than a second fault.
 *   - a name is REFUSED, never truncated, when it does not fit the buffer;
 *     when it is not printable ASCII; and when it contains a path separator,
 *     which also makes it impossible for a directory to reach the report.
 *   - every unconditional fault field - addr, access, eip, esp, ebp and the
 *     region at addr - is written before this runs, so no outcome here can
 *     remove, reorder or hide the fault itself. Each way of failing prints its
 *     own explicit "unresolved" line and returns; none is silent.
 *
 * Same style and the same terms as the region-at-addr block in sl_win_veh. */
static void sl_win_pc_evidence(uintptr_t pc)
{
    MEMORY_BASIC_INFORMATION mbi;
    char b[220];

    if (VirtualQuery((void *) pc, &mbi, sizeof mbi) != sizeof mbi) {
        sl_say("  region at " SL_WIN_PC_LABEL ": VirtualQuery failed\n");
        sl_say("  " SL_WIN_PC_LABEL " offset from alloc base: unresolved - no region "
               "information for " SL_WIN_PC_LABEL "\n");
        sl_say("  module at " SL_WIN_PC_LABEL ": unresolved - no region information for "
               SL_WIN_PC_LABEL "\n");
        return;
    }
    snprintf(b, sizeof b,
             "  region at " SL_WIN_PC_LABEL ": base " SL_WIN_ADDR_FMT
             " alloc " SL_WIN_ADDR_FMT " size 0x%llx"
             " state %s protect 0x%lx type 0x%lx\n",
             SL_WIN_ADDR(mbi.BaseAddress),
             SL_WIN_ADDR(mbi.AllocationBase),
             (unsigned long long) mbi.RegionSize,
             mbi.State == MEM_FREE ? "FREE" :
             mbi.State == MEM_RESERVE ? "RESERVE (not committed - a read faults)" :
             mbi.State == MEM_COMMIT ? "COMMIT" : "?",
             (unsigned long) mbi.Protect, (unsigned long) mbi.Type);
    sl_say(b);
    /* The offset a disassembler needs: a pc is only comparable with a map once
     * it is expressed relative to where the mapping actually landed. */
    if (mbi.AllocationBase != NULL && pc >= (uintptr_t) mbi.AllocationBase)
        sl_say_hex("  " SL_WIN_PC_LABEL " offset from alloc base ",
                   pc - (uintptr_t) mbi.AllocationBase);
    else
        sl_say("  " SL_WIN_PC_LABEL " offset from alloc base: unresolved - the region at "
               SL_WIN_PC_LABEL " "
               "has no allocation base\n");
    if (mbi.State != MEM_COMMIT || mbi.Type != MEM_IMAGE) {
        sl_say("  module at " SL_WIN_PC_LABEL ": unresolved - the region at "
               SL_WIN_PC_LABEL " is not a "
               "committed mapped image\n");
        return;
    }
    {
        /* Static, not stack. This runs on the faulting thread's stack and the
         * report writers above keep their buffers off it for that reason; the
         * handler is not reentrant either way. */
        static char name[64];
        const unsigned long max = sizeof name - 1;   /* storable characters */
        const unsigned char *base = (const unsigned char *) mbi.AllocationBase;
        sl_win_nt_headers *nt = sl_win_pe_nt(base);
        IMAGE_EXPORT_DIRECTORY *exp;
        unsigned long size, erva, nrva, o;

        if (nt == NULL) {
            sl_say("  module at " SL_WIN_PC_LABEL ": unresolved - no readable PE headers at "
                   "the allocation base\n");
            return;
        }
        size = (unsigned long) nt->OptionalHeader.SizeOfImage;
        if (nt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_EXPORT) {
            sl_say("  module at " SL_WIN_PC_LABEL ": unresolved - the image at "
                   SL_WIN_PC_LABEL " has no "
                   "export data directory\n");
            return;
        }
        erva = (unsigned long)
            nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT]
                .VirtualAddress;
        /* Subtraction, not addition: erva + sizeof could wrap, and a wrapped
         * bound is how a bounds check becomes decoration. */
        if (erva == 0 || erva >= size || size - erva < sizeof *exp) {
            sl_say("  module at " SL_WIN_PC_LABEL ": unresolved - the image at "
                   SL_WIN_PC_LABEL " has no "
                   "export directory inside its own image\n");
            return;
        }
        exp = (IMAGE_EXPORT_DIRECTORY *) (base + erva);
        if (!sl_win_readable(exp, sizeof *exp)) {
            sl_say("  module at " SL_WIN_PC_LABEL ": unresolved - the export directory at "
                   SL_WIN_PC_LABEL " "
                   "is not readable\n");
            return;
        }
        nrva = (unsigned long) exp->Name;
        if (nrva == 0 || nrva >= size) {
            sl_say("  module at " SL_WIN_PC_LABEL ": unresolved - the image at "
                   SL_WIN_PC_LABEL " has no "
                   "export Name\n");
            return;
        }
        for (o = 0; o < max && o < size - nrva; o++) {
            const unsigned char *q = base + nrva + o;
            unsigned c;
            if (!sl_win_readable(q, 1)) {
                sl_say("  module at " SL_WIN_PC_LABEL ": unresolved - the export Name at "
                       SL_WIN_PC_LABEL " "
                       "is not readable\n");
                return;
            }
            c = (unsigned) *q;
            if (c == 0)
                break;
            if (c < 0x20 || c >= 0x7f) {
                sl_say("  module at " SL_WIN_PC_LABEL ": unresolved - the export Name is not "
                       "printable ASCII\n");
                return;
            }
            if (c == '\\' || c == '/' || c == ':') {
                /* A directory must not reach the report, so a name carrying a
                 * separator is refused rather than trimmed to its tail. */
                sl_say("  module at " SL_WIN_PC_LABEL ": unresolved - the export Name is not a "
                       "bare file name\n");
                return;
            }
            name[o] = (char) c;
        }
        if (o >= size - nrva) {
            sl_say("  module at " SL_WIN_PC_LABEL ": unresolved - the export Name runs past "
                   "the end of the image\n");
            return;
        }
        if (o == 0) {
            sl_say("  module at " SL_WIN_PC_LABEL ": unresolved - the export Name is empty\n");
            return;
        }
        if (o >= max) {
            /* The buffer holds max characters and no terminator was seen
             * inside them. ONE more bounded probe separates a name of exactly
             * max bytes - which is valid and must be reported - from a longer
             * one, which is REFUSED. Truncating here would print a name that
             * is not the module's, which is worse than printing none. */
            const unsigned char *q = base + nrva + o;
            if (!sl_win_readable(q, 1) || *q != 0) {
                snprintf(b, sizeof b, "  module at " SL_WIN_PC_LABEL ": unresolved - the "
                         "export Name is longer than %d bytes\n", (int) max);
                sl_say(b);
                return;
            }
        }
        name[o] = 0;
        snprintf(b, sizeof b, "  module at " SL_WIN_PC_LABEL ": %s (PE export Name at the "
                 "allocation base, not the loaded file name)\n", name);
        sl_say(b);
    }
}

/* A frame-pointer chain is worthless once Ebp is not a frame. Scanning the
 * stack for words that fall inside this image's own address range recovers the
 * call path anyway, at the cost of some false positives - which is the right
 * trade for a report that otherwise says nothing. */
static void sl_win_stack_scan(uintptr_t esp)
{
    const uintptr_t *sp = (const uintptr_t *) esp;
    uintptr_t lo = 0, hi = 0;
    int i, shown = 0;

    if (!sl_win_image_range(&lo, &hi))
        return;
    sl_say("  stack words inside the image (candidate return addresses):\n");
    for (i = 0; i < 512 && shown < 16; i++) {
        if (!sl_win_readable(sp + i, sizeof *sp))
            break;
        if (sp[i] >= lo && sp[i] < hi) {
            sl_say_hex("    ", sp[i]);
            shown++;
        }
    }
    if (shown == 0)
        sl_say("    <none - the stack holds no address inside this image>\n");
}
#endif /* _WIN32 */

#ifndef _WIN32
/* No VirtualQuery here; mincore would need a page-aligned probe and this runs
 * inside a signal handler. A plausibility test keeps the pose writer from
 * following NULL or a low garbage word; a genuinely unmapped pointer would
 * fault the reporter, which the SIGSEGV re-raise below already tolerates. */
static int sl_posix_plausible(const void *p, unsigned long n)
{
    (void) n;
    return p != NULL && (unsigned long) p >= 0x10000ul;
}
#endif

static void sl_report(const char *what, uintptr_t ip, uintptr_t bp)
{
    const uintptr_t bp0 = bp;   /* the walk below consumes bp */
    int i;
    sl_say("\n=== sightline ");
    sl_say(what);
    sl_say(" ===\n");
    sl_say_hex("  frame  ", (unsigned long) sl_frames_completed());
    sl_say_hex("  pc     ", ip);
#ifdef _WIN64
    /* Native code is built at -O2 and Win64 does not promise an Rbp chain.
     * The stack scan above gives candidates; inventing a frame chain does not. */
    sl_say("  ra     <Win64 frame-pointer walk unavailable>\n");
#else
    for (i = 0; i < 16 && bp > 0x1000 && bp < 0xffffe000ul; i++) {
        unsigned long *f = (unsigned long *) bp;
#ifdef _WIN32
        if (!sl_win_readable(f, 2 * sizeof *f)) {
            sl_say("  ra     <frame pointer unreadable - walk stops here>\n");
            break;
        }
#endif
        sl_say_hex("  ra     ", f[1]);
        if (f[0] <= bp) break;
        bp = f[0];
    }
#endif
    sl_say("  resolve with: tools/native/crashinfo.sh\n");
    /* B-139. WHERE THE PLAYER WAS, in the F8 mark's own [teleport] form, so
     * the report is a teleport anchor: play.ps1 -Level <name> -TeleportMark
     * <run>\crash.txt. The game side (src/native/sl_game_query.c) reads the
     * player through the readability predicate this reporter already trusts
     * for its own stack walk, so a crash that corrupted the player prints
     * UNKNOWN rather than faulting the reporter. */
    {
        extern int sl_crash_pose(char *out, int n,
                                 int (*readable)(const void *, unsigned long));
        static char pose[512];
#ifdef _WIN32
        if (sl_crash_pose(pose, (int) sizeof pose, sl_win_readable) > 0)
#else
        if (sl_crash_pose(pose, (int) sizeof pose, sl_posix_plausible) > 0)
#endif
            sl_say(pose);
    }
    /* WHICH CHARACTER RECORD, if one holds a prop pointer outside g_Props
     * (src/native/sl_chr_watch.c): the 2026-09-17 Aztec report could name the
     * consumer and the value but not the record, which is a local three
     * frames up. Same readability predicate, same terms. */
    {
        extern int sl_crash_chr_scan(char *out, int n,
                                     int (*readable)(const void *, unsigned long));
        static char chrs[2048];
#ifdef _WIN32
        if (sl_crash_chr_scan(chrs, (int) sizeof chrs, sl_win_readable) > 0)
#else
        if (sl_crash_chr_scan(chrs, (int) sizeof chrs, sl_posix_plausible) > 0)
#endif
            sl_say(chrs);
    }
    /* WHICH MODEL, AND WHOSE (src/native/sl_crash_model.c): a fault that
     * followed a pointer out of model state names the Model handed down the
     * frame chain, every live Model whose pointer fields fail, their owners
     * and the slot bytes. Same readability predicate, same terms. */
    {
        extern int sl_crash_model_scan(char *out, int n,
                                       int (*readable)(const void *, unsigned long),
                                       uintptr_t bp, uintptr_t image_lo,
                                       uintptr_t image_hi);
        static char models[6144];
#ifdef _WIN32
        uintptr_t image_lo = 0, image_hi = 0;
        sl_win_image_range(&image_lo, &image_hi);
        if (sl_crash_model_scan(models, (int) sizeof models, sl_win_readable,
#ifdef _WIN64
                                0, image_lo, image_hi) > 0)
#else
                                bp0, image_lo, image_hi) > 0)
#endif
#else
        if (sl_crash_model_scan(models, (int) sizeof models, sl_posix_plausible,
                                bp0, 0, 0) > 0)
#endif
            sl_say(models);
    }
#ifdef _WIN64
    {
        extern int sl_model_watch_recent(char *out, int capacity);
        static char recent[8192];
        if (sl_model_watch_recent(recent, (int) sizeof recent) > 0)
            sl_say(recent);
    }
#endif
    /* [memp] [rzip] [load-window] (src/native/sl_crash_memp.c): which bank the
     * pc's `while (1);` belongs to. The hang banner names memp's loops, but
     * zlib_inflate_codes has four of its own that spin on an undersized
     * decompression destination, and the two were indistinguishable in the
     * report. [rzip] separates those two faults; [load-window] is what says
     * WHICH sizing path produced an undersized destination, which [rzip] alone
     * cannot. The buffer is 8192 rather than the 2560 that held the first two
     * sections, because the load ring prints up to eight records; the reporter
     * never writes past the capacity it is given. */
    {
        extern int sl_memp_state_report(char *out, int capacity);
        static char memp[8192];
        if (sl_memp_state_report(memp, (int) sizeof memp) > 0)
            sl_say(memp);
    }
}

#ifndef _WIN32
static void sl_on_segv(int sig, siginfo_t *si, void *uc_)
{
    ucontext_t *uc = (ucontext_t *) uc_;
    if (sl_pager_fault((unsigned long) si->si_addr))
        return;                      /* paged in - retry the instruction */
    sl_say_hex("\nsightline native: SIGSEGV addr ", (unsigned long) si->si_addr);
#ifdef SL_ALHEAP_TRACE
    sl_alheap_report();
#endif
    sl_report("CRASH", (unsigned long) uc->uc_mcontext.gregs[REG_EIP],
              (unsigned long) uc->uc_mcontext.gregs[REG_EBP]);
    /* Re-raise with the DEFAULT handler rather than _exit(): that is what
     * produces a core wherever the environment allows one, and _exit() is
     * precisely why this project never got one. Costs nothing when it does
     * not. */
    signal(sig, SIG_DFL);
    raise(sig);
    _exit(5);
}
#endif /* !_WIN32 */

/* Stalled-frame budget. A wall-clock deadline cannot tell a hang from someone
 * reading the briefing, so the watchdog fires only when the pump has stopped
 * advancing - which is what an allocator spin or a game-loop hang looks like,
 * and what a long session does not. */
/* 10, not 30. The first real hang went undiagnosed because the window was
 * closed before a 30-second budget expired - and with nothing printed while it
 * counted, there was no way to know waiting would have helped. Ten seconds of
 * a frozen frame pump is already unambiguous. */
static unsigned g_hang_budget = 10;
static unsigned g_hang_stalled;
static unsigned g_hang_lastframe;

#ifndef _WIN32
static void sl_on_alarm(int sig, siginfo_t *si, void *uc_)
{
    ucontext_t *uc = (ucontext_t *) uc_;
    (void) sig; (void) si;

    if (sl_frames_completed() != g_hang_lastframe) {   /* progress: healthy, keep watching */
        g_hang_lastframe = sl_frames_completed();
        g_hang_stalled = 0;
        alarm(1);
        return;
    }
    if (++g_hang_stalled < g_hang_budget) {
        /* Say so while counting. Silence here cost a diagnosis: the frame pump
         * had already stopped and nothing on screen or in the log suggested
         * that holding on a few more seconds would produce a report. */
        if (g_hang_stalled == 3) {
            sl_say("sightline native: frame pump has stalled - hold on, a hang "
                   "report is coming.\n");
        }
        alarm(1);
        return;
    }
    sl_say("\nsightline native: HANG - the frame pump stopped advancing.\n");
    sl_say("  Two subsystems spin on `while (1);`: the allocator when a pool is\n"
           "  exhausted (memp.c), and the decompressor when its output has passed\n"
           "  the unread compressed input (zlib.c). The [memp] and [rzip] sections\n"
           "  below tell those apart - do not read the pc as a pool fault.\n");
    sl_report("HANG", (unsigned long) uc->uc_mcontext.gregs[REG_EIP],
              (unsigned long) uc->uc_mcontext.gregs[REG_EBP]);
    /* abort() rather than _exit(): raises SIGABRT with default disposition, so
     * a core lands wherever the environment permits one. */
    signal(SIGABRT, SIG_DFL);
    abort();
}
#endif /* !_WIN32 */

#ifdef _WIN32
/* ---- Win32 fault and stall reporting -------------------------------------
 * Windows has neither sigaction nor ucontext, so both reporters are rebuilt
 * on the platform's own primitives rather than stubbed out. They are this
 * project's primary diagnostic surface; a silent one would be worse than
 * none.
 *
 * The fault path is a vectored exception handler, which runs BEFORE any SEH
 * frame and so sees the access violation before SDL or the GL driver can
 * swallow it. EXCEPTION_CONTINUE_EXECUTION restarts the faulting
 * instruction, which is exactly what returning from the POSIX SIGSEGV
 * handler does - that is what makes the cartridge pager work here.
 *
 * The stall path is a thread rather than a timer signal. To recover the
 * stalled pc and frame pointer (what uc_mcontext.gregs supplies on Linux)
 * the watchdog must SuspendThread the pump first: GetThreadContext on a
 * running thread returns nothing meaningful.
 */

/* ---- WHICH THREAD FAULTED -------------------------------------------------
 *
 * WHAT WAS MISSING. The fault report named the address, the access, the
 * registers, the region at the address and the module at the pc, but never
 * said which thread raised the exception. A report whose pc lies outside this
 * image is then ambiguous between two different defects: this program driving
 * a library into a bad access on its own thread, and an access violation
 * raised on a thread this program never created. The register and module
 * fields cannot separate those; the thread id can, at the cost of one TEB
 * read.
 *
 * WHY THE HANDLER'S OWN ID IS THE FAULTING THREAD'S. A vectored exception
 * handler is called on the thread that raised the exception, so
 * GetCurrentThreadId inside it is that thread's id - it is not derived from
 * the context record and needs no walk.
 *
 * WHY A PLAIN STATIC AND NO SYNCHRONISATION. The id is written once, by the
 * thread that entered main, before this program creates any thread of its own
 * (the hang watchdog at the end of main, the worker pool, the background
 * vertex worker - all later), so no write can race a read. A lock would be
 * worse than useless: the handler must not block, and a lock the faulting
 * thread already held would deadlock the report that explains the fault.
 *
 * UNKNOWN IS A RESULT, NOT A GAP. When the recording did not run, the handler
 * says so and makes no comparison. A fabricated "no" would be indistinguishable
 * from the measurement this exists to take.
 *
 * BOUNDARY. This says which thread faulted. It does not say what that thread
 * was doing, which thread owns any GL context, or whose stack esp belongs to.
 */
static volatile DWORD g_main_tid;        /* GetCurrentThreadId() of main's thread */

#ifdef _WIN64
/* A crash dump preserves the faulting process's memory and thread context.
 * It is evidence, not a resumable save: GL driver and OS state live outside
 * the process. Resolve DbgHelp at startup, never through the loader while a
 * vectored exception handler is running. Recorded runs keep this private. */
typedef BOOL (WINAPI *sl_minidump_write_fn)(
    HANDLE, DWORD, HANDLE, MINIDUMP_TYPE,
    const MINIDUMP_EXCEPTION_INFORMATION *,
    const MINIDUMP_USER_STREAM_INFORMATION *,
    const MINIDUMP_CALLBACK_INFORMATION *);
static sl_minidump_write_fn g_minidump_write;
static char g_minidump_path[600];
static wchar_t g_player_crash_dump[768];
static wchar_t g_player_hang_dump[768];
static int g_full_memory_dump;

static void sl_win_dump_init(void)
{
    HMODULE dbghelp;
    const char *trace = getenv("SL_RUN_TRACE");
    g_full_memory_dump = g_run_dir[0] != 0 && trace != NULL
                      && strcmp(trace, "1") == 0;
    if (g_full_memory_dump) {
        snprintf(g_minidump_path, sizeof g_minidump_path,
                 "%s/crash.dmp", g_run_dir);
    } else {
        wchar_t root[640], parent[640], stem[768];
        SYSTEMTIME now;
        int written;
        DWORD attributes;
        DWORD n = GetEnvironmentVariableW(L"SL_CRASH_DIR", root,
                                          (DWORD)(sizeof root / sizeof root[0]));
        if (n == 0) {
            n = GetEnvironmentVariableW(L"LOCALAPPDATA", parent,
                                        (DWORD)(sizeof parent / sizeof parent[0]));
            if (n == 0 || n >= sizeof parent / sizeof parent[0]) return;
            written = swprintf(root, sizeof root / sizeof root[0],
                               L"%ls\\Sightline", parent);
            if (written < 0 || written >=
                (int)(sizeof root / sizeof root[0]) - 9) return;
            (void) CreateDirectoryW(root, NULL);
            wcscat(root, L"\\crashes");
        } else if (n >= sizeof root / sizeof root[0]) {
            return;
        }
        (void) CreateDirectoryW(root, NULL);
        attributes = GetFileAttributesW(root);
        if (attributes == INVALID_FILE_ATTRIBUTES
            || (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) return;
        GetLocalTime(&now);
        written = swprintf(stem, sizeof stem / sizeof stem[0],
                           L"%ls\\report-%04u%02u%02u-%02u%02u%02u-%03u-%lu",
                           root, now.wYear, now.wMonth, now.wDay, now.wHour,
                           now.wMinute, now.wSecond, now.wMilliseconds,
                           (unsigned long) GetCurrentProcessId());
        if (written < 0 || written >= (int)(sizeof stem / sizeof stem[0]) - 11)
            return;
        written = swprintf(g_player_crash_report,
                           sizeof g_player_crash_report / sizeof g_player_crash_report[0],
                           L"%ls.txt", stem);
        if (written < 0 || written >=
            (int)(sizeof g_player_crash_report / sizeof g_player_crash_report[0])) {
            g_player_crash_report[0] = L'\0';
            return;
        }
        written = swprintf(g_player_crash_dump,
                           sizeof g_player_crash_dump / sizeof g_player_crash_dump[0],
                           L"%ls-crash.dmp", stem);
        if (written < 0 || written >=
            (int)(sizeof g_player_crash_dump / sizeof g_player_crash_dump[0])) return;
        written = swprintf(g_player_hang_dump,
                           sizeof g_player_hang_dump / sizeof g_player_hang_dump[0],
                           L"%ls-hang.dmp", stem);
        if (written < 0 || written >=
            (int)(sizeof g_player_hang_dump / sizeof g_player_hang_dump[0])) return;
    }
    dbghelp = LoadLibraryExA("dbghelp.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (dbghelp == NULL) return;
    g_minidump_write = (sl_minidump_write_fn)
        GetProcAddress(dbghelp, "MiniDumpWriteDump");
    if (g_minidump_write == NULL) {
        g_minidump_path[0] = 0;
        g_player_crash_dump[0] = L'\0';
        g_player_hang_dump[0] = L'\0';
    }
}

static void sl_win_dump_fault(EXCEPTION_POINTERS *ep)
{
    HANDLE file;
    MINIDUMP_EXCEPTION_INFORMATION info;
    if (g_minidump_write == NULL) return;
    if (g_full_memory_dump)
        file = CreateFileA(g_minidump_path, GENERIC_WRITE, FILE_SHARE_READ,
                           NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    else
        file = CreateFileW(g_player_crash_dump, GENERIC_WRITE, FILE_SHARE_READ,
                           NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        sl_say("  crash dump: cannot create file\n");
        return;
    }
    info.ThreadId = GetCurrentThreadId();
    info.ExceptionPointers = ep;
    info.ClientPointers = FALSE;
    if (g_minidump_write(GetCurrentProcess(), GetCurrentProcessId(), file,
                           g_full_memory_dump
                             ? MiniDumpWithFullMemory | MiniDumpWithThreadInfo
                             : MiniDumpNormal | MiniDumpWithThreadInfo
                               | MiniDumpWithUnloadedModules,
                         &info, NULL, NULL)) {
        if (g_full_memory_dump) {
            sl_say("  full-memory dump: ");
            sl_say(g_minidump_path);
            sl_say("\n");
        } else {
            sl_say("  minidump saved beside this report\n");
        }
    } else {
        sl_say("  crash dump: write failed\n");
    }
    CloseHandle(file);
}

/* A stopped frame pump does not raise a Windows exception, so the exception
 * handler above never runs for the Control-style hang. Snapshot it while the
 * pump is suspended: the dump then includes its stalled stack and memory. */
static void sl_win_dump_hang(void)
{
    HANDLE file;
    char path[600];
    if (g_minidump_write == NULL) return;
    if (g_full_memory_dump) {
        snprintf(path, sizeof path, "%s/hang.dmp", g_run_dir);
        file = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ,
                           NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    } else {
        file = CreateFileW(g_player_hang_dump, GENERIC_WRITE, FILE_SHARE_READ,
                           NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    }
    if (file == INVALID_HANDLE_VALUE) {
        sl_say("  hang dump: cannot create file\n");
        return;
    }
    if (g_minidump_write(GetCurrentProcess(), GetCurrentProcessId(), file,
                           g_full_memory_dump
                             ? MiniDumpWithFullMemory | MiniDumpWithThreadInfo
                             : MiniDumpNormal | MiniDumpWithThreadInfo
                               | MiniDumpWithUnloadedModules,
                         NULL, NULL, NULL)) {
        if (g_full_memory_dump) {
            sl_say("  full-memory hang dump: ");
            sl_say(path);
            sl_say("\n");
        } else {
            sl_say("  hang minidump saved beside this report\n");
        }
    } else {
        sl_say("  hang dump: write failed\n");
    }
    CloseHandle(file);
}
#endif
static volatile int   g_main_tid_set;    /* 0 until the id above is recorded */

static void sl_win_mark_main_thread(void)
{
    g_main_tid = GetCurrentThreadId();
    g_main_tid_set = 1;                  /* after the id, so a reader sees both */
}

/* Decimal, because every tool a reader would compare a thread id with - a
 * debugger's thread list, Task Manager - prints it in decimal. Hand formatted
 * for the same reason sl_say_hex is: no stdio, no allocation and no locale on
 * the fault path. The buffer holds any 32-bit value: ten digits, a newline and
 * a terminator inside 32 bytes. */
static void sl_say_dec(const char *label, unsigned long v)
{
    char b[32];
    int i = (int) sizeof b - 1;
    b[i--] = 0;
    b[i--] = '\n';
    if (v == 0)
        b[i--] = '0';
    while (v > 0) { b[i--] = (char) ('0' + (int) (v % 10UL)); v /= 10UL; }
    sl_say(label);
    sl_say(&b[i + 1]);
}

/* The three lines, written as a boundary that TAKES its inputs rather than
 * reading them, so the three outcomes - a fault on main, a fault on another
 * thread, and an unrecorded main id - can each be exercised off the fault
 * path, where a real access violation cannot be staged safely. */
static void sl_win_say_thread_identity(unsigned long faulting,
                                       unsigned long main_id, int have_main)
{
    sl_say_dec("  faulting thread id: ", faulting);
    if (!have_main) {
        sl_say("  main thread id: UNKNOWN\n");
        sl_say("  faulting thread is main: UNKNOWN\n");
        return;
    }
    sl_say_dec("  main thread id: ", main_id);
    sl_say(faulting == main_id ? "  faulting thread is main: yes\n"
                               : "  faulting thread is main: no\n");
}

/* ---- WHERE THE FAULTING THREAD BEGAN, AND WHICH IMAGES ARE MAPPED ----------
 *
 * WHAT WAS MISSING. The thread lines above say WHETHER the faulting thread is
 * the one that entered main. When it is not, the report still cannot say what
 * that thread is: an id is a number the kernel hands out, and names nothing.
 * The thread's start routine does - the address its creator passed to the
 * thread-creation call - and the image that address lies in says which code
 * the thread was created to run.
 *
 * HOW THE START ADDRESS IS READ. NtQueryInformationThread with the
 * ThreadQuerySetWin32StartAddress class "returns the start address of the
 * thread" into a PVOID-sized buffer (Microsoft Learn, NtQueryInformationThread,
 * winternl.h). The class is entry 9 of THREADINFOCLASS, counted from
 * ThreadBasicInformation = 0 in the toolchain's own declaration
 * (mingw32 include/winternl.h and include/ddk/ntddk.h); the value is spelled
 * here because the enum's declaration is not included by this file. The
 * function has no import library, so it is resolved from ntdll ONCE, in main,
 * early in main, before this program initialises its graphics backend,
 * installs the fault handler or creates any thread of its own. That is the
 * only ordering this program controls: the runtime or a library may already
 * run threads it does not know about. The resolution takes the loader lock
 * and must never happen on the fault path.
 * The handler only calls through the saved pointer, with the current-thread
 * pseudo-handle, which needs no open and no close.
 *
 * WHAT THE IMAGE LINES ARE. For the image at eip and the image holding the
 * start address, the PE file header's TimeDateStamp and the optional header's
 * SizeOfImage and CheckSum, read from the MAPPED headers at the allocation
 * base. They are a LIMITED FINGERPRINT, not a hash of the image's contents:
 * the linker sets them, the loader copies them into the mapping, and they do
 * not change when code bytes do - so different builds can share them, a file
 * can be altered without touching them, and a mapping can be patched at run
 * time. A file on disk whose headers carry the same three values is a
 * candidate for the same linked version, which supports attributing the
 * loaded image to that version; it does not prove that a disassembly of the
 * file shows the exact bytes that were executing. A mismatch does rule the
 * file out.
 *
 * BOUNDARY. A start address says where the thread's routine lives. It does not
 * say who called the creation function, what the thread was doing when it
 * faulted, or why the state it read was bad. A routine inside a library's
 * image is consistent with that library having created the thread and does
 * not prove it; a routine in a system image (a thread-pool worker, for
 * instance) names the pool, not its client. Every failure is reported as an
 * explicit UNKNOWN with its reason, and no line is ever derived from a guess.
 *
 * DISCIPLINE. Same as sl_win_pc_evidence: no allocation, no loader call, no
 * full path; every header and name byte is probed with sl_win_readable first
 * and bounded by the image's own SizeOfImage; static buffers, because this
 * runs on the faulting thread's stack and the handler is not reentrant. */
#define SL_THREAD_QUERY_SET_WIN32_START_ADDRESS 9UL

typedef LONG (NTAPI *sl_win_ntqit_fn)(HANDLE, ULONG, PVOID, ULONG, PULONG);
static sl_win_ntqit_fn g_win_ntqit;      /* NULL until resolved in main */

static void sl_win_resolve_thread_query(void)
{
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    FARPROC p = nt != NULL ? GetProcAddress(nt, "NtQueryInformationThread")
                           : NULL;
    g_win_ntqit = (sl_win_ntqit_fn) (void *) p;
}

/* The export directory's Name, by the same rules as sl_win_pc_evidence:
 * bounded by SizeOfImage, probed byte by byte, refused rather than truncated,
 * refused when not printable ASCII or when it carries a path separator.
 * Returns NULL and fills name on success, or returns the reason it could not. */
static const char *sl_win_export_name(const unsigned char *base,
                                      sl_win_nt_headers *nt,
                                      char *name, unsigned long cap)
{
    const unsigned long max = cap - 1;          /* storable characters */
    unsigned long size, erva, nrva, o;
    IMAGE_EXPORT_DIRECTORY *exp;

    size = (unsigned long) nt->OptionalHeader.SizeOfImage;
    if (nt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_EXPORT)
        return "the image has no export data directory";
    erva = (unsigned long)
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT]
            .VirtualAddress;
    if (erva == 0 || erva >= size || size - erva < sizeof *exp)
        return "the image has no export directory inside its own image";
    exp = (IMAGE_EXPORT_DIRECTORY *) (base + erva);
    if (!sl_win_readable(exp, sizeof *exp))
        return "the export directory is not readable";
    nrva = (unsigned long) exp->Name;
    if (nrva == 0 || nrva >= size)
        return "the image has no export Name";
    for (o = 0; o < max && o < size - nrva; o++) {
        const unsigned char *q = base + nrva + o;
        unsigned c;
        if (!sl_win_readable(q, 1))
            return "the export Name is not readable";
        c = (unsigned) *q;
        if (c == 0)
            break;
        if (c < 0x20 || c >= 0x7f)
            return "the export Name is not printable ASCII";
        if (c == '\\' || c == '/' || c == ':')
            return "the export Name is not a bare file name";
        name[o] = (char) c;
    }
    if (o >= size - nrva)
        return "the export Name runs past the end of the image";
    if (o == 0)
        return "the export Name is empty";
    if (o >= max) {
        const unsigned char *q = base + nrva + o;
        if (!sl_win_readable(q, 1) || *q != 0)
            return "the export Name is longer than the report's name buffer";
    }
    name[o] = 0;
    return NULL;
}

/* One line, "<label>TimeDateStamp .. SizeOfImage .. CheckSum ..", for the image
 * mapped at an allocation base, or "<label>UNKNOWN - <reason>". */
static void sl_win_say_pe_identity(const char *label, const unsigned char *base)
{
    static char b[200];
    sl_win_nt_headers *nt = sl_win_pe_nt(base);

    if (nt == NULL) {
        snprintf(b, sizeof b, "%sUNKNOWN - no readable PE headers at the "
                 "allocation base\n", label);
        sl_say(b);
        return;
    }
    snprintf(b, sizeof b, "%sTimeDateStamp 0x%08lx SizeOfImage 0x%08lx "
             "CheckSum 0x%08lx\n", label,
             (unsigned long) nt->FileHeader.TimeDateStamp,
             (unsigned long) nt->OptionalHeader.SizeOfImage,
             (unsigned long) nt->OptionalHeader.CheckSum);
    sl_say(b);
}

/* The image identity line for the image that holds an address. */
static void sl_win_say_image_at(const char *label, uintptr_t addr)
{
    static char b[200];
    MEMORY_BASIC_INFORMATION mbi;

    if (VirtualQuery((void *) addr, &mbi, sizeof mbi) != sizeof mbi) {
        snprintf(b, sizeof b, "%sUNKNOWN - no region information\n", label);
        sl_say(b);
        return;
    }
    if (mbi.State != MEM_COMMIT || mbi.Type != MEM_IMAGE ||
        mbi.AllocationBase == NULL) {
        snprintf(b, sizeof b, "%sUNKNOWN - the address is not in a committed "
                 "mapped image\n", label);
        sl_say(b);
        return;
    }
    sl_win_say_pe_identity(label, (const unsigned char *) mbi.AllocationBase);
}

/* The four thread-start lines. Takes the query function as an argument - the
 * handler passes the pointer saved in main - so that a missing function, a
 * failing query and a successful one can each be exercised off the fault
 * path. Always writes the same four labels, each with a value or UNKNOWN. */
static void sl_win_say_thread_start(sl_win_ntqit_fn query)
{
    static char b[220];
    static char name[64];
    MEMORY_BASIC_INFORMATION mbi;
    void *start = NULL;
    uintptr_t s;
    const char *why = NULL;

    if (query == NULL) {
        why = "NtQueryInformationThread was not resolved at startup";
        sl_say("  faulting thread start address: UNKNOWN - NtQueryInformationThread "
               "was not resolved at startup\n");
    } else {
        LONG st = query(GetCurrentThread(),
                        (ULONG) SL_THREAD_QUERY_SET_WIN32_START_ADDRESS,
                        &start, (ULONG) sizeof start, NULL);
        if (st < 0) {
            why = "the start-address query failed";
            snprintf(b, sizeof b, "  faulting thread start address: UNKNOWN - "
                     "the query failed with status 0x%08lx\n", (unsigned long) st);
            sl_say(b);
        } else if (start == NULL) {
            why = "the start-address query returned no address";
            sl_say("  faulting thread start address: UNKNOWN - the query returned "
                   "no address\n");
        }
    }
    if (why != NULL) {
        snprintf(b, sizeof b, "  thread start region: UNKNOWN - %s\n", why);
        sl_say(b);
        snprintf(b, sizeof b, "  module at thread start: UNKNOWN - %s\n", why);
        sl_say(b);
        snprintf(b, sizeof b, "  image at thread start: UNKNOWN - %s\n", why);
        sl_say(b);
        return;
    }
    s = (uintptr_t) start;
    sl_say_hex("  faulting thread start address: ", s);
    if (VirtualQuery(start, &mbi, sizeof mbi) != sizeof mbi) {
        sl_say("  thread start region: UNKNOWN - no region information\n");
        sl_say("  module at thread start: UNKNOWN - no region information\n");
        sl_say("  image at thread start: UNKNOWN - no region information\n");
        return;
    }
    if (mbi.AllocationBase != NULL && s >= (uintptr_t) mbi.AllocationBase)
        snprintf(b, sizeof b, "  thread start region: alloc " SL_WIN_ADDR_FMT
                 " offset " SL_WIN_ADDR_FMT " state %s type 0x%lx\n",
                 SL_WIN_ADDR(mbi.AllocationBase),
                 SL_WIN_ADDR(s - (uintptr_t) mbi.AllocationBase),
                 mbi.State == MEM_FREE ? "FREE" :
                 mbi.State == MEM_RESERVE ? "RESERVE" :
                 mbi.State == MEM_COMMIT ? "COMMIT" : "?",
                 (unsigned long) mbi.Type);
    else
        snprintf(b, sizeof b, "  thread start region: alloc " SL_WIN_ADDR_FMT " offset "
                 "UNKNOWN state %s type 0x%lx\n",
                 SL_WIN_ADDR(mbi.AllocationBase),
                 mbi.State == MEM_FREE ? "FREE" :
                 mbi.State == MEM_RESERVE ? "RESERVE" :
                 mbi.State == MEM_COMMIT ? "COMMIT" : "?",
                 (unsigned long) mbi.Type);
    sl_say(b);
    if (mbi.State != MEM_COMMIT || mbi.Type != MEM_IMAGE ||
        mbi.AllocationBase == NULL) {
        sl_say("  module at thread start: UNKNOWN - the start address is not in "
               "a committed mapped image\n");
        sl_say("  image at thread start: UNKNOWN - the start address is not in "
               "a committed mapped image\n");
        return;
    }
    {
        const unsigned char *base = (const unsigned char *) mbi.AllocationBase;
        sl_win_nt_headers *nt = sl_win_pe_nt(base);
        if (nt == NULL) {
            sl_say("  module at thread start: UNKNOWN - no readable PE headers at "
                   "the allocation base\n");
        } else {
            why = sl_win_export_name(base, nt, name, sizeof name);
            if (why != NULL)
                snprintf(b, sizeof b, "  module at thread start: UNKNOWN - %s\n",
                         why);
            else
                snprintf(b, sizeof b, "  module at thread start: %s (PE export "
                         "Name at the allocation base, not the loaded file "
                         "name)\n", name);
            sl_say(b);
        }
        sl_win_say_pe_identity("  image at thread start: ", base);
    }
}

static LONG CALLBACK sl_win_veh(EXCEPTION_POINTERS *ep)
{
    uintptr_t addr;
    uintptr_t pc = SL_WIN_PC(ep->ContextRecord);
    uintptr_t sp = SL_WIN_SP(ep->ContextRecord);
    uintptr_t bp = SL_WIN_BP(ep->ContextRecord);

    if (ep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION)
        return EXCEPTION_CONTINUE_SEARCH;
    addr = (uintptr_t) ep->ExceptionRecord->ExceptionInformation[1];
    if (addr <= 0xffffffffull && sl_pager_fault((unsigned long) addr))
        return EXCEPTION_CONTINUE_EXECUTION;
    sl_say_hex("\nsightline native: ACCESS VIOLATION addr ", addr);
    /* FIRST AFTER THE HEADER, and before any writer that reads foreign memory,
     * because this one cannot fail: the handler's own thread id is a TEB read
     * and the saved id is a plain load. A probe-based writer below that is cut
     * short must not be able to take the thread identity with it.
     *
     * ON THIS PATH ONLY. A pager fault has already returned
     * EXCEPTION_CONTINUE_EXECUTION above and writes nothing, so these lines
     * appear for a genuine unhandled access violation and for nothing else. */
    sl_win_say_thread_identity((unsigned long) GetCurrentThreadId(),
                               (unsigned long) g_main_tid, g_main_tid_set);

    {
        /* ExceptionInformation[0] is the ONE field that distinguishes a bad
         * data access from a jump to a non-code address, and it was never
         * printed. Without it the B-063 report was ambiguous between "read a
         * wild pointer" and "called through one", which are different bugs. */
        unsigned long kind = (unsigned long) ep->ExceptionRecord->ExceptionInformation[0];
        sl_say(kind == 0 ? "  access: READ\n" :
               kind == 1 ? "  access: WRITE\n" :
               kind == 8 ? "  access: EXECUTE - control was transferred to a non-code address\n" :
                           "  access: (unrecognised)\n");
        sl_say_hex("  " SL_WIN_PC_LABEL "    ", pc);
        sl_say_hex("  " SL_WIN_SP_LABEL "    ", sp);
        sl_say_hex("  " SL_WIN_BP_LABEL "    ", bp);
        /* B-139. WHAT WINDOWS SAYS LIVES AT THE FAULT ADDRESS. The Aztec
         * crash read 0x04000000 - an N64 segment address consumed as a host
         * pointer - and the question that decided the diagnosis was whether
         * that page was free, reserved or committed, because the walker's
         * readability probe had accepted it. The kernel's answer costs one
         * VirtualQuery and settles it in the report itself. */
        {
            MEMORY_BASIC_INFORMATION mbi;
            char b[200];
            if (VirtualQuery((void *) addr, &mbi, sizeof mbi) == sizeof mbi) {
                snprintf(b, sizeof b,
                         "  region at addr: base " SL_WIN_ADDR_FMT
                         " alloc " SL_WIN_ADDR_FMT " size 0x%llx"
                         " state %s protect 0x%lx type 0x%lx\n",
                         SL_WIN_ADDR(mbi.BaseAddress),
                         SL_WIN_ADDR(mbi.AllocationBase),
                         (unsigned long long) mbi.RegionSize,
                         mbi.State == MEM_FREE ? "FREE" :
                         mbi.State == MEM_RESERVE ? "RESERVE (not committed - a read faults)" :
                         mbi.State == MEM_COMMIT ? "COMMIT" : "?",
                         (unsigned long) mbi.Protect, (unsigned long) mbi.Type);
                sl_say(b);
            } else {
                sl_say("  region at addr: VirtualQuery failed\n");
            }
        }
        /* AND WHAT WINDOWS SAYS ABOUT THE FAULTING PC. Placed here, directly
         * after the fault's own fields, because this reports on eip - which
         * was printed three lines up and, when it lies outside this image,
         * leaves every frame below it unattributable. See sl_win_pc_evidence
         * for what it writes, what it refuses to write, and its bounds. */
        sl_win_pc_evidence(pc);
        /* AFTER the eip module, so every field above keeps its place: the
         * loaded image's identity at eip, then where the faulting thread
         * began. See sl_win_say_thread_start for the bounds and the meaning. */
        sl_win_say_image_at("  image at " SL_WIN_PC_LABEL ": ", pc);
        sl_win_say_thread_start(g_win_ntqit);
        /* On an EXECUTE fault the target instruction never ran, so the CALL's
         * pushed return address is still sitting exactly at [esp]. That IS the
         * call site - the one thing an Ebp chain cannot give here, because Ebp
         * still belongs to the caller and never became a frame at the target. */
        if (kind == 8) {
            const uintptr_t *return_slot = (const uintptr_t *) sp;
            if (sl_win_readable(return_slot, sizeof *return_slot))
                sl_say_hex("  call site (return address at [" SL_WIN_SP_LABEL "]) ",
                           return_slot[0]);
            else
                sl_say("  call site: [" SL_WIN_SP_LABEL "] unreadable\n");
        }
        sl_win_stack_scan(sp);
    }
#ifdef SL_ALHEAP_TRACE
    sl_alheap_report();
#endif
    sl_report("CRASH", pc, bp);
#ifdef _WIN64
    sl_win_dump_fault(ep);
#endif
    /* Hand it on: the default handler terminates the process, which is the
     * Windows counterpart of re-raising with SIG_DFL. */
    return EXCEPTION_CONTINUE_SEARCH;
}

static HANDLE g_hang_pump;          /* the thread that runs the frame pump */

static DWORD WINAPI sl_win_watchdog(LPVOID arg)
{
    (void) arg;
    for (;;) {
        Sleep(1000);
        if (sl_frames_completed() != g_hang_lastframe) {
            g_hang_lastframe = sl_frames_completed();
            g_hang_stalled = 0;
            continue;
        }
        if (++g_hang_stalled < g_hang_budget) {
            if (g_hang_stalled == 3)
                sl_say("sightline native: frame pump has stalled - hold on, a "
                       "hang report is coming.\n");
            continue;
        }
        sl_say("\nsightline native: HANG - the frame pump stopped advancing.\n");
        sl_say("  Two subsystems spin on `while (1);`: the allocator when a pool"
               " is\n  exhausted (memp.c), and the decompressor when its output"
               " has passed\n  the unread compressed input (zlib.c). The [memp]"
               " and [rzip] sections\n  below tell those apart - do not read the"
               " pc as a pool fault.\n");
        {
            CONTEXT c;
            memset(&c, 0, sizeof c);
            c.ContextFlags = CONTEXT_CONTROL;
            SuspendThread(g_hang_pump);
            if (GetThreadContext(g_hang_pump, &c))
                sl_report("HANG", SL_WIN_PC(&c), SL_WIN_BP(&c));
            else
                sl_report("HANG", 0, 0);
#ifdef _WIN64
            sl_win_dump_hang();
#endif
            ResumeThread(g_hang_pump);
        }
        signal(SIGABRT, SIG_DFL);
        abort();
    }
}
#endif /* _WIN32 */

int main(void)
{
    const char *hang = getenv("SL_HANG_SECONDS");

#ifdef _WIN32
    /* THE THREAD THAT ENTERED MAIN, recorded first, before this program can
     * create a thread of its own, so the fault handler can say whether an
     * access violation was raised on it. See the comment above
     * sl_win_mark_main_thread for why no synchronisation is involved. */
    sl_win_mark_main_thread();
    /* And the start-address query the fault handler calls through, resolved
     * here - before the graphics backend, the fault handler and this
     * program's own threads exist - because resolving it takes the loader
     * lock, which the fault path must never take. Threads started by the
     * runtime or a library are outside this ordering. */
    sl_win_resolve_thread_query();

    /* SDL WINDOWS MAIN - the decision, recorded where it is made.
     *
     * SDL2 on Windows normally redirects main() to SDL_main via SDL2main,
     * which supplies its own WinMain and expects int main(int, char **).
     * This program takes NO command-line arguments, owns its startup ordering
     * deliberately (the window must come up before sl_pager_init reserves the
     * kseg2 window, see below), and depends on stderr reaching a console for
     * every diagnostic it prints.
     *
     * SDL2main fights all three: it changes the entry signature, it takes over
     * startup, and pkg-config pairs it with -mwindows, which detaches the
     * console and silently discards the whole reporting surface this file
     * exists to provide.
     *
     * So: SDL_MAIN_HANDLED, no -lSDL2main, no -mwindows, and this main() stays
     * the true entry point, unchanged from the POSIX build. SDL_SetMainReady()
     * is its required counterpart - without it SDL_InitSubSystem(SDL_INIT_VIDEO)
     * refuses to start, and the failure reads like a video problem rather than
     * a main-handling one. */
    SDL_SetMainReady();

    /* Keep failures on the console rather than on the player's screen. An
     * aborting process otherwise raises Windows Error Reporting, and the hang
     * and crash reporters below both end in abort() - so the one path that
     * runs when something has already gone wrong is exactly the path that
     * would pop a modal dialog. */
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
#endif

    /* Let ANY process of this user attach with gdb, despite ptrace_scope=1.
     * Without it only a parent may attach, so a hung window is a dead end for
     * everyone - which is exactly what happened on 2026-08-25: the game sat
     * spinning at 100% CPU and nothing could read its stack, not even its own
     * instruction pointer via /proc. One syscall, no cost, and it turns
     * "the window is still open" into `gdb -p <pid>`. */
#ifdef PR_SET_PTRACER
    prctl(PR_SET_PTRACER, PR_SET_PTRACER_ANY, 0, 0, 0);
#endif
    sl_run_open();
#ifdef _WIN64
    sl_win_dump_init();
#endif
#ifndef _WIN32
    /* No SIGUSR1 on Windows. F9 still marks, which is the path a person
     * actually uses; only the `kill -USR1` route is unavailable. */
    signal(SIGUSR1, sl_on_mark_signal);
#endif
    sl_crash_open();
#ifdef _WIN32
    /* SL_EARLY_FAULT_DIAG=1 only. HERE, because the crash log is now open and
     * nothing of the graphics stack has run: this is the start of the interval
     * that AddVectoredExceptionHandler(1, sl_win_veh) below does not cover. The
     * observer only observes and always returns CONTINUE_SEARCH, so it changes
     * no exception's disposition; it never calls sl_pager_fault, which could not
     * be reached safely here in any case because sl_pager_init runs later still.
     * Absent or explicitly off: no registration call, no line, no state. */
    (void) sl_early_fault_arm(getenv("SL_EARLY_FAULT_DIAG"),
                              sl_early_fault_platform(),
                              (unsigned long) g_main_tid, g_main_tid_set);
#endif
    sl_shim_configure();
    /* Window FIRST: SDL/X11/GL install their own mappings, and the skeleton's
     * pager reserves address space PROT_NONE while its SIGSEGV handler owns
     * faults. A standalone 32-bit SDL GL window succeeds, so ordering is the
     * difference. */
    if (sl_gfx_init())
        sl_gfx_begin_frame();
#ifdef _WIN32
    /* SL_EARLY_FAULT_DIAG's observer comes OUT immediately before the product
     * handler goes in, so the two never coexist. Once the pager is live the game
     * demand-pages the cartridge by taking access violations inside the kseg2
     * window, which sl_pager_fault handles and continues; an observer still
     * armed would record every one of those as a first-chance event and bury the
     * interesting line under routine paging. A no-op unless the selector armed
     * it, and a removal that fails is reported rather than assumed. */
    (void) sl_early_fault_disarm(sl_early_fault_platform());
    /* First handler in the chain, so the pager sees the fault before SDL or
     * the GL driver installs anything of its own. */
    AddVectoredExceptionHandler(1, sl_win_veh);
#else
    {
        struct sigaction sg = {0};
        sg.sa_sigaction = sl_on_segv;
        sg.sa_flags = SA_SIGINFO;
        sigaction(SIGSEGV, &sg, 0);
    }
#endif
    /* Default ON. It was opt-in before and so was never armed when it was
     * needed. 0 disables. */
    if (hang == NULL || atoi(hang) > 0) {
#ifdef _WIN32
        if (hang != NULL)
            g_hang_budget = (unsigned) atoi(hang);
        g_hang_lastframe = sl_frames_completed();
        /* A real handle on THIS thread: the GetCurrentThread() pseudo-handle
         * means "the calling thread" and would resolve to the watchdog
         * itself once handed across. */
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(),
                        GetCurrentProcess(), &g_hang_pump,
                        0, FALSE, DUPLICATE_SAME_ACCESS);
        CloseHandle(CreateThread(NULL, 0, sl_win_watchdog, NULL, 0, NULL));
#else
        struct sigaction sa = {0};
        if (hang != NULL)
            g_hang_budget = (unsigned) atoi(hang);
        sa.sa_sigaction = sl_on_alarm;
        sa.sa_flags = SA_SIGINFO;
        sigaction(SIGALRM, &sa, 0);
        g_hang_lastframe = sl_frames_completed();
        alarm(1);
#endif
        fprintf(stderr, "sightline native: hang watchdog armed (%u stalled "
                        "seconds)\n", g_hang_budget);
    }
    sl_pager_init();

    /* SL_SELFTEST exercises the diagnostic paths on demand. A reporting system
     * nobody has seen fire is worth very little - the previous one had a hang
     * watchdog that was opt-in, never armed, and therefore never once ran when
     * a hang actually happened. This makes both paths provable in seconds:
     *
     *   SL_SELFTEST=crash   deliberate null write -> the CRASH report
     *   SL_SELFTEST=hang    deliberate spin       -> the HANG report
     *
     * Neither is reachable without the variable set. */
    {
        const char *st = getenv("SL_SELFTEST");
        if (st != NULL && strcmp(st, "crash") == 0) {
            fprintf(stderr, "sightline native: SELFTEST crash\n");
            *(volatile int *) 0 = 1;
        }
        if (st != NULL && strcmp(st, "hang") == 0) {
            fprintf(stderr, "sightline native: SELFTEST hang - spinning\n");
            for (;;) { }
        }
    }

    /* The audio microcode's data tables come out of the user's ROM here, on
     * this thread, before anything can build or run an audio command list
     * (sl_ucode.c). Not derivable = not bootable, with the reason on stderr;
     * exit 3 is the code sl_rom_load already uses for a ROM it cannot open. */
    if (sl_ucode_tables_derive() != 0)
        return 3;

    fprintf(stderr, "sightline native: booting via mainproc\n");
    mainproc(0);
    return 1;
}
