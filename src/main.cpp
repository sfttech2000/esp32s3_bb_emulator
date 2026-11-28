// Retro handheld: pick a ROM from the microSD card and play it with the BLE pad.
// ROMs go in /roms on the card, or in system folders as on an R36S / EmulationStation card
// (/gb, /nes, /gamegear ... at the root or inside /roms). Zipped ROMs work too.
// Saves land in /saves.
#include <Arduino.h>
#include <SD_MMC.h>
#include <dirent.h>
#include <vector>
#include "hw.h"
#include "clock.h"
#include "ui.h"
#include "emu.h"
#include "rom.h"
#include "cover.h"

enum Core { CORE_GB, CORE_NES, CORE_SMS, CORE_SG, CORE_NONE };

struct System {
  const char *name;
  const char *exts;        // ",gb,gbc," style list
  const char *folders;     // folder names that hold this system's games, same style
  Core core;
  uint16_t color;
};

// The first three tabs are lists of games from the real systems below.
#define TAB_RECENT 0
#define TAB_FAVS   1
#define TAB_SEARCH 2
#define FIRST_SYS  3          // the real systems start here
static const System systems[] = {
  {"Recently played", "", "", CORE_NONE, 0xC618},
  {"Favourites", "", "", CORE_NONE, 0xFEA0},
  {"Search", "", "", CORE_NONE, 0x07FF},
  {"Game Boy", ",gb,", ",gb,sgb,", CORE_GB, 0x9E66},
  {"Game Boy Color", ",gbc,", ",gbc,", CORE_GB, 0xFB56},
  {"NES / Famicom", ",nes,", ",nes,famicom,fc,", CORE_NES, 0xF800},
  {"Master System", ",sms,", ",sms,mastersystem,", CORE_SMS, 0x04DF},
  {"Game Gear", ",gg,", ",gg,gamegear,", CORE_SMS, 0xFFE0},
  {"SG-1000", ",sg,", ",sg,sg-1000,sg1000,", CORE_SG, 0xC618},
};
static const int SYS_COUNT = sizeof(systems) / sizeof(systems[0]);

struct Rom { char *path; char *name; uint8_t sys; };      // sys: the real system it belongs to
struct RomList { Rom *items = nullptr; int count = 0, cap = 0; };
static RomList lists[SYS_COUNT];

// Remember where the cursor was across the restart that follows each game.
RTC_NOINIT_ATTR static uint32_t keepMagic, keepSys, keepIdx;

static char *psDup(const char *s) {
  size_t n = strlen(s) + 1;
  char *d = (char *)ps_malloc(n);
  memcpy(d, s, n);
  return d;
}

static bool inList(const char *list, const char *word) {   // case-insensitive ",a,b," lookup
  char key[24];
  snprintf(key, sizeof(key), ",%s,", word);
  for (char *c = key; *c; c++) *c = tolower(*c);
  return strstr(list, key) != nullptr;
}

static int systemForExt(const char *file) {
  const char *dot = strrchr(file, '.');
  if (!dot || strlen(dot) > 6) return -1;
  for (int i = 0; i < SYS_COUNT; i++)
    if (systems[i].exts[0] && inList(systems[i].exts, dot + 1)) return i;
  return -1;
}

// EmulationStation / ArkOS keep scraped media and old copies next to the games
static const char *skipFolders = ",downloaded_images,downloaded_videos,images,videos,media,backup,old,logs_arrm,xml,db,";

static int systemForFolder(const char *name) {
  for (int i = 0; i < SYS_COUNT; i++)
    if (systems[i].folders[0] && inList(systems[i].folders, name)) return i;
  return -1;
}

static void addRom(int sys, const char *path) {
  RomList &l = lists[sys];
  if (l.count == l.cap) {
    l.cap = l.cap ? l.cap * 2 : 64;
    l.items = (Rom *)ps_realloc(l.items, l.cap * sizeof(Rom));
  }
  Rom &r = l.items[l.count++];
  r.path = psDup(path);
  r.sys = sys;
  String n = path;
  n = n.substring(n.lastIndexOf('/') + 1);
  n = n.substring(0, n.lastIndexOf('.'));
  r.name = psDup(n.c_str());
}

