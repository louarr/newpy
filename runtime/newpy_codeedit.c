/* =========================================================================
 * NewPy Runtime: Zero-Dependency Native Win32 Syntax-Coloring Code Editor
 * (Milestone 27 — gui.CodeEditor)
 *
 * Features:
 *   - Double-buffered ClearType GDI rendering (zero flicker, high DPI)
 *   - Incremental multi-line syntax highlighting:
 *       newpy, python, c, cpp, js, ts, json, sql, html, xml, plain + custom
 *   - Built-in themes: dark (Dark+), light (Light+), monokai, dracula, nord
 *   - Line-number gutter, active-line highlight, clickable markers
 *     (breakpoints, bookmarks, execution pointer), indent guides
 *   - Matching bracket highlight () [] {}, wavy diagnostic squiggles
 *   - Search highlighting + Find Next, full selection, clipboard,
 *     smart Home, smart auto-indent, Tab/Shift+Tab block indent,
 *     Ctrl+/ comment toggle, Ctrl+D duplicate line, Alt+Up/Down move line,
 *     multi-step Undo/Redo stack, Ctrl+Wheel font zoom, Ctrl+S save hook
 * ========================================================================= */

#define _CRT_SECURE_NO_WARNINGS
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void* np_alloc(int64_t bytes);

static char* ce_strdup_gc(const char* s) {
    if (!s) s = "";
    size_t n = strlen(s);
    char* out = (char*)np_alloc((int64_t)(n + 1));
    if (n > 0) memcpy(out, s, n);
    out[n] = '\0';
    return out;
}

