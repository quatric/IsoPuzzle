/* Reads a source that is shorter than the image (so the last sectors "fail"), then fills the
 * gap from a second image, and checks the output, the counters and the map file. */
#include "rescue.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef _WIN32
#include <io.h>
#define O_BINARY_ _O_BINARY
#else
#define O_BINARY_ 0
#endif
#define SS SS_DATA

static void quiet(void *c, const char *m)
{
    (void)c;
    (void)m;
}
int vok, vbad;
static void count_lines(void *c, const char *m)
{ /* a message can hold a batch of lines */
    (void)c;
    for (const char *p = m; (p = strstr(p, "Sector ")); p++) {
        const char *e = strchr(p, ':');
        if (e && !strncmp(e, ": OK", 4))
            vok++;
        else if (e && !strncmp(e, ": unreadable", 12))
            vbad++;
    }
}

static int same(const char *a, const char *b)
{
    FILE *x = fopen(a, "rb"), *y = fopen(b, "rb");
    int ok = x && y, c;
    while (ok && (c = fgetc(x)) != EOF)
        ok = fgetc(y) == c;
    if (ok) ok = fgetc(y) == EOF;
    if (x) fclose(x);
    if (y) fclose(y);
    return ok;
}

static void write_image(const char *p, long sectors, long zero_from, long zero_to)
{
    FILE *f = fopen(p, "wb");
    unsigned char b[SS];
    for (long s = 0; s < sectors; s++) {
        for (int i = 0; i < SS; i++)
            b[i] = (s >= zero_from && s < zero_to) ? 0 : (unsigned char)(s * 7 + i + 1);
        fwrite(b, 1, SS, f);
    }
    fclose(f);
}

