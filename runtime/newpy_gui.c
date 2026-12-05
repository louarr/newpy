/* =========================================================================
 * NewPy Runtime: Pure Native Win32 GUI (Milestone 22 — std/gui)
 * Zero WebView2 dependency — uses only Win32 user32/gdi32/comctl32.
 * ========================================================================= */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
extern char* np_strdup_gc(const char* s);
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
    char menu_label[128];
    int menu_img_idx;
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

typedef struct NpGuiTheme {
    int is_dark;
    COLORREF bg;            /* window / panel / grip background */
    COLORREF surface;       /* edit / tree / table background */
    COLORREF header_bg;     /* dock header / tab bar background */
    COLORREF tab_active;    /* active tab fill */
    COLORREF tab_inactive;  /* inactive tab fill */
    COLORREF border;        /* 1px hairline border */
    COLORREF fg;            /* primary text */
    COLORREF fg_muted;      /* secondary / inactive tab text */
    COLORREF accent;        /* active tab 2px indicator */
    HBRUSH br_bg;
    HBRUSH br_surface;
} NpGuiTheme;

static NpGuiTheme g_np_theme = {
    0,
    RGB(243, 243, 243),
    RGB(255, 255, 255),
    RGB(232, 236, 242),
    RGB(255, 255, 255),
    RGB(218, 224, 232),
    RGB(196, 204, 216),
    RGB(15, 23, 42),
    RGB(71, 85, 105),
    RGB(2, 132, 199),
    NULL, NULL
};

void* np_gui_action_bitmap(const char* name);

static COLORREF np_gui_blend(COLORREF a, COLORREF b, int num, int den) {
    int r = (GetRValue(a) * (den - num) + GetRValue(b) * num) / den;
    int g = (GetGValue(a) * (den - num) + GetGValue(b) * num) / den;
    int bl = (GetBValue(a) * (den - num) + GetBValue(b) * num) / den;
    return RGB(r, g, bl);
}

static HIMAGELIST g_np_menu_il = NULL;
static NpGuiCmdEntry g_np_menu_sep_entry = { 0, 0, NULL, 10, NULL, NULL, NULL, NULL, "", -1, NULL };

static int np_gui_menu_icon_index(const char* icon_name) {
    if (!icon_name || !icon_name[0]) return -1;
    if (!g_np_menu_il) {
        g_np_menu_il = ImageList_Create(16, 16, ILC_COLOR32 | ILC_MASK, 16, 16);
    }
    if (!g_np_menu_il) return -1;
    typedef struct { char name[32]; int idx; } MenuIcMap;
    static MenuIcMap map[48];
    static int map_len = 0;
    for (int i = 0; i < map_len; ++i) {
        if (_stricmp(map[i].name, icon_name) == 0) return map[i].idx;
    }
    HBITMAP hbmp = (HBITMAP)np_gui_action_bitmap(icon_name);
    if (!hbmp) return -1;
    int idx = ImageList_Add(g_np_menu_il, hbmp, NULL);
    if (idx >= 0 && map_len < 48) {
        int k = 0; for (; k < 31 && icon_name[k]; ++k) map[map_len].name[k] = icon_name[k];
        map[map_len].name[k] = '\0';
        map[map_len].idx = idx;
        map_len++;
    }
    return idx;
}

static void np_gui_theme_rebuild_brushes(void) {
    if (g_np_theme.br_bg) DeleteObject(g_np_theme.br_bg);
    if (g_np_theme.br_surface) DeleteObject(g_np_theme.br_surface);
    g_np_theme.br_bg = CreateSolidBrush(g_np_theme.bg);
    g_np_theme.br_surface = CreateSolidBrush(g_np_theme.surface);
}

static void np_gui_theme_load_palette(const char* name) {
    if (!name) name = "dark";
    if (_stricmp(name, "light") == 0) {
        g_np_theme.is_dark      = 0;
        g_np_theme.bg           = RGB(243, 244, 246);
        g_np_theme.surface      = RGB(255, 255, 255);
        g_np_theme.header_bg    = RGB(232, 236, 242);
        g_np_theme.tab_active   = RGB(255, 255, 255);
        g_np_theme.tab_inactive = RGB(222, 227, 235);
        g_np_theme.border       = RGB(203, 213, 225);
        g_np_theme.fg           = RGB(15, 23, 42);
        g_np_theme.fg_muted     = RGB(71, 85, 105);
        g_np_theme.accent       = RGB(2, 132, 199);
    } else if (_stricmp(name, "monokai") == 0) {
        g_np_theme.is_dark      = 1;
        g_np_theme.bg           = RGB(39, 40, 34);
        g_np_theme.surface      = RGB(30, 31, 28);
        g_np_theme.header_bg    = RGB(52, 53, 47);
        g_np_theme.tab_active   = RGB(39, 40, 34);
        g_np_theme.tab_inactive = RGB(49, 50, 44);
        g_np_theme.border       = RGB(73, 72, 62);
        g_np_theme.fg           = RGB(248, 248, 242);
        g_np_theme.fg_muted     = RGB(165, 159, 133);
        g_np_theme.accent       = RGB(166, 226, 46);
    } else if (_stricmp(name, "dracula") == 0) {
        g_np_theme.is_dark      = 1;
        g_np_theme.bg           = RGB(40, 42, 54);
        g_np_theme.surface      = RGB(33, 34, 44);
        g_np_theme.header_bg    = RGB(52, 55, 70);
        g_np_theme.tab_active   = RGB(40, 42, 54);
        g_np_theme.tab_inactive = RGB(48, 50, 65);
        g_np_theme.border       = RGB(68, 71, 90);
        g_np_theme.fg           = RGB(248, 248, 242);
        g_np_theme.fg_muted     = RGB(158, 168, 200);
        g_np_theme.accent       = RGB(189, 147, 249);
    } else if (_stricmp(name, "nord") == 0) {
        g_np_theme.is_dark      = 1;
        g_np_theme.bg           = RGB(46, 52, 64);
        g_np_theme.surface      = RGB(36, 41, 51);
        g_np_theme.header_bg    = RGB(59, 66, 82);
        g_np_theme.tab_active   = RGB(46, 52, 64);
        g_np_theme.tab_inactive = RGB(53, 60, 74);
        g_np_theme.border       = RGB(76, 86, 106);
        g_np_theme.fg           = RGB(236, 239, 244);
        g_np_theme.fg_muted     = RGB(165, 177, 198);
        g_np_theme.accent       = RGB(136, 192, 208);
    } else { /* dark (VS Code Dark+) */
        g_np_theme.is_dark      = 1;
        g_np_theme.bg           = RGB(30, 30, 30);
        g_np_theme.surface      = RGB(37, 37, 38);
        g_np_theme.header_bg    = RGB(45, 45, 48);
        g_np_theme.tab_active   = RGB(30, 30, 30);
        g_np_theme.tab_inactive = RGB(45, 45, 45);
        g_np_theme.border       = RGB(62, 62, 66);
        g_np_theme.fg           = RGB(220, 220, 220);
        g_np_theme.fg_muted     = RGB(150, 150, 150);
        g_np_theme.accent       = RGB(0, 122, 204);
    }
    np_gui_theme_rebuild_brushes();
}

typedef HRESULT (WINAPI *NpSetWindowThemeFn)(HWND, LPCWSTR, LPCWSTR);
static NpSetWindowThemeFn np_gui_get_set_window_theme(void) {
    static NpSetWindowThemeFn fn = NULL;
    static int loaded = 0;
    if (!loaded) {
        loaded = 1;
        HMODULE uxt = LoadLibraryA("uxtheme.dll");
        if (uxt) fn = (NpSetWindowThemeFn)GetProcAddress(uxt, "SetWindowTheme");
    }
    return fn;
}

static BOOL CALLBACK np_gui_apply_theme_child(HWND ch, LPARAM lp) {
    (void)lp;
    wchar_t cls[64];
    cls[0] = L'\0';
    GetClassNameW(ch, cls, 63);
    NpSetWindowThemeFn swt = np_gui_get_set_window_theme();
    const wchar_t* ux = g_np_theme.is_dark ? L"DarkMode_Explorer" : L"Explorer";

    if (_wcsicmp(cls, L"SysTreeView32") == 0) {
        SendMessageW(ch, TVM_SETBKCOLOR, 0, (LPARAM)g_np_theme.surface);
        SendMessageW(ch, TVM_SETTEXTCOLOR, 0, (LPARAM)g_np_theme.fg);
        SendMessageW(ch, TVM_SETLINECOLOR, 0, (LPARAM)g_np_theme.border);
        SendMessageW(ch, TVM_SETITEMHEIGHT, 22, 0);
        if (swt) swt(ch, ux, NULL);
    } else if (_wcsicmp(cls, L"SysListView32") == 0) {
        ListView_SetBkColor(ch, g_np_theme.surface);
        ListView_SetTextBkColor(ch, g_np_theme.surface);
        ListView_SetTextColor(ch, g_np_theme.fg);
        DWORD ex = LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER;
        ListView_SetExtendedListViewStyle(ch, ex);
        if (swt) swt(ch, ux, NULL);
    } else if (_wcsicmp(cls, L"Edit") == 0) {
        if (swt) swt(ch, ux, NULL);
    } else if (_wcsicmp(cls, L"SysHeader32") == 0) {
        if (swt) swt(ch, g_np_theme.is_dark ? L"DarkMode_ItemsView" : L"ItemsView", NULL);
    } else if (_wcsicmp(cls, L"ToolbarWindow32") == 0) {
        if (swt) swt(ch, ux, NULL);
    } else if (_wcsicmp(cls, L"msctls_statusbar32") == 0) {
        SendMessageW(ch, SB_SETBKCOLOR, 0, (LPARAM)g_np_theme.header_bg);
    } else if (_wcsicmp(cls, L"Button") == 0) {
        if (swt) swt(ch, ux, NULL);
    } else if (_wcsicmp(cls, L"ComboBox") == 0) {
        if (swt) swt(ch, g_np_theme.is_dark ? L"DarkMode_CFD" : L"CFD", NULL);
    } else if (_wcsicmp(cls, L"NewPyGuiHtmlLite") == 0) {
        if (swt) swt(ch, ux, NULL);
    }
    InvalidateRect(ch, NULL, TRUE);
    return TRUE;
}

