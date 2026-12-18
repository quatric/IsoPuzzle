/* Lead-in parsing on hand-built CD Full TOC and DVD physical format responses */
#include "leadin.h"
#include <stdio.h>
#include <string.h>
static int bad;
#define CHECK(c)                                                                                                       \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            printf("FAIL line %d: %s\n", __LINE__, #c);                                                                \
            bad++;                                                                                                     \
        }                                                                                                              \
    } while (0)
static char out[16][256];
static int nout;
static void cap(void *ctx, const char *s)
{
    (void)ctx;
    if (nout < 16) snprintf(out[nout++], sizeof out[0], "%s", s);
}
static int has(int i, const char *what)
{
    return i < nout && strstr(out[i], what) != NULL;
}

/* one 11-byte Q descriptor: session, ADR/control, point, PMIN/PSEC/PFRAME at bytes 8-10 */
static unsigned char *entry(unsigned char *p, int session, int adr, int ctl, int point, int m, int s, int f)
{
    memset(p, 0, 11);
    p[0] = session;
    p[1] = adr << 4 | ctl;
    p[3] = point;
    p[8] = m;
    p[9] = s;
    p[10] = f;
    return p + 11;
}

int main(void)
{
    /* CD: track 1 audio (copy permitted), track 2 data, track 3 audio with pre-emphasis and 4 channels,
     * lead-out at 74:20:10 absolute, which is sector 334360 of the program area (74:18:10) */
    unsigned char toc[4 + 6 * 11];
    unsigned char *p = toc + 4;
    memset(toc, 0, sizeof toc);
    toc[2] = 1;
    toc[3] = 1;                                 /* one session */
    p = entry(p, 1, 1, 0x00, 0xA0, 1, 0x20, 0); /* first track 1, session type CD-ROM XA */
    p = entry(p, 1, 1, 0x00, 0xA1, 3, 0, 0);    /* last track 3 */
    p = entry(p, 1, 1, 0x00, 0xA2, 74, 20, 10); /* lead-out */
    p = entry(p, 1, 1, 0x02, 1, 0, 2, 0);       /* track 1 at 00:02:00 (sector 0), copy permitted */
    p = entry(p, 1, 1, 0x04, 2, 20, 0, 0);      /* track 2 data at 20:00:00 */
    p = entry(p, 1, 1, 0x09, 3, 30, 0, 0);      /* track 3 audio, pre-emphasis, 4 channels */
    toc[0] = 0;
    toc[1] = 68; /* 68 bytes after the length field */
    nout = 0;
    CHECK(leadin_parse_toc(toc, sizeof toc, cap, NULL) == 0);
    CHECK(nout == 5);
    CHECK(has(0, "1 session, 3 tracks"));
    CHECK(has(1, "Session 1:") && has(1, "CD-ROM XA") && has(1, "tracks 1 to 3") &&
          has(1, "lead-out at 74:18:10 (sector 334360)"));
    CHECK(has(2, "Track  1") && has(2, "audio") && has(2, "starts 00:00:00 (sector 0)") && has(2, "length 19:58:00"));
    CHECK(has(2, "copy permitted") && has(2, "pre-emphasis no") && !has(2, "4-channel"));
    CHECK(has(3, "Track  2") && has(3, "data") && has(3, "starts 19:58:00") && has(3, "length 10:00:00"));
    CHECK(has(4, "Track  3") && has(4, "audio") && has(4, "length 44:20:10"));
    CHECK(has(4, "copy prohibited") && has(4, "pre-emphasis yes") && has(4, "4-channel"));

    /* a damaged table: first session after last, or too short for its header */
    toc[2] = 2;
    toc[3] = 1;
    CHECK(leadin_parse_toc(toc, sizeof toc, cap, NULL) == -1);
    CHECK(leadin_parse_toc(toc, 3, cap, NULL) == -1);
    CHECK(leadin_parse_toc(NULL, 0, cap, NULL) == -1);

    /* DVD-R, one layer, 120 mm, parallel track path, data zone 0x30000 to 0x22F5FF */
    unsigned char dvd[24];
    memset(dvd, 0, sizeof dvd);
    dvd[1] = 0x16; /* structure length 22 */
    dvd[4] = 0x20; /* book 2 (DVD-R), version 0 */
    dvd[6] = 0x02; /* 1 layer, parallel track path, recordable */
    dvd[8] = 0x00;
    dvd[9] = 0x03;
    dvd[10] = 0x00;
    dvd[11] = 0x00; /* data zone start 0x030000 */
    dvd[12] = 0x00;
    dvd[13] = 0x22;
    dvd[14] = 0xF5;
    dvd[15] = 0xFF; /* data zone end 0x22F5FF */
    nout = 0;
    CHECK(leadin_parse_dvd(dvd, sizeof dvd, cap, NULL) == 0);
    CHECK(nout == 2);
    CHECK(has(0, "DVD-R, version 0") && has(0, "120 mm") && has(0, "1 layer (recordable)") &&
          has(0, "parallel track path"));
    CHECK(has(1, "sectors 0x30000 to 0x22F5FF") && has(1, "2094592 sectors") && has(1, "4.29 GB"));

    /* dual-layer DVD-ROM, opposite track path, embossed, layer 0 ends at 0x123456 */
    dvd[4] = 0x00;
    dvd[5] = 0x00;
    dvd[6] = 0x31; /* 2 layers (bits 6-5 = 01), opposite path, embossed */
    dvd[16] = 0x00;
    dvd[17] = 0x12;
    dvd[18] = 0x34;
    dvd[19] = 0x56;
    nout = 0;
    CHECK(leadin_parse_dvd(dvd, sizeof dvd, cap, NULL) == 0);
    CHECK(nout == 3);
    CHECK(has(0, "DVD-ROM") && has(0, "2 layers (embossed)") && has(0, "opposite track path"));
    CHECK(has(2, "Layer 0:  ends at sector 0x123456"));

    /* end before start is not a physical format table */
    dvd[12] = 0x00;
    dvd[13] = 0x00;
    dvd[14] = 0x00;
    dvd[15] = 0x10; /* end sector 16, before the start */
    CHECK(leadin_parse_dvd(dvd, sizeof dvd, cap, NULL) == -1);
    CHECK(leadin_parse_dvd(dvd, 5, cap, NULL) == -1);

    /* an image file is not read */
    nout = 0;
    CHECK(leadin_info("/tmp/not-a-drive.iso", 4700000000ULL, cap, NULL) == -2 && nout == 0);

    printf(bad ? "%d failed\n" : "leadin tests passed\n", bad);
    return bad ? 1 : 0;
}
