#include "newpy_rt_internal.h"

#define NP_COM_NULL  0
#define NP_COM_BOOL  1
#define NP_COM_INT   2
#define NP_COM_FLOAT 3
#define NP_COM_STR   4
#define NP_COM_OBJ   5

typedef struct NpComArg {
    int32_t kind;
    int64_t i_val;
    double f_val;
    char* s_val;
    void* obj_val;
} NpComArg;

typedef struct NpComArgs {
    NpComArg* items;
    int64_t len;
    int64_t cap;
} NpComArgs;

#ifdef _WIN32
#include <objbase.h>
#include <oleauto.h>

static const GUID NP_IID_IDispatch = {
    0x00020400, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 }
};
static const GUID NP_IID_IEnumVARIANT = {
    0x00020404, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 }
};
static const GUID NP_GUID_NULL = {
    0x00000000, 0x0000, 0x0000, { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }
};

typedef struct NpComObj {
    IDispatch* disp;
} NpComObj;

typedef struct NpComValBox {
    int32_t kind;
    int64_t i_val;
    double f_val;
    char* s_val;
    NpComObj* obj_val;
} NpComValBox;

typedef struct NpComValList {
    NpComValBox* items;
    int64_t len;
    int64_t cap;
} NpComValList;

static void com_ensure_init(void) {
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        np_throwf("ComError: CoInitializeEx failed (0x%08lX)", (unsigned long)hr);
    }
}

static wchar_t* com_utf8_to_wide(const char* s) {
    if (!s) s = "";
    int needed = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (needed <= 0) needed = 1;
    wchar_t* w = (wchar_t*)malloc((size_t)needed * sizeof(wchar_t));
    if (!w) np_throw("MemoryError: UTF-16 conversion failed");
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, needed);
    return w;
}

static char* com_wide_to_utf8(const wchar_t* w) {
    if (!w) return np_strdup_gc("");
    int needed = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (needed <= 0) return np_strdup_gc("");
    char* buf = (char*)malloc((size_t)needed);
    if (!buf) np_throw("MemoryError: UTF-8 conversion failed");
    WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, needed, NULL, NULL);
    char* out = np_strdup_gc(buf);
    free(buf);
    return out;
}

static void com_obj_finalize(void* payload) {
    NpComObj* o = (NpComObj*)payload;
    if (o && o->disp) {
        IDispatch* d = o->disp;
        o->disp = NULL;
        d->lpVtbl->Release(d);
    }
}

static NpComObj* com_wrap_disp(IDispatch* disp, int add_ref) {
    if (!disp) return NULL;
    if (add_ref) disp->lpVtbl->AddRef(disp);
    NpComObj* o = (NpComObj*)np_alloc_finalizable((int64_t)sizeof(NpComObj), com_obj_finalize);
    o->disp = disp;
    return o;
}

static IDispatch* com_req_disp(void* h) {
    if (!h) np_throw("ComError: COM object is null");
    NpComObj* o = (NpComObj*)h;
    if (!o->disp) np_throw("ComError: COM object is already closed");
    return o->disp;
}

static DISPID com_get_dispid(IDispatch* disp, const char* member) {
    wchar_t* wname = com_utf8_to_wide(member);
    LPOLESTR names[1] = { wname };
    DISPID dispid = DISPID_UNKNOWN;
    HRESULT hr = disp->lpVtbl->GetIDsOfNames(disp, &NP_GUID_NULL, names, 1, LOCALE_USER_DEFAULT, &dispid);
    free(wname);
    if (FAILED(hr)) {
        np_throwf("ComError: member '%s' not found (0x%08lX)", member ? member : "", (unsigned long)hr);
    }
    return dispid;
}

