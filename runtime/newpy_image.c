/* =========================================================================
 * NewPy Runtime: Native Image Processing (std/image)
 * Zero third-party dependencies:
 *   - Windows: SIMD-accelerated WIC (PNG, JPEG, BMP, GIF, TIFF, ICO, WebP)
 *              + native HBITMAP bridge for std/gui
 *   - POSIX:   Pure-C BMP / PPM codec fallback (clean seam for stb/libpng)
 *   - Core:    Auto-vectorizable C11 32-bit RGBA pixel engine
 * ========================================================================= */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
typedef void (*NpGcFinalizer)(void* payload);
extern void* np_alloc_finalizable(int64_t bytes, NpGcFinalizer finalizer);
extern void np_gc_set_finalizer(void* payload, NpGcFinalizer finalizer);
#include <string.h>
#include <math.h>
#include <ctype.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <wincodec.h>
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")
#endif

extern char* np_strdup_gc(const char* s);

typedef struct NpImage {
    int32_t w;
    int32_t h;
    uint8_t* data; /* w * h * 4 bytes, tightly packed RGBA */
} NpImage;

static inline uint8_t np_clamp_u8(int v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return (uint8_t)v;
}

static inline uint8_t np_clamp_u8_d(double v) {
    if (v <= 0.0) return 0;
    if (v >= 255.0) return 255;
    return (uint8_t)(v + 0.5);
}

static void np_img_finalize(void* h) {
    NpImage* img = (NpImage*)h;
    if (!img) return;
    if (img->data) {
        free(img->data);
        img->data = NULL;
    }
    img->w = 0;
    img->h = 0;
}

static NpImage* np_img_alloc_raw(int32_t w, int32_t h) {
    if (w <= 0 || h <= 0 || w > 32768 || h > 32768) return NULL;
    size_t bytes = (size_t)w * (size_t)h * 4u;
    NpImage* img = (NpImage*)np_alloc_finalizable((int64_t)sizeof(NpImage), np_img_finalize);
    if (!img) return NULL;
    img->data = (uint8_t*)calloc(1, bytes);
    if (!img->data) {
        np_gc_set_finalizer(img, NULL);
        return NULL;
    }
    img->w = w;
    img->h = h;
    return img;
}

void* np_img_new(int64_t w, int64_t h, int64_t r, int64_t g, int64_t b, int64_t a) {
    NpImage* img = np_img_alloc_raw((int32_t)w, (int32_t)h);
    if (!img) return NULL;
    uint8_t cr = np_clamp_u8((int)r);
    uint8_t cg = np_clamp_u8((int)g);
    uint8_t cb = np_clamp_u8((int)b);
    uint8_t ca = np_clamp_u8((int)a);
    size_t count = (size_t)img->w * (size_t)img->h;
    uint8_t* p = img->data;
    for (size_t i = 0; i < count; ++i) {
        p[0] = cr; p[1] = cg; p[2] = cb; p[3] = ca;
        p += 4;
    }
    return (void*)img;
}

void np_img_free(void* h) {
    NpImage* img = (NpImage*)h;
    if (!img) return;
    np_gc_set_finalizer(img, NULL);
    np_img_finalize(img);
}

void* np_img_clone(void* h) {
    NpImage* src = (NpImage*)h;
    if (!src || !src->data || src->w <= 0 || src->h <= 0) return NULL;
    NpImage* dst = np_img_alloc_raw(src->w, src->h);
    if (!dst) return NULL;
    memcpy(dst->data, src->data, (size_t)src->w * (size_t)src->h * 4u);
    return (void*)dst;
}

int64_t np_img_width(void* h) {
    NpImage* img = (NpImage*)h;
    return img ? (int64_t)img->w : 0;
}

int64_t np_img_height(void* h) {
    NpImage* img = (NpImage*)h;
    return img ? (int64_t)img->h : 0;
}

int64_t np_img_get_pixel(void* h, int64_t x, int64_t y) {
    NpImage* img = (NpImage*)h;
    if (!img || !img->data || x < 0 || y < 0 || x >= img->w || y >= img->h) return 0;
    const uint8_t* p = img->data + ((size_t)y * (size_t)img->w + (size_t)x) * 4u;
    return ((int64_t)p[0] << 24) | ((int64_t)p[1] << 16) | ((int64_t)p[2] << 8) | (int64_t)p[3];
}

void np_img_set_pixel(void* h, int64_t x, int64_t y, int64_t r, int64_t g, int64_t b, int64_t a) {
    NpImage* img = (NpImage*)h;
    if (!img || !img->data || x < 0 || y < 0 || x >= img->w || y >= img->h) return;
    uint8_t* p = img->data + ((size_t)y * (size_t)img->w + (size_t)x) * 4u;
    p[0] = np_clamp_u8((int)r);
    p[1] = np_clamp_u8((int)g);
    p[2] = np_clamp_u8((int)b);
    p[3] = np_clamp_u8((int)a);
}

static inline void np_img_blend_px(uint8_t* dst, uint8_t sr, uint8_t sg, uint8_t sb, uint8_t sa) {
    if (sa == 0) return;
    if (sa == 255) {
        dst[0] = sr; dst[1] = sg; dst[2] = sb; dst[3] = 255;
        return;
    }
    unsigned int a = sa;
    unsigned int inv = 255u - a;
    unsigned int da = dst[3];
    unsigned int out_a = a + ((da * inv + 127u) / 255u);
    if (out_a == 0) {
        dst[0] = dst[1] = dst[2] = dst[3] = 0;
        return;
    }
    dst[0] = (uint8_t)((sr * a + ((dst[0] * da * inv + 127u) / 255u) + out_a / 2u) / out_a);
    dst[1] = (uint8_t)((sg * a + ((dst[1] * da * inv + 127u) / 255u) + out_a / 2u) / out_a);
    dst[2] = (uint8_t)((sb * a + ((dst[2] * da * inv + 127u) / 255u) + out_a / 2u) / out_a);
    dst[3] = (uint8_t)(out_a > 255u ? 255u : out_a);
}

/* ---- Geometry & Compositing ---- */

static inline double np_cubic_weight(double t) {
    t = fabs(t);
    if (t <= 1.0) return (1.5 * t - 2.5) * t * t + 1.0;
    if (t < 2.0)  return ((-0.5 * t + 2.5) * t - 4.0) * t + 2.0;
    return 0.0;
}

