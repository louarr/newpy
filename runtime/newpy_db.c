#include "newpy_rt_internal.h"

/* =========================================================================
 * Milestone 14: Dynamic SQLite3 Database Runtime (std/db)
 * ========================================================================= */

#define NP_SQLITE_OK           0
#define NP_SQLITE_ROW          100
#define NP_SQLITE_DONE         101
#define NP_SQLITE_OPEN_RW_CR   0x00000006 /* SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE */
#define NP_SQLITE_TRANSIENT    ((void (*)(void*))-1)

typedef int (*np_sq_open_fn)(const char*, void**);
typedef int (*np_sq_open_v2_fn)(const char*, void**, int, const char*);
typedef int (*np_sq_close_fn)(void*);
typedef const char* (*np_sq_errmsg_fn)(void*);
typedef int (*np_sq_exec_fn)(void*, const char*, void*, void*, char**);
typedef void (*np_sq_free_fn)(void*);
typedef int (*np_sq_prepare_v2_fn)(void*, const char*, int, void**, const char**);
typedef int (*np_sq_finalize_fn)(void*);
typedef int (*np_sq_reset_fn)(void*);
typedef int (*np_sq_clear_bindings_fn)(void*);
typedef int (*np_sq_step_fn)(void*);
typedef int (*np_sq_bind_null_fn)(void*, int);
typedef int (*np_sq_bind_int64_fn)(void*, int, int64_t);
typedef int (*np_sq_bind_double_fn)(void*, int, double);
typedef int (*np_sq_bind_text_fn)(void*, int, const char*, int, void (*)(void*));
typedef int (*np_sq_bind_blob_fn)(void*, int, const void*, int, void (*)(void*));
typedef int (*np_sq_bind_param_count_fn)(void*);
typedef int (*np_sq_bind_param_index_fn)(void*, const char*);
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
typedef int (*np_sq_total_changes_fn)(void*);
typedef int (*np_sq_busy_timeout_fn)(void*, int);
typedef int (*np_sq_get_autocommit_fn)(void*);
typedef const char* (*np_sq_libversion_fn)(void);
typedef void* (*np_sq_backup_init_fn)(void*, const char*, void*, const char*);
typedef int (*np_sq_backup_step_fn)(void*, int);
typedef int (*np_sq_backup_finish_fn)(void*);

typedef struct NpSqliteApi {
    void* lib;
    np_sq_open_fn open;
    np_sq_open_v2_fn open_v2;
    np_sq_close_fn close;
    np_sq_errmsg_fn errmsg;
    np_sq_exec_fn exec;
    np_sq_free_fn sq_free;
    np_sq_prepare_v2_fn prepare_v2;
    np_sq_finalize_fn finalize;
    np_sq_reset_fn reset;
    np_sq_clear_bindings_fn clear_bindings;
    np_sq_step_fn step;
    np_sq_bind_null_fn bind_null;
    np_sq_bind_int64_fn bind_int64;
    np_sq_bind_double_fn bind_double;
    np_sq_bind_text_fn bind_text;
    np_sq_bind_blob_fn bind_blob;
    np_sq_bind_param_count_fn bind_param_count;
    np_sq_bind_param_index_fn bind_param_index;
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
    np_sq_total_changes_fn total_changes;
    np_sq_busy_timeout_fn busy_timeout;
    np_sq_get_autocommit_fn get_autocommit;
    np_sq_libversion_fn libversion;
    np_sq_backup_init_fn backup_init;
    np_sq_backup_step_fn backup_step;
    np_sq_backup_finish_fn backup_finish;
} NpSqliteApi;

static NpSqliteApi g_default_api;
static int g_default_loaded = 0;

typedef struct NpDbConn {
    NpSqliteApi api;
    void* db;
} NpDbConn;

typedef struct NpDbStmt {
    NpDbConn* conn;
    void* stmt;
    int closed;
} NpDbStmt;

static void* np_db_sym_req(void* lib, const char* name) {
    void* p = np_ffi_dlsym(lib, name);
    if (!p) {
        np_throwf("DbError: SQLite library missing symbol '%s'", name);
    }
    return p;
}

