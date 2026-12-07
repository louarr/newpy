/* =========================================================================
 * NewPy Runtime: Native Terminal UI Engine (std/tui)
 *
 *   - Double-buffered cell grid with minimal diff rendering (only changed
 *     cells are emitted) wrapped in synchronized-output escapes (no flicker)
 *   - Interned SGR style table (16-color, 256-color, TrueColor, attributes)
 *   - Unicode-aware: UTF-8 decoding, East Asian wide characters (2 cells),
 *     zero-width combining marks, wide-char overwrite repair
 *   - Clipping rectangle, native box drawing (single/double/rounded/heavy),
 *     region fill & restyle, hardware cursor placement
 *   - Input: keys with ctrl/alt/shift modifiers, function keys, UTF-16
 *     surrogate pairs, mouse down/up/drag/move/wheel/dblclick, resize
 *   - Windows Console / Windows Terminal (VT + ReadConsoleInputW) and
 *     POSIX terminals (termios + select + SGR 1006 mouse + SIGWINCH)
 * ========================================================================= */

#define _CRT_SECURE_NO_WARNINGS
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void (*NpGcFinalizer)(void* payload);
extern void* np_alloc(int64_t bytes);
extern void* np_alloc_finalizable(int64_t bytes, NpGcFinalizer finalizer);
extern void np_gc_set_finalizer(void* payload, NpGcFinalizer finalizer);

static char* tui_strndup_gc(const char* s, size_t n) {
    char* out = (char*)np_alloc((int64_t)(n + 1));
    if (n > 0 && s) memcpy(out, s, n);
    out[n] = '\0';
    return out;
}

static char* tui_strdup_gc(const char* s) {
    if (!s) s = "";
    return tui_strndup_gc(s, strlen(s));
}

static char* tui_strdup_c(const char* s) {
    if (!s) s = "";
    size_t n = strlen(s);
    char* out = (char*)malloc(n + 1);
    if (out) { memcpy(out, s, n); out[n] = '\0'; }
    return out;
}

static void tui_out(const char* s, size_t n); /* platform specific */

/* =========================================================================
 * Growable String Builder
 * ========================================================================= */
typedef struct {
    char* p;
    size_t n;
    size_t cap;
} TuiSb;

static int sb_reserve(TuiSb* sb, size_t extra) {
    if (sb->n + extra + 1 <= sb->cap) return 1;
    size_t nc = sb->cap ? sb->cap * 2 : 4096;
    while (nc < sb->n + extra + 1) nc *= 2;
    char* np = (char*)realloc(sb->p, nc);
    if (!np) return 0;
    sb->p = np;
    sb->cap = nc;
    return 1;
}

static void sb_put(TuiSb* sb, const char* d, size_t n) {
    if (n == 0 || !sb_reserve(sb, n)) return;
    memcpy(sb->p + sb->n, d, n);
    sb->n += n;
    sb->p[sb->n] = '\0';
}

static void sb_puts(TuiSb* sb, const char* d) {
    sb_put(sb, d, strlen(d));
}

/* =========================================================================
 * UTF-8 & Display Width
 * ========================================================================= */
static uint32_t tui_utf8_next(const char** ps) {
    const unsigned char* s = (const unsigned char*)*ps;
    uint32_t c = s[0];
    if (c < 0x80) { *ps += 1; return c; }
    int n;
    uint32_t cp;
    if ((c & 0xE0) == 0xC0) { n = 1; cp = c & 0x1F; }
    else if ((c & 0xF0) == 0xE0) { n = 2; cp = c & 0x0F; }
    else if ((c & 0xF8) == 0xF0) { n = 3; cp = c & 0x07; }
    else { *ps += 1; return 0xFFFD; }
    for (int i = 1; i <= n; ++i) {
        if ((s[i] & 0xC0) != 0x80) { *ps += i; return 0xFFFD; }
        cp = (cp << 6) | (uint32_t)(s[i] & 0x3F);
    }
    *ps += n + 1;
    return cp;
}

