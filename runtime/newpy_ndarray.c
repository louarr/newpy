#include "newpy_rt_internal.h"

#define NP_ND_F64 0
#define NP_ND_F32 1
#define NP_ND_U8  2
#define NP_ND_MAX_DIMS 8

typedef struct NpNdBuf {
    void* data;
    int64_t nbytes;
} NpNdBuf;

typedef struct NpNdArray {
    NpNdBuf* buf;
    int32_t dtype;
    int32_t ndim;
    int64_t size;
    int64_t offset;
    int64_t shape[NP_ND_MAX_DIMS];
    int64_t strides[NP_ND_MAX_DIMS];
} NpNdArray;

/* Optional dynamic OpenBLAS / Accelerate acceleration */
typedef void (*np_cblas_dgemm_fn)(int, int, int, int, int, int, double, const double*, int, const double*, int, double, double*, int);
typedef void (*np_cblas_sgemm_fn)(int, int, int, int, int, int, float, const float*, int, const float*, int, float, float*, int);
typedef double (*np_cblas_ddot_fn)(int, const double*, int, const double*, int);

static int g_nd_blas_probed = 0;
static int g_nd_blas_ok = 0;
static np_cblas_dgemm_fn g_cblas_dgemm = NULL;
static np_cblas_sgemm_fn g_cblas_sgemm = NULL;
static np_cblas_ddot_fn g_cblas_ddot = NULL;

static void nd_probe_blas(void) {
    if (g_nd_blas_probed) return;
    g_nd_blas_probed = 1;
#ifdef _WIN32
    const char* cands[] = { "libopenblas.dll", "openblas.dll", NULL };
#elif defined(__APPLE__)
    const char* cands[] = { "/System/Library/Frameworks/Accelerate.framework/Accelerate", "libopenblas.dylib", NULL };
#else
    const char* cands[] = { "libopenblas.so.0", "libopenblas.so", NULL };
#endif
    for (int i = 0; cands[i] != NULL; ++i) {
        void* lib = np_ffi_dlopen(cands[i]);
        if (!lib) continue;
        np_cblas_dgemm_fn dg = (np_cblas_dgemm_fn)np_ffi_dlsym(lib, "cblas_dgemm");
        if (dg) {
            g_cblas_dgemm = dg;
            g_cblas_sgemm = (np_cblas_sgemm_fn)np_ffi_dlsym(lib, "cblas_sgemm");
            g_cblas_ddot = (np_cblas_ddot_fn)np_ffi_dlsym(lib, "cblas_ddot");
            g_nd_blas_ok = 1;
            return;
        }
    }
}

int64_t np_nd_has_blas(void) {
    nd_probe_blas();
    return g_nd_blas_ok ? 1 : 0;
}

static int64_t nd_elem_size(int32_t dtype) {
    if (dtype == NP_ND_F32) return 4;
    if (dtype == NP_ND_U8) return 1;
    return 8;
}

static void nd_buf_finalize(void* payload) {
    NpNdBuf* b = (NpNdBuf*)payload;
    if (b && b->data) {
        free(b->data);
        b->data = NULL;
        b->nbytes = 0;
    }
}

static NpNdArray* nd_alloc_array(const int64_t* shape, int32_t ndim, int32_t dtype) {
    if (ndim < 1 || ndim > NP_ND_MAX_DIMS) {
        np_throwf("ValueError: ndarray ndim must be 1..%d, got %d", NP_ND_MAX_DIMS, (int)ndim);
    }
    if (dtype != NP_ND_F64 && dtype != NP_ND_F32 && dtype != NP_ND_U8) {
        np_throwf("ValueError: unsupported ndarray dtype %d", (int)dtype);
    }
    int64_t total = 1;
    for (int32_t i = 0; i < ndim; ++i) {
        if (shape[i] < 0) {
            np_throwf("ValueError: negative dimension %lld in ndarray shape", (long long)shape[i]);
        }
        total *= shape[i];
    }
    int64_t esz = nd_elem_size(dtype);
    int64_t nbytes = total * esz;
    NpNdBuf* buf = (NpNdBuf*)np_alloc_finalizable((int64_t)sizeof(NpNdBuf), nd_buf_finalize);
    buf->nbytes = nbytes;
    buf->data = (nbytes > 0) ? calloc((size_t)total, (size_t)esz) : NULL;
    if (nbytes > 0 && !buf->data) {
        np_throw("MemoryError: failed to allocate ndarray buffer");
    }

    NpNdArray* arr = (NpNdArray*)np_alloc((int64_t)sizeof(NpNdArray));
    arr->buf = buf;
    arr->dtype = dtype;
    arr->ndim = ndim;
    arr->size = total;
    arr->offset = 0;
    int64_t stride = 1;
    for (int32_t i = ndim - 1; i >= 0; --i) {
        arr->shape[i] = shape[i];
        arr->strides[i] = stride;
        stride *= (shape[i] > 0 ? shape[i] : 1);
    }
    return arr;
}

static int32_t nd_parse_shape(const char* csv, int64_t* out_shape) {
    if (!csv || csv[0] == '\0') {
        np_throw("ValueError: empty ndarray shape");
    }
    int32_t ndim = 0;
    const char* p = csv;
    while (*p != '\0') {
        while (*p == ' ' || *p == ',') ++p;
        if (*p == '\0') break;
        if (ndim >= NP_ND_MAX_DIMS) {
            np_throwf("ValueError: ndarray shape exceeds max %d dimensions", NP_ND_MAX_DIMS);
        }
        char* endp = NULL;
        long long v = strtoll(p, &endp, 10);
        if (endp == p) {
            np_throwf("ValueError: invalid ndarray shape '%s'", csv);
        }
        out_shape[ndim++] = (int64_t)v;
        p = endp;
    }
    if (ndim == 0) {
        np_throw("ValueError: empty ndarray shape");
    }
    return ndim;
}

