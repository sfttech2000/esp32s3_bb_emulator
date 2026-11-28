#include "ui.h"
#include "hw.h"
#include <SD_MMC.h>

#define C_BG     0x0000
#define C_PANEL  0x18E3
#define C_TEXT   0xFFFF
#define C_DIM    0x8410
#define C_ACCENT 0xFD20

void gameHotkeys(uint32_t held) {
  static uint32_t last = 0;
  uint32_t pressed = held & ~last;
  last = held;
  int dir = (pressed & BTN_R) ? 1 : (pressed & BTN_L) ? -1 : 0;
  if (!dir) return;
  audioSetVolume(audioVolume() + dir);
  settingsSave();
  char txt[12];
  snprintf(txt, sizeof(txt), "VOL %d", audioVolume());
  videoNote(txt, 1500);
}

bool uiKeyboard(const char *title, String &text, const char *const rows[], int maxLen, int pages) {
  const int x0 = 30, y0 = 92, cw = 26, ch = 24;
  int cx = 0, cy = 0, page = 0;
  bool redraw = true;
  videoWaitIdle();
  tft.fillRect(10, 20, 300, 200, C_PANEL);
  tft.drawRect(10, 20, 300, 200, C_ACCENT);
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(C_ACCENT, C_PANEL);
  tft.drawString(title, SCREEN_W / 2, 26, 2);
  tft.setTextColor(C_DIM, C_PANEL);
  tft.drawString(pages > 1 ? "A type B del Y abc/ABC/#  + done - cancel" : "A type  B delete  + done  - cancel",
                 SCREEN_W / 2, 198, 2);
  waitRelease();
  for (;;) {
    if (redraw) {
      tft.fillRect(20, 48, 280, 30, TFT_BLACK);
      tft.setTextDatum(ML_DATUM);
      tft.setTextColor(TFT_WHITE, TFT_BLACK);
      String shown = text + "_";                         // the end of a long text
      while (shown.length() > 1 && tft.textWidth(shown, 4) > 268) shown.remove(0, 1);
      tft.drawString(shown, 26, 63, 4);
      for (int r = 0; r < 4; r++)
        for (int c = 0; c < 10; c++) {
          bool sel = r == cy && c == cx;
          uint16_t bg = sel ? C_ACCENT : C_PANEL;
          tft.fillRect(x0 + c * cw, y0 + r * ch, cw - 2, ch - 2, bg);
          tft.setTextDatum(MC_DATUM);
          tft.setTextColor(sel ? TFT_BLACK : C_TEXT, bg);
          char s[2] = {rows[page * 4 + r][c], 0};
          tft.drawString(s[0] == ' ' ? "sp" : s, x0 + c * cw + cw / 2 - 1, y0 + r * ch + ch / 2, 2);
        }
      redraw = false;
    }
    uint32_t p = inputPressed();
    if (p & BTN_LEFT) { cx = (cx + 9) % 10; redraw = true; }
    if (p & BTN_RIGHT) { cx = (cx + 1) % 10; redraw = true; }
    if (p & BTN_UP) { cy = (cy + 3) % 4; redraw = true; }
    if (p & BTN_DOWN) { cy = (cy + 1) % 4; redraw = true; }
    if ((p & BTN_A) && (int)text.length() < maxLen) { text += rows[page * 4 + cy][cx]; redraw = true; }
    if ((p & BTN_Y) && pages > 1) { page = (page + 1) % pages; redraw = true; }
    if ((p & BTN_B) && text.length()) { text.remove(text.length() - 1); redraw = true; }
    if (p & BTN_START) { text.trim(); waitRelease(); return text.length() > 0; }
    if (p & BTN_SELECT) { waitRelease(); return false; }
    vTaskDelay(15);
  }
}

void waitRelease() {
  while (inputRead()) vTaskDelay(10);
  inputPressed();
}

void uiMessage(const char *title, const char *msg, uint16_t color) {
  videoWaitIdle();
  const int w = 280, h = 90, x = (SCREEN_W - w) / 2, y = (SCREEN_H - h) / 2;
  tft.fillRoundRect(x, y, w, h, 8, C_PANEL);
  tft.drawRoundRect(x, y, w, h, 8, color);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(color, C_PANEL);
  tft.drawString(title, SCREEN_W / 2, y + 26, 4);
  tft.setTextColor(C_TEXT, C_PANEL);
  tft.drawString(msg, SCREEN_W / 2, y + 64, 2);
  videoInvalidate();
}

String savePath(const char *romPath, const char *ext) {
  sdMkdir("/saves");
  String name = romPath;
  name = name.substring(name.lastIndexOf('/') + 1);
  int dot = name.lastIndexOf('.');
  if (dot > 0) name = name.substring(0, dot);
  return String("/sdcard/saves/") + name + "." + ext;
}

