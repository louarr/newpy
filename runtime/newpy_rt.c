#define _CRT_SECURE_NO_WARNINGS
#include <ctype.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdbool.h>
#include <limits.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>
#include <direct.h>
#include <process.h>
#include <sys/stat.h>
#else
#include <arpa/inet.h>
#include <dlfcn.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#endif

/* =========================================================================
 * Conservative Mark-and-Sweep Garbage Collector
 * ========================================================================= */

#define NP_GC_MAGIC 0x4E504743u
#define NP_GC_INIT_THRESHOLD (4u * 1024u * 1024u)

typedef struct NpAllocHeader {
    struct NpAllocHeader* next;
    struct NpAllocHeader* prev;
    size_t size;
    uint32_t marked;
    uint32_t magic;
} NpAllocHeader;

static NpAllocHeader* g_gc_head = NULL;
static int64_t g_gc_live_objects = 0;
static int64_t g_gc_live_bytes = 0;
static size_t g_gc_threshold = NP_GC_INIT_THRESHOLD;
static int g_gc_in_progress = 0;
static void* g_gc_stack_base = NULL;
static int g_gc_atexit_registered = 0;

static uintptr_t* g_gc_set_slots = NULL;
static size_t g_gc_set_cap = 0;
static size_t g_gc_set_count = 0;
static size_t g_gc_set_used = 0;

static void*** g_gc_roots = NULL;
static size_t g_gc_roots_len = 0;
static size_t g_gc_roots_cap = 0;

static size_t gc_hash_ptr(uintptr_t p) {
    uint64_t x = (uint64_t)p;
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccduLL;
    x ^= x >> 33;
    x *= 0xc4ceb9fe1a85ec53uLL;
    x ^= x >> 33;
    return (size_t)x;
}

static void gc_set_rehash(size_t new_cap) {
    uintptr_t* old_slots = g_gc_set_slots;
    size_t old_cap = g_gc_set_cap;

    uintptr_t* new_slots = (uintptr_t*)calloc(new_cap, sizeof(uintptr_t));
    if (!new_slots) {
        fprintf(stderr, "NewPy Runtime Error: out of memory resizing GC table\n");
        exit(1);
    }

    size_t mask = new_cap - 1;
    size_t count = 0;
    for (size_t i = 0; i < old_cap; ++i) {
        uintptr_t v = old_slots[i];
        if (v > 1) {
            size_t idx = gc_hash_ptr(v) & mask;
            while (new_slots[idx] != 0) {
                idx = (idx + 1) & mask;
            }
            new_slots[idx] = v;
            count++;
        }
    }
    free(old_slots);
    g_gc_set_slots = new_slots;
    g_gc_set_cap = new_cap;
    g_gc_set_count = count;
    g_gc_set_used = count;
}

static void gc_set_insert(uintptr_t ptr) {
    if (g_gc_set_cap == 0) {
        gc_set_rehash(1024);
    } else if ((g_gc_set_used + 1) * 10 >= g_gc_set_cap * 6) {
        size_t next_cap = (g_gc_set_count * 2 >= g_gc_set_cap) ? (g_gc_set_cap * 2) : g_gc_set_cap;
        if (next_cap < 1024) next_cap = 1024;
        gc_set_rehash(next_cap);
    }
    size_t mask = g_gc_set_cap - 1;
    size_t idx = gc_hash_ptr(ptr) & mask;
    size_t first_tomb = (size_t)-1;
    while (1) {
        uintptr_t s = g_gc_set_slots[idx];
        if (s == 0) {
            size_t target = (first_tomb != (size_t)-1) ? first_tomb : idx;
            if (g_gc_set_slots[target] == 0) g_gc_set_used++;
            g_gc_set_slots[target] = ptr;
            g_gc_set_count++;
            return;
        }
        if (s == 1 && first_tomb == (size_t)-1) {
            first_tomb = idx;
        } else if (s == ptr) {
            return;
        }
        idx = (idx + 1) & mask;
    }
}

static void gc_set_remove(uintptr_t ptr) {
    if (g_gc_set_cap == 0) return;
    size_t mask = g_gc_set_cap - 1;
    size_t idx = gc_hash_ptr(ptr) & mask;
    while (1) {
        uintptr_t s = g_gc_set_slots[idx];
        if (s == 0) return;
        if (s == ptr) {
            g_gc_set_slots[idx] = 1;
            if (g_gc_set_count > 0) g_gc_set_count--;
            return;
        }
        idx = (idx + 1) & mask;
    }
}

static int gc_set_contains(uintptr_t ptr) {
    if (g_gc_set_cap == 0 || ptr < 4096 || (ptr & (sizeof(uintptr_t) - 1)) != 0) {
        return 0;
    }
    size_t mask = g_gc_set_cap - 1;
    size_t idx = gc_hash_ptr(ptr) & mask;
    while (1) {
        uintptr_t s = g_gc_set_slots[idx];
        if (s == 0) return 0;
        if (s == ptr) return 1;
        idx = (idx + 1) & mask;
    }
}

static void np_free_tracked(void* ptr) {
    if (!ptr) return;
    NpAllocHeader* h = (NpAllocHeader*)((char*)ptr - sizeof(NpAllocHeader));
    if (h->magic != NP_GC_MAGIC) return;

    if (h->prev) h->prev->next = h->next;
    else g_gc_head = h->next;
    if (h->next) h->next->prev = h->prev;

    gc_set_remove((uintptr_t)ptr);
    if (g_gc_live_objects > 0) g_gc_live_objects--;
    if (g_gc_live_bytes >= (int64_t)h->size) g_gc_live_bytes -= (int64_t)h->size;
    else g_gc_live_bytes = 0;

    h->magic = 0;
    free(h);
}

static void np_gc_shutdown(void) {
    NpAllocHeader* cur = g_gc_head;
    while (cur) {
        NpAllocHeader* next = cur->next;
        cur->magic = 0;
        free(cur);
        cur = next;
    }
    g_gc_head = NULL;
    g_gc_live_objects = 0;
    g_gc_live_bytes = 0;
    free(g_gc_set_slots);
    g_gc_set_slots = NULL;
    g_gc_set_cap = 0;
    g_gc_set_count = 0;
    g_gc_set_used = 0;
    free((void*)g_gc_roots);
    g_gc_roots = NULL;
    g_gc_roots_len = 0;
    g_gc_roots_cap = 0;
}

typedef struct NpTryNode {
    jmp_buf env;
    int trace_depth;
    struct NpTryNode* prev;
} NpTryNode;

typedef struct NpTraceFrame {
    const char* func;
    const char* file;
    int64_t line;
} NpTraceFrame;

#define NP_TRACE_MAX 128
static NpTraceFrame g_trace_stack[NP_TRACE_MAX];
static int g_trace_depth = 0;

void np_trace_push(const char* func, const char* file, int64_t line) {
    if (g_trace_depth < NP_TRACE_MAX) {
        g_trace_stack[g_trace_depth].func = func ? func : "<unknown>";
        g_trace_stack[g_trace_depth].file = file ? file : "<unknown>";
        g_trace_stack[g_trace_depth].line = line;
    }
    g_trace_depth++;
}

void np_trace_pop(void) {
    if (g_trace_depth > 0) {
        g_trace_depth--;
    }
}

static NpTryNode* g_try_top = NULL;
static char* g_last_error = NULL;
static int g_last_error_rooted = 0;

void np_gc_add_root(void** root_slot);

void np_gc_init(void* stack_base) {
    if (!g_gc_stack_base) {
        g_gc_stack_base = stack_base;
    }
    if (!g_gc_atexit_registered) {
        atexit(np_gc_shutdown);
        g_gc_atexit_registered = 1;
    }
    if (!g_last_error_rooted) {
        g_last_error_rooted = 1;
        np_gc_add_root((void**)&g_last_error);
    }
}

void np_gc_add_root(void** root_slot) {
    if (!root_slot) return;
    if (g_gc_roots_len >= g_gc_roots_cap) {
        size_t new_cap = (g_gc_roots_cap == 0) ? 16 : (g_gc_roots_cap * 2);
        void*** nb = (void***)realloc((void*)g_gc_roots, new_cap * sizeof(void**));
        if (!nb) {
            fprintf(stderr, "NewPy Runtime Error: out of memory registering GC root\n");
            exit(1);
        }
        g_gc_roots = nb;
        g_gc_roots_cap = new_cap;
    }
    g_gc_roots[g_gc_roots_len++] = root_slot;
}

typedef struct NpWorklist {
    NpAllocHeader** items;
    size_t len;
    size_t cap;
} NpWorklist;

static void gc_try_mark(uintptr_t word, NpWorklist* wl) {
    if (!gc_set_contains(word)) return;
    NpAllocHeader* h = (NpAllocHeader*)((char*)(void*)word - sizeof(NpAllocHeader));
    if (h->magic != NP_GC_MAGIC || h->marked) return;
    h->marked = 1;
    if (wl->len >= wl->cap) {
        size_t new_cap = (wl->cap == 0) ? 256 : (wl->cap * 2);
        NpAllocHeader** ni = (NpAllocHeader**)realloc(wl->items, new_cap * sizeof(NpAllocHeader*));
        if (!ni) {
            fprintf(stderr, "NewPy Runtime Error: out of memory during GC mark\n");
            exit(1);
        }
        wl->items = ni;
        wl->cap = new_cap;
    }
    wl->items[wl->len++] = h;
}

static void gc_scan_range(uintptr_t lo, uintptr_t hi, NpWorklist* wl) {
    size_t align = sizeof(uintptr_t);
    lo = (lo + align - 1) & ~(align - 1);
    hi = hi & ~(align - 1);
    for (uintptr_t p = lo; p < hi; p += align) {
        uintptr_t w = 0;
        memcpy(&w, (const void*)p, sizeof(w));
        gc_try_mark(w, wl);
    }
}

#ifdef _MSC_VER
__declspec(noinline)
#else
__attribute__((noinline))
#endif
int64_t np_gc_collect(void) {
    if (g_gc_in_progress || !g_gc_stack_base) return 0;
    g_gc_in_progress = 1;

    jmp_buf regs;
    (void)setjmp(regs);

    NpWorklist wl = {NULL, 0, 0};

    // 1. Mark from global pointer roots
    for (size_t i = 0; i < g_gc_roots_len; ++i) {
        void* p = *g_gc_roots[i];
        gc_try_mark((uintptr_t)p, &wl);
    }

    // 2. Mark from register save buffer + C stack up to g_gc_stack_base
    gc_scan_range((uintptr_t)&regs, (uintptr_t)&regs + sizeof(regs), &wl);
    uintptr_t a = (uintptr_t)&regs;
    uintptr_t b = (uintptr_t)g_gc_stack_base;
    if (a < b) gc_scan_range(a, b, &wl);
    else gc_scan_range(b, a + sizeof(regs), &wl);

    // 3. Transitively mark heap objects on iterative worklist
    while (wl.len > 0) {
        NpAllocHeader* h = wl.items[--wl.len];
        uintptr_t payload = (uintptr_t)((char*)h + sizeof(NpAllocHeader));
        gc_scan_range(payload, payload + h->size, &wl);
    }
    free(wl.items);

    // 4. Sweep unmarked allocations
    int64_t freed = 0;
    NpAllocHeader* cur = g_gc_head;
    while (cur) {
        NpAllocHeader* next = cur->next;
        if (!cur->marked) {
            void* payload = (void*)((char*)cur + sizeof(NpAllocHeader));
            np_free_tracked(payload);
            freed++;
        } else {
            cur->marked = 0;
        }
        cur = next;
    }

    size_t next_thresh = (size_t)g_gc_live_bytes * 2u;
    g_gc_threshold = (next_thresh > NP_GC_INIT_THRESHOLD) ? next_thresh : NP_GC_INIT_THRESHOLD;
    g_gc_in_progress = 0;
    return freed;
}

int64_t np_gc_live_objects(void) {
    return g_gc_live_objects;
}

int64_t np_gc_live_bytes(void) {
    return g_gc_live_bytes;
}

static volatile long g_np_active_threads = 0;

#ifdef _WIN32
#include <process.h>
static INIT_ONCE g_np_gc_lock_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION g_np_gc_cs;
static BOOL CALLBACK np_gc_lock_init_cb(PINIT_ONCE once, PVOID param, PVOID* ctx) {
    (void)once; (void)param; (void)ctx;
    InitializeCriticalSection(&g_np_gc_cs);
    return TRUE;
}
static void np_gc_lock(void) {
    InitOnceExecuteOnce(&g_np_gc_lock_once, np_gc_lock_init_cb, NULL, NULL);
    EnterCriticalSection(&g_np_gc_cs);
}
static void np_gc_unlock(void) {
    LeaveCriticalSection(&g_np_gc_cs);
}
#else
#include <pthread.h>
#include <unistd.h>
static pthread_mutex_t g_np_gc_mtx = PTHREAD_MUTEX_INITIALIZER;
static void np_gc_lock(void) { pthread_mutex_lock(&g_np_gc_mtx); }
static void np_gc_unlock(void) { pthread_mutex_unlock(&g_np_gc_mtx); }
#endif

void* np_alloc(int64_t bytes) {
    if (bytes <= 0) bytes = 1;
    np_gc_lock();
    if (!g_gc_in_progress && g_np_active_threads == 0 && g_gc_stack_base && (size_t)g_gc_live_bytes >= g_gc_threshold) {
        np_gc_collect();
    }
    size_t payload_sz = (size_t)bytes;
    NpAllocHeader* h = (NpAllocHeader*)calloc(1, sizeof(NpAllocHeader) + payload_sz);
    if (!h) {
        np_gc_unlock();
        fprintf(stderr, "NewPy Runtime Error: out of memory (requested %lld bytes)\n", (long long)bytes);
        exit(1);
    }
    h->size = payload_sz;
    h->marked = 0;
    h->magic = NP_GC_MAGIC;
    h->prev = NULL;
    h->next = g_gc_head;
    if (g_gc_head) g_gc_head->prev = h;
    g_gc_head = h;

    void* payload = (void*)((char*)h + sizeof(NpAllocHeader));
    gc_set_insert((uintptr_t)payload);
    g_gc_live_objects++;
    g_gc_live_bytes += (int64_t)payload_sz;
    np_gc_unlock();
    return payload;
}

static void* np_realloc_tracked(void* ptr, int64_t new_bytes) {
    if (!ptr) return np_alloc(new_bytes);
    NpAllocHeader* old_h = (NpAllocHeader*)((char*)ptr - sizeof(NpAllocHeader));
    size_t old_sz = (old_h->magic == NP_GC_MAGIC) ? old_h->size : 0;
    void* new_ptr = np_alloc(new_bytes);
    size_t copy_sz = ((size_t)new_bytes < old_sz) ? (size_t)new_bytes : old_sz;
    if (copy_sz > 0) {
        memcpy(new_ptr, ptr, copy_sz);
    }
    np_free_tracked(ptr);
    return new_ptr;
}

static char* np_strdup_gc(const char* s) {
    if (!s) s = "";
    size_t len = strlen(s);
    char* out = (char*)np_alloc((int64_t)(len + 1));
    memcpy(out, s, len);
    out[len] = '\0';
    return out;
}

void* np_try_push(void) {
    NpTryNode* node = (NpTryNode*)calloc(1, sizeof(NpTryNode));
    if (!node) {
        fprintf(stderr, "NewPy Runtime Error: out of memory pushing exception handler\n");
        exit(1);
    }
    node->trace_depth = g_trace_depth;
    node->prev = g_try_top;
    g_try_top = node;
    return (void*)&node->env;
}

void np_try_pop(void) {
    if (!g_try_top) return;
    NpTryNode* node = g_try_top;
    g_try_top = node->prev;
    free(node);
}

void np_throw(const char* msg) {
    g_last_error = np_strdup_gc(msg ? msg : "RuntimeError");
    if (g_try_top) {
        NpTryNode* node = g_try_top;
        jmp_buf env_copy;
        g_trace_depth = node->trace_depth;
        g_try_top = node->prev;
        memcpy(&env_copy, &node->env, sizeof(jmp_buf));
        free(node);
        longjmp(env_copy, 1);
    }
    if (g_trace_depth > 0) {
        fprintf(stderr, "Traceback (most recent call last):\n");
        int count = g_trace_depth < NP_TRACE_MAX ? g_trace_depth : NP_TRACE_MAX;
        for (int i = 0; i < count; i++) {
            fprintf(stderr, "  File \"%s\", line %lld, in %s\n",
                    g_trace_stack[i].file,
                    (long long)g_trace_stack[i].line,
                    g_trace_stack[i].func);
        }
        if (g_trace_depth > NP_TRACE_MAX) {
            fprintf(stderr, "  ... (%d more frames)\n", g_trace_depth - NP_TRACE_MAX);
        }
    }
    fprintf(stderr, "%s\n", g_last_error);
    exit(1);
}

static void np_throwf(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    buf[sizeof(buf) - 1] = '\0';
    np_throw(buf);
}

char* np_get_error(void) {
    return g_last_error ? g_last_error : np_strdup_gc("");
}

void np_assert_fail(const char* msg, int64_t line) {
    if (msg && msg[0] != '\0') {
        np_throwf("AssertionError (line %lld): %s", (long long)line, msg);
    } else {
        np_throwf("AssertionError (line %lld)", (long long)line);
    }
}

/* =========================================================================
 * Arithmetic helpers (Python-like semantics)
 * ========================================================================= */

int64_t np_ipow(int64_t base, int64_t exp) {
    if (exp < 0) return 0;
    int64_t result = 1;
    int64_t b = base;
    int64_t e = exp;
    while (e > 0) {
        if (e & 1) result *= b;
        b *= b;
        e >>= 1;
    }
    return result;
}

int64_t np_floordiv(int64_t a, int64_t b) {
    if (b == 0) {
        np_throw("ZeroDivisionError: integer division by zero");
    }
    int64_t q = a / b;
    int64_t r = a % b;
    if ((r != 0) && ((r < 0) != (b < 0))) {
        q -= 1;
    }
    return q;
}

int64_t np_floormod(int64_t a, int64_t b) {
    if (b == 0) {
        np_throw("ZeroDivisionError: integer modulo by zero");
    }
    int64_t r = a % b;
    if ((r != 0) && ((r < 0) != (b < 0))) {
        r += b;
    }
    return r;
}

/* =========================================================================
 * String helpers (null-terminated UTF-8 C strings)
 * ========================================================================= */

int64_t np_str_len(const char* s) {
    if (!s) return 0;
    return (int64_t)strlen(s);
}

char* np_str_concat(const char* a, const char* b) {
    if (!a) a = "";
    if (!b) b = "";
    size_t la = strlen(a);
    size_t lb = strlen(b);
    char* out = (char*)np_alloc((int64_t)(la + lb + 1));
    memcpy(out, a, la);
    memcpy(out + la, b, lb);
    out[la + lb] = '\0';
    return out;
}

char* np_str_repeat(const char* s, int64_t count) {
    if (!s || count <= 0) {
        char* empty = (char*)np_alloc(1);
        empty[0] = '\0';
        return empty;
    }
    size_t ls = strlen(s);
    char* out = (char*)np_alloc((int64_t)(ls * (size_t)count + 1));
    for (int64_t i = 0; i < count; ++i) {
        memcpy(out + (size_t)i * ls, s, ls);
    }
    out[ls * (size_t)count] = '\0';
    return out;
}

char* np_str_index(const char* s, int64_t idx) {
    if (!s) s = "";
    int64_t len = (int64_t)strlen(s);
    if (idx < 0) idx += len;
    if (idx < 0 || idx >= len) {
        np_throwf("IndexError: string index %lld out of range (len=%lld)",
                  (long long)idx, (long long)len);
    }
    char* out = (char*)np_alloc(2);
    out[0] = s[idx];
    out[1] = '\0';
    return out;
}

int64_t np_str_cmp(const char* a, const char* b) {
    if (!a) a = "";
    if (!b) b = "";
    int r = strcmp(a, b);
    return (r < 0) ? -1 : (r > 0 ? 1 : 0);
}

bool np_str_eq(const char* a, const char* b) {
    return np_str_cmp(a, b) == 0;
}

static char* np_pad_str(const char* s, char fill, char align, int width) {
    size_t len = strlen(s);
    if (width <= 0 || (size_t)width <= len) {
        char* copy = (char*)np_alloc((int64_t)len + 1);
        memcpy(copy, s, len + 1);
        return copy;
    }
    size_t pad = (size_t)width - len;
    size_t left = 0, right = 0;
    if (align == '<') { right = pad; }
    else if (align == '^') { left = pad / 2; right = pad - left; }
    else { left = pad; }
    char* out = (char*)np_alloc((int64_t)width + 1);
    memset(out, fill, left);
    memcpy(out + left, s, len);
    memset(out + left + len, fill, right);
    out[width] = '\0';
    return out;
}

static void np_parse_fmt_spec(const char* spec, char* fill, char* align, int* zero_pad, int* width, int* prec, char* type_ch) {
    *fill = ' ';
    *align = 0;
    *zero_pad = 0;
    *width = 0;
    *prec = -1;
    *type_ch = 0;
    if (!spec || !spec[0]) return;
    const char* p = spec;
    if (p[1] == '<' || p[1] == '>' || p[1] == '^') {
        *fill = p[0];
        *align = p[1];
        p += 2;
    } else if (p[0] == '<' || p[0] == '>' || p[0] == '^') {
        *align = p[0];
        p += 1;
    }
    if (*p == '0') {
        *zero_pad = 1;
        if (!*align) *fill = '0';
        p++;
    }
    while (*p >= '0' && *p <= '9') {
        *width = *width * 10 + (*p - '0');
        p++;
    }
    if (*p == '.') {
        p++;
        *prec = 0;
        while (*p >= '0' && *p <= '9') {
            *prec = *prec * 10 + (*p - '0');
            p++;
        }
    }
    if (*p) *type_ch = *p;
}

char* np_format_int(int64_t v, const char* spec) {
    char fill, align, type_ch;
    int zero_pad, width, prec;
    np_parse_fmt_spec(spec, &fill, &align, &zero_pad, &width, &prec, &type_ch);
    char buf[128];
    if (type_ch == 'x') {
        snprintf(buf, sizeof(buf), "%llx", (unsigned long long)v);
    } else if (type_ch == 'X') {
        snprintf(buf, sizeof(buf), "%llX", (unsigned long long)v);
    } else if (type_ch == 'o') {
        snprintf(buf, sizeof(buf), "%llo", (unsigned long long)v);
    } else if (type_ch == 'b') {
        uint64_t uv = (uint64_t)v;
        char tmp[66];
        int k = 0;
        if (uv == 0) tmp[k++] = '0';
        else { while (uv > 0) { tmp[k++] = (char)('0' + (uv & 1)); uv >>= 1; } }
        for (int i = 0; i < k; ++i) buf[i] = tmp[k - 1 - i];
        buf[k] = '\0';
    } else if (type_ch == 'f' || type_ch == 'F') {
        int pr = prec >= 0 ? prec : 6;
        snprintf(buf, sizeof(buf), "%.*f", pr, (double)v);
    } else {
        snprintf(buf, sizeof(buf), "%lld", (long long)v);
    }
    if (!align) align = '>';
    return np_pad_str(buf, fill, align, width);
}

char* np_format_float(double v, const char* spec) {
    char fill, align, type_ch;
    int zero_pad, width, prec;
    np_parse_fmt_spec(spec, &fill, &align, &zero_pad, &width, &prec, &type_ch);
    char buf[128];
    if (type_ch == 'e') {
        snprintf(buf, sizeof(buf), "%.*e", prec >= 0 ? prec : 6, v);
    } else if (type_ch == 'E') {
        snprintf(buf, sizeof(buf), "%.*E", prec >= 0 ? prec : 6, v);
    } else if (type_ch == 'f' || type_ch == 'F' || prec >= 0) {
        snprintf(buf, sizeof(buf), "%.*f", prec >= 0 ? prec : 6, v);
    } else {
        snprintf(buf, sizeof(buf), "%g", v);
    }
    if (!align) align = '>';
    return np_pad_str(buf, fill, align, width);
}

char* np_format_str(const char* s, const char* spec) {
    char fill, align, type_ch;
    int zero_pad, width, prec;
    np_parse_fmt_spec(spec, &fill, &align, &zero_pad, &width, &prec, &type_ch);
    if (!s) s = "";
    if (!align) align = '<';
    return np_pad_str(s, fill, align, width);
}

char* np_int_to_str(int64_t v) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%lld", (long long)v);
    char* out = (char*)np_alloc((int64_t)(strlen(buf) + 1));
    strcpy(out, buf);
    return out;
}

char* np_float_to_str(double v) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%.15g", v);
    /* Ensure floats look like floats if exact integer value? Keep Python-ish clean formatting */
    if (!strchr(buf, '.') && !strchr(buf, 'e') && !strchr(buf, 'E') && isfinite(v)) {
        strcat(buf, ".0");
    }
    char* out = (char*)np_alloc((int64_t)(strlen(buf) + 1));
    strcpy(out, buf);
    return out;
}

char* np_bool_to_str(bool v) {
    const char* src = v ? "True" : "False";
    char* out = (char*)np_alloc((int64_t)(strlen(src) + 1));
    strcpy(out, src);
    return out;
}

int64_t np_str_to_int(const char* s) {
    if (!s) return 0;
    return (int64_t)strtoll(s, NULL, 10);
}

double np_str_to_float(const char* s) {
    if (!s) return 0.0;
    return strtod(s, NULL);
}

bool np_str_contains(const char* haystack, const char* needle) {
    if (!haystack) haystack = "";
    if (!needle) needle = "";
    return strstr(haystack, needle) != NULL;
}

/* =========================================================================
 * Printing helpers
 * ========================================================================= */

void np_print_int(int64_t v) {
    printf("%lld", (long long)v);
}

void np_print_float(double v) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%.15g", v);
    if (!strchr(buf, '.') && !strchr(buf, 'e') && !strchr(buf, 'E') && isfinite(v)) {
        strcat(buf, ".0");
    }
    fputs(buf, stdout);
}

void np_print_bool(bool v) {
    fputs(v ? "True" : "False", stdout);
}

void np_print_str(const char* s) {
    fputs(s ? s : "", stdout);
}

void np_print_space(void) {
    putchar(' ');
}

void np_print_newline(void) {
    putchar('\n');
    fflush(stdout);
}

/* =========================================================================
 * Dynamic typed list (stores 8-byte slots: i64, f64 bitcast, bool, or ptr)
 * ========================================================================= */

typedef struct NpList {
    int64_t* data;
    int64_t len;
    int64_t cap;
} NpList;

NpList* np_list_new(int64_t initial_cap) {
    if (initial_cap < 4) initial_cap = 4;
    NpList* list = (NpList*)np_alloc((int64_t)sizeof(NpList));
    list->data = (int64_t*)np_alloc(initial_cap * (int64_t)sizeof(int64_t));
    list->len = 0;
    list->cap = initial_cap;
    return list;
}

static void np_list_ensure(NpList* list, int64_t needed) {
    if (needed <= list->cap) return;
    int64_t new_cap = list->cap * 2;
    if (new_cap < needed) new_cap = needed;
    int64_t* new_data = (int64_t*)np_realloc_tracked(list->data, new_cap * (int64_t)sizeof(int64_t));
    list->data = new_data;
    list->cap = new_cap;
}

int64_t np_list_len(NpList* list) {
    if (!list) return 0;
    return list->len;
}

void np_list_push(NpList* list, int64_t raw_val) {
    np_list_ensure(list, list->len + 1);
    list->data[list->len++] = raw_val;
}

int64_t np_list_pop(NpList* list) {
    if (!list || list->len <= 0) {
        np_throw("IndexError: pop from empty list");
    }
    return list->data[--list->len];
}

int64_t np_list_get(NpList* list, int64_t idx) {
    if (!list) {
        np_throw("RuntimeError: null list access");
    }
    if (idx < 0) idx += list->len;
    if (idx < 0 || idx >= list->len) {
        np_throwf("IndexError: list index %lld out of range (len=%lld)",
                  (long long)idx, (long long)list->len);
    }
    return list->data[idx];
}