static int tui_utf8_encode(uint32_t cp, char* out) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    if (cp > 0x10FFFF) cp = 0xFFFD;
    if (cp == 0xFFFD) {
        out[0] = (char)0xEF; out[1] = (char)0xBF; out[2] = (char)0xBD;
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

static int tui_is_control(uint32_t cp) {
    return cp < 32 || (cp >= 0x7F && cp < 0xA0);
}

static int tui_cp_width(uint32_t cp) {
    if (tui_is_control(cp)) return 1;
    if ((cp >= 0x0300 && cp <= 0x036F) || (cp >= 0x0483 && cp <= 0x0489) ||
        (cp >= 0x0591 && cp <= 0x05BD) || (cp >= 0x0610 && cp <= 0x061A) ||
        (cp >= 0x064B && cp <= 0x065F) || (cp >= 0x1AB0 && cp <= 0x1AFF) ||
        (cp >= 0x1DC0 && cp <= 0x1DFF) || (cp >= 0x200B && cp <= 0x200F) ||
        (cp >= 0x20D0 && cp <= 0x20FF) || (cp >= 0xFE00 && cp <= 0xFE0F) ||
        (cp >= 0xFE20 && cp <= 0xFE2F) || cp == 0x2060 || cp == 0xFEFF ||
        (cp >= 0xE0100 && cp <= 0xE01EF)) {
        return 0;
    }
    if ((cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x231A && cp <= 0x231B) ||
        (cp >= 0x2329 && cp <= 0x232A) || (cp >= 0x23E9 && cp <= 0x23EC) ||
        cp == 0x23F0 || cp == 0x23F3 || (cp >= 0x25FD && cp <= 0x25FE) ||
        (cp >= 0x2614 && cp <= 0x2615) || (cp >= 0x2648 && cp <= 0x2653) ||
        cp == 0x267F || cp == 0x2693 || cp == 0x26A1 || (cp >= 0x26AA && cp <= 0x26AB) ||
        (cp >= 0x26BD && cp <= 0x26BE) || (cp >= 0x26C4 && cp <= 0x26C5) ||
        cp == 0x26CE || cp == 0x26D4 || cp == 0x26EA || (cp >= 0x26F2 && cp <= 0x26F3) ||
        cp == 0x26F5 || cp == 0x26FA || cp == 0x26FD || cp == 0x2705 ||
        (cp >= 0x270A && cp <= 0x270B) || cp == 0x2728 || cp == 0x274C ||
        cp == 0x274E || (cp >= 0x2753 && cp <= 0x2755) || cp == 0x2757 ||
        (cp >= 0x2795 && cp <= 0x2797) || cp == 0x27B0 || cp == 0x27BF ||
        (cp >= 0x2B1B && cp <= 0x2B1C) || cp == 0x2B50 || cp == 0x2B55 ||
        (cp >= 0x2E80 && cp <= 0x303E) || (cp >= 0x3041 && cp <= 0x33FF) ||
        (cp >= 0x3400 && cp <= 0x4DBF) || (cp >= 0x4E00 && cp <= 0x9FFF) ||
        (cp >= 0xA000 && cp <= 0xA4CF) || (cp >= 0xA960 && cp <= 0xA97F) ||
        (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF) ||
        (cp >= 0xFE10 && cp <= 0xFE19) || (cp >= 0xFE30 && cp <= 0xFE6F) ||
        (cp >= 0xFF00 && cp <= 0xFF60) || (cp >= 0xFFE0 && cp <= 0xFFE6) ||
        (cp >= 0x1F004 && cp <= 0x1F004) || cp == 0x1F0CF || cp == 0x1F18E ||
        (cp >= 0x1F191 && cp <= 0x1F19A) || (cp >= 0x1F200 && cp <= 0x1F251) ||
        (cp >= 0x1F300 && cp <= 0x1F64F) || (cp >= 0x1F680 && cp <= 0x1F6FF) ||
        (cp >= 0x1F7E0 && cp <= 0x1F7EB) || (cp >= 0x1F900 && cp <= 0x1F9FF) ||
        (cp >= 0x1FA70 && cp <= 0x1FAFF) || (cp >= 0x20000 && cp <= 0x3FFFD)) {
        return 2;
    }
    return 1;
}

int64_t np_tui_str_width(const char* s) {
    if (!s) return 0;
    int64_t w = 0;
    const char* p = s;
    while (*p) w += tui_cp_width(tui_utf8_next(&p));
    return w;
}

int64_t np_tui_str_cp_len(const char* s) {
    if (!s) return 0;
    int64_t n = 0;
    const char* p = s;
    while (*p) { tui_utf8_next(&p); n++; }
    return n;
}

char* np_tui_str_cp_slice(const char* s, int64_t a, int64_t b) {
    if (!s) return tui_strdup_gc("");
    int64_t n = np_tui_str_cp_len(s);
    if (a < 0) a = 0;
    if (b > n) b = n;
    if (b <= a) return tui_strdup_gc("");
    const char* p = s;
    int64_t idx = 0;
    const char* start = NULL;
    const char* stop = NULL;
    while (*p) {
        if (idx == a) start = p;
        if (idx == b) { stop = p; break; }
        tui_utf8_next(&p);
        idx++;
    }
    if (!start) start = p;
    if (!stop) stop = p;
    return tui_strndup_gc(start, (size_t)(stop - start));
}

char* np_tui_str_fit(const char* s, int64_t max_w, int64_t ellipsis) {
    if (!s || max_w <= 0) return tui_strdup_gc("");
    if (np_tui_str_width(s) <= max_w) return tui_strdup_gc(s);
    int64_t budget = (ellipsis && max_w >= 2) ? max_w - 1 : max_w;
    const char* p = s;
    int64_t acc = 0;
    while (*p) {
        const char* before = p;
        int cw = tui_cp_width(tui_utf8_next(&p));
        if (acc + cw > budget) { p = before; break; }
        acc += cw;
    }
    size_t keep = (size_t)(p - s);
    if (ellipsis && max_w >= 2) {
        char* out = (char*)np_alloc((int64_t)(keep + 4));
        memcpy(out, s, keep);
        memcpy(out + keep, "\xE2\x80\xA6", 3);
        out[keep + 3] = '\0';
        return out;
    }
    return tui_strndup_gc(s, keep);
}

char* np_tui_str_pad(const char* s, int64_t w, int64_t align) {
    if (w <= 0) return tui_strdup_gc("");
    char* fitted = np_tui_str_fit(s, w, 1);
    int64_t fw = np_tui_str_width(fitted);
    int64_t pad = w - fw;
    if (pad < 0) pad = 0;
    int64_t left = (align == 1) ? pad / 2 : (align == 2) ? pad : 0;
    int64_t right = pad - left;
    size_t flen = strlen(fitted);
    size_t total = (size_t)left + flen + (size_t)right;
    char* out = (char*)np_alloc((int64_t)(total + 1));
    memset(out, ' ', (size_t)left);
    memcpy(out + left, fitted, flen);
    memset(out + left + flen, ' ', (size_t)right);
    out[total] = '\0';
    return out;
}

/* =========================================================================
 * Interned SGR Style Table
 * ========================================================================= */
#define TUI_MAX_STYLES 65000

static char** g_styles = NULL;
static int g_style_n = 0;
static int g_style_cap = 0;
static int32_t* g_style_ht = NULL;
static int g_style_htcap = 0;

static uint32_t tui_hash(const char* s) {
    uint32_t h = 2166136261u;
    while (*s) { h ^= (unsigned char)*s++; h *= 16777619u; }
    return h;
}

static void tui_style_rehash(int ncap) {
    int32_t* nt = (int32_t*)malloc(sizeof(int32_t) * (size_t)ncap);
    if (!nt) return;
    for (int i = 0; i < ncap; ++i) nt[i] = -1;
    uint32_t mask = (uint32_t)(ncap - 1);
    for (int id = 1; id < g_style_n; ++id) {
        uint32_t h = tui_hash(g_styles[id]) & mask;
        while (nt[h] >= 0) h = (h + 1) & mask;
        nt[h] = id;
    }
    free(g_style_ht);
    g_style_ht = nt;
    g_style_htcap = ncap;
}

static uint16_t tui_style_id(const char* s) {
    if (!s || !*s) return 0;
    if (!g_styles) {
        g_style_cap = 64;
        g_styles = (char**)calloc((size_t)g_style_cap, sizeof(char*));
        if (!g_styles) return 0;
        g_styles[0] = tui_strdup_c("");
        g_style_n = 1;
        tui_style_rehash(128);
        if (!g_style_ht) return 0;
    }
    uint32_t mask = (uint32_t)(g_style_htcap - 1);
    uint32_t h = tui_hash(s) & mask;
    while (g_style_ht[h] >= 0) {
        if (strcmp(g_styles[g_style_ht[h]], s) == 0) return (uint16_t)g_style_ht[h];
        h = (h + 1) & mask;
    }
    if (g_style_n >= TUI_MAX_STYLES) return 0;
    if (g_style_n >= g_style_cap) {
        int nc = g_style_cap * 2;
        char** ns = (char**)realloc(g_styles, sizeof(char*) * (size_t)nc);
        if (!ns) return 0;
        g_styles = ns;
        g_style_cap = nc;
    }
    int id = g_style_n++;
    g_styles[id] = tui_strdup_c(s);
    g_style_ht[h] = id;
    if (g_style_n * 2 > g_style_htcap) tui_style_rehash(g_style_htcap * 2);
    return (uint16_t)id;
}

static const char* tui_style_str(uint16_t id) {
    if (!g_styles || (int)id >= g_style_n) return "";
    return g_styles[id];
}

/* =========================================================================
 * Double-Buffered Cell Grid
 * ========================================================================= */
#define TUI_DIRTY_CP 0xFFFFFFFFu

typedef struct {
    uint32_t cp;
    uint16_t style;
    uint8_t width;
    uint8_t pad;
} TuiCell;

typedef struct {
    int w, h;
    TuiCell* back;
    TuiCell* front;
    int force_full;
    int cx0, cy0, cx1, cy1;
    int cur_x, cur_y, cur_vis;
} TuiBuf;

static void tui_buf_alloc(TuiBuf* b, int w, int h) {
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    size_t n = (size_t)w * (size_t)h;
    TuiCell* back = (TuiCell*)malloc(n * sizeof(TuiCell));
    TuiCell* front = (TuiCell*)malloc(n * sizeof(TuiCell));
    if (!back || !front) { free(back); free(front); return; }
    for (size_t i = 0; i < n; ++i) {
        back[i].cp = ' '; back[i].style = 0; back[i].width = 1; back[i].pad = 0;
        front[i].cp = TUI_DIRTY_CP; front[i].style = 0; front[i].width = 1; front[i].pad = 0;
    }
    free(b->back);
    free(b->front);
    b->back = back;
    b->front = front;
    b->w = w;
    b->h = h;
    b->cx0 = 0; b->cy0 = 0; b->cx1 = w; b->cy1 = h;
    b->force_full = 1;
}

static void tui_unwide(TuiBuf* b, TuiCell* row, int x) {
    if (x < 0 || x >= b->w) return;
    if (row[x].width == 0 && x > 0 && row[x - 1].width == 2) {
        row[x - 1].cp = ' ';
        row[x - 1].width = 1;
    }
    if (row[x].width == 2 && x + 1 < b->w) {
        row[x + 1].cp = ' ';
        row[x + 1].width = 1;
    }
}

static void tui_cell_put(TuiBuf* b, int x, int y, uint32_t cp, int w, uint16_t st) {
    if (y < b->cy0 || y >= b->cy1 || x < b->cx0 || x >= b->cx1) return;
    if (w == 2 && x + 1 >= b->cx1) { cp = ' '; w = 1; }
    TuiCell* row = b->back + (size_t)y * (size_t)b->w;
    tui_unwide(b, row, x);
    if (w == 2) tui_unwide(b, row, x + 1);
    row[x].cp = cp;
    row[x].style = st;
    row[x].width = (uint8_t)w;
    if (w == 2) {
        row[x + 1].cp = 0;
        row[x + 1].style = st;
        row[x + 1].width = 0;
    }
}

static uint32_t tui_first_cp(const char* ch, int* out_w) {
    uint32_t cp = ' ';
    if (ch && *ch) {
        const char* p = ch;
        cp = tui_utf8_next(&p);
        while (tui_cp_width(cp) == 0 && *p) cp = tui_utf8_next(&p);
    }
    if (tui_is_control(cp) || tui_cp_width(cp) == 0) cp = ' ';
    *out_w = tui_cp_width(cp);
    return cp;
}

static void tui_buf_finalize(void* hb) {
    TuiBuf* b = (TuiBuf*)hb;
    if (!b) return;
    if (b->back) { free(b->back); b->back = NULL; }
    if (b->front) { free(b->front); b->front = NULL; }
    b->w = 0;
    b->h = 0;
}

void* np_tui_buf_new(int64_t w, int64_t h) {
    TuiBuf* b = (TuiBuf*)np_alloc_finalizable((int64_t)sizeof(TuiBuf), tui_buf_finalize);
    if (!b) return NULL;
    tui_buf_alloc(b, (int)w, (int)h);
    b->cur_x = -1;
    b->cur_y = -1;
    return b;
}

void np_tui_buf_free(void* hb) {
    TuiBuf* b = (TuiBuf*)hb;
    if (!b) return;
    np_gc_set_finalizer(b, NULL);
    tui_buf_finalize(b);
}

void np_tui_buf_resize(void* hb, int64_t w, int64_t h) {
    TuiBuf* b = (TuiBuf*)hb;
    if (!b || w < 1 || h < 1) return;
    if ((int)w == b->w && (int)h == b->h) return;
    tui_buf_alloc(b, (int)w, (int)h);
}

int64_t np_tui_buf_width(void* hb)  { return hb ? (int64_t)((TuiBuf*)hb)->w : 0; }
int64_t np_tui_buf_height(void* hb) { return hb ? (int64_t)((TuiBuf*)hb)->h : 0; }

void np_tui_buf_invalidate(void* hb) {
    TuiBuf* b = (TuiBuf*)hb;
    if (b) b->force_full = 1;
}

void np_tui_buf_clear(void* hb, const char* style) {
    TuiBuf* b = (TuiBuf*)hb;
    if (!b || !b->back) return;
    uint16_t st = tui_style_id(style);
    size_t n = (size_t)b->w * (size_t)b->h;
    for (size_t i = 0; i < n; ++i) {
        b->back[i].cp = ' ';
        b->back[i].style = st;
        b->back[i].width = 1;
    }
    b->cx0 = 0; b->cy0 = 0; b->cx1 = b->w; b->cy1 = b->h;
    b->cur_vis = 0;
}

void np_tui_buf_set_clip(void* hb, int64_t x, int64_t y, int64_t w, int64_t h) {
    TuiBuf* b = (TuiBuf*)hb;
    if (!b) return;
    int x0 = (int)x, y0 = (int)y, x1 = (int)(x + w), y1 = (int)(y + h);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > b->w) x1 = b->w;
    if (y1 > b->h) y1 = b->h;
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;
    b->cx0 = x0; b->cy0 = y0; b->cx1 = x1; b->cy1 = y1;
}

