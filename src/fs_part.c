/* Partition tables: Apple (APM), GPT, MBR with extended partitions. Each partition is probed for file systems. */
#include "dd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int add_part(dd_ctx *c, dd_src *s, dd_node *under, int depth, int idx, const char *label, u64 off, u64 len)
{
    if (!len || off >= s->size) return 0;
    if (len > s->size - off) len = s->size - off;
    char hs[32], nm[300];
    snprintf(nm, sizeof nm, "Partition %d%s%s (%s)", idx, label[0] ? " - " : "", label, dd_human(len, hs));
    dd_node *h = dd_add(under, nm, 1, 0);
    if (!h) return 0;
    h->loaded = 1;
    int n = dd_probe(c, dd_window(c, s, off, len), h, depth + 1);
    if (!n) { /* keep the entry, but say why it is empty */
        snprintf(nm, sizeof nm, "Partition %d%s%s (%s, unrecognised)", idx, label[0] ? " - " : "", label, hs);
        free(h->name);
        h->name = strdup(nm);
    }
    return n;
}

static int probe_apm(dd_ctx *c, dd_src *s, dd_node *under, int depth)
{
    u8 b[512];
    if (!dd_pread(s, 0, b, 512) || be16(b) != 0x4552) return 0;
    u32 bsz = be16(b + 2), n = 0;
    if (bsz < 512 || bsz > 4096) bsz = 512;
    if (!dd_pread(s, bsz, b, 512) || be16(b) != 0x504D) return 0;
    u32 cnt = be32(b + 4);
    if (cnt > 64) cnt = 64;
    for (u32 i = 1; i <= cnt; i++) {
        if (!dd_pread(s, (u64)i * bsz, b, 512) || be16(b) != 0x504D) break;
        char type[33];
        memcpy(type, b + 48, 32);
        type[32] = 0;
        if (!strcmp(type, "Apple_partition_map") || !strcmp(type, "Apple_Free") || !strncmp(type, "Apple_Driver", 12))
            continue;
        char name[33];
        memcpy(name, b + 16, 32);
        name[32] = 0;
        n += add_part(c, s, under, depth, (int)i, name, (u64)be32(b + 8) * bsz, (u64)be32(b + 12) * bsz);
    }
    return n;
}

static int probe_gpt(dd_ctx *c, dd_src *s, dd_node *under, int depth)
{
    u8 h[512];
    if (!dd_pread(s, 512, h, 512) || memcmp(h, "EFI PART", 8)) return 0;
    u64 lba = le64(h + 72);
    u32 cnt = le32(h + 80), esz = le32(h + 84), n = 0;
    if (esz < 128 || esz > 4096 || cnt > 256) return 0;
    u8 *e = malloc(esz);
    if (!e) return 0;
    for (u32 i = 0; i < cnt; i++) {
        if (!dd_pread(s, lba * 512 + (u64)i * esz, e, esz)) break;
        int used = 0;
        for (int k = 0; k < 16; k++)
            if (e[k]) used = 1;
        if (!used) continue;
        u64 first = le64(e + 32), last = le64(e + 40);
        if (last < first) continue;
        char name[200];
        dd_utf16(e + 56, 36, 0, name, sizeof name);
        n += add_part(c, s, under, depth, (int)i + 1, name, first * 512, (last - first + 1) * 512);
    }
    free(e);
    return (int)n;
}

static int probe_mbr(dd_ctx *c, dd_src *s, dd_node *under, int depth)
{
    u8 b[512];
    if (!dd_pread(s, 0, b, 512) || b[510] != 0x55 || b[511] != 0xAA) return 0;
    int valid = 0;
    for (int i = 0; i < 4; i++) {
        const u8 *p = b + 446 + 16 * i;
        if (p[0] != 0 && p[0] != 0x80) return 0;
        if (p[4] && le32(p + 12) && (u64)le32(p + 8) * 512 < s->size) valid = 1;
    }
    if (!valid) return 0;
    int n = 0, idx = 0;
    u64 ext_start = 0;
    for (int i = 0; i < 4; i++) {
        const u8 *p = b + 446 + 16 * i;
        u8 t = p[4];
        if (!t || t == 0xEE) continue;
        u64 st = (u64)le32(p + 8) * 512, ln = (u64)le32(p + 12) * 512;
        if (t == 0x05 || t == 0x0F || t == 0x85) {
            if (!ext_start) ext_start = st;
            continue;
        }
        char lb[24];
        snprintf(lb, sizeof lb, "type %02X", t);
        n += add_part(c, s, under, depth, ++idx, lb, st, ln);
    }
    u64 ebr = ext_start;
    for (int guard = 0; ebr && guard < 32; guard++) {
        u8 e[512];
        if (!dd_pread(s, ebr, e, 512) || e[510] != 0x55 || e[511] != 0xAA) break;
        const u8 *p = e + 446;
        if (p[4]) {
            char lb[24];
            snprintf(lb, sizeof lb, "type %02X", p[4]);
            n += add_part(c, s, under, depth, ++idx, lb, ebr + (u64)le32(p + 8) * 512, (u64)le32(p + 12) * 512);
        }
        u32 nx = le32(p + 16 + 8);
        ebr = e[446 + 16 + 4] && nx ? ext_start + (u64)nx * 512 : 0;
    }
    return n;
}

int fs_part_probe(dd_ctx *c, dd_src *s, dd_node *under, int depth)
{
    int n = probe_apm(c, s, under, depth);
    if (!n) n = probe_gpt(c, s, under, depth);
    if (!n) n = probe_mbr(c, s, under, depth);
    return n;
}
