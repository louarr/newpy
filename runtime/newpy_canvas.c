/* =========================================================================
 * NewPy Runtime: Polished Anti-Aliased 2D Graphics Canvas Control (std/gui)
 * Built on Windows GDI+ (gdiplus.dll dynamically loaded, zero extra libs).
 *
 * Highlights:
 *   - Persistent double-buffered backbuffer (zero per-frame bitmap churn)
 *   - Cached GDI+ Pen, Brush (solid & linear gradient), Font, and Image cache
 *   - Affine 2D transforms (save/restore/translate/rotate/scale/reset) & clipping
 *   - Shapes: points, lines, polylines, polygons, rects, round_rects,
 *     ellipses, arcs, pies, cubic Beziers, open & closed cardinal splines
 *   - Styling: dash styles, line caps, line joins, solid & linear gradients,
 *     antialias toggle, aligned text + measure_text, local images, BMP export
 *   - Full event suite: paint, mouse down/up/move/wheel/dblclk/leave,
 *     key down/up (incl. arrows), resize, and built-in animation timer
 * ========================================================================= */

#define _CRT_SECURE_NO_WARNINGS
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

extern void* np_gui_panel_hwnd(void* ph);

static wchar_t* cv_u8_to_w(const char* s) {
    if (!s) s = "";
    int need = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (need <= 0) need = 1;
    wchar_t* w = (wchar_t*)calloc((size_t)need, sizeof(wchar_t));
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, need);
    return w;
}

/* ---- Dynamic GDI+ Flat API ---- */
typedef float REAL;
typedef uint32_t ARGB;
typedef struct { REAL X, Y; } GpPointF;
typedef struct { REAL X, Y, Width, Height; } GpRectF;
typedef struct {
    UINT32 GdiplusVersion;
    void* DebugEventCallback;
    BOOL SuppressBackgroundThread;
    BOOL SuppressExternalCodecs;
} CvGdipInput;

typedef int (WINAPI *CvStartupFn)(ULONG_PTR*, const CvGdipInput*, void*);
extern void np_gui_invoke_void_cb(void* cb);
extern void np_gui_invoke_int_cb(void* cb, int64_t arg);
extern void np_gui_invoke_int2_cb(void* cb, int64_t a, int64_t b);
extern void np_gui_invoke_int3_cb(void* cb, int64_t a, int64_t b, int64_t c);
typedef int (WINAPI *CvFromHdcFn)(HDC, void**);
typedef int (WINAPI *CvDelGfxFn)(void*);
typedef int (WINAPI *CvSetIntFn)(void*, int);
typedef int (WINAPI *CvClearFn)(void*, ARGB);
typedef int (WINAPI *CvCreatePenFn)(ARGB, REAL, int, void**);
typedef int (WINAPI *CvDelPenFn)(void*);
typedef int (WINAPI *CvSetPenIntFn)(void*, int);
typedef int (WINAPI *CvSetPenCapsFn)(void*, int, int, int);
typedef int (WINAPI *CvCreateBrushFn)(ARGB, void**);
typedef int (WINAPI *CvCreateLineBrushFn)(const GpPointF*, const GpPointF*, ARGB, ARGB, int, void**);
typedef int (WINAPI *CvDelBrushFn)(void*);
typedef int (WINAPI *CvDrawLineFn)(void*, void*, REAL, REAL, REAL, REAL);
typedef int (WINAPI *CvDrawLinesFn)(void*, void*, const GpPointF*, int);
typedef int (WINAPI *CvDrawRectFn)(void*, void*, REAL, REAL, REAL, REAL);
typedef int (WINAPI *CvFillRectFn)(void*, void*, REAL, REAL, REAL, REAL);
typedef int (WINAPI *CvDrawEllipseFn)(void*, void*, REAL, REAL, REAL, REAL);
typedef int (WINAPI *CvFillEllipseFn)(void*, void*, REAL, REAL, REAL, REAL);
typedef int (WINAPI *CvDrawArcFn)(void*, void*, REAL, REAL, REAL, REAL, REAL, REAL);
typedef int (WINAPI *CvFillPieFn)(void*, void*, REAL, REAL, REAL, REAL, REAL, REAL);
typedef int (WINAPI *CvDrawBezierFn)(void*, void*, REAL, REAL, REAL, REAL, REAL, REAL, REAL, REAL);
typedef int (WINAPI *CvDrawCurve2Fn)(void*, void*, const GpPointF*, int, REAL);
typedef int (WINAPI *CvFillClosedCurve2Fn)(void*, void*, const GpPointF*, int, REAL, int);
typedef int (WINAPI *CvDrawPolyFn)(void*, void*, const GpPointF*, int);
typedef int (WINAPI *CvFillPolyFn)(void*, void*, const GpPointF*, int, int);
typedef int (WINAPI *CvCreatePathFn)(int, void**);
typedef int (WINAPI *CvDelPathFn)(void*);
typedef int (WINAPI *CvAddPathArcFn)(void*, REAL, REAL, REAL, REAL, REAL, REAL);
typedef int (WINAPI *CvClosePathFigFn)(void*);
typedef int (WINAPI *CvDrawPathFn)(void*, void*, void*);
typedef int (WINAPI *CvFillPathFn)(void*, void*, void*);
typedef int (WINAPI *CvSaveGfxFn)(void*, UINT*);
typedef int (WINAPI *CvRestoreGfxFn)(void*, UINT);
typedef int (WINAPI *CvTransFn)(void*, REAL, REAL, int);
typedef int (WINAPI *CvRotFn)(void*, REAL, int);
typedef int (WINAPI *CvScaleFn)(void*, REAL, REAL, int);
typedef int (WINAPI *CvResetFn)(void*);
typedef int (WINAPI *CvSetClipRectFn)(void*, REAL, REAL, REAL, REAL, int);
typedef int (WINAPI *CvResetClipFn)(void*);
typedef int (WINAPI *CvCreateFamFn)(const wchar_t*, void*, void**);
typedef int (WINAPI *CvDelFamFn)(void*);
typedef int (WINAPI *CvCreateFontFn)(const void*, REAL, int, int, void**);
typedef int (WINAPI *CvDelFontFn)(void*);
typedef int (WINAPI *CvCreateStrFmtFn)(int, LANGID, void**);
typedef int (WINAPI *CvDelStrFmtFn)(void*);
typedef int (WINAPI *CvSetStrFmtAlignFn)(void*, int);
typedef int (WINAPI *CvDrawStrFn)(void*, const wchar_t*, int, const void*, const GpRectF*, const void*, const void*);
typedef int (WINAPI *CvMeasureStrFn)(void*, const wchar_t*, int, const void*, const GpRectF*, const void*, GpRectF*, int*, int*);
typedef int (WINAPI *CvLoadImgFn)(const wchar_t*, void**);
typedef int (WINAPI *CvDisposeImgFn)(void*);
typedef int (WINAPI *CvGetImgDimFn)(void*, UINT*);
typedef int (WINAPI *CvDrawImgRectFn)(void*, void*, REAL, REAL, REAL, REAL);

