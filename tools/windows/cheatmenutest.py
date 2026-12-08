"""Compile the real menu and mission gates against fresh and progressed saves.

usage: cheatmenutest.py <work directory> [--gcc <native gcc>]
The source function is copied verbatim into the isolated harness. No ROM,
window, real save folder, or full-game linker is required.
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "src/game/front.c"
CHEAT_SOURCE = ROOT / "src/native/sl_cheat.c"
FILE_SOURCE = ROOT / "src/game/file2.c"
BRIEF_SOURCE = ROOT / "src/game/file.c"
TEST = ROOT / "tools/windows/test-cheat-mission-select.c"
FLAGS = ["-DVERSION_US", "-DLANG_US", "-DREFRESH_NTSC", "-DTARGET_N64",
         "-D_LANGUAGE_C", "-mno-ms-bitfields", "-std=gnu89", "-fms-extensions",
         "-fno-builtin", "-fno-common", "-O1", "-fno-strict-aliasing",
         "-I.", "-Iinclude", "-Iinclude/PR", "-Isrc", "-Isrc/game",
         "-Isrc/inflate", "-Isrc/libultra"]


def function_body(source, signature):
    start = source.index(signature + "\n{")
    opening = source.index("{", start)
    depth = 0
    for pos in range(opening, len(source)):
        if source[pos] == "{":
            depth += 1
        elif source[pos] == "}":
            depth -= 1
            if depth == 0:
                return source[start:pos + 1]
    raise ValueError("unterminated mission-select gate")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("work", type=Path)
    ap.add_argument("--gcc", default="gcc")
    ap.add_argument("--source", type=Path, default=SOURCE,
                    help="front.c source to test (defaults to the working tree)")
    args = ap.parse_args()
    args.work.mkdir(parents=True, exist_ok=True)
    source = args.source.read_text(encoding="utf-8")
    cheat_source = CHEAT_SOURCE.read_text(encoding="utf-8")
    file_source = FILE_SOURCE.read_text(encoding="utf-8")
    brief_source = BRIEF_SOURCE.read_text(encoding="utf-8")
    functions = [
        function_body(cheat_source, "int sl_cheat_menu_unlock_all(void)"),
        function_body(cheat_source, "int sl_cheat_launch_all_levels(void)"),
        function_body(cheat_source, "void sl_cheat_apply_launcher_levels(void)"),
        function_body(file_source, "s32 fileGetSaveStageDifficultyTime(save_data* save, LEVEL_SOLO_SEQUENCE levelid, DIFFICULTY difficulty)"),
        function_body(file_source, "void fileSetDifficultyStageTime(save_data *save, LEVEL_SOLO_SEQUENCE levelid, DIFFICULTY difficulty, s32 newtime)"),
        function_body(file_source, "bool fileIsAllLevelsEarnedForFolder(s32 foldernum)"),
        function_body(brief_source, "void end_of_mission_briefing(void)"),
        function_body(source, "s32 frontCheckIfCheatIsUnlocked(s32 cheat)"),
        function_body(source, "s32 get_highest_unlocked_difficulty_for_level(s32 arg0)"),
    ]
    generated = args.work / "cheat-menu-under-test.c"
    menu_macro = next(line for line in source.splitlines()
                      if line.startswith("#define SL_MENU_CHEAT_AVAILABLE(query) (sl_cheat_menu_unlock_all()"))
    generated.write_text(f'#include "{TEST.as_posix()}"\n'
                         '#define getenv test_getenv\n'
                         + menu_macro + '\n\n'
                         + "\n\n".join(functions) + "\n", encoding="utf-8")
    exe = args.work / "cheatmenutest.exe"
    env = dict(os.environ)
    env["PATH"] = str(Path(args.gcc).resolve().parent) + os.pathsep + env.get("PATH", "")
    built = subprocess.run([args.gcc, *FLAGS, str(generated), "-o", str(exe)],
                           cwd=ROOT, env=env, capture_output=True, text=True)
    if built.returncode:
        print(built.stdout + built.stderr, file=sys.stderr)
        return built.returncode
    tested = subprocess.run([str(exe)], cwd=ROOT, env=env,
                            capture_output=True, text=True)
    print(tested.stdout + tested.stderr)
    return tested.returncode


if __name__ == "__main__":
    sys.exit(main())
