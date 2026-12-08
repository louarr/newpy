/* =========================================================================
 * NewPy Runtime: Native Win32 HtmlLite Control (Zero WebView2 Dependency)
 * Renders a rich subset of HTML + inline CSS (fonts, colors, spacing,
 * borders, lists, tables, clickable links, and local PNG/JPG/BMP/GIF images
 * via dynamically loaded gdiplus.dll).
 * ========================================================================= */

#define _CRT_SECURE_NO_WARNINGS
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void* np_alloc(int64_t bytes);

#ifdef _WIN32
static char* hl_strdup_gc(const char* s) {
    if (!s) s = "";
    size_t n = strlen(s);
    char* out = (char*)np_alloc((int64_t)(n + 1));
    if (n > 0) memcpy(out, s, n);
    out[n] = '\0';
    return out;
}
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

/* Access parent HWND from NpGuiWindow (defined in newpy_gui.c) */
extern void* np_gui_panel_hwnd(void* ph);

static wchar_t* hl_u8_to_w(const char* s) {
    if (!s) s = "";
    int need = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (need <= 0) need = 1;
    wchar_t* w = (wchar_t*)calloc((size_t)need, sizeof(wchar_t));
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, need);
    return w;
}

/* ---- Dynamic GDI+ Loader (PNG / JPG / GIF / BMP / ICO with zero link lib) ---- */
typedef struct {
    UINT32 GdiplusVersion;
    void* DebugEventCallback;
    BOOL SuppressBackgroundThread;
    BOOL SuppressExternalCodecs;
} HlGdiplusStartupInput;

typedef int (WINAPI *GdipStartupFn)(ULONG_PTR*, const HlGdiplusStartupInput*, void*);
typedef int (WINAPI *GdipCreateBmpFileFn)(const wchar_t*, void**);
typedef int (WINAPI *GdipDisposeImgFn)(void*);
typedef int (WINAPI *GdipGetDimFn)(void*, UINT*);
typedef int (WINAPI *GdipCreateFromHdcFn)(HDC, void**);
typedef int (WINAPI *GdipDeleteGraphicsFn)(void*);
typedef int (WINAPI *GdipDrawImgRectIFn)(void*, void*, int, int, int, int);

static struct {
    int inited;
    int ok;
    ULONG_PTR token;
    GdipCreateBmpFileFn create_bmp;
    GdipDisposeImgFn dispose_img;
    GdipGetDimFn get_w;
    GdipGetDimFn get_h;
    GdipCreateFromHdcFn create_gfx;
    GdipDeleteGraphicsFn delete_gfx;
    GdipDrawImgRectIFn draw_img;
} g_gdip = {0};

static int hl_gdip_init(void) {
    if (g_gdip.inited) return g_gdip.ok;
    g_gdip.inited = 1;
    HMODULE m = LoadLibraryA("gdiplus.dll");
    if (!m) return 0;
    GdipStartupFn startup = (GdipStartupFn)GetProcAddress(m, "GdiplusStartup");
    g_gdip.create_bmp = (GdipCreateBmpFileFn)GetProcAddress(m, "GdipCreateBitmapFromFile");
    g_gdip.dispose_img = (GdipDisposeImgFn)GetProcAddress(m, "GdipDisposeImage");
    g_gdip.get_w = (GdipGetDimFn)GetProcAddress(m, "GdipGetImageWidth");
    g_gdip.get_h = (GdipGetDimFn)GetProcAddress(m, "GdipGetImageHeight");
    g_gdip.create_gfx = (GdipCreateFromHdcFn)GetProcAddress(m, "GdipCreateFromHDC");
    g_gdip.delete_gfx = (GdipDeleteGraphicsFn)GetProcAddress(m, "GdipDeleteGraphics");
    g_gdip.draw_img = (GdipDrawImgRectIFn)GetProcAddress(m, "GdipDrawImageRectI");
    if (!startup || !g_gdip.create_bmp || !g_gdip.dispose_img || !g_gdip.get_w ||
        !g_gdip.get_h || !g_gdip.create_gfx || !g_gdip.delete_gfx || !g_gdip.draw_img) {
        return 0;
    }
    HlGdiplusStartupInput inp;
    memset(&inp, 0, sizeof(inp));
    inp.GdiplusVersion = 1;
    if (startup(&g_gdip.token, &inp, NULL) == 0) {
        g_gdip.ok = 1;
    }
    return g_gdip.ok;
}

/* ---- Style, CSS Sheet & DOM ---- */
typedef struct HlStyle {
    COLORREF color;
    int has_bg;
    COLORREF bg;
    char font_family[64];
    int font_size;  /* pixels */
    int bold;
    int italic;
    int underline;
    int strike;
    int v_align;    /* 0=baseline, 1=super, -1=sub */
    int display_none;
    int align;      /* 0=left, 1=center, 2=right */
    int pad_t, pad_r, pad_b, pad_l;
    int mar_t, mar_r, mar_b, mar_l;
    int border_w;
    COLORREF border_color;
    int border_l_w;
    COLORREF border_l_color;
    int border_b_w;
    COLORREF border_b_color;
    int width;      /* >0 if explicit px */
    int width_pct;  /* 1..100 if percentage width */
    int height;     /* >0 if explicit */
    int line_extra; /* extra line spacing px */
} HlStyle;

typedef struct HlCssRule {
    char* selector;     /* trimmed single selector (e.g. "h1", ".badge", "div.card p", "#hero") */
    char* decls;        /* declaration block inside { ... } */
    int specificity;    /* id*100 + class*10 + tag*1 */
    int order;          /* source order for tie-breaking */
} HlCssRule;

typedef struct HlCssSheet {
    HlCssRule* rules;
    int count;
    int cap;
} HlCssSheet;

typedef struct HlNode {
    int is_text;
    char tag[24];
    char* text;
    char* id_attr;
    char* class_attr;
    char* style_attr;
    char* href;
    char* src;
    char* alt;
    int attr_w;
    int attr_w_pct;
    int attr_h;
    void* gdip_img;
    int img_w;
    int img_h;
    struct HlNode* parent;
    struct HlNode* first_child;
    struct HlNode* last_child;
    struct HlNode* next_sibling;
} HlNode;

typedef struct HlLinkRect {
    RECT rc; /* in document coordinates */
    char* href;
} HlLinkRect;

typedef struct HlAnchor {
    char* id;
    int y;
} HlAnchor;

typedef void (*HlLinkFn)(const char*);
extern void np_gui_invoke_str_cb(void* cb, const char* arg);

#define HL_FONT_CACHE_MAX 32
typedef struct HlFontCacheEntry {
    char family[48];
    int size;
    int bold;
    int italic;
    int underline;
    int strike;
    HFONT hfont;
} HlFontCacheEntry;

typedef struct NpHtmlLite {
    HWND hwnd;
    char* html;
    char* extra_css;
    char* base_dir;
    HlNode* root;
    HlCssSheet sheet;
    COLORREF page_bg;
    int scroll_y;
    int content_h;
    HlLinkRect* links;
    int link_count;
    int link_cap;
    HlAnchor* anchors;
    int anchor_count;
    int anchor_cap;
    HlLinkFn on_link;
    HlLinkFn on_hover_link;
    char* hovered_href;
    double zoom;
    char* find_query;
    int find_active_idx;
    int find_match_count;
    int* find_ys;
    int find_cap;
    HlFontCacheEntry font_cache[HL_FONT_CACHE_MAX];
    int font_cache_count;
} NpHtmlLite;

/* ---- Utility helpers ---- */
static int hl_strieq(const char* a, const char* b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return *a == '\0' && *b == '\0';
}

static char* hl_trim_dup(const char* s, size_t len) {
    while (len > 0 && isspace((unsigned char)*s)) { s++; len--; }
    while (len > 0 && isspace((unsigned char)s[len - 1])) len--;
    char* out = (char*)malloc(len + 1);
    if (len > 0) memcpy(out, s, len);
    out[len] = '\0';
    return out;
}

static int hl_hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int hl_parse_color(const char* s, COLORREF* out) {
    if (!s) return 0;
    while (isspace((unsigned char)*s)) s++;
    if (*s == '#') {
        s++;
        size_t n = 0;
        while (isxdigit((unsigned char)s[n])) n++;
        if (n == 3) {
            int r = hl_hex_digit(s[0]) * 17;
            int g = hl_hex_digit(s[1]) * 17;
            int b = hl_hex_digit(s[2]) * 17;
            *out = RGB(r, g, b);
            return 1;
        }
        if (n >= 6) {
            int r = hl_hex_digit(s[0]) * 16 + hl_hex_digit(s[1]);
            int g = hl_hex_digit(s[2]) * 16 + hl_hex_digit(s[3]);
            int b = hl_hex_digit(s[4]) * 16 + hl_hex_digit(s[5]);
            *out = RGB(r, g, b);
            return 1;
        }
        return 0;
    }
    if (strncmp(s, "rgb(", 4) == 0 || strncmp(s, "RGB(", 4) == 0) {
        int r = 0, g = 0, b = 0;
        if (sscanf(s + 4, "%d , %d , %d", &r, &g, &b) == 3) {
            *out = RGB(r < 0 ? 0 : (r > 255 ? 255 : r),
                       g < 0 ? 0 : (g > 255 ? 255 : g),
                       b < 0 ? 0 : (b > 255 ? 255 : b));
            return 1;
        }
        return 0;
    }
    static const struct { const char* name; COLORREF col; } tbl[] = {
        {"black", RGB(0,0,0)}, {"white", RGB(255,255,255)}, {"red", RGB(220,38,38)},
        {"green", RGB(22,163,74)}, {"blue", RGB(37,99,235)}, {"yellow", RGB(234,179,8)},
        {"orange", RGB(234,88,12)}, {"purple", RGB(147,51,234)}, {"teal", RGB(13,148,136)},
        {"navy", RGB(30,58,138)}, {"gray", RGB(100,116,139)}, {"grey", RGB(100,116,139)},
        {"lightgray", RGB(226,232,240)}, {"silver", RGB(203,213,225)}, {"crimson", RGB(220,20,60)},
        {"gold", RGB(217,119,6)}, {"cyan", RGB(6,182,212)}, {"skyblue", RGB(56,189,248)},
        {"slategray", RGB(71,85,105)}, {"darkblue", RGB(15,23,42)}, {"darkgreen", RGB(20,83,45)}
    };
    for (size_t i = 0; i < sizeof(tbl) / sizeof(tbl[0]); ++i) {
        if (hl_strieq(s, tbl[i].name)) { *out = tbl[i].col; return 1; }
    }
    return 0;
}

static int hl_parse_px(const char* s, int base_px) {
    if (!s) return 0;
    while (isspace((unsigned char)*s)) s++;
    char* endp = NULL;
    double v = strtod(s, &endp);
    if (endp == s) return 0;
    if (strncmp(endp, "pt", 2) == 0) return (int)(v * 4.0 / 3.0 + 0.5);
    if (strncmp(endp, "em", 2) == 0) return (int)(v * (double)base_px + 0.5);
    return (int)(v + 0.5);
}

static void hl_parse_box4(const char* val, int base_px, int* t, int* r, int* b, int* l) {
    int nums[4] = {0, 0, 0, 0};
    int cnt = 0;
    const char* p = val;
    while (*p && cnt < 4) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        const char* start = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        char tmp[32];
        size_t n = (size_t)(p - start);
        if (n >= sizeof(tmp)) n = sizeof(tmp) - 1;
        memcpy(tmp, start, n); tmp[n] = '\0';
        nums[cnt++] = hl_parse_px(tmp, base_px);
    }
    if (cnt == 1) { *t = *r = *b = *l = nums[0]; }
    else if (cnt == 2) { *t = *b = nums[0]; *r = *l = nums[1]; }
    else if (cnt == 3) { *t = nums[0]; *r = *l = nums[1]; *b = nums[2]; }
    else if (cnt >= 4) { *t = nums[0]; *r = nums[1]; *b = nums[2]; *l = nums[3]; }
}

