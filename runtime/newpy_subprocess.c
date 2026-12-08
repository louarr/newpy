#include "newpy_rt_internal.h"

/* =========================================================================
 * NewPy Runtime: Native Subprocess Execution (std/subprocess)
 * Win32 CreateProcessW + concurrent stdin/stdout/stderr + GC-finalized Popen.
 * POSIX fork/execvp + non-blocking poll() + GC-finalized Popen.
 * ========================================================================= */

static char* sp_strdup_gc(const char* s, size_t n) {
    char* out = (char*)np_alloc((int64_t)(n + 1));
    if (n > 0 && s) memcpy(out, s, n);
    out[n] = '\0';
    return out;
}

typedef struct NpSubprocArgv {
    char** items;
    size_t len;
    size_t cap;
} NpSubprocArgv;

void* np_subproc_argv_new(void) {
    NpSubprocArgv* a = (NpSubprocArgv*)calloc(1, sizeof(NpSubprocArgv));
    if (!a) np_throw("SubprocessError: out of memory creating argv");
    return a;
}

void np_subproc_argv_push(void* ah, const char* arg) {
    NpSubprocArgv* a = (NpSubprocArgv*)ah;
    if (!a) return;
    if (a->len + 2 > a->cap) {
        size_t ncap = a->cap ? a->cap * 2 : 8;
        while (ncap < a->len + 2) ncap *= 2;
        char** ni = (char**)realloc(a->items, ncap * sizeof(char*));
        if (!ni) np_throw("SubprocessError: out of memory growing argv");
        a->items = ni;
        a->cap = ncap;
    }
    const char* s = arg ? arg : "";
    size_t slen = strlen(s);
    char* copy = (char*)malloc(slen + 1);
    if (!copy) np_throw("SubprocessError: out of memory copying arg");
    memcpy(copy, s, slen + 1);
    a->items[a->len++] = copy;
    a->items[a->len] = NULL;
}

void np_subproc_argv_free(void* ah) {
    NpSubprocArgv* a = (NpSubprocArgv*)ah;
    if (!a) return;
    for (size_t i = 0; i < a->len; ++i) {
        free(a->items[i]);
    }
    free(a->items);
    free(a);
}

typedef struct NpSubprocEnv {
    int clear_env;
    char** keys;
    char** vals;
    size_t len;
    size_t cap;
} NpSubprocEnv;

void* np_subproc_env_new(int8_t clear_env) {
    NpSubprocEnv* e = (NpSubprocEnv*)calloc(1, sizeof(NpSubprocEnv));
    if (!e) np_throw("SubprocessError: out of memory creating env");
    e->clear_env = clear_env ? 1 : 0;
    return e;
}

void np_subproc_env_set(void* eh, const char* key, const char* val) {
    NpSubprocEnv* e = (NpSubprocEnv*)eh;
    if (!e || !key || !key[0]) return;
    const char* v = val ? val : "";
    for (size_t i = 0; i < e->len; ++i) {
        if (strcmp(e->keys[i], key) == 0) {
            char* nv = (char*)malloc(strlen(v) + 1);
            if (!nv) np_throw("SubprocessError: out of memory copying env val");
            strcpy(nv, v);
            free(e->vals[i]);
            e->vals[i] = nv;
            return;
        }
    }
    if (e->len + 1 > e->cap) {
        size_t ncap = e->cap ? e->cap * 2 : 8;
        char** nk = (char**)realloc(e->keys, ncap * sizeof(char*));
        char** nv = (char**)realloc(e->vals, ncap * sizeof(char*));
        if (nk) e->keys = nk;
        if (nv) e->vals = nv;
        if (!nk || !nv) np_throw("SubprocessError: out of memory growing env");
        e->cap = ncap;
    }
    e->keys[e->len] = (char*)malloc(strlen(key) + 1);
    e->vals[e->len] = (char*)malloc(strlen(v) + 1);
    if (!e->keys[e->len] || !e->vals[e->len]) np_throw("SubprocessError: out of memory copying env entry");
    strcpy(e->keys[e->len], key);
    strcpy(e->vals[e->len], v);
    e->len++;
}

void np_subproc_env_free(void* eh) {
    NpSubprocEnv* e = (NpSubprocEnv*)eh;
    if (!e) return;
    for (size_t i = 0; i < e->len; ++i) {
        free(e->keys[i]);
        free(e->vals[i]);
    }
    free(e->keys);
    free(e->vals);
    free(e);
}

typedef struct NpSubprocPipeline {
    NpSubprocArgv** stages;
    size_t len;
    size_t cap;
} NpSubprocPipeline;

void* np_subproc_pipe_new(void) {
    NpSubprocPipeline* pl = (NpSubprocPipeline*)calloc(1, sizeof(NpSubprocPipeline));
    if (!pl) np_throw("SubprocessError: out of memory creating pipeline");
    return pl;
}

void np_subproc_pipe_add(void* plh, void* ah) {
    NpSubprocPipeline* pl = (NpSubprocPipeline*)plh;
    NpSubprocArgv* src = (NpSubprocArgv*)ah;
    if (!pl || !src) return;
    NpSubprocArgv* copy = (NpSubprocArgv*)np_subproc_argv_new();
    for (size_t i = 0; i < src->len; ++i) {
        np_subproc_argv_push(copy, src->items[i]);
    }
    if (pl->len + 1 > pl->cap) {
        size_t ncap = pl->cap ? pl->cap * 2 : 4;
        NpSubprocArgv** ns = (NpSubprocArgv**)realloc(pl->stages, ncap * sizeof(NpSubprocArgv*));
        if (!ns) { np_subproc_argv_free(copy); np_throw("SubprocessError: out of memory growing pipeline"); }
        pl->stages = ns;
        pl->cap = ncap;
    }
    pl->stages[pl->len++] = copy;
}

void np_subproc_pipe_free(void* plh) {
    NpSubprocPipeline* pl = (NpSubprocPipeline*)plh;
    if (!pl) return;
    for (size_t i = 0; i < pl->len; ++i) {
        np_subproc_argv_free(pl->stages[i]);
    }
    free(pl->stages);
    free(pl);
}

typedef struct NpSubprocResult {
    int64_t returncode;
    char* stdout_data;
    size_t stdout_len;
    char* stderr_data;
    size_t stderr_len;
} NpSubprocResult;

int64_t np_subproc_res_code(void* rh) {
    return rh ? ((NpSubprocResult*)rh)->returncode : -1;
}

char* np_subproc_res_stdout(void* rh) {
    if (!rh) return sp_strdup_gc("", 0);
    NpSubprocResult* r = (NpSubprocResult*)rh;
    return sp_strdup_gc(r->stdout_data, r->stdout_len);
}

char* np_subproc_res_stderr(void* rh) {
    if (!rh) return sp_strdup_gc("", 0);
    NpSubprocResult* r = (NpSubprocResult*)rh;
    return sp_strdup_gc(r->stderr_data, r->stderr_len);
}

void np_subproc_res_free(void* rh) {
    if (!rh) return;
    NpSubprocResult* r = (NpSubprocResult*)rh;
    free(r->stdout_data);
    free(r->stderr_data);
    free(r);
}

int64_t np_subproc_res_stdout_len(void* rh) {
    return rh ? (int64_t)((NpSubprocResult*)rh)->stdout_len : 0;
}

void np_subproc_res_stdout_copy(void* rh, void* dst, int64_t n) {
    if (!rh || !dst || n <= 0) return;
    NpSubprocResult* r = (NpSubprocResult*)rh;
    size_t cnt = ((size_t)n < r->stdout_len) ? (size_t)n : r->stdout_len;
    if (cnt > 0 && r->stdout_data) memcpy(dst, r->stdout_data, cnt);
}

int64_t np_subproc_res_stderr_len(void* rh) {
    return rh ? (int64_t)((NpSubprocResult*)rh)->stderr_len : 0;
}

void np_subproc_res_stderr_copy(void* rh, void* dst, int64_t n) {
    if (!rh || !dst || n <= 0) return;
    NpSubprocResult* r = (NpSubprocResult*)rh;
    size_t cnt = ((size_t)n < r->stderr_len) ? (size_t)n : r->stderr_len;
    if (cnt > 0 && r->stderr_data) memcpy(dst, r->stderr_data, cnt);
}

#ifdef _WIN32
#include <process.h>

static wchar_t* sp_u8_to_w(const char* s) {
    if (!s) s = "";
    int need = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (need <= 0) need = 1;
    wchar_t* w = (wchar_t*)calloc((size_t)need, sizeof(wchar_t));
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, need);
    return w;
}

static DWORD sp_clamp_timeout(int64_t timeout_ms) {
    if (timeout_ms <= 0) return INFINITE;
    if (timeout_ms >= (int64_t)0xFFFFFFFEULL) return (DWORD)0xFFFFFFFEUL;
    return (DWORD)timeout_ms;
}

static HANDLE sp_create_kill_job(void) {
    HANDLE job = CreateJobObjectW(NULL, NULL);
    if (!job) return NULL;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli;
    memset(&jeli, 0, sizeof(jeli));
    jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli))) {
        CloseHandle(job);
        return NULL;
    }
    return job;
}

typedef struct SpWEnvEntry {
    wchar_t* key;
    wchar_t* entry; /* "KEY=VAL" */
} SpWEnvEntry;

static int sp_wenv_cmp(const void* a, const void* b) {
    const SpWEnvEntry* ea = (const SpWEnvEntry*)a;
    const SpWEnvEntry* eb = (const SpWEnvEntry*)b;
    return _wcsicmp(ea->key, eb->key);
}