void* np_img_resize(void* h, int64_t new_w, int64_t new_h, int64_t mode) {
    NpImage* src = (NpImage*)h;
    if (!src || !src->data || new_w <= 0 || new_h <= 0) return NULL;
    int32_t dw = (int32_t)new_w;
    int32_t dh = (int32_t)new_h;
    NpImage* dst = np_img_alloc_raw(dw, dh);
    if (!dst) return NULL;
    int32_t sw = src->w, sh = src->h;

    if (mode == 0) {
        /* Nearest neighbor */
        for (int32_t y = 0; y < dh; ++y) {
            int32_t sy = (int32_t)(((int64_t)y * sh) / dh);
            if (sy >= sh) sy = sh - 1;
            const uint8_t* srow = src->data + (size_t)sy * (size_t)sw * 4u;
            uint8_t* drow = dst->data + (size_t)y * (size_t)dw * 4u;
            for (int32_t x = 0; x < dw; ++x) {
                int32_t sx = (int32_t)(((int64_t)x * sw) / dw);
                if (sx >= sw) sx = sw - 1;
                memcpy(drow + (size_t)x * 4u, srow + (size_t)sx * 4u, 4u);
            }
        }
    } else if (mode == 2) {
        /* Bicubic (Catmull-Rom) */
        double scale_x = (double)sw / (double)dw;
        double scale_y = (double)sh / (double)dh;
        for (int32_t y = 0; y < dh; ++y) {
            double fy = (y + 0.5) * scale_y - 0.5;
            int32_t iy = (int32_t)floor(fy);
            double wy[4];
            for (int j = -1; j <= 2; ++j) wy[j + 1] = np_cubic_weight(fy - (iy + j));
            uint8_t* drow = dst->data + (size_t)y * (size_t)dw * 4u;
            for (int32_t x = 0; x < dw; ++x) {
                double fx = (x + 0.5) * scale_x - 0.5;
                int32_t ix = (int32_t)floor(fx);
                double wx[4];
                for (int i = -1; i <= 2; ++i) wx[i + 1] = np_cubic_weight(fx - (ix + i));
                double acc[4] = { 0.0, 0.0, 0.0, 0.0 };
                double wsum = 0.0;
                for (int j = -1; j <= 2; ++j) {
                    int32_t sy = iy + j;
                    if (sy < 0) sy = 0; else if (sy >= sh) sy = sh - 1;
                    const uint8_t* srow = src->data + (size_t)sy * (size_t)sw * 4u;
                    for (int i = -1; i <= 2; ++i) {
                        int32_t sx = ix + i;
                        if (sx < 0) sx = 0; else if (sx >= sw) sx = sw - 1;
                        double wt = wx[i + 1] * wy[j + 1];
                        const uint8_t* sp = srow + (size_t)sx * 4u;
                        acc[0] += sp[0] * wt;
                        acc[1] += sp[1] * wt;
                        acc[2] += sp[2] * wt;
                        acc[3] += sp[3] * wt;
                        wsum += wt;
                    }
                }
                if (wsum != 0.0) {
                    double inv = 1.0 / wsum;
                    drow[(size_t)x * 4u + 0] = np_clamp_u8_d(acc[0] * inv);
                    drow[(size_t)x * 4u + 1] = np_clamp_u8_d(acc[1] * inv);
                    drow[(size_t)x * 4u + 2] = np_clamp_u8_d(acc[2] * inv);
                    drow[(size_t)x * 4u + 3] = np_clamp_u8_d(acc[3] * inv);
                }
            }
        }
    } else {
        /* Fast fixed-point Bilinear (default, mode == 1) */
        double scale_x = (double)sw / (double)dw;
        double scale_y = (double)sh / (double)dh;
        for (int32_t y = 0; y < dh; ++y) {
            double fy = (y + 0.5) * scale_y - 0.5;
            if (fy < 0.0) fy = 0.0;
            int32_t y0 = (int32_t)fy;
            int32_t y1 = y0 + 1;
            if (y0 >= sh) y0 = sh - 1;
            if (y1 >= sh) y1 = sh - 1;
            int32_t wy = (int32_t)((fy - y0) * 256.0 + 0.5);
            if (wy < 0) wy = 0; else if (wy > 256) wy = 256;
            int32_t iwy = 256 - wy;
            const uint8_t* r0 = src->data + (size_t)y0 * (size_t)sw * 4u;
            const uint8_t* r1 = src->data + (size_t)y1 * (size_t)sw * 4u;
            uint8_t* drow = dst->data + (size_t)y * (size_t)dw * 4u;
            for (int32_t x = 0; x < dw; ++x) {
                double fx = (x + 0.5) * scale_x - 0.5;
                if (fx < 0.0) fx = 0.0;
                int32_t x0 = (int32_t)fx;
                int32_t x1 = x0 + 1;
                if (x0 >= sw) x0 = sw - 1;
                if (x1 >= sw) x1 = sw - 1;
                int32_t wx = (int32_t)((fx - x0) * 256.0 + 0.5);
                if (wx < 0) wx = 0; else if (wx > 256) wx = 256;
                int32_t iwx = 256 - wx;
                const uint8_t* p00 = r0 + (size_t)x0 * 4u;
                const uint8_t* p10 = r0 + (size_t)x1 * 4u;
                const uint8_t* p01 = r1 + (size_t)x0 * 4u;
                const uint8_t* p11 = r1 + (size_t)x1 * 4u;
                uint8_t* dp = drow + (size_t)x * 4u;
                for (int c = 0; c < 4; ++c) {
                    int top = p00[c] * iwx + p10[c] * wx;
                    int bot = p01[c] * iwx + p11[c] * wx;
                    dp[c] = (uint8_t)((top * iwy + bot * wy + 32768) >> 16);
                }
            }
        }
    }
    return (void*)dst;
}

void* np_img_crop(void* h, int64_t x, int64_t y, int64_t cw, int64_t ch) {
    NpImage* src = (NpImage*)h;
    if (!src || !src->data || cw <= 0 || ch <= 0) return NULL;
    if (x < 0) { cw += x; x = 0; }
    if (y < 0) { ch += y; y = 0; }
    if (x >= src->w || y >= src->h || cw <= 0 || ch <= 0) return NULL;
    if (x + cw > src->w) cw = src->w - x;
    if (y + ch > src->h) ch = src->h - y;
    NpImage* dst = np_img_alloc_raw((int32_t)cw, (int32_t)ch);
    if (!dst) return NULL;
    size_t row_bytes = (size_t)cw * 4u;
    for (int32_t r = 0; r < dst->h; ++r) {
        const uint8_t* sp = src->data + ((size_t)(y + r) * (size_t)src->w + (size_t)x) * 4u;
        uint8_t* dp = dst->data + (size_t)r * row_bytes;
        memcpy(dp, sp, row_bytes);
    }
    return (void*)dst;
}

void np_img_flip_h(void* h) {
    NpImage* img = (NpImage*)h;
    if (!img || !img->data) return;
    int32_t w = img->w, hh = img->h;
    for (int32_t y = 0; y < hh; ++y) {
        uint8_t* row = img->data + (size_t)y * (size_t)w * 4u;
        for (int32_t x = 0; x < w / 2; ++x) {
            uint8_t* a = row + (size_t)x * 4u;
            uint8_t* b = row + (size_t)(w - 1 - x) * 4u;
            uint8_t tmp[4];
            memcpy(tmp, a, 4); memcpy(a, b, 4); memcpy(b, tmp, 4);
        }
    }
}

void np_img_flip_v(void* h) {
    NpImage* img = (NpImage*)h;
    if (!img || !img->data) return;
    size_t row_bytes = (size_t)img->w * 4u;
    uint8_t* tmp = (uint8_t*)malloc(row_bytes);
    if (!tmp) return;
    for (int32_t y = 0; y < img->h / 2; ++y) {
        uint8_t* a = img->data + (size_t)y * row_bytes;
        uint8_t* b = img->data + (size_t)(img->h - 1 - y) * row_bytes;
        memcpy(tmp, a, row_bytes);
        memcpy(a, b, row_bytes);
        memcpy(b, tmp, row_bytes);
    }
    free(tmp);
}

