#include "newpy_rt_internal.h"
#ifndef _WIN32
#include <poll.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <time.h>
#endif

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

#ifdef _WIN32
static volatile LONG g_np_net_init_state = 0;

static void np_net_ensure_init(void) {
    if (g_np_net_init_state == 2) return;
    if (InterlockedCompareExchange(&g_np_net_init_state, 1, 0) == 0) {
        WSADATA wsa;
        int rc = WSAStartup(MAKEWORD(2, 2), &wsa);
        if (rc != 0) {
            InterlockedExchange(&g_np_net_init_state, 0);
            np_throwf("NetError: WSAStartup failed with error %d", rc);
        }
        InterlockedExchange(&g_np_net_init_state, 2);
    } else {
        while (g_np_net_init_state != 2) Sleep(0);
    }
}
#else
static pthread_once_t g_np_net_once = PTHREAD_ONCE_INIT;

static void np_net_init_posix(void) {
    signal(SIGPIPE, SIG_IGN);
}

static void np_net_ensure_init(void) {
    pthread_once(&g_np_net_once, np_net_init_posix);
}
#endif

static int64_t np_net_now_ms(void) {
#ifdef _WIN32
    return (int64_t)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
#endif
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

void* np_net_resolve_family_open(const char* host, int64_t family) {
    np_net_ensure_init();
    if (!host || host[0] == '\0') {
        np_throw("NetError: cannot resolve empty host");
    }

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = (family == 4) ? AF_INET : (family == 6) ? AF_INET6 : AF_UNSPEC;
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
        np_throw("NetError: out of memory allocating DNS list");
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
                np_throw("NetError: out of memory growing DNS list");
            }
            addrs = nb;
        }

        size_t slen = strlen(buf);
        char* copy = (char*)malloc(slen + 1);
        if (!copy) {
            for (int64_t i = 0; i < len; ++i) free(addrs[i]);
            free(addrs);
            freeaddrinfo(res);
            np_throw("NetError: out of memory storing DNS entry");
        }
        memcpy(copy, buf, slen + 1);
        addrs[len++] = copy;
    }

    freeaddrinfo(res);

    NpResolveList* list = (NpResolveList*)malloc(sizeof(NpResolveList));
    if (!list) {
        for (int64_t i = 0; i < len; ++i) free(addrs[i]);
        free(addrs);
        np_throw("NetError: out of memory creating DNS result");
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

    int sel = 0;
#ifdef _WIN32
    WSAPOLLFD pfd;
    memset(&pfd, 0, sizeof(pfd));
    pfd.fd = s;
    pfd.events = POLLOUT;
    int wait_ms = (timeout_ms > (int64_t)INT_MAX) ? INT_MAX : (int)timeout_ms;
    sel = WSAPoll(&pfd, 1, wait_ms);
#else
    int64_t deadline = np_net_now_ms() + timeout_ms;
    while (1) {
        int64_t rem = deadline - np_net_now_ms();
        if (rem < 0) rem = 0;
        struct pollfd pfd;
        pfd.fd = s;
        pfd.events = POLLOUT;
        pfd.revents = 0;
        int wait_ms = (rem > (int64_t)INT_MAX) ? INT_MAX : (int)rem;
        sel = poll(&pfd, 1, wait_ms);
        if (sel < 0 && errno == EINTR) continue;
        break;
    }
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
    int64_t deadline = (timeout_ms > 0) ? (np_net_now_ms() + timeout_ms) : 0;
    for (struct addrinfo* p = res; p != NULL; p = p->ai_next) {
        int64_t step_ms = timeout_ms;
        if (timeout_ms > 0) {
            step_ms = deadline - np_net_now_ms();
            if (step_ms <= 0) {
#ifdef _WIN32
                last_err = WSAETIMEDOUT;
#else
                last_err = ETIMEDOUT;
#endif
                break;
            }
        }
        sock = np_connect_single_addr(p, step_ms, &last_err);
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
#ifdef _WIN32
        int excl = 1;
        setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&excl, sizeof(excl));
#else
        int reuse = 1;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));
#endif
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
#ifdef _WIN32
        if (err == WSAEWOULDBLOCK) {
            np_throw("NetError: operation would block");
        }
#endif
        np_throwf("NetError: accept failed (err=%d)", err);
    }
    return np_sock_to_fd(client);
}

int64_t np_net_tcp_try_accept(int64_t listen_fd) {
    np_sock_t ls = np_require_sock(listen_fd, "try_accept");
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
        if (np_err_is_wouldblock(err)) {
            return -1;
        }
        np_throwf("NetError: try_accept failed (err=%d)", err);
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
#ifdef _WIN32
        if (err == WSAEWOULDBLOCK) {
            np_throw("NetError: operation would block");
        }
#endif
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
#ifdef _WIN32
        if (err == WSAEWOULDBLOCK) {
            np_throw("NetError: operation would block");
        }
#endif
        np_throwf("NetError: recv failed (err=%d)", err);
    }
}

int64_t np_net_tcp_try_recv(int64_t fd, void* dst, int64_t max_bytes) {
    np_sock_t s = np_require_sock(fd, "try_recv");
    if (max_bytes <= 0 || !dst) return 0;
    int chunk = (max_bytes > (int64_t)INT_MAX) ? INT_MAX : (int)max_bytes;
    while (1) {
        int got = (int)recv(s, (char*)dst, chunk, 0);
        if (got >= 0) return (int64_t)got;
        int err = np_net_last_err();
#ifndef _WIN32
        if (err == EINTR) continue;
#endif
        if (np_err_is_wouldblock(err) || np_err_is_timeout(err)) {
            return -1;
        }
        np_throwf("NetError: try_recv failed (err=%d)", err);
    }
}

int64_t np_net_tcp_try_send(int64_t fd, const void* src, int64_t nbytes) {
    np_sock_t s = np_require_sock(fd, "try_send");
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
        if (np_err_is_wouldblock(err) || np_err_is_timeout(err)) {
            return -1;
        }
        np_throwf("NetError: try_send failed (err=%d)", err);
    }
}

void np_net_set_read_timeout(int64_t fd, int64_t timeout_ms) {
    np_sock_t s = np_require_sock(fd, "set_read_timeout");
    if (timeout_ms < 0) timeout_ms = 0;
#ifdef _WIN32
    DWORD tv = (timeout_ms > (int64_t)UINT32_MAX) ? UINT32_MAX : (DWORD)timeout_ms;
    if (setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof(tv)) != 0) {
        np_throwf("NetError: setsockopt(SO_RCVTIMEO) failed (err=%d)", np_net_last_err());
    }
#else
    struct timeval tv;
    tv.tv_sec = (long)(timeout_ms / 1000);
    tv.tv_usec = (long)((timeout_ms % 1000) * 1000);
    if (setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof(tv)) != 0) {
        np_throwf("NetError: setsockopt(SO_RCVTIMEO) failed (err=%d)", np_net_last_err());
    }
#endif
}

void np_net_set_write_timeout(int64_t fd, int64_t timeout_ms) {
    np_sock_t s = np_require_sock(fd, "set_write_timeout");
    if (timeout_ms < 0) timeout_ms = 0;
#ifdef _WIN32
    DWORD tv = (timeout_ms > (int64_t)UINT32_MAX) ? UINT32_MAX : (DWORD)timeout_ms;
    if (setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tv, sizeof(tv)) != 0) {
        np_throwf("NetError: setsockopt(SO_SNDTIMEO) failed (err=%d)", np_net_last_err());
    }
#else
    struct timeval tv;
    tv.tv_sec = (long)(timeout_ms / 1000);
    tv.tv_usec = (long)((timeout_ms % 1000) * 1000);
    if (setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tv, sizeof(tv)) != 0) {
        np_throwf("NetError: setsockopt(SO_SNDTIMEO) failed (err=%d)", np_net_last_err());
    }
