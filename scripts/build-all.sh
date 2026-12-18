#!/bin/sh
# Builds IsoPuzzle for Linux and Windows with GCC. Nothing but the compiler is needed: the Linux
# build links libX11 only (apt install libx11-dev); the Windows builds are static MinGW-w64.
#   scripts/build-all.sh linux      native, into dist/linux-<arch>
#   scripts/build-all.sh windows    x86_64 and x86, into dist/windows-x86_64 and dist/windows-x86
#
# Windows XP and 7 need binaries linked against msvcrt.dll, which is what Debian/Ubuntu's
# gcc-mingw-w64 (the -posix compilers) uses. Override the compilers with
#   WIN_CC_x86_64=... WIN_CC_x86=...
set -e
cd "$(dirname "$0")/.."
VERSION=${VERSION:-0.0.0-dev}
OUT=${OUT:-dist}
V="-DAPP_VERSION=\"$VERSION\""
COMMON="-O2 -Wall -Wextra -std=gnu11 -Isrc"
BROWSE="src/dd_core.c src/fs_iso.c src/fs_udf.c src/fs_hfs.c src/fs_fat.c src/fs_part.c src/dvdtools.c src/leadin.c src/updater.c"   # disc browser engine + self-updater
mkdir -p build

case $1 in
linux)
  d=$OUT/linux-$(uname -m); mkdir -p "$d"
  ${CC:-gcc} $COMMON $V src/gui_x11.c src/app_core.c src/rescue.c $BROWSE -lX11 -lpthread -ldl -o "$d/IsoPuzzle"
  ${CC:-gcc} $COMMON tests/test_rescue.c src/rescue.c -o build/test_rescue && build/test_rescue
  ${CC:-gcc} $COMMON tests/test_finish.c src/app_core.c src/rescue.c -lpthread -o build/test_finish && build/test_finish
  ${CC:-gcc} $COMMON tests/test_dvdtools.c src/dvdtools.c src/leadin.c src/dd_core.c src/fs_*.c -ldl -o build/test_dvdtools && build/test_dvdtools
  ${CC:-gcc} $COMMON tests/test_leadin.c src/leadin.c -o build/test_leadin && build/test_leadin
  ${CC:-gcc} $COMMON -DAPP_VERSION=\"1.0.0\" tests/test_updater.c src/updater.c -lpthread -o build/test_updater && build/test_updater
  ;;
windows)
  for arch in x86_64 x86; do
    case $arch in
    x86_64) cc=${WIN_CC_x86_64:-x86_64-w64-mingw32-gcc-posix}; osv=5; osm=2 ;;
    x86)    cc=${WIN_CC_x86:-i686-w64-mingw32-gcc-posix};      osv=4; osm=0 ;;   # 4.0: Windows 98, Me and later
    esac
    d=$OUT/windows-$arch; mkdir -p "$d"
    # an old Windows only loads a binary that asks for no more than it is: 98 and Me are 4.x, XP 5.1, XP x64 5.2
    $cc $COMMON $V src/gui_win32.c src/app_core.c src/rescue.c src/aspi.c $BROWSE -static -mwindows \
        -Wl,--major-os-version=$osv,--minor-os-version=$osm,--major-subsystem-version=$osv,--minor-subsystem-version=$osm \
        -lcomctl32 -lcomdlg32 -lshell32 -lole32 -lgdi32 -luser32 -o "$d/IsoPuzzle.exe"
    $cc $COMMON tests/test_rescue.c src/rescue.c src/aspi.c -static -o "build/test_rescue-$arch.exe"
    $cc $COMMON tests/test_updater.c src/updater.c -static -o "build/test_updater-$arch.exe"
    $cc $COMMON tests/test_dvdtools.c src/dvdtools.c src/leadin.c src/dd_core.c src/fs_*.c -static -o "build/test_dvdtools-$arch.exe"
    $cc $COMMON tests/test_leadin.c src/leadin.c -static -o "build/test_leadin-$arch.exe"
  done
  ;;
*) echo "usage: $0 linux|windows" >&2; exit 1 ;;
esac