void np_tui_buf_reset_clip(void* hb) {
    TuiBuf* b = (TuiBuf*)hb;
    if (!b) return;
    b->cx0 = 0; b->cy0 = 0; b->cx1 = b->w; b->cy1 = b->h;
}

void np_tui_buf_set_cursor(void* hb, int64_t x, int64_t y, int64_t visible) {
    TuiBuf* b = (TuiBuf*)hb;
    if (!b) return;
    b->cur_x = (int)x;
    b->cur_y = (int)y;
    b->cur_vis = visible ? 1 : 0;
}

void np_tui_buf_set(void* hb, int64_t x, int64_t y, const char* ch, const char* style) {
    TuiBuf* b = (TuiBuf*)hb;
    if (!b) return;
    int w = 1;
    uint32_t cp = tui_first_cp(ch, &w);
    tui_cell_put(b, (int)x, (int)y, cp, w, tui_style_id(style));
}

int64_t np_tui_buf_put(void* hb, int64_t x, int64_t y, const char* text, const char* style, int64_t max_w) {
    TuiBuf* b = (TuiBuf*)hb;
    if (!b || !text) return 0;
    uint16_t st = tui_style_id(style);
    int cx = (int)x;
    int iy = (int)y;
    int64_t used = 0;
    int64_t limit = (max_w < 0) ? INT_MAX : max_w;
    const char* p = text;
    while (*p) {
        uint32_t cp = tui_utf8_next(&p);
        if (cp == '\t' || cp == '\n' || cp == '\r') cp = ' ';
        else if (tui_is_control(cp)) cp = 0xFFFD;
        int w = tui_cp_width(cp);
        if (w == 0) continue;
        if (used + w > limit) break;
        tui_cell_put(b, cx, iy, cp, w, st);
        cx += w;
        used += w;
        if (cx >= b->w && max_w < 0) break;
    }
    return used;
}