/* ---- Win10/11 Dark-Mode Menu Bar (UAH) & Popup Menu Theme Helpers ---- */
#ifndef WM_UAHDRAWMENU
#define WM_UAHDRAWMENU     0x0091
#endif
#ifndef WM_UAHDRAWMENUITEM
#define WM_UAHDRAWMENUITEM 0x0092
#endif
#ifndef ODS_NOACCEL
#define ODS_NOACCEL        0x0100
#endif

typedef struct NpUahMenu {
    HMENU hmenu;
    HDC hdc;
    DWORD dwFlags;
} NpUahMenu;

typedef struct NpUahMenuItemMetrics {
    DWORD rgsizeBar[2];
    DWORD rgsizePopup[4];
} NpUahMenuItemMetrics;

typedef struct NpUahMenuPopupMetrics {
    DWORD rgcx[4];
    DWORD fUpdateMaxWidths;
} NpUahMenuPopupMetrics;

typedef struct NpUahMenuItem {
    int iPosition;
    NpUahMenuItemMetrics umim;
    NpUahMenuPopupMetrics umpm;
} NpUahMenuItem;

typedef struct NpUahDrawMenuItem {
    DRAWITEMSTRUCT dis;
    NpUahMenu um;
    NpUahMenuItem umi;
} NpUahDrawMenuItem;

static void np_gui_apply_uxtheme_app_mode(int is_dark) {
    HMODULE uxt = LoadLibraryA("uxtheme.dll");
    if (!uxt) return;
    typedef int (WINAPI *SetPrefAppModeFn)(int);
    typedef void (WINAPI *FlushMenuThemesFn)(void);
    SetPrefAppModeFn set_mode = (SetPrefAppModeFn)(void*)GetProcAddress(uxt, MAKEINTRESOURCEA(135));
    FlushMenuThemesFn flush_menus = (FlushMenuThemesFn)(void*)GetProcAddress(uxt, MAKEINTRESOURCEA(136));
    if (set_mode) set_mode(is_dark ? 2 /* ForceDark */ : 3 /* ForceLight */);
    if (flush_menus) flush_menus();
    FreeLibrary(uxt);
}

static void np_gui_draw_menubar_bottom_line(HWND hwnd) {
    if (!g_np_theme.br_bg || !GetMenu(hwnd)) return;
    MENUBARINFO mbi;
    memset(&mbi, 0, sizeof(mbi));
    mbi.cbSize = sizeof(mbi);
    if (!GetMenuBarInfo(hwnd, OBJID_MENU, 0, &mbi)) return;
    RECT wr;
    GetWindowRect(hwnd, &wr);
    RECT line_rc = mbi.rcBar;
    OffsetRect(&line_rc, -wr.left, -wr.top);
    line_rc.top = line_rc.bottom;
    line_rc.bottom = line_rc.top + 1;
    HDC hdc = GetWindowDC(hwnd);
    if (hdc) {
        HBRUSH br = CreateSolidBrush(g_np_theme.border);
        FillRect(hdc, &line_rc, br);
        DeleteObject(br);
        ReleaseDC(hwnd, hdc);
    }
}