void np_list_set(NpList* list, int64_t idx, int64_t raw_val) {
    if (!list) {
        np_throw("RuntimeError: null list assignment");
    }
    if (idx < 0) idx += list->len;
    if (idx < 0 || idx >= list->len) {
        np_throwf("IndexError: list assignment index %lld out of range (len=%lld)",
                  (long long)idx, (long long)list->len);
    }
    list->data[idx] = raw_val;
}

/* =========================================================================
 * Dynamic insertion-ordered hash map (NpDict)
 * key_kind: 0 = int/bool, 1 = float (bitcast), 2 = str (const char*)
 * ========================================================================= */

typedef struct NpDictEntry {
    int64_t key;
    int64_t val;
    uint8_t deleted;
} NpDictEntry;

typedef struct NpDict {
    int64_t key_kind;
    NpDictEntry* entries;
    int64_t entries_len;
    int64_t entries_cap;
    int64_t count;
    int64_t* buckets;
    int64_t bucket_cap;
} NpDict;

static uint64_t np_splitmix64(uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

static uint64_t np_dict_hash(int64_t key_kind, int64_t key) {
    if (key_kind == 0) {
        return np_splitmix64((uint64_t)key);
    } else if (key_kind == 1) {
        double d = 0.0;
        memcpy(&d, &key, sizeof(d));
        if (d == 0.0) d = 0.0; /* normalize -0.0 to +0.0 */
        uint64_t bits = 0;
        memcpy(&bits, &d, sizeof(bits));
        return np_splitmix64(bits);
    } else {
        const char* s = (const char*)(uintptr_t)key;
        if (!s) s = "";
        uint64_t h = 14695981039346656037ULL;
        while (*s) {
            h ^= (unsigned char)(*s++);
            h *= 1099511628211ULL;
        }
        return h;
    }
}

static bool np_dict_key_eq(int64_t key_kind, int64_t a, int64_t b) {
    if (key_kind == 0) {
        return a == b;
    } else if (key_kind == 1) {
        double da = 0.0, db = 0.0;
        memcpy(&da, &a, sizeof(da));
        memcpy(&db, &b, sizeof(db));
        return da == db;
    } else {
        const char* sa = (const char*)(uintptr_t)a;
        const char* sb = (const char*)(uintptr_t)b;
        if (!sa) sa = "";
        if (!sb) sb = "";
        return strcmp(sa, sb) == 0;
    }
}

static void np_dict_rehash(NpDict* d, int64_t new_bucket_cap) {
    NpDictEntry* new_entries = (NpDictEntry*)np_alloc(new_bucket_cap * (int64_t)sizeof(NpDictEntry));
    int64_t* new_buckets = (int64_t*)np_alloc(new_bucket_cap * (int64_t)sizeof(int64_t));
    for (int64_t i = 0; i < new_bucket_cap; ++i) {
        new_buckets[i] = -1;
    }

    int64_t new_len = 0;
    int64_t mask = new_bucket_cap - 1;
    for (int64_t i = 0; i < d->entries_len; ++i) {
        if (d->entries[i].deleted) continue;
        new_entries[new_len] = d->entries[i];
        uint64_t h = np_dict_hash(d->key_kind, new_entries[new_len].key);
        int64_t slot = (int64_t)(h & (uint64_t)mask);
        while (new_buckets[slot] != -1) {
            slot = (slot + 1) & mask;
        }
        new_buckets[slot] = new_len;
        new_len++;
    }

    np_free_tracked(d->entries);
    np_free_tracked(d->buckets);
    d->entries = new_entries;
    d->entries_len = new_len;
    d->entries_cap = new_bucket_cap;
    d->count = new_len;
    d->buckets = new_buckets;
    d->bucket_cap = new_bucket_cap;
}

static int64_t np_dict_find_bucket(NpDict* d, int64_t key, int64_t* out_first_tombstone) {
    int64_t mask = d->bucket_cap - 1;
    uint64_t h = np_dict_hash(d->key_kind, key);
    int64_t slot = (int64_t)(h & (uint64_t)mask);
    int64_t first_tomb = -1;

    while (1) {
        int64_t idx = d->buckets[slot];
        if (idx == -1) {
            if (out_first_tombstone) *out_first_tombstone = (first_tomb != -1) ? first_tomb : slot;
            return -1;
        }
        if (idx == -2) {
            if (first_tomb == -1) first_tomb = slot;
        } else if (np_dict_key_eq(d->key_kind, d->entries[idx].key, key)) {
            if (out_first_tombstone) *out_first_tombstone = slot;
            return slot;
        }
        slot = (slot + 1) & mask;
    }
}

NpDict* np_dict_new(int64_t key_kind) {
    NpDict* d = (NpDict*)np_alloc((int64_t)sizeof(NpDict));
    d->key_kind = key_kind;
    d->bucket_cap = 16;
    d->entries_cap = 16;
    d->entries_len = 0;
    d->count = 0;
    d->entries = (NpDictEntry*)np_alloc(d->entries_cap * (int64_t)sizeof(NpDictEntry));
    d->buckets = (int64_t*)np_alloc(d->bucket_cap * (int64_t)sizeof(int64_t));
    for (int64_t i = 0; i < d->bucket_cap; ++i) {
        d->buckets[i] = -1;
    }
    return d;
}

int64_t np_dict_len(NpDict* d) {
    if (!d) return 0;
    return d->count;
}

void np_dict_clear(NpDict* d) {
    if (!d) return;
    d->count = 0;
    d->entries_len = 0;
    if (d->buckets && d->bucket_cap > 0) {
        for (int64_t i = 0; i < d->bucket_cap; ++i) d->buckets[i] = -1;
    }
}

void np_dict_set(NpDict* d, int64_t key, int64_t val) {
    if (!d) {
        fprintf(stderr, "RuntimeError: null dict assignment\n");
        exit(1);
    }
    if ((d->entries_len + 1) * 10 >= d->bucket_cap * 7) {
        int64_t next_cap = (d->count * 2 >= d->bucket_cap) ? (d->bucket_cap * 2) : d->bucket_cap;
        if (next_cap < 16) next_cap = 16;
        np_dict_rehash(d, next_cap);
    }

    int64_t insert_slot = -1;
    int64_t found_slot = np_dict_find_bucket(d, key, &insert_slot);
    if (found_slot != -1) {
        int64_t eidx = d->buckets[found_slot];
        d->entries[eidx].val = val;
        return;
    }

    if (d->entries_len >= d->entries_cap) {
        int64_t new_cap = d->entries_cap * 2;
        NpDictEntry* new_entries = (NpDictEntry*)realloc(d->entries, (size_t)new_cap * sizeof(NpDictEntry));
        if (!new_entries) {
            fprintf(stderr, "NewPy Runtime Error: out of memory resizing dict\n");
            exit(1);
        }
        d->entries = new_entries;
        d->entries_cap = new_cap;
    }

    int64_t eidx = d->entries_len++;
    d->entries[eidx].key = key;
    d->entries[eidx].val = val;
    d->entries[eidx].deleted = 0;
    d->buckets[insert_slot] = eidx;
    d->count++;
}

static void np_dict_key_error(int64_t key_kind, int64_t key) {
    if (key_kind == 0) {
        np_throwf("KeyError: %lld", (long long)key);
    } else if (key_kind == 1) {
        double dv = 0.0;
        memcpy(&dv, &key, sizeof(dv));
        np_throwf("KeyError: %.15g", dv);
    } else {
        const char* s = (const char*)(uintptr_t)key;
        np_throwf("KeyError: '%s'", s ? s : "");
    }
}

int64_t np_dict_get(NpDict* d, int64_t key) {
    if (!d) {
        np_throw("RuntimeError: null dict access");
    }
    int64_t slot = np_dict_find_bucket(d, key, NULL);
    if (slot == -1) {
        np_dict_key_error(d->key_kind, key);
    }
    return d->entries[d->buckets[slot]].val;
}

int64_t np_dict_get_default(NpDict* d, int64_t key, int64_t default_val) {
    if (!d) return default_val;
    int64_t slot = np_dict_find_bucket(d, key, NULL);
    if (slot == -1) return default_val;
    return d->entries[d->buckets[slot]].val;
}

bool np_dict_contains(NpDict* d, int64_t key) {
    if (!d) return false;
    return np_dict_find_bucket(d, key, NULL) != -1;
}

int64_t np_dict_pop(NpDict* d, int64_t key) {
    if (!d) {
        np_throw("RuntimeError: null dict pop");
    }
    int64_t slot = np_dict_find_bucket(d, key, NULL);
    if (slot == -1) {
        np_dict_key_error(d->key_kind, key);
    }
    int64_t eidx = d->buckets[slot];
    int64_t val = d->entries[eidx].val;
    d->entries[eidx].deleted = 1;
    d->buckets[slot] = -2; /* tombstone */
    d->count--;
    return val;
}

void np_dict_discard(NpDict* d, int64_t key) {
    if (!d) return;
    if (np_dict_contains(d, key)) {
        np_dict_pop(d, key);
    }
}

NpDict* np_set_union(NpDict* a, NpDict* b) {
    int64_t kind = a ? a->key_kind : (b ? b->key_kind : 0);
    NpDict* out = np_dict_new(kind);
    if (a) {
        for (int64_t i = 0; i < a->entries_len; ++i) {
            if (!a->entries[i].deleted) np_dict_set(out, a->entries[i].key, 1);
        }
    }
    if (b) {
        for (int64_t i = 0; i < b->entries_len; ++i) {
            if (!b->entries[i].deleted) np_dict_set(out, b->entries[i].key, 1);
        }
    }
    return out;
}

NpDict* np_set_intersection(NpDict* a, NpDict* b) {
    int64_t kind = a ? a->key_kind : (b ? b->key_kind : 0);
    NpDict* out = np_dict_new(kind);
    if (a && b) {
        for (int64_t i = 0; i < a->entries_len; ++i) {
            if (!a->entries[i].deleted && np_dict_contains(b, a->entries[i].key)) {
                np_dict_set(out, a->entries[i].key, 1);
            }
        }
    }
    return out;
}

NpDict* np_set_difference(NpDict* a, NpDict* b) {
    int64_t kind = a ? a->key_kind : (b ? b->key_kind : 0);
    NpDict* out = np_dict_new(kind);
    if (a) {
        for (int64_t i = 0; i < a->entries_len; ++i) {
            if (!a->entries[i].deleted && (!b || !np_dict_contains(b, a->entries[i].key))) {
                np_dict_set(out, a->entries[i].key, 1);
            }
        }
    }
    return out;
}

NpList* np_dict_keys(NpDict* d) {
    if (!d) return np_list_new(4);
    NpList* out = np_list_new(d->count > 4 ? d->count : 4);
    for (int64_t i = 0; i < d->entries_len; ++i) {
        if (!d->entries[i].deleted) {
            np_list_push(out, d->entries[i].key);
        }
    }
    return out;
}

NpList* np_dict_values(NpDict* d) {
    if (!d) return np_list_new(4);
    NpList* out = np_list_new(d->count > 4 ? d->count : 4);
    for (int64_t i = 0; i < d->entries_len; ++i) {
        if (!d->entries[i].deleted) {
            np_list_push(out, d->entries[i].val);
        }
    }
    return out;
}

NpList* np_dict_items(NpDict* d) {
    if (!d) return np_list_new(4);
    NpList* out = np_list_new(d->count > 4 ? d->count : 4);
    for (int64_t i = 0; i < d->entries_len; ++i) {
        if (!d->entries[i].deleted) {
            int64_t* pair = (int64_t*)np_alloc(2 * (int64_t)sizeof(int64_t));
            pair[0] = d->entries[i].key;
            pair[1] = d->entries[i].val;
            np_list_push(out, (int64_t)(uintptr_t)pair);
        }
    }
    return out;
}

/* =========================================================================
 * Pythonic Slicing (strings & lists)
 * ========================================================================= */

static void np_normalize_slice(
    int64_t len,
    int64_t has_start, int64_t start,
    int64_t has_stop, int64_t stop,
    int64_t step,
    int64_t* out_start, int64_t* out_count
) {
    if (step == 0) {
        np_throw("ValueError: slice step cannot be zero");
    }

    if (step > 0) {
        if (!has_start) {
            start = 0;
        } else {
            if (start < 0) start += len;
            if (start < 0) start = 0;
            if (start > len) start = len;
        }
        if (!has_stop) {
            stop = len;
        } else {
            if (stop < 0) stop += len;
            if (stop < 0) stop = 0;
            if (stop > len) stop = len;
        }
        *out_start = start;
        *out_count = (stop <= start) ? 0 : ((stop - start - 1) / step + 1);
    } else {
        if (!has_start) {
            start = len - 1;
        } else {
            if (start < 0) start += len;
            if (start < -1) start = -1;
            if (start >= len) start = len - 1;
        }
        if (!has_stop) {
            stop = -1;
        } else {
            if (stop < 0) stop += len;
            if (stop < -1) stop = -1;
            if (stop >= len) stop = len - 1;
        }
        *out_start = start;
        *out_count = (stop >= start) ? 0 : ((start - stop - 1) / (-step) + 1);
    }
}

char* np_str_slice(
    const char* s,
    int64_t has_start, int64_t start,
    int64_t has_stop, int64_t stop,
    int64_t step
) {
    if (!s) s = "";
    int64_t len = (int64_t)strlen(s);
    int64_t s_start = 0, count = 0;
    np_normalize_slice(len, has_start, start, has_stop, stop, step, &s_start, &count);

    char* out = (char*)np_alloc(count + 1);
    for (int64_t i = 0, idx = s_start; i < count; ++i, idx += step) {
        out[i] = s[idx];
    }
    out[count] = '\0';
    return out;
}

NpList* np_list_slice(
    NpList* list,
    int64_t has_start, int64_t start,
    int64_t has_stop, int64_t stop,
    int64_t step
) {
    if (!list) return np_list_new(4);
    int64_t s_start = 0, count = 0;
    np_normalize_slice(list->len, has_start, start, has_stop, stop, step, &s_start, &count);

    NpList* out = np_list_new(count > 4 ? count : 4);
    for (int64_t i = 0, idx = s_start; i < count; ++i, idx += step) {
        np_list_push(out, list->data[idx]);
    }
    return out;
}

/* =========================================================================
 * String Methods
 * ========================================================================= */

static char* np_str_dup_range(const char* s, size_t len) {
    char* out = (char*)np_alloc((int64_t)(len + 1));
    if (len > 0) memcpy(out, s, len);
    out[len] = '\0';
    return out;
}

char* np_str_strip(const char* s) {
    if (!s) s = "";
    size_t len = strlen(s);
    size_t start = 0;
    while (start < len && isspace((unsigned char)s[start])) start++;
    size_t end = len;
    while (end > start && isspace((unsigned char)s[end - 1])) end--;
    return np_str_dup_range(s + start, end - start);
}

char* np_str_lstrip(const char* s) {
    if (!s) s = "";
    size_t len = strlen(s);
    size_t start = 0;
    while (start < len && isspace((unsigned char)s[start])) start++;
    return np_str_dup_range(s + start, len - start);
}

char* np_str_rstrip(const char* s) {
    if (!s) s = "";
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) len--;
    return np_str_dup_range(s, len);
}

int64_t np_str_count(const char* s, const char* sub) {
    if (!s || !sub) return 0;
    size_t slen = strlen(sub);
    if (slen == 0) return (int64_t)strlen(s) + 1;
    int64_t cnt = 0;
    const char* p = s;
    while ((p = strstr(p, sub)) != NULL) {
        cnt++;
        p += slen;
    }
    return cnt;
}

bool np_str_isdigit(const char* s) {
    if (!s || !s[0]) return false;
    for (const char* p = s; *p; ++p) {
        if (!isdigit((unsigned char)*p)) return false;
    }
    return true;
}

bool np_str_isalpha(const char* s) {
    if (!s || !s[0]) return false;
    for (const char* p = s; *p; ++p) {
        if (!isalpha((unsigned char)*p)) return false;
    }
    return true;
}

NpList* np_str_splitlines(const char* s) {
    NpList* out = np_list_new(0);
    if (!s || !s[0]) return out;
    const char* p = s;
    while (*p) {
        const char* start = p;
        while (*p && *p != '\n' && *p != '\r') p++;
        char* line = np_str_dup_range(start, (size_t)(p - start));
        np_list_push(out, (int64_t)(uintptr_t)line);
        if (*p == '\r' && p[1] == '\n') p += 2;
        else if (*p == '\n' || *p == '\r') p += 1;
    }
    return out;
}

char* np_str_upper(const char* s) {
    if (!s) s = "";
    size_t len = strlen(s);
    char* out = (char*)np_alloc((int64_t)(len + 1));
    for (size_t i = 0; i < len; ++i) {
        out[i] = (char)toupper((unsigned char)s[i]);
    }
    out[len] = '\0';
    return out;
}

char* np_str_lower(const char* s) {
    if (!s) s = "";
    size_t len = strlen(s);
    char* out = (char*)np_alloc((int64_t)(len + 1));
    for (size_t i = 0; i < len; ++i) {
        out[i] = (char)tolower((unsigned char)s[i]);
    }
    out[len] = '\0';
    return out;
}

bool np_str_startswith(const char* s, const char* prefix) {
    if (!s) s = "";
    if (!prefix) prefix = "";
    size_t ls = strlen(s);
    size_t lp = strlen(prefix);
    if (lp > ls) return false;
    return memcmp(s, prefix, lp) == 0;
}

bool np_str_endswith(const char* s, const char* suffix) {
    if (!s) s = "";
    if (!suffix) suffix = "";
    size_t ls = strlen(s);
    size_t lf = strlen(suffix);
    if (lf > ls) return false;
    return memcmp(s + (ls - lf), suffix, lf) == 0;
}

int64_t np_str_find(const char* s, const char* sub) {
    if (!s) s = "";
    if (!sub) sub = "";
    const char* hit = strstr(s, sub);
    if (!hit) return -1;
    return (int64_t)(hit - s);
}

int64_t np_str_rfind(const char* s, const char* sub) {
    if (!s) s = "";
    if (!sub) sub = "";
    size_t slen = strlen(s);
    size_t sublen = strlen(sub);
    if (sublen == 0) return (int64_t)slen;
    if (sublen > slen) return -1;
    for (size_t i = slen - sublen + 1; i > 0; --i) {
        if (memcmp(s + (i - 1), sub, sublen) == 0) {
            return (int64_t)(i - 1);
        }
    }
    return -1;
}

char* np_str_replace(const char* s, const char* old_s, const char* new_s) {
    if (!s) s = "";
    if (!old_s) old_s = "";
    if (!new_s) new_s = "";

    size_t ls = strlen(s);
    size_t lold = strlen(old_s);
    size_t lnew = strlen(new_s);

    if (lold == 0) {
        size_t out_len = ls + (ls + 1) * lnew;
        char* out = (char*)np_alloc((int64_t)(out_len + 1));
        char* dst = out;
        for (size_t i = 0; i < ls; ++i) {
            if (lnew > 0) {
                memcpy(dst, new_s, lnew);
                dst += lnew;
            }
            *dst++ = s[i];
        }
        if (lnew > 0) {
            memcpy(dst, new_s, lnew);
            dst += lnew;
        }
        *dst = '\0';
        return out;
    }

    size_t count = 0;
    const char* p = s;
    while ((p = strstr(p, old_s)) != NULL) {
        count++;
        p += lold;
    }

    size_t out_len = ls - count * lold + count * lnew;
    char* out = (char*)np_alloc((int64_t)(out_len + 1));
    char* dst = out;
    p = s;
    const char* hit;
    while ((hit = strstr(p, old_s)) != NULL) {
        size_t chunk = (size_t)(hit - p);
        if (chunk > 0) {
            memcpy(dst, p, chunk);
            dst += chunk;
        }
        if (lnew > 0) {
            memcpy(dst, new_s, lnew);
            dst += lnew;
        }
        p = hit + lold;
    }
    size_t rem = strlen(p);
    if (rem > 0) {
        memcpy(dst, p, rem);
        dst += rem;
    }
    *dst = '\0';
    return out;
}

NpList* np_str_split(const char* s, const char* sep) {
    if (!s) s = "";
    NpList* out = np_list_new(4);

    if (sep == NULL) {
        size_t len = strlen(s);
        size_t i = 0;
        while (i < len) {
            while (i < len && isspace((unsigned char)s[i])) i++;
            if (i >= len) break;
            size_t start = i;
            while (i < len && !isspace((unsigned char)s[i])) i++;
            char* part = np_str_dup_range(s + start, i - start);
            np_list_push(out, (int64_t)(uintptr_t)part);
        }
        return out;
    }

    size_t lsep = strlen(sep);
    if (lsep == 0) {
        np_throw("ValueError: empty separator");
    }

    const char* p = s;
    const char* hit;
    while ((hit = strstr(p, sep)) != NULL) {
        char* part = np_str_dup_range(p, (size_t)(hit - p));
        np_list_push(out, (int64_t)(uintptr_t)part);
        p = hit + lsep;
    }
    char* tail = np_str_dup_range(p, strlen(p));
    np_list_push(out, (int64_t)(uintptr_t)tail);
    return out;
}

char* np_str_join(const char* sep, NpList* parts) {
    if (!sep) sep = "";
    if (!parts || parts->len == 0) {
        return np_str_dup_range("", 0);
    }
    size_t lsep = strlen(sep);
    size_t total = lsep * (size_t)(parts->len - 1);
    for (int64_t i = 0; i < parts->len; ++i) {
        const char* p = (const char*)(uintptr_t)parts->data[i];
        if (p) total += strlen(p);
    }
    char* out = (char*)np_alloc((int64_t)(total + 1));
    char* dst = out;
    for (int64_t i = 0; i < parts->len; ++i) {
        if (i > 0 && lsep > 0) {
            memcpy(dst, sep, lsep);
            dst += lsep;
        }
        const char* p = (const char*)(uintptr_t)parts->data[i];
        if (p) {
            size_t lp = strlen(p);
            if (lp > 0) {
                memcpy(dst, p, lp);
                dst += lp;
            }
        }
    }
    *dst = '\0';
    return out;
}

/* =========================================================================
 * Additional List & Tuple-Pair Helpers
 * ========================================================================= */

void np_list_reverse(NpList* list) {
    if (!list || list->len <= 1) return;
    int64_t i = 0;
    int64_t j = list->len - 1;
    while (i < j) {
        int64_t tmp = list->data[i];
        list->data[i] = list->data[j];
        list->data[j] = tmp;
        i++;
        j--;
    }
}

void np_list_clear(NpList* list) {
    if (!list) return;
    list->len = 0;
}

NpList* np_list_copy(NpList* list) {
    if (!list) return np_list_new(4);
    NpList* out = np_list_new(list->len > 4 ? list->len : 4);
    if (list->len > 0) {
        memcpy(out->data, list->data, (size_t)list->len * sizeof(int64_t));
        out->len = list->len;
    }
    return out;
}

void np_list_extend(NpList* dst, NpList* src) {
    if (!dst || !src || src->len == 0) return;
    int64_t n = src->len; /* snapshot in case dst == src */
    np_list_ensure(dst, dst->len + n);
    memcpy(dst->data + dst->len, src->data, (size_t)n * sizeof(int64_t));
    dst->len += n;
}

NpList* np_list_concat(NpList* a, NpList* b) {
    int64_t la = a ? a->len : 0;
    int64_t lb = b ? b->len : 0;
    NpList* out = np_list_new(la + lb > 4 ? la + lb : 4);
    if (la > 0) {
        memcpy(out->data, a->data, (size_t)la * sizeof(int64_t));
    }
    if (lb > 0) {
        memcpy(out->data + la, b->data, (size_t)lb * sizeof(int64_t));
    }
    out->len = la + lb;
    return out;
}

NpList* np_list_enumerate(NpList* list) {
    if (!list) return np_list_new(4);
    NpList* out = np_list_new(list->len > 4 ? list->len : 4);
    for (int64_t i = 0; i < list->len; ++i) {
        int64_t* pair = (int64_t*)np_alloc(2 * (int64_t)sizeof(int64_t));
        pair[0] = i;
        pair[1] = list->data[i];
        np_list_push(out, (int64_t)(uintptr_t)pair);
    }
    return out;
}

NpList* np_list_zip(NpList* a, NpList* b) {
    if (!a || !b) return np_list_new(4);
    int64_t n = a->len < b->len ? a->len : b->len;
    NpList* out = np_list_new(n > 4 ? n : 4);
    for (int64_t i = 0; i < n; ++i) {
        int64_t* pair = (int64_t*)np_alloc(2 * (int64_t)sizeof(int64_t));
        pair[0] = a->data[i];
        pair[1] = b->data[i];
        np_list_push(out, (int64_t)(uintptr_t)pair);
    }
    return out;
}

/* =========================================================================
 * CLI Args, Console Input, File I/O, and Process Exit
 * ========================================================================= */

static int g_np_argc = 0;
static char** g_np_argv = NULL;

void np_init_args(int argc, char** argv) {
    g_np_argc = argc;
    g_np_argv = argv;
}

NpList* np_args(void) {
    NpList* out = np_list_new(g_np_argc > 4 ? g_np_argc : 4);
    for (int i = 0; i < g_np_argc; ++i) {
        const char* src = (g_np_argv && g_np_argv[i]) ? g_np_argv[i] : "";
        size_t len = strlen(src);
        char* copy = (char*)np_alloc((int64_t)(len + 1));
        memcpy(copy, src, len);
        copy[len] = '\0';
        np_list_push(out, (int64_t)(uintptr_t)copy);
    }
    return out;
}

char* np_input(const char* prompt) {
    if (prompt && prompt[0] != '\0') {
        fputs(prompt, stdout);
        fflush(stdout);
    }
    size_t cap = 128;
    size_t len = 0;
    char* buf = (char*)np_alloc((int64_t)cap);
    int ch;
    while ((ch = fgetc(stdin)) != EOF) {
        if (ch == '\n') break;
        if (len + 2 >= cap) {
            cap *= 2;
            buf = (char*)np_realloc_tracked(buf, (int64_t)cap);
        }
        buf[len++] = (char)ch;
    }
    if (len > 0 && buf[len - 1] == '\r') {
        len--;
    }
    buf[len] = '\0';
    return buf;
}

char* np_read_file(const char* path) {
    if (!path) path = "";
    FILE* f = fopen(path, "rb");
    if (!f) {
        np_throwf("IOError: cannot read file '%s'", path);
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        np_throwf("IOError: cannot seek file '%s'", path);
    }
    long sz = ftell(f);
    if (sz < 0) sz = 0;
    rewind(f);

    char* buf = (char*)np_alloc((int64_t)sz + 1);
    size_t nread = fread(buf, 1, (size_t)sz, f);
    buf[nread] = '\0';
    fclose(f);
    return buf;
}

void np_write_file(const char* path, const char* content) {
    if (!path) path = "";
    if (!content) content = "";
    FILE* f = fopen(path, "wb");
    if (!f) {
        np_throwf("IOError: cannot write file '%s'", path);
    }
    size_t len = strlen(content);
    if (len > 0) {
        size_t written = fwrite(content, 1, len, f);
        if (written != len) {
            fclose(f);
            np_throwf("IOError: failed writing file '%s'", path);
        }
    }
    fclose(f);
}

