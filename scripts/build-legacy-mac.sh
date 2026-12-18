#!/bin/sh
# Builds "IsoPuzzle Legacy.app" for old Macs: one Mach-O with a PowerPC slice (Mac OS X 10.3 and
# later) and an i386 slice (10.4 and later). The regular app needs 10.9.
#
# It runs in the powerpc-apple-darwin8 cross toolchain
#   ghcr.io/variantxyz/gcc-powerpc-apple-darwin8:build-gcc-14.2-MacOSXSDK10.4u
# (GCC 14 for PowerPC, cctools' ld64 for both CPUs, the 10.4u SDK), with clang for the i386
# slice added:
#   scripts/build-legacy-mac.sh            everything into build/legacy/out
set -e
cd "$(dirname "$0")/.."
B=$PWD/build/legacy
OUT=$B/out
T=powerpc-apple-darwin8
SDKS=${LEGACY_SDKS:-$B/sdk}
SDK=$SDKS/MacOSX10.4u.sdk
SDK103=$SDKS/MacOSX10.3.9.sdk
mkdir -p "$B" "$OUT" "$SDKS"

# ---- SDKs: the image's 10.4u SDK has its libraries cut down to PowerPC and a crt1.o rebuilt for
# today's linker; make a copy with the i386 slices back, and fetch the 10.3.9 SDK to check that the
# PowerPC build only uses what 10.3 has. ----
if [ ! -f "$SDK/.ready" ]; then
  rm -rf "$SDK"
  cp -a /usr/local/MacOSX10.4u.sdk "$SDK"
  (cd "$SDK/usr/lib" && for f in $(find . -name '*.universal'); do mv "$f" "${f%.universal}"; done)
  $T-lipo -thin i386 "$SDK/usr/lib/crt1.o" -output "$B/crt1-i386.o"
  $T-lipo -create "$B/crt1-i386.o" /usr/local/MacOSX10.4u.sdk/usr/lib/crt1.o -output "$SDK/usr/lib/crt1.o"
  touch "$SDK/.ready"
fi
if [ ! -d "$SDK103" ]; then
  curl -fsSL https://github.com/phracker/MacOSX-SDKs/releases/download/11.3/MacOSX10.3.9.sdk.tar.xz | tar -C "$SDKS" -xJ
fi