int main(void)
{
    const long N = 134;                          /* not a multiple of CHUNK */
    write_image("build/t_short.img", 130, 0, 0); /* the drive "fails" past sector 129 */
    write_image("build/t_full.img", N, 20, 30);  /* another copy, sectors 20-29 lost */
    remove("build/t_out.iso");
    remove("build/t_out.iso.map");

    rescue_t r;
    memset(&r, 0, sizeof r);
    r.log = quiet;
    int fd = open("build/t_short.img", O_RDONLY | O_BINARY_);
    char why[100];
    assert(rescue_probe(&r, fd, 0, why, sizeof why) == 130 && r.ss == SS_DATA && !r.dev);
    assert(rescue_open(&r, "build/t_out.iso", N) == 0);
    assert(rescue_read(&r, fd, 1) == 1);
    assert(r.good == 130 && r.bad == 4);
    rescue_close(&r);
    rescue_free(&r);
    close(fd);

    /* resume from the map, then merge: sectors 130-133 come from the other image, 20-29 were already good */
    assert(rescue_open(&r, "build/t_out.iso", N) == 0);
    assert(r.good == 130 && r.bad == 4);
    r.dev = 0;
    fd = open("build/t_full.img", O_RDONLY | O_BINARY_);
    assert(rescue_merge(&r, fd) == 4 && r.good == N);
    rescue_close(&r);
    rescue_free(&r);
    close(fd);

    write_image("build/t_expect.img", N, 0, 0);
    assert(same("build/t_out.iso", "build/t_expect.img"));

    /* a raw (Audio CD style) image: 2352-byte sectors, and the .cue next to it */
    {
        FILE *f = fopen("build/t_raw.bin", "wb");
        unsigned char b[SS_RAW];
        for (int s = 0; s < 50; s++) {
            for (int i = 0; i < SS_RAW; i++)
                b[i] = (unsigned char)(s + i + 3);
            fwrite(b, 1, SS_RAW, f);
        }
        fclose(f);
        remove("build/t_rawout.bin");
        remove("build/t_rawout.bin.map");
        rescue_t q;
        memset(&q, 0, sizeof q);
        q.log = quiet;
        fd = open("build/t_raw.bin", O_RDONLY | O_BINARY_);
        assert(rescue_probe(&q, fd, 1, why, sizeof why) == 50 && q.ss == SS_RAW && q.raw);
        assert(rescue_open(&q, "build/t_rawout.bin", 50) == 0 && rescue_read(&q, fd, 1) && q.good == 50);
        rescue_close(&q);
        rescue_free(&q);
        close(fd);
        assert(same("build/t_raw.bin", "build/t_rawout.bin"));
        char cue[256];
        FILE *c = fopen("build/t_rawout.cue", "r");
        assert(c);
        size_t k = fread(cue, 1, sizeof cue - 1, c);
        cue[k] = 0;
        fclose(c);
        assert(strstr(cue, "FILE \"t_rawout.bin\" BINARY") && strstr(cue, "TRACK 01 AUDIO"));
    }
    /* verbose mode: one line per sector (batched), 130 OK and 4 unreadable in the short-source run above */
    {
        extern int vok, vbad;
        remove("build/t_v.iso");
        remove("build/t_v.iso.map");
        rescue_t q;
        memset(&q, 0, sizeof q);
        q.log = count_lines;
        q.verbose = 1;
        fd = open("build/t_short.img", O_RDONLY | O_BINARY_);
        assert(rescue_probe(&q, fd, 0, why, sizeof why) == 130);
        assert(rescue_open(&q, "build/t_v.iso", N) == 0 && rescue_read(&q, fd, 1));
        rescue_close(&q);
        rescue_free(&q);
        close(fd);
        assert(vok == 130 && vbad == 4);
    }
    /* the output name comes from the ISO 9660 volume label in sector 16 */
    {
        unsigned char b[SS_RAW];
        char name[64];
        rescue_t q;
        memset(&q, 0, sizeof q);
        q.log = quiet;
        FILE *f = fopen("build/t_lbl.img", "wb");
        for (int s = 0; s < 20; s++) {
            memset(b, 0, SS_DATA);
            if (s == 16) {
                b[0] = 1;
                memcpy(b + 1, "CD001", 5);
                memset(b + 40, ' ', 32);
                memcpy(b + 40, "My Disc: Vol.1", 14);
            }
            fwrite(b, 1, SS_DATA, f);
        }
        fclose(f);
        fd = open("build/t_lbl.img", O_RDONLY | O_BINARY_);
        assert(rescue_probe(&q, fd, 0, why, sizeof why) == 20);
        rescue_label(&q, fd, name, sizeof name);
        assert(!strcmp(name, "My_Disc__Vol.1"));
        close(fd);
        /* raw 2352-byte sectors: mode 1 header, label 16 bytes in */
        f = fopen("build/t_lbl_raw.bin", "wb");
        for (int s = 0; s < 20; s++) {
            memset(b, 0, SS_RAW);
            if (s == 16) {
                b[1] = 0xFF;
                b[2] = 0xFF;
                b[3] = 0xFF;
                b[9] = 0xFF;
                b[10] = 0xFF;
                b[15] = 1;
                b[16] = 1;
                memcpy(b + 17, "CD001", 5);
                memset(b + 56, ' ', 32);
                memcpy(b + 56, "VIDEO_CD", 8);
            }
            fwrite(b, 1, SS_RAW, f);
        }
        fclose(f);
        fd = open("build/t_lbl_raw.bin", O_RDONLY | O_BINARY_);
        assert(rescue_probe(&q, fd, 1, why, sizeof why) == 20);
        rescue_label(&q, fd, name, sizeof name);
        assert(!strcmp(name, "VIDEO_CD"));
        close(fd);
        /* no label (an image of zeros, a short file): the fallback name */
        fd = open("build/t_short.img", O_RDONLY | O_BINARY_);
        rescue_probe(&q, fd, 0, why, sizeof why);
        rescue_label(&q, fd, name, sizeof name);
        assert(!strcmp(name, "recovered"));
        close(fd);
    }
    puts("test_rescue ok");
    return 0;
}
