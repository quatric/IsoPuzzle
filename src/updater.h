#ifndef UPDATER_H
#define UPDATER_H
/* Self-update from the GitHub releases of quatric/IsoPuzzle. A newer release is offered by the GUI;
 * on a yes the archive for this platform is downloaded (with curl, which every current macOS,
 * Linux and Windows 10+ ships), checked against SHA256SUMS.txt, unpacked next to the install and
 * swapped in once this process has exited, then started again. Anything that goes wrong
 * (no curl, an old OS, a read-only install, a bad checksum) leaves the installed copy alone and
 * the GUI falls back to opening the download page. The callbacks run on the worker thread. */
enum { UPD_IDLE, UPD_CHECKING, UPD_FOUND, UPD_NONE, UPD_INSTALLING, UPD_READY, UPD_FAILED };
typedef struct upd {
    char tag[64];    /* newest release, e.g. v1.2.3 */
    char page[512];  /* its release page */
    char asset[512]; /* download URL of this platform's archive, "" if there is none */
    char sums[512];  /* download URL of SHA256SUMS.txt, "" if there is none */
    char err[256];
    volatile int state;
    void (*cb)(void *);
    void *ctx;
} upd_t;
/* "v1.2.10" > "1.2.9": 1 if a is a newer version than b, 0 if not or if either is not numeric */
int upd_newer(const char *a, const char *b);
/* fills tag/page/asset/sums from the JSON of GET /releases/latest; 1 if it holds a usable tag */
int upd_parse(const char *json, const char *asset_name, upd_t *u);
const char *upd_asset_name(void);                                /* this build's archive name, NULL if none */
void upd_check_async(upd_t *u, void (*cb)(void *), void *ctx);   /* ends in UPD_FOUND or UPD_NONE */
int upd_can_install(const upd_t *u);                             /* an archive exists and the install can be replaced */
void upd_install_async(upd_t *u, void (*cb)(void *), void *ctx); /* ends in UPD_READY (quit now) or UPD_FAILED */
void upd_open_page(const char *url);
#endif
