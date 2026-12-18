# IsoPuzzle

CD/DVD recovery for macOS, Windows and Linux: it gets as much as possible off damaged, badly
burned or scratched discs. It reads the disc sector by sector, goes around the unreadable
parts first, comes back to retry them one sector at a time, and keeps a map of what it has, so you
can pause, resume later, or fill the gaps from another image of the same disc ("puzzle" the
pieces together).

* **Data CDs and DVDs** (2048-byte sectors): written to `<disc label>.iso`.
* **Audio CD, VCD and SVCD** (tick *Audio / VCD / SVCD (raw 2352)*): raw 2352-byte sectors are
  written to `<disc label>.bin` with a `.cue`. The cue sheet describes the disc as one track
  (AUDIO, or MODE2/2352 when the first sector has a data sync pattern); split it afterwards
  with any cue tool.
* **File names** come from the disc's ISO 9660 volume label (a disc called `MY DISC` becomes
  `MY_DISC.iso`); without one, such as on an Audio CD, they are called `recovered`.
* **Import File**: fills the sectors still missing from another image of the same disc (an ISO,
  or a BIN for raw mode). Sectors that are all zeros count as missing, since other tools write
  zeros for what they could not read.
* **Pause / Start**: the map is saved next to the image as `<name>.iso.map` (one byte per
  sector: 0 not tried, 1 good, 2 unreadable) and is picked up again by the next run into the same folder.
* **Live counts**: the line under the progress bar shows the sectors remaining, unreadable and total, updated as it reads.
* **Verbose** logs every sector as it is read (`Sector 123: OK`, `Sector 124: unreadable`); Normal logs only the passes and the result.
* **Disc detection**: put a disc in and the drive is filled into Source by itself (the windows check every
  couple of seconds while idle, and the Source list only shows drives that hold a disc).
* **Finish Now**: ends the dump immediately, whatever the drive is doing, and keeps everything
  recovered so far. Pause waits for the drive's current read; Finish Now saves the map even if the
  drive does not answer.
* **Give Up On Failure**: stop after N single-sector passes (Never keeps going until paused).
* **On Completion**: eject the disc and/or shut the computer down.
* The coloured grid is the disc: green read, red unreadable, yellow partly read, grey not tried.

There is no ASPI or other driver to install: it uses the operating system's own interfaces
(`DKIOCCDREAD` on macOS, SCSI READ CD through `SG_IO` on Linux and `SCSI_PASS_THROUGH_DIRECT`
on Windows). Reading a drive needs administrator rights on Windows and Linux (`sudo`, or membership of the
`cdrom` group on Linux), and on a Mac you may need to run `IsoPuzzle.app/Contents/MacOS/IsoPuzzle`
from a terminal with `sudo` if the raw disc node is not readable by your account.

It can also start straight away from a terminal: `IsoPuzzle <drive or image file> [output folder]`.

Not done: C2 error pointers, drive read-offset calibration and AccurateRip-style verification for
Audio CDs, and a per-track split (the table of contents is read for Disc Info, see below).

## Browse tab

The second tab looks inside a disc, a drive or an image file (ISO, BIN/CUE, MDS, NRG, IMG/CCD) without
mounting it: ISO 9660 with Joliet and Rock Ridge, UDF, HFS, HFS+ and FAT, behind MBR, GPT and Apple partition
maps. Pick a file or folder and **Extract**, save the whole medium as an ISO with **Save Image** (unreadable
sectors are zero-filled), or **Scan Lost Files** to carve files out of a damaged disc that no longer has
a readable file system. Use it on the image the Rescue tab just made to see what was saved.

## Disc Tools tab

The third tab covers what a disc utility like DVD Decrypter does:

