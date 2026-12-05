#include "lexer.hpp"
#include <cctype>
#include <cstdlib>
#include <unordered_map>

namespace newpy {

Lexer::Lexer(std::string source, std::string filename, int start_line, int start_col)
    : src_(std::move(source)),
      filename_(std::move(filename)),
      line_(start_line),
      col_(start_col) {}

bool Lexer::at_end() const {
    return pos_ >= src_.size();
}

char Lexer::peek(size_t offset) const {
    if (pos_ + offset >= src_.size()) return '\0';
    return src_[pos_ + offset];
}

char Lexer::advance() {
    char c = src_[pos_++];
    if (c == '\n') {
        line_++;
        col_ = 1;
    } else {
        col_++;
    }
    return c;
}

SourceLoc Lexer::current_loc() const {
    return SourceLoc{filename_, line_, col_};
}

Token Lexer::lex_number() {
    SourceLoc loc = current_loc();
    std::string text;
    bool is_float = false;

    if (peek() == '0' && (peek(1) == 'x' || peek(1) == 'X')) {
        advance(); advance();
        while (!at_end() && (std::isxdigit(static_cast<unsigned char>(peek())) || peek() == '_')) {
            char c = advance();
            if (c != '_') text.push_back(c);
        }
        if (text.empty()) {
            throw CompileError(loc, "invalid hexadecimal literal");
        }
        Token tok;
        tok.loc = loc;
        tok.text = "0x" + text;
        tok.kind = TokenKind::IntLit;
        tok.int_val = static_cast<int64_t>(std::strtoull(text.c_str(), nullptr, 16));
        return tok;
    }

    if (peek() == '0' && (peek(1) == 'b' || peek(1) == 'B')) {
        advance(); advance();
        while (!at_end() && (peek() == '0' || peek() == '1' || peek() == '_')) {
            char c = advance();
            if (c != '_') text.push_back(c);
        }
        if (text.empty()) {
            throw CompileError(loc, "invalid binary literal");
        }
        Token tok;
        tok.loc = loc;
        tok.text = "0b" + text;
        tok.kind = TokenKind::IntLit;
        tok.int_val = static_cast<int64_t>(std::strtoull(text.c_str(), nullptr, 2));
        return tok;
    }

    if (peek() == '0' && (peek(1) == 'o' || peek(1) == 'O')) {
        advance(); advance();
        while (!at_end() && ((peek() >= '0' && peek() <= '7') || peek() == '_')) {
            char c = advance();
            if (c != '_') text.push_back(c);
        }
        if (text.empty()) {
            throw CompileError(loc, "invalid octal literal");
        }
        Token tok;
        tok.loc = loc;
        tok.text = "0o" + text;
        tok.kind = TokenKind::IntLit;
        tok.int_val = static_cast<int64_t>(std::strtoull(text.c_str(), nullptr, 8));
        return tok;
    }

    while (!at_end() && (std::isdigit(static_cast<unsigned char>(peek())) || peek() == '_')) {
        char c = advance();
        if (c != '_') text.push_back(c);
    }

    if (!at_end() && peek() == '.' && std::isdigit(static_cast<unsigned char>(peek(1)))) {
        is_float = true;
        text.push_back(advance()); // '.'
        while (!at_end() && (std::isdigit(static_cast<unsigned char>(peek())) || peek() == '_')) {
            char c = advance();
            if (c != '_') text.push_back(c);
        }
    }

    if (!at_end() && (peek() == 'e' || peek() == 'E')) {
        is_float = true;
        text.push_back(advance());
        if (!at_end() && (peek() == '+' || peek() == '-')) {
            text.push_back(advance());
        }
        if (at_end() || !std::isdigit(static_cast<unsigned char>(peek()))) {
            throw CompileError(current_loc(), "invalid exponent in floating-point literal");
        }
        while (!at_end() && std::isdigit(static_cast<unsigned char>(peek()))) {
            text.push_back(advance());
        }
    }

    Token tok;
    tok.loc = loc;
    tok.text = text;
    if (is_float) {
        tok.kind = TokenKind::FloatLit;
        tok.float_val = std::strtod(text.c_str(), nullptr);
    } else {
        tok.kind = TokenKind::IntLit;
        tok.int_val = std::strtoll(text.c_str(), nullptr, 10);
    }
    return tok;
}

Token Lexer::lex_raw_string(char quote) {
    SourceLoc loc = current_loc();
    advance(); // consume 'r' / 'R'
    advance(); // consume opening quote
    bool triple = (peek() == quote && peek(1) == quote);
    if (triple) { advance(); advance(); }
    std::string out;
    while (!at_end()) {
        if (triple) {
            if (peek() == quote && peek(1) == quote && peek(2) == quote) {
                advance(); advance(); advance();
                return Token{TokenKind::StringLit, std::move(out), 0, 0.0, loc};
            }
            char c = advance();
            if (c == '\r' && peek() == '\n') continue;
            if (c == '\\' && !at_end() && peek() == quote) {
                out.push_back(c);
                out.push_back(advance());
                continue;
            }
            out.push_back(c);
        } else {
            if (peek() == quote) {
                advance();
                return Token{TokenKind::StringLit, std::move(out), 0, 0.0, loc};
            }
            char c = advance();
            if (c == '\n') {
                throw CompileError(loc, "unterminated raw string literal");
            }
            if (c == '\\' && !at_end() && peek() == quote) {
                out.push_back(c);
                out.push_back(advance());
                continue;
            }
            out.push_back(c);
        }
    }
    throw CompileError(loc, "unterminated raw string literal");
}

Token Lexer::lex_string(char quote) {
    SourceLoc loc = current_loc();
    advance(); // consume opening quote
    bool triple = (peek() == quote && peek(1) == quote);
    if (triple) { advance(); advance(); }
    std::string out;

    while (!at_end()) {
        if (triple) {
            if (peek() == quote && peek(1) == quote && peek(2) == quote) {
                advance(); advance(); advance();
                return Token{TokenKind::StringLit, std::move(out), 0, 0.0, loc};
            }
        } else {
            if (peek() == quote) {
                advance();
                return Token{TokenKind::StringLit, std::move(out), 0, 0.0, loc};
            }
        }
        char c = advance();
        if (c == '\r' && triple && peek() == '\n') continue;
        if (c == '\n' && !triple) {
            throw CompileError(loc, "unterminated string literal");
        }
        if (c == '\\') {
            if (at_end()) {
                throw CompileError(loc, "unterminated escape sequence in string literal");
            }
            char esc = advance();
            switch (esc) {
                case 'n': out.push_back('\n'); break;
                case 't': out.push_back('\t'); break;
                case 'r': out.push_back('\r'); break;
                case '\\': out.push_back('\\'); break;
                case '"': out.push_back('"'); break;
                case '\'': out.push_back('\''); break;
                case '0': out.push_back('\0'); break;
                default:
                    throw CompileError(current_loc(), std::string("unknown escape sequence '\\") + esc + "'");
            }
        } else {
            out.push_back(c);
        }
    }

    throw CompileError(loc, "unterminated string literal");
}

Token Lexer::lex_bytes(char quote) {
    SourceLoc loc = current_loc();
    advance(); // consume 'b' or 'B'
    advance(); // consume opening quote
    std::string out;

    auto hex_val = [](char ch) -> int {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return 10 + (ch - 'a');
        if (ch >= 'A' && ch <= 'F') return 10 + (ch - 'A');
        return -1;
    };

    while (!at_end() && peek() != quote) {
        char c = advance();
        if (c == '\n') {
            throw CompileError(loc, "unterminated bytes literal");
        }
        if (c == '\\') {
            if (at_end()) {
                throw CompileError(loc, "unterminated escape sequence in bytes literal");
            }
            char esc = advance();
            switch (esc) {
                case 'n': out.push_back('\n'); break;
                case 't': out.push_back('\t'); break;
                case 'r': out.push_back('\r'); break;
                case '\\': out.push_back('\\'); break;
                case '"': out.push_back('"'); break;
                case '\'': out.push_back('\''); break;
                case '0': out.push_back('\0'); break;
                case 'x': {
                    if (at_end()) {
                        throw CompileError(current_loc(), "incomplete '\\x' escape in bytes literal");
                    }
                    char h1 = advance();
                    if (at_end()) {
                        throw CompileError(current_loc(), "incomplete '\\x' escape in bytes literal");
                    }
                    char h2 = advance();
                    int v1 = hex_val(h1);
                    int v2 = hex_val(h2);
                    if (v1 < 0 || v2 < 0) {
                        throw CompileError(current_loc(), "invalid hex digit in '\\x' escape in bytes literal");
                    }
                    out.push_back(static_cast<char>((v1 << 4) | v2));
                    break;
                }
                default:
                    throw CompileError(current_loc(), std::string("unknown escape sequence '\\") + esc + "'");
            }
        } else {
            if (static_cast<unsigned char>(c) > 0x7F) {
                throw CompileError(current_loc(), "bytes literal may only contain ASCII characters (use '\\xHH' for non-ASCII bytes)");
            }
            out.push_back(c);
        }
    }

    if (at_end()) {
        throw CompileError(loc, "unterminated bytes literal");
    }
    advance(); // consume closing quote

    Token tok;
    tok.kind = TokenKind::BytesLit;
    tok.text = std::move(out);
    tok.loc = loc;
    return tok;
}

Token Lexer::lex_fstring(char quote) {
    SourceLoc loc = current_loc();
    advance(); // consume 'f' or 'F'
    advance(); // consume opening quote
    bool triple = (peek() == quote && peek(1) == quote);
    if (triple) { advance(); advance(); }

    std::string raw;
    int brace_depth = 0;
    char inner_quote = '\0';

    while (!at_end()) {
        char c = peek();

        if (brace_depth == 0) {
            if (triple) {
                if (c == quote && peek(1) == quote && peek(2) == quote) {
                    advance(); advance(); advance();
                    return Token{TokenKind::FStringLit, std::move(raw), 0, 0.0, loc};
                }
                if (c == '\r' && peek(1) == '\n') {
                    advance();
                    continue;
                }
            } else {
                if (c == quote) {
                    advance(); // consume closing quote
                    return Token{TokenKind::FStringLit, std::move(raw), 0, 0.0, loc};
                }
                if (c == '\n') {
                    throw CompileError(loc, "unterminated f-string literal");
                }
            }
            if (c == '\\') {
                raw.push_back(advance());
                if (at_end() || peek() == '\n') {
                    throw CompileError(loc, "unterminated escape sequence in f-string literal");
                }
                raw.push_back(advance());
                continue;
            }
            if (c == '{') {
                raw.push_back(advance());
                if (peek() == '{') {
                    raw.push_back(advance()); // escaped '{{'
                } else {
                    brace_depth = 1;
                }
                continue;
            }
            if (c == '}') {
                raw.push_back(advance());
                if (peek() == '}') {
                    raw.push_back(advance()); // escaped '}}'
                }
                continue;
            }
            raw.push_back(advance());
        } else {
            if (inner_quote != '\0') {
                if (c == '\\') {
                    raw.push_back(advance());
                    if (!at_end()) raw.push_back(advance());
                    continue;
                }
                if (c == inner_quote) {
                    inner_quote = '\0';
                }
                raw.push_back(advance());
            } else {
                if (c == '\'' || c == '"') {
                    inner_quote = c;
                    raw.push_back(advance());
                } else if (c == '{') {
                    brace_depth++;
                    raw.push_back(advance());
                } else if (c == '}') {
                    brace_depth--;
                    raw.push_back(advance());
                } else {
                    raw.push_back(advance());
                }
            }
        }
    }

    throw CompileError(loc, "unterminated f-string literal");
}

Token Lexer::lex_ident_or_keyword() {
    static const std::unordered_map<std::string, TokenKind> keywords = {
        {"def", TokenKind::KwDef},
        {"end", TokenKind::KwEnd},
        {"if", TokenKind::KwIf},
        {"elif", TokenKind::KwElif},
        {"else", TokenKind::KwElse},
        {"while", TokenKind::KwWhile},
        {"for", TokenKind::KwFor},
        {"in", TokenKind::KwIn},
        {"return", TokenKind::KwReturn},
        {"break", TokenKind::KwBreak},
        {"continue", TokenKind::KwContinue},
        {"class", TokenKind::KwClass},
        {"pass", TokenKind::KwPass},
        {"and", TokenKind::KwAnd},
        {"or", TokenKind::KwOr},
        {"not", TokenKind::KwNot},
        {"True", TokenKind::KwTrue},
        {"False", TokenKind::KwFalse},
        {"None", TokenKind::KwNone},
        {"extern", TokenKind::KwExtern},
        {"import", TokenKind::KwImport},
        {"from", TokenKind::KwFrom},
        {"as", TokenKind::KwAs},
        {"enum", TokenKind::KwEnum},
        {"match", TokenKind::KwMatch},
        {"case", TokenKind::KwCase},
        {"is", TokenKind::KwIs},
        {"fn", TokenKind::KwFn},
        {"lambda", TokenKind::KwLambda},
        {"export", TokenKind::KwExport},
        {"try", TokenKind::KwTry},
        {"catch", TokenKind::KwCatch},
        {"raise", TokenKind::KwRaise},
        {"struct", TokenKind::KwStruct},
        {"global", TokenKind::KwGlobal},
        {"defer", TokenKind::KwDefer},
        {"with", TokenKind::KwWith},
        {"trait", TokenKind::KwTrait},
        {"const", TokenKind::KwConst},
    };

    SourceLoc loc = current_loc();
    std::string text;
    while (!at_end() && (std::isalnum(static_cast<unsigned char>(peek())) || peek() == '_')) {
        text.push_back(advance());
    }

    Token tok;
    tok.loc = loc;
    tok.text = text;
    auto it = keywords.find(text);
    if (it != keywords.end()) {
        tok.kind = it->second;
    } else {
        tok.kind = TokenKind::Ident;
    }
    return tok;
}

std::vector<Token> Lexer::tokenize() {
    std::vector<Token> tokens;

    while (!at_end()) {
        char c = peek();

        // Skip spaces, tabs, carriage returns (indentation is NOT significant!)
        if (c == ' ' || c == '\t' || c == '\r') {
            advance();
            continue;
        }

        // Line continuation backslash
        if (c == '\\' && (peek(1) == '\n' || (peek(1) == '\r' && peek(2) == '\n'))) {
            advance();
            if (peek() == '\r') advance();
            if (peek() == '\n') advance();
            continue;
        }

        // Comments (# ...)
        if (c == '#') {
            while (!at_end() && peek() != '\n') {
                advance();
            }
            continue;
        }

        // Newlines terminate statements when not inside () or []
        if (c == '\n') {
            SourceLoc loc = current_loc();
            advance();
            if (paren_depth_ == 0) {
                if (!tokens.empty() && tokens.back().kind != TokenKind::Newline) {
                    tokens.push_back(Token{TokenKind::Newline, "\n", 0, 0.0, loc});
                }
            }
            continue;
        }

        // Numbers
        if (std::isdigit(static_cast<unsigned char>(c))) {
            tokens.push_back(lex_number());
            continue;
        }

        // F-strings (f"..." or f'...')
        if ((c == 'f' || c == 'F') && (peek(1) == '"' || peek(1) == '\'')) {
            tokens.push_back(lex_fstring(peek(1)));
            continue;
        }

        // Raw strings (r"..." or r'...')
        if ((c == 'r' || c == 'R') && (peek(1) == '"' || peek(1) == '\'')) {
            tokens.push_back(lex_raw_string(peek(1)));
            continue;
        }

        // Bytes literals (b"..." or b'...')
        if ((c == 'b' || c == 'B') && (peek(1) == '"' || peek(1) == '\'')) {
            tokens.push_back(lex_bytes(peek(1)));
            continue;
        }

        // Strings
        if (c == '"' || c == '\'') {
            tokens.push_back(lex_string(c));
            continue;
        }

        // Identifiers & Keywords
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            tokens.push_back(lex_ident_or_keyword());
            continue;
        }

        // Operators & Delimiters
        SourceLoc loc = current_loc();
        char next = peek(1);

        auto emit = [&](TokenKind kind, const char* txt, int count) {
            for (int i = 0; i < count; ++i) advance();
            tokens.push_back(Token{kind, txt, 0, 0.0, loc});
        };

        switch (c) {
            case '+':
                if (next == '=') emit(TokenKind::PlusEq, "+=", 2);
                else emit(TokenKind::Plus, "+", 1);
                break;
            case '-':
                if (next == '>') emit(TokenKind::Arrow, "->", 2);
                else if (next == '=') emit(TokenKind::MinusEq, "-=", 2);
                else emit(TokenKind::Minus, "-", 1);
                break;
            case '*':
                if (next == '*') emit(TokenKind::StarStar, "**", 2);
                else if (next == '=') emit(TokenKind::StarEq, "*=", 2);
                else emit(TokenKind::Star, "*", 1);
                break;
            case '/':
                if (next == '/') emit(TokenKind::SlashSlash, "//", 2);
                else if (next == '=') emit(TokenKind::SlashEq, "/=", 2);
                else emit(TokenKind::Slash, "/", 1);
                break;
            case '%':
                if (next == '=') emit(TokenKind::PercentEq, "%=", 2);
                else emit(TokenKind::Percent, "%", 1);
                break;
            case '=':
                if (next == '=') emit(TokenKind::EqEq, "==", 2);
                else if (next == '>') emit(TokenKind::FatArrow, "=>", 2);
                else emit(TokenKind::Equal, "=", 1);
                break;
            case '!':
                if (next == '=') emit(TokenKind::BangEq, "!=", 2);
                else throw CompileError(loc, "unexpected character '!' (use 'not' for logical negation or '!=')");
                break;
            case '<':
                if (next == '<' && peek(2) == '=') emit(TokenKind::ShiftLeftEq, "<<=", 3);
                else if (next == '<') emit(TokenKind::ShiftLeft, "<<", 2);
                else if (next == '=') emit(TokenKind::LessEq, "<=", 2);
                else emit(TokenKind::Less, "<", 1);
                break;
            case '>':
                if (next == '>' && peek(2) == '=') emit(TokenKind::ShiftRightEq, ">>=", 3);
                else if (next == '>') emit(TokenKind::ShiftRight, ">>", 2);
                else if (next == '=') emit(TokenKind::GreaterEq, ">=", 2);
                else emit(TokenKind::Greater, ">", 1);
                break;
            case '&':
                if (next == '=') emit(TokenKind::AmpEq, "&=", 2);
                else emit(TokenKind::Amp, "&", 1);
                break;
            case '|':
                if (next == '=') emit(TokenKind::PipeEq, "|=", 2);
                else emit(TokenKind::Pipe, "|", 1);
                break;
            case '^':
                if (next == '=') emit(TokenKind::CaretEq, "^=", 2);
                else emit(TokenKind::Caret, "^", 1);
                break;
            case '~':
                emit(TokenKind::Tilde, "~", 1);
                break;
            case '(':
                paren_depth_++;
                emit(TokenKind::LParen, "(", 1);
                break;
            case ')':
                if (paren_depth_ > 0) paren_depth_--;
                emit(TokenKind::RParen, ")", 1);
                break;
            case '[':
                paren_depth_++;
                emit(TokenKind::LBracket, "[", 1);
                break;
            case ']':
                if (paren_depth_ > 0) paren_depth_--;
                emit(TokenKind::RBracket, "]", 1);
                break;
            case '{':
                paren_depth_++;
                emit(TokenKind::LBrace, "{", 1);
                break;
            case '}':
                if (paren_depth_ > 0) paren_depth_--;
                emit(TokenKind::RBrace, "}", 1);
                break;
            case ',': emit(TokenKind::Comma, ",", 1); break;
            case ':': emit(TokenKind::Colon, ":", 1); break;
            case '.':
                if (peek(1) == '.' && peek(2) == '=') emit(TokenKind::DotDotEq, "..=", 3);
                else if (peek(1) == '.') emit(TokenKind::DotDot, "..", 2);
                else emit(TokenKind::Dot, ".", 1);
                break;
            case ';': emit(TokenKind::Semicolon, ";", 1); break;
            case '?':
                if (peek(1) == '?') emit(TokenKind::QuestionQuestion, "??", 2);
                else if (peek(1) == '.') emit(TokenKind::QuestionDot, "?.", 2);
                else emit(TokenKind::Question, "?", 1);
                break;
            default:
                throw CompileError(loc, std::string("unexpected character '") + c + "'");
        }
    }

    tokens.push_back(Token{TokenKind::Eof, "", 0, 0.0, current_loc()});
    return tokens;
}

} // namespace newpy