static char* ce_strdup_c(const char* s) {
    if (!s) s = "";
    size_t n = strlen(s);
    char* out = (char*)malloc(n + 1);
    if (out) { memcpy(out, s, n); out[n] = '\0'; }
    return out;
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

extern void* np_gui_panel_hwnd(void* ph);

static wchar_t* ce_u8_to_w(const char* s, int len_bytes, int* out_wlen) {
    if (!s) s = "";
    if (len_bytes < 0) len_bytes = (int)strlen(s);
    if (len_bytes == 0) {
        wchar_t* w = (wchar_t*)calloc(1, sizeof(wchar_t));
        if (out_wlen) *out_wlen = 0;
        return w;
    }
    int need = MultiByteToWideChar(CP_UTF8, 0, s, len_bytes, NULL, 0);
    if (need < 0) need = 0;
    wchar_t* w = (wchar_t*)calloc((size_t)need + 1, sizeof(wchar_t));
    if (w && need > 0) MultiByteToWideChar(CP_UTF8, 0, s, len_bytes, w, need);
    if (out_wlen) *out_wlen = need;
    return w;
}

static char* ce_w_to_u8(const wchar_t* w, int wlen) {
    if (!w) return ce_strdup_c("");
    int need = WideCharToMultiByte(CP_UTF8, 0, w, wlen, NULL, 0, NULL, NULL);
    if (need <= 0) return ce_strdup_c("");
    char* out = (char*)malloc((size_t)need + 1);
    if (!out) return NULL;
    WideCharToMultiByte(CP_UTF8, 0, w, wlen, out, need, NULL, NULL);
    out[need] = '\0';
    return out;
}

/* ---- Token Types & Languages ---- */
enum {
    TOK_PLAIN = 0,
    TOK_KEYWORD,
    TOK_TYPE,
    TOK_BUILTIN,
    TOK_STRING,
    TOK_COMMENT,
    TOK_NUMBER,
    TOK_OPERATOR,
    TOK_FUNC,
    TOK_DECORATOR,
    TOK_TAG,
    TOK_ATTR,
    TOK_COUNT
};

enum {
    LANG_PLAIN = 0,
    LANG_NEWPY,
    LANG_PYTHON,
    LANG_C,
    LANG_JS,
    LANG_JSON,
    LANG_SQL,
    LANG_HTML,
    LANG_CUSTOM
};

enum {
    LEX_NORMAL = 0,
    LEX_BLOCK_COMMENT = 1,
    LEX_TRIPLE_DQUOTE = 2,
    LEX_TRIPLE_SQUOTE = 3,
    LEX_HTML_COMMENT = 4,
    LEX_BACKTICK = 5
};

enum {
    COL_BG = 0,
    COL_FG,
    COL_GUTTER_BG,
    COL_GUTTER_FG,
    COL_GUTTER_ACTIVE,
    COL_GUTTER_SEP,
    COL_ACTIVE_LINE,
    COL_SELECTION,
    COL_CARET,
    COL_INDENT_GUIDE,
    COL_BRACKET_BG,
    COL_SEARCH_BG,
    COL_SEARCH_ACTIVE,
    COL_TOK_BASE /* COL_TOK_BASE + TOK_* */
};

#define CE_COLOR_SLOTS (COL_TOK_BASE + TOK_COUNT)

typedef struct {
    char* data;
    int len;
    int cap;
    int end_state;
    int marker; /* 0=none, 1=breakpoint(red), 2=bookmark(blue), 3=exec(yellow) */
} CeLine;

typedef struct {
    int line;       /* 0-based */
    int col_start;  /* 0-based byte col */
    int col_end;
    int severity;   /* 1=error(red), 2=warning(yellow), 3=info(blue) */
    char* msg;
} CeDiag;

typedef struct {
    char* text;
    int cur_line, cur_col;
    int anc_line, anc_col;
} CeUndoSnap;

typedef void (*CeVoidCb)(void);
typedef void (*CeIntCb)(int64_t);
typedef void (*CeInt2Cb)(int64_t, int64_t);

#define CE_MAX_UNDO 128

typedef struct CeEditor {
    HWND hwnd;
    HWND parent_hwnd;

    CeLine* lines;
    int line_count;
    int line_cap;

    int cur_line, cur_col;
    int anc_line, anc_col;
    int preferred_col;

    int scroll_y; /* top visible line */
    int scroll_x; /* horizontal scroll in pixels */

    HFONT font;
    HFONT font_bold;
    char font_family[64];
    int font_size;
    int char_w;
    int line_h;
    int gutter_w;

    int tab_size;
    int read_only;
    int show_line_numbers;
    int language;
    int caret_visible;
    int dragging;
    int suppress_callbacks;

    /* Custom language rules (pipe-separated) */
    char* custom_kw;
    char* custom_types;
    char custom_comment[16];

    COLORREF colors[CE_COLOR_SLOTS];

    CeDiag* diags;
    int diag_count;
    int diag_cap;

    char* search_query;

    CeUndoSnap undo_stack[CE_MAX_UNDO];
    int undo_len;
    CeUndoSnap redo_stack[CE_MAX_UNDO];
    int redo_len;

    CeVoidCb on_change;
    CeInt2Cb on_cursor;
    CeIntCb on_gutter_click;
    CeVoidCb on_save;
    CeInt2Cb on_hover;
    int hover_x;
    int hover_y;
    int hover_pending;
    int sig_tip_active;
    HWND hover_tip;
    int mouse_tracking;
    int sb_max_y;
    int sb_vis_lines;
    int sb_max_x;
    int sb_text_w;
    int sb_drag;      /* 0=none, 1=vert, 2=horz */
    int sb_drag_off;
    int sb_hover;     /* 0=none, 1=vert, 2=horz */
    char ctx_labels[32][96];
    CeVoidCb ctx_cbs[32];
    int ctx_is_sep[32];
    int ctx_count;
} CeEditor;

/* =========================================================================
 * Color Themes
 * ========================================================================= */
static COLORREF ce_rgb(uint32_t hex) {
    return RGB((hex >> 16) & 0xFF, (hex >> 8) & 0xFF, hex & 0xFF);
}

static void ce_apply_theme(CeEditor* ed, const char* name) {
    if (!name) name = "dark";
    if (_stricmp(name, "light") == 0) {
        ed->colors[COL_BG]                  = ce_rgb(0xFFFFFF);
        ed->colors[COL_FG]                  = ce_rgb(0x1E1E1E);
        ed->colors[COL_GUTTER_BG]           = ce_rgb(0xF3F3F3);
        ed->colors[COL_GUTTER_FG]           = ce_rgb(0x858585);
        ed->colors[COL_GUTTER_ACTIVE]       = ce_rgb(0x0B216F);
        ed->colors[COL_GUTTER_SEP]          = ce_rgb(0xE0E0E0);
        ed->colors[COL_ACTIVE_LINE]         = ce_rgb(0xF3F7FD);
        ed->colors[COL_SELECTION]           = ce_rgb(0xADD6FF);
        ed->colors[COL_CARET]               = ce_rgb(0x1E1E1E);
        ed->colors[COL_INDENT_GUIDE]        = ce_rgb(0xE3E3E3);
        ed->colors[COL_BRACKET_BG]          = ce_rgb(0xD8E8FF);
        ed->colors[COL_SEARCH_BG]           = ce_rgb(0xF8E0A0);
        ed->colors[COL_SEARCH_ACTIVE]       = ce_rgb(0xF5B841);
        ed->colors[COL_TOK_BASE + TOK_PLAIN]     = ce_rgb(0x1E1E1E);
        ed->colors[COL_TOK_BASE + TOK_KEYWORD]   = ce_rgb(0x0000FF);
        ed->colors[COL_TOK_BASE + TOK_TYPE]      = ce_rgb(0x267F99);
        ed->colors[COL_TOK_BASE + TOK_BUILTIN]   = ce_rgb(0x795E26);
        ed->colors[COL_TOK_BASE + TOK_STRING]    = ce_rgb(0xA31515);
        ed->colors[COL_TOK_BASE + TOK_COMMENT]   = ce_rgb(0x008000);
        ed->colors[COL_TOK_BASE + TOK_NUMBER]    = ce_rgb(0x098658);
        ed->colors[COL_TOK_BASE + TOK_OPERATOR]  = ce_rgb(0x444444);
        ed->colors[COL_TOK_BASE + TOK_FUNC]      = ce_rgb(0x795E26);
        ed->colors[COL_TOK_BASE + TOK_DECORATOR] = ce_rgb(0xAF00DB);
        ed->colors[COL_TOK_BASE + TOK_TAG]       = ce_rgb(0x800000);
        ed->colors[COL_TOK_BASE + TOK_ATTR]      = ce_rgb(0xE50000);
    } else if (_stricmp(name, "monokai") == 0) {
        ed->colors[COL_BG]                  = ce_rgb(0x272822);
        ed->colors[COL_FG]                  = ce_rgb(0xF8F8F2);
        ed->colors[COL_GUTTER_BG]           = ce_rgb(0x22231E);
        ed->colors[COL_GUTTER_FG]           = ce_rgb(0x75715E);
        ed->colors[COL_GUTTER_ACTIVE]       = ce_rgb(0xF8F8F2);
        ed->colors[COL_GUTTER_SEP]          = ce_rgb(0x3B3A32);
        ed->colors[COL_ACTIVE_LINE]         = ce_rgb(0x34352E);
        ed->colors[COL_SELECTION]           = ce_rgb(0x49483E);
        ed->colors[COL_CARET]               = ce_rgb(0xF8F8F0);
        ed->colors[COL_INDENT_GUIDE]        = ce_rgb(0x3B3A32);
        ed->colors[COL_BRACKET_BG]          = ce_rgb(0x4E4D42);
        ed->colors[COL_SEARCH_BG]           = ce_rgb(0x5B5630);
        ed->colors[COL_SEARCH_ACTIVE]       = ce_rgb(0x8C7B2A);
        ed->colors[COL_TOK_BASE + TOK_PLAIN]     = ce_rgb(0xF8F8F2);
        ed->colors[COL_TOK_BASE + TOK_KEYWORD]   = ce_rgb(0xF92672);
        ed->colors[COL_TOK_BASE + TOK_TYPE]      = ce_rgb(0x66D9EF);
        ed->colors[COL_TOK_BASE + TOK_BUILTIN]   = ce_rgb(0x66D9EF);
        ed->colors[COL_TOK_BASE + TOK_STRING]    = ce_rgb(0xE6DB74);
        ed->colors[COL_TOK_BASE + TOK_COMMENT]   = ce_rgb(0x75715E);
        ed->colors[COL_TOK_BASE + TOK_NUMBER]    = ce_rgb(0xAE81FF);
        ed->colors[COL_TOK_BASE + TOK_OPERATOR]  = ce_rgb(0xF92672);
        ed->colors[COL_TOK_BASE + TOK_FUNC]      = ce_rgb(0xA6E22E);
        ed->colors[COL_TOK_BASE + TOK_DECORATOR] = ce_rgb(0xFD971F);
        ed->colors[COL_TOK_BASE + TOK_TAG]       = ce_rgb(0xF92672);
        ed->colors[COL_TOK_BASE + TOK_ATTR]      = ce_rgb(0xA6E22E);
    } else if (_stricmp(name, "dracula") == 0) {
        ed->colors[COL_BG]                  = ce_rgb(0x282A36);
        ed->colors[COL_FG]                  = ce_rgb(0xF8F8F2);
        ed->colors[COL_GUTTER_BG]           = ce_rgb(0x21222C);
        ed->colors[COL_GUTTER_FG]           = ce_rgb(0x6272A4);
        ed->colors[COL_GUTTER_ACTIVE]       = ce_rgb(0xF8F8F2);
        ed->colors[COL_GUTTER_SEP]          = ce_rgb(0x383A59);
        ed->colors[COL_ACTIVE_LINE]         = ce_rgb(0x323546);
        ed->colors[COL_SELECTION]           = ce_rgb(0x44475A);
        ed->colors[COL_CARET]               = ce_rgb(0xF8F8F2);
        ed->colors[COL_INDENT_GUIDE]        = ce_rgb(0x3B3E54);
        ed->colors[COL_BRACKET_BG]          = ce_rgb(0x4D516A);
        ed->colors[COL_SEARCH_BG]           = ce_rgb(0x4E4A2E);
        ed->colors[COL_SEARCH_ACTIVE]       = ce_rgb(0x8E7D38);
        ed->colors[COL_TOK_BASE + TOK_PLAIN]     = ce_rgb(0xF8F8F2);
        ed->colors[COL_TOK_BASE + TOK_KEYWORD]   = ce_rgb(0xFF79C6);
        ed->colors[COL_TOK_BASE + TOK_TYPE]      = ce_rgb(0x8BE9FD);
        ed->colors[COL_TOK_BASE + TOK_BUILTIN]   = ce_rgb(0x8BE9FD);
        ed->colors[COL_TOK_BASE + TOK_STRING]    = ce_rgb(0xF1FA8C);
        ed->colors[COL_TOK_BASE + TOK_COMMENT]   = ce_rgb(0x6272A4);
        ed->colors[COL_TOK_BASE + TOK_NUMBER]    = ce_rgb(0xBD93F9);
        ed->colors[COL_TOK_BASE + TOK_OPERATOR]  = ce_rgb(0xFF79C6);
        ed->colors[COL_TOK_BASE + TOK_FUNC]      = ce_rgb(0x50FA7B);
        ed->colors[COL_TOK_BASE + TOK_DECORATOR] = ce_rgb(0xFFB86C);
        ed->colors[COL_TOK_BASE + TOK_TAG]       = ce_rgb(0xFF79C6);
        ed->colors[COL_TOK_BASE + TOK_ATTR]      = ce_rgb(0x50FA7B);
    } else if (_stricmp(name, "nord") == 0) {
        ed->colors[COL_BG]                  = ce_rgb(0x2E3440);
        ed->colors[COL_FG]                  = ce_rgb(0xD8DEE9);
        ed->colors[COL_GUTTER_BG]           = ce_rgb(0x292E39);
        ed->colors[COL_GUTTER_FG]           = ce_rgb(0x616E88);
        ed->colors[COL_GUTTER_ACTIVE]       = ce_rgb(0xECEFF4);
        ed->colors[COL_GUTTER_SEP]          = ce_rgb(0x3B4252);
        ed->colors[COL_ACTIVE_LINE]         = ce_rgb(0x3B4252);
        ed->colors[COL_SELECTION]           = ce_rgb(0x434C5E);
        ed->colors[COL_CARET]               = ce_rgb(0xECEFF4);
        ed->colors[COL_INDENT_GUIDE]        = ce_rgb(0x3B4252);
        ed->colors[COL_BRACKET_BG]          = ce_rgb(0x4C566A);
        ed->colors[COL_SEARCH_BG]           = ce_rgb(0x584E38);
        ed->colors[COL_SEARCH_ACTIVE]       = ce_rgb(0x8A7643);
        ed->colors[COL_TOK_BASE + TOK_PLAIN]     = ce_rgb(0xD8DEE9);
        ed->colors[COL_TOK_BASE + TOK_KEYWORD]   = ce_rgb(0x81A1C1);
        ed->colors[COL_TOK_BASE + TOK_TYPE]      = ce_rgb(0x8FBCBB);
        ed->colors[COL_TOK_BASE + TOK_BUILTIN]   = ce_rgb(0x88C0D0);
        ed->colors[COL_TOK_BASE + TOK_STRING]    = ce_rgb(0xA3BE8C);
        ed->colors[COL_TOK_BASE + TOK_COMMENT]   = ce_rgb(0x616E88);
        ed->colors[COL_TOK_BASE + TOK_NUMBER]    = ce_rgb(0xB48EAD);
        ed->colors[COL_TOK_BASE + TOK_OPERATOR]  = ce_rgb(0x81A1C1);
        ed->colors[COL_TOK_BASE + TOK_FUNC]      = ce_rgb(0x88C0D0);
        ed->colors[COL_TOK_BASE + TOK_DECORATOR] = ce_rgb(0xD08770);
        ed->colors[COL_TOK_BASE + TOK_TAG]       = ce_rgb(0x81A1C1);
        ed->colors[COL_TOK_BASE + TOK_ATTR]      = ce_rgb(0x8FBCBB);
    } else {
        /* Default: VS Code Dark+ */
        ed->colors[COL_BG]                  = ce_rgb(0x1E1E1E);
        ed->colors[COL_FG]                  = ce_rgb(0xD4D4D4);
        ed->colors[COL_GUTTER_BG]           = ce_rgb(0x1B1B1B);
        ed->colors[COL_GUTTER_FG]           = ce_rgb(0x6E7681);
        ed->colors[COL_GUTTER_ACTIVE]       = ce_rgb(0xE0E0E0);
        ed->colors[COL_GUTTER_SEP]          = ce_rgb(0x2D2D30);
        ed->colors[COL_ACTIVE_LINE]         = ce_rgb(0x28282C);
        ed->colors[COL_SELECTION]           = ce_rgb(0x264F78);
        ed->colors[COL_CARET]               = ce_rgb(0xAEAFAD);
        ed->colors[COL_INDENT_GUIDE]        = ce_rgb(0x333338);
        ed->colors[COL_BRACKET_BG]          = ce_rgb(0x3B4A5A);
        ed->colors[COL_SEARCH_BG]           = ce_rgb(0x515C6A);
        ed->colors[COL_SEARCH_ACTIVE]       = ce_rgb(0x9E6A03);
        ed->colors[COL_TOK_BASE + TOK_PLAIN]     = ce_rgb(0xD4D4D4);
        ed->colors[COL_TOK_BASE + TOK_KEYWORD]   = ce_rgb(0x569CD6);
        ed->colors[COL_TOK_BASE + TOK_TYPE]      = ce_rgb(0x4EC9B0);
        ed->colors[COL_TOK_BASE + TOK_BUILTIN]   = ce_rgb(0xDCDCAA);
        ed->colors[COL_TOK_BASE + TOK_STRING]    = ce_rgb(0xCE9178);
        ed->colors[COL_TOK_BASE + TOK_COMMENT]   = ce_rgb(0x6A9955);
        ed->colors[COL_TOK_BASE + TOK_NUMBER]    = ce_rgb(0xB5CEA8);
        ed->colors[COL_TOK_BASE + TOK_OPERATOR]  = ce_rgb(0xC586C0);
        ed->colors[COL_TOK_BASE + TOK_FUNC]      = ce_rgb(0xDCDCAA);
        ed->colors[COL_TOK_BASE + TOK_DECORATOR] = ce_rgb(0xC586C0);
        ed->colors[COL_TOK_BASE + TOK_TAG]       = ce_rgb(0x569CD6);
        ed->colors[COL_TOK_BASE + TOK_ATTR]      = ce_rgb(0x9CDCFE);
    }
}

/* =========================================================================
 * Built-in Incremental Multi-Language Lexer (also exported to Scintilla!)
 * ========================================================================= */
static int ce_word_in_list(const char* word, int wlen, const char* const* list, int ci) {
    for (int i = 0; list[i]; ++i) {
        const char* k = list[i];
        int klen = (int)strlen(k);
        if (klen != wlen) continue;
        if (ci) {
            int eq = 1;
            for (int j = 0; j < wlen; ++j) {
                if (tolower((unsigned char)word[j]) != tolower((unsigned char)k[j])) { eq = 0; break; }
            }
            if (eq) return 1;
        } else {
            if (memcmp(word, k, (size_t)wlen) == 0) return 1;
        }
    }
    return 0;
}

static int ce_word_in_pipe(const char* word, int wlen, const char* pipe) {
    if (!pipe || !*pipe) return 0;
    const char* p = pipe;
    while (*p) {
        const char* bar = strchr(p, '|');
        int seg = bar ? (int)(bar - p) : (int)strlen(p);
        if (seg == wlen && memcmp(word, p, (size_t)wlen) == 0) return 1;
        if (!bar) break;
        p = bar + 1;
    }
    return 0;
}

static const char* const KW_NEWPY[] = {
    "def","end","class","struct","enum","match","case","extern","from","import",
    "as","if","elif","else","for","in","while","break","continue","return","yield",
    "pass","try","except","finally","raise","with","lambda","and","or","not","is",
    "True","False","None","self","async","await","global","nonlocal","del","assert", NULL
};
static const char* const TY_NEWPY[] = {
    "int","float","str","bool","bytes","ptr","void","list","dict","tuple","set","any","Self", NULL
};
static const char* const BI_NEWPY[] = {
    "print","len","range","fn_ptr","str","int","float","bool","abs","min","max",
    "sum","any","all","enumerate","zip","reversed","sorted","map","filter","input",
    "isinstance","typeof","chr","ord","hex","bin","round","pow","divmod","open", NULL
};

static const char* const KW_C[] = {
    "auto","break","case","const","continue","default","do","else","enum","extern",
    "for","goto","if","inline","register","restrict","return","sizeof","static",
    "struct","switch","typedef","union","volatile","while","class","namespace",
    "template","typename","public","private","protected","virtual","override","new",
    "delete","try","catch","throw","using","constexpr","nullptr","true","false","this", NULL
};
static const char* const TY_C[] = {
    "void","char","short","int","long","float","double","signed","unsigned","bool",
    "size_t","int8_t","int16_t","int32_t","int64_t","uint8_t","uint16_t","uint32_t",
    "uint64_t","intptr_t","uintptr_t","HWND","HDC","LRESULT","WPARAM","LPARAM",
    "BOOL","DWORD","BYTE","COLORREF","string","vector","map", NULL
};

static const char* const KW_JS[] = {
    "async","await","break","case","catch","class","const","continue","debugger",
    "default","delete","do","else","export","extends","false","finally","for",
    "from","function","if","import","in","instanceof","interface","let","new",
    "null","of","private","protected","public","readonly","return","static","super",
    "switch","this","throw","true","try","type","typeof","undefined","var","void",
    "while","with","yield", NULL
};
static const char* const TY_JS[] = {
    "number","string","boolean","object","any","unknown","never","Array","Promise",
    "Map","Set","Record","Date","RegExp","Error","Console", NULL
};

static const char* const KW_SQL[] = {
    "SELECT","FROM","WHERE","INSERT","INTO","VALUES","UPDATE","SET","DELETE",
    "CREATE","TABLE","DROP","ALTER","ADD","INDEX","VIEW","JOIN","INNER","LEFT",
    "RIGHT","OUTER","FULL","ON","GROUP","BY","ORDER","ASC","DESC","HAVING",
    "LIMIT","OFFSET","AS","AND","OR","NOT","NULL","IS","IN","LIKE","BETWEEN",
    "EXISTS","CASE","WHEN","THEN","ELSE","END","DISTINCT","UNION","ALL",
    "PRIMARY","KEY","FOREIGN","REFERENCES","UNIQUE","CHECK","DEFAULT","BEGIN",
    "COMMIT","ROLLBACK","TRANSACTION","PRAGMA","EXPLAIN","WITH", NULL
};
static const char* const TY_SQL[] = {
    "INT","INTEGER","BIGINT","SMALLINT","TINYINT","REAL","FLOAT","DOUBLE",
    "NUMERIC","DECIMAL","TEXT","VARCHAR","CHAR","BLOB","BOOLEAN","BOOL","DATE",
    "TIME","DATETIME","TIMESTAMP","JSON","UUID", NULL
};

static int ce_is_ident_start(char c) {
    unsigned char u = (unsigned char)c;
    return isalpha(u) || u == '_' || u >= 0x80;
}
static int ce_is_ident_char(char c) {
    unsigned char u = (unsigned char)c;
    return isalnum(u) || u == '_' || u >= 0x80;
}

/* Public helper so runtime/newpy_scintilla.c can reuse the exact same lexer! */
int np_codeedit_lex_line(
    int lang,
    const char* line,
    int len,
    int start_state,
    uint8_t* out_toks,
    const char* custom_kw,
    const char* custom_types,
    const char* custom_comment
) {
    for (int i = 0; i < len; ++i) out_toks[i] = TOK_PLAIN;
    if (lang == LANG_PLAIN || len <= 0) return LEX_NORMAL;

    int state = start_state;
    int i = 0;

    if (lang == LANG_HTML) {
        while (i < len) {
            if (state == LEX_HTML_COMMENT) {
                int s = i;
                while (i < len) {
                    if (i + 2 < len && line[i] == '-' && line[i + 1] == '-' && line[i + 2] == '>') {
                        i += 3; state = LEX_NORMAL; break;
                    }
                    i++;
                }
                for (int k = s; k < i; ++k) out_toks[k] = TOK_COMMENT;
                continue;
            }
            if (line[i] == '<') {
                if (i + 3 < len && memcmp(line + i, "<!--", 4) == 0) {
                    state = LEX_HTML_COMMENT;
                    int s = i; i += 4;
                    while (i < len) {
                        if (i + 2 < len && line[i] == '-' && line[i + 1] == '-' && line[i + 2] == '>') {
                            i += 3; state = LEX_NORMAL; break;
                        }
                        i++;
                    }
                    for (int k = s; k < i; ++k) out_toks[k] = TOK_COMMENT;
                    continue;
                }
                out_toks[i++] = TOK_OPERATOR;
                if (i < len && (line[i] == '/' || line[i] == '!')) out_toks[i++] = TOK_OPERATOR;
                while (i < len && (isalnum((unsigned char)line[i]) || line[i] == '-' || line[i] == ':')) {
                    out_toks[i++] = TOK_TAG;
                }
                while (i < len && line[i] != '>') {
                    if (isspace((unsigned char)line[i])) { i++; continue; }
                    if (line[i] == '/' && i + 1 < len && line[i + 1] == '>') {
                        out_toks[i++] = TOK_OPERATOR; break;
                    }
                    if (line[i] == '"' || line[i] == '\'') {
                        char q = line[i];
                        out_toks[i++] = TOK_STRING;
                        while (i < len && line[i] != q) out_toks[i++] = TOK_STRING;
                        if (i < len) out_toks[i++] = TOK_STRING;
                        continue;
                    }
                    if (line[i] == '=') { out_toks[i++] = TOK_OPERATOR; continue; }
                    if (isalpha((unsigned char)line[i]) || line[i] == '_' || line[i] == '-') {
                        while (i < len && (isalnum((unsigned char)line[i]) || line[i] == '_' || line[i] == '-' || line[i] == ':')) {
                            out_toks[i++] = TOK_ATTR;
                        }
                        continue;
                    }
                    i++;
                }
                if (i < len && line[i] == '>') out_toks[i++] = TOK_OPERATOR;
                continue;
            }
            if (line[i] == '&') {
                int s = i++;
                while (i < len && i - s < 10 && (isalnum((unsigned char)line[i]) || line[i] == '#')) i++;
                if (i < len && line[i] == ';') {
                    i++;
                    for (int k = s; k < i; ++k) out_toks[k] = TOK_DECORATOR;
                    continue;
                }
                i = s + 1;
                continue;
            }
            i++;
        }
        return state;
    }

    int is_py_like = (lang == LANG_NEWPY || lang == LANG_PYTHON);
    int is_c_like  = (lang == LANG_C || lang == LANG_JS);

    while (i < len) {
        /* Continuing multi-line state */
        if (state == LEX_BLOCK_COMMENT) {
            int s = i;
            while (i < len) {
                if (i + 1 < len && line[i] == '*' && line[i + 1] == '/') {
                    i += 2; state = LEX_NORMAL; break;
                }
                i++;
            }
            for (int k = s; k < i; ++k) out_toks[k] = TOK_COMMENT;
            continue;
        }
        if (state == LEX_TRIPLE_DQUOTE || state == LEX_TRIPLE_SQUOTE) {
            char q = (state == LEX_TRIPLE_DQUOTE) ? '"' : '\'';
            int s = i;
            while (i < len) {
                if (line[i] == '\\' && i + 1 < len) { i += 2; continue; }
                if (i + 2 < len && line[i] == q && line[i + 1] == q && line[i + 2] == q) {
                    i += 3; state = LEX_NORMAL; break;
                }
                i++;
            }
            for (int k = s; k < i; ++k) out_toks[k] = TOK_STRING;
            continue;
        }
        if (state == LEX_BACKTICK) {
            int s = i;
            while (i < len) {
                if (line[i] == '\\' && i + 1 < len) { i += 2; continue; }
                if (line[i] == '`') { i++; state = LEX_NORMAL; break; }
                i++;
            }
            for (int k = s; k < i; ++k) out_toks[k] = TOK_STRING;
            continue;
        }

        char c = line[i];

        /* Whitespace */
        if (c == ' ' || c == '\t' || c == '\r') { i++; continue; }

        /* Line comments */
        if (is_py_like && c == '#') {
            for (int k = i; k < len; ++k) out_toks[k] = TOK_COMMENT;
            break;
        }
        if (is_c_like && c == '/' && i + 1 < len && line[i + 1] == '/') {
            for (int k = i; k < len; ++k) out_toks[k] = TOK_COMMENT;
            break;
        }
        if (lang == LANG_SQL && c == '-' && i + 1 < len && line[i + 1] == '-') {
            for (int k = i; k < len; ++k) out_toks[k] = TOK_COMMENT;
            break;
        }
        if (lang == LANG_CUSTOM && custom_comment && custom_comment[0]) {
            int cl = (int)strlen(custom_comment);
            if (i + cl <= len && memcmp(line + i, custom_comment, (size_t)cl) == 0) {
                for (int k = i; k < len; ++k) out_toks[k] = TOK_COMMENT;
                break;
            }
        }

        /* Block comments */
        if ((is_c_like || lang == LANG_SQL) && c == '/' && i + 1 < len && line[i + 1] == '*') {
            state = LEX_BLOCK_COMMENT;
            out_toks[i++] = TOK_COMMENT;
            out_toks[i++] = TOK_COMMENT;
            continue;
        }

        /* C preprocessor directive */
        if (lang == LANG_C && c == '#') {
            int only_ws = 1;
            for (int k = 0; k < i; ++k) if (!isspace((unsigned char)line[k])) { only_ws = 0; break; }
            if (only_ws) {
                out_toks[i++] = TOK_DECORATOR;
                while (i < len && isspace((unsigned char)line[i])) i++;
                while (i < len && ce_is_ident_char(line[i])) out_toks[i++] = TOK_DECORATOR;
                continue;
            }
        }

        /* Decorators in NewPy/Python/TS */
        if ((is_py_like || lang == LANG_JS) && c == '@') {
            out_toks[i++] = TOK_DECORATOR;
            while (i < len && (ce_is_ident_char(line[i]) || line[i] == '.')) out_toks[i++] = TOK_DECORATOR;
            continue;
        }

        /* String prefixes f/r/b in NewPy/Python */
        if (is_py_like && (c == 'f' || c == 'r' || c == 'b' || c == 'F' || c == 'R' || c == 'B') &&
            i + 1 < len && (line[i + 1] == '"' || line[i + 1] == '\'')) {
            out_toks[i++] = TOK_STRING;
            c = line[i];
        }

        /* Triple-quoted strings */
        if (is_py_like && (c == '"' || c == '\'') && i + 2 < len && line[i + 1] == c && line[i + 2] == c) {
            state = (c == '"') ? LEX_TRIPLE_DQUOTE : LEX_TRIPLE_SQUOTE;
            out_toks[i++] = TOK_STRING;
            out_toks[i++] = TOK_STRING;
            out_toks[i++] = TOK_STRING;
            continue;
        }

        /* JS template literal */
        if (lang == LANG_JS && c == '`') {
            state = LEX_BACKTICK;
            out_toks[i++] = TOK_STRING;
            continue;
        }

        /* Single-line strings */
        if (c == '"' || c == '\'') {
            int s = i++;
            while (i < len) {
                if (line[i] == '\\' && i + 1 < len) { i += 2; continue; }
                if (line[i] == c) { i++; break; }
                i++;
            }
            uint8_t tok = TOK_STRING;
            if (lang == LANG_JSON && c == '"') {
                int j = i;
                while (j < len && isspace((unsigned char)line[j])) j++;
                if (j < len && line[j] == ':') tok = TOK_ATTR;
            }
            for (int k = s; k < i; ++k) out_toks[k] = tok;
            continue;
        }

        /* Numbers */
        if (isdigit((unsigned char)c) || (c == '.' && i + 1 < len && isdigit((unsigned char)line[i + 1]))) {
            int s = i++;
            if (c == '0' && i < len && (line[i] == 'x' || line[i] == 'X' || line[i] == 'b' || line[i] == 'B')) {
                i++;
                while (i < len && (isxdigit((unsigned char)line[i]) || line[i] == '_')) i++;
            } else {
                while (i < len && (isdigit((unsigned char)line[i]) || line[i] == '.' || line[i] == '_')) i++;
                if (i < len && (line[i] == 'e' || line[i] == 'E')) {
                    i++;
                    if (i < len && (line[i] == '+' || line[i] == '-')) i++;
                    while (i < len && isdigit((unsigned char)line[i])) i++;
                }
            }
            for (int k = s; k < i; ++k) out_toks[k] = TOK_NUMBER;
            continue;
        }

        /* Identifiers / Keywords / Types / Functions */
        if (ce_is_ident_start(c)) {
            int s = i++;
            while (i < len && ce_is_ident_char(line[i])) i++;
            int wlen = i - s;
            uint8_t tok = TOK_PLAIN;

            if (lang == LANG_NEWPY || lang == LANG_PYTHON) {
                if (ce_word_in_list(line + s, wlen, KW_NEWPY, 0)) tok = TOK_KEYWORD;
                else if (ce_word_in_list(line + s, wlen, TY_NEWPY, 0)) tok = TOK_TYPE;
                else if (ce_word_in_list(line + s, wlen, BI_NEWPY, 0)) tok = TOK_BUILTIN;
            } else if (lang == LANG_C) {
                if (ce_word_in_list(line + s, wlen, KW_C, 0)) tok = TOK_KEYWORD;
                else if (ce_word_in_list(line + s, wlen, TY_C, 0)) tok = TOK_TYPE;
            } else if (lang == LANG_JS) {
                if (ce_word_in_list(line + s, wlen, KW_JS, 0)) tok = TOK_KEYWORD;
                else if (ce_word_in_list(line + s, wlen, TY_JS, 0)) tok = TOK_TYPE;
            } else if (lang == LANG_JSON) {
                if ((wlen == 4 && memcmp(line + s, "true", 4) == 0) ||
                    (wlen == 5 && memcmp(line + s, "false", 5) == 0) ||
                    (wlen == 4 && memcmp(line + s, "null", 4) == 0)) {
                    tok = TOK_KEYWORD;
                }
            } else if (lang == LANG_SQL) {
                if (ce_word_in_list(line + s, wlen, KW_SQL, 1)) tok = TOK_KEYWORD;
                else if (ce_word_in_list(line + s, wlen, TY_SQL, 1)) tok = TOK_TYPE;
            } else if (lang == LANG_CUSTOM) {
                if (ce_word_in_pipe(line + s, wlen, custom_kw)) tok = TOK_KEYWORD;
                else if (ce_word_in_pipe(line + s, wlen, custom_types)) tok = TOK_TYPE;
            }

            if (tok == TOK_PLAIN) {
                int j = i;
                while (j < len && line[j] == ' ') j++;
                if (j < len && line[j] == '(') tok = TOK_FUNC;
                else if (isupper((unsigned char)line[s]) && wlen > 1 && lang != LANG_SQL) {
                    /* PascalCase heuristic for class/type names */
                    int has_lower = 0;
                    for (int k = s + 1; k < i; ++k) if (islower((unsigned char)line[k])) { has_lower = 1; break; }
                    if (has_lower) tok = TOK_TYPE;
                }
            }

            for (int k = s; k < i; ++k) out_toks[k] = tok;
            continue;
        }

        /* Operators */
        if (strchr("+-*/%=!<>&|^~?:.", c)) {
            out_toks[i++] = TOK_OPERATOR;
            continue;
        }

        i++;
    }
    return state;
}

int np_codeedit_parse_lang(const char* lang) {
    if (!lang || !*lang) return LANG_PLAIN;
    if (_stricmp(lang, "newpy") == 0 || _stricmp(lang, "np") == 0) return LANG_NEWPY;
    if (_stricmp(lang, "python") == 0 || _stricmp(lang, "py") == 0) return LANG_PYTHON;
    if (_stricmp(lang, "c") == 0 || _stricmp(lang, "cpp") == 0 || _stricmp(lang, "c++") == 0 || _stricmp(lang, "h") == 0) return LANG_C;
    if (_stricmp(lang, "js") == 0 || _stricmp(lang, "javascript") == 0 || _stricmp(lang, "ts") == 0 || _stricmp(lang, "typescript") == 0) return LANG_JS;
    if (_stricmp(lang, "json") == 0) return LANG_JSON;
    if (_stricmp(lang, "sql") == 0) return LANG_SQL;
    if (_stricmp(lang, "html") == 0 || _stricmp(lang, "xml") == 0 || _stricmp(lang, "htm") == 0 || _stricmp(lang, "manifest") == 0) return LANG_HTML;
    if (_stricmp(lang, "custom") == 0) return LANG_CUSTOM;
    return LANG_PLAIN;
}

/* =========================================================================
 * Line Buffer Management
 * ========================================================================= */
static void ce_line_init(CeLine* l, const char* s, int len) {
    if (len < 0) len = 0;
    l->cap = len + 16;
    l->data = (char*)malloc((size_t)l->cap);
    if (len > 0 && s) memcpy(l->data, s, (size_t)len);
    l->data[len] = '\0';
    l->len = len;
    l->end_state = LEX_NORMAL;
    l->marker = 0;
}

static void ce_line_reserve(CeLine* l, int need) {
    if (need + 1 <= l->cap) return;
    int nc = l->cap ? l->cap * 2 : 32;
    while (nc < need + 1) nc *= 2;
    char* nd = (char*)realloc(l->data, (size_t)nc);
    if (nd) { l->data = nd; l->cap = nc; }
}

static void ce_ensure_lines(CeEditor* ed, int need) {
    if (need <= ed->line_cap) return;
    int nc = ed->line_cap ? ed->line_cap * 2 : 64;
    while (nc < need) nc *= 2;
    CeLine* nl = (CeLine*)realloc(ed->lines, (size_t)nc * sizeof(CeLine));
    if (nl) { ed->lines = nl; ed->line_cap = nc; }
}

static void ce_clear_lines(CeEditor* ed) {
    for (int i = 0; i < ed->line_count; ++i) free(ed->lines[i].data);
    ed->line_count = 0;
}

static void ce_relex_from(CeEditor* ed, int start_line) {
    if (start_line < 0) start_line = 0;
    int state = (start_line > 0) ? ed->lines[start_line - 1].end_state : LEX_NORMAL;
    uint8_t stack_buf[512];
    for (int i = start_line; i < ed->line_count; ++i) {
        CeLine* l = &ed->lines[i];
        uint8_t* tok = (l->len <= (int)sizeof(stack_buf)) ? stack_buf : (uint8_t*)malloc((size_t)l->len);
        int ns = np_codeedit_lex_line(ed->language, l->data, l->len, state, tok,
                                      ed->custom_kw, ed->custom_types, ed->custom_comment);
        if (tok != stack_buf) free(tok);
        int prev_end = l->end_state;
        l->end_state = ns;
        state = ns;
        if (i > start_line && ns == prev_end) break;
    }
}

static void ce_relex_all(CeEditor* ed) {
    int state = LEX_NORMAL;
    uint8_t stack_buf[512];
    for (int i = 0; i < ed->line_count; ++i) {
        CeLine* l = &ed->lines[i];
        uint8_t* tok = (l->len <= (int)sizeof(stack_buf)) ? stack_buf : (uint8_t*)malloc((size_t)l->len);
        state = np_codeedit_lex_line(ed->language, l->data, l->len, state, tok,
                                     ed->custom_kw, ed->custom_types, ed->custom_comment);
        if (tok != stack_buf) free(tok);
        l->end_state = state;
    }
}

static char* ce_get_all_text_c(CeEditor* ed) {
    size_t total = 0;
    for (int i = 0; i < ed->line_count; ++i) total += (size_t)ed->lines[i].len + 1;
    char* out = (char*)malloc(total + 1);
    if (!out) return ce_strdup_c("");
    char* p = out;
    for (int i = 0; i < ed->line_count; ++i) {
        if (ed->lines[i].len > 0) {
            memcpy(p, ed->lines[i].data, (size_t)ed->lines[i].len);
            p += ed->lines[i].len;
        }
        if (i + 1 < ed->line_count) *p++ = '\n';
    }
    *p = '\0';
    return out;
}

static void ce_load_text_internal(CeEditor* ed, const char* text) {
    ce_clear_lines(ed);
    if (!text) text = "";
    const char* p = text;
    while (1) {
        const char* nl = strchr(p, '\n');
        int len = nl ? (int)(nl - p) : (int)strlen(p);
        if (len > 0 && p[len - 1] == '\r') len--;
        ce_ensure_lines(ed, ed->line_count + 1);
        ce_line_init(&ed->lines[ed->line_count++], p, len);
        if (!nl) break;
        p = nl + 1;
    }
    if (ed->line_count == 0) {
        ce_ensure_lines(ed, 1);
        ce_line_init(&ed->lines[ed->line_count++], "", 0);
    }
    ce_relex_all(ed);
}

/* =========================================================================
 * Undo / Redo Stack
 * ========================================================================= */
static void ce_clear_redo(CeEditor* ed) {
    for (int i = 0; i < ed->redo_len; ++i) free(ed->redo_stack[i].text);
    ed->redo_len = 0;
}

static void ce_clear_undo(CeEditor* ed) {
    for (int i = 0; i < ed->undo_len; ++i) free(ed->undo_stack[i].text);
    ed->undo_len = 0;
    ce_clear_redo(ed);
}

static void ce_push_undo(CeEditor* ed) {
    ce_clear_redo(ed);
    if (ed->undo_len >= CE_MAX_UNDO) {
        free(ed->undo_stack[0].text);
        memmove(&ed->undo_stack[0], &ed->undo_stack[1], (CE_MAX_UNDO - 1) * sizeof(CeUndoSnap));
        ed->undo_len = CE_MAX_UNDO - 1;
    }
    CeUndoSnap* s = &ed->undo_stack[ed->undo_len++];
    s->text = ce_get_all_text_c(ed);
    s->cur_line = ed->cur_line; s->cur_col = ed->cur_col;
    s->anc_line = ed->anc_line; s->anc_col = ed->anc_col;
}

/* =========================================================================
 * Metrics, Scrollbars, Selection & Editing Helpers
 * ========================================================================= */
static void ce_update_metrics(CeEditor* ed) {
    if (ed->font) DeleteObject(ed->font);
    if (ed->font_bold) DeleteObject(ed->font_bold);
    HDC hdc = GetDC(ed->hwnd);
    int dpi_y = hdc ? GetDeviceCaps(hdc, LOGPIXELSY) : 96;
    int px_h = -MulDiv(ed->font_size, dpi_y, 72);
    wchar_t* wf = ce_u8_to_w(ed->font_family, -1, NULL);
    ed->font = CreateFontW(px_h, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, wf);
    ed->font_bold = CreateFontW(px_h, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, wf);
    free(wf);
    if (hdc) {
        HFONT old = (HFONT)SelectObject(hdc, ed->font);
        TEXTMETRICW tm;
        GetTextMetricsW(hdc, &tm);
        ed->char_w = tm.tmAveCharWidth > 0 ? tm.tmAveCharWidth : 8;
        ed->line_h = (tm.tmHeight + tm.tmExternalLeading) + 4;
        if (ed->line_h < 14) ed->line_h = 14;
        SelectObject(hdc, old);
        ReleaseDC(ed->hwnd, hdc);
    } else {
        ed->char_w = 8;
        ed->line_h = 18;
    }
}

static int ce_calc_gutter(CeEditor* ed) {
    if (!ed->show_line_numbers) return 18;
    int digits = 1, n = ed->line_count;
    while (n >= 10) { digits++; n /= 10; }
    if (digits < 3) digits = 3;
    return 20 + digits * ed->char_w + 14;
}

static void ce_clamp_pos(CeEditor* ed, int* line, int* col) {
    if (*line < 0) *line = 0;
    if (*line >= ed->line_count) *line = ed->line_count - 1;
    if (*col < 0) *col = 0;
    if (*col > ed->lines[*line].len) *col = ed->lines[*line].len;
}

static int ce_has_sel(CeEditor* ed) {
    return ed->cur_line != ed->anc_line || ed->cur_col != ed->anc_col;
}

static void ce_get_sel_ordered(CeEditor* ed, int* l1, int* c1, int* l2, int* c2) {
    if (ed->anc_line < ed->cur_line || (ed->anc_line == ed->cur_line && ed->anc_col <= ed->cur_col)) {
        *l1 = ed->anc_line; *c1 = ed->anc_col;
        *l2 = ed->cur_line; *c2 = ed->cur_col;
    } else {
        *l1 = ed->cur_line; *c1 = ed->cur_col;
        *l2 = ed->anc_line; *c2 = ed->anc_col;
    }
}

static int ce_col_to_visual(CeEditor* ed, int line, int col) {
    if (line < 0 || line >= ed->line_count) return 0;
    const char* s = ed->lines[line].data;
    int len = ed->lines[line].len;
    if (col > len) col = len;
    int vis = 0;
    for (int i = 0; i < col; ) {
        if (s[i] == '\t') {
            vis += ed->tab_size - (vis % ed->tab_size);
            i++;
        } else {
            /* Step one UTF-8 codepoint */
            unsigned char u = (unsigned char)s[i];
            int step = (u < 0x80) ? 1 : (u < 0xE0) ? 2 : (u < 0xF0) ? 3 : 4;
            i += step;
            vis++;
        }
    }
    return vis;
}

static int ce_visual_to_col(CeEditor* ed, int line, int target_vis) {
    if (line < 0 || line >= ed->line_count) return 0;
    const char* s = ed->lines[line].data;
    int len = ed->lines[line].len;
    int vis = 0, i = 0;
    while (i < len) {
        int next_vis, step;
        if (s[i] == '\t') {
            next_vis = vis + (ed->tab_size - (vis % ed->tab_size));
            step = 1;
        } else {
            unsigned char u = (unsigned char)s[i];
            step = (u < 0x80) ? 1 : (u < 0xE0) ? 2 : (u < 0xF0) ? 3 : 4;
            if (i + step > len) step = len - i;
            next_vis = vis + 1;
        }
        if (target_vis < (vis + next_vis + 1) / 2) break;
        vis = next_vis;
        i += step;
    }
    return i;
}

#define CE_SB_SIZE 10

static void ce_update_scrollbars(CeEditor* ed) {
    if (!ed->hwnd) return;
    RECT rc; GetClientRect(ed->hwnd, &rc);
    int vh = (rc.bottom - rc.top) - CE_SB_SIZE;
    int vw = (rc.right - rc.left) - CE_SB_SIZE;
    if (vh < ed->line_h) vh = ed->line_h;
    int vis_lines = vh / ed->line_h;
    if (vis_lines < 1) vis_lines = 1;

    int max_y = ed->line_count - 1;
    if (max_y < 0) max_y = 0;
    if (ed->scroll_y > max_y) ed->scroll_y = max_y;
    if (ed->scroll_y < 0) ed->scroll_y = 0;

    int max_vis = 40;
    int end_l = ed->scroll_y + vis_lines + 10;
    if (end_l > ed->line_count) end_l = ed->line_count;
    for (int i = ed->scroll_y; i < end_l; ++i) {
        int v = ce_col_to_visual(ed, i, ed->lines[i].len);
        if (v + 6 > max_vis) max_vis = v + 6;
    }
    int gutter = ce_calc_gutter(ed);
    int text_w = vw - gutter;
    if (text_w < 40) text_w = 40;
    int max_x = max_vis * ed->char_w - text_w;
    if (max_x < 0) max_x = 0;
    if (ed->scroll_x > max_x) ed->scroll_x = max_x;
    if (ed->scroll_x < 0) ed->scroll_x = 0;

    ed->sb_max_y = max_y;
    ed->sb_vis_lines = vis_lines;
    ed->sb_max_x = max_x;
    ed->sb_text_w = text_w;
}

static COLORREF ce_blend_color(COLORREF a, COLORREF b, int num, int den) {
    int r = (GetRValue(a) * (den - num) + GetRValue(b) * num) / den;
    int g = (GetGValue(a) * (den - num) + GetGValue(b) * num) / den;
    int bl = (GetBValue(a) * (den - num) + GetBValue(b) * num) / den;
    return RGB(r, g, bl);
}

static int ce_vscroll_thumb(CeEditor* ed, int w, int h, RECT* out) {
    int track_h = h - CE_SB_SIZE;
    if (track_h < 20 || ed->line_count <= ed->sb_vis_lines) return 0;
    int total = ed->line_count + ed->sb_vis_lines / 2;
    if (total < 1) total = 1;
    int th = (ed->sb_vis_lines * track_h) / total;
    if (th < 28) th = 28;
    if (th > track_h) th = track_h;
    int travel = track_h - th;
    int max_y = ed->sb_max_y > 0 ? ed->sb_max_y : 1;
    int ty = (travel > 0) ? (ed->scroll_y * travel) / max_y : 0;
    if (ty > travel) ty = travel;
    out->left = w - CE_SB_SIZE + 2;
    out->right = w - 2;
    out->top = ty + 1;
    out->bottom = ty + th - 1;
    return 1;
}

static int ce_hscroll_thumb(CeEditor* ed, int w, int h, RECT* out) {
    int gutter = ce_calc_gutter(ed);
    int track_x = gutter;
    int track_w = (w - CE_SB_SIZE) - track_x;
    if (track_w < 20 || ed->sb_max_x <= 0) return 0;
    int total = ed->sb_text_w + ed->sb_max_x;
    if (total < 1) total = 1;
    int tw = (ed->sb_text_w * track_w) / total;
    if (tw < 28) tw = 28;
    if (tw > track_w) tw = track_w;
    int travel = track_w - tw;
    int tx = (travel > 0) ? (ed->scroll_x * travel) / ed->sb_max_x : 0;
    if (tx > travel) tx = travel;
    out->left = track_x + tx + 1;
    out->right = track_x + tx + tw - 1;
    out->top = h - CE_SB_SIZE + 2;
    out->bottom = h - 2;
    return 1;
}

static void ce_ensure_caret_visible(CeEditor* ed) {
    if (!ed->hwnd) return;
    RECT rc; GetClientRect(ed->hwnd, &rc);
    int vh = rc.bottom - rc.top;
    int vw = rc.right - rc.left;
    int vis_lines = vh / ed->line_h;
    if (vis_lines < 1) vis_lines = 1;
    if (ed->cur_line < ed->scroll_y) ed->scroll_y = ed->cur_line;
    else if (ed->cur_line >= ed->scroll_y + vis_lines) ed->scroll_y = ed->cur_line - vis_lines + 1;
    if (ed->scroll_y < 0) ed->scroll_y = 0;

    int gutter = ce_calc_gutter(ed);
    int text_w = vw - gutter - 12;
    if (text_w < 40) text_w = 40;
    int cx = ce_col_to_visual(ed, ed->cur_line, ed->cur_col) * ed->char_w;
    if (cx < ed->scroll_x) ed->scroll_x = cx > 24 ? cx - 24 : 0;
    else if (cx > ed->scroll_x + text_w) ed->scroll_x = cx - text_w + 24;
    if (ed->scroll_x < 0) ed->scroll_x = 0;
    ce_update_scrollbars(ed);
}

static void ce_notify_cursor(CeEditor* ed) {
    if (!ed->suppress_callbacks && ed->on_cursor) {
        ed->on_cursor((int64_t)(ed->cur_line + 1), (int64_t)(ed->cur_col + 1));
    }
}

static void ce_notify_change(CeEditor* ed) {
    if (!ed->suppress_callbacks && ed->on_change) {
        ed->on_change();
    }
}

static void ce_delete_selection_no_undo(CeEditor* ed) {
    if (!ce_has_sel(ed)) return;
    int l1, c1, l2, c2;
    ce_get_sel_ordered(ed, &l1, &c1, &l2, &c2);
    if (l1 == l2) {
        CeLine* l = &ed->lines[l1];
        memmove(l->data + c1, l->data + c2, (size_t)(l->len - c2 + 1));
        l->len -= (c2 - c1);
    } else {
        CeLine* first = &ed->lines[l1];
        CeLine* last = &ed->lines[l2];
        int tail = last->len - c2;
        ce_line_reserve(first, c1 + tail);
        memcpy(first->data + c1, last->data + c2, (size_t)(tail + 1));
        first->len = c1 + tail;
        for (int i = l1 + 1; i <= l2; ++i) free(ed->lines[i].data);
        int removed = l2 - l1;
        memmove(&ed->lines[l1 + 1], &ed->lines[l2 + 1],
                (size_t)(ed->line_count - (l2 + 1)) * sizeof(CeLine));
        ed->line_count -= removed;
    }
    ed->cur_line = ed->anc_line = l1;
    ed->cur_col = ed->anc_col = c1;
    ce_relex_from(ed, l1);
}

static void ce_insert_text_no_undo(CeEditor* ed, const char* text) {
    if (!text || !*text) return;
    if (ce_has_sel(ed)) ce_delete_selection_no_undo(ed);
    int start_line = ed->cur_line;
    const char* p = text;
    while (*p) {
        const char* nl = strchr(p, '\n');
        int chunk = nl ? (int)(nl - p) : (int)strlen(p);
        if (chunk > 0 && p[chunk - 1] == '\r') chunk--;
        CeLine* l = &ed->lines[ed->cur_line];
        ce_line_reserve(l, l->len + chunk);
        memmove(l->data + ed->cur_col + chunk, l->data + ed->cur_col,
                (size_t)(l->len - ed->cur_col + 1));
        if (chunk > 0) memcpy(l->data + ed->cur_col, p, (size_t)chunk);
        l->len += chunk;
        ed->cur_col += chunk;
        if (nl) {
            /* Split line at cur_col */
            ce_ensure_lines(ed, ed->line_count + 1);
            l = &ed->lines[ed->cur_line];
            int tail = l->len - ed->cur_col;
            memmove(&ed->lines[ed->cur_line + 2], &ed->lines[ed->cur_line + 1],
                    (size_t)(ed->line_count - (ed->cur_line + 1)) * sizeof(CeLine));
            ed->line_count++;
            ce_line_init(&ed->lines[ed->cur_line + 1], l->data + ed->cur_col, tail);
            l->len = ed->cur_col;
            l->data[l->len] = '\0';
            ed->cur_line++;
            ed->cur_col = 0;
            p = nl + 1;
        } else {
            break;
        }
    }
    ed->anc_line = ed->cur_line;
    ed->anc_col = ed->cur_col;
    ce_relex_from(ed, start_line);
}

static char* ce_get_selected_text_c(CeEditor* ed) {
    if (!ce_has_sel(ed)) return ce_strdup_c("");
    int l1, c1, l2, c2;
    ce_get_sel_ordered(ed, &l1, &c1, &l2, &c2);
    if (l1 == l2) {
        int n = c2 - c1;
        char* out = (char*)malloc((size_t)n + 1);
        memcpy(out, ed->lines[l1].data + c1, (size_t)n);
        out[n] = '\0';
        return out;
    }
    size_t total = (size_t)(ed->lines[l1].len - c1) + 1 + (size_t)c2 + 1;
    for (int i = l1 + 1; i < l2; ++i) total += (size_t)ed->lines[i].len + 1;
    char* out = (char*)malloc(total + 1);
    char* p = out;
    int first_n = ed->lines[l1].len - c1;
    if (first_n > 0) { memcpy(p, ed->lines[l1].data + c1, (size_t)first_n); p += first_n; }
    *p++ = '\n';
    for (int i = l1 + 1; i < l2; ++i) {
        if (ed->lines[i].len > 0) { memcpy(p, ed->lines[i].data, (size_t)ed->lines[i].len); p += ed->lines[i].len; }
        *p++ = '\n';
    }
    if (c2 > 0) { memcpy(p, ed->lines[l2].data, (size_t)c2); p += c2; }
    *p = '\0';
    return out;
}

static void ce_copy_clipboard(CeEditor* ed) {
    char* txt = ce_has_sel(ed) ? ce_get_selected_text_c(ed) : ce_strdup_c(ed->lines[ed->cur_line].data);
    int wlen = 0;
    wchar_t* w = ce_u8_to_w(txt, -1, &wlen);
    free(txt);
    if (OpenClipboard(ed->hwnd)) {
        EmptyClipboard();
        HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, ((size_t)wlen + 1) * sizeof(wchar_t));
        if (h) {
            void* dst = GlobalLock(h);
            if (dst) { memcpy(dst, w, ((size_t)wlen + 1) * sizeof(wchar_t)); GlobalUnlock(h); }
            SetClipboardData(CF_UNICODETEXT, h);
        }
        CloseClipboard();
    }
    free(w);
}