static wchar_t* sp_build_win_env_block(const NpSubprocEnv* env) {
    if (!env || (!env->clear_env && env->len == 0)) return NULL;

    size_t cap = 64, len = 0;
    SpWEnvEntry* list = (SpWEnvEntry*)calloc(cap, sizeof(SpWEnvEntry));
    if (!list) np_throw("SubprocessError: out of memory building env block");

    if (!env->clear_env) {
        LPWCH raw = GetEnvironmentStringsW();
        if (raw) {
            const wchar_t* p = raw;
            while (*p) {
                size_t slen = wcslen(p);
                const wchar_t* eq = wcschr(p + 1, L'=');
                if (eq) {
                    if (len >= cap) {
                        cap *= 2;
                        SpWEnvEntry* nl = (SpWEnvEntry*)realloc(list, cap * sizeof(SpWEnvEntry));
                        if (!nl) { FreeEnvironmentStringsW(raw); np_throw("SubprocessError: out of memory"); }
                        list = nl;
                    }
                    size_t klen = (size_t)(eq - p);
                    list[len].key = (wchar_t*)malloc((klen + 1) * sizeof(wchar_t));
                    memcpy(list[len].key, p, klen * sizeof(wchar_t));
                    list[len].key[klen] = L'\0';
                    list[len].entry = (wchar_t*)malloc((slen + 1) * sizeof(wchar_t));
                    memcpy(list[len].entry, p, (slen + 1) * sizeof(wchar_t));
                    len++;
                }
                p += slen + 1;
            }
            FreeEnvironmentStringsW(raw);
        }
    }

    for (size_t i = 0; i < env->len; ++i) {
        wchar_t* wk = sp_u8_to_w(env->keys[i]);
        wchar_t* wv = sp_u8_to_w(env->vals[i]);
        size_t klen = wcslen(wk);
        size_t vlen = wcslen(wv);
        wchar_t* full = (wchar_t*)malloc((klen + 1 + vlen + 1) * sizeof(wchar_t));
        memcpy(full, wk, klen * sizeof(wchar_t));
        full[klen] = L'=';
        memcpy(full + klen + 1, wv, (vlen + 1) * sizeof(wchar_t));
        free(wv);

        int replaced = 0;
        for (size_t j = 0; j < len; ++j) {
            if (_wcsicmp(list[j].key, wk) == 0) {
                free(list[j].entry);
                list[j].entry = full;
                free(wk);
                replaced = 1;
                break;
            }
        }
        if (!replaced) {
            if (len >= cap) {
                cap *= 2;
                SpWEnvEntry* nl = (SpWEnvEntry*)realloc(list, cap * sizeof(SpWEnvEntry));
                if (!nl) np_throw("SubprocessError: out of memory");
                list = nl;
            }
            list[len].key = wk;
            list[len].entry = full;
            len++;
        }
    }

    if (len > 1) {
        qsort(list, len, sizeof(SpWEnvEntry), sp_wenv_cmp);
    }

    size_t total_wchars = 2;
    for (size_t i = 0; i < len; ++i) {
        total_wchars += wcslen(list[i].entry) + 1;
    }
    wchar_t* block = (wchar_t*)calloc(total_wchars, sizeof(wchar_t));
    if (!block) np_throw("SubprocessError: out of memory");
    size_t off = 0;
    for (size_t i = 0; i < len; ++i) {
        size_t elen = wcslen(list[i].entry) + 1;
        memcpy(block + off, list[i].entry, elen * sizeof(wchar_t));
        off += elen;
        free(list[i].key);
        free(list[i].entry);
    }
    free(list);
    return block;
}

/* Exact Microsoft CommandLineToArgvW quoting rules */
static char* sp_build_win_cmdline(const NpSubprocArgv* a) {
    if (!a || a->len == 0) {
        char* empty = (char*)malloc(1);
        if (empty) empty[0] = '\0';
        return empty;
    }
    size_t cap = 64, len = 0;
    char* out = (char*)malloc(cap);
    if (!out) np_throw("SubprocessError: out of memory building cmdline");

#define SP_PUSH_CH(c) do { \
    if (len + 2 > cap) { \
        cap *= 2; \
        char* nb = (char*)realloc(out, cap); \
        if (!nb) { free(out); np_throw("SubprocessError: out of memory"); } \
        out = nb; \
    } \
    out[len++] = (c); \
} while (0)

    for (size_t i = 0; i < a->len; ++i) {
        if (i > 0) SP_PUSH_CH(' ');
        const char* arg = a->items[i] ? a->items[i] : "";
        int need_quote = (arg[0] == '\0');
        for (const char* p = arg; *p && !need_quote; ++p) {
            if (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\v' || *p == '"') {
                need_quote = 1;
            }
        }
        if (!need_quote) {
            for (const char* p = arg; *p; ++p) SP_PUSH_CH(*p);
            continue;
        }
        SP_PUSH_CH('"');
        size_t bs = 0;
        for (const char* p = arg; *p; ++p) {
            if (*p == '\\') {
                bs++;
            } else if (*p == '"') {
                for (size_t k = 0; k < bs * 2 + 1; ++k) SP_PUSH_CH('\\');
                SP_PUSH_CH('"');
                bs = 0;
            } else {
                for (size_t k = 0; k < bs; ++k) SP_PUSH_CH('\\');
                bs = 0;
                SP_PUSH_CH(*p);
            }
        }
        for (size_t k = 0; k < bs * 2; ++k) SP_PUSH_CH('\\');
        SP_PUSH_CH('"');
    }
    out[len] = '\0';
#undef SP_PUSH_CH
    return out;
}

typedef struct SpPipeReader {
    HANDLE pipe;
    char* buf;
    size_t len;
    size_t cap;
    volatile LONG refs;
} SpPipeReader;

static void sp_reader_release(SpPipeReader* r) {
    if (!r) return;
    if (InterlockedDecrement(&r->refs) == 0) {
        free(r->buf);
        free(r);
    }
}

static unsigned __stdcall sp_reader_thread(void* arg) {
    SpPipeReader* r = (SpPipeReader*)arg;
    char tmp[4096];
    DWORD got = 0;
    while (ReadFile(r->pipe, tmp, sizeof(tmp), &got, NULL) && got > 0) {
        if (r->len + got + 1 > r->cap) {
            size_t nc = r->cap ? r->cap * 2 : 4096;
            while (nc < r->len + got + 1) nc *= 2;
            char* nb = (char*)realloc(r->buf, nc);
            if (!nb) break;
            r->buf = nb;
            r->cap = nc;
        }
        memcpy(r->buf + r->len, tmp, got);
        r->len += got;
    }
    if (r->buf) r->buf[r->len] = '\0';
    sp_reader_release(r);
    return 0;
}

typedef struct SpPipeWriter {
    HANDLE pipe;
    char* data;
    size_t len;
    volatile LONG refs;
} SpPipeWriter;

static void sp_writer_release(SpPipeWriter* w) {
    if (!w) return;
    if (InterlockedDecrement(&w->refs) == 0) {
        if (w->pipe) CloseHandle(w->pipe);
        free(w->data);
        free(w);
    }
}

static unsigned __stdcall sp_writer_thread(void* arg) {
    SpPipeWriter* w = (SpPipeWriter*)arg;
    size_t off = 0;
    while (off < w->len) {
        size_t rem = w->len - off;
        DWORD chunk = (rem > 65536) ? 65536 : (DWORD)rem;
        DWORD written = 0;
        if (!WriteFile(w->pipe, w->data + off, chunk, &written, NULL) || written == 0) {
            break;
        }
        off += (size_t)written;
    }
    CloseHandle(w->pipe);
    w->pipe = NULL;
    sp_writer_release(w);
    return 0;
}

