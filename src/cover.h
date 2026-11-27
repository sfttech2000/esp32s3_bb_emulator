#pragma once
// Box art for the game list, from the pictures an EmulationStation / ArkOS card already has
// (downloaded_images next to the games) or a /covers folder. PNG or JPG, any size.
#include <Arduino.h>

// Card-relative ROM path ("/gb/Tetris.zip") -> full path of its picture, or "" when there is none.
String coverFind(const char *romPath);

// Decode and draw it scaled to fit the box (centred, aspect kept). false if it can't be read.
bool coverDraw(const String &file, int x, int y, int w, int h);

// The shop logo (src/logo_png.h) with its top centred at y.
void drawLogo(int y);
