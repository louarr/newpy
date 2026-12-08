#include "newpy_rt_internal.h"

extern void np_net_close(int64_t fd);

#ifdef _WIN32
#define SECURITY_WIN32
#include <security.h>
#include <schannel.h>

#ifndef SP_PROT_TLS1_3_CLIENT
#define SP_PROT_TLS1_3_CLIENT 0x00002000
#endif
#ifndef SCH_USE_STRONG_CRYPTO
#define SCH_USE_STRONG_CRYPTO 0x00400000
#endif

static PSecurityFunctionTableW g_sspi = NULL;

static void np_tls_ensure_sspi(void) {
    if (g_sspi) return;
    HMODULE mod = LoadLibraryA("secur32.dll");
    if (!mod) {
        np_throw("TlsError: failed to load secur32.dll");
    }
    INIT_SECURITY_INTERFACE_W init_fn =
        (INIT_SECURITY_INTERFACE_W)GetProcAddress(mod, "InitSecurityInterfaceW");
    if (!init_fn) {
        np_throw("TlsError: InitSecurityInterfaceW not found in secur32.dll");
    }
    g_sspi = init_fn();
    if (!g_sspi) {
        np_throw("TlsError: InitSecurityInterfaceW returned NULL");
    }
}

typedef struct NpTlsStream {
    int64_t fd;
    CredHandle cred;
    CtxtHandle ctx;
    int has_cred;
    int has_ctx;
    int closed;
    int eof;
    SecPkgContext_StreamSizes sizes;
    wchar_t wserver[512];
    int has_wserver;
    DWORD req_flags;
    uint8_t* enc_buf;
    size_t enc_len;
    size_t enc_cap;
    uint8_t* dec_buf;
    size_t dec_len;
    size_t dec_pos;
    size_t dec_cap;
} NpTlsStream;

static void np_tls_ensure_cap(uint8_t** buf, size_t* cap, size_t need) {
    if (need <= *cap) return;
    size_t ncap = (*cap == 0) ? 16384 : *cap;
    while (ncap < need) ncap *= 2;
    uint8_t* nb = (uint8_t*)realloc(*buf, ncap);
    if (!nb) np_throw("TlsError: out of memory growing TLS buffer");
    *buf = nb;
    *cap = ncap;
}

static int np_tls_raw_send_all(int64_t fd, const uint8_t* data, size_t len) {
    SOCKET s = (SOCKET)(uintptr_t)fd;
    size_t sent = 0;
    while (sent < len) {
        int chunk = (len - sent > (size_t)INT_MAX) ? INT_MAX : (int)(len - sent);
        int r = send(s, (const char*)(data + sent), chunk, 0);
        if (r <= 0) return -1;
        sent += (size_t)r;
    }
    return 0;
}

static int np_tls_raw_recv_append(NpTlsStream* ts) {
    np_tls_ensure_cap(&ts->enc_buf, &ts->enc_cap, ts->enc_len + 16384);
    SOCKET s = (SOCKET)(uintptr_t)ts->fd;
    int r = recv(s, (char*)(ts->enc_buf + ts->enc_len), (int)(ts->enc_cap - ts->enc_len), 0);
    if (r > 0) {
        ts->enc_len += (size_t)r;
        return r;
    }
    return r;
}

static void np_tls_free_resources(NpTlsStream* ts) {
    if (!ts) return;
    if (ts->has_ctx && g_sspi && g_sspi->DeleteSecurityContext) {
        g_sspi->DeleteSecurityContext(&ts->ctx);
        ts->has_ctx = 0;
    }
    if (ts->has_cred && g_sspi && g_sspi->FreeCredentialsHandle) {
        g_sspi->FreeCredentialsHandle(&ts->cred);
        ts->has_cred = 0;
    }
    if (ts->fd >= 0) {
        np_net_close(ts->fd);
        ts->fd = -1;
    }
    if (ts->enc_buf) { free(ts->enc_buf); ts->enc_buf = NULL; }
    if (ts->dec_buf) { free(ts->dec_buf); ts->dec_buf = NULL; }
    ts->enc_len = ts->enc_cap = 0;
    ts->dec_len = ts->dec_pos = ts->dec_cap = 0;
    ts->closed = 1;
}

static void np_tls_finalizer(void* payload) {
    np_tls_free_resources((NpTlsStream*)payload);
}