static void hl_apply_inline_style(HlStyle* st, const char* css) {
    if (!css || !*css) return;
    const char* p = css;
    while (*p) {
        while (*p && (isspace((unsigned char)*p) || *p == ';')) p++;
        if (!*p) break;
        const char* kstart = p;
        while (*p && *p != ':' && *p != ';') p++;
        if (*p != ':') { while (*p && *p != ';') p++; continue; }
        char* key = hl_trim_dup(kstart, (size_t)(p - kstart));
        p++; /* skip ':' */
        const char* vstart = p;
        while (*p && *p != ';') p++;
        char* val = hl_trim_dup(vstart, (size_t)(p - vstart));

        if (hl_strieq(key, "color")) {
            hl_parse_color(val, &st->color);
        } else if (hl_strieq(key, "background") || hl_strieq(key, "background-color")) {
            if (hl_strieq(val, "transparent") || hl_strieq(val, "none")) st->has_bg = 0;
            else if (hl_parse_color(val, &st->bg)) st->has_bg = 1;
        } else if (hl_strieq(key, "font-family")) {
            const char* f = val;
            const char* comma = strchr(f, ',');
            size_t fl = comma ? (size_t)(comma - f) : strlen(f);
            while (fl > 0 && (f[0] == '\'' || f[0] == '"' || isspace((unsigned char)f[0]))) { f++; fl--; }
            while (fl > 0 && (f[fl - 1] == '\'' || f[fl - 1] == '"' || isspace((unsigned char)f[fl - 1]))) fl--;
            if (hl_strieq(f, "monospace") || (fl == 9 && _strnicmp(f, "monospace", 9) == 0)) {
                strcpy_s(st->font_family, sizeof(st->font_family), "Consolas");
            } else if (fl == 5 && _strnicmp(f, "serif", 5) == 0) {
                strcpy_s(st->font_family, sizeof(st->font_family), "Georgia");
            } else if (fl == 10 && _strnicmp(f, "sans-serif", 10) == 0) {
                strcpy_s(st->font_family, sizeof(st->font_family), "Segoe UI");
            } else if (fl > 0) {
                if (fl >= sizeof(st->font_family)) fl = sizeof(st->font_family) - 1;
                memcpy(st->font_family, f, fl);
                st->font_family[fl] = '\0';
            }
        } else if (hl_strieq(key, "font-size")) {
            int px = hl_parse_px(val, st->font_size);
            if (px >= 8 && px <= 96) st->font_size = px;
        } else if (hl_strieq(key, "font-weight")) {
            if (hl_strieq(val, "bold") || atoi(val) >= 600) st->bold = 1;
            else if (hl_strieq(val, "normal")) st->bold = 0;
        } else if (hl_strieq(key, "font-style")) {
            if (hl_strieq(val, "italic") || hl_strieq(val, "oblique")) st->italic = 1;
            else if (hl_strieq(val, "normal")) st->italic = 0;
        } else if (hl_strieq(key, "text-decoration")) {
            if (hl_strieq(val, "none")) { st->underline = 0; st->strike = 0; }
            else {
                st->underline = (strstr(val, "underline") != NULL) ? 1 : 0;
                st->strike = (strstr(val, "line-through") != NULL) ? 1 : 0;
            }
        } else if (hl_strieq(key, "vertical-align")) {
            if (hl_strieq(val, "super")) st->v_align = 1;
            else if (hl_strieq(val, "sub")) st->v_align = -1;
            else st->v_align = 0;
        } else if (hl_strieq(key, "display")) {
            if (hl_strieq(val, "none")) st->display_none = 1;
            else st->display_none = 0;
        } else if (hl_strieq(key, "text-align")) {
            if (hl_strieq(val, "center")) st->align = 1;
            else if (hl_strieq(val, "right")) st->align = 2;
            else st->align = 0;
        } else if (hl_strieq(key, "padding")) {
            hl_parse_box4(val, st->font_size, &st->pad_t, &st->pad_r, &st->pad_b, &st->pad_l);
        } else if (hl_strieq(key, "padding-top")) st->pad_t = hl_parse_px(val, st->font_size);
        else if (hl_strieq(key, "padding-right")) st->pad_r = hl_parse_px(val, st->font_size);
        else if (hl_strieq(key, "padding-bottom")) st->pad_b = hl_parse_px(val, st->font_size);
        else if (hl_strieq(key, "padding-left")) st->pad_l = hl_parse_px(val, st->font_size);
        else if (hl_strieq(key, "margin")) {
            hl_parse_box4(val, st->font_size, &st->mar_t, &st->mar_r, &st->mar_b, &st->mar_l);
        } else if (hl_strieq(key, "margin-top")) st->mar_t = hl_parse_px(val, st->font_size);
        else if (hl_strieq(key, "margin-right")) st->mar_r = hl_parse_px(val, st->font_size);
        else if (hl_strieq(key, "margin-bottom")) st->mar_b = hl_parse_px(val, st->font_size);
        else if (hl_strieq(key, "margin-left")) st->mar_l = hl_parse_px(val, st->font_size);
        else if (hl_strieq(key, "border")) {
            /* e.g. "1px solid #cbd5e1" */
            st->border_w = hl_parse_px(val, st->font_size);
            if (st->border_w <= 0 && !hl_strieq(val, "none")) st->border_w = 1;
            st->border_color = RGB(203, 213, 225);
            const char* tok = val;
            while (*tok) {
                while (*tok && isspace((unsigned char)*tok)) tok++;
                const char* ts = tok;
                while (*tok && !isspace((unsigned char)*tok)) tok++;
                char part[64];
                size_t pl = (size_t)(tok - ts);
                if (pl >= sizeof(part)) pl = sizeof(part) - 1;
                memcpy(part, ts, pl); part[pl] = '\0';
                COLORREF c;
                if (hl_parse_color(part, &c)) st->border_color = c;
            }
        } else if (hl_strieq(key, "border-left")) {
            st->border_l_w = hl_parse_px(val, st->font_size);
            if (st->border_l_w <= 0 && !hl_strieq(val, "none")) st->border_l_w = 2;
            st->border_l_color = RGB(148, 163, 184);
            const char* tok = val;
            while (*tok) {
                while (*tok && isspace((unsigned char)*tok)) tok++;
                const char* ts = tok;
                while (*tok && !isspace((unsigned char)*tok)) tok++;
                char part[64];
                size_t pl = (size_t)(tok - ts);
                if (pl >= sizeof(part)) pl = sizeof(part) - 1;
                memcpy(part, ts, pl); part[pl] = '\0';
                COLORREF c;
                if (hl_parse_color(part, &c)) st->border_l_color = c;
            }
        } else if (hl_strieq(key, "border-bottom")) {
            st->border_b_w = hl_parse_px(val, st->font_size);
            if (st->border_b_w <= 0 && !hl_strieq(val, "none")) st->border_b_w = 1;
            st->border_b_color = RGB(203, 213, 225);
            const char* tok = val;
            while (*tok) {
                while (*tok && isspace((unsigned char)*tok)) tok++;
                const char* ts = tok;
                while (*tok && !isspace((unsigned char)*tok)) tok++;
                char part[64];
                size_t pl = (size_t)(tok - ts);
                if (pl >= sizeof(part)) pl = sizeof(part) - 1;
                memcpy(part, ts, pl); part[pl] = '\0';
                COLORREF c;
                if (hl_parse_color(part, &c)) st->border_b_color = c;
            }
        } else if (hl_strieq(key, "border-color")) {
            hl_parse_color(val, &st->border_color);
        } else if (hl_strieq(key, "border-width")) {
            st->border_w = hl_parse_px(val, st->font_size);
        } else if (hl_strieq(key, "width")) {
            if (strchr(val, '%')) {
                st->width_pct = atoi(val);
                st->width = 0;
            } else {
                st->width_pct = 0;
                st->width = hl_parse_px(val, st->font_size);
            }
        } else if (hl_strieq(key, "height")) {
            st->height = hl_parse_px(val, st->font_size);
        } else if (hl_strieq(key, "line-height")) {
            int lh = hl_parse_px(val, st->font_size);
            if (lh > st->font_size) st->line_extra = lh - st->font_size;
        }

        free(key);
        free(val);
    }
}

/* ---- Embedded CSS Stylesheet Parser & Matcher ---- */
static void hl_css_free(HlCssSheet* sh) {
    if (!sh) return;
    for (int i = 0; i < sh->count; ++i) {
        free(sh->rules[i].selector);
        free(sh->rules[i].decls);
    }
    free(sh->rules);
    sh->rules = NULL;
    sh->count = 0;
    sh->cap = 0;
}

static int hl_css_calc_specificity(const char* sel) {
    int spec = 0;
    const char* p = sel;
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        if (*p == '*') { p++; continue; }
        /* Simple compound selector: optional tag, optional .class / #id parts */
        if (*p != '.' && *p != '#') {
            spec += 1;
            while (*p && !isspace((unsigned char)*p) && *p != '.' && *p != '#') p++;
        }
        while (*p == '.' || *p == '#') {
            spec += (*p == '#') ? 100 : 10;
            p++;
            while (*p && !isspace((unsigned char)*p) && *p != '.' && *p != '#') p++;
        }
    }
    return spec;
}

static void hl_css_add_rule(HlCssSheet* sh, const char* sel, size_t sel_len, const char* decls, size_t decls_len) {
    char* s = hl_trim_dup(sel, sel_len);
    char* d = hl_trim_dup(decls, decls_len);
    if (!s[0] || !d[0]) { free(s); free(d); return; }
    if (sh->count >= sh->cap) {
        int nc = sh->cap ? sh->cap * 2 : 16;
        sh->rules = (HlCssRule*)realloc(sh->rules, (size_t)nc * sizeof(HlCssRule));
        sh->cap = nc;
    }
    HlCssRule* r = &sh->rules[sh->count];
    r->selector = s;
    r->decls = d;
    r->specificity = hl_css_calc_specificity(s);
    r->order = sh->count;
    sh->count++;
}

static void hl_css_parse(HlCssSheet* sh, const char* css, size_t len) {
    if (!sh || !css || len == 0) return;
    /* Strip CSS block comments into a clean buffer */
    char* clean = (char*)malloc(len + 1);
    size_t ci = 0;
    for (size_t i = 0; i < len; ) {
        if (i + 1 < len && css[i] == '/' && css[i + 1] == '*') {
            i += 2;
            while (i + 1 < len && !(css[i] == '*' && css[i + 1] == '/')) i++;
            i += (i + 1 < len) ? 2 : 1;
            continue;
        }
        clean[ci++] = css[i++];
    }
    clean[ci] = '\0';

    const char* p = clean;
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        /* Skip @rules like @media or @charset */
        if (*p == '@') {
            while (*p && *p != '{' && *p != ';') p++;
            if (*p == '{') {
                int depth = 1; p++;
                while (*p && depth > 0) {
                    if (*p == '{') depth++;
                    else if (*p == '}') depth--;
                    p++;
                }
            } else if (*p == ';') {
                p++;
            }
            continue;
        }
        const char* sel_start = p;
        while (*p && *p != '{') p++;
        if (*p != '{') break;
        const char* sel_end = p;
        p++; /* skip '{' */
        const char* decl_start = p;
        while (*p && *p != '}') p++;
        const char* decl_end = p;
        if (*p == '}') p++;

        /* Split comma-separated selectors */
        const char* sp = sel_start;
        while (sp < sel_end) {
            const char* comma = sp;
            while (comma < sel_end && *comma != ',') comma++;
            hl_css_add_rule(sh, sp, (size_t)(comma - sp), decl_start, (size_t)(decl_end - decl_start));
            sp = (comma < sel_end) ? (comma + 1) : sel_end;
        }
    }
    free(clean);
}