#endif
}

void np_net_set_timeout(int64_t fd, int64_t timeout_ms) {
    np_net_set_read_timeout(fd, timeout_ms);
    np_net_set_write_timeout(fd, timeout_ms);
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

typedef struct NpNetGuard {
    int64_t fd;
} NpNetGuard;

void np_net_close(int64_t fd);

static void np_net_guard_finalize(void* h) {
    NpNetGuard* g = (NpNetGuard*)h;
    if (!g || g->fd < 0) return;
    int64_t fd = g->fd;
    g->fd = -1;
    np_net_close(fd);
}

void* np_net_guard_new(int64_t fd) {
    NpNetGuard* g = (NpNetGuard*)np_alloc_finalizable((int64_t)sizeof(NpNetGuard), np_net_guard_finalize);
    g->fd = fd;
    return g;
}

void np_net_guard_close(void* h) {
    NpNetGuard* g = (NpNetGuard*)h;
    if (!g) return;
    np_gc_set_finalizer(g, NULL);
    np_net_guard_finalize(g);
}

int64_t np_net_guard_detach(void* h) {
    NpNetGuard* g = (NpNetGuard*)h;
    if (!g) return -1;
    int64_t fd = g->fd;
    g->fd = -1;
    np_gc_set_finalizer(g, NULL);
    return fd;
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
#ifndef _WIN32
        int reuse = 1;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));
#endif
        if (p->ai_family == AF_INET6 && !bind_host) {
            int v6only = 0;
            setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (const char*)&v6only, sizeof(v6only));
        }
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

int64_t np_net_udp_open_v6(void) {
    np_net_ensure_init();
    np_sock_t s = socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
    if (s == NP_INVALID_SOCK) {
        np_throwf("NetError: failed opening UDPv6 socket (err=%d)", np_net_last_err());
    }
    int v6only = 0;
    setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (const char*)&v6only, sizeof(v6only));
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
        np_throw("NetError: out of memory storing UDP recv info");
    }
    info->nbytes = (int64_t)got;
    np_sockaddr_to_host_port(&ss, info->host, sizeof(info->host), &info->port);
    return info;
}

void np_net_udp_connect(int64_t fd, const char* host, int64_t port) {
    np_sock_t s = np_require_sock(fd, "udp_connect");
    if (!host || host[0] == '\0') {
        np_throw("NetError: cannot connect UDP socket to empty host");
    }
    if (port <= 0 || port > 65535) {
        np_throwf("NetError: invalid UDP port %lld", (long long)port);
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
        np_throwf("NetError: failed resolving UDP peer '%s:%lld'", host, (long long)port);
    }

    int connected = 0;
    int last_err = 0;
    for (struct addrinfo* p = res; p != NULL; p = p->ai_next) {
        if (connect(s, p->ai_addr, (np_socklen_t)p->ai_addrlen) == 0) {
            connected = 1;
            break;
        }
        last_err = np_net_last_err();
    }
    freeaddrinfo(res);
    if (!connected) {
        np_throwf("NetError: UDP connect to '%s:%lld' failed (err=%d)", host, (long long)port, last_err);
    }
}

void* np_net_udp_try_recv_from(int64_t fd, void* dst, int64_t max_bytes) {
    np_sock_t s = np_require_sock(fd, "udp_try_recv_from");
    if (max_bytes < 0) max_bytes = 0;
    int chunk = (max_bytes > (int64_t)INT_MAX) ? INT_MAX : (int)max_bytes;

    struct sockaddr_storage ss;
    np_socklen_t sslen = (np_socklen_t)sizeof(ss);
    int got;
    while (1) {
        sslen = (np_socklen_t)sizeof(ss);
        got = recvfrom(s, (char*)dst, chunk, 0, (struct sockaddr*)&ss, &sslen);
        if (got >= 0) break;
        int err = np_net_last_err();
#ifndef _WIN32
        if (err == EINTR) continue;
#endif
        if (np_err_is_wouldblock(err)) {
            return NULL;
        }
        np_throwf("NetError: UDP try_recv_from failed (err=%d)", err);
    }

    NpUdpRecvInfo* info = (NpUdpRecvInfo*)malloc(sizeof(NpUdpRecvInfo));
    if (!info) {
        np_throw("NetError: out of memory storing UDP recv info");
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
    int r = 0;
#ifdef _WIN32
    WSAPOLLFD pfd;
    memset(&pfd, 0, sizeof(pfd));
    pfd.fd = s;
    pfd.events = writable ? POLLOUT : POLLIN;
    int wait_ms = (timeout_ms < 0) ? -1 : ((timeout_ms > (int64_t)INT_MAX) ? INT_MAX : (int)timeout_ms);
    r = WSAPoll(&pfd, 1, wait_ms);
#else
    int64_t deadline = (timeout_ms >= 0) ? (np_net_now_ms() + timeout_ms) : 0;
    while (1) {
        int wait_ms = -1;
        if (timeout_ms >= 0) {
            int64_t rem = deadline - np_net_now_ms();
            if (rem < 0) rem = 0;
            wait_ms = (rem > (int64_t)INT_MAX) ? INT_MAX : (int)rem;
        }
        struct pollfd pfd;
        pfd.fd = s;
        pfd.events = writable ? POLLOUT : POLLIN;
        pfd.revents = 0;
        r = poll(&pfd, 1, wait_ms);
        if (r < 0 && errno == EINTR) continue;
        break;
    }
#endif
    if (r < 0) {
        np_throwf("NetError: poll failed (err=%d)", np_net_last_err());
    }
    if (r == 0) return 0;
#ifdef _WIN32
    return (pfd.revents & (writable ? (POLLOUT | POLLERR | POLLHUP) : (POLLIN | POLLERR | POLLHUP))) ? 1 : 0;
#else
    return 1;
#endif
}

typedef struct NpNetPollSet {
    int64_t* fds;
    int64_t* ready;
    int64_t count;
    int64_t cap;
    int64_t ready_count;
} NpNetPollSet;

void* np_net_poll_open(int64_t cap) {
    np_net_ensure_init();
    if (cap <= 0) cap = 8;
    NpNetPollSet* ps = (NpNetPollSet*)calloc(1, sizeof(NpNetPollSet));
    if (!ps) np_throw("NetError: out of memory creating poll set");
    ps->fds = (int64_t*)malloc((size_t)cap * sizeof(int64_t));
    ps->ready = (int64_t*)malloc((size_t)cap * sizeof(int64_t));
    if (!ps->fds || !ps->ready) {
        free(ps->fds);
        free(ps->ready);
        free(ps);
        np_throw("NetError: out of memory allocating poll set");
    }
    ps->cap = cap;
    return ps;
}

void np_net_poll_add(void* h, int64_t fd) {
    NpNetPollSet* ps = (NpNetPollSet*)h;
    if (!ps || fd < 0) return;
    if (ps->count >= ps->cap) {
        int64_t ncap = ps->cap * 2;
        int64_t* nf = (int64_t*)realloc(ps->fds, (size_t)ncap * sizeof(int64_t));
        int64_t* nr = (int64_t*)realloc(ps->ready, (size_t)ncap * sizeof(int64_t));
        if (!nf || !nr) {
            if (nf) ps->fds = nf;
            if (nr) ps->ready = nr;
            np_throw("NetError: out of memory growing poll set");
        }
        ps->fds = nf;
        ps->ready = nr;
        ps->cap = ncap;
    }
    ps->fds[ps->count++] = fd;
}

void np_net_poll_run(void* h, int64_t writable, int64_t timeout_ms) {
    NpNetPollSet* ps = (NpNetPollSet*)h;
    if (!ps) return;
    ps->ready_count = 0;
    if (ps->count == 0) return;
    short ev = writable ? POLLOUT : POLLIN;
#ifdef _WIN32
    WSAPOLLFD* pfds = (WSAPOLLFD*)calloc((size_t)ps->count, sizeof(WSAPOLLFD));
    if (!pfds) np_throw("NetError: out of memory allocating WSAPOLLFD");
    for (int64_t i = 0; i < ps->count; ++i) {
        pfds[i].fd = np_fd_to_sock(ps->fds[i]);
        pfds[i].events = ev;
    }
    int wait_ms = (timeout_ms < 0) ? -1 : ((timeout_ms > (int64_t)INT_MAX) ? INT_MAX : (int)timeout_ms);
    int r = WSAPoll(pfds, (ULONG)ps->count, wait_ms);
    if (r < 0) {
        int err = np_net_last_err();
        free(pfds);
        np_throwf("NetError: WSAPoll failed (err=%d)", err);
    }
    if (r > 0) {
        for (int64_t i = 0; i < ps->count; ++i) {
            if (pfds[i].revents & (ev | POLLERR | POLLHUP)) {
                ps->ready[ps->ready_count++] = ps->fds[i];
            }
        }
    }
    free(pfds);
#else
    struct pollfd* pfds = (struct pollfd*)calloc((size_t)ps->count, sizeof(struct pollfd));
    if (!pfds) np_throw("NetError: out of memory allocating pollfd");
    for (int64_t i = 0; i < ps->count; ++i) {
        pfds[i].fd = np_fd_to_sock(ps->fds[i]);
        pfds[i].events = ev;
    }
    int64_t deadline = (timeout_ms >= 0) ? (np_net_now_ms() + timeout_ms) : 0;
    int r = 0;
    while (1) {
        int wait_ms = -1;
        if (timeout_ms >= 0) {
            int64_t rem = deadline - np_net_now_ms();
            if (rem < 0) rem = 0;
            wait_ms = (rem > (int64_t)INT_MAX) ? INT_MAX : (int)rem;
        }
        r = poll(pfds, (nfds_t)ps->count, wait_ms);
        if (r < 0 && errno == EINTR) continue;
        break;
    }
    if (r < 0) {
        int err = np_net_last_err();
        free(pfds);
        np_throwf("NetError: poll failed (err=%d)", err);
    }
    if (r > 0) {
        for (int64_t i = 0; i < ps->count; ++i) {
            if (pfds[i].revents & (ev | POLLERR | POLLHUP)) {
                ps->ready[ps->ready_count++] = ps->fds[i];
            }
        }
    }
    free(pfds);
#endif
}

int64_t np_net_poll_len(void* h) {
    NpNetPollSet* ps = (NpNetPollSet*)h;
    return ps ? ps->ready_count : 0;
}

int64_t np_net_poll_get(void* h, int64_t idx) {
    NpNetPollSet* ps = (NpNetPollSet*)h;
    if (!ps || idx < 0 || idx >= ps->ready_count) return -1;
    return ps->ready[idx];
}

void np_net_poll_close(void* h) {
    NpNetPollSet* ps = (NpNetPollSet*)h;
    if (!ps) return;
    free(ps->fds);
    free(ps->ready);
    free(ps);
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
#ifdef _WIN32
        if (err == WSAEWOULDBLOCK) {
            np_throw("NetError: operation would block");
        }
#endif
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

void* np_net_resolve_open(const char* host) {
    return np_net_resolve_family_open(host, 0);
}

void np_net_set_recv_buf(int64_t fd, int64_t bytes) {
    np_sock_t s = np_require_sock(fd, "set_recv_buffer_size");
    int v = (bytes < 0) ? 0 : (bytes > (int64_t)INT_MAX) ? INT_MAX : (int)bytes;
    if (setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char*)&v, sizeof(v)) != 0) {
        np_throwf("NetError: set_recv_buffer_size failed (err=%d)", np_net_last_err());
    }
}