static void ce_paste_clipboard(CeEditor* ed) {
    if (ed->read_only) return;
    if (!OpenClipboard(ed->hwnd)) return;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        const wchar_t* w = (const wchar_t*)GlobalLock(h);
        if (w) {
            char* u8 = ce_w_to_u8(w, -1);
            GlobalUnlock(h);
            ce_push_undo(ed);
            ce_insert_text_no_undo(ed, u8);
            free(u8);
            ce_ensure_caret_visible(ed);
            ce_notify_change(ed);
            ce_notify_cursor(ed);
            InvalidateRect(ed->hwnd, NULL, FALSE);
        }
    }
    CloseClipboard();
}

static void ce_do_undo(CeEditor* ed) {
    if (ed->read_only || ed->undo_len <= 0) return;
    if (ed->redo_len < CE_MAX_UNDO) {
        CeUndoSnap* r = &ed->redo_stack[ed->redo_len++];
        r->text = ce_get_all_text_c(ed);
        r->cur_line = ed->cur_line; r->cur_col = ed->cur_col;
        r->anc_line = ed->anc_line; r->anc_col = ed->anc_col;
    }
    CeUndoSnap s = ed->undo_stack[--ed->undo_len];
    ce_load_text_internal(ed, s.text);
    free(s.text);
    ed->cur_line = s.cur_line; ed->cur_col = s.cur_col;
    ed->anc_line = s.anc_line; ed->anc_col = s.anc_col;
    ce_clamp_pos(ed, &ed->cur_line, &ed->cur_col);
    ce_clamp_pos(ed, &ed->anc_line, &ed->anc_col);
    ce_ensure_caret_visible(ed);
    ce_notify_change(ed);
    ce_notify_cursor(ed);
    InvalidateRect(ed->hwnd, NULL, FALSE);
}

