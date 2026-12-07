/* =========================================================================
 * NewPy Runtime: Optional Dynamic Scintilla Editor Engine (std/scintilla)
 *
 * Dynamically loads Scintilla.dll or SciLexer.dll at runtime (zero compile-
 * time dependency). Reuses NewPy's built-in incremental multi-language lexer
 * via SCLEX_CONTAINER (SCN_STYLENEEDED) so NewPy, Python, C/C++, JS/TS,
 * JSON, SQL, and HTML syntax highlighting works out of the box even with
 * bare Scintilla.dll (no Lexilla.dll required).
 * ========================================================================= */

#define _CRT_SECURE_NO_WARNINGS
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void* np_alloc(int64_t bytes);

static char* sci_strdup_gc(const char* s) {
    if (!s) s = "";
    size_t n = strlen(s);
    char* out = (char*)np_alloc((int64_t)(n + 1));
    if (n > 0) memcpy(out, s, n);
    out[n] = '\0';
    return out;
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "comctl32.lib")

extern void* np_gui_panel_hwnd(void* ph);
extern int np_codeedit_lex_line(
    int lang, const char* line, int len, int start_state, uint8_t* out_toks,
    const char* custom_kw, const char* custom_types, const char* custom_comment
);
extern int np_codeedit_parse_lang(const char* lang);

static wchar_t* sci_u8_to_w(const char* s) {
    if (!s) s = "";
    int need = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (need <= 0) need = 1;
    wchar_t* w = (wchar_t*)calloc((size_t)need, sizeof(wchar_t));
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, need);
    return w;
}

/* ---- Core Scintilla Message & Notification Constants ---- */
#define SCI_START                 2000
#define SCI_ADDTEXT               2001
#define SCI_INSERTTEXT            2003
#define SCI_CLEARALL              2004
#define SCI_GETLENGTH             2006
#define SCI_GETCURRENTPOS         2008
#define SCI_SETSEL                2160
#define SCI_GOTOPOS               2025
#define SCI_GOTOLINE              2024
#define SCI_GETLINE               2153
#define SCI_GETLINECOUNT          2154
#define SCI_LINEFROMPOSITION      2166
#define SCI_POSITIONFROMLINE      2167
#define SCI_GETLINELENGTH         2350
#define SCI_GETCOLUMN             2129
#define SCI_SETTEXT               2181
#define SCI_GETTEXT               2182
#define SCI_GETSELTEXT            2161
#define SCI_UNDO                  2176
#define SCI_REDO                  2011
#define SCI_CUT                   2177
#define SCI_COPY                  2178
#define SCI_PASTE                 2179
#define SCI_SELECTALL             2013
#define SCI_SETCODEPAGE           2037
#define SC_CP_UTF8                65001
#define SCI_SETREADONLY           2171
#define SCI_SETTABWIDTH           2036
#define SCI_SETUSETABS            2124
#define SCI_SETINDENTATIONGUIDES  2132
#define SC_IV_LOOKBOTH            3
#define SCI_SETCARETLINEVISIBLE   2096
#define SCI_SETCARETLINEBACK      2098
#define SCI_SETCARETFORE          2069
#define SCI_SETSELBACK            2068
#define SCI_SETTECHNOLOGY         2630
#define SC_TECHNOLOGY_DIRECTWRITE 1
#define SCI_SETBUFFEREDDRAW       2035
#define SCI_SETVIEWWS             2021

/* Styling */
#define STYLE_DEFAULT             32
#define STYLE_LINENUMBER          33
#define STYLE_BRACELIGHT          34
#define STYLE_INDENTGUIDE         37
#define SCI_STYLECLEARALL         2050
#define SCI_STYLESETFORE          2051
#define SCI_STYLESETBACK          2052
#define SCI_STYLESETBOLD          2053
#define SCI_STYLESETSIZE          2055
#define SCI_STYLESETFONT          2056
#define SCI_STARTSTYLING          2032
#define SCI_SETSTYLING            2033
#define SCI_GETENDSTYLED          2028
#define SCI_SETLINESTATE          2092
#define SCI_GETLINESTATE          2093
#define SCI_SETILEXER             4033
#define SCI_SETLEXER              4001
#define SCLEX_CONTAINER           0

/* Margins */
#define SCI_SETMARGINTYPEN        2240
#define SCI_SETMARGINWIDTHN       2242
#define SCI_SETMARGINMASKN        2244
#define SCI_SETMARGINSENSITIVEN   2246
#define SC_MARGIN_SYMBOL          0
#define SC_MARGIN_NUMBER          1
#define SC_MASK_FOLDERS           0xFE000000

