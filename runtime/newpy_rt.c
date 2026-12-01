#define _CRT_SECURE_NO_WARNINGS
#include <ctype.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdbool.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
#include <process.h>
#include <sys/stat.h>
#else
#include <dlfcn.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <sys/stat.h>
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

void np_gc_init(void* stack_base) {
    if (!g_gc_stack_base) {
        g_gc_stack_base = stack_base;
    }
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

void* np_alloc(int64_t bytes) {
    if (bytes <= 0) bytes = 1;
    if (!g_gc_in_progress && g_gc_stack_base && (size_t)g_gc_live_bytes >= g_gc_threshold) {
        np_gc_collect();
    }
    size_t payload_sz = (size_t)bytes;
    NpAllocHeader* h = (NpAllocHeader*)calloc(1, sizeof(NpAllocHeader) + payload_sz);
    if (!h) {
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

void np_assert_fail(const char* msg, int64_t line) {
    if (msg && msg[0] != '\0') {
        fprintf(stderr, "AssertionError (line %lld): %s\n", (long long)line, msg);
    } else {
        fprintf(stderr, "AssertionError (line %lld)\n", (long long)line);
    }
    exit(1);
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
        fprintf(stderr, "ZeroDivisionError: integer division by zero\n");
        exit(1);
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
        fprintf(stderr, "ZeroDivisionError: integer modulo by zero\n");
        exit(1);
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
        fprintf(stderr, "IndexError: string index %lld out of range (len=%lld)\n",
                (long long)idx, (long long)len);
        exit(1);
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
        fprintf(stderr, "IndexError: pop from empty list\n");
        exit(1);
    }
    return list->data[--list->len];
}

int64_t np_list_get(NpList* list, int64_t idx) {
    if (!list) {
        fprintf(stderr, "RuntimeError: null list access\n");
        exit(1);
    }
    if (idx < 0) idx += list->len;
    if (idx < 0 || idx >= list->len) {
        fprintf(stderr, "IndexError: list index %lld out of range (len=%lld)\n",
                (long long)idx, (long long)list->len);
        exit(1);
    }
    return list->data[idx];
}

void np_list_set(NpList* list, int64_t idx, int64_t raw_val) {
    if (!list) {
        fprintf(stderr, "RuntimeError: null list assignment\n");
        exit(1);
    }
    if (idx < 0) idx += list->len;
    if (idx < 0 || idx >= list->len) {
        fprintf(stderr, "IndexError: list assignment index %lld out of range (len=%lld)\n",
                (long long)idx, (long long)list->len);
        exit(1);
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
        fprintf(stderr, "KeyError: %lld\n", (long long)key);
    } else if (key_kind == 1) {
        double dv = 0.0;
        memcpy(&dv, &key, sizeof(dv));
        fprintf(stderr, "KeyError: %.15g\n", dv);
    } else {
        const char* s = (const char*)(uintptr_t)key;
        fprintf(stderr, "KeyError: '%s'\n", s ? s : "");
    }
    exit(1);
}

int64_t np_dict_get(NpDict* d, int64_t key) {
    if (!d) {
        fprintf(stderr, "RuntimeError: null dict access\n");
        exit(1);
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
        fprintf(stderr, "RuntimeError: null dict pop\n");
        exit(1);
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
        fprintf(stderr, "ValueError: slice step cannot be zero\n");
        exit(1);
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
        fprintf(stderr, "ValueError: empty separator\n");
        exit(1);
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
        fprintf(stderr, "IOError: cannot read file '%s'\n", path);
        exit(1);
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        fprintf(stderr, "IOError: cannot seek file '%s'\n", path);
        exit(1);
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
        fprintf(stderr, "IOError: cannot write file '%s'\n", path);
        exit(1);
    }
    size_t len = strlen(content);
    if (len > 0) {
        size_t written = fwrite(content, 1, len, f);
        if (written != len) {
            fclose(f);
            fprintf(stderr, "IOError: failed writing file '%s'\n", path);
            exit(1);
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
        fprintf(stderr, "NewPy Runtime Error: empty library name in dynamic load\n");
        exit(1);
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
        fprintf(stderr, "NewPy Runtime Error: failed to load DLL '%s' (Windows error %lu)\n",
                lib_name, (unsigned long)err);
        exit(1);
    }
#else
    handle = dlopen(lib_name, RTLD_LAZY | RTLD_LOCAL);
    if (!handle) {
        const char* err = dlerror();
        fprintf(stderr, "NewPy Runtime Error: failed to load shared library '%s': %s\n",
                lib_name, err ? err : "unknown error");
        exit(1);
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
        fprintf(stderr, "NewPy Runtime Error: symbol '%s' not found in '%s' (Windows error %lu)\n",
                sym_name, lib_name, (unsigned long)err);
        exit(1);
    }
#else
    sym = dlsym(handle, sym_name);
    if (!sym && fallback_sym && fallback_sym[0]) {
        sym = dlsym(handle, fallback_sym);
    }
    if (!sym) {
        const char* err = dlerror();
        fprintf(stderr, "NewPy Runtime Error: symbol '%s' not found in '%s': %s\n",
                sym_name, lib_name, err ? err : "unknown error");
        exit(1);
    }
#endif
    return sym;
}

/* =========================================================================
 * Standard Library Support (math, sys, os, fs, io, time, random)
 * ========================================================================= */

static char* np_strdup_gc(const char* s) {
    if (!s) s = "";
    size_t len = strlen(s);
    char* out = (char*)np_alloc((int64_t)(len + 1));
    memcpy(out, s, len);
    out[len] = '\0';
    return out;
}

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
        fprintf(stderr, "IOError: cannot append file '%s'\n", path);
        exit(1);
    }
    size_t len = strlen(content);
    if (len > 0) {
        size_t written = fwrite(content, 1, len, f);
        if (written != len) {
            fclose(f);
            fprintf(stderr, "IOError: failed appending file '%s'\n", path);
            exit(1);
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