void np_tui_buf_fill(void* hb, int64_t x, int64_t y, int64_t w, int64_t h, const char* ch, const char* style) {
    TuiBuf* b = (TuiBuf*)hb;
    if (!b || w <= 0 || h <= 0) return;
    int cw = 1;
    uint32_t cp = tui_first_cp(ch, &cw);
    uint16_t st = tui_style_id(style);
    for (int64_t dy = 0; dy < h; ++dy) {
        for (int64_t dx = 0; dx + cw <= w; dx += cw) {
            tui_cell_put(b, (int)(x + dx), (int)(y + dy), cp, cw, st);
        }
        if (cw == 2 && (w % 2) == 1) {
            tui_cell_put(b, (int)(x + w - 1), (int)(y + dy), ' ', 1, st);
        }
    }
}

void np_tui_buf_restyle(void* hb, int64_t x, int64_t y, int64_t w, int64_t h, const char* style) {
    TuiBuf* b = (TuiBuf*)hb;
    if (!b || w <= 0 || h <= 0) return;
    uint16_t st = tui_style_id(style);
    for (int64_t dy = 0; dy < h; ++dy) {
        int yy = (int)(y + dy);
        if (yy < b->cy0 || yy >= b->cy1) continue;
        TuiCell* row = b->back + (size_t)yy * (size_t)b->w;
        for (int64_t dx = 0; dx < w; ++dx) {
            int xx = (int)(x + dx);
            if (xx < b->cx0 || xx >= b->cx1) continue;
            row[xx].style = st;
        }
    }
}

void np_tui_buf_box(void* hb, int64_t x, int64_t y, int64_t w, int64_t h, const char* style, int64_t kind) {
    static const uint32_t K[4][6] = {
        { 0x250C, 0x2510, 0x2514, 0x2518, 0x2500, 0x2502 },
        { 0x2554, 0x2557, 0x255A, 0x255D, 0x2550, 0x2551 },
        { 0x256D, 0x256E, 0x2570, 0x256F, 0x2500, 0x2502 },
        { 0x250F, 0x2513, 0x2517, 0x251B, 0x2501, 0x2503 }
    };
    TuiBuf* b = (TuiBuf*)hb;
    if (!b || w < 2 || h < 2) return;
    int k = (kind >= 0 && kind <= 3) ? (int)kind : 0;
    uint16_t st = tui_style_id(style);
    int ix = (int)x, iy = (int)y, iw = (int)w, ih = (int)h;
    for (int dx = 1; dx < iw - 1; ++dx) {
        tui_cell_put(b, ix + dx, iy, K[k][4], 1, st);
        tui_cell_put(b, ix + dx, iy + ih - 1, K[k][4], 1, st);
    }
    for (int dy = 1; dy < ih - 1; ++dy) {
        tui_cell_put(b, ix, iy + dy, K[k][5], 1, st);
        tui_cell_put(b, ix + iw - 1, iy + dy, K[k][5], 1, st);
    }
    tui_cell_put(b, ix, iy, K[k][0], 1, st);
    tui_cell_put(b, ix + iw - 1, iy, K[k][1], 1, st);
    tui_cell_put(b, ix, iy + ih - 1, K[k][2], 1, st);
    tui_cell_put(b, ix + iw - 1, iy + ih - 1, K[k][3], 1, st);
}

char* np_tui_buf_get(void* hb, int64_t x, int64_t y) {
    TuiBuf* b = (TuiBuf*)hb;
    if (!b || x < 0 || y < 0 || x >= b->w || y >= b->h) return tui_strdup_gc("");
    TuiCell* c = &b->back[(size_t)y * (size_t)b->w + (size_t)x];
    if (c->width == 0) return tui_strdup_gc("");
    char u8[5];
    int n = tui_utf8_encode(c->cp, u8);
    return tui_strndup_gc(u8, (size_t)n);
}

