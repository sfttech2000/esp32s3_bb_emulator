#include "cheats.h"
#include "hw.h"
#include "ui.h"
#include <SD_MMC.h>
#include <vector>
#include "cheatpack.h"
#include "rom.h"

#define C_PANEL  0x18E3
#define C_TEXT   0xFFFF
#define C_DIM    0x8410
#define C_ACCENT 0xFD20

struct CheatOp { bool rom; uint32_t addr; uint8_t value; int cmp; };   // cmp -1 = none

// A game can have hundreds of cheats: keep them all in PSRAM, away from the BLE stack.
template <class T> struct PsAlloc {
  using value_type = T;
  PsAlloc() = default;
  template <class U> PsAlloc(const PsAlloc<U> &) {}
  T *allocate(size_t n) { return (T *)heap_caps_malloc(n * sizeof(T), MALLOC_CAP_SPIRAM); }
  void deallocate(T *p, size_t) { free(p); }
  template <class U> bool operator==(const PsAlloc<U> &) const { return true; }
  template <class U> bool operator!=(const PsAlloc<U> &) const { return false; }
};

static char *psStr(const char *s) {
  size_t n = strlen(s) + 1;
  char *d = (char *)ps_malloc(n);
  if (d) memcpy(d, s, n);
  return d;
}

struct Cheat {
  char *desc = nullptr, *code = nullptr;                // PSRAM, freed in dropAll() / on delete
  bool on = false;
  std::vector<CheatOp, PsAlloc<CheatOp>> ops;
  std::vector<std::pair<uint8_t *, uint8_t>, PsAlloc<std::pair<uint8_t *, uint8_t>>> patched;   // ROM bytes changed + old value
};

static CheatTarget target;
static std::vector<Cheat, PsAlloc<Cheat>> cheats;
static String chtFile;                                   // where the list is read from and saved to
static String romFile, romBase;                          // the game: full path, and its name without folder / extension

// ---------------------------------------------------------------- decoding

static int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static bool allHex(const String &s) {
  for (char c : s) if (hexVal(c) < 0) return false;
  return s.length() > 0;
}

static uint32_t hexNum(const String &s) { return strtoul(s.c_str(), nullptr, 16); }

// Galoob Game Genie for Game Boy and Game Gear / Master System (same encoding): ABCDEF or
// ABCDEFGHI, dashes removed. maxAddr: the end of the ROM window in the CPU map.
static bool decodeGbGenie(const String &s, CheatOp &op, uint32_t maxAddr) {
  if (!allHex(s) || (s.length() != 6 && s.length() != 9)) return false;
  op.rom = true;
  op.value = hexVal(s[0]) << 4 | hexVal(s[1]);
  op.addr = ((hexVal(s[5]) << 12) | (hexVal(s[2]) << 8) | (hexVal(s[3]) << 4) | hexVal(s[4])) ^ 0xF000;
  op.cmp = -1;
  if (s.length() == 9) {
    int c = hexVal(s[6]) << 4 | hexVal(s[8]);
    c = ((c >> 2) | (c << 6)) & 0xFF;
    op.cmp = c ^ 0xBA;
  }
  return op.addr < maxAddr;
}

static bool decodeNesGenie(const String &s, CheatOp &op) {
  static const char *letters = "APZLGITYEOXUKSVN";
  if (s.length() != 6 && s.length() != 8) return false;
  int n[8];
  bool nonHex = false;
  for (int i = 0; i < (int)s.length(); i++) {
    const char *p = strchr(letters, s[i]);
    if (!p) return false;
    n[i] = p - letters;
    if (hexVal(s[i]) < 0) nonHex = true;
  }
  if (!nonHex) return false;                              // all hex: a Pro Action Replay code instead
  op.rom = true;
  op.addr = 0x8000 + (((n[3] & 7) << 12) | ((n[5] & 7) << 8) | ((n[4] & 8) << 8) | ((n[2] & 7) << 4) |
                      ((n[1] & 8) << 4) | (n[4] & 7) | (n[3] & 8));
  op.cmp = -1;
  if (s.length() == 6) {
    op.value = ((n[1] & 7) << 4) | ((n[0] & 8) << 4) | (n[0] & 7) | (n[5] & 8);
  } else {
    op.value = ((n[1] & 7) << 4) | ((n[0] & 8) << 4) | (n[0] & 7) | (n[7] & 8);
    op.cmp = ((n[7] & 7) << 4) | ((n[6] & 8) << 4) | (n[6] & 7) | (n[5] & 8);
  }
  return true;
}