static SECURITY_STATUS np_tls_do_handshake(NpTlsStream* ts, int initial) {
    SECURITY_STATUS status = SEC_I_CONTINUE_NEEDED;
    int first_call = initial ? 1 : 0;

    while (1) {
        SecBuffer in_bufs[2];
        in_bufs[0].pvBuffer = ts->enc_buf;
        in_bufs[0].cbBuffer = (unsigned long)ts->enc_len;
        in_bufs[0].BufferType = SECBUFFER_TOKEN;
        in_bufs[1].pvBuffer = NULL;
        in_bufs[1].cbBuffer = 0;
        in_bufs[1].BufferType = SECBUFFER_EMPTY;

        SecBufferDesc in_desc;
        in_desc.ulVersion = SECBUFFER_VERSION;
        in_desc.cBuffers = 2;
        in_desc.pBuffers = in_bufs;

        SecBuffer out_bufs[1];
        out_bufs[0].pvBuffer = NULL;
        out_bufs[0].cbBuffer = 0;
        out_bufs[0].BufferType = SECBUFFER_TOKEN;

        SecBufferDesc out_desc;
        out_desc.ulVersion = SECBUFFER_VERSION;
        out_desc.cBuffers = 1;
        out_desc.pBuffers = out_bufs;

        DWORD out_flags = 0;
        TimeStamp expiry;
        SECURITY_STATUS st = g_sspi->InitializeSecurityContextW(
            &ts->cred,
            first_call ? NULL : &ts->ctx,
            first_call && ts->has_wserver ? ts->wserver : NULL,
            ts->req_flags,
            0,
            SECURITY_NATIVE_DREP,
            first_call ? NULL : &in_desc,
            0,
            first_call ? &ts->ctx : NULL,
            &out_desc,
            &out_flags,
            &expiry
        );
        if (first_call && (st == SEC_E_OK || st == SEC_I_CONTINUE_NEEDED || st == SEC_I_COMPLETE_AND_CONTINUE || st == SEC_I_COMPLETE_NEEDED)) {
            ts->has_ctx = 1;
            first_call = 0;
        }

        if (out_bufs[0].pvBuffer != NULL && out_bufs[0].cbBuffer > 0) {
            int sret = np_tls_raw_send_all(ts->fd, (const uint8_t*)out_bufs[0].pvBuffer, (size_t)out_bufs[0].cbBuffer);
            g_sspi->FreeContextBuffer(out_bufs[0].pvBuffer);
            if (sret != 0) return SEC_E_INTERNAL_ERROR;
        } else if (out_bufs[0].pvBuffer != NULL) {
            g_sspi->FreeContextBuffer(out_bufs[0].pvBuffer);
        }

        if (st == SEC_E_INCOMPLETE_MESSAGE) {
            int rr = np_tls_raw_recv_append(ts);
            if (rr <= 0) return SEC_E_INCOMPLETE_MESSAGE;
            continue;
        }

        if (in_bufs[1].BufferType == SECBUFFER_EXTRA && in_bufs[1].cbBuffer > 0) {
            size_t extra = (size_t)in_bufs[1].cbBuffer;
            if (extra <= ts->enc_len) {
                memmove(ts->enc_buf, ts->enc_buf + (ts->enc_len - extra), extra);
                ts->enc_len = extra;
            } else {
                ts->enc_len = 0;
            }
        } else if (!first_call) {
            ts->enc_len = 0;
        }

        if (st == SEC_E_OK) {
            status = SEC_E_OK;
            break;
        }
        if (st == SEC_I_CONTINUE_NEEDED || st == SEC_I_COMPLETE_AND_CONTINUE || st == SEC_I_COMPLETE_NEEDED) {
            if (ts->enc_len == 0) {
                int rr = np_tls_raw_recv_append(ts);
                if (rr <= 0) return SEC_E_INCOMPLETE_MESSAGE;
            }
            continue;
        }
        status = st;
        break;
    }
    return status;
}