static void com_fill_variant(const NpComArg* arg, VARIANT* out) {
    VariantInit(out);
    if (!arg || arg->kind == NP_COM_NULL) {
        out->vt = VT_EMPTY;
    } else if (arg->kind == NP_COM_BOOL) {
        out->vt = VT_BOOL;
        out->boolVal = arg->i_val ? VARIANT_TRUE : VARIANT_FALSE;
    } else if (arg->kind == NP_COM_INT) {
        if (arg->i_val >= INT32_MIN && arg->i_val <= INT32_MAX) {
            out->vt = VT_I4;
            out->lVal = (LONG)arg->i_val;
        } else {
            out->vt = VT_I8;
            out->llVal = arg->i_val;
        }
    } else if (arg->kind == NP_COM_FLOAT) {
        out->vt = VT_R8;
        out->dblVal = arg->f_val;
    } else if (arg->kind == NP_COM_STR) {
        wchar_t* ws = com_utf8_to_wide(arg->s_val ? arg->s_val : "");
        out->vt = VT_BSTR;
        out->bstrVal = SysAllocString(ws);
        free(ws);
    } else if (arg->kind == NP_COM_OBJ) {
        if (!arg->obj_val) {
            out->vt = VT_DISPATCH;
            out->pdispVal = NULL;
        } else {
            IDispatch* d = com_req_disp(arg->obj_val);
            d->lpVtbl->AddRef(d);
            out->vt = VT_DISPATCH;
            out->pdispVal = d;
        }
    }
}

static void com_variant_to_box(VARIANT* v, NpComValBox* out) {
    memset(out, 0, sizeof(*out));
    out->kind = NP_COM_NULL;
    if (!v) return;
    VARTYPE vt = v->vt;
    if (vt == VT_EMPTY || vt == VT_NULL) {
        out->kind = NP_COM_NULL;
    } else if (vt == VT_BOOL) {
        out->kind = NP_COM_BOOL;
        out->i_val = (v->boolVal != VARIANT_FALSE) ? 1 : 0;
    } else if (vt == VT_I1) {
        out->kind = NP_COM_INT;
        out->i_val = (int64_t)v->cVal;
    } else if (vt == VT_UI1) {
        out->kind = NP_COM_INT;
        out->i_val = (int64_t)v->bVal;
    } else if (vt == VT_I2) {
        out->kind = NP_COM_INT;
        out->i_val = (int64_t)v->iVal;
    } else if (vt == VT_UI2) {
        out->kind = NP_COM_INT;
        out->i_val = (int64_t)v->uiVal;
    } else if (vt == VT_I4) {
        out->kind = NP_COM_INT;
        out->i_val = (int64_t)v->lVal;
    } else if (vt == VT_UI4) {
        out->kind = NP_COM_INT;
        out->i_val = (int64_t)v->ulVal;
    } else if (vt == VT_INT) {
        out->kind = NP_COM_INT;
        out->i_val = (int64_t)v->intVal;
    } else if (vt == VT_UINT) {
        out->kind = NP_COM_INT;
        out->i_val = (int64_t)v->uintVal;
    } else if (vt == VT_I8) {
        out->kind = NP_COM_INT;
        out->i_val = (int64_t)v->llVal;
    } else if (vt == VT_UI8) {
        out->kind = NP_COM_INT;
        out->i_val = (int64_t)v->ullVal;
    } else if (vt == VT_R4) {
        out->kind = NP_COM_FLOAT;
        out->f_val = (double)v->fltVal;
    } else if (vt == VT_R8) {
        out->kind = NP_COM_FLOAT;
        out->f_val = v->dblVal;
    } else if (vt == VT_DATE) {
        out->kind = NP_COM_FLOAT;
        out->f_val = (double)v->date;
    } else if (vt == VT_BSTR) {
        out->kind = NP_COM_STR;
        out->s_val = com_wide_to_utf8(v->bstrVal);
    } else if (vt == VT_DISPATCH) {
        if (!v->pdispVal) {
            out->kind = NP_COM_NULL;
        } else {
            out->kind = NP_COM_OBJ;
            out->obj_val = com_wrap_disp(v->pdispVal, 1);
        }
    } else if (vt == VT_UNKNOWN && v->punkVal) {
        IDispatch* d = NULL;
        if (SUCCEEDED(v->punkVal->lpVtbl->QueryInterface(v->punkVal, &NP_IID_IDispatch, (void**)&d)) && d) {
            out->kind = NP_COM_OBJ;
            out->obj_val = com_wrap_disp(d, 0);
        }
    } else {
        VARIANT tmp;
        VariantInit(&tmp);
        if (SUCCEEDED(VariantChangeType(&tmp, v, 0, VT_BSTR)) && tmp.vt == VT_BSTR) {
            out->kind = NP_COM_STR;
            out->s_val = com_wide_to_utf8(tmp.bstrVal);
        }
        VariantClear(&tmp);
    }
}