char* np_tui_buf_get_style(void* hb, int64_t x, int64_t y) {
    TuiBuf* b = (TuiBuf*)hb;
    if (!b || x < 0 || y < 0 || x >= b->w || y >= b->h) return tui_strdup_gc("");
    return tui_strdup_gc(tui_style_str(b->back[(size_t)y * (size_t)b->w + (size_t)x].style));
}

char* np_tui_buf_plain(void* hb) {
    TuiBuf* b = (TuiBuf*)hb;
    if (!b) return tui_strdup_gc("");
    TuiSb sb = { NULL, 0, 0 };
    char u8[5];
    for (int y = 0; y < b->h; ++y) {
        TuiCell* row = b->back + (size_t)y * (size_t)b->w;
        for (int x = 0; x < b->w; ++x) {
            if (row[x].width == 0) continue;
            uint32_t cp = row[x].cp;
            if (cp < 32 || cp == TUI_DIRTY_CP) cp = ' ';
            int n = tui_utf8_encode(cp, u8);
            sb_put(&sb, u8, (size_t)n);
        }
        if (y + 1 < b->h) sb_put(&sb, "\n", 1);
    }
    char* out = tui_strndup_gc(sb.p ? sb.p : "", sb.n);
    free(sb.p);
    return out;
}

static void tui_render_into(TuiBuf* b, TuiSb* sb) {
    char tmp[64];
    char u8[5];
    sb_puts(sb, "\x1b[?2026h\x1b[?25l");
    int full = b->force_full;
    if (full) sb_puts(sb, "\x1b[0m\x1b[2J");
    int cur_style = -1;
    int px = -1, py = -1;
    for (int y = 0; y < b->h; ++y) {
        TuiCell* row = b->back + (size_t)y * (size_t)b->w;
        TuiCell* frow = b->front + (size_t)y * (size_t)b->w;
        for (int x = 0; x < b->w; ++x) {
            TuiCell* c = &row[x];
            if (c->width == 0) continue;
            int same = !full && c->cp == frow[x].cp && c->style == frow[x].style && c->width == frow[x].width;
            if (same && c->width == 2 && x + 1 < b->w) {
                same = (frow[x + 1].width == 0);
            }
            if (same) continue;
            if (px != x || py != y) {
                snprintf(tmp, sizeof(tmp), "\x1b[%d;%dH", y + 1, x + 1);
                sb_puts(sb, tmp);
            }
            if ((int)c->style != cur_style) {
                const char* st = tui_style_str(c->style);
                if (st[0]) {
                    sb_puts(sb, "\x1b[0;");
                    sb_puts(sb, st);
                    sb_puts(sb, "m");
                } else {
                    sb_puts(sb, "\x1b[0m");
                }
                cur_style = (int)c->style;
            }
            uint32_t cp = c->cp;
            if (cp < 32 || cp == TUI_DIRTY_CP) cp = ' ';
            int n = tui_utf8_encode(cp, u8);
            sb_put(sb, u8, (size_t)n);
            px = x + c->width;
            py = y;
        }
    }
    memcpy(b->front, b->back, sizeof(TuiCell) * (size_t)b->w * (size_t)b->h);
    b->force_full = 0;
    sb_puts(sb, "\x1b[0m");
    if (b->cur_vis && b->cur_x >= 0 && b->cur_y >= 0 && b->cur_x < b->w && b->cur_y < b->h) {
        snprintf(tmp, sizeof(tmp), "\x1b[%d;%dH\x1b[?25h", b->cur_y + 1, b->cur_x + 1);
        sb_puts(sb, tmp);
    }
    sb_puts(sb, "\x1b[?2026l");
}

void np_tui_buf_render(void* hb) {
    TuiBuf* b = (TuiBuf*)hb;
    if (!b || !b->back || !b->front) return;
    TuiSb sb = { NULL, 0, 0 };
    tui_render_into(b, &sb);
    if (sb.p) tui_out(sb.p, sb.n);
    free(sb.p);
}

char* np_tui_buf_render_str(void* hb) {
    TuiBuf* b = (TuiBuf*)hb;
    if (!b || !b->back || !b->front) return tui_strdup_gc("");
    TuiSb sb = { NULL, 0, 0 };
    tui_render_into(b, &sb);
    char* out = tui_strndup_gc(sb.p ? sb.p : "", sb.n);
    free(sb.p);
    return out;
}

/* =========================================================================
 * Last Mouse Event Accessors (shared by all platforms)
 * ========================================================================= */
static char g_ev_action[16] = "";
static char g_ev_button[16] = "";
static int g_ev_x = -1;
static int g_ev_y = -1;
static int g_mouse_mode = 0;

static char* tui_mouse_ret(const char* action, const char* button, int x, int y) {
    snprintf(g_ev_action, sizeof(g_ev_action), "%s", action);
    snprintf(g_ev_button, sizeof(g_ev_button), "%s", button);
    g_ev_x = x;
    g_ev_y = y;
    char buf[80];
    snprintf(buf, sizeof(buf), "mouse:%s:%s:%d:%d", action, button, x, y);
    return tui_strdup_gc(buf);
}

int64_t np_tui_ev_x(void) { return (int64_t)g_ev_x; }
int64_t np_tui_ev_y(void) { return (int64_t)g_ev_y; }
char* np_tui_ev_action(void) { return tui_strdup_gc(g_ev_action); }
char* np_tui_ev_button(void) { return tui_strdup_gc(g_ev_button); }

void np_tui_write(const char* s) {
    if (!s) return;
    tui_out(s, strlen(s));
}