void np_net_set_send_buf(int64_t fd, int64_t bytes) {
    np_sock_t s = np_require_sock(fd, "set_send_buffer_size");
    int v = (bytes < 0) ? 0 : (bytes > (int64_t)INT_MAX) ? INT_MAX : (int)bytes;
    if (setsockopt(s, SOL_SOCKET, SO_SNDBUF, (const char*)&v, sizeof(v)) != 0) {
        np_throwf("NetError: set_send_buffer_size failed (err=%d)", np_net_last_err());
    }
}

void np_net_set_ttl(int64_t fd, int64_t ttl) {
    np_sock_t s = np_require_sock(fd, "set_ttl");
    int v = (ttl < 0) ? 0 : (ttl > 255) ? 255 : (int)ttl;
    struct sockaddr_storage ss;
    np_socklen_t sslen = (np_socklen_t)sizeof(ss);
    if (getsockname(s, (struct sockaddr*)&ss, &sslen) == 0 && ss.ss_family == AF_INET6) {
        if (setsockopt(s, IPPROTO_IPV6, IPV6_UNICAST_HOPS, (const char*)&v, sizeof(v)) != 0) {
            np_throwf("NetError: set_ttl (IPv6) failed (err=%d)", np_net_last_err());
        }
        return;
    }
    if (setsockopt(s, IPPROTO_IP, IP_TTL, (const char*)&v, sizeof(v)) != 0) {
        np_throwf("NetError: set_ttl failed (err=%d)", np_net_last_err());
    }
}

void np_net_set_linger(int64_t fd, int8_t enabled, int64_t seconds) {
    np_sock_t s = np_require_sock(fd, "set_linger");
    struct linger lg;
#ifdef _WIN32
    lg.l_onoff = (u_short)(enabled ? 1 : 0);
    lg.l_linger = (u_short)((seconds < 0) ? 0 : (seconds > 65535) ? 65535 : seconds);
#else
    lg.l_onoff = enabled ? 1 : 0;
    lg.l_linger = (int)((seconds < 0) ? 0 : (seconds > 65535) ? 65535 : seconds);
#endif
    if (setsockopt(s, SOL_SOCKET, SO_LINGER, (const char*)&lg, sizeof(lg)) != 0) {
        np_throwf("NetError: set_linger failed (err=%d)", np_net_last_err());
    }
}

int64_t np_net_bytes_available(int64_t fd) {
    np_sock_t s = np_require_sock(fd, "bytes_available");
#ifdef _WIN32
    u_long avail = 0;
    if (ioctlsocket(s, FIONREAD, &avail) != 0) {
        np_throwf("NetError: bytes_available failed (err=%d)", np_net_last_err());
    }
    return (int64_t)avail;
#else
    int avail = 0;
    if (ioctl(s, FIONREAD, &avail) != 0) {
        np_throwf("NetError: bytes_available failed (err=%d)", np_net_last_err());
    }
    return (int64_t)avail;
#endif
}

const char* np_net_reverse_dns(const char* ip) {
    np_net_ensure_init();
    if (!ip || !*ip) {
        np_throw("NetError: reverse_dns requires a non-empty IP address");
    }
    struct sockaddr_storage ss;
    np_socklen_t sslen = 0;
    memset(&ss, 0, sizeof(ss));
    struct sockaddr_in* in4 = (struct sockaddr_in*)&ss;
    struct sockaddr_in6* in6 = (struct sockaddr_in6*)&ss;
    if (inet_pton(AF_INET, ip, &in4->sin_addr) == 1) {
        in4->sin_family = AF_INET;
        sslen = (np_socklen_t)sizeof(struct sockaddr_in);
    } else if (inet_pton(AF_INET6, ip, &in6->sin6_addr) == 1) {
        in6->sin6_family = AF_INET6;
        sslen = (np_socklen_t)sizeof(struct sockaddr_in6);
    } else {
        np_throwf("NetError: invalid IP address '%s'", ip);
    }

    char host[NI_MAXHOST];
    int rc = getnameinfo((const struct sockaddr*)&ss, sslen, host, (socklen_t)sizeof(host), NULL, 0, NI_NAMEREQD);
    if (rc != 0) {
        np_throwf("NetError: reverse_dns failed for '%s' (err=%d)", ip, rc);
    }
    return np_strdup_gc(host);
}

