#!/usr/bin/env python3
"""Build the built-in cheat pack (cheats.bin) from libretro-database.

    python tools/make_cheatpack.py <libretro-database checkout> <out cheats.bin>

The checkout needs cht/<system>/ and metadat/no-intro/<system>.dat for the six systems below
(a sparse checkout is enough). The pack goes into the "cheats" flash partition:

    esptool.py --chip esp32s3 write_flash 0x610000 cheats.bin

Data: libretro-database, CC BY-SA 4.0 (https://github.com/libretro/libretro-database).

Format (little-endian):
    header   "CHTP" u32 version, u32 games, u32 crcs, u32 gamesOff, u32 crcOff, u32 total
    games    per game: u32 system ('G' Game Boy/Color, 'N' NES, 'S' Master System/GG/SG-1000),
             u32 nameOff, u32 blobOff, u32 blobLen, u32 rawLen      (sorted by system, name)
    crcs     per ROM: u32 crc32, u32 game                            (sorted by crc)
    then the names (NUL-terminated) and the blobs: raw deflate of "description<TAB>code\n" lines
"""
import os, re, struct, sys, zlib

SYSTEMS = [  # (cht folder / dat name, pack system)
    ("Nintendo - Game Boy", "G"),
    ("Nintendo - Game Boy Color", "G"),
    ("Nintendo - Nintendo Entertainment System", "N"),
    ("Sega - Master System - Mark III", "S"),
    ("Sega - Game Gear", "S"),
    ("Sega - SG-1000", "S"),
]
# cheat-device tags libretro appends to a game's name; files differing only by these are merged
DEVICE_TAGS = ["Game Genie", "Action Replay", "Pro Action Replay", "GameShark", "Game Shark",
               "Xploder", "Code Breaker", "Rumbles", "diff"]

HEX = set("0123456789ABCDEF")
NES_GG = "APZLGITYEOXUKSVN"


def all_hex(s):
    return len(s) > 0 and all(c in HEX for c in s)


def code_ok(system, part):
    """Mirror of decodeOne() in src/cheats.cpp: can the firmware use this code?"""
    s = part.strip().upper().replace(" ", "").replace("$", "")
    if ":" in s:
        a, v = s.split(":", 1)
        return all_hex(a) and all_hex(v)
    dashed = "-" in s
    s = s.replace("-", "")
    if system == "G":
        if not dashed and len(s) == 8 and all_hex(s):
            return True
        return all_hex(s) and len(s) in (6, 9)
    if system == "N":
        if len(s) in (6, 8) and all(c in NES_GG for c in s) and not all_hex(s):
            return True
        return len(s) == 6 and all_hex(s)
    if system == "S":
        return (len(s) == 8 and all_hex(s)) or (dashed and all_hex(s) and len(s) in (6, 9))
    return False


def read_cht(path):
    fields = {}
    for line in open(path, encoding="utf-8", errors="replace"):
        m = re.match(r'\s*cheat(\d+)_(desc|code)\s*=\s*"?(.*?)"?\s*$', line)
        if m:
            fields.setdefault(int(m.group(1)), {})[m.group(2)] = m.group(3)
    return [fields[i] for i in sorted(fields)]


def base_name(fname):
    name = fname[:-4]  # .cht
    changed = True
    while changed:
        changed = False
        for tag in DEVICE_TAGS:
            if name.endswith(" (%s)" % tag):
                name = name[: -len(tag) - 3]
                changed = True
    return name


def read_dat(path):
    """No-Intro dat: game name -> list of ROM crc32s (NES lists the ROM with and without header)."""
    out, name = {}, None
    for line in open(path, encoding="utf-8", errors="replace"):
        m = re.match(r'\s*name "(.*)"\s*$', line)
        if m:
            name = m.group(1)
        m = re.search(r'rom \(.*crc ([0-9A-Fa-f]{8})', line)
        if m and name:
            out.setdefault(name, []).append(int(m.group(1), 16))
    return out


def main(db, out_path):
    games = {}  # (system, name) -> list of (desc, code)
    crcs = {}   # (system, name) -> set of crc
    total = kept = 0
    for folder, system in SYSTEMS:
        cdir = os.path.join(db, "cht", folder)
        for f in sorted(os.listdir(cdir)):
            if not f.endswith(".cht"):
                continue
            key = (system, base_name(f))
            for c in read_cht(os.path.join(cdir, f)):
                code = c.get("code", "")
                total += 1
                parts = code.replace(";", "+").split("+")
                if not code or not all(code_ok(system, p) for p in parts if p):
                    continue
                desc = c.get("desc", "").replace("\t", " ").strip() or code
                games.setdefault(key, []).append((desc, code))
                kept += 1
        dat = read_dat(os.path.join(db, "metadat", "no-intro", folder + ".dat"))
        for name, rom_crcs in dat.items():
            if (system, name) in games:
                crcs.setdefault((system, name), set()).update(rom_crcs)

    keys = sorted(games, key=lambda k: (k[0], k[1].lower()))
    index = {k: i for i, k in enumerate(keys)}
    crc_rows = sorted((crc, index[k]) for k, s in crcs.items() for crc in s)

    head = 32
    games_off = head
    crc_off = games_off + 20 * len(keys)
    str_off = crc_off + 8 * len(crc_rows)
    names = b""
    name_offs = []
    for k in keys:
        name_offs.append(str_off + len(names))
        names += k[1].encode("utf-8") + b"\0"
    blob_off = str_off + len(names)
    blobs = b""
    entries = []
    for i, k in enumerate(keys):
        raw = "".join("%s\t%s\n" % dc for dc in games[k]).encode("utf-8")
        z = zlib.compressobj(9, zlib.DEFLATED, -15)
        packed = z.compress(raw) + z.flush()
        entries.append((ord(k[0]), name_offs[i], blob_off + len(blobs), len(packed), len(raw)))
        blobs += packed

    out = bytearray()
    out += b"CHTP" + struct.pack("<6I", 1, len(keys), len(crc_rows), games_off, crc_off, 0)
    out += b"\0" * (head - len(out))
    for e in entries:
        out += struct.pack("<5I", *e)
    for crc, g in crc_rows:
        out += struct.pack("<2I", crc, g)
    out += names + blobs
    struct.pack_into("<I", out, 24, len(out))
    open(out_path, "wb").write(out)

    matched = sum(1 for k in keys if k in crcs)
    print("games with cheats: %d (%d found in No-Intro by CRC)" % (len(keys), matched))
    print("cheats usable: %d of %d (%.0f%%)" % (kept, total, 100.0 * kept / max(1, total)))
    print("pack: %s, %d bytes" % (out_path, len(out)))


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