bool np_file_exists(const char* path) {
    if (!path) return false;
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

void np_exit(int64_t code) {
    exit((int)code);
}

static int np_sort_key_less(int64_t key_kind, int64_t a, int64_t b) {
    if (key_kind == 1) {
        double da = 0.0, db = 0.0;
        memcpy(&da, &a, sizeof(da));
        memcpy(&db, &b, sizeof(db));
        return da < db;
    }
    if (key_kind == 2) {
        const char* sa = (const char*)(uintptr_t)a;
        const char* sb = (const char*)(uintptr_t)b;
        if (!sa) sa = "";
        if (!sb) sb = "";
        return strcmp(sa, sb) < 0;
    }
    return a < b;
}

static void np_merge_sort_pairs(
    int64_t* vals, int64_t* keys,
    int64_t* tmp_vals, int64_t* tmp_keys,
    int64_t left, int64_t right, int64_t key_kind
) {
    if (right - left <= 1) return;
    int64_t mid = left + (right - left) / 2;
    np_merge_sort_pairs(vals, keys, tmp_vals, tmp_keys, left, mid, key_kind);
    np_merge_sort_pairs(vals, keys, tmp_vals, tmp_keys, mid, right, key_kind);

    int64_t i = left;
    int64_t j = mid;
    int64_t k = left;
    while (i < mid && j < right) {
        if (!np_sort_key_less(key_kind, keys[j], keys[i])) {
            tmp_vals[k] = vals[i];
            tmp_keys[k] = keys[i];
            i++;
        } else {
            tmp_vals[k] = vals[j];
            tmp_keys[k] = keys[j];
            j++;
        }
        k++;
    }
    while (i < mid) {
        tmp_vals[k] = vals[i];
        tmp_keys[k] = keys[i];
        i++;
        k++;
    }
    while (j < right) {
        tmp_vals[k] = vals[j];
        tmp_keys[k] = keys[j];
        j++;
        k++;
    }
    for (int64_t idx = left; idx < right; ++idx) {
        vals[idx] = tmp_vals[idx];
        keys[idx] = tmp_keys[idx];
    }
}

void np_list_sort_by_keys(NpList* list, NpList* keys, int64_t key_kind) {
    if (!list || !keys || list->len <= 1 || keys->len < list->len) return;
    int64_t n = list->len;
    int64_t* tmp_vals = (int64_t*)malloc((size_t)n * sizeof(int64_t));
    int64_t* tmp_keys = (int64_t*)malloc((size_t)n * sizeof(int64_t));
    if (!tmp_vals || !tmp_keys) {
        free(tmp_vals);
        free(tmp_keys);
        fprintf(stderr, "NewPy Runtime Error: out of memory sorting list\n");
        exit(1);
    }
    np_merge_sort_pairs(list->data, keys->data, tmp_vals, tmp_keys, 0, n, key_kind);
    free(tmp_vals);
    free(tmp_keys);
}

void np_list_sort_default(NpList* list, int64_t elem_kind) {
    if (!list || list->len <= 1) return;
    int64_t n = list->len;
    int64_t* keys = (int64_t*)malloc((size_t)n * sizeof(int64_t));
    int64_t* tmp_vals = (int64_t*)malloc((size_t)n * sizeof(int64_t));
    int64_t* tmp_keys = (int64_t*)malloc((size_t)n * sizeof(int64_t));
    if (!keys || !tmp_vals || !tmp_keys) {
        free(keys);
        free(tmp_vals);
        free(tmp_keys);
        fprintf(stderr, "NewPy Runtime Error: out of memory sorting list\n");
        exit(1);
    }
    memcpy(keys, list->data, (size_t)n * sizeof(int64_t));
    np_merge_sort_pairs(list->data, keys, tmp_vals, tmp_keys, 0, n, elem_kind);
    free(keys);
    free(tmp_vals);
    free(tmp_keys);
}

/* =========================================================================
 * Dynamic DLL / Shared Library Loader
 * ========================================================================= */

typedef struct NpDllEntry {
    char* name;
    void* handle;
} NpDllEntry;

static NpDllEntry* g_dll_cache = NULL;
static size_t g_dll_cache_len = 0;
static size_t g_dll_cache_cap = 0;

static void* np_dll_open(const char* lib_name) {
    if (!lib_name || !lib_name[0]) {
        np_throw("RuntimeError: empty library name in dynamic load");
    }
    for (size_t i = 0; i < g_dll_cache_len; ++i) {
        if (strcmp(g_dll_cache[i].name, lib_name) == 0) {
            return g_dll_cache[i].handle;
        }
    }

    void* handle = NULL;
#ifdef _WIN32
    HMODULE mod = LoadLibraryA(lib_name);
    handle = (void*)mod;
    if (!handle) {
        DWORD err = GetLastError();
        np_throwf("RuntimeError: failed to load DLL '%s' (Windows error %lu)",
                  lib_name, (unsigned long)err);
    }
#else
    handle = dlopen(lib_name, RTLD_LAZY | RTLD_LOCAL);
    if (!handle) {
        const char* err = dlerror();
        np_throwf("RuntimeError: failed to load shared library '%s': %s",
                  lib_name, err ? err : "unknown error");
    }
#endif

    if (g_dll_cache_len == g_dll_cache_cap) {
        size_t new_cap = g_dll_cache_cap == 0 ? 8 : g_dll_cache_cap * 2;
        NpDllEntry* next = (NpDllEntry*)realloc(g_dll_cache, new_cap * sizeof(NpDllEntry));
        if (!next) {
            fprintf(stderr, "NewPy Runtime Error: out of memory caching DLL handle\n");
            exit(1);
        }
        g_dll_cache = next;
        g_dll_cache_cap = new_cap;
    }
    size_t nlen = strlen(lib_name);
    char* copy = (char*)malloc(nlen + 1);
    if (!copy) {
        fprintf(stderr, "NewPy Runtime Error: out of memory storing DLL name\n");
        exit(1);
    }
    memcpy(copy, lib_name, nlen + 1);
    g_dll_cache[g_dll_cache_len].name = copy;
    g_dll_cache[g_dll_cache_len].handle = handle;
    g_dll_cache_len++;
    return handle;
}

void* np_dll_sym(const char* lib_name, const char* sym_name, const char* fallback_sym) {
    void* handle = np_dll_open(lib_name);
    if (!sym_name) sym_name = "";
    void* sym = NULL;
#ifdef _WIN32
    HMODULE mod = (HMODULE)handle;
    sym = (void*)GetProcAddress(mod, sym_name);
    if (!sym && fallback_sym && fallback_sym[0]) {
        sym = (void*)GetProcAddress(mod, fallback_sym);
    }
    if (!sym) {
        DWORD err = GetLastError();
        np_throwf("RuntimeError: symbol '%s' not found in '%s' (Windows error %lu)",
                  sym_name, lib_name, (unsigned long)err);
    }
#else
    sym = dlsym(handle, sym_name);
    if (!sym && fallback_sym && fallback_sym[0]) {
        sym = dlsym(handle, fallback_sym);
    }
    if (!sym) {
        const char* err = dlerror();
        np_throwf("RuntimeError: symbol '%s' not found in '%s': %s",
                  sym_name, lib_name, err ? err : "unknown error");
    }
#endif
    return sym;
}

/* =========================================================================
 * Standard Library Support (math, sys, os, fs, io, time, random)
 * ========================================================================= */

static void np_normalize_stat_path(const char* raw, char* buf, size_t cap) {
    if (!raw || cap == 0) {
        if (cap > 0) buf[0] = '\0';
        return;
    }
    size_t len = strlen(raw);
    if (len >= cap) len = cap - 1;
    memcpy(buf, raw, len);
    buf[len] = '\0';
#ifdef _WIN32
    while (len > 1 && (buf[len - 1] == '/' || buf[len - 1] == '\\')) {
        if (len == 3 && buf[1] == ':') break;
        buf[--len] = '\0';
    }
#else
    while (len > 1 && buf[len - 1] == '/') {
        buf[--len] = '\0';
    }
#endif
}

/* --- math --- */
double np_math_sin(double x) { return sin(x); }
double np_math_cos(double x) { return cos(x); }
double np_math_tan(double x) { return tan(x); }
double np_math_asin(double x) { return asin(x); }
double np_math_acos(double x) { return acos(x); }
double np_math_atan(double x) { return atan(x); }
double np_math_atan2(double y, double x) { return atan2(y, x); }
double np_math_exp(double x) { return exp(x); }
double np_math_log(double x) { return log(x); }
double np_math_log2(double x) { return log2(x); }
double np_math_log10(double x) { return log10(x); }
double np_math_floor(double x) { return floor(x); }
double np_math_ceil(double x) { return ceil(x); }
double np_math_round(double x) { return round(x); }
double np_math_trunc(double x) { return trunc(x); }
double np_math_pow(double x, double y) { return pow(x, y); }
double np_math_hypot(double x, double y) { return hypot(x, y); }
double np_math_fabs(double x) { return fabs(x); }
bool np_math_isnan(double x) { return isnan(x) != 0; }
bool np_math_isinf(double x) { return isinf(x) != 0; }

double np_math_inf(void) {
#ifdef INFINITY
    return (double)INFINITY;
#else
    return HUGE_VAL;
#endif
}

double np_math_nan(void) {
    volatile double z = 0.0;
    return z / z;
}

/* --- sys --- */
char* np_sys_platform(void) {
#ifdef _WIN32
    return np_strdup_gc("windows");
#elif defined(__APPLE__)
    return np_strdup_gc("macos");
#else
    return np_strdup_gc("linux");
#endif
}

char* np_sys_exe_path(void) {
#ifdef _WIN32
    wchar_t wbuf[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(NULL, wbuf, (DWORD)(sizeof(wbuf) / sizeof(wbuf[0])));
    if (n == 0) return np_strdup_gc("");
    int u8len = WideCharToMultiByte(CP_UTF8, 0, wbuf, (int)n, NULL, 0, NULL, NULL);
    if (u8len <= 0) return np_strdup_gc("");
    char* out = (char*)np_alloc((int64_t)u8len + 1);
    WideCharToMultiByte(CP_UTF8, 0, wbuf, (int)n, out, u8len, NULL, NULL);
    out[u8len] = '\0';
    return out;
#elif defined(__APPLE__)
    char buf[4096];
    uint32_t sz = (uint32_t)sizeof(buf);
    extern int _NSGetExecutablePath(char*, uint32_t*);
    if (_NSGetExecutablePath(buf, &sz) == 0) return np_strdup_gc(buf);
    return np_strdup_gc("");
#else
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) { buf[n] = '\0'; return np_strdup_gc(buf); }
    return np_strdup_gc("");
#endif
}

char* np_sys_arch(void) {
#if defined(_M_X64) || defined(__x86_64__)
    return np_strdup_gc("x86_64");
#elif defined(_M_ARM64) || defined(__aarch64__)
    return np_strdup_gc("aarch64");
#elif defined(__i386__) || defined(_M_IX86)
    return np_strdup_gc("x86");
#else
    return np_strdup_gc("unknown");
#endif
}

/* --- os --- */
bool np_os_has_env(const char* name) {
    if (!name || !name[0]) return false;
    return getenv(name) != NULL;
}

char* np_os_getenv(const char* name) {
    if (!name || !name[0]) return np_strdup_gc("");
    const char* v = getenv(name);
    return np_strdup_gc(v ? v : "");
}

bool np_os_setenv(const char* name, const char* value) {
    if (!name || !name[0]) return false;
    if (!value) value = "";
#ifdef _WIN32
    return _putenv_s(name, value) == 0;
#else
    return setenv(name, value, 1) == 0;
#endif
}

char* np_os_getcwd(void) {
    char buf[4096];
#ifdef _WIN32
    if (!_getcwd(buf, (int)sizeof(buf))) {
        return np_strdup_gc("");
    }
#else
    if (!getcwd(buf, sizeof(buf))) {
        return np_strdup_gc("");
    }
#endif
    return np_strdup_gc(buf);
}

bool np_os_chdir(const char* dir) {
    if (!dir || !dir[0]) return false;
#ifdef _WIN32
    return _chdir(dir) == 0;
#else
    return chdir(dir) == 0;
#endif
}

int64_t np_os_system(const char* cmd) {
    if (!cmd) cmd = "";
    return (int64_t)system(cmd);
}

int64_t np_os_pid(void) {
#ifdef _WIN32
    return (int64_t)_getpid();
#else
    return (int64_t)getpid();
#endif
}

int64_t np_os_cpu_count(void) {
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return si.dwNumberOfProcessors > 0 ? (int64_t)si.dwNumberOfProcessors : 1;
#else
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? (int64_t)n : 1;
#endif
}

/* --- fs --- */
void np_fs_append_file(const char* path, const char* content) {
    if (!path) path = "";
    if (!content) content = "";
    FILE* f = fopen(path, "ab");
    if (!f) {
        np_throwf("IOError: cannot append file '%s'", path);
    }
    size_t len = strlen(content);
    if (len > 0) {
        size_t written = fwrite(content, 1, len, f);
        if (written != len) {
            fclose(f);
            np_throwf("IOError: failed appending file '%s'", path);
        }
    }
    fclose(f);
}

bool np_fs_exists(const char* path) {
    char buf[4096];
    np_normalize_stat_path(path, buf, sizeof(buf));
    if (!buf[0]) return false;
#ifdef _WIN32
    struct _stat64 st;
    return _stat64(buf, &st) == 0;
#else
    struct stat st;
    return stat(buf, &st) == 0;
#endif
}

bool np_fs_is_file(const char* path) {
    char buf[4096];
    np_normalize_stat_path(path, buf, sizeof(buf));
    if (!buf[0]) return false;
#ifdef _WIN32
    struct _stat64 st;
    if (_stat64(buf, &st) != 0) return false;
    return (st.st_mode & _S_IFREG) != 0;
#else
    struct stat st;
    if (stat(buf, &st) != 0) return false;
    return S_ISREG(st.st_mode);
#endif
}

bool np_fs_is_dir(const char* path) {
    char buf[4096];
    np_normalize_stat_path(path, buf, sizeof(buf));
    if (!buf[0]) return false;
#ifdef _WIN32
    struct _stat64 st;
    if (_stat64(buf, &st) != 0) return false;
    return (st.st_mode & _S_IFDIR) != 0;
#else
    struct stat st;
    if (stat(buf, &st) != 0) return false;
    return S_ISDIR(st.st_mode);
#endif
}

int64_t np_fs_file_size(const char* path) {
    char buf[4096];
    np_normalize_stat_path(path, buf, sizeof(buf));
    if (!buf[0]) return -1;
#ifdef _WIN32
    struct _stat64 st;
    if (_stat64(buf, &st) != 0 || (st.st_mode & _S_IFREG) == 0) return -1;
    return (int64_t)st.st_size;
#else
    struct stat st;
    if (stat(buf, &st) != 0 || !S_ISREG(st.st_mode)) return -1;
    return (int64_t)st.st_size;
#endif
}

bool np_fs_mkdir(const char* path) {
    char buf[4096];
    np_normalize_stat_path(path, buf, sizeof(buf));
    if (!buf[0]) return false;
#ifdef _WIN32
    return _mkdir(buf) == 0;
#else
    return mkdir(buf, 0755) == 0;
#endif
}

bool np_fs_mkdir_all(const char* path) {
    if (!path || !path[0]) return false;
    char buf[4096];
    np_normalize_stat_path(path, buf, sizeof(buf));
    if (!buf[0]) return false;
    if (np_fs_is_dir(buf)) return true;

    size_t len = strlen(buf);
    for (size_t i = 1; i < len; ++i) {
        if (buf[i] == '/' || buf[i] == '\\') {
#ifdef _WIN32
            if (i == 2 && buf[1] == ':') continue;
#endif
            char saved = buf[i];
            buf[i] = '\0';
            if (buf[0] && !np_fs_is_dir(buf)) {
#ifdef _WIN32
                if (_mkdir(buf) != 0 && !np_fs_is_dir(buf)) return false;
#else
                if (mkdir(buf, 0755) != 0 && !np_fs_is_dir(buf)) return false;
#endif
            }
            buf[i] = saved;
        }
    }
    if (np_fs_is_dir(buf)) return true;
#ifdef _WIN32
    return _mkdir(buf) == 0 || np_fs_is_dir(buf);
#else
    return mkdir(buf, 0755) == 0 || np_fs_is_dir(buf);
#endif
}

bool np_fs_remove(const char* path) {
    if (!path || !path[0]) return false;
    return remove(path) == 0;
}

bool np_fs_rmdir(const char* path) {
    char buf[4096];
    np_normalize_stat_path(path, buf, sizeof(buf));
    if (!buf[0]) return false;
#ifdef _WIN32
    return _rmdir(buf) == 0;
#else
    return rmdir(buf) == 0;
#endif
}

bool np_fs_rename(const char* src, const char* dst) {
    if (!src || !dst) return false;
    return rename(src, dst) == 0;
}

bool np_fs_copy_file(const char* src, const char* dst) {
    if (!src || !dst) return false;
    FILE* in = fopen(src, "rb");
    if (!in) return false;
    FILE* out = fopen(dst, "wb");
    if (!out) {
        fclose(in);
        return false;
    }
    char buf[8192];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            ok = false;
            break;
        }
    }
    if (ferror(in)) ok = false;
    fclose(in);
    if (fclose(out) != 0) ok = false;
    return ok;
}

typedef struct NpDirList {
    char** items;
    int64_t len;
    int64_t cap;
} NpDirList;

static int np_cstr_cmp(const void* a, const void* b) {
    const char* sa = *(const char* const*)a;
    const char* sb = *(const char* const*)b;
    return strcmp(sa, sb);
}

static void np_dirlist_push(NpDirList* dl, const char* name) {
    if (dl->len == dl->cap) {
        int64_t ncap = dl->cap == 0 ? 16 : dl->cap * 2;
        char** next = (char**)realloc(dl->items, (size_t)ncap * sizeof(char*));
        if (!next) return;
        dl->items = next;
        dl->cap = ncap;
    }
    size_t nlen = strlen(name);
    char* copy = (char*)malloc(nlen + 1);
    if (!copy) return;
    memcpy(copy, name, nlen + 1);
    dl->items[dl->len++] = copy;
}

void* np_fs_listdir_open(const char* path) {
    if (!path || !path[0]) path = ".";
    if (!np_fs_is_dir(path)) return NULL;

    NpDirList* dl = (NpDirList*)calloc(1, sizeof(NpDirList));
    if (!dl) return NULL;

#ifdef _WIN32
    char pattern[4096];
    np_normalize_stat_path(path, pattern, sizeof(pattern) - 3);
    size_t plen = strlen(pattern);
    if (plen > 0 && pattern[plen - 1] != '\\' && pattern[plen - 1] != '/') {
        pattern[plen++] = '\\';
    }
    pattern[plen++] = '*';
    pattern[plen] = '\0';

    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (strcmp(fd.cFileName, ".") != 0 && strcmp(fd.cFileName, "..") != 0) {
                np_dirlist_push(dl, fd.cFileName);
            }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    DIR* d = opendir(path);
    if (d) {
        struct dirent* ent;
        while ((ent = readdir(d)) != NULL) {
            if (strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0) {
                np_dirlist_push(dl, ent->d_name);
            }
        }
        closedir(d);
    }
#endif

    if (dl->len > 1) {
        qsort(dl->items, (size_t)dl->len, sizeof(char*), np_cstr_cmp);
    }
    return dl;
}

int64_t np_fs_listdir_len(void* h) {
    NpDirList* dl = (NpDirList*)h;
    return dl ? dl->len : 0;
}

char* np_fs_listdir_get(void* h, int64_t idx) {
    NpDirList* dl = (NpDirList*)h;
    if (!dl || idx < 0 || idx >= dl->len) return np_strdup_gc("");
    return np_strdup_gc(dl->items[idx]);
}

void np_fs_listdir_close(void* h) {
    NpDirList* dl = (NpDirList*)h;
    if (!dl) return;
    for (int64_t i = 0; i < dl->len; ++i) {
        free(dl->items[i]);
    }
    free(dl->items);
    free(dl);
}

/* --- io --- */
void np_io_write_stdout(const char* s) {
    if (s) fputs(s, stdout);
}

void np_io_write_stderr(const char* s) {
    if (s) fputs(s, stderr);
}

void np_io_flush_stdout(void) {
    fflush(stdout);
}

void np_io_flush_stderr(void) {
    fflush(stderr);
}

char* np_io_read_all_stdin(void) {
    size_t cap = 256;
    size_t len = 0;
    char* buf = (char*)np_alloc((int64_t)cap);
    int ch;
    while ((ch = fgetc(stdin)) != EOF) {
        if (len + 2 >= cap) {
            cap *= 2;
            buf = (char*)np_realloc_tracked(buf, (int64_t)cap);
        }
        buf[len++] = (char)ch;
    }
    buf[len] = '\0';
    return buf;
}

/* --- time --- */
int64_t np_time_now_ms(void) {
#ifdef _WIN32
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER uli;
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    uint64_t ticks = uli.QuadPart;
    const uint64_t epoch_offset = 116444736000000000ULL;
    if (ticks < epoch_offset) return 0;
    return (int64_t)((ticks - epoch_offset) / 10000ULL);
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000L);
#endif
}

int64_t np_time_monotonic_ms(void) {
#ifdef _WIN32
    return (int64_t)GetTickCount64();
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000L);
#endif
}

void np_time_sleep_ms(int64_t ms) {
    if (ms <= 0) return;
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec req;
    req.tv_sec = (time_t)(ms / 1000);
    req.tv_nsec = (long)((ms % 1000) * 1000000L);
    nanosleep(&req, NULL);
#endif
}

/* --- random (SplitMix64 + xorshift64*) --- */
static uint64_t g_rand_state = 0x9E3779B97F4A7C15ULL;

static uint64_t np_rand_splitmix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

static uint64_t np_rand_next_u64(void) {
    uint64_t x = g_rand_state;
    if (x == 0) x = 0x9E3779B97F4A7C15ULL;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    g_rand_state = x;
    return x * 0x2545F4914F6CDD1DULL;
}

void np_rand_seed(int64_t seed) {
    uint64_t s = np_rand_splitmix64((uint64_t)seed);
    g_rand_state = (s == 0) ? 0x9E3779B97F4A7C15ULL : s;
}

int64_t np_rand_int(int64_t lo, int64_t hi) {
    if (lo > hi) {
        int64_t tmp = lo;
        lo = hi;
        hi = tmp;
    }
    uint64_t span = (uint64_t)hi - (uint64_t)lo + 1ULL;
    if (span == 0) return (int64_t)np_rand_next_u64();
    uint64_t r = np_rand_next_u64() % span;
    return (int64_t)((uint64_t)lo + r);
}

double np_rand_float(void) {
    uint64_t r = np_rand_next_u64() >> 11; /* top 53 bits */
    return (double)r * (1.0 / 9007199254740992.0);
}

/* =========================================================================
 * NpBytes (mutable GC-managed byte buffer)
 * ========================================================================= */

typedef struct NpBytes {
    uint8_t* data;
    int64_t len;
    int64_t cap;
} NpBytes;

NpBytes* np_bytes_new(int64_t size) {
    if (size < 0) {
        np_throwf("ValueError: negative bytes size (%lld)", (long long)size);
    }
    int64_t cap = size > 0 ? size : 4;
    NpBytes* b = (NpBytes*)np_alloc((int64_t)sizeof(NpBytes));
    b->data = (uint8_t*)np_alloc(cap + 1);
    b->len = size;
    b->cap = cap;
    return b;
}

NpBytes* np_bytes_from_raw(const uint8_t* raw, int64_t len) {
    if (len < 0) len = 0;
    NpBytes* b = np_bytes_new(len);
    if (raw && len > 0) {
        memcpy(b->data, raw, (size_t)len);
    }
    b->data[len] = '\0';
    return b;
}

NpBytes* np_bytes_from_str(const char* s) {
    if (!s) s = "";
    size_t len = strlen(s);
    return np_bytes_from_raw((const uint8_t*)s, (int64_t)len);
}

NpBytes* np_bytes_from_list(NpList* list) {
    int64_t n = list ? list->len : 0;
    NpBytes* b = np_bytes_new(n);
    for (int64_t i = 0; i < n; ++i) {
        int64_t v = list->data[i];
        if (v < 0 || v > 255) {
            np_throwf("ValueError: byte must be in range(0, 256), got %lld", (long long)v);
        }
        b->data[i] = (uint8_t)v;
    }
    b->data[n] = '\0';
    return b;
}

char* np_bytes_to_str(NpBytes* b) {
    if (!b || b->len <= 0) return np_strdup_gc("");
    char* out = (char*)np_alloc(b->len + 1);
    memcpy(out, b->data, (size_t)b->len);
    out[b->len] = '\0';
    return out;
}

char* np_bytes_to_hex(NpBytes* b) {
    static const char hex[] = "0123456789abcdef";
    int64_t n = b ? b->len : 0;
    char* out = (char*)np_alloc(n * 2 + 1);
    for (int64_t i = 0; i < n; ++i) {
        uint8_t byte = b->data[i];
        out[i * 2] = hex[(byte >> 4) & 0xF];
        out[i * 2 + 1] = hex[byte & 0xF];
    }
    out[n * 2] = '\0';
    return out;
}

static int np_hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

NpBytes* np_bytes_from_hex(const char* hex) {
    if (!hex) hex = "";
    size_t len = strlen(hex);
    if (len % 2 != 0) {
        np_throw("ValueError: bytes_from_hex() requires an even-length hex string");
    }
    int64_t n = (int64_t)(len / 2);
    NpBytes* b = np_bytes_new(n);
    for (int64_t i = 0; i < n; ++i) {
        int hi = np_hex_digit(hex[i * 2]);
        int lo = np_hex_digit(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            np_throw("ValueError: invalid hex character in bytes_from_hex()");
        }
        b->data[i] = (uint8_t)((hi << 4) | lo);
    }
    b->data[n] = '\0';
    return b;
}

char* np_bytes_to_repr(NpBytes* b) {
    static const char hex[] = "0123456789abcdef";
    int64_t n = b ? b->len : 0;
    /* Worst case 4 chars per byte (\xHH) + b"" + NUL */
    char* out = (char*)np_alloc(n * 4 + 4);
    size_t pos = 0;
    out[pos++] = 'b';
    out[pos++] = '"';
    for (int64_t i = 0; i < n; ++i) {
        uint8_t ch = b->data[i];
        if (ch == '\n') { out[pos++] = '\\'; out[pos++] = 'n'; }
        else if (ch == '\r') { out[pos++] = '\\'; out[pos++] = 'r'; }
        else if (ch == '\t') { out[pos++] = '\\'; out[pos++] = 't'; }
        else if (ch == '\\') { out[pos++] = '\\'; out[pos++] = '\\'; }
        else if (ch == '"') { out[pos++] = '\\'; out[pos++] = '"'; }
        else if (ch >= 0x20 && ch < 0x7F) { out[pos++] = (char)ch; }
        else {
            out[pos++] = '\\';
            out[pos++] = 'x';
            out[pos++] = hex[(ch >> 4) & 0xF];
            out[pos++] = hex[ch & 0xF];
        }
    }
    out[pos++] = '"';
    out[pos] = '\0';
    return out;
}

int64_t np_bytes_len(NpBytes* b) {
    return b ? b->len : 0;
}

int64_t np_bytes_get(NpBytes* b, int64_t idx) {
    if (!b) {
        np_throw("RuntimeError: null bytes access");
    }
    if (idx < 0) idx += b->len;
    if (idx < 0 || idx >= b->len) {
        np_throwf("IndexError: bytes index %lld out of range (len=%lld)",
                  (long long)idx, (long long)b->len);
    }
    return (int64_t)b->data[idx];
}

void np_bytes_set(NpBytes* b, int64_t idx, int64_t val) {
    if (!b) {
        np_throw("RuntimeError: null bytes assignment");
    }
    if (val < 0 || val > 255) {
        np_throwf("ValueError: byte must be in range(0, 256), got %lld", (long long)val);
    }
    if (idx < 0) idx += b->len;
    if (idx < 0 || idx >= b->len) {
        np_throwf("IndexError: bytes assignment index %lld out of range (len=%lld)",
                  (long long)idx, (long long)b->len);
    }
    b->data[idx] = (uint8_t)val;
}

static void np_bytes_ensure(NpBytes* b, int64_t need) {
    if (need <= b->cap) return;
    int64_t ncap = b->cap == 0 ? 16 : b->cap;
    while (ncap < need) ncap *= 2;
    uint8_t* nd = (uint8_t*)np_alloc(ncap + 1);
    if (b->len > 0 && b->data) {
        memcpy(nd, b->data, (size_t)b->len);
    }
    nd[b->len] = '\0';
    b->data = nd;
    b->cap = ncap;
}

void np_bytes_push(NpBytes* b, int64_t val) {
    if (!b) {
        np_throw("RuntimeError: null bytes append");
    }
    if (val < 0 || val > 255) {
        np_throwf("ValueError: byte must be in range(0, 256), got %lld", (long long)val);
    }
    np_bytes_ensure(b, b->len + 1);
    b->data[b->len++] = (uint8_t)val;
    b->data[b->len] = '\0';
}