int8_t np_net_is_loopback(const char* s) {
    if (!s || !*s) return 0;
    struct in_addr a4;
    if (inet_pton(AF_INET, s, &a4) == 1) {
        uint32_t ip = ntohl(a4.s_addr);
        return ((ip >> 24) == 127) ? 1 : 0;
    }
    struct in6_addr a6;
    if (inet_pton(AF_INET6, s, &a6) == 1) {
        for (int i = 0; i < 15; i++) {
            if (a6.s6_addr[i] != 0) return 0;
        }
        return (a6.s6_addr[15] == 1) ? 1 : 0;
    }
    return 0;
}

int8_t np_net_is_private(const char* s) {
    if (!s || !*s) return 0;
    struct in_addr a4;
    if (inet_pton(AF_INET, s, &a4) == 1) {
        uint32_t ip = ntohl(a4.s_addr);
        uint32_t b0 = (ip >> 24) & 0xFF;
        uint32_t b1 = (ip >> 16) & 0xFF;
        if (b0 == 10) return 1;
        if (b0 == 172 && b1 >= 16 && b1 <= 31) return 1;
        if (b0 == 192 && b1 == 168) return 1;
        if (b0 == 169 && b1 == 254) return 1; /* link-local */
        return 0;
    }
    struct in6_addr a6;
    if (inet_pton(AF_INET6, s, &a6) == 1) {
        /* fc00::/7 ULA or fe80::/10 link-local */
        if ((a6.s6_addr[0] & 0xFE) == 0xFC) return 1;
        if (a6.s6_addr[0] == 0xFE && (a6.s6_addr[1] & 0xC0) == 0x80) return 1;
        return 0;
    }
    return 0;
}

/* --- Stateful Poller (GC-finalized) --- */

typedef struct NpNetPoller {
    int64_t* fds;
    int32_t* events;
    int64_t count;
    int64_t cap;
    int64_t* out_fds;
    int32_t* out_revents;
    int64_t out_count;
    int closed;
} NpNetPoller;

static void np_net_poller_finalizer(void* payload) {
    NpNetPoller* p = (NpNetPoller*)payload;
    if (!p) return;
    if (p->fds) { free(p->fds); p->fds = NULL; }
    if (p->events) { free(p->events); p->events = NULL; }
    if (p->out_fds) { free(p->out_fds); p->out_fds = NULL; }
    if (p->out_revents) { free(p->out_revents); p->out_revents = NULL; }
    p->count = 0;
    p->cap = 0;
    p->out_count = 0;
    p->closed = 1;
}

void* np_net_poller_new(void) {
    np_net_ensure_init();
    NpNetPoller* p = (NpNetPoller*)np_alloc_finalizable(sizeof(NpNetPoller), np_net_poller_finalizer);
    memset(p, 0, sizeof(NpNetPoller));
    return p;
}

void np_net_poller_add(void* h, int64_t fd, int64_t mask) {
    NpNetPoller* p = (NpNetPoller*)h;
    if (!p || p->closed) np_throw("NetError: poller is closed");
    if (fd < 0) np_throw("NetError: invalid fd");
    int32_t m = (int32_t)(mask & 3);
    for (int64_t i = 0; i < p->count; ++i) {
        if (p->fds[i] == fd) {
            p->events[i] = m;
            return;
        }
    }
    if (p->count >= p->cap) {
        int64_t ncap = (p->cap <= 0) ? 8 : (p->cap * 2);
        int64_t* nf = (int64_t*)realloc(p->fds, (size_t)ncap * sizeof(int64_t));
        int32_t* ne = (int32_t*)realloc(p->events, (size_t)ncap * sizeof(int32_t));
        int64_t* nof = (int64_t*)realloc(p->out_fds, (size_t)ncap * sizeof(int64_t));
        int32_t* nor = (int32_t*)realloc(p->out_revents, (size_t)ncap * sizeof(int32_t));
        if (nf) p->fds = nf;
        if (ne) p->events = ne;
        if (nof) p->out_fds = nof;
        if (nor) p->out_revents = nor;
        if (!nf || !ne || !nof || !nor) {
            np_throw("NetError: out of memory growing poller");
        }
        p->cap = ncap;
    }
    p->fds[p->count] = fd;
    p->events[p->count] = m;
    p->count++;
}

void np_net_poller_modify(void* h, int64_t fd, int64_t mask) {
    NpNetPoller* p = (NpNetPoller*)h;
    if (!p || p->closed) np_throw("NetError: poller is closed");
    int32_t m = (int32_t)(mask & 3);
    for (int64_t i = 0; i < p->count; ++i) {
        if (p->fds[i] == fd) {
            p->events[i] = m;
            return;
        }
    }
    np_throw("NetError: poller fd not registered");
}

int8_t np_net_poller_remove(void* h, int64_t fd) {
    NpNetPoller* p = (NpNetPoller*)h;
    if (!p || p->closed) np_throw("NetError: poller is closed");
    for (int64_t i = 0; i < p->count; ++i) {
        if (p->fds[i] == fd) {
            for (int64_t j = i + 1; j < p->count; ++j) {
                p->fds[j - 1] = p->fds[j];
                p->events[j - 1] = p->events[j];
            }
            p->count--;
            return 1;
        }
    }
    return 0;
}

int64_t np_net_poller_count(void* h) {
    NpNetPoller* p = (NpNetPoller*)h;
    return (p && !p->closed) ? p->count : 0;
}

int64_t np_net_poller_wait(void* h, int64_t timeout_ms) {
    NpNetPoller* p = (NpNetPoller*)h;
    if (!p || p->closed) np_throw("NetError: poller is closed");
    p->out_count = 0;
    if (p->count == 0) return 0;

#ifdef _WIN32
    WSAPOLLFD* pfds = (WSAPOLLFD*)calloc((size_t)p->count, sizeof(WSAPOLLFD));
    if (!pfds) np_throw("NetError: out of memory allocating WSAPOLLFD");
    for (int64_t i = 0; i < p->count; ++i) {
        pfds[i].fd = np_fd_to_sock(p->fds[i]);
        short ev = 0;
        if (p->events[i] & 1) ev |= POLLIN;
        if (p->events[i] & 2) ev |= POLLOUT;
        pfds[i].events = ev;
    }
    int wait_ms = (timeout_ms < 0) ? -1 : ((timeout_ms > (int64_t)INT_MAX) ? INT_MAX : (int)timeout_ms);
    int r = WSAPoll(pfds, (ULONG)p->count, wait_ms);
    if (r < 0) {
        int err = np_net_last_err();
        free(pfds);
        np_throwf("NetError: WSAPoll failed (err=%d)", err);
    }
    if (r > 0) {
        for (int64_t i = 0; i < p->count; ++i) {
            SHORT rev = pfds[i].revents;
            if (rev != 0) {
                int32_t rm = 0;
                if (rev & POLLIN) rm |= 1;
                if (rev & POLLOUT) rm |= 2;
                if (rev & POLLHUP) rm |= 4;
                if (rev & (POLLERR | POLLNVAL)) rm |= 8;
                p->out_fds[p->out_count] = p->fds[i];
                p->out_revents[p->out_count] = rm;
                p->out_count++;
            }
        }
    }
    free(pfds);
#else
    struct pollfd* pfds = (struct pollfd*)calloc((size_t)p->count, sizeof(struct pollfd));
    if (!pfds) np_throw("NetError: out of memory allocating pollfd");
    for (int64_t i = 0; i < p->count; ++i) {
        pfds[i].fd = np_fd_to_sock(p->fds[i]);
        short ev = 0;
        if (p->events[i] & 1) ev |= POLLIN;
        if (p->events[i] & 2) ev |= POLLOUT;
        pfds[i].events = ev;
    }
    int64_t deadline = (timeout_ms >= 0) ? (np_net_now_ms() + timeout_ms) : 0;
    int r = 0;
    while (1) {
        int wait_ms = -1;
        if (timeout_ms >= 0) {
            int64_t rem = deadline - np_net_now_ms();
            if (rem < 0) rem = 0;
            wait_ms = (rem > (int64_t)INT_MAX) ? INT_MAX : (int)rem;
        }
        r = poll(pfds, (nfds_t)p->count, wait_ms);
        if (r < 0 && errno == EINTR) continue;
        break;
    }
    if (r < 0) {
        int err = np_net_last_err();
        free(pfds);
        np_throwf("NetError: poll failed (err=%d)", err);
    }
    if (r > 0) {
        for (int64_t i = 0; i < p->count; ++i) {
            short rev = pfds[i].revents;
            if (rev != 0) {
                int32_t rm = 0;
                if (rev & POLLIN) rm |= 1;
                if (rev & POLLOUT) rm |= 2;
                if (rev & POLLHUP) rm |= 4;
                if (rev & (POLLERR | POLLNVAL)) rm |= 8;
                p->out_fds[p->out_count] = p->fds[i];
                p->out_revents[p->out_count] = rm;
                p->out_count++;
            }
        }
    }
    free(pfds);
#endif
    return p->out_count;
}

