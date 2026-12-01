/* =========================================================================
 * NewPy Runtime: Pure Native Win32 GUI (Milestone 22 — std/gui)
 * Zero WebView2 dependency — uses only Win32 user32/gdi32/comctl32.
 * ========================================================================= */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void* np_alloc(int64_t bytes);
extern void np_throw(const char* msg);

static char* np_gui_strdup_gc(const char* s) {
    if (!s) s = "";
    size_t n = strlen(s);
    char* out = (char*)np_alloc((int64_t)(n + 1));
    if (n > 0) memcpy(out, s, n);
    out[n] = '\0';
    return out;
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

static wchar_t* np_gui_u8_to_w(const char* s) {
    if (!s) s = "";
    int needed = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (needed <= 0) needed = 1;
    wchar_t* w = (wchar_t*)calloc((size_t)needed, sizeof(wchar_t));
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, needed);
    return w;
}

static char* np_gui_w_to_u8_gc(const wchar_t* w) {
    if (!w) return np_gui_strdup_gc("");
    int needed = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (needed <= 0) return np_gui_strdup_gc("");
    char* tmp = (char*)calloc((size_t)needed, 1);
    if (!tmp) return np_gui_strdup_gc("");
    WideCharToMultiByte(CP_UTF8, 0, w, -1, tmp, needed, NULL, NULL);
    char* res = np_gui_strdup_gc(tmp);
    free(tmp);
    return res;
}

typedef void (*NpGuiClickFn)(int64_t);

typedef struct NpGuiCmdEntry {
    int id;
    NpGuiClickFn fn;
    struct NpGuiCmdEntry* next;
} NpGuiCmdEntry;

typedef struct NpGuiWindow {
    HWND hwnd;
    HFONT font;
    int next_id;
    NpGuiCmdEntry* cmds;
} NpGuiWindow;

static void np_gui_init_once(void) {
    static int inited = 0;
    if (inited) return;
    inited = 1;
    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_TREEVIEW_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);
}

static LRESULT CALLBACK np_gui_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpGuiWindow* w = (NpGuiWindow*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_COMMAND:
            if (w && HIWORD(wp) == BN_CLICKED) {
                int id = LOWORD(wp);
                for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
                    if (e->id == id && e->fn) {
                        e->fn((int64_t)id);
                        return 0;
                    }
                }
            }
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

static void np_gui_apply_font(NpGuiWindow* w, HWND ctrl) {
    if (w && w->font && ctrl) {
        SendMessageW(ctrl, WM_SETFONT, (WPARAM)w->font, TRUE);
    }
}

void* np_gui_window_new(const char* title, int64_t width, int64_t height) {
    np_gui_init_once();
    static int reg = 0;
    const wchar_t* cls_name = L"NewPyNativeGuiWindow";
    if (!reg) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = np_gui_wndproc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = cls_name;
        wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        RegisterClassW(&wc);
        reg = 1;
    }

    NpGuiWindow* w = (NpGuiWindow*)calloc(1, sizeof(NpGuiWindow));
    if (!w) np_throw("MemoryError: out of memory allocating native window");
    w->next_id = 1000;
    w->font = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                          CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    wchar_t* wt = np_gui_u8_to_w(title ? title : "NewPy Native App");
    w->hwnd = CreateWindowExW(
        0, cls_name, wt, WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, (int)width, (int)height,
        NULL, NULL, GetModuleHandleW(NULL), NULL
    );
    free(wt);
    if (!w->hwnd) {
        free(w);
        np_throw("GuiError: failed to create Win32 window");
    }
    SetWindowLongPtrW(w->hwnd, GWLP_USERDATA, (LONG_PTR)w);
    return w;
}

void np_gui_window_set_title(void* wh, const char* title) {
    if (!wh) return;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    wchar_t* wt = np_gui_u8_to_w(title ? title : "");
    SetWindowTextW(w->hwnd, wt);
    free(wt);
}