static void com_throw_invoke_error(const char* member, HRESULT hr, const EXCEPINFO* ex) {
    if (hr == DISP_E_EXCEPTION && ex) {
        if (ex->bstrDescription) {
            char* desc = com_wide_to_utf8(ex->bstrDescription);
            if (ex->bstrSource) SysFreeString(ex->bstrSource);
            if (ex->bstrDescription) SysFreeString(ex->bstrDescription);
            if (ex->bstrHelpFile) SysFreeString(ex->bstrHelpFile);
            np_throwf("ComError: '%s' failed: %s", member ? member : "", desc);
        }
        if (ex->bstrSource) SysFreeString(ex->bstrSource);
        if (ex->bstrHelpFile) SysFreeString(ex->bstrHelpFile);
    }
    np_throwf("ComError: Invoke('%s') failed (0x%08lX)", member ? member : "", (unsigned long)hr);
}

int64_t np_com_is_available(void) {
    return 1;
}

void* np_com_create(const char* progid) {
    com_ensure_init();
    wchar_t* wprog = com_utf8_to_wide(progid);
    CLSID clsid;
    HRESULT hr = CLSIDFromProgID(wprog, &clsid);
    free(wprog);
    if (FAILED(hr)) {
        np_throwf("ComError: unknown ProgID '%s' (0x%08lX)", progid ? progid : "", (unsigned long)hr);
    }
    IDispatch* disp = NULL;
    hr = CoCreateInstance(&clsid, NULL, CLSCTX_LOCAL_SERVER | CLSCTX_INPROC_SERVER, &NP_IID_IDispatch, (void**)&disp);
    if (FAILED(hr) || !disp) {
        np_throwf("ComError: CoCreateInstance('%s') failed (0x%08lX)", progid ? progid : "", (unsigned long)hr);
    }
    return com_wrap_disp(disp, 0);
}

void* np_com_get_active(const char* progid) {
    com_ensure_init();
    wchar_t* wprog = com_utf8_to_wide(progid);
    CLSID clsid;
    HRESULT hr = CLSIDFromProgID(wprog, &clsid);
    free(wprog);
    if (FAILED(hr)) {
        np_throwf("ComError: unknown ProgID '%s' (0x%08lX)", progid ? progid : "", (unsigned long)hr);
    }
    IUnknown* unk = NULL;
    hr = GetActiveObject(&clsid, NULL, &unk);
    if (FAILED(hr) || !unk) {
        np_throwf("ComError: no active instance for '%s' (0x%08lX)", progid ? progid : "", (unsigned long)hr);
    }
    IDispatch* disp = NULL;
    hr = unk->lpVtbl->QueryInterface(unk, &NP_IID_IDispatch, (void**)&disp);
    unk->lpVtbl->Release(unk);
    if (FAILED(hr) || !disp) {
        np_throwf("ComError: active '%s' does not expose IDispatch (0x%08lX)", progid ? progid : "", (unsigned long)hr);
    }
    return com_wrap_disp(disp, 0);
}

void* np_com_get_object(const char* moniker) {
    com_ensure_init();
    wchar_t* wmon = com_utf8_to_wide(moniker);
    IDispatch* disp = NULL;
    HRESULT hr = CoGetObject(wmon, NULL, &NP_IID_IDispatch, (void**)&disp);
    free(wmon);
    if (FAILED(hr) || !disp) {
        np_throwf("ComError: CoGetObject('%s') failed (0x%08lX)", moniker ? moniker : "", (unsigned long)hr);
    }
    return com_wrap_disp(disp, 0);
}

void np_com_close(void* h) {
    if (!h) return;
    NpComObj* o = (NpComObj*)h;
    if (o->disp) {
        IDispatch* d = o->disp;
        o->disp = NULL;
        d->lpVtbl->Release(d);
    }
}

int64_t np_com_is_open(void* h) {
    if (!h) return 0;
    return (((NpComObj*)h)->disp != NULL) ? 1 : 0;
}

void* np_com_args_new(void) {
    NpComArgs* a = (NpComArgs*)np_alloc((int64_t)sizeof(NpComArgs));
    a->items = NULL;
    a->len = 0;
    a->cap = 0;
    return a;
}

