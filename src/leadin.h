#ifndef LEADIN_H
#define LEADIN_H
/* Lead-in information for a drive, as Nero DiscSpeed shows it: the CD table of contents, which the drive
 * reads from the lead-in's Q sub-channel (sessions, track starts and types, copy and pre-emphasis flags,
 * lead-out), and the DVD physical format (READ DVD STRUCTURE, format 0: book, layers, track path and the
 * data zone). The parsers take a response buffer and need no drive; leadin_info opens the drive. */
#include <stddef.h>

typedef void (*leadin_line_fn)(void *ctx, const char *line);

/* A CD Full TOC response (READ TOC format 2). Sets no state; 0 when lines were written, -1 when the
 * buffer is not a table of contents. Sectors are counted from the start of the program area (LBA 0). */
int leadin_parse_toc(const unsigned char *b, size_t n, leadin_line_fn line, void *ctx);
/* A DVD READ DVD STRUCTURE response, format 0x00 (physical). 0 when lines were written, -1 when it is damaged. */
int leadin_parse_dvd(const unsigned char *b, size_t n, leadin_line_fn line, void *ctx);

/* Reads the lead-in of the drive at path, which is a device (/dev/... or \\.\...) of a disc of size bytes:
 * up to 900 MB it reads the CD table of contents, up to 8.54 GB the DVD physical format (not on macOS, which
 * has no pass-through for it). Returns 0 with lines written, -1 when the drive could not answer (a message
 * is written), or -2 for an image file or a disc this does not read (nothing is written). */
int leadin_info(const char *path, unsigned long long size, leadin_line_fn line, void *ctx);
#endif
