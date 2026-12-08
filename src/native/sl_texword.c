/* Texture-address words: see sl_texword.h for the representation and the
 * format notes it preserves. Native only; the cartridge build never compiles
 * src/native. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>

#include "sl_texword.h"

#if UINTPTR_MAX > 0xFFFFFFFFu

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#endif

/* Distinct addresses texLoad can store over a run: one per loaded texture
 * position in each pool buffer, and positions repeat whenever a pool is
 * rebuilt in the same buffer, so the table grows only with genuinely new
 * positions. */
#define TW_CAP       (1u << 18)
#define TW_HASH      (TW_CAP * 2u)               /* power of two, load <= 1/2 */
#define TW_PREFER    0x7E000000u
#define TW_LOWEST    0x10000000u
#define TW_HIGHEST   0x7FFE0000u                 /* KUSER_SHARED_DATA and up */
#define TW_GRANULE   0x10000u

static uintptr_t g_tw_addr[TW_CAP];
static unsigned int g_tw_hash[TW_HASH];          /* slot + 1; 0 = empty */
static unsigned int g_tw_count;                  /* published with release */
static unsigned int g_tw_base;                   /* 0 until reserved */
static char g_tw_lock;                           /* encode is serialised */

static unsigned int tw_hash(uintptr_t a)
{
    unsigned long long v = (unsigned long long) a;
    v ^= v >> 29;
    v *= 0x9E3779B97F4A7C15ull;
    v ^= v >> 32;
    return (unsigned int) v & (TW_HASH - 1u);
}

static int tw_reserve_at(unsigned int base)
{
#ifdef _WIN32
    void *w = VirtualAlloc((void *) (uintptr_t) base, TW_CAP, MEM_RESERVE, PAGE_NOACCESS);
    if (w == (void *) (uintptr_t) base) return 1;
    if (w != NULL) VirtualFree(w, 0, MEM_RELEASE);
    return 0;
#else
    void *w = mmap((void *) (uintptr_t) base, TW_CAP, PROT_NONE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (w == (void *) (uintptr_t) base) return 1;
    if (w != MAP_FAILED) munmap(w, TW_CAP);
    return 0;
#endif
}

/* The window: the preferred base, else the nearest free granule-aligned
 * range below it, else above it, inside [TW_LOWEST, TW_HIGHEST). */
static void tw_reserve(void)
{
    unsigned int b;
    if (g_tw_base != 0u) return;
    if (tw_reserve_at(TW_PREFER)) { __atomic_store_n(&g_tw_base, TW_PREFER, __ATOMIC_RELEASE); return; }
    for (b = TW_PREFER - TW_GRANULE; b >= TW_LOWEST; b -= TW_GRANULE)
        if (tw_reserve_at(b)) { __atomic_store_n(&g_tw_base, b, __ATOMIC_RELEASE); return; }
    for (b = TW_PREFER + TW_GRANULE; b + TW_CAP <= TW_HIGHEST; b += TW_GRANULE)
        if (tw_reserve_at(b)) { __atomic_store_n(&g_tw_base, b, __ATOMIC_RELEASE); return; }
    fprintf(stderr, "sl_texword: no free %u-byte window below 0x%08x for texture"
            " handles\n", TW_CAP, TW_HIGHEST);
    exit(8);
}

unsigned int sl_texword_encode(uintptr_t addr)
{
    unsigned int i, n;

    while (__atomic_test_and_set(&g_tw_lock, __ATOMIC_ACQUIRE)) { }
    tw_reserve();
    for (i = tw_hash(addr); ; i = (i + 1u) & (TW_HASH - 1u)) {
        unsigned int s = g_tw_hash[i];
        if (s == 0u) break;
        if (g_tw_addr[s - 1u] == addr) {
            __atomic_clear(&g_tw_lock, __ATOMIC_RELEASE);
            return g_tw_base + (s - 1u);
        }
    }
    n = g_tw_count;
    if (n >= TW_CAP) {
        fprintf(stderr, "sl_texword: %u distinct texture addresses issued; the"
                " table is full\n", n);
        exit(8);
    }
    g_tw_addr[n] = addr;
    g_tw_hash[i] = n + 1u;
    __atomic_store_n(&g_tw_count, n + 1u, __ATOMIC_RELEASE);
    __atomic_clear(&g_tw_lock, __ATOMIC_RELEASE);
    return g_tw_base + n;
}

int sl_texword_lookup(unsigned int word, uintptr_t *addr)
{
    unsigned int base = __atomic_load_n(&g_tw_base, __ATOMIC_ACQUIRE);
    unsigned int n;
    if (base == 0u || word < base || word - base >= TW_CAP) return 0;
    n = __atomic_load_n(&g_tw_count, __ATOMIC_ACQUIRE);
    if (word - base >= n) return 0;
    *addr = g_tw_addr[word - base];
    return 1;
}

void *sl_texword_addr(unsigned int word)
{
    uintptr_t a;
    if (sl_texword_lookup(word, &a)) return (void *) a;
    /* not a handle: a texture number, a segmented address or 0, which the
     * caller reads as it always did */
    return (void *) (uintptr_t) word;
}

unsigned int sl_texword_count(void) { return __atomic_load_n(&g_tw_count, __ATOMIC_ACQUIRE); }
unsigned int sl_texword_capacity(void) { return TW_CAP; }

#else  /* pointers fit the word: it is the address itself */

unsigned int sl_texword_encode(uintptr_t addr) { return (unsigned int) addr; }
void *sl_texword_addr(unsigned int word) { return (void *) (uintptr_t) word; }
int sl_texword_lookup(unsigned int word, uintptr_t *addr) { (void) word; (void) addr; return 0; }
unsigned int sl_texword_count(void) { return 0u; }
unsigned int sl_texword_capacity(void) { return 0u; }

#endif
