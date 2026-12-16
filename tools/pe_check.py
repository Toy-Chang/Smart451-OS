#!/usr/bin/env python3
"""Compatibility check of our WinCE builds against the OEM binaries' profile.

Pass rule (from docs/PLATFORM_ANALYSIS.md §3, OEM NaviOne/adjust): PE32, Machine ARM(0x1c0) or
THUMB(0x1c2), Subsystem WINDOWS_CE_GUI(9), imports limited to DLLs known to exist on the unit.
The count of ARMv5+ only instruction words in ARM-mode code is printed as info (best-effort scan),
it does not fail the check.
Usage: pe_check.py FILE...   exit 1 if any check fails.
"""
import os, struct, sys
sys.path.insert(0, os.path.dirname(__file__))
from pe_scan import PE

# DLLs that OEM binaries on this unit already import (so they exist on the device).
KNOWN = {"coredll.dll", "ws2.dll", "mmtimer.dll"}


def arm_v5plus_hits(pe, data):
    """Count ARM-mode words that are ARMv5+ only (BLX imm/reg, CLZ, LDRD/STRD, QADD...).
    ARM1136 runs them, so this is info: it tells whether the binary is pure ARMv4T."""
    hits = 0
    for s in pe.secs:
        if s["name"] != ".text":
            continue
        t = data[s["raw_off"]:s["raw_off"] + s["raw_size"]]
        for i in range(0, len(t) - 3, 4):
            w = struct.unpack_from("<I", t, i)[0]
            if (w & 0xFE000000) == 0xFA000000 or (w & 0x0FFFFFF0) == 0x012FFF30 \
               or (w & 0x0FFF0FF0) == 0x016F0F10:
                hits += 1
    return hits


def check(path):
    data = open(path, "rb").read()
    pe = PE(data)
    imps = {k.lower(): v for k, v in pe.imports().items()}
    res = [
        ("PE32", not pe.plus),
        ("Machine ARM/THUMB", pe.machine in (0x1C0, 0x1C2)),
        ("Subsystem WINDOWS_CE_GUI", pe.subsys == 9),
        ("Imports only known DLLs", set(imps) <= KNOWN),
    ]
    ok = all(v for _, v in res)
    print("== %s  (%d bytes)  %s" % (os.path.basename(path), len(data), "PASS" if ok else "FAIL"))
    print("   machine=0x%x subsystem=%d subsys_ver=%d.%d os_ver=%d.%d entry=0x%x base=0x%x" %
          (pe.machine, pe.subsys, pe.subv[0], pe.subv[1], pe.osv[0], pe.osv[1], pe.entry, pe.base))
    for n, v in res:
        print("   [%s] %s" % ("ok" if v else "XX", n))
    for d, f in imps.items():
        print("   import %s: %d funcs: %s" % (d, len(f), ", ".join(f[:12]) + (" ..." if len(f) > 12 else "")))
    print("   ARMv5+ instruction words (info): %d" % arm_v5plus_hits(pe, data))
    return ok


if __name__ == "__main__":
    sys.exit(0 if all([check(p) for p in sys.argv[1:]]) else 1)
