#pragma once

#include "ast.hpp"
#include "token.hpp"
#include <vector>

namespace newpy {

class Parser {
public:
    explicit Parser(std::vector<Token> tokens);
    Program parse_program();

private:
    const Token& peek(size_t offset = 0) const;
    const Token& advance();
    bool check(TokenKind kind) const;
    bool match(TokenKind kind);
    const Token& expect(TokenKind kind, const std::string& msg);
    void skip_separators();
    bool at_implicit_newline() const;
    void expect_stmt_end();

    // Statements
    StmtPtr parse_stmt();
    std::vector<StmtPtr> parse_block(const std::vector<TokenKind>& stop_tokens);
    StmtPtr parse_if_stmt();
    StmtPtr parse_while_stmt();
    StmtPtr parse_for_stmt();
    StmtPtr parse_func_decl(bool is_method = false, const std::string& owner_class = "",
                            bool is_export = false, CallingConv cc = CallingConv::C);
    StmtPtr parse_export_decl();
    ExternFuncDecl parse_extern_sig(const std::string& library, CallingConv cc);
    StmtPtr parse_extern_decl();
    StmtPtr parse_class_decl();
    StmtPtr parse_struct_decl();
    StmtPtr parse_enum_decl();
    StmtPtr parse_type_alias_decl();
    StmtPtr parse_impl_decl();
    MatchPattern parse_match_pattern();
    StmtPtr parse_match_stmt();
    ExprPtr parse_match_expr();
    StmtPtr parse_try_stmt();
    StmtPtr parse_raise_stmt();
    StmtPtr parse_global_stmt();
    StmtPtr parse_defer_stmt();
    StmtPtr parse_with_stmt();
    StmtPtr parse_trait_decl();
    StmtPtr parse_import_stmt();
    StmtPtr parse_from_import_stmt();
    StmtPtr parse_return_stmt();
    StmtPtr parse_simple_stmt();

    // Type annotations
    TypeAnnot parse_type_annot();

    // Expressions (precedence climbing)
    ExprPtr parse_expr();
    ExprPtr parse_or();
    ExprPtr parse_and();
    ExprPtr parse_not();
    ExprPtr parse_comparison();
    ExprPtr parse_bitor();
    ExprPtr parse_bitxor();
    ExprPtr parse_bitand();
    ExprPtr parse_shift();
    ExprPtr parse_additive();
    ExprPtr parse_multiplicative();
    ExprPtr parse_unary();
    ExprPtr parse_power();
    ExprPtr parse_postfix();
    ExprPtr parse_primary();
    ExprPtr parse_fn_expr();
    ExprPtr parse_lambda_expr();
    ExprPtr parse_fstring(const Token& tok);

    std::vector<Token> tokens_;
    size_t pos_ = 0;
    int embedded_block_depth_ = 0;
};

// Deep-clone utilities for function monomorphization
ExprPtr clone_expr(const Expr& e);
StmtPtr clone_stmt(const Stmt& s);
std::vector<StmtPtr> clone_stmts(const std::vector<StmtPtr>& stmts);

} // namespace newpy
