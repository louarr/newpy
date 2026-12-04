#include "newpy_rt_internal.h"

/* =========================================================================
 * Milestone 16: DateTime, Base64, SHA-256, HMAC-SHA256, UUIDv4
 * ========================================================================= */
#include <time.h>

static NpList* np_dt_tm_to_list(const struct tm* t) {
    NpList* lst = np_list_new(8);
    int wday = (t->tm_wday + 6) % 7; /* 0=Monday .. 6=Sunday */
    np_list_push(lst, (int64_t)(t->tm_year + 1900));
    np_list_push(lst, (int64_t)(t->tm_mon + 1));
    np_list_push(lst, (int64_t)t->tm_mday);
    np_list_push(lst, (int64_t)t->tm_hour);
    np_list_push(lst, (int64_t)t->tm_min);
    np_list_push(lst, (int64_t)t->tm_sec);
    np_list_push(lst, (int64_t)wday);
    np_list_push(lst, (int64_t)(t->tm_yday + 1));
    return lst;
}

static int np_dt_ts_to_tm(int64_t ts, int64_t is_utc, struct tm* out) {
    time_t tt = (time_t)ts;
#ifdef _WIN32
    errno_t rc = is_utc ? gmtime_s(out, &tt) : localtime_s(out, &tt);
    return rc == 0;
#else
    struct tm* r = is_utc ? gmtime_r(&tt, out) : localtime_r(&tt, out);
    return r != NULL;
#endif
}

NpList* np_dt_from_timestamp(int64_t ts, int64_t is_utc) {
    struct tm t;
    if (!np_dt_ts_to_tm(ts, is_utc, &t)) {
        np_throw("ValueError: timestamp out of range");
    }
    return np_dt_tm_to_list(&t);
}

NpList* np_dt_now_parts(int64_t is_utc) {
    time_t now = time(NULL);
    return np_dt_from_timestamp((int64_t)now, is_utc);
}

int64_t np_dt_to_timestamp(int64_t year, int64_t month, int64_t day,
                           int64_t hour, int64_t minute, int64_t second,
                           int64_t is_utc) {
    struct tm t;
    memset(&t, 0, sizeof(t));
    t.tm_year = (int)(year - 1900);
    t.tm_mon = (int)(month - 1);
    t.tm_mday = (int)day;
    t.tm_hour = (int)hour;
    t.tm_min = (int)minute;
    t.tm_sec = (int)second;
    t.tm_isdst = -1;
    time_t res;
    if (is_utc) {
#ifdef _WIN32
        res = _mkgmtime(&t);
#else
        res = timegm(&t);
#endif
    } else {
        res = mktime(&t);
    }
    return (int64_t)res;
}

char* np_dt_format(int64_t ts, int64_t is_utc, const char* fmt) {
    struct tm t;
    if (!np_dt_ts_to_tm(ts, is_utc, &t)) {
        np_throw("ValueError: timestamp out of range");
    }
    char buf[512];
    size_t n = strftime(buf, sizeof(buf), fmt ? fmt : "", &t);
    if (n == 0 && fmt && fmt[0] != '\0') {
        return np_strdup_gc("");
    }
    buf[n] = '\0';
    return np_strdup_gc(buf);
}

/* ---- Base64 (RFC 4648) ---- */
static const char np_b64_enc_tbl[65] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

char* np_b64_encode(NpBytes* b) {
    int64_t len = b ? b->len : 0;
    const uint8_t* src = b ? b->data : (const uint8_t*)"";
    int64_t out_len = ((len + 2) / 3) * 4;
    char* out = (char*)np_alloc(out_len + 1);
    int64_t i = 0, j = 0;
    while (i + 3 <= len) {
        uint32_t v = ((uint32_t)src[i] << 16) | ((uint32_t)src[i + 1] << 8) | (uint32_t)src[i + 2];
        out[j++] = np_b64_enc_tbl[(v >> 18) & 63];
        out[j++] = np_b64_enc_tbl[(v >> 12) & 63];
        out[j++] = np_b64_enc_tbl[(v >> 6) & 63];
        out[j++] = np_b64_enc_tbl[v & 63];
        i += 3;
    }
    if (i < len) {
        uint32_t v = (uint32_t)src[i] << 16;
        if (i + 1 < len) v |= (uint32_t)src[i + 1] << 8;
        out[j++] = np_b64_enc_tbl[(v >> 18) & 63];
        out[j++] = np_b64_enc_tbl[(v >> 12) & 63];
        out[j++] = (i + 1 < len) ? np_b64_enc_tbl[(v >> 6) & 63] : '=';
        out[j++] = '=';
    }
    out[j] = '\0';
    return out;
}

static int np_b64_val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

