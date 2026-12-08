/* launcher_store.h - the launcher's view of the game's config.ini.
 *
 * ONE SOURCE OF RULES. The settings table (keys, defaults, ranges), the
 * parser and the legacy presentation migration are the game's own
 * src/platform/sl_settings.c, compiled into launcher_store.c and never
 * activated: the store answers sl_settings_get / _set / _ext_* from memory
 * and the game's writer is never reached. The binding registry, the window
 * size lists and the field-of-view conversion the launcher shows are the
 * game's own sl_bindings.c, sl_window.c and sl_display.c running on top of
 * that memory. Nothing here restates a range, a default or a binding rule.
 *
 * WHAT THE LAUNCHER WRITES. Only rows whose value differs from the value
 * loaded (scalars and bind.* lines). Every other line - unknown keys,
 * comments, malformed rows, the version line, line order and the CRLF / LF
 * style - is copied byte for byte. A changed key is rewritten wherever it
 * occurs (the game's parser takes the last occurrence, so a duplicate left
 * behind could win). Keys not present are appended in the file's own line
 * ending.
 *
 * WHEN IT WRITES. The file is re-read immediately before the commit. If its
 * bytes differ from the bytes the launcher loaded - the game, a second
 * launcher or an editor saved meanwhile - nothing is written and the commit
 * reports LAUNCHER_STORE_CHANGED_OUTSIDE, so a stale launcher state never
 * replaces a newer value. The write goes to a temporary file in the same
 * folder, is flushed, and replaces the config with MoveFileExW
 * (REPLACE_EXISTING | WRITE_THROUGH); any failure deletes the temporary
 * file and leaves the original untouched.
 */
#ifndef LAUNCHER_STORE_H
#define LAUNCHER_STORE_H

#include <stddef.h>
#include <wchar.h>

#define LAUNCHER_STORE_CAP 65536

enum launcher_store_result {
    LAUNCHER_STORE_OK = 0,
    LAUNCHER_STORE_READ_FAILED,
    LAUNCHER_STORE_CHANGED_OUTSIDE,
    LAUNCHER_STORE_WRITE_FAILED,
    LAUNCHER_STORE_TOO_LARGE
};

/* Load path into the store (a missing file is the defaults), normalise the
 * bindings the way the game does at its own load, and take that state as
 * the baseline. */
int  launcher_store_load(const wchar_t *path);

/* Any row (scalar or bind.*) different from the baseline? */
int  launcher_store_dirty(void);

/* Write the changed rows; see the header comment. LAUNCHER_STORE_OK also
 * when nothing changed (nothing is written then). On OK the new state is
 * the baseline. */
int  launcher_store_commit(const wchar_t *path);

/* The text launcher_store_commit would write over `old` (pure; for tests).
 * Returns 0 when the result does not fit in cap. */
int  launcher_store_render(const char *old, size_t old_len,
                           char *out, size_t cap, size_t *out_len);

/* The table, read from the game's own rows. */
int         launcher_store_row_count(void);
const char *launcher_store_row_key(int id);
int         launcher_store_row_default(int id);
int         launcher_store_row_lo(int id);
int         launcher_store_row_hi(int id);

/* The bytes loaded (for tests). */
const char *launcher_store_loaded_bytes(size_t *len);

/* Forget any file: the table's defaults and the compiled bindings, taken as
 * the baseline (for tests). */
void launcher_store_reset(void);

#endif