static bool np_db_load_api(NpSqliteApi* api, const char* lib_path) {
    if ((!lib_path || lib_path[0] == '\0') && g_default_loaded) {
        *api = g_default_api;
        return true;
    }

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
    api->open_v2 = (np_sq_open_v2_fn)np_ffi_dlsym(lib, "sqlite3_open_v2");
    api->close = (np_sq_close_fn)np_ffi_dlsym(lib, "sqlite3_close_v2");
    if (!api->close) api->close = (np_sq_close_fn)np_db_sym_req(lib, "sqlite3_close");
    api->errmsg = (np_sq_errmsg_fn)np_db_sym_req(lib, "sqlite3_errmsg");
    api->exec = (np_sq_exec_fn)np_db_sym_req(lib, "sqlite3_exec");
    api->sq_free = (np_sq_free_fn)np_db_sym_req(lib, "sqlite3_free");
    api->prepare_v2 = (np_sq_prepare_v2_fn)np_db_sym_req(lib, "sqlite3_prepare_v2");
    api->finalize = (np_sq_finalize_fn)np_db_sym_req(lib, "sqlite3_finalize");
    api->reset = (np_sq_reset_fn)np_db_sym_req(lib, "sqlite3_reset");
    api->clear_bindings = (np_sq_clear_bindings_fn)np_db_sym_req(lib, "sqlite3_clear_bindings");
    api->step = (np_sq_step_fn)np_db_sym_req(lib, "sqlite3_step");
    api->bind_null = (np_sq_bind_null_fn)np_db_sym_req(lib, "sqlite3_bind_null");
    api->bind_int64 = (np_sq_bind_int64_fn)np_db_sym_req(lib, "sqlite3_bind_int64");
    api->bind_double = (np_sq_bind_double_fn)np_db_sym_req(lib, "sqlite3_bind_double");
    api->bind_text = (np_sq_bind_text_fn)np_db_sym_req(lib, "sqlite3_bind_text");
    api->bind_blob = (np_sq_bind_blob_fn)np_db_sym_req(lib, "sqlite3_bind_blob");
    api->bind_param_count = (np_sq_bind_param_count_fn)np_db_sym_req(lib, "sqlite3_bind_parameter_count");
    api->bind_param_index = (np_sq_bind_param_index_fn)np_db_sym_req(lib, "sqlite3_bind_parameter_index");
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
    api->total_changes = (np_sq_total_changes_fn)np_db_sym_req(lib, "sqlite3_total_changes");
    api->busy_timeout = (np_sq_busy_timeout_fn)np_ffi_dlsym(lib, "sqlite3_busy_timeout");
    api->get_autocommit = (np_sq_get_autocommit_fn)np_db_sym_req(lib, "sqlite3_get_autocommit");
    api->libversion = (np_sq_libversion_fn)np_ffi_dlsym(lib, "sqlite3_libversion");
    api->backup_init = (np_sq_backup_init_fn)np_ffi_dlsym(lib, "sqlite3_backup_init");
    api->backup_step = (np_sq_backup_step_fn)np_ffi_dlsym(lib, "sqlite3_backup_step");
    api->backup_finish = (np_sq_backup_finish_fn)np_ffi_dlsym(lib, "sqlite3_backup_finish");

    if (!lib_path || lib_path[0] == '\0') {
        g_default_api = *api;
        g_default_loaded = 1;
    }
    return true;
}

static NpDbConn* np_db_req_conn(void* h) {
    NpDbConn* c = (NpDbConn*)h;
    if (!c || !c->db) {
        np_throw("DbError: database connection is closed");
    }
    return c;
}

static int np_db_has_non_ws_sql(const char* s) {
    if (!s) return 0;
    const unsigned char* p = (const unsigned char*)s;
    while (*p) {
        if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ';') {
            p++;
        } else if (p[0] == '-' && p[1] == '-') {
            p += 2;
            while (*p && *p != '\n') p++;
        } else if (p[0] == '/' && p[1] == '*') {
            p += 2;
            while (*p && !(p[0] == '*' && p[1] == '/')) p++;
            if (*p) p += 2;
        } else {
            return 1;
        }
    }
    return 0;
}

