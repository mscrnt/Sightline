/* Exercise front.c's verbatim menu gate with isolated save-status answers.
 * This checks fresh and progressed folders without changing real saves. */
#include <stdio.h>
#include <string.h>
#include <ultra64.h>
#include <bondconstants.h>
#include "front.h"
#include "file2.h"

extern s32 get_highest_unlocked_difficulty_for_level(s32 level);
extern s32 frontCheckIfCheatIsUnlocked(s32 cheat);
extern int sl_cheat_menu_unlock_all(void);
extern int sl_cheat_launch_all_levels(void);
extern void sl_cheat_apply_launcher_levels(void);
s32 selected_folder_num = 2;
s32 g_AppendCheatSinglePlayer;
s32 g_NewCheatUnlocked;
u8 g_CheatActivated[CHEAT_MAX];
struct mission_folder_setup mission_folder_setup_entries[20];
s16 solo_target_time_array[20][3];
s32 briefingpage;
DIFFICULTY selected_difficulty;

s32 pull_and_display_text_for_folder_a0(s32 level) { return level; }

static STAGESTATUS status[20][4];
static int mode007;
static int calls, wrong_folder;
static int failures;
static int earned_cheat;
static int saved_slot_present;
static save_data saved_slot;
static s32 mission_ticks;
static const char *cheats_setting;
static const char *levels_setting;
extern void fileSetDifficultyStageTime(save_data *save, LEVEL_SOLO_SEQUENCE level, DIFFICULTY difficulty, s32 time);
extern s32 fileGetSaveStageDifficultyTime(save_data *save, LEVEL_SOLO_SEQUENCE level, DIFFICULTY difficulty);

static char *test_getenv(const char *name)
{
    if (strcmp(name, "SL_UNLOCK_ALL_CHEATS") == 0) return (char *)cheats_setting;
    if (strcmp(name, "SL_UNLOCK_ALL_LEVELS") == 0) return (char *)levels_setting;
    return NULL;
}

void update_menu15_cheat(void)
{
    g_AppendCheatSinglePlayer = g_CheatActivated[CHEAT_ALL_LEVELS] != 0;
}

s32 getMissiontimer(void) { return mission_ticks; }
void fileUnlockStageInFolderAtDifficulty(s32 folder, LEVEL_SOLO_SEQUENCE level,
                                         DIFFICULTY difficulty, s32 time)
{
    if (saved_slot_present && folder == selected_folder_num) {
        s32 old = fileGetSaveStageDifficultyTime(&saved_slot, level, difficulty);
        if (old == 0 || time < old) fileSetDifficultyStageTime(&saved_slot, level, difficulty, time);
    }
}
void fileSaveFolderUnlockCheat(s32 folder, s32 cheat)
{ (void) folder; (void) cheat; earned_cheat = 1; }

save_data *fileGetSaveForFoldernum(u32 folder)
{ return saved_slot_present && folder == (u32)selected_folder_num ? &saved_slot : NULL; }
u32 fileGetSaveFolder(save_data *save) { (void) save; return (u32) selected_folder_num; }
bool fileGetIsCheatUnlocked(save_data *save, s32 cheat)
{ (void) save; (void) cheat; return earned_cheat != 0; }
bool fileIsCradleCompletedForFolder(s32 folder) { (void) folder; return earned_cheat != 0; }
bool fileIsAztecCompletedOnSecretOr00ForFolder(s32 folder) { (void) folder; return earned_cheat != 0; }
bool fileIsEgyptCompletedOn00ForFolder(int folder) { (void) folder; return earned_cheat != 0; }

STAGESTATUS fileIsStageUnlockedAtDifficulty(s32 folder, LEVEL_SOLO_SEQUENCE level,
                                            DIFFICULTY difficulty)
{
    calls++;
    if (folder != selected_folder_num) wrong_folder++;
    if (level < 0 || level >= 20 || difficulty < 0 || difficulty >= 4)
        return STAGESTATUS_LOCKED;
    return status[level][difficulty];
}
s32 fileIs007ModeUnlocked(u32 folder) { return folder == (u32) selected_folder_num && mode007; }
s32 get_debug_007_unlock_flag(void) { return 0; }

static void check(const char *name, int got, int expected)
{
    printf("%s: %s (got %d, expected %d)\n", got == expected ? "PASS" : "FAIL",
           name, got, expected);
    if (got != expected) failures++;
}