static int nd_is_contig_impl(const NpNdArray* a) {
    if (!a) return 0;
    int64_t expected = 1;
    for (int32_t i = a->ndim - 1; i >= 0; --i) {
        if (a->shape[i] > 1 && a->strides[i] != expected) return 0;
        expected *= (a->shape[i] > 0 ? a->shape[i] : 1);
    }
    return 1;
}

static int64_t nd_flat_to_elem_offset(const NpNdArray* a, int64_t flat) {
    if (nd_is_contig_impl(a)) {
        return a->offset + flat;
    }
    int64_t rem = flat;
    int64_t off = a->offset;
    for (int32_t i = a->ndim - 1; i >= 0; --i) {
        int64_t d = a->shape[i];
        int64_t c = (d > 0) ? (rem % d) : 0;
        rem = (d > 0) ? (rem / d) : 0;
        off += c * a->strides[i];
    }
    return off;
}

static double nd_read_elem(const NpNdArray* a, int64_t elem_off) {
    if (a->dtype == NP_ND_F64) return ((const double*)a->buf->data)[elem_off];
    if (a->dtype == NP_ND_F32) return (double)((const float*)a->buf->data)[elem_off];
    return (double)((const uint8_t*)a->buf->data)[elem_off];
}

static void nd_write_elem(NpNdArray* a, int64_t elem_off, double val) {
    if (a->dtype == NP_ND_F64) {
        ((double*)a->buf->data)[elem_off] = val;
    } else if (a->dtype == NP_ND_F32) {
        ((float*)a->buf->data)[elem_off] = (float)val;
    } else {
        if (val < 0.0) val = 0.0;
        if (val > 255.0) val = 255.0;
        ((uint8_t*)a->buf->data)[elem_off] = (uint8_t)(val + 0.5);
    }
}

static NpNdArray* nd_req(void* h) {
    if (!h) np_throw("ValueError: null ndarray handle");
    return (NpNdArray*)h;
}

void* np_nd_new(const char* shape_csv, int64_t dtype, double fill_val) {
    int64_t shape[NP_ND_MAX_DIMS];
    int32_t ndim = nd_parse_shape(shape_csv, shape);
    NpNdArray* a = nd_alloc_array(shape, ndim, (int32_t)dtype);
    if (fill_val != 0.0 && a->size > 0) {
        for (int64_t i = 0; i < a->size; ++i) {
            nd_write_elem(a, i, fill_val);
        }
    }
    return a;
}

void* np_nd_arange(double start, double stop, double step) {
    if (step == 0.0) np_throw("ValueError: arange step cannot be 0");
    int64_t n = 0;
    if ((step > 0.0 && start < stop) || (step < 0.0 && start > stop)) {
        n = (int64_t)ceil((stop - start) / step);
        if (n < 0) n = 0;
    }
    int64_t shape[1] = { n };
    NpNdArray* a = nd_alloc_array(shape, 1, NP_ND_F64);
    double* d = (double*)a->buf->data;
    for (int64_t i = 0; i < n; ++i) {
        d[i] = start + (double)i * step;
    }
    return a;
}

void* np_nd_linspace(double start, double stop, int64_t n) {
    if (n < 0) np_throw("ValueError: linspace count must be non-negative");
    int64_t shape[1] = { n };
    NpNdArray* a = nd_alloc_array(shape, 1, NP_ND_F64);
    double* d = (double*)a->buf->data;
    if (n == 1) {
        d[0] = start;
    } else if (n > 1) {
        double step = (stop - start) / (double)(n - 1);
        for (int64_t i = 0; i < n; ++i) {
            d[i] = (i == n - 1) ? stop : (start + (double)i * step);
        }
    }
    return a;
}

void* np_nd_eye(int64_t n, int64_t dtype) {
    if (n < 0) np_throw("ValueError: eye size must be non-negative");
    int64_t shape[2] = { n, n };
    NpNdArray* a = nd_alloc_array(shape, 2, (int32_t)dtype);
    for (int64_t i = 0; i < n; ++i) {
        nd_write_elem(a, i * n + i, 1.0);
    }
    return a;
}

void* np_nd_from_bytes(const void* data, int64_t nbytes, const char* shape_csv, int64_t dtype) {
    int64_t shape[NP_ND_MAX_DIMS];
    int32_t ndim = nd_parse_shape(shape_csv, shape);
    NpNdArray* a = nd_alloc_array(shape, ndim, (int32_t)dtype);
    int64_t need = a->size * nd_elem_size(a->dtype);
    if (nbytes < need) {
        np_throwf("ValueError: from_bytes needs %lld bytes, got %lld", (long long)need, (long long)nbytes);
    }
    if (need > 0 && data) {
        memcpy(a->buf->data, data, (size_t)need);
    }
    return a;
}

static uint64_t g_nd_rng_state = 88172645463325252ULL;
void np_nd_seed(int64_t s) {
    uint64_t u = (uint64_t)s;
    g_nd_rng_state = (u == 0ULL) ? 88172645463325252ULL : u;
}
static double nd_rand_unit(void) {
    uint64_t x = g_nd_rng_state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    g_nd_rng_state = x;
    return (double)((x * 2685821657736338717ULL) >> 11) * (1.0 / 9007199254740992.0);
}

