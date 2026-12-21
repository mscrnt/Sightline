/* Windows player entry point for the planned installer.
 *
 * The installed shortcut targets Sightline.exe (this GUI program). The game
 * binary is installed beside it as sightline-game.exe. Nothing copies or
 * modifies the player's ROM. The selected path lives in HKCU and an existing
 * v0.4.x rom-path.txt is read once as a migration source.
 *
 * SETTINGS. The pages edit the game's own config.ini - the file the game's
 * Options menu and watch pages write - through launcher_store.c, which runs
 * the game's settings table, parser, binding registry, window size lists and
 * field-of-view conversion (src/platform). The launcher states no range, no
 * default and no binding rule of its own, writes only the rows the player
 * changed here, and refuses to write while the game is running or when the
 * file changed after the launcher read it (launcher_store.h).
 *
 * SAVE FILES. The cartridge's own options (music and effects volume,
 * auto-aim, sight and ammo on-screen, look ahead, screen size and ratio) are
 * not config rows: they are kept in each of the game's four save files and
 * applied when a file is selected (src/game/file2.c
 * fileLoadSettingsForFolder). The Save Files page edits them in the save
 * itself through launcher_save.c, which states what it changes and what it
 * refuses.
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
#include <wintrust.h>
#include <softpub.h>
#include <tlhelp32.h>
#include <gdiplus.h>
#include <objidl.h>
#include <wchar.h>
#include <wctype.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <SDL2/SDL.h>

#include "launcher_store.h"
#include "launcher_save.h"
#include "../../../src/platform/sl_settings.h"
#include "../../../src/platform/sl_action.h"
#include "../../../src/platform/sl_bindings.h"
#include "../../../src/platform/sl_bindings_editor.h"
#include "../../../src/platform/sl_window.h"
#include "../../../src/platform/sl_display.h"
#include "../../../src/platform/sl_input.h"

#define PATH_CAP 32768
#define ROM_SIZE 12582912LL

#if defined(SL_TEST_IDENTITY)
/* A disposable installed-preview test identity (build-launcher.ps1
 * -TestIdentity <8 hex>): its own player data folder and registry key, so
 * an installed test copy shares nothing with the release or the preview. It
 * exists only on top of the isolated preview build and never in a portable
 * one; the build scripts refuse it for a release. */
#if !defined(SL_PREVIEW_ISOLATED) || defined(SL_PORTABLE)
#error SL_TEST_IDENTITY is only for the isolated installed preview build
#endif
#define SL_TEST_ID_WIDE2(x) L ## #x
#define SL_TEST_ID_WIDE(x) SL_TEST_ID_WIDE2(x)
#define SL_PLAYER_DATA_NAME L"sightline-test-" SL_TEST_ID_WIDE(SL_TEST_IDENTITY)
#define SL_REG_PATH L"Software\\SightlineTest-" SL_TEST_ID_WIDE(SL_TEST_IDENTITY)
#elif defined(SL_PREVIEW_ISOLATED)
#define SL_PLAYER_DATA_NAME L"sightline-preview"
#define SL_REG_PATH L"Software\\SightlinePreview"
#else
#define SL_PLAYER_DATA_NAME L"sightline"
#define SL_REG_PATH L"Software\\Sightline"
#endif

#define SL_GAME_IMAGE L"sightline-game.exe"
#define LAUNCHER_RUNNING_NOTE L"Sightline is running. Close it before saving settings here."
#define LAUNCHER_SAVED_NOTE L"Saved. The game uses these settings the next time it starts."

static const BYTE rom_sha1[20] = {
    0xab, 0xe0, 0x1e, 0x4a, 0xeb, 0x03, 0x3b, 0x6c, 0x08, 0x36,
    0x81, 0x9f, 0x54, 0x9c, 0x79, 0x1b, 0x26, 0xcf, 0xde, 0x83
};

enum rom_result { ROM_OK, ROM_MISSING, ROM_SIZE_WRONG, ROM_HASH_WRONG, ROM_READ_ERROR };

/* Every message box goes through this pointer (the isolated test replaces
 * it to read what would have been said). */
static int (WINAPI *launcher_message_box)(HWND, LPCWSTR, LPCWSTR, UINT) = MessageBoxW;

/* The public releases page, the one place every build can send a player for
 * a new version. Opened through this pointer so the isolated test records the
 * request instead of starting a browser. */
#define SL_RELEASES_URL L"https://github.com/mscrnt/Sightline/releases"
static HINSTANCE (WINAPI *launcher_open_url)(HWND, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, INT) = ShellExecuteW;

static void show_info(const wchar_t *message)
{
    launcher_message_box(NULL, message, L"Sightline", MB_OK | MB_ICONINFORMATION);
}

static void error(const wchar_t *message)
{
    launcher_message_box(NULL, message, L"Sightline", MB_OK | MB_ICONERROR);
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

/* Where this build keeps the player's data, without creating it: beside the
 * program for a portable copy, else the per-user local application data
 * folder - the root the game itself resolves (src/platform/sl_settings.c). */
static int player_dir_path(wchar_t *dir, size_t cap)
{
#ifdef SL_PORTABLE
    wchar_t base[PATH_CAP];
    return app_dir(base, PATH_CAP) && join(dir, cap, base, L"player-data");
#else
    wchar_t local[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE,
                                NULL, SHGFP_TYPE_CURRENT, local))) return 0;
    return join(dir, cap, local, SL_PLAYER_DATA_NAME);
#endif
}

static int player_dir(wchar_t *dir, size_t cap)
{
    if (!player_dir_path(dir, cap)) return 0;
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

/* The game's flat config, in the player data folder - the file the game
 * reads in every variant (named by SL_CONFIG for the preview and portable
 * copies, the game's own default path for the installed release). */
static int config_path(const wchar_t *data_dir, wchar_t *path)
{
    return join(path, PATH_CAP, data_dir, L"config.ini");
}

#if defined(SL_PREVIEW_ISOLATED) || defined(SL_PORTABLE)
/* The longest SL_ASSET_OVERRIDE_DIR the game accepts, in bytes of the narrow
 * environment it reads with getenv, without the terminator: its buffer is
 * g_aov_dir[512] and it takes a value only when strlen + 1 < 512
 * (src/native/sl_asset_override.c, sl_asset_override_dir). A longer value is
 * IGNORED there and the game falls back to %LOCALAPPDATA%\sightline\assets,
 * the installed release's folder. */
#define SL_GAME_ASSET_DIR_MAX 510

/* The model-override folder (candidate 0 of the game's .slmodel ladder, and
 * the fallback root of its texture and world-asset packs). Without this the
 * game's default is %LOCALAPPDATA%\sightline\assets, so an isolated preview,
 * test or portable copy would read the installed release's model overrides.
 *
 * A non-empty SL_ASSET_OVERRIDE_DIR the launcher inherited is kept: it is the
 * game's documented first rung (gltf_import.py and the packaging and
 * profiling tools set it), and the installed release passes it through
 * unchanged as well. An unset or empty one becomes <data>\assets.
 *
 * Either way the value must survive the game's own limit, or the game would
 * silently use the installed release's folder instead; such a launch is
 * refused rather than started. */
static int prepare_asset_override_dir(const wchar_t *data_dir)
{
    wchar_t path[PATH_CAP];
    int bytes;
    DWORD n;

    SetLastError(ERROR_SUCCESS);
    n = GetEnvironmentVariableW(L"SL_ASSET_OVERRIDE_DIR", path, PATH_CAP);
    if (n >= PATH_CAP) return 0;
    if (n == 0) {
        if (GetLastError() != ERROR_SUCCESS &&
            GetLastError() != ERROR_ENVVAR_NOT_FOUND) return 0;
        if (!join(path, PATH_CAP, data_dir, L"assets") ||
            !SetEnvironmentVariableW(L"SL_ASSET_OVERRIDE_DIR", path)) return 0;
    }
    bytes = WideCharToMultiByte(CP_ACP, 0, path, -1, NULL, 0, NULL, NULL);
    return bytes > 1 && bytes - 1 <= SL_GAME_ASSET_DIR_MAX;
}
#endif

/* The environment that points a preview or portable game at the same player
 * data folder the launcher edits. The installed release needs none: its data
 * folder is the game's default. */
static int prepare_player_environment(const wchar_t *data_dir)
{
#if defined(SL_PREVIEW_ISOLATED) || defined(SL_PORTABLE)
    wchar_t path[PATH_CAP];
    return config_path(data_dir, path) &&
           SetEnvironmentVariableW(L"SL_CONFIG", path) &&
           join(path, PATH_CAP, data_dir, L"assets\\texpacks") &&
           SetEnvironmentVariableW(L"SL_TEXPACK_ROOT", path) &&
           join(path, PATH_CAP, data_dir, L"assets\\worldassets") &&
           SetEnvironmentVariableW(L"SL_WORLDASSET_ROOT", path) &&
           prepare_asset_override_dir(data_dir);
#else
    (void)data_dir;
    return 1;
#endif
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

/* Is a Sightline game process running? Any process with the game's image
 * name counts, whichever copy it was started from: a running game holds its
 * own copy of the settings in memory and rewrites the whole file from it on
 * its next change, so a launcher write made meanwhile would not last. */
static int game_running(void)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W entry;
    int found = 0;
    if (snap == INVALID_HANDLE_VALUE) return 0;
    entry.dwSize = sizeof entry;
    if (Process32FirstW(snap, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, SL_GAME_IMAGE) == 0) { found = 1; break; }
        } while (Process32NextW(snap, &entry));
    }
    CloseHandle(snap);
    return found;
}

/* ------------------------------------------------------------------ pages -- */

/* RECORDING is its own page because the rows do not fit anywhere else: a
 * page holds TOP_Y..FOOT_LINE, and EXTRAS had 50 px left in the installed
 * build and 20 px in the portable one (ROW_PITCH is 42), measured by the
 * layout checks in optionstest.c. */
enum { PG_PLAY, PG_DISPLAY, PG_CONTROLS, PG_BINDINGS, PG_GAMEPLAY, PG_GRAPHICS,
       PG_SAVES, PG_RECORDING, PG_EXTRAS, PG_UPDATES, PG_COUNT };

static const wchar_t *const g_page_names[PG_COUNT] = {
    L"PLAY", L"DISPLAY", L"CONTROLS", L"BINDINGS", L"GAMEPLAY", L"GRAPHICS",
    L"SAVE FILES", L"RECORDING", L"EXTRAS", L"UPDATES"
};

/* RK_HALF: a toggle in half a row; two in a row share one line. */
enum row_kind { RK_HEAD, RK_NOTE, RK_TOGGLE, RK_CHOICE, RK_STEP, RK_BUTTON, RK_HALF };
#define IS_TOGGLE(d) ((d)->kind == RK_TOGGLE || (d)->kind == RK_HALF)

/* Rows whose value is not one config row taken as is. SP_SAVE_* are the
 * cartridge options of one game save file (launcher_save.h). SP_UPDATE_METHOD
 * and SP_UPDATE_STATUS are notes whose text the launcher sets. */
enum {
    SP_NONE = -1,
    SP_PRESENTATION = -100, SP_WINDOW_MODE, SP_RESOLUTION, SP_ASPECT, SP_FOV,
    SP_RENDER_FPS, SP_STICK, SP_SHOW_LAUNCHER, SP_CHECK_UPDATES, SP_RECORD,
    SP_CHEATS, SP_ALL_LEVELS, SP_CRASH, SP_CHECK_NOW, SP_RELEASES, SP_UPDATE_METHOD, SP_UPDATE_STATUS,
    SP_SAVE_FILE, SP_SAVE_STATUS, SP_SAVE_MUSIC, SP_SAVE_EFFECTS, SP_SAVE_AUTOAIM,
    SP_SAVE_SIGHT, SP_SAVE_AMMO, SP_SAVE_LOOKAHEAD, SP_SAVE_SCREEN, SP_SAVE_RATIO,
    SP_PRESET, SP_PRESET_STATUS,
    /* Sharing a recording. Added after the save range on purpose: IS_SAVE_ROW
     * is a range test over SP_SAVE_FILE..SP_SAVE_RATIO. */
    SP_SHARE_PICK, SP_SHARE_NOW, SP_SHARE_OPEN, SP_SHARE_STATUS
};
#define IS_SAVE_ROW(s) ((s) >= SP_SAVE_FILE && (s) <= SP_SAVE_RATIO)

enum { V_ALL, V_INSTALLED, V_PORTABLE };

/* SHARING A RECORDING.
 *
 * A run folder is private evidence: its `env` sidecar carries every SL_
 * variable the launch had, and its `log` carries the game's whole standard
 * error, which names the folders it read. So the launcher never offers the
 * folder - it runs tools\export-run.ps1, which writes a separate ZIP with the
 * paths, account names and non-allowlisted variables taken out, refuses
 * cartridge and asset content, and refuses outright if anything it must
 * remove survives. That archive is DIAGNOSTIC ONLY: the save and the engine
 * state stream are never in it, so it cannot replay the session.
 *
 * Nothing is uploaded. The player is shown where the file is and sends it
 * themselves, or does not.
 */
#define SHARE_MAX 24
enum { SHR_NONE, SHR_OK, SHR_ACTIVE, SHR_NOTRUN, SHR_REFUSED, SHR_ERROR,
       SHR_MISSING, SHR_START_FAILED, SHR_TIMEOUT };

struct row_def {
    unsigned char page, kind, variant;
    short setting;              /* SL_SET_* or SP_* */
    short step;                 /* RK_STEP over a plain row */
    const wchar_t *label;
    const wchar_t *names[4];    /* RK_CHOICE over a plain row: value i = names[i] */
};

