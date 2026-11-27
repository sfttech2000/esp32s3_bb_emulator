#pragma once
// Shared screens: message box, the in-game menu, and save-file paths.
#include <Arduino.h>

enum MenuAction { MENU_RESUME, MENU_SAVE, MENU_LOAD, MENU_CHEATS, MENU_RESET, MENU_EXIT };

// An emulator-specific setting shown in the in-game menu (e.g. the Game Boy palette).
struct MenuOption {
  const char *label;
  int *value;
  int count;
  const char *(*name)(int value);
};

int gameMenu(const char *title, MenuOption *extra = nullptr, int extraCount = 0);
void uiMessage(const char *title, const char *msg, uint16_t color = 0xFFE0);
// In-game shortcuts shared by every emulator: L / R = volume down / up.
void gameHotkeys(uint32_t held);
// On-screen keyboard: 4 rows of 10 characters (' ' types a space). D-pad moves, A types,
// B deletes, + done, - cancel. false when cancelled or left empty.
bool uiKeyboard(const char *title, String &text, const char *const rows[4], int maxLen);
void waitRelease();                       // until every button is up

// "/sdcard/saves/<rom name>.<ext>" (creates /sdcard/saves)
String savePath(const char *romPath, const char *ext);