void np_bytes_extend(NpBytes* dst, NpBytes* src) {
    if (!dst || !src || src->len <= 0) return;
    int64_t slen = src->len;
    uint8_t* tmp = NULL;
    const uint8_t* ptr = src->data;
    if (dst == src) {
        tmp = (uint8_t*)malloc((size_t)slen);
        if (!tmp) return;
        memcpy(tmp, src->data, (size_t)slen);
        ptr = tmp;
    }
    np_bytes_ensure(dst, dst->len + slen);
    memcpy(dst->data + dst->len, ptr, (size_t)slen);
    dst->len += slen;
    dst->data[dst->len] = '\0';
    if (tmp) free(tmp);
}

NpBytes* np_bytes_concat(NpBytes* a, NpBytes* b) {
    int64_t la = a ? a->len : 0;
    int64_t lb = b ? b->len : 0;
    NpBytes* out = np_bytes_new(la + lb);
    if (a && la > 0) memcpy(out->data, a->data, (size_t)la);
    if (b && lb > 0) memcpy(out->data + la, b->data, (size_t)lb);
    out->data[la + lb] = '\0';
    return out;
}

NpBytes* np_bytes_slice(
    NpBytes* b,
    int64_t has_start, int64_t start,
    int64_t has_stop, int64_t stop,
    int64_t step
) {
    int64_t len = b ? b->len : 0;
    int64_t s = 0, count = 0;
    np_normalize_slice(len, has_start, start, has_stop, stop, step, &s, &count);
    NpBytes* out = np_bytes_new(count);
    for (int64_t i = 0; i < count; ++i) {
        out->data[i] = b->data[s + i * step];
    }
    out->data[count] = '\0';
    return out;
}

bool np_bytes_eq(NpBytes* a, NpBytes* b) {
    if (a == b) return true;
    int64_t la = a ? a->len : 0;
    int64_t lb = b ? b->len : 0;
    if (la != lb) return false;
    if (la == 0) return true;
    return memcmp(a->data, b->data, (size_t)la) == 0;
}

bool np_bytes_contains_byte(NpBytes* b, int64_t val) {
    if (!b || b->len <= 0 || val < 0 || val > 255) return false;
    return memchr(b->data, (int)val, (size_t)b->len) != NULL;
}

bool np_bytes_contains_bytes(NpBytes* hay, NpBytes* needle) {
    if (!hay) return false;
    if (!needle || needle->len == 0) return true;
    if (needle->len > hay->len) return false;
    int64_t limit = hay->len - needle->len;
    for (int64_t i = 0; i <= limit; ++i) {
        if (memcmp(hay->data + i, needle->data, (size_t)needle->len) == 0) {
            return true;
        }
    }
    return false;
}

void* np_bytes_ptr(NpBytes* b) {
    return (b && b->data) ? (void*)b->data : NULL;
}

/* =========================================================================
 * Binary File I/O, chr/ord, and Subprocess Capture
 * ========================================================================= */

void np_fs_read_into(const char* path, void* dst, int64_t nbytes) {
    if (!path) path = "";
    FILE* f = fopen(path, "rb");
    if (!f) {
        np_throwf("IOError: cannot read binary file '%s'", path);
    }
    if (nbytes > 0 && dst) {
        size_t got = fread(dst, 1, (size_t)nbytes, f);
        if ((int64_t)got != nbytes) {
            fclose(f);
            np_throwf("IOError: failed reading %lld bytes from '%s'", (long long)nbytes, path);
        }
    }
    fclose(f);
}

void np_fs_write_raw(const char* path, const void* src, int64_t nbytes) {
    if (!path) path = "";
    FILE* f = fopen(path, "wb");
    if (!f) {
        np_throwf("IOError: cannot write binary file '%s'", path);
    }
    if (nbytes > 0 && src) {
        size_t put = fwrite(src, 1, (size_t)nbytes, f);
        if ((int64_t)put != nbytes) {
            fclose(f);
            np_throwf("IOError: failed writing %lld bytes to '%s'", (long long)nbytes, path);
        }
    }
    fclose(f);
}

typedef struct NpFileStream {
    FILE* fp;
    int eof;
} NpFileStream;

void* np_file_open(const char* path, const char* mode) {
    if (!path) path = "";
    if (!mode || !mode[0]) mode = "r";
    FILE* f = fopen(path, mode);
    if (!f) {
        np_throwf("IOError: cannot open file '%s' with mode '%s'", path, mode);
    }
    NpFileStream* s = (NpFileStream*)calloc(1, sizeof(NpFileStream));
    if (!s) {
        fclose(f);
        np_throw("IOError: out of memory opening file");
    }
    s->fp = f;
    s->eof = 0;
    return (void*)s;
}

char* np_file_read_line(void* h) {
    NpFileStream* s = (NpFileStream*)h;
    if (!s || !s->fp) {
        if (s) s->eof = 1;
        return np_strdup_gc("");
    }
    size_t cap = 128;
    size_t len = 0;
    char* buf = (char*)malloc(cap);
    if (!buf) {
        s->eof = 1;
        return np_strdup_gc("");
    }
    int ch = fgetc(s->fp);
    if (ch == EOF) {
        free(buf);
        s->eof = 1;
        return np_strdup_gc("");
    }
    while (ch != EOF && ch != '\n') {
        if (len + 1 >= cap) {
            cap *= 2;
            char* nb = (char*)realloc(buf, cap);
            if (!nb) {
                free(buf);
                s->eof = 1;
                return np_strdup_gc("");
            }
            buf = nb;
        }
        buf[len++] = (char)ch;
        ch = fgetc(s->fp);
    }
    if (len > 0 && buf[len - 1] == '\r') {
        len--;
    }
    buf[len] = '\0';
    char* out = np_strdup_gc(buf);
    free(buf);
    s->eof = 0;
    return out;
}

bool np_file_eof(void* h) {
    NpFileStream* s = (NpFileStream*)h;
    return (!s || s->eof != 0);
}

void np_file_write(void* h, const char* text) {
    NpFileStream* s = (NpFileStream*)h;
    if (!s || !s->fp || !text) return;
    size_t n = strlen(text);
    if (n > 0) {
        fwrite(text, 1, n, s->fp);
    }
}

void np_file_flush(void* h) {
    NpFileStream* s = (NpFileStream*)h;
    if (s && s->fp) fflush(s->fp);
}

void np_file_close(void* h) {
    NpFileStream* s = (NpFileStream*)h;
    if (!s) return;
    if (s->fp) {
        fclose(s->fp);
        s->fp = NULL;
    }
    free(s);
}

char* np_chr(int64_t code) {
    if (code < 0 || code > 0x10FFFF) {
        np_throwf("ValueError: chr() arg %lld not in range(0x110000)", (long long)code);
    }
    char* out = (char*)np_alloc(5);
    if (code < 0x80) {
        out[0] = (char)code;
        out[1] = '\0';
    } else if (code < 0x800) {
        out[0] = (char)(0xC0 | (code >> 6));
        out[1] = (char)(0x80 | (code & 0x3F));
        out[2] = '\0';
    } else if (code < 0x10000) {
        out[0] = (char)(0xE0 | (code >> 12));
        out[1] = (char)(0x80 | ((code >> 6) & 0x3F));
        out[2] = (char)(0x80 | (code & 0x3F));
        out[3] = '\0';
    } else {
        out[0] = (char)(0xF0 | (code >> 18));
        out[1] = (char)(0x80 | ((code >> 12) & 0x3F));
        out[2] = (char)(0x80 | ((code >> 6) & 0x3F));
        out[3] = (char)(0x80 | (code & 0x3F));
        out[4] = '\0';
    }
    return out;
}

int64_t np_ord(const char* s) {
    if (!s || s[0] == '\0') {
        np_throw("TypeError: ord() expected a character, got empty string");
    }
    const unsigned char* u = (const unsigned char*)s;
    int64_t cp = 0;
    size_t clen = 0;
    if (u[0] < 0x80) {
        cp = u[0];
        clen = 1;
    } else if ((u[0] & 0xE0) == 0xC0 && (u[1] & 0xC0) == 0x80) {
        cp = ((int64_t)(u[0] & 0x1F) << 6) | (u[1] & 0x3F);
        clen = 2;
    } else if ((u[0] & 0xF0) == 0xE0 && (u[1] & 0xC0) == 0x80 && (u[2] & 0xC0) == 0x80) {
        cp = ((int64_t)(u[0] & 0x0F) << 12) | ((int64_t)(u[1] & 0x3F) << 6) | (u[2] & 0x3F);
        clen = 3;
    } else if ((u[0] & 0xF8) == 0xF0 && (u[1] & 0xC0) == 0x80 && (u[2] & 0xC0) == 0x80 && (u[3] & 0xC0) == 0x80) {
        cp = ((int64_t)(u[0] & 0x07) << 18) | ((int64_t)(u[1] & 0x3F) << 12) |
             ((int64_t)(u[2] & 0x3F) << 6) | (u[3] & 0x3F);
        clen = 4;
    } else {
        np_throw("ValueError: invalid UTF-8 sequence passed to ord()");
    }
    if (s[clen] != '\0') {
        np_throw("TypeError: ord() expected a single character, got longer string");
    }
    return cp;
}

typedef struct NpCaptureResult {
    int64_t exit_code;
    char* output;
} NpCaptureResult;

void* np_os_capture_run(const char* cmd) {
    if (!cmd) cmd = "";
#ifdef _WIN32
    FILE* pipe = _popen(cmd, "r");
#else
    FILE* pipe = popen(cmd, "r");
#endif
    if (!pipe) {
        np_throwf("IOError: failed executing command '%s'", cmd);
    }
    size_t cap = 512;
    size_t len = 0;
    char* buf = (char*)malloc(cap);
    if (!buf) {
#ifdef _WIN32
        _pclose(pipe);
#else
        pclose(pipe);
#endif
        fprintf(stderr, "NewPy Runtime Error: out of memory reading process output\n");
        exit(1);
    }
    char chunk[512];
    size_t n;
    while ((n = fread(chunk, 1, sizeof(chunk), pipe)) > 0) {
        if (len + n + 1 > cap) {
            while (len + n + 1 > cap) cap *= 2;
            char* nb = (char*)realloc(buf, cap);
            if (!nb) {
                free(buf);
#ifdef _WIN32
                _pclose(pipe);
#else
                pclose(pipe);
#endif
                fprintf(stderr, "NewPy Runtime Error: out of memory growing capture buffer\n");
                exit(1);
            }
            buf = nb;
        }
        memcpy(buf + len, chunk, n);
        len += n;
    }
    buf[len] = '\0';
#ifdef _WIN32
    int status = _pclose(pipe);
    int64_t code = (int64_t)status;
#else
    int status = pclose(pipe);
    int64_t code = WIFEXITED(status) ? (int64_t)WEXITSTATUS(status) : (int64_t)status;
#endif
    NpCaptureResult* res = (NpCaptureResult*)malloc(sizeof(NpCaptureResult));
    if (!res) {
        free(buf);
        fprintf(stderr, "NewPy Runtime Error: out of memory storing capture result\n");
        exit(1);
    }
    res->exit_code = code;
    res->output = buf;
    return res;
}

int64_t np_os_capture_code(void* h) {
    NpCaptureResult* res = (NpCaptureResult*)h;
    return res ? res->exit_code : -1;
}

char* np_os_capture_output(void* h) {
    NpCaptureResult* res = (NpCaptureResult*)h;
    return (res && res->output) ? np_strdup_gc(res->output) : np_strdup_gc("");
}

void np_os_capture_close(void* h) {
    NpCaptureResult* res = (NpCaptureResult*)h;
    if (!res) return;
    free(res->output);
    free(res);
}


/* =========================================================================
 * Milestone 11: Networking (TCP, UDP, DNS) & HTTP Client
 * ========================================================================= */

#ifdef _WIN32
typedef SOCKET np_sock_t;
typedef int np_socklen_t;
#define NP_INVALID_SOCK INVALID_SOCKET
#else
typedef int np_sock_t;
typedef socklen_t np_socklen_t;
#define NP_INVALID_SOCK (-1)
#endif

static int g_np_net_initialized = 0;

static void np_net_ensure_init(void) {
    if (g_np_net_initialized) return;
#ifdef _WIN32
    WSADATA wsa;
    int rc = WSAStartup(MAKEWORD(2, 2), &wsa);
    if (rc != 0) {
        np_throwf("NetError: WSAStartup failed with error %d", rc);
    }
#else
    signal(SIGPIPE, SIG_IGN);
#endif
    g_np_net_initialized = 1;
}

static int np_net_last_err(void) {
#ifdef _WIN32
    return WSAGetLastError();
#else
    return errno;
#endif
}

static void np_close_raw_sock(np_sock_t s) {
    if (s == NP_INVALID_SOCK) return;
#ifdef _WIN32
    closesocket(s);
#else
    close(s);
#endif
}

static int64_t np_sock_to_fd(np_sock_t s) {
    if (s == NP_INVALID_SOCK) return -1;
    return (int64_t)(uintptr_t)s;
}

static np_sock_t np_fd_to_sock(int64_t fd) {
    if (fd < 0) return NP_INVALID_SOCK;
    return (np_sock_t)(uintptr_t)fd;
}

static np_sock_t np_require_sock(int64_t fd, const char* op) {
    np_net_ensure_init();
    if (fd < 0) {
        np_throwf("NetError: %s on closed socket", op ? op : "operation");
    }
    return np_fd_to_sock(fd);
}

static int np_set_sock_blocking(np_sock_t s, bool blocking) {
#ifdef _WIN32
    u_long mode = blocking ? 0UL : 1UL;
    return ioctlsocket(s, FIONBIO, &mode) == 0 ? 0 : -1;
#else
    int flags = fcntl(s, F_GETFL, 0);
    if (flags < 0) return -1;
    if (blocking) {
        flags &= ~O_NONBLOCK;
    } else {
        flags |= O_NONBLOCK;
    }
    return fcntl(s, F_SETFL, flags) == 0 ? 0 : -1;
#endif
}

static bool np_err_is_wouldblock(int err) {
#ifdef _WIN32
    return err == WSAEWOULDBLOCK || err == WSAEINPROGRESS || err == WSAEALREADY;
#else
    return err == EINPROGRESS || err == EWOULDBLOCK || err == EAGAIN;
#endif
}

static bool np_err_is_timeout(int err) {
#ifdef _WIN32
    return err == WSAETIMEDOUT;
#else
    return err == EAGAIN || err == EWOULDBLOCK || err == ETIMEDOUT;
#endif
}

static void np_sockaddr_to_host_port(
    const struct sockaddr_storage* ss,
    char* host_out,
    size_t host_cap,
    int64_t* port_out
) {
    if (host_out && host_cap > 0) host_out[0] = '\0';
    if (port_out) *port_out = 0;
    if (!ss) return;

    if (ss->ss_family == AF_INET) {
        const struct sockaddr_in* in4 = (const struct sockaddr_in*)ss;
        if (host_out && host_cap > 0) {
            inet_ntop(AF_INET, (void*)&in4->sin_addr, host_out, (np_socklen_t)host_cap);
        }
        if (port_out) *port_out = (int64_t)ntohs(in4->sin_port);
    } else if (ss->ss_family == AF_INET6) {
        const struct sockaddr_in6* in6 = (const struct sockaddr_in6*)ss;
        if (host_out && host_cap > 0) {
            inet_ntop(AF_INET6, (void*)&in6->sin6_addr, host_out, (np_socklen_t)host_cap);
        }
        if (port_out) *port_out = (int64_t)ntohs(in6->sin6_port);
    }
}

/* --- DNS Resolution --- */

typedef struct NpResolveList {
    char** addrs;
    int64_t len;
} NpResolveList;

void* np_net_resolve_open(const char* host) {
    np_net_ensure_init();
    if (!host || host[0] == '\0') {
        np_throw("NetError: cannot resolve empty host");
    }

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    struct addrinfo* res = NULL;
    int rc = getaddrinfo(host, NULL, &hints, &res);
    if (rc != 0 || !res) {
        np_throwf("NetError: failed resolving host '%s'", host);
    }

    int64_t cap = 8;
    int64_t len = 0;
    char** addrs = (char**)malloc((size_t)cap * sizeof(char*));
    if (!addrs) {
        freeaddrinfo(res);
        fprintf(stderr, "NewPy Runtime Error: out of memory allocating DNS list\n");
        exit(1);
    }

    for (struct addrinfo* p = res; p != NULL; p = p->ai_next) {
        char buf[64];
        buf[0] = '\0';
        if (p->ai_family == AF_INET) {
            struct sockaddr_in* in4 = (struct sockaddr_in*)p->ai_addr;
            if (!inet_ntop(AF_INET, &in4->sin_addr, buf, sizeof(buf))) continue;
        } else if (p->ai_family == AF_INET6) {
            struct sockaddr_in6* in6 = (struct sockaddr_in6*)p->ai_addr;
            if (!inet_ntop(AF_INET6, &in6->sin6_addr, buf, sizeof(buf))) continue;
        } else {
            continue;
        }

        bool dup = false;
        for (int64_t i = 0; i < len; ++i) {
            if (strcmp(addrs[i], buf) == 0) {
                dup = true;
                break;
            }
        }
        if (dup) continue;

        if (len >= cap) {
            cap *= 2;
            char** nb = (char**)realloc(addrs, (size_t)cap * sizeof(char*));
            if (!nb) {
                for (int64_t i = 0; i < len; ++i) free(addrs[i]);
                free(addrs);
                freeaddrinfo(res);
                fprintf(stderr, "NewPy Runtime Error: out of memory growing DNS list\n");
                exit(1);
            }
            addrs = nb;
        }

        size_t slen = strlen(buf);
        char* copy = (char*)malloc(slen + 1);
        if (!copy) {
            for (int64_t i = 0; i < len; ++i) free(addrs[i]);
            free(addrs);
            freeaddrinfo(res);
            fprintf(stderr, "NewPy Runtime Error: out of memory storing DNS entry\n");
            exit(1);
        }
        memcpy(copy, buf, slen + 1);
        addrs[len++] = copy;
    }

    freeaddrinfo(res);

    NpResolveList* list = (NpResolveList*)malloc(sizeof(NpResolveList));
    if (!list) {
        for (int64_t i = 0; i < len; ++i) free(addrs[i]);
        free(addrs);
        fprintf(stderr, "NewPy Runtime Error: out of memory creating DNS result\n");
        exit(1);
    }
    list->addrs = addrs;
    list->len = len;
    return list;
}

int64_t np_net_resolve_len(void* h) {
    NpResolveList* list = (NpResolveList*)h;
    return list ? list->len : 0;
}

char* np_net_resolve_get(void* h, int64_t idx) {
    NpResolveList* list = (NpResolveList*)h;
    if (!list || idx < 0 || idx >= list->len) return np_strdup_gc("");
    return np_strdup_gc(list->addrs[idx]);
}

void np_net_resolve_close(void* h) {
    NpResolveList* list = (NpResolveList*)h;
    if (!list) return;
    for (int64_t i = 0; i < list->len; ++i) {
        free(list->addrs[i]);
    }
    free(list->addrs);
    free(list);
}

/* --- TCP Sockets --- */

static np_sock_t np_connect_single_addr(const struct addrinfo* ai, int64_t timeout_ms, int* out_err) {
    np_sock_t s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (s == NP_INVALID_SOCK) {
        if (out_err) *out_err = np_net_last_err();
        return NP_INVALID_SOCK;
    }

    if (timeout_ms <= 0) {
        if (connect(s, ai->ai_addr, (np_socklen_t)ai->ai_addrlen) == 0) {
            return s;
        }
        if (out_err) *out_err = np_net_last_err();
        np_close_raw_sock(s);
        return NP_INVALID_SOCK;
    }

    if (np_set_sock_blocking(s, false) != 0) {
        if (out_err) *out_err = np_net_last_err();
        np_close_raw_sock(s);
        return NP_INVALID_SOCK;
    }

    int crc = connect(s, ai->ai_addr, (np_socklen_t)ai->ai_addrlen);
    if (crc == 0) {
        np_set_sock_blocking(s, true);
        return s;
    }

    int err = np_net_last_err();
    if (!np_err_is_wouldblock(err)) {
        if (out_err) *out_err = err;
        np_close_raw_sock(s);
        return NP_INVALID_SOCK;
    }

#ifndef _WIN32
    if ((int)s >= FD_SETSIZE) {
        np_set_sock_blocking(s, true);
        if (connect(s, ai->ai_addr, (np_socklen_t)ai->ai_addrlen) == 0) {
            return s;
        }
        if (out_err) *out_err = np_net_last_err();
        np_close_raw_sock(s);
        return NP_INVALID_SOCK;
    }
#endif

    fd_set writefds;
    fd_set exceptfds;
    FD_ZERO(&writefds);
    FD_ZERO(&exceptfds);
    FD_SET(s, &writefds);
    FD_SET(s, &exceptfds);

    struct timeval tv;
    tv.tv_sec = (long)(timeout_ms / 1000);
    tv.tv_usec = (long)((timeout_ms % 1000) * 1000);

#ifdef _WIN32
    int sel = select(0, NULL, &writefds, &exceptfds, &tv);
#else
    int sel = select((int)s + 1, NULL, &writefds, &exceptfds, &tv);
#endif
    if (sel <= 0) {
        if (out_err) {
#ifdef _WIN32
            *out_err = (sel == 0) ? WSAETIMEDOUT : np_net_last_err();
#else
            *out_err = (sel == 0) ? ETIMEDOUT : np_net_last_err();
#endif
        }
        np_close_raw_sock(s);
        return NP_INVALID_SOCK;
    }

    int so_err = 0;
    np_socklen_t so_len = (np_socklen_t)sizeof(so_err);
    if (getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&so_err, &so_len) != 0 || so_err != 0) {
        if (out_err) *out_err = so_err != 0 ? so_err : np_net_last_err();
        np_close_raw_sock(s);
        return NP_INVALID_SOCK;
    }

    np_set_sock_blocking(s, true);
    return s;
}

int64_t np_net_tcp_connect(const char* host, int64_t port, int64_t timeout_ms) {
    np_net_ensure_init();
    if (!host || host[0] == '\0') {
        np_throw("NetError: cannot connect to empty host");
    }
    if (port <= 0 || port > 65535) {
        np_throwf("NetError: invalid TCP port %lld", (long long)port);
    }

    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%lld", (long long)port);

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    struct addrinfo* res = NULL;
    int rc = getaddrinfo(host, port_str, &hints, &res);
    if (rc != 0 || !res) {
        np_throwf("NetError: failed resolving '%s:%lld'", host, (long long)port);
    }

    np_sock_t sock = NP_INVALID_SOCK;
    int last_err = 0;
    for (struct addrinfo* p = res; p != NULL; p = p->ai_next) {
        sock = np_connect_single_addr(p, timeout_ms, &last_err);
        if (sock != NP_INVALID_SOCK) break;
    }
    freeaddrinfo(res);

    if (sock == NP_INVALID_SOCK) {
        np_throwf("NetError: failed connecting to '%s:%lld' (err=%d)",
                  host, (long long)port, last_err);
    }
    return np_sock_to_fd(sock);
}

int64_t np_net_tcp_listen(const char* host, int64_t port, int64_t backlog) {
    np_net_ensure_init();
    if (port < 0 || port > 65535) {
        np_throwf("NetError: invalid listen port %lld", (long long)port);
    }
    if (backlog <= 0) backlog = 128;

    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%lld", (long long)port);

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    if (!host || host[0] == '\0') {
        hints.ai_flags = AI_PASSIVE;
    }

    const char* bind_host = (host && host[0] != '\0') ? host : NULL;
    struct addrinfo* res = NULL;
    int rc = getaddrinfo(bind_host, port_str, &hints, &res);
    if (rc != 0 || !res) {
        np_throwf("NetError: failed resolving listen address '%s:%lld'",
                  host ? host : "", (long long)port);
    }

    np_sock_t sock = NP_INVALID_SOCK;
    int last_err = 0;
    for (struct addrinfo* p = res; p != NULL; p = p->ai_next) {
        np_sock_t s = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (s == NP_INVALID_SOCK) {
            last_err = np_net_last_err();
            continue;
        }
        int reuse = 1;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));
        if (bind(s, p->ai_addr, (np_socklen_t)p->ai_addrlen) != 0) {
            last_err = np_net_last_err();
            np_close_raw_sock(s);
            continue;
        }
        if (listen(s, (int)backlog) != 0) {
            last_err = np_net_last_err();
            np_close_raw_sock(s);
            continue;
        }
        sock = s;
        break;
    }
    freeaddrinfo(res);

    if (sock == NP_INVALID_SOCK) {
        np_throwf("NetError: failed listening on '%s:%lld' (err=%d)",
                  host ? host : "", (long long)port, last_err);
    }
    return np_sock_to_fd(sock);
}

int64_t np_net_tcp_accept(int64_t listen_fd) {
    np_sock_t ls = np_require_sock(listen_fd, "accept");
    struct sockaddr_storage ss;
    np_socklen_t sslen = (np_socklen_t)sizeof(ss);
    np_sock_t client;
    while (1) {
        sslen = (np_socklen_t)sizeof(ss);
        client = accept(ls, (struct sockaddr*)&ss, &sslen);
        if (client != NP_INVALID_SOCK) break;
        int err = np_net_last_err();
#ifndef _WIN32
        if (err == EINTR) continue;
#endif
        if (np_err_is_timeout(err)) {
            np_throw("NetError: accept timed out");
        }
        np_throwf("NetError: accept failed (err=%d)", err);
    }
    return np_sock_to_fd(client);
}

int64_t np_net_tcp_send(int64_t fd, const void* src, int64_t nbytes) {
    np_sock_t s = np_require_sock(fd, "send");
    if (nbytes <= 0 || !src) return 0;

    int chunk = (nbytes > (int64_t)INT_MAX) ? INT_MAX : (int)nbytes;
    int flags = 0;
#if !defined(_WIN32) && defined(MSG_NOSIGNAL)
    flags = MSG_NOSIGNAL;
#endif

    while (1) {
        int sent = (int)send(s, (const char*)src, chunk, flags);
        if (sent >= 0) return (int64_t)sent;
        int err = np_net_last_err();
#ifndef _WIN32
        if (err == EINTR) continue;
#endif
        if (np_err_is_timeout(err)) {
            np_throw("NetError: send timed out");
        }
        np_throwf("NetError: send failed (err=%d)", err);
    }
}

void np_net_tcp_send_all(int64_t fd, const void* src, int64_t nbytes) {
    np_require_sock(fd, "send_all");
    if (nbytes <= 0 || !src) return;
    const uint8_t* ptr = (const uint8_t*)src;
    int64_t total = 0;
    while (total < nbytes) {
        int64_t n = np_net_tcp_send(fd, ptr + total, nbytes - total);
        if (n <= 0) {
            np_throw("NetError: connection closed during send_all");
        }
        total += n;
    }
}

int64_t np_net_tcp_recv(int64_t fd, void* dst, int64_t max_bytes) {
    np_sock_t s = np_require_sock(fd, "recv");
    if (max_bytes <= 0 || !dst) return 0;

    int chunk = (max_bytes > (int64_t)INT_MAX) ? INT_MAX : (int)max_bytes;
    while (1) {
        int got = (int)recv(s, (char*)dst, chunk, 0);
        if (got >= 0) return (int64_t)got;
        int err = np_net_last_err();
#ifndef _WIN32
        if (err == EINTR) continue;
#endif
        if (np_err_is_timeout(err)) {
            np_throw("NetError: recv timed out");
        }
        np_throwf("NetError: recv failed (err=%d)", err);
    }
}

void np_net_set_timeout(int64_t fd, int64_t timeout_ms) {
    np_sock_t s = np_require_sock(fd, "set_timeout");
    if (timeout_ms < 0) timeout_ms = 0;
#ifdef _WIN32
    DWORD tv = (DWORD)timeout_ms;
    if (setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof(tv)) != 0 ||
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tv, sizeof(tv)) != 0) {
        np_throwf("NetError: setsockopt(timeout) failed (err=%d)", np_net_last_err());
    }