static void ce_do_redo(CeEditor* ed) {
    if (ed->read_only || ed->redo_len <= 0) return;
    if (ed->undo_len < CE_MAX_UNDO) {
        CeUndoSnap* u = &ed->undo_stack[ed->undo_len++];
        u->text = ce_get_all_text_c(ed);
        u->cur_line = ed->cur_line; u->cur_col = ed->cur_col;
        u->anc_line = ed->anc_line; u->anc_col = ed->anc_col;
    }
    CeUndoSnap s = ed->redo_stack[--ed->redo_len];
    ce_load_text_internal(ed, s.text);
    free(s.text);
    ed->cur_line = s.cur_line; ed->cur_col = s.cur_col;
    ed->anc_line = s.anc_line; ed->anc_col = s.anc_col;
    ce_clamp_pos(ed, &ed->cur_line, &ed->cur_col);
    ce_clamp_pos(ed, &ed->anc_line, &ed->anc_col);
    ce_ensure_caret_visible(ed);
    ce_notify_change(ed);
    ce_notify_cursor(ed);
    InvalidateRect(ed->hwnd, NULL, FALSE);
}

/* =========================================================================
 * Matching Bracket Finder
 * ========================================================================= */
static int ce_find_matching_bracket(CeEditor* ed, int* bl1, int* bc1, int* bl2, int* bc2) {
    CeLine* l = &ed->lines[ed->cur_line];
    int col = -1;
    char ch = 0;
    if (ed->cur_col < l->len && strchr("()[]{}", l->data[ed->cur_col])) {
        col = ed->cur_col; ch = l->data[col];
    } else if (ed->cur_col > 0 && strchr("()[]{}", l->data[ed->cur_col - 1])) {
        col = ed->cur_col - 1; ch = l->data[col];
    }
    if (col < 0) return 0;

    char open_c = 0, close_c = 0;
    int dir = 1;
    if (ch == '(') { open_c = '('; close_c = ')'; dir = 1; }
    else if (ch == ')') { open_c = ')'; close_c = '('; dir = -1; }
    else if (ch == '[') { open_c = '['; close_c = ']'; dir = 1; }
    else if (ch == ']') { open_c = ']'; close_c = '['; dir = -1; }
    else if (ch == '{') { open_c = '{'; close_c = '}'; dir = 1; }
    else if (ch == '}') { open_c = '}'; close_c = '{'; dir = -1; }
    else return 0;

    int depth = 0;
    int ln = ed->cur_line, c = col;
    int max_steps = 8000;
    while (max_steps-- > 0) {
        char cur = ed->lines[ln].data[c];
        if (cur == open_c) depth++;
        else if (cur == close_c) {
            depth--;
            if (depth == 0) {
                *bl1 = ed->cur_line; *bc1 = col;
                *bl2 = ln; *bc2 = c;
                return 1;
            }
        }
        c += dir;
        if (dir > 0) {
            while (c >= ed->lines[ln].len) {
                ln++;
                if (ln >= ed->line_count) return 0;
                c = 0;
                if (ed->lines[ln].len > 0) break;
            }
        } else {
            while (c < 0) {
                ln--;
                if (ln < 0) return 0;
                c = ed->lines[ln].len - 1;
                if (c >= 0) break;
            }
        }
    }
    return 0;
}

/* =========================================================================
 * Double-Buffered GDI Painting
 * ========================================================================= */
static void ce_draw_squiggle(HDC hdc, int x1, int x2, int y, COLORREF color) {
    if (x2 <= x1) x2 = x1 + 6;
    HPEN pen = CreatePen(PS_SOLID, 1, color);
    HPEN old = (HPEN)SelectObject(hdc, pen);
    int step = 3;
    MoveToEx(hdc, x1, y, NULL);
    int up = 1;
    for (int x = x1 + step; x <= x2; x += step) {
        LineTo(hdc, x, up ? y - 2 : y);
        up = !up;
    }
    SelectObject(hdc, old);
    DeleteObject(pen);
}