/* Markers */
#define SCI_MARKERDEFINE          2040
#define SCI_MARKERSETFORE         2041
#define SCI_MARKERSETBACK         2042
#define SCI_MARKERADD             2043
#define SCI_MARKERDELETE          2044
#define SCI_MARKERDELETEALL       2045
#define SCI_MARKERGET             2046
#define SC_MARK_CIRCLE            0
#define SC_MARK_ROUNDRECT         1
#define SC_MARK_ARROW             2
#define SC_MARK_BACKGROUND        22

/* Indicators (Diagnostic Squiggles) */
#define SCI_INDICSETSTYLE         2080
#define SCI_INDICSETFORE          2082
#define SCI_SETINDICATORCURRENT   2500
#define SCI_INDICATORFILLRANGE    2504
#define SCI_INDICATORCLEARRANGE   2505
#define INDIC_SQUIGGLE            1

/* Direct function */
#define SCI_GETDIRECTFUNCTION     2184
#define SCI_GETDIRECTPOINTER      2185

/* Notifications */
#define SCN_STYLENEEDED           2000
#define SCN_MODIFIED              2008
#define SCN_UPDATEUI              2007
#define SCN_MARGINCLICK           2010
#define SC_MOD_INSERTTEXT         0x1
#define SC_MOD_DELETETEXT         0x2

typedef intptr_t (*SciDirectFn)(intptr_t ptr, unsigned int msg, uintptr_t wp, intptr_t lp);

typedef struct {
    NMHDR nmhdr;
    intptr_t position;
    int ch;
    int modifiers;
    int modificationType;
    const char* text;
    intptr_t length;
    intptr_t linesAdded;
    int message;
    uintptr_t wParam;
    intptr_t lParam;
    intptr_t line;
    int foldLevelNow;
    int foldLevelPrev;
    int margin;
    int listType;
    int x;
    int y;
    int token;
    intptr_t annotationLinesAdded;
    int updated;
    int listCompletionMethod;
    int characterSource;
} SciNotification;

typedef void (*SciVoidCb)(void);
typedef void (*SciIntCb)(int64_t);
typedef void (*SciInt2Cb)(int64_t, int64_t);

static HMODULE g_sci_dll = NULL;
static char g_sci_dll_path[MAX_PATH] = {0};

static int sci_try_load_path(const char* path) {
    if (!path || !*path) return 0;
    wchar_t* w = sci_u8_to_w(path);
    HMODULE m = LoadLibraryW(w);
    free(w);
    if (m) {
        g_sci_dll = m;
        snprintf(g_sci_dll_path, sizeof(g_sci_dll_path), "%s", path);
        return 1;
    }
    return 0;
}

static int sci_ensure_loaded(void) {
    if (g_sci_dll) return 1;
    static const char* const names[] = {
        "Scintilla.dll", "SciLexer.dll",
        "scintilla\\Scintilla.dll", "scintilla\\SciLexer.dll", NULL
    };
    /* Try executable directory first */
    char exe_dir[MAX_PATH] = {0};
    DWORD n = GetModuleFileNameA(NULL, exe_dir, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        char* slash = strrchr(exe_dir, '\\');
        if (slash) *(slash + 1) = '\0';
        for (int i = 0; names[i]; ++i) {
            char cand[MAX_PATH * 2];
            snprintf(cand, sizeof(cand), "%s%s", exe_dir, names[i]);
            if (sci_try_load_path(cand)) return 1;
        }
    }
    /* Try CWD / PATH */
    for (int i = 0; names[i]; ++i) {
        if (sci_try_load_path(names[i])) return 1;
    }
    return 0;
}

typedef struct SciEditor {
    HWND hwnd;
    HWND parent_hwnd;
    SciDirectFn fn;
    intptr_t ptr;
    int language;
    char font_family[64];
    int font_size;
    char theme[32];
    char* custom_kw;
    char* custom_types;
    char custom_comment[16];
    SciVoidCb on_change;
    SciInt2Cb on_cursor;
    SciIntCb on_gutter_click;
    int64_t on_change_id;
    int64_t on_cursor_id;
    int64_t on_gutter_id;
} SciEditor;

typedef void (*SciClosureVoidFn)(int64_t);
typedef void (*SciClosureInt2Fn)(int64_t, int64_t, int64_t);
typedef void (*SciClosureIntFn)(int64_t, int64_t);
static SciClosureVoidFn g_sci_change_dispatch = NULL;
static SciClosureInt2Fn g_sci_cursor_dispatch = NULL;
static SciClosureIntFn g_sci_gutter_dispatch = NULL;