static struct {
    int inited, ok;
    ULONG_PTR token;
    CvFromHdcFn from_hdc;
    CvDelGfxFn del_gfx;
    CvSetIntFn set_smooth;
    CvSetIntFn set_text_hint;
    CvSetIntFn set_pixel_off;
    CvSetIntFn set_comp_qual;
    CvSetIntFn set_interp;
    CvClearFn clear;
    CvCreatePenFn create_pen;
    CvDelPenFn del_pen;
    CvSetPenIntFn set_pen_dash;
    CvSetPenCapsFn set_pen_caps;
    CvSetPenIntFn set_pen_join;
    CvCreateBrushFn create_brush;
    CvCreateLineBrushFn create_line_brush;
    CvDelBrushFn del_brush;
    CvDrawLineFn draw_line;
    CvDrawLinesFn draw_lines;
    CvDrawRectFn draw_rect;
    CvFillRectFn fill_rect;
    CvDrawEllipseFn draw_ellipse;
    CvFillEllipseFn fill_ellipse;
    CvDrawArcFn draw_arc;
    CvDrawArcFn draw_pie;
    CvFillPieFn fill_pie;
    CvDrawBezierFn draw_bezier;
    CvDrawCurve2Fn draw_curve2;
    CvDrawCurve2Fn draw_closed_curve2;
    CvFillClosedCurve2Fn fill_closed_curve2;
    CvDrawPolyFn draw_poly;
    CvFillPolyFn fill_poly;
    CvCreatePathFn create_path;
    CvDelPathFn del_path;
    CvAddPathArcFn add_path_arc;
    CvClosePathFigFn close_path_fig;
    CvDrawPathFn draw_path;
    CvFillPathFn fill_path;
    CvSaveGfxFn save_gfx;
    CvRestoreGfxFn restore_gfx;
    CvTransFn translate;
    CvRotFn rotate;
    CvScaleFn scale;
    CvResetFn reset_xform;
    CvSetClipRectFn set_clip_rect;
    CvResetClipFn reset_clip;
    CvCreateFamFn create_fam;
    CvDelFamFn del_fam;
    CvCreateFontFn create_font;
    CvDelFontFn del_font;
    CvCreateStrFmtFn create_strfmt;
    CvDelStrFmtFn del_strfmt;
    CvSetStrFmtAlignFn set_strfmt_align;
    CvSetStrFmtAlignFn set_strfmt_lalign;
    CvDrawStrFn draw_str;
    CvMeasureStrFn measure_str;
    CvLoadImgFn load_img;
    CvDisposeImgFn dispose_img;
    CvGetImgDimFn get_img_w;
    CvGetImgDimFn get_img_h;
    CvDrawImgRectFn draw_img_rect;
} g_cv = {0};

static int cv_gdip_init(void) {
    if (g_cv.inited) return g_cv.ok;
    g_cv.inited = 1;
    HMODULE m = LoadLibraryA("gdiplus.dll");
    if (!m) return 0;
    CvStartupFn startup = (CvStartupFn)GetProcAddress(m, "GdiplusStartup");
    g_cv.from_hdc           = (CvFromHdcFn)GetProcAddress(m, "GdipCreateFromHDC");
    g_cv.del_gfx            = (CvDelGfxFn)GetProcAddress(m, "GdipDeleteGraphics");
    g_cv.set_smooth         = (CvSetIntFn)GetProcAddress(m, "GdipSetSmoothingMode");
    g_cv.set_text_hint      = (CvSetIntFn)GetProcAddress(m, "GdipSetTextRenderingHint");
    g_cv.set_pixel_off      = (CvSetIntFn)GetProcAddress(m, "GdipSetPixelOffsetMode");
    g_cv.set_comp_qual      = (CvSetIntFn)GetProcAddress(m, "GdipSetCompositingQuality");
    g_cv.set_interp         = (CvSetIntFn)GetProcAddress(m, "GdipSetInterpolationMode");
    g_cv.clear              = (CvClearFn)GetProcAddress(m, "GdipGraphicsClear");
    g_cv.create_pen         = (CvCreatePenFn)GetProcAddress(m, "GdipCreatePen1");
    g_cv.del_pen            = (CvDelPenFn)GetProcAddress(m, "GdipDeletePen");
    g_cv.set_pen_dash       = (CvSetPenIntFn)GetProcAddress(m, "GdipSetPenDashStyle");
    g_cv.set_pen_caps       = (CvSetPenCapsFn)GetProcAddress(m, "GdipSetPenLineCap197819");
    g_cv.set_pen_join       = (CvSetPenIntFn)GetProcAddress(m, "GdipSetPenLineJoin");
    g_cv.create_brush       = (CvCreateBrushFn)GetProcAddress(m, "GdipCreateSolidFill");
    g_cv.create_line_brush  = (CvCreateLineBrushFn)GetProcAddress(m, "GdipCreateLineBrush");
    g_cv.del_brush          = (CvDelBrushFn)GetProcAddress(m, "GdipDeleteBrush");
    g_cv.draw_line          = (CvDrawLineFn)GetProcAddress(m, "GdipDrawLine");
    g_cv.draw_lines         = (CvDrawLinesFn)GetProcAddress(m, "GdipDrawLines");
    g_cv.draw_rect          = (CvDrawRectFn)GetProcAddress(m, "GdipDrawRectangle");
    g_cv.fill_rect          = (CvFillRectFn)GetProcAddress(m, "GdipFillRectangle");
    g_cv.draw_ellipse       = (CvDrawEllipseFn)GetProcAddress(m, "GdipDrawEllipse");
    g_cv.fill_ellipse       = (CvFillEllipseFn)GetProcAddress(m, "GdipFillEllipse");
    g_cv.draw_arc           = (CvDrawArcFn)GetProcAddress(m, "GdipDrawArc");
    g_cv.draw_pie           = (CvDrawArcFn)GetProcAddress(m, "GdipDrawPie");
    g_cv.fill_pie           = (CvFillPieFn)GetProcAddress(m, "GdipFillPie");
    g_cv.draw_bezier        = (CvDrawBezierFn)GetProcAddress(m, "GdipDrawBezier");
    g_cv.draw_curve2        = (CvDrawCurve2Fn)GetProcAddress(m, "GdipDrawCurve2");
    g_cv.draw_closed_curve2 = (CvDrawCurve2Fn)GetProcAddress(m, "GdipDrawClosedCurve2");
    g_cv.fill_closed_curve2 = (CvFillClosedCurve2Fn)GetProcAddress(m, "GdipFillClosedCurve2");
    g_cv.draw_poly          = (CvDrawPolyFn)GetProcAddress(m, "GdipDrawPolygon");
    g_cv.fill_poly          = (CvFillPolyFn)GetProcAddress(m, "GdipFillPolygon");
    g_cv.create_path        = (CvCreatePathFn)GetProcAddress(m, "GdipCreatePath");
    g_cv.del_path           = (CvDelPathFn)GetProcAddress(m, "GdipDeletePath");
    g_cv.add_path_arc       = (CvAddPathArcFn)GetProcAddress(m, "GdipAddPathArc");
    g_cv.close_path_fig     = (CvClosePathFigFn)GetProcAddress(m, "GdipClosePathFigure");
    g_cv.draw_path          = (CvDrawPathFn)GetProcAddress(m, "GdipDrawPath");
    g_cv.fill_path          = (CvFillPathFn)GetProcAddress(m, "GdipFillPath");
    g_cv.save_gfx           = (CvSaveGfxFn)GetProcAddress(m, "GdipSaveGraphics");
    g_cv.restore_gfx        = (CvRestoreGfxFn)GetProcAddress(m, "GdipRestoreGraphics");
    g_cv.translate          = (CvTransFn)GetProcAddress(m, "GdipTranslateWorldTransform");
    g_cv.rotate             = (CvRotFn)GetProcAddress(m, "GdipRotateWorldTransform");
    g_cv.scale              = (CvScaleFn)GetProcAddress(m, "GdipScaleWorldTransform");
    g_cv.reset_xform        = (CvResetFn)GetProcAddress(m, "GdipResetWorldTransform");
    g_cv.set_clip_rect      = (CvSetClipRectFn)GetProcAddress(m, "GdipSetClipRect");
    g_cv.reset_clip         = (CvResetClipFn)GetProcAddress(m, "GdipResetClip");
    g_cv.create_fam         = (CvCreateFamFn)GetProcAddress(m, "GdipCreateFontFamilyFromName");
    g_cv.del_fam            = (CvDelFamFn)GetProcAddress(m, "GdipDeleteFontFamily");
    g_cv.create_font        = (CvCreateFontFn)GetProcAddress(m, "GdipCreateFont");
    g_cv.del_font           = (CvDelFontFn)GetProcAddress(m, "GdipDeleteFont");
    g_cv.create_strfmt      = (CvCreateStrFmtFn)GetProcAddress(m, "GdipCreateStringFormat");
    g_cv.del_strfmt         = (CvDelStrFmtFn)GetProcAddress(m, "GdipDeleteStringFormat");
    g_cv.set_strfmt_align   = (CvSetStrFmtAlignFn)GetProcAddress(m, "GdipSetStringFormatAlign");
    g_cv.set_strfmt_lalign  = (CvSetStrFmtAlignFn)GetProcAddress(m, "GdipSetStringFormatLineAlign");
    g_cv.draw_str           = (CvDrawStrFn)GetProcAddress(m, "GdipDrawString");
    g_cv.measure_str        = (CvMeasureStrFn)GetProcAddress(m, "GdipMeasureString");
    g_cv.load_img           = (CvLoadImgFn)GetProcAddress(m, "GdipLoadImageFromFile");
    g_cv.dispose_img        = (CvDisposeImgFn)GetProcAddress(m, "GdipDisposeImage");
    g_cv.get_img_w          = (CvGetImgDimFn)GetProcAddress(m, "GdipGetImageWidth");
    g_cv.get_img_h          = (CvGetImgDimFn)GetProcAddress(m, "GdipGetImageHeight");
    g_cv.draw_img_rect      = (CvDrawImgRectFn)GetProcAddress(m, "GdipDrawImageRect");
    if (!startup || !g_cv.from_hdc || !g_cv.del_gfx || !g_cv.create_pen || !g_cv.create_brush) {
        return 0;
    }
    CvGdipInput inp;
    memset(&inp, 0, sizeof(inp));
    inp.GdiplusVersion = 1;
    if (startup(&g_cv.token, &inp, NULL) == 0) g_cv.ok = 1;
    return g_cv.ok;
}

