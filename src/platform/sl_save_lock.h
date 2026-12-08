/**
 * sl_save_lock.h - one writer per cartridge save.
 *
 * WHY. A player session reads eeprom.bin once, keeps the image in memory and
 * rewrites the whole file on each EEPROM write and at exit
 * (sl_ultra_shim.c sl_eeprom_commit). Anything else that writes the same
 * file while such a session exists - the launcher's Save Files page, a
 * second game - is overwritten by the session's next write, or overwrites a
 * write the session made after reading. Only an exclusion the session holds
 * for its whole life prevents that.
 *
 * WHAT. The lock is an exclusive handle on "<save>.lock" in the save's own
 * folder: opened with no sharing and FILE_FLAG_DELETE_ON_CLOSE.
 *   - The file system resolves every spelling of the folder (case, short
 *     names, junctions) to one lock file, so one save has one lock, and saves
 *     in different player-data folders do not contend.
 *   - A handle belongs to the process, not a thread, and the system closes
 *     it when the process ends for any reason, so a crashed holder frees the
 *     lock with it; the lock file goes away with the last handle.
 *
 * WHO. The game takes it in sl_eeprom_init_rw before reading the save and
 * keeps it until the process ends. A player session that cannot take it does
 * NOT play: it says why in a dialog and exits before the save is read
 * (sl_save_lock_refuse_session), because a session that plays on without
 * the lock shows progress being saved that never reaches the disk. The
 * launcher takes it, without waiting, around its whole commit, and refuses to
 * start a game on a save it cannot reserve. Trace replay (SL_EEPROM,
 * read-only) never takes it.
 *
 * Host-clean: plain C types, so the launcher and the game share this file.
 * On a non-Windows host the lock is a no-op that always reports HELD.
 */
#ifndef SL_SAVE_LOCK_H
#define SL_SAVE_LOCK_H

enum sl_save_lock_result {
    SL_SAVE_LOCK_HELD = 0,    /* this process now owns the save */
    SL_SAVE_LOCK_BUSY,        /* another process holds it (after the wait) */
    SL_SAVE_LOCK_FAILED       /* the lock file cannot be made at all */
};

/* How long a starting game waits for a launcher commit to finish. */
#define SL_SAVE_LOCK_GAME_WAIT_MS 5000

/* An access-denied open is retried for at least this long, whatever the
 * caller's wait: it is what a lock file still being deleted by its last
 * holder returns for a moment. One that lasts longer is a folder this user
 * cannot write - FAILED, not BUSY, so nobody is told to close a Sightline
 * that is not running. */
#define SL_SAVE_LOCK_DENIED_GRACE_MS 500

/* A player session's exit status when it refuses to start on its save. */
#define SL_SAVE_LOCK_EXIT_BUSY   4
#define SL_SAVE_LOCK_EXIT_FAILED 5

typedef struct sl_save_lock {
    void *handle;             /* NULL when not held */
} sl_save_lock;

/* Take the lock of the save at `path` (a narrow path in the process code
 * page, as the game holds it; or a wide path for the launcher), retrying for
 * up to wait_ms while another process holds it. The save's folder is created
 * if it does not exist yet, as the save writer would. */
int  sl_save_lock_acquire(const char *path, int wait_ms, sl_save_lock *lock);
#ifdef _WIN32
#include <wchar.h>
int  sl_save_lock_acquire_w(const wchar_t *path, int wait_ms, sl_save_lock *lock);
#endif

/* Give the lock back (the launcher, after its commit). Safe to call on a
 * lock that is not held. */
void sl_save_lock_release(sl_save_lock *lock);

/* Is the lock held by this process? */
int  sl_save_lock_held(const sl_save_lock *lock);

/* A player session that could not reserve the save at `path` (result BUSY or
 * FAILED): one stderr line, then a visible error dialog - the launcher starts
 * the game with no console, so stderr alone reaches nobody. Returns the exit
 * status the session must leave with (SL_SAVE_LOCK_EXIT_*); the caller exits
 * before reading the save. */
int  sl_save_lock_refuse_session(const char *path, int result);

#endif /* SL_SAVE_LOCK_H */