static intptr_t sci_call(SciEditor* ed, unsigned int msg, uintptr_t wp, intptr_t lp) {
    if (!ed || !ed->hwnd) return 0;
    if (ed->fn && ed->ptr) return ed->fn(ed->ptr, msg, wp, lp);
    return (intptr_t)SendMessageW(ed->hwnd, msg, (WPARAM)wp, (LPARAM)lp);
}

static COLORREF sci_rgb(uint32_t hex) {
    return RGB((hex >> 16) & 0xFF, (hex >> 8) & 0xFF, hex & 0xFF);
}

static void sci_apply_theme(SciEditor* ed, const char* name) {
    if (!name) name = "dark";
    snprintf(ed->theme, sizeof(ed->theme), "%s", name);

    COLORREF bg, fg, gbg, gfg, act, sel, caret;
    COLORREF tok[12];
    if (_stricmp(name, "light") == 0) {
        bg = sci_rgb(0xFFFFFF); fg = sci_rgb(0x1E1E1E);
        gbg = sci_rgb(0xF3F3F3); gfg = sci_rgb(0x858585);
        act = sci_rgb(0xF3F7FD); sel = sci_rgb(0xADD6FF); caret = sci_rgb(0x1E1E1E);
        tok[0] = fg; tok[1] = sci_rgb(0x0000FF); tok[2] = sci_rgb(0x267F99);
        tok[3] = sci_rgb(0x795E26); tok[4] = sci_rgb(0xA31515); tok[5] = sci_rgb(0x008000);
        tok[6] = sci_rgb(0x098658); tok[7] = sci_rgb(0x444444); tok[8] = sci_rgb(0x795E26);
        tok[9] = sci_rgb(0xAF00DB); tok[10] = sci_rgb(0x800000); tok[11] = sci_rgb(0xE50000);
    } else if (_stricmp(name, "monokai") == 0) {
        bg = sci_rgb(0x272822); fg = sci_rgb(0xF8F8F2);
        gbg = sci_rgb(0x22231E); gfg = sci_rgb(0x75715E);
        act = sci_rgb(0x34352E); sel = sci_rgb(0x49483E); caret = sci_rgb(0xF8F8F0);
        tok[0] = fg; tok[1] = sci_rgb(0xF92672); tok[2] = sci_rgb(0x66D9EF);
        tok[3] = sci_rgb(0x66D9EF); tok[4] = sci_rgb(0xE6DB74); tok[5] = sci_rgb(0x75715E);
        tok[6] = sci_rgb(0xAE81FF); tok[7] = sci_rgb(0xF92672); tok[8] = sci_rgb(0xA6E22E);
        tok[9] = sci_rgb(0xFD971F); tok[10] = sci_rgb(0xF92672); tok[11] = sci_rgb(0xA6E22E);
    } else {
        bg = sci_rgb(0x1E1E1E); fg = sci_rgb(0xD4D4D4);
        gbg = sci_rgb(0x1B1B1B); gfg = sci_rgb(0x6E7681);
        act = sci_rgb(0x28282C); sel = sci_rgb(0x264F78); caret = sci_rgb(0xAEAFAD);
        tok[0] = fg; tok[1] = sci_rgb(0x569CD6); tok[2] = sci_rgb(0x4EC9B0);
        tok[3] = sci_rgb(0xDCDCAA); tok[4] = sci_rgb(0xCE9178); tok[5] = sci_rgb(0x6A9955);
        tok[6] = sci_rgb(0xB5CEA8); tok[7] = sci_rgb(0xC586C0); tok[8] = sci_rgb(0xDCDCAA);
        tok[9] = sci_rgb(0xC586C0); tok[10] = sci_rgb(0x569CD6); tok[11] = sci_rgb(0x9CDCFE);
    }

    sci_call(ed, SCI_STYLESETFONT, STYLE_DEFAULT, (intptr_t)ed->font_family);
    sci_call(ed, SCI_STYLESETSIZE, STYLE_DEFAULT, (intptr_t)ed->font_size);
    sci_call(ed, SCI_STYLESETFORE, STYLE_DEFAULT, (intptr_t)fg);
    sci_call(ed, SCI_STYLESETBACK, STYLE_DEFAULT, (intptr_t)bg);
    sci_call(ed, SCI_STYLECLEARALL, 0, 0);

    sci_call(ed, SCI_STYLESETFORE, STYLE_LINENUMBER, (intptr_t)gfg);
    sci_call(ed, SCI_STYLESETBACK, STYLE_LINENUMBER, (intptr_t)gbg);
    sci_call(ed, SCI_SETCARETLINEVISIBLE, 1, 0);
    sci_call(ed, SCI_SETCARETLINEBACK, (uintptr_t)act, 0);
    sci_call(ed, SCI_SETCARETFORE, (uintptr_t)caret, 0);
    sci_call(ed, SCI_SETSELBACK, 1, (intptr_t)sel);

    for (int i = 0; i < 12; ++i) {
        sci_call(ed, SCI_STYLESETFORE, (uintptr_t)i, (intptr_t)tok[i]);
        sci_call(ed, SCI_STYLESETBACK, (uintptr_t)i, (intptr_t)bg);
        if (i == 1) sci_call(ed, SCI_STYLESETBOLD, (uintptr_t)i, 1);
    }
}

