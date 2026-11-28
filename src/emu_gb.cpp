// Game Boy / Game Boy Color on gnuboy.
extern "C" {
#include <gnuboy.h>
}
#include "emu.h"
#include "hw.h"
#include "clock.h"
#include "ui.h"
#include "rom.h"
#include "cheats.h"

extern "C" void gb_hw_write(unsigned a, uint8_t b);
#include <Preferences.h>

static uint16_t *fb[2];
static int cur = 0;
static int64_t audioUs = 0;
static bool audioMuted = false;                            // fast-forward frames make no sound

static void videoCb(void *) {
  if (videoSubmit(fb[cur], PIX_565BE, GB_WIDTH, GB_HEIGHT, GB_WIDTH, nullptr)) {
    cur ^= 1;
    gnuboy_set_framebuffer(fb[cur]);
  }
}

static void audioCb(void *buffer, size_t length) {   // length in int16 samples (stereo pairs)
  if (audioMuted) return;
  int64_t t = esp_timer_get_time();
  audioSubmit((const int16_t *)buffer, length / 2);
  audioUs += esp_timer_get_time() - t;
}

static const char *paletteName(int p) {
  static char buf[8];
  switch (p) {
    case GB_PALETTE_DMG: return "DMG";
    case GB_PALETTE_MGB0: return "Pocket";
    case GB_PALETTE_MGB1: return "Light";
    case GB_PALETTE_CGB: return "GBC";
    case GB_PALETTE_SGB: return "SGB";
  }
  snprintf(buf, sizeof(buf), "%d", p + 1);
  return buf;
}

static uint8_t *zipData;
static int16_t *snd;

// Hand everything back so the launcher (and the BLE pad) carry on without a restart.
static void cheatRam(uint32_t addr, uint8_t v) { gb_hw_write(addr, v); }

static int cheatRom(uint32_t addr, uint8_t **out, int max) {
  int n = 0;
  if (addr < 0x4000) {
    if (uint8_t *b = gnuboy_get_bank(0)) out[n++] = b + addr;
  } else {
    for (int bank = 1; bank < gnuboy_get_bank_count() && n < max; bank++)
      if (uint8_t *b = gnuboy_get_bank(bank)) out[n++] = b + (addr - 0x4000);
  }
  return n;
}

static void cleanup() {
  videoWaitIdle();
  cheatsUnload();
  gnuboy_free_rom();
  free(zipData);
  zipData = nullptr;
  for (int i = 0; i < 2; i++) { free(fb[i]); fb[i] = nullptr; }
  free(snd);
  snd = nullptr;
}

