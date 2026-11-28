#include "hw.h"
#include "pad.h"
#include <Wire.h>
#include <SD_MMC.h>
#include <Preferences.h>
#include <driver/i2s.h>
#include <dirent.h>
#include <sys/stat.h>

TFT_eSPI tft;

// ---------------------------------------------------------------- pins (ES3C28P)
#define PIN_BL      45
#define PIN_BOOT    0
#define PIN_I2C_SDA 16
#define PIN_I2C_SCL 15
#define PIN_MCLK    4
#define PIN_BCLK    5
#define PIN_LRCK    7
#define PIN_DOUT    8
#define PIN_AMP_EN  1     // LOW = amplifier on
#define PIN_SD_CLK  38
#define PIN_SD_CMD  40
#define PIN_SD_D0   39
#define PIN_SD_D1   41
#define PIN_SD_D2   48
#define PIN_SD_D3   47
#define ES8311_ADDR 0x18
#define TOUCH_ADDR  0x38
#define PIN_TOUCH_RST 18

static Preferences prefs;
static int volume = 6;
static int scaleMode = SCALE_FIT;
static int backlight = 100;
static bool bluetooth = true;

// ---------------------------------------------------------------- input
static uint32_t lastPressedState = 0;
static uint32_t repeatAt = 0;

void inputBegin() {
  pinMode(PIN_BOOT, INPUT_PULLUP);
  padSetEnabled(bluetooth);
  padBegin();
  pinMode(PIN_TOUCH_RST, OUTPUT);           // FT6336G touch, on the I2C bus audioBegin() started
  digitalWrite(PIN_TOUCH_RST, LOW);
  delay(10);
  digitalWrite(PIN_TOUCH_RST, HIGH);
}

// Not remembered: with BT off the pad can't switch it back on, so every start has it on.
void inputSetBluetooth(bool on) { bluetooth = on; padSetEnabled(on); }
bool inputBluetooth() { return bluetooth; }

bool touchTapped(int &x, int &y) {
  static bool down = false;
  Wire.beginTransmission(TOUCH_ADDR);
  Wire.write(0x02);
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom(TOUCH_ADDR, 5) != 5) return false;
  uint8_t n = Wire.read() & 0x0F, xh = Wire.read(), xl = Wire.read(), yh = Wire.read(), yl = Wire.read();
  bool now = n > 0 && n <= 2;
  bool tap = now && !down;
  down = now;
  if (!tap) return false;
  int rx = ((xh & 0x0F) << 8) | xl, ry = ((yh & 0x0F) << 8) | yl;   // panel is portrait 240x320
  x = ry;                                                           // landscape, rotation 1
  y = SCREEN_H - 1 - rx;
  Serial.printf("touch raw %d,%d -> %d,%d\n", rx, ry, x, y);
  return true;
}

bool inputPadConnected() { return padConnected(); }

// Serial test hooks: "k <button> [ms]" holds a button, "p <n>" plays the n-th game in the list.
static uint32_t serialBtn = 0, serialBtnUntil = 0;
static int serialPlay = -1;
static String serialFind;                                // "f <text>": move the game list cursor to a name

// "u <size> <path>" then <size> raw bytes in 1 KB blocks, each acknowledged with '.':
// copies a file onto the card (for testing)
static void receiveFile(const char *path, int size) {
  String dir = path;
  dir = dir.substring(0, dir.lastIndexOf('/'));
  if (dir.length()) sdMkdir(dir.c_str());
  FILE *f = fopen((String("/sdcard") + path).c_str(), "wb");
  if (!f) { Serial.printf("ERR open %s errno %d\n", path, errno); return; }
  static uint8_t buf[1024];
  uint32_t last = millis();
  Serial.println("READY");
  int got = 0, want = min(size, (int)sizeof(buf));
  while (size > 0 && millis() - last < 3000) {
    int n = Serial.read(buf + got, want - got);
    if (n <= 0) { delay(1); continue; }
    got += n; last = millis();
    if (got == want) {
      fwrite(buf, 1, got, f);
      size -= got; got = 0; want = min(size, (int)sizeof(buf));
      Serial.write('.');
    }
  }
  fclose(f);
  if (size) Serial.printf("ERR timeout, %d bytes missing\n", size);
  else Serial.println("OK");
}