static void sci_style_range(SciEditor* ed, intptr_t end_pos) {
    intptr_t start_pos = sci_call(ed, SCI_GETENDSTYLED, 0, 0);
    intptr_t start_line = sci_call(ed, SCI_LINEFROMPOSITION, (uintptr_t)start_pos, 0);
    intptr_t end_line   = sci_call(ed, SCI_LINEFROMPOSITION, (uintptr_t)end_pos, 0);
    intptr_t total_lines = sci_call(ed, SCI_GETLINECOUNT, 0, 0);
    if (end_line >= total_lines) end_line = total_lines - 1;

    int state = (start_line > 0) ? (int)sci_call(ed, SCI_GETLINESTATE, (uintptr_t)(start_line - 1), 0) : 0;
    for (intptr_t ln = start_line; ln <= end_line; ++ln) {
        intptr_t line_start = sci_call(ed, SCI_POSITIONFROMLINE, (uintptr_t)ln, 0);
        intptr_t line_len   = sci_call(ed, SCI_GETLINELENGTH, (uintptr_t)ln, 0);
        if (line_len <= 0) {
            sci_call(ed, SCI_SETLINESTATE, (uintptr_t)ln, (intptr_t)state);
            continue;
        }
        char* buf = (char*)malloc((size_t)line_len + 2);
        uint8_t* tok = (uint8_t*)malloc((size_t)line_len + 2);
        sci_call(ed, SCI_GETLINE, (uintptr_t)ln, (intptr_t)buf);
        buf[line_len] = '\0';

        state = np_codeedit_lex_line(ed->language, buf, (int)line_len, state, tok,
                                     ed->custom_kw, ed->custom_types, ed->custom_comment);
        sci_call(ed, SCI_SETLINESTATE, (uintptr_t)ln, (intptr_t)state);

        sci_call(ed, SCI_STARTSTYLING, (uintptr_t)line_start, 0);
        intptr_t i = 0;
        while (i < line_len) {
            uint8_t t = tok[i];
            intptr_t run = 1;
            while (i + run < line_len && tok[i + run] == t) run++;
            sci_call(ed, SCI_SETSTYLING, (uintptr_t)run, (intptr_t)t);
            i += run;
        }
        free(buf);
        free(tok);
    }
}

