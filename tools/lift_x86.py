#!/usr/bin/env python3
"""Static x86-32 -> C99 recompiler for MessiahD3D.exe."""
import argparse
import collections
import re
import os
import struct
import sys
import time
from pathlib import Path

USE_PURE = ("--pure" in sys.argv) or (os.environ.get("RECOMP_PURE_DECODER") == "1")
if not USE_PURE:
    try:
        import capstone
        from capstone import x86 as cx86
    except ImportError:
        USE_PURE = True

if USE_PURE:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import x86_decode as cx86
    capstone = None


# ---------------------------------------------------------------------------
# Register mapping
# ---------------------------------------------------------------------------
REG32 = {
    cx86.X86_REG_EAX: "cpu->eax",
    cx86.X86_REG_ECX: "cpu->ecx",
    cx86.X86_REG_EDX: "cpu->edx",
    cx86.X86_REG_EBX: "cpu->ebx",
    cx86.X86_REG_ESP: "cpu->esp",
    cx86.X86_REG_EBP: "cpu->ebp",
    cx86.X86_REG_ESI: "cpu->esi",
    cx86.X86_REG_EDI: "cpu->edi",
}
REG16 = {
    cx86.X86_REG_AX: "cpu->eax",
    cx86.X86_REG_CX: "cpu->ecx",
    cx86.X86_REG_DX: "cpu->edx",
    cx86.X86_REG_BX: "cpu->ebx",
    cx86.X86_REG_SP: "cpu->esp",
    cx86.X86_REG_BP: "cpu->ebp",
    cx86.X86_REG_SI: "cpu->esi",
    cx86.X86_REG_DI: "cpu->edi",
}
REG8_LO = {
    cx86.X86_REG_AL: "cpu->eax",
    cx86.X86_REG_CL: "cpu->ecx",
    cx86.X86_REG_DL: "cpu->edx",
    cx86.X86_REG_BL: "cpu->ebx",
}
REG8_HI = {
    cx86.X86_REG_AH: "cpu->eax",
    cx86.X86_REG_CH: "cpu->ecx",
    cx86.X86_REG_DH: "cpu->edx",
    cx86.X86_REG_BH: "cpu->ebx",
}
ST_REGS = {
    cx86.X86_REG_ST0: 0,
    cx86.X86_REG_ST1: 1,
    cx86.X86_REG_ST2: 2,
    cx86.X86_REG_ST3: 3,
    cx86.X86_REG_ST4: 4,
    cx86.X86_REG_ST5: 5,
    cx86.X86_REG_ST6: 6,
    cx86.X86_REG_ST7: 7,
}
XMM_REGS = {
    cx86.X86_REG_XMM0: 0, cx86.X86_REG_XMM1: 1, cx86.X86_REG_XMM2: 2, cx86.X86_REG_XMM3: 3,
    cx86.X86_REG_XMM4: 4, cx86.X86_REG_XMM5: 5, cx86.X86_REG_XMM6: 6, cx86.X86_REG_XMM7: 7,
}
MM_REGS = {
    cx86.X86_REG_MM0: 0, cx86.X86_REG_MM1: 1, cx86.X86_REG_MM2: 2, cx86.X86_REG_MM3: 3,
    cx86.X86_REG_MM4: 4, cx86.X86_REG_MM5: 5, cx86.X86_REG_MM6: 6, cx86.X86_REG_MM7: 7,
}

CC_MAP = {
    "o": "cc_o(cpu)", "no": "cc_no(cpu)",
    "b": "cc_b(cpu)", "c": "cc_b(cpu)", "nae": "cc_b(cpu)",
    "ae": "cc_ae(cpu)", "nb": "cc_ae(cpu)", "nc": "cc_ae(cpu)",
    "e": "cc_e(cpu)", "z": "cc_e(cpu)",
    "ne": "cc_ne(cpu)", "nz": "cc_ne(cpu)",
    "be": "cc_be(cpu)", "na": "cc_be(cpu)",
    "a": "cc_a(cpu)", "nbe": "cc_a(cpu)",
    "s": "cc_s(cpu)", "ns": "cc_ns(cpu)",
    "p": "cc_p(cpu)", "pe": "cc_p(cpu)",
    "np": "cc_np(cpu)", "po": "cc_np(cpu)",
    "l": "cc_l(cpu)", "nge": "cc_l(cpu)",
    "ge": "cc_ge(cpu)", "nl": "cc_ge(cpu)",
    "le": "cc_le(cpu)", "ng": "cc_le(cpu)",
    "g": "cc_g(cpu)", "nle": "cc_g(cpu)",
}


def load_pe(exe_path: Path, override_base=None):
    raw = exe_path.read_bytes()
    pe_off = struct.unpack_from("<I", raw, 0x3C)[0]
    if raw[pe_off : pe_off + 4] != b"PE\x00\x00":
        raise ValueError("Not a PE32 file")
    num_sec = struct.unpack_from("<H", raw, pe_off + 6)[0]
    opt_sz = struct.unpack_from("<H", raw, pe_off + 20)[0]
    opt_off = pe_off + 24
    entry_rva = struct.unpack_from("<I", raw, opt_off + 16)[0]
    orig_base = struct.unpack_from("<I", raw, opt_off + 28)[0]
    base = override_base if override_base is not None else orig_base
    size = struct.unpack_from("<I", raw, opt_off + 56)[0]
    exp_rva, exp_sz = struct.unpack_from("<II", raw, opt_off + 96)
    imp_rva = struct.unpack_from("<I", raw, opt_off + 104)[0]
    reloc_rva, reloc_sz = struct.unpack_from("<II", raw, opt_off + 96 + 40)
    entry = base + entry_rva
    image = bytearray(size)
    code_ranges = []
    sections = []
    sec_off = opt_off + opt_sz
    for i in range(num_sec):
        so = sec_off + i * 40
        name = raw[so : so + 8].rstrip(b"\x00").decode("ascii", "replace")
        vsize, va, rsz, rptr = struct.unpack_from("<IIII", raw, so + 8)
        chars = struct.unpack_from("<I", raw, so + 36)[0]
        data = raw[rptr : rptr + rsz]
        if va + len(data) <= len(image):
            image[va : va + len(data)] = data
        is_code = bool(chars & 0x20000000) or name in (".text", ".m_data")
        sections.append((name, base + va, len(data), is_code))
        if is_code:
            code_ranges.append((base + va, base + va + len(data)))

    # Apply base relocations if relocated
    reloc_targets = []
    if base != orig_base and reloc_rva and reloc_sz:
        delta = (base - orig_base) & 0xFFFFFFFF
        pos = reloc_rva
        end = reloc_rva + reloc_sz
        reloc_cnt = 0
        while pos + 8 <= end and pos + 8 <= len(image):
            page_rva, blk_sz = struct.unpack_from("<II", image, pos)
            if blk_sz < 8:
                break
            n_entries = (blk_sz - 8) // 2
            for j in range(n_entries):
                ent = struct.unpack_from("<H", image, pos + 8 + j * 2)[0]
                rtype = ent >> 12
                roff = ent & 0x0FFF
                if rtype == 3:  # IMAGE_REL_BASED_HIGHLOW
                    p = page_rva + roff
                    if p + 4 <= len(image):
                        old_v = struct.unpack_from("<I", image, p)[0]
                        new_v = (old_v + delta) & 0xFFFFFFFF
                        struct.pack_into("<I", image, p, new_v)
                        if in_ranges(new_v, code_ranges):
                            reloc_targets.append(new_v)
                        reloc_cnt += 1
            pos += blk_sz
        print(f"[lift] Relocated {exe_path.name}: 0x{orig_base:08x} -> 0x{base:08x} ({reloc_cnt} fixups, {len(reloc_targets)} code targets)")

    def read_cstr(rva):
        end = image.find(b"\x00", rva)
        return bytes(image[rva:end]).decode("ascii", "replace") if end > rva else ""

    iat = {}
    if imp_rva:
        desc = imp_rva
        while desc + 20 <= len(image):
            ilt_rva, _, _, name_rva, iat_rva = struct.unpack_from("<IIIII", image, desc)
            if ilt_rva == 0 and name_rva == 0 and iat_rva == 0:
                break
            dll = read_cstr(name_rva)
            thunk_rva = ilt_rva if ilt_rva else iat_rva
            cur_iat = iat_rva
            while thunk_rva + 4 <= len(image):
                val = struct.unpack_from("<I", image, thunk_rva)[0]
                if val == 0:
                    break
                if val & 0x80000000:
                    nm = f"ord#{val & 0xFFFF}"
                else:
                    nm = read_cstr(val + 2)
                iat[base + cur_iat] = f"{dll}!{nm}"
                thunk_rva += 4
                cur_iat += 4
            desc += 20

    exports = []
    if exp_rva and exp_rva + 40 <= len(image):
        _, _, _, _, ord_base, n_funcs, n_names, funcs_rva, _, _ = struct.unpack_from("<IIIIIIIIII", image, exp_rva)
        for i in range(n_funcs):
            if funcs_rva + i * 4 + 4 <= len(image):
                frva = struct.unpack_from("<I", image, funcs_rva + i * 4)[0]
                if frva and not (exp_rva <= frva < exp_rva + exp_sz):
                    fva = base + frva
                    if in_ranges(fva, code_ranges):
                        exports.append(fva)

    # Seed relocated code targets for hand-written assembly DLLs (e.g. smackw32.dll _UNSTEXT)
    if exe_path.name.lower() == "smackw32.dll":
        exports.extend(reloc_targets)

    return {
        "name": exe_path.name,
        "base": base,
        "size": size,
        "entry": entry,
        "image": bytes(image),
        "code_ranges": code_ranges,
        "sections": sections,
        "iat": iat,
        "exports": exports,
    }


def in_ranges(addr: int, ranges) -> bool:
    for lo, hi in ranges:
        if lo <= addr < hi:
            return True
    return False


def rd_u32(image: bytes, base: int, addr: int):
    off = addr - base
    if 0 <= off <= len(image) - 4:
        return struct.unpack_from("<I", image, off)[0]
    return None


# ---------------------------------------------------------------------------
# Operand C-expression helpers
# ---------------------------------------------------------------------------
def mem_addr_expr(op) -> str:
    m = op.mem
    parts = []
    if m.base != 0:
        parts.append(REG32[m.base])
    if m.index != 0:
        idx = REG32[m.index]
        parts.append(f"({idx} * {m.scale}u)" if m.scale != 1 else idx)
    if m.disp != 0 or not parts:
        parts.append(f"0x{m.disp & 0xFFFFFFFF:08x}u")
    return "(" + " + ".join(parts) + ")"


def mem_addr_fast(op) -> str:
    """Fast 64-bit addressing expression for direct guest memory loads/stores.
    For [base + small_signed_disp] (|disp| <= 64 KiB, well inside the unmapped
    Windows NULL guard page), ((uintptr_t)base + (intptr_t)sdisp) cannot wrap
    around 32-bit zero/4GiB for any valid guest pointer, letting Clang fold the
    displacement directly into x86-64 disp(%r14,%reg) addressing modes."""
    m = op.mem
    if m.base != 0 and m.index == 0 and m.disp != 0:
        sdisp = ((m.disp + 0x80000000) & 0xFFFFFFFF) - 0x80000000
        if -0x10000 <= sdisp <= 0x10000:
            if sdisp > 0:
                return f"((uintptr_t){REG32[m.base]} + (intptr_t){sdisp})"
            return f"((uintptr_t){REG32[m.base]} - (intptr_t){-sdisp})"
    return mem_addr_expr(op)


def is_fs_mem(op) -> bool:
    return op.type == cx86.X86_OP_MEM and op.mem.segment == cx86.X86_REG_FS


SEG_REGS = {
    cx86.X86_REG_CS, cx86.X86_REG_DS, cx86.X86_REG_ES,
    cx86.X86_REG_FS, cx86.X86_REG_GS, cx86.X86_REG_SS,
}

def read_op(op, size_override=None) -> str:
    sz = size_override or op.size
    if op.type == cx86.X86_OP_REG:
        r = op.reg
        if r in REG32:
            return REG32[r]
        if r in REG16:
            return f"r16({REG16[r]})"
        if r in REG8_LO:
            return f"r8_lo({REG8_LO[r]})"
        if r in REG8_HI:
            return f"r8_hi({REG8_HI[r]})"
        if r in SEG_REGS:
            return "0u"
        raise ValueError(f"Unsupported reg read: {r}")
    if op.type == cx86.X86_OP_IMM:
        mask = {1: 0xFF, 2: 0xFFFF, 4: 0xFFFFFFFF}.get(sz, 0xFFFFFFFF)
        return f"0x{op.imm & mask:x}u"
    if op.type == cx86.X86_OP_MEM:
        if is_fs_mem(op):
            disp = op.mem.disp & 0xFFFFFFFF
            if disp == 0:
                return "cpu->fs0"
            if disp == 0x18:
                return "cpu->fs_teb"
            if disp == 0x2c and sz == 4 and not op.mem.base and not op.mem.index:
                return "mem_r32(cpu, cpu->fs_teb + 0x2cu)"
            return "0u"
        ea = mem_addr_fast(op)
        if sz == 1:
            return f"mem_r8(cpu, {ea})"
        if sz == 2:
            return f"mem_r16(cpu, {ea})"
        if sz == 4:
            return f"mem_r32(cpu, {ea})"
        raise ValueError(f"Unsupported mem read size {sz}")
    raise ValueError(f"Unsupported op type {op.type}")


def write_op(op, val_expr: str, size_override=None) -> str:
    sz = size_override or op.size
    if op.type == cx86.X86_OP_REG:
        r = op.reg
        if r in REG32:
            return f"{REG32[r]} = (uint32_t)({val_expr});"
        if r in REG16:
            return f"w16(&{REG16[r]}, (uint16_t)({val_expr}));"
        if r in REG8_LO:
            return f"w8_lo(&{REG8_LO[r]}, (uint8_t)({val_expr}));"
        if r in REG8_HI:
            return f"w8_hi(&{REG8_HI[r]}, (uint8_t)({val_expr}));"
        if r in SEG_REGS:
            return f"(void)({val_expr});"
        raise ValueError(f"Unsupported reg write: {r}")
    if op.type == cx86.X86_OP_MEM:
        if is_fs_mem(op):
            disp = op.mem.disp & 0xFFFFFFFF
            if disp == 0:
                return f"cpu->fs0 = (uint32_t)({val_expr});"
            return f"(void)({val_expr});"
        ea = mem_addr_fast(op)
        if sz == 1:
            return f"mem_w8(cpu, {ea}, (uint8_t)({val_expr}));"
        if sz == 2:
            return f"mem_w16(cpu, {ea}, (uint16_t)({val_expr}));"
        if sz == 4:
            return f"mem_w32(cpu, {ea}, (uint32_t)({val_expr}));"
        raise ValueError(f"Unsupported mem write size {sz}")
    raise ValueError(f"Unsupported op write type {op.type}")


def rmw_op(op, fn_builder, size_override=None) -> str:
    """Read-modify-write an operand safely (evaluating memory EA only once)."""
    sz = size_override or op.size
    if op.type == cx86.X86_OP_MEM and not is_fs_mem(op):
        ea = mem_addr_expr(op)
        rfn = {1: "mem_r8", 2: "mem_r16", 4: "mem_r32"}[sz]
        wfn = {1: "mem_w8", 2: "mem_w16", 4: "mem_w32"}[sz]
        ty = {1: "uint8_t", 2: "uint16_t", 4: "uint32_t"}[sz]
        expr = fn_builder(f"{rfn}(cpu, _ea)")
        return f"{{ uint32_t _ea = {ea}; {ty} _v = ({ty})({expr}); {wfn}(cpu, _ea, _v); }}"
    cur = read_op(op, sz)
    return write_op(op, fn_builder(cur), sz)


# ---------------------------------------------------------------------------
# Instruction lifter
# ---------------------------------------------------------------------------
_RE_XMM_REF = re.compile(r'cpu->xmm\[(\d+)\]')
_RE_XMM_FULL_WR = re.compile(r'^\s*cpu->xmm\[(\d+)\]\s*=\s*([^;]+);$')
_RE_XMM_ANY_WR = re.compile(r'cpu->xmm\[(\d+)\](?:\.[a-z0-9_]+\[\d+\])?\s*=(?!=)')
_RE_DIRECT_CALL = re.compile(r'\b(?:inl_)?fn_([0-9a-f]{8})\(cpu,\s*_mem\);')
_RE_LABEL_DEF = re.compile(r'^L_([0-9a-f]{8}):;$')
_RE_GOTO_REF = re.compile(r'\bgoto L_([0-9a-f]{8});')
_XMM_BARRIER_TOKS = ("goto ", "return;", "switch (", "fn_", "recomp_", "__asm__")

def localize_xmm_blocks(lines, xmm_using_funcs=None):
    """Promote cpu->xmm[0..7] to local RecompXmm _rx0.._rx7 inside straight-line
    basic-block segments so Clang keeps them in hardware %xmm registers and
    eliminates 128-bit/32-bit Jaguar store-forwarding stalls.
    Also elides provably dead writebacks to cpu->xmm[k] before direct calls to
    non-XMM callees."""
    if len(lines) < 4:
        return lines
    has_xmm = False
    for ln in lines:
        if "cpu->xmm[" in ln:
            has_xmm = True
            break
    if not has_xmm:
        return lines

    body = lines[1:-1]
    out = [lines[0]]
    n = len(body)
    i = 0
    brace_depth = 0

    def is_safe(ln):
        if ln.startswith("L_"):
            return False
        if ln.count("{") != ln.count("}"):
            return False
        for tok in _XMM_BARRIER_TOKS:
            if tok in ln:
                return False
        return True

    def can_elide_wb(k, end_idx):
        if xmm_using_funcs is None or end_idx >= n:
            return False
        bar = body[end_idx]
        if "recomp_" in bar or "goto " in bar or "return;" in bar or "switch (" in bar:
            return False
        mc = _RE_DIRECT_CALL.search(bar)
        if not mc:
            return False
        callee = int(mc.group(1), 16)
        if callee in xmm_using_funcs:
            return False
        # Check if body[end_idx + 1:] immediately full-writes cpu->xmm[k] before any read/barrier,
        # OR never mentions cpu->xmm[k] and never branches backward to a label at/before end_idx.
        tok = f"cpu->xmm[{k}]"
        # Fast check 1: immediate overwrite in next straight-line block
        for j in range(end_idx + 1, n):
            ln2 = body[j]
            if not is_safe(ln2):
                break
            if tok in ln2:
                mw = _RE_XMM_FULL_WR.match(ln2)
                if mw and int(mw.group(1)) == k and tok not in mw.group(2):
                    return True
                return False
        # Fast check 2: never mentioned in rest of function and no backward goto past end_idx
        for j in range(end_idx + 1, n):
            if tok in body[j]:
                return False
        prior_labels = set()
        for j in range(0, end_idx + 1):
            ml = _RE_LABEL_DEF.match(body[j])
            if ml:
                prior_labels.add(ml.group(1))
        if prior_labels:
            for j in range(end_idx + 1, n):
                if "goto L_" in body[j]:
                    for gl in _RE_GOTO_REF.findall(body[j]):
                        if gl in prior_labels:
                            return False
        return True

    while i < n:
        ln = body[i]
        delta = ln.count("{") - ln.count("}")
        if brace_depth != 0 or not is_safe(ln):
            brace_depth += delta
            out.append(ln)
            i += 1
            continue
        start = i
        while i < n and is_safe(body[i]):
            i += 1
        end = i
        # Trim to [first_xmm .. last_xmm] within [start, end)
        first_x = -1
        last_x = -1
        xmm_refs = 0
        for idx in range(start, end):
            c = body[idx].count("cpu->xmm[")
            if c:
                xmm_refs += c
                if first_x < 0:
                    first_x = idx
                last_x = idx
        if xmm_refs < 2:
            out.extend(body[start:end])
            continue
        out.extend(body[start:first_x])
        seg = body[first_x:last_x + 1]
        used = set()
        def_written = set()
        needs_load = set()
        modified = set()
        for sln in seg:
            if "cpu->xmm[" not in sln:
                continue
            mw = _RE_XMM_FULL_WR.match(sln)
            if mw:
                k = int(mw.group(1))
                used.add(k)
                for r in _RE_XMM_REF.findall(mw.group(2)):
                    rk = int(r)
                    used.add(rk)
                    if rk not in def_written:
                        needs_load.add(rk)
                def_written.add(k)
                modified.add(k)
            else:
                for r in _RE_XMM_REF.findall(sln):
                    rk = int(r)
                    used.add(rk)
                    if rk not in def_written:
                        needs_load.add(rk)
                for mw2 in _RE_XMM_ANY_WR.finditer(sln):
                    modified.add(int(mw2.group(1)))
        out.append("    {")
        for k in sorted(used):
            if k in needs_load:
                out.append(f"    RecompXmm _rx{k} = cpu->xmm[{k}];")
            else:
                out.append(f"    RecompXmm _rx{k};")
        for sln in seg:
            if "cpu->xmm[" in sln:
                out.append(_RE_XMM_REF.sub(r'_rx\1', sln))
            else:
                out.append(sln)
        for k in sorted(modified):
            if not can_elide_wb(k, end):
                out.append(f"    cpu->xmm[{k}] = _rx{k};")
        out.append("    }")
        out.extend(body[last_x + 1:end])

    out.append(lines[-1])
    return out


# Guest function addresses intercepted by runtime/recomp_runtime.c (must stay via recomp_call)

# Global function pointers whose target is a known pure-math routine (devirtualized to direct inl_fn_ call)
DEVIRT_MEM_CALLS = {
    0x015702E8: 0x009CE7F0,  # g_pfnMat4Mul -> SSE2 Mat4::Mul (77 call sites across engine)
}

# Verified native C / SSE2 implementations of SC2's hottest 3D math functions.
# Each entry maps guest VA -> body of `void fn_<va>(RecompCpu *restrict cpu, uint8_t *restrict _mem)`.
_NATIVE_MAT4_MUL_BODY = """{
    uint32_t _b_va = mem_r32(cpu, (uintptr_t)cpu->esp + 4);
    const uint8_t *_ap = _mem + (uintptr_t)cpu->edx;
    const uint8_t *_bp = _mem + (uintptr_t)_b_va;
    uint8_t *_op = _mem + (uintptr_t)cpu->ecx;
#ifdef __SSE2__
    __m128 _b0 = _mm_loadu_ps((const float *)(_bp + 0));
    __m128 _b1 = _mm_loadu_ps((const float *)(_bp + 16));
    __m128 _b2 = _mm_loadu_ps((const float *)(_bp + 32));
    __m128 _b3 = _mm_loadu_ps((const float *)(_bp + 48));
    __m128 _r0, _r1, _r2, _r3;
    {
        float _a0, _a1, _a2, _a3;
        memcpy(&_a0, _ap + 0, 4); memcpy(&_a1, _ap + 4, 4); memcpy(&_a2, _ap + 8, 4); memcpy(&_a3, _ap + 12, 4);
        _r0 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(_a0), _b0), _mm_mul_ps(_mm_set1_ps(_a1), _b1)),
                         _mm_add_ps(_mm_mul_ps(_mm_set1_ps(_a2), _b2), _mm_mul_ps(_mm_set1_ps(_a3), _b3)));
        memcpy(&_a0, _ap + 16, 4); memcpy(&_a1, _ap + 20, 4); memcpy(&_a2, _ap + 24, 4); memcpy(&_a3, _ap + 28, 4);
        _r1 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(_a0), _b0), _mm_mul_ps(_mm_set1_ps(_a1), _b1)),
                         _mm_add_ps(_mm_mul_ps(_mm_set1_ps(_a2), _b2), _mm_mul_ps(_mm_set1_ps(_a3), _b3)));
        memcpy(&_a0, _ap + 32, 4); memcpy(&_a1, _ap + 36, 4); memcpy(&_a2, _ap + 40, 4); memcpy(&_a3, _ap + 44, 4);
        _r2 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(_a0), _b0), _mm_mul_ps(_mm_set1_ps(_a1), _b1)),
                         _mm_add_ps(_mm_mul_ps(_mm_set1_ps(_a2), _b2), _mm_mul_ps(_mm_set1_ps(_a3), _b3)));
        memcpy(&_a0, _ap + 48, 4); memcpy(&_a1, _ap + 52, 4); memcpy(&_a2, _ap + 56, 4); memcpy(&_a3, _ap + 60, 4);
        _r3 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(_a0), _b0), _mm_mul_ps(_mm_set1_ps(_a1), _b1)),
                         _mm_add_ps(_mm_mul_ps(_mm_set1_ps(_a2), _b2), _mm_mul_ps(_mm_set1_ps(_a3), _b3)));
    }
    _mm_storeu_ps((float *)(_op + 0), _r0);
    _mm_storeu_ps((float *)(_op + 16), _r1);
    _mm_storeu_ps((float *)(_op + 32), _r2);
    _mm_storeu_ps((float *)(_op + 48), _r3);
#else
    float _a[16], _b[16], _o[16];
    memcpy(_a, _ap, 64); memcpy(_b, _bp, 64);
    for (int _i = 0; _i < 4; _i++) {
        float _x = _a[_i*4+0], _y = _a[_i*4+1], _z = _a[_i*4+2], _w = _a[_i*4+3];
        for (int _j = 0; _j < 4; _j++)
            _o[_i*4+_j] = _x*_b[_j] + _y*_b[4+_j] + _z*_b[8+_j] + _w*_b[12+_j];
    }
    memcpy(_op, _o, 64);
#endif
    cpu->eax = _b_va;
    cpu->esp += 8u;
}"""

