/* =========================================================================
 * NewPy Runtime: Native Desktop WebView2 GUI + OS Dialogs (Milestone 18)
 * Zero external SDK or DLL dependencies on Windows 10/11.
 * ========================================================================= */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Implemented in newpy_rt.c */
typedef void (*NpGcFinalizer)(void* payload);
extern void* np_alloc(int64_t bytes);
extern void* np_alloc_finalizable(int64_t bytes, NpGcFinalizer finalizer);
extern void np_gc_set_finalizer(void* payload, NpGcFinalizer finalizer);
extern void np_throw(const char* msg);

static char* np_wv_strdup_gc(const char* s) {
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
#pragma comment(lib, "user32.lib")

/* ---- UTF-8 <-> UTF-16 helpers ---- */
static wchar_t* np_utf8_to_wide(const char* s) {
    if (!s) s = "";
    int needed = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (needed <= 0) needed = 1;
    wchar_t* w = (wchar_t*)calloc((size_t)needed, sizeof(wchar_t));
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, needed);
    return w;
}

static char* np_wide_to_utf8_malloc(const wchar_t* w) {
    if (!w) w = L"";
    int needed = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (needed <= 0) needed = 1;
    char* out = (char*)calloc((size_t)needed, 1);
    if (out) WideCharToMultiByte(CP_UTF8, 0, w, -1, out, needed, NULL, NULL);
    return out;
}

/* ---- Dynamic Win32/OLE/ComDlg loaders (avoid extra link libs) ---- */
typedef HRESULT (WINAPI *CoInitExFn)(LPVOID, DWORD);
typedef void (WINAPI *CoTaskMemFreeFn)(LPVOID);
typedef BOOL (WINAPI *GetOpenSaveFn)(LPOPENFILENAMEW);

static void np_ole_init(void) {
    static int inited = 0;
    if (inited) return;
    inited = 1;
    HMODULE ole = LoadLibraryA("ole32.dll");
    if (ole) {
        CoInitExFn fn = (CoInitExFn)GetProcAddress(ole, "CoInitializeEx");
        if (fn) fn(NULL, 2 /* COINIT_APARTMENTTHREADED */);
    }
}

static void np_co_task_mem_free(void* p) {
    if (!p) return;
    static CoTaskMemFreeFn fn = NULL;
    static int tried = 0;
    if (!tried) {
        tried = 1;
        HMODULE ole = LoadLibraryA("ole32.dll");
        if (ole) fn = (CoTaskMemFreeFn)GetProcAddress(ole, "CoTaskMemFree");
    }
    if (fn) fn(p);
}

/* ---- Minimal WebView2 COM ABI definitions ---- */
typedef struct { int64_t value; } NpEventRegToken;

typedef struct NpIUnknownVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(void*, const GUID*, void**);
    ULONG   (STDMETHODCALLTYPE *AddRef)(void*);
    ULONG   (STDMETHODCALLTYPE *Release)(void*);
} NpIUnknownVtbl;

typedef struct NpIUnknown {
    NpIUnknownVtbl* lpVtbl;
} NpIUnknown;

typedef struct NpWebView2SettingsVtbl {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *get_IsScriptEnabled)(void*, BOOL*);
    HRESULT (STDMETHODCALLTYPE *put_IsScriptEnabled)(void*, BOOL);
    HRESULT (STDMETHODCALLTYPE *get_IsWebMessageEnabled)(void*, BOOL*);
    HRESULT (STDMETHODCALLTYPE *put_IsWebMessageEnabled)(void*, BOOL);
    HRESULT (STDMETHODCALLTYPE *get_AreDefaultScriptDialogsEnabled)(void*, BOOL*);
    HRESULT (STDMETHODCALLTYPE *put_AreDefaultScriptDialogsEnabled)(void*, BOOL);
    HRESULT (STDMETHODCALLTYPE *get_IsStatusBarEnabled)(void*, BOOL*);
    HRESULT (STDMETHODCALLTYPE *put_IsStatusBarEnabled)(void*, BOOL);
    HRESULT (STDMETHODCALLTYPE *get_AreDevToolsEnabled)(void*, BOOL*);
    HRESULT (STDMETHODCALLTYPE *put_AreDevToolsEnabled)(void*, BOOL);
    HRESULT (STDMETHODCALLTYPE *get_AreDefaultContextMenusEnabled)(void*, BOOL*);
    HRESULT (STDMETHODCALLTYPE *put_AreDefaultContextMenusEnabled)(void*, BOOL);
} NpWebView2SettingsVtbl;

typedef struct { NpWebView2SettingsVtbl* lpVtbl; } NpWebView2Settings;

typedef struct NpWebMsgArgsVtbl {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *get_Source)(void*, LPWSTR*);
    HRESULT (STDMETHODCALLTYPE *get_WebMessageAsJson)(void*, LPWSTR*);
    HRESULT (STDMETHODCALLTYPE *TryGetWebMessageAsString)(void*, LPWSTR*);
} NpWebMsgArgsVtbl;

typedef struct { NpWebMsgArgsVtbl* lpVtbl; } NpWebMsgArgs;

typedef struct NpNavStartingArgsVtbl {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *get_Uri)(void*, LPWSTR*);
    HRESULT (STDMETHODCALLTYPE *get_IsUserInitiated)(void*, BOOL*);
    HRESULT (STDMETHODCALLTYPE *get_IsRedirected)(void*, BOOL*);
    HRESULT (STDMETHODCALLTYPE *get_RequestHeaders)(void*, void**);
    HRESULT (STDMETHODCALLTYPE *get_Cancel)(void*, BOOL*);
    HRESULT (STDMETHODCALLTYPE *put_Cancel)(void*, BOOL);
    HRESULT (STDMETHODCALLTYPE *get_NavigationId)(void*, uint64_t*);
} NpNavStartingArgsVtbl;

typedef struct { NpNavStartingArgsVtbl* lpVtbl; } NpNavStartingArgs;

typedef struct NpNavCompletedArgsVtbl {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *get_IsSuccess)(void*, BOOL*);
    HRESULT (STDMETHODCALLTYPE *get_WebErrorStatus)(void*, int*);
    HRESULT (STDMETHODCALLTYPE *get_NavigationId)(void*, uint64_t*);
} NpNavCompletedArgsVtbl;

typedef struct { NpNavCompletedArgsVtbl* lpVtbl; } NpNavCompletedArgs;

typedef struct {
    uint8_t A;
    uint8_t R;
    uint8_t G;
    uint8_t B;
} NpWebViewColor;

typedef struct NpNewWindowArgsVtbl {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *get_Uri)(void*, LPWSTR*);
    HRESULT (STDMETHODCALLTYPE *put_NewWindow)(void*, void*);
    HRESULT (STDMETHODCALLTYPE *get_NewWindow)(void*, void**);
    HRESULT (STDMETHODCALLTYPE *put_Handled)(void*, BOOL);
    HRESULT (STDMETHODCALLTYPE *get_Handled)(void*, BOOL*);
} NpNewWindowArgsVtbl;

typedef struct { NpNewWindowArgsVtbl* lpVtbl; } NpNewWindowArgs;

typedef struct NpWebView2Vtbl {
    NpIUnknownVtbl base;                                                            /* 0..2 */
    HRESULT (STDMETHODCALLTYPE *get_Settings)(void*, NpWebView2Settings**);        /* 3 */
    HRESULT (STDMETHODCALLTYPE *get_Source)(void*, LPWSTR*);                        /* 4 */
    HRESULT (STDMETHODCALLTYPE *Navigate)(void*, LPCWSTR);                          /* 5 */
    HRESULT (STDMETHODCALLTYPE *NavigateToString)(void*, LPCWSTR);                  /* 6 */
    HRESULT (STDMETHODCALLTYPE *add_NavigationStarting)(void*, void*, NpEventRegToken*); /* 7 */
    HRESULT (STDMETHODCALLTYPE *remove_NavigationStarting)(void*, NpEventRegToken); /* 8 */
    void* _pad9_14[6];                                                              /* 9..14 */
    HRESULT (STDMETHODCALLTYPE *add_NavigationCompleted)(void*, void*, NpEventRegToken*); /* 15 */
    HRESULT (STDMETHODCALLTYPE *remove_NavigationCompleted)(void*, NpEventRegToken); /* 16 */
    void* _pad17_26[10];                                                            /* 17..26 */
    HRESULT (STDMETHODCALLTYPE *AddScriptToExecuteOnDocumentCreated)(void*, LPCWSTR, void*); /* 27 */
    HRESULT (STDMETHODCALLTYPE *RemoveScriptToExecuteOnDocumentCreated)(void*, LPCWSTR); /* 28 */
    HRESULT (STDMETHODCALLTYPE *ExecuteScript)(void*, LPCWSTR, void*);              /* 29 */
    HRESULT (STDMETHODCALLTYPE *CapturePreview)(void*, uint32_t, void*, void*);     /* 30 */
    HRESULT (STDMETHODCALLTYPE *Reload)(void*);                                     /* 31 */
    void* _pad32_33[2];                                                             /* 32..33 */
    HRESULT (STDMETHODCALLTYPE *add_WebMessageReceived)(void*, void*, NpEventRegToken*); /* 34 */
    void* _pad35;                                                                   /* 35 */
    void* _pad36_39[4];                                                             /* 36..39 */
    HRESULT (STDMETHODCALLTYPE *GoBack)(void*);                                     /* 40 */
    HRESULT (STDMETHODCALLTYPE *GoForward)(void*);                                  /* 41 */
    void* _pad42;                                                                   /* 42 */
    HRESULT (STDMETHODCALLTYPE *Stop)(void*);                                       /* 43 */
    HRESULT (STDMETHODCALLTYPE *add_NewWindowRequested)(void*, void*, NpEventRegToken*); /* 44 */
    void* _pad45;                                                                   /* 45 */
    HRESULT (STDMETHODCALLTYPE *add_DocumentTitleChanged)(void*, void*, NpEventRegToken*); /* 46 */
    void* _pad47;                                                                   /* 47 */
    HRESULT (STDMETHODCALLTYPE *get_DocumentTitle)(void*, LPWSTR*);                 /* 48 */
    void* _pad49_50[2];                                                             /* 49..50 */
    HRESULT (STDMETHODCALLTYPE *OpenDevToolsWindow)(void*);                         /* 51 */
    void* _pad52_54[3];                                                             /* 52..54 */
    HRESULT (STDMETHODCALLTYPE *add_WebResourceRequested)(void*, void*, NpEventRegToken*); /* 55 */
    HRESULT (STDMETHODCALLTYPE *remove_WebResourceRequested)(void*, NpEventRegToken); /* 56 */
    HRESULT (STDMETHODCALLTYPE *AddWebResourceRequestedFilter)(void*, LPCWSTR, uint32_t); /* 57 */
    HRESULT (STDMETHODCALLTYPE *RemoveWebResourceRequestedFilter)(void*, LPCWSTR, uint32_t); /* 58 */
    void* _pad59_60[2];                                                             /* 59..60 */
} NpWebView2Vtbl;

typedef struct { NpWebView2Vtbl* lpVtbl; } NpWebView2;

typedef struct NpWebView2_3Vtbl {
    NpWebView2Vtbl base;                                                            /* 0..60 */
    void* _pad61_67[7];                                                             /* 61..67: ICoreWebView2_2 */
    void* _pad68_70[3];                                                             /* 68..70: TrySuspend, Resume, get_IsSuspended */
    HRESULT (STDMETHODCALLTYPE *SetVirtualHostNameToFolderMapping)(void*, LPCWSTR, LPCWSTR, uint32_t); /* 71 */
    HRESULT (STDMETHODCALLTYPE *ClearVirtualHostNameToFolderMapping)(void*, LPCWSTR); /* 72 */
} NpWebView2_3Vtbl;

typedef struct { NpWebView2_3Vtbl* lpVtbl; } NpWebView2_3;

static const GUID NP_IID_ICoreWebView2_3 = {
    0xA0D6DF20, 0x3B92, 0x416D, { 0xAA, 0x0C, 0x43, 0x7A, 0x9C, 0x72, 0x78, 0x57 }
};

typedef struct NpWebView2_7Vtbl {
    NpWebView2_3Vtbl base;                                                          /* 0..72 */
    void* _pad73_79[7];                                                             /* 73..76 (_4), 77..78 (_5), 79 (_6) */
    HRESULT (STDMETHODCALLTYPE *PrintToPdf)(void*, LPCWSTR, void*, void*);          /* 80 */
} NpWebView2_7Vtbl;

typedef struct { NpWebView2_7Vtbl* lpVtbl; } NpWebView2_7;

static const GUID NP_IID_ICoreWebView2_7 = {
    0x79C24D83, 0x09A3, 0x45AE, { 0x94, 0x18, 0x48, 0x7F, 0x32, 0xA5, 0x87, 0x40 }
};

typedef struct NpWebResourceReqVtbl {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *get_Uri)(void*, LPWSTR*);
} NpWebResourceReqVtbl;

typedef struct { NpWebResourceReqVtbl* lpVtbl; } NpWebResourceReq;

typedef struct NpWebResourceArgsVtbl {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *get_Request)(void*, NpWebResourceReq**);
    HRESULT (STDMETHODCALLTYPE *get_Response)(void*, void**);
    HRESULT (STDMETHODCALLTYPE *put_Response)(void*, void*);
} NpWebResourceArgsVtbl;

typedef struct { NpWebResourceArgsVtbl* lpVtbl; } NpWebResourceArgs;

typedef struct NpWebView2ControllerVtbl {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *get_IsVisible)(void*, BOOL*);                      /* 3 */
    HRESULT (STDMETHODCALLTYPE *put_IsVisible)(void*, BOOL);                       /* 4 */
    HRESULT (STDMETHODCALLTYPE *get_Bounds)(void*, RECT*);                         /* 5 */
    HRESULT (STDMETHODCALLTYPE *put_Bounds)(void*, RECT);                          /* 6 */
    HRESULT (STDMETHODCALLTYPE *get_ZoomFactor)(void*, double*);                   /* 7 */
    HRESULT (STDMETHODCALLTYPE *put_ZoomFactor)(void*, double);                    /* 8 */
    void* _pad9_23[15];                                                            /* 9..23 */
    HRESULT (STDMETHODCALLTYPE *Close)(void*);                                     /* 24 */
    HRESULT (STDMETHODCALLTYPE *get_CoreWebView2)(void*, NpWebView2**);            /* 25 */
} NpWebView2ControllerVtbl;

