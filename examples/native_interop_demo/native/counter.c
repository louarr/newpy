#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define COUNTER_API __declspec(dllexport)
#else
#define COUNTER_API __attribute__((visibility("default")))
#endif

typedef struct Counter {
    int64_t value;
} Counter;

static int64_t g_destroyed_count = 0;

COUNTER_API void* counter_create(int64_t initial) {
    Counter* c = (Counter*)malloc(sizeof(Counter));
    if (!c) return NULL;
    c->value = initial;
    return c;
}

COUNTER_API int64_t counter_add(void* h, int64_t delta) {
    Counter* c = (Counter*)h;
    if (!c) return 0;
    c->value += delta;
    return c->value;
}

COUNTER_API int64_t counter_get(void* h) {
    Counter* c = (Counter*)h;
    return c ? c->value : 0;
}

COUNTER_API void counter_destroy(void* h) {
    if (h) {
        free(h);
        g_destroyed_count++;
    }
}

COUNTER_API void* counter_destroy_fn(void) {
    void (*fn)(void*) = counter_destroy;
    void* out = NULL;
    memcpy(&out, &fn, sizeof(out));
    return out;
}

COUNTER_API int64_t counter_destroyed_count(void) {
    return g_destroyed_count;
}
