#!/usr/bin/env python3
"""
SC2_2_PS4 Melee Map Converter (LotV/HotS -> Wings of Liberty 1.0 Base15405)

Converts modern StarCraft II Melee .SC2Map files (or Blizzard's official free
s2client-proto .zip map packs) into unpacked folder-format .SC2Map directories
compatible with StarCraft II: Wings of Liberty 1.0 (Base15405) on PC and PS4.

Examples:
  python3 tools/convert_melee_wol.py Simple64.SC2Map
  python3 tools/convert_melee_wol.py Melee.zip --password iagreetotheeula
  python3 tools/convert_melee_wol.py path/to/maps/ -o extracted/game/Maps/Melee --ps4-ip 192.168.32.242
"""
import argparse
import ftplib
import os
import re
import struct
import sys
import tempfile
import zipfile
import zlib
import bz2


def build_crypt_table():
    seed = 0x00100001
    table = [0] * 0x500
    for i in range(0x100):
        idx = i
        for _ in range(5):
            seed = (seed * 125 + 3) % 0x2AAAAB
            t1 = (seed & 0xFFFF) << 16
            seed = (seed * 125 + 3) % 0x2AAAAB
            t2 = seed & 0xFFFF
            table[idx] = t1 | t2
            idx += 0x100
    return table


CRYPT = build_crypt_table()


def mpq_hash(s, hash_type):
    s1 = 0x7FED7FED
    s2 = 0xEEEEEEEE
    for ch in s.upper().encode("ascii"):
        s1 = (CRYPT[(hash_type << 8) + ch] ^ ((s1 + s2) & 0xFFFFFFFF)) & 0xFFFFFFFF
        s2 = (ch + s1 + s2 + (s2 << 5) + 3) & 0xFFFFFFFF
    return s1


def mpq_decrypt(buf, key):
    s2 = 0xEEEEEEEE
    out = bytearray(len(buf))
    for i in range(0, len(buf) & ~3, 4):
        s2 = (s2 + CRYPT[0x400 + (key & 0xFF)]) & 0xFFFFFFFF
        v = struct.unpack_from("<I", buf, i)[0]
        v = (v ^ ((key + s2) & 0xFFFFFFFF)) & 0xFFFFFFFF
        key = (((~key << 0x15) + 0x11111111) | (key >> 0x0B)) & 0xFFFFFFFF
        s2 = (v + s2 + (s2 << 5) + 3) & 0xFFFFFFFF
        struct.pack_into("<I", out, i, v)
    return bytes(out)


def decompress_sector(raw, expected_len):
    if len(raw) == expected_len:
        return raw
    ctype = raw[0]
    payload = raw[1:]
    if ctype == 0x02:
        return zlib.decompress(payload)
    if ctype == 0x10:
        return bz2.decompress(payload)
    raise RuntimeError(f"Unsupported MPQ compression 0x{ctype:02x}")


# Valid Wings of Liberty 1.0 (Base15405) fallback tilesets & 8 blend textures
WOL_TILESETS = {
    "Shakuras": (
        "Shakuras",
        "ShakurasCliff0",
        [
            "ShakurasSand", "ShakurasSandDark", "ShakurasDirtCracked", "ShakurasStone",
            "ShakurasRockCracked", "ShakurasRockRough", "ShakurasBricks", "ShakurasHextiles",
        ],
    ),
    "MarSara": (
        "MarSara",
        "MarSaraCliff0",
        [
            "MarSaraDirt", "MarSaraDirtCracked", "MarSaraSand", "MarSaraSandLight",
            "MarSaraRock", "MarSaraCliff", "MarSaraMetal", "MarSaraConcrete",
        ],
    ),
    "BelShir": (
        "BelShir",
        "BelShirCliff0",
        [
            "BelShirGrass", "BelShirGrassDark", "BelShirDirt", "BelShirDirtDark",
            "BelShirRock", "BelShirSand", "BelShirBrick", "BelShirTiles",
        ],
    ),
    "Korhal": (
        "Korhal",
        "KorhalCliff0",
        [
            "KorhalConcrete", "KorhalConcreteDark", "KorhalDirt", "KorhalGrass",
            "KorhalGravel", "KorhalMetal", "KorhalPavement", "KorhalTiles",
        ],
    ),
}


def pick_wol_tileset(raw_tileset_name):
    low = raw_tileset_name.lower()
    if "marsara" in low or "desert" in low or "redstone" in low:
        return WOL_TILESETS["MarSara"]
    if "belshir" in low or "jungle" in low or "haven" in low or "agria" in low:
        return WOL_TILESETS["BelShir"]
    if "korhal" in low or "tarsonis" in low or "city" in low and "shakuras" not in low:
        return WOL_TILESETS["Korhal"]
    return WOL_TILESETS["Shakuras"]


