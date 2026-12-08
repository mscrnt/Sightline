/*
 * TankRecord.collision on the game's own objects, with the tank record,
 * its prop, model and the player record placed high in the address space.
 *
 * Usage: test-tank-collision <layout|inside|outside|rotated|tilted|unset>
 *
 * x64: the records sit at 0x700000000 (low half zero); x86: at 0x90000000
 * (the executable is large-address-aware). See
 * test-tank-collision-fixture.c for what each scenario checks. Exit code =
 * failed checks, or 0xE0 on a fault.
 */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

int fx_run(const char *scenario, void *base);

#ifdef _WIN64
#define BASE_AT ((uintptr_t) 0x700000000ull)
#else
#define BASE_AT ((uintptr_t) 0x90000000u)
#endif
#define BASE_SIZE (4u << 20)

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
    void *base;

    setvbuf(stdout, NULL, _IONBF, 0);
    SetUnhandledExceptionFilter(on_fault);
    if (argc != 2) {
        fprintf(stderr, "usage: %s <scenario>\n", argv[0]);
        return 2;
    }
    base = VirtualAlloc((void *) BASE_AT, BASE_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if ((uintptr_t) base != BASE_AT) {
        printf("  could not place the records at %p (got %p)\n", (void *) BASE_AT, base);
        return 0xE3;
    }
    printf("== scenario %s\n", argv[1]);
    return fx_run(argv[1], base);
}
