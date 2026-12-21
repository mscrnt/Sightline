/* Isolated checks for the launcher's settings pages, its writes to the
 * game's config.ini and its layout at desktop scales. Includes the
 * implementation so the static helpers can be exercised without running the
 * game. Every file it touches lives under the scratch folder named by
 * argv[1]; the installed builds' player folders are resolved as paths and
 * never created, read or written, and nothing reaches the registry.
 * tools/windows/test-launcher-options.ps1 builds and runs it per variant. */
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* A stand-in for CreateProcessW, for the start_game checks. Every
 * CreateProcessW below - the launcher's and this file's - comes here; it
 * passes straight to the real function unless a check has armed it. Armed,
 * it records the call and follows a plan per call: pass to the real
 * function, fail, rewrite the command-line buffer it was given and then
 * fail (CreateProcessW is documented to modify that buffer), or report a
 * start without starting anything. Defined before the launcher is included,
 * so its own call still reaches the real CreateProcessW. */
enum { CP_REAL, CP_FAIL, CP_REWRITE_FAIL, CP_FAKE_START };
static int g_cp_armed, g_cp_calls, g_cp_plan[2];
static wchar_t g_cp_text[2][512];
static const wchar_t *g_cp_buffer[2];
static DWORD g_cp_flags[2], g_cp_cb[2], g_cp_start_flags[2];
static BOOL g_cp_inherit[2];
static int g_cp_list[2], g_cp_nul[2];

static BOOL WINAPI test_create_process(LPCWSTR app, LPWSTR cmd, LPSECURITY_ATTRIBUTES pa,
                                       LPSECURITY_ATTRIBUTES ta, BOOL inherit, DWORD flags,
                                       LPVOID env, LPCWSTR dir, LPSTARTUPINFOW si,
                                       LPPROCESS_INFORMATION pi)
{
    int n, plan;
    if (!g_cp_armed) return CreateProcessW(app, cmd, pa, ta, inherit, flags, env, dir, si, pi);
    n = g_cp_calls++;
    if (n >= 2) { SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
    plan = g_cp_plan[n];
    g_cp_buffer[n] = cmd;
    lstrcpynW(g_cp_text[n], cmd ? cmd : L"", 512);
    g_cp_flags[n] = flags;
    g_cp_inherit[n] = inherit;
    g_cp_cb[n] = si->cb;
    g_cp_start_flags[n] = si->dwFlags;
    g_cp_list[n] = (flags & EXTENDED_STARTUPINFO_PRESENT) && si->cb == sizeof(STARTUPINFOEXW) &&
                   ((STARTUPINFOEXW *) si)->lpAttributeList != NULL;
    {   /* all three standard handles one open character device, not a console */
        DWORD mode;
        g_cp_nul[n] = (si->dwFlags & STARTF_USESTDHANDLES) && si->hStdError &&
                      si->hStdError != INVALID_HANDLE_VALUE &&
                      si->hStdInput == si->hStdError && si->hStdOutput == si->hStdError &&
                      GetFileType(si->hStdError) == FILE_TYPE_CHAR &&
                      !GetConsoleMode(si->hStdError, &mode);
    }
    if (plan == CP_REAL) return CreateProcessW(app, cmd, pa, ta, inherit, flags, env, dir, si, pi);
    if (plan == CP_REWRITE_FAIL && cmd) {
        size_t k, len = wcslen(cmd);
        for (k = 0; k < len; k++) cmd[k] = L'X';
        cmd[len / 2] = L'\0';
    }
    if (plan == CP_FAKE_START) {
        ZeroMemory(pi, sizeof *pi);
        pi->dwProcessId = 4242;
        return TRUE;
    }
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}
#define CreateProcessW test_create_process

#define wWinMain launcher_program_entry
#include "sightline_launcher.c"

static int g_fail, g_checks;
static void ck(int cond, const char *what)
{
    g_checks++;
    if (!cond) { g_fail++; printf("  FAIL  %s\n", what); }
}

static wchar_t g_box[512];
static int g_boxes;
static int WINAPI test_box(HWND w, LPCWSTR text, LPCWSTR caption, UINT type)
{
    (void)w; (void)caption;
    g_boxes++;
    swprintf(g_box, 512, L"%ls", text);
    return (type & MB_YESNO) ? IDYES : IDOK;
}

static wchar_t g_root[PATH_CAP];
static void build_save(unsigned char *img, const int order[4]);
static void oracle_seal(unsigned char *block, size_t size);

static void fixture(const wchar_t *name, wchar_t *out)
{
    join(out, PATH_CAP, g_root, name);
}

static int put_bytes(const wchar_t *path, const void *bytes, size_t n)
{
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD written = 0;
    int ok;
    if (h == INVALID_HANDLE_VALUE) return 0;
    ok = n == 0 || (WriteFile(h, bytes, (DWORD)n, &written, NULL) && written == n);
    CloseHandle(h);
    return ok;
}

static size_t get_bytes(const wchar_t *path, char *buf, size_t cap)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    DWORD got = 0;
    if (h == INVALID_HANDLE_VALUE) { buf[0] = '\0'; return (size_t)-1; }
    if (!ReadFile(h, buf, (DWORD)(cap - 1), &got, NULL)) got = 0;
    CloseHandle(h);
    buf[got] = '\0';
    return got;
}

/* A whole save image (get_bytes keeps a byte for its terminator). */
static size_t get_save(const wchar_t *path, unsigned char *buf)
{
    static char tmp[LSAVE_FILE_SIZE + 1];
    size_t n = get_bytes(path, tmp, sizeof tmp);
    memcpy(buf, tmp, LSAVE_FILE_SIZE);
    return n;
}
static int count_of(const char *hay, const char *needle)
{
    int n = 0;
    const char *p = hay;
    size_t len = strlen(needle);
    while ((p = strstr(p, needle)) != NULL) { n++; p += len; }
    return n;
}

static int bare_lf(const char *text)
{
    const char *p;
    for (p = text; *p; p++)
        if (*p == '\n' && (p == text || p[-1] != '\r')) return 1;
    return 0;
}

static int temp_files_left(void)
{
    wchar_t pattern[PATH_CAP];
    WIN32_FIND_DATAW found;
    HANDLE h;
    int n = 0;
    join(pattern, PATH_CAP, g_root, L"*.tmp");
    h = FindFirstFileW(pattern, &found);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do n++; while (FindNextFileW(h, &found));
    FindClose(h);
    return n;
}

static const struct row_def *row_for(int setting)
{
    int r;
    for (r = 0; r < ROW_COUNT; r++)
        if (g_rows[r].setting == setting && g_rows[r].kind != RK_HEAD && g_rows[r].kind != RK_NOTE)
            return &g_rows[r];
    return NULL;
}

static const char *bind_token(int action, int device, int slot, char *buf)
{
    return sl_bindings_source_token(sl_bindings_get(action, device, slot), buf, 32);
}

/* ------------------------------------------------------------ the store -- */

static void test_store_roundtrip(void)
{
    wchar_t path[PATH_CAP];
    static char text[LAUNCHER_STORE_CAP];
    char tok[32];
    const char input[] =
        "# a hand comment\r\n"
        "version=1\r\n"
        "custom_unknown=keep me\r\n"
        "look_updown=1\r\n"
        "mouse_sensitivity=abc\r\n"
        "render_fps=144\r\n"
        "bind.fire.kbm.2=key:G\r\n"
        "bind.unknown_action.kbm.1=key:H\r\n"
        "render_fps=60\r\n"
        "window_mode=2\r\n"
        "presentation = 0 \r\n"
        "crouch_mode = 0\r\n";
    struct { int id, value; } want[] = {
        { SL_SET_LOOK_UPDOWN, 0 }, { SL_SET_AIM_CONTROL, 1 }, { SL_SET_MOUSE_INVERT_Y, 1 },
        { SL_SET_SPRINT_ENABLED, 1 }, { SL_SET_ASPECT_RATIO, 3 },
        { SL_SET_MOUSE_SENSITIVITY, 150 }, { SL_SET_SCOPED_MOUSE_SENSITIVITY, 50 },
        { SL_SET_PAD_STICK_LAYOUT, 2 }, { SL_SET_PAD_LOOK_SENSITIVITY, 125 },
        { SL_SET_PAD_LOOK_DEADZONE, 20 }, { SL_SET_PAD_MOVE_DEADZONE, 5 },
        { SL_SET_CROUCH_MODE, 1 }, { SL_SET_SPRINT_MODE, 1 }, { SL_SET_WINDOW_MODE, 0 },
        { SL_SET_WINDOW_WIDTH, 1280 }, { SL_SET_WINDOW_HEIGHT, 720 },
        { SL_SET_FULLSCREEN_WIDTH, 1920 }, { SL_SET_FULLSCREEN_HEIGHT, 1080 },
        { SL_SET_VSYNC, 1 }, { SL_SET_WORLD_DETAIL, 1 }, { SL_SET_RENDER_FPS, -1 },
        { SL_SET_SHOW_FPS, 1 }, { SL_SET_OPTIMIZED_RENDERING, 0 }, { SL_SET_WEAPON_WHEEL_MODE, 1 },
        { SL_SET_MASTER_VOLUME, 40 },
    };
    size_t i, len;
    int fov_v;

    fixture(L"roundtrip.ini", path);
    ck(put_bytes(path, input, strlen(input)), "roundtrip: fixture written");
    ck(launcher_store_load(path) == LAUNCHER_STORE_OK, "roundtrip: load");
    ck(!launcher_store_dirty(), "roundtrip: nothing dirty straight after load");
    ck(sl_settings_get(SL_SET_LOOK_UPDOWN) == 1, "roundtrip: look_updown read 1");
    ck(sl_settings_get(SL_SET_MOUSE_SENSITIVITY) == 100, "roundtrip: malformed mouse_sensitivity reads its default 100");
    ck(sl_settings_get(SL_SET_RENDER_FPS) == 60, "roundtrip: duplicate render_fps - the last line wins (the game's parser)");
    ck(sl_settings_get(SL_SET_WINDOW_MODE) == 2, "roundtrip: window_mode read 2");
    ck(strcmp(bind_token(SL_ACT_FIRE, SL_BIND_KBM, 1, tok), "key:G") == 0, "roundtrip: bind.fire.kbm.2 read through the registry");

    /* every config-backed key the pages show, to a non-default value */
    for (i = 0; i < sizeof want / sizeof want[0]; i++) sl_settings_set(want[i].id, want[i].value);
    sl_fov_h16_set(100);
    fov_v = sl_settings_get(SL_SET_FOV_VERTICAL);
    toggle_flip(NULL, row_for(SL_SET_WEAPON_WHEEL));
    ck(sl_settings_get(SL_SET_WEAPON_WHEEL) == 1, "roundtrip: weapon_wheel on through the page's toggle");
    /* the table's own refusals */
    sl_settings_set(SL_SET_MOUSE_SENSITIVITY, 305);
    sl_settings_set(SL_SET_PAD_LOOK_SENSITIVITY, 20);
    sl_settings_set(SL_SET_FOV_VERTICAL, 3000);
    sl_settings_set(SL_SET_PAD_LOOK_DEADZONE, 41);
    ck(sl_settings_get(SL_SET_MOUSE_SENSITIVITY) == 150 && sl_settings_get(SL_SET_PAD_LOOK_SENSITIVITY) == 125 &&
       sl_settings_get(SL_SET_FOV_VERTICAL) == fov_v && sl_settings_get(SL_SET_PAD_LOOK_DEADZONE) == 20,
       "roundtrip: out-of-range values refused by the game's table");
    ck(launcher_store_dirty(), "roundtrip: dirty after edits");
    ck(launcher_store_commit(path) == LAUNCHER_STORE_OK, "roundtrip: commit");
    len = get_bytes(path, text, sizeof text);
    ck(len != (size_t)-1, "roundtrip: file read back");
    {
        static const char head[] = "# a hand comment\r\nversion=1\r\ncustom_unknown=keep me\r\n"
                                   "look_updown=0\r\nmouse_sensitivity=150\r\n";
        ck(strncmp(text, head, strlen(head)) == 0,
           "roundtrip: comment, version and unknown key kept byte for byte; changed rows rewritten in place");
    }
    ck(strstr(text, "bind.unknown_action.kbm.1=key:H\r\n") != NULL, "roundtrip: unknown bind line kept");
    ck(strstr(text, "bind.fire.kbm.2=key:G\r\n") != NULL, "roundtrip: untouched bind line kept");
    ck(strstr(text, "mouse_sensitivity=abc") == NULL, "roundtrip: the malformed row is replaced by the new value");
    ck(count_of(text, "render_fps=-1\r\n") == 2 && strstr(text, "render_fps=144") == NULL &&
       strstr(text, "render_fps=60") == NULL, "roundtrip: a duplicated key is rewritten at every occurrence");
    ck(strstr(text, "vsync=1\r\n") && strstr(text, "pad_stick_layout=2\r\n") &&
       strstr(text, "weapon_wheel=1\r\n") && strstr(text, "weapon_wheel_mode=1\r\n") &&
       strstr(text, "fullscreen_width=1920\r\n") && strstr(text, "optimized_rendering=0\r\n") &&
       strstr(text, "master_volume=40\r\n"),
       "roundtrip: changed keys not in the file are appended");
    ck(!bare_lf(text), "roundtrip: a CRLF file stays CRLF");
    ck(strstr(text, "presentation = 0 \r\n") != NULL && strstr(text, "presentation=") == NULL,
       "roundtrip: an untouched row keeps its own spelling, byte for byte");
    ck(strstr(text, "crouch_mode = 0") == NULL && count_of(text, "crouch_mode=1\r\n") == 1,
       "roundtrip: a changed row written with spaces is replaced where it stands, not duplicated");
    ck(strstr(text, "wheel_slot_1") == NULL &&
       strstr(text, "pad_button_layout=") == NULL,
       "roundtrip: untouched keys absent from the file are not added");
    ck(!launcher_store_dirty(), "roundtrip: clean after commit");
    ck(temp_files_left() == 0, "roundtrip: no temporary file left");

    /* the game's own parser reads back what the launcher wrote */
    ck(launcher_store_load(path) == LAUNCHER_STORE_OK, "roundtrip: reload");
    for (i = 0; i < sizeof want / sizeof want[0]; i++) {
        char what[96];
        snprintf(what, sizeof what, "roundtrip: %s reads back %d", launcher_store_row_key(want[i].id), want[i].value);
        ck(sl_settings_get(want[i].id) == want[i].value, what);
    }
    ck(sl_settings_get(SL_SET_FOV_VERTICAL) == fov_v && sl_fov_h16_displayed() == 100,
       "roundtrip: field of view reads back as 100 degrees (16:9 horizontal)");
    ck(sl_settings_get(SL_SET_WEAPON_WHEEL) == 1, "roundtrip: weapon_wheel reads back on");
}

static void test_store_bounds(void)
{
    const struct row_def *ms = row_for(SL_SET_MOUSE_SENSITIVITY), *ps = row_for(SL_SET_PAD_LOOK_SENSITIVITY);
    const struct row_def *dz = row_for(SL_SET_PAD_MOVE_DEADZONE), *fov = row_for(SP_FOV);
    const struct row_def *fps = row_for(SP_RENDER_FPS), *stick = row_for(SP_STICK);
    int i, seen[16], n = 0, v;
    launcher_store_reset();
    ck(launcher_store_row_default(SL_SET_MOUSE_SENSITIVITY) == 100 && launcher_store_row_lo(SL_SET_MOUSE_SENSITIVITY) == 10 &&
       launcher_store_row_hi(SL_SET_MOUSE_SENSITIVITY) == 300, "bounds: mouse sensitivity 10..300, default 100 (the game's row)");
    ck(launcher_store_row_default(SL_SET_PAD_LOOK_DEADZONE) == 15 && launcher_store_row_hi(SL_SET_PAD_LOOK_DEADZONE) == 40,
       "bounds: look deadzone 0..40, default 15");
    ck(launcher_store_row_default(SL_SET_OPTIMIZED_RENDERING) == 1, "bounds: optimized rendering defaults on");
    ck(launcher_store_row_lo(SL_SET_RENDER_FPS) == -1 && launcher_store_row_hi(SL_SET_RENDER_FPS) == 1000,
       "bounds: render_fps -1..1000");
    for (i = 0; i < 40; i++) step_move(NULL, ms, +1);
    ck(sl_settings_get(SL_SET_MOUSE_SENSITIVITY) == 300, "bounds: mouse sensitivity steps stop at 300");
    for (i = 0; i < 40; i++) step_move(NULL, ms, -1);
    ck(sl_settings_get(SL_SET_MOUSE_SENSITIVITY) == 10, "bounds: and at 10");
    step_move(NULL, ps, -1);
    ck(sl_settings_get(SL_SET_PAD_LOOK_SENSITIVITY) == 95, "bounds: look sensitivity steps by 5");
    for (i = 0; i < 50; i++) step_move(NULL, dz, -1);
    ck(sl_settings_get(SL_SET_PAD_MOVE_DEADZONE) == 0, "bounds: move deadzone stops at 0");
    step_set_fraction(NULL, ms, 0.5);
    ck(sl_settings_get(SL_SET_MOUSE_SENSITIVITY) == 160, "bounds: a bar click at the middle snaps to the 10 grid (160)");
    step_set_fraction(NULL, fov, 1.0);
    ck(sl_fov_h16_displayed() == SL_FOV_H16_MAX, "bounds: field of view bar end is 110");
    for (i = 0; i < 80; i++) step_move(NULL, fov, -1);
    ck(sl_fov_h16_displayed() == SL_FOV_H16_MIN, "bounds: field of view steps stop at 60");
    sl_fov_h16_set(SL_FOV_H16_DEFAULT);
    ck(sl_settings_get(SL_SET_FOV_VERTICAL) == 6000, "bounds: 91 degrees stores the exact original 60.00 vertical");
    v = sl_settings_get(SL_SET_RENDER_FPS);
    for (i = 0; i < 16; i++) {
        seen[n++] = sl_settings_get(SL_SET_RENDER_FPS);
        step_move(NULL, fps, +1);
        if (sl_settings_get(SL_SET_RENDER_FPS) == v) break;
    }
    ck(n == 8 && seen[0] == 0 && seen[1] == 30 && seen[6] == 240 && seen[7] == -1,
       "bounds: frame rate walks the game's list ORIGINAL 30 60 120 144 165 240 UNLIMITED and wraps");
    for (i = 0; i < 5; i++) step_move(NULL, stick, +1);
    ck(sl_settings_get(SL_SET_PAD_STICK_LAYOUT) == 1, "bounds: stick layout wraps through its four layouts");

    /* MASTER VOLUME: the row's range and step come from the game's own table,
     * so the launcher and the two in-game surfaces step the same grid between
     * the same ends. It is a PERCENT row, and the default is FULL - the value
     * at which an existing player hears exactly what they heard before. */
    {
        const struct row_def *mv = row_for(SL_SET_MASTER_VOLUME);
        wchar_t shown[64];
        double frac = -1.0;
        ck(launcher_store_row_default(SL_SET_MASTER_VOLUME) == SL_MASTER_VOLUME_MAX &&
           launcher_store_row_lo(SL_SET_MASTER_VOLUME) == 0 &&
           launcher_store_row_hi(SL_SET_MASTER_VOLUME) == 100,
           "bounds: master volume 0..100, default FULL (the game's row)");
        ck(mv != NULL && mv->step == SL_MASTER_VOLUME_STEP,
           "bounds: master volume steps by the row's own step");
        step_text(NULL, mv, shown, 64, &frac);
        ck(wcscmp(shown, L"100% (default)") == 0 && frac > 0.999,
           "bounds: master volume shows a full percent and a full bar by default");
        for (i = 0; i < 40; i++) step_move(NULL, mv, -1);
        ck(sl_settings_get(SL_SET_MASTER_VOLUME) == 0, "bounds: master volume steps down to 0 and stops");
        step_text(NULL, mv, shown, 64, &frac);
        ck(wcscmp(shown, L"0%") == 0 && frac < 0.001,
           "bounds: at 0 it shows 0% with an empty bar and is not called the default");
        for (i = 0; i < 40; i++) step_move(NULL, mv, +1);
        ck(sl_settings_get(SL_SET_MASTER_VOLUME) == 100, "bounds: and back up to 100 and stops");
        step_set_fraction(NULL, mv, 0.5);
        ck(sl_settings_get(SL_SET_MASTER_VOLUME) == 50, "bounds: a bar click at the middle is 50%");
        step_move(NULL, mv, -1);
        ck(sl_settings_get(SL_SET_MASTER_VOLUME) == 50 - SL_MASTER_VOLUME_STEP,
           "bounds: one step down from the middle");
    }
}

static void test_store_lf_and_empty(void)
{
    wchar_t path[PATH_CAP];
    static char text[LAUNCHER_STORE_CAP];
    const char lf[] = "version=1\nsprint_enabled=0\nunknown=1";
    fixture(L"lf.ini", path);
    put_bytes(path, lf, strlen(lf));
    ck(launcher_store_load(path) == LAUNCHER_STORE_OK, "lf: load");
    sl_settings_set(SL_SET_SPRINT_ENABLED, 1);
    sl_settings_set(SL_SET_VSYNC, 1);
    ck(launcher_store_commit(path) == LAUNCHER_STORE_OK, "lf: commit");
    get_bytes(path, text, sizeof text);
    ck(strcmp(text, "version=1\nsprint_enabled=1\nunknown=1\nvsync=1\n") == 0,
       "lf: an LF file stays LF; a last line without an ending gets one before the appended row");

    fixture(L"missing.ini", path);
    DeleteFileW(path);
    ck(launcher_store_load(path) == LAUNCHER_STORE_OK, "missing: a missing file loads as the defaults");
    ck(sl_settings_get(SL_SET_OPTIMIZED_RENDERING) == 1 && sl_settings_get(SL_SET_MOUSE_SENSITIVITY) == 100,
       "missing: defaults in force");
    ck(launcher_store_commit(path) == LAUNCHER_STORE_OK && GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES,
       "missing: nothing changed, nothing created");
    sl_settings_set(SL_SET_SHOW_FPS, 1);
    ck(launcher_store_commit(path) == LAUNCHER_STORE_OK, "missing: commit creates the file");
    get_bytes(path, text, sizeof text);
    ck(strcmp(text, "version=1\r\nshow_fps=1\r\n") == 0, "missing: a new file holds the version and the changed row only");
}

