#include "newpy_rt_internal.h"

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