static void videoSelfTest();

static void pollSerial() {
#ifdef RELEASE
  return;                                                 // the give-away build has no test commands
#endif
  static char line[128];
  static int len = 0;
  while (Serial.available()) {
    char c = Serial.read();
    if (c != 0x0A && c != 0x0D) { if (len < (int)sizeof(line) - 1) line[len++] = c; continue; }
    line[len] = 0;
    len = 0;
    char name[12] = "";
    int ms = 120;
    int size = 0;
    char path[100];
    if (line[0] == 'p') serialPlay = atoi(line + 1);
    else if (line[0] == 'f' && line[1] == ' ') serialFind = line + 2;
    else if (sscanf(line, "u %d %99[^\n]", &size, path) == 2) receiveFile(path, size);
    else if (line[0] == 't') videoSelfTest();
    else if (line[0] == 's' && line[1] == 0) {         // "s": screenshot, sent as "SHOT 320 240" + raw RGB565
      videoWaitIdle();
      uint16_t *shot = (uint16_t *)ps_malloc(SCREEN_W * SCREEN_H * 2);
      if (shot) {
        for (int y = 0; y < SCREEN_H; y += 16) tft.readRect(0, y, SCREEN_W, 16, shot + y * SCREEN_W);
        Serial.printf("SHOT %d %d\n", SCREEN_W, SCREEN_H);
        for (int i = 0; i < SCREEN_W * SCREEN_H * 2; i += 4096) Serial.write((uint8_t *)shot + i, min(4096, SCREEN_W * SCREEN_H * 2 - i));
        free(shot);
      }
    }
    else if (line[0] == 'r') {                 // "r": read a few pixels back from the panel
      videoWaitIdle();
      int x0, y0, w = 1, h = 1;                    // "r x y w h": count lit pixels in a box
      if (sscanf(line, "r %d %d %d %d", &x0, &y0, &w, &h) == 4) {
        int lit = 0;
        for (int y = y0; y < y0 + h; y++)
          for (int x = x0; x < x0 + w; x++) lit += tft.readPixel(x, y) != 0;
        Serial.printf("box (%d,%d %dx%d): %d lit\n", x0, y0, w, h, lit);
      } else {
        static const int pts[][2] = {{160, 120}, {100, 60}, {220, 180}, {5, 5}, {160, 30}};
        for (auto &q : pts) Serial.printf("(%d,%d)=%04X ", q[0], q[1], tft.readPixel(q[0], q[1]));
        Serial.println();
      }
    }
    else if (sscanf(line, "ls %99[^\n]", path) == 1) {   // "ls <dir>": list a folder on the card
      DIR *d = opendir((String("/sdcard") + path).c_str());
      if (!d) Serial.printf("ERR opendir errno %d\n", errno);
      else {
        int n = 0;
        while (struct dirent *e = readdir(d)) if (n++ < 40) Serial.printf("  [%d] %s\n", e->d_type, e->d_name);
        Serial.printf("%d entries\n", n);
        closedir(d);
      }
    }
    else if (sscanf(line, "d %99[^\n]", path) == 1) Serial.println(SD_MMC.remove(path) ? "deleted" : "ERR delete");
    else if (sscanf(line, "g %99[^\n]", path) == 1) {    // "g <path>": send a file as "FILE <size>" + bytes
      String full = String("/sdcard") + path;
      FILE *f = fopen(full.c_str(), "rb");
      if (!f) { Serial.println("ERR open"); continue; }
      fseek(f, 0, SEEK_END);
      long n = ftell(f);
      fseek(f, 0, SEEK_SET);
      Serial.printf("FILE %ld\n", n);
      static uint8_t buf[1024];
      size_t got;
      while ((got = fread(buf, 1, sizeof(buf), f)) > 0) Serial.write(buf, got);
      fclose(f);
    }
    else if (line[0] == 'T' && line[1] == ' ') {          // "T <unix time>": set the clock (0 = unknown)
      struct timeval tv = {(time_t)atoll(line + 2), 0};
      settimeofday(&tv, nullptr);
      Serial.printf("time %ld\n", (long)time(nullptr));
    }
    else if (sscanf(line, "k %11s %d", name, &ms) >= 1) {
      static const char *names[] = {"up", "down", "left", "right", "a", "b", "start", "select", "x", "y", "l", "r", "menu", "ff"};
      for (int i = 0; i < 14; i++)
        if (!strcmp(name, names[i])) { serialBtn = 1 << i; serialBtnUntil = millis() + ms; }
    }
  }
}