static void test_store_guards(void)
{
    wchar_t path[PATH_CAP];
    static char text[LAUNCHER_STORE_CAP], before[LAUNCHER_STORE_CAP];
    static char big[LAUNCHER_STORE_CAP + 16];
    const char base[] = "version=1\r\nsprint_enabled=0\r\n";
    const char outside[] = "version=1\r\nsprint_enabled=0\r\nvsync=1\r\n";
    FILETIME t0, t1;
    HANDLE h;

    fixture(L"guards.ini", path);
    put_bytes(path, base, strlen(base));
    ck(launcher_store_load(path) == LAUNCHER_STORE_OK, "guards: load");
    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    GetFileTime(h, NULL, NULL, &t0);
    CloseHandle(h);
    Sleep(20);
    ck(launcher_store_commit(path) == LAUNCHER_STORE_OK, "guards: commit with nothing changed");
    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    GetFileTime(h, NULL, NULL, &t1);
    CloseHandle(h);
    ck(CompareFileTime(&t0, &t1) == 0, "guards: nothing changed - the file is not written");

    /* another writer between load and commit */
    sl_settings_set(SL_SET_SPRINT_ENABLED, 1);
    put_bytes(path, outside, strlen(outside));
    ck(launcher_store_commit(path) == LAUNCHER_STORE_CHANGED_OUTSIDE, "guards: a file changed since load is refused");
    get_bytes(path, text, sizeof text);
    ck(strcmp(text, outside) == 0, "guards: the newer file is left exactly as the other writer left it");

    /* the replace fails: a read-only config */
    ck(launcher_store_load(path) == LAUNCHER_STORE_OK && sl_settings_get(SL_SET_VSYNC) == 1, "guards: reload sees the other writer's vsync");
    sl_settings_set(SL_SET_SPRINT_ENABLED, 1);
    SetFileAttributesW(path, FILE_ATTRIBUTE_READONLY);
    ck(launcher_store_commit(path) == LAUNCHER_STORE_WRITE_FAILED, "guards: a replace that fails reports WRITE_FAILED");
    SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
    get_bytes(path, text, sizeof text);
    ck(strcmp(text, outside) == 0, "guards: the original is intact after the failed replace");
    ck(temp_files_left() == 0, "guards: the temporary file is removed after the failed replace");
    ck(launcher_store_dirty(), "guards: the change is still pending after a failure");

    /* a file another process holds exclusively */
    h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    ck(launcher_store_commit(path) == LAUNCHER_STORE_READ_FAILED, "guards: an exclusively held file cannot be read; nothing is written");
    CloseHandle(h);
    get_bytes(path, before, sizeof before);
    ck(strcmp(before, outside) == 0, "guards: the held file is unchanged");
    ck(launcher_store_commit(path) == LAUNCHER_STORE_OK, "guards: the same commit succeeds once the file is free");
    get_bytes(path, text, sizeof text);
    ck(strcmp(text, "version=1\r\nsprint_enabled=1\r\nvsync=1\r\n") == 0, "guards: and writes only the changed row");

    memset(big, '#', LAUNCHER_STORE_CAP + 8);
    fixture(L"big.ini", path);
    put_bytes(path, big, LAUNCHER_STORE_CAP + 8);
    ck(launcher_store_load(path) == LAUNCHER_STORE_TOO_LARGE, "guards: a file over the cap is refused, not truncated");
}

/* --------------------------------------------------------- bindings -- */

static void key_msg(struct launcher_state *s, MSG *m, UINT scan, int extended)
{
    ZeroMemory(m, sizeof *m);
    m->hwnd = s->window;
    m->message = WM_KEYDOWN;
    m->lParam = (LPARAM)(((LONG)scan << 16) | ((LONG)extended << 24) | 1);
}

static void test_bindings(struct launcher_state *s)
{
    wchar_t path[PATH_CAP];
    static char text[LAUNCHER_STORE_CAP];
    char tok[32];
    MSG m;
    int a, d, k, same;
    sl_bind_source before[SL_ACT_COUNT][SL_BIND_DEVICES][SL_BIND_SLOTS];

    /* a recorded preset the lines do not spell: the game's load reads it as
     * CUSTOM (and rewrites that itself); the launcher shows the same and has
     * nothing of its own to write */
    fixture(L"stale-layout.ini", path);
    put_bytes(path, "version=1\r\npad_button_layout=1\r\n", 32);
    ck(launcher_store_load(path) == LAUNCHER_STORE_OK, "bind: stale layout loads");
    ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_CUSTOM, "bind: a recorded SOUTHPAW without its lines reads CUSTOM, as in the game");
    ck(!launcher_store_dirty(), "bind: the load's own normalisation is not a launcher change");

    fixture(L"bindings.ini", path);
    put_bytes(path, "version=1\r\n", 11);
    ck(launcher_store_load(path) == LAUNCHER_STORE_OK, "bind: load");
    s->bind_device = SL_BIND_KBM;

    /* E is INTERACT's default: binding it to RELOAD steals it */
    s->capturing = 1; s->cap_action = SL_ACT_RELOAD; s->cap_slot = 0;
    key_msg(s, &m, 0x12, 0);
    ck(capture_message(s, &m) && !s->capturing, "bind: a key press completes the capture");
    ck(strcmp(bind_token(SL_ACT_RELOAD, SL_BIND_KBM, 0, tok), "key:E") == 0, "bind: RELOAD slot 1 = key:E");
    ck(strcmp(bind_token(SL_ACT_INTERACT, SL_BIND_KBM, 0, tok), "none") == 0, "bind: INTERACT lost E (the registry's steal)");
    ck(wcsstr(s->message, L"Interact") != NULL, "bind: the status names the action that lost it");
    ck(launcher_store_dirty(), "bind: a binding change alone makes the store dirty");
    ck(launcher_store_commit(path) == LAUNCHER_STORE_OK, "bind: a binding-only commit");
    get_bytes(path, text, sizeof text);
    ck(strcmp(text, "version=1\r\nbind.interact.kbm.1=none\r\nbind.reload.kbm.1=key:E\r\n") == 0 ||
       strcmp(text, "version=1\r\nbind.reload.kbm.1=key:E\r\nbind.interact.kbm.1=none\r\n") == 0,
       "bind: exactly the two changed slots are written (the stolen one as none)");

    s->capturing = 1; s->cap_action = SL_ACT_FIRE; s->cap_slot = 1;
    key_msg(s, &m, 0x01, 0);
    ck(capture_message(s, &m) && !s->capturing &&
       strcmp(bind_token(SL_ACT_FIRE, SL_BIND_KBM, 1, tok), "key:F") == 0, "bind: Escape cancels, nothing changes");
    s->capturing = 1;
    key_msg(s, &m, 0x42, 0);
    ck(capture_message(s, &m) && s->capturing, "bind: F8 (the mark key, outside the table) is ignored; the capture waits");
    key_msg(s, &m, 0x0F, 0);
    ck(capture_message(s, &m) && s->capturing, "bind: Tab is ignored too");
    key_msg(s, &m, 0x4B, 1);
    ck(capture_message(s, &m) && strcmp(bind_token(SL_ACT_FIRE, SL_BIND_KBM, 1, tok), "key:LEFT") == 0,
       "bind: extended scan 0x4B is the LEFT arrow, not keypad 4");
    s->capturing = 1;
    key_msg(s, &m, 0x4B, 0);
    capture_message(s, &m);
    ck(strcmp(bind_token(SL_ACT_FIRE, SL_BIND_KBM, 1, tok), "key:KP_4") == 0, "bind: plain scan 0x4B is keypad 4");
    s->capturing = 1;
    key_msg(s, &m, 0x0E, 0);
    capture_message(s, &m);
    ck(strcmp(bind_token(SL_ACT_FIRE, SL_BIND_KBM, 1, tok), "none") == 0, "bind: Backspace empties the slot");
    s->capturing = 1; s->cap_action = SL_ACT_SPRINT; s->cap_slot = 1;
    ZeroMemory(&m, sizeof m); m.hwnd = s->window; m.message = WM_XBUTTONDOWN; m.wParam = MAKEWPARAM(0, XBUTTON2);
    capture_message(s, &m);
    ck(strcmp(bind_token(SL_ACT_SPRINT, SL_BIND_KBM, 1, tok), "mouse:X2") == 0, "bind: mouse button 5 captured");
    s->capturing = 1; s->cap_action = SL_ACT_INTERACT; s->cap_slot = 1;
    ZeroMemory(&m, sizeof m); m.hwnd = s->window; m.message = WM_MOUSEWHEEL; m.wParam = MAKEWPARAM(0, (WORD)(SHORT)-120);
    capture_message(s, &m);
    ck(strcmp(bind_token(SL_ACT_INTERACT, SL_BIND_KBM, 1, tok), "wheel:DOWN") == 0 &&
       strcmp(bind_token(SL_ACT_WEAPON_NEXT, SL_BIND_KBM, 1, tok), "none") == 0 &&
       strcmp(bind_token(SL_ACT_ZOOM_OUT, SL_BIND_KBM, 0, tok), "none") == 0,
       "bind: wheel down on INTERACT (no context) takes it from both of its contextual rows");

    /* the controller column */
    ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_DEFAULT, "bind: pad layout starts DEFAULT");
    ck(sl_bindings_layout_apply(SL_BUTTON_LAYOUT_SOUTHPAW) && sl_bindings_layout_get() == SL_BUTTON_LAYOUT_SOUTHPAW,
       "bind: SOUTHPAW applied");
    ck(strcmp(bind_token(SL_ACT_FIRE, SL_BIND_PAD, 0, tok), "pad:LT") == 0, "bind: SOUTHPAW fires on LT");
    ck(strcmp(bind_token(SL_ACT_RELOAD, SL_BIND_KBM, 0, tok), "key:E") == 0, "bind: a preset leaves the keyboard column alone");
    {
        sl_bind_source y = { SL_SRC_PAD_BUTTON, SDL_CONTROLLER_BUTTON_Y, 0 };
        s->bind_device = SL_BIND_PAD;
        bind_slot(s, SL_ACT_RELOAD, 1, &y);
    }
    ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_CUSTOM, "bind: a hand edit of a pad slot reads CUSTOM");
    s->bind_device = SL_BIND_KBM;
    reset_device(s);
    ck(strcmp(bind_token(SL_ACT_RELOAD, SL_BIND_KBM, 0, tok), "key:R") == 0 &&
       strcmp(bind_token(SL_ACT_INTERACT, SL_BIND_KBM, 0, tok), "key:E") == 0 &&
       strcmp(bind_token(SL_ACT_FIRE, SL_BIND_KBM, 1, tok), "key:F") == 0,
       "bind: keyboard reset restores the keyboard defaults");
    ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_CUSTOM &&
       strcmp(bind_token(SL_ACT_RELOAD, SL_BIND_PAD, 1, tok), "pad:Y") == 0,
       "bind: keyboard reset keeps the controller's custom column");

    /* commit, then the game's own loader reads the same table */
    toggle_flip(s, row_for(SL_SET_WEAPON_WHEEL));
    ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_CUSTOM, "bind: the wheel form keeps a custom column as it is");
    for (a = 0; a < SL_ACT_COUNT; a++)
        for (d = 0; d < SL_BIND_DEVICES; d++)
            for (k = 0; k < SL_BIND_SLOTS; k++) before[a][d][k] = *sl_bindings_get(a, d, k);
    ck(launcher_store_commit(path) == LAUNCHER_STORE_OK, "bind: commit");
    get_bytes(path, text, sizeof text);
    ck(strstr(text, "bind.reload.pad.2=pad:Y\r\n") != NULL && strstr(text, "pad_button_layout=4\r\n") != NULL,
       "bind: the custom pad slot and CUSTOM are written");
    ck(strstr(text, "bind.reload.kbm") == NULL && strstr(text, "bind.interact.kbm") == NULL,
       "bind: keyboard slots back at their defaults have no line");
    ck(launcher_store_load(path) == LAUNCHER_STORE_OK, "bind: reload");
    same = 1;
    for (a = 0; a < SL_ACT_COUNT; a++)
        for (d = 0; d < SL_BIND_DEVICES; d++)
            for (k = 0; k < SL_BIND_SLOTS; k++)
                if (!sl_bindings_source_equal(&before[a][d][k], sl_bindings_get(a, d, k))) same = 0;
    ck(same, "bind: the reloaded table equals the one the launcher wrote (every slot, both devices)");

    /* a preset in the wheel form survives the round trip as that preset */
    s->bind_device = SL_BIND_PAD;
    reset_device(s);
    ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_DEFAULT, "bind: controller reset records DEFAULT");
    ck(sl_bindings_layout_apply(SL_BUTTON_LAYOUT_SOUTHPAW), "bind: SOUTHPAW again");
    ck(strcmp(bind_token(SL_ACT_WEAPON_WHEEL, SL_BIND_PAD, 0, tok), "pad:LB") == 0,
       "bind: with the wheel on, the preset opens it from LB");
    toggle_flip(s, row_for(SL_SET_WEAPON_WHEEL));
    ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_SOUTHPAW &&
       strcmp(bind_token(SL_ACT_WEAPON_WHEEL, SL_BIND_PAD, 0, tok), "none") == 0 &&
       strcmp(bind_token(SL_ACT_FIRE, SL_BIND_PAD, 1, tok), "pad:LB") == 0,
       "bind: wheel off - SOUTHPAW in its plain form (LB back on FIRE)");
    ck(launcher_store_commit(path) == LAUNCHER_STORE_OK && launcher_store_load(path) == LAUNCHER_STORE_OK,
       "bind: commit and reload");
    ck(sl_bindings_layout_get() == SL_BUTTON_LAYOUT_SOUTHPAW && sl_settings_get(SL_SET_WEAPON_WHEEL) == 0 &&
       strcmp(bind_token(SL_ACT_FIRE, SL_BIND_PAD, 1, tok), "pad:LB") == 0,
       "bind: the reload reads SOUTHPAW, not CUSTOM");
    s->bind_device = SL_BIND_KBM;
}

/* ------------------------------------------------------------ display -- */

static void test_display(struct launcher_state *s)
{
    static const int mw[] = { 5120, 3840, 2560, 2560, 1920, 1680, 1280, 1024, 800, 640 };
    static const int mh[] = { 1440, 1080, 1440, 1080, 1080, 1050, 720, 768, 600, 480 };
    const struct row_def *res = row_for(SP_RESOLUTION);
    wchar_t text[96];
    double f;
    int w, h;
    launcher_store_reset();
    sl_window_list_modes(mw, mh, 10, &s->modes);
    s->desk_w = 5120; s->desk_h = 1440;
    s->selected_height = 720;
    launch_size(s, &w, &h);
    ck(w == 960 && h == 720, "display: default launch window 960x720 at 4:3 (the process test's SL_WINDOW_SIZE)");
    sl_settings_set(SL_SET_WINDOW_HEIGHT, 1080);
    sl_settings_set(SL_SET_WINDOW_WIDTH, 1440);
    ck(resolution_shown(s, &w, &h) && w == 1440 && h == 1080, "display: a stored windowed height the display offers is used");
    sl_settings_set(SL_SET_WINDOW_HEIGHT, 900);
    ck(!resolution_shown(s, &w, &h) && w == 960 && h == 720,
       "display: a stored height not offered falls back to the launch window (the game's pick)");
    sl_settings_set(SL_SET_WINDOW_HEIGHT, 1080);
    step_move(s, res, +1);
    ck(sl_settings_get(SL_SET_WINDOW_HEIGHT) == 1440 && sl_settings_get(SL_SET_WINDOW_WIDTH) == 1920 &&
       s->selected_height == 1440, "display: + steps to the next offered height and keeps it for the launch window");
    sl_aspect_ratio_set(SL_ASPECT_32_9);
    s->desk_w = 1920; s->desk_h = 1080;
    {
        struct sl_window_list l;
        resolution_list(s, &l);
        ck(l.n == 1 && l.h[0] == 480 && l.w[0] == 1707, "display: 32:9 on a 1920x1080 desktop offers only 1707x480 (the game's list)");
    }
    s->desk_w = 5120; s->desk_h = 1440;
    sl_aspect_ratio_set(SL_ASPECT_4_3);
    sl_settings_set(SL_SET_WINDOW_MODE, SL_WINDOW_FULLSCREEN);
    sl_settings_set(SL_SET_FULLSCREEN_WIDTH, 1600);
    sl_settings_set(SL_SET_FULLSCREEN_HEIGHT, 900);
    step_text(s, res, text, 96, &f);
    ck(wcscmp(text, L"Desktop (5120 × 1440)") == 0, "display: an unoffered fullscreen mode shows the desktop fallback");
    sl_settings_set(SL_SET_FULLSCREEN_WIDTH, 2560);
    sl_settings_set(SL_SET_FULLSCREEN_HEIGHT, 1440);
    step_text(s, res, text, 96, &f);
    ck(wcscmp(text, L"2560 × 1440") == 0, "display: an offered fullscreen mode is shown");
    ck(resolution_editable(s), "display: fullscreen size editable");
    sl_settings_set(SL_SET_WINDOW_MODE, SL_WINDOW_BORDERLESS);
    ck(!resolution_editable(s), "display: borderless size is not editable (the desktop owns it)");
    step_text(s, res, text, 96, &f);
    ck(wcscmp(text, L"Desktop (5120 × 1440)") == 0, "display: borderless shows the desktop size");
    s->modes.n = 0;
    sl_settings_set(SL_SET_WINDOW_MODE, SL_WINDOW_WINDOWED);
    ck(!resolution_editable(s), "display: no mode list - nothing selectable");

    {   /* artwork that is not prepared cannot be chosen */
        const struct row_def *pres = row_for(SP_PRESENTATION);
        s->available[0] = 1; s->available[1] = 1; s->available[2] = 0;
        choice_set(s, pres, 2);
        ck(sl_settings_get(SL_SET_PRESENTATION) == 0 && !choice_enabled(s, pres, 2),
           "display: XBLA without its prepared set is not selectable");
        choice_set(s, pres, 1);
        ck(sl_settings_get(SL_SET_PRESENTATION) == 1, "display: a prepared set is selectable");
    }

    {
        struct launcher_state probe;
        ZeroMemory(&probe, sizeof probe);
        read_display(&probe);
        ck(probe.desk_w > 0 && probe.desk_h > 0 && probe.modes.n > 0,
           "display: this PC's display reports a desktop mode and a mode list");
    }
}

/* ------------------------------------------------------------- layout -- */

static int text_px(HFONT font, const wchar_t *text)
{
    HDC dc = GetDC(NULL);
    HGDIOBJ old = SelectObject(dc, font);
    SIZE size = { 0, 0 };
    GetTextExtentPoint32W(dc, text, (int)wcslen(text), &size);
    SelectObject(dc, old);
    ReleaseDC(NULL, dc);
    return size.cx;
}

static RECT client_rect_of(struct launcher_state *s, HWND c)
{
    RECT r;
    GetWindowRect(c, &r);
    MapWindowPoints(NULL, s->window, (POINT *)&r, 2);
    return r;
}

static int control_on(struct launcher_state *s, int i)
{
    int cond = s->control_cond[i];
    return s->control_page[i] == s->page &&
           (cond == COND_ALWAYS || (cond == COND_KBM && s->bind_device == SL_BIND_KBM) ||
            (cond == COND_PAD && s->bind_device == SL_BIND_PAD));
}

static int check_text_fits(struct launcher_state *s, HWND c, const char *where)
{
    wchar_t cls[16], text[256];
    int id = GetDlgCtrlID(c), room, need;
    RECT r = client_rect_of(s, c);
    HFONT font;
    GetClassNameW(c, cls, 16);
    if (_wcsicmp(cls, L"Static") == 0) {
        GetWindowTextW(c, text, 256);
        font = (HFONT)SendMessageW(c, WM_GETFONT, 0, 0);
        room = r.right - r.left;
    } else {
        owner_text(s, id, text, 256, NULL);
        font = owner_font(s, id);
        room = r.right - r.left - owner_inset_left(s, id) - owner_inset_right(s, id);
    }
    need = text_px(font, text);
    if (need > room) {
        printf("  FAIL  %s: \"%ls\" needs %d px, has %d (id %d)\n", where, text, need, room, id);
        g_fail++;
    }
    g_checks++;
    return need <= room;
}

static void check_page(struct launcher_state *s, int dpi)
{
    RECT client, r[MAX_CONTROLS + 16];
    HWND list[MAX_CONTROLS + 16];
    int n = 0, i, j, above;
    char where[96];
    GetClientRect(s->window, &client);
    for (i = 0; i < s->control_count; i++) if (control_on(s, i)) list[n++] = s->controls[i];
    for (i = 0; i < PG_COUNT; i++) list[n++] = s->nav[i];
    /* the page and the tabs end above the footer rule */
    above = n;
    list[n++] = s->status;
    list[n++] = GetDlgItem(s->window, ID_CANCEL);
    list[n++] = GetDlgItem(s->window, ID_SAVE);
    list[n++] = GetDlgItem(s->window, ID_PLAY);
    snprintf(where, sizeof where, "layout %d dpi, page %d, device %d", dpi, s->page, s->bind_device);
    for (i = 0; i < n; i++) {
        r[i] = client_rect_of(s, list[i]);
        g_checks++;
        if (r[i].left < 0 || r[i].top < 0 || r[i].right > client.right || r[i].bottom > client.bottom) {
            g_fail++;
            printf("  FAIL  %s: control %d outside the client area\n", where, GetDlgCtrlID(list[i]));
        }
        if (i < above) {
            g_checks++;
            if (r[i].bottom > SC(s, FOOT_LINE)) {
                g_fail++;
                printf("  FAIL  %s: control %d runs below the footer rule\n", where, GetDlgCtrlID(list[i]));
            }
        }
        check_text_fits(s, list[i], where);
    }
    for (i = 0; i < n; i++)
        for (j = i + 1; j < n; j++) {
            RECT x;
            g_checks++;
            if (IntersectRect(&x, &r[i], &r[j])) {
                g_fail++;
                printf("  FAIL  %s: controls %d and %d overlap\n", where,
                       GetDlgCtrlID(list[i]), GetDlgCtrlID(list[j]));
            }
        }
}