typedef struct { NpWebView2ControllerVtbl* lpVtbl; } NpWebView2Controller;

typedef struct NpWebView2Controller2Vtbl {
    NpWebView2ControllerVtbl base;                                                 /* 0..25 */
    HRESULT (STDMETHODCALLTYPE *get_DefaultBackgroundColor)(void*, NpWebViewColor*); /* 26 */
    HRESULT (STDMETHODCALLTYPE *put_DefaultBackgroundColor)(void*, NpWebViewColor);  /* 27 */
} NpWebView2Controller2Vtbl;

typedef struct { NpWebView2Controller2Vtbl* lpVtbl; } NpWebView2Controller2;

static const GUID NP_IID_ICoreWebView2Controller2 = {
    0xC979903E, 0xD4CA, 0x4228, { 0x92, 0xEB, 0x47, 0xEE, 0x3F, 0xA9, 0x6E, 0xAB }
};

typedef struct NpWebView2EnvVtbl {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *CreateCoreWebView2Controller)(void*, HWND, void*); /* 3 */
    HRESULT (STDMETHODCALLTYPE *CreateWebResourceResponse)(void*, void*, int, LPCWSTR, LPCWSTR, void**); /* 4 */
} NpWebView2EnvVtbl;

typedef struct { NpWebView2EnvVtbl* lpVtbl; } NpWebView2Env;

/* ---- Binding & Window state ---- */
#define NP_WV_WM_POST_FN (WM_APP + 0x51)

typedef const char* (*NpWebViewBindFn)(const char*);
typedef const char* (*NpWebViewClosureDispatchFn)(int64_t, const char*);
typedef int64_t (*NpWebViewCloseDispatchFn)(int64_t);
typedef void (*NpWebViewEvalDispatchFn)(int64_t, const char*, int64_t);
typedef void (*NpWebViewLoadDispatchFn)(int64_t, const char*, int64_t);
typedef int64_t (*NpWebViewNavDispatchFn)(int64_t, const char*);
typedef void (*NpWebViewStrDispatchFn)(int64_t, const char*);
typedef void (*NpWebViewVoidDispatchFn)(int64_t);
typedef void (*NpWebViewDestroyDispatchFn)(void*);
typedef void (*NpWebViewAsyncDispatchFn)(int64_t, void*, int64_t, const char*, int64_t);

static NpWebViewClosureDispatchFn g_wv_closure_dispatch = NULL;
static NpWebViewCloseDispatchFn g_wv_close_dispatch = NULL;
static NpWebViewEvalDispatchFn g_wv_eval_dispatch = NULL;
static NpWebViewLoadDispatchFn g_wv_load_dispatch = NULL;
static NpWebViewNavDispatchFn g_wv_nav_dispatch = NULL;
static NpWebViewStrDispatchFn g_wv_title_dispatch = NULL;
static NpWebViewStrDispatchFn g_wv_js_err_dispatch = NULL;
static NpWebViewVoidDispatchFn g_wv_void_dispatch = NULL;
static NpWebViewVoidDispatchFn g_wv_timer_dispatch = NULL;
static NpWebViewVoidDispatchFn g_wv_post_dispatch = NULL;
static NpWebViewDestroyDispatchFn g_wv_destroy_dispatch = NULL;
static NpWebViewAsyncDispatchFn g_wv_async_dispatch = NULL;
static NpWebViewNavDispatchFn g_wv_new_win_dispatch = NULL;

static char* g_wv_dispatch_err = NULL;
static int64_t g_wv_last_eval_ok = 0;
static int g_wv_open_windows = 0;

static CRITICAL_SECTION g_wv_post_cs;
static volatile LONG g_wv_post_cs_state = 0;

static void np_wv_post_ensure_cs(void) {
    if (g_wv_post_cs_state == 2) return;
    if (InterlockedCompareExchange(&g_wv_post_cs_state, 1, 0) == 0) {
        InitializeCriticalSection(&g_wv_post_cs);
        InterlockedExchange(&g_wv_post_cs_state, 2);
    } else {
        while (g_wv_post_cs_state != 2) Sleep(0);
    }
}

void np_webview_post_lock(void) {
    np_wv_post_ensure_cs();
    EnterCriticalSection(&g_wv_post_cs);
}

void np_webview_post_unlock(void) {
    LeaveCriticalSection(&g_wv_post_cs);
}

typedef struct NpWvScriptSlot {
    LONG refs;
    wchar_t* script_id;
    int removed;
    NpWebView2* wv;
} NpWvScriptSlot;

typedef struct NpWvBinding {
    char* name;
    NpWebViewBindFn fn;
    int64_t cb_id;
    int is_json;
    int is_async;
    NpWvScriptSlot* script_slot;
    struct NpWvBinding* next;
} NpWvBinding;

typedef struct NpWvOrigin {
    char* prefix;
    struct NpWvOrigin* next;
} NpWvOrigin;

typedef struct NpWvMemAsset {
    char* url;
    unsigned char* data;
    size_t len;
    char* content_type;
    int status;
    struct NpWvMemAsset* next;
} NpWvMemAsset;

typedef struct NpWvPending {
    int kind; /* 1=html, 2=url, 3=js, 4=init_js, 5=eval_js_id, 6=map_dir */
    char* text;
    char* text2;
    int64_t cb_id;
    struct NpWvPending* next;
} NpWvPending;

typedef struct NpWebViewWindow {
    HWND hwnd;
    NpWebView2Controller* controller;
    NpWebView2* webview;
    NpWebView2Env* env;
    int webres_hooked;
    int debug;
    int ready;
    int closed;
    int nav_in_flight;
    int min_w;
    int min_h;
    int is_fullscreen;
    DWORD saved_style;
    WINDOWPLACEMENT saved_wp;
    int64_t on_close_id;
    int64_t on_ready_id;
    int64_t on_load_id;
    int64_t on_nav_id;
    int64_t on_title_id;
    int64_t on_js_err_id;
    int64_t on_new_win_id;
    int has_bg_color;
    NpWebViewColor bg_color;
    double pending_zoom;
    NpWvBinding* bindings;
    NpWvOrigin* allowed_origins;
    NpWvMemAsset* mem_assets;
    NpWvPending* pending_head;
    NpWvPending* pending_tail;
    NpWvPending* after_load_head;
    NpWvPending* after_load_tail;
} NpWebViewWindow;

static void np_wv_free_pending_list(NpWvPending* p) {
    while (p) {
        NpWvPending* nxt = p->next;
        free(p->text);
        free(p->text2);
        free(p);
        p = nxt;
    }
}

static void np_wv_script_slot_release(NpWvScriptSlot* s);

static void np_wv_cleanup(NpWebViewWindow* w) {
    if (!w) return;
    if (w->hwnd) {
        SetWindowLongPtrW(w->hwnd, GWLP_USERDATA, 0);
    }
    if (w->controller) {
        w->controller->lpVtbl->Close(w->controller);
        w->controller->lpVtbl->base.Release(w->controller);
        w->controller = NULL;
    }
    if (w->webview) {
        w->webview->lpVtbl->base.Release(w->webview);
        w->webview = NULL;
    }
    if (w->env) {
        w->env->lpVtbl->base.Release(w->env);
        w->env = NULL;
    }
    NpWvBinding* b = w->bindings;
    w->bindings = NULL;
    while (b) {
        NpWvBinding* nxt = b->next;
        np_wv_script_slot_release(b->script_slot);
        free(b->name);
        free(b);
        b = nxt;
    }
    NpWvOrigin* o = w->allowed_origins;
    w->allowed_origins = NULL;
    while (o) {
        NpWvOrigin* nxt = o->next;
        free(o->prefix);
        free(o);
        o = nxt;
    }
    NpWvMemAsset* a = w->mem_assets;
    w->mem_assets = NULL;
    while (a) {
        NpWvMemAsset* nxt = a->next;
        free(a->url);
        free(a->data);
        free(a->content_type);
        free(a);
        a = nxt;
    }
    np_wv_free_pending_list(w->pending_head);
    w->pending_head = w->pending_tail = NULL;
    np_wv_free_pending_list(w->after_load_head);
    w->after_load_head = w->after_load_tail = NULL;
}

static void np_wv_finalize(void* ptr) {
    np_wv_cleanup((NpWebViewWindow*)ptr);
}

/* ---- Locate Edge WebView2 Runtime DLL ---- */
static HMODULE np_wv_load_runtime(int* out_is_loader) {
    static HMODULE cached = NULL;
    static int cached_is_loader = 0;
    static int tried = 0;
    if (tried) {
        if (out_is_loader) *out_is_loader = cached_is_loader;
        return cached;
    }
    tried = 1;

    /* 1. Try WebView2Loader.dll if present next to exe or in PATH */
    HMODULE h = LoadLibraryA("WebView2Loader.dll");
    if (h) {
        cached = h;
        cached_is_loader = 1;
        if (out_is_loader) *out_is_loader = 1;
        return cached;
    }

    /* 2. Scan installed Edge WebView2 Runtime directories */
    const wchar_t* roots[2] = {
        L"C:\\Program Files (x86)\\Microsoft\\EdgeWebView\\Application",
        L"C:\\Program Files\\Microsoft\\EdgeWebView\\Application"
    };
    for (int r = 0; r < 2 && !cached; ++r) {
        wchar_t pattern[MAX_PATH];
        _snwprintf_s(pattern, MAX_PATH, _TRUNCATE, L"%s\\*", roots[r]);
        WIN32_FIND_DATAW fd;
        HANDLE hf = FindFirstFileW(pattern, &fd);
        if (hf == INVALID_HANDLE_VALUE) continue;
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            if (fd.cFileName[0] < L'0' || fd.cFileName[0] > L'9') continue;
            wchar_t dll_path[MAX_PATH];
            _snwprintf_s(dll_path, MAX_PATH, _TRUNCATE,
                         L"%s\\%s\\EBWebView\\x64\\EmbeddedBrowserWebView.dll",
                         roots[r], fd.cFileName);
            h = LoadLibraryW(dll_path);
            if (h) {
                cached = h;
                cached_is_loader = 0;
                break;
            }
        } while (FindNextFileW(hf, &fd));
        FindClose(hf);
    }

    if (out_is_loader) *out_is_loader = cached_is_loader;
    return cached;
}

static void np_wv_queue_item(NpWvPending** head, NpWvPending** tail, int kind, const char* text, const char* text2, int64_t cb_id) {
    NpWvPending* p = (NpWvPending*)calloc(1, sizeof(NpWvPending));
    if (!p) return;
    p->kind = kind;
    p->text = _strdup(text ? text : "");
    p->text2 = text2 ? _strdup(text2) : NULL;
    p->cb_id = cb_id;
    if (*tail) (*tail)->next = p;
    else *head = p;
    *tail = p;
}

static void np_wv_queue_pending(NpWebViewWindow* w, int kind, const char* text) {
    np_wv_queue_item(&w->pending_head, &w->pending_tail, kind, text, NULL, -1);
}

static void np_wv_exec_js_now(NpWebViewWindow* w, const char* js) {
    if (!w || !w->webview || !js) return;
    wchar_t* wjs = np_utf8_to_wide(js);
    if (wjs) {
        w->webview->lpVtbl->ExecuteScript(w->webview, wjs, NULL);
        free(wjs);
    }
}

static void np_wv_map_dir_now(NpWebViewWindow* w, const char* host, const char* dir_path) {
    if (!w || !w->webview || !host || !dir_path) return;
    NpWebView2_3* wv3 = NULL;
    if (SUCCEEDED(w->webview->lpVtbl->base.QueryInterface(w->webview, &NP_IID_ICoreWebView2_3, (void**)&wv3)) && wv3) {
        wchar_t* whost = np_utf8_to_wide(host);
        wchar_t* wdir = np_utf8_to_wide(dir_path);
        if (whost && wdir) {
            wv3->lpVtbl->SetVirtualHostNameToFolderMapping(wv3, whost, wdir, 1 /* COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW */);
        }
        free(whost);
        free(wdir);
        wv3->lpVtbl->base.base.Release(wv3);
    }
}

static char* np_js_escape_string(const char* s);

static void np_wv_script_slot_release(NpWvScriptSlot* s) {
    if (!s) return;
    if (InterlockedDecrement(&s->refs) == 0) {
        free(s->script_id);
        free(s);
    }
}

typedef struct NpAddScriptHandler {
    void* lpVtbl;
    LONG refs;
    NpWvScriptSlot* slot;
} NpAddScriptHandler;

static ULONG STDMETHODCALLTYPE np_add_script_release(void* self) {
    NpAddScriptHandler* h = (NpAddScriptHandler*)self;
    ULONG r = (ULONG)InterlockedDecrement(&h->refs);
    if (r == 0) {
        np_wv_script_slot_release(h->slot);
        free(h);
    }
    return r;
}