/* ---- Canvas State, Cached Resources & Callbacks ---- */
typedef void (*CvVoidCb)(void);
typedef void (*CvPaintCb)(int64_t w, int64_t h);
typedef void (*CvMouseCb)(int64_t x, int64_t y, int64_t arg);
typedef void (*CvIntCb)(int64_t v);

#define CV_IMG_CACHE_MAX 32
#define CV_ANIM_TIMER_ID 2001

typedef struct {
    char* path;
    void* img;
    UINT w, h;
} CvImgEntry;

typedef struct NpCanvas {
    HWND hwnd;
    void* gfx; /* active GpGraphics* during WM_PAINT */

    /* Persistent offscreen backbuffer */
    HDC back_dc;
    HBITMAP back_bmp;
    HBITMAP back_old;
    int back_w;
    int back_h;

    /* Stroke state & cached pen */
    ARGB stroke_color;
    REAL stroke_width;
    int dash_style; /* 0=solid, 1=dash, 2=dot, 3=dashdot, 4=dashdotdot */
    int line_cap;   /* 0=flat, 1=round, 2=square */
    int line_join;  /* 0=miter, 1=bevel, 2=round */
    int pen_dirty;
    void* cached_pen;

    /* Fill state & cached brush (solid or linear gradient) */
    ARGB fill_color;
    int use_gradient;
    GpPointF grad_p1, grad_p2;
    ARGB grad_c1, grad_c2;
    int brush_dirty;
    void* cached_brush;

    /* Font state & cached GDI+ font */
    char font_family[64];
    REAL font_size;
    int font_style; /* 0=regular, 1=bold, 2=italic, 3=bold+italic */
    int font_dirty;
    void* cached_fam;
    void* cached_font;

    int antialias;
    int tracking_leave;
    UINT state_stack[32];
    int state_sp;

    /* Loaded image cache */
    CvImgEntry img_cache[CV_IMG_CACHE_MAX];
    int img_count;

    /* Animation timer */
    int anim_running;
    DWORD anim_last_tick;
    CvIntCb on_tick;

    /* Event callbacks */
    CvPaintCb on_paint;
    CvMouseCb on_mouse_down;
    CvMouseCb on_mouse_up;
    CvMouseCb on_mouse_move;
    CvMouseCb on_mouse_wheel;
    CvMouseCb on_dbl_click;
    CvVoidCb  on_mouse_leave;
    CvIntCb   on_key_down;
    CvIntCb   on_key_up;
    CvPaintCb on_resize;
} NpCanvas;

/* ---- Cached GDI+ Resource Helpers ---- */
static void* cv_get_pen(NpCanvas* cv) {
    if (!cv->pen_dirty && cv->cached_pen) return cv->cached_pen;
    if (cv->cached_pen) { g_cv.del_pen(cv->cached_pen); cv->cached_pen = NULL; }
    if (g_cv.create_pen(cv->stroke_color, cv->stroke_width, 2 /* UnitPixel */, &cv->cached_pen) == 0 && cv->cached_pen) {
        if (g_cv.set_pen_dash) g_cv.set_pen_dash(cv->cached_pen, cv->dash_style);
        if (g_cv.set_pen_caps) {
            int cap = (cv->line_cap == 1) ? 2 /* LineCapRound */ :
                      (cv->line_cap == 2) ? 1 /* LineCapSquare */ : 0 /* LineCapFlat */;
            int dcap = (cv->line_cap == 1) ? 2 /* DashCapRound */ : 0;
            g_cv.set_pen_caps(cv->cached_pen, cap, cap, dcap);
        }
        if (g_cv.set_pen_join) g_cv.set_pen_join(cv->cached_pen, cv->line_join);
    }
    cv->pen_dirty = 0;
    return cv->cached_pen;
}

static void* cv_get_brush(NpCanvas* cv) {
    if (!cv->brush_dirty && cv->cached_brush) return cv->cached_brush;
    if (cv->cached_brush) { g_cv.del_brush(cv->cached_brush); cv->cached_brush = NULL; }
    if (cv->use_gradient && g_cv.create_line_brush) {
        g_cv.create_line_brush(&cv->grad_p1, &cv->grad_p2, cv->grad_c1, cv->grad_c2,
                               0 /* WrapModeTile */, &cv->cached_brush);
    }
    if (!cv->cached_brush) {
        g_cv.create_brush(cv->fill_color, &cv->cached_brush);
    }
    cv->brush_dirty = 0;
    return cv->cached_brush;
}

static void* cv_get_font(NpCanvas* cv) {
    if (!cv->font_dirty && cv->cached_font) return cv->cached_font;
    if (cv->cached_font) { g_cv.del_font(cv->cached_font); cv->cached_font = NULL; }
    if (cv->cached_fam)  { g_cv.del_fam(cv->cached_fam); cv->cached_fam = NULL; }
    if (!g_cv.create_fam || !g_cv.create_font) return NULL;
    wchar_t* wf = cv_u8_to_w(cv->font_family);
    if (g_cv.create_fam(wf, NULL, &cv->cached_fam) != 0 || !cv->cached_fam) {
        g_cv.create_fam(L"Segoe UI", NULL, &cv->cached_fam);
    }
    free(wf);
    if (cv->cached_fam) {
        g_cv.create_font(cv->cached_fam, cv->font_size, cv->font_style, 2 /* UnitPixel */, &cv->cached_font);
    }
    cv->font_dirty = 0;
    return cv->cached_font;
}

static void cv_free_backbuffer(NpCanvas* cv) {
    if (cv->back_dc) {
        if (cv->back_old) SelectObject(cv->back_dc, cv->back_old);
        if (cv->back_bmp) DeleteObject(cv->back_bmp);
        DeleteDC(cv->back_dc);
        cv->back_dc = NULL;
        cv->back_bmp = NULL;
        cv->back_old = NULL;
        cv->back_w = 0;
        cv->back_h = 0;
    }
}

static int cv_ensure_backbuffer(NpCanvas* cv, HDC ref_dc, int cw, int ch) {
    if (cw <= 0 || ch <= 0) return 0;
    if (cv->back_dc && cv->back_w == cw && cv->back_h == ch) return 1;
    cv_free_backbuffer(cv);
    cv->back_dc = CreateCompatibleDC(ref_dc);
    if (!cv->back_dc) return 0;
    cv->back_bmp = CreateCompatibleBitmap(ref_dc, cw, ch);
    if (!cv->back_bmp) { DeleteDC(cv->back_dc); cv->back_dc = NULL; return 0; }
    cv->back_old = (HBITMAP)SelectObject(cv->back_dc, cv->back_bmp);
    cv->back_w = cw;
    cv->back_h = ch;
    return 1;
}

