/* =========================================================================
 * NewPy Runtime: Anti-Aliased 2D Graphics Canvas Control (std/gui)
 * Built on Windows GDI+ (gdiplus.dll dynamically loaded, zero extra libs).
 * Supports affine 2D transforms, points, lines, polylines, rectangles,
 * ellipses, cubic Bezier & cardinal spline curves, fonts/text, and
 * mouse/wheel/keyboard/paint events with zero-flicker double buffering.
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
typedef int (WINAPI *CvFromHdcFn)(HDC, void**);
typedef int (WINAPI *CvDelGfxFn)(void*);
typedef int (WINAPI *CvSetIntFn)(void*, int);
typedef int (WINAPI *CvClearFn)(void*, ARGB);
typedef int (WINAPI *CvCreatePenFn)(ARGB, REAL, int, void**);
typedef int (WINAPI *CvDelPenFn)(void*);
typedef int (WINAPI *CvCreateBrushFn)(ARGB, void**);
typedef int (WINAPI *CvDelBrushFn)(void*);
typedef int (WINAPI *CvDrawLineFn)(void*, void*, REAL, REAL, REAL, REAL);
typedef int (WINAPI *CvDrawLinesFn)(void*, void*, const GpPointF*, int);
typedef int (WINAPI *CvDrawRectFn)(void*, void*, REAL, REAL, REAL, REAL);
typedef int (WINAPI *CvFillRectFn)(void*, void*, REAL, REAL, REAL, REAL);
typedef int (WINAPI *CvDrawEllipseFn)(void*, void*, REAL, REAL, REAL, REAL);
typedef int (WINAPI *CvFillEllipseFn)(void*, void*, REAL, REAL, REAL, REAL);
typedef int (WINAPI *CvDrawBezierFn)(void*, void*, REAL, REAL, REAL, REAL, REAL, REAL, REAL, REAL);
typedef int (WINAPI *CvDrawCurve2Fn)(void*, void*, const GpPointF*, int, REAL);
typedef int (WINAPI *CvDrawPolyFn)(void*, void*, const GpPointF*, int);
typedef int (WINAPI *CvFillPolyFn)(void*, void*, const GpPointF*, int, int);
typedef int (WINAPI *CvSaveGfxFn)(void*, UINT*);
typedef int (WINAPI *CvRestoreGfxFn)(void*, UINT);
typedef int (WINAPI *CvTransFn)(void*, REAL, REAL, int);
typedef int (WINAPI *CvRotFn)(void*, REAL, int);
typedef int (WINAPI *CvScaleFn)(void*, REAL, REAL, int);
typedef int (WINAPI *CvResetFn)(void*);
typedef int (WINAPI *CvCreateFamFn)(const wchar_t*, void*, void**);
typedef int (WINAPI *CvDelFamFn)(void*);
typedef int (WINAPI *CvCreateFontFn)(const void*, REAL, int, int, void**);
typedef int (WINAPI *CvDelFontFn)(void*);
typedef int (WINAPI *CvDrawStrFn)(void*, const wchar_t*, int, const void*, const GpRectF*, const void*, const void*);

static struct {
    int inited, ok;
    ULONG_PTR token;
    CvFromHdcFn from_hdc;
    CvDelGfxFn del_gfx;
    CvSetIntFn set_smooth;
    CvSetIntFn set_text_hint;
    CvClearFn clear;
    CvCreatePenFn create_pen;
    CvDelPenFn del_pen;
    CvCreateBrushFn create_brush;
    CvDelBrushFn del_brush;
    CvDrawLineFn draw_line;
    CvDrawLinesFn draw_lines;
    CvDrawRectFn draw_rect;
    CvFillRectFn fill_rect;
    CvDrawEllipseFn draw_ellipse;
    CvFillEllipseFn fill_ellipse;
    CvDrawBezierFn draw_bezier;
    CvDrawCurve2Fn draw_curve2;
    CvDrawPolyFn draw_poly;
    CvFillPolyFn fill_poly;
    CvSaveGfxFn save_gfx;
    CvRestoreGfxFn restore_gfx;
    CvTransFn translate;
    CvRotFn rotate;
    CvScaleFn scale;
    CvResetFn reset_xform;
    CvCreateFamFn create_fam;
    CvDelFamFn del_fam;
    CvCreateFontFn create_font;
    CvDelFontFn del_font;
    CvDrawStrFn draw_str;
} g_cv = {0};

static int cv_gdip_init(void) {
    if (g_cv.inited) return g_cv.ok;
    g_cv.inited = 1;
    HMODULE m = LoadLibraryA("gdiplus.dll");
    if (!m) return 0;
    CvStartupFn startup = (CvStartupFn)GetProcAddress(m, "GdiplusStartup");
    g_cv.from_hdc      = (CvFromHdcFn)GetProcAddress(m, "GdipCreateFromHDC");
    g_cv.del_gfx       = (CvDelGfxFn)GetProcAddress(m, "GdipDeleteGraphics");
    g_cv.set_smooth    = (CvSetIntFn)GetProcAddress(m, "GdipSetSmoothingMode");
    g_cv.set_text_hint = (CvSetIntFn)GetProcAddress(m, "GdipSetTextRenderingHint");
    g_cv.clear         = (CvClearFn)GetProcAddress(m, "GdipGraphicsClear");
    g_cv.create_pen    = (CvCreatePenFn)GetProcAddress(m, "GdipCreatePen1");
    g_cv.del_pen       = (CvDelPenFn)GetProcAddress(m, "GdipDeletePen");
    g_cv.create_brush  = (CvCreateBrushFn)GetProcAddress(m, "GdipCreateSolidFill");
    g_cv.del_brush     = (CvDelBrushFn)GetProcAddress(m, "GdipDeleteBrush");
    g_cv.draw_line     = (CvDrawLineFn)GetProcAddress(m, "GdipDrawLine");
    g_cv.draw_lines    = (CvDrawLinesFn)GetProcAddress(m, "GdipDrawLines");
    g_cv.draw_rect     = (CvDrawRectFn)GetProcAddress(m, "GdipDrawRectangle");
    g_cv.fill_rect     = (CvFillRectFn)GetProcAddress(m, "GdipFillRectangle");
    g_cv.draw_ellipse  = (CvDrawEllipseFn)GetProcAddress(m, "GdipDrawEllipse");
    g_cv.fill_ellipse  = (CvFillEllipseFn)GetProcAddress(m, "GdipFillEllipse");
    g_cv.draw_bezier   = (CvDrawBezierFn)GetProcAddress(m, "GdipDrawBezier");
    g_cv.draw_curve2   = (CvDrawCurve2Fn)GetProcAddress(m, "GdipDrawCurve2");
    g_cv.draw_poly     = (CvDrawPolyFn)GetProcAddress(m, "GdipDrawPolygon");
    g_cv.fill_poly     = (CvFillPolyFn)GetProcAddress(m, "GdipFillPolygon");
    g_cv.save_gfx      = (CvSaveGfxFn)GetProcAddress(m, "GdipSaveGraphics");
    g_cv.restore_gfx   = (CvRestoreGfxFn)GetProcAddress(m, "GdipRestoreGraphics");
    g_cv.translate     = (CvTransFn)GetProcAddress(m, "GdipTranslateWorldTransform");
    g_cv.rotate        = (CvRotFn)GetProcAddress(m, "GdipRotateWorldTransform");
    g_cv.scale         = (CvScaleFn)GetProcAddress(m, "GdipScaleWorldTransform");
    g_cv.reset_xform   = (CvResetFn)GetProcAddress(m, "GdipResetWorldTransform");
    g_cv.create_fam    = (CvCreateFamFn)GetProcAddress(m, "GdipCreateFontFamilyFromName");
    g_cv.del_fam       = (CvDelFamFn)GetProcAddress(m, "GdipDeleteFontFamily");
    g_cv.create_font   = (CvCreateFontFn)GetProcAddress(m, "GdipCreateFont");
    g_cv.del_font      = (CvDelFontFn)GetProcAddress(m, "GdipDeleteFont");
    g_cv.draw_str      = (CvDrawStrFn)GetProcAddress(m, "GdipDrawString");
    if (!startup || !g_cv.from_hdc || !g_cv.del_gfx || !g_cv.create_pen || !g_cv.create_brush) {
        return 0;
    }
    CvGdipInput inp;
    memset(&inp, 0, sizeof(inp));
    inp.GdiplusVersion = 1;
    if (startup(&g_cv.token, &inp, NULL) == 0) g_cv.ok = 1;
    return g_cv.ok;
}

/* ---- Canvas State & Callbacks ---- */
typedef void (*CvPaintCb)(int64_t w, int64_t h);
typedef void (*CvMouseCb)(int64_t x, int64_t y, int64_t arg);
typedef void (*CvKeyCb)(int64_t vk);

