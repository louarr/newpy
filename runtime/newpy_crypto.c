#include "newpy_rt_internal.h"

/* =========================================================================
 * Milestone 16: DateTime, Base64, SHA-256, HMAC-SHA256, UUIDv4
 * ========================================================================= */
#include <time.h>

static int np_dt_is_leap(int64_t y) {
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

static int np_dt_days_in_month_c(int64_t y, int64_t m) {
    static const int dim[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 0;
    if (m == 2 && np_dt_is_leap(y)) return 29;
    return dim[m - 1];
}

static int64_t np_dt_floor_div(int64_t a, int64_t b) {
    int64_t q = a / b;
    int64_t r = a % b;
    if (r != 0 && ((r < 0) != (b < 0))) q--;
    return q;
}

static int64_t np_dt_days_from_civil(int64_t y, int64_t m, int64_t d) {
    y -= (m <= 2) ? 1 : 0;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static void np_dt_civil_from_days(int64_t z, int64_t* y_out, int64_t* m_out, int64_t* d_out) {
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = yoe + era * 400;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    int64_t d = doy - (153 * mp + 2) / 5 + 1;
    int64_t m = mp + (mp < 10 ? 3 : -9);
    y += (m <= 2) ? 1 : 0;
    *y_out = y;
    *m_out = m;
    *d_out = d;
}

static int64_t np_dt_weekday_from_days(int64_t z) {
    /* 1970-01-01 (z=0) was Thursday -> 3 in 0=Monday..6=Sunday */
    int64_t w = (z + 3) % 7;
    if (w < 0) w += 7;
    return w;
}

static int64_t np_dt_yearday_c(int64_t y, int64_t m, int64_t d) {
    static const int cum[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    int64_t yd = cum[m - 1] + d;
    if (m > 2 && np_dt_is_leap(y)) yd++;
    return yd;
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

int64_t np_dt_local_offset_sec(int64_t utc_ts) {
    struct tm loc_tm;
    if (!np_dt_ts_to_tm(utc_ts, 0, &loc_tm)) {
        time_t now_t = time(NULL);
        if (!np_dt_ts_to_tm((int64_t)now_t, 0, &loc_tm)) return 0;
        int64_t loc_as_utc = np_dt_days_from_civil(
            (int64_t)loc_tm.tm_year + 1900, (int64_t)loc_tm.tm_mon + 1, (int64_t)loc_tm.tm_mday) * 86400LL +
            (int64_t)loc_tm.tm_hour * 3600LL + (int64_t)loc_tm.tm_min * 60LL + (int64_t)loc_tm.tm_sec;
        return loc_as_utc - (int64_t)now_t;
    }
    int64_t loc_as_utc = np_dt_days_from_civil(
        (int64_t)loc_tm.tm_year + 1900, (int64_t)loc_tm.tm_mon + 1, (int64_t)loc_tm.tm_mday) * 86400LL +
        (int64_t)loc_tm.tm_hour * 3600LL + (int64_t)loc_tm.tm_min * 60LL + (int64_t)loc_tm.tm_sec;
    return loc_as_utc - utc_ts;
}

static void np_dt_decompose(int64_t ts, int64_t is_utc, int64_t offset_sec,
                            int64_t* y, int64_t* m, int64_t* d,
                            int64_t* H, int64_t* M, int64_t* S,
                            int64_t* wday, int64_t* yday) {
    if (!is_utc) {
        struct tm t;
        if (np_dt_ts_to_tm(ts, 0, &t)) {
            *y = (int64_t)t.tm_year + 1900;
            *m = (int64_t)t.tm_mon + 1;
            *d = (int64_t)t.tm_mday;
            *H = (int64_t)t.tm_hour;
            *M = (int64_t)t.tm_min;
            *S = (int64_t)t.tm_sec;
            *wday = (t.tm_wday + 6) % 7;
            *yday = (int64_t)t.tm_yday + 1;
            return;
        }
        offset_sec = np_dt_local_offset_sec(ts);
    }
    int64_t adj = ts + offset_sec;
    int64_t days = np_dt_floor_div(adj, 86400LL);
    int64_t rem = adj - days * 86400LL;
    *H = rem / 3600LL;
    rem %= 3600LL;
    *M = rem / 60LL;
    *S = rem % 60LL;
    np_dt_civil_from_days(days, y, m, d);
    *wday = np_dt_weekday_from_days(days);
    *yday = np_dt_yearday_c(*y, *m, *d);
}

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

NpList* np_dt_from_timestamp(int64_t ts, int64_t is_utc) {
    int64_t y, m, d, H, M, S, wday, yday;
    np_dt_decompose(ts, is_utc, 0, &y, &m, &d, &H, &M, &S, &wday, &yday);
    NpList* lst = np_list_new(8);
    np_list_push(lst, y);
    np_list_push(lst, m);
    np_list_push(lst, d);
    np_list_push(lst, H);
    np_list_push(lst, M);
    np_list_push(lst, S);
    np_list_push(lst, wday);
    np_list_push(lst, yday);
    return lst;
}

NpList* np_dt_now_parts(int64_t is_utc) {
    time_t now = time(NULL);
    return np_dt_from_timestamp((int64_t)now, is_utc);
}

int64_t np_dt_to_timestamp(int64_t year, int64_t month, int64_t day,
                           int64_t hour, int64_t minute, int64_t second,
                           int64_t is_utc) {
    if (year < 1 || year > 9999) np_throwf("ValueError: year %lld out of range 1..9999", (long long)year);
    if (month < 1 || month > 12) np_throwf("ValueError: month %lld out of range 1..12", (long long)month);
    int dim = np_dt_days_in_month_c(year, month);
    if (day < 1 || day > dim) np_throwf("ValueError: day %lld out of range 1..%d for %lld-%02lld", (long long)day, dim, (long long)year, (long long)month);
    if (hour < 0 || hour > 23) np_throwf("ValueError: hour %lld out of range 0..23", (long long)hour);
    if (minute < 0 || minute > 59) np_throwf("ValueError: minute %lld out of range 0..59", (long long)minute);
    if (second < 0 || second > 59) np_throwf("ValueError: second %lld out of range 0..59", (long long)second);

    int64_t utc_ts = np_dt_days_from_civil(year, month, day) * 86400LL + hour * 3600LL + minute * 60LL + second;
    if (is_utc) {
        return utc_ts;
    }
    if (year >= 1970 && year <= 3000) {
        struct tm t;
        memset(&t, 0, sizeof(t));
        t.tm_year = (int)(year - 1900);
        t.tm_mon = (int)(month - 1);
        t.tm_mday = (int)day;
        t.tm_hour = (int)hour;
        t.tm_min = (int)minute;
        t.tm_sec = (int)second;
        t.tm_isdst = -1;
        time_t res = mktime(&t);
        if (res != (time_t)-1) return (int64_t)res;
    }
    return utc_ts - np_dt_local_offset_sec(utc_ts);
}

char* np_dt_format_ex(int64_t utc_ts, int64_t ms, int64_t offset_sec, int64_t use_local, const char* fmt) {
    static const char* wday_short[7] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    static const char* wday_long[7]  = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"};
    static const char* mon_short[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    static const char* mon_long[12]  = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};

    if (!fmt) fmt = "";
    int64_t y, m, d, H, M, S, wday, yday;
    np_dt_decompose(utc_ts, use_local ? 0 : 1, offset_sec, &y, &m, &d, &H, &M, &S, &wday, &yday);
    int64_t eff_off = use_local ? np_dt_local_offset_sec(utc_ts) : offset_sec;
    int64_t ms_clamped = (ms < 0) ? 0 : (ms > 999 ? 999 : ms);

    char out[2048];
    size_t pos = 0;
    size_t cap = sizeof(out);
    for (const char* p = fmt; *p != '\0' && pos + 1 < cap; ++p) {
        if (*p != '%') {
            out[pos++] = *p;
            continue;
        }
        p++;
        if (*p == '\0') {
            out[pos++] = '%';
            break;
        }
        char tmp[64];
        tmp[0] = '\0';
        int handled = 1;
        switch (*p) {
            case '%': snprintf(tmp, sizeof(tmp), "%%"); break;
            case 'Y': snprintf(tmp, sizeof(tmp), "%04lld", (long long)y); break;
            case 'y': snprintf(tmp, sizeof(tmp), "%02lld", (long long)((y % 100 + 100) % 100)); break;
            case 'm': snprintf(tmp, sizeof(tmp), "%02lld", (long long)m); break;
            case 'd': snprintf(tmp, sizeof(tmp), "%02lld", (long long)d); break;
            case 'e': snprintf(tmp, sizeof(tmp), "%2lld", (long long)d); break;
            case 'H': snprintf(tmp, sizeof(tmp), "%02lld", (long long)H); break;
            case 'I': { int64_t h12 = H % 12; if (h12 == 0) h12 = 12; snprintf(tmp, sizeof(tmp), "%02lld", (long long)h12); break; }
            case 'M': snprintf(tmp, sizeof(tmp), "%02lld", (long long)M); break;
            case 'S': snprintf(tmp, sizeof(tmp), "%02lld", (long long)S); break;
            case 'L': snprintf(tmp, sizeof(tmp), "%03lld", (long long)ms_clamped); break;
            case 'f': snprintf(tmp, sizeof(tmp), "%06lld", (long long)(ms_clamped * 1000)); break;
            case 'p': snprintf(tmp, sizeof(tmp), "%s", H < 12 ? "AM" : "PM"); break;
            case 'a': snprintf(tmp, sizeof(tmp), "%s", wday_short[wday]); break;
            case 'A': snprintf(tmp, sizeof(tmp), "%s", wday_long[wday]); break;
            case 'b': snprintf(tmp, sizeof(tmp), "%s", mon_short[m - 1]); break;
            case 'B': snprintf(tmp, sizeof(tmp), "%s", mon_long[m - 1]); break;
            case 'j': snprintf(tmp, sizeof(tmp), "%03lld", (long long)yday); break;
            case 'w': snprintf(tmp, sizeof(tmp), "%lld", (long long)((wday + 1) % 7)); break;
            case 'u': snprintf(tmp, sizeof(tmp), "%lld", (long long)(wday + 1)); break;
            case 's': snprintf(tmp, sizeof(tmp), "%lld", (long long)utc_ts); break;
            case 'F': snprintf(tmp, sizeof(tmp), "%04lld-%02lld-%02lld", (long long)y, (long long)m, (long long)d); break;
            case 'T': snprintf(tmp, sizeof(tmp), "%02lld:%02lld:%02lld", (long long)H, (long long)M, (long long)S); break;
            case 'z': {
                int64_t a = eff_off < 0 ? -eff_off : eff_off;
                int64_t oh = a / 3600;
                int64_t om = (a % 3600) / 60;
                snprintf(tmp, sizeof(tmp), "%c%02lld%02lld", eff_off < 0 ? '-' : '+', (long long)oh, (long long)om);
                break;
            }
            case ':':
                if (p[1] == 'z') {
                    p++;
                    int64_t a = eff_off < 0 ? -eff_off : eff_off;
                    int64_t oh = a / 3600;
                    int64_t om = (a % 3600) / 60;
                    snprintf(tmp, sizeof(tmp), "%c%02lld:%02lld", eff_off < 0 ? '-' : '+', (long long)oh, (long long)om);
                } else {
                    handled = 0;
                }
                break;
            case 'Z':
                if (use_local) {
                    int64_t a = eff_off < 0 ? -eff_off : eff_off;
                    snprintf(tmp, sizeof(tmp), "LOCAL%c%02lld:%02lld", eff_off < 0 ? '-' : '+', (long long)(a / 3600), (long long)((a % 3600) / 60));
                } else if (eff_off == 0) {
                    snprintf(tmp, sizeof(tmp), "UTC");
                } else {
                    int64_t a = eff_off < 0 ? -eff_off : eff_off;
                    snprintf(tmp, sizeof(tmp), "UTC%c%02lld:%02lld", eff_off < 0 ? '-' : '+', (long long)(a / 3600), (long long)((a % 3600) / 60));
                }
                break;
            default:
                handled = 0;
                break;
        }
        if (handled) {
            size_t tlen = strlen(tmp);
            size_t take = (pos + tlen < cap) ? tlen : (cap - 1 - pos);
            if (take > 0) memcpy(out + pos, tmp, take);
            pos += take;
        } else {
            if (pos + 2 < cap) {
                out[pos++] = '%';
                out[pos++] = *p;
            }
        }
    }
    out[pos] = '\0';
    return np_strdup_gc(out);
}

char* np_dt_format(int64_t ts, int64_t is_utc, const char* fmt) {
    return np_dt_format_ex(ts, 0, 0, is_utc ? 0 : 1, fmt);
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
        int is_last = (i + 4 == clen);
        if (clean[i] == '=' || clean[i + 1] == '=' ||
            (!is_last && (clean[i + 2] == '=' || clean[i + 3] == '=')) ||
            (clean[i + 2] == '=' && clean[i + 3] != '=')) {
            free(clean);
            np_throw("ValueError: invalid base64 padding");
        }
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

/* ---- UUIDv4 & OS CSPRNG ---- */
static int np_os_random_bytes_strict(uint8_t* dst, size_t n) {
    if (n == 0) return 1;
#ifdef _WIN32
    typedef BOOLEAN (WINAPI *RtlGenRandomFn)(PVOID, ULONG);
    static RtlGenRandomFn fn = NULL;
    static int tried = 0;
    if (!tried) {
        tried = 1;
        HMODULE adv = LoadLibraryA("advapi32.dll");
        if (adv) fn = (RtlGenRandomFn)GetProcAddress(adv, "SystemFunction036");
    }
    if (fn && fn(dst, (ULONG)n)) return 1;
    return 0;
#else
    FILE* f = fopen("/dev/urandom", "rb");
    if (!f) return 0;
    size_t off = 0;
    while (off < n) {
        size_t got = fread(dst + off, 1, n - off, f);
        if (got == 0) {
            fclose(f);
            return 0;
        }
        off += got;
    }
    fclose(f);
    return 1;
#endif
}

void np_crypto_random_fill(void* dst, int64_t nbytes) {
    if (nbytes < 0) np_throwf("ValueError: random_bytes size cannot be negative (%lld)", (long long)nbytes);
    if (nbytes == 0) return;
    if (!dst) np_throw("RuntimeError: null buffer in random_bytes");
    if (!np_os_random_bytes_strict((uint8_t*)dst, (size_t)nbytes)) {
        np_throw("CryptoError: OS CSPRNG unavailable");
    }
}

char* np_uuid4(void) {
    uint8_t b[16];
    if (!np_os_random_bytes_strict(b, 16)) {
        np_throw("CryptoError: OS CSPRNG unavailable for uuid4");
    }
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

int64_t np_dt_now_ms(void) {
    return np_time_now_ms();
}

char* np_dt_parts_str(int64_t ts, int64_t is_utc) {
    int64_t y, m, d, H, M, S, wday, yday;
    np_dt_decompose(ts, is_utc, 0, &y, &m, &d, &H, &M, &S, &wday, &yday);
    char buf[128];
    snprintf(buf, sizeof(buf), "%lld %lld %lld %lld %lld %lld %lld %lld",
             (long long)y, (long long)m, (long long)d,
             (long long)H, (long long)M, (long long)S,
             (long long)wday, (long long)yday);
    return np_strdup_gc(buf);
}

char* np_dt_parts_offset_str(int64_t utc_ts, int64_t offset_sec) {
    int64_t y, m, d, H, M, S, wday, yday;
    np_dt_decompose(utc_ts, 1, offset_sec, &y, &m, &d, &H, &M, &S, &wday, &yday);
    char buf[128];
    snprintf(buf, sizeof(buf), "%lld %lld %lld %lld %lld %lld %lld %lld",
             (long long)y, (long long)m, (long long)d,
             (long long)H, (long long)M, (long long)S,
             (long long)wday, (long long)yday);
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

/* ---- Direct raw-pointer crypto & hashing APIs ---- */

static char* np_crypto_hex_from_raw(const uint8_t* raw, size_t n) {
    static const char hex_tbl[] = "0123456789abcdef";
    char* out = (char*)np_alloc((int64_t)(n * 2 + 1));
    for (size_t i = 0; i < n; ++i) {
        out[i * 2]     = hex_tbl[(raw[i] >> 4) & 0x0F];
        out[i * 2 + 1] = hex_tbl[raw[i] & 0x0F];
    }
    out[n * 2] = '\0';
    return out;
}

static FILE* np_crypto_fopen_rb(const char* path) {
    if (!path || !path[0]) return NULL;
#ifdef _WIN32
    int needed = MultiByteToWideChar(CP_UTF8, 0, path, -1, NULL, 0);
    if (needed <= 0) return NULL;
    wchar_t* wp = (wchar_t*)malloc((size_t)needed * sizeof(wchar_t));
    if (!wp) return NULL;
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wp, needed) <= 0) {
        free(wp);
        return NULL;
    }
    FILE* f = _wfopen(wp, L"rb");
    free(wp);
    return f;
#else
    return fopen(path, "rb");
#endif
}

char* np_b64_encode_raw(const void* data, int64_t len) {
    NpBytes tmp;
    tmp.data = (uint8_t*)(data ? data : (const void*)"");
    tmp.len = (len > 0) ? len : 0;
    tmp.cap = tmp.len;
    return np_b64_encode(&tmp);
}

typedef struct NpCryptoBuf {
    uint8_t* data;
    int64_t len;
} NpCryptoBuf;

static void np_crypto_buf_finalize(void* mem) {
    NpCryptoBuf* cb = (NpCryptoBuf*)mem;
    if (cb && cb->data) {
        free(cb->data);
        cb->data = NULL;
        cb->len = 0;
    }
}

void* np_b64_decode_raw_open(const char* s) {
    NpBytes* b = np_b64_decode(s);
    NpCryptoBuf* cb = (NpCryptoBuf*)np_alloc_finalizable((int64_t)sizeof(NpCryptoBuf), np_crypto_buf_finalize);
    cb->len = b ? b->len : 0;
    cb->data = NULL;
    if (cb->len > 0) {
        cb->data = (uint8_t*)malloc((size_t)cb->len);
        if (!cb->data) np_throw("MemoryError: out of memory in base64_decode");
        memcpy(cb->data, b->data, (size_t)cb->len);
    }
    return cb;
}

int64_t np_b64_decode_raw_len(void* h) {
    NpCryptoBuf* cb = (NpCryptoBuf*)h;
    return cb ? cb->len : 0;
}

void np_b64_decode_raw_copy(void* h, void* dst) {
    NpCryptoBuf* cb = (NpCryptoBuf*)h;
    if (cb && cb->data && cb->len > 0 && dst) {
        memcpy(dst, cb->data, (size_t)cb->len);
    }
}

void np_b64_decode_raw_close(void* h) {
    if (!h) return;
    np_crypto_buf_finalize(h);
    np_gc_set_finalizer(h, NULL);
}

char* np_sha256_raw_hex(const void* data, int64_t len) {
    NpSha256Ctx ctx;
    np_sha256_init(&ctx);
    if (data && len > 0) np_sha256_update(&ctx, (const uint8_t*)data, (size_t)len);
    uint8_t out[32];
    np_sha256_final(&ctx, out);
    return np_crypto_hex_from_raw(out, 32);
}

char* np_sha256_file_hex(const char* path) {
    FILE* f = np_crypto_fopen_rb(path);
    if (!f) np_throwf("IOError: cannot open file '%s' for sha256", path ? path : "");
    NpSha256Ctx ctx;
    np_sha256_init(&ctx);
    uint8_t buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        np_sha256_update(&ctx, buf, n);
    }
    fclose(f);
    uint8_t out[32];
    np_sha256_final(&ctx, out);
    return np_crypto_hex_from_raw(out, 32);
}

static void np_hmac_sha256_raw_bytes(const uint8_t* key, size_t klen, const uint8_t* msg, size_t mlen, uint8_t out[32]) {
    uint8_t kblk[64];
    memset(kblk, 0, sizeof(kblk));
    if (klen > 64) {
        NpSha256Ctx kctx;
        np_sha256_init(&kctx);
        if (key) np_sha256_update(&kctx, key, klen);
        np_sha256_final(&kctx, kblk);
    } else if (klen > 0 && key) {
        memcpy(kblk, key, klen);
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
    if (msg && mlen > 0) np_sha256_update(&ictx, msg, mlen);
    np_sha256_final(&ictx, inner);

    NpSha256Ctx octx;
    np_sha256_init(&octx);
    np_sha256_update(&octx, opad, 64);
    np_sha256_update(&octx, inner, 32);
    np_sha256_final(&octx, out);
}

char* np_hmac_sha256_raw_hex(const void* key, int64_t klen, const void* msg, int64_t mlen) {
    uint8_t out[32];
    np_hmac_sha256_raw_bytes((const uint8_t*)key, klen > 0 ? (size_t)klen : 0,
                             (const uint8_t*)msg, mlen > 0 ? (size_t)mlen : 0, out);
    return np_crypto_hex_from_raw(out, 32);
}

/* ---- SHA-512 (FIPS 180-4) & HMAC-SHA512 ---- */
typedef struct {
    uint64_t h[8];
    uint64_t lo, hi;
    uint8_t buf[128];
    size_t buflen;
} NpSha512Ctx;

static const uint64_t np_sha512_k[80] = {
    0x428a2f98d728ae22ULL,0x7137449123ef65cdULL,0xb5c0fbcfec4d3b2fULL,0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL,0x59f111f1b605d019ULL,0x923f82a4af194f9bULL,0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL,0x12835b0145706fbeULL,0x243185be4ee4b28cULL,0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL,0x80deb1fe3b1696b1ULL,0x9bdc06a725c71235ULL,0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL,0xefbe4786384f25e3ULL,0x0fc19dc68b8cd5b5ULL,0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL,0x4a7484aa6ea6e483ULL,0x5cb0a9dcbd41fbd4ULL,0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL,0xa831c66d2db43210ULL,0xb00327c898fb213fULL,0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL,0xd5a79147930aa725ULL,0x06ca6351e003826fULL,0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL,0x2e1b21385c26c926ULL,0x4d2c6dfc5ac42aedULL,0x53380d139d95b3dfULL,
    0x650a73548baf63deULL,0x766a0abb3c77b2a8ULL,0x81c2c92e47edaee6ULL,0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL,0xa81a664bbc423001ULL,0xc24b8b70d0f89791ULL,0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL,0xd69906245565a910ULL,0xf40e35855771202aULL,0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL,0x1e376c085141ab53ULL,0x2748774cdf8eeb99ULL,0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL,0x4ed8aa4ae3418acbULL,0x5b9cca4f7763e373ULL,0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL,0x78a5636f43172f60ULL,0x84c87814a1f0ab72ULL,0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL,0xa4506cebde82bde9ULL,0xbef9a3f7b2c67915ULL,0xc67178f2e372532bULL,
    0xca273eceea26619cULL,0xd186b8c721c0c207ULL,0xeada7dd6cde0eb1eULL,0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL,0x0a637dc5a2c898a6ULL,0x113f9804bef90daeULL,0x1b710b35131c471bULL,
    0x28db77f523047d84ULL,0x32caab7b40c72493ULL,0x3c9ebe0a15c9bebcULL,0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL,0x597f299cfc657e2aULL,0x5fcb6fab3ad6faecULL,0x6c44198c4a475817ULL
};

static uint64_t np_rotr64(uint64_t x, uint64_t n) { return (x >> n) | (x << (64 - n)); }

static void np_sha512_compress(NpSha512Ctx* ctx, const uint8_t blk[128]) {
    uint64_t w[80];
    for (int i = 0; i < 16; ++i) {
        w[i] = ((uint64_t)blk[i * 8 + 0] << 56) | ((uint64_t)blk[i * 8 + 1] << 48) |
               ((uint64_t)blk[i * 8 + 2] << 40) | ((uint64_t)blk[i * 8 + 3] << 32) |
               ((uint64_t)blk[i * 8 + 4] << 24) | ((uint64_t)blk[i * 8 + 5] << 16) |
               ((uint64_t)blk[i * 8 + 6] << 8)  |  (uint64_t)blk[i * 8 + 7];
    }
    for (int i = 16; i < 80; ++i) {
        uint64_t s0 = np_rotr64(w[i - 15], 1) ^ np_rotr64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        uint64_t s1 = np_rotr64(w[i - 2], 19) ^ np_rotr64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint64_t a = ctx->h[0], b = ctx->h[1], c = ctx->h[2], d = ctx->h[3];
    uint64_t e = ctx->h[4], f = ctx->h[5], g = ctx->h[6], h = ctx->h[7];
    for (int i = 0; i < 80; ++i) {
        uint64_t S1 = np_rotr64(e, 14) ^ np_rotr64(e, 18) ^ np_rotr64(e, 41);
        uint64_t ch = (e & f) ^ ((~e) & g);
        uint64_t t1 = h + S1 + ch + np_sha512_k[i] + w[i];
        uint64_t S0 = np_rotr64(a, 28) ^ np_rotr64(a, 34) ^ np_rotr64(a, 39);
        uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint64_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    ctx->h[0] += a; ctx->h[1] += b; ctx->h[2] += c; ctx->h[3] += d;
    ctx->h[4] += e; ctx->h[5] += f; ctx->h[6] += g; ctx->h[7] += h;
}

static void np_sha512_init(NpSha512Ctx* ctx) {
    ctx->h[0] = 0x6a09e667f3bcc908ULL; ctx->h[1] = 0xbb67ae8584caa73bULL;
    ctx->h[2] = 0x3c6ef372fe94f82bULL; ctx->h[3] = 0xa54ff53a5f1d36f1ULL;
    ctx->h[4] = 0x510e527fade682d1ULL; ctx->h[5] = 0x9b05688c2b3e6c1fULL;
    ctx->h[6] = 0x1f83d9abfb41bd6bULL; ctx->h[7] = 0x5be0cd19137e2179ULL;
    ctx->lo = 0; ctx->hi = 0; ctx->buflen = 0;
}

static void np_sha512_update(NpSha512Ctx* ctx, const uint8_t* data, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        ctx->buf[ctx->buflen++] = data[i];
        if (ctx->buflen == 128) {
            np_sha512_compress(ctx, ctx->buf);
            uint64_t prev = ctx->lo;
            ctx->lo += 1024;
            if (ctx->lo < prev) ctx->hi++;
            ctx->buflen = 0;
        }
    }
}

static void np_sha512_final(NpSha512Ctx* ctx, uint8_t out[64]) {
    uint64_t add = (uint64_t)ctx->buflen * 8;
    uint64_t prev = ctx->lo;
    ctx->lo += add;
    if (ctx->lo < prev) ctx->hi++;
    ctx->buf[ctx->buflen++] = 0x80;
    if (ctx->buflen > 112) {
        while (ctx->buflen < 128) ctx->buf[ctx->buflen++] = 0;
        np_sha512_compress(ctx, ctx->buf);
        ctx->buflen = 0;
    }
    while (ctx->buflen < 112) ctx->buf[ctx->buflen++] = 0;
    for (int i = 7; i >= 0; --i) ctx->buf[112 + (7 - i)] = (uint8_t)((ctx->hi >> (i * 8)) & 0xFF);
    for (int i = 7; i >= 0; --i) ctx->buf[120 + (7 - i)] = (uint8_t)((ctx->lo >> (i * 8)) & 0xFF);
    np_sha512_compress(ctx, ctx->buf);
    for (int i = 0; i < 8; ++i) {
        for (int j = 0; j < 8; ++j) {
            out[i * 8 + j] = (uint8_t)((ctx->h[i] >> ((7 - j) * 8)) & 0xFF);
        }
    }
}

char* np_sha512_raw_hex(const void* data, int64_t len) {
    NpSha512Ctx ctx;
    np_sha512_init(&ctx);
    if (data && len > 0) np_sha512_update(&ctx, (const uint8_t*)data, (size_t)len);
    uint8_t out[64];
    np_sha512_final(&ctx, out);
    return np_crypto_hex_from_raw(out, 64);
}

char* np_sha512_file_hex(const char* path) {
    FILE* f = np_crypto_fopen_rb(path);
    if (!f) np_throwf("IOError: cannot open file '%s' for sha512", path ? path : "");
    NpSha512Ctx ctx;
    np_sha512_init(&ctx);
    uint8_t buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        np_sha512_update(&ctx, buf, n);
    }
    fclose(f);
    uint8_t out[64];
    np_sha512_final(&ctx, out);
    return np_crypto_hex_from_raw(out, 64);
}

char* np_hmac_sha512_raw_hex(const void* key, int64_t klen, const void* msg, int64_t mlen) {
    uint8_t kblk[128];
    memset(kblk, 0, sizeof(kblk));
    size_t kl = klen > 0 ? (size_t)klen : 0;
    if (kl > 128) {
        NpSha512Ctx kctx;
        np_sha512_init(&kctx);
        if (key) np_sha512_update(&kctx, (const uint8_t*)key, kl);
        np_sha512_final(&kctx, kblk);
    } else if (kl > 0 && key) {
        memcpy(kblk, key, kl);
    }
    uint8_t ipad[128], opad[128];
    for (int i = 0; i < 128; ++i) {
        ipad[i] = (uint8_t)(kblk[i] ^ 0x36);
        opad[i] = (uint8_t)(kblk[i] ^ 0x5c);
    }
    uint8_t inner[64];
    NpSha512Ctx ictx;
    np_sha512_init(&ictx);
    np_sha512_update(&ictx, ipad, 128);
    if (msg && mlen > 0) np_sha512_update(&ictx, (const uint8_t*)msg, (size_t)mlen);
    np_sha512_final(&ictx, inner);
    uint8_t out[64];
    NpSha512Ctx octx;
    np_sha512_init(&octx);
    np_sha512_update(&octx, opad, 128);
    np_sha512_update(&octx, inner, 64);
    np_sha512_final(&octx, out);
    return np_crypto_hex_from_raw(out, 64);
}

/* ---- SHA-1 (FIPS 180-4) ---- */
static uint32_t np_rotl32(uint32_t x, uint32_t n) { return (x << n) | (x >> (32 - n)); }

char* np_sha1_raw_hex(const void* data, int64_t len) {
    uint32_t h0 = 0x67452301u, h1 = 0xEFCDAB89u, h2 = 0x98BADCFEu, h3 = 0x10325476u, h4 = 0xC3D2E1F0u;
    const uint8_t* src = (const uint8_t*)(data ? data : (const void*)"");
    size_t slen = len > 0 ? (size_t)len : 0;
    size_t padded_len = ((slen + 8) / 64 + 1) * 64;
    uint8_t* buf = (uint8_t*)calloc(1, padded_len);
    if (!buf) np_throw("MemoryError: out of memory in sha1");
    if (slen > 0) memcpy(buf, src, slen);
    buf[slen] = 0x80;
    uint64_t bits = (uint64_t)slen * 8;
    for (int i = 0; i < 8; ++i) buf[padded_len - 1 - i] = (uint8_t)((bits >> (i * 8)) & 0xFF);
    for (size_t off = 0; off < padded_len; off += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i) {
            w[i] = ((uint32_t)buf[off + i * 4] << 24) | ((uint32_t)buf[off + i * 4 + 1] << 16) |
                   ((uint32_t)buf[off + i * 4 + 2] << 8) | (uint32_t)buf[off + i * 4 + 3];
        }
        for (int i = 16; i < 80; ++i) w[i] = np_rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; ++i) {
            uint32_t f, k;
            if (i < 20)      { f = (b & c) | ((~b) & d); k = 0x5A827999u; }
            else if (i < 40) { f = b ^ c ^ d;            k = 0x6ED9EBA1u; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
            else             { f = b ^ c ^ d;            k = 0xCA62C1D6u; }
            uint32_t tmp = np_rotl32(a, 5) + f + e + k + w[i];
            e = d; d = c; c = np_rotl32(b, 30); b = a; a = tmp;
        }
        h0 += a; h1 += b; h2 += c; h3 += d; h4 += e;
    }
    free(buf);
    uint8_t out[20];
    uint32_t hs[5] = {h0, h1, h2, h3, h4};
    for (int i = 0; i < 5; ++i) {
        out[i * 4 + 0] = (uint8_t)((hs[i] >> 24) & 0xFF);
        out[i * 4 + 1] = (uint8_t)((hs[i] >> 16) & 0xFF);
        out[i * 4 + 2] = (uint8_t)((hs[i] >> 8) & 0xFF);
        out[i * 4 + 3] = (uint8_t)(hs[i] & 0xFF);
    }
    return np_crypto_hex_from_raw(out, 20);
}

/* ---- MD5 (RFC 1321) ---- */
char* np_md5_raw_hex(const void* data, int64_t len) {
    static const uint32_t s[64] = {
        7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22,
        5,9,14,20,5,9,14,20,5,9,14,20,5,9,14,20,
        4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23,
        6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21
    };
    static const uint32_t k[64] = {
        0xd76aa478u,0xe8c7b756u,0x242070dbu,0xc1bdceeeu,0xf57c0fafu,0x4787c62au,0xa8304613u,0xfd469501u,
        0x698098d8u,0x8b44f7afu,0xffff5bb1u,0x895cd7beu,0x6b901122u,0xfd987193u,0xa679438eu,0x49b40821u,
        0xf61e2562u,0xc040b340u,0x265e5a51u,0xe9b6c7aau,0xd62f105du,0x02441453u,0xd8a1e681u,0xe7d3fbc8u,
        0x21e1cde6u,0xc33707d6u,0xf4d50d87u,0x455a14edu,0xa9e3e905u,0xfcefa3f8u,0x676f02d9u,0x8d2a4c8au,
        0xfffa3942u,0x8771f681u,0x6d9d6122u,0xfde5380cu,0xa4beea44u,0x4bdecfa9u,0xf6bb4b60u,0xbebfbc70u,
        0x289b7ec6u,0xeaa127fau,0xd4ef3085u,0x04881d05u,0xd9d4d039u,0xe6db99e5u,0x1fa27cf8u,0xc4ac5665u,
        0xf4292244u,0x432aff97u,0xab9423a7u,0xfc93a039u,0x655b59c3u,0x8f0ccc92u,0xffeff47du,0x85845dd1u,
        0x6fa87e4fu,0xfe2ce6e0u,0xa3014314u,0x4e0811a1u,0xf7537e82u,0xbd3af235u,0x2ad7d2bbu,0xeb86d391u
    };
    const uint8_t* src = (const uint8_t*)(data ? data : (const void*)"");
    size_t slen = len > 0 ? (size_t)len : 0;
    size_t padded_len = ((slen + 8) / 64 + 1) * 64;
    uint8_t* buf = (uint8_t*)calloc(1, padded_len);
    if (!buf) np_throw("MemoryError: out of memory in md5");
    if (slen > 0) memcpy(buf, src, slen);
    buf[slen] = 0x80;
    uint64_t bits = (uint64_t)slen * 8;
    for (int i = 0; i < 8; ++i) buf[padded_len - 8 + i] = (uint8_t)((bits >> (i * 8)) & 0xFF);
    uint32_t a0 = 0x67452301u, b0 = 0xefcdab89u, c0 = 0x98badcfeu, d0 = 0x10325476u;
    for (size_t off = 0; off < padded_len; off += 64) {
        uint32_t M[16];
        for (int i = 0; i < 16; ++i) {
            M[i] = (uint32_t)buf[off + i * 4] | ((uint32_t)buf[off + i * 4 + 1] << 8) |
                   ((uint32_t)buf[off + i * 4 + 2] << 16) | ((uint32_t)buf[off + i * 4 + 3] << 24);
        }
        uint32_t A = a0, B = b0, C = c0, D = d0;
        for (uint32_t i = 0; i < 64; ++i) {
            uint32_t F, g;
            if (i < 16)      { F = (B & C) | ((~B) & D); g = i; }
            else if (i < 32) { F = (D & B) | ((~D) & C); g = (5 * i + 1) % 16; }
            else if (i < 48) { F = B ^ C ^ D;            g = (3 * i + 5) % 16; }
            else             { F = C ^ (B | (~D));       g = (7 * i) % 16; }
            F = F + A + k[i] + M[g];
            A = D; D = C; C = B; B = B + np_rotl32(F, s[i]);
        }
        a0 += A; b0 += B; c0 += C; d0 += D;
    }
    free(buf);
    uint8_t out[16];
    uint32_t hs[4] = {a0, b0, c0, d0};
    for (int i = 0; i < 4; ++i) {
        out[i * 4 + 0] = (uint8_t)(hs[i] & 0xFF);
        out[i * 4 + 1] = (uint8_t)((hs[i] >> 8) & 0xFF);
        out[i * 4 + 2] = (uint8_t)((hs[i] >> 16) & 0xFF);
        out[i * 4 + 3] = (uint8_t)((hs[i] >> 24) & 0xFF);
    }
    return np_crypto_hex_from_raw(out, 16);
}

/* ---- CRC-32 (IEEE 802.3) & FNV-1a 64-bit ---- */
int64_t np_crc32_raw(const void* data, int64_t len) {
    const uint8_t* p = (const uint8_t*)data;
    uint32_t crc = 0xFFFFFFFFu;
    if (p && len > 0) {
        for (int64_t i = 0; i < len; ++i) {
            crc ^= p[i];
            for (int b = 0; b < 8; ++b) {
                crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
            }
        }
    }
    return (int64_t)(crc ^ 0xFFFFFFFFu);
}

int64_t np_fnv1a_64_raw(const void* data, int64_t len) {
    const uint8_t* p = (const uint8_t*)data;
    uint64_t h = 14695981039346656037ULL;
    if (p && len > 0) {
        for (int64_t i = 0; i < len; ++i) {
            h ^= (uint64_t)p[i];
            h *= 1099511628211ULL;
        }
    }
    return (int64_t)h;
}

/* ---- PBKDF2-HMAC-SHA256 (RFC 2898) ---- */
char* np_pbkdf2_sha256_raw_hex(const void* pwd, int64_t plen, const void* salt, int64_t slen, int64_t iterations, int64_t dklen) {
    if (iterations < 1) np_throw("ValueError: PBKDF2 iterations must be >= 1");
    if (dklen < 1) np_throw("ValueError: PBKDF2 dklen must be >= 1");
    size_t pl = plen > 0 ? (size_t)plen : 0;
    size_t sl = slen > 0 ? (size_t)slen : 0;
    const uint8_t* kp = (const uint8_t*)(pwd ? pwd : (const void*)"");
    const uint8_t* sp = (const uint8_t*)(salt ? salt : (const void*)"");
    uint8_t* sbuf = (uint8_t*)malloc(sl + 4);
    uint8_t* dk = (uint8_t*)malloc((size_t)dklen);
    if (!sbuf || !dk) { free(sbuf); free(dk); np_throw("MemoryError: out of memory in pbkdf2"); }
    if (sl > 0) memcpy(sbuf, sp, sl);

    int64_t blocks = (dklen + 31) / 32;
    size_t out_off = 0;
    for (int64_t blk = 1; blk <= blocks; ++blk) {
        uint32_t bi = (uint32_t)blk;
        sbuf[sl + 0] = (uint8_t)((bi >> 24) & 0xFF);
        sbuf[sl + 1] = (uint8_t)((bi >> 16) & 0xFF);
        sbuf[sl + 2] = (uint8_t)((bi >> 8) & 0xFF);
        sbuf[sl + 3] = (uint8_t)(bi & 0xFF);
        uint8_t u[32], t[32];
        np_hmac_sha256_raw_bytes(kp, pl, sbuf, sl + 4, u);
        memcpy(t, u, 32);
        for (int64_t it = 1; it < iterations; ++it) {
            np_hmac_sha256_raw_bytes(kp, pl, u, 32, u);
            for (int j = 0; j < 32; ++j) t[j] ^= u[j];
        }
        size_t take = ((size_t)dklen - out_off < 32) ? ((size_t)dklen - out_off) : 32;
        memcpy(dk + out_off, t, take);
        out_off += take;
    }
    char* hex = np_crypto_hex_from_raw(dk, (size_t)dklen);
    free(sbuf);
    free(dk);
    return hex;
}

/* ---- HKDF-SHA256 (RFC 5869) ---- */
char* np_hkdf_sha256_raw_hex(const void* ikm, int64_t ilen, const void* salt, int64_t slen, const void* info, int64_t infolen, int64_t out_len) {
    if (out_len < 1 || out_len > 255 * 32) np_throw("ValueError: HKDF length must be in 1..8160");
    uint8_t zeros[32];
    memset(zeros, 0, sizeof(zeros));
    const uint8_t* sp = (salt && slen > 0) ? (const uint8_t*)salt : zeros;
    size_t sl = (salt && slen > 0) ? (size_t)slen : 32;
    uint8_t prk[32];
    np_hmac_sha256_raw_bytes(sp, sl, (const uint8_t*)(ikm ? ikm : (const void*)""), ilen > 0 ? (size_t)ilen : 0, prk);

    size_t infol = (info && infolen > 0) ? (size_t)infolen : 0;
    uint8_t* tbuf = (uint8_t*)malloc(32 + infol + 1);
    uint8_t* okm = (uint8_t*)malloc((size_t)out_len);
    if (!tbuf || !okm) { free(tbuf); free(okm); np_throw("MemoryError: out of memory in hkdf"); }
    uint8_t prev[32];
    size_t prev_len = 0;
    size_t off = 0;
    int64_t n = (out_len + 31) / 32;
    for (int64_t i = 1; i <= n; ++i) {
        if (prev_len > 0) memcpy(tbuf, prev, prev_len);
        if (infol > 0 && info) memcpy(tbuf + prev_len, info, infol);
        tbuf[prev_len + infol] = (uint8_t)i;
        np_hmac_sha256_raw_bytes(prk, 32, tbuf, prev_len + infol + 1, prev);
        prev_len = 32;
        size_t take = ((size_t)out_len - off < 32) ? ((size_t)out_len - off) : 32;
        memcpy(okm + off, prev, take);
        off += take;
    }
    char* hex = np_crypto_hex_from_raw(okm, (size_t)out_len);
    free(tbuf);
    free(okm);
    return hex;
}

/* ---- Constant-time byte comparison ---- */
int64_t np_crypto_ct_eq(const void* a, int64_t alen, const void* b, int64_t blen) {
    if (alen != blen) return 0;
    if (alen <= 0) return 1;
    const volatile uint8_t* pa = (const volatile uint8_t*)a;
    const volatile uint8_t* pb = (const volatile uint8_t*)b;
    uint8_t diff = 0;
    for (int64_t i = 0; i < alen; ++i) {
        diff |= (uint8_t)(pa[i] ^ pb[i]);
    }
    return (diff == 0) ? 1 : 0;
}