// dir is relative to the card ("/roms"); folderSys is the system the folder name says, or -1.
static void scanDir(const char *dir, int folderSys, int depth) {
  String full = String("/sdcard") + dir;
  DIR *d = opendir(full.c_str());
  if (!d) return;
  while (struct dirent *e = readdir(d)) {
    if (e->d_name[0] == '.') continue;                    // macOS "._" files and hidden folders
    String p = String(strcmp(dir, "/") ? dir : "") + "/" + e->d_name;
    if (e->d_type == DT_DIR) {
      int fs = systemForFolder(e->d_name);
      bool romsDir = !strcasecmp(e->d_name, "roms");
      if (inList(skipFolders, e->d_name)) continue;
      if (depth > 0 && (fs >= 0 || romsDir || folderSys >= 0 || !strcmp(dir, "/roms")))
        scanDir(p.c_str(), fs >= 0 ? fs : folderSys, depth - 1);
      continue;
    }
    int s = -1;
    if (isZip(e->d_name)) {
      s = folderSys;
      if (s < 0) s = systemForExt(zipInnerName((String("/sdcard") + p).c_str()).c_str());
    } else {
      s = systemForExt(e->d_name);
    }
    if (s >= 0) addRom(s, p.c_str());
  }
  closedir(d);
}

static int romCmp(const void *a, const void *b) {
  return strcasecmp(((const Rom *)a)->name, ((const Rom *)b)->name);
}

// ---------------------------------------------------------------- recent and favourites
// Kept as card paths, one per line, in /saves/recent.txt (newest first) and /saves/favorites.txt.
#define RECENT_MAX 30

static const Rom *findRom(const char *path) {
  for (int s = FIRST_SYS; s < SYS_COUNT; s++)
    for (int i = 0; i < lists[s].count; i++)
      if (!strcmp(lists[s].items[i].path, path)) return &lists[s].items[i];
  return nullptr;
}

static void growList(RomList &l) {
  if (l.count == l.cap) { l.cap = l.cap ? l.cap * 2 : 32; l.items = (Rom *)ps_realloc(l.items, l.cap * sizeof(Rom)); }
}

static void loadPathList(int tab, const char *file) {
  lists[tab].count = 0;
  FILE *f = fopen(file, "r");
  if (!f) return;
  char line[300];
  while (fgets(line, sizeof(line), f)) {
    line[strcspn(line, "\r\n")] = 0;
    const Rom *r = line[0] ? findRom(line) : nullptr;
    if (!r) continue;                                     // gone from the card
    growList(lists[tab]);
    lists[tab].items[lists[tab].count++] = *r;            // shares the path / name strings
  }
  fclose(f);
}

static void savePathList(int tab, const char *file) {
  sdMkdir("/saves");
  FILE *f = fopen(file, "w");
  if (!f) return;
  for (int i = 0; i < lists[tab].count; i++) fprintf(f, "%s\n", lists[tab].items[i].path);
  fclose(f);
}

static int indexIn(int tab, const char *path) {
  for (int i = 0; i < lists[tab].count; i++)
    if (!strcmp(lists[tab].items[i].path, path)) return i;
  return -1;
}

static bool isFavourite(const char *path) { return indexIn(TAB_FAVS, path) >= 0; }

static void addRecent(const Rom &r) {
  RomList &l = lists[TAB_RECENT];
  Rom copy = r;
  int at = indexIn(TAB_RECENT, r.path);
  if (at < 0) {
    growList(l);
    at = l.count < RECENT_MAX ? l.count++ : RECENT_MAX - 1;
  }
  memmove(&l.items[1], &l.items[0], at * sizeof(Rom));
  l.items[0] = copy;
  savePathList(TAB_RECENT, "/sdcard/saves/recent.txt");
}

static int romCmpName(const void *a, const void *b) {
  return strcasecmp(((const Rom *)a)->name, ((const Rom *)b)->name);
}

static void toggleFavourite(const Rom &r) {
  RomList &l = lists[TAB_FAVS];
  Rom copy = r;
  int at = indexIn(TAB_FAVS, r.path);
  if (at >= 0) {
    memmove(&l.items[at], &l.items[at + 1], (l.count - at - 1) * sizeof(Rom));
    l.count--;
  } else {
    growList(l);
    l.items[l.count++] = copy;
    qsort(l.items, l.count, sizeof(Rom), romCmpName);
  }
  savePathList(TAB_FAVS, "/sdcard/saves/favorites.txt");
}

