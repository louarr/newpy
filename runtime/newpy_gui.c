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
#include <commdlg.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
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
typedef void (*NpGuiCmd2Fn)(int64_t, int64_t);
typedef void (*NpGuiNotifyFn)(void*);
typedef int64_t (*NpGuiWndProcFn)(void*, int64_t, int64_t, int64_t);

typedef struct NpGuiCmdEntry {
    int id;
    int code; /* notify/command code (-1 = any) */
    HWND hwnd;
    int kind; /* 1=button, 2=table_sel, 3=tree_sel, 4=slider, 5=tabs, 6=custom_cmd, 7=custom_notify */
    NpGuiClickFn fn;
    NpGuiStrFn sfn;
    NpGuiCmd2Fn c2fn;
    NpGuiNotifyFn nfn;
    struct NpGuiCmdEntry* next;
} NpGuiCmdEntry;

typedef struct NpGuiAnchorEntry {
    HWND hwnd;
    int x, y, w, h;
    int init_cw, init_ch;
    int flags; /* 1=L, 2=T, 4=R, 8=B */
    struct NpGuiAnchorEntry* next;
} NpGuiAnchorEntry;

typedef int64_t (*NpGuiCloseFn)(void);

typedef struct NpGuiWindow {
    struct NpGuiWindow* root;
    HWND hwnd;
    HFONT font;
    HMENU menubar;
    HWND toolbar;
    HWND statusbar;
    int next_id;
    int min_w;
    int min_h;
    HWND owner_hwnd;
    int is_dialog;
    int modal_active;
    int64_t modal_result;
    NpGuiCloseFn on_close_fn;
    NpGuiStrFn on_drop_fn;
    HWND comp_lb;
    NpGuiStrFn comp_cb;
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
    icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_TREEVIEW_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES | ICC_DATE_CLASSES;
    InitCommonControlsEx(&icc);
}