void np_db_close(void* h);

void* np_db_open_ex(const char* path, const char* lib_path, int64_t flags) {
    if (!path || path[0] == '\0') path = ":memory:";
    NpSqliteApi api;
    np_db_load_api(&api, lib_path);
    void* db = NULL;
    int rc;
    if (api.open_v2) {
        int oflags = (flags == 0) ? NP_SQLITE_OPEN_RW_CR : (int)flags;
        rc = api.open_v2(path, &db, oflags, NULL);
    } else {
        rc = api.open(path, &db);
    }
    if (rc != NP_SQLITE_OK) {
        const char* msg = db ? api.errmsg(db) : "failed opening database";
        char buf[512];
        snprintf(buf, sizeof(buf), "DbError: %s", msg ? msg : "open failed");
        if (db) api.close(db);
        np_throwf("%s", buf);
    }
    if (api.busy_timeout) {
        api.busy_timeout(db, 5000);
    }
    NpDbConn* conn = (NpDbConn*)np_alloc_finalizable((int64_t)sizeof(NpDbConn), np_db_close);
    conn->api = api;
    conn->db = db;
    return conn;
}

void* np_db_open(const char* path, const char* lib_path) {
    return np_db_open_ex(path, lib_path, 0);
}

void np_db_close(void* h) {
    NpDbConn* c = (NpDbConn*)h;
    if (!c) return;
    np_gc_set_finalizer(c, NULL);
    if (c->db) {
        c->api.close(c->db);
        c->db = NULL;
    }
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

void np_db_busy_timeout(void* h, int64_t ms) {
    NpDbConn* c = np_db_req_conn(h);
    if (c->api.busy_timeout) {
        int v = (ms < 0) ? 0 : (ms > (int64_t)INT_MAX) ? INT_MAX : (int)ms;
        c->api.busy_timeout(c->db, v);
    }
}

int8_t np_db_in_transaction(void* h) {
    NpDbConn* c = np_db_req_conn(h);
    return c->api.get_autocommit(c->db) == 0 ? 1 : 0;
}

int64_t np_db_last_insert_id(void* h) {
    NpDbConn* c = np_db_req_conn(h);
    return c->api.last_rowid(c->db);
}

int64_t np_db_changes(void* h) {
    NpDbConn* c = np_db_req_conn(h);
    return (int64_t)c->api.changes(c->db);
}

int64_t np_db_total_changes(void* h) {
    NpDbConn* c = np_db_req_conn(h);
    return (int64_t)c->api.total_changes(c->db);
}

char* np_db_sqlite_version(void* h) {
    NpDbConn* c = np_db_req_conn(h);
    const char* v = c->api.libversion ? c->api.libversion() : "3.x";
    return np_strdup_gc(v ? v : "3.x");
}

void np_db_backup_to(void* src_h, const char* dest_path) {
    NpDbConn* src = np_db_req_conn(src_h);
    if (!dest_path || dest_path[0] == '\0') {
        np_throw("DbError: backup_to requires a non-empty destination path");
    }
    if (!src->api.backup_init || !src->api.backup_step || !src->api.backup_finish) {
        np_throw("DbError: SQLite library does not support online backup");
    }
    void* dst_db = NULL;
    int rc = src->api.open_v2
        ? src->api.open_v2(dest_path, &dst_db, NP_SQLITE_OPEN_RW_CR, NULL)
        : src->api.open(dest_path, &dst_db);
    if (rc != NP_SQLITE_OK) {
        const char* msg = dst_db ? src->api.errmsg(dst_db) : "failed opening backup destination";
        char buf[512];
        snprintf(buf, sizeof(buf), "DbError: %s", msg ? msg : "backup open failed");
        if (dst_db) src->api.close(dst_db);
        np_throwf("%s", buf);
    }
    void* bk = src->api.backup_init(dst_db, "main", src->db, "main");
    if (!bk) {
        char buf[512];
        snprintf(buf, sizeof(buf), "DbError: %s", src->api.errmsg(dst_db));
        src->api.close(dst_db);
        np_throwf("%s", buf);
    }
    int step_rc = src->api.backup_step(bk, -1);
    src->api.backup_finish(bk);
    if (step_rc != NP_SQLITE_DONE) {
        char buf[512];
        snprintf(buf, sizeof(buf), "DbError: backup failed (%d): %s", step_rc, src->api.errmsg(dst_db));
        src->api.close(dst_db);
        np_throwf("%s", buf);
    }
    src->api.close(dst_db);
}

/* --- Raw statement helpers (legacy ABI preserved) --- */

void* np_db_prepare(void* h, const char* sql) {
    NpDbConn* c = np_db_req_conn(h);
    if (!sql) sql = "";
    void* stmt = NULL;
    const char* tail = NULL;
    int rc = c->api.prepare_v2(c->db, sql, -1, &stmt, &tail);
    if (rc != NP_SQLITE_OK) {
        np_throwf("DbError: %s", c->api.errmsg(c->db));
    }
    if (tail && np_db_has_non_ws_sql(tail)) {
        if (stmt) c->api.finalize(stmt);
        np_throw("DbError: multiple SQL statements are not allowed in prepare/parameterized calls (use exec_script instead)");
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
    if (!stmt) np_throw("DbError: cannot bind parameter on empty SQL statement");
    if (c->api.bind_null(stmt, (int)idx) != NP_SQLITE_OK) {
        np_throwf("DbError: %s", c->api.errmsg(c->db));
    }
}

void np_db_bind_int(void* h, void* stmt, int64_t idx, int64_t val) {
    NpDbConn* c = np_db_req_conn(h);
    if (!stmt) np_throw("DbError: cannot bind parameter on empty SQL statement");
    if (c->api.bind_int64(stmt, (int)idx, val) != NP_SQLITE_OK) {
        np_throwf("DbError: %s", c->api.errmsg(c->db));
    }
}

void np_db_bind_float(void* h, void* stmt, int64_t idx, double val) {
    NpDbConn* c = np_db_req_conn(h);
    if (!stmt) np_throw("DbError: cannot bind parameter on empty SQL statement");
    if (c->api.bind_double(stmt, (int)idx, val) != NP_SQLITE_OK) {
        np_throwf("DbError: %s", c->api.errmsg(c->db));
    }
}

void np_db_bind_str(void* h, void* stmt, int64_t idx, const char* val) {
    NpDbConn* c = np_db_req_conn(h);
    if (!stmt) np_throw("DbError: cannot bind parameter on empty SQL statement");
    if (!val) val = "";
    if (c->api.bind_text(stmt, (int)idx, val, -1, NP_SQLITE_TRANSIENT) != NP_SQLITE_OK) {
        np_throwf("DbError: %s", c->api.errmsg(c->db));
    }
}

void np_db_bind_bytes(void* h, void* stmt, int64_t idx, const void* data, int64_t len) {
    NpDbConn* c = np_db_req_conn(h);
    if (!stmt) np_throw("DbError: cannot bind parameter on empty SQL statement");
    if (len < 0) len = 0;
    if (len > (int64_t)INT_MAX) {
        np_throw("DbError: blob exceeds maximum SQLite size");
    }
    const void* src = (len > 0 && data) ? data : "";
    if (c->api.bind_blob(stmt, (int)idx, src, (int)len, NP_SQLITE_TRANSIENT) != NP_SQLITE_OK) {
        np_throwf("DbError: %s", c->api.errmsg(c->db));
    }
}

int64_t np_db_step(void* h, void* stmt) {
    NpDbConn* c = np_db_req_conn(h);
    if (!stmt) return 0;
    int rc = c->api.step(stmt);
    if (rc == NP_SQLITE_ROW) return 1;
    if (rc == NP_SQLITE_DONE) return 0;
    np_throwf("DbError: %s", c->api.errmsg(c->db));
    return 0;
}

int64_t np_db_col_count(void* h, void* stmt) {
    NpDbConn* c = np_db_req_conn(h);
    if (!stmt) return 0;
    return (int64_t)c->api.col_count(stmt);
}

char* np_db_col_name(void* h, void* stmt, int64_t idx) {
    NpDbConn* c = np_db_req_conn(h);
    if (!stmt) return np_strdup_gc("");
    const char* n = c->api.col_name(stmt, (int)idx);
    return np_strdup_gc(n ? n : "");
}

int64_t np_db_col_type(void* h, void* stmt, int64_t idx) {
    NpDbConn* c = np_db_req_conn(h);
    if (!stmt) return 5; /* SQLITE_NULL */
    return (int64_t)c->api.col_type(stmt, (int)idx);
}

int64_t np_db_col_int(void* h, void* stmt, int64_t idx) {
    NpDbConn* c = np_db_req_conn(h);
    if (!stmt) return 0;
    return c->api.col_int64(stmt, (int)idx);
}

double np_db_col_float(void* h, void* stmt, int64_t idx) {
    NpDbConn* c = np_db_req_conn(h);
    if (!stmt) return 0.0;
    return c->api.col_double(stmt, (int)idx);
}

char* np_db_col_str(void* h, void* stmt, int64_t idx) {
    NpDbConn* c = np_db_req_conn(h);
    if (!stmt) return np_strdup_gc("");
    const unsigned char* s = c->api.col_text(stmt, (int)idx);
    return np_strdup_gc(s ? (const char*)s : "");
}

int64_t np_db_col_bytes_len(void* h, void* stmt, int64_t idx) {
    NpDbConn* c = np_db_req_conn(h);
    if (!stmt) return 0;
    (void)c->api.col_blob(stmt, (int)idx);
    return (int64_t)c->api.col_bytes(stmt, (int)idx);
}

void np_db_col_bytes_copy(void* h, void* stmt, int64_t idx, void* dst, int64_t len) {
    NpDbConn* c = np_db_req_conn(h);
    if (!stmt || !dst || len <= 0) return;
    const void* blob = c->api.col_blob(stmt, (int)idx);
    int actual = c->api.col_bytes(stmt, (int)idx);
    if (blob && actual > 0) {
        size_t n = ((size_t)len < (size_t)actual) ? (size_t)len : (size_t)actual;
        memcpy(dst, blob, n);
    }
}

/* --- GC-finalized Statement API --- */

static void np_db_stmt_finalize(void* payload) {
    NpDbStmt* s = (NpDbStmt*)payload;
    if (!s) return;
    if (s->stmt && s->conn && s->conn->db) {
        s->conn->api.finalize(s->stmt);
    }
    s->stmt = NULL;
    s->closed = 1;
}

static NpDbStmt* np_db_req_stmt(void* sh) {
    NpDbStmt* s = (NpDbStmt*)sh;
    if (!s || s->closed) {
        np_throw("DbError: statement is closed");
    }
    np_db_req_conn(s->conn);
    return s;
}

void* np_db_stmt_new(void* conn_h, const char* sql) {
    NpDbConn* c = np_db_req_conn(conn_h);
    void* raw = np_db_prepare(c, sql);
    NpDbStmt* s = (NpDbStmt*)np_alloc_finalizable((int64_t)sizeof(NpDbStmt), np_db_stmt_finalize);
    s->conn = c;
    s->stmt = raw;
    s->closed = 0;
    return s;
}

void np_db_stmt_close(void* sh) {
    NpDbStmt* s = (NpDbStmt*)sh;
    if (!s || s->closed) return;
    np_gc_set_finalizer(s, NULL);
    np_db_stmt_finalize(s);
}

int8_t np_db_stmt_is_open(void* sh) {
    NpDbStmt* s = (NpDbStmt*)sh;
    return (s && !s->closed && s->conn && s->conn->db) ? 1 : 0;
}

void np_db_stmt_reset(void* sh) {
    NpDbStmt* s = np_db_req_stmt(sh);
    if (!s->stmt) return;
    s->conn->api.reset(s->stmt);
    s->conn->api.clear_bindings(s->stmt);
}

void np_db_stmt_clear_bindings(void* sh) {
    NpDbStmt* s = np_db_req_stmt(sh);
    if (!s->stmt) return;
    s->conn->api.clear_bindings(s->stmt);
}

int64_t np_db_stmt_param_count(void* sh) {
    NpDbStmt* s = np_db_req_stmt(sh);
    if (!s->stmt) return 0;
    return (int64_t)s->conn->api.bind_param_count(s->stmt);
}

int64_t np_db_stmt_param_index(void* sh, const char* name) {
    NpDbStmt* s = np_db_req_stmt(sh);
    if (!s->stmt || !name || !name[0]) return 0;
    int idx = s->conn->api.bind_param_index(s->stmt, name);
    if (idx > 0) return (int64_t)idx;
    if (name[0] != ':' && name[0] != '@' && name[0] != '$') {
        size_t nlen = strlen(name);
        char* buf = (char*)malloc(nlen + 2);
        if (buf) {
            const char prefixes[3] = {':', '@', '$'};
            for (int i = 0; i < 3; ++i) {
                buf[0] = prefixes[i];
                memcpy(buf + 1, name, nlen + 1);
                idx = s->conn->api.bind_param_index(s->stmt, buf);
                if (idx > 0) {
                    free(buf);
                    return (int64_t)idx;
                }
            }
            free(buf);
        }
    }
    return 0;
}

void np_db_stmt_bind_null(void* sh, int64_t idx) {
    NpDbStmt* s = np_db_req_stmt(sh);
    np_db_bind_null(s->conn, s->stmt, idx);
}

void np_db_stmt_bind_int(void* sh, int64_t idx, int64_t val) {
    NpDbStmt* s = np_db_req_stmt(sh);
    np_db_bind_int(s->conn, s->stmt, idx, val);
}

void np_db_stmt_bind_float(void* sh, int64_t idx, double val) {
    NpDbStmt* s = np_db_req_stmt(sh);
    np_db_bind_float(s->conn, s->stmt, idx, val);
}

void np_db_stmt_bind_str(void* sh, int64_t idx, const char* val) {
    NpDbStmt* s = np_db_req_stmt(sh);
    np_db_bind_str(s->conn, s->stmt, idx, val);
}

void np_db_stmt_bind_bytes(void* sh, int64_t idx, const void* data, int64_t len) {
    NpDbStmt* s = np_db_req_stmt(sh);
    np_db_bind_bytes(s->conn, s->stmt, idx, data, len);
}

int64_t np_db_stmt_step(void* sh) {
    NpDbStmt* s = np_db_req_stmt(sh);
    return np_db_step(s->conn, s->stmt);
}

int64_t np_db_stmt_col_count(void* sh) {
    NpDbStmt* s = np_db_req_stmt(sh);
    return np_db_col_count(s->conn, s->stmt);
}

char* np_db_stmt_col_name(void* sh, int64_t idx) {
    NpDbStmt* s = np_db_req_stmt(sh);
    return np_db_col_name(s->conn, s->stmt, idx);
}

int64_t np_db_stmt_col_type(void* sh, int64_t idx) {
    NpDbStmt* s = np_db_req_stmt(sh);
    return np_db_col_type(s->conn, s->stmt, idx);
}

int64_t np_db_stmt_col_int(void* sh, int64_t idx) {
    NpDbStmt* s = np_db_req_stmt(sh);
    return np_db_col_int(s->conn, s->stmt, idx);
}

double np_db_stmt_col_float(void* sh, int64_t idx) {
    NpDbStmt* s = np_db_req_stmt(sh);
    return np_db_col_float(s->conn, s->stmt, idx);
}

char* np_db_stmt_col_str(void* sh, int64_t idx) {
    NpDbStmt* s = np_db_req_stmt(sh);
    return np_db_col_str(s->conn, s->stmt, idx);
}

int64_t np_db_stmt_col_bytes_len(void* sh, int64_t idx) {
    NpDbStmt* s = np_db_req_stmt(sh);
    return np_db_col_bytes_len(s->conn, s->stmt, idx);
}

void np_db_stmt_col_bytes_copy(void* sh, int64_t idx, void* dst, int64_t len) {
    NpDbStmt* s = np_db_req_stmt(sh);
    np_db_col_bytes_copy(s->conn, s->stmt, idx, dst, len);
}
