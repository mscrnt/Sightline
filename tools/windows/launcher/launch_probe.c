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
    record_env(out, "SL_ROM");
    record_env(out, "SL_EEPROM_RW");
    record_env(out, "SL_CONFIG");
    record_env(out, "SL_TEXPACK_ROOT");
    record_env(out, "SL_WORLDASSET_ROOT");
    record_env(out, "SL_WINDOW");
    record_env(out, "SL_WINDOW_SIZE");
    record_env(out, "SL_RUN");
    fclose(out);
    return 0;
}