static void test_layout(int dpi)
{
    static struct launcher_state s;
    static const int mw[] = { 7680, 3840, 1920, 1280 };
    static const int mh[] = { 4320, 2160, 1080, 720 };
    int p, i, code, worst = 0;
    char where[64];
    wchar_t text[96];
    ZeroMemory(&s, sizeof s);
    wcscpy(s.data_dir, g_root);
    s.ui_dpi = dpi;
    s.available[0] = 1;
    s.selected_height = 720;
    launcher_store_reset();
    sl_window_list_modes(mw, mh, 4, &s.modes);
    s.desk_w = 7680; s.desk_h = 4320;
    ck(create_launcher_window(&s) != NULL, "layout: window created");
    if (!s.window) return;
    {   /* every control answers to exactly one id */
        int a, b, dup = 0;
        for (a = 0; a < s.control_count; a++)
            for (b = a + 1; b < s.control_count; b++)
                if (GetDlgCtrlID(s.controls[a]) == GetDlgCtrlID(s.controls[b])) {
                    dup = 1;
                    printf("  FAIL  duplicate control id %d\n", GetDlgCtrlID(s.controls[a]));
                }
        for (a = 0; a < s.control_count; a++)
            if (GetDlgCtrlID(s.controls[a]) == ID_PLAY || GetDlgCtrlID(s.controls[a]) == ID_SAVE ||
                GetDlgCtrlID(s.controls[a]) == ID_CANCEL || GetDlgCtrlID(s.controls[a]) == ID_STATUS ||
                (GetDlgCtrlID(s.controls[a]) >= ID_NAV_BASE && GetDlgCtrlID(s.controls[a]) < ID_NAV_BASE + PG_COUNT))
                dup = 1;
        ck(!dup, "layout: control ids are unique");
    }
    snprintf(where, sizeof where, "layout %d dpi: window fits a 1080p work area", dpi);
    ck(dpi > 144 || SC(&s, UI_H) + MulDiv(40, dpi, 96) <= 1040, where);
    for (p = 0; p < PG_COUNT; p++) {
        select_page(&s, p);
        s.bind_device = SL_BIND_KBM; apply_visibility(&s);
        check_page(&s, dpi);
        if (p == PG_BINDINGS) {
            s.bind_device = SL_BIND_PAD; apply_visibility(&s);
            check_page(&s, dpi);
            s.bind_device = SL_BIND_KBM; apply_visibility(&s);
        }
    }
    /* the longest values the pages print; the window rows are on PLAY */
    select_page(&s, PG_PLAY);
    {
        int a, m;
        for (a = 0; a < SL_ASPECT_COUNT; a++)
            for (m = 0; m < SL_WINDOW_MODE_COUNT; m++) {
                sl_aspect_ratio_set(sl_aspect_by_order(a));
                sl_settings_set(SL_SET_WINDOW_MODE, m);
                refresh(&s);
                check_page(&s, dpi);
            }
        sl_aspect_ratio_set(SL_ASPECT_4_3);
        /* the preset row's readout in each state: Custom, then every tier */
        for (a = -1; a < PRESET_COUNT; a++) {
            if (a >= 0) preset_apply(a);
            refresh(&s);
            check_page(&s, dpi);
        }
    }
    /* GAMEPLAY with both features off (their modes disabled) */
    select_page(&s, PG_GAMEPLAY);
    sl_settings_set(SL_SET_SPRINT_ENABLED, 0);
    sl_settings_set(SL_SET_WEAPON_WHEEL, 0);
    refresh(&s);
    check_page(&s, dpi);
    /* UPDATES in every state its notes can show, signed and unsigned */
    select_page(&s, PG_UPDATES);
    {
        int sg, k;
        for (sg = 0; sg < 2; sg++)
            for (k = 0; k < UPD_KIND_COUNT; k++) {
                s.signed_copy = sg;
                s.update_kind = k;
                /* a phase in progress shows Cancel check / Cancel download
                 * (a placeholder handle: nothing here touches it) */
                s.update_process = UPD_IN_PROGRESS(k) ? (HANDLE)1 : NULL;
                swprintf(s.update_version, 16, L"%ls", k % 2 ? L"10.20.30" : L"");
                refresh(&s);
                check_page(&s, dpi);
                update_status(&s);
                check_text_fits(&s, s.status, "status: during a check");
            }
        s.update_process = NULL;
        s.update_kind = UPD_IDLE;
        s.update_version[0] = L'\0';
        update_status(&s);
    }
    select_page(&s, PG_PLAY);
    sl_settings_set(SL_SET_WINDOW_MODE, SL_WINDOW_FULLSCREEN);
    sl_settings_set(SL_SET_FULLSCREEN_WIDTH, 1600);
    sl_settings_set(SL_SET_FULLSCREEN_HEIGHT, 900);
    check_page(&s, dpi);
    sl_settings_set(SL_SET_WINDOW_MODE, SL_WINDOW_WINDOWED);
    sl_settings_set(SL_SET_WINDOW_HEIGHT, 4320);
    sl_settings_set(SL_SET_WINDOW_WIDTH, 5760);
    s.selected_height = 4320;
    check_page(&s, dpi);
    sl_settings_set(SL_SET_RENDER_FPS, 165);
    select_page(&s, PG_DISPLAY);
    check_page(&s, dpi);
    select_page(&s, PG_CONTROLS);
    sl_settings_set(SL_SET_PAD_STICK_LAYOUT, SL_STICK_LAYOUT_LEGACY_SOUTHPAW);
    sl_settings_set(SL_SET_SCOPED_MOUSE_SENSITIVITY, 300);
    check_page(&s, dpi);
    /* every source a binding slot can show, and the capture prompt */
    {
        int room = SC(&s, BIND_SLOT_W) - 2 * SC(&s, 8);
        sl_bind_source src;
        for (code = 0; code < 1024; code++) {
            int kinds[5] = { SL_SRC_KEY, SL_SRC_MOUSE_BUTTON, SL_SRC_WHEEL, SL_SRC_PAD_BUTTON, SL_SRC_PAD_AXIS };
            int k;
            for (k = 0; k < 5; k++) {
                src.kind = (unsigned char)kinds[k];
                src.code = (short)(kinds[k] == SL_SRC_WHEEL ? 0 : code % 512);
                src.dir = (signed char)(kinds[k] == SL_SRC_WHEEL ? (code < 512 ? 1 : -1) : kinds[k] == SL_SRC_PAD_AXIS ? 1 : 0);
                if (code >= 512 && kinds[k] != SL_SRC_WHEEL) continue;
                if (!sl_bindings_source_capturable(&src)) continue;
                source_text(&src, text, 96);
                i = text_px(s.slot_font, text);
                if (i > worst) worst = i;
                g_checks++;
                if (i > room) { g_fail++; printf("  FAIL  layout %d dpi: slot text \"%ls\" needs %d of %d px\n", dpi, text, i, room); }
            }
        }
        widen(SL_BEDIT_PROMPT_KBM, text, 96);
        ck(text_px(s.slot_font, text) <= room, "layout: the capture prompt fits a slot");
    }
    /* every status line the launcher can print */
    {
        int room = SC(&s, 400);
        for (i = 0; i < SL_ACT_COUNT; i++) {
            s.capturing = 1; s.cap_action = i;
            update_status(&s);
            check_text_fits(&s, s.status, "status: capture prompt");
            s.capturing = 0;
            set_message_stolen(&s, i);
            update_status(&s);
            check_text_fits(&s, s.status, "status: taken from");
        }
        s.bind_device = SL_BIND_PAD; reset_device(&s); update_status(&s);
        check_text_fits(&s, s.status, "status: controller reset");
        s.bind_device = SL_BIND_KBM; reset_device(&s); update_status(&s);
        check_text_fits(&s, s.status, "status: keyboard reset");
        swprintf(s.message, 200, L"That key can't be bound. Press another, or Esc to cancel.");
        update_status(&s);
        check_text_fits(&s, s.status, "status: unbindable key");
        swprintf(s.message, 200, L"%ls", LAUNCHER_RUNNING_NOTE);
        update_status(&s);
        check_text_fits(&s, s.status, "status: game running");
        swprintf(s.message, 200, L"%ls", LAUNCHER_SAVED_NOTE);
        update_status(&s);
        check_text_fits(&s, s.status, "status: saved");
        s.message[0] = L'\0';
        update_status(&s);
        check_text_fits(&s, s.status, "status: unsaved changes");
        (void)room;
    }
    /* the Save Files page in each state its save can be in, and its longest
     * status line (a file with every best time recorded) */
    {
        static const int plain[4] = { 0, 1, 2, 3 };
        int r2, k;
        build_save(s.save.loaded, plain);
        for (k = 0; k < 75; k++) s.save.loaded[0x20 + 0x12 + k] = 0xFF;
        oracle_seal(s.save.loaded + 0x20, 0x60);
        memcpy(s.save.work, s.save.loaded, LSAVE_FILE_SIZE);
        s.save.length = LSAVE_FILE_SIZE;
        select_page(&s, PG_SAVES);
        for (r2 = LSAVE_NOT_READ; r2 <= LSAVE_NEEDS_REPAIR; r2++) {
            s.save.result = r2;
            if (r2 == LSAVE_LOADED) lsave_parse(s.save.loaded, s.save.record, s.save.state);
            refresh(&s);
            check_page(&s, dpi);
        }
        s.save.result = LSAVE_LOADED;
        s.save.state[1] = LSAVE_FILE_MISSING;
        s.save_file = 1;
        refresh(&s);
        check_page(&s, dpi);
        memset(&s.save, 0, sizeof s.save);
    }
    printf("  layout %d dpi: widest slot text %d px of %d\n", dpi, worst, SC(&s, BIND_SLOT_W) - 2 * SC(&s, 8));
    DestroyWindow(s.window);
}

/* -------------------------------------------------------- game saves --
 * The oracle is the GAME'S OWN checksum: src/game/crc.c and the RNG step in
 * src/game/sl_ported_asm.c, compiled with the game's flags and linked in by
 * test-launcher-options.ps1. Every fixture is synthesised here and sealed by
 * the oracle; no real save is read or written. */
struct crc_pair { int c1, c2; };
extern void fileGenerateCRC(unsigned char *from, unsigned char *to, void *out);

static void oracle_seal(unsigned char *block, size_t size)
{
    struct crc_pair p;
    fileGenerateCRC(block + 8, block + size, &p);
    block[0] = (unsigned char)((unsigned)p.c1 >> 24); block[1] = (unsigned char)((unsigned)p.c1 >> 16);
    block[2] = (unsigned char)((unsigned)p.c1 >> 8);  block[3] = (unsigned char)p.c1;
    block[4] = (unsigned char)((unsigned)p.c2 >> 24); block[5] = (unsigned char)((unsigned)p.c2 >> 16);
    block[6] = (unsigned char)((unsigned)p.c2 >> 8);  block[7] = (unsigned char)p.c2;
}

static int oracle_sealed(const unsigned char *block, size_t size)
{
    unsigned char copy[0x60];
    memcpy(copy, block, size);
    oracle_seal(copy, size);
    return memcmp(copy, block, 8) == 0;
}

/* A save as the game lays it out (format note + file.h): header, four file
 * records in `order` (slot of each file; the remaining slot is the spare),
 * and a recognisable pattern after the EEPROM. */
static void build_save(unsigned char *img, const int order[4])
{
    int f, used[5] = {0}, spare = 0;
    memset(img, 0, LSAVE_FILE_SIZE);
    img[8] = 0x42;
    oracle_seal(img, 0x20);
    for (f = 0; f < 4; f++) {
        unsigned char *r = img + 0x20 + order[f] * 0x60;
        used[order[f]] = 1;
        r[8] = (unsigned char)(f | (f << 3 & 0x18) | 0x20);         /* file, wear slot, Bond */
        r[9] = (unsigned char)(f == 1);                               /* 007 mode */
        r[0x0A] = (unsigned char)(0xFF - f * 16);
        r[0x0B] = (unsigned char)(200 + f);
        r[0x0C] = (unsigned char)(f == 1 ? 0x01 : 0x00);              /* control type bits on file 2 */
        r[0x0D] = (unsigned char)(0x3A | (f == 2 ? 0x05 : 0));        /* DEFAULT_OPTIONS (+ look, aim control) */
        r[0x0E] = (unsigned char)(0x11 * f);
        if (f == 1) { r[0x12] = 0x1F; r[0x13] = 0xC0; r[0x14] = 0x3F; }   /* 3 best times */
        oracle_seal(r, 0x60);
    }
    while (used[spare]) spare++;
    {
        unsigned char *r = img + 0x20 + spare * 0x60;
        r[8] = 0x80; r[0x0A] = 0xFF; r[0x0B] = 0xFF; r[0x0D] = 0x3A;
        oracle_seal(r, 0x60);
    }
    for (f = LSAVE_EEPROM_SIZE; f < LSAVE_FILE_SIZE; f++) img[f] = (unsigned char)(f * 7 + 3);
}

static int same_except_record(const unsigned char *a, const unsigned char *b, int slot)
{
    int i;
    for (i = 0; i < LSAVE_FILE_SIZE; i++) {
        int in = i >= 0x20 + slot * 0x60 && i < 0x20 + (slot + 1) * 0x60;
        if (!in && a[i] != b[i]) return 0;
    }
    return 1;
}

/* A commit as save_all makes it: with the save's lock held for the call. */
static int commit_locked(struct launcher_save *s, const wchar_t *path, const wchar_t *backup)
{
    sl_save_lock lock;
    int r;
    if (sl_save_lock_acquire_w(path, 0, &lock) != SL_SAVE_LOCK_HELD) return -1;
    r = launcher_save_commit(s, path, backup, &lock);
    sl_save_lock_release(&lock);
    return r;
}

static void test_save(const char *ge_fixture)
{
    static const int plain[4] = { 0, 1, 2, 3 }, worn[4] = { 0, 1, 4, 3 };
    static unsigned char img[LSAVE_FILE_SIZE], disk[LSAVE_FILE_SIZE], other[LSAVE_FILE_SIZE];
    static struct launcher_save s;
    wchar_t path[PATH_CAP], backup[PATH_CAP], bad_backup[PATH_CAP];
    struct lsave_options o;
    int i, missions, rec[4], st[4], same = 1;
    unsigned c1, c2;

    /* 1. the launcher's checksum is the game's, on many shapes of input */
    srand(103);
    for (i = 0; i < 300; i++) {
        unsigned char buf[0x60];
        struct crc_pair p;
        int k, len = (i % 3 == 0) ? 24 : (i % 3 == 1) ? 88 : 1 + i % 80;
        for (k = 0; k < len; k++) buf[k] = (unsigned char)rand();
        lsave_crc(buf, buf + len, &c1, &c2);
        fileGenerateCRC(buf, buf + len, &p);
        if (c1 != (unsigned)p.c1 || c2 != (unsigned)p.c2) same = 0;
    }
    ck(same, "save: lsave_crc equals the game's fileGenerateCRC on 300 inputs");

    /* 2. a well-formed save */
    build_save(img, plain);
    ck(lsave_parse(img, rec, st) == LSAVE_LOADED && rec[0] == 0 && rec[3] == 3 &&
       st[0] == LSAVE_FILE_READY && st[3] == LSAVE_FILE_READY, "save: a game-sealed image parses, four files found");
    lsave_get(img, rec[1], &o, &missions);
    ck(o.music == 0xEF && o.effects == 201 && o.auto_aim && o.sight && o.look_ahead && o.ammo &&
       o.screen == LSAVE_SCREEN_FULL && !o.ratio && missions == 3, "save: file 2's stored options and 3 mission times read back");

    fixture(L"save-a", path);
    CreateDirectoryW(path, NULL);
    fixture(L"save-a\\eeprom.bin", path);
    put_bytes(path, img, LSAVE_FILE_SIZE);
    ck(launcher_save_load(&s, path) == LSAVE_LOADED && !launcher_save_dirty(&s), "save: loads, nothing pending");
    ck(launcher_save_get(&s, 2, &o, NULL), "save: file 3 editable");
    o.music = 128; o.auto_aim = 0; o.screen = LSAVE_SCREEN_CINEMA; o.ratio = 1;
    ck(launcher_save_set(&s, 2, &o) && launcher_save_dirty(&s), "save: an edit is pending");
    {
        sl_save_lock none;
        none.handle = NULL;
        ck(launcher_save_commit(&s, path, backup, &none) == LSAVE_COMMIT_NOT_LOCKED,
           "save: a commit without the save's lock is refused");
    }
    fixture(L"save-a\\eeprom.bin.backup-test", backup);
    ck(commit_locked(&s, path, backup) == LSAVE_COMMIT_OK, "save: commit");
    get_save(path, disk);
    get_save(backup, other);
    ck(memcmp(other, img, LSAVE_FILE_SIZE) == 0, "save: the backup is the whole original, byte for byte");
    ck(same_except_record(img, disk, 2), "save: header, every other record and bytes 512..2047 unchanged");
    ck(oracle_sealed(disk + 0x20 + 2 * 0x60, 0x60) && oracle_sealed(disk, 0x20),
       "save: the edited record carries the checksum the game computes");
    {
        const unsigned char *a = img + 0x20 + 2 * 0x60, *b = disk + 0x20 + 2 * 0x60;
        int k, ok = 1;
        for (k = 8; k < 0x60; k++)
            if (k != 0x0A && k != 0x0C && k != 0x0D && a[k] != b[k]) ok = 0;
        ck(ok && b[0x0A] == 128 && b[0x0B] == a[0x0B], "save: only the music byte and the option word changed in the record");
        ck(((b[0x0C] << 8 | b[0x0D]) & ~0x8FA) == ((a[0x0C] << 8 | a[0x0D]) & ~0x8FA) &&
           (b[0x0D] & 0x05) == 0x05, "save: look up/down, aim control and the control type bits untouched");
        ck((b[0x0C] & 0x08) && !(b[0x0D] & 0x40) && (b[0x0D] & 0x80) && !(b[0x0D] & 0x02),
           "save: cinema set, wide clear, 16:9 set, auto-aim clear");
    }
    ck(launcher_save_load(&s, path) == LSAVE_LOADED && launcher_save_get(&s, 2, &o, NULL) &&
       o.music == 128 && !o.auto_aim && o.screen == LSAVE_SCREEN_CINEMA && o.ratio && o.sight,
       "save: re-read gives the new options");
    {
        wchar_t pattern[PATH_CAP];
        WIN32_FIND_DATAW found;
        HANDLE h;
        fixture(L"save-a\\*.tmp", pattern);
        h = FindFirstFileW(pattern, &found);
        ck(h == INVALID_HANDLE_VALUE, "save: no temporary file left");
        if (h != INVALID_HANDLE_VALUE) FindClose(h);
    }

    /* 3. a file whose record sits in the spare slot (wear levelling) */
    build_save(img, worn);
    fixture(L"save-a\\eeprom.bin", path);
    DeleteFileW(path);
    put_bytes(path, img, LSAVE_FILE_SIZE);
    ck(launcher_save_load(&s, path) == LSAVE_LOADED && s.record[2] == 4, "save: file 3's record found in slot 5");
    launcher_save_get(&s, 2, &o, NULL);
    o.effects = 10;
    launcher_save_set(&s, 2, &o);
    fixture(L"save-a\\eeprom.bin.backup-test2", backup);
    ck(commit_locked(&s, path, backup) == LSAVE_COMMIT_OK, "save: commit (worn)");
    get_save(path, disk);
    ck(same_except_record(img, disk, 4) && disk[0x20 + 4 * 0x60 + 0x0B] == 10 &&
       oracle_sealed(disk + 0x20 + 4 * 0x60, 0x60), "save: slot 5 edited, slot 3 (the spare) and the rest untouched");

    /* 4. a save written by tools/save/ge_unlock_save.py, the format tool whose
     *    checksum was matched against a save the game itself wrote */
    if (ge_fixture && ge_fixture[0]) {
        wchar_t wide[PATH_CAP];
        static unsigned char ge[LSAVE_FILE_SIZE];
        MultiByteToWideChar(CP_UTF8, 0, ge_fixture, -1, wide, PATH_CAP);
        memset(ge, 0, sizeof ge);
        ck(get_save(wide, ge) == LSAVE_EEPROM_SIZE, "save: the format tool's image read (512 bytes)");
        ck(lsave_parse(ge, rec, st) == LSAVE_LOADED && st[0] == LSAVE_FILE_READY && st[3] == LSAVE_FILE_READY,
           "save: the format tool's image passes the launcher's checks");
        lsave_get(ge, rec[0], &o, &missions);
        ck(o.music == 255 && o.auto_aim && o.sight && o.look_ahead && o.ammo && o.screen == LSAVE_SCREEN_FULL &&
           !o.ratio && missions == 57, "save: its default options and 57 completions read back");
    } else {
        ck(0, "save: the format tool fixture was given");
    }

    /* 5. what is refused */
    fixture(L"save-none\\eeprom.bin", path);
    ck(launcher_save_load(&s, path) == LSAVE_NO_FILE && !launcher_save_get(&s, 0, &o, NULL) &&
       commit_locked(&s, path, backup) == LSAVE_COMMIT_OK && GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES,
       "save: no save - nothing editable, nothing created");
    fixture(L"save-small.bin", path);
    put_bytes(path, img, LSAVE_EEPROM_SIZE);
    ck(launcher_save_load(&s, path) == LSAVE_WRONG_SIZE, "save: a 512-byte file is not a Sightline save; refused");
    build_save(img, plain);
    img[0x20 + 3 * 0x60 + 0x30] ^= 1;
    ck(lsave_parse(img, rec, st) == LSAVE_NEEDS_REPAIR, "save: one flipped byte in a record - needs the game's repair");
    build_save(img, plain);
    img[8] = 0x41;
    oracle_seal(img, 0x20);
    ck(lsave_parse(img, rec, st) == LSAVE_NEEDS_REPAIR, "save: a header without 0x42 - needs repair");
    build_save(img, plain);
    img[0x20 + 3 * 0x60 + 8] |= 0x80;
    oracle_seal(img + 0x20 + 3 * 0x60, 0x60);
    ck(lsave_parse(img, rec, st) == LSAVE_LOADED && st[3] == LSAVE_FILE_MISSING && st[2] == LSAVE_FILE_READY,
       "save: a file with no record is reported missing, the others stay editable");
    build_save(img, plain);
    img[0x20 + 4 * 0x60 + 8] = 0x01;
    oracle_seal(img + 0x20 + 4 * 0x60, 0x60);
    ck(lsave_parse(img, rec, st) == LSAVE_LOADED && st[1] == LSAVE_FILE_DUPLICATE && rec[1] == -1,
       "save: two records for one file - not editable until the game resolves them");
    build_save(img, plain);
    memcpy(other, img, sizeof other);
    other[0x20 + 0x60 + 0x0C] ^= 0x02;
    oracle_seal(other + 0x20 + 0x60, 0x60);
    ck(!lsave_only_options_changed(img, other, LSAVE_FILE_SIZE), "save: a changed control type is not an option edit");
    memcpy(other, img, sizeof other);
    other[0x20 + 0x60 + 0x20] ^= 0x10;
    oracle_seal(other + 0x20 + 0x60, 0x60);
    ck(!lsave_only_options_changed(img, other, LSAVE_FILE_SIZE), "save: a changed best time is not an option edit");

    /* 6. commit refusals leave the save exactly as it was */
    fixture(L"save-b", path);
    CreateDirectoryW(path, NULL);
    fixture(L"save-b\\eeprom.bin", path);
    put_bytes(path, img, LSAVE_FILE_SIZE);
    launcher_save_load(&s, path);
    launcher_save_get(&s, 0, &o, NULL);
    o.sight = 0;
    launcher_save_set(&s, 0, &o);
    memcpy(other, img, sizeof other);
    other[0x20 + 0x0A] = 1;
    oracle_seal(other + 0x20, 0x60);
    put_bytes(path, other, LSAVE_FILE_SIZE);
    fixture(L"save-b\\eeprom.bin.backup-x", backup);
    ck(commit_locked(&s, path, backup) == LSAVE_COMMIT_CHANGED_OUTSIDE &&
       GetFileAttributesW(backup) == INVALID_FILE_ATTRIBUTES, "save: changed since read - refused, no backup made");
    get_save(path, disk);
    ck(memcmp(disk, other, LSAVE_FILE_SIZE) == 0, "save: the newer save is left exactly as found");

    put_bytes(path, img, LSAVE_FILE_SIZE);
    launcher_save_load(&s, path);
    launcher_save_get(&s, 0, &o, NULL);
    o.sight = 0;
    launcher_save_set(&s, 0, &o);
    fixture(L"no-such-dir\\eeprom.bin.backup", bad_backup);
    ck(commit_locked(&s, path, bad_backup) == LSAVE_COMMIT_BACKUP_FAILED, "save: a backup that cannot be written - refused");
    get_save(path, disk);
    ck(memcmp(disk, img, LSAVE_FILE_SIZE) == 0, "save: and the save is unchanged");

    SetFileAttributesW(path, FILE_ATTRIBUTE_READONLY);
    ck(commit_locked(&s, path, backup) == LSAVE_COMMIT_WRITE_FAILED, "save: a replace that fails reports it");
    SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
    get_save(path, disk);
    get_save(backup, other);
    ck(memcmp(disk, img, LSAVE_FILE_SIZE) == 0 && memcmp(other, img, LSAVE_FILE_SIZE) == 0,
       "save: the save is unchanged and the verified backup is the original");
    {
        wchar_t pattern[PATH_CAP];
        WIN32_FIND_DATAW found;
        HANDLE h;
        fixture(L"save-b\\*.tmp", pattern);
        h = FindFirstFileW(pattern, &found);
        ck(h == INVALID_HANDLE_VALUE, "save: no temporary file left after the failed replace");
        if (h != INVALID_HANDLE_VALUE) FindClose(h);
    }
    s.work[0x20 + 0x30] ^= 1;
    ck(commit_locked(&s, path, backup) == LSAVE_COMMIT_NOT_EDITABLE, "save: an edit outside the options is never written");
}