NpBytes* np_b64_decode(const char* s) {
    if (!s) return np_bytes_new(0);
    size_t slen = strlen(s);
    /* Strip ASCII whitespace */
    uint8_t* clean = (uint8_t*)malloc(slen + 1);
    if (!clean) np_throw("MemoryError: out of memory");
    size_t clen = 0;
    for (size_t i = 0; i < slen; ++i) {
        unsigned char ch = (unsigned char)s[i];
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') continue;
        clean[clen++] = ch;
    }
    if (clen % 4 != 0) {
        free(clean);
        np_throw("ValueError: invalid base64 length");
    }
    if (clen == 0) {
        free(clean);
        return np_bytes_new(0);
    }
    size_t pad = 0;
    if (clean[clen - 1] == '=') pad++;
    if (clean[clen - 2] == '=') pad++;
    size_t out_len = (clen / 4) * 3 - pad;
    NpBytes* out = np_bytes_new((int64_t)out_len);
    size_t oi = 0;
    for (size_t i = 0; i < clen; i += 4) {
        int a = np_b64_val(clean[i]);
        int b = np_b64_val(clean[i + 1]);
        int c = (clean[i + 2] == '=') ? 0 : np_b64_val(clean[i + 2]);
        int d = (clean[i + 3] == '=') ? 0 : np_b64_val(clean[i + 3]);
        if (a < 0 || b < 0 || c < 0 || d < 0) {
            free(clean);
            np_throw("ValueError: invalid base64 character");
        }
        uint32_t v = ((uint32_t)a << 18) | ((uint32_t)b << 12) | ((uint32_t)c << 6) | (uint32_t)d;
        if (oi < out_len) out->data[oi++] = (uint8_t)((v >> 16) & 0xFF);
        if (oi < out_len) out->data[oi++] = (uint8_t)((v >> 8) & 0xFF);
        if (oi < out_len) out->data[oi++] = (uint8_t)(v & 0xFF);
    }
    free(clean);
    return out;
}

/* ---- SHA-256 (FIPS 180-4) & HMAC-SHA256 (RFC 2104) ---- */
typedef struct {
    uint32_t h[8];
    uint64_t bitlen;
    uint8_t buf[64];
    size_t buflen;
} NpSha256Ctx;

static const uint32_t np_sha256_k[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
};

static uint32_t np_rotr32(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }

static void np_sha256_compress(NpSha256Ctx* ctx, const uint8_t blk[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
        w[i] = ((uint32_t)blk[i * 4] << 24) | ((uint32_t)blk[i * 4 + 1] << 16) |
               ((uint32_t)blk[i * 4 + 2] << 8) | (uint32_t)blk[i * 4 + 3];
    }
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = np_rotr32(w[i - 15], 7) ^ np_rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = np_rotr32(w[i - 2], 17) ^ np_rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = ctx->h[0], b = ctx->h[1], c = ctx->h[2], d = ctx->h[3];
    uint32_t e = ctx->h[4], f = ctx->h[5], g = ctx->h[6], h = ctx->h[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t S1 = np_rotr32(e, 6) ^ np_rotr32(e, 11) ^ np_rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + np_sha256_k[i] + w[i];
        uint32_t S0 = np_rotr32(a, 2) ^ np_rotr32(a, 13) ^ np_rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    ctx->h[0] += a; ctx->h[1] += b; ctx->h[2] += c; ctx->h[3] += d;
    ctx->h[4] += e; ctx->h[5] += f; ctx->h[6] += g; ctx->h[7] += h;
}

static void np_sha256_init(NpSha256Ctx* ctx) {
    ctx->h[0] = 0x6a09e667u; ctx->h[1] = 0xbb67ae85u; ctx->h[2] = 0x3c6ef372u; ctx->h[3] = 0xa54ff53au;
    ctx->h[4] = 0x510e527fu; ctx->h[5] = 0x9b05688cu; ctx->h[6] = 0x1f83d9abu; ctx->h[7] = 0x5be0cd19u;
    ctx->bitlen = 0;
    ctx->buflen = 0;
}

static void np_sha256_update(NpSha256Ctx* ctx, const uint8_t* data, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        ctx->buf[ctx->buflen++] = data[i];
        if (ctx->buflen == 64) {
            np_sha256_compress(ctx, ctx->buf);
            ctx->bitlen += 512;
            ctx->buflen = 0;
        }
    }
}

static void np_sha256_final(NpSha256Ctx* ctx, uint8_t out[32]) {
    ctx->bitlen += (uint64_t)ctx->buflen * 8;
    ctx->buf[ctx->buflen++] = 0x80;
    if (ctx->buflen > 56) {
        while (ctx->buflen < 64) ctx->buf[ctx->buflen++] = 0;
        np_sha256_compress(ctx, ctx->buf);
        ctx->buflen = 0;
    }
    while (ctx->buflen < 56) ctx->buf[ctx->buflen++] = 0;
    for (int i = 7; i >= 0; --i) {
        ctx->buf[56 + (7 - i)] = (uint8_t)((ctx->bitlen >> (i * 8)) & 0xFF);
    }
    np_sha256_compress(ctx, ctx->buf);
    for (int i = 0; i < 8; ++i) {
        out[i * 4 + 0] = (uint8_t)((ctx->h[i] >> 24) & 0xFF);
        out[i * 4 + 1] = (uint8_t)((ctx->h[i] >> 16) & 0xFF);
        out[i * 4 + 2] = (uint8_t)((ctx->h[i] >> 8) & 0xFF);
        out[i * 4 + 3] = (uint8_t)(ctx->h[i] & 0xFF);
    }
}

