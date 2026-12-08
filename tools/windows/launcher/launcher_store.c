/* launcher_store.c - see launcher_store.h.
 *
 * The game's settings store is compiled into this file so its row table, its
 * parser and its migration are the launcher's too. Its own writer
 * (sl_settings_save) is never reached: it runs only while the store is
 * ACTIVE, and only sl_settings_init activates it, which nothing here calls.
 * Every sl_settings_set / _ext_set therefore changes memory only, and the
 * commit below decides what reaches the file.
 *
 * The game opens the file with fopen, a narrow (ANSI code page) path. The
 * launcher's paths are wide and may hold characters outside that code page,
 * so the one fopen in the parser is routed through _wfopen here; the parse
 * itself is unchanged. */
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static FILE *launcher_store_fopen(const char *utf8_path, const char *mode)
{
    static wchar_t wide[32768];
    wchar_t wmode[8];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8_path, -1, wide, 32768) ||
        !MultiByteToWideChar(CP_UTF8, 0, mode, -1, wmode, 8))
        return NULL;
    return _wfopen(wide, wmode);
}

#define fopen launcher_store_fopen
#include "../../../src/platform/sl_settings.c"
#undef fopen

#include <SDL2/SDL.h>
#include "../../../src/platform/sl_bindings.h"
#include "../../../src/platform/sl_input.h"
#include "launcher_store.h"

/* --------------------------------------------------------------- hooks --
 * The registry, the window lists and the display maths reach a few live
 * devices and game facts. The launcher has none of them: no keyboard state
 * through SDL (its own capture reads Windows messages), no pad, no level. */
const Uint8 *SDL_GetKeyboardState(int *numkeys)
{
    if (numkeys) *numkeys = 0;
    return NULL;
}

Uint32 SDL_GetMouseState(int *x, int *y)
{
    if (x) *x = 0;
    if (y) *y = 0;
    return 0;
}

Uint8 SDL_GameControllerGetButton(SDL_GameController *c, SDL_GameControllerButton b)
{
    (void) c; (void) b;
    return 0;
}

Sint16 SDL_GameControllerGetAxis(SDL_GameController *c, SDL_GameControllerAxis a)
{
    (void) c; (void) a;
    return 0;
}

void *sl_input_active_pad(void) { return NULL; }
int sl_input_pad_family(void) { return SL_PAD_FAMILY_NONE; }
int sl_game_in_level(void) { return 0; }
int sl_game_player_count(void) { return 1; }

/* ------------------------------------------------------------ baseline -- */

static int  b_value[SL_SET_COUNT];
static struct sl_ext_line b_ext[SL_SETTINGS_EXT_MAX];
static int  b_ext_count;
static char b_bytes[LAUNCHER_STORE_CAP];
static size_t b_len;

static void snapshot_baseline(void)
{
    memcpy(b_value, s_value, sizeof b_value);
    memcpy(b_ext, s_ext, sizeof b_ext);
    b_ext_count = s_ext_count;
}

const char *launcher_store_loaded_bytes(size_t *len)
{
    if (len) *len = b_len;
    return b_bytes;
}

int launcher_store_row_count(void) { return SL_SET_COUNT; }
const char *launcher_store_row_key(int id) { return id >= 0 && id < SL_SET_COUNT ? s_rows[id].key : NULL; }
int launcher_store_row_default(int id) { return id >= 0 && id < SL_SET_COUNT ? s_rows[id].dflt : 0; }
int launcher_store_row_lo(int id) { return id >= 0 && id < SL_SET_COUNT ? s_rows[id].lo : 0; }
int launcher_store_row_hi(int id) { return id >= 0 && id < SL_SET_COUNT ? s_rows[id].hi : 0; }

/* ---------------------------------------------------------------- bytes -- */