def patch_document_header(b):
    prefix = b[:0x2C]
    cnt = struct.unpack_from("<I", b, 0x2C)[0]
    pos = 0x30
    for _ in range(cnt):
        pos = b.index(b"\x00", pos) + 1
    tail = b[pos:]
    deps = [
        b"bnet:Liberty (Mod)/0.0/999,file:Mods/Liberty.SC2Mod\x00",
        b"bnet:Liberty Multi (Mod)/0.0/999,file:Mods/LibertyMulti.SC2Mod\x00",
    ]
    return prefix + struct.pack("<I", len(deps)) + b"".join(deps) + tail


def patch_map_info(b):
    ver = struct.unpack_from("<I", b, 4)[0]
    w, h = struct.unpack_from("<II", b, 0x10)
    # In v24 fog string starts at 0x24; in v25+ (HotS/LotV) at 0x2A
    fog_off = 0x24 if ver <= 24 else 0x2A
    fog_end = b.index(b"\x00", fog_off) + 1
    ts_end = b.index(b"\x00", fog_end) + 1
    ts_bytes = b[fog_end:ts_end]
    c_l, c_b, c_r, c_t = struct.unpack_from("<IIII", b, ts_end)

    mi = bytearray()
    mi += b"IpaM"
    mi += struct.pack("<I", 24)
    mi += struct.pack("<II", 0x43A4, 0)
    mi += struct.pack("<II", w, h)
    mi += struct.pack("<III", 0, 0, 1)
    mi += b"Black\x00"
    mi += ts_bytes
    mi += struct.pack("<IIII", c_l, c_b, c_r, c_t)
    mi += struct.pack("<I", 0x7F85)
    mi += struct.pack("<I", 1) + b"\x00" * 7
    mi += struct.pack("<i", -1)
    mi += b"\x00" * 8
    mi += struct.pack("<II", 800, 600)
    mi += struct.pack("<II", 1, 1)
    mi += struct.pack("<I", 4)

    def add_player(pid, ctrl, color, race=b""):
        return (
            struct.pack("<BIi", pid, ctrl, color)
            + race
            + b"\x00"
            + struct.pack("<III", 0, 0, 0)
            + b"\x00"
        )

    mi += add_player(0, 3, 0)
    mi += add_player(1, 1, 1, b"Terr")
    mi += add_player(2, 1, 2, b"Prot")
    mi += add_player(15, 4, 0)
    mi += b"\x00" * 28
    return bytes(mi), ts_bytes.rstrip(b"\x00").decode("ascii", "replace")


def patch_t3_terrain_xml(txt, wol_ts, wol_cliff, wol_textures):
    txt = re.sub(r'<terrain version="\d+">', '<terrain version="110">', txt, count=1)
    txt = re.sub(r'\s*<textureSetList num="\d+">.*?</textureSetList>', "", txt, flags=re.S)
    txt = re.sub(r'\s*<blockTextureSetList num="\d+">.*?</blockTextureSetList>', "", txt, flags=re.S)
    txt = re.sub(r'tileSet="[^"]+"', f'tileSet="{wol_ts}"', txt, count=1)
    txt = re.sub(r'(<cliffSet i="\d+" name=")[^"]*("/>)', rf'\g<1>{wol_cliff}\g<2>', txt)

    tex_block = ['        <textureList num="8">']
    for i, name in enumerate(wol_textures):
        tex_block.append(f'            <texture i="{i}" name="{name}"/>')
    tex_block.append("        </textureList>")
    txt = re.sub(
        r'\s*<textureList num="\d+">.*?</textureList>',
        "\n" + "\n".join(tex_block),
        txt,
        flags=re.S,
    )
    return txt


def sanitize_wol_units(txt, wol_ts):
    txt = re.sub(r"RichMineralField\d+", "RichMineralField", txt)
    txt = re.sub(r"MineralField\d+", "MineralField", txt)
    txt = re.sub(r'<Terrain id="[^"]+"/>', f'<Terrain id="{wol_ts}"/>', txt)
    return txt


def pause_melee_deadline(txt):
    """Keep Base15405 from declaring a draw on an unconfigured game clock."""
    if "GameSetAbsoluteTimeRemaining" in txt:
        return txt
    newline = "\r\n" if "\r\n" in txt else "\n"
    return re.sub(r"(?m)^([ \t]*)MeleeInitResources\(\);",
                  lambda m: m[1] + "GameSetAbsoluteTimeRemainingPaused(true);" + newline + m[0],
                  txt, count=1)


