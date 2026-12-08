/* discdig core: containers (ISO/BIN/CUE/MDS/NRG/CCD/devices), file systems
 * (ISO 9660+Joliet+Rock Ridge, UDF, HFS, HFS+, FAT12/16/32) and partition
 * tables (MBR, GPT, Apple) behind one lazily-loaded tree. No GUI code here. */
#ifndef DD_H
#define DD_H
#define _FILE_OFFSET_BITS 64
#include <stddef.h>
#include <stdint.h>

typedef int64_t i64;
typedef uint64_t u64;
typedef uint32_t u32;
typedef uint16_t u16;
typedef uint8_t u8;

/* Byte-addressed readable thing: a file, a device, a track, a partition. */
typedef struct dd_src {
    i64 (*read)(struct dd_src *, u64 off, void *buf, size_t n); /* bytes read, or -1 */
    void (*close)(struct dd_src *);
    u64 size;
    void *p;
    struct dd_src *parent;
    struct dd_src *next_open; /* ctx list, closed together */
} dd_src;

struct dd_vol;
typedef struct dd_node {
    char *name;
    int isdir, loaded;
    int ui;     /* free for the GUI (expanded flag) */
    u64 size;
    struct dd_node *parent, *child, *last, *next;
    struct dd_vol *vol;
    u64 a, b;   /* file-system private */
    void *x;    /* file-system private, owned by the vol */
} dd_node;

typedef struct dd_fsops {
    int (*readdir)(struct dd_vol *, dd_node *);
    i64 (*read)(struct dd_vol *, dd_node *, u64 off, void *buf, size_t n);
    void (*destroy)(struct dd_vol *);
    int (*locate)(struct dd_vol *, dd_node *, u64 *off);   /* optional: where a contiguous file starts in the volume's source */
} dd_fsops;

typedef struct dd_vol {
    const dd_fsops *ops;
    dd_src *src;
    void *p;
    dd_node *root;
    struct dd_vol *next;
} dd_vol;

typedef struct dd_ctx {
    dd_node root;
    dd_src *top;      /* the whole logical medium (for imaging / carving) */
    dd_src *srcs;     /* every source opened, for cleanup */
    dd_vol *vols;
    char info[256];
    char path[1024];
} dd_ctx;

/* progress: return non-zero to cancel */
typedef int (*dd_progress)(void *ud, u64 done, u64 total, const char *what);

dd_ctx *dd_open(const char *path, char *err, size_t errsz);
void dd_close(dd_ctx *);
int dd_expand(dd_node *);                                  /* loads children once */
i64 dd_read(dd_node *, u64 off, void *buf, size_t n);      /* file contents; unreadable parts zero-filled by callers */
int dd_extract(dd_node *, const char *outdir, dd_progress, void *ud); /* file or whole folder; returns #unreadable files, -1 cancelled/error */
int dd_image(dd_ctx *, const char *out, dd_progress, void *ud);        /* whole medium -> file; returns #bad sectors, -1 error */
int dd_carve(dd_ctx *, const char *outdir, dd_progress, void *ud);     /* returns #files, -1 error */
/* While set, extraction asks this first for file contents: return the bytes read, -1 on error, or -2 to
 * let the ordinary reader handle it (used to read CSS-scrambled VOB files through libdvdcss). */
extern i64 (*dd_read_hook)(dd_node *, u64 off, void *buf, size_t n);
int dd_locate(dd_node *, u64 *abs);                        /* absolute byte offset of a contiguous file on the whole medium; 0 if unknown */
extern u64 dd_split_limit;                                  /* bytes per part when extracting; 0 = do not split */
void dd_path(dd_node *, char *out, size_t n);              /* "Vol/dir/file" */
const char *dd_human(u64 n, char *buf);                    /* "1.4 MB" */

/* helpers used by the file-system modules */
int dd_pread(dd_src *, u64 off, void *buf, size_t n);      /* 1 if exactly n bytes were read */
dd_src *dd_window(struct dd_ctx *, dd_src *parent, u64 off, u64 len);
dd_node *dd_add(dd_node *parent, const char *name, int isdir, u64 size);
dd_node *dd_add_volume(dd_ctx *, dd_node *under, const char *label, const dd_fsops *, dd_src *, void *p);
int dd_probe(dd_ctx *, dd_src *, dd_node *under, int depth); /* find volumes in src; returns count */
static inline u32 le32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static inline u16 le16(const u8 *p) { return p[0] | p[1] << 8; }
static inline u64 le64(const u8 *p) { return le32(p) | (u64)le32(p + 4) << 32; }
static inline u32 be32(const u8 *p) { return p[3] | p[2] << 8 | p[1] << 16 | (u32)p[0] << 24; }
static inline u16 be16(const u8 *p) { return p[1] | p[0] << 8; }
static inline u64 be64(const u8 *p) { return be32(p + 4) | (u64)be32(p) << 32; }
int dd_utf16(const u8 *s, int nchars, int big_endian, char *out, size_t cap); /* -> UTF-8 */

/* file-system probes: each adds volumes under `under`, returns how many */
int fs_iso_probe(dd_ctx *, dd_src *, dd_node *under);
int fs_udf_probe(dd_ctx *, dd_src *, dd_node *under);
int fs_hfs_probe(dd_ctx *, dd_src *, dd_node *under, int depth);
int fs_fat_probe(dd_ctx *, dd_src *, dd_node *under);
int fs_part_probe(dd_ctx *, dd_src *, dd_node *under, int depth);
extern const dd_fsops fs_audio_ops;
dd_node *dd_add_audio(dd_ctx *, dd_node *folder, dd_src *file, const char *name, u64 off, u64 len);
#endif
