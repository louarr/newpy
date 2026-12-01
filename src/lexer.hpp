#pragma once

#include "token.hpp"
#include <string>
#include <vector>

namespace newpy {

class Lexer {
public:
    Lexer(std::string source, std::string filename, int start_line = 1, int start_col = 1);
    std::vector<Token> tokenize();

private:
    char peek(size_t offset = 0) const;
    char advance();
    bool at_end() const;
    SourceLoc current_loc() const;

    Token lex_number();
    Token lex_string(char quote);
    Token lex_raw_string(char quote);
    Token lex_bytes(char quote);
    Token lex_fstring(char quote);
    Token lex_ident_or_keyword();

    std::string src_;
    std::string filename_;
    size_t pos_ = 0;
    int line_ = 1;
    int col_ = 1;
    int paren_depth_ = 0; // suppress Newline inside (...) or [...]
};

} // namespace newpy
