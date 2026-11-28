#include "clock.h"
#include "hw.h"
#include "ui.h"
#include <WiFi.h>
#include <Preferences.h>
#include <esp_sntp.h>
#include <esp_wifi.h>

#define C_PANEL  0x18E3
#define C_TEXT   0xFFFF
#define C_DIM    0x8410
#define C_ACCENT 0xFD20

RTC_NOINIT_ATTR static uint32_t keptMagic;
RTC_NOINIT_ATTR static int64_t keptTime;                  // ms since 1970 at the restart
static bool wifiOn = false;
static uint32_t startedAt = 0;

static void savedNetwork(String &ssid, String &pass) {
  Preferences p;
  p.begin("wifi", true);
  ssid = p.getString("ssid", "");
  pass = p.getString("pass", "");
  p.end();
}

bool clockValid() { return time(nullptr) > 1700000000; }
time_t clockNow() { return time(nullptr); }

String clockText() {
  if (!clockValid()) return "";
  time_t t = time(nullptr);
  struct tm tm;
  localtime_r(&t, &tm);
  char buf[8];
  snprintf(buf, sizeof(buf), "%02d:%02d", tm.tm_hour, tm.tm_min);
  return buf;
}

static void wifiStart(const String &ssid, const String &pass) {
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid.c_str(), pass.c_str());
  configTzTime("ICT-7", "pool.ntp.org", "time.google.com", "time.cloudflare.com");
  wifiOn = true;
  startedAt = millis();
}

void clockStop() {
  if (!wifiOn) return;
  esp_sntp_stop();
  WiFi.disconnect(true);
  esp_wifi_stop();
  delay(300);
  // With the pad's Bluetooth on, the driver's un-init times out (ESP-IDF 4.4) and keeps ~16 KB;
  // only the first use costs that, later ones reuse it.
  WiFi.mode(WIFI_OFF);
  wifiOn = false;
  Serial.printf("wifi off (heap %u)\n", heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}

void clockBegin() {
  setenv("TZ", "ICT-7", 1);                 // Thai time for the clock shown in the game list
  tzset();
  if (keptMagic == 0x71AE && esp_reset_reason() == ESP_RST_SW) {   // our own restart: time kept
    keptMagic = 0;
    struct timeval tv = {(time_t)(keptTime / 1000 + 1), 0};      // (+ about the restart itself)
    settimeofday(&tv, nullptr);
    Serial.printf("time kept over the restart: %s\n", clockText().c_str());
    return;
  }
  keptMagic = 0;
  String ssid, pass;
  savedNetwork(ssid, pass);
  if (!ssid.length()) return;
  Serial.printf("wifi: getting the time from %s\n", ssid.c_str());
  wifiStart(ssid, pass);
}

void clockPoll() {
  if (!wifiOn) return;
  if (clockValid()) {
    Serial.printf("time set: %s\n", clockText().c_str());
    clockStop();
  } else if (millis() - startedAt > 20000) {
    Serial.println("wifi: no time (network or internet not reachable)");
    clockStop();
  }
}

// ---------------------------------------------------------------- the Wi-Fi / clock screen

// A list on a panel with two info lines on top. Returns the chosen row, or -1 (B / -).
static int pickList(const char *title, const String &info1, const String &info2,
                    const String *items, int n, int sel = 0) {
  const int x = 10, y = 10, w = 300, h = 220, top = y + 70, rowH = 20, rows = 6;
  tft.fillRect(x, y, w, h, C_PANEL);
  tft.drawRect(x, y, w, h, C_ACCENT);
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(C_ACCENT, C_PANEL);
  tft.drawString(title, SCREEN_W / 2, y + 6, 2);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(C_TEXT, C_PANEL);
  tft.drawString(info1, x + 12, y + 28, 2);
  tft.setTextColor(C_DIM, C_PANEL);
  tft.drawString(info2, x + 12, y + 46, 2);
  tft.setTextDatum(BC_DATUM);
  tft.drawString("A choose   B back", SCREEN_W / 2, y + h - 4, 2);
  waitRelease();
  bool redraw = true;
  for (;;) {
    if (redraw) {
      int first = constrain(sel - rows / 2, 0, max(0, n - rows));
      for (int r = 0; r < rows; r++) {
        int i = first + r, ry = top + r * rowH;
        uint16_t bg = i == sel ? C_ACCENT : C_PANEL;
        tft.fillRect(x + 6, ry, w - 12, rowH - 1, bg);
        if (i >= n) continue;
        String t = items[i];
        while (t.length() > 1 && tft.textWidth(t, 2) > w - 28) t.remove(t.length() - 1);
        tft.setTextDatum(ML_DATUM);
        tft.setTextColor(i == sel ? TFT_BLACK : C_TEXT, bg);
        tft.drawString(t, x + 14, ry + rowH / 2, 2);
      }
      redraw = false;
    }
    uint32_t p = inputPressed();
    if ((p & BTN_UP) && n) { sel = (sel + n - 1) % n; redraw = true; }
    if ((p & BTN_DOWN) && n) { sel = (sel + 1) % n; redraw = true; }
    if ((p & BTN_A) && n) { waitRelease(); return sel; }
    if (p & (BTN_B | BTN_SELECT)) { waitRelease(); return -1; }
    vTaskDelay(15);
  }
}

static void status(const char *title, const String &msg, uint16_t color = C_ACCENT) {
  uiMessage(title, msg.c_str(), color);
}

// Connect to the saved network and fetch the time, showing how it goes.
static void syncNow() {
  String ssid, pass;
  savedNetwork(ssid, pass);
  if (!ssid.length()) { status("Wi-Fi", "Choose a network first", TFT_ORANGE); delay(1500); return; }
  clockStop();
  status("Wi-Fi", "Connecting to " + ssid + "...");
  wifiStart(ssid, pass);
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) delay(100);
  if (WiFi.status() != WL_CONNECTED) {
    clockStop();
    status("Wi-Fi", "Cannot connect (wrong password?)", TFT_RED);
    delay(2500);
    return;
  }
  status("Wi-Fi", "Getting the time...");
  // a new request so an old clock doesn't count as "already set"
  t0 = millis();
  sntp_restart();
  while (sntp_get_sync_status() != SNTP_SYNC_STATUS_COMPLETED && millis() - t0 < 10000) delay(100);
  bool ok = clockValid();
  clockStop();
  if (ok) status("Time set", clockText() + "  (Thai time)", TFT_GREEN);
  else status("Wi-Fi", "No answer from the time server", TFT_RED);
  delay(2000);
}