static void ce_paint(CeEditor* ed, HDC paint_dc) {
    RECT rc; GetClientRect(ed->hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;

    HDC hdc = CreateCompatibleDC(paint_dc);
    HBITMAP bmp = CreateCompatibleBitmap(paint_dc, w, h);
    HBITMAP old_bmp = (HBITMAP)SelectObject(hdc, bmp);

    ed->gutter_w = ce_calc_gutter(ed);
    int gutter = ed->gutter_w;
    int text_x0 = gutter + 6;

    /* Fill backgrounds */
    HBRUSH bg_br = CreateSolidBrush(ed->colors[COL_BG]);
    FillRect(hdc, &rc, bg_br);
    DeleteObject(bg_br);

    RECT grc = { 0, 0, gutter, h };
    HBRUSH g_br = CreateSolidBrush(ed->colors[COL_GUTTER_BG]);
    FillRect(hdc, &grc, g_br);
    DeleteObject(g_br);

    HPEN sep_pen = CreatePen(PS_SOLID, 1, ed->colors[COL_GUTTER_SEP]);
    HPEN old_pen = (HPEN)SelectObject(hdc, sep_pen);
    MoveToEx(hdc, gutter - 1, 0, NULL);
    LineTo(hdc, gutter - 1, h);
    SelectObject(hdc, old_pen);
    DeleteObject(sep_pen);

    int vis_lines = h / ed->line_h + 2;
    int first_line = ed->scroll_y;
    int last_line = first_line + vis_lines;
    if (last_line > ed->line_count) last_line = ed->line_count;

    int has_sel = ce_has_sel(ed);
    int sl1 = 0, sc1 = 0, sl2 = 0, sc2 = 0;
    if (has_sel) ce_get_sel_ordered(ed, &sl1, &sc1, &sl2, &sc2);

    int has_br = 0, bl1 = 0, bc1 = 0, bl2 = 0, bc2 = 0;
    has_br = ce_find_matching_bracket(ed, &bl1, &bc1, &bl2, &bc2);

    HBRUSH active_br = CreateSolidBrush(ed->colors[COL_ACTIVE_LINE]);
    HBRUSH sel_br    = CreateSolidBrush(ed->colors[COL_SELECTION]);
    HBRUSH brk_br    = CreateSolidBrush(ed->colors[COL_BRACKET_BG]);
    HBRUSH srch_br   = CreateSolidBrush(ed->colors[COL_SEARCH_BG]);
    HPEN guide_pen   = CreatePen(PS_SOLID, 1, ed->colors[COL_INDENT_GUIDE]);

    SetBkMode(hdc, TRANSPARENT);
    HFONT old_font = (HFONT)SelectObject(hdc, ed->font);

    /* Clip region for text area */
    HRGN text_rgn = CreateRectRgn(gutter, 0, w, h);

    uint8_t stack_tok[512];
    int qlen = (ed->search_query && ed->search_query[0]) ? (int)strlen(ed->search_query) : 0;

    for (int ln = first_line; ln < last_line; ++ln) {
        int y = (ln - first_line) * ed->line_h;
        CeLine* line = &ed->lines[ln];

        /* 1. Active line highlight or exec marker highlight */
        if (line->marker == 3) {
            RECT lrc = { gutter, y, w, y + ed->line_h };
            HBRUSH ex_br = CreateSolidBrush(RGB(92, 82, 32));
            FillRect(hdc, &lrc, ex_br);
            DeleteObject(ex_br);
        } else if (ln == ed->cur_line) {
            RECT lrc = { gutter, y, w, y + ed->line_h };
            FillRect(hdc, &lrc, active_br);
        }

        /* 2. Gutter marker dot + line number */
        if (line->marker > 0) {
            COLORREF mc = (line->marker == 1) ? RGB(229, 57, 53) :
                          (line->marker == 2) ? RGB(66, 165, 245) : RGB(255, 202, 40);
            HBRUSH mb = CreateSolidBrush(mc);
            HPEN mp = CreatePen(PS_SOLID, 1, mc);
            HBRUSH ob = (HBRUSH)SelectObject(hdc, mb);
            HPEN op = (HPEN)SelectObject(hdc, mp);
            int r = ed->line_h / 4 + 1;
            if (r < 4) r = 4;
            if (r > 6) r = 6;
            int cy = y + ed->line_h / 2;
            Ellipse(hdc, 10 - r, cy - r, 10 + r, cy + r);
            SelectObject(hdc, ob);
            SelectObject(hdc, op);
            DeleteObject(mb);
            DeleteObject(mp);
        }
        if (ed->show_line_numbers) {
            wchar_t num[16];
            swprintf(num, 16, L"%d", ln + 1);
            SetTextColor(hdc, (ln == ed->cur_line) ? ed->colors[COL_GUTTER_ACTIVE] : ed->colors[COL_GUTTER_FG]);
            RECT nrc = { 16, y + 2, gutter - 8, y + ed->line_h };
            DrawTextW(hdc, num, -1, &nrc, DT_RIGHT | DT_SINGLELINE | DT_NOPREFIX);
        }

        /* Clip to text area for the rest of the line */
        SelectClipRgn(hdc, text_rgn);

        /* 3. Indent guides */
        int lead_sp = 0;
        for (int k = 0; k < line->len; ++k) {
            if (line->data[k] == ' ') lead_sp++;
            else if (line->data[k] == '\t') lead_sp += ed->tab_size;
            else break;
        }
        if (lead_sp >= ed->tab_size && ed->tab_size > 0) {
            HPEN op = (HPEN)SelectObject(hdc, guide_pen);
            for (int g = ed->tab_size; g <= lead_sp; g += ed->tab_size) {
                int gx = text_x0 + g * ed->char_w - ed->scroll_x;
                if (gx > gutter && gx < w) {
                    MoveToEx(hdc, gx, y, NULL);
                    LineTo(hdc, gx, y + ed->line_h);
                }
            }
            SelectObject(hdc, op);
        }

        /* 4. Search match highlights */
        if (qlen > 0 && line->len >= qlen) {
            const char* p = line->data;
            while (1) {
                const char* found = strstr(p, ed->search_query);
                if (!found) break;
                int c0 = (int)(found - line->data);
                int x0 = text_x0 + ce_col_to_visual(ed, ln, c0) * ed->char_w - ed->scroll_x;
                int x1 = text_x0 + ce_col_to_visual(ed, ln, c0 + qlen) * ed->char_w - ed->scroll_x;
                RECT mrc = { x0, y + 1, x1, y + ed->line_h - 1 };
                FillRect(hdc, &mrc, srch_br);
                p = found + 1;
            }
        }

        /* 5. Selection highlight */
        if (has_sel && ln >= sl1 && ln <= sl2) {
            int c0 = (ln == sl1) ? sc1 : 0;
            int c1 = (ln == sl2) ? sc2 : line->len;
            int x0 = text_x0 + ce_col_to_visual(ed, ln, c0) * ed->char_w - ed->scroll_x;
            int x1 = text_x0 + ce_col_to_visual(ed, ln, c1) * ed->char_w - ed->scroll_x;
            if (ln < sl2) x1 += ed->char_w;
            if (x1 > x0) {
                RECT src = { x0, y, x1, y + ed->line_h };
                FillRect(hdc, &src, sel_br);
            }
        }

        /* 6. Matching bracket highlight */
        if (has_br) {
            if (ln == bl1) {
                int bx = text_x0 + ce_col_to_visual(ed, ln, bc1) * ed->char_w - ed->scroll_x;
                RECT brc = { bx, y + 1, bx + ed->char_w, y + ed->line_h - 1 };
                FillRect(hdc, &brc, brk_br);
            }
            if (ln == bl2) {
                int bx = text_x0 + ce_col_to_visual(ed, ln, bc2) * ed->char_w - ed->scroll_x;
                RECT brc = { bx, y + 1, bx + ed->char_w, y + ed->line_h - 1 };
                FillRect(hdc, &brc, brk_br);
            }
        }

        /* 7. Syntax-colored text runs (expanding tabs cleanly) */
        if (line->len > 0) {
            uint8_t* tok = (line->len <= (int)sizeof(stack_tok)) ? stack_tok : (uint8_t*)malloc((size_t)line->len);
            int st_in = (ln > 0) ? ed->lines[ln - 1].end_state : LEX_NORMAL;
            np_codeedit_lex_line(ed->language, line->data, line->len, st_in, tok,
                                 ed->custom_kw, ed->custom_types, ed->custom_comment);

            int i = 0, vis = 0;
            while (i < line->len) {
                if (line->data[i] == '\t') {
                    vis += ed->tab_size - (vis % ed->tab_size);
                    i++;
                    continue;
                }
                uint8_t cur_tok = tok[i];
                int run_s = i;
                int run_vis0 = vis;
                while (i < line->len && line->data[i] != '\t' && tok[i] == cur_tok) {
                    unsigned char u = (unsigned char)line->data[i];
                    int step = (u < 0x80) ? 1 : (u < 0xE0) ? 2 : (u < 0xF0) ? 3 : 4;
                    if (i + step > line->len) step = line->len - i;
                    i += step;
                    vis++;
                }
                int rx = text_x0 + run_vis0 * ed->char_w - ed->scroll_x;
                int rw = (vis - run_vis0) * ed->char_w;
                if (rx + rw >= gutter && rx <= w) {
                    SelectObject(hdc, (cur_tok == TOK_KEYWORD) ? ed->font_bold : ed->font);
                    SetTextColor(hdc, ed->colors[COL_TOK_BASE + cur_tok]);
                    int wl = 0;
                    wchar_t* ws = ce_u8_to_w(line->data + run_s, i - run_s, &wl);
                    TextOutW(hdc, rx, y + 2, ws, wl);
                    free(ws);
                }
            }
            if (tok != stack_tok) free(tok);
            SelectObject(hdc, ed->font);
        }

        /* 8. Diagnostic squiggles on this line */
        for (int d = 0; d < ed->diag_count; ++d) {
            if (ed->diags[d].line == ln) {
                int c0 = ed->diags[d].col_start;
                int c1 = ed->diags[d].col_end;
                if (c0 < 0) c0 = 0;
                if (c1 <= c0) c1 = c0 + 1;
                int x0 = text_x0 + ce_col_to_visual(ed, ln, c0) * ed->char_w - ed->scroll_x;
                int x1 = text_x0 + ce_col_to_visual(ed, ln, c1) * ed->char_w - ed->scroll_x;
                COLORREF dc = (ed->diags[d].severity == 1) ? RGB(244, 71, 71) :
                              (ed->diags[d].severity == 2) ? RGB(229, 192, 123) : RGB(86, 156, 214);
                ce_draw_squiggle(hdc, x0, x1, y + ed->line_h - 2, dc);
            }
        }

        SelectClipRgn(hdc, NULL);
    }

    /* 9. Blinking Caret */
    if (GetFocus() == ed->hwnd && ed->caret_visible && ed->cur_line >= first_line && ed->cur_line < last_line) {
        int cy = (ed->cur_line - first_line) * ed->line_h;
        int cx = text_x0 + ce_col_to_visual(ed, ed->cur_line, ed->cur_col) * ed->char_w - ed->scroll_x;
        if (cx >= gutter && cx < w) {
            RECT crc = { cx, cy + 1, cx + 2, cy + ed->line_h - 1 };
            HBRUSH cb = CreateSolidBrush(ed->colors[COL_CARET]);
            FillRect(hdc, &crc, cb);
            DeleteObject(cb);
        }
    }

    SelectClipRgn(hdc, NULL);
    /* Custom slim themed scrollbars (10px track, 6px thumb pill) */
    {
        COLORREF track_c = ce_blend_color(ed->colors[COL_BG], ed->colors[COL_GUTTER_BG], 1, 2);
        COLORREF thumb_c = ce_blend_color(ed->colors[COL_BG], ed->colors[COL_GUTTER_FG], 2, 5);
        COLORREF thumb_hot = ce_blend_color(ed->colors[COL_BG], ed->colors[COL_GUTTER_FG], 3, 4);
        HBRUSH trk_br = CreateSolidBrush(track_c);
        RECT vtrack = { w - CE_SB_SIZE, 0, w, h };
        RECT htrack = { 0, h - CE_SB_SIZE, w, h };
        FillRect(hdc, &vtrack, trk_br);
        FillRect(hdc, &htrack, trk_br);
        DeleteObject(trk_br);

        RECT vt;
        if (ce_vscroll_thumb(ed, w, h, &vt)) {
            HBRUSH tb = CreateSolidBrush((ed->sb_hover == 1 || ed->sb_drag == 1) ? thumb_hot : thumb_c);
            FillRect(hdc, &vt, tb);
            DeleteObject(tb);
        }
        RECT ht;
        if (ce_hscroll_thumb(ed, w, h, &ht)) {
            HBRUSH tb = CreateSolidBrush((ed->sb_hover == 2 || ed->sb_drag == 2) ? thumb_hot : thumb_c);
            FillRect(hdc, &ht, tb);
            DeleteObject(tb);
        }
    }

    DeleteObject(text_rgn);
    DeleteObject(active_br);
    DeleteObject(sel_br);
    DeleteObject(brk_br);
    DeleteObject(srch_br);
    DeleteObject(guide_pen);
    SelectObject(hdc, old_font);

    BitBlt(paint_dc, 0, 0, w, h, hdc, 0, 0, SRCCOPY);
    SelectObject(hdc, old_bmp);
    DeleteObject(bmp);
    DeleteDC(hdc);
}

/* =========================================================================
 * Editing Actions (Enter/Auto-indent, Tab, Comment, Duplicate, Move Line)
 * ========================================================================= */
static void ce_handle_enter(CeEditor* ed) {
    if (ed->read_only) return;
    ce_push_undo(ed);
    if (ce_has_sel(ed)) ce_delete_selection_no_undo(ed);

    CeLine* cur = &ed->lines[ed->cur_line];
    int indent = 0;
    while (indent < cur->len && indent < ed->cur_col && (cur->data[indent] == ' ' || cur->data[indent] == '\t')) indent++;

    /* Extra indent after block-opening keywords or '{' / ':' */
    int extra = 0;
    int end_i = ed->cur_col;
    while (end_i > indent && (cur->data[end_i - 1] == ' ' || cur->data[end_i - 1] == '\t')) end_i--;
    if (end_i > indent) {
        char last_ch = cur->data[end_i - 1];
        if (last_ch == '{' || last_ch == ':') extra = ed->tab_size;
        else if (ed->language == LANG_NEWPY) {
            static const char* const openers[] = {
                "def ","class ","struct ","enum ","if ","elif ","else","for ","while ",
                "match ","case ","try","except","finally","with ","extern", NULL
            };
            const char* trimmed = cur->data + indent;
            int tlen = end_i - indent;
            for (int k = 0; openers[k]; ++k) {
                int ol = (int)strlen(openers[k]);
                if (tlen >= ol && memcmp(trimmed, openers[k], (size_t)ol) == 0) {
                    extra = ed->tab_size; break;
                }
            }
        }
    }

    int total_ins = 1 + indent + extra;
    char* buf = (char*)malloc((size_t)total_ins + 1);
    buf[0] = '\n';
    if (indent > 0) memcpy(buf + 1, cur->data, (size_t)indent);
    for (int k = 0; k < extra; ++k) buf[1 + indent + k] = ' ';
    buf[total_ins] = '\0';

    ce_insert_text_no_undo(ed, buf);
    free(buf);
    ce_ensure_caret_visible(ed);
    ce_notify_change(ed);
    ce_notify_cursor(ed);
    InvalidateRect(ed->hwnd, NULL, FALSE);
}

static void ce_handle_tab(CeEditor* ed, int shift) {
    if (ed->read_only) return;
    ce_push_undo(ed);
    int l1, c1, l2, c2;
    ce_get_sel_ordered(ed, &l1, &c1, &l2, &c2);
    if (!shift && !ce_has_sel(ed)) {
        char sp[16];
        int n = ed->tab_size;
        if (n < 1) n = 4; if (n > 15) n = 15;
        memset(sp, ' ', (size_t)n); sp[n] = '\0';
        ce_insert_text_no_undo(ed, sp);
    } else {
        int n = ed->tab_size > 0 ? ed->tab_size : 4;
        for (int ln = l1; ln <= l2; ++ln) {
            CeLine* l = &ed->lines[ln];
            if (!shift) {
                ce_line_reserve(l, l->len + n);
                memmove(l->data + n, l->data, (size_t)(l->len + 1));
                memset(l->data, ' ', (size_t)n);
                l->len += n;
            } else {
                int rem = 0;
                if (l->len > 0 && l->data[0] == '\t') rem = 1;
                else {
                    while (rem < n && rem < l->len && l->data[rem] == ' ') rem++;
                }
                if (rem > 0) {
                    memmove(l->data, l->data + rem, (size_t)(l->len - rem + 1));
                    l->len -= rem;
                }
            }
        }
        ce_clamp_pos(ed, &ed->cur_line, &ed->cur_col);
        ce_clamp_pos(ed, &ed->anc_line, &ed->anc_col);
        ce_relex_from(ed, l1);
    }
    ce_ensure_caret_visible(ed);
    ce_notify_change(ed);
    ce_notify_cursor(ed);
    InvalidateRect(ed->hwnd, NULL, FALSE);
}

static void ce_toggle_comment(CeEditor* ed) {
    if (ed->read_only) return;
    const char* pfx = (ed->language == LANG_C || ed->language == LANG_JS) ? "// " :
                      (ed->language == LANG_SQL) ? "-- " : "# ";
    int plen = (int)strlen(pfx);
    int short_len = plen - 1;
    ce_push_undo(ed);
    int l1, c1, l2, c2;
    ce_get_sel_ordered(ed, &l1, &c1, &l2, &c2);
    int all_commented = 1;
    for (int ln = l1; ln <= l2; ++ln) {
        CeLine* l = &ed->lines[ln];
        int i = 0;
        while (i < l->len && (l->data[i] == ' ' || l->data[i] == '\t')) i++;
        if (i + short_len > l->len || memcmp(l->data + i, pfx, (size_t)short_len) != 0) {
            all_commented = 0; break;
        }
    }
    for (int ln = l1; ln <= l2; ++ln) {
        CeLine* l = &ed->lines[ln];
        int i = 0;
        while (i < l->len && (l->data[i] == ' ' || l->data[i] == '\t')) i++;
        if (all_commented) {
            int rem = (i + plen <= l->len && memcmp(l->data + i, pfx, (size_t)plen) == 0) ? plen : short_len;
            memmove(l->data + i, l->data + i + rem, (size_t)(l->len - (i + rem) + 1));
            l->len -= rem;
        } else {
            ce_line_reserve(l, l->len + plen);
            memmove(l->data + i + plen, l->data + i, (size_t)(l->len - i + 1));
            memcpy(l->data + i, pfx, (size_t)plen);
            l->len += plen;
        }
    }
    ce_clamp_pos(ed, &ed->cur_line, &ed->cur_col);
    ce_clamp_pos(ed, &ed->anc_line, &ed->anc_col);
    ce_relex_from(ed, l1);
    ce_notify_change(ed);
    InvalidateRect(ed->hwnd, NULL, FALSE);
}

static void ce_duplicate_line(CeEditor* ed) {
    if (ed->read_only) return;
    ce_push_undo(ed);
    ce_ensure_lines(ed, ed->line_count + 1);
    int ln = ed->cur_line;
    memmove(&ed->lines[ln + 2], &ed->lines[ln + 1], (size_t)(ed->line_count - (ln + 1)) * sizeof(CeLine));
    ed->line_count++;
    ce_line_init(&ed->lines[ln + 1], ed->lines[ln].data, ed->lines[ln].len);
    ed->cur_line = ed->anc_line = ln + 1;
    ce_relex_from(ed, ln);
    ce_ensure_caret_visible(ed);
    ce_notify_change(ed);
    ce_notify_cursor(ed);
    InvalidateRect(ed->hwnd, NULL, FALSE);
}

static void ce_move_line(CeEditor* ed, int dir) {
    if (ed->read_only) return;
    int ln = ed->cur_line;
    int target = ln + dir;
    if (target < 0 || target >= ed->line_count) return;
    ce_push_undo(ed);
    CeLine tmp = ed->lines[ln];
    ed->lines[ln] = ed->lines[target];
    ed->lines[target] = tmp;
    ed->cur_line = ed->anc_line = target;
    ce_relex_from(ed, ln < target ? ln : target);
    ce_ensure_caret_visible(ed);
    ce_notify_change(ed);
    ce_notify_cursor(ed);
    InvalidateRect(ed->hwnd, NULL, FALSE);
}

/* =========================================================================
 * Mouse Hit Testing & Win32 Window Procedure
 * ========================================================================= */
static void ce_point_to_pos(CeEditor* ed, int px, int py, int* out_line, int* out_col) {
    int ln = ed->scroll_y + py / ed->line_h;
    if (ln < 0) ln = 0;
    if (ln >= ed->line_count) ln = ed->line_count - 1;
    int text_x0 = ce_calc_gutter(ed) + 6;
    int rel_x = px - text_x0 + ed->scroll_x;
    if (rel_x < 0) rel_x = 0;
    int vis = (rel_x + ed->char_w / 2) / ed->char_w;
    *out_line = ln;
    *out_col = ce_visual_to_col(ed, ln, vis);
}

#define CE_CARET_TIMER 1001

static void ce_hide_tooltip(CeEditor* ed) {
    if (!ed) return;
    if (ed->hwnd) KillTimer(ed->hwnd, 99);
    ed->hover_pending = 0;
    ed->sig_tip_active = 0;
    if (ed->hover_tip && IsWindow(ed->hover_tip)) {
        ShowWindow(ed->hover_tip, SW_HIDE);
    }
}

static LRESULT CALLBACK ce_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    CeEditor* ed = (CeEditor*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            if (ed) ce_paint(ed, hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_SIZE:
            if (ed) { ce_update_scrollbars(ed); InvalidateRect(hwnd, NULL, FALSE); }
            return 0;
        case WM_SETFOCUS:
            if (ed) {
                ed->caret_visible = 1;
                SetTimer(hwnd, CE_CARET_TIMER, 530, NULL);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        case WM_KILLFOCUS:
            if (ed) {
                KillTimer(hwnd, CE_CARET_TIMER);
                ed->caret_visible = 0;
                ce_hide_tooltip(ed);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        case WM_SHOWWINDOW:
            if (ed && !wp) {
                ce_hide_tooltip(ed);
            }
            break;
        case WM_MOUSELEAVE:
            if (ed) {
                ed->mouse_tracking = 0;
                if (ed->sb_hover) { ed->sb_hover = 0; InvalidateRect(hwnd, NULL, FALSE); }
                ce_hide_tooltip(ed);
            }
            return 0;
        case WM_TIMER:
            if (ed && wp == 99) {
                KillTimer(hwnd, 99);
                if (ed->hover_pending && !ed->sig_tip_active && ed->on_hover &&
                    GetForegroundWindow() == GetAncestor(hwnd, GA_ROOT)) {
                    ed->hover_pending = 0;
                    int ln, col;
                    ce_point_to_pos(ed, ed->hover_x, ed->hover_y, &ln, &col);
                    ed->on_hover((int64_t)(ln + 1), (int64_t)(col + 1));
                }
                return 0;
            }
            if (ed && wp == CE_CARET_TIMER) {
                ed->caret_visible = !ed->caret_visible;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        case WM_GETDLGCODE:
            return DLGC_WANTALLKEYS | DLGC_WANTARROWS | DLGC_WANTTAB | DLGC_WANTCHARS;
        case WM_SETCURSOR:
            if (ed && LOWORD(lp) == HTCLIENT) {
                POINT pt; GetCursorPos(&pt); ScreenToClient(hwnd, &pt);
                RECT cr; GetClientRect(hwnd, &cr);
                int over_sb = (pt.x >= cr.right - CE_SB_SIZE || pt.y >= cr.bottom - CE_SB_SIZE);
                SetCursor(LoadCursorW(NULL, (pt.x < ce_calc_gutter(ed) || over_sb) ? MAKEINTRESOURCEW(32512) : MAKEINTRESOURCEW(32513)));
                return TRUE;
            }
            break;
        case WM_LBUTTONDOWN:
            if (ed) {
                ce_hide_tooltip(ed);
                SetFocus(hwnd);
                int px = GET_X_LPARAM(lp), py = GET_Y_LPARAM(lp);
                RECT cr; GetClientRect(hwnd, &cr);
                int cw = cr.right - cr.left, ch = cr.bottom - cr.top;
                if (px >= cw - CE_SB_SIZE && py < ch - CE_SB_SIZE) {
                    RECT vt;
                    if (ce_vscroll_thumb(ed, cw, ch, &vt)) {
                        if (py >= vt.top && py <= vt.bottom) {
                            ed->sb_drag = 1;
                            ed->sb_drag_off = py - vt.top;
                        } else {
                            int th = vt.bottom - vt.top;
                            int travel = (ch - CE_SB_SIZE) - th;
                            if (travel > 0) {
                                int ny = ((py - th / 2) * ed->sb_max_y) / travel;
                                if (ny < 0) ny = 0;
                                if (ny > ed->sb_max_y) ny = ed->sb_max_y;
                                ed->scroll_y = ny;
                                ce_update_scrollbars(ed);
                            }
                            ed->sb_drag = 1;
                            ed->sb_drag_off = th / 2;
                        }
                        SetCapture(hwnd);
                        InvalidateRect(hwnd, NULL, FALSE);
                    }
                    return 0;
                }
                if (py >= ch - CE_SB_SIZE && px < cw - CE_SB_SIZE) {
                    RECT ht;
                    if (ce_hscroll_thumb(ed, cw, ch, &ht)) {
                        int gutter = ce_calc_gutter(ed);
                        if (px >= ht.left && px <= ht.right) {
                            ed->sb_drag = 2;
                            ed->sb_drag_off = px - ht.left;
                        } else {
                            int tw = ht.right - ht.left;
                            int travel = (cw - CE_SB_SIZE - gutter) - tw;
                            if (travel > 0) {
                                int nx = ((px - gutter - tw / 2) * ed->sb_max_x) / travel;
                                if (nx < 0) nx = 0;
                                if (nx > ed->sb_max_x) nx = ed->sb_max_x;
                                ed->scroll_x = nx;
                                ce_update_scrollbars(ed);
                            }
                            ed->sb_drag = 2;
                            ed->sb_drag_off = tw / 2;
                        }
                        SetCapture(hwnd);
                        InvalidateRect(hwnd, NULL, FALSE);
                    }
                    return 0;
                }
                if (px < ce_calc_gutter(ed)) {
                    int ln = ed->scroll_y + py / ed->line_h;
                    if (ln >= 0 && ln < ed->line_count) {
                        ed->lines[ln].marker = ed->lines[ln].marker ? 0 : 1;
                        if (ed->on_gutter_click) ed->on_gutter_click((int64_t)(ln + 1));
                        InvalidateRect(hwnd, NULL, FALSE);
                    }
                    return 0;
                }
                int ln, col;
                ce_point_to_pos(ed, px, py, &ln, &col);
                ed->cur_line = ln; ed->cur_col = col;
                ed->preferred_col = ce_col_to_visual(ed, ln, col);
                if (!(GetKeyState(VK_SHIFT) & 0x8000)) {
                    ed->anc_line = ln; ed->anc_col = col;
                }
                ed->dragging = 1;
                ed->caret_visible = 1;
                SetCapture(hwnd);
                ce_notify_cursor(ed);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        case WM_LBUTTONDBLCLK:
            if (ed) {
                int px = GET_X_LPARAM(lp), py = GET_Y_LPARAM(lp);
                if (px >= ce_calc_gutter(ed)) {
                    int ln, col;
                    ce_point_to_pos(ed, px, py, &ln, &col);
                    CeLine* l = &ed->lines[ln];
                    int s = col, e = col;
                    while (s > 0 && ce_is_ident_char(l->data[s - 1])) s--;
                    while (e < l->len && ce_is_ident_char(l->data[e])) e++;
                    ed->anc_line = ln; ed->anc_col = s;
                    ed->cur_line = ln; ed->cur_col = e;
                    ce_notify_cursor(ed);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            }
            return 0;
        case WM_MOUSEMOVE:
            if (ed) {
                if (!ed->mouse_tracking) {
                    TRACKMOUSEEVENT tme;
                    tme.cbSize = sizeof(tme);
                    tme.dwFlags = TME_LEAVE;
                    tme.hwndTrack = hwnd;
                    tme.dwHoverTime = HOVER_DEFAULT;
                    if (TrackMouseEvent(&tme)) ed->mouse_tracking = 1;
                }
                int mx = GET_X_LPARAM(lp), my = GET_Y_LPARAM(lp);
                RECT cr; GetClientRect(hwnd, &cr);
                int cw = cr.right - cr.left, ch = cr.bottom - cr.top;
                if (ed->sb_drag == 1) {
                    RECT vt;
                    if (ce_vscroll_thumb(ed, cw, ch, &vt)) {
                        int th = vt.bottom - vt.top;
                        int travel = (ch - CE_SB_SIZE) - th;
                        if (travel > 0) {
                            int ny = ((my - ed->sb_drag_off) * ed->sb_max_y) / travel;
                            if (ny < 0) ny = 0;
                            if (ny > ed->sb_max_y) ny = ed->sb_max_y;
                            ed->scroll_y = ny;
                            ce_update_scrollbars(ed);
                            InvalidateRect(hwnd, NULL, FALSE);
                        }
                    }
                    return 0;
                }
                if (ed->sb_drag == 2) {
                    RECT ht;
                    if (ce_hscroll_thumb(ed, cw, ch, &ht)) {
                        int gutter = ce_calc_gutter(ed);
                        int tw = ht.right - ht.left;
                        int travel = (cw - CE_SB_SIZE - gutter) - tw;
                        if (travel > 0) {
                            int nx = ((mx - gutter - ed->sb_drag_off) * ed->sb_max_x) / travel;
                            if (nx < 0) nx = 0;
                            if (nx > ed->sb_max_x) nx = ed->sb_max_x;
                            ed->scroll_x = nx;
                            ce_update_scrollbars(ed);
                            InvalidateRect(hwnd, NULL, FALSE);
                        }
                    }
                    return 0;
                }
                int new_hov = 0;
                if (mx >= cw - CE_SB_SIZE && my < ch - CE_SB_SIZE) new_hov = 1;
                else if (my >= ch - CE_SB_SIZE && mx < cw - CE_SB_SIZE) new_hov = 2;
                if (new_hov != ed->sb_hover) {
                    ed->sb_hover = new_hov;
                    InvalidateRect(hwnd, NULL, FALSE);
                }
                if (abs(mx - ed->hover_x) > 4 || abs(my - ed->hover_y) > 4) {
                    ed->sig_tip_active = 0;
                    if (ed->hover_tip && IsWindowVisible(ed->hover_tip)) {
                        ShowWindow(ed->hover_tip, SW_HIDE);
                    }
                    if (!ed->dragging && ed->on_hover) {
                        ed->hover_x = mx;
                        ed->hover_y = my;
                        ed->hover_pending = 1;
                        SetTimer(hwnd, 99, 350, NULL);
                    }
                }
            }
            if (ed && ed->dragging) {
                int px = GET_X_LPARAM(lp), py = GET_Y_LPARAM(lp);
                int ln, col;
                ce_point_to_pos(ed, px, py, &ln, &col);
                ed->cur_line = ln; ed->cur_col = col;
                ce_ensure_caret_visible(ed);
                ce_notify_cursor(ed);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        case WM_MOUSEHOVER:
            if (ed && ed->on_hover) {
                int px = GET_X_LPARAM(lp), py = GET_Y_LPARAM(lp);
                int ln, col;
                ce_point_to_pos(ed, px, py, &ln, &col);
                ed->on_hover((int64_t)(ln + 1), (int64_t)(col + 1));
            }
            return 0;
        case WM_LBUTTONUP:
            if (ed && (ed->dragging || ed->sb_drag)) {
                ed->dragging = 0;
                ed->sb_drag = 0;
                ReleaseCapture();
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        case WM_MOUSEWHEEL:
            if (ed) {
                ce_hide_tooltip(ed);
                int delta = GET_WHEEL_DELTA_WPARAM(wp);
                if (GetKeyState(VK_CONTROL) & 0x8000) {
                    ed->font_size += (delta > 0) ? 1 : -1;
                    if (ed->font_size < 7) ed->font_size = 7;
                    if (ed->font_size > 32) ed->font_size = 32;
                    ce_update_metrics(ed);
                    ce_update_scrollbars(ed);
                    InvalidateRect(hwnd, NULL, FALSE);
                } else if (GetKeyState(VK_SHIFT) & 0x8000) {
                    ed->scroll_x -= (delta / 120) * ed->char_w * 4;
                    if (ed->scroll_x < 0) ed->scroll_x = 0;
                    ce_update_scrollbars(ed);
                    InvalidateRect(hwnd, NULL, FALSE);
                } else {
                    ed->scroll_y -= (delta / 120) * 3;
                    if (ed->scroll_y < 0) ed->scroll_y = 0;
                    if (ed->scroll_y >= ed->line_count) ed->scroll_y = ed->line_count - 1;
                    ce_update_scrollbars(ed);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            }
            return 0;
        case WM_VSCROLL:
            if (ed) {
                SCROLLINFO si; si.cbSize = sizeof(si); si.fMask = SIF_ALL;
                GetScrollInfo(hwnd, SB_VERT, &si);
                int pos = ed->scroll_y;
                switch (LOWORD(wp)) {
                    case SB_LINEUP: pos--; break;
                    case SB_LINEDOWN: pos++; break;
                    case SB_PAGEUP: pos -= (int)si.nPage; break;
                    case SB_PAGEDOWN: pos += (int)si.nPage; break;
                    case SB_THUMBTRACK: pos = si.nTrackPos; break;
                }
                if (pos < 0) pos = 0;
                if (pos >= ed->line_count) pos = ed->line_count - 1;
                ed->scroll_y = pos;
                ce_update_scrollbars(ed);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        case WM_HSCROLL:
            if (ed) {
                SCROLLINFO si; si.cbSize = sizeof(si); si.fMask = SIF_ALL;
                GetScrollInfo(hwnd, SB_HORZ, &si);
                int pos = ed->scroll_x;
                switch (LOWORD(wp)) {
                    case SB_LINELEFT: pos -= ed->char_w * 2; break;
                    case SB_LINERIGHT: pos += ed->char_w * 2; break;
                    case SB_PAGELEFT: pos -= (int)si.nPage; break;
                    case SB_PAGERIGHT: pos += (int)si.nPage; break;
                    case SB_THUMBTRACK: pos = si.nTrackPos; break;
                }
                if (pos < 0) pos = 0;
                ed->scroll_x = pos;
                ce_update_scrollbars(ed);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        case WM_KEYDOWN:
            if (ed) {
                if (wp != VK_SHIFT && wp != VK_CONTROL && wp != VK_MENU) {
                    ce_hide_tooltip(ed);
                }
                int ctrl  = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                int shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                int alt   = (GetKeyState(VK_MENU) & 0x8000) != 0;
                ed->caret_visible = 1;

                if (ctrl && !alt) {
                    if (wp == 'A') {
                        ed->anc_line = 0; ed->anc_col = 0;
                        ed->cur_line = ed->line_count - 1; ed->cur_col = ed->lines[ed->cur_line].len;
                        ce_notify_cursor(ed); InvalidateRect(hwnd, NULL, FALSE); return 0;
                    }
                    if (wp == 'C') { ce_copy_clipboard(ed); return 0; }
                    if (wp == 'X') {
                        if (!ed->read_only) {
                            ce_copy_clipboard(ed);
                            if (ce_has_sel(ed)) {
                                ce_push_undo(ed); ce_delete_selection_no_undo(ed);
                                ce_ensure_caret_visible(ed); ce_notify_change(ed); ce_notify_cursor(ed);
                                InvalidateRect(hwnd, NULL, FALSE);
                            }
                        }
                        return 0;
                    }
                    if (wp == 'V') { ce_paste_clipboard(ed); return 0; }
                    if (wp == 'Z') { if (shift) ce_do_redo(ed); else ce_do_undo(ed); return 0; }
                    if (wp == 'Y') { ce_do_redo(ed); return 0; }
                    if (wp == 'D') { ce_duplicate_line(ed); return 0; }
                    if (wp == 'S') { if (ed->on_save) ed->on_save(); return 0; }
                    if (wp == VK_OEM_2) { ce_toggle_comment(ed); return 0; }
                }

                if (alt && !ctrl) {
                    if (wp == VK_UP) { ce_move_line(ed, -1); return 0; }
                    if (wp == VK_DOWN) { ce_move_line(ed, 1); return 0; }
                }

                if (wp == VK_RETURN) { ce_handle_enter(ed); return 0; }
                if (wp == VK_TAB) { ce_handle_tab(ed, shift); return 0; }

                if (wp == VK_BACK && !ed->read_only) {
                    ce_push_undo(ed);
                    if (ce_has_sel(ed)) {
                        ce_delete_selection_no_undo(ed);
                    } else if (ed->cur_col > 0) {
                        CeLine* l = &ed->lines[ed->cur_line];
                        int del_to = ed->cur_col - 1;
                        if (ctrl) {
                            while (del_to > 0 && isspace((unsigned char)l->data[del_to])) del_to--;
                            while (del_to > 0 && ce_is_ident_char(l->data[del_to - 1])) del_to--;
                        } else {
                            while (del_to > 0 && (((unsigned char)l->data[del_to]) & 0xC0) == 0x80) del_to--;
                        }
                        memmove(l->data + del_to, l->data + ed->cur_col, (size_t)(l->len - ed->cur_col + 1));
                        l->len -= (ed->cur_col - del_to);
                        ed->cur_col = ed->anc_col = del_to;
                        ce_relex_from(ed, ed->cur_line);
                    } else if (ed->cur_line > 0) {
                        int prev = ed->cur_line - 1;
                        int join_col = ed->lines[prev].len;
                        CeLine* p = &ed->lines[prev];
                        CeLine* c = &ed->lines[ed->cur_line];
                        ce_line_reserve(p, p->len + c->len);
                        memcpy(p->data + p->len, c->data, (size_t)(c->len + 1));
                        p->len += c->len;
                        free(c->data);
                        memmove(&ed->lines[ed->cur_line], &ed->lines[ed->cur_line + 1],
                                (size_t)(ed->line_count - (ed->cur_line + 1)) * sizeof(CeLine));
                        ed->line_count--;
                        ed->cur_line = ed->anc_line = prev;
                        ed->cur_col = ed->anc_col = join_col;
                        ce_relex_from(ed, prev);
                    }
                    ce_ensure_caret_visible(ed); ce_notify_change(ed); ce_notify_cursor(ed);
                    InvalidateRect(hwnd, NULL, FALSE);
                    return 0;
                }

                if (wp == VK_DELETE && !ed->read_only) {
                    ce_push_undo(ed);
                    if (ce_has_sel(ed)) {
                        ce_delete_selection_no_undo(ed);
                    } else if (ed->cur_col < ed->lines[ed->cur_line].len) {
                        CeLine* l = &ed->lines[ed->cur_line];
                        int del_end = ed->cur_col + 1;
                        while (del_end < l->len && (((unsigned char)l->data[del_end]) & 0xC0) == 0x80) del_end++;
                        memmove(l->data + ed->cur_col, l->data + del_end, (size_t)(l->len - del_end + 1));
                        l->len -= (del_end - ed->cur_col);
                        ce_relex_from(ed, ed->cur_line);
                    } else if (ed->cur_line + 1 < ed->line_count) {
                        CeLine* c = &ed->lines[ed->cur_line];
                        CeLine* nx = &ed->lines[ed->cur_line + 1];
                        ce_line_reserve(c, c->len + nx->len);
                        memcpy(c->data + c->len, nx->data, (size_t)(nx->len + 1));
                        c->len += nx->len;
                        free(nx->data);
                        memmove(&ed->lines[ed->cur_line + 1], &ed->lines[ed->cur_line + 2],
                                (size_t)(ed->line_count - (ed->cur_line + 2)) * sizeof(CeLine));
                        ed->line_count--;
                        ce_relex_from(ed, ed->cur_line);
                    }
                    ce_ensure_caret_visible(ed); ce_notify_change(ed); ce_notify_cursor(ed);
                    InvalidateRect(hwnd, NULL, FALSE);
                    return 0;
                }

                /* Navigation keys */
                int moved = 0;
                if (wp == VK_LEFT) {
                    if (ed->cur_col > 0) {
                        if (ctrl) {
                            CeLine* l = &ed->lines[ed->cur_line];
                            while (ed->cur_col > 0 && !ce_is_ident_char(l->data[ed->cur_col - 1])) ed->cur_col--;
                            while (ed->cur_col > 0 && ce_is_ident_char(l->data[ed->cur_col - 1])) ed->cur_col--;
                        } else {
                            ed->cur_col--;
                            while (ed->cur_col > 0 && (((unsigned char)ed->lines[ed->cur_line].data[ed->cur_col]) & 0xC0) == 0x80) ed->cur_col--;
                        }
                    } else if (ed->cur_line > 0) {
                        ed->cur_line--; ed->cur_col = ed->lines[ed->cur_line].len;
                    }
                    ed->preferred_col = ce_col_to_visual(ed, ed->cur_line, ed->cur_col);
                    moved = 1;
                } else if (wp == VK_RIGHT) {
                    CeLine* l = &ed->lines[ed->cur_line];
                    if (ed->cur_col < l->len) {
                        if (ctrl) {
                            while (ed->cur_col < l->len && ce_is_ident_char(l->data[ed->cur_col])) ed->cur_col++;
                            while (ed->cur_col < l->len && !ce_is_ident_char(l->data[ed->cur_col])) ed->cur_col++;
                        } else {
                            ed->cur_col++;
                            while (ed->cur_col < l->len && (((unsigned char)l->data[ed->cur_col]) & 0xC0) == 0x80) ed->cur_col++;
                        }
                    } else if (ed->cur_line + 1 < ed->line_count) {
                        ed->cur_line++; ed->cur_col = 0;
                    }
                    ed->preferred_col = ce_col_to_visual(ed, ed->cur_line, ed->cur_col);
                    moved = 1;
                } else if (wp == VK_UP) {
                    if (ed->cur_line > 0) {
                        ed->cur_line--;
                        ed->cur_col = ce_visual_to_col(ed, ed->cur_line, ed->preferred_col);
                    }
                    moved = 1;
                } else if (wp == VK_DOWN) {
                    if (ed->cur_line + 1 < ed->line_count) {
                        ed->cur_line++;
                        ed->cur_col = ce_visual_to_col(ed, ed->cur_line, ed->preferred_col);
                    }
                    moved = 1;
                } else if (wp == VK_HOME) {
                    if (ctrl) { ed->cur_line = 0; ed->cur_col = 0; }
                    else {
                        CeLine* l = &ed->lines[ed->cur_line];
                        int first_nw = 0;
                        while (first_nw < l->len && (l->data[first_nw] == ' ' || l->data[first_nw] == '\t')) first_nw++;
                        ed->cur_col = (ed->cur_col == first_nw) ? 0 : first_nw;
                    }
                    ed->preferred_col = ce_col_to_visual(ed, ed->cur_line, ed->cur_col);
                    moved = 1;
                } else if (wp == VK_END) {
                    if (ctrl) { ed->cur_line = ed->line_count - 1; }
                    ed->cur_col = ed->lines[ed->cur_line].len;
                    ed->preferred_col = ce_col_to_visual(ed, ed->cur_line, ed->cur_col);
                    moved = 1;
                } else if (wp == VK_PRIOR || wp == VK_NEXT) {
                    RECT rc; GetClientRect(hwnd, &rc);
                    int page = (rc.bottom - rc.top) / ed->line_h;
                    if (page < 1) page = 1;
                    ed->cur_line += (wp == VK_NEXT) ? page : -page;
                    if (ed->cur_line < 0) ed->cur_line = 0;
                    if (ed->cur_line >= ed->line_count) ed->cur_line = ed->line_count - 1;
                    ed->cur_col = ce_visual_to_col(ed, ed->cur_line, ed->preferred_col);
                    moved = 1;
                }

                if (moved) {
                    if (!shift) { ed->anc_line = ed->cur_line; ed->anc_col = ed->cur_col; }
                    ce_ensure_caret_visible(ed);
                    ce_notify_cursor(ed);
                    InvalidateRect(hwnd, NULL, FALSE);
                    return 0;
                }
            }
            return 0;
        case WM_CHAR:
            if (ed && !ed->read_only) {
                wchar_t wc = (wchar_t)wp;
                if (wc >= 32 && wc != 127) {
                    wchar_t wbuf[2] = { wc, 0 };
                    char* u8 = ce_w_to_u8(wbuf, 1);
                    ce_push_undo(ed);
                    ce_insert_text_no_undo(ed, u8);
                    free(u8);
                    ed->preferred_col = ce_col_to_visual(ed, ed->cur_line, ed->cur_col);
                    ce_ensure_caret_visible(ed);
                    ce_notify_change(ed);
                    ce_notify_cursor(ed);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            }
            return 0;
        case WM_RBUTTONDOWN:
            if (ed) {
                ce_hide_tooltip(ed);
                SetFocus(hwnd);
                if (!ce_has_sel(ed)) {
                    int ln = 0, col = 0;
                    ce_point_to_pos(ed, (int)(short)LOWORD(lp), (int)(short)HIWORD(lp), &ln, &col);
                    ed->cur_line = ed->anc_line = ln;
                    ed->cur_col = ed->anc_col = col;
                    ed->preferred_col = ce_col_to_visual(ed, ln, col);
                    ce_notify_cursor(ed);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_CONTEXTMENU:
            if (ed) {
                POINT pt;
                pt.x = (int)(short)LOWORD(lp);
                pt.y = (int)(short)HIWORD(lp);
                if (pt.x == -1 && pt.y == -1) {
                    GetCursorPos(&pt);
                }
                HMENU pm = CreatePopupMenu();
                if (pm) {
                    UINT fl_edit = ed->read_only ? (MF_STRING | MF_GRAYED) : MF_STRING;
                    UINT fl_sel = ce_has_sel(ed) ? MF_STRING : (MF_STRING | MF_GRAYED);
                    AppendMenuW(pm, (ed->read_only || !ce_has_sel(ed)) ? (MF_STRING | MF_GRAYED) : MF_STRING, 1001, L"Cut\tCtrl+X");
                    AppendMenuW(pm, fl_sel, 1002, L"Copy\tCtrl+C");
                    AppendMenuW(pm, fl_edit, 1003, L"Paste\tCtrl+V");
                    AppendMenuW(pm, MF_STRING, 1004, L"Select All\tCtrl+A");
                    if (ed->ctx_count > 0) {
                        AppendMenuW(pm, MF_SEPARATOR, 0, NULL);
                        for (int ci = 0; ci < ed->ctx_count; ++ci) {
                            if (ed->ctx_is_sep[ci]) {
                                AppendMenuW(pm, MF_SEPARATOR, 0, NULL);
                            } else {
                                wchar_t* wlbl = ce_u8_to_w(ed->ctx_labels[ci], -1, NULL);
                                AppendMenuW(pm, MF_STRING, (UINT_PTR)(2000 + ci), wlbl ? wlbl : L"");
                                free(wlbl);
                            }
                        }
                    }
                    UINT cmd = (UINT)TrackPopupMenu(pm, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
                    DestroyMenu(pm);
                    if (cmd == 1001) {
                        if (!ed->read_only && ce_has_sel(ed)) {
                            ce_copy_clipboard(ed);
                            ce_push_undo(ed);
                            ce_delete_selection_no_undo(ed);
                            ce_ensure_caret_visible(ed);
                            ce_notify_change(ed);
                            ce_notify_cursor(ed);
                            InvalidateRect(hwnd, NULL, FALSE);
                        }
                    } else if (cmd == 1002) {
                        ce_copy_clipboard(ed);
                    } else if (cmd == 1003) {
                        if (!ed->read_only) ce_paste_clipboard(ed);
                    } else if (cmd == 1004) {
                        ed->anc_line = 0; ed->anc_col = 0;
                        ed->cur_line = ed->line_count - 1;
                        ed->cur_col = ed->lines[ed->cur_line].len;
                        InvalidateRect(hwnd, NULL, FALSE);
                    } else if (cmd >= 2000 && (int)(cmd - 2000) < ed->ctx_count) {
                        CeVoidCb cb = ed->ctx_cbs[cmd - 2000];
                        if (cb) cb();
                    }
                }
            }
            return 0;
        case WM_DESTROY:
            if (ed) {
                KillTimer(hwnd, CE_CARET_TIMER);
                KillTimer(hwnd, 99);
                if (ed->hover_tip && IsWindow(ed->hover_tip)) {
                    DestroyWindow(ed->hover_tip);
                    ed->hover_tip = NULL;
                }
                if (ed->font) DeleteObject(ed->font);
                if (ed->font_bold) DeleteObject(ed->font_bold);
                ce_clear_lines(ed);
                free(ed->lines);
                ce_clear_undo(ed);
                for (int i = 0; i < ed->diag_count; ++i) free(ed->diags[i].msg);
                free(ed->diags);
                free(ed->search_query);
                free(ed->custom_kw);
                free(ed->custom_types);
            }
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void ce_register_class(void) {
    static int reg = 0;
    if (reg) return;
    reg = 1;
    WNDCLASSW wc;
    memset(&wc, 0, sizeof(wc));
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = ce_wndproc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32513));
    wc.lpszClassName = L"NewPyCodeEditor";
    RegisterClassW(&wc);
}

/* =========================================================================
 * Exported Runtime C API
 * ========================================================================= */
void* np_gui_codeedit_new(void* win_or_panel, int64_t x, int64_t y, int64_t w, int64_t h) {
    ce_register_class();
    HWND parent = (HWND)np_gui_panel_hwnd(win_or_panel);
    CeEditor* ed = (CeEditor*)calloc(1, sizeof(CeEditor));
    ed->parent_hwnd = parent;
    strcpy(ed->font_family, "Consolas");
    ed->font_size = 11;
    ed->tab_size = 4;
    ed->show_line_numbers = 1;
    ed->language = LANG_NEWPY;
    ed->caret_visible = 1;
    ce_apply_theme(ed, "dark");
    ce_load_text_internal(ed, "");

    ed->hwnd = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"NewPyCodeEditor", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS,
        (int)x, (int)y, (int)w, (int)h,
        parent, NULL, GetModuleHandleW(NULL), NULL
    );
    SetWindowLongPtrW(ed->hwnd, GWLP_USERDATA, (LONG_PTR)ed);
    ce_update_metrics(ed);
    ce_update_scrollbars(ed);
    return ed;
}

void* np_gui_codeedit_hwnd(void* p) {
    CeEditor* ed = (CeEditor*)p;
    return ed ? (void*)ed->hwnd : NULL;
}

void np_gui_codeedit_set_text(void* p, const char* text) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed) return;
    ce_clear_undo(ed);
    ce_load_text_internal(ed, text);
    ed->cur_line = ed->cur_col = ed->anc_line = ed->anc_col = 0;
    ed->scroll_y = ed->scroll_x = 0;
    ce_update_scrollbars(ed);
    InvalidateRect(ed->hwnd, NULL, FALSE);
}

char* np_gui_codeedit_get_text(void* p) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed) return ce_strdup_gc("");
    char* tmp = ce_get_all_text_c(ed);
    char* out = ce_strdup_gc(tmp);
    free(tmp);
    return out;
}

int64_t np_gui_codeedit_line_count(void* p) {
    CeEditor* ed = (CeEditor*)p;
    return ed ? (int64_t)ed->line_count : 0;
}

char* np_gui_codeedit_get_line(void* p, int64_t line_1based) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed || line_1based < 1 || line_1based > ed->line_count) return ce_strdup_gc("");
    return ce_strdup_gc(ed->lines[line_1based - 1].data);
}

void np_gui_codeedit_set_language(void* p, const char* lang) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed) return;
    ed->language = np_codeedit_parse_lang(lang);
    ce_relex_all(ed);
    InvalidateRect(ed->hwnd, NULL, FALSE);
}

void np_gui_codeedit_set_custom_keywords(void* p, const char* kw_pipe, const char* types_pipe, const char* line_comment) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed) return;
    free(ed->custom_kw);
    free(ed->custom_types);
    ed->custom_kw = ce_strdup_c(kw_pipe ? kw_pipe : "");
    ed->custom_types = ce_strdup_c(types_pipe ? types_pipe : "");
    strncpy(ed->custom_comment, line_comment ? line_comment : "#", sizeof(ed->custom_comment) - 1);
    ed->custom_comment[sizeof(ed->custom_comment) - 1] = '\0';
    ed->language = LANG_CUSTOM;
    ce_relex_all(ed);
    InvalidateRect(ed->hwnd, NULL, FALSE);
}

void np_gui_codeedit_set_theme(void* p, const char* theme) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed) return;
    ce_apply_theme(ed, theme);
    InvalidateRect(ed->hwnd, NULL, FALSE);
}

void np_gui_codeedit_set_color(void* p, const char* role, int64_t rgb_hex) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed || !role) return;
    int slot = -1;
    if (_stricmp(role, "bg") == 0) slot = COL_BG;
    else if (_stricmp(role, "fg") == 0) slot = COL_FG;
    else if (_stricmp(role, "gutter_bg") == 0) slot = COL_GUTTER_BG;
    else if (_stricmp(role, "gutter_fg") == 0) slot = COL_GUTTER_FG;
    else if (_stricmp(role, "active_line") == 0) slot = COL_ACTIVE_LINE;
    else if (_stricmp(role, "selection") == 0) slot = COL_SELECTION;
    else if (_stricmp(role, "caret") == 0) slot = COL_CARET;
    else if (_stricmp(role, "keyword") == 0) slot = COL_TOK_BASE + TOK_KEYWORD;
    else if (_stricmp(role, "type") == 0) slot = COL_TOK_BASE + TOK_TYPE;
    else if (_stricmp(role, "builtin") == 0) slot = COL_TOK_BASE + TOK_BUILTIN;
    else if (_stricmp(role, "string") == 0) slot = COL_TOK_BASE + TOK_STRING;
    else if (_stricmp(role, "comment") == 0) slot = COL_TOK_BASE + TOK_COMMENT;
    else if (_stricmp(role, "number") == 0) slot = COL_TOK_BASE + TOK_NUMBER;
    else if (_stricmp(role, "operator") == 0) slot = COL_TOK_BASE + TOK_OPERATOR;
    else if (_stricmp(role, "func") == 0) slot = COL_TOK_BASE + TOK_FUNC;
    else if (_stricmp(role, "decorator") == 0) slot = COL_TOK_BASE + TOK_DECORATOR;
    if (slot >= 0 && slot < CE_COLOR_SLOTS) {
        ed->colors[slot] = ce_rgb((uint32_t)rgb_hex);
        InvalidateRect(ed->hwnd, NULL, FALSE);
    }
}