static int hl_node_has_class(const HlNode* n, const char* cls, size_t cls_len) {
    if (!n || !n->class_attr || cls_len == 0) return 0;
    const char* p = n->class_attr;
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        const char* s = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        if ((size_t)(p - s) == cls_len && _strnicmp(s, cls, cls_len) == 0) return 1;
    }
    return 0;
}

/* Match a single compound selector like "div", ".card", "#hero", "span.badge.red" against node n */
static int hl_match_simple(const HlNode* n, const char* tok, size_t len) {
    if (!n || n->is_text || len == 0) return 0;
    if (len == 1 && tok[0] == '*') return 1;
    const char* p = tok;
    const char* end = tok + len;
    if (p < end && *p != '.' && *p != '#') {
        const char* ts = p;
        while (p < end && *p != '.' && *p != '#') p++;
        size_t tl = (size_t)(p - ts);
        if (strlen(n->tag) != tl || _strnicmp(n->tag, ts, tl) != 0) return 0;
    }
    while (p < end && (*p == '.' || *p == '#')) {
        char kind = *p++;
        const char* vs = p;
        while (p < end && *p != '.' && *p != '#') p++;
        size_t vl = (size_t)(p - vs);
        if (kind == '.') {
            if (!hl_node_has_class(n, vs, vl)) return 0;
        } else {
            if (!n->id_attr || strlen(n->id_attr) != vl || _strnicmp(n->id_attr, vs, vl) != 0) return 0;
        }
    }
    return 1;
}

/* Match a descendant selector like "div.card p.lead" right-to-left */
static int hl_match_selector(const HlNode* n, const char* sel) {
    if (!n || n->is_text || !sel || !*sel) return 0;
    const char* toks[16];
    size_t lens[16];
    int cnt = 0;
    const char* p = sel;
    while (*p && cnt < 16) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        const char* s = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        toks[cnt] = s;
        lens[cnt] = (size_t)(p - s);
        cnt++;
    }
    if (cnt == 0) return 0;
    if (!hl_match_simple(n, toks[cnt - 1], lens[cnt - 1])) return 0;
    const HlNode* cur = n->parent;
    for (int i = cnt - 2; i >= 0; --i) {
        int found = 0;
        while (cur) {
            if (hl_match_simple(cur, toks[i], lens[i])) { found = 1; cur = cur->parent; break; }
            cur = cur->parent;
        }
        if (!found) return 0;
    }
    return 1;
}

static void hl_apply_css_sheet(HlStyle* st, const HlCssSheet* sh, const HlNode* n) {
    if (!sh || sh->count == 0 || !n || n->is_text) return;
    int matched[64];
    int mcnt = 0;
    for (int i = 0; i < sh->count && mcnt < 64; ++i) {
        if (hl_match_selector(n, sh->rules[i].selector)) {
            matched[mcnt++] = i;
        }
    }
    if (mcnt == 0) return;
    /* Insertion sort by (specificity, order) */
    for (int i = 1; i < mcnt; ++i) {
        int key = matched[i];
        int j = i - 1;
        while (j >= 0 && (sh->rules[matched[j]].specificity > sh->rules[key].specificity ||
                          (sh->rules[matched[j]].specificity == sh->rules[key].specificity &&
                           sh->rules[matched[j]].order > sh->rules[key].order))) {
            matched[j + 1] = matched[j];
            j--;
        }
        matched[j + 1] = key;
    }
    for (int i = 0; i < mcnt; ++i) {
        hl_apply_inline_style(st, sh->rules[matched[i]].decls);
    }
}

/* ---- HTML Entity Decoder & Parser ---- */
static size_t hl_encode_utf8(unsigned int cp, char* out) {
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
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

typedef struct {
    const char* name;
    unsigned int cp;
} HlEntity;

static const HlEntity HL_ENTITIES[] = {
    /* Core XML/HTML */
    {"amp",    '&'},    {"lt",     '<'},    {"gt",     '>'},
    {"quot",   '"'},    {"apos",   '\''},   {"nbsp",   ' '},
    /* Spaces & dashes */
    {"ensp",   0x2002}, {"emsp",   0x2003}, {"thinsp", 0x2009},
    {"ndash",  0x2013}, {"mdash",  0x2014}, {"hellip", 0x2026},
    /* Quotes & punctuation */
    {"lsquo",  0x2018}, {"rsquo",  0x2019}, {"sbquo",  0x201A},
    {"ldquo",  0x201C}, {"rdquo",  0x201D}, {"bdquo",  0x201E},
    {"laquo",  0x00AB}, {"raquo",  0x00BB}, {"lsaquo", 0x2039}, {"rsaquo", 0x203A},
    {"bull",   0x2022}, {"middot", 0x00B7}, {"sdot",   0x22C5},
    {"dagger", 0x2020}, {"Dagger", 0x2021}, {"sect",   0x00A7}, {"para",   0x00B6},
    {"iexcl",  0x00A1}, {"iquest", 0x00BF}, {"prime",  0x2032}, {"Prime",  0x2033},
    /* Symbols & currency */
    {"copy",   0x00A9}, {"reg",    0x00AE}, {"trade",  0x2122}, {"deg",    0x00B0},
    {"cent",   0x00A2}, {"pound",  0x00A3}, {"yen",    0x00A5}, {"euro",   0x20AC},
    {"permil", 0x2030}, {"micro",  0x00B5},
    /* Math & fractions */
    {"minus",  0x2212}, {"times",  0x00D7}, {"divide", 0x00F7}, {"plusmn", 0x00B1},
    {"le",     0x2264}, {"ge",     0x2265}, {"ne",     0x2260}, {"approx", 0x2248},
    {"equiv",  0x2261}, {"infin",  0x221E}, {"radic",  0x221A}, {"sum",    0x2211},
    {"prod",   0x220F}, {"int",    0x222B}, {"part",   0x2202}, {"nabla",  0x2207},
    {"isin",   0x2208}, {"notin",  0x2209}, {"sub",    0x2282}, {"sup",    0x2283},
    {"sube",   0x2286}, {"supe",   0x2287}, {"cap",    0x2229}, {"cup",    0x222A},
    {"and",    0x2227}, {"or",     0x2228}, {"not",    0x00AC}, {"forall", 0x2200},
    {"exist",  0x2203}, {"empty",  0x2205}, {"prop",   0x221D}, {"ang",    0x2220},
    {"frac14", 0x00BC}, {"frac12", 0x00BD}, {"frac34", 0x00BE},
    {"sup1",   0x00B9}, {"sup2",   0x00B2}, {"sup3",   0x00B3},
    /* Arrows */
    {"larr",   0x2190}, {"uarr",   0x2191}, {"rarr",   0x2192}, {"darr",   0x2193}, {"harr",   0x2194},
    {"lArr",   0x21D0}, {"uArr",   0x21D1}, {"rArr",   0x21D2}, {"dArr",   0x21D3}, {"hArr",   0x21D4},
    /* Common Greek letters */
    {"alpha",  0x03B1}, {"beta",   0x03B2}, {"gamma",  0x03B3}, {"delta",  0x03B4},
    {"epsilon",0x03B5}, {"zeta",   0x03B6}, {"eta",    0x03B7}, {"theta",  0x03B8},
    {"iota",   0x03B9}, {"kappa",  0x03BA}, {"lambda", 0x03BB}, {"mu",     0x03BC},
    {"nu",     0x03BD}, {"xi",     0x03BE}, {"pi",     0x03C0}, {"rho",    0x03C1},
    {"sigma",  0x03C3}, {"tau",    0x03C4}, {"phi",    0x03C6}, {"chi",    0x03C7},
    {"psi",    0x03C8}, {"omega",  0x03C9},
    {"Alpha",  0x0391}, {"Beta",   0x0392}, {"Gamma",  0x0393}, {"Delta",  0x0394},
    {"Theta",  0x0398}, {"Lambda", 0x039B}, {"Pi",     0x03A0}, {"Sigma",  0x03A3},
    {"Phi",    0x03A6}, {"Psi",    0x03A8}, {"Omega",  0x03A9},
    {NULL,     0}
};

static char* hl_decode_entities(const char* src, size_t len) {
    char* out = (char*)malloc(len * 4 + 1);
    size_t i = 0, j = 0;
    while (i < len) {
        if (src[i] == '&') {
            if (i + 3 < len && src[i + 1] == '#') {
                size_t k = i + 2;
                unsigned int cp = 0;
                if (src[k] == 'x' || src[k] == 'X') {
                    k++;
                    while (k < len && isxdigit((unsigned char)src[k])) {
                        cp = (cp << 4) | (unsigned int)hl_hex_digit(src[k++]);
                    }
                } else {
                    while (k < len && isdigit((unsigned char)src[k])) {
                        cp = cp * 10 + (unsigned int)(src[k++] - '0');
                    }
                }
                if (k < len && src[k] == ';' && cp > 0 && cp <= 0x10FFFF) {
                    j += hl_encode_utf8(cp, out + j);
                    i = k + 1;
                    continue;
                }
            } else {
                size_t semi = i + 1;
                while (semi < len && semi - i <= 12 && isalnum((unsigned char)src[semi])) semi++;
                if (semi < len && src[semi] == ';' && semi > i + 1) {
                    size_t nlen = semi - (i + 1);
                    int matched = 0;
                    for (size_t e = 0; HL_ENTITIES[e].name != NULL; ++e) {
                        if (strlen(HL_ENTITIES[e].name) == nlen &&
                            strncmp(src + i + 1, HL_ENTITIES[e].name, nlen) == 0) {
                            j += hl_encode_utf8(HL_ENTITIES[e].cp, out + j);
                            i = semi + 1;
                            matched = 1;
                            break;
                        }
                    }
                    if (matched) continue;
                }
            }
        }
        out[j++] = src[i++];
    }
    out[j] = '\0';
    return out;
}

static void hl_node_free(HlNode* n) {
    if (!n) return;
    HlNode* c = n->first_child;
    while (c) {
        HlNode* nxt = c->next_sibling;
        hl_node_free(c);
        c = nxt;
    }
    if (n->gdip_img && g_gdip.ok) g_gdip.dispose_img(n->gdip_img);
    free(n->text);
    free(n->id_attr);
    free(n->class_attr);
    free(n->style_attr);
    free(n->href);
    free(n->src);
    free(n->alt);
    free(n);
}

static void hl_node_append(HlNode* parent, HlNode* child) {
    child->parent = parent;
    if (!parent->first_child) parent->first_child = parent->last_child = child;
    else { parent->last_child->next_sibling = child; parent->last_child = child; }
}

static int hl_is_void_tag(const char* t) {
    return hl_strieq(t, "br") || hl_strieq(t, "hr") || hl_strieq(t, "img") ||
           hl_strieq(t, "meta") || hl_strieq(t, "link") || hl_strieq(t, "input");
}

static const char* hl_stristr(const char* haystack, const char* needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0) return haystack;
    for (const char* p = haystack; *p; ++p) {
        if (_strnicmp(p, needle, nlen) == 0) return p;
    }
    return NULL;
}