void* np_img_rotate_90(void* h, int64_t times) {
    NpImage* src = (NpImage*)h;
    if (!src || !src->data) return NULL;
    int t = (int)((times % 4 + 4) % 4);
    if (t == 0) return np_img_clone(h);
    int32_t sw = src->w, sh = src->h;
    int32_t dw = (t == 2) ? sw : sh;
    int32_t dh = (t == 2) ? sh : sw;
    NpImage* dst = np_img_alloc_raw(dw, dh);
    if (!dst) return NULL;
    for (int32_t y = 0; y < sh; ++y) {
        for (int32_t x = 0; x < sw; ++x) {
            int32_t dx = 0, dy = 0;
            if (t == 1)      { dx = sh - 1 - y; dy = x; }
            else if (t == 2) { dx = sw - 1 - x; dy = sh - 1 - y; }
            else             { dx = y; dy = sw - 1 - x; }
            const uint8_t* sp = src->data + ((size_t)y * (size_t)sw + (size_t)x) * 4u;
            uint8_t* dp = dst->data + ((size_t)dy * (size_t)dw + (size_t)dx) * 4u;
            memcpy(dp, sp, 4);
        }
    }
    return (void*)dst;
}


void* np_img_rotate(void* h, double degrees, int64_t expand) {
    NpImage* src = (NpImage*)h;
    if (!src || !src->data) return NULL;
    double rad = degrees * 3.14159265358979323846 / 180.0;
    double ca = cos(rad), sa = sin(rad);
    int32_t sw = src->w, sh = src->h;
    int32_t dw = sw, dh = sh;
    if (expand) {
        double nw = fabs((double)sw * ca) + fabs((double)sh * sa);
        double nh = fabs((double)sw * sa) + fabs((double)sh * ca);
        dw = (int32_t)ceil(nw);
        dh = (int32_t)ceil(nh);
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
    }
    NpImage* dst = np_img_alloc_raw(dw, dh);
    if (!dst) return NULL;
    double scx = (double)(sw - 1) * 0.5;
    double scy = (double)(sh - 1) * 0.5;
    double dcx = (double)(dw - 1) * 0.5;
    double dcy = (double)(dh - 1) * 0.5;
    for (int32_t y = 0; y < dh; ++y) {
        double dy = (double)y - dcy;
        uint8_t* drow = dst->data + (size_t)y * (size_t)dw * 4u;
        for (int32_t x = 0; x < dw; ++x) {
            double dx = (double)x - dcx;
            /* Inverse rotation (clockwise degrees -> map dst back to src) */
            double sx = dx * ca + dy * sa + scx;
            double sy = -dx * sa + dy * ca + scy;
            if (sx < 0.0 || sy < 0.0 || sx > (double)(sw - 1) || sy > (double)(sh - 1)) continue;
            int32_t x0 = (int32_t)floor(sx), y0 = (int32_t)floor(sy);
            int32_t x1 = x0 + 1 < sw ? x0 + 1 : sw - 1;
            int32_t y1 = y0 + 1 < sh ? y0 + 1 : sh - 1;
            int32_t wx = (int32_t)((sx - x0) * 256.0 + 0.5);
            int32_t wy = (int32_t)((sy - y0) * 256.0 + 0.5);
            int32_t iwx = 256 - wx, iwy = 256 - wy;
            const uint8_t* p00 = src->data + ((size_t)y0 * (size_t)sw + (size_t)x0) * 4u;
            const uint8_t* p10 = src->data + ((size_t)y0 * (size_t)sw + (size_t)x1) * 4u;
            const uint8_t* p01 = src->data + ((size_t)y1 * (size_t)sw + (size_t)x0) * 4u;
            const uint8_t* p11 = src->data + ((size_t)y1 * (size_t)sw + (size_t)x1) * 4u;
            uint8_t* dp = drow + (size_t)x * 4u;
            for (int c = 0; c < 4; ++c) {
                int top = p00[c] * iwx + p10[c] * wx;
                int bot = p01[c] * iwx + p11[c] * wx;
                dp[c] = (uint8_t)((top * iwy + bot * wy + 32768) >> 16);
            }
        }
    }
    return (void*)dst;
}

static int np_hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static uint8_t* np_hex_to_buf(const char* hex, size_t* out_len) {
    if (!hex) return NULL;
    size_t slen = strlen(hex);
    if (slen < 2 || (slen & 1)) return NULL;
    size_t n = slen / 2;
    uint8_t* buf = (uint8_t*)malloc(n);
    if (!buf) return NULL;
    for (size_t i = 0; i < n; ++i) {
        int hi = np_hex_nibble(hex[i * 2]);
        int lo = np_hex_nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) { free(buf); return NULL; }
        buf[i] = (uint8_t)((hi << 4) | lo);
    }
    *out_len = n;
    return buf;
}

static char* np_buf_to_hex_gc(const uint8_t* buf, size_t len) {
    static const char* H = "0123456789abcdef";
    char* tmp = (char*)malloc(len * 2 + 1);
    if (!tmp) return np_strdup_gc("");
    for (size_t i = 0; i < len; ++i) {
        tmp[i * 2]     = H[(buf[i] >> 4) & 0xF];
        tmp[i * 2 + 1] = H[buf[i] & 0xF];
    }
    tmp[len * 2] = '\0';
    char* out = np_strdup_gc(tmp);
    free(tmp);
    return out;
}

void np_img_paste(void* dst_h, void* src_h, int64_t dx, int64_t dy, int64_t alpha_blend) {
    NpImage* dst = (NpImage*)dst_h;
    NpImage* src = (NpImage*)src_h;
    if (!dst || !src || !dst->data || !src->data) return;
    for (int32_t sy = 0; sy < src->h; ++sy) {
        int64_t ty = dy + sy;
        if (ty < 0 || ty >= dst->h) continue;
        for (int32_t sx = 0; sx < src->w; ++sx) {
            int64_t tx = dx + sx;
            if (tx < 0 || tx >= dst->w) continue;
            const uint8_t* sp = src->data + ((size_t)sy * (size_t)src->w + (size_t)sx) * 4u;
            uint8_t* dp = dst->data + ((size_t)ty * (size_t)dst->w + (size_t)tx) * 4u;
            if (alpha_blend) {
                np_img_blend_px(dp, sp[0], sp[1], sp[2], sp[3]);
            } else {
                memcpy(dp, sp, 4);
            }
        }
    }
}

/* ---- Filters & Adjustments ---- */

void np_img_grayscale(void* h) {
    NpImage* img = (NpImage*)h;
    if (!img || !img->data) return;
    size_t n = (size_t)img->w * (size_t)img->h;
    uint8_t* p = img->data;
    for (size_t i = 0; i < n; ++i) {
        uint8_t lum = (uint8_t)((54u * p[0] + 183u * p[1] + 19u * p[2]) >> 8);
        p[0] = lum; p[1] = lum; p[2] = lum;
        p += 4;
    }
}

void np_img_invert(void* h) {
    NpImage* img = (NpImage*)h;
    if (!img || !img->data) return;
    size_t n = (size_t)img->w * (size_t)img->h;
    uint8_t* p = img->data;
    for (size_t i = 0; i < n; ++i) {
        p[0] = (uint8_t)(255u - p[0]);
        p[1] = (uint8_t)(255u - p[1]);
        p[2] = (uint8_t)(255u - p[2]);
        p += 4;
    }
}

void np_img_brightness(void* h, double factor) {
    NpImage* img = (NpImage*)h;
    if (!img || !img->data) return;
    uint8_t lut[256];
    for (int i = 0; i < 256; ++i) lut[i] = np_clamp_u8_d((double)i * factor);
    size_t n = (size_t)img->w * (size_t)img->h;
    uint8_t* p = img->data;
    for (size_t i = 0; i < n; ++i) {
        p[0] = lut[p[0]]; p[1] = lut[p[1]]; p[2] = lut[p[2]];
        p += 4;
    }
}