void* np_subproc_run_cmd_bytes(const char* cmdline, const char* cwd, const void* in_ptr, int64_t in_len, int64_t timeout_ms, void* eh) {
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;

    HANDLE out_r = NULL, out_w = NULL;
    HANDLE err_r = NULL, err_w = NULL;
    HANDLE in_r = NULL, in_w = NULL;
    if (!CreatePipe(&out_r, &out_w, &sa, 0) ||
        !CreatePipe(&err_r, &err_w, &sa, 0) ||
        !CreatePipe(&in_r, &in_w, &sa, 0)) {
        DWORD err = GetLastError();
        if (out_r) CloseHandle(out_r);
        if (out_w) CloseHandle(out_w);
        if (err_r) CloseHandle(err_r);
        if (err_w) CloseHandle(err_w);
        if (in_r) CloseHandle(in_r);
        if (in_w) CloseHandle(in_w);
        np_throwf("SubprocessError: failed to create pipes (err=%lu)", (unsigned long)err);
    }
    SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(err_r, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = out_w;
    si.hStdError = err_w;
    si.hStdInput = in_r;

    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));

    wchar_t* wcmd = sp_u8_to_w(cmdline ? cmdline : "");
    wchar_t* wcwd = (cwd && cwd[0]) ? sp_u8_to_w(cwd) : NULL;
    wchar_t* wenv = sp_build_win_env_block((const NpSubprocEnv*)eh);
    DWORD flags = CREATE_NO_WINDOW | CREATE_SUSPENDED | (wenv ? CREATE_UNICODE_ENVIRONMENT : 0);

    BOOL ok = CreateProcessW(NULL, wcmd, NULL, NULL, TRUE, flags, wenv, wcwd, &si, &pi);
    DWORD proc_err = ok ? 0 : GetLastError();
    free(wcmd);
    if (wcwd) free(wcwd);
    if (wenv) free(wenv);

    CloseHandle(out_w);
    CloseHandle(err_w);
    CloseHandle(in_r);

    if (!ok) {
        CloseHandle(out_r);
        CloseHandle(err_r);
        CloseHandle(in_w);
        np_throwf("SubprocessError: failed to start child process (err=%lu)", (unsigned long)proc_err);
    }
    HANDLE job = sp_create_kill_job();
    if (job && !AssignProcessToJobObject(job, pi.hProcess)) {
        CloseHandle(job);
        job = NULL;
    }
    ResumeThread(pi.hThread);

    HANDLE t_in = NULL;
    SpPipeWriter* wr = NULL;
    if (in_ptr && in_len > 0) {
        size_t sz = (size_t)in_len;
        wr = (SpPipeWriter*)calloc(1, sizeof(SpPipeWriter));
        if (wr) {
            wr->data = (char*)malloc(sz);
            if (wr->data) {
                memcpy(wr->data, in_ptr, sz);
                wr->len = sz;
                wr->pipe = in_w;
                wr->refs = 2;
                t_in = (HANDLE)_beginthreadex(NULL, 0, sp_writer_thread, wr, 0, NULL);
                if (!t_in) {
                    CloseHandle(in_w);
                    wr->pipe = NULL;
                    sp_writer_release(wr);
                    wr = NULL;
                }
            } else {
                free(wr);
                wr = NULL;
                CloseHandle(in_w);
            }
        } else {
            CloseHandle(in_w);
        }
    } else {
        CloseHandle(in_w);
    }

    SpPipeReader* rout = (SpPipeReader*)calloc(1, sizeof(SpPipeReader));
    SpPipeReader* rerr = (SpPipeReader*)calloc(1, sizeof(SpPipeReader));
    rout->pipe = out_r; rout->refs = 2;
    rerr->pipe = err_r; rerr->refs = 2;
    HANDLE t1 = (HANDLE)_beginthreadex(NULL, 0, sp_reader_thread, rout, 0, NULL);
    if (!t1) sp_reader_release(rout);
    HANDLE t2 = (HANDLE)_beginthreadex(NULL, 0, sp_reader_thread, rerr, 0, NULL);
    if (!t2) sp_reader_release(rerr);

    DWORD wait_ms = sp_clamp_timeout(timeout_ms);
    DWORD wres = WaitForSingleObject(pi.hProcess, wait_ms);
    int timed_out = (wres == WAIT_TIMEOUT);
    if (timed_out) {
        if (job) TerminateJobObject(job, 1);
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 2000);
    }
    DWORD exit_code = 0;
    GetExitCodeProcess(pi.hProcess, &exit_code);

    if (t_in) {
        if (WaitForSingleObject(t_in, 1000) == WAIT_TIMEOUT) {
            CancelSynchronousIo(t_in);
            WaitForSingleObject(t_in, 1000);
        }
        CloseHandle(t_in);
        sp_writer_release(wr);
    }
    if (t1) {
        if (WaitForSingleObject(t1, 2000) == WAIT_TIMEOUT) {
            CancelSynchronousIo(t1);
            WaitForSingleObject(t1, 500);
        }
        CloseHandle(t1);
    }
    if (t2) {
        if (WaitForSingleObject(t2, 2000) == WAIT_TIMEOUT) {
            CancelSynchronousIo(t2);
            WaitForSingleObject(t2, 500);
        }
        CloseHandle(t2);
    }

    CloseHandle(out_r);
    CloseHandle(err_r);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (job) CloseHandle(job);

    if (timed_out) {
        sp_reader_release(rout);
        sp_reader_release(rerr);
        np_throw("TimeoutError: subprocess timed out");
        return NULL;
    }

    NpSubprocResult* res = (NpSubprocResult*)calloc(1, sizeof(NpSubprocResult));
    res->returncode = (int64_t)(int32_t)exit_code;
    if (rout->buf) {
        res->stdout_data = rout->buf;
        res->stdout_len = rout->len;
        rout->buf = NULL;
    }
    if (rerr->buf) {
        res->stderr_data = rerr->buf;
        res->stderr_len = rerr->len;
        rerr->buf = NULL;
    }
    sp_reader_release(rout);
    sp_reader_release(rerr);
    return res;
}

void* np_subproc_run_cmd_ex(const char* cmdline, const char* cwd, const char* input_text, int64_t timeout_ms, void* eh) {
    size_t len = (input_text && input_text[0]) ? strlen(input_text) : 0;
    return np_subproc_run_cmd_bytes(cmdline, cwd, input_text, (int64_t)len, timeout_ms, eh);
}

void* np_subproc_run_cmd(const char* cmdline, const char* cwd, const char* input_text, int64_t timeout_ms) {
    return np_subproc_run_cmd_ex(cmdline, cwd, input_text, timeout_ms, NULL);
}

void* np_subproc_run_argv_bytes(void* ah, const char* cwd, const void* in_ptr, int64_t in_len, int64_t timeout_ms, void* eh) {
    char* cmdline = sp_build_win_cmdline((const NpSubprocArgv*)ah);
    void* res = np_subproc_run_cmd_bytes(cmdline, cwd, in_ptr, in_len, timeout_ms, eh);
    free(cmdline);
    return res;
}

void* np_subproc_run_argv_ex(void* ah, const char* cwd, const char* input_text, int64_t timeout_ms, void* eh) {
    size_t len = (input_text && input_text[0]) ? strlen(input_text) : 0;
    return np_subproc_run_argv_bytes(ah, cwd, input_text, (int64_t)len, timeout_ms, eh);
}

int64_t np_subproc_call_cmd(const char* cmdline, const char* cwd, int64_t timeout_ms, void* eh) {
    STARTUPINFOW si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));

    wchar_t* wcmd = sp_u8_to_w(cmdline ? cmdline : "");
    wchar_t* wcwd = (cwd && cwd[0]) ? sp_u8_to_w(cwd) : NULL;
    wchar_t* wenv = sp_build_win_env_block((const NpSubprocEnv*)eh);
    DWORD flags = CREATE_SUSPENDED | (wenv ? CREATE_UNICODE_ENVIRONMENT : 0);

    BOOL ok = CreateProcessW(NULL, wcmd, NULL, NULL, TRUE, flags, wenv, wcwd, &si, &pi);
    DWORD proc_err = ok ? 0 : GetLastError();
    free(wcmd);
    if (wcwd) free(wcwd);
    if (wenv) free(wenv);
    if (!ok) {
        np_throwf("SubprocessError: failed to start child process (err=%lu)", (unsigned long)proc_err);
    }
    HANDLE job = sp_create_kill_job();
    if (job && !AssignProcessToJobObject(job, pi.hProcess)) {
        CloseHandle(job);
        job = NULL;
    }
    ResumeThread(pi.hThread);

    DWORD wait_ms = sp_clamp_timeout(timeout_ms);
    DWORD wres = WaitForSingleObject(pi.hProcess, wait_ms);
    if (wres == WAIT_TIMEOUT) {
        if (job) TerminateJobObject(job, 1);
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 2000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        if (job) CloseHandle(job);
        np_throw("TimeoutError: subprocess timed out");
        return -1;
    }
    DWORD exit_code = 0;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (job) CloseHandle(job);
    return (int64_t)(int32_t)exit_code;
}

int64_t np_subproc_call_argv(void* ah, const char* cwd, int64_t timeout_ms, void* eh) {
    char* cmdline = sp_build_win_cmdline((const NpSubprocArgv*)ah);
    int64_t code = np_subproc_call_cmd(cmdline, cwd, timeout_ms, eh);
    free(cmdline);
    return code;
}

void* np_subproc_run_argv(void* ah, const char* cwd, const char* input_text, int64_t timeout_ms) {
    return np_subproc_run_argv_ex(ah, cwd, input_text, timeout_ms, NULL);
}

/* ---- Popen (async background child process, GC-finalized) ---- */
typedef struct NpPopen {
    HANDLE proc;
    HANDLE job;
    HANDLE in_w;
    HANDLE out_r;
    HANDLE err_r;
    DWORD pid;
    int exited;
    int closed;
    int64_t exit_code;
} NpPopen;

static void np_subproc_popen_close_handles(NpPopen* p) {
    if (!p) return;
    if (p->in_w) { CloseHandle(p->in_w); p->in_w = NULL; }
    if (p->out_r) { CloseHandle(p->out_r); p->out_r = NULL; }
    if (p->err_r) { CloseHandle(p->err_r); p->err_r = NULL; }
    if (p->proc) { CloseHandle(p->proc); p->proc = NULL; }
    if (p->job) { CloseHandle(p->job); p->job = NULL; }
    p->closed = 1;
}

static void np_subproc_popen_finalize(void* payload) {
    np_subproc_popen_close_handles((NpPopen*)payload);
}

void* np_subproc_spawn_ex(const char* cmdline, const char* cwd, void* eh, int8_t merge_stderr) {
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;

    HANDLE out_r = NULL, out_w = NULL;
    HANDLE err_r = NULL, err_w = NULL;
    HANDLE in_r = NULL, in_w = NULL;
    if (!CreatePipe(&out_r, &out_w, &sa, 0) || !CreatePipe(&in_r, &in_w, &sa, 0) ||
        (!merge_stderr && !CreatePipe(&err_r, &err_w, &sa, 0))) {
        DWORD err = GetLastError();
        if (out_r) CloseHandle(out_r);
        if (out_w) CloseHandle(out_w);
        if (err_r) CloseHandle(err_r);
        if (err_w) CloseHandle(err_w);
        if (in_r) CloseHandle(in_r);
        if (in_w) CloseHandle(in_w);
        np_throwf("SubprocessError: failed to create pipes (err=%lu)", (unsigned long)err);
    }
    SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
    if (err_r) SetHandleInformation(err_r, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = out_w;
    si.hStdError = merge_stderr ? out_w : err_w;
    si.hStdInput = in_r;

    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));
    wchar_t* wcmd = sp_u8_to_w(cmdline ? cmdline : "");
    wchar_t* wcwd = (cwd && cwd[0]) ? sp_u8_to_w(cwd) : NULL;
    wchar_t* wenv = sp_build_win_env_block((const NpSubprocEnv*)eh);
    DWORD flags = CREATE_NO_WINDOW | CREATE_SUSPENDED | (wenv ? CREATE_UNICODE_ENVIRONMENT : 0);

    BOOL ok = CreateProcessW(NULL, wcmd, NULL, NULL, TRUE, flags, wenv, wcwd, &si, &pi);
    DWORD proc_err = ok ? 0 : GetLastError();
    free(wcmd);
    if (wcwd) free(wcwd);
    if (wenv) free(wenv);
    CloseHandle(out_w);
    CloseHandle(in_r);
    if (err_w) CloseHandle(err_w);
    if (!ok) {
        CloseHandle(out_r);
        CloseHandle(in_w);
        if (err_r) CloseHandle(err_r);
        np_throwf("SubprocessError: failed to spawn child process (err=%lu)", (unsigned long)proc_err);
    }
    HANDLE job = sp_create_kill_job();
    if (job && !AssignProcessToJobObject(job, pi.hProcess)) {
        CloseHandle(job);
        job = NULL;
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    NpPopen* p = (NpPopen*)np_alloc_finalizable((int64_t)sizeof(NpPopen), np_subproc_popen_finalize);
    memset(p, 0, sizeof(NpPopen));
    p->proc = pi.hProcess;
    p->job = job;
    p->in_w = in_w;
    p->out_r = out_r;
    p->err_r = err_r;
    p->pid = pi.dwProcessId;
    return p;
}