void* np_tls_upgrade(int64_t fd, const char* server_name, int8_t verify) {
    np_tls_ensure_sspi();
    if (fd < 0) np_throw("NetError: cannot upgrade closed socket");

    NpTlsStream* ts = (NpTlsStream*)np_alloc_finalizable(sizeof(NpTlsStream), np_tls_finalizer);
    memset(ts, 0, sizeof(NpTlsStream));
    ts->fd = fd;

    if (server_name && server_name[0] != '\0') {
        int wlen = MultiByteToWideChar(CP_UTF8, 0, server_name, -1, ts->wserver, 512);
        if (wlen > 0) ts->has_wserver = 1;
    }

    SCHANNEL_CRED sc;
    memset(&sc, 0, sizeof(sc));
    sc.dwVersion = SCHANNEL_CRED_VERSION;
    sc.grbitEnabledProtocols = 0;
    if (verify) {
        sc.dwFlags = SCH_CRED_NO_DEFAULT_CREDS | SCH_CRED_AUTO_CRED_VALIDATION | SCH_USE_STRONG_CRYPTO;
    } else {
        sc.dwFlags = SCH_CRED_NO_DEFAULT_CREDS | SCH_CRED_MANUAL_CRED_VALIDATION |
                     SCH_CRED_IGNORE_NO_REVOCATION_CHECK | SCH_CRED_IGNORE_REVOCATION_OFFLINE |
                     SCH_CRED_NO_SERVERNAME_CHECK;
    }

    TimeStamp expiry;
    SECURITY_STATUS st = g_sspi->AcquireCredentialsHandleW(
        NULL, UNISP_NAME_W, SECPKG_CRED_OUTBOUND, NULL, &sc, NULL, NULL, &ts->cred, &expiry);
    if (st != SEC_E_OK) {
        np_tls_free_resources(ts);
        np_throwf("TlsError: AcquireCredentialsHandleW failed (0x%08lx)", (unsigned long)st);
    }
    ts->has_cred = 1;

    ts->req_flags = ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT |
                    ISC_REQ_CONFIDENTIALITY | ISC_REQ_EXTENDED_ERROR |
                    ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_STREAM;
    if (!verify) {
        ts->req_flags |= ISC_REQ_MANUAL_CRED_VALIDATION;
    }

    st = np_tls_do_handshake(ts, 1);
    if (st != SEC_E_OK) {
        np_tls_free_resources(ts);
        np_throwf("TlsError: TLS handshake failed (0x%08lx)", (unsigned long)st);
    }

    st = g_sspi->QueryContextAttributesW(&ts->ctx, SECPKG_ATTR_STREAM_SIZES, &ts->sizes);
    if (st != SEC_E_OK) {
        np_tls_free_resources(ts);
        np_throwf("TlsError: QueryContextAttributesW(STREAM_SIZES) failed (0x%08lx)", (unsigned long)st);
    }
    return ts;
}

static NpTlsStream* np_require_tls(void* h, const char* op) {
    NpTlsStream* ts = (NpTlsStream*)h;
    if (!ts || ts->closed || ts->fd < 0) {
        np_throwf("TlsError: %s on closed TlsStream", op ? op : "operation");
    }
    return ts;
}

int64_t np_tls_fd(void* h) {
    NpTlsStream* ts = (NpTlsStream*)h;
    return (ts && !ts->closed) ? ts->fd : -1;
}

int64_t np_tls_send(void* h, const void* src, int64_t nbytes) {
    NpTlsStream* ts = np_require_tls(h, "send");
    if (!src || nbytes <= 0) return 0;

    size_t max_msg = ts->sizes.cbMaximumMessage ? (size_t)ts->sizes.cbMaximumMessage : 16384;
    size_t chunk = ((size_t)nbytes > max_msg) ? max_msg : (size_t)nbytes;
    size_t total = (size_t)ts->sizes.cbHeader + chunk + (size_t)ts->sizes.cbTrailer;
    uint8_t* pkt = (uint8_t*)malloc(total);
    if (!pkt) np_throw("TlsError: out of memory encrypting TLS record");

    memcpy(pkt + ts->sizes.cbHeader, src, chunk);
    SecBuffer bufs[4];
    bufs[0].pvBuffer = pkt;
    bufs[0].cbBuffer = ts->sizes.cbHeader;
    bufs[0].BufferType = SECBUFFER_STREAM_HEADER;
    bufs[1].pvBuffer = pkt + ts->sizes.cbHeader;
    bufs[1].cbBuffer = (unsigned long)chunk;
    bufs[1].BufferType = SECBUFFER_DATA;
    bufs[2].pvBuffer = pkt + ts->sizes.cbHeader + chunk;
    bufs[2].cbBuffer = ts->sizes.cbTrailer;
    bufs[2].BufferType = SECBUFFER_STREAM_TRAILER;
    bufs[3].pvBuffer = NULL;
    bufs[3].cbBuffer = 0;
    bufs[3].BufferType = SECBUFFER_EMPTY;

    SecBufferDesc desc;
    desc.ulVersion = SECBUFFER_VERSION;
    desc.cBuffers = 4;
    desc.pBuffers = bufs;

    SECURITY_STATUS st = g_sspi->EncryptMessage(&ts->ctx, 0, &desc, 0);
    if (st != SEC_E_OK) {
        free(pkt);
        np_throwf("TlsError: EncryptMessage failed (0x%08lx)", (unsigned long)st);
    }
    size_t send_len = (size_t)bufs[0].cbBuffer + (size_t)bufs[1].cbBuffer + (size_t)bufs[2].cbBuffer;
    int sret = np_tls_raw_send_all(ts->fd, pkt, send_len);
    free(pkt);
    if (sret != 0) {
        np_throw("TlsError: socket send failed during TLS write");
    }
    return (int64_t)chunk;
}