void np_img_contrast(void* h, double factor) {
    NpImage* img = (NpImage*)h;
    if (!img || !img->data) return;
    uint8_t lut[256];
    for (int i = 0; i < 256; ++i) lut[i] = np_clamp_u8_d(((double)i - 128.0) * factor + 128.0);
    size_t n = (size_t)img->w * (size_t)img->h;
    uint8_t* p = img->data;
    for (size_t i = 0; i < n; ++i) {
        p[0] = lut[p[0]]; p[1] = lut[p[1]]; p[2] = lut[p[2]];
        p += 4;
    }
}

static void np_img_box_blur_pass(uint8_t* src, uint8_t* tmp, int32_t w, int32_t h, int32_t r) {
    int32_t diam = 2 * r + 1;
    /* Horizontal pass: src -> tmp */
    for (int32_t y = 0; y < h; ++y) {
        const uint8_t* srow = src + (size_t)y * (size_t)w * 4u;
        uint8_t* trow = tmp + (size_t)y * (size_t)w * 4u;
        int32_t sum[4] = { 0, 0, 0, 0 };
        for (int32_t k = -r; k <= r; ++k) {
            int32_t cx = k < 0 ? 0 : (k >= w ? w - 1 : k);
            const uint8_t* sp = srow + (size_t)cx * 4u;
            for (int c = 0; c < 4; ++c) sum[c] += sp[c];
        }
        for (int32_t x = 0; x < w; ++x) {
            uint8_t* tp = trow + (size_t)x * 4u;
            for (int c = 0; c < 4; ++c) tp[c] = (uint8_t)(sum[c] / diam);
            int32_t rem_x = x - r; if (rem_x < 0) rem_x = 0;
            int32_t add_x = x + r + 1; if (add_x >= w) add_x = w - 1;
            const uint8_t* rp = srow + (size_t)rem_x * 4u;
            const uint8_t* ap = srow + (size_t)add_x * 4u;
            for (int c = 0; c < 4; ++c) sum[c] += ap[c] - rp[c];
        }
    }
    /* Vertical pass: tmp -> src */
    for (int32_t x = 0; x < w; ++x) {
        int32_t sum[4] = { 0, 0, 0, 0 };
        for (int32_t k = -r; k <= r; ++k) {
            int32_t cy = k < 0 ? 0 : (k >= h ? h - 1 : k);
            const uint8_t* tp = tmp + ((size_t)cy * (size_t)w + (size_t)x) * 4u;
            for (int c = 0; c < 4; ++c) sum[c] += tp[c];
        }
        for (int32_t y = 0; y < h; ++y) {
            uint8_t* dp = src + ((size_t)y * (size_t)w + (size_t)x) * 4u;
            for (int c = 0; c < 4; ++c) dp[c] = (uint8_t)(sum[c] / diam);
            int32_t rem_y = y - r; if (rem_y < 0) rem_y = 0;
            int32_t add_y = y + r + 1; if (add_y >= h) add_y = h - 1;
            const uint8_t* rp = tmp + ((size_t)rem_y * (size_t)w + (size_t)x) * 4u;
            const uint8_t* ap = tmp + ((size_t)add_y * (size_t)w + (size_t)x) * 4u;
            for (int c = 0; c < 4; ++c) sum[c] += ap[c] - rp[c];
        }
    }
}

void np_img_blur(void* h, int64_t radius) {
    NpImage* img = (NpImage*)h;
    if (!img || !img->data || radius <= 0) return;
    int32_t r = (int32_t)(radius > 64 ? 64 : radius);
    size_t bytes = (size_t)img->w * (size_t)img->h * 4u;
    uint8_t* tmp = (uint8_t*)malloc(bytes);
    if (!tmp) return;
    /* 2 separable box passes approximate Gaussian smoothly in O(W*H) */
    np_img_box_blur_pass(img->data, tmp, img->w, img->h, r);
    np_img_box_blur_pass(img->data, tmp, img->w, img->h, r);
    free(tmp);
}

void np_img_sharpen(void* h, double amount) {
    NpImage* img = (NpImage*)h;
    if (!img || !img->data || amount <= 0.0) return;
    size_t bytes = (size_t)img->w * (size_t)img->h * 4u;
    uint8_t* blurred = (uint8_t*)malloc(bytes);
    uint8_t* tmp = (uint8_t*)malloc(bytes);
    if (!blurred || !tmp) { free(blurred); free(tmp); return; }
    memcpy(blurred, img->data, bytes);
    np_img_box_blur_pass(blurred, tmp, img->w, img->h, 1);
    size_t n = (size_t)img->w * (size_t)img->h;
    for (size_t i = 0; i < n; ++i) {
        size_t o = i * 4u;
        for (int c = 0; c < 3; ++c) {
            double v = (double)img->data[o + c] + amount * ((double)img->data[o + c] - (double)blurred[o + c]);
            img->data[o + c] = np_clamp_u8_d(v);
        }
    }
    free(blurred);
    free(tmp);
}

/* ---- 2D Drawing Primitives ---- */

void np_img_fill_rect(void* h, int64_t x, int64_t y, int64_t rw, int64_t rh,
                      int64_t r, int64_t g, int64_t b, int64_t a) {
    NpImage* img = (NpImage*)h;
    if (!img || !img->data || rw <= 0 || rh <= 0) return;
    uint8_t cr = np_clamp_u8((int)r), cg = np_clamp_u8((int)g);
    uint8_t cb = np_clamp_u8((int)b), ca = np_clamp_u8((int)a);
    int64_t x0 = x < 0 ? 0 : x;
    int64_t y0 = y < 0 ? 0 : y;
    int64_t x1 = x + rw > img->w ? img->w : x + rw;
    int64_t y1 = y + rh > img->h ? img->h : y + rh;
    for (int64_t py = y0; py < y1; ++py) {
        for (int64_t px = x0; px < x1; ++px) {
            uint8_t* dp = img->data + ((size_t)py * (size_t)img->w + (size_t)px) * 4u;
            np_img_blend_px(dp, cr, cg, cb, ca);
        }
    }
}

void np_img_draw_rect(void* h, int64_t x, int64_t y, int64_t rw, int64_t rh, int64_t thick,
                      int64_t r, int64_t g, int64_t b, int64_t a) {
    if (thick <= 0) thick = 1;
    if (thick * 2 >= rw || thick * 2 >= rh) {
        np_img_fill_rect(h, x, y, rw, rh, r, g, b, a);
        return;
    }
    np_img_fill_rect(h, x, y, rw, thick, r, g, b, a);
    np_img_fill_rect(h, x, y + rh - thick, rw, thick, r, g, b, a);
    np_img_fill_rect(h, x, y + thick, thick, rh - 2 * thick, r, g, b, a);
    np_img_fill_rect(h, x + rw - thick, y + thick, thick, rh - 2 * thick, r, g, b, a);
}