NATIVE_MATH_OVERRIDES = {
    0x009CE7F0: _NATIVE_MAT4_MUL_BODY,  # Mat4::Mul (SSE)
    0x009CE7D0: _NATIVE_MAT4_MUL_BODY,  # Mat4::Mul (x87 fallback)
    0x009C9A10: _NATIVE_MAT4_MUL_BODY,  # Mat4::Mul (lazy-init thunk)
    0x009923C0: """{
    uint32_t _va = cpu->ecx;
    float _x = mem_rf32(cpu, _va), _y = mem_rf32(cpu, (uintptr_t)_va + 4), _z = mem_rf32(cpu, (uintptr_t)_va + 8);
    float _inv = 1.0f / sqrtf(_x*_x + _y*_y + _z*_z);
    mem_wf32(cpu, _va, _x * _inv);
    mem_wf32(cpu, (uintptr_t)_va + 4, _y * _inv);
    mem_wf32(cpu, (uintptr_t)_va + 8, _z * _inv);
    cpu->esp += 4u;
}""",  # Vec3::Normalize (146 call sites, 15x in Model::Draw)
    0x009C1430: """{
    uint32_t _out = cpu->ecx, _a = cpu->edx, _b = mem_r32(cpu, (uintptr_t)cpu->esp + 4);
    float _ax = mem_rf32(cpu, _a), _ay = mem_rf32(cpu, (uintptr_t)_a + 4), _az = mem_rf32(cpu, (uintptr_t)_a + 8);
    float _bx = mem_rf32(cpu, _b), _by = mem_rf32(cpu, (uintptr_t)_b + 4), _bz = mem_rf32(cpu, (uintptr_t)_b + 8);
    mem_wf32(cpu, _out, _ay*_bz - _az*_by);
    mem_wf32(cpu, (uintptr_t)_out + 4, _az*_bx - _ax*_bz);
    mem_wf32(cpu, (uintptr_t)_out + 8, _ax*_by - _ay*_bx);
    cpu->eax = _out;
    cpu->ecx = _b;
    cpu->esp += 8u;
}""",  # Vec3::Cross (127 call sites, 8x in Model::Draw)
    0x009C1D80: """{
    uint32_t _out = cpu->ecx, _v = cpu->edx, _m = mem_r32(cpu, (uintptr_t)cpu->esp + 4);
    float _vx = mem_rf32(cpu, _v), _vy = mem_rf32(cpu, (uintptr_t)_v + 4), _vz = mem_rf32(cpu, (uintptr_t)_v + 8);
    float _ox = _vx*mem_rf32(cpu, _m) + _vy*mem_rf32(cpu, (uintptr_t)_m + 16) + _vz*mem_rf32(cpu, (uintptr_t)_m + 32) + mem_rf32(cpu, (uintptr_t)_m + 48);
    float _oy = _vx*mem_rf32(cpu, (uintptr_t)_m + 4) + _vy*mem_rf32(cpu, (uintptr_t)_m + 20) + _vz*mem_rf32(cpu, (uintptr_t)_m + 36) + mem_rf32(cpu, (uintptr_t)_m + 52);
    float _oz = _vx*mem_rf32(cpu, (uintptr_t)_m + 8) + _vy*mem_rf32(cpu, (uintptr_t)_m + 24) + _vz*mem_rf32(cpu, (uintptr_t)_m + 40) + mem_rf32(cpu, (uintptr_t)_m + 56);
    mem_wf32(cpu, _out, _ox);
    mem_wf32(cpu, (uintptr_t)_out + 4, _oy);
    mem_wf32(cpu, (uintptr_t)_out + 8, _oz);
    cpu->eax = _out;
    cpu->edx = _m;
    cpu->esp += 8u;
}""",  # Vec3::TransformPoint (69 call sites)
    0x009C13C0: """{
    uint32_t _va = cpu->ecx;
    float _x = mem_rf32(cpu, _va), _y = mem_rf32(cpu, (uintptr_t)_va + 4), _z = mem_rf32(cpu, (uintptr_t)_va + 8);
    fpu_push(cpu, (double)sqrtf(_x*_x + _y*_y + _z*_z));
    cpu->esp += 4u;
}""",  # Vec3::Length (32 call sites)
    0x009C1400: """{
    uint32_t _a = cpu->ecx, _b = cpu->edx;
    float _d = mem_rf32(cpu, _a)*mem_rf32(cpu, _b)
             + mem_rf32(cpu, (uintptr_t)_a + 4)*mem_rf32(cpu, (uintptr_t)_b + 4)
             + mem_rf32(cpu, (uintptr_t)_a + 8)*mem_rf32(cpu, (uintptr_t)_b + 8);
    fpu_push(cpu, (double)_d);
    cpu->esp += 4u;
}""",  # Vec3::Dot
    0x009C14B0: """{
    uint32_t _out = cpu->ecx, _a = cpu->edx, _b = mem_r32(cpu, (uintptr_t)cpu->esp + 4);
    float _ax = mem_rf32(cpu, _a), _ay = mem_rf32(cpu, (uintptr_t)_a + 4), _az = mem_rf32(cpu, (uintptr_t)_a + 8), _aw = mem_rf32(cpu, (uintptr_t)_a + 12);
    float _bx = mem_rf32(cpu, _b), _by = mem_rf32(cpu, (uintptr_t)_b + 4), _bz = mem_rf32(cpu, (uintptr_t)_b + 8), _bw = mem_rf32(cpu, (uintptr_t)_b + 12);
    mem_wf32(cpu, _out, _aw*_bx + _ax*_bw + _ay*_bz - _az*_by);
    mem_wf32(cpu, (uintptr_t)_out + 4, _aw*_by + _ay*_bw + _az*_bx - _ax*_bz);
    mem_wf32(cpu, (uintptr_t)_out + 8, _aw*_bz + _az*_bw + _ax*_by - _ay*_bx);
    mem_wf32(cpu, (uintptr_t)_out + 12, _aw*_bw - _ax*_bx - _ay*_by - _az*_bz);
    cpu->eax = _out;
    cpu->ecx = _b;
    cpu->esp += 8u;
}""",  # Quat::Mul (14 call sites in render/sim, 3x in Model::Draw)
    0x009C1970: """{
    uint32_t _out = cpu->ecx, _a = cpu->edx;
    float _t = mem_rf32(cpu, (uintptr_t)cpu->esp + 4);
    uint32_t _b = mem_r32(cpu, (uintptr_t)cpu->esp + 8);
    float _ax = mem_rf32(cpu, _a), _ay = mem_rf32(cpu, (uintptr_t)_a + 4), _az = mem_rf32(cpu, (uintptr_t)_a + 8), _aw = mem_rf32(cpu, (uintptr_t)_a + 12);
    float _bx = mem_rf32(cpu, _b), _by = mem_rf32(cpu, (uintptr_t)_b + 4), _bz = mem_rf32(cpu, (uintptr_t)_b + 8), _bw = mem_rf32(cpu, (uintptr_t)_b + 12);
    float _dot = _ax*_bx + _ay*_by + _az*_bz + _aw*_bw;
    float _s = (_dot < 0.0f) ? -1.0f : 1.0f;
    float _x = _ax + (_bx*_s - _ax)*_t;
    float _y = _ay + (_by*_s - _ay)*_t;
    float _z = _az + (_bz*_s - _az)*_t;
    float _w = _aw + (_bw*_s - _aw)*_t;
    float _inv = 1.0f / sqrtf(_x*_x + _y*_y + _z*_z + _w*_w);
    mem_wf32(cpu, _out, _x * _inv);
    mem_wf32(cpu, (uintptr_t)_out + 4, _y * _inv);
    mem_wf32(cpu, (uintptr_t)_out + 8, _z * _inv);
    mem_wf32(cpu, (uintptr_t)_out + 12, _w * _inv);
    cpu->eax = _out;
    cpu->ecx = _b;
    cpu->esp += 12u;
}""",  # Quat::Nlerp (16 call sites)
    0x009C4CE0: """{
    uint32_t _va = cpu->ecx;
    float _x = mem_rf32(cpu, _va), _y = mem_rf32(cpu, (uintptr_t)_va + 4), _z = mem_rf32(cpu, (uintptr_t)_va + 8), _w = mem_rf32(cpu, (uintptr_t)_va + 12);
    float _inv = 1.0f / sqrtf(_x*_x + _y*_y + _z*_z + _w*_w);
    mem_wf32(cpu, _va, _x * _inv);
    mem_wf32(cpu, (uintptr_t)_va + 4, _y * _inv);
    mem_wf32(cpu, (uintptr_t)_va + 8, _z * _inv);
    mem_wf32(cpu, (uintptr_t)_va + 12, _w * _inv);
    cpu->esp += 4u;
}""",  # Vec4::Normalize
    0x009C1E00: """{
    uint32_t _va = cpu->ecx;
    float _x = mem_rf32(cpu, _va), _y = mem_rf32(cpu, (uintptr_t)_va + 4), _z = mem_rf32(cpu, (uintptr_t)_va + 8), _w = mem_rf32(cpu, (uintptr_t)_va + 12);
    float _inv = 1.0f / sqrtf(_x*_x + _y*_y + _z*_z);
    mem_wf32(cpu, _va, _x * _inv);
    mem_wf32(cpu, (uintptr_t)_va + 4, _y * _inv);
    mem_wf32(cpu, (uintptr_t)_va + 8, _z * _inv);
    mem_wf32(cpu, (uintptr_t)_va + 12, _w * _inv);
    cpu->esp += 4u;
}""",  # Plane::Normalize
    0x009C1E80: """{
    uint32_t _va = cpu->ecx;
    float _x = mem_rf32(cpu, _va), _y = mem_rf32(cpu, (uintptr_t)_va + 4), _z = mem_rf32(cpu, (uintptr_t)_va + 8);
    float _len2 = _x*_x + _y*_y + _z*_z;
    if (_len2 == 0.0f) {
        fpu_push(cpu, 0.0);
    } else {
        float _len = sqrtf(_len2);
        float _inv = 1.0f / _len;
        mem_wf32(cpu, _va, _x * _inv);
        mem_wf32(cpu, (uintptr_t)_va + 4, _y * _inv);
        mem_wf32(cpu, (uintptr_t)_va + 8, _z * _inv);
        fpu_push(cpu, (double)_len);
    }
    cpu->esp += 4u;
}""",  # Vec3::NormalizeReturnLen
    0x009C4E10: """{
    uint32_t _out = cpu->ecx;
    uint32_t _p0 = mem_r32(cpu, (uintptr_t)cpu->esp + 4);
    uint32_t _p1 = mem_r32(cpu, (uintptr_t)cpu->esp + 8);
    uint32_t _p2 = mem_r32(cpu, (uintptr_t)cpu->esp + 12);
    float _x0 = mem_rf32(cpu, _p0), _y0 = mem_rf32(cpu, (uintptr_t)_p0 + 4), _z0 = mem_rf32(cpu, (uintptr_t)_p0 + 8);
    float _ax = mem_rf32(cpu, _p1) - _x0, _ay = mem_rf32(cpu, (uintptr_t)_p1 + 4) - _y0, _az = mem_rf32(cpu, (uintptr_t)_p1 + 8) - _z0;
    float _bx = mem_rf32(cpu, _p2) - _x0, _by = mem_rf32(cpu, (uintptr_t)_p2 + 4) - _y0, _bz = mem_rf32(cpu, (uintptr_t)_p2 + 8) - _z0;
    float _nx = _ay*_bz - _az*_by, _ny = _az*_bx - _ax*_bz, _nz = _ax*_by - _ay*_bx;
    float _inv = 1.0f / sqrtf(_nx*_nx + _ny*_ny + _nz*_nz);
    _nx *= _inv; _ny *= _inv; _nz *= _inv;
    mem_wf32(cpu, _out, _nx);
    mem_wf32(cpu, (uintptr_t)_out + 4, _ny);
    mem_wf32(cpu, (uintptr_t)_out + 8, _nz);
    mem_wf32(cpu, (uintptr_t)_out + 12, -(_nx*_x0 + _ny*_y0 + _nz*_z0));
    cpu->esp += 16u;
}""",  # Plane::From3Points
    0x00C3D670: """{
    uint32_t _q = cpu->ecx, _m = cpu->edx;
    float _x = mem_rf32(cpu, _q), _y = mem_rf32(cpu, (uintptr_t)_q + 4), _z = mem_rf32(cpu, (uintptr_t)_q + 8), _w = mem_rf32(cpu, (uintptr_t)_q + 12);
    float _x2 = _x + _x, _y2 = _y + _y, _z2 = _z + _z;
    float _xx = _x*_x2, _xy = _x*_y2, _xz = _x*_z2;
    float _yy = _y*_y2, _yz = _y*_z2, _zz = _z*_z2;
    float _wx = _w*_x2, _wy = _w*_y2, _wz = _w*_z2;
    mem_wf32(cpu, (uintptr_t)_m +  0, 1.0f - (_yy + _zz));
    mem_wf32(cpu, (uintptr_t)_m +  4, _xy + _wz);
    mem_wf32(cpu, (uintptr_t)_m +  8, _xz - _wy);
    mem_wf32(cpu, (uintptr_t)_m + 16, _xy - _wz);
    mem_wf32(cpu, (uintptr_t)_m + 20, 1.0f - (_xx + _zz));
    mem_wf32(cpu, (uintptr_t)_m + 24, _yz + _wx);
    mem_wf32(cpu, (uintptr_t)_m + 32, _xz + _wy);
    mem_wf32(cpu, (uintptr_t)_m + 36, _yz - _wx);
    mem_wf32(cpu, (uintptr_t)_m + 40, 1.0f - (_xx + _yy));
    cpu->esp += 4u;
}""",  # Quat::ToMat4Upper3x3
    0x00C3DAC0: """{
    uint32_t _m = cpu->ecx;
    uint32_t _pos = mem_r32(cpu, (uintptr_t)cpu->esp + 4);
    uint32_t _q   = mem_r32(cpu, (uintptr_t)cpu->esp + 8);
    uint32_t _sc  = mem_r32(cpu, (uintptr_t)cpu->esp + 12);
    float _x = mem_rf32(cpu, _q), _y = mem_rf32(cpu, (uintptr_t)_q + 4), _z = mem_rf32(cpu, (uintptr_t)_q + 8), _w = mem_rf32(cpu, (uintptr_t)_q + 12);
    float _sx = mem_rf32(cpu, _sc), _sy = mem_rf32(cpu, (uintptr_t)_sc + 4), _sz = mem_rf32(cpu, (uintptr_t)_sc + 8);
    float _px = mem_rf32(cpu, _pos), _py = mem_rf32(cpu, (uintptr_t)_pos + 4), _pz = mem_rf32(cpu, (uintptr_t)_pos + 8);
    float _x2 = _x + _x, _y2 = _y + _y, _z2 = _z + _z;
    float _xx = _x*_x2, _xy = _x*_y2, _xz = _x*_z2;
    float _yy = _y*_y2, _yz = _y*_z2, _zz = _z*_z2;
    float _wx = _w*_x2, _wy = _w*_y2, _wz = _w*_z2;
    mem_wf32(cpu, (uintptr_t)_m +  0, (1.0f - (_yy + _zz)) * _sx);
    mem_wf32(cpu, (uintptr_t)_m +  4, (_xy + _wz) * _sx);
    mem_wf32(cpu, (uintptr_t)_m +  8, (_xz - _wy) * _sx);
    mem_wf32(cpu, (uintptr_t)_m + 12, 0.0f);
    mem_wf32(cpu, (uintptr_t)_m + 16, (_xy - _wz) * _sy);
    mem_wf32(cpu, (uintptr_t)_m + 20, (1.0f - (_xx + _zz)) * _sy);
    mem_wf32(cpu, (uintptr_t)_m + 24, (_yz + _wx) * _sy);
    mem_wf32(cpu, (uintptr_t)_m + 28, 0.0f);
    mem_wf32(cpu, (uintptr_t)_m + 32, (_xz + _wy) * _sz);
    mem_wf32(cpu, (uintptr_t)_m + 36, (_yz - _wx) * _sz);
    mem_wf32(cpu, (uintptr_t)_m + 40, (1.0f - (_xx + _yy)) * _sz);
    mem_wf32(cpu, (uintptr_t)_m + 44, 0.0f);
    mem_wf32(cpu, (uintptr_t)_m + 48, _px);
    mem_wf32(cpu, (uintptr_t)_m + 52, _py);
    mem_wf32(cpu, (uintptr_t)_m + 56, _pz);
    mem_wf32(cpu, (uintptr_t)_m + 60, 1.0f);
    cpu->eax = _sc;
    cpu->ecx = _q;
    cpu->edx = _m;
    cpu->esp += 16u;
}""",  # Mat4::FromTRS (called on every dirty scene node / bone)
    0x009F96A0: """{
    uint32_t _out = cpu->ecx, _a = cpu->edx;
    float _s = mem_rf32(cpu, (uintptr_t)cpu->esp + 4);
#ifdef __SSE2__
    const uint8_t *_ap = _mem + (uintptr_t)_a;
    uint8_t *_op = _mem + (uintptr_t)_out;
    __m128 _vs = _mm_set1_ps(_s);
    _mm_storeu_ps((float *)(_op +  0), _mm_mul_ps(_mm_loadu_ps((const float *)(_ap +  0)), _vs));
    _mm_storeu_ps((float *)(_op + 16), _mm_mul_ps(_mm_loadu_ps((const float *)(_ap + 16)), _vs));
    _mm_storeu_ps((float *)(_op + 32), _mm_mul_ps(_mm_loadu_ps((const float *)(_ap + 32)), _vs));
    _mm_storeu_ps((float *)(_op + 48), _mm_mul_ps(_mm_loadu_ps((const float *)(_ap + 48)), _vs));
#else
    for (int _i = 0; _i < 16; _i++)
        mem_wf32(cpu, (uintptr_t)_out + (uintptr_t)_i * 4u, mem_rf32(cpu, (uintptr_t)_a + (uintptr_t)_i * 4u) * _s);
#endif
    cpu->eax = _out;
    cpu->esp += 8u;
}""",  # Mat4::Scale (SSE2, 24 call sites in render/sim)
    0x009E4B80: """{
    uint32_t _out = cpu->ecx, _v = cpu->edx, _m = mem_r32(cpu, (uintptr_t)cpu->esp + 4);
    float _vx = mem_rf32(cpu, _v), _vy = mem_rf32(cpu, (uintptr_t)_v + 4), _vz = mem_rf32(cpu, (uintptr_t)_v + 8);
    float _ox = _vx*mem_rf32(cpu, (uintptr_t)_m +  0) + _vy*mem_rf32(cpu, (uintptr_t)_m + 12) + _vz*mem_rf32(cpu, (uintptr_t)_m + 24);
    float _oy = _vx*mem_rf32(cpu, (uintptr_t)_m +  4) + _vy*mem_rf32(cpu, (uintptr_t)_m + 16) + _vz*mem_rf32(cpu, (uintptr_t)_m + 28);
    float _oz = _vx*mem_rf32(cpu, (uintptr_t)_m +  8) + _vy*mem_rf32(cpu, (uintptr_t)_m + 20) + _vz*mem_rf32(cpu, (uintptr_t)_m + 32);
    mem_wf32(cpu, _out, _ox);
    mem_wf32(cpu, (uintptr_t)_out + 4, _oy);
    mem_wf32(cpu, (uintptr_t)_out + 8, _oz);
    cpu->eax = _out;
    cpu->edx = _m;
    cpu->esp += 8u;
}""",  # Vec3::TransformMat3
    0x00C2A450: """{
    uint32_t _q = cpu->ecx, _m = mem_r32(cpu, (uintptr_t)cpu->esp + 4);
    float _x = mem_rf32(cpu, _q), _y = mem_rf32(cpu, (uintptr_t)_q + 4), _z = mem_rf32(cpu, (uintptr_t)_q + 8), _w = mem_rf32(cpu, (uintptr_t)_q + 12);
    float _x2 = _x + _x, _y2 = _y + _y, _z2 = _z + _z;
    float _xx = _x*_x2, _xy = _x*_y2, _xz = _x*_z2;
    float _yy = _y*_y2, _yz = _y*_z2, _zz = _z*_z2;
    float _wx = _w*_x2, _wy = _w*_y2, _wz = _w*_z2;
    mem_wf32(cpu, (uintptr_t)_m +  0, 1.0f - (_yy + _zz));
    mem_wf32(cpu, (uintptr_t)_m +  4, _xy + _wz);
    mem_wf32(cpu, (uintptr_t)_m +  8, _xz - _wy);
    mem_wf32(cpu, (uintptr_t)_m + 12, _xy - _wz);
    mem_wf32(cpu, (uintptr_t)_m + 16, 1.0f - (_xx + _zz));
    mem_wf32(cpu, (uintptr_t)_m + 20, _yz + _wx);
    mem_wf32(cpu, (uintptr_t)_m + 24, _xz + _wy);
    mem_wf32(cpu, (uintptr_t)_m + 28, _yz - _wx);
    mem_wf32(cpu, (uintptr_t)_m + 32, 1.0f - (_xx + _yy));
    cpu->eax = _m;
    cpu->esp += 8u;
}""",  # Quat::ToMat3
    0x00C7B920: """{
    uint32_t _q = cpu->ecx;
    uint32_t _out = mem_r32(cpu, (uintptr_t)cpu->esp + 4);
    uint32_t _v   = mem_r32(cpu, (uintptr_t)cpu->esp + 8);
    float _x = mem_rf32(cpu, _q), _y = mem_rf32(cpu, (uintptr_t)_q + 4), _z = mem_rf32(cpu, (uintptr_t)_q + 8), _w = mem_rf32(cpu, (uintptr_t)_q + 12);
    float _vx = mem_rf32(cpu, _v), _vy = mem_rf32(cpu, (uintptr_t)_v + 4), _vz = mem_rf32(cpu, (uintptr_t)_v + 8);
    float _x2 = _x + _x, _y2 = _y + _y, _z2 = _z + _z;
    float _xx = _x*_x2, _xy = _x*_y2, _xz = _x*_z2;
    float _yy = _y*_y2, _yz = _y*_z2, _zz = _z*_z2;
    float _wx = _w*_x2, _wy = _w*_y2, _wz = _w*_z2;
    mem_wf32(cpu, (uintptr_t)_out + 0, _vx*(1.0f - (_yy + _zz)) + _vy*(_xy - _wz) + _vz*(_xz + _wy));
    mem_wf32(cpu, (uintptr_t)_out + 4, _vx*(_xy + _wz) + _vy*(1.0f - (_xx + _zz)) + _vz*(_yz - _wx));
    mem_wf32(cpu, (uintptr_t)_out + 8, _vx*(_xz - _wy) + _vy*(_yz + _wx) + _vz*(1.0f - (_xx + _yy)));
    cpu->eax = _out;
    cpu->esp += 12u;
}""",  # Quat::RotateVec3 (3x inside Model::Draw)
    0x00C7B8E0: """{
    uint32_t _a = cpu->ecx, _b = mem_r32(cpu, (uintptr_t)cpu->esp + 4);
    float _ax = mem_rf32(cpu, _a), _ay = mem_rf32(cpu, (uintptr_t)_a + 4), _az = mem_rf32(cpu, (uintptr_t)_a + 8), _aw = mem_rf32(cpu, (uintptr_t)_a + 12);
    float _bx = mem_rf32(cpu, _b), _by = mem_rf32(cpu, (uintptr_t)_b + 4), _bz = mem_rf32(cpu, (uintptr_t)_b + 8), _bw = mem_rf32(cpu, (uintptr_t)_b + 12);
    mem_wf32(cpu, _a, _aw*_bx + _ax*_bw + _ay*_bz - _az*_by);
    mem_wf32(cpu, (uintptr_t)_a + 4, _aw*_by + _ay*_bw + _az*_bx - _ax*_bz);
    mem_wf32(cpu, (uintptr_t)_a + 8, _aw*_bz + _az*_bw + _ax*_by - _ay*_bx);
    mem_wf32(cpu, (uintptr_t)_a + 12, _aw*_bw - _ax*_bx - _ay*_by - _az*_bz);
    cpu->eax = _a;
    cpu->esp += 8u;
}""",  # Quat::MulInPlace
    0x00CE5510: """{
    uint32_t _out = cpu->ecx, _v = cpu->edx, _m = mem_r32(cpu, (uintptr_t)cpu->esp + 4);
    float _vx = mem_rf32(cpu, _v), _vy = mem_rf32(cpu, (uintptr_t)_v + 4), _vz = mem_rf32(cpu, (uintptr_t)_v + 8);
    float _ox = _vx*mem_rf32(cpu, _m) + _vy*mem_rf32(cpu, (uintptr_t)_m + 16) + _vz*mem_rf32(cpu, (uintptr_t)_m + 32) + mem_rf32(cpu, (uintptr_t)_m + 48);
    float _oy = _vx*mem_rf32(cpu, (uintptr_t)_m + 4) + _vy*mem_rf32(cpu, (uintptr_t)_m + 20) + _vz*mem_rf32(cpu, (uintptr_t)_m + 36) + mem_rf32(cpu, (uintptr_t)_m + 52);
    float _oz = _vx*mem_rf32(cpu, (uintptr_t)_m + 8) + _vy*mem_rf32(cpu, (uintptr_t)_m + 24) + _vz*mem_rf32(cpu, (uintptr_t)_m + 40) + mem_rf32(cpu, (uintptr_t)_m + 56);
    mem_wf32(cpu, _v, _ox); mem_wf32(cpu, (uintptr_t)_v + 4, _oy); mem_wf32(cpu, (uintptr_t)_v + 8, _oz);
    mem_wf32(cpu, _out, _ox); mem_wf32(cpu, (uintptr_t)_out + 4, _oy); mem_wf32(cpu, (uintptr_t)_out + 8, _oz);
    cpu->eax = _out;
    cpu->esp += 8u;
}""",  # Vec3::TransformPointInPlaceAndCopy
    0x00C3D5D0: """{
    uint32_t _m = cpu->ecx, _out = mem_r32(cpu, (uintptr_t)cpu->esp + 4);
    float _r0x = mem_rf32(cpu, (uintptr_t)_m +  0), _r0y = mem_rf32(cpu, (uintptr_t)_m +  4), _r0z = mem_rf32(cpu, (uintptr_t)_m +  8);
    float _r1x = mem_rf32(cpu, (uintptr_t)_m + 16), _r1y = mem_rf32(cpu, (uintptr_t)_m + 20), _r1z = mem_rf32(cpu, (uintptr_t)_m + 24);
    float _r2x = mem_rf32(cpu, (uintptr_t)_m + 32), _r2y = mem_rf32(cpu, (uintptr_t)_m + 36), _r2z = mem_rf32(cpu, (uintptr_t)_m + 40);
    mem_wf32(cpu, (uintptr_t)_out + 0, sqrtf(_r0x*_r0x + _r0y*_r0y + _r0z*_r0z));
    mem_wf32(cpu, (uintptr_t)_out + 4, sqrtf(_r1x*_r1x + _r1y*_r1y + _r1z*_r1z));
    mem_wf32(cpu, (uintptr_t)_out + 8, sqrtf(_r2x*_r2x + _r2y*_r2y + _r2z*_r2z));
    cpu->eax = _out;
    cpu->esp += 8u;
}""",  # Mat4::ExtractScale
    0x009C1770: """{
    uint32_t _out = cpu->ecx;
    float _half = mem_rf32(cpu, (uintptr_t)cpu->esp + 4) * 0.5f;
    uint32_t _ax = mem_r32(cpu, (uintptr_t)cpu->esp + 8);
    float _s = sinf(_half), _c = cosf(_half);
    float _x = mem_rf32(cpu, _ax), _y = mem_rf32(cpu, (uintptr_t)_ax + 4), _z = mem_rf32(cpu, (uintptr_t)_ax + 8);
    mem_wf32(cpu, (uintptr_t)_out +  0, _x * _s);
    mem_wf32(cpu, (uintptr_t)_out +  4, _y * _s);
    mem_wf32(cpu, (uintptr_t)_out +  8, _z * _s);
    mem_wf32(cpu, (uintptr_t)_out + 12, _c);
    cpu->eax = _ax;
    cpu->esp += 12u;
}""",  # Quat::FromAxisAngle
    0x009C1FA0: """{
    uint32_t _ray = cpu->ecx;
    uint32_t _p0 = mem_r32(cpu, (uintptr_t)cpu->esp + 4);
    uint32_t _p1 = mem_r32(cpu, (uintptr_t)cpu->esp + 8);
    float _x0 = mem_rf32(cpu, _p0), _y0 = mem_rf32(cpu, (uintptr_t)_p0 + 4), _z0 = mem_rf32(cpu, (uintptr_t)_p0 + 8);
    float _dx = mem_rf32(cpu, _p1) - _x0, _dy = mem_rf32(cpu, (uintptr_t)_p1 + 4) - _y0, _dz = mem_rf32(cpu, (uintptr_t)_p1 + 8) - _z0;
    float _len2 = _dx*_dx + _dy*_dy + _dz*_dz;
    mem_wf32(cpu, (uintptr_t)_ray + 0, _x0);
    mem_wf32(cpu, (uintptr_t)_ray + 4, _y0);
    mem_wf32(cpu, (uintptr_t)_ray + 8, _z0);
    if (_len2 == 0.0f) {
        mem_wf32(cpu, (uintptr_t)_ray + 12, _dx);
        mem_wf32(cpu, (uintptr_t)_ray + 16, _dy);
        mem_wf32(cpu, (uintptr_t)_ray + 20, _dz);
        mem_wf32(cpu, (uintptr_t)_ray + 24, 0.0f);
    } else {
        float _len = sqrtf(_len2), _inv = 1.0f / _len;
        mem_wf32(cpu, (uintptr_t)_ray + 12, _dx * _inv);
        mem_wf32(cpu, (uintptr_t)_ray + 16, _dy * _inv);
        mem_wf32(cpu, (uintptr_t)_ray + 20, _dz * _inv);
        mem_wf32(cpu, (uintptr_t)_ray + 24, _len);
    }
    cpu->esp += 12u;
}""",  # Ray::FromPoints
    0x009C1F50: """{
    uint32_t _ray = cpu->ecx;
    uint32_t _out = mem_r32(cpu, (uintptr_t)cpu->esp + 4);
    float _t = mem_rf32(cpu, (uintptr_t)cpu->esp + 8);
    mem_wf32(cpu, (uintptr_t)_out + 0, mem_rf32(cpu, (uintptr_t)_ray + 0) + mem_rf32(cpu, (uintptr_t)_ray + 12) * _t);
    mem_wf32(cpu, (uintptr_t)_out + 4, mem_rf32(cpu, (uintptr_t)_ray + 4) + mem_rf32(cpu, (uintptr_t)_ray + 16) * _t);
    mem_wf32(cpu, (uintptr_t)_out + 8, mem_rf32(cpu, (uintptr_t)_ray + 8) + mem_rf32(cpu, (uintptr_t)_ray + 20) * _t);
    cpu->eax = _out;
    cpu->esp += 12u;
}""",  # Ray::PointAt
    0x009C4D90: """{
    uint32_t _sp = cpu->ecx, _pt = mem_r32(cpu, (uintptr_t)cpu->esp + 4);
    float _dx = mem_rf32(cpu, _pt) - mem_rf32(cpu, _sp);
    float _dy = mem_rf32(cpu, (uintptr_t)_pt + 4) - mem_rf32(cpu, (uintptr_t)_sp + 4);
    float _dz = mem_rf32(cpu, (uintptr_t)_pt + 8) - mem_rf32(cpu, (uintptr_t)_sp + 8);
    float _r  = mem_rf32(cpu, (uintptr_t)_sp + 12);
    cpu->eax = ((_r * _r) > (_dx*_dx + _dy*_dy + _dz*_dz)) ? 1u : 0u;
    cpu->esp += 8u;
}""",  # Sphere::ContainsPoint
    0x01040BB0: """{
    cpu->eax = (uint32_t)(int32_t)(*fpu_slot(cpu, 0));
    fpu_pop(cpu);
    cpu->esp += 4u;
}""",  # _ftol2_sse (596 call sites)
    0x01040BE6: """{
    int64_t _v = (int64_t)(*fpu_slot(cpu, 0));
    fpu_pop(cpu);
    cpu->eax = (uint32_t)_v;
    cpu->edx = (uint32_t)((uint64_t)_v >> 32);
    cpu->esp += 4u;
}""",  # _ftol2 (25 call sites)
    0x01041B2E: """{
    cpu->esp += 4u;
}""",  # __security_check_cookie (446 call sites - static recompiled binary)
    0x01040E00: """{
    uint64_t _a = mem_r64(cpu, (uintptr_t)cpu->esp + 4);
    uint64_t _b = mem_r64(cpu, (uintptr_t)cpu->esp + 12);
    uint64_t _p = _a * _b;
    cpu->eax = (uint32_t)_p;
    cpu->edx = (uint32_t)(_p >> 32);
    cpu->esp += 20u;
}""",  # _allmul (native 64-bit multiply)
    0x01040E70: """{
    uint64_t _a = mem_r64(cpu, (uintptr_t)cpu->esp + 4);
    uint64_t _b = mem_r64(cpu, (uintptr_t)cpu->esp + 12);
    uint64_t _q = _b ? (_a / _b) : 0u;
    cpu->eax = (uint32_t)_q;
    cpu->edx = (uint32_t)(_q >> 32);
    cpu->esp += 20u;
}""",  # _aulldiv (21 call sites - native 64-bit divq)
    0x01040F20: """{
    int64_t _a = (int64_t)mem_r64(cpu, (uintptr_t)cpu->esp + 4);
    int64_t _b = (int64_t)mem_r64(cpu, (uintptr_t)cpu->esp + 12);
    int64_t _q = _b ? (_a / _b) : 0;
    cpu->eax = (uint32_t)_q;
    cpu->edx = (uint32_t)((uint64_t)_q >> 32);
    cpu->esp += 20u;
}""",  # _alldiv (67 call sites - native 64-bit idivq)
    0x01040D60: """{
    uint64_t _a = mem_r64(cpu, (uintptr_t)cpu->esp + 4);
    uint64_t _b = mem_r64(cpu, (uintptr_t)cpu->esp + 12);
    uint64_t _q = _b ? (_a / _b) : 0u;
    uint64_t _r = _b ? (_a % _b) : 0u;
    cpu->eax = (uint32_t)_q;
    cpu->edx = (uint32_t)(_q >> 32);
    cpu->ecx = (uint32_t)_r;
    cpu->ebx = (uint32_t)(_r >> 32);
    cpu->esp += 20u;
}""",  # _aulldvrm (native 64-bit div+rem)
    0x01040EE0: """{
    uint8_t _s = (uint8_t)(cpu->ecx & 0xFFu);
    uint64_t _v = (_s >= 64u) ? 0u : ((((uint64_t)cpu->edx << 32) | cpu->eax) >> _s);
    cpu->eax = (uint32_t)_v;
    cpu->edx = (uint32_t)(_v >> 32);
    cpu->esp += 4u;
}""",  # _aullshr (native 64-bit shrq)
    0x01041040: """{
    uint8_t _s = (uint8_t)(cpu->ecx & 0xFFu);
    uint64_t _v = (_s >= 64u) ? 0u : ((((uint64_t)cpu->edx << 32) | cpu->eax) << _s);
    cpu->eax = (uint32_t)_v;
    cpu->edx = (uint32_t)(_v >> 32);
    cpu->esp += 4u;
}""",  # _allshl (native 64-bit shlq)
    0x01040C60: """{
    uint32_t _ret = mem_r32(cpu, cpu->esp);
    uint32_t _sz = cpu->eax;
    uint32_t _nsp = (cpu->esp >= _sz) ? (cpu->esp - _sz) : 0u;
    mem_w32(cpu, _nsp, _ret);
    cpu->eax = _ret;
    cpu->esp = _nsp + 4u;
}""",  # _chkstk (flat pre-committed stack on PS4, eliminates 4KB probe loop)
    0x00A037A0: """{
    uint32_t _p = cpu->ecx;
    uint32_t _idx = mem_r32(cpu, _p);
    uint32_t _owner = _p - mem_r32(cpu, 0x01762e60u + _idx * 4u);
    int32_t _prio = (int32_t)mem_r32(cpu, (uintptr_t)_owner + 620);
    if (_prio >= 0) {
        uint32_t _mgr = mem_r32(cpu, 0x01762ce4u);
        uint32_t _cur = mem_r32(cpu, (uintptr_t)_mgr + 84);
        if (!_cur || _prio < (int32_t)mem_r32(cpu, (uintptr_t)mem_r32(cpu, _cur) + 620)) {
            mem_w32(cpu, (uintptr_t)_mgr + 84, _owner + 0x270u);
        }
    }
    uint64_t _bit = (_idx < 64u) ? (1ull << _idx) : 0ull;
    uint64_t _mask = mem_r64(cpu, (uintptr_t)_owner + 608);
    if ((_mask & _bit) == 0ull) {
        mem_w64(cpu, (uintptr_t)_owner + 608, _mask | _bit);
        uint32_t _cnt = mem_r32(cpu, (uintptr_t)_owner + 604);
        mem_w32(cpu, (uintptr_t)_owner + 0x1b4u + _cnt * 4u, _p);
        mem_w32(cpu, (uintptr_t)_owner + 604, _cnt + 1u);
    }
    cpu->esp += 4u;
}""",  # ShaderParam::MarkDirty (423 call sites, 7x in #4 fn_00cc9140, 10x in fn_00c77b20)
    0x00C3DB80: """{
    uint32_t _node = cpu->ecx;
    uint32_t _hook = mem_r32(cpu, (uintptr_t)_node + 132);
    if (__builtin_expect(_hook != 0u, 0)) {
        push32(cpu, _node);
        cpu->ecx = _hook;
        cpu->esp -= 4u; fn_00c6d290(cpu, _mem);
        cpu->esp += 4u;
        return;
    }
    uint8_t _fl = mem_r8(cpu, (uintptr_t)_node + 139);
    if (__builtin_expect((_fl & 1u) == 0u, 1)) {
        cpu->esp += 4u;
        return;
    }
    uint32_t _q = _node + 0x50u, _pos = _node + 0x60u, _sc = _node + 0x70u;
    float _x = mem_rf32(cpu, _q), _y = mem_rf32(cpu, (uintptr_t)_q + 4), _z = mem_rf32(cpu, (uintptr_t)_q + 8), _w = mem_rf32(cpu, (uintptr_t)_q + 12);
    float _sx = mem_rf32(cpu, _sc), _sy = mem_rf32(cpu, (uintptr_t)_sc + 4), _sz = mem_rf32(cpu, (uintptr_t)_sc + 8);
    float _px = mem_rf32(cpu, _pos), _py = mem_rf32(cpu, (uintptr_t)_pos + 4), _pz = mem_rf32(cpu, (uintptr_t)_pos + 8);
    float _x2 = _x + _x, _y2 = _y + _y, _z2 = _z + _z;
    float _xx = _x*_x2, _xy = _x*_y2, _xz = _x*_z2;
    float _yy = _y*_y2, _yz = _y*_z2, _zz = _z*_z2;
    float _wx = _w*_x2, _wy = _w*_y2, _wz = _w*_z2;
    float _lm[16] = {
        (1.0f - (_yy + _zz))*_sx, (_xy + _wz)*_sx, (_xz - _wy)*_sx, 0.0f,
        (_xy - _wz)*_sy, (1.0f - (_xx + _zz))*_sy, (_yz + _wx)*_sy, 0.0f,
        (_xz + _wy)*_sz, (_yz - _wx)*_sz, (1.0f - (_xx + _yy))*_sz, 0.0f,
        _px, _py, _pz, 1.0f
    };
    uint32_t _parent = mem_r32(cpu, (uintptr_t)_node + 128);
    uint8_t *_op = _mem + (uintptr_t)_node + 0x10u;
    if (_parent) {
        cpu->ecx = _parent;
        cpu->esp -= 4u; fn_00c3db80(cpu, _mem);
        const uint8_t *_bp = _mem + (uintptr_t)_parent + 0x10u;
#ifdef __SSE2__
        __m128 _b0 = _mm_loadu_ps((const float *)(_bp + 0));
        __m128 _b1 = _mm_loadu_ps((const float *)(_bp + 16));
        __m128 _b2 = _mm_loadu_ps((const float *)(_bp + 32));
        __m128 _b3 = _mm_loadu_ps((const float *)(_bp + 48));
        _mm_storeu_ps((float *)(_op +  0), _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(_lm[0]),  _b0), _mm_mul_ps(_mm_set1_ps(_lm[1]),  _b1)), _mm_add_ps(_mm_mul_ps(_mm_set1_ps(_lm[2]),  _b2), _mm_mul_ps(_mm_set1_ps(_lm[3]),  _b3))));
        _mm_storeu_ps((float *)(_op + 16), _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(_lm[4]),  _b0), _mm_mul_ps(_mm_set1_ps(_lm[5]),  _b1)), _mm_add_ps(_mm_mul_ps(_mm_set1_ps(_lm[6]),  _b2), _mm_mul_ps(_mm_set1_ps(_lm[7]),  _b3))));
        _mm_storeu_ps((float *)(_op + 32), _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(_lm[8]),  _b0), _mm_mul_ps(_mm_set1_ps(_lm[9]),  _b1)), _mm_add_ps(_mm_mul_ps(_mm_set1_ps(_lm[10]), _b2), _mm_mul_ps(_mm_set1_ps(_lm[11]), _b3))));
        _mm_storeu_ps((float *)(_op + 48), _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(_lm[12]), _b0), _mm_mul_ps(_mm_set1_ps(_lm[13]), _b1)), _mm_add_ps(_mm_mul_ps(_mm_set1_ps(_lm[14]), _b2), _mm_mul_ps(_mm_set1_ps(_lm[15]), _b3))));
#else
        float _b[16], _o[16];
        memcpy(_b, _bp, 64);
        for (int _i = 0; _i < 4; _i++)
            for (int _j = 0; _j < 4; _j++)
                _o[_i*4+_j] = _lm[_i*4+0]*_b[_j] + _lm[_i*4+1]*_b[4+_j] + _lm[_i*4+2]*_b[8+_j] + _lm[_i*4+3]*_b[12+_j];
        memcpy(_op, _o, 64);
#endif
    } else {
        memcpy(_op, _lm, 64);
    }
    mem_w8(cpu, (uintptr_t)_node + 139, (uint8_t)(_fl & 0xFEu));
    mem_w32(cpu, (uintptr_t)_node + 0x7cu, mem_r32(cpu, (uintptr_t)_node + 0x7cu) + 1u);
    cpu->esp += 4u;
}""",  # SceneNode::UpdateWorldTransform (4x in #3 fn_00c963c0, 75x in render/sim)
    0x009EBC20: """{
    float _v = mem_rf32(cpu, (uintptr_t)cpu->esp + 4);
    cpu->eax = (uint32_t)(int32_t)(_v > 0.0f ? (double)_v + 0.5 : (double)_v - 0.5);
    cpu->esp += 8u;
}""",  # Float::RoundToInt (113 sites, eliminates x87 fp_cw thrashing)
    0x00A6AD60: """{
    float _v = mem_rf32(cpu, (uintptr_t)cpu->esp + 4);
    uint32_t _u = (uint32_t)_v;
    if ((double)_u < (double)_v) _u++;
    cpu->eax = _u;
    cpu->esp += 8u;
}""",  # Float::CeilToUInt (25 sites, eliminates x87 fp_cw thrashing)
    0x011BB180: """{
    static const float _id[6] = { 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f };
    memcpy(_mem + (uintptr_t)cpu->ecx, _id, 24);
    cpu->esp += 4u;
}""",  # Mat2x3::Identity (135 sites)
    0x011BB250: """{
    uint32_t _m = cpu->ecx, _out = mem_r32(cpu, (uintptr_t)cpu->esp + 4), _in = mem_r32(cpu, (uintptr_t)cpu->esp + 8);
    float _x = mem_rf32(cpu, _in), _y = mem_rf32(cpu, (uintptr_t)_in + 4);
    float _ox = mem_rf32(cpu, _m)*_x + mem_rf32(cpu, (uintptr_t)_m + 4)*_y + mem_rf32(cpu, (uintptr_t)_m + 8);
    float _oy = mem_rf32(cpu, (uintptr_t)_m + 12)*_x + mem_rf32(cpu, (uintptr_t)_m + 16)*_y + mem_rf32(cpu, (uintptr_t)_m + 20);
    mem_wf32(cpu, _out, _ox); mem_wf32(cpu, (uintptr_t)_out + 4, _oy);
    cpu->esp += 12u;
}""",  # Mat2x3::TransformPoint2D (47 sites)
    0x009C1C80: """{
    uint32_t _out = cpu->ecx, _in = cpu->edx;
    float _s = mem_rf32(cpu, (uintptr_t)cpu->esp + 4);
    mem_wf32(cpu, _out, mem_rf32(cpu, _in) * _s);
    mem_wf32(cpu, (uintptr_t)_out + 4, mem_rf32(cpu, (uintptr_t)_in + 4) * _s);
    mem_wf32(cpu, (uintptr_t)_out + 8, mem_rf32(cpu, (uintptr_t)_in + 8) * _s);
    cpu->eax = _out;
    cpu->esp += 8u;
}""",  # Vec3::Scale (43 sites)
    0x011BBD10: """{
    static const float _ct[8] = { 1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f };
    memcpy(_mem + (uintptr_t)cpu->ecx, _ct, 32);
    cpu->eax = cpu->ecx;
    cpu->esp += 4u;
}""",  # ColorTransform::Identity (38 sites)
    0x009C1390: """{
    uint32_t _v = cpu->ecx;
    float _x = mem_rf32(cpu, _v), _y = mem_rf32(cpu, (uintptr_t)_v + 4), _z = mem_rf32(cpu, (uintptr_t)_v + 8);
    fpu_push(cpu, (double)(_x*_x + _y*_y + _z*_z));
    cpu->esp += 4u;
}""",  # Vec3::LengthSq (30 sites)
    0x009CEC60: """{
    uint32_t _a = cpu->ecx, _b = mem_r32(cpu, (uintptr_t)cpu->esp + 4);
    mem_wf32(cpu, _a, mem_rf32(cpu, _a) + mem_rf32(cpu, _b));
    mem_wf32(cpu, (uintptr_t)_a + 4, mem_rf32(cpu, (uintptr_t)_a + 4) + mem_rf32(cpu, (uintptr_t)_b + 4));
    mem_wf32(cpu, (uintptr_t)_a + 8, mem_rf32(cpu, (uintptr_t)_a + 8) + mem_rf32(cpu, (uintptr_t)_b + 8));
    cpu->eax = _a;
    cpu->esp += 8u;
}""",  # Vec3::AddInPlace (20 sites)
    0x00CD1F70: """{
    uint32_t _src = mem_r32(cpu, (uintptr_t)cpu->esp + 4), _kv = mem_r32(cpu, (uintptr_t)cpu->esp + 8), _dst = mem_r32(cpu, (uintptr_t)cpu->esp + 12);
    memcpy(_mem + (uintptr_t)_dst, _mem + (uintptr_t)_src, 24);
    uint32_t _ax = (mem_r32(cpu, (uintptr_t)_kv + 4) >> 27) & 3u;
    mem_w32(cpu, (uintptr_t)_dst + (uintptr_t)_ax * 4u, mem_r32(cpu, _kv));
    cpu->eax = _dst;
    cpu->esp += 16u;
}""",  # AABB::SetMinAxis (25 sites)
    0x00C96FB0: """{
    uint32_t _src = mem_r32(cpu, (uintptr_t)cpu->esp + 4), _kv = mem_r32(cpu, (uintptr_t)cpu->esp + 8), _dst = mem_r32(cpu, (uintptr_t)cpu->esp + 12);
    memcpy(_mem + (uintptr_t)_dst, _mem + (uintptr_t)_src, 24);
    uint32_t _ax = (mem_r32(cpu, (uintptr_t)_kv + 4) >> 27) & 3u;
    mem_w32(cpu, (uintptr_t)_dst + 12u + (uintptr_t)_ax * 4u, mem_r32(cpu, _kv));
    cpu->eax = _dst;
    cpu->esp += 16u;
}""",  # AABB::SetMaxAxis (19 sites)
    0x00801020: """{
    float _a = mem_rf32(cpu, (uintptr_t)cpu->esp + 4), _b = mem_rf32(cpu, (uintptr_t)cpu->esp + 8);
    fpu_push(cpu, (double)(_b > _a ? _b : _a));
    cpu->esp += 12u;
}""",  # Float::Max (16 sites)
    0x00A465C0: """{
    uint32_t _r = mem_r32(cpu, (uintptr_t)cpu->ecx + 484);
    cpu->eax = _r ? _r : mem_r32(cpu, (uintptr_t)cpu->ecx + 480);
    cpu->esp += 4u;
}""",  # ActiveCamera/Viewport getter (30 sites, top of #1 hotspot fn_00a48650)
    0x00C0FD00: """{
    uint32_t _o = cpu->ecx, _a0 = mem_r32(cpu, (uintptr_t)cpu->esp + 4), _a1 = mem_r32(cpu, (uintptr_t)cpu->esp + 8), _a2 = mem_r32(cpu, (uintptr_t)cpu->esp + 12);
    if (_a0) memcpy(_mem + (uintptr_t)_a0, _mem + (uintptr_t)_o + 44, 16);
    if (_a1) mem_w32(cpu, _a1, mem_r32(cpu, (uintptr_t)_o + 60));
    if (_a2) mem_w32(cpu, _a2, mem_r32(cpu, (uintptr_t)_o + 64));
    cpu->esp += 16u;
}""",  # ViewportRect getter (top of #1 hotspot fn_00a48650)
}
HOOKED_TARGETS = frozenset({
    0x010412d1,  # pre_c_init CLR check
    0x00803040,  # Offline Battle.net bypass
    0x00bc3130,  # Battle.net stub
    0x00c7fa20,  # scene-node validation guard
    0x00b171c0,  # Offline license check
    0x009b9f20,  # dlmalloc mutex
    0x009ba140,  # dlmalloc mutex
    0x009ba3d0,  # dlmalloc mutex + free(0x1) guard
    0x009ba8e0,  # dlmalloc mutex
    0x009bab20,  # dlmalloc mutex
})