// Search tab: games from every system whose name holds all the typed words.
static int runSearch(const String &query) {
  RomList &l = lists[TAB_SEARCH];
  l.count = 0;
  String q = query;
  q.toLowerCase();
  std::vector<String> words;
  for (int start = 0; start < (int)q.length();) {
    int sp = q.indexOf(' ', start);
    if (sp < 0) sp = q.length();
    if (sp > start) words.push_back(q.substring(start, sp));
    start = sp + 1;
  }
  for (int s = FIRST_SYS; s < SYS_COUNT; s++)
    for (int i = 0; i < lists[s].count; i++) {
      bool all = true;
      for (auto &w : words)
        if (!strcasestr(lists[s].items[i].name, w.c_str())) { all = false; break; }
      if (!all) continue;
      growList(l);
      l.items[l.count++] = lists[s].items[i];
    }
  qsort(l.items, l.count, sizeof(Rom), romCmpName);
  return l.count;
}

// First letter for the X / B jumps ('#' for digits and symbols).
static char letterOf(const Rom &r) {
  char c = toupper(r.name[0]);
  return (c >= 'A' && c <= 'Z') ? c : '#';
}

// ---------------------------------------------------------------- launcher screen
#define ROWS 9
#define ROW_H 20
#define LIST_Y 40

static String searchText;                                  // what the Search tab holds

static void drawHeader(int sys) {
  const System &s = systems[sys];
  tft.fillRect(0, 0, SCREEN_W, 34, s.color);
  tft.setTextColor(TFT_BLACK, s.color);
  tft.setTextDatum(MC_DATUM);
  String title = sys == TAB_SEARCH ? "Search: " + searchText : String(s.name);
  while (title.length() > 4 && tft.textWidth(title, 4) > SCREEN_W - 50) title.remove(title.length() - 1);
  tft.drawString(title, SCREEN_W / 2, 17, 4);
  tft.setTextDatum(ML_DATUM);
  tft.drawString("<", 6, 17, 4);
  tft.setTextDatum(MR_DATUM);
  tft.drawString(">", SCREEN_W - 6, 17, 4);
}

#define SEARCH_X 120
#define SEARCH_W 34
#define CLOCK_X 160
#define CLOCK_W 60

static void drawFooter(int sys, int idx) {
  tft.fillRect(0, SCREEN_H - 20, SCREEN_W, 20, 0x2104);
  // BT button (tap it, or press - on the pad): green = pad connected, blue = looking, grey = off
  bool bt = inputBluetooth(), pad = inputPadConnected();
  uint16_t btColor = !bt ? TFT_DARKGREY : pad ? TFT_GREEN : TFT_BLUE;
  tft.fillRoundRect(2, SCREEN_H - 19, 34, 18, 4, btColor);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_WHITE, btColor);
  tft.drawString("BT", 19, SCREEN_H - 10, 2);
  tft.setTextDatum(ML_DATUM);
  tft.setTextColor(!bt ? TFT_LIGHTGREY : pad ? TFT_GREEN : TFT_ORANGE, 0x2104);
  tft.drawString(!bt ? "off" : pad ? "Pad OK" : "L+X+Home", 42, SCREEN_H - 10, 2);
  // Search button (tap it, or press +): a magnifying glass and the "+" that opens it
  const int sx = SEARCH_X, sy = SCREEN_H - 19;
  tft.fillRoundRect(sx, sy, SEARCH_W, 18, 4, 0x07FF);
  tft.drawCircle(sx + 10, sy + 8, 5, TFT_BLACK);
  tft.drawCircle(sx + 10, sy + 8, 4, TFT_BLACK);
  tft.drawLine(sx + 14, sy + 12, sx + 18, sy + 16, TFT_BLACK);
  tft.drawLine(sx + 13, sy + 12, sx + 17, sy + 16, TFT_BLACK);
  tft.drawLine(sx + 14, sy + 11, sx + 18, sy + 15, TFT_BLACK);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_BLACK, 0x07FF);
  tft.drawString("+", sx + SEARCH_W - 9, SCREEN_H - 10, 2);
  // Clock button (tap it, or press L2 / R2): the time from the internet, or "Wi-Fi" when unknown
  String clk = clockText();
  uint16_t cc = clk.length() ? 0x3666 : TFT_DARKGREY;
  tft.fillRoundRect(CLOCK_X, sy, CLOCK_W, 18, 4, cc);
  tft.setTextColor(TFT_WHITE, cc);
  if (clk.length()) {                                      // time known: just the time
    tft.setTextDatum(MC_DATUM);
    tft.drawString(clk, CLOCK_X + CLOCK_W / 2, SCREEN_H - 10, 2);
  } else {                                                 // "WiFi" + the pad button that opens it
    tft.setTextDatum(ML_DATUM);
    tft.drawString("WiFi", CLOCK_X + 4, SCREEN_H - 10, 2);
    tft.setTextColor(TFT_BLACK, cc);
    tft.setTextDatum(MR_DATUM);
    tft.drawString("R2", CLOCK_X + CLOCK_W - 4, SCREEN_H - 10, 2);
  }
  tft.setTextColor(TFT_LIGHTGREY, 0x2104);
  tft.setTextDatum(MR_DATUM);
  char buf[32];
  snprintf(buf, sizeof(buf), "%d/%d  A:Play", lists[sys].count ? idx + 1 : 0, lists[sys].count);
  tft.drawString(buf, SCREEN_W - 4, SCREEN_H - 10, 2);
}

