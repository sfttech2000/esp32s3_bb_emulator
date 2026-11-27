#pragma once
// Board glue for the ES3C28P: screen (scaled frame push on a core-0 task), ES8311 audio,
// buttons (BLE pad + BOOT key), microSD and saved settings.
#include <Arduino.h>
#include <TFT_eSPI.h>

#define SCREEN_W 320
#define SCREEN_H 240
#define AUDIO_RATE 32000

extern TFT_eSPI tft;

// ---- buttons (emulator-neutral bits)
enum {
  BTN_UP = 1 << 0, BTN_DOWN = 1 << 1, BTN_LEFT = 1 << 2, BTN_RIGHT = 1 << 3,
  BTN_A = 1 << 4, BTN_B = 1 << 5, BTN_START = 1 << 6, BTN_SELECT = 1 << 7,
  BTN_X = 1 << 8, BTN_Y = 1 << 9, BTN_L = 1 << 10, BTN_R = 1 << 11,
  BTN_MENU = 1 << 12,                 // + and - together (Start+Select), or the BOOT key
  BTN_FF = 1 << 13,                   // L2 or R2: fast forward while held
};
void inputBegin();
uint32_t inputRead();                 // held now
uint32_t inputPressed();              // newly pressed since the previous inputPressed() (with key repeat on the d-pad)
bool inputPadConnected();
void inputSetBluetooth(bool on);      // BLE pad on/off (off drops the pad); back on at every start
bool inputBluetooth();
// Capacitive touch: true once per new touch, with landscape screen coordinates.
bool touchTapped(int &x, int &y);
int inputSerialPlay();               // serial test hook: game index to start, or -1
String inputSerialFind();            // serial test hook: name to move the list cursor to, or ""

// ---- screen
enum PixFmt { PIX_565BE, PIX_PAL8 };  // RGB565 big-endian, or 8-bit indices into a big-endian RGB565 palette
enum Scale { SCALE_FIT, SCALE_1X, SCALE_FULL, SCALE_COUNT };
void videoBegin();
// Queue a frame for the screen. An accepted buffer must stay untouched until a later
// videoSubmit() is accepted (the emulators double-buffer). w/h is the visible area, stride in pixels.
bool videoSubmit(const void *buf, PixFmt fmt, int w, int h, int stride, const uint16_t *pal);  // false = dropped (panel busy)
int videoShownFrames();               // frames that reached the panel so far
void videoNote(const char *text, int ms);   // brief note in the top-left corner
void videoSetFpsOverlay(bool on);     // frame-rate number in the corner
bool videoFpsOverlay();
void videoWaitIdle();                 // before drawing on tft directly
void videoInvalidate();               // clear the borders on the next frame
void videoSetScale(int s);
int videoScale();
void videoBacklight(int pct);         // 10..100 %
int videoBacklightLevel();

// ---- audio (blocks when the buffer is full, which paces the emulation)
void audioBegin();
void audioSubmit(const int16_t *stereo, int frames);
void audioSetVolume(int v);           // 0..10
int audioVolume();
void audioSilence();

// ---- memory
// Fast internal RAM when enough stays free for the SD card, BLE and the cores; PSRAM otherwise.
void *fastAlloc(size_t size);

// ---- storage
bool sdBegin();
bool sdMounted();
void sdMkdir(const char *cardPath);   // "/saves" -> creates /sdcard/saves
void settingsLoad();
void settingsSave();
