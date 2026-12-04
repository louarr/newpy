#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif
/* =========================================================================
 * NewPy Runtime: Native Subprocess Execution (Milestone 24 — std/subprocess)
 * Win32 CreateProcessW + non-deadlocking stdout/stderr pipe capture + Popen.
 * ========================================================================= */

#define _CRT_SECURE_NO_WARNINGS
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void* np_alloc(int64_t bytes);
extern void np_throw(const char* msg);

static char* sp_strdup_gc(const char* s, size_t n) {
    char* out = (char*)np_alloc((int64_t)(n + 1));
    if (n > 0 && s) memcpy(out, s, n);
    out[n] = '\0';
    return out;
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <process.h>

static wchar_t* sp_u8_to_w(const char* s) {
    if (!s) s = "";
    int need = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (need <= 0) need = 1;
    wchar_t* w = (wchar_t*)calloc((size_t)need, sizeof(wchar_t));
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, need);
    return w;
}

typedef struct {
    HANDLE pipe;
    char* buf;
    size_t len;
    size_t cap;
} SpPipeReader;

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
    return 0;
}

typedef struct NpSubprocResult {
    int64_t returncode;
    char* stdout_data;
    size_t stdout_len;
    char* stderr_data;
    size_t stderr_len;
} NpSubprocResult;

void* np_subproc_run_cmd(const char* cmdline, const char* cwd, const char* input_text, int64_t timeout_ms) {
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
        np_throw("SubprocessError: failed to create pipes");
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

    BOOL ok = CreateProcessW(NULL, wcmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, wcwd, &si, &pi);
    free(wcmd);
    if (wcwd) free(wcwd);

    /* Close child ends in parent */
    CloseHandle(out_w);
    CloseHandle(err_w);
    CloseHandle(in_r);

    if (!ok) {
        CloseHandle(out_r);
        CloseHandle(err_r);
        CloseHandle(in_w);
        np_throw("SubprocessError: failed to start child process");
    }

    /* Write stdin if supplied, then close write end so child sees EOF */
    if (input_text && input_text[0]) {
        DWORD written = 0;
        WriteFile(in_w, input_text, (DWORD)strlen(input_text), &written, NULL);
    }
    CloseHandle(in_w);

    /* Drain stdout & stderr concurrently to prevent pipe buffer deadlocks */
    SpPipeReader rout = { out_r, NULL, 0, 0 };
    SpPipeReader rerr = { err_r, NULL, 0, 0 };
    HANDLE t1 = (HANDLE)_beginthreadex(NULL, 0, sp_reader_thread, &rout, 0, NULL);
    HANDLE t2 = (HANDLE)_beginthreadex(NULL, 0, sp_reader_thread, &rerr, 0, NULL);

    DWORD wait_ms = (timeout_ms > 0) ? (DWORD)timeout_ms : INFINITE;
    DWORD wres = WaitForSingleObject(pi.hProcess, wait_ms);
    int timed_out = (wres == WAIT_TIMEOUT);
    if (timed_out) {
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 2000);
    }
    DWORD exit_code = 0;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    if (t1) { WaitForSingleObject(t1, 2000); CloseHandle(t1); }
    if (t2) { WaitForSingleObject(t2, 2000); CloseHandle(t2); }

    CloseHandle(out_r);
    CloseHandle(err_r);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    if (timed_out) {
        free(rout.buf);
        free(rerr.buf);
        np_throw("TimeoutError: subprocess timed out");
        return NULL;
    }

    NpSubprocResult* res = (NpSubprocResult*)calloc(1, sizeof(NpSubprocResult));
    res->returncode = (int64_t)(int32_t)exit_code;
    res->stdout_data = rout.buf;
    res->stdout_len = rout.len;
    res->stderr_data = rerr.buf;
    res->stderr_len = rerr.len;
    return res;
}

int64_t np_subproc_res_code(void* rh) { return rh ? ((NpSubprocResult*)rh)->returncode : -1; }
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

/* ---- Popen (async background child process) ---- */
typedef struct NpPopen {
    HANDLE proc;
    HANDLE in_w;
    HANDLE out_r;
    DWORD pid;
    int closed;
} NpPopen;

void* np_subproc_spawn(const char* cmdline, const char* cwd) {
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;

    HANDLE out_r = NULL, out_w = NULL;
    HANDLE in_r = NULL, in_w = NULL;
    if (!CreatePipe(&out_r, &out_w, &sa, 0) || !CreatePipe(&in_r, &in_w, &sa, 0)) {
        if (out_r) CloseHandle(out_r);
        if (out_w) CloseHandle(out_w);
        np_throw("SubprocessError: failed to create pipes");
    }
    SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = out_w;
    si.hStdError = out_w;
    si.hStdInput = in_r;

    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));
    wchar_t* wcmd = sp_u8_to_w(cmdline ? cmdline : "");
    wchar_t* wcwd = (cwd && cwd[0]) ? sp_u8_to_w(cwd) : NULL;
    BOOL ok = CreateProcessW(NULL, wcmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, wcwd, &si, &pi);
    free(wcmd);
    if (wcwd) free(wcwd);
    CloseHandle(out_w);
    CloseHandle(in_r);
    if (!ok) {
        CloseHandle(out_r);
        CloseHandle(in_w);
        np_throw("SubprocessError: failed to spawn child process");
    }
    CloseHandle(pi.hThread);
    NpPopen* p = (NpPopen*)calloc(1, sizeof(NpPopen));
    p->proc = pi.hProcess;
    p->in_w = in_w;
    p->out_r = out_r;
    p->pid = pi.dwProcessId;
    return p;
}

