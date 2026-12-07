/* =========================================================================
 * NewPy Runtime: Zero-Dependency Native ZIP Archive Engine (std/zip)
 *
 * Implements:
 *   - IEEE 802.3 CRC-32
 *   - Full RFC 1951 DEFLATE decompression (Stored + Fixed + Dynamic Huffman)
 *   - RFC 1951 DEFLATE compression (LZ77 hash-chain + Fixed Huffman)
 *   - Standard PKZIP reader & writer (Method 0 STORE & Method 8 DEFLATE)
 * ========================================================================= */

#define _CRT_SECURE_NO_WARNINGS
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void* np_alloc(int64_t bytes);
typedef void (*NpGcFinalizer)(void* payload);
extern void* np_alloc_finalizable(int64_t bytes, NpGcFinalizer finalizer);
extern void np_gc_set_finalizer(void* payload, NpGcFinalizer finalizer);
extern void np_throw(const char* msg);

static char* zip_strdup_gc(const char* s) {
    if (!s) s = "";
    size_t n = strlen(s);
    char* out = (char*)np_alloc((int64_t)(n + 1));
    if (n > 0) memcpy(out, s, n);
    out[n] = '\0';
    return out;
}

static char* zip_strdup_c(const char* s) {
    if (!s) s = "";
    size_t n = strlen(s);
    char* out = (char*)malloc(n + 1);
    if (out) { memcpy(out, s, n); out[n] = '\0'; }
    return out;
}

/* =========================================================================
 * IEEE 802.3 CRC-32
 * ========================================================================= */
static uint32_t g_crc32_tab[256];
static int g_crc32_inited = 0;

static void zip_crc32_init(void) {
    if (g_crc32_inited) return;
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
        g_crc32_tab[i] = c;
    }
    g_crc32_inited = 1;
}

static uint32_t zip_crc32_calc(const uint8_t* data, size_t len) {
    zip_crc32_init();
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        c = g_crc32_tab[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

int64_t np_zip_crc32(const void* data, int64_t len) {
    if (!data || len <= 0) return (int64_t)zip_crc32_calc((const uint8_t*)"", 0);
    return (int64_t)zip_crc32_calc((const uint8_t*)data, (size_t)len);
}

/* =========================================================================
 * RFC 1951 Tables
 * ========================================================================= */
static const uint16_t kLenBase[29] = {
    3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,
    35,43,51,59,67,83,99,115,131,163,195,227,258
};
static const uint8_t kLenExtra[29] = {
    0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,
    3,3,3,3,4,4,4,4,5,5,5,5,0
};
static const uint16_t kDistBase[30] = {
    1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,
    257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
};
static const uint8_t kDistExtra[30] = {
    0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,
    7,7,8,8,9,9,10,10,11,11,12,12,13,13
};
static const uint8_t kCodeLenOrder[19] = {
    16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15
};

/* =========================================================================
 * RFC 1951 INFLATE (Decompressor)
 * ========================================================================= */
typedef struct {
    const uint8_t* src;
    size_t len;
    size_t pos;
    uint32_t bitbuf;
    int bitcnt;
} InfReader;

static int inf_need(InfReader* r, int n) {
    while (r->bitcnt < n) {
        if (r->pos >= r->len) return 0;
        r->bitbuf |= ((uint32_t)r->src[r->pos++]) << r->bitcnt;
        r->bitcnt += 8;
    }
    return 1;
}

static uint32_t inf_bits(InfReader* r, int n, int* ok) {
    if (n == 0) return 0;
    if (!inf_need(r, n)) { *ok = 0; return 0; }
    uint32_t v = r->bitbuf & ((1u << n) - 1u);
    r->bitbuf >>= n;
    r->bitcnt -= n;
    return v;
}

#define INF_MAXBITS 15
typedef struct {
    uint16_t count[INF_MAXBITS + 1];
    uint16_t symbol[320];
} InfHuff;

static int inf_build_huff(InfHuff* h, const uint8_t* lengths, int num) {
    uint16_t offs[INF_MAXBITS + 1];
    memset(h->count, 0, sizeof(h->count));
    for (int i = 0; i < num; ++i) {
        if (lengths[i] > INF_MAXBITS) return 0;
        h->count[lengths[i]]++;
    }
    h->count[0] = 0;
    int left = 1;
    for (int len = 1; len <= INF_MAXBITS; ++len) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return 0;
    }
    offs[1] = 0;
    for (int len = 1; len < INF_MAXBITS; ++len) {
        offs[len + 1] = (uint16_t)(offs[len] + h->count[len]);
    }
    for (int sym = 0; sym < num; ++sym) {
        if (lengths[sym] != 0) {
            h->symbol[offs[lengths[sym]]++] = (uint16_t)sym;
        }
    }
    return 1;
}

static int inf_decode(InfReader* r, const InfHuff* h, int* ok) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= INF_MAXBITS; ++len) {
        code |= (int)inf_bits(r, 1, ok);
        if (!*ok) return -1;
        int cnt = h->count[len];
        if (code - cnt < first) {
            return (int)h->symbol[index + (code - first)];
        }
        index += cnt;
        first += cnt;
        first <<= 1;
        code <<= 1;
    }
    *ok = 0;
    return -1;
}