static HRESULT STDMETHODCALLTYPE np_add_script_invoke(void* self, HRESULT err, LPCWSTR id) {
    NpAddScriptHandler* h = (NpAddScriptHandler*)self;
    if (SUCCEEDED(err) && id && h->slot) {
        if (h->slot->removed && h->slot->wv) {
            h->slot->wv->lpVtbl->RemoveScriptToExecuteOnDocumentCreated(h->slot->wv, id);
        } else {
            h->slot->script_id = _wcsdup(id);
        }
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE np_cb_qi(void* self, const GUID* riid, void** ppv);
static ULONG STDMETHODCALLTYPE np_cb_addref(void* self);

static struct {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *Invoke)(void*, HRESULT, LPCWSTR);
} g_add_script_vtbl = { { np_cb_qi, np_cb_addref, np_add_script_release }, np_add_script_invoke };

static void np_wv_emit_binding_js(NpWebViewWindow* w, NpWvBinding* b, int exec_now) {
    if (!w || !w->webview || !b || !b->name) return;
    char* esc = np_js_escape_string(b->name);
    if (!esc) return;
    size_t sz = strlen(esc) * 2 + 160;
    char* js = (char*)malloc(sz);
    if (js) {
        const char* helper = b->is_json ? "window.__np_call_json" : "window.__np_call";
        snprintf(js, sz,
                 "window[%s] = function(){ return %s.apply(null, [%s].concat(Array.prototype.slice.call(arguments))); };",
                 esc, helper, esc);
        wchar_t* wjs = np_utf8_to_wide(js);
        if (wjs) {
            if (b->script_slot) {
                b->script_slot->removed = 1;
                if (b->script_slot->script_id) {
                    w->webview->lpVtbl->RemoveScriptToExecuteOnDocumentCreated(w->webview, b->script_slot->script_id);
                }
                np_wv_script_slot_release(b->script_slot);
                b->script_slot = NULL;
            }
            NpWvScriptSlot* slot = (NpWvScriptSlot*)calloc(1, sizeof(NpWvScriptSlot));
            slot->refs = 2;
            slot->wv = w->webview;
            b->script_slot = slot;

            NpAddScriptHandler* ah = (NpAddScriptHandler*)calloc(1, sizeof(NpAddScriptHandler));
            ah->lpVtbl = &g_add_script_vtbl;
            ah->refs = 1;
            ah->slot = slot;
            w->webview->lpVtbl->AddScriptToExecuteOnDocumentCreated(w->webview, wjs, ah);
            np_add_script_release(ah);
            if (exec_now) {
                w->webview->lpVtbl->ExecuteScript(w->webview, wjs, NULL);
            }
            free(wjs);
        }
        free(js);
    }
    free(esc);
}

static void np_wv_inject_bridge(NpWebViewWindow* w) {
    const char* init_js =
        "window.__np_seq = 0; window.__np_cbs = {};"
        "window.__np_resolve = function(id, val){ var cb = window.__np_cbs[id]; if(cb){ delete window.__np_cbs[id]; cb.res(val); } };"
        "window.__np_resolve_json = function(id, j){ var cb = window.__np_cbs[id]; if(cb){ delete window.__np_cbs[id]; try{ cb.res(JSON.parse(j)); }catch(e){ cb.rej(e); } } };"
        "window.__np_reject = function(id, err){ var cb = window.__np_cbs[id]; if(cb){ delete window.__np_cbs[id]; cb.rej(new Error(err || 'NewPy error')); } };"
        "window.__np_call = function(name){"
        "  var args = Array.prototype.slice.call(arguments, 1);"
        "  return new Promise(function(resolve, reject){"
        "    var id = ++window.__np_seq;"
        "    window.__np_cbs[id] = { res: resolve, rej: reject };"
        "    var s = '';"
        "    if(args.length === 1){"
        "      var a = args[0];"
        "      s = (a === undefined || a === null) ? '' : (typeof a === 'string' ? a : JSON.stringify(a));"
        "    } else if(args.length > 1){"
        "      s = JSON.stringify(args);"
        "    }"
        "    window.chrome.webview.postMessage(id + '|' + name + '|' + s);"
        "  });"
        "};"
        "window.__np_call_json = function(name){"
        "  var args = Array.prototype.slice.call(arguments, 1);"
        "  return new Promise(function(resolve, reject){"
        "    var id = ++window.__np_seq;"
        "    window.__np_cbs[id] = { res: resolve, rej: reject };"
        "    var s = 'null';"
        "    if(args.length === 1){"
        "      s = (args[0] === undefined) ? 'null' : JSON.stringify(args[0]);"
        "    } else if(args.length > 1){"
        "      s = JSON.stringify(args);"
        "    }"
        "    window.chrome.webview.postMessage(id + '|' + name + '|' + s);"
        "  });"
        "};"
        "window.__np_ev = {};"
        "window.newpy = {"
        "  on: function(e, fn){ (window.__np_ev[e] = window.__np_ev[e] || []).push(fn); },"
        "  off: function(e, fn){ if(window.__np_ev[e]) window.__np_ev[e] = window.__np_ev[e].filter(function(f){ return f !== fn; }); },"
        "  emit: function(e, data){ (window.__np_ev[e] || []).forEach(function(fn){ fn(data); }); }"
        "};"
        "window.addEventListener('error', function(ev){"
        "  try{ window.chrome.webview.postMessage('0|__np_err|' + (ev.message || 'Script error') + (ev.filename ? ' (' + ev.filename + ':' + ev.lineno + ')' : '')); }catch(_){}"
        "});"
        "window.addEventListener('unhandledrejection', function(ev){"
        "  try{ var r = ev.reason; window.chrome.webview.postMessage('0|__np_err|UnhandledRejection: ' + (r && r.message ? r.message : String(r))); }catch(_){}"
        "});";
    wchar_t* winit = np_utf8_to_wide(init_js);
    if (winit) {
        w->webview->lpVtbl->AddScriptToExecuteOnDocumentCreated(w->webview, winit, NULL);
        free(winit);
    }
    for (NpWvBinding* b = w->bindings; b; b = b->next) {
        np_wv_emit_binding_js(w, b, 0);
    }
}

static void np_wv_eval_js_id_now(NpWebViewWindow* w, const char* js, int64_t cb_id);

static void np_wv_exec_pending_item(NpWebViewWindow* w, NpWvPending* cur) {
    if (!w || !w->webview || !cur) return;
    if (cur->kind == 6) {
        np_wv_map_dir_now(w, cur->text, cur->text2);
        return;
    }
    if (cur->kind == 5) {
        np_wv_eval_js_id_now(w, cur->text, cur->cb_id);
        return;
    }
    wchar_t* wt = np_utf8_to_wide(cur->text);
    if (wt) {
        if (cur->kind == 1) w->webview->lpVtbl->NavigateToString(w->webview, wt);
        else if (cur->kind == 2) w->webview->lpVtbl->Navigate(w->webview, wt);
        else if (cur->kind == 3) w->webview->lpVtbl->ExecuteScript(w->webview, wt, NULL);
        else if (cur->kind == 4) w->webview->lpVtbl->AddScriptToExecuteOnDocumentCreated(w->webview, wt, NULL);
        free(wt);
    }
}

static void np_wv_flush_after_load(NpWebViewWindow* w) {
    NpWvPending* cur = w->after_load_head;
    w->after_load_head = w->after_load_tail = NULL;
    while (cur) {
        NpWvPending* nxt = cur->next;
        np_wv_exec_pending_item(w, cur);
        free(cur->text);
        free(cur->text2);
        free(cur);
        cur = nxt;
    }
}

static void np_wv_flush_pending(NpWebViewWindow* w) {
    NpWvPending* cur = w->pending_head;
    w->pending_head = w->pending_tail = NULL;
    /* Pass 1: map_dir (6) and init_js (4) before any navigation */
    NpWvPending* rest_head = NULL;
    NpWvPending* rest_tail = NULL;
    while (cur) {
        NpWvPending* nxt = cur->next;
        cur->next = NULL;
        if (cur->kind == 6 || cur->kind == 4) {
            np_wv_exec_pending_item(w, cur);
            free(cur->text);
            free(cur->text2);
            free(cur);
        } else {
            if (rest_tail) rest_tail->next = cur;
            else rest_head = cur;
            rest_tail = cur;
        }
        cur = nxt;
    }
    /* Pass 2: navigations (1, 2) and scripts (3, 5) */
    int nav_queued = 0;
    cur = rest_head;
    while (cur) {
        NpWvPending* nxt = cur->next;
        cur->next = NULL;
        if (cur->kind == 1 || cur->kind == 2) {
            nav_queued = 1;
            w->nav_in_flight = 1;
            np_wv_exec_pending_item(w, cur);
            free(cur->text);
            free(cur->text2);
            free(cur);
        } else if (nav_queued && (cur->kind == 3 || cur->kind == 5)) {
            if (w->after_load_tail) w->after_load_tail->next = cur;
            else w->after_load_head = cur;
            w->after_load_tail = cur;
        } else {
            np_wv_exec_pending_item(w, cur);
            free(cur->text);
            free(cur->text2);
            free(cur);
        }
        cur = nxt;
    }
}

/* ---- COM Callback: WebMessageReceived ---- */
typedef struct NpMsgHandler {
    void* lpVtbl;
    LONG refs;
    NpWebViewWindow* win;
} NpMsgHandler;

static ULONG STDMETHODCALLTYPE np_cb_addref(void* self);
static HRESULT STDMETHODCALLTYPE np_cb_qi(void* self, const GUID* riid, void** ppv) {
    (void)riid;
    *ppv = self;
    np_cb_addref(self);
    return S_OK;
}
static ULONG STDMETHODCALLTYPE np_cb_addref(void* self) {
    NpMsgHandler* h = (NpMsgHandler*)self;
    return (ULONG)InterlockedIncrement(&h->refs);
}
static ULONG STDMETHODCALLTYPE np_cb_release(void* self) {
    NpMsgHandler* h = (NpMsgHandler*)self;
    ULONG r = (ULONG)InterlockedDecrement(&h->refs);
    if (r == 0) free(h);
    return r;
}

static char* np_js_escape_string(const char* s) {
    if (!s) s = "";
    size_t len = strlen(s);
    char* out = (char*)malloc(len * 6 + 3);
    if (!out) return NULL;
    size_t j = 0;
    out[j++] = '"';
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\\') { out[j++] = '\\'; out[j++] = '\\'; }
        else if (c == '"') { out[j++] = '\\'; out[j++] = '"'; }
        else if (c == '\n') { out[j++] = '\\'; out[j++] = 'n'; }
        else if (c == '\r') { out[j++] = '\\'; out[j++] = 'r'; }
        else if (c == '\t') { out[j++] = '\\'; out[j++] = 't'; }
        else if (c == '\b') { out[j++] = '\\'; out[j++] = 'b'; }
        else if (c == '\f') { out[j++] = '\\'; out[j++] = 'f'; }
        else if (c < 0x20) {
            static const char hex[] = "0123456789abcdef";
            out[j++] = '\\'; out[j++] = 'u'; out[j++] = '0'; out[j++] = '0';
            out[j++] = hex[(c >> 4) & 0xF]; out[j++] = hex[c & 0xF];
        } else { out[j++] = (char)c; }
    }
    out[j++] = '"';
    out[j] = '\0';
    return out;
}

static int np_wv_is_digits(const char* s) {
    if (!s || !s[0]) return 0;
    size_t n = 0;
    for (; s[n]; ++n) {
        if (s[n] < '0' || s[n] > '9' || n >= 18) return 0;
    }
    return 1;
}

static int np_wv_origin_allowed(NpWebViewWindow* w, const char* src) {
    if (!w || !w->allowed_origins) return 1;
    if (!src) return 0;
    for (NpWvOrigin* o = w->allowed_origins; o; o = o->next) {
        size_t plen = strlen(o->prefix);
        if (plen > 0 && strncmp(src, o->prefix, plen) == 0) {
            if (o->prefix[plen - 1] == '/') return 1;
            char next = src[plen];
            if (next == '\0' || next == '/' || next == ':' || next == '?' || next == '#') return 1;
        }
    }
    return 0;
}

static HRESULT STDMETHODCALLTYPE np_msg_invoke(void* self, NpWebView2* sender, NpWebMsgArgs* args) {
    (void)sender;
    NpMsgHandler* h = (NpMsgHandler*)self;
    LPWSTR wmsg = NULL;
    if (FAILED(args->lpVtbl->TryGetWebMessageAsString(args, &wmsg)) || !wmsg) {
        return S_OK;
    }
    char* msg = np_wide_to_utf8_malloc(wmsg);
    np_co_task_mem_free(wmsg);
    if (!msg) return S_OK;

    /* Format: "<id>|<name>|<arg>" */
    char* p1 = strchr(msg, '|');
    char* p2 = p1 ? strchr(p1 + 1, '|') : NULL;
    if (p1 && p2) {
        *p1 = '\0';
        *p2 = '\0';
        const char* id_str = msg;
        const char* name = p1 + 1;
        const char* arg = p2 + 1;

        if (!np_wv_is_digits(id_str)) {
            free(msg);
            return S_OK;
        }

        if (strcmp(id_str, "0") == 0 && strcmp(name, "__np_err") == 0) {
            if (h->win->on_js_err_id >= 0 && g_wv_js_err_dispatch) {
                g_wv_js_err_dispatch(h->win->on_js_err_id, np_wv_strdup_gc(arg));
            }
            free(msg);
            return S_OK;
        }

        if (h->win->allowed_origins) {
            LPWSTR wsrc = NULL;
            char* src = NULL;
            if (SUCCEEDED(args->lpVtbl->get_Source(args, &wsrc)) && wsrc) {
                src = np_wide_to_utf8_malloc(wsrc);
                np_co_task_mem_free(wsrc);
            }
            int ok = np_wv_origin_allowed(h->win, src);
            free(src);
            if (!ok) {
                size_t jlen = strlen(id_str) + 64;
                char* js = (char*)malloc(jlen);
                if (js) {
                    snprintf(js, jlen, "window.__np_reject(%s, \"WebViewError: origin not allowed\");", id_str);
                    np_wv_exec_js_now(h->win, js);
                    free(js);
                }
                free(msg);
                return S_OK;
            }
        }

        char* saved_err = g_wv_dispatch_err;
        g_wv_dispatch_err = NULL;

        const char* result = "";
        int found = 0;
        int is_json = 0;
        int is_async = 0;
        for (NpWvBinding* b = h->win->bindings; b; b = b->next) {
            if (strcmp(b->name, name) == 0) {
                found = 1;
                is_json = b->is_json;
                is_async = b->is_async;
                char* gc_arg = np_wv_strdup_gc(arg);
                if (is_async && b->cb_id >= 0 && g_wv_async_dispatch) {
                    int64_t req_id = _strtoi64(id_str, NULL, 10);
                    g_wv_async_dispatch(b->cb_id, h->win, req_id, gc_arg, is_json ? 1 : 0);
                } else {
                    const char* r = NULL;
                    if (b->cb_id >= 0 && g_wv_closure_dispatch) {
                        r = g_wv_closure_dispatch(b->cb_id, gc_arg);
                    } else if (b->fn) {
                        r = b->fn(gc_arg);
                    }
                    result = r ? r : "";
                }
                break;
            }
        }

        if (!found) {
            size_t jlen = strlen(id_str) + 64;
            char* js = (char*)malloc(jlen);
            if (js) {
                snprintf(js, jlen, "window.__np_reject(%s, \"WebViewError: unknown binding\");", id_str);
                np_wv_exec_js_now(h->win, js);
                free(js);
            }
        } else if (g_wv_dispatch_err) {
            char* err_esc = np_js_escape_string(g_wv_dispatch_err);
            free(g_wv_dispatch_err);
            g_wv_dispatch_err = NULL;
            if (err_esc) {
                size_t jlen = strlen(id_str) + strlen(err_esc) + 48;
                char* js = (char*)malloc(jlen);
                if (js) {
                    snprintf(js, jlen, "window.__np_reject(%s, %s);", id_str, err_esc);
                    np_wv_exec_js_now(h->win, js);
                    free(js);
                }
                free(err_esc);
            }
        } else if (!is_async) {
            char* esc = np_js_escape_string(result);
            if (esc) {
                size_t jlen = strlen(id_str) + strlen(esc) + 64;
                char* js = (char*)malloc(jlen);
                if (js) {
                    snprintf(js, jlen,
                             is_json ? "window.__np_resolve_json(%s, %s);" : "window.__np_resolve(%s, %s);",
                             id_str, esc);
                    np_wv_exec_js_now(h->win, js);
                    free(js);
                }
                free(esc);
            }
        }
        g_wv_dispatch_err = saved_err;
    }
    free(msg);
    return S_OK;
}

