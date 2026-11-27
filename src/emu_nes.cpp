// NES / Famicom on nofrendo.
extern "C" {
#include <nofrendo.h>
#include "nes/state.h"
#include "nes/rom.h"
#include "nes/input.h"
#include "nes/mem.h"
}
#include "emu.h"
#include "hw.h"
#include "ui.h"
#include "rom.h"
#include "cheats.h"
#include <Preferences.h>

static uint8_t *fb[2];
static int cur = 0;
static uint16_t pal[256];
static nes_t *nes;

static void blit(uint8_t *) {
  int crop = nes->overscan;                 // the PPU's top/bottom 8 lines are hidden on a real TV
  const uint8_t *start = fb[cur] + crop * NES_SCREEN_PITCH + NES_SCREEN_OVERDRAW;
  if (videoSubmit(start, PIX_PAL8, NES_SCREEN_WIDTH, NES_SCREEN_HEIGHT - crop * 2, NES_SCREEN_PITCH, pal)) cur ^= 1;
}

static void buildPalette(int n) {
  uint16_t *p = (uint16_t *)nofrendo_buildpalette((nespal_t)n, 16);
  for (int i = 0; i < 256; i++) pal[i] = (p[i] >> 8) | (p[i] << 8);
  free(p);
}

static const char *paletteName(int p) {
  static const char *n[] = {"Nofrendo", "Composite", "NES Classic", "NTSC", "PVM", "Smooth"};
  return n[p];
}

static uint8_t *zipData;

static void cheatRam(uint32_t addr, uint8_t v) { mem_putbyte(addr, v); }

// A Game Genie address can sit in any 8 KB PRG bank, so offer that spot in each of them
// (only the one mapped there on a cart small enough to have no bank switching).
static int cheatRom(uint32_t addr, uint8_t **out, int max) {
  if (addr < 0x8000 || !nes->cart->prg_rom) return 0;
  int size = nes->cart->prg_rom_banks * ROM_PRG_BANK_SIZE;
  if (size <= 0) return 0;
  if (size <= 0x8000) { out[0] = nes->cart->prg_rom + (addr - 0x8000) % size; return 1; }
  int n = 0;
  for (int off = addr & 0x1FFF; off < size && n < max; off += 0x2000) out[n++] = nes->cart->prg_rom + off;
  return n;
}

static void cleanup() {
  videoWaitIdle();
  cheatsUnload();
  nes_shutdown();
  free(zipData);
  zipData = nullptr;
  for (int i = 0; i < 2; i++) { free(fb[i]); fb[i] = nullptr; }
}

void runNES(const char *path) {
  for (int i = 0; i < 2; i++) fb[i] = (uint8_t *)fastAlloc(NES_SCREEN_PITCH * NES_SCREEN_HEIGHT);
  nes = nes_init(SYS_DETECT, AUDIO_RATE, true, "/sdcard/bios/fds_bios.bin");
  if (!nes) { uiMessage("Error", "NES init failed", TFT_RED); delay(3000); cleanup(); return; }
  int ret = -1;
  if (isZip(path)) {
    size_t size;
    uint8_t *data = zipLoad(path, &size, 0x2000);
    zipData = data;
    if (data) ret = nes_insertcart(rom_loadmem(data, size));
  } else ret = nes_loadfile(path);
  if (ret < 0) {
    uiMessage("Error", ret == -2 ? "Unsupported mapper" : ret == -3 ? "Needs /bios/fds_bios.bin" : "Cannot load this ROM", TFT_RED);
    delay(3000);
    cleanup();
    return;
  }
  nes->blit_func = blit;

  Preferences prefs;
  prefs.begin("retro", true);
  int palette = prefs.getInt("nespal", NES_PALETTE_PVM);
  prefs.end();
  buildPalette(palette);
  ppu_setopt(PPU_LIMIT_SPRITES, 1);

  String sram = savePath(path, "sav"), state = savePath(path, "sta");
  if (nes->cart->battery) rom_loadsram(sram.c_str());
  nes_setvidbuf(fb[cur]);
  nes_emulate(false);
  nes_emulate(false);
  String resume = savePath(path, "auto");                  // where the last session stopped
  state_load(resume.c_str());
  cheatsLoad(path, {'N', cheatRam, cheatRom});

  MenuOption opts[] = {{"Palette", &palette, NES_PALETTE_COUNT, paletteName}};
  FramePacer pacer(nes->refresh_rate);

  tft.fillScreen(TFT_BLACK);
  videoInvalidate();
  for (;;) {
    uint32_t b = inputRead();
    gameHotkeys(b);
    if (b & BTN_MENU) {
      if (nes->cart->battery) rom_savesram(sram.c_str());
      int oldPal = palette;
      int act = gameMenu(path, opts, 1);
      if (palette != oldPal) {
        buildPalette(palette);
        prefs.begin("retro", false); prefs.putInt("nespal", palette); prefs.end();
      }
      if (act == MENU_EXIT) {                               // no resume point while ROM cheats are on
        if (cheatsPatchingRom()) remove(resume.c_str()); else state_save(resume.c_str());
        break;
      }
      if (act == MENU_RESET) nes_reset(true);
      if (act == MENU_CHEATS) cheatsMenu();
      if (act == MENU_SAVE) uiMessage("Save state", state_save(state.c_str()) == 0 ? "Saved" : "Failed");
      if (act == MENU_LOAD) uiMessage("Load state", state_load(state.c_str()) == 0 ? "Loaded" : "No saved state");
      if (act == MENU_SAVE || act == MENU_LOAD) { delay(700); tft.fillScreen(TFT_BLACK); videoInvalidate(); }
      continue;
    }

    int pad = 0;
    if (b & BTN_UP) pad |= NES_PAD_UP;
    if (b & BTN_DOWN) pad |= NES_PAD_DOWN;
    if (b & BTN_LEFT) pad |= NES_PAD_LEFT;
    if (b & BTN_RIGHT) pad |= NES_PAD_RIGHT;
    if (b & (BTN_A | BTN_X)) pad |= NES_PAD_A;
    if (b & (BTN_B | BTN_Y)) pad |= NES_PAD_B;
    if (b & BTN_START) pad |= NES_PAD_START;
    if (b & BTN_SELECT) pad |= NES_PAD_SELECT;
    input_update(0, pad);

    // Hold L2/R2: run 3 frames per step, showing and sounding only the last
    int runs = (b & BTN_FF) ? 3 : 1;
    for (int i = 1; i < runs; i++) { nes_emulate(false); cheatsApply(); }
    int64_t t0 = esp_timer_get_time();
    bool draw = pacer.drawThisFrame();
    nes_setvidbuf(fb[cur]);
    nes_emulate(draw);
    cheatsApply();
    pacer.done(draw, esp_timer_get_time() - t0);
    audioSubmit((const int16_t *)nes->apu->buffer, nes->apu->samples_per_frame);
  }
  if (nes->cart->battery) rom_savesram(sram.c_str());
  cleanup();
}