def branch_target_call(target: int, funcs) -> str:
    if target in funcs and target not in HOOKED_TARGETS:
        return f"fn_{target:08x}(cpu, _mem); return;"
    return f"recomp_call(cpu, 0x{target:08x}u); return;"


FULL_FLAG_WRITERS = frozenset({
    "add", "sub", "cmp", "and", "or", "xor", "test", "neg",
    "comiss", "ucomiss", "comisd", "ucomisd", "fcomi", "fucomi", "fcomip", "fucomip",
})
FLAG_READERS_EXACT = frozenset({
    "adc", "sbb", "rcl", "rcr", "pushf", "pushfd", "lahf", "cmc",
    "daa", "das", "aaa", "aas", "loope", "loopz", "loopne", "loopnz", "int", "into",
})


def strip_mnem_prefix(mnem: str) -> str:
    if mnem.startswith("rep "):
        return mnem[4:]
    if mnem.startswith("repe "):
        return mnem[5:]
    if mnem.startswith("repne "):
        return mnem[6:]
    if mnem.startswith("lock "):
        return mnem[5:]
    return mnem


def ins_reads_flags(ins) -> bool:
    m = strip_mnem_prefix(ins.mnemonic)
    if m in FLAG_READERS_EXACT:
        return True
    if m.startswith("j") and m[1:] in CC_MAP:
        return True
    if m.startswith("set") and m[3:] in CC_MAP:
        return True
    if m.startswith("cmov") and m[4:] in CC_MAP:
        return True
    if m.startswith("fcmov"):
        return True
    return False


def ins_kills_flags(ins) -> bool:
    m = strip_mnem_prefix(ins.mnemonic)
    if m in FULL_FLAG_WRITERS:
        return True
    if m == "call":
        ops = ins.operands
        if ops and ops[0].type == cx86.X86_OP_IMM and (ops[0].imm & 0xFFFFFFFF) == ins.address + ins.size:
            return False  # call $+5 PIC idiom does not call a callee
        return True
    return False


def compute_flags_live_out(local_ins, ordered_pcs, switch_targets, ret_live=False, entry_flags_dead=None):
    """Intra-function backward dataflow liveness for arithmetic EFLAGS.
    Returns dict pc -> bool (True if flags may be read after pc)."""
    succs = {}
    exit_live = {}
    reads = {}
    kills = {}
    for pc in ordered_pcs:
        ins = local_ins[pc]
        m = strip_mnem_prefix(ins.mnemonic)
        ops = ins.operands
        reads[pc] = ins_reads_flags(ins)
        kills[pc] = ins_kills_flags(ins)
        s = []
        el = False
        nxt = pc + ins.size
        if m in ("ret", "retn"):
            el = ret_live
        elif m in ("retf", "iret", "ud2", "int3", "hlt"):
            el = True
        elif m == "jmp":
            if ops and ops[0].type == cx86.X86_OP_IMM:
                t = ops[0].imm & 0xFFFFFFFF
                if t in local_ins:
                    s.append(t)
                elif not (entry_flags_dead and t in entry_flags_dead):
                    el = True
            elif pc in switch_targets:
                for t in switch_targets[pc]:
                    if t in local_ins:
                        s.append(t)
                    else:
                        el = True
            else:
                el = True
        elif (m.startswith("j") and m[1:] in CC_MAP) or m in ("jecxz", "loop", "loope", "loopz", "loopne", "loopnz"):
            if nxt in local_ins:
                s.append(nxt)
            else:
                el = True
            if ops and ops[0].type == cx86.X86_OP_IMM:
                t = ops[0].imm & 0xFFFFFFFF
                if t in local_ins:
                    s.append(t)
                elif not (entry_flags_dead and t in entry_flags_dead):
                    el = True
            else:
                el = True
        else:
            if nxt in local_ins:
                s.append(nxt)
            else:
                el = True
        succs[pc] = s
        exit_live[pc] = el

    live_in = {pc: False for pc in ordered_pcs}
    live_out = {pc: False for pc in ordered_pcs}
    changed = True
    while changed:
        changed = False
        for pc in reversed(ordered_pcs):
            lo = exit_live[pc]
            if not lo:
                for sp in succs[pc]:
                    if live_in[sp]:
                        lo = True
                        break
            li = reads[pc] or (not kills[pc] and lo)
            if lo != live_out[pc] or li != live_in[pc]:
                live_out[pc] = lo
                live_in[pc] = li
                changed = True
    return live_out


def extract_flag_consumer_cc(kins):
    """If kins is jcc/setcc/cmovcc, return (kind, cc); otherwise (None, None)."""
    km = kins.mnemonic
    if km.startswith("j") and km[1:] in CC_MAP:
        return ("jcc", km[1:])
    if km.startswith("set") and km[3:] in CC_MAP:
        return ("setcc", km[3:])
    if km.startswith("cmov") and km[4:] in CC_MAP:
        return ("cmovcc", km[4:])
    return (None, None)


def build_cmp_test_cc_cond(ins, cc):
    """Return C condition string for (cmp|test) + cc, or None if not fusible."""
    if ins.mnemonic not in ("cmp", "test"):
        return None
    ops = ins.operands
    sz = ops[0].size
    if sz not in (1, 2, 4):
        return None
    ty = {1: "uint8_t", 2: "uint16_t", 4: "uint32_t"}[sz]
    sty = {1: "int8_t", 2: "int16_t", 4: "int32_t"}[sz]
    a = read_op(ops[0], sz)
    b = read_op(ops[1], sz)
    if ins.mnemonic == "cmp":
        cond_map = {
            "e": f"(({ty})({a}) == ({ty})({b}))", "z": f"(({ty})({a}) == ({ty})({b}))",
            "ne": f"(({ty})({a}) != ({ty})({b}))", "nz": f"(({ty})({a}) != ({ty})({b}))",
            "b": f"(({ty})({a}) < ({ty})({b}))", "c": f"(({ty})({a}) < ({ty})({b}))", "nae": f"(({ty})({a}) < ({ty})({b}))",
            "ae": f"(({ty})({a}) >= ({ty})({b}))", "nb": f"(({ty})({a}) >= ({ty})({b}))", "nc": f"(({ty})({a}) >= ({ty})({b}))",
            "be": f"(({ty})({a}) <= ({ty})({b}))", "na": f"(({ty})({a}) <= ({ty})({b}))",
            "a": f"(({ty})({a}) > ({ty})({b}))", "nbe": f"(({ty})({a}) > ({ty})({b}))",
            "l": f"(({sty})({a}) < ({sty})({b}))", "nge": f"(({sty})({a}) < ({sty})({b}))",
            "ge": f"(({sty})({a}) >= ({sty})({b}))", "nl": f"(({sty})({a}) >= ({sty})({b}))",
            "le": f"(({sty})({a}) <= ({sty})({b}))", "ng": f"(({sty})({a}) <= ({sty})({b}))",
            "g": f"(({sty})({a}) > ({sty})({b}))", "nle": f"(({sty})({a}) > ({sty})({b}))",
            "s": f"(({sty})(({ty})({a}) - ({ty})({b})) < 0)",
            "ns": f"(({sty})(({ty})({a}) - ({ty})({b})) >= 0)",
        }
    else:  # test
        cond_map = {
            "e": f"(({ty})(({a}) & ({b})) == 0)", "z": f"(({ty})(({a}) & ({b})) == 0)",
            "ne": f"(({ty})(({a}) & ({b})) != 0)", "nz": f"(({ty})(({a}) & ({b})) != 0)",
            "be": f"(({ty})(({a}) & ({b})) == 0)", "na": f"(({ty})(({a}) & ({b})) == 0)",
            "a": f"(({ty})(({a}) & ({b})) != 0)", "nbe": f"(({ty})(({a}) & ({b})) != 0)",
            "s": f"(({sty})(({a}) & ({b})) < 0)", "l": f"(({sty})(({a}) & ({b})) < 0)", "nge": f"(({sty})(({a}) & ({b})) < 0)",
            "ns": f"(({sty})(({a}) & ({b})) >= 0)", "ge": f"(({sty})(({a}) & ({b})) >= 0)", "nl": f"(({sty})(({a}) & ({b})) >= 0)",
            "le": f"(({sty})(({a}) & ({b})) <= 0)", "ng": f"(({sty})(({a}) & ({b})) <= 0)",
            "g": f"(({sty})(({a}) & ({b})) > 0)", "nle": f"(({sty})(({a}) & ({b})) > 0)",
        }
    return cond_map.get(cc)


def build_alu_cc_stmt(ins, cc):
    """Return C statements that execute ALU op (sub/dec/add/inc/and/or/xor) and define `int _fc = ...;`,
    or None if (ins, cc) is not fusible without full EFLAGS."""
    m = ins.mnemonic
    if m not in ("sub", "dec", "add", "inc", "and", "or", "xor"):
        return None
    ops = ins.operands
    sz = ops[0].size
    if sz not in (1, 2, 4):
        return None
    ty = {1: "uint8_t", 2: "uint16_t", 4: "uint32_t"}[sz]
    sty = {1: "int8_t", 2: "int16_t", 4: "int32_t"}[sz]

    if m in ("and", "or", "xor"):
        cond_map = {
            "e": "(_r == 0)", "z": "(_r == 0)",
            "ne": "(_r != 0)", "nz": "(_r != 0)",
            "be": "(_r == 0)", "na": "(_r == 0)",
            "a": "(_r != 0)", "nbe": "(_r != 0)",
            "s": f"(({sty})_r < 0)", "l": f"(({sty})_r < 0)", "nge": f"(({sty})_r < 0)",
            "ns": f"(({sty})_r >= 0)", "ge": f"(({sty})_r >= 0)", "nl": f"(({sty})_r >= 0)",
            "le": f"(({sty})_r <= 0)", "ng": f"(({sty})_r <= 0)",
            "g": f"(({sty})_r > 0)", "nle": f"(({sty})_r > 0)",
        }
    elif m == "sub":
        cond_map = {
            "e": "(_r == 0)", "z": "(_r == 0)",
            "ne": "(_r != 0)", "nz": "(_r != 0)",
            "s": f"(({sty})_r < 0)", "ns": f"(({sty})_r >= 0)",
            "b": "(_a < _b)", "c": "(_a < _b)", "nae": "(_a < _b)",
            "ae": "(_a >= _b)", "nb": "(_a >= _b)", "nc": "(_a >= _b)",
            "be": "(_a <= _b)", "na": "(_a <= _b)",
            "a": "(_a > _b)", "nbe": "(_a > _b)",
            "l": f"(({sty})_a < ({sty})_b)", "nge": f"(({sty})_a < ({sty})_b)",
            "ge": f"(({sty})_a >= ({sty})_b)", "nl": f"(({sty})_a >= ({sty})_b)",
            "le": f"(({sty})_a <= ({sty})_b)", "ng": f"(({sty})_a <= ({sty})_b)",
            "g": f"(({sty})_a > ({sty})_b)", "nle": f"(({sty})_a > ({sty})_b)",
        }
    else:  # add, inc, dec (never read CF/OF)
        cond_map = {
            "e": "(_r == 0)", "z": "(_r == 0)",
            "ne": "(_r != 0)", "nz": "(_r != 0)",
            "s": f"(({sty})_r < 0)", "ns": f"(({sty})_r >= 0)",
        }
    cond = cond_map.get(cc)
    if cond is None:
        return None

    is_mem = ops[0].type == cx86.X86_OP_MEM
    if is_mem:
        ea_decl = f"uintptr_t _ea = {mem_addr_fast(ops[0])}; "
        read_a = f"mem_r{sz*8}(cpu, _ea)"
        write_r = f"mem_w{sz*8}(cpu, _ea, _r);"
    else:
        ea_decl = ""
        read_a = read_op(ops[0], sz)
        write_r = write_op(ops[0], "_r", sz)

    if m == "inc":
        return f"{ea_decl}{ty} _r = ({ty})({read_a} + 1u); {write_r} int _fc = {cond};"
    if m == "dec":
        return f"{ea_decl}{ty} _r = ({ty})({read_a} - 1u); {write_r} int _fc = {cond};"
    rhs = read_op(ops[1], sz)
    if m == "sub":
        return f"{ea_decl}{ty} _a = ({ty})({read_a}); {ty} _b = ({ty})({rhs}); {ty} _r = ({ty})(_a - _b); {write_r} int _fc = {cond};"
    c_op = {"add": "+", "and": "&", "or": "|", "xor": "^"}[m]
    return f"{ea_decl}{ty} _r = ({ty})(({ty})({read_a}) {c_op} ({ty})({rhs})); {write_r} int _fc = {cond};"


_FP_CMP_OPS = ("comiss", "ucomiss", "comisd", "ucomisd", "fcomi", "fucomi", "fcomip", "fucomip")


def build_fp_cc_stmt(ins, cc):
    """Return C statements executing FP compare (comiss/ucomiss/comisd/ucomisd/fcomi*)
    and defining `int _fc = ...;`, or None if cc is not fusible."""
    m = ins.mnemonic
    if m not in _FP_CMP_OPS:
        return None
    cond_map = {
        "a": "(_fa > _fb)", "nbe": "(_fa > _fb)",
        "ae": "(_fa >= _fb)", "nb": "(_fa >= _fb)", "nc": "(_fa >= _fb)",
        "b": "(!(_fa >= _fb))", "c": "(!(_fa >= _fb))", "nae": "(!(_fa >= _fb))",
        "be": "(!(_fa > _fb))", "na": "(!(_fa > _fb))",
        "e": "(_fa == _fb || isnan(_fa) || isnan(_fb))", "z": "(_fa == _fb || isnan(_fa) || isnan(_fb))",
        "ne": "(_fa != _fb && !isnan(_fa) && !isnan(_fb))", "nz": "(_fa != _fb && !isnan(_fa) && !isnan(_fb))",
        "p": "(isnan(_fa) || isnan(_fb))", "pe": "(isnan(_fa) || isnan(_fb))",
        "np": "(!isnan(_fa) && !isnan(_fb))", "po": "(!isnan(_fa) && !isnan(_fb))",
    }
    cond = cond_map.get(cc)
    if cond is None:
        return None
    ops = ins.operands
    if m in ("comiss", "ucomiss"):
        a = f"cpu->xmm[{XMM_REGS[ops[0].reg]}].f[0]"
        b = f"cpu->xmm[{XMM_REGS[ops[1].reg]}].f[0]" if ops[1].type == cx86.X86_OP_REG else f"mem_rf32(cpu, {mem_addr_fast(ops[1])})"
        return f"float _fa = {a}, _fb = {b}; int _fc = {cond};"
    if m in ("comisd", "ucomisd"):
        a = f"cpu->xmm[{XMM_REGS[ops[0].reg]}].d[0]"
        b = f"cpu->xmm[{XMM_REGS[ops[1].reg]}].d[0]" if ops[1].type == cx86.X86_OP_REG else f"mem_rf64(cpu, {mem_addr_fast(ops[1])})"
        return f"double _fa = {a}, _fb = {b}; int _fc = {cond};"
    idx = ST_REGS[ops[1].reg] if len(ops) >= 2 else ST_REGS[ops[0].reg]
    pop_s = " fpu_pop(cpu);" if m.endswith("p") else ""
    return f"double _fa = *fpu_slot(cpu, 0), _fb = *fpu_slot(cpu, {idx});{pop_s} int _fc = {cond};"


_FCOM_OPS = ("fcom", "fcomp", "fucom", "fucomp", "fcompp", "fucompp", "ftst")
_FCOMI_CC_MAP = {
    "b": "(!(_fa >= _fb))", "nae": "(!(_fa >= _fb))", "c": "(!(_fa >= _fb))",
    "ae": "(_fa >= _fb)",   "nb": "(_fa >= _fb)",     "nc": "(_fa >= _fb)",
    "a": "(_fa > _fb)",     "nbe": "(_fa > _fb)",
    "be": "(!(_fa > _fb))", "na": "(!(_fa > _fb))",
    "e": "(!(_fa < _fb) && !(_fa > _fb))", "z": "(!(_fa < _fb) && !(_fa > _fb))",
    "ne": "((_fa < _fb) || (_fa > _fb))",  "nz": "((_fa < _fb) || (_fa > _fb))",
    "p": "(_fa != _fa || _fb != _fb)",     "pe": "(_fa != _fa || _fb != _fb)",
    "np": "(_fa == _fa && _fb == _fb)",    "po": "(_fa == _fa && _fb == _fb)",
}
_FCOM_MASK_CC = {
    (0x41, "e"):  "(_fa > _fb)",               (0x41, "z"):  "(_fa > _fb)",
    (0x41, "ne"): "(!(_fa > _fb))",            (0x41, "nz"): "(!(_fa > _fb))",
    (0x41, "p"):  "(!(_fa <= _fb))",           (0x41, "pe"): "(!(_fa <= _fb))",
    (0x41, "np"): "(_fa <= _fb)",              (0x41, "po"): "(_fa <= _fb)",
    (0x05, "e"):  "(_fa >= _fb)",              (0x05, "z"):  "(_fa >= _fb)",
    (0x05, "ne"): "(!(_fa >= _fb))",           (0x05, "nz"): "(!(_fa >= _fb))",
    (0x05, "p"):  "(!(_fa < _fb))",            (0x05, "pe"): "(!(_fa < _fb))",
    (0x05, "np"): "(_fa < _fb)",               (0x05, "po"): "(_fa < _fb)",
    (0x44, "e"):  "((_fa < _fb) || (_fa > _fb))",  (0x44, "z"):  "((_fa < _fb) || (_fa > _fb))",
    (0x44, "ne"): "(!((_fa < _fb) || (_fa > _fb)))", (0x44, "nz"): "(!((_fa < _fb) || (_fa > _fb)))",
    (0x44, "p"):  "(!(_fa == _fb))",           (0x44, "pe"): "(!(_fa == _fb))",
    (0x44, "np"): "(_fa == _fb)",              (0x44, "po"): "(_fa == _fb)",
    (0x01, "e"):  "(_fa >= _fb)",              (0x01, "z"):  "(_fa >= _fb)",
    (0x01, "ne"): "(!(_fa >= _fb))",           (0x01, "nz"): "(!(_fa >= _fb))",
    (0x40, "e"):  "((_fa < _fb) || (_fa > _fb))",  (0x40, "z"):  "((_fa < _fb) || (_fa > _fb))",
    (0x40, "ne"): "(!((_fa < _fb) || (_fa > _fb)))", (0x40, "nz"): "(!((_fa < _fb) || (_fa > _fb)))",
}
_EAX_REGS = {cx86.X86_REG_EAX, cx86.X86_REG_AX, cx86.X86_REG_AL, cx86.X86_REG_AH}
_FCOM_SAFE_MID = {
    "fstp", "fst", "fld", "fild", "fldz", "fld1", "fxch", "fchs", "fabs",
    "fadd", "faddp", "fsub", "fsubp", "fsubr", "fsubrp",
    "fmul", "fmulp", "fdiv", "fdivp", "fdivr", "fdivrp",
    "fist", "fistp", "mov", "movzx", "movsx", "lea", "nop",
}


def _ins_touches_eax(ins) -> bool:
    for op in ins.operands:
        if op.type == cx86.X86_OP_REG and op.reg in _EAX_REGS:
            return True
        if op.type == cx86.X86_OP_MEM:
            if op.mem.base in _EAX_REGS or op.mem.index in _EAX_REGS:
                return True
    return False


def _try_fuse_fcom_fnstsw(ordered_pcs, local_ins, local_labels, flags_live_out, start_idx, promoted_ab=None):
    """Try fusing:
      (1) fcom/fcomp/fucom/fucomp/fcompp/ftst + fnstsw/fstsw ax
      (2) comiss/ucomiss/comisd/ucomisd/fcomi/fucomi/fcomip/fucomip + [0..2 flag-preserving ops] + lahf
      followed by [0..3 safe ops not touching eax/ax/ah/al]
      + test ah, imm (imm in 0x41/0x05/0x44/0x01/0x40)
      + [0..2 FLAG_PRESERVING_SAFE ops]
      + jcc/setcc/cmovcc (with flags dead after consumer)
    Returns (end_idx, cmp_stmt, mid_indices, kind, jins) or None.
    """
    n_pcs = len(ordered_pcs)
    if start_idx + 3 >= n_pcs:
        return None
    pc0 = ordered_pcs[start_idx]
    ins0 = local_ins[pc0]
    m0 = ins0.mnemonic
    is_fcom = m0 in _FCOM_OPS
    is_fpcmp = m0 in _FP_CMP_OPS
    if not is_fcom and not is_fpcmp:
        return None

    mid_indices = []
    if is_fcom:
        pc1 = ordered_pcs[start_idx + 1]
        if pc1 != pc0 + ins0.size or pc1 in local_labels:
            return None
        ins1 = local_ins[pc1]
        if ins1.mnemonic not in ("fnstsw", "fstsw"):
            return None
        if len(ins1.operands) != 1 or ins1.operands[0].type != cx86.X86_OP_REG or ins1.operands[0].reg != cx86.X86_REG_AX:
            return None
        sw_idx = start_idx + 1
        sw_pc, sw_sz = pc1, ins1.size
        # Build _fa, _fb, pop_s
        if promoted_ab is not None:
            cmp_decl = f"double _fa = {promoted_ab[0]}, _fb = {promoted_ab[1]};"
        else:
            ops0 = ins0.operands
            if m0 == "ftst":
                cmp_decl = "double _fa = *fpu_slot(cpu, 0), _fb = 0.0;"
            elif m0 in ("fcompp", "fucompp"):
                cmp_decl = "double _fa = *fpu_slot(cpu, 0), _fb = *fpu_slot(cpu, 1); fpu_pop(cpu); fpu_pop(cpu);"
            else:
                if len(ops0) == 0:
                    fb_expr = "*fpu_slot(cpu, 1)"
                elif ops0[0].type == cx86.X86_OP_REG:
                    fb_expr = f"*fpu_slot(cpu, {ST_REGS[ops0[0].reg]})"
                elif ops0[0].type == cx86.X86_OP_MEM:
                    ea = mem_addr_fast(ops0[0])
                    if ops0[0].size == 4:
                        fb_expr = f"(double)mem_rf32(cpu, {ea})"
                    elif ops0[0].size == 8:
                        fb_expr = f"mem_rf64(cpu, {ea})"
                    else:
                        return None
                else:
                    return None
                pop_s = " fpu_pop(cpu);" if m0.endswith("p") else ""
                cmp_decl = f"double _fa = *fpu_slot(cpu, 0), _fb = {fb_expr};{pop_s}"
    else:
        # FP compare (comiss/ucomiss/comisd/ucomisd/fcomi*) + [0..2 FLAG_PRESERVING_SAFE ops] + lahf
        prev_pc, prev_sz = pc0, ins0.size
        sw_idx = None
        for k in range(start_idx + 1, min(start_idx + 4, n_pcs)):
            kpc = ordered_pcs[k]
            if kpc != prev_pc + prev_sz or kpc in local_labels:
                return None
            kins = local_ins[kpc]
            if kins.mnemonic == "lahf":
                sw_idx = k
                sw_pc, sw_sz = kpc, kins.size
                break
            if kins.mnemonic not in FLAG_PRESERVING_SAFE or _ins_touches_eax(kins):
                return None
            mid_indices.append(k)
            prev_pc, prev_sz = kpc, kins.size
        if sw_idx is None:
            return None
        ops0 = ins0.operands
        if m0 in ("comiss", "ucomiss"):
            a = f"cpu->xmm[{XMM_REGS[ops0[0].reg]}].f[0]"
            b = f"cpu->xmm[{XMM_REGS[ops0[1].reg]}].f[0]" if ops0[1].type == cx86.X86_OP_REG else f"mem_rf32(cpu, {mem_addr_fast(ops0[1])})"
            cmp_decl = f"float _fa = {a}, _fb = {b};"
        elif m0 in ("comisd", "ucomisd"):
            a = f"cpu->xmm[{XMM_REGS[ops0[0].reg]}].d[0]"
            b = f"cpu->xmm[{XMM_REGS[ops0[1].reg]}].d[0]" if ops0[1].type == cx86.X86_OP_REG else f"mem_rf64(cpu, {mem_addr_fast(ops0[1])})"
            cmp_decl = f"double _fa = {a}, _fb = {b};"
        elif promoted_ab is not None:
            cmp_decl = f"double _fa = {promoted_ab[0]}, _fb = {promoted_ab[1]};"
        else:
            idx = ST_REGS[ops0[1].reg] if len(ops0) >= 2 else ST_REGS[ops0[0].reg]
            pop_s = " fpu_pop(cpu);" if m0.endswith("p") else ""
            cmp_decl = f"double _fa = *fpu_slot(cpu, 0), _fb = *fpu_slot(cpu, {idx});{pop_s}"

    # Scan for `test ah, imm` after 0..3 safe mid ops
    prev_pc, prev_sz = sw_pc, sw_sz
    test_idx = None
    mask = None
    for k in range(sw_idx + 1, min(sw_idx + 5, n_pcs)):
        kpc = ordered_pcs[k]
        if kpc != prev_pc + prev_sz or kpc in local_labels:
            return None
        kins = local_ins[kpc]
        if (kins.mnemonic == "test" and len(kins.operands) == 2
                and kins.operands[0].type == cx86.X86_OP_REG
                and kins.operands[0].reg == cx86.X86_REG_AH
                and kins.operands[1].type == cx86.X86_OP_IMM):
            test_idx = k
            mask = kins.operands[1].imm & 0xFF
            prev_pc, prev_sz = kpc, kins.size
            break
        if kins.mnemonic not in _FCOM_SAFE_MID or _ins_touches_eax(kins):
            return None
        mid_indices.append(k)
        prev_pc, prev_sz = kpc, kins.size
    if test_idx is None:
        return None

    # Scan for jcc/setcc/cmovcc after 0..2 FLAG_PRESERVING_SAFE ops
    for k in range(test_idx + 1, min(test_idx + 4, n_pcs)):
        kpc = ordered_pcs[k]
        if kpc != prev_pc + prev_sz or kpc in local_labels:
            return None
        kins = local_ins[kpc]
        kind, cc = extract_flag_consumer_cc(kins)
        if kind is not None:
            if flags_live_out[kpc]:
                return None
            cond = _FCOM_MASK_CC.get((mask, cc))
            if cond is None:
                return None
            cmp_stmt = f"{cmp_decl} int _fc = {cond};"
            return (k, cmp_stmt, mid_indices, kind, kins)
        if kins.mnemonic not in FLAG_PRESERVING_SAFE or _ins_touches_eax(kins):
            return None
        mid_indices.append(k)
        prev_pc, prev_sz = kpc, kins.size
    return None


