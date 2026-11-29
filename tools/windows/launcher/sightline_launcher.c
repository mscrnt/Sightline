/* Windows player entry point for the planned installer.
 *
 * The installed shortcut targets Sightline.exe (this GUI program). The game
 * binary is installed beside it as sightline-game.exe. Nothing copies or
 * modifies the player's ROM. The selected path lives in HKCU and an existing
 * v0.4.x rom-path.txt is read once as a migration source.
 */
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>
#include <wincrypt.h>
#include <gdiplus.h>
#include <objidl.h>
#include <wchar.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#define PATH_CAP 32768
#define ROM_SIZE 12582912LL
#define ID_PLAY 1001
#define ID_CANCEL 1002
#define ID_SIZE_480 1003
#define ID_SHOW_LAUNCHER 1004
#define ID_SIZE_720 1005
#define ID_SIZE_1080 1006
#define ID_PRESENT_ORIGINAL 1010
#define ID_PRESENT_COMMUNITY 1011
#define ID_PRESENT_XBLA 1012
#define ID_SPRINT 1020
#define ID_OPTIMIZED 1021
#define ID_WORLD_DETAIL 1022
#define ID_SHOW_FPS 1023
#define ID_CHECK_UPDATES 1024
#define ID_UPDATE_NOW 1030
#define ID_MODE_WINDOWED 1040
#define ID_MODE_BORDERLESS 1041
#define ID_MODE_FULLSCREEN 1042
#define ID_ASPECT_4_3 1050
#define ID_ASPECT_16_9 1051
#define ID_ASPECT_21_9 1052
#define ID_ASPECT_32_9 1053
#define ID_NAV_PLAY 1060
#define ID_NAV_OPTIONS 1061

#ifdef SL_PREVIEW_ISOLATED
#define SL_PLAYER_DATA_NAME L"sightline-preview"
#define SL_REG_PATH L"Software\\SightlinePreview"
#else
#define SL_PLAYER_DATA_NAME L"sightline"
#define SL_REG_PATH L"Software\\Sightline"
#endif

static const BYTE rom_sha1[20] = {
    0xab, 0xe0, 0x1e, 0x4a, 0xeb, 0x03, 0x3b, 0x6c, 0x08, 0x36,
    0x81, 0x9f, 0x54, 0x9c, 0x79, 0x1b, 0x26, 0xcf, 0xde, 0x83
};

enum rom_result { ROM_OK, ROM_MISSING, ROM_SIZE_WRONG, ROM_HASH_WRONG, ROM_READ_ERROR };

static void show_info(const wchar_t *message)
{
    MessageBoxW(NULL, message, L"Sightline", MB_OK | MB_ICONINFORMATION);
}

static void error(const wchar_t *message)
{
    MessageBoxW(NULL, message, L"Sightline", MB_OK | MB_ICONERROR);
}

static int join(wchar_t *out, size_t cap, const wchar_t *base, const wchar_t *leaf)
{
    int n = swprintf(out, cap, L"%ls\\%ls", base, leaf);
    return n >= 0 && (size_t)n < cap;
}

static int app_dir(wchar_t *dir, size_t cap)
{
    DWORD n = GetModuleFileNameW(NULL, dir, (DWORD)cap);
    wchar_t *slash;
    if (!n || n >= cap) return 0;
    slash = wcsrchr(dir, L'\\');
    if (!slash) return 0;
    *slash = L'\0';
    return 1;
}

static int player_dir(wchar_t *dir, size_t cap)
{
#ifdef SL_PORTABLE
    wchar_t base[PATH_CAP];
    if (!app_dir(base, PATH_CAP) || !join(dir, cap, base, L"player-data")) return 0;
#else
    wchar_t local[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE,
                                NULL, SHGFP_TYPE_CURRENT, local))) return 0;
    if (!join(dir, cap, local, SL_PLAYER_DATA_NAME)) return 0;
#endif
    if (CreateDirectoryW(dir, NULL)) return 1;
    return GetLastError() == ERROR_ALREADY_EXISTS &&
           (GetFileAttributesW(dir) & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

#ifdef SL_PORTABLE
static int portable_preferences_path(wchar_t *path)
{
    wchar_t dir[PATH_CAP];
    return player_dir(dir, PATH_CAP) &&
           join(path, PATH_CAP, dir, L"launcher.ini");
}
#endif

static int read_saved_rom(wchar_t *path, size_t cap)
{
#ifdef SL_PORTABLE
    wchar_t ini[PATH_CAP], stored[PATH_CAP], base[PATH_CAP];
    DWORD n;
    if (!portable_preferences_path(ini) ||
        !app_dir(base, PATH_CAP)) return 0;
    n = GetPrivateProfileStringW(L"Launcher", L"RomPath", L"", stored,
                                 PATH_CAP, ini);
    if (!n || n >= PATH_CAP - 1) return 0;
    if (stored[0] == L'.' && stored[1] == L'\\')
        return join(path, cap, base, stored + 2);
    if (wcslen(stored) >= cap) return 0;
    wcscpy(path, stored);
    return 1;
#else
    HKEY key;
    DWORD bytes = (DWORD)(cap * sizeof(wchar_t));
    LSTATUS status = RegOpenKeyExW(HKEY_CURRENT_USER, SL_REG_PATH, 0,
                                   KEY_QUERY_VALUE, &key);
    if (status != ERROR_SUCCESS) return 0;
    status = RegGetValueW(key, NULL, L"RomPath", RRF_RT_REG_SZ | RRF_NOEXPAND,
                          NULL, path, &bytes);
    RegCloseKey(key);
    return status == ERROR_SUCCESS && path[0] != L'\0';
#endif
}

static int save_rom(const wchar_t *path)
{
#ifdef SL_PORTABLE
    wchar_t ini[PATH_CAP], base[PATH_CAP], relative[PATH_CAP];
    size_t base_len;
    const wchar_t *stored = path;
    if (!portable_preferences_path(ini) || !app_dir(base, PATH_CAP)) return 0;
    base_len = wcslen(base);
    if (wcslen(path) > base_len && _wcsnicmp(path, base, base_len) == 0 &&
        path[base_len] == L'\\') {
        if (swprintf(relative, PATH_CAP, L".\\%ls", path + base_len + 1) < 0) return 0;
        stored = relative;
    }
    return WritePrivateProfileStringW(L"Launcher", L"RomPath", stored, ini);
#else
    HKEY key;
    DWORD bytes;
    LSTATUS status = RegCreateKeyExW(HKEY_CURRENT_USER, SL_REG_PATH, 0,
                                     NULL, 0, KEY_SET_VALUE, NULL, &key, NULL);
    if (status != ERROR_SUCCESS) return 0;
    bytes = (DWORD)((wcslen(path) + 1) * sizeof(wchar_t));
    status = RegSetValueExW(key, L"RomPath", 0, REG_SZ, (const BYTE *)path, bytes);
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
#endif
}

static DWORD read_preference(const wchar_t *name, DWORD fallback)
{
#ifdef SL_PORTABLE
    wchar_t ini[PATH_CAP];
    if (!portable_preferences_path(ini)) return fallback;
    return (DWORD)GetPrivateProfileIntW(L"Launcher", name, (INT)fallback, ini);
#else
    HKEY key;
    DWORD value = fallback, bytes = sizeof value, type = REG_DWORD;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, SL_REG_PATH, 0, KEY_QUERY_VALUE, &key)
        != ERROR_SUCCESS) return fallback;
    if (RegQueryValueExW(key, name, NULL, &type, (BYTE *)&value, &bytes)
        != ERROR_SUCCESS || type != REG_DWORD || bytes != sizeof value)
        value = fallback;
    RegCloseKey(key);
    return value;