static const struct row_def g_rows[] = {
    { PG_PLAY, RK_HEAD, V_ALL, SP_NONE, 0, L"Starting presentation", {0} },
    { PG_PLAY, RK_CHOICE, V_ALL, SP_PRESENTATION, 0, L"Presentation",
      { L"Original", L"Community HD", L"XBLA" } },
    { PG_PLAY, RK_NOTE, V_ALL, SP_NONE, 0, L"Only artwork that has been prepared on this PC can be selected.", {0} },
    { PG_PLAY, RK_HEAD, V_ALL, SP_NONE, 0, L"Window", {0} },
    { PG_PLAY, RK_CHOICE, V_ALL, SP_WINDOW_MODE, 0, L"Window mode", {0} },
    { PG_PLAY, RK_STEP, V_ALL, SP_RESOLUTION, 0, L"Resolution", {0} },
    { PG_PLAY, RK_CHOICE, V_ALL, SP_ASPECT, 0, L"Aspect ratio", {0} },
    { PG_PLAY, RK_NOTE, V_ALL, SP_NONE, 0, L"Only sizes this display offers are listed. Borderless uses the desktop resolution.", {0} },
    { PG_PLAY, RK_HEAD, V_ALL, SP_NONE, 0, L"Settings", {0} },
    { PG_PLAY, RK_CHOICE, V_ALL, SP_PRESET, 0, L"Use Sightline Settings",
      { L"Low", L"Medium", L"High", L"Max" } },
    { PG_PLAY, RK_NOTE, V_ALL, SP_PRESET_STATUS, 0, L"", {0} },
    { PG_PLAY, RK_NOTE, V_ALL, SP_NONE, 0, L"A preset sets the frame cap and world detail, and turns on Sprint and the Weapon Wheel.", {0} },
    { PG_PLAY, RK_NOTE, V_ALL, SP_NONE, 0, L"Changes are kept when you press Play or Save. Cancel leaves them as they were.", {0} },
    { PG_PLAY, RK_NOTE, V_ALL, SP_NONE, 0, L"Volume, auto-aim and other original options are on the Save Files page.", {0} },

    { PG_DISPLAY, RK_HEAD, V_ALL, SP_NONE, 0, L"Picture", {0} },
    { PG_DISPLAY, RK_TOGGLE, V_ALL, SL_SET_VSYNC, 0, L"VSync", {0} },
    { PG_DISPLAY, RK_STEP, V_ALL, SP_RENDER_FPS, 0, L"Frame rate", {0} },
    { PG_DISPLAY, RK_TOGGLE, V_ALL, SL_SET_SHOW_FPS, 0, L"Show FPS", {0} },
    { PG_DISPLAY, RK_STEP, V_ALL, SP_FOV, 0, L"Field of view", {0} },

    { PG_CONTROLS, RK_HEAD, V_ALL, SP_NONE, 0, L"Mouse", {0} },
    { PG_CONTROLS, RK_TOGGLE, V_ALL, SL_SET_MOUSE_INVERT_Y, 0, L"Invert mouse Y", {0} },
    { PG_CONTROLS, RK_STEP, V_ALL, SL_SET_MOUSE_SENSITIVITY, SL_MOUSE_SENS_STEP, L"Mouse sensitivity", {0} },
    { PG_CONTROLS, RK_STEP, V_ALL, SL_SET_SCOPED_MOUSE_SENSITIVITY, SL_MOUSE_SENS_STEP, L"Scoped sensitivity", {0} },
    { PG_CONTROLS, RK_HEAD, V_ALL, SP_NONE, 0, L"Controller", {0} },
    { PG_CONTROLS, RK_CHOICE, V_ALL, SL_SET_LOOK_UPDOWN, 0, L"Look up/down", { L"Reverse", L"Upright" } },
    { PG_CONTROLS, RK_STEP, V_ALL, SP_STICK, 0, L"Stick layout", {0} },
    { PG_CONTROLS, RK_STEP, V_ALL, SL_SET_PAD_LOOK_SENSITIVITY, SL_PAD_LOOK_SENS_STEP, L"Look sensitivity", {0} },
    { PG_CONTROLS, RK_STEP, V_ALL, SL_SET_PAD_LOOK_DEADZONE, SL_PAD_DEADZONE_STEP, L"Look deadzone", {0} },
    { PG_CONTROLS, RK_STEP, V_ALL, SL_SET_PAD_MOVE_DEADZONE, SL_PAD_DEADZONE_STEP, L"Move deadzone", {0} },

    { PG_GAMEPLAY, RK_HEAD, V_ALL, SP_NONE, 0, L"Movement", {0} },
    { PG_GAMEPLAY, RK_TOGGLE, V_ALL, SL_SET_SPRINT_ENABLED, 0, L"Enable Sprint", {0} },
    { PG_GAMEPLAY, RK_CHOICE, V_ALL, SL_SET_SPRINT_MODE, 0, L"Sprint mode", { L"Hold", L"Toggle" } },
    { PG_GAMEPLAY, RK_CHOICE, V_ALL, SL_SET_CROUCH_MODE, 0, L"Crouch mode", { L"Hold", L"Toggle" } },
    { PG_GAMEPLAY, RK_HEAD, V_ALL, SP_NONE, 0, L"Aiming and weapons", {0} },
    { PG_GAMEPLAY, RK_CHOICE, V_ALL, SL_SET_AIM_CONTROL, 0, L"Aim control", { L"Hold", L"Toggle" } },
    { PG_GAMEPLAY, RK_TOGGLE, V_ALL, SL_SET_WEAPON_WHEEL, 0, L"Enable Weapon Wheel", {0} },
    { PG_GAMEPLAY, RK_CHOICE, V_ALL, SL_SET_WEAPON_WHEEL_MODE, 0, L"Wheel mode", { L"Hold", L"Toggle" } },
    { PG_GAMEPLAY, RK_NOTE, V_ALL, SP_NONE, 0, L"With the wheel on, the controller layouts open it from LB / L1.", {0} },

    { PG_GRAPHICS, RK_HEAD, V_ALL, SP_NONE, 0, L"Rendering", {0} },
    { PG_GRAPHICS, RK_CHOICE, V_ALL, SL_SET_WORLD_DETAIL, 0, L"World detail", { L"Original", L"Enhanced" } },
    { PG_GRAPHICS, RK_NOTE, V_ALL, SP_NONE, 0, L"Enhanced keeps distant props and characters drawn until the far fog.", {0} },
    { PG_GRAPHICS, RK_TOGGLE, V_ALL, SL_SET_OPTIMIZED_RENDERING, 0, L"Optimized rendering", {0} },
    { PG_GRAPHICS, RK_NOTE, V_ALL, SP_NONE, 0, L"Uses a different drawing path for the sky and background. If the picture looks wrong, turn it off.", {0} },

    /* VOLUME. Master is a Sightline setting (config.ini) and the two below it
     * are cartridge save fields, so they are edited through different files -
     * but a player looking for "the volume" looks in one place, which is why
     * the three sit together here, as they do on the watch's AUDIO page and
     * the front end's AUDIO tab. The note is what tells them apart. */
    { PG_SAVES, RK_HEAD, V_ALL, SP_NONE, 0, L"Volume", {0} },
    { PG_SAVES, RK_STEP, V_ALL, SL_SET_MASTER_VOLUME, SL_MASTER_VOLUME_STEP, L"Master volume", {0} },
    { PG_SAVES, RK_NOTE, V_ALL, SP_NONE, 0, L"Master applies to every save file. Music and Effects belong to the file chosen below.", {0} },

    { PG_SAVES, RK_HEAD, V_ALL, SP_NONE, 0, L"Original game options", {0} },
    { PG_SAVES, RK_NOTE, V_ALL, SP_NONE, 0, L"These are stored in each game save file, apart from Sightline's own settings.", {0} },
    { PG_SAVES, RK_CHOICE, V_ALL, SP_SAVE_FILE, 0, L"Save file", { L"File 1", L"File 2", L"File 3", L"File 4" } },
    { PG_SAVES, RK_NOTE, V_ALL, SP_SAVE_STATUS, 0, L"", {0} },
    { PG_SAVES, RK_STEP, V_ALL, SP_SAVE_MUSIC, 5, L"Music volume", {0} },
    { PG_SAVES, RK_STEP, V_ALL, SP_SAVE_EFFECTS, 5, L"Effects volume", {0} },
    { PG_SAVES, RK_HALF, V_ALL, SP_SAVE_AUTOAIM, 0, L"Auto-aim", {0} },
    { PG_SAVES, RK_HALF, V_ALL, SP_SAVE_SIGHT, 0, L"Sight on screen", {0} },
    { PG_SAVES, RK_HALF, V_ALL, SP_SAVE_AMMO, 0, L"Ammo on screen", {0} },
    { PG_SAVES, RK_HALF, V_ALL, SP_SAVE_LOOKAHEAD, 0, L"Look ahead", {0} },
    { PG_SAVES, RK_CHOICE, V_ALL, SP_SAVE_SCREEN, 0, L"Screen size", { L"Full", L"Wide", L"Cinema" } },
    { PG_SAVES, RK_CHOICE, V_ALL, SP_SAVE_RATIO, 0, L"Screen ratio", { L"Normal", L"16:9" } },

    { PG_RECORDING, RK_HEAD, V_ALL, SP_NONE, 0, L"Recording", {0} },
    { PG_RECORDING, RK_TOGGLE, V_ALL, SP_RECORD, 0, L"Record this playthrough", {0} },
    { PG_RECORDING, RK_NOTE, V_ALL, SP_NONE, 0, L"Keeps a local replay and crash log in your Sightline data folder.", {0} },
    /* Sharing. The archive is a diagnostic copy: the raw recording never
     * leaves this folder, and nothing is sent anywhere by the launcher. */
    { PG_RECORDING, RK_HEAD, V_ALL, SP_NONE, 0, L"Sharing", {0} },
    { PG_RECORDING, RK_STEP, V_ALL, SP_SHARE_PICK, 0, L"Which recording", {0} },
    { PG_RECORDING, RK_BUTTON, V_ALL, SP_SHARE_NOW, 0, L"Share recording...", {0} },
    { PG_RECORDING, RK_NOTE, V_ALL, SP_SHARE_STATUS, 0, L"", {0} },
    { PG_RECORDING, RK_NOTE, V_ALL, SP_NONE, 0, L"A shareable copy leaves out your save, your folder names and the sound capture.", {0} },
    { PG_RECORDING, RK_NOTE, V_ALL, SP_NONE, 0, L"Open it and read it before you send it. What it removes is a known list, not everything.", {0} },
    { PG_RECORDING, RK_BUTTON, V_ALL, SP_SHARE_OPEN, 0, L"Open shared copies", {0} },
    { PG_RECORDING, RK_NOTE, V_ALL, SP_NONE, 0, L"Nothing is sent anywhere. The recording itself stays on this PC, unchanged.", {0} },

    { PG_EXTRAS, RK_HEAD, V_ALL, SP_NONE, 0, L"Startup", {0} },
    { PG_EXTRAS, RK_TOGGLE, V_ALL, SP_SHOW_LAUNCHER, 0, L"Show this launcher when Sightline starts", {0} },
    { PG_EXTRAS, RK_NOTE, V_PORTABLE, SP_NONE, 0, L"This portable copy keeps its settings and saves beside the game.", {0} },
    { PG_EXTRAS, RK_HEAD, V_ALL, SP_NONE, 0, L"Cheats", {0} },
    { PG_EXTRAS, RK_TOGGLE, V_ALL, SP_CHEATS, 0, L"Make all cheats available", {0} },
    { PG_EXTRAS, RK_TOGGLE, V_ALL, SP_ALL_LEVELS, 0, L"Make all levels available", {0} },
    { PG_EXTRAS, RK_NOTE, V_ALL, SP_NONE, 0, L"All Levels starts on; other cheats stay off. Cheated missions do not save progress.", {0} },
    { PG_EXTRAS, RK_HEAD, V_ALL, SP_NONE, 0, L"Crash reports", {0} },
    { PG_EXTRAS, RK_BUTTON, V_ALL, SP_CRASH, 0, L"Open crash reports", {0} },
    { PG_EXTRAS, RK_NOTE, V_ALL, SP_NONE, 0, L"Sightline keeps crash reports on this PC. Share one only if you choose to.", {0} },

    /* An installed copy runs tools\update-sightline.ps1, which installs only
     * a release signed by the same publisher as this launcher; an unsigned
     * copy can neither check nor install (SP_UPDATE_METHOD says which). A
     * portable copy has no updater at all. */
    { PG_UPDATES, RK_HEAD, V_ALL, SP_NONE, 0, L"Updates", {0} },
    { PG_UPDATES, RK_NOTE, V_INSTALLED, SP_UPDATE_METHOD, 0, L"", {0} },
    { PG_UPDATES, RK_TOGGLE, V_INSTALLED, SP_CHECK_UPDATES, 0, L"Check for updates on start", {0} },
    { PG_UPDATES, RK_BUTTON, V_INSTALLED, SP_CHECK_NOW, 0, L"Check now", {0} },
    { PG_UPDATES, RK_NOTE, V_INSTALLED, SP_UPDATE_STATUS, 0, L"", {0} },
    { PG_UPDATES, RK_NOTE, V_PORTABLE, SP_NONE, 0, L"This portable copy does not check for updates or install them.", {0} },
    { PG_UPDATES, RK_NOTE, V_PORTABLE, SP_NONE, 0, L"New versions are published on the Sightline releases page.", {0} },
    { PG_UPDATES, RK_HEAD, V_ALL, SP_NONE, 0, L"Releases", {0} },
    { PG_UPDATES, RK_BUTTON, V_ALL, SP_RELEASES, 0, L"Open releases page", {0} },
    { PG_UPDATES, RK_NOTE, V_ALL, SP_NONE, 0, L"Opens github.com/mscrnt/Sightline/releases in your web browser.", {0} },
};
#define ROW_COUNT ((int)(sizeof g_rows / sizeof g_rows[0]))

static int row_in_build(const struct row_def *d)
{
#ifdef SL_PORTABLE
    return d->variant != V_INSTALLED;
#else
    return d->variant != V_PORTABLE;
#endif
}

/* ---------------------------------------------------------------- layout --
 * Logical units at 96 DPI; every coordinate passes through SC(). */
#define UI_W 960
#define UI_H 648
#define NAV_X 24
#define NAV_Y 80
#define NAV_W 176
#define NAV_H 40
#define NAV_PITCH 48
#define CX 224
#define CW 712
#define LABEL_W 230
#define CTRL_X (CX + 240)
#define CTRL_W (CW - 240)
#define TOP_Y 80
#define ROW_H 34
#define ROW_PITCH 42
#define HEAD_H 28
#define NOTE_H 22
#define STEP_BTN 40
#define SEG_GAP 8
#define FOOT_LINE 588
#define FOOT_Y 600
#define FOOT_H 36
#define BIND_COL_W 346
#define BIND_COL_GAP 20
#define BIND_LABEL_W 122
#define BIND_SLOT_W 108
#define BIND_ROW_PITCH 38
#define BIND_ROW_H 32
#define BIND_GRID_Y 212

#define ID_PLAY 1001
#define ID_CANCEL 1002
#define ID_SAVE 1003
#define ID_STATUS 1004
#define ID_NAV_BASE 1100
#define ID_BIND_DEVICE 1200
#define ID_BIND_RESET 1210
#define ID_BIND_PRESET 1220
#define ID_BIND_HINT 1230           /* + 0 / 1 keyboard lines, + 2 the controller line */
#define ID_BIND_LAYOUT_LABEL 1235
#define ID_BIND_LABEL 1300
#define ID_BIND_SLOT 1400
#define ID_ROW_BASE 3000
#define ROW_ID(row, part) (ID_ROW_BASE + (row) * 8 + (part))
#define ROW_LABEL_PART 7
#define MAX_CONTROLS 320

#define ID_UPDATE_TIMER 1
#define UPDATE_POLL_MS 200

enum { COND_ALWAYS, COND_KBM, COND_PAD };

/* Where an update check stands. RUNNING (looking up the release), ASKING
 * (the checker's question is open) and DOWNLOADING (the player accepted)
 * while the checker runs; the rest are what it reported
 * (update-sightline.ps1 -ResultFile), why it stopped, or why it could not
 * run. */
enum {
    UPD_IDLE, UPD_RUNNING, UPD_ASKING, UPD_DOWNLOADING, UPD_CURRENT, UPD_NO_INSTALLER,
    UPD_DECLINED, UPD_UNSIGNED, UPD_STARTED, UPD_ERROR, UPD_MISSING, UPD_START_FAILED,
    UPD_NO_RESULT, UPD_CANCELLED, UPD_CANCELLED_DOWNLOAD, UPD_TIMED_OUT, UPD_KIND_COUNT
};
#define UPD_IN_PROGRESS(k) ((k) == UPD_RUNNING || (k) == UPD_ASKING || (k) == UPD_DOWNLOADING)

/* The exit status the launcher gives a checker it stops; the checker's own
 * are 0, 1 and 10. */
#define UPDATE_STOP_EXIT 1223

/* How long each phase may last before the launcher stops an unaccepted
 * check. The release lookup has its own 12 s network limit, so 30 s only
 * catches a stalled PowerShell. The question and an accepted download are
 * limited only when no launcher window is open to cancel them (the check on
 * start of a launcher that is not shown). Variables, so the isolated test can
 * shorten them. */
#ifndef SL_PORTABLE
static DWORD g_update_check_limit_ms = 30000;
static DWORD g_update_ask_limit_ms = 120000;
static DWORD g_update_download_limit_ms = 600000;
#endif

struct launcher_state {
    HWND window;
    int ui_dpi;
    int page;
    HWND nav[PG_COUNT];
    HWND controls[MAX_CONTROLS];
    unsigned char control_page[MAX_CONTROLS], control_cond[MAX_CONTROLS];
    int control_count;
    HWND status, play;
    int available[3];
    int selected_height;
    int show_launcher, check_updates, record_playthrough, unlock_cheats, unlock_levels;
    int pref_loaded[4];         /* show_launcher, check_updates, unlock_cheats, unlock_levels */
    int bind_device;
    int capturing, cap_action, cap_slot;
    struct sl_window_list modes;
    int desk_w, desk_h;
    struct launcher_save save;   /* the game's save: per-file cartridge options */
    int save_file;               /* the file the Save Files page shows, 0..3 */
    int signed_copy;             /* this launcher carries a valid Authenticode signature */
    HANDLE update_process;       /* a check still running, else NULL */
    int update_kind;             /* UPD_* */
    DWORD update_phase_since;    /* when update_kind last changed phase */
    int check_on_open;           /* run the check on start once the window shows */
    wchar_t update_version[16];  /* the version the checker named, if any */
    wchar_t update_result[MAX_PATH];
    wchar_t update_partial[PATH_CAP]; /* the download it named, if any */
    /* Sharing a recording: the runs this copy can offer, and the last
     * outcome. share_scanned is cleared to make the list be read again. */
    wchar_t share_runs[SHARE_MAX][64];
    int share_count, share_pick, share_scanned;
    int share_kind;                   /* SHR_* */
    wchar_t share_leaf[64];           /* the archive the exporter wrote */
    wchar_t message[200];
    int result;
    wchar_t data_dir[PATH_CAP];
    HBRUSH background;
    HFONT heading_font, body_font, small_font, slot_font;
    ULONG_PTR gdiplus_token;
    IStream *banner_stream;
    GpImage *banner;
};

#define SC(s, v) MulDiv((v), (s)->ui_dpi, 96)

/* ------------------------------------------------------- share a recording --
 * The player's recordings, and the one command that turns one into something
 * shareable. See the note on SHARE_MAX above for why the folder itself is
 * never offered.
 */
static int share_runs_dir(const struct launcher_state *state, wchar_t *out)
{
    return join(out, PATH_CAP, state->data_dir, L"runs");
}

/* Where the archives go: beside the player's other data, like the crash
 * reports folder, and created only when it is needed. */