static struct {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *Invoke)(void*, NpWebView2*, NpWebMsgArgs*);
} g_msg_vtbl = { { np_cb_qi, np_cb_addref, np_cb_release }, np_msg_invoke };

/* ---- COM Callback: ExecuteScriptCompleted (async & sync) ---- */
typedef struct NpEvalHandler {
    void* lpVtbl;
    LONG refs;
    int64_t cb_id;
} NpEvalHandler;

static ULONG STDMETHODCALLTYPE np_eval_release(void* self) {
    NpEvalHandler* h = (NpEvalHandler*)self;
    ULONG r = (ULONG)InterlockedDecrement(&h->refs);
    if (r == 0) free(h);
    return r;
}

static HRESULT STDMETHODCALLTYPE np_eval_invoke(void* self, HRESULT err, LPCWSTR result_json) {
    NpEvalHandler* h = (NpEvalHandler*)self;
    if (g_wv_eval_dispatch) {
        char* u8 = result_json ? np_wide_to_utf8_malloc(result_json) : NULL;
        g_wv_eval_dispatch(h->cb_id, np_wv_strdup_gc(u8 ? u8 : "null"), SUCCEEDED(err) ? 1 : 0);
        free(u8);
    }
    return S_OK;
}

static struct {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *Invoke)(void*, HRESULT, LPCWSTR);
} g_eval_vtbl = { { np_cb_qi, np_cb_addref, np_eval_release }, np_eval_invoke };

static void np_wv_eval_js_id_now(NpWebViewWindow* w, const char* js, int64_t cb_id) {
    if (!w || !w->webview || !js) return;
    wchar_t* wjs = np_utf8_to_wide(js);
    if (wjs) {
        NpEvalHandler* eh = (NpEvalHandler*)calloc(1, sizeof(NpEvalHandler));
        eh->lpVtbl = &g_eval_vtbl;
        eh->refs = 1;
        eh->cb_id = cb_id;
        w->webview->lpVtbl->ExecuteScript(w->webview, wjs, eh);
        np_eval_release(eh);
        free(wjs);
    }
}

typedef struct NpEvalSyncState {
    LONG refs;
    int done;
    int ok;
    char* result;
} NpEvalSyncState;

typedef struct NpEvalSyncHandler {
    void* lpVtbl;
    LONG refs;
    NpEvalSyncState* state;
} NpEvalSyncHandler;

static ULONG STDMETHODCALLTYPE np_eval_sync_release(void* self) {
    NpEvalSyncHandler* h = (NpEvalSyncHandler*)self;
    ULONG r = (ULONG)InterlockedDecrement(&h->refs);
    if (r == 0) {
        if (h->state && InterlockedDecrement(&h->state->refs) == 0) {
            free(h->state->result);
            free(h->state);
        }
        free(h);
    }
    return r;
}

static HRESULT STDMETHODCALLTYPE np_eval_sync_invoke(void* self, HRESULT err, LPCWSTR result_json) {
    NpEvalSyncHandler* h = (NpEvalSyncHandler*)self;
    if (h->state) {
        h->state->ok = SUCCEEDED(err) ? 1 : 0;
        h->state->result = result_json ? np_wide_to_utf8_malloc(result_json) : _strdup("null");
        h->state->done = 1;
    }
    return S_OK;
}

static struct {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *Invoke)(void*, HRESULT, LPCWSTR);
} g_eval_sync_vtbl = { { np_cb_qi, np_cb_addref, np_eval_sync_release }, np_eval_sync_invoke };

/* ---- COM Callbacks: NavigationStarting, NavigationCompleted, DocumentTitleChanged ---- */
static HRESULT STDMETHODCALLTYPE np_nav_start_invoke(void* self, NpWebView2* sender, NpNavStartingArgs* args) {
    (void)sender;
    NpMsgHandler* h = (NpMsgHandler*)self;
    NpWebViewWindow* w = h->win;
    if (w->on_nav_id >= 0 && g_wv_nav_dispatch && args) {
        LPWSTR wuri = NULL;
        if (SUCCEEDED(args->lpVtbl->get_Uri(args, &wuri)) && wuri) {
            char* uri = np_wide_to_utf8_malloc(wuri);
            np_co_task_mem_free(wuri);
            int64_t allow = g_wv_nav_dispatch(w->on_nav_id, np_wv_strdup_gc(uri ? uri : ""));
            free(uri);
            if (!allow) {
                args->lpVtbl->put_Cancel(args, TRUE);
                return S_OK;
            }
        }
    }
    w->nav_in_flight = 1;
    return S_OK;
}

static struct {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *Invoke)(void*, NpWebView2*, NpNavStartingArgs*);
} g_nav_start_vtbl = { { np_cb_qi, np_cb_addref, np_cb_release }, np_nav_start_invoke };

static HRESULT STDMETHODCALLTYPE np_nav_comp_invoke(void* self, NpWebView2* sender, NpNavCompletedArgs* args) {
    NpMsgHandler* h = (NpMsgHandler*)self;
    NpWebViewWindow* w = h->win;
    w->nav_in_flight = 0;
    np_wv_flush_after_load(w);
    if (w->on_load_id >= 0 && g_wv_load_dispatch) {
        BOOL ok = TRUE;
        if (args) args->lpVtbl->get_IsSuccess(args, &ok);
        LPWSTR wsrc = NULL;
        char* src = NULL;
        if (sender && SUCCEEDED(sender->lpVtbl->get_Source(sender, &wsrc)) && wsrc) {
            src = np_wide_to_utf8_malloc(wsrc);
            np_co_task_mem_free(wsrc);
        }
        g_wv_load_dispatch(w->on_load_id, np_wv_strdup_gc(src ? src : ""), ok ? 1 : 0);
        free(src);
    }
    return S_OK;
}

static struct {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *Invoke)(void*, NpWebView2*, NpNavCompletedArgs*);
} g_nav_comp_vtbl = { { np_cb_qi, np_cb_addref, np_cb_release }, np_nav_comp_invoke };

static HRESULT STDMETHODCALLTYPE np_title_invoke(void* self, NpWebView2* sender, void* args) {
    (void)args;
    NpMsgHandler* h = (NpMsgHandler*)self;
    NpWebViewWindow* w = h->win;
    if (w->on_title_id >= 0 && g_wv_title_dispatch && sender) {
        LPWSTR wt = NULL;
        if (SUCCEEDED(sender->lpVtbl->get_DocumentTitle(sender, &wt)) && wt) {
            char* t = np_wide_to_utf8_malloc(wt);
            np_co_task_mem_free(wt);
            g_wv_title_dispatch(w->on_title_id, np_wv_strdup_gc(t ? t : ""));
            free(t);
        }
    }
    return S_OK;
}

static struct {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *Invoke)(void*, NpWebView2*, void*);
} g_title_vtbl = { { np_cb_qi, np_cb_addref, np_cb_release }, np_title_invoke };

static HRESULT STDMETHODCALLTYPE np_newwin_invoke(void* self, NpWebView2* sender, NpNewWindowArgs* args) {
    (void)sender;
    NpMsgHandler* h = (NpMsgHandler*)self;
    NpWebViewWindow* w = h->win;
    if (w->on_new_win_id >= 0 && g_wv_new_win_dispatch && args) {
        LPWSTR wuri = NULL;
        if (SUCCEEDED(args->lpVtbl->get_Uri(args, &wuri)) && wuri) {
            char* uri = np_wide_to_utf8_malloc(wuri);
            np_co_task_mem_free(wuri);
            int64_t allow = g_wv_new_win_dispatch(w->on_new_win_id, np_wv_strdup_gc(uri ? uri : ""));
            free(uri);
            if (!allow) {
                args->lpVtbl->put_Handled(args, TRUE);
            }
        }
    }
    return S_OK;
}

static struct {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *Invoke)(void*, NpWebView2*, NpNewWindowArgs*);
} g_newwin_vtbl = { { np_cb_qi, np_cb_addref, np_cb_release }, np_newwin_invoke };

static HRESULT STDMETHODCALLTYPE np_webres_invoke(void* self, NpWebView2* sender, NpWebResourceArgs* args) {
    (void)sender;
    NpMsgHandler* h = (NpMsgHandler*)self;
    NpWebViewWindow* w = h->win;
    if (!w || !w->env || !args) return S_OK;

    NpWebResourceReq* req = NULL;
    if (FAILED(args->lpVtbl->get_Request(args, &req)) || !req) return S_OK;
    LPWSTR wuri = NULL;
    char* uri = NULL;
    if (SUCCEEDED(req->lpVtbl->get_Uri(req, &wuri)) && wuri) {
        uri = np_wide_to_utf8_malloc(wuri);
        np_co_task_mem_free(wuri);
    }
    req->lpVtbl->base.Release(req);
    if (!uri) return S_OK;

    NpWvMemAsset* hit = NULL;
    for (NpWvMemAsset* a = w->mem_assets; a; a = a->next) {
        if (strcmp(a->url, uri) == 0) { hit = a; break; }
    }
    if (!hit) {
        char* q = strchr(uri, '?');
        if (q) {
            *q = '\0';
            for (NpWvMemAsset* a = w->mem_assets; a; a = a->next) {
                if (strcmp(a->url, uri) == 0) { hit = a; break; }
            }
        }
    }
    free(uri);

    if (hit) {
        HMODULE shlwapi = LoadLibraryA("shlwapi.dll");
        typedef void* (WINAPI *SHCreateMemStreamFn)(const BYTE*, UINT);
        SHCreateMemStreamFn create_mem = shlwapi ? (SHCreateMemStreamFn)GetProcAddress(shlwapi, "SHCreateMemStream") : NULL;
        if (create_mem) {
            NpIUnknown* stm = (NpIUnknown*)create_mem(hit->data ? (const BYTE*)hit->data : (const BYTE*)"", (UINT)hit->len);
            if (stm) {
                size_t hlen = strlen(hit->content_type ? hit->content_type : "application/octet-stream") + 64;
                char* hdrs = (char*)malloc(hlen);
                if (hdrs) {
                    snprintf(hdrs, hlen, "Content-Type: %s\r\nAccess-Control-Allow-Origin: *\r\n",
                             hit->content_type ? hit->content_type : "application/octet-stream");
                    wchar_t* whdrs = np_utf8_to_wide(hdrs);
                    void* resp = NULL;
                    if (whdrs && SUCCEEDED(w->env->lpVtbl->CreateWebResourceResponse(w->env, stm, hit->status, L"OK", whdrs, &resp)) && resp) {
                        args->lpVtbl->put_Response(args, resp);
                        ((NpIUnknown*)resp)->lpVtbl->Release(resp);
                    }
                    free(whdrs);
                    free(hdrs);
                }
                stm->lpVtbl->Release(stm);
            }
        }
    }
    return S_OK;
}

static struct {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *Invoke)(void*, NpWebView2*, NpWebResourceArgs*);
} g_webres_vtbl = { { np_cb_qi, np_cb_addref, np_cb_release }, np_webres_invoke };

static void np_wv_hook_webres_for_asset(NpWebViewWindow* w, const char* url) {
    if (!w || !w->webview || !url) return;
    if (!w->webres_hooked) {
        NpEventRegToken tok;
        NpMsgHandler* wrh = (NpMsgHandler*)calloc(1, sizeof(NpMsgHandler));
        wrh->lpVtbl = &g_webres_vtbl; wrh->refs = 1; wrh->win = w;
        w->webview->lpVtbl->add_WebResourceRequested(w->webview, wrh, &tok);
        np_cb_release(wrh);
        w->webres_hooked = 1;
    }
    wchar_t* wurl = np_utf8_to_wide(url);
    if (wurl) {
        w->webview->lpVtbl->AddWebResourceRequestedFilter(w->webview, wurl, 0 /* COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL */);
        free(wurl);
    }
}