#endif
}

static int save_preference(const wchar_t *name, DWORD value)
{
#ifdef SL_PORTABLE
    wchar_t ini[PATH_CAP], text[16];
    if (!portable_preferences_path(ini) ||
        swprintf(text, 16, L"%lu", (unsigned long)value) < 0) return 0;
    return WritePrivateProfileStringW(L"Launcher", name, text, ini);
#else
    HKEY key;
    LSTATUS status = RegCreateKeyExW(HKEY_CURRENT_USER, SL_REG_PATH, 0,
                                    NULL, 0, KEY_SET_VALUE, NULL, &key, NULL);
    if (status != ERROR_SUCCESS) return 0;
    status = RegSetValueExW(key, name, 0, REG_DWORD,
                            (const BYTE *)&value, sizeof value);
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
#endif
}

/* Read the game's flat config without claiming ownership of its other rows,
 * including custom bindings. The launcher only edits the few rows it shows. */
static int config_path(const wchar_t *data_dir, wchar_t *path)
{
    return join(path, PATH_CAP, data_dir, L"config.ini");
}

static int read_config_text(const wchar_t *path, char *text, DWORD cap, DWORD *length)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    LARGE_INTEGER size;
    DWORD got;
    if (file == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND) {
            text[0] = '\0'; *length = 0; return 1;
        }
        return 0;
    }
    if (!GetFileSizeEx(file, &size) || size.QuadPart >= cap ||
        !ReadFile(file, text, (DWORD)size.QuadPart, &got, NULL) ||
        got != (DWORD)size.QuadPart) {
        CloseHandle(file);
        return 0;
    }
    CloseHandle(file);
    text[got] = '\0';
    *length = got;
    return 1;
}

static int config_value(const char *text, const char *key, int fallback, int lo, int hi)
{
    size_t key_len = strlen(key);
    const char *p = text;
    int result = fallback;
    while (*p) {
        const char *end = strchr(p, '\n');
        const char *v;
        char *after;
        long parsed;
        if (!end) end = p + strlen(p);
        if ((size_t)(end - p) > key_len && memcmp(p, key, key_len) == 0 &&
            p[key_len] == '=') {
            v = p + key_len + 1;
            parsed = strtol(v, &after, 10);
            if (after != v && (after == end || (after + 1 == end && *after == '\r')) &&
                parsed >= lo && parsed <= hi) result = (int)parsed;
        }
        p = *end ? end + 1 : end;
    }
    return result;
}

static int prepared_file(const wchar_t *root, const wchar_t *relative,
                         const char *magic, LONGLONG minimum)
{
    wchar_t path[PATH_CAP];
    HANDLE file;
    LARGE_INTEGER size;
    BYTE header[8];
    DWORD got = 0;
    if (!join(path, PATH_CAP, root, relative)) return 0;
    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= minimum ||
        !ReadFile(file, header, sizeof header, &got, NULL)) got = 0;
    CloseHandle(file);
    return got == sizeof header && memcmp(header, magic, 4) == 0 &&
           header[4] != 0 && header[5] == 0 && header[6] == 0 && header[7] == 0;
}

struct launcher_state;
static void detect_presentations(struct launcher_state *state);

struct launcher_state {
    HWND window;
    HWND sizes[3], presentations[3], modes[3], aspects[4], options[4], show, updates, play;
    HWND page_tabs[2], page_controls[2][24];
    int page_count[2], page;
    int selected_height;
    int presentation, available[3];
    int window_mode, aspect, window_width, window_height;
    int sprint, optimized, world_detail, show_fps;
    int show_launcher;
    int check_updates;
    int result;
    wchar_t data_dir[PATH_CAP];
    HBRUSH background;
    HFONT heading_font, body_font, small_font;
    ULONG_PTR gdiplus_token;
    IStream *banner_stream;
    GpImage *banner;
};

static void detect_presentations(struct launcher_state *state)
{
    wchar_t texroot[PATH_CAP], worldroot[PATH_CAP];
    DWORD n;
    state->available[0] = 1;
    n = GetEnvironmentVariableW(L"SL_TEXPACK_ROOT", texroot, PATH_CAP);
    if (!n || n >= PATH_CAP)
        join(texroot, PATH_CAP, state->data_dir, L"assets\\texpacks");
    n = GetEnvironmentVariableW(L"SL_WORLDASSET_ROOT", worldroot, PATH_CAP);
    if (!n || n >= PATH_CAP)
        join(worldroot, PATH_CAP, state->data_dir, L"assets\\worldassets");
    state->available[1] = prepared_file(texroot, L"community\\0014.sltx", "SLTX", 28);
    state->available[2] = prepared_file(texroot, L"xbla\\0008.sltx", "SLTX", 28) &&
        prepared_file(worldroot, L"xbla\\environment.slen", "SLEN", 32) &&
        prepared_file(worldroot, L"xbla\\background\\dam.slwa", "SLWA", 128);
}

static int load_game_options(struct launcher_state *state)
{
    wchar_t path[PATH_CAP];
    char *text = (char *)HeapAlloc(GetProcessHeap(), 0, 65536);
    DWORD length;
    int ok;
    if (!text || !config_path(state->data_dir, path)) {
        if (text) HeapFree(GetProcessHeap(), 0, text);
        return 0;
    }
    ok = read_config_text(path, text, 65536, &length);
    if (ok) {
        (void)length;
        state->presentation = config_value(text, "presentation", 0, 0, 2);
        state->window_mode = config_value(text, "window_mode", 0, 0, 2);
        state->aspect = config_value(text, "aspect_ratio", 0, 0, 3);
        state->window_width = config_value(text, "window_width", 0, 0, 16384);
        state->window_height = config_value(text, "window_height", 0, 0, 16384);
        if (state->window_width && state->window_height)
            state->selected_height = state->window_height == 480 ||
                                     state->window_height == 720 ||
                                     state->window_height == 1080 ? state->window_height : 0;
        state->sprint = config_value(text, "sprint_enabled", 0, 0, 1);
        state->optimized = config_value(text, "optimized_rendering", 1, 0, 1);
        state->world_detail = config_value(text, "world_detail", 0, 0, 1);
        state->show_fps = config_value(text, "show_fps", 0, 0, 1);
        if (!state->available[state->presentation]) state->presentation = 0;
    }
    HeapFree(GetProcessHeap(), 0, text);
    return ok;
}

