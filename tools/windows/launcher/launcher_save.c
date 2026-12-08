/* launcher_save.c - see launcher_save.h. */
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include "launcher_save.h"

#define HEADER_SIZE   0x20
#define RECORD_SIZE   0x60
#define HEADER_MAGIC  0x42      /* SAVEFLAGS_SET(FOLDER3, SAVESLOT1, BOND_CONNERY, FALSE) */
#define FLAG_FILE     0x07      /* SAVEFLAG_FOLDER */
#define FLAG_DORESET  0x80      /* SAVEFLAG_DORESET */
#define OFF_FLAGS     0x08
#define OFF_MUSIC     0x0A
#define OFF_EFFECTS   0x0B
#define OFF_OPTIONS   0x0C      /* u16, big-endian on the wire */
#define OFF_TIMES     0x12
/* src/game/file2.h */
#define OPT_AUTOAIM       0x0002
#define OPT_SIGHT         0x0008
#define OPT_LOOKAHEAD     0x0010
#define OPT_AMMO          0x0020
#define OPT_SCREENWIDE    0x0040
#define OPT_SCREENRATIO   0x0080
#define OPT_SCREENCINEMA  0x0800
#define OPT_EDITABLE (OPT_AUTOAIM | OPT_SIGHT | OPT_LOOKAHEAD | OPT_AMMO | \
                      OPT_SCREENWIDE | OPT_SCREENRATIO | OPT_SCREENCINEMA)

/* ----------------------------------------------------------- checksum -- */

/* src/game/sl_ported_asm.c sl_rng_step: the game's RNG step. */
static unsigned long long rng_step(unsigned long long seed)
{
    unsigned long long a2 = ((seed & 1) << 32) | ((seed >> 1) & 0xFFFFFFFFULL);
    a2 ^= (seed << 44) >> 32;
    return ((a2 >> 20) & 0xFFF) ^ a2;
}

/* src/game/crc.c fileGenerateCRC: one pass forward, one back, the byte
 * added at a shift that grows by 7 then by 3. */
void lsave_crc(const unsigned char *from, const unsigned char *to,
               unsigned *crc1, unsigned *crc2)
{
    unsigned long long poly = 0x8F809F473108B3C1ULL;
    unsigned a = 0, b = 0;
    int shift = 0;
    ptrdiff_t n = to - from, i;
    for (i = 0; i < n; i++, shift += 7) {
        poly += (unsigned long long)(long long)(from[i] << (shift & 0xF));
        poly = rng_step(poly);
        a ^= (unsigned)poly;
    }
    for (i = n - 1; i >= 0; i--, shift += 3) {
        poly += (unsigned long long)(long long)(from[i] << (shift & 0xF));
        poly = rng_step(poly);
        b ^= (unsigned)poly;
    }
    *crc1 = a;
    *crc2 = b;
}

static unsigned be32(const unsigned char *p)
{
    return ((unsigned)p[0] << 24) | ((unsigned)p[1] << 16) | ((unsigned)p[2] << 8) | p[3];
}

static void put_be32(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);  p[3] = (unsigned char)v;
}

static int sealed(const unsigned char *block, size_t size)
{
    unsigned c1, c2;
    lsave_crc(block + 8, block + size, &c1, &c2);
    return be32(block) == c1 && be32(block + 4) == c2;
}

/* -------------------------------------------------------------- image -- */

int lsave_parse(const unsigned char *eeprom, int record[LSAVE_FILES], int state[LSAVE_FILES])
{
    int bad = 0, i, f;
    if (eeprom[8] != HEADER_MAGIC || !sealed(eeprom, HEADER_SIZE)) bad = 1;
    for (i = 0; i < LSAVE_RECORDS; i++)
        if (!sealed(eeprom + HEADER_SIZE + i * RECORD_SIZE, RECORD_SIZE)) bad = 1;
    for (f = 0; f < LSAVE_FILES; f++) {
        int n = 0;
        record[f] = -1;
        for (i = 0; i < LSAVE_RECORDS; i++) {
            unsigned char flags = eeprom[HEADER_SIZE + i * RECORD_SIZE + OFF_FLAGS];
            if (!(flags & FLAG_DORESET) && (flags & FLAG_FILE) == f) { n++; record[f] = i; }
        }
        state[f] = n == 1 ? LSAVE_FILE_READY : n == 0 ? LSAVE_FILE_MISSING : LSAVE_FILE_DUPLICATE;
        if (n != 1) record[f] = -1;
    }
    return bad ? LSAVE_NEEDS_REPAIR : LSAVE_LOADED;
}