static LRESULT CALLBACK sci_parent_subclass(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR uid, DWORD_PTR dwRef) {
    (void)uid;
    SciEditor* ed = (SciEditor*)dwRef;
    if (msg == WM_NOTIFY && ed && lp) {
        SciNotification* scn = (SciNotification*)lp;
        if (scn->nmhdr.hwndFrom == ed->hwnd) {
            if (scn->nmhdr.code == SCN_STYLENEEDED) {
                sci_style_range(ed, scn->position);
                return 0;
            }
            if (scn->nmhdr.code == SCN_MODIFIED) {
                if (scn->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)) {
                    if (ed->on_change_id >= 0 && g_sci_change_dispatch) g_sci_change_dispatch(ed->on_change_id);
                    else if (ed->on_change) ed->on_change();
                }
                return 0;
            }
            if (scn->nmhdr.code == SCN_UPDATEUI && (ed->on_cursor || ed->on_cursor_id >= 0)) {
                intptr_t pos = sci_call(ed, SCI_GETCURRENTPOS, 0, 0);
                intptr_t ln  = sci_call(ed, SCI_LINEFROMPOSITION, (uintptr_t)pos, 0);
                intptr_t col = sci_call(ed, SCI_GETCOLUMN, (uintptr_t)pos, 0);
                if (ed->on_cursor_id >= 0 && g_sci_cursor_dispatch) g_sci_cursor_dispatch(ed->on_cursor_id, (int64_t)(ln + 1), (int64_t)(col + 1));
                else if (ed->on_cursor) ed->on_cursor((int64_t)(ln + 1), (int64_t)(col + 1));
                return 0;
            }
            if (scn->nmhdr.code == SCN_MARGINCLICK) {
                intptr_t ln = sci_call(ed, SCI_LINEFROMPOSITION, (uintptr_t)scn->position, 0);
                intptr_t mask = sci_call(ed, SCI_MARKERGET, (uintptr_t)ln, 0);
                if (mask & (1 << 1)) sci_call(ed, SCI_MARKERDELETE, (uintptr_t)ln, 1);
                else sci_call(ed, SCI_MARKERADD, (uintptr_t)ln, 1);
                if (ed->on_gutter_id >= 0 && g_sci_gutter_dispatch) g_sci_gutter_dispatch(ed->on_gutter_id, (int64_t)(ln + 1));
                else if (ed->on_gutter_click) ed->on_gutter_click((int64_t)(ln + 1));
                return 0;
            }
        }
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

/* =========================================================================
 * Exported Runtime C API
 * ========================================================================= */
int64_t np_sci_load(const char* dll_path) {
    if (dll_path && *dll_path) return sci_try_load_path(dll_path) ? 1 : 0;
    return sci_ensure_loaded() ? 1 : 0;
}

int64_t np_sci_is_available(void) {
    return sci_ensure_loaded() ? 1 : 0;
}

char* np_sci_dll_path(void) {
    sci_ensure_loaded();
    return sci_strdup_gc(g_sci_dll_path);
}

void* np_sci_new(void* win_or_panel, int64_t x, int64_t y, int64_t w, int64_t h) {
    if (!sci_ensure_loaded()) return NULL;
    HWND parent = (HWND)np_gui_panel_hwnd(win_or_panel);
    if (!parent) return NULL;

    HWND hwnd = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"Scintilla", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPCHILDREN,
        (int)x, (int)y, (int)w, (int)h,
        parent, NULL, GetModuleHandleW(NULL), NULL
    );
    if (!hwnd) return NULL;

    SciEditor* ed = (SciEditor*)calloc(1, sizeof(SciEditor));
    if (!ed) return NULL;
    ed->on_change_id = -1;
    ed->on_cursor_id = -1;
    ed->on_gutter_id = -1;
    ed->hwnd = hwnd;
    ed->parent_hwnd = parent;
    ed->fn  = (SciDirectFn)SendMessageW(hwnd, SCI_GETDIRECTFUNCTION, 0, 0);
    ed->ptr = (intptr_t)SendMessageW(hwnd, SCI_GETDIRECTPOINTER, 0, 0);
    ed->language = np_codeedit_parse_lang("newpy");
    snprintf(ed->font_family, sizeof(ed->font_family), "%s", "Consolas");
    ed->font_size = 11;

    sci_call(ed, SCI_SETCODEPAGE, SC_CP_UTF8, 0);
    sci_call(ed, SCI_SETTECHNOLOGY, SC_TECHNOLOGY_DIRECTWRITE, 0);
    sci_call(ed, SCI_SETBUFFEREDDRAW, 1, 0);
    sci_call(ed, SCI_SETLEXER, SCLEX_CONTAINER, 0);
    sci_call(ed, SCI_SETTABWIDTH, 4, 0);
    sci_call(ed, SCI_SETUSETABS, 0, 0);
    sci_call(ed, SCI_SETINDENTATIONGUIDES, SC_IV_LOOKBOTH, 0);

    /* Margin 0: line numbers; Margin 1: clickable markers */
    sci_call(ed, SCI_SETMARGINTYPEN, 0, SC_MARGIN_NUMBER);
    sci_call(ed, SCI_SETMARGINWIDTHN, 0, 46);
    sci_call(ed, SCI_SETMARGINTYPEN, 1, SC_MARGIN_SYMBOL);
    sci_call(ed, SCI_SETMARGINWIDTHN, 1, 16);
    sci_call(ed, SCI_SETMARGINMASKN, 1, ~SC_MASK_FOLDERS);
    sci_call(ed, SCI_SETMARGINSENSITIVEN, 1, 1);

    /* Markers 1=breakpoint(red), 2=bookmark(blue), 3=exec(yellow) */
    sci_call(ed, SCI_MARKERDEFINE, 1, SC_MARK_CIRCLE);
    sci_call(ed, SCI_MARKERSETFORE, 1, RGB(229, 57, 53));
    sci_call(ed, SCI_MARKERSETBACK, 1, RGB(229, 57, 53));
    sci_call(ed, SCI_MARKERDEFINE, 2, SC_MARK_ROUNDRECT);
    sci_call(ed, SCI_MARKERSETFORE, 2, RGB(66, 165, 245));
    sci_call(ed, SCI_MARKERSETBACK, 2, RGB(66, 165, 245));
    sci_call(ed, SCI_MARKERDEFINE, 3, SC_MARK_BACKGROUND);
    sci_call(ed, SCI_MARKERSETBACK, 3, RGB(92, 82, 32));

    /* Indicators 0=error squiggle, 1=warning squiggle, 2=info squiggle */
    sci_call(ed, SCI_INDICSETSTYLE, 0, INDIC_SQUIGGLE);
    sci_call(ed, SCI_INDICSETFORE, 0, RGB(244, 71, 71));
    sci_call(ed, SCI_INDICSETSTYLE, 1, INDIC_SQUIGGLE);
    sci_call(ed, SCI_INDICSETFORE, 1, RGB(229, 192, 123));
    sci_call(ed, SCI_INDICSETSTYLE, 2, INDIC_SQUIGGLE);
    sci_call(ed, SCI_INDICSETFORE, 2, RGB(86, 156, 214));

    sci_apply_theme(ed, "dark");
    SetWindowSubclass(parent, sci_parent_subclass, (UINT_PTR)ed, (DWORD_PTR)ed);
    return ed;
}