// listW: the list's width (narrower while a cover is shown on the right). '*' marks favourites.
static void drawList(int sys, int idx, int listW) {
  RomList &l = lists[sys];
  int top = constrain(idx - ROWS / 2, 0, max(0, l.count - ROWS));
  for (int r = 0; r < ROWS; r++) {
    int i = top + r, y = LIST_Y + r * ROW_H;
    bool sel = i == idx;
    uint16_t bg = sel ? systems[sys].color : TFT_BLACK;
    tft.fillRect(0, y, listW, ROW_H, bg);
    if (i >= l.count) continue;
    bool fav = sys != TAB_FAVS && isFavourite(l.items[i].path);
    String n = l.items[i].name;
    int room = listW - 16 - (fav ? 12 : 0);
    if (tft.textWidth(n, 2) > room) {
      while (n.length() > 1 && tft.textWidth(n + "...", 2) > room) n.remove(n.length() - 1);
      n += "...";
    }
    tft.setTextDatum(ML_DATUM);
    tft.setTextColor(sel ? TFT_BLACK : TFT_WHITE, bg);
    tft.drawString(n, 8, y + ROW_H / 2, 2);
    if (fav) {
      tft.setTextDatum(MR_DATUM);
      tft.setTextColor(sel ? TFT_BLACK : 0xFEA0, bg);
      tft.drawString("*", listW - 4, y + ROW_H / 2, 2);
    }
  }
}

static void bootMessage(const char *title, const char *line1, const char *line2) {
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_ORANGE, TFT_BLACK);
  tft.drawString(title, SCREEN_W / 2, 90, 4);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString(line1, SCREEN_W / 2, 130, 2);
  tft.drawString(line2, SCREEN_W / 2, 152, 2);
}

static void play(int sys, int idx) {
  Rom item = lists[sys].items[idx];
  const char *rom = item.path;
  addRecent(item);
  int real = item.sys;
  String full = String("/sdcard") + rom;
  Serial.printf("Play %s (heap %u, psram %u)\n", full.c_str(), ESP.getFreeHeap(), ESP.getFreePsram());
  keepMagic = 0x5EC0DE; keepSys = sys; keepIdx = idx;
  clockStop();                                            // the games need Wi-Fi's memory
  uiMessage(systems[real].name, "Loading...", systems[real].color);
  waitRelease();
  switch (systems[real].core) {
    case CORE_GB: runGB(full.c_str()); break;
    case CORE_NES: runNES(full.c_str()); break;
    case CORE_SMS: runSMS(full.c_str(), false); break;
    case CORE_SG: runSMS(full.c_str(), true); break;
    case CORE_NONE: break;
  }
  audioSilence();
  // The cores hand their memory back, so the launcher carries on and the pad stays connected.
  // A few small buffers leak per game though: start clean when memory runs low.
  Serial.printf("Back (heap %u, psram %u)\n", ESP.getFreeHeap(), ESP.getFreePsram());
  if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < 80 * 1024 || ESP.getFreePsram() < 2 * 1024 * 1024) {
    clockKeepForRestart();
    ESP.restart();
  }
}