void np_tls_send_all(void* h, const void* src, int64_t nbytes) {
    if (!src || nbytes <= 0) return;
    const uint8_t* p = (const uint8_t*)src;
    int64_t off = 0;
    while (off < nbytes) {
        int64_t n = np_tls_send(h, p + off, nbytes - off);
        if (n <= 0) np_throw("TlsError: send_all failed");
        off += n;
    }
}

static int64_t np_tls_recv_impl(NpTlsStream* ts, void* dst, int64_t max_bytes, int peek) {
    if (max_bytes <= 0 || !dst) return 0;

    while (ts->dec_len <= ts->dec_pos) {
        if (ts->eof) return 0;
        if (ts->enc_len > 0) {
            SecBuffer bufs[4];
            bufs[0].pvBuffer = ts->enc_buf;
            bufs[0].cbBuffer = (unsigned long)ts->enc_len;
            bufs[0].BufferType = SECBUFFER_DATA;
            bufs[1].BufferType = SECBUFFER_EMPTY; bufs[1].pvBuffer = NULL; bufs[1].cbBuffer = 0;
            bufs[2].BufferType = SECBUFFER_EMPTY; bufs[2].pvBuffer = NULL; bufs[2].cbBuffer = 0;
            bufs[3].BufferType = SECBUFFER_EMPTY; bufs[3].pvBuffer = NULL; bufs[3].cbBuffer = 0;

            SecBufferDesc desc;
            desc.ulVersion = SECBUFFER_VERSION;
            desc.cBuffers = 4;
            desc.pBuffers = bufs;

            SECURITY_STATUS st = g_sspi->DecryptMessage(&ts->ctx, &desc, 0, NULL);
            if (st == SEC_E_INCOMPLETE_MESSAGE) {
                int rr = np_tls_raw_recv_append(ts);
                if (rr == 0) { ts->eof = 1; return 0; }
                if (rr < 0) np_throw("TlsError: socket recv failed during TLS read");
                continue;
            }
            if (st == SEC_I_CONTEXT_EXPIRED) {
                ts->eof = 1;
                ts->enc_len = 0;
                return 0;
            }
            if (st != SEC_E_OK && st != SEC_I_RENEGOTIATE) {
                np_throwf("TlsError: DecryptMessage failed (0x%08lx)", (unsigned long)st);
            }

            SecBuffer* data_buf = NULL;
            SecBuffer* extra_buf = NULL;
            for (int i = 0; i < 4; ++i) {
                if (!data_buf && bufs[i].BufferType == SECBUFFER_DATA) data_buf = &bufs[i];
                if (!extra_buf && bufs[i].BufferType == SECBUFFER_EXTRA) extra_buf = &bufs[i];
            }

            if (data_buf && data_buf->cbBuffer > 0) {
                if (ts->dec_pos >= ts->dec_len) {
                    ts->dec_pos = 0;
                    ts->dec_len = 0;
                }
                np_tls_ensure_cap(&ts->dec_buf, &ts->dec_cap, ts->dec_len + (size_t)data_buf->cbBuffer);
                memcpy(ts->dec_buf + ts->dec_len, data_buf->pvBuffer, (size_t)data_buf->cbBuffer);
                ts->dec_len += (size_t)data_buf->cbBuffer;
            }

            if (extra_buf && extra_buf->cbBuffer > 0 && (size_t)extra_buf->cbBuffer <= ts->enc_len) {
                size_t ex = (size_t)extra_buf->cbBuffer;
                memmove(ts->enc_buf, ts->enc_buf + (ts->enc_len - ex), ex);
                ts->enc_len = ex;
            } else {
                ts->enc_len = 0;
            }

            if (st == SEC_I_RENEGOTIATE) {
                SECURITY_STATUS hst = np_tls_do_handshake(ts, 0);
                if (hst != SEC_E_OK) {
                    np_throwf("TlsError: TLS renegotiation failed (0x%08lx)", (unsigned long)hst);
                }
            }
            continue;
        }

        int rr = np_tls_raw_recv_append(ts);
        if (rr == 0) { ts->eof = 1; return 0; }
        if (rr < 0) np_throw("TlsError: socket recv failed during TLS read");
    }

    size_t avail = ts->dec_len - ts->dec_pos;
    size_t take = ((size_t)max_bytes < avail) ? (size_t)max_bytes : avail;
    memcpy(dst, ts->dec_buf + ts->dec_pos, take);
    if (!peek) {
        ts->dec_pos += take;
        if (ts->dec_pos >= ts->dec_len) {
            ts->dec_pos = 0;
            ts->dec_len = 0;
        }
    }
    return (int64_t)take;
}

