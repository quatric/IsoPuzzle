CC      ?= clang
PREFIX  ?= /usr/local

# Universal 2 (Intel + Apple silicon). 10.9 is the oldest macOS current toolchains can
# still target; the arm64 slice is always 11.0 or later. Mac OS X 10.3-10.8 on PowerPC
# and Intel is built by scripts/build-legacy-mac.sh.
VERSION      ?= 0.0.0-dev
ARCHS        ?= x86_64 arm64
MACOSX_MIN   ?= 10.9
ARCHFLAGS     = $(foreach a,$(ARCHS),-arch $(a)) -mmacosx-version-min=$(MACOSX_MIN)

CFLAGS  += -O2 -Wall -Wextra -std=gnu11 -Isrc -DAPP_VERSION=\"$(VERSION)\" $(ARCHFLAGS)

BUILD   = build
APP     = $(BUILD)/IsoPuzzle.app
CORE    = $(BUILD)/rescue.o $(BUILD)/app_core.o
# the disc browser (discdig's engine) and the self-updater, linked into the GUI only
EXTRA   = $(addprefix $(BUILD)/,dd_core.o fs_iso.o fs_udf.o fs_hfs.o fs_fat.o fs_part.o dvdtools.o leadin.o updater.o)

all: app

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/rescue.o: src/rescue.c src/rescue.h src/mds.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/app_core.o: src/app_core.c src/app_core.h src/rescue.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: src/%.c src/dd.h src/dvdtools.h src/leadin.h src/updater.h src/mds.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

# the Cocoa source is written for the oldest AppKit (manual retain/release, no blocks), so it is
# compiled without ARC
$(BUILD)/isopuzzle: src/isopuzzle.m $(CORE) $(EXTRA)
	$(CC) $(CFLAGS) -fno-objc-arc -c src/isopuzzle.m -o $(BUILD)/isopuzzle.o
	$(CC) $(CFLAGS) $(BUILD)/isopuzzle.o $(CORE) $(EXTRA) -framework Cocoa -o $@

app: $(BUILD)/isopuzzle resources/Info.plist resources/AppIcon.icns
	mkdir -p "$(APP)/Contents/MacOS" "$(APP)/Contents/Resources"
	sed -e 's/@MACOSX_MIN@/$(MACOSX_MIN)/' -e 's/@VERSION@/$(VERSION)/' resources/Info.plist > "$(APP)/Contents/Info.plist"
	cp resources/AppIcon.icns "$(APP)/Contents/Resources/AppIcon.icns"
	cp $(BUILD)/isopuzzle "$(APP)/Contents/MacOS/IsoPuzzle"
	codesign --force --sign - "$(APP)"

$(BUILD)/test_rescue: tests/test_rescue.c $(BUILD)/rescue.o | $(BUILD)
	$(CC) $(CFLAGS) $^ -o $@

$(BUILD)/test_finish: tests/test_finish.c $(CORE) | $(BUILD)
	$(CC) $(CFLAGS) $^ -o $@

$(BUILD)/test_updater: tests/test_updater.c $(BUILD)/updater.o | $(BUILD)
	$(CC) $(CFLAGS) $^ -o $@

$(BUILD)/test_dvdtools: tests/test_dvdtools.c $(addprefix $(BUILD)/,dvdtools.o leadin.o dd_core.o fs_iso.o fs_udf.o fs_hfs.o fs_fat.o fs_part.o) | $(BUILD)
	$(CC) $(CFLAGS) $^ -o $@

$(BUILD)/test_leadin: tests/test_leadin.c $(BUILD)/leadin.o | $(BUILD)
	$(CC) $(CFLAGS) $^ -o $@

test: $(BUILD)/test_rescue $(BUILD)/test_finish $(BUILD)/test_updater $(BUILD)/test_dvdtools $(BUILD)/test_leadin
	$(BUILD)/test_rescue
	$(BUILD)/test_finish
	$(BUILD)/test_updater
	$(BUILD)/test_dvdtools
	$(BUILD)/test_leadin

install: all
	cp -R "$(APP)" /Applications/

clean:
	rm -rf $(BUILD)

.PHONY: all app test install clean