typedef struct NpCanvas {
    HWND hwnd;
    void* gfx; /* active GpGraphics* during WM_PAINT */
    ARGB stroke_color;
    REAL stroke_width;
    ARGB fill_color;
    char font_family[64];
    REAL font_size;
    int font_style; /* 0=regular, 1=bold, 2=italic, 3=bold+italic */
    UINT state_stack[32];
    int state_sp;
    CvPaintCb on_paint;
    CvMouseCb on_mouse_down;
    CvMouseCb on_mouse_up;
    CvMouseCb on_mouse_move;
    CvMouseCb on_mouse_wheel;
    CvKeyCb on_key_down;
} NpCanvas;

static LRESULT CALLBACK np_gui_canvas_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpCanvas* cv = (NpCanvas*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_LBUTTONDOWN:
            SetFocus(hwnd);
            SetCapture(hwnd);
            if (cv && cv->on_mouse_down) cv->on_mouse_down((short)LOWORD(lp), (short)HIWORD(lp), 0);
            return 0;
        case WM_RBUTTONDOWN:
            SetFocus(hwnd);
            if (cv && cv->on_mouse_down) cv->on_mouse_down((short)LOWORD(lp), (short)HIWORD(lp), 1);
            return 0;
        case WM_MBUTTONDOWN:
            SetFocus(hwnd);
            if (cv && cv->on_mouse_down) cv->on_mouse_down((short)LOWORD(lp), (short)HIWORD(lp), 2);
            return 0;
        case WM_LBUTTONUP:
            ReleaseCapture();
            if (cv && cv->on_mouse_up) cv->on_mouse_up((short)LOWORD(lp), (short)HIWORD(lp), 0);
            return 0;
        case WM_RBUTTONUP:
            if (cv && cv->on_mouse_up) cv->on_mouse_up((short)LOWORD(lp), (short)HIWORD(lp), 1);
            return 0;
        case WM_MBUTTONUP:
            if (cv && cv->on_mouse_up) cv->on_mouse_up((short)LOWORD(lp), (short)HIWORD(lp), 2);
            return 0;
        case WM_MOUSEMOVE:
            if (cv && cv->on_mouse_move) {
                int64_t btns = 0;
                if (wp & MK_LBUTTON) btns |= 1;
                if (wp & MK_RBUTTON) btns |= 2;
                if (wp & MK_MBUTTON) btns |= 4;
                cv->on_mouse_move((short)LOWORD(lp), (short)HIWORD(lp), btns);
            }
            return 0;
        case WM_MOUSEWHEEL:
            if (cv && cv->on_mouse_wheel) {
                POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
                ScreenToClient(hwnd, &pt);
                cv->on_mouse_wheel(pt.x, pt.y, (int64_t)GET_WHEEL_DELTA_WPARAM(wp));
            }
            return 0;
        case WM_KEYDOWN:
            if (cv && cv->on_key_down) cv->on_key_down((int64_t)wp);
            return 0;
        case WM_SIZE:
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            int cw = rc.right - rc.left;
            int ch = rc.bottom - rc.top;
            if (cw > 0 && ch > 0 && cv && cv_gdip_init()) {
                HDC mem = CreateCompatibleDC(hdc);
                HBITMAP bmp = CreateCompatibleBitmap(hdc, cw, ch);
                HBITMAP old_b = (HBITMAP)SelectObject(mem, bmp);

                void* gfx = NULL;
                if (g_cv.from_hdc(mem, &gfx) == 0 && gfx) {
                    if (g_cv.set_smooth) g_cv.set_smooth(gfx, 4 /* SmoothingModeAntiAlias */);
                    if (g_cv.set_text_hint) g_cv.set_text_hint(gfx, 4 /* TextRenderingHintAntiAlias */);
                    if (g_cv.clear) g_cv.clear(gfx, 0xFF0F172Au);

                    cv->gfx = gfx;
                    cv->state_sp = 0;
                    if (cv->on_paint) {
                        cv->on_paint((int64_t)cw, (int64_t)ch);
                    }
                    cv->gfx = NULL;
                    g_cv.del_gfx(gfx);
                }

                BitBlt(hdc, 0, 0, cw, ch, mem, 0, 0, SRCCOPY);
                SelectObject(mem, old_b);
                DeleteObject(bmp);
                DeleteDC(mem);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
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
    cv->fill_color = 0xFF38BDF8u;
    strcpy_s(cv->font_family, sizeof(cv->font_family), "Segoe UI");
    cv->font_size = 14.0f;
    cv->hwnd = CreateWindowExW(WS_EX_CLIENTEDGE, cls, L"",
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP,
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

/* Events */
void np_gui_canvas_on_paint(void* cvh, void* fn)       { if (cvh) ((NpCanvas*)cvh)->on_paint = (CvPaintCb)fn; }
void np_gui_canvas_on_mouse_down(void* cvh, void* fn)  { if (cvh) ((NpCanvas*)cvh)->on_mouse_down = (CvMouseCb)fn; }
void np_gui_canvas_on_mouse_up(void* cvh, void* fn)    { if (cvh) ((NpCanvas*)cvh)->on_mouse_up = (CvMouseCb)fn; }
void np_gui_canvas_on_mouse_move(void* cvh, void* fn)  { if (cvh) ((NpCanvas*)cvh)->on_mouse_move = (CvMouseCb)fn; }
void np_gui_canvas_on_mouse_wheel(void* cvh, void* fn) { if (cvh) ((NpCanvas*)cvh)->on_mouse_wheel = (CvMouseCb)fn; }
void np_gui_canvas_on_key_down(void* cvh, void* fn)    { if (cvh) ((NpCanvas*)cvh)->on_key_down = (CvKeyCb)fn; }

/* Coordinate System Transforms */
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
    if (cv && cv->gfx && g_cv.translate) g_cv.translate(cv->gfx, (REAL)dx, (REAL)dy, 0 /* MatrixOrderPrepend */);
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

/* Styles & Drawing */
void np_gui_canvas_clear(void* cvh, int64_t argb) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (cv && cv->gfx && g_cv.clear) g_cv.clear(cv->gfx, (ARGB)argb);
}

void np_gui_canvas_set_stroke(void* cvh, int64_t argb, double width) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv) return;
    cv->stroke_color = (ARGB)argb;
    cv->stroke_width = (REAL)(width > 0.0 ? width : 1.0);
}

