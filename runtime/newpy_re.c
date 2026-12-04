#include "newpy_rt_internal.h"

/* =========================================================================
 * Milestone 13: Zero-Dependency Bytecode Regular Expression Engine
 * ========================================================================= */

#define NP_RE_IGNORECASE 1
#define NP_RE_MULTILINE  2
#define NP_RE_DOTALL     4
#define NP_RE_MAX_GROUPS 32
#define NP_RE_MAX_SLOTS  (NP_RE_MAX_GROUPS * 2)
#define NP_RE_MAX_STEPS  2000000

enum {
    NP_RE_OP_LIT = 0,
    NP_RE_OP_ANY,
    NP_RE_OP_CLASS,
    NP_RE_OP_BOL,
    NP_RE_OP_EOL,
    NP_RE_OP_WBOUND,
    NP_RE_OP_NWBOUND,
    NP_RE_OP_SPLIT,
    NP_RE_OP_JMP,
    NP_RE_OP_SAVE,
    NP_RE_OP_MATCH
};

typedef struct NpReClass {
    uint8_t bits[32];
    uint8_t negated;
} NpReClass;

typedef struct NpReInst {
    uint8_t op;
    uint8_t ch;
    int32_t x;
    int32_t y;
} NpReInst;

typedef struct NpRegex {
    NpReInst* insts;
    int32_t inst_len;
    NpReClass* classes;
    int32_t class_len;
    int32_t num_groups;
    int64_t flags;
} NpRegex;

typedef struct NpReMatch {
    int32_t num_groups;
    int64_t starts[NP_RE_MAX_GROUPS];
    int64_t ends[NP_RE_MAX_GROUPS];
} NpReMatch;

typedef struct NpReCompiler {
    const char* pat;
    size_t len;
    size_t pos;
    int64_t flags;
    NpReInst* insts;
    int32_t inst_len;
    int32_t inst_cap;
    NpReClass* classes;
    int32_t class_len;
    int32_t class_cap;
    int32_t num_groups;
} NpReCompiler;

