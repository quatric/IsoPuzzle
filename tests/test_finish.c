/* Starts a long read of a sparse image and ends it at once with app_finish: the job must stop quickly
 * and leave a usable image and map behind. */
#include "app_core.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void quiet(void *c, const char *m) { (void)c; (void)m; }

int main(void) {
    int fd = open("build/t_big.img", O_RDWR | O_CREAT | O_TRUNC, 0644);
    assert(fd >= 0 && ftruncate(fd, (off_t)8 << 30) == 0);   /* 8 GB of zeros, read lazily */
    close(fd);
    remove("build/recovered.iso"); remove("build/recovered.iso.map");

    app_t a; app_init(&a, quiet, NULL, NULL);
    strcpy(a.source, "build/t_big.img"); strcpy(a.outdir, "build");
    assert(app_start(&a) == 0);
    usleep(100000);
    app_finish(&a);
    for (int i = 0; i < 100 && a.busy; i++) usleep(50000);
    assert(!a.busy);                                   /* stopped, not run to the end of 8 GB */
    assert(a.r.stop && a.r.good < a.r.total);
    struct stat st;
    assert(stat("build/recovered.iso.map", &st) == 0 && st.st_size == a.r.total);   /* the map was kept */
    assert(stat("build/recovered.iso", &st) == 0 && st.st_size == (off_t)a.r.total * SS_DATA);
    remove("build/t_big.img"); remove("build/recovered.iso");
    puts("test_finish ok");
    return 0;
}
