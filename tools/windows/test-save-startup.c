/**
 * test-save-startup.c - the built game's startup against a save it cannot
 * reserve (src/platform/sl_save_lock.h, sl_ultra_shim.c sl_eeprom_init_rw).
 *
 * Runs the real game executable as a player session would be run: the save
 * named by SL_EEPROM_RW, the game's own startup order. Every run is isolated
 * - a scratch save, scratch profile folders, a clean environment block - and
 * SL_ROM names a file that does not exist, so a session that gets past its
 * save stops at the ROM with the shim's "cannot open ROM" exit (3) and never
 * reaches a window or gameplay. That stop is how "startup proceeded" is seen.
 *
 * Proved:
 *   busy     another process holds the save's lock for the game's whole wait:
 *            the game shows its error dialog (read here, then dismissed),
 *            exits SL_SAVE_LOCK_EXIT_BUSY, never reads the save, never
 *            reaches the ROM, and leaves the save byte-identical.
 *   failed   the lock cannot be made (its name is a folder; the save folder
 *            is under a file): dialog with the FAILED wording, no wait,
 *            exit SL_SAVE_LOCK_EXIT_FAILED, same "never got further".
 *   release  the lock is held when the game starts and released inside its
 *            wait: no dialog, the save is read, startup goes on to the ROM.
 *   free     no other holder: no dialog, startup goes on to the ROM.
 *   replay   SL_EEPROM (the read-only trace path) while the lock is HELD
 *            elsewhere: no dialog, no wait, startup goes on to the ROM -
 *            replay neither takes nor needs the lock.
 *
 * Usage: test-save-startup <game.exe> <scratch folder>   (exit 0 = all pass)
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "../../src/platform/sl_save_lock.h"

#define CAP 1024
#define SAVE_SIZE 2048

static int g_checks, g_failed;
static wchar_t g_game[CAP], g_root[CAP], g_gamedir[CAP];

static void ck(int ok, const char *what)
{
    g_checks++;
    if (!ok) g_failed++;
    printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    fflush(stdout);
}

static void path_of(wchar_t *out, const wchar_t *leaf)
{
    swprintf(out, CAP, L"%ls\\%ls", g_root, leaf);
}

static int write_file(const wchar_t *p, const void *b, DWORD n)
{
    HANDLE h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD w = 0;
    BOOL ok;
    if (h == INVALID_HANDLE_VALUE) return 0;
    ok = WriteFile(h, b, n, &w, NULL);
    CloseHandle(h);
    return ok && w == n;
}

static DWORD read_file(const wchar_t *p, void *b, DWORD cap)
{
    HANDLE h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD r = 0;
    if (h == INVALID_HANDLE_VALUE) return 0;
    if (!ReadFile(h, b, cap, &r, NULL)) r = 0;
    CloseHandle(h);
    return r;
}

/* ------------------------------------------------------------ the dialog -- */

struct find { DWORD pid; HWND dlg; int other_visible; };

static BOOL CALLBACK find_window(HWND w, LPARAM lp)
{
    struct find *f = (struct find *) lp;
    DWORD pid = 0;
    wchar_t cls[64];
    GetWindowThreadProcessId(w, &pid);
    if (pid != f->pid || !IsWindowVisible(w)) return TRUE;
    GetClassNameW(w, cls, 64);
    if (wcscmp(cls, L"#32770") == 0) f->dlg = w;
    else f->other_visible = 1;
    return TRUE;
}

struct run {
    DWORD exit_code;
    DWORD elapsed_ms;       /* start to exit */
    DWORD dialog_ms;        /* start to the dialog appearing; 0 if none */
    int dialogs;            /* dialogs seen (each dismissed) */
    int other_window;       /* any other visible window of the game */
    int timed_out;
    wchar_t title[128];
    wchar_t text[1024];
    char err[16384];        /* the game's stderr */
};

/* Environment block for the game: only what Windows itself needs, plus the
 * given SL_ settings - nothing of this process's own environment leaks in
 * (no SL_ROM, SL_WINDOW, SL_EEPROM* or profile folders of the person
 * running the test). */