void setup() {
  Serial.setRxBufferSize(4096);
  Serial.begin(115200);
  settingsLoad();
  videoBegin();
  audioBegin();
  inputBegin();

  // 1) the shop logo alone, 2) the Retro S3 screen while the card is read
  tft.fillScreen(TFT_BLACK);
  drawLogo((SCREEN_H - 150) / 2);
  uint32_t shownAt = millis();
  do { inputRead(); delay(20); } while (millis() - shownAt < 1500);
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString("Retro S3", SCREEN_W / 2, SCREEN_H / 2 - 30, 4);
  tft.setTextColor(TFT_CYAN, TFT_BLACK);
  tft.drawString("v" FW_VERSION "  by tee & claude", SCREEN_W / 2, SCREEN_H / 2 + 4, 2);
  tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
  tft.drawString("Reading microSD...", SCREEN_W / 2, SCREEN_H / 2 + 40, 2);
  shownAt = millis();
  clockBegin();                                           // fetch the time meanwhile (saved Wi-Fi)
  if (!sdBegin()) {
    bootMessage("No microSD", "Insert a FAT32 card with ROMs in /roms", "then press RESET");
    for (;;) { inputRead(); delay(20); }        // (keeps the serial test commands alive)
  }
  scanDir("/", -1, 3);
  int total = 0;
  for (int i = FIRST_SYS; i < SYS_COUNT; i++) {
    qsort(lists[i].items, lists[i].count, sizeof(Rom), romCmp);
    total += lists[i].count;
    Serial.printf("%s: %d\n", systems[i].name, lists[i].count);
  }
  if (!total) {
    bootMessage("No ROMs found", "Copy .gb .gbc .nes .sms .gg .sg (or .zip)", "to /roms on the microSD card");
    for (;;) { inputRead(); delay(20); }        // (keeps the serial test commands alive)
  }
  do { inputRead(); delay(20); } while (millis() - shownAt < 1000);   // let the name be seen on a quick card
  loadPathList(TAB_RECENT, "/sdcard/saves/recent.txt");
  loadPathList(TAB_FAVS, "/sdcard/saves/favorites.txt");
}

#define COVER_X 194
#define COVER_W (SCREEN_W - COVER_X - 2)