static CvImgEntry* cv_get_image(NpCanvas* cv, const char* path) {
    if (!cv || !path || !*path || !g_cv.load_img) return NULL;
    for (int i = 0; i < cv->img_count; ++i) {
        if (strcmp(cv->img_cache[i].path, path) == 0) return &cv->img_cache[i];
    }
    wchar_t* wp = cv_u8_to_w(path);
    void* img = NULL;
    int st = g_cv.load_img(wp, &img);
    free(wp);
    if (st != 0 || !img) return NULL;

    UINT w = 0, h = 0;
    if (g_cv.get_img_w) g_cv.get_img_w(img, &w);
    if (g_cv.get_img_h) g_cv.get_img_h(img, &h);

    int slot = cv->img_count;
    if (slot >= CV_IMG_CACHE_MAX) {
        /* Evict oldest entry */
        free(cv->img_cache[0].path);
        if (cv->img_cache[0].img && g_cv.dispose_img) g_cv.dispose_img(cv->img_cache[0].img);
        memmove(&cv->img_cache[0], &cv->img_cache[1], (CV_IMG_CACHE_MAX - 1) * sizeof(CvImgEntry));
        slot = CV_IMG_CACHE_MAX - 1;
    } else {
        cv->img_count++;
    }
    cv->img_cache[slot].path = _strdup(path);
    cv->img_cache[slot].img = img;
    cv->img_cache[slot].w = w;
    cv->img_cache[slot].h = h;
    return &cv->img_cache[slot];
}

static int cv_render_to_backbuffer(NpCanvas* cv, HDC ref_dc, int cw, int ch) {
    if (!cv || cw <= 0 || ch <= 0 || !cv_gdip_init() || !cv_ensure_backbuffer(cv, ref_dc, cw, ch)) {
        return 0;
    }
    void* gfx = NULL;
    if (g_cv.from_hdc(cv->back_dc, &gfx) != 0 || !gfx) return 0;
    if (g_cv.set_smooth)    g_cv.set_smooth(gfx, cv->antialias ? 4 /* AntiAlias */ : 1 /* HighSpeed */);
    if (g_cv.set_text_hint) g_cv.set_text_hint(gfx, cv->antialias ? 4 /* AntiAlias */ : 3);
    if (g_cv.set_pixel_off) g_cv.set_pixel_off(gfx, 2 /* PixelOffsetModeHighQuality */);
    if (g_cv.set_comp_qual) g_cv.set_comp_qual(gfx, 2 /* CompositingQualityHighQuality */);
    if (g_cv.set_interp)    g_cv.set_interp(gfx, 7 /* InterpolationModeHighQualityBicubic */);
    if (g_cv.clear) g_cv.clear(gfx, 0xFF0F172Au);

    cv->gfx = gfx;
    cv->state_sp = 0;
    if (cv->on_paint) {
        np_gui_invoke_int2_cb((void*)cv->on_paint, (int64_t)cw, (int64_t)ch);
    }
    cv->gfx = NULL;
    g_cv.del_gfx(gfx);
    return 1;
}

