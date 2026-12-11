#!/usr/bin/env python3
"""
Convert Blizzard's official free s2client-proto Melee.zip maps (LotV 2017)
into unpacked folder-format Wings of Liberty 1.0 (Base15405) .SC2Map directories.
"""
import os, sys, re, struct, zlib, bz2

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
    elif ctype == 0x10:
        return bz2.decompress(payload)
    raise RuntimeError(f"Unsupported MPQ compression 0x{ctype:02x}")

SHAKURAS_WOL_TEXTURES = [
    "ShakurasSand", "ShakurasSandDark", "ShakurasDirtCracked", "ShakurasStone",
    "ShakurasRockCracked", "ShakurasRockRough", "ShakurasBricks", "ShakurasHextiles",
]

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
    # Extract width, height, tileset string, and camera bounds from v39 MapInfo
    w, h = struct.unpack_from("<II", b, 0x10)
    # Fog/bg string starts at 0x2A in v39, followed by null-terminated tileset string
    fog_end = b.index(b"\x00", 0x2A) + 1
    ts_end = b.index(b"\x00", fog_end) + 1
    ts_bytes = b[fog_end:ts_end]
    c_l, c_b, c_r, c_t = struct.unpack_from("<IIII", b, ts_end)

    mi = bytearray()
    mi += b"IpaM"
    mi += struct.pack("<I", 24)
    mi += struct.pack("<II", 0x43a4, 0)
    mi += struct.pack("<II", w, h)
    mi += struct.pack("<III", 0, 0, 1)
    mi += b"Black\x00"
    mi += ts_bytes
    mi += struct.pack("<IIII", c_l, c_b, c_r, c_t)
    mi += struct.pack("<I", 0x7f85)
    mi += struct.pack("<I", 1) + b"\x00" * 7
    mi += struct.pack("<i", -1)
    mi += b"\x00" * 8
    mi += struct.pack("<II", 800, 600)
    mi += struct.pack("<II", 1, 1)
    mi += struct.pack("<I", 4)
    def add_player(pid, ctrl, color, race=b""):
        return struct.pack("<BIi", pid, ctrl, color) + race + b"\x00" + struct.pack("<III", 0, 0, 0) + b"\x00"
    mi += add_player(0,  3,  0)
    mi += add_player(1,  1,  1, b"Terr")
    mi += add_player(2,  1,  2, b"Prot")
    mi += add_player(15, 4,  0)
    mi += b"\x00" * 28
    return bytes(mi)

def patch_t3_terrain_xml(txt):
    txt = txt.replace('<terrain version="114">', '<terrain version="110">')
    txt = re.sub(r'\s*<textureSetList num="8">.*?</textureSetList>', '', txt, flags=re.S)
    txt = re.sub(r'\s*<blockTextureSetList num="\d+">.*?</blockTextureSetList>', '', txt, flags=re.S)
    def trim_tex(m):
        lines = [l for l in m.group(0).splitlines() if 'name=""' not in l]
        return "\n".join(lines).replace('num="64"', 'num="8"')
    txt = re.sub(r'<textureList num="64">.*?</textureList>', trim_tex, txt, flags=re.S)
    txt = txt.replace("ShakurasTemple", "Shakuras")
    for i, name in enumerate(SHAKURAS_WOL_TEXTURES):
        txt = re.sub(rf'(<texture i="{i}" name=")[^"]*("/>)', rf'\g<1>{name}\g<2>', txt)
    return txt