void np_gui_codeedit_set_font(void* p, const char* family, int64_t size) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed) return;
    if (family && *family) {
        strncpy(ed->font_family, family, sizeof(ed->font_family) - 1);
        ed->font_family[sizeof(ed->font_family) - 1] = '\0';
    }
    if (size >= 6 && size <= 48) ed->font_size = (int)size;
    ce_update_metrics(ed);
    ce_update_scrollbars(ed);
    InvalidateRect(ed->hwnd, NULL, FALSE);
}

void np_gui_codeedit_set_tab_size(void* p, int64_t n) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed || n < 1 || n > 16) return;
    ed->tab_size = (int)n;
    InvalidateRect(ed->hwnd, NULL, FALSE);
}

void np_gui_codeedit_set_read_only(void* p, int64_t ro) {
    CeEditor* ed = (CeEditor*)p;
    if (ed) ed->read_only = ro ? 1 : 0;
}

void np_gui_codeedit_set_line_numbers(void* p, int64_t show) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed) return;
    ed->show_line_numbers = show ? 1 : 0;
    ce_update_scrollbars(ed);
    InvalidateRect(ed->hwnd, NULL, FALSE);
}

void np_gui_codeedit_goto_line(void* p, int64_t line_1based, int64_t col_1based) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed) return;
    ed->cur_line = (int)line_1based - 1;
    ed->cur_col = (int)col_1based - 1;
    ce_clamp_pos(ed, &ed->cur_line, &ed->cur_col);
    ed->anc_line = ed->cur_line; ed->anc_col = ed->cur_col;
    ce_ensure_caret_visible(ed);
    ce_notify_cursor(ed);
    InvalidateRect(ed->hwnd, NULL, FALSE);
}