_X87_BIN_INFO = {
    "fadd": ("+", False, False, False), "faddp": ("+", False, False, True),
    "fsub": ("-", False, False, False), "fsubp": ("-", False, False, True),
    "fsubr": ("-", True, False, False), "fsubrp": ("-", True, False, True),
    "fmul": ("*", False, False, False), "fmulp": ("*", False, False, True),
    "fdiv": ("/", False, False, False), "fdivp": ("/", False, False, True),
    "fdivr": ("/", True, False, False), "fdivrp": ("/", True, False, True),
    "fiadd": ("+", False, True, False), "fisub": ("-", False, True, False),
    "fisubr": ("-", True, True, False), "fimul": ("*", False, True, False),
    "fidiv": ("/", False, True, False), "fidivr": ("/", True, True, False),
}
_X87_MID_INT = {
    "mov", "movzx", "movsx", "lea", "nop", "push", "pop",
    "add", "sub", "inc", "dec", "and", "or", "xor", "shl", "shr", "sar", "imul",
    "cdq", "cwde", "cbw", "cwd", "not", "neg", "bswap",
    "cmp", "test", "fnstcw", "fstcw", "fldcw",
    "sete", "setz", "setne", "setnz", "setl", "setle", "setg", "setge",
    "setb", "setbe", "seta", "setae", "sets", "setns",
    "movss", "movsd", "movaps", "movups", "movapd", "movupd", "movdqa", "movdqu",
    "movd", "movq", "movlps", "movhps", "movlhps", "movhlps",
    "xorps", "xorpd", "andps", "andnps", "orps", "pxor", "pand", "por",
    "addss", "subss", "mulss", "divss", "minss", "maxss", "sqrtss", "rsqrtss", "rcpss",
    "addsd", "subsd", "mulsd", "divsd", "minsd", "maxsd", "sqrtsd",
    "addps", "subps", "mulps", "divps", "minps", "maxps", "sqrtps", "rsqrtps", "rcpps",
    "addpd", "subpd", "mulpd", "divpd", "shufps", "shufpd", "unpcklps", "unpckhps",
    "cvtsi2ss", "cvtsi2sd", "cvttss2si", "cvtss2si", "cvttsd2si", "cvtsd2si",
    "cvtss2sd", "cvtsd2ss",
}


def _x87_read_mem(op, is_int: bool):
    ea = mem_addr_fast(op)
    if is_int:
        if op.size == 2: return f"(double)(int16_t)mem_r16(cpu, {ea})"
        if op.size == 4: return f"(double)(int32_t)mem_r32(cpu, {ea})"
        if op.size == 8: return f"(double)(int64_t)mem_r64(cpu, {ea})"
        return None
    if op.size == 4: return f"(double)mem_rf32(cpu, {ea})"
    if op.size == 8: return f"mem_rf64(cpu, {ea})"
    return None


def _x87_store_mem(mnem: str, op, var: str):
    ea = mem_addr_fast(op)
    if mnem in ("fst", "fstp"):
        if op.size == 4: return f"mem_wf32(cpu, {ea}, (float){var});"
        if op.size == 8: return f"mem_wf64(cpu, {ea}, {var});"
    elif mnem in ("fist", "fistp"):
        if op.size == 2: return f"mem_w16(cpu, {ea}, (uint16_t)(int16_t)fpu_round_int(cpu, {var}));"
        if op.size == 4: return f"mem_w32(cpu, {ea}, (uint32_t)(int32_t)fpu_round_int(cpu, {var}));"
        if op.size == 8: return f"mem_w64(cpu, {ea}, (uint64_t)fpu_round_int(cpu, {var}));"
    return None


def _x87_chain_start(ins):
    m = ins.mnemonic
    ops = ins.operands
    if m == "fldz": return "0.0"
    if m == "fld1": return "1.0"
    if m == "fldpi": return "3.14159265358979323846"
    if m == "fldl2e": return "1.44269504088896340736"
    if m == "fldlg2": return "0.30102999566398119521"
    if m == "fldln2": return "0.69314718055994530942"
    if m == "fldl2t": return "3.32192809488736234787"
    if m == "fld" and ops and ops[0].type == cx86.X86_OP_MEM and ops[0].size in (4, 8):
        return _x87_read_mem(ops[0], False)
    if m == "fild" and ops and ops[0].type == cx86.X86_OP_MEM and ops[0].size in (2, 4, 8):
        return _x87_read_mem(ops[0], True)
    return None


def _try_promote_x87_chain(ordered_pcs, local_ins, local_labels, start_i, iat=None, thunk_iat=None, flags_live_out=None, label_in_count=None):
    """Try to promote a closed multi-depth x87 chain (entry depth 0 -> exit depth 0,
    max depth 8, up to 96 instructions) into local `double _f0.._f7` registers.
    Returns (end_k, max_depth, steps) where steps is a list of (kind, payload) or None."""
    n_pcs = len(ordered_pcs)
    ins0 = local_ins[ordered_pcs[start_i]]
    init0 = _x87_chain_start(ins0)
    if init0 is None or start_i + 1 >= n_pcs:
        return None
    depth = 1
    max_depth = 1
    steps = [("raw", f"_f0 = {init0};")]
    prev_pc = ordered_pcs[start_i]
    prev_sz = ins0.size
    k = start_i + 1
    end_lim = min(start_i + 96, n_pcs)
    skip_label_ok = None
    while k < end_lim:
        kpc = ordered_pcs[k]
        if kpc != prev_pc + prev_sz or (kpc in local_labels and kpc != skip_label_ok):
            return None
        skip_label_ok = None
        ins = local_ins[kpc]
        m = ins.mnemonic
        ops = ins.operands
        top = depth - 1
        # Push ops
        if m in ("fld", "fild", "fldz", "fld1", "fldpi", "fldl2e", "fldlg2", "fldln2", "fldl2t"):
            if depth >= 8:
                return None
            if m == "fld" and ops and ops[0].type == cx86.X86_OP_REG:
                idx = ST_REGS.get(ops[0].reg)
                if idx is None or idx >= depth:
                    return None
                steps.append(("raw", f"_f{depth} = _f{top - idx};"))
            else:
                v = _x87_chain_start(ins)
                if v is None:
                    return None
                steps.append(("raw", f"_f{depth} = {v};"))
            depth += 1
            if depth > max_depth:
                max_depth = depth
        # Unary ops on st(0)
        elif m == "fchs":
            steps.append(("raw", f"_f{top} = -_f{top};"))
        elif m == "fabs":
            steps.append(("raw", f"_f{top} = fabs(_f{top});"))
        elif m == "fsqrt":
            steps.append(("raw", f"_f{top} = sqrt(_f{top});"))
        elif m == "call" and ops and ops[0].type == cx86.X86_OP_IMM and (ops[0].imm & 0xFFFFFFFF) == 0x01040BB0:
            # Fuse _ftol2_sse directly into local x87 stack (zero cpu->st[] traffic!)
            steps.append(("raw", f"cpu->eax = (uint32_t)(int32_t)_f{top};"))
            depth -= 1
        elif m == "call" and ops and ops[0].type == cx86.X86_OP_IMM and (ops[0].imm & 0xFFFFFFFF) == 0x01040BE6:
            # Fuse _ftol2 directly into local x87 stack
            steps.append(("raw", f"{{ int64_t _v = (int64_t)_f{top}; cpu->eax = (uint32_t)_v; cpu->edx = (uint32_t)((uint64_t)_v >> 32); }}"))
            depth -= 1
        # Swap
        elif m == "fxch":
            idx = ST_REGS.get(ops[-1].reg) if ops else 1
            if idx is None or idx >= depth:
                return None
            if idx != 0:
                o = top - idx
                steps.append(("raw", f"{{ double _t = _f{top}; _f{top} = _f{o}; _f{o} = _t; }}"))
        # Store / Store-pop
        elif m in ("fst", "fstp", "fist", "fistp"):
            is_pop = m.endswith("p")
            if ops and ops[0].type == cx86.X86_OP_REG:
                idx = ST_REGS.get(ops[0].reg)
                if idx is None or idx >= depth:
                    return None
                if idx != 0:
                    steps.append(("raw", f"_f{top - idx} = _f{top};"))
            elif ops and ops[0].type == cx86.X86_OP_MEM:
                s = _x87_store_mem(m, ops[0], f"_f{top}")
                if s is None:
                    return None
                steps.append(("raw", s))
            else:
                return None
            if is_pop:
                depth -= 1
                if depth == 0:
                    return (k, max_depth, steps)
        # Binary arithmetic
        elif m in _X87_BIN_INFO:
            c_op, is_rev, is_int, is_pop = _X87_BIN_INFO[m]
            if len(ops) == 0:
                if depth < 2:
                    return None
                lhs, rhs = (f"_f{top}", f"_f{top - 1}") if is_rev else (f"_f{top - 1}", f"_f{top}")
                steps.append(("raw", f"_f{top - 1} = ({lhs}) {c_op} ({rhs});"))
                depth -= 1
            elif len(ops) == 1:
                if ops[0].type == cx86.X86_OP_MEM:
                    if is_pop:
                        return None
                    rv = _x87_read_mem(ops[0], is_int)
                    if rv is None:
                        return None
                    lhs, rhs = (rv, f"_f{top}") if is_rev else (f"_f{top}", rv)
                    steps.append(("raw", f"_f{top} = ({lhs}) {c_op} ({rhs});"))
                elif ops[0].type == cx86.X86_OP_REG:
                    idx = ST_REGS.get(ops[0].reg)
                    if idx is None or idx >= depth:
                        return None
                    if is_pop:
                        if idx == 0:
                            return None
                        o = top - idx
                        lhs, rhs = (f"_f{top}", f"_f{o}") if is_rev else (f"_f{o}", f"_f{top}")
                        steps.append(("raw", f"_f{o} = ({lhs}) {c_op} ({rhs});"))
                        depth -= 1
                    else:
                        o = top - idx
                        lhs, rhs = (f"_f{o}", f"_f{top}") if is_rev else (f"_f{top}", f"_f{o}")
                        steps.append(("raw", f"_f{top} = ({lhs}) {c_op} ({rhs});"))
                else:
                    return None
            elif len(ops) == 2:
                d_idx = ST_REGS.get(ops[0].reg)
                s_idx = ST_REGS.get(ops[1].reg)
                if d_idx is None or s_idx is None or d_idx >= depth or s_idx >= depth:
                    return None
                if is_pop and d_idx == 0:
                    return None
                dv, sv = f"_f{top - d_idx}", f"_f{top - s_idx}"
                lhs, rhs = (sv, dv) if is_rev else (dv, sv)
                steps.append(("raw", f"{dv} = ({lhs}) {c_op} ({rhs});"))
                if is_pop:
                    depth -= 1
            else:
                return None
            if depth == 0:
                return (k, max_depth, steps)
        # Inlined _CI* unary/binary CRT math calls directly on promoted _f{top}
        elif m == "call" and ops and (iat or thunk_iat):
            sym = None
            if ops[0].type == cx86.X86_OP_IMM and thunk_iat:
                sym = thunk_iat.get(ops[0].imm & 0xFFFFFFFF)
            elif (ops[0].type == cx86.X86_OP_MEM and ops[0].mem.base == 0
                  and ops[0].mem.index == 0 and iat):
                sym = iat.get(ops[0].mem.disp & 0xFFFFFFFF)
            if sym and "!" in sym:
                dll, cname = sym.split("!", 1)
                if dll.lower().startswith("msvcr"):
                    if cname in _CRT_UNARY_CI:
                        steps.append(("raw", f"_f{top} = {_CRT_UNARY_CI[cname]}(_f{top});"))
                        prev_pc = kpc
                        prev_sz = ins.size
                        k += 1
                        continue
                    if cname in _CRT_BINARY_CI and depth >= 2:
                        steps.append(("raw", f"_f{top - 1} = {_CRT_BINARY_CI[cname]}(_f{top - 1}, _f{top});"))
                        depth -= 1
                        prev_pc = kpc
                        prev_sz = ins.size
                        k += 1
                        continue
            return None
        # Terminal x87 compare (fcom*/fucom*/ftst/fcomi*) fused with fnstsw/lahf/jcc
        elif flags_live_out is not None and (m in _FCOM_OPS or m in ("fcomi", "fcomip", "fucomi", "fucomip")):
            fa_s = f"_f{top}"
            if m == "ftst":
                fb_s, pop_n = "0.0", 0
            elif m in ("fcompp", "fucompp"):
                if depth < 2:
                    return None
                fb_s, pop_n = f"_f{top - 1}", 2
            elif m in ("fcomi", "fcomip", "fucomi", "fucomip"):
                idx = ST_REGS.get(ops[1].reg) if len(ops) >= 2 else (ST_REGS.get(ops[0].reg) if ops else None)
                if idx is None or idx >= depth:
                    return None
                fb_s = f"_f{top - idx}"
                pop_n = 1 if m.endswith("p") else 0
            else:
                pop_n = 1 if m.endswith("p") else 0
                if len(ops) == 0:
                    if depth < 2:
                        return None
                    fb_s = f"_f{top - 1}"
                elif ops[0].type == cx86.X86_OP_REG:
                    idx = ST_REGS.get(ops[0].reg)
                    if idx is None or idx >= depth:
                        return None
                    fb_s = f"_f{top - idx}"
                elif ops[0].type == cx86.X86_OP_MEM:
                    fb_s = _x87_read_mem(ops[0], False)
                    if fb_s is None:
                        return None
                else:
                    return None
            if depth < pop_n:
                return None
            fcom_res = _try_fuse_fcom_fnstsw(ordered_pcs, local_ins, local_labels, flags_live_out, k, promoted_ab=(fa_s, fb_s))
            if fcom_res is None and m in ("fcomi", "fcomip", "fucomi", "fucomip"):
                # Direct fcomi*/fucomi* + [0..2 safe ops] + jcc/setcc/cmovcc
                mids_d = []
                p_pc, p_sz = kpc, ins.size
                for j in range(k + 1, min(k + 4, n_pcs)):
                    jpc = ordered_pcs[j]
                    if jpc != p_pc + p_sz or jpc in local_labels:
                        break
                    jins = local_ins[jpc]
                    jkind, jcc = extract_flag_consumer_cc(jins)
                    if jkind is not None:
                        if not flags_live_out[jpc] and jcc in _FCOMI_CC_MAP:
                            c_stmt = f"double _fa = {fa_s}, _fb = {fb_s}; int _fc = {_FCOMI_CC_MAP[jcc]};"
                            fcom_res = (j, c_stmt, mids_d, jkind, jins)
                        break
                    if jins.mnemonic not in FLAG_PRESERVING_SAFE and jins.mnemonic not in ("fstp", "fst", "fist", "fistp"):
                        break
                    mids_d.append(j)
                    p_pc, p_sz = jpc, jins.size
            if fcom_res is None:
                return None
            fcom_end_k, fcom_stmt, fcom_mids, fcom_kind, fcom_jins = fcom_res
            new_depth = depth - pop_n
            mid_steps = []
            for mid_i in fcom_mids:
                mpc = ordered_pcs[mid_i]
                mins = local_ins[mpc]
                mm = mins.mnemonic
                mops = mins.operands
                if mm in ("fst", "fstp", "fist", "fistp"):
                    if new_depth <= 0:
                        return None
                    mtop = new_depth - 1
                    if mops and mops[0].type == cx86.X86_OP_REG:
                        midx = ST_REGS.get(mops[0].reg)
                        if midx is None or midx >= new_depth:
                            return None
                        if midx != 0:
                            mid_steps.append(("raw", f"_f{mtop - midx} = _f{mtop};"))
                    elif mops and mops[0].type == cx86.X86_OP_MEM:
                        ms = _x87_store_mem(mm, mops[0], f"_f{mtop}")
                        if ms is None:
                            return None
                        mid_steps.append(("raw", ms))
                    else:
                        return None
                    if mm.endswith("p"):
                        new_depth -= 1
                elif mm.startswith("f"):
                    return None
                else:
                    mid_steps.append(("int_dead", mpc))
            if new_depth == 0:
                steps.append(("raw", f"{{ {fcom_stmt}"))
                steps.extend(mid_steps)
                steps.append(("consumer", (fcom_kind, fcom_jins)))
                return (fcom_end_k, max_depth, steps)
            return None
        # 1-instruction x87 diamond (MSVC uint32->double: `jge/jns L_skip; fadd [mem]; L_skip:`)
        elif (m in ("jge", "jns") and ops and ops[0].type == cx86.X86_OP_IMM
              and k + 2 < end_lim and label_in_count is not None):
            tgt = ops[0].imm & 0xFFFFFFFF
            add_pc = ordered_pcs[k + 1]
            after_pc = ordered_pcs[k + 2]
            add_ins = local_ins[add_pc]
            if (add_pc == kpc + ins.size and add_pc not in local_labels
                    and after_pc == tgt and after_pc == add_pc + add_ins.size
                    and label_in_count.get(after_pc, 0) == 1
                    and add_ins.mnemonic == "fadd" and len(add_ins.operands) == 1
                    and add_ins.operands[0].type == cx86.X86_OP_MEM):
                rv = _x87_read_mem(add_ins.operands[0], False)
                if rv is not None:
                    cc_fn = CC_MAP[m[1:]]
                    steps.append(("raw", f"if (!{cc_fn}) {{ _f{top} = (_f{top}) + ({rv}); }}"))
                    prev_pc = add_pc
                    prev_sz = add_ins.size
                    skip_label_ok = after_pc
                    k += 2
                    continue
            return None
        # Safe intervening integer/SSE op
        elif m in _X87_MID_INT:
            steps.append(("int", kpc))
        else:
            return None
        prev_pc = kpc
        prev_sz = ins.size
        k += 1
    return None


def emit_fused_consumer(kind, kins, cond_expr, func_addrs, local_labels):
    """Emit C statement for jcc/setcc/cmovcc given a boolean C condition expression."""
    kops = kins.operands
    if kind == "jcc":
        t = kops[0].imm & 0xFFFFFFFF
        br = f"goto L_{t:08x};" if t in local_labels else branch_target_call(t, func_addrs)
        return f"if ({cond_expr}) {{ {br} }}"
    if kind == "setcc":
        return write_op(kops[0], f"(({cond_expr}) ? 1u : 0u)", 1)
    # cmovcc
    ksz = kops[0].size
    return f"if ({cond_expr}) {{ {write_op(kops[0], read_op(kops[1], ksz), ksz)} }}"


# Instructions that neither read nor write EFLAGS and never transfer control.
FLAG_PRESERVING_SAFE = {
    "mov", "movzx", "movsx", "lea", "nop", "push", "pop",
    "cdq", "cwde", "cbw", "cwd", "not", "bswap",
    "movss", "movsd", "movaps", "movups", "movdqa", "movdqu", "movq", "movd",
    "fld", "fst", "fstp", "fild", "fistp",
    "xorps", "andps", "orps", "addss", "subss", "mulss", "divss",
    "addps", "subps", "mulps", "divps", "cvtsi2ss", "cvttss2si",
    "cvtss2sd", "cvtsd2ss", "shufps", "unpcklps", "unpckhps",
}


_CRT_UNARY_CI = {
    "_CIsqrt": "sqrt", "_CIsin": "sin", "_CIcos": "cos", "_CItan": "tan",
    "_CIasin": "asin", "_CIacos": "acos", "_CIatan": "atan",
    "_CIexp": "exp", "_CIlog": "log", "_CIlog10": "log10",
}
_CRT_BINARY_CI = {
    "_CIpow": "pow", "_CIatan2": "atan2", "_CIfmod": "fmod",
}
_CRT_UNARY_DBL = {
    "floor": "floor", "ceil": "ceil", "sqrt": "sqrt",
    "sin": "sin", "cos": "cos", "tan": "tan", "asin": "asin", "acos": "acos",
}


def emit_inline_iat(sym: str, is_jmp: bool):
    """Inline ultra-hot MSVCR80 math/mem & Interlocked IAT calls directly into lifted C."""
    if "!" not in sym:
        return None
    dll, name = sym.split("!", 1)
    dl = dll.lower()
    off = 4 if is_jmp else 0
    tail = " cpu->esp += 4u; return;" if is_jmp else ""
    if dl.startswith("msvcr"):
        if name in ("memcpy", "memmove"):
            return (f"{{ uint32_t _d = mem_r32(cpu, cpu->esp + {off}u), "
                    f"_s = mem_r32(cpu, cpu->esp + {off+4}u), "
                    f"_n = mem_r32(cpu, cpu->esp + {off+8}u); "
                    f"if (_n && (uint64_t)_d + _n <= cpu->mem_size && (uint64_t)_s + _n <= cpu->mem_size) "
                    f"memmove(_mem + _d, _mem + _s, _n); "
                    f"cpu->eax = _d;{tail} }}")
        if name == "memset":
            return (f"{{ uint32_t _d = mem_r32(cpu, cpu->esp + {off}u), "
                    f"_v = mem_r32(cpu, cpu->esp + {off+4}u), "
                    f"_n = mem_r32(cpu, cpu->esp + {off+8}u); "
                    f"if (_n && (uint64_t)_d + _n <= cpu->mem_size) "
                    f"memset(_mem + _d, (uint8_t)_v, _n); "
                    f"cpu->eax = _d;{tail} }}")
        if name == "memcmp":
            return (f"{{ uint32_t _a = mem_r32(cpu, cpu->esp + {off}u), "
                    f"_b = mem_r32(cpu, cpu->esp + {off+4}u), "
                    f"_n = mem_r32(cpu, cpu->esp + {off+8}u); "
                    f"int _r = (_n && (uint64_t)_a + _n <= cpu->mem_size && (uint64_t)_b + _n <= cpu->mem_size) "
                    f"? memcmp(_mem + _a, _mem + _b, _n) : 0; "
                    f"cpu->eax = (uint32_t)(int32_t)_r;{tail} }}")
        if name == "strlen":
            return (f"{{ uint32_t _s = mem_r32(cpu, cpu->esp + {off}u); "
                    f"cpu->eax = (_s && _s < cpu->mem_size) ? (uint32_t)strlen((const char *)(_mem + _s)) : 0u;{tail} }}")
        if name in _CRT_UNARY_CI:
            fn = _CRT_UNARY_CI[name]
            return f"{{ double *_p = fpu_slot(cpu, 0); *_p = {fn}(*_p);{tail} }}"
        if name in _CRT_BINARY_CI:
            fn = _CRT_BINARY_CI[name]
            return f"{{ double _y = fpu_pop(cpu); double *_p = fpu_slot(cpu, 0); *_p = {fn}(*_p, _y);{tail} }}"
        if name in _CRT_UNARY_DBL:
            fn = _CRT_UNARY_DBL[name]
            return f"{{ double _x = mem_rf64(cpu, cpu->esp + {off}u); fpu_push(cpu, {fn}(_x)); cpu->eax = 0u;{tail} }}"
    elif dl == "kernel32.dll":
        st_pop1 = 8 if is_jmp else 4
        st_pop2 = 12 if is_jmp else 8
        st_pop3 = 16 if is_jmp else 12
        st_pop0 = 4 if is_jmp else 0
        st_ret = " return;" if is_jmp else ""
        if name == "InterlockedIncrement":
            return (f"{{ uint32_t _p = mem_r32(cpu, cpu->esp + {off}u); "
                    f"cpu->eax = _p ? (uint32_t)__sync_add_and_fetch((int32_t *)(_mem + _p), 1) : 1u; "
                    f"cpu->esp += {st_pop1}u;{st_ret} }}")
        if name == "InterlockedDecrement":
            return (f"{{ uint32_t _p = mem_r32(cpu, cpu->esp + {off}u); "
                    f"cpu->eax = _p ? (uint32_t)__sync_sub_and_fetch((int32_t *)(_mem + _p), 1) : 0u; "
                    f"cpu->esp += {st_pop1}u;{st_ret} }}")
        if name == "InterlockedExchange":
            return (f"{{ uint32_t _p = mem_r32(cpu, cpu->esp + {off}u), _v = mem_r32(cpu, cpu->esp + {off+4}u); "
                    f"cpu->eax = _p ? __atomic_exchange_n((uint32_t *)(_mem + _p), _v, __ATOMIC_SEQ_CST) : 0u; "
                    f"cpu->esp += {st_pop2}u;{st_ret} }}")
        if name == "InterlockedExchangeAdd":
            return (f"{{ uint32_t _p = mem_r32(cpu, cpu->esp + {off}u), _v = mem_r32(cpu, cpu->esp + {off+4}u); "
                    f"cpu->eax = _p ? (uint32_t)__sync_fetch_and_add((int32_t *)(_mem + _p), (int32_t)_v) : 0u; "
                    f"cpu->esp += {st_pop2}u;{st_ret} }}")
        if name == "InterlockedCompareExchange":
            return (f"{{ uint32_t _p = mem_r32(cpu, cpu->esp + {off}u), "
                    f"_xchg = mem_r32(cpu, cpu->esp + {off+4}u), _cmp = mem_r32(cpu, cpu->esp + {off+8}u); "
                    f"cpu->eax = _p ? __sync_val_compare_and_swap((uint32_t *)(_mem + _p), _cmp, _xchg) : 0u; "
                    f"cpu->esp += {st_pop3}u;{st_ret} }}")
        if name == "EnterCriticalSection":
            return (f"{{ recomp_cs_enter(mem_r32(cpu, cpu->esp + {off}u)); "
                    f"cpu->eax = 0u; cpu->esp += {st_pop1}u;{st_ret} }}")
        if name == "LeaveCriticalSection":
            return (f"{{ recomp_cs_leave(mem_r32(cpu, cpu->esp + {off}u)); "
                    f"cpu->eax = 0u; cpu->esp += {st_pop1}u;{st_ret} }}")
        if name == "TlsGetValue":
            return (f"{{ cpu->eax = recomp_tls_get(mem_r32(cpu, cpu->esp + {off}u)); "
                    f"cpu->esp += {st_pop1}u;{st_ret} }}")
        if name == "GetCurrentThreadId":
            return f"{{ cpu->eax = recomp_cur_tid(); cpu->esp += {st_pop0}u;{st_ret} }}"
    return None


