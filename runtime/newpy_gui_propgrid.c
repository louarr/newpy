/* =========================================================================
 * NewPy Runtime: Win32 PropertyGrid Control (split from newpy_gui.c)
 * ========================================================================= */

#include "newpy_gui_internal.h"

#ifdef _WIN32
/* ---- PropertyGrid (Visual Studio-style 2-column inspector with categories & inline editors) ---- */
typedef struct NpGuiPropItem {
    int kind; /* 0=category, 1=text, 2=choice/bool */
    char* key;
    HWND editor;
    int ctrl_id;
} NpGuiPropItem;

typedef struct NpGuiPropGrid {
    NpGuiWindow* root;
    HWND hwnd;
    HFONT font;
    HFONT bold_font;
    int split_x;
    int dragging_split;
    int row_h;
    int count;
    NpGuiPropItem items[64];
    NpGuiStrFn on_change;
} NpGuiPropGrid;

static void np_gui_pg_layout(NpGuiPropGrid* pg) {
    if (!pg || !pg->hwnd) return;
    RECT rc;
    GetClientRect(pg->hwnd, &rc);
    int cw = rc.right - rc.left;
    if (pg->split_x < 60) pg->split_x = 60;
    if (cw > 120 && pg->split_x > cw - 60) pg->split_x = cw - 60;
    int val_x = pg->split_x + 2;
    int val_w = cw - val_x - 2;
    if (val_w < 20) val_w = 20;

    for (int i = 0; i < pg->count; ++i) {
        int y = i * pg->row_h;
        NpGuiPropItem* it = &pg->items[i];
        if (it->kind == 1 && it->editor) {
            SetWindowPos(it->editor, NULL, val_x, y + 1, val_w, pg->row_h - 2, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
            InvalidateRect(it->editor, NULL, FALSE);
        } else if (it->kind == 2 && it->editor) {
            SetWindowPos(it->editor, NULL, val_x, y + 1, val_w, 160, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
            InvalidateRect(it->editor, NULL, FALSE);
        }
    }
    InvalidateRect(pg->hwnd, NULL, FALSE);
}

static LRESULT CALLBACK np_gui_pg_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpGuiPropGrid* pg = (NpGuiPropGrid*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_COMMAND:
            if (pg && pg->on_change) {
                int code = HIWORD(wp);
                int id = LOWORD(wp);
                if (code == EN_CHANGE || code == CBN_SELCHANGE) {
                    for (int i = 0; i < pg->count; ++i) {
                        if (pg->items[i].ctrl_id == id && pg->items[i].editor) {
                            char* val = np_gui_get_text((void*)pg->items[i].editor);
                            size_t len = strlen(pg->items[i].key) + strlen(val) + 2;
                            char* msg_str = (char*)np_alloc((int64_t)len);
                            snprintf(msg_str, len, "%s=%s", pg->items[i].key, val);
                            np_gui_invoke_str_cb((void*)pg->on_change, msg_str);
                            return 0;
                        }
                    }
                }
            }
            return 0;
        case WM_SETCURSOR:
            if (pg && (HWND)wp == hwnd) {
                POINT pt;
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);
                if (pt.x >= pg->split_x - 3 && pt.x <= pg->split_x + 3) {
                    SetCursor(LoadCursorW(NULL, MAKEINTRESOURCEW(32644 /* IDC_SIZEWE */)));
                    return TRUE;
                }
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_LBUTTONDOWN:
            if (pg) {
                int x = (short)LOWORD(lp);
                if (x >= pg->split_x - 4 && x <= pg->split_x + 4) {
                    pg->dragging_split = 1;
                    SetCapture(hwnd);
                }
            }
            return 0;
        case WM_MOUSEMOVE:
            if (pg && pg->dragging_split) {
                pg->split_x = (short)LOWORD(lp);
                np_gui_pg_layout(pg);
            }
            return 0;
        case WM_LBUTTONUP:
            if (pg && pg->dragging_split) {
                pg->dragging_split = 0;
                ReleaseCapture();
            }
            return 0;
        case WM_SIZE:
            np_gui_pg_layout(pg);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC paint_dc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            int w = rc.right - rc.left, h = rc.bottom - rc.top;
            if (w > 0 && h > 0) {
                HDC hdc = CreateCompatibleDC(paint_dc);
                HBITMAP bmp = CreateCompatibleBitmap(paint_dc, w, h);
                HBITMAP old_bmp = (HBITMAP)SelectObject(hdc, bmp);
                FillRect(hdc, &rc, (HBRUSH)GetStockObject(WHITE_BRUSH));
                if (pg) {
                    HPEN pen = CreatePen(PS_SOLID, 1, RGB(218, 224, 232));
                    HPEN old_pen = (HPEN)SelectObject(hdc, pen);
                    SetBkMode(hdc, TRANSPARENT);
                    for (int i = 0; i < pg->count; ++i) {
                        int y = i * pg->row_h;
                        NpGuiPropItem* it = &pg->items[i];
                        RECT rrow = { 0, y, rc.right, y + pg->row_h };
                        if (it->kind == 0) {
                            HBRUSH cbr = CreateSolidBrush(RGB(232, 238, 246));
                            FillRect(hdc, &rrow, cbr);
                            DeleteObject(cbr);
                            SelectObject(hdc, pg->bold_font ? pg->bold_font : pg->font);
                            SetTextColor(hdc, RGB(30, 41, 59));
                            RECT tr = { 8, y, rc.right - 4, y + pg->row_h };
                            wchar_t* wk = np_gui_u8_to_w(it->key);
                            DrawTextW(hdc, wk, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                            free(wk);
                        } else {
                            RECT kbg = { 0, y, pg->split_x, y + pg->row_h };
                            HBRUSH kbr = CreateSolidBrush(RGB(248, 250, 252));
                            FillRect(hdc, &kbg, kbr);
                            DeleteObject(kbr);
                            SelectObject(hdc, pg->font);
                            SetTextColor(hdc, RGB(51, 65, 85));
                            RECT tr = { 10, y, pg->split_x - 4, y + pg->row_h };
                            wchar_t* wk = np_gui_u8_to_w(it->key);
                            DrawTextW(hdc, wk, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                            free(wk);
                            MoveToEx(hdc, pg->split_x, y, NULL);
                            LineTo(hdc, pg->split_x, y + pg->row_h);
                        }
                        MoveToEx(hdc, 0, y + pg->row_h - 1, NULL);
                        LineTo(hdc, rc.right, y + pg->row_h - 1);
                    }
                    SelectObject(hdc, old_pen);
                    DeleteObject(pen);
                }
                BitBlt(paint_dc, 0, 0, w, h, hdc, 0, 0, SRCCOPY);
                SelectObject(hdc, old_bmp);
                DeleteObject(bmp);
                DeleteDC(hdc);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void* np_gui_pg_new(void* wh, int64_t x, int64_t y, int64_t width, int64_t height) {
    NpGuiWindow* parent = (NpGuiWindow*)wh;
    static int reg = 0;
    const wchar_t* cls = L"NewPyGuiPropGrid";
    if (!reg) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof(wc));
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = np_gui_pg_wndproc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = cls;
        wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
        wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
        RegisterClassW(&wc);
        reg = 1;
    }
    NpGuiPropGrid* pg = (NpGuiPropGrid*)calloc(1, sizeof(NpGuiPropGrid));
    pg->root = parent->root ? parent->root : parent;
    pg->font = parent->font;
    pg->bold_font = CreateFontW(-14, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    pg->split_x = (int)(width > 120 ? (width * 45) / 100 : 100);
    pg->row_h = 26;
    pg->hwnd = CreateWindowExW(WS_EX_CLIENTEDGE, cls, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
                               (int)x, (int)y, (int)width, (int)height,
                               parent->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    SetWindowLongPtrW(pg->hwnd, GWLP_USERDATA, (LONG_PTR)pg);
    return pg;
}

void np_gui_pg_add_category(void* pgh, const char* name) {
    if (!pgh) return;
    NpGuiPropGrid* pg = (NpGuiPropGrid*)pgh;
    if (pg->count >= 64) return;
    NpGuiPropItem* it = &pg->items[pg->count++];
    it->kind = 0;
    it->key = _strdup(name ? name : "");
    np_gui_pg_layout(pg);
}

void np_gui_pg_add_text(void* pgh, const char* key, const char* val) {
    if (!pgh) return;
    NpGuiPropGrid* pg = (NpGuiPropGrid*)pgh;
    if (pg->count >= 64) return;
    int cid = 5000 + pg->count;
    NpGuiPropItem* it = &pg->items[pg->count++];
    it->kind = 1;
    it->key = _strdup(key ? key : "");
    it->ctrl_id = cid;
    wchar_t* wv = np_gui_u8_to_w(val ? val : "");
    it->editor = CreateWindowExW(0, L"EDIT", wv, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                 0, 0, 80, pg->row_h - 2, pg->hwnd, (HMENU)(intptr_t)cid,
                                 GetModuleHandleW(NULL), NULL);
    free(wv);
    if (pg->font) SendMessageW(it->editor, WM_SETFONT, (WPARAM)pg->font, TRUE);
    np_gui_pg_layout(pg);
}

void np_gui_pg_add_choice(void* pgh, const char* key, const char* opts_pipe, const char* selected) {
    if (!pgh) return;
    NpGuiPropGrid* pg = (NpGuiPropGrid*)pgh;
    if (pg->count >= 64) return;
    int cid = 5000 + pg->count;
    NpGuiPropItem* it = &pg->items[pg->count++];
    it->kind = 2;
    it->key = _strdup(key ? key : "");
    it->ctrl_id = cid;
    it->editor = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                                 0, 0, 80, 160, pg->hwnd, (HMENU)(intptr_t)cid,
                                 GetModuleHandleW(NULL), NULL);
    if (pg->font) SendMessageW(it->editor, WM_SETFONT, (WPARAM)pg->font, TRUE);
    int sel_idx = 0;
    if (opts_pipe && opts_pipe[0]) {
        char sep = (opts_pipe[0] == '\x1f') ? '\x1f' : '|';
        char* copy = _strdup(opts_pipe);
        char* tok = (sep == '\x1f') ? (copy + 1) : copy;
        int idx = 0;
        while (tok) {
            char* bar = strchr(tok, sep);
            if (bar) *bar = '\0';
            wchar_t* wo = np_gui_u8_to_w(tok);
            SendMessageW(it->editor, CB_ADDSTRING, 0, (LPARAM)wo);
            free(wo);
            if (selected && strcmp(tok, selected) == 0) sel_idx = idx;
            idx++;
            tok = bar ? (bar + 1) : NULL;
        }
        free(copy);
    }
    SendMessageW(it->editor, CB_SETCURSEL, (WPARAM)sel_idx, 0);
    np_gui_pg_layout(pg);
}

char* np_gui_pg_get(void* pgh, const char* key) {
    if (!pgh || !key) return np_gui_strdup_gc("");
    NpGuiPropGrid* pg = (NpGuiPropGrid*)pgh;
    for (int i = 0; i < pg->count; ++i) {
        if (pg->items[i].kind != 0 && strcmp(pg->items[i].key, key) == 0 && pg->items[i].editor) {
            return np_gui_get_text((void*)pg->items[i].editor);
        }
    }
    return np_gui_strdup_gc("");
}

void np_gui_pg_set(void* pgh, const char* key, const char* val) {
    if (!pgh || !key) return;
    NpGuiPropGrid* pg = (NpGuiPropGrid*)pgh;
    for (int i = 0; i < pg->count; ++i) {
        if (pg->items[i].kind == 1 && strcmp(pg->items[i].key, key) == 0 && pg->items[i].editor) {
            np_gui_set_text((void*)pg->items[i].editor, val);
            return;
        } else if (pg->items[i].kind == 2 && strcmp(pg->items[i].key, key) == 0 && pg->items[i].editor) {
            wchar_t* wv = np_gui_u8_to_w(val ? val : "");
            LRESULT idx = SendMessageW(pg->items[i].editor, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)wv);
            free(wv);
            if (idx != CB_ERR) SendMessageW(pg->items[i].editor, CB_SETCURSEL, (WPARAM)idx, 0);
            return;
        }
    }
}

void np_gui_pg_on_change(void* pgh, void* fn_ptr) {
    if (!pgh) return;
    ((NpGuiPropGrid*)pgh)->on_change = (NpGuiStrFn)fn_ptr;
}

void* np_gui_pg_hwnd(void* pgh) {
    return pgh ? (void*)((NpGuiPropGrid*)pgh)->hwnd : NULL;
}

#else
void* np_gui_pg_new(void* w, int64_t x, int64_t y, int64_t wi, int64_t hi) { (void)w;(void)x;(void)y;(void)wi;(void)hi; return NULL; }
void np_gui_pg_add_category(void* p, const char* n) { (void)p;(void)n; }
void np_gui_pg_add_text(void* p, const char* k, const char* v) { (void)p;(void)k;(void)v; }
void np_gui_pg_add_choice(void* p, const char* k, const char* o, const char* s) { (void)p;(void)k;(void)o;(void)s; }
char* np_gui_pg_get(void* p, const char* k) { (void)p;(void)k; return np_gui_strdup_gc(""); }
void np_gui_pg_set(void* p, const char* k, const char* v) { (void)p;(void)k;(void)v; }
void np_gui_pg_on_change(void* p, void* f) { (void)p;(void)f; }
void* np_gui_pg_hwnd(void* p) { (void)p; return NULL; }
#endif
