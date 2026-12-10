/* =========================================================================
 * NewPy Runtime: Pure Native Win32 GUI (Milestone 22 — std/gui)
 * Zero WebView2 dependency — uses only Win32 user32/gdi32/comctl32.
 * ========================================================================= */

#include "newpy_gui_internal.h"

char* np_gui_strdup_gc(const char* s) {
    if (!s) s = "";
    size_t n = strlen(s);
    char* out = (char*)np_alloc((int64_t)(n + 1));
    if (n > 0) memcpy(out, s, n);
    out[n] = '\0';
    return out;
}

#define NP_GUI_TOKEN_BLOCK_SIZE 4096

typedef struct NpGuiTokenBlock {
    int64_t base_id;
    struct NpGuiTokenBlock* next;
    uint8_t slots[NP_GUI_TOKEN_BLOCK_SIZE];
} NpGuiTokenBlock;

typedef struct NpGuiTokenPool {
    NpGuiTokenBlock* head;
    NpGuiTokenBlock* tail;
    int64_t block_count;
} NpGuiTokenPool;

static NpGuiClosureDispatchFn g_gui_closure_dispatch = NULL;
static NpGuiCloseClosureDispatchFn g_gui_close_dispatch = NULL;
static NpGuiResizeClosureDispatchFn g_gui_resize_dispatch = NULL;
static NpGuiStrClosureDispatchFn g_gui_str_dispatch = NULL;
static NpGuiIntClosureDispatchFn g_gui_int_dispatch = NULL;
static NpGuiInt2ClosureDispatchFn g_gui_int2_dispatch = NULL;
static NpGuiInt3ClosureDispatchFn g_gui_int3_dispatch = NULL;
static NpGuiDestroyDispatchFn g_gui_destroy_dispatch = NULL;
static NpGuiClosureDispatchFn g_gui_post_dispatch = NULL;

static NpGuiTokenPool g_gui_void_pool = {NULL, NULL, 0};
static NpGuiTokenPool g_gui_close_pool = {NULL, NULL, 0};
static NpGuiTokenPool g_gui_resize_pool = {NULL, NULL, 0};
static NpGuiTokenPool g_gui_str_pool = {NULL, NULL, 0};
static NpGuiTokenPool g_gui_int_pool = {NULL, NULL, 0};
static NpGuiTokenPool g_gui_int2_pool = {NULL, NULL, 0};
static NpGuiTokenPool g_gui_int3_pool = {NULL, NULL, 0};

static void* np_gui_token_pool_make(NpGuiTokenPool* pool, int64_t id) {
    if (id < 0) return NULL;
    int64_t block_idx = id / NP_GUI_TOKEN_BLOCK_SIZE;
    int64_t offset = id % NP_GUI_TOKEN_BLOCK_SIZE;
    while (pool->block_count <= block_idx) {
        NpGuiTokenBlock* b = (NpGuiTokenBlock*)calloc(1, sizeof(NpGuiTokenBlock));
        if (!b) return NULL;
        b->base_id = pool->block_count * NP_GUI_TOKEN_BLOCK_SIZE;
        if (!pool->head) {
            pool->head = pool->tail = b;
        } else {
            pool->tail->next = b;
            pool->tail = b;
        }
        pool->block_count++;
    }
    NpGuiTokenBlock* cur = pool->head;
    for (int64_t i = 0; i < block_idx && cur; ++i) cur = cur->next;
    return cur ? (void*)&cur->slots[offset] : NULL;
}

static int np_gui_token_pool_lookup(const NpGuiTokenPool* pool, void* cb, int64_t* out_id) {
    if (!cb) return 0;
    uintptr_t p = (uintptr_t)cb;
    for (NpGuiTokenBlock* b = pool->head; b; b = b->next) {
        uintptr_t lo = (uintptr_t)b->slots;
        uintptr_t hi = lo + NP_GUI_TOKEN_BLOCK_SIZE;
        if (p >= lo && p < hi) {
            if (out_id) *out_id = b->base_id + (int64_t)(p - lo);
            return 1;
        }
    }
    return 0;
}

void np_gui_set_closure_dispatcher(void* dispatch_fn) {
    g_gui_closure_dispatch = (NpGuiClosureDispatchFn)dispatch_fn;
}

void* np_gui_make_closure_token(int64_t id) {
    return np_gui_token_pool_make(&g_gui_void_pool, id);
}

void np_gui_set_close_closure_dispatcher(void* dispatch_fn) {
    g_gui_close_dispatch = (NpGuiCloseClosureDispatchFn)dispatch_fn;
}

void* np_gui_make_close_closure_token(int64_t id) {
    return np_gui_token_pool_make(&g_gui_close_pool, id);
}

void np_gui_set_resize_closure_dispatcher(void* dispatch_fn) {
    g_gui_resize_dispatch = (NpGuiResizeClosureDispatchFn)dispatch_fn;
}

void np_gui_set_destroy_dispatcher(void* dispatch_fn) {
    g_gui_destroy_dispatch = (NpGuiDestroyDispatchFn)dispatch_fn;
}

void np_gui_set_post_dispatcher(void* dispatch_fn) {
    g_gui_post_dispatch = (NpGuiClosureDispatchFn)dispatch_fn;
}

void* np_gui_make_resize_closure_token(int64_t id) {
    return np_gui_token_pool_make(&g_gui_resize_pool, id);
}

void np_gui_set_str_closure_dispatcher(void* dispatch_fn) {
    g_gui_str_dispatch = (NpGuiStrClosureDispatchFn)dispatch_fn;
}

void* np_gui_make_str_closure_token(int64_t id) {
    return np_gui_token_pool_make(&g_gui_str_pool, id);
}

void np_gui_set_int_closure_dispatcher(void* dispatch_fn) {
    g_gui_int_dispatch = (NpGuiIntClosureDispatchFn)dispatch_fn;
}

void* np_gui_make_int_closure_token(int64_t id) {
    return np_gui_token_pool_make(&g_gui_int_pool, id);
}

void np_gui_set_int2_closure_dispatcher(void* dispatch_fn) {
    g_gui_int2_dispatch = (NpGuiInt2ClosureDispatchFn)dispatch_fn;
}

void* np_gui_make_int2_closure_token(int64_t id) {
    return np_gui_token_pool_make(&g_gui_int2_pool, id);
}

void np_gui_set_int3_closure_dispatcher(void* dispatch_fn) {
    g_gui_int3_dispatch = (NpGuiInt3ClosureDispatchFn)dispatch_fn;
}

void* np_gui_make_int3_closure_token(int64_t id) {
    return np_gui_token_pool_make(&g_gui_int3_pool, id);
}

int np_gui_dispatch_if_token(void* cb) {
    int64_t id = 0;
    if (np_gui_token_pool_lookup(&g_gui_void_pool, cb, &id)) {
        if (g_gui_closure_dispatch) g_gui_closure_dispatch(id);
        return 1;
    }
    return 0;
}

void np_gui_invoke_void_cb(void* cb) {
    if (!cb) return;
    if (np_gui_dispatch_if_token(cb)) return;
    ((void (*)(void))cb)();
}

void np_gui_invoke_int_cb(void* cb, int64_t arg) {
    if (!cb) return;
    int64_t id = 0;
    if (np_gui_token_pool_lookup(&g_gui_int_pool, cb, &id)) {
        if (g_gui_int_dispatch) g_gui_int_dispatch(id, arg);
        return;
    }
    if (np_gui_dispatch_if_token(cb)) return;
    ((void (*)(int64_t))cb)(arg);
}

void np_gui_invoke_click_cb(void* cb, int64_t arg) {
    np_gui_invoke_int_cb(cb, arg);
}

void np_gui_invoke_int2_cb(void* cb, int64_t a, int64_t b) {
    if (!cb) return;
    int64_t id = 0;
    if (np_gui_token_pool_lookup(&g_gui_int2_pool, cb, &id)) {
        if (g_gui_int2_dispatch) g_gui_int2_dispatch(id, a, b);
        return;
    }
    if (np_gui_dispatch_if_token(cb)) return;
    ((void (*)(int64_t, int64_t))cb)(a, b);
}

void np_gui_invoke_int3_cb(void* cb, int64_t a, int64_t b, int64_t c) {
    if (!cb) return;
    int64_t id = 0;
    if (np_gui_token_pool_lookup(&g_gui_int3_pool, cb, &id)) {
        if (g_gui_int3_dispatch) g_gui_int3_dispatch(id, a, b, c);
        return;
    }
    if (np_gui_dispatch_if_token(cb)) return;
    ((void (*)(int64_t, int64_t, int64_t))cb)(a, b, c);
}

void np_gui_invoke_str_cb(void* cb, const char* arg) {
    if (!cb) return;
    int64_t id = 0;
    if (np_gui_token_pool_lookup(&g_gui_str_pool, cb, &id)) {
        if (g_gui_str_dispatch) g_gui_str_dispatch(id, arg ? arg : "");
        return;
    }
    if (np_gui_dispatch_if_token(cb)) return;
    ((void (*)(const char*))cb)(arg);
}

int64_t np_gui_invoke_close_cb(void* cb) {
    if (!cb) return 1;
    int64_t id = 0;
    if (np_gui_token_pool_lookup(&g_gui_close_pool, cb, &id)) {
        return g_gui_close_dispatch ? g_gui_close_dispatch(id) : 1;
    }
    if (np_gui_dispatch_if_token(cb)) return 1;
    return ((int64_t (*)(void))cb)();
}

void np_gui_invoke_resize_cb(void* cb, int64_t w, int64_t h) {
    if (!cb) return;
    int64_t id = 0;
    if (np_gui_token_pool_lookup(&g_gui_resize_pool, cb, &id)) {
        if (g_gui_resize_dispatch) g_gui_resize_dispatch(id, w, h);
        return;
    }
    if (np_gui_dispatch_if_token(cb)) return;
    ((void (*)(int64_t, int64_t))cb)(w, h);
}

#ifdef _WIN32
#define NP_GUI_WM_POST_FN (WM_APP + 0x41)
#define NP_GUI_WM_TRAY (WM_APP + 0x42)
#define NP_GUI_WM_DESTROY_MODAL (WM_APP + 0x43)
#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

static CRITICAL_SECTION g_gui_post_cs;
static volatile LONG g_gui_post_cs_state = 0;

static void np_gui_post_ensure_cs(void) {
    if (g_gui_post_cs_state == 2) return;
    if (InterlockedCompareExchange(&g_gui_post_cs_state, 1, 0) == 0) {
        InitializeCriticalSection(&g_gui_post_cs);
        InterlockedExchange(&g_gui_post_cs_state, 2);
    } else {
        while (g_gui_post_cs_state != 2) Sleep(0);
    }
}

void np_gui_post_lock(void) {
    np_gui_post_ensure_cs();
    EnterCriticalSection(&g_gui_post_cs);
}

void np_gui_post_unlock(void) {
    LeaveCriticalSection(&g_gui_post_cs);
}

void* np_gui_window_root(void* wh) {
    if (!wh) return NULL;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    return w->root ? (void*)w->root : (void*)w;
}

int64_t np_gui_window_client_rect(void* wh, int64_t which) {
    if (!wh) return 0;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    RECT rc = {0, 0, 0, 0};
    if (!w->hwnd || !GetClientRect(w->hwnd, &rc)) return 0;
    return (which == 0) ? (int64_t)(rc.right - rc.left) : (int64_t)(rc.bottom - rc.top);
}