void np_img_draw_line(void* h, int64_t x0, int64_t y0, int64_t x1, int64_t y1,
                      int64_t r, int64_t g, int64_t b, int64_t a) {
    NpImage* img = (NpImage*)h;
    if (!img || !img->data) return;
    uint8_t cr = np_clamp_u8((int)r), cg = np_clamp_u8((int)g);
    uint8_t cb = np_clamp_u8((int)b), ca = np_clamp_u8((int)a);
    int64_t dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int64_t sx = x0 < x1 ? 1 : -1;
    int64_t dy = -(y1 > y0 ? y1 - y0 : y0 - y1);
    int64_t sy = y0 < y1 ? 1 : -1;
    int64_t err = dx + dy;
    for (;;) {
        if (x0 >= 0 && x0 < img->w && y0 >= 0 && y0 < img->h) {
            uint8_t* dp = img->data + ((size_t)y0 * (size_t)img->w + (size_t)x0) * 4u;
            np_img_blend_px(dp, cr, cg, cb, ca);
        }
        if (x0 == x1 && y0 == y1) break;
        int64_t e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void np_img_draw_circle(void* h, int64_t cx, int64_t cy, int64_t radius, int64_t filled,
                        int64_t r, int64_t g, int64_t b, int64_t a) {
    NpImage* img = (NpImage*)h;
    if (!img || !img->data || radius < 0) return;
    uint8_t cr = np_clamp_u8((int)r), cg = np_clamp_u8((int)g);
    uint8_t cb = np_clamp_u8((int)b), ca = np_clamp_u8((int)a);
    int64_t r2 = radius * radius;
    int64_t inner2 = (radius > 1) ? (radius - 1) * (radius - 1) : 0;
    int64_t y0 = cy - radius < 0 ? 0 : cy - radius;
    int64_t y1 = cy + radius >= img->h ? img->h - 1 : cy + radius;
    int64_t x0 = cx - radius < 0 ? 0 : cx - radius;
    int64_t x1 = cx + radius >= img->w ? img->w - 1 : cx + radius;
    for (int64_t py = y0; py <= y1; ++py) {
        int64_t dy = py - cy;
        for (int64_t px = x0; px <= x1; ++px) {
            int64_t dx = px - cx;
            int64_t d2 = dx * dx + dy * dy;
            if (filled ? (d2 <= r2) : (d2 <= r2 && d2 >= inner2)) {
                uint8_t* dp = img->data + ((size_t)py * (size_t)img->w + (size_t)px) * 4u;
                np_img_blend_px(dp, cr, cg, cb, ca);
            }
        }
    }
}

/* =========================================================================
 * Platform Codec Layer: Windows WIC vs POSIX BMP/PPM
 * ========================================================================= */

#ifdef _WIN32

static wchar_t* np_img_u8_to_w(const char* s) {
    if (!s) return NULL;
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t* w = (wchar_t*)malloc((size_t)n * sizeof(wchar_t));
    if (!w) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

static void np_img_ensure_com(void) {
    static int inited = 0;
    if (!inited) {
        CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
        inited = 1;
    }
}

void* np_img_open(const char* path) {
    if (!path || !path[0]) return NULL;
    np_img_ensure_com();
    wchar_t* wpath = np_img_u8_to_w(path);
    if (!wpath) return NULL;

    IWICImagingFactory* factory = NULL;
    IWICBitmapDecoder* decoder = NULL;
    IWICBitmapFrameDecode* frame = NULL;
    IWICFormatConverter* conv = NULL;
    NpImage* img = NULL;

    HRESULT hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
                                  &IID_IWICImagingFactory, (void**)&factory);
    if (SUCCEEDED(hr)) {
        hr = IWICImagingFactory_CreateDecoderFromFilename(
            factory, wpath, NULL, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder);
    }
    if (SUCCEEDED(hr)) {
        hr = IWICBitmapDecoder_GetFrame(decoder, 0, &frame);
    }
    if (SUCCEEDED(hr)) {
        hr = IWICImagingFactory_CreateFormatConverter(factory, &conv);
    }
    if (SUCCEEDED(hr)) {
        hr = IWICFormatConverter_Initialize(
            conv, (IWICBitmapSource*)frame, &GUID_WICPixelFormat32bppRGBA,
            WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom);
    }
    if (SUCCEEDED(hr)) {
        UINT w = 0, h = 0;
        hr = IWICBitmapSource_GetSize((IWICBitmapSource*)conv, &w, &h);
        if (SUCCEEDED(hr) && w > 0 && h > 0) {
            img = np_img_alloc_raw((int32_t)w, (int32_t)h);
            if (img) {
                UINT stride = w * 4u;
                hr = IWICBitmapSource_CopyPixels((IWICBitmapSource*)conv, NULL, stride, stride * h, img->data);
                if (FAILED(hr)) {
                    np_img_free(img);
                    img = NULL;
                }
            }
        }
    }

    if (conv)    IWICFormatConverter_Release(conv);
    if (frame)   IWICBitmapFrameDecode_Release(frame);
    if (decoder) IWICBitmapDecoder_Release(decoder);
    if (factory) IWICImagingFactory_Release(factory);
    free(wpath);
    return (void*)img;
}

static int np_img_ext_eq(const char* path, const char* ext) {
    size_t pl = strlen(path), el = strlen(ext);
    if (pl < el) return 0;
    const char* s = path + (pl - el);
    for (size_t i = 0; i < el; ++i) {
        if (tolower((unsigned char)s[i]) != tolower((unsigned char)ext[i])) return 0;
    }
    return 1;
}

int64_t np_img_save(void* h, const char* path, int64_t quality) {
    NpImage* img = (NpImage*)h;
    if (!img || !img->data || !path || !path[0]) return 0;
    np_img_ensure_com();
    wchar_t* wpath = np_img_u8_to_w(path);
    if (!wpath) return 0;

    int is_jpg = np_img_ext_eq(path, ".jpg") || np_img_ext_eq(path, ".jpeg");
    const GUID* fmt_guid = &GUID_ContainerFormatPng;
    if (is_jpg) fmt_guid = &GUID_ContainerFormatJpeg;
    else if (np_img_ext_eq(path, ".bmp")) fmt_guid = &GUID_ContainerFormatBmp;
    else if (np_img_ext_eq(path, ".gif")) fmt_guid = &GUID_ContainerFormatGif;
    else if (np_img_ext_eq(path, ".tif") || np_img_ext_eq(path, ".tiff")) fmt_guid = &GUID_ContainerFormatTiff;

    IWICImagingFactory* factory = NULL;
    IWICStream* stream = NULL;
    IWICBitmapEncoder* encoder = NULL;
    IWICBitmapFrameEncode* frame = NULL;
    IPropertyBag2* props = NULL;
    uint8_t* buf = NULL;
    int ok = 0;

    HRESULT hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
                                  &IID_IWICImagingFactory, (void**)&factory);
    if (SUCCEEDED(hr)) hr = IWICImagingFactory_CreateStream(factory, &stream);
    if (SUCCEEDED(hr)) hr = IWICStream_InitializeFromFilename(stream, wpath, GENERIC_WRITE);
    if (SUCCEEDED(hr)) hr = IWICImagingFactory_CreateEncoder(factory, fmt_guid, NULL, &encoder);
    if (SUCCEEDED(hr)) hr = IWICBitmapEncoder_Initialize(encoder, (IStream*)stream, WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr)) hr = IWICBitmapEncoder_CreateNewFrame(encoder, &frame, &props);
    if (SUCCEEDED(hr) && is_jpg && props) {
        int q = (int)(quality < 1 ? 1 : (quality > 100 ? 100 : quality));
        PROPBAG2 opt;
        memset(&opt, 0, sizeof(opt));
        opt.pstrName = L"ImageQuality";
        VARIANT val;
        memset(&val, 0, sizeof(val));
        val.vt = VT_R4;
        val.fltVal = (float)q / 100.0f;
        IPropertyBag2_Write(props, 1, &opt, &val);
    }
    if (SUCCEEDED(hr)) hr = IWICBitmapFrameEncode_Initialize(frame, props);
    if (SUCCEEDED(hr)) hr = IWICBitmapFrameEncode_SetSize(frame, (UINT)img->w, (UINT)img->h);
    if (SUCCEEDED(hr)) {
        WICPixelFormatGUID pf = is_jpg ? GUID_WICPixelFormat24bppBGR : GUID_WICPixelFormat32bppBGRA;
        hr = IWICBitmapFrameEncode_SetPixelFormat(frame, &pf);
        if (SUCCEEDED(hr)) {
            UINT bpp = is_jpg ? 3u : 4u;
            UINT stride = (UINT)img->w * bpp;
            size_t total = (size_t)stride * (size_t)img->h;
            buf = (uint8_t*)malloc(total);
            if (buf) {
                size_t count = (size_t)img->w * (size_t)img->h;
                const uint8_t* sp = img->data;
                uint8_t* dp = buf;
                if (is_jpg) {
                    for (size_t i = 0; i < count; ++i) {
                        dp[0] = sp[2]; dp[1] = sp[1]; dp[2] = sp[0];
                        sp += 4; dp += 3;
                    }
                } else {
                    for (size_t i = 0; i < count; ++i) {
                        dp[0] = sp[2]; dp[1] = sp[1]; dp[2] = sp[0]; dp[3] = sp[3];
                        sp += 4; dp += 4;
                    }
                }
                hr = IWICBitmapFrameEncode_WritePixels(frame, (UINT)img->h, stride, (UINT)total, buf);
            } else {
                hr = E_OUTOFMEMORY;
            }
        }
    }
    if (SUCCEEDED(hr)) hr = IWICBitmapFrameEncode_Commit(frame);
    if (SUCCEEDED(hr)) hr = IWICBitmapEncoder_Commit(encoder);
    if (SUCCEEDED(hr)) ok = 1;

    free(buf);
    if (props)   IPropertyBag2_Release(props);
    if (frame)   IWICBitmapFrameEncode_Release(frame);
    if (encoder) IWICBitmapEncoder_Release(encoder);
    if (stream)  IWICStream_Release(stream);
    if (factory) IWICImagingFactory_Release(factory);
    free(wpath);
    return ok ? 1 : 0;
}