static int zip_inflate(const uint8_t* src, size_t src_len, uint8_t* dst, size_t dst_cap, size_t* out_len) {
    InfReader r = { src, src_len, 0, 0, 0 };
    size_t op = 0;
    int ok = 1;

    while (ok) {
        uint32_t bfinal = inf_bits(&r, 1, &ok);
        uint32_t btype  = inf_bits(&r, 2, &ok);
        if (!ok) return 0;

        if (btype == 0) {
            /* Stored block */
            r.bitbuf = 0; r.bitcnt = 0;
            if (r.pos + 4 > r.len) return 0;
            uint16_t blen  = (uint16_t)(r.src[r.pos] | (r.src[r.pos + 1] << 8));
            uint16_t nlen  = (uint16_t)(r.src[r.pos + 2] | (r.src[r.pos + 3] << 8));
            r.pos += 4;
            if (((unsigned)blen + (unsigned)nlen) != 0xFFFFu) return 0;
            if (r.pos + blen > r.len || op + blen > dst_cap) return 0;
            memcpy(dst + op, r.src + r.pos, blen);
            r.pos += blen;
            op += blen;
        } else if (btype == 1 || btype == 2) {
            InfHuff lit_h, dist_h;
            uint8_t lengths[320];
            if (btype == 1) {
                int i = 0;
                for (; i <= 143; ++i) lengths[i] = 8;
                for (; i <= 255; ++i) lengths[i] = 9;
                for (; i <= 279; ++i) lengths[i] = 7;
                for (; i <= 287; ++i) lengths[i] = 8;
                if (!inf_build_huff(&lit_h, lengths, 288)) return 0;
                for (i = 0; i < 32; ++i) lengths[i] = 5;
                if (!inf_build_huff(&dist_h, lengths, 32)) return 0;
            } else {
                int hlit  = (int)inf_bits(&r, 5, &ok) + 257;
                int hdist = (int)inf_bits(&r, 5, &ok) + 1;
                int hclen = (int)inf_bits(&r, 4, &ok) + 4;
                if (!ok || hlit > 286 || hdist > 30) return 0;
                uint8_t cl_lens[19];
                memset(cl_lens, 0, sizeof(cl_lens));
                for (int i = 0; i < hclen; ++i) {
                    cl_lens[kCodeLenOrder[i]] = (uint8_t)inf_bits(&r, 3, &ok);
                }
                if (!ok) return 0;
                InfHuff cl_h;
                if (!inf_build_huff(&cl_h, cl_lens, 19)) return 0;
                int total = hlit + hdist;
                int idx = 0;
                while (idx < total && ok) {
                    int sym = inf_decode(&r, &cl_h, &ok);
                    if (!ok) return 0;
                    if (sym < 16) {
                        lengths[idx++] = (uint8_t)sym;
                    } else if (sym == 16) {
                        if (idx == 0) return 0;
                        int rep = (int)inf_bits(&r, 2, &ok) + 3;
                        uint8_t prev = lengths[idx - 1];
                        while (rep-- > 0 && idx < total) lengths[idx++] = prev;
                    } else if (sym == 17) {
                        int rep = (int)inf_bits(&r, 3, &ok) + 3;
                        while (rep-- > 0 && idx < total) lengths[idx++] = 0;
                    } else if (sym == 18) {
                        int rep = (int)inf_bits(&r, 7, &ok) + 11;
                        while (rep-- > 0 && idx < total) lengths[idx++] = 0;
                    } else {
                        return 0;
                    }
                }
                if (!ok) return 0;
                if (!inf_build_huff(&lit_h, lengths, hlit)) return 0;
                if (!inf_build_huff(&dist_h, lengths + hlit, hdist)) return 0;
            }

            while (ok) {
                int sym = inf_decode(&r, &lit_h, &ok);
                if (!ok) return 0;
                if (sym < 256) {
                    if (op >= dst_cap) return 0;
                    dst[op++] = (uint8_t)sym;
                } else if (sym == 256) {
                    break;
                } else {
                    int lidx = sym - 257;
                    if (lidx < 0 || lidx >= 29) return 0;
                    size_t mlen = (size_t)kLenBase[lidx] + (size_t)inf_bits(&r, kLenExtra[lidx], &ok);
                    int dsym = inf_decode(&r, &dist_h, &ok);
                    if (!ok || dsym < 0 || dsym >= 30) return 0;
                    size_t mdist = (size_t)kDistBase[dsym] + (size_t)inf_bits(&r, kDistExtra[dsym], &ok);
                    if (!ok || mdist == 0 || mdist > op || op + mlen > dst_cap) return 0;
                    for (size_t k = 0; k < mlen; ++k) {
                        dst[op] = dst[op - mdist];
                        op++;
                    }
                }
            }
        } else {
            return 0;
        }
        if (bfinal) break;
    }
    if (out_len) *out_len = op;
    return ok ? 1 : 0;
}

