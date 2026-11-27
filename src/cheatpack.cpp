#include "cheatpack.h"
#include <esp_partition.h>
#include <rom/miniz.h>
#include <vector>
#include <algorithm>

struct PackGame { uint32_t system, nameOff, blobOff, blobLen, rawLen; };
struct PackCrc { uint32_t crc, game; };

static const uint8_t *pack;
static uint32_t nGames, nCrcs;
static const PackGame *games;
static const PackCrc *crcs;

bool packReady() {
  static bool tried = false;
  if (tried) return pack != nullptr;
  tried = true;
  const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "cheats");
  if (!part) { printf("cheat pack: no partition\n"); return false; }
  const void *p;
  spi_flash_mmap_handle_t h;
  if (esp_partition_mmap(part, 0, part->size, SPI_FLASH_MMAP_DATA, &p, &h) != ESP_OK) { printf("cheat pack: mmap failed\n"); return false; }
  const uint32_t *head = (const uint32_t *)p;
  if (memcmp(p, "CHTP", 4) || head[1] != 1 || head[6] > part->size) { printf("cheat pack: not flashed\n"); return false; }
  pack = (const uint8_t *)p;
  nGames = head[2];
  nCrcs = head[3];
  games = (const PackGame *)(pack + head[4]);
  crcs = (const PackCrc *)(pack + head[5]);
  printf("cheat pack: %u games\n", (unsigned)nGames);
  return true;
}

int packFind(char system, uint32_t crc) {
  if (!packReady()) return -1;
  int lo = 0, hi = nCrcs - 1;                           // first row with this crc
  while (lo < hi) { int mid = (lo + hi) / 2; if (crcs[mid].crc < crc) lo = mid + 1; else hi = mid; }
  for (uint32_t i = lo; i < nCrcs && crcs[i].crc == crc; i++)
    if (games[crcs[i].game].system == (uint32_t)system) return crcs[i].game;
  return -1;
}

const char *packName(int g) { return (const char *)(pack + games[g].nameOff); }

// Lower-case words of a game name, leaving out (regions), [tags], the leading "001" of
// numbered collections and words that say nothing ("the", "of").
static std::vector<String> words(const char *name) {
  std::vector<String> out;
  String w;
  int depth = 0;
  for (const char *c = name;; c++) {
    char ch = *c;
    if (ch == '(' || ch == '[') depth++;
    if (ch == ')' || ch == ']') { depth--; continue; }
    if (depth <= 0 && isalnum((unsigned char)ch)) { w += (char)tolower(ch); continue; }
    if (w.length()) {
      bool number = true;
      for (char d : w) if (!isdigit((unsigned char)d)) number = false;
      bool lead = out.empty() && number && w.length() >= 2;
      if (!lead && w != "the" && w != "of" && w != "and") out.push_back(w);
      w = "";
    }
    if (!ch) break;
  }
  return out;
}

int packSuggest(char system, const char *romName, int *out, int max) {
  if (!packReady()) return 0;
  std::vector<String> q = words(romName);
  if (q.empty()) return 0;
  struct Hit { int game, score, len; };
  std::vector<Hit> hits;
  for (uint32_t g = 0; g < nGames; g++) {
    if (games[g].system != (uint32_t)system) continue;
    std::vector<String> w = words(packName(g));
    int common = 0;
    for (auto &a : q)
      for (auto &b : w)
        if (a == b) { common++; break; }
    if (common) hits.push_back({(int)g, common * 100 - (int)w.size(), (int)strlen(packName(g))});
  }
  std::sort(hits.begin(), hits.end(), [](const Hit &a, const Hit &b) { return a.score != b.score ? a.score > b.score : a.len < b.len; });
  int n = 0;
  for (auto &h : hits) { if (n >= max) break; out[n++] = h.game; }
  return n;
}

char *packCheatText(int g) {
  const PackGame &e = games[g];
  char *text = (char *)ps_malloc(e.rawLen + 1);
  tinfl_decompressor *inf = (tinfl_decompressor *)malloc(sizeof(tinfl_decompressor));
  if (!text || !inf) { free(text); free(inf); return nullptr; }
  tinfl_init(inf);
  size_t inLen = e.blobLen, outLen = e.rawLen;
  tinfl_status st = tinfl_decompress(inf, pack + e.blobOff, &inLen, (uint8_t *)text, (uint8_t *)text, &outLen,
                                     TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
  free(inf);
  if (st != TINFL_STATUS_DONE || outLen != e.rawLen) { free(text); return nullptr; }
  text[outLen] = 0;
  return text;
}