- **Disc Info**: size, sector count, media guess (CD, DVD-5, DVD-9), file-system layout, volumes, the kind
  of content (DVD-Video, Blu-ray, Video CD, DVD-Audio) and whether the VOB files are CSS-scrambled.
  On a drive it also reads the lead-in, as Nero DiscSpeed's disc info does. For a CD that is the table of
  contents from the lead-in's Q sub-channel: each session's type, first and last track, and the lead-out;
  for each track its type (audio or data), start, length, copy permission, pre-emphasis and 4-channel flag.
  For a DVD it is the physical format: book (DVD-ROM, DVD-R, DVD+RW, ...), version, disc size, layers, layer
  type, track path and the data zone's sectors. On macOS the CD table of contents is read through the system
  ioctl; the DVD physical format needs Linux or Windows, where the drive gets a SCSI command. Only tested on
  hand-built responses (`tests/test_leadin.c`), not yet on a real drive.
- **Verify**: reads every sector, counts the unreadable ones and prints a CRC-32; with an image chosen, it also
  compares the disc with that image sector by sector.
- **List Titles** and **Rip Title** (IFO mode): lists a DVD-Video's titles with chapters, angles, length and size,
  and copies one title's whole set (`VIDEO_TS.*` plus its `VTS_nn_*` IFO, BUP and VOB files).
- **Copy Files** (File mode): copies every file of the disc to a folder, optionally splitting files over 4 GB into
  `name.001`, `name.002`, ... so they fit on FAT32.
- **Burn Image**: writes the chosen image with the system's own burner: `hdiutil` on macOS, `xorriso`, `wodim` or
  `growisofs` on Linux, Windows Disc Image Burner (`isoburn.exe`, Windows 7 and later) on Windows.

**Read to ISO** reads the whole disc to an `.iso` and, by default, an Alcohol 120% `.mds` descriptor beside it, the pair
DVD Decrypter makes (a complete Rescue image and the Browse tab's Save Image write the `.mds` too; Browse opens an `.mds`
whose data file is an `.iso`). The Image field names the output; empty, it is `<folder>/<disc label>.iso`. It reads
through libdvdcss and the ARccOS skip below, so the image holds descrambled VOB files.

The **Options** line holds the rest of DVD Decrypter's settings, space separated:

| Option | Does |
| --- | --- |
| `mds` / `nomds` | write the `.mds` beside a Read image (default `mds`) |
| `retries=N` | tries per unreadable sector before it becomes zeros (default 3) |
| `verify` | Read: read the image back and compare its CRC with what was read; Burn: ask `hdiutil` to verify |
| `rce` | Rip Title / Copy Files: clear the region code in `VIDEO_TS.IFO` |
| `uop` | Rip Title / Copy Files: remove user-operation prohibitions (program chains, title entries, navigation packs), so menus and chapters cannot be locked out |
| `copies=N` | Burn: N discs, with a 60 second wait to swap discs between them |
| `simulate` | Burn: test only (`hdiutil -testburn`, `xorriso`/`wodim -dummy`) |
| `speed=N` | Burn: write speed (macOS and Linux tools; Windows Disc Image Burner has none) |
| `eject`, `beep` | eject the disc or beep when a job ends well |

Split (the checkbox) also splits a Read image into `.001`, `.002`, ... parts, without an `.mds` or verify. Not done from
DVD Decrypter: read speed control, dual-layer layer-break handling and DL burning, Macrovision (APS) removal, audio and
subtitle stream demuxing and chapter or cell ranges.