static const char *scaleName(int v) {
  static const char *n[] = {"Fit", "1:1", "Full"};
  return n[v];
}

int gameMenu(const char *title, MenuOption *extra, int extraCount) {
  enum { I_RESUME, I_SAVE, I_LOAD, I_CHEATS, I_VOLUME, I_BRIGHT, I_SCALE, I_FPS, I_EXTRA };
  int count = I_EXTRA + extraCount + 2;          // + Reset, Exit
  int iReset = I_EXTRA + extraCount, iExit = iReset + 1;
  static const char *fixed[] = {"Resume", "Save state", "Load state", "Cheats", "Volume", "Brightness", "Screen", "Show FPS"};

  videoWaitIdle();
  audioSilence();
  waitRelease();

  const int rowH = 17, w = 250, h = 34 + count * rowH + 8;
  const int x = (SCREEN_W - w) / 2, y = (SCREEN_H - h) / 2;
  tft.fillRoundRect(x, y, w, h, 8, C_PANEL);
  tft.drawRoundRect(x, y, w, h, 8, C_ACCENT);
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(C_ACCENT, C_PANEL);
  String t = title;
  t = t.substring(t.lastIndexOf('/') + 1);
  while (t.length() > 4 && tft.textWidth(t, 2) > w - 16) t.remove(t.length() - 1);
  tft.drawString(t, SCREEN_W / 2, y + 8, 2);

  int sel = 0, result = -1;
  bool redraw = true;
  while (result < 0) {
    if (redraw) {
      for (int i = 0; i < count; i++) {
        int ry = y + 32 + i * rowH;
        uint16_t bg = i == sel ? C_ACCENT : C_PANEL, fg = i == sel ? C_BG : C_TEXT;
        tft.fillRect(x + 6, ry, w - 12, rowH - 1, bg);
        tft.setTextColor(fg, bg);
        tft.setTextDatum(TL_DATUM);
        const char *label = i < I_EXTRA ? fixed[i] : i == iReset ? "Reset" : i == iExit ? "Exit to game list" : extra[i - I_EXTRA].label;
        tft.drawString(label, x + 14, ry, 2);
        char val[24] = "";
        if (i == I_VOLUME) snprintf(val, sizeof(val), "< %d >", audioVolume());
        else if (i == I_BRIGHT) snprintf(val, sizeof(val), "< %d%% >", videoBacklightLevel());
        else if (i == I_SCALE) snprintf(val, sizeof(val), "< %s >", scaleName(videoScale()));
        else if (i == I_FPS) snprintf(val, sizeof(val), "< %s >", videoFpsOverlay() ? "On" : "Off");
        else if (i >= I_EXTRA && i < iReset) snprintf(val, sizeof(val), "< %s >", extra[i - I_EXTRA].name(*extra[i - I_EXTRA].value));
        if (val[0]) { tft.setTextDatum(TR_DATUM); tft.drawString(val, x + w - 14, ry, 2); }
      }
      redraw = false;
    }
    uint32_t p = inputPressed();
    int dir = (p & BTN_RIGHT) ? 1 : (p & BTN_LEFT) ? -1 : 0;
    if (p & BTN_UP) { sel = (sel + count - 1) % count; redraw = true; }
    if (p & BTN_DOWN) { sel = (sel + 1) % count; redraw = true; }
    if (dir) {
      if (sel == I_VOLUME) audioSetVolume(audioVolume() + dir);
      else if (sel == I_BRIGHT) videoBacklight(videoBacklightLevel() + dir * 10);
      else if (sel == I_SCALE) videoSetScale(videoScale() + dir);
      else if (sel == I_FPS) videoSetFpsOverlay(!videoFpsOverlay());
      else if (sel >= I_EXTRA && sel < iReset) {
        MenuOption &o = extra[sel - I_EXTRA];
        *o.value = (*o.value + dir + o.count) % o.count;
      }
      redraw = true;
    }
    if (p & BTN_A) {
      if (sel == I_RESUME) result = MENU_RESUME;
      else if (sel == I_SAVE) result = MENU_SAVE;
      else if (sel == I_LOAD) result = MENU_LOAD;
      else if (sel == I_CHEATS) result = MENU_CHEATS;
      else if (sel == iReset) result = MENU_RESET;
      else if (sel == iExit) result = MENU_EXIT;
    }
    if (p & (BTN_B | BTN_MENU)) result = MENU_RESUME;
    vTaskDelay(15);
  }
  settingsSave();
  waitRelease();
  tft.fillScreen(C_BG);
  videoInvalidate();
  Serial.printf("menu -> %d (sel %d of %d)\n", result, sel, count);
  return result;
}
