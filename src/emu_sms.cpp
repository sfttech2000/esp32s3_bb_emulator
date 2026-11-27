// Master System / Game Gear / SG-1000 on smsplus.
// (board headers first: smsplus #defines bitmap, cart, input and option)
#include "emu.h"
#include "hw.h"
#include "ui.h"
#include "rom.h"
#include "cheats.h"
extern "C" {
#include <smsplus.h>
}

static uint8_t *fb[2];
static int cur = 0;
static uint16_t pal[256];
static int16_t mix[2 * 1024];

static bool saveState(const char *file) {
  FILE *f = fopen(file, "wb");
  if (!f) return false;
  system_save_state(f);
  fclose(f);
  return true;
}

static bool loadState(const char *file) {
  FILE *f = fopen(file, "rb");
  if (!f) return false;
  system_load_state(f);
  fclose(f);
  return true;
}

static void saveSram(const String &file) {
  if (!sms.save) return;
  FILE *f = fopen(file.c_str(), "wb");
  if (!f) return;
  fwrite(cart.sram, 0x8000, 1, f);
  fclose(f);
}

static uint8_t *romBuffer;   // what load_rom() was handed (or the start of the zip it came from)

static void cheatRam(uint32_t addr, uint8_t v) {
  if (addr >= 0xC000 && sms.wram) sms.wram[addr & 0x1FFF] = v;     // work RAM (and its mirror)
}

// A Game Genie address can sit in any 16 KB ROM page; offer that spot in each of them
// (only the mapped one on a cart small enough to have no paging).
static int cheatRom(uint32_t addr, uint8_t **out, int max) {
  if (!cart.rom || cart.pages <= 0) return 0;
  int size = cart.pages * 0x4000;
  if (size <= 0xC000) { out[0] = cart.rom + addr % size; return 1; }
  int n = 0;
  for (int off = addr & 0x3FFF; off < size && n < max; off += 0x4000) out[n++] = cart.rom + off;
  return n;
}

static void cleanup() {
  videoWaitIdle();
  cheatsUnload();
  system_shutdown();
  free(romBuffer);
  romBuffer = nullptr;
  cart.rom = nullptr;
  free(cart.sram);
  cart.sram = nullptr;
  for (int i = 0; i < 2; i++) { free(fb[i]); fb[i] = nullptr; }
}

void runSMS(const char *path, bool sg1000) {
  for (int i = 0; i < 2; i++) fb[i] = (uint8_t *)fastAlloc(SMS_WIDTH * SMS_HEIGHT);
  system_reset_config();
  option.sndrate = AUDIO_RATE;
  option.overscan = 0;
  option.extra_gg = 0;
  option.tms_pal = 0;
  option.console = sg1000 ? 5 : 0;
  bool loaded;
  if (isZip(path)) {
    size_t size;
    uint8_t *data = zipLoad(path, &size, 0x4000, 0x4000);
    romBuffer = data;
    if (data && size > 0x4000 && ((size / 512) & 1)) { data += 512; size -= 512; }   // skip a copier header
    loaded = data && load_rom(data, max((size + 0x3FFF) & ~0x3FFF, (size_t)0x4000), size);
  } else {
    loaded = load_rom_file(path);
    romBuffer = loaded ? cart.rom : nullptr;
  }
  if (!loaded) { uiMessage("Error", "Cannot load this ROM", TFT_RED); delay(3000); cleanup(); return; }

  bitmap.width = SMS_WIDTH;
  bitmap.height = SMS_HEIGHT;
  bitmap.pitch = SMS_WIDTH;
  bitmap.data = fb[cur];
  system_poweron();

  String sram = savePath(path, "sav"), state = savePath(path, "sta");
  if (FILE *f = fopen(sram.c_str(), "rb")) { fread(cart.sram, 0x8000, 1, f); fclose(f); sms.save = 1; }
  String resume = savePath(path, "auto");                  // where the last session stopped
  loadState(resume.c_str());
  cheatsLoad(path, {'S', cheatRam, cheatRom});

  FramePacer pacer(sms.display == DISPLAY_NTSC ? FPS_NTSC : FPS_PAL);

  tft.fillScreen(TFT_BLACK);
  videoInvalidate();
  for (;;) {
    uint32_t b = inputRead();
    gameHotkeys(b);
    if (b & BTN_MENU) {
      saveSram(sram);
      int act = gameMenu(path);
      if (act == MENU_EXIT) { saveState(resume.c_str()); break; }
      if (act == MENU_RESET) system_reset();
      if (act == MENU_CHEATS) cheatsMenu();
      if (act == MENU_SAVE) uiMessage("Save state", saveState(state.c_str()) ? "Saved" : "Failed");
      if (act == MENU_LOAD) uiMessage("Load state", loadState(state.c_str()) ? "Loaded" : "No saved state");
      if (act == MENU_SAVE || act == MENU_LOAD) { delay(700); tft.fillScreen(TFT_BLACK); videoInvalidate(); }
      continue;
    }

    input.pad[0] = input.pad[1] = input.system = 0;
    if (b & BTN_UP) input.pad[0] |= INPUT_UP;
    if (b & BTN_DOWN) input.pad[0] |= INPUT_DOWN;
    if (b & BTN_LEFT) input.pad[0] |= INPUT_LEFT;
    if (b & BTN_RIGHT) input.pad[0] |= INPUT_RIGHT;
    if (b & (BTN_A | BTN_X)) input.pad[0] |= INPUT_BUTTON2;
    if (b & (BTN_B | BTN_Y)) input.pad[0] |= INPUT_BUTTON1;
    if (IS_GG) {
      if (b & BTN_START) input.system |= INPUT_START;
      if (b & BTN_SELECT) input.system |= INPUT_PAUSE;
    } else {
      if (b & BTN_START) input.system |= INPUT_PAUSE;
      if (b & BTN_SELECT) input.system |= INPUT_START;
    }

    // Hold L2/R2: run 3 frames per step, showing and sounding only the last
    int runs = (b & BTN_FF) ? 3 : 1;
    for (int i = 1; i < runs; i++) { system_frame(1); cheatsApply(); }
    int64_t t0 = esp_timer_get_time();
    bool draw = pacer.drawThisFrame();
    system_frame(!draw);
    cheatsApply();
    if (draw) {
      render_copy_palette(pal);
      const uint8_t *start = fb[cur] + bitmap.viewport.x;
      if (videoSubmit(start, PIX_PAL8, bitmap.viewport.w, bitmap.viewport.h, SMS_WIDTH, pal)) {
        cur ^= 1;
        bitmap.data = fb[cur];
      }
    }
    pacer.done(draw, esp_timer_get_time() - t0);

    int n = min(snd.sample_count, 1024);
    for (int i = 0; i < n; i++) {
      int l = snd.stream[0][i] * 11 / 4, r = snd.stream[1][i] * 11 / 4;
      mix[i * 2] = constrain(l, -32768, 32767);
      mix[i * 2 + 1] = constrain(r, -32768, 32767);
    }
    audioSubmit(mix, n);
  }
  saveSram(sram);
  cleanup();
}