static bool decodeOne(String s, CheatOp &op) {
  s.trim();
  s.toUpperCase();
  s.replace(" ", "");
  s.replace("$", "");                                     // some GameShark lists write $01VVLLHH
  int colon = s.indexOf(':');
  if (colon > 0) {                                        // AAAA:VV
    String a = s.substring(0, colon), v = s.substring(colon + 1);
    if (!allHex(a) || !allHex(v)) return false;
    op = {false, hexNum(a), (uint8_t)hexNum(v), -1};
    return true;
  }
  bool dashed = s.indexOf('-') >= 0;
  s.replace("-", "");
  switch (target.system) {
    case 'G':
      if (!dashed && s.length() == 8 && allHex(s)) {     // GameShark ttVVLLHH
        op = {false, (uint32_t)(hexNum(s.substring(6, 8)) << 8 | hexNum(s.substring(4, 6))), (uint8_t)hexNum(s.substring(2, 4)), -1};
        return true;
      }
      return decodeGbGenie(s, op, 0x8000);
    case 'N':
      if (decodeNesGenie(s, op)) return true;
      if (s.length() == 6 && allHex(s)) {                 // Pro Action Replay AAAAVV
        op = {false, hexNum(s.substring(0, 4)), (uint8_t)hexNum(s.substring(4, 6)), -1};
        return true;
      }
      return false;
    case 'S':
      if (s.length() == 8 && allHex(s)) {                 // Action Replay 00AAAAVV
        op = {false, hexNum(s.substring(2, 6)), (uint8_t)hexNum(s.substring(6, 8)), -1};
        return true;
      }
      return dashed && decodeGbGenie(s, op, 0xC000);    // Game Genie ABC-DEF-GHI
  }
  return false;
}

static bool decode(Cheat &c) {
  c.ops.clear();
  String rest = c.code ? c.code : "";
  rest.replace(";", "+");
  while (rest.length()) {
    int plus = rest.indexOf('+');
    String part = plus < 0 ? rest : rest.substring(0, plus);
    rest = plus < 0 ? "" : rest.substring(plus + 1);
    CheatOp op;
    if (part.length() && decodeOne(part, op)) c.ops.push_back(op);
    else if (part.length()) { c.ops.clear(); return false; }
  }
  return !c.ops.empty();
}

// ---------------------------------------------------------------- switching on / off

static void setOn(Cheat &c, bool on) {
  if (c.on == on) return;
  c.on = on;
  if (on) {
    for (auto &op : c.ops) {
      if (!op.rom || !target.romBytes) continue;
      static uint8_t *bytes[512];                   // (a Game Boy ROM has up to 512 banks)
      int n = target.romBytes(op.addr, bytes, 512);
      for (int i = 0; i < n; i++) {
        if (op.cmp >= 0 && *bytes[i] != op.cmp) continue;
        c.patched.push_back({bytes[i], *bytes[i]});
        *bytes[i] = op.value;
      }
    }
    if (!c.patched.empty()) printf("cheat on: %s (%d ROM bytes patched)\n", c.code, (int)c.patched.size());
  } else {
    for (auto it = c.patched.rbegin(); it != c.patched.rend(); ++it) *it->first = it->second;
    c.patched.clear();
  }
}

void cheatsApply() {
  for (auto &c : cheats)
    if (c.on)
      for (auto &op : c.ops)
        if (!op.rom) target.ramWrite(op.addr, op.value);
}

// ---------------------------------------------------------------- the .cht file

static String unquote(String v) {
  v.trim();
  if (v.startsWith("\"")) v.remove(0, 1);
  if (v.endsWith("\"")) v.remove(v.length() - 1);
  return v;
}