void lsave_get(const unsigned char *eeprom, int slot, struct lsave_options *o, int *missions)
{
    const unsigned char *r = eeprom + HEADER_SIZE + slot * RECORD_SIZE;
    unsigned opt = ((unsigned)r[OFF_OPTIONS] << 8) | r[OFF_OPTIONS + 1];
    int field, done = 0;
    o->music = r[OFF_MUSIC];
    o->effects = r[OFF_EFFECTS];
    o->auto_aim = (opt & OPT_AUTOAIM) != 0;
    o->sight = (opt & OPT_SIGHT) != 0;
    o->look_ahead = (opt & OPT_LOOKAHEAD) != 0;
    o->ammo = (opt & OPT_AMMO) != 0;
    /* fileLoadSettingsForFolder's precedence: cinema, then wide. */
    o->screen = (opt & OPT_SCREENCINEMA) ? LSAVE_SCREEN_CINEMA :
                (opt & OPT_SCREENWIDE) ? LSAVE_SCREEN_WIDE : LSAVE_SCREEN_FULL;
    o->ratio = (opt & OPT_SCREENRATIO) != 0;
    /* sixty 10-bit best times, MSB first (Agent, Secret Agent, 00 Agent) */
    for (field = 0; field < 60; field++) {
        int bit = field * 10, k, t = 0;
        for (k = 0; k < 10; k++, bit++)
            t = (t << 1) | ((r[OFF_TIMES + bit / 8] >> (7 - bit % 8)) & 1);
        if (t) done++;
    }
    if (missions) *missions = done;
}

void lsave_set(unsigned char *eeprom, int slot, const struct lsave_options *o)
{
    unsigned char *r = eeprom + HEADER_SIZE + slot * RECORD_SIZE;
    unsigned opt = ((unsigned)r[OFF_OPTIONS] << 8) | r[OFF_OPTIONS + 1];
    unsigned c1, c2;
    opt &= ~(unsigned)OPT_EDITABLE;
    if (o->auto_aim) opt |= OPT_AUTOAIM;
    if (o->sight) opt |= OPT_SIGHT;
    if (o->look_ahead) opt |= OPT_LOOKAHEAD;
    if (o->ammo) opt |= OPT_AMMO;
    /* fileSaveSettingsForFolder writes wide OR cinema, never both. */
    if (o->screen == LSAVE_SCREEN_WIDE) opt |= OPT_SCREENWIDE;
    else if (o->screen == LSAVE_SCREEN_CINEMA) opt |= OPT_SCREENCINEMA;
    if (o->ratio) opt |= OPT_SCREENRATIO;
    r[OFF_MUSIC] = (unsigned char)(o->music < 0 ? 0 : o->music > 255 ? 255 : o->music);
    r[OFF_EFFECTS] = (unsigned char)(o->effects < 0 ? 0 : o->effects > 255 ? 255 : o->effects);
    r[OFF_OPTIONS] = (unsigned char)(opt >> 8);
    r[OFF_OPTIONS + 1] = (unsigned char)opt;
    lsave_crc(r + 8, r + RECORD_SIZE, &c1, &c2);
    put_be32(r, c1);
    put_be32(r + 4, c2);
}