#else
    struct timeval tv;
    tv.tv_sec = (long)(timeout_ms / 1000);
    tv.tv_usec = (long)((timeout_ms % 1000) * 1000);
    if (setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof(tv)) != 0 ||
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tv, sizeof(tv)) != 0) {
        np_throwf("NetError: setsockopt(timeout) failed (err=%d)", np_net_last_err());
    }
#endif
}

void np_net_set_nodelay(int64_t fd, bool enabled) {
    np_sock_t s = np_require_sock(fd, "set_nodelay");
    int val = enabled ? 1 : 0;
    if (setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&val, sizeof(val)) != 0) {
        np_throwf("NetError: setsockopt(TCP_NODELAY) failed (err=%d)", np_net_last_err());
    }
}

void np_net_shutdown(int64_t fd, int64_t how) {
    np_sock_t s = np_require_sock(fd, "shutdown");
#ifdef _WIN32
    int mode = SD_BOTH;
    if (how == 0) mode = SD_RECEIVE;
    else if (how == 1) mode = SD_SEND;
#else
    int mode = SHUT_RDWR;
    if (how == 0) mode = SHUT_RD;
    else if (how == 1) mode = SHUT_WR;
#endif
    if (shutdown(s, mode) != 0) {
        np_throwf("NetError: shutdown failed (err=%d)", np_net_last_err());
    }
}

char* np_net_local_addr(int64_t fd) {
    np_sock_t s = np_require_sock(fd, "local_addr");
    struct sockaddr_storage ss;
    np_socklen_t len = (np_socklen_t)sizeof(ss);
    if (getsockname(s, (struct sockaddr*)&ss, &len) != 0) {
        np_throwf("NetError: getsockname failed (err=%d)", np_net_last_err());
    }
    char host[64];
    np_sockaddr_to_host_port(&ss, host, sizeof(host), NULL);
    return np_strdup_gc(host);
}

int64_t np_net_local_port(int64_t fd) {
    np_sock_t s = np_require_sock(fd, "local_port");
    struct sockaddr_storage ss;
    np_socklen_t len = (np_socklen_t)sizeof(ss);
    if (getsockname(s, (struct sockaddr*)&ss, &len) != 0) {
        np_throwf("NetError: getsockname failed (err=%d)", np_net_last_err());
    }
    int64_t port = 0;
    np_sockaddr_to_host_port(&ss, NULL, 0, &port);
    return port;
}

char* np_net_peer_addr(int64_t fd) {
    np_sock_t s = np_require_sock(fd, "peer_addr");
    struct sockaddr_storage ss;
    np_socklen_t len = (np_socklen_t)sizeof(ss);
    if (getpeername(s, (struct sockaddr*)&ss, &len) != 0) {
        np_throwf("NetError: getpeername failed (err=%d)", np_net_last_err());
    }
    char host[64];
    np_sockaddr_to_host_port(&ss, host, sizeof(host), NULL);
    return np_strdup_gc(host);
}

int64_t np_net_peer_port(int64_t fd) {
    np_sock_t s = np_require_sock(fd, "peer_port");
    struct sockaddr_storage ss;
    np_socklen_t len = (np_socklen_t)sizeof(ss);
    if (getpeername(s, (struct sockaddr*)&ss, &len) != 0) {
        np_throwf("NetError: getpeername failed (err=%d)", np_net_last_err());
    }
    int64_t port = 0;
    np_sockaddr_to_host_port(&ss, NULL, 0, &port);
    return port;
}

void np_net_close(int64_t fd) {
    if (fd < 0) return;
    np_net_ensure_init();
    np_close_raw_sock(np_fd_to_sock(fd));
}

/* --- UDP Sockets --- */

int64_t np_net_udp_bind(const char* host, int64_t port) {
    np_net_ensure_init();
    if (port < 0 || port > 65535) {
        np_throwf("NetError: invalid UDP bind port %lld", (long long)port);
    }

    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%lld", (long long)port);

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_protocol = IPPROTO_UDP;
    if (!host || host[0] == '\0') {
        hints.ai_flags = AI_PASSIVE;
    }

    const char* bind_host = (host && host[0] != '\0') ? host : NULL;
    struct addrinfo* res = NULL;
    int rc = getaddrinfo(bind_host, port_str, &hints, &res);
    if (rc != 0 || !res) {
        np_throwf("NetError: failed resolving UDP bind address '%s:%lld'",
                  host ? host : "", (long long)port);
    }

    np_sock_t sock = NP_INVALID_SOCK;
    int last_err = 0;
    for (struct addrinfo* p = res; p != NULL; p = p->ai_next) {
        np_sock_t s = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (s == NP_INVALID_SOCK) {
            last_err = np_net_last_err();
            continue;
        }
        int reuse = 1;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));
        if (bind(s, p->ai_addr, (np_socklen_t)p->ai_addrlen) != 0) {
            last_err = np_net_last_err();
            np_close_raw_sock(s);
            continue;
        }
        sock = s;
        break;
    }
    freeaddrinfo(res);

    if (sock == NP_INVALID_SOCK) {
        np_throwf("NetError: failed binding UDP socket on '%s:%lld' (err=%d)",
                  host ? host : "", (long long)port, last_err);
    }
    return np_sock_to_fd(sock);
}

int64_t np_net_udp_open(void) {
    np_net_ensure_init();
    np_sock_t s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == NP_INVALID_SOCK) {
        np_throwf("NetError: failed opening UDP socket (err=%d)", np_net_last_err());
    }
    return np_sock_to_fd(s);
}

int64_t np_net_udp_send_to(
    int64_t fd,
    const void* src,
    int64_t nbytes,
    const char* host,
    int64_t port
) {
    np_sock_t s = np_require_sock(fd, "send_to");
    if (!host || host[0] == '\0') {
        np_throw("NetError: cannot send UDP datagram to empty host");
    }
    if (port <= 0 || port > 65535) {
        np_throwf("NetError: invalid UDP target port %lld", (long long)port);
    }

    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%lld", (long long)port);

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_protocol = IPPROTO_UDP;

    struct addrinfo* res = NULL;
    int rc = getaddrinfo(host, port_str, &hints, &res);
    if (rc != 0 || !res) {
        np_throwf("NetError: failed resolving UDP target '%s:%lld'", host, (long long)port);
    }

    int len = (nbytes > (int64_t)INT_MAX) ? INT_MAX : (int)(nbytes > 0 ? nbytes : 0);
    const char* payload = src ? (const char*)src : "";

    int sent = -1;
    int last_err = 0;
    for (struct addrinfo* p = res; p != NULL; p = p->ai_next) {
        sent = (int)sendto(s, payload, len, 0, p->ai_addr, (np_socklen_t)p->ai_addrlen);
        if (sent >= 0) break;
        last_err = np_net_last_err();
    }
    freeaddrinfo(res);

    if (sent < 0) {
        np_throwf("NetError: UDP send_to '%s:%lld' failed (err=%d)",
                  host, (long long)port, last_err);
    }
    return (int64_t)sent;
}

typedef struct NpUdpRecvInfo {
    int64_t nbytes;
    char host[64];
    int64_t port;
} NpUdpRecvInfo;

void* np_net_udp_recv_from(int64_t fd, void* dst, int64_t max_bytes) {
    np_sock_t s = np_require_sock(fd, "recv_from");
    if (max_bytes < 0) max_bytes = 0;
    int cap = (max_bytes > (int64_t)INT_MAX) ? INT_MAX : (int)max_bytes;

    struct sockaddr_storage ss;
    memset(&ss, 0, sizeof(ss));
    np_socklen_t sslen = (np_socklen_t)sizeof(ss);
    int got;
    while (1) {
        sslen = (np_socklen_t)sizeof(ss);
        got = (int)recvfrom(s, (char*)(dst ? dst : ""), cap, 0, (struct sockaddr*)&ss, &sslen);
        if (got >= 0) break;
        int err = np_net_last_err();
#ifndef _WIN32
        if (err == EINTR) continue;
#endif
        if (np_err_is_timeout(err)) {
            np_throw("NetError: UDP recv_from timed out");
        }
        np_throwf("NetError: UDP recv_from failed (err=%d)", err);
    }

    NpUdpRecvInfo* info = (NpUdpRecvInfo*)malloc(sizeof(NpUdpRecvInfo));
    if (!info) {
        fprintf(stderr, "NewPy Runtime Error: out of memory storing UDP recv info\n");
        exit(1);
    }
    info->nbytes = (int64_t)got;
    np_sockaddr_to_host_port(&ss, info->host, sizeof(info->host), &info->port);
    return info;
}

int64_t np_net_udp_info_len(void* h) {
    NpUdpRecvInfo* info = (NpUdpRecvInfo*)h;
    return info ? info->nbytes : 0;
}

char* np_net_udp_info_host(void* h) {
    NpUdpRecvInfo* info = (NpUdpRecvInfo*)h;
    return info ? np_strdup_gc(info->host) : np_strdup_gc("");
}

int64_t np_net_udp_info_port(void* h) {
    NpUdpRecvInfo* info = (NpUdpRecvInfo*)h;
    return info ? info->port : 0;
}

void np_net_udp_info_close(void* h) {
    free(h);
}

/* --- Polished Socket Helpers (select, timeout accept, peek, options, IP utils) --- */

int64_t np_net_wait_ready(int64_t fd, int64_t writable, int64_t timeout_ms) {
    np_sock_t s = np_require_sock(fd, "wait_ready");
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(s, &fds);
    struct timeval tv;
    struct timeval* ptv = NULL;
    if (timeout_ms >= 0) {
        tv.tv_sec = (long)(timeout_ms / 1000);
        tv.tv_usec = (long)((timeout_ms % 1000) * 1000);
        ptv = &tv;
    }
    int nfds = 0;
#ifndef _WIN32
    nfds = (int)s + 1;
#endif
    int r = writable ? select(nfds, NULL, &fds, NULL, ptv)
                     : select(nfds, &fds, NULL, NULL, ptv);
    if (r < 0) {
        np_throwf("NetError: select failed (err=%d)", np_net_last_err());
    }
    return (r > 0 && FD_ISSET(s, &fds)) ? 1 : 0;
}

int64_t np_net_tcp_accept_timeout(int64_t listen_fd, int64_t timeout_ms) {
    if (!np_net_wait_ready(listen_fd, 0, timeout_ms)) {
        return -1;
    }
    return np_net_tcp_accept(listen_fd);
}

int64_t np_net_tcp_peek(int64_t fd, void* dst, int64_t max_bytes) {
    np_sock_t s = np_require_sock(fd, "peek");
    if (max_bytes <= 0) return 0;
    int cap = (max_bytes > (int64_t)INT_MAX) ? INT_MAX : (int)max_bytes;
    int got;
    while (1) {
        got = (int)recv(s, (char*)(dst ? dst : ""), cap, MSG_PEEK);
        if (got >= 0) return (int64_t)got;
        int err = np_net_last_err();
#ifndef _WIN32
        if (err == EINTR) continue;
#endif
        if (np_err_is_timeout(err)) {
            np_throw("NetError: TCP peek timed out");
        }
        np_throwf("NetError: TCP peek failed (err=%d)", err);
    }
}

void np_net_set_keepalive(int64_t fd, int8_t enabled) {
    np_sock_t s = np_require_sock(fd, "set_keepalive");
    int v = enabled ? 1 : 0;
    if (setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, (const char*)&v, sizeof(v)) != 0) {
        np_throwf("NetError: set_keepalive failed (err=%d)", np_net_last_err());
    }
}

void np_net_set_broadcast(int64_t fd, int8_t enabled) {
    np_sock_t s = np_require_sock(fd, "set_broadcast");
    int v = enabled ? 1 : 0;
    if (setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char*)&v, sizeof(v)) != 0) {
        np_throwf("NetError: set_broadcast failed (err=%d)", np_net_last_err());
    }
}

void np_net_set_nonblocking(int64_t fd, int8_t enabled) {
    np_sock_t s = np_require_sock(fd, "set_nonblocking");
#ifdef _WIN32
    u_long mode = enabled ? 1 : 0;
    if (ioctlsocket(s, FIONBIO, &mode) != 0) {
        np_throwf("NetError: set_nonblocking failed (err=%d)", np_net_last_err());
    }
#else
    int flags = fcntl(s, F_GETFL, 0);
    if (flags < 0) np_throwf("NetError: fcntl F_GETFL failed (err=%d)", np_net_last_err());
    if (enabled) flags |= O_NONBLOCK;
    else flags &= ~O_NONBLOCK;
    if (fcntl(s, F_SETFL, flags) != 0) {
        np_throwf("NetError: set_nonblocking failed (err=%d)", np_net_last_err());
    }
#endif
}

char* np_net_hostname(void) {
    np_net_ensure_init();
    char buf[256];
    memset(buf, 0, sizeof(buf));
    if (gethostname(buf, sizeof(buf) - 1) != 0) {
        np_throwf("NetError: gethostname failed (err=%d)", np_net_last_err());
    }
    return np_strdup_gc(buf);
}

int8_t np_net_is_ipv4(const char* s) {
    if (!s || !*s) return 0;
    struct in_addr addr;
    return inet_pton(AF_INET, s, &addr) == 1 ? 1 : 0;
}

int8_t np_net_is_ipv6(const char* s) {
    if (!s || !*s) return 0;
    struct in6_addr addr;
    return inet_pton(AF_INET6, s, &addr) == 1 ? 1 : 0;
}

/* --- HTTP Client --- */

typedef struct NpHttpResponse {
    int64_t status;
    char* raw_headers;
    uint8_t* body;
    int64_t body_len;
} NpHttpResponse;

#ifdef _WIN32
static wchar_t* np_utf8_to_wide_alloc(const char* s) {
    if (!s) s = "";
    int needed = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (needed <= 0) return NULL;
    wchar_t* out = (wchar_t*)malloc((size_t)needed * sizeof(wchar_t));
    if (!out) return NULL;
    if (MultiByteToWideChar(CP_UTF8, 0, s, -1, out, needed) <= 0) {
        free(out);
        return NULL;
    }
    return out;
}

static char* np_wide_to_utf8_alloc(const wchar_t* w) {
    if (!w) w = L"";
    int needed = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (needed <= 0) {
        char* empty = (char*)malloc(1);
        if (empty) empty[0] = '\0';
        return empty;
    }
    char* out = (char*)malloc((size_t)needed);
    if (!out) return NULL;
    if (WideCharToMultiByte(CP_UTF8, 0, w, -1, out, needed, NULL, NULL) <= 0) {
        free(out);
        return NULL;
    }
    return out;
}

void* np_http_request(
    const char* method,
    const char* url,
    const char* headers_crlf,
    const void* body,
    int64_t body_len,
    int64_t timeout_ms
) {
    if (!url || url[0] == '\0') {
        np_throw("HttpError: empty URL");
    }
    if (!method || method[0] == '\0') method = "GET";
    if (body_len < 0) body_len = 0;
    if (body_len > 0x7FFFFFFFLL) {
        np_throw("HttpError: request body exceeds 2GB limit");
    }

    char err_msg[512];
    err_msg[0] = '\0';

    wchar_t* w_url = np_utf8_to_wide_alloc(url);
    wchar_t* w_method = np_utf8_to_wide_alloc(method);
    wchar_t* w_headers = (headers_crlf && headers_crlf[0] != '\0') ? np_utf8_to_wide_alloc(headers_crlf) : NULL;
    size_t url_wlen = w_url ? wcslen(w_url) : 0;
    wchar_t* host_buf = (wchar_t*)malloc((url_wlen + 16) * sizeof(wchar_t));
    wchar_t* path_buf = (wchar_t*)malloc((url_wlen + 16) * sizeof(wchar_t));
    wchar_t* extra_buf = (wchar_t*)malloc((url_wlen + 16) * sizeof(wchar_t));
    wchar_t* full_path = (wchar_t*)malloc((url_wlen * 2 + 32) * sizeof(wchar_t));
    wchar_t* raw_hdrs_w = NULL;
    char* raw_hdrs_u8 = NULL;
    uint8_t* resp_body = NULL;
    int64_t resp_len = 0;
    int64_t resp_cap = 0;

    HINTERNET hSession = NULL;
    HINTERNET hConnect = NULL;
    HINTERNET hRequest = NULL;
    NpHttpResponse* result = NULL;

    if (!w_url || !w_method || !host_buf || !path_buf || !extra_buf || !full_path ||
        (headers_crlf && headers_crlf[0] != '\0' && !w_headers)) {
        snprintf(err_msg, sizeof(err_msg), "HttpError: out of memory preparing request");
        goto done;
    }
    host_buf[0] = L'\0';
    path_buf[0] = L'\0';
    extra_buf[0] = L'\0';
    full_path[0] = L'\0';

    URL_COMPONENTSW uc;
    memset(&uc, 0, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = host_buf;
    uc.dwHostNameLength = (DWORD)(url_wlen + 16);
    uc.lpszUrlPath = path_buf;
    uc.dwUrlPathLength = (DWORD)(url_wlen + 16);
    uc.lpszExtraInfo = extra_buf;
    uc.dwExtraInfoLength = (DWORD)(url_wlen + 16);

    if (!WinHttpCrackUrl(w_url, 0, 0, &uc)) {
        snprintf(err_msg, sizeof(err_msg), "HttpError: invalid URL '%s' (win32=%lu)",
                 url, (unsigned long)GetLastError());
        goto done;
    }
    if (uc.nScheme != INTERNET_SCHEME_HTTP && uc.nScheme != INTERNET_SCHEME_HTTPS) {
        snprintf(err_msg, sizeof(err_msg), "HttpError: unsupported URL scheme in '%s'", url);
        goto done;
    }
    if (host_buf[0] == L'\0') {
        snprintf(err_msg, sizeof(err_msg), "HttpError: missing host in URL '%s'", url);
        goto done;
    }

    if (path_buf[0] == L'\0') {
        wcscpy(full_path, L"/");
    } else {
        wcscpy(full_path, path_buf);
    }
    if (extra_buf[0] != L'\0') {
        wcscat(full_path, extra_buf);
    }

#ifdef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
    hSession = WinHttpOpen(L"NewPy/0.1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                           WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
#endif
    if (!hSession) {
        hSession = WinHttpOpen(L"NewPy/0.1", WINHTTP_ACCESS_TYPE_NO_PROXY,
                               WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (!hSession) {
        snprintf(err_msg, sizeof(err_msg), "HttpError: WinHttpOpen failed (win32=%lu)",
                 (unsigned long)GetLastError());
        goto done;
    }

    if (timeout_ms > 0) {
        int tmo = (timeout_ms > 0x7FFFFFFFLL) ? 0x7FFFFFFF : (int)timeout_ms;
        WinHttpSetTimeouts(hSession, tmo, tmo, tmo, tmo);
    }

    hConnect = WinHttpConnect(hSession, host_buf, uc.nPort, 0);
    if (!hConnect) {
        snprintf(err_msg, sizeof(err_msg), "HttpError: WinHttpConnect failed for '%s' (win32=%lu)",
                 url, (unsigned long)GetLastError());
        goto done;
    }

    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    hRequest = WinHttpOpenRequest(hConnect, w_method, full_path, NULL,
                                  WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hRequest) {
        snprintf(err_msg, sizeof(err_msg), "HttpError: WinHttpOpenRequest failed (win32=%lu)",
                 (unsigned long)GetLastError());
        goto done;
    }

    if (w_headers && w_headers[0] != L'\0') {
        size_t hlen = wcslen(w_headers);
        while (hlen > 0 && (w_headers[hlen - 1] == L'\r' || w_headers[hlen - 1] == L'\n')) {
            w_headers[--hlen] = L'\0';
        }
        if (hlen > 0) {
            if (!WinHttpAddRequestHeaders(hRequest, w_headers, (DWORD)-1L,
                                          WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE)) {
                snprintf(err_msg, sizeof(err_msg), "HttpError: failed setting request headers (win32=%lu)",
                         (unsigned long)GetLastError());
                goto done;
            }
        }
    }

    LPVOID opt_data = (body_len > 0 && body) ? (LPVOID)body : WINHTTP_NO_REQUEST_DATA;
    DWORD opt_len = (DWORD)body_len;
    if (!WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            opt_data, opt_len, opt_len, 0)) {
        snprintf(err_msg, sizeof(err_msg), "HttpError: failed sending request to '%s' (win32=%lu)",
                 url, (unsigned long)GetLastError());
        goto done;
    }

    if (!WinHttpReceiveResponse(hRequest, NULL)) {
        snprintf(err_msg, sizeof(err_msg), "HttpError: failed receiving response from '%s' (win32=%lu)",
                 url, (unsigned long)GetLastError());
        goto done;
    }

    DWORD status_code = 0;
    DWORD status_sz = sizeof(status_code);
    if (!WinHttpQueryHeaders(hRequest,
                             WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX,
                             &status_code, &status_sz, WINHTTP_NO_HEADER_INDEX)) {
        snprintf(err_msg, sizeof(err_msg), "HttpError: failed reading HTTP status (win32=%lu)",
                 (unsigned long)GetLastError());
        goto done;
    }

    DWORD hdr_bytes = 0;
    WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_RAW_HEADERS_CRLF,
                        WINHTTP_HEADER_NAME_BY_INDEX, NULL, &hdr_bytes, WINHTTP_NO_HEADER_INDEX);
    if (hdr_bytes > 0) {
        raw_hdrs_w = (wchar_t*)malloc(hdr_bytes + sizeof(wchar_t));
        if (!raw_hdrs_w) {
            snprintf(err_msg, sizeof(err_msg), "HttpError: out of memory reading response headers");
            goto done;
        }
        if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_RAW_HEADERS_CRLF,
                                WINHTTP_HEADER_NAME_BY_INDEX, raw_hdrs_w, &hdr_bytes, WINHTTP_NO_HEADER_INDEX)) {
            raw_hdrs_w[hdr_bytes / sizeof(wchar_t)] = L'\0';
            raw_hdrs_u8 = np_wide_to_utf8_alloc(raw_hdrs_w);
        }
    }
    if (!raw_hdrs_u8) {
        raw_hdrs_u8 = (char*)malloc(1);
        if (raw_hdrs_u8) raw_hdrs_u8[0] = '\0';
    }

    while (1) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hRequest, &avail)) {
            snprintf(err_msg, sizeof(err_msg), "HttpError: WinHttpQueryDataAvailable failed (win32=%lu)",
                     (unsigned long)GetLastError());
            goto done;
        }
        if (avail == 0) break;

        if (resp_len + (int64_t)avail > resp_cap) {
            int64_t next_cap = resp_cap == 0 ? 4096 : resp_cap;
            while (next_cap < resp_len + (int64_t)avail) next_cap *= 2;
            uint8_t* nb = (uint8_t*)realloc(resp_body, (size_t)next_cap);
            if (!nb) {
                snprintf(err_msg, sizeof(err_msg), "HttpError: out of memory buffering response body");
                goto done;
            }
            resp_body = nb;
            resp_cap = next_cap;
        }

        DWORD did_read = 0;
        if (!WinHttpReadData(hRequest, resp_body + resp_len, avail, &did_read)) {
            snprintf(err_msg, sizeof(err_msg), "HttpError: WinHttpReadData failed (win32=%lu)",
                     (unsigned long)GetLastError());
            goto done;
        }
        if (did_read == 0) break;
        resp_len += (int64_t)did_read;
    }

    result = (NpHttpResponse*)malloc(sizeof(NpHttpResponse));
    if (!result) {
        snprintf(err_msg, sizeof(err_msg), "HttpError: out of memory allocating response");
        goto done;
    }
    result->status = (int64_t)status_code;
    result->raw_headers = raw_hdrs_u8;
    result->body = resp_body;
    result->body_len = resp_len;
    raw_hdrs_u8 = NULL;
    resp_body = NULL;

done:
    if (hRequest) WinHttpCloseHandle(hRequest);
    if (hConnect) WinHttpCloseHandle(hConnect);
    if (hSession) WinHttpCloseHandle(hSession);
    free(raw_hdrs_w);
    free(raw_hdrs_u8);
    free(resp_body);
    free(full_path);
    free(extra_buf);
    free(path_buf);
    free(host_buf);
    free(w_headers);
    free(w_method);
    free(w_url);

    if (!result) {
        np_throwf("%s", err_msg[0] ? err_msg : "HttpError: HTTP request failed");
    }
    return result;
}
#else
static bool np_strcasestr_header(const char* hdrs, const char* needle) {
    if (!hdrs || !needle) return false;
    size_t nlen = strlen(needle);
    for (const char* p = hdrs; *p; ++p) {
        if (p == hdrs || p[-1] == '\n') {
            size_t i = 0;
            while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
                ++i;
            }
            if (i == nlen) return true;
        }
    }
    return false;
}

static bool np_header_contains_ci(const char* val, const char* sub) {
    if (!val || !sub) return false;
    size_t slen = strlen(sub);
    for (const char* p = val; *p; ++p) {
        size_t i = 0;
        while (i < slen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)sub[i])) {
            ++i;
        }
        if (i == slen) return true;
    }
    return false;
}

