#pragma once
// Cheat codes: a list per game kept in /cheats/<rom name>.cht (RetroArch .cht format, so files
// from libretro-database work), switched on and off from the in-game menu, and new codes typed
// in with the pad.
//
// Formats understood:
//   all systems    AAAA:VV          write VV to address AAAA every frame
//   Game Boy       01VVLLHH         GameShark (RAM write)
//                  ABC-DEF(-GHI)    Game Genie (ROM patch)
//   NES            SXIOPO(VN)       Game Genie, 6 or 8 letters (ROM patch)
//                  AAAAVV           Pro Action Replay (RAM write)
//   SMS / GG       00AAAA-VV        Action Replay (RAM write)
//                  ABC-DEF-GHI      Game Genie (ROM patch, same encoding as the Game Boy one)
// Several codes in one cheat are joined with '+'.
#include <Arduino.h>

// What a core provides so cheats can reach its memory.
struct CheatTarget {
  char system;                                          // 'G' Game Boy, 'N' NES, 'S' Master System / GG / SG
  void (*ramWrite)(uint32_t addr, uint8_t value);
  // Every ROM byte that can show up at a CPU address (one per bank); returns how many.
  int (*romBytes)(uint32_t addr, uint8_t **out, int max);
};

void cheatsLoad(const char *romPath, const CheatTarget &target);
void cheatsApply();                                     // once per emulated frame
void cheatsMenu();                                      // list / toggle / add codes
void cheatsUnload();                                    // undo ROM patches, free the list
// true while a Game Genie style cheat has changed the ROM: a mistyped one can hang the game,
// so the runners don't keep a resume point then.
bool cheatsPatchingRom();