/* ---- Window Procedure ---- */
static LRESULT CALLBACK np_gui_canvas_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpCanvas* cv = (NpCanvas*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_GETDLGCODE:
            return DLGC_WANTALLKEYS | DLGC_WANTARROWS;
        case WM_LBUTTONDOWN:
            SetFocus(hwnd);
            SetCapture(hwnd);
            if (cv && cv->on_mouse_down) np_gui_invoke_int3_cb((void*)cv->on_mouse_down, (short)LOWORD(lp), (short)HIWORD(lp), 0);
            return 0;
        case WM_RBUTTONDOWN:
            SetFocus(hwnd);
            SetCapture(hwnd);
            if (cv && cv->on_mouse_down) np_gui_invoke_int3_cb((void*)cv->on_mouse_down, (short)LOWORD(lp), (short)HIWORD(lp), 1);
            return 0;
        case WM_MBUTTONDOWN:
            SetFocus(hwnd);
            SetCapture(hwnd);
            if (cv && cv->on_mouse_down) np_gui_invoke_int3_cb((void*)cv->on_mouse_down, (short)LOWORD(lp), (short)HIWORD(lp), 2);
            return 0;
        case WM_LBUTTONUP:
            if (GetCapture() == hwnd) ReleaseCapture();
            if (cv && cv->on_mouse_up) np_gui_invoke_int3_cb((void*)cv->on_mouse_up, (short)LOWORD(lp), (short)HIWORD(lp), 0);
            return 0;
        case WM_RBUTTONUP:
            if (GetCapture() == hwnd) ReleaseCapture();
            if (cv && cv->on_mouse_up) np_gui_invoke_int3_cb((void*)cv->on_mouse_up, (short)LOWORD(lp), (short)HIWORD(lp), 1);
            return 0;
        case WM_MBUTTONUP:
            if (GetCapture() == hwnd) ReleaseCapture();
            if (cv && cv->on_mouse_up) np_gui_invoke_int3_cb((void*)cv->on_mouse_up, (short)LOWORD(lp), (short)HIWORD(lp), 2);
            return 0;
        case WM_LBUTTONDBLCLK:
            if (cv && cv->on_dbl_click) np_gui_invoke_int3_cb((void*)cv->on_dbl_click, (short)LOWORD(lp), (short)HIWORD(lp), 0);
            return 0;
        case WM_RBUTTONDBLCLK:
            if (cv && cv->on_dbl_click) np_gui_invoke_int3_cb((void*)cv->on_dbl_click, (short)LOWORD(lp), (short)HIWORD(lp), 1);
            return 0;
        case WM_MOUSEMOVE:
            if (cv) {
                if (!cv->tracking_leave) {
                    TRACKMOUSEEVENT tme;
                    tme.cbSize = sizeof(tme);
                    tme.dwFlags = TME_LEAVE;
                    tme.hwndTrack = hwnd;
                    tme.dwHoverTime = 0;
                    TrackMouseEvent(&tme);
                    cv->tracking_leave = 1;
                }
                if (cv->on_mouse_move) {
                    int64_t btns = 0;
                    if (wp & MK_LBUTTON) btns |= 1;
                    if (wp & MK_RBUTTON) btns |= 2;
                    if (wp & MK_MBUTTON) btns |= 4;
                    np_gui_invoke_int3_cb((void*)cv->on_mouse_move, (short)LOWORD(lp), (short)HIWORD(lp), btns);
                }
            }
            return 0;
        case WM_MOUSELEAVE:
            if (cv) {
                cv->tracking_leave = 0;
                if (cv->on_mouse_leave) np_gui_invoke_void_cb((void*)cv->on_mouse_leave);
            }
            return 0;
        case WM_MOUSEWHEEL:
            if (cv && cv->on_mouse_wheel) {
                POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
                ScreenToClient(hwnd, &pt);
                np_gui_invoke_int3_cb((void*)cv->on_mouse_wheel, pt.x, pt.y, (int64_t)GET_WHEEL_DELTA_WPARAM(wp));
            }
            return 0;
        case WM_KEYDOWN:
            if (cv && cv->on_key_down) np_gui_invoke_int_cb((void*)cv->on_key_down, (int64_t)wp);
            return 0;
        case WM_KEYUP:
            if (cv && cv->on_key_up) np_gui_invoke_int_cb((void*)cv->on_key_up, (int64_t)wp);
            return 0;
        case WM_TIMER:
            if (cv && wp == CV_ANIM_TIMER_ID && cv->anim_running) {
                DWORD now = GetTickCount();
                DWORD dt = now - cv->anim_last_tick;
                cv->anim_last_tick = now;
                if (cv->on_tick) np_gui_invoke_int_cb((void*)cv->on_tick, (int64_t)dt);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        case WM_SIZE:
            if (cv && cv->on_resize) {
                np_gui_invoke_int2_cb((void*)cv->on_resize, (int64_t)LOWORD(lp), (int64_t)HIWORD(lp));
            }
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            int cw = rc.right - rc.left;
            int ch = rc.bottom - rc.top;
            if (cv_render_to_backbuffer(cv, hdc, cw, ch)) {
                BitBlt(hdc, 0, 0, cw, ch, cv->back_dc, 0, 0, SRCCOPY);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_DESTROY:
            if (cv) {
                if (cv->anim_running) { KillTimer(hwnd, CV_ANIM_TIMER_ID); cv->anim_running = 0; }
                cv_free_backbuffer(cv);
                if (cv->cached_pen && g_cv.del_pen)     { g_cv.del_pen(cv->cached_pen); cv->cached_pen = NULL; }
                if (cv->cached_brush && g_cv.del_brush) { g_cv.del_brush(cv->cached_brush); cv->cached_brush = NULL; }
                if (cv->cached_font && g_cv.del_font)   { g_cv.del_font(cv->cached_font); cv->cached_font = NULL; }
                if (cv->cached_fam && g_cv.del_fam)     { g_cv.del_fam(cv->cached_fam); cv->cached_fam = NULL; }
                for (int i = 0; i < cv->img_count; ++i) {
                    free(cv->img_cache[i].path);
                    if (cv->img_cache[i].img && g_cv.dispose_img) g_cv.dispose_img(cv->img_cache[i].img);
                }
                cv->img_count = 0;
            }
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

/* ---- Exported Runtime API ---- */
void* np_gui_canvas_new(void* wh, int64_t x, int64_t y, int64_t width, int64_t height) {
    HWND parent_hwnd = (HWND)np_gui_panel_hwnd(wh);
    if (!parent_hwnd) return NULL;
    cv_gdip_init();
    static int reg = 0;
    const wchar_t* cls = L"NewPyGuiCanvas";
    if (!reg) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof(wc));
        wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = np_gui_canvas_wndproc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = cls;
        wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
        wc.hbrBackground = NULL;
        RegisterClassW(&wc);
        reg = 1;
    }
    NpCanvas* cv = (NpCanvas*)calloc(1, sizeof(NpCanvas));
    cv->stroke_color = 0xFFFFFFFFu;
    cv->stroke_width = 1.5f;
    cv->line_cap = 1;  /* smooth round caps by default */
    cv->line_join = 2; /* smooth round joins by default */
    cv->pen_dirty = 1;
    cv->fill_color = 0xFF38BDF8u;
    cv->brush_dirty = 1;
    strcpy_s(cv->font_family, sizeof(cv->font_family), "Segoe UI");
    cv->font_size = 14.0f;
    cv->font_dirty = 1;
    cv->antialias = 1;
    cv->hwnd = CreateWindowExW(WS_EX_CLIENTEDGE, cls, L"",
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS,
                               (int)x, (int)y, (int)width, (int)height,
                               parent_hwnd, NULL, GetModuleHandleW(NULL), NULL);
    SetWindowLongPtrW(cv->hwnd, GWLP_USERDATA, (LONG_PTR)cv);
    return cv;
}

void* np_gui_canvas_hwnd(void* cvh) { return cvh ? (void*)((NpCanvas*)cvh)->hwnd : NULL; }

void np_gui_canvas_invalidate(void* cvh) {
    if (!cvh) return;
    InvalidateRect(((NpCanvas*)cvh)->hwnd, NULL, FALSE);
}

int64_t np_gui_canvas_width(void* cvh) {
    if (!cvh) return 0;
    RECT rc; GetClientRect(((NpCanvas*)cvh)->hwnd, &rc);
    return (int64_t)(rc.right - rc.left);
}

int64_t np_gui_canvas_height(void* cvh) {
    if (!cvh) return 0;
    RECT rc; GetClientRect(((NpCanvas*)cvh)->hwnd, &rc);
    return (int64_t)(rc.bottom - rc.top);
}

/* Events & Animation */
void np_gui_canvas_on_paint(void* cvh, void* fn)       { if (cvh) ((NpCanvas*)cvh)->on_paint = (CvPaintCb)fn; }
void np_gui_canvas_on_mouse_down(void* cvh, void* fn)  { if (cvh) ((NpCanvas*)cvh)->on_mouse_down = (CvMouseCb)fn; }
void np_gui_canvas_on_mouse_up(void* cvh, void* fn)    { if (cvh) ((NpCanvas*)cvh)->on_mouse_up = (CvMouseCb)fn; }
void np_gui_canvas_on_mouse_move(void* cvh, void* fn)  { if (cvh) ((NpCanvas*)cvh)->on_mouse_move = (CvMouseCb)fn; }
void np_gui_canvas_on_mouse_wheel(void* cvh, void* fn) { if (cvh) ((NpCanvas*)cvh)->on_mouse_wheel = (CvMouseCb)fn; }
void np_gui_canvas_on_dbl_click(void* cvh, void* fn)   { if (cvh) ((NpCanvas*)cvh)->on_dbl_click = (CvMouseCb)fn; }
void np_gui_canvas_on_mouse_leave(void* cvh, void* fn) { if (cvh) ((NpCanvas*)cvh)->on_mouse_leave = (CvVoidCb)fn; }
void np_gui_canvas_on_key_down(void* cvh, void* fn)    { if (cvh) ((NpCanvas*)cvh)->on_key_down = (CvIntCb)fn; }
void np_gui_canvas_on_key_up(void* cvh, void* fn)      { if (cvh) ((NpCanvas*)cvh)->on_key_up = (CvIntCb)fn; }
void np_gui_canvas_on_resize(void* cvh, void* fn)      { if (cvh) ((NpCanvas*)cvh)->on_resize = (CvPaintCb)fn; }

void np_gui_canvas_start_anim(void* cvh, int64_t fps, void* cb) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->hwnd) return;
    if (fps < 1) fps = 30;
    if (fps > 120) fps = 120;
    UINT ms = (UINT)(1000 / fps);
    if (ms < 8) ms = 8;
    cv->on_tick = (CvIntCb)cb;
    cv->anim_last_tick = GetTickCount();
    cv->anim_running = 1;
    SetTimer(cv->hwnd, CV_ANIM_TIMER_ID, ms, NULL);
}

void np_gui_canvas_stop_anim(void* cvh) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->hwnd) return;
    if (cv->anim_running) {
        KillTimer(cv->hwnd, CV_ANIM_TIMER_ID);
        cv->anim_running = 0;
    }
}

/* Coordinate System Transforms & Clipping */
void np_gui_canvas_save(void* cvh) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx || !g_cv.save_gfx || cv->state_sp >= 32) return;
    UINT st = 0;
    g_cv.save_gfx(cv->gfx, &st);
    cv->state_stack[cv->state_sp++] = st;
}

void np_gui_canvas_restore(void* cvh) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx || !g_cv.restore_gfx || cv->state_sp <= 0) return;
    g_cv.restore_gfx(cv->gfx, cv->state_stack[--cv->state_sp]);
}

void np_gui_canvas_translate(void* cvh, double dx, double dy) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (cv && cv->gfx && g_cv.translate) g_cv.translate(cv->gfx, (REAL)dx, (REAL)dy, 0);
}

void np_gui_canvas_rotate(void* cvh, double deg) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (cv && cv->gfx && g_cv.rotate) g_cv.rotate(cv->gfx, (REAL)deg, 0);
}

void np_gui_canvas_scale(void* cvh, double sx, double sy) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (cv && cv->gfx && g_cv.scale) g_cv.scale(cv->gfx, (REAL)sx, (REAL)sy, 0);
}

void np_gui_canvas_reset_transform(void* cvh) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (cv && cv->gfx && g_cv.reset_xform) g_cv.reset_xform(cv->gfx);
}

void np_gui_canvas_clip_rect(void* cvh, double x, double y, double w, double h) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (cv && cv->gfx && g_cv.set_clip_rect) {
        g_cv.set_clip_rect(cv->gfx, (REAL)x, (REAL)y, (REAL)w, (REAL)h, 0 /* CombineModeReplace */);
    }
}

void np_gui_canvas_reset_clip(void* cvh) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (cv && cv->gfx && g_cv.reset_clip) g_cv.reset_clip(cv->gfx);
}

/* Styles & Rendering Hints */
void np_gui_canvas_set_antialias(void* cvh, int64_t enabled) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv) return;
    cv->antialias = enabled ? 1 : 0;
    if (cv->gfx && g_cv.set_smooth) {
        g_cv.set_smooth(cv->gfx, cv->antialias ? 4 : 1);
    }
}

void np_gui_canvas_clear(void* cvh, int64_t argb) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (cv && cv->gfx && g_cv.clear) g_cv.clear(cv->gfx, (ARGB)argb);
}