int64_t np_net_poller_ev_fd(void* h, int64_t idx) {
    NpNetPoller* p = (NpNetPoller*)h;
    if (!p || p->closed || idx < 0 || idx >= p->out_count) return -1;
    return p->out_fds[idx];
}

int64_t np_net_poller_ev_mask(void* h, int64_t idx) {
    NpNetPoller* p = (NpNetPoller*)h;
    if (!p || p->closed || idx < 0 || idx >= p->out_count) return 0;
    return (int64_t)p->out_revents[idx];
}

void np_net_poller_close(void* h) {
    np_net_poller_finalizer(h);
}

/* --- UDP Multicast --- */

static void np_net_udp_multicast_membership(int64_t fd, const char* group, const char* iface, int join) {
    np_sock_t s = np_require_sock(fd, join ? "join_multicast" : "leave_multicast");
    if (!group || !*group) {
        np_throw("NetError: multicast group required");
    }
    struct ip_mreq mreq;
    memset(&mreq, 0, sizeof(mreq));
    if (inet_pton(AF_INET, group, &mreq.imr_multiaddr) == 1) {
        if (!iface || !*iface || strcmp(iface, "0.0.0.0") == 0) {
            mreq.imr_interface.s_addr = htonl(INADDR_ANY);
        } else if (inet_pton(AF_INET, iface, &mreq.imr_interface) != 1) {
            np_throwf("NetError: invalid multicast interface address '%s'", iface);
        }
        if (setsockopt(s, IPPROTO_IP, join ? IP_ADD_MEMBERSHIP : IP_DROP_MEMBERSHIP,
                       (const char*)&mreq, (np_socklen_t)sizeof(mreq)) != 0) {
            np_throwf("NetError: %s failed (err=%d)",
                      join ? "join_multicast" : "leave_multicast", np_net_last_err());
        }
        return;
    }
    struct ipv6_mreq mreq6;
    memset(&mreq6, 0, sizeof(mreq6));
    if (inet_pton(AF_INET6, group, &mreq6.ipv6mr_multiaddr) == 1) {
        mreq6.ipv6mr_interface = 0;
        if (setsockopt(s, IPPROTO_IPV6, join ? IPV6_JOIN_GROUP : IPV6_LEAVE_GROUP,
                       (const char*)&mreq6, (np_socklen_t)sizeof(mreq6)) != 0) {
            np_throwf("NetError: %s (IPv6) failed (err=%d)",
                      join ? "join_multicast" : "leave_multicast", np_net_last_err());
        }
        return;
    }
    np_throwf("NetError: invalid multicast group address '%s'", group);
}

void np_net_udp_join_multicast(int64_t fd, const char* group, const char* iface) {
    np_net_udp_multicast_membership(fd, group, iface, 1);
}

void np_net_udp_leave_multicast(int64_t fd, const char* group, const char* iface) {
    np_net_udp_multicast_membership(fd, group, iface, 0);
}