void* np_subproc_spawn(const char* cmdline, const char* cwd) {
    return np_subproc_spawn_ex(cmdline, cwd, NULL, 1);
}

void* np_subproc_spawn_argv_ex(void* ah, const char* cwd, void* eh, int8_t merge_stderr) {
    char* cmdline = sp_build_win_cmdline((const NpSubprocArgv*)ah);
    void* p = np_subproc_spawn_ex(cmdline, cwd, eh, merge_stderr);
    free(cmdline);
    return p;
}

void* np_subproc_spawn_argv(void* ah, const char* cwd) {
    return np_subproc_spawn_argv_ex(ah, cwd, NULL, 1);
}

int64_t np_subproc_pid(void* ph) { return ph ? (int64_t)((NpPopen*)ph)->pid : -1; }

int64_t np_subproc_poll(void* ph) {
    if (!ph) return -1;
    NpPopen* p = (NpPopen*)ph;
    if (p->exited || p->closed) return p->exit_code;
    DWORD w = WaitForSingleObject(p->proc, 0);
    if (w == WAIT_TIMEOUT) return -999999;
    DWORD code = 0;
    GetExitCodeProcess(p->proc, &code);
    p->exit_code = (int64_t)(int32_t)code;
    p->exited = 1;
    return p->exit_code;
}

int64_t np_subproc_wait(void* ph, int64_t timeout_ms) {
    if (!ph) return -1;
    NpPopen* p = (NpPopen*)ph;
    if (p->exited) {
        np_subproc_popen_close_handles(p);
        return p->exit_code;
    }
    if (p->closed) return p->exit_code;
    DWORD wait_ms = sp_clamp_timeout(timeout_ms);
    DWORD w = WaitForSingleObject(p->proc, wait_ms);
    if (w == WAIT_TIMEOUT) {
        np_throw("TimeoutError: subprocess wait timed out");
        return -1;
    }
    DWORD code = 0;
    GetExitCodeProcess(p->proc, &code);
    p->exit_code = (int64_t)(int32_t)code;
    p->exited = 1;
    np_subproc_popen_close_handles(p);
    return p->exit_code;
}

void np_subproc_kill(void* ph) {
    if (!ph) return;
    NpPopen* p = (NpPopen*)ph;
    if (!p->closed && p->proc) {
        if (!p->exited) {
            TerminateProcess(p->proc, 1);
            WaitForSingleObject(p->proc, 2000);
            DWORD code = 1;
            if (GetExitCodeProcess(p->proc, &code)) {
                p->exit_code = (int64_t)(int32_t)code;
            } else {
                p->exit_code = 1;
            }
            p->exited = 1;
        }
        np_subproc_popen_close_handles(p);
    }
}

void np_subproc_close_stdin(void* ph) {
    if (!ph) return;
    NpPopen* p = (NpPopen*)ph;
    if (p->in_w) {
        CloseHandle(p->in_w);
        p->in_w = NULL;
    }
}

void np_subproc_close(void* ph) {
    np_subproc_popen_close_handles((NpPopen*)ph);
}

int64_t np_subproc_write_bytes(void* ph, const void* src, int64_t nbytes) {
    if (!ph || !src || nbytes <= 0) return nbytes == 0 ? 0 : -1;
    NpPopen* p = (NpPopen*)ph;
    if (p->closed || !p->in_w) return -1;
    const char* data = (const char*)src;
    size_t len = (size_t)nbytes;
    size_t off = 0;
    while (off < len) {
        DWORD chunk = (len - off > 65536) ? 65536 : (DWORD)(len - off);
        DWORD written = 0;
        if (!WriteFile(p->in_w, data + off, chunk, &written, NULL) || written == 0) {
            return off > 0 ? (int64_t)off : -1;
        }
        off += (size_t)written;
    }
    return (int64_t)off;
}

int64_t np_subproc_write(void* ph, const char* text) {
    if (!ph || !text) return -1;
    return np_subproc_write_bytes(ph, text, (int64_t)strlen(text));
}

static int64_t sp_win_read_pipe_into(HANDLE h, void* dst, int64_t cap) {
    if (!h || !dst || cap <= 0) return 0;
    DWORD avail = 0;
    if (!PeekNamedPipe(h, NULL, 0, NULL, &avail, NULL) || avail == 0) {
        return 0;
    }
    DWORD want = ((int64_t)avail > cap) ? (DWORD)cap : avail;
    DWORD got = 0;
    if (!ReadFile(h, dst, want, &got, NULL) || got == 0) {
        return 0;
    }
    return (int64_t)got;
}

int64_t np_subproc_read_bytes_into(void* ph, void* dst, int64_t cap) {
    if (!ph) return 0;
    return sp_win_read_pipe_into(((NpPopen*)ph)->out_r, dst, cap);
}

int64_t np_subproc_read_stderr_bytes_into(void* ph, void* dst, int64_t cap) {
    if (!ph) return 0;
    return sp_win_read_pipe_into(((NpPopen*)ph)->err_r, dst, cap);
}

char* np_subproc_read_available(void* ph) {
    if (!ph) return sp_strdup_gc("", 0);
    NpPopen* p = (NpPopen*)ph;
    if (!p->out_r) return sp_strdup_gc("", 0);
    DWORD avail = 0;
    if (!PeekNamedPipe(p->out_r, NULL, 0, NULL, &avail, NULL) || avail == 0) {
        return sp_strdup_gc("", 0);
    }
    char* buf = (char*)malloc((size_t)avail + 1);
    if (!buf) return sp_strdup_gc("", 0);
    DWORD got = 0;
    if (!ReadFile(p->out_r, buf, avail, &got, NULL) || got == 0) {
        free(buf);
        return sp_strdup_gc("", 0);
    }
    char* res = sp_strdup_gc(buf, (size_t)got);
    free(buf);
    return res;
}

char* np_subproc_read_stderr_available(void* ph) {
    if (!ph) return sp_strdup_gc("", 0);
    NpPopen* p = (NpPopen*)ph;
    if (!p->err_r) return sp_strdup_gc("", 0);
    DWORD avail = 0;
    if (!PeekNamedPipe(p->err_r, NULL, 0, NULL, &avail, NULL) || avail == 0) {
        return sp_strdup_gc("", 0);
    }
    char* buf = (char*)malloc((size_t)avail + 1);
    if (!buf) return sp_strdup_gc("", 0);
    DWORD got = 0;
    if (!ReadFile(p->err_r, buf, avail, &got, NULL) || got == 0) {
        free(buf);
        return sp_strdup_gc("", 0);
    }
    char* res = sp_strdup_gc(buf, (size_t)got);
    free(buf);
    return res;
}

void np_subproc_terminate(void* ph) {
    if (!ph) return;
    NpPopen* p = (NpPopen*)ph;
    if (!p->closed && !p->exited && p->proc) {
        TerminateProcess(p->proc, 1);
    }
}

void np_subproc_kill_tree(void* ph) {
    if (!ph) return;
    NpPopen* p = (NpPopen*)ph;
    if (!p->closed) {
        if (!p->exited) {
            if (p->job) {
                TerminateJobObject(p->job, 1);
            } else if (p->proc) {
                TerminateProcess(p->proc, 1);
            }
            if (p->proc) WaitForSingleObject(p->proc, 2000);
            p->exit_code = 1;
            p->exited = 1;
        }
        np_subproc_popen_close_handles(p);
    }
}

