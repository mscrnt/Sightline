/**
 * THE OBJECTIVE LIST THE OPEN WEAPON WHEEL SHOWS, read on the game thread.
 *
 * WHERE THE STATUS COMES FROM. get_status_of_objective (objective_status.c:165)
 * walks the objective's own setup records against the live game - tagged
 * objects, stage flags, the inventory - and answers INCOMPLETE, COMPLETE or
 * FAILED. It is the one authority: the watch's objectives page colours its
 * rows from it (options.c:5205) and the mission-complete test asks it
 * (objectiveIsAllComplete, objective_status.c:314). Nothing here looks at menu
 * text, colours or strings to decide a status. It reads only: the walk it
 * makes writes nothing.
 *
 * WHICH OBJECTIVES. The same gate and lettering as the watch's page
 * (options.c:5160-5179): an objective is listed when its difficulty is at or
 * below the selected one, and the listed ones are lettered a, b, c... in table
 * order. The count is the setup file's own (objective_count + 1), so nothing
 * here knows which mission is loaded.
 *
 * WHY NATIVE. As for sl_mission_dbg.c: src/game stays as the matching build
 * has it, src/platform and src/gfx cannot see a game struct, and src/native is
 * compiled with the game's include path but included by nothing in src/game.
 * What leaves this file is plain ints and chars (sl_weapon_wheel.h). */
#ifndef __sgi

#include <ultra64.h>
#include <bondconstants.h>
#include "objective_status.h"
#include "lv.h"
#include "sl_weapon_wheel.h"

/* Signatures verbatim from their definitions, objective_status.c:120, :127,
 * :139; get_status_of_objective is declared by objective_status.h. */
extern s32  objectiveGetCount(void);
extern u8  *get_text_for_objective(int objectiveIndex);
extern s32  get_difficulty_for_objective(s32 objectiveIndex);

/* The objective's text as printable ASCII: the game's strings carry a
 * trailing newline and may carry control bytes. Runs of whitespace collapse
 * to one space, leading and trailing space is dropped, and the copy is
 * bounded by `n` including the terminator. */
static void sl_wo_text(const u8 *s, char *out, int n)
{
    int i = 0, space = 0;
    if (s != NULL) {
        for (; *s != '\0' && i < n - 1; s++) {
            u8 c = *s;
            if (c == ' ' || c == '\n' || c == '\t' || c == '\r') {
                space = 1;
                continue;
            }
            if (c < 0x20 || c >= 0x7f) continue;
            if (space && i > 0 && i < n - 2) out[i++] = ' ';
            space = 0;
            out[i++] = (char) c;
        }
    }
    out[i] = '\0';
}

void sl_wheel_objectives_fill(sl_wheel_objectives *out)
{
    s32 n, i, diff;

    if (out == NULL) return;
    out->count = 0;
    n = objectiveGetCount();
    if (n > OBJECTIVES_MAX) n = OBJECTIVES_MAX;
    diff = (s32) lvlGetSelectedDifficulty();
    for (i = 0; i < n && out->count < SL_WHEEL_OBJ_MAX; i++) {
        sl_wheel_objective *o;
        if (get_difficulty_for_objective(i) > diff) continue;
        o = &out->obj[out->count];
        switch (get_status_of_objective(i)) {
        case OBJECTIVESTATUS_COMPLETE: o->status = SL_WHEEL_OBJ_DONE;    break;
        case OBJECTIVESTATUS_FAILED:   o->status = SL_WHEEL_OBJ_FAILED;  break;
        default:                       o->status = SL_WHEEL_OBJ_PENDING; break;
        }
        o->letter = (char) ('a' + out->count);
        sl_wo_text(get_text_for_objective((int) i), o->text, SL_WHEEL_OBJ_TEXT);
        out->count++;
    }
}

#endif
