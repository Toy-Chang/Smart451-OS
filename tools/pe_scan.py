#!/usr/bin/env python3
"""Dependency-free PE static scanner for WinCE binaries (Python 3.8+, stdlib only).

Usage: pe_scan.py FILE [FILE ...] > out.json
Reports: header fields, sections, imports (by name / ordinal), exports, resource types,
selected ASCII/UTF-16LE strings. Read-only; never executes the target.
"""
import json, struct, sys, re, hashlib, datetime

MACHINE = {0x1c0: "ARM", 0x1c2: "THUMB", 0x1c4: "ARMNT", 0x166: "MIPS R4000", 0x1a2: "SH3",
           0x1a6: "SH4", 0x14c: "I386", 0x8664: "AMD64", 0xaa64: "ARM64"}
SUBSYS = {1: "NATIVE", 2: "WINDOWS_GUI", 3: "WINDOWS_CUI", 9: "WINDOWS_CE_GUI"}
RTYPE = {1: "CURSOR", 2: "BITMAP", 3: "ICON", 4: "MENU", 5: "DIALOG", 6: "STRING", 7: "FONTDIR",
         8: "FONT", 9: "ACCELERATOR", 10: "RCDATA", 11: "MESSAGETABLE", 12: "GROUP_CURSOR",
         14: "GROUP_ICON", 16: "VERSION", 24: "MANIFEST"}


class PE:
    def __init__(self, data):
        self.d = data
        if data[:2] != b"MZ":
            raise ValueError("no MZ")
        self.pe = struct.unpack_from("<I", data, 0x3C)[0]
        if data[self.pe:self.pe + 4] != b"PE\0\0":
            raise ValueError("no PE signature")
        c = self.pe + 4
        (self.machine, self.nsec, self.ts, _, _, self.optsz, self.chars) = struct.unpack_from("<HHIIIHH", data, c)
        o = c + 20
        self.magic = struct.unpack_from("<H", data, o)[0]
        self.plus = self.magic == 0x20B
        self.lmaj, self.lmin = data[o + 2], data[o + 3]
        self.entry = struct.unpack_from("<I", data, o + 16)[0]
        if self.plus:
            self.base = struct.unpack_from("<Q", data, o + 24)[0]
        else:
            self.base = struct.unpack_from("<I", data, o + 28)[0]
        self.osv = struct.unpack_from("<HH", data, o + 40)
        self.subv = struct.unpack_from("<HH", data, o + 48)
        self.subsys = struct.unpack_from("<H", data, o + 68)[0]
        self.dllchars = struct.unpack_from("<H", data, o + 70)[0]
        nd_off = o + (108 if self.plus else 92)
        nd = struct.unpack_from("<I", data, nd_off)[0]
        self.dirs = [struct.unpack_from("<II", data, nd_off + 4 + 8 * i) for i in range(min(nd, 16))]
        s = o + self.optsz
        self.secs = []
        for i in range(self.nsec):
            name = data[s:s + 8].rstrip(b"\0").decode("latin1")
            vs, va, rs, ra = struct.unpack_from("<IIII", data, s + 8)
            ch = struct.unpack_from("<I", data, s + 36)[0]
            self.secs.append(dict(name=name, vaddr=va, vsize=vs, raw_off=ra, raw_size=rs, chars=hex(ch)))
            s += 40

    def off(self, rva):
        for x in self.secs:
            if x["vaddr"] <= rva < x["vaddr"] + max(x["vsize"], x["raw_size"]):
                return rva - x["vaddr"] + x["raw_off"]
        return None

    def cstr(self, rva):
        o = self.off(rva)
        if o is None:
            return None
        e = self.d.find(b"\0", o)
        return self.d[o:e].decode("latin1")

    def imports(self):
        res = {}
        rva, size = self.dirs[1] if len(self.dirs) > 1 else (0, 0)
        if not rva:
            return res
        o = self.off(rva)
        while o is not None:
            ilt, _, _, name, iat = struct.unpack_from("<IIIII", self.d, o)
            if not (ilt or name or iat):
                break
            dll = self.cstr(name) or "?"
            funcs = []
            t = self.off(ilt or iat)
            step = 8 if self.plus else 4
            flag = 1 << (63 if self.plus else 31)
            while t is not None:
                v = struct.unpack_from("<Q" if self.plus else "<I", self.d, t)[0]
                if not v:
                    break
                if v & flag:
                    funcs.append("#%d" % (v & 0xFFFF))
                else:
                    funcs.append(self.cstr((v & 0x7FFFFFFF) + 2) or "?")
                t += step
            res[dll] = funcs
            o += 20
        return res

    def exports(self):
        rva, size = self.dirs[0] if self.dirs else (0, 0)
        if not rva:
            return None
        o = self.off(rva)
        if o is None:
            return None
        f = struct.unpack_from("<IIHHIIIIIII", self.d, o)
        name = self.cstr(f[4])
        nfun, nnames, afun, anames, aord = f[6], f[7], f[8], f[9], f[10]
        names = {}
        for i in range(nnames):
            n = self.cstr(struct.unpack_from("<I", self.d, self.off(anames) + 4 * i)[0])
            ordi = struct.unpack_from("<H", self.d, self.off(aord) + 2 * i)[0]
            names[ordi] = n
        out = []
        for i in range(nfun):
            r = struct.unpack_from("<I", self.d, self.off(afun) + 4 * i)[0]
            if r:
                out.append(dict(ordinal=f[5] + i, name=names.get(i), rva=hex(r)))
        return dict(dll_name=name, functions=out)

    def resources(self):
        rva, size = self.dirs[2] if len(self.dirs) > 2 else (0, 0)
        if not rva:
            return {}
        base = self.off(rva)
        if base is None:
            return {}
        res = {}

        def entries(o):
            n1, n2 = struct.unpack_from("<HH", self.d, o + 12)
            for i in range(n1 + n2):
                yield struct.unpack_from("<II", self.d, o + 16 + 8 * i)

        for nid, ooff in entries(base):
            if nid & 0x80000000:
                p = base + (nid & 0x7FFFFFFF)
                ln = struct.unpack_from("<H", self.d, p)[0]
                key = self.d[p + 2:p + 2 + 2 * ln].decode("utf-16le", "replace")
            else:
                key = RTYPE.get(nid, str(nid))
            cnt = 0
            if ooff & 0x80000000:
                cnt = sum(1 for _ in entries(base + (ooff & 0x7FFFFFFF)))
            res[key] = cnt
        return res