void* np_subproc_pipe_run(void* plh, const char* cwd, const char* input_text, int64_t timeout_ms, void* eh) {
    NpSubprocPipeline* pl = (NpSubprocPipeline*)plh;
    if (!pl || pl->len == 0) {
        np_throw("SubprocessError: empty pipeline");
    }
    if (pl->len == 1) {
        return np_subproc_run_argv_ex(pl->stages[0], cwd, input_text, timeout_ms, eh);
    }
    size_t n = pl->len;
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;

    HANDLE in_r = NULL, in_w = NULL;
    HANDLE out_r = NULL, out_w = NULL;
    HANDLE err_r = NULL, err_w = NULL;
    if (!CreatePipe(&in_r, &in_w, &sa, 0) ||
        !CreatePipe(&out_r, &out_w, &sa, 0) ||
        !CreatePipe(&err_r, &err_w, &sa, 0)) {
        if (in_r) CloseHandle(in_r); if (in_w) CloseHandle(in_w);
        if (out_r) CloseHandle(out_r); if (out_w) CloseHandle(out_w);
        if (err_r) CloseHandle(err_r); if (err_w) CloseHandle(err_w);
        np_throw("SubprocessError: failed to create pipeline pipes");
    }
    SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(err_r, HANDLE_FLAG_INHERIT, 0);

    HANDLE* mid_r = (HANDLE*)calloc(n - 1, sizeof(HANDLE));
    HANDLE* mid_w = (HANDLE*)calloc(n - 1, sizeof(HANDLE));
    for (size_t i = 0; i < n - 1; ++i) {
        if (!CreatePipe(&mid_r[i], &mid_w[i], &sa, 0)) {
            for (size_t j = 0; j <= i; ++j) {
                if (mid_r[j]) CloseHandle(mid_r[j]);
                if (mid_w[j]) CloseHandle(mid_w[j]);
            }
            free(mid_r); free(mid_w);
            CloseHandle(in_r); CloseHandle(in_w);
            CloseHandle(out_r); CloseHandle(out_w);
            CloseHandle(err_r); CloseHandle(err_w);
            np_throw("SubprocessError: failed to create inter-stage pipe");
        }
        SetHandleInformation(mid_r[i], HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(mid_w[i], HANDLE_FLAG_INHERIT, 0);
    }

    HANDLE job = sp_create_kill_job();
    HANDLE* procs = (HANDLE*)calloc(n, sizeof(HANDLE));
    HANDLE* threads = (HANDLE*)calloc(n, sizeof(HANDLE));
    wchar_t* wcwd = (cwd && cwd[0]) ? sp_u8_to_w(cwd) : NULL;
    wchar_t* wenv = sp_build_win_env_block((const NpSubprocEnv*)eh);
    DWORD flags = CREATE_NO_WINDOW | CREATE_SUSPENDED | (wenv ? CREATE_UNICODE_ENVIRONMENT : 0);

    size_t spawned = 0;
    DWORD spawn_err = 0;
    for (size_t i = 0; i < n; ++i) {
        STARTUPINFOW si;
        memset(&si, 0, sizeof(si));
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = (i == 0) ? in_r : mid_r[i - 1];
        si.hStdOutput = (i == n - 1) ? out_w : mid_w[i];
        si.hStdError = err_w;
        if (i > 0) SetHandleInformation(mid_r[i - 1], HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
        if (i < n - 1) SetHandleInformation(mid_w[i], HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);

        PROCESS_INFORMATION pi;
        memset(&pi, 0, sizeof(pi));
        char* cmdline = sp_build_win_cmdline(pl->stages[i]);
        wchar_t* wcmd = sp_u8_to_w(cmdline);
        free(cmdline);
        BOOL ok = CreateProcessW(NULL, wcmd, NULL, NULL, TRUE, flags, wenv, wcwd, &si, &pi);
        free(wcmd);
        if (i > 0) SetHandleInformation(mid_r[i - 1], HANDLE_FLAG_INHERIT, 0);
        if (i < n - 1) SetHandleInformation(mid_w[i], HANDLE_FLAG_INHERIT, 0);
        if (!ok) {
            spawn_err = GetLastError();
            break;
        }
        if (job && !AssignProcessToJobObject(job, pi.hProcess)) {
            CloseHandle(job);
            job = NULL;
        }
        procs[i] = pi.hProcess;
        threads[i] = pi.hThread;
        spawned++;
    }
    if (wcwd) free(wcwd);
    if (wenv) free(wenv);

    CloseHandle(in_r);
    CloseHandle(out_w);
    CloseHandle(err_w);
    for (size_t i = 0; i < n - 1; ++i) {
        CloseHandle(mid_r[i]);
        CloseHandle(mid_w[i]);
    }
    free(mid_r); free(mid_w);

    if (spawned < n) {
        if (job) TerminateJobObject(job, 1);
        for (size_t i = 0; i < spawned; ++i) {
            TerminateProcess(procs[i], 1);
            ResumeThread(threads[i]);
            CloseHandle(threads[i]);
            CloseHandle(procs[i]);
        }
        free(procs); free(threads);
        if (job) CloseHandle(job);
        CloseHandle(in_w); CloseHandle(out_r); CloseHandle(err_r);
        np_throwf("SubprocessError: failed to start pipeline stage (err=%lu)", (unsigned long)spawn_err);
    }

    for (size_t i = 0; i < n; ++i) {
        ResumeThread(threads[i]);
        CloseHandle(threads[i]);
    }
    free(threads);

    HANDLE t_in = NULL;
    SpPipeWriter* wr = NULL;
    if (input_text && input_text[0]) {
        size_t in_len = strlen(input_text);
        wr = (SpPipeWriter*)calloc(1, sizeof(SpPipeWriter));
        wr->data = (char*)malloc(in_len);
        memcpy(wr->data, input_text, in_len);
        wr->len = in_len;
        wr->pipe = in_w;
        wr->refs = 2;
        t_in = (HANDLE)_beginthreadex(NULL, 0, sp_writer_thread, wr, 0, NULL);
        if (!t_in) {
            CloseHandle(in_w);
            wr->pipe = NULL;
            sp_writer_release(wr);
            wr = NULL;
        }
    } else {
        CloseHandle(in_w);
    }

    SpPipeReader* rout = (SpPipeReader*)calloc(1, sizeof(SpPipeReader));
    SpPipeReader* rerr = (SpPipeReader*)calloc(1, sizeof(SpPipeReader));
    rout->pipe = out_r; rout->refs = 2;
    rerr->pipe = err_r; rerr->refs = 2;
    HANDLE t1 = (HANDLE)_beginthreadex(NULL, 0, sp_reader_thread, rout, 0, NULL);
    if (!t1) sp_reader_release(rout);
    HANDLE t2 = (HANDLE)_beginthreadex(NULL, 0, sp_reader_thread, rerr, 0, NULL);
    if (!t2) sp_reader_release(rerr);

    ULONGLONG deadline = (timeout_ms > 0) ? (GetTickCount64() + (ULONGLONG)timeout_ms) : 0;
    int timed_out = 0;
    for (size_t i = 0; i < n; ++i) {
        DWORD wms = INFINITE;
        if (deadline > 0) {
            ULONGLONG now = GetTickCount64();
            if (now >= deadline) { timed_out = 1; break; }
            wms = sp_clamp_timeout((int64_t)(deadline - now));
        }
        if (WaitForSingleObject(procs[i], wms) == WAIT_TIMEOUT) {
            timed_out = 1;
            break;
        }
    }
    if (timed_out) {
        if (job) TerminateJobObject(job, 1);
        for (size_t i = 0; i < n; ++i) TerminateProcess(procs[i], 1);
        for (size_t i = 0; i < n; ++i) WaitForSingleObject(procs[i], 2000);
    }

    DWORD last_code = 0;
    GetExitCodeProcess(procs[n - 1], &last_code);
    for (size_t i = 0; i < n; ++i) CloseHandle(procs[i]);
    free(procs);
    if (job) CloseHandle(job);

    if (t_in) {
        if (WaitForSingleObject(t_in, 1000) == WAIT_TIMEOUT) {
            CancelSynchronousIo(t_in);
            WaitForSingleObject(t_in, 1000);
        }
        CloseHandle(t_in);
        sp_writer_release(wr);
    }
    if (t1) {
        if (WaitForSingleObject(t1, 2000) == WAIT_TIMEOUT) { CancelSynchronousIo(t1); WaitForSingleObject(t1, 500); }
        CloseHandle(t1);
    }
    if (t2) {
        if (WaitForSingleObject(t2, 2000) == WAIT_TIMEOUT) { CancelSynchronousIo(t2); WaitForSingleObject(t2, 500); }
        CloseHandle(t2);
    }
    CloseHandle(out_r);
    CloseHandle(err_r);

    if (timed_out) {
        sp_reader_release(rout);
        sp_reader_release(rerr);
        np_throw("TimeoutError: subprocess pipeline timed out");
        return NULL;
    }

    NpSubprocResult* res = (NpSubprocResult*)calloc(1, sizeof(NpSubprocResult));
    res->returncode = (int64_t)(int32_t)last_code;
    if (rout->buf) { res->stdout_data = rout->buf; res->stdout_len = rout->len; rout->buf = NULL; }
    if (rerr->buf) { res->stderr_data = rerr->buf; res->stderr_len = rerr->len; rerr->buf = NULL; }
    sp_reader_release(rout);
    sp_reader_release(rerr);
    return res;
}

int8_t np_subproc_is_executable(const char* path) {
    if (!path || !*path) return 0;
    wchar_t* wp = sp_u8_to_w(path);
    DWORD attrs = GetFileAttributesW(wp);
    free(wp);
    if (attrs == INVALID_FILE_ATTRIBUTES) return 0;
    if (attrs & FILE_ATTRIBUTE_DIRECTORY) return 0;
    return 1;
}

#else
/* =========================================================================
 * POSIX backend: fork + execvp/execve + non-blocking poll() + GC-finalized Popen
 * ========================================================================= */
#include <poll.h>
#include <sys/stat.h>
#include <sys/wait.h>

extern char** environ;

static char** sp_build_posix_envp(const NpSubprocEnv* env) {
    if (!env || (!env->clear_env && env->len == 0)) return NULL;
    size_t cap = 32, len = 0;
    char** out = (char**)calloc(cap, sizeof(char*));
    if (!out) np_throw("SubprocessError: out of memory building envp");

    if (!env->clear_env && environ) {
        for (char** p = environ; *p; ++p) {
            if (len + 2 > cap) {
                cap *= 2;
                char** no = (char**)realloc(out, cap * sizeof(char*));
                if (!no) np_throw("SubprocessError: out of memory");
                out = no;
            }
            out[len++] = strdup(*p);
        }
    }
    for (size_t i = 0; i < env->len; ++i) {
        size_t klen = strlen(env->keys[i]);
        size_t vlen = strlen(env->vals[i]);
        char* entry = (char*)malloc(klen + 1 + vlen + 1);
        memcpy(entry, env->keys[i], klen);
        entry[klen] = '=';
        memcpy(entry + klen + 1, env->vals[i], vlen + 1);
        int replaced = 0;
        for (size_t j = 0; j < len; ++j) {
            if (strncmp(out[j], env->keys[i], klen) == 0 && out[j][klen] == '=') {
                free(out[j]);
                out[j] = entry;
                replaced = 1;
                break;
            }
        }
        if (!replaced) {
            if (len + 2 > cap) {
                cap *= 2;
                char** no = (char**)realloc(out, cap * sizeof(char*));
                if (!no) np_throw("SubprocessError: out of memory");
                out = no;
            }
            out[len++] = entry;
        }
    }
    out[len] = NULL;
    return out;
}

static void sp_free_posix_envp(char** envp) {
    if (!envp) return;
    for (size_t i = 0; envp[i]; ++i) free(envp[i]);
    free(envp);
}

static void sp_exec_with_env(char* const* argv, char* const* envp) {
    if (!envp) {
        execvp(argv[0], argv);
        _exit(127);
    }
    if (strchr(argv[0], '/') != NULL) {
        execve(argv[0], argv, envp);
        _exit(127);
    }
    const char* path_val = NULL;
    for (size_t i = 0; envp[i]; ++i) {
        if (strncmp(envp[i], "PATH=", 5) == 0) { path_val = envp[i] + 5; break; }
    }
    if (!path_val) path_val = getenv("PATH");
    if (!path_val || !*path_val) path_val = "/usr/bin:/bin";

    size_t cmd_len = strlen(argv[0]);
    const char* p = path_val;
    while (*p) {
        const char* colon = strchr(p, ':');
        size_t dlen = colon ? (size_t)(colon - p) : strlen(p);
        if (dlen > 0) {
            char* cand = (char*)malloc(dlen + 1 + cmd_len + 1);
            if (cand) {
                memcpy(cand, p, dlen);
                cand[dlen] = '/';
                memcpy(cand + dlen + 1, argv[0], cmd_len + 1);
                execve(cand, argv, envp);
                free(cand);
            }
        }
        if (!colon) break;
        p = colon + 1;
    }
    _exit(127);
}

static int64_t sp_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000LL);
}