static int share_out_dir(const struct launcher_state *state, wchar_t *out)
{
    if (!join(out, PATH_CAP, state->data_dir, L"shared")) return 0;
    if (!CreateDirectoryW(out, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return 0;
    return GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES;
}

/* The recorder's folder name read back for a person: 20261210-223816-lvldam
 * becomes "2026-12-10 22:38  dam". A name in any other shape is shown as it
 * is, because a folder can be renamed and guessing at it would be worse. */
static void share_run_label(const wchar_t *id, wchar_t *out, int n)
{
    int i, plain = wcslen(id) >= 19 && id[8] == L'-' && id[15] == L'-' &&
                   wcsncmp(id + 16, L"lvl", 3) == 0;
    for (i = 0; plain && i < 15; i++)
        if (i != 8 && (id[i] < L'0' || id[i] > L'9')) plain = 0;
    if (!plain) {
        int k;
        for (k = 0; k < n - 1 && id[k]; k++) out[k] = id[k];
        out[k] = L'\0';
        return;
    }
    swprintf(out, (size_t)n, L"%.4ls-%.2ls-%.2ls %.2ls:%.2ls  %ls",
             id, id + 4, id + 6, id + 9, id + 11, id + 19);
}

/* The recordings this copy can offer, newest first. A folder counts only if
 * it holds the `env` sidecar the recorder writes, so an unrelated folder in
 * there is not offered; the names begin with a timestamp, so ordering them as
 * text orders them by time. */
static void share_scan(struct launcher_state *state)
{
    static wchar_t runs[PATH_CAP], pattern[PATH_CAP], probe[PATH_CAP], sidecar[PATH_CAP];
    wchar_t had[64];
    WIN32_FIND_DATAW found;
    HANDLE h;
    int k;

    /* The player's choice survives a re-read: a recording that finished
     * while the page was open must not move the selection under the button. */
    wcscpy(had, state->share_count > 0 ? state->share_runs[state->share_pick] : L"");
    state->share_count = 0;
    state->share_pick = 0;
    state->share_scanned = 1;
    if (!share_runs_dir(state, runs) || !join(pattern, PATH_CAP, runs, L"*")) return;
    h = FindFirstFileW(pattern, &found);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        int at, i;
        if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (found.cFileName[0] == L'.') continue;
        if (wcslen(found.cFileName) >= 64) continue;
        if (!join(probe, PATH_CAP, runs, found.cFileName) ||
            !join(sidecar, PATH_CAP, probe, L"env") ||
            GetFileAttributesW(sidecar) == INVALID_FILE_ATTRIBUTES) continue;
        for (at = 0; at < state->share_count; at++)
            if (_wcsicmp(found.cFileName, state->share_runs[at]) > 0) break;
        if (at >= SHARE_MAX) continue;
        if (state->share_count < SHARE_MAX) state->share_count++;
        for (i = state->share_count - 1; i > at; i--)
            wcscpy(state->share_runs[i], state->share_runs[i - 1]);
        wcscpy(state->share_runs[at], found.cFileName);
    } while (FindNextFileW(h, &found));
    FindClose(h);
    for (k = 0; had[0] && k < state->share_count; k++)
        if (wcscmp(state->share_runs[k], had) == 0) { state->share_pick = k; break; }
}

/* What the exporter wrote to its -ResultFile: one word, and for a success the
 * archive it wrote ("ok C:\...\sightline-run-<stamp>.zip"). Only the file's
 * own name is kept - the folder is shown to the player by opening it, not by
 * printing it. */
static void share_read_result(struct launcher_state *state, const wchar_t *result)
{
    static const struct { const char *word; int kind; } words[] = {
        { "ok", SHR_OK }, { "active", SHR_ACTIVE }, { "notrun", SHR_NOTRUN },
        { "refused", SHR_REFUSED }, { "error", SHR_ERROR }
    };
    char text[512];
    DWORD got = 0;
    size_t i, len;
    HANDLE h = CreateFileW(result, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    if (!ReadFile(h, text, sizeof text - 1, &got, NULL)) got = 0;
    CloseHandle(h);
    text[got] = '\0';
    while (got > 0 && (text[got - 1] == '\r' || text[got - 1] == '\n' || text[got - 1] == ' '))
        text[--got] = '\0';
    for (i = 0; i < sizeof words / sizeof words[0]; i++) {
        len = strlen(words[i].word);
        if (strncmp(text, words[i].word, len) != 0 || (text[len] != '\0' && text[len] != ' '))
            continue;
        state->share_kind = words[i].kind;
        if (words[i].kind == SHR_OK && text[len] == ' ') {
            wchar_t wide[PATH_CAP];
            const wchar_t *leaf;
            if (MultiByteToWideChar(CP_UTF8, 0, text + len + 1, -1, wide, PATH_CAP)) {
                leaf = wcsrchr(wide, L'\\');
                leaf = leaf ? leaf + 1 : wide;
                if (wcslen(leaf) < 64) wcscpy(state->share_leaf, leaf);
            }
        }
        return;
    }
}

/* Run the exporter on the selected recording and wait for it. It is a short
 * job - it copies the small sidecars and refuses the large ones - so it is
 * waited for rather than followed like the update checker, with a bound in
 * case it is not. Started hidden, so no console appears; every path is
 * quoted, so a profile or install folder with spaces in it works. */
static void share_start(struct launcher_state *state)
{
    static wchar_t dir[PATH_CAP], shell[PATH_CAP], script[PATH_CAP], sysdir[PATH_CAP];
    static wchar_t runs[PATH_CAP], runpath[PATH_CAP], outdir[PATH_CAP], command[PATH_CAP];
    wchar_t temp[MAX_PATH], result[MAX_PATH];
    STARTUPINFOW start;
    PROCESS_INFORMATION process;
    HCURSOR previous;
    DWORD code = 0, waited;
    int n;

    state->share_kind = SHR_NONE;
    state->share_leaf[0] = L'\0';
    if (state->share_count <= 0 || state->share_pick < 0 ||
        state->share_pick >= state->share_count) return;
    if (!app_dir(dir, PATH_CAP) || !join(script, PATH_CAP, dir, L"tools\\export-run.ps1") ||
        GetFileAttributesW(script) == INVALID_FILE_ATTRIBUTES ||
        !GetSystemDirectoryW(sysdir, PATH_CAP) ||
        !join(shell, PATH_CAP, sysdir, L"WindowsPowerShell\\v1.0\\powershell.exe")) {
        state->share_kind = SHR_MISSING;
        return;
    }
    if (!share_runs_dir(state, runs) ||
        !join(runpath, PATH_CAP, runs, state->share_runs[state->share_pick]) ||
        !share_out_dir(state, outdir) ||
        !GetTempPathW(MAX_PATH, temp) || !GetTempFileNameW(temp, L"sls", 0, result)) {
        state->share_kind = SHR_START_FAILED;
        return;
    }
    n = swprintf(command, PATH_CAP,
                 L"\"%ls\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File \"%ls\" "
                 L"-RunPath \"%ls\" -OutDir \"%ls\" -Quiet -ResultFile \"%ls\"",
                 shell, script, runpath, outdir, result);
    ZeroMemory(&start, sizeof start);
    ZeroMemory(&process, sizeof process);
    start.cb = sizeof start;
    start.dwFlags = STARTF_USESHOWWINDOW;
    start.wShowWindow = SW_HIDE;
    if (n < 0 || n >= PATH_CAP ||
        !CreateProcessW(shell, command, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                        NULL, dir, &start, &process)) {
        DeleteFileW(result);
        state->share_kind = SHR_START_FAILED;
        return;
    }
    CloseHandle(process.hThread);
    previous = SetCursor(LoadCursorW(NULL, IDC_WAIT));
    waited = WaitForSingleObject(process.hProcess, 180000);
    if (waited != WAIT_OBJECT_0) {
        TerminateProcess(process.hProcess, 1);
        WaitForSingleObject(process.hProcess, 5000);
        state->share_kind = SHR_TIMEOUT;
    } else if (!GetExitCodeProcess(process.hProcess, &code)) {
        state->share_kind = SHR_ERROR;
    } else {
        share_read_result(state, result);
        /* The exit code decides; the report only names the archive. The two
         * disagreeing means the report was not written, which is an error
         * rather than a success with no name. */
        if (code == 0 && state->share_kind != SHR_OK) state->share_kind = SHR_ERROR;
        else if (code == 3) state->share_kind = SHR_ACTIVE;
        else if (code == 4) state->share_kind = SHR_NOTRUN;
        else if (code == 2) state->share_kind = SHR_REFUSED;
        else if (code != 0) state->share_kind = SHR_ERROR;
    }
    SetCursor(previous);
    CloseHandle(process.hProcess);
    DeleteFileW(result);
    /* A fresh archive means the list is worth reading again (a recording may
     * have finished while the page was open). */
    state->share_scanned = 0;
}

static void share_status_text(const struct launcher_state *state, wchar_t *out, int n)
{
    switch (state->share_kind) {
    case SHR_OK:
        /* What it left out, and then the part no redaction can promise: the
         * player is the only one who can judge the rest of the text. */
        swprintf(out, (size_t)n,
                 L"Saved %ls. Your save and your folder names are left out. Open it and read it before you send it.",
                 state->share_leaf[0] ? state->share_leaf : L"a shareable copy");
        return;
    case SHR_ACTIVE:
        swprintf(out, (size_t)n, L"That recording is still being written. Close Sightline and share it again.");
        return;
    case SHR_NOTRUN:
        swprintf(out, (size_t)n, L"That folder is not a recording.");
        return;
    case SHR_REFUSED:
        swprintf(out, (size_t)n, L"Sightline would not write a shareable copy of that recording, so nothing was written.");
        return;
    case SHR_MISSING:
        swprintf(out, (size_t)n, L"The sharing tool is not part of this copy of Sightline.");
        return;
    case SHR_START_FAILED:
        swprintf(out, (size_t)n, L"Sightline could not start the sharing tool.");
        return;
    case SHR_TIMEOUT:
        /* It was stopped, which is not the same as it having written nothing:
         * it may have finished the write in the moment before. Saying
         * "nothing was written" here would sometimes be false. */
        swprintf(out, (size_t)n,
                 L"The sharing tool took too long and was stopped. Check Open shared copies: it may or may not have finished.");
        return;
    case SHR_ERROR:
        swprintf(out, (size_t)n, L"Sightline could not write a shareable copy of that recording.");
        return;
    default:
        if (state->share_count <= 0)
            swprintf(out, (size_t)n, L"No recordings yet. Turn on Record this playthrough and play.");
        else
            out[0] = L'\0';
        return;
    }
}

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

/* The display the game opens on: its distinct mode sizes, through the
 * game's own list builder, and the desktop mode. EnumDisplaySettingsW is the
 * call SDL's Windows video driver reads its mode list from. */
static void read_display(struct launcher_state *state)
{
    int mw[256], mh[256], n = 0, i, j;
    DEVMODEW dm;
    for (i = 0; n < 256; i++) {
        ZeroMemory(&dm, sizeof dm);
        dm.dmSize = sizeof dm;
        if (!EnumDisplaySettingsW(NULL, (DWORD)i, &dm)) break;
        for (j = 0; j < n; j++)
            if (mw[j] == (int)dm.dmPelsWidth && mh[j] == (int)dm.dmPelsHeight) break;
        if (j < n) continue;
        mw[n] = (int)dm.dmPelsWidth;
        mh[n] = (int)dm.dmPelsHeight;
        n++;
    }
    sl_window_list_modes(mw, mh, n, &state->modes);
    ZeroMemory(&dm, sizeof dm);
    dm.dmSize = sizeof dm;
    if (EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &dm)) {
        state->desk_w = (int)dm.dmPelsWidth;
        state->desk_h = (int)dm.dmPelsHeight;
    } else {
        state->desk_w = state->desk_h = 0;
    }
}

/* The window the game first opens (SL_WINDOW_SIZE): the remembered windowed
 * height at the selected aspect, kept on the desktop. The game falls back to
 * this size when a stored windowed height is not one the display offers. */
static void launch_size(const struct launcher_state *state, int *w, int *h)
{
    int height = state->selected_height ? state->selected_height : 720;
    int width = sl_display_window_width(height, sl_aspect_ratio());
    if (state->desk_w > 0 && width > state->desk_w) width = state->desk_w;
    if (state->desk_h > 0 && height > state->desk_h) height = state->desk_h;
    *w = width;
    *h = height;
}

/* The size list the RESOLUTION row offers for the selected mode, and the
 * size the game will use - the stored one when the display offers it, the
 * game's fallback otherwise (sl_window_pick_*). Returns 1 when the stored
 * size is the one in force. */
static int resolution_list(const struct launcher_state *state, struct sl_window_list *out)
{
    int mode = sl_window_mode();
    out->n = 0;
    if (mode == SL_WINDOW_FULLSCREEN) *out = state->modes;
    else if (mode == SL_WINDOW_WINDOWED)
        sl_window_list_windowed(&state->modes, state->desk_w, state->desk_h,
                                sl_aspect_ratio(), out);
    return mode;
}

static int resolution_shown(const struct launcher_state *state, int *w, int *h)
{
    struct sl_window_list list;
    int mode = resolution_list(state, &list);
    int sw = 0, sh = 0, lw, lh;
    if (mode == SL_WINDOW_WINDOWED) {
        sl_window_stored_windowed(&sw, &sh);
        launch_size(state, &lw, &lh);
        return sl_window_pick_windowed(&list, sh, lh, sl_aspect_ratio(), w, h);
    }
    if (mode == SL_WINDOW_FULLSCREEN) {
        sl_window_stored_fullscreen(&sw, &sh);
        return sl_window_pick_fullscreen(&list, sw, sh, state->desk_w, state->desk_h, w, h);
    }
    *w = state->desk_w;
    *h = state->desk_h;
    return 0;
}

static int resolution_editable(const struct launcher_state *state)
{
    struct sl_window_list list;
    int mode = resolution_list(state, &list);
    return mode != SL_WINDOW_BORDERLESS && list.n > 0;
}

static void resolution_pick(struct launcher_state *state, int w, int h)
{
    if (sl_window_mode() == SL_WINDOW_WINDOWED) {
        sl_settings_set(SL_SET_WINDOW_WIDTH, w);
        sl_settings_set(SL_SET_WINDOW_HEIGHT, h);
        state->selected_height = h;
    } else if (sl_window_mode() == SL_WINDOW_FULLSCREEN) {
        sl_settings_set(SL_SET_FULLSCREEN_WIDTH, w);
        sl_settings_set(SL_SET_FULLSCREEN_HEIGHT, h);
    }
}

/* ------------------------------------------------------------------ text -- */

static void widen(const char *in, wchar_t *out, int n)
{
    if (!MultiByteToWideChar(CP_UTF8, 0, in ? in : "", -1, out, n)) out[0] = L'\0';
}

/* "LEGACY SOUTHPAW" -> "Legacy Southpaw" (words), or "Legacy southpaw"
 * (sentence). The registry's names are upper case for the game's font. */
static void cased(const char *in, wchar_t *out, int n, int sentence)
{
    int i, first = 1;
    widen(in, out, n);
    for (i = 0; out[i]; i++) {
        if (out[i] == L' ' || out[i] == L'/' || out[i] == L'-') { if (!sentence) first = 1; continue; }
        out[i] = first ? (wchar_t)towupper(out[i]) : (wchar_t)towlower(out[i]);
        first = 0;
    }
}

static const struct row_def *row_of(int id, int *part)
{
    int r;
    if (id < ID_ROW_BASE || id >= ID_ROW_BASE + ROW_COUNT * 8) return NULL;
    r = (id - ID_ROW_BASE) / 8;
    if (part) *part = (id - ID_ROW_BASE) % 8;
    return &g_rows[r];
}

static int save_editable(const struct launcher_state *state);
static int save_value(const struct launcher_state *state, int setting);
static void save_put(struct launcher_state *state, int setting, int value);

/* A row whose setting does nothing while the feature it belongs to is off
 * (or, for the update rows, in a copy that cannot update) is shown disabled.
 * Its value is kept as it is, so turning the feature back on restores the
 * earlier choice; the game reads each row on its own either way. Binding
 * rows are deliberately not gated: the game's own editor lists them
 * unconditionally (src/platform/sl_bindings_editor.c, editor order). */
static int row_live(const struct launcher_state *state, const struct row_def *d)
{
    if (d->setting == SL_SET_SPRINT_MODE) return sl_settings_get(SL_SET_SPRINT_ENABLED) != 0;
    if (d->setting == SL_SET_WEAPON_WHEEL_MODE) return sl_settings_get(SL_SET_WEAPON_WHEEL) != 0;
    if (d->setting == SP_CHECK_UPDATES) return state != NULL && state->signed_copy;
    /* live while a check runs too: it is then the Cancel control */
    if (d->setting == SP_CHECK_NOW) return state != NULL && state->signed_copy;
    /* Nothing to share until a recording exists. */
    if (d->setting == SP_SHARE_NOW) return state != NULL && state->share_count > 0;
    return 1;
}

/* "Use Sightline Settings" on the Play page: four tiers over five existing
 * config rows. No tier is stored. The row shows the tier whose exact values
 * the config holds now and none (Custom) when any of them differs, so a
 * change made on another page or in the game is shown as it is. A tier
 * leaves every other setting alone: VSync, the window, the presentation
 * (artwork that is not prepared is never selected), field of view, Show FPS,
 * bindings, Sprint and Wheel modes, and the save file's options. Max is the
 * 240 FPS cap, not Unlimited. */
#define PRESET_COUNT 4
static const struct { int fps, world_detail; } g_presets[PRESET_COUNT] = {
    { 30, SL_WORLD_DETAIL_ORIGINAL },
    { 60, SL_WORLD_DETAIL_ENHANCED },
    { 120, SL_WORLD_DETAIL_ENHANCED },
    { 240, SL_WORLD_DETAIL_ENHANCED },
};

static int preset_in_use(void)
{
    int i;
    if (sl_settings_get(SL_SET_OPTIMIZED_RENDERING) != 1 || sl_settings_get(SL_SET_SPRINT_ENABLED) != 1 ||
        sl_settings_get(SL_SET_WEAPON_WHEEL) != 1)
        return -1;
    for (i = 0; i < PRESET_COUNT; i++)
        if (sl_settings_get(SL_SET_RENDER_FPS) == g_presets[i].fps &&
            sl_settings_get(SL_SET_WORLD_DETAIL) == g_presets[i].world_detail)
            return i;
    return -1;
}

static void preset_apply(int i)
{
    if (i < 0 || i >= PRESET_COUNT) return;
    sl_settings_set(SL_SET_RENDER_FPS, g_presets[i].fps);
    sl_settings_set(SL_SET_WORLD_DETAIL, g_presets[i].world_detail);
    sl_settings_set(SL_SET_OPTIMIZED_RENDERING, 1);
    sl_settings_set(SL_SET_SPRINT_ENABLED, 1);
    if (sl_settings_get(SL_SET_WEAPON_WHEEL) != 1) {
        /* as the Gameplay page's check box does (toggle_flip): the pad
         * column follows the wheel's form */
        sl_settings_set(SL_SET_WEAPON_WHEEL, 1);
        sl_bindings_wheel_sync();
    }
}

static void preset_status_text(wchar_t *out, int n)
{
    static const wchar_t *const names[PRESET_COUNT] = { L"Low", L"Medium", L"High", L"Max" };
    int i = preset_in_use();
    if (i < 0)
        swprintf(out, (size_t)n, L"Custom: these settings match no preset. Choose one, or keep them as they are.");
    else
        swprintf(out, (size_t)n, L"%ls: %d FPS cap, %ls world detail. Other settings stay as set in their tabs.",
                 names[i], g_presets[i].fps,
                 g_presets[i].world_detail == SL_WORLD_DETAIL_ENHANCED ? L"Enhanced" : L"Original");
}

static int choice_count(const struct row_def *d)
{
    int n = 0;
    if (d->setting == SP_WINDOW_MODE) return SL_WINDOW_MODE_COUNT;
    if (d->setting == SP_ASPECT) return SL_ASPECT_COUNT;
    while (n < 4 && d->names[n]) n++;
    return n;
}

static void choice_name(const struct row_def *d, int i, wchar_t *out, int n)
{
    if (d->setting == SP_WINDOW_MODE) cased(sl_window_mode_name(i), out, n, 0);
    else if (d->setting == SP_ASPECT) widen(sl_aspect_name(sl_aspect_by_order(i)), out, n);
    else if (i >= 0 && i < 4 && d->names[i]) swprintf(out, (size_t)n, L"%ls", d->names[i]);
    else out[0] = L'\0';
}

static int choice_value(const struct launcher_state *state, const struct row_def *d)
{
    if (d->setting == SP_SAVE_FILE) return state->save_file;
    if (d->setting == SP_SAVE_SCREEN || d->setting == SP_SAVE_RATIO)
        return save_editable(state) ? save_value(state, d->setting) : -1;
    if (d->setting == SP_PRESENTATION) return sl_settings_get(SL_SET_PRESENTATION);
    if (d->setting == SP_PRESET) return preset_in_use();
    if (d->setting == SP_WINDOW_MODE) return sl_window_mode();
    if (d->setting == SP_ASPECT) return sl_aspect_order_of(sl_aspect_ratio());
    return sl_settings_get(d->setting);
}

static int choice_enabled(const struct launcher_state *state, const struct row_def *d, int i)
{
    if (!row_live(state, d)) return 0;
    if (d->setting == SP_PRESENTATION) return i >= 0 && i < 3 && state->available[i];
    if (d->setting == SP_SAVE_FILE)
        return state->save.result == LSAVE_LOADED && i >= 0 && i < LSAVE_FILES &&
               state->save.state[i] == LSAVE_FILE_READY;
    if (IS_SAVE_ROW(d->setting)) return save_editable(state);
    return 1;
}

static void choice_set(struct launcher_state *state, const struct row_def *d, int i)
{
    if (!choice_enabled(state, d, i)) return;
    if (d->setting == SP_SAVE_FILE) { state->save_file = i; return; }
    if (d->setting == SP_SAVE_SCREEN || d->setting == SP_SAVE_RATIO) { save_put(state, d->setting, i); return; }
    if (d->setting == SP_PRESENTATION) sl_settings_set(SL_SET_PRESENTATION, i);
    else if (d->setting == SP_PRESET) preset_apply(i);
    else if (d->setting == SP_WINDOW_MODE) sl_settings_set(SL_SET_WINDOW_MODE, i);
    else if (d->setting == SP_ASPECT) sl_aspect_ratio_set(sl_aspect_by_order(i));
    else sl_settings_set(d->setting, i);
}

static int *pref_slot(struct launcher_state *state, int setting)
{
    switch (setting) {
    case SP_SHOW_LAUNCHER: return &state->show_launcher;
    case SP_CHECK_UPDATES: return &state->check_updates;
    case SP_RECORD: return &state->record_playthrough;
    case SP_CHEATS: return &state->unlock_cheats;
    case SP_ALL_LEVELS: return &state->unlock_levels;
    default: return NULL;
    }
}

/* ---------------------------------------------------------- save file --
 * The Save Files page edits the options of one game save file through
 * launcher_save.c; nothing here touches the bytes. */
static int save_editable(const struct launcher_state *state)
{
    return state->save.result == LSAVE_LOADED && state->save_file >= 0 &&
           state->save_file < LSAVE_FILES && state->save.state[state->save_file] == LSAVE_FILE_READY;
}

static int *save_field(struct lsave_options *o, int setting)
{
    switch (setting) {
    case SP_SAVE_MUSIC: return &o->music;
    case SP_SAVE_EFFECTS: return &o->effects;
    case SP_SAVE_AUTOAIM: return &o->auto_aim;
    case SP_SAVE_SIGHT: return &o->sight;
    case SP_SAVE_AMMO: return &o->ammo;
    case SP_SAVE_LOOKAHEAD: return &o->look_ahead;
    case SP_SAVE_SCREEN: return &o->screen;
    case SP_SAVE_RATIO: return &o->ratio;
    default: return NULL;
    }
}

static int save_value(const struct launcher_state *state, int setting)
{
    struct lsave_options o;
    int *f;
    if (!launcher_save_get(&state->save, state->save_file, &o, NULL) ||
        !(f = save_field(&o, setting))) return 0;
    return *f;
}

static void save_put(struct launcher_state *state, int setting, int value)
{
    struct lsave_options o;
    int *f;
    if (!launcher_save_get(&state->save, state->save_file, &o, NULL) ||
        !(f = save_field(&o, setting))) return;
    *f = value;
    (void)launcher_save_set(&state->save, state->save_file, &o);
}

/* The volumes are stored 0..255 and shown as a percent. A percent that is
 * the one the stored value already shows keeps that stored value, so
 * stepping away and back does not rewrite it. */
static int volume_percent(int v) { return (v * 100 + 127) / 255; }

static int volume_value(const struct launcher_state *state, int setting, int pct)
{
    struct lsave_options was;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    if (launcher_save_get_loaded(&state->save, state->save_file, &was)) {
        int v = setting == SP_SAVE_MUSIC ? was.music : was.effects;
        if (volume_percent(v) == pct) return v;
    }
    return (pct * 255 + 50) / 100;
}

static void save_status_text(const struct launcher_state *state, wchar_t *out, int n)
{
    struct lsave_options o;
    int missions = 0;
    switch (state->save.result) {
    case LSAVE_NO_FILE:
        swprintf(out, (size_t)n, L"No save yet. Start Sightline and make a save file; its options can then be set here.");
        return;
    case LSAVE_WRONG_SIZE:
        swprintf(out, (size_t)n, L"Your save is not one Sightline wrote, so it is left as it is.");
        return;
    case LSAVE_NEEDS_REPAIR:
        swprintf(out, (size_t)n, L"Start Sightline once so it can check and repair your save, then come back here.");
        return;
    case LSAVE_LOADED:
        break;
    default:
        swprintf(out, (size_t)n, L"Sightline could not read your save, so these options cannot be changed here.");
        return;
    }
    if (!launcher_save_get(&state->save, state->save_file, &o, &missions)) {
        swprintf(out, (size_t)n, L"File %d is not set up yet. Start Sightline once, then come back here.",
                 state->save_file + 1);
        return;
    }
    if (missions == 0)
        swprintf(out, (size_t)n, L"File %d has no missions completed yet. Save or Play writes these options to it.",
                 state->save_file + 1);
    else
        swprintf(out, (size_t)n, L"File %d has %d mission times. Save or Play writes these options to it.",
                 state->save_file + 1, missions);
}

/* The Updates page's two notes: what this copy can do, and where the last
 * Check now stands. */
static void update_method_text(const struct launcher_state *state, wchar_t *out, int n)
{
    swprintf(out, (size_t)n, L"%ls", state->signed_copy
             ? L"Sightline asks before it downloads a newer signed release, and installs nothing without your OK."
             : L"This copy is unsigned, so it cannot check for updates or install them. Use the releases page.");
}

static void update_status_text(const struct launcher_state *state, wchar_t *out, int n)
{
    wchar_t name[32];
    if (state->update_version[0]) swprintf(name, 32, L"Sightline %ls", state->update_version);
    else swprintf(name, 32, L"Sightline");
    switch (state->update_kind) {
    case UPD_RUNNING: swprintf(out, (size_t)n, L"Checking for a newer release. You can keep using the launcher."); return;
    case UPD_ASKING:
        swprintf(out, (size_t)n, L"%ls is available. Answer the Sightline Updates question, or cancel.", name);
        return;
    case UPD_DOWNLOADING: swprintf(out, (size_t)n, L"Downloading %ls and checking its signature.", name); return;
    case UPD_CANCELLED: swprintf(out, (size_t)n, L"Check cancelled. Nothing was downloaded or installed."); return;
    case UPD_CANCELLED_DOWNLOAD: swprintf(out, (size_t)n, L"Download cancelled and removed. Nothing was installed."); return;
    case UPD_TIMED_OUT:
        swprintf(out, (size_t)n, L"The check did not finish in time and was stopped. Nothing was installed.");
        return;
    case UPD_CURRENT: swprintf(out, (size_t)n, L"%ls is up to date.", name); return;
    case UPD_NO_INSTALLER:
        swprintf(out, (size_t)n, L"%ls is out, but its installer is not published yet. Try again later.", name);
        return;
    case UPD_DECLINED: swprintf(out, (size_t)n, L"%ls is available. Nothing was downloaded.", name); return;
    case UPD_UNSIGNED: swprintf(out, (size_t)n, L"This copy is unsigned, so the checker did not look for updates."); return;
    case UPD_STARTED: swprintf(out, (size_t)n, L"The %ls installer has started.", name); return;
    case UPD_ERROR: swprintf(out, (size_t)n, L"The check did not finish, and nothing was installed. Try again later."); return;
    case UPD_MISSING: swprintf(out, (size_t)n, L"The update checker is missing. Repair or reinstall Sightline."); return;
    case UPD_START_FAILED: swprintf(out, (size_t)n, L"Sightline could not start its update checker."); return;
    case UPD_NO_RESULT: swprintf(out, (size_t)n, L"The update checker ended without a result. Try again later."); return;
    default:
        swprintf(out, (size_t)n, L"%ls", state->signed_copy
                 ? L"Not checked yet. Check now looks for a newer stable release."
                 : L"Check now works only in a signed copy of Sightline.");
        return;
    }
}

static int toggle_value(struct launcher_state *state, const struct row_def *d)
{
    int *p = pref_slot(state, d->setting);
    if (IS_SAVE_ROW(d->setting)) return save_value(state, d->setting) != 0;
    return p ? *p : sl_settings_get(d->setting) != 0;
}

static void toggle_flip(struct launcher_state *state, const struct row_def *d)
{
    int *p = pref_slot(state, d->setting);
    if (!row_live(state, d)) return;
    if (IS_SAVE_ROW(d->setting)) { save_put(state, d->setting, !save_value(state, d->setting)); return; }
    if (p) { *p = !*p; return; }
    sl_settings_set(d->setting, !sl_settings_get(d->setting));
    /* The game follows this row every poll (sl_bindings_wheel_sync); the
     * pad column has to follow it here too, or a preset written in one wheel
     * form would load against the other form's defaults. */
    if (d->setting == SL_SET_WEAPON_WHEEL) sl_bindings_wheel_sync();
}

static const int g_fps_first = 0;

static void fps_name(int v, wchar_t *out, int n)
{
    if (v == 0) swprintf(out, (size_t)n, L"Original");
    else if (v < 0) swprintf(out, (size_t)n, L"Unlimited");
    else swprintf(out, (size_t)n, L"%d FPS", v);
}

/* The stepper's text and its bar fraction (-1 = no bar). */
static void step_text(const struct launcher_state *state, const struct row_def *d,
                      wchar_t *out, int n, double *fraction)
{
    *fraction = -1.0;
    if (d->setting == SP_SAVE_MUSIC || d->setting == SP_SAVE_EFFECTS) {
        int pct;
        if (!save_editable(state)) { swprintf(out, (size_t)n, L"—"); return; }
        pct = volume_percent(save_value(state, d->setting));
        swprintf(out, (size_t)n, L"%d%%", pct);
        *fraction = pct / 100.0;
        return;
    }
    if (d->setting == SP_RESOLUTION) {
        int w = 0, h = 0, exact = resolution_shown(state, &w, &h);
        if (w <= 0 || h <= 0) swprintf(out, (size_t)n, L"Not available");
        else if (sl_window_mode() == SL_WINDOW_WINDOWED || exact)
            swprintf(out, (size_t)n, L"%d × %d", w, h);
        else swprintf(out, (size_t)n, L"Desktop (%d × %d)", w, h);
        return;
    }
    if (d->setting == SP_RENDER_FPS) {
        fps_name(sl_settings_get(SL_SET_RENDER_FPS), out, n);
        if (sl_settings_get(SL_SET_RENDER_FPS) == launcher_store_row_default(SL_SET_RENDER_FPS))
            wcsncat(out, L" (default)", (size_t)n - wcslen(out) - 1);
        return;
    }
    if (d->setting == SP_STICK) {
        /* The default layout is named DEFAULT already. */
        cased(sl_stick_layout_name(sl_settings_get(SL_SET_PAD_STICK_LAYOUT)), out, n, 0);
        return;
    }
    if (d->setting == SP_FOV) {
        int v = sl_fov_h16_displayed();
        swprintf(out, (size_t)n, L"%d°%ls", v, v == SL_FOV_H16_DEFAULT ? L" (default)" : L"");
        *fraction = (double)(v - SL_FOV_H16_MIN) / (double)(SL_FOV_H16_MAX - SL_FOV_H16_MIN);
        return;
    }
    if (d->setting == SP_SHARE_PICK) {
        if (state->share_count <= 0) { swprintf(out, (size_t)n, L"None yet"); return; }
        share_run_label(state->share_runs[state->share_pick], out, n);
        return;
    }
    {
        int v = sl_settings_get(d->setting);
        int lo = launcher_store_row_lo(d->setting), hi = launcher_store_row_hi(d->setting);
        swprintf(out, (size_t)n, L"%d%%%ls", v,
                 v == launcher_store_row_default(d->setting) ? L" (default)" : L"");
        *fraction = hi > lo ? (double)(v - lo) / (double)(hi - lo) : 0.0;
    }
}

static int step_enabled(const struct launcher_state *state, const struct row_def *d)
{
    if (IS_SAVE_ROW(d->setting)) return save_editable(state);
    if (d->setting == SP_SHARE_PICK) return state->share_count > 0;
    return d->setting != SP_RESOLUTION || resolution_editable(state);
}

static void step_move(struct launcher_state *state, const struct row_def *d, int dir)
{
    if (d->setting == SP_SAVE_MUSIC || d->setting == SP_SAVE_EFFECTS) {
        int pct = volume_percent(save_value(state, d->setting)) + (dir > 0 ? d->step : -d->step);
        if (save_editable(state)) save_put(state, d->setting, volume_value(state, d->setting, pct));
    } else if (d->setting == SP_RESOLUTION) {
        struct sl_window_list list;
        int w, h, i;
        resolution_list(state, &list);
        resolution_shown(state, &w, &h);
        i = sl_window_list_step(&list, w, h, dir);
        if (i >= 0) resolution_pick(state, list.w[i], list.h[i]);
    } else if (d->setting == SP_RENDER_FPS) {
        sl_settings_set(SL_SET_RENDER_FPS,
                        sl_render_fps_menu_next(sl_settings_get(SL_SET_RENDER_FPS), dir));
    } else if (d->setting == SP_STICK) {
        sl_settings_set(SL_SET_PAD_STICK_LAYOUT,
                        (sl_settings_get(SL_SET_PAD_STICK_LAYOUT) + (dir > 0 ? 1 : SL_STICK_LAYOUT_COUNT - 1)) %
                        SL_STICK_LAYOUT_COUNT);
    } else if (d->setting == SP_FOV) {
        sl_fov_step(dir);
    } else if (d->setting == SP_SHARE_PICK) {
        /* Stops at the ends rather than wrapping: the list is ordered newest
         * first, and the newest is where the row starts. */
        int i = state->share_pick + (dir > 0 ? 1 : -1);
        if (i >= 0 && i < state->share_count) state->share_pick = i;
        state->share_kind = SHR_NONE;
    } else {
        int v = sl_settings_get(d->setting) + (dir > 0 ? d->step : -d->step);
        int lo = launcher_store_row_lo(d->setting), hi = launcher_store_row_hi(d->setting);
        if (v < lo) v = lo;
        if (v > hi) v = hi;
        sl_settings_set(d->setting, v);
    }
}

/* A click on a slider's bar sets the value at that point, on the step grid
 * the - / + buttons walk (the game's slider rows snap the same way). */
static void step_set_fraction(struct launcher_state *state, const struct row_def *d, double t)
{
    if (t < 0.0) t = 0.0;
    if (t > 1.0) t = 1.0;
    if (d->setting == SP_SAVE_MUSIC || d->setting == SP_SAVE_EFFECTS) {
        int pct = (int)(t * 100.0 / d->step + 0.5) * d->step;
        if (save_editable(state)) save_put(state, d->setting, volume_value(state, d->setting, pct));
        return;
    }
    if (d->setting == SP_FOV) { sl_fov_set_fraction((float)t); return; }
    {
        int lo = launcher_store_row_lo(d->setting), hi = launcher_store_row_hi(d->setting);
        int steps = (hi - lo) / (d->step > 0 ? d->step : 1);
        int k = (int)(t * steps + 0.5);
        sl_settings_set(d->setting, lo + k * (d->step > 0 ? d->step : 1));
    }
}

/* The source text a binding slot shows. A pad source carries the Xbox name
 * and, where it differs, the PlayStation one, since the launcher cannot see
 * which family the game will find attached. */
static void source_text(const sl_bind_source *src, wchar_t *out, int n)
{
    char a[32], b[32], both[72];
    if (sl_bindings_source_device(src) == SL_BIND_PAD) {
        sl_bindings_source_label(src, SL_PAD_FAMILY_XBOX, a, sizeof a);
        sl_bindings_source_label(src, SL_PAD_FAMILY_PLAYSTATION, b, sizeof b);
        if (strcmp(a, b) == 0) snprintf(both, sizeof both, "%s", a);
        else snprintf(both, sizeof both, "%s / %s", a, b);
        widen(both, out, n);
        return;
    }
    sl_bindings_source_label(src, SL_PAD_FAMILY_NONE, a, sizeof a);
    widen(a, out, n);
}

/* The text an owner-drawn control shows, and the room it has. One function
 * for the painter and the layout test, so what is measured is what is
 * drawn. */
static void owner_text(struct launcher_state *state, int id, wchar_t *out, int n,
                       double *fraction)
{
    const struct row_def *d;
    int part = 0;
    if (fraction) *fraction = -1.0;
    out[0] = L'\0';
    if (id == ID_PLAY) { swprintf(out, (size_t)n, L"PLAY"); return; }
    if (id == ID_CANCEL) { swprintf(out, (size_t)n, L"Cancel"); return; }
    if (id == ID_SAVE) { swprintf(out, (size_t)n, L"Save"); return; }
    if (id >= ID_NAV_BASE && id < ID_NAV_BASE + PG_COUNT) {
        swprintf(out, (size_t)n, L"%ls", g_page_names[id - ID_NAV_BASE]);
        return;
    }
    if (id == ID_BIND_DEVICE) { swprintf(out, (size_t)n, L"Keyboard & mouse"); return; }
    if (id == ID_BIND_DEVICE + 1) { swprintf(out, (size_t)n, L"Controller"); return; }
    if (id == ID_BIND_RESET) {
        swprintf(out, (size_t)n, state->bind_device == SL_BIND_PAD ? L"Reset controller"
                                                                   : L"Reset keyboard & mouse");
        return;
    }
    if (id >= ID_BIND_PRESET && id <= ID_BIND_PRESET + SL_BUTTON_LAYOUT_CUSTOM) {
        cased(sl_bindings_layout_name(id - ID_BIND_PRESET), out, n, 0);
        return;
    }
    if (id >= ID_BIND_SLOT && id < ID_BIND_SLOT + 2 * sl_bedit_action_count()) {
        int i = (id - ID_BIND_SLOT) / 2, slot = (id - ID_BIND_SLOT) % 2;
        int action = sl_bedit_action_at(i);
        if (state->capturing && state->cap_action == action && state->cap_slot == slot &&
            state->bind_device == SL_BIND_KBM) {
            widen(SL_BEDIT_PROMPT_KBM, out, n);
            return;
        }
        source_text(sl_bindings_get(action, state->bind_device, slot), out, n);
        return;
    }
    d = row_of(id, &part);
    if (!d) return;
    switch (d->kind) {
    case RK_TOGGLE:
    case RK_HALF:
    case RK_BUTTON:
        /* Check now is the Cancel control while a check runs */
        if (d->setting == SP_CHECK_NOW && state->update_process)
            swprintf(out, (size_t)n, L"%ls", state->update_kind == UPD_DOWNLOADING ? L"Cancel download" : L"Cancel check");
        else swprintf(out, (size_t)n, L"%ls", d->label);
        return;
    case RK_CHOICE:
        choice_name(d, part, out, n);
        return;
    case RK_STEP:
        if (part == 0) swprintf(out, (size_t)n, L"−");
        else if (part == 2) swprintf(out, (size_t)n, L"+");
        else {
            double f;
            step_text(state, d, out, n, &f);
            if (fraction) *fraction = f;
        }
        return;
    default:
        return;
    }
}

/* Horizontal room for an owner-drawn control's text: its width less the
 * insets the painter uses. */
static int owner_inset_left(struct launcher_state *state, int id)
{
    const struct row_def *d;
    int part = 0;
    if (id >= ID_NAV_BASE && id < ID_NAV_BASE + PG_COUNT) return SC(state, 16);
    d = row_of(id, &part);
    if (d && IS_TOGGLE(d) && part == 0) return SC(state, 30);
    return SC(state, 8);
}

static int owner_inset_right(struct launcher_state *state, int id)
{
    (void)id;
    return SC(state, 8);
}

static HFONT owner_font(struct launcher_state *state, int id)
{
    if (id >= ID_BIND_SLOT && id < ID_BIND_SLOT + 64) return state->slot_font;
    if (id == ID_PLAY) return state->heading_font;
    return state->body_font;
}

/* --------------------------------------------------------------- creation -- */

static HWND launcher_control(HWND parent, const wchar_t *kind, const wchar_t *label,
                             DWORD style, int x, int y, int w, int h, int id, HFONT font)
{
    HWND control = CreateWindowExW(0, kind, label, WS_CHILD | WS_VISIBLE | style,
                                    x, y, w, h, parent, (HMENU)(INT_PTR)id,
                                    GetModuleHandleW(NULL), NULL);
    if (control && font) SendMessageW(control, WM_SETFONT, (WPARAM)font, TRUE);
    return control;
}

/* A control that belongs to one page (and, on BINDINGS, to one device). */
static HWND page_control(struct launcher_state *state, int page, int cond,
                         const wchar_t *kind, const wchar_t *label, DWORD style,
                         int x, int y, int w, int h, int id, HFONT font)
{
    HWND control;
    if (state->control_count >= MAX_CONTROLS) return NULL;
    control = launcher_control(state->window, kind, label, style,
                               SC(state, x), SC(state, y), SC(state, w), SC(state, h), id, font);
    if (control) {
        state->controls[state->control_count] = control;
        state->control_page[state->control_count] = (unsigned char)page;
        state->control_cond[state->control_count] = (unsigned char)cond;
        state->control_count++;
        ShowWindow(control, SW_HIDE);
    }
    return control;
}

static HWND owner_button(struct launcher_state *state, int page, int cond,
                         int x, int y, int w, int h, int id)
{
    return page_control(state, page, cond, L"BUTTON", L"", BS_OWNERDRAW | WS_TABSTOP,
                        x, y, w, h, id, state->body_font);
}

static void create_rows(struct launcher_state *state)
{
    int y[PG_COUNT], first[PG_COUNT], half[PG_COUNT], r, p;
    for (p = 0; p < PG_COUNT; p++) { y[p] = TOP_Y; first[p] = 1; half[p] = 0; }
    for (r = 0; r < ROW_COUNT; r++) {
        const struct row_def *d = &g_rows[r];
        int pg = d->page, i, n;
        if (!row_in_build(d)) continue;
        switch (d->kind) {
        case RK_HEAD:
            if (!first[pg]) y[pg] += 10;
            page_control(state, pg, COND_ALWAYS, L"STATIC", d->label, SS_NOPREFIX | SS_LEFTNOWORDWRAP,
                         CX, y[pg], CW, HEAD_H, ROW_ID(r, ROW_LABEL_PART), state->heading_font);
            y[pg] += HEAD_H + 6;
            break;
        case RK_NOTE:
            page_control(state, pg, COND_ALWAYS, L"STATIC", d->label, SS_NOPREFIX | SS_LEFTNOWORDWRAP,
                         CX, y[pg], CW, NOTE_H, ROW_ID(r, ROW_LABEL_PART), state->small_font);
            y[pg] += NOTE_H + 8;
            break;
        case RK_TOGGLE:
            owner_button(state, pg, COND_ALWAYS, CX, y[pg], CW, ROW_H, ROW_ID(r, 0));
            y[pg] += ROW_PITCH;
            break;
        case RK_BUTTON:
            owner_button(state, pg, COND_ALWAYS, CX, y[pg], 240, ROW_H, ROW_ID(r, 0));
            y[pg] += ROW_PITCH;
            break;
        case RK_HALF: {
            int w = (CW - SEG_GAP) / 2;
            if (!half[pg]) {
                owner_button(state, pg, COND_ALWAYS, CX, y[pg], w, ROW_H, ROW_ID(r, 0));
                half[pg] = 1;
            } else {
                owner_button(state, pg, COND_ALWAYS, CX + w + SEG_GAP, y[pg], w, ROW_H, ROW_ID(r, 0));
                half[pg] = 0;
                y[pg] += ROW_PITCH;
            }
            break;
        }
        case RK_CHOICE:
            page_control(state, pg, COND_ALWAYS, L"STATIC", d->label, SS_NOPREFIX | SS_CENTERIMAGE | SS_LEFTNOWORDWRAP,
                         CX, y[pg], LABEL_W, ROW_H, ROW_ID(r, ROW_LABEL_PART), state->body_font);
            n = choice_count(d);
            for (i = 0; i < n; i++) {
                int w = (CTRL_W - (n - 1) * SEG_GAP) / n;
                owner_button(state, pg, COND_ALWAYS, CTRL_X + i * (w + SEG_GAP), y[pg], w, ROW_H, ROW_ID(r, i));
            }
            y[pg] += ROW_PITCH;
            break;
        case RK_STEP:
            page_control(state, pg, COND_ALWAYS, L"STATIC", d->label, SS_NOPREFIX | SS_CENTERIMAGE | SS_LEFTNOWORDWRAP,
                         CX, y[pg], LABEL_W, ROW_H, ROW_ID(r, ROW_LABEL_PART), state->body_font);
            owner_button(state, pg, COND_ALWAYS, CTRL_X, y[pg], STEP_BTN, ROW_H, ROW_ID(r, 0));
            owner_button(state, pg, COND_ALWAYS, CTRL_X + STEP_BTN + SEG_GAP, y[pg],
                         CTRL_W - 2 * (STEP_BTN + SEG_GAP), ROW_H, ROW_ID(r, 1));
            owner_button(state, pg, COND_ALWAYS, CTRL_X + CTRL_W - STEP_BTN, y[pg], STEP_BTN, ROW_H, ROW_ID(r, 2));
            y[pg] += ROW_PITCH;
            break;
        }
        first[pg] = 0;
    }
}

static void create_bindings(struct launcher_state *state)
{
    int i, n = sl_bedit_action_count(), l, x;
    owner_button(state, PG_BINDINGS, COND_ALWAYS, CX, TOP_Y, 196, ROW_H, ID_BIND_DEVICE);
    owner_button(state, PG_BINDINGS, COND_ALWAYS, CX + 204, TOP_Y, 196, ROW_H, ID_BIND_DEVICE + 1);
    owner_button(state, PG_BINDINGS, COND_ALWAYS, CX + CW - 232, TOP_Y, 232, ROW_H, ID_BIND_RESET);
    page_control(state, PG_BINDINGS, COND_KBM, L"STATIC",
                 L"Click a slot, then press a key or mouse button. Esc cancels; Backspace or Delete empties the slot.",
                 SS_NOPREFIX | SS_LEFTNOWORDWRAP, CX, TOP_Y + 50, CW, NOTE_H, ID_BIND_HINT, state->small_font);
    page_control(state, PG_BINDINGS, COND_KBM, L"STATIC",
                 L"A key already used elsewhere moves here; the other slot is emptied.",
                 SS_NOPREFIX | SS_LEFTNOWORDWRAP, CX, TOP_Y + 50 + NOTE_H + 6, CW, NOTE_H, ID_BIND_HINT + 1, state->small_font);
    page_control(state, PG_BINDINGS, COND_PAD, L"STATIC", L"Button layout",
                 SS_NOPREFIX | SS_CENTERIMAGE | SS_LEFTNOWORDWRAP, CX, TOP_Y + 50, 140, ROW_H,
                 ID_BIND_LAYOUT_LABEL, state->body_font);
    page_control(state, PG_BINDINGS, COND_PAD, L"STATIC",
                 L"Click a slot to choose a button. Changing a slot by hand makes the layout Custom.",
                 SS_NOPREFIX | SS_LEFTNOWORDWRAP, CX, TOP_Y + 50 + ROW_H + 10, CW, NOTE_H,
                 ID_BIND_HINT + 2, state->small_font);
    x = CX + 150;
    for (l = 0; l <= SL_BUTTON_LAYOUT_CUSTOM; l++) {
        if (l < SL_BUTTON_LAYOUT_PRESETS && !sl_bindings_layout_selectable(l)) continue;
        owner_button(state, PG_BINDINGS, COND_PAD, x, TOP_Y + 50, 134, ROW_H, ID_BIND_PRESET + l);
        if (l == SL_BUTTON_LAYOUT_CUSTOM)
            EnableWindow(GetDlgItem(state->window, ID_BIND_PRESET + l), FALSE);
        x += 134 + 6;
    }
    for (i = 0; i < n; i++) {
        int col = i / 8, row = i % 8;
        int bx = CX + col * (BIND_COL_W + BIND_COL_GAP);
        int by = BIND_GRID_Y + row * BIND_ROW_PITCH;
        wchar_t label[48];
        cased(sl_bedit_action_label(i), label, 48, 1);
        page_control(state, PG_BINDINGS, COND_ALWAYS, L"STATIC", label,
                     SS_NOPREFIX | SS_CENTERIMAGE | SS_LEFTNOWORDWRAP, bx, by, BIND_LABEL_W, BIND_ROW_H,
                     ID_BIND_LABEL + i, state->small_font);
        owner_button(state, PG_BINDINGS, COND_ALWAYS, bx + BIND_LABEL_W + 4, by,
                     BIND_SLOT_W, BIND_ROW_H, ID_BIND_SLOT + i * 2);
        owner_button(state, PG_BINDINGS, COND_ALWAYS, bx + BIND_LABEL_W + 8 + BIND_SLOT_W, by,
                     BIND_SLOT_W, BIND_ROW_H, ID_BIND_SLOT + i * 2 + 1);
    }
}

/* ------------------------------------------------------------- refresh -- */

static int launcher_prefs_dirty(const struct launcher_state *state)
{
    return state->show_launcher != state->pref_loaded[0] ||
           state->check_updates != state->pref_loaded[1] ||
           state->unlock_cheats != state->pref_loaded[2] ||
           state->unlock_levels != state->pref_loaded[3];
}

static void update_status(struct launcher_state *state)
{
    wchar_t text[256];
    if (state->capturing) {
        wchar_t action[48];
        cased(sl_bindings_action_label(state->cap_action), action, 48, 1);
        swprintf(text, 256, L"Press a key or mouse button for %ls. Esc cancels.", action);
    } else if (state->update_process) {
        swprintf(text, 256, L"%ls", state->update_kind == UPD_DOWNLOADING
                 ? L"Downloading an update. Updates can cancel it."
                 : L"Checking for updates. Updates can cancel it.");
    } else if (state->message[0]) {
        swprintf(text, 256, L"%ls", state->message);
    } else if (launcher_store_dirty() || launcher_prefs_dirty(state) || launcher_save_dirty(&state->save)) {
        swprintf(text, 256, L"Unsaved changes. Play or Save keeps them.");
    } else {
        text[0] = L'\0';
    }
    if (state->status) SetWindowTextW(state->status, text);
}

static void apply_visibility(struct launcher_state *state)
{
    int i;
    for (i = 0; i < state->control_count; i++) {
        int cond = state->control_cond[i];
        int on = state->control_page[i] == state->page &&
                 (cond == COND_ALWAYS ||
                  (cond == COND_KBM && state->bind_device == SL_BIND_KBM) ||
                  (cond == COND_PAD && state->bind_device == SL_BIND_PAD));
        ShowWindow(state->controls[i], on ? SW_SHOWNA : SW_HIDE);
    }
}

static void refresh(struct launcher_state *state)
{
    int i, r;
    HWND had_focus = GetFocus();   /* disabling a control clears the focus */
    /* The recordings are listed once, and again after a share: a recording
     * made while the launcher was open is then offered without a restart.
     * The flag keeps the timer's refreshes off the disk. */
    if (!state->share_scanned) share_scan(state);
    for (r = 0; r < ROW_COUNT; r++) {
        const struct row_def *d = &g_rows[r];
        if (d->kind == RK_STEP) {
            int on = step_enabled(state, d), part;
            for (part = 0; part < 3; part++) {
                HWND c = GetDlgItem(state->window, ROW_ID(r, part));
                if (c) EnableWindow(c, on);
            }
        } else if (d->kind == RK_CHOICE) {
            int n = choice_count(d), part;
            for (part = 0; part < n; part++) {
                HWND c = GetDlgItem(state->window, ROW_ID(r, part));
                if (c) EnableWindow(c, choice_enabled(state, d, part));
            }
        } else if (IS_TOGGLE(d) || d->kind == RK_BUTTON) {
            HWND c = GetDlgItem(state->window, ROW_ID(r, 0));
            if (c) EnableWindow(c, IS_SAVE_ROW(d->setting) ? save_editable(state) : row_live(state, d));
        } else if (d->kind == RK_NOTE && (d->setting == SP_SAVE_STATUS || d->setting == SP_UPDATE_METHOD ||
                                          d->setting == SP_UPDATE_STATUS || d->setting == SP_PRESET_STATUS ||
                                          d->setting == SP_SHARE_STATUS)) {
            HWND c = GetDlgItem(state->window, ROW_ID(r, ROW_LABEL_PART));
            wchar_t text[200], was[200];
            if (d->setting == SP_SAVE_STATUS) save_status_text(state, text, 200);
            else if (d->setting == SP_PRESET_STATUS) preset_status_text(text, 200);
            else if (d->setting == SP_SHARE_STATUS) share_status_text(state, text, 200);
            else if (d->setting == SP_UPDATE_METHOD) update_method_text(state, text, 200);
            else update_status_text(state, text, 200);
            if (c && (!GetWindowTextW(c, was, 200) || wcscmp(was, text) != 0)) SetWindowTextW(c, text);
        }
    }
    /* Play waits while a Check now runs: the checker may yet start an
     * installer that replaces this copy. */
    if (state->play) EnableWindow(state->play, state->update_process == NULL);
    /* A control that became disabled under the keyboard focus (a dependent
     * row, or Check now once it is running) hands the focus on, so Tab and
     * Space keep working. */
    if (had_focus && state->window && IsChild(state->window, had_focus) && !IsWindowEnabled(had_focus)) {
        HWND next = GetNextDlgTabItem(state->window, had_focus, FALSE);
        SetFocus(next && next != had_focus && IsWindowEnabled(next) ? next : state->nav[state->page]);
    }
    for (i = 0; i < state->control_count; i++)
        if (state->control_page[i] == state->page) InvalidateRect(state->controls[i], NULL, FALSE);
    for (i = 0; i < PG_COUNT; i++) InvalidateRect(state->nav[i], NULL, FALSE);
    update_status(state);
}

static void select_page(struct launcher_state *state, int page)
{
    if (page < 0 || page >= PG_COUNT) return;
    state->capturing = 0;
    state->page = page;
    apply_visibility(state);
    refresh(state);
}

/* ------------------------------------------------------------ bindings -- */

static void set_message_stolen(struct launcher_state *state, int stolen)
{
    wchar_t action[48];
    if (stolen < 0) { state->message[0] = L'\0'; return; }
    cased(sl_bindings_action_label(stolen), action, 48, 1);
    swprintf(state->message, 200, L"Taken from %ls; that slot is now empty.", action);
}

static void bind_slot(struct launcher_state *state, int action, int slot,
                      const sl_bind_source *src)
{
    int stolen = -1;
    (void)sl_bindings_set(action, state->bind_device, slot, src, &stolen);
    set_message_stolen(state, stolen);
}

/* Windows scan code set 1 (with the extended flag) to the SDL scan code the
 * game's capture records for the same physical key - positional, so a token
 * names the same key whatever keyboard layout is active. 0 = none. */
static int sdl_scancode_from_windows(UINT scan, int extended)
{
    static const unsigned short plain[0x59] = {
        0, SDL_SCANCODE_ESCAPE, SDL_SCANCODE_1, SDL_SCANCODE_2, SDL_SCANCODE_3,
        SDL_SCANCODE_4, SDL_SCANCODE_5, SDL_SCANCODE_6, SDL_SCANCODE_7, SDL_SCANCODE_8,
        SDL_SCANCODE_9, SDL_SCANCODE_0, SDL_SCANCODE_MINUS, SDL_SCANCODE_EQUALS,
        SDL_SCANCODE_BACKSPACE, SDL_SCANCODE_TAB,
        SDL_SCANCODE_Q, SDL_SCANCODE_W, SDL_SCANCODE_E, SDL_SCANCODE_R, SDL_SCANCODE_T,
        SDL_SCANCODE_Y, SDL_SCANCODE_U, SDL_SCANCODE_I, SDL_SCANCODE_O, SDL_SCANCODE_P,
        SDL_SCANCODE_LEFTBRACKET, SDL_SCANCODE_RIGHTBRACKET, SDL_SCANCODE_RETURN,
        SDL_SCANCODE_LCTRL,
        SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_F, SDL_SCANCODE_G,
        SDL_SCANCODE_H, SDL_SCANCODE_J, SDL_SCANCODE_K, SDL_SCANCODE_L,
        SDL_SCANCODE_SEMICOLON, SDL_SCANCODE_APOSTROPHE, SDL_SCANCODE_GRAVE,
        SDL_SCANCODE_LSHIFT, SDL_SCANCODE_BACKSLASH,
        SDL_SCANCODE_Z, SDL_SCANCODE_X, SDL_SCANCODE_C, SDL_SCANCODE_V, SDL_SCANCODE_B,
        SDL_SCANCODE_N, SDL_SCANCODE_M, SDL_SCANCODE_COMMA, SDL_SCANCODE_PERIOD,
        SDL_SCANCODE_SLASH, SDL_SCANCODE_RSHIFT, SDL_SCANCODE_KP_MULTIPLY,
        SDL_SCANCODE_LALT, SDL_SCANCODE_SPACE, SDL_SCANCODE_CAPSLOCK,
        SDL_SCANCODE_F1, SDL_SCANCODE_F2, SDL_SCANCODE_F3, SDL_SCANCODE_F4,
        SDL_SCANCODE_F5, SDL_SCANCODE_F6, SDL_SCANCODE_F7, SDL_SCANCODE_F8,
        SDL_SCANCODE_F9, SDL_SCANCODE_F10, SDL_SCANCODE_NUMLOCKCLEAR,
        SDL_SCANCODE_SCROLLLOCK,
        SDL_SCANCODE_KP_7, SDL_SCANCODE_KP_8, SDL_SCANCODE_KP_9, SDL_SCANCODE_KP_MINUS,
        SDL_SCANCODE_KP_4, SDL_SCANCODE_KP_5, SDL_SCANCODE_KP_6, SDL_SCANCODE_KP_PLUS,
        SDL_SCANCODE_KP_1, SDL_SCANCODE_KP_2, SDL_SCANCODE_KP_3, SDL_SCANCODE_KP_0,
        SDL_SCANCODE_KP_PERIOD, 0, 0, SDL_SCANCODE_NONUSBACKSLASH,
        SDL_SCANCODE_F11, SDL_SCANCODE_F12
    };
    if (!extended) return scan < 0x59 ? plain[scan] : 0;
    switch (scan) {
    case 0x1C: return SDL_SCANCODE_KP_ENTER;
    case 0x1D: return SDL_SCANCODE_RCTRL;
    case 0x35: return SDL_SCANCODE_KP_DIVIDE;
    case 0x37: return SDL_SCANCODE_PRINTSCREEN;
    case 0x38: return SDL_SCANCODE_RALT;
    case 0x47: return SDL_SCANCODE_HOME;
    case 0x48: return SDL_SCANCODE_UP;
    case 0x49: return SDL_SCANCODE_PAGEUP;
    case 0x4B: return SDL_SCANCODE_LEFT;
    case 0x4D: return SDL_SCANCODE_RIGHT;
    case 0x4F: return SDL_SCANCODE_END;
    case 0x50: return SDL_SCANCODE_DOWN;
    case 0x51: return SDL_SCANCODE_PAGEDOWN;
    case 0x52: return SDL_SCANCODE_INSERT;
    case 0x53: return SDL_SCANCODE_DELETE;
    case 0x5B: return SDL_SCANCODE_LGUI;
    case 0x5C: return SDL_SCANCODE_RGUI;
    case 0x5D: return SDL_SCANCODE_APPLICATION;
    default: return 0;
    }
}

/* One message while a keyboard / mouse slot waits for its source. Returns 1
 * when the message belongs to the capture (it is then not dispatched): the
 * game's rules - Escape cancels, Backspace / Delete empty the slot, a key
 * outside the registry's table (Tab, Enter, Space, F8, F9 ...) is not a
 * binding and is ignored. */
static int capture_message(struct launcher_state *state, const MSG *m)
{
    sl_bind_source src;
    if (!state->capturing) return 0;
    if (m->hwnd != state->window && !IsChild(state->window, m->hwnd)) return 0;
    src.kind = SL_SRC_NONE; src.code = 0; src.dir = 0;
    switch (m->message) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        int sc = sdl_scancode_from_windows((UINT)((m->lParam >> 16) & 0xFF),
                                           (int)((m->lParam >> 24) & 1));
        if (sc == SDL_SCANCODE_ESCAPE) {
            state->capturing = 0;
            state->message[0] = L'\0';
            refresh(state);
            return 1;
        }
        if (sc == SDL_SCANCODE_BACKSPACE || sc == SDL_SCANCODE_DELETE) {
            state->capturing = 0;
            bind_slot(state, state->cap_action, state->cap_slot, &src);
            refresh(state);
            return 1;
        }
        src.kind = SL_SRC_KEY;
        src.code = (short)sc;
        if (sc == 0 || !sl_bindings_source_capturable(&src)) {
            swprintf(state->message, 200, L"That key can't be bound. Press another, or Esc to cancel.");
            update_status(state);
            return 1;
        }
        state->capturing = 0;
        bind_slot(state, state->cap_action, state->cap_slot, &src);
        refresh(state);
        return 1;
    }
    case WM_KEYUP: case WM_SYSKEYUP: case WM_CHAR: case WM_SYSCHAR:
        return 1;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: src.code = SDL_BUTTON_LEFT; break;
    case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: src.code = SDL_BUTTON_RIGHT; break;
    case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: src.code = SDL_BUTTON_MIDDLE; break;
    case WM_XBUTTONDOWN: case WM_XBUTTONDBLCLK:
        src.code = HIWORD(m->wParam) == XBUTTON1 ? SDL_BUTTON_X1 : SDL_BUTTON_X2;
        break;
    case WM_MOUSEWHEEL:
        src.kind = SL_SRC_WHEEL;
        src.dir = (signed char)(GET_WHEEL_DELTA_WPARAM(m->wParam) > 0 ? 1 : -1);
        state->capturing = 0;
        bind_slot(state, state->cap_action, state->cap_slot, &src);
        refresh(state);
        return 1;
    case WM_RBUTTONUP: case WM_MBUTTONUP: case WM_XBUTTONUP:
        return 1;
    default:
        return 0;
    }
    src.kind = SL_SRC_MOUSE_BUTTON;
    state->capturing = 0;
    bind_slot(state, state->cap_action, state->cap_slot, &src);
    refresh(state);
    return 1;
}