void* np_sci_hwnd(void* p) {
    SciEditor* ed = (SciEditor*)p;
    return ed ? (void*)ed->hwnd : NULL;
}

int64_t np_sci_is_valid(void* p) {
    SciEditor* ed = (SciEditor*)p;
    return (ed && ed->hwnd) ? 1 : 0;
}

int64_t np_sci_send(void* p, int64_t msg, int64_t wp, int64_t lp) {
    SciEditor* ed = (SciEditor*)p;
    return ed ? (int64_t)sci_call(ed, (unsigned int)msg, (uintptr_t)wp, (intptr_t)lp) : 0;
}

void np_sci_set_text(void* p, const char* text) {
    SciEditor* ed = (SciEditor*)p;
    if (!ed) return;
    sci_call(ed, SCI_SETTEXT, 0, (intptr_t)(text ? text : ""));
    intptr_t len = sci_call(ed, SCI_GETLENGTH, 0, 0);
    sci_style_range(ed, len);
}

char* np_sci_get_text(void* p) {
    SciEditor* ed = (SciEditor*)p;
    if (!ed) return sci_strdup_gc("");
    intptr_t len = sci_call(ed, SCI_GETLENGTH, 0, 0);
    char* buf = (char*)calloc((size_t)len + 2, 1);
    sci_call(ed, SCI_GETTEXT, (uintptr_t)(len + 1), (intptr_t)buf);
    char* out = sci_strdup_gc(buf);
    free(buf);
    return out;
}

int64_t np_sci_line_count(void* p) {
    SciEditor* ed = (SciEditor*)p;
    return ed ? (int64_t)sci_call(ed, SCI_GETLINECOUNT, 0, 0) : 0;
}

void np_sci_set_language(void* p, const char* lang) {
    SciEditor* ed = (SciEditor*)p;
    if (!ed) return;
    ed->language = np_codeedit_parse_lang(lang);
    sci_call(ed, SCI_STARTSTYLING, 0, 0);
    intptr_t len = sci_call(ed, SCI_GETLENGTH, 0, 0);
    sci_style_range(ed, len);
}

void np_sci_set_theme(void* p, const char* theme) {
    SciEditor* ed = (SciEditor*)p;
    if (ed) sci_apply_theme(ed, theme);
}

void np_sci_set_font(void* p, const char* family, int64_t size) {
    SciEditor* ed = (SciEditor*)p;
    if (!ed) return;
    if (family && *family) {
        snprintf(ed->font_family, sizeof(ed->font_family), "%s", family);
    }
    if (size >= 6 && size <= 48) ed->font_size = (int)size;
    sci_apply_theme(ed, ed->theme);
}

void np_sci_set_tab_size(void* p, int64_t n) {
    SciEditor* ed = (SciEditor*)p;
    if (ed && n > 0) sci_call(ed, SCI_SETTABWIDTH, (uintptr_t)n, 0);
}