static void readFile(const String &path) {
  FILE *f = fopen(path.c_str(), "r");
  if (!f) return;
  char line[256];
  while (fgets(line, sizeof(line), f)) {
    String l = line;
    int eq = l.indexOf('=');
    if (!l.startsWith("cheat") || eq < 0) continue;
    String key = l.substring(0, eq), val = unquote(l.substring(eq + 1));
    key.trim();
    int us = key.indexOf('_');
    if (us < 0) continue;
    int idx = key.substring(5, us).toInt();
    String field = key.substring(us + 1);
    if (idx < 0 || idx > 3000) continue;
    if ((int)cheats.size() <= idx) cheats.resize(idx + 1);
    if (field == "desc") { free(cheats[idx].desc); cheats[idx].desc = psStr(val.c_str()); }
    else if (field == "code") { free(cheats[idx].code); cheats[idx].code = psStr(val.c_str()); }
    else if (field == "enable") cheats[idx].on = val == "true";   // applied below, after decoding
  }
  fclose(f);
  for (auto &c : cheats) {                               // (gaps in the numbering)
    if (!c.code) c.code = psStr("");
    if (!c.desc) c.desc = psStr("");
  }
}

static void saveFile() {
  sdMkdir("/cheats");
  FILE *f = fopen(chtFile.c_str(), "w");
  if (!f) return;
  fprintf(f, "cheats = %d\n\n", (int)cheats.size());
  for (size_t i = 0; i < cheats.size(); i++)
    fprintf(f, "cheat%d_desc = \"%s\"\ncheat%d_code = \"%s\"\ncheat%d_enable = %s\n\n", (int)i, cheats[i].desc,
            (int)i, cheats[i].code, (int)i, cheats[i].on ? "true" : "false");
  fclose(f);
}

void cheatsLoad(const char *romPath, const CheatTarget &t) {
  cheatsUnload();
  target = t;
  String base = romPath;
  base = base.substring(base.lastIndexOf('/') + 1);
  if (base.lastIndexOf('.') > 0) base = base.substring(0, base.lastIndexOf('.'));
  romFile = romPath;
  romBase = base;
  // our own folder first, then RetroArch's layout (libretro-database names)
  const char *raDirs[] = {"Nintendo - Game Boy", "Nintendo - Game Boy Color", "Nintendo - Nintendo Entertainment System",
                          "Sega - Master System - Mark III", "Sega - Game Gear", "Sega - SG-1000"};
  chtFile = "/sdcard/cheats/" + base + ".cht";
  String found;
  if (FILE *f = fopen(chtFile.c_str(), "r")) { fclose(f); found = chtFile; }
  for (auto d : raDirs) {
    if (found.length()) break;
    String p = String("/sdcard/cheats/") + d + "/" + base + ".cht";
    if (FILE *f = fopen(p.c_str(), "r")) { fclose(f); found = p; }
  }
  if (!found.length()) return;
  chtFile = found;
  readFile(found);
  for (auto &c : cheats) {
    bool want = c.on;
    c.on = false;
    if (decode(c) && want) setOn(c, true);
  }
  printf("cheats: %d from %s\n", (int)cheats.size(), found.c_str());
}

bool cheatsPatchingRom() {
  for (auto &c : cheats)
    if (c.on && !c.patched.empty()) return true;
  return false;
}

static void dropAll() {
  for (auto &c : cheats) { setOn(c, false); free(c.desc); free(c.code); }
  cheats.clear();
}

void cheatsUnload() { dropAll(); }

// ---------------------------------------------------------------- the built-in pack

static bool haveCode(const char *code) {
  for (auto &c : cheats)
    if (!strcmp(c.code, code)) return true;
  return false;
}

// Adds that game's cheats (skipping codes already in the list); returns how many were added.
static int loadPackGame(int g) {
  char *text = packCheatText(g);
  if (!text) return 0;
  int added = 0;
  for (char *line = text; *line;) {
    char *end = strchr(line, '\n');
    if (end) *end = 0;
    char *tab = strchr(line, '\t');
    if (tab) {
      *tab = 0;
      Cheat c;
      c.desc = psStr(line);
      c.code = psStr(tab + 1);
      if (!haveCode(c.code) && decode(c)) { cheats.push_back(c); added++; }
      else { free(c.desc); free(c.code); }
    }
    if (!end) break;
    line = end + 1;
  }
  free(text);
  printf("cheat pack: %d cheats from %s\n", added, packName(g));
  return added;
}

static void message(const char *title, const char *msg) {
  tft.fillRect(10, 20, 300, 200, C_PANEL);
  tft.drawRect(10, 20, 300, 200, C_ACCENT);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(C_ACCENT, C_PANEL);
  tft.drawString(title, SCREEN_W / 2, 100, 2);
  tft.setTextColor(C_TEXT, C_PANEL);
  tft.drawString(msg, SCREEN_W / 2, 124, 2);
}