void* np_nd_rand(const char* shape_csv, int64_t is_gauss) {
    int64_t shape[NP_ND_MAX_DIMS];
    int32_t ndim = nd_parse_shape(shape_csv, shape);
    NpNdArray* a = nd_alloc_array(shape, ndim, NP_ND_F64);
    double* d = (double*)a->buf->data;
    for (int64_t i = 0; i < a->size; ++i) {
        if (!is_gauss) {
            d[i] = nd_rand_unit();
        } else {
            double u1 = nd_rand_unit();
            if (u1 < 1e-12) u1 = 1e-12;
            double u2 = nd_rand_unit();
            d[i] = sqrt(-2.0 * log(u1)) * cos(6.28318530717958647692 * u2);
        }
    }
    return a;
}

int64_t np_nd_ndim(void* h) { return nd_req(h)->ndim; }
int64_t np_nd_size(void* h) { return nd_req(h)->size; }
int64_t np_nd_dtype(void* h) { return nd_req(h)->dtype; }
int64_t np_nd_is_contiguous(void* h) { return nd_is_contig_impl(nd_req(h)) ? 1 : 0; }

int64_t np_nd_shape_dim(void* h, int64_t axis) {
    NpNdArray* a = nd_req(h);
    if (axis < 0) axis += a->ndim;
    if (axis < 0 || axis >= a->ndim) {
        np_throwf("IndexError: axis %lld out of range for %dD ndarray", (long long)axis, (int)a->ndim);
    }
    return a->shape[axis];
}

int64_t np_nd_nbytes(void* h) {
    NpNdArray* a = nd_req(h);
    return a->size * nd_elem_size(a->dtype);
}

void* np_nd_data_ptr(void* h) {
    NpNdArray* a = nd_req(h);
    if (!a->buf || !a->buf->data) return NULL;
    return (uint8_t*)a->buf->data + a->offset * nd_elem_size(a->dtype);
}

double np_nd_get_flat(void* h, int64_t idx) {
    NpNdArray* a = nd_req(h);
    if (idx < 0) idx += a->size;
    if (idx < 0 || idx >= a->size) {
        np_throwf("IndexError: ndarray index %lld out of range for size %lld", (long long)idx, (long long)a->size);
    }
    return nd_read_elem(a, nd_flat_to_elem_offset(a, idx));
}

void np_nd_set_flat(void* h, int64_t idx, double val) {
    NpNdArray* a = nd_req(h);
    if (idx < 0) idx += a->size;
    if (idx < 0 || idx >= a->size) {
        np_throwf("IndexError: ndarray index %lld out of range for size %lld", (long long)idx, (long long)a->size);
    }
    nd_write_elem(a, nd_flat_to_elem_offset(a, idx), val);
}

double np_nd_get_2d(void* h, int64_t r, int64_t c) {
    NpNdArray* a = nd_req(h);
    if (a->ndim != 2) np_throwf("ValueError: at(r, c) requires 2D ndarray, got %dD", (int)a->ndim);
    if (r < 0) r += a->shape[0];
    if (c < 0) c += a->shape[1];
    if (r < 0 || r >= a->shape[0] || c < 0 || c >= a->shape[1]) {
        np_throwf("IndexError: (%lld, %lld) out of bounds for shape (%lld, %lld)",
                  (long long)r, (long long)c, (long long)a->shape[0], (long long)a->shape[1]);
    }
    return nd_read_elem(a, a->offset + r * a->strides[0] + c * a->strides[1]);
}

void np_nd_set_2d(void* h, int64_t r, int64_t c, double val) {
    NpNdArray* a = nd_req(h);
    if (a->ndim != 2) np_throwf("ValueError: set_at(r, c, v) requires 2D ndarray, got %dD", (int)a->ndim);
    if (r < 0) r += a->shape[0];
    if (c < 0) c += a->shape[1];
    if (r < 0 || r >= a->shape[0] || c < 0 || c >= a->shape[1]) {
        np_throwf("IndexError: (%lld, %lld) out of bounds for shape (%lld, %lld)",
                  (long long)r, (long long)c, (long long)a->shape[0], (long long)a->shape[1]);
    }
    nd_write_elem(a, a->offset + r * a->strides[0] + c * a->strides[1], val);
}

void* np_nd_astype(void* h, int64_t new_dtype) {
    NpNdArray* a = nd_req(h);
    NpNdArray* out = nd_alloc_array(a->shape, a->ndim, (int32_t)new_dtype);
    if (a->dtype == out->dtype && nd_is_contig_impl(a) && a->size > 0) {
        memcpy(out->buf->data, np_nd_data_ptr(a), (size_t)(a->size * nd_elem_size(a->dtype)));
        return out;
    }
    for (int64_t i = 0; i < a->size; ++i) {
        nd_write_elem(out, i, nd_read_elem(a, nd_flat_to_elem_offset(a, i)));
    }
    return out;
}

void* np_nd_copy(void* h) {
    NpNdArray* a = nd_req(h);
    return np_nd_astype(a, a->dtype);
}

void* np_nd_contiguous(void* h) {
    NpNdArray* a = nd_req(h);
    if (nd_is_contig_impl(a) && a->offset == 0) return a;
    return np_nd_copy(a);
}