void np_gui_canvas_set_fill(void* cvh, int64_t argb) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (cv) cv->fill_color = (ARGB)argb;
}

void np_gui_canvas_set_font(void* cvh, const char* family, double size, int64_t bold, int64_t italic) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv) return;
    if (family && family[0]) {
        strncpy(cv->font_family, family, sizeof(cv->font_family) - 1);
        cv->font_family[sizeof(cv->font_family) - 1] = '\0';
    }
    cv->font_size = (REAL)(size > 1.0 ? size : 12.0);
    cv->font_style = (bold ? 1 : 0) | (italic ? 2 : 0);
}

void np_gui_canvas_point(void* cvh, double x, double y, double radius) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx) return;
    REAL r = (REAL)(radius > 0.0 ? radius : 2.5);
    void* br = NULL;
    if (g_cv.create_brush(cv->fill_color, &br) == 0 && br) {
        g_cv.fill_ellipse(cv->gfx, br, (REAL)x - r, (REAL)y - r, r * 2.0f, r * 2.0f);
        g_cv.del_brush(br);
    }
}

void np_gui_canvas_line(void* cvh, double x1, double y1, double x2, double y2) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx) return;
    void* pen = NULL;
    if (g_cv.create_pen(cv->stroke_color, cv->stroke_width, 2 /* UnitPixel */, &pen) == 0 && pen) {
        g_cv.draw_line(cv->gfx, pen, (REAL)x1, (REAL)y1, (REAL)x2, (REAL)y2);
        g_cv.del_pen(pen);
    }
}

