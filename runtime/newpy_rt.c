#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#endif
#endif
#define _CRT_SECURE_NO_WARNINGS
#include <ctype.h>
#include <setjmp.h>

#if defined(__MINGW32__) && defined(__x86_64__) && defined(_UCRT)
/* MSVC ucrt.lib exports _setjmp(buf, frame); MinGW-w64 UCRT exports __intrinsic_setjmp(buf, frame).
   Tail-jumping preserves the caller's exact stack frame and return address for longjmp(). */
__asm__(
    ".section .text._setjmp,\"xr\"\n"
    ".globl _setjmp\n"
    ".def _setjmp; .scl 2; .type 32; .endef\n"
    "_setjmp:\n"
    "    jmp __intrinsic_setjmp\n"
);
#endif
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdbool.h>
#include <errno.h>
#include <limits.h>
#include <wchar.h>
#ifdef _MSC_VER
#define NP_NORETURN __declspec(noreturn)
#else
#define NP_NORETURN _Noreturn
#endif
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <malloc.h>
#include <process.h>
#include <sys/stat.h>
#include <tlhelp32.h>
#else
#include <arpa/inet.h>
#include <dlfcn.h>
#include <dirent.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sched.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#endif

/* =========================================================================
 * Conservative Mark-and-Sweep Garbage Collector
 * ========================================================================= */

#define NP_GC_MAGIC 0x4E504743u
#define NP_GC_INIT_THRESHOLD (4u * 1024u * 1024u)

typedef void (*NpGcFinalizer)(void* payload);

typedef struct NpAllocHeader {
    struct NpAllocHeader* next;
    struct NpAllocHeader* prev;
    size_t size;
    uint32_t marked;
    uint32_t magic;
    NpGcFinalizer finalizer;
    uintptr_t _pad;
} NpAllocHeader;

static NpAllocHeader* g_gc_head = NULL;
static int64_t g_gc_live_objects = 0;
static int64_t g_gc_live_bytes = 0;
static int64_t g_gc_finalized_count = 0;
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

typedef struct NpDeferredFin {
    NpGcFinalizer fin;
    void* payload;
    NpAllocHeader* header;
} NpDeferredFin;

static void np_gc_lock(void);
static void np_gc_unlock(void);

static NpGcFinalizer np_unlink_tracked_locked(NpAllocHeader* h, void* ptr) {
    if (h->prev) h->prev->next = h->next;
    else g_gc_head = h->next;
    if (h->next) h->next->prev = h->prev;
    h->prev = NULL;
    h->next = NULL;

    gc_set_remove((uintptr_t)ptr);
    if (g_gc_live_objects > 0) g_gc_live_objects--;
    if (g_gc_live_bytes >= (int64_t)h->size) g_gc_live_bytes -= (int64_t)h->size;
    else g_gc_live_bytes = 0;

    NpGcFinalizer fin = h->finalizer;
    h->finalizer = NULL;
    return fin;
}

static void np_free_tracked(void* ptr) {
    if (!ptr) return;
    NpAllocHeader* h = (NpAllocHeader*)((char*)ptr - sizeof(NpAllocHeader));
    if (h->magic != NP_GC_MAGIC) return;

    NpGcFinalizer fin = np_unlink_tracked_locked(h, ptr);
    if (fin) {
        g_gc_finalized_count++;
        fin(ptr);
    }

    h->magic = 0;
    free(h);
}

