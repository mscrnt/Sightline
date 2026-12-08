/*
 * Model-file load boundary on the game's own objects, with the model file
 * and every allocation the loader makes placed high in the address space.
 *
 * Usage: test-model-promotion <load|copy>
 *
 * x64: the file buffer is at 0x800000000 (low half zero); calloc, malloc,
 * realloc and free are wrapped (-Wl,--wrap=...) onto an arena at
 * 0x900000000, so the decoder's records and the rewritten display lists
 * are all above 4 GB. x86: the file is at 0x90000000 and the arena at
 * 0xA0000000 (above 2 GB; the executable is large-address-aware).
 *
 * The fixture (test-model-promotion-fixture.c) builds the file, runs the
 * game's load_object_fill_header and checks the result; see its header
 * for the file layout. Exit code = failed checks, or 0xE0 on a fault.
 */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int fx_run(const char *scenario, unsigned char *file, unsigned int capacity);

#ifdef _WIN64
#define FILE_AT  ((uintptr_t) 0x800000000ull)
#define ARENA_AT ((uintptr_t) 0x900000000ull)
#else
#define FILE_AT  ((uintptr_t) 0x90000000u)
#define ARENA_AT ((uintptr_t) 0xA0000000u)
#endif
#define FILE_CAP   0x2000u
#define ARENA_SIZE (32u << 20)

static unsigned char *g_arena, *g_arena_top;
static unsigned long g_arena_allocs;

static int in_arena(const void *p)
{
    return g_arena && (const unsigned char *) p >= g_arena &&
           (const unsigned char *) p < g_arena + ARENA_SIZE;
}

void *__real_malloc(size_t);
void *__real_calloc(size_t, size_t);
void *__real_realloc(void *, size_t);
void __real_free(void *);

void *__wrap_malloc(size_t n)
{
    unsigned char *p;
    size_t need = (n + 15u) & ~(size_t) 15u;
    if (!g_arena) return __real_malloc(n);
    if (need + 16u > (size_t) (g_arena + ARENA_SIZE - g_arena_top)) {
        fprintf(stderr, "arena exhausted\n");
        ExitProcess(0xE1);
    }
    p = g_arena_top;
    *(size_t *) p = n;
    g_arena_top += need + 16u;
    g_arena_allocs++;
    return p + 16;
}
void *__wrap_calloc(size_t a, size_t b)
{
    void *p;
    if (b && a > (size_t) -1 / b) return NULL;
    p = __wrap_malloc(a * b);
    if (p) memset(p, 0, a * b);
    return p;
}
void *__wrap_realloc(void *old, size_t n)
{
    void *p;
    if (old && !in_arena(old)) return __real_realloc(old, n);
    p = __wrap_malloc(n);
    if (p && old) {
        size_t had = *(size_t *) ((unsigned char *) old - 16);
        memcpy(p, old, had < n ? had : n);
    }
    return p;
}
void __wrap_free(void *p)
{
    if (p && !in_arena(p)) __real_free(p);
}

void sl_fatalf(const char *fmt, unsigned v)
{
    printf("  FATAL: ");
    printf(fmt, v);
    fflush(stdout);
    ExitProcess(0xE2);
}

static LONG WINAPI on_fault(EXCEPTION_POINTERS *e)
{
    EXCEPTION_RECORD *r = e->ExceptionRecord;
    printf("  FAULT 0x%08lx at %p", (unsigned long) r->ExceptionCode, r->ExceptionAddress);
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2)
        printf(" (%s 0x%llx)", r->ExceptionInformation[0] ? "writing" : "reading",
               (unsigned long long) r->ExceptionInformation[1]);
    printf("\n");
    fflush(stdout);
    ExitProcess(0xE0);
    return EXCEPTION_EXECUTE_HANDLER;
}

int main(int argc, char **argv)
{
    unsigned char *file;
    int fails;

    setvbuf(stdout, NULL, _IONBF, 0);
    SetUnhandledExceptionFilter(on_fault);
    if (argc != 2 || (strcmp(argv[1], "load") && strcmp(argv[1], "copy"))) {
        fprintf(stderr, "usage: %s <load|copy>\n", argv[0]);
        return 2;
    }
    file = VirtualAlloc((void *) FILE_AT, FILE_CAP, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    g_arena = VirtualAlloc((void *) ARENA_AT, ARENA_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if ((uintptr_t) file != FILE_AT || (uintptr_t) g_arena != ARENA_AT) {
        printf("  could not place the file at %p and the arena at %p (got %p, %p)\n",
               (void *) FILE_AT, (void *) ARENA_AT, (void *) file, (void *) g_arena);
        return 0xE3;
    }
    g_arena_top = g_arena;
    printf("== scenario %s\n", argv[1]);
    fails = fx_run(argv[1], file, FILE_CAP);
    printf("  %lu arena allocations\n", g_arena_allocs);
    return fails;
}
