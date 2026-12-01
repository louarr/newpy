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
#include <shellapi.h>
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")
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
typedef void (*NpGuiStrFn)(const char*);

typedef struct NpGuiCmdEntry {
    int id;
    HWND hwnd;
    int kind; /* 1=button, 2=table_sel, 3=tree_sel, 4=slider */
    NpGuiClickFn fn;
    NpGuiStrFn sfn;
    struct NpGuiCmdEntry* next;
} NpGuiCmdEntry;

typedef struct NpGuiAnchorEntry {
    HWND hwnd;
    int x, y, w, h;
    int init_cw, init_ch;
    int flags; /* 1=L, 2=T, 4=R, 8=B */
    struct NpGuiAnchorEntry* next;
} NpGuiAnchorEntry;

typedef struct NpGuiWindow {
    struct NpGuiWindow* root;
    HWND hwnd;
    HFONT font;
    HMENU menubar;
    HWND toolbar;
    HWND statusbar;
    int next_id;
    NpGuiCmdEntry* cmds;
    NpGuiAnchorEntry* anchors;
} NpGuiWindow;

static void np_gui_init_once(void) {
    static int inited = 0;
    if (inited) return;
    inited = 1;
    /* Enable Per-Monitor DPI Awareness v2 if available (Windows 10 1703+) */
    HMODULE u32 = GetModuleHandleA("user32.dll");
    if (u32) {
        typedef BOOL (WINAPI *SetDpiCtxFn)(void*);
        SetDpiCtxFn fn = (SetDpiCtxFn)GetProcAddress(u32, "SetProcessDpiAwarenessContext");
        if (fn) fn((void*)(intptr_t)-4 /* DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 */);
    }
    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_TREEVIEW_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);
}