/* =========================================================================
 * RFC 1951 DEFLATE (Compressor: LZ77 Hash-Chain + Fixed Huffman)
 * ========================================================================= */
typedef struct {
    uint8_t* data;
    size_t len;
    size_t cap;
    uint32_t bitbuf;
    int bitcnt;
} DefWriter;

static void def_reserve(DefWriter* w, size_t extra) {
    if (w->len + extra <= w->cap) return;
    size_t nc = w->cap ? w->cap * 2 : 1024;
    while (nc < w->len + extra) nc *= 2;
    w->data = (uint8_t*)realloc(w->data, nc);
    w->cap = nc;
}

static void def_put_bits(DefWriter* w, uint32_t val, int nbits) {
    w->bitbuf |= (val << w->bitcnt);
    w->bitcnt += nbits;
    while (w->bitcnt >= 8) {
        def_reserve(w, 1);
        w->data[w->len++] = (uint8_t)(w->bitbuf & 0xFFu);
        w->bitbuf >>= 8;
        w->bitcnt -= 8;
    }
}

static uint32_t def_rev_bits(uint32_t v, int n) {
    uint32_t r = 0;
    for (int i = 0; i < n; ++i) {
        r = (r << 1) | (v & 1u);
        v >>= 1;
    }
    return r;
}