int inputSerialPlay() { pollSerial(); int n = serialPlay; serialPlay = -1; return n; }
String inputSerialFind() { String f = serialFind; serialFind = ""; return f; }

uint32_t inputRead() {
  uint16_t p = padButtons();
  uint32_t b = 0;
  if (p & PAD_UP) b |= BTN_UP;
  if (p & PAD_DOWN) b |= BTN_DOWN;
  if (p & PAD_LEFT) b |= BTN_LEFT;
  if (p & PAD_RIGHT) b |= BTN_RIGHT;
  if (p & PAD_A) b |= BTN_A;
  if (p & PAD_B) b |= BTN_B;
  if (p & PAD_X) b |= BTN_X;
  if (p & PAD_Y) b |= BTN_Y;
  if (p & PAD_L) b |= BTN_L;
  if (p & PAD_R) b |= BTN_R;
  if (p & PAD_PLUS) b |= BTN_START;
  if (p & PAD_MINUS) b |= BTN_SELECT;
  if (p & (PAD_L2 | PAD_R2)) b |= BTN_FF;
  if ((p & (PAD_PLUS | PAD_MINUS)) == (PAD_PLUS | PAD_MINUS)) b = BTN_MENU;
  if (digitalRead(PIN_BOOT) == LOW) b |= BTN_MENU;
  pollSerial();
  if (serialBtn && (int32_t)(millis() - serialBtnUntil) < 0) b |= serialBtn;
  return b;
}

uint32_t inputPressed() {
  uint32_t now = inputRead();
  uint32_t pressed = now & ~lastPressedState;
  const uint32_t dirs = BTN_UP | BTN_DOWN | BTN_LEFT | BTN_RIGHT | BTN_L | BTN_R;
  if (pressed & dirs) repeatAt = millis() + 350;
  else if ((now & dirs) && millis() >= repeatAt) { pressed |= now & dirs; repeatAt = millis() + 70; }
  lastPressedState = now;
  return pressed;
}

// ---------------------------------------------------------------- video
// The emulator hands over a finished frame; a task on core 0 scales it line by line into two
// small line buffers and streams them to the panel while the emulator runs the next frame.
#define CHUNK_LINES 12

struct Frame { const void *buf; PixFmt fmt; int w, h, stride; };
static Frame pending;
static uint16_t palette[256];
static TaskHandle_t videoTask = nullptr;
static volatile bool videoBusy = false;
static volatile int shownFrames = 0;
int videoShownFrames() { return shownFrames; }
static volatile bool needClear = true;
static uint16_t *lineBuf[2];
static uint16_t xmap[SCREEN_W], ymap[SCREEN_H];
static int mapW = 0, mapH = 0, mapScale = -1, dstX, dstY, dstW, dstH;