static LRESULT CALLBACK np_gui_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpGuiWindow* w = (NpGuiWindow*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_COMMAND:
            if (w && (HIWORD(wp) == BN_CLICKED || HIWORD(wp) == 0)) {
                int id = LOWORD(wp);
                for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
                    if (e->kind == 1 && e->id == id && e->fn) {
                        e->fn((int64_t)id);
                        return 0;
                    }
                }
            }
            return 0;
        case WM_SIZE:
            if (w) {
                if (w->toolbar) SendMessageW(w->toolbar, TB_AUTOSIZE, 0, 0);
                if (w->statusbar) SendMessageW(w->statusbar, WM_SIZE, 0, 0);
                if (w->anchors) {
                    int cw = LOWORD(lp);
                    int ch = HIWORD(lp);
                    for (NpGuiAnchorEntry* a = w->anchors; a; a = a->next) {
                        int dx = cw - a->init_cw;
                        int dy = ch - a->init_ch;
                        int nx = a->x, ny = a->y, nw = a->w, nh = a->h;
                        if ((a->flags & 1) && (a->flags & 4)) nw = a->w + dx;
                        else if (a->flags & 4) nx = a->x + dx;
                        if ((a->flags & 2) && (a->flags & 8)) nh = a->h + dy;
                        else if (a->flags & 8) ny = a->y + dy;
                        if (nw < 10) nw = 10;
                        if (nh < 10) nh = 10;
                        MoveWindow(a->hwnd, nx, ny, nw, nh, TRUE);
                    }
                }
            }
            return 0;
        case WM_HSCROLL:
            if (w && lp) {
                HWND src = (HWND)lp;
                for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
                    if (e->kind == 4 && e->hwnd == src && e->fn) {
                        int64_t pos = (int64_t)SendMessageW(src, TBM_GETPOS, 0, 0);
                        e->fn(pos);
                        return 0;
                    }
                }
            }
            return 0;
        case WM_NOTIFY:
            if (w && lp) {
                NMHDR* hdr = (NMHDR*)lp;
                if (hdr->code == LVN_ITEMCHANGED) {
                    NMLISTVIEW* nlv = (NMLISTVIEW*)lp;
                    if ((nlv->uChanged & LVIF_STATE) && (nlv->uNewState & LVIS_SELECTED)) {
                        for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
                            if (e->kind == 2 && e->hwnd == hdr->hwndFrom && e->fn) {
                                e->fn((int64_t)nlv->iItem);
                                return 0;
                            }
                        }
                    }
                } else if (hdr->code == TCN_SELCHANGE) {
                    int sel = (int)SendMessageW(hdr->hwndFrom, TCM_GETCURSEL, 0, 0);
                    for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
                        if (e->kind == 5 && e->hwnd == hdr->hwndFrom && e->fn) {
                            /* NpGuiTabs* stored in e->fn */
                            struct { NpGuiWindow* root; HWND hwnd; int count; NpGuiWindow* pages[32]; }* tb = (void*)e->fn;
                            for (int i = 0; i < tb->count; ++i) {
                                if (tb->pages[i]) {
                                    ShowWindow(tb->pages[i]->hwnd, (i == sel) ? SW_SHOW : SW_HIDE);
                                    if (i == sel) {
                                        RedrawWindow(tb->pages[i]->hwnd, NULL, NULL, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
                                    }
                                }
                            }
                            return 0;
                        }
                    }
                } else if (hdr->code == TVN_SELCHANGEDW) {
                    NMTREEVIEWW* ntv = (NMTREEVIEWW*)lp;
                    for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
                        if (e->kind == 3 && e->hwnd == hdr->hwndFrom && e->sfn) {
                            wchar_t buf[256];
                            buf[0] = L'\0';
                            TVITEMW tvi;
                            memset(&tvi, 0, sizeof(tvi));
                            tvi.mask = TVIF_TEXT;
                            tvi.hItem = ntv->itemNew.hItem;
                            tvi.pszText = buf;
                            tvi.cchTextMax = 255;
                            SendMessageW(hdr->hwndFrom, TVM_GETITEMW, 0, (LPARAM)&tvi);
                            e->sfn(np_gui_w_to_u8_gc(buf));
                            return 0;
                        }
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
    w->root = w;
    w->next_id = 1000;
    w->font = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                          CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    RECT adj = { 0, 0, (LONG)width, (LONG)height };
    AdjustWindowRectEx(&adj, WS_OVERLAPPEDWINDOW, FALSE, 0);
    wchar_t* wt = np_gui_u8_to_w(title ? title : "NewPy Native App");
    w->hwnd = CreateWindowExW(
        0, cls_name, wt, WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, adj.right - adj.left, adj.bottom - adj.top,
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
    NpGuiWindow* r = w->root ? w->root : w;
    int id = r->next_id++;
    if (fn_ptr) {
        NpGuiCmdEntry* e = (NpGuiCmdEntry*)calloc(1, sizeof(NpGuiCmdEntry));
        e->id = id;
        e->kind = 1;
        e->fn = (NpGuiClickFn)fn_ptr;
        e->next = r->cmds;
        r->cmds = e;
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

void np_gui_tree_on_select(void* wh, void* tvh, void* fn_ptr) {
    if (!wh || !tvh || !fn_ptr) return;
    NpGuiWindow* w = ((NpGuiWindow*)wh)->root ? ((NpGuiWindow*)wh)->root : (NpGuiWindow*)wh;
    NpGuiCmdEntry* e = (NpGuiCmdEntry*)calloc(1, sizeof(NpGuiCmdEntry));
    e->kind = 3;
    e->hwnd = (HWND)tvh;
    e->sfn = (NpGuiStrFn)fn_ptr;
    e->next = w->cmds;
    w->cmds = e;
}

void np_gui_table_on_select(void* wh, void* th, void* fn_ptr) {
    if (!wh || !th || !fn_ptr) return;
    NpGuiWindow* w = ((NpGuiWindow*)wh)->root ? ((NpGuiWindow*)wh)->root : (NpGuiWindow*)wh;
    NpGuiCmdEntry* e = (NpGuiCmdEntry*)calloc(1, sizeof(NpGuiCmdEntry));
    e->kind = 2;
    e->hwnd = (HWND)th;
    e->fn = (NpGuiClickFn)fn_ptr;
    e->next = w->cmds;
    w->cmds = e;
}

int64_t np_gui_table_selected(void* th) {
    if (!th) return -1;
    return (int64_t)SendMessageW((HWND)th, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED);
}

void* np_gui_textarea(void* wh, const char* text, int64_t x, int64_t y, int64_t width, int64_t height) {
    NpGuiWindow* w = (NpGuiWindow*)wh;
    wchar_t* wt = np_gui_u8_to_w(text ? text : "");
    HWND h = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", wt,
                             WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
                             (int)x, (int)y, (int)width, (int)height,
                             w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    free(wt);
    np_gui_apply_font(w, h);
    return (void*)h;
}

void* np_gui_select(void* wh, int64_t x, int64_t y, int64_t width, int64_t height, const char* opts_pipe) {
    NpGuiWindow* w = (NpGuiWindow*)wh;
    HWND h = CreateWindowExW(0, L"COMBOBOX", L"",
                             WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                             (int)x, (int)y, (int)width, (int)(height < 160 ? 160 : height),
                             w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    np_gui_apply_font(w, h);
    if (opts_pipe && opts_pipe[0]) {
        char* copy = _strdup(opts_pipe);
        char* tok = copy;
        while (tok) {
            char* bar = strchr(tok, '|');
            if (bar) *bar = '\0';
            wchar_t* wo = np_gui_u8_to_w(tok);
            SendMessageW(h, CB_ADDSTRING, 0, (LPARAM)wo);
            free(wo);
            tok = bar ? (bar + 1) : NULL;
        }
        free(copy);
        SendMessageW(h, CB_SETCURSEL, 0, 0);
    }
    return (void*)h;
}

void* np_gui_slider(void* wh, int64_t x, int64_t y, int64_t width, int64_t height, int64_t min_v, int64_t max_v, int64_t val, void* fn_ptr) {
    NpGuiWindow* w = (NpGuiWindow*)wh;
    HWND h = CreateWindowExW(0, TRACKBAR_CLASSW, L"",
                             WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_AUTOTICKS,
                             (int)x, (int)y, (int)width, (int)height,
                             w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    SendMessageW(h, TBM_SETRANGE, TRUE, MAKELONG((WORD)min_v, (WORD)max_v));
    SendMessageW(h, TBM_SETPOS, TRUE, (LPARAM)val);
    if (fn_ptr) {
        NpGuiCmdEntry* e = (NpGuiCmdEntry*)calloc(1, sizeof(NpGuiCmdEntry));
        e->kind = 4;
        e->hwnd = h;
        e->fn = (NpGuiClickFn)fn_ptr;
        e->next = w->cmds;
        w->cmds = e;
    }
    return (void*)h;
}

int64_t np_gui_slider_get(void* ch) {
    if (!ch) return 0;
    return (int64_t)SendMessageW((HWND)ch, TBM_GETPOS, 0, 0);
}

void np_gui_set_enabled(void* ch, int64_t en) {
    if (!ch) return;
    EnableWindow((HWND)ch, en ? TRUE : FALSE);
}

void np_gui_set_visible(void* ch, int64_t vis) {
    if (!ch) return;
    ShowWindow((HWND)ch, vis ? SW_SHOW : SW_HIDE);
}

void np_gui_set_anchor(void* wh, void* ch, int64_t flags) {
    if (!wh || !ch) return;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    HWND ctrl = (HWND)ch;
    RECT crc, wrc;
    GetClientRect(w->hwnd, &crc);
    GetWindowRect(ctrl, &wrc);
    POINT pt = { wrc.left, wrc.top };
    ScreenToClient(w->hwnd, &pt);
    NpGuiAnchorEntry* a = (NpGuiAnchorEntry*)calloc(1, sizeof(NpGuiAnchorEntry));
    a->hwnd = ctrl;
    a->x = pt.x;
    a->y = pt.y;
    a->w = wrc.right - wrc.left;
    a->h = wrc.bottom - wrc.top;
    a->init_cw = crc.right - crc.left;
    a->init_ch = crc.bottom - crc.top;
    a->flags = (int)flags;
    a->next = w->anchors;
    w->anchors = a;
}

void* np_gui_menu_add_popup(void* wh, const char* title) {
    if (!wh) return NULL;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    if (!w->menubar) {
        RECT old_c;
        GetClientRect(w->hwnd, &old_c);
        w->menubar = CreateMenu();
        SetMenu(w->hwnd, w->menubar);
        RECT adj = { 0, 0, old_c.right - old_c.left, old_c.bottom - old_c.top };
        AdjustWindowRectEx(&adj, WS_OVERLAPPEDWINDOW, TRUE, 0);
        SetWindowPos(w->hwnd, NULL, 0, 0, adj.right - adj.left, adj.bottom - adj.top, SWP_NOMOVE | SWP_NOZORDER);
    }
    HMENU sub = CreatePopupMenu();
    wchar_t* wt = np_gui_u8_to_w(title ? title : "Menu");
    AppendMenuW(w->menubar, MF_POPUP, (UINT_PTR)sub, wt);
    free(wt);
    DrawMenuBar(w->hwnd);
    return (void*)sub;
}

void np_gui_menu_add_item(void* wh, void* popup, const char* label, void* fn_ptr) {
    if (!wh || !popup) return;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    int id = w->next_id++;
    if (fn_ptr) {
        NpGuiCmdEntry* e = (NpGuiCmdEntry*)calloc(1, sizeof(NpGuiCmdEntry));
        e->id = id;
        e->kind = 1;
        e->fn = (NpGuiClickFn)fn_ptr;
        e->next = w->cmds;
        w->cmds = e;
    }
    wchar_t* wl = np_gui_u8_to_w(label ? label : "Item");
    AppendMenuW((HMENU)popup, MF_STRING, (UINT_PTR)id, wl);
    free(wl);
}

void np_gui_menu_add_sep(void* popup) {
    if (!popup) return;
    AppendMenuW((HMENU)popup, MF_SEPARATOR, 0, NULL);
}

/* ---- Icons, Bitmaps, ImageList, Toolbar, StatusBar ---- */
void* np_gui_load_icon(const char* path, int64_t size) {
    if (!path || !path[0]) return NULL;
    wchar_t* wp = np_gui_u8_to_w(path);
    HICON hi = (HICON)LoadImageW(NULL, wp, IMAGE_ICON, (int)size, (int)size, LR_LOADFROMFILE);
    free(wp);
    return (void*)hi;
}

void* np_gui_load_bitmap(const char* path) {
    if (!path || !path[0]) return NULL;
    wchar_t* wp = np_gui_u8_to_w(path);
    HBITMAP hb = (HBITMAP)LoadImageW(NULL, wp, IMAGE_BITMAP, 0, 0, LR_LOADFROMFILE);
    free(wp);
    return (void*)hb;
}

void* np_gui_stock_icon(const char* name) {
    if (!name) name = "file";
    SHSTOCKICONID id = SIID_DOCNOASSOC;
    if (strcmp(name, "folder") == 0) id = SIID_FOLDER;
    else if (strcmp(name, "folder_open") == 0) id = SIID_FOLDEROPEN;
    else if (strcmp(name, "file") == 0) id = SIID_DOCNOASSOC;
    else if (strcmp(name, "app") == 0) id = SIID_APPLICATION;
    else if (strcmp(name, "info") == 0) id = SIID_INFO;
    else if (strcmp(name, "warning") == 0) id = SIID_WARNING;
    else if (strcmp(name, "error") == 0) id = SIID_ERROR;
    else if (strcmp(name, "delete") == 0) id = SIID_DELETE;
    else if (strcmp(name, "find") == 0 || strcmp(name, "search") == 0) id = SIID_FIND;
    else if (strcmp(name, "help") == 0) id = SIID_HELP;
    else if (strcmp(name, "settings") == 0) id = SIID_SETTINGS;
    else if (strcmp(name, "drive") == 0) id = SIID_DRIVEFIXED;
    SHSTOCKICONINFO sii;
    memset(&sii, 0, sizeof(sii));
    sii.cbSize = sizeof(sii);
    if (SUCCEEDED(SHGetStockIconInfo(id, SHGSI_ICON | SHGSI_SMALLICON, &sii))) {
        return (void*)sii.hIcon;
    }
    return (void*)LoadIconW(NULL, MAKEINTRESOURCEW(32512));
}

void np_gui_window_set_icon(void* wh, void* icon) {
    if (!wh || !icon) return;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    SendMessageW(w->hwnd, WM_SETICON, ICON_SMALL, (LPARAM)icon);
    SendMessageW(w->hwnd, WM_SETICON, ICON_BIG, (LPARAM)icon);
}

void* np_gui_imagelist_new(int64_t size) {
    int sz = (size > 0) ? (int)size : 16;
    return (void*)ImageList_Create(sz, sz, ILC_COLOR32 | ILC_MASK, 8, 8);
}

int64_t np_gui_imagelist_add_icon(void* il, void* icon) {
    if (!il || !icon) return -1;
    return (int64_t)ImageList_AddIcon((HIMAGELIST)il, (HICON)icon);
}

void np_gui_tree_set_imagelist(void* tvh, void* il) {
    if (!tvh || !il) return;
    SendMessageW((HWND)tvh, TVM_SETIMAGELIST, TVSIL_NORMAL, (LPARAM)il);
}

void* np_gui_tree_add_node_icon(void* tvh, void* parent_item, const char* text, int64_t icon_idx) {
    if (!tvh) return NULL;
    HWND h = (HWND)tvh;
    wchar_t* wt = np_gui_u8_to_w(text ? text : "");
    TVINSERTSTRUCTW tvis;
    memset(&tvis, 0, sizeof(tvis));
    tvis.hParent = parent_item ? (HTREEITEM)parent_item : TVI_ROOT;
    tvis.hInsertAfter = TVI_LAST;
    tvis.item.mask = TVIF_TEXT | TVIF_IMAGE | TVIF_SELECTEDIMAGE;
    tvis.item.pszText = wt;
    tvis.item.iImage = (int)icon_idx;
    tvis.item.iSelectedImage = (int)icon_idx;
    HTREEITEM item = (HTREEITEM)SendMessageW(h, TVM_INSERTITEMW, 0, (LPARAM)&tvis);
    free(wt);
    return (void*)item;
}

void* np_gui_tree_add_root_icon(void* tvh, const char* text, int64_t icon_idx) {
    return np_gui_tree_add_node_icon(tvh, NULL, text, icon_idx);
}

void np_gui_table_set_imagelist(void* th, void* il) {
    if (!th || !il) return;
    SendMessageW((HWND)th, LVM_SETIMAGELIST, LVSIL_SMALL, (LPARAM)il);
}

void* np_gui_toolbar_new(void* wh) {
    if (!wh) return NULL;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    HWND tb = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL,
                              WS_CHILD | WS_VISIBLE | TBSTYLE_FLAT | TBSTYLE_LIST | CCS_TOP,
                              0, 0, 0, 0, w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    SendMessageW(tb, TB_BUTTONSTRUCTSIZE, (WPARAM)sizeof(TBBUTTON), 0);
    np_gui_apply_font(w, tb);
    w->toolbar = tb;
    return (void*)tb;
}

void np_gui_toolbar_set_imagelist(void* tb, void* il) {
    if (!tb || !il) return;
    SendMessageW((HWND)tb, TB_SETIMAGELIST, 0, (LPARAM)il);
}

void np_gui_toolbar_add_btn(void* wh, void* tb, const char* text, int64_t icon_idx, void* fn_ptr) {
    if (!wh || !tb) return;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    int id = w->next_id++;
    if (fn_ptr) {
        NpGuiCmdEntry* e = (NpGuiCmdEntry*)calloc(1, sizeof(NpGuiCmdEntry));
        e->id = id;
        e->kind = 1;
        e->fn = (NpGuiClickFn)fn_ptr;
        e->next = w->cmds;
        w->cmds = e;
    }
    wchar_t* wt = np_gui_u8_to_w(text ? text : "");
    TBBUTTON btn;
    memset(&btn, 0, sizeof(btn));
    btn.iBitmap = (icon_idx >= 0) ? (int)icon_idx : I_IMAGENONE;
    btn.idCommand = id;
    btn.fsState = TBSTATE_ENABLED;
    btn.fsStyle = BTNS_BUTTON | BTNS_AUTOSIZE | BTNS_SHOWTEXT;
    btn.iString = (INT_PTR)wt;
    SendMessageW((HWND)tb, TB_ADDBUTTONSW, 1, (LPARAM)&btn);
    SendMessageW((HWND)tb, TB_AUTOSIZE, 0, 0);
    free(wt);
}

void np_gui_toolbar_add_sep(void* tb) {
    if (!tb) return;
    TBBUTTON btn;
    memset(&btn, 0, sizeof(btn));
    btn.fsStyle = BTNS_SEP;
    SendMessageW((HWND)tb, TB_ADDBUTTONSW, 1, (LPARAM)&btn);
}

void* np_gui_statusbar_new(void* wh) {
    if (!wh) return NULL;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    HWND sb = CreateWindowExW(0, STATUSCLASSNAMEW, NULL,
                              WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
                              0, 0, 0, 0, w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    w->statusbar = sb;
    return (void*)sb;
}

void np_gui_statusbar_set_text(void* sb, const char* text, int64_t part) {
    if (!sb) return;
    wchar_t* wt = np_gui_u8_to_w(text ? text : "");
    SendMessageW((HWND)sb, SB_SETTEXTW, (WPARAM)part, (LPARAM)wt);
    free(wt);
}

void* np_gui_image(void* wh, void* img, int64_t x, int64_t y, int64_t width, int64_t height, int64_t is_icon) {
    NpGuiWindow* w = (NpGuiWindow*)wh;
    DWORD st = WS_CHILD | WS_VISIBLE | (is_icon ? SS_ICON : SS_BITMAP);
    HWND h = CreateWindowExW(0, L"STATIC", NULL, st,
                             (int)x, (int)y, (int)width, (int)height,
                             w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    if (img) {
        SendMessageW(h, STM_SETIMAGE, is_icon ? IMAGE_ICON : IMAGE_BITMAP, (LPARAM)img);
    }
    return (void*)h;
}

/* ---- Container Controls: GroupBox, Panel, Splitter, TabControl ---- */

void* np_gui_groupbox(void* wh, const char* title, int64_t x, int64_t y, int64_t width, int64_t height) {
    NpGuiWindow* w = (NpGuiWindow*)wh;
    wchar_t* wt = np_gui_u8_to_w(title ? title : "");
    HWND h = CreateWindowExW(0, L"BUTTON", wt, WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                             (int)x, (int)y, (int)width, (int)height,
                             w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    free(wt);
    np_gui_apply_font(w, h);
    return (void*)h;
}

static LRESULT CALLBACK np_gui_panel_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpGuiWindow* p = (NpGuiWindow*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_COMMAND:
        case WM_NOTIFY:
        case WM_HSCROLL:
            if (p && p->root && p->root->hwnd) {
                return SendMessageW(p->root->hwnd, msg, wp, lp);
            }
            return 0;
        case WM_SIZE:
            if (p && p->anchors) {
                int cw = LOWORD(lp);
                int ch = HIWORD(lp);
                for (NpGuiAnchorEntry* a = p->anchors; a; a = a->next) {
                    int dx = cw - a->init_cw;
                    int dy = ch - a->init_ch;
                    int nx = a->x, ny = a->y, nw = a->w, nh = a->h;
                    if ((a->flags & 1) && (a->flags & 4)) nw = a->w + dx;
                    else if (a->flags & 4) nx = a->x + dx;
                    if ((a->flags & 2) && (a->flags & 8)) nh = a->h + dy;
                    else if (a->flags & 8) ny = a->y + dy;
                    if (nw < 10) nw = 10;
                    if (nh < 10) nh = 10;
                    MoveWindow(a->hwnd, nx, ny, nw, nh, TRUE);
                }
            }
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void* np_gui_panel_new(void* wh, int64_t x, int64_t y, int64_t width, int64_t height, int64_t border) {
    NpGuiWindow* parent = (NpGuiWindow*)wh;
    static int reg = 0;
    const wchar_t* cls_name = L"NewPyGuiPanel";
    if (!reg) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = np_gui_panel_wndproc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = cls_name;
        wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        RegisterClassW(&wc);
        reg = 1;
    }
    NpGuiWindow* p = (NpGuiWindow*)calloc(1, sizeof(NpGuiWindow));
    p->root = parent->root ? parent->root : parent;
    p->font = parent->font;
    DWORD ex = border ? WS_EX_CLIENTEDGE : 0;
    p->hwnd = CreateWindowExW(ex, cls_name, L"", WS_CHILD | WS_VISIBLE,
                              (int)x, (int)y, (int)width, (int)height,
                              parent->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    SetWindowLongPtrW(p->hwnd, GWLP_USERDATA, (LONG_PTR)p);
    return p;
}

void* np_gui_panel_hwnd(void* ph) {
    if (!ph) return NULL;
    return (void*)((NpGuiWindow*)ph)->hwnd;
}

/* ---- Splitter ---- */
typedef struct NpGuiSplitter {
    NpGuiWindow* root;
    HWND hwnd;
    NpGuiWindow* pane1;
    NpGuiWindow* pane2;
    int vertical; /* 1=left/right, 0=top/bottom */
    int split_pos;
    int bar_size;
    int dragging;
} NpGuiSplitter;

static void np_gui_splitter_layout(NpGuiSplitter* sp) {
    if (!sp || !sp->hwnd) return;
    RECT rc;
    GetClientRect(sp->hwnd, &rc);
    int cw = rc.right - rc.left;
    int ch = rc.bottom - rc.top;
    if (sp->vertical) {
        if (sp->split_pos < 40) sp->split_pos = 40;
        if (cw > 80 && sp->split_pos > cw - 40) sp->split_pos = cw - 40;
        if (sp->pane1) MoveWindow(sp->pane1->hwnd, 0, 0, sp->split_pos, ch, TRUE);
        int rx = sp->split_pos + sp->bar_size;
        int rw = cw - rx;
        if (rw < 10) rw = 10;
        if (sp->pane2) MoveWindow(sp->pane2->hwnd, rx, 0, rw, ch, TRUE);
    } else {
        if (sp->split_pos < 40) sp->split_pos = 40;
        if (ch > 80 && sp->split_pos > ch - 40) sp->split_pos = ch - 40;
        if (sp->pane1) MoveWindow(sp->pane1->hwnd, 0, 0, cw, sp->split_pos, TRUE);
        int by = sp->split_pos + sp->bar_size;
        int bh = ch - by;
        if (bh < 10) bh = 10;
        if (sp->pane2) MoveWindow(sp->pane2->hwnd, 0, by, cw, bh, TRUE);
    }
}

static LRESULT CALLBACK np_gui_splitter_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpGuiSplitter* sp = (NpGuiSplitter*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_COMMAND:
        case WM_NOTIFY:
        case WM_HSCROLL:
            if (sp && sp->root && sp->root->hwnd) {
                return SendMessageW(sp->root->hwnd, msg, wp, lp);
            }
            return 0;
        case WM_SETCURSOR:
            if (sp && (HWND)wp == hwnd) {
                SetCursor(LoadCursorW(NULL, MAKEINTRESOURCEW(sp->vertical ? 32644 /* IDC_SIZEWE */ : 32645 /* IDC_SIZENS */)));
                return TRUE;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_LBUTTONDOWN:
            if (sp) {
                sp->dragging = 1;
                SetCapture(hwnd);
            }
            return 0;
        case WM_MOUSEMOVE:
            if (sp && sp->dragging) {
                int x = (short)LOWORD(lp);
                int y = (short)HIWORD(lp);
                sp->split_pos = sp->vertical ? x : y;
                np_gui_splitter_layout(sp);
            }
            return 0;
        case WM_LBUTTONUP:
            if (sp && sp->dragging) {
                sp->dragging = 0;
                ReleaseCapture();
            }
            return 0;
        case WM_SIZE:
            np_gui_splitter_layout(sp);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void* np_gui_splitter_new(void* wh, int64_t x, int64_t y, int64_t width, int64_t height, int64_t vertical, int64_t split_pos) {
    NpGuiWindow* parent = (NpGuiWindow*)wh;
    static int reg = 0;
    const wchar_t* cls_name = L"NewPyGuiSplitter";
    if (!reg) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = np_gui_splitter_wndproc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = cls_name;
        wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
        wc.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
        RegisterClassW(&wc);
        reg = 1;
    }
    NpGuiSplitter* sp = (NpGuiSplitter*)calloc(1, sizeof(NpGuiSplitter));
    sp->root = parent->root ? parent->root : parent;
    sp->vertical = vertical ? 1 : 0;
    sp->split_pos = (int)(split_pos > 0 ? split_pos : 220);
    sp->bar_size = 6;
    sp->hwnd = CreateWindowExW(0, cls_name, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
                               (int)x, (int)y, (int)width, (int)height,
                               parent->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    SetWindowLongPtrW(sp->hwnd, GWLP_USERDATA, (LONG_PTR)sp);

    /* Create a temporary wrapper pointing to sp->hwnd so np_gui_panel_new parents panes inside splitter */
    NpGuiWindow tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.root = sp->root;
    tmp.hwnd = sp->hwnd;
    tmp.font = parent->font;
    sp->pane1 = (NpGuiWindow*)np_gui_panel_new(&tmp, 0, 0, 100, 100, 0);
    sp->pane2 = (NpGuiWindow*)np_gui_panel_new(&tmp, 106, 0, 100, 100, 0);
    np_gui_splitter_layout(sp);
    return sp;
}

void* np_gui_splitter_pane1(void* sph) { return sph ? ((NpGuiSplitter*)sph)->pane1 : NULL; }
void* np_gui_splitter_pane2(void* sph) { return sph ? ((NpGuiSplitter*)sph)->pane2 : NULL; }
void* np_gui_splitter_hwnd(void* sph)  { return sph ? (void*)((NpGuiSplitter*)sph)->hwnd : NULL; }

/* ---- TabControl ---- */
typedef struct NpGuiTabs {
    NpGuiWindow* root;
    HWND hwnd;
    int count;
    NpGuiWindow* pages[32];
} NpGuiTabs;

static void np_gui_tabs_layout(NpGuiTabs* tb) {
    if (!tb || !tb->hwnd) return;
    RECT rc;
    GetClientRect(tb->hwnd, &rc);
    SendMessageW(tb->hwnd, TCM_ADJUSTRECT, FALSE, (LPARAM)&rc);
    int pw = rc.right - rc.left;
    int ph = rc.bottom - rc.top;
    if (pw < 10) pw = 10;
    if (ph < 10) ph = 10;
    for (int i = 0; i < tb->count; ++i) {
        if (tb->pages[i]) {
            MoveWindow(tb->pages[i]->hwnd, rc.left, rc.top, pw, ph, TRUE);
        }
    }
}

static LRESULT CALLBACK np_gui_tabs_subproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR uid, DWORD_PTR ref) {
    (void)uid;
    NpGuiTabs* tb = (NpGuiTabs*)ref;
    if (msg == WM_SIZE) {
        LRESULT r = DefSubclassProc(hwnd, msg, wp, lp);
        np_gui_tabs_layout(tb);
        return r;
    }
    if (msg == WM_COMMAND || msg == WM_HSCROLL) {
        if (tb && tb->root && tb->root->hwnd) return SendMessageW(tb->root->hwnd, msg, wp, lp);
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

static void np_gui_tabs_on_selchange(int64_t unused) { (void)unused; }

void* np_gui_tabs_new(void* wh, int64_t x, int64_t y, int64_t width, int64_t height, const char* names_pipe) {
    NpGuiWindow* parent = (NpGuiWindow*)wh;
    NpGuiTabs* tb = (NpGuiTabs*)calloc(1, sizeof(NpGuiTabs));
    tb->root = parent->root ? parent->root : parent;
    tb->hwnd = CreateWindowExW(0, WC_TABCONTROLW, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
                               (int)x, (int)y, (int)width, (int)height,
                               parent->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    np_gui_apply_font(parent, tb->hwnd);
    SetWindowSubclass(tb->hwnd, np_gui_tabs_subproc, 1, (DWORD_PTR)tb);

    NpGuiWindow tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.root = tb->root;
    tmp.hwnd = tb->hwnd;
    tmp.font = parent->font;

    if (names_pipe && names_pipe[0]) {
        char* copy = _strdup(names_pipe);
        char* tok = copy;
        while (tok && tb->count < 32) {
            char* bar = strchr(tok, '|');
            if (bar) *bar = '\0';
            wchar_t* wt = np_gui_u8_to_w(tok);
            TCITEMW tci;
            memset(&tci, 0, sizeof(tci));
            tci.mask = TCIF_TEXT;
            tci.pszText = wt;
            SendMessageW(tb->hwnd, TCM_INSERTITEMW, (WPARAM)tb->count, (LPARAM)&tci);
            free(wt);

            NpGuiWindow* page = (NpGuiWindow*)np_gui_panel_new(&tmp, 0, 0, 100, 100, 0);
            if (tb->count > 0) ShowWindow(page->hwnd, SW_HIDE);
            tb->pages[tb->count++] = page;
            tok = bar ? (bar + 1) : NULL;
        }
        free(copy);
    }

    /* Register tab-switch handler on root window (kind=5) */
    NpGuiCmdEntry* e = (NpGuiCmdEntry*)calloc(1, sizeof(NpGuiCmdEntry));
    e->kind = 5;
    e->hwnd = tb->hwnd;
    e->fn = (NpGuiClickFn)(void*)tb; /* store NpGuiTabs* pointer */
    e->next = tb->root->cmds;
    tb->root->cmds = e;
    (void)np_gui_tabs_on_selchange;

    np_gui_tabs_layout(tb);
    return tb;
}

void* np_gui_tabs_page(void* tbh, int64_t idx) {
    if (!tbh) return NULL;
    NpGuiTabs* tb = (NpGuiTabs*)tbh;
    if (idx < 0 || idx >= tb->count) return NULL;
    return tb->pages[idx];
}

void* np_gui_tabs_hwnd(void* tbh) {
    return tbh ? (void*)((NpGuiTabs*)tbh)->hwnd : NULL;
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
void* np_gui_tree_add_root(void* tv, const char* t) { (void)tv;(void)t; return NULL; }
void np_gui_tree_on_select(void* w, void* tv, void* f) { (void)w;(void)tv;(void)f; }
void np_gui_table_on_select(void* w, void* t, void* f) { (void)w;(void)t;(void)f; }
int64_t np_gui_table_selected(void* t) { (void)t; return -1; }
void* np_gui_textarea(void* w, const char* t, int64_t x, int64_t y, int64_t wi, int64_t hi) { (void)w;(void)t;(void)x;(void)y;(void)wi;(void)hi; return NULL; }
void* np_gui_select(void* w, int64_t x, int64_t y, int64_t wi, int64_t hi, const char* o) { (void)w;(void)x;(void)y;(void)wi;(void)hi;(void)o; return NULL; }
void* np_gui_slider(void* w, int64_t x, int64_t y, int64_t wi, int64_t hi, int64_t a, int64_t b, int64_t v, void* f) { (void)w;(void)x;(void)y;(void)wi;(void)hi;(void)a;(void)b;(void)v;(void)f; return NULL; }
int64_t np_gui_slider_get(void* c) { (void)c; return 0; }
void np_gui_set_enabled(void* c, int64_t e) { (void)c;(void)e; }
void np_gui_set_visible(void* c, int64_t v) { (void)c;(void)v; }
void np_gui_set_anchor(void* w, void* c, int64_t f) { (void)w;(void)c;(void)f; }
void* np_gui_menu_add_popup(void* w, const char* t) { (void)w;(void)t; return NULL; }
void np_gui_menu_add_item(void* w, void* p, const char* l, void* f) { (void)w;(void)p;(void)l;(void)f; }
void np_gui_menu_add_sep(void* p) { (void)p; }
void* np_gui_load_icon(const char* p, int64_t s) { (void)p;(void)s; return NULL; }
void* np_gui_load_bitmap(const char* p) { (void)p; return NULL; }
void* np_gui_stock_icon(const char* n) { (void)n; return NULL; }
void np_gui_window_set_icon(void* w, void* i) { (void)w;(void)i; }
void* np_gui_imagelist_new(int64_t s) { (void)s; return NULL; }
int64_t np_gui_imagelist_add_icon(void* il, void* i) { (void)il;(void)i; return -1; }
void np_gui_tree_set_imagelist(void* tv, void* il) { (void)tv;(void)il; }
void* np_gui_tree_add_node_icon(void* tv, void* p, const char* t, int64_t i) { (void)tv;(void)p;(void)t;(void)i; return NULL; }
void* np_gui_tree_add_root_icon(void* tv, const char* t, int64_t i) { (void)tv;(void)t;(void)i; return NULL; }
void np_gui_table_set_imagelist(void* t, void* il) { (void)t;(void)il; }
void* np_gui_toolbar_new(void* w) { (void)w; return NULL; }
void np_gui_toolbar_set_imagelist(void* tb, void* il) { (void)tb;(void)il; }
void np_gui_toolbar_add_btn(void* w, void* tb, const char* t, int64_t i, void* f) { (void)w;(void)tb;(void)t;(void)i;(void)f; }
void np_gui_toolbar_add_sep(void* tb) { (void)tb; }
void* np_gui_statusbar_new(void* w) { (void)w; return NULL; }
void np_gui_statusbar_set_text(void* sb, const char* t, int64_t p) { (void)sb;(void)t;(void)p; }
void* np_gui_image(void* w, void* img, int64_t x, int64_t y, int64_t wi, int64_t hi, int64_t ii) { (void)w;(void)img;(void)x;(void)y;(void)wi;(void)hi;(void)ii; return NULL; }
void* np_gui_groupbox(void* w, const char* t, int64_t x, int64_t y, int64_t wi, int64_t hi) { (void)w;(void)t;(void)x;(void)y;(void)wi;(void)hi; return NULL; }
void* np_gui_panel_new(void* w, int64_t x, int64_t y, int64_t wi, int64_t hi, int64_t b) { (void)w;(void)x;(void)y;(void)wi;(void)hi;(void)b; return NULL; }
void* np_gui_panel_hwnd(void* p) { (void)p; return NULL; }
void* np_gui_splitter_new(void* w, int64_t x, int64_t y, int64_t wi, int64_t hi, int64_t v, int64_t sp) { (void)w;(void)x;(void)y;(void)wi;(void)hi;(void)v;(void)sp; return NULL; }
void* np_gui_splitter_pane1(void* s) { (void)s; return NULL; }
void* np_gui_splitter_pane2(void* s) { (void)s; return NULL; }
void* np_gui_splitter_hwnd(void* s) { (void)s; return NULL; }
void* np_gui_tabs_new(void* w, int64_t x, int64_t y, int64_t wi, int64_t hi, const char* n) { (void)w;(void)x;(void)y;(void)wi;(void)hi;(void)n; return NULL; }
void* np_gui_tabs_page(void* t, int64_t i) { (void)t;(void)i; return NULL; }
void* np_gui_tabs_hwnd(void* t) { (void)t; return NULL; }
#endif
