#!/bin/sh
# Build all Smart451-OS WinCE binaries with CeGCC 9.3 (arm-mingw32ce) in Docker.
# Sources go in and binaries come out through a tar pipe, so Docker never mounts
# the TF card (FAT32 under /Volumes is not in Docker Desktop's default file sharing).
# Output: build/HelloWinCE.exe, build/Smart451-Diag.exe, build/Smart451-Probe.exe, build/Smart451-OS.exe, then a PE check of each.
#
# Image (~1.75 GB unpacked, pulled on first run): ghcr.io/enlyze/windows-ce-build-environment-arm,
# pinned to the digest used for every verified build (CeGCC "arm-mingw32ce-gcc (ENLYZE) 9.3.0").
#   source: https://github.com/enlyze/ghcr-windows-ce-build-environment
#   override: IMG=ghcr.io/enlyze/windows-ce-build-environment-arm:latest sh tools/build.sh
# On Apple Silicon it runs as linux/amd64 under Rosetta / QEMU. Needs Docker and python3.
set -eu
HERE="$(cd "$(dirname "$0")/.." && pwd)"
IMG="${IMG:-ghcr.io/enlyze/windows-ce-build-environment-arm@sha256:22ea23d697accaab2b98fb12d81ccc1faade90f9fe490f554ae7c5c194dfe27c}"
# ARMV4I target, same ABI as the OEM binaries on the card (see docs/PLATFORM_ANALYSIS.md §3).
CFLAGS="-O2 -s -march=armv4t -mthumb-interwork -Wall -Wno-unused-parameter -Wl,--no-insert-timestamp"
mkdir -p "$HERE/build"
COPYFILE_DISABLE=1 tar --no-xattrs -C "$HERE" -cf - src | docker run --rm -i --platform linux/amd64 "$IMG" sh -c "
  set -e; mkdir /w; cd /w; tar -xf - >&2
  arm-mingw32ce-gcc --version | head -1 >&2
  arm-mingw32ce-gcc $CFLAGS -o HelloWinCE.exe     src/hello/hello.c >&2
  arm-mingw32ce-gcc $CFLAGS -o Smart451-Diag.exe  src/diag/smart451_diag.c >&2
  arm-mingw32ce-gcc $CFLAGS -o Smart451-Probe.exe src/probe/smart451_probe.c >&2
  arm-mingw32ce-gcc $CFLAGS -Isrc/os -o Smart451-OS.exe src/os/main.c src/os/ui.c src/os/sys.c src/os/gps.c src/os/trip.c src/os/media.c src/os/oem.c >&2
  tar -cf - HelloWinCE.exe Smart451-Diag.exe Smart451-Probe.exe Smart451-OS.exe" | tar -C "$HERE/build" -xf -
python3 "$HERE/tools/pe_check.py" "$HERE/build/HelloWinCE.exe" "$HERE/build/Smart451-Diag.exe" "$HERE/build/Smart451-Probe.exe" "$HERE/build/Smart451-OS.exe"
command -v dot_clean >/dev/null && dot_clean -m "$HERE" || true