static bool np_re_is_word_byte(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

static bool np_re_is_space_byte(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

static void np_re_class_set(NpReClass* cls, unsigned char c) {
    cls->bits[c >> 3] |= (uint8_t)(1u << (c & 7u));
}

static bool np_re_class_test(const NpReClass* cls, unsigned char c, bool icase) {
    bool hit = (cls->bits[c >> 3] & (uint8_t)(1u << (c & 7u))) != 0;
    if (!hit && icase) {
        if (c >= 'a' && c <= 'z') {
            unsigned char u = (unsigned char)(c - 32);
            hit = (cls->bits[u >> 3] & (uint8_t)(1u << (u & 7u))) != 0;
        } else if (c >= 'A' && c <= 'Z') {
            unsigned char l = (unsigned char)(c + 32);
            hit = (cls->bits[l >> 3] & (uint8_t)(1u << (l & 7u))) != 0;
        }
    }
    return cls->negated ? !hit : hit;
}

static int32_t np_re_emit(NpReCompiler* c, uint8_t op, uint8_t ch, int32_t x, int32_t y) {
    if (c->inst_len >= c->inst_cap) {
        int32_t ncap = c->inst_cap == 0 ? 64 : c->inst_cap * 2;
        NpReInst* ni = (NpReInst*)np_alloc((int64_t)ncap * (int64_t)sizeof(NpReInst));
        if (c->inst_len > 0) memcpy(ni, c->insts, (size_t)c->inst_len * sizeof(NpReInst));
        c->insts = ni;
        c->inst_cap = ncap;
    }
    int32_t idx = c->inst_len++;
    c->insts[idx].op = op;
    c->insts[idx].ch = ch;
    c->insts[idx].x = x;
    c->insts[idx].y = y;
    return idx;
}

static int32_t np_re_add_class(NpReCompiler* c, const NpReClass* cls) {
    if (c->class_len >= c->class_cap) {
        int32_t ncap = c->class_cap == 0 ? 16 : c->class_cap * 2;
        NpReClass* nc = (NpReClass*)np_alloc((int64_t)ncap * (int64_t)sizeof(NpReClass));
        if (c->class_len > 0) memcpy(nc, c->classes, (size_t)c->class_len * sizeof(NpReClass));
        c->classes = nc;
        c->class_cap = ncap;
    }
    int32_t idx = c->class_len++;
    c->classes[idx] = *cls;
    return idx;
}

static void np_re_fill_shorthand(NpReClass* cls, char code) {
    for (int i = 0; i < 256; ++i) {
        unsigned char b = (unsigned char)i;
        bool m = false;
        if (code == 'd') m = (b >= '0' && b <= '9');
        else if (code == 'D') m = !(b >= '0' && b <= '9');
        else if (code == 'w') m = np_re_is_word_byte(b);
        else if (code == 'W') m = !np_re_is_word_byte(b);
        else if (code == 's') m = np_re_is_space_byte(b);
        else if (code == 'S') m = !np_re_is_space_byte(b);
        if (m) np_re_class_set(cls, b);
    }
}

static int np_re_parse_escape_byte(NpReCompiler* c) {
    if (c->pos >= c->len) {
        np_throw("RegexError: trailing backslash in pattern");
    }
    char ch = c->pat[c->pos++];
    if (ch == 'n') return '\n';
    if (ch == 'r') return '\r';
    if (ch == 't') return '\t';
    if (ch == 'f') return '\f';
    if (ch == 'v') return '\v';
    return (unsigned char)ch;
}

static void np_re_parse_class(NpReCompiler* c) {
    NpReClass cls;
    memset(&cls, 0, sizeof(cls));
    if (c->pos < c->len && c->pat[c->pos] == '^') {
        cls.negated = 1;
        c->pos++;
    }
    bool first = true;
    while (c->pos < c->len) {
        if (c->pat[c->pos] == ']' && !first) {
            c->pos++;
            int32_t cid = np_re_add_class(c, &cls);
            np_re_emit(c, NP_RE_OP_CLASS, 0, cid, 0);
            return;
        }
        first = false;
        int start_b = -1;
        if (c->pat[c->pos] == '\\') {
            c->pos++;
            if (c->pos >= c->len) np_throw("RegexError: unterminated character class");
            char esc = c->pat[c->pos];
            if (esc == 'd' || esc == 'D' || esc == 'w' || esc == 'W' || esc == 's' || esc == 'S') {
                c->pos++;
                np_re_fill_shorthand(&cls, esc);
                continue;
            }
            start_b = np_re_parse_escape_byte(c);
        } else {
            start_b = (unsigned char)c->pat[c->pos++];
        }

        if (c->pos + 1 < c->len && c->pat[c->pos] == '-' && c->pat[c->pos + 1] != ']') {
            c->pos++; /* skip '-' */
            int end_b = -1;
            if (c->pat[c->pos] == '\\') {
                c->pos++;
                end_b = np_re_parse_escape_byte(c);
            } else {
                end_b = (unsigned char)c->pat[c->pos++];
            }
            if (end_b < start_b) {
                np_throw("RegexError: invalid character range in [...]");
            }
            for (int b = start_b; b <= end_b; ++b) {
                np_re_class_set(&cls, (unsigned char)b);
            }
        } else {
            np_re_class_set(&cls, (unsigned char)start_b);
        }
    }
    np_throw("RegexError: unterminated '[' character class");
}

static void np_re_parse_alt(NpReCompiler* c);

static void np_re_clone_range(NpReCompiler* c, int32_t start, int32_t end) {
    int32_t base = c->inst_len;
    int32_t delta = base - start;
    for (int32_t i = start; i < end; ++i) {
        NpReInst ins = c->insts[i];
        if (ins.op == NP_RE_OP_JMP) {
            ins.x += delta;
        } else if (ins.op == NP_RE_OP_SPLIT) {
            ins.x += delta;
            ins.y += delta;
        }
        np_re_emit(c, ins.op, ins.ch, ins.x, ins.y);
    }
}

static void np_re_parse_atom(NpReCompiler* c) {
    if (c->pos >= c->len) return;
    char ch = c->pat[c->pos];
    if (ch == '(') {
        c->pos++;
        bool non_cap = false;
        if (c->pos + 1 < c->len && c->pat[c->pos] == '?' && c->pat[c->pos + 1] == ':') {
            non_cap = true;
            c->pos += 2;
        }
        int32_t gid = -1;
        if (!non_cap) {
            gid = c->num_groups++;
            if (gid >= NP_RE_MAX_GROUPS) {
                np_throw("RegexError: too many capture groups (max 31)");
            }
            np_re_emit(c, NP_RE_OP_SAVE, 0, gid * 2, 0);
        }
        np_re_parse_alt(c);
        if (c->pos >= c->len || c->pat[c->pos] != ')') {
            np_throw("RegexError: unmatched '(' in pattern");
        }
        c->pos++;
        if (!non_cap) {
            np_re_emit(c, NP_RE_OP_SAVE, 0, gid * 2 + 1, 0);
        }
    } else if (ch == '[') {
        c->pos++;
        np_re_parse_class(c);
    } else if (ch == '.') {
        c->pos++;
        np_re_emit(c, NP_RE_OP_ANY, 0, 0, 0);
    } else if (ch == '^') {
        c->pos++;
        np_re_emit(c, NP_RE_OP_BOL, 0, 0, 0);
    } else if (ch == '$') {
        c->pos++;
        np_re_emit(c, NP_RE_OP_EOL, 0, 0, 0);
    } else if (ch == '\\') {
        c->pos++;
        if (c->pos >= c->len) np_throw("RegexError: trailing backslash in pattern");
        char esc = c->pat[c->pos];
        if (esc == 'b') {
            c->pos++;
            np_re_emit(c, NP_RE_OP_WBOUND, 0, 0, 0);
        } else if (esc == 'B') {
            c->pos++;
            np_re_emit(c, NP_RE_OP_NWBOUND, 0, 0, 0);
        } else if (esc == 'd' || esc == 'D' || esc == 'w' || esc == 'W' || esc == 's' || esc == 'S') {
            c->pos++;
            NpReClass cls;
            memset(&cls, 0, sizeof(cls));
            np_re_fill_shorthand(&cls, esc);
            int32_t cid = np_re_add_class(c, &cls);
            np_re_emit(c, NP_RE_OP_CLASS, 0, cid, 0);
        } else {
            int b = np_re_parse_escape_byte(c);
            np_re_emit(c, NP_RE_OP_LIT, (uint8_t)b, 0, 0);
        }
    } else if (ch == '*' || ch == '+' || ch == '?') {
        np_throwf("RegexError: nothing to repeat before '%c'", ch);
    } else {
        c->pos++;
        np_re_emit(c, NP_RE_OP_LIT, (uint8_t)ch, 0, 0);
    }
}

static bool np_re_parse_braced_quant(NpReCompiler* c, int32_t* out_min, int32_t* out_max) {
    size_t save = c->pos;
    if (c->pos >= c->len || c->pat[c->pos] != '{') return false;
    c->pos++;
    if (c->pos >= c->len || !isdigit((unsigned char)c->pat[c->pos])) {
        c->pos = save;
        return false;
    }
    int32_t min_v = 0;
    while (c->pos < c->len && isdigit((unsigned char)c->pat[c->pos])) {
        min_v = min_v * 10 + (c->pat[c->pos++] - '0');
        if (min_v > 1000) np_throw("RegexError: quantifier repetition count too large");
    }
    int32_t max_v = min_v;
    if (c->pos < c->len && c->pat[c->pos] == ',') {
        c->pos++;
        if (c->pos < c->len && c->pat[c->pos] == '}') {
            max_v = -1; /* unbounded */
        } else if (c->pos < c->len && isdigit((unsigned char)c->pat[c->pos])) {
            max_v = 0;
            while (c->pos < c->len && isdigit((unsigned char)c->pat[c->pos])) {
                max_v = max_v * 10 + (c->pat[c->pos++] - '0');
                if (max_v > 1000) np_throw("RegexError: quantifier repetition count too large");
            }
            if (max_v < min_v) np_throw("RegexError: invalid quantifier range {m,n} with n < m");
        } else {
            np_throw("RegexError: invalid '{...}' quantifier");
        }
    }
    if (c->pos >= c->len || c->pat[c->pos] != '}') {
        np_throw("RegexError: unterminated '{...}' quantifier");
    }
    c->pos++;
    *out_min = min_v;
    *out_max = max_v;
    return true;
}

static void np_re_parse_quant(NpReCompiler* c) {
    int32_t atom_start = c->inst_len;
    np_re_parse_atom(c);
    int32_t atom_end = c->inst_len;
    if (atom_end == atom_start) return;

    while (c->pos < c->len) {
        char q = c->pat[c->pos];
        if (q == '*' || q == '+' || q == '?') {
            c->pos++;
            bool lazy = false;
            if (c->pos < c->len && c->pat[c->pos] == '?') {
                lazy = true;
                c->pos++;
            }
            int32_t len = atom_end - atom_start;
            if (q == '*') {
                /* Shift atom right by 1 to insert SPLIT at atom_start */
                np_re_emit(c, NP_RE_OP_JMP, 0, 0, 0);
                for (int32_t i = atom_end - 1; i >= atom_start; --i) {
                    NpReInst ins = c->insts[i];
                    if (ins.op == NP_RE_OP_JMP) ins.x += 1;
                    else if (ins.op == NP_RE_OP_SPLIT) { ins.x += 1; ins.y += 1; }
                    c->insts[i + 1] = ins;
                }
                int32_t jmp_idx = np_re_emit(c, NP_RE_OP_JMP, 0, atom_start, 0);
                int32_t after = jmp_idx + 1;
                c->insts[atom_start].op = NP_RE_OP_SPLIT;
                c->insts[atom_start].x = lazy ? after : (atom_start + 1);
                c->insts[atom_start].y = lazy ? (atom_start + 1) : after;
                atom_end = after;
            } else if (q == '+') {
                int32_t sp = np_re_emit(c, NP_RE_OP_SPLIT, 0, 0, 0);
                int32_t after = sp + 1;
                c->insts[sp].x = lazy ? after : atom_start;
                c->insts[sp].y = lazy ? atom_start : after;
                atom_end = after;
            } else { /* '?' */
                np_re_emit(c, NP_RE_OP_JMP, 0, 0, 0);
                for (int32_t i = atom_end - 1; i >= atom_start; --i) {
                    NpReInst ins = c->insts[i];
                    if (ins.op == NP_RE_OP_JMP) ins.x += 1;
                    else if (ins.op == NP_RE_OP_SPLIT) { ins.x += 1; ins.y += 1; }
                    c->insts[i + 1] = ins;
                }
                int32_t after = atom_start + 1 + len;
                c->insts[atom_start].op = NP_RE_OP_SPLIT;
                c->insts[atom_start].x = lazy ? after : (atom_start + 1);
                c->insts[atom_start].y = lazy ? (atom_start + 1) : after;
                atom_end = after;
            }
        } else if (q == '{') {
            int32_t min_v = 0, max_v = 0;
            if (!np_re_parse_braced_quant(c, &min_v, &max_v)) break;
            bool lazy = false;
            if (c->pos < c->len && c->pat[c->pos] == '?') {
                lazy = true;
                c->pos++;
            }
            /* Save a snapshot of the atom instructions */
            int32_t alen = atom_end - atom_start;
            NpReInst* saved = (NpReInst*)malloc((size_t)alen * sizeof(NpReInst));
            memcpy(saved, c->insts + atom_start, (size_t)alen * sizeof(NpReInst));
            c->inst_len = atom_start;

            /* Emit min_v mandatory copies */
            for (int32_t k = 0; k < min_v; ++k) {
                int32_t base = c->inst_len;
                int32_t delta = base - atom_start;
                for (int32_t i = 0; i < alen; ++i) {
                    NpReInst ins = saved[i];
                    if (ins.op == NP_RE_OP_JMP) ins.x += delta;
                    else if (ins.op == NP_RE_OP_SPLIT) { ins.x += delta; ins.y += delta; }
                    np_re_emit(c, ins.op, ins.ch, ins.x, ins.y);
                }
            }
            if (max_v < 0) {
                /* Unbounded tail: atom* */
                int32_t sp = np_re_emit(c, NP_RE_OP_SPLIT, 0, 0, 0);
                int32_t body_start = c->inst_len;
                int32_t delta = body_start - atom_start;
                for (int32_t i = 0; i < alen; ++i) {
                    NpReInst ins = saved[i];
                    if (ins.op == NP_RE_OP_JMP) ins.x += delta;
                    else if (ins.op == NP_RE_OP_SPLIT) { ins.x += delta; ins.y += delta; }
                    np_re_emit(c, ins.op, ins.ch, ins.x, ins.y);
                }
                int32_t jmp = np_re_emit(c, NP_RE_OP_JMP, 0, sp, 0);
                int32_t after = jmp + 1;
                c->insts[sp].x = lazy ? after : body_start;
                c->insts[sp].y = lazy ? body_start : after;
            } else {
                /* Emit (max_v - min_v) optional copies */
                for (int32_t k = min_v; k < max_v; ++k) {
                    int32_t sp = np_re_emit(c, NP_RE_OP_SPLIT, 0, 0, 0);
                    int32_t body_start = c->inst_len;
                    int32_t delta = body_start - atom_start;
                    for (int32_t i = 0; i < alen; ++i) {
                        NpReInst ins = saved[i];
                        if (ins.op == NP_RE_OP_JMP) ins.x += delta;
                        else if (ins.op == NP_RE_OP_SPLIT) { ins.x += delta; ins.y += delta; }
                        np_re_emit(c, ins.op, ins.ch, ins.x, ins.y);
                    }
                    int32_t after = c->inst_len;
                    c->insts[sp].x = lazy ? after : body_start;
                    c->insts[sp].y = lazy ? body_start : after;
                }
            }
            free(saved);
            atom_end = c->inst_len;
        } else {
            break;
        }
    }
    (void)np_re_clone_range;
}

static void np_re_parse_concat(NpReCompiler* c) {
    while (c->pos < c->len && c->pat[c->pos] != '|' && c->pat[c->pos] != ')') {
        np_re_parse_quant(c);
    }
}

static void np_re_parse_alt(NpReCompiler* c) {
    int32_t left_start = c->inst_len;
    np_re_parse_concat(c);
    if (c->pos >= c->len || c->pat[c->pos] != '|') return;

    int32_t left_end = c->inst_len;
    /* Shift left branch right by 1 for SPLIT */
    np_re_emit(c, NP_RE_OP_JMP, 0, 0, 0);
    for (int32_t i = left_end - 1; i >= left_start; --i) {
        NpReInst ins = c->insts[i];
        if (ins.op == NP_RE_OP_JMP) ins.x += 1;
        else if (ins.op == NP_RE_OP_SPLIT) { ins.x += 1; ins.y += 1; }
        c->insts[i + 1] = ins;
    }
    int32_t jmp_idx = np_re_emit(c, NP_RE_OP_JMP, 0, 0, 0);
    c->pos++; /* skip '|' */
    int32_t right_start = c->inst_len;
    np_re_parse_alt(c);
    int32_t after = c->inst_len;

    c->insts[left_start].op = NP_RE_OP_SPLIT;
    c->insts[left_start].x = left_start + 1;
    c->insts[left_start].y = right_start;
    c->insts[jmp_idx].x = after;
}

void* np_re_compile(const char* pattern, int64_t flags) {
    if (!pattern) pattern = "";
    NpReCompiler c;
    memset(&c, 0, sizeof(c));
    c.pat = pattern;
    c.len = strlen(pattern);
    c.flags = flags;
    c.num_groups = 1; /* group 0 = full match */

    np_re_emit(&c, NP_RE_OP_SAVE, 0, 0, 0);
    np_re_parse_alt(&c);
    if (c.pos < c.len) {
        np_throwf("RegexError: unexpected '%c' in pattern", c.pat[c.pos]);
    }
    np_re_emit(&c, NP_RE_OP_SAVE, 0, 1, 0);
    np_re_emit(&c, NP_RE_OP_MATCH, 0, 0, 0);

    NpRegex* re = (NpRegex*)np_alloc((int64_t)sizeof(NpRegex));
    re->insts = c.insts;
    re->inst_len = c.inst_len;
    re->classes = c.classes;
    re->class_len = c.class_len;
    re->num_groups = c.num_groups;
    re->flags = flags;
    return re;
}

typedef struct NpReState {
    int32_t pc;
    int64_t sp;
    int64_t saved[NP_RE_MAX_SLOTS];
} NpReState;

static bool np_re_vm_run(
    const NpRegex* re,
    const char* text,
    int64_t tlen,
    int64_t start_pos,
    int64_t out_saved[NP_RE_MAX_SLOTS]
) {
    bool icase = (re->flags & NP_RE_IGNORECASE) != 0;
    bool mline = (re->flags & NP_RE_MULTILINE) != 0;
    bool dotall = (re->flags & NP_RE_DOTALL) != 0;

    int32_t cap = 64;
    int32_t top = 0;
    NpReState* stack = (NpReState*)malloc((size_t)cap * sizeof(NpReState));
    if (!stack) return false;

    stack[0].pc = 0;
    stack[0].sp = start_pos;
    for (int i = 0; i < NP_RE_MAX_SLOTS; ++i) stack[0].saved[i] = -1;
    top = 1;

    int steps = 0;
    bool matched = false;
    while (top > 0) {
        if (++steps > NP_RE_MAX_STEPS) {
            free(stack);
            np_throw("RegexError: regex execution step limit exceeded");
        }
        NpReState st = stack[--top];
        while (st.pc >= 0 && st.pc < re->inst_len) {
            const NpReInst* ins = &re->insts[st.pc];
            switch (ins->op) {
                case NP_RE_OP_LIT: {
                    if (st.sp >= tlen) goto fail_state;
                    unsigned char tc = (unsigned char)text[st.sp];
                    unsigned char pc_ch = ins->ch;
                    if (icase) {
                        if (tc >= 'A' && tc <= 'Z') tc = (unsigned char)(tc + 32);
                        if (pc_ch >= 'A' && pc_ch <= 'Z') pc_ch = (unsigned char)(pc_ch + 32);
                    }
                    if (tc != pc_ch) goto fail_state;
                    st.sp++;
                    st.pc++;
                    break;
                }
                case NP_RE_OP_ANY: {
                    if (st.sp >= tlen) goto fail_state;
                    if (!dotall && text[st.sp] == '\n') goto fail_state;
                    st.sp++;
                    st.pc++;
                    break;
                }
                case NP_RE_OP_CLASS: {
                    if (st.sp >= tlen) goto fail_state;
                    if (!np_re_class_test(&re->classes[ins->x], (unsigned char)text[st.sp], icase)) {
                        goto fail_state;
                    }
                    st.sp++;
                    st.pc++;
                    break;
                }
                case NP_RE_OP_BOL: {
                    bool ok = (st.sp == 0) || (mline && st.sp > 0 && text[st.sp - 1] == '\n');
                    if (!ok) goto fail_state;
                    st.pc++;
                    break;
                }
                case NP_RE_OP_EOL: {
                    bool ok = (st.sp == tlen) || (mline && st.sp < tlen && text[st.sp] == '\n');
                    if (!ok) goto fail_state;
                    st.pc++;
                    break;
                }
                case NP_RE_OP_WBOUND:
                case NP_RE_OP_NWBOUND: {
                    bool left_w = (st.sp > 0) && np_re_is_word_byte((unsigned char)text[st.sp - 1]);
                    bool right_w = (st.sp < tlen) && np_re_is_word_byte((unsigned char)text[st.sp]);
                    bool is_b = (left_w != right_w);
                    if (ins->op == NP_RE_OP_WBOUND ? !is_b : is_b) goto fail_state;
                    st.pc++;
                    break;
                }
                case NP_RE_OP_JMP:
                    st.pc = ins->x;
                    break;
                case NP_RE_OP_SPLIT: {
                    if (top >= cap) {
                        cap *= 2;
                        NpReState* ns = (NpReState*)realloc(stack, (size_t)cap * sizeof(NpReState));
                        if (!ns) {
                            free(stack);
                            np_throw("RegexError: out of memory in regex VM");
                        }
                        stack = ns;
                    }
                    stack[top] = st;
                    stack[top].pc = ins->y;
                    top++;
                    st.pc = ins->x;
                    break;
                }
                case NP_RE_OP_SAVE:
                    if (ins->x >= 0 && ins->x < NP_RE_MAX_SLOTS) {
                        st.saved[ins->x] = st.sp;
                    }
                    st.pc++;
                    break;
                case NP_RE_OP_MATCH:
                    memcpy(out_saved, st.saved, sizeof(st.saved));
                    matched = true;
                    goto done_vm;
                default:
                    goto fail_state;
            }
        }
    fail_state:
        continue;
    }

done_vm:
    free(stack);
    return matched;
}

void* np_re_exec(void* re_h, const char* text, int64_t start_pos, int64_t anchored) {
    NpRegex* re = (NpRegex*)re_h;
    if (!re) np_throw("RegexError: null regex handle");
    if (!text) text = "";
    int64_t tlen = (int64_t)strlen(text);
    if (start_pos < 0) start_pos = 0;
    if (start_pos > tlen) return NULL;

    int64_t saved[NP_RE_MAX_SLOTS];
    if (anchored) {
        if (!np_re_vm_run(re, text, tlen, start_pos, saved)) return NULL;
    } else {
        bool ok = false;
        for (int64_t p = start_pos; p <= tlen; ++p) {
            if (np_re_vm_run(re, text, tlen, p, saved)) {
                ok = true;
                break;
            }
        }
        if (!ok) return NULL;
    }

    NpReMatch* m = (NpReMatch*)np_alloc((int64_t)sizeof(NpReMatch));
    m->num_groups = re->num_groups;
    for (int i = 0; i < re->num_groups && i < NP_RE_MAX_GROUPS; ++i) {
        m->starts[i] = saved[i * 2];
        m->ends[i] = saved[i * 2 + 1];
    }
    return m;
}

int64_t np_re_group_count(void* m_h) {
    NpReMatch* m = (NpReMatch*)m_h;
    return m ? (int64_t)m->num_groups : 0;
}

int64_t np_re_group_start(void* m_h, int64_t idx) {
    NpReMatch* m = (NpReMatch*)m_h;
    if (!m || idx < 0 || idx >= m->num_groups) return -1;
    return m->starts[idx];
}

int64_t np_re_group_end(void* m_h, int64_t idx) {
    NpReMatch* m = (NpReMatch*)m_h;
    if (!m || idx < 0 || idx >= m->num_groups) return -1;
    return m->ends[idx];
}

char* np_re_escape(const char* s) {
    if (!s) return np_strdup_gc("");
    size_t len = strlen(s);
    char* out = (char*)np_alloc((int64_t)(len * 2 + 1));
    size_t j = 0;
    for (size_t i = 0; i < len; ++i) {
        char c = s[i];
        if (strchr("\\.^$*+?()[]{}|", c) != NULL) {
            out[j++] = '\\';
        }
        out[j++] = c;
    }
    out[j] = '\0';
    return out;
}


