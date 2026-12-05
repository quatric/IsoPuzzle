#ifndef APP_CORE_H
#define APP_CORE_H
#include "rescue.h"

/* What every GUI shares: the settings, the worker thread, drive discovery and the
 * eject / shutdown helpers. The callbacks run on the worker thread, so a GUI must hand
 * them over to its own thread (the map in r.map is read-only from the GUI's side). */
typedef struct app {
    rescue_t r;
    char source[1024];      /* /dev/diskN, /dev/sr0, E: or an image file */
    char outdir[1024];      /* the image is written to <outdir>/recovered.iso */
    int give_up;            /* single-sector passes before giving up, 0 = never */
    int raw;                /* Audio CD, VCD, SVCD: read raw 2352-byte sectors into a .bin + .cue */
    int verbose, eject, shutdown;
    void (*on_log)(void *ctx, const char *msg);
    void (*on_done)(void *ctx);
    void *ctx;
    volatile int busy;      /* a job is running */
    int ended;              /* valid in on_done: the job ran to its end instead of being paused */
    int job;                /* 0 read the source, 1 merge job_path */
    char job_path[1024];
} app_t;

void app_init(app_t *a, void (*on_log)(void *, const char *), void (*on_done)(void *), void *ctx);
int  app_start(app_t *a);                       /* 0 if the job was started; call from the GUI thread */
int  app_import(app_t *a, const char *file);    /* same, merging another image of the disc */
void app_pause(app_t *a);
void app_quit(app_t *a);                        /* stops the job, waits for it and saves the map */
int  app_drives(char (*out)[64], int max);      /* optical drives found, as source names */
void app_tray(const char *dev, int eject);      /* eject, or load (close the tray) */
#endif