static void test_save_pages(struct launcher_state *s)
{
    static unsigned char img[LSAVE_FILE_SIZE], disk[LSAVE_FILE_SIZE];
    static const int plain[4] = { 0, 1, 2, 3 };
    const struct row_def *music = row_for(SP_SAVE_MUSIC), *file = row_for(SP_SAVE_FILE);
    const struct row_def *aim = row_for(SP_SAVE_AUTOAIM), *screen = row_for(SP_SAVE_SCREEN);
    wchar_t path[PATH_CAP], text[200];
    struct lsave_options o;
    int i;

    build_save(img, plain);
    if (!save_file_path(g_root, path)) return;
    put_bytes(path, img, LSAVE_FILE_SIZE);
    wcscpy(s->data_dir, g_root);
    load_game_save(s);
    ck(s->save.result == LSAVE_LOADED && s->save_file == 0 && save_editable(s), "pages: the save loads, File 1 selected");
    choice_set(s, file, 1);
    ck(s->save_file == 1 && choice_value(s, file) == 1, "pages: File 2 chosen");
    ck(volume_percent(0xEF) == 94 && volume_value(s, SP_SAVE_MUSIC, 94) == 0xEF && volume_value(s, SP_SAVE_MUSIC, 95) == 242,
       "pages: a percent that shows the stored volume keeps it; another maps onto 0..255");
    step_move(s, music, -1);
    step_move(s, music, +1);
    ck(!launcher_save_dirty(&s->save), "pages: stepping the volume away and back writes nothing");
    step_move(s, music, -1);
    toggle_flip(s, aim);
    choice_set(s, screen, LSAVE_SCREEN_WIDE);
    launcher_save_get(&s->save, 1, &o, NULL);
    ck(volume_percent(o.music) == 89 && !o.auto_aim && o.screen == LSAVE_SCREEN_WIDE && launcher_save_dirty(&s->save),
       "pages: music -5%, auto-aim off and wide screen pending for File 2");
    save_status_text(s, text, 200);
    ck(wcsstr(text, L"File 2") && wcsstr(text, L"3 mission times"), "pages: the status names the file and its progress");
    /* the game-save half of Save / Play (save_all adds the config and the
     * launcher preferences, which the installed builds keep in HKCU) */
    {
        sl_save_lock lk;
        ck(sl_save_lock_acquire_w(path, 0, &lk) == SL_SAVE_LOCK_HELD &&
           save_game_file(s, &lk) && !launcher_save_dirty(&s->save), "pages: the save write succeeds (lock held)");
        sl_save_lock_release(&lk);
    }
    get_save(path, disk);
    ck(same_except_record(img, disk, 1) && oracle_sealed(disk + 0x20 + 0x60, 0x60), "pages: only File 2's record changed, sealed");
    {
        wchar_t pattern[PATH_CAP];
        WIN32_FIND_DATAW found;
        HANDLE h;
        swprintf(pattern, PATH_CAP, L"%ls\\eeprom.bin.backup-*", g_root);
        h = FindFirstFileW(pattern, &found);
        ck(h != INVALID_HANDLE_VALUE, "pages: a timestamped backup sits beside the save");
        if (h != INVALID_HANDLE_VALUE) FindClose(h);
    }
    /* every status line fits the page (measured in test_layout too) */
    for (i = 0; i < 6; i++) {
        int keep = s->save.result;
        s->save.result = i;
        save_status_text(s, text, 200);
        ck(text[0] != 0, "pages: a status for every save state");
        s->save.result = keep;
    }
}

/* ------------------------------------------------- one writer per save --
 * A stand-in game process does what the game's session does
 * (sl_ultra_shim.c sl_eeprom_init_rw / sl_eeprom_commit): take the save's
 * lock with the game's own call and narrow path BEFORE reading; without it,
 * stop with the session's refusal status before reading anything; with it,
 * read the whole image, hold it, rewrite the whole file through a temporary
 * and MoveFileExA, and keep the lock until exit. The real session's dialog
 * and exit are proved on the built game by test-save-startup.ps1. Markers in
 * its out folder let the parent force each ordering. */
static void marker(const char *out, const char *name)
{
    char p[MAX_PATH];
    FILE *f;
    snprintf(p, sizeof p, "%s\\%s", out, name);
    f = fopen(p, "wb");
    if (f) fclose(f);
}