**Decrypt with libdvdcss** (on by default) makes Rip Title and Copy Files read scrambled VOB files through
[libdvdcss](https://www.videolan.org/developers/libdvdcss.html), so the copies play without the disc. IsoPuzzle
does not include libdvdcss; it uses the copy you have installed (macOS: `brew install libdvdcss`, Linux: your
`libdvdcss2` package, Windows: `libdvdcss-2.dll` next to `IsoPuzzle.exe`) and says so in the output when there
is none, in which case files are copied as stored. Whether you may descramble a disc depends on where you live
and on the disc; that is yours to check. **Skip ARccOS sectors** (also on by default) deals with Sony ARccOS and Disney X-Project style protection, which
puts unreadable or booby-trapped sectors inside the VOB files where no menu or title points, so a drive stalls or
errors when something tries to read them. With it on, Rip Title and Copy Files read only the sectors the IFO's
cell address tables use and write zeros for the rest, so every sector keeps its address and the output plays
the same. X-Project goes further: it lists about 99 decoy titles (List Titles marks the longest, and Rip Title with
title 0 picks it) and fills cells with bad sectors that the disc's navigation commands skip, so they are in
the cell tables. For those, after 16 unreadable sectors in a row IsoPuzzle gives up on the rest of that cell
instead of retrying each sector, and writes zeros. A bad sector in a cell that really is part of the movie is
handled the same way, so a damaged disc loses the rest of that cell; turn the option off for those. All of this has
only been tested on hand-built disc images, not on protected discs. Everything else is copied exactly. Burning is untested on real
recorders so far.

## Updates

IsoPuzzle checks the Releases page when it starts and offers a newer version. On a yes it downloads the
archive for your system, checks it against `SHA256SUMS.txt`, swaps it in after the app exits and starts it
again. It needs `curl` for that (every current macOS, Linux and Windows 10 or later has it); where it is
missing, the install cannot be replaced (a read-only folder) or the system is too old for GitHub's TLS
(Mac OS X 10.3 to 10.5, Windows 98 to 7), it offers the download page instead, or says nothing at all when
the check itself cannot run. Development builds never check. On the Mac, IsoPuzzle > Check for Updates asks
on demand.

## Download

Builds are on the [Releases](https://github.com/quatric/IsoPuzzle/releases) page.

| File | For |
| --- | --- |
| `IsoPuzzle-macos-universal-app.zip` | macOS 10.9 and later, Intel and Apple silicon |
| `IsoPuzzle-macos-legacy-ppc-i386-app.zip` | Mac OS X 10.3 to 10.8, PowerPC and Intel (IsoPuzzle Legacy) |
| `IsoPuzzle-windows-x86.zip` | Windows 98 and later (32-bit) |
| `IsoPuzzle-windows-x86_64.zip` | Windows XP x64 and later |
| `IsoPuzzle-linux-x86_64.tar.gz`, `-aarch64.tar.gz` | Linux with X11 (`libX11.so.6`) |

### Windows 98 and Me

The x86 build runs on Windows 98, Me and everything after. Those two cannot open a drive or send it SCSI
commands themselves, so there the drives are read through an ASPI layer (`wnaspi32.dll`, as the original
IsoPuzzle did; one comes with many CD-ROM and SCSI drivers, or install Adaptec's). The Source list then
shows the drives as `A0:T1:L0` (adapter, target, LUN), and Ld, Ej, disc detection and shutdown work through
ASPI and the Windows 98 shutdown call. Image files work as everywhere. Windows 98 can only write files below
4 GB on FAT32, so a DVD image that big needs another disk. CI checks every build against the list of
calls Windows 98 does not have (`scripts/check-win9x.sh`); it has not been run on real Windows 98 hardware.

## Building

The layout follows [DazzleRecorder](https://github.com/quatric/DazzleRecorder).

```sh
make all test                       # macOS: build/IsoPuzzle.app (Universal 2, macOS 10.9), runs the tests
scripts/build-legacy-mac.sh         # Mac OS X 10.3-10.8 (PowerPC + i386), in the powerpc-apple-darwin8 toolchain
scripts/build-all.sh linux          # needs libx11-dev
scripts/build-all.sh windows        # needs MinGW-w64 (the -posix compilers)
```

| File | |
| --- | --- |
| `src/rescue.c` | sector map, passes, merge, raw CD reads, `.cue` |
| `src/app_core.c` | the worker thread, drive discovery, eject, shutdown (shared by every window) |
| `src/isopuzzle.m` | Cocoa window; one source for the regular and the legacy Mac app |
| `src/gui_win32.c`, `src/gui_x11.c` | Windows and Linux windows |
| `tests/test_rescue.c` | reads a short image, resumes from the map, merges, and checks a raw image and its cue |

## Status

The recovery logic is tested on image files on macOS and Windows (under Wine). The disc paths (reading a
real drive, and the raw 2352-byte reads on all three systems) have not been run against a physical disc yet.