void np_net_udp_set_multicast_ttl(int64_t fd, int64_t ttl) {
    np_sock_t s = np_require_sock(fd, "set_multicast_ttl");
    int v = (ttl < 0) ? 0 : (ttl > 255) ? 255 : (int)ttl;
    struct sockaddr_storage ss;
    np_socklen_t sslen = (np_socklen_t)sizeof(ss);
    if (getsockname(s, (struct sockaddr*)&ss, &sslen) == 0 && ss.ss_family == AF_INET6) {
#ifdef _WIN32
        DWORD dv = (DWORD)v;
        if (setsockopt(s, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, (const char*)&dv, sizeof(dv)) != 0) {
#else
        if (setsockopt(s, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, &v, sizeof(v)) != 0) {
#endif
            np_throwf("NetError: set_multicast_ttl (IPv6) failed (err=%d)", np_net_last_err());
        }
        return;
    }
#ifdef _WIN32
    DWORD dv = (DWORD)v;
    if (setsockopt(s, IPPROTO_IP, IP_MULTICAST_TTL, (const char*)&dv, sizeof(dv)) != 0) {
#else
    unsigned char uc = (unsigned char)v;
    if (setsockopt(s, IPPROTO_IP, IP_MULTICAST_TTL, &uc, sizeof(uc)) != 0) {
#endif
        np_throwf("NetError: set_multicast_ttl failed (err=%d)", np_net_last_err());
    }
}

void np_net_udp_set_multicast_loop(int64_t fd, int8_t enabled) {
    np_sock_t s = np_require_sock(fd, "set_multicast_loop");
    int on = enabled ? 1 : 0;
    struct sockaddr_storage ss;
    np_socklen_t sslen = (np_socklen_t)sizeof(ss);
    if (getsockname(s, (struct sockaddr*)&ss, &sslen) == 0 && ss.ss_family == AF_INET6) {
#ifdef _WIN32
        DWORD dv = (DWORD)on;
        if (setsockopt(s, IPPROTO_IPV6, IPV6_MULTICAST_LOOP, (const char*)&dv, sizeof(dv)) != 0) {
#else
        unsigned int uv = (unsigned int)on;
        if (setsockopt(s, IPPROTO_IPV6, IPV6_MULTICAST_LOOP, &uv, sizeof(uv)) != 0) {
#endif
            np_throwf("NetError: set_multicast_loop (IPv6) failed (err=%d)", np_net_last_err());
        }
        return;
    }
#ifdef _WIN32
    DWORD dv = (DWORD)on;
    if (setsockopt(s, IPPROTO_IP, IP_MULTICAST_LOOP, (const char*)&dv, sizeof(dv)) != 0) {
#else
    unsigned char uc = (unsigned char)on;
    if (setsockopt(s, IPPROTO_IP, IP_MULTICAST_LOOP, &uc, sizeof(uc)) != 0) {
#endif
        np_throwf("NetError: set_multicast_loop failed (err=%d)", np_net_last_err());
    }
}

/* --- HTTP Client --- */

typedef struct NpHttpResponse {
    int64_t status;
    char* raw_headers;
    uint8_t* body;
    int64_t body_len;
    char* final_url;
} NpHttpResponse;

#ifdef _WIN32
#ifndef WINHTTP_OPTION_DECOMPRESSION
#define WINHTTP_OPTION_DECOMPRESSION 118
#endif
#ifndef WINHTTP_DECOMPRESSION_FLAG_ALL
#define WINHTTP_DECOMPRESSION_FLAG_ALL 0x3
#endif
#ifndef WINHTTP_OPTION_REDIRECT_POLICY
#define WINHTTP_OPTION_REDIRECT_POLICY 88
#endif
#ifndef WINHTTP_OPTION_REDIRECT_POLICY_NEVER
#define WINHTTP_OPTION_REDIRECT_POLICY_NEVER 0
#endif
#ifndef WINHTTP_OPTION_MAX_HTTP_AUTOMATIC_REDIRECTS
#define WINHTTP_OPTION_MAX_HTTP_AUTOMATIC_REDIRECTS 89
#endif

typedef struct NpHttpSession {
    HINTERNET hSession;
    HINTERNET hConnect;
    wchar_t* last_host;
    INTERNET_PORT last_port;
    int closed;
} NpHttpSession;

static wchar_t* np_utf8_to_wide_alloc(const char* s);
static char* np_wide_to_utf8_alloc(const wchar_t* w);

static void np_http_session_finalize(void* sh) {
    NpHttpSession* s = (NpHttpSession*)sh;
    if (!s || s->closed) return;
    s->closed = 1;
    if (s->hConnect) { WinHttpCloseHandle(s->hConnect); s->hConnect = NULL; }
    if (s->hSession) { WinHttpCloseHandle(s->hSession); s->hSession = NULL; }
    free(s->last_host);
    s->last_host = NULL;
}

static HINTERNET np_winhttp_open_session(const char* proxy) {
    HINTERNET hs = NULL;
    if (proxy && proxy[0] != '\0') {
        wchar_t* wp = np_utf8_to_wide_alloc(proxy);
        if (wp) {
            hs = WinHttpOpen(L"NewPy/0.48", WINHTTP_ACCESS_TYPE_NAMED_PROXY, wp, L"<local>", 0);
            free(wp);
        }
    }
    if (!hs) {
#ifdef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
        hs = WinHttpOpen(L"NewPy/0.48", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                         WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
#endif
    }
    if (!hs) {
        hs = WinHttpOpen(L"NewPy/0.48", WINHTTP_ACCESS_TYPE_NO_PROXY,
                         WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (hs) {
        DWORD decomp = WINHTTP_DECOMPRESSION_FLAG_ALL;
        WinHttpSetOption(hs, WINHTTP_OPTION_DECOMPRESSION, &decomp, sizeof(decomp));
    }
    return hs;
}

void* np_http_session_new(const char* proxy) {
    NpHttpSession* s = (NpHttpSession*)np_alloc_finalizable((int64_t)sizeof(NpHttpSession), np_http_session_finalize);
    memset(s, 0, sizeof(NpHttpSession));
    s->hSession = np_winhttp_open_session(proxy);
    return s;
}

void np_http_session_close(void* sh) {
    NpHttpSession* s = (NpHttpSession*)sh;
    if (!s) return;
    np_gc_set_finalizer(s, NULL);
    np_http_session_finalize(s);
}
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

void* np_http_request_ex(
    void* session_h,
    const char* method,
    const char* url,
    const char* headers_crlf,
    const void* body,
    int64_t body_len,
    int64_t timeout_ms,
    int64_t follow_redirects,
    int64_t max_redirects,
    int64_t verify_tls,
    const char* proxy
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
    char* final_url_u8 = NULL;
    uint8_t* resp_body = NULL;
    int64_t resp_len = 0;
    int64_t resp_cap = 0;

    NpHttpSession* sess = (NpHttpSession*)session_h;
    bool borrowed_session = (sess != NULL && !sess->closed && sess->hSession != NULL);
    HINTERNET hSession = borrowed_session ? sess->hSession : NULL;
    HINTERNET hConnect = NULL;
    bool borrowed_connect = false;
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

    /* Strip #fragment before building full_path so it is never sent on the wire */
    wchar_t* frag_p = wcschr(path_buf, L'#');
    if (frag_p) *frag_p = L'\0';
    wchar_t* frag_e = wcschr(extra_buf, L'#');
    if (frag_e) *frag_e = L'\0';

    size_t fp_len = 0;
    if (path_buf[0] == L'\0') {
        full_path[0] = L'/';
        fp_len = 1;
    } else {
        fp_len = wcslen(path_buf);
        memcpy(full_path, path_buf, fp_len * sizeof(wchar_t));
    }
    if (extra_buf[0] != L'\0') {
        size_t ex_len = wcslen(extra_buf);
        memcpy(full_path + fp_len, extra_buf, ex_len * sizeof(wchar_t));
        fp_len += ex_len;
    }
    full_path[fp_len] = L'\0';

    if (!hSession) {
        hSession = np_winhttp_open_session(proxy);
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

    if (borrowed_session) {
        if (sess->hConnect && sess->last_host && _wcsicmp(sess->last_host, host_buf) == 0 && sess->last_port == uc.nPort) {
            hConnect = sess->hConnect;
            borrowed_connect = true;
        } else {
            if (sess->hConnect) { WinHttpCloseHandle(sess->hConnect); sess->hConnect = NULL; }
            free(sess->last_host);
            sess->last_host = NULL;
            hConnect = WinHttpConnect(hSession, host_buf, uc.nPort, 0);
            if (hConnect) {
                sess->hConnect = hConnect;
                sess->last_host = _wcsdup(host_buf);
                sess->last_port = uc.nPort;
                borrowed_connect = true;
            }
        }
    } else {
        hConnect = WinHttpConnect(hSession, host_buf, uc.nPort, 0);
    }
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

    {
        DWORD decomp = WINHTTP_DECOMPRESSION_FLAG_ALL;
        WinHttpSetOption(hRequest, WINHTTP_OPTION_DECOMPRESSION, &decomp, sizeof(decomp));
        DWORD dis_cookies = WINHTTP_DISABLE_COOKIES;
        WinHttpSetOption(hRequest, WINHTTP_OPTION_DISABLE_FEATURE, &dis_cookies, sizeof(dis_cookies));
    }
    if (!follow_redirects) {
        DWORD redir_pol = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redir_pol, sizeof(redir_pol));
    } else if (max_redirects > 0) {
        DWORD max_r = (DWORD)max_redirects;
        WinHttpSetOption(hRequest, WINHTTP_OPTION_MAX_HTTP_AUTOMATIC_REDIRECTS, &max_r, sizeof(max_r));
    }
    if (!verify_tls && uc.nScheme == INTERNET_SCHEME_HTTPS) {
        DWORD sec_flags = SECURITY_FLAG_IGNORE_UNKNOWN_CA |
                          SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE |
                          SECURITY_FLAG_IGNORE_CERT_CN_INVALID |
                          SECURITY_FLAG_IGNORE_CERT_DATE_INVALID;
        WinHttpSetOption(hRequest, WINHTTP_OPTION_SECURITY_FLAGS, &sec_flags, sizeof(sec_flags));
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

    DWORD final_url_bytes = 0;
    WinHttpQueryOption(hRequest, WINHTTP_OPTION_URL, NULL, &final_url_bytes);
    if (final_url_bytes > 0) {
        wchar_t* fu_w = (wchar_t*)malloc(final_url_bytes + sizeof(wchar_t));
        if (fu_w) {
            if (WinHttpQueryOption(hRequest, WINHTTP_OPTION_URL, fu_w, &final_url_bytes)) {
                fu_w[final_url_bytes / sizeof(wchar_t)] = L'\0';
                final_url_u8 = np_wide_to_utf8_alloc(fu_w);
            }
            free(fu_w);
        }
    }
    if (!final_url_u8) {
        final_url_u8 = _strdup(url);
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
    result->final_url = final_url_u8;
    raw_hdrs_u8 = NULL;
    resp_body = NULL;
    final_url_u8 = NULL;

done:
    if (hRequest) WinHttpCloseHandle(hRequest);
    if (hConnect && !borrowed_connect) WinHttpCloseHandle(hConnect);
    if (hSession && !borrowed_session) WinHttpCloseHandle(hSession);
    free(raw_hdrs_w);
    free(raw_hdrs_u8);
    free(final_url_u8);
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
typedef struct NpHttpSession {
    char* proxy;
    int closed;
} NpHttpSession;

static void np_http_session_finalize(void* sh) {
    NpHttpSession* s = (NpHttpSession*)sh;
    if (!s || s->closed) return;
    s->closed = 1;
    free(s->proxy);
    s->proxy = NULL;
}

void* np_http_session_new(const char* proxy) {
    NpHttpSession* s = (NpHttpSession*)np_alloc_finalizable((int64_t)sizeof(NpHttpSession), np_http_session_finalize);
    memset(s, 0, sizeof(NpHttpSession));
    s->proxy = (proxy && proxy[0]) ? strdup(proxy) : NULL;
    return s;
}

void np_http_session_close(void* sh) {
    NpHttpSession* s = (NpHttpSession*)sh;
    if (!s) return;
    np_gc_set_finalizer(s, NULL);
    np_http_session_finalize(s);
}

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

static bool np_strcasecmp_exact(const char* a, const char* b) {
    if (!a || !b) return false;
    while (*a == ' ' || *a == '\t') a++;
    size_t alen = strlen(a);
    while (alen > 0 && (a[alen - 1] == ' ' || a[alen - 1] == '\t' || a[alen - 1] == '\r')) alen--;
    size_t blen = strlen(b);
    if (alen != blen) return false;
    for (size_t i = 0; i < blen; ++i) {
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return false;
    }
    return true;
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

static void* np_http_request_posix_single(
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
    const char* hash = strchr(rest, '#');
    size_t rest_len = hash ? (size_t)(hash - rest) : strlen(rest);

    const char* slash = (const char*)memchr(rest, '/', rest_len);
    const char* qmark = (const char*)memchr(rest, '?', rest_len);
    const char* path_start = slash;
    if (!path_start || (qmark && qmark < path_start)) path_start = qmark;

    size_t hostport_len = path_start ? (size_t)(path_start - rest) : rest_len;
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

    char* alloc_path = NULL;
    const char* path_str = "/";
    if (path_start && (size_t)(path_start - rest) < rest_len) {
        size_t plen = rest_len - (size_t)(path_start - rest);
        if (path_start[0] == '?') {
            alloc_path = (char*)malloc(plen + 2);
            if (!alloc_path) np_throw("HttpError: out of memory preparing path");
            alloc_path[0] = '/';
            memcpy(alloc_path + 1, path_start, plen);
            alloc_path[plen + 1] = '\0';
            path_str = alloc_path;
        } else {
            alloc_path = (char*)malloc(plen + 1);
            if (!alloc_path) np_throw("HttpError: out of memory preparing path");
            memcpy(alloc_path, path_start, plen);
            alloc_path[plen] = '\0';
            path_str = alloc_path;
        }
    }

    size_t hdr_cap = strlen(method) + strlen(path_str) + strlen(host) +
                     (headers_crlf ? strlen(headers_crlf) : 0) + 256;
    char* req_hdr = (char*)np_alloc((int64_t)hdr_cap);

    int pos = snprintf(req_hdr, hdr_cap, "%s %s HTTP/1.1\r\n", method, path_str);
    if (!headers_crlf || !np_strcasestr_header(headers_crlf, "host:")) {
        if (port == 80) pos += snprintf(req_hdr + pos, hdr_cap - (size_t)pos, "Host: %s\r\n", host);
        else pos += snprintf(req_hdr + pos, hdr_cap - (size_t)pos, "Host: %s:%lld\r\n", host, (long long)port);
    }
    if (!headers_crlf || !np_strcasestr_header(headers_crlf, "connection:")) {
        pos += snprintf(req_hdr + pos, hdr_cap - (size_t)pos, "Connection: close\r\n");
    }
    bool need_cl = (body_len > 0) ||
        (strcmp(method, "POST") == 0 || strcmp(method, "PUT") == 0 || strcmp(method, "PATCH") == 0);
    if (need_cl && (!headers_crlf || !np_strcasestr_header(headers_crlf, "content-length:"))) {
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
    alloc_path = NULL;

    char err_msg[512];
    err_msg[0] = '\0';
    int64_t fd = np_net_tcp_connect(host, port, timeout_ms);
    uint8_t* raw = NULL;
    char* raw_hdrs = NULL;
    uint8_t* resp_body = NULL;
    NpHttpResponse* res_obj = NULL;

    if (timeout_ms > 0) np_net_set_timeout(fd, timeout_ms);
    np_sock_t sock = (np_sock_t)fd;

    const uint8_t* send_ptr = (const uint8_t*)req_hdr;
    int64_t send_rem = (int64_t)pos;
    while (send_rem > 0) {
        int sent = (int)send(sock, (const char*)send_ptr, (int)send_rem, 0);
        if (sent < 0 && errno == EINTR) continue;
        if (sent <= 0) {
            snprintf(err_msg, sizeof(err_msg), "HttpError: failed sending request headers");
            goto posix_done;
        }
        send_ptr += sent;
        send_rem -= sent;
    }
    if (body_len > 0 && body) {
        const uint8_t* bptr = (const uint8_t*)body;
        int64_t brem = body_len;
        while (brem > 0) {
            int chunk = (brem > (int64_t)INT_MAX) ? INT_MAX : (int)brem;
            int sent = (int)send(sock, (const char*)bptr, chunk, 0);
            if (sent < 0 && errno == EINTR) continue;
            if (sent <= 0) {
                snprintf(err_msg, sizeof(err_msg), "HttpError: failed sending request body");
                goto posix_done;
            }
            bptr += sent;
            brem -= sent;
        }
    }

    size_t raw_cap = 4096;
    size_t raw_len = 0;
    raw = (uint8_t*)malloc(raw_cap);
    if (!raw) {
        snprintf(err_msg, sizeof(err_msg), "HttpError: out of memory reading HTTP response");
        goto posix_done;
    }
    while (1) {
        if (raw_len + 4096 > raw_cap) {
            raw_cap *= 2;
            uint8_t* nb = (uint8_t*)realloc(raw, raw_cap);
            if (!nb) {
                snprintf(err_msg, sizeof(err_msg), "HttpError: out of memory growing HTTP response");
                goto posix_done;
            }
            raw = nb;
        }
        int got = (int)recv(sock, (char*)(raw + raw_len), 4096, 0);
        if (got < 0 && errno == EINTR) continue;
        if (got < 0) {
            snprintf(err_msg, sizeof(err_msg), "HttpError: recv failed (err=%d)", errno);
            goto posix_done;
        }
        if (got == 0) break;
        raw_len += (size_t)got;
    }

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
        snprintf(err_msg, sizeof(err_msg), "HttpError: malformed HTTP response (missing header terminator)");
        goto posix_done;
    }

    raw_hdrs = (char*)malloc(hdr_end + 1);
    if (!raw_hdrs) {
        snprintf(err_msg, sizeof(err_msg), "HttpError: out of memory storing HTTP headers");
        goto posix_done;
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
            if (line) {
                memcpy(line, p, llen);
                line[llen] = '\0';
                char* colon = strchr(line, ':');
                if (colon) {
                    *colon = '\0';
                    char* val = colon + 1;
                    while (*val == ' ' || *val == '\t') val++;
                    if (np_strcasecmp_exact(line, "transfer-encoding") && np_header_contains_ci(val, "chunked")) {
                        is_chunked = true;
                    } else if (np_strcasecmp_exact(line, "content-length")) {
                        content_len = strtoll(val, NULL, 10);
                    }
                }
                free(line);
            }
        }
    }

    size_t body_start = hdr_end + sep_len;
    size_t avail_body = raw_len - body_start;
    int64_t resp_len = 0;

    if (is_chunked) {
        resp_body = (uint8_t*)malloc(avail_body + 1);
        if (!resp_body) {
            snprintf(err_msg, sizeof(err_msg), "HttpError: out of memory decoding chunked body");
            goto posix_done;
        }
        size_t cur = body_start;
        while (cur < raw_len) {
            size_t line_end = cur;
            bool found_crlf = false;
            while (line_end + 1 < raw_len) {
                if (raw[line_end] == '\r' && raw[line_end + 1] == '\n') {
                    found_crlf = true;
                    break;
                }
                line_end++;
            }
            if (!found_crlf) break;
            char len_buf[32];
            size_t lsz = (line_end - cur < 31) ? (line_end - cur) : 31;
            memcpy(len_buf, raw + cur, lsz);
            len_buf[lsz] = '\0';
            unsigned long chunk_sz = strtoul(len_buf, NULL, 16);
            cur = line_end + 2;
            if (chunk_sz == 0) break;
            if (cur > raw_len) break;
            if (chunk_sz > raw_len - cur) chunk_sz = (unsigned long)(raw_len - cur);
            if ((size_t)resp_len + chunk_sz <= avail_body) {
                memcpy(resp_body + resp_len, raw + cur, chunk_sz);
                resp_len += (int64_t)chunk_sz;
            }
            cur += chunk_sz;
            if (cur + 2 <= raw_len && raw[cur] == '\r' && raw[cur + 1] == '\n') {
                cur += 2;
            } else {
                break;
            }
        }
    } else {
        size_t take = avail_body;
        if (content_len >= 0 && (size_t)content_len < take) take = (size_t)content_len;
        if (take > 0) {
            resp_body = (uint8_t*)malloc(take);
            if (!resp_body) {
                snprintf(err_msg, sizeof(err_msg), "HttpError: out of memory copying response body");
                goto posix_done;
            }
            memcpy(resp_body, raw + body_start, take);
            resp_len = (int64_t)take;
        }
    }

    res_obj = (NpHttpResponse*)malloc(sizeof(NpHttpResponse));
    if (!res_obj) {
        snprintf(err_msg, sizeof(err_msg), "HttpError: out of memory allocating response");
        goto posix_done;
    }
    res_obj->status = status_code;
    res_obj->raw_headers = raw_hdrs;
    res_obj->body = resp_body;
    res_obj->body_len = resp_len;
    res_obj->final_url = strdup(url);
    raw_hdrs = NULL;
    resp_body = NULL;

posix_done:
    if (fd >= 0) np_net_close(fd);
    free(raw);
    free(raw_hdrs);
    free(resp_body);
    if (!res_obj) {
        np_throwf("%s", err_msg[0] ? err_msg : "HttpError: HTTP request failed");
    }
    return res_obj;
}

void* np_http_request_ex(
    void* session_h,
    const char* method,
    const char* url,
    const char* headers_crlf,
    const void* body,
    int64_t body_len,
    int64_t timeout_ms,
    int64_t follow_redirects,
    int64_t max_redirects,
    int64_t verify_tls,
    const char* proxy
) {
    (void)session_h;
    (void)verify_tls;
    (void)proxy;
    if (!url || url[0] == '\0') np_throw("HttpError: empty URL");
    if (!method || method[0] == '\0') method = "GET";

    int64_t limit = follow_redirects ? (max_redirects > 0 ? max_redirects : 10) : 0;
    char* cur_url = strdup(url);
    const char* cur_method = method;
    const void* cur_body = body;
    int64_t cur_body_len = body_len;

    for (int64_t hop = 0; hop <= limit; ++hop) {
        NpHttpResponse* r = (NpHttpResponse*)np_http_request_posix_single(
            cur_method, cur_url, headers_crlf, cur_body, cur_body_len, timeout_ms);
        bool is_redir = (r->status == 301 || r->status == 302 || r->status == 303 ||
                         r->status == 307 || r->status == 308);
        if (!is_redir || hop == limit) {
            free(cur_url);
            return r;
        }
        char* loc = NULL;
        if (r->raw_headers) {
            for (const char* p = r->raw_headers; *p; ++p) {
                if (p == r->raw_headers || p[-1] == '\n') {
                    const char* le = strchr(p, '\n');
                    size_t ll = le ? (size_t)(le - p) : strlen(p);
                    char* ln = (char*)malloc(ll + 1);
                    if (ln) {
                        memcpy(ln, p, ll);
                        ln[ll] = '\0';
                        char* col = strchr(ln, ':');
                        if (col) {
                            *col = '\0';
                            if (np_strcasecmp_exact(ln, "location")) {
                                char* v = col + 1;
                                while (*v == ' ' || *v == '\t') v++;
                                size_t vl = strlen(v);
                                while (vl > 0 && (v[vl - 1] == '\r' || v[vl - 1] == ' ')) v[--vl] = '\0';
                                loc = strdup(v);
                            }
                        }
                        free(ln);
                    }
                    if (loc) break;
                }
            }
        }
        if (!loc || loc[0] == '\0') {
            free(loc);
            free(cur_url);
            return r;
        }
        char* next_url = NULL;
        if (strncmp(loc, "http://", 7) == 0 || strncmp(loc, "https://", 8) == 0) {
            next_url = loc;
        } else {
            const char* scheme_end = strstr(cur_url, "://");
            const char* auth_start = scheme_end ? scheme_end + 3 : cur_url;
            const char* slash = strchr(auth_start, '/');
            size_t base_len = slash ? (size_t)(slash - cur_url) : strlen(cur_url);
            next_url = (char*)malloc(base_len + strlen(loc) + 2);
            memcpy(next_url, cur_url, base_len);
            if (loc[0] != '/') {
                next_url[base_len] = '/';
                strcpy(next_url + base_len + 1, loc);
            } else {
                strcpy(next_url + base_len, loc);
            }
            free(loc);
        }
        int64_t st = r->status;
        free(r->raw_headers);
        free(r->body);
        free(r->final_url);
        free(r);
        free(cur_url);
        cur_url = next_url;
        if ((st == 301 || st == 302 || st == 303) && strcmp(cur_method, "GET") != 0 && strcmp(cur_method, "HEAD") != 0) {
            cur_method = "GET";
            cur_body = NULL;
            cur_body_len = 0;
        }
    }
    free(cur_url);
    np_throw("HttpError: too many redirects");
    return NULL;
}
#endif

void* np_http_request_opts(
    const char* method,
    const char* url,
    const char* headers_crlf,
    const void* body,
    int64_t body_len,
    int64_t timeout_ms,
    int64_t follow_redirects,
    int64_t max_redirects,
    int64_t verify_tls,
    const char* proxy
) {
    return np_http_request_ex(NULL, method, url, headers_crlf, body, body_len,
                              timeout_ms, follow_redirects, max_redirects, verify_tls, proxy);
}

void* np_http_request(
    const char* method,
    const char* url,
    const char* headers_crlf,
    const void* body,
    int64_t body_len,
    int64_t timeout_ms
) {
    return np_http_request_ex(NULL, method, url, headers_crlf, body, body_len,
                              timeout_ms, 1, 10, 1, "");
}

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

char* np_http_resp_url(void* h) {
    NpHttpResponse* r = (NpHttpResponse*)h;
    return (r && r->final_url) ? np_strdup_gc(r->final_url) : np_strdup_gc("");
}

void np_http_resp_close(void* h) {
    NpHttpResponse* r = (NpHttpResponse*)h;
    if (!r) return;
    free(r->raw_headers);
    free(r->body);
    free(r->final_url);
    free(r);
}


