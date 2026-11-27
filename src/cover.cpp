#include "cover.h"
#include "hw.h"
#include <PNGdec.h>
#include <JPEGDEC.h>
#include "logo_png.h"

static bool exists(const String &p) {
  FILE *f = fopen(p.c_str(), "rb");
  if (f) fclose(f);
  return f != nullptr;
}

String coverFind(const char *romPath) {
  String rom = romPath;
  int slash = rom.lastIndexOf('/');
  String dir = "/sdcard" + rom.substring(0, slash);
  String base = rom.substring(slash + 1);
  if (base.lastIndexOf('.') > 0) base = base.substring(0, base.lastIndexOf('.'));
  const String tries[] = {
    dir + "/downloaded_images/" + base + "-image",       // EmulationStation scraper
    dir + "/downloaded_images/" + base + "-thumb",
    dir + "/images/" + base + "-image",
    dir + "/media/images/" + base,
    dir + "/boxart/" + base,
    "/sdcard/covers/" + base,
  };
  for (auto &t : tries)
    for (const char *ext : {".png", ".jpg"})
      if (exists(t + ext)) return t + ext;
  return "";
}

// ---------------------------------------------------------------- decoding into a PSRAM picture

static uint16_t *img;          // decoded picture, big-endian RGB565
static int imgW, imgH;

static void *fileOpen(const char *name, int32_t *size) {
  FILE *f = fopen(name, "rb");
  if (!f) return nullptr;
  fseek(f, 0, SEEK_END);
  *size = ftell(f);
  fseek(f, 0, SEEK_SET);
  return f;
}
static void fileClose(void *h) { fclose((FILE *)h); }
static int32_t pngRead(PNGFILE *f, uint8_t *buf, int32_t len) { return fread(buf, 1, len, (FILE *)f->fHandle); }
static int32_t pngSeek(PNGFILE *f, int32_t pos) { return fseek((FILE *)f->fHandle, pos, SEEK_SET) == 0 ? pos : -1; }
static int32_t jpgRead(JPEGFILE *f, uint8_t *buf, int32_t len) { return fread(buf, 1, len, (FILE *)f->fHandle); }
static int32_t jpgSeek(JPEGFILE *f, int32_t pos) { return fseek((FILE *)f->fHandle, pos, SEEK_SET) == 0 ? pos : -1; }

static PNG *png;
static int pngLine(PNGDRAW *d) {
  if (d->y < imgH) png->getLineAsRGB565(d, img + d->y * imgW, PNG_RGB565_BIG_ENDIAN, 0x00000000);
  return 1;
}

static int jpgBlock(JPEGDRAW *d) {
  for (int y = 0; y < d->iHeight && d->y + y < imgH; y++)
    for (int x = 0; x < d->iWidth && d->x + x < imgW; x++)
      img[(d->y + y) * imgW + d->x + x] = d->pPixels[y * d->iWidth + x];
  return 1;
}

static bool decodePng(const String &file) {
  if (!png) png = new PNG();
  if (png->open(file.c_str(), fileOpen, fileClose, pngRead, pngSeek, pngLine) != PNG_SUCCESS) return false;
  imgW = png->getWidth();
  imgH = png->getHeight();
  bool ok = (long)imgW * imgH <= 1500000 && (img = (uint16_t *)ps_malloc(imgW * imgH * 2));
  if (ok) ok = png->decode(nullptr, 0) == PNG_SUCCESS;
  png->close();
  return ok;
}

static bool decodeJpg(const String &file, int boxW, int boxH) {
  static JPEGDEC *jpg;
  if (!jpg) jpg = new JPEGDEC();
  if (!jpg->open(file.c_str(), fileOpen, fileClose, jpgRead, jpgSeek, jpgBlock)) return false;
  // let the decoder shrink big pictures by 2/4/8 on the way (much faster), still >= the box
  int w = jpg->getWidth(), h = jpg->getHeight(), scale = 0, div = 1;
  const int opts[] = {0, JPEG_SCALE_HALF, JPEG_SCALE_QUARTER, JPEG_SCALE_EIGHTH};
  for (int i = 1; i < 4; i++)
    if (w / (1 << i) >= boxW && h / (1 << i) >= boxH) { scale = opts[i]; div = 1 << i; }
  imgW = (w + div - 1) / div;
  imgH = (h + div - 1) / div;
  bool ok = (long)imgW * imgH <= 1500000 && (img = (uint16_t *)ps_calloc(imgW * imgH, 2));
  if (ok) {
    jpg->setPixelType(RGB565_BIG_ENDIAN);
    ok = jpg->decode(0, 0, scale) == 1;
  }
  jpg->close();
  return ok;
}

bool coverDraw(const String &file, int x, int y, int w, int h) {
  img = nullptr;
  bool ok = file.endsWith(".png") ? decodePng(file) : decodeJpg(file, w, h);
  if (!ok || !img) { free(img); img = nullptr; return false; }
  // nearest-neighbour fit into the box, one line at a time
  float s = min((float)w / imgW, (float)h / imgH);
  int dw = max(1, (int)(imgW * s)), dh = max(1, (int)(imgH * s));
  int dx = x + (w - dw) / 2, dy = y + (h - dh) / 2;
  static uint16_t line[SCREEN_W];
  for (int r = 0; r < dh; r++) {
    const uint16_t *src = img + (r * imgH / dh) * imgW;
    for (int c = 0; c < dw; c++) line[c] = src[c * imgW / dw];
    tft.pushImage(dx, dy + r, dw, 1, line);
  }
  free(img);
  img = nullptr;
  return true;
}

// ---------------------------------------------------------------- the shop logo

static int logoX, logoY;

static int logoLine(PNGDRAW *d) {
  static uint16_t line[SCREEN_W];
  png->getLineAsRGB565(d, line, PNG_RGB565_BIG_ENDIAN, 0x00000000);
  tft.pushImage(logoX, logoY + d->y, min(d->iWidth, SCREEN_W), 1, line);
  return 1;
}

void drawLogo(int y) {
  if (!png) png = new PNG();
  if (png->openRAM((uint8_t *)LOGO_PNG, sizeof(LOGO_PNG), logoLine) != PNG_SUCCESS) return;
  logoX = (SCREEN_W - png->getWidth()) / 2;
  logoY = y;
  png->decode(nullptr, 0);
  png->close();
}