void* np_nd_reshape(void* h, const char* shape_csv) {
    NpNdArray* a = nd_req(h);
    int64_t raw[NP_ND_MAX_DIMS];
    int32_t ndim = nd_parse_shape(shape_csv, raw);
    int32_t neg_idx = -1;
    int64_t known = 1;
    for (int32_t i = 0; i < ndim; ++i) {
        if (raw[i] == -1) {
            if (neg_idx >= 0) np_throw("ValueError: reshape allows at most one -1 dimension");
            neg_idx = i;
        } else if (raw[i] < 0) {
            np_throw("ValueError: negative dimension in reshape");
        } else {
            known *= raw[i];
        }
    }
    if (neg_idx >= 0) {
        if (known == 0 || a->size % known != 0) {
            np_throw("ValueError: cannot infer reshape dimension");
        }
        raw[neg_idx] = a->size / known;
        known = a->size;
    }
    if (known != a->size) {
        np_throwf("ValueError: cannot reshape size %lld to requested shape", (long long)a->size);
    }
    NpNdArray* base = nd_is_contig_impl(a) ? a : (NpNdArray*)np_nd_copy(a);
    NpNdArray* view = (NpNdArray*)np_alloc((int64_t)sizeof(NpNdArray));
    view->buf = base->buf;
    view->dtype = base->dtype;
    view->ndim = ndim;
    view->size = base->size;
    view->offset = base->offset;
    int64_t stride = 1;
    for (int32_t i = ndim - 1; i >= 0; --i) {
        view->shape[i] = raw[i];
        view->strides[i] = stride;
        stride *= (raw[i] > 0 ? raw[i] : 1);
    }
    return view;
}

void* np_nd_transpose(void* h) {
    NpNdArray* a = nd_req(h);
    NpNdArray* view = (NpNdArray*)np_alloc((int64_t)sizeof(NpNdArray));
    view->buf = a->buf;
    view->dtype = a->dtype;
    view->ndim = a->ndim;
    view->size = a->size;
    view->offset = a->offset;
    for (int32_t i = 0; i < a->ndim; ++i) {
        view->shape[i] = a->shape[a->ndim - 1 - i];
        view->strides[i] = a->strides[a->ndim - 1 - i];
    }
    return view;
}

void* np_nd_row(void* h, int64_t idx) {
    NpNdArray* a = nd_req(h);
    if (a->ndim < 2) np_throw("ValueError: row() requires at least a 2D ndarray");
    if (idx < 0) idx += a->shape[0];
    if (idx < 0 || idx >= a->shape[0]) {
        np_throwf("IndexError: row %lld out of bounds for axis 0 size %lld", (long long)idx, (long long)a->shape[0]);
    }
    NpNdArray* view = (NpNdArray*)np_alloc((int64_t)sizeof(NpNdArray));
    view->buf = a->buf;
    view->dtype = a->dtype;
    view->ndim = a->ndim - 1;
    view->offset = a->offset + idx * a->strides[0];
    int64_t total = 1;
    for (int32_t i = 0; i < view->ndim; ++i) {
        view->shape[i] = a->shape[i + 1];
        view->strides[i] = a->strides[i + 1];
        total *= view->shape[i];
    }
    view->size = total;
    return view;
}

void* np_nd_slice(void* h, int64_t start, int64_t stop) {
    NpNdArray* a = nd_req(h);
    int64_t d0 = a->shape[0];
    if (start < 0) start += d0;
    if (stop < 0) stop += d0;
    if (start < 0) start = 0;
    if (stop > d0) stop = d0;
    if (stop < start) stop = start;
    NpNdArray* view = (NpNdArray*)np_alloc((int64_t)sizeof(NpNdArray));
    view->buf = a->buf;
    view->dtype = a->dtype;
    view->ndim = a->ndim;
    view->offset = a->offset + start * a->strides[0];
    view->shape[0] = stop - start;
    view->strides[0] = a->strides[0];
    int64_t total = view->shape[0];
    for (int32_t i = 1; i < a->ndim; ++i) {
        view->shape[i] = a->shape[i];
        view->strides[i] = a->strides[i];
        total *= view->shape[i];
    }
    view->size = total;
    return view;
}

void np_nd_to_bytes(void* h, void* dst, int64_t nbytes) {
    NpNdArray* a = (NpNdArray*)np_nd_contiguous(h);
    int64_t need = a->size * nd_elem_size(a->dtype);
    if (nbytes < need) np_throw("ValueError: destination bytes buffer too small");
    if (need > 0 && dst) {
        memcpy(dst, np_nd_data_ptr(a), (size_t)need);
    }
}

