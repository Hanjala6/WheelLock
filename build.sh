#!/usr/bin/env bash
# Build WheelLock.exe with MinGW-w64 (Linux, macOS, WSL or MSYS2).
#   Ubuntu/Debian:  sudo apt install gcc-mingw-w64-x86-64
set -euo pipefail
cd "$(dirname "$0")"
CC=${CC:-x86_64-w64-mingw32-gcc}
WINDRES=${WINDRES:-x86_64-w64-mingw32-windres}
mkdir -p dist build
[ -f res/wheellock.ico ] || python3 tools/make_icon.py
"$WINDRES" -I res res/wheellock.rc -O coff -o build/res.o
"$CC" -O2 -s -Wall -Wextra -municode -mwindows -static \
      -o dist/WheelLock.exe src/wheellock.c build/res.o -lshell32 -luser32 -lgdi32 -lcomctl32 -ladvapi32
echo "built dist/WheelLock.exe ($(stat -c%s dist/WheelLock.exe 2>/dev/null || wc -c < dist/WheelLock.exe) bytes)"
