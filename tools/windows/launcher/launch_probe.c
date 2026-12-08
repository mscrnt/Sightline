/* Stand-in game executable for the isolated preview launch test. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>

static void record_env(FILE *out, const char *key)
{
    char value[32768];
    DWORD n = GetEnvironmentVariableA(key, value, sizeof value);
    fprintf(out, "%s=%s\n", key, n && n < sizeof value ? value : "<missing>");
}

int main(void)
{
    char out_path[32768], cwd[32768];
    FILE *out;
    DWORD n = GetEnvironmentVariableA("SL_PROBE_OUT", out_path, sizeof out_path);
    if (!n || n >= sizeof out_path) return 2;
    out = fopen(out_path, "wb");
    if (!out) return 3;
    n = GetCurrentDirectoryA(sizeof cwd, cwd);
    fprintf(out, "cwd=%s\n", n && n < sizeof cwd ? cwd : "<missing>");
    fprintf(out, "console=%d\n", GetConsoleWindow() != NULL);
    {
        /* The standard handles the launcher gave the game: a console handle
         * here means a windowless console that makes every stderr line a
         * slow synchronous write (sightline_launcher.c, start_game). */
        static const DWORD ids[3] = { STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE };
        static const char *names[3] = { "stdin", "stdout", "stderr" };
        int i;
        for (i = 0; i < 3; i++) {
            HANDLE h = GetStdHandle(ids[i]);
            DWORD mode = 0;
            int valid = h != NULL && h != INVALID_HANDLE_VALUE;
            fprintf(out, "%s_console=%d\n", names[i], valid && GetConsoleMode(h, &mode));
            fprintf(out, "%s_type=%lu\n", names[i], valid ? (unsigned long) GetFileType(h) : 0ul);
        }
    }
    record_env(out, "SL_ROM");
    record_env(out, "SL_EEPROM_RW");
    record_env(out, "SL_CONFIG");
    record_env(out, "SL_TEXPACK_ROOT");
    record_env(out, "SL_WORLDASSET_ROOT");
    record_env(out, "SL_ASSET_OVERRIDE_DIR");
    record_env(out, "SL_WINDOW");
    record_env(out, "SL_WINDOW_SIZE");
    record_env(out, "SL_RUN");
    fclose(out);
    return 0;
}