void* np_img_to_hbitmap(void* h) {
    NpImage* img = (NpImage*)h;
    if (!img || !img->data || img->w <= 0 || img->h <= 0) return NULL;
    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = img->w;
    bi.bmiHeader.biHeight = -img->h; /* top-down */
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = NULL;
    HBITMAP hbmp = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!hbmp || !bits) return NULL;
    uint8_t* dp = (uint8_t*)bits;
    const uint8_t* sp = img->data;
    size_t count = (size_t)img->w * (size_t)img->h;
    for (size_t i = 0; i < count; ++i) {
        unsigned int a = sp[3];
        dp[0] = (uint8_t)((sp[2] * a + 127u) / 255u);
        dp[1] = (uint8_t)((sp[1] * a + 127u) / 255u);
        dp[2] = (uint8_t)((sp[0] * a + 127u) / 255u);
        dp[3] = (uint8_t)a;
        sp += 4; dp += 4;
    }
    return (void*)hbmp;
}


void np_img_draw_text(void* h, int64_t x, int64_t y, const char* text, const char* font_name,
                      int64_t pt_size, int64_t r, int64_t g, int64_t b, int64_t a) {
    NpImage* img = (NpImage*)h;
    if (!img || !img->data || !text || !text[0]) return;
    wchar_t* wtxt = np_img_u8_to_w(text);
    wchar_t* wfont = np_img_u8_to_w((font_name && font_name[0]) ? font_name : "Segoe UI");
    if (!wtxt || !wfont) { free(wtxt); free(wfont); return; }

    int sz = (int)(pt_size > 0 ? pt_size : 18);
    HDC sc = GetDC(NULL);
    HDC mdc = CreateCompatibleDC(sc);
    HFONT hf = CreateFontW(-sz, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, wfont);
    HFONT oldf = hf ? (HFONT)SelectObject(mdc, hf) : NULL;
    RECT mr = { 0, 0, 0, 0 };
    DrawTextW(mdc, wtxt, -1, &mr, DT_CALCRECT | DT_NOPREFIX);
    int tw = (int)(mr.right - mr.left) + 4;
    int th = (int)(mr.bottom - mr.top) + 4;
    if (tw > 0 && th > 0 && tw <= 8192 && th <= 4096) {
        BITMAPINFO bi;
        memset(&bi, 0, sizeof(bi));
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = tw;
        bi.bmiHeader.biHeight = -th;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = NULL;
        HBITMAP dib = CreateDIBSection(mdc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
        if (dib && bits) {
            HBITMAP oldb = (HBITMAP)SelectObject(mdc, dib);
            memset(bits, 0, (size_t)tw * (size_t)th * 4u);
            SetBkMode(mdc, TRANSPARENT);
            SetTextColor(mdc, RGB(255, 255, 255));
            RECT dr = { 0, 0, tw, th };
            DrawTextW(mdc, wtxt, -1, &dr, DT_LEFT | DT_TOP | DT_NOPREFIX);
            GdiFlush();
            uint8_t cr = np_clamp_u8((int)r), cg = np_clamp_u8((int)g);
            uint8_t cb = np_clamp_u8((int)b), ca = np_clamp_u8((int)a);
            const uint8_t* mpx = (const uint8_t*)bits;
            for (int ty = 0; ty < th; ++ty) {
                int64_t dy = y + ty;
                if (dy < 0 || dy >= img->h) continue;
                for (int tx = 0; tx < tw; ++tx) {
                    int64_t dx = x + tx;
                    if (dx < 0 || dx >= img->w) continue;
                    const uint8_t* mp = mpx + ((size_t)ty * (size_t)tw + (size_t)tx) * 4u;
                    unsigned int cov = mp[1]; /* white-on-black green channel coverage */
                    if (cov > 0) {
                        uint8_t sa = (uint8_t)((cov * ca + 127u) / 255u);
                        uint8_t* dp = img->data + ((size_t)dy * (size_t)img->w + (size_t)dx) * 4u;
                        np_img_blend_px(dp, cr, cg, cb, sa);
                    }
                }
            }
            SelectObject(mdc, oldb);
            DeleteObject(dib);
        }
    }
    if (oldf) SelectObject(mdc, oldf);
    if (hf) DeleteObject(hf);
    DeleteDC(mdc);
    ReleaseDC(NULL, sc);
    free(wtxt);
    free(wfont);
}

void* np_img_open_hex(const char* hex_str) {
    size_t len = 0;
    uint8_t* raw = np_hex_to_buf(hex_str, &len);
    if (!raw || len == 0) { free(raw); return NULL; }
    np_img_ensure_com();
    IWICImagingFactory* factory = NULL;
    IWICStream* stream = NULL;
    IWICBitmapDecoder* decoder = NULL;
    IWICBitmapFrameDecode* frame = NULL;
    IWICFormatConverter* conv = NULL;
    NpImage* img = NULL;

    HRESULT hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
                                  &IID_IWICImagingFactory, (void**)&factory);
    if (SUCCEEDED(hr)) hr = IWICImagingFactory_CreateStream(factory, &stream);
    if (SUCCEEDED(hr)) hr = IWICStream_InitializeFromMemory(stream, raw, (DWORD)len);
    if (SUCCEEDED(hr)) hr = IWICImagingFactory_CreateDecoderFromStream(
        factory, (IStream*)stream, NULL, WICDecodeMetadataCacheOnLoad, &decoder);
    if (SUCCEEDED(hr)) hr = IWICBitmapDecoder_GetFrame(decoder, 0, &frame);
    if (SUCCEEDED(hr)) hr = IWICImagingFactory_CreateFormatConverter(factory, &conv);
    if (SUCCEEDED(hr)) hr = IWICFormatConverter_Initialize(
        conv, (IWICBitmapSource*)frame, &GUID_WICPixelFormat32bppRGBA,
        WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom);
    if (SUCCEEDED(hr)) {
        UINT w = 0, h = 0;
        hr = IWICBitmapSource_GetSize((IWICBitmapSource*)conv, &w, &h);
        if (SUCCEEDED(hr) && w > 0 && h > 0) {
            img = np_img_alloc_raw((int32_t)w, (int32_t)h);
            if (img) {
                UINT stride = w * 4u;
                hr = IWICBitmapSource_CopyPixels((IWICBitmapSource*)conv, NULL, stride, stride * h, img->data);
                if (FAILED(hr)) { np_img_free(img); img = NULL; }
            }
        }
    }
    if (conv)    IWICFormatConverter_Release(conv);
    if (frame)   IWICBitmapFrameDecode_Release(frame);
    if (decoder) IWICBitmapDecoder_Release(decoder);
    if (stream)  IWICStream_Release(stream);
    if (factory) IWICImagingFactory_Release(factory);
    free(raw);
    return (void*)img;
}