void loop() {
  static int sys = -1, idx = 0;
  static bool full = true;
  static uint32_t bootDown = 0, footerAt = 0, coverAt = 0, minusDown = 0;
  static bool lastPad = false;
  static int listW = SCREEN_W;                 // narrower while a cover is on screen

  if (sys < 0) {
    sys = lists[TAB_RECENT].count ? TAB_RECENT : FIRST_SYS;
    idx = 0;
    if (keepMagic == 0x5EC0DE && keepSys < (uint32_t)SYS_COUNT && lists[keepSys].count) {
      sys = keepSys;
      idx = min((int)keepIdx, lists[sys].count - 1);
      keepMagic = 0;
    }
    while (!lists[sys].count) sys = (sys + 1) % SYS_COUNT;
  }
  if (full) {
    Serial.printf("tab: %s (%d games)\n", systems[sys].name, lists[sys].count);
    tft.fillScreen(TFT_BLACK);
    drawHeader(sys);
    listW = SCREEN_W;
    drawList(sys, idx, listW);
    drawFooter(sys, idx);
    coverAt = millis() + 250;
    full = false;
  }

  uint32_t p = inputPressed();
  uint32_t held = inputRead();
  int n = lists[sys].count;
  int oldIdx = idx;

  // Without a pad: BOOT key short press = next game, hold = play, hold 3 s = Bluetooth back on
  bool btToggle = false;
  if (held & BTN_MENU) { if (!bootDown) bootDown = millis(); }
  else if (bootDown) {
    uint32_t t = millis() - bootDown;
    if (t >= 3000) { if (!inputBluetooth()) btToggle = true; }
    else if (t > 600) p |= BTN_A;
    else p |= BTN_DOWN;
    bootDown = 0;
  }
  // - held for a second switches Bluetooth (a quick press does nothing, so + and - together
  // out of habit can't drop the pad)
  if (held & BTN_SELECT) {
    if (!minusDown) minusDown = millis();
    else if (minusDown != 1 && millis() - minusDown >= 1000) { btToggle = true; minusDown = 1; }
  } else minusDown = 0;

  if (p & (BTN_LEFT | BTN_RIGHT)) {
    int d = (p & BTN_RIGHT) ? 1 : -1;
    do sys = (sys + d + SYS_COUNT) % SYS_COUNT; while (!lists[sys].count);
    idx = 0;
    full = true;
    return;
  }
  if (p & BTN_UP) idx = (idx + n - 1) % n;
  if (p & BTN_DOWN) idx = (idx + 1) % n;
  if (p & BTN_L) idx = max(0, idx - ROWS);
  if (p & BTN_R) idx = min(n - 1, idx + ROWS);
  if (p & BTN_X) {                                        // first game of the next letter
    char c = letterOf(lists[sys].items[idx]);
    int i = idx;
    while (i < n - 1 && letterOf(lists[sys].items[i]) == c) i++;
    idx = letterOf(lists[sys].items[i]) == c ? 0 : i;
  }
  if (p & BTN_B) {                                        // first game of this letter, or of the one before
    int i = idx;
    char c = letterOf(lists[sys].items[i]);
    if (i > 0 && letterOf(lists[sys].items[i - 1]) != c) c = letterOf(lists[sys].items[--i]);
    while (i > 0 && letterOf(lists[sys].items[i - 1]) == c) i--;
    idx = i;
  }
  if (p & BTN_Y) {                                        // favourite on / off
    toggleFavourite(lists[sys].items[idx]);
    if (sys == TAB_FAVS && !lists[sys].count) { sys = -1; full = true; return; }
    idx = min(idx, lists[sys].count - 1);
    drawList(sys, idx, listW);
    drawFooter(sys, idx);
  }
  if (idx != oldIdx) {
    drawList(sys, idx, listW);
    drawFooter(sys, idx);
    coverAt = millis() + 250;                             // wait until the cursor rests
  }
  String find = inputSerialFind();
  if (find.length()) {
    for (int i = 0; i < n; i++)
      if (strcasestr(lists[sys].items[i].name, find.c_str())) { idx = i; break; }
    drawList(sys, idx, listW);
    drawFooter(sys, idx);
    coverAt = millis() + 250;
    Serial.printf("cursor: %d %s\n", idx, lists[sys].items[idx].name);
  }
  int tx, ty;
  bool tapped = touchTapped(tx, ty) && ty >= SCREEN_H - 40;
  bool tapBT = tapped && tx < 110;
  bool tapSearch = tapped && tx >= SEARCH_X - 6 && tx < SEARCH_X + SEARCH_W + 3;
  bool tapClock = tapped && tx >= CLOCK_X - 3 && tx < CLOCK_X + CLOCK_W + 6;
  if ((p & BTN_FF) || tapClock) {                        // L2 / R2 or the clock: Wi-Fi time screen
    clockMenu();
    full = true;
    return;
  }
  clockPoll();
  if ((p & BTN_START) || tapSearch) {                     // + or the magnifier: search every system
    static const char *const rows[] = {"ABCDEFGHIJ", "KLMNOPQRST", "UVWXYZ0123", "456789 -.'"};
    String q = sys == TAB_SEARCH ? searchText : String("");
    if (uiKeyboard("Search games", q, rows, 20)) {
      int found = runSearch(q);
      Serial.printf("search \"%s\": %d\n", q.c_str(), found);
      if (found) { searchText = q; sys = TAB_SEARCH; idx = 0; }
      else {
        uiMessage("Search", "No game with that name");
        delay(1200);
        if (sys == TAB_SEARCH) runSearch(searchText);       // keep the previous results
      }
    }
    full = true;
    return;
  }
  int sp = inputSerialPlay();
  if (p & BTN_A) sp = idx;
  if (sp >= 0 && sp < n) {
    play(sys, sp);
    if (sys == TAB_RECENT) idx = 0;
    full = true;
    return;
  }

  if (coverAt && millis() > coverAt) {
    coverAt = 0;
    String file = coverFind(lists[sys].items[idx].path);
    if (file.length()) {
      if (listW == SCREEN_W) { listW = COVER_X - 4; drawList(sys, idx, listW); }
      tft.fillRect(listW, LIST_Y, SCREEN_W - listW, ROWS * ROW_H, TFT_BLACK);
      if (!coverDraw(file, COVER_X, LIST_Y + 2, COVER_W, ROWS * ROW_H - 4)) Serial.printf("cover: cannot read %s\n", file.c_str());
    } else if (listW != SCREEN_W) {
      listW = SCREEN_W;
      drawList(sys, idx, listW);
    }
  }

  if (tapBT || btToggle) {
    inputSetBluetooth(!inputBluetooth());
    Serial.printf("BT %s\n", inputBluetooth() ? "on" : "off");
    drawFooter(sys, idx);
  }

  if (inputPadConnected() != lastPad || millis() > footerAt) {
    if (inputPadConnected() != lastPad) Serial.printf("[%lu ms] pad %s\n", millis(), inputPadConnected() ? "connected" : "gone");
    lastPad = inputPadConnected();
    footerAt = millis() + 1000;
    drawFooter(sys, idx);
  }
  delay(15);
}