static void def_put_fixed_lit(DefWriter* w, int sym) {
    if (sym <= 143) {
        def_put_bits(w, def_rev_bits((uint32_t)(0x30 + sym), 8), 8);
    } else if (sym <= 255) {
        def_put_bits(w, def_rev_bits((uint32_t)(0x190 + (sym - 144)), 9), 9);
    } else if (sym <= 279) {
        def_put_bits(w, def_rev_bits((uint32_t)(sym - 256), 7), 7);
    } else {
        def_put_bits(w, def_rev_bits((uint32_t)(0xC0 + (sym - 280)), 8), 8);
    }
}

static void def_put_match(DefWriter* w, int mlen, int mdist) {
    int lidx = 0;
    while (lidx < 28 && mlen >= kLenBase[lidx + 1]) lidx++;
    def_put_fixed_lit(w, 257 + lidx);
    if (kLenExtra[lidx] > 0) {
        def_put_bits(w, (uint32_t)(mlen - kLenBase[lidx]), kLenExtra[lidx]);
    }
    int didx = 0;
    while (didx < 29 && mdist >= kDistBase[didx + 1]) didx++;
    def_put_bits(w, def_rev_bits((uint32_t)didx, 5), 5);
    if (kDistExtra[didx] > 0) {
        def_put_bits(w, (uint32_t)(mdist - kDistBase[didx]), kDistExtra[didx]);
    }
}

#define DEF_HASH_BITS 15
#define DEF_HASH_SIZE (1 << DEF_HASH_BITS)
#define DEF_WIN_SIZE  32768
#define DEF_WIN_MASK  (DEF_WIN_SIZE - 1)

static uint32_t def_hash3(const uint8_t* p) {
    return (((uint32_t)p[0] << 10) ^ ((uint32_t)p[1] << 5) ^ (uint32_t)p[2]) & (DEF_HASH_SIZE - 1);
}

static uint8_t* zip_deflate(const uint8_t* src, size_t len, size_t* out_len) {
    DefWriter w = { NULL, 0, 0, 0, 0 };
    def_reserve(&w, len / 2 + 64);
    /* BFINAL = 1, BTYPE = 01 (Fixed Huffman) */
    def_put_bits(&w, 1, 1);
    def_put_bits(&w, 1, 2);

    int32_t* head = (int32_t*)malloc(DEF_HASH_SIZE * sizeof(int32_t));
    int32_t* prev = (int32_t*)malloc(DEF_WIN_SIZE * sizeof(int32_t));
    if (head && prev && len >= 3) {
        for (int i = 0; i < DEF_HASH_SIZE; ++i) head[i] = -1;
        for (int i = 0; i < DEF_WIN_SIZE; ++i) prev[i] = -1;

        size_t i = 0;
        while (i < len) {
            int best_len = 0, best_dist = 0;
            if (i + 3 <= len) {
                uint32_t h = def_hash3(src + i);
                int32_t cand = head[h];
                prev[i & DEF_WIN_MASK] = cand;
                head[h] = (int32_t)i;

                int max_chain = 32;
                int max_ml = (len - i > 258) ? 258 : (int)(len - i);
                while (cand >= 0 && max_chain-- > 0) {
                    size_t dist = i - (size_t)cand;
                    if (dist == 0 || dist > DEF_WIN_SIZE) break;
                    if (src[cand] == src[i] && src[cand + 1] == src[i + 1] && src[cand + 2] == src[i + 2]) {
                        int ml = 3;
                        while (ml < max_ml && src[(size_t)cand + (size_t)ml] == src[i + (size_t)ml]) ml++;
                        if (ml > best_len) {
                            best_len = ml;
                            best_dist = (int)dist;
                            if (best_len >= max_ml) break;
                        }
                    }
                    int32_t next_c = prev[cand & DEF_WIN_MASK];
                    if (next_c >= cand) break;
                    cand = next_c;
                }
            }

            if (best_len >= 3) {
                def_put_match(&w, best_len, best_dist);
                /* Insert skipped positions into hash table */
                for (int k = 1; k < best_len; ++k) {
                    if (i + (size_t)k + 3 <= len) {
                        uint32_t h = def_hash3(src + i + (size_t)k);
                        prev[(i + (size_t)k) & DEF_WIN_MASK] = head[h];
                        head[h] = (int32_t)(i + (size_t)k);
                    }
                }
                i += (size_t)best_len;
            } else {
                def_put_fixed_lit(&w, src[i]);
                i++;
            }
        }
    } else {
        for (size_t i = 0; i < len; ++i) def_put_fixed_lit(&w, src[i]);
    }
    free(head);
    free(prev);

    /* End of block symbol 256 + flush trailing bits */
    def_put_fixed_lit(&w, 256);
    if (w.bitcnt > 0) {
        def_reserve(&w, 1);
        w.data[w.len++] = (uint8_t)(w.bitbuf & 0xFFu);
        w.bitbuf = 0;
        w.bitcnt = 0;
    }
    if (out_len) *out_len = w.len;
    return w.data;
}

