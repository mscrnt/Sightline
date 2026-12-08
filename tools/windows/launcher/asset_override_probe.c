/* Stand-in game executable for test-asset-override-isolation.ps1.
 *
 * It runs the GAME'S OWN model-override lookup - src/native/sl_asset_override.c
 * and src/native/sl_texref.c, compiled unchanged with the game's flags and
 * linked beside this file - in the environment the launcher handed it, and
 * records what that lookup resolved. This file itself is compiled with the C
 * library's headers, not the game's include\ (whose stdlib.h declares no
 * getenv; an implicit one truncates the returned pointer on x64):
 *
 *   env.<NAME>=<value>     the variables the lookup and the launcher depend on
 *   dir=<path>             sl_asset_override_dir(): candidate 0 of the ladder
 *   path.<id>=<path>       sl_asset_override_path(): the first readable
 *                          candidate, or the install path when none is
 *   loaded.<id>=0|1        sl_asset_override_available(): the model loaded
 *
 * The game's own "override loaded from <path>" and rejection lines go to
 * <SL_PROBE_OUT>.stderr, so the test reads the file the loader actually
 * opened, not only the path it computed.
 *
 * The stubs below stand in for the renderer's texture decoder, the record
 * index and the cartridge's model tables. They are reached only by a model
 * that names a game texture, which the probe has no ROM image to resolve;
 * they fail closed (the model is rejected, never drawn from garbage).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sl_asset_override.h"

unsigned sl_record_index(void) { return 0u; }
const void *sl_model_runtime_wire(const void *header) { (void) header; return NULL; }
const char *sl_tex_strerror(int err) { (void) err; return "no texture decoder in the probe"; }
unsigned sl_tex_data_size(int fmt, int width, int height)
{
    (void) fmt; (void) width; (void) height;
    return 0u;
}
int sl_tex_decode(const void *src, unsigned srcbytes, int fmt, int width, int height,
                  unsigned flags, const void *palette, unsigned palbytes,
                  unsigned char *out_rgba, unsigned outbytes)
{
    (void) src; (void) srcbytes; (void) fmt; (void) width; (void) height; (void) flags;
    (void) palette; (void) palbytes; (void) out_rgba; (void) outbytes;
    return -1;
}
/* Referenced by sl_texref.c for game-texture names only; never read here. */
unsigned char PitemZ_entries[64];
uintptr_t virtualaddress;

static void record_env(FILE *out, const char *key)
{
    const char *v = getenv(key);
    fprintf(out, "env.%s=%s\n", key, v != NULL ? v : "<missing>");
}

int main(void)
{
    char err_path[1100], path[1100];
    const char *out_path = getenv("SL_PROBE_OUT");
    FILE *out;
    int id;

    if (out_path == NULL || out_path[0] == '\0' || strlen(out_path) + 8u > sizeof err_path)
        return 2;
    sprintf(err_path, "%s.stderr", out_path);
    if (freopen(err_path, "wb", stderr) == NULL) return 3;
    out = fopen(out_path, "wb");
    if (out == NULL) return 3;
    record_env(out, "SL_ASSET_OVERRIDE_DIR");
    record_env(out, "LOCALAPPDATA");
    record_env(out, "SL_CONFIG");
    record_env(out, "SL_TEXPACK_ROOT");
    record_env(out, "SL_WORLDASSET_ROOT");
    fprintf(out, "dir=%s\n", sl_asset_override_dir());
    for (id = 0; id < SL_ASSET_ID_COUNT; id++) {
        int found = sl_asset_override_path(id, path, (unsigned int) sizeof path);
        fprintf(out, "path.%d=%s\n", id, found ? path : "<none>");
        fprintf(out, "loaded.%d=%d\n", id, sl_asset_override_available(id) ? 1 : 0);
    }
    fflush(stderr);
    fclose(out);
    return 0;
}