void np_gui_canvas_set_stroke(void* cvh, int64_t argb, double width) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv) return;
    ARGB c = (ARGB)argb;
    REAL w = (REAL)(width > 0.0 ? width : 1.0);
    if (cv->stroke_color != c || cv->stroke_width != w) {
        cv->stroke_color = c;
        cv->stroke_width = w;
        cv->pen_dirty = 1;
    }
}

void np_gui_canvas_set_dash(void* cvh, const char* style) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !style) return;
    int d = 0;
    if (_stricmp(style, "dash") == 0) d = 1;
    else if (_stricmp(style, "dot") == 0) d = 2;
    else if (_stricmp(style, "dashdot") == 0) d = 3;
    else if (_stricmp(style, "dashdotdot") == 0) d = 4;
    if (cv->dash_style != d) { cv->dash_style = d; cv->pen_dirty = 1; }
}

void np_gui_canvas_set_line_cap(void* cvh, const char* cap) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cap) return;
    int c = 0;
    if (_stricmp(cap, "round") == 0) c = 1;
    else if (_stricmp(cap, "square") == 0) c = 2;
    if (cv->line_cap != c) { cv->line_cap = c; cv->pen_dirty = 1; }
}

void np_gui_canvas_set_line_join(void* cvh, const char* join) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !join) return;
    int j = 0;
    if (_stricmp(join, "bevel") == 0) j = 1;
    else if (_stricmp(join, "round") == 0) j = 2;
    if (cv->line_join != j) { cv->line_join = j; cv->pen_dirty = 1; }
}

void np_gui_canvas_set_fill(void* cvh, int64_t argb) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv) return;
    ARGB c = (ARGB)argb;
    if (cv->use_gradient || cv->fill_color != c) {
        cv->use_gradient = 0;
        cv->fill_color = c;
        cv->brush_dirty = 1;
    }
}

void np_gui_canvas_set_gradient(void* cvh, double x1, double y1, double x2, double y2, int64_t c1, int64_t c2) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv) return;
    cv->use_gradient = 1;
    cv->grad_p1.X = (REAL)x1; cv->grad_p1.Y = (REAL)y1;
    cv->grad_p2.X = (REAL)x2; cv->grad_p2.Y = (REAL)y2;
    if (cv->grad_p1.X == cv->grad_p2.X && cv->grad_p1.Y == cv->grad_p2.Y) {
        cv->grad_p2.Y += 1.0f;
    }
    cv->grad_c1 = (ARGB)c1;
    cv->grad_c2 = (ARGB)c2;
    cv->brush_dirty = 1;
}

void np_gui_canvas_set_font(void* cvh, const char* family, double size, int64_t bold, int64_t italic) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv) return;
    if (family && family[0]) {
        snprintf(cv->font_family, sizeof(cv->font_family), "%s", family);
    }
    cv->font_size = (REAL)(size > 1.0 ? size : 12.0);
    cv->font_style = (bold ? 1 : 0) | (italic ? 2 : 0);
    cv->font_dirty = 1;
}

/* Drawing Primitives */
void np_gui_canvas_point(void* cvh, double x, double y, double radius) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx) return;
    REAL r = (REAL)(radius > 0.0 ? radius : 2.5);
    void* br = cv_get_brush(cv);
    if (br) g_cv.fill_ellipse(cv->gfx, br, (REAL)x - r, (REAL)y - r, r * 2.0f, r * 2.0f);
}

void np_gui_canvas_line(void* cvh, double x1, double y1, double x2, double y2) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx) return;
    void* pen = cv_get_pen(cv);
    if (pen) g_cv.draw_line(cv->gfx, pen, (REAL)x1, (REAL)y1, (REAL)x2, (REAL)y2);
}

void np_gui_canvas_rect(void* cvh, double x, double y, double w, double h, int64_t filled, int64_t stroked) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx) return;
    if (filled) {
        void* br = cv_get_brush(cv);
        if (br) g_cv.fill_rect(cv->gfx, br, (REAL)x, (REAL)y, (REAL)w, (REAL)h);
    }
    if (stroked) {
        void* pen = cv_get_pen(cv);
        if (pen) g_cv.draw_rect(cv->gfx, pen, (REAL)x, (REAL)y, (REAL)w, (REAL)h);
    }
}

void np_gui_canvas_round_rect(void* cvh, double x, double y, double w, double h, double radius, int64_t filled, int64_t stroked) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx || !g_cv.create_path || !g_cv.add_path_arc) {
        np_gui_canvas_rect(cvh, x, y, w, h, filled, stroked);
        return;
    }
    REAL rx = (REAL)x, ry = (REAL)y, rw = (REAL)w, rh = (REAL)h;
    REAL r = (REAL)radius;
    if (r < 0.0f) r = 0.0f;
    if (r * 2.0f > rw) r = rw * 0.5f;
    if (r * 2.0f > rh) r = rh * 0.5f;
    if (r <= 0.5f) {
        np_gui_canvas_rect(cvh, x, y, w, h, filled, stroked);
        return;
    }
    void* path = NULL;
    if (g_cv.create_path(0 /* FillModeAlternate */, &path) != 0 || !path) return;
    REAL d = r * 2.0f;
    g_cv.add_path_arc(path, rx, ry, d, d, 180.0f, 90.0f);
    g_cv.add_path_arc(path, rx + rw - d, ry, d, d, 270.0f, 90.0f);
    g_cv.add_path_arc(path, rx + rw - d, ry + rh - d, d, d, 0.0f, 90.0f);
    g_cv.add_path_arc(path, rx, ry + rh - d, d, d, 90.0f, 90.0f);
    if (g_cv.close_path_fig) g_cv.close_path_fig(path);
    if (filled && g_cv.fill_path) {
        void* br = cv_get_brush(cv);
        if (br) g_cv.fill_path(cv->gfx, br, path);
    }
    if (stroked && g_cv.draw_path) {
        void* pen = cv_get_pen(cv);
        if (pen) g_cv.draw_path(cv->gfx, pen, path);
    }
    g_cv.del_path(path);
}

void np_gui_canvas_ellipse(void* cvh, double x, double y, double w, double h, int64_t filled, int64_t stroked) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx) return;
    if (filled) {
        void* br = cv_get_brush(cv);
        if (br) g_cv.fill_ellipse(cv->gfx, br, (REAL)x, (REAL)y, (REAL)w, (REAL)h);
    }
    if (stroked) {
        void* pen = cv_get_pen(cv);
        if (pen) g_cv.draw_ellipse(cv->gfx, pen, (REAL)x, (REAL)y, (REAL)w, (REAL)h);
    }
}

void np_gui_canvas_arc(void* cvh, double x, double y, double w, double h, double start_deg, double sweep_deg) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx || !g_cv.draw_arc) return;
    void* pen = cv_get_pen(cv);
    if (pen) g_cv.draw_arc(cv->gfx, pen, (REAL)x, (REAL)y, (REAL)w, (REAL)h, (REAL)start_deg, (REAL)sweep_deg);
}

void np_gui_canvas_pie(void* cvh, double x, double y, double w, double h, double start_deg, double sweep_deg, int64_t filled, int64_t stroked) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx) return;
    if (filled && g_cv.fill_pie) {
        void* br = cv_get_brush(cv);
        if (br) g_cv.fill_pie(cv->gfx, br, (REAL)x, (REAL)y, (REAL)w, (REAL)h, (REAL)start_deg, (REAL)sweep_deg);
    }
    if (stroked && g_cv.draw_pie) {
        void* pen = cv_get_pen(cv);
        if (pen) g_cv.draw_pie(cv->gfx, pen, (REAL)x, (REAL)y, (REAL)w, (REAL)h, (REAL)start_deg, (REAL)sweep_deg);
    }
}

void np_gui_canvas_bezier(void* cvh, double x1, double y1, double cx1, double cy1, double cx2, double cy2, double x2, double y2) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx || !g_cv.draw_bezier) return;
    void* pen = cv_get_pen(cv);
    if (pen) {
        g_cv.draw_bezier(cv->gfx, pen, (REAL)x1, (REAL)y1, (REAL)cx1, (REAL)cy1,
                         (REAL)cx2, (REAL)cy2, (REAL)x2, (REAL)y2);
    }
}