def lift_instruction(ins, func_addrs, local_labels, switch_targets, iat, unimpl_counts, flags_dead=False, thunk_iat=None, inline_leaf=None, static_inline_leaves=None, direct_noret_funcs=None):
    mnem = ins.mnemonic
    ops = ins.operands
    pc = ins.address
    next_pc = pc + ins.size

    # Keep Havok hkCpuJobThreadPool single-threaded (m_numThreads = 0) while SC2's
    # own render/culling/animation worker pool runs multi-core (4 threads on PS4 Jaguar).
    if pc == 0x00c057dd and mnem == "sub":
        return "cpu->eax = 0u; /* Keep Havok hkCpuJobThreadPool single-threaded (0 workers); SC2 render pool stays multi-core */"

    # Handle REP / REPNE / LOCK prefixes from ins.prefix
    rep_prefix = None
    is_lock = False
    if mnem.startswith("rep "):
        rep_prefix = "rep"
        mnem = mnem[4:]
    elif mnem.startswith("repe "):
        rep_prefix = "repe"
        mnem = mnem[5:]
    elif mnem.startswith("repne "):
        rep_prefix = "repne"
        mnem = mnem[6:]
    elif mnem.startswith("lock "):
        is_lock = True
        mnem = mnem[5:]

    def branch_to(target: int) -> str:
        if target in local_labels:
            return f"goto L_{target:08x};"
        return branch_target_call(target, func_addrs)

    # ---- NOP / INT3 / WAIT ----
    if mnem in ("nop", "fwait", "wait", "fnop"):
        return "/* nop */"
    if mnem == "int3":
        return f"recomp_unimplemented(cpu, 0x{pc:08x}u, \"int3\"); return;"

    # ---- Control flow ----
    if mnem in ("ret", "retn"):
        if ops and ops[0].type == cx86.X86_OP_IMM:
            imm = ops[0].imm & 0xFFFF
            return f"cpu->esp += {4 + imm}u; return;"
        return "cpu->esp += 4u; return;"

    if mnem == "leave":
        return "cpu->esp = cpu->ebp; cpu->ebp = pop32(cpu);"

    if mnem == "call":
        if ops[0].type == cx86.X86_OP_IMM:
            t = ops[0].imm & 0xFFFFFFFF
            if t == next_pc:
                return f"push32(cpu, 0x{next_pc:08x}u);"
            if thunk_iat and t in thunk_iat:
                inl = emit_inline_iat(thunk_iat[t], is_jmp=False)
                if inl is not None:
                    return inl
            if inline_leaf and flags_dead and t in inline_leaf:
                return inline_leaf[t]
            if static_inline_leaves and t in static_inline_leaves:
                if static_inline_leaves[t]:
                    return f"cpu->esp -= 4u; inl_fn_{t:08x}(cpu, _mem);"
                return f"push32(cpu, 0x{next_pc:08x}u); inl_fn_{t:08x}(cpu, _mem);"
            if t in func_addrs and t not in HOOKED_TARGETS:
                if direct_noret_funcs and t in direct_noret_funcs:
                    return f"cpu->esp -= 4u; fn_{t:08x}(cpu, _mem);"
                return f"push32(cpu, 0x{next_pc:08x}u); fn_{t:08x}(cpu, _mem);"
            return f"push32(cpu, 0x{next_pc:08x}u); recomp_call(cpu, 0x{t:08x}u);"
        if (
            ops[0].type == cx86.X86_OP_MEM
            and ops[0].mem.base == 0
            and ops[0].mem.index == 0
        ):
            ea = ops[0].mem.disp & 0xFFFFFFFF
            if ea in iat:
                inl = emit_inline_iat(iat[ea], is_jmp=False)
                if inl is not None:
                    return inl
            if ea in DEVIRT_MEM_CALLS:
                dt = DEVIRT_MEM_CALLS[ea]
                return f"cpu->esp -= 4u; inl_fn_{dt:08x}(cpu, _mem);"
        target_expr = read_op(ops[0], 4)
        return f"{{ uint32_t _t = {target_expr}; push32(cpu, 0x{next_pc:08x}u); recomp_call(cpu, _t); }}"

    if mnem == "jmp":
        if ops[0].type == cx86.X86_OP_IMM:
            t = ops[0].imm & 0xFFFFFFFF
            return branch_to(t)
        # IAT thunk?
        if (
            ops[0].type == cx86.X86_OP_MEM
            and ops[0].mem.base == 0
            and ops[0].mem.index == 0
            and (ops[0].mem.disp & 0xFFFFFFFF) in iat
        ):
            ea = ops[0].mem.disp & 0xFFFFFFFF
            inl = emit_inline_iat(iat[ea], is_jmp=True)
            if inl is not None:
                return inl
            return f"recomp_call(cpu, mem_r32(cpu, 0x{ea:08x}u)); return;"
        # Switch / indirect jump
        target_expr = read_op(ops[0], 4)
        tgts = switch_targets.get(pc, [])
        if tgts:
            cases = " ".join(
                f"case 0x{t:08x}u: goto L_{t:08x};"
                for t in sorted(set(tgts))
                if t in local_labels
            )
            return f"{{ uint32_t _jt = {target_expr}; switch (_jt) {{ {cases} default: recomp_call(cpu, _jt); return; }} }}"
        return f"{{ uint32_t _jt = {target_expr}; recomp_call(cpu, _jt); return; }}"

    if mnem.startswith("j") and mnem[1:] in CC_MAP:
        cond = CC_MAP[mnem[1:]]
        t = ops[0].imm & 0xFFFFFFFF
        return f"if ({cond}) {{ {branch_to(t)} }}"

    if mnem == "jecxz":
        t = ops[0].imm & 0xFFFFFFFF
        return f"if (cpu->ecx == 0u) {{ {branch_to(t)} }}"
    if mnem == "loop":
        t = ops[0].imm & 0xFFFFFFFF
        return f"if (--cpu->ecx != 0u) {{ {branch_to(t)} }}"
    if mnem in ("loope", "loopz"):
        t = ops[0].imm & 0xFFFFFFFF
        return f"if (--cpu->ecx != 0u && cc_e(cpu)) {{ {branch_to(t)} }}"
    if mnem in ("loopne", "loopnz"):
        t = ops[0].imm & 0xFFFFFFFF
        return f"if (--cpu->ecx != 0u && cc_ne(cpu)) {{ {branch_to(t)} }}"

    # ---- Data movement ----
    if mnem == "mov":
        return write_op(ops[0], read_op(ops[1], ops[0].size), ops[0].size)
    if mnem == "movzx":
        return write_op(ops[0], read_op(ops[1], ops[1].size), ops[0].size)
    if mnem == "movsx":
        src = read_op(ops[1], ops[1].size)
        if ops[1].size == 1:
            return write_op(ops[0], f"(uint32_t)(int32_t)(int8_t)({src})", ops[0].size)
        if ops[1].size == 2:
            return write_op(ops[0], f"(uint32_t)(int32_t)(int16_t)({src})", ops[0].size)
    if mnem == "lea":
        return write_op(ops[0], mem_addr_expr(ops[1]), ops[0].size)
    if mnem == "xchg":
        sz = ops[0].size
        ty = {1: "uint8_t", 2: "uint16_t", 4: "uint32_t"}[sz]
        if ops[0].type == cx86.X86_OP_MEM:
            return f"{{ uint32_t _addr = {mem_addr_expr(ops[0])}; {ty} _b = {read_op(ops[1], sz)}; {ty} _old = __atomic_exchange_n((volatile {ty} *)(cpu->mem + _addr), _b, __ATOMIC_SEQ_CST); {write_op(ops[1], '_old', sz)} }}"
        if ops[1].type == cx86.X86_OP_MEM:
            return f"{{ uint32_t _addr = {mem_addr_expr(ops[1])}; {ty} _a = {read_op(ops[0], sz)}; {ty} _old = __atomic_exchange_n((volatile {ty} *)(cpu->mem + _addr), _a, __ATOMIC_SEQ_CST); {write_op(ops[0], '_old', sz)} }}"
        return f"{{ {ty} _a = {read_op(ops[0], sz)}; {ty} _b = {read_op(ops[1], sz)}; {write_op(ops[0], '_b', sz)} {write_op(ops[1], '_a', sz)} }}"
    if mnem == "bswap":
        r = REG32[ops[0].reg]
        return f"{r} = __builtin_bswap32({r});"

    if mnem == "push":
        if ops[0].size == 2:
            return f"push16(cpu, (uint16_t)({read_op(ops[0], 2)}));"
        return f"push32(cpu, (uint32_t)({read_op(ops[0], 4)}));"
    if mnem == "pop":
        if ops[0].size == 2:
            return write_op(ops[0], "pop16(cpu)", 2)
        return write_op(ops[0], "pop32(cpu)", 4)
    if mnem == "pushfd":
        return "push32(cpu, cpu->eflags);"
    if mnem == "popfd":
        return "cpu->eflags = pop32(cpu);"
    if mnem == "pushal" or mnem == "pushad":
        return "{ uint32_t _sp = cpu->esp; push32(cpu, cpu->eax); push32(cpu, cpu->ecx); push32(cpu, cpu->edx); push32(cpu, cpu->ebx); push32(cpu, _sp); push32(cpu, cpu->ebp); push32(cpu, cpu->esi); push32(cpu, cpu->edi); }"
    if mnem == "popal" or mnem == "popad":
        return "{ cpu->edi = pop32(cpu); cpu->esi = pop32(cpu); cpu->ebp = pop32(cpu); (void)pop32(cpu); cpu->ebx = pop32(cpu); cpu->edx = pop32(cpu); cpu->ecx = pop32(cpu); cpu->eax = pop32(cpu); }"

    # ---- Sign extension ----
    if mnem == "cdq":
        return "cpu->edx = ((int32_t)cpu->eax < 0) ? 0xFFFFFFFFu : 0u;"
    if mnem == "cwde":
        return "cpu->eax = (uint32_t)(int32_t)(int16_t)r16(cpu->eax);"
    if mnem == "cbw":
        return "w16(&cpu->eax, (uint16_t)(int16_t)(int8_t)r8_lo(cpu->eax));"
    if mnem == "cwd":
        return "w16(&cpu->edx, ((int16_t)r16(cpu->eax) < 0) ? 0xFFFFu : 0u);"

    # ---- SETcc / CMOVcc ----
    if mnem.startswith("set") and mnem[3:] in CC_MAP:
        return write_op(ops[0], f"({CC_MAP[mnem[3:]]} ? 1u : 0u)", 1)
    if mnem.startswith("cmov") and mnem[4:] in CC_MAP:
        return f"if ({CC_MAP[mnem[4:]]}) {{ {write_op(ops[0], read_op(ops[1], ops[0].size), ops[0].size)} }}"

    if is_lock and len(ops) >= 1 and ops[0].type == cx86.X86_OP_MEM and mnem in ("inc", "dec", "add", "sub", "and", "or", "xor"):
        sz = ops[0].size
        ty = {1: "uint8_t", 2: "uint16_t", 4: "uint32_t"}[sz]
        if mnem == "inc":
            return f"{{ uint32_t _a = {mem_addr_expr(ops[0])}; {ty} _d = __atomic_fetch_add((volatile {ty} *)(cpu->mem + _a), ({ty})1u, __ATOMIC_SEQ_CST); (void)op_inc{sz*8}(cpu, _d); }}"
        if mnem == "dec":
            return f"{{ uint32_t _a = {mem_addr_expr(ops[0])}; {ty} _d = __atomic_fetch_sub((volatile {ty} *)(cpu->mem + _a), ({ty})1u, __ATOMIC_SEQ_CST); (void)op_dec{sz*8}(cpu, _d); }}"
        rhs = read_op(ops[1], sz)
        if mnem == "add":
            return f"{{ uint32_t _a = {mem_addr_expr(ops[0])}; {ty} _s = {rhs}; {ty} _d = __atomic_fetch_add((volatile {ty} *)(cpu->mem + _a), _s, __ATOMIC_SEQ_CST); (void)op_add{sz*8}(cpu, _d, _s, 0u); }}"
        if mnem == "sub":
            return f"{{ uint32_t _a = {mem_addr_expr(ops[0])}; {ty} _s = {rhs}; {ty} _d = __atomic_fetch_sub((volatile {ty} *)(cpu->mem + _a), _s, __ATOMIC_SEQ_CST); (void)op_sub{sz*8}(cpu, _d, _s, 0u); }}"
        if mnem == "and":
            return f"{{ uint32_t _a = {mem_addr_expr(ops[0])}; {ty} _s = {rhs}; {ty} _d = __atomic_fetch_and((volatile {ty} *)(cpu->mem + _a), _s, __ATOMIC_SEQ_CST); set_flags_logic{sz*8}(cpu, ({ty})(_d & _s)); }}"
        if mnem == "or":
            return f"{{ uint32_t _a = {mem_addr_expr(ops[0])}; {ty} _s = {rhs}; {ty} _d = __atomic_fetch_or((volatile {ty} *)(cpu->mem + _a), _s, __ATOMIC_SEQ_CST); set_flags_logic{sz*8}(cpu, ({ty})(_d | _s)); }}"
        if mnem == "xor":
            return f"{{ uint32_t _a = {mem_addr_expr(ops[0])}; {ty} _s = {rhs}; {ty} _d = __atomic_fetch_xor((volatile {ty} *)(cpu->mem + _a), _s, __ATOMIC_SEQ_CST); set_flags_logic{sz*8}(cpu, ({ty})(_d ^ _s)); }}"

    # ---- Arithmetic & Logic ----
    if mnem in ("add", "adc", "sub", "sbb"):
        sz = ops[0].size
        is_add = mnem in ("add", "adc")
        use_c = mnem in ("adc", "sbb")
        rhs = read_op(ops[1], sz)
        if flags_dead and not use_c:
            c_op = "+" if is_add else "-"
            return rmw_op(ops[0], lambda lhs: f"(({lhs}) {c_op} ({rhs}))", sz)
        fn = ("op_add" if is_add else "op_sub") + str(sz * 8)
        c_arg = "((cpu->eflags & EFLAGS_CF) ? 1u : 0u)" if use_c else "0u"
        return rmw_op(ops[0], lambda lhs: f"{fn}(cpu, {lhs}, {rhs}, {c_arg})", sz)

    if mnem == "cmp":
        if flags_dead:
            return "/* dead cmp */"
        sz = ops[0].size
        fn = f"op_sub{sz * 8}"
        return f"(void){fn}(cpu, {read_op(ops[0], sz)}, {read_op(ops[1], sz)}, 0u);"

    if mnem in ("inc", "dec"):
        sz = ops[0].size
        if flags_dead:
            c_op = "+" if mnem == "inc" else "-"
            return rmw_op(ops[0], lambda lhs: f"(({lhs}) {c_op} 1u)", sz)
        fn = f"op_{mnem}{sz * 8}"
        return rmw_op(ops[0], lambda lhs: f"{fn}(cpu, {lhs})", sz)

    if mnem == "neg":
        sz = ops[0].size
        if flags_dead:
            return rmw_op(ops[0], lambda lhs: f"(0u - ({lhs}))", sz)
        fn = f"op_sub{sz * 8}"
        return rmw_op(ops[0], lambda lhs: f"{fn}(cpu, 0u, {lhs}, 0u)", sz)

    if mnem == "not":
        sz = ops[0].size
        return rmw_op(ops[0], lambda lhs: f"(~({lhs}))", sz)

    if mnem in ("and", "or", "xor"):
        sz = ops[0].size
        c_op = {"and": "&", "or": "|", "xor": "^"}[mnem]
        ty = {1: "uint8_t", 2: "uint16_t", 4: "uint32_t"}[sz]
        rhs = read_op(ops[1], sz)
        # Fast path for xor reg, reg
        if mnem == "xor" and ops[0].type == cx86.X86_OP_REG and ops[1].type == cx86.X86_OP_REG and ops[0].reg == ops[1].reg:
            if flags_dead:
                return write_op(ops[0], '0u', sz)
            return f"{write_op(ops[0], '0u', sz)} set_flags_logic{sz*8}(cpu, 0u);"
        if flags_dead:
            return rmw_op(ops[0], lambda lhs: f"(({lhs}) {c_op} ({rhs}))", sz)
        return f"{{ {ty} _r = ({ty})({read_op(ops[0], sz)} {c_op} {rhs}); {write_op(ops[0], '_r', sz)} set_flags_logic{sz*8}(cpu, _r); }}"

    if mnem == "test":
        if flags_dead:
            return "/* dead test */"
        sz = ops[0].size
        ty = {1: "uint8_t", 2: "uint16_t", 4: "uint32_t"}[sz]
        return f"set_flags_logic{sz*8}(cpu, ({ty})({read_op(ops[0], sz)} & {read_op(ops[1], sz)}));"

    # ---- Shifts & rotates ----
    if mnem in ("shl", "sal", "shr", "sar", "rol", "ror"):
        sz = ops[0].size
        opn = "shl" if mnem == "sal" else mnem
        cnt = read_op(ops[1], 1) if len(ops) > 1 else "1u"
        if flags_dead and sz == 4 and opn in ("shl", "shr", "sar"):
            if opn == "shl":
                return rmw_op(ops[0], lambda lhs: f"((uint32_t)({lhs}) << ((uint8_t)({cnt}) & 31u))", 4)
            if opn == "shr":
                return rmw_op(ops[0], lambda lhs: f"((uint32_t)({lhs}) >> ((uint8_t)({cnt}) & 31u))", 4)
            return rmw_op(ops[0], lambda lhs: f"((uint32_t)((int32_t)({lhs}) >> ((uint8_t)({cnt}) & 31u)))", 4)
        if opn in ("rol", "ror") and sz == 2:
            # 16-bit rotate fallback
            return f"{{ uint16_t _v = {read_op(ops[0], 2)}; uint8_t _c = (uint8_t)({cnt}) & 15u; if (_c) {{ _v = (uint16_t)({'(_v << _c) | (_v >> (16u - _c))' if opn=='rol' else '(_v >> _c) | (_v << (16u - _c))'}); }} {write_op(ops[0], '_v', 2)} }}"
        fn = f"op_{opn}{sz * 8}"
        return rmw_op(ops[0], lambda lhs: f"{fn}(cpu, {lhs}, (uint8_t)({cnt}))", sz)

    if mnem in ("shld", "shrd"):
        cnt = read_op(ops[2], 1)
        src = read_op(ops[1], 4)
        return rmw_op(ops[0], lambda lhs: f"op_{mnem}32(cpu, {lhs}, {src}, (uint8_t)({cnt}))", 4)

    # ---- Multiply / Divide ----
    if mnem == "imul":
        if len(ops) == 1:
            sz = ops[0].size
            src = read_op(ops[0], sz)
            if sz == 4:
                if flags_dead:
                    return f"{{ int64_t _p = (int64_t)(int32_t)cpu->eax * (int64_t)(int32_t)({src}); cpu->eax = (uint32_t)_p; cpu->edx = (uint32_t)((uint64_t)_p >> 32); }}"
                return f"{{ int64_t _p = (int64_t)(int32_t)cpu->eax * (int64_t)(int32_t)({src}); cpu->eax = (uint32_t)_p; cpu->edx = (uint32_t)((uint64_t)_p >> 32); int _ov = (_p != (int64_t)(int32_t)cpu->eax); cpu->eflags = (cpu->eflags & ~(EFLAGS_CF|EFLAGS_OF)) | (_ov ? (EFLAGS_CF|EFLAGS_OF) : 0u); }}"
            if sz == 2:
                return f"{{ int32_t _p = (int32_t)(int16_t)r16(cpu->eax) * (int32_t)(int16_t)({src}); w16(&cpu->eax, (uint16_t)_p); w16(&cpu->edx, (uint16_t)((uint32_t)_p >> 16)); }}"
            if sz == 1:
                return f"{{ int16_t _p = (int16_t)(int8_t)r8_lo(cpu->eax) * (int16_t)(int8_t)({src}); w16(&cpu->eax, (uint16_t)_p); }}"
        elif len(ops) == 2:
            sz = ops[0].size
            if sz == 4:
                if flags_dead:
                    return write_op(ops[0], f"(uint32_t)((uint32_t)({read_op(ops[0], 4)}) * (uint32_t)({read_op(ops[1], 4)}))", 4)
                return f"{{ int64_t _p = (int64_t)(int32_t)({read_op(ops[0], 4)}) * (int64_t)(int32_t)({read_op(ops[1], 4)}); uint32_t _r = (uint32_t)_p; {write_op(ops[0], '_r', 4)} int _ov = (_p != (int64_t)(int32_t)_r); cpu->eflags = (cpu->eflags & ~(EFLAGS_CF|EFLAGS_OF)) | (_ov ? (EFLAGS_CF|EFLAGS_OF) : 0u); }}"
            if sz == 2:
                return f"{{ int32_t _p = (int32_t)(int16_t)({read_op(ops[0], 2)}) * (int32_t)(int16_t)({read_op(ops[1], 2)}); {write_op(ops[0], '(uint16_t)_p', 2)} }}"
        elif len(ops) == 3:
            sz = ops[0].size
            if sz == 4:
                if flags_dead:
                    return write_op(ops[0], f"(uint32_t)((uint32_t)({read_op(ops[1], 4)}) * (uint32_t)({read_op(ops[2], 4)}))", 4)
                return f"{{ int64_t _p = (int64_t)(int32_t)({read_op(ops[1], 4)}) * (int64_t)(int32_t)({read_op(ops[2], 4)}); uint32_t _r = (uint32_t)_p; {write_op(ops[0], '_r', 4)} int _ov = (_p != (int64_t)(int32_t)_r); cpu->eflags = (cpu->eflags & ~(EFLAGS_CF|EFLAGS_OF)) | (_ov ? (EFLAGS_CF|EFLAGS_OF) : 0u); }}"
            if sz == 2:
                return f"{{ int32_t _p = (int32_t)(int16_t)({read_op(ops[1], 2)}) * (int32_t)(int16_t)({read_op(ops[2], 2)}); {write_op(ops[0], '(uint16_t)_p', 2)} }}"

    if mnem == "mul":
        sz = ops[0].size
        src = read_op(ops[0], sz)
        if sz == 4:
            return f"{{ uint64_t _p = (uint64_t)cpu->eax * (uint64_t)({src}); cpu->eax = (uint32_t)_p; cpu->edx = (uint32_t)(_p >> 32); cpu->eflags = (cpu->eflags & ~(EFLAGS_CF|EFLAGS_OF)) | (cpu->edx ? (EFLAGS_CF|EFLAGS_OF) : 0u); }}"
        if sz == 2:
            return f"{{ uint32_t _p = (uint32_t)r16(cpu->eax) * (uint32_t)({src}); w16(&cpu->eax, (uint16_t)_p); w16(&cpu->edx, (uint16_t)(_p >> 16)); }}"
        if sz == 1:
            return f"{{ uint16_t _p = (uint16_t)r8_lo(cpu->eax) * (uint16_t)({src}); w16(&cpu->eax, _p); }}"

    if mnem == "idiv":
        sz = ops[0].size
        src = read_op(ops[0], sz)
        if sz == 4:
            return f"{{ int64_t _num = ((int64_t)(int32_t)cpu->edx << 32) | (uint64_t)cpu->eax; int32_t _den = (int32_t)({src}); cpu->eax = (uint32_t)(int32_t)(_num / _den); cpu->edx = (uint32_t)(int32_t)(_num % _den); }}"
        if sz == 2:
            return f"{{ int32_t _num = ((int32_t)(int16_t)r16(cpu->edx) << 16) | (uint32_t)r16(cpu->eax); int16_t _den = (int16_t)({src}); w16(&cpu->eax, (uint16_t)(int16_t)(_num / _den)); w16(&cpu->edx, (uint16_t)(int16_t)(_num % _den)); }}"
        if sz == 1:
            return f"{{ int16_t _num = (int16_t)r16(cpu->eax); int8_t _den = (int8_t)({src}); w8_lo(&cpu->eax, (uint8_t)(int8_t)(_num / _den)); w8_hi(&cpu->eax, (uint8_t)(int8_t)(_num % _den)); }}"

    if mnem == "div":
        sz = ops[0].size
        src = read_op(ops[0], sz)
        if sz == 4:
            return f"{{ uint64_t _num = ((uint64_t)cpu->edx << 32) | (uint64_t)cpu->eax; uint32_t _den = (uint32_t)({src}); cpu->eax = (uint32_t)(_num / _den); cpu->edx = (uint32_t)(_num % _den); }}"
        if sz == 2:
            return f"{{ uint32_t _num = ((uint32_t)r16(cpu->edx) << 16) | (uint32_t)r16(cpu->eax); uint16_t _den = (uint16_t)({src}); w16(&cpu->eax, (uint16_t)(_num / _den)); w16(&cpu->edx, (uint16_t)(_num % _den)); }}"
        if sz == 1:
            return f"{{ uint16_t _num = r16(cpu->eax); uint8_t _den = (uint8_t)({src}); w8_lo(&cpu->eax, (uint8_t)(_num / _den)); w8_hi(&cpu->eax, (uint8_t)(_num % _den)); }}"

    # ---- Bit ops ----
    if mnem in ("bt", "bts", "btr", "btc"):
        bit = f"({read_op(ops[1], 4)} & 31u)"
        if mnem == "bt":
            return f"{{ uint32_t _v = {read_op(ops[0], 4)}; cpu->eflags = (cpu->eflags & ~EFLAGS_CF) | (((_v >> {bit}) & 1u) ? EFLAGS_CF : 0u); }}"
        op_s = {"bts": "|", "btr": "& ~", "btc": "^"}[mnem]
        return f"{{ uint32_t _b = {bit}; uint32_t _v = {read_op(ops[0], 4)}; cpu->eflags = (cpu->eflags & ~EFLAGS_CF) | (((_v >> _b) & 1u) ? EFLAGS_CF : 0u); {write_op(ops[0], f'(_v {op_s}(1u << _b))', 4)} }}"
    if mnem == "bsf":
        return f"{{ uint32_t _v = {read_op(ops[1], 4)}; if (_v == 0) cpu->eflags |= EFLAGS_ZF; else {{ cpu->eflags &= ~EFLAGS_ZF; {write_op(ops[0], '(uint32_t)__builtin_ctz(_v)', 4)} }} }}"
    if mnem == "bsr":
        return f"{{ uint32_t _v = {read_op(ops[1], 4)}; if (_v == 0) cpu->eflags |= EFLAGS_ZF; else {{ cpu->eflags &= ~EFLAGS_ZF; {write_op(ops[0], '(uint32_t)(31 - __builtin_clz(_v))', 4)} }} }}"

    # ---- Flags ----
    if mnem == "clc": return "cpu->eflags &= ~EFLAGS_CF;"
    if mnem == "stc": return "cpu->eflags |= EFLAGS_CF;"
    if mnem == "cmc": return "cpu->eflags ^= EFLAGS_CF;"
    if mnem == "cld": return "cpu->eflags &= ~EFLAGS_DF;"
    if mnem == "std": return "cpu->eflags |= EFLAGS_DF;"
    if mnem == "sahf":
        return "cpu->eflags = (cpu->eflags & ~0xD5u) | ((uint32_t)r8_hi(cpu->eax) & 0xD5u);"
    if mnem == "lahf":
        return "w8_hi(&cpu->eax, (uint8_t)((cpu->eflags & 0xD5u) | 0x02u));"

    # ---- String instructions ----
    if mnem in ("movsb", "movsw", "movsd") and not ops:
        sz = {"movsb": 1, "movsw": 2, "movsd": 4}[mnem]
        rfn, wfn = {1: ("mem_r8", "mem_w8"), 2: ("mem_r16", "mem_w16"), 4: ("mem_r32", "mem_w32")}[sz]
        step = f"int32_t _d = (cpu->eflags & EFLAGS_DF) ? -{sz} : {sz};"
        body = f"{wfn}(cpu, cpu->edi, {rfn}(cpu, cpu->esi)); cpu->esi += (uint32_t)_d; cpu->edi += (uint32_t)_d;"
        if rep_prefix:
            return (f"{{ uint32_t _n = cpu->ecx * {sz}u; "
                    f"if (__builtin_expect(!(cpu->eflags & EFLAGS_DF) && (cpu->edi >= cpu->esi + _n || cpu->esi >= cpu->edi + _n), 1)) {{ "
                    f"if (_n) memcpy(_mem + cpu->edi, _mem + cpu->esi, _n); "
                    f"cpu->esi += _n; cpu->edi += _n; cpu->ecx = 0u; "
                    f"}} else {{ {step} while (cpu->ecx) {{ {body} cpu->ecx--; }} }} }}")
        return f"{{ {step} {body} }}"

    if mnem in ("stosb", "stosw", "stosd"):
        sz = {"stosb": 1, "stosw": 2, "stosd": 4}[mnem]
        wfn = {1: "mem_w8", 2: "mem_w16", 4: "mem_w32"}[sz]
        val = {1: "r8_lo(cpu->eax)", 2: "r16(cpu->eax)", 4: "cpu->eax"}[sz]
        step = f"int32_t _d = (cpu->eflags & EFLAGS_DF) ? -{sz} : {sz};"
        body = f"{wfn}(cpu, cpu->edi, {val}); cpu->edi += (uint32_t)_d;"
        if rep_prefix:
            if sz == 1:
                return (f"{{ if (__builtin_expect(!(cpu->eflags & EFLAGS_DF), 1)) {{ "
                        f"if (cpu->ecx) memset(_mem + cpu->edi, (uint8_t)cpu->eax, cpu->ecx); "
                        f"cpu->edi += cpu->ecx; cpu->ecx = 0u; "
                        f"}} else {{ {step} while (cpu->ecx) {{ {body} cpu->ecx--; }} }} }}")
            if sz == 4:
                return (f"{{ if (__builtin_expect(!(cpu->eflags & EFLAGS_DF) && cpu->eax == 0u, 1)) {{ "
                        f"uint32_t _n = cpu->ecx * 4u; if (_n) memset(_mem + cpu->edi, 0, _n); "
                        f"cpu->edi += _n; cpu->ecx = 0u; "
                        f"}} else {{ {step} while (cpu->ecx) {{ {body} cpu->ecx--; }} }} }}")
            return f"{{ {step} while (cpu->ecx) {{ {body} cpu->ecx--; }} }}"
        return f"{{ {step} {body} }}"

    if mnem in ("lodsb", "lodsw", "lodsd"):
        sz = {"lodsb": 1, "lodsw": 2, "lodsd": 4}[mnem]
        step = f"int32_t _d = (cpu->eflags & EFLAGS_DF) ? -{sz} : {sz};"
        if sz == 1:
            body = "w8_lo(&cpu->eax, mem_r8(cpu, cpu->esi)); cpu->esi += (uint32_t)_d;"
        elif sz == 2:
            body = "w16(&cpu->eax, mem_r16(cpu, cpu->esi)); cpu->esi += (uint32_t)_d;"
        else:
            body = "cpu->eax = mem_r32(cpu, cpu->esi); cpu->esi += (uint32_t)_d;"
        if rep_prefix:
            return f"{{ {step} while (cpu->ecx) {{ {body} cpu->ecx--; }} }}"
        return f"{{ {step} {body} }}"

    if mnem in ("scasb", "scasw", "scasd"):
        sz = {"scasb": 1, "scasw": 2, "scasd": 4}[mnem]
        rfn = {1: "mem_r8", 2: "mem_r16", 4: "mem_r32"}[sz]
        sfn = f"op_sub{sz * 8}"
        val = {1: "r8_lo(cpu->eax)", 2: "r16(cpu->eax)", 4: "cpu->eax"}[sz]
        step = f"int32_t _d = (cpu->eflags & EFLAGS_DF) ? -{sz} : {sz};"
        body = f"(void){sfn}(cpu, {val}, {rfn}(cpu, cpu->edi), 0u); cpu->edi += (uint32_t)_d;"
        if rep_prefix == "repne":
            return f"{{ {step} while (cpu->ecx) {{ {body} cpu->ecx--; if (cc_e(cpu)) break; }} }}"
        if rep_prefix in ("rep", "repe"):
            return f"{{ {step} while (cpu->ecx) {{ {body} cpu->ecx--; if (cc_ne(cpu)) break; }} }}"
        return f"{{ {step} {body} }}"

    if mnem in ("cmpsb", "cmpsw", "cmpsd") and not ops:
        sz = {"cmpsb": 1, "cmpsw": 2, "cmpsd": 4}[mnem]
        rfn = {1: "mem_r8", 2: "mem_r16", 4: "mem_r32"}[sz]
        sfn = f"op_sub{sz * 8}"
        step = f"int32_t _d = (cpu->eflags & EFLAGS_DF) ? -{sz} : {sz};"
        body = f"(void){sfn}(cpu, {rfn}(cpu, cpu->esi), {rfn}(cpu, cpu->edi), 0u); cpu->esi += (uint32_t)_d; cpu->edi += (uint32_t)_d;"
        if rep_prefix == "repne":
            return f"{{ {step} while (cpu->ecx) {{ {body} cpu->ecx--; if (cc_e(cpu)) break; }} }}"
        if rep_prefix in ("rep", "repe"):
            return f"{{ {step} while (cpu->ecx) {{ {body} cpu->ecx--; if (cc_ne(cpu)) break; }} }}"
        return f"{{ {step} {body} }}"

    # ---- x87 FPU ----
    def fpu_read_mem(op, is_int=False) -> str:
        ea = mem_addr_fast(op)
        if is_int:
            if op.size == 2: return f"(double)(int16_t)mem_r16(cpu, {ea})"
            if op.size == 4: return f"(double)(int32_t)mem_r32(cpu, {ea})"
            if op.size == 8: return f"(double)(int64_t)mem_r64(cpu, {ea})"
        else:
            if op.size == 4: return f"(double)mem_rf32(cpu, {ea})"
            if op.size == 8: return f"mem_rf64(cpu, {ea})"
        raise ValueError(f"Unsupported fpu mem size {op.size} int={is_int}")

    if mnem == "fld":
        if ops[0].type == cx86.X86_OP_REG:
            return f"fpu_push(cpu, *fpu_slot(cpu, {ST_REGS[ops[0].reg]}));"
        return f"fpu_push(cpu, {fpu_read_mem(ops[0], False)});"
    if mnem == "fild":
        return f"fpu_push(cpu, {fpu_read_mem(ops[0], True)});"
    if mnem == "fldz": return "fpu_push(cpu, 0.0);"
    if mnem == "fld1": return "fpu_push(cpu, 1.0);"
    if mnem == "fldl2e": return "fpu_push(cpu, 1.44269504088896340736);"
    if mnem == "fldlg2": return "fpu_push(cpu, 0.30102999566398119521);"
    if mnem == "fldpi": return "fpu_push(cpu, 3.14159265358979323846);"
    if mnem == "fldln2": return "fpu_push(cpu, 0.69314718055994530942);"
    if mnem == "fldl2t": return "fpu_push(cpu, 3.32192809488736234787);"

    if mnem in ("fst", "fstp"):
        pop_s = " fpu_pop(cpu);" if mnem == "fstp" else ""
        if ops[0].type == cx86.X86_OP_REG:
            idx = ST_REGS[ops[0].reg]
            if mnem == "fstp":
                if idx == 0:
                    return "fpu_pop(cpu);"
                return f"{{ double _v = *fpu_slot(cpu, 0); *fpu_slot(cpu, {idx}) = _v; fpu_pop(cpu); }}"
            return f"*fpu_slot(cpu, {idx}) = *fpu_slot(cpu, 0);"
        ea = mem_addr_fast(ops[0])
        if ops[0].size == 4:
            return f"mem_wf32(cpu, {ea}, (float)(*fpu_slot(cpu, 0)));{pop_s}"
        if ops[0].size == 8:
            return f"mem_wf64(cpu, {ea}, *fpu_slot(cpu, 0));{pop_s}"

    if mnem in ("fist", "fistp"):
        pop_s = " fpu_pop(cpu);" if mnem == "fistp" else ""
        ea = mem_addr_fast(ops[0])
        if ops[0].size == 2:
            return f"mem_w16(cpu, {ea}, (uint16_t)(int16_t)fpu_round_int(cpu, *fpu_slot(cpu, 0)));{pop_s}"
        if ops[0].size == 4:
            return f"mem_w32(cpu, {ea}, (uint32_t)(int32_t)fpu_round_int(cpu, *fpu_slot(cpu, 0)));{pop_s}"
        if ops[0].size == 8:
            return f"mem_w64(cpu, {ea}, (uint64_t)fpu_round_int(cpu, *fpu_slot(cpu, 0)));{pop_s}"

    if mnem == "fxch":
        idx = ST_REGS[ops[-1].reg] if ops else 1
        return f"{{ double *_a = fpu_slot(cpu, 0); double *_b = fpu_slot(cpu, {idx}); double _t = *_a; *_a = *_b; *_b = _t; }}"

    if mnem in ("fadd", "faddp", "fiadd", "fsub", "fsubp", "fsubr", "fsubrp", "fisub", "fisubr",
                "fmul", "fmulp", "fimul", "fdiv", "fdivp", "fdivr", "fdivrp", "fidiv", "fidivr"):
        is_pop = mnem.endswith("p")
        is_int = mnem.startswith("fi")
        base_op = mnem.rstrip("p")
        if base_op.startswith("fi"):
            base_op = "f" + base_op[2:]
        is_rev = base_op.endswith("r")
        if is_rev:
            base_op = base_op[:-1]
        c_op = {"fadd": "+", "fsub": "-", "fmul": "*", "fdiv": "/"}[base_op]
        if len(ops) == 0:
            # Implicit st(1), st(0) with pop
            lhs, rhs = ("*fpu_slot(cpu, 0)", "*fpu_slot(cpu, 1)") if is_rev else ("*fpu_slot(cpu, 1)", "*fpu_slot(cpu, 0)")
            return f"{{ *fpu_slot(cpu, 1) = ({lhs}) {c_op} ({rhs}); fpu_pop(cpu); }}"
        if len(ops) == 1:
            if ops[0].type == cx86.X86_OP_MEM:
                val = fpu_read_mem(ops[0], is_int)
                lhs, rhs = (val, "*fpu_slot(cpu, 0)") if is_rev else ("*fpu_slot(cpu, 0)", val)
                return f"*fpu_slot(cpu, 0) = ({lhs}) {c_op} ({rhs});"
            idx = ST_REGS[ops[0].reg]
            if is_pop:
                # 1-operand popping form: fsubp st(i) == fsubp st(i), st(0): st(i) = st(i) op st(0)
                lhs, rhs = ("*fpu_slot(cpu, 0)", f"*fpu_slot(cpu, {idx})") if is_rev else (f"*fpu_slot(cpu, {idx})", "*fpu_slot(cpu, 0)")
                return f"{{ *fpu_slot(cpu, {idx}) = ({lhs}) {c_op} ({rhs}); fpu_pop(cpu); }}"
            lhs, rhs = (f"*fpu_slot(cpu, {idx})", "*fpu_slot(cpu, 0)") if is_rev else ("*fpu_slot(cpu, 0)", f"*fpu_slot(cpu, {idx})")
            return f"*fpu_slot(cpu, 0) = ({lhs}) {c_op} ({rhs});"
        if len(ops) == 2:
            d = ST_REGS[ops[0].reg]
            s = ST_REGS[ops[1].reg]
            lhs, rhs = (f"*fpu_slot(cpu, {s})", f"*fpu_slot(cpu, {d})") if is_rev else (f"*fpu_slot(cpu, {d})", f"*fpu_slot(cpu, {s})")
            pop_s = " fpu_pop(cpu);" if is_pop else ""
            return f"{{ *fpu_slot(cpu, {d}) = ({lhs}) {c_op} ({rhs});{pop_s} }}"

    if mnem in ("fcom", "fcomp", "fcompp", "fucom", "fucomp", "fucompp", "ficom", "ficomp"):
        is_int = mnem.startswith("fi")
        pops = 2 if mnem.endswith("pp") else (1 if mnem.endswith("p") else 0)
        if not ops:
            rhs = "*fpu_slot(cpu, 1)"
        elif ops[0].type == cx86.X86_OP_REG:
            rhs = f"*fpu_slot(cpu, {ST_REGS[ops[0].reg]})"
        else:
            rhs = fpu_read_mem(ops[0], is_int)
        pop_s = " fpu_pop(cpu);" * pops
        return f"{{ fpu_cmp(cpu, *fpu_slot(cpu, 0), {rhs});{pop_s} }}"

    if mnem == "ftst":
        return "fpu_cmp(cpu, *fpu_slot(cpu, 0), 0.0);"
    if mnem in ("fnstsw", "fstsw"):
        return write_op(ops[0], "fpu_get_sw(cpu)", 2)
    if mnem in ("fnstcw", "fstcw"):
        return write_op(ops[0], "cpu->fp_cw", 2)
    if mnem == "fldcw":
        return f"cpu->fp_cw = {read_op(ops[0], 2)};"
    if mnem == "fchs": return "*fpu_slot(cpu, 0) = -(*fpu_slot(cpu, 0));"
    if mnem == "fabs": return "*fpu_slot(cpu, 0) = fabs(*fpu_slot(cpu, 0));"
    if mnem == "fsqrt": return "*fpu_slot(cpu, 0) = sqrt(*fpu_slot(cpu, 0));"
    if mnem == "fsin": return "*fpu_slot(cpu, 0) = sin(*fpu_slot(cpu, 0));"
    if mnem == "fcos": return "*fpu_slot(cpu, 0) = cos(*fpu_slot(cpu, 0));"
    if mnem == "fsincos":
        return "{ double _v = *fpu_slot(cpu, 0); *fpu_slot(cpu, 0) = sin(_v); fpu_push(cpu, cos(_v)); }"
    if mnem == "fptan":
        return "{ *fpu_slot(cpu, 0) = tan(*fpu_slot(cpu, 0)); fpu_push(cpu, 1.0); }"
    if mnem == "fpatan":
        return "{ double _x = fpu_pop(cpu); *fpu_slot(cpu, 0) = atan2(*fpu_slot(cpu, 0), _x); }"
    if mnem == "f2xm1":
        return "*fpu_slot(cpu, 0) = exp2(*fpu_slot(cpu, 0)) - 1.0;"
    if mnem == "fyl2x":
        return "{ double _x = fpu_pop(cpu); *fpu_slot(cpu, 0) = (*fpu_slot(cpu, 0)) * log2(_x); }"
    if mnem == "fscale":
        return "*fpu_slot(cpu, 0) = ldexp(*fpu_slot(cpu, 0), (int)trunc(*fpu_slot(cpu, 1)));"
    if mnem in ("fprem", "fprem1"):
        fn = "remainder" if mnem == "fprem1" else "fmod"
        return f"{{ *fpu_slot(cpu, 0) = {fn}(*fpu_slot(cpu, 0), *fpu_slot(cpu, 1)); cpu->fp_sw &= ~0x0400u; }}"
    if mnem == "frndint":
        return "*fpu_slot(cpu, 0) = (double)fpu_round_int(cpu, *fpu_slot(cpu, 0));"
    if mnem in ("finit", "fninit"):
        return "cpu->fp_top = 0; cpu->fp_cw = 0x037Fu; cpu->fp_sw = 0;"
    if mnem in ("fnclex", "fclex"):
        return "cpu->fp_sw &= ~0x80FFu;"
    if mnem == "rdtsc":
        return "{ uint64_t _t = cpu->call_count * 100ull; cpu->eax = (uint32_t)_t; cpu->edx = (uint32_t)(_t >> 32); }"
    if mnem == "cpuid":
        return "recomp_cpuid(cpu);"
    if mnem == "xadd":
        sz = ops[0].size
        add_fn = {1: "op_add8", 2: "op_add16", 4: "op_add32"}[sz]
        ty = {1: "uint8_t", 2: "uint16_t", 4: "uint32_t"}[sz]
        if ops[0].type == cx86.X86_OP_MEM:
            return f"{{ uint32_t _a = {mem_addr_expr(ops[0])}; {ty} _s = {read_op(ops[1], sz)}; {ty} _d = __atomic_fetch_add((volatile {ty} *)(cpu->mem + _a), _s, __ATOMIC_SEQ_CST); (void){add_fn}(cpu, _d, _s, 0); {write_op(ops[1], '_d', sz)} }}"
        return f"{{ {ty} _d = {read_op(ops[0], sz)}; {ty} _s = {read_op(ops[1], sz)}; {write_op(ops[0], f'{add_fn}(cpu, _d, _s, 0)', sz)} {write_op(ops[1], '_d', sz)} }}"
    if mnem == "cmpxchg":
        sz = ops[0].size
        sub_fn = {1: "op_sub8", 2: "op_sub16", 4: "op_sub32"}[sz]
        ty = {1: "uint8_t", 2: "uint16_t", 4: "uint32_t"}[sz]
        acc_r = {1: "r8_lo(cpu->eax)", 2: "r16(cpu->eax)", 4: "cpu->eax"}[sz]
        acc_w = {1: "w8_lo(&cpu->eax, _d);", 2: "w16(&cpu->eax, _d);", 4: "cpu->eax = _d;"}[sz]
        if ops[0].type == cx86.X86_OP_MEM:
            return f"{{ uint32_t _a = {mem_addr_expr(ops[0])}; {ty} _acc = {acc_r}; {ty} _d = _acc; {ty} _s = {read_op(ops[1], sz)}; int _ok = __atomic_compare_exchange_n((volatile {ty} *)(cpu->mem + _a), &_d, _s, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); (void){sub_fn}(cpu, _acc, _d, 0); if (!_ok) {{ {acc_w} }} }}"
        return f"{{ {ty} _d = {read_op(ops[0], sz)}; {ty} _acc = {acc_r}; (void){sub_fn}(cpu, _acc, _d, 0); if (_acc == _d) {{ {write_op(ops[0], read_op(ops[1], sz), sz)} }} else {{ {acc_w} }} }}"
    if mnem == "cmpxchg8b":
        return f"{{ uint32_t _a = {mem_addr_expr(ops[0])}; uint64_t _exp = ((uint64_t)cpu->edx << 32) | cpu->eax; uint64_t _des = ((uint64_t)cpu->ecx << 32) | cpu->ebx; if (__atomic_compare_exchange_n((volatile uint64_t *)(cpu->mem + _a), &_exp, _des, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {{ cpu->eflags |= EFLAGS_ZF; }} else {{ cpu->eax = (uint32_t)_exp; cpu->edx = (uint32_t)(_exp >> 32); cpu->eflags &= ~EFLAGS_ZF; }} }}"
    if mnem == "rcr":
        sz = ops[0].size
        bits = sz * 8
        cnt = read_op(ops[1], 1) if len(ops) > 1 else "1u"
        return rmw_op(ops[0], lambda cur: f"op_rcr{bits}(cpu, {cur}, {cnt})", sz)
    if mnem == "xlatb":
        return "w8_lo(&cpu->eax, mem_r8(cpu, cpu->ebx + (uint32_t)r8_lo(cpu->eax)));"

    # x87 fcomi / fucomi / fcmov*
    if mnem in ("fcomi", "fucomi", "fcomip", "fucomip"):
        idx = ST_REGS[ops[1].reg] if len(ops) >= 2 else ST_REGS[ops[0].reg]
        pop_s = " fpu_pop(cpu);" if mnem.endswith("p") else ""
        return f"{{ fpu_cmpi(cpu, *fpu_slot(cpu, 0), *fpu_slot(cpu, {idx}));{pop_s} }}"
    if mnem.startswith("fcmov"):
        fcmov_cc = {
            "fcmovb": "cc_b(cpu)", "fcmove": "cc_e(cpu)", "fcmovbe": "cc_be(cpu)", "fcmovu": "cc_p(cpu)",
            "fcmovnb": "cc_ae(cpu)", "fcmovne": "cc_ne(cpu)", "fcmovnbe": "cc_a(cpu)", "fcmovnu": "cc_np(cpu)",
        }
        if mnem in fcmov_cc:
            idx = ST_REGS[ops[1].reg] if len(ops) >= 2 else ST_REGS[ops[0].reg]
            return f"if ({fcmov_cc[mnem]}) *fpu_slot(cpu, 0) = *fpu_slot(cpu, {idx});"

    # ---- SSE / SSE2 / MMX ----
    if mnem in ("emms", "femms", "lfence", "mfence", "sfence", "prefetch", "prefetchw", "pause"):
        return "/* " + mnem + " */"
    if mnem == "ldmxcsr":
        return f"cpu->mxcsr = {read_op(ops[0], 4)};"
    if mnem == "stmxcsr":
        return write_op(ops[0], "cpu->mxcsr", 4)

    def xmm_r(op): return f"cpu->xmm[{XMM_REGS[op.reg]}]"
    def mm_r(op):  return f"cpu->mm[{MM_REGS[op.reg]}]"
    def read_xmm(op):
        if op.type == cx86.X86_OP_REG: return xmm_r(op)
        return f"mem_r128(cpu, {mem_addr_fast(op)})"
    def read_mm(op):
        if op.type == cx86.X86_OP_REG: return mm_r(op)
        return f"mem_rmm(cpu, {mem_addr_fast(op)})"
    def read_ss(op):
        if op.type == cx86.X86_OP_REG: return f"{xmm_r(op)}.f[0]"
        return f"mem_rf32(cpu, {mem_addr_fast(op)})"
    def read_sd(op):
        if op.type == cx86.X86_OP_REG: return f"{xmm_r(op)}.d[0]"
        return f"mem_rf64(cpu, {mem_addr_fast(op)})"

    if mnem == "movss":
        d, s = ops[0], ops[1]
        if d.type == cx86.X86_OP_REG and s.type == cx86.X86_OP_REG:
            return f"{xmm_r(d)}.u32[0] = {xmm_r(s)}.u32[0];"
        if d.type == cx86.X86_OP_REG:
            return f"{xmm_r(d)} = sse_set_i32(mem_r32(cpu, {mem_addr_fast(s)}));"
        return f"mem_w32(cpu, {mem_addr_fast(d)}, {xmm_r(s)}.u32[0]);"
    if mnem == "movsd" and len(ops) == 2:
        d, s = ops[0], ops[1]
        if d.type == cx86.X86_OP_REG and s.type == cx86.X86_OP_REG:
            return f"{xmm_r(d)}.u64[0] = {xmm_r(s)}.u64[0];"
        if d.type == cx86.X86_OP_REG:
            return f"{xmm_r(d)} = sse_set_i64(mem_r64(cpu, {mem_addr_fast(s)}));"
        return f"mem_w64(cpu, {mem_addr_fast(d)}, {xmm_r(s)}.u64[0]);"
    if mnem in ("movaps", "movups", "movapd", "movupd", "movntps", "movntpd", "movdqa", "movdqu", "movntdq"):
        d, s = ops[0], ops[1]
        if d.type == cx86.X86_OP_REG:
            return f"{xmm_r(d)} = {read_xmm(s)};"
        return f"mem_w128(cpu, {mem_addr_fast(d)}, {xmm_r(s)});"
    if mnem in ("movlps", "movlpd"):
        d, s = ops[0], ops[1]
        if d.type == cx86.X86_OP_REG:
            return f"{xmm_r(d)}.u64[0] = mem_r64(cpu, {mem_addr_fast(s)});"
        return f"mem_w64(cpu, {mem_addr_fast(d)}, {xmm_r(s)}.u64[0]);"
    if mnem in ("movhps", "movhpd"):
        d, s = ops[0], ops[1]
        if d.type == cx86.X86_OP_REG:
            return f"{xmm_r(d)}.u64[1] = mem_r64(cpu, {mem_addr_fast(s)});"
        return f"mem_w64(cpu, {mem_addr_fast(d)}, {xmm_r(s)}.u64[1]);"
    if mnem == "movhlps":
        return f"{xmm_r(ops[0])}.u64[0] = {xmm_r(ops[1])}.u64[1];"
    if mnem == "movlhps":
        return f"{xmm_r(ops[0])}.u64[1] = {xmm_r(ops[1])}.u64[0];"
    if mnem == "movd":
        d, s = ops[0], ops[1]
        if d.type == cx86.X86_OP_REG and d.reg in XMM_REGS:
            return f"{xmm_r(d)} = sse_set_i32({read_op(s, 4)});"
        if d.type == cx86.X86_OP_REG and d.reg in MM_REGS:
            return f"{mm_r(d)}.u64 = (uint64_t){read_op(s, 4)};"
        if s.reg in XMM_REGS:
            return write_op(d, f"{xmm_r(s)}.u32[0]", 4)
        return write_op(d, f"{mm_r(s)}.u32[0]", 4)
    if mnem in ("movq", "movntq"):
        d, s = ops[0], ops[1]
        if d.type == cx86.X86_OP_REG and d.reg in XMM_REGS:
            src = f"{xmm_r(s)}.u64[0]" if s.type == cx86.X86_OP_REG else f"mem_r64(cpu, {mem_addr_fast(s)})"
            return f"{xmm_r(d)} = sse_set_i64({src});"
        if s.type == cx86.X86_OP_REG and s.reg in XMM_REGS:
            return f"mem_w64(cpu, {mem_addr_fast(d)}, {xmm_r(s)}.u64[0]);"
        if d.type == cx86.X86_OP_REG:
            return f"{mm_r(d)} = {read_mm(s)};"
        return f"mem_wmm(cpu, {mem_addr_fast(d)}, {mm_r(s)});"

    if mnem in ("comiss", "ucomiss"):
        return f"sse_comiss(cpu, {xmm_r(ops[0])}.f[0], {read_ss(ops[1])});"
    if mnem in ("comisd", "ucomisd"):
        return f"sse_comisd(cpu, {xmm_r(ops[0])}.d[0], {read_sd(ops[1])});"

    if mnem == "cvtsi2ss":
        return f"{xmm_r(ops[0])}.f[0] = (float)(int32_t){read_op(ops[1], 4)};"
    if mnem == "cvtsi2sd":
        return f"{xmm_r(ops[0])}.d[0] = (double)(int32_t){read_op(ops[1], 4)};"
    if mnem == "cvttss2si":
        return write_op(ops[0], f"(uint32_t)(int32_t){read_ss(ops[1])}", 4)
    if mnem == "cvtss2si":
        return write_op(ops[0], f"(uint32_t)(int32_t)nearbyintf({read_ss(ops[1])})", 4)
    if mnem == "cvttsd2si":
        return write_op(ops[0], f"(uint32_t)(int32_t){read_sd(ops[1])}", 4)
    if mnem == "cvtsd2si":
        return write_op(ops[0], f"(uint32_t)(int32_t)nearbyint({read_sd(ops[1])})", 4)
    if mnem == "cvtss2sd":
        return f"{xmm_r(ops[0])}.d[0] = (double){read_ss(ops[1])};"
    if mnem == "cvtsd2ss":
        return f"{xmm_r(ops[0])}.f[0] = (float){read_sd(ops[1])};"
    if mnem == "cvtps2pd":
        d, s = xmm_r(ops[0]), read_xmm(ops[1]) if ops[1].type == cx86.X86_OP_REG else None
        if s:
            return f"{{ RecompXmm _s = {s}; {d}.d[0] = (double)_s.f[0]; {d}.d[1] = (double)_s.f[1]; }}"
        return f"{{ uint32_t _a = {mem_addr_expr(ops[1])}; {d}.d[0] = (double)mem_rf32(cpu, _a); {d}.d[1] = (double)mem_rf32(cpu, _a + 4u); }}"
    if mnem == "cvtpd2ps":
        return f"{{ RecompXmm _s = {read_xmm(ops[1])}; {xmm_r(ops[0])}.f[0] = (float)_s.d[0]; {xmm_r(ops[0])}.f[1] = (float)_s.d[1]; {xmm_r(ops[0])}.u64[1] = 0; }}"
    if mnem == "cvtdq2ps":
        return f"{{ RecompXmm _s = {read_xmm(ops[1])}; for (int _i = 0; _i < 4; _i++) {xmm_r(ops[0])}.f[_i] = (float)_s.i32[_i]; }}"
    if mnem in ("cvtps2dq", "cvttps2dq"):
        fn = "(int32_t)" if mnem == "cvttps2dq" else "(int32_t)nearbyintf"
        return f"{{ RecompXmm _s = {read_xmm(ops[1])}; for (int _i = 0; _i < 4; _i++) {xmm_r(ops[0])}.i32[_i] = {fn}(_s.f[_i]); }}"

    # Scalar SSE/SSE2 arithmetic
    sse_sc_bin = {"add": "+", "sub": "-", "mul": "*", "div": "/"}
    if len(mnem) >= 4 and mnem[-2:] in ("ss", "sd") and mnem[:-2] in ("add", "sub", "mul", "div", "min", "max", "sqrt", "rsqrt", "rcp"):
        opk, suf = mnem[:-2], mnem[-2:]
        d = xmm_r(ops[0])
        is_d = (suf == "sd")
        flds = "d[0]" if is_d else "f[0]"
        src = read_sd(ops[1]) if is_d else read_ss(ops[1])
        if opk in sse_sc_bin:
            return f"{d}.{flds} = {d}.{flds} {sse_sc_bin[opk]} {src};"
        if opk == "min":
            return f"{{ {'double' if is_d else 'float'} _b = {src}; {d}.{flds} = ({d}.{flds} < _b) ? {d}.{flds} : _b; }}"
        if opk == "max":
            return f"{{ {'double' if is_d else 'float'} _b = {src}; {d}.{flds} = ({d}.{flds} > _b) ? {d}.{flds} : _b; }}"
        if opk == "sqrt":
            return f"{d}.{flds} = {'sqrt' if is_d else 'sqrtf'}({src});"
        if opk == "rsqrt":
            return f"{d}.{flds} = 1.0f / sqrtf({src});"
        if opk == "rcp":
            return f"{d}.{flds} = 1.0f / ({src});"

    # Packed SSE/SSE2 arithmetic & bitwise (native __SSE2__ intrinsics on x86-64/PS4)
    if len(mnem) >= 4 and mnem[-2:] in ("ps", "pd") and mnem[:-2] in ("add", "sub", "mul", "div", "min", "max", "sqrt", "rsqrt", "rcp", "and", "andn", "or", "xor"):
        opk, suf = mnem[:-2], mnem[-2:]
        d = xmm_r(ops[0])
        src = read_xmm(ops[1])
        if opk == "xor" and ops[1].type == cx86.X86_OP_REG and ops[0].reg == ops[1].reg:
            return f"{d} = sse_zero();"
        if opk in ("and", "andn", "or", "xor"):
            fn = {"and": "sse_and_ps", "andn": "sse_andnot_ps", "or": "sse_or_ps", "xor": "sse_xor_ps"}[opk]
            return f"{d} = {fn}({d}, {src});"
        if opk in ("add", "sub", "mul", "div", "min", "max"):
            return f"{d} = sse_{opk}_{suf}({d}, {src});"
        if opk in ("sqrt", "rsqrt", "rcp"):
            return f"{d} = sse_{opk}_{suf}({src});"

    if mnem == "shufps":
        return f"{xmm_r(ops[0])} = sse_shufps_imm({xmm_r(ops[0])}, {read_xmm(ops[1])}, 0x{ops[2].imm & 0xFF:02x});"
    if mnem == "shufpd":
        return f"{xmm_r(ops[0])} = sse_shufpd_imm({xmm_r(ops[0])}, {read_xmm(ops[1])}, 0x{ops[2].imm & 0xFF:02x});"
    if mnem == "unpcklps":
        return f"{xmm_r(ops[0])} = sse_unpckl_ps({xmm_r(ops[0])}, {read_xmm(ops[1])});"
    if mnem == "unpckhps":
        return f"{xmm_r(ops[0])} = sse_unpckh_ps({xmm_r(ops[0])}, {read_xmm(ops[1])});"
    if mnem == "unpcklpd":
        return f"{xmm_r(ops[0])}.u64[1] = ({read_xmm(ops[1])}).u64[0];"
    if mnem == "unpckhpd":
        return f"{{ RecompXmm _a = {xmm_r(ops[0])}, _b = {read_xmm(ops[1])}; {xmm_r(ops[0])}.u64[0]=_a.u64[1]; {xmm_r(ops[0])}.u64[1]=_b.u64[1]; }}"
    if mnem == "cmpps":
        p = ops[2].imm & 7
        return f"{{ RecompXmm _s = {read_xmm(ops[1])}; for (int _i = 0; _i < 4; _i++) {xmm_r(ops[0])}.u32[_i] = sse_cmp_f32({xmm_r(ops[0])}.f[_i], _s.f[_i], {p}u); }}"
    if mnem == "cmppd":
        p = ops[2].imm & 7
        return f"{{ RecompXmm _s = {read_xmm(ops[1])}; for (int _i = 0; _i < 2; _i++) {xmm_r(ops[0])}.u64[_i] = sse_cmp_f64({xmm_r(ops[0])}.d[_i], _s.d[_i], {p}u); }}"
    if mnem == "cmpss":
        return f"{xmm_r(ops[0])}.u32[0] = sse_cmp_f32({xmm_r(ops[0])}.f[0], {read_ss(ops[1])}, {ops[2].imm & 7}u);"
    if mnem == "cmpsd" and len(ops) == 3:
        return f"{xmm_r(ops[0])}.u64[0] = sse_cmp_f64({xmm_r(ops[0])}.d[0], {read_sd(ops[1])}, {ops[2].imm & 7}u);"
    if mnem == "movmskps":
        return write_op(ops[0], f"sse_movmsk_ps({xmm_r(ops[1])})", 4)
    if mnem == "movmskpd":
        return write_op(ops[0], f"sse_movmsk_pd({xmm_r(ops[1])})", 4)

    # MMX / SSE2 packed integer ops
    if ops and ops[0].type == cx86.X86_OP_REG and (ops[0].reg in MM_REGS or ops[0].reg in XMM_REGS):
        is_x = ops[0].reg in XMM_REGS
        d = xmm_r(ops[0]) if is_x else mm_r(ops[0])
        vt = "RecompXmm" if is_x else "RecompMm"
        rd_s = (lambda o: read_xmm(o)) if is_x else (lambda o: read_mm(o))
        nw = 8 if is_x else 4
        nd = 4 if is_x else 2
        nb = 16 if is_x else 8
        if mnem in ("pxor", "por", "pand", "pandn"):
            if is_x:
                if mnem == "pandn": return f"{{ RecompXmm _s = {rd_s(ops[1])}; {d}.u64[0] = (~{d}.u64[0]) & _s.u64[0]; {d}.u64[1] = (~{d}.u64[1]) & _s.u64[1]; }}"
                op_c = {"pxor": "^", "por": "|", "pand": "&"}[mnem]
                return f"{{ RecompXmm _s = {rd_s(ops[1])}; {d}.u64[0] {op_c}= _s.u64[0]; {d}.u64[1] {op_c}= _s.u64[1]; }}"
            else:
                if mnem == "pandn": return f"{d}.u64 = (~{d}.u64) & ({rd_s(ops[1])}).u64;"
                op_c = {"pxor": "^", "por": "|", "pand": "&"}[mnem]
                return f"{d}.u64 {op_c}= ({rd_s(ops[1])}).u64;"
        if mnem == "paddw":   return f"{{ {vt} _s = {rd_s(ops[1])}; for (int _i=0;_i<{nw};_i++) {d}.u16[_i] = (uint16_t)({d}.u16[_i] + _s.u16[_i]); }}"
        if mnem == "psubw":   return f"{{ {vt} _s = {rd_s(ops[1])}; for (int _i=0;_i<{nw};_i++) {d}.u16[_i] = (uint16_t)({d}.u16[_i] - _s.u16[_i]); }}"
        if mnem == "paddb":   return f"{{ {vt} _s = {rd_s(ops[1])}; for (int _i=0;_i<{nb};_i++) {d}.u8[_i] = (uint8_t)({d}.u8[_i] + _s.u8[_i]); }}"
        if mnem == "psubb":   return f"{{ {vt} _s = {rd_s(ops[1])}; for (int _i=0;_i<{nb};_i++) {d}.u8[_i] = (uint8_t)({d}.u8[_i] - _s.u8[_i]); }}"
        if mnem == "paddd":   return f"{{ {vt} _s = {rd_s(ops[1])}; for (int _i=0;_i<{nd};_i++) {d}.u32[_i] += _s.u32[_i]; }}"
        if mnem == "psubd":   return f"{{ {vt} _s = {rd_s(ops[1])}; for (int _i=0;_i<{nd};_i++) {d}.u32[_i] -= _s.u32[_i]; }}"
        if mnem == "paddsw":  return f"{{ {vt} _s = {rd_s(ops[1])}; for (int _i=0;_i<{nw};_i++) {d}.i16[_i] = sat_i16((int32_t){d}.i16[_i] + (int32_t)_s.i16[_i]); }}"
        if mnem == "psubsw":  return f"{{ {vt} _s = {rd_s(ops[1])}; for (int _i=0;_i<{nw};_i++) {d}.i16[_i] = sat_i16((int32_t){d}.i16[_i] - (int32_t)_s.i16[_i]); }}"
        if mnem == "pmullw":  return f"{{ {vt} _s = {rd_s(ops[1])}; for (int _i=0;_i<{nw};_i++) {d}.i16[_i] = (int16_t)({d}.i16[_i] * _s.i16[_i]); }}"
        if mnem == "pmulhw":  return f"{{ {vt} _s = {rd_s(ops[1])}; for (int _i=0;_i<{nw};_i++) {d}.i16[_i] = (int16_t)(((int32_t){d}.i16[_i] * (int32_t)_s.i16[_i]) >> 16); }}"
        if mnem == "pmulhuw": return f"{{ {vt} _s = {rd_s(ops[1])}; for (int _i=0;_i<{nw};_i++) {d}.u16[_i] = (uint16_t)(((uint32_t){d}.u16[_i] * (uint32_t)_s.u16[_i]) >> 16); }}"
        if mnem == "pminsw":  return f"{{ {vt} _s = {rd_s(ops[1])}; for (int _i=0;_i<{nw};_i++) {d}.i16[_i] = ({d}.i16[_i] < _s.i16[_i]) ? {d}.i16[_i] : _s.i16[_i]; }}"
        if mnem == "pmaxsw":  return f"{{ {vt} _s = {rd_s(ops[1])}; for (int _i=0;_i<{nw};_i++) {d}.i16[_i] = ({d}.i16[_i] > _s.i16[_i]) ? {d}.i16[_i] : _s.i16[_i]; }}"
        if mnem == "pminub":  return f"{{ {vt} _s = {rd_s(ops[1])}; for (int _i=0;_i<{nb};_i++) {d}.u8[_i] = ({d}.u8[_i] < _s.u8[_i]) ? {d}.u8[_i] : _s.u8[_i]; }}"
        if mnem == "pmaxub":  return f"{{ {vt} _s = {rd_s(ops[1])}; for (int _i=0;_i<{nb};_i++) {d}.u8[_i] = ({d}.u8[_i] > _s.u8[_i]) ? {d}.u8[_i] : _s.u8[_i]; }}"
        if mnem == "pcmpgtw": return f"{{ {vt} _s = {rd_s(ops[1])}; for (int _i=0;_i<{nw};_i++) {d}.u16[_i] = ({d}.i16[_i] > _s.i16[_i]) ? 0xFFFFu : 0u; }}"
        if mnem == "pcmpeqw": return f"{{ {vt} _s = {rd_s(ops[1])}; for (int _i=0;_i<{nw};_i++) {d}.u16[_i] = ({d}.u16[_i] == _s.u16[_i]) ? 0xFFFFu : 0u; }}"
        if mnem == "pcmpgtd": return f"{{ {vt} _s = {rd_s(ops[1])}; for (int _i=0;_i<{nd};_i++) {d}.u32[_i] = ({d}.i32[_i] > _s.i32[_i]) ? 0xFFFFFFFFu : 0u; }}"
        if mnem == "pcmpeqd": return f"{{ {vt} _s = {rd_s(ops[1])}; for (int _i=0;_i<{nd};_i++) {d}.u32[_i] = ({d}.u32[_i] == _s.u32[_i]) ? 0xFFFFFFFFu : 0u; }}"
        if mnem == "pcmpeqb": return f"{{ {vt} _s = {rd_s(ops[1])}; for (int _i=0;_i<{nb};_i++) {d}.u8[_i] = ({d}.u8[_i] == _s.u8[_i]) ? 0xFFu : 0u; }}"
        if mnem == "pcmpgtb": return f"{{ {vt} _s = {rd_s(ops[1])}; for (int _i=0;_i<{nb};_i++) {d}.u8[_i] = ({d}.i8[_i] > _s.i8[_i]) ? 0xFFu : 0u; }}"
        if mnem == "punpcklwd": return f"{{ {vt} _a = {d}, _b = {rd_s(ops[1])}; for (int _i=0;_i<{nw//2};_i++) {{ {d}.u16[_i*2]=_a.u16[_i]; {d}.u16[_i*2+1]=_b.u16[_i]; }} }}"
        if mnem == "punpckhwd": return f"{{ {vt} _a = {d}, _b = {rd_s(ops[1])}; for (int _i=0;_i<{nw//2};_i++) {{ {d}.u16[_i*2]=_a.u16[_i+{nw//2}]; {d}.u16[_i*2+1]=_b.u16[_i+{nw//2}]; }} }}"
        if mnem == "punpckldq": return f"{{ {vt} _a = {d}, _b = {rd_s(ops[1])}; for (int _i=0;_i<{nd//2};_i++) {{ {d}.u32[_i*2]=_a.u32[_i]; {d}.u32[_i*2+1]=_b.u32[_i]; }} }}"
        if mnem == "punpckhdq": return f"{{ {vt} _a = {d}, _b = {rd_s(ops[1])}; for (int _i=0;_i<{nd//2};_i++) {{ {d}.u32[_i*2]=_a.u32[_i+{nd//2}]; {d}.u32[_i*2+1]=_b.u32[_i+{nd//2}]; }} }}"
        if mnem == "punpcklbw": return f"{{ {vt} _a = {d}, _b = {rd_s(ops[1])}; for (int _i=0;_i<{nb//2};_i++) {{ {d}.u8[_i*2]=_a.u8[_i]; {d}.u8[_i*2+1]=_b.u8[_i]; }} }}"
        if mnem == "punpckhbw": return f"{{ {vt} _a = {d}, _b = {rd_s(ops[1])}; for (int _i=0;_i<{nb//2};_i++) {{ {d}.u8[_i*2]=_a.u8[_i+{nb//2}]; {d}.u8[_i*2+1]=_b.u8[_i+{nb//2}]; }} }}"
        if mnem in ("psrlw", "psllw", "psraw", "psrld", "pslld", "psrad"):
            cnt = f"{ops[1].imm & 0xFF}u" if ops[1].type == cx86.X86_OP_IMM else f"({rd_s(ops[1])}).u32[0]"
            if mnem == "psrlw": return f"{{ uint32_t _c = {cnt}; for (int _i=0;_i<{nw};_i++) {d}.u16[_i] = (_c < 16u) ? (uint16_t)({d}.u16[_i] >> _c) : 0u; }}"
            if mnem == "psllw": return f"{{ uint32_t _c = {cnt}; for (int _i=0;_i<{nw};_i++) {d}.u16[_i] = (_c < 16u) ? (uint16_t)({d}.u16[_i] << _c) : 0u; }}"
            if mnem == "psraw": return f"{{ uint32_t _c = {cnt}; if (_c > 15u) _c = 15u; for (int _i=0;_i<{nw};_i++) {d}.i16[_i] = (int16_t)({d}.i16[_i] >> _c); }}"
            if mnem == "psrld": return f"{{ uint32_t _c = {cnt}; for (int _i=0;_i<{nd};_i++) {d}.u32[_i] = (_c < 32u) ? ({d}.u32[_i] >> _c) : 0u; }}"
            if mnem == "pslld": return f"{{ uint32_t _c = {cnt}; for (int _i=0;_i<{nd};_i++) {d}.u32[_i] = (_c < 32u) ? ({d}.u32[_i] << _c) : 0u; }}"
            if mnem == "psrad": return f"{{ uint32_t _c = {cnt}; if (_c > 31u) _c = 31u; for (int _i=0;_i<{nd};_i++) {d}.i32[_i] = ({d}.i32[_i] >> _c); }}"
        if mnem == "pshufd":
            imm = ops[2].imm & 0xFF
            return f"{{ RecompXmm _s = {rd_s(ops[1])}; {d}.u32[0]=_s.u32[{imm&3}]; {d}.u32[1]=_s.u32[{(imm>>2)&3}]; {d}.u32[2]=_s.u32[{(imm>>4)&3}]; {d}.u32[3]=_s.u32[{(imm>>6)&3}]; }}"
        if mnem == "pshufw":
            imm = ops[2].imm & 0xFF
            return f"{{ RecompMm _s = {rd_s(ops[1])}; {d}.u16[0]=_s.u16[{imm&3}]; {d}.u16[1]=_s.u16[{(imm>>2)&3}]; {d}.u16[2]=_s.u16[{(imm>>4)&3}]; {d}.u16[3]=_s.u16[{(imm>>6)&3}]; }}"
        if mnem == "packuswb":
            return f"{{ {vt} _a = {d}, _b = {rd_s(ops[1])}; for (int _i=0;_i<{nw};_i++) {{ int16_t _v = _a.i16[_i]; {d}.u8[_i] = _v < 0 ? 0 : (_v > 255 ? 255 : (uint8_t)_v); _v = _b.i16[_i]; {d}.u8[_i+{nw}] = _v < 0 ? 0 : (_v > 255 ? 255 : (uint8_t)_v); }} }}"
        if mnem == "packsswb":
            return f"{{ {vt} _a = {d}, _b = {rd_s(ops[1])}; for (int _i=0;_i<{nw};_i++) {{ int16_t _v = _a.i16[_i]; {d}.i8[_i] = _v < -128 ? -128 : (_v > 127 ? 127 : (int8_t)_v); _v = _b.i16[_i]; {d}.i8[_i+{nw}] = _v < -128 ? -128 : (_v > 127 ? 127 : (int8_t)_v); }} }}"
        if mnem == "packssdw":
            return f"{{ {vt} _a = {d}, _b = {rd_s(ops[1])}; for (int _i=0;_i<{nd};_i++) {{ {d}.i16[_i] = sat_i16(_a.i32[_i]); {d}.i16[_i+{nd}] = sat_i16(_b.i32[_i]); }} }}"
        if mnem == "pmaddwd":
            return f"{{ {vt} _a = {d}, _b = {rd_s(ops[1])}; for (int _i=0;_i<{nd};_i++) {d}.i32[_i] = (int32_t)_a.i16[_i*2]*(int32_t)_b.i16[_i*2] + (int32_t)_a.i16[_i*2+1]*(int32_t)_b.i16[_i*2+1]; }}"

    # Fallback
    unimpl_counts[mnem] += 1
    esc = f"{ins.mnemonic} {ins.op_str}".replace('"', '\\"')
    return f"recomp_unimplemented(cpu, 0x{pc:08x}u, \"{esc}\"); return;"