static void sp_set_nonblock(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

static void sp_set_cloexec(int fd) {
    int flags = fcntl(fd, F_GETFD, 0);
    if (flags >= 0) fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
}

static void sp_append_buf(char** buf, size_t* len, size_t* cap, const char* src, size_t n) {
    if (*len + n + 1 > *cap) {
        size_t ncap = *cap ? (*cap * 2) : 4096;
        while (ncap < *len + n + 1) ncap *= 2;
        char* nb = (char*)realloc(*buf, ncap);
        if (!nb) np_throw("SubprocessError: out of memory growing output buffer");
        *buf = nb;
        *cap = ncap;
    }
    memcpy(*buf + *len, src, n);
    *len += n;
    (*buf)[*len] = '\0';
}

void* np_subproc_run_argv_bytes(void* ah, const char* cwd, const void* in_ptr, int64_t in_len, int64_t timeout_ms, void* eh) {
    NpSubprocArgv* a = (NpSubprocArgv*)ah;
    if (!a || a->len == 0 || !a->items || !a->items[0]) {
        np_throw("SubprocessError: empty command");
    }
    char** envp = sp_build_posix_envp((const NpSubprocEnv*)eh);
    int in_p[2] = {-1, -1}, out_p[2] = {-1, -1}, err_p[2] = {-1, -1};
    if (pipe(in_p) != 0 || pipe(out_p) != 0 || pipe(err_p) != 0) {
        sp_free_posix_envp(envp);
        for (int i = 0; i < 2; ++i) {
            if (in_p[i] >= 0) close(in_p[i]);
            if (out_p[i] >= 0) close(out_p[i]);
            if (err_p[i] >= 0) close(err_p[i]);
        }
        np_throw("SubprocessError: failed to create pipes");
    }
    sp_set_cloexec(in_p[1]);
    sp_set_cloexec(out_p[0]);
    sp_set_cloexec(err_p[0]);

    pid_t pid = fork();
    if (pid < 0) {
        sp_free_posix_envp(envp);
        close(in_p[0]); close(in_p[1]);
        close(out_p[0]); close(out_p[1]);
        close(err_p[0]); close(err_p[1]);
        np_throw("SubprocessError: fork failed");
    }
    if (pid == 0) {
        setpgid(0, 0);
        if (cwd && cwd[0]) {
            if (chdir(cwd) != 0) _exit(127);
        }
        dup2(in_p[0], STDIN_FILENO);
        dup2(out_p[1], STDOUT_FILENO);
        dup2(err_p[1], STDERR_FILENO);
        close(in_p[0]); close(in_p[1]);
        close(out_p[0]); close(out_p[1]);
        close(err_p[0]); close(err_p[1]);
        sp_exec_with_env(a->items, envp);
        _exit(127);
    }
    sp_free_posix_envp(envp);

    close(in_p[0]);
    close(out_p[1]);
    close(err_p[1]);
    sp_set_nonblock(out_p[0]);
    sp_set_nonblock(err_p[0]);

    size_t len_in = (in_ptr && in_len > 0) ? (size_t)in_len : 0;
    const char* input_bytes = (const char*)in_ptr;
    size_t in_off = 0;
    int in_fd = in_p[1];
    if (len_in == 0) {
        close(in_fd);
        in_fd = -1;
    } else {
        sp_set_nonblock(in_fd);
    }
    int out_fd = out_p[0];
    int err_fd = err_p[0];

    char* out_buf = NULL; size_t out_len = 0, out_cap = 0;
    char* err_buf = NULL; size_t err_len = 0, err_cap = 0;
    int64_t deadline = (timeout_ms > 0) ? (sp_now_ms() + timeout_ms) : 0;
    int timed_out = 0;

    while (in_fd >= 0 || out_fd >= 0 || err_fd >= 0) {
        struct pollfd pfds[3];
        nfds_t nfds = 0;
        int idx_in = -1, idx_out = -1, idx_err = -1;
        if (in_fd >= 0) { idx_in = (int)nfds; pfds[nfds].fd = in_fd; pfds[nfds].events = POLLOUT; nfds++; }
        if (out_fd >= 0) { idx_out = (int)nfds; pfds[nfds].fd = out_fd; pfds[nfds].events = POLLIN; nfds++; }
        if (err_fd >= 0) { idx_err = (int)nfds; pfds[nfds].fd = err_fd; pfds[nfds].events = POLLIN; nfds++; }

        int wait_ms = -1;
        if (deadline > 0) {
            int64_t rem = deadline - sp_now_ms();
            if (rem <= 0) { timed_out = 1; break; }
            wait_ms = (rem > (int64_t)INT_MAX) ? INT_MAX : (int)rem;
        }
        int pr = poll(pfds, nfds, wait_ms);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0 && deadline > 0) {
            timed_out = 1;
            break;
        }
        if (idx_in >= 0 && (pfds[idx_in].revents & (POLLOUT | POLLERR | POLLHUP))) {
            ssize_t w = write(in_fd, input_bytes + in_off, len_in - in_off);
            if (w > 0) {
                in_off += (size_t)w;
                if (in_off >= len_in) { close(in_fd); in_fd = -1; }
            } else if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
                /* retry */
            } else {
                close(in_fd); in_fd = -1;
            }
        }
        if (idx_out >= 0 && (pfds[idx_out].revents & (POLLIN | POLLHUP | POLLERR))) {
            char tmp[4096];
            ssize_t r = read(out_fd, tmp, sizeof(tmp));
            if (r > 0) {
                sp_append_buf(&out_buf, &out_len, &out_cap, tmp, (size_t)r);
            } else if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                close(out_fd); out_fd = -1;
            }
        }
        if (idx_err >= 0 && (pfds[idx_err].revents & (POLLIN | POLLHUP | POLLERR))) {
            char tmp[4096];
            ssize_t r = read(err_fd, tmp, sizeof(tmp));
            if (r > 0) {
                sp_append_buf(&err_buf, &err_len, &err_cap, tmp, (size_t)r);
            } else if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                close(err_fd); err_fd = -1;
            }
        }
    }

    if (in_fd >= 0) close(in_fd);
    if (out_fd >= 0) close(out_fd);
    if (err_fd >= 0) close(err_fd);

    if (timed_out) {
        kill(-pid, SIGKILL);
        kill(pid, SIGKILL);
        int st = 0;
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
        free(out_buf);
        free(err_buf);
        np_throw("TimeoutError: subprocess timed out");
        return NULL;
    }

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    int64_t code = WIFEXITED(status) ? (int64_t)WEXITSTATUS(status)
                 : (WIFSIGNALED(status) ? (int64_t)(128 + WTERMSIG(status)) : -1);

    NpSubprocResult* res = (NpSubprocResult*)calloc(1, sizeof(NpSubprocResult));
    res->returncode = code;
    res->stdout_data = out_buf;
    res->stdout_len = out_len;
    res->stderr_data = err_buf;
    res->stderr_len = err_len;
    return res;
}

void* np_subproc_run_argv_ex(void* ah, const char* cwd, const char* input_text, int64_t timeout_ms, void* eh) {
    size_t len = (input_text && input_text[0]) ? strlen(input_text) : 0;
    return np_subproc_run_argv_bytes(ah, cwd, input_text, (int64_t)len, timeout_ms, eh);
}

void* np_subproc_run_argv(void* ah, const char* cwd, const char* input_text, int64_t timeout_ms) {
    return np_subproc_run_argv_ex(ah, cwd, input_text, timeout_ms, NULL);
}

void* np_subproc_run_cmd_bytes(const char* cmdline, const char* cwd, const void* in_ptr, int64_t in_len, int64_t timeout_ms, void* eh) {
    void* ah = np_subproc_argv_new();
    np_subproc_argv_push(ah, "/bin/sh");
    np_subproc_argv_push(ah, "-c");
    np_subproc_argv_push(ah, cmdline ? cmdline : "");
    void* res = np_subproc_run_argv_bytes(ah, cwd, in_ptr, in_len, timeout_ms, eh);
    np_subproc_argv_free(ah);
    return res;
}

int64_t np_subproc_call_argv(void* ah, const char* cwd, int64_t timeout_ms, void* eh) {
    NpSubprocArgv* a = (NpSubprocArgv*)ah;
    if (!a || a->len == 0 || !a->items || !a->items[0]) {
        np_throw("SubprocessError: empty command");
    }
    char** envp = sp_build_posix_envp((const NpSubprocEnv*)eh);
    pid_t pid = fork();
    if (pid < 0) {
        sp_free_posix_envp(envp);
        np_throw("SubprocessError: fork failed");
    }
    if (pid == 0) {
        setpgid(0, 0);
        if (cwd && cwd[0]) {
            if (chdir(cwd) != 0) _exit(127);
        }
        sp_exec_with_env(a->items, envp);
        _exit(127);
    }
    sp_free_posix_envp(envp);

    int status = 0;
    if (timeout_ms <= 0) {
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    } else {
        int64_t deadline = sp_now_ms() + timeout_ms;
        while (1) {
            pid_t r = waitpid(pid, &status, WNOHANG);
            if (r > 0) break;
            if (r < 0 && errno != EINTR) break;
            if (sp_now_ms() >= deadline) {
                kill(-pid, SIGKILL);
                kill(pid, SIGKILL);
                while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
                np_throw("TimeoutError: subprocess timed out");
                return -1;
            }
            struct timespec sl = {0, 5000000L};
            nanosleep(&sl, NULL);
        }
    }
    return WIFEXITED(status) ? (int64_t)WEXITSTATUS(status)
         : (WIFSIGNALED(status) ? (int64_t)(128 + WTERMSIG(status)) : -1);
}

