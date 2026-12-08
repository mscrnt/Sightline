/*
 * The game's clipping-file (stan) loader and collision queries on real
 * objects: src/game/stan.c and src/native/sl_stan_wire.c as built by
 * tools/windows/build.ps1, linked by tools/windows/test-stan-native.ps1 with
 * placeholders for symbols the queries never reach.
 *
 * Each decompressed clipping file named on the command line is loaded the way
 * the game loads it on this architecture:
 *   x64: into a stage arena above 4 GB, through stanNativeLoadFile, which
 *        decodes the 32-bit region offsets into a separate native pointer
 *        table (bg.c's _WIN64 path);
 *   x86: in place, through sl_stan_file_swap, stanDetermineEOF and
 *        stanLoadFile (bg.c's Win32 path, the cartridge's own promotion).
 * Then it writes a transcript in file-relative terms: region offsets, the
 * tile list bounds, the per-room first tiles and bounds (stanBuildRoomData),
 * and for each of the first MAXQ tiles the name lookup (stanMatchTileName),
 * the midpoint height (stanGetPositionYValue), the tile found below
 * (stanFindTileBelowPos), the rooms within a radius (sub_GAME_7F0B21B0), the
 * special-tile flags (stanTileDistanceRelated, the linked-tile traversal),
 * the volume test (stanTestVolume, cdtypes 0), and a walk to every linked
 * neighbour's midpoint (walkTilesBetweenPoints_NoCallback, following the
 * link values) with the line test along it (stanTestLineUnobstructed).
 * Floats are written as bit patterns. The two architectures' transcripts must
 * be identical: x86 is the low-address oracle.
 *
 * On x64 it also checks that every pointer the loader produced (the region
 * table, the tile start and end, every room's first tile, every tile reached
 * by a query) lies inside the loaded file above 4 GB.
 *
 * usage: test-stan-native.exe <transcript out> <file> [<file> ...]
 * Exit 0 when every file loads and every x64 check holds.
 */
#include <ultra64.h>
#include "bondtypes.h"
#include "stan.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* -Iinclude makes <stdlib.h> and <string.h> the game's own, which do not
 * declare these; implicitly declared, their pointer results would be cut to
 * 32 bits on x64 */
void *malloc(size_t size);
char *strrchr(const char *s, int c);

__declspec(dllimport) void *__stdcall VirtualAlloc(void *address, size_t size,
                                                   unsigned long type, unsigned long protect);

#define MAXQ 400

/* stan.c symbols the header does not declare */
struct StanPrefixRecord;
extern struct StanPrefixRecord *stan_prefix;
extern StandTile *stanTileEnd;
extern s32 dword_CODE_bss_8007B9DC;
extern u8 list_of_tilesizes[];
void getTileMidPoint(StandTile *tile, coord3d *out);
#ifdef _WIN64
int stanNativeLoadFile(void *raw, size_t bytes);
#else
void sl_stan_file_swap(struct StanPrefixRecord *file);
void stanDetermineEOF(struct StanPrefixRecord *file, s32 origBase, u8 *newBase);
void stanLoadFile(struct StanPrefixRecord *file);
#endif

static u8 *g_arena;
static size_t g_arena_size, g_arena_used;
static u8 *g_base;          /* the loaded file */
static size_t g_bytes;
static int g_bad;
static FILE *g_out;

/* the stage bank: stanNativeLoadFile allocates its pointer table here */
void *mempAllocBytesInBank(u32 size, u8 bank)
{
    void *p;
    (void) bank;
    size = (size + 15u) & ~15u;
    if (g_arena_used + size > g_arena_size) return NULL;
    p = g_arena + g_arena_used;
    g_arena_used += size;
    return p;
}

static long off(const void *p)
{
    if (p == NULL) return -1;
    return (long) ((const u8 *) p - g_base);
}

static void inside(const char *what, const void *p)
{
#ifdef _WIN64
    if (p != NULL && ((const u8 *) p < g_base || (const u8 *) p >= g_base + g_bytes)) {
        printf("  FAIL  %s at %p lies outside the file [%p, +0x%lx)\n", what, p, (void *) g_base, (unsigned long) g_bytes);
        g_bad++;
    }
#else
    (void) what; (void) p;
#endif
}