static void chooseNetwork() {
  status("Wi-Fi", "Looking for networks...");
  clockStop();
  WiFi.mode(WIFI_STA);
  wifiOn = true;
  startedAt = millis();
  int found = WiFi.scanNetworks();
  const int MAXN = 20;
  String names[MAXN];
  bool open[MAXN];
  int n = 0;
  for (int i = 0; i < found && n < MAXN; i++) {          // strongest first, each name once
    String s = WiFi.SSID(i);
    if (!s.length()) continue;
    bool dup = false;
    for (int j = 0; j < n; j++) dup |= names[j] == s;
    if (dup) continue;
    open[n] = WiFi.encryptionType(i) == WIFI_AUTH_OPEN;
    names[n++] = s;
  }
  WiFi.scanDelete();
  clockStop();
  if (!n) { status("Wi-Fi", "No network found", TFT_ORANGE); delay(1500); return; }
  int pick = pickList("Choose your Wi-Fi", String(n) + " networks found", "(2.4 GHz only)", names, n);
  if (pick < 0) return;
  String pass;
  if (!open[pick]) {
    static const char *const keys[] = {
      "abcdefghij", "klmnopqrst", "uvwxyz0123", "456789 -_.",
      "ABCDEFGHIJ", "KLMNOPQRST", "UVWXYZ0123", "456789 -_.",
      "!@#$%^&*()", "+=?/\\|:;'\"", "<>[]{}~`,.", "0123456789",
    };
    String title = "Password: " + names[pick];
    tft.fillScreen(TFT_BLACK);
    if (!uiKeyboard(title.c_str(), pass, keys, 63, 3)) return;
  }
  Preferences p;
  p.begin("wifi", false);
  p.putString("ssid", names[pick]);
  p.putString("pass", pass);
  p.end();
  syncNow();
}

void clockMenu() {
  for (;;) {
    String ssid, pass;
    savedNetwork(ssid, pass);
    String t = clockValid() ? "Time: " + clockText() + "  (from the internet)" : String("Time: not known yet");
    String net = ssid.length() ? "Wi-Fi: " + ssid : String("Wi-Fi: no network saved");
    static const String items[] = {"Get the time now", "Choose Wi-Fi network", "Forget the network", "Back"};
    int c = pickList("Clock for games (Pokemon...)", t, net, items, 4);
    if (c == 0) syncNow();
    else if (c == 1) chooseNetwork();
    else if (c == 2) {
      Preferences p;
      p.begin("wifi", false);
      p.clear();
      p.end();
    } else return;
  }
}

void clockKeepForRestart() {
  if (!clockValid()) return;
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  keptTime = (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
  keptMagic = 0x71AE;
}