static GpPointF* cv_parse_points_dyn(const char* pts_str, GpPointF* stack_buf, int stack_cap, int* out_n) {
    *out_n = 0;
    if (!pts_str || !*pts_str) return stack_buf;
    int cap = stack_cap;
    GpPointF* pts = stack_buf;
    int n = 0;
    const char* p = pts_str;
    while (*p) {
        double x = 0.0, y = 0.0;
        if (sscanf(p, "%lf,%lf", &x, &y) == 2) {
            if (n >= cap) {
                int ncap = cap * 2;
                GpPointF* nb = (GpPointF*)malloc((size_t)ncap * sizeof(GpPointF));
                if (!nb) break;
                memcpy(nb, pts, (size_t)n * sizeof(GpPointF));
                if (pts != stack_buf) free(pts);
                pts = nb;
                cap = ncap;
            }
            pts[n].X = (REAL)x;
            pts[n].Y = (REAL)y;
            n++;
        }
        const char* semi = strchr(p, ';');
        if (!semi) break;
        p = semi + 1;
    }
    *out_n = n;
    return pts;
}

void np_gui_canvas_polyline(void* cvh, const char* pts_str, int64_t closed, int64_t filled) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx) return;
    GpPointF stack_pts[256];
    int n = 0;
    GpPointF* pts = cv_parse_points_dyn(pts_str, stack_pts, 256, &n);
    if (n >= 2) {
        if (filled && n >= 3 && g_cv.fill_poly) {
            void* br = cv_get_brush(cv);
            if (br) g_cv.fill_poly(cv->gfx, br, pts, n, 0);
        }
        void* pen = cv_get_pen(cv);
        if (pen) {
            if (closed && n >= 3 && g_cv.draw_poly) g_cv.draw_poly(cv->gfx, pen, pts, n);
            else if (g_cv.draw_lines) g_cv.draw_lines(cv->gfx, pen, pts, n);
        }
    }
    if (pts != stack_pts) free(pts);
}

void np_gui_canvas_curve(void* cvh, const char* pts_str, double tension) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx || !g_cv.draw_curve2) return;
    GpPointF stack_pts[256];
    int n = 0;
    GpPointF* pts = cv_parse_points_dyn(pts_str, stack_pts, 256, &n);
    if (n >= 2) {
        void* pen = cv_get_pen(cv);
        if (pen) g_cv.draw_curve2(cv->gfx, pen, pts, n, (REAL)tension);
    }
    if (pts != stack_pts) free(pts);
}

void np_gui_canvas_closed_curve(void* cvh, const char* pts_str, double tension, int64_t filled, int64_t stroked) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx) return;
    GpPointF stack_pts[256];
    int n = 0;
    GpPointF* pts = cv_parse_points_dyn(pts_str, stack_pts, 256, &n);
    if (n >= 3) {
        if (filled && g_cv.fill_closed_curve2) {
            void* br = cv_get_brush(cv);
            if (br) g_cv.fill_closed_curve2(cv->gfx, br, pts, n, (REAL)tension, 0);
        }
        if (stroked && g_cv.draw_closed_curve2) {
            void* pen = cv_get_pen(cv);
            if (pen) g_cv.draw_closed_curve2(cv->gfx, pen, pts, n, (REAL)tension);
        }
    }
    if (pts != stack_pts) free(pts);
}

void np_gui_canvas_text(void* cvh, const char* text, double x, double y, int64_t argb) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx || !text || !g_cv.draw_str) return;
    void* font = cv_get_font(cv);
    if (!font) return;
    wchar_t* wt = cv_u8_to_w(text);
    void* br = NULL;
    if (g_cv.create_brush((ARGB)argb, &br) == 0 && br) {
        GpRectF layout = { (REAL)x, (REAL)y, 0.0f, 0.0f };
        g_cv.draw_str(cv->gfx, wt, -1, font, &layout, NULL, br);
        g_cv.del_brush(br);
    }
    free(wt);
}

void np_gui_canvas_text_aligned(void* cvh, const char* text, double x, double y, double w, double h, int64_t argb, int64_t align, int64_t valign) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx || !text || !g_cv.draw_str) return;
    void* font = cv_get_font(cv);
    if (!font) return;
    wchar_t* wt = cv_u8_to_w(text);
    void* fmt = NULL;
    if (g_cv.create_strfmt && g_cv.create_strfmt(0, 0, &fmt) == 0 && fmt) {
        if (g_cv.set_strfmt_align)  g_cv.set_strfmt_align(fmt, (int)align);
        if (g_cv.set_strfmt_lalign) g_cv.set_strfmt_lalign(fmt, (int)valign);
    }
    void* br = NULL;
    if (g_cv.create_brush((ARGB)argb, &br) == 0 && br) {
        GpRectF layout = { (REAL)x, (REAL)y, (REAL)w, (REAL)h };
        g_cv.draw_str(cv->gfx, wt, -1, font, &layout, fmt, br);
        g_cv.del_brush(br);
    }
    if (fmt && g_cv.del_strfmt) g_cv.del_strfmt(fmt);
    free(wt);
}

double np_gui_canvas_measure_w(void* cvh, const char* text) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !text || !cv_gdip_init() || !g_cv.measure_str) return 0.0;
    void* font = cv_get_font(cv);
    if (!font) return 0.0;
    void* gfx = cv->gfx;
    HDC tmp_dc = NULL;
    int owned = 0;
    if (!gfx) {
        tmp_dc = GetDC(cv->hwnd);
        if (tmp_dc && g_cv.from_hdc(tmp_dc, &gfx) == 0 && gfx) owned = 1;
    }
    double out_w = 0.0;
    if (gfx) {
        wchar_t* wt = cv_u8_to_w(text);
        GpRectF layout = { 0, 0, 0, 0 };
        GpRectF bounds = { 0, 0, 0, 0 };
        if (g_cv.measure_str(gfx, wt, -1, font, &layout, NULL, &bounds, NULL, NULL) == 0) {
            out_w = (double)bounds.Width;
        }
        free(wt);
        if (owned) g_cv.del_gfx(gfx);
    }
    if (tmp_dc) ReleaseDC(cv->hwnd, tmp_dc);
    return out_w;
}

double np_gui_canvas_measure_h(void* cvh, const char* text) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !text || !cv_gdip_init() || !g_cv.measure_str) return 0.0;
    void* font = cv_get_font(cv);
    if (!font) return 0.0;
    void* gfx = cv->gfx;
    HDC tmp_dc = NULL;
    int owned = 0;
    if (!gfx) {
        tmp_dc = GetDC(cv->hwnd);
        if (tmp_dc && g_cv.from_hdc(tmp_dc, &gfx) == 0 && gfx) owned = 1;
    }
    double out_h = 0.0;
    if (gfx) {
        wchar_t* wt = cv_u8_to_w(text);
        GpRectF layout = { 0, 0, 0, 0 };
        GpRectF bounds = { 0, 0, 0, 0 };
        if (g_cv.measure_str(gfx, wt, -1, font, &layout, NULL, &bounds, NULL, NULL) == 0) {
            out_h = (double)bounds.Height;
        }
        free(wt);
        if (owned) g_cv.del_gfx(gfx);
    }
    if (tmp_dc) ReleaseDC(cv->hwnd, tmp_dc);
    return out_h;
}

void np_gui_canvas_draw_image(void* cvh, const char* path, double x, double y, double w, double h) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx || !g_cv.draw_img_rect) return;
    CvImgEntry* e = cv_get_image(cv, path);
    if (!e || !e->img) return;
    REAL dw = (w > 0.0) ? (REAL)w : (REAL)e->w;
    REAL dh = (h > 0.0) ? (REAL)h : (REAL)e->h;
    g_cv.draw_img_rect(cv->gfx, e->img, (REAL)x, (REAL)y, dw, dh);
}