static unsigned bits(f32 f) { unsigned u; memcpy(&u, &f, 4); return u; }

static StandTile *next_tile(StandTile *t)
{
    return (StandTile *) ((u8 *) t + list_of_tilesizes[(t->tail.half >> 12) & 0xf]);
}

/* the setup-file text name of a tile (clipping files.txt: "p" + the u16 id
 * as decimal + a letter and optional digit from the third byte) */
static void tile_name(StandTile *t, char *buf, size_t n)
{
    u16 id = *(u16 *) t;
    u8 b2 = ((u8 *) t)[2];
    if (b2 & 7)
        snprintf(buf, n, "%c%u%c%c", 'p' + ((id >> 15) & 1), id & 0x7fffu, 'a' + ((b2 >> 3) & 0x1f), '0' + (b2 & 7));
    else
        snprintf(buf, n, "%c%u%c", 'p' + ((id >> 15) & 1), id & 0x7fffu, 'a' + ((b2 >> 3) & 0x1f));
}

static int load(const char *path)
{
    FILE *f = fopen(path, "rb");
    long n;
    if (f == NULL) { printf("  FAIL  cannot open %s\n", path); return -1; }
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    g_arena_used = 0;
    g_base = mempAllocBytesInBank((u32) n, 4);
    if (g_base == NULL || fread(g_base, 1, (size_t) n, f) != (size_t) n) { fclose(f); return -1; }
    fclose(f);
    g_bytes = (size_t) n;
#ifdef _WIN64
    if (stanNativeLoadFile(g_base, g_bytes) < 0) return -1;
#else
    sl_stan_file_swap((struct StanPrefixRecord *) g_base);
    stanDetermineEOF((struct StanPrefixRecord *) g_base, 0, g_base);
    stanLoadFile((struct StanPrefixRecord *) g_base);
#endif
    return 0;
}

