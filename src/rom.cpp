#include "rom.h"
#include <rom/miniz.h>
#include <rom/crc.h>

bool isZip(const char *path) {
  const char *dot = strrchr(path, '.');
  return dot && !strcasecmp(dot, ".zip");
}

static uint16_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

struct ZipEntry { uint16_t method; uint32_t crc, csize, usize, localOffset; char name[128]; };

// First entry of the central directory (sizes there are right even when the local
// header defers them to a data descriptor).
static bool firstEntry(FILE *f, ZipEntry &e) {
  if (fseek(f, 0, SEEK_END) != 0) return false;
  long len = ftell(f);
  long tail = min(len, 22L + 1024);              // end-of-central-directory record + a short comment
  uint8_t buf[22 + 1024];
  fseek(f, len - tail, SEEK_SET);
  if (fread(buf, 1, tail, f) != (size_t)tail) return false;
  int eocd = -1;
  for (int i = tail - 22; i >= 0; i--)
    if (le32(buf + i) == 0x06054b50) { eocd = i; break; }
  if (eocd < 0) return false;
  uint32_t cdOffset = le32(buf + eocd + 16);
  uint8_t h[46];
  fseek(f, cdOffset, SEEK_SET);
  if (fread(h, 1, 46, f) != 46 || le32(h) != 0x02014b50) return false;
  e.method = le16(h + 10);
  e.crc = le32(h + 16);
  e.csize = le32(h + 20);
  e.usize = le32(h + 24);
  e.localOffset = le32(h + 42);
  int nameLen = min((int)le16(h + 28), (int)sizeof(e.name) - 1);
  fread(e.name, 1, nameLen, f);
  e.name[nameLen] = 0;
  return true;
}

String zipInnerName(const char *path) {
  FILE *f = fopen(path, "rb");
  if (!f) return "";
  ZipEntry e;
  bool ok = firstEntry(f, e);
  fclose(f);
  return ok ? String(e.name) : String("");
}

uint8_t *zipLoad(const char *path, size_t *size, size_t align, size_t minSize) {
  FILE *f = fopen(path, "rb");
  if (!f) return nullptr;
  ZipEntry e;
  uint8_t *out = nullptr, *packed = nullptr;
  uint8_t lh[30];
  if (!firstEntry(f, e) || (e.method != 0 && e.method != 8)) goto fail;
  fseek(f, e.localOffset, SEEK_SET);
  if (fread(lh, 1, 30, f) != 30 || le32(lh) != 0x04034b50) goto fail;
  fseek(f, e.localOffset + 30 + le16(lh + 26) + le16(lh + 28), SEEK_SET);
  {
    size_t alloc = max((size_t)e.usize, minSize);
    if (align) alloc = (alloc + align - 1) / align * align;
    out = (uint8_t *)ps_calloc(1, alloc);
    if (!out) goto fail;
    if (e.method == 0) {
      if (fread(out, 1, e.usize, f) != e.usize) goto fail;
    } else {
      packed = (uint8_t *)ps_malloc(e.csize);
      if (!packed || fread(packed, 1, e.csize, f) != e.csize) goto fail;
      // (the decompressor state is ~11 KB: on the heap, not the loop task's stack)
      tinfl_decompressor *inf = (tinfl_decompressor *)malloc(sizeof(tinfl_decompressor));
      if (!inf) goto fail;
      tinfl_init(inf);
      size_t inLen = e.csize, outLen = e.usize;
      tinfl_status st = tinfl_decompress(inf, packed, &inLen, out, out, &outLen, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
      free(inf);
      if (st != TINFL_STATUS_DONE || outLen != e.usize) goto fail;
      free(packed);
    }
    fclose(f);
    *size = e.usize;
    printf("zip: %s -> %s (%u bytes)\n", path, e.name, (unsigned)e.usize);
    return out;
  }
fail:
  printf("zip: cannot read %s\n", path);
  free(packed);
  free(out);
  fclose(f);
  return nullptr;
}

uint32_t romCrc32(const char *path) {
  FILE *f = fopen(path, "rb");
  if (!f) return 0;
  uint32_t crc = 0;
  if (isZip(path)) {                                     // the archive already holds it
    ZipEntry e;
    if (firstEntry(f, e)) crc = e.crc;
  } else {
    uint8_t *buf = (uint8_t *)malloc(4096);
    size_t n;
    while (buf && (n = fread(buf, 1, 4096, f)) > 0) crc = crc32_le(crc, buf, n);
    free(buf);
  }
  fclose(f);
  return crc;
}