def convert_map(src_path, dst_dir):
    data = open(src_path, "rb").read()
    if data[:4] != b"MPQ\x1a":
        raise RuntimeError(f"Not an MPQ archive: {src_path}")
    magic, hdr_sz, arch_sz, fmt, blk_shift, hash_off, blk_off, hash_cnt, blk_cnt = struct.unpack_from(
        "<4sIIHHIIII", data, 0
    )
    sector_sz = 512 << blk_shift
    hash_raw = mpq_decrypt(data[hash_off : hash_off + hash_cnt * 16], mpq_hash("(hash table)", 3))
    blk_raw = mpq_decrypt(data[blk_off : blk_off + blk_cnt * 16], mpq_hash("(block table)", 3))
    hashes = [struct.unpack_from("<IIHHI", hash_raw, i * 16) for i in range(hash_cnt)]
    blocks = [struct.unpack_from("<IIII", blk_raw, i * 16) for i in range(blk_cnt)]

    def read_file(name):
        h0, ha, hb = mpq_hash(name, 0) % hash_cnt, mpq_hash(name, 1), mpq_hash(name, 2)
        bi = None
        for step in range(hash_cnt):
            e = hashes[(h0 + step) % hash_cnt]
            if e[4] == 0xFFFFFFFF:
                break
            if e[0] == ha and e[1] == hb:
                bi = e[4]
                break
        if bi is None:
            return None
        f_off, c_sz, f_sz, flags = blocks[bi]
        if f_sz == 0:
            return b""
        raw = data[f_off : f_off + c_sz]
        if flags & 0x01000000:
            return decompress_sector(raw, f_sz) if (flags & 0x200) else raw[:f_sz]
        if not (flags & 0x200):
            return raw[:f_sz]
        n_sec = (f_sz + sector_sz - 1) // sector_sz
        n_offs = n_sec + 1 + (1 if (flags & 0x04000000) else 0)
        offs = struct.unpack_from(f"<{n_offs}I", raw, 0)
        out = bytearray()
        rem = f_sz
        for s in range(n_sec):
            exp = min(sector_sz, rem)
            out.extend(decompress_sector(raw[offs[s] : offs[s + 1]], exp))
            rem -= exp
        return bytes(out)

    lf = read_file("(listfile)")
    if lf is None:
        raise RuntimeError(f"Missing (listfile) in {src_path}")
    names = [line.strip() for line in lf.decode("utf-8").splitlines() if line.strip()]

    # Parse MapInfo first so we know the target WoL tileset for all other files
    raw_mi = read_file("MapInfo")
    if raw_mi is None:
        raise RuntimeError(f"Missing MapInfo in {src_path}")
    patched_mi, orig_ts = patch_map_info(raw_mi)
    wol_ts, wol_cliff, wol_textures = pick_wol_tileset(orig_ts)

    os.makedirs(dst_dir, exist_ok=True)
    for name in names:
        content = read_file(name)
        if content is None:
            continue
        rel = name.replace("\\", "/")
        if any(part in ("", ".", "..") for part in rel.split("/")) or ":" in rel:
            raise ValueError("Invalid map entry")
        out_path = os.path.join(dst_dir, rel)
        os.makedirs(os.path.dirname(out_path), exist_ok=True)
        if rel == "DocumentInfo":
            content = (
                '<?xml version="1.0" encoding="utf-8"?>\r\n'
                "<DocInfo>\r\n"
                "    <ModType>\r\n"
                "        <Value>Interface</Value>\r\n"
                "    </ModType>\r\n"
                "    <Dependencies>\r\n"
                "        <Value>bnet:Liberty (Mod)/0.0/999,file:Mods/Liberty.SC2Mod</Value>\r\n"
                "        <Value>bnet:Liberty Multi (Mod)/0.0/999,file:Mods/LibertyMulti.SC2Mod</Value>\r\n"
                "    </Dependencies>\r\n"
                "</DocInfo>\r\n"
            ).encode("utf-8")
        elif rel == "DocumentHeader":
            content = patch_document_header(content)
        elif rel == "MapInfo":
            content = patched_mi
        elif rel == "t3CellFlags":
            b = bytearray(content)
            struct.pack_into("<I", b, 4, 101)
            content = bytes(b)
        elif rel == "t3Terrain.xml":
            content = patch_t3_terrain_xml(
                content.decode("utf-8"), wol_ts, wol_cliff, wol_textures
            ).encode("utf-8")
        elif rel in ("Objects", "Preload.xml"):
            content = sanitize_wol_units(content.decode("utf-8"), wol_ts).encode("utf-8")
        elif rel == "MapScript.galaxy":
            txt = content.decode("utf-8")
            if "GameSetLighting(" not in txt:
                txt = txt.replace(
                    "    MeleeInitResources();",
                    f'    GameSetLighting("{wol_ts}", 0.0);\r\n    MeleeInitResources();',
                )
            txt = pause_melee_deadline(txt)
            # Remote players send their own orders in EutherSphere skirmish.
            txt = txt.replace("    MeleeInitAI();", "    // MeleeInitAI();")
            txt = txt.replace("    MeleeInitOptions();", "    // MeleeInitOptions();")
            content = txt.encode("utf-8")
        open(out_path, "wb").write(content)
    print(f"[OK] {os.path.basename(src_path)} ({orig_ts} -> {wol_ts}) => {dst_dir} ({len(names)} files)")
    return dst_dir