void np_gui_window_close(void* wh) {
    if (!wh) return;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    PostMessageW(w->hwnd, WM_CLOSE, 0, 0);
}

void np_gui_window_run(void* wh) {
    if (!wh) return;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    ShowWindow(w->hwnd, SW_SHOW);
    UpdateWindow(w->hwnd);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (w->font) DeleteObject(w->font);
}

void* np_gui_label(void* wh, const char* text, int64_t x, int64_t y, int64_t width, int64_t height) {
    NpGuiWindow* w = (NpGuiWindow*)wh;
    wchar_t* wt = np_gui_u8_to_w(text ? text : "");
    HWND h = CreateWindowExW(0, L"STATIC", wt, WS_CHILD | WS_VISIBLE,
                             (int)x, (int)y, (int)width, (int)height,
                             w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    free(wt);
    np_gui_apply_font(w, h);
    return (void*)h;
}

void* np_gui_button(void* wh, const char* text, int64_t x, int64_t y, int64_t width, int64_t height, void* fn_ptr) {
    NpGuiWindow* w = (NpGuiWindow*)wh;
    int id = w->next_id++;
    if (fn_ptr) {
        NpGuiCmdEntry* e = (NpGuiCmdEntry*)calloc(1, sizeof(NpGuiCmdEntry));
        e->id = id;
        e->fn = (NpGuiClickFn)fn_ptr;
        e->next = w->cmds;
        w->cmds = e;
    }
    wchar_t* wt = np_gui_u8_to_w(text ? text : "Button");
    HWND h = CreateWindowExW(0, L"BUTTON", wt, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                             (int)x, (int)y, (int)width, (int)height,
                             w->hwnd, (HMENU)(intptr_t)id, GetModuleHandleW(NULL), NULL);
    free(wt);
    np_gui_apply_font(w, h);
    return (void*)h;
}

void* np_gui_input(void* wh, const char* text, int64_t x, int64_t y, int64_t width, int64_t height) {
    NpGuiWindow* w = (NpGuiWindow*)wh;
    wchar_t* wt = np_gui_u8_to_w(text ? text : "");
    HWND h = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", wt, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                             (int)x, (int)y, (int)width, (int)height,
                             w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    free(wt);
    np_gui_apply_font(w, h);
    return (void*)h;
}

void* np_gui_checkbox(void* wh, const char* text, int64_t x, int64_t y, int64_t width, int64_t height, int64_t checked) {
    NpGuiWindow* w = (NpGuiWindow*)wh;
    wchar_t* wt = np_gui_u8_to_w(text ? text : "");
    HWND h = CreateWindowExW(0, L"BUTTON", wt, WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                             (int)x, (int)y, (int)width, (int)height,
                             w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    free(wt);
    np_gui_apply_font(w, h);
    if (checked) SendMessageW(h, BM_SETCHECK, BST_CHECKED, 0);
    return (void*)h;
}

void* np_gui_progress(void* wh, int64_t x, int64_t y, int64_t width, int64_t height, int64_t pct) {
    NpGuiWindow* w = (NpGuiWindow*)wh;
    HWND h = CreateWindowExW(0, PROGRESS_CLASSW, NULL, WS_CHILD | WS_VISIBLE,
                             (int)x, (int)y, (int)width, (int)height,
                             w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    SendMessageW(h, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
    SendMessageW(h, PBM_SETPOS, (WPARAM)pct, 0);
    return (void*)h;
}

void np_gui_progress_set(void* ch, int64_t pct) {
    if (!ch) return;
    SendMessageW((HWND)ch, PBM_SETPOS, (WPARAM)pct, 0);
}

char* np_gui_get_text(void* ch) {
    if (!ch) return np_gui_strdup_gc("");
    HWND h = (HWND)ch;
    int len = GetWindowTextLengthW(h);
    wchar_t* buf = (wchar_t*)calloc((size_t)len + 2, sizeof(wchar_t));
    GetWindowTextW(h, buf, len + 1);
    char* res = np_gui_w_to_u8_gc(buf);
    free(buf);
    return res;
}

void np_gui_set_text(void* ch, const char* text) {
    if (!ch) return;
    wchar_t* wt = np_gui_u8_to_w(text ? text : "");
    SetWindowTextW((HWND)ch, wt);
    free(wt);
}

int64_t np_gui_is_checked(void* ch) {
    if (!ch) return 0;
    return (SendMessageW((HWND)ch, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
}

void np_gui_set_checked(void* ch, int64_t checked) {
    if (!ch) return;
    SendMessageW((HWND)ch, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
}

/* ---- Native Win32 ListView Table ---- */
void* np_gui_table(void* wh, int64_t x, int64_t y, int64_t width, int64_t height, const char* cols_pipe) {
    NpGuiWindow* w = (NpGuiWindow*)wh;
    HWND h = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                             WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL,
                             (int)x, (int)y, (int)width, (int)height,
                             w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    ListView_SetExtendedListViewStyle(h, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
    np_gui_apply_font(w, h);

    if (cols_pipe && cols_pipe[0]) {
        char* copy = _strdup(cols_pipe);
        int col_count = 1;
        for (char* p = copy; *p; ++p) if (*p == '|') col_count++;
        int col_w = (int)(width > 40 ? (width - 24) / col_count : 100);
        int idx = 0;
        char* tok = copy;
        while (tok) {
            char* bar = strchr(tok, '|');
            if (bar) *bar = '\0';
            wchar_t* wc = np_gui_u8_to_w(tok);
            LVCOLUMNW lvc;
            memset(&lvc, 0, sizeof(lvc));
            lvc.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
            lvc.pszText = wc;
            lvc.cx = col_w;
            lvc.iSubItem = idx;
            SendMessageW(h, LVM_INSERTCOLUMNW, (WPARAM)idx, (LPARAM)&lvc);
            free(wc);
            idx++;
            tok = bar ? (bar + 1) : NULL;
        }
        free(copy);
    }
    return (void*)h;
}

void np_gui_table_add_row(void* th, const char* cells_pipe) {
    if (!th || !cells_pipe) return;
    HWND h = (HWND)th;
    int row_idx = ListView_GetItemCount(h);
    char* copy = _strdup(cells_pipe);
    int col = 0;
    char* tok = copy;
    while (tok) {
        char* bar = strchr(tok, '|');
        if (bar) *bar = '\0';
        wchar_t* wc = np_gui_u8_to_w(tok);
        if (col == 0) {
            LVITEMW lvi;
            memset(&lvi, 0, sizeof(lvi));
            lvi.mask = LVIF_TEXT;
            lvi.iItem = row_idx;
            lvi.iSubItem = 0;
            lvi.pszText = wc;
            SendMessageW(h, LVM_INSERTITEMW, 0, (LPARAM)&lvi);
        } else {
            LVITEMW lvi;
            memset(&lvi, 0, sizeof(lvi));
            lvi.iSubItem = col;
            lvi.pszText = wc;
            SendMessageW(h, LVM_SETITEMTEXTW, (WPARAM)row_idx, (LPARAM)&lvi);
        }
        free(wc);
        col++;
        tok = bar ? (bar + 1) : NULL;
    }
    free(copy);
}

void np_gui_table_clear(void* th) {
    if (!th) return;
    ListView_DeleteAllItems((HWND)th);
}

/* ---- Native Win32 TreeView ---- */
void* np_gui_treeview(void* wh, int64_t x, int64_t y, int64_t width, int64_t height) {
    NpGuiWindow* w = (NpGuiWindow*)wh;
    HWND h = CreateWindowExW(WS_EX_CLIENTEDGE, WC_TREEVIEWW, L"",
                             WS_CHILD | WS_VISIBLE | TVS_HASLINES | TVS_HASBUTTONS | TVS_LINESATROOT,
                             (int)x, (int)y, (int)width, (int)height,
                             w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    np_gui_apply_font(w, h);
    return (void*)h;
}

void* np_gui_tree_add_node(void* tvh, void* parent_item, const char* text) {
    if (!tvh) return NULL;
    HWND h = (HWND)tvh;
    wchar_t* wt = np_gui_u8_to_w(text ? text : "");
    TVINSERTSTRUCTW tvis;
    memset(&tvis, 0, sizeof(tvis));
    tvis.hParent = parent_item ? (HTREEITEM)parent_item : TVI_ROOT;
    tvis.hInsertAfter = TVI_LAST;
    tvis.item.mask = TVIF_TEXT;
    tvis.item.pszText = wt;
    HTREEITEM item = (HTREEITEM)SendMessageW(h, TVM_INSERTITEMW, 0, (LPARAM)&tvis);
    free(wt);
    return (void*)item;
}

void* np_gui_tree_add_root(void* tvh, const char* text) {
    return np_gui_tree_add_node(tvh, NULL, text);
}

void np_gui_tree_expand(void* tvh, void* item) {
    if (!tvh || !item) return;
    TreeView_Expand((HWND)tvh, (HTREEITEM)item, TVE_EXPAND);
}

#else
void* np_gui_window_new(const char* t, int64_t w, int64_t h) { (void)t;(void)w;(void)h; np_throw("GuiError: std/gui is currently supported on Windows"); return NULL; }
void np_gui_window_set_title(void* w, const char* t) { (void)w;(void)t; }
void np_gui_window_close(void* w) { (void)w; }
void np_gui_window_run(void* w) { (void)w; }
void* np_gui_label(void* w, const char* t, int64_t x, int64_t y, int64_t wi, int64_t hi) { (void)w;(void)t;(void)x;(void)y;(void)wi;(void)hi; return NULL; }
void* np_gui_button(void* w, const char* t, int64_t x, int64_t y, int64_t wi, int64_t hi, void* f) { (void)w;(void)t;(void)x;(void)y;(void)wi;(void)hi;(void)f; return NULL; }
void* np_gui_input(void* w, const char* t, int64_t x, int64_t y, int64_t wi, int64_t hi) { (void)w;(void)t;(void)x;(void)y;(void)wi;(void)hi; return NULL; }
void* np_gui_checkbox(void* w, const char* t, int64_t x, int64_t y, int64_t wi, int64_t hi, int64_t c) { (void)w;(void)t;(void)x;(void)y;(void)wi;(void)hi;(void)c; return NULL; }
void* np_gui_progress(void* w, int64_t x, int64_t y, int64_t wi, int64_t hi, int64_t p) { (void)w;(void)x;(void)y;(void)wi;(void)hi;(void)p; return NULL; }
void np_gui_progress_set(void* c, int64_t p) { (void)c;(void)p; }
char* np_gui_get_text(void* c) { (void)c; return np_gui_strdup_gc(""); }
void np_gui_set_text(void* c, const char* t) { (void)c;(void)t; }
int64_t np_gui_is_checked(void* c) { (void)c; return 0; }
void np_gui_set_checked(void* c, int64_t v) { (void)c;(void)v; }
void* np_gui_table(void* w, int64_t x, int64_t y, int64_t wi, int64_t hi, const char* c) { (void)w;(void)x;(void)y;(void)wi;(void)hi;(void)c; return NULL; }
void np_gui_table_add_row(void* t, const char* r) { (void)t;(void)r; }
void np_gui_table_clear(void* t) { (void)t; }
void* np_gui_treeview(void* w, int64_t x, int64_t y, int64_t wi, int64_t hi) { (void)w;(void)x;(void)y;(void)wi;(void)hi; return NULL; }
void* np_gui_tree_add_node(void* tv, void* p, const char* t) { (void)tv;(void)p;(void)t; return NULL; }
void np_gui_tree_expand(void* tv, void* i) { (void)tv;(void)i; }
#endif