int64_t np_gui_codeedit_cursor_line(void* p) {
    CeEditor* ed = (CeEditor*)p;
    return ed ? (int64_t)(ed->cur_line + 1) : 1;
}

int64_t np_gui_codeedit_cursor_col(void* p) {
    CeEditor* ed = (CeEditor*)p;
    return ed ? (int64_t)(ed->cur_col + 1) : 1;
}

int64_t np_gui_codeedit_caret_screen_x(void* p) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed || !ed->hwnd) return -1;
    int gutter = ce_calc_gutter(ed);
    int text_x0 = gutter + 6;
    int cx = text_x0 + ce_col_to_visual(ed, ed->cur_line, ed->cur_col) * ed->char_w - ed->scroll_x;
    POINT pt;
    pt.x = cx;
    pt.y = 0;
    HWND root = GetAncestor(ed->hwnd, GA_ROOT);
    if (root) {
        MapWindowPoints(ed->hwnd, root, &pt, 1);
    } else {
        ClientToScreen(ed->hwnd, &pt);
    }
    return (int64_t)pt.x;
}

int64_t np_gui_codeedit_caret_screen_y(void* p) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed || !ed->hwnd) return -1;
    int cy = (ed->cur_line - ed->scroll_y) * ed->line_h + ed->line_h;
    POINT pt;
    pt.x = 0;
    pt.y = cy;
    HWND root = GetAncestor(ed->hwnd, GA_ROOT);
    if (root) {
        MapWindowPoints(ed->hwnd, root, &pt, 1);
    } else {
        ClientToScreen(ed->hwnd, &pt);
    }
    return (int64_t)pt.y;
}