static void com_args_push_raw(void* ah, int32_t kind, int64_t iv, double fv, const char* sv, void* ov) {
    NpComArgs* a = (NpComArgs*)ah;
    if (a->len >= a->cap) {
        int64_t nc = (a->cap == 0) ? 8 : a->cap * 2;
        a->items = (NpComArg*)realloc(a->items, (size_t)nc * sizeof(NpComArg));
        a->cap = nc;
    }
    NpComArg* dst = &a->items[a->len++];
    dst->kind = kind;
    dst->i_val = iv;
    dst->f_val = fv;
    dst->s_val = sv ? np_strdup_gc(sv) : NULL;
    dst->obj_val = ov;
}

void np_com_args_push_null(void* ah) { com_args_push_raw(ah, NP_COM_NULL, 0, 0.0, NULL, NULL); }
void np_com_args_push_bool(void* ah, int64_t v) { com_args_push_raw(ah, NP_COM_BOOL, v ? 1 : 0, 0.0, NULL, NULL); }
void np_com_args_push_int(void* ah, int64_t v) { com_args_push_raw(ah, NP_COM_INT, v, 0.0, NULL, NULL); }
void np_com_args_push_float(void* ah, double v) { com_args_push_raw(ah, NP_COM_FLOAT, 0, v, NULL, NULL); }
void np_com_args_push_str(void* ah, const char* s) { com_args_push_raw(ah, NP_COM_STR, 0, 0.0, s ? s : "", NULL); }
void np_com_args_push_obj(void* ah, void* o) { com_args_push_raw(ah, NP_COM_OBJ, 0, 0.0, NULL, o); }

void* np_com_invoke(void* h, const char* member, void* ah, int64_t flags) {
    IDispatch* disp = com_req_disp(h);
    DISPID dispid = com_get_dispid(disp, member);
    NpComArgs* args = (NpComArgs*)ah;
    int64_t argc = args ? args->len : 0;

    VARIANT* vargs = NULL;
    if (argc > 0) {
        vargs = (VARIANT*)malloc((size_t)argc * sizeof(VARIANT));
        if (!vargs) np_throw("MemoryError: VARIANT array allocation failed");
        for (int64_t i = 0; i < argc; ++i) {
            /* IDispatch::Invoke expects arguments in reverse order */
            com_fill_variant(&args->items[i], &vargs[argc - 1 - i]);
        }
    }

    DISPPARAMS dp;
    memset(&dp, 0, sizeof(dp));
    dp.rgvarg = vargs;
    dp.cArgs = (UINT)argc;

    DISPID propput_id = DISPID_PROPERTYPUT;
    if (flags == DISPATCH_PROPERTYPUT) {
        dp.rgdispidNamedArgs = &propput_id;
        dp.cNamedArgs = 1;
    }

    VARIANT res;
    VariantInit(&res);
    EXCEPINFO ex;
    memset(&ex, 0, sizeof(ex));
    UINT arg_err = 0;

    HRESULT hr = disp->lpVtbl->Invoke(
        disp, dispid, &NP_GUID_NULL, LOCALE_USER_DEFAULT,
        (WORD)flags, &dp, (flags == DISPATCH_PROPERTYPUT) ? NULL : &res, &ex, &arg_err
    );

    if (vargs) {
        for (int64_t i = 0; i < argc; ++i) VariantClear(&vargs[i]);
        free(vargs);
    }
    if (FAILED(hr)) {
        VariantClear(&res);
        com_throw_invoke_error(member, hr, &ex);
    }

    NpComValBox* box = (NpComValBox*)np_alloc((int64_t)sizeof(NpComValBox));
    com_variant_to_box(&res, box);
    VariantClear(&res);
    return box;
}

static char* com_variant_to_plain_str(VARIANT* v) {
    NpComValBox box;
    com_variant_to_box(v, &box);
    if (box.kind == NP_COM_STR) return box.s_val ? box.s_val : np_strdup_gc("");
    if (box.kind == NP_COM_INT) {
        char buf[64];
        snprintf(buf, sizeof(buf), "%lld", (long long)box.i_val);
        return np_strdup_gc(buf);
    }
    if (box.kind == NP_COM_FLOAT) {
        char buf[64];
        snprintf(buf, sizeof(buf), "%.15g", box.f_val);
        return np_strdup_gc(buf);
    }
    if (box.kind == NP_COM_BOOL) return np_strdup_gc(box.i_val ? "True" : "False");
    return np_strdup_gc("");
}