NpBytes* np_sha256(NpBytes* data) {
    NpSha256Ctx ctx;
    np_sha256_init(&ctx);
    if (data && data->len > 0) {
        np_sha256_update(&ctx, data->data, (size_t)data->len);
    }
    NpBytes* out = np_bytes_new(32);
    np_sha256_final(&ctx, out->data);
    return out;
}

NpBytes* np_hmac_sha256(NpBytes* key, NpBytes* msg) {
    uint8_t kblk[64];
    memset(kblk, 0, sizeof(kblk));
    size_t klen = key ? (size_t)key->len : 0;
    if (klen > 64) {
        NpSha256Ctx kctx;
        np_sha256_init(&kctx);
        np_sha256_update(&kctx, key->data, klen);
        np_sha256_final(&kctx, kblk);
    } else if (klen > 0) {
        memcpy(kblk, key->data, klen);
    }
    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; ++i) {
        ipad[i] = (uint8_t)(kblk[i] ^ 0x36);
        opad[i] = (uint8_t)(kblk[i] ^ 0x5c);
    }
    uint8_t inner[32];
    NpSha256Ctx ictx;
    np_sha256_init(&ictx);
    np_sha256_update(&ictx, ipad, 64);
    if (msg && msg->len > 0) {
        np_sha256_update(&ictx, msg->data, (size_t)msg->len);
    }
    np_sha256_final(&ictx, inner);

    NpBytes* out = np_bytes_new(32);
    NpSha256Ctx octx;
    np_sha256_init(&octx);
    np_sha256_update(&octx, opad, 64);
    np_sha256_update(&octx, inner, 32);
    np_sha256_final(&octx, out->data);
    return out;
}

/* ---- UUIDv4 ---- */
static void np_os_random_bytes(uint8_t* dst, size_t n) {
#ifdef _WIN32
    typedef BOOLEAN (WINAPI *RtlGenRandomFn)(PVOID, ULONG);
    static RtlGenRandomFn fn = NULL;
    static int tried = 0;
    if (!tried) {
        tried = 1;
        HMODULE adv = LoadLibraryA("advapi32.dll");
        if (adv) fn = (RtlGenRandomFn)GetProcAddress(adv, "SystemFunction036");
    }
    if (fn && fn(dst, (ULONG)n)) return;
#else
    FILE* f = fopen("/dev/urandom", "rb");
    if (f) {
        size_t got = fread(dst, 1, n, f);
        fclose(f);
        if (got == n) return;
    }
#endif
    uint64_t st = (uint64_t)time(NULL) ^ ((uint64_t)(uintptr_t)dst << 13) ^ 0x9e3779b97f4a7c15ULL;
    for (size_t i = 0; i < n; ++i) {
        st ^= st >> 12; st ^= st << 25; st ^= st >> 27;
        dst[i] = (uint8_t)((st * 2685821657736338717ULL) >> 56);
    }
}

char* np_uuid4(void) {
    uint8_t b[16];
    np_os_random_bytes(b, 16);
    b[6] = (uint8_t)((b[6] & 0x0F) | 0x40); /* version 4 */
    b[8] = (uint8_t)((b[8] & 0x3F) | 0x80); /* variant RFC 4122 */
    char buf[37];
    snprintf(buf, sizeof(buf),
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
             b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
    return np_strdup_gc(buf);
}

int64_t np_dt_now_ts(void) {
    return (int64_t)time(NULL);
}

char* np_dt_parts_str(int64_t ts, int64_t is_utc) {
    struct tm t;
    if (!np_dt_ts_to_tm(ts, is_utc, &t)) {
        np_throw("ValueError: timestamp out of range");
    }
    int wday = (t.tm_wday + 6) % 7;
    char buf[128];
    snprintf(buf, sizeof(buf), "%d %d %d %d %d %d %d %d",
             t.tm_year + 1900, t.tm_mon + 1, t.tm_mday,
             t.tm_hour, t.tm_min, t.tm_sec, wday, t.tm_yday + 1);
    return np_strdup_gc(buf);
}

char* np_b64_encode_hex(const char* hex) {
    NpBytes* b = np_bytes_from_hex(hex);
    return np_b64_encode(b);
}

char* np_b64_decode_hex(const char* b64) {
    NpBytes* b = np_b64_decode(b64);
    return np_bytes_to_hex(b);
}

char* np_sha256_hex_in(const char* hex) {
    NpBytes* b = np_bytes_from_hex(hex);
    NpBytes* d = np_sha256(b);
    return np_bytes_to_hex(d);
}

char* np_hmac_sha256_hex_in(const char* key_hex, const char* msg_hex) {
    NpBytes* k = np_bytes_from_hex(key_hex);
    NpBytes* m = np_bytes_from_hex(msg_hex);
    NpBytes* d = np_hmac_sha256(k, m);
    return np_bytes_to_hex(d);
}

