/* =========================================================================
 * NewPy Runtime: Dynamic CPython Bridge (Milestone 26 — std/py)
 * Dynamically loads python3xx.dll / libpython3.so with zero static link dep.
 * Uses only exported Stable ABI functions (works on Python 3.9 - 3.13+).
 * ========================================================================= */

#define _CRT_SECURE_NO_WARNINGS
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void (*NpGcFinalizer)(void* payload);
extern void* np_alloc(int64_t bytes);
extern void* np_alloc_finalizable(int64_t bytes, NpGcFinalizer finalizer);
extern void np_gc_set_finalizer(void* payload, NpGcFinalizer finalizer);
extern void np_throw(const char* msg);

static char* py_strdup_gc(const char* s) {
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
typedef HMODULE PyLibHandle;
static void* py_sym(PyLibHandle h, const char* name) { return (void*)GetProcAddress(h, name); }
#else
#include <dlfcn.h>
typedef void* PyLibHandle;
static void* py_sym(PyLibHandle h, const char* name) { return dlsym(h, name); }
#endif

typedef void PyObj;
typedef intptr_t PySsize;

typedef void (*PyInitExFn)(int);
typedef int  (*PyIsInitFn)(void);
typedef int  (*PyRunSimpleFn)(const char*);
typedef PyObj* (*PyRunStrFn)(const char*, int, PyObj*, PyObj*);
typedef PyObj* (*PyImportModFn)(const char*);
typedef PyObj* (*PyAddModFn)(const char*);
typedef PyObj* (*PyModDictFn)(PyObj*);
typedef PyObj* (*PyGetAttrFn)(PyObj*, const char*);
typedef int    (*PySetAttrFn)(PyObj*, const char*, PyObj*);
typedef PyObj* (*PyCallObjFn)(PyObj*, PyObj*);
typedef PyObj* (*PyObjStrFn)(PyObj*);
typedef const char* (*PyUniUtf8Fn)(PyObj*);
typedef PyObj* (*PyUniFromStrFn)(const char*);
typedef PyObj* (*PyLongFromLLFn)(long long);
typedef long long (*PyLongAsLLFn)(PyObj*);
typedef PyObj* (*PyFloatFromFn)(double);
typedef double (*PyFloatAsFn)(PyObj*);
typedef PyObj* (*PyBoolFromFn)(long);
typedef int    (*PyIsTrueFn)(PyObj*);
typedef PySsize (*PyLenFn)(PyObj*);
typedef PyObj* (*PyTupleNewFn)(PySsize);
typedef int    (*PyTupleSetFn)(PyObj*, PySsize, PyObj*);
typedef PyObj* (*PySeqGetFn)(PyObj*, PySsize);
typedef PyObj* (*PyObjGetItemFn)(PyObj*, PyObj*);
typedef PyObj* (*PyErrOccFn)(void);
typedef void   (*PyErrFetchFn)(PyObj**, PyObj**, PyObj**);
typedef void   (*PyErrClearFn)(void);
typedef void   (*PyRefFn)(PyObj*);

static struct {
    int loaded;
    PyLibHandle lib;
    PyInitExFn init_ex;
    PyIsInitFn is_init;
    PyRunSimpleFn run_simple;
    PyRunStrFn run_str;
    PyImportModFn import_mod;
    PyAddModFn add_mod;
    PyModDictFn mod_dict;
    PyGetAttrFn get_attr;
    PySetAttrFn set_attr;
    PyCallObjFn call_obj;
    PyObjStrFn obj_str;
    PyUniUtf8Fn uni_utf8;
    PyUniFromStrFn uni_from_str;
    PyLongFromLLFn long_from_ll;
    PyLongAsLLFn long_as_ll;
    PyFloatFromFn float_from;
    PyFloatAsFn float_as;
    PyBoolFromFn bool_from;
    PyIsTrueFn is_true;
    PyLenFn obj_len;
    PyTupleNewFn tuple_new;
    PyTupleSetFn tuple_set;
    PySeqGetFn seq_get;
    PyObjGetItemFn get_item;
    PyErrOccFn err_occ;
    PyErrFetchFn err_fetch;
    PyErrClearFn err_clear;
    PyRefFn inc_ref;
    PyRefFn dec_ref;
    PyObj* none_obj;
} g_py = {0};

static int py_bind_symbols(PyLibHandle h) {
    g_py.init_ex      = (PyInitExFn)py_sym(h, "Py_InitializeEx");
    g_py.is_init      = (PyIsInitFn)py_sym(h, "Py_IsInitialized");
    g_py.run_simple   = (PyRunSimpleFn)py_sym(h, "PyRun_SimpleString");
    g_py.run_str      = (PyRunStrFn)py_sym(h, "PyRun_String");
    g_py.import_mod   = (PyImportModFn)py_sym(h, "PyImport_ImportModule");
    g_py.add_mod      = (PyAddModFn)py_sym(h, "PyImport_AddModule");
    g_py.mod_dict     = (PyModDictFn)py_sym(h, "PyModule_GetDict");
    g_py.get_attr     = (PyGetAttrFn)py_sym(h, "PyObject_GetAttrString");
    g_py.set_attr     = (PySetAttrFn)py_sym(h, "PyObject_SetAttrString");
    g_py.call_obj     = (PyCallObjFn)py_sym(h, "PyObject_CallObject");
    g_py.obj_str      = (PyObjStrFn)py_sym(h, "PyObject_Str");
    g_py.uni_utf8     = (PyUniUtf8Fn)py_sym(h, "PyUnicode_AsUTF8");
    g_py.uni_from_str = (PyUniFromStrFn)py_sym(h, "PyUnicode_FromString");
    g_py.long_from_ll = (PyLongFromLLFn)py_sym(h, "PyLong_FromLongLong");
    g_py.long_as_ll   = (PyLongAsLLFn)py_sym(h, "PyLong_AsLongLong");
    g_py.float_from   = (PyFloatFromFn)py_sym(h, "PyFloat_FromDouble");
    g_py.float_as     = (PyFloatAsFn)py_sym(h, "PyFloat_AsDouble");
    g_py.bool_from    = (PyBoolFromFn)py_sym(h, "PyBool_FromLong");
    g_py.is_true      = (PyIsTrueFn)py_sym(h, "PyObject_IsTrue");
    g_py.obj_len      = (PyLenFn)py_sym(h, "PyObject_Length");
    g_py.tuple_new    = (PyTupleNewFn)py_sym(h, "PyTuple_New");
    g_py.tuple_set    = (PyTupleSetFn)py_sym(h, "PyTuple_SetItem");
    g_py.seq_get      = (PySeqGetFn)py_sym(h, "PySequence_GetItem");
    g_py.get_item     = (PyObjGetItemFn)py_sym(h, "PyObject_GetItem");
    g_py.err_occ      = (PyErrOccFn)py_sym(h, "PyErr_Occurred");
    g_py.err_fetch    = (PyErrFetchFn)py_sym(h, "PyErr_Fetch");
    g_py.err_clear    = (PyErrClearFn)py_sym(h, "PyErr_Clear");
    g_py.inc_ref      = (PyRefFn)py_sym(h, "Py_IncRef");
    g_py.dec_ref      = (PyRefFn)py_sym(h, "Py_DecRef");
    g_py.none_obj     = (PyObj*)py_sym(h, "_Py_NoneStruct");

    return (g_py.init_ex && g_py.import_mod && g_py.get_attr && g_py.call_obj &&
            g_py.obj_str && g_py.uni_utf8 && g_py.uni_from_str && g_py.tuple_new &&
            g_py.tuple_set && g_py.inc_ref && g_py.dec_ref);
}

static int py_try_load(const char* custom_path) {
    if (g_py.loaded) return 1;
    PyLibHandle h = NULL;
#ifdef _WIN32
    if (custom_path && custom_path[0]) {
        h = LoadLibraryA(custom_path);
    } else {
        const char* names[] = { "python313.dll", "python312.dll", "python311.dll", "python310.dll", "python39.dll", NULL };
        for (int i = 0; names[i] && !h; ++i) {
            h = LoadLibraryA(names[i]);
        }
        if (!h) {
            /* Check directory of python.exe in PATH */
            char py_exe[MAX_PATH];
            if (SearchPathA(NULL, "python.exe", NULL, MAX_PATH, py_exe, NULL) > 0) {
                char* slash = strrchr(py_exe, '\\');
                if (slash) {
                    *slash = '\0';
                    for (int i = 0; names[i] && !h; ++i) {
                        char cand[MAX_PATH];
                        snprintf(cand, sizeof(cand), "%s\\%s", py_exe, names[i]);
                        h = LoadLibraryA(cand);
                    }
                }
            }
        }
        if (!h) {
            const char* dirs[] = { "C:\\Python313", "C:\\Python312", "C:\\Python311", "C:\\Python310", NULL };
            for (int d = 0; dirs[d] && !h; ++d) {
                for (int i = 0; names[i] && !h; ++i) {
                    char cand[MAX_PATH];
                    snprintf(cand, sizeof(cand), "%s\\%s", dirs[d], names[i]);
                    h = LoadLibraryA(cand);
                }
            }
        }
    }
#else
    if (custom_path && custom_path[0]) {
        h = dlopen(custom_path, RTLD_LAZY | RTLD_GLOBAL);
    } else {
        const char* names[] = { "libpython3.13.so", "libpython3.12.so", "libpython3.11.so", "libpython3.10.so", "libpython3.so", NULL };
        for (int i = 0; names[i] && !h; ++i) h = dlopen(names[i], RTLD_LAZY | RTLD_GLOBAL);
    }
#endif
    if (!h) return 0;
    if (!py_bind_symbols(h)) return 0;
    g_py.lib = h;
    if (!g_py.is_init || !g_py.is_init()) {
        g_py.init_ex(0);
    }
    g_py.loaded = 1;
    return 1;
}

static void py_check_error(const char* ctx) {
    if (!g_py.err_occ || !g_py.err_occ()) return;
    PyObj *ptype = NULL, *pval = NULL, *ptb = NULL;
    char msg[1024];
    snprintf(msg, sizeof(msg), "PyError: Python exception in %s", ctx);
    if (g_py.err_fetch) {
        g_py.err_fetch(&ptype, &pval, &ptb);
        if (pval) {
            PyObj* s = g_py.obj_str(pval);
            if (s) {
                const char* u8 = g_py.uni_utf8(s);
                if (u8) snprintf(msg, sizeof(msg), "PyError (%s): %s", ctx, u8);
                g_py.dec_ref(s);
            }
        }
        if (ptype) g_py.dec_ref(ptype);
        if (pval) g_py.dec_ref(pval);
        if (ptb) g_py.dec_ref(ptb);
    } else if (g_py.err_clear) {
        g_py.err_clear();
    }
    np_throw(msg);
}

static void py_ensure_loaded(void) {
    if (!g_py.loaded && !py_try_load(NULL)) {
        np_throw("PyError: CPython runtime (python3xx.dll) not found on this system");
    }
}

typedef struct NpPyHandle {
    PyObj* obj;
} NpPyHandle;

static void np_py_handle_finalize(void* ptr) {
    NpPyHandle* h = (NpPyHandle*)ptr;
    if (!h) return;
    if (h->obj && g_py.loaded && g_py.dec_ref) {
        PyObj* o = h->obj;
        h->obj = NULL;
        g_py.dec_ref(o);
    }
}

static void* py_wrap(PyObj* obj) {
    if (!obj) return NULL;
    NpPyHandle* h = (NpPyHandle*)np_alloc_finalizable((int64_t)sizeof(NpPyHandle), np_py_handle_finalize);
    h->obj = obj;
    return h;
}

static PyObj* py_unwrap(void* ptr) {
    if (!ptr) return NULL;
    NpPyHandle* h = (NpPyHandle*)ptr;
    return h->obj;
}

/* ---- Exported Runtime API ---- */
int64_t np_py_is_available(void) {
    return py_try_load(NULL) ? 1 : 0;
}

int64_t np_py_init(const char* dll_path) {
    if (!py_try_load(dll_path)) {
        np_throw("PyError: failed to load CPython library");
    }
    return 1;
}

void np_py_exec(const char* code) {
    py_ensure_loaded();
    if (!code) return;
    if (g_py.run_simple(code) != 0) {
        np_throw("PyError: Python exec() failed");
    }
}

void* np_py_eval(const char* expr) {
    py_ensure_loaded();
    if (!g_py.add_mod || !g_py.mod_dict || !g_py.run_str) {
        np_throw("PyError: PyRun_String unavailable");
    }
    PyObj* main_mod = g_py.add_mod("__main__");
    PyObj* globals = g_py.mod_dict(main_mod);
    PyObj* res = g_py.run_str(expr ? expr : "None", 258 /* Py_eval_input */, globals, globals);
    if (!res) py_check_error("eval");
    return py_wrap(res);
}

void* np_py_import(const char* mod_name) {
    py_ensure_loaded();
    PyObj* m = g_py.import_mod(mod_name ? mod_name : "");
    if (!m) py_check_error(mod_name ? mod_name : "import");
    return py_wrap(m);
}

void* np_py_attr(void* obj_h, const char* name) {
    py_ensure_loaded();
    PyObj* obj = py_unwrap(obj_h);
    if (!obj) np_throw("PyError: null Python object");
    PyObj* a = g_py.get_attr(obj, name ? name : "");
    if (!a) py_check_error(name ? name : "getattr");
    return py_wrap(a);
}

void* np_py_tuple_new(int64_t n) {
    py_ensure_loaded();
    return py_wrap(g_py.tuple_new((PySsize)n));
}

void np_py_tuple_set(void* tup_h, int64_t idx, void* item_h) {
    py_ensure_loaded();
    PyObj* tup = py_unwrap(tup_h);
    PyObj* item = py_unwrap(item_h);
    if (!tup || !item) return;
    g_py.inc_ref(item); /* PyTuple_SetItem steals a reference */
    g_py.tuple_set(tup, (PySsize)idx, item);
}

void* np_py_call(void* callable_h, void* args_tuple_h) {
    py_ensure_loaded();
    PyObj* callable = py_unwrap(callable_h);
    PyObj* args_tuple = py_unwrap(args_tuple_h);
    if (!callable) np_throw("PyError: null callable");
    PyObj* r = g_py.call_obj(callable, args_tuple);
    if (!r) py_check_error("call");
    return py_wrap(r);
}

void* np_py_from_str(const char* s) {
    py_ensure_loaded();
    return py_wrap(g_py.uni_from_str(s ? s : ""));
}

void* np_py_from_int(int64_t v) {
    py_ensure_loaded();
    return py_wrap(g_py.long_from_ll((long long)v));
}

void* np_py_from_float(double v) {
    py_ensure_loaded();
    return py_wrap(g_py.float_from(v));
}

void* np_py_from_bool(int64_t v) {
    py_ensure_loaded();
    return py_wrap(g_py.bool_from(v ? 1L : 0L));
}

void* np_py_none(void) {
    py_ensure_loaded();
    if (g_py.none_obj) {
        g_py.inc_ref(g_py.none_obj);
        return py_wrap(g_py.none_obj);
    }
    return np_py_eval("None");
}

char* np_py_to_str(void* obj_h) {
    py_ensure_loaded();
    PyObj* obj = py_unwrap(obj_h);
    if (!obj) return py_strdup_gc("None");
    PyObj* s = g_py.obj_str(obj);
    if (!s) { py_check_error("str"); return py_strdup_gc(""); }
    const char* u8 = g_py.uni_utf8(s);
    char* out = py_strdup_gc(u8 ? u8 : "");
    g_py.dec_ref(s);
    return out;
}

int64_t np_py_to_int(void* obj_h) {
    py_ensure_loaded();
    PyObj* obj = py_unwrap(obj_h);
    if (!obj) return 0;
    long long v = g_py.long_as_ll(obj);
    py_check_error("to_int");
    return (int64_t)v;
}

double np_py_to_float(void* obj_h) {
    py_ensure_loaded();
    PyObj* obj = py_unwrap(obj_h);
    if (!obj) return 0.0;
    double v = g_py.float_as(obj);
    py_check_error("to_float");
    return v;
}

int64_t np_py_to_bool(void* obj_h) {
    py_ensure_loaded();
    PyObj* obj = py_unwrap(obj_h);
    if (!obj) return 0;
    return g_py.is_true(obj) ? 1 : 0;
}

int64_t np_py_is_none(void* obj_h) {
    py_ensure_loaded();
    PyObj* obj = py_unwrap(obj_h);
    if (!obj) return 1;
    return (g_py.none_obj && obj == g_py.none_obj) ? 1 : 0;
}

int64_t np_py_len(void* obj_h) {
    py_ensure_loaded();
    PyObj* obj = py_unwrap(obj_h);
    if (!obj) return 0;
    PySsize n = g_py.obj_len(obj);
    py_check_error("len");
    return (int64_t)n;
}

void* np_py_seq_get(void* obj_h, int64_t idx) {
    py_ensure_loaded();
    PyObj* obj = py_unwrap(obj_h);
    if (!obj) np_throw("PyError: null sequence");
    PyObj* it = g_py.seq_get(obj, (PySsize)idx);
    if (!it) py_check_error("seq_get");
    return py_wrap(it);
}

void* np_py_get_item_str(void* obj_h, const char* key) {
    py_ensure_loaded();
    PyObj* obj = py_unwrap(obj_h);
    if (!obj) np_throw("PyError: null object");
    PyObj* k = g_py.uni_from_str(key ? key : "");
    PyObj* v = g_py.get_item(obj, k);
    g_py.dec_ref(k);
    if (!v) py_check_error("get_item");
    return py_wrap(v);
}

void np_py_decref(void* obj_h) {
    if (!obj_h) return;
    NpPyHandle* h = (NpPyHandle*)obj_h;
    np_gc_set_finalizer(h, NULL);
    if (h->obj && g_py.loaded && g_py.dec_ref) {
        PyObj* o = h->obj;
        h->obj = NULL;
        g_py.dec_ref(o);
    }
}