static void buildMaps(int w, int h) {
  if (w == mapW && h == mapH && scaleMode == mapScale) return;
  mapW = w; mapH = h; mapScale = scaleMode;
  if (scaleMode == SCALE_FULL) { dstW = SCREEN_W; dstH = SCREEN_H; }
  else if (scaleMode == SCALE_1X) { dstW = min(w, SCREEN_W); dstH = min(h, SCREEN_H); }
  else {
    float s = min((float)SCREEN_W / w, (float)SCREEN_H / h);
    dstW = min(SCREEN_W, (int)(w * s + 0.5f)); dstH = min(SCREEN_H, (int)(h * s + 0.5f));
  }
  dstX = (SCREEN_W - dstW) / 2; dstY = (SCREEN_H - dstH) / 2;
  int ox = scaleMode == SCALE_1X ? (w - dstW) / 2 : 0, oy = scaleMode == SCALE_1X ? (h - dstH) / 2 : 0;
  for (int x = 0; x < dstW; x++) xmap[x] = scaleMode == SCALE_1X ? x + ox : x * w / dstW;
  for (int y = 0; y < dstH; y++) ymap[y] = scaleMode == SCALE_1X ? y + oy : y * h / dstH;
  needClear = true;
}

static void IRAM_ATTR fillLine(uint16_t *out, const Frame &f, int sy) {
  if (f.fmt == PIX_565BE) {
    const uint16_t *src = (const uint16_t *)f.buf + sy * f.stride;
    for (int x = 0; x < dstW; x++) out[x] = src[xmap[x]];
  } else {
    const uint8_t *src = (const uint8_t *)f.buf + sy * f.stride;
    for (int x = 0; x < dstW; x++) out[x] = palette[src[xmap[x]]];
  }
}

// Frame rate in the top-right corner, small, and only where the black border leaves room so
// it never covers the game: frames that reached the panel each second.
static bool fpsOverlay = true;
static int overlayFps = -1, overlayFrames = 0;
static uint32_t overlayAt = 0;

// A short note in the top-left corner (e.g. the volume after L/R), drawn by the video task
// so it never races the frame push. Only where the border leaves room, like the FPS number.
static char noteText[12];
static volatile uint32_t noteUntil = 0;
static bool noteShown = false;

void videoNote(const char *text, int ms) {
  strlcpy(noteText, text, sizeof(noteText));
  noteUntil = millis() + ms;
}

// Up to two short lines ("VOL" / "7") so it fits the 26 px side border of a Game Boy screen.
static void drawNote() {
  bool room = dstX >= 20 || dstY >= 18;
  if (!room) return;
  if ((int32_t)(noteUntil - millis()) > 0) {
    char line[12];
    strlcpy(line, noteText, sizeof(line));
    char *second = strchr(line, ' ');
    if (second) *second++ = 0;
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.fillRect(0, 0, 19, 18, TFT_BLACK);
    tft.drawString(line, 1, 1, 1);
    if (second) tft.drawString(second, 1, 10, 1);
    noteShown = true;
  } else if (noteShown) {
    tft.fillRect(0, 0, 19, 18, TFT_BLACK);
    noteShown = false;
  }
}

static void drawFpsOverlay() {
  uint32_t now = millis();
  if (now - overlayAt < 1000) return;
  overlayFps = (shownFrames - overlayFrames) * 1000 / (now - overlayAt);
  overlayFrames = shownFrames;
  overlayAt = now;
  const int w = 12, h = 8;                                // two digits of the 6x8 font
  bool room = SCREEN_W - (dstX + dstW) >= w + 1 || dstY >= h + 1;
  if (!fpsOverlay || !room) return;
  char txt[4];
  snprintf(txt, sizeof(txt), "%2d", min(overlayFps, 99));
  tft.setTextDatum(TR_DATUM);
  tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
  tft.drawString(txt, SCREEN_W - 1, 1, 1);
}

// Only rows whose source line changed since the last frame are sent: the bus (40 MHz, the
// panel garbles anything faster) needs ~29 ms for a full 267x240 frame, and most games
// redraw only part of the screen.
static uint32_t lineHash[SCREEN_H], palHash;