static HlNode* hl_parse_html(const char* html, HlCssSheet* sheet) {
    HlNode* root = (HlNode*)calloc(1, sizeof(HlNode));
    strcpy_s(root->tag, sizeof(root->tag), "root");
    if (!html) return root;

    HlNode* stack[64];
    int sp = 0;
    stack[sp++] = root;

    const char* p = html;
    while (*p) {
        if (*p == '<') {
            if (strncmp(p, "<!--", 4) == 0) {
                const char* end = strstr(p + 4, "-->");
                p = end ? (end + 3) : (p + strlen(p));
                continue;
            }
            if (strncmp(p, "<!", 2) == 0) {
                const char* end = strchr(p + 2, '>');
                p = end ? (end + 1) : (p + strlen(p));
                continue;
            }
            p++;
            int is_close = 0;
            if (*p == '/') { is_close = 1; p++; }
            while (*p && isspace((unsigned char)*p)) p++;
            const char* tstart = p;
            while (*p && !isspace((unsigned char)*p) && *p != '>' && *p != '/') p++;
            char tag[24];
            size_t tlen = (size_t)(p - tstart);
            if (tlen >= sizeof(tag)) tlen = sizeof(tag) - 1;
            for (size_t i = 0; i < tlen; ++i) tag[i] = (char)tolower((unsigned char)tstart[i]);
            tag[tlen] = '\0';

            if (is_close) {
                const char* end = strchr(p, '>');
                p = end ? (end + 1) : (p + strlen(p));
                for (int k = sp - 1; k >= 1; --k) {
                    if (strcmp(stack[k]->tag, tag) == 0) { sp = k; break; }
                }
                continue;
            }

            HlNode* node = (HlNode*)calloc(1, sizeof(HlNode));
            strcpy_s(node->tag, sizeof(node->tag), tag);
            int self_close = hl_is_void_tag(tag);

            /* Parse attributes */
            while (*p && *p != '>') {
                while (*p && isspace((unsigned char)*p)) p++;
                if (*p == '/') { self_close = 1; p++; continue; }
                if (*p == '>') break;
                const char* astart = p;
                while (*p && !isspace((unsigned char)*p) && *p != '=' && *p != '>' && *p != '/') p++;
                char aname[32];
                size_t al = (size_t)(p - astart);
                if (al >= sizeof(aname)) al = sizeof(aname) - 1;
                for (size_t i = 0; i < al; ++i) aname[i] = (char)tolower((unsigned char)astart[i]);
                aname[al] = '\0';
                while (*p && isspace((unsigned char)*p)) p++;
                char* aval = NULL;
                if (*p == '=') {
                    p++;
                    while (*p && isspace((unsigned char)*p)) p++;
                    if (*p == '"' || *p == '\'') {
                        char q = *p++;
                        const char* vs = p;
                        while (*p && *p != q) p++;
                        aval = hl_decode_entities(vs, (size_t)(p - vs));
                        if (*p == q) p++;
                    } else {
                        const char* vs = p;
                        while (*p && !isspace((unsigned char)*p) && *p != '>') p++;
                        aval = hl_decode_entities(vs, (size_t)(p - vs));
                    }
                }
                if (aval) {
                    if (strcmp(aname, "style") == 0) { free(node->style_attr); node->style_attr = aval; }
                    else if (strcmp(aname, "id") == 0) { free(node->id_attr); node->id_attr = aval; }
                    else if (strcmp(aname, "class") == 0) { free(node->class_attr); node->class_attr = aval; }
                    else if (strcmp(aname, "href") == 0) { free(node->href); node->href = aval; }
                    else if (strcmp(aname, "src") == 0) { free(node->src); node->src = aval; }
                    else if (strcmp(aname, "alt") == 0) { free(node->alt); node->alt = aval; }
                    else if (strcmp(aname, "width") == 0) { if (strchr(aval, '%')) { node->attr_w_pct = atoi(aval); node->attr_w = 0; } else { node->attr_w = atoi(aval); node->attr_w_pct = 0; } free(aval); }
                    else if (strcmp(aname, "height") == 0) { node->attr_h = atoi(aval); free(aval); }
                    else free(aval);
                }
            }
            if (*p == '>') p++;

            /* Parse <style>...</style> into CSS sheet; skip <script>/<title> contents */
            if (strcmp(tag, "script") == 0 || strcmp(tag, "style") == 0 || strcmp(tag, "title") == 0) {
                char close_seq[32];
                snprintf(close_seq, sizeof(close_seq), "</%s", tag);
                const char* end = hl_stristr(p, close_seq);
                if (strcmp(tag, "style") == 0 && sheet) {
                    size_t css_len = end ? (size_t)(end - p) : strlen(p);
                    hl_css_parse(sheet, p, css_len);
                }
                if (end) {
                    const char* gt = strchr(end, '>');
                    p = gt ? (gt + 1) : (end + strlen(close_seq));
                } else {
                    p += strlen(p);
                }
                hl_node_free(node);
                continue;
            }

            /* Auto-close sibling <td>/<th>/<tr>/<li> if unclosed */
            if ((strcmp(tag, "td") == 0 || strcmp(tag, "th") == 0) && sp > 1 &&
                (strcmp(stack[sp - 1]->tag, "td") == 0 || strcmp(stack[sp - 1]->tag, "th") == 0)) {
                sp--;
            } else if (strcmp(tag, "tr") == 0 && sp > 1 && strcmp(stack[sp - 1]->tag, "tr") == 0) {
                sp--;
            } else if (strcmp(tag, "li") == 0 && sp > 1 && strcmp(stack[sp - 1]->tag, "li") == 0) {
                sp--;
            }

            hl_node_append(stack[sp - 1], node);
            if (!self_close && sp < 63) {
                stack[sp++] = node;
            }
        } else {
            const char* start = p;
            while (*p && *p != '<') p++;
            HlNode* tn = (HlNode*)calloc(1, sizeof(HlNode));
            tn->is_text = 1;
            tn->text = hl_decode_entities(start, (size_t)(p - start));
            hl_node_append(stack[sp - 1], tn);
        }
    }
    return root;
}

/* ---- Local Image Loader ---- */
static void hl_load_images_rec(NpHtmlLite* hl, HlNode* n) {
    if (!n) return;
    if (!n->is_text && strcmp(n->tag, "img") == 0 && n->src && n->src[0]) {
        if (hl_gdip_init()) {
            char path[1024];
            if (hl->base_dir && hl->base_dir[0] &&
                !(n->src[0] == '/' || n->src[0] == '\\' || (isalpha((unsigned char)n->src[0]) && n->src[1] == ':'))) {
                snprintf(path, sizeof(path), "%s\\%s", hl->base_dir, n->src);
            } else {
                snprintf(path, sizeof(path), "%s", n->src);
            }
            wchar_t* wp = hl_u8_to_w(path);
            void* img = NULL;
            if (g_gdip.create_bmp(wp, &img) == 0 && img) {
                UINT iw = 0, ih = 0;
                g_gdip.get_w(img, &iw);
                g_gdip.get_h(img, &ih);
                n->gdip_img = img;
                n->img_w = (int)iw;
                n->img_h = (int)ih;
            }
            free(wp);
        }
    }
    for (HlNode* c = n->first_child; c; c = c->next_sibling) {
        hl_load_images_rec(hl, c);
    }
}

/* ---- Layout & GDI Renderer ---- */
typedef struct HlRenderCtx {
    NpHtmlLite* hl;
    HDC hdc;
    int draw; /* 0=measure only, 1=draw */
    int scroll_y;
} HlRenderCtx;

static HFONT hl_get_font(NpHtmlLite* hl, const HlStyle* st) {
    const char* fam = st->font_family[0] ? st->font_family : "Segoe UI";
    double z = (hl && hl->zoom > 0.1) ? hl->zoom : 1.0;
    int eff_size = (int)(st->font_size * z + 0.5);
    if (eff_size < 6) eff_size = 6;
    if (hl) {
        for (int i = 0; i < hl->font_cache_count; ++i) {
            HlFontCacheEntry* e = &hl->font_cache[i];
            if (e->size == eff_size && e->bold == st->bold &&
                e->italic == st->italic && e->underline == st->underline &&
                e->strike == st->strike && strcmp(e->family, fam) == 0) {
                return e->hfont;
            }
        }
    }
    wchar_t* wf = hl_u8_to_w(fam);
    HFONT f = CreateFontW(-eff_size, 0, 0, 0,
                          st->bold ? FW_BOLD : FW_NORMAL,
                          st->italic ? TRUE : FALSE,
                          st->underline ? TRUE : FALSE,
                          st->strike ? TRUE : FALSE,
                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                          CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                          DEFAULT_PITCH | FF_DONTCARE, wf);
    free(wf);
    if (hl) {
        int slot = hl->font_cache_count;
        if (slot >= HL_FONT_CACHE_MAX) {
            DeleteObject(hl->font_cache[0].hfont);
            memmove(&hl->font_cache[0], &hl->font_cache[1], (HL_FONT_CACHE_MAX - 1) * sizeof(HlFontCacheEntry));
            slot = HL_FONT_CACHE_MAX - 1;
        } else {
            hl->font_cache_count++;
        }
        HlFontCacheEntry* e = &hl->font_cache[slot];
        snprintf(e->family, sizeof(e->family), "%s", fam);
        e->size = eff_size;
        e->bold = st->bold;
        e->italic = st->italic;
        e->underline = st->underline;
        e->strike = st->strike;
        e->hfont = f;
    }
    return f;
}

static void hl_clear_font_cache(NpHtmlLite* hl) {
    if (!hl) return;
    for (int i = 0; i < hl->font_cache_count; ++i) {
        if (hl->font_cache[i].hfont) DeleteObject(hl->font_cache[i].hfont);
    }
    hl->font_cache_count = 0;
}

static void hl_record_anchor(NpHtmlLite* hl, const char* id, int y) {
    if (!hl || !id || !*id) return;
    if (hl->anchor_count >= hl->anchor_cap) {
        int nc = hl->anchor_cap ? hl->anchor_cap * 2 : 16;
        hl->anchors = (HlAnchor*)realloc(hl->anchors, (size_t)nc * sizeof(HlAnchor));
        hl->anchor_cap = nc;
    }
    hl->anchors[hl->anchor_count].id = _strdup(id);
    hl->anchors[hl->anchor_count].y = y;
    hl->anchor_count++;
}

static void hl_clear_anchors(NpHtmlLite* hl) {
    if (!hl) return;
    for (int i = 0; i < hl->anchor_count; ++i) free(hl->anchors[i].id);
    hl->anchor_count = 0;
}

static void hl_record_link(NpHtmlLite* hl, int x, int y, int w, int h, const char* href) {
    if (!href || !*href) return;
    if (hl->link_count >= hl->link_cap) {
        int nc = hl->link_cap ? hl->link_cap * 2 : 16;
        hl->links = (HlLinkRect*)realloc(hl->links, (size_t)nc * sizeof(HlLinkRect));
        hl->link_cap = nc;
    }
    HlLinkRect* lr = &hl->links[hl->link_count++];
    lr->rc.left = x; lr->rc.top = y; lr->rc.right = x + w; lr->rc.bottom = y + h;
    lr->href = _strdup(href);
}

static int hl_is_block_tag(const char* t) {
    return strcmp(t, "div") == 0 || strcmp(t, "p") == 0 || strcmp(t, "section") == 0 ||
           strcmp(t, "header") == 0 || strcmp(t, "footer") == 0 || strcmp(t, "blockquote") == 0 ||
           strcmp(t, "pre") == 0 || strcmp(t, "hr") == 0 || strcmp(t, "table") == 0 ||
           strcmp(t, "ul") == 0 || strcmp(t, "ol") == 0 || strcmp(t, "li") == 0 ||
           strcmp(t, "body") == 0 || strcmp(t, "html") == 0 ||
           (t[0] == 'h' && t[1] >= '1' && t[1] <= '6' && t[2] == '\0');
}

static HlStyle hl_default_style(void) {
    HlStyle st;
    memset(&st, 0, sizeof(st));
    st.color = RGB(30, 41, 59);
    strcpy_s(st.font_family, sizeof(st.font_family), "Segoe UI");
    st.font_size = 15;
    st.line_extra = 4;
    return st;
}

