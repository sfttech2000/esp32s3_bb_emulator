#pragma once
// The built-in cheat pack: libretro-database cheats (CC BY-SA 4.0) for every system here,
// in the "cheats" flash partition, found by the ROM's CRC32 (or by name). Built by
// tools/make_cheatpack.py.
#include <Arduino.h>

bool packReady();
int packFind(char system, uint32_t crc);                 // game index, or -1
// Games whose names share the most words with romName, best first; returns how many.
int packSuggest(char system, const char *romName, int *out, int max);
const char *packName(int game);
// That game's cheats as "description<TAB>code\n" lines, in PSRAM (caller frees), or nullptr.
char *packCheatText(int game);
