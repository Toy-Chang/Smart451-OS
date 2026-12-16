#!/usr/bin/env python3
"""Static cross-reference helper for ARM/Thumb WinCE PE files (MSVC literal-pool style).

Needs capstone (pip install capstone; kept in a throw-away venv, not on the card).
  xref.py FILE str  <text>            -> code sites that load the address of a UTF-16/ASCII string
  xref.py FILE imp  <ordinal|name>    -> code sites that call an imported function (via IAT)
  xref.py FILE dis  <rva_hex> [n]     -> disassemble n instructions from an RVA (ARM or Thumb, auto-detected)
For every site the containing function start (last PUSH {..lr}) is shown, plus the nearby
constants loaded from literal pools, which is where IOCTL codes / message ids show up.
Read-only analysis of a copied file; never runs it.
"""
import struct, sys, os
sys.path.insert(0, os.path.dirname(__file__))
from pe_scan import PE
from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB, CS_MODE_ARM

data = open(sys.argv[1], "rb").read()
pe = PE(data)
BASE = pe.base
text = [s for s in pe.secs if s["name"] == ".text"][0]
T0, TN = text["vaddr"], text["vaddr"] + text["raw_size"]
def _mode():
    """Machine 0x1c2 only means 'interworking'; decide by counting prologues."""
    t = data[text["raw_off"]:text["raw_off"] + text["raw_size"]]
    arm = sum(1 for i in range(0, len(t) - 3, 4) if (struct.unpack_from("<I", t, i)[0] & 0xFFFF4000) == 0xE92D4000)
    th = sum(1 for i in range(0, len(t) - 1, 2) if (struct.unpack_from("<H", t, i)[0] & 0xFF00) == 0xB500)
    return th > arm
thumb = _mode()
md = Cs(CS_ARCH_ARM, CS_MODE_THUMB if thumb else CS_MODE_ARM)
md.detail = False


def rd(rva, n):
    o = pe.off(rva)
    return data[o:o + n] if o is not None else b""


def dword(rva):
    b = rd(rva, 4)
    return struct.unpack("<I", b)[0] if len(b) == 4 else None


def pool_refs(value):
    """RVAs inside .text whose 4-byte aligned content equals value."""
    t = rd(T0, TN - T0)
    want = struct.pack("<I", value)
    out, i = [], t.find(want)
    while i >= 0:
        if i % 4 == 0:
            out.append(T0 + i)
        i = t.find(want, i + 1)
    return out


def ldr_sites(pool_rva, back=1024):
    """LDR Rd,[PC,#imm] that address pool_rva (ARM: imm12, +-4 KB; Thumb: 0x48xx, +1 KB)."""
    sites = []
    if not thumb:
        for a in range(max(T0, (pool_rva - 4096) & ~3), min(TN, pool_rva + 4096), 4):
            w = struct.unpack("<I", rd(a, 4))[0]
            if (w & 0x0F7F0000) == 0x051F0000:
                imm = w & 0xFFF
                if a + 8 + (imm if (w >> 23) & 1 else -imm) == pool_rva:
                    sites.append((a, (w >> 12) & 15))
        return sites
    for a in range(max(T0, pool_rva - back), pool_rva, 2):
        h = struct.unpack("<H", rd(a, 2))[0]
        if (h & 0xF800) == 0x4800:
            tgt = ((a + 4) & ~3) + (h & 0xFF) * 4
            if tgt == pool_rva:
                sites.append((a, (h >> 8) & 7))
    return sites


def func_start(rva, limit=4096):
    if not thumb:
        for a in range(rva & ~3, max(T0, rva - limit), -4):
            if (struct.unpack("<I", rd(a, 4))[0] & 0xFFFF4000) == 0xE92D4000:   # STMFD sp!,{..lr}
                return a
        return None
    for a in range(rva, max(T0, rva - limit), -2):
        h = struct.unpack("<H", rd(a, 2))[0]
        if (h & 0xFF00) == 0xB500:          # PUSH {...,LR}
            return a
    return None


def dis(rva, n=40):
    code = rd(rva, n * 4)
    lines = []
    for ins in md.disasm(code, BASE + rva):
        r = ins.address - BASE
        extra = ""
        tgt = None
        if ins.mnemonic.startswith("ldr") and "[pc" in ins.op_str:
            if thumb:
                h = struct.unpack("<H", rd(r, 2))[0]
                if (h & 0xF800) == 0x4800:
                    tgt = ((r + 4) & ~3) + (h & 0xFF) * 4
            else:
                w = struct.unpack("<I", rd(r, 4))[0]
                if (w & 0x0F7F0000) == 0x051F0000:
                    tgt = r + 8 + ((w & 0xFFF) if (w >> 23) & 1 else -(w & 0xFFF))
        if tgt is not None:
                v = dword(tgt)
                extra = "   ; =0x%08x" % v if v is not None else ""
                if v is not None and BASE <= v < BASE + 0x400000:
                    s = rd(v - BASE, 80)
                    if len(s) > 4 and s[1] == 0 and 32 <= s[0] < 127:
                        try:
                            extra += ' L"%s"' % s.decode("utf-16le").split("\0")[0][:40]
                        except Exception:
                            pass
        lines.append("  %06x: %-8s %s%s" % (r, ins.mnemonic, ins.op_str, extra))
        if len(lines) >= n:
            break
    return "\n".join(lines)


def find_string(txt):
    out = []
    for enc in ("utf-16le", "latin1"):
        pat = txt.encode(enc) + (b"\0\0" if enc == "utf-16le" else b"\0")
        i = data.find(pat)
        while i >= 0:
            for s in pe.secs:
                if s["raw_off"] <= i < s["raw_off"] + s["raw_size"]:
                    out.append(i - s["raw_off"] + s["vaddr"])
            i = data.find(pat, i + 1)
    return out


def iat_slots(key):
    """RVA of IAT slots for an import given by '#ordinal' or name."""
    rva, _ = pe.dirs[1]
    o = pe.off(rva); res = []
    while True:
        ilt, _, _, name, iat = struct.unpack_from("<IIIII", data, o)
        if not (ilt or name or iat):
            break
        k = 0
        while True:
            v = dword((ilt or iat) + 4 * k)
            if not v:
                break
            nm = "#%d" % (v & 0xFFFF) if v & 0x80000000 else pe.cstr((v & 0x7FFFFFFF) + 2)
            if nm == key:
                res.append(iat + 4 * k)
            k += 1
        o += 20
    return res


if __name__ == "__main__":
    mode, arg = sys.argv[2], sys.argv[3]
    if mode == "dis":
        print(dis(int(arg, 16), int(sys.argv[4]) if len(sys.argv) > 4 else 40)); sys.exit()
    if mode == "str":
        targets = find_string(arg)
    else:
        targets = iat_slots(arg if arg.startswith("#") or not arg.isdigit() else "#" + arg)
    print("targets:", [hex(t) for t in targets])
    for t in targets:
        for p in pool_refs(BASE + t):
            for site, reg in ldr_sites(p):
                f = func_start(site)
                print("== site %06x (r%d) pool %06x func %s" % (site, reg, p, hex(f) if f else "?"))
                print(dis(site - 16, int(sys.argv[4]) if len(sys.argv) > 4 else 24))
