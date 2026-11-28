# Retro S3

A retro game handheld on the LCDwiki / Hosyond **2.8" ESP32-S3 Display** (ES3C28P: ILI9341,
ES8311 audio, microSD) played with a **Bluetooth LE pad** (ShanWan Q36).

![game list](docs/screenshots/01_game_list.png) ![NES](docs/screenshots/03_nes_nova_the_squirrel.png)

**Install from the browser:** https://sfttech2000.github.io/retro-s3-flasher/ (no tools needed).
No games are included: put ROMs you are entitled to use on the microSD card.

## What it does

- Game Boy, Game Boy Color, NES / Famicom, Master System, Game Gear, SG-1000, mostly at 60 fps,
  with sound on the board's speaker
- ROMs from microSD (FAT32), plain or `.zip`, in system folders as on an R36S / EmulationStation card
  (`gb`, `gbc`, `nes`, `gamegear`, `mastersystem`, `sg-1000` ... at the root or in `/roms`)
- Game list: recently played, favourites, search across systems, jump by letter, box art (from
  `downloaded_images` next to the games or `/covers`)
- In game: save states, resume where you left off, fast forward, volume on L / R, three screen sizes,
  palettes
- Cheats: a built-in pack of 80,000+ cheats for 4,600+ games (libretro-database), found by the ROM's
  CRC32 or by name; codes can also be typed in (Game Genie, GameShark, Action Replay, `address:value`)
- The pad stays connected between games; a BT button switches Bluetooth on and off
- Game clocks (Pokemon Gold / Silver / Crystal ...) keep time while the console is off: the time is
  fetched over Wi-Fi at power-on (then Wi-Fi goes off again); R2 / L2 in the game list opens the
  Wi-Fi screen

Button guide (Thai): see the installer's [guide.txt](https://sfttech2000.github.io/retro-s3-flasher/guide.txt).

## Building

PlatformIO, Arduino core 2.x (`espressif32@6.9.0`; the BLE pad code does not build on core 3).

```
pio run -e es3c28p -t upload                 # development build (serial test commands)
pio run -e es3c28p_release                   # the give-away build
python tools/make_flasher_bins.py <dir>      # boot.bin @0x0, app.bin @0xe000, cheats.bin @0x610000
```

The cheat pack (`tools/cheats.bin`, written to the `cheats` partition at 0x610000) is rebuilt with
`tools/make_cheatpack.py` from a libretro-database checkout; `pio run -t upload` does not write it.

| Path | What |
| --- | --- |
| `src/main.cpp` | game list (scan, tabs, search, covers) |
| `src/emu_gb.cpp`, `emu_nes.cpp`, `emu_sms.cpp` | glue to each emulator core |
| `src/hw.cpp` | screen (scaled, changed rows only), ES8311 audio, buttons, microSD |
| `src/ui.cpp` | in-game menu, on-screen keyboard |
| `src/cheats.cpp`, `cheatpack.cpp` | cheats and the built-in pack |
| `src/pad.cpp` | the BLE pad (HID over GATT) |
| `src/rom.cpp`, `cover.cpp` | zip and CRC32, box art (PNG / JPG) |
| `lib/gnuboy`, `lib/nofrendo`, `lib/smsplus` | emulator cores from retro-go |

## Credits and licences

This project is GPLv2 (see `LICENSE`), as the emulator cores it is built on:

- [retro-go](https://github.com/ducalex/retro-go) by ducalex: the gnuboy (Game Boy / Color), nofrendo
  (NES) and SMS Plus (Master System / Game Gear / SG-1000) cores, GPLv2; their own `COPYING` and
  `CREDITS` files are in `lib/`
- [libretro-database](https://github.com/libretro/libretro-database): the cheat pack, CC BY-SA 4.0
- [TFT_eSPI](https://github.com/Bodmer/TFT_eSPI), [PNGdec and JPEGDEC](https://github.com/bitbank2)
- Screenshots: [Nova the Squirrel](https://github.com/NovaSquirrel/NovaTheSquirrel) (NovaSquirrel,
  GPL-3.0) and [µCity](https://github.com/AntonioND/ucity) (AntonioND, graphics CC BY-SA 4.0); see
  `docs/screenshots/CREDITS.md`

Game Boy, NES, Master System and Game Gear are trademarks of their owners; this project is not
affiliated with them.

Retro S3 by tee & claude.
