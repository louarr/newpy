/* =========================================================================
 * NewPy Runtime: Native Desktop WebView2 GUI + OS Dialogs (Milestone 18)
 * Zero external SDK or DLL dependencies on Windows 10/11.
 * ========================================================================= */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Implemented in newpy_rt.c */
extern void* np_alloc(int64_t bytes);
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

typedef struct NpWebView2Vtbl {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *get_Settings)(void*, NpWebView2Settings**);       /* 3 */
    HRESULT (STDMETHODCALLTYPE *get_Source)(void*, LPWSTR*);                       /* 4 */
    HRESULT (STDMETHODCALLTYPE *Navigate)(void*, LPCWSTR);                         /* 5 */
    HRESULT (STDMETHODCALLTYPE *NavigateToString)(void*, LPCWSTR);                 /* 6 */
    void* _pad[20];                                                                /* 7..26 */
    HRESULT (STDMETHODCALLTYPE *AddScriptToExecuteOnDocumentCreated)(void*, LPCWSTR, void*); /* 27 */
    void* _pad28;                                                                  /* 28 */
    HRESULT (STDMETHODCALLTYPE *ExecuteScript)(void*, LPCWSTR, void*);             /* 29 */
    void* _pad30_33[4];                                                            /* 30..33 */
    HRESULT (STDMETHODCALLTYPE *add_WebMessageReceived)(void*, void*, NpEventRegToken*); /* 34 */
} NpWebView2Vtbl;

typedef struct { NpWebView2Vtbl* lpVtbl; } NpWebView2;

typedef struct NpWebView2ControllerVtbl {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *get_IsVisible)(void*, BOOL*);                      /* 3 */
    HRESULT (STDMETHODCALLTYPE *put_IsVisible)(void*, BOOL);                       /* 4 */
    HRESULT (STDMETHODCALLTYPE *get_Bounds)(void*, RECT*);                         /* 5 */
    HRESULT (STDMETHODCALLTYPE *put_Bounds)(void*, RECT);                          /* 6 */
    void* _pad7_23[17];                                                            /* 7..23 */
    HRESULT (STDMETHODCALLTYPE *Close)(void*);                                     /* 24 */
    HRESULT (STDMETHODCALLTYPE *get_CoreWebView2)(void*, NpWebView2**);            /* 25 */
} NpWebView2ControllerVtbl;

typedef struct { NpWebView2ControllerVtbl* lpVtbl; } NpWebView2Controller;

typedef struct NpWebView2EnvVtbl {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *CreateCoreWebView2Controller)(void*, HWND, void*); /* 3 */
} NpWebView2EnvVtbl;

typedef struct { NpWebView2EnvVtbl* lpVtbl; } NpWebView2Env;

/* ---- Binding & Window state ---- */
typedef const char* (*NpWebViewBindFn)(const char*);

typedef struct NpWvBinding {
    char* name;
    NpWebViewBindFn fn;
    struct NpWvBinding* next;
} NpWvBinding;

typedef struct NpWvPending {
    int kind; /* 1=html, 2=url, 3=js */
    char* text;
    struct NpWvPending* next;
} NpWvPending;

typedef struct NpWebViewWindow {
    HWND hwnd;
    NpWebView2Controller* controller;
    NpWebView2* webview;
    int debug;
    int ready;
    int closed;
    NpWvBinding* bindings;
    NpWvPending* pending_head;
    NpWvPending* pending_tail;
} NpWebViewWindow;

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

static void np_wv_queue_pending(NpWebViewWindow* w, int kind, const char* text) {
    NpWvPending* p = (NpWvPending*)calloc(1, sizeof(NpWvPending));
    if (!p) return;
    p->kind = kind;
    p->text = _strdup(text ? text : "");
    if (w->pending_tail) w->pending_tail->next = p;
    else w->pending_head = p;
    w->pending_tail = p;
}

static void np_wv_exec_js_now(NpWebViewWindow* w, const char* js) {
    if (!w || !w->webview || !js) return;
    wchar_t* wjs = np_utf8_to_wide(js);
    if (wjs) {
        w->webview->lpVtbl->ExecuteScript(w->webview, wjs, NULL);
        free(wjs);
    }
}