static int save_game_options(const struct launcher_state *state)
{
    static const char *const keys[] = {
        "presentation", "window_mode", "aspect_ratio", "window_width", "window_height",
        "sprint_enabled", "optimized_rendering", "world_detail", "show_fps"
    };
    static const int defaults[] = {0, 0, 0, 0, 0, 0, 1, 0, 0};
    static const int maximums[] = {2, 2, 3, 16384, 16384, 1, 1, 1, 1};
    int values[] = {state->presentation, state->window_mode, state->aspect,
                    state->window_width, state->window_height,
                    state->sprint, state->optimized,
                    state->world_detail, state->show_fps};
    wchar_t path[PATH_CAP], temp[PATH_CAP];
    char *old = (char *)HeapAlloc(GetProcessHeap(), 0, 65536);
    char *next = (char *)HeapAlloc(GetProcessHeap(), 0, 131072);
    DWORD old_length, written;
    size_t used = 0, i, cursor = 0;
    HANDLE file;
    int ok = 0;
    int temp_len;
    if (!old || !next || !config_path(state->data_dir, path)) goto done;
    temp_len = swprintf(temp, PATH_CAP, L"%ls\\config.ini.launcher.%lu.tmp",
                        state->data_dir, (unsigned long)GetCurrentProcessId());
    if (temp_len < 0 || temp_len >= PATH_CAP ||
        !read_config_text(path, old, 65536, &old_length)) goto done;
    for (i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        if (config_value(old, keys[i], defaults[i], 0, maximums[i]) != values[i])
            break;
    }
    if (i == sizeof keys / sizeof keys[0]) { ok = 1; goto done; }
    while (cursor < old_length) {
        size_t start = cursor, line_length;
        int owned = 0;
        while (cursor < old_length && old[cursor] != '\n') cursor++;
        if (cursor < old_length) cursor++;
        line_length = cursor - start;
        for (i = 0; i < sizeof keys / sizeof keys[0]; i++) {
            size_t n = strlen(keys[i]);
            if (line_length > n && memcmp(old + start, keys[i], n) == 0 &&
                old[start + n] == '=') { owned = 1; break; }
        }
        if (!owned) {
            if (used + line_length >= 131072) goto done;
            memcpy(next + used, old + start, line_length);
            used += line_length;
        }
    }
    if (used && next[used - 1] != '\n') next[used++] = '\n';
    if (!used) { memcpy(next, "version=1\n", 10); used = 10; }
    for (i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        int n = sprintf(next + used, "%s=%d\n", keys[i], values[i]);
        if (n <= 0 || used + (size_t)n >= 131072) goto done;
        used += (size_t)n;
    }
    file = CreateFileW(temp, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) goto done;
    ok = WriteFile(file, next, (DWORD)used, &written, NULL) && written == used &&
         FlushFileBuffers(file);
    CloseHandle(file);
    if (!ok || !MoveFileExW(temp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp);
        ok = 0;
    }
done:
    if (old) HeapFree(GetProcessHeap(), 0, old);
    if (next) HeapFree(GetProcessHeap(), 0, next);
    return ok;
}

static void load_launcher_banner(struct launcher_state *state)
{
    GdiplusStartupInput input;
    HRSRC resource;
    HGLOBAL loaded, owned;
    void *bytes;
    DWORD length;
    ZeroMemory(&input, sizeof input);
    input.GdiplusVersion = 1;
    if (GdiplusStartup(&state->gdiplus_token, &input, NULL) != Ok) return;
    resource = FindResourceW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(2), RT_RCDATA);
    if (!resource) return;
    loaded = LoadResource(GetModuleHandleW(NULL), resource);
    length = SizeofResource(GetModuleHandleW(NULL), resource);
    if (!loaded || !length) return;
    owned = GlobalAlloc(GMEM_MOVEABLE, length);
    if (!owned) return;
    bytes = GlobalLock(owned);
    if (!bytes) { GlobalFree(owned); return; }
    memcpy(bytes, LockResource(loaded), length);
    GlobalUnlock(owned);
    if (FAILED(CreateStreamOnHGlobal(owned, TRUE, &state->banner_stream))) {
        GlobalFree(owned);
        return;
    }
    if (GdipLoadImageFromStream(state->banner_stream, &state->banner) != Ok)
        state->banner = NULL;
}

#ifndef SL_PORTABLE
static int run_update_check(int quiet)
{
    wchar_t dir[PATH_CAP], system[PATH_CAP], script[PATH_CAP], shell[PATH_CAP];
    wchar_t command[PATH_CAP];
    STARTUPINFOW start;
    PROCESS_INFORMATION process;
    DWORD code = 1;
    int n;
    if (!app_dir(dir, PATH_CAP) || !join(script, PATH_CAP, dir, L"tools\\update-sightline.ps1") ||
        GetFileAttributesW(script) == INVALID_FILE_ATTRIBUTES ||
        !GetSystemDirectoryW(system, PATH_CAP) ||
        !join(shell, PATH_CAP, system, L"WindowsPowerShell\\v1.0\\powershell.exe")) {
        if (!quiet) error(L"The update checker is missing. Repair or reinstall Sightline.");
        return 1;
    }
    n = swprintf(command, PATH_CAP,
        L"\"%ls\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File \"%ls\"%ls",
        shell, script, quiet ? L" -Quiet" : L"");
    if (n < 0 || n >= PATH_CAP) return 1;
    ZeroMemory(&start, sizeof start);
    ZeroMemory(&process, sizeof process);
    start.cb = sizeof start;
    start.dwFlags = STARTF_USESHOWWINDOW;
    start.wShowWindow = SW_HIDE;
    if (!CreateProcessW(shell, command, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                        NULL, dir, &start, &process)) {
        if (!quiet) error(L"Sightline could not start its update checker.");
        return 1;
    }
    CloseHandle(process.hThread);
    WaitForSingleObject(process.hProcess, INFINITE);
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
    return (int)code;
}
#endif

static HWND launcher_control(HWND parent, const wchar_t *kind, const wchar_t *label,
                             DWORD style, int x, int y, int w, int h, int id, HFONT font)
{
    HWND control = CreateWindowExW(0, kind, label, WS_CHILD | WS_VISIBLE | style,
                                    x, y, w, h, parent, (HMENU)(INT_PTR)id,
                                    GetModuleHandleW(NULL), NULL);
    if (control && font) SendMessageW(control, WM_SETFONT, (WPARAM)font, TRUE);
    return control;
}

static HWND page_control(struct launcher_state *state, HWND parent, int page,
                         const wchar_t *kind, const wchar_t *label, DWORD style,
                         int x, int y, int w, int h, int id, HFONT font)
{
    HWND control;
    if (page < 0 || page > 1 || state->page_count[page] >= 24) return NULL;
    control = launcher_control(parent, kind, label, style, x, y, w, h, id, font);
    if (control) {
        state->page_controls[page][state->page_count[page]++] = control;
        if (state->page != page) ShowWindow(control, SW_HIDE);
    }
    return control;
}