int64_t np_tls_recv(void* h, void* dst, int64_t max_bytes) {
    NpTlsStream* ts = np_require_tls(h, "recv");
    return np_tls_recv_impl(ts, dst, max_bytes, 0);
}

int64_t np_tls_peek(void* h, void* dst, int64_t max_bytes) {
    NpTlsStream* ts = np_require_tls(h, "peek");
    return np_tls_recv_impl(ts, dst, max_bytes, 1);
}

int64_t np_tls_pending(void* h) {
    NpTlsStream* ts = (NpTlsStream*)h;
    if (!ts || ts->closed || ts->dec_len <= ts->dec_pos) return 0;
    return (int64_t)(ts->dec_len - ts->dec_pos);
}

const char* np_tls_protocol_version(void* h) {
    NpTlsStream* ts = np_require_tls(h, "protocol_version");
    SecPkgContext_ConnectionInfo ci;
    memset(&ci, 0, sizeof(ci));
    if (g_sspi->QueryContextAttributesW(&ts->ctx, SECPKG_ATTR_CONNECTION_INFO, &ci) != SEC_E_OK) {
        return np_strdup_gc("TLS");
    }
    if (ci.dwProtocol & SP_PROT_TLS1_3_CLIENT) return np_strdup_gc("TLS 1.3");
    if (ci.dwProtocol & SP_PROT_TLS1_2_CLIENT) return np_strdup_gc("TLS 1.2");
    if (ci.dwProtocol & SP_PROT_TLS1_1_CLIENT) return np_strdup_gc("TLS 1.1");
    if (ci.dwProtocol & SP_PROT_TLS1_CLIENT) return np_strdup_gc("TLS 1.0");
    return np_strdup_gc("TLS");
}

void np_tls_shutdown(void* h) {
    NpTlsStream* ts = (NpTlsStream*)h;
    if (!ts || ts->closed || !ts->has_ctx) return;

    DWORD type = SCHANNEL_SHUTDOWN;
    SecBuffer in_bufs[1];
    in_bufs[0].pvBuffer = &type;
    in_bufs[0].cbBuffer = sizeof(type);
    in_bufs[0].BufferType = SECBUFFER_TOKEN;

    SecBufferDesc in_desc;
    in_desc.ulVersion = SECBUFFER_VERSION;
    in_desc.cBuffers = 1;
    in_desc.pBuffers = in_bufs;

    if (g_sspi->ApplyControlToken(&ts->ctx, &in_desc) == SEC_E_OK) {
        SecBuffer out_bufs[1];
        out_bufs[0].pvBuffer = NULL;
        out_bufs[0].cbBuffer = 0;
        out_bufs[0].BufferType = SECBUFFER_TOKEN;
        SecBufferDesc out_desc;
        out_desc.ulVersion = SECBUFFER_VERSION;
        out_desc.cBuffers = 1;
        out_desc.pBuffers = out_bufs;
        DWORD out_flags = 0;
        TimeStamp expiry;
        g_sspi->InitializeSecurityContextW(
            &ts->cred, &ts->ctx, ts->has_wserver ? ts->wserver : NULL,
            ts->req_flags, 0, SECURITY_NATIVE_DREP, NULL, 0, &ts->ctx, &out_desc, &out_flags, &expiry);
        if (out_bufs[0].pvBuffer != NULL) {
            if (out_bufs[0].cbBuffer > 0 && ts->fd >= 0) {
                np_tls_raw_send_all(ts->fd, (const uint8_t*)out_bufs[0].pvBuffer, (size_t)out_bufs[0].cbBuffer);
            }
            g_sspi->FreeContextBuffer(out_bufs[0].pvBuffer);
        }
    }
    ts->eof = 1;
}

