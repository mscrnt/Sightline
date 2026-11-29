/* Isolated checks for the launcher's player-config and asset readiness rules.
 * Includes the implementation so the static file helpers can be exercised
 * without running the game or touching the real Windows player directory. */
#define wWinMain launcher_program_entry
#include "sightline_launcher.c"

static int put_file(const wchar_t *path, const void *bytes, DWORD size)
{
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD written;
    int ok;
    if (h == INVALID_HANDLE_VALUE) return 0;
    ok = WriteFile(h, bytes, size, &written, NULL) && written == size;
    CloseHandle(h);
    return ok;
}

static int label_fits(HDC dc, HFONT font, const wchar_t *label, int width)
{
    SIZE extent;
    HGDIOBJ previous = SelectObject(dc, font);
    int ok = GetTextExtentPoint32W(dc, label, (int)wcslen(label), &extent) &&
             extent.cx <= width;
    SelectObject(dc, previous);
    return ok;
}

int main(int argc, char **argv)
{
    struct launcher_state state = {0};
    wchar_t config[PATH_CAP], root[PATH_CAP], path[PATH_CAP];
    char after[65536];
    DWORD length;
    HDC dc;
    HFONT body, small;
    const char input[] = "version=1\r\nbind.fire.kbm.1=mouse1\r\ncustom=value\r\n"
                         "presentation=2\r\nsprint_enabled=1\r\noptimized_rendering=0\r\n"
                         "window_mode=2\r\naspect_ratio=3\r\nwindow_width=1680\r\nwindow_height=720\r\n";
    const char asset[] = {'S','L','T','X',1,0,0,0,1,2,3,4,5,6,7,8,
                          9,10,11,12,13,14,15,16,17,18,19,20,21};
    if (argc != 2 || !MultiByteToWideChar(CP_UTF8, 0, argv[1], -1,
                                           state.data_dir, PATH_CAP)) return 2;
    if (!config_path(state.data_dir, config) ||
        !put_file(config, input, (DWORD)strlen(input))) return 3;
    detect_presentations(&state);
    if (!state.available[0] || state.available[1] || state.available[2]) return 4;
    if (!load_game_options(&state) || state.presentation != 0 ||
        state.sprint != 1 || state.optimized != 0 ||
        state.window_mode != 2 || state.aspect != 3 ||
        state.window_width != 1680 || state.window_height != 720 ||
        state.selected_height != 720 ||
        window_width_for_aspect(720, 0) != 960 ||
        window_width_for_aspect(720, 1) != 1280 ||
        window_width_for_aspect(720, 2) != 2560 ||
        window_width_for_aspect(720, 3) != 1680) return 5;
    state.sprint = 0;
    state.show_fps = 1;
    if (!save_game_options(&state) ||
        !read_config_text(config, after, sizeof after, &length)) return 6;
    if (!strstr(after, "bind.fire.kbm.1=mouse1\r\n") ||
        !strstr(after, "custom=value\r\n") ||
        config_value(after, "presentation", -1, 0, 2) != 0 ||
        config_value(after, "window_mode", -1, 0, 2) != 2 ||
        config_value(after, "aspect_ratio", -1, 0, 3) != 3 ||
        config_value(after, "window_width", -1, 0, 16384) != 1680 ||
        config_value(after, "window_height", -1, 0, 16384) != 720 ||
        config_value(after, "sprint_enabled", -1, 0, 1) != 0 ||
        config_value(after, "show_fps", -1, 0, 1) != 1) return 7;
    if (!join(root, PATH_CAP, state.data_dir, L"assets\\texpacks\\community")) return 8;
    if (!join(path, PATH_CAP, state.data_dir, L"assets")) return 8;
    CreateDirectoryW(path, NULL);
    if (!join(path, PATH_CAP, state.data_dir, L"assets\\texpacks")) return 8;
    CreateDirectoryW(path, NULL);
    CreateDirectoryW(root, NULL);
    if (!join(path, PATH_CAP, root, L"0014.sltx") ||
        !put_file(path, asset, sizeof asset)) return 9;
    detect_presentations(&state);
    if (!state.available[1] || state.available[2]) return 10;
    dc = GetDC(NULL);
    body = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    small = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                        DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    if (!dc || !body || !small ||
        !label_fits(dc, body, L"Community HD", 140) ||
        !label_fits(dc, body, L"Borderless", 140) ||
        !label_fits(dc, body, L"Enhanced world detail", 182) ||
        !label_fits(dc, body, L"Optimized Rendering", 182) ||
        !label_fits(dc, body, L"Show this launcher when Sightline starts", 436) ||
        !label_fits(dc, body, L"Check for updates on start", 298) ||
        !label_fits(dc, small, L"Only prepared artwork can be selected.", 496) ||
        !label_fits(dc, small, L"Dimmed sizes won't fit. Borderless uses the desktop resolution.", 496)) return 11;
    DeleteObject(body);
    DeleteObject(small);
    ReleaseDC(NULL, dc);
#ifdef SL_PORTABLE
    {
        wchar_t base[PATH_CAP], rom[PATH_CAP], remembered[PATH_CAP];
        wchar_t ini[PATH_CAP], stored[PATH_CAP];
        if (!app_dir(base, PATH_CAP) ||
            !join(rom, PATH_CAP, base, L"baserom.u.z64") ||
            !save_rom(rom) || !read_saved_rom(remembered, PATH_CAP) ||
            wcscmp(remembered, rom) != 0 ||
            !portable_preferences_path(ini) ||
            !GetPrivateProfileStringW(L"Launcher", L"RomPath", L"", stored,
                                      PATH_CAP, ini) ||
            wcscmp(stored, L".\\baserom.u.z64") != 0 ||
            !save_preference(L"ShowLauncher", 1) ||
            read_preference(L"ShowLauncher", 0) != 1) return 12;
    }
#endif
    puts("launcher options and prepared-asset selection: pass");
    return 0;
}
