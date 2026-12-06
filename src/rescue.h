#ifndef RESCUE_H
#define RESCUE_H
#include <stddef.h>
#include <time.h>

#define SS_DATA 2048   /* data CD/DVD sector */
#define SS_RAW  2352   /* raw CD sector: Audio CD, VCD, SVCD (and any other CD) */

/* One output image plus a map file next to it (<image>.map, one byte per
 * sector: 0 not tried, 1 good, 2 unreadable), so a run can be paused,
 * resumed or topped up from another image. */
typedef struct {
    int out;
    unsigned char *map;
    long total, good, bad;
    volatile int stop;
    int verbose;
    int ss;        /* sector size of the image: SS_DATA, or SS_RAW for audio/VCD/SVCD discs */
    int raw;       /* reading raw 2352-byte sectors */
    int dev;       /* the input is a drive, not an image file */
    int chunk;     /* sectors per read in the fast first pass */
    char iso[1024], map_path[1100];
    char vbuf[8192]; int vlen, vcount;   /* verbose lines waiting to be handed to log */
    time_t saved;
    void (*log)(void *ctx, const char *msg);
    void *ctx;
} rescue_t;

/* Looks at an open source (drive or image file): sets ss/raw/dev/chunk and returns
 * its size in sectors, or -1 with a reason in why. raw asks for 2352-byte sectors
 * (a Mac also switches to them by itself when the disc reports that size). */
long rescue_probe(rescue_t *r, int fd, int raw, char *why, size_t n);
/* A file name for the output from the disc's ISO 9660 volume label (sector 16), made safe for any
 * file system; "recovered" when there is none (an Audio CD, or sector 16 unreadable). Call after
 * rescue_probe and before rescue_open. */
void rescue_label(rescue_t *r, int fd, char *out, size_t n);
/* Opens or resumes the image and its map. 0 on success. */
int  rescue_open(rescue_t *r, const char *iso, long sectors);
/* Fast pass in chunks, then single-sector passes; giveup = max single passes (0 = never).
 * Returns 1 if it ended by itself, 0 if r->stop interrupted it. */
int  rescue_read(rescue_t *r, int fd, int giveup);
/* Copies sectors still missing out of another image of the same disc; returns how many. */
long rescue_merge(rescue_t *r, int fd);
void rescue_flush(rescue_t *r);   /* saves the map (and the .cue for raw images); safe while a read is stuck */
void rescue_close(rescue_t *r);   /* flush, then close the image */
void rescue_free(rescue_t *r);    /* frees the map; call from the thread that draws it */
#endif