void np_gui_set_theme(void* wh, const char* name) {
    if (!wh) return;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    np_gui_theme_load_palette(name);
    np_gui_apply_uxtheme_app_mode(g_np_theme.is_dark);
    HMODULE dwm = LoadLibraryA("dwmapi.dll");
    if (dwm) {
        typedef HRESULT (WINAPI *DwmSetAttrFn)(HWND, DWORD, LPCVOID, DWORD);
        DwmSetAttrFn fn = (DwmSetAttrFn)GetProcAddress(dwm, "DwmSetWindowAttribute");
        if (fn) {
            BOOL dark = g_np_theme.is_dark ? TRUE : FALSE;
            fn(w->hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
            fn(w->hwnd, 19 /* older Win10 dark mode attr */, &dark, sizeof(dark));
        }
        FreeLibrary(dwm);
    }
    EnumChildWindows(w->hwnd, np_gui_apply_theme_child, 0);
    DrawMenuBar(w->hwnd);
    RedrawWindow(w->hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME | RDW_UPDATENOW);
}

static int CALLBACK np_gui_font_enum_cb(const LOGFONTW* lf, const TEXTMETRICW* tm, DWORD ft, LPARAM lp) {
    (void)lf; (void)tm; (void)ft;
    *(int*)lp = 1;
    return 0;
}

static int np_gui_font_exists(HDC hdc, const wchar_t* face) {
    LOGFONTW lf;
    memset(&lf, 0, sizeof(lf));
    lf.lfCharSet = DEFAULT_CHARSET;
    lstrcpynW(lf.lfFaceName, face, LF_FACESIZE);
    int found = 0;
    EnumFontFamiliesExW(hdc, &lf, np_gui_font_enum_cb, (LPARAM)&found, 0);
    return found;
}

void np_gui_set_mono_font(void* ch, int64_t pt_size) {
    if (!ch) return;
    int sz = (int)(pt_size > 0 ? pt_size : 10);
    HDC hdc = GetDC(NULL);
    int h = -MulDiv(sz, GetDeviceCaps(hdc, LOGPIXELSY), 72);
    const wchar_t* face = np_gui_font_exists(hdc, L"Cascadia Mono") ? L"Cascadia Mono" : L"Consolas";
    ReleaseDC(NULL, hdc);
    HFONT f = CreateFontW(h, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                          CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, face);
    if (f) {
        SendMessageW((HWND)ch, WM_SETFONT, (WPARAM)f, TRUE);
    }
}

void np_gui_textarea_scroll_end(void* ch) {
    if (!ch) return;
    HWND h = (HWND)ch;
    int len = GetWindowTextLengthW(h);
    SendMessageW(h, EM_SETSEL, (WPARAM)len, (LPARAM)len);
    SendMessageW(h, EM_SCROLLCARET, 0, 0);
}

void np_gui_statusbar_set_parts(void* sb, int64_t p0, int64_t p1, int64_t p2) {
    if (!sb) return;
    int parts[4];
    parts[0] = (int)p0;
    parts[1] = (int)p1;
    parts[2] = (int)p2;
    parts[3] = -1;
    SendMessageW((HWND)sb, SB_SETPARTS, 4, (LPARAM)parts);
}

typedef struct NpGuiCtxItem {
    char label[96];
    void* cb;
    int is_sep;
    int is_str_cb;
} NpGuiCtxItem;

typedef struct NpGuiCtxMenu {
    void* key;
    NpGuiCtxItem items[24];
    int count;
    struct NpGuiCtxMenu* next;
} NpGuiCtxMenu;

static NpGuiCtxMenu* g_np_ctx_menus = NULL;

static NpGuiCtxMenu* np_gui_ctx_find(void* key, int create) {
    for (NpGuiCtxMenu* m = g_np_ctx_menus; m; m = m->next) {
        if (m->key == key) return m;
    }
    if (!create) return NULL;
    NpGuiCtxMenu* m = (NpGuiCtxMenu*)calloc(1, sizeof(NpGuiCtxMenu));
    if (!m) return NULL;
    m->key = key;
    m->next = g_np_ctx_menus;
    g_np_ctx_menus = m;
    return m;
}

void np_gui_ctx_add_item(void* key, const char* label, void* cb, int64_t is_str_cb) {
    if (!key || !label) return;
    NpGuiCtxMenu* m = np_gui_ctx_find(key, 1);
    if (!m || m->count >= 24) return;
    NpGuiCtxItem* it = &m->items[m->count++];
    snprintf(it->label, sizeof(it->label), "%s", label);
    it->cb = cb;
    it->is_sep = 0;
    it->is_str_cb = is_str_cb ? 1 : 0;
}

void np_gui_ctx_add_sep(void* key) {
    if (!key) return;
    NpGuiCtxMenu* m = np_gui_ctx_find(key, 1);
    if (!m || m->count >= 24) return;
    NpGuiCtxItem* it = &m->items[m->count++];
    it->label[0] = '\0';
    it->cb = NULL;
    it->is_sep = 1;
    it->is_str_cb = 0;
}

void np_gui_ctx_clear(void* key) {
    NpGuiCtxMenu* m = np_gui_ctx_find(key, 0);
    if (m) m->count = 0;
}

static int np_gui_ctx_show(void* key, HWND owner, POINT pt, int64_t int_arg, const char* str_arg) {
    NpGuiCtxMenu* m = np_gui_ctx_find(key, 0);
    if (!m || m->count <= 0) return 0;
    HMENU pm = CreatePopupMenu();
    if (!pm) return 0;
    for (int i = 0; i < m->count; ++i) {
        if (m->items[i].is_sep) {
            AppendMenuW(pm, MF_SEPARATOR, 0, NULL);
        } else {
            wchar_t* wl = np_gui_u8_to_w(m->items[i].label);
            AppendMenuW(pm, MF_STRING, (UINT_PTR)(3000 + i), wl ? wl : L"");
            free(wl);
        }
    }
    UINT cmd = (UINT)TrackPopupMenu(pm, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, owner, NULL);
    DestroyMenu(pm);
    if (cmd >= 3000 && (int)(cmd - 3000) < m->count) {
        NpGuiCtxItem* it = &m->items[cmd - 3000];
        if (it->cb) {
            if (it->is_str_cb) {
                ((NpGuiStrFn)it->cb)(np_strdup_gc(str_arg ? str_arg : ""));
            } else {
                ((NpGuiClickFn)it->cb)(int_arg);
            }
        }
    }
    return 1;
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
                if (hdr->code == NM_CUSTOMDRAW && w->toolbar && hdr->hwndFrom == w->toolbar && g_np_theme.br_bg) {
                    NMTBCUSTOMDRAW* tbcd = (NMTBCUSTOMDRAW*)lp;
                    if (tbcd->nmcd.dwDrawStage == CDDS_PREPAINT) {
                        RECT rc;
                        GetClientRect(w->toolbar, &rc);
                        HBRUSH hbr = CreateSolidBrush(g_np_theme.header_bg);
                        FillRect(tbcd->nmcd.hdc, &rc, hbr);
                        DeleteObject(hbr);
                        HPEN pen = CreatePen(PS_SOLID, 1, g_np_theme.border);
                        HPEN oldp = (HPEN)SelectObject(tbcd->nmcd.hdc, pen);
                        MoveToEx(tbcd->nmcd.hdc, rc.left, rc.bottom - 1, NULL);
                        LineTo(tbcd->nmcd.hdc, rc.right, rc.bottom - 1);
                        SelectObject(tbcd->nmcd.hdc, oldp);
                        DeleteObject(pen);
                        return CDRF_NOTIFYITEMDRAW;
                    }
                    if (tbcd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                        HDC hdc = tbcd->nmcd.hdc;
                        RECT r = tbcd->nmcd.rc;
                        wchar_t txt[128];
                        txt[0] = L'\0';
                        LRESULT tlen = SendMessageW(w->toolbar, TB_GETBUTTONTEXTW, (WPARAM)tbcd->nmcd.dwItemSpec, (LPARAM)txt);
                        if (tlen <= 0) {
                            /* Separator bar */
                            int mx = (r.left + r.right) / 2;
                            HPEN sp = CreatePen(PS_SOLID, 1, g_np_theme.border);
                            HPEN osp = (HPEN)SelectObject(hdc, sp);
                            MoveToEx(hdc, mx, r.top + 4, NULL);
                            LineTo(hdc, mx, r.bottom - 4);
                            SelectObject(hdc, osp);
                            DeleteObject(sp);
                            return CDRF_SKIPDEFAULT;
                        }
                        HBRUSH bg_br = CreateSolidBrush(g_np_theme.header_bg);
                        FillRect(hdc, &r, bg_br);
                        DeleteObject(bg_br);
                        if (tbcd->nmcd.uItemState & (CDIS_HOT | CDIS_SELECTED)) {
                            RECT hr = r;
                            InflateRect(&hr, -1, -2);
                            COLORREF hbg = np_gui_blend(g_np_theme.header_bg, g_np_theme.accent, g_np_theme.is_dark ? 38 : 24, 100);
                            HBRUSH hb = CreateSolidBrush(hbg);
                            FillRect(hdc, &hr, hb);
                            DeleteObject(hb);
                            HPEN hp = CreatePen(PS_SOLID, 1, g_np_theme.accent);
                            HPEN op = (HPEN)SelectObject(hdc, hp);
                            HBRUSH ob = (HBRUSH)SelectObject(hdc, GetStockObject(NULL_BRUSH));
                            Rectangle(hdc, hr.left, hr.top, hr.right, hr.bottom);
                            SelectObject(hdc, ob);
                            SelectObject(hdc, op);
                            DeleteObject(hp);
                        }
                        HIMAGELIST hil = (HIMAGELIST)SendMessageW(w->toolbar, TB_GETIMAGELIST, 0, 0);
                        TBBUTTONINFOW tbi;
                        memset(&tbi, 0, sizeof(tbi));
                        tbi.cbSize = sizeof(tbi);
                        tbi.dwMask = TBIF_IMAGE;
                        int img_idx = -1;
                        if (hil && SendMessageW(w->toolbar, TB_GETBUTTONINFOW, (WPARAM)tbcd->nmcd.dwItemSpec, (LPARAM)&tbi) >= 0) {
                            img_idx = tbi.iImage;
                        }
                        RECT tr = r;
                        UINT dt_fmt = DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;
                        if (hil && img_idx >= 0) {
                            int ix = r.left + 4;
                            int iy = r.top + (r.bottom - r.top - 16) / 2;
                            ImageList_Draw(hil, img_idx, hdc, ix, iy, ILD_TRANSPARENT);
                            tr.left = ix + 19;
                            tr.right = r.right;
                            dt_fmt = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;
                        }
                        HFONT hf = w->font ? w->font : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
                        HFONT of = (HFONT)SelectObject(hdc, hf);
                        SetBkMode(hdc, TRANSPARENT);
                        SetTextColor(hdc, (tbcd->nmcd.uItemState & CDIS_DISABLED) ? g_np_theme.fg_muted : g_np_theme.fg);
                        DrawTextW(hdc, txt, -1, &tr, dt_fmt);
                        SelectObject(hdc, of);
                        return CDRF_SKIPDEFAULT;
                    }
                    return CDRF_DODEFAULT;
                }
                if (hdr->code == NM_CUSTOMDRAW && g_np_theme.br_bg) {
                    wchar_t ncls[32];
                    ncls[0] = L'\0';
                    GetClassNameW(hdr->hwndFrom, ncls, 31);
                    if (_wcsicmp(ncls, L"Button") == 0) {
                        LONG_PTR bst = GetWindowLongPtrW(hdr->hwndFrom, GWL_STYLE) & BS_TYPEMASK;
                        if (bst == BS_AUTOCHECKBOX || bst == BS_CHECKBOX) {
                            NMCUSTOMDRAW* cd = (NMCUSTOMDRAW*)lp;
                            if (cd->dwDrawStage == CDDS_PREPAINT) {
                                HDC hdc = cd->hdc;
                                RECT rc = cd->rc;
                                HBRUSH bg = CreateSolidBrush(g_np_theme.bg);
                                FillRect(hdc, &rc, bg);
                                DeleteObject(bg);
                                int checked = (SendMessageW(hdr->hwndFrom, BM_GETCHECK, 0, 0) == BST_CHECKED);
                                int by = rc.top + (rc.bottom - rc.top - 14) / 2;
                                RECT box = { rc.left + 1, by, rc.left + 15, by + 14 };
                                HBRUSH bfill = CreateSolidBrush(checked ? g_np_theme.accent : g_np_theme.surface);
                                FillRect(hdc, &box, bfill);
                                DeleteObject(bfill);
                                HPEN bpen = CreatePen(PS_SOLID, 1, checked ? g_np_theme.accent : g_np_theme.border);
                                HPEN op = (HPEN)SelectObject(hdc, bpen);
                                HBRUSH ob = (HBRUSH)SelectObject(hdc, GetStockObject(NULL_BRUSH));
                                Rectangle(hdc, box.left, box.top, box.right, box.bottom);
                                SelectObject(hdc, ob);
                                SelectObject(hdc, op);
                                DeleteObject(bpen);
                                if (checked) {
                                    HPEN cpen = CreatePen(PS_SOLID, 2, RGB(255, 255, 255));
                                    HPEN ocp = (HPEN)SelectObject(hdc, cpen);
                                    MoveToEx(hdc, box.left + 3, box.top + 7, NULL);
                                    LineTo(hdc, box.left + 6, box.top + 10);
                                    LineTo(hdc, box.left + 11, box.top + 4);
                                    SelectObject(hdc, ocp);
                                    DeleteObject(cpen);
                                }
                                wchar_t txt[256];
                                txt[0] = L'\0';
                                GetWindowTextW(hdr->hwndFrom, txt, 255);
                                HFONT hf = (HFONT)SendMessageW(hdr->hwndFrom, WM_GETFONT, 0, 0);
                                if (!hf) hf = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
                                HFONT of = (HFONT)SelectObject(hdc, hf);
                                SetBkMode(hdc, TRANSPARENT);
                                SetTextColor(hdc, g_np_theme.fg);
                                RECT tr = { rc.left + 21, rc.top, rc.right, rc.bottom };
                                DrawTextW(hdc, txt, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                                SelectObject(hdc, of);
                                return CDRF_SKIPDEFAULT;
                            }
                            return CDRF_DODEFAULT;
                        }
                    }
                    if (_wcsicmp(ncls, L"SysTreeView32") == 0) {
                        NMTVCUSTOMDRAW* tvcd = (NMTVCUSTOMDRAW*)lp;
                        if (tvcd->nmcd.dwDrawStage == CDDS_PREPAINT) {
                            return CDRF_NOTIFYITEMDRAW;
                        }
                        if (tvcd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                            HTREEITEM sel = TreeView_GetSelection(hdr->hwndFrom);
                            if ((tvcd->nmcd.uItemState & CDIS_SELECTED) ||
                                (sel && sel == (HTREEITEM)tvcd->nmcd.dwItemSpec)) {
                                tvcd->clrTextBk = np_gui_blend(g_np_theme.surface, g_np_theme.accent, g_np_theme.is_dark ? 42 : 28, 100);
                                tvcd->clrText = g_np_theme.is_dark ? RGB(255, 255, 255) : g_np_theme.fg;
                            } else {
                                tvcd->clrTextBk = g_np_theme.surface;
                                tvcd->clrText = g_np_theme.fg;
                            }
                            return CDRF_NEWFONT;
                        }
                        return CDRF_DODEFAULT;
                    }
                    if (_wcsicmp(ncls, L"SysListView32") == 0) {
                        NMLVCUSTOMDRAW* lvcd = (NMLVCUSTOMDRAW*)lp;
                        if (lvcd->nmcd.dwDrawStage == CDDS_PREPAINT) {
                            return CDRF_NOTIFYITEMDRAW | CDRF_NOTIFYPOSTPAINT;
                        }
                        if (lvcd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                            lvcd->clrText = g_np_theme.fg;
                            lvcd->clrTextBk = (lvcd->nmcd.dwItemSpec & 1) ? g_np_theme.bg : g_np_theme.surface;
                            return CDRF_NEWFONT;
                        }
                        if (lvcd->nmcd.dwDrawStage == CDDS_POSTPAINT) {
                            HDC hdc = lvcd->nmcd.hdc;
                            RECT crc;
                            GetClientRect(hdr->hwndFrom, &crc);
                            int top_y = 0;
                            HWND lv_hdr = ListView_GetHeader(hdr->hwndFrom);
                            if (lv_hdr) {
                                RECT hrc;
                                GetClientRect(lv_hdr, &hrc);
                                top_y = hrc.bottom;
                            }
                            int row_h = 20;
                            int cnt = ListView_GetItemCount(hdr->hwndFrom);
                            if (cnt > 0) {
                                RECT r0;
                                r0.left = LVIR_BOUNDS;
                                if (SendMessageW(hdr->hwndFrom, LVM_GETITEMRECT, 0, (LPARAM)&r0)) {
                                    int h0 = r0.bottom - r0.top;
                                    if (h0 >= 12 && h0 <= 48) row_h = h0;
                                }
                            }
                            HPEN pen = CreatePen(PS_SOLID, 1, g_np_theme.border);
                            HPEN oldp = (HPEN)SelectObject(hdc, pen);
                            /* Horizontal row gridlines across both populated and empty rows */
                            for (int y = top_y + row_h - 1; y < crc.bottom; y += row_h) {
                                MoveToEx(hdc, crc.left, y, NULL);
                                LineTo(hdc, crc.right, y);
                            }
                            /* Vertical column gridlines aligned with header columns */
                            if (lv_hdr) {
                                int cols = (int)SendMessageW(lv_hdr, HDM_GETITEMCOUNT, 0, 0);
                                for (int c = 0; c < cols; ++c) {
                                    RECT hr;
                                    if (SendMessageW(lv_hdr, HDM_GETITEMRECT, (WPARAM)c, (LPARAM)&hr)) {
                                        MoveToEx(hdc, hr.right - 1, top_y, NULL);
                                        LineTo(hdc, hr.right - 1, crc.bottom);
                                    }
                                }
                            }
                            SelectObject(hdc, oldp);
                            DeleteObject(pen);
                            return CDRF_DODEFAULT;
                        }
                        return CDRF_DODEFAULT;
                    }
                }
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
                } else if (hdr->code == (UINT)NM_RCLICK) {
                    NpGuiCtxMenu* cm = np_gui_ctx_find((void*)hdr->hwndFrom, 0);
                    if (cm && cm->count > 0) {
                        POINT pt;
                        GetCursorPos(&pt);
                        POINT cpt = pt;
                        ScreenToClient(hdr->hwndFrom, &cpt);
                        if (cm->items[0].is_str_cb) {
                            /* TreeView hit-test without triggering TVN_SELCHANGED */
                            TVHITTESTINFO hti;
                            memset(&hti, 0, sizeof(hti));
                            hti.pt = cpt;
                            HTREEITEM hitem = (HTREEITEM)SendMessageW(hdr->hwndFrom, TVM_HITTEST, 0, (LPARAM)&hti);
                            wchar_t buf[256];
                            buf[0] = L'\0';
                            if (hitem) {
                                TVITEMW tvi;
                                memset(&tvi, 0, sizeof(tvi));
                                tvi.mask = TVIF_TEXT;
                                tvi.hItem = hitem;
                                tvi.pszText = buf;
                                tvi.cchTextMax = 255;
                                SendMessageW(hdr->hwndFrom, TVM_GETITEMW, 0, (LPARAM)&tvi);
                            }
                            np_gui_ctx_show((void*)hdr->hwndFrom, w->hwnd, pt, 0, np_gui_w_to_u8_gc(buf));
                        } else {
                            /* Table (ListView) hit-test */
                            LVHITTESTINFO lhti;
                            memset(&lhti, 0, sizeof(lhti));
                            lhti.pt = cpt;
                            int row = (int)SendMessageW(hdr->hwndFrom, LVM_HITTEST, 0, (LPARAM)&lhti);
                            np_gui_ctx_show((void*)hdr->hwndFrom, w->hwnd, pt, (int64_t)row, "");
                        }
                        return 1;
                    }
                }
            }
            return 0;
        case WM_UAHDRAWMENU:
            if (g_np_theme.br_bg && lp) {
                NpUahMenu* um = (NpUahMenu*)lp;
                MENUBARINFO mbi;
                memset(&mbi, 0, sizeof(mbi));
                mbi.cbSize = sizeof(mbi);
                if (GetMenuBarInfo(hwnd, OBJID_MENU, 0, &mbi)) {
                    RECT wr;
                    GetWindowRect(hwnd, &wr);
                    RECT rc = mbi.rcBar;
                    OffsetRect(&rc, -wr.left, -wr.top);
                    HBRUSH br = CreateSolidBrush(g_np_theme.header_bg);
                    FillRect(um->hdc, &rc, br);
                    DeleteObject(br);
                }
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_UAHDRAWMENUITEM:
            if (g_np_theme.br_bg && lp) {
                NpUahDrawMenuItem* udmi = (NpUahDrawMenuItem*)lp;
                wchar_t buf[128];
                buf[0] = L'\0';
                MENUITEMINFOW mii;
                memset(&mii, 0, sizeof(mii));
                mii.cbSize = sizeof(mii);
                mii.fMask = MIIM_STRING;
                mii.dwTypeData = buf;
                mii.cch = 127;
                GetMenuItemInfoW(udmi->um.hmenu, (UINT)udmi->umi.iPosition, TRUE, &mii);

                int hot = (udmi->dis.itemState & (ODS_HOTLIGHT | ODS_SELECTED)) != 0;
                int inactive = (udmi->dis.itemState & (ODS_INACTIVE | ODS_GRAYED | ODS_DISABLED)) != 0;
                COLORREF hi_bg = np_gui_blend(g_np_theme.header_bg, g_np_theme.accent, g_np_theme.is_dark ? 42 : 28, 100);
                COLORREF bg_c = hot ? hi_bg : g_np_theme.header_bg;
                COLORREF fg_c = inactive ? g_np_theme.fg_muted : (hot && g_np_theme.is_dark ? RGB(255, 255, 255) : g_np_theme.fg);

                HBRUSH br = CreateSolidBrush(bg_c);
                FillRect(udmi->dis.hDC, &udmi->dis.rcItem, br);
                DeleteObject(br);
                if (hot) {
                    RECT acc = udmi->dis.rcItem;
                    acc.top = acc.bottom - 2;
                    HBRUSH abr = CreateSolidBrush(g_np_theme.accent);
                    FillRect(udmi->dis.hDC, &acc, abr);
                    DeleteObject(abr);
                }

                HFONT hf = (w && w->font) ? w->font : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
                HFONT of = (HFONT)SelectObject(udmi->dis.hDC, hf);
                SetBkMode(udmi->dis.hDC, TRANSPARENT);
                SetTextColor(udmi->dis.hDC, fg_c);
                UINT dt_flags = DT_CENTER | DT_SINGLELINE | DT_VCENTER;
                if (udmi->dis.itemState & ODS_NOACCEL) dt_flags |= DT_HIDEPREFIX;
                DrawTextW(udmi->dis.hDC, buf, -1, &udmi->dis.rcItem, dt_flags);
                SelectObject(udmi->dis.hDC, of);
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_MEASUREITEM:
            if (lp) {
                MEASUREITEMSTRUCT* mis = (MEASUREITEMSTRUCT*)lp;
                if (mis->CtlType == ODT_MENU && mis->itemData) {
                    NpGuiCmdEntry* e = (NpGuiCmdEntry*)mis->itemData;
                    if (e->kind == 10) {
                        mis->itemWidth = 60;
                        mis->itemHeight = 9;
                        return TRUE;
                    }
                    wchar_t* wl = np_gui_u8_to_w(e->menu_label);
                    HDC hdc = GetDC(hwnd);
                    HFONT hf = (w && w->font) ? w->font : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
                    HFONT of = (HFONT)SelectObject(hdc, hf);
                    SIZE sz = { 120, 18 };
                    wchar_t* tab = wcschr(wl, L'\t');
                    if (tab) {
                        SIZE s1 = { 80, 18 }, s2 = { 40, 18 };
                        GetTextExtentPoint32W(hdc, wl, (int)(tab - wl), &s1);
                        GetTextExtentPoint32W(hdc, tab + 1, (int)wcslen(tab + 1), &s2);
                        sz.cx = s1.cx + 32 + s2.cx;
                        sz.cy = s1.cy;
                    } else {
                        GetTextExtentPoint32W(hdc, wl, (int)wcslen(wl), &sz);
                    }
                    SelectObject(hdc, of);
                    ReleaseDC(hwnd, hdc);
                    free(wl);
                    mis->itemWidth = (UINT)(28 + sz.cx + 16);
                    mis->itemHeight = (UINT)(sz.cy + 10 > 26 ? sz.cy + 10 : 26);
                    return TRUE;
                }
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_DRAWITEM:
            if (lp) {
                DRAWITEMSTRUCT* dis = (DRAWITEMSTRUCT*)lp;
                if (dis->CtlType == ODT_MENU && dis->itemData) {
                    NpGuiCmdEntry* e = (NpGuiCmdEntry*)dis->itemData;
                    HDC hdc = dis->hDC;
                    RECT r = dis->rcItem;
                    if (e->kind == 10) {
                        COLORREF base_bg = g_np_theme.br_bg ? g_np_theme.header_bg : GetSysColor(COLOR_MENU);
                        COLORREF line_c = g_np_theme.br_bg ? g_np_theme.border : GetSysColor(COLOR_GRAYTEXT);
                        HBRUSH bg_br = CreateSolidBrush(base_bg);
                        FillRect(hdc, &r, bg_br);
                        DeleteObject(bg_br);
                        int my = (r.top + r.bottom) / 2;
                        HPEN pen = CreatePen(PS_SOLID, 1, line_c);
                        HPEN op = (HPEN)SelectObject(hdc, pen);
                        MoveToEx(hdc, r.left + 8, my, NULL);
                        LineTo(hdc, r.right - 8, my);
                        SelectObject(hdc, op);
                        DeleteObject(pen);
                        return TRUE;
                    }
                    int sel = (dis->itemState & ODS_SELECTED) != 0;
                    int disabled = (dis->itemState & (ODS_DISABLED | ODS_GRAYED)) != 0;
                    COLORREF base_bg = g_np_theme.br_bg ? g_np_theme.header_bg : GetSysColor(COLOR_MENU);
                    COLORREF sel_bg = g_np_theme.br_bg
                        ? np_gui_blend(g_np_theme.header_bg, g_np_theme.accent, g_np_theme.is_dark ? 48 : 30, 100)
                        : GetSysColor(COLOR_HIGHLIGHT);
                    COLORREF fg = g_np_theme.br_bg
                        ? (disabled ? g_np_theme.fg_muted : (sel && g_np_theme.is_dark ? RGB(255, 255, 255) : g_np_theme.fg))
                        : GetSysColor(sel ? COLOR_HIGHLIGHTTEXT : COLOR_MENUTEXT);
                    COLORREF acc_fg = g_np_theme.br_bg
                        ? (sel ? fg : g_np_theme.fg_muted)
                        : fg;

                    HBRUSH bg_br = CreateSolidBrush(sel ? sel_bg : base_bg);
                    FillRect(hdc, &r, bg_br);
                    DeleteObject(bg_br);
                    if (sel && g_np_theme.br_bg) {
                        RECT bar = { r.left, r.top + 2, r.left + 3, r.bottom - 2 };
                        HBRUSH abr = CreateSolidBrush(g_np_theme.accent);
                        FillRect(hdc, &bar, abr);
                        DeleteObject(abr);
                    }

                    if (e->menu_img_idx >= 0 && g_np_menu_il) {
                        int iy = r.top + (r.bottom - r.top - 16) / 2;
                        ImageList_Draw(g_np_menu_il, e->menu_img_idx, hdc, r.left + 7, iy, ILD_TRANSPARENT);
                    }

                    wchar_t* wl = np_gui_u8_to_w(e->menu_label);
                    HFONT hf = (w && w->font) ? w->font : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
                    HFONT of = (HFONT)SelectObject(hdc, hf);
                    SetBkMode(hdc, TRANSPARENT);
                    RECT tr = { r.left + 30, r.top, r.right - 14, r.bottom };
                    wchar_t* tab = wcschr(wl, L'\t');
                    if (tab) {
                        *tab = L'\0';
                        SetTextColor(hdc, fg);
                        DrawTextW(hdc, wl, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                        SetTextColor(hdc, acc_fg);
                        DrawTextW(hdc, tab + 1, -1, &tr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    } else {
                        SetTextColor(hdc, fg);
                        DrawTextW(hdc, wl, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    }
                    SelectObject(hdc, of);
                    free(wl);
                    return TRUE;
                }
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_NCPAINT:
        case WM_NCACTIVATE: {
            LRESULT lr = DefWindowProcW(hwnd, msg, wp, lp);
            np_gui_draw_menubar_bottom_line(hwnd);
            return lr;
        }
        case WM_ERASEBKGND:
            if (g_np_theme.br_bg) {
                RECT rc;
                GetClientRect(hwnd, &rc);
                FillRect((HDC)wp, &rc, g_np_theme.br_bg);
                return 1;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_CTLCOLOREDIT:
            if (g_np_theme.br_surface) {
                HDC hdc = (HDC)wp;
                SetTextColor(hdc, g_np_theme.fg);
                SetBkColor(hdc, g_np_theme.surface);
                return (LRESULT)g_np_theme.br_surface;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
            if (g_np_theme.br_bg) {
                HDC hdc = (HDC)wp;
                SetTextColor(hdc, g_np_theme.fg);
                SetBkColor(hdc, g_np_theme.bg);
                return (LRESULT)g_np_theme.br_bg;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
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
    w->is_dialog = 1;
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
    HWND h = (HWND)ch;
    wchar_t* wt = np_gui_u8_to_w(text ? text : "");
    wchar_t cls[32];
    cls[0] = L'\0';
    GetClassNameW(h, cls, 31);
    if (_wcsicmp(cls, L"ComboBox") == 0) {
        SendMessageW(h, CB_SELECTSTRING, (WPARAM)-1, (LPARAM)wt);
    } else {
        SetWindowTextW(h, wt);
    }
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
static WNDPROC g_np_hdr_orig_proc = NULL;

static LRESULT CALLBACK np_gui_header_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_ERASEBKGND && g_np_theme.br_bg) {
        return 1;
    }
    if (msg == WM_PAINT && g_np_theme.br_bg) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        HBRUSH hbr = CreateSolidBrush(g_np_theme.header_bg);
        FillRect(hdc, &rc, hbr);
        DeleteObject(hbr);

        HPEN pen = CreatePen(PS_SOLID, 1, g_np_theme.border);
        HPEN old_pen = (HPEN)SelectObject(hdc, pen);
        MoveToEx(hdc, rc.left, rc.bottom - 1, NULL);
        LineTo(hdc, rc.right, rc.bottom - 1);

        HFONT hf = (HFONT)SendMessageW(hwnd, WM_GETFONT, 0, 0);
        if (!hf) hf = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        HFONT old_font = (HFONT)SelectObject(hdc, hf);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, g_np_theme.fg);

        int count = (int)SendMessageW(hwnd, HDM_GETITEMCOUNT, 0, 0);
        for (int i = 0; i < count; ++i) {
            RECT ir;
            if (!SendMessageW(hwnd, HDM_GETITEMRECT, (WPARAM)i, (LPARAM)&ir)) continue;
            wchar_t buf[128];
            buf[0] = L'\0';
            HDITEMW hdi;
            memset(&hdi, 0, sizeof(hdi));
            hdi.mask = HDI_TEXT;
            hdi.pszText = buf;
            hdi.cchTextMax = 127;
            SendMessageW(hwnd, HDM_GETITEMW, (WPARAM)i, (LPARAM)&hdi);

            RECT tr = ir;
            tr.left += 8;
            tr.right -= 6;
            DrawTextW(hdc, buf, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

            MoveToEx(hdc, ir.right - 1, rc.top + 3, NULL);
            LineTo(hdc, ir.right - 1, rc.bottom - 4);
        }

        SelectObject(hdc, old_font);
        SelectObject(hdc, old_pen);
        DeleteObject(pen);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return CallWindowProcW(g_np_hdr_orig_proc, hwnd, msg, wp, lp);
}

void* np_gui_table(void* wh, int64_t x, int64_t y, int64_t width, int64_t height, const char* cols_pipe) {
    NpGuiWindow* w = (NpGuiWindow*)wh;
    HWND h = CreateWindowExW(0, WC_LISTVIEWW, L"",
                             WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL,
                             (int)x, (int)y, (int)width, (int)height,
                             w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    ListView_SetExtendedListViewStyle(h, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
    np_gui_apply_font(w, h);
    HWND hdr = ListView_GetHeader(h);
    if (hdr) {
        WNDPROC prev = (WNDPROC)SetWindowLongPtrW(hdr, GWLP_WNDPROC, (LONG_PTR)np_gui_header_proc);
        if (!g_np_hdr_orig_proc) g_np_hdr_orig_proc = prev;
    }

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
    HWND h = CreateWindowExW(0, WC_TREEVIEWW, L"",
                             WS_CHILD | WS_VISIBLE | TVS_HASLINES | TVS_HASBUTTONS | TVS_LINESATROOT | TVS_SHOWSELALWAYS,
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

void np_gui_fill_below(void* wh, void* ch, int64_t top_px) {
    if (!wh || !ch) return;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    HWND ctrl = (HWND)ch;
    RECT crc;
    GetClientRect(w->hwnd, &crc);
    int cw = crc.right - crc.left;
    int chh = crc.bottom - crc.top;
    int top = (int)(top_px > 0 ? top_px : 0);
    int h = chh - top;
    if (cw < 10) cw = 10;
    if (h < 10) h = 10;
    SetWindowPos(ctrl, NULL, 0, top, cw, h, SWP_NOZORDER | SWP_NOACTIVATE);
    NpGuiAnchorEntry* a = (NpGuiAnchorEntry*)calloc(1, sizeof(NpGuiAnchorEntry));
    a->hwnd = ctrl;
    a->x = 0;
    a->y = top;
    a->w = cw;
    a->h = h;
    a->init_cw = cw;
    a->init_ch = chh;
    a->flags = 1 | 2 | 4 | 8;
    a->next = w->anchors;
    w->anchors = a;
}

void np_gui_table_set_col_width(void* th, int64_t col, int64_t width) {
    if (!th || col < 0 || width <= 0) return;
    ListView_SetColumnWidth((HWND)th, (int)col, (int)width);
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

/* ---- Procedural 16x16 32-bit Premultiplied ARGB Action Bitmaps ---- */
typedef struct NpIconCacheEntry {
    char name[32];
    HBITMAP hbmp;
} NpIconCacheEntry;

static NpIconCacheEntry g_np_icon_cache[48];
static int g_np_icon_cache_len = 0;

static inline uint32_t np_px_argb(uint8_t a, uint8_t r, uint8_t g, uint8_t b) {
    uint32_t pr = ((uint32_t)r * a + 127) / 255;
    uint32_t pg = ((uint32_t)g * a + 127) / 255;
    uint32_t pb = ((uint32_t)b * a + 127) / 255;
    return ((uint32_t)a << 24) | (pr << 16) | (pg << 8) | pb;
}

static void np_ic_pt(uint32_t* px, int x, int y, uint32_t c) {
    if (x >= 0 && x < 16 && y >= 0 && y < 16) px[y * 16 + x] = c;
}

static void np_ic_rect(uint32_t* px, int x0, int y0, int x1, int y1, uint32_t c) {
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x)
            np_ic_pt(px, x, y, c);
}

static void np_ic_box(uint32_t* px, int x0, int y0, int x1, int y1, uint32_t c) {
    for (int x = x0; x <= x1; ++x) { np_ic_pt(px, x, y0, c); np_ic_pt(px, x, y1, c); }
    for (int y = y0; y <= y1; ++y) { np_ic_pt(px, x0, y, c); np_ic_pt(px, x1, y, c); }
}

static void np_ic_line(uint32_t* px, int x0, int y0, int x1, int y1, uint32_t c) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        np_ic_pt(px, x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static void np_ic_disk(uint32_t* px, int cx, int cy, int r, uint32_t c) {
    for (int y = cy - r; y <= cy + r; ++y)
        for (int x = cx - r; x <= cx + r; ++x)
            if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r)
                np_ic_pt(px, x, y, c);
}

void* np_gui_action_bitmap(const char* name) {
    if (!name || !name[0]) return NULL;
    for (int i = 0; i < g_np_icon_cache_len; ++i) {
        if (_stricmp(g_np_icon_cache[i].name, name) == 0) return (void*)g_np_icon_cache[i].hbmp;
    }
    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = 16;
    bi.bmiHeader.biHeight = -16; /* top-down */
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = NULL;
    HBITMAP hbmp = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!hbmp || !bits) return NULL;
    uint32_t* px = (uint32_t*)bits;
    memset(px, 0, 16 * 16 * sizeof(uint32_t));

    uint32_t c_white  = np_px_argb(255, 226, 232, 240);
    uint32_t c_slate  = np_px_argb(255, 148, 163, 184);
    uint32_t c_green  = np_px_argb(255,  34, 197,  94);
    uint32_t c_red    = np_px_argb(255, 239,  68,  68);
    uint32_t c_coral  = np_px_argb(255, 248, 113, 113);
    uint32_t c_blue   = np_px_argb(255,  59, 130, 246);
    uint32_t c_sky    = np_px_argb(255,  56, 189, 248);
    uint32_t c_amber  = np_px_argb(255, 245, 158,  11);
    uint32_t c_gold   = np_px_argb(255, 234, 179,   8);
    uint32_t c_violet = np_px_argb(255, 167, 139, 250);
    uint32_t c_teal   = np_px_argb(255,  20, 184, 166);

    if (_stricmp(name, "new") == 0) {
        np_ic_box(px, 3, 2, 11, 13, c_white);
        np_ic_rect(px, 9, 2, 11, 4, 0);
        np_ic_line(px, 8, 2, 11, 5, c_white);
        np_ic_line(px, 8, 5, 11, 5, c_white);
        np_ic_line(px, 8, 2, 8, 5, c_white);
        /* green plus badge */
        np_ic_rect(px, 11, 9, 12, 14, c_green);
        np_ic_rect(px, 9, 11, 14, 12, c_green);
    } else if (_stricmp(name, "open") == 0 || _stricmp(name, "folder") == 0) {
        np_ic_rect(px, 2, 3, 7, 5, c_gold);
        np_ic_rect(px, 2, 5, 13, 12, c_gold);
        np_ic_rect(px, 3, 6, 12, 11, np_px_argb(255, 250, 204, 21));
        np_ic_line(px, 2, 12, 13, 12, c_amber);
    } else if (_stricmp(name, "save") == 0) {
        np_ic_rect(px, 2, 2, 13, 13, c_blue);
        np_ic_pt(px, 13, 2, 0);
        np_ic_rect(px, 4, 2, 10, 6, c_white);
        np_ic_rect(px, 8, 3, 9, 5, c_blue);
        np_ic_rect(px, 4, 9, 11, 13, c_white);
        np_ic_line(px, 5, 10, 10, 10, c_slate);
        np_ic_line(px, 5, 12, 10, 12, c_slate);
    } else if (_stricmp(name, "close") == 0) {
        np_ic_line(px, 4, 4, 11, 11, c_coral);
        np_ic_line(px, 5, 4, 11, 10, c_coral);
        np_ic_line(px, 4, 5, 10, 11, c_coral);
        np_ic_line(px, 11, 4, 4, 11, c_coral);
        np_ic_line(px, 10, 4, 4, 10, c_coral);
        np_ic_line(px, 11, 5, 5, 11, c_coral);
    } else if (_stricmp(name, "check") == 0) {
        np_ic_line(px, 2, 8, 6, 12, c_green);
        np_ic_line(px, 3, 8, 6, 11, c_green);
        np_ic_line(px, 6, 12, 13, 4, c_green);
        np_ic_line(px, 6, 11, 12, 4, c_green);
    } else if (_stricmp(name, "format") == 0) {
        np_ic_rect(px, 2, 3, 13, 4, c_violet);
        np_ic_rect(px, 5, 6, 13, 7, c_sky);
        np_ic_rect(px, 5, 9, 11, 10, c_sky);
        np_ic_rect(px, 2, 12, 12, 13, c_violet);
    } else if (_stricmp(name, "build") == 0) {
        /* hammer head + handle */
        np_ic_rect(px, 3, 2, 10, 5, c_amber);
        np_ic_rect(px, 10, 3, 12, 5, c_gold);
        np_ic_line(px, 7, 6, 12, 13, c_slate);
        np_ic_line(px, 8, 6, 13, 13, c_white);
        np_ic_line(px, 6, 6, 11, 13, c_slate);
    } else if (_stricmp(name, "run") == 0) {
        for (int i = 0; i <= 5; ++i) {
            np_ic_line(px, 4 + i, 2 + i, 4 + i, 13 - i, c_green);
            np_ic_line(px, 4 + i + 1, 2 + i, 4 + i + 1, 13 - i, c_green);
        }
    } else if (_stricmp(name, "stop") == 0) {
        np_ic_rect(px, 3, 3, 12, 12, c_red);
    } else if (_stricmp(name, "test") == 0) {
        /* beaker/flask */
        np_ic_rect(px, 5, 2, 10, 3, c_white);
        np_ic_line(px, 6, 3, 6, 6, c_white);
        np_ic_line(px, 9, 3, 9, 6, c_white);
        np_ic_line(px, 6, 6, 3, 13, c_white);
        np_ic_line(px, 9, 6, 12, 13, c_white);
        np_ic_line(px, 3, 13, 12, 13, c_white);
        np_ic_rect(px, 5, 9, 10, 12, c_teal);
        np_ic_rect(px, 4, 11, 11, 12, c_sky);
    } else if (_stricmp(name, "debug") == 0) {
        /* bug/play hybrid: green triangle + amber badge */
        for (int i = 0; i <= 4; ++i) {
            np_ic_line(px, 2 + i, 3 + i, 2 + i, 12 - i, c_green);
            np_ic_line(px, 3 + i, 3 + i, 3 + i, 12 - i, c_green);
        }
        np_ic_disk(px, 11, 11, 3, c_amber);
        np_ic_pt(px, 11, 11, c_red);
    } else if (_stricmp(name, "continue") == 0) {
        np_ic_rect(px, 2, 3, 4, 12, c_green);
        for (int i = 0; i <= 4; ++i) {
            np_ic_line(px, 7 + i, 3 + i, 7 + i, 12 - i, c_green);
            np_ic_line(px, 8 + i, 3 + i, 8 + i, 12 - i, c_green);
        }
    } else if (_stricmp(name, "step_over") == 0) {
        /* curved arc over dot */
        np_ic_line(px, 3, 8, 5, 4, c_sky);
        np_ic_line(px, 5, 4, 10, 4, c_sky);
        np_ic_line(px, 10, 4, 12, 8, c_sky);
        np_ic_line(px, 3, 9, 5, 5, c_sky);
        np_ic_line(px, 5, 5, 10, 5, c_sky);
        np_ic_line(px, 10, 5, 12, 9, c_sky);
        np_ic_rect(px, 10, 7, 13, 9, c_sky);
        np_ic_disk(px, 8, 12, 2, c_white);
    } else if (_stricmp(name, "step_into") == 0) {
        np_ic_rect(px, 7, 2, 8, 9, c_sky);
        np_ic_line(px, 4, 7, 7, 10, c_sky);
        np_ic_line(px, 11, 7, 8, 10, c_sky);
        np_ic_line(px, 5, 7, 7, 9, c_sky);
        np_ic_line(px, 10, 7, 8, 9, c_sky);
        np_ic_disk(px, 8, 13, 2, c_white);
    } else if (_stricmp(name, "step_out") == 0) {
        np_ic_rect(px, 7, 4, 8, 10, c_sky);
        np_ic_line(px, 4, 6, 7, 3, c_sky);
        np_ic_line(px, 11, 6, 8, 3, c_sky);
        np_ic_line(px, 5, 6, 7, 4, c_sky);
        np_ic_line(px, 10, 6, 8, 4, c_sky);
        np_ic_disk(px, 8, 13, 2, c_white);
    } else if (_stricmp(name, "breakpoint") == 0) {
        np_ic_disk(px, 8, 8, 5, c_red);
        np_ic_disk(px, 7, 7, 1, c_coral);
    } else if (_stricmp(name, "find") == 0) {
        for (int y = 2; y <= 10; ++y)
            for (int x = 2; x <= 10; ++x) {
                int d2 = (x - 6) * (x - 6) + (y - 6) * (y - 6);
                if (d2 >= 9 && d2 <= 18) np_ic_pt(px, x, y, c_sky);
            }
        np_ic_line(px, 9, 9, 13, 13, c_white);
        np_ic_line(px, 10, 9, 13, 12, c_white);
        np_ic_line(px, 9, 10, 12, 13, c_white);
    } else if (_stricmp(name, "refresh") == 0) {
        for (int y = 3; y <= 12; ++y)
            for (int x = 3; x <= 12; ++x) {
                int d2 = (x - 8) * (x - 8) + (y - 8) * (y - 8);
                if (d2 >= 13 && d2 <= 24 && !(x > 9 && y > 8)) np_ic_pt(px, x, y, c_sky);
            }
        np_ic_rect(px, 10, 3, 13, 6, c_sky);
    } else if (_stricmp(name, "clean") == 0) {
        np_ic_rect(px, 4, 3, 11, 4, c_amber);
        np_ic_box(px, 4, 5, 11, 13, c_slate);
        np_ic_line(px, 6, 7, 6, 11, c_slate);
        np_ic_line(px, 9, 7, 9, 11, c_slate);
    } else if (_stricmp(name, "docs") == 0) {
        np_ic_box(px, 3, 2, 12, 13, c_sky);
        np_ic_line(px, 5, 5, 10, 5, c_white);
        np_ic_line(px, 5, 8, 10, 8, c_white);
        np_ic_line(px, 5, 11, 8, 11, c_white);
    } else {
        /* default info/bullet dot */
        np_ic_disk(px, 8, 8, 4, c_sky);
        np_ic_rect(px, 7, 6, 8, 10, c_white);
    }

    if (g_np_icon_cache_len < 48) {
        int k = 0; for (; k < 31 && name[k]; ++k) g_np_icon_cache[g_np_icon_cache_len].name[k] = name[k];
        g_np_icon_cache[g_np_icon_cache_len].name[k] = '\0';
        g_np_icon_cache[g_np_icon_cache_len].hbmp = hbmp;
        g_np_icon_cache_len++;
    }
    return (void*)hbmp;
}

void np_gui_menu_add_item_icon(void* wh, void* popup, const char* label, const char* icon_name, void* fn_ptr) {
    if (!wh || !popup) return;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    int id = w->next_id++;
    NpGuiCmdEntry* e = (NpGuiCmdEntry*)calloc(1, sizeof(NpGuiCmdEntry));
    e->id = id;
    e->kind = 1;
    e->fn = (NpGuiClickFn)fn_ptr;
    const char* lbl = label ? label : "Item";
    int k = 0; for (; k < 127 && lbl[k]; ++k) e->menu_label[k] = lbl[k];
    e->menu_label[k] = '\0';
    e->menu_img_idx = np_gui_menu_icon_index(icon_name);
    e->next = w->cmds;
    w->cmds = e;
    AppendMenuW((HMENU)popup, MF_OWNERDRAW, (UINT_PTR)id, (LPCWSTR)e);
}

void np_gui_menu_add_item(void* wh, void* popup, const char* label, void* fn_ptr) {
    np_gui_menu_add_item_icon(wh, popup, label, NULL, fn_ptr);
}

void np_gui_menu_add_sep(void* popup) {
    if (!popup) return;
    AppendMenuW((HMENU)popup, MF_OWNERDRAW | MF_DISABLED, 0, (LPCWSTR)&g_np_menu_sep_entry);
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

int64_t np_gui_imagelist_add_bitmap(void* il, void* bmp) {
    if (!il || !bmp) return -1;
    return (int64_t)ImageList_Add((HIMAGELIST)il, (HBITMAP)bmp, NULL);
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
                              WS_CHILD | WS_VISIBLE | TBSTYLE_FLAT | TBSTYLE_LIST | CCS_TOP | CCS_NODIVIDER,
                              0, 0, 0, 0, w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    SendMessageW(tb, TB_BUTTONSTRUCTSIZE, (WPARAM)sizeof(TBBUTTON), 0);
    SendMessageW(tb, TB_SETPADDING, 0, MAKELPARAM(12, 6));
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

static WNDPROC g_np_sb_orig_proc = NULL;

static LRESULT CALLBACK np_gui_statusbar_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_SIZE) {
        LRESULT r = CallWindowProcW(g_np_sb_orig_proc, hwnd, msg, wp, lp);
        int cur_parts[8];
        int n = (int)SendMessageW(hwnd, SB_GETPARTS, 8, (LPARAM)cur_parts);
        if (n == 4) {
            RECT rc;
            GetClientRect(hwnd, &rc);
            int w = rc.right - rc.left;
            int p3 = w;
            int p2 = (w > 140) ? (w - 140) : (w * 3 / 4);
            int p1 = (w > 250) ? (w - 250) : (w / 2);
            int p0 = (w > 370) ? (w - 370) : (w / 4);
            int np[4] = { p0, p1, p2, -1 };
            (void)p3;
            SendMessageW(hwnd, SB_SETPARTS, 4, (LPARAM)np);
        }
        InvalidateRect(hwnd, NULL, TRUE);
        return r;
    }
    if (msg == WM_ERASEBKGND) {
        return 1;
    }
    if (msg == WM_PAINT && g_np_theme.br_bg) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        HBRUSH hbr = CreateSolidBrush(g_np_theme.header_bg);
        FillRect(hdc, &rc, hbr);
        DeleteObject(hbr);
        HPEN pen = CreatePen(PS_SOLID, 1, g_np_theme.border);
        HPEN old_pen = (HPEN)SelectObject(hdc, pen);
        MoveToEx(hdc, rc.left, rc.top, NULL);
        LineTo(hdc, rc.right, rc.top);
        HFONT hf = (HFONT)SendMessageW(hwnd, WM_GETFONT, 0, 0);
        if (!hf) hf = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        HFONT old_font = (HFONT)SelectObject(hdc, hf);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, g_np_theme.fg);
        int parts[8];
        int n = (int)SendMessageW(hwnd, SB_GETPARTS, 8, (LPARAM)parts);
        if (n < 1) n = 1;
        if (n > 8) n = 8;
        for (int i = 0; i < n; ++i) {
            RECT pr;
            if (!SendMessageW(hwnd, SB_GETRECT, (WPARAM)i, (LPARAM)&pr)) {
                pr = rc;
            }
            if (i > 0) {
                MoveToEx(hdc, pr.left, rc.top + 4, NULL);
                LineTo(hdc, pr.left, rc.bottom - 4);
            }
            wchar_t buf[256];
            buf[0] = L'\0';
            LRESULT len = SendMessageW(hwnd, SB_GETTEXTLENGTHW, (WPARAM)i, 0);
            if (LOWORD(len) < 255) {
                SendMessageW(hwnd, SB_GETTEXTW, (WPARAM)i, (LPARAM)buf);
            }
            RECT tr = pr;
            tr.left += 8;
            tr.right -= 6;
            tr.top += 1;
            UINT fmt = DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX;
            DrawTextW(hdc, buf, -1, &tr, fmt);
        }
        SelectObject(hdc, old_font);
        SelectObject(hdc, old_pen);
        DeleteObject(pen);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return CallWindowProcW(g_np_sb_orig_proc, hwnd, msg, wp, lp);
}

void* np_gui_statusbar_new(void* wh) {
    if (!wh) return NULL;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    HWND sb = CreateWindowExW(0, STATUSCLASSNAMEW, NULL,
                              WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
                              0, 0, 0, 0, w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    if (sb) {
        WNDPROC prev = (WNDPROC)SetWindowLongPtrW(sb, GWLP_WNDPROC, (LONG_PTR)np_gui_statusbar_proc);
        if (!g_np_sb_orig_proc) g_np_sb_orig_proc = prev;
    }
    w->statusbar = sb;
    return (void*)sb;
}

void np_gui_statusbar_set_text(void* sb, const char* text, int64_t part) {
    if (!sb) return;
    wchar_t* wt = np_gui_u8_to_w(text ? text : "");
    SendMessageW((HWND)sb, SB_SETTEXTW, (WPARAM)part, (LPARAM)wt);
    free(wt);
}

typedef struct NpImageView {
    HBITMAP hbmp;
    int img_w;
    int img_h;
} NpImageView;

static LRESULT CALLBACK np_gui_imageview_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpImageView* iv = (NpImageView*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        COLORREF bg_c = g_np_theme.br_surface ? g_np_theme.surface : RGB(30, 30, 30);
        COLORREF bd_c = g_np_theme.br_surface ? g_np_theme.border : RGB(80, 80, 80);
        HBRUSH hbr = CreateSolidBrush(bg_c);
        FillRect(hdc, &rc, hbr);
        DeleteObject(hbr);
        if (iv && iv->hbmp && iv->img_w > 0 && iv->img_h > 0) {
            int cw = (rc.right - rc.left) - 32;
            int ch = (rc.bottom - rc.top) - 32;
            if (cw < 16) cw = 16;
            if (ch < 16) ch = 16;
            int dw = iv->img_w;
            int dh = iv->img_h;
            if (dw > cw || dh > ch) {
                double sx = (double)cw / (double)dw;
                double sy = (double)ch / (double)dh;
                double s = sx < sy ? sx : sy;
                dw = (int)((double)dw * s);
                dh = (int)((double)dh * s);
                if (dw < 1) dw = 1;
                if (dh < 1) dh = 1;
            }
            int dx = (rc.right - rc.left - dw) / 2;
            int dy = (rc.bottom - rc.top - dh) / 2;
            HDC mdc = CreateCompatibleDC(hdc);
            HBITMAP oldb = (HBITMAP)SelectObject(mdc, iv->hbmp);
            SetStretchBltMode(hdc, HALFTONE);
            SetBrushOrgEx(hdc, 0, 0, NULL);
            StretchBlt(hdc, dx, dy, dw, dh, mdc, 0, 0, iv->img_w, iv->img_h, SRCCOPY);
            SelectObject(mdc, oldb);
            DeleteDC(mdc);
            HPEN pen = CreatePen(PS_SOLID, 1, bd_c);
            HPEN op = (HPEN)SelectObject(hdc, pen);
            HBRUSH ob = (HBRUSH)SelectObject(hdc, GetStockObject(NULL_BRUSH));
            Rectangle(hdc, dx - 1, dy - 1, dx + dw + 1, dy + dh + 1);
            SelectObject(hdc, ob);
            SelectObject(hdc, op);
            DeleteObject(pen);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_DESTROY) {
        if (iv) {
            if (iv->hbmp) DeleteObject(iv->hbmp);
            free(iv);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void* np_gui_image_view(void* wh, void* hbmp, int64_t img_w, int64_t img_h) {
    if (!wh) return NULL;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    static int cls_reg = 0;
    if (!cls_reg) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = np_gui_imageview_proc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
        wc.lpszClassName = L"NewPyImageView";
        wc.style = CS_HREDRAW | CS_VREDRAW;
        RegisterClassW(&wc);
        cls_reg = 1;
    }
    HWND h = CreateWindowExW(0, L"NewPyImageView", L"",
                             WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                             0, 0, 400, 300, w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    if (h) {
        NpImageView* iv = (NpImageView*)calloc(1, sizeof(NpImageView));
        iv->hbmp = (HBITMAP)hbmp;
        iv->img_w = (int)img_w;
        iv->img_h = (int)img_h;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)iv);
    }
    return (void*)h;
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
        case WM_ERASEBKGND:
            if (g_np_theme.br_bg) {
                RECT rc;
                GetClientRect(hwnd, &rc);
                FillRect((HDC)wp, &rc, g_np_theme.br_bg);
                return 1;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_CTLCOLOREDIT:
            if (g_np_theme.br_surface) {
                HDC hdc = (HDC)wp;
                SetTextColor(hdc, g_np_theme.fg);
                SetBkColor(hdc, g_np_theme.surface);
                return (LRESULT)g_np_theme.br_surface;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
            if (g_np_theme.br_bg) {
                HDC hdc = (HDC)wp;
                SetTextColor(hdc, g_np_theme.fg);
                SetBkColor(hdc, g_np_theme.bg);
                return (LRESULT)g_np_theme.br_bg;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);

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
                HBRUSH br = CreateSolidBrush(g_np_theme.header_bg);
                FillRect(hdc, &rc, br);
                DeleteObject(br);
                SetBkMode(hdc, TRANSPARENT);
                SetTextColor(hdc, g_np_theme.fg);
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
        case WM_RBUTTONUP:
            if (z && z->host) {
                int hit = np_gui_dock_hit_tab(z, (short)LOWORD(lp), (short)HIWORD(lp));
                if (hit >= 0) {
                    int pi = z->tab_panes[hit];
                    POINT pt;
                    GetCursorPos(&pt);
                    np_gui_ctx_show((void*)z->host, hwnd, pt, (int64_t)pi, "");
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

                HBRUSH bg = CreateSolidBrush(g_np_theme.header_bg);
                FillRect(hdc, &rc, bg);
                DeleteObject(bg);

                /* Subtle separator line along the edge touching content */
                HPEN sep = CreatePen(PS_SOLID, 1, g_np_theme.border);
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

                        HBRUSH tb = CreateSolidBrush(active ? g_np_theme.tab_active : g_np_theme.tab_inactive);
                        FillRect(hdc, &trc, tb);
                        DeleteObject(tb);

                        /* Accent bar on active tab */
                        if (active) {
                            RECT acc = is_top
                                ? (RECT){ trc.left, trc.top, trc.right, trc.top + 2 }
                                : (RECT){ trc.left, trc.bottom - 2, trc.right, trc.bottom };
                            HBRUSH ab = CreateSolidBrush(g_np_theme.accent);
                            FillRect(hdc, &acc, ab);
                            DeleteObject(ab);
                        }

                        /* Tab border */
                        HPEN bpen = CreatePen(PS_SOLID, 1, g_np_theme.border);
                        HPEN op = (HPEN)SelectObject(hdc, bpen);
                        MoveToEx(hdc, trc.left, trc.top, NULL);
                        LineTo(hdc, trc.left, trc.bottom - 1);
                        MoveToEx(hdc, trc.right - 1, trc.top, NULL);
                        LineTo(hdc, trc.right - 1, trc.bottom - 1);
                        SelectObject(hdc, op);
                        DeleteObject(bpen);

                        SetTextColor(hdc, active ? g_np_theme.fg : g_np_theme.fg_muted);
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
            FillRect(hdc, &ps.rcPaint, g_np_theme.br_bg ? g_np_theme.br_bg : (HBRUSH)(COLOR_3DFACE + 1));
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
    NpGuiDockPane* p = dh->panes[idx];
    free(p->title);
    p->title = _strdup(title ? title : "");
    if (p->side >= 0 && p->side < 5) {
        NpGuiDockZone* z = &dh->zones[p->side];
        if (z->header && IsWindow(z->header)) {
            InvalidateRect(z->header, NULL, TRUE);
            UpdateWindow(z->header);
        }
        if (z->tabbar && IsWindow(z->tabbar)) {
            InvalidateRect(z->tabbar, NULL, TRUE);
            UpdateWindow(z->tabbar);
        }
    }
    if (p->floating && p->float_win && IsWindow(p->float_win)) {
        wchar_t* wt = np_gui_u8_to_w(p->title);
        SetWindowTextW(p->float_win, wt);
        free(wt);
    }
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

typedef struct NpInputSubmitEntry {
    HWND hwnd;
    WNDPROC orig_proc;
    NpGuiClickFn fn;
    NpGuiClickFn key_fn;
    struct NpInputSubmitEntry* next;
} NpInputSubmitEntry;

static NpInputSubmitEntry* g_input_submit_list = NULL;

static LRESULT CALLBACK np_gui_input_submit_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpInputSubmitEntry* e = g_input_submit_list;
    while (e && e->hwnd != hwnd) e = e->next;
    WNDPROC orig = e ? e->orig_proc : DefWindowProcW;
    if (msg == WM_KEYDOWN && wp == VK_RETURN) {
        if (e && e->fn) e->fn(0);
        return 0;
    }
    if (msg == WM_KEYDOWN && (wp == VK_UP || wp == VK_DOWN || wp == VK_ESCAPE)) {
        if (e && e->key_fn) {
            e->key_fn((int64_t)wp);
            if (wp == VK_UP || wp == VK_DOWN) {
                SendMessageW(hwnd, EM_SETSEL, (WPARAM)0x7FFFFFFF, (LPARAM)0x7FFFFFFF);
            }
            return 0;
        }
    }
    if (msg == WM_CHAR && (wp == L'\r' || wp == L'\n')) {
        return 0;
    }
    if (msg == WM_NCDESTROY && e) {
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)orig);
        NpInputSubmitEntry** pp = &g_input_submit_list;
        while (*pp) {
            if (*pp == e) {
                *pp = e->next;
                free(e);
                break;
            }
            pp = &(*pp)->next;
        }
    }
    return CallWindowProcW(orig, hwnd, msg, wp, lp);
}

static NpInputSubmitEntry* np_gui_ensure_input_subclass(HWND h) {
    NpInputSubmitEntry* e = g_input_submit_list;
    while (e) {
        if (e->hwnd == h) return e;
        e = e->next;
    }
    e = (NpInputSubmitEntry*)calloc(1, sizeof(NpInputSubmitEntry));
    if (!e) return NULL;
    e->hwnd = h;
    e->orig_proc = (WNDPROC)SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)np_gui_input_submit_proc);
    e->next = g_input_submit_list;
    g_input_submit_list = e;
    return e;
}

void np_gui_input_on_submit(void* ctrl, void* fn) {
    if (!ctrl) return;
    NpInputSubmitEntry* e = np_gui_ensure_input_subclass((HWND)ctrl);
    if (e) e->fn = (NpGuiClickFn)fn;
}

void np_gui_input_on_key(void* ctrl, void* fn) {
    if (!ctrl) return;
    NpInputSubmitEntry* e = np_gui_ensure_input_subclass((HWND)ctrl);
    if (e) e->key_fn = (NpGuiClickFn)fn;
}

void np_gui_input_move_caret_end(void* ctrl) {
    if (!ctrl) return;
    SendMessageW((HWND)ctrl, EM_SETSEL, (WPARAM)0x7FFFFFFF, (LPARAM)0x7FFFFFFF);
}

void np_gui_input_select_all(void* ctrl) {
    if (!ctrl) return;
    SendMessageW((HWND)ctrl, EM_SETSEL, 0, (LPARAM)-1);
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
    NpGuiCmdEntry* e = (NpGuiCmdEntry*)calloc(1, sizeof(NpGuiCmdEntry));
    e->kind = 9;
    const char* lbl = label ? label : "";
    int k = 0; for (; k < 127 && lbl[k]; ++k) e->menu_label[k] = lbl[k];
    e->menu_label[k] = '\0';
    e->menu_img_idx = np_gui_menu_icon_index("folder");
    AppendMenuW((HMENU)parent_hmenu, MF_POPUP | MF_OWNERDRAW, (UINT_PTR)sub, (LPCWSTR)e);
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
void np_gui_fill_below(void* w, void* c, int64_t t) { (void)w;(void)c;(void)t; }
void np_gui_table_set_col_width(void* t, int64_t c, int64_t w) { (void)t;(void)c;(void)w; }
void np_gui_ctx_add_item(void* k, const char* l, void* c, int64_t s) { (void)k;(void)l;(void)c;(void)s; }
void np_gui_ctx_add_sep(void* k) { (void)k; }
void np_gui_ctx_clear(void* k) { (void)k; }
void np_gui_set_theme(void* w, const char* n) { (void)w;(void)n; }
void np_gui_set_mono_font(void* c, int64_t s) { (void)c;(void)s; }
void np_gui_textarea_scroll_end(void* c) { (void)c; }
void np_gui_statusbar_set_parts(void* s, int64_t a, int64_t b, int64_t c) { (void)s;(void)a;(void)b;(void)c; }
void* np_gui_menu_add_popup(void* w, const char* t) { (void)w;(void)t; return NULL; }
void* np_gui_action_bitmap(const char* n) { (void)n; return NULL; }
void np_gui_menu_add_item_icon(void* w, void* p, const char* l, const char* ic, void* f) { (void)w;(void)p;(void)l;(void)ic;(void)f; }
int64_t np_gui_imagelist_add_bitmap(void* il, void* b) { (void)il;(void)b; return -1; }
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
void* np_gui_image_view(void* w, void* h, int64_t iw, int64_t ih) { (void)w;(void)h;(void)iw;(void)ih; return NULL; }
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
void np_gui_input_on_submit(void* c, void* f) { (void)c;(void)f; }
void np_gui_input_on_key(void* c, void* f) { (void)c;(void)f; }
void np_gui_input_move_caret_end(void* c) { (void)c; }
void np_gui_input_select_all(void* c) { (void)c; }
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