/* Bulk read 2D or 1D VARIANT SAFEARRAY (e.g. Excel Range.Value) as TSV lines */
char* np_com_get_grid_tsv(void* h, const char* member, void* ah) {
    IDispatch* disp = com_req_disp(h);
    DISPID dispid = com_get_dispid(disp, member);
    NpComArgs* args = (NpComArgs*)ah;
    int64_t argc = args ? args->len : 0;

    VARIANT* vargs = NULL;
    if (argc > 0) {
        vargs = (VARIANT*)malloc((size_t)argc * sizeof(VARIANT));
        for (int64_t i = 0; i < argc; ++i) {
            com_fill_variant(&args->items[i], &vargs[argc - 1 - i]);
        }
    }

    DISPPARAMS dp;
    memset(&dp, 0, sizeof(dp));
    dp.rgvarg = vargs;
    dp.cArgs = (UINT)argc;

    VARIANT res;
    VariantInit(&res);
    EXCEPINFO ex;
    memset(&ex, 0, sizeof(ex));
    UINT arg_err = 0;
    HRESULT hr = disp->lpVtbl->Invoke(
        disp, dispid, &NP_GUID_NULL, LOCALE_USER_DEFAULT,
        DISPATCH_METHOD | DISPATCH_PROPERTYGET, &dp, &res, &ex, &arg_err
    );
    if (vargs) {
        for (int64_t i = 0; i < argc; ++i) VariantClear(&vargs[i]);
        free(vargs);
    }
    if (FAILED(hr)) {
        VariantClear(&res);
        com_throw_invoke_error(member, hr, &ex);
    }

    if (!(res.vt & VT_ARRAY) || !res.parray) {
        char* single = com_variant_to_plain_str(&res);
        VariantClear(&res);
        return single;
    }

    SAFEARRAY* psa = res.parray;
    UINT dims = SafeArrayGetDim(psa);
    size_t cap = 512, len = 0;
    char* out = (char*)malloc(cap);
    out[0] = '\0';

    if (dims == 2) {
        LONG r_lo = 0, r_hi = -1, c_lo = 0, c_hi = -1;
        SafeArrayGetLBound(psa, 1, &r_lo);
        SafeArrayGetUBound(psa, 1, &r_hi);
        SafeArrayGetLBound(psa, 2, &c_lo);
        SafeArrayGetUBound(psa, 2, &c_hi);
        for (LONG r = r_lo; r <= r_hi; ++r) {
            if (r > r_lo) {
                if (len + 2 > cap) { cap *= 2; out = (char*)realloc(out, cap); }
                out[len++] = '\n';
                out[len] = '\0';
            }
            for (LONG c = c_lo; c <= c_hi; ++c) {
                if (c > c_lo) {
                    if (len + 2 > cap) { cap *= 2; out = (char*)realloc(out, cap); }
                    out[len++] = '\t';
                    out[len] = '\0';
                }
                LONG idx[2] = { r, c };
                VARIANT elem;
                VariantInit(&elem);
                if (SUCCEEDED(SafeArrayGetElement(psa, idx, &elem))) {
                    char* cell = com_variant_to_plain_str(&elem);
                    size_t clen = strlen(cell);
                    while (len + clen + 2 > cap) { cap *= 2; out = (char*)realloc(out, cap); }
                    memcpy(out + len, cell, clen + 1);
                    len += clen;
                }
                VariantClear(&elem);
            }
        }
    } else if (dims == 1) {
        LONG lo = 0, hi = -1;
        SafeArrayGetLBound(psa, 1, &lo);
        SafeArrayGetUBound(psa, 1, &hi);
        for (LONG i = lo; i <= hi; ++i) {
            if (i > lo) {
                if (len + 2 > cap) { cap *= 2; out = (char*)realloc(out, cap); }
                out[len++] = '\t';
                out[len] = '\0';
            }
            VARIANT elem;
            VariantInit(&elem);
            if (SUCCEEDED(SafeArrayGetElement(psa, &i, &elem))) {
                char* cell = com_variant_to_plain_str(&elem);
                size_t clen = strlen(cell);
                while (len + clen + 2 > cap) { cap *= 2; out = (char*)realloc(out, cap); }
                memcpy(out + len, cell, clen + 1);
                len += clen;
            }
            VariantClear(&elem);
        }
    }

    VariantClear(&res);
    char* gc_res = np_strdup_gc(out);
    free(out);
    return gc_res;
}