void np_tui_set_title(const char* title) {
    TuiSb sb = { NULL, 0, 0 };
    sb_puts(&sb, "\x1b]0;");
    sb_puts(&sb, title ? title : "");
    sb_puts(&sb, "\x07");
    if (sb.p) tui_out(sb.p, sb.n);
    free(sb.p);
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static int g_tui_active = 0;
static int g_tui_atexit = 0;
static DWORD g_orig_out_mode = 0;
static DWORD g_orig_in_mode = 0;
static UINT g_orig_out_cp = 0;
static DWORD g_prev_buttons = 0;
static WCHAR g_pending_hi = 0;

static void tui_out(const char* s, size_t n) {
    if (!s || n == 0) return;
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (h != INVALID_HANDLE_VALUE && h != NULL && GetConsoleMode(h, &mode)) {
        while (n > 0) {
            DWORD chunk = (DWORD)(n > (1u << 20) ? (1u << 20) : n);
            DWORD written = 0;
            if (!WriteFile(h, s, chunk, &written, NULL) || written == 0) break;
            s += written;
            n -= written;
        }
    } else {
        fwrite(s, 1, n, stdout);
        fflush(stdout);
    }
}

static void tui_apply_input_mode(void) {
    if (!g_tui_active) return;
    HANDLE hin = GetStdHandle(STD_INPUT_HANDLE);
    if (hin == INVALID_HANDLE_VALUE || hin == NULL) return;
    DWORD im = ENABLE_WINDOW_INPUT | ENABLE_EXTENDED_FLAGS;
    if (g_mouse_mode) im |= ENABLE_MOUSE_INPUT;
    SetConsoleMode(hin, im);
}

void np_tui_exit(void) {
    if (!g_tui_active) return;
    g_tui_active = 0;
    const char* seq = "\x1b[0m\x1b[?25h\x1b[?1049l";
    tui_out(seq, strlen(seq));
    HANDLE hout = GetStdHandle(STD_OUTPUT_HANDLE);
    HANDLE hin = GetStdHandle(STD_INPUT_HANDLE);
    if (hout != INVALID_HANDLE_VALUE) SetConsoleMode(hout, g_orig_out_mode);
    if (hin != INVALID_HANDLE_VALUE) SetConsoleMode(hin, g_orig_in_mode);
    if (g_orig_out_cp) SetConsoleOutputCP(g_orig_out_cp);
}

int64_t np_tui_is_tty(void) {
    HANDLE hout = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    return (hout != INVALID_HANDLE_VALUE && GetConsoleMode(hout, &mode)) ? 1 : 0;
}

void np_tui_enter(void) {
    if (g_tui_active) return;
    HANDLE hout = GetStdHandle(STD_OUTPUT_HANDLE);
    HANDLE hin = GetStdHandle(STD_INPUT_HANDLE);
    g_orig_out_cp = GetConsoleOutputCP();
    SetConsoleOutputCP(CP_UTF8);
    if (hout != INVALID_HANDLE_VALUE && GetConsoleMode(hout, &g_orig_out_mode)) {
        SetConsoleMode(hout, g_orig_out_mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING | DISABLE_NEWLINE_AUTO_RETURN);
    }
    if (hin != INVALID_HANDLE_VALUE) GetConsoleMode(hin, &g_orig_in_mode);
    g_tui_active = 1;
    g_prev_buttons = 0;
    tui_apply_input_mode();
    if (!g_tui_atexit) {
        atexit(np_tui_exit);
        g_tui_atexit = 1;
    }
    const char* seq = "\x1b[?1049h\x1b[?25l\x1b[2J\x1b[H";
    tui_out(seq, strlen(seq));
}

void np_tui_enable_mouse(int64_t mode) {
    g_mouse_mode = (mode < 0) ? 0 : (mode > 2 ? 2 : (int)mode);
    tui_apply_input_mode();
}

int64_t np_tui_cols(void) {
    HANDLE hout = GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    if (hout != INVALID_HANDLE_VALUE && GetConsoleScreenBufferInfo(hout, &csbi)) {
        int c = (csbi.srWindow.Right - csbi.srWindow.Left) + 1;
        return c > 0 ? (int64_t)c : 80;
    }
    return 80;
}

int64_t np_tui_rows(void) {
    HANDLE hout = GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    if (hout != INVALID_HANDLE_VALUE && GetConsoleScreenBufferInfo(hout, &csbi)) {
        int r = (csbi.srWindow.Bottom - csbi.srWindow.Top) + 1;
        return r > 0 ? (int64_t)r : 24;
    }
    return 24;
}

static char* tui_key_ret(const char* name, DWORD ctrl, int with_shift) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%s%s%s%s",
        (ctrl & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) ? "ctrl+" : "",
        (ctrl & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) ? "alt+" : "",
        (with_shift && (ctrl & SHIFT_PRESSED)) ? "shift+" : "",
        name ? name : "");
    return tui_strdup_gc(buf);
}

static const char* tui_btn_name(DWORD b) {
    if (b & FROM_LEFT_1ST_BUTTON_PRESSED) return "left";
    if (b & RIGHTMOST_BUTTON_PRESSED) return "right";
    if (b & FROM_LEFT_2ND_BUTTON_PRESSED) return "middle";
    return "none";
}