void np_tls_close(void* h) {
    NpTlsStream* ts = (NpTlsStream*)h;
    if (!ts || ts->closed) return;
    np_tls_shutdown(ts);
    np_gc_set_finalizer(ts, NULL);
    np_tls_free_resources(ts);
}

#else /* POSIX dynamic OpenSSL */

typedef struct ssl_ctx_st SSL_CTX;
typedef struct ssl_st SSL;
typedef struct ssl_method_st SSL_METHOD;

static void* g_ssl_lib = NULL;
static const SSL_METHOD* (*p_TLS_client_method)(void) = NULL;
static SSL_CTX* (*p_SSL_CTX_new)(const SSL_METHOD*) = NULL;
static void (*p_SSL_CTX_free)(SSL_CTX*) = NULL;
static int (*p_SSL_CTX_set_default_verify_paths)(SSL_CTX*) = NULL;
static void (*p_SSL_CTX_set_verify)(SSL_CTX*, int, void*) = NULL;
static SSL* (*p_SSL_new)(SSL_CTX*) = NULL;
static void (*p_SSL_free)(SSL*) = NULL;
static int (*p_SSL_set_fd)(SSL*, int) = NULL;
static long (*p_SSL_ctrl)(SSL*, int, long, void*) = NULL;
static int (*p_SSL_set1_host)(SSL*, const char*) = NULL;
static int (*p_SSL_connect)(SSL*) = NULL;
static int (*p_SSL_write)(SSL*, const void*, int) = NULL;
static int (*p_SSL_read)(SSL*, void*, int) = NULL;
static int (*p_SSL_peek)(SSL*, void*, int) = NULL;
static int (*p_SSL_pending)(const SSL*) = NULL;
static int (*p_SSL_shutdown)(SSL*) = NULL;
static const char* (*p_SSL_get_version)(const SSL*) = NULL;
static int (*p_SSL_get_error)(const SSL*, int) = NULL;