void np_gui_canvas_rect(void* cvh, double x, double y, double w, double h, int64_t filled, int64_t stroked) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx) return;
    if (filled) {
        void* br = NULL;
        if (g_cv.create_brush(cv->fill_color, &br) == 0 && br) {
            g_cv.fill_rect(cv->gfx, br, (REAL)x, (REAL)y, (REAL)w, (REAL)h);
            g_cv.del_brush(br);
        }
    }
    if (stroked) {
        void* pen = NULL;
        if (g_cv.create_pen(cv->stroke_color, cv->stroke_width, 2, &pen) == 0 && pen) {
            g_cv.draw_rect(cv->gfx, pen, (REAL)x, (REAL)y, (REAL)w, (REAL)h);
            g_cv.del_pen(pen);
        }
    }
}

void np_gui_canvas_ellipse(void* cvh, double x, double y, double w, double h, int64_t filled, int64_t stroked) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx) return;
    if (filled) {
        void* br = NULL;
        if (g_cv.create_brush(cv->fill_color, &br) == 0 && br) {
            g_cv.fill_ellipse(cv->gfx, br, (REAL)x, (REAL)y, (REAL)w, (REAL)h);
            g_cv.del_brush(br);
        }
    }
    if (stroked) {
        void* pen = NULL;
        if (g_cv.create_pen(cv->stroke_color, cv->stroke_width, 2, &pen) == 0 && pen) {
            g_cv.draw_ellipse(cv->gfx, pen, (REAL)x, (REAL)y, (REAL)w, (REAL)h);
            g_cv.del_pen(pen);
        }
    }
}

