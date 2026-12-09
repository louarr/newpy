#ifndef NEWPY_RT_INTERNAL_H
#define NEWPY_RT_INTERNAL_H

#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#endif
#define _CRT_SECURE_NO_WARNINGS

#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>
#else
#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <signal.h>
#include <unistd.h>
#endif

typedef struct NpList {
    int64_t* data;
    int64_t len;
    int64_t cap;
} NpList;

typedef struct NpBytes {
    uint8_t* data;
    int64_t len;
    int64_t cap;
} NpBytes;

typedef void (*NpGcFinalizer)(void* payload);
void* np_alloc(int64_t bytes);
void* np_alloc_finalizable(int64_t bytes, NpGcFinalizer finalizer);
void np_gc_set_finalizer(void* payload, NpGcFinalizer finalizer);
int64_t np_gc_finalized_count(void);
char* np_strdup_gc(const char* s);
#ifdef _MSC_VER
#define NP_NORETURN __declspec(noreturn)
#else
#define NP_NORETURN _Noreturn
#endif

NP_NORETURN void np_throw(const char* msg);
NP_NORETURN void np_throwf(const char* fmt, ...);

NpList* np_list_new(int64_t initial_cap);
void np_list_push(NpList* list, int64_t raw_val);

NpBytes* np_bytes_new(int64_t size);
NpBytes* np_bytes_from_hex(const char* hex);
char* np_bytes_to_hex(NpBytes* b);

void* np_ffi_dlopen(const char* name);
void* np_ffi_dlsym(void* lib, const char* sym);
int64_t np_time_now_ms(void);

#endif /* NEWPY_RT_INTERNAL_H */
