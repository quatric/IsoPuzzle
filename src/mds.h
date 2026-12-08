#ifndef MDS_H
#define MDS_H
/* Alcohol 120% media descriptor for a 2048-byte-sector ISO (what DVD Decrypter writes beside an image):
 * <image>.mds names the .iso as its data file. 0 on success. Disc structures (DVD physical format, BCA)
 * are not included, as the system cannot read them without a drive command set. */
/* Alcohol 120% .mds writer (layout from the Aaru Alcohol120 sources): 0x58-byte header, one session, one
 * DVD track with a TrackExtra and a footer holding the data file name. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void mds_p16(unsigned char *p, unsigned v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }
static void mds_p32(unsigned char *p, unsigned long v) { mds_p16(p, (unsigned)(v & 0xFFFF)); mds_p16(p + 2, (unsigned)((v >> 16) & 0xFFFF)); }
static int mds_write(const char *iso, unsigned long sectors) {
    char path[1100], name[1024]; unsigned char b[0x100 + 1024]; size_t len, base, nl;
    const char *s = strrchr(iso, '/'), *s2 = strrchr(iso, '\\');
    if (s2 > s) s = s2;
    snprintf(name, sizeof name, "%s", s ? s + 1 : iso);
    snprintf(path, sizeof path, "%s", iso);
    char *dot = strrchr(path, '.'), *sl = strrchr(path, '/'), *bs = strrchr(path, '\\');
    if (!dot || dot < sl || dot < bs) dot = path + strlen(path);
    snprintf(dot, sizeof path - (size_t)(dot - path), ".mds");
    memset(b, 0, sizeof b);
    memcpy(b, "MEDIA DESCRIPTOR", 16); b[0x10] = 1; b[0x11] = 3;
    mds_p16(b + 0x12, 0x10);            /* DVD */
    mds_p16(b + 0x14, 1);               /* sessions */
    mds_p32(b + 0x50, 0x58);            /* session block */
    /* session, 24 bytes at 0x58 */
    mds_p32(b + 0x58, 0); mds_p32(b + 0x5C, sectors); mds_p16(b + 0x60, 1);
    b[0x62] = 1;                    /* one track block */
    mds_p16(b + 0x64, 1); mds_p16(b + 0x66, 1);
    mds_p32(b + 0x6C, 0x70);            /* track block */
    /* track, 80 bytes at 0x70 */
    b[0x70] = 0x02;                 /* DVD */
    b[0x70 + 3] = 1; b[0x70 + 4] = 1;   /* tno, point */
    mds_p32(b + 0x70 + 12, 0xC0);       /* extra */
    mds_p16(b + 0x70 + 16, 2048);
    mds_p32(b + 0x70 + 36, 0); /* start LBA; start offset (8 bytes at +40) stays 0 */
    mds_p32(b + 0x70 + 48, 1);          /* files */
    mds_p32(b + 0x70 + 52, 0xC8);       /* footer */
    /* extra at 0xC0: pregap, sectors */
    mds_p32(b + 0xC0, 0); mds_p32(b + 0xC4, sectors);
    /* footer at 0xC8: filename offset, widechar, 2 unknowns; then the name */
    mds_p32(b + 0xC8, 0xD8); mds_p32(b + 0xCC, 0);
    nl = strlen(name); if (nl > 800) nl = 800;
    base = 0xD8; memcpy(b + base, name, nl); len = base + nl + 1;
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    size_t w = fwrite(b, 1, len, f);
    int r = fclose(f);
    return w == len && r == 0 ? 0 : -1;
}
#endif