/* ---- COM Callback: ControllerCreated ---- */
static HRESULT STDMETHODCALLTYPE np_ctrl_invoke(void* self, HRESULT res, NpWebView2Controller* ctrl) {
    NpMsgHandler* h = (NpMsgHandler*)self;
    NpWebViewWindow* w = h->win;
    if (FAILED(res) || !ctrl) {
        fprintf(stderr, "WebView2 controller creation failed (HRESULT=0x%08lX)\n", (unsigned long)res);
        return S_OK;
    }

    w->controller = ctrl;
    ctrl->lpVtbl->base.AddRef(ctrl);
    ctrl->lpVtbl->get_CoreWebView2(ctrl, &w->webview);

    if (w->webview) {
        NpWebView2Settings* settings = NULL;
        if (SUCCEEDED(w->webview->lpVtbl->get_Settings(w->webview, &settings)) && settings) {
            settings->lpVtbl->put_IsScriptEnabled(settings, TRUE);
            settings->lpVtbl->put_IsWebMessageEnabled(settings, TRUE);
            settings->lpVtbl->put_AreDevToolsEnabled(settings, w->debug ? TRUE : FALSE);
            settings->lpVtbl->put_AreDefaultContextMenusEnabled(settings, w->debug ? TRUE : FALSE);
            settings->lpVtbl->base.Release(settings);
        }

        NpEventRegToken tok;
        NpMsgHandler* mh = (NpMsgHandler*)calloc(1, sizeof(NpMsgHandler));
        mh->lpVtbl = &g_msg_vtbl; mh->refs = 1; mh->win = w;
        w->webview->lpVtbl->add_WebMessageReceived(w->webview, mh, &tok);
        np_cb_release(mh);

        NpMsgHandler* nsh = (NpMsgHandler*)calloc(1, sizeof(NpMsgHandler));
        nsh->lpVtbl = &g_nav_start_vtbl; nsh->refs = 1; nsh->win = w;
        w->webview->lpVtbl->add_NavigationStarting(w->webview, nsh, &tok);
        np_cb_release(nsh);

        NpMsgHandler* nch = (NpMsgHandler*)calloc(1, sizeof(NpMsgHandler));
        nch->lpVtbl = &g_nav_comp_vtbl; nch->refs = 1; nch->win = w;
        w->webview->lpVtbl->add_NavigationCompleted(w->webview, nch, &tok);
        np_cb_release(nch);

        NpMsgHandler* th = (NpMsgHandler*)calloc(1, sizeof(NpMsgHandler));
        th->lpVtbl = &g_title_vtbl; th->refs = 1; th->win = w;
        w->webview->lpVtbl->add_DocumentTitleChanged(w->webview, th, &tok);
        np_cb_release(th);

        NpMsgHandler* nwh = (NpMsgHandler*)calloc(1, sizeof(NpMsgHandler));
        nwh->lpVtbl = &g_newwin_vtbl; nwh->refs = 1; nwh->win = w;
        w->webview->lpVtbl->add_NewWindowRequested(w->webview, nwh, &tok);
        np_cb_release(nwh);

        np_wv_inject_bridge(w);
    }

    if (w->has_bg_color) {
        NpWebView2Controller2* ctrl2 = NULL;
        if (SUCCEEDED(ctrl->lpVtbl->base.QueryInterface(ctrl, &NP_IID_ICoreWebView2Controller2, (void**)&ctrl2)) && ctrl2) {
            ctrl2->lpVtbl->put_DefaultBackgroundColor(ctrl2, w->bg_color);
            ctrl2->lpVtbl->base.base.Release(ctrl2);
        }
    }
    if (w->pending_zoom > 0.0) {
        ctrl->lpVtbl->put_ZoomFactor(ctrl, w->pending_zoom);
    }

    RECT rc;
    GetClientRect(w->hwnd, &rc);
    ctrl->lpVtbl->put_Bounds(ctrl, rc);
    ctrl->lpVtbl->put_IsVisible(ctrl, TRUE);

    w->ready = 1;
    for (NpWvMemAsset* a = w->mem_assets; a; a = a->next) {
        np_wv_hook_webres_for_asset(w, a->url);
    }
    np_wv_flush_pending(w);
    if (w->on_ready_id >= 0 && g_wv_void_dispatch) {
        g_wv_void_dispatch(w->on_ready_id);
    }
    return S_OK;
}

static struct {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *Invoke)(void*, HRESULT, NpWebView2Controller*);
} g_ctrl_vtbl = { { np_cb_qi, np_cb_addref, np_cb_release }, np_ctrl_invoke };

/* ---- COM Callback: EnvironmentCreated ---- */
static HRESULT STDMETHODCALLTYPE np_env_invoke(void* self, HRESULT res, NpWebView2Env* env) {
    NpMsgHandler* h = (NpMsgHandler*)self;
    if (FAILED(res) || !env) {
        fprintf(stderr, "WebView2 environment creation failed (HRESULT=0x%08lX)\n", (unsigned long)res);
        return S_OK;
    }

    h->win->env = env;
    env->lpVtbl->base.AddRef(env);

    NpMsgHandler* ch = (NpMsgHandler*)calloc(1, sizeof(NpMsgHandler));
    ch->lpVtbl = &g_ctrl_vtbl;
    ch->refs = 1;
    ch->win = h->win;
    env->lpVtbl->CreateCoreWebView2Controller(env, h->win->hwnd, ch);
    np_cb_release(ch);
    return S_OK;
}

static struct {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *Invoke)(void*, HRESULT, NpWebView2Env*);
} g_env_vtbl = { { np_cb_qi, np_cb_addref, np_cb_release }, np_env_invoke };

/* ---- Win32 Window Procedure ---- */
static LRESULT CALLBACK np_wv_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpWebViewWindow* w = (NpWebViewWindow*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_SIZE:
            if (w && w->controller) {
                RECT rc;
                GetClientRect(hwnd, &rc);
                w->controller->lpVtbl->put_Bounds(w->controller, rc);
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
            if (w && w->on_close_id >= 0 && g_wv_close_dispatch) {
                if (g_wv_close_dispatch(w->on_close_id) == 0) {
                    return 0; /* cancel close */
                }
            }
            DestroyWindow(hwnd);
            return 0;
        case WM_TIMER:
            if (g_wv_timer_dispatch && wp > 0) g_wv_timer_dispatch(((int64_t)wp) - 1);
            return 0;
        case NP_WV_WM_POST_FN:
            if (g_wv_post_dispatch) g_wv_post_dispatch((int64_t)wp);
            return 0;
        case WM_DESTROY:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            if (w) {
                w->closed = 1;
                w->hwnd = NULL;
                if (g_wv_destroy_dispatch) g_wv_destroy_dispatch(w);
            }
            if (--g_wv_open_windows <= 0) {
                g_wv_open_windows = 0;
                PostQuitMessage(0);
            }
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

/* ---- Exported Runtime API ---- */
int64_t np_webview_is_available(void) {
    int is_loader = 0;
    return np_wv_load_runtime(&is_loader) ? 1 : 0;
}

void* np_webview_new_ex(const char* title, int64_t width, int64_t height, int64_t resizable, int64_t debug, const char* custom_data_dir) {
    np_ole_init();
    int is_loader = 0;
    HMODULE wv_mod = np_wv_load_runtime(&is_loader);
    if (!wv_mod) {
        np_throw("WebViewError: Microsoft Edge WebView2 Runtime not found on this system");
    }

    static int cls_registered = 0;
    const wchar_t* cls_name = L"NewPyWebView2Window";
    if (!cls_registered) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = np_wv_wndproc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = cls_name;
        wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        RegisterClassW(&wc);
        cls_registered = 1;
    }

    NpWebViewWindow* w = (NpWebViewWindow*)np_alloc_finalizable((int64_t)sizeof(NpWebViewWindow), np_wv_finalize);
    if (!w) np_throw("MemoryError: out of memory allocating WebView window");
    w->debug = (int)debug;
    w->on_close_id = -1;
    w->on_ready_id = -1;
    w->on_load_id = -1;
    w->on_nav_id = -1;
    w->on_title_id = -1;
    w->on_js_err_id = -1;
    w->on_new_win_id = -1;

    DWORD style = WS_OVERLAPPEDWINDOW;
    if (!resizable) {
        style &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
    }

    wchar_t* wtitle = np_utf8_to_wide(title ? title : "NewPy App");
    w->hwnd = CreateWindowExW(
        0, cls_name, wtitle, style,
        CW_USEDEFAULT, CW_USEDEFAULT, (int)width, (int)height,
        NULL, NULL, GetModuleHandleW(NULL), NULL
    );
    free(wtitle);
    if (!w->hwnd) {
        np_gc_set_finalizer(w, NULL);
        np_throw("WebViewError: failed to create Win32 window");
    }
    ++g_wv_open_windows;
    SetWindowLongPtrW(w->hwnd, GWLP_USERDATA, (LONG_PTR)w);

    /* User data folder: custom_data_dir or %TEMP%\NewPyWebView2 */
    wchar_t data_dir[MAX_PATH];
    if (custom_data_dir && custom_data_dir[0]) {
        wchar_t* wcustom = np_utf8_to_wide(custom_data_dir);
        _snwprintf_s(data_dir, MAX_PATH, _TRUNCATE, L"%s", wcustom ? wcustom : L"");
        free(wcustom);
    } else {
        wchar_t temp_dir[MAX_PATH];
        GetTempPathW(MAX_PATH, temp_dir);
        _snwprintf_s(data_dir, MAX_PATH, _TRUNCATE, L"%sNewPyWebView2", temp_dir);
    }

    NpMsgHandler* eh = (NpMsgHandler*)calloc(1, sizeof(NpMsgHandler));
    eh->lpVtbl = &g_env_vtbl;
    eh->refs = 1;
    eh->win = w;

    HRESULT hr = E_FAIL;
    if (is_loader) {
        typedef HRESULT (STDAPICALLTYPE *CreateEnvFn)(LPCWSTR, LPCWSTR, void*, void*);
        CreateEnvFn fn = (CreateEnvFn)GetProcAddress(wv_mod, "CreateCoreWebView2EnvironmentWithOptions");
        if (fn) hr = fn(NULL, data_dir, NULL, eh);
    } else {
        typedef HRESULT (STDAPICALLTYPE *CreateEnvInternalFn)(BOOL, int, LPCWSTR, void*, void*);
        CreateEnvInternalFn fn = (CreateEnvInternalFn)GetProcAddress(wv_mod, "CreateWebViewEnvironmentWithOptionsInternal");
        if (fn) hr = fn(TRUE, 0, data_dir, NULL, eh);
    }
    np_cb_release(eh);
    if (FAILED(hr)) {
        DestroyWindow(w->hwnd);
        np_gc_set_finalizer(w, NULL);
        np_throw("WebViewError: failed to initialize Edge WebView2 environment");
    }
    return w;
}

void* np_webview_new(const char* title, int64_t width, int64_t height, int64_t resizable, int64_t debug) {
    return np_webview_new_ex(title, width, height, resizable, debug, "");
}

void np_webview_set_title(void* h, const char* title) {
    if (!h) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    wchar_t* wt = np_utf8_to_wide(title ? title : "");
    if (wt) {
        SetWindowTextW(w->hwnd, wt);
        free(wt);
    }
}

void np_webview_set_size(void* h, int64_t width, int64_t height) {
    if (!h) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    SetWindowPos(w->hwnd, NULL, 0, 0, (int)width, (int)height, SWP_NOMOVE | SWP_NOZORDER);
}

void np_webview_set_html(void* h, const char* html) {
    if (!h) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    if (w->ready && w->webview) {
        w->nav_in_flight = 1;
        wchar_t* wh = np_utf8_to_wide(html ? html : "");
        if (wh) {
            HRESULT hr = w->webview->lpVtbl->NavigateToString(w->webview, wh);
            if (FAILED(hr)) w->nav_in_flight = 0;
            free(wh);
        } else {
            w->nav_in_flight = 0;
        }
    } else {
        np_wv_queue_pending(w, 1, html);
    }
}

void np_webview_navigate(void* h, const char* url) {
    if (!h) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    if (w->ready && w->webview) {
        w->nav_in_flight = 1;
        wchar_t* wu = np_utf8_to_wide(url ? url : "");
        if (wu) {
            HRESULT hr = w->webview->lpVtbl->Navigate(w->webview, wu);
            if (FAILED(hr)) w->nav_in_flight = 0;
            free(wu);
        } else {
            w->nav_in_flight = 0;
        }
    } else {
        np_wv_queue_pending(w, 2, url);
    }
}

void np_webview_eval_js(void* h, const char* js) {
    if (!h) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    if (w->ready && w->webview && !w->nav_in_flight) {
        np_wv_exec_js_now(w, js);
    } else if (w->ready && w->nav_in_flight) {
        np_wv_queue_item(&w->after_load_head, &w->after_load_tail, 3, js, NULL, -1);
    } else {
        np_wv_queue_pending(w, 3, js);
    }
}

void np_webview_eval_js_id(void* h, const char* js, int64_t cb_id) {
    if (!h || !js || cb_id < 0) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    if (w->ready && w->webview && !w->nav_in_flight) {
        np_wv_eval_js_id_now(w, js, cb_id);
    } else if (w->ready && w->nav_in_flight) {
        np_wv_queue_item(&w->after_load_head, &w->after_load_tail, 5, js, NULL, cb_id);
    } else {
        np_wv_queue_item(&w->pending_head, &w->pending_tail, 5, js, NULL, cb_id);
    }
}

int64_t np_webview_last_eval_ok(void) {
    return g_wv_last_eval_ok;
}

char* np_webview_eval_js_sync(void* h, const char* js, int64_t timeout_ms) {
    g_wv_last_eval_ok = 0;
    if (!h || !js) return np_wv_strdup_gc("WebViewError: invalid window or script");
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    if (w->closed) return np_wv_strdup_gc("WebViewError: window is closed");

    ULONGLONG deadline = GetTickCount64() + (ULONGLONG)(timeout_ms > 0 ? timeout_ms : 5000);
    while ((!w->ready || w->nav_in_flight) && !w->closed && GetTickCount64() < deadline) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                PostQuitMessage((int)msg.wParam);
                return np_wv_strdup_gc("WebViewError: event loop exited");
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if ((!w->ready || w->nav_in_flight) && !w->closed) {
            MsgWaitForMultipleObjects(0, NULL, FALSE, 10, QS_ALLINPUT);
        }
    }
    if (w->closed) return np_wv_strdup_gc("WebViewError: window is closed");
    if (!w->ready || !w->webview) return np_wv_strdup_gc("WebViewError: timed out waiting for WebView2 ready");

    NpEvalSyncState* st = (NpEvalSyncState*)calloc(1, sizeof(NpEvalSyncState));
    st->refs = 2; /* 1 for caller, 1 for handler */
    NpEvalSyncHandler* sh = (NpEvalSyncHandler*)calloc(1, sizeof(NpEvalSyncHandler));
    sh->lpVtbl = &g_eval_sync_vtbl;
    sh->refs = 1;
    sh->state = st;

    wchar_t* wjs = np_utf8_to_wide(js);
    if (wjs) {
        w->webview->lpVtbl->ExecuteScript(w->webview, wjs, sh);
        free(wjs);
    }
    np_eval_sync_release(sh);

    while (!st->done && !w->closed && GetTickCount64() < deadline) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                PostQuitMessage((int)msg.wParam);
                if (InterlockedDecrement(&st->refs) == 0) { free(st->result); free(st); }
                return np_wv_strdup_gc("WebViewError: event loop exited");
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!st->done && !w->closed) {
            MsgWaitForMultipleObjects(0, NULL, FALSE, 10, QS_ALLINPUT);
        }
    }

    char* out;
    if (st->done) {
        g_wv_last_eval_ok = st->ok ? 1 : 0;
        out = np_wv_strdup_gc(st->result ? st->result : (st->ok ? "null" : "WebViewError: ExecuteScript failed"));
    } else {
        g_wv_last_eval_ok = 0;
        out = np_wv_strdup_gc(w->closed ? "WebViewError: window closed" : "WebViewError: eval_js_sync timed out");
    }
    if (InterlockedDecrement(&st->refs) == 0) {
        free(st->result);
        free(st);
    }
    return out;
}

