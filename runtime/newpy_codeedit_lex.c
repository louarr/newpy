/* =========================================================================
 * NewPy Runtime: Portable Incremental Multi-Language Syntax Lexer
 * Split from runtime/newpy_codeedit.c (shared with runtime/newpy_scintilla.c).
 * ========================================================================= */

#define _CRT_SECURE_NO_WARNINGS
#include "newpy_codeedit_lex.h"
#include <ctype.h>
#include <string.h>

static int ce_strieq(const char* a, const char* b) {
    if (!a || !b) return -1;
    while (*a && *b) {
        int d = tolower((unsigned char)*a) - tolower((unsigned char)*b);
        if (d != 0) return d;
        a++; b++;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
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
    "def","end","class","struct","enum","trait","impl","type","match","case","extern","export","from","import",
    "as","if","elif","else","for","in","while","let","const","break","continue","return","yield",
    "pass","try","catch","except","finally","raise","with","defer","fn","lambda","and","or","not","is",
    "True","False","None","self","async","await","global","nonlocal","del","assert", NULL
};
static const char* const TY_NEWPY[] = {
    "int","float","str","bool","bytes","ptr","void","list","dict","tuple","set","any","Self",
    "i8","u8","i16","u16","i32","u32","i64","u64","f32","f64", NULL
};
static const char* const BI_NEWPY[] = {
    "print","len","range","fn_ptr","str","int","float","bool","abs","min","max","sqrt",
    "sum","any","all","enumerate","zip","reversed","sort","map","filter","input",
    "isinstance","typeof","chr","ord","hex","bin","round","pow","divmod","open",
    "sizeof","addr_of","null_ptr","bytes_from_hex","gc_collect","gc_stats", NULL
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
            if (c == '0' && i < len && (line[i] == 'x' || line[i] == 'X' || line[i] == 'b' || line[i] == 'B' || line[i] == 'o' || line[i] == 'O')) {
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
    if (ce_strieq(lang, "newpy") == 0 || ce_strieq(lang, "np") == 0) return LANG_NEWPY;
    if (ce_strieq(lang, "python") == 0 || ce_strieq(lang, "py") == 0) return LANG_PYTHON;
    if (ce_strieq(lang, "c") == 0 || ce_strieq(lang, "cpp") == 0 || ce_strieq(lang, "c++") == 0 || ce_strieq(lang, "h") == 0) return LANG_C;
    if (ce_strieq(lang, "js") == 0 || ce_strieq(lang, "javascript") == 0 || ce_strieq(lang, "ts") == 0 || ce_strieq(lang, "typescript") == 0) return LANG_JS;
    if (ce_strieq(lang, "json") == 0) return LANG_JSON;
    if (ce_strieq(lang, "sql") == 0) return LANG_SQL;
    if (ce_strieq(lang, "html") == 0 || ce_strieq(lang, "xml") == 0 || ce_strieq(lang, "htm") == 0 || ce_strieq(lang, "manifest") == 0) return LANG_HTML;
    if (ce_strieq(lang, "custom") == 0) return LANG_CUSTOM;
    return LANG_PLAIN;
}