static HlStyle hl_inherit_style(const NpHtmlLite* hl, const HlStyle* parent, const HlNode* n) {
    HlStyle st = *parent;
    /* Non-inherited box properties reset */
    st.has_bg = 0;
    st.pad_t = st.pad_r = st.pad_b = st.pad_l = 0;
    st.mar_t = st.mar_r = st.mar_b = st.mar_l = 0;
    st.border_w = 0;
    st.border_l_w = 0;
    st.border_b_w = 0;
    st.width = 0;
    st.height = 0;
    st.display_none = 0;
    st.v_align = 0;

    const char* t = n->tag;
    if (strcmp(t, "h1") == 0) { st.font_size = 26; st.bold = 1; st.mar_t = 10; st.mar_b = 8; }
    else if (strcmp(t, "h2") == 0) { st.font_size = 21; st.bold = 1; st.mar_t = 10; st.mar_b = 6; }
    else if (strcmp(t, "h3") == 0) { st.font_size = 18; st.bold = 1; st.mar_t = 8; st.mar_b = 4; }
    else if (strcmp(t, "h4") == 0) { st.font_size = 16; st.bold = 1; st.mar_t = 6; st.mar_b = 4; }
    else if (strcmp(t, "h5") == 0) { st.font_size = 14; st.bold = 1; st.mar_t = 6; st.mar_b = 4; }
    else if (strcmp(t, "h6") == 0) { st.font_size = 13; st.bold = 1; st.mar_t = 4; st.mar_b = 4; }
    else if (strcmp(t, "p") == 0) { st.mar_t = 4; st.mar_b = 8; }
    else if (strcmp(t, "b") == 0 || strcmp(t, "strong") == 0) { st.bold = 1; }
    else if (strcmp(t, "i") == 0 || strcmp(t, "em") == 0) { st.italic = 1; }
    else if (strcmp(t, "u") == 0) { st.underline = 1; }
    else if (strcmp(t, "s") == 0 || strcmp(t, "del") == 0 || strcmp(t, "strike") == 0) { st.strike = 1; }
    else if (strcmp(t, "mark") == 0) {
        st.has_bg = 1; st.bg = RGB(254, 240, 138);
        st.color = RGB(113, 63, 18);
        st.pad_l = 2; st.pad_r = 2;
    } else if (strcmp(t, "small") == 0) {
        int sz = (parent->font_size * 85) / 100;
        st.font_size = sz < 8 ? 8 : sz;
    } else if (strcmp(t, "sup") == 0) {
        int sz = (parent->font_size * 72) / 100;
        st.font_size = sz < 8 ? 8 : sz;
        st.v_align = 1;
    } else if (strcmp(t, "sub") == 0) {
        int sz = (parent->font_size * 72) / 100;
        st.font_size = sz < 8 ? 8 : sz;
        st.v_align = -1;
    } else if (strcmp(t, "code") == 0) {
        strcpy_s(st.font_family, sizeof(st.font_family), "Consolas");
        st.has_bg = 1; st.bg = RGB(241, 245, 249);
        st.pad_l = 3; st.pad_r = 3;
    } else if (strcmp(t, "pre") == 0) {
        strcpy_s(st.font_family, sizeof(st.font_family), "Consolas");
        st.font_size = 13;
        st.has_bg = 1; st.bg = RGB(241, 245, 249);
        st.pad_t = st.pad_r = st.pad_b = st.pad_l = 10;
        st.mar_t = 6; st.mar_b = 8;
        st.border_w = 1; st.border_color = RGB(203, 213, 225);
    } else if (strcmp(t, "blockquote") == 0) {
        st.italic = 1; st.color = RGB(71, 85, 105);
        st.has_bg = 1; st.bg = RGB(248, 250, 252);
        st.pad_t = 6; st.pad_b = 6; st.pad_l = 12; st.pad_r = 8;
        st.mar_t = 6; st.mar_b = 8; st.mar_l = 8;
        st.border_l_w = 3; st.border_l_color = RGB(148, 163, 184);
    } else if (strcmp(t, "kbd") == 0) {
        strcpy_s(st.font_family, sizeof(st.font_family), "Consolas");
        st.font_size = st.font_size > 11 ? st.font_size - 2 : 10;
        st.has_bg = 1; st.bg = RGB(226, 232, 240); st.color = RGB(30, 41, 59);
    } else if (strcmp(t, "dt") == 0) {
        st.bold = 1; st.mar_t = 6; st.mar_b = 2;
    } else if (strcmp(t, "dd") == 0) {
        st.mar_l = 24; st.mar_b = 6;
    } else if (strcmp(t, "a") == 0) {
        st.color = RGB(37, 99, 235);
        st.underline = 1;
    } else if (strcmp(t, "ul") == 0 || strcmp(t, "ol") == 0) {
        st.mar_t = 4; st.mar_b = 8; st.pad_l = 22;
    } else if (strcmp(t, "li") == 0) {
        st.mar_b = 4;
    } else if (strcmp(t, "table") == 0) {
        st.mar_t = 6; st.mar_b = 10;
        st.border_w = 1; st.border_color = RGB(203, 213, 225);
    } else if (strcmp(t, "th") == 0) {
        st.bold = 1; st.has_bg = 1; st.bg = RGB(241, 245, 249);
        st.pad_t = 6; st.pad_b = 6; st.pad_l = 8; st.pad_r = 8;
        st.border_w = 1; st.border_color = RGB(203, 213, 225);
    } else if (strcmp(t, "td") == 0) {
        st.pad_t = 6; st.pad_b = 6; st.pad_l = 8; st.pad_r = 8;
        st.border_w = 1; st.border_color = RGB(203, 213, 225);
    } else if (strcmp(t, "body") == 0) {
        st.pad_t = st.pad_r = st.pad_b = st.pad_l = 14;
    }

    /* Cascade: <style> stylesheet rules (sorted by specificity), then HTML attrs, then inline style="" */
    if (hl) hl_apply_css_sheet(&st, &hl->sheet, n);
    if (n->attr_w_pct > 0) { st.width_pct = n->attr_w_pct; st.width = 0; }
    else if (n->attr_w > 0) { st.width = n->attr_w; st.width_pct = 0; }
    if (n->attr_h > 0) st.height = n->attr_h;
    if (n->style_attr) hl_apply_inline_style(&st, n->style_attr);
    return st;
}

/* Inline flow cursor */
typedef struct HlFlow {
    int x0;
    int max_w;
    int cx;
    int cy;
    int line_h;
    int in_pre;
} HlFlow;

static void hl_flow_newline(HlFlow* fl, int default_h) {
    int lh = fl->line_h > 0 ? fl->line_h : default_h;
    fl->cy += lh;
    fl->cx = fl->x0;
    fl->line_h = 0;
}

static void hl_render_node(HlRenderCtx* ctx, HlNode* n, const HlStyle* parent_st, HlFlow* fl, const char* active_href);

static void hl_render_text(HlRenderCtx* ctx, const char* txt, const HlStyle* st, HlFlow* fl, const char* active_href) {
    if (!txt || !*txt) return;
    HFONT font = hl_get_font(ctx->hl, st);
    HFONT old_f = (HFONT)SelectObject(ctx->hdc, font);
    TEXTMETRICW tm;
    GetTextMetricsW(ctx->hdc, &tm);
    int y_off = 0;
    if (st->v_align > 0) {
        /* Superscript: raise slightly above the line top */
        y_off = -(tm.tmHeight / 5);
    } else if (st->v_align < 0) {
        /* Subscript: drop below the normal baseline */
        y_off = (tm.tmHeight * 2) / 3;
    }
    int lh = tm.tmHeight + st->line_extra + (y_off > 0 ? y_off : 0);

    const char* p = txt;
    while (*p) {
        if (fl->in_pre && *p == '\n') {
            hl_flow_newline(fl, lh);
            p++;
            continue;
        }
        if (!fl->in_pre && isspace((unsigned char)*p)) {
            while (*p && isspace((unsigned char)*p)) p++;
            if (fl->cx == fl->x0) continue; /* skip leading space on new line */
            /* Emit single space */
            SIZE sp_sz;
            GetTextExtentPoint32W(ctx->hdc, L" ", 1, &sp_sz);
            if (fl->cx + sp_sz.cx <= fl->x0 + fl->max_w) {
                if (ctx->draw && st->has_bg) {
                    RECT bgr = { fl->cx, fl->cy - ctx->scroll_y, fl->cx + sp_sz.cx, fl->cy + tm.tmHeight - ctx->scroll_y };
                    HBRUSH br = CreateSolidBrush(st->bg);
                    FillRect(ctx->hdc, &bgr, br);
                    DeleteObject(br);
                }
                fl->cx += sp_sz.cx;
            }
            continue;
        }

        const char* ws = p;
        if (fl->in_pre) {
            while (*p && *p != '\n') p++;
        } else {
            while (*p && !isspace((unsigned char)*p)) p++;
        }
        size_t wlen = (size_t)(p - ws);
        if (wlen == 0) continue;

        char* word_u8 = (char*)malloc(wlen + 1);
        memcpy(word_u8, ws, wlen);
        word_u8[wlen] = '\0';
        wchar_t* ww = hl_u8_to_w(word_u8);
        int wchars = (int)wcslen(ww);
        SIZE sz;
        GetTextExtentPoint32W(ctx->hdc, ww, wchars, &sz);

        int draw_w = sz.cx + st->pad_l + st->pad_r;
        if (!fl->in_pre && fl->cx > fl->x0 && fl->cx + draw_w > fl->x0 + fl->max_w) {
            hl_flow_newline(fl, lh);
        }

        int avail_w = fl->max_w - st->pad_l - st->pad_r;
        if (avail_w < 16) avail_w = 16;
        if (!fl->in_pre && draw_w > fl->max_w && wchars > 1) {
            /* Wrap overly long unbreakable tokens (e.g. file paths, URLs) cleanly inside max_w */
            int pos = 0;
            while (pos < wchars) {
                if (fl->cx > fl->x0) hl_flow_newline(fl, lh);
                int lo = 1, hi = wchars - pos, best = 1;
                while (lo <= hi) {
                    int mid = (lo + hi) / 2;
                    SIZE csz;
                    GetTextExtentPoint32W(ctx->hdc, ww + pos, mid, &csz);
                    if (csz.cx <= avail_w) { best = mid; lo = mid + 1; }
                    else { hi = mid - 1; }
                }
                /* Prefer breaking right after a path separator when possible */
                if (pos + best < wchars && best > 4) {
                    for (int k = best - 1; k >= best / 2; --k) {
                        wchar_t ch = ww[pos + k];
                        if (ch == L'/' || ch == L'\\' || ch == L'-' || ch == L'_') {
                            best = k + 1;
                            break;
                        }
                    }
                }
                SIZE csz;
                GetTextExtentPoint32W(ctx->hdc, ww + pos, best, &csz);
                int chunk_w = csz.cx + st->pad_l + st->pad_r;
                int draw_x = fl->cx;
                if (ctx->draw) {
                    int sy = fl->cy + y_off - ctx->scroll_y;
                    if (st->has_bg) {
                        RECT bgr = { draw_x, sy, draw_x + chunk_w, sy + tm.tmHeight };
                        HBRUSH br = CreateSolidBrush(st->bg);
                        FillRect(ctx->hdc, &bgr, br);
                        DeleteObject(br);
                    }
                    SetBkMode(ctx->hdc, TRANSPARENT);
                    SetTextColor(ctx->hdc, st->color);
                    TextOutW(ctx->hdc, draw_x + st->pad_l, sy, ww + pos, best);
                    if (active_href) {
                        hl_record_link(ctx->hl, draw_x, fl->cy + y_off, chunk_w, tm.tmHeight, active_href);
                    }
                }
                fl->cx += chunk_w;
                if (lh > fl->line_h) fl->line_h = lh;
                pos += best;
            }
        } else {
            int draw_x = fl->cx;
            if (ctx->draw) {
                int sy = fl->cy + y_off - ctx->scroll_y;
                if (st->has_bg) {
                    RECT bgr = { draw_x, sy, draw_x + draw_w, sy + tm.tmHeight };
                    HBRUSH br = CreateSolidBrush(st->bg);
                    FillRect(ctx->hdc, &bgr, br);
                    DeleteObject(br);
                }
                SetBkMode(ctx->hdc, TRANSPARENT);
                SetTextColor(ctx->hdc, st->color);
                TextOutW(ctx->hdc, draw_x + st->pad_l, sy, ww, wchars);
                if (active_href) {
                    hl_record_link(ctx->hl, draw_x, fl->cy + y_off, draw_w, tm.tmHeight, active_href);
                }
            }
            fl->cx += draw_w;
            if (lh > fl->line_h) fl->line_h = lh;
        }

        free(ww);
        free(word_u8);
    }

    SelectObject(ctx->hdc, old_f);
}