int64_t np_subproc_pid(void* ph) { return ph ? (int64_t)((NpPopen*)ph)->pid : -1; }

int64_t np_subproc_poll(void* ph) {
    if (!ph) return -1;
    NpPopen* p = (NpPopen*)ph;
    if (p->closed) return 0;
    DWORD w = WaitForSingleObject(p->proc, 0);
    if (w == WAIT_TIMEOUT) return -999999; /* still running sentinel */
    DWORD code = 0;
    GetExitCodeProcess(p->proc, &code);
    return (int64_t)(int32_t)code;
}

int64_t np_subproc_wait(void* ph, int64_t timeout_ms) {
    if (!ph) return -1;
    NpPopen* p = (NpPopen*)ph;
    if (p->closed) return 0;
    DWORD wait_ms = (timeout_ms > 0) ? (DWORD)timeout_ms : INFINITE;
    DWORD w = WaitForSingleObject(p->proc, wait_ms);
    if (w == WAIT_TIMEOUT) {
        np_throw("TimeoutError: subprocess wait timed out");
        return -1;
    }
    DWORD code = 0;
    GetExitCodeProcess(p->proc, &code);
    CloseHandle(p->proc);
    if (p->in_w) { CloseHandle(p->in_w); p->in_w = NULL; }
    if (p->out_r) { CloseHandle(p->out_r); p->out_r = NULL; }
    p->closed = 1;
    return (int64_t)(int32_t)code;
}

void np_subproc_kill(void* ph) {
    if (!ph) return;
    NpPopen* p = (NpPopen*)ph;
    if (!p->closed) {
        TerminateProcess(p->proc, 1);
        WaitForSingleObject(p->proc, 2000);
        CloseHandle(p->proc);
        if (p->in_w) { CloseHandle(p->in_w); p->in_w = NULL; }
        if (p->out_r) { CloseHandle(p->out_r); p->out_r = NULL; }
        p->closed = 1;
    }
}

int64_t np_subproc_write(void* ph, const char* text) {
    if (!ph || !text) return -1;
    NpPopen* p = (NpPopen*)ph;
    if (p->closed || !p->in_w) return -1;
    DWORD len = (DWORD)strlen(text);
    DWORD written = 0;
    if (!WriteFile(p->in_w, text, len, &written, NULL)) return -1;
    return (int64_t)written;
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

#else
/* POSIX fallback */
#include <sys/wait.h>
#include <unistd.h>
typedef struct NpSubprocResult { int64_t code; char* out; } NpSubprocResult;
void* np_subproc_run_cmd(const char* cmd, const char* cwd, const char* inp, int64_t timeout_ms) {
    (void)cwd; (void)inp; (void)timeout_ms;
    FILE* f = popen(cmd ? cmd : "", "r");
    NpSubprocResult* r = (NpSubprocResult*)calloc(1, sizeof(NpSubprocResult));
    if (!f) { r->code = -1; return r; }
    size_t cap = 4096, len = 0;
    r->out = (char*)malloc(cap);
    size_t n;
    while ((n = fread(r->out + len, 1, cap - len - 1, f)) > 0) {
        len += n;
        if (len + 256 >= cap) { cap *= 2; r->out = (char*)realloc(r->out, cap); }
    }
    r->out[len] = '\0';
    int st = pclose(f);
    r->code = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
    return r;
}
int64_t np_subproc_res_code(void* rh) { return rh ? ((NpSubprocResult*)rh)->code : -1; }
char* np_subproc_res_stdout(void* rh) { return rh && ((NpSubprocResult*)rh)->out ? sp_strdup_gc(((NpSubprocResult*)rh)->out, strlen(((NpSubprocResult*)rh)->out)) : sp_strdup_gc("", 0); }
char* np_subproc_res_stderr(void* rh) { (void)rh; return sp_strdup_gc("", 0); }
void np_subproc_res_free(void* rh) { if (rh) { free(((NpSubprocResult*)rh)->out); free(rh); } }
void* np_subproc_spawn(const char* c, const char* d) { (void)c;(void)d; return NULL; }
int64_t np_subproc_pid(void* p) { (void)p; return -1; }
int64_t np_subproc_poll(void* p) { (void)p; return 0; }
int64_t np_subproc_wait(void* p, int64_t timeout_ms) { (void)p; (void)timeout_ms; return 0; }
void np_subproc_kill(void* p) { (void)p; }
int64_t np_subproc_write(void* p, const char* t) { (void)p;(void)t; return -1; }
char* np_subproc_read_available(void* p) { (void)p; return sp_strdup_gc("", 0); }
#endif