/* Bulk write 2D VARIANT SAFEARRAY (e.g. Excel Range.Value) from flat args */
void np_com_set_grid(void* h, const char* member, int64_t rows, int64_t cols, void* ah) {
    if (rows < 0 || cols < 0) np_throw("ValueError: grid dimensions must be non-negative");
    IDispatch* disp = com_req_disp(h);
    DISPID dispid = com_get_dispid(disp, member);
    NpComArgs* args = (NpComArgs*)ah;
    int64_t argc = args ? args->len : 0;

    SAFEARRAYBOUND bounds[2];
    bounds[0].cElements = (ULONG)rows;
    bounds[0].lLbound = 1;
    bounds[1].cElements = (ULONG)cols;
    bounds[1].lLbound = 1;
    SAFEARRAY* psa = SafeArrayCreate(VT_VARIANT, 2, bounds);
    if (!psa) np_throw("MemoryError: SafeArrayCreate failed");

    for (int64_t r = 0; r < rows; ++r) {
        for (int64_t c = 0; c < cols; ++c) {
            int64_t flat = r * cols + c;
            VARIANT elem;
            if (flat < argc) com_fill_variant(&args->items[flat], &elem);
            else { VariantInit(&elem); elem.vt = VT_EMPTY; }
            LONG idx[2] = { (LONG)(r + 1), (LONG)(c + 1) };
            SafeArrayPutElement(psa, idx, &elem);
            VariantClear(&elem);
        }
    }

    VARIANT val;
    VariantInit(&val);
    val.vt = VT_ARRAY | VT_VARIANT;
    val.parray = psa;

    DISPID propput_id = DISPID_PROPERTYPUT;
    DISPPARAMS dp;
    memset(&dp, 0, sizeof(dp));
    dp.rgvarg = &val;
    dp.cArgs = 1;
    dp.rgdispidNamedArgs = &propput_id;
    dp.cNamedArgs = 1;

    EXCEPINFO ex;
    memset(&ex, 0, sizeof(ex));
    UINT arg_err = 0;
    HRESULT hr = disp->lpVtbl->Invoke(
        disp, dispid, &NP_GUID_NULL, LOCALE_USER_DEFAULT,
        DISPATCH_PROPERTYPUT, &dp, NULL, &ex, &arg_err
    );
    VariantClear(&val);
    if (FAILED(hr)) {
        com_throw_invoke_error(member, hr, &ex);
    }
}

void* np_com_enum_items(void* h) {
    IDispatch* disp = com_req_disp(h);
    DISPPARAMS dp;
    memset(&dp, 0, sizeof(dp));
    VARIANT res;
    VariantInit(&res);
    HRESULT hr = disp->lpVtbl->Invoke(
        disp, DISPID_NEWENUM, &NP_GUID_NULL, LOCALE_USER_DEFAULT,
        DISPATCH_METHOD | DISPATCH_PROPERTYGET, &dp, &res, NULL, NULL
    );
    if (FAILED(hr)) {
        VariantClear(&res);
        np_throwf("ComError: object is not enumerable (0x%08lX)", (unsigned long)hr);
    }

    IUnknown* unk = NULL;
    if (res.vt == VT_UNKNOWN) unk = res.punkVal;
    else if (res.vt == VT_DISPATCH) unk = (IUnknown*)res.pdispVal;

    IEnumVARIANT* ev = NULL;
    if (unk) {
        unk->lpVtbl->QueryInterface(unk, &NP_IID_IEnumVARIANT, (void**)&ev);
    }
    VariantClear(&res);
    if (!ev) {
        np_throw("ComError: _NewEnum did not return IEnumVARIANT");
    }

    NpComValList* list = (NpComValList*)np_alloc((int64_t)sizeof(NpComValList));
    list->items = NULL;
    list->len = 0;
    list->cap = 0;

    VARIANT item;
    ULONG fetched = 0;
    while (1) {
        VariantInit(&item);
        fetched = 0;
        HRESULT nhr = ev->lpVtbl->Next(ev, 1, &item, &fetched);
        if (nhr != S_OK || fetched == 0) {
            VariantClear(&item);
            break;
        }
        if (list->len >= list->cap) {
            int64_t nc = (list->cap == 0) ? 16 : list->cap * 2;
            list->items = (NpComValBox*)realloc(list->items, (size_t)nc * sizeof(NpComValBox));
            list->cap = nc;
        }
        com_variant_to_box(&item, &list->items[list->len++]);
        VariantClear(&item);
    }
    ev->lpVtbl->Release(ev);
    return list;
}