/* A controller slot: the registry's pad sources, chosen from a list (the
 * launcher reads no controller; any pad family is offered by its names). */
static void pad_slot_menu(struct launcher_state *state, HWND anchor, int action, int slot)
{
    HMENU menu = CreatePopupMenu();
    sl_bind_source all[48];
    int n = 0, code, pick;
    RECT r;
    if (!menu) return;
    for (code = 0; code < SDL_CONTROLLER_BUTTON_MAX && n < 46; code++) {
        sl_bind_source s;
        s.kind = SL_SRC_PAD_BUTTON; s.code = (short)code; s.dir = 0;
        if (sl_bindings_source_capturable(&s)) all[n++] = s;
    }
    for (code = SDL_CONTROLLER_AXIS_TRIGGERLEFT; code <= SDL_CONTROLLER_AXIS_TRIGGERRIGHT; code++) {
        sl_bind_source s;
        s.kind = SL_SRC_PAD_AXIS; s.code = (short)code; s.dir = 1;
        if (sl_bindings_source_capturable(&s)) all[n++] = s;
    }
    for (code = 0; code < n; code++) {
        wchar_t text[80];
        source_text(&all[code], text, 80);
        AppendMenuW(menu, MF_STRING |
                    (sl_bindings_source_equal(&all[code], sl_bindings_get(action, SL_BIND_PAD, slot))
                     ? MF_CHECKED : 0), (UINT_PTR)(code + 1), text);
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, 100, L"Empty this slot");
    GetWindowRect(anchor, &r);
    pick = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_NONOTIFY,
                               r.left, r.bottom, 0, state->window, NULL);
    DestroyMenu(menu);
    if (pick >= 1 && pick <= n) bind_slot(state, action, slot, &all[pick - 1]);
    else if (pick == 100) {
        sl_bind_source none = { SL_SRC_NONE, 0, 0 };
        bind_slot(state, action, slot, &none);
    }
}