// Pick from games named like this one (first entry: the CRC match, if any). Returns a game or -1.
static int pickGame(int crcMatch) {
  static int list[80];
  int n = 0;
  if (crcMatch >= 0) list[n++] = crcMatch;
  int found[80];
  int m = packSuggest(target.system, romBase.c_str(), found, 80);
  for (int i = 0; i < m && n < 80; i++) if (found[i] != crcMatch) list[n++] = found[i];
  if (!n) { message("Cheats", "No game with a similar name"); delay(1500); return -1; }
  const int rows = 8, rowH = 20, x = 10, y = 20, w = 300, h = 200;
  int sel = 0;
  bool redraw = true;
  tft.fillRect(x, y, w, h, C_PANEL);
  tft.drawRect(x, y, w, h, C_ACCENT);
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(C_ACCENT, C_PANEL);
  tft.drawString("Which game are these cheats for?", SCREEN_W / 2, y + 5, 2);
  tft.setTextColor(C_DIM, C_PANEL);
  tft.drawString("A choose   B cancel   L/R page", SCREEN_W / 2, y + h - 20, 2);
  waitRelease();
  for (;;) {
    if (redraw) {
      int top = constrain(sel - rows / 2, 0, max(0, n - rows));
      for (int r = 0; r < rows; r++) {
        int i = top + r, ry = y + 26 + r * rowH;
        bool hl = i == sel;
        uint16_t bg = hl ? C_ACCENT : C_PANEL;
        tft.fillRect(x + 4, ry, w - 8, rowH - 2, bg);
        if (i >= n) continue;
        String label = packName(list[i]);
        while (label.length() > 1 && tft.textWidth(label, 2) > w - 20) label.remove(label.length() - 1);
        tft.setTextDatum(ML_DATUM);
        tft.setTextColor(hl ? TFT_BLACK : (list[i] == crcMatch ? TFT_GREEN : C_TEXT), bg);
        tft.drawString(label, x + 10, ry + rowH / 2 - 1, 2);
      }
      redraw = false;
    }
    uint32_t p = inputPressed();
    if (p & BTN_UP) { sel = (sel + n - 1) % n; redraw = true; }
    if (p & BTN_DOWN) { sel = (sel + 1) % n; redraw = true; }
    if (p & BTN_L) { sel = max(0, sel - rows); redraw = true; }
    if (p & BTN_R) { sel = min(n - 1, sel + rows); redraw = true; }
    if (p & BTN_A) return list[sel];
    if (p & (BTN_B | BTN_MENU)) return -1;
    vTaskDelay(15);
  }
}

// Fill the list from the pack: the CRC match straight away, otherwise (or when asked) let the
// player pick from games with similar names. Cheats that are on (and so the ones typed in,
// which start on) stay; the ones that are off make room for the new game's. Saved like the rest.
static void findInPack(bool ask) {
  if (!packReady()) { message("Cheats", "No cheat pack in this firmware"); delay(1500); return; }
  message("Cheats", "Looking for this game...");
  int g = packFind(target.system, romCrc32(romFile.c_str()));
  if (g < 0 || ask) g = pickGame(g);
  if (g < 0) return;
  message("Cheats", "Loading cheats...");
  for (size_t i = cheats.size(); i-- > 0;)
    if (!cheats[i].on) { free(cheats[i].desc); free(cheats[i].code); cheats.erase(cheats.begin() + i); }
  loadPackGame(g);
  saveFile();
}

// ---------------------------------------------------------------- screens

// Type a code with the pad (the shared keyboard): d-pad moves, A types, B deletes, + done, - cancel.
static bool typeCode(String &code) {
  static const char *const rows[] = {"0123456789", "ABCDEFGHIJ", "KLMNOPQRST", "UVWXYZ:-+ "};
  return uiKeyboard("Type a cheat code", code, rows, 24);
}