void np_webview_set_dispatch_error(const char* err) {
    free(g_wv_dispatch_err);
    g_wv_dispatch_err = (err && err[0]) ? _strdup(err) : NULL;
}

void np_webview_set_eval_dispatcher(void* fn) { g_wv_eval_dispatch = (NpWebViewEvalDispatchFn)fn; }
void np_webview_set_load_dispatcher(void* fn) { g_wv_load_dispatch = (NpWebViewLoadDispatchFn)fn; }
void np_webview_set_nav_dispatcher(void* fn) { g_wv_nav_dispatch = (NpWebViewNavDispatchFn)fn; }
void np_webview_set_title_dispatcher(void* fn) { g_wv_title_dispatch = (NpWebViewStrDispatchFn)fn; }
void np_webview_set_js_err_dispatcher(void* fn) { g_wv_js_err_dispatch = (NpWebViewStrDispatchFn)fn; }
void np_webview_set_void_dispatcher(void* fn) { g_wv_void_dispatch = (NpWebViewVoidDispatchFn)fn; }
void np_webview_set_timer_dispatcher(void* fn) { g_wv_timer_dispatch = (NpWebViewVoidDispatchFn)fn; }
void np_webview_set_post_dispatcher(void* fn) { g_wv_post_dispatch = (NpWebViewVoidDispatchFn)fn; }
void np_webview_set_destroy_dispatcher(void* fn) { g_wv_destroy_dispatch = (NpWebViewDestroyDispatchFn)fn; }

void np_webview_on_ready_id(void* h, int64_t id) { if (h) ((NpWebViewWindow*)h)->on_ready_id = id; }
void np_webview_on_load_id(void* h, int64_t id) { if (h) ((NpWebViewWindow*)h)->on_load_id = id; }
void np_webview_on_nav_id(void* h, int64_t id) { if (h) ((NpWebViewWindow*)h)->on_nav_id = id; }
void np_webview_on_title_id(void* h, int64_t id) { if (h) ((NpWebViewWindow*)h)->on_title_id = id; }
void np_webview_on_js_err_id(void* h, int64_t id) { if (h) ((NpWebViewWindow*)h)->on_js_err_id = id; }

int64_t np_webview_post(void* h, int64_t slot) {
    if (!h) return 0;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    if (!w->hwnd || w->closed) return 0;
    return PostMessageW(w->hwnd, NP_WV_WM_POST_FN, (WPARAM)slot, 0) ? 1 : 0;
}

void np_webview_set_timer(void* h, int64_t timer_id, int64_t ms) {
    if (!h || timer_id < 0) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    if (w->hwnd && !w->closed) {
        SetTimer(w->hwnd, (UINT_PTR)(timer_id + 1), (UINT)(ms > 0 ? ms : 1), NULL);
    }
}

void np_webview_kill_timer(void* h, int64_t timer_id) {
    if (!h || timer_id < 0) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    if (w->hwnd) KillTimer(w->hwnd, (UINT_PTR)(timer_id + 1));
}

void np_webview_map_dir(void* h, const char* host, const char* dir_path) {
    if (!h || !host || !dir_path) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    if (w->ready && w->webview) {
        np_wv_map_dir_now(w, host, dir_path);
    } else {
        np_wv_queue_item(&w->pending_head, &w->pending_tail, 6, host, dir_path, -1);
    }
}

char* np_webview_url(void* h) {
    if (!h) return np_wv_strdup_gc("");
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    if (!w->webview) return np_wv_strdup_gc("");
    LPWSTR wsrc = NULL;
    if (SUCCEEDED(w->webview->lpVtbl->get_Source(w->webview, &wsrc)) && wsrc) {
        char* u8 = np_wide_to_utf8_malloc(wsrc);
        np_co_task_mem_free(wsrc);
        char* res = np_wv_strdup_gc(u8 ? u8 : "");
        free(u8);
        return res;
    }
    return np_wv_strdup_gc("");
}

char* np_webview_document_title(void* h) {
    if (!h) return np_wv_strdup_gc("");
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    if (!w->webview) return np_wv_strdup_gc("");
    LPWSTR wt = NULL;
    if (SUCCEEDED(w->webview->lpVtbl->get_DocumentTitle(w->webview, &wt)) && wt) {
        char* u8 = np_wide_to_utf8_malloc(wt);
        np_co_task_mem_free(wt);
        char* res = np_wv_strdup_gc(u8 ? u8 : "");
        free(u8);
        return res;
    }
    return np_wv_strdup_gc("");
}

void np_webview_reload(void* h) {
    if (h && ((NpWebViewWindow*)h)->webview) ((NpWebViewWindow*)h)->webview->lpVtbl->Reload(((NpWebViewWindow*)h)->webview);
}
void np_webview_go_back(void* h) {
    if (h && ((NpWebViewWindow*)h)->webview) ((NpWebViewWindow*)h)->webview->lpVtbl->GoBack(((NpWebViewWindow*)h)->webview);
}
void np_webview_go_forward(void* h) {
    if (h && ((NpWebViewWindow*)h)->webview) ((NpWebViewWindow*)h)->webview->lpVtbl->GoForward(((NpWebViewWindow*)h)->webview);
}
void np_webview_stop(void* h) {
    if (h && ((NpWebViewWindow*)h)->webview) ((NpWebViewWindow*)h)->webview->lpVtbl->Stop(((NpWebViewWindow*)h)->webview);
}
void np_webview_open_devtools(void* h) {
    if (h && ((NpWebViewWindow*)h)->webview) ((NpWebViewWindow*)h)->webview->lpVtbl->OpenDevToolsWindow(((NpWebViewWindow*)h)->webview);
}
void np_webview_show(void* h) {
    if (h && ((NpWebViewWindow*)h)->hwnd) { ShowWindow(((NpWebViewWindow*)h)->hwnd, SW_SHOW); UpdateWindow(((NpWebViewWindow*)h)->hwnd); }
}
void np_webview_hide(void* h) {
    if (h && ((NpWebViewWindow*)h)->hwnd) ShowWindow(((NpWebViewWindow*)h)->hwnd, SW_HIDE);
}
int64_t np_webview_poll(void* h) {
    if (!h) return 0;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    MSG msg;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            PostQuitMessage((int)msg.wParam);
            return 0;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return w->closed ? 0 : 1;
}

void np_webview_set_async_dispatcher(void* fn) { g_wv_async_dispatch = (NpWebViewAsyncDispatchFn)fn; }
void np_webview_set_new_window_dispatcher(void* fn) { g_wv_new_win_dispatch = (NpWebViewNavDispatchFn)fn; }
void np_webview_on_new_window_id(void* h, int64_t id) { if (h) ((NpWebViewWindow*)h)->on_new_win_id = id; }

void np_webview_resolve_req(void* h, int64_t req_id, const char* value, int64_t is_json, int64_t is_err) {
    if (!h) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    if (w->closed || !w->webview) return;
    char* esc = np_js_escape_string(value ? value : "");
    if (!esc) return;
    size_t jlen = strlen(esc) + 80;
    char* js = (char*)malloc(jlen);
    if (js) {
        const char* fn_name = is_err ? "window.__np_reject" : (is_json ? "window.__np_resolve_json" : "window.__np_resolve");
        snprintf(js, jlen, "%s(%lld, %s);", fn_name, (long long)req_id, esc);
        np_wv_exec_js_now(w, js);
        free(js);
    }
    free(esc);
}

void np_webview_set_background_color(void* h, int64_t r, int64_t g, int64_t b, int64_t a) {
    if (!h) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    w->has_bg_color = 1;
    w->bg_color.R = (uint8_t)(r & 0xFF);
    w->bg_color.G = (uint8_t)(g & 0xFF);
    w->bg_color.B = (uint8_t)(b & 0xFF);
    w->bg_color.A = (uint8_t)(a & 0xFF);
    if (w->controller) {
        NpWebView2Controller2* ctrl2 = NULL;
        if (SUCCEEDED(w->controller->lpVtbl->base.QueryInterface(w->controller, &NP_IID_ICoreWebView2Controller2, (void**)&ctrl2)) && ctrl2) {
            ctrl2->lpVtbl->put_DefaultBackgroundColor(ctrl2, w->bg_color);
            ctrl2->lpVtbl->base.base.Release(ctrl2);
        }
    }
}

void np_webview_set_zoom(void* h, double factor) {
    if (!h || factor <= 0.0) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    w->pending_zoom = factor;
    if (w->controller) {
        w->controller->lpVtbl->put_ZoomFactor(w->controller, factor);
    }
}

typedef struct NpCapSyncState {
    LONG refs;
    int done;
    int ok;
} NpCapSyncState;

typedef struct NpCapSyncHandler {
    void* lpVtbl;
    LONG refs;
    NpCapSyncState* state;
} NpCapSyncHandler;

static ULONG STDMETHODCALLTYPE np_cap_release(void* self) {
    NpCapSyncHandler* h = (NpCapSyncHandler*)self;
    ULONG r = (ULONG)InterlockedDecrement(&h->refs);
    if (r == 0) {
        if (h->state && InterlockedDecrement(&h->state->refs) == 0) {
            free(h->state);
        }
        free(h);
    }
    return r;
}

static HRESULT STDMETHODCALLTYPE np_cap_invoke(void* self, HRESULT err) {
    NpCapSyncHandler* h = (NpCapSyncHandler*)self;
    if (h->state) {
        h->state->ok = SUCCEEDED(err) ? 1 : 0;
        h->state->done = 1;
    }
    return S_OK;
}

static struct {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *Invoke)(void*, HRESULT);
} g_cap_vtbl = { { np_cb_qi, np_cb_addref, np_cap_release }, np_cap_invoke };

int64_t np_webview_capture_png(void* h, const char* file_path, int64_t timeout_ms) {
    if (!h || !file_path || !file_path[0]) return 0;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    if (w->closed) return 0;

    HMODULE shlwapi = LoadLibraryA("shlwapi.dll");
    if (!shlwapi) return 0;
    typedef HRESULT (WINAPI *SHCreateStreamOnFileWFn)(LPCWSTR, DWORD, void**);
    SHCreateStreamOnFileWFn create_stream = (SHCreateStreamOnFileWFn)GetProcAddress(shlwapi, "SHCreateStreamOnFileW");
    if (!create_stream) return 0;

    ULONGLONG deadline = GetTickCount64() + (ULONGLONG)(timeout_ms > 0 ? timeout_ms : 5000);
    while ((!w->ready || w->nav_in_flight) && !w->closed && GetTickCount64() < deadline) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { PostQuitMessage((int)msg.wParam); return 0; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if ((!w->ready || w->nav_in_flight) && !w->closed) {
            MsgWaitForMultipleObjects(0, NULL, FALSE, 10, QS_ALLINPUT);
        }
    }
    if (w->closed || !w->ready || !w->webview) return 0;

    wchar_t* wpath = np_utf8_to_wide(file_path);
    if (!wpath) return 0;
    NpIUnknown* stm = NULL;
    /* STGM_CREATE (0x1000) | STGM_WRITE (0x0001) | STGM_SHARE_EXCLUSIVE (0x0010) = 0x1011 */
    HRESULT hr = create_stream(wpath, 0x1011, (void**)&stm);
    free(wpath);
    if (FAILED(hr) || !stm) return 0;

    NpCapSyncState* st = (NpCapSyncState*)calloc(1, sizeof(NpCapSyncState));
    st->refs = 2;
    NpCapSyncHandler* ch = (NpCapSyncHandler*)calloc(1, sizeof(NpCapSyncHandler));
    ch->lpVtbl = &g_cap_vtbl;
    ch->refs = 1;
    ch->state = st;

    hr = w->webview->lpVtbl->CapturePreview(w->webview, 0 /* PNG */, stm, ch);
    np_cap_release(ch);
    if (FAILED(hr)) {
        stm->lpVtbl->Release(stm);
        if (InterlockedDecrement(&st->refs) == 0) free(st);
        return 0;
    }

    while (!st->done && !w->closed && GetTickCount64() < deadline) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { PostQuitMessage((int)msg.wParam); break; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!st->done && !w->closed) {
            MsgWaitForMultipleObjects(0, NULL, FALSE, 10, QS_ALLINPUT);
        }
    }
    stm->lpVtbl->Release(stm);
    int64_t ok = (st->done && st->ok) ? 1 : 0;
    if (InterlockedDecrement(&st->refs) == 0) free(st);
    return ok;
}