void runGB(const char *path) {
  for (int i = 0; i < 2; i++) fb[i] = (uint16_t *)fastAlloc(GB_WIDTH * GB_HEIGHT * 2);
  const size_t sndLen = 4096;                              // int16s; more than one frame, so one callback per frame
  snd = (int16_t *)heap_caps_malloc(sndLen * 2, MALLOC_CAP_INTERNAL);

  if (gnuboy_init(AUDIO_RATE, GB_AUDIO_STEREO_S16, GB_PIXEL_565_BE, &videoCb, &audioCb) < 0) {
    uiMessage("Error", "gnuboy init failed", TFT_RED); delay(3000); cleanup(); return;
  }
  gnuboy_set_framebuffer(fb[cur]);
  gnuboy_set_soundbuffer(snd, sndLen);
  int loaded;
  if (isZip(path)) {
    size_t size;
    uint8_t *data = zipLoad(path, &size, 0x4000);
    if (data && size > 0x150 && data[0x148] < 9) {          // pad up to the size the header declares
      size_t declared = (size_t)0x8000 << data[0x148];
      if (declared > size) { data = (uint8_t *)ps_realloc(data, declared); memset(data + size, 0xFF, declared - size); size = declared; }
    }
    zipData = data;
    loaded = data ? gnuboy_load_rom(data, (size + 0x3FFF) & ~0x3FFF) : -1;
  } else loaded = gnuboy_load_rom_file(path);
  if (loaded < 0) {
    uiMessage("Error", "Cannot load this ROM", TFT_RED); delay(3000); cleanup(); return;
  }

  Preferences prefs;
  prefs.begin("retro", true);
  int palette = prefs.getInt("gbpal", GB_PALETTE_CGB);
  prefs.end();
  gnuboy_set_palette((gb_palette_t)palette);
  gnuboy_reset(true);

  String sram = savePath(path, "sav"), state = savePath(path, "sta");
  gnuboy_load_sram(sram.c_str());
  String resume = savePath(path, "auto");                  // where the last session stopped
  gnuboy_load_state(resume.c_str());
  cheatsLoad(path, {'G', cheatRam, cheatRom});

  // Game clock (Pokemon Gold/Silver/Crystal...): <name>.rtc keeps the real time and the game
  // clock of the last save. With the real time known, the clock moves on by the time the
  // console was off; otherwise it carries on from where it was.
  const bool hasRtc = gnuboy_has_rtc();
  String rtcFile = savePath(path, "rtc");
  long long rtcBase = 0;                                    // real time at rtcStart
  uint32_t rtcStart = millis();
  if (hasRtc) {
    long long t = 0;
    unsigned long c = 0;
    FILE *f = fopen(rtcFile.c_str(), "r");
    bool have = f && fscanf(f, "%lld %lu", &t, &c) == 2;
    if (f) fclose(f);
    if (have) {
      long long off = clockValid() ? max(0LL, (long long)clockNow() - t) : 0;
      gnuboy_rtc_set_seconds(c + off);
      Serial.printf("game clock: +%lld s while off\n", off);
    }
    rtcBase = clockValid() ? (long long)clockNow() : have ? t : 0;
  }
  auto saveBattery = [&]() {
    gnuboy_save_sram(sram.c_str(), false);
    if (!hasRtc || !rtcBase) return;
    FILE *f = fopen(rtcFile.c_str(), "w");
    if (!f) return;
    fprintf(f, "%lld %lu\n", rtcBase + (millis() - rtcStart) / 1000, (unsigned long)gnuboy_rtc_seconds());
    fclose(f);
  };

  MenuOption opts[] = {{"Palette", &palette, GB_PALETTE_COUNT, paletteName}};
  int optCount = gnuboy_get_hwtype() == GB_HW_CGB ? 0 : 1;   // colour games bring their own palette
  FramePacer pacer(60);
  int sramTimer = 0;
  int lastPad = -1;

  tft.fillScreen(TFT_BLACK);
  videoInvalidate();
  for (;;) {
    uint32_t b = inputRead();
    gameHotkeys(b);
    if (b & BTN_MENU) {
      if (gnuboy_sram_dirty() || hasRtc) saveBattery();
      int oldPal = palette;
      int act = gameMenu(path, opts, optCount);
      if (palette != oldPal) {
        gnuboy_set_palette((gb_palette_t)palette);
        prefs.begin("retro", false); prefs.putInt("gbpal", palette); prefs.end();
      }
      if (act == MENU_EXIT) {                               // no resume point while ROM cheats are on
        if (cheatsPatchingRom()) remove(resume.c_str()); else gnuboy_save_state(resume.c_str());
        break;
      }
      if (act == MENU_RESET) gnuboy_reset(true);
      if (act == MENU_CHEATS) cheatsMenu();
      if (act == MENU_SAVE) uiMessage("Save state", gnuboy_save_state(state.c_str()) == 0 ? "Saved" : "Failed");
      if (act == MENU_LOAD) uiMessage("Load state", gnuboy_load_state(state.c_str()) == 0 ? "Loaded" : "No saved state");
      if (act == MENU_SAVE || act == MENU_LOAD) { delay(700); tft.fillScreen(TFT_BLACK); videoInvalidate(); }
      lastPad = -1;
      continue;
    }

    int pad = 0;
    if (b & BTN_UP) pad |= GB_PAD_UP;
    if (b & BTN_DOWN) pad |= GB_PAD_DOWN;
    if (b & BTN_LEFT) pad |= GB_PAD_LEFT;
    if (b & BTN_RIGHT) pad |= GB_PAD_RIGHT;
    if (b & (BTN_A | BTN_X)) pad |= GB_PAD_A;
    if (b & (BTN_B | BTN_Y)) pad |= GB_PAD_B;
    if (b & BTN_START) pad |= GB_PAD_START;
    if (b & BTN_SELECT) pad |= GB_PAD_SELECT;
    if (pad != lastPad) { gnuboy_set_pad(pad); lastPad = pad; }

    // Hold L2/R2: run 3 frames per step, showing and sounding only the last
    int runs = (b & BTN_FF) ? 3 : 1;
    audioMuted = true;
    for (int i = 1; i < runs; i++) { gnuboy_run(false); cheatsApply(); }
    audioMuted = false;
    int64_t t0 = esp_timer_get_time();
    audioUs = 0;
    bool draw = pacer.drawThisFrame();
    gnuboy_run(draw);
    cheatsApply();
    pacer.done(draw, esp_timer_get_time() - t0 - audioUs);

    // Battery save a few seconds after the game last wrote to it
    if (gnuboy_sram_dirty()) {
      if (++sramTimer > 300) { saveBattery(); sramTimer = 0; }
    } else sramTimer = 0;
  }
  if (gnuboy_sram_dirty() || hasRtc) saveBattery();       // (the clock is saved even without a game save)
  cleanup();
}
