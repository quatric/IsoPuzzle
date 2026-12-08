#ifndef DVDTOOLS_H
#define DVDTOOLS_H
/* The Disc Tools tab, GUI-free: disc info, verify, DVD-Video title list (IFO mode), title and file copy
 * (File mode, with splitting for FAT32) and burning an image. Everything runs on the caller's worker
 * thread; the log callback receives result lines, the GUI polls done / total / what for the progress. */
#include "dd.h"
enum { DT_INFO = 1, DT_VERIFY, DT_TITLES, DT_RIP, DT_COPY, DT_BURN, DT_READ };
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
    /* DVD Decrypter's settings; dt_run fills these from opts (defaults first), the GUI reads eject / beep after the job */
    char opts[256];         /* space separated: mds nomds retries=N verify rce uop copies=N simulate speed=N eject beep */
    int mds;                /* read: write the Alcohol .mds beside the .iso (default on) */
    int retries;            /* read: tries per unreadable sector before it is given up as zeros (default 3) */
    int verify;             /* read: read the image back and compare its CRC; burn: ask the burner to verify */
    int rce;                /* Rip / Copy: remove the region code from VIDEO_TS.IFO */
    int uop;                /* Rip / Copy: remove user-operation prohibitions (PGCs, titles, navigation packs) */
    int copies;             /* burn: number of discs (default 1) */
    int simulate;           /* burn: test only, no data written (where the burner tool can) */
    int speed;              /* burn: write speed multiple, 0 = the tool's default */
    int eject, beep;        /* for the GUI: eject the disc / beep when the job ended well */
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