static void hl_render_table(HlRenderCtx* ctx, HlNode* table, const HlStyle* st, HlFlow* fl) {
    /* Collect all <tr> nodes (directly or inside <thead>/<tbody>) */
    HlNode* rows[128];
    int rcnt = 0;
    for (HlNode* c = table->first_child; c && rcnt < 128; c = c->next_sibling) {
        if (c->is_text) continue;
        if (strcmp(c->tag, "tr") == 0) rows[rcnt++] = c;
        else if (strcmp(c->tag, "thead") == 0 || strcmp(c->tag, "tbody") == 0 || strcmp(c->tag, "tfoot") == 0) {
            for (HlNode* rc2 = c->first_child; rc2 && rcnt < 128; rc2 = rc2->next_sibling) {
                if (!rc2->is_text && strcmp(rc2->tag, "tr") == 0) rows[rcnt++] = rc2;
            }
        }
    }
    if (rcnt == 0) return;

    int max_cols = 0;
    for (int r = 0; r < rcnt; ++r) {
        int cc = 0;
        for (HlNode* td = rows[r]->first_child; td; td = td->next_sibling) {
            if (!td->is_text && (strcmp(td->tag, "td") == 0 || strcmp(td->tag, "th") == 0)) cc++;
        }
        if (cc > max_cols) max_cols = cc;
    }
    if (max_cols == 0) return;

    if (max_cols > 32) max_cols = 32;
    int tbl_w = fl->max_w;
    if (st->width_pct > 0 && st->width_pct <= 100) tbl_w = (fl->max_w * st->width_pct) / 100;
    else if (st->width > 0 && st->width < fl->max_w) tbl_w = st->width;

    /* Resolve per-column widths from explicit width (px or %) on first row cells, else split remaining */
    int col_widths[32];
    for (int c = 0; c < max_cols; ++c) col_widths[c] = 0;
    {
        HlStyle r0_st = hl_inherit_style(ctx->hl, st, rows[0]);
        int ci = 0;
        for (HlNode* td = rows[0]->first_child; td && ci < max_cols; td = td->next_sibling) {
            if (!td->is_text && (strcmp(td->tag, "td") == 0 || strcmp(td->tag, "th") == 0)) {
                HlStyle cst = hl_inherit_style(ctx->hl, &r0_st, td);
                if (cst.width_pct > 0 && cst.width_pct <= 100) {
                    col_widths[ci] = (tbl_w * cst.width_pct) / 100;
                } else if (cst.width > 0) {
                    col_widths[ci] = cst.width;
                }
                if (col_widths[ci] > 0 && col_widths[ci] < 30) col_widths[ci] = 30;
                ci++;
            }
        }
        int used_w = 0, auto_cnt = 0;
        for (int c = 0; c < max_cols; ++c) {
            if (col_widths[c] > 0) used_w += col_widths[c];
            else auto_cnt++;
        }
        if (auto_cnt > 0) {
            int rem = tbl_w - used_w;
            int each = (rem > auto_cnt * 30) ? (rem / auto_cnt) : 30;
            for (int c = 0; c < max_cols; ++c) {
                if (col_widths[c] == 0) col_widths[c] = each;
            }
        }
        int total_w = 0;
        for (int c = 0; c < max_cols; ++c) total_w += col_widths[c];
        if (total_w > 0 && total_w != tbl_w) {
            if (total_w > tbl_w) {
                int acc = 0;
                for (int c = 0; c < max_cols; ++c) {
                    col_widths[c] = (c == max_cols - 1) ? (tbl_w - acc) : ((col_widths[c] * tbl_w) / total_w);
                    if (col_widths[c] < 30) col_widths[c] = 30;
                    acc += col_widths[c];
                }
            } else {
                col_widths[max_cols - 1] += (tbl_w - total_w);
            }
        }
    }

    int y = fl->cy + st->mar_t;
    int x0 = fl->x0 + st->mar_l;

    for (int r = 0; r < rcnt; ++r) {
        HlStyle tr_st = hl_inherit_style(ctx->hl, st, rows[r]);
        HlNode* cells[32];
        int cc = 0;
        for (HlNode* td = rows[r]->first_child; td && cc < 32; td = td->next_sibling) {
            if (!td->is_text && (strcmp(td->tag, "td") == 0 || strcmp(td->tag, "th") == 0)) {
                cells[cc++] = td;
            }
        }
        /* Pass 1: Measure row height using per-column widths */
        int row_h = 24;
        for (int c = 0; c < cc && c < max_cols; ++c) {
            HlStyle cst = hl_inherit_style(ctx->hl, &tr_st, cells[c]);
            HlFlow cf = { 0, col_widths[c] - cst.pad_l - cst.pad_r, 0, 0, 0, 0 };
            if (cf.max_w < 16) cf.max_w = 16;
            HlRenderCtx mctx = { ctx->hl, ctx->hdc, 0, 0 };
            for (HlNode* k = cells[c]->first_child; k; k = k->next_sibling) {
                hl_render_node(&mctx, k, &cst, &cf, NULL);
            }
            if (cf.cx > cf.x0 || cf.line_h > 0) hl_flow_newline(&cf, cst.font_size + cst.line_extra);
            int ch = cf.cy + cst.pad_t + cst.pad_b;
            if (ch > row_h) row_h = ch;
        }
        /* Pass 2: Draw cells with hard clipping inside each cell rect */
        int cx = x0;
        for (int c = 0; c < max_cols; ++c) {
            int cw = col_widths[c];
            HlStyle cst = (c < cc) ? hl_inherit_style(ctx->hl, &tr_st, cells[c]) : tr_st;
            if (ctx->draw) {
                RECT cell_rc = { cx, y - ctx->scroll_y, cx + cw, y + row_h - ctx->scroll_y };
                if (cst.has_bg) {
                    HBRUSH br = CreateSolidBrush(cst.bg);
                    FillRect(ctx->hdc, &cell_rc, br);
                    DeleteObject(br);
                } else if (tr_st.has_bg) {
                    HBRUSH br = CreateSolidBrush(tr_st.bg);
                    FillRect(ctx->hdc, &cell_rc, br);
                    DeleteObject(br);
                }
                if (cst.border_w > 0 || st->border_w > 0) {
                    HBRUSH bbr = CreateSolidBrush(cst.border_w > 0 ? cst.border_color : st->border_color);
                    FrameRect(ctx->hdc, &cell_rc, bbr);
                    DeleteObject(bbr);
                }
            }
            if (c < cc) {
                int saved_dc = ctx->draw ? SaveDC(ctx->hdc) : 0;
                if (ctx->draw) {
                    IntersectClipRect(ctx->hdc, cx + 1, y - ctx->scroll_y + 1, cx + cw - 1, y + row_h - ctx->scroll_y - 1);
                }
                HlFlow cf = { cx + cst.pad_l, cw - cst.pad_l - cst.pad_r, cx + cst.pad_l, y + cst.pad_t, 0, 0 };
                if (cf.max_w < 16) cf.max_w = 16;
                for (HlNode* k = cells[c]->first_child; k; k = k->next_sibling) {
                    hl_render_node(ctx, k, &cst, &cf, NULL);
                }
                if (ctx->draw && saved_dc) {
                    RestoreDC(ctx->hdc, saved_dc);
                }
            }
            cx += cw;
        }
        y += row_h;
    }

    fl->cy = y + st->mar_b;
    fl->cx = fl->x0;
    fl->line_h = 0;
}