def strings(data, minlen=6):
    a = [m.group().decode() for m in re.finditer(rb"[\x20-\x7e]{%d,}" % minlen, data)]
    u = [m.group().decode("utf-16le") for m in re.finditer(rb"(?:[\x20-\x7e]\x00){%d,}" % minlen, data)]
    return a, u


def scan(path):
    data = open(path, "rb").read()
    r = dict(file=path, size=len(data), sha256=hashlib.sha256(data).hexdigest())
    try:
        p = PE(data)
    except Exception as e:
        r["error"] = str(e)
        return r
    r.update(
        machine="%s (0x%x)" % (MACHINE.get(p.machine, "?"), p.machine), format="PE32+" if p.plus else "PE32",
        timestamp=p.ts, timestamp_utc=datetime.datetime.utcfromtimestamp(p.ts).isoformat() + "Z",
        characteristics=hex(p.chars), is_dll=bool(p.chars & 0x2000), linker="%d.%d" % (p.lmaj, p.lmin),
        entry_rva=hex(p.entry), image_base=hex(p.base), os_version="%d.%d" % p.osv,
        subsystem="%s (%d)" % (SUBSYS.get(p.subsys, "?"), p.subsys), subsystem_version="%d.%d" % p.subv,
        dll_characteristics=hex(p.dllchars), sections=p.secs)
    try:
        r["imports"] = p.imports()
    except Exception as e:
        r["imports_error"] = str(e)
    try:
        r["exports"] = p.exports()
    except Exception as e:
        r["exports_error"] = str(e)
    try:
        r["resources"] = p.resources()
    except Exception as e:
        r["resources_error"] = str(e)
    a, u = strings(data)
    kw = re.compile(r"(?i)(\.dll|\.exe|\.ini|\.txt|\\|HKEY|COM\d|GPS|serial|baud|wave|audio|usb|ioctl|"
                    r"version|shell|explorer|sdmmc|storage|nand|registry|ResidentFlash|navi|adaptor|mcu|"
                    r"bluetooth|radio|update|upgrade|nk\.bin|eboot|prima|sirf|csr)")
    r["strings_ascii_hits"] = sorted(set(s for s in a if kw.search(s)))[:400]
    r["strings_utf16_hits"] = sorted(set(s for s in u if kw.search(s)))[:400]
    r["strings_counts"] = dict(ascii=len(a), utf16=len(u))
    return r


if __name__ == "__main__":
    json.dump([scan(f) for f in sys.argv[1:]], sys.stdout, ensure_ascii=False, indent=1)