static uint32_t hashBytes(const void *p, int bytes) {
  const uint32_t *w = (const uint32_t *)p;
  uint32_t h = 2166136261u;
  for (int i = 0; i < bytes / 4; i++) h = (h ^ w[i]) * 16777619u;
  return h;
}

// Push destination rows [y0, y1) of the frame.
static void pushRows(const Frame &f, int y0, int y1) {
  tft.setAddrWindow(dstX, dstY + y0, dstW, y1 - y0);
  int cur = 0;
  for (int y = y0; y < y1; y += CHUNK_LINES) {
    int n = min(CHUNK_LINES, y1 - y);
    uint16_t *out = lineBuf[cur];
    for (int i = 0; i < n; i++) {
      int sy = ymap[y + i];
      if (i > 0 && sy == ymap[y + i - 1]) memcpy(out, out - dstW, dstW * 2);
      else fillLine(out, f, sy);
      out += dstW;
    }
    tft.pushPixels(lineBuf[cur], dstW * n);
    cur ^= 1;
  }
}

static void videoLoop(void *) {
  static bool changed[SCREEN_H];
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    Frame f = pending;
    buildMaps(f.w, f.h);
    bool full = needClear;
    if (f.fmt == PIX_PAL8) {
      uint32_t ph = hashBytes(palette, sizeof(palette));
      if (ph != palHash) { palHash = ph; full = true; }
    }
    int bpp = f.fmt == PIX_565BE ? 2 : 1;
    for (int sy = 0; sy < f.h && sy < SCREEN_H; sy++) {
      uint32_t h = hashBytes((const uint8_t *)f.buf + sy * f.stride * bpp, f.w * bpp);
      changed[sy] = full || h != lineHash[sy];
      lineHash[sy] = h;
    }
    tft.startWrite();
    if (needClear) {
      needClear = false;
      if (dstY > 0) { tft.fillRect(0, 0, SCREEN_W, dstY, TFT_BLACK); tft.fillRect(0, dstY + dstH, SCREEN_W, SCREEN_H - dstY - dstH, TFT_BLACK); }
      if (dstX > 0) { tft.fillRect(0, 0, dstX, SCREEN_H, TFT_BLACK); tft.fillRect(dstX + dstW, 0, SCREEN_W - dstX - dstW, SCREEN_H, TFT_BLACK); }
    }
    for (int y = 0; y < dstH;) {                 // runs of changed rows
      if (!changed[ymap[y]]) { y++; continue; }
      int y1 = y + 1;
      while (y1 < dstH && changed[ymap[y1]]) y1++;
      pushRows(f, y, y1);
      y = y1;
    }
    shownFrames++;
    drawFpsOverlay();
    drawNote();
    tft.endWrite();
    videoBusy = false;
  }
}


// "t": push a known pattern through the frame path and read it back from the panel
static void videoSelfTest() {
  const int w = 160, h = 144;
  uint16_t *img = (uint16_t *)ps_malloc(w * h * 2);
  auto colorAt = [](int x, int y) { return (uint16_t)((x * 409) ^ (y * 97) ^ 0x5A5A); };
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) { uint16_t c = colorAt(x, y); img[y * w + x] = c << 8 | c >> 8; }
  videoWaitIdle();
  needClear = true;                            // full redraw, not just the changed rows
  videoSubmit(img, PIX_565BE, w, h, w, nullptr);
  videoWaitIdle();
  int bad = 0, total = 0;
  for (int dy = 0; dy < dstH; dy += 7)
    for (int dx = 0; dx < dstW; dx += 11) {
      uint16_t want = colorAt(xmap[dx], ymap[dy]), got = tft.readPixel(dstX + dx, dstY + dy);
      total++;
      if ((want & 0xF7DE) != (got & 0xF7DE)) {                  // ignore the lowest bit of each colour
        if (bad < 5) Serial.printf("  (%d,%d) want %04X got %04X\n", dx, dy, want, got);
        bad++;
      }
    }
  Serial.printf("selftest %d MHz: %d of %d pixels wrong\n", SPI_FREQUENCY / 1000000, bad, total);
  free(img);
}