static void hl_render_node(HlRenderCtx* ctx, HlNode* n, const HlStyle* parent_st, HlFlow* fl, const char* active_href) {
    if (!n) return;
    if (n->is_text) {
        hl_render_text(ctx, n->text, parent_st, fl, active_href);
        return;
    }

    const char* t = n->tag;
    if (strcmp(t, "br") == 0) {
        hl_flow_newline(fl, parent_st->font_size + parent_st->line_extra);
        return;
    }
    if (strcmp(t, "hr") == 0) {
        if (fl->cx > fl->x0) hl_flow_newline(fl, parent_st->font_size + parent_st->line_extra);
        fl->cy += 6;
        if (ctx->draw) {
            RECT r = { fl->x0, fl->cy - ctx->scroll_y, fl->x0 + fl->max_w, fl->cy + 1 - ctx->scroll_y };
            HBRUSH br = CreateSolidBrush(RGB(203, 213, 225));
            FillRect(ctx->hdc, &r, br);
            DeleteObject(br);
        }
        fl->cy += 8;
        return;
    }

    HlStyle st = hl_inherit_style(ctx->hl, parent_st, n);
    if (st.display_none) return;
    if (ctx->draw && n->id_attr && n->id_attr[0]) {
        hl_record_anchor(ctx->hl, n->id_attr, fl->cy);
    }
    const char* href = (strcmp(t, "a") == 0 && n->href) ? n->href : active_href;

    if (strcmp(t, "img") == 0) {
        int iw = n->img_w > 0 ? n->img_w : 64;
        int ih = n->img_h > 0 ? n->img_h : 64;
        if (st.width > 0 && st.height > 0) { iw = st.width; ih = st.height; }
        else if (st.width > 0 && n->img_w > 0) { ih = (n->img_h * st.width) / n->img_w; iw = st.width; }
        else if (st.height > 0 && n->img_h > 0) { iw = (n->img_w * st.height) / n->img_h; ih = st.height; }
        if (iw > fl->max_w) { ih = (ih * fl->max_w) / iw; iw = fl->max_w; }

        if (fl->cx > fl->x0 && fl->cx + iw > fl->x0 + fl->max_w) {
            hl_flow_newline(fl, st.font_size + st.line_extra);
        }
        if (ctx->draw) {
            int sy = fl->cy - ctx->scroll_y;
            if (n->gdip_img && g_gdip.ok) {
                void* gfx = NULL;
                if (g_gdip.create_gfx(ctx->hdc, &gfx) == 0 && gfx) {
                    g_gdip.draw_img(gfx, n->gdip_img, fl->cx, sy, iw, ih);
                    g_gdip.delete_gfx(gfx);
                }
            } else {
                RECT pr = { fl->cx, sy, fl->cx + iw, sy + ih };
                HBRUSH br = CreateSolidBrush(RGB(241, 245, 249));
                FillRect(ctx->hdc, &pr, br);
                DeleteObject(br);
                FrameRect(ctx->hdc, &pr, (HBRUSH)GetStockObject(GRAY_BRUSH));
                if (n->alt && n->alt[0]) {
                    HFONT af = hl_get_font(ctx->hl, &st);
                    HFONT oaf = (HFONT)SelectObject(ctx->hdc, af);
                    SetBkMode(ctx->hdc, TRANSPARENT);
                    SetTextColor(ctx->hdc, RGB(100, 116, 139));
                    wchar_t* wa = hl_u8_to_w(n->alt);
                    RECT tr = { pr.left + 4, pr.top + 4, pr.right - 4, pr.bottom - 4 };
                    DrawTextW(ctx->hdc, wa, -1, &tr, DT_CENTER | DT_VCENTER | DT_WORDBREAK | DT_END_ELLIPSIS);
                    free(wa);
                    SelectObject(ctx->hdc, oaf);
                }
            }
        }
        fl->cx += iw + 4;
        if (ih + 4 > fl->line_h) fl->line_h = ih + 4;
        return;
    }

    if (strcmp(t, "table") == 0) {
        if (fl->cx > fl->x0) hl_flow_newline(fl, st.font_size + st.line_extra);
        hl_render_table(ctx, n, &st, fl);
        return;
    }

    if (hl_is_block_tag(t) || strcmp(t, "root") == 0) {
        if (fl->cx > fl->x0) hl_flow_newline(fl, st.font_size + st.line_extra);
        fl->cy += st.mar_t;

        int box_x = fl->x0 + st.mar_l;
        int box_w = fl->max_w - st.mar_l - st.mar_r;
        if (st.width > 0 && st.width < box_w) box_w = st.width;
        if (box_w < 20) box_w = 20;
        int box_y = fl->cy;

        /* Measure box height first if it needs a background or border */
        if (ctx->draw && (st.has_bg || st.border_w > 0 || st.border_l_w > 0 || st.border_b_w > 0)) {
            HlFlow mf = { box_x + st.pad_l, box_w - st.pad_l - st.pad_r, box_x + st.pad_l, box_y + st.pad_t, 0, (strcmp(t, "pre") == 0) };
            HlRenderCtx mctx = { ctx->hl, ctx->hdc, 0, 0 };
            for (HlNode* c = n->first_child; c; c = c->next_sibling) {
                hl_render_node(&mctx, c, &st, &mf, href);
            }
            if (mf.cx > mf.x0 || mf.line_h > 0) hl_flow_newline(&mf, st.font_size + st.line_extra);
            int box_h = (mf.cy - box_y) + st.pad_b;
            RECT br_rc = { box_x, box_y - ctx->scroll_y, box_x + box_w, box_y + box_h - ctx->scroll_y };
            if (st.has_bg) {
                HBRUSH br = CreateSolidBrush(st.bg);
                FillRect(ctx->hdc, &br_rc, br);
                DeleteObject(br);
            }
            if (st.border_w > 0) {
                HBRUSH bbr = CreateSolidBrush(st.border_color);
                FrameRect(ctx->hdc, &br_rc, bbr);
                DeleteObject(bbr);
            }
            if (st.border_l_w > 0) {
                RECT lrc = { br_rc.left, br_rc.top, br_rc.left + st.border_l_w, br_rc.bottom };
                HBRUSH lbr = CreateSolidBrush(st.border_l_color);
                FillRect(ctx->hdc, &lrc, lbr);
                DeleteObject(lbr);
            }
            if (st.border_b_w > 0) {
                RECT brc = { br_rc.left, br_rc.bottom - st.border_b_w, br_rc.right, br_rc.bottom };
                HBRUSH bbr = CreateSolidBrush(st.border_b_color);
                FillRect(ctx->hdc, &brc, bbr);
                DeleteObject(bbr);
            }
        }

        HlFlow sub = { box_x + st.pad_l, box_w - st.pad_l - st.pad_r, box_x + st.pad_l, box_y + st.pad_t, 0, (strcmp(t, "pre") == 0) };
        if (sub.max_w < 20) sub.max_w = 20;

        /* Render list markers for <ul>/<ol> children */
        if (strcmp(t, "ul") == 0 || strcmp(t, "ol") == 0) {
            int is_ol = (strcmp(t, "ol") == 0);
            int idx = 1;
            for (HlNode* c = n->first_child; c; c = c->next_sibling) {
                if (!c->is_text && strcmp(c->tag, "li") == 0) {
                    if (ctx->draw) {
                        HFONT f = hl_get_font(ctx->hl, &st);
                        HFONT of = (HFONT)SelectObject(ctx->hdc, f);
                        SetBkMode(ctx->hdc, TRANSPARENT);
                        SetTextColor(ctx->hdc, st.color);
                        wchar_t mark[16];
                        if (is_ol) swprintf(mark, 16, L"%d.", idx);
                        else wcscpy_s(mark, 16, L"\x2022");
                        TextOutW(ctx->hdc, sub.x0 - 16, sub.cy - ctx->scroll_y, mark, (int)wcslen(mark));
                        SelectObject(ctx->hdc, of);
                    }
                    idx++;
                }
                hl_render_node(ctx, c, &st, &sub, href);
            }
        } else {
            for (HlNode* c = n->first_child; c; c = c->next_sibling) {
                hl_render_node(ctx, c, &st, &sub, href);
            }
        }

        if (sub.cx > sub.x0 || sub.line_h > 0) hl_flow_newline(&sub, st.font_size + st.line_extra);
        fl->cy = sub.cy + st.pad_b + st.mar_b;
        fl->cx = fl->x0;
        fl->line_h = 0;
    } else {
        /* Inline element */
        for (HlNode* c = n->first_child; c; c = c->next_sibling) {
            hl_render_node(ctx, c, &st, fl, href);
        }
    }
}

static void hl_clear_links(NpHtmlLite* hl) {
    for (int i = 0; i < hl->link_count; ++i) free(hl->links[i].href);
    hl->link_count = 0;
}