static void np_tls_ensure_openssl(void) {
    if (g_ssl_lib) return;
    const char* cands[] = {
        "libssl.so.3", "libssl.so.1.1", "libssl.so",
        "libssl.dylib", "libssl.3.dylib", "libssl.1.1.dylib", NULL
    };
    for (int i = 0; cands[i] != NULL; ++i) {
        g_ssl_lib = np_ffi_dlopen(cands[i]);
        if (g_ssl_lib) break;
    }
    if (!g_ssl_lib) {
        np_throw("TlsError: failed to load OpenSSL (libssl)");
    }
    p_TLS_client_method = (const SSL_METHOD* (*)(void))np_ffi_dlsym(g_ssl_lib, "TLS_client_method");
    if (!p_TLS_client_method) {
        p_TLS_client_method = (const SSL_METHOD* (*)(void))np_ffi_dlsym(g_ssl_lib, "SSLv23_client_method");
    }
    p_SSL_CTX_new = (SSL_CTX* (*)(const SSL_METHOD*))np_ffi_dlsym(g_ssl_lib, "SSL_CTX_new");
    p_SSL_CTX_free = (void (*)(SSL_CTX*))np_ffi_dlsym(g_ssl_lib, "SSL_CTX_free");
    p_SSL_CTX_set_default_verify_paths = (int (*)(SSL_CTX*))np_ffi_dlsym(g_ssl_lib, "SSL_CTX_set_default_verify_paths");
    p_SSL_CTX_set_verify = (void (*)(SSL_CTX*, int, void*))np_ffi_dlsym(g_ssl_lib, "SSL_CTX_set_verify");
    p_SSL_new = (SSL* (*)(SSL_CTX*))np_ffi_dlsym(g_ssl_lib, "SSL_new");
    p_SSL_free = (void (*)(SSL*))np_ffi_dlsym(g_ssl_lib, "SSL_free");
    p_SSL_set_fd = (int (*)(SSL*, int))np_ffi_dlsym(g_ssl_lib, "SSL_set_fd");
    p_SSL_ctrl = (long (*)(SSL*, int, long, void*))np_ffi_dlsym(g_ssl_lib, "SSL_ctrl");
    p_SSL_set1_host = (int (*)(SSL*, const char*))np_ffi_dlsym(g_ssl_lib, "SSL_set1_host");
    p_SSL_connect = (int (*)(SSL*))np_ffi_dlsym(g_ssl_lib, "SSL_connect");
    p_SSL_write = (int (*)(SSL*, const void*, int))np_ffi_dlsym(g_ssl_lib, "SSL_write");
    p_SSL_read = (int (*)(SSL*, void*, int))np_ffi_dlsym(g_ssl_lib, "SSL_read");
    p_SSL_peek = (int (*)(SSL*, void*, int))np_ffi_dlsym(g_ssl_lib, "SSL_peek");
    p_SSL_pending = (int (*)(const SSL*))np_ffi_dlsym(g_ssl_lib, "SSL_pending");
    p_SSL_shutdown = (int (*)(SSL*))np_ffi_dlsym(g_ssl_lib, "SSL_shutdown");
    p_SSL_get_version = (const char* (*)(const SSL*))np_ffi_dlsym(g_ssl_lib, "SSL_get_version");
    p_SSL_get_error = (int (*)(const SSL*, int))np_ffi_dlsym(g_ssl_lib, "SSL_get_error");

    if (!p_TLS_client_method || !p_SSL_CTX_new || !p_SSL_new || !p_SSL_connect || !p_SSL_read || !p_SSL_write) {
        np_throw("TlsError: missing required OpenSSL symbols");
    }
}

typedef struct NpTlsStream {
    int64_t fd;
    SSL_CTX* ctx;
    SSL* ssl;
    int closed;
} NpTlsStream;

static void np_tls_free_resources(NpTlsStream* ts) {
    if (!ts) return;
    if (ts->ssl && p_SSL_free) { p_SSL_free(ts->ssl); ts->ssl = NULL; }
    if (ts->ctx && p_SSL_CTX_free) { p_SSL_CTX_free(ts->ctx); ts->ctx = NULL; }
    if (ts->fd >= 0) { np_net_close(ts->fd); ts->fd = -1; }
    ts->closed = 1;
}

static void np_tls_finalizer(void* payload) {
    np_tls_free_resources((NpTlsStream*)payload);
}

void* np_tls_upgrade(int64_t fd, const char* server_name, int8_t verify) {
    np_tls_ensure_openssl();
    if (fd < 0) np_throw("NetError: cannot upgrade closed socket");

    NpTlsStream* ts = (NpTlsStream*)np_alloc_finalizable(sizeof(NpTlsStream), np_tls_finalizer);
    memset(ts, 0, sizeof(NpTlsStream));
    ts->fd = fd;

    ts->ctx = p_SSL_CTX_new(p_TLS_client_method());
    if (!ts->ctx) {
        np_tls_free_resources(ts);
        np_throw("TlsError: SSL_CTX_new failed");
    }
    if (verify) {
        if (p_SSL_CTX_set_default_verify_paths) p_SSL_CTX_set_default_verify_paths(ts->ctx);
        if (p_SSL_CTX_set_verify) p_SSL_CTX_set_verify(ts->ctx, 1 /* SSL_VERIFY_PEER */, NULL);
    } else {
        if (p_SSL_CTX_set_verify) p_SSL_CTX_set_verify(ts->ctx, 0 /* SSL_VERIFY_NONE */, NULL);
    }

    ts->ssl = p_SSL_new(ts->ctx);
    if (!ts->ssl) {
        np_tls_free_resources(ts);
        np_throw("TlsError: SSL_new failed");
    }
    p_SSL_set_fd(ts->ssl, (int)fd);
    if (server_name && server_name[0] != '\0') {
        if (p_SSL_ctrl) p_SSL_ctrl(ts->ssl, 55 /* SSL_CTRL_SET_TLSEXT_HOSTNAME */, 0, (void*)server_name);
        if (verify && p_SSL_set1_host) p_SSL_set1_host(ts->ssl, server_name);
    }
    if (p_SSL_connect(ts->ssl) != 1) {
        int err = p_SSL_get_error ? p_SSL_get_error(ts->ssl, -1) : -1;
        np_tls_free_resources(ts);
        np_throwf("TlsError: SSL_connect failed (err=%d)", err);
    }
    return ts;
}

