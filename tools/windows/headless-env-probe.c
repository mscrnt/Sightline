/*
 * Stand-in for sightline.exe used by test-headless-env-isolation.py. It
 * records the environment a test runner gives the game process, without
 * reading or writing anything else: one "NAME=value" line (or "NAME" alone
 * when unset) per variable, plus whether each isolated folder already
 * exists, into env-probe.txt beside the run's SL_CONFIG. The runner's own
 * folder is the only place it writes. Exit status 0.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static const char *const NAMES[] = {
    "SL_ASSET_OVERRIDE_DIR", "SL_CRASH_DIR", "SL_TEXPACK_ROOT", "SL_WORLDASSET_ROOT",
    "SL_CONFIG", "SL_EEPROM_RW", "SL_RUN", "LOCALAPPDATA", "SL_CRASH_LOG",
};

static int is_dir(const char *path)
{
    DWORD a = GetFileAttributesA(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

int main(void)
{
    const char *config = getenv("SL_CONFIG");
    char out[1024];
    const char *slash;
    FILE *f;
    size_t i;

    if (config == NULL || (slash = strrchr(config, '\\')) == NULL ||
        (size_t)(slash - config) + 16u > sizeof out) {
        fputs("headless-env-probe: SL_CONFIG names no folder\n", stderr);
        return 2;
    }
    memcpy(out, config, (size_t)(slash - config));
    strcpy(out + (slash - config), "\\env-probe.txt");
    f = fopen(out, "wb");
    if (f == NULL) return 3;
    for (i = 0; i < sizeof NAMES / sizeof NAMES[0]; i++) {
        const char *v = getenv(NAMES[i]);
        if (v == NULL) fprintf(f, "%s\n", NAMES[i]);
        else fprintf(f, "%s=%s\n", NAMES[i], v);
    }
    for (i = 0; i < 2; i++) {
        const char *v = getenv(NAMES[i]);
        fprintf(f, "isdir:%s=%d\n", NAMES[i], v != NULL && is_dir(v));
    }
    fclose(f);
    fputs("headless-env-probe: recorded\n", stderr);
    return 0;
}