char* np_img_save_hex(void* h, const char* fmt, int64_t quality) {
    NpImage* img = (NpImage*)h;
    if (!img || !img->data) return np_strdup_gc("");
    np_img_ensure_com();
    int is_jpg = (fmt && (_stricmp(fmt, "jpg") == 0 || _stricmp(fmt, "jpeg") == 0));
    const GUID* fmt_guid = &GUID_ContainerFormatPng;
    if (is_jpg) fmt_guid = &GUID_ContainerFormatJpeg;
    else if (fmt && _stricmp(fmt, "bmp") == 0) fmt_guid = &GUID_ContainerFormatBmp;
    else if (fmt && _stricmp(fmt, "gif") == 0) fmt_guid = &GUID_ContainerFormatGif;

    IWICImagingFactory* factory = NULL;
    IStream* mem_stream = NULL;
    IWICBitmapEncoder* encoder = NULL;
    IWICBitmapFrameEncode* frame = NULL;
    IPropertyBag2* props = NULL;
    uint8_t* buf = NULL;
    char* out_hex = NULL;

    HRESULT hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
                                  &IID_IWICImagingFactory, (void**)&factory);
    if (SUCCEEDED(hr)) hr = CreateStreamOnHGlobal(NULL, TRUE, &mem_stream);
    if (SUCCEEDED(hr)) hr = IWICImagingFactory_CreateEncoder(factory, fmt_guid, NULL, &encoder);
    if (SUCCEEDED(hr)) hr = IWICBitmapEncoder_Initialize(encoder, mem_stream, WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr)) hr = IWICBitmapEncoder_CreateNewFrame(encoder, &frame, &props);
    if (SUCCEEDED(hr) && is_jpg && props) {
        int q = (int)(quality < 1 ? 1 : (quality > 100 ? 100 : quality));
        PROPBAG2 opt; memset(&opt, 0, sizeof(opt)); opt.pstrName = L"ImageQuality";
        VARIANT val; memset(&val, 0, sizeof(val)); val.vt = VT_R4; val.fltVal = (float)q / 100.0f;
        IPropertyBag2_Write(props, 1, &opt, &val);
    }
    if (SUCCEEDED(hr)) hr = IWICBitmapFrameEncode_Initialize(frame, props);
    if (SUCCEEDED(hr)) hr = IWICBitmapFrameEncode_SetSize(frame, (UINT)img->w, (UINT)img->h);
    if (SUCCEEDED(hr)) {
        WICPixelFormatGUID pf = is_jpg ? GUID_WICPixelFormat24bppBGR : GUID_WICPixelFormat32bppBGRA;
        hr = IWICBitmapFrameEncode_SetPixelFormat(frame, &pf);
        if (SUCCEEDED(hr)) {
            UINT bpp = is_jpg ? 3u : 4u;
            UINT stride = (UINT)img->w * bpp;
            size_t total = (size_t)stride * (size_t)img->h;
            buf = (uint8_t*)malloc(total);
            if (buf) {
                size_t count = (size_t)img->w * (size_t)img->h;
                const uint8_t* sp = img->data; uint8_t* dp = buf;
                if (is_jpg) {
                    for (size_t i = 0; i < count; ++i) { dp[0]=sp[2]; dp[1]=sp[1]; dp[2]=sp[0]; sp+=4; dp+=3; }
                } else {
                    for (size_t i = 0; i < count; ++i) { dp[0]=sp[2]; dp[1]=sp[1]; dp[2]=sp[0]; dp[3]=sp[3]; sp+=4; dp+=4; }
                }
                hr = IWICBitmapFrameEncode_WritePixels(frame, (UINT)img->h, stride, (UINT)total, buf);
            } else hr = E_OUTOFMEMORY;
        }
    }
    if (SUCCEEDED(hr)) hr = IWICBitmapFrameEncode_Commit(frame);
    if (SUCCEEDED(hr)) hr = IWICBitmapEncoder_Commit(encoder);
    if (SUCCEEDED(hr)) {
        HGLOBAL hg = NULL;
        if (SUCCEEDED(GetHGlobalFromStream(mem_stream, &hg)) && hg) {
            SIZE_T gsz = GlobalSize(hg);
            const uint8_t* ptr = (const uint8_t*)GlobalLock(hg);
            if (ptr && gsz > 0) out_hex = np_buf_to_hex_gc(ptr, (size_t)gsz);
            if (ptr) GlobalUnlock(hg);
        }
    }
    free(buf);
    if (props)      IPropertyBag2_Release(props);
    if (frame)      IWICBitmapFrameEncode_Release(frame);
    if (encoder)    IWICBitmapEncoder_Release(encoder);
    if (mem_stream) IStream_Release(mem_stream);
    if (factory)    IWICImagingFactory_Release(factory);
    return out_hex ? out_hex : np_strdup_gc("");
}

void* np_img_to_preview_hbitmap(void* h) {
    NpImage* img = (NpImage*)h;
    if (!img || !img->data || img->w <= 0 || img->h <= 0) return NULL;
    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = img->w;
    bi.bmiHeader.biHeight = -img->h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = NULL;
    HBITMAP hbmp = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!hbmp || !bits) return NULL;
    uint8_t* dp = (uint8_t*)bits;
    const uint8_t* sp = img->data;
    for (int32_t y = 0; y < img->h; ++y) {
        for (int32_t x = 0; x < img->w; ++x) {
            uint8_t chk = (((x / 8) + (y / 8)) & 1) ? 58 : 74;
            unsigned int a = sp[3];
            unsigned int inv = 255u - a;
            dp[0] = (uint8_t)((sp[2] * a + chk * inv + 127u) / 255u);
            dp[1] = (uint8_t)((sp[1] * a + chk * inv + 127u) / 255u);
            dp[2] = (uint8_t)((sp[0] * a + chk * inv + 127u) / 255u);
            dp[3] = 255;
            sp += 4; dp += 4;
        }
    }
    return (void*)hbmp;
}