void np_sci_set_read_only(void* p, int64_t ro) {
    SciEditor* ed = (SciEditor*)p;
    if (ed) sci_call(ed, SCI_SETREADONLY, ro ? 1 : 0, 0);
}

void np_sci_goto_line(void* p, int64_t line_1based) {
    SciEditor* ed = (SciEditor*)p;
    if (ed && line_1based >= 1) sci_call(ed, SCI_GOTOLINE, (uintptr_t)(line_1based - 1), 0);
}

int64_t np_sci_cursor_line(void* p) {
    SciEditor* ed = (SciEditor*)p;
    if (!ed) return 1;
    intptr_t pos = sci_call(ed, SCI_GETCURRENTPOS, 0, 0);
    return (int64_t)sci_call(ed, SCI_LINEFROMPOSITION, (uintptr_t)pos, 0) + 1;
}

int64_t np_sci_cursor_col(void* p) {
    SciEditor* ed = (SciEditor*)p;
    if (!ed) return 1;
    intptr_t pos = sci_call(ed, SCI_GETCURRENTPOS, 0, 0);
    return (int64_t)sci_call(ed, SCI_GETCOLUMN, (uintptr_t)pos, 0) + 1;
}

void np_sci_undo(void* p) { SciEditor* ed = (SciEditor*)p; if (ed) sci_call(ed, SCI_UNDO, 0, 0); }
void np_sci_redo(void* p) { SciEditor* ed = (SciEditor*)p; if (ed) sci_call(ed, SCI_REDO, 0, 0); }
void np_sci_copy(void* p) { SciEditor* ed = (SciEditor*)p; if (ed) sci_call(ed, SCI_COPY, 0, 0); }
void np_sci_cut(void* p)  { SciEditor* ed = (SciEditor*)p; if (ed) sci_call(ed, SCI_CUT, 0, 0); }
void np_sci_paste(void* p){ SciEditor* ed = (SciEditor*)p; if (ed) sci_call(ed, SCI_PASTE, 0, 0); }
void np_sci_select_all(void* p) { SciEditor* ed = (SciEditor*)p; if (ed) sci_call(ed, SCI_SELECTALL, 0, 0); }

void np_sci_set_marker(void* p, int64_t line_1based, int64_t kind) {
    SciEditor* ed = (SciEditor*)p;
    if (!ed || line_1based < 1) return;
    if (kind <= 0) {
        sci_call(ed, SCI_MARKERDELETE, (uintptr_t)(line_1based - 1), 1);
        sci_call(ed, SCI_MARKERDELETE, (uintptr_t)(line_1based - 1), 2);
        sci_call(ed, SCI_MARKERDELETE, (uintptr_t)(line_1based - 1), 3);
    } else {
        sci_call(ed, SCI_MARKERADD, (uintptr_t)(line_1based - 1), (intptr_t)kind);
    }
}

void np_sci_clear_markers(void* p) {
    SciEditor* ed = (SciEditor*)p;
    if (ed) sci_call(ed, SCI_MARKERDELETEALL, (uintptr_t)-1, 0);
}

void np_sci_add_diagnostic(void* p, int64_t line_1based, int64_t col_start, int64_t col_end, int64_t severity) {
    SciEditor* ed = (SciEditor*)p;
    if (!ed || line_1based < 1) return;
    intptr_t line_pos = sci_call(ed, SCI_POSITIONFROMLINE, (uintptr_t)(line_1based - 1), 0);
    intptr_t start = line_pos + (col_start > 0 ? col_start - 1 : 0);
    intptr_t len = (col_end > col_start) ? (col_end - col_start) : 1;
    int indic = (severity == 1) ? 0 : (severity == 2) ? 1 : 2;
    sci_call(ed, SCI_SETINDICATORCURRENT, (uintptr_t)indic, 0);
    sci_call(ed, SCI_INDICATORFILLRANGE, (uintptr_t)start, len);
}

void np_sci_clear_diagnostics(void* p) {
    SciEditor* ed = (SciEditor*)p;
    if (!ed) return;
    intptr_t len = sci_call(ed, SCI_GETLENGTH, 0, 0);
    for (int i = 0; i < 3; ++i) {
        sci_call(ed, SCI_SETINDICATORCURRENT, (uintptr_t)i, 0);
        sci_call(ed, SCI_INDICATORCLEARRANGE, 0, len);
    }
}