void cheatsMenu() {
  videoWaitIdle();
  audioSilence();
  waitRelease();
  const int rows = 8, rowH = 20, x = 10, y = 20, w = 300, h = 200;
  int sel = 0, top = 0;
  bool redraw = true, frame = true;
  if (cheats.empty()) findInPack(false);                 // first visit for this game
  for (;;) {
    int nc = cheats.size();
    int count = nc + 3;                                   // + "Add code", "Find in cheat list", "Back"
    if (frame) {
      tft.fillRect(x, y, w, h, C_PANEL);
      tft.drawRect(x, y, w, h, C_ACCENT);
      tft.setTextDatum(TC_DATUM);
      tft.setTextColor(C_ACCENT, C_PANEL);
      tft.drawString(String("Cheats (") + nc + ")", SCREEN_W / 2, y + 5, 2);
      tft.setTextColor(C_DIM, C_PANEL);
      tft.drawString("A on/off  Y delete  L/R page  B back", SCREEN_W / 2, y + h - 20, 2);
      frame = false;
    }
    if (redraw) {
      top = constrain(sel - rows / 2, 0, max(0, count - rows));
      for (int r = 0; r < rows; r++) {
        int i = top + r, ry = y + 26 + r * rowH;
        bool hl = i == sel;
        uint16_t bg = hl ? C_ACCENT : C_PANEL;
        tft.fillRect(x + 4, ry, w - 8, rowH - 2, bg);
        if (i >= count) continue;
        tft.setTextColor(hl ? TFT_BLACK : C_TEXT, bg);
        tft.setTextDatum(ML_DATUM);
        if (i == nc) { tft.drawString("+ Add code", x + 10, ry + rowH / 2 - 1, 2); continue; }
        if (i == nc + 1) { tft.drawString("Find in cheat list...", x + 10, ry + rowH / 2 - 1, 2); continue; }
        if (i == nc + 2) { tft.drawString("Back to game", x + 10, ry + rowH / 2 - 1, 2); continue; }
        Cheat &c = cheats[i];
        String label = c.desc[0] ? c.desc : c.code;
        while (label.length() > 1 && tft.textWidth(label, 2) > w - 70) label.remove(label.length() - 1);
        tft.drawString(label, x + 10, ry + rowH / 2 - 1, 2);
        tft.setTextDatum(MR_DATUM);
        if (c.ops.empty()) { tft.setTextColor(hl ? TFT_BLACK : TFT_RED, bg); tft.drawString("??", x + w - 10, ry + rowH / 2 - 1, 2); }
        else { tft.setTextColor(hl ? TFT_BLACK : (c.on ? TFT_GREEN : C_DIM), bg); tft.drawString(c.on ? "ON" : "OFF", x + w - 10, ry + rowH / 2 - 1, 2); }
      }
      redraw = false;
    }
    uint32_t p = inputPressed();
    if (p & BTN_UP) { sel = (sel + count - 1) % count; redraw = true; }
    if (p & BTN_DOWN) { sel = (sel + 1) % count; redraw = true; }
    if (p & BTN_L) { sel = max(0, sel - rows); redraw = true; }
    if (p & BTN_R) { sel = min(count - 1, sel + rows); redraw = true; }
    if (p & (BTN_B | BTN_MENU)) break;
    if (p & BTN_A) {
      if (sel == nc + 2) break;
      if (sel == nc + 1) {
        findInPack(true);
        sel = 0;
        frame = redraw = true;
        waitRelease();
      } else if (sel == nc) {
        String code;
        if (typeCode(code)) {
          Cheat c;
          c.code = psStr(code.c_str());
          c.desc = psStr((String("Code ") + (cheats.size() + 1)).c_str());
          if (decode(c)) {
            cheats.push_back(c);
            setOn(cheats.back(), true);
            saveFile();
            sel = cheats.size() - 1;
          } else {
            free(c.code);
            free(c.desc);
            uiMessage("Cheats", "Unknown code for this system", TFT_RED);
            delay(1500);
          }
        }
        frame = redraw = true;
        waitRelease();
      } else if (!cheats[sel].ops.empty()) {
        setOn(cheats[sel], !cheats[sel].on);
        saveFile();
        redraw = true;
      }
    }
    if ((p & BTN_Y) && sel < nc) {
      setOn(cheats[sel], false);
      free(cheats[sel].desc);
      free(cheats[sel].code);
      cheats.erase(cheats.begin() + sel);
      saveFile();
      sel = min(sel, (int)cheats.size() + 1);
      redraw = true;
    }
    vTaskDelay(15);
  }
  waitRelease();
  tft.fillScreen(TFT_BLACK);
  videoInvalidate();
}