int lsave_only_options_changed(const unsigned char *before, const unsigned char *after,
                               size_t length)
{
    int rec[LSAVE_FILES], st[LSAVE_FILES], i, k;
    if (length != LSAVE_FILE_SIZE) return 0;
    if (lsave_parse(before, rec, st) != LSAVE_LOADED) return 0;
    if (lsave_parse(after, rec, st) != LSAVE_LOADED) return 0;
    if (memcmp(before, after, HEADER_SIZE) != 0) return 0;
    if (memcmp(before + LSAVE_EEPROM_SIZE, after + LSAVE_EEPROM_SIZE,
               LSAVE_FILE_SIZE - LSAVE_EEPROM_SIZE) != 0) return 0;
    for (i = 0; i < LSAVE_RECORDS; i++) {
        const unsigned char *a = before + HEADER_SIZE + i * RECORD_SIZE;
        const unsigned char *b = after + HEADER_SIZE + i * RECORD_SIZE;
        unsigned oa, ob;
        if (memcmp(a, b, RECORD_SIZE) == 0) continue;
        if (a[OFF_FLAGS] & FLAG_DORESET) return 0;      /* only file records */
        for (k = 0; k < RECORD_SIZE; k++) {
            int allowed = k < 8 || k == OFF_MUSIC || k == OFF_EFFECTS ||
                          k == OFF_OPTIONS || k == OFF_OPTIONS + 1;
            if (!allowed && a[k] != b[k]) return 0;
        }
        oa = ((unsigned)a[OFF_OPTIONS] << 8) | a[OFF_OPTIONS + 1];
        ob = ((unsigned)b[OFF_OPTIONS] << 8) | b[OFF_OPTIONS + 1];
        if ((oa & ~(unsigned)OPT_EDITABLE) != (ob & ~(unsigned)OPT_EDITABLE)) return 0;
    }
    return 1;
}

/* --------------------------------------------------------------- file -- */

/* 1 read, 0 no file, -1 failed, -2 wrong size. */
static int read_save(const wchar_t *path, unsigned char *buf, size_t *length)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    LARGE_INTEGER size;
    DWORD got = 0;
    if (h == INVALID_HANDLE_VALUE) {
        DWORD why = GetLastError();
        return (why == ERROR_FILE_NOT_FOUND || why == ERROR_PATH_NOT_FOUND) ? 0 : -1;
    }
    if (!GetFileSizeEx(h, &size)) { CloseHandle(h); return -1; }
    *length = (size_t)size.QuadPart;
    if (size.QuadPart != LSAVE_FILE_SIZE) { CloseHandle(h); return -2; }
    if (!ReadFile(h, buf, LSAVE_FILE_SIZE, &got, NULL) || got != LSAVE_FILE_SIZE) {
        CloseHandle(h);
        return -1;
    }
    CloseHandle(h);
    return 1;
}

static int write_new_file(const wchar_t *path, const unsigned char *bytes, size_t length)
{
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD written = 0;
    int ok;
    if (h == INVALID_HANDLE_VALUE) return 0;
    ok = WriteFile(h, bytes, (DWORD)length, &written, NULL) && written == length &&
         FlushFileBuffers(h);
    if (!CloseHandle(h)) ok = 0;
    return ok;
}

int launcher_save_load(struct launcher_save *s, const wchar_t *path)
{
    int r, i;
    memset(s, 0, sizeof *s);
    for (i = 0; i < LSAVE_FILES; i++) { s->record[i] = -1; s->state[i] = LSAVE_FILE_MISSING; }
    r = read_save(path, s->loaded, &s->length);
    if (r == 0) s->result = LSAVE_NO_FILE;
    else if (r == -1) s->result = LSAVE_READ_FAILED;
    else if (r == -2) s->result = LSAVE_WRONG_SIZE;
    else s->result = lsave_parse(s->loaded, s->record, s->state);
    memcpy(s->work, s->loaded, sizeof s->work);
    return s->result;
}

int launcher_save_dirty(const struct launcher_save *s)
{
    return s->result == LSAVE_LOADED && memcmp(s->work, s->loaded, LSAVE_FILE_SIZE) != 0;
}

static int editable(const struct launcher_save *s, int file)
{
    return s->result == LSAVE_LOADED && file >= 0 && file < LSAVE_FILES &&
           s->state[file] == LSAVE_FILE_READY && s->record[file] >= 0;
}

int launcher_save_get(const struct launcher_save *s, int file, struct lsave_options *o, int *missions)
{
    if (!editable(s, file)) return 0;
    lsave_get(s->work, s->record[file], o, missions);
    return 1;
}