static void np_gc_shutdown(void) {
    np_gc_lock();
    NpAllocHeader* cur = g_gc_head;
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
    np_gc_unlock();

    while (cur) {
        NpAllocHeader* next = cur->next;
        NpGcFinalizer fin = cur->finalizer;
        cur->finalizer = NULL;
        if (fin) {
            void* payload = (void*)((char*)cur + sizeof(NpAllocHeader));
            np_gc_lock();
            g_gc_finalized_count++;
            np_gc_unlock();
            fin(payload);
        }
        cur->magic = 0;
        free(cur);
        cur = next;
    }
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

#if defined(_MSC_VER)
#define NP_THREAD_LOCAL __declspec(thread)
#else
#define NP_THREAD_LOCAL _Thread_local
#endif

#define NP_TRACE_MAX 128
static NP_THREAD_LOCAL NpTraceFrame g_trace_stack[NP_TRACE_MAX];
static NP_THREAD_LOCAL int g_trace_depth = 0;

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

void np_trace_set_line(int64_t line) {
    if (g_trace_depth > 0 && g_trace_depth <= NP_TRACE_MAX) {
        g_trace_stack[g_trace_depth - 1].line = line;
    }
}

static NP_THREAD_LOCAL NpTryNode* g_try_top = NULL;
static NP_THREAD_LOCAL char g_last_error_buf[1024] = {0};

void np_gc_add_root(void** root_slot);
static void np_gc_register_thread(void* stack_base);

void np_gc_init(void* stack_base) {
    if (!g_gc_stack_base) {
        g_gc_stack_base = stack_base;
    }
    np_gc_register_thread(stack_base);
    if (!g_gc_atexit_registered) {
        atexit(np_gc_shutdown);
        g_gc_atexit_registered = 1;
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

static volatile long g_np_active_threads = 0;

typedef struct NpGcThread {
    void* stack_base;
    void* stack_top;
    int parked;
    jmp_buf regs;
    struct NpGcThread* next;
} NpGcThread;

static NpGcThread* g_gc_threads = NULL;
static volatile int g_gc_stw_requested = 0;
static NP_THREAD_LOCAL NpGcThread* g_tl_gc_thread = NULL;

#ifdef _WIN32
#include <process.h>
static INIT_ONCE g_np_gc_lock_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION g_np_gc_cs;
static CONDITION_VARIABLE g_np_gc_cv;
static BOOL CALLBACK np_gc_lock_init_cb(PINIT_ONCE once, PVOID param, PVOID* ctx) {
    (void)once; (void)param; (void)ctx;
    InitializeCriticalSection(&g_np_gc_cs);
    InitializeConditionVariable(&g_np_gc_cv);
    return TRUE;
}
static void np_gc_lock(void) {
    InitOnceExecuteOnce(&g_np_gc_lock_once, np_gc_lock_init_cb, NULL, NULL);
    EnterCriticalSection(&g_np_gc_cs);
}
static void np_gc_unlock(void) {
    LeaveCriticalSection(&g_np_gc_cs);
}
static void np_gc_cv_broadcast(void) {
    WakeAllConditionVariable(&g_np_gc_cv);
}
static void np_gc_cv_wait(void) {
    SleepConditionVariableCS(&g_np_gc_cv, &g_np_gc_cs, INFINITE);
}
static int np_gc_cv_timedwait_ms(int ms) {
    return SleepConditionVariableCS(&g_np_gc_cv, &g_np_gc_cs, (DWORD)ms) ? 1 : 0;
}
#else
#include <pthread.h>
#include <unistd.h>
static pthread_mutex_t g_np_gc_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_np_gc_cv = PTHREAD_COND_INITIALIZER;
static void np_gc_lock(void) { pthread_mutex_lock(&g_np_gc_mtx); }
static void np_gc_unlock(void) { pthread_mutex_unlock(&g_np_gc_mtx); }
static void np_gc_cv_broadcast(void) { pthread_cond_broadcast(&g_np_gc_cv); }
static void np_gc_cv_wait(void) { pthread_cond_wait(&g_np_gc_cv, &g_np_gc_mtx); }
static int np_gc_cv_timedwait_ms(int ms) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += ms / 1000;
    ts.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) { ts.tv_sec += 1; ts.tv_nsec -= 1000000000L; }
    return pthread_cond_timedwait(&g_np_gc_cv, &g_np_gc_mtx, &ts) == 0 ? 1 : 0;
}
#endif

static void np_gc_register_thread(void* stack_base) {
    if (g_tl_gc_thread) return;
    NpGcThread* t = (NpGcThread*)calloc(1, sizeof(NpGcThread));
    if (!t) return;
    t->stack_base = stack_base;
    t->stack_top = stack_base;
    t->parked = 0;
    np_gc_lock();
    while (g_gc_stw_requested) np_gc_cv_wait();
    t->next = g_gc_threads;
    g_gc_threads = t;
    g_tl_gc_thread = t;
    np_gc_unlock();
}

static void np_gc_unregister_thread(void) {
    NpGcThread* t = g_tl_gc_thread;
    if (!t) return;
    np_gc_lock();
    if (g_gc_stw_requested) {
        t->parked = 1;
        np_gc_cv_broadcast();
        while (g_gc_stw_requested) np_gc_cv_wait();
    }
    NpGcThread** pp = &g_gc_threads;
    while (*pp) {
        if (*pp == t) { *pp = t->next; break; }
        pp = &(*pp)->next;
    }
    g_tl_gc_thread = NULL;
    np_gc_cv_broadcast();
    np_gc_unlock();
    free(t);
}

#ifdef _MSC_VER
__declspec(noinline)
#else
__attribute__((noinline))
#endif
static void np_gc_park_locked(NpGcThread* self) {
    volatile uintptr_t sp = (uintptr_t)&sp;
    (void)setjmp(self->regs);
    self->stack_top = (void*)sp;
    self->parked = 1;
    np_gc_cv_broadcast();
    while (g_gc_stw_requested) {
        np_gc_cv_wait();
    }
    self->parked = 0;
}

#ifdef _MSC_VER
__declspec(noinline)
#else
__attribute__((noinline))
#endif
static void np_gc_park_enter(void) {
    NpGcThread* self = g_tl_gc_thread;
    if (!self) return;
    volatile uintptr_t sp = (uintptr_t)&sp;
    np_gc_lock();
    (void)setjmp(self->regs);
    self->stack_top = (void*)sp;
    self->parked = 1;
    np_gc_cv_broadcast();
    np_gc_unlock();
}

static void np_gc_park_exit(void) {
    NpGcThread* self = g_tl_gc_thread;
    if (!self) return;
    np_gc_lock();
    while (g_gc_stw_requested) {
        np_gc_cv_wait();
    }
    self->parked = 0;
    np_gc_unlock();
}

static int np_gc_all_others_parked(NpGcThread* self) {
    for (NpGcThread* t = g_gc_threads; t; t = t->next) {
        if (t != self && !t->parked) return 0;
    }
    return 1;
}

#ifdef _MSC_VER
__declspec(noinline)
#else
__attribute__((noinline))
#endif
static int64_t np_gc_collect_locked(void) {
    if (g_gc_in_progress || g_gc_stw_requested || !g_gc_stack_base) return 0;

    NpGcThread* self = g_tl_gc_thread;
    volatile int need_stw = 0;
    for (NpGcThread* t = g_gc_threads; t; t = t->next) {
        if (t != self) { need_stw = 1; break; }
    }

    if (need_stw) {
        g_gc_stw_requested = 1;
        for (int tries = 0; tries < 5 && !np_gc_all_others_parked(self); ++tries) {
            np_gc_cv_timedwait_ms(1);
        }
        if (!np_gc_all_others_parked(self)) {
            /* A worker thread is in a non-allocating compute/FFI loop; abort safely without deadlock. */
            g_gc_stw_requested = 0;
            np_gc_cv_broadcast();
            size_t bump = (size_t)g_gc_live_bytes + (g_gc_threshold / 2u) + 65536u;
            if (bump > g_gc_threshold) g_gc_threshold = bump;
            return 0;
        }
    }

    g_gc_in_progress = 1;

    jmp_buf regs;
    (void)setjmp(regs);

    NpWorklist wl = {NULL, 0, 0};

    // 1. Mark from global pointer roots
    for (size_t i = 0; i < g_gc_roots_len; ++i) {
        void* p = *g_gc_roots[i];
        gc_try_mark((uintptr_t)p, &wl);
    }

    // 2. Mark from collector's own registers + stack
    gc_scan_range((uintptr_t)&regs, (uintptr_t)&regs + sizeof(regs), &wl);
    uintptr_t a = (uintptr_t)&regs;
    uintptr_t b = (uintptr_t)(self ? self->stack_base : g_gc_stack_base);
    if (a < b) gc_scan_range(a, b, &wl);
    else gc_scan_range(b, a + sizeof(regs), &wl);

    // 2b. Mark from all other parked threads' spilled registers + stacks
    for (NpGcThread* t = g_gc_threads; t; t = t->next) {
        if (t == self) continue;
        gc_scan_range((uintptr_t)&t->regs, (uintptr_t)&t->regs + sizeof(t->regs), &wl);
        uintptr_t ta = (uintptr_t)t->stack_top;
        uintptr_t tb = (uintptr_t)t->stack_base;
        if (ta < tb) gc_scan_range(ta, tb, &wl);
        else gc_scan_range(tb, ta, &wl);
    }

    // 3. Transitively mark heap objects on iterative worklist
    while (wl.len > 0) {
        NpAllocHeader* h = wl.items[--wl.len];
        uintptr_t payload = (uintptr_t)((char*)h + sizeof(NpAllocHeader));
        gc_scan_range(payload, payload + h->size, &wl);
    }
    free(wl.items);

    // 4. Sweep unmarked allocations (defer finalizers until lock & STW are released)
    int64_t freed = 0;
    NpDeferredFin* deferred = NULL;
    size_t deferred_len = 0;
    size_t deferred_cap = 0;
    NpAllocHeader* cur = g_gc_head;
    while (cur) {
        NpAllocHeader* next = cur->next;
        if (!cur->marked) {
            void* payload = (void*)((char*)cur + sizeof(NpAllocHeader));
            NpGcFinalizer fin = np_unlink_tracked_locked(cur, payload);
            if (fin) {
                g_gc_finalized_count++;
                if (deferred_len >= deferred_cap) {
                    size_t nc = (deferred_cap == 0) ? 16 : (deferred_cap * 2);
                    NpDeferredFin* nd = (NpDeferredFin*)realloc(deferred, nc * sizeof(NpDeferredFin));
                    if (nd) {
                        deferred = nd;
                        deferred_cap = nc;
                    }
                }
                if (deferred && deferred_len < deferred_cap) {
                    deferred[deferred_len].fin = fin;
                    deferred[deferred_len].payload = payload;
                    deferred[deferred_len].header = cur;
                    deferred_len++;
                } else {
                    fin(payload);
                    cur->magic = 0;
                    free(cur);
                }
            } else {
                cur->magic = 0;
                free(cur);
            }
            freed++;
        } else {
            cur->marked = 0;
        }
        cur = next;
    }

    size_t next_thresh = (size_t)g_gc_live_bytes * 2u;
    g_gc_threshold = (next_thresh > NP_GC_INIT_THRESHOLD) ? next_thresh : NP_GC_INIT_THRESHOLD;
    g_gc_in_progress = 0;
    if (need_stw) {
        g_gc_stw_requested = 0;
        np_gc_cv_broadcast();
    }

    if (deferred_len > 0) {
        np_gc_unlock();
        for (size_t i = 0; i < deferred_len; ++i) {
            deferred[i].fin(deferred[i].payload);
            deferred[i].header->magic = 0;
            free(deferred[i].header);
        }
        free(deferred);
        np_gc_lock();
    } else if (deferred) {
        free(deferred);
    }
    return freed;
}

int64_t np_gc_live_objects(void) {
    return g_gc_live_objects;
}

int64_t np_gc_live_bytes(void) {
    return g_gc_live_bytes;
}

int64_t np_gc_finalized_count(void) {
    np_gc_lock();
    int64_t n = g_gc_finalized_count;
    np_gc_unlock();
    return n;
}

void np_gc_set_finalizer(void* payload, NpGcFinalizer finalizer) {
    if (!payload) return;
    np_gc_lock();
    if (gc_set_contains((uintptr_t)payload)) {
        NpAllocHeader* h = (NpAllocHeader*)((char*)payload - sizeof(NpAllocHeader));
        if (h->magic == NP_GC_MAGIC) {
            h->finalizer = finalizer;
        }
    }
    np_gc_unlock();
}

void* np_alloc(int64_t bytes);

void* np_alloc_finalizable(int64_t bytes, NpGcFinalizer finalizer) {
    void* p = np_alloc(bytes);
    if (p && finalizer) {
        np_gc_set_finalizer(p, finalizer);
    }
    return p;
}

int64_t np_gc_collect(void) {
    np_gc_lock();
    if (g_gc_stw_requested && g_tl_gc_thread) {
        np_gc_park_locked(g_tl_gc_thread);
    }
    int64_t freed = np_gc_collect_locked();
    np_gc_unlock();
    return freed;
}

void* np_alloc(int64_t bytes) {
    if (bytes <= 0) bytes = 1;
    np_gc_lock();
    if (g_gc_stw_requested && g_tl_gc_thread) {
        np_gc_park_locked(g_tl_gc_thread);
    }
    if (!g_gc_in_progress && !g_gc_stw_requested && g_gc_stack_base && (size_t)g_gc_live_bytes >= g_gc_threshold) {
        np_gc_collect_locked();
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

char* np_strdup_gc(const char* s) {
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

NP_NORETURN void np_throw(const char* msg) {
    snprintf(g_last_error_buf, sizeof(g_last_error_buf), "%s", msg ? msg : "RuntimeError");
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
    fprintf(stderr, "%s\n", g_last_error_buf);
    exit(1);
}

NP_NORETURN void np_throwf(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    buf[sizeof(buf) - 1] = '\0';
    np_throw(buf);
}

char* np_get_error(void) {
    return np_strdup_gc(g_last_error_buf);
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
    size_t len = strlen(buf);
    char* out = (char*)np_alloc((int64_t)(len + 1));
    memcpy(out, buf, len + 1);
    return out;
}

char* np_float_to_str(double v) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%.15g", v);
    /* Ensure floats look like floats if exact integer value? Keep Python-ish clean formatting */
    size_t blen = strlen(buf);
    if (!strchr(buf, '.') && !strchr(buf, 'e') && !strchr(buf, 'E') && isfinite(v) && blen + 2 < sizeof(buf)) {
        memcpy(buf + blen, ".0", 3);
        blen += 2;
    }
    char* out = (char*)np_alloc((int64_t)(blen + 1));
    memcpy(out, buf, blen + 1);
    return out;
}

char* np_bool_to_str(bool v) {
    const char* src = v ? "True" : "False";
    size_t slen = strlen(src);
    char* out = (char*)np_alloc((int64_t)(slen + 1));
    memcpy(out, src, slen + 1);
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
    size_t blen = strlen(buf);
    if (!strchr(buf, '.') && !strchr(buf, 'e') && !strchr(buf, 'E') && isfinite(v) && blen + 2 < sizeof(buf)) {
        memcpy(buf + blen, ".0", 3);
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

void np_dict_update(NpDict* dst, NpDict* src) {
    if (!dst || !src || dst == src) return;
    for (int64_t i = 0; i < src->entries_len; ++i) {
        if (!src->entries[i].deleted) {
            np_dict_set(dst, src->entries[i].key, src->entries[i].val);
        }
    }
}

int64_t np_dict_setdefault(NpDict* d, int64_t key, int64_t default_val) {
    if (!d) return default_val;
    int64_t slot = np_dict_find_bucket(d, key, NULL);
    if (slot != -1) return d->entries[d->buckets[slot]].val;
    np_dict_set(d, key, default_val);
    return default_val;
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
    const char* volatile _gc_keep = s;
    if (!s) s = "";
    size_t len = strlen(s);
    size_t start = 0;
    while (start < len && isspace((unsigned char)s[start])) start++;
    size_t end = len;
    while (end > start && isspace((unsigned char)s[end - 1])) end--;
    char* res = np_str_dup_range(s + start, end - start);
    (void)_gc_keep;
    return res;
}

char* np_str_lstrip(const char* s) {
    const char* volatile _gc_keep = s;
    if (!s) s = "";
    size_t len = strlen(s);
    size_t start = 0;
    while (start < len && isspace((unsigned char)s[start])) start++;
    char* res = np_str_dup_range(s + start, len - start);
    (void)_gc_keep;
    return res;
}

char* np_str_rstrip(const char* s) {
    const char* volatile _gc_keep = s;
    if (!s) s = "";
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) len--;
    char* res = np_str_dup_range(s, len);
    (void)_gc_keep;
    return res;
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

bool np_str_isalnum(const char* s) {
    if (!s || !s[0]) return false;
    for (const char* p = s; *p; ++p) {
        if (!isalnum((unsigned char)*p)) return false;
    }
    return true;
}

bool np_str_isspace(const char* s) {
    if (!s || !s[0]) return false;
    for (const char* p = s; *p; ++p) {
        if (!isspace((unsigned char)*p)) return false;
    }
    return true;
}

char* np_str_removeprefix(const char* s, const char* prefix) {
    if (!s) s = "";
    if (!prefix || !prefix[0]) return np_strdup_gc(s);
    size_t slen = strlen(s);
    size_t plen = strlen(prefix);
    if (slen >= plen && memcmp(s, prefix, plen) == 0) {
        return np_strdup_gc(s + plen);
    }
    return np_strdup_gc(s);
}

char* np_str_removesuffix(const char* s, const char* suffix) {
    if (!s) s = "";
    if (!suffix || !suffix[0]) return np_strdup_gc(s);
    size_t slen = strlen(s);
    size_t suflen = strlen(suffix);
    if (slen >= suflen && memcmp(s + slen - suflen, suffix, suflen) == 0) {
        size_t n = slen - suflen;
        char* out = (char*)np_alloc(n + 1);
        if (n > 0) memcpy(out, s, n);
        out[n] = '\0';
        return out;
    }
    return np_strdup_gc(s);
}

bool np_str_isalpha(const char* s) {
    if (!s || !s[0]) return false;
    for (const char* p = s; *p; ++p) {
        if (!isalpha((unsigned char)*p)) return false;
    }
    return true;
}

NpList* np_str_splitlines(const char* s) {
    const char* volatile _gc_keep_s = s;
    NpList* out = np_list_new(0);
    if (!s || !s[0]) { (void)_gc_keep_s; return out; }
    const char* p = s;
    while (*p) {
        const char* start = p;
        while (*p && *p != '\n' && *p != '\r') p++;
        char* line = np_str_dup_range(start, (size_t)(p - start));
        np_list_push(out, (int64_t)(uintptr_t)line);
        if (*p == '\r' && p[1] == '\n') p += 2;
        else if (*p == '\n' || *p == '\r') p += 1;
    }
    (void)_gc_keep_s;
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
    const char* volatile _gc_keep_s = s;
    const char* volatile _gc_keep_old = old_s;
    const char* volatile _gc_keep_new = new_s;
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
    (void)_gc_keep_s;
    (void)_gc_keep_old;
    (void)_gc_keep_new;
    return out;
}

NpList* np_str_split(const char* s, const char* sep) {
    const char* volatile _gc_keep_s = s;
    const char* volatile _gc_keep_sep = sep;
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
    (void)_gc_keep_s;
    (void)_gc_keep_sep;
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

void np_list_insert(NpList* list, int64_t idx, int64_t val) {
    if (!list) return;
    if (idx < 0) idx += list->len;
    if (idx < 0) idx = 0;
    if (idx > list->len) idx = list->len;
    np_list_ensure(list, list->len + 1);
    if (idx < list->len) {
        memmove(list->data + idx + 1, list->data + idx, (size_t)(list->len - idx) * sizeof(int64_t));
    }
    list->data[idx] = val;
    list->len++;
}

int64_t np_list_index_not_found(void) {
    np_throw("ValueError: value is not in list");
    return -1;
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

#ifdef _WIN32
static wchar_t* np_fs_u8_to_w(const char* s) {
    if (!s) s = "";
    int needed = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (needed <= 0) return NULL;
    wchar_t* w = (wchar_t*)malloc((size_t)needed * sizeof(wchar_t));
    if (!w) return NULL;
    if (MultiByteToWideChar(CP_UTF8, 0, s, -1, w, needed) <= 0) {
        free(w);
        return NULL;
    }
    return w;
}

static char* np_fs_w_to_u8_malloc(const wchar_t* w) {
    if (!w) {
        char* out = (char*)malloc(1);
        if (out) out[0] = '\0';
        return out;
    }
    int needed = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (needed <= 0) return NULL;
    char* out = (char*)malloc((size_t)needed);
    if (!out) return NULL;
    if (WideCharToMultiByte(CP_UTF8, 0, w, -1, out, needed, NULL, NULL) <= 0) {
        free(out);
        return NULL;
    }
    return out;
}
#endif

static FILE* np_fopen_u8(const char* path, const char* mode) {
    if (!path) path = "";
    if (!mode) mode = "rb";
#ifdef _WIN32
    wchar_t* wp = np_fs_u8_to_w(path);
    wchar_t* wm = np_fs_u8_to_w(mode);
    if (!wp || !wm) {
        free(wp);
        free(wm);
        return NULL;
    }
    FILE* f = _wfopen(wp, wm);
    free(wp);
    free(wm);
    return f;
#else
    return fopen(path, mode);
#endif
}

char* np_read_file(const char* path) {
    if (!path) path = "";
    FILE* f = np_fopen_u8(path, "rb");
    if (!f) {
        np_throwf("IOError: cannot read file '%s'", path);
    }
    size_t cap = 4096;
    size_t len = 0;
    char* tmp = (char*)malloc(cap);
    if (!tmp) {
        fclose(f);
        np_throw("IOError: out of memory reading file");
    }
    for (;;) {
        if (len == cap) {
            cap *= 2;
            char* nb = (char*)realloc(tmp, cap);
            if (!nb) {
                free(tmp);
                fclose(f);
                np_throw("IOError: out of memory reading file");
            }
            tmp = nb;
        }
        size_t got = fread(tmp + len, 1, cap - len, f);
        len += got;
        if (got == 0) {
            if (ferror(f)) {
                free(tmp);
                fclose(f);
                np_throwf("IOError: failed reading file '%s'", path);
            }
            break;
        }
    }
    fclose(f);
    char* buf = (char*)np_alloc((int64_t)len + 1);
    if (len > 0) {
        memcpy(buf, tmp, len);
    }
    buf[len] = '\0';
    free(tmp);
    return buf;
}

void np_write_file(const char* path, const char* content) {
    if (!path) path = "";
    if (!content) content = "";
    FILE* f = np_fopen_u8(path, "wb");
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
    FILE* f = np_fopen_u8(path, "rb");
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
#ifdef _WIN32
    wchar_t* wn = np_fs_u8_to_w(name);
    if (!wn) return false;
    DWORD n = GetEnvironmentVariableW(wn, NULL, 0);
    DWORD err = GetLastError();
    free(wn);
    return (n > 0 || err != ERROR_ENVVAR_NOT_FOUND);
#else
    return getenv(name) != NULL;
#endif
}

char* np_os_getenv(const char* name) {
    if (!name || !name[0]) return np_strdup_gc("");
#ifdef _WIN32
    wchar_t* wn = np_fs_u8_to_w(name);
    if (!wn) return np_strdup_gc("");
    DWORD needed = GetEnvironmentVariableW(wn, NULL, 0);
    if (needed == 0) {
        free(wn);
        return np_strdup_gc("");
    }
    wchar_t* wv = (wchar_t*)malloc((size_t)needed * sizeof(wchar_t));
    if (!wv) {
        free(wn);
        return np_strdup_gc("");
    }
    DWORD got = GetEnvironmentVariableW(wn, wv, needed);
    free(wn);
    if (got == 0 && GetLastError() == ERROR_ENVVAR_NOT_FOUND) {
        free(wv);
        return np_strdup_gc("");
    }
    char* u8 = np_fs_w_to_u8_malloc(wv);
    free(wv);
    char* res = np_strdup_gc(u8 ? u8 : "");
    free(u8);
    return res;
#else
    const char* v = getenv(name);
    return np_strdup_gc(v ? v : "");
#endif
}

bool np_os_setenv(const char* name, const char* value) {
    if (!name || !name[0]) return false;
    if (!value) value = "";
#ifdef _WIN32
    wchar_t* wn = np_fs_u8_to_w(name);
    wchar_t* wv = np_fs_u8_to_w(value);
    if (!wn || !wv) {
        free(wn);
        free(wv);
        return false;
    }
    BOOL ok = SetEnvironmentVariableW(wn, wv);
    free(wn);
    free(wv);
    return ok != 0;
#else
    return setenv(name, value, 1) == 0;
#endif
}

bool np_os_unsetenv(const char* name) {
    if (!name || !name[0]) return false;
#ifdef _WIN32
    wchar_t* wn = np_fs_u8_to_w(name);
    if (!wn) return false;
    BOOL ok = SetEnvironmentVariableW(wn, NULL);
    free(wn);
    return ok != 0;
#else
    return unsetenv(name) == 0;
#endif
}

char* np_os_getcwd(void) {
#ifdef _WIN32
    DWORD needed = GetCurrentDirectoryW(0, NULL);
    if (needed == 0) return np_strdup_gc("");
    wchar_t* wb = (wchar_t*)malloc((size_t)needed * sizeof(wchar_t));
    if (!wb) return np_strdup_gc("");
    if (GetCurrentDirectoryW(needed, wb) == 0) {
        free(wb);
        return np_strdup_gc("");
    }
    char* u8 = np_fs_w_to_u8_malloc(wb);
    free(wb);
    char* res = np_strdup_gc(u8 ? u8 : "");
    free(u8);
    return res;
#else
    char buf[4096];
    if (!getcwd(buf, sizeof(buf))) {
        return np_strdup_gc("");
    }
    return np_strdup_gc(buf);
#endif
}

bool np_os_chdir(const char* dir) {
    if (!dir || !dir[0]) return false;
#ifdef _WIN32
    wchar_t* wd = np_fs_u8_to_w(dir);
    if (!wd) return false;
    BOOL ok = SetCurrentDirectoryW(wd);
    free(wd);
    return ok != 0;
#else
    return chdir(dir) == 0;
#endif
}

int64_t np_os_system(const char* cmd) {
    if (!cmd) cmd = "";
    np_gc_park_enter();
#ifdef _WIN32
    wchar_t* wc = np_fs_u8_to_w(cmd);
    int rc = wc ? _wsystem(wc) : -1;
    free(wc);
#else
    int rc = system(cmd);
#endif
    np_gc_park_exit();
    return (int64_t)rc;
}

int64_t np_os_pid(void) {
#ifdef _WIN32
    return (int64_t)_getpid();
#else
    return (int64_t)getpid();
#endif
}

int64_t np_os_ppid(void) {
#ifdef _WIN32
    DWORD pid = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe;
    pe.dwSize = sizeof(pe);
    int64_t ppid = 0;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID == pid) {
                ppid = (int64_t)pe.th32ParentProcessID;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return ppid;
#else
    return (int64_t)getppid();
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

char* np_os_exe_path(void) {
#ifdef _WIN32
    wchar_t buf[4096];
    DWORD n = GetModuleFileNameW(NULL, buf, 4096);
    if (n == 0 || n >= 4096) return np_strdup_gc("");
    buf[n] = L'\0';
    char* u8 = np_fs_w_to_u8_malloc(buf);
    char* res = np_strdup_gc(u8 ? u8 : "");
    free(u8);
    return res;
#elif defined(__APPLE__)
    uint32_t sz = 0;
    _NSGetExecutablePath(NULL, &sz);
    char* buf = (char*)malloc(sz + 1);
    if (!buf) return np_strdup_gc("");
    if (_NSGetExecutablePath(buf, &sz) != 0) { free(buf); return np_strdup_gc(""); }
    char* res = np_strdup_gc(buf);
    free(buf);
    return res;
#else
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return np_strdup_gc("");
    buf[n] = '\0';
    return np_strdup_gc(buf);
#endif
}

char* np_os_hostname(void) {
#ifdef _WIN32
    wchar_t buf[512];
    DWORD sz = 512;
    if (!GetComputerNameExW(ComputerNameDnsHostname, buf, &sz)) return np_strdup_gc("");
    char* u8 = np_fs_w_to_u8_malloc(buf);
    char* res = np_strdup_gc(u8 ? u8 : "");
    free(u8);
    return res;
#else
    char buf[512];
    if (gethostname(buf, sizeof(buf) - 1) != 0) return np_strdup_gc("");
    buf[sizeof(buf) - 1] = '\0';
    return np_strdup_gc(buf);
#endif
}

bool np_os_is_executable(const char* path) {
    if (!path || !path[0]) return false;
#ifdef _WIN32
    wchar_t* wp = np_fs_u8_to_w(path);
    if (!wp) return false;
    DWORD attr = GetFileAttributesW(wp);
    free(wp);
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0);
#else
    struct stat st;
    if (stat(path, &st) != 0) return false;
    if (S_ISDIR(st.st_mode)) return false;
    return access(path, X_OK) == 0;
#endif
}

typedef struct {
    char** keys;
    char** vals;
    int64_t count;
} NpEnvironSnap;

static void np_os_environ_finalize(void* mem) {
    NpEnvironSnap* env = (NpEnvironSnap*)mem;
    if (!env) return;
    for (int64_t i = 0; i < env->count; ++i) {
        free(env->keys[i]);
        free(env->vals[i]);
    }
    free(env->keys);
    free(env->vals);
    env->keys = NULL;
    env->vals = NULL;
    env->count = 0;
}

void* np_os_environ_open(void) {
    NpEnvironSnap* snap = (NpEnvironSnap*)np_alloc_finalizable((int64_t)sizeof(NpEnvironSnap), np_os_environ_finalize);
    snap->keys = NULL;
    snap->vals = NULL;
    snap->count = 0;
    int64_t cap = 0;
#ifdef _WIN32
    LPWCH block = GetEnvironmentStringsW();
    if (block) {
        const wchar_t* cur = block;
        while (*cur != L'\0') {
            size_t wlen = wcslen(cur);
            if (cur[0] != L'=') {
                const wchar_t* eq = wcschr(cur, L'=');
                if (eq) {
                    size_t klen = (size_t)(eq - cur);
                    wchar_t* wk = (wchar_t*)malloc((klen + 1) * sizeof(wchar_t));
                    if (wk) {
                        memcpy(wk, cur, klen * sizeof(wchar_t));
                        wk[klen] = L'\0';
                        char* k8 = np_fs_w_to_u8_malloc(wk);
                        char* v8 = np_fs_w_to_u8_malloc(eq + 1);
                        free(wk);
                        if (k8 && v8) {
                            if (snap->count >= cap) {
                                cap = cap == 0 ? 32 : cap * 2;
                                snap->keys = (char**)realloc(snap->keys, (size_t)cap * sizeof(char*));
                                snap->vals = (char**)realloc(snap->vals, (size_t)cap * sizeof(char*));
                            }
                            snap->keys[snap->count] = k8;
                            snap->vals[snap->count] = v8;
                            snap->count++;
                        } else {
                            free(k8);
                            free(v8);
                        }
                    }
                }
            }
            cur += wlen + 1;
        }
        FreeEnvironmentStringsW(block);
    }
#else
    extern char** environ;
    if (environ) {
        for (char** p = environ; *p != NULL; ++p) {
            const char* entry = *p;
            const char* eq = strchr(entry, '=');
            if (!eq) continue;
            size_t klen = (size_t)(eq - entry);
            char* k = (char*)malloc(klen + 1);
            char* v = strdup(eq + 1);
            if (k && v) {
                memcpy(k, entry, klen);
                k[klen] = '\0';
                if (snap->count >= cap) {
                    cap = cap == 0 ? 32 : cap * 2;
                    snap->keys = (char**)realloc(snap->keys, (size_t)cap * sizeof(char*));
                    snap->vals = (char**)realloc(snap->vals, (size_t)cap * sizeof(char*));
                }
                snap->keys[snap->count] = k;
                snap->vals[snap->count] = v;
                snap->count++;
            } else {
                free(k);
                free(v);
            }
        }
    }
#endif
    return snap;
}

int64_t np_os_environ_count(void* h) {
    NpEnvironSnap* s = (NpEnvironSnap*)h;
    return s ? s->count : 0;
}

char* np_os_environ_key(void* h, int64_t idx) {
    NpEnvironSnap* s = (NpEnvironSnap*)h;
    if (!s || idx < 0 || idx >= s->count) return np_strdup_gc("");
    return np_strdup_gc(s->keys[idx]);
}

char* np_os_environ_val(void* h, int64_t idx) {
    NpEnvironSnap* s = (NpEnvironSnap*)h;
    if (!s || idx < 0 || idx >= s->count) return np_strdup_gc("");
    return np_strdup_gc(s->vals[idx]);
}

void np_os_environ_close(void* h) {
    if (!h) return;
    np_os_environ_finalize(h);
    np_gc_set_finalizer(h, NULL);
}

/* --- fs --- */
void np_fs_append_file(const char* path, const char* content) {
    if (!path) path = "";
    if (!content) content = "";
    FILE* f = np_fopen_u8(path, "ab");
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

static bool np_fs_stat_impl(const char* path, bool follow_links,
#ifdef _WIN32
                            struct _stat64* out_st, DWORD* out_attrs
#else
                            struct stat* out_st
#endif
) {
    char buf[4096];
    np_normalize_stat_path(path, buf, sizeof(buf));
    if (!buf[0]) return false;
#ifdef _WIN32
    wchar_t* wp = np_fs_u8_to_w(buf);
    if (!wp) return false;
    DWORD attrs = GetFileAttributesW(wp);
    if (out_attrs) *out_attrs = attrs;
    int rc = _wstat64(wp, out_st);
    if (rc != 0 && !follow_links && attrs != INVALID_FILE_ATTRIBUTES &&
        (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        memset(out_st, 0, sizeof(*out_st));
        out_st->st_mode = 0120000;
        rc = 0;
    }
    free(wp);
    return rc == 0;
#else
    return (follow_links ? stat(buf, out_st) : lstat(buf, out_st)) == 0;
#endif
}

bool np_fs_exists(const char* path) {
#ifdef _WIN32
    struct _stat64 st;
    return np_fs_stat_impl(path, true, &st, NULL);
#else
    struct stat st;
    return np_fs_stat_impl(path, true, &st);
#endif
}

bool np_fs_is_file(const char* path) {
#ifdef _WIN32
    struct _stat64 st;
    if (!np_fs_stat_impl(path, true, &st, NULL)) return false;
    return (st.st_mode & _S_IFREG) != 0;
#else
    struct stat st;
    if (!np_fs_stat_impl(path, true, &st)) return false;
    return S_ISREG(st.st_mode);
#endif
}

bool np_fs_is_dir(const char* path) {
#ifdef _WIN32
    struct _stat64 st;
    if (!np_fs_stat_impl(path, true, &st, NULL)) return false;
    return (st.st_mode & _S_IFDIR) != 0;
#else
    struct stat st;
    if (!np_fs_stat_impl(path, true, &st)) return false;
    return S_ISDIR(st.st_mode);
#endif
}

bool np_fs_is_symlink(const char* path) {
#ifdef _WIN32
    char buf[4096];
    np_normalize_stat_path(path, buf, sizeof(buf));
    if (!buf[0]) return false;
    wchar_t* wp = np_fs_u8_to_w(buf);
    if (!wp) return false;
    DWORD attrs = GetFileAttributesW(wp);
    free(wp);
    if (attrs == INVALID_FILE_ATTRIBUTES) return false;
    return (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    struct stat st;
    if (!np_fs_stat_impl(path, false, &st)) return false;
    return S_ISLNK(st.st_mode);
#endif
}

int64_t np_fs_file_size(const char* path) {
#ifdef _WIN32
    struct _stat64 st;
    if (!np_fs_stat_impl(path, true, &st, NULL) || (st.st_mode & _S_IFREG) == 0) return -1;
    return (int64_t)st.st_size;
#else
    struct stat st;
    if (!np_fs_stat_impl(path, true, &st) || !S_ISREG(st.st_mode)) return -1;
    return (int64_t)st.st_size;
#endif
}

bool np_fs_mkdir(const char* path) {
    char buf[4096];
    np_normalize_stat_path(path, buf, sizeof(buf));
    if (!buf[0]) return false;
#ifdef _WIN32
    wchar_t* wp = np_fs_u8_to_w(buf);
    if (!wp) return false;
    int rc = _wmkdir(wp);
    free(wp);
    return rc == 0;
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
                if (!np_fs_mkdir(buf) && !np_fs_is_dir(buf)) return false;
            }
            buf[i] = saved;
        }
    }
    if (np_fs_is_dir(buf)) return true;
    return np_fs_mkdir(buf) || np_fs_is_dir(buf);
}

bool np_fs_remove(const char* path) {
    if (!path || !path[0]) return false;
#ifdef _WIN32
    wchar_t* wp = np_fs_u8_to_w(path);
    if (!wp) return false;
    bool ok = (_wremove(wp) == 0) || (DeleteFileW(wp) != 0);
    free(wp);
    return ok;
#else
    return remove(path) == 0;
#endif
}

bool np_fs_rmdir(const char* path) {
    char buf[4096];
    np_normalize_stat_path(path, buf, sizeof(buf));
    if (!buf[0]) return false;
#ifdef _WIN32
    wchar_t* wp = np_fs_u8_to_w(buf);
    if (!wp) return false;
    int rc = _wrmdir(wp);
    free(wp);
    return rc == 0;
#else
    return rmdir(buf) == 0;
#endif
}

bool np_fs_rename(const char* src, const char* dst) {
    if (!src || !dst) return false;
#ifdef _WIN32
    wchar_t* wsrc = np_fs_u8_to_w(src);
    wchar_t* wdst = np_fs_u8_to_w(dst);
    if (!wsrc || !wdst) {
        free(wsrc);
        free(wdst);
        return false;
    }
    BOOL ok = MoveFileExW(wsrc, wdst, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    free(wsrc);
    free(wdst);
    return ok != 0;
#else
    return rename(src, dst) == 0;
#endif
}

bool np_fs_same_file(const char* a, const char* b) {
    if (!a || !b || !a[0] || !b[0]) return false;
#ifdef _WIN32
    wchar_t* wa = np_fs_u8_to_w(a);
    wchar_t* wb = np_fs_u8_to_w(b);
    if (!wa || !wb) {
        free(wa);
        free(wb);
        return false;
    }
    HANDLE ha = CreateFileW(wa, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    HANDLE hb = CreateFileW(wb, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    free(wa);
    free(wb);
    if (ha == INVALID_HANDLE_VALUE || hb == INVALID_HANDLE_VALUE) {
        if (ha != INVALID_HANDLE_VALUE) CloseHandle(ha);
        if (hb != INVALID_HANDLE_VALUE) CloseHandle(hb);
        return false;
    }
    BY_HANDLE_FILE_INFORMATION ia, ib;
    BOOL oka = GetFileInformationByHandle(ha, &ia);
    BOOL okb = GetFileInformationByHandle(hb, &ib);
    CloseHandle(ha);
    CloseHandle(hb);
    if (!oka || !okb) return false;
    return ia.dwVolumeSerialNumber == ib.dwVolumeSerialNumber &&
           ia.nFileIndexHigh == ib.nFileIndexHigh &&
           ia.nFileIndexLow == ib.nFileIndexLow;
#else
    struct stat sa, sb;
    if (stat(a, &sa) != 0 || stat(b, &sb) != 0) return false;
    return sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
#endif
}

bool np_fs_copy_file(const char* src, const char* dst) {
    if (!src || !dst) return false;
    if (np_fs_same_file(src, dst)) return true;
    FILE* in = np_fopen_u8(src, "rb");
    if (!in) return false;
    FILE* out = np_fopen_u8(dst, "wb");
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

/* Batch 2: metadata, symlinks, realpath, temp files */
int64_t np_fs_stat_mode(const char* path, bool follow_links) {
#ifdef _WIN32
    struct _stat64 st;
    if (!np_fs_stat_impl(path, follow_links, &st, NULL)) return -1;
    return (int64_t)(st.st_mode & 0xFFFF);
#else
    struct stat st;
    if (!np_fs_stat_impl(path, follow_links, &st)) return -1;
    return (int64_t)st.st_mode;
#endif
}

int64_t np_fs_stat_size(const char* path, bool follow_links) {
#ifdef _WIN32
    struct _stat64 st;
    if (!np_fs_stat_impl(path, follow_links, &st, NULL)) return -1;
    return (int64_t)st.st_size;
#else
    struct stat st;
    if (!np_fs_stat_impl(path, follow_links, &st)) return -1;
    return (int64_t)st.st_size;
#endif
}

int64_t np_fs_stat_mtime_ms(const char* path, bool follow_links) {
#ifdef _WIN32
    struct _stat64 st;
    if (!np_fs_stat_impl(path, follow_links, &st, NULL)) return -1;
    return (int64_t)st.st_mtime * 1000LL;
#else
    struct stat st;
    if (!np_fs_stat_impl(path, follow_links, &st)) return -1;
    return (int64_t)st.st_mtime * 1000LL;
#endif
}

int64_t np_fs_stat_ctime_ms(const char* path, bool follow_links) {
#ifdef _WIN32
    struct _stat64 st;
    if (!np_fs_stat_impl(path, follow_links, &st, NULL)) return -1;
    return (int64_t)st.st_ctime * 1000LL;
#else
    struct stat st;
    if (!np_fs_stat_impl(path, follow_links, &st)) return -1;
    return (int64_t)st.st_ctime * 1000LL;
#endif
}

int64_t np_fs_stat_atime_ms(const char* path, bool follow_links) {
#ifdef _WIN32
    struct _stat64 st;
    if (!np_fs_stat_impl(path, follow_links, &st, NULL)) return -1;
    return (int64_t)st.st_atime * 1000LL;
#else
    struct stat st;
    if (!np_fs_stat_impl(path, follow_links, &st)) return -1;
    return (int64_t)st.st_atime * 1000LL;
#endif
}

bool np_fs_stat_readonly(const char* path, bool follow_links) {
#ifdef _WIN32
    struct _stat64 st;
    DWORD attrs = INVALID_FILE_ATTRIBUTES;
    if (!np_fs_stat_impl(path, follow_links, &st, &attrs)) return false;
    if (attrs != INVALID_FILE_ATTRIBUTES) {
        return (attrs & FILE_ATTRIBUTE_READONLY) != 0;
    }
    return (st.st_mode & _S_IWRITE) == 0;
#else
    struct stat st;
    if (!np_fs_stat_impl(path, follow_links, &st)) return false;
    return (st.st_mode & S_IWUSR) == 0;
#endif
}

bool np_fs_set_readonly(const char* path, bool ro) {
    if (!path || !path[0]) return false;
#ifdef _WIN32
    wchar_t* wp = np_fs_u8_to_w(path);
    if (!wp) return false;
    DWORD attrs = GetFileAttributesW(wp);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        free(wp);
        return false;
    }
    DWORD next = ro ? (attrs | FILE_ATTRIBUTE_READONLY) : (attrs & ~FILE_ATTRIBUTE_READONLY);
    BOOL ok = SetFileAttributesW(wp, next);
    free(wp);
    return ok != 0;
#else
    struct stat st;
    if (stat(path, &st) != 0) return false;
    mode_t mode = ro ? (st.st_mode & ~(S_IWUSR | S_IWGRP | S_IWOTH)) : (st.st_mode | S_IWUSR);
    return chmod(path, mode) == 0;
#endif
}

bool np_fs_chmod(const char* path, int64_t mode) {
    if (!path || !path[0]) return false;
#ifdef _WIN32
    wchar_t* wp = np_fs_u8_to_w(path);
    if (!wp) return false;
    int rc = _wchmod(wp, (int)mode);
    free(wp);
    return rc == 0;
#else
    return chmod(path, (mode_t)mode) == 0;
#endif
}

bool np_fs_symlink(const char* target, const char* link_path) {
    if (!target || !link_path) return false;
#ifdef _WIN32
    wchar_t* wt = np_fs_u8_to_w(target);
    wchar_t* wl = np_fs_u8_to_w(link_path);
    if (!wt || !wl) {
        free(wt);
        free(wl);
        return false;
    }
    DWORD flags = np_fs_is_dir(target) ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0;
#ifndef SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE
#define SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE 0x2
#endif
    BOOL ok = CreateSymbolicLinkW(wl, wt, flags | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE);
    if (!ok) {
        ok = CreateSymbolicLinkW(wl, wt, flags);
    }
    free(wt);
    free(wl);
    return ok != 0;
#else
    return symlink(target, link_path) == 0;
#endif
}

char* np_fs_read_link(const char* path) {
    if (!path || !path[0]) return np_strdup_gc("");
#ifdef _WIN32
    wchar_t* wp = np_fs_u8_to_w(path);
    if (!wp) return np_strdup_gc("");
    HANDLE h = CreateFileW(wp, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    free(wp);
    if (h == INVALID_HANDLE_VALUE) return np_strdup_gc("");
    wchar_t out[4096];
    DWORD n = GetFinalPathNameByHandleW(h, out, 4096, FILE_NAME_NORMALIZED);
    CloseHandle(h);
    if (n == 0 || n >= 4096) return np_strdup_gc("");
    wchar_t* p = out;
    if (wcsncmp(p, L"\\\\?\\UNC\\", 8) == 0) {
        p += 6;
        p[0] = L'\\';
    } else if (wcsncmp(p, L"\\\\?\\", 4) == 0) {
        p += 4;
    }
    char* u8 = np_fs_w_to_u8_malloc(p);
    if (!u8) return np_strdup_gc("");
    char* res = np_strdup_gc(u8);
    free(u8);
    return res;
#else
    char buf[4096];
    ssize_t n = readlink(path, buf, sizeof(buf) - 1);
    if (n < 0) return np_strdup_gc("");
    buf[n] = '\0';
    return np_strdup_gc(buf);
#endif
}

char* np_fs_realpath(const char* path) {
    if (!path || !path[0]) return np_strdup_gc("");
#ifdef _WIN32
    wchar_t* wp = np_fs_u8_to_w(path);
    if (!wp) return np_strdup_gc("");
    wchar_t full[4096];
    DWORD n = GetFullPathNameW(wp, 4096, full, NULL);
    free(wp);
    if (n == 0 || n >= 4096) return np_strdup_gc("");
    char* u8 = np_fs_w_to_u8_malloc(full);
    if (!u8) return np_strdup_gc("");
    char* res = np_strdup_gc(u8);
    free(u8);
    return res;
#else
    char* rp = realpath(path, NULL);
    if (!rp) return np_strdup_gc("");
    char* res = np_strdup_gc(rp);
    free(rp);
    return res;
#endif
}

char* np_fs_temp_dir(void) {
#ifdef _WIN32
    wchar_t wbuf[4096];
    DWORD n = GetTempPathW(4096, wbuf);
    if (n > 0 && n < 4096) {
        while (n > 3 && (wbuf[n - 1] == L'\\' || wbuf[n - 1] == L'/')) {
            wbuf[--n] = L'\0';
        }
        char* u8 = np_fs_w_to_u8_malloc(wbuf);
        if (u8) {
            char* res = np_strdup_gc(u8);
            free(u8);
            return res;
        }
    }
    return np_strdup_gc(".");
#else
    const char* t = getenv("TMPDIR");
    if (!t || !t[0]) t = "/tmp";
    return np_strdup_gc(t);
#endif
}

static uint64_t np_fs_temp_counter = 0;

char* np_fs_create_temp_file(const char* prefix, const char* suffix) {
    if (!prefix) prefix = "np_";
    if (!suffix) suffix = ".tmp";
    char* td = np_fs_temp_dir();
    uint64_t pid =
#ifdef _WIN32
        (uint64_t)GetCurrentProcessId();
#else
        (uint64_t)getpid();
#endif
    for (int attempt = 0; attempt < 64; ++attempt) {
        np_fs_temp_counter++;
        char path[4096];
        snprintf(path, sizeof(path), "%s/%s%llu_%llu%s", td, prefix,
                 (unsigned long long)pid, (unsigned long long)np_fs_temp_counter, suffix);
#ifdef _WIN32
        wchar_t* wp = np_fs_u8_to_w(path);
        if (!wp) continue;
        HANDLE h = CreateFileW(wp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        free(wp);
        if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
            return np_strdup_gc(path);
        }
#else
        int fd = open(path, O_CREAT | O_EXCL | O_RDWR, 0600);
        if (fd >= 0) {
            close(fd);
            return np_strdup_gc(path);
        }
#endif
    }
    np_throw("IOError: failed to create unique temporary file");
    return np_strdup_gc("");
}

char* np_fs_create_temp_dir(const char* prefix) {
    if (!prefix) prefix = "np_dir_";
    char* td = np_fs_temp_dir();
    uint64_t pid =
#ifdef _WIN32
        (uint64_t)GetCurrentProcessId();
#else
        (uint64_t)getpid();
#endif
    for (int attempt = 0; attempt < 64; ++attempt) {
        np_fs_temp_counter++;
        char path[4096];
        snprintf(path, sizeof(path), "%s/%s%llu_%llu", td, prefix,
                 (unsigned long long)pid, (unsigned long long)np_fs_temp_counter);
        if (np_fs_mkdir(path)) {
            return np_strdup_gc(path);
        }
    }
    np_throw("IOError: failed to create unique temporary directory");
    return np_strdup_gc("");
}

typedef struct NpStatSnap {
    int64_t size;
    int64_t mtime_ms;
    int64_t ctime_ms;
    int64_t atime_ms;
    int64_t mode;
    int is_file;
    int is_dir;
    int is_symlink;
    int readonly;
} NpStatSnap;

void* np_fs_stat_open(const char* path, bool follow_links) {
#ifdef _WIN32
    struct _stat64 st;
    DWORD attrs = INVALID_FILE_ATTRIBUTES;
    if (!np_fs_stat_impl(path, follow_links, &st, &attrs)) return NULL;
    NpStatSnap* s = (NpStatSnap*)np_alloc((int64_t)sizeof(NpStatSnap));
    s->size = (int64_t)st.st_size;
    s->mtime_ms = (int64_t)st.st_mtime * 1000LL;
    s->ctime_ms = (int64_t)st.st_ctime * 1000LL;
    s->atime_ms = (int64_t)st.st_atime * 1000LL;
    s->mode = (int64_t)(st.st_mode & 0xFFFF);
    bool sym = (attrs != INVALID_FILE_ATTRIBUTES) && ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0);
    s->is_symlink = sym ? 1 : 0;
    if (!follow_links && sym) {
        s->is_file = 0;
        s->is_dir = 0;
    } else {
        s->is_file = (st.st_mode & _S_IFREG) ? 1 : 0;
        s->is_dir = (st.st_mode & _S_IFDIR) ? 1 : 0;
    }
    if (attrs != INVALID_FILE_ATTRIBUTES) {
        s->readonly = (attrs & FILE_ATTRIBUTE_READONLY) ? 1 : 0;
    } else {
        s->readonly = (st.st_mode & _S_IWRITE) == 0 ? 1 : 0;
    }
    return s;
#else
    struct stat st;
    if (!np_fs_stat_impl(path, follow_links, &st)) return NULL;
    NpStatSnap* s = (NpStatSnap*)np_alloc((int64_t)sizeof(NpStatSnap));
    s->size = (int64_t)st.st_size;
    s->mtime_ms = (int64_t)st.st_mtime * 1000LL;
    s->ctime_ms = (int64_t)st.st_ctime * 1000LL;
    s->atime_ms = (int64_t)st.st_atime * 1000LL;
    s->mode = (int64_t)st.st_mode;
    bool sym = S_ISLNK(st.st_mode);
    s->is_symlink = sym ? 1 : 0;
    if (!follow_links && sym) {
        s->is_file = 0;
        s->is_dir = 0;
    } else {
        s->is_file = S_ISREG(st.st_mode) ? 1 : 0;
        s->is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
    }
    s->readonly = (st.st_mode & S_IWUSR) == 0 ? 1 : 0;
    return s;
#endif
}

int64_t np_fs_stat_snap_size(void* h) { return h ? ((NpStatSnap*)h)->size : -1; }
int64_t np_fs_stat_snap_mtime_ms(void* h) { return h ? ((NpStatSnap*)h)->mtime_ms : -1; }
int64_t np_fs_stat_snap_ctime_ms(void* h) { return h ? ((NpStatSnap*)h)->ctime_ms : -1; }
int64_t np_fs_stat_snap_atime_ms(void* h) { return h ? ((NpStatSnap*)h)->atime_ms : -1; }
int64_t np_fs_stat_snap_mode(void* h) { return h ? ((NpStatSnap*)h)->mode : -1; }
bool np_fs_stat_snap_is_file(void* h) { return h ? ((NpStatSnap*)h)->is_file != 0 : false; }
bool np_fs_stat_snap_is_dir(void* h) { return h ? ((NpStatSnap*)h)->is_dir != 0 : false; }
bool np_fs_stat_snap_is_symlink(void* h) { return h ? ((NpStatSnap*)h)->is_symlink != 0 : false; }
bool np_fs_stat_snap_readonly(void* h) { return h ? ((NpStatSnap*)h)->readonly != 0 : false; }

bool np_fs_set_times(const char* path, int64_t atime_ms, int64_t mtime_ms) {
    if (!path || !path[0]) return false;
#ifdef _WIN32
    wchar_t* wp = np_fs_u8_to_w(path);
    if (!wp) return false;
    HANDLE h = CreateFileW(wp, FILE_WRITE_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    free(wp);
    if (h == INVALID_HANDLE_VALUE) return false;
    FILETIME ft_now;
    GetSystemTimeAsFileTime(&ft_now);
    FILETIME ft_at = ft_now;
    FILETIME ft_mt = ft_now;
    if (atime_ms >= 0) {
        uint64_t t = ((uint64_t)atime_ms + 11644473600000ULL) * 10000ULL;
        ft_at.dwLowDateTime = (DWORD)(t & 0xFFFFFFFFULL);
        ft_at.dwHighDateTime = (DWORD)(t >> 32);
    }
    if (mtime_ms >= 0) {
        uint64_t t = ((uint64_t)mtime_ms + 11644473600000ULL) * 10000ULL;
        ft_mt.dwLowDateTime = (DWORD)(t & 0xFFFFFFFFULL);
        ft_mt.dwHighDateTime = (DWORD)(t >> 32);
    }
    BOOL ok = SetFileTime(h, NULL, &ft_at, &ft_mt);
    CloseHandle(h);
    return ok != 0;
#else
    struct timespec ts[2];
    if (atime_ms < 0) {
        ts[0].tv_sec = 0;
        ts[0].tv_nsec = UTIME_NOW;
    } else {
        ts[0].tv_sec = (time_t)(atime_ms / 1000);
        ts[0].tv_nsec = (long)((atime_ms % 1000) * 1000000LL);
    }
    if (mtime_ms < 0) {
        ts[1].tv_sec = 0;
        ts[1].tv_nsec = UTIME_NOW;
    } else {
        ts[1].tv_sec = (time_t)(mtime_ms / 1000);
        ts[1].tv_nsec = (long)((mtime_ms % 1000) * 1000000LL);
    }
    return utimensat(AT_FDCWD, path, ts, 0) == 0;
#endif
}

bool np_fs_hard_link(const char* src, const char* dst) {
    if (!src || !dst || !src[0] || !dst[0]) return false;
#ifdef _WIN32
    wchar_t* wsrc = np_fs_u8_to_w(src);
    wchar_t* wdst = np_fs_u8_to_w(dst);
    if (!wsrc || !wdst) {
        free(wsrc);
        free(wdst);
        return false;
    }
    BOOL ok = CreateHardLinkW(wdst, wsrc, NULL);
    free(wsrc);
    free(wdst);
    return ok != 0;
#else
    return link(src, dst) == 0;
#endif
}

typedef struct NpDiskUsage {
    int64_t total;
    int64_t free;
    int64_t used;
} NpDiskUsage;

void* np_fs_disk_usage_open(const char* path) {
    if (!path || !path[0]) path = ".";
#ifdef _WIN32
    wchar_t* wp = np_fs_u8_to_w(path);
    if (!wp) return NULL;
    ULARGE_INTEGER avail, total, total_free;
    BOOL ok = GetDiskFreeSpaceExW(wp, &avail, &total, &total_free);
    free(wp);
    if (!ok) return NULL;
    NpDiskUsage* du = (NpDiskUsage*)np_alloc((int64_t)sizeof(NpDiskUsage));
    du->total = (int64_t)total.QuadPart;
    du->free = (int64_t)avail.QuadPart;
    du->used = du->total - (int64_t)total_free.QuadPart;
    if (du->used < 0) du->used = 0;
    return du;
#else
    struct statvfs sv;
    if (statvfs(path, &sv) != 0) return NULL;
    NpDiskUsage* du = (NpDiskUsage*)np_alloc((int64_t)sizeof(NpDiskUsage));
    du->total = (int64_t)sv.f_blocks * (int64_t)sv.f_frsize;
    du->free = (int64_t)sv.f_bavail * (int64_t)sv.f_frsize;
    du->used = du->total - (int64_t)sv.f_bfree * (int64_t)sv.f_frsize;
    if (du->used < 0) du->used = 0;
    return du;
#endif
}

int64_t np_fs_disk_usage_total(void* h) { return h ? ((NpDiskUsage*)h)->total : 0; }
int64_t np_fs_disk_usage_free(void* h) { return h ? ((NpDiskUsage*)h)->free : 0; }
int64_t np_fs_disk_usage_used(void* h) { return h ? ((NpDiskUsage*)h)->used : 0; }

typedef struct NpDirItem {
    char* name;
    int kind; /* 1=file, 2=dir, 3=symlink, 0=other */
} NpDirItem;

typedef struct NpDirList {
    NpDirItem* items;
    int64_t len;
    int64_t cap;
} NpDirList;

static void np_dirlist_free_contents(NpDirList* dl) {
    if (!dl) return;
    if (dl->items) {
        for (int64_t i = 0; i < dl->len; ++i) {
            free(dl->items[i].name);
        }
        free(dl->items);
        dl->items = NULL;
    }
    dl->len = 0;
    dl->cap = 0;
}

static void np_dirlist_finalizer(void* ptr) {
    np_dirlist_free_contents((NpDirList*)ptr);
}

static int np_diritem_cmp(const void* a, const void* b) {
    const NpDirItem* ia = (const NpDirItem*)a;
    const NpDirItem* ib = (const NpDirItem*)b;
    return strcmp(ia->name, ib->name);
}

static void np_dirlist_push(NpDirList* dl, const char* name, int kind) {
    if (dl->len == dl->cap) {
        int64_t ncap = dl->cap == 0 ? 16 : dl->cap * 2;
        NpDirItem* next = (NpDirItem*)realloc(dl->items, (size_t)ncap * sizeof(NpDirItem));
        if (!next) return;
        dl->items = next;
        dl->cap = ncap;
    }
    size_t nlen = strlen(name);
    char* copy = (char*)malloc(nlen + 1);
    if (!copy) return;
    memcpy(copy, name, nlen + 1);
    dl->items[dl->len].name = copy;
    dl->items[dl->len].kind = kind;
    dl->len++;
}

void* np_fs_listdir_open(const char* path) {
    if (!path || !path[0]) path = ".";
    if (!np_fs_is_dir(path)) return NULL;

    NpDirList* dl = (NpDirList*)np_alloc_finalizable((int64_t)sizeof(NpDirList), np_dirlist_finalizer);
    if (!dl) return NULL;
    dl->items = NULL;
    dl->len = 0;
    dl->cap = 0;

#ifdef _WIN32
    char pattern[4096];
    np_normalize_stat_path(path, pattern, sizeof(pattern) - 3);
    size_t plen = strlen(pattern);
    if (plen > 0 && pattern[plen - 1] != '\\' && pattern[plen - 1] != '/') {
        pattern[plen++] = '\\';
    }
    pattern[plen++] = '*';
    pattern[plen] = '\0';

    wchar_t* wpattern = np_fs_u8_to_w(pattern);
    if (wpattern) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(wpattern, &fd);
        free(wpattern);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (wcscmp(fd.cFileName, L".") != 0 && wcscmp(fd.cFileName, L"..") != 0) {
                    char* u8 = np_fs_w_to_u8_malloc(fd.cFileName);
                    if (u8) {
                        int kind = 1;
                        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
                            kind = 3;
                        } else if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                            kind = 2;
                        }
                        np_dirlist_push(dl, u8, kind);
                        free(u8);
                    }
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
#else
    DIR* d = opendir(path);
    if (d) {
        struct dirent* ent;
        while ((ent = readdir(d)) != NULL) {
            if (strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0) {
                int kind = 0;
#ifdef DT_LNK
                if (ent->d_type == DT_LNK) kind = 3;
                else if (ent->d_type == DT_DIR) kind = 2;
                else if (ent->d_type == DT_REG) kind = 1;
#endif
                if (kind == 0) {
                    char full[4096];
                    snprintf(full, sizeof(full), "%s/%s", path, ent->d_name);
                    struct stat st;
                    if (lstat(full, &st) == 0) {
                        if (S_ISLNK(st.st_mode)) kind = 3;
                        else if (S_ISDIR(st.st_mode)) kind = 2;
                        else if (S_ISREG(st.st_mode)) kind = 1;
                    }
                }
                np_dirlist_push(dl, ent->d_name, kind);
            }
        }
        closedir(d);
    }
#endif

    if (dl->len > 1) {
        qsort(dl->items, (size_t)dl->len, sizeof(NpDirItem), np_diritem_cmp);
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
    return np_strdup_gc(dl->items[idx].name);
}

int64_t np_fs_listdir_kind(void* h, int64_t idx) {
    NpDirList* dl = (NpDirList*)h;
    if (!dl || idx < 0 || idx >= dl->len) return 0;
    return (int64_t)dl->items[idx].kind;
}

void np_fs_listdir_close(void* h) {
    NpDirList* dl = (NpDirList*)h;
    if (!dl) return;
    np_gc_set_finalizer(dl, NULL);
    np_dirlist_free_contents(dl);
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

static int64_t np_io_handle_is_tty(int fd_kind) {
#ifdef _WIN32
    DWORD std_id = STD_OUTPUT_HANDLE;
    if (fd_kind == 0) std_id = STD_INPUT_HANDLE;
    else if (fd_kind == 2) std_id = STD_ERROR_HANDLE;
    HANDLE h = GetStdHandle(std_id);
    DWORD mode = 0;
    return (h != INVALID_HANDLE_VALUE && GetConsoleMode(h, &mode)) ? 1 : 0;
#else
    int fd = STDOUT_FILENO;
    if (fd_kind == 0) fd = STDIN_FILENO;
    else if (fd_kind == 2) fd = STDERR_FILENO;
    return isatty(fd) ? 1 : 0;
#endif
}

int64_t np_io_stdin_is_tty(void) { return np_io_handle_is_tty(0); }
int64_t np_io_stdout_is_tty(void) { return np_io_handle_is_tty(1); }
int64_t np_io_stderr_is_tty(void) { return np_io_handle_is_tty(2); }

int64_t np_io_stdin_eof(void) {
    return feof(stdin) ? 1 : 0;
}

static void np_io_write_stream_bytes(FILE* fp, int fd_kind, const void* src, int64_t nbytes) {
    if (!fp || !src || nbytes <= 0) return;
#ifdef _WIN32
    int prev_mode = -1;
    if (!np_io_handle_is_tty(fd_kind)) {
        fflush(fp);
        prev_mode = _setmode(_fileno(fp), _O_BINARY);
    }
    (void)fwrite(src, 1, (size_t)nbytes, fp);
    if (prev_mode >= 0) {
        fflush(fp);
        (void)_setmode(_fileno(fp), prev_mode);
    }
#else
    (void)fd_kind;
    (void)fwrite(src, 1, (size_t)nbytes, fp);
#endif
}

void np_io_write_stdout_bytes(const void* src, int64_t nbytes) {
    np_io_write_stream_bytes(stdout, 1, src, nbytes);
}

void np_io_write_stderr_bytes(const void* src, int64_t nbytes) {
    np_io_write_stream_bytes(stderr, 2, src, nbytes);
}

char* np_io_read_all_stdin(void) {
#ifdef _WIN32
    int prev_mode = -1;
    if (!np_io_handle_is_tty(0)) {
        prev_mode = _setmode(_fileno(stdin), _O_BINARY);
    }
#endif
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
#ifdef _WIN32
    if (prev_mode >= 0) {
        (void)_setmode(_fileno(stdin), prev_mode);
    }
#endif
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

int64_t np_time_now_us(void) {
#ifdef _WIN32
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER uli;
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    uint64_t ticks = uli.QuadPart;
    const uint64_t epoch_offset = 116444736000000000ULL;
    if (ticks < epoch_offset) return 0;
    return (int64_t)((ticks - epoch_offset) / 10ULL);
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000000LL + (int64_t)(ts.tv_nsec / 1000L);
#endif
}

int64_t np_time_now_ns(void) {
#ifdef _WIN32
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER uli;
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    uint64_t ticks = uli.QuadPart;
    const uint64_t epoch_offset = 116444736000000000ULL;
    if (ticks < epoch_offset) return 0;
    return (int64_t)((ticks - epoch_offset) * 100ULL);
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
#endif
}

int64_t np_time_monotonic_ns(void) {
#ifdef _WIN32
    LARGE_INTEGER freq, cnt;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&cnt);
    if (freq.QuadPart <= 0) return 0;
    int64_t q = cnt.QuadPart / freq.QuadPart;
    int64_t r = cnt.QuadPart % freq.QuadPart;
    return q * 1000000000LL + (r * 1000000000LL) / freq.QuadPart;
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
#endif
}

int64_t np_time_monotonic_us(void) {
    return np_time_monotonic_ns() / 1000LL;
}

int64_t np_time_monotonic_ms(void) {
    return np_time_monotonic_ns() / 1000000LL;
}

void np_time_sleep_ms(int64_t ms) {
    if (ms <= 0) return;
    np_gc_park_enter();
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec req;
    req.tv_sec = (time_t)(ms / 1000);
    req.tv_nsec = (long)((ms % 1000) * 1000000L);
    while (nanosleep(&req, &req) == -1 && errno == EINTR) {
    }
#endif
    np_gc_park_exit();
}

void np_time_sleep_us(int64_t us) {
    if (us <= 0) return;
    np_gc_park_enter();
#ifdef _WIN32
    if (us >= 1000) {
        Sleep((DWORD)(us / 1000));
    } else {
        SwitchToThread();
    }
#else
    struct timespec req;
    req.tv_sec = (time_t)(us / 1000000);
    req.tv_nsec = (long)((us % 1000000) * 1000L);
    while (nanosleep(&req, &req) == -1 && errno == EINTR) {
    }
#endif
    np_gc_park_exit();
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
    FILE* f = np_fopen_u8(path, "rb");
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

typedef struct NpRawBytes {
    char* data;
    int64_t len;
} NpRawBytes;

static void np_rawbytes_finalizer(void* ptr) {
    NpRawBytes* rb = (NpRawBytes*)ptr;
    if (rb && rb->data) {
        free(rb->data);
        rb->data = NULL;
    }
}

void* np_fs_read_all_open(const char* path) {
    if (!path) path = "";
    FILE* f = np_fopen_u8(path, "rb");
    if (!f) {
        np_throwf("IOError: cannot read binary file '%s'", path);
    }
    size_t cap = 4096;
    size_t len = 0;
    char* buf = (char*)malloc(cap);
    if (!buf) {
        fclose(f);
        np_throw("IOError: out of memory reading file");
    }
    for (;;) {
        if (len == cap) {
            cap *= 2;
            char* nb = (char*)realloc(buf, cap);
            if (!nb) {
                free(buf);
                fclose(f);
                np_throw("IOError: out of memory reading file");
            }
            buf = nb;
        }
        size_t got = fread(buf + len, 1, cap - len, f);
        len += got;
        if (got == 0) {
            if (ferror(f)) {
                free(buf);
                fclose(f);
                np_throwf("IOError: failed reading binary file '%s'", path);
            }
            break;
        }
    }
    fclose(f);
    NpRawBytes* rb = (NpRawBytes*)np_alloc_finalizable((int64_t)sizeof(NpRawBytes), np_rawbytes_finalizer);
    if (!rb) {
        free(buf);
        np_throw("IOError: out of memory");
    }
    rb->data = buf;
    rb->len = (int64_t)len;
    return rb;
}

void* np_io_read_stdin_bytes_open(int64_t max_bytes) {
#ifdef _WIN32
    int prev_mode = -1;
    if (!np_io_handle_is_tty(0)) {
        prev_mode = _setmode(_fileno(stdin), _O_BINARY);
    }
#endif
    size_t cap = 4096;
    size_t len = 0;
    char* buf = (char*)malloc(cap);
    if (!buf) {
#ifdef _WIN32
        if (prev_mode >= 0) (void)_setmode(_fileno(stdin), prev_mode);
#endif
        np_throw("IOError: out of memory reading stdin");
    }
    for (;;) {
        if (max_bytes >= 0 && (int64_t)len >= max_bytes) {
            break;
        }
        if (len == cap) {
            cap *= 2;
            char* nb = (char*)realloc(buf, cap);
            if (!nb) {
                free(buf);
#ifdef _WIN32
                if (prev_mode >= 0) (void)_setmode(_fileno(stdin), prev_mode);
#endif
                np_throw("IOError: out of memory reading stdin");
            }
            buf = nb;
        }
        size_t want = cap - len;
        if (max_bytes >= 0) {
            size_t rem = (size_t)(max_bytes - (int64_t)len);
            if (rem < want) want = rem;
        }
        size_t got = fread(buf + len, 1, want, stdin);
        len += got;
        if (got == 0) {
            if (ferror(stdin)) {
                free(buf);
#ifdef _WIN32
                if (prev_mode >= 0) (void)_setmode(_fileno(stdin), prev_mode);
#endif
                np_throw("IOError: failed reading binary stdin");
            }
            break;
        }
    }
#ifdef _WIN32
    if (prev_mode >= 0) {
        (void)_setmode(_fileno(stdin), prev_mode);
    }
#endif
    NpRawBytes* rb = (NpRawBytes*)np_alloc_finalizable((int64_t)sizeof(NpRawBytes), np_rawbytes_finalizer);
    if (!rb) {
        free(buf);
        np_throw("IOError: out of memory");
    }
    rb->data = buf;
    rb->len = (int64_t)len;
    return rb;
}

void* np_fs_read_range_open(const char* path, int64_t offset, int64_t length) {
    if (!path) path = "";
    if (offset < 0) offset = 0;
    if (length < 0) length = 0;
    FILE* f = np_fopen_u8(path, "rb");
    if (!f) {
        np_throwf("IOError: cannot read binary file '%s'", path);
    }
    if (offset > 0) {
#ifdef _WIN32
        if (_fseeki64(f, offset, SEEK_SET) != 0) {
            fclose(f);
            np_throwf("IOError: cannot seek binary file '%s'", path);
        }
#else
        if (fseeko(f, (off_t)offset, SEEK_SET) != 0) {
            fclose(f);
            np_throwf("IOError: cannot seek binary file '%s'", path);
        }
#endif
    }
    char* buf = NULL;
    size_t got = 0;
    if (length > 0) {
        buf = (char*)malloc((size_t)length);
        if (!buf) {
            fclose(f);
            np_throw("IOError: out of memory reading file range");
        }
        got = fread(buf, 1, (size_t)length, f);
        if (ferror(f)) {
            free(buf);
            fclose(f);
            np_throwf("IOError: failed reading range from '%s'", path);
        }
    }
    fclose(f);
    NpRawBytes* rb = (NpRawBytes*)np_alloc_finalizable((int64_t)sizeof(NpRawBytes), np_rawbytes_finalizer);
    if (!rb) {
        free(buf);
        np_throw("IOError: out of memory");
    }
    rb->data = buf;
    rb->len = (int64_t)got;
    return rb;
}

int64_t np_fs_read_all_len(void* h) {
    NpRawBytes* rb = (NpRawBytes*)h;
    return rb ? rb->len : 0;
}

void np_fs_read_all_copy(void* h, void* dst) {
    NpRawBytes* rb = (NpRawBytes*)h;
    if (rb && rb->len > 0 && dst && rb->data) {
        memcpy(dst, rb->data, (size_t)rb->len);
    }
}

void np_fs_read_all_close(void* h) {
    NpRawBytes* rb = (NpRawBytes*)h;
    if (!rb) return;
    np_gc_set_finalizer(rb, NULL);
    free(rb->data);
    rb->data = NULL;
    rb->len = 0;
}

void np_fs_write_raw(const char* path, const void* src, int64_t nbytes) {
    if (!path) path = "";
    FILE* f = np_fopen_u8(path, "wb");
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

void np_fs_append_raw(const char* path, const void* src, int64_t nbytes) {
    if (!path) path = "";
    FILE* f = np_fopen_u8(path, "ab");
    if (!f) {
        np_throwf("IOError: cannot append binary file '%s'", path);
    }
    if (nbytes > 0 && src) {
        size_t put = fwrite(src, 1, (size_t)nbytes, f);
        if ((int64_t)put != nbytes) {
            fclose(f);
            np_throwf("IOError: failed appending %lld bytes to '%s'", (long long)nbytes, path);
        }
    }
    fclose(f);
}

typedef struct NpFileStream {
    FILE* fp;
    int eof;
} NpFileStream;

static void np_file_finalizer(void* ptr) {
    NpFileStream* s = (NpFileStream*)ptr;
    if (s && s->fp) {
        fclose(s->fp);
        s->fp = NULL;
    }
}

void* np_file_open(const char* path, const char* mode) {
    if (!path) path = "";
    if (!mode || !mode[0]) mode = "r";
    FILE* f = np_fopen_u8(path, mode);
    if (!f) {
        np_throwf("IOError: cannot open file '%s' with mode '%s'", path, mode);
    }
    NpFileStream* s = (NpFileStream*)np_alloc_finalizable((int64_t)sizeof(NpFileStream), np_file_finalizer);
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
    if (!s || !s->fp) np_throw("IOError: write to closed file");
    if (!text) return;
    size_t n = strlen(text);
    if (n > 0) {
        size_t put = fwrite(text, 1, n, s->fp);
        if (put != n) {
            np_throw("IOError: failed writing to file");
        }
    }
}

void np_file_write_bytes(void* h, const void* src, int64_t nbytes) {
    NpFileStream* s = (NpFileStream*)h;
    if (!s || !s->fp) np_throw("IOError: write_bytes to closed file");
    if (nbytes > 0 && src) {
        size_t put = fwrite(src, 1, (size_t)nbytes, s->fp);
        if ((int64_t)put != nbytes) {
            np_throw("IOError: failed writing bytes to file");
        }
    }
}

int64_t np_file_read_bytes_into(void* h, void* dst, int64_t nbytes) {
    NpFileStream* s = (NpFileStream*)h;
    if (!s || !s->fp) np_throw("IOError: read_bytes on closed file");
    if (nbytes <= 0 || !dst) return 0;
    size_t got = fread(dst, 1, (size_t)nbytes, s->fp);
    if (got == 0 && feof(s->fp)) s->eof = 1;
    return (int64_t)got;
}

char* np_file_read_str(void* h, int64_t nbytes) {
    NpFileStream* s = (NpFileStream*)h;
    if (!s || !s->fp) np_throw("IOError: read on closed file");
    if (nbytes < 0) {
        size_t cap = 1024;
        size_t len = 0;
        char* buf = (char*)malloc(cap);
        if (!buf) np_throw("IOError: out of memory");
        for (;;) {
            if (len + 1 >= cap) {
                cap *= 2;
                char* nb = (char*)realloc(buf, cap);
                if (!nb) {
                    free(buf);
                    np_throw("IOError: out of memory");
                }
                buf = nb;
            }
            size_t got = fread(buf + len, 1, cap - 1 - len, s->fp);
            len += got;
            if (got == 0) break;
        }
        buf[len] = '\0';
        if (len == 0 && feof(s->fp)) s->eof = 1;
        char* out = np_strdup_gc(buf);
        free(buf);
        return out;
    }
    if (nbytes == 0) return np_strdup_gc("");
    char* buf = (char*)malloc((size_t)nbytes + 1);
    if (!buf) np_throw("IOError: out of memory");
    size_t got = fread(buf, 1, (size_t)nbytes, s->fp);
    buf[got] = '\0';
    if (got == 0 && feof(s->fp)) s->eof = 1;
    char* out = np_strdup_gc(buf);
    free(buf);
    return out;
}

int64_t np_file_seek(void* h, int64_t offset, int64_t whence) {
    NpFileStream* s = (NpFileStream*)h;
    if (!s || !s->fp) np_throw("IOError: seek on closed file");
    int w = SEEK_SET;
    if (whence == 1) w = SEEK_CUR;
    else if (whence == 2) w = SEEK_END;
#ifdef _WIN32
    if (_fseeki64(s->fp, offset, w) != 0) np_throw("IOError: seek failed");
    s->eof = 0;
    return (int64_t)_ftelli64(s->fp);
#else
    if (fseeko(s->fp, (off_t)offset, w) != 0) np_throw("IOError: seek failed");
    s->eof = 0;
    return (int64_t)ftello(s->fp);
#endif
}

int64_t np_file_tell(void* h) {
    NpFileStream* s = (NpFileStream*)h;
    if (!s || !s->fp) np_throw("IOError: tell on closed file");
#ifdef _WIN32
    return (int64_t)_ftelli64(s->fp);
#else
    return (int64_t)ftello(s->fp);
#endif
}

int64_t np_file_size(void* h) {
    NpFileStream* s = (NpFileStream*)h;
    if (!s || !s->fp) np_throw("IOError: size on closed file");
#ifdef _WIN32
    int64_t cur = (int64_t)_ftelli64(s->fp);
    if (_fseeki64(s->fp, 0, SEEK_END) != 0) return -1;
    int64_t end = (int64_t)_ftelli64(s->fp);
    _fseeki64(s->fp, cur, SEEK_SET);
    return end;
#else
    off_t cur = ftello(s->fp);
    if (fseeko(s->fp, 0, SEEK_END) != 0) return -1;
    off_t end = ftello(s->fp);
    fseeko(s->fp, cur, SEEK_SET);
    return (int64_t)end;
#endif
}

void np_file_truncate(void* h, int64_t size) {
    NpFileStream* s = (NpFileStream*)h;
    if (!s || !s->fp) np_throw("IOError: truncate on closed file");
    fflush(s->fp);
#ifdef _WIN32
    if (_chsize_s(_fileno(s->fp), size) != 0) np_throw("IOError: truncate failed");
#else
    if (ftruncate(fileno(s->fp), (off_t)size) != 0) np_throw("IOError: truncate failed");
#endif
}

void np_file_flush(void* h) {
    NpFileStream* s = (NpFileStream*)h;
    if (s && s->fp) fflush(s->fp);
}

void np_file_sync(void* h) {
    NpFileStream* s = (NpFileStream*)h;
    if (!s || !s->fp) np_throw("IOError: sync on closed file");
    fflush(s->fp);
#ifdef _WIN32
    _commit(_fileno(s->fp));
#else
    fsync(fileno(s->fp));
#endif
}

void* np_file_read_all_open(void* h) {
    NpFileStream* s = (NpFileStream*)h;
    if (!s || !s->fp) np_throw("IOError: read_all_bytes on closed file");
    size_t cap = 4096;
    size_t len = 0;
    char* buf = (char*)malloc(cap);
    if (!buf) np_throw("IOError: out of memory");
    for (;;) {
        if (len == cap) {
            cap *= 2;
            char* nb = (char*)realloc(buf, cap);
            if (!nb) {
                free(buf);
                np_throw("IOError: out of memory");
            }
            buf = nb;
        }
        size_t got = fread(buf + len, 1, cap - len, s->fp);
        len += got;
        if (got == 0) {
            if (ferror(s->fp)) {
                free(buf);
                np_throw("IOError: failed reading from file");
            }
            s->eof = 1;
            break;
        }
    }
    NpRawBytes* rb = (NpRawBytes*)np_alloc_finalizable((int64_t)sizeof(NpRawBytes), np_rawbytes_finalizer);
    if (!rb) {
        free(buf);
        np_throw("IOError: out of memory");
    }
    rb->data = buf;
    rb->len = (int64_t)len;
    return rb;
}

bool np_file_lock(void* h, bool exclusive, bool nonblocking) {
    NpFileStream* s = (NpFileStream*)h;
    if (!s || !s->fp) return false;
#ifdef _WIN32
    HANDLE fh = (HANDLE)_get_osfhandle(_fileno(s->fp));
    if (fh == INVALID_HANDLE_VALUE) return false;
    OVERLAPPED ov;
    memset(&ov, 0, sizeof(ov));
    DWORD flags = 0;
    if (exclusive) flags |= LOCKFILE_EXCLUSIVE_LOCK;
    if (nonblocking) flags |= LOCKFILE_FAIL_IMMEDIATELY;
    return LockFileEx(fh, flags, 0, 0xFFFFFFFFu, 0xFFFFFFFFu, &ov) != 0;
#else
    int op = exclusive ? LOCK_EX : LOCK_SH;
    if (nonblocking) op |= LOCK_NB;
    return flock(fileno(s->fp), op) == 0;
#endif
}

bool np_file_unlock(void* h) {
    NpFileStream* s = (NpFileStream*)h;
    if (!s || !s->fp) return false;
#ifdef _WIN32
    HANDLE fh = (HANDLE)_get_osfhandle(_fileno(s->fp));
    if (fh == INVALID_HANDLE_VALUE) return false;
    OVERLAPPED ov;
    memset(&ov, 0, sizeof(ov));
    return UnlockFileEx(fh, 0, 0xFFFFFFFFu, 0xFFFFFFFFu, &ov) != 0;
#else
    return flock(fileno(s->fp), LOCK_UN) == 0;
#endif
}

void np_file_close(void* h) {
    NpFileStream* s = (NpFileStream*)h;
    if (!s) return;
    np_gc_set_finalizer(s, NULL);
    if (s->fp) {
        fclose(s->fp);
        s->fp = NULL;
    }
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

static void np_os_capture_finalize(void* mem) {
    NpCaptureResult* res = (NpCaptureResult*)mem;
    if (res && res->output) {
        free(res->output);
        res->output = NULL;
    }
}

void* np_os_capture_run(const char* cmd) {
    if (!cmd) cmd = "";
    np_gc_park_enter();
#ifdef _WIN32
    wchar_t* wc = np_fs_u8_to_w(cmd);
    FILE* pipe = wc ? _wpopen(wc, L"r") : NULL;
    free(wc);
#else
    FILE* pipe = popen(cmd, "r");
#endif
    if (!pipe) {
        np_gc_park_exit();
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
        np_gc_park_exit();
        np_throw("MemoryError: out of memory reading process output");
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
                np_gc_park_exit();
                np_throw("MemoryError: out of memory growing capture buffer");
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
    np_gc_park_exit();
    NpCaptureResult* res = (NpCaptureResult*)np_alloc_finalizable((int64_t)sizeof(NpCaptureResult), np_os_capture_finalize);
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
    if (!h) return;
    np_os_capture_finalize(h);
    np_gc_set_finalizer(h, NULL);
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
        np_throwf("MemoryError: out of memory in ffi.alloc(%lld)", (long long)nbytes);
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
        np_throwf("MemoryError: out of memory in ffi.realloc(%lld)", (long long)nbytes);
    }
    return np;
}

void np_ffi_free(void* p) {
    free(p);
}

typedef void (*NpFfiDtorFn)(void*);

#ifdef _WIN32
typedef volatile LONG NpFfiAtomicFlag;
static int np_ffi_try_close(NpFfiAtomicFlag* flag) {
    return InterlockedExchange(flag, 1) == 0;
}
static int np_ffi_is_closed(NpFfiAtomicFlag* flag) {
    return InterlockedCompareExchange(flag, 0, 0) != 0;
}
#else
typedef volatile int NpFfiAtomicFlag;
static int np_ffi_try_close(NpFfiAtomicFlag* flag) {
    return __atomic_exchange_n(flag, 1, __ATOMIC_SEQ_CST) == 0;
}
static int np_ffi_is_closed(NpFfiAtomicFlag* flag) {
    return __atomic_load_n(flag, __ATOMIC_SEQ_CST) != 0;
}
#endif

typedef struct NpFfiHandle {
    void* raw;
    NpFfiDtorFn dtor;
    NpFfiAtomicFlag closed;
} NpFfiHandle;

static void np_ffi_handle_finalize(void* mem) {
    NpFfiHandle* h = (NpFfiHandle*)mem;
    if (h && np_ffi_try_close(&h->closed)) {
        void* raw = h->raw;
        NpFfiDtorFn dtor = h->dtor;
        h->raw = NULL;
        h->dtor = NULL;
        if (raw && dtor) {
            dtor(raw);
        }
    }
}

void* np_ffi_handle_new(void* raw_ptr, void* dtor_fn) {
    NpFfiHandle* h = (NpFfiHandle*)np_alloc_finalizable((int64_t)sizeof(NpFfiHandle), np_ffi_handle_finalize);
    h->raw = raw_ptr;
    h->dtor = NULL;
    if (dtor_fn) {
        memcpy(&h->dtor, &dtor_fn, sizeof(h->dtor));
    }
    h->closed = (raw_ptr == NULL) ? 1 : 0;
    return h;
}

void* np_ffi_handle_ptr(void* vh) {
    NpFfiHandle* h = (NpFfiHandle*)vh;
    if (!h || np_ffi_is_closed(&h->closed)) return NULL;
    return h->raw;
}

int64_t np_ffi_handle_is_open(void* vh) {
    NpFfiHandle* h = (NpFfiHandle*)vh;
    return (h && !np_ffi_is_closed(&h->closed) && h->raw != NULL) ? 1 : 0;
}

void np_ffi_handle_close(void* vh) {
    if (vh) np_gc_set_finalizer(vh, NULL);
    np_ffi_handle_finalize(vh);
}

void* np_ffi_handle_release(void* vh) {
    NpFfiHandle* h = (NpFfiHandle*)vh;
    if (!h || !np_ffi_try_close(&h->closed)) return NULL;
    np_gc_set_finalizer(h, NULL);
    void* raw = h->raw;
    h->raw = NULL;
    h->dtor = NULL;
    return raw;
}

void* np_ffi_free_fn_ptr(void) {
    NpFfiDtorFn fn = np_ffi_free;
    void* out = NULL;
    memcpy(&out, &fn, sizeof(out));
    return out;
}

void* np_ffi_ptr_add(void* p, int64_t offset) {
    if (!p) {
        if (offset == 0) return NULL;
        np_throw("RuntimeError: null pointer arithmetic in ffi.ptr_add");
    }
    return (void*)((uint8_t*)p + offset);
}

int64_t np_ffi_ptr_diff(const void* a, const void* b) {
    return (int64_t)((uintptr_t)a - (uintptr_t)b);
}

void np_ffi_copy(void* dst, const void* src, int64_t nbytes) {
    if (nbytes < 0) {
        np_throwf("ValueError: ffi.copy size cannot be negative (%lld)", (long long)nbytes);
    }
    if (nbytes == 0) return;
    if (!dst || !src) {
        np_throw("RuntimeError: null pointer in ffi.copy");
    }
    memmove(dst, src, (size_t)nbytes);
}

void np_ffi_zero(void* dst, int64_t nbytes) {
    if (nbytes < 0) {
        np_throwf("ValueError: ffi.zero size cannot be negative (%lld)", (long long)nbytes);
    }
    if (nbytes == 0) return;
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

int64_t np_ffi_write_cstr_n(void* p, const char* s, int64_t cap) {
    if (!p) np_throw("RuntimeError: null pointer in ffi.write_cstr");
    if (cap <= 0) return 0;
    if (!s) s = "";
    size_t slen = strlen(s);
    size_t take = (slen < (size_t)(cap - 1)) ? slen : (size_t)(cap - 1);
    if (take < slen && take > 0 && (((uint8_t)s[take]) & 0xC0) == 0x80) {
        while (take > 0 && (((uint8_t)s[take - 1]) & 0xC0) == 0x80) {
            take--;
        }
        if (take > 0) take--;
    }
    if (take > 0) memcpy(p, s, take);
    ((char*)p)[take] = '\0';
    return (int64_t)take;
}

void np_ffi_write_cstr(void* p, const char* s, int64_t cap) {
    (void)np_ffi_write_cstr_n(p, s, cap);
}

void* np_ffi_cstr_ptr(const char* s) {
    return (void*)(s ? s : "");
}

#ifdef _MSC_VER
static __declspec(thread) char g_np_ffi_dlerror[512] = "";
#else
static _Thread_local char g_np_ffi_dlerror[512] = "";
#endif

#ifdef _WIN32
static void np_ffi_set_dlerror_win32(DWORD err) {
    if (err == 0) {
        g_np_ffi_dlerror[0] = '\0';
        return;
    }
    LPWSTR wbuf = NULL;
    DWORD n = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        NULL, err, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), (LPWSTR)&wbuf, 0, NULL);
    if (n > 0 && wbuf) {
        while (n > 0 && (wbuf[n - 1] == L'\r' || wbuf[n - 1] == L'\n' || wbuf[n - 1] == L' ')) {
            wbuf[--n] = L'\0';
        }
        char* u8 = np_fs_w_to_u8_malloc(wbuf);
        LocalFree(wbuf);
        if (u8) {
            snprintf(g_np_ffi_dlerror, sizeof(g_np_ffi_dlerror), "%s", u8);
            free(u8);
            return;
        }
    } else if (wbuf) {
        LocalFree(wbuf);
    }
    snprintf(g_np_ffi_dlerror, sizeof(g_np_ffi_dlerror), "Win32 error %lu", (unsigned long)err);
}
#else
static void np_ffi_set_dlerror_posix(const char* err) {
    if (err && err[0] != '\0') {
        snprintf(g_np_ffi_dlerror, sizeof(g_np_ffi_dlerror), "%s", err);
    } else {
        g_np_ffi_dlerror[0] = '\0';
    }
}
#endif

void* np_ffi_dlopen(const char* path) {
    g_np_ffi_dlerror[0] = '\0';
    if (!path || path[0] == '\0') {
        snprintf(g_np_ffi_dlerror, sizeof(g_np_ffi_dlerror), "empty library path");
        return NULL;
    }
#ifdef _WIN32
    wchar_t* wp = np_fs_u8_to_w(path);
    if (!wp) {
        np_ffi_set_dlerror_win32(GetLastError());
        return NULL;
    }
    HMODULE h = LoadLibraryW(wp);
    free(wp);
    if (!h) {
        np_ffi_set_dlerror_win32(GetLastError());
    }
    return (void*)h;
#else
    dlerror();
    void* h = dlopen(path, RTLD_LAZY);
    if (!h) {
        np_ffi_set_dlerror_posix(dlerror());
    }
    return h;
#endif
}

void* np_ffi_dlsym(void* lib, const char* name) {
    g_np_ffi_dlerror[0] = '\0';
    if (!lib || !name || name[0] == '\0') {
        snprintf(g_np_ffi_dlerror, sizeof(g_np_ffi_dlerror), "invalid library handle or symbol name");
        return NULL;
    }
#ifdef _WIN32
    FARPROC p = GetProcAddress((HMODULE)lib, name);
    if (!p) {
        np_ffi_set_dlerror_win32(GetLastError());
    }
    return (void*)p;
#else
    dlerror();
    void* p = dlsym(lib, name);
    const char* err = dlerror();
    if (err) {
        np_ffi_set_dlerror_posix(err);
    }
    return p;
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

char* np_ffi_dlerror(void) {
    return np_strdup_gc(g_np_ffi_dlerror);
}

/* --- Aligned allocation --- */

void* np_ffi_aligned_alloc(int64_t align, int64_t nbytes) {
    if (align <= 0 || (align & (align - 1)) != 0) {
        np_throwf("ValueError: ffi.aligned_alloc alignment must be a positive power of 2, got %lld", (long long)align);
    }
    if (nbytes < 0) {
        np_throwf("ValueError: ffi.aligned_alloc size cannot be negative (%lld)", (long long)nbytes);
    }
    size_t sz = (nbytes == 0) ? 1 : (size_t)nbytes;
    size_t al = (size_t)align;
    void* p = NULL;
#ifdef _WIN32
    p = _aligned_malloc(sz, al);
#else
    if (al < sizeof(void*)) al = sizeof(void*);
    if (posix_memalign(&p, al, sz) != 0) {
        p = NULL;
    }
#endif
    if (!p) {
        np_throwf("MemoryError: out of memory in ffi.aligned_alloc(%lld, %lld)", (long long)align, (long long)nbytes);
    }
    memset(p, 0, sz);
    return p;
}

void np_ffi_aligned_free(void* p) {
    if (!p) return;
#ifdef _WIN32
    _aligned_free(p);
#else
    free(p);
#endif
}

void* np_ffi_aligned_free_fn_ptr(void) {
    NpFfiDtorFn fn = np_ffi_aligned_free;
    void* out = NULL;
    memcpy(&out, &fn, sizeof(out));
    return out;
}

/* --- Pointer / memory helpers --- */

int64_t np_ffi_ptr_to_int(const void* p) {
    return (int64_t)(uintptr_t)p;
}

void* np_ffi_int_to_ptr(int64_t addr) {
    return (void*)(uintptr_t)addr;
}

void np_ffi_fill(void* dst, int64_t byte_val, int64_t nbytes) {
    if (nbytes < 0) {
        np_throwf("ValueError: ffi.fill size cannot be negative (%lld)", (long long)nbytes);
    }
    if (nbytes == 0) return;
    if (!dst) {
        np_throw("RuntimeError: null pointer in ffi.fill");
    }
    memset(dst, (int)(byte_val & 0xFF), (size_t)nbytes);
}

int64_t np_ffi_memcmp(const void* a, const void* b, int64_t nbytes) {
    if (nbytes < 0) {
        np_throwf("ValueError: ffi.memcmp size cannot be negative (%lld)", (long long)nbytes);
    }
    if (nbytes == 0) return 0;
    if (!a || !b) {
        np_throw("RuntimeError: null pointer in ffi.memcmp");
    }
    int r = memcmp(a, b, (size_t)nbytes);
    return (r < 0) ? -1 : (r > 0 ? 1 : 0);
}

/* --- GC-finalized Library handle --- */

typedef struct NpFfiLib {
    void* handle;
    int owned;
    NpFfiAtomicFlag closed;
} NpFfiLib;

static void np_ffi_lib_finalize(void* mem) {
    NpFfiLib* l = (NpFfiLib*)mem;
    if (l && np_ffi_try_close(&l->closed)) {
        void* h = l->handle;
        int owned = l->owned;
        l->handle = NULL;
        if (h && owned) {
            np_ffi_dlclose(h);
        }
    }
}

void* np_ffi_lib_open(const char* path) {
    void* h = np_ffi_dlopen(path);
    if (!h) return NULL;
    NpFfiLib* l = (NpFfiLib*)np_alloc_finalizable((int64_t)sizeof(NpFfiLib), np_ffi_lib_finalize);
    l->handle = h;
    l->owned = 1;
    l->closed = 0;
    return l;
}

void* np_ffi_lib_open_self(void) {
    g_np_ffi_dlerror[0] = '\0';
#ifdef _WIN32
    HMODULE h = GetModuleHandleW(NULL);
    if (!h) {
        np_ffi_set_dlerror_win32(GetLastError());
        return NULL;
    }
    NpFfiLib* l = (NpFfiLib*)np_alloc_finalizable((int64_t)sizeof(NpFfiLib), np_ffi_lib_finalize);
    l->handle = (void*)h;
    l->owned = 0;
    l->closed = 0;
    return l;
#else
    dlerror();
    void* h = dlopen(NULL, RTLD_LAZY);
    if (!h) {
        np_ffi_set_dlerror_posix(dlerror());
        return NULL;
    }
    NpFfiLib* l = (NpFfiLib*)np_alloc_finalizable((int64_t)sizeof(NpFfiLib), np_ffi_lib_finalize);
    l->handle = h;
    l->owned = 1;
    l->closed = 0;
    return l;
#endif
}

void* np_ffi_lib_handle(void* vl) {
    NpFfiLib* l = (NpFfiLib*)vl;
    if (!l || np_ffi_is_closed(&l->closed)) return NULL;
    return l->handle;
}

int64_t np_ffi_lib_is_open(void* vl) {
    NpFfiLib* l = (NpFfiLib*)vl;
    return (l && !np_ffi_is_closed(&l->closed) && l->handle != NULL) ? 1 : 0;
}

void* np_ffi_lib_sym(void* vl, const char* name) {
    NpFfiLib* l = (NpFfiLib*)vl;
    if (!l || np_ffi_is_closed(&l->closed) || !l->handle) return NULL;
    return np_ffi_dlsym(l->handle, name);
}

void np_ffi_lib_close(void* vl) {
    if (vl) np_gc_set_finalizer(vl, NULL);
    np_ffi_lib_finalize(vl);
}

/* --- OS error helpers --- */

int64_t np_ffi_last_errno(void) {
    return (int64_t)errno;
}

void np_ffi_set_errno(int64_t val) {
    errno = (int)val;
}

int64_t np_ffi_last_os_error(void) {
#ifdef _WIN32
    return (int64_t)GetLastError();
#else
    return (int64_t)errno;
#endif
}

char* np_ffi_format_os_error(int64_t code) {
#ifdef _WIN32
    LPWSTR wbuf = NULL;
    DWORD n = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        NULL, (DWORD)code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), (LPWSTR)&wbuf, 0, NULL);
    if (n > 0 && wbuf) {
        while (n > 0 && (wbuf[n - 1] == L'\r' || wbuf[n - 1] == L'\n' || wbuf[n - 1] == L' ')) {
            wbuf[--n] = L'\0';
        }
        char* u8 = np_fs_w_to_u8_malloc(wbuf);
        LocalFree(wbuf);
        if (u8) {
            char* res = np_strdup_gc(u8);
            free(u8);
            return res;
        }
    } else if (wbuf) {
        LocalFree(wbuf);
    }
    char fallback[64];
    snprintf(fallback, sizeof(fallback), "Win32 error %lld", (long long)code);
    return np_strdup_gc(fallback);
#else
    const char* msg = strerror((int)code);
    return np_strdup_gc(msg ? msg : "unknown error");
#endif
}

/* --- UTF-16LE wide string helpers --- */

static uint32_t np_ffi_utf8_next(const uint8_t** p) {
    const uint8_t* s = *p;
    uint8_t c = s[0];
    if (c < 0x80) {
        *p = s + 1;
        return c;
    }
    if ((c & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(c & 0x1F) << 6) | (uint32_t)(s[1] & 0x3F);
        *p = s + 2;
        return (cp >= 0x80) ? cp : 0xFFFDu;
    }
    if ((c & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(c & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) | (uint32_t)(s[2] & 0x3F);
        *p = s + 3;
        return (cp >= 0x800 && !(cp >= 0xD800 && cp <= 0xDFFF)) ? cp : 0xFFFDu;
    }
    if ((c & 0xF8) == 0xF0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(c & 0x07) << 18) | ((uint32_t)(s[1] & 0x3F) << 12) |
                      ((uint32_t)(s[2] & 0x3F) << 6) | (uint32_t)(s[3] & 0x3F);
        *p = s + 4;
        return (cp >= 0x10000 && cp <= 0x10FFFF) ? cp : 0xFFFDu;
    }
    *p = s + 1;
    return 0xFFFDu;
}

static int64_t np_ffi_utf8_encode_cp(uint32_t cp, char* dst) {
    if (cp < 0x80) {
        if (dst) dst[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        if (dst) {
            dst[0] = (char)(0xC0 | (cp >> 6));
            dst[1] = (char)(0x80 | (cp & 0x3F));
        }
        return 2;
    }
    if (cp < 0x10000) {
        if (dst) {
            dst[0] = (char)(0xE0 | (cp >> 12));
            dst[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
            dst[2] = (char)(0x80 | (cp & 0x3F));
        }
        return 3;
    }
    if (dst) {
        dst[0] = (char)(0xF0 | (cp >> 18));
        dst[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        dst[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        dst[3] = (char)(0x80 | (cp & 0x3F));
    }
    return 4;
}

static uint16_t np_ffi_load_u16_ua(const uint8_t* raw, int64_t idx) {
    int64_t off = idx * 2;
    return (uint16_t)raw[off] | ((uint16_t)raw[off + 1] << 8);
}

static void np_ffi_store_u16_ua(uint8_t* raw, int64_t idx, uint16_t u) {
    int64_t off = idx * 2;
    raw[off] = (uint8_t)(u & 0xFFu);
    raw[off + 1] = (uint8_t)((u >> 8) & 0xFFu);
}

static char* np_ffi_read_wstr_impl(const void* p, int64_t max_units) {
    if (!p || max_units == 0) return np_strdup_gc("");
    const uint8_t* raw = (const uint8_t*)p;
    int64_t units = 0;
    while ((max_units < 0 || units < max_units) && np_ffi_load_u16_ua(raw, units) != 0) {
        units++;
    }
    int64_t out_len = 0;
    for (int64_t i = 0; i < units; ++i) {
        uint16_t u = np_ffi_load_u16_ua(raw, i);
        uint32_t cp = u;
        if (u >= 0xD800 && u <= 0xDBFF && (i + 1) < units) {
            uint16_t u2 = np_ffi_load_u16_ua(raw, i + 1);
            if (u2 >= 0xDC00 && u2 <= 0xDFFF) {
                cp = 0x10000u + (((uint32_t)(u - 0xD800u) << 10) | (uint32_t)(u2 - 0xDC00u));
                i++;
            } else {
                cp = 0xFFFDu;
            }
        } else if (u >= 0xD800 && u <= 0xDFFF) {
            cp = 0xFFFDu;
        }
        out_len += np_ffi_utf8_encode_cp(cp, NULL);
    }
    char* out = (char*)np_alloc(out_len + 1);
    int64_t pos = 0;
    for (int64_t i = 0; i < units; ++i) {
        uint16_t u = np_ffi_load_u16_ua(raw, i);
        uint32_t cp = u;
        if (u >= 0xD800 && u <= 0xDBFF && (i + 1) < units) {
            uint16_t u2 = np_ffi_load_u16_ua(raw, i + 1);
            if (u2 >= 0xDC00 && u2 <= 0xDFFF) {
                cp = 0x10000u + (((uint32_t)(u - 0xD800u) << 10) | (uint32_t)(u2 - 0xDC00u));
                i++;
            } else {
                cp = 0xFFFDu;
            }
        } else if (u >= 0xD800 && u <= 0xDFFF) {
            cp = 0xFFFDu;
        }
        pos += np_ffi_utf8_encode_cp(cp, out + pos);
    }
    out[pos] = '\0';
    return out;
}

char* np_ffi_read_wstr(const void* p) {
    return np_ffi_read_wstr_impl(p, -1);
}

char* np_ffi_read_wstr_n(const void* p, int64_t max_units) {
    if (max_units <= 0) return np_strdup_gc("");
    return np_ffi_read_wstr_impl(p, max_units);
}

int64_t np_ffi_write_wstr(void* p, const char* s, int64_t cap_units) {
    if (!p) np_throw("RuntimeError: null pointer in ffi.write_wstr");
    if (cap_units <= 0) return 0;
    if (!s) s = "";
    uint8_t* raw = (uint8_t*)p;
    int64_t max_write = cap_units - 1;
    int64_t written = 0;
    const uint8_t* cur = (const uint8_t*)s;
    while (*cur != '\0') {
        uint32_t cp = np_ffi_utf8_next(&cur);
        if (cp < 0x10000u) {
            if (written + 1 > max_write) break;
            np_ffi_store_u16_ua(raw, written++, (uint16_t)cp);
        } else {
            if (written + 2 > max_write) break;
            uint32_t v = cp - 0x10000u;
            np_ffi_store_u16_ua(raw, written++, (uint16_t)(0xD800u + (v >> 10)));
            np_ffi_store_u16_ua(raw, written++, (uint16_t)(0xDC00u + (v & 0x3FFu)));
        }
    }
    np_ffi_store_u16_ua(raw, written, 0);
    return written;
}

int64_t np_ffi_wstr_utf16_len(const char* s) {
    if (!s) return 0;
    int64_t units = 0;
    const uint8_t* cur = (const uint8_t*)s;
    while (*cur != '\0') {
        uint32_t cp = np_ffi_utf8_next(&cur);
        units += (cp < 0x10000u) ? 1 : 2;
    }
    return units;
}

/* --- Endian-explicit reads & writes --- */

int64_t np_ffi_read_u16_le(const void* p, int64_t off) {
    const uint8_t* b = np_ffi_check_ptr_r(p, off);
    return (int64_t)((uint16_t)b[0] | ((uint16_t)b[1] << 8));
}
int64_t np_ffi_read_i16_le(const void* p, int64_t off) {
    return (int64_t)(int16_t)(uint16_t)np_ffi_read_u16_le(p, off);
}
int64_t np_ffi_read_u16_be(const void* p, int64_t off) {
    const uint8_t* b = np_ffi_check_ptr_r(p, off);
    return (int64_t)(((uint16_t)b[0] << 8) | (uint16_t)b[1]);
}
int64_t np_ffi_read_i16_be(const void* p, int64_t off) {
    return (int64_t)(int16_t)(uint16_t)np_ffi_read_u16_be(p, off);
}

int64_t np_ffi_read_u32_le(const void* p, int64_t off) {
    const uint8_t* b = np_ffi_check_ptr_r(p, off);
    uint32_t v = (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
    return (int64_t)v;
}
int64_t np_ffi_read_i32_le(const void* p, int64_t off) {
    return (int64_t)(int32_t)(uint32_t)np_ffi_read_u32_le(p, off);
}
int64_t np_ffi_read_u32_be(const void* p, int64_t off) {
    const uint8_t* b = np_ffi_check_ptr_r(p, off);
    uint32_t v = ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | (uint32_t)b[3];
    return (int64_t)v;
}
int64_t np_ffi_read_i32_be(const void* p, int64_t off) {
    return (int64_t)(int32_t)(uint32_t)np_ffi_read_u32_be(p, off);
}

int64_t np_ffi_read_u64_le(const void* p, int64_t off) {
    const uint8_t* b = np_ffi_check_ptr_r(p, off);
    uint64_t v = (uint64_t)b[0] | ((uint64_t)b[1] << 8) | ((uint64_t)b[2] << 16) | ((uint64_t)b[3] << 24) |
                 ((uint64_t)b[4] << 32) | ((uint64_t)b[5] << 40) | ((uint64_t)b[6] << 48) | ((uint64_t)b[7] << 56);
    return (int64_t)v;
}
int64_t np_ffi_read_i64_le(const void* p, int64_t off) {
    return np_ffi_read_u64_le(p, off);
}
int64_t np_ffi_read_u64_be(const void* p, int64_t off) {
    const uint8_t* b = np_ffi_check_ptr_r(p, off);
    uint64_t v = ((uint64_t)b[0] << 56) | ((uint64_t)b[1] << 48) | ((uint64_t)b[2] << 40) | ((uint64_t)b[3] << 32) |
                 ((uint64_t)b[4] << 24) | ((uint64_t)b[5] << 16) | ((uint64_t)b[6] << 8) | (uint64_t)b[7];
    return (int64_t)v;
}
int64_t np_ffi_read_i64_be(const void* p, int64_t off) {
    return np_ffi_read_u64_be(p, off);
}

double np_ffi_read_f32_le(const void* p, int64_t off) {
    uint32_t bits = (uint32_t)np_ffi_read_u32_le(p, off);
    float f = 0.0f;
    memcpy(&f, &bits, sizeof(f));
    return (double)f;
}
double np_ffi_read_f32_be(const void* p, int64_t off) {
    uint32_t bits = (uint32_t)np_ffi_read_u32_be(p, off);
    float f = 0.0f;
    memcpy(&f, &bits, sizeof(f));
    return (double)f;
}
double np_ffi_read_f64_le(const void* p, int64_t off) {
    uint64_t bits = (uint64_t)np_ffi_read_u64_le(p, off);
    double d = 0.0;
    memcpy(&d, &bits, sizeof(d));
    return d;
}
double np_ffi_read_f64_be(const void* p, int64_t off) {
    uint64_t bits = (uint64_t)np_ffi_read_u64_be(p, off);
    double d = 0.0;
    memcpy(&d, &bits, sizeof(d));
    return d;
}

void np_ffi_write_u16_le(void* p, int64_t off, int64_t val) {
    uint8_t* b = np_ffi_check_ptr_w(p, off);
    uint16_t v = (uint16_t)val;
    b[0] = (uint8_t)(v & 0xFFu);
    b[1] = (uint8_t)((v >> 8) & 0xFFu);
}
void np_ffi_write_i16_le(void* p, int64_t off, int64_t val) { np_ffi_write_u16_le(p, off, val); }
void np_ffi_write_u16_be(void* p, int64_t off, int64_t val) {
    uint8_t* b = np_ffi_check_ptr_w(p, off);
    uint16_t v = (uint16_t)val;
    b[0] = (uint8_t)((v >> 8) & 0xFFu);
    b[1] = (uint8_t)(v & 0xFFu);
}
void np_ffi_write_i16_be(void* p, int64_t off, int64_t val) { np_ffi_write_u16_be(p, off, val); }

void np_ffi_write_u32_le(void* p, int64_t off, int64_t val) {
    uint8_t* b = np_ffi_check_ptr_w(p, off);
    uint32_t v = (uint32_t)val;
    b[0] = (uint8_t)(v & 0xFFu);
    b[1] = (uint8_t)((v >> 8) & 0xFFu);
    b[2] = (uint8_t)((v >> 16) & 0xFFu);
    b[3] = (uint8_t)((v >> 24) & 0xFFu);
}
void np_ffi_write_i32_le(void* p, int64_t off, int64_t val) { np_ffi_write_u32_le(p, off, val); }
void np_ffi_write_u32_be(void* p, int64_t off, int64_t val) {
    uint8_t* b = np_ffi_check_ptr_w(p, off);
    uint32_t v = (uint32_t)val;
    b[0] = (uint8_t)((v >> 24) & 0xFFu);
    b[1] = (uint8_t)((v >> 16) & 0xFFu);
    b[2] = (uint8_t)((v >> 8) & 0xFFu);
    b[3] = (uint8_t)(v & 0xFFu);
}
void np_ffi_write_i32_be(void* p, int64_t off, int64_t val) { np_ffi_write_u32_be(p, off, val); }

void np_ffi_write_u64_le(void* p, int64_t off, int64_t val) {
    uint8_t* b = np_ffi_check_ptr_w(p, off);
    uint64_t v = (uint64_t)val;
    for (int i = 0; i < 8; ++i) b[i] = (uint8_t)((v >> (i * 8)) & 0xFFu);
}
void np_ffi_write_i64_le(void* p, int64_t off, int64_t val) { np_ffi_write_u64_le(p, off, val); }
void np_ffi_write_u64_be(void* p, int64_t off, int64_t val) {
    uint8_t* b = np_ffi_check_ptr_w(p, off);
    uint64_t v = (uint64_t)val;
    for (int i = 0; i < 8; ++i) b[i] = (uint8_t)((v >> ((7 - i) * 8)) & 0xFFu);
}
void np_ffi_write_i64_be(void* p, int64_t off, int64_t val) { np_ffi_write_u64_be(p, off, val); }

void np_ffi_write_f32_le(void* p, int64_t off, double val) {
    float f = (float)val;
    uint32_t bits = 0;
    memcpy(&bits, &f, sizeof(bits));
    np_ffi_write_u32_le(p, off, (int64_t)bits);
}
void np_ffi_write_f32_be(void* p, int64_t off, double val) {
    float f = (float)val;
    uint32_t bits = 0;
    memcpy(&bits, &f, sizeof(bits));
    np_ffi_write_u32_be(p, off, (int64_t)bits);
}
void np_ffi_write_f64_le(void* p, int64_t off, double val) {
    uint64_t bits = 0;
    memcpy(&bits, &val, sizeof(bits));
    np_ffi_write_u64_le(p, off, (int64_t)bits);
}
void np_ffi_write_f64_be(void* p, int64_t off, double val) {
    uint64_t bits = 0;
    memcpy(&bits, &val, sizeof(bits));
    np_ffi_write_u64_be(p, off, (int64_t)bits);
}

/* --- Platform ABI queries --- */

int64_t np_ffi_ptr_size(void) { return (int64_t)sizeof(void*); }
int64_t np_ffi_c_long_size(void) { return (int64_t)sizeof(long); }
int64_t np_ffi_wchar_size(void) { return (int64_t)sizeof(wchar_t); }
int64_t np_ffi_is_little_endian(void) {
    uint16_t x = 1;
    uint8_t b = 0;
    memcpy(&b, &x, 1);
    return b == 1 ? 1 : 0;
}

/* --- GC-finalized Arena --- */

typedef struct NpFfiArenaEntry {
    void* ptr;
    NpFfiDtorFn dtor;
} NpFfiArenaEntry;

typedef struct NpFfiArena {
    NpFfiArenaEntry* items;
    int64_t len;
    int64_t cap;
    NpFfiAtomicFlag closed;
} NpFfiArena;

static void np_ffi_arena_free_entries(NpFfiArena* a) {
    if (!a || !a->items) return;
    while (a->len > 0) {
        int64_t i = a->len - 1;
        a->len = i;
        void* p = a->items[i].ptr;
        NpFfiDtorFn dtor = a->items[i].dtor;
        a->items[i].ptr = NULL;
        a->items[i].dtor = NULL;
        if (p && dtor) {
            dtor(p);
        }
    }
}

static void np_ffi_arena_finalize(void* mem) {
    NpFfiArena* a = (NpFfiArena*)mem;
    if (a && np_ffi_try_close(&a->closed)) {
        np_ffi_arena_free_entries(a);
        free(a->items);
        a->items = NULL;
        a->cap = 0;
    }
}

static void np_ffi_arena_reserve(NpFfiArena* a) {
    if (a->len >= a->cap) {
        int64_t new_cap = (a->cap == 0) ? 16 : a->cap * 2;
        NpFfiArenaEntry* ni = (NpFfiArenaEntry*)realloc(a->items, (size_t)new_cap * sizeof(NpFfiArenaEntry));
        if (!ni) np_throw("MemoryError: out of memory in ffi.Arena");
        a->items = ni;
        a->cap = new_cap;
    }
}

void* np_ffi_arena_new(void) {
    NpFfiArena* a = (NpFfiArena*)np_alloc_finalizable((int64_t)sizeof(NpFfiArena), np_ffi_arena_finalize);
    a->items = NULL;
    a->len = 0;
    a->cap = 0;
    a->closed = 0;
    return a;
}

void* np_ffi_arena_track(void* va, void* raw, void* dtor_fn) {
    NpFfiArena* a = (NpFfiArena*)va;
    if (!a || np_ffi_is_closed(&a->closed)) {
        np_throw("FfiError: Arena is closed");
    }
    if (!raw) return NULL;
    np_ffi_arena_reserve(a);
    NpFfiDtorFn fn = NULL;
    if (dtor_fn) memcpy(&fn, &dtor_fn, sizeof(fn));
    a->items[a->len].ptr = raw;
    a->items[a->len].dtor = fn;
    a->len++;
    return raw;
}

void* np_ffi_arena_alloc(void* va, int64_t nbytes) {
    NpFfiArena* a = (NpFfiArena*)va;
    if (!a || np_ffi_is_closed(&a->closed)) np_throw("FfiError: Arena is closed");
    np_ffi_arena_reserve(a);
    void* p = np_ffi_alloc(nbytes);
    return np_ffi_arena_track(va, p, np_ffi_free_fn_ptr());
}

void* np_ffi_arena_aligned_alloc(void* va, int64_t align, int64_t nbytes) {
    NpFfiArena* a = (NpFfiArena*)va;
    if (!a || np_ffi_is_closed(&a->closed)) np_throw("FfiError: Arena is closed");
    np_ffi_arena_reserve(a);
    void* p = np_ffi_aligned_alloc(align, nbytes);
    return np_ffi_arena_track(va, p, np_ffi_aligned_free_fn_ptr());
}

int64_t np_ffi_arena_count(void* va) {
    NpFfiArena* a = (NpFfiArena*)va;
    return (a && !np_ffi_is_closed(&a->closed)) ? a->len : 0;
}

int64_t np_ffi_arena_is_open(void* va) {
    NpFfiArena* a = (NpFfiArena*)va;
    return (a && !np_ffi_is_closed(&a->closed)) ? 1 : 0;
}

void np_ffi_arena_reset(void* va) {
    NpFfiArena* a = (NpFfiArena*)va;
    if (!a || np_ffi_is_closed(&a->closed)) np_throw("FfiError: Arena is closed");
    np_ffi_arena_free_entries(a);
}

void np_ffi_arena_close(void* va) {
    if (va) np_gc_set_finalizer(va, NULL);
    np_ffi_arena_finalize(va);
}

/* --- Dynamic function pointer invocation --- */

#define NP_FFI_CHECK_FN(fn) do { if (!(fn)) np_throw("RuntimeError: null function pointer in ffi.call"); } while (0)

int64_t np_ffi_call_i64_0(void* fn) {
    NP_FFI_CHECK_FN(fn);
    int64_t (*f)(void);
    memcpy(&f, &fn, sizeof(f));
    return f();
}
int64_t np_ffi_call_i64_1(void* fn, int64_t a0) {
    NP_FFI_CHECK_FN(fn);
    int64_t (*f)(int64_t);
    memcpy(&f, &fn, sizeof(f));
    return f(a0);
}
int64_t np_ffi_call_i64_2(void* fn, int64_t a0, int64_t a1) {
    NP_FFI_CHECK_FN(fn);
    int64_t (*f)(int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    return f(a0, a1);
}
int64_t np_ffi_call_i64_3(void* fn, int64_t a0, int64_t a1, int64_t a2) {
    NP_FFI_CHECK_FN(fn);
    int64_t (*f)(int64_t, int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    return f(a0, a1, a2);
}
int64_t np_ffi_call_i64_4(void* fn, int64_t a0, int64_t a1, int64_t a2, int64_t a3) {
    NP_FFI_CHECK_FN(fn);
    int64_t (*f)(int64_t, int64_t, int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    return f(a0, a1, a2, a3);
}
int64_t np_ffi_call_i64_5(void* fn, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4) {
    NP_FFI_CHECK_FN(fn);
    int64_t (*f)(int64_t, int64_t, int64_t, int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    return f(a0, a1, a2, a3, a4);
}
int64_t np_ffi_call_i64_6(void* fn, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5) {
    NP_FFI_CHECK_FN(fn);
    int64_t (*f)(int64_t, int64_t, int64_t, int64_t, int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    return f(a0, a1, a2, a3, a4, a5);
}

void* np_ffi_call_ptr_0(void* fn) {
    NP_FFI_CHECK_FN(fn);
    void* (*f)(void);
    memcpy(&f, &fn, sizeof(f));
    return f();
}
void* np_ffi_call_ptr_1(void* fn, int64_t a0) {
    NP_FFI_CHECK_FN(fn);
    void* (*f)(int64_t);
    memcpy(&f, &fn, sizeof(f));
    return f(a0);
}
void* np_ffi_call_ptr_2(void* fn, int64_t a0, int64_t a1) {
    NP_FFI_CHECK_FN(fn);
    void* (*f)(int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    return f(a0, a1);
}
void* np_ffi_call_ptr_3(void* fn, int64_t a0, int64_t a1, int64_t a2) {
    NP_FFI_CHECK_FN(fn);
    void* (*f)(int64_t, int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    return f(a0, a1, a2);
}
void* np_ffi_call_ptr_4(void* fn, int64_t a0, int64_t a1, int64_t a2, int64_t a3) {
    NP_FFI_CHECK_FN(fn);
    void* (*f)(int64_t, int64_t, int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    return f(a0, a1, a2, a3);
}
void* np_ffi_call_ptr_5(void* fn, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4) {
    NP_FFI_CHECK_FN(fn);
    void* (*f)(int64_t, int64_t, int64_t, int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    return f(a0, a1, a2, a3, a4);
}
void* np_ffi_call_ptr_6(void* fn, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5) {
    NP_FFI_CHECK_FN(fn);
    void* (*f)(int64_t, int64_t, int64_t, int64_t, int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    return f(a0, a1, a2, a3, a4, a5);
}

void np_ffi_call_void_0(void* fn) {
    NP_FFI_CHECK_FN(fn);
    void (*f)(void);
    memcpy(&f, &fn, sizeof(f));
    f();
}
void np_ffi_call_void_1(void* fn, int64_t a0) {
    NP_FFI_CHECK_FN(fn);
    void (*f)(int64_t);
    memcpy(&f, &fn, sizeof(f));
    f(a0);
}
void np_ffi_call_void_2(void* fn, int64_t a0, int64_t a1) {
    NP_FFI_CHECK_FN(fn);
    void (*f)(int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    f(a0, a1);
}
void np_ffi_call_void_3(void* fn, int64_t a0, int64_t a1, int64_t a2) {
    NP_FFI_CHECK_FN(fn);
    void (*f)(int64_t, int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    f(a0, a1, a2);
}
void np_ffi_call_void_4(void* fn, int64_t a0, int64_t a1, int64_t a2, int64_t a3) {
    NP_FFI_CHECK_FN(fn);
    void (*f)(int64_t, int64_t, int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    f(a0, a1, a2, a3);
}
void np_ffi_call_void_5(void* fn, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4) {
    NP_FFI_CHECK_FN(fn);
    void (*f)(int64_t, int64_t, int64_t, int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    f(a0, a1, a2, a3, a4);
}
void np_ffi_call_void_6(void* fn, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5) {
    NP_FFI_CHECK_FN(fn);
    void (*f)(int64_t, int64_t, int64_t, int64_t, int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    f(a0, a1, a2, a3, a4, a5);
}

double np_ffi_call_f64_1d(void* fn, double a0) {
    NP_FFI_CHECK_FN(fn);
    double (*f)(double);
    memcpy(&f, &fn, sizeof(f));
    return f(a0);
}

double np_ffi_call_f64_2d(void* fn, double a0, double a1) {
    NP_FFI_CHECK_FN(fn);
    double (*f)(double, double);
    memcpy(&f, &fn, sizeof(f));
    return f(a0, a1);
}

int64_t np_ffi_call_i32_0(void* fn) {
    NP_FFI_CHECK_FN(fn);
    int32_t (*f)(void);
    memcpy(&f, &fn, sizeof(f));
    return (int64_t)f();
}
int64_t np_ffi_call_i32_1(void* fn, int64_t a0) {
    NP_FFI_CHECK_FN(fn);
    int32_t (*f)(int64_t);
    memcpy(&f, &fn, sizeof(f));
    return (int64_t)f(a0);
}
int64_t np_ffi_call_i32_2(void* fn, int64_t a0, int64_t a1) {
    NP_FFI_CHECK_FN(fn);
    int32_t (*f)(int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    return (int64_t)f(a0, a1);
}
int64_t np_ffi_call_i32_3(void* fn, int64_t a0, int64_t a1, int64_t a2) {
    NP_FFI_CHECK_FN(fn);
    int32_t (*f)(int64_t, int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    return (int64_t)f(a0, a1, a2);
}
int64_t np_ffi_call_i32_4(void* fn, int64_t a0, int64_t a1, int64_t a2, int64_t a3) {
    NP_FFI_CHECK_FN(fn);
    int32_t (*f)(int64_t, int64_t, int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    return (int64_t)f(a0, a1, a2, a3);
}
int64_t np_ffi_call_i32_5(void* fn, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4) {
    NP_FFI_CHECK_FN(fn);
    int32_t (*f)(int64_t, int64_t, int64_t, int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    return (int64_t)f(a0, a1, a2, a3, a4);
}
int64_t np_ffi_call_i32_6(void* fn, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5) {
    NP_FFI_CHECK_FN(fn);
    int32_t (*f)(int64_t, int64_t, int64_t, int64_t, int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    return (int64_t)f(a0, a1, a2, a3, a4, a5);
}

int64_t np_ffi_call_u32_0(void* fn) {
    NP_FFI_CHECK_FN(fn);
    uint32_t (*f)(void);
    memcpy(&f, &fn, sizeof(f));
    return (int64_t)(uint64_t)f();
}
int64_t np_ffi_call_u32_1(void* fn, int64_t a0) {
    NP_FFI_CHECK_FN(fn);
    uint32_t (*f)(int64_t);
    memcpy(&f, &fn, sizeof(f));
    return (int64_t)(uint64_t)f(a0);
}
int64_t np_ffi_call_u32_2(void* fn, int64_t a0, int64_t a1) {
    NP_FFI_CHECK_FN(fn);
    uint32_t (*f)(int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    return (int64_t)(uint64_t)f(a0, a1);
}
int64_t np_ffi_call_u32_3(void* fn, int64_t a0, int64_t a1, int64_t a2) {
    NP_FFI_CHECK_FN(fn);
    uint32_t (*f)(int64_t, int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    return (int64_t)(uint64_t)f(a0, a1, a2);
}
int64_t np_ffi_call_u32_4(void* fn, int64_t a0, int64_t a1, int64_t a2, int64_t a3) {
    NP_FFI_CHECK_FN(fn);
    uint32_t (*f)(int64_t, int64_t, int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    return (int64_t)(uint64_t)f(a0, a1, a2, a3);
}
int64_t np_ffi_call_u32_5(void* fn, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4) {
    NP_FFI_CHECK_FN(fn);
    uint32_t (*f)(int64_t, int64_t, int64_t, int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    return (int64_t)(uint64_t)f(a0, a1, a2, a3, a4);
}
int64_t np_ffi_call_u32_6(void* fn, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5) {
    NP_FFI_CHECK_FN(fn);
    uint32_t (*f)(int64_t, int64_t, int64_t, int64_t, int64_t, int64_t);
    memcpy(&f, &fn, sizeof(f));
    return (int64_t)(uint64_t)f(a0, a1, a2, a3, a4, a5);
}

/* --- Security & OS page size --- */

void np_ffi_secure_zero(void* dst, int64_t nbytes) {
    if (nbytes < 0) {
        np_throwf("ValueError: ffi.secure_zero size cannot be negative (%lld)", (long long)nbytes);
    }
    if (nbytes == 0) return;
    if (!dst) {
        np_throw("RuntimeError: null pointer in ffi.secure_zero");
    }
#ifdef _WIN32
    SecureZeroMemory(dst, (size_t)nbytes);
#else
    volatile uint8_t* vp = (volatile uint8_t*)dst;
    for (int64_t i = 0; i < nbytes; ++i) {
        vp[i] = 0;
    }
#endif
}

int64_t np_ffi_page_size(void) {
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return (int64_t)si.dwPageSize;
#else
    long ps = sysconf(_SC_PAGESIZE);
    return ps > 0 ? (int64_t)ps : 4096;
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
 * Milestone 17: Concurrency (OS Threads, Mutex, CondVar, RwLock, Atomic, Channel)
 * ========================================================================= */

typedef int64_t (*NpThreadFn)(int64_t);

typedef struct {
    NpThreadFn fn;
    int64_t arg;
    int64_t result;
    char* error_msg;
#ifdef _WIN32
    volatile long done;
    volatile long refcount;
    HANDLE handle;
#else
    int done;
    int refcount;
    pthread_t handle;
#endif
    int joined_or_detached;
} NpThreadState;

typedef struct {
    NpThreadState* st;
} NpThreadBox;

static void np_thread_state_release(NpThreadState* st) {
    if (!st) return;
#ifdef _WIN32
    if (InterlockedDecrement(&st->refcount) == 0) {
        if (st->error_msg) free(st->error_msg);
        free(st);
    }
#else
    if (__sync_sub_and_fetch(&st->refcount, 1) == 0) {
        if (st->error_msg) free(st->error_msg);
        free(st);
    }
#endif
}

static void np_thread_box_finalize(void* mem) {
    NpThreadBox* box = (NpThreadBox*)mem;
    if (!box || !box->st) return;
    NpThreadState* st = box->st;
    box->st = NULL;
    if (!st->joined_or_detached) {
        st->joined_or_detached = 1;
#ifdef _WIN32
        if (st->handle) {
            CloseHandle(st->handle);
            st->handle = NULL;
        }
#else
        pthread_detach(st->handle);
#endif
    }
    np_thread_state_release(st);
}

#ifdef _WIN32
static unsigned __stdcall np_thread_entry(void* p) {
    NpThreadState* volatile st = (NpThreadState*)p;
    int stack_anchor = 0;
    np_gc_register_thread(&stack_anchor);
    void* jb = np_try_push();
    if (setjmp(*(jmp_buf*)jb) == 0) {
        st->result = st->fn(st->arg);
        np_try_pop();
    } else {
        size_t elen = strlen(g_last_error_buf);
        st->error_msg = (char*)malloc(elen + 1);
        if (st->error_msg) memcpy(st->error_msg, g_last_error_buf, elen + 1);
    }
    InterlockedExchange(&st->done, 1);
    np_gc_unregister_thread();
    InterlockedDecrement(&g_np_active_threads);
    np_thread_state_release(st);
    return 0;
}
#else
static void* np_thread_entry(void* p) {
    NpThreadState* volatile st = (NpThreadState*)p;
    int stack_anchor = 0;
    np_gc_register_thread(&stack_anchor);
    void* jb = np_try_push();
    if (setjmp(*(jmp_buf*)jb) == 0) {
        st->result = st->fn(st->arg);
        np_try_pop();
    } else {
        size_t elen = strlen(g_last_error_buf);
        st->error_msg = (char*)malloc(elen + 1);
        if (st->error_msg) memcpy(st->error_msg, g_last_error_buf, elen + 1);
    }
    __sync_lock_test_and_set(&st->done, 1);
    np_gc_unregister_thread();
    __sync_sub_and_fetch(&g_np_active_threads, 1);
    np_thread_state_release(st);
    return NULL;
}
#endif

void* np_thread_spawn(void* fn_ptr, int64_t arg) {
    if (!fn_ptr) np_throw("ThreadError: null function pointer");
    NpThreadState* st = (NpThreadState*)calloc(1, sizeof(NpThreadState));
    if (!st) np_throw("MemoryError: out of memory allocating thread");
    st->fn = (NpThreadFn)fn_ptr;
    st->arg = arg;
    st->refcount = 2;
    NpThreadBox* box = (NpThreadBox*)np_alloc_finalizable((int64_t)sizeof(NpThreadBox), np_thread_box_finalize);
    box->st = st;
#ifdef _WIN32
    InterlockedIncrement(&g_np_active_threads);
    uintptr_t h = _beginthreadex(NULL, 0, np_thread_entry, st, 0, NULL);
    if (h == 0) {
        InterlockedDecrement(&g_np_active_threads);
        box->st = NULL;
        np_gc_set_finalizer(box, NULL);
        free(st);
        np_throw("ThreadError: failed to spawn OS thread");
    }
    st->handle = (HANDLE)h;
#else
    __sync_add_and_fetch(&g_np_active_threads, 1);
    if (pthread_create(&st->handle, NULL, np_thread_entry, st) != 0) {
        __sync_sub_and_fetch(&g_np_active_threads, 1);
        box->st = NULL;
        np_gc_set_finalizer(box, NULL);
        free(st);
        np_throw("ThreadError: failed to spawn OS thread");
    }
#endif
    return box;
}

int64_t np_thread_join(void* vbox) {
    if (!vbox) np_throw("ThreadError: null thread handle");
    NpThreadBox* box = (NpThreadBox*)vbox;
    NpThreadState* st = box->st;
    if (!st || st->joined_or_detached) {
        np_throw("ThreadError: thread already joined or detached");
    }
    st->joined_or_detached = 1;
    np_gc_park_enter();
#ifdef _WIN32
    WaitForSingleObject(st->handle, INFINITE);
    CloseHandle(st->handle);
    st->handle = NULL;
#else
    pthread_join(st->handle, NULL);
#endif
    np_gc_park_exit();
    int64_t res = st->result;
    int has_err = 0;
    char err_copy[1024];
    if (st->error_msg) {
        has_err = 1;
        snprintf(err_copy, sizeof(err_copy), "%s", st->error_msg);
    }
    box->st = NULL;
    np_gc_set_finalizer(box, NULL);
    np_thread_state_release(st);
    if (has_err) {
        np_throw(err_copy);
    }
    return res;
}

void np_thread_detach(void* vbox) {
    if (!vbox) return;
    NpThreadBox* box = (NpThreadBox*)vbox;
    NpThreadState* st = box->st;
    if (!st || st->joined_or_detached) return;
    st->joined_or_detached = 1;
#ifdef _WIN32
    if (st->handle) {
        CloseHandle(st->handle);
        st->handle = NULL;
    }
#else
    pthread_detach(st->handle);
#endif
    box->st = NULL;
    np_gc_set_finalizer(box, NULL);
    np_thread_state_release(st);
}

int64_t np_thread_is_finished(void* vbox) {
    if (!vbox) return 1;
    NpThreadBox* box = (NpThreadBox*)vbox;
    NpThreadState* st = box->st;
    if (!st) return 1;
#ifdef _WIN32
    return InterlockedCompareExchange(&st->done, 0, 0) != 0 ? 1 : 0;
#else
    return __sync_fetch_and_add(&st->done, 0) != 0 ? 1 : 0;
#endif
}

void np_thread_yield(void) {
#ifdef _WIN32
    SwitchToThread();
#else
    sched_yield();
#endif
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
    np_gc_park_enter();
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec req;
    req.tv_sec = (time_t)(ms / 1000);
    req.tv_nsec = (long)((ms % 1000) * 1000000L);
    while (nanosleep(&req, &req) == -1 && errno == EINTR) {
    }
#endif
    np_gc_park_exit();
}

/* ---- Mutex (GC-finalized + GC-parked) ---- */
typedef struct {
    int destroyed;
#ifdef _WIN32
    CRITICAL_SECTION cs;
#else
    pthread_mutex_t mtx;
#endif
} NpMutex;

static void np_mutex_finalize(void* mem) {
    NpMutex* m = (NpMutex*)mem;
    if (m && !m->destroyed) {
        m->destroyed = 1;
#ifdef _WIN32
        DeleteCriticalSection(&m->cs);
#else
        pthread_mutex_destroy(&m->mtx);
#endif
    }
}

void* np_mutex_new(void) {
    NpMutex* m = (NpMutex*)np_alloc_finalizable((int64_t)sizeof(NpMutex), np_mutex_finalize);
    m->destroyed = 0;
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
    if (m->destroyed) np_throw("ThreadError: mutex is closed");
#ifdef _WIN32
    if (!TryEnterCriticalSection(&m->cs)) {
        np_gc_park_enter();
        EnterCriticalSection(&m->cs);
        np_gc_park_exit();
    }
#else
    if (pthread_mutex_trylock(&m->mtx) != 0) {
        np_gc_park_enter();
        pthread_mutex_lock(&m->mtx);
        np_gc_park_exit();
    }
#endif
}

int64_t np_mutex_try_lock(void* h) {
    if (!h) np_throw("ThreadError: null mutex");
    NpMutex* m = (NpMutex*)h;
    if (m->destroyed) np_throw("ThreadError: mutex is closed");
#ifdef _WIN32
    return TryEnterCriticalSection(&m->cs) ? 1 : 0;
#else
    return pthread_mutex_trylock(&m->mtx) == 0 ? 1 : 0;
#endif
}

void np_mutex_unlock(void* h) {
    if (!h) np_throw("ThreadError: null mutex");
    NpMutex* m = (NpMutex*)h;
    if (m->destroyed) np_throw("ThreadError: mutex is closed");
#ifdef _WIN32
    LeaveCriticalSection(&m->cs);
#else
    pthread_mutex_unlock(&m->mtx);
#endif
}

void np_mutex_free(void* h) {
    if (!h) return;
    np_mutex_finalize(h);
    np_gc_set_finalizer(h, NULL);
}

/* ---- CondVar (GC-finalized + GC-parked) ---- */
typedef struct {
    int destroyed;
#ifdef _WIN32
    CONDITION_VARIABLE cv;
#else
    pthread_cond_t cv;
#endif
} NpCondVar;

static void np_cond_finalize(void* mem) {
    NpCondVar* c = (NpCondVar*)mem;
    if (c && !c->destroyed) {
        c->destroyed = 1;
#ifndef _WIN32
        pthread_cond_destroy(&c->cv);
#endif
    }
}

void* np_cond_new(void) {
    NpCondVar* c = (NpCondVar*)np_alloc_finalizable((int64_t)sizeof(NpCondVar), np_cond_finalize);
    c->destroyed = 0;
#ifdef _WIN32
    InitializeConditionVariable(&c->cv);
#else
    pthread_cond_init(&c->cv, NULL);
#endif
    return c;
}

void np_cond_wait(void* vc, void* vm) {
    if (!vc || !vm) np_throw("ThreadError: null condvar or mutex");
    NpCondVar* c = (NpCondVar*)vc;
    NpMutex* m = (NpMutex*)vm;
    if (c->destroyed || m->destroyed) np_throw("ThreadError: condvar or mutex is closed");
    np_gc_park_enter();
#ifdef _WIN32
    SleepConditionVariableCS(&c->cv, &m->cs, INFINITE);
#else
    pthread_cond_wait(&c->cv, &m->mtx);
#endif
    np_gc_park_exit();
}

int64_t np_cond_wait_timeout_ms(void* vc, void* vm, int64_t ms) {
    if (!vc || !vm) np_throw("ThreadError: null condvar or mutex");
    NpCondVar* c = (NpCondVar*)vc;
    NpMutex* m = (NpMutex*)vm;
    if (c->destroyed || m->destroyed) np_throw("ThreadError: condvar or mutex is closed");
    if (ms <= 0) return 0;
    int ok = 1;
    np_gc_park_enter();
#ifdef _WIN32
    if (!SleepConditionVariableCS(&c->cv, &m->cs, (DWORD)ms)) {
        if (GetLastError() == ERROR_TIMEOUT) ok = 0;
    }
#else
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += (time_t)(ms / 1000);
    ts.tv_nsec += (long)((ms % 1000) * 1000000L);
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
    }
    int rc = pthread_cond_timedwait(&c->cv, &m->mtx, &ts);
    if (rc == ETIMEDOUT) ok = 0;
#endif
    np_gc_park_exit();
    return ok ? 1 : 0;
}

void np_cond_notify_one(void* vc) {
    if (!vc) return;
    NpCondVar* c = (NpCondVar*)vc;
    if (c->destroyed) return;
#ifdef _WIN32
    WakeConditionVariable(&c->cv);
#else
    pthread_cond_signal(&c->cv);
#endif
}

void np_cond_notify_all(void* vc) {
    if (!vc) return;
    NpCondVar* c = (NpCondVar*)vc;
    if (c->destroyed) return;
#ifdef _WIN32
    WakeAllConditionVariable(&c->cv);
#else
    pthread_cond_broadcast(&c->cv);
#endif
}

void np_cond_free(void* vc) {
    if (!vc) return;
    np_cond_finalize(vc);
    np_gc_set_finalizer(vc, NULL);
}

/* ---- RwLock (GC-finalized + GC-parked) ---- */
typedef struct {
    int destroyed;
#ifdef _WIN32
    SRWLOCK lock;
#else
    pthread_rwlock_t lock;
#endif
} NpRwLock;

static void np_rwlock_finalize(void* mem) {
    NpRwLock* rw = (NpRwLock*)mem;
    if (rw && !rw->destroyed) {
        rw->destroyed = 1;
#ifndef _WIN32
        pthread_rwlock_destroy(&rw->lock);
#endif
    }
}

void* np_rwlock_new(void) {
    NpRwLock* rw = (NpRwLock*)np_alloc_finalizable((int64_t)sizeof(NpRwLock), np_rwlock_finalize);
    rw->destroyed = 0;
#ifdef _WIN32
    InitializeSRWLock(&rw->lock);
#else
    pthread_rwlock_init(&rw->lock, NULL);
#endif
    return rw;
}

void np_rwlock_read_lock(void* h) {
    if (!h) np_throw("ThreadError: null rwlock");
    NpRwLock* rw = (NpRwLock*)h;
    if (rw->destroyed) np_throw("ThreadError: rwlock is closed");
#ifdef _WIN32
    if (!TryAcquireSRWLockShared(&rw->lock)) {
        np_gc_park_enter();
        AcquireSRWLockShared(&rw->lock);
        np_gc_park_exit();
    }
#else
    if (pthread_rwlock_tryrdlock(&rw->lock) != 0) {
        np_gc_park_enter();
        pthread_rwlock_rdlock(&rw->lock);
        np_gc_park_exit();
    }
#endif
}

int64_t np_rwlock_try_read_lock(void* h) {
    if (!h) np_throw("ThreadError: null rwlock");
    NpRwLock* rw = (NpRwLock*)h;
    if (rw->destroyed) np_throw("ThreadError: rwlock is closed");
#ifdef _WIN32
    return TryAcquireSRWLockShared(&rw->lock) ? 1 : 0;
#else
    return pthread_rwlock_tryrdlock(&rw->lock) == 0 ? 1 : 0;
#endif
}

void np_rwlock_read_unlock(void* h) {
    if (!h) np_throw("ThreadError: null rwlock");
    NpRwLock* rw = (NpRwLock*)h;
    if (rw->destroyed) np_throw("ThreadError: rwlock is closed");
#ifdef _WIN32
    ReleaseSRWLockShared(&rw->lock);
#else
    pthread_rwlock_unlock(&rw->lock);
#endif
}

void np_rwlock_write_lock(void* h) {
    if (!h) np_throw("ThreadError: null rwlock");
    NpRwLock* rw = (NpRwLock*)h;
    if (rw->destroyed) np_throw("ThreadError: rwlock is closed");
#ifdef _WIN32
    if (!TryAcquireSRWLockExclusive(&rw->lock)) {
        np_gc_park_enter();
        AcquireSRWLockExclusive(&rw->lock);
        np_gc_park_exit();
    }
#else
    if (pthread_rwlock_trywrlock(&rw->lock) != 0) {
        np_gc_park_enter();
        pthread_rwlock_wrlock(&rw->lock);
        np_gc_park_exit();
    }
#endif
}

int64_t np_rwlock_try_write_lock(void* h) {
    if (!h) np_throw("ThreadError: null rwlock");
    NpRwLock* rw = (NpRwLock*)h;
    if (rw->destroyed) np_throw("ThreadError: rwlock is closed");
#ifdef _WIN32
    return TryAcquireSRWLockExclusive(&rw->lock) ? 1 : 0;
#else
    return pthread_rwlock_trywrlock(&rw->lock) == 0 ? 1 : 0;
#endif
}

void np_rwlock_write_unlock(void* h) {
    if (!h) np_throw("ThreadError: null rwlock");
    NpRwLock* rw = (NpRwLock*)h;
    if (rw->destroyed) np_throw("ThreadError: rwlock is closed");
#ifdef _WIN32
    ReleaseSRWLockExclusive(&rw->lock);
#else
    pthread_rwlock_unlock(&rw->lock);
#endif
}

void np_rwlock_free(void* h) {
    if (!h) return;
    np_rwlock_finalize(h);
    np_gc_set_finalizer(h, NULL);
}

/* ---- AtomicInt ---- */
typedef struct {
    volatile int64_t val;
} NpAtomicInt;

void* np_atomic_new(int64_t initial) {
    NpAtomicInt* a = (NpAtomicInt*)np_alloc((int64_t)sizeof(NpAtomicInt));
    a->val = initial;
    return a;
}

int64_t np_atomic_load(void* h) {
    if (!h) np_throw("ThreadError: null atomic");
    NpAtomicInt* a = (NpAtomicInt*)h;
#ifdef _WIN32
    return (int64_t)InterlockedCompareExchange64((volatile LONG64*)&a->val, 0, 0);
#else
    return __atomic_load_n(&a->val, __ATOMIC_SEQ_CST);
#endif
}

void np_atomic_store(void* h, int64_t val) {
    if (!h) np_throw("ThreadError: null atomic");
    NpAtomicInt* a = (NpAtomicInt*)h;
#ifdef _WIN32
    InterlockedExchange64((volatile LONG64*)&a->val, (LONG64)val);
#else
    __atomic_store_n(&a->val, val, __ATOMIC_SEQ_CST);
#endif
}

int64_t np_atomic_fetch_add(void* h, int64_t delta) {
    if (!h) np_throw("ThreadError: null atomic");
    NpAtomicInt* a = (NpAtomicInt*)h;
#ifdef _WIN32
    return (int64_t)InterlockedExchangeAdd64((volatile LONG64*)&a->val, (LONG64)delta);
#else
    return __atomic_fetch_add(&a->val, delta, __ATOMIC_SEQ_CST);
#endif
}

int64_t np_atomic_swap(void* h, int64_t val) {
    if (!h) np_throw("ThreadError: null atomic");
    NpAtomicInt* a = (NpAtomicInt*)h;
#ifdef _WIN32
    return (int64_t)InterlockedExchange64((volatile LONG64*)&a->val, (LONG64)val);
#else
    return __atomic_exchange_n(&a->val, val, __ATOMIC_SEQ_CST);
#endif
}

int64_t np_atomic_cas(void* h, int64_t expected, int64_t desired) {
    if (!h) np_throw("ThreadError: null atomic");
    NpAtomicInt* a = (NpAtomicInt*)h;
#ifdef _WIN32
    return (InterlockedCompareExchange64((volatile LONG64*)&a->val, (LONG64)desired, (LONG64)expected) == (LONG64)expected) ? 1 : 0;
#else
    int64_t exp = expected;
    return __atomic_compare_exchange_n(&a->val, &exp, desired, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST) ? 1 : 0;
#endif
}

/* ---- Channel (GC-finalized + GC-parked thread-safe FIFO) ---- */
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
    int destroyed;
#ifdef _WIN32
    CRITICAL_SECTION cs;
    CONDITION_VARIABLE cv;
#else
    pthread_mutex_t mtx;
    pthread_cond_t cv;
#endif
} NpChannel;

static NP_THREAD_LOCAL int64_t g_np_chan_last_ok = 0;

int64_t np_chan_last_ok(void) {
    return g_np_chan_last_ok;
}

static void np_chan_finalize(void* mem) {
    NpChannel* ch = (NpChannel*)mem;
    if (!ch || ch->destroyed) return;
    ch->destroyed = 1;
    NpChanNode* cur = ch->head;
    while (cur) {
        NpChanNode* nxt = cur->next;
        if (cur->sval) free(cur->sval);
        free(cur);
        cur = nxt;
    }
    ch->head = NULL;
    ch->tail = NULL;
    ch->count = 0;
#ifdef _WIN32
    DeleteCriticalSection(&ch->cs);
#else
    pthread_mutex_destroy(&ch->mtx);
    pthread_cond_destroy(&ch->cv);
#endif
}

void* np_chan_new(void) {
    NpChannel* ch = (NpChannel*)np_alloc_finalizable((int64_t)sizeof(NpChannel), np_chan_finalize);
    ch->head = NULL;
    ch->tail = NULL;
    ch->count = 0;
    ch->closed = 0;
    ch->destroyed = 0;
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
    if (!TryEnterCriticalSection(&ch->cs)) {
        np_gc_park_enter();
        EnterCriticalSection(&ch->cs);
        np_gc_park_exit();
    }
#else
    if (pthread_mutex_trylock(&ch->mtx) != 0) {
        np_gc_park_enter();
        pthread_mutex_lock(&ch->mtx);
        np_gc_park_exit();
    }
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
    np_gc_park_enter();
#ifdef _WIN32
    SleepConditionVariableCS(&ch->cv, &ch->cs, INFINITE);
#else
    pthread_cond_wait(&ch->cv, &ch->mtx);
#endif
    np_gc_park_exit();
}

static int np_chan_wait_timeout_ms(NpChannel* ch, int64_t ms) {
    if (ms <= 0) return 0;
    int ok = 1;
    np_gc_park_enter();
#ifdef _WIN32
    if (!SleepConditionVariableCS(&ch->cv, &ch->cs, (DWORD)ms)) {
        if (GetLastError() == ERROR_TIMEOUT) ok = 0;
    }
#else
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += (time_t)(ms / 1000);
    ts.tv_nsec += (long)((ms % 1000) * 1000000L);
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
    }
    if (pthread_cond_timedwait(&ch->cv, &ch->mtx, &ts) == ETIMEDOUT) ok = 0;
#endif
    np_gc_park_exit();
    return ok;
}

void np_chan_send_int(void* h, int64_t val) {
    if (!h) np_throw("ChannelError: null channel");
    NpChannel* ch = (NpChannel*)h;
    if (ch->destroyed) np_throw("ChannelError: channel is freed");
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
    if (ch->destroyed) np_throw("ChannelError: channel is freed");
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

int64_t np_chan_try_recv_int(void* h) {
    g_np_chan_last_ok = 0;
    if (!h) return 0;
    NpChannel* ch = (NpChannel*)h;
    if (ch->destroyed) return 0;
    np_chan_lock(ch);
    if (!ch->head) {
        np_chan_unlock(ch);
        return 0;
    }
    NpChanNode* node = ch->head;
    ch->head = node->next;
    if (!ch->head) ch->tail = NULL;
    ch->count--;
    int64_t val = node->ival;
    free(node);
    np_chan_unlock(ch);
    g_np_chan_last_ok = 1;
    return val;
}

int64_t np_chan_recv_int_timeout(void* h, int64_t ms) {
    g_np_chan_last_ok = 0;
    if (!h) return 0;
    NpChannel* ch = (NpChannel*)h;
    if (ch->destroyed) return 0;
    np_chan_lock(ch);
    while (!ch->head && !ch->closed) {
        if (!np_chan_wait_timeout_ms(ch, ms)) break;
    }
    if (!ch->head) {
        np_chan_unlock(ch);
        return 0;
    }
    NpChanNode* node = ch->head;
    ch->head = node->next;
    if (!ch->head) ch->tail = NULL;
    ch->count--;
    int64_t val = node->ival;
    free(node);
    np_chan_unlock(ch);
    g_np_chan_last_ok = 1;
    return val;
}

void np_chan_send_str(void* h, const char* s) {
    if (!h) np_throw("ChannelError: null channel");
    NpChannel* ch = (NpChannel*)h;
    if (ch->destroyed) np_throw("ChannelError: channel is freed");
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
    if (ch->destroyed) np_throw("ChannelError: channel is freed");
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

char* np_chan_try_recv_str(void* h) {
    g_np_chan_last_ok = 0;
    if (!h) return np_strdup_gc("");
    NpChannel* ch = (NpChannel*)h;
    if (ch->destroyed) return np_strdup_gc("");
    np_chan_lock(ch);
    if (!ch->head) {
        np_chan_unlock(ch);
        return np_strdup_gc("");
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
    g_np_chan_last_ok = 1;
    return gc_str;
}

char* np_chan_recv_str_timeout(void* h, int64_t ms) {
    g_np_chan_last_ok = 0;
    if (!h) return np_strdup_gc("");
    NpChannel* ch = (NpChannel*)h;
    if (ch->destroyed) return np_strdup_gc("");
    np_chan_lock(ch);
    while (!ch->head && !ch->closed) {
        if (!np_chan_wait_timeout_ms(ch, ms)) break;
    }
    if (!ch->head) {
        np_chan_unlock(ch);
        return np_strdup_gc("");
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
    g_np_chan_last_ok = 1;
    return gc_str;
}

int64_t np_chan_len(void* h) {
    if (!h) return 0;
    NpChannel* ch = (NpChannel*)h;
    if (ch->destroyed) return 0;
    np_chan_lock(ch);
    int64_t n = ch->count;
    np_chan_unlock(ch);
    return n;
}

void np_chan_close(void* h) {
    if (!h) return;
    NpChannel* ch = (NpChannel*)h;
    if (ch->destroyed) return;
    np_chan_lock(ch);
    ch->closed = 1;
    np_chan_wake_all(ch);
    np_chan_unlock(ch);
}

int64_t np_chan_is_closed(void* h) {
    if (!h) return 1;
    NpChannel* ch = (NpChannel*)h;
    if (ch->destroyed) return 1;
    np_chan_lock(ch);
    int64_t c = ch->closed ? 1 : 0;
    np_chan_unlock(ch);
    return c;
}

void np_chan_free(void* h) {
    if (!h) return;
    np_chan_finalize(h);
    np_gc_set_finalizer(h, NULL);
}