int64_t np_subproc_call_cmd(const char* cmdline, const char* cwd, int64_t timeout_ms, void* eh) {
    void* ah = np_subproc_argv_new();
    np_subproc_argv_push(ah, "/bin/sh");
    np_subproc_argv_push(ah, "-c");
    np_subproc_argv_push(ah, cmdline ? cmdline : "");
    int64_t code = np_subproc_call_argv(ah, cwd, timeout_ms, eh);
    np_subproc_argv_free(ah);
    return code;
}

void* np_subproc_run_cmd_ex(const char* cmdline, const char* cwd, const char* input_text, int64_t timeout_ms, void* eh) {
    void* ah = np_subproc_argv_new();
    np_subproc_argv_push(ah, "/bin/sh");
    np_subproc_argv_push(ah, "-c");
    np_subproc_argv_push(ah, cmdline ? cmdline : "");
    void* res = np_subproc_run_argv_ex(ah, cwd, input_text, timeout_ms, eh);
    np_subproc_argv_free(ah);
    return res;
}

void* np_subproc_run_cmd(const char* cmdline, const char* cwd, const char* input_text, int64_t timeout_ms) {
    return np_subproc_run_cmd_ex(cmdline, cwd, input_text, timeout_ms, NULL);
}

typedef struct NpPopen {
    pid_t pid;
    int in_w;
    int out_r;
    int err_r;
    int exited;
    int closed;
    int64_t exit_code;
} NpPopen;

static void np_subproc_popen_close_handles(NpPopen* p) {
    if (!p) return;
    if (p->in_w >= 0) { close(p->in_w); p->in_w = -1; }
    if (p->out_r >= 0) { close(p->out_r); p->out_r = -1; }
    if (p->err_r >= 0) { close(p->err_r); p->err_r = -1; }
    p->closed = 1;
}

static void np_subproc_popen_finalize(void* payload) {
    np_subproc_popen_close_handles((NpPopen*)payload);
}

void* np_subproc_spawn_argv_ex(void* ah, const char* cwd, void* eh, int8_t merge_stderr) {
    NpSubprocArgv* a = (NpSubprocArgv*)ah;
    if (!a || a->len == 0 || !a->items || !a->items[0]) {
        np_throw("SubprocessError: empty command");
    }
    char** envp = sp_build_posix_envp((const NpSubprocEnv*)eh);
    int in_p[2] = {-1, -1}, out_p[2] = {-1, -1}, err_p[2] = {-1, -1};
    if (pipe(in_p) != 0 || pipe(out_p) != 0 || (!merge_stderr && pipe(err_p) != 0)) {
        sp_free_posix_envp(envp);
        for (int i = 0; i < 2; ++i) {
            if (in_p[i] >= 0) close(in_p[i]);
            if (out_p[i] >= 0) close(out_p[i]);
            if (err_p[i] >= 0) close(err_p[i]);
        }
        np_throw("SubprocessError: failed to create pipes");
    }
    sp_set_cloexec(in_p[1]);
    sp_set_cloexec(out_p[0]);
    if (err_p[0] >= 0) sp_set_cloexec(err_p[0]);

    pid_t pid = fork();
    if (pid < 0) {
        sp_free_posix_envp(envp);
        for (int i = 0; i < 2; ++i) {
            if (in_p[i] >= 0) close(in_p[i]);
            if (out_p[i] >= 0) close(out_p[i]);
            if (err_p[i] >= 0) close(err_p[i]);
        }
        np_throw("SubprocessError: fork failed");
    }
    if (pid == 0) {
        setpgid(0, 0);
        if (cwd && cwd[0]) {
            if (chdir(cwd) != 0) _exit(127);
        }
        dup2(in_p[0], STDIN_FILENO);
        dup2(out_p[1], STDOUT_FILENO);
        dup2(merge_stderr ? out_p[1] : err_p[1], STDERR_FILENO);
        close(in_p[0]); close(in_p[1]);
        close(out_p[0]); close(out_p[1]);
        if (err_p[0] >= 0) { close(err_p[0]); close(err_p[1]); }
        sp_exec_with_env(a->items, envp);
        _exit(127);
    }
    sp_free_posix_envp(envp);
    close(in_p[0]);
    close(out_p[1]);
    sp_set_nonblock(out_p[0]);
    if (err_p[1] >= 0) close(err_p[1]);
    if (err_p[0] >= 0) sp_set_nonblock(err_p[0]);

    NpPopen* p = (NpPopen*)np_alloc_finalizable((int64_t)sizeof(NpPopen), np_subproc_popen_finalize);
    p->pid = pid;
    p->in_w = in_p[1];
    p->out_r = out_p[0];
    p->err_r = err_p[0];
    p->exited = 0;
    p->closed = 0;
    p->exit_code = 0;
    return p;
}

void* np_subproc_spawn_argv(void* ah, const char* cwd) {
    return np_subproc_spawn_argv_ex(ah, cwd, NULL, 1);
}

void* np_subproc_spawn_ex(const char* cmdline, const char* cwd, void* eh, int8_t merge_stderr) {
    void* ah = np_subproc_argv_new();
    np_subproc_argv_push(ah, "/bin/sh");
    np_subproc_argv_push(ah, "-c");
    np_subproc_argv_push(ah, cmdline ? cmdline : "");
    void* p = np_subproc_spawn_argv_ex(ah, cwd, eh, merge_stderr);
    np_subproc_argv_free(ah);
    return p;
}

void* np_subproc_spawn(const char* cmdline, const char* cwd) {
    return np_subproc_spawn_ex(cmdline, cwd, NULL, 1);
}

int64_t np_subproc_pid(void* ph) { return ph ? (int64_t)((NpPopen*)ph)->pid : -1; }

int64_t np_subproc_poll(void* ph) {
    if (!ph) return -1;
    NpPopen* p = (NpPopen*)ph;
    if (p->exited || p->closed) return p->exit_code;
    int status = 0;
    pid_t r = waitpid(p->pid, &status, WNOHANG);
    if (r == 0) return -999999;
    if (r < 0) return -1;
    p->exit_code = WIFEXITED(status) ? (int64_t)WEXITSTATUS(status)
                 : (WIFSIGNALED(status) ? (int64_t)(128 + WTERMSIG(status)) : -1);
    p->exited = 1;
    return p->exit_code;
}

int64_t np_subproc_wait(void* ph, int64_t timeout_ms) {
    if (!ph) return -1;
    NpPopen* p = (NpPopen*)ph;
    if (p->exited) {
        np_subproc_popen_close_handles(p);
        return p->exit_code;
    }
    if (p->closed) return p->exit_code;
    int64_t deadline = (timeout_ms > 0) ? (sp_now_ms() + timeout_ms) : 0;
    while (1) {
        int64_t code = np_subproc_poll(ph);
        if (code != -999999) {
            np_subproc_popen_close_handles(p);
            return code;
        }
        if (deadline > 0 && sp_now_ms() >= deadline) {
            np_throw("TimeoutError: subprocess wait timed out");
            return -1;
        }
        struct timespec sl = {0, 5000000L};
        nanosleep(&sl, NULL);
    }
}

void np_subproc_kill(void* ph) {
    if (!ph) return;
    NpPopen* p = (NpPopen*)ph;
    if (!p->closed && !p->exited && p->pid > 0) {
        kill(p->pid, SIGKILL);
        int status = 0;
        while (waitpid(p->pid, &status, 0) < 0 && errno == EINTR) {}
        p->exit_code = WIFEXITED(status) ? (int64_t)WEXITSTATUS(status) : 1;
        p->exited = 1;
    }
    np_subproc_popen_close_handles(p);
}

void np_subproc_close_stdin(void* ph) {
    if (!ph) return;
    NpPopen* p = (NpPopen*)ph;
    if (p->in_w >= 0) { close(p->in_w); p->in_w = -1; }
}

void np_subproc_close(void* ph) {
    np_subproc_popen_close_handles((NpPopen*)ph);
}

int64_t np_subproc_write_bytes(void* ph, const void* src, int64_t nbytes) {
    if (!ph || !src || nbytes <= 0) return nbytes == 0 ? 0 : -1;
    NpPopen* p = (NpPopen*)ph;
    if (p->closed || p->in_w < 0) return -1;
    const char* data = (const char*)src;
    size_t len = (size_t)nbytes;
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(p->in_w, data + off, len - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            return off > 0 ? (int64_t)off : -1;
        }
        off += (size_t)w;
    }
    return (int64_t)off;
}

int64_t np_subproc_write(void* ph, const char* text) {
    if (!ph || !text) return -1;
    return np_subproc_write_bytes(ph, text, (int64_t)strlen(text));
}

int64_t np_subproc_read_bytes_into(void* ph, void* dst, int64_t cap) {
    if (!ph || !dst || cap <= 0) return 0;
    NpPopen* p = (NpPopen*)ph;
    if (p->out_r < 0) return 0;
    ssize_t r = read(p->out_r, dst, (size_t)cap);
    return r > 0 ? (int64_t)r : 0;
}

int64_t np_subproc_read_stderr_bytes_into(void* ph, void* dst, int64_t cap) {
    if (!ph || !dst || cap <= 0) return 0;
    NpPopen* p = (NpPopen*)ph;
    if (p->err_r < 0) return 0;
    ssize_t r = read(p->err_r, dst, (size_t)cap);
    return r > 0 ? (int64_t)r : 0;
}