static void select_page(struct launcher_state *state, int page)
{
    if (page < 0 || page > 1 || page == state->page) return;
    for (int i = 0; i < state->page_count[state->page]; i++)
        ShowWindow(state->page_controls[state->page][i], SW_HIDE);
    state->page = page;
    for (int i = 0; i < state->page_count[page]; i++)
        ShowWindow(state->page_controls[page][i], SW_SHOW);
    for (int i = 0; i < 2; i++) InvalidateRect(state->page_tabs[i], NULL, TRUE);
}

static int window_width_for_aspect(int height, int aspect);

static int windowed_size_fits(const struct launcher_state *state, int height)
{
    int screen_w = GetSystemMetrics(SM_CXSCREEN);
    int screen_h = GetSystemMetrics(SM_CYSCREEN);
    int width = window_width_for_aspect(height, state->aspect);
    return screen_w > 0 && screen_h > 0 && width > 0 &&
           width <= screen_w && height <= screen_h;
}

static void refresh_size_controls(struct launcher_state *state)
{
    static const int heights[3] = {480, 720, 1080};
    for (int i = 0; i < 3; i++)
        if (state->sizes[i])
            EnableWindow(state->sizes[i], state->window_mode == 0 &&
                                            windowed_size_fits(state, heights[i]));
}

static int window_width_for_aspect(int height, int aspect)
{
    static const int numerators[4] = {4, 16, 32, 21};
    static const int denominators[4] = {3, 9, 9, 9};
    int width;
    if (height <= 0 || aspect < 0 || aspect > 3) return 0;
    width = (height * numerators[aspect] + denominators[aspect] / 2) /
            denominators[aspect];
    return width <= 16384 ? width : 0;
}

static void launcher_titlebar(HWND window)
{
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (dwm) {
        typedef HRESULT (WINAPI *set_attribute)(HWND, DWORD, const void *, DWORD);
        set_attribute set = (set_attribute)GetProcAddress(dwm, "DwmSetWindowAttribute");
        BOOL enabled = TRUE;
        if (set) set(window, 20, &enabled, sizeof enabled);
        FreeLibrary(dwm);
    }
}