static void np_wv_inject_bridge(NpWebViewWindow* w) {
    const char* init_js =
        "window.__np_seq = 0; window.__np_cbs = {};"
        "window.__np_resolve = function(id, val){ var cb = window.__np_cbs[id]; if(cb){ delete window.__np_cbs[id]; cb(val); } };"
        "window.__np_call = function(name, arg){"
        "  return new Promise(function(resolve){"
        "    var id = ++window.__np_seq;"
        "    window.__np_cbs[id] = resolve;"
        "    var s = (arg === undefined || arg === null) ? '' : (typeof arg === 'string' ? arg : JSON.stringify(arg));"
        "    window.chrome.webview.postMessage(id + '|' + name + '|' + s);"
        "  });"
        "};";
    wchar_t* winit = np_utf8_to_wide(init_js);
    if (winit) {
        w->webview->lpVtbl->AddScriptToExecuteOnDocumentCreated(w->webview, winit, NULL);
        free(winit);
    }
    for (NpWvBinding* b = w->bindings; b; b = b->next) {
        size_t sz = strlen(b->name) * 2 + 96;
        char* js = (char*)malloc(sz);
        if (js) {
            snprintf(js, sz, "window.%s = function(arg){ return window.__np_call('%s', arg); };", b->name, b->name);
            wchar_t* wjs = np_utf8_to_wide(js);
            if (wjs) {
                w->webview->lpVtbl->AddScriptToExecuteOnDocumentCreated(w->webview, wjs, NULL);
                free(wjs);
            }
            free(js);
        }
    }
}

static void np_wv_flush_pending(NpWebViewWindow* w) {
    NpWvPending* cur = w->pending_head;
    w->pending_head = w->pending_tail = NULL;
    while (cur) {
        NpWvPending* nxt = cur->next;
        wchar_t* wt = np_utf8_to_wide(cur->text);
        if (wt && w->webview) {
            if (cur->kind == 1) w->webview->lpVtbl->NavigateToString(w->webview, wt);
            else if (cur->kind == 2) w->webview->lpVtbl->Navigate(w->webview, wt);
            else if (cur->kind == 3) w->webview->lpVtbl->ExecuteScript(w->webview, wt, NULL);
        }
        if (wt) free(wt);
        free(cur->text);
        free(cur);
        cur = nxt;
    }
}

/* ---- COM Callback: WebMessageReceived ---- */
typedef struct NpMsgHandler {
    void* lpVtbl;
    LONG refs;
    NpWebViewWindow* win;
} NpMsgHandler;

static HRESULT STDMETHODCALLTYPE np_cb_qi(void* self, const GUID* riid, void** ppv) {
    (void)riid;
    *ppv = self;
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
    char* out = (char*)malloc(len * 2 + 3);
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
        else { out[j++] = (char)c; }
    }
    out[j++] = '"';
    out[j] = '\0';
    return out;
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

        const char* result = "";
        for (NpWvBinding* b = h->win->bindings; b; b = b->next) {
            if (strcmp(b->name, name) == 0) {
                char* gc_arg = np_wv_strdup_gc(arg);
                const char* r = b->fn(gc_arg);
                result = r ? r : "";
                break;
            }
        }
        char* esc = np_js_escape_string(result);
        if (esc) {
            size_t jlen = strlen(id_str) + strlen(esc) + 48;
            char* js = (char*)malloc(jlen);
            if (js) {
                snprintf(js, jlen, "window.__np_resolve(%s, %s);", id_str, esc);
                np_wv_exec_js_now(h->win, js);
                free(js);
            }
            free(esc);
        }
    }
    free(msg);
    return S_OK;
}

static struct {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *Invoke)(void*, NpWebView2*, NpWebMsgArgs*);
} g_msg_vtbl = { { np_cb_qi, np_cb_addref, np_cb_release }, np_msg_invoke };

/* ---- COM Callback: ControllerCreated ---- */
static HRESULT STDMETHODCALLTYPE np_ctrl_invoke(void* self, HRESULT res, NpWebView2Controller* ctrl) {
    NpMsgHandler* h = (NpMsgHandler*)self;
    NpWebViewWindow* w = h->win;
    if (FAILED(res) || !ctrl) return S_OK;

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

        NpMsgHandler* mh = (NpMsgHandler*)calloc(1, sizeof(NpMsgHandler));
        mh->lpVtbl = &g_msg_vtbl;
        mh->refs = 1;
        mh->win = w;
        NpEventRegToken tok;
        w->webview->lpVtbl->add_WebMessageReceived(w->webview, mh, &tok);
        mh->lpVtbl = &g_msg_vtbl;

        np_wv_inject_bridge(w);
    }

    RECT rc;
    GetClientRect(w->hwnd, &rc);
    ctrl->lpVtbl->put_Bounds(ctrl, rc);
    ctrl->lpVtbl->put_IsVisible(ctrl, TRUE);

    w->ready = 1;
    np_wv_flush_pending(w);
    return S_OK;
}

static struct {
    NpIUnknownVtbl base;
    HRESULT (STDMETHODCALLTYPE *Invoke)(void*, HRESULT, NpWebView2Controller*);
} g_ctrl_vtbl = { { np_cb_qi, np_cb_addref, np_cb_release }, np_ctrl_invoke };