def convert_map(src_path, dst_dir):
    data = open(src_path, "rb").read()
    magic, hdr_sz, arch_sz, fmt, blk_shift, hash_off, blk_off, hash_cnt, blk_cnt = struct.unpack_from("<4sIIHHIIII", data, 0)
    assert magic == b"MPQ\x1a"
    sector_sz = 512 << blk_shift
    hash_raw = mpq_decrypt(data[hash_off:hash_off + hash_cnt * 16], mpq_hash("(hash table)", 3))
    blk_raw  = mpq_decrypt(data[blk_off:blk_off + blk_cnt * 16], mpq_hash("(block table)", 3))
    hashes = [struct.unpack_from("<IIHHI", hash_raw, i * 16) for i in range(hash_cnt)]
    blocks = [struct.unpack_from("<IIII", blk_raw, i * 16) for i in range(blk_cnt)]

    def read_file(name):
        h0, ha, hb = mpq_hash(name, 0) % hash_cnt, mpq_hash(name, 1), mpq_hash(name, 2)
        bi = None
        for step in range(hash_cnt):
            e = hashes[(h0 + step) % hash_cnt]
            if e[4] == 0xFFFFFFFF: break
            if e[0] == ha and e[1] == hb:
                bi = e[4]; break
        if bi is None: return None
        f_off, c_sz, f_sz, flags = blocks[bi]
        if f_sz == 0: return b""
        raw = data[f_off:f_off + c_sz]
        if flags & 0x01000000:
            return decompress_sector(raw, f_sz) if (flags & 0x200) else raw[:f_sz]
        if not (flags & 0x200): return raw[:f_sz]
        n_sec = (f_sz + sector_sz - 1) // sector_sz
        offs = struct.unpack_from(f"<{n_sec+1 + (1 if (flags & 0x04000000) else 0)}I", raw, 0)
        out = bytearray(); rem = f_sz
        for s in range(n_sec):
            exp = min(sector_sz, rem)
            out.extend(decompress_sector(raw[offs[s]:offs[s+1]], exp))
            rem -= exp
        return bytes(out)

    lf = read_file("(listfile)")
    names = [line.strip() for line in lf.decode("utf-8").splitlines() if line.strip()]
    os.makedirs(dst_dir, exist_ok=True)
    for name in names:
        content = read_file(name)
        if content is None: continue
        rel = name.replace("\\", "/")
        out_path = os.path.join(dst_dir, rel)
        os.makedirs(os.path.dirname(out_path), exist_ok=True)
        if rel == "DocumentInfo":
            content = (
                '<?xml version="1.0" encoding="utf-8"?>\r\n'
                '<DocInfo>\r\n'
                '    <ModType>\r\n'
                '        <Value>Interface</Value>\r\n'
                '    </ModType>\r\n'
                '    <Dependencies>\r\n'
                '        <Value>bnet:Liberty (Mod)/0.0/999,file:Mods/Liberty.SC2Mod</Value>\r\n'
                '        <Value>bnet:Liberty Multi (Mod)/0.0/999,file:Mods/LibertyMulti.SC2Mod</Value>\r\n'
                '    </Dependencies>\r\n'
                '</DocInfo>\r\n'
            ).encode("utf-8")
        elif rel == "DocumentHeader":
            content = patch_document_header(content)
        elif rel == "MapInfo":
            content = patch_map_info(content)
        elif rel == "t3CellFlags":
            b = bytearray(content)
            struct.pack_into("<I", b, 4, 101)
            content = bytes(b)
        elif rel == "t3Terrain.xml":
            content = patch_t3_terrain_xml(content.decode("utf-8")).encode("utf-8")
        elif rel in ("Objects", "Preload.xml"):
            txt = content.decode("utf-8").replace("MineralField750", "MineralField").replace("ShakurasTemple", "Shakuras")
            content = txt.encode("utf-8")
        elif rel == "MapScript.galaxy":
            txt = content.decode("utf-8")
            if 'GameSetLighting("Shakuras"' not in txt:
                txt = txt.replace("    MeleeInitResources();", '    GameSetLighting("Shakuras", 0.0);\r\n    MeleeInitResources();')
            content = txt.encode("utf-8")
        open(out_path, "wb").write(content)
    print(f"Converted {src_path} -> {dst_dir} ({len(names)} files)")

if __name__ == "__main__":
    for name in ["Simple64", "Simple96", "Simple128"]:
        src = f"extracted/game/Maps/Melee/{name}.SC2Map"
        dst = f"extracted/game/Maps/Melee/{name}_WoL.SC2Map"
        if os.path.isfile(src):
            convert_map(src, dst)