char* np_tui_poll_key(int64_t timeout_ms) {
    HANDLE hin = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    if (hin == INVALID_HANDLE_VALUE || !GetConsoleMode(hin, &mode)) {
        return tui_strdup_gc("");
    }
    DWORD wait_ms = (timeout_ms < 0) ? INFINITE : (DWORD)timeout_ms;
    ULONGLONG start_tick = GetTickCount64();

    for (;;) {
        DWORD rem = wait_ms;
        if (wait_ms != INFINITE) {
            ULONGLONG elapsed = GetTickCount64() - start_tick;
            if (elapsed >= (ULONGLONG)wait_ms) return tui_strdup_gc("");
            rem = (DWORD)((ULONGLONG)wait_ms - elapsed);
        }
        if (WaitForSingleObject(hin, rem) != WAIT_OBJECT_0) return tui_strdup_gc("");

        INPUT_RECORD rec;
        DWORD nread = 0;
        if (!ReadConsoleInputW(hin, &rec, 1, &nread) || nread == 0) return tui_strdup_gc("");

        if (rec.EventType == WINDOW_BUFFER_SIZE_EVENT) {
            return tui_strdup_gc("resize");
        }

        if (rec.EventType == MOUSE_EVENT && g_mouse_mode) {
            MOUSE_EVENT_RECORD* m = &rec.Event.MouseEvent;
            int mx = m->dwMousePosition.X;
            int my = m->dwMousePosition.Y;
            CONSOLE_SCREEN_BUFFER_INFO csbi;
            if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &csbi)) {
                mx -= csbi.srWindow.Left;
                my -= csbi.srWindow.Top;
            }
            DWORD btn = m->dwButtonState & 0x7u;
            if (m->dwEventFlags & MOUSE_WHEELED) {
                short delta = (short)HIWORD(m->dwButtonState);
                return tui_mouse_ret("wheel", delta > 0 ? "up" : "down", mx, my);
            }
            if (m->dwEventFlags & MOUSE_HWHEELED) {
                short delta = (short)HIWORD(m->dwButtonState);
                return tui_mouse_ret("wheel", delta > 0 ? "right" : "left", mx, my);
            }
            if (m->dwEventFlags & DOUBLE_CLICK) {
                g_prev_buttons = btn;
                return tui_mouse_ret("dblclick", tui_btn_name(btn), mx, my);
            }
            if (m->dwEventFlags & MOUSE_MOVED) {
                g_prev_buttons = btn;
                if (btn) return tui_mouse_ret("drag", tui_btn_name(btn), mx, my);
                if (g_mouse_mode >= 2) return tui_mouse_ret("move", "none", mx, my);
                continue;
            }
            DWORD pressed = btn & ~g_prev_buttons;
            DWORD released = g_prev_buttons & ~btn;
            g_prev_buttons = btn;
            if (pressed) return tui_mouse_ret("down", tui_btn_name(pressed), mx, my);
            if (released) return tui_mouse_ret("up", tui_btn_name(released), mx, my);
            continue;
        }

        if (rec.EventType != KEY_EVENT || !rec.Event.KeyEvent.bKeyDown) continue;

        WORD vk = rec.Event.KeyEvent.wVirtualKeyCode;
        WCHAR ch = rec.Event.KeyEvent.uChar.UnicodeChar;
        DWORD ctrl = rec.Event.KeyEvent.dwControlKeyState;
        int has_ctrl = (ctrl & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0;
        int has_alt = (ctrl & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) != 0;

        switch (vk) {
            case VK_UP:     return tui_key_ret("up", ctrl, 1);
            case VK_DOWN:   return tui_key_ret("down", ctrl, 1);
            case VK_LEFT:   return tui_key_ret("left", ctrl, 1);
            case VK_RIGHT:  return tui_key_ret("right", ctrl, 1);
            case VK_HOME:   return tui_key_ret("home", ctrl, 1);
            case VK_END:    return tui_key_ret("end", ctrl, 1);
            case VK_PRIOR:  return tui_key_ret("pgup", ctrl, 1);
            case VK_NEXT:   return tui_key_ret("pgdn", ctrl, 1);
            case VK_INSERT: return tui_key_ret("insert", ctrl, 1);
            case VK_DELETE: return tui_key_ret("delete", ctrl, 1);
            case VK_TAB:    return tui_key_ret("tab", ctrl, 1);
            case VK_RETURN: return tui_key_ret("enter", ctrl, 0);
            case VK_ESCAPE: return tui_key_ret("esc", ctrl, 0);
            case VK_BACK:   return tui_key_ret("backspace", ctrl, 0);
            default: break;
        }
        if (vk >= VK_F1 && vk <= VK_F12) {
            char fbuf[8];
            snprintf(fbuf, sizeof(fbuf), "f%d", (int)(vk - VK_F1 + 1));
            return tui_key_ret(fbuf, ctrl, 1);
        }
        if (vk == VK_SPACE && has_ctrl && !has_alt) return tui_strdup_gc("ctrl+space");

        if (ch >= 0xD800 && ch <= 0xDBFF) { g_pending_hi = ch; continue; }
        uint32_t cp = ch;
        if (ch >= 0xDC00 && ch <= 0xDFFF) {
            if (!g_pending_hi) continue;
            cp = 0x10000u + (((uint32_t)g_pending_hi - 0xD800u) << 10) + ((uint32_t)ch - 0xDC00u);
            g_pending_hi = 0;
        }

        if (has_ctrl && !has_alt && vk >= 'A' && vk <= 'Z') {
            char cbuf[16];
            snprintf(cbuf, sizeof(cbuf), "ctrl+%c", (char)(vk - 'A' + 'a'));
            return tui_strdup_gc(cbuf);
        }
        if (has_ctrl && !has_alt && vk >= '0' && vk <= '9') {
            char cbuf[16];
            snprintf(cbuf, sizeof(cbuf), "ctrl+%c", (char)vk);
            return tui_strdup_gc(cbuf);
        }
        if (cp >= 32 && cp != 127) {
            char u8[8] = { 0 };
            int n = tui_utf8_encode(cp, u8);
            u8[n] = '\0';
            if (has_alt && !has_ctrl) {
                char abuf[16];
                snprintf(abuf, sizeof(abuf), "alt+%s", u8);
                return tui_strdup_gc(abuf);
            }
            return tui_strdup_gc(u8);
        }
    }
}

#else
#include <errno.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>

static int g_tui_active = 0;
static int g_tui_atexit = 0;
static struct termios g_orig_termios;
static volatile sig_atomic_t g_resized = 0;

static void tui_out(const char* s, size_t n) {
    while (s && n > 0) {
        ssize_t w = write(STDOUT_FILENO, s, n);
        if (w <= 0) { if (w < 0 && errno == EINTR) continue; break; }
        s += w; n -= (size_t)w;
    }
}

static void tui_on_winch(int sig) { (void)sig; g_resized = 1; }

static void tui_apply_mouse(void) {
    if (!g_tui_active) return;
    const char* off = "\x1b[?1003l\x1b[?1002l\x1b[?1000l\x1b[?1006l";
    tui_out(off, strlen(off));
    if (g_mouse_mode >= 1) {
        const char* on = (g_mouse_mode >= 2) ? "\x1b[?1000h\x1b[?1003h\x1b[?1006h"
                                             : "\x1b[?1000h\x1b[?1002h\x1b[?1006h";
        tui_out(on, strlen(on));
    }
}

void np_tui_exit(void) {
    if (!g_tui_active) return;
    const char* off = "\x1b[?1003l\x1b[?1002l\x1b[?1000l\x1b[?1006l\x1b[0m\x1b[?25h\x1b[?1049l";
    tui_out(off, strlen(off));
    g_tui_active = 0;
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_orig_termios);
}

int64_t np_tui_is_tty(void) { return isatty(STDOUT_FILENO) ? 1 : 0; }

void np_tui_enter(void) {
    if (g_tui_active) return;
    if (isatty(STDIN_FILENO)) {
        tcgetattr(STDIN_FILENO, &g_orig_termios);
        struct termios raw = g_orig_termios;
        raw.c_lflag &= (tcflag_t)~(ECHO | ICANON | ISIG | IEXTEN);
        raw.c_iflag &= (tcflag_t)~(IXON | ICRNL);
        raw.c_cc[VMIN] = 1; raw.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
    }
    signal(SIGWINCH, tui_on_winch);
    g_tui_active = 1;
    if (!g_tui_atexit) { atexit(np_tui_exit); g_tui_atexit = 1; }
    const char* seq = "\x1b[?1049h\x1b[?25l\x1b[2J\x1b[H";
    tui_out(seq, strlen(seq));
    tui_apply_mouse();
}

