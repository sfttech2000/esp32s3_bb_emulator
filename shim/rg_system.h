// Minimal stand-in for retro-go's rg_system.h: just what the gnuboy / nofrendo / smsplus cores use.
#pragma once
#include <stdio.h>
#include <stdint.h>
#include <esp_attr.h>
#include <rom/crc.h>

#define RG_LOG_PRINTF 0
#define rg_system_log(level, ctx, ...) printf(__VA_ARGS__)
#define rg_crc32(crc, buf, len) crc32_le(crc, (const uint8_t *)(buf), len)
#define rg_input_read_gamepad() (1)