# ---------------------------------------------------------------------------
# Whole-binary discovery & code generation
# ---------------------------------------------------------------------------
def discover_and_lift(pe_specs, out_dir: Path, num_chunks: int = 16):
    t0 = time.time()
    pes = [load_pe(path, ov_base) for (path, ov_base) in pe_specs]
    code_ranges = []
    iat = {}
    for p in pes:
        code_ranges.extend(p["code_ranges"])
        iat.update(p["iat"])

    def find_pe(addr: int):
        for p in pes:
            if p["base"] <= addr < p["base"] + p["size"]:
                return p
        return None

    def rd_u32_any(addr: int):
        p = find_pe(addr)
        if p is None:
            return None
        return rd_u32(p["image"], p["base"], addr)

    md = None
    if not USE_PURE:
        md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
        md.detail = True

    ins_cache = {}
    def disasm_one(addr: int):
        if addr in ins_cache:
            return ins_cache[addr]
        p = find_pe(addr)
        if p is None:
            return None
        off = addr - p["base"]
        image = p["image"]
        if off < 0 or off >= len(image):
            return None
        if USE_PURE:
            ins = cx86.decode_one(image, off, addr)
            if ins is not None:
                ins_cache[addr] = ins
                return ins
            return None
        for ins in md.disasm(image[off : off + 16], addr, count=1):
            ins_cache[addr] = ins
            return ins
        return None

    # Pass 1: Recursive descent + switch table recovery (including mov reg, [idx*4+tbl]; jmp reg)
    funcs = set()
    queue = collections.deque()
    for p in pes:
        if in_ranges(p["entry"], code_ranges) and p["entry"] not in funcs:
            funcs.add(p["entry"])
            queue.append(p["entry"])
        for exp_va in p["exports"]:
            if exp_va not in funcs:
                funcs.add(exp_va)
                queue.append(exp_va)
    visited_global = set()
    switch_targets = {}  # jmp_addr -> list of targets
    code_ptrs = set()

    def scan_switch_table(tbl: int, mod_ranges, allow_neg: bool = False):
        targets = []
        if allow_neg:
            for idx in range(-32, 0):
                t = rd_u32_any(tbl + idx * 4)
                if t is not None and in_ranges(t, mod_ranges):
                    targets.append(t)
        started = False
        for idx in range(512):
            t = rd_u32_any(tbl + idx * 4)
            if t is None or not in_ranges(t, mod_ranges):
                if not started and idx < 64:
                    continue
                break
            started = True
            targets.append(t)
        return targets

    def explore_from(start: int):
        start_pe = find_pe(start)
        mod_ranges = start_pe["code_ranges"] if start_pe else code_ranges
        work = collections.deque([start])
        prev_mov_tbl = {}  # reg -> table_addr (persists across blocks in function)
        while work:
            pc = work.popleft()
            while pc not in visited_global and in_ranges(pc, mod_ranges):
                ins = disasm_one(pc)
                if ins is None:
                    break
                visited_global.add(pc)
                mnem = ins.mnemonic
                ops = ins.operands

                if mnem in ("mov", "push", "lea"):
                    for op in ops:
                        if op.type == cx86.X86_OP_IMM:
                            v = op.imm & 0xFFFFFFFF
                            if in_ranges(v, mod_ranges):
                                code_ptrs.add(v)

                # Track mov reg, [idx*4 + tbl] for subsequent jmp reg
                if (
                    mnem == "mov"
                    and len(ops) == 2
                    and ops[0].type == cx86.X86_OP_REG
                    and ops[1].type == cx86.X86_OP_MEM
                    and ops[1].mem.scale == 4
                    and ops[1].mem.disp != 0
                ):
                    prev_mov_tbl[ops[0].reg] = ops[1].mem.disp & 0xFFFFFFFF
                elif (
                    mnem == "mov"
                    and len(ops) == 2
                    and ops[0].type == cx86.X86_OP_REG
                    and ops[1].type == cx86.X86_OP_REG
                    and ops[1].reg in prev_mov_tbl
                ):
                    prev_mov_tbl[ops[0].reg] = prev_mov_tbl[ops[1].reg]

                if mnem in ("ret", "retn", "retf", "iret", "ud2", "int3"):
                    break
                if mnem == "call":
                    if ops and ops[0].type == cx86.X86_OP_IMM:
                        t = ops[0].imm & 0xFFFFFFFF
                        if t != ins.address + ins.size and in_ranges(t, mod_ranges) and t not in funcs:
                            funcs.add(t)
                            queue.append(t)
                    elif (
                        ops
                        and ops[0].type == cx86.X86_OP_MEM
                        and ops[0].mem.base == 0
                        and ops[0].mem.index == 0
                    ):
                        slot = ops[0].mem.disp & 0xFFFFFFFF
                        if slot not in iat:
                            t = rd_u32_any(slot)
                            if t is not None and in_ranges(t, mod_ranges) and t not in funcs:
                                funcs.add(t)
                                queue.append(t)
                    pc = ins.address + ins.size
                    continue
                if mnem == "jmp":
                    if ops and ops[0].type == cx86.X86_OP_IMM:
                        t = ops[0].imm & 0xFFFFFFFF
                        if in_ranges(t, mod_ranges):
                            work.append(t)
                    elif ops and ops[0].type == cx86.X86_OP_MEM and ops[0].mem.scale == 4 and ops[0].mem.disp != 0:
                        tbl = ops[0].mem.disp & 0xFFFFFFFF
                        tgts = scan_switch_table(tbl, mod_ranges, allow_neg=True)
                        if tgts:
                            switch_targets[pc] = tgts
                            for t in tgts:
                                work.append(t)
                    elif ops and ops[0].type == cx86.X86_OP_REG and ops[0].reg in prev_mov_tbl:
                        tbl = prev_mov_tbl[ops[0].reg]
                        tgts = scan_switch_table(tbl, mod_ranges, allow_neg=False)
                        if tgts:
                            switch_targets[pc] = tgts
                            for t in tgts:
                                work.append(t)
                    break
                if mnem.startswith("j") or mnem in ("loop", "loope", "loopne", "jecxz"):
                    if ops and ops[0].type == cx86.X86_OP_IMM:
                        t = ops[0].imm & 0xFFFFFFFF
                        if in_ranges(t, mod_ranges):
                            work.append(t)
                pc = ins.address + ins.size

    while queue:
        explore_from(queue.popleft())

    # Pass 2: Seed callbacks/vtables/CRT init pointers from immediates and data sections
    covered_bytes = set()
    for pc in visited_global:
        ins = ins_cache.get(pc)
        if ins:
            for b in range(pc, pc + ins.size):
                covered_bytes.add(b)

    all_switch_targets = set()
    for tgts in switch_targets.values():
        all_switch_targets.update(tgts)

    def looks_like_prologue(addr: int) -> bool:
        if addr in all_switch_targets:
            return False
        p = find_pe(addr)
        if p is None:
            return False
        image = p["image"]
        off = addr - p["base"]
        if off < 1 or off + 4 > len(image):
            return False
        if addr in visited_global:
            # Only allow splitting at an already-visited instruction if it sits on a clean boundary
            prev_b = image[off - 1]
            return (addr & 0xF) == 0 or prev_b in (0xC3, 0xCC, 0x90)
        if addr in covered_bytes:
            return False
        prev_b = image[off - 1]
        if prev_b in (0xC3, 0xCC):
            return True
        if off >= 3 and image[off - 3] == 0xC2 and image[off - 1] == 0x00:
            return True
        if (addr & 0xF) == 0:
            return True
        b0, b1, b2 = image[off], image[off + 1], image[off + 2]
        if b0 == 0x55 and b1 == 0x8B and b2 == 0xEC: return True
        if b0 == 0x6A and b1 == 0xFF and b2 == 0x68: return True
        if (b0 == 0x83 and b1 == 0xEC) or (b0 == 0x81 and b1 == 0xEC): return True
        if b0 in (0x50, 0x51, 0x52, 0x53, 0x55, 0x56, 0x57) and (
            b1 in (0x50, 0x51, 0x52, 0x53, 0x55, 0x56, 0x57, 0x8B, 0x83, 0x81, 0x8D, 0x33, 0x31, 0xD9, 0x68, 0x6A, 0x64, 0xA1, 0xC7, 0xE8)
            or (0xB8 <= b1 <= 0xBF)
        ): return True
        if b0 == 0x8B and b1 in (0x44, 0x4C, 0x54) and b2 == 0x24: return True
        if b0 in (0xA1, 0xD9, 0xE8, 0xE9, 0xC7, 0x68, 0x33, 0x31): return True
        if 0xB8 <= b0 <= 0xBF: return True
        if b0 == 0xC3: return True
        return False

    for p in pes:
        for name, va, raw_size, is_code in p["sections"]:
            if is_code or name == ".rsrc":
                continue
            for off in range(0, raw_size - 3, 4):
                val = rd_u32(p["image"], p["base"], va + off)
                if val is not None and in_ranges(val, code_ranges) and val not in funcs and looks_like_prologue(val):
                    funcs.add(val)
                    queue.append(val)

    # Fixpoint loop: seed any newly discovered code_ptrs (e.g. eh_vector_constructor callbacks)
    for _ in range(5):
        for ptr in sorted(code_ptrs):
            if ptr not in funcs and looks_like_prologue(ptr):
                funcs.add(ptr)
                queue.append(ptr)
        if not queue:
            break
        while queue:
            explore_from(queue.popleft())
        for pc in visited_global:
            ins = ins_cache.get(pc)
            if ins:
                for b in range(pc, pc + ins.size):
                    covered_bytes.add(b)

    # Pass 3: MSVC 16-byte aligned uncovered functions preceded by 0xCC (int3) padding
    for p in pes:
        img = p["image"]
        base = p["base"]
        for c_lo, c_hi in p["code_ranges"]:
            a = (c_lo + 15) & ~15
            while a + 4 < c_hi:
                if a not in funcs and a not in covered_bytes:
                    off = a - base
                    if off > 0 and img[off - 1] == 0xCC and img[off] != 0xCC and img[off] != 0x00:
                        funcs.add(a)
                        queue.append(a)
                a += 16
    while queue:
        explore_from(queue.popleft())

    sorted_funcs = sorted(funcs)
    print(f"[lift] Discovered {len(sorted_funcs)} functions, {len(visited_global)} instructions, {len(switch_targets)} switch tables ({time.time()-t0:.2f}s)")

    # Build per-function instruction sets
    out_dir.mkdir(parents=True, exist_ok=True)
    unimpl_counts = collections.Counter()

    # Pass 1: collect per-function decoded instructions & find callees whose callers read flags after call
    func_decoded = []
    flags_live_on_ret = set()
    for faddr in sorted_funcs:
        # Collect local instructions reachable from faddr without crossing into another function start
        local_ins = {}
        local_labels = set([faddr])
        work = collections.deque([faddr])
        while work:
            pc = work.popleft()
            while pc not in local_ins and in_ranges(pc, code_ranges):
                if pc != faddr and pc in funcs:
                    break
                ins = disasm_one(pc)
                if ins is None:
                    break
                local_ins[pc] = ins
                mnem = ins.mnemonic
                ops = ins.operands
                if mnem in ("ret", "retn", "retf", "iret", "ud2", "int3"):
                    break
                if mnem == "jmp":
                    if ops and ops[0].type == cx86.X86_OP_IMM:
                        t = ops[0].imm & 0xFFFFFFFF
                        if in_ranges(t, code_ranges) and (t == faddr or t not in funcs):
                            local_labels.add(t)
                            work.append(t)
                    elif pc in switch_targets:
                        for t in switch_targets[pc]:
                            if in_ranges(t, code_ranges) and (t == faddr or t not in funcs):
                                local_labels.add(t)
                                work.append(t)
                    break
                if mnem != "call" and (mnem.startswith("j") or mnem in ("loop", "loope", "loopne", "jecxz")):
                    if ops and ops[0].type == cx86.X86_OP_IMM:
                        t = ops[0].imm & 0xFFFFFFFF
                        if in_ranges(t, code_ranges) and (t == faddr or t not in funcs):
                            local_labels.add(t)
                            work.append(t)
                pc = ins.address + ins.size

        # Only keep labels that actually have a decoded instruction in this function
        local_labels &= set(local_ins.keys())
        ordered_pcs = sorted(local_ins.keys())
        # Detect direct call targets whose return flags may be read before being killed
        for pc in ordered_pcs:
            ins = local_ins[pc]
            if strip_mnem_prefix(ins.mnemonic) == "call" and ins.operands and ins.operands[0].type == cx86.X86_OP_IMM:
                t = ins.operands[0].imm & 0xFFFFFFFF
                nxt = pc + ins.size
                if t == nxt:
                    continue
                # Walk linear fallthrough until a flag read, flag kill, or control transfer
                cur = nxt
                for _ in range(12):
                    nins = local_ins.get(cur)
                    if nins is None:
                        break
                    if ins_reads_flags(nins):
                        flags_live_on_ret.add(t)
                        break
                    if ins_kills_flags(nins):
                        break
                    nm = strip_mnem_prefix(nins.mnemonic)
                    if nm in ("ret", "retn", "retf", "iret", "jmp", "ud2", "int3", "hlt"):
                        break
                    cur = cur + nins.size
        func_decoded.append((faddr, local_ins, local_labels, ordered_pcs))

    print(f"[lift] Interprocedural ret-flag analysis: {len(flags_live_on_ret)}/{len(sorted_funcs)} callees keep flags live at ret ({time.time()-t0:.2f}s)")

    # Identify 1-instruction IAT jump thunks (e.g. fn_01040b96 -> MSVCR80.dll!memcpy)
    # so direct calls to them can inline hot math/memory intrinsics directly.
    thunk_iat = {}
    for faddr, local_ins, local_labels, ordered_pcs in func_decoded:
        if len(ordered_pcs) == 1 and ordered_pcs[0] == faddr:
            ins0 = local_ins[faddr]
            if (
                ins0.mnemonic == "jmp"
                and ins0.operands
                and ins0.operands[0].type == cx86.X86_OP_MEM
                and ins0.operands[0].mem.base == 0
                and ins0.operands[0].mem.index == 0
            ):
                ea = ins0.operands[0].mem.disp & 0xFFFFFFFF
                if ea in iat and emit_inline_iat(iat[ea], is_jmp=False) is not None:
                    thunk_iat[faddr] = iat[ea]
    print(f"[lift] Inlineable IAT thunks: {len(thunk_iat)}")

    # Pre-scan tiny straight-line leaf functions (1..6 contiguous instructions ending in ret/retn,
    # no calls/branches/loops/push/pop/esp-access, no flag reads, flags dead at ret) so direct calls
    # inline with zero push32(ret_addr), zero call/ret, and zero cpu->reg spills!
    _LEAF_ESP_REGS = {cx86.X86_REG_ESP, cx86.X86_REG_SP}
    _LEAF_FORBID_OPS = {
        "call", "jmp", "ret", "retn", "retf", "iret", "iretd", "leave", "enter",
        "push", "pop", "pushad", "popad", "pushfd", "popfd", "int", "int3", "into",
        "hlt", "ud2", "loop", "loope", "loopz", "loopne", "loopnz", "jecxz",
    }
    inline_leaf = {}
    _dummy_unimpl = collections.Counter()
    for faddr, local_ins, local_labels, ordered_pcs in func_decoded:
        if faddr in HOOKED_TARGETS or faddr in flags_live_on_ret or faddr in thunk_iat:
            continue
        if not (1 <= len(ordered_pcs) <= 6) or ordered_pcs[0] != faddr:
            continue
        last_ins = local_ins[ordered_pcs[-1]]
        if last_ins.mnemonic not in ("ret", "retn"):
            continue
        ok = True
        prev_pc = faddr
        prev_sz = local_ins[faddr].size
        for k in range(1, len(ordered_pcs)):
            kpc = ordered_pcs[k]
            if kpc != prev_pc + prev_sz:
                ok = False
                break
            prev_pc = kpc
            prev_sz = local_ins[kpc].size
        if not ok:
            continue
        stmts = []
        for k in range(len(ordered_pcs) - 1):
            kins = local_ins[ordered_pcs[k]]
            km = strip_mnem_prefix(kins.mnemonic)
            if (km in _LEAF_FORBID_OPS or kins.mnemonic.startswith(("rep", "lock"))
                    or (km.startswith("j") and km[1:] in CC_MAP)
                    or ins_reads_flags(kins)):
                ok = False
                break
            for op in kins.operands:
                if op.type == cx86.X86_OP_REG and op.reg in _LEAF_ESP_REGS:
                    ok = False; break
                if op.type == cx86.X86_OP_MEM and (op.mem.base in _LEAF_ESP_REGS or op.mem.index in _LEAF_ESP_REGS):
                    ok = False; break
            if not ok:
                break
            try:
                s = lift_instruction(kins, funcs, local_labels, switch_targets, iat, _dummy_unimpl,
                                     flags_dead=True, thunk_iat=thunk_iat)
            except Exception:
                ok = False
                break
            if not s or "recomp_" in s or "goto " in s or "return;" in s or "LIFT ERR" in s:
                ok = False
                break
            stmts.append(s)
        if not ok:
            continue
        ret_imm = (last_ins.operands[0].imm & 0xFFFF) if (last_ins.operands and last_ins.operands[0].type == cx86.X86_OP_IMM) else 0
        if ret_imm:
            stmts.append(f"cpu->esp += {ret_imm}u;")
        inline_leaf[faddr] = "/* inline ret */" if not stmts else ("{ " + " ".join(stmts) + " }")
    print(f"[lift] Inlineable tiny leaf functions: {len(inline_leaf)}")

    # Pre-scan functions whose entry is provably flags-dead (kills flags or calls/rets before any flag read)
    funcs_entry_flags_dead = set()
    for faddr, local_ins, _, ordered_pcs in func_decoded:
        if not ordered_pcs or ordered_pcs[0] != faddr:
            continue
        pc_cur = faddr
        dead_ok = False
        for _ in range(16):
            ins = local_ins.get(pc_cur)
            if ins is None:
                break
            if ins_reads_flags(ins):
                break
            m = strip_mnem_prefix(ins.mnemonic)
            if ins_kills_flags(ins) or m in ("call", "ret", "retn"):
                dead_ok = True
                break
            if m == "jmp" or (m.startswith("j") and m[1:] in CC_MAP):
                break
            pc_cur += ins.size
        if dead_ok:
            funcs_entry_flags_dead.add(faddr)

    # Pre-scan small acyclic leaf functions (2..24 insns, 0 calls) AND tiny 1-level C++ wrappers
    # (2..16 insns, 1..2 direct calls to non-wrapper functions) that are called directly, and emit
    # them as `static inline inl_fn_xxxxxxxx` in leaf_inline.h.
    # Map faddr -> bool (True if return address on [esp+0] is provably never read -> skip push32 write).
    direct_call_counts = collections.Counter()
    for _, local_ins, _, ordered_pcs in func_decoded:
        for pc in ordered_pcs:
            ins = local_ins[pc]
            if ins.mnemonic == "call" and ins.operands and ins.operands[0].type == cx86.X86_OP_IMM:
                direct_call_counts[ins.operands[0].imm & 0xFFFFFFFF] += 1
    static_inline_leaves = {}
    wrapper_cands = []
    for faddr, local_ins, _, ordered_pcs in func_decoded:
        ccnt = direct_call_counts.get(faddr, 0)
        if ccnt == 0 or faddr in HOOKED_TARGETS or faddr in inline_leaf or faddr in thunk_iat:
            continue
        n_ins = len(ordered_pcs)
        if not (2 <= n_ins <= 40) or ordered_pcs[0] != faddr:
            continue
        if n_ins > 32 and ccnt < 4:
            continue
        ok = True
        has_back_edge = False
        call_tgts = []
        for pc in ordered_pcs:
            ins = local_ins[pc]
            m = strip_mnem_prefix(ins.mnemonic)
            ops = ins.operands
            if m in ("int", "int3", "into", "hlt", "ud2", "retf", "iret", "iretd",
                     "loop", "loope", "loopz", "loopne", "loopnz", "jecxz"):
                ok = False; break
            if m == "call":
                if n_ins > 18 or len(call_tgts) >= 2 or not ops or ops[0].type != cx86.X86_OP_IMM:
                    ok = False; break
                ct = ops[0].imm & 0xFFFFFFFF
                if ct == faddr or ct == pc + ins.size or ct not in funcs:
                    ok = False; break
                call_tgts.append(ct)
                continue
            if m == "jmp" or (m.startswith("j") and m[1:] in CC_MAP):
                if not ops or ops[0].type != cx86.X86_OP_IMM:
                    ok = False; break
                tgt = ops[0].imm & 0xFFFFFFFF
                if tgt not in local_ins:
                    # Allow direct tail-call jmp to another function in tiny wrappers (<= 18 insns)
                    if m == "jmp" and n_ins <= 18 and len(call_tgts) < 2 and tgt in funcs and tgt != faddr:
                        call_tgts.append(tgt)
                        continue
                    ok = False; break
                if tgt <= pc:
                    has_back_edge = True
        if ok:
            if not call_tgts:
                if (not has_back_edge) or n_ins <= 22:
                    static_inline_leaves[faddr] = False
            else:
                if not has_back_edge:
                    wrapper_cands.append((faddr, n_ins, call_tgts))
    # Pass 1: 1-level wrappers / tail-call thunks that don't call other wrappers (acyclic DAG)
    wrapper_set = {fa for fa, _, _ in wrapper_cands}
    n_wrappers = 0
    remaining_wrappers = []
    for fa, n_ins, tgts in wrapper_cands:
        if all(t not in wrapper_set for t in tgts):
            static_inline_leaves[fa] = False
            n_wrappers += 1
        else:
            remaining_wrappers.append((fa, n_ins, tgts))
    # Pass 2: tiny 2-level wrappers (<= 14 insns, 1 call/tail-call) whose callee is now in static_inline_leaves
    rem_set = {fa for fa, _, _ in remaining_wrappers}
    for fa, n_ins, tgts in remaining_wrappers:
        if n_ins <= 14 and len(tgts) == 1 and all(t not in rem_set for t in tgts):
            static_inline_leaves[fa] = False
            n_wrappers += 1

    # Pre-scan ALL direct-called functions whose return address at [esp+0] is provably never read,
    # including across tail-calls (fixpoint). Allows replacing `push32(cpu, ret); fn_X()` with
    # `cpu->esp -= 4u; fn_X()` (~300k fewer 9-byte RAM writes & L1I bloat!).
    direct_noret_cand = set()
    tail_deps = {}
    for faddr, local_ins, _, ordered_pcs in func_decoded:
        if faddr in HOOKED_TARGETS or faddr in thunk_iat or not ordered_pcs or ordered_pcs[0] != faddr:
            continue
        noret = True
        ever_pushed = False
        stack_grown = False
        has_ebp_frame = False
        ext_jmps = []
        for pc in ordered_pcs:
            ins = local_ins[pc]
            m = strip_mnem_prefix(ins.mnemonic)
            ops = ins.operands
            if m in ("int", "int3", "into", "hlt", "ud2", "retf", "iret", "iretd"):
                noret = False; break
            if m == "jmp":
                if ops and ops[0].type == cx86.X86_OP_IMM:
                    tgt = ops[0].imm & 0xFFFFFFFF
                    if tgt not in local_ins:
                        if tgt in funcs and tgt not in HOOKED_TARGETS and tgt not in thunk_iat:
                            ext_jmps.append(tgt)
                        else:
                            noret = False; break
                elif pc in switch_targets:
                    for tgt in switch_targets[pc]:
                        if tgt not in local_ins:
                            if tgt in funcs and tgt not in HOOKED_TARGETS and tgt not in thunk_iat:
                                ext_jmps.append(tgt)
                            else:
                                noret = False; break
                    if not noret:
                        break
                else:
                    noret = False; break
            elif m == "push":
                ever_pushed = True
                stack_grown = True
            elif m == "pop":
                if not ever_pushed:
                    noret = False; break
            elif m == "leave":
                if not has_ebp_frame:
                    noret = False; break
                stack_grown = False
            elif (m == "add" and len(ops) == 2 and ops[0].type == cx86.X86_OP_REG
                  and ops[0].reg == cx86.X86_REG_ESP):
                stack_grown = False
            elif (m == "sub" and len(ops) == 2 and ops[0].type == cx86.X86_OP_REG
                  and ops[0].reg == cx86.X86_REG_ESP):
                stack_grown = True
            elif (m == "mov" and len(ops) == 2
                  and ops[0].type == cx86.X86_OP_REG and ops[0].reg == cx86.X86_REG_EBP
                  and ops[1].type == cx86.X86_OP_REG and ops[1].reg == cx86.X86_REG_ESP
                  and ever_pushed):
                has_ebp_frame = True
            elif (m == "mov" and len(ops) == 2
                  and ops[0].type == cx86.X86_OP_REG and ops[0].reg == cx86.X86_REG_ESP
                  and ops[1].type == cx86.X86_OP_REG and ops[1].reg == cx86.X86_REG_EBP
                  and has_ebp_frame):
                stack_grown = False
            else:
                for op in ops:
                    if op.type == cx86.X86_OP_REG and op.reg in _LEAF_ESP_REGS and m not in ("add", "sub", "and", "cmp"):
                        noret = False; break
                    elif op.type == cx86.X86_OP_MEM:
                        if op.mem.base in _LEAF_ESP_REGS and not stack_grown and op.mem.disp <= 0:
                            noret = False; break
                        if has_ebp_frame and op.mem.base == cx86.X86_REG_EBP and op.mem.disp == 4:
                            noret = False; break
                if not noret:
                    break
        if noret:
            direct_noret_cand.add(faddr)
            if ext_jmps:
                tail_deps[faddr] = ext_jmps
    # Fixpoint prune: remove any function that tail-calls a function not in direct_noret_cand
    changed = True
    while changed:
        changed = False
        for fa in list(tail_deps.keys()):
            if fa in direct_noret_cand:
                if any(t not in direct_noret_cand for t in tail_deps[fa]):
                    direct_noret_cand.discard(fa)
                    changed = True
    direct_noret_funcs = direct_noret_cand
    for _mva in NATIVE_MATH_OVERRIDES:
        direct_noret_funcs.add(_mva)
        static_inline_leaves[_mva] = True
    for fa in list(static_inline_leaves.keys()):
        static_inline_leaves[fa] = (fa in direct_noret_funcs)
    print(f"[lift] Static-inline leaf/wrapper functions (leaf_inline.h): {len(static_inline_leaves)} ({n_wrappers} 1-level/tail wrappers, {len(NATIVE_MATH_OVERRIDES)} native math overrides, zero-push32: {sum(1 for v in static_inline_leaves.values() if v)})")
    print(f"[lift] Direct zero-push32 functions: {len(direct_noret_funcs)}/{len(sorted_funcs)}")

    # Precompute which functions touch any XMM register (used by FastXmmLocal v2 DSE)
    _XMM_REG_SET = {cx86.X86_REG_XMM0, cx86.X86_REG_XMM1, cx86.X86_REG_XMM2, cx86.X86_REG_XMM3,
                    cx86.X86_REG_XMM4, cx86.X86_REG_XMM5, cx86.X86_REG_XMM6, cx86.X86_REG_XMM7}
    xmm_using_funcs = set()
    for faddr, local_ins, _ll, ordered_pcs in func_decoded:
        if faddr in NATIVE_MATH_OVERRIDES:
            continue
        for pc in ordered_pcs:
            ins = local_ins[pc]
            found_xmm = False
            for op in ins.operands:
                if op.type == cx86.X86_OP_REG and op.reg in _XMM_REG_SET:
                    found_xmm = True
                    break
            if found_xmm:
                xmm_using_funcs.add(faddr)
                break
    print(f"[lift] Functions touching XMM registers: {len(xmm_using_funcs)}/{len(func_decoded)}")

    func_bodies = []  # (addr, code_str)
    for faddr, local_ins, local_labels, ordered_pcs in func_decoded:
        if faddr in NATIVE_MATH_OVERRIDES:
            _nb = NATIVE_MATH_OVERRIDES[faddr]
            func_bodies.append((faddr, f"void fn_{faddr:08x}(RecompCpu *restrict cpu, uint8_t *restrict _mem) {{ (void)_mem;\n{_nb[1:]}"))
            continue
        # Emit C function
        lines = [f"void fn_{faddr:08x}(RecompCpu *restrict cpu, uint8_t *restrict _mem) {{ (void)_mem;"]
        flags_live_out = compute_flags_live_out(local_ins, ordered_pcs, switch_targets, ret_live=(faddr in flags_live_on_ret), entry_flags_dead=funcs_entry_flags_dead)
        label_in_count = collections.Counter()
        for pc in ordered_pcs:
            ins = local_ins[pc]
            m = strip_mnem_prefix(ins.mnemonic)
            if (m == "jmp" or (m.startswith("j") and m[1:] in CC_MAP)) and ins.operands and ins.operands[0].type == cx86.X86_OP_IMM:
                t = ins.operands[0].imm & 0xFFFFFFFF
                if t in local_labels:
                    label_in_count[t] += 1
            elif pc in switch_targets:
                for t in switch_targets[pc]:
                    if t in local_labels:
                        label_in_count[t] += 1
        # Identify potential cross-thread spinloop headers only, so tight compute
        # loops (e.g. fog-of-war / skinning / rendering) keep cpu->regs in registers!
        # A backward branch (t <= pc) gets a compiler memory barrier if the loop body:
        #   - contains any atomic/sync op (lock/xchg/cmpxchg/xadd/pause/*fence), OR
        #   - is a pure read-only wait loop (no guest memory writes and no calls), OR
        #   - is tiny (<= 6 instructions) with no calls.
        loop_headers = set()
        _SYNC_OPS = {"xchg", "cmpxchg", "cmpxchg8b", "xadd", "pause", "mfence", "lfence", "sfence"}
        _MEM_WRITE_OPS = {"push", "pushad", "pushfd", "stosb", "stosw", "stosd", "movsb", "movsw", "movsd", "fst", "fstp", "fist", "fistp", "fisttp"}
        back_edges = []
        for pc in ordered_pcs:
            ins = local_ins[pc]
            m = strip_mnem_prefix(ins.mnemonic)
            ops = ins.operands
            if m == "jmp" or (m.startswith("j") and m[1:] in CC_MAP) or m in ("jecxz", "loop", "loope", "loopz", "loopne", "loopnz"):
                if ops and ops[0].type == cx86.X86_OP_IMM:
                    t = ops[0].imm & 0xFFFFFFFF
                    if t in local_labels and t <= pc:
                        back_edges.append((t, pc))
                elif m == "jmp" and pc in switch_targets:
                    for t in switch_targets[pc]:
                        if t in local_labels and t <= pc:
                            back_edges.append((t, pc))
        if back_edges:
            pc_to_idx = {p: idx for idx, p in enumerate(ordered_pcs)}
            for t, bpc in back_edges:
                if t in loop_headers:
                    continue
                i0 = pc_to_idx.get(t)
                i1 = pc_to_idx.get(bpc)
                if i0 is None or i1 is None or i0 > i1:
                    loop_headers.add(t)
                    continue
                has_sync = False
                has_call = False
                has_write = False
                has_step = False
                for idx in range(i0, i1 + 1):
                    lins = local_ins[ordered_pcs[idx]]
                    lm = lins.mnemonic
                    base = strip_mnem_prefix(lm)
                    if lm.startswith("lock ") or base in _SYNC_OPS:
                        has_sync = True
                        break
                    if base == "call":
                        has_call = True
                    elif base in _MEM_WRITE_OPS:
                        has_write = True
                    elif base not in ("cmp", "test") and lins.operands and lins.operands[0].type == cx86.X86_OP_MEM:
                        has_write = True
                    elif base in ("add", "sub", "inc", "dec", "lea", "imul", "mul", "div", "idiv",
                                  "shl", "shr", "sar", "rol", "ror"):
                        has_step = True
                    elif (base == "mov" and len(lins.operands) == 2
                          and lins.operands[0].type == cx86.X86_OP_REG
                          and lins.operands[1].type == cx86.X86_OP_MEM
                          and lins.operands[1].mem.base == lins.operands[0].reg):
                        has_step = True  # linked-list pointer chase: mov reg, [reg + off]
                if has_sync or (not has_call and not has_write and not has_step and (i1 - i0 + 1) <= 8):
                    loop_headers.add(t)
        if ordered_pcs and ordered_pcs[0] != faddr and faddr in local_labels:
            lines.append(f"    goto L_{faddr:08x};")
        i = 0
        n_pcs = len(ordered_pcs)
        while i < n_pcs:
            pc = ordered_pcs[i]
            ins = local_ins[pc]
            if pc in local_labels:
                lines.append(f"L_{pc:08x}:;")
                if pc in loop_headers:
                    lines.append('    __asm__ volatile("" ::: "memory");')
            # Try fusing (cmp|neg|sub) + [0..2 flag-preserving ops] + `sbb reg, reg` (MSVC branchless bool idiom)
            if ins.mnemonic in ("cmp", "neg", "sub") and i + 1 < n_pcs:
                sbb_k = None
                prev_pc, prev_sz = pc, ins.size
                for k in range(i + 1, min(i + 4, n_pcs)):
                    kpc = ordered_pcs[k]
                    if kpc != prev_pc + prev_sz or kpc in local_labels:
                        break
                    kins = local_ins[kpc]
                    if (kins.mnemonic == "sbb" and len(kins.operands) == 2
                            and kins.operands[0].type == cx86.X86_OP_REG
                            and kins.operands[1].type == cx86.X86_OP_REG
                            and kins.operands[0].reg == kins.operands[1].reg
                            and kins.operands[0].size == 4
                            and not flags_live_out[kpc]):
                        sbb_k = k
                        break
                    if kins.mnemonic not in FLAG_PRESERVING_SAFE:
                        break
                    prev_pc, prev_sz = kpc, kins.size
                if sbb_k is not None:
                    sins = local_ins[ordered_pcs[sbb_k]]
                    dst_r = REG32.get(sins.operands[0].reg)
                    if dst_r is not None:
                        sbb_stmt = None
                        if ins.mnemonic == "cmp":
                            cond = build_cmp_test_cc_cond(ins, "b")
                            if cond is not None:
                                sbb_stmt = f"uint32_t _cf = ({cond}) ? 0xFFFFFFFFu : 0u;"
                        elif ins.mnemonic == "sub":
                            sbb_stmt = build_alu_cc_stmt(ins, "b")
                            if sbb_stmt is not None:
                                sbb_stmt = sbb_stmt + " uint32_t _cf = _fc ? 0xFFFFFFFFu : 0u;"
                        elif ins.mnemonic == "neg" and ins.operands and ins.operands[0].type == cx86.X86_OP_REG and ins.operands[0].size in (1, 2, 4):
                            nsz = ins.operands[0].size
                            rv = read_op(ins.operands[0], nsz)
                            nty = {1: "uint8_t", 2: "uint16_t", 4: "uint32_t"}[nsz]
                            wr = write_op(ins.operands[0], f"({nty})(0u - _nv)", nsz)
                            sbb_stmt = f"{nty} _nv = ({nty})({rv}); uint32_t _cf = (_nv != 0u) ? 0xFFFFFFFFu : 0u; {wr}"
                        if sbb_stmt is not None:
                            lines.append(f"    {{ {sbb_stmt}")
                            for mid_i in range(i + 1, sbb_k):
                                mins = local_ins[ordered_pcs[mid_i]]
                                try:
                                    ms = lift_instruction(mins, funcs, local_labels, switch_targets, iat, unimpl_counts,
                                                          flags_dead=True, thunk_iat=thunk_iat, inline_leaf=inline_leaf,
                                                          static_inline_leaves=static_inline_leaves)
                                except Exception as e:
                                    ms = f"/* LIFT ERR 0x{mins.address:08x}: {e} */"
                                lines.append(f"    {ms}")
                            lines.append(f"    {dst_r} = _cf; }}")
                            i = sbb_k + 1
                            continue
            # Try fusing (cmp|test|sub|dec|add|inc|and|or|xor|comiss|ucomiss|comisd|ucomisd|fcomi*)
            # + [0..5 flag-preserving ops] + (jcc|setcc|cmovcc) when flags are dead after the consumer.
            if ins.mnemonic in ("cmp", "test", "sub", "dec", "add", "inc", "and", "or", "xor",
                                "comiss", "ucomiss", "comisd", "ucomisd", "fcomi", "fucomi", "fcomip", "fucomip") and i + 1 < n_pcs:
                is_cmp_test = ins.mnemonic in ("cmp", "test")
                is_fp_cmp = ins.mnemonic in _FP_CMP_OPS
                fused_k = None
                fused_kind = None
                fused_cc = None
                prev_pc = pc
                prev_sz = ins.size
                for k in range(i + 1, min(i + 7, n_pcs)):
                    kpc = ordered_pcs[k]
                    if kpc != prev_pc + prev_sz or kpc in local_labels:
                        break
                    kins = local_ins[kpc]
                    kind, cc = extract_flag_consumer_cc(kins)
                    if kind is not None:
                        if not flags_live_out[kpc]:
                            if is_cmp_test and build_cmp_test_cc_cond(ins, cc) is not None:
                                fused_k, fused_kind, fused_cc = k, kind, cc
                            elif is_fp_cmp and build_fp_cc_stmt(ins, cc) is not None:
                                fused_k, fused_kind, fused_cc = k, kind, cc
                            elif not is_cmp_test and not is_fp_cmp and build_alu_cc_stmt(ins, cc) is not None:
                                fused_k, fused_kind, fused_cc = k, kind, cc
                        break
                    if kins.mnemonic not in FLAG_PRESERVING_SAFE:
                        break
                    prev_pc = kpc
                    prev_sz = kins.size
                if fused_k is not None:
                    jpc = ordered_pcs[fused_k]
                    jins = local_ins[jpc]
                    if is_cmp_test and fused_k == i + 1:
                        cond = build_cmp_test_cc_cond(ins, fused_cc)
                        lines.append(f"    {emit_fused_consumer(fused_kind, jins, cond, funcs, local_labels)}")
                    else:
                        if is_cmp_test:
                            cond = build_cmp_test_cc_cond(ins, fused_cc)
                            lines.append(f"    {{ int _fc = {cond};")
                        elif is_fp_cmp:
                            fp_stmt = build_fp_cc_stmt(ins, fused_cc)
                            lines.append(f"    {{ {fp_stmt}")
                        else:
                            alu_stmt = build_alu_cc_stmt(ins, fused_cc)
                            lines.append(f"    {{ {alu_stmt}")
                        for mid_i in range(i + 1, fused_k):
                            mins = local_ins[ordered_pcs[mid_i]]
                            try:
                                ms = lift_instruction(mins, funcs, local_labels, switch_targets, iat, unimpl_counts, flags_dead=True)
                            except Exception as e:
                                ms = f"/* LIFT ERR 0x{mins.address:08x}: {e} */"
                            lines.append(f"    {ms}")
                        lines.append(f"    {emit_fused_consumer(fused_kind, jins, '_fc', funcs, local_labels)} }}")
                    fall = jpc + jins.size
                    if fused_k + 1 >= n_pcs or ordered_pcs[fused_k + 1] != fall:
                        if fall in local_labels:
                            lines.append(f"    goto L_{fall:08x};")
                        elif fall in funcs:
                            lines.append(f"    {branch_target_call(fall, funcs)}")
                    i = fused_k + 1
                    continue
            # Try fusing legacy x87 fcom*/fucom*/ftst + fnstsw ax (and comis*/ucomis*/fcomi* + lahf)
            # + test ah, imm + jcc/setcc/cmovcc.
            if ins.mnemonic in _FCOM_OPS or ins.mnemonic in _FP_CMP_OPS:
                fcom_res = _try_fuse_fcom_fnstsw(ordered_pcs, local_ins, local_labels, flags_live_out, i)
                if fcom_res is not None:
                    fcom_end_k, fcom_stmt, fcom_mids, fcom_kind, fcom_jins = fcom_res
                    fcom_jpc = ordered_pcs[fcom_end_k]
                    lines.append(f"    {{ {fcom_stmt}")
                    for mid_i in fcom_mids:
                        mins = local_ins[ordered_pcs[mid_i]]
                        try:
                            ms = lift_instruction(mins, funcs, local_labels, switch_targets, iat, unimpl_counts, flags_dead=True, thunk_iat=thunk_iat)
                        except Exception as e:
                            ms = f"/* LIFT ERR 0x{mins.address:08x}: {e} */"
                        lines.append(f"    {ms}")
                    lines.append(f"    {emit_fused_consumer(fcom_kind, fcom_jins, '_fc', funcs, local_labels)} }}")
                    fall = fcom_jpc + fcom_jins.size
                    if fcom_end_k + 1 >= n_pcs or ordered_pcs[fcom_end_k + 1] != fall:
                        if fall in local_labels:
                            lines.append(f"    goto L_{fall:08x};")
                        elif fall in funcs:
                            lines.append(f"    {branch_target_call(fall, funcs)}")
                    i = fcom_end_k + 1
                    continue
            # Try promoting closed multi-depth x87 chains (depth 0 -> 1..6 -> 0) into local
            # `double _f0.._f5` registers so Clang keeps full 3D expressions in XMM registers.
            x87_res = _try_promote_x87_chain(ordered_pcs, local_ins, local_labels, i, iat=iat, thunk_iat=thunk_iat, flags_live_out=flags_live_out, label_in_count=label_in_count)
            if x87_res is not None:
                x87_end_k, x87_max_d, x87_steps = x87_res
                end_ins = local_ins[ordered_pcs[x87_end_k]]
                if (
                    x87_end_k == i + 1
                    and ins.mnemonic == "fld"
                    and end_ins.mnemonic == "fstp"
                    and ins.operands[0].type == cx86.X86_OP_MEM
                    and end_ins.operands[0].type == cx86.X86_OP_MEM
                    and ins.operands[0].size == 4
                    and end_ins.operands[0].size == 4
                ):
                    lines.append(f"    mem_w32(cpu, {mem_addr_fast(end_ins.operands[0])}, mem_r32(cpu, {mem_addr_fast(ins.operands[0])}));")
                else:
                    decls = ", ".join(f"_f{d}" for d in range(x87_max_d))
                    lines.append(f"    {{ double {decls};")
                    for skind, spayload in x87_steps:
                        if skind == "raw":
                            lines.append(f"    {spayload}")
                        elif skind == "consumer":
                            ckind, cjins = spayload
                            lines.append(f"    {emit_fused_consumer(ckind, cjins, '_fc', funcs, local_labels)} }}")
                        else:
                            mins = local_ins[spayload]
                            fdead = True if skind == "int_dead" else (not flags_live_out[spayload])
                            try:
                                ms = lift_instruction(mins, funcs, local_labels, switch_targets, iat, unimpl_counts,
                                                      flags_dead=fdead, thunk_iat=thunk_iat)
                            except Exception as e:
                                ms = f"/* LIFT ERR 0x{spayload:08x}: {e} */"
                            lines.append(f"    {ms}")
                    lines.append("    }")
                fall = ordered_pcs[x87_end_k] + end_ins.size
                if x87_end_k + 1 >= n_pcs or ordered_pcs[x87_end_k + 1] != fall:
                    if fall in local_labels:
                        lines.append(f"    goto L_{fall:08x};")
                    elif fall in funcs:
                        lines.append(f"    {branch_target_call(fall, funcs)}")
                i = x87_end_k + 1
                continue
            # Batch standard MSVC function prolog: `push ebp; mov ebp, esp; [sub esp, imm]; [push reg...]`
            if (ins.mnemonic == "push" and len(ins.operands) == 1
                    and ins.operands[0].type == cx86.X86_OP_REG
                    and ins.operands[0].reg == cx86.X86_REG_EBP
                    and i + 1 < n_pcs):
                p1 = ordered_pcs[i + 1]
                if p1 == pc + ins.size and p1 not in local_labels:
                    ins1 = local_ins[p1]
                    if (ins1.mnemonic == "mov" and len(ins1.operands) == 2
                            and ins1.operands[0].type == cx86.X86_OP_REG and ins1.operands[0].reg == cx86.X86_REG_EBP
                            and ins1.operands[1].type == cx86.X86_OP_REG and ins1.operands[1].reg == cx86.X86_REG_ESP):
                        pk = i + 2
                        pp_pc, pp_sz = p1, ins1.size
                        sub_imm = 0
                        if pk < n_pcs:
                            p2 = ordered_pcs[pk]
                            if p2 == pp_pc + pp_sz and p2 not in local_labels and not flags_live_out[p2]:
                                ins2 = local_ins[p2]
                                if (ins2.mnemonic == "sub" and len(ins2.operands) == 2
                                        and ins2.operands[0].type == cx86.X86_OP_REG and ins2.operands[0].reg == cx86.X86_REG_ESP
                                        and ins2.operands[1].type == cx86.X86_OP_IMM):
                                    sub_imm = ins2.operands[1].imm & 0xFFFFFFFF
                                    pp_pc, pp_sz = p2, ins2.size
                                    pk += 1
                        reg_pushes = []
                        while pk < n_pcs and len(reg_pushes) < 6:
                            kpc = ordered_pcs[pk]
                            if kpc != pp_pc + pp_sz or kpc in local_labels:
                                break
                            kins = local_ins[kpc]
                            if (kins.mnemonic == "push" and len(kins.operands) == 1
                                    and kins.operands[0].type == cx86.X86_OP_REG
                                    and kins.operands[0].size == 4
                                    and kins.operands[0].reg not in _LEAF_ESP_REGS
                                    and kins.operands[0].reg in REG32):
                                reg_pushes.append(REG32[kins.operands[0].reg])
                                pp_pc, pp_sz = kpc, kins.size
                                pk += 1
                            else:
                                break
                        parts = ["{ uint32_t _sp = cpu->esp - 4u; uint8_t *_s = _mem + (uintptr_t)_sp; uint32_t _pv = cpu->ebp; memcpy(_s, &_pv, 4); cpu->ebp = _sp;"]
                        if sub_imm:
                            parts.append(f"_sp -= 0x{sub_imm:x}u; _s -= 0x{sub_imm:x}u;")
                        for bi, rname in enumerate(reg_pushes):
                            parts.append(f"_pv = {rname}; memcpy(_s - {(bi + 1) * 4}, &_pv, 4);")
                        if reg_pushes:
                            parts.append(f"cpu->esp = _sp - {len(reg_pushes) * 4}u; }}")
                        else:
                            parts.append("cpu->esp = _sp; }")
                        lines.append("    " + " ".join(parts))
                        end_idx = pk - 1
                        end_ins = local_ins[ordered_pcs[end_idx]]
                        fall = ordered_pcs[end_idx] + end_ins.size
                        if end_idx + 1 >= n_pcs or ordered_pcs[end_idx + 1] != fall:
                            if fall in local_labels:
                                lines.append(f"    goto L_{fall:08x};")
                            elif fall in funcs:
                                lines.append(f"    {branch_target_call(fall, funcs)}")
                        i = end_idx + 1
                        continue
            # Batch consecutive 32-bit pushes (and optional trailing zero-push32 direct call or recomp_call)
            # into a single base pointer `_mem + cpu->esp` with constant offsets (eliminates
            # serial `addq $-4` + `movl %eax, %eax` zero-extend chains on x86-64!).
            if ins.mnemonic == "push" and len(ins.operands) == 1:
                def _push_ok(pins):
                    if pins.mnemonic != "push" or len(pins.operands) != 1:
                        return False
                    po = pins.operands[0]
                    if po.type == cx86.X86_OP_IMM:
                        return True
                    if po.size != 4:
                        return False
                    if po.type == cx86.X86_OP_REG:
                        return po.reg not in _LEAF_ESP_REGS and po.reg in REG32
                    if po.type == cx86.X86_OP_MEM:
                        return po.mem.base not in _LEAF_ESP_REGS and po.mem.index not in _LEAF_ESP_REGS
                    return False
                if _push_ok(ins):
                    pk = i + 1
                    pp_pc, pp_sz = pc, ins.size
                    while pk < n_pcs and pk < i + 12:
                        kpc = ordered_pcs[pk]
                        if kpc != pp_pc + pp_sz or kpc in local_labels:
                            break
                        kins = local_ins[kpc]
                        if not _push_ok(kins):
                            break
                        pp_pc, pp_sz = kpc, kins.size
                        pk += 1
                    # Check if followed by 0..2 safe non-ESP mov/lea ops (e.g. MSVC thiscall `mov ecx, this`)
                    # and a zero-push32 direct call OR an indirect recomp_call.
                    trail_call = None
                    trail_rcall_ret = None
                    mid_setup_pcs = []
                    scan_k = pk
                    scan_pc, scan_sz = pp_pc, pp_sz
                    for _step in range(3):
                        if scan_k >= n_pcs:
                            break
                        cpc = ordered_pcs[scan_k]
                        if cpc != scan_pc + scan_sz or cpc in local_labels:
                            break
                        cins = local_ins[cpc]
                        if cins.mnemonic == "call" and cins.operands:
                            if cins.operands[0].type == cx86.X86_OP_IMM:
                                ct = cins.operands[0].imm & 0xFFFFFFFF
                                if ct != cpc + cins.size and ct not in thunk_iat and not (ct in inline_leaf and not flags_live_out[cpc]):
                                    if ct in static_inline_leaves and static_inline_leaves[ct]:
                                        trail_call = (scan_k, f"inl_fn_{ct:08x}(cpu, _mem);")
                                    elif ct in direct_noret_funcs and ct in funcs and ct not in HOOKED_TARGETS:
                                        trail_call = (scan_k, f"fn_{ct:08x}(cpu, _mem);")
                            else:
                                co = cins.operands[0]
                                is_iat_mem = (co.type == cx86.X86_OP_MEM and co.mem.base == 0
                                              and co.mem.index == 0 and (co.mem.disp & 0xFFFFFFFF) in iat)
                                is_devirt_mem = (co.type == cx86.X86_OP_MEM and co.mem.base == 0
                                                 and co.mem.index == 0 and (co.mem.disp & 0xFFFFFFFF) in DEVIRT_MEM_CALLS)
                                esp_in_co = ((co.type == cx86.X86_OP_REG and co.reg in _LEAF_ESP_REGS)
                                             or (co.type == cx86.X86_OP_MEM and (co.mem.base in _LEAF_ESP_REGS or co.mem.index in _LEAF_ESP_REGS)))
                                if is_devirt_mem:
                                    dt = DEVIRT_MEM_CALLS[co.mem.disp & 0xFFFFFFFF]
                                    trail_call = (scan_k, f"inl_fn_{dt:08x}(cpu, _mem);")
                                elif not is_iat_mem and not esp_in_co:
                                    texpr = read_op(co, 4)
                                    trail_rcall_ret = cpc + cins.size
                                    trail_call = (scan_k, f"{{ uint32_t _t = {texpr}; recomp_call(cpu, _t); }}")
                            break
                        if _step < 2 and cins.mnemonic in ("mov", "lea", "movzx", "movsx"):
                            esp_used = False
                            for co in cins.operands:
                                if co.type == cx86.X86_OP_REG and co.reg in _LEAF_ESP_REGS:
                                    esp_used = True; break
                                if co.type == cx86.X86_OP_MEM and (co.mem.base in _LEAF_ESP_REGS or co.mem.index in _LEAF_ESP_REGS):
                                    esp_used = True; break
                            if not esp_used:
                                mid_setup_pcs.append(cpc)
                                scan_pc, scan_sz = cpc, cins.size
                                scan_k += 1
                                continue
                        break
                    if trail_call is None:
                        mid_setup_pcs = []
                    n_pushes = pk - i
                    if n_pushes >= 2 or trail_call is not None:
                        parts = ["{ uint8_t *_s = _mem + (uintptr_t)cpu->esp; uint32_t _pv;"]
                        for bi in range(n_pushes):
                            bo = local_ins[ordered_pcs[i + bi]].operands[0]
                            val_expr = read_op(bo, 4)
                            parts.append(f"_pv = (uint32_t)({val_expr}); memcpy(_s - {(bi + 1) * 4}, &_pv, 4);")
                        if trail_rcall_ret is not None:
                            parts.append(f"_pv = 0x{trail_rcall_ret:08x}u; memcpy(_s - {(n_pushes + 1) * 4}, &_pv, 4);")
                        total_sub = (n_pushes + (1 if trail_call is not None else 0)) * 4
                        parts.append(f"cpu->esp -= {total_sub}u; }}")
                        for mpc in mid_setup_pcs:
                            mins = local_ins[mpc]
                            try:
                                ms = lift_instruction(mins, funcs, local_labels, switch_targets, iat, unimpl_counts,
                                                      flags_dead=not flags_live_out[mpc], thunk_iat=thunk_iat)
                            except Exception as e:
                                ms = f"/* LIFT ERR 0x{mpc:08x}: {e} */"
                            parts.append(ms)
                        if trail_call is not None:
                            parts.append(trail_call[1])
                            end_idx = trail_call[0]
                        else:
                            end_idx = pk - 1
                        lines.append("    " + " ".join(parts))
                        end_ins = local_ins[ordered_pcs[end_idx]]
                        fall = ordered_pcs[end_idx] + end_ins.size
                        if end_idx + 1 >= n_pcs or ordered_pcs[end_idx + 1] != fall:
                            if fall in local_labels:
                                lines.append(f"    goto L_{fall:08x};")
                            elif fall in funcs:
                                lines.append(f"    {branch_target_call(fall, funcs)}")
                        i = end_idx + 1
                        continue
            # Batch consecutive 32-bit `pop reg` (and optional trailing `ret [imm]`)
            if (ins.mnemonic == "pop" and len(ins.operands) == 1
                    and ins.operands[0].type == cx86.X86_OP_REG
                    and ins.operands[0].size == 4
                    and ins.operands[0].reg not in _LEAF_ESP_REGS
                    and ins.operands[0].reg in REG32):
                pk = i + 1
                pp_pc, pp_sz = pc, ins.size
                while pk < n_pcs and pk < i + 8:
                    kpc = ordered_pcs[pk]
                    if kpc != pp_pc + pp_sz or kpc in local_labels:
                        break
                    kins = local_ins[kpc]
                    if not (kins.mnemonic == "pop" and len(kins.operands) == 1
                            and kins.operands[0].type == cx86.X86_OP_REG
                            and kins.operands[0].size == 4
                            and kins.operands[0].reg not in _LEAF_ESP_REGS
                            and kins.operands[0].reg in REG32):
                        break
                    pp_pc, pp_sz = kpc, kins.size
                    pk += 1
                trail_ret = None
                if pk < n_pcs:
                    rpc = ordered_pcs[pk]
                    if rpc == pp_pc + pp_sz and rpc not in local_labels:
                        rins = local_ins[rpc]
                        if rins.mnemonic in ("ret", "retn"):
                            rimm = (rins.operands[0].imm & 0xFFFF) if (rins.operands and rins.operands[0].type == cx86.X86_OP_IMM) else 0
                            trail_ret = (pk, 4 + rimm)
                n_pops = pk - i
                if n_pops >= 2 or trail_ret is not None:
                    parts = ["{ const uint8_t *_s = _mem + (uintptr_t)cpu->esp; uint32_t _pv;"]
                    for bi in range(n_pops):
                        reg_s = REG32[local_ins[ordered_pcs[i + bi]].operands[0].reg]
                        parts.append(f"memcpy(&_pv, _s + {bi * 4}, 4); {reg_s} = _pv;")
                    total_add = n_pops * 4 + (trail_ret[1] if trail_ret is not None else 0)
                    if trail_ret is not None:
                        parts.append(f"cpu->esp += {total_add}u; return; }}")
                        lines.append("    " + " ".join(parts))
                        i = trail_ret[0] + 1
                        continue
                    else:
                        parts.append(f"cpu->esp += {total_add}u; }}")
                        lines.append("    " + " ".join(parts))
                        end_idx = pk - 1
                        end_ins = local_ins[ordered_pcs[end_idx]]
                        fall = ordered_pcs[end_idx] + end_ins.size
                        if end_idx + 1 >= n_pcs or ordered_pcs[end_idx + 1] != fall:
                            if fall in local_labels:
                                lines.append(f"    goto L_{fall:08x};")
                            elif fall in funcs:
                                lines.append(f"    {branch_target_call(fall, funcs)}")
                        i = end_idx + 1
                        continue
            try:
                stmt = lift_instruction(ins, funcs, local_labels, switch_targets, iat, unimpl_counts,
                                        flags_dead=not flags_live_out[pc], thunk_iat=thunk_iat,
                                        inline_leaf=inline_leaf, static_inline_leaves=static_inline_leaves,
                                        direct_noret_funcs=direct_noret_funcs)
            except Exception as ex:
                unimpl_counts[f"ERR:{ins.mnemonic}({ex})"] += 1
                esc = f"{ins.mnemonic} {ins.op_str}".replace('"', '\\"')
                stmt = f"recomp_unimplemented(cpu, 0x{pc:08x}u, \"{esc}\"); return;"
            lines.append(f"    {stmt}")
            # If next instruction in linear order isn't pc + ins.size and this ins falls through
            mnem = ins.mnemonic
            if mnem not in ("ret", "retn", "jmp", "int3", "ud2"):
                fall = pc + ins.size
                if i + 1 >= n_pcs or ordered_pcs[i + 1] != fall:
                    if fall in local_labels:
                        lines.append(f"    goto L_{fall:08x};")
                    elif fall in funcs:
                        lines.append(f"    {branch_target_call(fall, funcs)}")
            i += 1
        lines.append("}")
        lines = localize_xmm_blocks(lines, xmm_using_funcs)
        func_bodies.append((faddr, "\n".join(lines)))

    # Write funcs.h
    with open(out_dir / "funcs.h", "w") as f:
        f.write("#ifndef RECOMP_FUNCS_H\n#define RECOMP_FUNCS_H\n#include \"recomp_cpu.h\"\n")
        for addr, _ in func_bodies:
            f.write(f"void fn_{addr:08x}(RecompCpu *restrict cpu, uint8_t *restrict _mem);\n")
        f.write("#endif\n")

    # Write leaf_inline.h
    with open(out_dir / "leaf_inline.h", "w") as f:
        f.write("#ifndef RECOMP_LEAF_INLINE_H\n#define RECOMP_LEAF_INLINE_H\n#include \"recomp_cpu.h\"\n#include \"funcs.h\"\n\n")
        for addr, _ in func_bodies:
            if addr in static_inline_leaves:
                f.write(f"static inline void inl_fn_{addr:08x}(RecompCpu *restrict cpu, uint8_t *restrict _mem);\n")
        f.write("\n")
        for addr, body in func_bodies:
            if addr in static_inline_leaves:
                inl_body = body.replace(f"void fn_{addr:08x}(", f"static inline void inl_fn_{addr:08x}(", 1)
                f.write(inl_body)
                f.write("\n\n")
        f.write("#endif\n")

    # Write sharded chunks
    chunk_size = (len(func_bodies) + num_chunks - 1) // num_chunks
    for ci in range(num_chunks):
        sub = func_bodies[ci * chunk_size : (ci + 1) * chunk_size]
        with open(out_dir / f"chunk_{ci:02d}.c", "w") as f:
            f.write('#define RECOMP_LIFTED_UNIT 1\n#include "recomp_cpu.h"\n#include "funcs.h"\n#include "leaf_inline.h"\n\n')
            for _, body in sub:
                f.write(body)
                f.write("\n\n")

    # Write dispatch.c
    with open(out_dir / "dispatch.c", "w") as f:
        f.write('#include "recomp_cpu.h"\n#include "funcs.h"\n\n')
        f.write("const RecompDispatchEntry g_recomp_dispatch_table[] = {\n")
        for addr, _ in func_bodies:
            f.write(f"    {{ 0x{addr:08x}u, fn_{addr:08x} }},\n")
        f.write("};\n")
        f.write(f"const size_t g_recomp_dispatch_count = {len(func_bodies)}u;\n")

    print(f"[lift] Generated {num_chunks} chunks + dispatch.c in {out_dir} ({time.time()-t0:.2f}s)")
    if unimpl_counts:
        print(f"[lift] Unimplemented mnemonics ({sum(unimpl_counts.values())} total): {unimpl_counts.most_common(25)}")
    else:
        print("[lift] ZERO unimplemented mnemonics!")


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("exe", nargs="?", default="extracted/bin/fileset.IX86/Versions/Base15405/SC2.exe")
    p.add_argument("--dll", action="append", default=[], help="Extra PE DLL to lift, optionally path@0xBASE")
    p.add_argument("-o", "--out", default="generated")
    p.add_argument("-j", "--chunks", type=int, default=64)
    p.add_argument("--pure", action="store_true", help="Use pure-Python x86 decoder instead of Capstone")
    args = p.parse_args()
    specs = [(Path(args.exe), None)]
    for spec in args.dll:
        if "@" in spec:
            dpath, bstr = spec.rsplit("@", 1)
            specs.append((Path(dpath), int(bstr, 0)))
        else:
            specs.append((Path(spec), None))
    discover_and_lift(specs, Path(args.out), args.chunks)