void* np_http_request(
    const char* method,
    const char* url,
    const char* headers_crlf,
    const void* body,
    int64_t body_len,
    int64_t timeout_ms
) {
    np_net_ensure_init();
    if (!url || url[0] == '\0') np_throw("HttpError: empty URL");
    if (!method || method[0] == '\0') method = "GET";
    if (body_len < 0) body_len = 0;

    if (strncmp(url, "https://", 8) == 0) {
        np_throw("HttpError: HTTPS requires WinHTTP on Windows or a TLS backend on POSIX");
    }
    if (strncmp(url, "http://", 7) != 0) {
        np_throwf("HttpError: invalid or unsupported URL '%s'", url);
    }

    const char* rest = url + 7;
    const char* slash = strchr(rest, '/');
    const char* qmark = strchr(rest, '?');
    const char* path_start = slash;
    if (!path_start || (qmark && qmark < path_start)) path_start = qmark;

    size_t hostport_len = path_start ? (size_t)(path_start - rest) : strlen(rest);
    if (hostport_len == 0 || hostport_len >= 512) {
        np_throwf("HttpError: invalid host in URL '%s'", url);
    }

    char host[512];
    int64_t port = 80;
    if (rest[0] == '[') {
        const char* rbr = (const char*)memchr(rest, ']', hostport_len);
        if (!rbr) np_throwf("HttpError: invalid IPv6 host in URL '%s'", url);
        size_t hlen = (size_t)(rbr - (rest + 1));
        memcpy(host, rest + 1, hlen);
        host[hlen] = '\0';
        if ((size_t)(rbr + 1 - rest) < hostport_len && rbr[1] == ':') {
            port = strtoll(rbr + 2, NULL, 10);
        }
    } else {
        const char* colon = (const char*)memchr(rest, ':', hostport_len);
        if (colon) {
            size_t hlen = (size_t)(colon - rest);
            memcpy(host, rest, hlen);
            host[hlen] = '\0';
            port = strtoll(colon + 1, NULL, 10);
        } else {
            memcpy(host, rest, hostport_len);
            host[hostport_len] = '\0';
        }
    }
    if (port <= 0 || port > 65535) {
        np_throwf("HttpError: invalid port in URL '%s'", url);
    }

    const char* path_str = "/";
    char* alloc_path = NULL;
    if (path_start && path_start[0] != '\0') {
        if (path_start[0] == '?') {
            size_t plen = strlen(path_start);
            alloc_path = (char*)malloc(plen + 2);
            alloc_path[0] = '/';
            memcpy(alloc_path + 1, path_start, plen + 1);
            path_str = alloc_path;
        } else {
            path_str = path_start;
        }
    }

    size_t hdr_cap = strlen(method) + strlen(path_str) + strlen(host) +
                     (headers_crlf ? strlen(headers_crlf) : 0) + 256;
    char* req_hdr = (char*)malloc(hdr_cap);
    if (!req_hdr) {
        free(alloc_path);
        np_throw("HttpError: out of memory building request");
    }

    int pos = snprintf(req_hdr, hdr_cap, "%s %s HTTP/1.1\r\n", method, path_str);
    if (!headers_crlf || !np_strcasestr_header(headers_crlf, "host:")) {
        if (port == 80) pos += snprintf(req_hdr + pos, hdr_cap - (size_t)pos, "Host: %s\r\n", host);
        else pos += snprintf(req_hdr + pos, hdr_cap - (size_t)pos, "Host: %s:%lld\r\n", host, (long long)port);
    }
    if (!headers_crlf || !np_strcasestr_header(headers_crlf, "connection:")) {
        pos += snprintf(req_hdr + pos, hdr_cap - (size_t)pos, "Connection: close\r\n");
    }
    if (body_len > 0 && (!headers_crlf || !np_strcasestr_header(headers_crlf, "content-length:"))) {
        pos += snprintf(req_hdr + pos, hdr_cap - (size_t)pos, "Content-Length: %lld\r\n", (long long)body_len);
    }
    if (headers_crlf && headers_crlf[0] != '\0') {
        size_t hlen = strlen(headers_crlf);
        memcpy(req_hdr + pos, headers_crlf, hlen);
        pos += (int)hlen;
        if (!(hlen >= 2 && headers_crlf[hlen - 2] == '\r' && headers_crlf[hlen - 1] == '\n')) {
            memcpy(req_hdr + pos, "\r\n", 2);
            pos += 2;
        }
    }
    memcpy(req_hdr + pos, "\r\n", 2);
    pos += 2;

    free(alloc_path);

    int64_t fd = np_net_tcp_connect(host, port, timeout_ms);
    if (timeout_ms > 0) np_net_set_timeout(fd, timeout_ms);
    np_net_tcp_send_all(fd, req_hdr, (int64_t)pos);
    free(req_hdr);
    if (body_len > 0 && body) {
        np_net_tcp_send_all(fd, body, body_len);
    }

    size_t raw_cap = 4096;
    size_t raw_len = 0;
    uint8_t* raw = (uint8_t*)malloc(raw_cap);
    if (!raw) {
        np_net_close(fd);
        np_throw("HttpError: out of memory reading HTTP response");
    }
    while (1) {
        if (raw_len + 4096 > raw_cap) {
            raw_cap *= 2;
            uint8_t* nb = (uint8_t*)realloc(raw, raw_cap);
            if (!nb) {
                free(raw);
                np_net_close(fd);
                np_throw("HttpError: out of memory growing HTTP response");
            }
            raw = nb;
        }
        int64_t n = np_net_tcp_recv(fd, raw + raw_len, 4096);
        if (n <= 0) break;
        raw_len += (size_t)n;
    }
    np_net_close(fd);

    size_t hdr_end = 0;
    size_t sep_len = 0;
    for (size_t i = 0; i + 3 < raw_len; ++i) {
        if (raw[i] == '\r' && raw[i + 1] == '\n' && raw[i + 2] == '\r' && raw[i + 3] == '\n') {
            hdr_end = i;
            sep_len = 4;
            break;
        }
    }
    if (sep_len == 0) {
        free(raw);
        np_throw("HttpError: malformed HTTP response (missing header terminator)");
    }

    char* raw_hdrs = (char*)malloc(hdr_end + 1);
    if (!raw_hdrs) {
        free(raw);
        np_throw("HttpError: out of memory storing HTTP headers");
    }
    memcpy(raw_hdrs, raw, hdr_end);
    raw_hdrs[hdr_end] = '\0';

    int64_t status_code = 0;
    const char* sp = strchr(raw_hdrs, ' ');
    if (sp) status_code = strtoll(sp + 1, NULL, 10);

    bool is_chunked = false;
    int64_t content_len = -1;
    for (const char* p = raw_hdrs; *p; ++p) {
        if (p == raw_hdrs || p[-1] == '\n') {
            const char* line_end = strchr(p, '\n');
            size_t llen = line_end ? (size_t)(line_end - p) : strlen(p);
            char* line = (char*)malloc(llen + 1);
            memcpy(line, p, llen);
            line[llen] = '\0';
            char* colon = strchr(line, ':');
            if (colon) {
                *colon = '\0';
                char* val = colon + 1;
                while (*val == ' ' || *val == '\t') val++;
                if (np_header_contains_ci(line, "transfer-encoding") && np_header_contains_ci(val, "chunked")) {
                    is_chunked = true;
                } else if (np_header_contains_ci(line, "content-length")) {
                    content_len = strtoll(val, NULL, 10);
                }
            }
            free(line);
        }
    }

    size_t body_start = hdr_end + sep_len;
    size_t avail_body = raw_len - body_start;
    uint8_t* resp_body = NULL;
    int64_t resp_len = 0;

    if (is_chunked) {
        resp_body = (uint8_t*)malloc(avail_body + 1);
        size_t cur = body_start;
        while (cur < raw_len) {
            size_t line_end = cur;
            while (line_end + 1 < raw_len && !(raw[line_end] == '\r' && raw[line_end + 1] == '\n')) {
                line_end++;
            }
            char len_buf[32];
            size_t lsz = (line_end - cur < 31) ? (line_end - cur) : 31;
            memcpy(len_buf, raw + cur, lsz);
            len_buf[lsz] = '\0';
            unsigned long chunk_sz = strtoul(len_buf, NULL, 16);
            cur = line_end + 2;
            if (chunk_sz == 0) break;
            if (cur + chunk_sz > raw_len) chunk_sz = (unsigned long)(raw_len - cur);
            memcpy(resp_body + resp_len, raw + cur, chunk_sz);
            resp_len += (int64_t)chunk_sz;
            cur += chunk_sz + 2;
        }
    } else {
        size_t take = avail_body;
        if (content_len >= 0 && (size_t)content_len < take) take = (size_t)content_len;
        if (take > 0) {
            resp_body = (uint8_t*)malloc(take);
            memcpy(resp_body, raw + body_start, take);
            resp_len = (int64_t)take;
        }
    }
    free(raw);

    NpHttpResponse* res_obj = (NpHttpResponse*)malloc(sizeof(NpHttpResponse));
    res_obj->status = status_code;
    res_obj->raw_headers = raw_hdrs;
    res_obj->body = resp_body;
    res_obj->body_len = resp_len;
    return res_obj;
}
#endif

int64_t np_http_resp_status(void* h) {
    NpHttpResponse* r = (NpHttpResponse*)h;
    return r ? r->status : 0;
}

char* np_http_resp_headers(void* h) {
    NpHttpResponse* r = (NpHttpResponse*)h;
    return (r && r->raw_headers) ? np_strdup_gc(r->raw_headers) : np_strdup_gc("");
}

int64_t np_http_resp_body_len(void* h) {
    NpHttpResponse* r = (NpHttpResponse*)h;
    return r ? r->body_len : 0;
}

void np_http_resp_copy_body(void* h, void* dst, int64_t nbytes) {
    NpHttpResponse* r = (NpHttpResponse*)h;
    if (!r || !r->body || !dst || nbytes <= 0) return;
    int64_t take = nbytes < r->body_len ? nbytes : r->body_len;
    if (take > 0) {
        memcpy(dst, r->body, (size_t)take);
    }
}

void np_http_resp_close(void* h) {
    NpHttpResponse* r = (NpHttpResponse*)h;
    if (!r) return;
    free(r->raw_headers);
    free(r->body);
    free(r);
}


/* =========================================================================
 * Milestone 12: Struct Runtime Helpers, Raw FFI Buffers, and C-ABI Checks
 * ========================================================================= */

const char* np_cstr_safe(const char* s) {
    return s ? s : "";
}

void np_checked_memcpy(void* dst, const void* src, int64_t nbytes) {
    if (nbytes <= 0) return;
    if (!dst || !src) {
        np_throw("RuntimeError: null pointer dereference in struct/buffer copy");
    }
    memmove(dst, src, (size_t)nbytes);
}

int64_t np_fixed_index_check(int64_t idx, int64_t len) {
    if (idx < 0) idx += len;
    if (idx < 0 || idx >= len) {
        np_throwf("IndexError: fixed array index %lld out of range (len=%lld)",
                  (long long)idx, (long long)len);
    }
    return idx;
}

void np_copy_bytes_into_fixed(void* dst, int64_t cap, NpBytes* src) {
    if (!dst || cap <= 0) return;
    memset(dst, 0, (size_t)cap);
    if (!src || !src->data || src->len <= 0) return;
    int64_t take = src->len < cap ? src->len : cap;
    memcpy(dst, src->data, (size_t)take);
}

void* np_ffi_alloc(int64_t nbytes) {
    if (nbytes < 0) {
        np_throwf("ValueError: ffi.alloc size cannot be negative (%lld)", (long long)nbytes);
    }
    size_t sz = (nbytes == 0) ? 1 : (size_t)nbytes;
    void* p = calloc(1, sz);
    if (!p) {
        fprintf(stderr, "NewPy Runtime Error: out of memory in ffi.alloc(%lld)\n", (long long)nbytes);
        exit(1);
    }
    return p;
}

void* np_ffi_realloc(void* p, int64_t nbytes) {
    if (nbytes < 0) {
        np_throwf("ValueError: ffi.realloc size cannot be negative (%lld)", (long long)nbytes);
    }
    size_t sz = (nbytes == 0) ? 1 : (size_t)nbytes;
    void* np = realloc(p, sz);
    if (!np) {
        fprintf(stderr, "NewPy Runtime Error: out of memory in ffi.realloc(%lld)\n", (long long)nbytes);
        exit(1);
    }
    return np;
}

void np_ffi_free(void* p) {
    free(p);
}

void* np_ffi_ptr_add(void* p, int64_t offset) {
    if (!p) {
        if (offset == 0) return NULL;
        np_throw("RuntimeError: null pointer arithmetic in ffi.ptr_add");
    }
    return (void*)((uint8_t*)p + offset);
}

int64_t np_ffi_ptr_diff(const void* a, const void* b) {
    return (int64_t)((const uint8_t*)a - (const uint8_t*)b);
}

void np_ffi_copy(void* dst, const void* src, int64_t nbytes) {
    if (nbytes <= 0) return;
    if (!dst || !src) {
        np_throw("RuntimeError: null pointer in ffi.copy");
    }
    memmove(dst, src, (size_t)nbytes);
}

void np_ffi_zero(void* dst, int64_t nbytes) {
    if (nbytes <= 0) return;
    if (!dst) {
        np_throw("RuntimeError: null pointer in ffi.zero");
    }
    memset(dst, 0, (size_t)nbytes);
}

static const uint8_t* np_ffi_check_ptr_r(const void* p, int64_t offset) {
    if (!p) np_throw("RuntimeError: null pointer read in ffi");
    return (const uint8_t*)p + offset;
}

static uint8_t* np_ffi_check_ptr_w(void* p, int64_t offset) {
    if (!p) np_throw("RuntimeError: null pointer write in ffi");
    return (uint8_t*)p + offset;
}

int64_t np_ffi_read_i8(const void* p, int64_t off) {
    int8_t v = 0; memcpy(&v, np_ffi_check_ptr_r(p, off), sizeof(v)); return (int64_t)v;
}
int64_t np_ffi_read_u8(const void* p, int64_t off) {
    uint8_t v = 0; memcpy(&v, np_ffi_check_ptr_r(p, off), sizeof(v)); return (int64_t)v;
}
int64_t np_ffi_read_i16(const void* p, int64_t off) {
    int16_t v = 0; memcpy(&v, np_ffi_check_ptr_r(p, off), sizeof(v)); return (int64_t)v;
}
int64_t np_ffi_read_u16(const void* p, int64_t off) {
    uint16_t v = 0; memcpy(&v, np_ffi_check_ptr_r(p, off), sizeof(v)); return (int64_t)v;
}
int64_t np_ffi_read_i32(const void* p, int64_t off) {
    int32_t v = 0; memcpy(&v, np_ffi_check_ptr_r(p, off), sizeof(v)); return (int64_t)v;
}
int64_t np_ffi_read_u32(const void* p, int64_t off) {
    uint32_t v = 0; memcpy(&v, np_ffi_check_ptr_r(p, off), sizeof(v)); return (int64_t)v;
}
int64_t np_ffi_read_i64(const void* p, int64_t off) {
    int64_t v = 0; memcpy(&v, np_ffi_check_ptr_r(p, off), sizeof(v)); return v;
}
int64_t np_ffi_read_u64(const void* p, int64_t off) {
    uint64_t v = 0; memcpy(&v, np_ffi_check_ptr_r(p, off), sizeof(v)); return (int64_t)v;
}
double np_ffi_read_f32(const void* p, int64_t off) {
    float v = 0.0f; memcpy(&v, np_ffi_check_ptr_r(p, off), sizeof(v)); return (double)v;
}
double np_ffi_read_f64(const void* p, int64_t off) {
    double v = 0.0; memcpy(&v, np_ffi_check_ptr_r(p, off), sizeof(v)); return v;
}
void* np_ffi_read_ptr(const void* p, int64_t off) {
    void* v = NULL; memcpy(&v, np_ffi_check_ptr_r(p, off), sizeof(v)); return v;
}

void np_ffi_write_i8(void* p, int64_t off, int64_t val) {
    int8_t v = (int8_t)val; memcpy(np_ffi_check_ptr_w(p, off), &v, sizeof(v));
}
void np_ffi_write_u8(void* p, int64_t off, int64_t val) {
    uint8_t v = (uint8_t)val; memcpy(np_ffi_check_ptr_w(p, off), &v, sizeof(v));
}
void np_ffi_write_i16(void* p, int64_t off, int64_t val) {
    int16_t v = (int16_t)val; memcpy(np_ffi_check_ptr_w(p, off), &v, sizeof(v));
}
void np_ffi_write_u16(void* p, int64_t off, int64_t val) {
    uint16_t v = (uint16_t)val; memcpy(np_ffi_check_ptr_w(p, off), &v, sizeof(v));
}
void np_ffi_write_i32(void* p, int64_t off, int64_t val) {
    int32_t v = (int32_t)val; memcpy(np_ffi_check_ptr_w(p, off), &v, sizeof(v));
}
void np_ffi_write_u32(void* p, int64_t off, int64_t val) {
    uint32_t v = (uint32_t)val; memcpy(np_ffi_check_ptr_w(p, off), &v, sizeof(v));
}
void np_ffi_write_i64(void* p, int64_t off, int64_t val) {
    int64_t v = val; memcpy(np_ffi_check_ptr_w(p, off), &v, sizeof(v));
}
void np_ffi_write_u64(void* p, int64_t off, int64_t val) {
    uint64_t v = (uint64_t)val; memcpy(np_ffi_check_ptr_w(p, off), &v, sizeof(v));
}
void np_ffi_write_f32(void* p, int64_t off, double val) {
    float v = (float)val; memcpy(np_ffi_check_ptr_w(p, off), &v, sizeof(v));
}
void np_ffi_write_f64(void* p, int64_t off, double val) {
    double v = val; memcpy(np_ffi_check_ptr_w(p, off), &v, sizeof(v));
}
void np_ffi_write_ptr(void* p, int64_t off, void* val) {
    void* v = val; memcpy(np_ffi_check_ptr_w(p, off), &v, sizeof(v));
}

char* np_ffi_read_cstr(const void* p) {
    if (!p) return np_strdup_gc("");
    return np_strdup_gc((const char*)p);
}

char* np_ffi_read_cstr_n(const void* p, int64_t max_len) {
    if (!p || max_len <= 0) return np_strdup_gc("");
    const char* s = (const char*)p;
    int64_t n = 0;
    while (n < max_len && s[n] != '\0') n++;
    char* out = (char*)np_alloc(n + 1);
    if (n > 0) memcpy(out, s, (size_t)n);
    out[n] = '\0';
    return out;
}

void np_ffi_write_cstr(void* p, const char* s, int64_t cap) {
    if (!p) np_throw("RuntimeError: null pointer in ffi.write_cstr");
    if (cap <= 0) return;
    if (!s) s = "";
    size_t slen = strlen(s);
    size_t take = (slen < (size_t)(cap - 1)) ? slen : (size_t)(cap - 1);
    if (take > 0) memcpy(p, s, take);
    ((char*)p)[take] = '\0';
}

void* np_ffi_cstr_ptr(const char* s) {
    return (void*)(s ? s : "");
}

void* np_ffi_dlopen(const char* path) {
    if (!path || path[0] == '\0') return NULL;
#ifdef _WIN32
    return (void*)LoadLibraryA(path);
#else
    return dlopen(path, RTLD_LAZY);
#endif
}

void* np_ffi_dlsym(void* lib, const char* name) {
    if (!lib || !name || name[0] == '\0') return NULL;
#ifdef _WIN32
    return (void*)GetProcAddress((HMODULE)lib, name);
#else
    return dlsym(lib, name);
#endif
}

void np_ffi_dlclose(void* lib) {
    if (!lib) return;
#ifdef _WIN32
    FreeLibrary((HMODULE)lib);
#else
    dlclose(lib);
#endif
}

/* --- C ABI Struct & Callback Self-Test Functions (compiled by MSVC/clang) --- */

typedef struct NpAbiPoint {
    int32_t x;
    int32_t y;
} NpAbiPoint;

typedef struct NpAbiRect {
    int32_t l;
    int32_t t;
    int32_t r;
    int32_t b;
} NpAbiRect;

typedef struct NpAbiVec3 {
    float x;
    float y;
    float z;
} NpAbiVec3;

typedef struct NpAbiMixed {
    uint8_t a;
    int32_t b;
    uint8_t c;
    int64_t d;
} NpAbiMixed;

NpAbiPoint np_abi_add_point(NpAbiPoint a, NpAbiPoint b) {
    NpAbiPoint out;
    out.x = a.x + b.x;
    out.y = a.y + b.y;
    return out;
}

NpAbiRect np_abi_expand_rect(NpAbiRect r, int32_t pad) {
    NpAbiRect out;
    out.l = r.l - pad;
    out.t = r.t - pad;
    out.r = r.r + pad;
    out.b = r.b + pad;
    return out;
}

NpAbiVec3 np_abi_scale_vec3(NpAbiVec3 v, float s) {
    NpAbiVec3 out;
    out.x = v.x * s;
    out.y = v.y * s;
    out.z = v.z * s;
    return out;
}

int64_t np_abi_check_mixed(NpAbiMixed* m) {
    if (!m || sizeof(NpAbiMixed) != 24) return -1;
    int64_t sum = (int64_t)m->a * 1 + (int64_t)m->b * 10 + (int64_t)m->c * 100 + m->d * 1000;
    m->a = 9;
    m->b = -42;
    m->c = 77;
    m->d = 123456789LL;
    return sum;
}

int32_t np_abi_invoke_point_cb(NpAbiPoint p, NpAbiPoint (*cb)(NpAbiPoint)) {
    if (!cb) return -1;
    NpAbiPoint r = cb(p);
    return r.x * 100 + r.y;
}


/* =========================================================================
 * Milestone 13: Zero-Dependency Bytecode Regular Expression Engine
 * ========================================================================= */

#define NP_RE_IGNORECASE 1
#define NP_RE_MULTILINE  2
#define NP_RE_DOTALL     4
#define NP_RE_MAX_GROUPS 32
#define NP_RE_MAX_SLOTS  (NP_RE_MAX_GROUPS * 2)
#define NP_RE_MAX_STEPS  2000000

enum {
    NP_RE_OP_LIT = 0,
    NP_RE_OP_ANY,
    NP_RE_OP_CLASS,
    NP_RE_OP_BOL,
    NP_RE_OP_EOL,
    NP_RE_OP_WBOUND,
    NP_RE_OP_NWBOUND,
    NP_RE_OP_SPLIT,
    NP_RE_OP_JMP,
    NP_RE_OP_SAVE,
    NP_RE_OP_MATCH
};

typedef struct NpReClass {
    uint8_t bits[32];
    uint8_t negated;
} NpReClass;

typedef struct NpReInst {
    uint8_t op;
    uint8_t ch;
    int32_t x;
    int32_t y;
} NpReInst;

typedef struct NpRegex {
    NpReInst* insts;
    int32_t inst_len;
    NpReClass* classes;
    int32_t class_len;
    int32_t num_groups;
    int64_t flags;
} NpRegex;

typedef struct NpReMatch {
    int32_t num_groups;
    int64_t starts[NP_RE_MAX_GROUPS];
    int64_t ends[NP_RE_MAX_GROUPS];
} NpReMatch;

typedef struct NpReCompiler {
    const char* pat;
    size_t len;
    size_t pos;
    int64_t flags;
    NpReInst* insts;
    int32_t inst_len;
    int32_t inst_cap;
    NpReClass* classes;
    int32_t class_len;
    int32_t class_cap;
    int32_t num_groups;
} NpReCompiler;

