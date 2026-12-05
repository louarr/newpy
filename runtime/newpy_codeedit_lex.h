/* =========================================================================
 * NewPy Runtime: Incremental Multi-Language Syntax Lexer Header
 * Shared by runtime/newpy_codeedit.c and runtime/newpy_scintilla.c.
 * ========================================================================= */
#ifndef NEWPY_CODEEDIT_LEX_H
#define NEWPY_CODEEDIT_LEX_H

#include <stdint.h>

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


int np_codeedit_lex_line(
    int lang,
    const char* line,
    int len,
    int start_state,
    uint8_t* out_toks,
    const char* custom_kw,
    const char* custom_types,
    const char* custom_comment
);

int np_codeedit_parse_lang(const char* lang);

#endif /* NEWPY_CODEEDIT_LEX_H */