/* 1 read (a missing file reads as zero bytes), 0 failed, -1 too large. */
static int read_bytes(const wchar_t *path, char *buf, size_t cap, size_t *len)
{
    HANDLE file = CreateFileW(path, GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    LARGE_INTEGER size;
    DWORD got = 0;
    if (file == INVALID_HANDLE_VALUE) {
        DWORD why = GetLastError();
        if (why == ERROR_FILE_NOT_FOUND || why == ERROR_PATH_NOT_FOUND) {
            *len = 0;
            buf[0] = '\0';
            return 1;
        }
        return 0;
    }
    if (!GetFileSizeEx(file, &size)) { CloseHandle(file); return 0; }
    if (size.QuadPart >= (LONGLONG) cap) { CloseHandle(file); return -1; }
    if (size.QuadPart > 0 &&
        (!ReadFile(file, buf, (DWORD) size.QuadPart, &got, NULL) ||
         got != (DWORD) size.QuadPart)) {
        CloseHandle(file);
        return 0;
    }
    CloseHandle(file);
    buf[got] = '\0';
    *len = got;
    return 1;
}

static int write_atomic(const wchar_t *path, const char *bytes, size_t len)
{
    static wchar_t temp[32768];
    HANDLE file = INVALID_HANDLE_VALUE;
    DWORD written;
    size_t done = 0;
    int i, ok;
    for (i = 0; i < 16 && file == INVALID_HANDLE_VALUE; i++) {
        int n = swprintf(temp, 32768, L"%ls.launcher.%lu.%d.tmp", path,
                         (unsigned long) GetCurrentProcessId(), i);
        if (n < 0 || n >= 32768) return 0;
        file = CreateFileW(temp, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, NULL);
        if (file == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_EXISTS)
            return 0;
    }
    if (file == INVALID_HANDLE_VALUE) return 0;
    ok = 1;
    while (ok && done < len) {
        DWORD chunk = (DWORD) (len - done > 0x10000 ? 0x10000 : len - done);
        ok = WriteFile(file, bytes + done, chunk, &written, NULL) && written == chunk;
        done += written;
    }
    ok = ok && FlushFileBuffers(file);
    if (!CloseHandle(file)) ok = 0;
    if (!ok || !MoveFileExW(temp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp);
        return 0;
    }
    return 1;
}

/* ----------------------------------------------------------------- load -- */

int launcher_store_load(const wchar_t *path)
{
    static char again[LAUNCHER_STORE_CAP];
    char *narrow;
    int attempt, n, r;
    size_t len2 = 0;

    n = WideCharToMultiByte(CP_UTF8, 0, path, -1, NULL, 0, NULL, NULL);
    if (n <= 0) return LAUNCHER_STORE_READ_FAILED;
    narrow = (char *) malloc((size_t) n);
    if (!narrow) return LAUNCHER_STORE_READ_FAILED;
    WideCharToMultiByte(CP_UTF8, 0, path, -1, narrow, n, NULL, NULL);
    /* Parse the file, then read it again: a writer that replaced it in
     * between would leave the parsed values and the remembered bytes out of
     * step, so that load is repeated. */
    for (attempt = 0; attempt < 3; attempt++) {
        int bad = 0;
        r = read_bytes(path, b_bytes, sizeof b_bytes, &b_len);
        if (r <= 0) break;
        sl_settings_defaults();
        if (b_len > 0) (void) sl_settings_load_file(narrow, &bad);
        r = read_bytes(path, again, sizeof again, &len2);
        if (r <= 0) break;
        if (len2 == b_len && memcmp(again, b_bytes, b_len) == 0) break;
        r = 0;
    }
    free(narrow);
    if (r < 0) { b_len = 0; b_bytes[0] = '\0'; return LAUNCHER_STORE_TOO_LARGE; }
    if (r == 0) { b_len = 0; b_bytes[0] = '\0'; return LAUNCHER_STORE_READ_FAILED; }
    /* The registry's own load: the compiled defaults, the stored lines and
     * the normalisation the game applies at its load (a preset spelled in
     * the other wheel form, a recorded preset the lines no longer match).
     * Those are taken as the baseline, so the launcher writes only what the
     * player changes here; the game repeats the same normalisation itself. */
    sl_bindings_reload();
    sl_bindings_wheel_sync();
    snapshot_baseline();
    return LAUNCHER_STORE_OK;
}

void launcher_store_reset(void)
{
    sl_settings_defaults();
    sl_bindings_reload();
    sl_bindings_wheel_sync();
    b_len = 0;
    b_bytes[0] = '\0';
    snapshot_baseline();
}

/* --------------------------------------------------------------- diffs -- */

static const char *ext_find_in(const struct sl_ext_line *lines, int count, const char *key)
{
    int i;
    for (i = 0; i < count; i++)
        if (strcmp(lines[i].key, key) == 0) return lines[i].val;
    return NULL;
}

/* Has this bind. key changed? *now is the current value (NULL = removed). */
static int ext_changed(const char *key, const char **now)
{
    const char *was = ext_find_in(b_ext, b_ext_count, key);
    const char *cur = ext_find_in(s_ext, s_ext_count, key);
    if (now) *now = cur;
    if (!was && !cur) return 0;
    if (!was || !cur) return 1;
    return strcmp(was, cur) != 0;
}

int launcher_store_dirty(void)
{
    int i;
    for (i = 0; i < SL_SET_COUNT; i++)
        if (s_value[i] != b_value[i]) return 1;
    for (i = 0; i < s_ext_count; i++)
        if (ext_changed(s_ext[i].key, NULL)) return 1;
    for (i = 0; i < b_ext_count; i++)
        if (ext_changed(b_ext[i].key, NULL)) return 1;
    return 0;
}

/* ---------------------------------------------------------------- render -- */

static int put(char *out, size_t cap, size_t *n, const char *s, size_t len)
{
    if (*n + len >= cap) return 0;
    memcpy(out + *n, s, len);
    *n += len;
    out[*n] = '\0';
    return 1;
}

static int put_row(char *out, size_t cap, size_t *n, const char *key, const char *value,
                   const char *eol)
{
    return put(out, cap, n, key, strlen(key)) && put(out, cap, n, "=", 1) &&
           put(out, cap, n, value, strlen(value)) && put(out, cap, n, eol, strlen(eol));
}

/* The key of one physical line the way the game's parser reads it: blanks
 * trimmed, '#' / ';' comments and lines without '=' have none. */
static int line_key(const char *line, size_t len, char *key, size_t cap)
{
    size_t a = 0, e;
    const char *eq;
    while (a < len && (line[a] == ' ' || line[a] == '\t')) a++;
    if (a >= len || line[a] == '#' || line[a] == ';' || line[a] == '\r') return 0;
    eq = memchr(line + a, '=', len - a);
    if (!eq) return 0;
    e = (size_t) (eq - line);
    while (e > a && (line[e - 1] == ' ' || line[e - 1] == '\t')) e--;
    if (e == a || e - a >= cap) return 0;
    memcpy(key, line + a, e - a);
    key[e - a] = '\0';
    return 1;
}

static int scalar_index(const char *key)
{
    int i;
    for (i = 0; i < SL_SET_COUNT; i++)
        if (strcmp(s_rows[i].key, key) == 0) return i;
    return -1;
}

int launcher_store_render(const char *old, size_t old_len,
                          char *out, size_t cap, size_t *out_len)
{
    unsigned char seen_row[SL_SET_COUNT];
    unsigned char seen_ext[SL_SETTINGS_EXT_MAX];
    const char *eol = "\r\n";
    size_t pos = 0, n = 0;
    int i;
    char num[16];

    memset(seen_row, 0, sizeof seen_row);
    memset(seen_ext, 0, sizeof seen_ext);
    if (cap == 0) return 0;
    out[0] = '\0';
    {   /* the file's own line ending: the first one it uses */
        const char *lf = old_len ? memchr(old, '\n', old_len) : NULL;
        if (lf) eol = (lf > old && lf[-1] == '\r') ? "\r\n" : "\n";
    }
    if (old_len == 0 && !put_row(out, cap, &n, "version", "1", eol)) return 0;
    while (pos < old_len) {
        size_t start = pos, body, line_len;
        char key[SL_SETTINGS_EXT_KEY + 32];
        while (pos < old_len && old[pos] != '\n') pos++;
        if (pos < old_len) pos++;
        line_len = pos - start;
        body = line_len;
        if (body && old[start + body - 1] == '\n') body--;
        if (body && old[start + body - 1] == '\r') body--;
        if (line_key(old + start, body, key, sizeof key)) {
            int row = scalar_index(key);
            const char *now;
            char this_eol[3];
            memcpy(this_eol, old + start + body, line_len - body);
            this_eol[line_len - body] = '\0';
            if (row >= 0 && s_value[row] != b_value[row]) {
                snprintf(num, sizeof num, "%d", s_value[row]);
                if (!put_row(out, cap, &n, key, num, this_eol)) return 0;
                seen_row[row] = 1;
                continue;
            }
            if (strncmp(key, SL_SETTINGS_EXT_PREFIX, strlen(SL_SETTINGS_EXT_PREFIX)) == 0 &&
                ext_changed(key, &now)) {
                for (i = 0; i < s_ext_count; i++)
                    if (strcmp(s_ext[i].key, key) == 0) seen_ext[i] = 1;
                if (now && !put_row(out, cap, &n, key, now, this_eol)) return 0;
                continue;
            }
        }
        if (!put(out, cap, &n, old + start, line_len)) return 0;
    }
    /* Appended rows start on a line of their own: a last line without an
     * ending gets the file's ending first. */
    for (i = 0; i < SL_SET_COUNT; i++) {
        if (seen_row[i] || s_value[i] == b_value[i]) continue;
        if (n > 0 && out[n - 1] != '\n' && !put(out, cap, &n, eol, strlen(eol))) return 0;
        snprintf(num, sizeof num, "%d", s_value[i]);
        if (!put_row(out, cap, &n, s_rows[i].key, num, eol)) return 0;
    }
    for (i = 0; i < s_ext_count; i++) {
        if (seen_ext[i] || !ext_changed(s_ext[i].key, NULL)) continue;
        if (n > 0 && out[n - 1] != '\n' && !put(out, cap, &n, eol, strlen(eol))) return 0;
        if (!put_row(out, cap, &n, s_ext[i].key, s_ext[i].val, eol)) return 0;
    }
    *out_len = n;
    return 1;
}

/* ---------------------------------------------------------------- commit -- */

int launcher_store_commit(const wchar_t *path)
{
    static char now[LAUNCHER_STORE_CAP];
    static char next[LAUNCHER_STORE_CAP];
    size_t now_len = 0, next_len = 0;
    int r = read_bytes(path, now, sizeof now, &now_len);
    if (r < 0) return LAUNCHER_STORE_TOO_LARGE;
    if (r == 0) return LAUNCHER_STORE_READ_FAILED;
    if (now_len != b_len || memcmp(now, b_bytes, b_len) != 0)
        return LAUNCHER_STORE_CHANGED_OUTSIDE;
    if (!launcher_store_dirty()) return LAUNCHER_STORE_OK;
    if (!launcher_store_render(b_bytes, b_len, next, sizeof next, &next_len))
        return LAUNCHER_STORE_TOO_LARGE;
    if (!write_atomic(path, next, next_len)) return LAUNCHER_STORE_WRITE_FAILED;
    memcpy(b_bytes, next, next_len);
    b_bytes[next_len] = '\0';
    b_len = next_len;
    snapshot_baseline();
    return LAUNCHER_STORE_OK;
}