int main(void)
{
    int i;
    cheats_setting = "0";
    levels_setting = "0";
    check("All Levels is hidden by default", frontCheckIfCheatIsUnlocked(CHEAT_ALL_LEVELS), 0);
    check("ordinary unearned cheat stays hidden", frontCheckIfCheatIsUnlocked(CHEAT_INVINCIBILITY), 0);
    saved_slot_present = 1;
    memset(&saved_slot, 0, sizeof saved_slot);
    check("incomplete Dam does not earn All Levels", frontCheckIfCheatIsUnlocked(CHEAT_ALL_LEVELS), 0);
    fileSetDifficultyStageTime(&saved_slot, SP_LEVEL_DAM, DIFFICULTY_SECRET, 60);
    check("Dam Secret Agent 1:00 does not count as Agent",
          frontCheckIfCheatIsUnlocked(CHEAT_ALL_LEVELS), 0);
    fileSetDifficultyStageTime(&saved_slot, SP_LEVEL_DAM, DIFFICULTY_AGENT, 61);
    check("save stores Dam Agent 1:01 as 61 seconds",
          fileGetSaveStageDifficultyTime(&saved_slot, SP_LEVEL_DAM, DIFFICULTY_AGENT), 61);
    check("saved Dam Agent 1:01 does not earn All Levels", frontCheckIfCheatIsUnlocked(CHEAT_ALL_LEVELS), 0);
    fileSetDifficultyStageTime(&saved_slot, SP_LEVEL_DAM, DIFFICULTY_AGENT, 60);
    check("save stores Dam Agent 1:00 as 60 seconds",
          fileGetSaveStageDifficultyTime(&saved_slot, SP_LEVEL_DAM, DIFFICULTY_AGENT), 60);
    check("saved Dam Agent 1:00 earns All Levels", frontCheckIfCheatIsUnlocked(CHEAT_ALL_LEVELS), 1);
    check("earning All Levels does not turn it on", g_CheatActivated[CHEAT_ALL_LEVELS], 0);
    check("saved time applies to its folder only", fileIsAllLevelsEarnedForFolder(selected_folder_num + 1), 0);
    saved_slot_present = 0;
    check("missing save never earns All Levels", frontCheckIfCheatIsUnlocked(CHEAT_ALL_LEVELS), 0);
    memset(&saved_slot, 0, sizeof saved_slot);
    cheats_setting = "1";
    check("Make all cheats available includes All Levels", frontCheckIfCheatIsUnlocked(CHEAT_ALL_LEVELS), 1);
    check("Make all cheats available includes ordinary cheats", frontCheckIfCheatIsUnlocked(CHEAT_INVINCIBILITY), 1);
    cheats_setting = "0";
    levels_setting = "1";
    check("launcher All Levels option exposes its cheat", frontCheckIfCheatIsUnlocked(CHEAT_ALL_LEVELS), 1);
    check("launcher All Levels option leaves other cheats locked", frontCheckIfCheatIsUnlocked(CHEAT_INVINCIBILITY), 0);
    sl_cheat_apply_launcher_levels();
    check("launcher All Levels option activates the cheat", g_CheatActivated[CHEAT_ALL_LEVELS], 1);
    check("launcher All Levels option suppresses mission progress", g_AppendCheatSinglePlayer, 1);
    g_CheatActivated[CHEAT_ALL_LEVELS] = 0;
    g_AppendCheatSinglePlayer = 0;
    levels_setting = "0";
    sl_cheat_apply_launcher_levels();
    check("disabled launcher option leaves the cheat off", g_CheatActivated[CHEAT_ALL_LEVELS], 0);
    earned_cheat = 1;
    check("earned ordinary cheat remains available", frontCheckIfCheatIsUnlocked(CHEAT_INVINCIBILITY), 1);
    earned_cheat = 0;
    for (i = 0; i < 20; i++) mission_folder_setup_entries[i].stage_id = i;
    memset(status, 0, sizeof status);
    status[0][DIFFICULTY_AGENT] = STAGESTATUS_UNLOCKED;
    status[0][DIFFICULTY_SECRET] = STAGESTATUS_UNLOCKED;
    status[0][DIFFICULTY_00] = STAGESTATUS_UNLOCKED;
    g_AppendCheatSinglePlayer = 1;
    check("new save with cheats: Dam available at 00 Agent",
          get_highest_unlocked_difficulty_for_level(0), DIFFICULTY_00);
    check("new save with cheats: Facility remains locked",
          get_highest_unlocked_difficulty_for_level(1), -1);
    check("new save with cheats: Silo remains locked",
          get_highest_unlocked_difficulty_for_level(5), -1);

    status[0][DIFFICULTY_AGENT] = STAGESTATUS_COMPLETED;
    status[0][DIFFICULTY_SECRET] = STAGESTATUS_LOCKED;
    status[0][DIFFICULTY_00] = STAGESTATUS_LOCKED;
    status[1][DIFFICULTY_AGENT] = STAGESTATUS_UNLOCKED;
    check("existing save with cheats: completed Dam available",
          get_highest_unlocked_difficulty_for_level(0), DIFFICULTY_AGENT);
    check("existing save with cheats: next unlocked Facility available",
          get_highest_unlocked_difficulty_for_level(1), DIFFICULTY_AGENT);
    check("existing save with cheats: later Silo remains locked",
          get_highest_unlocked_difficulty_for_level(5), -1);

    status[1][DIFFICULTY_SECRET] = STAGESTATUS_UNLOCKED;
    check("existing save with cheats: highest unlocked difficulty selected",
          get_highest_unlocked_difficulty_for_level(1), DIFFICULTY_SECRET);
    g_AppendCheatSinglePlayer = 0;
    check("existing save without cheats: same unlock policy",
          get_highest_unlocked_difficulty_for_level(1), DIFFICULTY_SECRET);

    mode007 = 1;
    status[1][DIFFICULTY_007] = STAGESTATUS_LOCKED;
    g_AppendCheatSinglePlayer = 1;
    check("007 mode unlocked globally: locked mission difficulty remains locked",
          get_highest_unlocked_difficulty_for_level(1), DIFFICULTY_SECRET);
    status[1][DIFFICULTY_007] = STAGESTATUS_UNLOCKED;
    check("007 mode unlocked for mission: difficulty available",
          get_highest_unlocked_difficulty_for_level(1), DIFFICULTY_007);
    g_CheatActivated[CHEAT_ALL_LEVELS] = 1;
    check("All Levels opens a locked Silo without editing save status",
          get_highest_unlocked_difficulty_for_level(5), DIFFICULTY_00);
    check("All Levels opens bonus Egypt at 00 Agent",
          get_highest_unlocked_difficulty_for_level(19), DIFFICULTY_00);
    check("All Levels leaves saved Silo status locked", status[5][DIFFICULTY_AGENT],
          STAGESTATUS_LOCKED);
    g_CheatActivated[CHEAT_ALL_LEVELS] = 0;
    check("switching All Levels off restores the save's locked missions",
          get_highest_unlocked_difficulty_for_level(5), -1);
    check("every status query uses the selected save folder", wrong_folder, 0);
    check("the real menu gate queried the save status", calls > 0, 1);

    /* Exercise the actual mission-end path, including the save-time transition
     * and the notice read by the debrief screen. */
    saved_slot_present = 1;
    memset(&saved_slot, 0, sizeof saved_slot);
    briefingpage = 0;
    selected_difficulty = DIFFICULTY_AGENT;
    mission_folder_setup_entries[0].mission_num = SP_LEVEL_DAM;
    solo_target_time_array[SP_LEVEL_DAM][DIFFICULTY_AGENT] = 120;
    earned_cheat = 1; /* The original Dam cheat was earned on an earlier run. */
    g_AppendCheatSinglePlayer = 0;
    mission_ticks = 61 * 60;
    g_NewCheatUnlocked = 0;
    end_of_mission_briefing();
    check("Dam Agent 1:01 has no new-cheat debrief notice", g_NewCheatUnlocked, 0);
    mission_ticks = 60 * 60;
    end_of_mission_briefing();
    check("Dam Agent 1:00 shows new-cheat debrief notice", g_NewCheatUnlocked, 1);
    check("mission end saved the All Levels qualifying time",
          fileIsAllLevelsEarnedForFolder(selected_folder_num), 1);
    mission_ticks = 54 * 60;
    end_of_mission_briefing();
    check("a later qualifying run does not announce the same unlock again", g_NewCheatUnlocked, 0);
    memset(&saved_slot, 0, sizeof saved_slot);
    earned_cheat = 0;
    mission_ticks = 54 * 60;
    end_of_mission_briefing();
    check("original Dam cheat and All Levels can unlock together", g_NewCheatUnlocked, 1);
    check("original Dam cheat remains earned", earned_cheat, 1);
    memset(&saved_slot, 0, sizeof saved_slot);
    earned_cheat = 1;
    g_AppendCheatSinglePlayer = 1;
    g_NewCheatUnlocked = 0;
    end_of_mission_briefing();
    check("cheat-assisted run does not announce All Levels", g_NewCheatUnlocked, 0);
    return failures ? 1 : 0;
}