/* NumPy-style broadcasting elementwise binary ops: 0=add, 1=sub, 2=mul, 3=div */
void* np_nd_binop(void* ha, void* hb, int64_t op) {
    NpNdArray* a = nd_req(ha);
    NpNdArray* b = nd_req(hb);
    int32_t out_ndim = (a->ndim > b->ndim) ? a->ndim : b->ndim;
    int64_t out_shape[NP_ND_MAX_DIMS];
    int64_t sa[NP_ND_MAX_DIMS], sb[NP_ND_MAX_DIMS];

    for (int32_t i = 0; i < out_ndim; ++i) {
        int32_t ia = a->ndim - 1 - i;
        int32_t ib = b->ndim - 1 - i;
        int32_t io = out_ndim - 1 - i;
        int64_t da = (ia >= 0) ? a->shape[ia] : 1;
        int64_t db = (ib >= 0) ? b->shape[ib] : 1;
        if (da != db && da != 1 && db != 1) {
            np_throwf("ValueError: operands could not be broadcast together (dim %lld vs %lld)",
                      (long long)da, (long long)db);
        }
        out_shape[io] = (da > db) ? da : db;
        sa[io] = (ia >= 0 && da > 1) ? a->strides[ia] : 0;
        sb[io] = (ib >= 0 && db > 1) ? b->strides[ib] : 0;
    }

    int32_t out_dtype = (a->dtype == NP_ND_F64 || b->dtype == NP_ND_F64) ? NP_ND_F64
                      : (a->dtype == NP_ND_F32 || b->dtype == NP_ND_F32) ? NP_ND_F32
                      : (op == 3 ? NP_ND_F64 : NP_ND_U8);
    NpNdArray* out = nd_alloc_array(out_shape, out_ndim, out_dtype);

    /* Fast path for identical contiguous f64 arrays */
    if (a->dtype == NP_ND_F64 && b->dtype == NP_ND_F64 &&
        a->size == out->size && b->size == out->size &&
        nd_is_contig_impl(a) && nd_is_contig_impl(b)) {
        const double* pa = (const double*)np_nd_data_ptr(a);
        const double* pb = (const double*)np_nd_data_ptr(b);
        double* po = (double*)out->buf->data;
        int64_t n = out->size;
        if (op == 0) { for (int64_t i = 0; i < n; ++i) po[i] = pa[i] + pb[i]; }
        else if (op == 1) { for (int64_t i = 0; i < n; ++i) po[i] = pa[i] - pb[i]; }
        else if (op == 2) { for (int64_t i = 0; i < n; ++i) po[i] = pa[i] * pb[i]; }
        else { for (int64_t i = 0; i < n; ++i) po[i] = pa[i] / pb[i]; }
        return out;
    }

    for (int64_t flat = 0; flat < out->size; ++flat) {
        int64_t rem = flat;
        int64_t oa = a->offset;
        int64_t ob = b->offset;
        for (int32_t d = out_ndim - 1; d >= 0; --d) {
            int64_t dim = out_shape[d];
            int64_t c = (dim > 0) ? (rem % dim) : 0;
            rem = (dim > 0) ? (rem / dim) : 0;
            oa += c * sa[d];
            ob += c * sb[d];
        }
        double va = nd_read_elem(a, oa);
        double vb = nd_read_elem(b, ob);
        double vr = (op == 0) ? (va + vb) : (op == 1) ? (va - vb) : (op == 2) ? (va * vb) : (va / vb);
        nd_write_elem(out, flat, vr);
    }
    return out;
}

/* Reverse scalar ops: 0=s+v, 1=s-v, 2=s*v, 3=s/v */
void* np_nd_rscalar_op(void* ha, double s, int64_t op) {
    NpNdArray* a = nd_req(ha);
    int32_t out_dtype = (a->dtype == NP_ND_U8 && op == 3) ? NP_ND_F64 : a->dtype;
    NpNdArray* out = nd_alloc_array(a->shape, a->ndim, out_dtype);
    for (int64_t i = 0; i < a->size; ++i) {
        double v = nd_read_elem(a, nd_flat_to_elem_offset(a, i));
        double r = (op == 0) ? (s + v) : (op == 1) ? (s - v) : (op == 2) ? (s * v) : (s / v);
        nd_write_elem(out, i, r);
    }
    return out;
}

/* Scalar ops: 0=add, 1=sub, 2=mul, 3=div, 4=pow */
void* np_nd_scalar_op(void* ha, double s, int64_t op) {
    NpNdArray* a = nd_req(ha);
    int32_t out_dtype = (a->dtype == NP_ND_U8 && (op == 3 || op == 4)) ? NP_ND_F64 : a->dtype;
    NpNdArray* out = nd_alloc_array(a->shape, a->ndim, out_dtype);
    for (int64_t i = 0; i < a->size; ++i) {
        double v = nd_read_elem(a, nd_flat_to_elem_offset(a, i));
        double r = (op == 0) ? (v + s) : (op == 1) ? (v - s) : (op == 2) ? (v * s)
                 : (op == 3) ? (v / s) : pow(v, s);
        nd_write_elem(out, i, r);
    }
    return out;
}

/* Unary ops: 0=neg, 1=abs, 2=sqrt, 3=exp, 4=log, 5=sin, 6=cos */
void* np_nd_unary(void* ha, int64_t op) {
    NpNdArray* a = nd_req(ha);
    int32_t out_dtype = (op >= 2 || a->dtype == NP_ND_U8) ? NP_ND_F64 : a->dtype;
    NpNdArray* out = nd_alloc_array(a->shape, a->ndim, out_dtype);
    for (int64_t i = 0; i < a->size; ++i) {
        double v = nd_read_elem(a, nd_flat_to_elem_offset(a, i));
        double r = v;
        if (op == 0) r = -v;
        else if (op == 1) r = fabs(v);
        else if (op == 2) r = sqrt(v);
        else if (op == 3) r = exp(v);
        else if (op == 4) r = log(v);
        else if (op == 5) r = sin(v);
        else if (op == 6) r = cos(v);
        nd_write_elem(out, i, r);
    }
    return out;
}

void* np_nd_clip(void* ha, double lo, double hi) {
    NpNdArray* a = nd_req(ha);
    NpNdArray* out = nd_alloc_array(a->shape, a->ndim, a->dtype);
    for (int64_t i = 0; i < a->size; ++i) {
        double v = nd_read_elem(a, nd_flat_to_elem_offset(a, i));
        if (v < lo) v = lo;
        if (v > hi) v = hi;
        nd_write_elem(out, i, v);
    }
    return out;
}

int64_t np_nd_allclose(void* ha, void* hb, double rtol, double atol) {
    NpNdArray* a = nd_req(ha);
    NpNdArray* b = nd_req(hb);
    if (a->ndim != b->ndim || a->size != b->size) return 0;
    for (int32_t i = 0; i < a->ndim; ++i) {
        if (a->shape[i] != b->shape[i]) return 0;
    }
    for (int64_t i = 0; i < a->size; ++i) {
        double va = nd_read_elem(a, nd_flat_to_elem_offset(a, i));
        double vb = nd_read_elem(b, nd_flat_to_elem_offset(b, i));
        if (fabs(va - vb) > atol + rtol * fabs(vb)) return 0;
    }
    return 1;
}