int64_t np_gui_window_post(void* wh, int64_t slot) {
    if (!wh) return 0;
    NpGuiWindow* w = ((NpGuiWindow*)wh)->root ? ((NpGuiWindow*)wh)->root : (NpGuiWindow*)wh;
    if (!w->hwnd || w->modal_deferred_destroy) return 0;
    return PostMessageW(w->hwnd, NP_GUI_WM_POST_FN, (WPARAM)slot, 0) ? 1 : 0;
}

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

wchar_t* np_gui_u8_to_w(const char* s) {
    if (!s) s = "";
    int needed = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (needed <= 0) needed = 1;
    wchar_t* w = (wchar_t*)calloc((size_t)needed, sizeof(wchar_t));
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, needed);
    return w;
}

char* np_gui_w_to_u8_gc(const wchar_t* w) {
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
    icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_TREEVIEW_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES | ICC_DATE_CLASSES | ICC_UPDOWN_CLASS | ICC_LINK_CLASS;
    InitCommonControlsEx(&icc);
}

NpGuiTheme g_np_theme = {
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
    } else if (_wcsicmp(cls, L"msctls_trackbar32") == 0 ||
               _wcsicmp(cls, L"ListBox") == 0 ||
               _wcsicmp(cls, L"msctls_updown32") == 0 ||
               _wcsicmp(cls, L"SysLink") == 0) {
        if (swt) swt(ch, ux, NULL);
    }
    RedrawWindow(ch, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME);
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

int np_gui_ctx_show(void* key, HWND owner, POINT pt, int64_t int_arg, const char* str_arg) {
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
                np_gui_invoke_str_cb(it->cb, np_strdup_gc(str_arg ? str_arg : ""));
            } else {
                np_gui_invoke_click_cb(it->cb, int_arg);
            }
        }
    }
    return 1;
}

typedef struct NpGuiTabs {
    NpGuiWindow* root;
    HWND hwnd;
    int count;
    NpGuiWindow* pages[32];
    NpGuiClickFn on_change;
    int hover_idx;
    int tracking_leave;
} NpGuiTabs;

void* np_gui_ctrl_owner_window(void* ctrl_hwnd) {
    if (!ctrl_hwnd) return NULL;
    HWND root = GetAncestor((HWND)ctrl_hwnd, GA_ROOT);
    if (!root) return NULL;
    wchar_t cls[48];
    cls[0] = L'\0';
    if (GetClassNameW(root, cls, 47) > 0 && wcscmp(cls, L"NewPyNativeGuiWindow") == 0) {
        return (void*)GetWindowLongPtrW(root, GWLP_USERDATA);
    }
    return NULL;
}

void np_gui_ctrl_on_change(void* ctrl_hwnd, void* fn_ptr) {
    if (!ctrl_hwnd) return;
    NpGuiWindow* root = (NpGuiWindow*)np_gui_ctrl_owner_window(ctrl_hwnd);
    if (!root) return;
    wchar_t cls[32];
    cls[0] = L'\0';
    GetClassNameW((HWND)ctrl_hwnd, cls, 31);
    int expected_code = -1;
    if (_wcsicmp(cls, L"Button") == 0) expected_code = BN_CLICKED;
    else if (_wcsicmp(cls, L"Edit") == 0) expected_code = EN_CHANGE;
    else if (_wcsicmp(cls, L"ComboBox") == 0) expected_code = CBN_SELCHANGE;
    else if (_wcsicmp(cls, L"ListBox") == 0) expected_code = LBN_SELCHANGE;
    else return;
    for (NpGuiCmdEntry* e = root->cmds; e; e = e->next) {
        if (e->kind == 10 && e->hwnd == (HWND)ctrl_hwnd) {
            e->code = expected_code;
            e->fn = (NpGuiClickFn)fn_ptr;
            return;
        }
    }
    NpGuiCmdEntry* e = (NpGuiCmdEntry*)calloc(1, sizeof(NpGuiCmdEntry));
    e->kind = 10;
    e->hwnd = (HWND)ctrl_hwnd;
    e->code = expected_code;
    e->fn = (NpGuiClickFn)fn_ptr;
    e->next = root->cmds;
    root->cmds = e;
}

typedef struct NpGuiTrayIcon {
    int active;
    UINT uid;
    HWND owner_hwnd;
    HMENU menu;
    NpGuiClickFn on_click;
} NpGuiTrayIcon;

static NpGuiTrayIcon g_tray_icons[16];
static UINT g_tray_next_uid = 1001;

static void np_gui_tray_remove_for_window(NpGuiWindow* w) {
    if (!w || !w->hwnd) return;
    for (int i = 0; i < 16; ++i) {
        if (g_tray_icons[i].active && g_tray_icons[i].owner_hwnd == w->hwnd) {
            NOTIFYICONDATAW nid;
            memset(&nid, 0, sizeof(nid));
            nid.cbSize = sizeof(nid);
            nid.hWnd = w->hwnd;
            nid.uID = g_tray_icons[i].uid;
            Shell_NotifyIconW(NIM_DELETE, &nid);
            g_tray_icons[i].active = 0;
        }
    }
}

void np_gui_table_sort(void* th, int64_t col, int64_t ascending);