static void draw_launcher_button(const DRAWITEMSTRUCT *item, struct launcher_state *state)
{
    HDC dc = item->hDC;
    RECT r = item->rcItem, text_rect;
    int id = (int)item->CtlID;
    int active = (id == ID_SIZE_480 && state->selected_height == 480) ||
                 (id == ID_SIZE_720 && state->selected_height == 720) ||
                 (id == ID_SIZE_1080 && state->selected_height == 1080) ||
                 (id >= ID_PRESENT_ORIGINAL && id <= ID_PRESENT_XBLA &&
                  state->presentation == id - ID_PRESENT_ORIGINAL) ||
                 (id >= ID_MODE_WINDOWED && id <= ID_MODE_FULLSCREEN &&
                  state->window_mode == id - ID_MODE_WINDOWED) ||
                 (id == ID_ASPECT_4_3 && state->aspect == 0) ||
                 (id == ID_ASPECT_16_9 && state->aspect == 1) ||
                 (id == ID_ASPECT_21_9 && state->aspect == 3) ||
                 (id == ID_ASPECT_32_9 && state->aspect == 2) ||
                 (id == ID_NAV_PLAY && state->page == 0) ||
                 (id == ID_NAV_OPTIONS && state->page == 1);
    COLORREF fill = (active || id == ID_PLAY) ? RGB(255, 216, 28) : RGB(25, 27, 35);
    COLORREF edge = (active || id == ID_PLAY) ? RGB(255, 216, 28) : RGB(68, 70, 80);
    COLORREF color = (active || id == ID_PLAY) ? RGB(9, 10, 14) : RGB(236, 237, 241);
    HBRUSH brush;
    HPEN pen;
    HGDIOBJ old_brush, old_pen, old_font;
    const wchar_t *title = NULL;
    if (item->itemState & ODS_DISABLED) {
        fill = RGB(19, 20, 26);
        edge = RGB(41, 42, 49);
        color = RGB(112, 115, 125);
    }
    if (item->itemState & ODS_SELECTED) fill = RGB(210, 158, 20);
    FillRect(dc, &r, state->background);
    brush = CreateSolidBrush(fill);
    pen = CreatePen(PS_SOLID, 1, edge);
    old_brush = SelectObject(dc, brush);
    old_pen = SelectObject(dc, pen);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, 10, 10);
    SelectObject(dc, old_pen);
    SelectObject(dc, old_brush);
    DeleteObject(pen);
    DeleteObject(brush);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    old_font = SelectObject(dc, state->body_font);
    text_rect = r;
    if (id == ID_SIZE_480 || id == ID_SIZE_720 || id == ID_SIZE_1080) {
        title = id == ID_SIZE_480 ? L"480p" : id == ID_SIZE_720 ? L"720p" : L"1080p";
        DrawTextW(dc, title, -1, &text_rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else if (id == ID_SHOW_LAUNCHER || id == ID_CHECK_UPDATES ||
               (id >= ID_SPRINT && id <= ID_SHOW_FPS)) {
        RECT box = {r.left + 14, r.top + 12, r.left + 32, r.top + 30};
        int checked = id == ID_SHOW_LAUNCHER ? state->show_launcher :
                      id == ID_CHECK_UPDATES ? state->check_updates :
                      id == ID_SPRINT ? state->sprint :
                      id == ID_OPTIMIZED ? state->optimized :
                      id == ID_WORLD_DETAIL ? state->world_detail : state->show_fps;
        HBRUSH box_brush = CreateSolidBrush(checked ? RGB(255, 216, 28) : RGB(25, 27, 35));
        HPEN box_pen = CreatePen(PS_SOLID, 1, RGB(255, 216, 28));
        old_brush = SelectObject(dc, box_brush);
        old_pen = SelectObject(dc, box_pen);
        Rectangle(dc, box.left, box.top, box.right, box.bottom);
        if (checked) {
            HPEN check_pen = CreatePen(PS_SOLID, 2, RGB(9, 10, 14));
            SelectObject(dc, check_pen);
            MoveToEx(dc, box.left + 4, box.top + 9, NULL);
            LineTo(dc, box.left + 8, box.top + 13);
            LineTo(dc, box.left + 15, box.top + 5);
            SelectObject(dc, box_pen);
            DeleteObject(check_pen);
        }
        SelectObject(dc, old_pen);
        SelectObject(dc, old_brush);
        DeleteObject(box_pen);
        DeleteObject(box_brush);
        text_rect.left = r.left + 44;
        title = id == ID_SHOW_LAUNCHER ? L"Show this launcher when Sightline starts" :
                id == ID_CHECK_UPDATES ? L"Check for updates on start" :
                id == ID_SPRINT ? L"Sprint" :
                id == ID_OPTIMIZED ? L"Optimized Rendering" :
                id == ID_WORLD_DETAIL ? L"Enhanced world detail" : L"Show FPS";
        DrawTextW(dc, title, -1,
                  &text_rect, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    } else if (id >= ID_PRESENT_ORIGINAL && id <= ID_PRESENT_XBLA) {
        title = id == ID_PRESENT_ORIGINAL ? L"Original" :
                id == ID_PRESENT_COMMUNITY ? L"Community HD" : L"XBLA";
        DrawTextW(dc, title, -1, &text_rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else if (id >= ID_MODE_WINDOWED && id <= ID_MODE_FULLSCREEN) {
        title = id == ID_MODE_WINDOWED ? L"Windowed" :
                id == ID_MODE_BORDERLESS ? L"Borderless" : L"Fullscreen";
        DrawTextW(dc, title, -1, &text_rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else if (id >= ID_ASPECT_4_3 && id <= ID_ASPECT_32_9) {
        title = id == ID_ASPECT_4_3 ? L"4:3" :
                id == ID_ASPECT_16_9 ? L"16:9" :
                id == ID_ASPECT_21_9 ? L"21:9" : L"32:9";
        DrawTextW(dc, title, -1, &text_rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else if (id == ID_NAV_PLAY || id == ID_NAV_OPTIONS) {
        title = id == ID_NAV_PLAY ? L"PLAY SETUP" : L"OPTIONS";
        DrawTextW(dc, title, -1, &text_rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else {
        title = id == ID_PLAY ? L"PLAY" : id == ID_UPDATE_NOW ? L"Check now" : L"Cancel";
        DrawTextW(dc, title, -1, &text_rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    SelectObject(dc, old_font);
    if (item->itemState & ODS_FOCUS) {
        InflateRect(&r, -4, -4);
        DrawFocusRect(dc, &r);
    }
}

static LRESULT CALLBACK launcher_proc(HWND window, UINT message,
                                       WPARAM wparam, LPARAM lparam)
{
    struct launcher_state *state = (struct launcher_state *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (message == WM_CREATE) {
        CREATESTRUCTW *created = (CREATESTRUCTW *)lparam;
        state = (struct launcher_state *)created->lpCreateParams;
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)state);
        state->background = CreateSolidBrush(RGB(9, 10, 14));
        state->heading_font = CreateFontW(-21, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                          DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        state->body_font = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                       DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        state->small_font = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                        DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        state->show_launcher = read_preference(L"ShowLauncher", 1) != 0;
#ifndef SL_PORTABLE
        state->check_updates = read_preference(L"CheckUpdates", 0) != 0;
#endif
        load_launcher_banner(state);
        launcher_titlebar(window);
        state->page_tabs[0] = launcher_control(window, L"BUTTON", L"Play setup",
            BS_OWNERDRAW | WS_TABSTOP, 32, 111, 244, 42, ID_NAV_PLAY, state->body_font);
        state->page_tabs[1] = launcher_control(window, L"BUTTON", L"Options",
            BS_OWNERDRAW | WS_TABSTOP, 284, 111, 244, 42, ID_NAV_OPTIONS, state->body_font);
        page_control(state, window, 0, L"STATIC", L"Starting presentation", 0,
                     32, 169, 496, 27, 1101, state->heading_font);
        state->presentations[0] = page_control(state, window, 0, L"BUTTON", L"Original",
            BS_OWNERDRAW | WS_TABSTOP, 32, 202, 160, 42, ID_PRESENT_ORIGINAL, state->body_font);
        state->presentations[1] = page_control(state, window, 0, L"BUTTON", L"Community HD",
            BS_OWNERDRAW | WS_TABSTOP, 200, 202, 160, 42, ID_PRESENT_COMMUNITY, state->body_font);
        state->presentations[2] = page_control(state, window, 0, L"BUTTON", L"XBLA",
            BS_OWNERDRAW | WS_TABSTOP, 368, 202, 160, 42, ID_PRESENT_XBLA, state->body_font);
        if (!state->available[1]) EnableWindow(state->presentations[1], FALSE);
        if (!state->available[2]) EnableWindow(state->presentations[2], FALSE);
        page_control(state, window, 0, L"STATIC", L"Only prepared artwork can be selected.", 0,
                     32, 250, 496, 21, 1102, state->small_font);
        page_control(state, window, 0, L"STATIC", L"Display", 0,
                     32, 281, 496, 27, 1103, state->heading_font);
        page_control(state, window, 0, L"STATIC", L"Window mode", 0,
                     32, 313, 496, 19, 1105, state->small_font);
        state->modes[0] = page_control(state, window, 0, L"BUTTON", L"Windowed",
            BS_OWNERDRAW | WS_TABSTOP, 32, 335, 160, 38, ID_MODE_WINDOWED, state->body_font);
        state->modes[1] = page_control(state, window, 0, L"BUTTON", L"Borderless",
            BS_OWNERDRAW | WS_TABSTOP, 200, 335, 160, 38, ID_MODE_BORDERLESS, state->body_font);
        state->modes[2] = page_control(state, window, 0, L"BUTTON", L"Fullscreen",
            BS_OWNERDRAW | WS_TABSTOP, 368, 335, 160, 38, ID_MODE_FULLSCREEN, state->body_font);
        page_control(state, window, 0, L"STATIC", L"Aspect ratio", 0,
                     32, 379, 496, 19, 1106, state->small_font);
        state->aspects[0] = page_control(state, window, 0, L"BUTTON", L"4:3",
            BS_OWNERDRAW | WS_TABSTOP, 32, 400, 118, 38, ID_ASPECT_4_3, state->body_font);
        state->aspects[1] = page_control(state, window, 0, L"BUTTON", L"16:9",
            BS_OWNERDRAW | WS_TABSTOP, 158, 400, 118, 38, ID_ASPECT_16_9, state->body_font);
        state->aspects[2] = page_control(state, window, 0, L"BUTTON", L"21:9",
            BS_OWNERDRAW | WS_TABSTOP, 284, 400, 118, 38, ID_ASPECT_21_9, state->body_font);
        state->aspects[3] = page_control(state, window, 0, L"BUTTON", L"32:9",
            BS_OWNERDRAW | WS_TABSTOP, 410, 400, 118, 38, ID_ASPECT_32_9, state->body_font);
        page_control(state, window, 0, L"STATIC", L"Windowed size", 0,
                     32, 444, 496, 19, 1107, state->small_font);
        state->sizes[0] = page_control(state, window, 0, L"BUTTON", L"480p",
            BS_OWNERDRAW | WS_TABSTOP, 32, 466, 160, 40, ID_SIZE_480, state->body_font);
        state->sizes[1] = page_control(state, window, 0, L"BUTTON", L"720p",
            BS_OWNERDRAW | WS_TABSTOP, 200, 466, 160, 40, ID_SIZE_720, state->body_font);
        state->sizes[2] = page_control(state, window, 0, L"BUTTON", L"1080p",
            BS_OWNERDRAW | WS_TABSTOP, 368, 466, 160, 40, ID_SIZE_1080, state->body_font);
        refresh_size_controls(state);
        page_control(state, window, 0, L"STATIC", L"Dimmed sizes won't fit. Borderless uses the desktop resolution.", 0,
                     32, 515, 496, 21, 1108, state->small_font);

        page_control(state, window, 1, L"STATIC", L"Enhancements", 0,
                     32, 169, 496, 27, 1104, state->heading_font);
        state->options[0] = page_control(state, window, 1, L"BUTTON", L"Sprint",
            BS_OWNERDRAW | WS_TABSTOP, 32, 206, 242, 38, ID_SPRINT, state->body_font);
        state->options[1] = page_control(state, window, 1, L"BUTTON", L"Optimized Rendering",
            BS_OWNERDRAW | WS_TABSTOP, 286, 206, 242, 38, ID_OPTIMIZED, state->body_font);
        state->options[2] = page_control(state, window, 1, L"BUTTON", L"Enhanced world detail",
            BS_OWNERDRAW | WS_TABSTOP, 32, 252, 242, 38, ID_WORLD_DETAIL, state->body_font);
        state->options[3] = page_control(state, window, 1, L"BUTTON", L"Show FPS",
            BS_OWNERDRAW | WS_TABSTOP, 286, 252, 242, 38, ID_SHOW_FPS, state->body_font);
        page_control(state, window, 1, L"STATIC", L"Startup", 0,
                     32, 326, 496, 27, 1109, state->heading_font);
        state->show = page_control(state, window, 1, L"BUTTON", L"Show this launcher when Sightline starts",
            BS_OWNERDRAW | WS_TABSTOP, 32, 360, 496, 40, ID_SHOW_LAUNCHER, state->body_font);
#ifndef SL_PORTABLE
        state->updates = page_control(state, window, 1, L"BUTTON", L"Check for updates on start",
            BS_OWNERDRAW | WS_TABSTOP, 32, 408, 358, 40, ID_CHECK_UPDATES, state->body_font);
        page_control(state, window, 1, L"BUTTON", L"Check now",
            BS_OWNERDRAW | WS_TABSTOP, 400, 408, 128, 40, ID_UPDATE_NOW, state->body_font);
#else
        page_control(state, window, 1, L"STATIC", L"This portable copy keeps its settings and saves beside the game.", 0,
                     32, 411, 496, 21, 1111, state->small_font);
#endif
        page_control(state, window, 1, L"STATIC", L"Changes here apply when you next start the game.", 0,
                     32, 462, 496, 21, 1110, state->small_font);
        launcher_control(window, L"BUTTON", L"Cancel", BS_OWNERDRAW | WS_TABSTOP,
                         334, 568, 92, 40, ID_CANCEL, state->body_font);
        state->play = launcher_control(window, L"BUTTON", L"Play", BS_OWNERDRAW | WS_TABSTOP,
                                       436, 568, 92, 40, ID_PLAY, state->body_font);
        SetFocus(state->play);
        return 0;
    }
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT && state) {
        PAINTSTRUCT paint;
        HDC dc = BeginPaint(window, &paint);
        RECT bounds;
        HPEN pen;
        HGDIOBJ old_pen;
        GetClientRect(window, &bounds);
        FillRect(dc, &bounds, state->background);
        if (state->banner) {
            GpGraphics *graphics = NULL;
            if (GdipCreateFromHDC(dc, &graphics) == Ok) {
                GdipDrawImageRectI(graphics, state->banner, 52, 47, 456, 54);
                GdipDeleteGraphics(graphics);
            }
        } else {
            DrawIconEx(dc, 250, 38, LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1)),
                       60, 60, 0, NULL, DI_NORMAL);
        }
        pen = CreatePen(PS_SOLID, 1, RGB(65, 57, 32));
        old_pen = SelectObject(dc, pen);
        MoveToEx(dc, 32, 550, NULL);
        LineTo(dc, 528, 550);
        SelectObject(dc, old_pen);
        DeleteObject(pen);
        EndPaint(window, &paint);
        return 0;
    }
    if (message == WM_CTLCOLORSTATIC && state) {
        HDC dc = (HDC)wparam;
        int id = GetDlgCtrlID((HWND)lparam);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, id == 1101 || id == 1103 || id == 1104 || id == 1109 ?
                         RGB(255, 216, 28) : RGB(175, 178, 190));
        return (LRESULT)state->background;
    }
    if (message == WM_DRAWITEM && state) {
        const DRAWITEMSTRUCT *item = (const DRAWITEMSTRUCT *)lparam;
        if (item->CtlType == ODT_BUTTON) {
            draw_launcher_button(item, state);
            return TRUE;
        }
    }
    if (message == WM_COMMAND && state) {
        int id = LOWORD(wparam);
        if (id == ID_NAV_PLAY || id == ID_NAV_OPTIONS) {
            select_page(state, id == ID_NAV_PLAY ? 0 : 1);
            return 0;
        }
        if (id == ID_SIZE_480 || id == ID_SIZE_720 || id == ID_SIZE_1080) {
            if (state->window_mode != 0) return 0;
            state->selected_height = id == ID_SIZE_480 ? 480 : id == ID_SIZE_1080 ? 1080 : 720;
            state->window_height = state->selected_height;
            state->window_width = window_width_for_aspect(state->window_height, state->aspect);
            for (int i = 0; i < 3; i++) InvalidateRect(state->sizes[i], NULL, TRUE);
            return 0;
        }
        if (id >= ID_MODE_WINDOWED && id <= ID_MODE_FULLSCREEN) {
            state->window_mode = id - ID_MODE_WINDOWED;
            for (int i = 0; i < 3; i++) InvalidateRect(state->modes[i], NULL, TRUE);
            refresh_size_controls(state);
            return 0;
        }
        if (id >= ID_ASPECT_4_3 && id <= ID_ASPECT_32_9) {
            state->aspect = id == ID_ASPECT_21_9 ? 3 :
                            id == ID_ASPECT_32_9 ? 2 : id - ID_ASPECT_4_3;
            if (state->window_width && state->window_height)
                state->window_width = window_width_for_aspect(state->window_height, state->aspect);
            for (int i = 0; i < 4; i++) InvalidateRect(state->aspects[i], NULL, TRUE);
            refresh_size_controls(state);
            return 0;
        }
        if (id >= ID_PRESENT_ORIGINAL && id <= ID_PRESENT_XBLA) {
            int choice = id - ID_PRESENT_ORIGINAL;
            if (state->available[choice]) state->presentation = choice;
            for (int i = 0; i < 3; i++) InvalidateRect(state->presentations[i], NULL, TRUE);
            return 0;
        }
        if (id >= ID_SPRINT && id <= ID_SHOW_FPS) {
            int *option = id == ID_SPRINT ? &state->sprint :
                          id == ID_OPTIMIZED ? &state->optimized :
                          id == ID_WORLD_DETAIL ? &state->world_detail : &state->show_fps;
            *option = !*option;
            InvalidateRect(state->options[id - ID_SPRINT], NULL, TRUE);
            return 0;
        }
        if (id == ID_SHOW_LAUNCHER) {
            state->show_launcher = !state->show_launcher;
            InvalidateRect(state->show, NULL, TRUE);
            return 0;
        }
#ifndef SL_PORTABLE
        if (id == ID_CHECK_UPDATES) {
            state->check_updates = !state->check_updates;
            InvalidateRect(state->updates, NULL, TRUE);
            return 0;
        }
        if (id == ID_UPDATE_NOW) {
            ShowWindow(window, SW_HIDE);
            if (run_update_check(0) == 10) {
                DestroyWindow(window);
                return 0;
            }
            ShowWindow(window, SW_SHOWNORMAL);
            SetForegroundWindow(window);
            return 0;
        }
#endif
        if (id == ID_PLAY) {
            if (state->window_mode == 0 && state->selected_height > 0 &&
                !windowed_size_fits(state, state->selected_height)) {
                select_page(state, 0);
                show_info(L"That window size does not fit this aspect ratio on your display. Choose a smaller size or use Borderless or Fullscreen.");
                return 0;
            }
            if (!save_game_options(state)) {
                error(L"Sightline could not save the game options. Check your Windows user profile and try again.");
                return 0;
            }
            if ((state->selected_height > 0 &&
                 !save_preference(L"WindowHeight", (DWORD)state->selected_height)) ||
                !save_preference(L"ShowLauncher", (DWORD)state->show_launcher)
#ifndef SL_PORTABLE
                || !save_preference(L"CheckUpdates", (DWORD)state->check_updates)
#endif
                ) {
                error(L"Sightline could not save the launcher options. Check your Windows user profile and try again.");
                return 0;
            }
            state->result = 1;
            /* Keep the launcher foreground until the child has been created.
             * Windows then permits the child to claim focus at window show. */
            PostQuitMessage(0);
            return 0;
        }
        if (id == ID_CANCEL) { DestroyWindow(window); return 0; }
    }
    if (message == WM_CLOSE) { DestroyWindow(window); return 0; }
    if (message == WM_DESTROY) {
        if (state) {
            state->window = NULL;
            if (state->banner) GdipDisposeImage(state->banner);
            if (state->banner_stream) state->banner_stream->lpVtbl->Release(state->banner_stream);
            if (state->gdiplus_token) GdiplusShutdown(state->gdiplus_token);
            if (state->heading_font) DeleteObject(state->heading_font);
            if (state->body_font) DeleteObject(state->body_font);
            if (state->small_font) DeleteObject(state->small_font);
            if (state->background) DeleteObject(state->background);
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

static int show_launcher(struct launcher_state *state)
{
    WNDCLASSW cls;
    HWND window;
    MSG message;
    RECT size = {0, 0, 560, 622};
    int x, y, width, height;
    ZeroMemory(&cls, sizeof cls);
    cls.lpfnWndProc = launcher_proc;
    cls.hInstance = GetModuleHandleW(NULL);
    cls.hIcon = LoadIconW(cls.hInstance, MAKEINTRESOURCEW(1));
    cls.hCursor = LoadCursorW(NULL, IDC_ARROW);
    cls.hbrBackground = NULL;
    cls.lpszClassName = L"SightlineLauncher";
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return 0;
    AdjustWindowRectEx(&size, WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE, WS_EX_CONTROLPARENT);
    width = size.right - size.left;
    height = size.bottom - size.top;
    x = (GetSystemMetrics(SM_CXSCREEN) - width) / 2;
    y = (GetSystemMetrics(SM_CYSCREEN) - height) / 2;
    window = CreateWindowExW(WS_EX_CONTROLPARENT, cls.lpszClassName, L"Sightline Launcher",
                             WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                             x, y, width, height, NULL, NULL, cls.hInstance, state);
    if (!window) return 0;
    state->window = window;
    ShowWindow(window, SW_SHOWNORMAL);
    UpdateWindow(window);
    while (GetMessageW(&message, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    return state->result;
}

#if !defined(SL_PREVIEW_ISOLATED) && !defined(SL_PORTABLE)
static int read_legacy_rom(const wchar_t *data_dir, wchar_t *path, size_t cap)
{
    wchar_t file[PATH_CAP];
    char text[PATH_CAP];
    HANDLE h;
    DWORD got = 0;
    size_t i;
    if (!join(file, PATH_CAP, data_dir, L"rom-path.txt")) return 0;
    h = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    if (!ReadFile(h, text, sizeof text - 1, &got, NULL)) got = 0;
    CloseHandle(h);
    if (!got || got == sizeof text - 1) return 0;
    text[got] = '\0';
    for (i = 0; i < got; i++) {
        if (text[i] == '\r' || text[i] == '\n') { text[i] = '\0'; break; }
    }
    return MultiByteToWideChar(CP_ACP, 0, text, -1, path, (int)cap) > 0;
}
#endif

static enum rom_result check_rom(const wchar_t *path)
{
    HANDLE file;
    LARGE_INTEGER size;
    HCRYPTPROV provider = 0;
    HCRYPTHASH hash = 0;
    BYTE block[65536], digest[20];
    DWORD got, digest_bytes = sizeof digest;
    enum rom_result result = ROM_READ_ERROR;

    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                       FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        DWORD reason = GetLastError();
        return reason == ERROR_FILE_NOT_FOUND || reason == ERROR_PATH_NOT_FOUND
                   ? ROM_MISSING : ROM_READ_ERROR;
    }
    if (!GetFileSizeEx(file, &size)) goto done;
    if (size.QuadPart != ROM_SIZE) { result = ROM_SIZE_WRONG; goto done; }
    if (!CryptAcquireContextW(&provider, NULL, NULL, PROV_RSA_AES,
                              CRYPT_VERIFYCONTEXT)) goto done;
    if (!CryptCreateHash(provider, CALG_SHA1, 0, 0, &hash)) goto done;
    for (;;) {
        if (!ReadFile(file, block, sizeof block, &got, NULL)) goto done;
        if (!got) break;
        if (!CryptHashData(hash, block, got, 0)) goto done;
    }
    if (!CryptGetHashParam(hash, HP_HASHVAL, digest, &digest_bytes, 0) ||
        digest_bytes != sizeof digest) goto done;
    result = memcmp(digest, rom_sha1, sizeof digest) == 0 ? ROM_OK : ROM_HASH_WRONG;
done:
    if (hash) CryptDestroyHash(hash);
    if (provider) CryptReleaseContext(provider, 0);
    CloseHandle(file);
    return result;
}

static int choose_rom(wchar_t *path, DWORD cap)
{
    OPENFILENAMEW dialog;
    ZeroMemory(&dialog, sizeof dialog);
    path[0] = L'\0';
    dialog.lStructSize = sizeof dialog;
    dialog.lpstrTitle = L"Choose your GoldenEye 007 (USA) game file";
    dialog.lpstrFilter = L"GoldenEye 007 game file (*.z64)\0*.z64\0\0";
    dialog.nFilterIndex = 1;
    dialog.lpstrFile = path;
    dialog.nMaxFile = cap;
    dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&dialog)) return 1;
    if (CommDlgExtendedError()) error(L"Windows could not open the file picker.");
    return 0;
}

static void explain_rom(enum rom_result result)
{
    switch (result) {
    case ROM_MISSING: show_info(L"The selected game file has moved or is missing. Choose it again."); break;
    case ROM_SIZE_WRONG: show_info(L"That file is not the right size for GoldenEye 007 (USA). Choose an uncompressed game file."); break;
    case ROM_HASH_WRONG: show_info(L"That file is not the compatible GoldenEye 007 (USA) game file. Sightline has not changed it. Choose another file."); break;
    case ROM_READ_ERROR: error(L"Sightline could not read that game file. Check its permissions or choose another file."); break;
    default: break;
    }
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR command, int show)
{
    wchar_t dir[PATH_CAP], data_dir[PATH_CAP], game[PATH_CAP], save[PATH_CAP];
    wchar_t path[PATH_CAP], command_line[PATH_CAP];
    STARTUPINFOW start;
    PROCESS_INFORMATION process;
    int argc = 0, force_pick = 0, force_settings = 0, have_path = 0;
    struct launcher_state launcher = {0};
    wchar_t **argv;
    enum rom_result status;
    DWORD n;
    (void)instance; (void)previous; (void)command; (void)show;

    argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return 2;
    if (argc == 3 && wcscmp(argv[1], L"--verify-rom") == 0) {
        status = check_rom(argv[2]);
        LocalFree(argv);
        return status == ROM_OK ? 0 : (int)status + 10;
    }
    if (argc == 2 && wcscmp(argv[1], L"--change-rom") == 0) force_pick = 1;
    else if (argc == 2 && wcscmp(argv[1], L"--settings") == 0) force_settings = 1;
    else if (argc != 1) {
        LocalFree(argv);
        error(L"Sightline does not recognize that launch option.");
        return 2;
    }
    LocalFree(argv);
    if (!app_dir(dir, PATH_CAP) || !player_dir(data_dir, PATH_CAP) ||
        !join(game, PATH_CAP, dir, L"sightline-game.exe") ||
        !join(save, PATH_CAP, data_dir, L"eeprom.bin")) {
        error(L"Sightline could not find its install folder or your Windows game data folder.");
        return 2;
    }
    if (GetFileAttributesW(game) == INVALID_FILE_ATTRIBUTES) {
        error(L"Sightline's game executable is missing. Repair or reinstall Sightline.");
        return 2;
    }

    path[0] = L'\0';
    if (!force_pick) {
        n = GetEnvironmentVariableW(L"SL_ROM", path, PATH_CAP);
        have_path = n > 0 && n < PATH_CAP;
        if (!have_path) have_path = read_saved_rom(path, PATH_CAP);
#if !defined(SL_PREVIEW_ISOLATED) && !defined(SL_PORTABLE)
        if (!have_path) have_path = read_legacy_rom(data_dir, path, PATH_CAP);
#endif
    }
    if (have_path) {
        status = check_rom(path);
        if (status != ROM_OK) { explain_rom(status); have_path = 0; }
    } else if (!force_pick) {
        show_info(L"Sightline needs your own GoldenEye 007 (USA) game file. Choose it where it already lives; Sightline will not move or copy it.");
    }
    while (!have_path) {
        if (!choose_rom(path, PATH_CAP)) return 0;
        status = check_rom(path);
        if (status == ROM_OK) have_path = 1;
        else explain_rom(status);
    }
    if (!save_rom(path)) {
        error(L"Sightline could not remember your game file location. Check your Windows user profile and try again.");
        return 2;
    }
    if (force_pick) {
        show_info(L"Game file location saved. Start Sightline normally to play.");
        return 0;
    }
    launcher.selected_height = (int)read_preference(L"WindowHeight", 720);
    if (launcher.selected_height != 480 && launcher.selected_height != 720 &&
        launcher.selected_height != 1080) launcher.selected_height = 720;
    wcscpy(launcher.data_dir, data_dir);
    detect_presentations(&launcher);
    if (!load_game_options(&launcher)) {
        error(L"Sightline could not read your saved game options. Check the settings file in your Windows game data folder.");
        return 2;
    }
#ifndef SL_PORTABLE
    if (read_preference(L"CheckUpdates", 0) && run_update_check(1) == 10)
        return 0;
#endif
    if ((force_settings || read_preference(L"ShowLauncher", 1)) &&
        !show_launcher(&launcher)) return 0;
    {
        wchar_t window_size[32];
        int h = launcher.selected_height ? launcher.selected_height : 720;
        int w = window_width_for_aspect(h, launcher.aspect);
        int screen_w = GetSystemMetrics(SM_CXSCREEN);
        int screen_h = GetSystemMetrics(SM_CYSCREEN);
        /* The game falls back to this size if a stored windowed resolution
         * is unavailable. Keep that fallback on the visible desktop even
         * when a very wide aspect is selected on a narrower monitor. */
        if (screen_w > 0 && w > screen_w) w = screen_w;
        if (screen_h > 0 && h > screen_h) h = screen_h;
        swprintf(window_size, 32, L"%dx%d", w, h);
        if (!SetEnvironmentVariableW(L"SL_WINDOW_SIZE", window_size)) {
            error(L"Sightline could not prepare its window size.");
            if (launcher.window) DestroyWindow(launcher.window);
            return 2;
        }
    }
    if (!SetEnvironmentVariableW(L"SL_ROM", path) ||
        !SetEnvironmentVariableW(L"SL_WINDOW", L"1") ||
        !SetEnvironmentVariableW(L"SL_EEPROM_RW", save) ||
        !SetEnvironmentVariableW(L"SL_RUN", L"0")) {
        error(L"Sightline could not prepare its launch settings.");
        if (launcher.window) DestroyWindow(launcher.window);
        return 2;
    }
#if defined(SL_PREVIEW_ISOLATED) || defined(SL_PORTABLE)
    if (!join(command_line, PATH_CAP, data_dir, L"config.ini") ||
        !SetEnvironmentVariableW(L"SL_CONFIG", command_line) ||
        !join(command_line, PATH_CAP, data_dir, L"assets\\texpacks") ||
        !SetEnvironmentVariableW(L"SL_TEXPACK_ROOT", command_line) ||
        !join(command_line, PATH_CAP, data_dir, L"assets\\worldassets") ||
        !SetEnvironmentVariableW(L"SL_WORLDASSET_ROOT", command_line)) {
        error(L"Sightline could not prepare its player data folder.");
        if (launcher.window) DestroyWindow(launcher.window);
        return 2;
    }
#endif
    {
        int written = swprintf(command_line, PATH_CAP, L"\"%ls\"", game);
        if (written < 0 || written >= PATH_CAP) {
            if (launcher.window) DestroyWindow(launcher.window);
            return 2;
        }
    }
    ZeroMemory(&start, sizeof start);
    ZeroMemory(&process, sizeof process);
    start.cb = sizeof start;
    if (!CreateProcessW(game, command_line, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                        NULL, dir, &start, &process)) {
        error(L"Sightline could not start the game. Repair or reinstall Sightline.");
        if (launcher.window) DestroyWindow(launcher.window);
        return 2;
    }
    /* A Play click is a request to switch to the game. Let the child claim
     * foreground focus when SDL creates its window; Windows may still refuse
     * this if another application has received input in the meantime. */
    (void) AllowSetForegroundWindow(process.dwProcessId);
    if (launcher.window) DestroyWindow(launcher.window);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return 0;
}