int64_t np_nd_eq(void* ha, void* hb) {
    NpNdArray* a = nd_req(ha);
    NpNdArray* b = nd_req(hb);
    if (a->ndim != b->ndim || a->size != b->size) return 0;
    for (int32_t i = 0; i < a->ndim; ++i) {
        if (a->shape[i] != b->shape[i]) return 0;
    }
    for (int64_t i = 0; i < a->size; ++i) {
        double va = nd_read_elem(a, nd_flat_to_elem_offset(a, i));
        double vb = nd_read_elem(b, nd_flat_to_elem_offset(b, i));
        if (va != vb) return 0;
    }
    return 1;
}

/* Reductions: 0=sum, 1=mean, 2=std, 3=min, 4=max, 5=norm */
double np_nd_reduce(void* ha, int64_t op) {
    NpNdArray* a = nd_req(ha);
    if (a->size == 0) {
        if (op == 0 || op == 5) return 0.0;
        np_throw("ValueError: reduction on empty ndarray");
    }
    double sum = 0.0;
    double mn = nd_read_elem(a, nd_flat_to_elem_offset(a, 0));
    double mx = mn;
    double sq = 0.0;
    for (int64_t i = 0; i < a->size; ++i) {
        double v = nd_read_elem(a, nd_flat_to_elem_offset(a, i));
        sum += v;
        if (v < mn) mn = v;
        if (v > mx) mx = v;
        sq += v * v;
    }
    if (op == 0) return sum;
    if (op == 1) return sum / (double)a->size;
    if (op == 3) return mn;
    if (op == 4) return mx;
    if (op == 5) return sqrt(sq);
    /* op == 2: population std (NumPy default) */
    double mean = sum / (double)a->size;
    double var = 0.0;
    for (int64_t i = 0; i < a->size; ++i) {
        double d = nd_read_elem(a, nd_flat_to_elem_offset(a, i)) - mean;
        var += d * d;
    }
    return sqrt(var / (double)a->size);
}

int64_t np_nd_argreduce(void* ha, int64_t is_max) {
    NpNdArray* a = nd_req(ha);
    if (a->size == 0) np_throw("ValueError: argmin/argmax on empty ndarray");
    int64_t best_i = 0;
    double best_v = nd_read_elem(a, nd_flat_to_elem_offset(a, 0));
    for (int64_t i = 1; i < a->size; ++i) {
        double v = nd_read_elem(a, nd_flat_to_elem_offset(a, i));
        if ((is_max && v > best_v) || (!is_max && v < best_v)) {
            best_v = v;
            best_i = i;
        }
    }
    return best_i;
}

/* Axis reduction: 0=sum, 1=mean */
void* np_nd_reduce_axis(void* ha, int64_t axis, int64_t op) {
    NpNdArray* a = nd_req(ha);
    if (axis < 0) axis += a->ndim;
    if (axis < 0 || axis >= a->ndim) {
        np_throwf("IndexError: axis %lld out of range for %dD ndarray", (long long)axis, (int)a->ndim);
    }
    if (a->ndim == 1) {
        int64_t shape[1] = { 1 };
        NpNdArray* out = nd_alloc_array(shape, 1, NP_ND_F64);
        ((double*)out->buf->data)[0] = np_nd_reduce(a, op);
        return out;
    }
    int64_t out_shape[NP_ND_MAX_DIMS];
    int32_t out_ndim = 0;
    for (int32_t i = 0; i < a->ndim; ++i) {
        if (i != axis) out_shape[out_ndim++] = a->shape[i];
    }
    NpNdArray* out = nd_alloc_array(out_shape, out_ndim, NP_ND_F64);
    int64_t axis_len = a->shape[axis];
    double* po = (double*)out->buf->data;
    for (int64_t flat = 0; flat < out->size; ++flat) {
        int64_t rem = flat;
        int64_t base_off = a->offset;
        int32_t od = out_ndim - 1;
        for (int32_t d = a->ndim - 1; d >= 0; --d) {
            if (d == axis) continue;
            int64_t dim = out_shape[od--];
            int64_t c = (dim > 0) ? (rem % dim) : 0;
            rem = (dim > 0) ? (rem / dim) : 0;
            base_off += c * a->strides[d];
        }
        double acc = 0.0;
        for (int64_t k = 0; k < axis_len; ++k) {
            acc += nd_read_elem(a, base_off + k * a->strides[axis]);
        }
        po[flat] = (op == 1 && axis_len > 0) ? (acc / (double)axis_len) : acc;
    }
    return out;
}

double np_nd_dot(void* ha, void* hb) {
    NpNdArray* a = nd_req(ha);
    NpNdArray* b = nd_req(hb);
    if (a->ndim != 1 || b->ndim != 1 || a->size != b->size) {
        np_throw("ValueError: dot() requires two 1D ndarrays of equal length");
    }
    nd_probe_blas();
    if (g_cblas_ddot && a->dtype == NP_ND_F64 && b->dtype == NP_ND_F64 &&
        nd_is_contig_impl(a) && nd_is_contig_impl(b) && a->size <= INT_MAX) {
        return g_cblas_ddot((int)a->size, (const double*)np_nd_data_ptr(a), 1,
                            (const double*)np_nd_data_ptr(b), 1);
    }
    double acc = 0.0;
    for (int64_t i = 0; i < a->size; ++i) {
        acc += nd_read_elem(a, a->offset + i * a->strides[0]) *
               nd_read_elem(b, b->offset + i * b->strides[0]);
    }
    return acc;
}

