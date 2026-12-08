/* launcher_save.h - the cartridge options kept in each GoldenEye save file.
 *
 * WHERE THEY LIVE. The game's save is one EEPROM image per player-data
 * folder (<data>\eeprom.bin, 0x800 bytes; the 4 Kbit EEPROM is the first
 * 512). Its layout is the format note "Gameplay and Misc/Goldeneye eeprom
 * saves.txt" and src/game/file.h:
 *   +0x000  32-byte header: CRC1, CRC2 (big-endian), then 24 bytes whose
 *           first is 0x42 (file2.c fileValidateSaves)
 *   +0x020  five 0x60-byte records: CRC1, CRC2 (big-endian) over the
 *           record's bytes +0x08..+0x60 (crc.c fileGenerateCRC), flags
 *           (+0x08: file 0x07, wear slot 0x18, Bond 0x60, do-reset 0x80),
 *           music volume +0x0A, effects volume +0x0B, options u16
 *           big-endian at +0x0C (file2.h OPTION_*), cheats, best times.
 * The game has FOUR save files (FOLDER1..4). A file's record is whichever
 * slot is not flagged do-reset and carries that file number
 * (fileGetSaveForFoldernum); the fifth slot is the wear-level spare, so a
 * file's slot moves over time. The options below are therefore PER FILE.
 *
 * WHAT IS EDITED. Music and effects volume, and six option bits: auto-aim,
 * sight on-screen, look ahead, ammo on-screen, and the screen size (wide /
 * cinema) and ratio. Look up/down and aim control are not: the game applies
 * config.ini's values over the file's at every stage start
 * (src/native/sl_settings_apply.c), so they are Sightline settings. The
 * control type, the flags, cheats and times are never touched.
 *
 * HOW. The file record is changed in place - its option bytes, then its CRC
 * - and nothing else: the header, the other records and bytes 512..2047 are
 * byte for byte what was read. A save the game would repair on its next
 * start (a bad header, any record with a bad checksum, a file with no record
 * or with two) is not edited: the game's own repair goes first. A missing
 * save is never created.
 */
#ifndef LAUNCHER_SAVE_H
#define LAUNCHER_SAVE_H

#include <stddef.h>
#include <wchar.h>

#include "../../../src/platform/sl_save_lock.h"

#define LSAVE_FILE_SIZE    0x800
#define LSAVE_EEPROM_SIZE  512
#define LSAVE_FILES        4
#define LSAVE_RECORDS      5

enum lsave_load_result {
    LSAVE_NOT_READ = 0,     /* a zeroed state: nothing read, nothing editable */
    LSAVE_LOADED,
    LSAVE_NO_FILE,          /* no eeprom.bin yet: nothing to edit, nothing created */
    LSAVE_READ_FAILED,
    LSAVE_WRONG_SIZE,
    LSAVE_NEEDS_REPAIR      /* header or a record fails the game's own checks */
};

enum lsave_file_state {
    LSAVE_FILE_READY = 0,
    LSAVE_FILE_MISSING,     /* no record for this file yet */
    LSAVE_FILE_DUPLICATE    /* two records: the game resolves this at start */
};

enum lsave_screen { LSAVE_SCREEN_FULL = 0, LSAVE_SCREEN_WIDE, LSAVE_SCREEN_CINEMA };

struct lsave_options {
    int music, effects;          /* 0..255, as stored */
    int auto_aim, sight, look_ahead, ammo;
    int screen;                  /* enum lsave_screen */
    int ratio;                   /* 0 normal, 1 16:9 */
};

enum lsave_commit_result {
    LSAVE_COMMIT_OK = 0,
    LSAVE_COMMIT_NOT_EDITABLE,
    LSAVE_COMMIT_CHANGED_OUTSIDE,
    LSAVE_COMMIT_BACKUP_FAILED,
    LSAVE_COMMIT_WRITE_FAILED,
    LSAVE_COMMIT_VERIFY_FAILED,
    LSAVE_COMMIT_NOT_LOCKED     /* the caller does not hold the save's lock */
};

struct launcher_save {
    int result;                              /* enum lsave_load_result */
    size_t length;
    unsigned char loaded[LSAVE_FILE_SIZE];   /* the bytes read */
    unsigned char work[LSAVE_FILE_SIZE];     /* the bytes to write */
    int record[LSAVE_FILES];                 /* slot of each file, -1 if none */
    int state[LSAVE_FILES];                  /* enum lsave_file_state */
};

/* The game's checksum (crc.c fileGenerateCRC) over [from, to). */
void lsave_crc(const unsigned char *from, const unsigned char *to,
               unsigned *crc1, unsigned *crc2);

/* Check a 512-byte EEPROM image the way fileValidateSaves does and locate
 * each file's record. Returns LSAVE_LOADED or LSAVE_NEEDS_REPAIR. */
int  lsave_parse(const unsigned char *eeprom, int record[LSAVE_FILES], int state[LSAVE_FILES]);

/* A file's options, and how many missions it has completed (best times
 * recorded across Agent, Secret Agent and 00 Agent). */
void lsave_get(const unsigned char *eeprom, int slot, struct lsave_options *o, int *missions);

/* Store options into a record and re-seal its checksum. */
void lsave_set(unsigned char *eeprom, int slot, const struct lsave_options *o);

/* Is `after` `before` with only option bytes and checksums of file records
 * changed, every record still valid? */
int  lsave_only_options_changed(const unsigned char *before, const unsigned char *after,
                                size_t length);

int  launcher_save_load(struct launcher_save *s, const wchar_t *path);
int  launcher_save_dirty(const struct launcher_save *s);
int  launcher_save_get(const struct launcher_save *s, int file, struct lsave_options *o, int *missions);
int  launcher_save_set(struct launcher_save *s, int file, const struct lsave_options *o);
/* The original (loaded) options of a file, for the editors' unchanged-value
 * rule. */
int  launcher_save_get_loaded(const struct launcher_save *s, int file, struct lsave_options *o);

/* Write the edited options. The caller must HOLD the save's lock
 * (sl_save_lock_acquire_w on `path`) for the whole call: a game session
 * holds that lock from before it reads the save until it ends, so while the
 * caller holds it no game can read a stale image or write over this commit.
 * Then: refuse when the file changed since it was read, write a full backup
 * to backup_path and verify it, replace the save atomically, re-read and
 * verify. */
int  launcher_save_commit(struct launcher_save *s, const wchar_t *path, const wchar_t *backup_path,
                          const sl_save_lock *held);
/* <save>.backup-YYYYMMDD-HHMMSS[-n], a name not yet in use. */
int  launcher_save_backup_path(const wchar_t *path, wchar_t *out, size_t cap);

#endif