int64_t np_gui_canvas_save_bmp(void* cvh, const char* path) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !path || !*path) return 0;
    if (!cv->back_dc || !cv->back_bmp || cv->back_w <= 0 || cv->back_h <= 0) {
        /* Render directly into offscreen backbuffer (works even headlessly before win.run()!) */
        RECT rc;
        GetClientRect(cv->hwnd, &rc);
        int cw = rc.right - rc.left;
        int ch = rc.bottom - rc.top;
        HDC tmp = GetDC(cv->hwnd);
        if (tmp) {
            cv_render_to_backbuffer(cv, tmp, cw, ch);
            ReleaseDC(cv->hwnd, tmp);
        }
    }
    if (!cv->back_dc || !cv->back_bmp || cv->back_w <= 0 || cv->back_h <= 0) return 0;

    int w = cv->back_w, h = cv->back_h;
    int row_stride = ((w * 3 + 3) / 4) * 4;
    DWORD img_bytes = (DWORD)(row_stride * h);
    uint8_t* pixels = (uint8_t*)calloc(1, img_bytes);
    if (!pixels) return 0;

    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 24;
    bmi.bmiHeader.biCompression = BI_RGB;

    if (!GetDIBits(cv->back_dc, cv->back_bmp, 0, (UINT)h, pixels, &bmi, DIB_RGB_COLORS)) {
        free(pixels);
        return 0;
    }

    FILE* fp = fopen(path, "wb");
    if (!fp) { free(pixels); return 0; }
    BITMAPFILEHEADER bfh;
    memset(&bfh, 0, sizeof(bfh));
    bfh.bfType = 0x4D42;
    bfh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    bfh.bfSize = bfh.bfOffBits + img_bytes;
    fwrite(&bfh, sizeof(bfh), 1, fp);
    fwrite(&bmi.bmiHeader, sizeof(BITMAPINFOHEADER), 1, fp);
    fwrite(pixels, 1, img_bytes, fp);
    fclose(fp);
    free(pixels);
    return 1;
}

#else
void* np_gui_canvas_new(void* w, int64_t x, int64_t y, int64_t wi, int64_t hi) { (void)w;(void)x;(void)y;(void)wi;(void)hi; return NULL; }
void* np_gui_canvas_hwnd(void* c) { (void)c; return NULL; }
void np_gui_canvas_invalidate(void* c) { (void)c; }
int64_t np_gui_canvas_width(void* c) { (void)c; return 0; }
int64_t np_gui_canvas_height(void* c) { (void)c; return 0; }
void np_gui_canvas_on_paint(void* c, void* f) { (void)c;(void)f; }
void np_gui_canvas_on_mouse_down(void* c, void* f) { (void)c;(void)f; }
void np_gui_canvas_on_mouse_up(void* c, void* f) { (void)c;(void)f; }
void np_gui_canvas_on_mouse_move(void* c, void* f) { (void)c;(void)f; }
void np_gui_canvas_on_mouse_wheel(void* c, void* f) { (void)c;(void)f; }
void np_gui_canvas_on_dbl_click(void* c, void* f) { (void)c;(void)f; }
void np_gui_canvas_on_mouse_leave(void* c, void* f) { (void)c;(void)f; }
void np_gui_canvas_on_key_down(void* c, void* f) { (void)c;(void)f; }
void np_gui_canvas_on_key_up(void* c, void* f) { (void)c;(void)f; }
void np_gui_canvas_on_resize(void* c, void* f) { (void)c;(void)f; }
void np_gui_canvas_start_anim(void* c, int64_t fps, void* f) { (void)c;(void)fps;(void)f; }
void np_gui_canvas_stop_anim(void* c) { (void)c; }
void np_gui_canvas_save(void* c) { (void)c; }
void np_gui_canvas_restore(void* c) { (void)c; }
void np_gui_canvas_translate(void* c, double x, double y) { (void)c;(void)x;(void)y; }
void np_gui_canvas_rotate(void* c, double d) { (void)c;(void)d; }
void np_gui_canvas_scale(void* c, double x, double y) { (void)c;(void)x;(void)y; }
void np_gui_canvas_reset_transform(void* c) { (void)c; }
void np_gui_canvas_clip_rect(void* c, double x, double y, double w, double h) { (void)c;(void)x;(void)y;(void)w;(void)h; }
void np_gui_canvas_reset_clip(void* c) { (void)c; }
void np_gui_canvas_set_antialias(void* c, int64_t e) { (void)c;(void)e; }
void np_gui_canvas_clear(void* c, int64_t a) { (void)c;(void)a; }
void np_gui_canvas_set_stroke(void* c, int64_t a, double w) { (void)c;(void)a;(void)w; }
void np_gui_canvas_set_dash(void* c, const char* s) { (void)c;(void)s; }
void np_gui_canvas_set_line_cap(void* c, const char* s) { (void)c;(void)s; }
void np_gui_canvas_set_line_join(void* c, const char* s) { (void)c;(void)s; }
void np_gui_canvas_set_fill(void* c, int64_t a) { (void)c;(void)a; }
void np_gui_canvas_set_gradient(void* c, double x1, double y1, double x2, double y2, int64_t c1, int64_t c2) { (void)c;(void)x1;(void)y1;(void)x2;(void)y2;(void)c1;(void)c2; }
void np_gui_canvas_set_font(void* c, const char* f, double s, int64_t b, int64_t i) { (void)c;(void)f;(void)s;(void)b;(void)i; }
void np_gui_canvas_point(void* c, double x, double y, double r) { (void)c;(void)x;(void)y;(void)r; }
void np_gui_canvas_line(void* c, double x1, double y1, double x2, double y2) { (void)c;(void)x1;(void)y1;(void)x2;(void)y2; }
void np_gui_canvas_rect(void* c, double x, double y, double w, double h, int64_t f, int64_t s) { (void)c;(void)x;(void)y;(void)w;(void)h;(void)f;(void)s; }
void np_gui_canvas_round_rect(void* c, double x, double y, double w, double h, double r, int64_t f, int64_t s) { (void)c;(void)x;(void)y;(void)w;(void)h;(void)r;(void)f;(void)s; }
void np_gui_canvas_ellipse(void* c, double x, double y, double w, double h, int64_t f, int64_t s) { (void)c;(void)x;(void)y;(void)w;(void)h;(void)f;(void)s; }
void np_gui_canvas_arc(void* c, double x, double y, double w, double h, double s, double sw) { (void)c;(void)x;(void)y;(void)w;(void)h;(void)s;(void)sw; }
void np_gui_canvas_pie(void* c, double x, double y, double w, double h, double s, double sw, int64_t f, int64_t st) { (void)c;(void)x;(void)y;(void)w;(void)h;(void)s;(void)sw;(void)f;(void)st; }
void np_gui_canvas_bezier(void* c, double x1, double y1, double c1, double c2, double c3, double c4, double x2, double y2) { (void)c;(void)x1;(void)y1;(void)c1;(void)c2;(void)c3;(void)c4;(void)x2;(void)y2; }
void np_gui_canvas_polyline(void* c, const char* p, int64_t cl, int64_t f) { (void)c;(void)p;(void)cl;(void)f; }
void np_gui_canvas_curve(void* c, const char* p, double t) { (void)c;(void)p;(void)t; }
void np_gui_canvas_closed_curve(void* c, const char* p, double t, int64_t f, int64_t s) { (void)c;(void)p;(void)t;(void)f;(void)s; }
void np_gui_canvas_text(void* c, const char* t, double x, double y, int64_t a) { (void)c;(void)t;(void)x;(void)y;(void)a; }
void np_gui_canvas_text_aligned(void* c, const char* t, double x, double y, double w, double h, int64_t a, int64_t al, int64_t va) { (void)c;(void)t;(void)x;(void)y;(void)w;(void)h;(void)a;(void)al;(void)va; }
double np_gui_canvas_measure_w(void* c, const char* t) { (void)c;(void)t; return 0.0; }
double np_gui_canvas_measure_h(void* c, const char* t) { (void)c;(void)t; return 0.0; }
void np_gui_canvas_draw_image(void* c, const char* p, double x, double y, double w, double h) { (void)c;(void)p;(void)x;(void)y;(void)w;(void)h; }
int64_t np_gui_canvas_save_bmp(void* c, const char* p) { (void)c;(void)p; return 0; }
#endif
