#include "aspi.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#pragma GCC diagnostic ignored "-Wcast-function-type"

/* the ASPI structures (wnaspi32.h), byte-packed */
#pragma pack(push, 1)
typedef struct {
    BYTE cmd, status, ha, flags;
    DWORD rsvd;
    BYTE target, lun;
    WORD r1;
    DWORD buflen;
    BYTE *buf;
    BYTE senselen, cdblen, hastat, targstat;
    void *post;
    BYTE r2[20];
    BYTE cdb[16];
    BYTE sense[16];
} srb_exec;
typedef struct {
    BYTE cmd, status, ha, flags;
    DWORD rsvd;
    BYTE target, lun, type, r1;
} srb_dev;
#pragma pack(pop)

enum { SC_GET_DEV_TYPE = 1, SC_EXEC = 2, SS_PENDING = 0, SS_COMP = 1, DTYPE_CDROM = 5 };

static HMODULE dll;
static DWORD(__cdecl *send_cmd)(void *);
static DWORD(__cdecl *support_info)(void);
static char err[160];
static struct {
    int ha, id, lun;
} dev[32];
static int ndev;

void aspi_set_error(const char *m)
{
    snprintf(err, sizeof err, "%s", m);
}
const char *aspi_error(void)
{
    return err;
}

int aspi_name(const char *s)
{
    return s[0] == 'A' && isdigit((unsigned char)s[1]) && strstr(s, ":T") && strstr(s, ":L");
}

static int load(void)
{
    if (send_cmd) return 1;
    dll = LoadLibraryA("wnaspi32.dll");
    if (dll) {
        send_cmd = (DWORD(__cdecl *)(void *))GetProcAddress(dll, "SendASPI32Command");
        support_info = (DWORD(__cdecl *)(void))GetProcAddress(dll, "GetASPI32SupportInfo");
    }
    if (!send_cmd || !support_info) {
        send_cmd = NULL;
        aspi_set_error("wnaspi32.dll was not found: this version of Windows needs an ASPI layer to read discs");
        return 0;
    }
    return 1;
}

static int slot_for(int ha, int id, int lun)
{
    for (int i = 0; i < ndev; i++)
        if (dev[i].ha == ha && dev[i].id == id && dev[i].lun == lun) return i;
    if (ndev == (int)(sizeof dev / sizeof *dev)) return -1;
    dev[ndev].ha = ha;
    dev[ndev].id = id;
    dev[ndev].lun = lun;
    return ndev++;
}

int aspi_open(const char *name)
{
    int ha, id, lun, slot;
    err[0] = 0;
    if (!load()) return -1;
    if (sscanf(name, "A%d:T%d:L%d", &ha, &id, &lun) != 3 || (slot = slot_for(ha, id, lun)) < 0) {
        aspi_set_error("not an ASPI device name (expected A<adapter>:T<target>:L<lun>)");
        return -1;
    }
    return ASPI_FD + slot;
}

int aspi_exec(int fd, const unsigned char *cdb, int cl, void *buf, long len, int in)
{
    static srb_exec s; /* static: after a time-out the ASPI layer may still write into it */
    static HANDLE ev;
    int slot = fd - ASPI_FD;
    if (!send_cmd || slot < 0 || slot >= ndev) return 0;
    if (!ev) ev = CreateEventA(NULL, TRUE, FALSE, NULL);
    memset(&s, 0, sizeof s);
    ResetEvent(ev);
    s.cmd = SC_EXEC;
    s.ha = (BYTE)dev[slot].ha;
    s.target = (BYTE)dev[slot].id;
    s.lun = (BYTE)dev[slot].lun;
    s.flags = (BYTE)((len ? (in ? 0x08 : 0x10) : 0x18) | 0x40); /* data in / out / none, notify through the event */
    s.buflen = (DWORD)len;
    s.buf = buf;
    s.senselen = 14;
    s.cdblen = (BYTE)cl;
    s.post = ev;
    memcpy(s.cdb, cdb, cl);
    if (send_cmd(&s) == SS_PENDING && WaitForSingleObject(ev, 30000) != WAIT_OBJECT_0) return 0;
    return s.status == SS_COMP && s.targstat == 0;
}

int aspi_list(char (*out)[64], int max, int need_disc)
{
    int n = 0;
    if (!load()) return 0;
    DWORD adapters = support_info() & 0xFF;
    for (DWORD ha = 0; ha < adapters; ha++)
        for (int id = 0; id < 16 && n < max; id++) {
            srb_dev d;
            memset(&d, 0, sizeof d);
            d.cmd = SC_GET_DEV_TYPE;
            d.ha = (BYTE)ha;
            d.target = (BYTE)id;
            send_cmd(&d);
            if (d.status != SS_COMP || d.type != DTYPE_CDROM) continue;
            if (need_disc) {
                int slot = slot_for((int)ha, id, 0), ready = 0;
                unsigned char tur[6] = {0};
                /* the first answer after a disc change is a "unit attention", so ask twice */
                for (int tries = 0; tries < 2 && !ready; tries++)
                    ready = slot >= 0 && aspi_exec(ASPI_FD + slot, tur, 6, NULL, 0, 0);
                if (!ready) continue;
            }
            snprintf(out[n++], 64, "A%d:T%d:L0", (int)ha, id);
        }
    return n;
}

void aspi_tray(const char *name, int eject)
{
    char first[1][64];
    int fd;
    if (!aspi_name(name)) {
        if (!aspi_list(first, 1, 0)) return;
        name = first[0];
    }
    fd = aspi_open(name);
    if (fd >= 0) {
        unsigned char ss[6] = {0x1B, 0, 0, 0, (unsigned char)(eject ? 0x02 : 0x03), 0};
        aspi_exec(fd, ss, 6, NULL, 0, 0);
    }
}