void videoBegin() {
  pinMode(PIN_BL, OUTPUT);
  ledcSetup(0, 5000, 8);
  ledcAttachPin(PIN_BL, 0);
  tft.init();
  tft.setRotation(1);
  tft.invertDisplay(true);
  tft.setSwapBytes(false);
  tft.fillScreen(TFT_BLACK);
  videoBacklight(backlight);
  for (int i = 0; i < 2; i++) lineBuf[i] = (uint16_t *)heap_caps_malloc(SCREEN_W * CHUNK_LINES * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
  xTaskCreatePinnedToCore(videoLoop, "video", 4096, nullptr, 5, &videoTask, 0);
}

bool videoSubmit(const void *buf, PixFmt fmt, int w, int h, int stride, const uint16_t *pal) {
  if (videoBusy) return false;        // panel still busy with the last frame: drop this one
  pending = { buf, fmt, w, h, stride };
  if (pal) memcpy(palette, pal, sizeof(palette));
  videoBusy = true;
  xTaskNotifyGive(videoTask);
  return true;
}

void videoWaitIdle() { while (videoBusy) vTaskDelay(1); }
void videoSetFpsOverlay(bool on) { fpsOverlay = on; needClear = true; }
bool videoFpsOverlay() { return fpsOverlay; }
void videoInvalidate() { needClear = true; }
void videoSetScale(int s) { scaleMode = (s + SCALE_COUNT) % SCALE_COUNT; mapScale = -1; needClear = true; }
int videoScale() { return scaleMode; }
int videoBacklightLevel() { return backlight; }
void videoBacklight(int pct) { backlight = constrain(pct, 10, 100); ledcWrite(0, backlight * 255 / 100); }

// ---------------------------------------------------------------- audio
static void es8311Write(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(ES8311_ADDR);
  Wire.write(reg);
  Wire.write(val);
  Wire.endTransmission();
}

// ES8311 as I2S slave, 16-bit Philips, MCLK = 128 * fs from the ESP32 (same values as the
// tested esp32s3_bb radio; the codec doubles MCLK internally to 256 fs).
static bool es8311Init() {
  Wire.beginTransmission(ES8311_ADDR);
  if (Wire.endTransmission() != 0) return false;
  static const uint8_t seq[][2] = {
    {0x45, 0x00}, {0x01, 0x30}, {0x02, 0x00}, {0x03, 0x10}, {0x16, 0x24}, {0x04, 0x10},
    {0x05, 0x00}, {0x0B, 0x00}, {0x0C, 0x00}, {0x10, 0x1F}, {0x11, 0x7F}, {0x00, 0x80},
    {0x01, 0x3F}, {0x02, 0x08}, {0x05, 0x00}, {0x03, 0x10}, {0x04, 0x10}, {0x06, 0x03},
    {0x07, 0x00}, {0x08, 0xFF}, {0x09, 0x0C}, {0x0A, 0x0C}, {0x13, 0x10}, {0x1B, 0x0A},
    {0x1C, 0x6A}, {0x17, 0xBF}, {0x0E, 0x02}, {0x12, 0x00}, {0x14, 0x1A}, {0x0D, 0x01},
    {0x15, 0x40}, {0x37, 0x08}, {0x45, 0x00}, {0x31, 0x00}, {0x32, 0xBF},
  };
  for (auto &r : seq) es8311Write(r[0], r[1]);
  return true;
}

#define AUDIO_CHUNK 256
static int16_t *audioTmp;

void audioBegin() {
  i2s_config_t cfg = {};
  cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
  cfg.sample_rate = AUDIO_RATE;
  cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  cfg.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
  cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  cfg.dma_buf_count = 6;
  cfg.dma_buf_len = AUDIO_CHUNK;
  cfg.use_apll = false;
  cfg.tx_desc_auto_clear = true;
  cfg.mclk_multiple = I2S_MCLK_MULTIPLE_128;
  i2s_driver_install(I2S_NUM_0, &cfg, 0, nullptr);
  i2s_pin_config_t pins = {};
  pins.mck_io_num = PIN_MCLK;
  pins.bck_io_num = PIN_BCLK;
  pins.ws_io_num = PIN_LRCK;
  pins.data_out_num = PIN_DOUT;
  pins.data_in_num = I2S_PIN_NO_CHANGE;
  i2s_set_pin(I2S_NUM_0, &pins);
  i2s_zero_dma_buffer(I2S_NUM_0);

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Serial.println(es8311Init() ? "ES8311 OK" : "ES8311 not found");
  pinMode(PIN_AMP_EN, OUTPUT);
  digitalWrite(PIN_AMP_EN, LOW);
  audioTmp = (int16_t *)heap_caps_malloc(AUDIO_CHUNK * 4, MALLOC_CAP_INTERNAL);
}

void audioSubmit(const int16_t *stereo, int frames) {
  static const uint16_t gain[11] = {0, 4, 9, 16, 26, 40, 58, 80, 108, 140, 180};   // /128
  int g = gain[volume];
  while (frames > 0) {
    int n = min(frames, AUDIO_CHUNK);
    for (int i = 0; i < n * 2; i++) {
      int v = (stereo[i] * g) >> 7;
      audioTmp[i] = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
    }
    size_t written;
    i2s_write(I2S_NUM_0, audioTmp, n * 4, &written, portMAX_DELAY);
    stereo += n * 2;
    frames -= n;
  }
}

void audioSilence() { i2s_zero_dma_buffer(I2S_NUM_0); }
void audioSetVolume(int v) { volume = constrain(v, 0, 10); }
int audioVolume() { return volume; }

// ---------------------------------------------------------------- memory
void *fastAlloc(size_t size) {
  const size_t reserve = 64 * 1024;
  if (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) > size + reserve &&
      heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > size + reserve) {
    if (void *p = heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)) return p;
  }
  return ps_malloc(size);
}