static void hl_update_scrollbars(NpHtmlLite* hl) {
    if (!hl || !hl->hwnd) return;
    RECT rc;
    GetClientRect(hl->hwnd, &rc);
    int ch = rc.bottom - rc.top;
    if (hl->scroll_y > hl->content_h - ch) hl->scroll_y = hl->content_h - ch;
    if (hl->scroll_y < 0) hl->scroll_y = 0;

    SCROLLINFO si;
    memset(&si, 0, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = hl->content_h > 0 ? hl->content_h : 0;
    si.nPage = (UINT)(ch > 0 ? ch : 1);
    si.nPos = hl->scroll_y;
    SetScrollInfo(hl->hwnd, SB_VERT, &si, TRUE);
}

static const char* hl_hit_link(NpHtmlLite* hl, int x, int y) {
    POINT pt = { x, y + hl->scroll_y };
    for (int i = 0; i < hl->link_count; ++i) {
        if (PtInRect(&hl->links[i].rc, pt)) return hl->links[i].href;
    }
    return NULL;
}

static void hl_scroll_to_anchor_impl(NpHtmlLite* hl, const char* id) {
    if (!hl || !id) return;
    if (*id == '#') id++;
    if (!*id) return;
    for (int i = 0; i < hl->anchor_count; ++i) {
        if (hl_strieq(hl->anchors[i].id, id)) {
            hl->scroll_y = hl->anchors[i].y;
            hl_update_scrollbars(hl);
            InvalidateRect(hl->hwnd, NULL, FALSE);
            return;
        }
    }
}

static void hl_collect_text_rec(const HlNode* n, char** buf, size_t* len, size_t* cap) {
    if (!n) return;
    if (n->is_text && n->text) {
        size_t tlen = strlen(n->text);
        if (*len + tlen + 2 >= *cap) {
            *cap = (*cap + tlen + 256) * 2;
            *buf = (char*)realloc(*buf, *cap);
        }
        memcpy(*buf + *len, n->text, tlen);
        *len += tlen;
        (*buf)[*len] = '\0';
        return;
    }
    int is_blk = hl_is_block_tag(n->tag) || strcmp(n->tag, "br") == 0 || strcmp(n->tag, "tr") == 0;
    for (const HlNode* c = n->first_child; c; c = c->next_sibling) {
        hl_collect_text_rec(c, buf, len, cap);
    }
    if (is_blk && *len > 0 && (*buf)[*len - 1] != '\n') {
        if (*len + 2 >= *cap) { *cap = (*cap + 256) * 2; *buf = (char*)realloc(*buf, *cap); }
        (*buf)[(*len)++] = '\n';
        (*buf)[*len] = '\0';
    }
}

void np_gui_htmllite_copy_text(void* hlh);

static LRESULT CALLBACK np_gui_htmllite_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpHtmlLite* hl = (NpHtmlLite*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_ERASEBKGND:
            return 1; /* double-buffered in WM_PAINT */
        case WM_SETCURSOR:
            if (hl && (HWND)wp == hwnd) {
                POINT pt;
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);
                if (hl_hit_link(hl, pt.x, pt.y)) {
                    SetCursor(LoadCursorW(NULL, MAKEINTRESOURCEW(32649 /* IDC_HAND */)));
                    return TRUE;
                }
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_LBUTTONDOWN:
            SetFocus(hwnd);
            if (hl) {
                const char* href = hl_hit_link(hl, (short)LOWORD(lp), (short)HIWORD(lp));
                if (href) {
                    if (href[0] == '#') {
                        hl_scroll_to_anchor_impl(hl, href + 1);
                    }
                    if (hl->on_link) {
                        np_gui_invoke_str_cb((void*)hl->on_link, hl_strdup_gc(href));
                    }
                    return 0;
                }
            }
            return 0;
        case WM_KEYDOWN:
            if (hl) {
                int ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                if (ctrl && wp == '0') {
                    hl->zoom = 1.0;
                    InvalidateRect(hwnd, NULL, FALSE);
                    return 0;
                }
                if (ctrl && wp == 'C') {
                    np_gui_htmllite_copy_text(hl);
                    return 0;
                }
                RECT rc;
                GetClientRect(hwnd, &rc);
                int page = rc.bottom - rc.top;
                if (page < 40) page = 40;
                int handled = 1;
                switch (wp) {
                    case VK_UP: hl->scroll_y -= 32; break;
                    case VK_DOWN: hl->scroll_y += 32; break;
                    case VK_PRIOR: hl->scroll_y -= page; break;
                    case VK_NEXT: hl->scroll_y += page; break;
                    case VK_HOME: hl->scroll_y = 0; break;
                    case VK_END: hl->scroll_y = hl->content_h; break;
                    default: handled = 0; break;
                }
                if (handled) {
                    hl_update_scrollbars(hl);
                    InvalidateRect(hwnd, NULL, FALSE);
                    return 0;
                }
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_MOUSEMOVE:
            if (hl && hl->on_hover_link) {
                const char* href = hl_hit_link(hl, (short)LOWORD(lp), (short)HIWORD(lp));
                const char* prev = hl->hovered_href;
                int changed = (href == NULL) != (prev == NULL) || (href && prev && strcmp(href, prev) != 0);
                if (changed) {
                    free(hl->hovered_href);
                    hl->hovered_href = href ? _strdup(href) : NULL;
                    np_gui_invoke_str_cb((void*)hl->on_hover_link, hl_strdup_gc(href ? href : ""));
                }
            }
            return 0;
        case WM_MOUSEWHEEL:
            if (hl) {
                int delta = GET_WHEEL_DELTA_WPARAM(wp);
                if (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) {
                    double nz = hl->zoom + (delta > 0 ? 0.1 : -0.1);
                    if (nz < 0.5) nz = 0.5;
                    if (nz > 3.0) nz = 3.0;
                    hl->zoom = nz;
                    InvalidateRect(hwnd, NULL, FALSE);
                } else {
                    hl->scroll_y -= (delta / 120) * 40;
                    hl_update_scrollbars(hl);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            }
            return 0;
        case WM_VSCROLL:
            if (hl) {
                SCROLLINFO si;
                si.cbSize = sizeof(si);
                si.fMask = SIF_ALL;
                GetScrollInfo(hwnd, SB_VERT, &si);
                int pos = si.nPos;
                switch (LOWORD(wp)) {
                    case SB_LINEUP: pos -= 24; break;
                    case SB_LINEDOWN: pos += 24; break;
                    case SB_PAGEUP: pos -= (int)si.nPage; break;
                    case SB_PAGEDOWN: pos += (int)si.nPage; break;
                    case SB_THUMBTRACK: pos = si.nTrackPos; break;
                }
                hl->scroll_y = pos;
                hl_update_scrollbars(hl);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        case WM_SIZE:
            if (hl) {
                hl_update_scrollbars(hl);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            int cw = rc.right - rc.left;
            int ch = rc.bottom - rc.top;
            if (cw > 0 && ch > 0 && hl) {
                HDC mem = CreateCompatibleDC(hdc);
                HBITMAP bmp = CreateCompatibleBitmap(hdc, cw, ch);
                HBITMAP old_b = (HBITMAP)SelectObject(mem, bmp);

                HBRUSH bg_br = CreateSolidBrush(hl->page_bg);
                FillRect(mem, &rc, bg_br);
                DeleteObject(bg_br);
                hl_clear_links(hl);
                hl_clear_anchors(hl);
                if (hl->root) {
                    HlStyle def = hl_default_style();
                    HlFlow fl = { 0, cw, 0, 0, 0, 0 };
                    HlRenderCtx rctx = { hl, mem, 1, hl->scroll_y };
                    hl_render_node(&rctx, hl->root, &def, &fl, NULL);
                    int new_h = fl.cy + 16;
                    if (new_h != hl->content_h) {
                        hl->content_h = new_h;
                        hl_update_scrollbars(hl);
                    }
                }
                BitBlt(hdc, 0, 0, cw, ch, mem, 0, 0, SRCCOPY);
                SelectObject(mem, old_b);
                DeleteObject(bmp);
                DeleteDC(mem);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_DESTROY:
            if (hl) {
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
                hl_clear_font_cache(hl);
                hl_clear_links(hl);
                free(hl->links);
                hl_clear_anchors(hl);
                free(hl->anchors);
                hl_node_free(hl->root);
                hl_css_free(&hl->sheet);
                free(hl->html);
                free(hl->extra_css);
                free(hl->base_dir);
                free(hl->hovered_href);
                free(hl->find_query);
                free(hl->find_ys);
                free(hl);
            }
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void* np_gui_htmllite_new(void* wh, int64_t x, int64_t y, int64_t width, int64_t height) {
    HWND parent_hwnd = (HWND)np_gui_panel_hwnd(wh);
    if (!parent_hwnd) return NULL;
    static int reg = 0;
    const wchar_t* cls = L"NewPyGuiHtmlLite";
    if (!reg) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof(wc));
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = np_gui_htmllite_wndproc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = cls;
        wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
        wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
        RegisterClassW(&wc);
        reg = 1;
    }
    NpHtmlLite* hl = (NpHtmlLite*)calloc(1, sizeof(NpHtmlLite));
    hl->page_bg = RGB(255, 255, 255);
    hl->zoom = 1.0;
    hl->hwnd = CreateWindowExW(0, cls, L"",
                               WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_CLIPCHILDREN | WS_TABSTOP,
                               (int)x, (int)y, (int)width, (int)height,
                               parent_hwnd, NULL, GetModuleHandleW(NULL), NULL);
    SetWindowLongPtrW(hl->hwnd, GWLP_USERDATA, (LONG_PTR)hl);
    return hl;
}

static void hl_rebuild_doc(NpHtmlLite* hl) {
    if (!hl) return;
    hl_css_free(&hl->sheet);
    if (hl->extra_css && hl->extra_css[0]) {
        hl_css_parse(&hl->sheet, hl->extra_css, strlen(hl->extra_css));
    }
    hl_node_free(hl->root);
    hl->root = hl_parse_html(hl->html ? hl->html : "", &hl->sheet);
    hl_load_images_rec(hl, hl->root);
    hl->content_h = 0;
    InvalidateRect(hl->hwnd, NULL, FALSE);
}

void np_gui_htmllite_set_html(void* hlh, const char* html) {
    if (!hlh) return;
    NpHtmlLite* hl = (NpHtmlLite*)hlh;
    free(hl->html);
    hl->html = _strdup(html ? html : "");
    hl->scroll_y = 0;
    hl_rebuild_doc(hl);
}

void np_gui_htmllite_set_css(void* hlh, const char* css) {
    if (!hlh) return;
    NpHtmlLite* hl = (NpHtmlLite*)hlh;
    free(hl->extra_css);
    hl->extra_css = _strdup(css ? css : "");
    hl_rebuild_doc(hl);
}

void np_gui_htmllite_set_bg(void* hlh, int64_t r, int64_t g, int64_t b) {
    if (!hlh) return;
    NpHtmlLite* hl = (NpHtmlLite*)hlh;
    hl->page_bg = RGB((int)(r & 0xFF), (int)(g & 0xFF), (int)(b & 0xFF));
    InvalidateRect(hl->hwnd, NULL, FALSE);
}

void np_gui_htmllite_scroll_to_top(void* hlh) {
    if (!hlh) return;
    NpHtmlLite* hl = (NpHtmlLite*)hlh;
    hl->scroll_y = 0;
    hl_update_scrollbars(hl);
    InvalidateRect(hl->hwnd, NULL, FALSE);
}

void np_gui_htmllite_scroll_to_y(void* hlh, int64_t y) {
    if (!hlh) return;
    NpHtmlLite* hl = (NpHtmlLite*)hlh;
    hl->scroll_y = (int)y;
    hl_update_scrollbars(hl);
    InvalidateRect(hl->hwnd, NULL, FALSE);
}

void np_gui_htmllite_scroll_to_anchor(void* hlh, const char* id) {
    if (!hlh) return;
    hl_scroll_to_anchor_impl((NpHtmlLite*)hlh, id);
}

int64_t np_gui_htmllite_scroll_y(void* hlh) {
    return hlh ? (int64_t)((NpHtmlLite*)hlh)->scroll_y : 0;
}

int64_t np_gui_htmllite_content_height(void* hlh) {
    return hlh ? (int64_t)((NpHtmlLite*)hlh)->content_h : 0;
}

void np_gui_htmllite_set_base_dir(void* hlh, const char* dir) {
    if (!hlh) return;
    NpHtmlLite* hl = (NpHtmlLite*)hlh;
    free(hl->base_dir);
    hl->base_dir = _strdup(dir ? dir : "");
    if (hl->root) {
        hl_load_images_rec(hl, hl->root);
        InvalidateRect(hl->hwnd, NULL, FALSE);
    }
}

void np_gui_htmllite_on_link(void* hlh, void* fn_ptr) {
    if (!hlh) return;
    ((NpHtmlLite*)hlh)->on_link = (HlLinkFn)fn_ptr;
}

void np_gui_htmllite_on_hover_link(void* hlh, void* fn_ptr) {
    if (!hlh) return;
    ((NpHtmlLite*)hlh)->on_hover_link = (HlLinkFn)fn_ptr;
}

void np_gui_htmllite_set_zoom(void* hlh, double scale) {
    if (!hlh) return;
    NpHtmlLite* hl = (NpHtmlLite*)hlh;
    if (scale < 0.5) scale = 0.5;
    if (scale > 3.0) scale = 3.0;
    hl->zoom = scale;
    InvalidateRect(hl->hwnd, NULL, FALSE);
}

double np_gui_htmllite_get_zoom(void* hlh) {
    return hlh ? ((NpHtmlLite*)hlh)->zoom : 1.0;
}

char* np_gui_htmllite_plain_text(void* hlh) {
    if (!hlh) return hl_strdup_gc("");
    NpHtmlLite* hl = (NpHtmlLite*)hlh;
    if (!hl->root) return hl_strdup_gc("");
    size_t len = 0, cap = 256;
    char* buf = (char*)malloc(cap);
    buf[0] = '\0';
    hl_collect_text_rec(hl->root, &buf, &len, &cap);
    char* res = hl_strdup_gc(buf);
    free(buf);
    return res;
}

void np_gui_htmllite_copy_text(void* hlh) {
    if (!hlh) return;
    NpHtmlLite* hl = (NpHtmlLite*)hlh;
    if (!hl->root) return;
    size_t len = 0, cap = 256;
    char* buf = (char*)malloc(cap);
    buf[0] = '\0';
    hl_collect_text_rec(hl->root, &buf, &len, &cap);
    wchar_t* w = hl_u8_to_w(buf);
    free(buf);
    size_t wbytes = (wcslen(w) + 1) * sizeof(wchar_t);
    if (OpenClipboard(hl->hwnd)) {
        EmptyClipboard();
        HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, wbytes);
        if (hg) {
            void* dst = GlobalLock(hg);
            if (dst) { memcpy(dst, w, wbytes); GlobalUnlock(hg); }
            SetClipboardData(CF_UNICODETEXT, hg);
        }
        CloseClipboard();
    }
    free(w);
}

int64_t np_gui_htmllite_find(void* hlh, const char* query) {
    if (!hlh) return 0;
    NpHtmlLite* hl = (NpHtmlLite*)hlh;
    free(hl->find_query);
    hl->find_query = (query && query[0]) ? _strdup(query) : NULL;
    hl->find_active_idx = 0;
    hl->find_match_count = 0;
    if (hl->find_query && hl->root) {
        size_t len = 0, cap = 256;
        char* buf = (char*)malloc(cap);
        buf[0] = '\0';
        hl_collect_text_rec(hl->root, &buf, &len, &cap);
        const char* p = buf;
        size_t qlen = strlen(hl->find_query);
        while ((p = hl_stristr(p, hl->find_query)) != NULL) {
            hl->find_match_count++;
            p += qlen;
        }
        free(buf);
    }
    InvalidateRect(hl->hwnd, NULL, FALSE);
    return (int64_t)hl->find_match_count;
}

int64_t np_gui_htmllite_find_next(void* hlh) {
    if (!hlh) return -1;
    NpHtmlLite* hl = (NpHtmlLite*)hlh;
    if (hl->find_match_count <= 0) return -1;
    hl->find_active_idx = (hl->find_active_idx + 1) % hl->find_match_count;
    InvalidateRect(hl->hwnd, NULL, FALSE);
    return (int64_t)hl->find_active_idx;
}

void np_gui_htmllite_clear_find(void* hlh) {
    if (!hlh) return;
    NpHtmlLite* hl = (NpHtmlLite*)hlh;
    free(hl->find_query);
    hl->find_query = NULL;
    hl->find_match_count = 0;
    hl->find_active_idx = 0;
    InvalidateRect(hl->hwnd, NULL, FALSE);
}

void* np_gui_htmllite_hwnd(void* hlh) {
    return hlh ? (void*)((NpHtmlLite*)hlh)->hwnd : NULL;
}

#else
void* np_gui_htmllite_new(void* w, int64_t x, int64_t y, int64_t wi, int64_t hi) { (void)w;(void)x;(void)y;(void)wi;(void)hi; return NULL; }
void np_gui_htmllite_set_html(void* h, const char* s) { (void)h;(void)s; }
void np_gui_htmllite_set_css(void* h, const char* s) { (void)h;(void)s; }
void np_gui_htmllite_set_bg(void* h, int64_t r, int64_t g, int64_t b) { (void)h;(void)r;(void)g;(void)b; }
void np_gui_htmllite_scroll_to_top(void* h) { (void)h; }
void np_gui_htmllite_scroll_to_y(void* h, int64_t y) { (void)h;(void)y; }
void np_gui_htmllite_scroll_to_anchor(void* h, const char* id) { (void)h;(void)id; }
int64_t np_gui_htmllite_scroll_y(void* h) { (void)h; return 0; }
int64_t np_gui_htmllite_content_height(void* h) { (void)h; return 0; }
void np_gui_htmllite_set_base_dir(void* h, const char* d) { (void)h;(void)d; }
void np_gui_htmllite_on_link(void* h, void* f) { (void)h;(void)f; }
void np_gui_htmllite_on_hover_link(void* h, void* f) { (void)h;(void)f; }
void np_gui_htmllite_set_zoom(void* h, double s) { (void)h;(void)s; }
double np_gui_htmllite_get_zoom(void* h) { (void)h; return 1.0; }
char* np_gui_htmllite_plain_text(void* h) { (void)h; return ""; }
void np_gui_htmllite_copy_text(void* h) { (void)h; }
int64_t np_gui_htmllite_find(void* h, const char* q) { (void)h;(void)q; return 0; }
int64_t np_gui_htmllite_find_next(void* h) { (void)h; return -1; }
void np_gui_htmllite_clear_find(void* h) { (void)h; }
void* np_gui_htmllite_hwnd(void* h) { (void)h; return NULL; }
#endif
