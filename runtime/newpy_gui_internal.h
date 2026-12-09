/* =========================================================================
 * NewPy Runtime: Internal Shared Definitions for Native Win32 GUI Modules
 * Shared by newpy_gui.c, newpy_gui_dock.c, and newpy_gui_propgrid.c.
 * ========================================================================= */
#ifndef NEWPY_GUI_INTERNAL_H
#define NEWPY_GUI_INTERNAL_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void* np_alloc(int64_t bytes);
extern void np_throw(const char* msg);
extern char* np_strdup_gc(const char* s);
char* np_gui_strdup_gc(const char* s);

typedef void (*NpGuiClosureDispatchFn)(int64_t);
typedef int64_t (*NpGuiCloseClosureDispatchFn)(int64_t);
typedef void (*NpGuiResizeClosureDispatchFn)(int64_t, int64_t, int64_t);
typedef void (*NpGuiStrClosureDispatchFn)(int64_t, const char*);
typedef void (*NpGuiIntClosureDispatchFn)(int64_t, int64_t);
typedef void (*NpGuiInt2ClosureDispatchFn)(int64_t, int64_t, int64_t);
typedef void (*NpGuiInt3ClosureDispatchFn)(int64_t, int64_t, int64_t, int64_t);
typedef void (*NpGuiDestroyDispatchFn)(void*);
void np_gui_set_closure_dispatcher(void* dispatch_fn);
void* np_gui_make_closure_token(int64_t id);
void np_gui_set_close_closure_dispatcher(void* dispatch_fn);
void* np_gui_make_close_closure_token(int64_t id);
void np_gui_set_resize_closure_dispatcher(void* dispatch_fn);
void* np_gui_make_resize_closure_token(int64_t id);
void np_gui_set_str_closure_dispatcher(void* dispatch_fn);
void* np_gui_make_str_closure_token(int64_t id);
void np_gui_set_int_closure_dispatcher(void* dispatch_fn);
void* np_gui_make_int_closure_token(int64_t id);
void np_gui_set_int2_closure_dispatcher(void* dispatch_fn);
void* np_gui_make_int2_closure_token(int64_t id);
void np_gui_set_int3_closure_dispatcher(void* dispatch_fn);
void* np_gui_make_int3_closure_token(int64_t id);
void np_gui_set_destroy_dispatcher(void* dispatch_fn);
void np_gui_set_post_dispatcher(void* dispatch_fn);
void np_gui_invoke_void_cb(void* cb);
void np_gui_invoke_click_cb(void* cb, int64_t arg);
void np_gui_invoke_int_cb(void* cb, int64_t arg);
void np_gui_invoke_int2_cb(void* cb, int64_t a, int64_t b);
void np_gui_invoke_int3_cb(void* cb, int64_t a, int64_t b, int64_t c);
int np_gui_dispatch_if_token(void* cb);
void np_gui_invoke_void_cb(void* cb);
void np_gui_invoke_click_cb(void* cb, int64_t arg);
void np_gui_invoke_str_cb(void* cb, const char* arg);
int64_t np_gui_invoke_close_cb(void* cb);
void np_gui_invoke_resize_cb(void* cb, int64_t w, int64_t h);

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commdlg.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>

wchar_t* np_gui_u8_to_w(const char* s);
char* np_gui_w_to_u8_gc(const wchar_t* w);

typedef void (*NpGuiClickFn)(int64_t);
typedef void (*NpGuiStrFn)(const char*);
typedef void (*NpGuiCmd2Fn)(int64_t, int64_t);
typedef void (*NpGuiNotifyFn)(void*);
typedef int64_t (*NpGuiWndProcFn)(void*, int64_t, int64_t, int64_t);
typedef int64_t (*NpGuiCloseFn)(void);
typedef void (*NpGuiResizeFn)(int64_t, int64_t);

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
    int modal_owner_disabled;
    int modal_deferred_destroy;
    NpGuiCloseFn on_close_fn;
    NpGuiResizeFn on_resize_fn;
    NpGuiStrFn on_drop_fn;
    HWND comp_lb;
    NpGuiStrFn comp_cb;
    NpGuiCmdEntry* cmds;
    NpGuiAnchorEntry* anchors;
} NpGuiWindow;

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

extern NpGuiTheme g_np_theme;

int np_gui_ctx_show(void* key, HWND owner, POINT pt, int64_t int_arg, const char* str_arg);
void* np_gui_panel_new(void* wh, int64_t x, int64_t y, int64_t width, int64_t height, int64_t border);
char* np_gui_get_text(void* ch);
void np_gui_set_text(void* ch, const char* text);
#endif /* _WIN32 */

#endif /* NEWPY_GUI_INTERNAL_H */