void np_sci_set_closure_dispatchers(void* change_fn, void* cursor_fn, void* gutter_fn) {
    g_sci_change_dispatch = (SciClosureVoidFn)change_fn;
    g_sci_cursor_dispatch = (SciClosureInt2Fn)cursor_fn;
    g_sci_gutter_dispatch = (SciClosureIntFn)gutter_fn;
}
void np_sci_on_change(void* p, void* cb)       { SciEditor* ed = (SciEditor*)p; if (ed) { ed->on_change = (SciVoidCb)cb; ed->on_change_id = -1; } }
void np_sci_on_cursor(void* p, void* cb)       { SciEditor* ed = (SciEditor*)p; if (ed) { ed->on_cursor = (SciInt2Cb)cb; ed->on_cursor_id = -1; } }
void np_sci_on_gutter_click(void* p, void* cb) { SciEditor* ed = (SciEditor*)p; if (ed) { ed->on_gutter_click = (SciIntCb)cb; ed->on_gutter_id = -1; } }
void np_sci_on_change_id(void* p, int64_t id)       { SciEditor* ed = (SciEditor*)p; if (ed) { ed->on_change_id = id; ed->on_change = NULL; } }
void np_sci_on_cursor_id(void* p, int64_t id)       { SciEditor* ed = (SciEditor*)p; if (ed) { ed->on_cursor_id = id; ed->on_cursor = NULL; } }
void np_sci_on_gutter_click_id(void* p, int64_t id) { SciEditor* ed = (SciEditor*)p; if (ed) { ed->on_gutter_id = id; ed->on_gutter_click = NULL; } }

#else
int64_t np_sci_load(const char* p) { (void)p; return 0; }
int64_t np_sci_is_available(void) { return 0; }
char* np_sci_dll_path(void) { return sci_strdup_gc(""); }
void* np_sci_new(void* w, int64_t x, int64_t y, int64_t wi, int64_t h) { (void)w;(void)x;(void)y;(void)wi;(void)h; return NULL; }
void* np_sci_hwnd(void* p) { (void)p; return NULL; }
int64_t np_sci_is_valid(void* p) { (void)p; return 0; }
int64_t np_sci_send(void* p, int64_t m, int64_t w, int64_t l) { (void)p;(void)m;(void)w;(void)l; return 0; }
void np_sci_set_text(void* p, const char* t) { (void)p;(void)t; }
char* np_sci_get_text(void* p) { (void)p; return sci_strdup_gc(""); }
int64_t np_sci_line_count(void* p) { (void)p; return 0; }
void np_sci_set_language(void* p, const char* l) { (void)p;(void)l; }
void np_sci_set_theme(void* p, const char* t) { (void)p;(void)t; }
void np_sci_set_font(void* p, const char* f, int64_t s) { (void)p;(void)f;(void)s; }
void np_sci_set_tab_size(void* p, int64_t n) { (void)p;(void)n; }
void np_sci_set_read_only(void* p, int64_t r) { (void)p;(void)r; }
void np_sci_goto_line(void* p, int64_t l) { (void)p;(void)l; }
int64_t np_sci_cursor_line(void* p) { (void)p; return 1; }
int64_t np_sci_cursor_col(void* p) { (void)p; return 1; }
void np_sci_undo(void* p) { (void)p; }
void np_sci_redo(void* p) { (void)p; }
void np_sci_copy(void* p) { (void)p; }
void np_sci_cut(void* p) { (void)p; }
void np_sci_paste(void* p) { (void)p; }
void np_sci_select_all(void* p) { (void)p; }
void np_sci_set_marker(void* p, int64_t l, int64_t k) { (void)p;(void)l;(void)k; }
void np_sci_clear_markers(void* p) { (void)p; }
void np_sci_add_diagnostic(void* p, int64_t l, int64_t a, int64_t b, int64_t s) { (void)p;(void)l;(void)a;(void)b;(void)s; }
void np_sci_clear_diagnostics(void* p) { (void)p; }
void np_sci_set_closure_dispatchers(void* a, void* b, void* c) { (void)a;(void)b;(void)c; }
void np_sci_on_change(void* p, void* c) { (void)p;(void)c; }
void np_sci_on_cursor(void* p, void* c) { (void)p;(void)c; }
void np_sci_on_gutter_click(void* p, void* c) { (void)p;(void)c; }
void np_sci_on_change_id(void* p, int64_t id) { (void)p;(void)id; }
void np_sci_on_cursor_id(void* p, int64_t id) { (void)p;(void)id; }
void np_sci_on_gutter_click_id(void* p, int64_t id) { (void)p;(void)id; }
#endif