/* RESET for one device. The keyboard / mouse column goes back to the
 * compiled defaults slot by slot through the registry's own set (which also
 * removes each line); the controller column takes the DEFAULT layout through
 * the registry's preset writer. Neither touches the other device. */
static void reset_device(struct launcher_state *state)
{
    int a, s;
    if (state->bind_device == SL_BIND_PAD) {
        (void)sl_bindings_layout_apply(SL_BUTTON_LAYOUT_DEFAULT);
    } else {
        for (a = 0; a < SL_ACT_COUNT; a++)
            for (s = 0; s < SL_BIND_SLOTS; s++)
                (void)sl_bindings_set(a, SL_BIND_KBM, s, sl_bindings_default(a, SL_BIND_KBM, s), NULL);
    }
    swprintf(state->message, 200, L"%ls bindings restored to their defaults.",
             state->bind_device == SL_BIND_PAD ? L"Controller" : L"Keyboard and mouse");
}

/* --------------------------------------------------------------- popups -- */

static int popup_pick(struct launcher_state *state, HWND anchor, wchar_t items[][48],
                      int count, int current)
{
    HMENU menu = CreatePopupMenu();
    RECT r;
    int i, pick;
    if (!menu) return -1;
    for (i = 0; i < count; i++)
        AppendMenuW(menu, MF_STRING | (i == current ? MF_CHECKED : 0), (UINT_PTR)(i + 1), items[i]);
    GetWindowRect(anchor, &r);
    pick = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_NONOTIFY,
                               r.left, r.bottom, 0, state->window, NULL);
    DestroyMenu(menu);
    return pick - 1;
}