static int game_stand_in(const char *save, const char *out, int wait_ms, int hold_ms)
{
    static unsigned char image[LSAVE_FILE_SIZE];
    char tmp[MAX_PATH + 32], p[MAX_PATH];
    sl_save_lock lock;
    FILE *f;
    int r;
    marker(out, "started");
    r = sl_save_lock_acquire(save, wait_ms, &lock);
    marker(out, r == SL_SAVE_LOCK_HELD ? "held" : r == SL_SAVE_LOCK_BUSY ? "busy" : "failed");
    if (r != SL_SAVE_LOCK_HELD) {
        marker(out, "done");
        return r == SL_SAVE_LOCK_BUSY ? SL_SAVE_LOCK_EXIT_BUSY : SL_SAVE_LOCK_EXIT_FAILED;
    }
    memset(image, 0, sizeof image);
    f = fopen(save, "rb");
    if (f) { fread(image, 1, sizeof image, f); fclose(f); }
    snprintf(p, sizeof p, "%s\\read.bin", out);
    f = fopen(p, "wb");
    if (f) { fwrite(image, 1, sizeof image, f); fclose(f); }
    Sleep((DWORD)hold_ms);
    image[LSAVE_FILE_SIZE - 1] ^= 0x5A;                  /* this session's own write */
    snprintf(tmp, sizeof tmp, "%s.tmp.%lu", save, (unsigned long)GetCurrentProcessId());
    f = fopen(tmp, "wb");
    if (f) {
        fwrite(image, 1, sizeof image, f);
        fflush(f);
        fclose(f);
        if (MoveFileExA(tmp, save, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) marker(out, "wrote");
        else remove(tmp);
    }
    marker(out, "done");
    return 0;                                            /* the lock goes with the process */
}

static HANDLE spawn_stand_in(const wchar_t *save, const wchar_t *out, int wait_ms, int hold_ms)
{
    static wchar_t self[PATH_CAP], cmd[PATH_CAP];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    GetModuleFileNameW(NULL, self, PATH_CAP);
    CreateDirectoryW(out, NULL);
    swprintf(cmd, PATH_CAP, L"\"%ls\" --game-stand-in \"%ls\" \"%ls\" %d %d", self, save, out, wait_ms, hold_ms);
    ZeroMemory(&si, sizeof si); si.cb = sizeof si;
    ZeroMemory(&pi, sizeof pi);
    if (!CreateProcessW(self, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, g_root, &si, &pi)) return NULL;
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

static int has_marker(const wchar_t *out, const wchar_t *name)
{
    wchar_t p[PATH_CAP];
    swprintf(p, PATH_CAP, L"%ls\\%ls", out, name);
    return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES;
}

static int wait_marker(const wchar_t *out, const wchar_t *name, int ms)
{
    DWORD t0 = GetTickCount();
    while (!has_marker(out, name)) {
        if ((int)(GetTickCount() - t0) > ms) return 0;
        Sleep(20);
    }
    return 1;
}

static void end_stand_in(HANDLE h)
{
    if (!h) return;
    if (WaitForSingleObject(h, 15000) != WAIT_OBJECT_0) TerminateProcess(h, 1);
    CloseHandle(h);
}

static DWORD WINAPI close_after_200ms(LPVOID handle)
{
    Sleep(200);
    CloseHandle((HANDLE)handle);
    return 0;
}

static void test_save_race(void)
{
    static const int plain[4] = { 0, 1, 2, 3 };
    static unsigned char img[LSAVE_FILE_SIZE], disk[LSAVE_FILE_SIZE], seen[LSAVE_FILE_SIZE];
    static struct launcher_save s;
    static struct launcher_state ui;
    wchar_t dir[PATH_CAP], path[PATH_CAP], backup[PATH_CAP], out[PATH_CAP], p2[PATH_CAP];
    struct lsave_options o;
    sl_save_lock lk, lk2;
    HANDLE a, b;
    DWORD t0, before, after;
    int i;

    fixture(L"race", dir);
    CreateDirectoryW(dir, NULL);
    fixture(L"race\\eeprom.bin", path);
    build_save(img, plain);
    put_bytes(path, img, LSAVE_FILE_SIZE);

    /* 1. a game holds the save; the launcher edits and commits meanwhile */
    launcher_save_load(&s, path);
    launcher_save_get(&s, 0, &o, NULL);
    o.music = 7;
    launcher_save_set(&s, 0, &o);
    fixture(L"race\\o1", out);
    a = spawn_stand_in(path, out, 5000, 1500);
    ck(a && wait_marker(out, L"held", 5000), "race 1: the game took the save's lock");
    ck(sl_save_lock_acquire_w(path, 0, &lk) == SL_SAVE_LOCK_BUSY, "race 1: the launcher cannot take it while the game holds it");
    lk.handle = NULL;
    ck(launcher_save_commit(&s, path, backup, &lk) == LSAVE_COMMIT_NOT_LOCKED, "race 1: and so cannot commit");
    memset(&ui, 0, sizeof ui);
    wcscpy(ui.data_dir, dir);
    load_game_save(&ui);
    toggle_flip(&ui, row_for(SP_SAVE_SIGHT));
    g_boxes = 0;
    ck(!save_all(&ui) && g_boxes == 1 && wcsstr(g_box, L"Nothing was saved"),
       "race 1: Save refuses through the lock alone (no process-name match: the stand-in is not sightline-game.exe)");
    end_stand_in(a);
    ck(has_marker(out, L"wrote"), "race 1: the game wrote its session");
    fixture(L"race\\eeprom.bin.backup-r1", backup);
    ck(commit_locked(&s, path, backup) == LSAVE_COMMIT_CHANGED_OUTSIDE,
       "race 1: after the game ends, the launcher's stale edit is refused (changed since read)");
    get_save(path, disk);
    ck(disk[LSAVE_FILE_SIZE - 1] == (unsigned char)(img[LSAVE_FILE_SIZE - 1] ^ 0x5A) &&
       disk[0x20 + 0x0A] == img[0x20 + 0x0A], "race 1: the game's write is kept, the stale launcher edit is not applied");

    /* 2. the launcher is inside its commit window when a game starts */
    memcpy(img, disk, LSAVE_FILE_SIZE);
    launcher_save_load(&s, path);
    launcher_save_get(&s, 0, &o, NULL);
    o.music = 9;
    launcher_save_set(&s, 0, &o);
    ck(sl_save_lock_acquire_w(path, 0, &lk) == SL_SAVE_LOCK_HELD, "race 2: the launcher holds the lock");
    fixture(L"race\\o2", out);
    b = spawn_stand_in(path, out, 5000, 0);
    ck(b && wait_marker(out, L"started", 5000), "race 2: a game starts");
    Sleep(500);
    ck(!has_marker(out, L"held") && !has_marker(out, L"read.bin"),
       "race 2: the game waits for the lock and has not read the save");
    fixture(L"race\\eeprom.bin.backup-r2", backup);
    ck(launcher_save_commit(&s, path, backup, &lk) == LSAVE_COMMIT_OK, "race 2: the launcher commits");
    sl_save_lock_release(&lk);
    end_stand_in(b);
    {
        wchar_t rb[PATH_CAP];
        swprintf(rb, PATH_CAP, L"%ls\\read.bin", out);
        get_save(rb, seen);
    }
    get_save(path, disk);
    ck(has_marker(out, L"held") && seen[0x20 + 0x0A] == 9, "race 2: the game then reads the launcher's edit");
    ck(disk[0x20 + 0x0A] == 9 && has_marker(out, L"wrote"),
       "race 2: the game's later write carries the edit - not lost");

    /* 3. a second game on the same save */
    fixture(L"race\\o3a", out);
    a = spawn_stand_in(path, out, 5000, 2500);
    ck(a && wait_marker(out, L"held", 5000), "race 3: the first game holds the save");
    memcpy(img, disk, LSAVE_FILE_SIZE);
    fixture(L"race\\o3b", p2);
    t0 = GetTickCount();
    b = spawn_stand_in(path, p2, 400, 0);
    ck(b && wait_marker(p2, L"done", 4000) && GetTickCount() - t0 < 4000, "race 3: the second game gives up waiting promptly");
    ck(has_marker(p2, L"busy") && !has_marker(p2, L"read.bin") && !has_marker(p2, L"wrote"),
       "race 3: and stops without reading or writing the save");
    {
        DWORD code = 0;
        ck(WaitForSingleObject(b, 5000) == WAIT_OBJECT_0 && GetExitCodeProcess(b, &code) &&
           code == SL_SAVE_LOCK_EXIT_BUSY, "race 3: with the session's BUSY exit status");
    }
    end_stand_in(b);
    end_stand_in(a);
    get_save(path, disk);
    ck(disk[LSAVE_FILE_SIZE - 1] == (unsigned char)(img[LSAVE_FILE_SIZE - 1] ^ 0x5A),
       "race 3: only the first game's write is in the save");

    /* 4. a holder that dies */
    fixture(L"race\\o4", out);
    a = spawn_stand_in(path, out, 5000, 60000);
    ck(a && wait_marker(out, L"held", 5000), "race 4: a game holds the save");
    TerminateProcess(a, 9);
    WaitForSingleObject(a, 5000);
    CloseHandle(a);
    ck(sl_save_lock_acquire_w(path, 2000, &lk) == SL_SAVE_LOCK_HELD, "race 4: its lock is free once it is gone");
    sl_save_lock_release(&lk);
    swprintf(p2, PATH_CAP, L"%ls.lock", path);
    ck(GetFileAttributesW(p2) == INVALID_FILE_ATTRIBUTES, "race 4: no lock file is left behind");

    /* 5. saves in different folders do not contend; one save under another
     *    spelling of its folder does */
    {
        wchar_t other[PATH_CAP], spelled[PATH_CAP];
        fixture(L"race-other", other);
        CreateDirectoryW(other, NULL);
        fixture(L"race-other\\eeprom.bin", other);
        swprintf(spelled, PATH_CAP, L"%ls\\.\\EEPROM.BIN", dir);
        ck(sl_save_lock_acquire_w(path, 0, &lk) == SL_SAVE_LOCK_HELD &&
           sl_save_lock_acquire_w(other, 0, &lk2) == SL_SAVE_LOCK_HELD, "race 5: two player folders lock independently");
        sl_save_lock_release(&lk2);
        ck(sl_save_lock_acquire_w(spelled, 0, &lk2) == SL_SAVE_LOCK_BUSY, "race 5: the same save spelled differently is the same lock");
        sl_save_lock_release(&lk2);
        sl_save_lock_release(&lk);
    }

    /* 6. failure paths: no hang, no write */
    {
        wchar_t bad[PATH_CAP], lockdir[PATH_CAP];
        fixture(L"race-fail", bad);
        CreateDirectoryW(bad, NULL);
        fixture(L"race-fail\\eeprom.bin", bad);
        put_bytes(bad, img, LSAVE_FILE_SIZE);
        swprintf(lockdir, PATH_CAP, L"%ls.lock", bad);
        CreateDirectoryW(lockdir, NULL);                  /* the lock's name is taken by a folder */
        t0 = GetTickCount();
        ck(sl_save_lock_acquire_w(bad, 300, &lk) == SL_SAVE_LOCK_FAILED && GetTickCount() - t0 < 3000 && !lk.handle,
           "race 6: a lock name taken by a folder is FAILED (not BUSY), within its wait");
        t0 = GetTickCount();
        ck(sl_save_lock_acquire_w(bad, SL_SAVE_LOCK_GAME_WAIT_MS, &lk) == SL_SAVE_LOCK_FAILED &&
           GetTickCount() - t0 < 1500, "race 6: and at once - no waiting on a folder");
        fixture(L"race\\o6", out);
        a = spawn_stand_in(bad, out, 300, 0);
        ck(a && wait_marker(out, L"done", 5000) && has_marker(out, L"failed") && !has_marker(out, L"held") &&
           !has_marker(out, L"read.bin") && !has_marker(out, L"wrote"),
           "race 6: a game that cannot lock its save stops before reading or writing it");
        {
            DWORD code = 0;
            ck(a && WaitForSingleObject(a, 5000) == WAIT_OBJECT_0 && GetExitCodeProcess(a, &code) &&
               code == SL_SAVE_LOCK_EXIT_FAILED, "race 6: with the session's FAILED exit status");
        }
        end_stand_in(a);
        RemoveDirectoryW(lockdir);
        ck(sl_save_lock_acquire_w(L"Q:\\no-such-root\\x\\eeprom.bin", 2000, &lk) == SL_SAVE_LOCK_FAILED ||
           GetDriveTypeW(L"Q:\\") != DRIVE_NO_ROOT_DIR, "race 6: an unreachable folder fails at once (not BUSY)");
        sl_save_lock_release(&lk);
    }

    /* 7. no handle leaks across many takes and failed takes */
    sl_save_lock_acquire_w(path, 0, &lk);
    sl_save_lock_release(&lk);
    GetProcessHandleCount(GetCurrentProcess(), &before);
    for (i = 0; i < 200; i++) {
        sl_save_lock_acquire_w(path, 0, &lk);
        if (i % 2 == 0) {
            ck(sl_save_lock_acquire_w(path, 0, &lk2) == SL_SAVE_LOCK_BUSY, "race 7: held means busy to a second take");
            sl_save_lock_release(&lk2);
        }
        sl_save_lock_release(&lk);
    }
    GetProcessHandleCount(GetCurrentProcess(), &after);
    ck(after <= before, "race 7: no handle leaked over 200 cycles");

    /* 8. access denied is never "another Sightline": a lock name that stays
     *    unwritable is FAILED after the short grace; one that is only being
     *    deleted by its last holder is taken once it goes, even without a
     *    wait - the launcher's check right after a game exits */
    {
        wchar_t den[PATH_CAP], denlock[PATH_CAP];
        HANDLE h, closer;
        fixture(L"race-denied", den);
        CreateDirectoryW(den, NULL);
        fixture(L"race-denied\\eeprom.bin", den);
        swprintf(denlock, PATH_CAP, L"%ls.lock", den);
        h = CreateFileW(denlock, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_READONLY, NULL);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        t0 = GetTickCount();
        ck(sl_save_lock_acquire_w(den, 0, &lk) == SL_SAVE_LOCK_FAILED && !lk.handle &&
           GetTickCount() - t0 >= SL_SAVE_LOCK_DENIED_GRACE_MS - 50 && GetTickCount() - t0 < 3000,
           "race 8: a lasting access-denied lock is FAILED after the grace, not BUSY");
        SetFileAttributesW(denlock, FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(denlock);

        /* a delete-pending lock file: classic disposition on an open handle */
        h = CreateFileW(denlock, GENERIC_READ | GENERIC_WRITE | DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        {
            FILE_DISPOSITION_INFO del = { TRUE };
            ck(h != INVALID_HANDLE_VALUE && SetFileInformationByHandle(h, FileDispositionInfo, &del, sizeof del),
               "race 8: a lock file left delete-pending");
        }
        closer = CreateThread(NULL, 0, close_after_200ms, h, 0, NULL);
        t0 = GetTickCount();
        ck(sl_save_lock_acquire_w(den, 0, &lk) == SL_SAVE_LOCK_HELD && GetTickCount() - t0 < SL_SAVE_LOCK_DENIED_GRACE_MS,
           "race 8: a delete-pending lock is taken once it goes, even with no wait");
        sl_save_lock_release(&lk);
        if (closer) { WaitForSingleObject(closer, 5000); CloseHandle(closer); }
    }
}

/* The launcher's start routes (Play, and the no-window launch) on a save a
 * game could not reserve: BUSY and FAILED are told apart, each refuses with
 * one message of its own, and a free save starts with none. */
static void test_launch_refusal(void)
{
    static unsigned char img[LSAVE_FILE_SIZE];
    static const int plain[4] = { 0, 1, 2, 3 };
    wchar_t dir[PATH_CAP], path[PATH_CAP], out[PATH_CAP], lockdir[PATH_CAP], filedir[PATH_CAP];
    HANDLE a;
    int r;

    fixture(L"refuse", dir);
    CreateDirectoryW(dir, NULL);
    save_file_path(dir, path);
    build_save(img, plain);
    put_bytes(path, img, LSAVE_FILE_SIZE);

    g_boxes = 0;
    ck(save_reservation(dir) == SL_SAVE_LOCK_HELD && refuse_unusable_save(dir) == 0 && g_boxes == 0,
       "refuse: a free save starts, with no message");
    {
        sl_save_lock lk;
        ck(sl_save_lock_acquire_w(path, 0, &lk) == SL_SAVE_LOCK_HELD, "refuse: the check gave the lock back");
        sl_save_lock_release(&lk);
    }

    fixture(L"refuse\\o1", out);
    a = spawn_stand_in(path, out, 5000, 3000);
    ck(a && wait_marker(out, L"held", 5000), "refuse: a game holds the save");
    g_boxes = 0;
    r = refuse_unusable_save(dir);
    ck(r == SL_SAVE_LOCK_BUSY && g_boxes == 1 && wcscmp(g_box, LAUNCHER_IN_USE_NOTE) == 0,
       "refuse: BUSY refuses with the already-running message");
    end_stand_in(a);

    swprintf(lockdir, PATH_CAP, L"%ls.lock", path);
    CreateDirectoryW(lockdir, NULL);
    g_boxes = 0;
    r = refuse_unusable_save(dir);
    ck(r == SL_SAVE_LOCK_FAILED && g_boxes == 1 && wcscmp(g_box, LAUNCHER_UNRESERVABLE_NOTE) == 0 &&
       !wcsstr(g_box, L"already running"), "refuse: FAILED refuses too, and does not claim a game is running");
    RemoveDirectoryW(lockdir);

    /* a player data folder that is a file: nothing can be made under it */
    fixture(L"refuse-file", filedir);
    put_bytes(filedir, "x", 1);
    g_boxes = 0;
    ck(refuse_unusable_save(filedir) == SL_SAVE_LOCK_FAILED && g_boxes == 1 &&
       wcscmp(g_box, LAUNCHER_UNRESERVABLE_NOTE) == 0, "refuse: an unusable data folder is FAILED and refused");

    g_boxes = 0;
    ck(refuse_unusable_save(dir) == 0 && g_boxes == 0, "refuse: once free again, the save starts");
}

/* save_all's order and what it says when a step fails: the game save is
 * written first; a failure there leaves config.ini as it was; a config
 * failure after it says the save options WERE saved. Neither case reaches
 * the launcher preferences (HKCU in the installed builds). */
static void test_save_all_partial(void)
{
    static const int plain[4] = { 0, 1, 2, 3 };
    static unsigned char img[LSAVE_FILE_SIZE], disk[LSAVE_FILE_SIZE];
    static char cfg_before[4096], cfg_after[4096];
    static struct launcher_state ui;
    wchar_t dir[PATH_CAP], save[PATH_CAP], cfg[PATH_CAP];
    const char cfg_text[] = "version=1\r\nvsync=0\r\n";

    fixture(L"partial", dir);
    CreateDirectoryW(dir, NULL);
    save_file_path(dir, save);
    config_path(dir, cfg);
    build_save(img, plain);

    /* (a) the save cannot be written */
    put_bytes(save, img, LSAVE_FILE_SIZE);
    put_bytes(cfg, cfg_text, strlen(cfg_text));
    memset(&ui, 0, sizeof ui);
    wcscpy(ui.data_dir, dir);
    ck(launcher_store_load(cfg) == LAUNCHER_STORE_OK, "partial: config loaded");
    load_game_save(&ui);
    sl_settings_set(SL_SET_VSYNC, 1);
    toggle_flip(&ui, row_for(SP_SAVE_AMMO));
    SetFileAttributesW(save, FILE_ATTRIBUTE_READONLY);
    g_boxes = 0;
    ck(!save_all(&ui) && g_boxes == 1 && wcsstr(g_box, L"nothing else was saved"),
       "partial a: the save write fails first and says nothing else was saved");
    SetFileAttributesW(save, FILE_ATTRIBUTE_NORMAL);
    get_bytes(cfg, cfg_after, sizeof cfg_after);
    ck(strcmp(cfg_after, cfg_text) == 0, "partial a: config.ini is untouched");
    get_save(save, disk);
    ck(memcmp(disk, img, LSAVE_FILE_SIZE) == 0, "partial a: the save is untouched");

    /* (b) the save is written, then config.ini cannot be */
    ck(launcher_store_load(cfg) == LAUNCHER_STORE_OK, "partial: config reloaded");
    load_game_save(&ui);
    sl_settings_set(SL_SET_VSYNC, 1);
    toggle_flip(&ui, row_for(SP_SAVE_AMMO));
    get_bytes(cfg, cfg_before, sizeof cfg_before);
    SetFileAttributesW(cfg, FILE_ATTRIBUTE_READONLY);
    g_boxes = 0;
    ck(!save_all(&ui) && g_boxes == 1 && wcsstr(g_box, L"game save options were saved"),
       "partial b: a config failure after the save says the save options were saved");
    SetFileAttributesW(cfg, FILE_ATTRIBUTE_NORMAL);
    get_bytes(cfg, cfg_after, sizeof cfg_after);
    get_save(save, disk);
    ck(strcmp(cfg_after, cfg_before) == 0 && memcmp(disk, img, LSAVE_FILE_SIZE) != 0 &&
       !launcher_save_dirty(&ui.save), "partial b: the save holds the edit, config.ini does not");
    ck(launcher_store_dirty(), "partial b: the config change is still pending");
}

/* ------------------------------------------------------- paths and run -- */

static void test_paths(void)
{
    wchar_t data[PATH_CAP], cfg[PATH_CAP], env[PATH_CAP];
    ck(player_dir_path(data, PATH_CAP), "paths: player folder resolves");
    ck(config_path(data, cfg) && wcslen(cfg) > 11 && _wcsicmp(cfg + wcslen(cfg) - 11, L"\\config.ini") == 0,
       "paths: the config is config.ini in the player folder");
#ifdef SL_PORTABLE
    {
        wchar_t base[PATH_CAP], want[PATH_CAP];
        app_dir(base, PATH_CAP);
        join(want, PATH_CAP, base, L"player-data");
        ck(_wcsicmp(data, want) == 0, "paths: portable data lives beside the program");
    }
#else
    {
        wchar_t local[PATH_CAP], want[PATH_CAP];
        DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, PATH_CAP);
        ck(n > 0 && n < PATH_CAP, "paths: LOCALAPPDATA is set");
        join(want, PATH_CAP, local, SL_PLAYER_DATA_NAME);
        ck(_wcsicmp(data, want) == 0,
           "paths: installed data folder = the game's root (LOCALAPPDATA) + the build's folder name");
    }
#endif
    SetEnvironmentVariableW(L"SL_CONFIG", NULL);
    SetEnvironmentVariableW(L"SL_ASSET_OVERRIDE_DIR", NULL);
    ck(prepare_player_environment(g_root), "paths: game environment prepared");
    config_path(g_root, cfg);
#if defined(SL_PREVIEW_ISOLATED) || defined(SL_PORTABLE)
    ck(GetEnvironmentVariableW(L"SL_CONFIG", env, PATH_CAP) && wcscmp(env, cfg) == 0,
       "paths: the preview / portable game is pointed at the same config.ini the launcher edits");
    {
        /* The game's model-override folder (sl_asset_override_dir) defaults
         * to %LOCALAPPDATA%\sightline\assets - the installed release's. */
        wchar_t want[PATH_CAP], longer[PATH_CAP], deep[PATH_CAP];
        size_t i;
        join(want, PATH_CAP, g_root, L"assets");
        ck(GetEnvironmentVariableW(L"SL_ASSET_OVERRIDE_DIR", env, PATH_CAP) && wcscmp(env, want) == 0,
           "paths: the preview / portable game's model overrides are read from <data>\\assets, not the installed release's folder");
        SetEnvironmentVariableW(L"SL_ASSET_OVERRIDE_DIR", L"C:\\sl-deliberate-override");
        ck(prepare_player_environment(g_root) &&
           GetEnvironmentVariableW(L"SL_ASSET_OVERRIDE_DIR", env, PATH_CAP) &&
           wcscmp(env, L"C:\\sl-deliberate-override") == 0,
           "paths: an inherited SL_ASSET_OVERRIDE_DIR (a deliberate override) is kept");
        SetEnvironmentVariableW(L"SL_ASSET_OVERRIDE_DIR", L"");
        ck(prepare_player_environment(g_root) &&
           GetEnvironmentVariableW(L"SL_ASSET_OVERRIDE_DIR", env, PATH_CAP) && wcscmp(env, want) == 0,
           "paths: an empty inherited SL_ASSET_OVERRIDE_DIR becomes <data>\\assets");
        /* The game takes the value only when strlen + 1 < 512; a longer one
         * is ignored and the installed release's folder used instead. */
        wcscpy(longer, L"C:\\");
        for (i = wcslen(longer); i < 510; i++) longer[i] = L'x';
        longer[510] = L'\0';
        SetEnvironmentVariableW(L"SL_ASSET_OVERRIDE_DIR", longer);
        ck(prepare_player_environment(g_root),
           "paths: a 510-byte inherited override folder (the game's limit) is accepted");
        longer[510] = L'x'; longer[511] = L'\0';
        SetEnvironmentVariableW(L"SL_ASSET_OVERRIDE_DIR", longer);
        ck(!prepare_player_environment(g_root),
           "paths: a 511-byte inherited override folder, which the game would ignore, refuses the launch");
        SetEnvironmentVariableW(L"SL_ASSET_OVERRIDE_DIR", NULL);
        /* A data folder whose <data>\assets is 511 bytes: refused, not
         * started against the installed release's folder. */
        wcscpy(deep, L"C:\\");
        for (i = wcslen(deep); i < 511 - 7; i++) deep[i] = L'd';
        deep[511 - 7] = L'\0';
        ck(!prepare_player_environment(deep),
           "paths: a data folder whose assets folder exceeds the game's limit refuses the launch");
        SetEnvironmentVariableW(L"SL_ASSET_OVERRIDE_DIR", NULL);
        deep[511 - 8] = L'\0';
        ck(prepare_player_environment(deep) &&
           GetEnvironmentVariableW(L"SL_ASSET_OVERRIDE_DIR", env, PATH_CAP) == 510,
           "paths: a data folder whose assets folder is exactly the game's limit is accepted");
        SetEnvironmentVariableW(L"SL_ASSET_OVERRIDE_DIR", NULL);
        prepare_player_environment(g_root);
    }
#else
    ck(GetEnvironmentVariableW(L"SL_CONFIG", env, PATH_CAP) == 0,
       "paths: the installed game reads its default config.ini (no override set)");
    ck(GetEnvironmentVariableW(L"SL_ASSET_OVERRIDE_DIR", env, PATH_CAP) == 0,
       "paths: the installed game reads its default model-override folder (no override set)");
    SetEnvironmentVariableW(L"SL_ASSET_OVERRIDE_DIR", L"C:\\sl-deliberate-override");
    ck(prepare_player_environment(g_root) &&
       GetEnvironmentVariableW(L"SL_ASSET_OVERRIDE_DIR", env, PATH_CAP) &&
       wcscmp(env, L"C:\\sl-deliberate-override") == 0,
       "paths: the installed launcher passes an inherited SL_ASSET_OVERRIDE_DIR through unchanged");
#endif
    SetEnvironmentVariableW(L"SL_ASSET_OVERRIDE_DIR", NULL);
}

static void test_running_game(struct launcher_state *s, const char *self_arg0)
{
    wchar_t self[PATH_CAP], copy[PATH_CAP], path[PATH_CAP], cmd[PATH_CAP];
    static char text[LAUNCHER_STORE_CAP];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    int i, running = 0;
    (void)self_arg0;
    if (game_running()) {
        puts("  note: a sightline-game.exe is already running; the not-running check is skipped");
    } else {
        ck(!game_running(), "running: no game process");
    }
    GetModuleFileNameW(NULL, self, PATH_CAP);
    fixture(SL_GAME_IMAGE, copy);
    ck(CopyFileW(self, copy, FALSE), "running: an idle stand-in named sightline-game.exe prepared");
    swprintf(cmd, PATH_CAP, L"\"%ls\" --idle", copy);
    ZeroMemory(&si, sizeof si); si.cb = sizeof si;
    ZeroMemory(&pi, sizeof pi);
    if (!CreateProcessW(copy, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, g_root, &si, &pi)) {
        ck(0, "running: stand-in started");
        return;
    }
    for (i = 0; i < 50 && !running; i++) { running = game_running(); if (!running) Sleep(50); }
    ck(running, "running: the stand-in is seen as a running game");
    fixture(L"running.ini", path);
    put_bytes(path, "version=1\r\n", 11);
    wcscpy(s->data_dir, g_root);
    {
        wchar_t cfg[PATH_CAP];
        config_path(g_root, cfg);
        put_bytes(cfg, "version=1\r\n", 11);
        ck(launcher_store_load(cfg) == LAUNCHER_STORE_OK, "running: load");
        if (save_editable(s)) {
            static unsigned char was[LSAVE_FILE_SIZE], now[LSAVE_FILE_SIZE];
            wchar_t sp[PATH_CAP];
            save_file_path(g_root, sp);
            get_save(sp, was);
            toggle_flip(s, row_for(SP_SAVE_SIGHT));
            g_boxes = 0;
            ck(launcher_save_dirty(&s->save) && !save_all(s) && g_boxes == 1 && wcsstr(g_box, L"running"),
               "running: a game-save edit alone is refused while the game runs");
            get_save(sp, now);
            ck(memcmp(was, now, LSAVE_FILE_SIZE) == 0, "running: the game save is untouched");
            load_game_save(s);
        } else {
            ck(0, "running: the game-save fixture is loaded for this check");
        }
        sl_settings_set(SL_SET_VSYNC, 1);
        g_boxes = 0;
        ck(!save_all(s), "running: save refused while the game runs");
        ck(g_boxes == 1 && wcsstr(g_box, L"running") != NULL, "running: the player is told why");
        get_bytes(cfg, text, sizeof text);
        ck(strcmp(text, "version=1\r\n") == 0, "running: the config is untouched");
        TerminateProcess(pi.hProcess, 0);
        WaitForSingleObject(pi.hProcess, 5000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        /* another writer, then a save: refused, reloaded, explained */
        put_bytes(cfg, "version=1\r\nshow_fps=1\r\n", 23);
        g_boxes = 0;
        if (!game_running()) {
            ck(!save_all(s), "running: a config changed since load is not overwritten");
            ck(g_boxes == 1 && wcsstr(g_box, L"changed") != NULL, "running: the player is told it changed");
            ck(sl_settings_get(SL_SET_SHOW_FPS) == 1 && sl_settings_get(SL_SET_VSYNC) == 0 && !launcher_store_dirty(),
               "running: the launcher now shows the newer file");
            get_bytes(cfg, text, sizeof text);
            ck(strcmp(text, "version=1\r\nshow_fps=1\r\n") == 0, "running: the newer file is untouched");
        }
    }
    DeleteFileW(copy);
}

/* ------------------------------------------------- pages and features --
 * Which page every setting is on, the parent features their rows depend on,
 * keyboard focus and tab order, and the Updates page. */

static int row_index_of(int setting)
{
    int r;
    for (r = 0; r < ROW_COUNT; r++)
        if (g_rows[r].setting == setting && g_rows[r].kind != RK_HEAD && g_rows[r].kind != RK_NOTE &&
            row_in_build(&g_rows[r]))
            return r;
    return -1;
}

static int variant_in_build(int variant)
{
    struct row_def d;
    memset(&d, 0, sizeof d);
    d.variant = (unsigned char)variant;
    return row_in_build(&d);
}

static void test_pages(void)
{
    /* Every setting the pages offered before the Updates page was added
     * (Window mode, Resolution and Aspect ratio then on DISPLAY, Check for
     * updates on start on EXTRAS) plus the Updates actions: each exactly
     * once, on the page named here, and nothing else interactive. */
    static const struct { short setting; unsigned char page, variant; } want[] = {
        { SP_PRESENTATION, PG_PLAY, V_ALL }, { SP_WINDOW_MODE, PG_PLAY, V_ALL },
        { SP_RESOLUTION, PG_PLAY, V_ALL }, { SP_ASPECT, PG_PLAY, V_ALL },
        { SP_PRESET, PG_PLAY, V_ALL },
        { SL_SET_VSYNC, PG_DISPLAY, V_ALL }, { SP_RENDER_FPS, PG_DISPLAY, V_ALL },
        { SL_SET_SHOW_FPS, PG_DISPLAY, V_ALL }, { SP_FOV, PG_DISPLAY, V_ALL },
        { SL_SET_MOUSE_INVERT_Y, PG_CONTROLS, V_ALL }, { SL_SET_MOUSE_SENSITIVITY, PG_CONTROLS, V_ALL },
        { SL_SET_SCOPED_MOUSE_SENSITIVITY, PG_CONTROLS, V_ALL }, { SL_SET_LOOK_UPDOWN, PG_CONTROLS, V_ALL },
        { SP_STICK, PG_CONTROLS, V_ALL }, { SL_SET_PAD_LOOK_SENSITIVITY, PG_CONTROLS, V_ALL },
        { SL_SET_PAD_LOOK_DEADZONE, PG_CONTROLS, V_ALL }, { SL_SET_PAD_MOVE_DEADZONE, PG_CONTROLS, V_ALL },
        { SL_SET_SPRINT_ENABLED, PG_GAMEPLAY, V_ALL }, { SL_SET_SPRINT_MODE, PG_GAMEPLAY, V_ALL },
        { SL_SET_CROUCH_MODE, PG_GAMEPLAY, V_ALL }, { SL_SET_AIM_CONTROL, PG_GAMEPLAY, V_ALL },
        { SL_SET_WEAPON_WHEEL, PG_GAMEPLAY, V_ALL }, { SL_SET_WEAPON_WHEEL_MODE, PG_GAMEPLAY, V_ALL },
        { SL_SET_WORLD_DETAIL, PG_GRAPHICS, V_ALL }, { SL_SET_OPTIMIZED_RENDERING, PG_GRAPHICS, V_ALL },
        /* Master volume is a config row and the two volumes beside it are save
         * fields; all three are on SAVE FILES because that is where a player
         * looks for the volume, and the page's note says which file each one
         * is kept in. */
        { SL_SET_MASTER_VOLUME, PG_SAVES, V_ALL },
        { SP_SAVE_FILE, PG_SAVES, V_ALL }, { SP_SAVE_MUSIC, PG_SAVES, V_ALL },
        { SP_SAVE_EFFECTS, PG_SAVES, V_ALL }, { SP_SAVE_AUTOAIM, PG_SAVES, V_ALL },
        { SP_SAVE_SIGHT, PG_SAVES, V_ALL }, { SP_SAVE_AMMO, PG_SAVES, V_ALL },
        { SP_SAVE_LOOKAHEAD, PG_SAVES, V_ALL }, { SP_SAVE_SCREEN, PG_SAVES, V_ALL },
        { SP_SAVE_RATIO, PG_SAVES, V_ALL },
        { SP_SHOW_LAUNCHER, PG_EXTRAS, V_ALL }, { SP_RECORD, PG_RECORDING, V_ALL },
        { SP_SHARE_PICK, PG_RECORDING, V_ALL }, { SP_SHARE_NOW, PG_RECORDING, V_ALL },
        { SP_SHARE_OPEN, PG_RECORDING, V_ALL },
        { SP_CHEATS, PG_EXTRAS, V_ALL }, { SP_ALL_LEVELS, PG_EXTRAS, V_ALL },
        { SP_CRASH, PG_EXTRAS, V_ALL },
        { SP_CHECK_UPDATES, PG_UPDATES, V_INSTALLED }, { SP_CHECK_NOW, PG_UPDATES, V_INSTALLED },
        { SP_RELEASES, PG_UPDATES, V_ALL },
    };
    char where[128];
    size_t w;
    int r;
    for (w = 0; w < sizeof want / sizeof want[0]; w++) {
        int count = 0, page_ok = 1, expect = variant_in_build(want[w].variant);
        for (r = 0; r < ROW_COUNT; r++) {
            const struct row_def *d = &g_rows[r];
            if (d->setting != want[w].setting || d->kind == RK_HEAD || d->kind == RK_NOTE || !row_in_build(d)) continue;
            count++;
            if (d->page != want[w].page) page_ok = 0;
        }
        snprintf(where, sizeof where, "pages: setting %d is on page %d exactly %s", want[w].setting, want[w].page,
                 expect ? "once" : "never in this build");
        ck(count == expect && page_ok, where);
    }
    for (r = 0; r < ROW_COUNT; r++) {
        const struct row_def *d = &g_rows[r];
        int known = 0;
        if (d->kind == RK_HEAD || d->kind == RK_NOTE || !row_in_build(d)) continue;
        for (w = 0; w < sizeof want / sizeof want[0]; w++)
            if (want[w].setting == d->setting && variant_in_build(want[w].variant)) known = 1;
        snprintf(where, sizeof where, "pages: row %d (\"%ls\") is one of the listed settings", r, d->label);
        ck(known, where);
    }
    r = row_index_of(SL_SET_SPRINT_ENABLED);
    ck(r >= 0 && g_rows[r].kind == RK_TOGGLE && wcscmp(g_rows[r].label, L"Enable Sprint") == 0,
       "pages: the sprint check box reads \"Enable Sprint\"");
    r = row_index_of(SL_SET_WEAPON_WHEEL);
    ck(r >= 0 && g_rows[r].kind == RK_TOGGLE && wcscmp(g_rows[r].label, L"Enable Weapon Wheel") == 0,
       "pages: the wheel check box reads \"Enable Weapon Wheel\"");
    ck(row_index_of(SP_CHECK_UPDATES) < 0 || g_rows[row_index_of(SP_CHECK_UPDATES)].page == PG_UPDATES,
       "pages: Check for updates on start is on UPDATES, not EXTRAS");
    ck(wcscmp(g_page_names[PG_UPDATES], L"UPDATES") == 0, "pages: the UPDATES tab exists");
    {
        struct launcher_state state = { 0 };
        ck(pref_slot(&state, SP_ALL_LEVELS) == &state.unlock_levels,
           "pages: All Levels has its own launcher preference");
        ck(!launcher_prefs_dirty(&state), "pages: unchanged All Levels preference is clean");
        state.unlock_levels = 1;
        ck(launcher_prefs_dirty(&state), "pages: changing All Levels marks preferences dirty");
    }
}

static void show_offscreen(struct launcher_state *s, int show)
{
    SetWindowPos(s->window, NULL, -32000, -32000, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
}

/* The tab order from a page's tab: only enabled, visible controls, and the
 * page's own controls top to bottom, left to right. */
static void check_tab_order(struct launcher_state *s, const char *what)
{
    HWND seq[MAX_CONTROLS + 16], w = s->nav[s->page];
    int n = 0, i, ok = 1, ordered = 1, missing = 0;
    RECT prev = { 0, 0, 0, 0 }, cur;
    int have_prev = 0;
    char where[160];
    for (i = 0; i < MAX_CONTROLS + 16; i++) {
        w = GetNextDlgTabItem(s->window, w, FALSE);
        if (!w || w == s->nav[s->page]) break;
        seq[n++] = w;
    }
    for (i = 0; i < n; i++) {
        if (!IsWindowEnabled(seq[i]) || !(GetWindowLongW(seq[i], GWL_STYLE) & WS_VISIBLE)) ok = 0;
    }
    for (i = 0; i < n; i++) {
        int k, mine = 0;
        for (k = 0; k < s->control_count; k++)
            if (s->controls[k] == seq[i] && s->control_page[k] == s->page) mine = 1;
        if (!mine) continue;
        cur = client_rect_of(s, seq[i]);
        /* down the page, along a row, or on to the next column to the right
         * (the bindings grid is read column by column) */
        if (have_prev && !(cur.top > prev.top || (cur.top == prev.top && cur.left > prev.left) ||
                           cur.left >= prev.right))
            ordered = 0;
        prev = cur;
        have_prev = 1;
    }
    for (i = 0; i < s->control_count; i++) {
        int k, found = 0;
        wchar_t cls[16];
        if (!control_on(s, i) || !IsWindowEnabled(s->controls[i])) continue;
        GetClassNameW(s->controls[i], cls, 16);
        if (_wcsicmp(cls, L"Button") != 0) continue;
        for (k = 0; k < n; k++) if (seq[k] == s->controls[i]) found = 1;
        if (!found) missing++;
    }
    snprintf(where, sizeof where, "tab order, %s: %d stops, none hidden or disabled", what, n);
    ck(n > 0 && ok, where);
    snprintf(where, sizeof where, "tab order, %s: the page's controls in reading order", what);
    ck(ordered, where);
    snprintf(where, sizeof where, "tab order, %s: every enabled control of the page is a stop", what);
    ck(missing == 0, where);
}

static void test_dependencies(struct launcher_state *s)
{
    static const struct { int parent, child; const char *name; } pairs[2] = {
        { SL_SET_SPRINT_ENABLED, SL_SET_SPRINT_MODE, "sprint" },
        { SL_SET_WEAPON_WHEEL, SL_SET_WEAPON_WHEEL_MODE, "weapon wheel" },
    };
    wchar_t path[PATH_CAP];
    char where[160];
    int k;
    fixture(L"depend.ini", path);
    ck(put_bytes(path, "version=1\r\n", 11) && launcher_store_load(path) == LAUNCHER_STORE_OK,
       "depend: a fresh config loaded");
    select_page(s, PG_GAMEPLAY);
    for (k = 0; k < 2; k++) {
        int pr = row_index_of(pairs[k].parent), cr = row_index_of(pairs[k].child);
        HWND toggle, c0, c1;
        if (pr < 0 || cr < 0) { ck(0, "depend: rows present"); continue; }
        toggle = GetDlgItem(s->window, ROW_ID(pr, 0));
        c0 = GetDlgItem(s->window, ROW_ID(cr, 0));
        c1 = GetDlgItem(s->window, ROW_ID(cr, 1));
        sl_settings_set(pairs[k].parent, 1);
        refresh(s);
        on_command(s, ROW_ID(cr, 1), c1);
        snprintf(where, sizeof where, "depend %s: with the feature on its mode is live and takes Toggle", pairs[k].name);
        ck(sl_settings_get(pairs[k].child) == 1 && IsWindowEnabled(c0) && IsWindowEnabled(c1), where);
        on_command(s, ROW_ID(pr, 0), toggle);
        snprintf(where, sizeof where, "depend %s: a click on the check box turns the feature off", pairs[k].name);
        ck(sl_settings_get(pairs[k].parent) == 0 && !toggle_value(s, &g_rows[pr]), where);
        snprintf(where, sizeof where, "depend %s: its mode is disabled while the feature is off", pairs[k].name);
        ck(!IsWindowEnabled(c0) && !IsWindowEnabled(c1) && !choice_enabled(s, &g_rows[cr], 0), where);
        on_command(s, ROW_ID(cr, 0), c0);
        choice_set(s, &g_rows[cr], 0);
        snprintf(where, sizeof where, "depend %s: the disabled mode keeps Toggle and refuses a change", pairs[k].name);
        ck(sl_settings_get(pairs[k].child) == 1 && owner_active(s, ROW_ID(cr, 1)), where);
        on_command(s, ROW_ID(pr, 0), toggle);
        snprintf(where, sizeof where, "depend %s: turning the feature back on restores Toggle", pairs[k].name);
        ck(sl_settings_get(pairs[k].parent) == 1 && IsWindowEnabled(c0) && IsWindowEnabled(c1) &&
           sl_settings_get(pairs[k].child) == 1, where);
    }
    {   /* both features off with their modes kept: written and read back */
        sl_settings_set(SL_SET_SPRINT_ENABLED, 0);
        sl_settings_set(SL_SET_WEAPON_WHEEL, 0);
        ck(launcher_store_dirty() && launcher_store_commit(path) == LAUNCHER_STORE_OK, "depend: committed");
        launcher_store_reset();
        ck(launcher_store_load(path) == LAUNCHER_STORE_OK &&
           sl_settings_get(SL_SET_SPRINT_ENABLED) == 0 && sl_settings_get(SL_SET_SPRINT_MODE) == 1 &&
           sl_settings_get(SL_SET_WEAPON_WHEEL) == 0 && sl_settings_get(SL_SET_WEAPON_WHEEL_MODE) == 1,
           "depend: features off with their modes kept read back from config.ini");
        refresh(s);
        ck(!IsWindowEnabled(GetDlgItem(s->window, ROW_ID(row_index_of(SL_SET_SPRINT_MODE), 1))) &&
           !IsWindowEnabled(GetDlgItem(s->window, ROW_ID(row_index_of(SL_SET_WEAPON_WHEEL_MODE), 1))),
           "depend: a reloaded config shows both modes disabled");
    }
    /* keyboard focus and tab order */
    show_offscreen(s, 1);
    {
        int pr = row_index_of(SL_SET_SPRINT_ENABLED), cr = row_index_of(SL_SET_SPRINT_MODE);
        HWND toggle = GetDlgItem(s->window, ROW_ID(pr, 0)), c1 = GetDlgItem(s->window, ROW_ID(cr, 1)), f;
        check_tab_order(s, "gameplay, both features off");
        sl_settings_set(SL_SET_SPRINT_ENABLED, 1);
        sl_settings_set(SL_SET_WEAPON_WHEEL, 1);
        refresh(s);
        check_tab_order(s, "gameplay, both features on");
        SetFocus(c1);
        ck(GetFocus() == c1, "focus: the sprint mode takes the focus while sprint is on");
        sl_settings_set(SL_SET_SPRINT_ENABLED, 0);
        refresh(s);
        f = GetFocus();
        ck(f != NULL && f != c1 && IsWindowEnabled(f), "focus: a mode disabled under the focus hands it on");
        SetFocus(toggle);
        on_command(s, ROW_ID(pr, 0), toggle);
        ck(GetFocus() == toggle && sl_settings_get(SL_SET_SPRINT_ENABLED) == 1,
           "focus: stays on the check box that was used");
        {
            int p;
            for (p = 0; p < PG_COUNT; p++) {
                char what[48];
                select_page(s, p);
                snprintf(what, sizeof what, "page %d", p);
                check_tab_order(s, what);
            }
        }
    }
    show_offscreen(s, 0);
    launcher_store_reset();
}

/* ------------------------------------------------------------- presets --
 * "Use Sightline Settings" (Play): each tier writes exactly its five rows,
 * the selection is derived from the values (never stored), and nothing else
 * - other settings, bindings, the presentation - moves. */

static int preset_controlled(int id)
{
    return id == SL_SET_RENDER_FPS || id == SL_SET_WORLD_DETAIL || id == SL_SET_OPTIMIZED_RENDERING ||
           id == SL_SET_SPRINT_ENABLED || id == SL_SET_WEAPON_WHEEL;
}

struct preset_snap {
    int v[SL_SET_COUNT];
    char bind[SL_ACT_COUNT][2][2][32];
};

static void preset_snap_take(struct preset_snap *p)
{
    int i, dev, slot;
    char buf[32];
    for (i = 0; i < SL_SET_COUNT; i++) p->v[i] = sl_settings_get(i);
    for (i = 0; i < SL_ACT_COUNT; i++)
        for (dev = 0; dev < 2; dev++)
            for (slot = 0; slot < 2; slot++) {
                const char *t = bind_token(i, dev, slot, buf);
                snprintf(p->bind[i][dev][slot], 32, "%s", t ? t : "");
            }
}

/* every setting outside the five and every binding slot unchanged */
static int preset_snap_rest_same(const struct preset_snap *a, const struct preset_snap *b)
{
    int i;
    for (i = 0; i < SL_SET_COUNT; i++)
        if (!preset_controlled(i) && a->v[i] != b->v[i]) {
            printf("  note: setting %d (%s) %d -> %d\n", i, launcher_store_row_key(i), a->v[i], b->v[i]);
            return 0;
        }
    return memcmp(a->bind, b->bind, sizeof a->bind) == 0;
}

static void preset_note(struct launcher_state *s, wchar_t *out, int n)
{
    int r;
    out[0] = L'\0';
    for (r = 0; r < ROW_COUNT; r++)
        if (g_rows[r].kind == RK_NOTE && g_rows[r].setting == SP_PRESET_STATUS)
            GetWindowTextW(GetDlgItem(s->window, ROW_ID(r, ROW_LABEL_PART)), out, n);
}

/* the shown tier: which buttons are drawn selected, and the readout */
static int preset_shown(struct launcher_state *s, int pr)
{
    static const wchar_t *const names[4] = { L"Low:", L"Medium:", L"High:", L"Max:" };
    wchar_t note[200];
    int k, active = -1, count = 0;
    refresh(s);
    for (k = 0; k < 4; k++)
        if (owner_active(s, ROW_ID(pr, k))) { active = k; count++; }
    preset_note(s, note, 200);
    if (count == 0) return wcsncmp(note, L"Custom:", 7) == 0 ? -1 : -2;
    if (count == 1 && wcsncmp(note, names[active], wcslen(names[active])) == 0) return active;
    return -2;
}

static void test_presets(struct launcher_state *s)
{
    static const char custom_text[] =
        "version=1\r\nvsync=1\r\nshow_fps=1\r\naspect_ratio=1\r\nfov_vertical=6500\r\npresentation=2\r\n"
        "sprint_mode=1\r\nweapon_wheel_mode=1\r\ncrouch_mode=1\r\nmouse_invert_y=1\r\n"
        "render_fps=144\r\nworld_detail=0\r\noptimized_rendering=0\r\nsprint_enabled=0\r\nweapon_wheel=1\r\n"
        "bind.interact.kbm.1=key:F\r\n";
    static const char wheel_off_text[] =
        "version=1\r\nrender_fps=60\r\nworld_detail=1\r\noptimized_rendering=1\r\nsprint_enabled=1\r\n"
        "weapon_wheel=0\r\nweapon_wheel_mode=1\r\n";
    static const int fps[4] = { 30, 60, 120, 240 }, detail[4] = { 0, 1, 1, 1 };
    static const char *const names[4] = { "Low", "Medium", "High", "Max" };
    static struct preset_snap base, now;
    static char before[4096], after[4096], manual[4096];
    const struct row_def *pd = row_for(SP_PRESET), *pres = row_for(SP_PRESENTATION);
    const struct row_def *fps_row = row_for(SP_RENDER_FPS), *wd = row_for(SL_SET_WORLD_DETAIL);
    const struct row_def *opt = row_for(SL_SET_OPTIMIZED_RENDERING), *spr = row_for(SL_SET_SPRINT_ENABLED);
    const struct row_def *whl = row_for(SL_SET_WEAPON_WHEEL);
    int pr = row_index_of(SP_PRESET), i, k, ok;
    wchar_t cfg[PATH_CAP], other[PATH_CAP], label[32];
    char where[160];

    ck(pr >= 0 && pd && pd->page == PG_PLAY && pd->kind == RK_CHOICE &&
       wcscmp(pd->label, L"Use Sightline Settings") == 0 && choice_count(pd) == 4,
       "presets: Play has the \"Use Sightline Settings\" row with four buttons");
    if (pr < 0 || !pd) return;
    ok = 1;
    for (k = 0; k < 4; k++) {
        wchar_t want[16];
        swprintf(want, 16, L"%hs", names[k]);
        owner_text(s, ROW_ID(pr, k), label, 32, NULL);
        if (wcscmp(label, want) != 0) ok = 0;
    }
    ck(ok, "presets: the buttons read Low, Medium, High, Max");

    /* a config that matches no tier, with packs available and XBLA chosen */
    s->available[0] = s->available[1] = s->available[2] = 1;
    fixture(L"presets.ini", cfg);
    ck(put_bytes(cfg, custom_text, strlen(custom_text)) && launcher_store_load(cfg) == LAUNCHER_STORE_OK,
       "presets: a custom config loaded");
    select_page(s, PG_PLAY);
    preset_snap_take(&base);
    ck(preset_in_use() == -1 && preset_shown(s, pr) == -1, "presets: a config matching no tier shows Custom and no button");

    /* each tier, chosen by its button */
    for (i = 0; i < 4; i++) {
        on_command(s, ROW_ID(pr, i), GetDlgItem(s->window, ROW_ID(pr, i)));
        preset_snap_take(&now);
        snprintf(where, sizeof where, "presets: %s sets %d FPS, world detail %d, optimized rendering, Sprint and Wheel on",
                 names[i], fps[i], detail[i]);
        ck(sl_settings_get(SL_SET_RENDER_FPS) == fps[i] && sl_settings_get(SL_SET_WORLD_DETAIL) == detail[i] &&
           sl_settings_get(SL_SET_OPTIMIZED_RENDERING) == 1 && sl_settings_get(SL_SET_SPRINT_ENABLED) == 1 &&
           sl_settings_get(SL_SET_WEAPON_WHEEL) == 1, where);
        snprintf(where, sizeof where, "presets: %s is shown selected (one button, readout names it)", names[i]);
        ck(preset_in_use() == i && preset_shown(s, pr) == i, where);
        snprintf(where, sizeof where, "presets: %s leaves every other setting, binding and the presentation as they were", names[i]);
        ck(preset_snap_rest_same(&base, &now) && sl_settings_get(SL_SET_PRESENTATION) == 2, where);
    }

    /* manual edits on the other pages: any controlled row off its tier value
     * reads Custom, and putting it back restores the tier (from Max) */
    step_move(s, fps_row, -1);
    ck(sl_settings_get(SL_SET_RENDER_FPS) == 165 && preset_shown(s, pr) == -1, "presets: Display frame rate 240 -> 165 shows Custom");
    step_move(s, fps_row, 1);
    ck(sl_settings_get(SL_SET_RENDER_FPS) == 240 && preset_shown(s, pr) == 3, "presets: frame rate back to 240 shows Max again");
    step_move(s, fps_row, 1);
    ck(sl_settings_get(SL_SET_RENDER_FPS) == -1 && preset_shown(s, pr) == -1, "presets: Unlimited is not Max (Custom)");
    sl_settings_set(SL_SET_RENDER_FPS, 240);
    choice_set(s, wd, 0);
    ck(preset_shown(s, pr) == -1, "presets: Graphics world detail Original under a 240 cap shows Custom");
    choice_set(s, wd, 1);
    ck(preset_shown(s, pr) == 3, "presets: world detail back to Enhanced shows Max");
    toggle_flip(s, opt);
    ck(sl_settings_get(SL_SET_OPTIMIZED_RENDERING) == 0 && preset_shown(s, pr) == -1, "presets: optimized rendering off shows Custom");
    toggle_flip(s, opt);
    ck(preset_shown(s, pr) == 3, "presets: optimized rendering on again shows Max");
    toggle_flip(s, spr);
    ck(sl_settings_get(SL_SET_SPRINT_ENABLED) == 0 && preset_shown(s, pr) == -1, "presets: Sprint off shows Custom");
    toggle_flip(s, spr);
    ck(preset_shown(s, pr) == 3, "presets: Sprint on again shows Max");
    toggle_flip(s, whl);
    ck(sl_settings_get(SL_SET_WEAPON_WHEEL) == 0 && preset_shown(s, pr) == -1, "presets: Weapon Wheel off shows Custom");
    toggle_flip(s, whl);
    ck(preset_shown(s, pr) == 3, "presets: Weapon Wheel on again shows Max");
    on_command(s, ROW_ID(pr, 0), GetDlgItem(s->window, ROW_ID(pr, 0)));
    choice_set(s, wd, 1);
    ck(sl_settings_get(SL_SET_RENDER_FPS) == 30 && preset_shown(s, pr) == -1,
       "presets: a 30 FPS cap with Enhanced detail is Custom, not Low");
    sl_settings_set(SL_SET_RENDER_FPS, 60);
    ck(preset_shown(s, pr) == 1, "presets: setting Medium's exact values by hand shows Medium");

    /* Save: the staged tier is written by the launcher's config commit (the
     * config step of Play / Save, save_all) and read back on the next start */
    ck(put_bytes(cfg, custom_text, strlen(custom_text)) && launcher_store_load(cfg) == LAUNCHER_STORE_OK,
       "presets: the custom config reloaded");
    refresh(s);
    preset_snap_take(&base);
    on_command(s, ROW_ID(pr, 2), GetDlgItem(s->window, ROW_ID(pr, 2)));
    update_status(s);
    GetWindowTextW(s->status, other, PATH_CAP);
    ck(launcher_store_dirty() && wcsstr(other, L"Unsaved changes") != NULL,
       "presets: a chosen tier is staged as an unsaved change");
    get_bytes(cfg, before, sizeof before);
    ck(strcmp(before, custom_text) == 0, "presets: nothing is written before Play or Save");
    ck(launcher_store_commit(cfg) == LAUNCHER_STORE_OK, "presets: High committed");
    launcher_store_reset();
    ck(launcher_store_load(cfg) == LAUNCHER_STORE_OK, "presets: reopened");
    preset_snap_take(&now);
    ck(preset_in_use() == 2 && preset_shown(s, pr) == 2, "presets: the reopened config shows High");
    ck(preset_snap_rest_same(&base, &now) && sl_settings_get(SL_SET_PRESENTATION) == 2,
       "presets: after reopening every other setting and binding is as it was");
    get_bytes(cfg, after, sizeof after);
    ck(strstr(after, "render_fps=120\r\n") && strstr(after, "world_detail=1\r\n") &&
       strstr(after, "optimized_rendering=1\r\n") && strstr(after, "sprint_enabled=1\r\n") &&
       strstr(after, "weapon_wheel=1\r\n") && strstr(after, "vsync=1\r\n") && strstr(after, "show_fps=1\r\n") &&
       strstr(after, "presentation=2\r\n") && strstr(after, "fov_vertical=6500\r\n") &&
       strstr(after, "sprint_mode=1\r\n") && strstr(after, "weapon_wheel_mode=1\r\n") &&
       strstr(after, "bind.interact.kbm.1=key:F\r\n") && strstr(after, "preset") == NULL,
       "presets: config.ini holds High's values beside the unchanged rows, and no preset key");
    on_command(s, ROW_ID(pr, 2), GetDlgItem(s->window, ROW_ID(pr, 2)));
    ck(!launcher_store_dirty(), "presets: choosing the tier already in use leaves nothing to save");

    /* Cancel: a staged tier that is not saved is not written; the next start
     * reads the saved tier */
    get_bytes(cfg, before, sizeof before);
    on_command(s, ROW_ID(pr, 0), GetDlgItem(s->window, ROW_ID(pr, 0)));
    ck(launcher_store_dirty() && preset_shown(s, pr) == 0, "presets: Low staged over the saved High");
    launcher_store_reset();
    ck(launcher_store_load(cfg) == LAUNCHER_STORE_OK, "presets: reopened without saving");
    get_bytes(cfg, after, sizeof after);
    ck(strcmp(before, after) == 0 && preset_shown(s, pr) == 2,
       "presets: Cancel leaves config.ini as it was, and High is still shown");

    /* turning the wheel on through a tier is the Gameplay check box's own
     * change: the same bytes as ticking Enable Weapon Wheel by hand */
    /* (the pad column is SOUTHPAW saved in its plain form, so the wheel's
     * form moves LB: a tier that skipped the sync would write only the
     * weapon_wheel row) */
    fixture(L"presets-southpaw.ini", other);
    ck(put_bytes(other, wheel_off_text, strlen(wheel_off_text)) && launcher_store_load(other) == LAUNCHER_STORE_OK &&
       sl_bindings_layout_apply(SL_BUTTON_LAYOUT_SOUTHPAW) && launcher_store_commit(other) == LAUNCHER_STORE_OK,
       "presets: wheel-off SOUTHPAW config written");
    get_bytes(other, before, sizeof before);
    ck(launcher_store_load(other) == LAUNCHER_STORE_OK && sl_bindings_layout_get() == SL_BUTTON_LAYOUT_SOUTHPAW &&
       preset_shown(s, pr) == -1, "presets: Medium's values with the wheel off are Custom");
    toggle_flip(s, whl);
    ck(launcher_store_commit(other) == LAUNCHER_STORE_OK, "presets: the manual wheel change committed");
    get_bytes(other, manual, sizeof manual);
    ck(put_bytes(cfg, before, strlen(before)) && launcher_store_load(cfg) == LAUNCHER_STORE_OK,
       "presets: wheel-off SOUTHPAW config loaded (tier)");
    on_command(s, ROW_ID(pr, 1), GetDlgItem(s->window, ROW_ID(pr, 1)));
    ck(launcher_store_commit(cfg) == LAUNCHER_STORE_OK, "presets: Medium committed");
    get_bytes(cfg, after, sizeof after);
    ck(strcmp(after, manual) == 0 && preset_shown(s, pr) == 1 && sl_bindings_layout_get() == SL_BUTTON_LAYOUT_SOUTHPAW,
       "presets: Medium writes the same file as turning the wheel on by hand (SOUTHPAW kept, in its wheel form)");
    {   /* the sync did move the pad column: more changed than weapon_wheel */
        char *p;
        static char only_row[4096];
        snprintf(only_row, sizeof only_row, "%s", before);
        p = strstr(only_row, "weapon_wheel=0");
        if (p) p[13] = '1';
        ck(p != NULL && strcmp(after, only_row) != 0, "presets: turning the wheel on moved the SOUTHPAW pad column to its wheel form");
    }

    /* artwork that is not prepared: no tier selects it, and the
     * presentation is left alone */
    s->available[0] = 1; s->available[1] = 0; s->available[2] = 0;
    ck(put_bytes(cfg, "version=1\r\n", 11) && launcher_store_load(cfg) == LAUNCHER_STORE_OK,
       "presets: fresh config loaded without prepared artwork");
    ok = 1;
    for (i = 0; i < 4; i++) {
        on_command(s, ROW_ID(pr, i), GetDlgItem(s->window, ROW_ID(pr, i)));
        if (sl_settings_get(SL_SET_PRESENTATION) != 0 || choice_enabled(s, pres, 1) || choice_enabled(s, pres, 2) ||
            preset_shown(s, pr) != i)
            ok = 0;
    }
    ck(ok, "presets: every tier keeps ORIGINAL when no artwork is prepared, Community HD and XBLA stay unavailable");
    ck(preset_shown(s, pr) == 3 && sl_settings_get(SL_SET_VSYNC) == 0 && sl_settings_get(SL_SET_SHOW_FPS) == 0 &&
       sl_settings_get(SL_SET_FOV_VERTICAL) == launcher_store_row_default(SL_SET_FOV_VERTICAL),
       "presets: on a fresh config the tiers leave VSync, Show FPS and the field of view at their defaults");

    /* keyboard: the four buttons are tab stops in reading order */
    show_offscreen(s, 1);
    select_page(s, PG_PLAY);
    check_tab_order(s, "play, with the preset row");
    show_offscreen(s, 0);
    s->available[1] = s->available[2] = 0;
    launcher_store_reset();
}

static wchar_t g_opened[256];
static INT_PTR g_open_result = 42;
static HINSTANCE WINAPI test_open(HWND w, LPCWSTR verb, LPCWSTR file, LPCWSTR params, LPCWSTR dir, INT show)
{
    (void)w; (void)verb; (void)params; (void)dir; (void)show;
    swprintf(g_opened, 256, L"%ls", file);
    return (HINSTANCE)g_open_result;
}

static void test_releases_link(struct launcher_state *s)
{
    int r = row_index_of(SP_RELEASES);
    launcher_open_url = test_open;
    g_opened[0] = L'\0';
    g_boxes = 0;
    select_page(s, PG_UPDATES);
    on_command(s, ROW_ID(r, 0), GetDlgItem(s->window, ROW_ID(r, 0)));
    ck(wcscmp(g_opened, SL_RELEASES_URL) == 0 && g_boxes == 0, "updates: Open releases page opens the public releases page");
    g_open_result = 2;
    on_command(s, ROW_ID(r, 0), GetDlgItem(s->window, ROW_ID(r, 0)));
    ck(g_boxes == 1 && wcsstr(g_box, L"github.com/mscrnt/Sightline/releases") != NULL,
       "updates: a page that cannot be opened is named in the message instead");
    g_open_result = 42;
    launcher_open_url = ShellExecuteW;
}

static void note_text(struct launcher_state *s, int setting, wchar_t *out, int n)
{
    int r;
    out[0] = L'\0';
    for (r = 0; r < ROW_COUNT; r++)
        if (g_rows[r].setting == setting && g_rows[r].kind == RK_NOTE && row_in_build(&g_rows[r]))
            GetWindowTextW(GetDlgItem(s->window, ROW_ID(r, ROW_LABEL_PART)), out, n);
}

/* ------------------------------------------------- sharing a recording -- */

/* A stand-in exporter at the path the launcher runs (tools\export-run.ps1
 * beside this program), with the real script's parameters. It records the
 * arguments it was given, so each case can prove what the launcher asked
 * for, and then does what the case needs. The real exporter's own behaviour
 * is checked by tools/windows/test-export-run.ps1 against real run folders;
 * what is checked here is the launcher's side of the contract. */
static int fake_exporter(const char *body)
{
    wchar_t dir[PATH_CAP], tools[PATH_CAP], script[PATH_CAP];
    static char text[4096];
    if (!app_dir(dir, PATH_CAP) || !join(tools, PATH_CAP, dir, L"tools") ||
        !join(script, PATH_CAP, tools, L"export-run.ps1")) return 0;
    if (body == NULL)
        return DeleteFileW(script) || GetLastError() == ERROR_FILE_NOT_FOUND ||
               GetLastError() == ERROR_PATH_NOT_FOUND;
    CreateDirectoryW(tools, NULL);
    snprintf(text, sizeof text,
             "param([string]$RunPath, [string]$OutDir, [switch]$Quiet, [string]$ResultFile)\r\n"
             "[IO.File]::WriteAllText((Join-Path $PSScriptRoot 'share-args.txt'),"
             " \"run=$RunPath`nout=$OutDir`nquiet=$Quiet`nresult=$([bool]$ResultFile)\")\r\n"
             "function Say([string]$line) { [IO.File]::WriteAllText($ResultFile, $line) }\r\n"
             "%s\r\n", body);
    return put_bytes(script, text, strlen(text));
}

static void share_arg_file(wchar_t *out)
{
    wchar_t dir[PATH_CAP];
    app_dir(dir, PATH_CAP);
    swprintf(out, PATH_CAP, L"%ls\\tools\\share-args.txt", dir);
}

/* What the stand-in recorded, as one UTF-8 blob, or "" when it never ran. */
static void share_args(char *out, size_t cap)
{
    wchar_t p[PATH_CAP];
    share_arg_file(p);
    if (get_bytes(p, out, cap) == (size_t)-1) out[0] = '\0';
}

static void share_args_clear(void)
{
    wchar_t p[PATH_CAP];
    share_arg_file(p);
    DeleteFileW(p);
}

static int make_run(const wchar_t *id, int complete)
{
    wchar_t runs[PATH_CAP], dir[PATH_CAP], file[PATH_CAP];
    if (!join(runs, PATH_CAP, g_root, L"runs")) return 0;
    CreateDirectoryW(runs, NULL);
    if (!join(dir, PATH_CAP, runs, id)) return 0;
    if (!CreateDirectoryW(dir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return 0;
    if (!complete) return 1;   /* no env sidecar: not a recording the launcher offers */
    return join(file, PATH_CAP, dir, L"env") && put_bytes(file, "SL_RUN=1\n", 9) &&
           join(file, PATH_CAP, dir, L"input") && put_bytes(file, "\0\0\0\0", 4);
}

/* Press a button row by its setting. */
static void press(struct launcher_state *s, int setting)
{
    int r = row_index_of(setting);
    if (r < 0) { ck(0, "share: button row present"); return; }
    on_command(s, ROW_ID(r, 0), GetDlgItem(s->window, ROW_ID(r, 0)));
}

static void test_share(struct launcher_state *s)
{
    wchar_t note[200], shown[200], shared[PATH_CAP], zip[PATH_CAP];
    char args[1024];
    int pick = row_index_of(SP_SHARE_PICK), now = row_index_of(SP_SHARE_NOW);
    double f;
    if (pick < 0 || now < 0) { ck(0, "share: the rows are in this build"); return; }
    select_page(s, PG_RECORDING);

    /* Nothing recorded yet: the row says so and the button is dead. */
    s->share_scanned = 0;
    refresh(s);
    step_text(s, &g_rows[pick], shown, 200, &f);
    note_text(s, SP_SHARE_STATUS, note, 200);
    ck(s->share_count == 0 && wcscmp(shown, L"None yet") == 0 &&
       !IsWindowEnabled(GetDlgItem(s->window, ROW_ID(now, 0))) &&
       wcsstr(note, L"No recordings yet") != NULL,
       "share: with no recordings the row says None yet and the button is disabled");

    /* Three recordings and two folders that are not recordings. */
    ck(make_run(L"20261210-223816-lvldam", 1) && make_run(L"20261209-101500-lvlfacility", 1) &&
       make_run(L"20261211-000001-lvlsilo", 1) && make_run(L"not-a-recording", 0) &&
       make_run(L"20261212-120000-lvlrunway", 0),
       "share: run folders made for the test");
    s->share_scanned = 0;
    refresh(s);
    step_text(s, &g_rows[pick], shown, 200, &f);
    ck(s->share_count == 3 && wcscmp(s->share_runs[0], L"20261211-000001-lvlsilo") == 0 &&
       wcscmp(s->share_runs[2], L"20261209-101500-lvlfacility") == 0 && s->share_pick == 0 &&
       IsWindowEnabled(GetDlgItem(s->window, ROW_ID(now, 0))),
       "share: only folders holding a recording are listed, newest first, newest picked");
    ck(wcscmp(shown, L"2026-12-11 00:00  silo") == 0,
       "share: the row names the recording by date and level, not by its folder");

    /* The stepper walks the list and stops at both ends. */
    step_move(s, &g_rows[pick], 1);
    step_move(s, &g_rows[pick], 1);
    step_move(s, &g_rows[pick], 1);
    ck(s->share_pick == 2, "share: the stepper stops at the oldest recording");
    step_move(s, &g_rows[pick], -1);
    ck(s->share_pick == 1, "share: the stepper walks back towards the newest");

    /* No exporter beside the program: the launcher says so and starts
     * nothing. */
    ck(fake_exporter(NULL), "share: no exporter staged");
    share_args_clear();
    press(s, SP_SHARE_NOW);
    note_text(s, SP_SHARE_STATUS, note, 200);
    share_args(args, sizeof args);
    ck(s->share_kind == SHR_MISSING && args[0] == '\0' && wcsstr(note, L"not part of this copy") != NULL,
       "share: a copy without the exporter says so and runs nothing");

    /* The ordinary case. The launcher passes the picked recording, its own
     * shared folder and a result file, asks for quiet, and reports only the
     * archive's name. */
    ck(fake_exporter("Say \"ok $OutDir\\sightline-run-20261211-004500.zip\"\r\nexit 0"),
       "share: stand-in exporter staged");
    share_args_clear();
    s->share_scanned = 0;
    refresh(s);
    ck(s->share_pick == 1, "share: a re-read keeps the recording the player picked");
    press(s, SP_SHARE_NOW);
    note_text(s, SP_SHARE_STATUS, note, 200);
    share_args(args, sizeof args);
    join(shared, PATH_CAP, g_root, L"shared");
    ck(s->share_kind == SHR_OK && wcscmp(s->share_leaf, L"sightline-run-20261211-004500.zip") == 0 &&
       wcsstr(note, L"sightline-run-20261211-004500.zip") != NULL &&
       wcsstr(note, L"save") != NULL && wcsstr(note, L"folder names") != NULL &&
       wcsstr(note, L"read it before you send it") != NULL,
       "share: a written archive is named in the row with what it leaves out, and says to read it first");
    ck(strstr(args, "run=") != NULL && strstr(args, "20261210-223816-lvldam") != NULL &&
       strstr(args, "quiet=True") != NULL && strstr(args, "result=True") != NULL,
       "share: the exporter is given the picked recording, quiet, and a result file");
    ck(GetFileAttributesW(shared) != INVALID_FILE_ATTRIBUTES,
       "share: the launcher's own shared folder is created, inside the player data folder");
    ck(wcsstr(note, L"audio") == NULL, "share: the row promises no audio capture");

    /* The exporter's refusals, each read back as the row's own words. */
    ck(fake_exporter("Say 'active'\r\nexit 3"), "share: stand-in refusing an active run staged");
    press(s, SP_SHARE_NOW);
    note_text(s, SP_SHARE_STATUS, note, 200);
    ck(s->share_kind == SHR_ACTIVE && wcsstr(note, L"still being written") != NULL &&
       wcsstr(note, L"Close Sightline") != NULL,
       "share: a recording still being written is refused and the player is told why");
    ck(fake_exporter("Say 'refused'\r\nexit 2"), "share: stand-in refusing on content staged");
    press(s, SP_SHARE_NOW);
    note_text(s, SP_SHARE_STATUS, note, 200);
    ck(s->share_kind == SHR_REFUSED && wcsstr(note, L"nothing was written") != NULL,
       "share: a refusal says nothing was written");
    ck(fake_exporter("Say 'notrun'\r\nexit 4"), "share: stand-in rejecting the folder staged");
    press(s, SP_SHARE_NOW);
    ck(s->share_kind == SHR_NOTRUN, "share: a folder the exporter does not accept is reported");
    /* Exit 0 with nothing reported is an error, never a silent success. */
    ck(fake_exporter("exit 0"), "share: silent stand-in staged");
    press(s, SP_SHARE_NOW);
    note_text(s, SP_SHARE_STATUS, note, 200);
    ck(s->share_kind == SHR_ERROR && s->share_leaf[0] == L'\0' &&
       wcsstr(note, L"could not write") != NULL,
       "share: an exporter that reports nothing is an error, not a success without a name");
    ck(fake_exporter("exit 9"), "share: failing stand-in staged");
    press(s, SP_SHARE_NOW);
    ck(s->share_kind == SHR_ERROR, "share: an unknown exit is an error");

    /* The folder button only resolves and creates; opening it is Explorer's
     * job and is not driven here. */
    ck(share_out_dir(s, zip) && _wcsicmp(zip, shared) == 0 &&
       GetFileAttributesW(zip) != INVALID_FILE_ATTRIBUTES,
       "share: Open shared copies resolves the player's own shared folder");
    ck(fake_exporter(NULL), "share: stand-in exporter removed");
    share_args_clear();
}

#ifndef SL_PORTABLE
/* A stand-in checker at the path the launcher runs (tools\update-sightline.ps1
 * beside this program). Its prelude records its PID and arguments, and
 * reports exactly as the real checker does (only into a result file that
 * exists), so each case can prove what was stopped and what ran on. */
static int fake_checker(const char *body)
{
    wchar_t dir[PATH_CAP], tools[PATH_CAP], script[PATH_CAP];
    static char text[8192];
    if (!app_dir(dir, PATH_CAP) || !join(tools, PATH_CAP, dir, L"tools") ||
        !join(script, PATH_CAP, tools, L"update-sightline.ps1")) return 0;
    if (body == NULL) return DeleteFileW(script) || GetLastError() == ERROR_FILE_NOT_FOUND;
    CreateDirectoryW(tools, NULL);
    snprintf(text, sizeof text,
             "param([switch]$Quiet, [switch]$AcceptUpdate, [string]$ResultFile)\r\n"
             "function Mark([string]$name, [string]$text = 'x') { [IO.File]::WriteAllText((Join-Path $PSScriptRoot $name), $text) }\r\n"
             "function Report([string]$line) { try { $s = [IO.File]::Open($ResultFile, 'Open', 'Write', 'ReadWrite, Delete');"
             " $b = [Text.Encoding]::UTF8.GetBytes($line); $s.SetLength(0); $s.Write($b, 0, $b.Length); $s.Dispose() } catch { } }\r\n"
             "function Partial([string]$where) { New-Item -ItemType Directory -Force -Path $where | Out-Null;"
             " $p = Join-Path $where ('Sightline-' + [guid]::NewGuid().ToString('N') + '.download.exe'); [IO.File]::WriteAllText($p, 'partial'); $p }\r\n"
             "Mark 'args.txt' \"quiet=$Quiet result=$([bool]$ResultFile)\"\r\n"
             "Mark 'pid.txt' \"$PID\"\r\n"
             "%s\r\n", body);
    return put_bytes(script, text, strlen(text));
}

static void tool_path(const wchar_t *name, wchar_t *out)
{
    wchar_t dir[PATH_CAP];
    app_dir(dir, PATH_CAP);
    swprintf(out, PATH_CAP, L"%ls\\tools\\%ls", dir, name);
}

static int tool_exists(const wchar_t *name)
{
    wchar_t p[PATH_CAP];
    tool_path(name, p);
    return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES;
}

static void tool_clear(void)
{
    static const wchar_t *const names[] = { L"pid.txt", L"args.txt", L"ran-on", L"installer-started", L"partial.txt" };
    wchar_t p[PATH_CAP];
    size_t i;
    for (i = 0; i < sizeof names / sizeof names[0]; i++) { tool_path(names[i], p); DeleteFileW(p); }
}

/* Pump the thread's messages (the launcher's timer) until `done` or `ms`. */
static void pump_for(struct launcher_state *s, DWORD ms, int (*done)(struct launcher_state *))
{
    DWORD t0 = GetTickCount();
    MSG m;
    while (GetTickCount() - t0 < ms && !(done && done(s))) {
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE))
            if (m.message != WM_QUIT) { TranslateMessage(&m); DispatchMessageW(&m); }
        MsgWaitForMultipleObjects(0, NULL, FALSE, 20, QS_ALLINPUT);
    }
}
static int is_idle(struct launcher_state *s) { return s->update_process == NULL; }
static int has_pid(struct launcher_state *s) { (void)s; return tool_exists(L"pid.txt"); }
static int is_asking(struct launcher_state *s) { return s->update_kind == UPD_ASKING; }
static int is_downloading(struct launcher_state *s)
{
    return s->update_kind == UPD_DOWNLOADING && s->update_partial[0] &&
           GetFileAttributesW(s->update_partial) != INVALID_FILE_ATTRIBUTES;
}
static int installer_started(struct launcher_state *s) { (void)s; return tool_exists(L"installer-started"); }
static int download_reported(struct launcher_state *s) { return s->update_kind == UPD_DOWNLOADING; }

/* Is the stand-in whose PID it recorded still running? */
static int checker_alive(void)
{
    wchar_t p[PATH_CAP];
    char text[32];
    HANDLE h;
    int alive;
    tool_path(L"pid.txt", p);
    if (get_bytes(p, text, sizeof text) == (size_t)-1 || !atoi(text)) return 0;
    h = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)atoi(text));
    if (!h) return 0;
    alive = WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
    CloseHandle(h);
    return alive;
}

static int new_window(struct launcher_state *s)
{
    ZeroMemory(s, sizeof *s);
    wcscpy(s->data_dir, g_root);
    s->ui_dpi = 96;
    s->available[0] = 1;
    s->selected_height = 720;
    s->signed_copy = 1;
    return create_launcher_window(s) != NULL;
}

static void test_updates(struct launcher_state *s)
{
    static const struct { const char *name; const char *body; int kind; const wchar_t *version, *said; } cases[] = {
        { "current", "Start-Sleep -Milliseconds 1500; Report 'current 9.8.7'; exit 0",
          UPD_CURRENT, L"9.8.7", L"Sightline 9.8.7 is up to date." },
        { "no installer", "Report 'no-installer 9.9.1'; exit 0",
          UPD_NO_INSTALLER, L"9.9.1", L"Sightline 9.9.1 is out, but its installer is not published yet. Try again later." },
        { "declined", "Report 'asking 9.9.2'; Start-Sleep -Milliseconds 800; Report 'declined 9.9.2'; exit 0",
          UPD_DECLINED, L"9.9.2", L"Sightline 9.9.2 is available. Nothing was downloaded." },
        { "download fails", "$p = Partial (Join-Path $env:LOCALAPPDATA 'sightline\\updates'); Report \"downloading 9.9.0 $p\";"
                            " Start-Sleep -Milliseconds 1500; Remove-Item -LiteralPath $p; Report 'error'; exit 1",
          UPD_ERROR, L"", L"The check did not finish, and nothing was installed. Try again later." },
        { "unsigned", "Report 'unsigned'; exit 0",
          UPD_UNSIGNED, L"", L"This copy is unsigned, so the checker did not look for updates." },
        { "no result", "exit 0", UPD_NO_RESULT, L"", L"The update checker ended without a result. Try again later." },
    };
    int rn = row_index_of(SP_CHECK_NOW), ru = row_index_of(SP_CHECK_UPDATES), c;
    HWND now = GetDlgItem(s->window, ROW_ID(rn, 0)), on_start = GetDlgItem(s->window, ROW_ID(ru, 0));
    wchar_t text[PATH_CAP], file[PATH_CAP], local[PATH_CAP], prior_local[PATH_CAP], result[MAX_PATH], kept[PATH_CAP];
    char args[128], where[160];
    DWORD t0, prior_n;

    /* the checker's updates folder is redirected to the scratch folder */
    prior_n = GetEnvironmentVariableW(L"LOCALAPPDATA", prior_local, PATH_CAP);
    join(local, PATH_CAP, g_root, L"local");
    CreateDirectoryW(local, NULL);
    SetEnvironmentVariableW(L"LOCALAPPDATA", local);

    ck(!launcher_is_signed(), "updates: this unsigned test program is reported unsigned");
    select_page(s, PG_UPDATES);
    s->signed_copy = 0;
    s->check_updates = 1;
    refresh(s);
    note_text(s, SP_UPDATE_METHOD, text, 256);
    ck(wcsstr(text, L"unsigned") != NULL && wcsstr(text, L"cannot") != NULL,
       "updates: an unsigned copy says it cannot check or install");
    ck(!IsWindowEnabled(now) && !IsWindowEnabled(on_start), "updates: unsigned - Check now and the check on start are disabled");
    toggle_flip(s, &g_rows[ru]);
    on_command(s, ROW_ID(rn, 0), now);
    ck(s->check_updates == 1 && s->update_process == NULL && s->update_kind == UPD_IDLE,
       "updates: unsigned - the kept preference is not changed and no check starts");
    s->check_updates = 0;

    s->signed_copy = 1;
    refresh(s);
    note_text(s, SP_UPDATE_METHOD, text, 256);
    ck(IsWindowEnabled(now) && IsWindowEnabled(on_start) && wcsstr(text, L"signed release") != NULL,
       "updates: signed - both controls live, and the page says installation needs your OK");

    /* ---- outcomes of a check left to finish ---- */
    for (c = 0; c < (int)(sizeof cases / sizeof cases[0]); c++) {
        tool_clear();
        ck(fake_checker(cases[c].body), "updates: stand-in checker written");
        t0 = GetTickCount();
        on_command(s, ROW_ID(rn, 0), now);
        snprintf(where, sizeof where, "updates %s: Check now returns at once and runs in the background", cases[c].name);
        ck(GetTickCount() - t0 < 1000 && s->update_process != NULL, where);
        wcscpy(result, s->update_result);
        if (c == 0) {
            GetWindowTextW(s->status, text, 256);
            owner_text(s, ROW_ID(rn, 0), kept, 64, NULL);
            ck(s->update_kind == UPD_RUNNING && IsWindowEnabled(now) && wcscmp(kept, L"Cancel check") == 0 &&
               !IsWindowEnabled(s->play) && wcscmp(text, L"Checking for updates. Updates can cancel it.") == 0,
               "updates: while it runs, Check now becomes Cancel check, Play waits and the footer says so");
            SendMessageW(s->window, WM_COMMAND, ID_PLAY, 0);
            ck(s->result == 0, "updates: Play does nothing while a check runs");
        }
        pump_for(s, 30000, is_idle);
        note_text(s, SP_UPDATE_STATUS, text, 256);
        snprintf(where, sizeof where, "updates %s: the page shows the checker's outcome", cases[c].name);
        ck(s->update_process == NULL && s->update_kind == cases[c].kind &&
           wcscmp(s->update_version, cases[c].version) == 0 && wcscmp(text, cases[c].said) == 0, where);
        if (wcscmp(text, cases[c].said) != 0) printf("        shown: \"%ls\"\n", text);
        owner_text(s, ROW_ID(rn, 0), kept, 64, NULL);
        snprintf(where, sizeof where, "updates %s: afterwards Play and Check now are back, the result file is gone",
                 cases[c].name);
        ck(IsWindowEnabled(now) && wcscmp(kept, L"Check now") == 0 && IsWindowEnabled(s->play) &&
           s->update_result[0] == L'\0' && GetFileAttributesW(result) == INVALID_FILE_ATTRIBUTES, where);
    }
    tool_path(L"args.txt", file);
    get_bytes(file, args, sizeof args);
    ck(strcmp(args, "quiet=True result=True") == 0, "updates: the checker runs -Quiet with a -ResultFile");

    /* ---- Cancel in each phase: the checker is stopped, its result file and
     * any partial download it named are removed, nothing runs on ---- */
    {
        static const struct { const char *name, *body; int (*phase)(struct launcher_state *); int kind; const wchar_t *label; } stops[] = {
            { "while looking up the release", "Start-Sleep -Seconds 20; Mark 'ran-on'", has_pid, UPD_CANCELLED, L"Cancel check" },
            { "at the question", "Report 'asking 9.9.4'; Start-Sleep -Seconds 20; Mark 'ran-on'", is_asking, UPD_CANCELLED,
              L"Cancel check" },
            { "while downloading", "$p = Partial (Join-Path $env:LOCALAPPDATA 'sightline\\updates'); Report \"downloading 9.9.5 $p\";"
              " Start-Sleep -Seconds 20; Mark 'ran-on'", is_downloading, UPD_CANCELLED_DOWNLOAD, L"Cancel download" },
        };
        int k;
        for (k = 0; k < 3; k++) {
            wchar_t partial[PATH_CAP];
            tool_clear();
            ck(fake_checker(stops[k].body), "cancel: stand-in written");
            on_command(s, ROW_ID(rn, 0), now);
            wcscpy(result, s->update_result);
            pump_for(s, 15000, stops[k].phase);
            pump_for(s, 15000, has_pid);
            owner_text(s, ROW_ID(rn, 0), kept, 64, NULL);
            snprintf(where, sizeof where, "cancel %s: reached, and the control reads \"%ls\"", stops[k].name, stops[k].label);
            ck(stops[k].phase(s) && checker_alive() && wcscmp(kept, stops[k].label) == 0, where);
            if (k == 1) {
                note_text(s, SP_UPDATE_STATUS, text, 256);
                ck(wcscmp(text, L"Sightline 9.9.4 is available. Answer the Sightline Updates question, or cancel.") == 0,
                   "cancel: the question phase is shown on the page");
            }
            if (k == 2) {
                GetWindowTextW(s->status, text, 256);
                ck(wcscmp(text, L"Downloading an update. Updates can cancel it.") == 0, "cancel: the footer says a download runs");
            }
            wcscpy(partial, s->update_partial);
            t0 = GetTickCount();
            on_command(s, ROW_ID(rn, 0), now);
            snprintf(where, sizeof where, "cancel %s: stops the checker at once", stops[k].name);
            ck(GetTickCount() - t0 < 3000 && s->update_process == NULL && !checker_alive(), where);
            note_text(s, SP_UPDATE_STATUS, text, 256);
            snprintf(where, sizeof where, "cancel %s: reported, result file removed, Play back", stops[k].name);
            ck(s->update_kind == stops[k].kind && GetFileAttributesW(result) == INVALID_FILE_ATTRIBUTES &&
               IsWindowEnabled(s->play) && wcsstr(text, L"cancelled") != NULL, where);
            if (k == 2) ck(GetFileAttributesW(partial) == INVALID_FILE_ATTRIBUTES, "cancel: the partial download is removed");
            Sleep(300);
            ck(!tool_exists(L"ran-on"), "cancel: nothing of the checker ran on");
        }
    }
    {   /* a reported file outside the checker's updates folder is never deleted */
        wchar_t outside[PATH_CAP];
        char body[1024];
        join(outside, PATH_CAP, g_root, L"Sightline-0123456789abcdef.download.exe");
        put_bytes(outside, "keep", 4);
        tool_clear();
        {
            char o8[512];
            if (!WideCharToMultiByte(CP_UTF8, 0, outside, -1, o8, (int)sizeof o8, NULL, NULL)) o8[0] = '\0';
            snprintf(body, sizeof body, "Report 'downloading 9.9.5 %s'; Start-Sleep -Seconds 20", o8);
        }
        ck(fake_checker(body), "cancel: stand-in written");
        on_command(s, ROW_ID(rn, 0), now);
        pump_for(s, 15000, download_reported);
        on_command(s, ROW_ID(rn, 0), now);
        ck(s->update_kind == UPD_CANCELLED_DOWNLOAD && GetFileAttributesW(outside) != INVALID_FILE_ATTRIBUTES,
           "cancel: a reported file outside %LOCALAPPDATA%\\sightline\\updates is left alone");
        DeleteFileW(outside);
    }

    /* ---- races with the checker's own exit ---- */
    tool_clear();
    ck(fake_checker("Report 'current 9.9.7'; exit 0"), "race: stand-in written");
    on_command(s, ROW_ID(rn, 0), now);
    ck(WaitForSingleObject(s->update_process, 15000) == WAIT_OBJECT_0, "race: the checker ended by itself");
    on_command(s, ROW_ID(rn, 0), now);       /* Cancel, after it already ended */
    ck(s->update_kind == UPD_CURRENT && wcscmp(s->update_version, L"9.9.7") == 0 && s->update_process == NULL,
       "race: Cancel after the checker ended keeps its own outcome");
    {
        static struct launcher_state s4, s5;
        /* it started the installer and exited 10 just before Cancel */
        ck(new_window(&s4), "race: window");
        tool_clear();
        ck(fake_checker("Report 'started 9.9.8'; Mark 'installer-started'; exit 10"), "race: stand-in written");
        update_check_start(&s4);
        ck(WaitForSingleObject(s4.update_process, 15000) == WAIT_OBJECT_0, "race: the checker ended by itself (exit 10)");
        update_check_cancel(&s4);
        ck(s4.update_kind == UPD_STARTED && s4.window == NULL,
           "race: Cancel after the installer started keeps the handoff (the launcher closes)");
        /* it had started the installer but not yet exited when stopped */
        ck(new_window(&s5), "race: window");
        tool_clear();
        ck(fake_checker("Report 'started 9.9.9'; Mark 'installer-started'; Start-Sleep -Seconds 20; exit 10"), "race: stand-in written");
        update_check_start(&s5);
        pump_for(&s5, 15000, installer_started);
        update_check_cancel(&s5);
        ck(s5.update_kind == UPD_STARTED && s5.window == NULL && !checker_alive(),
           "race: stopped after it reported the installer started - the installer stands, the launcher closes");
        launcher_store_reset();
    }

    /* ---- closing the launcher ---- */
    {
        static const struct { const char *name, *body; int (*phase)(struct launcher_state *); } closes[] = {
            { "while looking up the release", "Start-Sleep -Seconds 20; Mark 'ran-on'", has_pid },
            { "at the question", "Report 'asking 9.9.4'; Start-Sleep -Seconds 20; Mark 'ran-on'", is_asking },
        };
        int k;
        for (k = 0; k < 2; k++) {
            static struct launcher_state s3;
            ck(new_window(&s3), "close: window");
            tool_clear();
            ck(fake_checker(closes[k].body), "close: stand-in written");
            update_check_start(&s3);
            wcscpy(result, s3.update_result);
            pump_for(&s3, 15000, closes[k].phase);
            pump_for(&s3, 15000, has_pid);
            t0 = GetTickCount();
            DestroyWindow(s3.window);
            snprintf(where, sizeof where, "close %s: the unaccepted check is stopped, quickly", closes[k].name);
            ck(GetTickCount() - t0 < 3000 && s3.update_process == NULL && !checker_alive() &&
               GetFileAttributesW(result) == INVALID_FILE_ATTRIBUTES, where);
            Sleep(300);
            ck(!tool_exists(L"ran-on"), "close: nothing of the checker ran on");
            launcher_store_reset();
        }
    }
    {   /* closing during an accepted download: the handoff runs on by itself */
        static struct launcher_state s6;
        wchar_t partial[PATH_CAP];
        ck(new_window(&s6), "close: window");
        tool_clear();
        ck(fake_checker("$p = Partial (Join-Path $env:LOCALAPPDATA 'sightline\\updates'); Report \"downloading 9.9.6 $p\";"
                        " Start-Sleep -Milliseconds 2500; Remove-Item -LiteralPath $p; Report 'started 9.9.6';"
                        " Mark 'installer-started'; exit 10"), "close: stand-in written");
        update_check_start(&s6);
        wcscpy(result, s6.update_result);
        pump_for(&s6, 15000, is_downloading);
        wcscpy(partial, s6.update_partial);
        t0 = GetTickCount();
        DestroyWindow(s6.window);
        ck(GetTickCount() - t0 < 1000 && s6.update_process == NULL && checker_alive() &&
           GetFileAttributesW(result) == INVALID_FILE_ATTRIBUTES,
           "close during an accepted download: the launcher closes at once and lets the checker finish");
        pump_for(&s6, 15000, installer_started);
        ck(installer_started(&s6), "close during an accepted download: the checker still starts the installer");
        Sleep(300);
        ck(GetFileAttributesW(result) == INVALID_FILE_ATTRIBUTES,
           "close during an accepted download: the checker writes no new result file");
        launcher_store_reset();
    }

    /* ---- the 30 s lookup limit, shortened ---- */
    g_update_check_limit_ms = 1500;
    tool_clear();
    ck(fake_checker("Start-Sleep -Seconds 20; Mark 'ran-on'"), "limit: stand-in written");
    on_command(s, ROW_ID(rn, 0), now);
    pump_for(s, 15000, has_pid);
    pump_for(s, 15000, is_idle);
    ck(s->update_kind == UPD_TIMED_OUT && !checker_alive() && IsWindowEnabled(s->play),
       "limit: a stalled lookup is stopped and reported");
    g_update_check_limit_ms = 30000;

    /* ---- the check on start of a launcher shown: in the background ---- */
    {
        static struct launcher_state s7;
        ck(new_window(&s7), "on start: window");
        tool_clear();
        ck(fake_checker("Start-Sleep -Seconds 20"), "on start: stand-in written");
        launcher_opened(&s7);
        ck(s7.update_process == NULL, "on start: nothing runs unless opted in");
        s7.check_on_open = 1;
        t0 = GetTickCount();
        launcher_opened(&s7);
        ck(GetTickCount() - t0 < 1000 && s7.update_process != NULL && s7.check_on_open == 0,
           "on start (launcher shown): the check runs in the background once the window is up");
        pump_for(&s7, 15000, has_pid);
        DestroyWindow(s7.window);
        ck(!checker_alive(), "on start (launcher shown): closing stops it");
        launcher_store_reset();
    }

    /* ---- the check on start of a launcher NOT shown: bounded ---- */
    {
        static const struct { const char *name, *body; int ret, kind, alive_after; } starts[] = {
            { "stalled lookup", "Start-Sleep -Seconds 20; Mark 'ran-on'", 0, UPD_TIMED_OUT, 0 },
            { "unanswered question", "Report 'asking 9.9.4'; Start-Sleep -Seconds 20; Mark 'ran-on'", 0, UPD_TIMED_OUT, 0 },
            { "stalled accepted download", "$p = Partial (Join-Path $env:LOCALAPPDATA 'sightline\\updates');"
              " Mark 'partial.txt' $p; Report \"downloading 9.9.5 $p\"; Start-Sleep -Seconds 20; Mark 'ran-on'", 0, UPD_TIMED_OUT, 0 },
            { "up to date", "Report 'current 9.9.3'; exit 0", 0, UPD_CURRENT, 0 },
            { "installer started", "Report 'started 9.9.3'; Mark 'installer-started'; exit 10", 10, UPD_STARTED, 0 },
        };
        static struct launcher_state s8;
        int k;
        /* PowerShell startup can exceed 1.5 s on a busy CI runner. Give the
         * accepted-download case time to reach that phase before timing its
         * stall; otherwise its partial file is never created or tested.
         * Production uses a 30 s lookup limit. */
        g_update_check_limit_ms = 1500;
        g_update_ask_limit_ms = 1500;
        g_update_download_limit_ms = 1500;
        for (k = 0; k < 5; k++) {
            int r;
            DWORD took;
            g_update_check_limit_ms = k >= 2 ? 6000 : 1500;
            ZeroMemory(&s8, sizeof s8);
            s8.signed_copy = 1;
            tool_clear();
            ck(fake_checker(starts[k].body), "start: stand-in written");
            t0 = GetTickCount();
            r = run_start_check(&s8);
            took = GetTickCount() - t0;
            snprintf(where, sizeof where,
                     "start, no launcher, %s: expected %d/%d, got %d/%d (%lu ms)",
                     starts[k].name, starts[k].ret, starts[k].kind,
                     r, s8.update_kind, (unsigned long)took);
            ck(r == starts[k].ret && s8.update_kind == starts[k].kind && took < 9000 && s8.update_process == NULL &&
               !checker_alive() && s8.update_result[0] == L'\0', where);
            if (k == 2) {
                char p8[PATH_CAP];
                wchar_t pw[PATH_CAP];
                tool_path(L"partial.txt", file);
                get_bytes(file, p8, sizeof p8);
                MultiByteToWideChar(CP_UTF8, 0, p8, -1, pw, PATH_CAP);
                ck(pw[0] && GetFileAttributesW(pw) == INVALID_FILE_ATTRIBUTES,
                   "start, no launcher: a stalled accepted download is stopped and its partial file removed");
                DeleteFileW(file);
            }
        }
        g_update_check_limit_ms = 30000;
        g_update_ask_limit_ms = 120000;
        g_update_download_limit_ms = 600000;
    }

    ck(fake_checker(NULL), "updates: stand-in removed");
    on_command(s, ROW_ID(rn, 0), now);
    note_text(s, SP_UPDATE_STATUS, text, 256);
    ck(s->update_process == NULL && s->update_kind == UPD_MISSING &&
       wcscmp(text, L"The update checker is missing. Repair or reinstall Sightline.") == 0,
       "updates: a missing checker is reported on the page");
    tool_clear();
    tool_path(L"", file);
    RemoveDirectoryW(file);
    s->update_kind = UPD_IDLE;
    s->signed_copy = 0;
    refresh(s);
    if (prior_n && prior_n < PATH_CAP) SetEnvironmentVariableW(L"LOCALAPPDATA", prior_local);
}
#endif

/* The launcher's scale on 16:9 and 4:3 work areas at each system scale. */
static int g_fit[64], g_fit_n;
static void test_fit_dpi(void)
{
    static const int areas[][2] = {
        { 1280, 680 }, { 1366, 728 }, { 1920, 1040 }, { 2560, 1400 }, { 3840, 2120 },   /* 16:9 */
        { 1024, 728 }, { 1280, 984 }, { 1400, 1010 }, { 1600, 1160 }, { 2048, 1496 },   /* 4:3 */
    };
    static const int dpis[] = { 96, 120, 144, 168 };
    size_t a, d;
    int k;
    char where[128];
    for (d = 0; d < 4; d++)
        for (a = 0; a < sizeof areas / sizeof areas[0]; a++) {
            int f = launcher_fit_dpi(dpis[d], areas[a][0], areas[a][1]);
            RECT r = { 0, 0, MulDiv(UI_W, f, 96), MulDiv(UI_H, f, 96) };
            AdjustWindowRectEx(&r, LAUNCHER_STYLE, FALSE, LAUNCHER_EXSTYLE);
            snprintf(where, sizeof where, "fit: %d dpi on a %dx%d work area -> %d dpi, the window fits",
                     dpis[d], areas[a][0], areas[a][1], f);
            ck(f <= dpis[d] && r.right - r.left <= areas[a][0] && r.bottom - r.top <= areas[a][1], where);
            for (k = 0; k < g_fit_n; k++) if (g_fit[k] == f) break;
            if (k == g_fit_n && f != 96 && f != 120 && f != 144 && f != 168 && g_fit_n < 64) g_fit[g_fit_n++] = f;
        }
}

/* --std-handles <file>: what start_game handed a started game, one line per
 * standard handle (stdin, stdout, stderr): "index:GetFileType:console". */
static int std_handles_report(const char *path)
{
    static const DWORD ids[3] = { STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE };
    FILE *f = fopen(path, "wb");
    int k;
    if (!f) return 3;
    for (k = 0; k < 3; k++) {
        HANDLE h = GetStdHandle(ids[k]);
        DWORD mode;
        int valid = h != NULL && h != INVALID_HANDLE_VALUE;
        fprintf(f, "%d:%lu:%d\n", k, valid ? (unsigned long) GetFileType(h) : 99ul,
                valid && GetConsoleMode(h, &mode) ? 1 : 0);
    }
    fclose(f);
    return 0;
}

/* Start this program through start_game with --std-handles and read what it
 * reported; "" when it did not start, did not end, or wrote nothing. */
static void start_game_report(const wchar_t *name, char *report, size_t cap, BOOL *started)
{
    static wchar_t self[PATH_CAP], cmd[PATH_CAP], out[PATH_CAP];
    PROCESS_INFORMATION pi;
    FILE *f;
    size_t n = 0;
    report[0] = '\0';
    GetModuleFileNameW(NULL, self, PATH_CAP);
    join(out, PATH_CAP, g_root, name);
    DeleteFileW(out);
    swprintf(cmd, PATH_CAP, L"\"%ls\" --std-handles \"%ls\"", self, out);
    *started = start_game(self, cmd, g_root, &pi);
    if (!*started) return;
    if (pi.hProcess) {
        WaitForSingleObject(pi.hProcess, 15000);
        CloseHandle(pi.hProcess);
    }
    if (pi.hThread) CloseHandle(pi.hThread);
    f = _wfopen(out, L"rb");
    if (!f) return;
    n = fread(report, 1, cap - 1, f);
    report[n] = '\0';
    fclose(f);
}

/* start_game: the game gets the NUL device on all three standard handles,
 * and when that start fails the fallback runs with the caller's exact
 * command line, whatever the first CreateProcessW did to its own buffer. */
static void test_start_game(void)
{
    static const wchar_t game[] = L"C:\\Sightline\\sightline-game.exe";
    static const wchar_t original[] = L"\"C:\\Sightline\\sightline-game.exe\"";
    static wchar_t line[PATH_CAP];
    PROCESS_INFORMATION pi;
    char report[256];
    BOOL started;
    int c;
    const struct { int first, second; const char *name; } plans[] = {
        { CP_REWRITE_FAIL, CP_FAKE_START, "first call rewrites its buffer and fails" },
        { CP_FAIL, CP_FAKE_START, "first call fails untouched" },
        { CP_REWRITE_FAIL, CP_FAIL, "both calls fail" },
    };
    char where[200];

    /* the normal start: one call, NUL handles from a one-handle list, on a
     * private copy of the command line */
    wcscpy(line, original);
    g_cp_calls = 0; g_cp_plan[0] = CP_FAKE_START; g_cp_plan[1] = CP_FAIL; g_cp_armed = 1;
    started = start_game(game, line, L"C:\\Sightline", &pi);
    g_cp_armed = 0;
    ck(started && g_cp_calls == 1, "start_game: one CreateProcessW when the NUL start succeeds");
    ck(g_cp_flags[0] == (CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT) && g_cp_inherit[0] &&
       g_cp_cb[0] == sizeof(STARTUPINFOEXW) && g_cp_start_flags[0] == STARTF_USESTDHANDLES && g_cp_list[0],
       "start_game: no window, extended start info, standard handles from an attribute list");
    ck(g_cp_nul[0], "start_game: stdin, stdout and stderr are one NUL handle, not a console");
    ck(wcscmp(g_cp_text[0], original) == 0 && g_cp_buffer[0] != line,
       "start_game: the NUL start gets the command line in its own buffer");

    for (c = 0; c < (int) (sizeof plans / sizeof plans[0]); c++) {
        wcscpy(line, original);
        g_cp_calls = 0; g_cp_plan[0] = plans[c].first; g_cp_plan[1] = plans[c].second; g_cp_armed = 1;
        started = start_game(game, line, L"C:\\Sightline", &pi);
        g_cp_armed = 0;
        snprintf(where, sizeof where, "start_game fallback (%s): one retry, %s", plans[c].name,
                 plans[c].second == CP_FAIL ? "reported as not started" : "reported as started");
        ck(g_cp_calls == 2 && started == (plans[c].second != CP_FAIL), where);
        snprintf(where, sizeof where, "start_game fallback (%s): the retry gets the exact original command line",
                 plans[c].name);
        ck(wcscmp(g_cp_text[1], original) == 0 && wcscmp(line, original) == 0 &&
           g_cp_buffer[0] != g_cp_buffer[1], where);
        snprintf(where, sizeof where, "start_game fallback (%s): the retry is the plain windowless start",
                 plans[c].name);
        ck(g_cp_flags[1] == CREATE_NO_WINDOW && !g_cp_inherit[1] && g_cp_cb[1] == sizeof(STARTUPINFOW) &&
           g_cp_start_flags[1] == 0 && !g_cp_list[1], where);
    }

    /* real starts of this program: the NUL start as the launcher makes it,
     * and the fallback after a first call that rewrote its buffer and failed
     * - the child gets its arguments intact and the old windowless console */
    start_game_report(L"std-handles-nul.txt", report, sizeof report, &started);
    ck(started && strcmp(report, "0:2:0\n1:2:0\n2:2:0\n") == 0,
       "start_game, real start: the game's stdin, stdout and stderr are NUL (character device, no console)");
    if (strcmp(report, "0:2:0\n1:2:0\n2:2:0\n") != 0) printf("        reported: %s\n", report);
    g_cp_calls = 0; g_cp_plan[0] = CP_REWRITE_FAIL; g_cp_plan[1] = CP_REAL; g_cp_armed = 1;
    start_game_report(L"std-handles-fallback.txt", report, sizeof report, &started);
    g_cp_armed = 0;
    ck(started && g_cp_calls == 2 && strcmp(report, "0:2:1\n1:2:1\n2:2:1\n") == 0,
       "start_game, real fallback after a rewritten buffer: started with its arguments intact (windowless console)");
    if (strcmp(report, "0:2:1\n1:2:1\n2:2:1\n") != 0) printf("        reported: %s\n", report);
}

int main(int argc, char **argv)
{
    static struct launcher_state state;
    wchar_t path[PATH_CAP], root[PATH_CAP];
    const char asset[] = {'S','L','T','X',1,0,0,0,1,2,3,4,5,6,7,8,
                          9,10,11,12,13,14,15,16,17,18,19,20,21};
    if (argc == 2 && strcmp(argv[1], "--idle") == 0) { Sleep(20000); return 0; }
    if (argc == 6 && strcmp(argv[1], "--game-stand-in") == 0)
        return game_stand_in(argv[2], argv[3], atoi(argv[4]), atoi(argv[5]));
    if (argc == 3 && strcmp(argv[1], "--std-handles") == 0) return std_handles_report(argv[2]);
    if (argc < 2 || !MultiByteToWideChar(CP_UTF8, 0, argv[1], -1, g_root, PATH_CAP)) return 2;
    launcher_message_box = test_box;
    /* Check now's result files go to the scratch folder, not the user's TEMP. */
    join(path, PATH_CAP, g_root, L"tmp");
    CreateDirectoryW(path, NULL);
    SetEnvironmentVariableW(L"TMP", path);
    SetEnvironmentVariableW(L"TEMP", path);
    test_pages();
    test_fit_dpi();
    test_start_game();

    test_store_roundtrip();
    test_store_bounds();
    test_store_lf_and_empty();
    test_store_guards();

    ZeroMemory(&state, sizeof state);
    wcscpy(state.data_dir, g_root);
    state.ui_dpi = 96;
    state.available[0] = 1;
    state.selected_height = 720;
    read_display(&state);
    ck(create_launcher_window(&state) != NULL, "window: created hidden for the capture checks");
    test_bindings(&state);
    test_display(&state);
    test_save(argc > 2 ? argv[2] : NULL);
    test_save_pages(&state);
    test_save_race();
    test_launch_refusal();
    test_save_all_partial();
    test_dependencies(&state);
    test_presets(&state);
    test_releases_link(&state);
    test_share(&state);
#ifndef SL_PORTABLE
    state.result = 0;
    test_updates(&state);
#endif
    test_running_game(&state, argv[0]);
    DestroyWindow(state.window);

    /* prepared-artwork detection, unchanged rule */
    ZeroMemory(&state, sizeof state);
    wcscpy(state.data_dir, g_root);
    detect_presentations(&state);
    ck(state.available[0] && !state.available[1] && !state.available[2], "artwork: only ORIGINAL without prepared sets");
    join(root, PATH_CAP, g_root, L"assets"); CreateDirectoryW(root, NULL);
    join(root, PATH_CAP, g_root, L"assets\\texpacks"); CreateDirectoryW(root, NULL);
    join(root, PATH_CAP, g_root, L"assets\\texpacks\\community"); CreateDirectoryW(root, NULL);
    join(path, PATH_CAP, root, L"0014.sltx");
    put_bytes(path, asset, sizeof asset);
    detect_presentations(&state);
    ck(state.available[1] && !state.available[2], "artwork: COMMUNITY HD once its set is prepared");

    test_paths();
#ifdef SL_PORTABLE
    {
        wchar_t base[PATH_CAP], rom[PATH_CAP], remembered[PATH_CAP], ini[PATH_CAP], stored[PATH_CAP];
        ck(app_dir(base, PATH_CAP) && join(rom, PATH_CAP, base, L"baserom.u.z64") &&
           save_rom(rom) && read_saved_rom(remembered, PATH_CAP) && wcscmp(remembered, rom) == 0 &&
           portable_preferences_path(ini) &&
           GetPrivateProfileStringW(L"Launcher", L"RomPath", L"", stored, PATH_CAP, ini) &&
           wcscmp(stored, L".\\baserom.u.z64") == 0 &&
           save_preference(L"ShowLauncher", 1) && read_preference(L"ShowLauncher", 0) == 1,
           "portable: ROM path stored relative, preferences beside the program");
    }
#endif
    test_layout(96);
    test_layout(120);
    test_layout(144);
    test_layout(168);
    {   /* the scales the launcher lowers itself to on smaller work areas */
        int k;
        for (k = 0; k < g_fit_n; k++) test_layout(g_fit[k]);
        printf("  layout also checked at fitted scales:");
        for (k = 0; k < g_fit_n; k++) printf(" %d", g_fit[k]);
        printf(" dpi\n");
    }

    printf("launcher options: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