static void transcript(const char *name)
{
    StandTile **regions = (StandTile **) ((u8 *) stan_prefix + sizeof(void *));
    StandTile *t;
    int i, q, ntiles = 0;
    const char *slash = strrchr(name, '\\');
    if (slash == NULL) slash = strrchr(name, '/');

    fprintf(g_out, "file %s bytes %lu\n", slash ? slash + 1 : name, (unsigned long) g_bytes);
    for (i = 0; regions[i] != NULL; i++) {
        inside("region", regions[i]);
        fprintf(g_out, " region %d %ld\n", i, off(regions[i]));
    }
    inside("tile start + 0x80", (u8 *) standTileStart + 0x80);
    inside("tile end", stanTileEnd);
    fprintf(g_out, " start %ld end %ld rooms %d\n", off((u8 *) standTileStart + 0x80), off(stanTileEnd),
            dword_CODE_bss_8007B9DC);
    for (i = 0; i < dword_CODE_bss_8007B9DC; i++) {
        inside("room first tile", firststaninroom[i]);
        if (firststaninroom[i] != NULL)
            fprintf(g_out, " room %d first %ld bounds %d %d %d %d %d %d\n", i, off(firststaninroom[i]),
                    g_StanRoomBounds[i].minX, g_StanRoomBounds[i].minY, g_StanRoomBounds[i].minZ,
                    g_StanRoomBounds[i].maxX, g_StanRoomBounds[i].maxY, g_StanRoomBounds[i].maxZ);
    }
    for (t = regions[0]; *(u32 *) t != 0; t = next_tile(t)) ntiles++;
    fprintf(g_out, " tiles %d\n", ntiles);

    for (t = regions[0], q = 0; *(u32 *) t != 0 && q < MAXQ; t = next_tile(t), q++) {
        char id[32];
        coord3d mid, below;
        f32 y, yb = 0.0f;
        StandTile *s, *found;
        s32 rooms[16], count = 0, r, k, npts = (t->tail.half >> 12) & 0xf;
        /* the x64 query takes StanSpecialTileFlags (two words); the x86 one
         * clears sixteen words of its record */
        s32 flags[16];

        tile_name(t, id, sizeof id);
        found = (StandTile *) stanMatchTileName(id);
        inside("name match", found);
        getTileMidPoint(t, &mid);
        y = stanGetPositionYValue(t, mid.x, mid.z);
        below = mid;
        below.y = y + 10.0f;
        s = stanFindTileBelowPos(&below, NULL, &yb);
        inside("tile below", s);
        fprintf(g_out, " t %ld %s match %ld room %d pts %d mid %08x %08x %08x y %08x below %ld %08x\n",
                off(t), id, off(found), t->room, npts, bits(mid.x), bits(mid.y), bits(mid.z), bits(y), off(s), bits(yb));

        s = t;
        r = sub_GAME_7F0B21B0(&s, mid.x, mid.z, 100.0f, rooms, &count, 16);
        fprintf(g_out, "  near %d count %d:", r, count);
        for (k = 0; k < count && k < 16; k++) fprintf(g_out, " %d", rooms[k]);
        fprintf(g_out, "\n");

        memset(flags, 0x55, sizeof flags);
        s = t;
#ifdef _WIN64
        r = stanTileDistanceRelated(&s, mid.x, mid.z, 50.0f, (struct StanSpecialTileFlags *) flags);
        fprintf(g_out, "  special %d %d %d\n", r, stanGetLocusField0((struct StanSpecialTileFlags *) flags),
                stanGetLocusCount((struct StanSpecialTileFlags *) flags));
#else
        r = stanTileDistanceRelated(&s, mid.x, mid.z, 50.0f, (struct StandTileLocusCallbackRecord *) flags);
        fprintf(g_out, "  special %d %d %d\n", r, flags[0], flags[1]);
#endif
        s = t;
        r = stanTestVolume(&s, mid.x, mid.z, 20.0f, 0, 0.0f, 1.0f);
        inside("volume tile", s);
        fprintf(g_out, "  volume %d %ld\n", r, off(s));

        for (k = 0; k < npts; k++) {
            u16 link = t->points[k].link;
            StandTile *n;
            coord3d nm;
            s32 w, l;
            if ((link >> 4) == 0) continue;
            n = (StandTile *) ((u8 *) standTileStart + ((size_t) link << 3));
            inside("linked tile", n);
            getTileMidPoint(n, &nm);
            s = t;
            w = walkTilesBetweenPoints_NoCallback(&s, mid.x, mid.z, nm.x, nm.z);
            inside("walk end", s);
            fprintf(g_out, "  link %d -> %ld walk %d end %ld", k, off(n), w, off(s));
            s = t;
            l = stanTestLineUnobstructed(&s, mid.x, mid.z, nm.x, nm.z, 0, 0.0f, 1.0f, 0.0f, 1.0f);
            inside("line end", s);
            fprintf(g_out, " line %d end %ld\n", l, off(s));
        }
    }
}

int main(int argc, char **argv)
{
    int i;
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 3) { printf("usage: test-stan-native <transcript> <file>...\n"); return 2; }
    g_arena_size = 16u << 20;
#ifdef _WIN64
    {
        uintptr_t at;
        for (at = (uintptr_t) 0x700000000ull; at < (uintptr_t) 0x7f00000000ull && g_arena == NULL;
             at += (uintptr_t) 1 << 32)
            g_arena = VirtualAlloc((void *) at, g_arena_size, 0x3000, 0x04);
        printf("[stan] stage arena at %p\n", (void *) g_arena);
        if (g_arena == NULL || (uintptr_t) g_arena <= 0xffffffffu) { printf("  FAIL  no stage arena above 4 GB\n"); return 1; }
    }
#else
    g_arena = malloc(g_arena_size);
    printf("[stan] stage arena at %p\n", (void *) g_arena);
    if (g_arena == NULL) return 1;
#endif
    g_out = fopen(argv[1], "wb");
    if (g_out == NULL) return 1;
    for (i = 2; i < argc; i++) {
        if (load(argv[i]) < 0) {
            printf("  FAIL  %s did not load\n", argv[i]);
            g_bad++;
            continue;
        }
        transcript(argv[i]);
    }
    fclose(g_out);
    printf("stan: %d file(s), %d failure(s)\n", argc - 2, g_bad);
    return g_bad ? 1 : 0;
}