char* np_subproc_read_available(void* ph) {
    if (!ph) return sp_strdup_gc("", 0);
    NpPopen* p = (NpPopen*)ph;
    if (p->out_r < 0) return sp_strdup_gc("", 0);
    char tmp[4096];
    ssize_t r = read(p->out_r, tmp, sizeof(tmp));
    if (r <= 0) return sp_strdup_gc("", 0);
    return sp_strdup_gc(tmp, (size_t)r);
}

char* np_subproc_read_stderr_available(void* ph) {
    if (!ph) return sp_strdup_gc("", 0);
    NpPopen* p = (NpPopen*)ph;
    if (p->err_r < 0) return sp_strdup_gc("", 0);
    char tmp[4096];
    ssize_t r = read(p->err_r, tmp, sizeof(tmp));
    if (r <= 0) return sp_strdup_gc("", 0);
    return sp_strdup_gc(tmp, (size_t)r);
}

void np_subproc_terminate(void* ph) {
    if (!ph) return;
    NpPopen* p = (NpPopen*)ph;
    if (!p->closed && !p->exited && p->pid > 0) {
        kill(p->pid, SIGTERM);
    }
}

void np_subproc_kill_tree(void* ph) {
    if (!ph) return;
    NpPopen* p = (NpPopen*)ph;
    if (!p->closed && !p->exited && p->pid > 0) {
        kill(-p->pid, SIGKILL);
        kill(p->pid, SIGKILL);
        int status = 0;
        while (waitpid(p->pid, &status, 0) < 0 && errno == EINTR) {}
        p->exit_code = WIFEXITED(status) ? (int64_t)WEXITSTATUS(status) : 1;
        p->exited = 1;
    }
    np_subproc_popen_close_handles(p);
}

void* np_subproc_pipe_run(void* plh, const char* cwd, const char* input_text, int64_t timeout_ms, void* eh) {
    NpSubprocPipeline* pl = (NpSubprocPipeline*)plh;
    if (!pl || pl->len == 0) {
        np_throw("SubprocessError: empty pipeline");
    }
    if (pl->len == 1) {
        return np_subproc_run_argv_ex(pl->stages[0], cwd, input_text, timeout_ms, eh);
    }
    size_t n = pl->len;
    char** envp = sp_build_posix_envp((const NpSubprocEnv*)eh);
    int in_p[2] = {-1, -1}, out_p[2] = {-1, -1}, err_p[2] = {-1, -1};
    if (pipe(in_p) != 0 || pipe(out_p) != 0 || pipe(err_p) != 0) {
        sp_free_posix_envp(envp);
        for (int i = 0; i < 2; ++i) {
            if (in_p[i] >= 0) close(in_p[i]);
            if (out_p[i] >= 0) close(out_p[i]);
            if (err_p[i] >= 0) close(err_p[i]);
        }
        np_throw("SubprocessError: failed to create pipeline pipes");
    }
    int* mid_r = (int*)malloc((n - 1) * sizeof(int));
    int* mid_w = (int*)malloc((n - 1) * sizeof(int));
    for (size_t i = 0; i < n - 1; ++i) {
        int mp[2];
        if (pipe(mp) != 0) {
            for (size_t j = 0; j < i; ++j) { close(mid_r[j]); close(mid_w[j]); }
            free(mid_r); free(mid_w);
            sp_free_posix_envp(envp);
            close(in_p[0]); close(in_p[1]);
            close(out_p[0]); close(out_p[1]);
            close(err_p[0]); close(err_p[1]);
            np_throw("SubprocessError: failed to create inter-stage pipe");
        }
        mid_r[i] = mp[0];
        mid_w[i] = mp[1];
    }

    pid_t* pids = (pid_t*)calloc(n, sizeof(pid_t));
    pid_t pgid = 0;
    for (size_t i = 0; i < n; ++i) {
        pid_t pid = fork();
        if (pid < 0) {
            if (pgid > 0) kill(-pgid, SIGKILL);
            for (size_t j = 0; j < i; ++j) {
                int st = 0; while (waitpid(pids[j], &st, 0) < 0 && errno == EINTR) {}
            }
            free(pids);
            for (size_t j = 0; j < n - 1; ++j) { close(mid_r[j]); close(mid_w[j]); }
            free(mid_r); free(mid_w);
            sp_free_posix_envp(envp);
            close(in_p[0]); close(in_p[1]);
            close(out_p[0]); close(out_p[1]);
            close(err_p[0]); close(err_p[1]);
            np_throw("SubprocessError: fork failed in pipeline");
        }
        if (pid == 0) {
            setpgid(0, pgid);
            if (cwd && cwd[0]) { if (chdir(cwd) != 0) _exit(127); }
            dup2((i == 0) ? in_p[0] : mid_r[i - 1], STDIN_FILENO);
            dup2((i == n - 1) ? out_p[1] : mid_w[i], STDOUT_FILENO);
            dup2(err_p[1], STDERR_FILENO);
            close(in_p[0]); close(in_p[1]);
            close(out_p[0]); close(out_p[1]);
            close(err_p[0]); close(err_p[1]);
            for (size_t j = 0; j < n - 1; ++j) { close(mid_r[j]); close(mid_w[j]); }
            sp_exec_with_env(pl->stages[i]->items, envp);
            _exit(127);
        }
        if (i == 0) pgid = pid;
        setpgid(pid, pgid);
        pids[i] = pid;
    }
    sp_free_posix_envp(envp);
    close(in_p[0]); close(out_p[1]); close(err_p[1]);
    for (size_t j = 0; j < n - 1; ++j) { close(mid_r[j]); close(mid_w[j]); }
    free(mid_r); free(mid_w);

    sp_set_nonblock(out_p[0]);
    sp_set_nonblock(err_p[0]);
    size_t in_len = input_text ? strlen(input_text) : 0;
    size_t in_off = 0;
    int in_fd = in_p[1];
    if (in_len == 0) { close(in_fd); in_fd = -1; } else { sp_set_nonblock(in_fd); }
    int out_fd = out_p[0], err_fd = err_p[0];

    char* out_buf = NULL; size_t out_len = 0, out_cap = 0;
    char* err_buf = NULL; size_t err_len = 0, err_cap = 0;
    int64_t deadline = (timeout_ms > 0) ? (sp_now_ms() + timeout_ms) : 0;
    int timed_out = 0;
    while (in_fd >= 0 || out_fd >= 0 || err_fd >= 0) {
        struct pollfd pfds[3];
        nfds_t nfds = 0;
        int idx_in = -1, idx_out = -1, idx_err = -1;
        if (in_fd >= 0) { idx_in = (int)nfds; pfds[nfds].fd = in_fd; pfds[nfds].events = POLLOUT; nfds++; }
        if (out_fd >= 0) { idx_out = (int)nfds; pfds[nfds].fd = out_fd; pfds[nfds].events = POLLIN; nfds++; }
        if (err_fd >= 0) { idx_err = (int)nfds; pfds[nfds].fd = err_fd; pfds[nfds].events = POLLIN; nfds++; }
        int wait_ms = -1;
        if (deadline > 0) {
            int64_t rem = deadline - sp_now_ms();
            if (rem <= 0) { timed_out = 1; break; }
            wait_ms = (rem > (int64_t)INT_MAX) ? INT_MAX : (int)rem;
        }
        int pr = poll(pfds, nfds, wait_ms);
        if (pr < 0) { if (errno == EINTR) continue; break; }
        if (pr == 0 && deadline > 0) { timed_out = 1; break; }
        if (idx_in >= 0 && (pfds[idx_in].revents & (POLLOUT | POLLERR | POLLHUP))) {
            ssize_t w = write(in_fd, input_text + in_off, in_len - in_off);
            if (w > 0) {
                in_off += (size_t)w;
                if (in_off >= in_len) { close(in_fd); in_fd = -1; }
            } else if (!(w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))) {
                close(in_fd); in_fd = -1;
            }
        }
        if (idx_out >= 0 && (pfds[idx_out].revents & (POLLIN | POLLHUP | POLLERR))) {
            char tmp[4096]; ssize_t r = read(out_fd, tmp, sizeof(tmp));
            if (r > 0) sp_append_buf(&out_buf, &out_len, &out_cap, tmp, (size_t)r);
            else if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) { close(out_fd); out_fd = -1; }
        }
        if (idx_err >= 0 && (pfds[idx_err].revents & (POLLIN | POLLHUP | POLLERR))) {
            char tmp[4096]; ssize_t r = read(err_fd, tmp, sizeof(tmp));
            if (r > 0) sp_append_buf(&err_buf, &err_len, &err_cap, tmp, (size_t)r);
            else if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) { close(err_fd); err_fd = -1; }
        }
    }
    if (in_fd >= 0) close(in_fd);
    if (out_fd >= 0) close(out_fd);
    if (err_fd >= 0) close(err_fd);

    if (timed_out) {
        if (pgid > 0) kill(-pgid, SIGKILL);
        for (size_t i = 0; i < n; ++i) {
            int st = 0; while (waitpid(pids[i], &st, 0) < 0 && errno == EINTR) {}
        }
        free(pids); free(out_buf); free(err_buf);
        np_throw("TimeoutError: subprocess pipeline timed out");
        return NULL;
    }

    int last_status = 0;
    for (size_t i = 0; i < n; ++i) {
        int st = 0;
        while (waitpid(pids[i], &st, 0) < 0 && errno == EINTR) {}
        if (i == n - 1) last_status = st;
    }
    free(pids);
    int64_t code = WIFEXITED(last_status) ? (int64_t)WEXITSTATUS(last_status)
                 : (WIFSIGNALED(last_status) ? (int64_t)(128 + WTERMSIG(last_status)) : -1);
    NpSubprocResult* res = (NpSubprocResult*)calloc(1, sizeof(NpSubprocResult));
    res->returncode = code;
    res->stdout_data = out_buf; res->stdout_len = out_len;
    res->stderr_data = err_buf; res->stderr_len = err_len;
    return res;
}

int8_t np_subproc_is_executable(const char* path) {
    if (!path || !*path) return 0;
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    if (!S_ISREG(st.st_mode)) return 0;
    return access(path, X_OK) == 0 ? 1 : 0;
}
#endif