static bool np_re_is_word_byte(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

static bool np_re_is_space_byte(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

static void np_re_class_set(NpReClass* cls, unsigned char c) {
    cls->bits[c >> 3] |= (uint8_t)(1u << (c & 7u));
}

static bool np_re_class_test(const NpReClass* cls, unsigned char c, bool icase) {
    bool hit = (cls->bits[c >> 3] & (uint8_t)(1u << (c & 7u))) != 0;
    if (!hit && icase) {
        if (c >= 'a' && c <= 'z') {
            unsigned char u = (unsigned char)(c - 32);
            hit = (cls->bits[u >> 3] & (uint8_t)(1u << (u & 7u))) != 0;
        } else if (c >= 'A' && c <= 'Z') {
            unsigned char l = (unsigned char)(c + 32);
            hit = (cls->bits[l >> 3] & (uint8_t)(1u << (l & 7u))) != 0;
        }
    }
    return cls->negated ? !hit : hit;
}

static int32_t np_re_emit(NpReCompiler* c, uint8_t op, uint8_t ch, int32_t x, int32_t y) {
    if (c->inst_len >= c->inst_cap) {
        int32_t ncap = c->inst_cap == 0 ? 64 : c->inst_cap * 2;
        NpReInst* ni = (NpReInst*)np_alloc((int64_t)ncap * (int64_t)sizeof(NpReInst));
        if (c->inst_len > 0) memcpy(ni, c->insts, (size_t)c->inst_len * sizeof(NpReInst));
        c->insts = ni;
        c->inst_cap = ncap;
    }
    int32_t idx = c->inst_len++;
    c->insts[idx].op = op;
    c->insts[idx].ch = ch;
    c->insts[idx].x = x;
    c->insts[idx].y = y;
    return idx;
}

static int32_t np_re_add_class(NpReCompiler* c, const NpReClass* cls) {
    if (c->class_len >= c->class_cap) {
        int32_t ncap = c->class_cap == 0 ? 16 : c->class_cap * 2;
        NpReClass* nc = (NpReClass*)np_alloc((int64_t)ncap * (int64_t)sizeof(NpReClass));
        if (c->class_len > 0) memcpy(nc, c->classes, (size_t)c->class_len * sizeof(NpReClass));
        c->classes = nc;
        c->class_cap = ncap;
    }
    int32_t idx = c->class_len++;
    c->classes[idx] = *cls;
    return idx;
}

static void np_re_fill_shorthand(NpReClass* cls, char code) {
    for (int i = 0; i < 256; ++i) {
        unsigned char b = (unsigned char)i;
        bool m = false;
        if (code == 'd') m = (b >= '0' && b <= '9');
        else if (code == 'D') m = !(b >= '0' && b <= '9');
        else if (code == 'w') m = np_re_is_word_byte(b);
        else if (code == 'W') m = !np_re_is_word_byte(b);
        else if (code == 's') m = np_re_is_space_byte(b);
        else if (code == 'S') m = !np_re_is_space_byte(b);
        if (m) np_re_class_set(cls, b);
    }
}

static int np_re_parse_escape_byte(NpReCompiler* c) {
    if (c->pos >= c->len) {
        np_throw("RegexError: trailing backslash in pattern");
    }
    char ch = c->pat[c->pos++];
    if (ch == 'n') return '\n';
    if (ch == 'r') return '\r';
    if (ch == 't') return '\t';
    if (ch == 'f') return '\f';
    if (ch == 'v') return '\v';
    return (unsigned char)ch;
}

static void np_re_parse_class(NpReCompiler* c) {
    NpReClass cls;
    memset(&cls, 0, sizeof(cls));
    if (c->pos < c->len && c->pat[c->pos] == '^') {
        cls.negated = 1;
        c->pos++;
    }
    bool first = true;
    while (c->pos < c->len) {
        if (c->pat[c->pos] == ']' && !first) {
            c->pos++;
            int32_t cid = np_re_add_class(c, &cls);
            np_re_emit(c, NP_RE_OP_CLASS, 0, cid, 0);
            return;
        }
        first = false;
        int start_b = -1;
        if (c->pat[c->pos] == '\\') {
            c->pos++;
            if (c->pos >= c->len) np_throw("RegexError: unterminated character class");
            char esc = c->pat[c->pos];
            if (esc == 'd' || esc == 'D' || esc == 'w' || esc == 'W' || esc == 's' || esc == 'S') {
                c->pos++;
                np_re_fill_shorthand(&cls, esc);
                continue;
            }
            start_b = np_re_parse_escape_byte(c);
        } else {
            start_b = (unsigned char)c->pat[c->pos++];
        }

        if (c->pos + 1 < c->len && c->pat[c->pos] == '-' && c->pat[c->pos + 1] != ']') {
            c->pos++; /* skip '-' */
            int end_b = -1;
            if (c->pat[c->pos] == '\\') {
                c->pos++;
                end_b = np_re_parse_escape_byte(c);
            } else {
                end_b = (unsigned char)c->pat[c->pos++];
            }
            if (end_b < start_b) {
                np_throw("RegexError: invalid character range in [...]");
            }
            for (int b = start_b; b <= end_b; ++b) {
                np_re_class_set(&cls, (unsigned char)b);
            }
        } else {
            np_re_class_set(&cls, (unsigned char)start_b);
        }
    }
    np_throw("RegexError: unterminated '[' character class");
}

static void np_re_parse_alt(NpReCompiler* c);

static void np_re_clone_range(NpReCompiler* c, int32_t start, int32_t end) {
    int32_t base = c->inst_len;
    int32_t delta = base - start;
    for (int32_t i = start; i < end; ++i) {
        NpReInst ins = c->insts[i];
        if (ins.op == NP_RE_OP_JMP) {
            ins.x += delta;
        } else if (ins.op == NP_RE_OP_SPLIT) {
            ins.x += delta;
            ins.y += delta;
        }
        np_re_emit(c, ins.op, ins.ch, ins.x, ins.y);
    }
}

static void np_re_parse_atom(NpReCompiler* c) {
    if (c->pos >= c->len) return;
    char ch = c->pat[c->pos];
    if (ch == '(') {
        c->pos++;
        bool non_cap = false;
        if (c->pos + 1 < c->len && c->pat[c->pos] == '?' && c->pat[c->pos + 1] == ':') {
            non_cap = true;
            c->pos += 2;
        }
        int32_t gid = -1;
        if (!non_cap) {
            gid = c->num_groups++;
            if (gid >= NP_RE_MAX_GROUPS) {
                np_throw("RegexError: too many capture groups (max 31)");
            }
            np_re_emit(c, NP_RE_OP_SAVE, 0, gid * 2, 0);
        }
        np_re_parse_alt(c);
        if (c->pos >= c->len || c->pat[c->pos] != ')') {
            np_throw("RegexError: unmatched '(' in pattern");
        }
        c->pos++;
        if (!non_cap) {
            np_re_emit(c, NP_RE_OP_SAVE, 0, gid * 2 + 1, 0);
        }
    } else if (ch == '[') {
        c->pos++;
        np_re_parse_class(c);
    } else if (ch == '.') {
        c->pos++;
        np_re_emit(c, NP_RE_OP_ANY, 0, 0, 0);
    } else if (ch == '^') {
        c->pos++;
        np_re_emit(c, NP_RE_OP_BOL, 0, 0, 0);
    } else if (ch == '$') {
        c->pos++;
        np_re_emit(c, NP_RE_OP_EOL, 0, 0, 0);
    } else if (ch == '\\') {
        c->pos++;
        if (c->pos >= c->len) np_throw("RegexError: trailing backslash in pattern");
        char esc = c->pat[c->pos];
        if (esc == 'b') {
            c->pos++;
            np_re_emit(c, NP_RE_OP_WBOUND, 0, 0, 0);
        } else if (esc == 'B') {
            c->pos++;
            np_re_emit(c, NP_RE_OP_NWBOUND, 0, 0, 0);
        } else if (esc == 'd' || esc == 'D' || esc == 'w' || esc == 'W' || esc == 's' || esc == 'S') {
            c->pos++;
            NpReClass cls;
            memset(&cls, 0, sizeof(cls));
            np_re_fill_shorthand(&cls, esc);
            int32_t cid = np_re_add_class(c, &cls);
            np_re_emit(c, NP_RE_OP_CLASS, 0, cid, 0);
        } else {
            int b = np_re_parse_escape_byte(c);
            np_re_emit(c, NP_RE_OP_LIT, (uint8_t)b, 0, 0);
        }
    } else if (ch == '*' || ch == '+' || ch == '?') {
        np_throwf("RegexError: nothing to repeat before '%c'", ch);
    } else {
        c->pos++;
        np_re_emit(c, NP_RE_OP_LIT, (uint8_t)ch, 0, 0);
    }
}

static bool np_re_parse_braced_quant(NpReCompiler* c, int32_t* out_min, int32_t* out_max) {
    size_t save = c->pos;
    if (c->pos >= c->len || c->pat[c->pos] != '{') return false;
    c->pos++;
    if (c->pos >= c->len || !isdigit((unsigned char)c->pat[c->pos])) {
        c->pos = save;
        return false;
    }
    int32_t min_v = 0;
    while (c->pos < c->len && isdigit((unsigned char)c->pat[c->pos])) {
        min_v = min_v * 10 + (c->pat[c->pos++] - '0');
        if (min_v > 1000) np_throw("RegexError: quantifier repetition count too large");
    }
    int32_t max_v = min_v;
    if (c->pos < c->len && c->pat[c->pos] == ',') {
        c->pos++;
        if (c->pos < c->len && c->pat[c->pos] == '}') {
            max_v = -1; /* unbounded */
        } else if (c->pos < c->len && isdigit((unsigned char)c->pat[c->pos])) {
            max_v = 0;
            while (c->pos < c->len && isdigit((unsigned char)c->pat[c->pos])) {
                max_v = max_v * 10 + (c->pat[c->pos++] - '0');
                if (max_v > 1000) np_throw("RegexError: quantifier repetition count too large");
            }
            if (max_v < min_v) np_throw("RegexError: invalid quantifier range {m,n} with n < m");
        } else {
            np_throw("RegexError: invalid '{...}' quantifier");
        }
    }
    if (c->pos >= c->len || c->pat[c->pos] != '}') {
        np_throw("RegexError: unterminated '{...}' quantifier");
    }
    c->pos++;
    *out_min = min_v;
    *out_max = max_v;
    return true;
}

static void np_re_parse_quant(NpReCompiler* c) {
    int32_t atom_start = c->inst_len;
    np_re_parse_atom(c);
    int32_t atom_end = c->inst_len;
    if (atom_end == atom_start) return;

    while (c->pos < c->len) {
        char q = c->pat[c->pos];
        if (q == '*' || q == '+' || q == '?') {
            c->pos++;
            bool lazy = false;
            if (c->pos < c->len && c->pat[c->pos] == '?') {
                lazy = true;
                c->pos++;
            }
            int32_t len = atom_end - atom_start;
            if (q == '*') {
                /* Shift atom right by 1 to insert SPLIT at atom_start */
                np_re_emit(c, NP_RE_OP_JMP, 0, 0, 0);
                for (int32_t i = atom_end - 1; i >= atom_start; --i) {
                    NpReInst ins = c->insts[i];
                    if (ins.op == NP_RE_OP_JMP) ins.x += 1;
                    else if (ins.op == NP_RE_OP_SPLIT) { ins.x += 1; ins.y += 1; }
                    c->insts[i + 1] = ins;
                }
                int32_t jmp_idx = np_re_emit(c, NP_RE_OP_JMP, 0, atom_start, 0);
                int32_t after = jmp_idx + 1;
                c->insts[atom_start].op = NP_RE_OP_SPLIT;
                c->insts[atom_start].x = lazy ? after : (atom_start + 1);
                c->insts[atom_start].y = lazy ? (atom_start + 1) : after;
                atom_end = after;
            } else if (q == '+') {
                int32_t sp = np_re_emit(c, NP_RE_OP_SPLIT, 0, 0, 0);
                int32_t after = sp + 1;
                c->insts[sp].x = lazy ? after : atom_start;
                c->insts[sp].y = lazy ? atom_start : after;
                atom_end = after;
            } else { /* '?' */
                np_re_emit(c, NP_RE_OP_JMP, 0, 0, 0);
                for (int32_t i = atom_end - 1; i >= atom_start; --i) {
                    NpReInst ins = c->insts[i];
                    if (ins.op == NP_RE_OP_JMP) ins.x += 1;
                    else if (ins.op == NP_RE_OP_SPLIT) { ins.x += 1; ins.y += 1; }
                    c->insts[i + 1] = ins;
                }
                int32_t after = atom_start + 1 + len;
                c->insts[atom_start].op = NP_RE_OP_SPLIT;
                c->insts[atom_start].x = lazy ? after : (atom_start + 1);
                c->insts[atom_start].y = lazy ? (atom_start + 1) : after;
                atom_end = after;
            }
        } else if (q == '{') {
            int32_t min_v = 0, max_v = 0;
            if (!np_re_parse_braced_quant(c, &min_v, &max_v)) break;
            bool lazy = false;
            if (c->pos < c->len && c->pat[c->pos] == '?') {
                lazy = true;
                c->pos++;
            }
            /* Save a snapshot of the atom instructions */
            int32_t alen = atom_end - atom_start;
            NpReInst* saved = (NpReInst*)malloc((size_t)alen * sizeof(NpReInst));
            memcpy(saved, c->insts + atom_start, (size_t)alen * sizeof(NpReInst));
            c->inst_len = atom_start;

            /* Emit min_v mandatory copies */
            for (int32_t k = 0; k < min_v; ++k) {
                int32_t base = c->inst_len;
                int32_t delta = base - atom_start;
                for (int32_t i = 0; i < alen; ++i) {
                    NpReInst ins = saved[i];
                    if (ins.op == NP_RE_OP_JMP) ins.x += delta;
                    else if (ins.op == NP_RE_OP_SPLIT) { ins.x += delta; ins.y += delta; }
                    np_re_emit(c, ins.op, ins.ch, ins.x, ins.y);
                }
            }
            if (max_v < 0) {
                /* Unbounded tail: atom* */
                int32_t sp = np_re_emit(c, NP_RE_OP_SPLIT, 0, 0, 0);
                int32_t body_start = c->inst_len;
                int32_t delta = body_start - atom_start;
                for (int32_t i = 0; i < alen; ++i) {
                    NpReInst ins = saved[i];
                    if (ins.op == NP_RE_OP_JMP) ins.x += delta;
                    else if (ins.op == NP_RE_OP_SPLIT) { ins.x += delta; ins.y += delta; }
                    np_re_emit(c, ins.op, ins.ch, ins.x, ins.y);
                }
                int32_t jmp = np_re_emit(c, NP_RE_OP_JMP, 0, sp, 0);
                int32_t after = jmp + 1;
                c->insts[sp].x = lazy ? after : body_start;
                c->insts[sp].y = lazy ? body_start : after;
            } else {
                /* Emit (max_v - min_v) optional copies */
                for (int32_t k = min_v; k < max_v; ++k) {
                    int32_t sp = np_re_emit(c, NP_RE_OP_SPLIT, 0, 0, 0);
                    int32_t body_start = c->inst_len;
                    int32_t delta = body_start - atom_start;
                    for (int32_t i = 0; i < alen; ++i) {
                        NpReInst ins = saved[i];
                        if (ins.op == NP_RE_OP_JMP) ins.x += delta;
                        else if (ins.op == NP_RE_OP_SPLIT) { ins.x += delta; ins.y += delta; }
                        np_re_emit(c, ins.op, ins.ch, ins.x, ins.y);
                    }
                    int32_t after = c->inst_len;
                    c->insts[sp].x = lazy ? after : body_start;
                    c->insts[sp].y = lazy ? body_start : after;
                }
            }
            free(saved);
            atom_end = c->inst_len;
        } else {
            break;
        }
    }
    (void)np_re_clone_range;
}

static void np_re_parse_concat(NpReCompiler* c) {
    while (c->pos < c->len && c->pat[c->pos] != '|' && c->pat[c->pos] != ')') {
        np_re_parse_quant(c);
    }
}

static void np_re_parse_alt(NpReCompiler* c) {
    int32_t left_start = c->inst_len;
    np_re_parse_concat(c);
    if (c->pos >= c->len || c->pat[c->pos] != '|') return;

    int32_t left_end = c->inst_len;
    /* Shift left branch right by 1 for SPLIT */
    np_re_emit(c, NP_RE_OP_JMP, 0, 0, 0);
    for (int32_t i = left_end - 1; i >= left_start; --i) {
        NpReInst ins = c->insts[i];
        if (ins.op == NP_RE_OP_JMP) ins.x += 1;
        else if (ins.op == NP_RE_OP_SPLIT) { ins.x += 1; ins.y += 1; }
        c->insts[i + 1] = ins;
    }
    int32_t jmp_idx = np_re_emit(c, NP_RE_OP_JMP, 0, 0, 0);
    c->pos++; /* skip '|' */
    int32_t right_start = c->inst_len;
    np_re_parse_alt(c);
    int32_t after = c->inst_len;

    c->insts[left_start].op = NP_RE_OP_SPLIT;
    c->insts[left_start].x = left_start + 1;
    c->insts[left_start].y = right_start;
    c->insts[jmp_idx].x = after;
}

void* np_re_compile(const char* pattern, int64_t flags) {
    if (!pattern) pattern = "";
    NpReCompiler c;
    memset(&c, 0, sizeof(c));
    c.pat = pattern;
    c.len = strlen(pattern);
    c.flags = flags;
    c.num_groups = 1; /* group 0 = full match */

    np_re_emit(&c, NP_RE_OP_SAVE, 0, 0, 0);
    np_re_parse_alt(&c);
    if (c.pos < c.len) {
        np_throwf("RegexError: unexpected '%c' in pattern", c.pat[c.pos]);
    }
    np_re_emit(&c, NP_RE_OP_SAVE, 0, 1, 0);
    np_re_emit(&c, NP_RE_OP_MATCH, 0, 0, 0);

    NpRegex* re = (NpRegex*)np_alloc((int64_t)sizeof(NpRegex));
    re->insts = c.insts;
    re->inst_len = c.inst_len;
    re->classes = c.classes;
    re->class_len = c.class_len;
    re->num_groups = c.num_groups;
    re->flags = flags;
    return re;
}

typedef struct NpReState {
    int32_t pc;
    int64_t sp;
    int64_t saved[NP_RE_MAX_SLOTS];
} NpReState;

static bool np_re_vm_run(
    const NpRegex* re,
    const char* text,
    int64_t tlen,
    int64_t start_pos,
    int64_t out_saved[NP_RE_MAX_SLOTS]
) {
    bool icase = (re->flags & NP_RE_IGNORECASE) != 0;
    bool mline = (re->flags & NP_RE_MULTILINE) != 0;
    bool dotall = (re->flags & NP_RE_DOTALL) != 0;

    int32_t cap = 64;
    int32_t top = 0;
    NpReState* stack = (NpReState*)malloc((size_t)cap * sizeof(NpReState));
    if (!stack) return false;

    stack[0].pc = 0;
    stack[0].sp = start_pos;
    for (int i = 0; i < NP_RE_MAX_SLOTS; ++i) stack[0].saved[i] = -1;
    top = 1;

    int steps = 0;
    bool matched = false;
    while (top > 0) {
        if (++steps > NP_RE_MAX_STEPS) {
            free(stack);
            np_throw("RegexError: regex execution step limit exceeded");
        }
        NpReState st = stack[--top];
        while (st.pc >= 0 && st.pc < re->inst_len) {
            const NpReInst* ins = &re->insts[st.pc];
            switch (ins->op) {
                case NP_RE_OP_LIT: {
                    if (st.sp >= tlen) goto fail_state;
                    unsigned char tc = (unsigned char)text[st.sp];
                    unsigned char pc_ch = ins->ch;
                    if (icase) {
                        if (tc >= 'A' && tc <= 'Z') tc = (unsigned char)(tc + 32);
                        if (pc_ch >= 'A' && pc_ch <= 'Z') pc_ch = (unsigned char)(pc_ch + 32);
                    }
                    if (tc != pc_ch) goto fail_state;
                    st.sp++;
                    st.pc++;
                    break;
                }
                case NP_RE_OP_ANY: {
                    if (st.sp >= tlen) goto fail_state;
                    if (!dotall && text[st.sp] == '\n') goto fail_state;
                    st.sp++;
                    st.pc++;
                    break;
                }
                case NP_RE_OP_CLASS: {
                    if (st.sp >= tlen) goto fail_state;
                    if (!np_re_class_test(&re->classes[ins->x], (unsigned char)text[st.sp], icase)) {
                        goto fail_state;
                    }
                    st.sp++;
                    st.pc++;
                    break;
                }
                case NP_RE_OP_BOL: {
                    bool ok = (st.sp == 0) || (mline && st.sp > 0 && text[st.sp - 1] == '\n');
                    if (!ok) goto fail_state;
                    st.pc++;
                    break;
                }
                case NP_RE_OP_EOL: {
                    bool ok = (st.sp == tlen) || (mline && st.sp < tlen && text[st.sp] == '\n');
                    if (!ok) goto fail_state;
                    st.pc++;
                    break;
                }
                case NP_RE_OP_WBOUND:
                case NP_RE_OP_NWBOUND: {
                    bool left_w = (st.sp > 0) && np_re_is_word_byte((unsigned char)text[st.sp - 1]);
                    bool right_w = (st.sp < tlen) && np_re_is_word_byte((unsigned char)text[st.sp]);
                    bool is_b = (left_w != right_w);
                    if (ins->op == NP_RE_OP_WBOUND ? !is_b : is_b) goto fail_state;
                    st.pc++;
                    break;
                }
                case NP_RE_OP_JMP:
                    st.pc = ins->x;
                    break;
                case NP_RE_OP_SPLIT: {
                    if (top >= cap) {
                        cap *= 2;
                        NpReState* ns = (NpReState*)realloc(stack, (size_t)cap * sizeof(NpReState));
                        if (!ns) {
                            free(stack);
                            np_throw("RegexError: out of memory in regex VM");
                        }
                        stack = ns;
                    }
                    stack[top] = st;
                    stack[top].pc = ins->y;
                    top++;
                    st.pc = ins->x;
                    break;
                }
                case NP_RE_OP_SAVE:
                    if (ins->x >= 0 && ins->x < NP_RE_MAX_SLOTS) {
                        st.saved[ins->x] = st.sp;
                    }
                    st.pc++;
                    break;
                case NP_RE_OP_MATCH:
                    memcpy(out_saved, st.saved, sizeof(st.saved));
                    matched = true;
                    goto done_vm;
                default:
                    goto fail_state;
            }
        }
    fail_state:
        continue;
    }

done_vm:
    free(stack);
    return matched;
}

void* np_re_exec(void* re_h, const char* text, int64_t start_pos, int64_t anchored) {
    NpRegex* re = (NpRegex*)re_h;
    if (!re) np_throw("RegexError: null regex handle");
    if (!text) text = "";
    int64_t tlen = (int64_t)strlen(text);
    if (start_pos < 0) start_pos = 0;
    if (start_pos > tlen) return NULL;

    int64_t saved[NP_RE_MAX_SLOTS];
    if (anchored) {
        if (!np_re_vm_run(re, text, tlen, start_pos, saved)) return NULL;
    } else {
        bool ok = false;
        for (int64_t p = start_pos; p <= tlen; ++p) {
            if (np_re_vm_run(re, text, tlen, p, saved)) {
                ok = true;
                break;
            }
        }
        if (!ok) return NULL;
    }

    NpReMatch* m = (NpReMatch*)np_alloc((int64_t)sizeof(NpReMatch));
    m->num_groups = re->num_groups;
    for (int i = 0; i < re->num_groups && i < NP_RE_MAX_GROUPS; ++i) {
        m->starts[i] = saved[i * 2];
        m->ends[i] = saved[i * 2 + 1];
    }
    return m;
}

int64_t np_re_group_count(void* m_h) {
    NpReMatch* m = (NpReMatch*)m_h;
    return m ? (int64_t)m->num_groups : 0;
}

int64_t np_re_group_start(void* m_h, int64_t idx) {
    NpReMatch* m = (NpReMatch*)m_h;
    if (!m || idx < 0 || idx >= m->num_groups) return -1;
    return m->starts[idx];
}

int64_t np_re_group_end(void* m_h, int64_t idx) {
    NpReMatch* m = (NpReMatch*)m_h;
    if (!m || idx < 0 || idx >= m->num_groups) return -1;
    return m->ends[idx];
}

char* np_re_escape(const char* s) {
    if (!s) return np_strdup_gc("");
    size_t len = strlen(s);
    char* out = (char*)np_alloc((int64_t)(len * 2 + 1));
    size_t j = 0;
    for (size_t i = 0; i < len; ++i) {
        char c = s[i];
        if (strchr("\\.^$*+?()[]{}|", c) != NULL) {
            out[j++] = '\\';
        }
        out[j++] = c;
    }
    out[j] = '\0';
    return out;
}


/* =========================================================================
 * Milestone 14: Dynamic SQLite3 Database Runtime (std/db)
 * ========================================================================= */

#define NP_SQLITE_OK         0
#define NP_SQLITE_ROW        100
#define NP_SQLITE_DONE       101
#define NP_SQLITE_TRANSIENT  ((void (*)(void*))-1)

typedef int (*np_sq_open_fn)(const char*, void**);
typedef int (*np_sq_close_fn)(void*);
typedef const char* (*np_sq_errmsg_fn)(void*);
typedef int (*np_sq_exec_fn)(void*, const char*, void*, void*, char**);
typedef void (*np_sq_free_fn)(void*);
typedef int (*np_sq_prepare_v2_fn)(void*, const char*, int, void**, const char**);
typedef int (*np_sq_finalize_fn)(void*);
typedef int (*np_sq_step_fn)(void*);
typedef int (*np_sq_bind_null_fn)(void*, int);
typedef int (*np_sq_bind_int64_fn)(void*, int, int64_t);
typedef int (*np_sq_bind_double_fn)(void*, int, double);
typedef int (*np_sq_bind_text_fn)(void*, int, const char*, int, void (*)(void*));
typedef int (*np_sq_bind_blob_fn)(void*, int, const void*, int, void (*)(void*));
typedef int (*np_sq_col_count_fn)(void*);
typedef const char* (*np_sq_col_name_fn)(void*, int);
typedef int (*np_sq_col_type_fn)(void*, int);
typedef int64_t (*np_sq_col_int64_fn)(void*, int);
typedef double (*np_sq_col_double_fn)(void*, int);
typedef const unsigned char* (*np_sq_col_text_fn)(void*, int);
typedef const void* (*np_sq_col_blob_fn)(void*, int);
typedef int (*np_sq_col_bytes_fn)(void*, int);
typedef int64_t (*np_sq_last_rowid_fn)(void*);
typedef int (*np_sq_changes_fn)(void*);

typedef struct NpSqliteApi {
    void* lib;
    np_sq_open_fn open;
    np_sq_close_fn close;
    np_sq_errmsg_fn errmsg;
    np_sq_exec_fn exec;
    np_sq_free_fn sq_free;
    np_sq_prepare_v2_fn prepare_v2;
    np_sq_finalize_fn finalize;
    np_sq_step_fn step;
    np_sq_bind_null_fn bind_null;
    np_sq_bind_int64_fn bind_int64;
    np_sq_bind_double_fn bind_double;
    np_sq_bind_text_fn bind_text;
    np_sq_bind_blob_fn bind_blob;
    np_sq_col_count_fn col_count;
    np_sq_col_name_fn col_name;
    np_sq_col_type_fn col_type;
    np_sq_col_int64_fn col_int64;
    np_sq_col_double_fn col_double;
    np_sq_col_text_fn col_text;
    np_sq_col_blob_fn col_blob;
    np_sq_col_bytes_fn col_bytes;
    np_sq_last_rowid_fn last_rowid;
    np_sq_changes_fn changes;
} NpSqliteApi;

typedef struct NpDbConn {
    NpSqliteApi api;
    void* db;
} NpDbConn;

static void* np_db_sym_req(void* lib, const char* name) {
    void* p = np_ffi_dlsym(lib, name);
    if (!p) {
        np_throwf("DbError: SQLite library missing symbol '%s'", name);
    }
    return p;
}

static bool np_db_load_api(NpSqliteApi* api, const char* lib_path) {
    memset(api, 0, sizeof(*api));
    void* lib = NULL;
    if (lib_path && lib_path[0] != '\0') {
        lib = np_ffi_dlopen(lib_path);
        if (!lib) {
            np_throwf("DbError: failed to load SQLite library '%s'", lib_path);
        }
    } else {
#ifdef _WIN32
        const char* cands[] = {"sqlite3.dll", "winsqlite3.dll", NULL};
#elif defined(__APPLE__)
        const char* cands[] = {"libsqlite3.dylib", "/usr/lib/libsqlite3.dylib", NULL};
#else
        const char* cands[] = {"libsqlite3.so.0", "libsqlite3.so", NULL};
#endif
        for (int i = 0; cands[i] != NULL; ++i) {
            lib = np_ffi_dlopen(cands[i]);
            if (lib) break;
        }
        if (!lib) {
            np_throw("DbError: could not load SQLite library (tried sqlite3.dll / winsqlite3.dll / libsqlite3.so)");
        }
    }

    api->lib = lib;
    {
        typedef int (*np_sq_init_fn)(void);
        np_sq_init_fn init_fn = (np_sq_init_fn)np_ffi_dlsym(lib, "sqlite3_initialize");
        if (init_fn) {
            int irc = init_fn();
            if (irc != NP_SQLITE_OK) {
                np_throwf("DbError: sqlite3_initialize failed (%d)", irc);
            }
        }
    }
    api->open = (np_sq_open_fn)np_db_sym_req(lib, "sqlite3_open");
    api->close = (np_sq_close_fn)np_ffi_dlsym(lib, "sqlite3_close_v2");
    if (!api->close) api->close = (np_sq_close_fn)np_db_sym_req(lib, "sqlite3_close");
    api->errmsg = (np_sq_errmsg_fn)np_db_sym_req(lib, "sqlite3_errmsg");
    api->exec = (np_sq_exec_fn)np_db_sym_req(lib, "sqlite3_exec");
    api->sq_free = (np_sq_free_fn)np_db_sym_req(lib, "sqlite3_free");
    api->prepare_v2 = (np_sq_prepare_v2_fn)np_db_sym_req(lib, "sqlite3_prepare_v2");
    api->finalize = (np_sq_finalize_fn)np_db_sym_req(lib, "sqlite3_finalize");
    api->step = (np_sq_step_fn)np_db_sym_req(lib, "sqlite3_step");
    api->bind_null = (np_sq_bind_null_fn)np_db_sym_req(lib, "sqlite3_bind_null");
    api->bind_int64 = (np_sq_bind_int64_fn)np_db_sym_req(lib, "sqlite3_bind_int64");
    api->bind_double = (np_sq_bind_double_fn)np_db_sym_req(lib, "sqlite3_bind_double");
    api->bind_text = (np_sq_bind_text_fn)np_db_sym_req(lib, "sqlite3_bind_text");
    api->bind_blob = (np_sq_bind_blob_fn)np_db_sym_req(lib, "sqlite3_bind_blob");
    api->col_count = (np_sq_col_count_fn)np_db_sym_req(lib, "sqlite3_column_count");
    api->col_name = (np_sq_col_name_fn)np_db_sym_req(lib, "sqlite3_column_name");
    api->col_type = (np_sq_col_type_fn)np_db_sym_req(lib, "sqlite3_column_type");
    api->col_int64 = (np_sq_col_int64_fn)np_db_sym_req(lib, "sqlite3_column_int64");
    api->col_double = (np_sq_col_double_fn)np_db_sym_req(lib, "sqlite3_column_double");
    api->col_text = (np_sq_col_text_fn)np_db_sym_req(lib, "sqlite3_column_text");
    api->col_blob = (np_sq_col_blob_fn)np_db_sym_req(lib, "sqlite3_column_blob");
    api->col_bytes = (np_sq_col_bytes_fn)np_db_sym_req(lib, "sqlite3_column_bytes");
    api->last_rowid = (np_sq_last_rowid_fn)np_db_sym_req(lib, "sqlite3_last_insert_rowid");
    api->changes = (np_sq_changes_fn)np_db_sym_req(lib, "sqlite3_changes");
    return true;
}

static NpDbConn* np_db_req_conn(void* h) {
    NpDbConn* c = (NpDbConn*)h;
    if (!c || !c->db) {
        np_throw("DbError: database connection is closed");
    }
    return c;
}

void* np_db_open(const char* path, const char* lib_path) {
    if (!path || path[0] == '\0') path = ":memory:";
    NpSqliteApi api;
    np_db_load_api(&api, lib_path);
    void* db = NULL;
    int rc = api.open(path, &db);
    if (rc != NP_SQLITE_OK) {
        const char* msg = db ? api.errmsg(db) : "failed opening database";
        char buf[512];
        snprintf(buf, sizeof(buf), "DbError: %s", msg ? msg : "open failed");
        if (db) api.close(db);
        np_throwf("%s", buf);
    }
    NpDbConn* conn = (NpDbConn*)malloc(sizeof(NpDbConn));
    if (!conn) {
        api.close(db);
        fprintf(stderr, "NewPy Runtime Error: out of memory allocating DbConn\n");
        exit(1);
    }
    conn->api = api;
    conn->db = db;
    return conn;
}

void np_db_close(void* h) {
    NpDbConn* c = (NpDbConn*)h;
    if (!c) return;
    if (c->db) {
        c->api.close(c->db);
        c->db = NULL;
    }
    free(c);
}

void np_db_exec(void* h, const char* sql) {
    NpDbConn* c = np_db_req_conn(h);
    if (!sql) sql = "";
    char* errmsg = NULL;
    int rc = c->api.exec(c->db, sql, NULL, NULL, &errmsg);
    if (rc != NP_SQLITE_OK) {
        char buf[512];
        snprintf(buf, sizeof(buf), "DbError: %s", errmsg ? errmsg : c->api.errmsg(c->db));
        if (errmsg) c->api.sq_free(errmsg);
        np_throwf("%s", buf);
    }
}

int64_t np_db_last_insert_id(void* h) {
    NpDbConn* c = np_db_req_conn(h);
    return c->api.last_rowid(c->db);
}

int64_t np_db_changes(void* h) {
    NpDbConn* c = np_db_req_conn(h);
    return (int64_t)c->api.changes(c->db);
}

void* np_db_prepare(void* h, const char* sql) {
    NpDbConn* c = np_db_req_conn(h);
    if (!sql) sql = "";
    void* stmt = NULL;
    int rc = c->api.prepare_v2(c->db, sql, -1, &stmt, NULL);
    if (rc != NP_SQLITE_OK) {
        np_throwf("DbError: %s", c->api.errmsg(c->db));
    }
    return stmt;
}

void np_db_finalize(void* h, void* stmt) {
    NpDbConn* c = (NpDbConn*)h;
    if (!c || !stmt) return;
    c->api.finalize(stmt);
}

void np_db_bind_null(void* h, void* stmt, int64_t idx) {
    NpDbConn* c = np_db_req_conn(h);
    if (c->api.bind_null(stmt, (int)idx) != NP_SQLITE_OK) {
        np_throwf("DbError: %s", c->api.errmsg(c->db));
    }
}

void np_db_bind_int(void* h, void* stmt, int64_t idx, int64_t val) {
    NpDbConn* c = np_db_req_conn(h);
    if (c->api.bind_int64(stmt, (int)idx, val) != NP_SQLITE_OK) {
        np_throwf("DbError: %s", c->api.errmsg(c->db));
    }
}

void np_db_bind_float(void* h, void* stmt, int64_t idx, double val) {
    NpDbConn* c = np_db_req_conn(h);
    if (c->api.bind_double(stmt, (int)idx, val) != NP_SQLITE_OK) {
        np_throwf("DbError: %s", c->api.errmsg(c->db));
    }
}

void np_db_bind_str(void* h, void* stmt, int64_t idx, const char* val) {
    NpDbConn* c = np_db_req_conn(h);
    if (!val) val = "";
    if (c->api.bind_text(stmt, (int)idx, val, -1, NP_SQLITE_TRANSIENT) != NP_SQLITE_OK) {
        np_throwf("DbError: %s", c->api.errmsg(c->db));
    }
}

void np_db_bind_bytes(void* h, void* stmt, int64_t idx, const void* data, int64_t len) {
    NpDbConn* c = np_db_req_conn(h);
    if (len < 0) len = 0;
    const void* src = (len > 0 && data) ? data : "";
    if (c->api.bind_blob(stmt, (int)idx, src, (int)len, NP_SQLITE_TRANSIENT) != NP_SQLITE_OK) {
        np_throwf("DbError: %s", c->api.errmsg(c->db));
    }
}

int64_t np_db_step(void* h, void* stmt) {
    NpDbConn* c = np_db_req_conn(h);
    int rc = c->api.step(stmt);
    if (rc == NP_SQLITE_ROW) return 1;
    if (rc == NP_SQLITE_DONE) return 0;
    np_throwf("DbError: %s", c->api.errmsg(c->db));
    return 0;
}

int64_t np_db_col_count(void* h, void* stmt) {
    NpDbConn* c = np_db_req_conn(h);
    return (int64_t)c->api.col_count(stmt);
}

char* np_db_col_name(void* h, void* stmt, int64_t idx) {
    NpDbConn* c = np_db_req_conn(h);
    const char* n = c->api.col_name(stmt, (int)idx);
    return np_strdup_gc(n ? n : "");
}

int64_t np_db_col_type(void* h, void* stmt, int64_t idx) {
    NpDbConn* c = np_db_req_conn(h);
    return (int64_t)c->api.col_type(stmt, (int)idx);
}

int64_t np_db_col_int(void* h, void* stmt, int64_t idx) {
    NpDbConn* c = np_db_req_conn(h);
    return c->api.col_int64(stmt, (int)idx);
}

double np_db_col_float(void* h, void* stmt, int64_t idx) {
    NpDbConn* c = np_db_req_conn(h);
    return c->api.col_double(stmt, (int)idx);
}

char* np_db_col_str(void* h, void* stmt, int64_t idx) {
    NpDbConn* c = np_db_req_conn(h);
    const unsigned char* s = c->api.col_text(stmt, (int)idx);
    return np_strdup_gc(s ? (const char*)s : "");
}

int64_t np_db_col_bytes_len(void* h, void* stmt, int64_t idx) {
    NpDbConn* c = np_db_req_conn(h);
    return (int64_t)c->api.col_bytes(stmt, (int)idx);
}

void np_db_col_bytes_copy(void* h, void* stmt, int64_t idx, void* dst, int64_t len) {
    NpDbConn* c = np_db_req_conn(h);
    if (!dst || len <= 0) return;
    const void* blob = c->api.col_blob(stmt, (int)idx);
    if (blob) {
        memcpy(dst, blob, (size_t)len);
    }
}

/* =========================================================================
 * Milestone 16: DateTime, Base64, SHA-256, HMAC-SHA256, UUIDv4
 * ========================================================================= */
#include <time.h>

static NpList* np_dt_tm_to_list(const struct tm* t) {
    NpList* lst = np_list_new(8);
    int wday = (t->tm_wday + 6) % 7; /* 0=Monday .. 6=Sunday */
    np_list_push(lst, (int64_t)(t->tm_year + 1900));
    np_list_push(lst, (int64_t)(t->tm_mon + 1));
    np_list_push(lst, (int64_t)t->tm_mday);
    np_list_push(lst, (int64_t)t->tm_hour);
    np_list_push(lst, (int64_t)t->tm_min);
    np_list_push(lst, (int64_t)t->tm_sec);
    np_list_push(lst, (int64_t)wday);
    np_list_push(lst, (int64_t)(t->tm_yday + 1));
    return lst;
}

static int np_dt_ts_to_tm(int64_t ts, int64_t is_utc, struct tm* out) {
    time_t tt = (time_t)ts;
#ifdef _WIN32
    errno_t rc = is_utc ? gmtime_s(out, &tt) : localtime_s(out, &tt);
    return rc == 0;
#else
    struct tm* r = is_utc ? gmtime_r(&tt, out) : localtime_r(&tt, out);
    return r != NULL;
#endif
}

NpList* np_dt_from_timestamp(int64_t ts, int64_t is_utc) {
    struct tm t;
    if (!np_dt_ts_to_tm(ts, is_utc, &t)) {
        np_throw("ValueError: timestamp out of range");
    }
    return np_dt_tm_to_list(&t);
}

NpList* np_dt_now_parts(int64_t is_utc) {
    time_t now = time(NULL);
    return np_dt_from_timestamp((int64_t)now, is_utc);
}

int64_t np_dt_to_timestamp(int64_t year, int64_t month, int64_t day,
                           int64_t hour, int64_t minute, int64_t second,
                           int64_t is_utc) {
    struct tm t;
    memset(&t, 0, sizeof(t));
    t.tm_year = (int)(year - 1900);
    t.tm_mon = (int)(month - 1);
    t.tm_mday = (int)day;
    t.tm_hour = (int)hour;
    t.tm_min = (int)minute;
    t.tm_sec = (int)second;
    t.tm_isdst = -1;
    time_t res;
    if (is_utc) {
#ifdef _WIN32
        res = _mkgmtime(&t);
#else
        res = timegm(&t);
#endif
    } else {
        res = mktime(&t);
    }
    return (int64_t)res;
}

char* np_dt_format(int64_t ts, int64_t is_utc, const char* fmt) {
    struct tm t;
    if (!np_dt_ts_to_tm(ts, is_utc, &t)) {
        np_throw("ValueError: timestamp out of range");
    }
    char buf[512];
    size_t n = strftime(buf, sizeof(buf), fmt ? fmt : "", &t);
    if (n == 0 && fmt && fmt[0] != '\0') {
        return np_strdup_gc("");
    }
    buf[n] = '\0';
    return np_strdup_gc(buf);
}

/* ---- Base64 (RFC 4648) ---- */
static const char np_b64_enc_tbl[65] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

char* np_b64_encode(NpBytes* b) {
    int64_t len = b ? b->len : 0;
    const uint8_t* src = b ? b->data : (const uint8_t*)"";
    int64_t out_len = ((len + 2) / 3) * 4;
    char* out = (char*)np_alloc(out_len + 1);
    int64_t i = 0, j = 0;
    while (i + 3 <= len) {
        uint32_t v = ((uint32_t)src[i] << 16) | ((uint32_t)src[i + 1] << 8) | (uint32_t)src[i + 2];
        out[j++] = np_b64_enc_tbl[(v >> 18) & 63];
        out[j++] = np_b64_enc_tbl[(v >> 12) & 63];
        out[j++] = np_b64_enc_tbl[(v >> 6) & 63];
        out[j++] = np_b64_enc_tbl[v & 63];
        i += 3;
    }
    if (i < len) {
        uint32_t v = (uint32_t)src[i] << 16;
        if (i + 1 < len) v |= (uint32_t)src[i + 1] << 8;
        out[j++] = np_b64_enc_tbl[(v >> 18) & 63];
        out[j++] = np_b64_enc_tbl[(v >> 12) & 63];
        out[j++] = (i + 1 < len) ? np_b64_enc_tbl[(v >> 6) & 63] : '=';
        out[j++] = '=';
    }
    out[j] = '\0';
    return out;
}

static int np_b64_val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

NpBytes* np_b64_decode(const char* s) {
    if (!s) return np_bytes_new(0);
    size_t slen = strlen(s);
    /* Strip ASCII whitespace */
    uint8_t* clean = (uint8_t*)malloc(slen + 1);
    if (!clean) np_throw("MemoryError: out of memory");
    size_t clen = 0;
    for (size_t i = 0; i < slen; ++i) {
        unsigned char ch = (unsigned char)s[i];
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') continue;
        clean[clen++] = ch;
    }
    if (clen % 4 != 0) {
        free(clean);
        np_throw("ValueError: invalid base64 length");
    }
    if (clen == 0) {
        free(clean);
        return np_bytes_new(0);
    }
    size_t pad = 0;
    if (clean[clen - 1] == '=') pad++;
    if (clean[clen - 2] == '=') pad++;
    size_t out_len = (clen / 4) * 3 - pad;
    NpBytes* out = np_bytes_new((int64_t)out_len);
    size_t oi = 0;
    for (size_t i = 0; i < clen; i += 4) {
        int a = np_b64_val(clean[i]);
        int b = np_b64_val(clean[i + 1]);
        int c = (clean[i + 2] == '=') ? 0 : np_b64_val(clean[i + 2]);
        int d = (clean[i + 3] == '=') ? 0 : np_b64_val(clean[i + 3]);
        if (a < 0 || b < 0 || c < 0 || d < 0) {
            free(clean);
            np_throw("ValueError: invalid base64 character");
        }
        uint32_t v = ((uint32_t)a << 18) | ((uint32_t)b << 12) | ((uint32_t)c << 6) | (uint32_t)d;
        if (oi < out_len) out->data[oi++] = (uint8_t)((v >> 16) & 0xFF);
        if (oi < out_len) out->data[oi++] = (uint8_t)((v >> 8) & 0xFF);
        if (oi < out_len) out->data[oi++] = (uint8_t)(v & 0xFF);
    }
    free(clean);
    return out;
}

/* ---- SHA-256 (FIPS 180-4) & HMAC-SHA256 (RFC 2104) ---- */
typedef struct {
    uint32_t h[8];
    uint64_t bitlen;
    uint8_t buf[64];
    size_t buflen;
} NpSha256Ctx;

static const uint32_t np_sha256_k[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
};

static uint32_t np_rotr32(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }

static void np_sha256_compress(NpSha256Ctx* ctx, const uint8_t blk[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
        w[i] = ((uint32_t)blk[i * 4] << 24) | ((uint32_t)blk[i * 4 + 1] << 16) |
               ((uint32_t)blk[i * 4 + 2] << 8) | (uint32_t)blk[i * 4 + 3];
    }
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = np_rotr32(w[i - 15], 7) ^ np_rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = np_rotr32(w[i - 2], 17) ^ np_rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = ctx->h[0], b = ctx->h[1], c = ctx->h[2], d = ctx->h[3];
    uint32_t e = ctx->h[4], f = ctx->h[5], g = ctx->h[6], h = ctx->h[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t S1 = np_rotr32(e, 6) ^ np_rotr32(e, 11) ^ np_rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + np_sha256_k[i] + w[i];
        uint32_t S0 = np_rotr32(a, 2) ^ np_rotr32(a, 13) ^ np_rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    ctx->h[0] += a; ctx->h[1] += b; ctx->h[2] += c; ctx->h[3] += d;
    ctx->h[4] += e; ctx->h[5] += f; ctx->h[6] += g; ctx->h[7] += h;
}

static void np_sha256_init(NpSha256Ctx* ctx) {
    ctx->h[0] = 0x6a09e667u; ctx->h[1] = 0xbb67ae85u; ctx->h[2] = 0x3c6ef372u; ctx->h[3] = 0xa54ff53au;
    ctx->h[4] = 0x510e527fu; ctx->h[5] = 0x9b05688cu; ctx->h[6] = 0x1f83d9abu; ctx->h[7] = 0x5be0cd19u;
    ctx->bitlen = 0;
    ctx->buflen = 0;
}

static void np_sha256_update(NpSha256Ctx* ctx, const uint8_t* data, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        ctx->buf[ctx->buflen++] = data[i];
        if (ctx->buflen == 64) {
            np_sha256_compress(ctx, ctx->buf);
            ctx->bitlen += 512;
            ctx->buflen = 0;
        }
    }
}

static void np_sha256_final(NpSha256Ctx* ctx, uint8_t out[32]) {
    ctx->bitlen += (uint64_t)ctx->buflen * 8;
    ctx->buf[ctx->buflen++] = 0x80;
    if (ctx->buflen > 56) {
        while (ctx->buflen < 64) ctx->buf[ctx->buflen++] = 0;
        np_sha256_compress(ctx, ctx->buf);
        ctx->buflen = 0;
    }
    while (ctx->buflen < 56) ctx->buf[ctx->buflen++] = 0;
    for (int i = 7; i >= 0; --i) {
        ctx->buf[56 + (7 - i)] = (uint8_t)((ctx->bitlen >> (i * 8)) & 0xFF);
    }
    np_sha256_compress(ctx, ctx->buf);
    for (int i = 0; i < 8; ++i) {
        out[i * 4 + 0] = (uint8_t)((ctx->h[i] >> 24) & 0xFF);
        out[i * 4 + 1] = (uint8_t)((ctx->h[i] >> 16) & 0xFF);
        out[i * 4 + 2] = (uint8_t)((ctx->h[i] >> 8) & 0xFF);
        out[i * 4 + 3] = (uint8_t)(ctx->h[i] & 0xFF);
    }
}

NpBytes* np_sha256(NpBytes* data) {
    NpSha256Ctx ctx;
    np_sha256_init(&ctx);
    if (data && data->len > 0) {
        np_sha256_update(&ctx, data->data, (size_t)data->len);
    }
    NpBytes* out = np_bytes_new(32);
    np_sha256_final(&ctx, out->data);
    return out;
}

NpBytes* np_hmac_sha256(NpBytes* key, NpBytes* msg) {
    uint8_t kblk[64];
    memset(kblk, 0, sizeof(kblk));
    size_t klen = key ? (size_t)key->len : 0;
    if (klen > 64) {
        NpSha256Ctx kctx;
        np_sha256_init(&kctx);
        np_sha256_update(&kctx, key->data, klen);
        np_sha256_final(&kctx, kblk);
    } else if (klen > 0) {
        memcpy(kblk, key->data, klen);
    }
    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; ++i) {
        ipad[i] = (uint8_t)(kblk[i] ^ 0x36);
        opad[i] = (uint8_t)(kblk[i] ^ 0x5c);
    }
    uint8_t inner[32];
    NpSha256Ctx ictx;
    np_sha256_init(&ictx);
    np_sha256_update(&ictx, ipad, 64);
    if (msg && msg->len > 0) {
        np_sha256_update(&ictx, msg->data, (size_t)msg->len);
    }
    np_sha256_final(&ictx, inner);

    NpBytes* out = np_bytes_new(32);
    NpSha256Ctx octx;
    np_sha256_init(&octx);
    np_sha256_update(&octx, opad, 64);
    np_sha256_update(&octx, inner, 32);
    np_sha256_final(&octx, out->data);
    return out;
}

/* ---- UUIDv4 ---- */
static void np_os_random_bytes(uint8_t* dst, size_t n) {
#ifdef _WIN32
    typedef BOOLEAN (WINAPI *RtlGenRandomFn)(PVOID, ULONG);
    static RtlGenRandomFn fn = NULL;
    static int tried = 0;
    if (!tried) {
        tried = 1;
        HMODULE adv = LoadLibraryA("advapi32.dll");
        if (adv) fn = (RtlGenRandomFn)GetProcAddress(adv, "SystemFunction036");
    }
    if (fn && fn(dst, (ULONG)n)) return;
#else
    FILE* f = fopen("/dev/urandom", "rb");
    if (f) {
        size_t got = fread(dst, 1, n, f);
        fclose(f);
        if (got == n) return;
    }
#endif
    uint64_t st = (uint64_t)time(NULL) ^ ((uint64_t)(uintptr_t)dst << 13) ^ 0x9e3779b97f4a7c15ULL;
    for (size_t i = 0; i < n; ++i) {
        st ^= st >> 12; st ^= st << 25; st ^= st >> 27;
        dst[i] = (uint8_t)((st * 2685821657736338717ULL) >> 56);
    }
}

char* np_uuid4(void) {
    uint8_t b[16];
    np_os_random_bytes(b, 16);
    b[6] = (uint8_t)((b[6] & 0x0F) | 0x40); /* version 4 */
    b[8] = (uint8_t)((b[8] & 0x3F) | 0x80); /* variant RFC 4122 */
    char buf[37];
    snprintf(buf, sizeof(buf),
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
             b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
    return np_strdup_gc(buf);
}

int64_t np_dt_now_ts(void) {
    return (int64_t)time(NULL);
}

char* np_dt_parts_str(int64_t ts, int64_t is_utc) {
    struct tm t;
    if (!np_dt_ts_to_tm(ts, is_utc, &t)) {
        np_throw("ValueError: timestamp out of range");
    }
    int wday = (t.tm_wday + 6) % 7;
    char buf[128];
    snprintf(buf, sizeof(buf), "%d %d %d %d %d %d %d %d",
             t.tm_year + 1900, t.tm_mon + 1, t.tm_mday,
             t.tm_hour, t.tm_min, t.tm_sec, wday, t.tm_yday + 1);
    return np_strdup_gc(buf);
}

char* np_b64_encode_hex(const char* hex) {
    NpBytes* b = np_bytes_from_hex(hex);
    return np_b64_encode(b);
}

char* np_b64_decode_hex(const char* b64) {
    NpBytes* b = np_b64_decode(b64);
    return np_bytes_to_hex(b);
}

char* np_sha256_hex_in(const char* hex) {
    NpBytes* b = np_bytes_from_hex(hex);
    NpBytes* d = np_sha256(b);
    return np_bytes_to_hex(d);
}

char* np_hmac_sha256_hex_in(const char* key_hex, const char* msg_hex) {
    NpBytes* k = np_bytes_from_hex(key_hex);
    NpBytes* m = np_bytes_from_hex(msg_hex);
    NpBytes* d = np_hmac_sha256(k, m);
    return np_bytes_to_hex(d);
}

/* =========================================================================
 * Milestone 17: Concurrency (OS Threads, Mutex, Channel)
 * ========================================================================= */

typedef int64_t (*NpThreadFn)(int64_t);

typedef struct {
    NpThreadFn fn;
    int64_t arg;
    int64_t result;
    int joined;
#ifdef _WIN32
    HANDLE handle;
#else
    pthread_t handle;
#endif
} NpThreadHandle;

#ifdef _WIN32
static unsigned __stdcall np_thread_entry(void* p) {
    NpThreadHandle* th = (NpThreadHandle*)p;
    th->result = th->fn(th->arg);
    InterlockedDecrement(&g_np_active_threads);
    return 0;
}
#else
static void* np_thread_entry(void* p) {
    NpThreadHandle* th = (NpThreadHandle*)p;
    th->result = th->fn(th->arg);
    __sync_sub_and_fetch(&g_np_active_threads, 1);
    return NULL;
}
#endif

void* np_thread_spawn(void* fn_ptr, int64_t arg) {
    if (!fn_ptr) np_throw("ThreadError: null function pointer");
    NpThreadHandle* th = (NpThreadHandle*)calloc(1, sizeof(NpThreadHandle));
    if (!th) np_throw("MemoryError: out of memory allocating thread");
    th->fn = (NpThreadFn)fn_ptr;
    th->arg = arg;
#ifdef _WIN32
    InterlockedIncrement(&g_np_active_threads);
    uintptr_t h = _beginthreadex(NULL, 0, np_thread_entry, th, 0, NULL);
    if (h == 0) {
        InterlockedDecrement(&g_np_active_threads);
        free(th);
        np_throw("ThreadError: failed to spawn OS thread");
    }
    th->handle = (HANDLE)h;
#else
    __sync_add_and_fetch(&g_np_active_threads, 1);
    if (pthread_create(&th->handle, NULL, np_thread_entry, th) != 0) {
        __sync_sub_and_fetch(&g_np_active_threads, 1);
        free(th);
        np_throw("ThreadError: failed to spawn OS thread");
    }
#endif
    return th;
}

int64_t np_thread_join(void* handle) {
    if (!handle) np_throw("ThreadError: null thread handle");
    NpThreadHandle* th = (NpThreadHandle*)handle;
    if (th->joined) np_throw("ThreadError: thread already joined");
    th->joined = 1;
#ifdef _WIN32
    WaitForSingleObject(th->handle, INFINITE);
    CloseHandle(th->handle);
#else
    pthread_join(th->handle, NULL);
#endif
    int64_t res = th->result;
    free(th);
    return res;
}

int64_t np_thread_current_id(void) {
#ifdef _WIN32
    return (int64_t)GetCurrentThreadId();
#else
    return (int64_t)(uintptr_t)pthread_self();
#endif
}

int64_t np_thread_cpu_count(void) {
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return (int64_t)(si.dwNumberOfProcessors > 0 ? si.dwNumberOfProcessors : 1);
#else
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return (int64_t)(n > 0 ? n : 1);
#endif
}

void np_thread_sleep_ms(int64_t ms) {
    if (ms <= 0) return;
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    usleep((useconds_t)(ms * 1000));
#endif
}

/* ---- Mutex ---- */
typedef struct {
#ifdef _WIN32
    CRITICAL_SECTION cs;
#else
    pthread_mutex_t mtx;
#endif
} NpMutex;

void* np_mutex_new(void) {
    NpMutex* m = (NpMutex*)calloc(1, sizeof(NpMutex));
    if (!m) np_throw("MemoryError: out of memory allocating mutex");
#ifdef _WIN32
    InitializeCriticalSection(&m->cs);
#else
    pthread_mutex_init(&m->mtx, NULL);
#endif
    return m;
}

void np_mutex_lock(void* h) {
    if (!h) np_throw("ThreadError: null mutex");
    NpMutex* m = (NpMutex*)h;
#ifdef _WIN32
    EnterCriticalSection(&m->cs);
#else
    pthread_mutex_lock(&m->mtx);
#endif
}

void np_mutex_unlock(void* h) {
    if (!h) np_throw("ThreadError: null mutex");
    NpMutex* m = (NpMutex*)h;
#ifdef _WIN32
    LeaveCriticalSection(&m->cs);
#else
    pthread_mutex_unlock(&m->mtx);
#endif
}

void np_mutex_free(void* h) {
    if (!h) return;
    NpMutex* m = (NpMutex*)h;
#ifdef _WIN32
    DeleteCriticalSection(&m->cs);
#else
    pthread_mutex_destroy(&m->mtx);
#endif
    free(m);
}

/* ---- Channel (unbounded thread-safe FIFO) ---- */
typedef struct NpChanNode {
    int64_t ival;
    char* sval;
    struct NpChanNode* next;
} NpChanNode;

typedef struct {
    NpChanNode* head;
    NpChanNode* tail;
    int64_t count;
    int closed;
#ifdef _WIN32
    CRITICAL_SECTION cs;
    CONDITION_VARIABLE cv;
#else
    pthread_mutex_t mtx;
    pthread_cond_t cv;
#endif
} NpChannel;

void* np_chan_new(void) {
    NpChannel* ch = (NpChannel*)calloc(1, sizeof(NpChannel));
    if (!ch) np_throw("MemoryError: out of memory allocating channel");
#ifdef _WIN32
    InitializeCriticalSection(&ch->cs);
    InitializeConditionVariable(&ch->cv);
#else
    pthread_mutex_init(&ch->mtx, NULL);
    pthread_cond_init(&ch->cv, NULL);
#endif
    return ch;
}

static void np_chan_lock(NpChannel* ch) {
#ifdef _WIN32
    EnterCriticalSection(&ch->cs);
#else
    pthread_mutex_lock(&ch->mtx);
#endif
}

static void np_chan_unlock(NpChannel* ch) {
#ifdef _WIN32
    LeaveCriticalSection(&ch->cs);
#else
    pthread_mutex_unlock(&ch->mtx);
#endif
}

static void np_chan_wake_one(NpChannel* ch) {
#ifdef _WIN32
    WakeConditionVariable(&ch->cv);
#else
    pthread_cond_signal(&ch->cv);
#endif
}

static void np_chan_wake_all(NpChannel* ch) {
#ifdef _WIN32
    WakeAllConditionVariable(&ch->cv);
#else
    pthread_cond_broadcast(&ch->cv);
#endif
}

static void np_chan_wait(NpChannel* ch) {
#ifdef _WIN32
    SleepConditionVariableCS(&ch->cv, &ch->cs, INFINITE);
#else
    pthread_cond_wait(&ch->cv, &ch->mtx);
#endif
}

void np_chan_send_int(void* h, int64_t val) {
    if (!h) np_throw("ChannelError: null channel");
    NpChannel* ch = (NpChannel*)h;
    np_chan_lock(ch);
    if (ch->closed) {
        np_chan_unlock(ch);
        np_throw("ChannelError: send on closed channel");
    }
    NpChanNode* node = (NpChanNode*)calloc(1, sizeof(NpChanNode));
    node->ival = val;
    if (ch->tail) ch->tail->next = node;
    else ch->head = node;
    ch->tail = node;
    ch->count++;
    np_chan_wake_one(ch);
    np_chan_unlock(ch);
}

int64_t np_chan_recv_int(void* h) {
    if (!h) np_throw("ChannelError: null channel");
    NpChannel* ch = (NpChannel*)h;
    np_chan_lock(ch);
    while (!ch->head && !ch->closed) {
        np_chan_wait(ch);
    }
    if (!ch->head) {
        np_chan_unlock(ch);
        np_throw("ChannelError: receive on closed empty channel");
    }
    NpChanNode* node = ch->head;
    ch->head = node->next;
    if (!ch->head) ch->tail = NULL;
    ch->count--;
    int64_t val = node->ival;
    free(node);
    np_chan_unlock(ch);
    return val;
}

void np_chan_send_str(void* h, const char* s) {
    if (!h) np_throw("ChannelError: null channel");
    NpChannel* ch = (NpChannel*)h;
    size_t len = s ? strlen(s) : 0;
    char* copy = (char*)malloc(len + 1);
    if (!copy) np_throw("MemoryError: out of memory");
    if (len > 0) memcpy(copy, s, len);
    copy[len] = '\0';

    np_chan_lock(ch);
    if (ch->closed) {
        np_chan_unlock(ch);
        free(copy);
        np_throw("ChannelError: send on closed channel");
    }
    NpChanNode* node = (NpChanNode*)calloc(1, sizeof(NpChanNode));
    node->sval = copy;
    if (ch->tail) ch->tail->next = node;
    else ch->head = node;
    ch->tail = node;
    ch->count++;
    np_chan_wake_one(ch);
    np_chan_unlock(ch);
}

char* np_chan_recv_str(void* h) {
    if (!h) np_throw("ChannelError: null channel");
    NpChannel* ch = (NpChannel*)h;
    np_chan_lock(ch);
    while (!ch->head && !ch->closed) {
        np_chan_wait(ch);
    }
    if (!ch->head) {
        np_chan_unlock(ch);
        np_throw("ChannelError: receive on closed empty channel");
    }
    NpChanNode* node = ch->head;
    ch->head = node->next;
    if (!ch->head) ch->tail = NULL;
    ch->count--;
    char* raw = node->sval;
    free(node);
    np_chan_unlock(ch);
    char* gc_str = np_strdup_gc(raw ? raw : "");
    free(raw);
    return gc_str;
}

int64_t np_chan_len(void* h) {
    if (!h) return 0;
    NpChannel* ch = (NpChannel*)h;
    np_chan_lock(ch);
    int64_t n = ch->count;
    np_chan_unlock(ch);
    return n;
}

void np_chan_close(void* h) {
    if (!h) return;
    NpChannel* ch = (NpChannel*)h;
    np_chan_lock(ch);
    ch->closed = 1;
    np_chan_wake_all(ch);
    np_chan_unlock(ch);
}

int64_t np_chan_is_closed(void* h) {
    if (!h) return 1;
    NpChannel* ch = (NpChannel*)h;
    np_chan_lock(ch);
    int64_t c = ch->closed ? 1 : 0;
    np_chan_unlock(ch);
    return c;
}

void np_chan_free(void* h) {
    if (!h) return;
    NpChannel* ch = (NpChannel*)h;
    NpChanNode* cur = ch->head;
    while (cur) {
        NpChanNode* nxt = cur->next;
        if (cur->sval) free(cur->sval);
        free(cur);
        cur = nxt;
    }
#ifdef _WIN32
    DeleteCriticalSection(&ch->cs);
#else
    pthread_mutex_destroy(&ch->mtx);
    pthread_cond_destroy(&ch->cv);
#endif
    free(ch);
}
