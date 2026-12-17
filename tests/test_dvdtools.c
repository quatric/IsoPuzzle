/* DVD-Video title table parsing, on hand-built IFO images */
#include "dvdtools.h"
#include "mds.h"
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
static void put32(unsigned char *p, unsigned v)
{
    p[0] = v >> 24;
    p[1] = v >> 16;
    p[2] = v >> 8;
    p[3] = v;
}
static void put16(unsigned char *p, unsigned v)
{
    p[0] = v >> 8;
    p[1] = v;
}
static unsigned char vmg[4096], vts[8192];
static const unsigned char *loader(void *ud, int nr, size_t *n)
{
    (void)ud;
    if (nr > 2) return NULL;
    *n = sizeof vts;
    return vts;
}
int main(void)
{
    memcpy(vmg, "DVDVIDEO-VMG", 12);
    put32(vmg + 0xC4, 1);
    put16(vmg + 2048, 2);
    unsigned char *e = vmg + 2056;
    e[1] = 1;
    put16(e + 2, 5);
    e[6] = 1;
    e[7] = 1;
    e += 12;
    e[1] = 2;
    put16(e + 2, 12);
    e[6] = 2;
    e[7] = 1;
    memcpy(vts, "DVDVIDEO-VTS", 12);
    put32(vts + 0xC8, 1);
    put32(vts + 0xCC, 2);
    put16(vts + 2048, 1);
    put32(vts + 2056, 12);
    put16(vts + 2048 + 12, 1);
    put16(vts + 2048 + 14, 1);
    put16(vts + 4096, 1);
    put32(vts + 4104 + 4, 0x10);
    vts[4096 + 0x10 + 4] = 0x01;
    vts[4096 + 0x10 + 5] = 0x32;
    vts[4096 + 0x10 + 6] = 0x10;
    dt_title t[10];
    int n = dt_parse_titles(vmg, sizeof vmg, loader, NULL, t, 10);
    CHECK(n == 2);
    CHECK(t[0].vts == 1 && t[0].chapters == 5 && t[0].angles == 1 && t[0].secs == 1 * 3600 + 32 * 60 + 10);
    CHECK(t[1].vts == 2 && t[1].chapters == 12 && t[1].angles == 2 && t[1].secs == 5530);
    CHECK(dt_parse_titles(vmg, sizeof vmg, NULL, NULL, t, 10) == 2 &&
          t[0].secs == -1); /* no VTS files: titles without a length */
    CHECK(dt_parse_titles((const unsigned char *)"nonsense", 8, loader, NULL, t, 10) == -1);
    memset(vmg + 0xC4, 0xFF, 4); /* a table pointer far outside the file */
    CHECK(dt_parse_titles(vmg, sizeof vmg, loader, NULL, t, 10) == -1);
    { /* the Alcohol descriptor: signature, DVD medium, one session and track, the sector count and the data file name
       */
        unsigned char m[512];
        FILE *f;
        size_t n;
        CHECK(mds_write("test_mds_tmp.iso", 1579) == 0);
        f = fopen("test_mds_tmp.mds", "rb");
        n = f ? fread(m, 1, sizeof m, f) : 0;
        if (f) fclose(f);
        remove("test_mds_tmp.mds");
        CHECK(n > 0xD8 && !memcmp(m, "MEDIA DESCRIPTOR", 16) && m[0x10] == 1 && m[0x11] == 3 && m[0x12] == 0x10 &&
              m[0x14] == 1 && m[0x50] == 0x58);
        CHECK(m[0x5C] == (1579 & 255) && m[0x5D] == (1579 >> 8) && m[0x70] == 2 && m[0x70 + 16] == 0 &&
              m[0x70 + 17] == 8 && !strcmp((char *)m + 0xD8, "test_mds_tmp.iso"));
    }
    printf(bad ? "%d failed\n" : "dvdtools tests passed\n", bad);
    return bad != 0;
}
