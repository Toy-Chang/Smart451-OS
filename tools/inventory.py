#!/usr/bin/env python3
"""Stream a file inventory of the TF card (path,size,mtime) to CSV. Skips the project dir and macOS metadata."""
import os, sys, csv, time
if len(sys.argv) != 3:
    sys.exit("usage: inventory.py <card_root> <out.csv>")
root, out = sys.argv[1], sys.argv[2]
SKIP = {"Smart451-OS", ".Spotlight-V100", ".fseventsd", "System Volume Information"}
with open(out, "w", newline="", encoding="utf-8") as f:
    w = csv.writer(f); w.writerow(["path", "size", "mtime_utc"])
    for d, dirs, files in os.walk(root):
        if d == root: dirs[:] = [x for x in dirs if x not in SKIP]
        dirs.sort()
        for n in sorted(files):
            if n.startswith("._"): continue
            p = os.path.join(d, n); st = os.stat(p)
            w.writerow([os.path.relpath(p, root), st.st_size, time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(st.st_mtime))])