static LRESULT CALLBACK np_gui_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpGuiWindow* w = (NpGuiWindow*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_COMMAND:
            if (w && !w->modal_deferred_destroy) {
                int id = LOWORD(wp);
                int code = HIWORD(wp);
                HWND ctrl = (HWND)lp;
                for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
                    if (e->kind == 10 && e->hwnd == ctrl && e->code == code && e->fn) {
                        int64_t arg = 0;
                        if (code == BN_CLICKED) arg = (SendMessageW(ctrl, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
                        else if (code == CBN_SELCHANGE) arg = (int64_t)SendMessageW(ctrl, CB_GETCURSEL, 0, 0);
                        else if (code == LBN_SELCHANGE) arg = (int64_t)SendMessageW(ctrl, LB_GETCURSEL, 0, 0);
                        np_gui_invoke_click_cb((void*)e->fn, arg);
                        return 0;
                    }
                    if (e->kind == 14 && e->hwnd == ctrl && code == LBN_DBLCLK && e->fn) {
                        np_gui_invoke_click_cb((void*)e->fn, (int64_t)SendMessageW(ctrl, LB_GETCURSEL, 0, 0));
                        return 0;
                    }
                    if (e->kind == 15 && e->hwnd == ctrl && code == STN_CLICKED && e->sfn) {
                        wchar_t buf[256];
                        buf[0] = L'\0';
                        GetWindowTextW(ctrl, buf, 255);
                        np_gui_invoke_str_cb((void*)e->sfn, np_gui_w_to_u8_gc(buf));
                        return 0;
                    }
                    if (e->kind == 6 && e->hwnd == ctrl && (e->code == -1 || e->code == code) && e->c2fn) {
                        e->c2fn((int64_t)id, (int64_t)code);
                        return 0;
                    }
                    if (e->kind == 1 && (code == BN_CLICKED || code == 0) && e->id == id && e->fn) {
                        np_gui_invoke_click_cb((void*)e->fn, (int64_t)id);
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
                if (w->on_resize_fn && wp != SIZE_MINIMIZED) {
                    int cw = LOWORD(lp);
                    int ch = HIWORD(lp);
                    if (cw > 0 && ch > 0) np_gui_invoke_resize_cb((void*)w->on_resize_fn, (int64_t)cw, (int64_t)ch);
                }
            }
            return 0;
        case WM_HSCROLL:
            if (w && !w->modal_deferred_destroy && lp) {
                HWND src = (HWND)lp;
                for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
                    if (e->kind == 4 && e->hwnd == src && e->fn) {
                        int64_t pos = (int64_t)SendMessageW(src, TBM_GETPOS, 0, 0);
                        np_gui_invoke_click_cb((void*)e->fn, pos);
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
                    if (_wcsicmp(ncls, L"msctls_trackbar32") == 0) {
                        NMCUSTOMDRAW* tbcd = (NMCUSTOMDRAW*)lp;
                        if (tbcd->dwDrawStage == CDDS_PREPAINT) {
                            RECT crc;
                            GetClientRect(hdr->hwndFrom, &crc);
                            FillRect(tbcd->hdc, &crc, g_np_theme.br_bg);
                            return CDRF_DODEFAULT;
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
                if (w->modal_deferred_destroy) return 0;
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
                                np_gui_invoke_click_cb((void*)e->fn, (int64_t)nlv->iItem);
                                return 0;
                            }
                        }
                    }
                } else if (hdr->code == TCN_SELCHANGE) {
                    int sel = (int)SendMessageW(hdr->hwndFrom, TCM_GETCURSEL, 0, 0);
                    for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
                        if (e->kind == 5 && e->hwnd == hdr->hwndFrom && e->fn) {
                            NpGuiTabs* tb = (NpGuiTabs*)(void*)e->fn;
                            for (int i = 0; i < tb->count; ++i) {
                                if (tb->pages[i]) {
                                    ShowWindow(tb->pages[i]->hwnd, (i == sel) ? SW_SHOW : SW_HIDE);
                                    if (i == sel) {
                                        RedrawWindow(tb->pages[i]->hwnd, NULL, NULL, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
                                    }
                                }
                            }
                            if (tb->on_change) np_gui_invoke_click_cb((void*)tb->on_change, (int64_t)sel);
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
                            np_gui_invoke_str_cb((void*)e->sfn, np_gui_w_to_u8_gc(buf));
                            return 0;
                        }
                    }
                } else if (hdr->code == (UINT)NM_DBLCLK) {
                    for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
                        if (e->kind == 11 && e->hwnd == hdr->hwndFrom && e->fn) {
                            NMITEMACTIVATE* ia = (NMITEMACTIVATE*)lp;
                            np_gui_invoke_click_cb((void*)e->fn, (int64_t)ia->iItem);
                            return 0;
                        }
                        if (e->kind == 13 && e->hwnd == hdr->hwndFrom && e->sfn) {
                            HTREEITEM sel = TreeView_GetSelection(hdr->hwndFrom);
                            wchar_t buf[256];
                            buf[0] = L'\0';
                            if (sel) {
                                TVITEMW tvi;
                                memset(&tvi, 0, sizeof(tvi));
                                tvi.mask = TVIF_TEXT;
                                tvi.hItem = sel;
                                tvi.pszText = buf;
                                tvi.cchTextMax = 255;
                                SendMessageW(hdr->hwndFrom, TVM_GETITEMW, 0, (LPARAM)&tvi);
                            }
                            np_gui_invoke_str_cb((void*)e->sfn, np_gui_w_to_u8_gc(buf));
                            return 0;
                        }
                    }
                } else if (hdr->code == LVN_COLUMNCLICK) {
                    NMLISTVIEW* nlv = (NMLISTVIEW*)lp;
                    for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
                        if (e->kind == 12 && e->hwnd == hdr->hwndFrom && e->code != 0) {
                            if (e->menu_img_idx == nlv->iSubItem) e->id = !e->id;
                            else { e->menu_img_idx = nlv->iSubItem; e->id = 1; }
                            np_gui_table_sort((void*)hdr->hwndFrom, (int64_t)nlv->iSubItem, (int64_t)e->id);
                            return 0;
                        }
                    }
                } else if (hdr->code == (UINT)NM_CLICK || hdr->code == (UINT)NM_RETURN) {
                    for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
                        if (e->kind == 15 && e->hwnd == hdr->hwndFrom && e->sfn) {
                            PNMLINK pl = (PNMLINK)lp;
                            const wchar_t* u = pl->item.szUrl[0] ? pl->item.szUrl : pl->item.szID;
                            np_gui_invoke_str_cb((void*)e->sfn, np_gui_w_to_u8_gc(u));
                            return 0;
                        }
                    }
                } else if (hdr->code == (UINT)DTN_DATETIMECHANGE) {
                    for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
                        if (e->kind == 16 && e->hwnd == hdr->hwndFrom && e->sfn) {
                            NMDATETIMECHANGE* dt = (NMDATETIMECHANGE*)lp;
                            char dbuf[32];
                            snprintf(dbuf, sizeof(dbuf), "%04d-%02d-%02d", dt->st.wYear, dt->st.wMonth, dt->st.wDay);
                            np_gui_invoke_str_cb((void*)e->sfn, np_gui_strdup_gc(dbuf));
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
                    } else if ((dis->itemState & ODS_CHECKED) != 0) {
                        int cx = r.left + 10;
                        int cy = r.top + (r.bottom - r.top) / 2;
                        HPEN cpen = CreatePen(PS_SOLID, 2, fg);
                        HPEN op = (HPEN)SelectObject(hdc, cpen);
                        MoveToEx(hdc, cx, cy, NULL);
                        LineTo(hdc, cx + 3, cy + 3);
                        LineTo(hdc, cx + 9, cy - 4);
                        SelectObject(hdc, op);
                        DeleteObject(cpen);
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
        case WM_CTLCOLORLISTBOX:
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
        case NP_GUI_WM_POST_FN:
            if ((!w || !w->modal_deferred_destroy) && g_gui_post_dispatch) g_gui_post_dispatch((int64_t)wp);
            return 0;
        case NP_GUI_WM_DESTROY_MODAL:
            DestroyWindow(hwnd);
            return 0;
        case NP_GUI_WM_TRAY:
            for (int i = 0; i < 16; ++i) {
                if (g_tray_icons[i].active && g_tray_icons[i].uid == (UINT)wp) {
                    UINT ev = (UINT)lp;
                    if ((ev == WM_LBUTTONUP || ev == WM_LBUTTONDBLCLK) && g_tray_icons[i].on_click) {
                        np_gui_invoke_click_cb((void*)g_tray_icons[i].on_click, 0);
                    } else if (ev == WM_RBUTTONUP && g_tray_icons[i].menu) {
                        POINT pt;
                        GetCursorPos(&pt);
                        SetForegroundWindow(hwnd);
                        TrackPopupMenu(g_tray_icons[i].menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
                        PostMessageW(hwnd, WM_NULL, 0, 0);
                    }
                    break;
                }
            }
            return 0;
        case WM_DPICHANGED:
            if (lp) {
                const RECT* prc = (const RECT*)lp;
                SetWindowPos(hwnd, NULL, prc->left, prc->top,
                             prc->right - prc->left, prc->bottom - prc->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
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
                np_gui_invoke_str_cb((void*)w->on_drop_fn, np_gui_w_to_u8_gc(acc));
                free(acc);
            }
            return 0;
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (w && !w->modal_deferred_destroy) {
                int mods = ((GetKeyState(VK_CONTROL) & 0x8000) ? 1 : 0) |
                           ((GetKeyState(VK_SHIFT) & 0x8000) ? 2 : 0) |
                           ((GetKeyState(VK_MENU) & 0x8000) ? 4 : 0);
                int vk = (int)wp;
                for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
                    if (e->kind == 9 && e->id == vk && e->code == mods && e->fn) {
                        np_gui_invoke_click_cb((void*)e->fn, (int64_t)vk);
                        return 0;
                    }
                }
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_TIMER:
            if (w && !w->modal_deferred_destroy) {
                int tid = (int)wp;
                for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
                    if (e->kind == 8 && e->id == tid && e->fn) {
                        np_gui_invoke_click_cb((void*)e->fn, (int64_t)tid);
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
            if (w && !w->modal_deferred_destroy && w->on_close_fn) {
                if (np_gui_invoke_close_cb((void*)w->on_close_fn) == 0) {
                    return 0;
                }
            }
            if (w && w->modal_active) {
                w->modal_result = 0;
                w->modal_active = 0;
                PostMessageW(hwnd, WM_NULL, 0, 0);
                return 0;
            }
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            np_gui_tray_remove_for_window(w);
            if (w && g_gui_destroy_dispatch) {
                g_gui_destroy_dispatch(w);
            }
            if (w && w->is_dialog) {
                w->modal_active = 0;
                if (w->modal_owner_disabled && w->owner_hwnd) {
                    w->modal_owner_disabled = 0;
                    EnableWindow(w->owner_hwnd, TRUE);
                    SetForegroundWindow(w->owner_hwnd);
                } else if (!w->modal_deferred_destroy && w->owner_hwnd && IsWindowEnabled(w->owner_hwnd)) {
                    SetForegroundWindow(w->owner_hwnd);
                }
                while (w->cmds) {
                    NpGuiCmdEntry* nxt = w->cmds->next;
                    free(w->cmds);
                    w->cmds = nxt;
                }
                while (w->anchors) {
                    NpGuiAnchorEntry* nxt = w->anchors->next;
                    free(w->anchors);
                    w->anchors = nxt;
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
    if (g_np_theme.br_bg && ctrl) {
        np_gui_apply_theme_child(ctrl, 0);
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
                        np_gui_invoke_click_cb((void*)e->fn, (int64_t)vk);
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
    if (g_np_theme.is_dark) {
        void np_gui_window_set_dark_titlebar(void* wh, int64_t enabled);
        np_gui_window_set_dark_titlebar(w, 1);
    }
    return w;
}

void np_gui_dialog_show(void* dh) {
    if (!dh) return;
    NpGuiWindow* w = (NpGuiWindow*)dh;
    if (!w->hwnd || w->modal_deferred_destroy) return;
    ShowWindow(w->hwnd, SW_SHOW);
    UpdateWindow(w->hwnd);
}

int64_t np_gui_dialog_show_modal(void* dh) {
    if (!dh) return 0;
    NpGuiWindow* w = (NpGuiWindow*)dh;
    if (!w->hwnd || w->modal_deferred_destroy) return 0;
    if (w->owner_hwnd) {
        EnableWindow(w->owner_hwnd, FALSE);
        w->modal_owner_disabled = 1;
    }
    w->is_dialog = 1;
    w->modal_active = 1;
    w->modal_result = 0;
    ShowWindow(w->hwnd, SW_SHOW);
    UpdateWindow(w->hwnd);

    MSG msg;
    while (w->modal_active && w->hwnd) {
        BOOL gm = GetMessageW(&msg, NULL, 0, 0);
        if (gm <= 0) {
            if (gm == 0) PostQuitMessage((int)msg.wParam);
            break;
        }
        if (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) {
            int mods = ((GetKeyState(VK_CONTROL) & 0x8000) ? 1 : 0) |
                       ((GetKeyState(VK_SHIFT) & 0x8000) ? 2 : 0) |
                       ((GetKeyState(VK_MENU) & 0x8000) ? 4 : 0);
            int vk = (int)msg.wParam;
            int handled = 0;
            for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
                if (e->kind == 9 && e->id == vk && e->code == mods && e->fn) {
                    np_gui_invoke_click_cb((void*)e->fn, (int64_t)vk);
                    handled = 1;
                    break;
                }
            }
            if (handled) continue;
        }
        if (IsDialogMessageW(w->hwnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (w->modal_owner_disabled && w->owner_hwnd) {
        w->modal_owner_disabled = 0;
        EnableWindow(w->owner_hwnd, TRUE);
        SetForegroundWindow(w->owner_hwnd);
    }
    int64_t res = w->modal_result;
    if (w->hwnd) {
        for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
            if (e->kind == 8) KillTimer(w->hwnd, (UINT_PTR)e->id);
        }
        w->modal_deferred_destroy = 1;
        ShowWindow(w->hwnd, SW_HIDE);
        PostMessageW(w->hwnd, NP_GUI_WM_DESTROY_MODAL, 0, 0);
    }
    return res;
}

void np_gui_dialog_end_modal(void* dh, int64_t result) {
    if (!dh) return;
    NpGuiWindow* w = (NpGuiWindow*)dh;
    w->modal_result = result;
    w->modal_active = 0;
    if (w->hwnd) {
        PostMessageW(w->hwnd, WM_NULL, 0, 0);
    }
}

void* np_gui_label(void* wh, const char* text, int64_t x, int64_t y, int64_t width, int64_t height) {
    NpGuiWindow* w = (NpGuiWindow*)wh;
    wchar_t* wt = np_gui_u8_to_w(text ? text : "");
    HWND h = CreateWindowExW(0, L"STATIC", wt, WS_CHILD | WS_VISIBLE | SS_NOPREFIX,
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
        char sep = (cols_pipe[0] == '\x1f') ? '\x1f' : '|';
        char* copy = _strdup(cols_pipe);
        char* tok = (sep == '\x1f') ? (copy + 1) : copy;
        int col_count = 1;
        for (char* p = tok; *p; ++p) if (*p == sep) col_count++;
        int col_w = (int)(width > 40 ? (width - 24) / col_count : 100);
        int idx = 0;
        while (tok) {
            char* bar = strchr(tok, sep);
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
    char sep = (cells_pipe[0] == '\x1f') ? '\x1f' : '|';
    char* copy = _strdup(cells_pipe);
    int col = 0;
    char* tok = (sep == '\x1f') ? (copy + 1) : copy;
    while (tok) {
        char* bar = strchr(tok, sep);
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

void np_gui_table_select_row(void* th, int64_t row) {
    if (!th) return;
    HWND h = (HWND)th;
    ListView_SetItemState(h, (int)row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_EnsureVisible(h, (int)row, FALSE);
}

int64_t np_gui_table_row_count(void* th) {
    if (!th) return 0;
    return (int64_t)ListView_GetItemCount((HWND)th);
}

void np_gui_table_set_cell(void* th, int64_t row, int64_t col, const char* text) {
    if (!th || row < 0 || col < 0) return;
    wchar_t* wt = np_gui_u8_to_w(text ? text : "");
    LVITEMW lvi;
    memset(&lvi, 0, sizeof(lvi));
    lvi.iSubItem = (int)col;
    lvi.pszText = wt;
    SendMessageW((HWND)th, LVM_SETITEMTEXTW, (WPARAM)row, (LPARAM)&lvi);
    free(wt);
}

char* np_gui_table_get_cell(void* th, int64_t row, int64_t col) {
    if (!th || row < 0 || col < 0) return np_gui_strdup_gc("");
    wchar_t buf[1024];
    buf[0] = L'\0';
    LVITEMW lvi;
    memset(&lvi, 0, sizeof(lvi));
    lvi.iSubItem = (int)col;
    lvi.pszText = buf;
    lvi.cchTextMax = 1023;
    SendMessageW((HWND)th, LVM_GETITEMTEXTW, (WPARAM)row, (LPARAM)&lvi);
    return np_gui_w_to_u8_gc(buf);
}

void np_gui_table_remove_row(void* th, int64_t row) {
    if (!th || row < 0) return;
    ListView_DeleteItem((HWND)th, (int)row);
}

typedef struct NpTableSortCtx {
    HWND hwnd;
    int col;
    int asc;
} NpTableSortCtx;

static int CALLBACK np_gui_table_sort_cmp(LPARAM lParam1, LPARAM lParam2, LPARAM lParamSort) {
    NpTableSortCtx* ctx = (NpTableSortCtx*)lParamSort;
    wchar_t b1[256], b2[256];
    b1[0] = L'\0'; b2[0] = L'\0';
    LVITEMW i1, i2;
    memset(&i1, 0, sizeof(i1));
    memset(&i2, 0, sizeof(i2));
    i1.iSubItem = ctx->col; i1.pszText = b1; i1.cchTextMax = 255;
    i2.iSubItem = ctx->col; i2.pszText = b2; i2.cchTextMax = 255;
    SendMessageW(ctx->hwnd, LVM_GETITEMTEXTW, (WPARAM)lParam1, (LPARAM)&i1);
    SendMessageW(ctx->hwnd, LVM_GETITEMTEXTW, (WPARAM)lParam2, (LPARAM)&i2);
    int cmp = _wcsicmp(b1, b2);
    return ctx->asc ? cmp : -cmp;
}

void np_gui_table_sort(void* th, int64_t col, int64_t ascending) {
    if (!th || col < 0) return;
    NpTableSortCtx ctx;
    ctx.hwnd = (HWND)th;
    ctx.col = (int)col;
    ctx.asc = ascending ? 1 : 0;
    ListView_SortItemsEx((HWND)th, np_gui_table_sort_cmp, (LPARAM)&ctx);
}

void np_gui_table_on_dbl_click(void* wh, void* th, void* fn_ptr) {
    if (!wh || !th) return;
    NpGuiWindow* w = ((NpGuiWindow*)wh)->root ? ((NpGuiWindow*)wh)->root : (NpGuiWindow*)wh;
    NpGuiCmdEntry* e = (NpGuiCmdEntry*)calloc(1, sizeof(NpGuiCmdEntry));
    e->kind = 11;
    e->hwnd = (HWND)th;
    e->fn = (NpGuiClickFn)fn_ptr;
    e->next = w->cmds;
    w->cmds = e;
}

void np_gui_table_set_sortable(void* wh, void* th, int64_t enabled) {
    if (!wh || !th) return;
    NpGuiWindow* w = ((NpGuiWindow*)wh)->root ? ((NpGuiWindow*)wh)->root : (NpGuiWindow*)wh;
    for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
        if (e->kind == 12 && e->hwnd == (HWND)th) {
            e->code = enabled ? 1 : 0;
            return;
        }
    }
    NpGuiCmdEntry* e = (NpGuiCmdEntry*)calloc(1, sizeof(NpGuiCmdEntry));
    e->kind = 12;
    e->hwnd = (HWND)th;
    e->code = enabled ? 1 : 0;
    e->menu_img_idx = -1;
    e->id = 1;
    e->next = w->cmds;
    w->cmds = e;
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

void* np_gui_tree_selected_item(void* tvh) {
    if (!tvh) return NULL;
    return (void*)TreeView_GetSelection((HWND)tvh);
}

char* np_gui_tree_item_text(void* tvh, void* item) {
    if (!tvh || !item) return np_gui_strdup_gc("");
    wchar_t buf[512];
    buf[0] = L'\0';
    TVITEMW tvi;
    memset(&tvi, 0, sizeof(tvi));
    tvi.mask = TVIF_TEXT;
    tvi.hItem = (HTREEITEM)item;
    tvi.pszText = buf;
    tvi.cchTextMax = 511;
    SendMessageW((HWND)tvh, TVM_GETITEMW, 0, (LPARAM)&tvi);
    return np_gui_w_to_u8_gc(buf);
}

void np_gui_tree_set_item_text(void* tvh, void* item, const char* text) {
    if (!tvh || !item) return;
    wchar_t* wt = np_gui_u8_to_w(text ? text : "");
    TVITEMW tvi;
    memset(&tvi, 0, sizeof(tvi));
    tvi.mask = TVIF_TEXT;
    tvi.hItem = (HTREEITEM)item;
    tvi.pszText = wt;
    SendMessageW((HWND)tvh, TVM_SETITEMW, 0, (LPARAM)&tvi);
    free(wt);
}

void np_gui_tree_collapse(void* tvh, void* item) {
    if (!tvh || !item) return;
    TreeView_Expand((HWND)tvh, (HTREEITEM)item, TVE_COLLAPSE);
}

void np_gui_tree_remove_item(void* tvh, void* item) {
    if (!tvh || !item) return;
    TreeView_DeleteItem((HWND)tvh, (HTREEITEM)item);
}

void np_gui_tree_on_dbl_click(void* wh, void* tvh, void* fn_ptr) {
    if (!wh || !tvh) return;
    NpGuiWindow* w = ((NpGuiWindow*)wh)->root ? ((NpGuiWindow*)wh)->root : (NpGuiWindow*)wh;
    NpGuiCmdEntry* e = (NpGuiCmdEntry*)calloc(1, sizeof(NpGuiCmdEntry));
    e->kind = 13;
    e->hwnd = (HWND)tvh;
    e->sfn = (NpGuiStrFn)fn_ptr;
    e->next = w->cmds;
    w->cmds = e;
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
        char sep = (opts_pipe[0] == '\x1f') ? '\x1f' : '|';
        char* copy = _strdup(opts_pipe);
        char* tok = (sep == '\x1f') ? (copy + 1) : copy;
        while (tok) {
            char* bar = strchr(tok, sep);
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

int64_t np_gui_select_get_index(void* ch) {
    if (!ch) return -1;
    return (int64_t)SendMessageW((HWND)ch, CB_GETCURSEL, 0, 0);
}

void np_gui_select_set_index(void* ch, int64_t idx) {
    if (!ch) return;
    SendMessageW((HWND)ch, CB_SETCURSEL, (WPARAM)idx, 0);
}

void np_gui_select_set_options(void* ch, const char* opts_pipe) {
    if (!ch) return;
    HWND h = (HWND)ch;
    SendMessageW(h, CB_RESETCONTENT, 0, 0);
    if (opts_pipe && opts_pipe[0]) {
        char sep = (opts_pipe[0] == '\x1f') ? '\x1f' : '|';
        char* copy = _strdup(opts_pipe);
        char* tok = (sep == '\x1f') ? (copy + 1) : copy;
        while (tok) {
            char* bar = strchr(tok, sep);
            if (bar) *bar = '\0';
            wchar_t* wo = np_gui_u8_to_w(tok);
            SendMessageW(h, CB_ADDSTRING, 0, (LPARAM)wo);
            free(wo);
            tok = bar ? (bar + 1) : NULL;
        }
        free(copy);
        SendMessageW(h, CB_SETCURSEL, 0, 0);
    }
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

void np_gui_slider_set(void* ch, int64_t val) {
    if (!ch) return;
    SendMessageW((HWND)ch, TBM_SETPOS, TRUE, (LPARAM)val);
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
    } else if (_stricmp(name, "git_m") == 0 || _stricmp(name, "git_u") == 0 ||
               _stricmp(name, "git_a") == 0 || _stricmp(name, "git_d") == 0 ||
               _stricmp(name, "git_r") == 0) {
        /* Document outline with folded corner */
        np_ic_box(px, 2, 1, 11, 13, c_slate);
        np_ic_rect(px, 9, 1, 11, 3, 0);
        np_ic_line(px, 8, 1, 11, 4, c_slate);
        np_ic_line(px, 8, 4, 11, 4, c_slate);
        np_ic_line(px, 8, 1, 8, 4, c_slate);
        np_ic_line(px, 4, 6, 9, 6, c_white);
        np_ic_line(px, 4, 9, 7, 9, c_white);
        /* Colored Git status badge dot in bottom-right corner */
        uint32_t dot_c = c_amber;
        if (_stricmp(name, "git_u") == 0) dot_c = c_teal;
        else if (_stricmp(name, "git_a") == 0) dot_c = c_green;
        else if (_stricmp(name, "git_d") == 0) dot_c = c_red;
        else if (_stricmp(name, "git_r") == 0) dot_c = c_sky;
        np_ic_disk(px, 11, 11, 3, dot_c);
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

int64_t np_gui_menu_add_item_icon(void* wh, void* popup, const char* label, const char* icon_name, void* fn_ptr) {
    if (!wh || !popup) return 0;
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
    return (int64_t)id;
}

int64_t np_gui_menu_add_item(void* wh, void* popup, const char* label, void* fn_ptr) {
    return np_gui_menu_add_item_icon(wh, popup, label, NULL, fn_ptr);
}

void np_gui_menu_set_item_enabled(void* popup, int64_t item_id, int64_t enabled) {
    if (!popup || item_id <= 0) return;
    EnableMenuItem((HMENU)popup, (UINT)item_id, MF_BYCOMMAND | (enabled ? MF_ENABLED : MF_GRAYED));
}

void np_gui_menu_set_item_checked(void* popup, int64_t item_id, int64_t checked) {
    if (!popup || item_id <= 0) return;
    CheckMenuItem((HMENU)popup, (UINT)item_id, MF_BYCOMMAND | (checked ? MF_CHECKED : MF_UNCHECKED));
}

int64_t np_gui_menu_is_item_enabled(void* popup, int64_t item_id) {
    if (!popup || item_id <= 0) return 0;
    UINT st = GetMenuState((HMENU)popup, (UINT)item_id, MF_BYCOMMAND);
    if (st == (UINT)-1) return 0;
    return ((st & (MF_GRAYED | MF_DISABLED)) == 0) ? 1 : 0;
}

int64_t np_gui_menu_is_item_checked(void* popup, int64_t item_id) {
    if (!popup || item_id <= 0) return 0;
    UINT st = GetMenuState((HMENU)popup, (UINT)item_id, MF_BYCOMMAND);
    if (st == (UINT)-1) return 0;
    return ((st & MF_CHECKED) != 0) ? 1 : 0;
}

void np_gui_menu_set_item_text(void* wh, void* popup, int64_t item_id, const char* text) {
    (void)popup;
    if (!wh || item_id <= 0) return;
    NpGuiWindow* w = ((NpGuiWindow*)wh)->root ? ((NpGuiWindow*)wh)->root : (NpGuiWindow*)wh;
    const char* lbl = text ? text : "";
    for (NpGuiCmdEntry* e = w->cmds; e; e = e->next) {
        if (e->id == (int)item_id) {
            int k = 0;
            for (; k < 127 && lbl[k]; ++k) e->menu_label[k] = lbl[k];
            e->menu_label[k] = '\0';
            break;
        }
    }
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
    InvalidateRect((HWND)sb, NULL, TRUE);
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
        case WM_CTLCOLORLISTBOX:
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
            if (p && p->on_resize_fn) {
                int cw = LOWORD(lp);
                int ch = HIWORD(lp);
                if (cw > 0 && ch > 0) np_gui_invoke_resize_cb((void*)p->on_resize_fn, (int64_t)cw, (int64_t)ch);
            }
            return 0;
        case WM_DESTROY:
            if (p && g_gui_destroy_dispatch) {
                g_gui_destroy_dispatch(p);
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

/* ---- ScrollPanel ---- */
typedef struct NpGuiScrollPanel {
    NpGuiWindow* root;
    HWND hwnd;
    NpGuiWindow* inner;
    int content_h;
    int scroll_y;
} NpGuiScrollPanel;

static void np_gui_scroll_panel_sync(NpGuiScrollPanel* sp) {
    if (!sp || !sp->hwnd) return;
    RECT rc;
    GetClientRect(sp->hwnd, &rc);
    int cw = rc.right - rc.left;
    int ch = rc.bottom - rc.top;
    int eff_h = sp->content_h > ch ? sp->content_h : ch;
    int max_scroll = eff_h - ch;
    if (max_scroll < 0) max_scroll = 0;
    if (sp->scroll_y < 0) sp->scroll_y = 0;
    if (sp->scroll_y > max_scroll) sp->scroll_y = max_scroll;
    SCROLLINFO si;
    memset(&si, 0, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = eff_h > 0 ? eff_h - 1 : 0;
    si.nPage = (UINT)(ch > 0 ? ch : 1);
    si.nPos = sp->scroll_y;
    SetScrollInfo(sp->hwnd, SB_VERT, &si, TRUE);
    if (sp->inner && sp->inner->hwnd) {
        SetWindowPos(sp->inner->hwnd, NULL, 0, -sp->scroll_y,
                     cw > 0 ? cw : 1, eff_h > 0 ? eff_h : 1,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

static LRESULT CALLBACK np_gui_scroll_panel_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpGuiScrollPanel* sp = (NpGuiScrollPanel*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_COMMAND:
        case WM_NOTIFY:
        case WM_HSCROLL:
            if (sp && sp->root && sp->root->hwnd) {
                return SendMessageW(sp->root->hwnd, msg, wp, lp);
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
        case WM_SIZE:
            np_gui_scroll_panel_sync(sp);
            return 0;
        case WM_VSCROLL:
            if (sp) {
                SCROLLINFO si;
                memset(&si, 0, sizeof(si));
                si.cbSize = sizeof(si);
                si.fMask = SIF_ALL;
                GetScrollInfo(hwnd, SB_VERT, &si);
                int y = sp->scroll_y;
                switch (LOWORD(wp)) {
                    case SB_LINEUP: y -= 24; break;
                    case SB_LINEDOWN: y += 24; break;
                    case SB_PAGEUP: y -= (int)si.nPage; break;
                    case SB_PAGEDOWN: y += (int)si.nPage; break;
                    case SB_THUMBTRACK:
                    case SB_THUMBPOSITION: y = si.nTrackPos; break;
                    case SB_TOP: y = 0; break;
                    case SB_BOTTOM: y = sp->content_h; break;
                }
                sp->scroll_y = y;
                np_gui_scroll_panel_sync(sp);
            }
            return 0;
        case WM_MOUSEWHEEL:
            if (sp) {
                int delta = GET_WHEEL_DELTA_WPARAM(wp);
                sp->scroll_y -= (delta / WHEEL_DELTA) * 40;
                np_gui_scroll_panel_sync(sp);
            }
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void* np_gui_scroll_panel_new(void* wh, int64_t x, int64_t y, int64_t width, int64_t height, int64_t content_h) {
    NpGuiWindow* parent = (NpGuiWindow*)wh;
    if (!parent) return NULL;
    static int reg = 0;
    const wchar_t* cls_name = L"NewPyGuiScrollPanel";
    if (!reg) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = np_gui_scroll_panel_wndproc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = cls_name;
        wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        RegisterClassW(&wc);
        reg = 1;
    }
    NpGuiScrollPanel* sp = (NpGuiScrollPanel*)calloc(1, sizeof(NpGuiScrollPanel));
    sp->root = parent->root ? parent->root : parent;
    sp->content_h = (int)(content_h > 0 ? content_h : height);
    sp->hwnd = CreateWindowExW(0, cls_name, L"",
                               WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                               (int)x, (int)y, (int)width, (int)height,
                               parent->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    SetWindowLongPtrW(sp->hwnd, GWLP_USERDATA, (LONG_PTR)sp);
    NpGuiWindow tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.root = sp->root;
    tmp.hwnd = sp->hwnd;
    tmp.font = parent->font;
    sp->inner = (NpGuiWindow*)np_gui_panel_new(&tmp, 0, 0, width > 0 ? width : 1, sp->content_h, 0);
    np_gui_scroll_panel_sync(sp);
    return (void*)sp;
}

void* np_gui_scroll_panel_content(void* sph) {
    return sph ? (void*)((NpGuiScrollPanel*)sph)->inner : NULL;
}

void* np_gui_scroll_panel_hwnd(void* sph) {
    return sph ? (void*)((NpGuiScrollPanel*)sph)->hwnd : NULL;
}

void np_gui_scroll_panel_set_content_height(void* sph, int64_t content_h) {
    if (!sph) return;
    NpGuiScrollPanel* sp = (NpGuiScrollPanel*)sph;
    sp->content_h = (int)(content_h > 0 ? content_h : 1);
    np_gui_scroll_panel_sync(sp);
}

void np_gui_scroll_panel_scroll_to(void* sph, int64_t y) {
    if (!sph) return;
    NpGuiScrollPanel* sp = (NpGuiScrollPanel*)sph;
    sp->scroll_y = (int)y;
    np_gui_scroll_panel_sync(sp);
}

int64_t np_gui_scroll_panel_scroll_y(void* sph) {
    return sph ? (int64_t)((NpGuiScrollPanel*)sph)->scroll_y : 0;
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
    if (msg == WM_MOUSEMOVE && tb && g_np_theme.br_bg) {
        if (!tb->tracking_leave) {
            TRACKMOUSEEVENT tme;
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            tme.dwHoverTime = 0;
            TrackMouseEvent(&tme);
            tb->tracking_leave = 1;
        }
        TCHITTESTINFO hti;
        hti.pt.x = (short)LOWORD(lp);
        hti.pt.y = (short)HIWORD(lp);
        hti.flags = 0;
        int hit = (int)SendMessageW(hwnd, TCM_HITTEST, 0, (LPARAM)&hti);
        if (hit != tb->hover_idx) {
            tb->hover_idx = hit;
            InvalidateRect(hwnd, NULL, FALSE);
        }
    }
    if (msg == WM_MOUSELEAVE && tb) {
        tb->tracking_leave = 0;
        if (tb->hover_idx != -1) {
            tb->hover_idx = -1;
            InvalidateRect(hwnd, NULL, FALSE);
        }
    }
    if (msg == WM_ERASEBKGND && g_np_theme.br_bg) {
        return 1;
    }
    if (msg == WM_PAINT && g_np_theme.br_bg) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        int cw = rc.right - rc.left;
        int ch = rc.bottom - rc.top;
        if (cw > 0 && ch > 0) {
            HDC mem = CreateCompatibleDC(hdc);
            HBITMAP bmp = CreateCompatibleBitmap(hdc, cw, ch);
            HBITMAP obmp = (HBITMAP)SelectObject(mem, bmp);

            RECT adj = rc;
            SendMessageW(hwnd, TCM_ADJUSTRECT, FALSE, (LPARAM)&adj);

            HBRUSH hdr_br = CreateSolidBrush(g_np_theme.header_bg);
            FillRect(mem, &rc, hdr_br);
            DeleteObject(hdr_br);

            RECT body_rc = { 0, adj.top, rc.right, rc.bottom };
            FillRect(mem, &body_rc, g_np_theme.br_bg);

            HPEN bpen = CreatePen(PS_SOLID, 1, g_np_theme.border);
            HPEN open = (HPEN)SelectObject(mem, bpen);
            MoveToEx(mem, 0, adj.top - 1, NULL);
            LineTo(mem, rc.right, adj.top - 1);

            int sel = (int)SendMessageW(hwnd, TCM_GETCURSEL, 0, 0);
            int cnt = (int)SendMessageW(hwnd, TCM_GETITEMCOUNT, 0, 0);
            HFONT hf = (HFONT)SendMessageW(hwnd, WM_GETFONT, 0, 0);
            if (!hf) hf = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
            HFONT of = (HFONT)SelectObject(mem, hf);
            SetBkMode(mem, TRANSPARENT);

            COLORREF hov_c = np_gui_blend(g_np_theme.header_bg, g_np_theme.accent, g_np_theme.is_dark ? 28 : 16, 100);
            HBRUSH hov_br = CreateSolidBrush(hov_c);
            HBRUSH acc_br = CreateSolidBrush(g_np_theme.accent);

            for (int i = 0; i < cnt; ++i) {
                RECT ir;
                if (!SendMessageW(hwnd, TCM_GETITEMRECT, (WPARAM)i, (LPARAM)&ir)) continue;
                if (i == sel) {
                    RECT sr = { ir.left, ir.top, ir.right, adj.top };
                    FillRect(mem, &sr, g_np_theme.br_bg);
                    RECT bar = { ir.left, ir.top, ir.right, ir.top + 2 };
                    FillRect(mem, &bar, acc_br);
                    MoveToEx(mem, ir.left, ir.top, NULL);
                    LineTo(mem, ir.left, adj.top);
                    MoveToEx(mem, ir.right - 1, ir.top, NULL);
                    LineTo(mem, ir.right - 1, adj.top);
                    SetTextColor(mem, g_np_theme.fg);
                } else {
                    if (tb && i == tb->hover_idx) {
                        RECT hr = { ir.left, ir.top, ir.right, adj.top - 1 };
                        FillRect(mem, &hr, hov_br);
                        SetTextColor(mem, g_np_theme.fg);
                    } else {
                        SetTextColor(mem, g_np_theme.fg_muted);
                    }
                }
                wchar_t buf[256];
                buf[0] = L'\0';
                TCITEMW tci;
                memset(&tci, 0, sizeof(tci));
                tci.mask = TCIF_TEXT;
                tci.pszText = buf;
                tci.cchTextMax = 255;
                SendMessageW(hwnd, TCM_GETITEMW, (WPARAM)i, (LPARAM)&tci);
                DrawTextW(mem, buf, -1, &ir, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }

            DeleteObject(hov_br);
            DeleteObject(acc_br);
            SelectObject(mem, of);
            SelectObject(mem, open);
            DeleteObject(bpen);

            BitBlt(hdc, 0, 0, cw, ch, mem, 0, 0, SRCCOPY);
            SelectObject(mem, obmp);
            DeleteObject(bmp);
            DeleteDC(mem);
        }
        EndPaint(hwnd, &ps);
        return 0;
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
    tb->hover_idx = -1;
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
        char sep = (names_pipe[0] == '\x1f') ? '\x1f' : '|';
        char* copy = _strdup(names_pipe);
        char* tok = (sep == '\x1f') ? (copy + 1) : copy;
        while (tok && tb->count < 32) {
            char* bar = strchr(tok, sep);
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

void np_gui_tabs_on_change(void* tbh, void* fn_ptr) {
    if (!tbh) return;
    ((NpGuiTabs*)tbh)->on_change = (NpGuiClickFn)fn_ptr;
}

int64_t np_gui_tabs_selected(void* tbh) {
    if (!tbh) return -1;
    return (int64_t)SendMessageW(((NpGuiTabs*)tbh)->hwnd, TCM_GETCURSEL, 0, 0);
}

void np_gui_tabs_select(void* tbh, int64_t idx) {
    if (!tbh) return;
    NpGuiTabs* tb = (NpGuiTabs*)tbh;
    if (idx < 0 || idx >= tb->count) return;
    SendMessageW(tb->hwnd, TCM_SETCURSEL, (WPARAM)idx, 0);
    for (int i = 0; i < tb->count; ++i) {
        if (tb->pages[i]) ShowWindow(tb->pages[i]->hwnd, (i == (int)idx) ? SW_SHOW : SW_HIDE);
    }
}

int64_t np_gui_tabs_count(void* tbh) {
    return tbh ? (int64_t)((NpGuiTabs*)tbh)->count : 0;
}

void* np_gui_tabs_add_tab(void* tbh, const char* name) {
    if (!tbh) return NULL;
    NpGuiTabs* tb = (NpGuiTabs*)tbh;
    if (tb->count >= 32) return NULL;
    wchar_t* wt = np_gui_u8_to_w(name ? name : "Tab");
    TCITEMW tci;
    memset(&tci, 0, sizeof(tci));
    tci.mask = TCIF_TEXT;
    tci.pszText = wt;
    SendMessageW(tb->hwnd, TCM_INSERTITEMW, (WPARAM)tb->count, (LPARAM)&tci);
    free(wt);
    NpGuiWindow tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.root = tb->root;
    tmp.hwnd = tb->hwnd;
    tmp.font = tb->root ? tb->root->font : NULL;
    NpGuiWindow* page = (NpGuiWindow*)np_gui_panel_new(&tmp, 0, 0, 100, 100, 0);
    if (tb->count > 0) ShowWindow(page->hwnd, SW_HIDE);
    tb->pages[tb->count++] = page;
    np_gui_tabs_layout(tb);
    return (void*)page;
}

void np_gui_tabs_remove_tab(void* tbh, int64_t idx) {
    if (!tbh) return;
    NpGuiTabs* tb = (NpGuiTabs*)tbh;
    if (idx < 0 || idx >= tb->count) return;
    SendMessageW(tb->hwnd, TCM_DELETEITEM, (WPARAM)idx, 0);
    if (tb->pages[idx] && tb->pages[idx]->hwnd) {
        DestroyWindow(tb->pages[idx]->hwnd);
    }
    for (int i = (int)idx; i < tb->count - 1; ++i) {
        tb->pages[i] = tb->pages[i + 1];
    }
    tb->count--;
    tb->pages[tb->count] = NULL;
    if (tb->count > 0) {
        int sel = (int)SendMessageW(tb->hwnd, TCM_GETCURSEL, 0, 0);
        if (sel < 0) { sel = 0; SendMessageW(tb->hwnd, TCM_SETCURSEL, 0, 0); }
        for (int i = 0; i < tb->count; ++i) {
            if (tb->pages[i]) ShowWindow(tb->pages[i]->hwnd, (i == sel) ? SW_SHOW : SW_HIDE);
        }
    }
}

void np_gui_tabs_set_title(void* tbh, int64_t idx, const char* name) {
    if (!tbh) return;
    NpGuiTabs* tb = (NpGuiTabs*)tbh;
    if (idx < 0 || idx >= tb->count) return;
    wchar_t* wt = np_gui_u8_to_w(name ? name : "");
    TCITEMW tci;
    memset(&tci, 0, sizeof(tci));
    tci.mask = TCIF_TEXT;
    tci.pszText = wt;
    SendMessageW(tb->hwnd, TCM_SETITEMW, (WPARAM)idx, (LPARAM)&tci);
    free(wt);
}

/* ---- Batch 4: System Dark Mode, Custom Font, ListBox, SpinBox, Radio, Separator, Hyperlink, DatePicker, TrayIcon ---- */
int64_t np_gui_is_system_dark_mode(void) {
    DWORD val = 1, sz = sizeof(val);
    LONG r = RegGetValueW(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &val, &sz);
    return (r == ERROR_SUCCESS && val == 0) ? 1 : 0;
}

void np_gui_set_font(void* ch, const char* family, int64_t pt_size, int64_t bold, int64_t italic) {
    if (!ch) return;
    HDC hdc = GetDC(NULL);
    int dpi = hdc ? GetDeviceCaps(hdc, LOGPIXELSY) : 96;
    if (hdc) ReleaseDC(NULL, hdc);
    int h = -MulDiv((int)(pt_size > 0 ? pt_size : 10), dpi, 72);
    wchar_t* wf = np_gui_u8_to_w((family && family[0]) ? family : "Segoe UI");
    HFONT hf = CreateFontW(h, 0, 0, 0, bold ? FW_BOLD : FW_NORMAL,
                           italic ? TRUE : FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, wf);
    free(wf);
    if (hf) SendMessageW((HWND)ch, WM_SETFONT, (WPARAM)hf, TRUE);
}

void* np_gui_listbox(void* wh, int64_t x, int64_t y, int64_t width, int64_t height) {
    NpGuiWindow* w = (NpGuiWindow*)wh;
    HWND h = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
                             WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
                             (int)x, (int)y, (int)width, (int)height,
                             w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    np_gui_apply_font(w, h);
    return (void*)h;
}

void np_gui_listbox_add(void* lh, const char* text) {
    if (!lh) return;
    wchar_t* wt = np_gui_u8_to_w(text ? text : "");
    SendMessageW((HWND)lh, LB_ADDSTRING, 0, (LPARAM)wt);
    free(wt);
}

void np_gui_listbox_clear(void* lh) {
    if (!lh) return;
    SendMessageW((HWND)lh, LB_RESETCONTENT, 0, 0);
}

int64_t np_gui_listbox_count(void* lh) {
    if (!lh) return 0;
    return (int64_t)SendMessageW((HWND)lh, LB_GETCOUNT, 0, 0);
}

char* np_gui_listbox_get(void* lh, int64_t idx) {
    if (!lh || idx < 0) return np_gui_strdup_gc("");
    LRESULT len = SendMessageW((HWND)lh, LB_GETTEXTLEN, (WPARAM)idx, 0);
    if (len == LB_ERR || len < 0) return np_gui_strdup_gc("");
    wchar_t* buf = (wchar_t*)calloc((size_t)len + 2, sizeof(wchar_t));
    SendMessageW((HWND)lh, LB_GETTEXT, (WPARAM)idx, (LPARAM)buf);
    char* res = np_gui_w_to_u8_gc(buf);
    free(buf);
    return res;
}

void np_gui_listbox_remove(void* lh, int64_t idx) {
    if (!lh || idx < 0) return;
    SendMessageW((HWND)lh, LB_DELETESTRING, (WPARAM)idx, 0);
}

int64_t np_gui_listbox_selected(void* lh) {
    if (!lh) return -1;
    return (int64_t)SendMessageW((HWND)lh, LB_GETCURSEL, 0, 0);
}

void np_gui_listbox_select(void* lh, int64_t idx) {
    if (!lh) return;
    SendMessageW((HWND)lh, LB_SETCURSEL, (WPARAM)idx, 0);
}

void np_gui_listbox_on_dbl_click(void* lh, void* fn_ptr) {
    if (!lh) return;
    NpGuiWindow* root = (NpGuiWindow*)np_gui_ctrl_owner_window(lh);
    if (!root) return;
    NpGuiCmdEntry* e = (NpGuiCmdEntry*)calloc(1, sizeof(NpGuiCmdEntry));
    e->kind = 14;
    e->hwnd = (HWND)lh;
    e->fn = (NpGuiClickFn)fn_ptr;
    e->next = root->cmds;
    root->cmds = e;
}

typedef struct NpGuiSpinBox {
    HWND edit;
    HWND updown;
} NpGuiSpinBox;

void* np_gui_spinbox(void* wh, int64_t x, int64_t y, int64_t width, int64_t height, int64_t min_v, int64_t max_v, int64_t val) {
    NpGuiWindow* w = (NpGuiWindow*)wh;
    NpGuiSpinBox* sb = (NpGuiSpinBox*)calloc(1, sizeof(NpGuiSpinBox));
    int udw = 18;
    int ew = (int)(width > udw + 4 ? width - udw : width);
    sb->edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                               WS_CHILD | WS_VISIBLE | ES_NUMBER | ES_AUTOHSCROLL,
                               (int)x, (int)y, ew, (int)height,
                               w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    np_gui_apply_font(w, sb->edit);
    sb->updown = CreateWindowExW(0, UPDOWN_CLASSW, L"",
                                 WS_CHILD | WS_VISIBLE | UDS_SETBUDDYINT | UDS_ARROWKEYS | UDS_NOTHOUSANDS,
                                 (int)x + ew, (int)y, udw, (int)height, w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    SendMessageW(sb->updown, UDM_SETBUDDY, (WPARAM)sb->edit, 0);
    SendMessageW(sb->updown, UDM_SETRANGE32, (WPARAM)min_v, (LPARAM)max_v);
    SendMessageW(sb->updown, UDM_SETPOS32, 0, (LPARAM)val);
    SetPropW(sb->edit, L"NpSpinUpDown", (HANDLE)sb->updown);
    return (void*)sb;
}

int64_t np_gui_spinbox_get(void* sbh) {
    if (!sbh) return 0;
    return (int64_t)SendMessageW(((NpGuiSpinBox*)sbh)->updown, UDM_GETPOS32, 0, 0);
}

void np_gui_spinbox_set(void* sbh, int64_t val) {
    if (!sbh) return;
    SendMessageW(((NpGuiSpinBox*)sbh)->updown, UDM_SETPOS32, 0, (LPARAM)val);
}

void np_gui_spinbox_set_range(void* sbh, int64_t min_v, int64_t max_v) {
    if (!sbh) return;
    SendMessageW(((NpGuiSpinBox*)sbh)->updown, UDM_SETRANGE32, (WPARAM)min_v, (LPARAM)max_v);
}

void* np_gui_spinbox_hwnd(void* sbh) {
    return sbh ? (void*)((NpGuiSpinBox*)sbh)->edit : NULL;
}

void np_gui_spinbox_set_bounds(void* sbh, int64_t x, int64_t y, int64_t w, int64_t h) {
    if (!sbh) return;
    NpGuiSpinBox* sb = (NpGuiSpinBox*)sbh;
    int udw = 18;
    int ew = (int)(w > udw + 4 ? w - udw : w);
    SetWindowPos(sb->edit, NULL, (int)x, (int)y, ew, (int)h, SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(sb->updown, NULL, (int)x + ew, (int)y, udw, (int)h, SWP_NOZORDER | SWP_NOACTIVATE);
}

void np_gui_spinbox_set_visible(void* sbh, int64_t vis) {
    if (!sbh) return;
    NpGuiSpinBox* sb = (NpGuiSpinBox*)sbh;
    ShowWindow(sb->edit, vis ? SW_SHOW : SW_HIDE);
    ShowWindow(sb->updown, vis ? SW_SHOW : SW_HIDE);
}

void np_gui_spinbox_set_enabled(void* sbh, int64_t en) {
    if (!sbh) return;
    NpGuiSpinBox* sb = (NpGuiSpinBox*)sbh;
    EnableWindow(sb->edit, en ? TRUE : FALSE);
    EnableWindow(sb->updown, en ? TRUE : FALSE);
}

static LRESULT CALLBACK np_gui_radio_subproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR uid, DWORD_PTR ref) {
    (void)uid; (void)ref;
    if (msg == WM_PAINT && g_np_theme.is_dark && g_np_theme.br_bg) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        int cw = rc.right - rc.left;
        int ch = rc.bottom - rc.top;
        if (cw > 0 && ch > 0) {
            HDC mem = CreateCompatibleDC(hdc);
            HBITMAP bmp = CreateCompatibleBitmap(hdc, cw, ch);
            HBITMAP obmp = (HBITMAP)SelectObject(mem, bmp);
            FillRect(mem, &rc, g_np_theme.br_bg);
            DefSubclassProc(hwnd, WM_PRINTCLIENT, (WPARAM)mem, PRF_CLIENT);
            RECT tr = { 20, 0, cw, ch };
            FillRect(mem, &tr, g_np_theme.br_bg);
            wchar_t txt[256];
            txt[0] = L'\0';
            GetWindowTextW(hwnd, txt, 255);
            HFONT hf = (HFONT)SendMessageW(hwnd, WM_GETFONT, 0, 0);
            HFONT of = hf ? (HFONT)SelectObject(mem, hf) : NULL;
            SetBkMode(mem, TRANSPARENT);
            SetTextColor(mem, IsWindowEnabled(hwnd) ? g_np_theme.fg : g_np_theme.fg_muted);
            DrawTextW(mem, txt, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            if (of) SelectObject(mem, of);
            BitBlt(hdc, 0, 0, cw, ch, mem, 0, 0, SRCCOPY);
            SelectObject(mem, obmp);
            DeleteObject(bmp);
            DeleteDC(mem);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

void* np_gui_radio(void* wh, const char* text, int64_t x, int64_t y, int64_t width, int64_t height, int64_t checked, int64_t group_start) {
    NpGuiWindow* w = (NpGuiWindow*)wh;
    wchar_t* wt = np_gui_u8_to_w(text ? text : "");
    DWORD style = WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | (group_start ? WS_GROUP : 0);
    HWND h = CreateWindowExW(0, L"BUTTON", wt, style,
                             (int)x, (int)y, (int)width, (int)height,
                             w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    free(wt);
    np_gui_apply_font(w, h);
    SetWindowSubclass(h, np_gui_radio_subproc, 2, 0);
    if (checked) SendMessageW(h, BM_SETCHECK, BST_CHECKED, 0);
    return (void*)h;
}

void* np_gui_separator(void* wh, int64_t x, int64_t y, int64_t width, int64_t height, int64_t vertical) {
    NpGuiWindow* w = (NpGuiWindow*)wh;
    DWORD style = WS_CHILD | WS_VISIBLE | (vertical ? SS_ETCHEDVERT : SS_ETCHEDHORZ);
    HWND h = CreateWindowExW(0, L"STATIC", L"", style,
                             (int)x, (int)y, (int)width, (int)height,
                             w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    return (void*)h;
}

void* np_gui_hyperlink(void* wh, const char* markup, int64_t x, int64_t y, int64_t width, int64_t height) {
    NpGuiWindow* w = (NpGuiWindow*)wh;
    wchar_t* wt = np_gui_u8_to_w(markup ? markup : "");
    HWND h = CreateWindowExW(0, WC_LINK, wt, WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                             (int)x, (int)y, (int)width, (int)height,
                             w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    if (!h) {
        h = CreateWindowExW(0, L"STATIC", wt, WS_CHILD | WS_VISIBLE | SS_NOTIFY,
                            (int)x, (int)y, (int)width, (int)height,
                            w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    }
    free(wt);
    np_gui_apply_font(w, h);
    return (void*)h;
}

void np_gui_hyperlink_on_click(void* lh, void* fn_ptr) {
    if (!lh) return;
    NpGuiWindow* root = (NpGuiWindow*)np_gui_ctrl_owner_window(lh);
    if (!root) return;
    NpGuiCmdEntry* e = (NpGuiCmdEntry*)calloc(1, sizeof(NpGuiCmdEntry));
    e->kind = 15;
    e->hwnd = (HWND)lh;
    e->sfn = (NpGuiStrFn)fn_ptr;
    e->next = root->cmds;
    root->cmds = e;
}

void* np_gui_datepicker(void* wh, int64_t x, int64_t y, int64_t width, int64_t height) {
    NpGuiWindow* w = (NpGuiWindow*)wh;
    HWND h = CreateWindowExW(0, DATETIMEPICK_CLASSW, L"",
                             WS_CHILD | WS_VISIBLE | DTS_SHORTDATEFORMAT,
                             (int)x, (int)y, (int)width, (int)height,
                             w->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    np_gui_apply_font(w, h);
    return (void*)h;
}

char* np_gui_datepicker_get(void* dh) {
    if (!dh) return np_gui_strdup_gc("");
    SYSTEMTIME st;
    memset(&st, 0, sizeof(st));
    if (DateTime_GetSystemtime((HWND)dh, &st) == GDT_VALID) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%04d-%02d-%02d", st.wYear, st.wMonth, st.wDay);
        return np_gui_strdup_gc(buf);
    }
    return np_gui_strdup_gc("");
}

void np_gui_datepicker_set(void* dh, int64_t year, int64_t month, int64_t day) {
    if (!dh) return;
    SYSTEMTIME st;
    memset(&st, 0, sizeof(st));
    st.wYear = (WORD)year;
    st.wMonth = (WORD)month;
    st.wDay = (WORD)day;
    DateTime_SetSystemtime((HWND)dh, GDT_VALID, &st);
}

void np_gui_datepicker_on_change(void* dh, void* fn_ptr) {
    if (!dh) return;
    NpGuiWindow* root = (NpGuiWindow*)np_gui_ctrl_owner_window(dh);
    if (!root) return;
    NpGuiCmdEntry* e = (NpGuiCmdEntry*)calloc(1, sizeof(NpGuiCmdEntry));
    e->kind = 16;
    e->hwnd = (HWND)dh;
    e->sfn = (NpGuiStrFn)fn_ptr;
    e->next = root->cmds;
    root->cmds = e;
}

void* np_gui_tray_new(void* wh, const char* tooltip, void* icon) {
    if (!wh) return NULL;
    NpGuiWindow* w = ((NpGuiWindow*)wh)->root ? ((NpGuiWindow*)wh)->root : (NpGuiWindow*)wh;
    if (!w->hwnd) return NULL;
    int slot = -1;
    for (int i = 0; i < 16; ++i) {
        if (!g_tray_icons[i].active) { slot = i; break; }
    }
    if (slot < 0) return NULL;
    NpGuiTrayIcon* ti = &g_tray_icons[slot];
    memset(ti, 0, sizeof(*ti));
    ti->active = 1;
    ti->uid = g_tray_next_uid++;
    ti->owner_hwnd = w->hwnd;
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = w->hwnd;
    nid.uID = ti->uid;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = NP_GUI_WM_TRAY;
    nid.hIcon = icon ? (HICON)icon : LoadIconW(NULL, MAKEINTRESOURCEW(32512));
    wchar_t* wt = np_gui_u8_to_w(tooltip ? tooltip : "");
    wcsncpy_s(nid.szTip, 128, wt, _TRUNCATE);
    free(wt);
    Shell_NotifyIconW(NIM_ADD, &nid);
    return (void*)ti;
}

void np_gui_tray_set_tooltip(void* tih, const char* tooltip) {
    if (!tih) return;
    NpGuiTrayIcon* ti = (NpGuiTrayIcon*)tih;
    if (!ti->active) return;
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = ti->owner_hwnd;
    nid.uID = ti->uid;
    nid.uFlags = NIF_TIP;
    wchar_t* wt = np_gui_u8_to_w(tooltip ? tooltip : "");
    wcsncpy_s(nid.szTip, 128, wt, _TRUNCATE);
    free(wt);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void np_gui_tray_show_balloon(void* tih, const char* title, const char* msg) {
    if (!tih) return;
    NpGuiTrayIcon* ti = (NpGuiTrayIcon*)tih;
    if (!ti->active) return;
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = ti->owner_hwnd;
    nid.uID = ti->uid;
    nid.uFlags = NIF_INFO;
    wchar_t* wt = np_gui_u8_to_w(title ? title : "");
    wchar_t* wm = np_gui_u8_to_w(msg ? msg : "");
    wcsncpy_s(nid.szInfoTitle, 64, wt, _TRUNCATE);
    wcsncpy_s(nid.szInfo, 256, wm, _TRUNCATE);
    free(wt);
    free(wm);
    nid.dwInfoFlags = NIIF_INFO;
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void np_gui_tray_on_click(void* tih, void* fn_ptr) {
    if (!tih) return;
    ((NpGuiTrayIcon*)tih)->on_click = (NpGuiClickFn)fn_ptr;
}

void np_gui_tray_set_menu(void* tih, void* hmenu) {
    if (!tih) return;
    ((NpGuiTrayIcon*)tih)->menu = (HMENU)hmenu;
}

void np_gui_tray_remove(void* tih) {
    if (!tih) return;
    NpGuiTrayIcon* ti = (NpGuiTrayIcon*)tih;
    if (!ti->active) return;
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = ti->owner_hwnd;
    nid.uID = ti->uid;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    ti->active = 0;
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
            if (!SetClipboardData(CF_UNICODETEXT, hg)) {
                GlobalFree(hg);
            }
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
    NpGuiCmdEntry** pp = &w->cmds;
    while (*pp) {
        if ((*pp)->kind == 8 && (*pp)->id == (int)timer_id) {
            NpGuiCmdEntry* dead = *pp;
            *pp = dead->next;
            free(dead);
            break;
        }
        pp = &(*pp)->next;
    }
}

void np_gui_window_center(void* wh) {
    if (!wh) return;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    RECT rc;
    GetWindowRect(w->hwnd, &rc);
    int ww = rc.right - rc.left;
    int whh = rc.bottom - rc.top;
    HMONITOR mon = MonitorFromWindow(w->hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        RECT wr = mi.rcWork;
        int x = wr.left + ((wr.right - wr.left) - ww) / 2;
        int y = wr.top + ((wr.bottom - wr.top) - whh) / 2;
        SetWindowPos(w->hwnd, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    } else {
        int sw = GetSystemMetrics(SM_CXSCREEN);
        int sh = GetSystemMetrics(SM_CYSCREEN);
        SetWindowPos(w->hwnd, NULL, (sw - ww) / 2, (sh - whh) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    }
}

double np_gui_dpi_scale(void* wh) {
    if (!wh) return 1.0;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    UINT dpi = 96;
    if (w->hwnd) {
        typedef UINT (WINAPI *GetDpiForWindowFn)(HWND);
        HMODULE u32 = GetModuleHandleA("user32.dll");
        if (u32) {
            GetDpiForWindowFn fn = (GetDpiForWindowFn)(void*)GetProcAddress(u32, "GetDpiForWindow");
            if (fn) dpi = fn(w->hwnd);
        }
    }
    return dpi > 0 ? (double)dpi / 96.0 : 1.0;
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

int64_t np_gui_window_is_alive(void* wh) {
    if (!wh) return 0;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    return (w->hwnd && !w->modal_deferred_destroy && IsWindow(w->hwnd)) ? 1 : 0;
}

void np_gui_window_on_resize(void* wh, void* fn_ptr) {
    if (!wh) return;
    NpGuiWindow* w = (NpGuiWindow*)wh;
    w->on_resize_fn = (NpGuiResizeFn)fn_ptr;
    if (w->on_resize_fn && w->hwnd) {
        RECT rc;
        if (GetClientRect(w->hwnd, &rc)) {
            int cw = rc.right - rc.left;
            int ch = rc.bottom - rc.top;
            if (cw > 0 && ch > 0) np_gui_invoke_resize_cb((void*)w->on_resize_fn, (int64_t)cw, (int64_t)ch);
        }
    }
}

/* ---- Phase 2: Control Ergonomics (Enabled, Visible, Bounds, Focus, Placeholder, Tooltip) ---- */
void np_gui_ctrl_set_enabled(void* ctrl, int64_t enabled) {
    if (!ctrl) return;
    EnableWindow((HWND)ctrl, enabled ? TRUE : FALSE);
    HWND ud = (HWND)GetPropW((HWND)ctrl, L"NpSpinUpDown");
    if (ud) EnableWindow(ud, enabled ? TRUE : FALSE);
}

void np_gui_ctrl_set_visible(void* ctrl, int64_t visible) {
    if (!ctrl) return;
    ShowWindow((HWND)ctrl, visible ? SW_SHOW : SW_HIDE);
    HWND ud = (HWND)GetPropW((HWND)ctrl, L"NpSpinUpDown");
    if (ud) ShowWindow(ud, visible ? SW_SHOW : SW_HIDE);
}

void np_gui_ctrl_set_bounds(void* ctrl, int64_t x, int64_t y, int64_t w, int64_t h) {
    if (!ctrl) return;
    HWND ud = (HWND)GetPropW((HWND)ctrl, L"NpSpinUpDown");
    if (ud) {
        int udw = 18;
        int ew = (int)(w > udw + 4 ? w - udw : w);
        MoveWindow((HWND)ctrl, (int)x, (int)y, ew, (int)h, TRUE);
        MoveWindow(ud, (int)x + ew, (int)y, udw, (int)h, TRUE);
    } else {
        MoveWindow((HWND)ctrl, (int)x, (int)y, (int)w, (int)h, TRUE);
    }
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
        if (e && e->fn) np_gui_invoke_click_cb((void*)e->fn, 0);
        return 0;
    }
    if (msg == WM_KEYDOWN && (wp == VK_UP || wp == VK_DOWN || wp == VK_ESCAPE)) {
        if (e && e->key_fn) {
            np_gui_invoke_click_cb((void*)e->key_fn, (int64_t)wp);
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
int64_t np_gui_menu_add_item_icon(void* w, void* p, const char* l, const char* ic, void* f) { (void)w;(void)p;(void)l;(void)ic;(void)f; return 0; }
int64_t np_gui_imagelist_add_bitmap(void* il, void* b) { (void)il;(void)b; return -1; }
int64_t np_gui_menu_add_item(void* w, void* p, const char* l, void* f) { (void)w;(void)p;(void)l;(void)f; return 0; }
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
int64_t np_gui_window_is_alive(void* w) { (void)w; return 0; }
void np_gui_window_on_resize(void* w, void* f) { (void)w;(void)f; }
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
void* np_gui_window_root(void* w) { (void)w; return NULL; }
int64_t np_gui_window_client_rect(void* w, int64_t k) { (void)w;(void)k; return 0; }
void np_gui_table_select_row(void* t, int64_t r) { (void)t;(void)r; }
int64_t np_gui_table_row_count(void* t) { (void)t; return 0; }
void np_gui_table_set_cell(void* t, int64_t r, int64_t c, const char* s) { (void)t;(void)r;(void)c;(void)s; }
void np_gui_slider_set(void* c, int64_t v) { (void)c;(void)v; }
int64_t np_gui_select_get_index(void* c) { (void)c; return -1; }
void np_gui_select_set_index(void* c, int64_t i) { (void)c;(void)i; }
void np_gui_select_set_options(void* c, const char* o) { (void)c;(void)o; }
double np_gui_dpi_scale(void* w) { (void)w; return 1.0; }
void* np_gui_ctrl_owner_window(void* c) { (void)c; return NULL; }
void np_gui_ctrl_on_change(void* c, void* f) { (void)c;(void)f; }
void np_gui_tabs_on_change(void* t, void* f) { (void)t;(void)f; }
void np_gui_post_lock(void) {}
void np_gui_post_unlock(void) {}
int64_t np_gui_window_post(void* w, int64_t s) { (void)w;(void)s; return 0; }
void np_gui_menu_set_item_enabled(void* p, int64_t i, int64_t e) { (void)p;(void)i;(void)e; }
void np_gui_menu_set_item_checked(void* p, int64_t i, int64_t c) { (void)p;(void)i;(void)c; }
int64_t np_gui_menu_is_item_enabled(void* p, int64_t i) { (void)p;(void)i; return 0; }
int64_t np_gui_menu_is_item_checked(void* p, int64_t i) { (void)p;(void)i; return 0; }
void np_gui_menu_set_item_text(void* w, void* p, int64_t i, const char* t) { (void)w;(void)p;(void)i;(void)t; }
void* np_gui_scroll_panel_new(void* w, int64_t x, int64_t y, int64_t wi, int64_t hi, int64_t ch) { (void)w;(void)x;(void)y;(void)wi;(void)hi;(void)ch; return NULL; }
void* np_gui_scroll_panel_content(void* s) { (void)s; return NULL; }
void* np_gui_scroll_panel_hwnd(void* s) { (void)s; return NULL; }
void np_gui_scroll_panel_set_content_height(void* s, int64_t ch) { (void)s;(void)ch; }
void np_gui_scroll_panel_scroll_to(void* s, int64_t y) { (void)s;(void)y; }
int64_t np_gui_scroll_panel_scroll_y(void* s) { (void)s; return 0; }
int64_t np_gui_is_system_dark_mode(void) { return 0; }
void np_gui_set_font(void* c, const char* f, int64_t s, int64_t b, int64_t i) { (void)c;(void)f;(void)s;(void)b;(void)i; }
char* np_gui_table_get_cell(void* t, int64_t r, int64_t c) { (void)t;(void)r;(void)c; return np_gui_strdup_gc(""); }
void np_gui_table_remove_row(void* t, int64_t r) { (void)t;(void)r; }
void np_gui_table_sort(void* t, int64_t c, int64_t a) { (void)t;(void)c;(void)a; }
void np_gui_table_on_dbl_click(void* w, void* t, void* f) { (void)w;(void)t;(void)f; }
void np_gui_table_set_sortable(void* w, void* t, int64_t e) { (void)w;(void)t;(void)e; }
void* np_gui_tree_selected_item(void* tv) { (void)tv; return NULL; }
char* np_gui_tree_item_text(void* tv, void* it) { (void)tv;(void)it; return np_gui_strdup_gc(""); }
void np_gui_tree_set_item_text(void* tv, void* it, const char* s) { (void)tv;(void)it;(void)s; }
void np_gui_tree_collapse(void* tv, void* it) { (void)tv;(void)it; }
void np_gui_tree_remove_item(void* tv, void* it) { (void)tv;(void)it; }
void np_gui_tree_on_dbl_click(void* w, void* tv, void* f) { (void)w;(void)tv;(void)f; }
int64_t np_gui_tabs_selected(void* t) { (void)t; return -1; }
void np_gui_tabs_select(void* t, int64_t i) { (void)t;(void)i; }
int64_t np_gui_tabs_count(void* t) { (void)t; return 0; }
void* np_gui_tabs_add_tab(void* t, const char* n) { (void)t;(void)n; return NULL; }
void np_gui_tabs_remove_tab(void* t, int64_t i) { (void)t;(void)i; }
void np_gui_tabs_set_title(void* t, int64_t i, const char* n) { (void)t;(void)i;(void)n; }
void* np_gui_listbox(void* w, int64_t x, int64_t y, int64_t wi, int64_t hi) { (void)w;(void)x;(void)y;(void)wi;(void)hi; return NULL; }
void np_gui_listbox_add(void* l, const char* t) { (void)l;(void)t; }
void np_gui_listbox_clear(void* l) { (void)l; }
int64_t np_gui_listbox_count(void* l) { (void)l; return 0; }
char* np_gui_listbox_get(void* l, int64_t i) { (void)l;(void)i; return np_gui_strdup_gc(""); }
void np_gui_listbox_remove(void* l, int64_t i) { (void)l;(void)i; }
int64_t np_gui_listbox_selected(void* l) { (void)l; return -1; }
void np_gui_listbox_select(void* l, int64_t i) { (void)l;(void)i; }
void np_gui_listbox_on_dbl_click(void* l, void* f) { (void)l;(void)f; }
void* np_gui_spinbox(void* w, int64_t x, int64_t y, int64_t wi, int64_t hi, int64_t mn, int64_t mx, int64_t v) { (void)w;(void)x;(void)y;(void)wi;(void)hi;(void)mn;(void)mx;(void)v; return NULL; }
int64_t np_gui_spinbox_get(void* s) { (void)s; return 0; }
void np_gui_spinbox_set(void* s, int64_t v) { (void)s;(void)v; }
void np_gui_spinbox_set_range(void* s, int64_t mn, int64_t mx) { (void)s;(void)mn;(void)mx; }
void* np_gui_spinbox_hwnd(void* s) { (void)s; return NULL; }
void np_gui_spinbox_set_bounds(void* s, int64_t x, int64_t y, int64_t w, int64_t h) { (void)s;(void)x;(void)y;(void)w;(void)h; }
void np_gui_spinbox_set_visible(void* s, int64_t v) { (void)s;(void)v; }
void np_gui_spinbox_set_enabled(void* s, int64_t e) { (void)s;(void)e; }
void* np_gui_radio(void* w, const char* t, int64_t x, int64_t y, int64_t wi, int64_t hi, int64_t c, int64_t g) { (void)w;(void)t;(void)x;(void)y;(void)wi;(void)hi;(void)c;(void)g; return NULL; }
void* np_gui_separator(void* w, int64_t x, int64_t y, int64_t wi, int64_t hi, int64_t v) { (void)w;(void)x;(void)y;(void)wi;(void)hi;(void)v; return NULL; }
void* np_gui_hyperlink(void* w, const char* m, int64_t x, int64_t y, int64_t wi, int64_t hi) { (void)w;(void)m;(void)x;(void)y;(void)wi;(void)hi; return NULL; }
void np_gui_hyperlink_on_click(void* l, void* f) { (void)l;(void)f; }
void* np_gui_datepicker(void* w, int64_t x, int64_t y, int64_t wi, int64_t hi) { (void)w;(void)x;(void)y;(void)wi;(void)hi; return NULL; }
char* np_gui_datepicker_get(void* d) { (void)d; return np_gui_strdup_gc(""); }
void np_gui_datepicker_set(void* d, int64_t y, int64_t m, int64_t da) { (void)d;(void)y;(void)m;(void)da; }
void np_gui_datepicker_on_change(void* d, void* f) { (void)d;(void)f; }
void* np_gui_tray_new(void* w, const char* t, void* i) { (void)w;(void)t;(void)i; return NULL; }
void np_gui_tray_set_tooltip(void* t, const char* s) { (void)t;(void)s; }
void np_gui_tray_show_balloon(void* t, const char* ti, const char* m) { (void)t;(void)ti;(void)m; }
void np_gui_tray_on_click(void* t, void* f) { (void)t;(void)f; }
void np_gui_tray_set_menu(void* t, void* m) { (void)t;(void)m; }
void np_gui_tray_remove(void* t) { (void)t; }
#endif