#else
/* ---- POSIX Fallback: Uncompressed 24/32-bit BMP + Binary PPM (P6) ---- */

static uint16_t np_rd16(const uint8_t* p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static uint32_t np_rd32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void np_wr16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)(v & 0xFF); p[1] = (uint8_t)(v >> 8); }
static void np_wr32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF); p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF); p[3] = (uint8_t)((v >> 24) & 0xFF);
}

void* np_img_open(const char* path) {
    if (!path || !path[0]) return NULL;
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t hdr[54];
    size_t nr = fread(hdr, 1, 54, f);
    if (nr >= 54 && hdr[0] == 'B' && hdr[1] == 'M') {
        uint32_t off = np_rd32(hdr + 10);
        int32_t w = (int32_t)np_rd32(hdr + 18);
        int32_t h_raw = (int32_t)np_rd32(hdr + 22);
        int top_down = (h_raw < 0);
        int32_t h = top_down ? -h_raw : h_raw;
        uint16_t bpp = np_rd16(hdr + 28);
        if ((bpp != 24 && bpp != 32) || w <= 0 || h <= 0) { fclose(f); return NULL; }
        NpImage* img = np_img_alloc_raw(w, h);
        if (!img) { fclose(f); return NULL; }
        fseek(f, (long)off, SEEK_SET);
        size_t stride = (((size_t)w * (bpp / 8u)) + 3u) & ~3u;
        uint8_t* row = (uint8_t*)malloc(stride);
        if (!row) { np_img_free(img); fclose(f); return NULL; }
        for (int32_t y = 0; y < h; ++y) {
            if (fread(row, 1, stride, f) != stride) break;
            int32_t dy = top_down ? y : (h - 1 - y);
            uint8_t* dp = img->data + (size_t)dy * (size_t)w * 4u;
            for (int32_t x = 0; x < w; ++x) {
                const uint8_t* sp = row + (size_t)x * (bpp / 8u);
                dp[0] = sp[2]; dp[1] = sp[1]; dp[2] = sp[0];
                dp[3] = (bpp == 32) ? sp[3] : 255;
                dp += 4;
            }
        }
        free(row);
        fclose(f);
        return (void*)img;
    }
    fclose(f);
    return NULL;
}

int64_t np_img_save(void* h, const char* path, int64_t quality) {
    (void)quality;
    NpImage* img = (NpImage*)h;
    if (!img || !img->data || !path || !path[0]) return 0;
    FILE* f = fopen(path, "wb");
    if (!f) return 0;
    /* Write 32-bit BGRA BMP (top-down) */
    uint32_t pixel_bytes = (uint32_t)img->w * (uint32_t)img->h * 4u;
    uint8_t hdr[54];
    memset(hdr, 0, sizeof(hdr));
    hdr[0] = 'B'; hdr[1] = 'M';
    np_wr32(hdr + 2, 54u + pixel_bytes);
    np_wr32(hdr + 10, 54u);
    np_wr32(hdr + 14, 40u);
    np_wr32(hdr + 18, (uint32_t)img->w);
    np_wr32(hdr + 22, (uint32_t)(-img->h));
    np_wr16(hdr + 26, 1u);
    np_wr16(hdr + 28, 32u);
    np_wr32(hdr + 34, pixel_bytes);
    fwrite(hdr, 1, 54, f);
    size_t count = (size_t)img->w * (size_t)img->h;
    const uint8_t* sp = img->data;
    for (size_t i = 0; i < count; ++i) {
        uint8_t bgra[4] = { sp[2], sp[1], sp[0], sp[3] };
        fwrite(bgra, 1, 4, f);
        sp += 4;
    }
    fclose(f);
    return 1;
}

void* np_img_to_hbitmap(void* h) { (void)h; return NULL; }

void np_img_draw_text(void* h, int64_t x, int64_t y, const char* text, const char* font_name,
                      int64_t pt_size, int64_t r, int64_t g, int64_t b, int64_t a) {
    (void)h;(void)x;(void)y;(void)text;(void)font_name;(void)pt_size;(void)r;(void)g;(void)b;(void)a;
}

void* np_img_open_hex(const char* hex_str) {
    size_t len = 0;
    uint8_t* raw = np_hex_to_buf(hex_str, &len);
    if (!raw || len < 54 || raw[0] != 'B' || raw[1] != 'M') { free(raw); return NULL; }
    uint32_t off = np_rd32(raw + 10);
    int32_t w = (int32_t)np_rd32(raw + 18);
    int32_t h_raw = (int32_t)np_rd32(raw + 22);
    int top_down = (h_raw < 0);
    int32_t h = top_down ? -h_raw : h_raw;
    uint16_t bpp = np_rd16(raw + 28);
    if ((bpp != 24 && bpp != 32) || w <= 0 || h <= 0) { free(raw); return NULL; }
    NpImage* img = np_img_alloc_raw(w, h);
    if (!img) { free(raw); return NULL; }
    size_t stride = (((size_t)w * (bpp / 8u)) + 3u) & ~3u;
    for (int32_t y = 0; y < h; ++y) {
        size_t pos = (size_t)off + (size_t)y * stride;
        if (pos + stride > len) break;
        int32_t dy = top_down ? y : (h - 1 - y);
        uint8_t* dp = img->data + (size_t)dy * (size_t)w * 4u;
        for (int32_t x = 0; x < w; ++x) {
            const uint8_t* sp = raw + pos + (size_t)x * (bpp / 8u);
            dp[0] = sp[2]; dp[1] = sp[1]; dp[2] = sp[0];
            dp[3] = (bpp == 32) ? sp[3] : 255;
            dp += 4;
        }
    }
    free(raw);
    return (void*)img;
}

char* np_img_save_hex(void* h, const char* fmt, int64_t quality) {
    (void)fmt; (void)quality;
    NpImage* img = (NpImage*)h;
    if (!img || !img->data) return np_strdup_gc("");
    uint32_t pbytes = (uint32_t)img->w * (uint32_t)img->h * 4u;
    size_t total = 54u + (size_t)pbytes;
    uint8_t* buf = (uint8_t*)calloc(1, total);
    if (!buf) return np_strdup_gc("");
    buf[0] = 'B'; buf[1] = 'M';
    np_wr32(buf + 2, (uint32_t)total);
    np_wr32(buf + 10, 54u);
    np_wr32(buf + 14, 40u);
    np_wr32(buf + 18, (uint32_t)img->w);
    np_wr32(buf + 22, (uint32_t)(-img->h));
    np_wr16(buf + 26, 1u);
    np_wr16(buf + 28, 32u);
    np_wr32(buf + 34, pbytes);
    size_t count = (size_t)img->w * (size_t)img->h;
    const uint8_t* sp = img->data; uint8_t* dp = buf + 54;
    for (size_t i = 0; i < count; ++i) {
        dp[0] = sp[2]; dp[1] = sp[1]; dp[2] = sp[0]; dp[3] = sp[3];
        sp += 4; dp += 4;
    }
    char* out = np_buf_to_hex_gc(buf, total);
    free(buf);
    return out;
}

void* np_img_to_preview_hbitmap(void* h) { (void)h; return NULL; }

#endif