static void step_value_click(struct launcher_state *state, const struct row_def *d, HWND control)
{
    static wchar_t items[SL_WINDOW_LIST_MAX + 1][48];
    int n = 0, current = -1, i, pick;
    if (d->setting == SP_RESOLUTION) {
        struct sl_window_list list;
        int mode = resolution_list(state, &list), w, h, exact = resolution_shown(state, &w, &h);
        int base = 0;
        if (mode == SL_WINDOW_FULLSCREEN) {
            swprintf(items[n++], 48, L"Desktop (%d × %d)", state->desk_w, state->desk_h);
            if (!exact) current = 0;
            base = 1;
        }
        for (i = 0; i < list.n; i++) {
            swprintf(items[n], 48, L"%d × %d", list.w[i], list.h[i]);
            if (list.w[i] == w && list.h[i] == h && (exact || mode == SL_WINDOW_WINDOWED)) current = n;
            n++;
        }
        pick = popup_pick(state, control, items, n, current);
        if (pick < 0) return;
        if (base && pick == 0) {
            sl_settings_set(SL_SET_FULLSCREEN_WIDTH, 0);
            sl_settings_set(SL_SET_FULLSCREEN_HEIGHT, 0);
        } else {
            resolution_pick(state, list.w[pick - base], list.h[pick - base]);
        }
        return;
    }
    if (d->setting == SP_RENDER_FPS) {
        int values[16], v = g_fps_first, cur = sl_settings_get(SL_SET_RENDER_FPS);
        do {
            values[n] = v;
            fps_name(v, items[n], 48);
            if (v == cur) current = n;
            n++;
            v = sl_render_fps_menu_next(v, 1);
        } while (v != g_fps_first && n < 16);
        pick = popup_pick(state, control, items, n, current);
        if (pick >= 0) sl_settings_set(SL_SET_RENDER_FPS, values[pick]);
        return;
    }
    if (d->setting == SP_STICK) {
        for (i = 0; i < SL_STICK_LAYOUT_COUNT; i++) cased(sl_stick_layout_name(i), items[i], 48, 0);
        pick = popup_pick(state, control, items, SL_STICK_LAYOUT_COUNT,
                          sl_settings_get(SL_SET_PAD_STICK_LAYOUT));
        if (pick >= 0) sl_settings_set(SL_SET_PAD_STICK_LAYOUT, pick);
        return;
    }
    if (d->setting == SP_SHARE_PICK) {
        static wchar_t runs[SHARE_MAX][48];
        if (state->share_count <= 0) return;
        for (i = 0; i < state->share_count; i++) share_run_label(state->share_runs[i], runs[i], 48);
        pick = popup_pick(state, control, runs, state->share_count, state->share_pick);
        if (pick >= 0) {
            state->share_pick = pick;
            state->share_kind = SHR_NONE;
        }
        return;
    }
    {
        POINT p;
        RECT r;
        GetCursorPos(&p);
        ScreenToClient(control, &p);
        GetClientRect(control, &r);
        if (r.right > 0) step_set_fraction(state, d, (double)p.x / (double)r.right);
    }
}

/* ---------------------------------------------------------------- saving -- */

static int save_file_path(const wchar_t *data_dir, wchar_t *path)
{
    return join(path, PATH_CAP, data_dir, L"eeprom.bin");
}

/* Could a game started now reserve this player's save (sl_save_lock.h)?
 * HELD (then released at once), BUSY (a game session holds it) or FAILED
 * (the lock cannot be made in that folder at all). */
static int save_reservation(const wchar_t *data_dir)
{
    wchar_t save[PATH_CAP];
    sl_save_lock lock;
    int r;
    if (!save_file_path(data_dir, save)) return SL_SAVE_LOCK_FAILED;
    r = sl_save_lock_acquire_w(save, 0, &lock);
    sl_save_lock_release(&lock);
    return r;
}

#define LAUNCHER_IN_USE_NOTE L"Sightline is already running with this save. Close it first, then press Play."
#define LAUNCHER_UNRESERVABLE_NOTE \
    L"Sightline cannot reserve the save in its player data folder, so a game started now " \
    L"could not keep your progress. Check that the folder exists and can be written, then press Play."

/* Every route that starts the game asks this first. A game that cannot
 * reserve its save refuses to play (sl_save_lock_refuse_session), so the
 * launcher says why and does not start one - and since no game is started,
 * the player sees one message, not the launcher's and then the game's. */
static int refuse_unusable_save(const wchar_t *data_dir)
{
    int r = save_reservation(data_dir);
    if (r == SL_SAVE_LOCK_HELD) return 0;
    if (r == SL_SAVE_LOCK_BUSY) show_info(LAUNCHER_IN_USE_NOTE);
    else error(LAUNCHER_UNRESERVABLE_NOTE);
    return r;                 /* SL_SAVE_LOCK_BUSY or SL_SAVE_LOCK_FAILED */
}

/* The edited options of a game save file, written while this launcher holds
 * the save's lock: checked, backed up in full, replaced atomically and
 * re-read (launcher_save_commit). It is the FIRST thing save_all writes, so
 * when it fails nothing else has been saved, and its messages say so. */
static int save_game_file(struct launcher_state *state, const sl_save_lock *lock)
{
    wchar_t path[PATH_CAP], backup[PATH_CAP], text[PATH_CAP + 300];
    int r;
    if (!launcher_save_dirty(&state->save)) return 1;
    if (!save_file_path(state->data_dir, path) || !launcher_save_backup_path(path, backup, PATH_CAP)) {
        error(L"Sightline could not prepare a backup of your game save, so nothing was saved.");
        return 0;
    }
    r = launcher_save_commit(&state->save, path, backup, lock);
    switch (r) {
    case LSAVE_COMMIT_OK:
        return 1;
    case LSAVE_COMMIT_CHANGED_OUTSIDE:
        launcher_save_load(&state->save, path);
        refresh(state);
        show_info(L"Your game save changed while the launcher was open, so nothing was saved. "
                  L"The launcher now shows the save as it is; make those changes again.");
        return 0;
    case LSAVE_COMMIT_BACKUP_FAILED:
        error(L"Sightline could not make a backup of your game save, so nothing was saved.");
        return 0;
    case LSAVE_COMMIT_WRITE_FAILED:
        error(L"Sightline could not write your game save. It has not been changed, and nothing else was saved.");
        return 0;
    case LSAVE_COMMIT_VERIFY_FAILED:
        swprintf(text, PATH_CAP + 300, L"Your game save did not read back as written, so nothing else was saved. "
                 L"The save as it was before is kept at:\n%ls", backup);
        error(text);
        return 0;
    default:
        error(L"Sightline will not change this game save, so nothing was saved.");
        return 0;
    }
}

/* Everything the pages changed, in ONE window during which this launcher
 * holds the save's lock (sl_save_lock.h) - so no game can start, read a stale
 * save or write over these changes until the window closes - in this order:
 *   1. the game save's options (the step with the most reasons to refuse),
 *   2. config.ini, 3. the launcher's own preferences.
 * A failure stops there; its message says what was already saved. */