void* np_nd_matmul(void* ha, void* hb) {
    NpNdArray* a = nd_req(ha);
    NpNdArray* b = nd_req(hb);
    if (a->ndim != 2 || b->ndim != 2) {
        np_throw("ValueError: matmul() requires two 2D ndarrays");
    }
    int64_t M = a->shape[0], K = a->shape[1], K2 = b->shape[0], N = b->shape[1];
    if (K != K2) {
        np_throwf("ValueError: matmul shape mismatch (%lldx%lld) @ (%lldx%lld)",
                  (long long)M, (long long)K, (long long)K2, (long long)N);
    }
    int32_t out_dtype = (a->dtype == NP_ND_F32 && b->dtype == NP_ND_F32) ? NP_ND_F32 : NP_ND_F64;
    int64_t out_shape[2] = { M, N };
    NpNdArray* out = nd_alloc_array(out_shape, 2, out_dtype);
    if (M == 0 || N == 0 || K == 0) return out;

    nd_probe_blas();
    if (out_dtype == NP_ND_F64) {
        NpNdArray* ac = (a->dtype == NP_ND_F64 && nd_is_contig_impl(a)) ? a : (NpNdArray*)np_nd_astype(a, NP_ND_F64);
        NpNdArray* bc = (b->dtype == NP_ND_F64 && nd_is_contig_impl(b)) ? b : (NpNdArray*)np_nd_astype(b, NP_ND_F64);
        const double* pa = (const double*)np_nd_data_ptr(ac);
        const double* pb = (const double*)np_nd_data_ptr(bc);
        double* pc = (double*)out->buf->data;
        if (g_cblas_dgemm && M <= INT_MAX && N <= INT_MAX && K <= INT_MAX) {
            g_cblas_dgemm(101, 111, 111, (int)M, (int)N, (int)K, 1.0, pa, (int)K, pb, (int)N, 0.0, pc, (int)N);
            return out;
        }
        /* Cache-blocked i-k-j fallback */
        const int64_t BS = 32;
        for (int64_t ii = 0; ii < M; ii += BS) {
            int64_t i_end = (ii + BS < M) ? (ii + BS) : M;
            for (int64_t kk = 0; kk < K; kk += BS) {
                int64_t k_end = (kk + BS < K) ? (kk + BS) : K;
                for (int64_t jj = 0; jj < N; jj += BS) {
                    int64_t j_end = (jj + BS < N) ? (jj + BS) : N;
                    for (int64_t i = ii; i < i_end; ++i) {
                        double* ci = pc + i * N;
                        const double* ai = pa + i * K;
                        for (int64_t k = kk; k < k_end; ++k) {
                            double aik = ai[k];
                            const double* bk = pb + k * N;
                            for (int64_t j = jj; j < j_end; ++j) {
                                ci[j] += aik * bk[j];
                            }
                        }
                    }
                }
            }
        }
        return out;
    } else {
        NpNdArray* ac = nd_is_contig_impl(a) ? a : (NpNdArray*)np_nd_copy(a);
        NpNdArray* bc = nd_is_contig_impl(b) ? b : (NpNdArray*)np_nd_copy(b);
        const float* pa = (const float*)np_nd_data_ptr(ac);
        const float* pb = (const float*)np_nd_data_ptr(bc);
        float* pc = (float*)out->buf->data;
        if (g_cblas_sgemm && M <= INT_MAX && N <= INT_MAX && K <= INT_MAX) {
            g_cblas_sgemm(101, 111, 111, (int)M, (int)N, (int)K, 1.0f, pa, (int)K, pb, (int)N, 0.0f, pc, (int)N);
            return out;
        }
        for (int64_t i = 0; i < M; ++i) {
            for (int64_t k = 0; k < K; ++k) {
                float aik = pa[i * K + k];
                for (int64_t j = 0; j < N; ++j) {
                    pc[i * N + j] += aik * pb[k * N + j];
                }
            }
        }
        return out;
    }
}

/* Determinant via partial-pivoting LU */
double np_nd_det(void* ha) {
    NpNdArray* a = nd_req(ha);
    if (a->ndim != 2 || a->shape[0] != a->shape[1]) {
        np_throw("ValueError: det() requires a square 2D ndarray");
    }
    int64_t n = a->shape[0];
    if (n == 0) return 1.0;
    double* m = (double*)malloc((size_t)(n * n) * sizeof(double));
    if (!m) np_throw("MemoryError: det() allocation failed");
    for (int64_t r = 0; r < n; ++r) {
        for (int64_t c = 0; c < n; ++c) {
            m[r * n + c] = np_nd_get_2d(a, r, c);
        }
    }
    double det = 1.0;
    for (int64_t i = 0; i < n; ++i) {
        int64_t piv = i;
        double best = fabs(m[i * n + i]);
        for (int64_t r = i + 1; r < n; ++r) {
            double v = fabs(m[r * n + i]);
            if (v > best) { best = v; piv = r; }
        }
        if (best < 1e-15) { free(m); return 0.0; }
        if (piv != i) {
            for (int64_t c = i; c < n; ++c) {
                double tmp = m[i * n + c];
                m[i * n + c] = m[piv * n + c];
                m[piv * n + c] = tmp;
            }
            det = -det;
        }
        double diag = m[i * n + i];
        det *= diag;
        for (int64_t r = i + 1; r < n; ++r) {
            double f = m[r * n + i] / diag;
            for (int64_t c = i + 1; c < n; ++c) {
                m[r * n + c] -= f * m[i * n + c];
            }
        }
    }
    free(m);
    return det;
}