void np_webview_maximize(void* h) { if (h && ((NpWebViewWindow*)h)->hwnd) ShowWindow(((NpWebViewWindow*)h)->hwnd, SW_MAXIMIZE); }
void np_webview_minimize(void* h) { if (h && ((NpWebViewWindow*)h)->hwnd) ShowWindow(((NpWebViewWindow*)h)->hwnd, SW_MINIMIZE); }
void np_webview_restore(void* h) { if (h && ((NpWebViewWindow*)h)->hwnd) ShowWindow(((NpWebViewWindow*)h)->hwnd, SW_RESTORE); }
void np_webview_focus(void* h) {
    if (h && ((NpWebViewWindow*)h)->hwnd) {
        SetForegroundWindow(((NpWebViewWindow*)h)->hwnd);
        SetFocus(((NpWebViewWindow*)h)->hwnd);
    }
}
int64_t np_webview_is_open(void* h) {
    if (!h) return 0;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    return (!w->closed && w->hwnd) ? 1 : 0;
}
void np_webview_set_always_on_top(void* h, int64_t enabled) {
    if (h && ((NpWebViewWindow*)h)->hwnd) {
        SetWindowPos(((NpWebViewWindow*)h)->hwnd, enabled ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    }
}
int64_t np_webview_get_width(void* h) {
    if (!h || !((NpWebViewWindow*)h)->hwnd) return 0;
    RECT rc;
    if (GetWindowRect(((NpWebViewWindow*)h)->hwnd, &rc)) return (int64_t)(rc.right - rc.left);
    return 0;
}
int64_t np_webview_get_height(void* h) {
    if (!h || !((NpWebViewWindow*)h)->hwnd) return 0;
    RECT rc;
    if (GetWindowRect(((NpWebViewWindow*)h)->hwnd, &rc)) return (int64_t)(rc.bottom - rc.top);
    return 0;
}

void np_webview_serve_bytes(void* h, const char* url, const void* data, int64_t len, const char* content_type, int64_t status) {
    if (!h || !url || !url[0] || len < 0) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    for (NpWvMemAsset* a = w->mem_assets; a; a = a->next) {
        if (strcmp(a->url, url) == 0) {
            free(a->data);
            a->data = (unsigned char*)malloc((size_t)(len > 0 ? len : 1));
            if (a->data && len > 0 && data) memcpy(a->data, data, (size_t)len);
            a->len = (size_t)len;
            free(a->content_type);
            a->content_type = _strdup(content_type ? content_type : "application/octet-stream");
            a->status = (int)(status > 0 ? status : 200);
            if (w->ready && w->webview) np_wv_hook_webres_for_asset(w, url);
            return;
        }
    }
    NpWvMemAsset* a = (NpWvMemAsset*)calloc(1, sizeof(NpWvMemAsset));
    a->url = _strdup(url);
    a->data = (unsigned char*)malloc((size_t)(len > 0 ? len : 1));
    if (a->data && len > 0 && data) memcpy(a->data, data, (size_t)len);
    a->len = (size_t)len;
    a->content_type = _strdup(content_type ? content_type : "application/octet-stream");
    a->status = (int)(status > 0 ? status : 200);
    a->next = w->mem_assets;
    w->mem_assets = a;
    if (w->ready && w->webview) np_wv_hook_webres_for_asset(w, url);
}

void np_webview_serve_text(void* h, const char* url, const char* body, const char* content_type, int64_t status) {
    if (!body) body = "";
    np_webview_serve_bytes(h, url, body, (int64_t)strlen(body), content_type ? content_type : "text/html; charset=utf-8", status);
}

void np_webview_clear_served(void* h) {
    if (!h) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    NpWvMemAsset* a = w->mem_assets;
    w->mem_assets = NULL;
    while (a) {
        NpWvMemAsset* nxt = a->next;
        if (w->webview && a->url) {
            wchar_t* wurl = np_utf8_to_wide(a->url);
            if (wurl) {
                w->webview->lpVtbl->RemoveWebResourceRequestedFilter(w->webview, wurl, 0);
                free(wurl);
            }
        }
        free(a->url);
        free(a->data);
        free(a->content_type);
        free(a);
        a = nxt;
    }
}

typedef struct NpPdfSyncState {
    LONG refs;
    int done;
    int ok;
} NpPdfSyncState;

typedef struct NpPdfSyncHandler {
    void* lpVtbl;
    LONG refs;
    NpPdfSyncState* state;
} NpPdfSyncHandler;

static ULONG STDMETHODCALLTYPE np_pdf_release(void* self) {
    NpPdfSyncHandler* h = (NpPdfSyncHandler*)self;
    ULONG r = (ULONG)InterlockedDecrement(&h->refs);
    if (r == 0) {
        if (h->state && InterlockedDecrement(&h->state->refs) == 0) free(h->state);
        free(h);
    }
    return r;
}

static HRESULT STDMETHODCALLTYPE np_pdf_invoke(void* self, HRESULT err, BOOL is_ok) {
    NpPdfSyncHandler* h = (NpPdfSyncHandler*)self;
    if (h->state) {
        h->state->ok = (SUCCEEDED(err) && is_ok) ? 1 : 0;
        h->state->done = 1;
    }
    return S_OK;
}

static struct {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *Invoke)(void*, HRESULT, BOOL);
} g_pdf_vtbl = { { np_cb_qi, np_cb_addref, np_pdf_release }, np_pdf_invoke };

int64_t np_webview_print_to_pdf(void* h, const char* file_path, int64_t timeout_ms) {
    if (!h || !file_path || !file_path[0]) return 0;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    if (w->closed) return 0;

    ULONGLONG deadline = GetTickCount64() + (ULONGLONG)(timeout_ms > 0 ? timeout_ms : 10000);
    while ((!w->ready || w->nav_in_flight) && !w->closed && GetTickCount64() < deadline) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { PostQuitMessage((int)msg.wParam); return 0; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if ((!w->ready || w->nav_in_flight) && !w->closed) {
            MsgWaitForMultipleObjects(0, NULL, FALSE, 10, QS_ALLINPUT);
        }
    }
    if (w->closed || !w->ready || !w->webview) return 0;

    NpWebView2_7* wv7 = NULL;
    if (FAILED(w->webview->lpVtbl->base.QueryInterface(w->webview, &NP_IID_ICoreWebView2_7, (void**)&wv7)) || !wv7) {
        return 0;
    }

    wchar_t* wpath = np_utf8_to_wide(file_path);
    if (!wpath) { wv7->lpVtbl->base.base.base.Release(wv7); return 0; }

    NpPdfSyncState* st = (NpPdfSyncState*)calloc(1, sizeof(NpPdfSyncState));
    st->refs = 2;
    NpPdfSyncHandler* ph = (NpPdfSyncHandler*)calloc(1, sizeof(NpPdfSyncHandler));
    ph->lpVtbl = &g_pdf_vtbl; ph->refs = 1; ph->state = st;

    HRESULT hr = wv7->lpVtbl->PrintToPdf(wv7, wpath, NULL, ph);
    free(wpath);
    np_pdf_release(ph);
    if (FAILED(hr)) {
        wv7->lpVtbl->base.base.base.Release(wv7);
        if (InterlockedDecrement(&st->refs) == 0) free(st);
        return 0;
    }

    while (!st->done && !w->closed && GetTickCount64() < deadline) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { PostQuitMessage((int)msg.wParam); break; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!st->done && !w->closed) {
            MsgWaitForMultipleObjects(0, NULL, FALSE, 10, QS_ALLINPUT);
        }
    }
    wv7->lpVtbl->base.base.base.Release(wv7);
    int64_t ok = (st->done && st->ok) ? 1 : 0;
    if (InterlockedDecrement(&st->refs) == 0) free(st);
    return ok;
}

void np_webview_allow_origin(void* h, const char* prefix) {
    if (!h || !prefix || !prefix[0]) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    NpWvOrigin* o = (NpWvOrigin*)calloc(1, sizeof(NpWvOrigin));
    o->prefix = _strdup(prefix);
    o->next = w->allowed_origins;
    w->allowed_origins = o;
}

void np_webview_clear_allowed_origins(void* h) {
    if (!h) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    NpWvOrigin* o = w->allowed_origins;
    w->allowed_origins = NULL;
    while (o) {
        NpWvOrigin* nxt = o->next;
        free(o->prefix);
        free(o);
        o = nxt;
    }
    NpWvMemAsset* a = w->mem_assets;
    w->mem_assets = NULL;
    while (a) {
        NpWvMemAsset* nxt = a->next;
        free(a->url);
        free(a->data);
        free(a->content_type);
        free(a);
        a = nxt;
    }
}

void np_webview_set_closure_dispatcher(void* dispatch_fn) {
    g_wv_closure_dispatch = (NpWebViewClosureDispatchFn)dispatch_fn;
}

void np_webview_set_close_dispatcher(void* dispatch_fn) {
    g_wv_close_dispatch = (NpWebViewCloseDispatchFn)dispatch_fn;
}

void np_webview_on_close_id(void* h, int64_t cb_id) {
    if (!h) return;
    ((NpWebViewWindow*)h)->on_close_id = cb_id;
}

void np_webview_center(void* h) {
    if (!h) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    if (!w->hwnd) return;
    RECT wr;
    if (!GetWindowRect(w->hwnd, &wr)) return;
    int ww = wr.right - wr.left;
    int wh = wr.bottom - wr.top;
    HMONITOR mon = MonitorFromWindow(w->hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        int x = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - ww) / 2;
        int y = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - wh) / 2;
        SetWindowPos(w->hwnd, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    }
}

void np_webview_set_min_size(void* h, int64_t min_w, int64_t min_h) {
    if (!h) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    w->min_w = (min_w > 0) ? (int)min_w : 0;
    w->min_h = (min_h > 0) ? (int)min_h : 0;
}

void np_webview_set_dark_titlebar(void* h, int64_t enabled) {
    if (!h) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    if (!w->hwnd) return;
    HMODULE dwm = LoadLibraryA("dwmapi.dll");
    if (!dwm) return;
    typedef HRESULT (WINAPI *DwmSetAttrFn)(HWND, DWORD, LPCVOID, DWORD);
    DwmSetAttrFn fn = (DwmSetAttrFn)GetProcAddress(dwm, "DwmSetWindowAttribute");
    if (fn) {
        BOOL val = enabled ? TRUE : FALSE;
        fn(w->hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &val, sizeof(val));
    }
}