int launcher_save_get_loaded(const struct launcher_save *s, int file, struct lsave_options *o)
{
    if (!editable(s, file)) return 0;
    lsave_get(s->loaded, s->record[file], o, NULL);
    return 1;
}

int launcher_save_set(struct launcher_save *s, int file, const struct lsave_options *o)
{
    if (!editable(s, file)) return 0;
    lsave_set(s->work, s->record[file], o);
    return 1;
}

int launcher_save_backup_path(const wchar_t *path, wchar_t *out, size_t cap)
{
    SYSTEMTIME t;
    int i, n;
    GetLocalTime(&t);
    for (i = 0; i < 100; i++) {
        if (i == 0)
            n = swprintf(out, cap, L"%ls.backup-%04u%02u%02u-%02u%02u%02u", path,
                         t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        else
            n = swprintf(out, cap, L"%ls.backup-%04u%02u%02u-%02u%02u%02u-%d", path,
                         t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, i);
        if (n < 0 || (size_t)n >= cap) return 0;
        if (GetFileAttributesW(out) == INVALID_FILE_ATTRIBUTES) return 1;
    }
    return 0;
}

int launcher_save_commit(struct launcher_save *s, const wchar_t *path, const wchar_t *backup_path,
                         const sl_save_lock *held)
{
    static unsigned char now[LSAVE_FILE_SIZE], check[LSAVE_FILE_SIZE];
    static wchar_t temp[32768];
    size_t length = 0;
    HANDLE h = INVALID_HANDLE_VALUE;
    DWORD written = 0;
    int ok, i;

    if (!launcher_save_dirty(s)) return LSAVE_COMMIT_OK;
    if (!sl_save_lock_held(held)) return LSAVE_COMMIT_NOT_LOCKED;
    if (!lsave_only_options_changed(s->loaded, s->work, s->length))
        return LSAVE_COMMIT_NOT_EDITABLE;
    /* the save on disk is still the one read */
    if (read_save(path, now, &length) != 1 || memcmp(now, s->loaded, LSAVE_FILE_SIZE) != 0)
        return LSAVE_COMMIT_CHANGED_OUTSIDE;
    /* a full, verified backup of it first */
    if (!backup_path || !write_new_file(backup_path, s->loaded, LSAVE_FILE_SIZE))
        return LSAVE_COMMIT_BACKUP_FAILED;
    if (read_save(backup_path, check, &length) != 1 || memcmp(check, s->loaded, LSAVE_FILE_SIZE) != 0) {
        DeleteFileW(backup_path);
        return LSAVE_COMMIT_BACKUP_FAILED;
    }
    /* the new image beside the save, then one atomic replace */
    for (i = 0; i < 16 && h == INVALID_HANDLE_VALUE; i++) {
        int n = swprintf(temp, 32768, L"%ls.launcher.%lu.%d.tmp", path,
                         (unsigned long)GetCurrentProcessId(), i);
        if (n < 0 || n >= 32768) return LSAVE_COMMIT_WRITE_FAILED;
        h = CreateFileW(temp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_EXISTS)
            return LSAVE_COMMIT_WRITE_FAILED;
    }
    if (h == INVALID_HANDLE_VALUE) return LSAVE_COMMIT_WRITE_FAILED;
    ok = WriteFile(h, s->work, LSAVE_FILE_SIZE, &written, NULL) && written == LSAVE_FILE_SIZE &&
         FlushFileBuffers(h);
    if (!CloseHandle(h)) ok = 0;
    if (!ok || !MoveFileExW(temp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp);
        return LSAVE_COMMIT_WRITE_FAILED;
    }
    /* what is on disk is exactly the edit, and nothing else moved */
    if (read_save(path, check, &length) != 1 || memcmp(check, s->work, LSAVE_FILE_SIZE) != 0 ||
        !lsave_only_options_changed(s->loaded, check, LSAVE_FILE_SIZE))
        return LSAVE_COMMIT_VERIFY_FAILED;
    memcpy(s->loaded, s->work, LSAVE_FILE_SIZE);
    return LSAVE_COMMIT_OK;
}