# GCC 14 cannot pair "#pragma options align=reset" with "#pragma pack(...)" in the 10.4u IOKit storage headers
INC=$B/include
mkdir -p "$INC/IOKit/storage"
for f in $(grep -l '^#pragma options align=reset' "$SDK"/System/Library/Frameworks/IOKit.framework/Headers/storage/*.h); do
  sed 's/^#pragma options align=reset/#pragma pack()/' "$f" > "$INC/IOKit/storage/$(basename "$f")"
done

LD=$(command -v $T-ld)
cc_for() {
  case $1 in
  ppc)  echo "$T-gcc -isysroot $SDK -mmacosx-version-min=10.3 -static-libgcc" ;;
  i386) echo "clang -target i386-apple-darwin8 -isysroot $SDK -mmacosx-version-min=10.4 -fuse-ld=$LD -Wno-unused-command-line-argument" ;;
  esac
}
# runtime helpers the compiler calls: for PowerPC the few 10.3 lacks (scripts/legacy-ppc-runtime.c), for
# i386 (64-bit division and the like) Apple's GCC 4.0 libgcc from the SDK, as clang has none this old
libs_for() {
  case $1 in
  ppc)  echo "$B/ppc-runtime.o" ;;
  i386) echo "$SDK/usr/lib/gcc/i686-apple-darwin9/4.0.1/libgcc.a" ;;
  esac
}
$T-gcc -isysroot "$SDK" -mmacosx-version-min=10.3 -O2 -c scripts/legacy-ppc-runtime.c -o "$B/ppc-runtime.o"

SRC="src/rescue.c src/app_core.c src/dd_core.c src/fs_iso.c src/fs_udf.c src/fs_hfs.c src/fs_fat.c src/fs_part.c src/dvdtools.c src/leadin.c src/updater.c"
for arch in ppc i386; do
  CC=$(cc_for $arch)
  O=$B/$arch; mkdir -p "$O"
  echo "== $arch: IsoPuzzle"
  CFLAGS="-O2 -std=gnu11 -Wall -Wno-unknown-pragmas -DLEGACY_MAC=1 -DAPP_VERSION=\"${VERSION:-0.0.0-dev}\" -I$INC -Isrc"
  objs=
  for f in $SRC; do
    o=$O/$(basename "$f" .c).o
    $CC $CFLAGS -c "$f" -o "$o"
    objs="$objs $o"
  done
  $CC -O2 -std=gnu99 -Wall -DLEGACY_MAC=1 -DAPP_VERSION=\"${VERSION:-0.0.0-dev}\" -I$INC -Isrc -c src/isopuzzle.m -o "$O/isopuzzle.o"
  $CC "$O/isopuzzle.o" $objs -framework Cocoa -framework CoreFoundation -framework IOKit $(libs_for $arch) -o "$O/IsoPuzzle"
done
$T-lipo -create "$B/ppc/IsoPuzzle" "$B/i386/IsoPuzzle" -output "$B/IsoPuzzle"

# ---- the PowerPC slice must only use what Mac OS X 10.3.9 has ----
check_103() {
  undef=$($T-nm -arch ppc -u "$1" | sed 's/^ *//' | sort -u)
  have=$B/have-103.txt
  if [ ! -f "$have" ]; then
    # every library and framework binary in the 10.3.9 SDK (stubs; nm skips what is not Mach-O)
    find "$SDK103/usr/lib" "$SDK103/System/Library/Frameworks" -type f \( -name '*.dylib' -o ! -name '*.*' \) |
      while read -r f; do $T-nm -arch ppc -gU "$f" 2>/dev/null; done | awk 'NF >= 3 {print $NF}' | sort -u > "$have"
  fi
  missing=$(echo "$undef" | comm -23 - "$have" | grep -v '^\.objc_class_name_' || true)
  # ObjC classes are looked up by name; check those too
  for c in $(echo "$undef" | sed -n 's/^\.objc_class_name_//p'); do
    grep -qx ".objc_class_name_$c" "$have" || missing="$missing .objc_class_name_$c"
  done
  # and every library it loads must be there
  for d in $($T-otool -arch ppc -L "$1" | sed -n 's/^[[:space:]]*\(\/[^ ]*\) (.*/\1/p'); do
    [ -e "$SDK103$d" ] || missing="$missing $d"
  done
  if [ -n "$(echo $missing)" ]; then
    echo "error: $1 (ppc) uses what Mac OS X 10.3.9 does not have:" $missing >&2
    exit 1
  fi
}
check_103 "$B/IsoPuzzle"
if $T-otool -arch ppc -L "$B/IsoPuzzle" | grep -q libgcc_s; then echo "error: IsoPuzzle needs libgcc_s" >&2; exit 1; fi

# ---- the app ----
APP="$OUT/IsoPuzzle Legacy.app"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp "$B/IsoPuzzle" "$APP/Contents/MacOS/IsoPuzzle"
sed -e 's/@VERSION@/'"${VERSION:-0.0.0-dev}"'/' -e 's/@MACOSX_MIN@/10.3/' -e 's|<key>NSHighResolutionCapable</key>|<key>LSMinimumSystemVersionByArchitecture</key><dict><key>i386</key><string>10.4.0</string><key>ppc</key><string>10.3.0</string></dict><key>NSHighResolutionCapable</key>|' \
  resources/Info.plist > "$APP/Contents/Info.plist"
printf 'APPL????' > "$APP/Contents/PkgInfo"
cp resources/AppIcon-legacy.icns "$APP/Contents/Resources/AppIcon.icns" 2>/dev/null ||
  cp resources/AppIcon.icns "$APP/Contents/Resources/AppIcon.icns"
echo "built $APP"