def upload_to_ps4(map_dirs, ps4_ip, ps4_port):
    ftp = ftplib.FTP()
    ftp.connect(ps4_ip, ps4_port, timeout=30)
    ftp.login()

    def ensure_dir(path):
        cur = ""
        for p in [x for x in path.split("/") if x]:
            cur += "/" + p
            try:
                ftp.mkd(cur)
            except Exception:
                pass

    total = 0
    for src_root in map_dirs:
        map_name = os.path.basename(src_root.rstrip("/"))
        dst_root = f"/data/sc2/Maps/Melee/{map_name}"
        for root, _, files in os.walk(src_root):
            rel = os.path.relpath(root, src_root)
            rdir = dst_root if rel == "." else f"{dst_root}/{rel}"
            ensure_dir(rdir)
            for fn in files:
                with open(os.path.join(root, fn), "rb") as f:
                    ftp.storbinary(f"STOR {rdir}/{fn}", f, 65536)
                total += 1
        print(f"[PS4] Uploaded {map_name} -> {dst_root}")
    ftp.quit()
    print(f"[PS4] Done ({total} files uploaded to {ps4_ip}:{ps4_port})")


def collect_inputs(inputs, password, tmp_dir):
    found = []
    for item in inputs:
        if os.path.isdir(item):
            for fn in sorted(os.listdir(item)):
                p = os.path.join(item, fn)
                if os.path.isfile(p) and fn.lower().endswith(".sc2map"):
                    found.append(p)
        elif os.path.isfile(item) and item.lower().endswith(".zip"):
            pwd = password.encode("utf-8") if password else None
            with zipfile.ZipFile(item, "r") as zf:
                for member in zf.namelist():
                    if member.lower().endswith(".sc2map") and not member.endswith("/"):
                        out = zf.extract(member, tmp_dir, pwd=pwd)
                        found.append(out)
        elif os.path.isfile(item) and item.lower().endswith(".sc2map"):
            found.append(item)
        else:
            print(f"[skip] {item}", file=sys.stderr)
    return found


def main():
    ap = argparse.ArgumentParser(
        description="Convert StarCraft II Melee .SC2Map files or .zip map packs to WoL 1.0 (Base15405)."
    )
    ap.add_argument(
        "inputs",
        nargs="*",
        help="Input .SC2Map files, folders, or .zip map packs (default: Simple64/96/128 in extracted/game/Maps/Melee)",
    )
    ap.add_argument(
        "-o", "--output-dir",
        default="extracted/game/Maps/Melee",
        help="Output directory for converted *_WoL.SC2Map folders (default: extracted/game/Maps/Melee)",
    )
    ap.add_argument(
        "--password",
        default="iagreetotheeula",
        help="Password for encrypted Blizzard .zip map packs (default: iagreetotheeula)",
    )
    ap.add_argument(
        "--ps4-ip",
        default=None,
        help="Optional PS4 GoldHEN FTP IP to upload converted maps directly to /data/sc2/Maps/Melee/",
    )
    ap.add_argument("--ps4-port", type=int, default=2121, help="PS4 FTP port (default: 2121)")
    args = ap.parse_args()

    inputs = args.inputs
    if not inputs:
        inputs = [
            f"extracted/game/Maps/Melee/{n}.SC2Map"
            for n in ("Simple64", "Simple96", "Simple128")
            if os.path.isfile(f"extracted/game/Maps/Melee/{n}.SC2Map")
        ]
    if not inputs:
        ap.error("No input .SC2Map files found. Pass a .SC2Map file, folder, or .zip map pack.")

    converted = []
    with tempfile.TemporaryDirectory(prefix="sc2_wol_conv_") as tmp_dir:
        sources = collect_inputs(inputs, args.password, tmp_dir)
        for src in sources:
            base = os.path.basename(src)
            stem = base[:-7] if base.lower().endswith(".sc2map") else base
            if not stem.endswith("_WoL"):
                stem += "_WoL"
            dst = os.path.join(args.output_dir, stem + ".SC2Map")
            try:
                converted.append(convert_map(src, dst))
            except Exception as exc:
                print(f"[ERR] {src}: {exc}", file=sys.stderr)

    if args.ps4_ip and converted:
        upload_to_ps4(converted, args.ps4_ip, args.ps4_port)


if __name__ == "__main__":
    main()