void np_tui_enable_mouse(int64_t mode) {
    g_mouse_mode = (mode < 0) ? 0 : (mode > 2 ? 2 : (int)mode);
    tui_apply_mouse();
}

int64_t np_tui_cols(void) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) return (int64_t)ws.ws_col;
    return 80;
}

int64_t np_tui_rows(void) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 0) return (int64_t)ws.ws_row;
    return 24;
}

static int tui_read_byte(int timeout_ms) {
    fd_set rfds; FD_ZERO(&rfds); FD_SET(STDIN_FILENO, &rfds);
    struct timeval tv; struct timeval* ptv = NULL;
    if (timeout_ms >= 0) {
        tv.tv_sec = timeout_ms / 1000; tv.tv_usec = (timeout_ms % 1000) * 1000; ptv = &tv;
    }
    if (select(STDIN_FILENO + 1, &rfds, NULL, NULL, ptv) <= 0) return -1;
    unsigned char c = 0;
    if (read(STDIN_FILENO, &c, 1) != 1) return -1;
    return (int)c;
}

char* np_tui_poll_key(int64_t timeout_ms) {
    if (g_resized) { g_resized = 0; return tui_strdup_gc("resize"); }
    int c = tui_read_byte(timeout_ms < 0 ? -1 : (int)timeout_ms);
    if (c < 0) { if (g_resized) { g_resized = 0; return tui_strdup_gc("resize"); } return tui_strdup_gc(""); }
    if (c == 27) {
        int c1 = tui_read_byte(15);
        if (c1 < 0) return tui_strdup_gc("esc");
        if (c1 == 'O') {
            int c2 = tui_read_byte(15);
            if (c2 == 'P') return tui_strdup_gc("f1");
            if (c2 == 'Q') return tui_strdup_gc("f2");
            if (c2 == 'R') return tui_strdup_gc("f3");
            if (c2 == 'S') return tui_strdup_gc("f4");
            if (c2 == 'H') return tui_strdup_gc("home");
            if (c2 == 'F') return tui_strdup_gc("end");
            return tui_strdup_gc("esc");
        }
        if (c1 == '[') {
            char seq[40]; int n = 0;
            while (n < 38) {
                int ch = tui_read_byte(15); if (ch < 0) break;
                seq[n++] = (char)ch; if (ch >= 0x40 && ch <= 0x7E) break;
            }
            seq[n] = '\0';
            if (n > 0 && seq[0] == '<') {
                int b = 0, x = 0, y = 0;
                if (sscanf(seq + 1, "%d;%d;%d", &b, &x, &y) == 3) {
                    x -= 1; y -= 1;
                    if (b & 64) return tui_mouse_ret("wheel", (b & 1) ? "down" : "up", x, y);
                    int bi = b & 3;
                    const char* bn = (bi == 0) ? "left" : (bi == 1) ? "middle" : (bi == 2) ? "right" : "none";
                    if (b & 32) {
                        if (bi == 3) return (g_mouse_mode >= 2) ? tui_mouse_ret("move", "none", x, y) : tui_strdup_gc("");
                        return tui_mouse_ret("drag", bn, x, y);
                    }
                    return tui_mouse_ret(seq[n - 1] == 'm' ? "up" : "down", bn, x, y);
                }
            }
            if (n == 1) {
                if (seq[0] == 'A') return tui_strdup_gc("up");
                if (seq[0] == 'B') return tui_strdup_gc("down");
                if (seq[0] == 'C') return tui_strdup_gc("right");
                if (seq[0] == 'D') return tui_strdup_gc("left");
                if (seq[0] == 'H') return tui_strdup_gc("home");
                if (seq[0] == 'F') return tui_strdup_gc("end");
                if (seq[0] == 'Z') return tui_strdup_gc("shift+tab");
            } else if (n >= 2 && seq[n - 1] == '~') {
                int code = atoi(seq);
                if (code == 1 || code == 7) return tui_strdup_gc("home");
                if (code == 2) return tui_strdup_gc("insert");
                if (code == 3) return tui_strdup_gc("delete");
                if (code == 4 || code == 8) return tui_strdup_gc("end");
                if (code == 5) return tui_strdup_gc("pgup");
                if (code == 6) return tui_strdup_gc("pgdn");
                if (code == 11) return tui_strdup_gc("f1");
                if (code == 12) return tui_strdup_gc("f2");
                if (code == 13) return tui_strdup_gc("f3");
                if (code == 14) return tui_strdup_gc("f4");
                if (code == 15) return tui_strdup_gc("f5");
                if (code == 17) return tui_strdup_gc("f6");
                if (code == 18) return tui_strdup_gc("f7");
                if (code == 19) return tui_strdup_gc("f8");
                if (code == 20) return tui_strdup_gc("f9");
                if (code == 21) return tui_strdup_gc("f10");
                if (code == 23) return tui_strdup_gc("f11");
                if (code == 24) return tui_strdup_gc("f12");
            }
        }
        return tui_strdup_gc("esc");
    }
    if (c == '\r' || c == '\n') return tui_strdup_gc("enter");
    if (c == '\t') return tui_strdup_gc("tab");
    if (c == 127 || c == 8) return tui_strdup_gc("backspace");
    if (c >= 1 && c <= 26) {
        char cbuf[12]; snprintf(cbuf, sizeof(cbuf), "ctrl+%c", (char)('a' + c - 1));
        return tui_strdup_gc(cbuf);
    }
    char out[5] = { (char)c, '\0', '\0', '\0', '\0' };
    int extra = 0;
    if ((c & 0xE0) == 0xC0) extra = 1;
    else if ((c & 0xF0) == 0xE0) extra = 2;
    else if ((c & 0xF8) == 0xF0) extra = 3;
    for (int i = 1; i <= extra; ++i) {
        int b = tui_read_byte(15);
        if (b < 0) break;
        out[i] = (char)b;
    }
    return tui_strdup_gc(out);
}
#endif