static LRESULT CALLBACK np_gui_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpGuiWindow* w = (NpGuiWindow*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_COMMAND:
            if (w) {
                int id = LOWORD(wp);
                int code = HIWORD(wp);
                HWND ctrl = (HWND)lp;
                for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
                    if (e->kind == 6 && e->hwnd == ctrl && (e->code == -1 || e->code == code) && e->c2fn) {
                        e->c2fn((int64_t)id, (int64_t)code);
                        return 0;
                    }
                    if (e->kind == 1 && (code == BN_CLICKED || code == 0) && e->id == id && e->fn) {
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
                for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
                    if (e->kind == 7 && e->hwnd == hdr->hwndFrom &&
                        (e->code == -1 || e->code == (int)hdr->code) && e->nfn) {
                        e->nfn((void*)lp);
                        return 0;
                    }
                }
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
        case WM_DROPFILES:
            if (w && w->on_drop_fn) {
                HDROP hdrop = (HDROP)wp;
                UINT cnt = DragQueryFileW(hdrop, 0xFFFFFFFF, NULL, 0);
                size_t cap = 512, len = 0;
                wchar_t* acc = (wchar_t*)malloc(cap * sizeof(wchar_t));
                acc[0] = 0;
                for (UINT i = 0; i < cnt; ++i) {
                    UINT flen = DragQueryFileW(hdrop, i, NULL, 0);
                    if (len + flen + 2 >= cap) {
                        cap = (len + flen + 256) * 2;
                        acc = (wchar_t*)realloc(acc, cap * sizeof(wchar_t));
                    }
                    if (i > 0) acc[len++] = L'\n';
                    DragQueryFileW(hdrop, i, acc + len, flen + 1);
                    len += flen;
                    acc[len] = 0;
                }
                DragFinish(hdrop);
                w->on_drop_fn(np_gui_w_to_u8_gc(acc));
                free(acc);
            }
            return 0;
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (w) {
                int mods = ((GetKeyState(VK_CONTROL) & 0x8000) ? 1 : 0) |
                           ((GetKeyState(VK_SHIFT) & 0x8000) ? 2 : 0) |
                           ((GetKeyState(VK_MENU) & 0x8000) ? 4 : 0);
                int vk = (int)wp;
                for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
                    if (e->kind == 9 && e->id == vk && e->code == mods && e->fn) {
                        e->fn((int64_t)vk);
                        return 0;
                    }
                }
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_TIMER:
            if (w) {
                int tid = (int)wp;
                for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
                    if (e->kind == 8 && e->id == tid && e->fn) {
                        e->fn((int64_t)tid);
                        return 0;
                    }
                }
            }
            return 0;
        case WM_GETMINMAXINFO:
            if (w && (w->min_w > 0 || w->min_h > 0)) {
                MINMAXINFO* mmi = (MINMAXINFO*)lp;
                if (w->min_w > 0) mmi->ptMinTrackSize.x = w->min_w;
                if (w->min_h > 0) mmi->ptMinTrackSize.y = w->min_h;
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_CLOSE:
            if (w && w->on_close_fn) {
                if (w->on_close_fn() == 0) {
                    return 0;
                }
            }
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            if (w && w->is_dialog) {
                w->modal_active = 0;
                if (w->owner_hwnd) {
                    EnableWindow(w->owner_hwnd, TRUE);
                    SetForegroundWindow(w->owner_hwnd);
                }
                if (w->font) {
                    DeleteObject(w->font);
                    w->font = NULL;
                }
                w->hwnd = NULL;
            } else {
                PostQuitMessage(0);
            }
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

int64_t np_gui_window_get_rect(void* wh, int64_t which) {
    if (!wh) return 0;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    RECT rc;
    if (!GetWindowRect(w->hwnd, &rc)) return 0;
    if (which == 0) return (int64_t)rc.left;
    if (which == 1) return (int64_t)rc.top;
    if (which == 2) return (int64_t)(rc.right - rc.left);
    return (int64_t)(rc.bottom - rc.top);
}

void np_gui_window_set_rect(void* wh, int64_t x, int64_t y, int64_t wi, int64_t hi) {
    if (!wh) return;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    if (wi < 200) wi = 200;
    if (hi < 150) hi = 150;
    MoveWindow(w->hwnd, (int)x, (int)y, (int)wi, (int)hi, TRUE);
}

static void np_gui_comp_accept(NpGuiWindow* w) {
    if (!w || !w->comp_lb || !IsWindow(w->comp_lb)) return;
    int sel = (int)SendMessageW(w->comp_lb, LB_GETCURSEL, 0, 0);
    char* picked = NULL;
    if (sel >= 0) {
        int tlen = (int)SendMessageW(w->comp_lb, LB_GETTEXTLEN, (WPARAM)sel, 0);
        if (tlen > 0) {
            wchar_t* wbuf = (wchar_t*)calloc((size_t)tlen + 1, sizeof(wchar_t));
            SendMessageW(w->comp_lb, LB_GETTEXT, (WPARAM)sel, (LPARAM)wbuf);
            picked = np_gui_w_to_u8_gc(wbuf);
            free(wbuf);
        }
    }
    ShowWindow(w->comp_lb, SW_HIDE);
    if (picked && w->comp_cb) {
        w->comp_cb(picked);
    }
}

void np_gui_window_run(void* wh) {
    if (!wh) return;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    ShowWindow(w->hwnd, SW_SHOW);
    UpdateWindow(w->hwnd);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (w->comp_lb && IsWindowVisible(w->comp_lb)) {
            if (msg.message == WM_KEYDOWN) {
                if (msg.wParam == VK_DOWN || msg.wParam == VK_UP) {
                    int cnt = (int)SendMessageW(w->comp_lb, LB_GETCOUNT, 0, 0);
                    int sel = (int)SendMessageW(w->comp_lb, LB_GETCURSEL, 0, 0);
                    if (cnt > 0) {
                        if (msg.wParam == VK_DOWN) sel = (sel + 1) % cnt;
                        else sel = (sel <= 0) ? (cnt - 1) : (sel - 1);
                        SendMessageW(w->comp_lb, LB_SETCURSEL, (WPARAM)sel, 0);
                    }
                    continue;
                }
                if (msg.wParam == VK_TAB || msg.wParam == VK_RETURN) {
                    np_gui_comp_accept(w);
                    continue;
                }
                if (msg.wParam == VK_ESCAPE) {
                    ShowWindow(w->comp_lb, SW_HIDE);
                    continue;
                }
            } else if (msg.message == WM_LBUTTONDBLCLK && msg.hwnd == w->comp_lb) {
                np_gui_comp_accept(w);
                continue;
            } else if (msg.message == WM_LBUTTONDOWN && msg.hwnd != w->comp_lb) {
                ShowWindow(w->comp_lb, SW_HIDE);
            }
        }
        if (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) {
            HWND root_hwnd = GetAncestor(msg.hwnd, GA_ROOT);
            if (root_hwnd == w->hwnd) {
                int mods = ((GetKeyState(VK_CONTROL) & 0x8000) ? 1 : 0) |
                           ((GetKeyState(VK_SHIFT) & 0x8000) ? 2 : 0) |
                           ((GetKeyState(VK_MENU) & 0x8000) ? 4 : 0);
                int vk = (int)msg.wParam;
                int handled = 0;
                for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
                    if (e->kind == 9 && e->id == vk && e->code == mods && e->fn) {
                        e->fn((int64_t)vk);
                        handled = 1;
                        break;
                    }
                }
                if (handled) continue;
            }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (w->font) DeleteObject(w->font);
}

void* np_gui_dialog_new(void* owner_wh, const char* title, int64_t width, int64_t height, int64_t resizable) {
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

    NpGuiWindow* owner = (NpGuiWindow*)owner_wh;
    HWND owner_hwnd = owner ? owner->hwnd : NULL;

    NpGuiWindow* w = (NpGuiWindow*)calloc(1, sizeof(NpGuiWindow));
    if (!w) np_throw("MemoryError: out of memory allocating native dialog");
    w->root = w;
    w->next_id = 1000;
    w->is_dialog = 1;
    w->owner_hwnd = owner_hwnd;
    w->font = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                          CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    DWORD style = resizable ? WS_OVERLAPPEDWINDOW : (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU);
    RECT adj = { 0, 0, (LONG)width, (LONG)height };
    AdjustWindowRectEx(&adj, style, FALSE, WS_EX_DLGMODALFRAME);
    int win_w = adj.right - adj.left;
    int win_h = adj.bottom - adj.top;
    int pos_x = CW_USEDEFAULT;
    int pos_y = CW_USEDEFAULT;
    if (owner_hwnd) {
        RECT orct;
        if (GetWindowRect(owner_hwnd, &orct)) {
            pos_x = orct.left + ((orct.right - orct.left) - win_w) / 2;
            pos_y = orct.top + ((orct.bottom - orct.top) - win_h) / 2;
        }
    }

    wchar_t* wt = np_gui_u8_to_w(title ? title : "Dialog");
    w->hwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME, cls_name, wt, style,
        pos_x, pos_y, win_w, win_h,
        owner_hwnd, NULL, GetModuleHandleW(NULL), NULL
    );
    free(wt);
    if (!w->hwnd) {
        free(w);
        np_throw("GuiError: failed to create Win32 dialog");
    }
    SetWindowLongPtrW(w->hwnd, GWLP_USERDATA, (LONG_PTR)w);
    return w;
}

void np_gui_dialog_show(void* dh) {
    if (!dh) return;
    NpGuiWindow* w = (NpGuiWindow*)dh;
    if (!w->hwnd) return;
    ShowWindow(w->hwnd, SW_SHOW);
    UpdateWindow(w->hwnd);
}

int64_t np_gui_dialog_show_modal(void* dh) {
    if (!dh) return 0;
    NpGuiWindow* w = (NpGuiWindow*)dh;
    if (!w->hwnd) return 0;
    if (w->owner_hwnd) {
        EnableWindow(w->owner_hwnd, FALSE);
    }
    w->modal_active = 1;
    w->modal_result = 0;
    ShowWindow(w->hwnd, SW_SHOW);
    UpdateWindow(w->hwnd);

    MSG msg;
    while (w->modal_active && w->hwnd && GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (w->owner_hwnd) {
        EnableWindow(w->owner_hwnd, TRUE);
        SetForegroundWindow(w->owner_hwnd);
    }
    return w->modal_result;
}

void np_gui_dialog_end_modal(void* dh, int64_t result) {
    if (!dh) return;
    NpGuiWindow* w = (NpGuiWindow*)dh;
    w->modal_result = result;
    w->modal_active = 0;
    if (w->hwnd) {
        PostMessageW(w->hwnd, WM_CLOSE, 0, 0);
    }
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
    ListView_SetExtendedListViewStyle(h, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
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
    SendMessageW(h, TVM_SETEXTENDEDSTYLE, TVS_EX_DOUBLEBUFFER, TVS_EX_DOUBLEBUFFER);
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

void np_gui_tree_clear(void* tvh) {
    if (!tvh) return;
    SendMessageW((HWND)tvh, TVM_DELETEITEM, 0, (LPARAM)TVI_ROOT);
}

char* np_dialog_open_folder(const char* title) {
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    wchar_t* wt = np_gui_u8_to_w(title ? title : "Select Folder");
    IFileOpenDialog* pfd = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void**)&pfd);
    if (SUCCEEDED(hr) && pfd) {
        DWORD opts = 0;
        pfd->lpVtbl->GetOptions(pfd, &opts);
        pfd->lpVtbl->SetOptions(pfd, opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
        pfd->lpVtbl->SetTitle(pfd, wt);
        char* result = np_gui_strdup_gc("");
        if (SUCCEEDED(pfd->lpVtbl->Show(pfd, NULL))) {
            IShellItem* psi = NULL;
            if (SUCCEEDED(pfd->lpVtbl->GetResult(pfd, &psi)) && psi) {
                PWSTR pszPath = NULL;
                if (SUCCEEDED(psi->lpVtbl->GetDisplayName(psi, SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
                    result = np_gui_w_to_u8_gc(pszPath);
                    CoTaskMemFree(pszPath);
                }
                psi->lpVtbl->Release(psi);
            }
        }
        pfd->lpVtbl->Release(pfd);
        free(wt);
        return result;
    }
    BROWSEINFOW bi;
    memset(&bi, 0, sizeof(bi));
    bi.lpszTitle = wt;
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_USENEWUI;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    free(wt);
    if (!pidl) return np_gui_strdup_gc("");
    wchar_t path_buf[MAX_PATH * 2];
    path_buf[0] = L'\0';
    BOOL ok = SHGetPathFromIDListW(pidl, path_buf);
    CoTaskMemFree(pidl);
    if (!ok) return np_gui_strdup_gc("");
    return np_gui_w_to_u8_gc(path_buf);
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

void np_gui_fill(void* wh, void* ch) {
    if (!wh || !ch) return;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    HWND ctrl = (HWND)ch;
    RECT crc;
    GetClientRect(w->hwnd, &crc);
    int cw = crc.right - crc.left;
    int chh = crc.bottom - crc.top;
    if (cw < 10) cw = 10;
    if (chh < 10) chh = 10;
    SetWindowPos(ctrl, NULL, 0, 0, cw, chh, SWP_NOZORDER | SWP_NOACTIVATE);
    NpGuiAnchorEntry* a = (NpGuiAnchorEntry*)calloc(1, sizeof(NpGuiAnchorEntry));
    a->hwnd = ctrl;
    a->x = 0;
    a->y = 0;
    a->w = cw;
    a->h = chh;
    a->init_cw = cw;
    a->init_ch = chh;
    a->flags = 15; /* L | T | R | B */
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
                    SetWindowPos(a->hwnd, NULL, nx, ny, nw, nh, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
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

/* ---- DockHost (Left / Right / Bottom / Top / Center + Tabbed Dock Groups + Resize + Float/Redock) ---- */
#define NP_MAX_DOCK_PANES 24

typedef struct NpGuiDockHost NpGuiDockHost;
typedef struct NpGuiDockZone NpGuiDockZone;

typedef struct NpGuiDockPane {
    NpGuiDockHost* host;
    int index;
    int side; /* 0=left, 1=right, 2=bottom, 3=top, 4=center */
    int size;
    int floating;
    int closed;
    char* title;
    NpGuiWindow* content;
    HWND float_win;
    int float_moving; /* distinguish move vs resize on floating tool window */
} NpGuiDockPane;

struct NpGuiDockZone {
    NpGuiDockHost* host;
    int side; /* 0=left, 1=right, 2=bottom, 3=top, 4=center */
    int size;
    int active_pane; /* index into host->panes[] or -1 */
    HWND header;
    HWND btn_float;
    HWND btn_close;
    HWND tabbar;
    RECT zone_rc;
    RECT grip_rc;
    int origin;
    int drag_pending;
    int drag_pane_idx;
    POINT drag_start;
    RECT tab_rects[NP_MAX_DOCK_PANES];
    int tab_panes[NP_MAX_DOCK_PANES];
    int tab_count;
};

struct NpGuiDockHost {
    NpGuiWindow* root;
    HWND hwnd;
    HFONT font;
    HFONT bold_font;
    NpGuiWindow* center;
    int count;
    NpGuiDockPane* panes[NP_MAX_DOCK_PANES];
    NpGuiDockZone zones[5];
    int drag_zone; /* 0..3 or -1 */
    HWND overlay;
    int hover_side; /* -1=none, 0=left, 1=right, 2=bottom, 3=top, 4=center */
    NpGuiClickFn on_tab_change;
};

static int np_gui_dock_parse_side(const char* side) {
    if (!side) return 0;
    if (strcmp(side, "right") == 0) return 1;
    if (strcmp(side, "bottom") == 0) return 2;
    if (strcmp(side, "top") == 0) return 3;
    if (strcmp(side, "center") == 0) return 4;
    return 0;
}

static int np_gui_dock_zone_collect(NpGuiDockHost* dh, int side, int* out_indices) {
    int n = 0;
    for (int i = 0; i < dh->count; ++i) {
        NpGuiDockPane* p = dh->panes[i];
        if (!p->closed && !p->floating && p->side == side) {
            if (out_indices) out_indices[n] = i;
            n++;
        }
    }
    return n;
}

static void np_gui_dock_layout(NpGuiDockHost* dh) {
    if (!dh || !dh->hwnd) return;
    RECT rc;
    GetClientRect(dh->hwnd, &rc);
    int left = rc.left, top = rc.top, right = rc.right, bottom = rc.bottom;
    const int hdr_h = 24;
    const int tab_h = 24;
    const int grip = 5;

    /* First hide closed/floating pane contents (floating panes are parented to float_win) */
    for (int i = 0; i < dh->count; ++i) {
        NpGuiDockPane* p = dh->panes[i];
        if (p->closed) ShowWindow(p->content->hwnd, SW_HIDE);
    }

    /* Layout side zones: 0=left, 1=right, 3=top, 2=bottom */
    static const int order[4] = { 0, 1, 3, 2 };
    for (int oi = 0; oi < 4; ++oi) {
        int s = order[oi];
        NpGuiDockZone* z = &dh->zones[s];
        memset(&z->grip_rc, 0, sizeof(RECT));
        memset(&z->zone_rc, 0, sizeof(RECT));
        int members[NP_MAX_DOCK_PANES];
        int cnt = np_gui_dock_zone_collect(dh, s, members);
        z->tab_count = cnt;
        for (int k = 0; k < cnt; ++k) z->tab_panes[k] = members[k];

        if (cnt == 0) {
            z->active_pane = -1;
            ShowWindow(z->header, SW_HIDE);
            ShowWindow(z->tabbar, SW_HIDE);
            continue;
        }

        /* Ensure active_pane is still one of the docked members */
        int found = 0;
        for (int k = 0; k < cnt; ++k) {
            if (members[k] == z->active_pane) { found = 1; break; }
        }
        if (!found) z->active_pane = members[0];

        int show_tabs = (cnt >= 2) ? 1 : 0;
        int zx = 0, zy = 0, zw = 0, zh = 0;

        if (s == 0) { /* left */
            int w = z->size;
            if (w < 100) w = 100;
            if (right - left > 180 && w > (right - left) - 100) w = (right - left) - 100;
            z->origin = left;
            zx = left; zy = top; zw = w; zh = bottom - top;
            z->grip_rc.left = left + w; z->grip_rc.top = top;
            z->grip_rc.right = left + w + grip; z->grip_rc.bottom = bottom;
            left += w + grip;
        } else if (s == 1) { /* right */
            int w = z->size;
            if (w < 100) w = 100;
            if (right - left > 180 && w > (right - left) - 100) w = (right - left) - 100;
            z->origin = right;
            zx = right - w; zy = top; zw = w; zh = bottom - top;
            z->grip_rc.left = zx - grip; z->grip_rc.top = top;
            z->grip_rc.right = zx; z->grip_rc.bottom = bottom;
            right -= w + grip;
        } else if (s == 3) { /* top */
            int h = z->size;
            if (h < 75) h = 75;
            if (bottom - top > 150 && h > (bottom - top) - 80) h = (bottom - top) - 80;
            z->origin = top;
            zx = left; zy = top; zw = right - left; zh = h;
            z->grip_rc.left = left; z->grip_rc.top = top + h;
            z->grip_rc.right = right; z->grip_rc.bottom = top + h + grip;
            top += h + grip;
        } else { /* bottom */
            int h = z->size;
            if (h < 75) h = 75;
            if (bottom - top > 150 && h > (bottom - top) - 80) h = (bottom - top) - 80;
            z->origin = bottom;
            zx = left; zy = bottom - h; zw = right - left; zh = h;
            z->grip_rc.left = left; z->grip_rc.top = zy - grip;
            z->grip_rc.right = right; z->grip_rc.bottom = zy;
            bottom -= h + grip;
        }

        z->zone_rc.left = zx; z->zone_rc.top = zy;
        z->zone_rc.right = zx + zw; z->zone_rc.bottom = zy + zh;

        SetWindowPos(z->header, NULL, zx, zy, zw, hdr_h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOCOPYBITS);
        SetWindowPos(z->btn_close, NULL, zw - 22, 2, 20, 20, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
        SetWindowPos(z->btn_float, NULL, zw - 44, 2, 20, 20, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
        InvalidateRect(z->header, NULL, FALSE);

        int content_h = zh - hdr_h - (show_tabs ? tab_h : 0);
        if (content_h < 20) content_h = 20;

        for (int k = 0; k < cnt; ++k) {
            NpGuiDockPane* p = dh->panes[members[k]];
            /* Always keep every tab's content panel synced to zone bounds so inactive tabs size cleanly */
            SetWindowPos(p->content->hwnd, NULL, zx, zy + hdr_h, zw, content_h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
            if (members[k] == z->active_pane) {
                int was_vis = IsWindowVisible(p->content->hwnd);
                ShowWindow(p->content->hwnd, SW_SHOW);
                if (!was_vis) {
                    RedrawWindow(p->content->hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
                }
            } else {
                ShowWindow(p->content->hwnd, SW_HIDE);
            }
        }

        if (show_tabs) {
            SetWindowPos(z->tabbar, NULL, zx, zy + hdr_h + content_h, zw, tab_h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOCOPYBITS);
            InvalidateRect(z->tabbar, NULL, FALSE);
        } else {
            ShowWindow(z->tabbar, SW_HIDE);
        }
    }

    /* Layout center zone (side == 4): tabbed document group if panes exist, else default dh->center */
    int cw = right - left;
    int ch = bottom - top;
    if (cw < 20) cw = 20;
    if (ch < 20) ch = 20;

    NpGuiDockZone* cz = &dh->zones[4];
    cz->zone_rc.left = left; cz->zone_rc.top = top;
    cz->zone_rc.right = left + cw; cz->zone_rc.bottom = top + ch;
    int cmembers[NP_MAX_DOCK_PANES];
    int ccnt = np_gui_dock_zone_collect(dh, 4, cmembers);
    cz->tab_count = ccnt;
    for (int k = 0; k < ccnt; ++k) cz->tab_panes[k] = cmembers[k];

    if (ccnt > 0) {
        int found = 0;
        for (int k = 0; k < ccnt; ++k) {
            if (cmembers[k] == cz->active_pane) { found = 1; break; }
        }
        if (!found) cz->active_pane = cmembers[0];

        if (dh->center) ShowWindow(dh->center->hwnd, SW_HIDE);
        SetWindowPos(cz->tabbar, NULL, left, top, cw, tab_h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOCOPYBITS);
        SetWindowPos(cz->btn_close, NULL, cw - 22, 2, 20, 20, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
        SetWindowPos(cz->btn_float, NULL, cw - 44, 2, 20, 20, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
        InvalidateRect(cz->tabbar, NULL, FALSE);

        int doc_h = ch - tab_h;
        if (doc_h < 20) doc_h = 20;
        for (int k = 0; k < ccnt; ++k) {
            NpGuiDockPane* p = dh->panes[cmembers[k]];
            SetWindowPos(p->content->hwnd, NULL, left, top + tab_h, cw, doc_h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
            if (cmembers[k] == cz->active_pane) {
                int was_vis = IsWindowVisible(p->content->hwnd);
                ShowWindow(p->content->hwnd, SW_SHOW);
                if (!was_vis) {
                    RedrawWindow(p->content->hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
                }
            } else {
                ShowWindow(p->content->hwnd, SW_HIDE);
            }
        }
    } else {
        cz->active_pane = -1;
        ShowWindow(cz->tabbar, SW_HIDE);
        if (dh->center) {
            SetWindowPos(dh->center->hwnd, NULL, left, top, cw, ch, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOCOPYBITS);
        }
    }
    /* Repaint thin resize grips without erasing child windows */
    InvalidateRect(dh->hwnd, NULL, FALSE);
}

static LRESULT CALLBACK np_gui_overlay_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpGuiDockHost* dh = (NpGuiDockHost*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_PAINT && dh) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        int cw = rc.right - rc.left, ch = rc.bottom - rc.top;

        HBRUSH bg = CreateSolidBrush(RGB(15, 23, 42));
        FillRect(hdc, &rc, bg);
        DeleteObject(bg);

        /* Highlight hovered dock preview zone (or existing tabbed group area) */
        if (dh->hover_side >= 0 && dh->hover_side <= 4) {
            RECT prev = rc;
            int has_existing = (dh->zones[dh->hover_side].tab_count > 0);
            if (has_existing && dh->zones[dh->hover_side].zone_rc.right > dh->zones[dh->hover_side].zone_rc.left) {
                prev = dh->zones[dh->hover_side].zone_rc;
            } else {
                int pw = (cw / 4 > 160) ? cw / 4 : 160;
                int ph = (ch / 4 > 110) ? ch / 4 : 110;
                if (dh->hover_side == 0) prev.right = prev.left + pw;
                else if (dh->hover_side == 1) prev.left = prev.right - pw;
                else if (dh->hover_side == 2) prev.top = prev.bottom - ph;
                else if (dh->hover_side == 3) prev.bottom = prev.top + ph;
                else {
                    prev.left = cw / 5; prev.right = cw - cw / 5;
                    prev.top = ch / 5;  prev.bottom = ch - ch / 5;
                }
            }
            HBRUSH hi = CreateSolidBrush(has_existing ? RGB(99, 102, 241) : RGB(56, 189, 248));
            FillRect(hdc, &prev, hi);
            DeleteObject(hi);
            FrameRect(hdc, &prev, (HBRUSH)GetStockObject(WHITE_BRUSH));
        }

        /* Draw 5 Visual Studio-style dock guide badges: L, R, B, T, C (Tab Center) */
        RECT guides[5] = {
            { 16, ch / 2 - 22, 60, ch / 2 + 22 },
            { cw - 60, ch / 2 - 22, cw - 16, ch / 2 + 22 },
            { cw / 2 - 22, ch - 60, cw / 2 + 22, ch - 16 },
            { cw / 2 - 22, 16, cw / 2 + 22, 60 },
            { cw / 2 - 24, ch / 2 - 22, cw / 2 + 24, ch / 2 + 22 }
        };
        const wchar_t* labels[5] = { L"L", L"R", L"B", L"T", L"TAB" };
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 255, 255));
        if (dh->font) SelectObject(hdc, dh->font);
        for (int i = 0; i < 5; ++i) {
            int active = (dh->hover_side == i);
            int tabbing = (dh->zones[i].tab_count > 0);
            COLORREF col = active ? (tabbing ? RGB(79, 70, 229) : RGB(2, 132, 199))
                                  : RGB(30, 64, 175);
            HBRUSH gb = CreateSolidBrush(col);
            FillRect(hdc, &guides[i], gb);
            DeleteObject(gb);
            FrameRect(hdc, &guides[i], (HBRUSH)GetStockObject(WHITE_BRUSH));
            DrawTextW(hdc, labels[i], -1, &guides[i], DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void np_gui_dock_update_overlay(NpGuiDockHost* dh, int show) {
    if (!dh) return;
    if (!show) {
        if (dh->overlay) ShowWindow(dh->overlay, SW_HIDE);
        dh->hover_side = -1;
        return;
    }
    if (!dh->overlay) {
        static int oreg = 0;
        const wchar_t* ocls = L"NewPyGuiDockOverlay";
        if (!oreg) {
            WNDCLASSW wc;
            memset(&wc, 0, sizeof(wc));
            wc.lpfnWndProc = np_gui_overlay_wndproc;
            wc.hInstance = GetModuleHandleW(NULL);
            wc.lpszClassName = ocls;
            RegisterClassW(&wc);
            oreg = 1;
        }
        dh->overlay = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
            ocls, L"", WS_POPUP, 0, 0, 100, 100,
            dh->root->hwnd, NULL, GetModuleHandleW(NULL), NULL
        );
        SetWindowLongPtrW(dh->overlay, GWLP_USERDATA, (LONG_PTR)dh);
        SetLayeredWindowAttributes(dh->overlay, 0, 150, LWA_ALPHA);
    }
    RECT wrc;
    GetWindowRect(dh->hwnd, &wrc);
    POINT pt;
    GetCursorPos(&pt);
    int new_side = -1;
    if (PtInRect(&wrc, pt)) {
        int lx = pt.x - wrc.left;
        int ly = pt.y - wrc.top;
        int cw = wrc.right - wrc.left;
        int ch = wrc.bottom - wrc.top;

        /* Check center TAB badge first */
        if (lx >= cw / 2 - 32 && lx <= cw / 2 + 32 && ly >= ch / 2 - 30 && ly <= ch / 2 + 30) {
            new_side = 4;
        } else if (lx < 85) {
            new_side = 0;
        } else if (lx > cw - 85) {
            new_side = 1;
        } else if (ly > ch - 80) {
            new_side = 2;
        } else if (ly < 80) {
            new_side = 3;
        } else {
            /* Hovering inside an existing docked side zone allows dropping straight into its tab group */
            POINT lpt = { lx, ly };
            for (int s = 0; s < 4; ++s) {
                if (dh->zones[s].tab_count > 0 && PtInRect(&dh->zones[s].zone_rc, lpt)) {
                    new_side = s;
                    break;
                }
            }
        }
    }
    SetWindowPos(dh->overlay, HWND_TOPMOST, wrc.left, wrc.top,
                 wrc.right - wrc.left, wrc.bottom - wrc.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (new_side != dh->hover_side) {
        dh->hover_side = new_side;
        InvalidateRect(dh->overlay, NULL, TRUE);
    }
}

static void np_gui_dock_redock_pane(NpGuiDockPane* p, HWND float_hwnd, int target_side) {
    if (!p || !p->host) return;
    NpGuiDockHost* dh = p->host;
    np_gui_dock_update_overlay(dh, 0);
    if (target_side >= 0 && target_side <= 4) {
        p->side = target_side;
        if (target_side < 4 && dh->zones[target_side].size <= 0) {
            dh->zones[target_side].size = (target_side <= 1) ? 220 : 150;
        }
    }
    SetParent(p->content->hwnd, dh->hwnd);
    p->floating = 0;
    p->float_moving = 0;
    p->float_win = NULL;
    p->closed = 0;
    dh->zones[p->side].active_pane = p->index;
    if (float_hwnd) DestroyWindow(float_hwnd);
    np_gui_dock_layout(dh);
    if (dh->on_tab_change) dh->on_tab_change((int64_t)p->index);
}

static LRESULT CALLBACK np_gui_float_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpGuiDockPane* p = (NpGuiDockPane*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_COMMAND:
        case WM_NOTIFY:
        case WM_HSCROLL:
            if (p && p->host && p->host->root) {
                return SendMessageW(p->host->root->hwnd, msg, wp, lp);
            }
            return 0;
        case WM_GETMINMAXINFO: {
            MINMAXINFO* mmi = (MINMAXINFO*)lp;
            mmi->ptMinTrackSize.x = 180;
            mmi->ptMinTrackSize.y = 140;
            return 0;
        }
        case WM_SYSCOMMAND:
            if ((wp & 0xFFF0) == SC_MAXIMIZE || (wp & 0xFFF0) == SC_MINIMIZE) return 0;
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_NCLBUTTONDBLCLK:
            if (wp == HTCAPTION && p && p->host) {
                np_gui_dock_redock_pane(p, hwnd, -1);
                return 0;
            }
            return 0;
        case WM_MOVING:
            if (p && p->host) {
                p->float_moving = 1;
                np_gui_dock_update_overlay(p->host, 1);
            }
            return TRUE;
        case WM_EXITSIZEMOVE:
            if (p && p->host) {
                int was_moving = p->float_moving;
                int target = p->host->hover_side;
                p->float_moving = 0;
                np_gui_dock_update_overlay(p->host, 0);
                if (was_moving && target >= 0) {
                    np_gui_dock_redock_pane(p, hwnd, target);
                    return 0;
                }
            }
            return 0;
        case WM_SIZE:
            if (p && p->content) {
                MoveWindow(p->content->hwnd, 0, 0, LOWORD(lp), HIWORD(lp), TRUE);
            }
            return 0;
        case WM_CLOSE:
            if (p && p->host) {
                np_gui_dock_redock_pane(p, hwnd, -1);
            }
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

static void np_gui_dock_float_pane(NpGuiDockPane* p) {
    if (!p || p->floating) return;
    static int reg = 0;
    const wchar_t* cls_name = L"NewPyGuiFloatWin";
    if (!reg) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = np_gui_float_wndproc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = cls_name;
        wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        RegisterClassW(&wc);
        reg = 1;
    }
    wchar_t* wt = np_gui_u8_to_w(p->title ? p->title : "Panel");
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_VISIBLE;
    RECT orig;
    GetWindowRect(p->content->hwnd, &orig);
    int fw_w = (orig.right - orig.left > 200) ? (orig.right - orig.left) : 320;
    int fw_h = (orig.bottom - orig.top > 180) ? (orig.bottom - orig.top + 32) : 320;
    HWND fw = CreateWindowExW(WS_EX_TOOLWINDOW, cls_name, wt, style,
                              orig.left + 12, orig.top + 12, fw_w, fw_h,
                              p->host->root->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    free(wt);
    SetWindowLongPtrW(fw, GWLP_USERDATA, (LONG_PTR)p);
    p->float_win = fw;
    p->floating = 1;
    p->closed = 0;
    p->float_moving = 0;
    SetParent(p->content->hwnd, fw);
    ShowWindow(p->content->hwnd, SW_SHOW);
    RECT frc;
    GetClientRect(fw, &frc);
    MoveWindow(p->content->hwnd, 0, 0, frc.right - frc.left, frc.bottom - frc.top, TRUE);
    np_gui_dock_layout(p->host);
}

static LRESULT CALLBACK np_gui_dock_hdr_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpGuiDockZone* z = (NpGuiDockZone*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    NpGuiDockPane* p = (z && z->active_pane >= 0 && z->active_pane < z->host->count)
                       ? z->host->panes[z->active_pane] : NULL;
    switch (msg) {
        case WM_COMMAND:
            if (p && HIWORD(wp) == BN_CLICKED) {
                int id = LOWORD(wp);
                if (id == 1) { np_gui_dock_float_pane(p); return 0; }
                if (id == 2) { p->closed = 1; np_gui_dock_layout(z->host); return 0; }
            }
            return 0;
        case WM_LBUTTONDOWN:
            if (z && p && !p->floating) {
                z->drag_pending = 1;
                z->drag_pane_idx = p->index;
                GetCursorPos(&z->drag_start);
                SetCapture(hwnd);
            }
            return 0;
        case WM_MOUSEMOVE:
            if (z && z->drag_pending && z->drag_pane_idx >= 0 && z->drag_pane_idx < z->host->count) {
                POINT pt;
                GetCursorPos(&pt);
                int dx = pt.x - z->drag_start.x;
                int dy = pt.y - z->drag_start.y;
                if (dx * dx + dy * dy >= 36) {
                    NpGuiDockPane* tp = z->host->panes[z->drag_pane_idx];
                    z->drag_pending = 0;
                    z->drag_pane_idx = -1;
                    ReleaseCapture();
                    np_gui_dock_float_pane(tp);
                    if (tp->float_win) {
                        SetWindowPos(tp->float_win, NULL, pt.x - 100, pt.y - 12, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
                        SendMessageW(tp->float_win, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(pt.x, pt.y));
                    }
                }
            }
            return 0;
        case WM_LBUTTONUP:
            if (z && z->drag_pending) {
                z->drag_pending = 0;
                z->drag_pane_idx = -1;
                ReleaseCapture();
            }
            return 0;
        case WM_LBUTTONDBLCLK:
            if (z && p) {
                z->drag_pending = 0;
                np_gui_dock_float_pane(p);
            }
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
                HBRUSH br = CreateSolidBrush(RGB(224, 232, 242));
                FillRect(hdc, &rc, br);
                DeleteObject(br);
                SetBkMode(hdc, TRANSPARENT);
                SetTextColor(hdc, RGB(30, 41, 59));
                HFONT old_f = (z && z->host && z->host->font) ? (HFONT)SelectObject(hdc, z->host->font) : NULL;
                wchar_t* wt = np_gui_u8_to_w(p && p->title ? p->title : "");
                RECT trc = rc; trc.left += 8; trc.right -= 48;
                DrawTextW(hdc, wt, -1, &trc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                free(wt);
                if (old_f) SelectObject(hdc, old_f);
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

static int np_gui_dock_hit_tab(NpGuiDockZone* z, int x, int y) {
    POINT pt = { x, y };
    for (int i = 0; i < z->tab_count; ++i) {
        if (PtInRect(&z->tab_rects[i], pt)) return i;
    }
    return -1;
}

static LRESULT CALLBACK np_gui_dock_tabbar_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpGuiDockZone* z = (NpGuiDockZone*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_COMMAND:
            if (z && z->side == 4 && HIWORD(wp) == BN_CLICKED &&
                z->active_pane >= 0 && z->active_pane < z->host->count) {
                NpGuiDockPane* ap = z->host->panes[z->active_pane];
                int id = LOWORD(wp);
                if (id == 1) { np_gui_dock_float_pane(ap); return 0; }
                if (id == 2) { ap->closed = 1; np_gui_dock_layout(z->host); return 0; }
            }
            return 0;
        case WM_LBUTTONDOWN:
            if (z) {
                int hit = np_gui_dock_hit_tab(z, (short)LOWORD(lp), (short)HIWORD(lp));
                if (hit >= 0) {
                    int pi = z->tab_panes[hit];
                    if (z->active_pane != pi) {
                        z->active_pane = pi;
                        np_gui_dock_layout(z->host);
                        if (z->host->on_tab_change) z->host->on_tab_change((int64_t)pi);
                    }
                    z->drag_pending = 1;
                    z->drag_pane_idx = pi;
                    GetCursorPos(&z->drag_start);
                    SetCapture(hwnd);
                }
            }
            return 0;
        case WM_MBUTTONDOWN:
            if (z) {
                int hit = np_gui_dock_hit_tab(z, (short)LOWORD(lp), (short)HIWORD(lp));
                if (hit >= 0) {
                    int pi = z->tab_panes[hit];
                    z->host->panes[pi]->closed = 1;
                    np_gui_dock_layout(z->host);
                }
            }
            return 0;
        case WM_MOUSEMOVE:
            if (z && z->drag_pending && z->drag_pane_idx >= 0 && z->drag_pane_idx < z->host->count) {
                POINT pt;
                GetCursorPos(&pt);
                int dx = pt.x - z->drag_start.x;
                int dy = pt.y - z->drag_start.y;
                if (dx * dx + dy * dy >= 36) { /* 6px tear-off single tab into floating tool window */
                    NpGuiDockPane* tp = z->host->panes[z->drag_pane_idx];
                    z->drag_pending = 0;
                    z->drag_pane_idx = -1;
                    ReleaseCapture();
                    np_gui_dock_float_pane(tp);
                    if (tp->float_win) {
                        SetWindowPos(tp->float_win, NULL, pt.x - 100, pt.y - 12, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
                        SendMessageW(tp->float_win, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(pt.x, pt.y));
                    }
                }
            }
            return 0;
        case WM_LBUTTONUP:
            if (z && z->drag_pending) {
                z->drag_pending = 0;
                z->drag_pane_idx = -1;
                ReleaseCapture();
            }
            return 0;
        case WM_LBUTTONDBLCLK:
            if (z) {
                int hit = np_gui_dock_hit_tab(z, (short)LOWORD(lp), (short)HIWORD(lp));
                if (hit >= 0) {
                    z->drag_pending = 0;
                    np_gui_dock_float_pane(z->host->panes[z->tab_panes[hit]]);
                }
            }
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
                int is_top = (z && z->side == 4);

                HBRUSH bg = CreateSolidBrush(RGB(232, 236, 242));
                FillRect(hdc, &rc, bg);
                DeleteObject(bg);

                /* Subtle separator line along the edge touching content */
                HPEN sep = CreatePen(PS_SOLID, 1, RGB(196, 204, 216));
                HPEN old_pen = (HPEN)SelectObject(hdc, sep);
                int ly = is_top ? (rc.bottom - 1) : 0;
                MoveToEx(hdc, 0, ly, NULL);
                LineTo(hdc, rc.right, ly);
                SelectObject(hdc, old_pen);
                DeleteObject(sep);

                if (z && z->host) {
                    int max_x = is_top ? (rc.right - 48) : (rc.right - 2);
                    int avail = max_x - 2;
                    int x = 2;
                    int avg_w = (z->tab_count > 0) ? (avail / z->tab_count) : 100;
                    if (avg_w < 54) avg_w = 54;
                    if (avg_w > 135) avg_w = 135;

                    SetBkMode(hdc, TRANSPARENT);
                    for (int i = 0; i < z->tab_count; ++i) {
                        int pi = z->tab_panes[i];
                        NpGuiDockPane* p = z->host->panes[pi];
                        int active = (pi == z->active_pane);

                        wchar_t* wt = np_gui_u8_to_w(p && p->title ? p->title : "Tab");
                        SelectObject(hdc, active && z->host->bold_font ? z->host->bold_font : z->host->font);
                        SIZE sz = { 0, 0 };
                        GetTextExtentPoint32W(hdc, wt, (int)wcslen(wt), &sz);
                        int tw = sz.cx + 20;
                        if (tw < 56) tw = 56;
                        if (tw > avg_w) tw = avg_w;
                        if (x + tw > max_x) tw = max_x - x;
                        if (tw < 20) { free(wt); z->tab_rects[i] = (RECT){0,0,0,0}; continue; }

                        RECT trc = { x, is_top ? 2 : 0, x + tw, is_top ? rc.bottom : (rc.bottom - 2) };
                        z->tab_rects[i] = trc;

                        HBRUSH tb = CreateSolidBrush(active ? RGB(255, 255, 255) : RGB(218, 224, 232));
                        FillRect(hdc, &trc, tb);
                        DeleteObject(tb);

                        /* Accent bar on active tab */
                        if (active) {
                            RECT acc = is_top
                                ? (RECT){ trc.left, trc.top, trc.right, trc.top + 2 }
                                : (RECT){ trc.left, trc.bottom - 2, trc.right, trc.bottom };
                            HBRUSH ab = CreateSolidBrush(RGB(2, 132, 199));
                            FillRect(hdc, &acc, ab);
                            DeleteObject(ab);
                        }

                        /* Tab border */
                        HPEN bpen = CreatePen(PS_SOLID, 1, active ? RGB(170, 182, 198) : RGB(200, 208, 218));
                        HPEN op = (HPEN)SelectObject(hdc, bpen);
                        MoveToEx(hdc, trc.left, trc.top, NULL);
                        LineTo(hdc, trc.left, trc.bottom - 1);
                        MoveToEx(hdc, trc.right - 1, trc.top, NULL);
                        LineTo(hdc, trc.right - 1, trc.bottom - 1);
                        SelectObject(hdc, op);
                        DeleteObject(bpen);

                        SetTextColor(hdc, active ? RGB(15, 23, 42) : RGB(71, 85, 105));
                        RECT text_rc = trc; text_rc.left += 6; text_rc.right -= 6;
                        DrawTextW(hdc, wt, -1, &text_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                        free(wt);
                        x += tw + 2;
                    }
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

static int np_gui_dock_hit_grip(NpGuiDockHost* dh, int x, int y) {
    POINT pt = { x, y };
    for (int s = 0; s < 4; ++s) {
        if (dh->zones[s].tab_count > 0 && PtInRect(&dh->zones[s].grip_rc, pt)) {
            return s;
        }
    }
    return -1;
}

static LRESULT CALLBACK np_gui_dockhost_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpGuiDockHost* dh = (NpGuiDockHost*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_COMMAND:
        case WM_NOTIFY:
        case WM_HSCROLL:
            if (dh && dh->root) return SendMessageW(dh->root->hwnd, msg, wp, lp);
            return 0;
        case WM_SETCURSOR:
            if (dh && (HWND)wp == hwnd) {
                POINT pt;
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);
                int hit = np_gui_dock_hit_grip(dh, pt.x, pt.y);
                if (hit >= 0) {
                    int horiz = (hit == 2 || hit == 3);
                    SetCursor(LoadCursorW(NULL, MAKEINTRESOURCEW(horiz ? 32645 : 32644)));
                    return TRUE;
                }
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_LBUTTONDOWN:
            if (dh) {
                int hit = np_gui_dock_hit_grip(dh, (short)LOWORD(lp), (short)HIWORD(lp));
                if (hit >= 0) {
                    dh->drag_zone = hit;
                    SetCapture(hwnd);
                }
            }
            return 0;
        case WM_MOUSEMOVE:
            if (dh && dh->drag_zone >= 0 && dh->drag_zone < 4) {
                NpGuiDockZone* z = &dh->zones[dh->drag_zone];
                int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
                if (z->side == 0) z->size = x - z->origin;
                else if (z->side == 1) z->size = z->origin - x;
                else if (z->side == 3) z->size = y - z->origin;
                else z->size = z->origin - y;
                np_gui_dock_layout(dh);
                /* Flush dirty paints synchronously (without RDW_ERASE) to prevent motion-blur smearing */
                RedrawWindow(hwnd, NULL, NULL, RDW_UPDATENOW | RDW_ALLCHILDREN);
            }
            return 0;
        case WM_LBUTTONUP:
            if (dh && dh->drag_zone >= 0) {
                dh->drag_zone = -1;
                ReleaseCapture();
            }
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            /* Because dh->hwnd has WS_CLIPCHILDREN, FillRect paints only the thin resize grips */
            FillRect(hdc, &ps.rcPaint, (HBRUSH)(COLOR_3DFACE + 1));
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_SIZE:
            np_gui_dock_layout(dh);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void* np_gui_dock_new(void* wh, int64_t x, int64_t y, int64_t width, int64_t height) {
    NpGuiWindow* parent = (NpGuiWindow*)wh;
    static int reg = 0;
    const wchar_t* cls_name = L"NewPyGuiDockHost";
    const wchar_t* hcls     = L"NewPyGuiDockHeader";
    const wchar_t* tcls     = L"NewPyGuiDockTabBar";
    if (!reg) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = np_gui_dockhost_wndproc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = cls_name;
        wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
        wc.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
        RegisterClassW(&wc);

        memset(&wc, 0, sizeof(wc));
        wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = np_gui_dock_hdr_wndproc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = hcls;
        wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
        RegisterClassW(&wc);

        memset(&wc, 0, sizeof(wc));
        wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = np_gui_dock_tabbar_wndproc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = tcls;
        wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
        RegisterClassW(&wc);
        reg = 1;
    }
    NpGuiDockHost* dh = (NpGuiDockHost*)calloc(1, sizeof(NpGuiDockHost));
    dh->root = parent->root ? parent->root : parent;
    dh->font = parent->font;
    LOGFONTW lf;
    if (dh->font && GetObjectW(dh->font, sizeof(lf), &lf)) {
        lf.lfWeight = FW_SEMIBOLD;
        dh->bold_font = CreateFontIndirectW(&lf);
    }
    dh->drag_zone = -1;
    dh->hover_side = -1;
    dh->hwnd = CreateWindowExW(0, cls_name, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
                               (int)x, (int)y, (int)width, (int)height,
                               parent->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    SetWindowLongPtrW(dh->hwnd, GWLP_USERDATA, (LONG_PTR)dh);

    /* Initialize the 5 dock zones (0=L, 1=R, 2=B, 3=T, 4=Center) */
    for (int s = 0; s < 5; ++s) {
        NpGuiDockZone* z = &dh->zones[s];
        z->host = dh;
        z->side = s;
        z->size = (s <= 1) ? 220 : 150;
        z->active_pane = -1;
        z->drag_pane_idx = -1;

        if (s < 4) {
            z->header = CreateWindowExW(0, hcls, L"", WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                                        0, 0, 100, 24, dh->hwnd, NULL, GetModuleHandleW(NULL), NULL);
            SetWindowLongPtrW(z->header, GWLP_USERDATA, (LONG_PTR)z);
            z->btn_float = CreateWindowExW(0, L"BUTTON", L"^", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                           56, 2, 20, 20, z->header, (HMENU)1, GetModuleHandleW(NULL), NULL);
            z->btn_close = CreateWindowExW(0, L"BUTTON", L"x", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                           78, 2, 20, 20, z->header, (HMENU)2, GetModuleHandleW(NULL), NULL);
            SendMessageW(z->btn_float, WM_SETFONT, (WPARAM)dh->font, TRUE);
            SendMessageW(z->btn_close, WM_SETFONT, (WPARAM)dh->font, TRUE);
        }

        z->tabbar = CreateWindowExW(0, tcls, L"", WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                                    0, 0, 100, 24, dh->hwnd, NULL, GetModuleHandleW(NULL), NULL);
        SetWindowLongPtrW(z->tabbar, GWLP_USERDATA, (LONG_PTR)z);
        if (s == 4) {
            z->btn_float = CreateWindowExW(0, L"BUTTON", L"^", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                           56, 2, 20, 20, z->tabbar, (HMENU)1, GetModuleHandleW(NULL), NULL);
            z->btn_close = CreateWindowExW(0, L"BUTTON", L"x", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                           78, 2, 20, 20, z->tabbar, (HMENU)2, GetModuleHandleW(NULL), NULL);
            SendMessageW(z->btn_float, WM_SETFONT, (WPARAM)dh->font, TRUE);
            SendMessageW(z->btn_close, WM_SETFONT, (WPARAM)dh->font, TRUE);
        }
    }

    NpGuiWindow tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.root = dh->root;
    tmp.hwnd = dh->hwnd;
    tmp.font = dh->font;
    dh->center = (NpGuiWindow*)np_gui_panel_new(&tmp, 0, 0, (int)width, (int)height, 1);
    SetWindowLongPtrW(dh->center->hwnd, GWL_STYLE,
                      GetWindowLongPtrW(dh->center->hwnd, GWL_STYLE) | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
    np_gui_dock_layout(dh);
    return dh;
}

void* np_gui_dock_add_pane(void* dhh, const char* title, const char* side, int64_t size) {
    if (!dhh) return NULL;
    NpGuiDockHost* dh = (NpGuiDockHost*)dhh;
    if (dh->count >= NP_MAX_DOCK_PANES) np_throw("GuiError: maximum 24 dock panes per DockHost");

    int s = np_gui_dock_parse_side(side);
    NpGuiDockPane* p = (NpGuiDockPane*)calloc(1, sizeof(NpGuiDockPane));
    p->host = dh;
    p->index = dh->count;
    p->title = _strdup(title ? title : "Pane");
    p->side = s;
    p->size = (int)(size > 0 ? size : ((s <= 1) ? 220 : 150));

    /* Set zone size when first pane is added to that side */
    int existing = np_gui_dock_zone_collect(dh, s, NULL);
    if (existing == 0 && s < 4 && size > 0) {
        dh->zones[s].size = (int)size;
    }

    NpGuiWindow tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.root = dh->root;
    tmp.hwnd = dh->hwnd;
    tmp.font = dh->font;
    p->content = (NpGuiWindow*)np_gui_panel_new(&tmp, 0, 24, 100, 100, 1);
    SetWindowLongPtrW(p->content->hwnd, GWL_STYLE,
                      GetWindowLongPtrW(p->content->hwnd, GWL_STYLE) | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);

    dh->panes[dh->count++] = p;
    /* Keep first pane active if zone already had panes, else activate new pane */
    if (dh->zones[s].active_pane < 0) dh->zones[s].active_pane = p->index;
    np_gui_dock_layout(dh);
    return p->content;
}

void* np_gui_dock_add_tab_pane(void* dhh, int64_t target_idx, const char* title) {
    if (!dhh) return NULL;
    NpGuiDockHost* dh = (NpGuiDockHost*)dhh;
    const char* side = "left";
    int64_t sz = 220;
    if (target_idx >= 0 && target_idx < dh->count) {
        int s = dh->panes[target_idx]->side;
        side = (s == 1) ? "right" : (s == 2) ? "bottom" : (s == 3) ? "top" : (s == 4) ? "center" : "left";
        sz = dh->panes[target_idx]->size;
    }
    return np_gui_dock_add_pane(dhh, title, side, sz);
}

void np_gui_dock_tabify(void* dhh, int64_t pane_idx, int64_t target_idx) {
    if (!dhh) return;
    NpGuiDockHost* dh = (NpGuiDockHost*)dhh;
    if (pane_idx < 0 || pane_idx >= dh->count || target_idx < 0 || target_idx >= dh->count) return;
    if (pane_idx == target_idx) return;
    NpGuiDockPane* p = dh->panes[pane_idx];
    int target_side = dh->panes[target_idx]->side;
    if (p->floating && p->float_win) {
        np_gui_dock_redock_pane(p, p->float_win, target_side);
    } else {
        p->side = target_side;
        p->closed = 0;
        dh->zones[target_side].active_pane = p->index;
        np_gui_dock_layout(dh);
    }
}

void np_gui_dock_select_pane(void* dhh, int64_t idx) {
    if (!dhh) return;
    NpGuiDockHost* dh = (NpGuiDockHost*)dhh;
    if (idx < 0 || idx >= dh->count) return;
    NpGuiDockPane* p = dh->panes[idx];
    p->closed = 0;
    if (p->floating && p->float_win) {
        ShowWindow(p->float_win, SW_SHOW);
        SetForegroundWindow(p->float_win);
    } else {
        dh->zones[p->side].active_pane = p->index;
        np_gui_dock_layout(dh);
        if (dh->on_tab_change) dh->on_tab_change(idx);
    }
}

void np_gui_dock_show_pane(void* dhh, int64_t idx) {
    np_gui_dock_select_pane(dhh, idx);
}

void np_gui_dock_close_pane(void* dhh, int64_t idx) {
    if (!dhh) return;
    NpGuiDockHost* dh = (NpGuiDockHost*)dhh;
    if (idx < 0 || idx >= dh->count) return;
    NpGuiDockPane* p = dh->panes[idx];
    if (p->floating && p->float_win) {
        SetParent(p->content->hwnd, dh->hwnd);
        DestroyWindow(p->float_win);
        p->float_win = NULL;
        p->floating = 0;
    }
    p->closed = 1;
    np_gui_dock_layout(dh);
}

void np_gui_dock_float_pane_idx(void* dhh, int64_t idx) {
    if (!dhh) return;
    NpGuiDockHost* dh = (NpGuiDockHost*)dhh;
    if (idx < 0 || idx >= dh->count) return;
    np_gui_dock_float_pane(dh->panes[idx]);
}

void np_gui_dock_dock_pane(void* dhh, int64_t idx, const char* side) {
    if (!dhh) return;
    NpGuiDockHost* dh = (NpGuiDockHost*)dhh;
    if (idx < 0 || idx >= dh->count) return;
    int s = np_gui_dock_parse_side(side);
    NpGuiDockPane* p = dh->panes[idx];
    if (p->floating && p->float_win) {
        np_gui_dock_redock_pane(p, p->float_win, s);
    } else {
        p->side = s;
        p->closed = 0;
        dh->zones[s].active_pane = p->index;
        np_gui_dock_layout(dh);
    }
}

int64_t np_gui_dock_pane_count(void* dhh) {
    return dhh ? (int64_t)((NpGuiDockHost*)dhh)->count : 0;
}

void np_gui_dock_set_pane_title(void* dhh, int64_t idx, const char* title) {
    if (!dhh) return;
    NpGuiDockHost* dh = (NpGuiDockHost*)dhh;
    if (idx < 0 || idx >= dh->count || !dh->panes[idx]) return;
    free(dh->panes[idx]->title);
    dh->panes[idx]->title = _strdup(title ? title : "");
    InvalidateRect(dh->hwnd, NULL, FALSE);
}

int64_t np_gui_dock_get_zone_size(void* dhh, const char* side) {
    if (!dhh) return 0;
    NpGuiDockHost* dh = (NpGuiDockHost*)dhh;
    int s = np_gui_dock_parse_side(side);
    for (int i = 0; i < dh->count; ++i) {
        if (dh->panes[i] && dh->panes[i]->side == s && !dh->panes[i]->closed && !dh->panes[i]->floating) {
            return (int64_t)dh->panes[i]->size;
        }
    }
    return 0;
}

int64_t np_gui_dock_active_pane(void* dhh, const char* side) {
    if (!dhh) return -1;
    NpGuiDockHost* dh = (NpGuiDockHost*)dhh;
    int s = np_gui_dock_parse_side(side);
    return (int64_t)dh->zones[s].active_pane;
}

void np_gui_dock_on_tab_change(void* dhh, void* cb) {
    if (!dhh) return;
    ((NpGuiDockHost*)dhh)->on_tab_change = (NpGuiClickFn)cb;
}

void* np_gui_dock_center(void* dhh) { return dhh ? ((NpGuiDockHost*)dhh)->center : NULL; }
void* np_gui_dock_hwnd(void* dhh)   { return dhh ? (void*)((NpGuiDockHost*)dhh)->hwnd : NULL; }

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
                            pg->on_change(msg_str);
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
        char* copy = _strdup(opts_pipe);
        char* tok = copy;
        int idx = 0;
        while (tok) {
            char* bar = strchr(tok, '|');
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

/* ---- Custom Registered Controls, Messaging & Win32 Subclassing ---- */
typedef struct NpRegClassEntry {
    wchar_t name[96];
    NpGuiWndProcFn fn;
} NpRegClassEntry;

static NpRegClassEntry g_reg_classes[64];
static int g_reg_class_count = 0;

static LRESULT CALLBACK np_gui_custom_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpGuiWndProcFn fn = (NpGuiWndProcFn)GetPropW(hwnd, L"NpCustomProc");
    if (!fn) {
        wchar_t cls[96];
        cls[0] = L'\0';
        GetClassNameW(hwnd, cls, 95);
        for (int i = 0; i < g_reg_class_count; ++i) {
            if (_wcsicmp(g_reg_classes[i].name, cls) == 0) {
                fn = g_reg_classes[i].fn;
                SetPropW(hwnd, L"NpCustomProc", (HANDLE)(void*)fn);
                break;
            }
        }
    }
    if (fn) {
        return (LRESULT)fn((void*)hwnd, (int64_t)msg, (int64_t)wp, (int64_t)lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int64_t np_gui_register_class(const char* class_name, void* wndproc_fn, int64_t bg_rgb) {
    if (!class_name || !class_name[0] || !wndproc_fn) return 0;
    if (g_reg_class_count >= 64) return 0;
    wchar_t* wc_name = np_gui_u8_to_w(class_name);
    for (int i = 0; i < g_reg_class_count; ++i) {
        if (_wcsicmp(g_reg_classes[i].name, wc_name) == 0) {
            g_reg_classes[i].fn = (NpGuiWndProcFn)wndproc_fn;
            free(wc_name);
            return 1;
        }
    }
    wcsncpy_s(g_reg_classes[g_reg_class_count].name, 96, wc_name, _TRUNCATE);
    g_reg_classes[g_reg_class_count].fn = (NpGuiWndProcFn)wndproc_fn;
    g_reg_class_count++;

    WNDCLASSW wc;
    memset(&wc, 0, sizeof(wc));
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = np_gui_custom_wndproc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = wc_name;
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    if (bg_rgb >= 0) {
        int r = (int)((bg_rgb >> 16) & 0xFF);
        int g = (int)((bg_rgb >> 8) & 0xFF);
        int b = (int)(bg_rgb & 0xFF);
        wc.hbrBackground = CreateSolidBrush(RGB(r, g, b));
    } else {
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    }
    ATOM a = RegisterClassW(&wc);
    free(wc_name);
    return a ? 1 : 0;
}

int64_t np_gui_def_window_proc(void* hwnd, int64_t msg, int64_t wp, int64_t lp) {
    return (int64_t)DefWindowProcW((HWND)hwnd, (UINT)msg, (WPARAM)wp, (LPARAM)lp);
}

void* np_gui_create_control(void* wh, const char* class_name, const char* text,
                            int64_t style, int64_t ex_style,
                            int64_t x, int64_t y, int64_t width, int64_t height, int64_t ctrl_id) {
    if (!wh || !class_name) return NULL;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    NpGuiWindow* r = w->root ? w->root : w;
    int id = (ctrl_id > 0) ? (int)ctrl_id : r->next_id++;
    wchar_t* wc = np_gui_u8_to_w(class_name);
    wchar_t* wt = np_gui_u8_to_w(text ? text : "");
    DWORD st = (DWORD)style | WS_CHILD | WS_VISIBLE;
    HWND h = CreateWindowExW((DWORD)ex_style, wc, wt, st,
                             (int)x, (int)y, (int)width, (int)height,
                             w->hwnd, (HMENU)(intptr_t)id, GetModuleHandleW(NULL), NULL);
    free(wc);
    free(wt);
    np_gui_apply_font(w, h);
    return (void*)h;
}

int64_t np_gui_send_message(void* hwnd, int64_t msg, int64_t wp, int64_t lp) {
    if (!hwnd) return 0;
    return (int64_t)SendMessageW((HWND)hwnd, (UINT)msg, (WPARAM)wp, (LPARAM)lp);
}

int64_t np_gui_send_message_ptr(void* hwnd, int64_t msg, int64_t wp, void* lp_ptr) {
    if (!hwnd) return 0;
    return (int64_t)SendMessageW((HWND)hwnd, (UINT)msg, (WPARAM)wp, (LPARAM)lp_ptr);
}

void np_gui_post_message(void* hwnd, int64_t msg, int64_t wp, int64_t lp) {
    if (!hwnd) return;
    PostMessageW((HWND)hwnd, (UINT)msg, (WPARAM)wp, (LPARAM)lp);
}

void np_gui_on_command(void* wh, void* ctrl_hwnd, int64_t code, void* fn_ptr) {
    if (!wh || !ctrl_hwnd || !fn_ptr) return;
    NpGuiWindow* r = ((NpGuiWindow*)wh)->root ? ((NpGuiWindow*)wh)->root : (NpGuiWindow*)wh;
    NpGuiCmdEntry* e = (NpGuiCmdEntry*)calloc(1, sizeof(NpGuiCmdEntry));
    e->kind = 6;
    e->hwnd = (HWND)ctrl_hwnd;
    e->code = (int)code;
    e->c2fn = (NpGuiCmd2Fn)fn_ptr;
    e->next = r->cmds;
    r->cmds = e;
}

void np_gui_on_notify(void* wh, void* ctrl_hwnd, int64_t code, void* fn_ptr) {
    if (!wh || !ctrl_hwnd || !fn_ptr) return;
    NpGuiWindow* r = ((NpGuiWindow*)wh)->root ? ((NpGuiWindow*)wh)->root : (NpGuiWindow*)wh;
    NpGuiCmdEntry* e = (NpGuiCmdEntry*)calloc(1, sizeof(NpGuiCmdEntry));
    e->kind = 7;
    e->hwnd = (HWND)ctrl_hwnd;
    e->code = (int)code;
    e->nfn = (NpGuiNotifyFn)fn_ptr;
    e->next = r->cmds;
    r->cmds = e;
}

int64_t np_gui_notify_parent(void* ctrl_hwnd, int64_t code) {
    if (!ctrl_hwnd) return 0;
    HWND h = (HWND)ctrl_hwnd;
    HWND parent = GetParent(h);
    if (!parent) return 0;
    NMHDR nm;
    nm.hwndFrom = h;
    nm.idFrom = (UINT_PTR)GetDlgCtrlID(h);
    nm.code = (UINT)code;
    return (int64_t)SendMessageW(parent, WM_NOTIFY, (WPARAM)nm.idFrom, (LPARAM)&nm);
}

int64_t np_gui_command_parent(void* ctrl_hwnd, int64_t code) {
    if (!ctrl_hwnd) return 0;
    HWND h = (HWND)ctrl_hwnd;
    HWND parent = GetParent(h);
    if (!parent) return 0;
    int id = GetDlgCtrlID(h);
    return (int64_t)SendMessageW(parent, WM_COMMAND, MAKEWPARAM((WORD)id, (WORD)code), (LPARAM)h);
}

static LRESULT CALLBACK np_gui_subclass_trampoline(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR uid, DWORD_PTR ref) {
    (void)uid;
    NpGuiWndProcFn fn = (NpGuiWndProcFn)(void*)ref;
    if (fn) {
        return (LRESULT)fn((void*)hwnd, (int64_t)msg, (int64_t)wp, (int64_t)lp);
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

int64_t np_gui_subclass(void* hwnd, void* proc_fn, int64_t subclass_id) {
    if (!hwnd || !proc_fn) return 0;
    return SetWindowSubclass((HWND)hwnd, np_gui_subclass_trampoline, (UINT_PTR)subclass_id, (DWORD_PTR)proc_fn) ? 1 : 0;
}

int64_t np_gui_def_subclass_proc(void* hwnd, int64_t msg, int64_t wp, int64_t lp) {
    return (int64_t)DefSubclassProc((HWND)hwnd, (UINT)msg, (WPARAM)wp, (LPARAM)lp);
}

void np_gui_remove_subclass(void* hwnd, int64_t subclass_id) {
    if (!hwnd) return;
    RemoveWindowSubclass((HWND)hwnd, np_gui_subclass_trampoline, (UINT_PTR)subclass_id);
}

void np_gui_set_bounds(void* hwnd, int64_t x, int64_t y, int64_t w, int64_t h) {
    if (!hwnd) return;
    MoveWindow((HWND)hwnd, (int)x, (int)y, (int)w, (int)h, TRUE);
}

void np_gui_invalidate(void* hwnd) {
    if (!hwnd) return;
    InvalidateRect((HWND)hwnd, NULL, TRUE);
}

void np_gui_focus(void* hwnd) {
    if (!hwnd) return;
    SetFocus((HWND)hwnd);
}

void np_gui_set_timer(void* hwnd, int64_t timer_id, int64_t ms) {
    if (!hwnd) return;
    SetTimer((HWND)hwnd, (UINT_PTR)timer_id, (UINT)ms, NULL);
}

void np_gui_kill_timer(void* hwnd, int64_t timer_id) {
    if (!hwnd) return;
    KillTimer((HWND)hwnd, (UINT_PTR)timer_id);
}

int64_t np_gui_get_control_id(void* hwnd) {
    if (!hwnd) return 0;
    return (int64_t)GetDlgCtrlID((HWND)hwnd);
}

/* ---- Phase 1: Clipboard, Window Timers, and Window Chrome ---- */
void np_gui_clipboard_set(const char* text) {
    if (!text) text = "";
    wchar_t* w = np_gui_u8_to_w(text);
    size_t bytes = (wcslen(w) + 1) * sizeof(wchar_t);
    if (OpenClipboard(NULL)) {
        EmptyClipboard();
        HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (hg) {
            void* dst = GlobalLock(hg);
            if (dst) { memcpy(dst, w, bytes); GlobalUnlock(hg); }
            SetClipboardData(CF_UNICODETEXT, hg);
        }
        CloseClipboard();
    }
    free(w);
}

char* np_gui_clipboard_get(void) {
    char* res = np_gui_strdup_gc("");
    if (OpenClipboard(NULL)) {
        HANDLE h = GetClipboardData(CF_UNICODETEXT);
        if (h) {
            const wchar_t* w = (const wchar_t*)GlobalLock(h);
            if (w) {
                res = np_gui_w_to_u8_gc(w);
                GlobalUnlock(h);
            }
        }
        CloseClipboard();
    }
    return res;
}

int64_t np_gui_window_set_timer(void* wh, int64_t ms, void* fn_ptr) {
    if (!wh || ms <= 0) return 0;
    NpGuiWindow* w = ((NpGuiWindow*)wh)->root ? ((NpGuiWindow*)wh)->root : (NpGuiWindow*)wh;
    int tid = w->next_id++;
    NpGuiCmdEntry* e = (NpGuiCmdEntry*)calloc(1, sizeof(NpGuiCmdEntry));
    e->id = tid;
    e->kind = 8;
    e->fn = (NpGuiClickFn)fn_ptr;
    e->next = w->cmds;
    w->cmds = e;
    SetTimer(w->hwnd, (UINT_PTR)tid, (UINT)ms, NULL);
    return (int64_t)tid;
}

void np_gui_window_kill_timer(void* wh, int64_t timer_id) {
    if (!wh) return;
    NpGuiWindow* w = ((NpGuiWindow*)wh)->root ? ((NpGuiWindow*)wh)->root : (NpGuiWindow*)wh;
    KillTimer(w->hwnd, (UINT_PTR)timer_id);
}

void np_gui_window_center(void* wh) {
    if (!wh) return;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    RECT rc;
    GetWindowRect(w->hwnd, &rc);
    int ww = rc.right - rc.left;
    int whh = rc.bottom - rc.top;
    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    SetWindowPos(w->hwnd, NULL, (sw - ww) / 2, (sh - whh) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
}

void np_gui_window_set_min_size(void* wh, int64_t min_w, int64_t min_h) {
    if (!wh) return;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    w->min_w = (int)min_w;
    w->min_h = (int)min_h;
}

void np_gui_window_maximize(void* wh) {
    if (!wh) return;
    ShowWindow(((NpGuiWindow*)wh)->hwnd, SW_MAXIMIZE);
}

void np_gui_window_minimize(void* wh) {
    if (!wh) return;
    ShowWindow(((NpGuiWindow*)wh)->hwnd, SW_MINIMIZE);
}

void np_gui_window_restore(void* wh) {
    if (!wh) return;
    ShowWindow(((NpGuiWindow*)wh)->hwnd, SW_RESTORE);
}

void np_gui_window_set_dark_titlebar(void* wh, int64_t enabled) {
    if (!wh) return;
    HMODULE dwm = LoadLibraryA("dwmapi.dll");
    if (!dwm) return;
    typedef HRESULT (WINAPI *DwmSetAttrFn)(HWND, DWORD, LPCVOID, DWORD);
    DwmSetAttrFn fn = (DwmSetAttrFn)GetProcAddress(dwm, "DwmSetWindowAttribute");
    if (fn) {
        BOOL val = enabled ? TRUE : FALSE;
        if (FAILED(fn(((NpGuiWindow*)wh)->hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &val, sizeof(val)))) {
            fn(((NpGuiWindow*)wh)->hwnd, 19, &val, sizeof(val));
        }
    }
    FreeLibrary(dwm);
}

void np_gui_window_on_close(void* wh, void* fn_ptr) {
    if (!wh) return;
    ((NpGuiWindow*)wh)->on_close_fn = (NpGuiCloseFn)fn_ptr;
}

/* ---- Phase 2: Control Ergonomics (Enabled, Visible, Bounds, Focus, Placeholder, Tooltip) ---- */
void np_gui_ctrl_set_enabled(void* ctrl, int64_t enabled) {
    if (!ctrl) return;
    EnableWindow((HWND)ctrl, enabled ? TRUE : FALSE);
}

void np_gui_ctrl_set_visible(void* ctrl, int64_t visible) {
    if (!ctrl) return;
    ShowWindow((HWND)ctrl, visible ? SW_SHOW : SW_HIDE);
}

void np_gui_ctrl_set_bounds(void* ctrl, int64_t x, int64_t y, int64_t w, int64_t h) {
    if (!ctrl) return;
    MoveWindow((HWND)ctrl, (int)x, (int)y, (int)w, (int)h, TRUE);
}

void np_gui_ctrl_focus(void* ctrl) {
    if (!ctrl) return;
    SetFocus((HWND)ctrl);
}

void np_gui_input_set_placeholder(void* ctrl, const char* text) {
    if (!ctrl) return;
    wchar_t* w = np_gui_u8_to_w(text ? text : "");
    SendMessageW((HWND)ctrl, 0x1501 /* EM_SETCUEBANNER */, TRUE, (LPARAM)w);
    free(w);
}

void np_gui_set_tooltip(void* wh, void* ctrl, const char* text) {
    if (!wh || !ctrl || !text) return;
    NpGuiWindow* w = ((NpGuiWindow*)wh)->root ? ((NpGuiWindow*)wh)->root : (NpGuiWindow*)wh;
    HWND tt = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL,
        WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
        CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
        w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    if (!tt) return;
    wchar_t* wt = np_gui_u8_to_w(text);
    TOOLINFOW ti;
    memset(&ti, 0, sizeof(ti));
    ti.cbSize = sizeof(ti);
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = w->hwnd;
    ti.uId = (UINT_PTR)(HWND)ctrl;
    ti.lpszText = wt;
    SendMessageW(tt, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    free(wt);
}

/* ---- Phase 3 & 4: Drag-and-Drop, Shortcuts, Popup Menus, Color Dialog ---- */
void np_gui_window_on_drop_files(void* wh, void* fn_ptr) {
    if (!wh) return;
    NpGuiWindow* w = ((NpGuiWindow*)wh)->root ? ((NpGuiWindow*)wh)->root : (NpGuiWindow*)wh;
    w->on_drop_fn = (NpGuiStrFn)fn_ptr;
    DragAcceptFiles(w->hwnd, fn_ptr ? TRUE : FALSE);
}

void np_gui_window_add_shortcut(void* wh, int64_t ctrl, int64_t shift, int64_t alt, int64_t vk, void* fn_ptr) {
    if (!wh || !fn_ptr) return;
    NpGuiWindow* w = ((NpGuiWindow*)wh)->root ? ((NpGuiWindow*)wh)->root : (NpGuiWindow*)wh;
    NpGuiCmdEntry* e = (NpGuiCmdEntry*)calloc(1, sizeof(NpGuiCmdEntry));
    e->kind = 9;
    e->id = (int)vk;
    e->code = (ctrl ? 1 : 0) | (shift ? 2 : 0) | (alt ? 4 : 0);
    e->fn = (NpGuiClickFn)fn_ptr;
    e->next = w->cmds;
    w->cmds = e;
}

void* np_gui_popup_menu_new(void* wh) {
    (void)wh;
    return (void*)CreatePopupMenu();
}

void* np_gui_menu_add_submenu(void* parent_hmenu, const char* label) {
    if (!parent_hmenu) return NULL;
    HMENU sub = CreatePopupMenu();
    wchar_t* wl = np_gui_u8_to_w(label ? label : "");
    AppendMenuW((HMENU)parent_hmenu, MF_POPUP, (UINT_PTR)sub, wl);
    free(wl);
    return (void*)sub;
}

void np_gui_menu_clear(void* hmenu) {
    if (!hmenu) return;
    while (GetMenuItemCount((HMENU)hmenu) > 0) {
        DeleteMenu((HMENU)hmenu, 0, MF_BYPOSITION);
    }
}

void np_gui_menu_popup(void* wh, void* hmenu, int64_t x, int64_t y) {
    if (!wh || !hmenu) return;
    NpGuiWindow* w = ((NpGuiWindow*)wh)->root ? ((NpGuiWindow*)wh)->root : (NpGuiWindow*)wh;
    POINT pt;
    if (x < 0 && y < 0) {
        GetCursorPos(&pt);
    } else {
        pt.x = (LONG)x;
        pt.y = (LONG)y;
        ClientToScreen(w->hwnd, &pt);
    }
    SetForegroundWindow(w->hwnd);
    TrackPopupMenu((HMENU)hmenu, TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, 0, w->hwnd, NULL);
}

void np_gui_completion_hide(void* wh) {
    if (!wh) return;
    NpGuiWindow* w = ((NpGuiWindow*)wh)->root ? ((NpGuiWindow*)wh)->root : (NpGuiWindow*)wh;
    if (w->comp_lb && IsWindow(w->comp_lb)) {
        ShowWindow(w->comp_lb, SW_HIDE);
    }
}

int64_t np_dialog_yes_no_cancel(const char* title, const char* msg) {
    wchar_t* wt = np_gui_u8_to_w(title ? title : "Confirm");
    wchar_t* wm = np_gui_u8_to_w(msg ? msg : "");
    int r = MessageBoxW(NULL, wm, wt, MB_YESNOCANCEL | MB_ICONQUESTION);
    free(wt);
    free(wm);
    if (r == IDYES) return 1;
    if (r == IDNO) return 0;
    return -1;
}

void np_gui_completion_popup(void* wh, int64_t x, int64_t y, const char* items_nl, void* on_pick_fn) {
    if (!wh || !items_nl || !items_nl[0] || !on_pick_fn) {
        np_gui_completion_hide(wh);
        return;
    }
    NpGuiWindow* w = ((NpGuiWindow*)wh)->root ? ((NpGuiWindow*)wh)->root : (NpGuiWindow*)wh;
    POINT pt;
    if (x < 0 && y < 0) {
        GetCursorPos(&pt);
    } else {
        pt.x = (LONG)x;
        pt.y = (LONG)y;
        ClientToScreen(w->hwnd, &pt);
    }
    if (!w->comp_lb || !IsWindow(w->comp_lb)) {
        w->comp_lb = CreateWindowExW(
            WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"LISTBOX", L"",
            WS_POPUP | WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
            pt.x, pt.y, 230, 180, w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
        if (!w->comp_lb) return;
        if (w->font) SendMessageW(w->comp_lb, WM_SETFONT, (WPARAM)w->font, TRUE);
    }
    w->comp_cb = (NpGuiStrFn)on_pick_fn;
    SendMessageW(w->comp_lb, LB_RESETCONTENT, 0, 0);

    int count = 0;
    const char* p = items_nl;
    while (*p) {
        const char* nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len > 0) {
            char* tmp = (char*)malloc(len + 1);
            memcpy(tmp, p, len);
            tmp[len] = '\0';
            wchar_t* wt = np_gui_u8_to_w(tmp);
            SendMessageW(w->comp_lb, LB_ADDSTRING, 0, (LPARAM)wt);
            free(wt);
            free(tmp);
            count++;
        }
        if (!nl) break;
        p = nl + 1;
    }
    if (count == 0) {
        ShowWindow(w->comp_lb, SW_HIDE);
        return;
    }

    int item_h = (int)SendMessageW(w->comp_lb, LB_GETITEMHEIGHT, 0, 0);
    if (item_h < 16) item_h = 18;
    int vis = count < 10 ? count : 10;
    int h = vis * item_h + 6;
    SendMessageW(w->comp_lb, LB_SETCURSEL, 0, 0);
    SetWindowPos(w->comp_lb, HWND_TOPMOST, pt.x, pt.y, 230, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

int64_t np_gui_color_dialog(int64_t initial_rgb) {
    static COLORREF custom[16];
    HMODULE cd = LoadLibraryA("comdlg32.dll");
    if (!cd) return -1;
    typedef BOOL (WINAPI *ChooseColorWFn)(LPCHOOSECOLORW);
    ChooseColorWFn fn = (ChooseColorWFn)GetProcAddress(cd, "ChooseColorW");
    int64_t res = -1;
    if (fn) {
        CHOOSECOLORW cc;
        memset(&cc, 0, sizeof(cc));
        cc.lStructSize = sizeof(cc);
        cc.lpCustColors = custom;
        int r = (int)((initial_rgb >> 16) & 0xFF);
        int g = (int)((initial_rgb >> 8) & 0xFF);
        int b = (int)(initial_rgb & 0xFF);
        cc.rgbResult = RGB(r, g, b);
        cc.Flags = CC_FULLOPEN | CC_RGBINIT;
        if (fn(&cc)) {
            int rr = GetRValue(cc.rgbResult);
            int gg = GetGValue(cc.rgbResult);
            int bb = GetBValue(cc.rgbResult);
            res = (int64_t)((rr << 16) | (gg << 8) | bb);
        }
    }
    FreeLibrary(cd);
    return res;
}

#else
void* np_gui_window_new(const char* t, int64_t w, int64_t h) { (void)t;(void)w;(void)h; np_throw("GuiError: std/gui is currently supported on Windows"); return NULL; }
void np_gui_window_set_title(void* w, const char* t) { (void)w;(void)t; }
void np_gui_window_close(void* w) { (void)w; }
int64_t np_gui_window_get_rect(void* w, int64_t k) { (void)w;(void)k; return 0; }
void np_gui_window_set_rect(void* w, int64_t x, int64_t y, int64_t wi, int64_t hi) { (void)w;(void)x;(void)y;(void)wi;(void)hi; }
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
void np_gui_tree_clear(void* tv) { (void)tv; }
char* np_dialog_open_folder(const char* t) { (void)t; return np_gui_strdup_gc(""); }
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
void np_gui_fill(void* w, void* c) { (void)w;(void)c; }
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
void* np_gui_dock_new(void* w, int64_t x, int64_t y, int64_t wi, int64_t hi) { (void)w;(void)x;(void)y;(void)wi;(void)hi; return NULL; }
void* np_gui_dock_add_pane(void* d, const char* t, const char* s, int64_t sz) { (void)d;(void)t;(void)s;(void)sz; return NULL; }
void* np_gui_dock_add_tab_pane(void* d, int64_t idx, const char* t) { (void)d;(void)idx;(void)t; return NULL; }
void np_gui_dock_tabify(void* d, int64_t a, int64_t b) { (void)d;(void)a;(void)b; }
void np_gui_dock_select_pane(void* d, int64_t i) { (void)d;(void)i; }
void np_gui_dock_show_pane(void* d, int64_t i) { (void)d;(void)i; }
void np_gui_dock_close_pane(void* d, int64_t i) { (void)d;(void)i; }
void np_gui_dock_float_pane_idx(void* d, int64_t i) { (void)d;(void)i; }
void np_gui_dock_dock_pane(void* d, int64_t i, const char* s) { (void)d;(void)i;(void)s; }
int64_t np_gui_dock_pane_count(void* d) { (void)d; return 0; }
void np_gui_dock_set_pane_title(void* d, int64_t i, const char* t) { (void)d;(void)i;(void)t; }
int64_t np_gui_dock_get_zone_size(void* d, const char* s) { (void)d;(void)s; return 0; }
int64_t np_gui_dock_active_pane(void* d, const char* s) { (void)d;(void)s; return -1; }
void np_gui_dock_on_tab_change(void* d, void* f) { (void)d;(void)f; }
void* np_gui_dock_center(void* d) { (void)d; return NULL; }
void* np_gui_dock_hwnd(void* d) { (void)d; return NULL; }
void* np_gui_pg_new(void* w, int64_t x, int64_t y, int64_t wi, int64_t hi) { (void)w;(void)x;(void)y;(void)wi;(void)hi; return NULL; }
void np_gui_pg_add_category(void* p, const char* n) { (void)p;(void)n; }
void np_gui_pg_add_text(void* p, const char* k, const char* v) { (void)p;(void)k;(void)v; }
void np_gui_pg_add_choice(void* p, const char* k, const char* o, const char* s) { (void)p;(void)k;(void)o;(void)s; }
char* np_gui_pg_get(void* p, const char* k) { (void)p;(void)k; return np_gui_strdup_gc(""); }
void np_gui_pg_set(void* p, const char* k, const char* v) { (void)p;(void)k;(void)v; }
void np_gui_pg_on_change(void* p, void* f) { (void)p;(void)f; }
void* np_gui_pg_hwnd(void* p) { (void)p; return NULL; }
int64_t np_gui_register_class(const char* n, void* f, int64_t b) { (void)n;(void)f;(void)b; return 0; }
int64_t np_gui_def_window_proc(void* h, int64_t m, int64_t w, int64_t l) { (void)h;(void)m;(void)w;(void)l; return 0; }
void* np_gui_create_control(void* w, const char* c, const char* t, int64_t s, int64_t ex, int64_t x, int64_t y, int64_t wi, int64_t hi, int64_t id) { (void)w;(void)c;(void)t;(void)s;(void)ex;(void)x;(void)y;(void)wi;(void)hi;(void)id; return NULL; }
int64_t np_gui_send_message(void* h, int64_t m, int64_t w, int64_t l) { (void)h;(void)m;(void)w;(void)l; return 0; }
int64_t np_gui_send_message_ptr(void* h, int64_t m, int64_t w, void* l) { (void)h;(void)m;(void)w;(void)l; return 0; }
void np_gui_post_message(void* h, int64_t m, int64_t w, int64_t l) { (void)h;(void)m;(void)w;(void)l; }
void np_gui_on_command(void* w, void* c, int64_t cd, void* f) { (void)w;(void)c;(void)cd;(void)f; }
void np_gui_on_notify(void* w, void* c, int64_t cd, void* f) { (void)w;(void)c;(void)cd;(void)f; }
int64_t np_gui_notify_parent(void* c, int64_t cd) { (void)c;(void)cd; return 0; }
int64_t np_gui_command_parent(void* c, int64_t cd) { (void)c;(void)cd; return 0; }
int64_t np_gui_subclass(void* h, void* f, int64_t id) { (void)h;(void)f;(void)id; return 0; }
int64_t np_gui_def_subclass_proc(void* h, int64_t m, int64_t w, int64_t l) { (void)h;(void)m;(void)w;(void)l; return 0; }
void np_gui_remove_subclass(void* h, int64_t id) { (void)h;(void)id; }
void np_gui_set_bounds(void* h, int64_t x, int64_t y, int64_t w, int64_t hi) { (void)h;(void)x;(void)y;(void)w;(void)hi; }
void np_gui_invalidate(void* h) { (void)h; }
void np_gui_focus(void* h) { (void)h; }
void np_gui_set_timer(void* h, int64_t id, int64_t ms) { (void)h;(void)id;(void)ms; }
void np_gui_kill_timer(void* h, int64_t id) { (void)h;(void)id; }
int64_t np_gui_get_control_id(void* h) { (void)h; return 0; }
#endif
/* Phase 1 POSIX stubs */
#ifndef _WIN32
void np_gui_clipboard_set(const char* t) { (void)t; }
char* np_gui_clipboard_get(void) { return np_gui_strdup_gc(""); }
int64_t np_gui_window_set_timer(void* w, int64_t ms, void* f) { (void)w;(void)ms;(void)f; return 0; }
void np_gui_window_kill_timer(void* w, int64_t id) { (void)w;(void)id; }
void np_gui_window_center(void* w) { (void)w; }
void np_gui_window_set_min_size(void* w, int64_t mw, int64_t mh) { (void)w;(void)mw;(void)mh; }
void np_gui_window_maximize(void* w) { (void)w; }
void np_gui_window_minimize(void* w) { (void)w; }
void np_gui_window_restore(void* w) { (void)w; }
void np_gui_window_set_dark_titlebar(void* w, int64_t e) { (void)w;(void)e; }
void np_gui_window_on_close(void* w, void* f) { (void)w;(void)f; }
#endif
/* Phase 2 POSIX stubs */
#ifndef _WIN32
void np_gui_ctrl_set_enabled(void* c, int64_t e) { (void)c;(void)e; }
void np_gui_ctrl_set_visible(void* c, int64_t v) { (void)c;(void)v; }
void np_gui_ctrl_set_bounds(void* c, int64_t x, int64_t y, int64_t w, int64_t h) { (void)c;(void)x;(void)y;(void)w;(void)h; }
void np_gui_ctrl_focus(void* c) { (void)c; }
void np_gui_input_set_placeholder(void* c, const char* t) { (void)c;(void)t; }
void np_gui_set_tooltip(void* w, void* c, const char* t) { (void)w;(void)c;(void)t; }
#endif
/* Phase 3 & 4 POSIX stubs */
#ifndef _WIN32
void np_gui_window_on_drop_files(void* w, void* f) { (void)w;(void)f; }
void np_gui_window_add_shortcut(void* w, int64_t c, int64_t s, int64_t a, int64_t vk, void* f) { (void)w;(void)c;(void)s;(void)a;(void)vk;(void)f; }
void* np_gui_popup_menu_new(void* w) { (void)w; return NULL; }
void* np_gui_menu_add_submenu(void* p, const char* l) { (void)p;(void)l; return NULL; }
void np_gui_menu_clear(void* m) { (void)m; }
void np_gui_menu_popup(void* w, void* m, int64_t x, int64_t y) { (void)w;(void)m;(void)x;(void)y; }
void np_gui_completion_popup(void* w, int64_t x, int64_t y, const char* it, void* f) { (void)w;(void)x;(void)y;(void)it;(void)f; }
void np_gui_completion_hide(void* w) { (void)w; }
int64_t np_dialog_yes_no_cancel(const char* t, const char* m) { (void)t;(void)m; return -1; }
int64_t np_gui_color_dialog(int64_t rgb) { (void)rgb; return -1; }
void* np_gui_dialog_new(void* o, const char* t, int64_t w, int64_t h, int64_t r) { (void)o;(void)t;(void)w;(void)h;(void)r; return NULL; }
void np_gui_dialog_show(void* d) { (void)d; }
int64_t np_gui_dialog_show_modal(void* d) { (void)d; return 0; }
void np_gui_dialog_end_modal(void* d, int64_t r) { (void)d;(void)r; }
#endif
