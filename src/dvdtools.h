#ifndef DVDTOOLS_H
#define DVDTOOLS_H
/* The Disc Tools tab, GUI-free: disc info, verify, DVD-Video title list (IFO mode), title and file copy
 * (File mode, with splitting for FAT32) and burning an image. Everything runs on the caller's worker
 * thread; the log callback receives result lines, the GUI polls done / total / what for the progress. */
#include "dd.h"
enum { DT_INFO = 1, DT_VERIFY, DT_TITLES, DT_RIP, DT_COPY, DT_BURN };
typedef struct dt_job {
    int op;
    char src[1024];         /* drive, device or image file to read */
    char image[1024];       /* verify: an image to compare with (optional); burn: the image to write */
    char dir[1024];         /* where copies go */
    char drive[64];         /* burn: the recorder (/dev/sr0, E:, or empty for the system's default) */
    int title;              /* rip: the DVD-Video title number from the title list */
    int decrypt;            /* copies: read CSS-scrambled VOB files through libdvdcss, when it is installed */
    int skipbad;            /* copies: read only the sectors the IFO cells use (gets past ARccOS / X-Project bad sectors) */
    int split;              /* copies: split files over 4 GB - 2 KB into name.001, name.002, ... */
    void (*log)(void *ctx, const char *line);
    void *ctx;
    volatile int cancel;
    volatile u64 done, total;   /* progress, total 0 = unknown */
    char what[200];
    int result;             /* dt_run's return value: 0 ok, <0 failed or cancelled, >0 finished with unreadable data */
} dt_job;
int dt_run(dt_job *j);      /* blocks: call it on a worker thread */
/* DVD-Video structure, exposed for tests: parses VIDEO_TS.IFO / VTS_xx_0.IFO images in memory */
typedef struct { int vts, ttn, angles, chapters, secs; } dt_title;
int dt_parse_titles(const unsigned char *vmg, size_t vmg_n, const unsigned char *(*vts)(void *, int, size_t *), void *ud, dt_title *out, int max);
#endif