int64_t np_com_list_len(void* lh) { return lh ? ((NpComValList*)lh)->len : 0; }
void* np_com_list_at(void* lh, int64_t idx) {
    NpComValList* l = (NpComValList*)lh;
    if (!l || idx < 0 || idx >= l->len) np_throw("IndexError: COM enum index out of range");
    return &l->items[idx];
}

int64_t np_com_val_kind(void* vh) { return vh ? ((NpComValBox*)vh)->kind : NP_COM_NULL; }
int64_t np_com_val_int(void* vh) { return vh ? ((NpComValBox*)vh)->i_val : 0; }
double np_com_val_float(void* vh) { return vh ? ((NpComValBox*)vh)->f_val : 0.0; }
char* np_com_val_str(void* vh) {
    if (!vh) return np_strdup_gc("");
    NpComValBox* b = (NpComValBox*)vh;
    return b->s_val ? b->s_val : np_strdup_gc("");
}
void* np_com_val_obj(void* vh) { return vh ? ((NpComValBox*)vh)->obj_val : NULL; }

#else
/* POSIX stubs so cross-platform checks and builds stay green */
int64_t np_com_is_available(void) { return 0; }
void* np_com_create(const char* progid) { (void)progid; np_throw("ComError: std/com is only available on Windows"); }
void* np_com_get_active(const char* progid) { (void)progid; np_throw("ComError: std/com is only available on Windows"); }
void* np_com_get_object(const char* moniker) { (void)moniker; np_throw("ComError: std/com is only available on Windows"); }
void np_com_close(void* h) { (void)h; }
int64_t np_com_is_open(void* h) { (void)h; return 0; }
void* np_com_args_new(void) { return NULL; }
void np_com_args_push_null(void* ah) { (void)ah; }
void np_com_args_push_bool(void* ah, int64_t v) { (void)ah; (void)v; }
void np_com_args_push_int(void* ah, int64_t v) { (void)ah; (void)v; }
void np_com_args_push_float(void* ah, double v) { (void)ah; (void)v; }
void np_com_args_push_str(void* ah, const char* s) { (void)ah; (void)s; }
void np_com_args_push_obj(void* ah, void* o) { (void)ah; (void)o; }
void* np_com_invoke(void* h, const char* member, void* ah, int64_t flags) {
    (void)h; (void)member; (void)ah; (void)flags;
    np_throw("ComError: std/com is only available on Windows");
}
char* np_com_get_grid_tsv(void* h, const char* member, void* ah) {
    (void)h; (void)member; (void)ah;
    np_throw("ComError: std/com is only available on Windows");
}
void np_com_set_grid(void* h, const char* member, int64_t rows, int64_t cols, void* ah) {
    (void)h; (void)member; (void)rows; (void)cols; (void)ah;
    np_throw("ComError: std/com is only available on Windows");
}
void* np_com_enum_items(void* h) { (void)h; np_throw("ComError: std/com is only available on Windows"); }
int64_t np_com_list_len(void* lh) { (void)lh; return 0; }
void* np_com_list_at(void* lh, int64_t idx) { (void)lh; (void)idx; return NULL; }
int64_t np_com_val_kind(void* vh) { (void)vh; return NP_COM_NULL; }
int64_t np_com_val_int(void* vh) { (void)vh; return 0; }
double np_com_val_float(void* vh) { (void)vh; return 0.0; }
char* np_com_val_str(void* vh) { (void)vh; return np_strdup_gc(""); }
void* np_com_val_obj(void* vh) { (void)vh; return NULL; }
#endif
