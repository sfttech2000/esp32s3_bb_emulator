#pragma once
// Reading ROMs that sit inside .zip files (the first file in the archive), with the
// ESP32-S3's built-in inflate (miniz in ROM).
#include <Arduino.h>

bool isZip(const char *path);

// Name of the first file inside the zip ("" when unreadable); used to tell the system
// when the folder name doesn't.
String zipInnerName(const char *path);

// Unpacks the first file into PSRAM, zero-padded up to a multiple of `align` bytes and at
// least `minSize`. The buffer is never freed (the cores keep pointers into it until restart).
uint8_t *zipLoad(const char *path, size_t *size, size_t align = 0x4000, size_t minSize = 0);

// CRC32 of the ROM (of the file inside a zip): the key No-Intro / libretro lists use.
uint32_t romCrc32(const char *path);