/* ---- COM Callback: EnvironmentCreated ---- */
static HRESULT STDMETHODCALLTYPE np_env_invoke(void* self, HRESULT res, NpWebView2Env* env) {
    NpMsgHandler* h = (NpMsgHandler*)self;
    if (FAILED(res) || !env) return S_OK;

    NpMsgHandler* ch = (NpMsgHandler*)calloc(1, sizeof(NpMsgHandler));
    ch->lpVtbl = &g_ctrl_vtbl;
    ch->refs = 1;
    ch->win = h->win;
    env->lpVtbl->CreateCoreWebView2Controller(env, h->win->hwnd, ch);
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
        case WM_DESTROY:
            if (w) w->closed = 1;
            PostQuitMessage(0);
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

void* np_webview_new(const char* title, int64_t width, int64_t height, int64_t resizable, int64_t debug) {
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

    NpWebViewWindow* w = (NpWebViewWindow*)calloc(1, sizeof(NpWebViewWindow));
    if (!w) np_throw("MemoryError: out of memory allocating WebView window");
    w->debug = (int)debug;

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
        free(w);
        np_throw("WebViewError: failed to create Win32 window");
    }
    SetWindowLongPtrW(w->hwnd, GWLP_USERDATA, (LONG_PTR)w);

    /* User data folder in %TEMP%\NewPyWebView2 */
    wchar_t temp_dir[MAX_PATH];
    GetTempPathW(MAX_PATH, temp_dir);
    wchar_t data_dir[MAX_PATH];
    _snwprintf_s(data_dir, MAX_PATH, _TRUNCATE, L"%sNewPyWebView2", temp_dir);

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
    if (FAILED(hr)) {
        DestroyWindow(w->hwnd);
        free(w);
        np_throw("WebViewError: failed to initialize Edge WebView2 environment");
    }
    return w;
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
        wchar_t* wh = np_utf8_to_wide(html ? html : "");
        if (wh) {
            w->webview->lpVtbl->NavigateToString(w->webview, wh);
            free(wh);
        }
    } else {
        np_wv_queue_pending(w, 1, html);
    }
}

void np_webview_navigate(void* h, const char* url) {
    if (!h) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    if (w->ready && w->webview) {
        wchar_t* wu = np_utf8_to_wide(url ? url : "");
        if (wu) {
            w->webview->lpVtbl->Navigate(w->webview, wu);
            free(wu);
        }
    } else {
        np_wv_queue_pending(w, 2, url);
    }
}

void np_webview_eval_js(void* h, const char* js) {
    if (!h) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    if (w->ready && w->webview) {
        np_wv_exec_js_now(w, js);
    } else {
        np_wv_queue_pending(w, 3, js);
    }
}

void np_webview_bind(void* h, const char* name, void* fn_ptr) {
    if (!h || !name || !fn_ptr) return;
    NpWebViewWindow* w = (NpWebViewWindow*)h;
    NpWvBinding* b = (NpWvBinding*)calloc(1, sizeof(NpWvBinding));
    b->name = _strdup(name);
    b->fn = (NpWebViewBindFn)fn_ptr;
    b->next = w->bindings;
    w->bindings = b;
    if (w->ready && w->webview) {
        size_t sz = strlen(name) * 2 + 96;
        char* js = (char*)malloc(sz);
        if (js) {
            snprintf(js, sz, "window.%s = function(arg){ return window.__np_call('%s', arg); };", name, name);
            np_wv_exec_js_now(w, js);
            free(js);
        }
    }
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

    if (w->controller) {
        w->controller->lpVtbl->Close(w->controller);
        w->controller->lpVtbl->base.Release(w->controller);
        w->controller = NULL;
    }
    if (w->webview) {
        w->webview->lpVtbl->base.Release(w->webview);
        w->webview = NULL;
    }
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

static char* np_dialog_file_common(const char* title, const char* filter, int is_save) {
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
    return np_dialog_file_common(title, filter, 0);
}

char* np_dialog_save_file(const char* title, const char* filter) {
    return np_dialog_file_common(title, filter, 1);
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
void np_webview_bind(void* h, const char* n, void* f) { (void)h; (void)n; (void)f; }
void np_webview_close(void* h) { (void)h; }
void np_webview_run(void* h) { (void)h; }
void np_dialog_alert(const char* t, const char* m) { (void)t; (void)m; }
int64_t np_dialog_confirm(const char* t, const char* m) { (void)t; (void)m; return 0; }
char* np_dialog_open_file(const char* t, const char* f) { (void)t; (void)f; return np_wv_strdup_gc(""); }
char* np_dialog_save_file(const char* t, const char* f) { (void)t; (void)f; return np_wv_strdup_gc(""); }
#endif