void np_webview_set_fullscreen(void* h, int64_t enabled) {
    if (!h) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    if (!w->hwnd) return;
    int want = enabled ? 1 : 0;
    if (want == w->is_fullscreen) return;
    if (want) {
        w->saved_style = (DWORD)GetWindowLongW(w->hwnd, GWL_STYLE);
        w->saved_wp.length = sizeof(WINDOWPLACEMENT);
        GetWindowPlacement(w->hwnd, &w->saved_wp);
        HMONITOR mon = MonitorFromWindow(w->hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi;
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(mon, &mi)) {
            SetWindowLongW(w->hwnd, GWL_STYLE, (LONG)(w->saved_style & ~WS_OVERLAPPEDWINDOW));
            SetWindowPos(w->hwnd, HWND_TOP,
                         mi.rcMonitor.left, mi.rcMonitor.top,
                         mi.rcMonitor.right - mi.rcMonitor.left,
                         mi.rcMonitor.bottom - mi.rcMonitor.top,
                         SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
            w->is_fullscreen = 1;
        }
    } else {
        SetWindowLongW(w->hwnd, GWL_STYLE, (LONG)w->saved_style);
        SetWindowPlacement(w->hwnd, &w->saved_wp);
        SetWindowPos(w->hwnd, NULL, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        w->is_fullscreen = 0;
    }
}

void np_webview_init_js(void* h, const char* js) {
    if (!h || !js) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    if (w->ready && w->webview) {
        wchar_t* wjs = np_utf8_to_wide(js);
        if (wjs) {
            w->webview->lpVtbl->AddScriptToExecuteOnDocumentCreated(w->webview, wjs, NULL);
            free(wjs);
        }
    } else {
        np_wv_queue_pending(w, 4, js);
    }
}

void np_webview_emit(void* h, const char* event_name, const char* data) {
    if (!h || !event_name) return;
    char* ev_esc = np_js_escape_string(event_name);
    char* dt_esc = np_js_escape_string(data ? data : "");
    if (ev_esc && dt_esc) {
        size_t sz = strlen(ev_esc) + strlen(dt_esc) + 64;
        char* js = (char*)malloc(sz);
        if (js) {
            snprintf(js, sz, "if(window.newpy){window.newpy.emit(%s, %s);}", ev_esc, dt_esc);
            np_webview_eval_js(h, js);
            free(js);
        }
    }
    free(ev_esc);
    free(dt_esc);
}

void np_webview_emit_json(void* h, const char* event_name, const char* json_str) {
    if (!h || !event_name) return;
    char* ev_esc = np_js_escape_string(event_name);
    char* js_esc = np_js_escape_string(json_str ? json_str : "null");
    if (ev_esc && js_esc) {
        size_t sz = strlen(ev_esc) + strlen(js_esc) + 96;
        char* js = (char*)malloc(sz);
        if (js) {
            snprintf(js, sz, "if(window.newpy){window.newpy.emit(%s, JSON.parse(%s));}", ev_esc, js_esc);
            np_webview_eval_js(h, js);
            free(js);
        }
    }
    free(ev_esc);
    free(js_esc);
}

static void np_webview_register_binding(NpWebViewWindow* w, const char* name, NpWebViewBindFn fn, int64_t cb_id, int is_json, int is_async) {
    for (NpWvBinding* existing = w->bindings; existing; existing = existing->next) {
        if (strcmp(existing->name, name) == 0) {
            existing->fn = fn;
            existing->cb_id = cb_id;
            existing->is_json = is_json;
            existing->is_async = is_async;
            if (w->ready && w->webview) {
                np_wv_emit_binding_js(w, existing, 1);
            }
            return;
        }
    }
    NpWvBinding* b = (NpWvBinding*)calloc(1, sizeof(NpWvBinding));
    b->name = _strdup(name);
    b->fn = fn;
    b->cb_id = cb_id;
    b->is_json = is_json;
    b->is_async = is_async;
    b->next = w->bindings;
    w->bindings = b;
    if (w->ready && w->webview) {
        np_wv_emit_binding_js(w, b, 1);
    }
}

void np_webview_bind(void* h, const char* name, void* fn_ptr) {
    if (!h || !name || !fn_ptr) return;
    np_webview_register_binding((NpWebViewWindow*)h, name, (NpWebViewBindFn)fn_ptr, -1, 0, 0);
}

void np_webview_bind_id(void* h, const char* name, int64_t cb_id) {
    if (!h || !name || cb_id < 0) return;
    np_webview_register_binding((NpWebViewWindow*)h, name, NULL, cb_id, 0, 0);
}

void np_webview_bind_json_id(void* h, const char* name, int64_t cb_id) {
    if (!h || !name || cb_id < 0) return;
    np_webview_register_binding((NpWebViewWindow*)h, name, NULL, cb_id, 1, 0);
}

void np_webview_bind_async_id(void* h, const char* name, int64_t cb_id, int64_t is_json) {
    if (!h || !name || cb_id < 0) return;
    np_webview_register_binding((NpWebViewWindow*)h, name, NULL, cb_id, is_json ? 1 : 0, 1);
}

int64_t np_webview_unbind_ret_id(void* h, const char* name) {
    if (!h || !name) return -1;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    int64_t removed_id = -1;
    NpWvBinding** pp = &w->bindings;
    while (*pp) {
        if (strcmp((*pp)->name, name) == 0) {
            NpWvBinding* del = *pp;
            *pp = del->next;
            removed_id = del->cb_id;
            if (del->script_slot) {
                del->script_slot->removed = 1;
                if (del->script_slot->script_id && w->webview) {
                    w->webview->lpVtbl->RemoveScriptToExecuteOnDocumentCreated(w->webview, del->script_slot->script_id);
                }
                np_wv_script_slot_release(del->script_slot);
            }
            free(del->name);
            free(del);
            break;
        }
        pp = &(*pp)->next;
    }
    if (w->ready && w->webview) {
        char* esc = np_js_escape_string(name);
        if (esc) {
            size_t sz = strlen(esc) + 32;
            char* js = (char*)malloc(sz);
            if (js) {
                snprintf(js, sz, "try{delete window[%s];}catch(_){}", esc);
                np_wv_exec_js_now(w, js);
                free(js);
            }
            free(esc);
        }
    }
    return removed_id;
}

void np_webview_unbind(void* h, const char* name) {
    (void)np_webview_unbind_ret_id(h, name);
}

void np_webview_close(void* h) {
    if (!h) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    if (w->hwnd) PostMessageW(w->hwnd, WM_CLOSE, 0, 0);
}

void np_webview_run(void* h) {
    if (!h) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    ShowWindow(w->hwnd, SW_SHOW);
    UpdateWindow(w->hwnd);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    np_gc_set_finalizer(w, NULL);
    np_wv_cleanup(w);
}

/* ---- Native OS Dialogs ---- */
void np_dialog_alert(const char* title, const char* message) {
    wchar_t* wt = np_utf8_to_wide(title ? title : "Alert");
    wchar_t* wm = np_utf8_to_wide(message ? message : "");
    MessageBoxW(NULL, wm, wt, MB_OK | MB_ICONINFORMATION);
    free(wt);
    free(wm);
}

int64_t np_dialog_confirm(const char* title, const char* message) {
    wchar_t* wt = np_utf8_to_wide(title ? title : "Confirm");
    wchar_t* wm = np_utf8_to_wide(message ? message : "");
    int r = MessageBoxW(NULL, wm, wt, MB_YESNO | MB_ICONQUESTION);
    free(wt);
    free(wm);
    return (r == IDYES) ? 1 : 0;
}

static wchar_t* np_build_win_filter(const char* filter) {
    /* Convert "Text (*.txt)|*.txt|All (*.*)|*.*" to double-NUL-terminated wide string */
    if (!filter || !filter[0]) filter = "All Files (*.*)|*.*";
    wchar_t* wf = np_utf8_to_wide(filter);
    size_t len = wcslen(wf);
    wchar_t* out = (wchar_t*)calloc(len + 3, sizeof(wchar_t));
    for (size_t i = 0; i < len; ++i) {
        out[i] = (wf[i] == L'|') ? L'\0' : wf[i];
    }
    out[len] = L'\0';
    out[len + 1] = L'\0';
    free(wf);
    return out;
}

static char* np_dialog_file_common(HWND owner, const char* title, const char* filter, int is_save) {
    HMODULE cd = LoadLibraryA("comdlg32.dll");
    if (!cd) return np_wv_strdup_gc("");
    GetOpenSaveFn fn = (GetOpenSaveFn)GetProcAddress(cd, is_save ? "GetSaveFileNameW" : "GetOpenFileNameW");
    if (!fn) return np_wv_strdup_gc("");

    wchar_t file_buf[4096];
    file_buf[0] = L'\0';
    wchar_t* wt = np_utf8_to_wide(title ? title : (is_save ? "Save File" : "Open File"));
    wchar_t* wf = np_build_win_filter(filter);

    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = wf;
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = 4096;
    ofn.lpstrTitle = wt;
    ofn.Flags = is_save ? (OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST) : (OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST);

    BOOL ok = fn(&ofn);
    free(wt);
    free(wf);
    if (!ok) return np_wv_strdup_gc("");
    char* u8 = np_wide_to_utf8_malloc(file_buf);
    char* res = np_wv_strdup_gc(u8 ? u8 : "");
    free(u8);
    return res;
}

char* np_dialog_open_file(const char* title, const char* filter) {
    return np_dialog_file_common(NULL, title, filter, 0);
}

char* np_dialog_save_file(const char* title, const char* filter) {
    return np_dialog_file_common(NULL, title, filter, 1);
}

void np_webview_alert(void* h, const char* title, const char* message) {
    HWND owner = h ? ((NpWebViewWindow*)h)->hwnd : NULL;
    wchar_t* wt = np_utf8_to_wide(title ? title : "Alert");
    wchar_t* wm = np_utf8_to_wide(message ? message : "");
    MessageBoxW(owner, wm, wt, MB_OK | MB_ICONINFORMATION);
    free(wt);
    free(wm);
}

int64_t np_webview_confirm(void* h, const char* title, const char* message) {
    HWND owner = h ? ((NpWebViewWindow*)h)->hwnd : NULL;
    wchar_t* wt = np_utf8_to_wide(title ? title : "Confirm");
    wchar_t* wm = np_utf8_to_wide(message ? message : "");
    int r = MessageBoxW(owner, wm, wt, MB_YESNO | MB_ICONQUESTION);
    free(wt);
    free(wm);
    return (r == IDYES) ? 1 : 0;
}

char* np_webview_open_file(void* h, const char* title, const char* filter) {
    HWND owner = h ? ((NpWebViewWindow*)h)->hwnd : NULL;
    return np_dialog_file_common(owner, title, filter, 0);
}

char* np_webview_save_file(void* h, const char* title, const char* filter) {
    HWND owner = h ? ((NpWebViewWindow*)h)->hwnd : NULL;
    return np_dialog_file_common(owner, title, filter, 1);
}

#else
/* POSIX stubs (macOS WKWebView / Linux WebKitGTK can be wired here later) */
int64_t np_webview_is_available(void) { return 0; }
void* np_webview_new(const char* title, int64_t w, int64_t h, int64_t r, int64_t d) {
    (void)title; (void)w; (void)h; (void)r; (void)d;
    np_throw("WebViewError: std/webview is currently supported on Windows");
    return NULL;
}
void np_webview_set_title(void* h, const char* t) { (void)h; (void)t; }
void np_webview_set_size(void* h, int64_t w, int64_t hi) { (void)h; (void)w; (void)hi; }
void np_webview_set_html(void* h, const char* s) { (void)h; (void)s; }
void np_webview_navigate(void* h, const char* u) { (void)h; (void)u; }
void np_webview_eval_js(void* h, const char* j) { (void)h; (void)j; }
void np_webview_set_closure_dispatcher(void* f) { (void)f; }
void np_webview_bind(void* h, const char* n, void* f) { (void)h; (void)n; (void)f; }
void np_webview_bind_id(void* h, const char* n, int64_t id) { (void)h; (void)n; (void)id; }
void np_webview_close(void* h) { (void)h; }
void np_webview_run(void* h) { (void)h; }
void np_dialog_alert(const char* t, const char* m) { (void)t; (void)m; }
int64_t np_dialog_confirm(const char* t, const char* m) { (void)t; (void)m; return 0; }
char* np_dialog_open_file(const char* t, const char* f) { (void)t; (void)f; return np_wv_strdup_gc(""); }
char* np_dialog_save_file(const char* t, const char* f) { (void)t; (void)f; return np_wv_strdup_gc(""); }
void np_webview_set_close_dispatcher(void* f) { (void)f; }
void np_webview_on_close_id(void* h, int64_t id) { (void)h; (void)id; }
void np_webview_center(void* h) { (void)h; }
void np_webview_set_min_size(void* h, int64_t w, int64_t hi) { (void)h; (void)w; (void)hi; }
void np_webview_set_dark_titlebar(void* h, int64_t en) { (void)h; (void)en; }
void np_webview_set_fullscreen(void* h, int64_t en) { (void)h; (void)en; }
void np_webview_init_js(void* h, const char* j) { (void)h; (void)j; }
void np_webview_emit(void* h, const char* e, const char* d) { (void)h; (void)e; (void)d; }
void np_webview_alert(void* h, const char* t, const char* m) { (void)h; (void)t; (void)m; }
int64_t np_webview_confirm(void* h, const char* t, const char* m) { (void)h; (void)t; (void)m; return 0; }
char* np_webview_open_file(void* h, const char* t, const char* f) { (void)h; (void)t; (void)f; return np_wv_strdup_gc(""); }
char* np_webview_save_file(void* h, const char* t, const char* f) { (void)h; (void)t; (void)f; return np_wv_strdup_gc(""); }
void* np_webview_new_ex(const char* title, int64_t w, int64_t h, int64_t r, int64_t d, const char* dd) {
    (void)dd;
    return np_webview_new(title, w, h, r, d);
}
void np_webview_post_lock(void) {}
void np_webview_post_unlock(void) {}
int64_t np_webview_post(void* h, int64_t s) { (void)h; (void)s; return 0; }
void np_webview_set_timer(void* h, int64_t id, int64_t ms) { (void)h; (void)id; (void)ms; }
void np_webview_kill_timer(void* h, int64_t id) { (void)h; (void)id; }
void np_webview_eval_js_id(void* h, const char* j, int64_t id) { (void)h; (void)j; (void)id; }
int64_t np_webview_last_eval_ok(void) { return 0; }
char* np_webview_eval_js_sync(void* h, const char* j, int64_t t) { (void)h; (void)j; (void)t; return np_wv_strdup_gc(""); }
void np_webview_set_dispatch_error(const char* e) { (void)e; }
void np_webview_set_eval_dispatcher(void* f) { (void)f; }
void np_webview_set_load_dispatcher(void* f) { (void)f; }
void np_webview_set_nav_dispatcher(void* f) { (void)f; }
void np_webview_set_title_dispatcher(void* f) { (void)f; }
void np_webview_set_js_err_dispatcher(void* f) { (void)f; }
void np_webview_set_void_dispatcher(void* f) { (void)f; }
void np_webview_set_timer_dispatcher(void* f) { (void)f; }
void np_webview_set_post_dispatcher(void* f) { (void)f; }
void np_webview_set_destroy_dispatcher(void* f) { (void)f; }
void np_webview_on_ready_id(void* h, int64_t id) { (void)h; (void)id; }
void np_webview_on_load_id(void* h, int64_t id) { (void)h; (void)id; }
void np_webview_on_nav_id(void* h, int64_t id) { (void)h; (void)id; }
void np_webview_on_title_id(void* h, int64_t id) { (void)h; (void)id; }
void np_webview_on_js_err_id(void* h, int64_t id) { (void)h; (void)id; }
void np_webview_bind_json_id(void* h, const char* n, int64_t id) { (void)h; (void)n; (void)id; }
void np_webview_unbind(void* h, const char* n) { (void)h; (void)n; }
void np_webview_emit_json(void* h, const char* e, const char* j) { (void)h; (void)e; (void)j; }
void np_webview_map_dir(void* h, const char* host, const char* dir) { (void)h; (void)host; (void)dir; }
char* np_webview_url(void* h) { (void)h; return np_wv_strdup_gc(""); }
char* np_webview_document_title(void* h) { (void)h; return np_wv_strdup_gc(""); }
void np_webview_reload(void* h) { (void)h; }
void np_webview_go_back(void* h) { (void)h; }
void np_webview_go_forward(void* h) { (void)h; }
void np_webview_stop(void* h) { (void)h; }
void np_webview_open_devtools(void* h) { (void)h; }
void np_webview_show(void* h) { (void)h; }
void np_webview_hide(void* h) { (void)h; }
int64_t np_webview_poll(void* h) { (void)h; return 0; }
void np_webview_allow_origin(void* h, const char* p) { (void)h; (void)p; }
void np_webview_clear_allowed_origins(void* h) { (void)h; }
void np_webview_set_async_dispatcher(void* f) { (void)f; }
void np_webview_set_new_window_dispatcher(void* f) { (void)f; }
void np_webview_on_new_window_id(void* h, int64_t id) { (void)h; (void)id; }
void np_webview_bind_async_id(void* h, const char* n, int64_t id, int64_t j) { (void)h; (void)n; (void)id; (void)j; }
int64_t np_webview_unbind_ret_id(void* h, const char* n) { (void)h; (void)n; return -1; }
void np_webview_resolve_req(void* h, int64_t r, const char* v, int64_t j, int64_t e) { (void)h; (void)r; (void)v; (void)j; (void)e; }
void np_webview_set_background_color(void* h, int64_t r, int64_t g, int64_t b, int64_t a) { (void)h; (void)r; (void)g; (void)b; (void)a; }
void np_webview_set_zoom(void* h, double f) { (void)h; (void)f; }
int64_t np_webview_capture_png(void* h, const char* p, int64_t t) { (void)h; (void)p; (void)t; return 0; }
void np_webview_maximize(void* h) { (void)h; }
void np_webview_minimize(void* h) { (void)h; }
void np_webview_restore(void* h) { (void)h; }
void np_webview_focus(void* h) { (void)h; }
int64_t np_webview_is_open(void* h) { (void)h; return 0; }
void np_webview_set_always_on_top(void* h, int64_t e) { (void)h; (void)e; }
int64_t np_webview_get_width(void* h) { (void)h; return 0; }
int64_t np_webview_get_height(void* h) { (void)h; return 0; }
void np_webview_serve_bytes(void* h, const char* u, const void* d, int64_t l, const char* c, int64_t s) { (void)h; (void)u; (void)d; (void)l; (void)c; (void)s; }
void np_webview_serve_text(void* h, const char* u, const char* b, const char* c, int64_t s) { (void)h; (void)u; (void)b; (void)c; (void)s; }
void np_webview_clear_served(void* h) { (void)h; }
int64_t np_webview_print_to_pdf(void* h, const char* p, int64_t t) { (void)h; (void)p; (void)t; return 0; }
#endif