char* np_gui_codeedit_selected_text(void* p) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed) return ce_strdup_gc("");
    char* tmp = ce_get_selected_text_c(ed);
    char* out = ce_strdup_gc(tmp);
    free(tmp);
    return out;
}

void np_gui_codeedit_insert_text(void* p, const char* text) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed || !text) return;
    ce_push_undo(ed);
    ce_insert_text_no_undo(ed, text);
    ce_ensure_caret_visible(ed);
    ce_notify_change(ed);
    ce_notify_cursor(ed);
    InvalidateRect(ed->hwnd, NULL, FALSE);
}

void np_gui_codeedit_undo(void* p) { CeEditor* ed = (CeEditor*)p; if (ed) ce_do_undo(ed); }
void np_gui_codeedit_redo(void* p) { CeEditor* ed = (CeEditor*)p; if (ed) ce_do_redo(ed); }
void np_gui_codeedit_copy(void* p) { CeEditor* ed = (CeEditor*)p; if (ed) ce_copy_clipboard(ed); }
void np_gui_codeedit_paste(void* p) { CeEditor* ed = (CeEditor*)p; if (ed) ce_paste_clipboard(ed); }

void np_gui_codeedit_cut(void* p) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed || ed->read_only) return;
    ce_copy_clipboard(ed);
    if (ce_has_sel(ed)) {
        ce_push_undo(ed);
        ce_delete_selection_no_undo(ed);
        ce_ensure_caret_visible(ed);
        ce_notify_change(ed);
        ce_notify_cursor(ed);
        InvalidateRect(ed->hwnd, NULL, FALSE);
    }
}

void np_gui_codeedit_select_all(void* p) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed) return;
    ed->anc_line = 0; ed->anc_col = 0;
    ed->cur_line = ed->line_count - 1; ed->cur_col = ed->lines[ed->cur_line].len;
    ce_notify_cursor(ed);
    InvalidateRect(ed->hwnd, NULL, FALSE);
}

void np_gui_codeedit_set_marker(void* p, int64_t line_1based, int64_t kind) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed || line_1based < 1 || line_1based > ed->line_count) return;
    ed->lines[line_1based - 1].marker = (int)kind;
    InvalidateRect(ed->hwnd, NULL, FALSE);
}

int64_t np_gui_codeedit_get_marker(void* p, int64_t line_1based) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed || line_1based < 1 || line_1based > ed->line_count) return 0;
    return (int64_t)ed->lines[line_1based - 1].marker;
}

void np_gui_codeedit_clear_markers(void* p) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed) return;
    for (int i = 0; i < ed->line_count; ++i) ed->lines[i].marker = 0;
    InvalidateRect(ed->hwnd, NULL, FALSE);
}

void np_gui_codeedit_add_diagnostic(void* p, int64_t line_1based, int64_t col_start, int64_t col_end, int64_t severity, const char* msg) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed) return;
    if (ed->diag_count >= ed->diag_cap) {
        int nc = ed->diag_cap ? ed->diag_cap * 2 : 16;
        ed->diags = (CeDiag*)realloc(ed->diags, (size_t)nc * sizeof(CeDiag));
        ed->diag_cap = nc;
    }
    CeDiag* d = &ed->diags[ed->diag_count++];
    d->line = (int)line_1based - 1;
    d->col_start = (int)col_start - 1;
    d->col_end = (int)col_end - 1;
    d->severity = (int)severity;
    d->msg = ce_strdup_c(msg ? msg : "");
    InvalidateRect(ed->hwnd, NULL, FALSE);
}

void np_gui_codeedit_clear_diagnostics(void* p) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed) return;
    for (int i = 0; i < ed->diag_count; ++i) free(ed->diags[i].msg);
    ed->diag_count = 0;
    InvalidateRect(ed->hwnd, NULL, FALSE);
}

int64_t np_gui_codeedit_find_next(void* p, const char* query) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed) return 0;
    if (query && query[0]) {
        free(ed->search_query);
        ed->search_query = ce_strdup_c(query);
    }
    if (!ed->search_query || !ed->search_query[0]) {
        InvalidateRect(ed->hwnd, NULL, FALSE);
        return 0;
    }
    int qlen = (int)strlen(ed->search_query);
    int start_l = ed->cur_line;
    int start_c = ed->cur_col;
    for (int pass = 0; pass < 2; ++pass) {
        int ln_from = (pass == 0) ? start_l : 0;
        int ln_to   = (pass == 0) ? ed->line_count : start_l + 1;
        for (int ln = ln_from; ln < ln_to; ++ln) {
            CeLine* l = &ed->lines[ln];
            int c0 = (pass == 0 && ln == start_l) ? start_c : 0;
            if (c0 > l->len) continue;
            const char* f = strstr(l->data + c0, ed->search_query);
            if (f) {
                int col = (int)(f - l->data);
                ed->anc_line = ln; ed->anc_col = col;
                ed->cur_line = ln; ed->cur_col = col + qlen;
                ce_ensure_caret_visible(ed);
                ce_notify_cursor(ed);
                InvalidateRect(ed->hwnd, NULL, FALSE);
                return (int64_t)(ln + 1);
            }
        }
    }
    InvalidateRect(ed->hwnd, NULL, FALSE);
    return 0;
}

void np_gui_codeedit_clear_search(void* p) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed) return;
    free(ed->search_query);
    ed->search_query = NULL;
    InvalidateRect(ed->hwnd, NULL, FALSE);
}

void np_gui_codeedit_on_change(void* p, void* cb)       { CeEditor* ed = (CeEditor*)p; if (ed) ed->on_change = (CeVoidCb)cb; }
void np_gui_codeedit_on_cursor(void* p, void* cb)       { CeEditor* ed = (CeEditor*)p; if (ed) ed->on_cursor = (CeInt2Cb)cb; }
void np_gui_codeedit_on_gutter_click(void* p, void* cb) { CeEditor* ed = (CeEditor*)p; if (ed) ed->on_gutter_click = (CeIntCb)cb; }
void np_gui_codeedit_on_save(void* p, void* cb)         { CeEditor* ed = (CeEditor*)p; if (ed) ed->on_save = (CeVoidCb)cb; }
void np_gui_codeedit_on_hover(void* p, void* cb)        { CeEditor* ed = (CeEditor*)p; if (ed) ed->on_hover = (CeInt2Cb)cb; }
void np_gui_codeedit_add_context_item(void* p, const char* label, void* cb) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed || !label || ed->ctx_count >= 32) return;
    int i = ed->ctx_count++;
    snprintf(ed->ctx_labels[i], sizeof(ed->ctx_labels[i]), "%s", label);
    ed->ctx_cbs[i] = (CeVoidCb)cb;
    ed->ctx_is_sep[i] = 0;
}
void np_gui_codeedit_add_context_sep(void* p) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed || ed->ctx_count >= 32) return;
    int i = ed->ctx_count++;
    ed->ctx_labels[i][0] = '\0';
    ed->ctx_cbs[i] = NULL;
    ed->ctx_is_sep[i] = 1;
}
void np_gui_codeedit_clear_context_menu(void* p) {
    CeEditor* ed = (CeEditor*)p;
    if (ed) ed->ctx_count = 0;
}

static void ce_show_tooltip_at(CeEditor* ed, const char* text, int client_x, int client_y) {
    if (!ed || !ed->hwnd) return;
    if (!text || !text[0] || !IsWindowVisible(ed->hwnd) ||
        GetForegroundWindow() != GetAncestor(ed->hwnd, GA_ROOT)) {
        ce_hide_tooltip(ed);
        return;
    }
    if (!ed->hover_tip || !IsWindow(ed->hover_tip)) {
        ed->hover_tip = CreateWindowExW(
            WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"",
            WS_POPUP | WS_BORDER | SS_CENTER | SS_NOPREFIX,
            0, 0, 200, 24, ed->hwnd, NULL, GetModuleHandleW(NULL), NULL);
        if (!ed->hover_tip) return;
        if (ed->font) SendMessageW(ed->hover_tip, WM_SETFONT, (WPARAM)ed->font, TRUE);
    }
    int wlen = 0;
    wchar_t* wt = ce_u8_to_w(text, (int)strlen(text), &wlen);
    SetWindowTextW(ed->hover_tip, wt);
    HDC hdc = GetDC(ed->hover_tip);
    HFONT oldf = ed->font ? (HFONT)SelectObject(hdc, ed->font) : NULL;
    SIZE single_sz = { 160, 20 };
    GetTextExtentPoint32W(hdc, wt, (int)wcslen(wt), &single_sz);
    RECT rc = { 0, 0, 560, 0 };
    DrawTextW(hdc, wt, -1, &rc, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    if (oldf) SelectObject(hdc, oldf);
    ReleaseDC(ed->hover_tip, hdc);
    free(wt);

    int is_single = (rc.bottom <= single_sz.cy + 4);
    LONG_PTR st = GetWindowLongPtrW(ed->hover_tip, GWL_STYLE);
    if (is_single) st |= SS_CENTERIMAGE;
    else st &= ~SS_CENTERIMAGE;
    SetWindowLongPtrW(ed->hover_tip, GWL_STYLE, st);

    int tw = (int)rc.right + 24;
    if (tw < 60) tw = 60;
    if (tw > 584) tw = 584;
    int th = (int)rc.bottom + 12;
    if (th < 24) th = 24;
    POINT pt;
    pt.x = client_x;
    pt.y = client_y;
    ClientToScreen(ed->hwnd, &pt);
    SetWindowPos(ed->hover_tip, HWND_TOP, pt.x, pt.y, tw, th, SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_FRAMECHANGED);
    ShowWindow(ed->hover_tip, SW_SHOWNOACTIVATE);
    InvalidateRect(ed->hover_tip, NULL, TRUE);
    UpdateWindow(ed->hover_tip);
}

void np_gui_codeedit_show_tooltip(void* p, const char* text) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed) return;
    if (!text || !text[0]) {
        if (ed->hwnd) KillTimer(ed->hwnd, 99);
        ed->hover_pending = 0;
    }
    ce_show_tooltip_at(ed, text, ed->hover_x, ed->hover_y + ed->line_h);
}

void np_gui_codeedit_show_caret_tooltip(void* p, const char* text) {
    CeEditor* ed = (CeEditor*)p;
    if (!ed) return;
    if (ed->hwnd) KillTimer(ed->hwnd, 99);
    ed->hover_pending = 0;
    ed->sig_tip_active = (text && text[0]) ? 1 : 0;
    int gutter = ce_calc_gutter(ed);
    int cx = gutter + 6 + ce_col_to_visual(ed, ed->cur_line, ed->cur_col) * ed->char_w - ed->scroll_x;
    int cy = (ed->cur_line - ed->scroll_y) * ed->line_h + ed->line_h;
    ce_show_tooltip_at(ed, text, cx, cy);
}

#else
/* Non-Windows stubs */
int np_codeedit_lex_line(int l, const char* s, int n, int st, uint8_t* o, const char* a, const char* b, const char* c) { (void)l;(void)s;(void)n;(void)st;(void)o;(void)a;(void)b;(void)c; return 0; }
int np_codeedit_parse_lang(const char* l) { (void)l; return 0; }
void* np_gui_codeedit_new(void* w, int64_t x, int64_t y, int64_t wi, int64_t h) { (void)w;(void)x;(void)y;(void)wi;(void)h; return NULL; }
void* np_gui_codeedit_hwnd(void* p) { (void)p; return NULL; }
void np_gui_codeedit_set_text(void* p, const char* t) { (void)p;(void)t; }
char* np_gui_codeedit_get_text(void* p) { (void)p; return ce_strdup_gc(""); }
int64_t np_gui_codeedit_line_count(void* p) { (void)p; return 0; }
char* np_gui_codeedit_get_line(void* p, int64_t n) { (void)p;(void)n; return ce_strdup_gc(""); }
void np_gui_codeedit_set_language(void* p, const char* l) { (void)p;(void)l; }
void np_gui_codeedit_set_custom_keywords(void* p, const char* a, const char* b, const char* c) { (void)p;(void)a;(void)b;(void)c; }
void np_gui_codeedit_set_theme(void* p, const char* t) { (void)p;(void)t; }
void np_gui_codeedit_set_color(void* p, const char* r, int64_t c) { (void)p;(void)r;(void)c; }
void np_gui_codeedit_set_font(void* p, const char* f, int64_t s) { (void)p;(void)f;(void)s; }
void np_gui_codeedit_set_tab_size(void* p, int64_t n) { (void)p;(void)n; }
void np_gui_codeedit_set_read_only(void* p, int64_t r) { (void)p;(void)r; }
void np_gui_codeedit_set_line_numbers(void* p, int64_t s) { (void)p;(void)s; }
void np_gui_codeedit_goto_line(void* p, int64_t l, int64_t c) { (void)p;(void)l;(void)c; }
int64_t np_gui_codeedit_cursor_line(void* p) { (void)p; return 1; }
int64_t np_gui_codeedit_cursor_col(void* p) { (void)p; return 1; }
int64_t np_gui_codeedit_caret_screen_x(void* p) { (void)p; return -1; }
int64_t np_gui_codeedit_caret_screen_y(void* p) { (void)p; return -1; }
char* np_gui_codeedit_selected_text(void* p) { (void)p; return ce_strdup_gc(""); }
void np_gui_codeedit_insert_text(void* p, const char* t) { (void)p;(void)t; }
void np_gui_codeedit_undo(void* p) { (void)p; }
void np_gui_codeedit_redo(void* p) { (void)p; }
void np_gui_codeedit_copy(void* p) { (void)p; }
void np_gui_codeedit_cut(void* p) { (void)p; }
void np_gui_codeedit_paste(void* p) { (void)p; }
void np_gui_codeedit_select_all(void* p) { (void)p; }
void np_gui_codeedit_set_marker(void* p, int64_t l, int64_t k) { (void)p;(void)l;(void)k; }
int64_t np_gui_codeedit_get_marker(void* p, int64_t l) { (void)p;(void)l; return 0; }
void np_gui_codeedit_clear_markers(void* p) { (void)p; }
void np_gui_codeedit_add_diagnostic(void* p, int64_t l, int64_t a, int64_t b, int64_t s, const char* m) { (void)p;(void)l;(void)a;(void)b;(void)s;(void)m; }
void np_gui_codeedit_clear_diagnostics(void* p) { (void)p; }
int64_t np_gui_codeedit_find_next(void* p, const char* q) { (void)p;(void)q; return 0; }
void np_gui_codeedit_clear_search(void* p) { (void)p; }
void np_gui_codeedit_on_change(void* p, void* c) { (void)p;(void)c; }
void np_gui_codeedit_on_cursor(void* p, void* c) { (void)p;(void)c; }
void np_gui_codeedit_on_gutter_click(void* p, void* c) { (void)p;(void)c; }
void np_gui_codeedit_on_save(void* p, void* c) { (void)p;(void)c; }
void np_gui_codeedit_on_hover(void* p, void* c) { (void)p;(void)c; }
void np_gui_codeedit_add_context_item(void* p, const char* l, void* c) { (void)p;(void)l;(void)c; }
void np_gui_codeedit_add_context_sep(void* p) { (void)p; }
void np_gui_codeedit_clear_context_menu(void* p) { (void)p; }
void np_gui_codeedit_show_tooltip(void* p, const char* t) { (void)p;(void)t; }
void np_gui_codeedit_show_caret_tooltip(void* p, const char* t) { (void)p;(void)t; }
#endif