static NpTlsStream* np_require_tls(void* h, const char* op) {
    NpTlsStream* ts = (NpTlsStream*)h;
    if (!ts || ts->closed || ts->fd < 0 || !ts->ssl) {
        np_throwf("TlsError: %s on closed TlsStream", op ? op : "operation");
    }
    return ts;
}

int64_t np_tls_fd(void* h) {
    NpTlsStream* ts = (NpTlsStream*)h;
    return (ts && !ts->closed) ? ts->fd : -1;
}

int64_t np_tls_send(void* h, const void* src, int64_t nbytes) {
    NpTlsStream* ts = np_require_tls(h, "send");
    if (!src || nbytes <= 0) return 0;
    int chunk = (nbytes > (int64_t)INT_MAX) ? INT_MAX : (int)nbytes;
    int r = p_SSL_write(ts->ssl, src, chunk);
    if (r <= 0) np_throw("TlsError: SSL_write failed");
    return (int64_t)r;
}

void np_tls_send_all(void* h, const void* src, int64_t nbytes) {
    if (!src || nbytes <= 0) return;
    const uint8_t* p = (const uint8_t*)src;
    int64_t off = 0;
    while (off < nbytes) {
        int64_t n = np_tls_send(h, p + off, nbytes - off);
        if (n <= 0) np_throw("TlsError: send_all failed");
        off += n;
    }
}

int64_t np_tls_recv(void* h, void* dst, int64_t max_bytes) {
    NpTlsStream* ts = np_require_tls(h, "recv");
    if (!dst || max_bytes <= 0) return 0;
    int chunk = (max_bytes > (int64_t)INT_MAX) ? INT_MAX : (int)max_bytes;
    int r = p_SSL_read(ts->ssl, dst, chunk);
    if (r > 0) return (int64_t)r;
    if (r == 0) return 0;
    int err = p_SSL_get_error ? p_SSL_get_error(ts->ssl, r) : -1;
    if (err == 6 /* SSL_ERROR_ZERO_RETURN */) return 0;
    np_throwf("TlsError: SSL_read failed (err=%d)", err);
}

int64_t np_tls_peek(void* h, void* dst, int64_t max_bytes) {
    NpTlsStream* ts = np_require_tls(h, "peek");
    if (!dst || max_bytes <= 0) return 0;
    if (!p_SSL_peek) np_throw("TlsError: SSL_peek not available");
    int chunk = (max_bytes > (int64_t)INT_MAX) ? INT_MAX : (int)max_bytes;
    int r = p_SSL_peek(ts->ssl, dst, chunk);
    if (r >= 0) return (int64_t)r;
    np_throw("TlsError: SSL_peek failed");
}

int64_t np_tls_pending(void* h) {
    NpTlsStream* ts = (NpTlsStream*)h;
    if (!ts || ts->closed || !ts->ssl || !p_SSL_pending) return 0;
    return (int64_t)p_SSL_pending(ts->ssl);
}

const char* np_tls_protocol_version(void* h) {
    NpTlsStream* ts = np_require_tls(h, "protocol_version");
    const char* v = p_SSL_get_version ? p_SSL_get_version(ts->ssl) : NULL;
    return np_strdup_gc(v ? v : "TLS");
}

void np_tls_shutdown(void* h) {
    NpTlsStream* ts = (NpTlsStream*)h;
    if (!ts || ts->closed || !ts->ssl || !p_SSL_shutdown) return;
    p_SSL_shutdown(ts->ssl);
}

void np_tls_close(void* h) {
    NpTlsStream* ts = (NpTlsStream*)h;
    if (!ts || ts->closed) return;
    np_tls_shutdown(ts);
    np_gc_set_finalizer(ts, NULL);
    np_tls_free_resources(ts);
}
#endif