/* Solve A*x = b (A is NxN, b is N or NxK) via Gaussian elimination with partial pivoting */
void* np_nd_solve(void* ha, void* hb) {
    NpNdArray* a = nd_req(ha);
    NpNdArray* b = nd_req(hb);
    if (a->ndim != 2 || a->shape[0] != a->shape[1]) {
        np_throw("ValueError: solve() requires a square 2D matrix A");
    }
    int64_t n = a->shape[0];
    int64_t nrhs = 1;
    int is_1d = (b->ndim == 1);
    if (is_1d) {
        if (b->shape[0] != n) np_throw("ValueError: solve() dimension mismatch between A and b");
    } else if (b->ndim == 2) {
        if (b->shape[0] != n) np_throw("ValueError: solve() dimension mismatch between A and b");
        nrhs = b->shape[1];
    } else {
        np_throw("ValueError: solve() requires 1D or 2D right-hand side b");
    }

    int64_t cols = n + nrhs;
    double* aug = (double*)malloc((size_t)(n * cols) * sizeof(double));
    if (!aug) np_throw("MemoryError: solve() allocation failed");
    for (int64_t r = 0; r < n; ++r) {
        for (int64_t c = 0; c < n; ++c) aug[r * cols + c] = np_nd_get_2d(a, r, c);
        for (int64_t k = 0; k < nrhs; ++k) {
            aug[r * cols + n + k] = is_1d ? np_nd_get_flat(b, r) : np_nd_get_2d(b, r, k);
        }
    }
    for (int64_t i = 0; i < n; ++i) {
        int64_t piv = i;
        double best = fabs(aug[i * cols + i]);
        for (int64_t r = i + 1; r < n; ++r) {
            double v = fabs(aug[r * cols + i]);
            if (v > best) { best = v; piv = r; }
        }
        if (best < 1e-15) {
            free(aug);
            np_throw("LinAlgError: singular matrix in solve()");
        }
        if (piv != i) {
            for (int64_t c = i; c < cols; ++c) {
                double tmp = aug[i * cols + c];
                aug[i * cols + c] = aug[piv * cols + c];
                aug[piv * cols + c] = tmp;
            }
        }
        double diag = aug[i * cols + i];
        for (int64_t c = i; c < cols; ++c) aug[i * cols + c] /= diag;
        for (int64_t r = 0; r < n; ++r) {
            if (r == i) continue;
            double f = aug[r * cols + i];
            if (f != 0.0) {
                for (int64_t c = i; c < cols; ++c) aug[r * cols + c] -= f * aug[i * cols + c];
            }
        }
    }

    NpNdArray* out;
    if (is_1d) {
        int64_t shape[1] = { n };
        out = nd_alloc_array(shape, 1, NP_ND_F64);
        double* po = (double*)out->buf->data;
        for (int64_t r = 0; r < n; ++r) po[r] = aug[r * cols + n];
    } else {
        int64_t shape[2] = { n, nrhs };
        out = nd_alloc_array(shape, 2, NP_ND_F64);
        double* po = (double*)out->buf->data;
        for (int64_t r = 0; r < n; ++r) {
            for (int64_t k = 0; k < nrhs; ++k) po[r * nrhs + k] = aug[r * cols + n + k];
        }
    }
    free(aug);
    return out;
}

void* np_nd_inv(void* ha) {
    NpNdArray* a = nd_req(ha);
    if (a->ndim != 2 || a->shape[0] != a->shape[1]) {
        np_throw("ValueError: inv() requires a square 2D matrix");
    }
    void* eye = np_nd_eye(a->shape[0], NP_ND_F64);
    return np_nd_solve(a, eye);
}

/* Pretty NumPy-like string formatting */
typedef struct NdStrBuf {
    char* data;
    size_t len;
    size_t cap;
} NdStrBuf;

static void nd_sb_append(NdStrBuf* sb, const char* s) {
    size_t n = strlen(s);
    if (sb->len + n + 1 > sb->cap) {
        size_t nc = (sb->cap == 0) ? 256 : sb->cap * 2;
        while (nc < sb->len + n + 1) nc *= 2;
        sb->data = (char*)realloc(sb->data, nc);
        sb->cap = nc;
    }
    memcpy(sb->data + sb->len, s, n + 1);
    sb->len += n;
}

static void nd_fmt_rec(const NpNdArray* a, int32_t dim, int64_t off, NdStrBuf* sb) {
    int64_t n = a->shape[dim];
    nd_sb_append(sb, "[");
    int64_t limit = (n > 8) ? 3 : n;
    for (int64_t i = 0; i < n; ++i) {
        if (n > 8 && i == limit) {
            nd_sb_append(sb, ", ...");
            i = n - 3;
        }
        if (i > 0) nd_sb_append(sb, (dim + 1 < a->ndim) ? ",\n " : ", ");
        if (dim + 1 < a->ndim) {
            nd_fmt_rec(a, dim + 1, off + i * a->strides[dim], sb);
        } else {
            char tmp[64];
            double v = nd_read_elem(a, off + i * a->strides[dim]);
            if (a->dtype == NP_ND_U8) snprintf(tmp, sizeof(tmp), "%d", (int)(v + 0.5));
            else snprintf(tmp, sizeof(tmp), "%.6g", v);
            nd_sb_append(sb, tmp);
        }
    }
    nd_sb_append(sb, "]");
}

char* np_nd_format(void* ha) {
    NpNdArray* a = nd_req(ha);
    NdStrBuf sb = { NULL, 0, 0 };
    nd_sb_append(&sb, "NdArray(");
    nd_fmt_rec(a, 0, a->offset, &sb);
    nd_sb_append(&sb, ")");
    char* res = np_strdup_gc(sb.data ? sb.data : "NdArray([])");
    free(sb.data);
    return res;
}