/* =========================================================================
 * Little-Endian Helpers
 * ========================================================================= */
static void put_u16(FILE* f, uint16_t v) {
    uint8_t b[2] = { (uint8_t)(v & 0xFF), (uint8_t)((v >> 8) & 0xFF) };
    fwrite(b, 1, 2, f);
}
static void put_u32(FILE* f, uint32_t v) {
    uint8_t b[4] = {
        (uint8_t)(v & 0xFF), (uint8_t)((v >> 8) & 0xFF),
        (uint8_t)((v >> 16) & 0xFF), (uint8_t)((v >> 24) & 0xFF)
    };
    fwrite(b, 1, 4, f);
}
static uint16_t get_u16(const uint8_t* p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t get_u32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* =========================================================================
 * ZIP Writer
 * ========================================================================= */
typedef struct {
    char* name;
    uint16_t method;
    uint32_t crc;
    uint32_t comp_size;
    uint32_t uncomp_size;
    uint32_t local_offset;
} NpZipEntry;

typedef struct {
    FILE* fp;
    NpZipEntry* entries;
    int count;
    int cap;
    int closed;
} NpZipWriter;

void np_zip_writer_close(void* h);

void* np_zip_writer_open(const char* path) {
    if (!path || !*path) np_throw("ZipError: empty output path");
    FILE* fp = fopen(path, "wb");
    if (!fp) np_throw("ZipError: failed to create zip file");
    NpZipWriter* zw = (NpZipWriter*)np_alloc_finalizable((int64_t)sizeof(NpZipWriter), np_zip_writer_close);
    zw->fp = fp;
    return zw;
}

void np_zip_writer_add(void* h, const char* arc_name, const void* data, int64_t len, int64_t compress) {
    NpZipWriter* zw = (NpZipWriter*)h;
    if (!zw || zw->closed || !zw->fp) np_throw("ZipError: writer is closed");
    if (!arc_name || !*arc_name) np_throw("ZipError: empty archive entry name");
    if (len < 0) len = 0;

    char* clean_name = zip_strdup_c(arc_name);
    for (char* p = clean_name; *p; ++p) if (*p == '\\') *p = '/';
    uint16_t nlen = (uint16_t)strlen(clean_name);

    const uint8_t* raw = (const uint8_t*)(data ? data : "");
    uint32_t crc = zip_crc32_calc(raw, (size_t)len);

    uint16_t method = 0;
    const uint8_t* payload = raw;
    size_t payload_len = (size_t)len;
    uint8_t* comp_buf = NULL;

    if (compress && len > 0) {
        size_t clen = 0;
        comp_buf = zip_deflate(raw, (size_t)len, &clen);
        if (comp_buf && clen < (size_t)len) {
            method = 8;
            payload = comp_buf;
            payload_len = clen;
        }
    }

    uint32_t offset = (uint32_t)ftell(zw->fp);
    /* Local File Header */
    put_u32(zw->fp, 0x04034b50u);
    put_u16(zw->fp, 20);      /* version needed: 2.0 */
    put_u16(zw->fp, 0x0800u); /* UTF-8 filename flag */
    put_u16(zw->fp, method);
    put_u16(zw->fp, 0);       /* mod time */
    put_u16(zw->fp, 0x5421u); /* mod date */
    put_u32(zw->fp, crc);
    put_u32(zw->fp, (uint32_t)payload_len);
    put_u32(zw->fp, (uint32_t)len);
    put_u16(zw->fp, nlen);
    put_u16(zw->fp, 0);       /* extra len */
    fwrite(clean_name, 1, nlen, zw->fp);
    if (payload_len > 0) fwrite(payload, 1, payload_len, zw->fp);
    free(comp_buf);

    if (zw->count >= zw->cap) {
        int nc = zw->cap ? zw->cap * 2 : 16;
        zw->entries = (NpZipEntry*)realloc(zw->entries, (size_t)nc * sizeof(NpZipEntry));
        zw->cap = nc;
    }
    NpZipEntry* e = &zw->entries[zw->count++];
    e->name = clean_name;
    e->method = method;
    e->crc = crc;
    e->comp_size = (uint32_t)payload_len;
    e->uncomp_size = (uint32_t)len;
    e->local_offset = offset;
}

void np_zip_writer_close(void* h) {
    NpZipWriter* zw = (NpZipWriter*)h;
    if (!zw || zw->closed) return;
    np_gc_set_finalizer(zw, NULL);
    zw->closed = 1;
    if (zw->fp) {
        uint32_t cd_offset = (uint32_t)ftell(zw->fp);
        for (int i = 0; i < zw->count; ++i) {
            NpZipEntry* e = &zw->entries[i];
            uint16_t nlen = (uint16_t)strlen(e->name);
            put_u32(zw->fp, 0x02014b50u); /* Central Dir signature */
            put_u16(zw->fp, 20);          /* version made by */
            put_u16(zw->fp, 20);          /* version needed */
            put_u16(zw->fp, 0x0800u);     /* UTF-8 flag */
            put_u16(zw->fp, e->method);
            put_u16(zw->fp, 0);
            put_u16(zw->fp, 0x5421u);
            put_u32(zw->fp, e->crc);
            put_u32(zw->fp, e->comp_size);
            put_u32(zw->fp, e->uncomp_size);
            put_u16(zw->fp, nlen);
            put_u16(zw->fp, 0); /* extra */
            put_u16(zw->fp, 0); /* comment */
            put_u16(zw->fp, 0); /* disk */
            put_u16(zw->fp, 0); /* internal attr */
            put_u32(zw->fp, 0); /* external attr */
            put_u32(zw->fp, e->local_offset);
            fwrite(e->name, 1, nlen, zw->fp);
        }
        uint32_t cd_end = (uint32_t)ftell(zw->fp);
        uint32_t cd_size = cd_end - cd_offset;
        /* End of Central Directory */
        put_u32(zw->fp, 0x06054b50u);
        put_u16(zw->fp, 0);
        put_u16(zw->fp, 0);
        put_u16(zw->fp, (uint16_t)zw->count);
        put_u16(zw->fp, (uint16_t)zw->count);
        put_u32(zw->fp, cd_size);
        put_u32(zw->fp, cd_offset);
        put_u16(zw->fp, 0);
        fclose(zw->fp);
        zw->fp = NULL;
    }
    for (int i = 0; i < zw->count; ++i) free(zw->entries[i].name);
    free(zw->entries);
    zw->entries = NULL;
    zw->count = 0;
    zw->cap = 0;
}

/* =========================================================================
 * ZIP Reader
 * ========================================================================= */
typedef struct {
    FILE* fp;
    NpZipEntry* entries;
    int count;
    int closed;
} NpZipReader;

void np_zip_reader_close(void* h);

void* np_zip_reader_open(const char* path) {
    if (!path || !*path) np_throw("ZipError: empty zip path");
    FILE* fp = fopen(path, "rb");
    if (!fp) np_throw("ZipError: failed to open zip file");

    fseek(fp, 0, SEEK_END);
    long file_sz = ftell(fp);
    if (file_sz < 22) { fclose(fp); np_throw("ZipError: invalid or truncated zip file"); }

    long search_len = (file_sz < 65557) ? file_sz : 65557;
    long search_start = file_sz - search_len;
    fseek(fp, search_start, SEEK_SET);
    uint8_t* tail = (uint8_t*)malloc((size_t)search_len);
    if (!tail || fread(tail, 1, (size_t)search_len, fp) != (size_t)search_len) {
        free(tail); fclose(fp); np_throw("ZipError: failed to read zip tail");
    }

    long eocd_rel = -1;
    for (long i = search_len - 22; i >= 0; --i) {
        if (get_u32(tail + i) == 0x06054b50u) {
            eocd_rel = i;
            break;
        }
    }
    if (eocd_rel < 0) { free(tail); fclose(fp); np_throw("ZipError: EOCD signature not found"); }

    uint16_t total_entries = get_u16(tail + eocd_rel + 10);
    uint32_t cd_size       = get_u32(tail + eocd_rel + 12);
    uint32_t cd_offset     = get_u32(tail + eocd_rel + 16);
    free(tail);

    uint8_t* cd = (uint8_t*)malloc(cd_size > 0 ? cd_size : 1);
    fseek(fp, (long)cd_offset, SEEK_SET);
    if (cd_size > 0 && fread(cd, 1, cd_size, fp) != cd_size) {
        free(cd); fclose(fp); np_throw("ZipError: failed to read central directory");
    }

    NpZipReader* zr = (NpZipReader*)np_alloc_finalizable((int64_t)sizeof(NpZipReader), np_zip_reader_close);
    zr->fp = fp;
    zr->entries = (NpZipEntry*)calloc(total_entries > 0 ? total_entries : 1, sizeof(NpZipEntry));
    size_t pos = 0;
    for (int i = 0; i < total_entries && pos + 46 <= cd_size; ++i) {
        if (get_u32(cd + pos) != 0x02014b50u) break;
        NpZipEntry* e = &zr->entries[zr->count++];
        e->method       = get_u16(cd + pos + 10);
        e->crc          = get_u32(cd + pos + 16);
        e->comp_size    = get_u32(cd + pos + 20);
        e->uncomp_size  = get_u32(cd + pos + 24);
        uint16_t nlen   = get_u16(cd + pos + 28);
        uint16_t elen   = get_u16(cd + pos + 30);
        uint16_t clen   = get_u16(cd + pos + 32);
        e->local_offset = get_u32(cd + pos + 42);
        e->name = (char*)malloc((size_t)nlen + 1);
        if (pos + 46 + nlen <= cd_size) memcpy(e->name, cd + pos + 46, nlen);
        e->name[nlen] = '\0';
        pos += 46 + (size_t)nlen + (size_t)elen + (size_t)clen;
    }
    free(cd);
    return zr;
}

int64_t np_zip_reader_count(void* h) {
    NpZipReader* zr = (NpZipReader*)h;
    return zr ? (int64_t)zr->count : 0;
}

char* np_zip_reader_name(void* h, int64_t idx) {
    NpZipReader* zr = (NpZipReader*)h;
    if (!zr || idx < 0 || idx >= zr->count) return zip_strdup_gc("");
    return zip_strdup_gc(zr->entries[idx].name);
}

int64_t np_zip_reader_find(void* h, const char* name) {
    NpZipReader* zr = (NpZipReader*)h;
    if (!zr || !name) return -1;
    char* norm = zip_strdup_c(name);
    for (char* p = norm; *p; ++p) if (*p == '\\') *p = '/';
    for (int i = 0; i < zr->count; ++i) {
        if (strcmp(zr->entries[i].name, norm) == 0) { free(norm); return (int64_t)i; }
    }
    free(norm);
    return -1;
}

int64_t np_zip_reader_uncomp_size(void* h, int64_t idx) {
    NpZipReader* zr = (NpZipReader*)h;
    if (!zr || idx < 0 || idx >= zr->count) return -1;
    return (int64_t)zr->entries[idx].uncomp_size;
}

int64_t np_zip_reader_comp_size(void* h, int64_t idx) {
    NpZipReader* zr = (NpZipReader*)h;
    if (!zr || idx < 0 || idx >= zr->count) return -1;
    return (int64_t)zr->entries[idx].comp_size;
}

int64_t np_zip_reader_method(void* h, int64_t idx) {
    NpZipReader* zr = (NpZipReader*)h;
    if (!zr || idx < 0 || idx >= zr->count) return -1;
    return (int64_t)zr->entries[idx].method;
}

int64_t np_zip_reader_entry_crc(void* h, int64_t idx) {
    NpZipReader* zr = (NpZipReader*)h;
    if (!zr || idx < 0 || idx >= zr->count) return 0;
    return (int64_t)zr->entries[idx].crc;
}

void np_zip_reader_read_into(void* h, int64_t idx, void* dst, int64_t dst_len) {
    NpZipReader* zr = (NpZipReader*)h;
    if (!zr || zr->closed || !zr->fp) np_throw("ZipError: reader is closed");
    if (idx < 0 || idx >= zr->count) np_throw("ZipError: entry index out of range");
    NpZipEntry* e = &zr->entries[idx];
    if (e->uncomp_size == 0) return;
    if (!dst || dst_len < (int64_t)e->uncomp_size) np_throw("ZipError: destination buffer too small");

    uint8_t lhdr[30];
    fseek(zr->fp, (long)e->local_offset, SEEK_SET);
    if (fread(lhdr, 1, 30, zr->fp) != 30 || get_u32(lhdr) != 0x04034b50u) {
        np_throw("ZipError: corrupt local file header");
    }
    uint16_t nlen = get_u16(lhdr + 26);
    uint16_t elen = get_u16(lhdr + 28);
    fseek(zr->fp, (long)nlen + (long)elen, SEEK_CUR);

    if (e->method == 0) {
        if (fread(dst, 1, e->uncomp_size, zr->fp) != e->uncomp_size) {
            np_throw("ZipError: truncated stored entry");
        }
    } else if (e->method == 8) {
        uint8_t* cbuf = (uint8_t*)malloc(e->comp_size > 0 ? e->comp_size : 1);
        if (e->comp_size > 0 && fread(cbuf, 1, e->comp_size, zr->fp) != e->comp_size) {
            free(cbuf);
            np_throw("ZipError: truncated deflated entry");
        }
        size_t got = 0;
        int ok = zip_inflate(cbuf, e->comp_size, (uint8_t*)dst, e->uncomp_size, &got);
        free(cbuf);
        if (!ok || got != e->uncomp_size) {
            np_throw("ZipError: DEFLATE decompression failed");
        }
    } else {
        np_throw("ZipError: unsupported compression method (only STORE=0 and DEFLATE=8 supported)");
    }

    uint32_t actual_crc = zip_crc32_calc((const uint8_t*)dst, e->uncomp_size);
    if (actual_crc != e->crc) {
        np_throw("ZipError: CRC-32 checksum mismatch");
    }
}

void np_zip_reader_close(void* h) {
    NpZipReader* zr = (NpZipReader*)h;
    if (!zr || zr->closed) return;
    np_gc_set_finalizer(zr, NULL);
    zr->closed = 1;
    if (zr->fp) { fclose(zr->fp); zr->fp = NULL; }
    for (int i = 0; i < zr->count; ++i) free(zr->entries[i].name);
    free(zr->entries);
    zr->entries = NULL;
    zr->count = 0;
}