void np_gui_canvas_bezier(void* cvh, double x1, double y1, double cx1, double cy1, double cx2, double cy2, double x2, double y2) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx || !g_cv.draw_bezier) return;
    void* pen = NULL;
    if (g_cv.create_pen(cv->stroke_color, cv->stroke_width, 2, &pen) == 0 && pen) {
        g_cv.draw_bezier(cv->gfx, pen, (REAL)x1, (REAL)y1, (REAL)cx1, (REAL)cy1,
                         (REAL)cx2, (REAL)cy2, (REAL)x2, (REAL)y2);
        g_cv.del_pen(pen);
    }
}

static int cv_parse_points(const char* pts_str, GpPointF* out, int max_n) {
    if (!pts_str || !*pts_str) return 0;
    int n = 0;
    const char* p = pts_str;
    while (*p && n < max_n) {
        double x = 0.0, y = 0.0;
        if (sscanf(p, "%lf,%lf", &x, &y) == 2) {
            out[n].X = (REAL)x;
            out[n].Y = (REAL)y;
            n++;
        }
        const char* semi = strchr(p, ';');
        if (!semi) break;
        p = semi + 1;
    }
    return n;
}

void np_gui_canvas_polyline(void* cvh, const char* pts_str, int64_t closed, int64_t filled) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx) return;
    GpPointF pts[512];
    int n = cv_parse_points(pts_str, pts, 512);
    if (n < 2) return;
    if (filled && n >= 3 && g_cv.fill_poly) {
        void* br = NULL;
        if (g_cv.create_brush(cv->fill_color, &br) == 0 && br) {
            g_cv.fill_poly(cv->gfx, br, pts, n, 0 /* FillModeAlternate */);
            g_cv.del_brush(br);
        }
    }
    void* pen = NULL;
    if (g_cv.create_pen(cv->stroke_color, cv->stroke_width, 2, &pen) == 0 && pen) {
        if (closed && n >= 3 && g_cv.draw_poly) g_cv.draw_poly(cv->gfx, pen, pts, n);
        else if (g_cv.draw_lines) g_cv.draw_lines(cv->gfx, pen, pts, n);
        g_cv.del_pen(pen);
    }
}