// ---------------------------------------------------------------- storage
static bool mounted = false;

bool sdBegin() {
  SD_MMC.setPins(PIN_SD_CLK, PIN_SD_CMD, PIN_SD_D0, PIN_SD_D1, PIN_SD_D2, PIN_SD_D3);
  mounted = SD_MMC.begin("/sdcard", false, false, SDMMC_FREQ_HIGHSPEED);
  if (!mounted) {
    SD_MMC.end();
    SD_MMC.setPins(PIN_SD_CLK, PIN_SD_CMD, PIN_SD_D0);
    mounted = SD_MMC.begin("/sdcard", true, false, SDMMC_FREQ_DEFAULT);
  }
  if (mounted) Serial.printf("SD: %llu MB\n", SD_MMC.cardSize() >> 20);
  else Serial.println("SD: mount failed");
  return mounted;
}

bool sdMounted() { return mounted; }
void sdMkdir(const char *cardPath) { mkdir((String("/sdcard") + cardPath).c_str(), 0777); }

void settingsLoad() {
  prefs.begin("retro", true);
  volume = prefs.getInt("vol", 6);
  scaleMode = prefs.getInt("scale", SCALE_FIT) % SCALE_COUNT;
  fpsOverlay = prefs.getBool("fps", true);
  backlight = prefs.getInt("bl", 100);
  prefs.end();
}

void settingsSave() {
  prefs.begin("retro", false);
  prefs.putInt("vol", volume);
  prefs.putInt("scale", scaleMode);
  prefs.putBool("fps", fpsOverlay);
  prefs.putInt("bl", backlight);
  prefs.end();
}