static wchar_t *make_env(const wchar_t *const *sl)
{
    static wchar_t env[8192];
    wchar_t sysroot[CAP], home[CAP], tmp[CAP], *p = env;
    size_t left = sizeof env / sizeof env[0];
    int i, n;
    GetEnvironmentVariableW(L"SystemRoot", sysroot, CAP);
    path_of(home, L"home");
    path_of(tmp, L"home\\temp");
#define PUT(...) do { n = swprintf(p, left, __VA_ARGS__); p += n + 1; left -= (size_t) n + 1; } while (0)
    PUT(L"SystemRoot=%ls", sysroot);
    PUT(L"WINDIR=%ls", sysroot);
    PUT(L"PATH=%ls;%ls\\System32", g_gamedir, sysroot);
    PUT(L"USERPROFILE=%ls", home);
    PUT(L"LOCALAPPDATA=%ls\\local", home);
    PUT(L"APPDATA=%ls\\roaming", home);
    PUT(L"TEMP=%ls", tmp);
    PUT(L"TMP=%ls", tmp);
    PUT(L"SL_RUN=0");
    PUT(L"SL_CRASH_DIR=%ls\\crash", home);      /* else the game falls back to \tmp on the drive */
    for (i = 0; sl[i] != NULL; i++) PUT(L"%ls", sl[i]);
#undef PUT
    *p = L'\0';
    return env;
}

