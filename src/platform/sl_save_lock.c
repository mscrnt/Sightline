/**
 * sl_save_lock.c - one writer per cartridge save. See sl_save_lock.h.
 */
#include "sl_save_lock.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* Create every folder above `path`, as the save writer's own folder
 * creation would; existing folders and roots fail harmlessly. */
static void make_parent_dirs(const wchar_t *path)
{
    size_t n = wcslen(path);
    wchar_t *dir = (wchar_t *) malloc((n + 1) * sizeof(wchar_t)), *p, *last = NULL;
    if (dir == NULL) return;
    memcpy(dir, path, (n + 1) * sizeof(wchar_t));
    for (p = dir; *p; p++)
        if (*p == L'\\' || *p == L'/') last = p;
    if (last != NULL) {
        *last = L'\0';
        for (p = dir; *p; p++) {
            if ((*p == L'\\' || *p == L'/') && p != dir && p[-1] != L':' &&
                p[-1] != L'\\' && p[-1] != L'/') {
                wchar_t keep = *p;
                *p = L'\0';
                (void) CreateDirectoryW(dir, NULL);
                *p = keep;
            }
        }
        (void) CreateDirectoryW(dir, NULL);
    }
    free(dir);
}

int sl_save_lock_acquire_w(const wchar_t *path, int wait_ms, sl_save_lock *lock)
{
    size_t n;
    wchar_t *name;
    DWORD start;
    int result = SL_SAVE_LOCK_FAILED;

    if (lock == NULL) return SL_SAVE_LOCK_FAILED;
    lock->handle = NULL;
    if (path == NULL || path[0] == L'\0') return SL_SAVE_LOCK_FAILED;
    n = wcslen(path);
    name = (wchar_t *) malloc((n + 6) * sizeof(wchar_t));
    if (name == NULL) return SL_SAVE_LOCK_FAILED;
    memcpy(name, path, n * sizeof(wchar_t));
    memcpy(name + n, L".lock", 6 * sizeof(wchar_t));
    make_parent_dirs(path);
    start = GetTickCount();
    for (;;) {
        HANDLE h = CreateFileW(name, GENERIC_READ | GENERIC_WRITE | DELETE, 0, NULL, OPEN_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, NULL);
        DWORD why;
        if (h != INVALID_HANDLE_VALUE) {
            lock->handle = h;
            result = SL_SAVE_LOCK_HELD;
            break;
        }
        why = GetLastError();
        if (why == ERROR_SHARING_VIOLATION || why == ERROR_LOCK_VIOLATION) {
            /* Held by another process: wait for it, up to wait_ms. */
            result = SL_SAVE_LOCK_BUSY;
            if (wait_ms <= 0 || (DWORD) (GetTickCount() - start) >= (DWORD) wait_ms) break;
        } else if (why == ERROR_ACCESS_DENIED) {
            /* Either the last holder's file is still being deleted (gone in
             * a moment) or the folder cannot be written, or the name is a
             * folder (neither ever changes). Not a holder, so never BUSY. */
            DWORD attr = GetFileAttributesW(name);
            DWORD grace = wait_ms > SL_SAVE_LOCK_DENIED_GRACE_MS ? (DWORD) wait_ms
                                                                 : SL_SAVE_LOCK_DENIED_GRACE_MS;
            result = SL_SAVE_LOCK_FAILED;
            if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) break;
            if ((DWORD) (GetTickCount() - start) >= grace) break;
        } else {
            /* A missing drive, a path through a file: waiting changes nothing. */
            result = SL_SAVE_LOCK_FAILED;
            break;
        }
        Sleep(25);
    }
    free(name);
    return result;
}

int sl_save_lock_acquire(const char *path, int wait_ms, sl_save_lock *lock)
{
    int n, result;
    wchar_t *wide;
    if (lock == NULL) return SL_SAVE_LOCK_FAILED;
    lock->handle = NULL;
    if (path == NULL || path[0] == '\0') return SL_SAVE_LOCK_FAILED;
    /* the code page the game's fopen of the same narrow path uses */
    n = MultiByteToWideChar(CP_ACP, 0, path, -1, NULL, 0);
    if (n <= 0) return SL_SAVE_LOCK_FAILED;
    wide = (wchar_t *) malloc((size_t) n * sizeof(wchar_t));
    if (wide == NULL) return SL_SAVE_LOCK_FAILED;
    MultiByteToWideChar(CP_ACP, 0, path, -1, wide, n);
    result = sl_save_lock_acquire_w(wide, wait_ms, lock);
    free(wide);
    return result;
}

void sl_save_lock_release(sl_save_lock *lock)
{
    if (lock != NULL && lock->handle != NULL) {
        CloseHandle((HANDLE) lock->handle);
        lock->handle = NULL;
    }
}

int sl_save_lock_held(const sl_save_lock *lock)
{
    return lock != NULL && lock->handle != NULL;
}

int sl_save_lock_refuse_session(const char *path, int result)
{
    static const wchar_t busy[] =
        L"Sightline is already running with this save.\n\n"
        L"Close the other Sightline window, then start Sightline again.";
    static const wchar_t failed[] =
        L"Sightline cannot reserve its save file, so it could not keep your progress.\n\n"
        L"Check that the save folder exists and can be written, then start Sightline again.";
    const wchar_t *why = result == SL_SAVE_LOCK_BUSY ? busy : failed;
    wchar_t wide[600], text[1024];
    int n = 0;

    fprintf(stderr, "sightline native: save %s is %s - the session stops before reading it\n",
            path != NULL ? path : "(none)",
            result == SL_SAVE_LOCK_BUSY ? "in use by another Sightline" : "not reservable");
    fflush(stderr);
    if (path != NULL)
        n = MultiByteToWideChar(CP_ACP, 0, path, -1, wide, (int) (sizeof wide / sizeof wide[0]));
    if (n > 0) swprintf(text, sizeof text / sizeof text[0], L"%ls\n\nSave: %ls", why, wide);
    else swprintf(text, sizeof text / sizeof text[0], L"%ls", why);
    /* No parent window exists yet (this runs before the game's window), so
     * the box is made topmost and foreground to be seen over the launcher
     * that started it. */
    MessageBoxW(NULL, text, L"Sightline",
                MB_OK | MB_ICONERROR | MB_SETFOREGROUND | MB_TOPMOST);
    return result == SL_SAVE_LOCK_BUSY ? SL_SAVE_LOCK_EXIT_BUSY : SL_SAVE_LOCK_EXIT_FAILED;
}

#else /* !_WIN32: no other writer to exclude on the hosts Sightline builds for */
#include <stdio.h>

int sl_save_lock_acquire(const char *path, int wait_ms, sl_save_lock *lock)
{
    (void) path; (void) wait_ms;
    if (lock == NULL) return SL_SAVE_LOCK_FAILED;
    lock->handle = (void *) lock;
    return SL_SAVE_LOCK_HELD;
}

void sl_save_lock_release(sl_save_lock *lock)
{
    if (lock != NULL) lock->handle = NULL;
}

int sl_save_lock_held(const sl_save_lock *lock)
{
    return lock != NULL && lock->handle != NULL;
}

int sl_save_lock_refuse_session(const char *path, int result)
{
    fprintf(stderr, "sightline native: save %s is %s - the session stops before reading it\n",
            path != NULL ? path : "(none)",
            result == SL_SAVE_LOCK_BUSY ? "in use by another Sightline" : "not reservable");
    return result == SL_SAVE_LOCK_BUSY ? SL_SAVE_LOCK_EXIT_BUSY : SL_SAVE_LOCK_EXIT_FAILED;
}

#endif