void np_gui_canvas_curve(void* cvh, const char* pts_str, double tension) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx || !g_cv.draw_curve2) return;
    GpPointF pts[512];
    int n = cv_parse_points(pts_str, pts, 512);
    if (n < 2) return;
    void* pen = NULL;
    if (g_cv.create_pen(cv->stroke_color, cv->stroke_width, 2, &pen) == 0 && pen) {
        g_cv.draw_curve2(cv->gfx, pen, pts, n, (REAL)tension);
        g_cv.del_pen(pen);
    }
}

void np_gui_canvas_text(void* cvh, const char* text, double x, double y, int64_t argb) {
    NpCanvas* cv = (NpCanvas*)cvh;
    if (!cv || !cv->gfx || !text || !g_cv.create_fam || !g_cv.create_font || !g_cv.draw_str) return;
    wchar_t* wf = cv_u8_to_w(cv->font_family);
    wchar_t* wt = cv_u8_to_w(text);
    void* fam = NULL;
    void* font = NULL;
    void* br = NULL;
    if (g_cv.create_fam(wf, NULL, &fam) == 0 && fam) {
        if (g_cv.create_font(fam, cv->font_size, cv->font_style, 2 /* UnitPixel */, &font) == 0 && font) {
            if (g_cv.create_brush((ARGB)argb, &br) == 0 && br) {
                GpRectF layout = { (REAL)x, (REAL)y, 0.0f, 0.0f };
                g_cv.draw_str(cv->gfx, wt, -1, font, &layout, NULL, br);
                g_cv.del_brush(br);
            }
            g_cv.del_font(font);
        }
        g_cv.del_fam(fam);
    }
    free(wt);
    free(wf);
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
void np_gui_canvas_on_key_down(void* c, void* f) { (void)c;(void)f; }
void np_gui_canvas_save(void* c) { (void)c; }
void np_gui_canvas_restore(void* c) { (void)c; }
void np_gui_canvas_translate(void* c, double x, double y) { (void)c;(void)x;(void)y; }
void np_gui_canvas_rotate(void* c, double d) { (void)c;(void)d; }
void np_gui_canvas_scale(void* c, double x, double y) { (void)c;(void)x;(void)y; }
void np_gui_canvas_reset_transform(void* c) { (void)c; }
void np_gui_canvas_clear(void* c, int64_t a) { (void)c;(void)a; }
void np_gui_canvas_set_stroke(void* c, int64_t a, double w) { (void)c;(void)a;(void)w; }
void np_gui_canvas_set_fill(void* c, int64_t a) { (void)c;(void)a; }
void np_gui_canvas_set_font(void* c, const char* f, double s, int64_t b, int64_t i) { (void)c;(void)f;(void)s;(void)b;(void)i; }
void np_gui_canvas_point(void* c, double x, double y, double r) { (void)c;(void)x;(void)y;(void)r; }
void np_gui_canvas_line(void* c, double x1, double y1, double x2, double y2) { (void)c;(void)x1;(void)y1;(void)x2;(void)y2; }
void np_gui_canvas_rect(void* c, double x, double y, double w, double h, int64_t f, int64_t s) { (void)c;(void)x;(void)y;(void)w;(void)h;(void)f;(void)s; }
void np_gui_canvas_ellipse(void* c, double x, double y, double w, double h, int64_t f, int64_t s) { (void)c;(void)x;(void)y;(void)w;(void)h;(void)f;(void)s; }
void np_gui_canvas_bezier(void* c, double x1, double y1, double c1, double c2, double c3, double c4, double x2, double y2) { (void)c;(void)x1;(void)y1;(void)c1;(void)c2;(void)c3;(void)c4;(void)x2;(void)y2; }
void np_gui_canvas_polyline(void* c, const char* p, int64_t cl, int64_t f) { (void)c;(void)p;(void)cl;(void)f; }
void np_gui_canvas_curve(void* c, const char* p, double t) { (void)c;(void)p;(void)t; }
void np_gui_canvas_text(void* c, const char* t, double x, double y, int64_t a) { (void)c;(void)t;(void)x;(void)y;(void)a; }
#endif