static int run_game(const wchar_t *const *sl, int timeout_ms, struct run *r)
{
    wchar_t cmd[CAP], errpath[CAP], home[CAP];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE errf;
    DWORD t0, got;

    memset(r, 0, sizeof *r);
    path_of(home, L"home");
    CreateDirectoryW(home, NULL);
    path_of(home, L"home\\temp");
    CreateDirectoryW(home, NULL);
    path_of(home, L"home\\crash");
    CreateDirectoryW(home, NULL);
    path_of(errpath, L"game-stderr.txt");
    errf = CreateFileW(errpath, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (errf == INVALID_HANDLE_VALUE) return 0;
    swprintf(cmd, CAP, L"\"%ls\"", g_game);
    ZeroMemory(&si, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = NULL;
    si.hStdOutput = errf;
    si.hStdError = errf;
    ZeroMemory(&pi, sizeof pi);
    /* as the launcher starts it: no console window */
    if (!CreateProcessW(g_game, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                        make_env(sl), g_root, &si, &pi)) {
        CloseHandle(errf);
        return 0;
    }
    CloseHandle(pi.hThread);
    t0 = GetTickCount();
    {
    HWND last = NULL;
    DWORD seen_at = 0;
    for (;;) {
        struct find f = { pi.dwProcessId, NULL, 0 };
        if (WaitForSingleObject(pi.hProcess, 20) == WAIT_OBJECT_0) break;
        EnumWindows(find_window, (LPARAM) &f);
        if (f.other_visible) r->other_window = 1;
        if (f.dlg != NULL && f.dlg != last) {
            /* a new dialog: read it, then close it as a person would */
            if (r->dialogs == 0) {
                r->dialog_ms = GetTickCount() - t0;
                GetWindowTextW(f.dlg, r->title, 128);
                GetDlgItemTextW(f.dlg, 0xFFFF, r->text, 1024);   /* MessageBox's text control */
            }
            r->dialogs++;
            last = f.dlg;
            seen_at = GetTickCount();
            PostMessageW(f.dlg, WM_CLOSE, 0, 0);
        } else if (f.dlg != NULL && GetTickCount() - seen_at > 500) {
            /* still up: press its button (an MB_OK box answers IDCANCEL too) */
            PostMessageW(f.dlg, WM_COMMAND, IDCANCEL, 0);
            seen_at = GetTickCount();
        }
        if ((int) (GetTickCount() - t0) > timeout_ms) {
            r->timed_out = 1;
            TerminateProcess(pi.hProcess, 99);
            WaitForSingleObject(pi.hProcess, 5000);
            break;
        }
    }
    }
    r->elapsed_ms = GetTickCount() - t0;
    GetExitCodeProcess(pi.hProcess, &r->exit_code);
    CloseHandle(pi.hProcess);
    CloseHandle(errf);
    got = read_file(errpath, r->err, sizeof r->err - 1);
    r->err[got] = '\0';
    {   /* the game's stderr is a text stream: CRLF on Windows */
        char *s = r->err, *d = r->err;
        for (; *s; s++) if (*s != '\r') *d++ = *s;
        *d = '\0';
    }
    return 1;
}

static void report(const char *name, const struct run *r)
{
    printf("  -- %s: exit %lu, %lu ms, dialogs %d (first at %lu ms)%s\n", name,
           (unsigned long) r->exit_code, (unsigned long) r->elapsed_ms, r->dialogs,
           (unsigned long) r->dialog_ms, r->timed_out ? ", TIMED OUT" : "");
    if (r->dialogs) printf("     dialog \"%ls\": %ls\n", r->title, r->text);
}

/* "got past the save": the read line, then the ROM stop */
static int reached_rom(const struct run *r)
{
    return r->exit_code == 3 && strstr(r->err, "sightline native: cannot open ROM") != NULL;
}

static int read_save_line(const struct run *r, const char *save)
{
    char a[CAP + 64], b[CAP + 64];
    snprintf(a, sizeof a, "sightline native: save %s\n", save);
    snprintf(b, sizeof b, "sightline native: new save %s\n", save);
    return strstr(r->err, a) != NULL || strstr(r->err, b) != NULL;
}

static DWORD WINAPI release_later(LPVOID lk)
{
    Sleep(1500);
    sl_save_lock_release((sl_save_lock *) lk);
    return 0;
}

int wmain(int argc, wchar_t **argv)
{
    static unsigned char img[SAVE_SIZE], disk[SAVE_SIZE];
    wchar_t dir[CAP], save[CAP], env1[CAP + 32], lockdir[CAP], blocker[CAP], undersave[CAP], *slash;
    char save_a[CAP], undersave_a[CAP];
    const wchar_t *sl[6];
    sl_save_lock lk;
    struct run r;
    int i;

    if (argc != 3) { fprintf(stderr, "usage: test-save-startup <game.exe> <scratch>\n"); return 2; }
    if (!GetFullPathNameW(argv[1], CAP, g_game, NULL) || !GetFullPathNameW(argv[2], CAP, g_root, NULL)) return 2;
    wcscpy(g_gamedir, g_game);
    slash = wcsrchr(g_gamedir, L'\\');
    if (slash) *slash = L'\0';
    if (GetFileAttributesW(g_game) == INVALID_FILE_ATTRIBUTES) { fprintf(stderr, "no game at %ls\n", g_game); return 2; }
    CreateDirectoryW(g_root, NULL);

    for (i = 0; i < SAVE_SIZE; i++) img[i] = (unsigned char) (i * 7 + 3);
    path_of(dir, L"data");
    CreateDirectoryW(dir, NULL);
    path_of(save, L"data\\eeprom.bin");
    WideCharToMultiByte(CP_ACP, 0, save, -1, save_a, CAP, NULL, NULL);
    write_file(save, img, SAVE_SIZE);
    swprintf(env1, CAP + 32, L"SL_EEPROM_RW=%ls", save);
    sl[0] = env1;
    sl[1] = L"SL_ROM=no-such-rom.z64";
    sl[2] = NULL;

    /* busy: held for longer than the game's whole wait */
    printf("== busy\n");
    ck(sl_save_lock_acquire_w(save, 0, &lk) == SL_SAVE_LOCK_HELD, "busy: another process holds the save's lock");
    ck(run_game(sl, 30000, &r), "busy: the game started");
    report("busy", &r);
    sl_save_lock_release(&lk);
    ck(!r.timed_out && r.exit_code == SL_SAVE_LOCK_EXIT_BUSY, "busy: the game exits with the BUSY status");
    ck(r.dialogs == 1 && wcscmp(r.title, L"Sightline") == 0 && wcsstr(r.text, L"already running with this save") &&
       wcsstr(r.text, save), "busy: one visible error dialog says another Sightline has this save, and names it");
    ck(r.dialog_ms >= SL_SAVE_LOCK_GAME_WAIT_MS - 500, "busy: only after the game's whole wait for the lock");
    ck(strstr(r.err, "in use by another Sightline - the session stops before reading it") != NULL,
       "busy: the stderr line says the session stops");
    ck(!read_save_line(&r, save_a) && !strstr(r.err, "cannot open ROM") && !r.other_window,
       "busy: the save was never read, the ROM never reached, no game window");
    ck(read_file(save, disk, SAVE_SIZE) == SAVE_SIZE && memcmp(disk, img, SAVE_SIZE) == 0,
       "busy: the save is byte-identical");

    /* failed: the lock's name is taken by a folder */
    printf("== failed (lock name is a folder)\n");
    swprintf(lockdir, CAP, L"%ls.lock", save);
    CreateDirectoryW(lockdir, NULL);
    ck(run_game(sl, 30000, &r), "failed: the game started");
    report("failed", &r);
    RemoveDirectoryW(lockdir);
    ck(!r.timed_out && r.exit_code == SL_SAVE_LOCK_EXIT_FAILED, "failed: the game exits with the FAILED status");
    ck(r.dialogs == 1 && wcsstr(r.text, L"cannot reserve its save file") && !wcsstr(r.text, L"already running") &&
       wcsstr(r.text, save), "failed: one dialog with the FAILED wording (not 'already running'), naming the save");
    ck(r.dialog_ms < 3000, "failed: shown at once - no wait for a lock nobody holds");
    ck(strstr(r.err, "not reservable - the session stops before reading it") != NULL &&
       !read_save_line(&r, save_a) && !strstr(r.err, "cannot open ROM") && !r.other_window,
       "failed: stops before the save and the ROM, no game window");
    ck(read_file(save, disk, SAVE_SIZE) == SAVE_SIZE && memcmp(disk, img, SAVE_SIZE) == 0,
       "failed: the save is byte-identical");

    /* failed: the save's folder is under a file */
    printf("== failed (save folder under a file)\n");
    path_of(blocker, L"blocker");
    write_file(blocker, "x", 1);
    path_of(undersave, L"blocker\\data\\eeprom.bin");
    WideCharToMultiByte(CP_ACP, 0, undersave, -1, undersave_a, CAP, NULL, NULL);
    {
        wchar_t env2[CAP + 32];
        const wchar_t *sl2[3];
        swprintf(env2, CAP + 32, L"SL_EEPROM_RW=%ls", undersave);
        sl2[0] = env2; sl2[1] = L"SL_ROM=no-such-rom.z64"; sl2[2] = NULL;
        ck(run_game(sl2, 30000, &r), "failed-path: the game started");
    }
    report("failed-path", &r);
    ck(!r.timed_out && r.exit_code == SL_SAVE_LOCK_EXIT_FAILED && r.dialogs == 1 &&
       wcsstr(r.text, L"cannot reserve its save file") && r.dialog_ms < 3000 &&
       !strstr(r.err, "cannot open ROM") && !r.other_window,
       "failed-path: FAILED dialog at once, FAILED status, no further");

    /* release: held at start, released inside the game's wait */
    printf("== release\n");
    {
        HANDLE t;
        ck(sl_save_lock_acquire_w(save, 0, &lk) == SL_SAVE_LOCK_HELD, "release: the lock is held as the game starts");
        t = CreateThread(NULL, 0, release_later, &lk, 0, NULL);
        ck(run_game(sl, 60000, &r), "release: the game started");
        if (t) { WaitForSingleObject(t, 10000); CloseHandle(t); }
        sl_save_lock_release(&lk);
    }
    report("release", &r);
    ck(!r.timed_out && r.dialogs == 0 && !r.other_window, "release: no dialog");
    ck(read_save_line(&r, save_a) && reached_rom(&r) && r.elapsed_ms >= 1400,
       "release: once the lock is free the game reads the save and starts up (to the ROM)");

    /* free: nobody holds it */
    printf("== free\n");
    ck(run_game(sl, 60000, &r), "free: the game started");
    report("free", &r);
    ck(!r.timed_out && r.dialogs == 0 && read_save_line(&r, save_a) && reached_rom(&r),
       "free: no dialog; the save is read and startup goes on (to the ROM)");

    /* replay: the read-only path, with the save's lock HELD elsewhere */
    printf("== replay (SL_EEPROM)\n");
    {
        wchar_t env3[CAP + 32];
        char line[CAP + 64];
        const wchar_t *sl3[3];
        write_file(save, img, SAVE_SIZE);
        swprintf(env3, CAP + 32, L"SL_EEPROM=%ls", save);
        sl3[0] = env3; sl3[1] = L"SL_ROM=no-such-rom.z64"; sl3[2] = NULL;
        ck(sl_save_lock_acquire_w(save, 0, &lk) == SL_SAVE_LOCK_HELD, "replay: the save's lock is held elsewhere");
        ck(run_game(sl3, 60000, &r), "replay: the game started");
        sl_save_lock_release(&lk);
        report("replay", &r);
        snprintf(line, sizeof line, "sightline native: eeprom image %s\n", save_a);
        ck(!r.timed_out && r.dialogs == 0 && strstr(r.err, line) != NULL && reached_rom(&r),
           "replay: no dialog; the image is read and startup goes on (to the ROM)");
        ck(r.elapsed_ms < SL_SAVE_LOCK_GAME_WAIT_MS - 1000 && !strstr(r.err, "session stops"),
           "replay: it did not wait for, or refuse over, the held lock");
        ck(read_file(save, disk, SAVE_SIZE) == SAVE_SIZE && memcmp(disk, img, SAVE_SIZE) == 0,
           "replay: the save is byte-identical (read-only)");
    }

    printf("save startup: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