static int save_all(struct launcher_state *state)
{
    wchar_t path[PATH_CAP], save[PATH_CAP];
    sl_save_lock lock;
    int wrote = 0, wrote_game = 0, r;
    lock.handle = NULL;
    if (launcher_store_dirty() || launcher_save_dirty(&state->save)) {
        if (!save_file_path(state->data_dir, save)) return 0;
        r = sl_save_lock_acquire_w(save, 0, &lock);
        if (r != SL_SAVE_LOCK_HELD || game_running()) {
            sl_save_lock_release(&lock);
            show_info(r == SL_SAVE_LOCK_FAILED
                      ? L"Sightline could not reserve your save folder for writing, so nothing was saved."
                      : L"Sightline is running. Close the game first, then save these settings here: "
                        L"the running game keeps its own copy and would replace them. Nothing was saved.");
            return 0;
        }
        wrote_game = launcher_save_dirty(&state->save);
        if (!save_game_file(state, &lock)) {
            sl_save_lock_release(&lock);
            return 0;
        }
        if (launcher_store_dirty()) {
            if (!config_path(state->data_dir, path)) {
                sl_save_lock_release(&lock);
                return 0;
            }
            r = launcher_store_commit(path);
            if (r == LAUNCHER_STORE_CHANGED_OUTSIDE) {
                sl_save_lock_release(&lock);
                if (launcher_store_load(path) == LAUNCHER_STORE_OK) {
                    if (!state->available[sl_settings_get(SL_SET_PRESENTATION)])
                        sl_settings_set(SL_SET_PRESENTATION, 0);
                }
                state->message[0] = L'\0';
                refresh(state);
                show_info(wrote_game
                          ? L"Your game save options were saved. Sightline's other settings changed while the launcher "
                            L"was open, so they were not; the launcher now shows them as they are."
                          : L"Sightline's settings changed while the launcher was open, so nothing was saved. "
                            L"The launcher now shows the current settings; make your changes again.");
                return 0;
            }
            if (r != LAUNCHER_STORE_OK) {
                sl_save_lock_release(&lock);
                error(wrote_game
                      ? L"Your game save options were saved, but Sightline could not save its other settings. "
                        L"Check your Windows user profile and try again."
                      : L"Sightline could not save the game options. Check your Windows user profile and try again.");
                return 0;
            }
        }
        sl_save_lock_release(&lock);
        wrote = 1;
    }
    if ((state->selected_height > 0 &&
         !save_preference(L"WindowHeight", (DWORD)state->selected_height)) ||
        !save_preference(L"ShowLauncher", (DWORD)state->show_launcher) ||
        !save_preference(L"UnlockCheats", (DWORD)state->unlock_cheats) ||
        !save_preference(L"UnlockLevels", (DWORD)state->unlock_levels)
#ifndef SL_PORTABLE
        || !save_preference(L"CheckUpdates", (DWORD)state->check_updates)
#endif
        ) {
        error(wrote
              ? L"Your settings were saved, but Sightline could not save the launcher's own options "
                L"(startup, updates, cheats). Check your Windows user profile and try again."
              : L"Sightline could not save the launcher options. Check your Windows user profile and try again.");
        return 0;
    }
    state->pref_loaded[0] = state->show_launcher;
    state->pref_loaded[1] = state->check_updates;
    state->pref_loaded[2] = state->unlock_cheats;
    state->pref_loaded[3] = state->unlock_levels;
    return 1;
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
/* The installed update checker (tools\update-sightline.ps1 beside this
 * program) and the Windows PowerShell that runs it. */
static int update_checker_paths(wchar_t *dir, wchar_t *shell, wchar_t *script)
{
    wchar_t system[PATH_CAP];
    return app_dir(dir, PATH_CAP) && join(script, PATH_CAP, dir, L"tools\\update-sightline.ps1") &&
           GetFileAttributesW(script) != INVALID_FILE_ATTRIBUTES &&
           GetSystemDirectoryW(system, PATH_CAP) &&
           join(shell, PATH_CAP, system, L"WindowsPowerShell\\v1.0\\powershell.exe");
}

/* Does this launcher's own file carry a valid Authenticode signature? The
 * checker installs nothing unless it does (it compares the downloaded
 * installer's publisher with this file's), so the Updates page offers its
 * controls only then. WinVerifyTrust is reached through LoadLibrary, so the
 * launcher links nothing new; revocation is not checked and nothing is
 * fetched, matching the checker's own Get-AuthenticodeSignature status test. */
static int launcher_is_signed(void)
{
    typedef LONG (WINAPI *verify_fn)(HWND, GUID *, LPVOID);
    wchar_t self[PATH_CAP];
    HMODULE lib;
    FARPROC proc;
    verify_fn verify = NULL;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    WINTRUST_FILE_INFO file;
    WINTRUST_DATA data;
    LONG result;
    DWORD n = GetModuleFileNameW(NULL, self, PATH_CAP);
    if (!n || n >= PATH_CAP) return 0;
    lib = LoadLibraryW(L"wintrust.dll");
    if (!lib) return 0;
    proc = GetProcAddress(lib, "WinVerifyTrust");
    _Static_assert(sizeof verify == sizeof proc, "Windows procedure pointer size");
    if (proc) memcpy(&verify, &proc, sizeof verify);
    if (!verify) { FreeLibrary(lib); return 0; }
    ZeroMemory(&file, sizeof file);
    file.cbStruct = sizeof file;
    file.pcwszFilePath = self;
    ZeroMemory(&data, sizeof data);
    data.cbStruct = sizeof data;
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &file;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;
    result = verify((HWND)INVALID_HANDLE_VALUE, &action, &data);
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    (void)verify((HWND)INVALID_HANDLE_VALUE, &action, &data);
    FreeLibrary(lib);
    return result == 0;
}

/* What the checker wrote to its -ResultFile: one word, then for most words
 * the version it concerns, and for "downloading" the partial file it is
 * writing ("downloading 0.6.1 C:\...\Sightline-<id>.download.exe"). Read
 * while the checker may be writing it, so a share mode that lets it write.
 * Returns the UPD_* kind, or -1 when there is nothing (yet). */
static int update_read_result(struct launcher_state *state)
{
    static const struct { const char *word; int kind; } words[] = {
        { "asking", UPD_ASKING }, { "downloading", UPD_DOWNLOADING }, { "current", UPD_CURRENT },
        { "no-installer", UPD_NO_INSTALLER }, { "declined", UPD_DECLINED },
        { "unsigned", UPD_UNSIGNED }, { "started", UPD_STARTED }, { "error", UPD_ERROR }
    };
    char text[PATH_CAP / 4];
    DWORD got = 0;
    size_t i, len;
    HANDLE h;
    if (!state->update_result[0]) return -1;
    h = CreateFileW(state->update_result, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return -1;
    if (!ReadFile(h, text, sizeof text - 1, &got, NULL)) got = 0;
    CloseHandle(h);
    text[got] = '\0';
    while (got > 0 && (text[got - 1] == '\r' || text[got - 1] == '\n' || text[got - 1] == ' ')) text[--got] = '\0';
    for (i = 0; i < sizeof words / sizeof words[0]; i++) {
        len = strlen(words[i].word);
        if (strncmp(text, words[i].word, len) == 0 && (text[len] == '\0' || text[len] == ' ')) {
            const char *v = text[len] == ' ' ? text + len + 1 : "";
            const char *rest = strchr(v, ' ');
            size_t k, vn = rest ? (size_t)(rest - v) : strlen(v);
            state->update_version[0] = L'\0';
            if (vn > 0 && vn < 16) {
                for (k = 0; k < vn && ((v[k] >= '0' && v[k] <= '9') || v[k] == '.'); k++) {}
                if (k == vn) {
                    for (k = 0; k < vn; k++) state->update_version[k] = (wchar_t)v[k];
                    state->update_version[vn] = L'\0';
                }
            }
            if (words[i].kind == UPD_DOWNLOADING && rest &&
                !MultiByteToWideChar(CP_UTF8, 0, rest + 1, -1, state->update_partial, PATH_CAP))
                state->update_partial[0] = L'\0';
            return words[i].kind;
        }
    }
    return -1;
}

/* The checker's partial download, removed when the launcher stops it
 * mid-download (the checker's own cleanup then never runs). Only a name of
 * the checker's form directly in its updates folder is ever deleted:
 * %LOCALAPPDATA%\sightline\updates\Sightline-<id>.download.exe, with
 * LOCALAPPDATA read from the environment the checker inherits. */
static int update_remove_partial(const wchar_t *partial)
{
    wchar_t local[PATH_CAP], folder[PATH_CAP];
    const wchar_t *leaf;
    size_t n, ln;
    DWORD got = GetEnvironmentVariableW(L"LOCALAPPDATA", local, PATH_CAP);
    if (!partial[0] || !got || got >= PATH_CAP || !join(folder, PATH_CAP, local, L"sightline\\updates\\"))
        return 0;
    n = wcslen(folder);
    if (_wcsnicmp(partial, folder, n) != 0) return 0;
    leaf = partial + n;
    ln = wcslen(leaf);
    if (wcschr(leaf, L'\\') || wcschr(leaf, L'/') || wcsstr(leaf, L"..") ||
        _wcsnicmp(leaf, L"Sightline-", 10) != 0 || ln <= 23 || _wcsicmp(leaf + ln - 13, L".download.exe") != 0)
        return 0;
    return DeleteFileW(partial) || GetLastError() == ERROR_FILE_NOT_FOUND;
}

/* Start the checker with -Quiet (its outcome is shown on the page, not in a
 * box of its own) and -ResultFile, a file made here; the checker writes it
 * only while it exists. Its one question - download and install a newer
 * release? - is still asked by the checker itself. */
static int update_spawn(struct launcher_state *state)
{
    wchar_t dir[PATH_CAP], shell[PATH_CAP], script[PATH_CAP], temp[MAX_PATH], command[PATH_CAP];
    STARTUPINFOW start;
    PROCESS_INFORMATION process;
    int n;
    state->update_version[0] = L'\0';
    state->update_partial[0] = L'\0';
    state->update_result[0] = L'\0';
    if (!update_checker_paths(dir, shell, script)) {
        state->update_kind = UPD_MISSING;
        return 0;
    }
    if (!GetTempPathW(MAX_PATH, temp) || !GetTempFileNameW(temp, L"slu", 0, state->update_result)) {
        state->update_result[0] = L'\0';
        state->update_kind = UPD_START_FAILED;
        return 0;
    }
    n = swprintf(command, PATH_CAP,
                 L"\"%ls\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File \"%ls\" -Quiet -ResultFile \"%ls\"",
                 shell, script, state->update_result);
    ZeroMemory(&start, sizeof start);
    ZeroMemory(&process, sizeof process);
    start.cb = sizeof start;
    start.dwFlags = STARTF_USESHOWWINDOW;
    start.wShowWindow = SW_HIDE;
    if (n < 0 || n >= PATH_CAP ||
        !CreateProcessW(shell, command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, dir, &start, &process)) {
        DeleteFileW(state->update_result);
        state->update_result[0] = L'\0';
        state->update_kind = UPD_START_FAILED;
        return 0;
    }
    CloseHandle(process.hThread);
    state->update_process = process.hProcess;
    state->update_kind = UPD_RUNNING;
    state->update_phase_since = GetTickCount();
    return 1;
}

/* Follow the phase the checker reports. Returns 1 when it changed. */
static int update_observe(struct launcher_state *state)
{
    int kind = update_read_result(state);
    if ((kind == UPD_ASKING || kind == UPD_DOWNLOADING) && kind != state->update_kind) {
        state->update_kind = kind;
        state->update_phase_since = GetTickCount();
        return 1;
    }
    return 0;
}

/* The checker has ended with `code`: what it reported decides the outcome.
 * The result file is removed. */
static void update_ended(struct launcher_state *state, DWORD code)
{
    int kind = update_read_result(state);
    CloseHandle(state->update_process);
    state->update_process = NULL;
    DeleteFileW(state->update_result);
    state->update_result[0] = L'\0';
    if (code == 10) state->update_kind = UPD_STARTED;
    else if (code != 0) state->update_kind = UPD_ERROR;
    else if (kind == UPD_CURRENT || kind == UPD_NO_INSTALLER || kind == UPD_DECLINED || kind == UPD_UNSIGNED)
        state->update_kind = kind;
    else state->update_kind = UPD_NO_RESULT;
}

/* Stop a running checker: cancelled, timed out, or the launcher closing
 * before the player accepted an update. Terminating it closes its question
 * if open and ends a download; then its report is read once more, because
 * it may have moved on (or ended on its own) meanwhile:
 *   - it ended by itself first: that exit is the outcome, as if not stopped;
 *   - it had already started a verified installer: that installer runs on
 *     (it is a separate process), and the outcome is STARTED;
 *   - it was downloading: the partial file it named is removed.
 * The wait for the terminated process is bounded. */
static void update_stop(struct launcher_state *state, int why)
{
    DWORD code = UPDATE_STOP_EXIT;
    int kind;
    if (!state->update_process) return;
    (void)TerminateProcess(state->update_process, UPDATE_STOP_EXIT);
    (void)WaitForSingleObject(state->update_process, 5000);
    if (!GetExitCodeProcess(state->update_process, &code)) code = UPDATE_STOP_EXIT;
    if (code != UPDATE_STOP_EXIT && code != STILL_ACTIVE) {
        update_ended(state, code);
        return;
    }
    kind = update_read_result(state);
    CloseHandle(state->update_process);
    state->update_process = NULL;
    DeleteFileW(state->update_result);
    state->update_result[0] = L'\0';
    if (kind == UPD_STARTED) { state->update_kind = UPD_STARTED; return; }
    if (kind == UPD_DOWNLOADING) (void)update_remove_partial(state->update_partial);
    state->update_kind = why == UPD_CANCELLED && kind == UPD_DOWNLOADING ? UPD_CANCELLED_DOWNLOAD : why;
}

/* The check on start of a launcher that is NOT shown: the game waits for it,
 * but never indefinitely - each phase has its limit, after which the
 * unaccepted check (or a stalled accepted download) is stopped and the game
 * starts. Returns 10 when a verified installer was started, else 0. */
static int run_start_check(struct launcher_state *state)
{
    if (!update_spawn(state)) return 0;
    for (;;) {
        DWORD code = 1, limit;
        if (WaitForSingleObject(state->update_process, UPDATE_POLL_MS) == WAIT_OBJECT_0) {
            if (!GetExitCodeProcess(state->update_process, &code)) code = 1;
            update_ended(state, code);
            return state->update_kind == UPD_STARTED ? 10 : 0;
        }
        (void)update_observe(state);
        limit = state->update_kind == UPD_ASKING ? g_update_ask_limit_ms
              : state->update_kind == UPD_DOWNLOADING ? g_update_download_limit_ms
              : g_update_check_limit_ms;
        if (GetTickCount() - state->update_phase_since >= limit) {
            update_stop(state, UPD_TIMED_OUT);
            return state->update_kind == UPD_STARTED ? 10 : 0;
        }
    }
}

/* ---- the launcher's window: Check now, Cancel, the check on start ---- */

static void update_check_start(struct launcher_state *state)
{
    if (state->update_process || !state->signed_copy) return;
    if (update_spawn(state) && state->window)
        SetTimer(state->window, ID_UPDATE_TIMER, UPDATE_POLL_MS, NULL);
    if (state->window) refresh(state);
}

/* An outcome reached while the window is open. STARTED closes the launcher,
 * as the check on start has always done, so the installer can replace it. */
static void update_settled(struct launcher_state *state)
{
    if (!state->window) return;
    KillTimer(state->window, ID_UPDATE_TIMER);
    refresh(state);
    if (state->update_kind == UPD_STARTED) DestroyWindow(state->window);
}

/* One timer tick: the checker's exit, its phase, and the 30 s limit on the
 * release lookup (the question and an accepted download have Cancel). */
static void update_check_poll(struct launcher_state *state)
{
    DWORD code = 1;
    if (!state->update_process) return;
    if (WaitForSingleObject(state->update_process, 0) == WAIT_OBJECT_0) {
        if (!GetExitCodeProcess(state->update_process, &code)) code = 1;
        update_ended(state, code);
        update_settled(state);
        return;
    }
    if (update_observe(state)) refresh(state);
    if (state->update_kind == UPD_RUNNING && GetTickCount() - state->update_phase_since >= g_update_check_limit_ms) {
        update_stop(state, UPD_TIMED_OUT);
        update_settled(state);
    }
}

/* Cancel check / Cancel download. */
static void update_check_cancel(struct launcher_state *state)
{
    if (!state->update_process) return;
    (void)update_observe(state);
    update_stop(state, UPD_CANCELLED);
    update_settled(state);
}

/* The launcher is closing with a check running. Before the player accepted
 * an update, the check is stopped like Cancel. After they accepted it - the
 * checker is downloading - it is let go: the checker downloads, verifies the
 * publisher and checksum, and starts the installer by itself, the handoff the
 * player asked for. Its result file is removed, and the checker writes no
 * new one (it writes only to a file that exists). */
static void update_check_close(struct launcher_state *state)
{
    if (!state->update_process) return;
    if (state->window) KillTimer(state->window, ID_UPDATE_TIMER);
    (void)update_observe(state);
    if (state->update_kind == UPD_DOWNLOADING && WaitForSingleObject(state->update_process, 0) != WAIT_OBJECT_0) {
        CloseHandle(state->update_process);
        state->update_process = NULL;
        DeleteFileW(state->update_result);
        state->update_result[0] = L'\0';
        return;
    }
    update_stop(state, UPD_CANCELLED);
}

/* The window is up: start the check on start the player opted into. */
static void launcher_opened(struct launcher_state *state)
{
    if (!state->check_on_open) return;
    state->check_on_open = 0;
    update_check_start(state);
}
#endif

static void launcher_titlebar(HWND window)
{
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (dwm) {
        typedef HRESULT (WINAPI *set_attribute)(HWND, DWORD, const void *, DWORD);
        FARPROC proc = GetProcAddress(dwm, "DwmSetWindowAttribute");
        set_attribute set = NULL;
        BOOL enabled = TRUE;
        _Static_assert(sizeof set == sizeof proc, "Windows procedure pointer size");
        if (proc) memcpy(&set, &proc, sizeof set);
        if (set) set(window, 20, &enabled, sizeof enabled);
        FreeLibrary(dwm);
    }
}

/* ---------------------------------------------------------------- drawing -- */

#define C_BG RGB(9, 10, 14)
#define C_PANEL RGB(25, 27, 35)
#define C_EDGE RGB(68, 70, 80)
#define C_YELLOW RGB(255, 216, 28)
#define C_TEXT RGB(236, 237, 241)
#define C_DIM RGB(175, 178, 190)
#define C_DARK RGB(9, 10, 14)

static void paint_box(HDC dc, const RECT *r, COLORREF fill, COLORREF edge, int radius)
{
    HBRUSH brush = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, edge);
    HGDIOBJ old_brush = SelectObject(dc, brush), old_pen = SelectObject(dc, pen);
    RoundRect(dc, r->left, r->top, r->right, r->bottom, radius, radius);
    SelectObject(dc, old_pen);
    SelectObject(dc, old_brush);
    DeleteObject(pen);
    DeleteObject(brush);
}

static int owner_active(struct launcher_state *state, int id)
{
    const struct row_def *d;
    int part = 0;
    if (id == ID_PLAY) return 1;
    if (id >= ID_NAV_BASE && id < ID_NAV_BASE + PG_COUNT) return state->page == id - ID_NAV_BASE;
    if (id == ID_BIND_DEVICE || id == ID_BIND_DEVICE + 1) return state->bind_device == id - ID_BIND_DEVICE;
    if (id >= ID_BIND_PRESET && id <= ID_BIND_PRESET + SL_BUTTON_LAYOUT_CUSTOM)
        return sl_bindings_layout_get() == id - ID_BIND_PRESET;
    if (id >= ID_BIND_SLOT && id < ID_BIND_SLOT + 64) {
        int i = (id - ID_BIND_SLOT) / 2, slot = (id - ID_BIND_SLOT) % 2;
        return state->capturing && state->cap_action == sl_bedit_action_at(i) && state->cap_slot == slot;
    }
    d = row_of(id, &part);
    if (d && d->kind == RK_CHOICE) return choice_value(state, d) == part;
    return 0;
}

static void draw_owner(const DRAWITEMSTRUCT *item, struct launcher_state *state)
{
    HDC dc = item->hDC;
    RECT r = item->rcItem, text_rect;
    int id = (int)item->CtlID, part = 0;
    const struct row_def *d = row_of(id, &part);
    int active = owner_active(state, id);
    int disabled = (item->itemState & ODS_DISABLED) != 0;
    int is_custom_tag = id == ID_BIND_PRESET + SL_BUTTON_LAYOUT_CUSTOM;
    /* A toggle is drawn as a check box with its label, not as a button. */
    int checkbox = d && IS_TOGGLE(d) && part == 0;
    COLORREF fill = active ? C_YELLOW : C_PANEL;
    COLORREF edge = active ? C_YELLOW : C_EDGE;
    COLORREF color = active ? C_DARK : C_TEXT;
    wchar_t text[160];
    double fraction = -1.0;
    HGDIOBJ old_font;
    UINT align = DT_CENTER;

    if (id >= ID_BIND_SLOT && id < ID_BIND_SLOT + 64 && !active) {
        int i = (id - ID_BIND_SLOT) / 2, slot = (id - ID_BIND_SLOT) % 2;
        if (!sl_bindings_is_default(sl_bedit_action_at(i), state->bind_device, slot)) edge = C_YELLOW;
    }
    if (disabled && !(is_custom_tag && active)) {
        /* The choice a disabled row keeps stays visible, dimmed, so it is
         * clear what turning its feature back on restores. */
        fill = active ? RGB(54, 48, 24) : RGB(19, 20, 26);
        edge = active ? RGB(110, 95, 35) : RGB(41, 42, 49);
        color = active ? RGB(165, 166, 172) : RGB(112, 115, 125);
    }
    if ((item->itemState & ODS_SELECTED) && !checkbox) fill = RGB(210, 158, 20);
    FillRect(dc, &r, state->background);
    if (!checkbox) paint_box(dc, &r, fill, edge, SC(state, 10));
    owner_text(state, id, text, 160, &fraction);
    if (fraction >= 0.0 && !disabled) {
        RECT bar = r;
        InflateRect(&bar, -SC(state, 3), -SC(state, 3));
        bar.top = bar.bottom - SC(state, 4);
        bar.right = bar.left + (LONG)((bar.right - bar.left) * fraction + 0.5);
        if (bar.right > bar.left) {
            HBRUSH b = CreateSolidBrush(RGB(150, 122, 18));
            FillRect(dc, &bar, b);
            DeleteObject(b);
        }
    }
    if (checkbox) {
        RECT box = { r.left + SC(state, 2), (r.top + r.bottom) / 2 - SC(state, 9),
                     r.left + SC(state, 20), (r.top + r.bottom) / 2 + SC(state, 9) };
        int checked = toggle_value(state, d);
        COLORREF mark = disabled ? RGB(110, 95, 35) : C_YELLOW;
        HBRUSH box_brush = CreateSolidBrush(checked ? mark : (disabled ? RGB(19, 20, 26) : C_PANEL));
        HPEN box_pen = CreatePen(PS_SOLID, 1, disabled ? RGB(70, 72, 80) : C_YELLOW);
        HGDIOBJ ob = SelectObject(dc, box_brush), op = SelectObject(dc, box_pen);
        Rectangle(dc, box.left, box.top, box.right, box.bottom);
        if (checked) {
            HPEN check_pen = CreatePen(PS_SOLID, SC(state, 2), C_DARK);
            SelectObject(dc, check_pen);
            MoveToEx(dc, box.left + SC(state, 4), box.top + SC(state, 9), NULL);
            LineTo(dc, box.left + SC(state, 8), box.top + SC(state, 13));
            LineTo(dc, box.left + SC(state, 15), box.top + SC(state, 5));
            SelectObject(dc, box_pen);
            DeleteObject(check_pen);
        }
        SelectObject(dc, op);
        SelectObject(dc, ob);
        DeleteObject(box_pen);
        DeleteObject(box_brush);
        align = DT_LEFT;
    }
    if (id >= ID_NAV_BASE && id < ID_NAV_BASE + PG_COUNT) align = DT_LEFT;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    old_font = SelectObject(dc, owner_font(state, id));
    text_rect = r;
    text_rect.left += owner_inset_left(state, id);
    text_rect.right -= owner_inset_right(state, id);
    DrawTextW(dc, text, -1, &text_rect, align | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    if ((item->itemState & ODS_FOCUS) && checkbox) {
        /* a check box shows the focus around its label, as Windows does */
        RECT label = text_rect;
        DrawTextW(dc, text, -1, &label, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_CALCRECT);
        label.left -= SC(state, 4);
        label.right = label.right + SC(state, 4) < r.right ? label.right + SC(state, 4) : r.right;
        label.top = r.top + SC(state, 4);
        label.bottom = r.bottom - SC(state, 4);
        DrawFocusRect(dc, &label);
    }
    SelectObject(dc, old_font);
    if ((item->itemState & ODS_FOCUS) && !checkbox) {
        InflateRect(&r, -SC(state, 4), -SC(state, 4));
        DrawFocusRect(dc, &r);
    }
}

/* ------------------------------------------------------------- commands -- */

static void on_command(struct launcher_state *state, int id, HWND control)
{
    const struct row_def *d;
    int part = 0;
    if (id >= ID_NAV_BASE && id < ID_NAV_BASE + PG_COUNT) {
        select_page(state, id - ID_NAV_BASE);
        return;
    }
    if (id == ID_BIND_DEVICE || id == ID_BIND_DEVICE + 1) {
        state->bind_device = id - ID_BIND_DEVICE;
        state->capturing = 0;
        state->message[0] = L'\0';
        apply_visibility(state);
        refresh(state);
        return;
    }
    if (id == ID_BIND_RESET) {
        state->capturing = 0;
        reset_device(state);
        refresh(state);
        return;
    }
    if (id >= ID_BIND_PRESET && id < ID_BIND_PRESET + SL_BUTTON_LAYOUT_PRESETS) {
        (void)sl_bindings_layout_apply(id - ID_BIND_PRESET);
        state->message[0] = L'\0';
        refresh(state);
        return;
    }
    if (id >= ID_BIND_SLOT && id < ID_BIND_SLOT + 2 * sl_bedit_action_count()) {
        int i = (id - ID_BIND_SLOT) / 2, slot = (id - ID_BIND_SLOT) % 2;
        int action = sl_bedit_action_at(i);
        state->message[0] = L'\0';
        if (state->bind_device == SL_BIND_PAD) {
            state->capturing = 0;
            pad_slot_menu(state, control, action, slot);
        } else if (state->capturing && state->cap_action == action && state->cap_slot == slot) {
            state->capturing = 0;
        } else {
            state->capturing = 1;
            state->cap_action = action;
            state->cap_slot = slot;
        }
        refresh(state);
        return;
    }
    d = row_of(id, &part);
    if (!d) return;
    state->message[0] = L'\0';
    switch (d->kind) {
    case RK_TOGGLE:
    case RK_HALF:
        toggle_flip(state, d);
        break;
    case RK_CHOICE:
        choice_set(state, d, part);
        break;
    case RK_STEP:
        if (part == 1) step_value_click(state, d, control);
        else step_move(state, d, part == 0 ? -1 : 1);
        break;
    case RK_BUTTON:
        if (d->setting == SP_CRASH) {
            wchar_t folder[PATH_CAP];
            if (!join(folder, PATH_CAP, state->data_dir, L"crashes") ||
                (!CreateDirectoryW(folder, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) ||
                (INT_PTR)ShellExecuteW(state->window, L"open", folder, NULL, NULL, SW_SHOWNORMAL) <= 32)
                error(L"Sightline could not open the local crash reports folder.");
        } else if (d->setting == SP_RELEASES) {
            if ((INT_PTR)launcher_open_url(state->window, L"open", SL_RELEASES_URL, NULL, NULL, SW_SHOWNORMAL) <= 32)
                error(L"Sightline could not open the releases page. Visit github.com/mscrnt/Sightline/releases "
                      L"in a web browser.");
        } else if (d->setting == SP_SHARE_NOW) {
            if (row_live(state, d)) {
                share_start(state);
                /* The outcome is the row's own note, so the window says what
                 * happened without a dialog to dismiss; the folder button is
                 * next to it. */
                refresh(state);
            }
        } else if (d->setting == SP_SHARE_OPEN) {
            static wchar_t folder[PATH_CAP];
            if (!share_out_dir(state, folder) ||
                (INT_PTR)ShellExecuteW(state->window, L"open", folder, NULL, NULL, SW_SHOWNORMAL) <= 32)
                error(L"Sightline could not open the local folder it writes shareable copies to.");
#ifndef SL_PORTABLE
        } else if (d->setting == SP_CHECK_NOW) {
            if (state->update_process) update_check_cancel(state);
            else if (row_live(state, d)) update_check_start(state);
#endif
        }
        return;
    default:
        return;
    }
    refresh(state);
}

static LRESULT CALLBACK launcher_proc(HWND window, UINT message,
                                       WPARAM wparam, LPARAM lparam)
{
    struct launcher_state *state = (struct launcher_state *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (message == WM_CREATE) {
        CREATESTRUCTW *created = (CREATESTRUCTW *)lparam;
        int i;
        state = (struct launcher_state *)created->lpCreateParams;
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)state);
        state->window = window;
        state->background = CreateSolidBrush(C_BG);
        state->heading_font = CreateFontW(-SC(state, 19), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                          DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        state->body_font = CreateFontW(-SC(state, 15), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                       DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        state->small_font = CreateFontW(-SC(state, 13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                        DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        state->slot_font = CreateFontW(-SC(state, 12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                       DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        load_launcher_banner(state);
        launcher_titlebar(window);
        for (i = 0; i < PG_COUNT; i++)
            state->nav[i] = launcher_control(window, L"BUTTON", L"", BS_OWNERDRAW | WS_TABSTOP,
                                             SC(state, NAV_X), SC(state, NAV_Y + i * NAV_PITCH),
                                             SC(state, NAV_W), SC(state, NAV_H), ID_NAV_BASE + i,
                                             state->body_font);
        create_rows(state);
        create_bindings(state);
        state->status = launcher_control(window, L"STATIC", L"", SS_NOPREFIX | SS_CENTERIMAGE | SS_LEFTNOWORDWRAP,
                                         SC(state, CX), SC(state, FOOT_Y), SC(state, 400), SC(state, FOOT_H),
                                         ID_STATUS, state->small_font);
        launcher_control(window, L"BUTTON", L"", BS_OWNERDRAW | WS_TABSTOP,
                         SC(state, 644), SC(state, FOOT_Y), SC(state, 88), SC(state, FOOT_H),
                         ID_CANCEL, state->body_font);
        launcher_control(window, L"BUTTON", L"", BS_OWNERDRAW | WS_TABSTOP,
                         SC(state, 740), SC(state, FOOT_Y), SC(state, 88), SC(state, FOOT_H),
                         ID_SAVE, state->body_font);
        state->play = launcher_control(window, L"BUTTON", L"", BS_OWNERDRAW | WS_TABSTOP,
                                       SC(state, 836), SC(state, FOOT_Y), SC(state, 100), SC(state, FOOT_H),
                                       ID_PLAY, state->heading_font);
        state->page = PG_PLAY;
        if (game_running()) swprintf(state->message, 200, L"%ls", LAUNCHER_RUNNING_NOTE);
        apply_visibility(state);
        refresh(state);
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
                GdipSetInterpolationMode(graphics, InterpolationModeHighQualityBicubic);
                GdipDrawImageRectI(graphics, state->banner, SC(state, 24), SC(state, 22),
                                   SC(state, 304), SC(state, 36));
                GdipDeleteGraphics(graphics);
            }
        } else {
            DrawIconEx(dc, SC(state, 24), SC(state, 16), LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1)),
                       SC(state, 48), SC(state, 48), 0, NULL, DI_NORMAL);
        }
        pen = CreatePen(PS_SOLID, 1, RGB(65, 57, 32));
        old_pen = SelectObject(dc, pen);
        MoveToEx(dc, SC(state, 24), SC(state, FOOT_LINE), NULL);
        LineTo(dc, SC(state, CX + CW), SC(state, FOOT_LINE));
        MoveToEx(dc, SC(state, CX - 12), SC(state, TOP_Y), NULL);
        LineTo(dc, SC(state, CX - 12), SC(state, FOOT_LINE - 12));
        SelectObject(dc, old_pen);
        DeleteObject(pen);
        EndPaint(window, &paint);
        return 0;
    }
    if (message == WM_CTLCOLORSTATIC && state) {
        HDC dc = (HDC)wparam;
        int id = GetDlgCtrlID((HWND)lparam), part = 0;
        const struct row_def *d = row_of(id, &part);
        COLORREF color = C_TEXT;
        if (d && d->kind == RK_HEAD) color = C_YELLOW;
        else if ((d && d->kind == RK_NOTE) || (id >= ID_BIND_HINT && id <= ID_BIND_HINT + 2) ||
                 id == ID_STATUS) color = C_DIM;
        /* the label of a row that is disabled is dimmed with it */
        else if (d && ((d->kind == RK_STEP && !step_enabled(state, d)) ||
                       (d->kind == RK_CHOICE && (!row_live(state, d) ||
                        (IS_SAVE_ROW(d->setting) && d->setting != SP_SAVE_FILE && !save_editable(state))))))
            color = RGB(112, 115, 125);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, color);
        return (LRESULT)state->background;
    }
    if (message == WM_DRAWITEM && state) {
        const DRAWITEMSTRUCT *item = (const DRAWITEMSTRUCT *)lparam;
        if (item->CtlType == ODT_BUTTON) {
            draw_owner(item, state);
            return TRUE;
        }
    }
#ifndef SL_PORTABLE
    if (message == WM_TIMER && state && wparam == ID_UPDATE_TIMER) {
        update_check_poll(state);
        return 0;
    }
#endif
    if (message == WM_ACTIVATE && state && LOWORD(wparam) == WA_INACTIVE && state->capturing) {
        state->capturing = 0;
        refresh(state);
    }
    if (message == WM_COMMAND && state) {
        int id = LOWORD(wparam);
        if (id == ID_PLAY) {
            state->capturing = 0;
            if (state->update_process) return 0;
            if (refuse_unusable_save(state->data_dir)) return 0;
            if (!save_all(state)) return 0;
            state->result = 1;
            /* Keep the launcher foreground until the child has been created.
             * Windows then permits the child to claim focus at window show. */
            PostQuitMessage(0);
            return 0;
        }
        if (id == ID_SAVE) {
            state->capturing = 0;
            if (save_all(state)) swprintf(state->message, 200, L"%ls", LAUNCHER_SAVED_NOTE);
            refresh(state);
            return 0;
        }
        if (id == ID_CANCEL) { DestroyWindow(window); return 0; }
        on_command(state, id, (HWND)lparam);
        return 0;
    }
    if (message == WM_CLOSE) {
        if (state && (launcher_store_dirty() || launcher_prefs_dirty(state) ||
                      launcher_save_dirty(&state->save)) &&
            launcher_message_box(window, L"Close the launcher without saving your changes?", L"Sightline",
                                 MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
            return 0;
        DestroyWindow(window);
        return 0;
    }
    if (message == WM_DESTROY) {
        if (state) {
#ifndef SL_PORTABLE
            update_check_close(state);
#endif
            state->window = NULL;
            if (state->banner) GdipDisposeImage(state->banner);
            if (state->banner_stream) state->banner_stream->lpVtbl->Release(state->banner_stream);
            if (state->gdiplus_token) GdiplusShutdown(state->gdiplus_token);
            if (state->heading_font) DeleteObject(state->heading_font);
            if (state->body_font) DeleteObject(state->body_font);
            if (state->small_font) DeleteObject(state->small_font);
            if (state->slot_font) DeleteObject(state->slot_font);
            if (state->background) DeleteObject(state->background);
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

/* WS_CLIPCHILDREN: the window's own paint (the background, the banner, the
 * rules) never draws over the controls on top of it. */
#define LAUNCHER_STYLE (WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN)
#define LAUNCHER_EXSTYLE WS_EX_CONTROLPARENT

/* The layout's scale: the display's DPI, lowered only as far as needed for
 * the whole window to fit the work area (a small screen at a large scale). */
static int launcher_fit_dpi(int dpi, int work_w, int work_h)
{
    if (dpi < 96) dpi = 96;
    for (; dpi > 80; dpi--) {
        RECT r = { 0, 0, MulDiv(UI_W, dpi, 96), MulDiv(UI_H, dpi, 96) };
        AdjustWindowRectEx(&r, LAUNCHER_STYLE, FALSE, LAUNCHER_EXSTYLE);
        if (r.right - r.left <= work_w && r.bottom - r.top <= work_h) break;
    }
    return dpi;
}

static int launcher_ui_dpi(void)
{
    HDC dc = GetDC(NULL);
    int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSY) : 96;
    RECT work;
    if (dc) ReleaseDC(NULL, dc);
    if (dpi < 96) dpi = 96;
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) return dpi;
    return launcher_fit_dpi(dpi, work.right - work.left, work.bottom - work.top);
}

static HWND create_launcher_window(struct launcher_state *state)
{
    WNDCLASSW cls;
    RECT size;
    RECT work;
    int x, y, width, height;
    ZeroMemory(&cls, sizeof cls);
    cls.lpfnWndProc = launcher_proc;
    cls.hInstance = GetModuleHandleW(NULL);
    cls.hIcon = LoadIconW(cls.hInstance, MAKEINTRESOURCEW(1));
    cls.hCursor = LoadCursorW(NULL, IDC_ARROW);
    cls.hbrBackground = NULL;
    cls.lpszClassName = L"SightlineLauncher";
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return NULL;
    if (state->ui_dpi <= 0) state->ui_dpi = launcher_ui_dpi();
    size.left = 0; size.top = 0;
    size.right = SC(state, UI_W); size.bottom = SC(state, UI_H);
    AdjustWindowRectEx(&size, LAUNCHER_STYLE, FALSE, LAUNCHER_EXSTYLE);
    width = size.right - size.left;
    height = size.bottom - size.top;
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
        work.left = work.top = 0;
        work.right = GetSystemMetrics(SM_CXSCREEN);
        work.bottom = GetSystemMetrics(SM_CYSCREEN);
    }
    x = work.left + (work.right - work.left - width) / 2;
    y = work.top + (work.bottom - work.top - height) / 2;
    if (x < work.left) x = work.left;
    if (y < work.top) y = work.top;
    return CreateWindowExW(LAUNCHER_EXSTYLE, cls.lpszClassName, L"Sightline Launcher",
                           LAUNCHER_STYLE, x, y, width, height, NULL, NULL, cls.hInstance, state);
}

static int show_launcher(struct launcher_state *state)
{
    HWND window;
    MSG message;
    window = create_launcher_window(state);
    if (!window) return 0;
    ShowWindow(window, SW_SHOWNORMAL);
    UpdateWindow(window);
#ifndef SL_PORTABLE
    launcher_opened(state);
#endif
    while (GetMessageW(&message, NULL, 0, 0) > 0) {
        if (state->window && capture_message(state, &message)) continue;
        if (!state->window || !IsDialogMessageW(state->window, &message)) {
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

static void load_game_save(struct launcher_state *s)
{
    wchar_t path[PATH_CAP];
    int f;
    if (save_file_path(s->data_dir, path)) (void)launcher_save_load(&s->save, path);
    s->save_file = 0;
    for (f = 0; f < LSAVE_FILES; f++)
        if (s->save.result == LSAVE_LOADED && s->save.state[f] == LSAVE_FILE_READY) {
            s->save_file = f;
            break;
        }
}

/* Read the launcher's own preferences and the game's config into state. */
static int load_launcher_state(struct launcher_state *launcher)
{
    wchar_t path[PATH_CAP];
    DWORD height = read_preference(L"WindowHeight", 720);
    int r;
    launcher->selected_height = height >= SL_WINDOW_MIN_H && height <= SL_WINDOW_SIZE_MAX ? (int)height : 720;
    launcher->show_launcher = read_preference(L"ShowLauncher", 1) != 0;
    launcher->unlock_cheats = read_preference(L"UnlockCheats", 0) != 0;
    launcher->unlock_levels = read_preference(L"UnlockLevels", 0) != 0;
#ifndef SL_PORTABLE
    launcher->check_updates = read_preference(L"CheckUpdates", 0) != 0;
    launcher->signed_copy = launcher_is_signed();
#endif
    launcher->pref_loaded[0] = launcher->show_launcher;
    launcher->pref_loaded[1] = launcher->check_updates;
    launcher->pref_loaded[2] = launcher->unlock_cheats;
    launcher->pref_loaded[3] = launcher->unlock_levels;
    detect_presentations(launcher);
    read_display(launcher);
    if (!config_path(launcher->data_dir, path)) return LAUNCHER_STORE_READ_FAILED;
    r = launcher_store_load(path);
    if (r != LAUNCHER_STORE_OK) return r;
    /* An artwork set that is no longer prepared cannot be started; the
     * launcher selects ORIGINAL, as it always has, and writes that only if
     * the player saves. */
    if (!launcher->available[sl_settings_get(SL_SET_PRESENTATION)])
        sl_settings_set(SL_SET_PRESENTATION, 0);
    /* The game save is read for the Save Files page; a missing or damaged
     * one leaves that page read-only and is never created or repaired here. */
    load_game_save(launcher);
    return LAUNCHER_STORE_OK;
}

static void make_dpi_aware(void)
{
    /* System-DPI aware: the layout is drawn at the display's scale instead
     * of being stretched as a bitmap. User32 has had the call since Vista. */
    (void)SetProcessDPIAware();
}

/* Start the game with the NUL device as its standard handles.
 *
 * sightline-game.exe is a console program. Started with CREATE_NO_WINDOW and
 * no handles of its own, it is given a console that has no window, and every
 * line it writes to stderr becomes a synchronous write to that console, which
 * nobody can read. Measured on Windows 11 with the x64 build: a 38-character
 * line cost 1.2 ms and a 653-character one 26 ms, against microseconds to
 * NUL. The XBLA Dam load writes about 40 such lines inside its first frame,
 * so that frame took 0.62 s instead of 0.32 s; the game's own CPU time was
 * the same either way. Original and Community HD write few lines there and
 * barely changed.
 *
 * NUL is a character device, so the game's isatty(2) test (sl_run_open in
 * src/platform/sl_main.c) still takes stderr into a recorded playthrough's
 * run log. Only the NUL handle is inherited (PROC_THREAD_ATTRIBUTE_HANDLE_LIST),
 * not every inheritable handle the launcher holds. If any step fails, the
 * game is started as before, with the windowless console.
 *
 * CreateProcessW may modify the command-line buffer it is given, so the NUL
 * attempt runs on a private copy and the caller's buffer reaches only the
 * fallback: whatever the first call did, the fallback starts the game with
 * the original command line. optionstest.c checks this with a stand-in that
 * rewrites the first call's buffer and fails it. */
static BOOL start_game(const wchar_t *game, wchar_t *command_line,
                       const wchar_t *dir, PROCESS_INFORMATION *process)
{
    SECURITY_ATTRIBUTES inheritable;
    STARTUPINFOEXW extended;
    STARTUPINFOW start;
    LPPROC_THREAD_ATTRIBUTE_LIST list = NULL;
    SIZE_T size = 0;
    size_t chars = wcslen(command_line) + 1;
    wchar_t *attempt = NULL;
    HANDLE nul;
    BOOL started = FALSE;

    ZeroMemory(&inheritable, sizeof inheritable);
    inheritable.nLength = sizeof inheritable;
    inheritable.bInheritHandle = TRUE;
    nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE,
                      FILE_SHARE_READ | FILE_SHARE_WRITE, &inheritable,
                      OPEN_EXISTING, 0, NULL);
    if (nul != INVALID_HANDLE_VALUE) {
        attempt = (wchar_t *) HeapAlloc(GetProcessHeap(), 0, chars * sizeof *attempt);
        (void) InitializeProcThreadAttributeList(NULL, 1, 0, &size);
        if (size) list = (LPPROC_THREAD_ATTRIBUTE_LIST) HeapAlloc(GetProcessHeap(), 0, size);
        if (attempt && list && InitializeProcThreadAttributeList(list, 1, 0, &size)) {
            memcpy(attempt, command_line, chars * sizeof *attempt);
            if (UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                          &nul, sizeof nul, NULL, NULL)) {
                ZeroMemory(&extended, sizeof extended);
                ZeroMemory(process, sizeof *process);
                extended.StartupInfo.cb = sizeof extended;
                extended.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
                extended.StartupInfo.hStdInput = nul;
                extended.StartupInfo.hStdOutput = nul;
                extended.StartupInfo.hStdError = nul;
                extended.lpAttributeList = list;
                started = CreateProcessW(game, attempt, NULL, NULL, TRUE,
                                         CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                                         NULL, dir, &extended.StartupInfo, process);
            }
            DeleteProcThreadAttributeList(list);
        }
        if (list) HeapFree(GetProcessHeap(), 0, list);
        if (attempt) HeapFree(GetProcessHeap(), 0, attempt);
        CloseHandle(nul);
    }
    if (started) return TRUE;
    ZeroMemory(&start, sizeof start);
    ZeroMemory(process, sizeof *process);
    start.cb = sizeof start;
    return CreateProcessW(game, command_line, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                          NULL, dir, &start, process);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR command, int show)
{
    wchar_t dir[PATH_CAP], data_dir[PATH_CAP], game[PATH_CAP], save[PATH_CAP];
    wchar_t path[PATH_CAP], command_line[PATH_CAP];
    PROCESS_INFORMATION process;
    int argc = 0, force_pick = 0, force_settings = 0, have_path = 0;
    static struct launcher_state launcher;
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
    make_dpi_aware();
    if (argc == 2 && wcscmp(argv[1], L"--change-rom") == 0) force_pick = 1;
    else if (argc == 2 && wcscmp(argv[1], L"--settings") == 0) force_settings = 1;
    else if (argc != 1) {
        LocalFree(argv);
        error(L"Sightline does not recognize that launch option.");
        return 2;
    }
    if (argc == 1) {
        wchar_t self[PATH_CAP];
        DWORD length = GetModuleFileNameW(NULL, self, PATH_CAP);
        if (length > 0 && length < PATH_CAP) {
            const wchar_t *leaf = wcsrchr(self, L'\\');
            if (leaf != NULL && _wcsicmp(leaf + 1,
                                         L"Sightline Launcher.exe") == 0)
                force_settings = 1;
        }
    }
    LocalFree(argv);
    if (!app_dir(dir, PATH_CAP) || !player_dir(data_dir, PATH_CAP) ||
        !join(game, PATH_CAP, dir, SL_GAME_IMAGE) ||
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
    wcscpy(launcher.data_dir, data_dir);
    {
        int r = load_launcher_state(&launcher);
        if (r != LAUNCHER_STORE_OK) {
            error(r == LAUNCHER_STORE_TOO_LARGE
                  ? L"Sightline's settings file is larger than the launcher reads. Check the settings file in your Windows game data folder."
                  : L"Sightline could not read your saved game options. Check the settings file in your Windows game data folder.");
            return 2;
        }
    }
#ifndef SL_PORTABLE
    /* The opted-in check on start (an unsigned copy cannot update, so it is
     * not run there). With the launcher shown it runs in the background once
     * the window is up, with Cancel; otherwise the game waits for it, within
     * each phase's limit (run_start_check). Either way an installer starts
     * only after the checker's own question, signature and checksum. */
    if (launcher.check_updates && launcher.signed_copy) {
        if (force_settings || launcher.show_launcher) launcher.check_on_open = 1;
        else if (run_start_check(&launcher) == 10) return 0;
    }
#endif
    if ((force_settings || launcher.show_launcher) &&
        !show_launcher(&launcher)) return 0;
    {
        wchar_t window_size[32];
        int w, h;
        launch_size(&launcher, &w, &h);
        swprintf(window_size, 32, L"%dx%d", w, h);
        if (!SetEnvironmentVariableW(L"SL_WINDOW_SIZE", window_size)) {
            error(L"Sightline could not prepare its window size.");
            if (launcher.window) DestroyWindow(launcher.window);
            return 2;
        }
    }
    if (!SetEnvironmentVariableW(L"SL_ROM", path) ||
        !SetEnvironmentVariableW(L"SL_UNLOCK_ALL_CHEATS", launcher.unlock_cheats ? L"1" : L"0") ||
        !SetEnvironmentVariableW(L"SL_UNLOCK_ALL_LEVELS", launcher.unlock_levels ? L"1" : L"0") ||
        !SetEnvironmentVariableW(L"SL_WINDOW", L"1") ||
        !SetEnvironmentVariableW(L"SL_EEPROM_RW", save) ||
        !SetEnvironmentVariableW(L"SL_RUN", launcher.record_playthrough ? L"1" : L"0") ||
        !SetEnvironmentVariableW(L"SL_RUN_TRACE", launcher.record_playthrough ? L"1" : L"0")) {
        error(L"Sightline could not prepare its launch settings.");
        if (launcher.window) DestroyWindow(launcher.window);
        return 2;
    }
    if (launcher.record_playthrough) {
        if (!join(command_line, PATH_CAP, data_dir, L"runs") ||
            !SetEnvironmentVariableW(L"SL_RUN_DIR", command_line)) {
            error(L"Sightline could not prepare the playthrough folder.");
            if (launcher.window) DestroyWindow(launcher.window);
            return 2;
        }
    }
    /* The crash report folder, beside the player's other data. A folder that
     * cannot be made - a portable copy unpacked somewhere read-only, say -
     * is NOT a reason to refuse to start the game: SL_CRASH_DIR is simply
     * left unset and the game falls back to the per-user location it uses
     * when it is started without this launcher at all. Reports are always
     * local either way; nothing is ever uploaded. */
    if (join(command_line, PATH_CAP, data_dir, L"crashes") &&
        (CreateDirectoryW(command_line, NULL) ||
         GetLastError() == ERROR_ALREADY_EXISTS) &&
        GetFileAttributesW(command_line) != INVALID_FILE_ATTRIBUTES &&
        (GetFileAttributesW(command_line) & FILE_ATTRIBUTE_DIRECTORY)) {
        (void) SetEnvironmentVariableW(L"SL_CRASH_DIR", command_line);
    }
    if (!prepare_player_environment(data_dir)) {
        error(L"Sightline could not prepare its player data folder.");
        if (launcher.window) DestroyWindow(launcher.window);
        return 2;
    }
    {
        int written = swprintf(command_line, PATH_CAP, L"\"%ls\"", game);
        if (written < 0 || written >= PATH_CAP) {
            if (launcher.window) DestroyWindow(launcher.window);
            return 2;
        }
    }
    {
        int refused = refuse_unusable_save(data_dir);
        if (refused) {
            if (launcher.window) DestroyWindow(launcher.window);
            /* A running game is an ordinary state; an unusable folder is a
             * failure, reported like the other launch-preparation ones. */
            return refused == SL_SAVE_LOCK_BUSY ? 0 : 2;
        }
    }
    if (!start_game(game, command_line, dir, &process)) {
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
