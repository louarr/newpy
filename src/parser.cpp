#include "parser.hpp"
#include "lexer.hpp"
#include <algorithm>
#include <cctype>

namespace newpy {

Parser::Parser(std::vector<Token> tokens) : tokens_(std::move(tokens)) {}

const Token& Parser::peek(size_t offset) const {
    if (pos_ + offset >= tokens_.size()) return tokens_.back();
    return tokens_[pos_ + offset];
}

const Token& Parser::advance() {
    if (pos_ + 1 < tokens_.size()) {
        return tokens_[pos_++];
    }
    return tokens_.back();
}

bool Parser::check(TokenKind kind) const {
    return peek().kind == kind;
}

bool Parser::match(TokenKind kind) {
    if (check(kind)) {
        advance();
        return true;
    }
    return false;
}

const Token& Parser::expect(TokenKind kind, const std::string& msg) {
    if (!check(kind)) {
        throw CompileError(
            peek().loc,
            msg + " (got " + token_kind_name(peek().kind) + ")"
        );
    }
    return advance();
}

void Parser::skip_separators() {
    while (check(TokenKind::Newline) || check(TokenKind::Semicolon)) {
        advance();
    }
}

bool Parser::at_implicit_newline() const {
    return embedded_block_depth_ > 0 && pos_ > 0 &&
           peek().loc.line > tokens_[pos_ - 1].loc.line;
}

void Parser::expect_stmt_end() {
    if (check(TokenKind::Newline) || check(TokenKind::Semicolon)) {
        skip_separators();
        return;
    }
    if (check(TokenKind::Eof) || check(TokenKind::KwEnd) ||
        check(TokenKind::KwElif) || check(TokenKind::KwElse) ||
        at_implicit_newline()) {
        return;
    }
    throw CompileError(
        peek().loc,
        std::string("expected end of statement, got ") + token_kind_name(peek().kind)
    );
}

Program Parser::parse_program() {
    Program prog;
    std::vector<CompileError> errors;
    skip_separators();
    while (!check(TokenKind::Eof)) {
        try {
            prog.statements.push_back(parse_stmt());
        } catch (const CompileError& e) {
            errors.push_back(e);
            if (errors.size() >= 20) break;
            while (!check(TokenKind::Eof) && !check(TokenKind::Newline) && !check(TokenKind::Semicolon)) {
                advance();
            }
        }
        skip_separators();
    }
    if (!errors.empty()) {
        throw CompileErrorList(std::move(errors));
    }
    return prog;
}

std::vector<StmtPtr> Parser::parse_block(const std::vector<TokenKind>& stop_tokens) {
    std::vector<StmtPtr> stmts;
    skip_separators();
    while (!check(TokenKind::Eof)) {
        if (std::find(stop_tokens.begin(), stop_tokens.end(), peek().kind) != stop_tokens.end()) {
            break;
        }
        stmts.push_back(parse_stmt());
        skip_separators();
    }
    return stmts;
}

StmtPtr Parser::parse_stmt() {
    switch (peek().kind) {
        case TokenKind::KwIf:
            return parse_if_stmt();
        case TokenKind::KwWhile:
            return parse_while_stmt();
        case TokenKind::KwFor:
            return parse_for_stmt();
        case TokenKind::KwDef:
            return parse_func_decl();
        case TokenKind::KwExport:
            return parse_export_decl();
        case TokenKind::KwExtern:
            return parse_extern_decl();
        case TokenKind::KwClass:
            return parse_class_decl();
        case TokenKind::KwStruct:
            return parse_struct_decl();
        case TokenKind::KwEnum:
            return parse_enum_decl();
        case TokenKind::KwMatch:
            return parse_match_stmt();
        case TokenKind::KwTry:
            return parse_try_stmt();
        case TokenKind::KwRaise:
            return parse_raise_stmt();
        case TokenKind::KwGlobal:
            return parse_global_stmt();
        case TokenKind::KwDefer:
            return parse_defer_stmt();
        case TokenKind::KwWith:
            return parse_with_stmt();
        case TokenKind::KwTrait:
            return parse_trait_decl();
        case TokenKind::KwImport:
            return parse_import_stmt();
        case TokenKind::KwFrom:
            return parse_from_import_stmt();
        case TokenKind::KwReturn:
            return parse_return_stmt();
        case TokenKind::KwBreak: {
            SourceLoc loc = advance().loc;
            expect_stmt_end();
            return std::make_unique<Stmt>(loc, BreakStmt{});
        }
        case TokenKind::KwContinue: {
            SourceLoc loc = advance().loc;
            expect_stmt_end();
            return std::make_unique<Stmt>(loc, ContinueStmt{});
        }
        case TokenKind::KwPass: {
            SourceLoc loc = advance().loc;
            expect_stmt_end();
            return std::make_unique<Stmt>(loc, PassStmt{});
        }
        case TokenKind::KwConst: {
            SourceLoc loc = advance().loc;
            Token name_tok = expect(TokenKind::Ident, "expected constant name after 'const'");
            std::optional<TypeAnnot> annot;
            if (match(TokenKind::Colon)) {
                annot = parse_type_annot();
            }
            expect(TokenKind::Equal, "expected '=' in 'const' declaration");
            ExprPtr val = parse_expr();
            expect_stmt_end();
            AssignStmt asgn;
            VarExpr ve; ve.name = name_tok.text;
            asgn.target = std::make_unique<Expr>(name_tok.loc, std::move(ve));
            asgn.type_annot = std::move(annot);
            asgn.value = std::move(val);
            asgn.is_const = true;
            return std::make_unique<Stmt>(loc, std::move(asgn));
        }
        default:
            if (check(TokenKind::Ident) && peek().text == "type" && peek(1).kind == TokenKind::Ident &&
                (peek(2).kind == TokenKind::Equal || peek(2).kind == TokenKind::LBracket)) {
                return parse_type_alias_decl();
            }
            if (check(TokenKind::Ident) && peek().text == "impl" && peek(1).kind == TokenKind::Ident &&
                (peek(2).kind == TokenKind::Newline || peek(2).kind == TokenKind::LBracket || peek(2).kind == TokenKind::Colon)) {
                return parse_impl_decl();
            }
            return parse_simple_stmt();
    }
}

StmtPtr Parser::parse_if_stmt() {
    SourceLoc loc = expect(TokenKind::KwIf, "expected 'if'").loc;
    if (check(TokenKind::Ident) && peek().text == "let" &&
        peek(1).kind == TokenKind::Ident && peek(2).kind == TokenKind::Equal) {
        advance(); // 'let'
        Token vtok = advance(); // binding name
        advance(); // '='
        ExprPtr subj = parse_expr();
        if (check(TokenKind::Colon)) {
            throw CompileError(peek().loc, "NewPy blocks do not use ':' (omit ':' and close blocks with 'end')");
        }
        skip_separators();
        std::vector<StmtPtr> then_body = parse_block({TokenKind::KwElse, TokenKind::KwEnd});
        std::vector<StmtPtr> else_body;
        if (match(TokenKind::KwElse)) {
            if (check(TokenKind::Colon)) {
                throw CompileError(peek().loc, "NewPy blocks do not use ':'");
            }
            skip_separators();
            else_body = parse_block({TokenKind::KwEnd});
        }
        expect(TokenKind::KwEnd, "expected 'end' to close 'if let' block");
        expect_stmt_end();

        MatchStmt ms;
        ms.subject = std::move(subj);
        MatchArm some_arm;
        some_arm.loc = vtok.loc;
        some_arm.pattern.loc = vtok.loc;
        some_arm.pattern.kind = PatternKind::BindVar;
        some_arm.pattern.bindings.push_back(vtok.text == "_" ? "__iflet_ignored" : vtok.text);
        some_arm.body = std::move(then_body);
        ms.arms.push_back(std::move(some_arm));

        MatchArm none_arm;
        none_arm.loc = loc;
        none_arm.pattern.loc = loc;
        none_arm.pattern.kind = PatternKind::NoneLit;
        none_arm.body = std::move(else_body);
        ms.arms.push_back(std::move(none_arm));
        return std::make_unique<Stmt>(loc, std::move(ms));
    }
    if (check(TokenKind::Ident) && peek().text == "let" &&
        peek(1).kind == TokenKind::Ident && peek(2).kind == TokenKind::Dot) {
        advance(); // 'let'
        MatchPattern pat = parse_match_pattern();
        expect(TokenKind::Equal, "expected '=' in 'if let' pattern binding");
        ExprPtr subj = parse_expr();
        if (check(TokenKind::Colon)) {
            throw CompileError(peek().loc, "NewPy blocks do not use ':' (omit ':' and close blocks with 'end')");
        }
        skip_separators();
        std::vector<StmtPtr> then_body = parse_block({TokenKind::KwElse, TokenKind::KwEnd});
        std::vector<StmtPtr> else_body;
        if (match(TokenKind::KwElse)) {
            if (check(TokenKind::Colon)) {
                throw CompileError(peek().loc, "NewPy blocks do not use ':'");
            }
            skip_separators();
            else_body = parse_block({TokenKind::KwEnd});
        }
        expect(TokenKind::KwEnd, "expected 'end' to close 'if let' block");
        expect_stmt_end();

        MatchStmt ms;
        ms.subject = std::move(subj);
        MatchArm match_arm;
        match_arm.loc = pat.loc;
        match_arm.pattern = std::move(pat);
        match_arm.body = std::move(then_body);
        ms.arms.push_back(std::move(match_arm));

        MatchArm fallback_arm;
        fallback_arm.loc = loc;
        fallback_arm.pattern.loc = loc;
        fallback_arm.pattern.kind = PatternKind::Wildcard;
        fallback_arm.body = std::move(else_body);
        ms.arms.push_back(std::move(fallback_arm));
        return std::make_unique<Stmt>(loc, std::move(ms));
    }
    ExprPtr cond = parse_expr();
    if (check(TokenKind::Colon)) {
        throw CompileError(peek().loc, "NewPy blocks do not use ':' (omit ':' and close blocks with 'end')");
    }
    skip_separators();

    IfStmt node;
    node.cond = std::move(cond);
    node.then_body = parse_block({TokenKind::KwElif, TokenKind::KwElse, TokenKind::KwEnd});

    while (check(TokenKind::KwElif)) {
        SourceLoc eloc = advance().loc;
        ExprPtr econd = parse_expr();
        if (check(TokenKind::Colon)) {
            throw CompileError(peek().loc, "NewPy blocks do not use ':'");
        }
        skip_separators();
        ElifBranch br;
        br.loc = eloc;
        br.cond = std::move(econd);
        br.body = parse_block({TokenKind::KwElif, TokenKind::KwElse, TokenKind::KwEnd});
        node.elif_branches.push_back(std::move(br));
    }

    if (match(TokenKind::KwElse)) {
        if (check(TokenKind::Colon)) {
            throw CompileError(peek().loc, "NewPy blocks do not use ':'");
        }
        skip_separators();
        node.else_body = parse_block({TokenKind::KwEnd});
    }

    expect(TokenKind::KwEnd, "expected 'end' to close 'if' block");
    expect_stmt_end();
    return std::make_unique<Stmt>(loc, std::move(node));
}

StmtPtr Parser::parse_while_stmt() {
    SourceLoc loc = expect(TokenKind::KwWhile, "expected 'while'").loc;
    if (check(TokenKind::Ident) && peek().text == "let" &&
        peek(1).kind == TokenKind::Ident && peek(2).kind == TokenKind::Equal) {
        advance(); // 'let'
        Token vtok = advance(); // binding name
        advance(); // '='
        ExprPtr subj = parse_expr();
        if (check(TokenKind::Colon)) {
            throw CompileError(peek().loc, "NewPy blocks do not use ':' (omit ':' and close blocks with 'end')");
        }
        skip_separators();
        std::vector<StmtPtr> body = parse_block({TokenKind::KwEnd});
        expect(TokenKind::KwEnd, "expected 'end' to close 'while let' block");
        expect_stmt_end();

        MatchStmt ms;
        ms.subject = std::move(subj);
        MatchArm some_arm;
        some_arm.loc = vtok.loc;
        some_arm.pattern.loc = vtok.loc;
        some_arm.pattern.kind = PatternKind::BindVar;
        some_arm.pattern.bindings.push_back((vtok.text == "_") ? "__whilelet_ignored" : vtok.text);
        some_arm.body = std::move(body);
        ms.arms.push_back(std::move(some_arm));

        MatchArm none_arm;
        none_arm.loc = loc;
        none_arm.pattern.loc = loc;
        none_arm.pattern.kind = PatternKind::NoneLit;
        none_arm.body.push_back(std::make_unique<Stmt>(loc, BreakStmt{}));
        ms.arms.push_back(std::move(none_arm));

        WhileStmt ws;
        ws.cond = std::make_unique<Expr>(loc, BoolLitExpr{true});
        ws.body.push_back(std::make_unique<Stmt>(loc, std::move(ms)));
        return std::make_unique<Stmt>(loc, std::move(ws));
    }
    if (check(TokenKind::Ident) && peek().text == "let" &&
        peek(1).kind == TokenKind::Ident && peek(2).kind == TokenKind::Dot) {
        advance(); // 'let'
        MatchPattern pat = parse_match_pattern();
        expect(TokenKind::Equal, "expected '=' in 'while let' pattern binding");
        ExprPtr subj = parse_expr();
        if (check(TokenKind::Colon)) {
            throw CompileError(peek().loc, "NewPy blocks do not use ':' (omit ':' and close blocks with 'end')");
        }
        skip_separators();
        std::vector<StmtPtr> body = parse_block({TokenKind::KwEnd});
        expect(TokenKind::KwEnd, "expected 'end' to close 'while let' block");
        expect_stmt_end();

        MatchStmt ms;
        ms.subject = std::move(subj);
        MatchArm match_arm;
        match_arm.loc = pat.loc;
        match_arm.pattern = std::move(pat);
        match_arm.body = std::move(body);
        ms.arms.push_back(std::move(match_arm));

        MatchArm fallback_arm;
        fallback_arm.loc = loc;
        fallback_arm.pattern.loc = loc;
        fallback_arm.pattern.kind = PatternKind::Wildcard;
        fallback_arm.body.push_back(std::make_unique<Stmt>(loc, BreakStmt{}));
        ms.arms.push_back(std::move(fallback_arm));

        WhileStmt ws;
        ws.cond = std::make_unique<Expr>(loc, BoolLitExpr{true});
        ws.body.push_back(std::make_unique<Stmt>(loc, std::move(ms)));
        return std::make_unique<Stmt>(loc, std::move(ws));
    }
    ExprPtr cond = parse_expr();
    if (check(TokenKind::Colon)) {
        throw CompileError(peek().loc, "NewPy blocks do not use ':' (omit ':' and close blocks with 'end')");
    }
    skip_separators();

    WhileStmt node;
    node.cond = std::move(cond);
    node.body = parse_block({TokenKind::KwEnd});
    expect(TokenKind::KwEnd, "expected 'end' to close 'while' block");
    expect_stmt_end();
    return std::make_unique<Stmt>(loc, std::move(node));
}

StmtPtr Parser::parse_for_stmt() {
    SourceLoc loc = expect(TokenKind::KwFor, "expected 'for'").loc;
    ForStmt node;
    bool has_paren = match(TokenKind::LParen);
    while (true) {
        Token var_tok = expect(TokenKind::Ident, "expected loop variable name after 'for'");
        node.var_names.push_back(var_tok.text);
        if (!match(TokenKind::Comma)) break;
        if (has_paren && check(TokenKind::RParen)) break;
    }
    if (has_paren) {
        expect(TokenKind::RParen, "expected ')' after loop variables");
    }
    expect(TokenKind::KwIn, "expected 'in' after loop variable");
    ExprPtr iterable = parse_expr();
    if (check(TokenKind::Colon)) {
        throw CompileError(peek().loc, "NewPy blocks do not use ':' (omit ':' and close blocks with 'end')");
    }
    skip_separators();

    node.iterable = std::move(iterable);
    node.body = parse_block({TokenKind::KwEnd});
    expect(TokenKind::KwEnd, "expected 'end' to close 'for' block");
    expect_stmt_end();
    return std::make_unique<Stmt>(loc, std::move(node));
}

static CallingConv parse_calling_conv_name(const std::string& raw, const SourceLoc& loc) {
    std::string low;
    low.reserve(raw.size());
    for (char c : raw) {
        low.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    if (low == "c" || low == "cdecl") return CallingConv::C;
    if (low == "stdcall" || low == "winapi") return CallingConv::Stdcall;
    if (low == "fastcall") return CallingConv::Fastcall;
    if (low == "vectorcall") return CallingConv::Vectorcall;
    if (low == "win64") return CallingConv::Win64;
    if (low == "sysv64") return CallingConv::SysV64;
    throw CompileError(loc, "unknown calling convention '" + raw +
        "' (expected one of: C, cdecl, stdcall, winapi, fastcall, vectorcall, win64, sysv64)");
}

static bool is_calling_conv_name(const std::string& raw) {
    std::string low;
    low.reserve(raw.size());
    for (char c : raw) {
        low.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return low == "c" || low == "cdecl" || low == "stdcall" || low == "winapi" ||
           low == "fastcall" || low == "vectorcall" || low == "win64" || low == "sysv64";
}

StmtPtr Parser::parse_func_decl(bool is_method, const std::string& owner_class,
                                bool is_export, CallingConv cc) {
    SourceLoc loc = expect(TokenKind::KwDef, "expected 'def'").loc;
    Token name_tok = expect(TokenKind::Ident, "expected function name after 'def'");
    std::vector<std::string> type_params;
    std::vector<std::pair<std::string, std::vector<std::string>>> type_bounds;
    if (match(TokenKind::LBracket)) {
        while (true) {
            Token tp = expect(TokenKind::Ident, "expected type parameter name");
            type_params.push_back(tp.text);
            if (match(TokenKind::Colon)) {
                std::vector<std::string> bnds;
                bnds.push_back(expect(TokenKind::Ident, "expected trait name after ':'").text);
                while (match(TokenKind::Plus)) {
                    bnds.push_back(expect(TokenKind::Ident, "expected trait name after '+'").text);
                }
                type_bounds.push_back({tp.text, std::move(bnds)});
            }
            if (!match(TokenKind::Comma)) break;
        }
        expect(TokenKind::RBracket, "expected ']' after type parameters");
    }
    expect(TokenKind::LParen, "expected '(' after function name");

    std::vector<Param> params;
    bool seen_default = false;
    if (!check(TokenKind::RParen)) {
        while (true) {
            Token ptok = expect(TokenKind::Ident, "expected parameter name");
            Param p;
            p.loc = ptok.loc;
            p.name = ptok.text;
            if (match(TokenKind::Colon)) {
                p.type_annot = parse_type_annot();
            }
            if (match(TokenKind::Equal)) {
                if (is_export) {
                    throw CompileError(ptok.loc, "exported DLL functions cannot have default parameter values");
                }
                ExprPtr def_expr = parse_expr();
                p.default_value = std::shared_ptr<Expr>(std::move(def_expr));
                seen_default = true;
            } else if (seen_default) {
                throw CompileError(ptok.loc, "non-default parameter '" + p.name + "' follows default parameter");
            }
            params.push_back(std::move(p));
            if (!match(TokenKind::Comma)) break;
            if (check(TokenKind::RParen)) break; // allow trailing comma
        }
    }
    expect(TokenKind::RParen, "expected ')' after parameter list");

    std::optional<TypeAnnot> ret_annot;
    if (match(TokenKind::Arrow)) {
        ret_annot = parse_type_annot();
    }
    std::string export_name;
    if (is_export) {
        export_name = name_tok.text;
        if (match(TokenKind::KwAs)) {
            export_name = expect(TokenKind::Ident, "expected exported symbol name after 'as'").text;
        }
    }
    if (check(TokenKind::Colon)) {
        throw CompileError(peek().loc, "NewPy function headers do not use ':' (close with 'end')");
    }
    skip_separators();

    FuncDecl fn;
    fn.loc = loc;
    fn.name = name_tok.text;
    fn.type_params = std::move(type_params);
    fn.type_bounds = std::move(type_bounds);
    fn.params = std::move(params);
    fn.return_annot = std::move(ret_annot);
    fn.is_method = is_method;
    fn.owner_class = owner_class;
    fn.is_export = is_export;
    fn.export_name = std::move(export_name);
    fn.cc = cc;
    fn.body = parse_block({TokenKind::KwEnd});

    expect(TokenKind::KwEnd, "expected 'end' to close 'def " + fn.name + "'");
    expect_stmt_end();
    return std::make_unique<Stmt>(loc, std::move(fn));
}

StmtPtr Parser::parse_export_decl() {
    SourceLoc loc = expect(TokenKind::KwExport, "expected 'export'").loc;
    CallingConv cc = CallingConv::C;
    if (check(TokenKind::StringLit)) {
        Token cc_tok = advance();
        cc = parse_calling_conv_name(cc_tok.text, cc_tok.loc);
    }
    if (!check(TokenKind::KwDef)) {
        throw CompileError(peek().loc, "expected 'def' in 'export' declaration");
    }
    StmtPtr fn_stmt = parse_func_decl(false, "", true, cc);
    fn_stmt->loc = loc;
    return fn_stmt;
}

ExternFuncDecl Parser::parse_extern_sig(const std::string& library, CallingConv cc) {
    SourceLoc loc = expect(TokenKind::KwDef, "expected 'def'").loc;
    Token name_tok = expect(TokenKind::Ident, "expected extern function name");
    expect(TokenKind::LParen, "expected '(' after extern function name");

    std::vector<Param> params;
    if (!check(TokenKind::RParen)) {
        while (true) {
            Token ptok = expect(TokenKind::Ident, "expected parameter name");
            expect(TokenKind::Colon, "extern function parameters must have explicit type annotations");
            Param p;
            p.loc = ptok.loc;
            p.name = ptok.text;
            p.type_annot = parse_type_annot();
            params.push_back(std::move(p));
            if (!match(TokenKind::Comma)) break;
            if (check(TokenKind::RParen)) break;
        }
    }
    expect(TokenKind::RParen, "expected ')' after extern parameter list");

    std::optional<TypeAnnot> ret_annot;
    if (match(TokenKind::Arrow)) {
        ret_annot = parse_type_annot();
    }
    std::string link_name = name_tok.text;
    if (match(TokenKind::KwAs)) {
        if (check(TokenKind::Ident) || check(TokenKind::StringLit)) {
            link_name = advance().text;
        } else {
            throw CompileError(peek().loc, "expected external symbol name after 'as'");
        }
    }
    expect_stmt_end();

    ExternFuncDecl ext;
    ext.loc = loc;
    ext.name = name_tok.text;
    ext.link_name = std::move(link_name);
    ext.library = library;
    ext.cc = cc;
    ext.params = std::move(params);
    ext.return_annot = std::move(ret_annot);
    return ext;
}

StmtPtr Parser::parse_extern_decl() {
    SourceLoc loc = expect(TokenKind::KwExtern, "expected 'extern'").loc;
    std::string library;
    CallingConv cc = CallingConv::C;
    bool has_lib = false;
    bool has_cc = false;

    while (check(TokenKind::StringLit)) {
        Token mod_tok = advance();
        if (!has_cc && is_calling_conv_name(mod_tok.text)) {
            cc = parse_calling_conv_name(mod_tok.text, mod_tok.loc);
            has_cc = true;
        } else if (!has_lib) {
            library = mod_tok.text;
            has_lib = true;
        } else {
            throw CompileError(mod_tok.loc, "unexpected extra string modifier '" + mod_tok.text + "' in 'extern'");
        }
    }

    if (check(TokenKind::KwDef)) {
        ExternFuncDecl ext = parse_extern_sig(library, cc);
        return std::make_unique<Stmt>(loc, std::move(ext));
    }

    if (check(TokenKind::Colon)) {
        throw CompileError(peek().loc, "NewPy blocks do not use ':' (omit ':' and close blocks with 'end')");
    }
    skip_separators();

    ExternBlockDecl blk;
    blk.loc = loc;
    blk.library = library;
    blk.cc = cc;
    while (!check(TokenKind::KwEnd) && !check(TokenKind::Eof)) {
        if (!check(TokenKind::KwDef)) {
            throw CompileError(peek().loc, "expected 'def' or 'end' inside 'extern' block");
        }
        blk.decls.push_back(parse_extern_sig(library, cc));
        skip_separators();
    }
    expect(TokenKind::KwEnd, "expected 'end' to close 'extern' block");
    expect_stmt_end();
    return std::make_unique<Stmt>(loc, std::move(blk));
}

StmtPtr Parser::parse_class_decl() {
    SourceLoc loc = expect(TokenKind::KwClass, "expected 'class'").loc;
    Token name_tok = expect(TokenKind::Ident, "expected class name after 'class'");
    std::vector<std::string> type_params;
    std::vector<std::pair<std::string, std::vector<std::string>>> type_bounds;
    if (match(TokenKind::LBracket)) {
        while (true) {
            Token tp = expect(TokenKind::Ident, "expected type parameter name");
            type_params.push_back(tp.text);
            if (match(TokenKind::Colon)) {
                std::vector<std::string> bnds;
                bnds.push_back(expect(TokenKind::Ident, "expected trait name after ':'").text);
                while (match(TokenKind::Plus)) {
                    bnds.push_back(expect(TokenKind::Ident, "expected trait name after '+'").text);
                }
                type_bounds.push_back({tp.text, std::move(bnds)});
            }
            if (!match(TokenKind::Comma)) break;
        }
        expect(TokenKind::RBracket, "expected ']' after type parameters");
    }
    if (check(TokenKind::Colon)) {
        throw CompileError(peek().loc, "NewPy class headers do not use ':' (close with 'end')");
    }
    skip_separators();

    ClassDecl cls;
    cls.loc = loc;
    cls.name = name_tok.text;
    cls.type_params = std::move(type_params);
    cls.type_bounds = std::move(type_bounds);

    while (!check(TokenKind::KwEnd) && !check(TokenKind::Eof)) {
        if (check(TokenKind::KwDef)) {
            StmtPtr mstmt = parse_func_decl(true, cls.name);
            cls.methods.push_back(std::move(std::get<FuncDecl>(mstmt->node)));
        } else if (check(TokenKind::KwPass)) {
            advance();
            expect_stmt_end();
        } else if (check(TokenKind::Ident)) {
            Token ftok = advance();
            FieldDecl f;
            f.loc = ftok.loc;
            f.name = ftok.text;
            if (match(TokenKind::Colon)) {
                f.type_annot = parse_type_annot();
            }
            if (match(TokenKind::Equal)) {
                f.default_value = parse_expr();
            }
            if (!f.type_annot.has_value() && !f.default_value) {
                throw CompileError(f.loc, "class field '" + f.name + "' must have a type annotation or default value");
            }
            expect_stmt_end();
            cls.fields.push_back(std::move(f));
        } else {
            throw CompileError(peek().loc, "unexpected token inside class '" + cls.name + "' body");
        }
        skip_separators();
    }

    expect(TokenKind::KwEnd, "expected 'end' to close 'class " + cls.name + "'");
    expect_stmt_end();
    return std::make_unique<Stmt>(loc, std::move(cls));
}

StmtPtr Parser::parse_struct_decl() {
    SourceLoc loc = expect(TokenKind::KwStruct, "expected 'struct'").loc;
    Token name_tok = expect(TokenKind::Ident, "expected struct name after 'struct'");
    if (check(TokenKind::Colon)) {
        throw CompileError(peek().loc, "NewPy blocks do not use ':' (omit ':' and close with 'end')");
    }
    skip_separators();

    StructDecl st;
    st.loc = loc;
    st.name = name_tok.text;

    while (!check(TokenKind::KwEnd) && !check(TokenKind::Eof)) {
        if (check(TokenKind::KwPass)) {
            advance();
            expect_stmt_end();
        } else if (check(TokenKind::Ident)) {
            Token ftok = advance();
            StructFieldDecl f;
            f.loc = ftok.loc;
            f.name = ftok.text;
            expect(TokenKind::Colon, "struct field '" + f.name + "' requires an explicit FFI type annotation (e.g. ': i32')");
            f.type_annot = parse_type_annot();
            if (match(TokenKind::Equal)) {
                f.default_value = parse_expr();
            }
            expect_stmt_end();
            st.fields.push_back(std::move(f));
        } else {
            throw CompileError(peek().loc, "unexpected token inside struct '" + st.name + "' body");
        }
        skip_separators();
    }

    expect(TokenKind::KwEnd, "expected 'end' to close 'struct " + st.name + "'");
    expect_stmt_end();
    return std::make_unique<Stmt>(loc, std::move(st));
}

StmtPtr Parser::parse_enum_decl() {
    SourceLoc loc = expect(TokenKind::KwEnum, "expected 'enum'").loc;
    Token name_tok = expect(TokenKind::Ident, "expected enum name after 'enum'");
    std::vector<std::string> type_params;
    if (match(TokenKind::LBracket)) {
        while (true) {
            Token tp = expect(TokenKind::Ident, "expected type parameter name");
            type_params.push_back(tp.text);
            if (!match(TokenKind::Comma)) break;
        }
        expect(TokenKind::RBracket, "expected ']' after type parameters");
    }
    if (check(TokenKind::Colon)) {
        throw CompileError(peek().loc, "NewPy enum headers do not use ':' (close with 'end')");
    }
    skip_separators();

    EnumDecl ed;
    ed.loc = loc;
    ed.name = name_tok.text;
    ed.type_params = std::move(type_params);

    while (!check(TokenKind::KwEnd) && !check(TokenKind::Eof)) {
        if (check(TokenKind::KwPass)) {
            advance();
            expect_stmt_end();
        } else if (check(TokenKind::Ident)) {
            Token vtok = advance();
            EnumVariantDecl v;
            v.loc = vtok.loc;
            v.name = vtok.text;
            if (match(TokenKind::LParen)) {
                if (!check(TokenKind::RParen)) {
                    while (true) {
                        v.payload_annots.push_back(parse_type_annot());
                        if (!match(TokenKind::Comma)) break;
                    }
                }
                expect(TokenKind::RParen, "expected ')' after enum variant payload types");
            }
            expect_stmt_end();
            ed.variants.push_back(std::move(v));
        } else {
            throw CompileError(peek().loc, "unexpected token inside enum '" + ed.name + "' body");
        }
        skip_separators();
    }

    if (ed.variants.empty()) {
        throw CompileError(loc, "enum '" + ed.name + "' must declare at least one variant");
    }

    expect(TokenKind::KwEnd, "expected 'end' to close 'enum " + ed.name + "'");
    expect_stmt_end();
    return std::make_unique<Stmt>(loc, std::move(ed));
}

StmtPtr Parser::parse_type_alias_decl() {
    SourceLoc loc = advance().loc; // contextual 'type'
    Token name_tok = expect(TokenKind::Ident, "expected alias name after 'type'");
    std::vector<std::string> type_params;
    if (match(TokenKind::LBracket)) {
        if (!check(TokenKind::RBracket)) {
            while (true) {
                Token tp = expect(TokenKind::Ident, "expected type parameter name");
                type_params.push_back(tp.text);
                if (!match(TokenKind::Comma)) break;
            }
        }
        expect(TokenKind::RBracket, "expected ']' after type parameters");
    }
    expect(TokenKind::Equal, "expected '=' in type alias declaration");
    TypeAnnot target = parse_type_annot();
    expect_stmt_end();
    TypeAliasDecl decl;
    decl.loc = loc;
    decl.name = name_tok.text;
    decl.type_params = std::move(type_params);
    decl.target = std::move(target);
    return std::make_unique<Stmt>(loc, std::move(decl));
}

StmtPtr Parser::parse_impl_decl() {
    SourceLoc loc = advance().loc; // contextual 'impl'
    Token name_tok = expect(TokenKind::Ident, "expected target type name after 'impl'");
    std::vector<std::string> type_params;
    if (match(TokenKind::LBracket)) {
        if (!check(TokenKind::RBracket)) {
            while (true) {
                Token tp = expect(TokenKind::Ident, "expected type parameter name");
                type_params.push_back(tp.text);
                if (!match(TokenKind::Comma)) break;
            }
        }
        expect(TokenKind::RBracket, "expected ']' after type parameters");
    }
    if (check(TokenKind::Colon)) {
        throw CompileError(peek().loc, "NewPy impl headers do not use ':' (close with 'end')");
    }
    skip_separators();
    ImplDecl decl;
    decl.loc = loc;
    decl.target_name = name_tok.text;
    decl.type_params = std::move(type_params);
    while (!check(TokenKind::KwEnd) && !check(TokenKind::Eof)) {
        if (check(TokenKind::KwPass)) {
            advance();
            expect_stmt_end();
        } else if (check(TokenKind::KwDef)) {
            StmtPtr ms = parse_func_decl(true, decl.target_name);
            decl.methods.push_back(std::move(std::get<FuncDecl>(ms->node)));
        } else {
            throw CompileError(peek().loc, "expected 'def' method inside 'impl " + decl.target_name + "' body");
        }
        skip_separators();
    }
    expect(TokenKind::KwEnd, "expected 'end' to close 'impl " + decl.target_name + "'");
    expect_stmt_end();
    return std::make_unique<Stmt>(loc, std::move(decl));
}

MatchPattern Parser::parse_match_pattern() {
    MatchPattern pat;
    pat.loc = peek().loc;
    if (match(TokenKind::KwNone)) {
        pat.kind = PatternKind::NoneLit;
    } else if (match(TokenKind::KwTrue)) {
        pat.kind = PatternKind::BoolLit;
        pat.bool_val = true;
    } else if (match(TokenKind::KwFalse)) {
        pat.kind = PatternKind::BoolLit;
        pat.bool_val = false;
    } else if (check(TokenKind::IntLit) || check(TokenKind::Minus)) {
        int64_t lo = 0;
        if (match(TokenKind::Minus)) {
            lo = -expect(TokenKind::IntLit, "expected integer literal after '-' in pattern").int_val;
        } else {
            lo = advance().int_val;
        }
        if (check(TokenKind::DotDotEq) || check(TokenKind::DotDot)) {
            bool incl = (advance().kind == TokenKind::DotDotEq);
            int64_t hi = 0;
            if (match(TokenKind::Minus)) {
                hi = -expect(TokenKind::IntLit, "expected integer literal after '-' in range pattern").int_val;
            } else {
                hi = expect(TokenKind::IntLit, "expected integer literal for range pattern end").int_val;
            }
            pat.kind = PatternKind::IntRange;
            pat.int_val = lo;
            pat.range_end = hi;
            pat.range_inclusive = incl;
        } else {
            pat.kind = PatternKind::IntLit;
            pat.int_val = lo;
        }
    } else if (check(TokenKind::StringLit)) {
        pat.kind = PatternKind::StrLit;
        pat.str_val = advance().text;
    } else if (match(TokenKind::LParen)) {
        pat.kind = PatternKind::Tuple;
        if (!check(TokenKind::RParen)) {
            do {
                pat.tuple_elems.push_back(parse_match_pattern());
            } while (match(TokenKind::Comma) && !check(TokenKind::RParen));
        }
        expect(TokenKind::RParen, "expected ')' to close tuple pattern");
    } else if (check(TokenKind::Ident)) {
        Token first = advance();
        if (first.text == "_" && !check(TokenKind::Dot) && !check(TokenKind::LParen)) {
            pat.kind = PatternKind::Wildcard;
        } else if (match(TokenKind::Dot)) {
            Token second = expect(TokenKind::Ident, "expected variant or enum name after '.'");
            if (match(TokenKind::Dot)) {
                Token third = expect(TokenKind::Ident, "expected variant name after '.'");
                pat.module_qualifier = first.text;
                pat.enum_name = second.text;
                pat.variant_name = third.text;
            } else {
                pat.enum_name = first.text;
                pat.variant_name = second.text;
            }
            pat.kind = PatternKind::EnumVariant;
            if (match(TokenKind::LParen)) {
                if (!check(TokenKind::RParen)) {
                    do {
                        Token bt = expect(TokenKind::Ident, "expected binding name or '_' in pattern");
                        pat.bindings.push_back(bt.text);
                    } while (match(TokenKind::Comma));
                }
                expect(TokenKind::RParen, "expected ')' after pattern bindings");
            }
        } else {
            pat.kind = PatternKind::BindVar;
            pat.bindings.push_back(first.text);
        }
    } else {
        throw CompileError(peek().loc, "expected pattern after 'case'");
    }
    return pat;
}

ExprPtr Parser::parse_match_expr() {
    SourceLoc loc = expect(TokenKind::KwMatch, "expected 'match'").loc;
    MatchExpr me;
    me.subject = parse_expr();
    if (check(TokenKind::Colon)) {
        throw CompileError(peek().loc, "NewPy blocks do not use ':' (omit ':' and close blocks with 'end')");
    }
    skip_separators();

    while (check(TokenKind::KwCase)) {
        SourceLoc aloc = advance().loc;
        MatchExprArm arm;
        arm.loc = aloc;
        arm.pattern = parse_match_pattern();
        while (match(TokenKind::Pipe)) {
            arm.alt_patterns.push_back(parse_match_pattern());
        }
        if (match(TokenKind::KwIf)) {
            arm.guard = parse_expr();
        }
        if (match(TokenKind::FatArrow)) {
            skip_separators();
        } else if (check(TokenKind::Colon)) {
            throw CompileError(peek().loc, "use '=>' or a newline before match expression arm value");
        } else {
            skip_separators();
        }
        arm.value = parse_expr();
        skip_separators();
        me.arms.push_back(std::move(arm));
    }
    if (me.arms.empty()) {
        throw CompileError(loc, "match expression must have at least one 'case' arm");
    }
    expect(TokenKind::KwEnd, "expected 'end' to close 'match' expression");
    return std::make_unique<Expr>(loc, std::move(me));
}

StmtPtr Parser::parse_match_stmt() {
    SourceLoc loc = expect(TokenKind::KwMatch, "expected 'match'").loc;
    MatchStmt ms;
    ms.subject = parse_expr();
    if (check(TokenKind::Colon)) {
        throw CompileError(peek().loc, "NewPy match statements do not use ':' (close with 'end')");
    }
    skip_separators();

    while (check(TokenKind::KwCase)) {
        SourceLoc cloc = advance().loc;
        MatchArm arm;
        arm.loc = cloc;
        arm.pattern = parse_match_pattern();
        while (match(TokenKind::Pipe)) {
            arm.alt_patterns.push_back(parse_match_pattern());
        }

        if (match(TokenKind::KwIf)) {
            arm.guard = parse_expr();
        }
        if (check(TokenKind::Colon)) {
            throw CompileError(peek().loc, "NewPy 'case' headers do not use ':'");
        }
        skip_separators();
        arm.body = parse_block({TokenKind::KwCase, TokenKind::KwEnd});
        ms.arms.push_back(std::move(arm));
        skip_separators();
    }

    if (ms.arms.empty()) {
        throw CompileError(loc, "'match' statement must have at least one 'case' arm");
    }

    expect(TokenKind::KwEnd, "expected 'end' to close 'match' block");
    expect_stmt_end();
    return std::make_unique<Stmt>(loc, std::move(ms));
}

StmtPtr Parser::parse_import_stmt() {
    SourceLoc loc = expect(TokenKind::KwImport, "expected 'import'").loc;
    ImportStmt node;
    node.module_path.push_back(expect(TokenKind::Ident, "expected module name after 'import'").text);
    while (match(TokenKind::Dot)) {
        node.module_path.push_back(expect(TokenKind::Ident, "expected module name after '.'").text);
    }
    if (match(TokenKind::KwAs)) {
        node.alias = expect(TokenKind::Ident, "expected alias after 'as'").text;
    } else {
        node.alias = node.module_path.back();
    }
    expect_stmt_end();
    return std::make_unique<Stmt>(loc, std::move(node));
}

StmtPtr Parser::parse_from_import_stmt() {
    SourceLoc loc = expect(TokenKind::KwFrom, "expected 'from'").loc;
    FromImportStmt node;
    node.module_path.push_back(expect(TokenKind::Ident, "expected module name after 'from'").text);
    while (match(TokenKind::Dot)) {
        node.module_path.push_back(expect(TokenKind::Ident, "expected module name after '.'").text);
    }
    expect(TokenKind::KwImport, "expected 'import' after module path");

    bool has_paren = match(TokenKind::LParen);
    while (true) {
        Token ntok = expect(TokenKind::Ident, "expected imported symbol name");
        FromImportItem item;
        item.loc = ntok.loc;
        item.name = ntok.text;
        if (match(TokenKind::KwAs)) {
            item.alias = expect(TokenKind::Ident, "expected alias after 'as'").text;
        } else {
            item.alias = item.name;
        }
        node.items.push_back(std::move(item));
        if (!match(TokenKind::Comma)) break;
        if (has_paren && check(TokenKind::RParen)) break;
    }
    if (has_paren) {
        expect(TokenKind::RParen, "expected ')' after imported symbol list");
    }
    expect_stmt_end();
    return std::make_unique<Stmt>(loc, std::move(node));
}

StmtPtr Parser::parse_return_stmt() {
    SourceLoc loc = expect(TokenKind::KwReturn, "expected 'return'").loc;
    ExprPtr val;
    if (!check(TokenKind::Newline) && !check(TokenKind::Semicolon) &&
        !check(TokenKind::KwEnd) && !check(TokenKind::KwElif) &&
        !check(TokenKind::KwElse) && !check(TokenKind::Eof) &&
        !at_implicit_newline()) {
        val = parse_expr();
        if (match(TokenKind::Comma)) {
            SourceLoc tloc = val->loc;
            std::vector<ExprPtr> elems;
            elems.push_back(std::move(val));
            while (!check(TokenKind::Newline) && !check(TokenKind::Semicolon) &&
                   !check(TokenKind::KwEnd) && !check(TokenKind::KwElif) &&
                   !check(TokenKind::KwElse) && !check(TokenKind::Eof)) {
                elems.push_back(parse_expr());
                if (!match(TokenKind::Comma)) break;
            }
            val = std::make_unique<Expr>(tloc, TupleLitExpr{std::move(elems)});
        }
    }
    expect_stmt_end();
    return std::make_unique<Stmt>(loc, ReturnStmt{std::move(val)});
}

StmtPtr Parser::parse_simple_stmt() {
    SourceLoc loc = peek().loc;

    // Typed variable declaration: `name: Type = expr`
    if (check(TokenKind::Ident) && peek(1).kind == TokenKind::Colon) {
        Token name_tok = advance();
        advance(); // ':'
        TypeAnnot annot = parse_type_annot();
        expect(TokenKind::Equal, "expected '=' in annotated variable declaration");
        ExprPtr val = parse_expr();
        expect_stmt_end();

        AssignStmt asgn;
        VarExpr ve; ve.name = name_tok.text;
        asgn.target = std::make_unique<Expr>(name_tok.loc, std::move(ve));
        asgn.type_annot = std::move(annot);
        asgn.value = std::move(val);
        return std::make_unique<Stmt>(loc, std::move(asgn));
    }

    auto parse_rhs_expr_or_tuple = [&]() -> ExprPtr {
        ExprPtr first = parse_expr();
        if (!match(TokenKind::Comma)) return first;
        SourceLoc tloc = first->loc;
        std::vector<ExprPtr> elems;
        elems.push_back(std::move(first));
        while (!check(TokenKind::Newline) && !check(TokenKind::Semicolon) &&
               !check(TokenKind::KwEnd) && !check(TokenKind::KwElif) &&
               !check(TokenKind::KwElse) && !check(TokenKind::Eof)) {
            elems.push_back(parse_expr());
            if (!match(TokenKind::Comma)) break;
        }
        return std::make_unique<Expr>(tloc, TupleLitExpr{std::move(elems)});
    };

    ExprPtr lhs = parse_expr();

    // Unpacking assignment: `a, b = expr`
    if (match(TokenKind::Comma)) {
        std::vector<ExprPtr> targets;
        targets.push_back(std::move(lhs));
        while (!check(TokenKind::Equal)) {
            targets.push_back(parse_expr());
            if (!match(TokenKind::Comma)) break;
        }
        expect(TokenKind::Equal, "expected '=' in tuple unpacking assignment");
        ExprPtr rhs = parse_rhs_expr_or_tuple();
        expect_stmt_end();
        UnpackAssignStmt unp;
        unp.targets = std::move(targets);
        unp.value = std::move(rhs);
        return std::make_unique<Stmt>(loc, std::move(unp));
    }

    // Assignment or augmented assignment
    auto check_aug = [&]() -> std::optional<BinOp> {
        if (match(TokenKind::PlusEq)) return BinOp::Add;
        if (match(TokenKind::MinusEq)) return BinOp::Sub;
        if (match(TokenKind::StarEq)) return BinOp::Mul;
        if (match(TokenKind::SlashEq)) return BinOp::Div;
        if (match(TokenKind::PercentEq)) return BinOp::Mod;
        if (match(TokenKind::AmpEq)) return BinOp::BitAnd;
        if (match(TokenKind::PipeEq)) return BinOp::BitOr;
        if (match(TokenKind::CaretEq)) return BinOp::BitXor;
        if (match(TokenKind::ShiftLeftEq)) return BinOp::Shl;
        if (match(TokenKind::ShiftRightEq)) return BinOp::Shr;
        return std::nullopt;
    };

    if (match(TokenKind::Equal)) {
        ExprPtr rhs = parse_rhs_expr_or_tuple();
        expect_stmt_end();
        if (auto* tup = std::get_if<TupleLitExpr>(&lhs->node)) {
            UnpackAssignStmt unp;
            unp.targets = std::move(tup->elements);
            unp.value = std::move(rhs);
            return std::make_unique<Stmt>(loc, std::move(unp));
        }
        AssignStmt asgn;
        asgn.target = std::move(lhs);
        asgn.value = std::move(rhs);
        return std::make_unique<Stmt>(loc, std::move(asgn));
    }

    if (auto aug = check_aug()) {
        ExprPtr rhs = parse_expr();
        expect_stmt_end();
        AssignStmt asgn;
        asgn.target = std::move(lhs);
        asgn.aug_op = *aug;
        asgn.value = std::move(rhs);
        return std::make_unique<Stmt>(loc, std::move(asgn));
    }

    expect_stmt_end();
    return std::make_unique<Stmt>(loc, ExprStmt{std::move(lhs)});
}

TypeAnnot Parser::parse_type_annot() {
    SourceLoc loc = peek().loc;
    if (match(TokenKind::LParen)) {
        std::vector<TypeAnnot> items;
        if (!check(TokenKind::RParen)) {
            while (true) {
                items.push_back(parse_type_annot());
                if (!match(TokenKind::Comma)) break;
                if (check(TokenKind::RParen)) break;
            }
        }
        expect(TokenKind::RParen, "expected ')' after parameter types in function type annotation");
        if (match(TokenKind::Arrow)) {
            TypeAnnot fn_annot;
            fn_annot.loc = loc;
            fn_annot.is_func = true;
            fn_annot.param_annots = std::move(items);
            fn_annot.return_annot = std::make_shared<TypeAnnot>(parse_type_annot());
            return fn_annot;
        }
        if (items.size() != 1) {
            throw CompileError(loc, "expected '->' after parameter types in function type annotation");
        }
        TypeAnnot inner = std::move(items[0]);
        if (match(TokenKind::Question)) {
            inner.is_optional = true;
        }
        return inner;
    }

    TypeAnnot annot;
    annot.loc = loc;
    if (match(TokenKind::KwNone)) {
        annot.name = "void";
    } else {
        std::string first = expect(TokenKind::Ident, "expected type name").text;
        if (match(TokenKind::Dot)) {
            annot.module_qualifier = std::move(first);
            annot.name = expect(TokenKind::Ident, "expected type name after '.'").text;
        } else {
            annot.name = std::move(first);
        }
    }

    if (match(TokenKind::LBracket)) {
        if (check(TokenKind::IntLit)) {
            Token sz_tok = advance();
            if (sz_tok.int_val <= 0) {
                throw CompileError(sz_tok.loc, "fixed array size must be a positive integer");
            }
            annot.array_size = sz_tok.int_val;
            expect(TokenKind::RBracket, "expected ']' after fixed array size");
        } else {
            if (!check(TokenKind::RBracket)) {
                while (true) {
                    annot.type_args.push_back(parse_type_annot());
                    if (!match(TokenKind::Comma)) break;
                }
            }
            expect(TokenKind::RBracket, "expected ']' after generic type arguments");
        }
    }
    if (match(TokenKind::Question)) {
        annot.is_optional = true;
    }
    return annot;
}

// =========================================================================
// Expression Parsing
// =========================================================================

ExprPtr Parser::parse_expr() {
    ExprPtr lhs = parse_or();
    while (match(TokenKind::QuestionQuestion)) {
        SourceLoc loc = lhs->loc;
        ExprPtr rhs = parse_or();
        lhs = std::make_unique<Expr>(loc, BinaryExpr{BinOp::Coalesce, std::move(lhs), std::move(rhs), ""});
    }
    if (!at_implicit_newline() && match(TokenKind::KwIf)) {
        SourceLoc loc = lhs->loc;
        ExprPtr cond = parse_or();
        expect(TokenKind::KwElse, "expected 'else' in conditional expression");
        ExprPtr else_e = parse_expr();
        return std::make_unique<Expr>(loc, TernaryExpr{std::move(lhs), std::move(cond), std::move(else_e)});
    }
    return lhs;
}

ExprPtr Parser::parse_or() {
    ExprPtr lhs = parse_and();
    while (match(TokenKind::KwOr)) {
        SourceLoc loc = lhs->loc;
        ExprPtr rhs = parse_and();
        lhs = std::make_unique<Expr>(loc, BinaryExpr{BinOp::Or, std::move(lhs), std::move(rhs), ""});
    }
    return lhs;
}

ExprPtr Parser::parse_and() {
    ExprPtr lhs = parse_not();
    while (match(TokenKind::KwAnd)) {
        SourceLoc loc = lhs->loc;
        ExprPtr rhs = parse_not();
        lhs = std::make_unique<Expr>(loc, BinaryExpr{BinOp::And, std::move(lhs), std::move(rhs), ""});
    }
    return lhs;
}

ExprPtr Parser::parse_not() {
    if (check(TokenKind::KwNot)) {
        SourceLoc loc = advance().loc;
        ExprPtr operand = parse_not();
        return std::make_unique<Expr>(loc, UnaryExpr{UnaryOp::Not, std::move(operand)});
    }
    return parse_comparison();
}

ExprPtr Parser::parse_comparison() {
    ExprPtr lhs = parse_bitor();
    while (true) {
        BinOp op;
        if (match(TokenKind::EqEq)) op = BinOp::Eq;
        else if (match(TokenKind::BangEq)) op = BinOp::Neq;
        else if (match(TokenKind::Less)) op = BinOp::Lt;
        else if (match(TokenKind::LessEq)) op = BinOp::Le;
        else if (match(TokenKind::Greater)) op = BinOp::Gt;
        else if (match(TokenKind::GreaterEq)) op = BinOp::Ge;
        else if (match(TokenKind::KwIn)) op = BinOp::In;
        else if (check(TokenKind::KwNot) && peek(1).kind == TokenKind::KwIn) {
            advance();
            advance();
            op = BinOp::NotIn;
        }
        else if (check(TokenKind::KwIs)) {
            advance();
            if (match(TokenKind::KwNot)) {
                op = BinOp::Neq;
            } else {
                op = BinOp::Eq;
            }
        }
        else break;

        SourceLoc loc = lhs->loc;
        ExprPtr rhs = parse_bitor();
        lhs = std::make_unique<Expr>(loc, BinaryExpr{op, std::move(lhs), std::move(rhs), ""});
    }
    return lhs;
}

ExprPtr Parser::parse_bitor() {
    ExprPtr lhs = parse_bitxor();
    while (check(TokenKind::Pipe)) {
        SourceLoc loc = advance().loc;
        ExprPtr rhs = parse_bitxor();
        lhs = std::make_unique<Expr>(loc, BinaryExpr{BinOp::BitOr, std::move(lhs), std::move(rhs), ""});
    }
    return lhs;
}

ExprPtr Parser::parse_bitxor() {
    ExprPtr lhs = parse_bitand();
    while (check(TokenKind::Caret)) {
        SourceLoc loc = advance().loc;
        ExprPtr rhs = parse_bitand();
        lhs = std::make_unique<Expr>(loc, BinaryExpr{BinOp::BitXor, std::move(lhs), std::move(rhs), ""});
    }
    return lhs;
}

ExprPtr Parser::parse_bitand() {
    ExprPtr lhs = parse_shift();
    while (check(TokenKind::Amp)) {
        SourceLoc loc = advance().loc;
        ExprPtr rhs = parse_shift();
        lhs = std::make_unique<Expr>(loc, BinaryExpr{BinOp::BitAnd, std::move(lhs), std::move(rhs), ""});
    }
    return lhs;
}

ExprPtr Parser::parse_shift() {
    ExprPtr lhs = parse_additive();
    while (check(TokenKind::ShiftLeft) || check(TokenKind::ShiftRight)) {
        Token tok = advance();
        BinOp op = (tok.kind == TokenKind::ShiftLeft) ? BinOp::Shl : BinOp::Shr;
        ExprPtr rhs = parse_additive();
        lhs = std::make_unique<Expr>(tok.loc, BinaryExpr{op, std::move(lhs), std::move(rhs), ""});
    }
    return lhs;
}

ExprPtr Parser::parse_additive() {
    ExprPtr lhs = parse_multiplicative();
    while (true) {
        BinOp op;
        if (match(TokenKind::Plus)) op = BinOp::Add;
        else if (match(TokenKind::Minus)) op = BinOp::Sub;
        else break;

        SourceLoc loc = lhs->loc;
        ExprPtr rhs = parse_multiplicative();
        lhs = std::make_unique<Expr>(loc, BinaryExpr{op, std::move(lhs), std::move(rhs), ""});
    }
    return lhs;
}

ExprPtr Parser::parse_multiplicative() {
    ExprPtr lhs = parse_unary();
    while (true) {
        BinOp op;
        if (match(TokenKind::Star)) op = BinOp::Mul;
        else if (match(TokenKind::Slash)) op = BinOp::Div;
        else if (match(TokenKind::SlashSlash)) op = BinOp::FloorDiv;
        else if (match(TokenKind::Percent)) op = BinOp::Mod;
        else break;

        SourceLoc loc = lhs->loc;
        ExprPtr rhs = parse_unary();
        lhs = std::make_unique<Expr>(loc, BinaryExpr{op, std::move(lhs), std::move(rhs), ""});
    }
    return lhs;
}

ExprPtr Parser::parse_unary() {
    if (check(TokenKind::Minus)) {
        SourceLoc loc = advance().loc;
        ExprPtr operand = parse_unary();
        return std::make_unique<Expr>(loc, UnaryExpr{UnaryOp::Neg, std::move(operand)});
    }
    if (check(TokenKind::Plus)) {
        SourceLoc loc = advance().loc;
        ExprPtr operand = parse_unary();
        return std::make_unique<Expr>(loc, UnaryExpr{UnaryOp::Pos, std::move(operand)});
    }
    if (check(TokenKind::Tilde)) {
        SourceLoc loc = advance().loc;
        ExprPtr operand = parse_unary();
        return std::make_unique<Expr>(loc, UnaryExpr{UnaryOp::BitNot, std::move(operand)});
    }
    return parse_power();
}

ExprPtr Parser::parse_power() {
    ExprPtr lhs = parse_postfix();
    if (match(TokenKind::StarStar)) {
        SourceLoc loc = lhs->loc;
        ExprPtr rhs = parse_unary(); // right-associative, binds tighter than unary on rhs: 2 ** -3
        return std::make_unique<Expr>(loc, BinaryExpr{BinOp::Pow, std::move(lhs), std::move(rhs), ""});
    }
    return lhs;
}

ExprPtr Parser::parse_postfix() {
    ExprPtr expr = parse_primary();
    while (true) {
        if (at_implicit_newline() && (check(TokenKind::LParen) || check(TokenKind::LBracket))) {
            break;
        }
        if (match(TokenKind::LParen)) {
            SourceLoc loc = expr->loc;
            std::vector<ExprPtr> args;
            std::vector<std::pair<std::string, ExprPtr>> kwargs;
            if (!check(TokenKind::RParen)) {
                while (true) {
                    if (check(TokenKind::Ident) && peek(1).kind == TokenKind::Equal) {
                        Token kw = advance();
                        advance(); // '='
                        ExprPtr val = parse_expr();
                        kwargs.emplace_back(kw.text, std::move(val));
                    } else {
                        if (!kwargs.empty()) {
                            throw CompileError(peek().loc, "positional argument follows keyword argument");
                        }
                        args.push_back(parse_expr());
                    }
                    if (!match(TokenKind::Comma)) break;
                    if (check(TokenKind::RParen)) break;
                }
            }
            expect(TokenKind::RParen, "expected ')' after call arguments");
            CallExpr call;
            if (auto* m_opt = std::get_if<MemberExpr>(&expr->node)) {
                if (m_opt->is_optional_chain) call.is_optional_chain = true;
            }
            call.callee = std::move(expr);
            call.args = std::move(args);
            call.kwargs = std::move(kwargs);
            expr = std::make_unique<Expr>(loc, std::move(call));
        } else if (match(TokenKind::LBracket)) {
            SourceLoc loc = expr->loc;
            // Try explicit generic call syntax: Ident[T0, T1](...)
            if (std::holds_alternative<VarExpr>(expr->node) || std::holds_alternative<MemberExpr>(expr->node)) {
                size_t saved_pos = pos_;
                try {
                    std::vector<TypeAnnot> targs;
                    if (!check(TokenKind::RBracket)) {
                        while (true) {
                            targs.push_back(parse_type_annot());
                            if (!match(TokenKind::Comma)) break;
                        }
                    }
                    if (!targs.empty() && match(TokenKind::RBracket)) {
                        if (match(TokenKind::LParen)) {
                            std::vector<ExprPtr> args;
                            std::vector<std::pair<std::string, ExprPtr>> kwargs;
                            if (!check(TokenKind::RParen)) {
                                while (true) {
                                    if (check(TokenKind::Ident) && peek(1).kind == TokenKind::Equal) {
                                        Token kw = advance();
                                        advance(); // '='
                                        ExprPtr val = parse_expr();
                                        kwargs.emplace_back(kw.text, std::move(val));
                                    } else {
                                        if (!kwargs.empty()) {
                                            throw CompileError(peek().loc, "positional argument follows keyword argument");
                                        }
                                        args.push_back(parse_expr());
                                    }
                                    if (!match(TokenKind::Comma)) break;
                                    if (check(TokenKind::RParen)) break;
                                }
                            }
                            expect(TokenKind::RParen, "expected ')' after call arguments");
                            CallExpr call;
                            call.callee = std::move(expr);
                            call.type_args = std::move(targs);
                            call.args = std::move(args);
                            call.kwargs = std::move(kwargs);
                            expr = std::make_unique<Expr>(loc, std::move(call));
                            continue;
                        } else if (check(TokenKind::Dot)) {
                            auto is_unambiguous_type_args = [&]() {
                                if (targs.size() >= 2) return true;
                                const auto& ta = targs[0];
                                if (ta.is_func) return true;
                                if (!ta.module_qualifier.empty() || !ta.type_args.empty() || ta.array_size >= 0) return false;
                                return ta.name == "int" || ta.name == "float" || ta.name == "bool" || ta.name == "str" ||
                                       ta.name == "bytes" || ta.name == "ptr" || ta.name == "void" || ta.name == "None" ||
                                       ta.name == "i8" || ta.name == "u8" || ta.name == "i16" || ta.name == "u16" ||
                                       ta.name == "i32" || ta.name == "u32" || ta.name == "i64" || ta.name == "u64" ||
                                       ta.name == "f32" || ta.name == "f64";
                            };
                            if (is_unambiguous_type_args()) {
                                advance(); // '.'
                                Token member = expect(TokenKind::Ident, "expected variant name after '.'");
                                MemberExpr mem;
                                mem.object = std::move(expr);
                                mem.member = member.text;
                                mem.type_args = std::move(targs);
                                expr = std::make_unique<Expr>(loc, std::move(mem));
                                continue;
                            }
                        }
                    }
                } catch (const CompileError&) {
                    // Not a generic call; rewind and parse as index/slice
                }
                pos_ = saved_pos;
            }
            ExprPtr start;
            ExprPtr stop;
            ExprPtr step;
            bool is_slice = false;

            if (match(TokenKind::Colon)) {
                is_slice = true;
            } else {
                start = parse_expr();
                if (match(TokenKind::Colon)) {
                    is_slice = true;
                }
            }

            if (is_slice) {
                if (!check(TokenKind::Colon) && !check(TokenKind::RBracket)) {
                    stop = parse_expr();
                }
                if (match(TokenKind::Colon)) {
                    if (!check(TokenKind::RBracket)) {
                        step = parse_expr();
                    }
                }
                expect(TokenKind::RBracket, "expected ']' to close slice expression");
                SliceExpr sl;
                sl.object = std::move(expr);
                sl.start = std::move(start);
                sl.stop = std::move(stop);
                sl.step = std::move(step);
                expr = std::make_unique<Expr>(loc, std::move(sl));
            } else {
                if (match(TokenKind::Comma)) {
                    std::vector<ExprPtr> elems;
                    elems.push_back(std::move(start));
                    while (!check(TokenKind::RBracket)) {
                        elems.push_back(parse_expr());
                        if (!match(TokenKind::Comma)) break;
                    }
                    start = std::make_unique<Expr>(loc, TupleLitExpr{std::move(elems)});
                }
                expect(TokenKind::RBracket, "expected ']' after index expression");
                expr = std::make_unique<Expr>(loc, IndexExpr{std::move(expr), std::move(start)});
            }
        } else if (match(TokenKind::Dot) || check(TokenKind::QuestionDot)) {
            bool is_opt_chain = false;
            if (check(TokenKind::QuestionDot)) {
                advance();
                is_opt_chain = true;
            }
            SourceLoc loc = expr->loc;
            Token member = expect(TokenKind::Ident, is_opt_chain ? "expected attribute or method name after '?.'" : "expected attribute or method name after '.'");
            MemberExpr mem;
            mem.object = std::move(expr);
            mem.member = member.text;
            mem.is_optional_chain = is_opt_chain;
            expr = std::make_unique<Expr>(loc, std::move(mem));
        } else if (match(TokenKind::Question)) {
            SourceLoc loc = expr->loc;
            TryExpr te;
            te.operand = std::move(expr);
            expr = std::make_unique<Expr>(loc, std::move(te));
        } else {
            break;
        }
    }
    return expr;
}

ExprPtr Parser::parse_primary() {
    const Token& tok = peek();
    if (match(TokenKind::IntLit)) {
        return std::make_unique<Expr>(tok.loc, IntLitExpr{tok.int_val});
    }
    if (match(TokenKind::FloatLit)) {
        return std::make_unique<Expr>(tok.loc, FloatLitExpr{tok.float_val});
    }
    if (match(TokenKind::StringLit)) {
        return std::make_unique<Expr>(tok.loc, StringLitExpr{tok.text});
    }
    if (match(TokenKind::BytesLit)) {
        return std::make_unique<Expr>(tok.loc, BytesLitExpr{tok.text});
    }
    if (match(TokenKind::FStringLit)) {
        return parse_fstring(tok);
    }
    if (match(TokenKind::KwTrue)) {
        return std::make_unique<Expr>(tok.loc, BoolLitExpr{true});
    }
    if (match(TokenKind::KwFalse)) {
        return std::make_unique<Expr>(tok.loc, BoolLitExpr{false});
    }
    if (match(TokenKind::KwNone)) {
        return std::make_unique<Expr>(tok.loc, NoneLitExpr{});
    }
    if (check(TokenKind::KwMatch)) {
        return parse_match_expr();
    }
    if (check(TokenKind::KwFn)) {
        return parse_fn_expr();
    }
    if (check(TokenKind::KwLambda)) {
        return parse_lambda_expr();
    }
    if (match(TokenKind::Ident)) {
        VarExpr ve; ve.name = tok.text;
        return std::make_unique<Expr>(tok.loc, std::move(ve));
    }
    if (match(TokenKind::LParen)) {
        SourceLoc loc = tok.loc;
        ExprPtr first = parse_expr();
        if (match(TokenKind::Comma)) {
            std::vector<ExprPtr> elems;
            elems.push_back(std::move(first));
            if (!check(TokenKind::RParen)) {
                while (true) {
                    elems.push_back(parse_expr());
                    if (!match(TokenKind::Comma)) break;
                    if (check(TokenKind::RParen)) break;
                }
            }
            expect(TokenKind::RParen, "expected ')' to close tuple literal");
            return std::make_unique<Expr>(loc, TupleLitExpr{std::move(elems)});
        }
        expect(TokenKind::RParen, "expected ')' after parenthesized expression");
        return first;
    }
    if (match(TokenKind::LBracket)) {
        SourceLoc loc = tok.loc;
        std::vector<ExprPtr> elems;
        if (!check(TokenKind::RBracket)) {
            ExprPtr first = parse_expr();
            if (match(TokenKind::KwFor)) {
                ListCompExpr comp;
                comp.elem_expr = std::move(first);
                bool has_paren = match(TokenKind::LParen);
                while (true) {
                    Token vt = expect(TokenKind::Ident, "expected loop variable in list comprehension");
                    comp.var_names.push_back(vt.text);
                    if (!match(TokenKind::Comma)) break;
                    if (has_paren && check(TokenKind::RParen)) break;
                }
                if (has_paren) expect(TokenKind::RParen, "expected ')' after comprehension variables");
                expect(TokenKind::KwIn, "expected 'in' in list comprehension");
                comp.iterable = parse_or();
                if (match(TokenKind::KwIf)) {
                    comp.filter_cond = parse_expr();
                }
                expect(TokenKind::RBracket, "expected ']' to close list comprehension");
                return std::make_unique<Expr>(loc, std::move(comp));
            }
            elems.push_back(std::move(first));
            while (match(TokenKind::Comma)) {
                if (check(TokenKind::RBracket)) break;
                elems.push_back(parse_expr());
            }
        }
        expect(TokenKind::RBracket, "expected ']' to close list literal");
        return std::make_unique<Expr>(loc, ListLitExpr{std::move(elems)});
    }
    if (match(TokenKind::LBrace)) {
        SourceLoc loc = tok.loc;
        std::vector<std::pair<ExprPtr, ExprPtr>> entries;
        if (!check(TokenKind::RBrace)) {
            ExprPtr k0 = parse_expr();
            expect(TokenKind::Colon, "expected ':' after dictionary key");
            ExprPtr v0 = parse_expr();
            if (match(TokenKind::KwFor)) {
                DictCompExpr comp;
                comp.key_expr = std::move(k0);
                comp.val_expr = std::move(v0);
                bool has_paren = match(TokenKind::LParen);
                while (true) {
                    Token vt = expect(TokenKind::Ident, "expected loop variable in dict comprehension");
                    comp.var_names.push_back(vt.text);
                    if (!match(TokenKind::Comma)) break;
                    if (has_paren && check(TokenKind::RParen)) break;
                }
                if (has_paren) expect(TokenKind::RParen, "expected ')' after comprehension variables");
                expect(TokenKind::KwIn, "expected 'in' in dict comprehension");
                comp.iterable = parse_or();
                if (match(TokenKind::KwIf)) {
                    comp.filter_cond = parse_expr();
                }
                expect(TokenKind::RBrace, "expected '}' to close dict comprehension");
                return std::make_unique<Expr>(loc, std::move(comp));
            }
            entries.emplace_back(std::move(k0), std::move(v0));
            while (match(TokenKind::Comma)) {
                if (check(TokenKind::RBrace)) break;
                ExprPtr k = parse_expr();
                expect(TokenKind::Colon, "expected ':' after dictionary key");
                ExprPtr v = parse_expr();
                entries.emplace_back(std::move(k), std::move(v));
            }
        }
        expect(TokenKind::RBrace, "expected '}' to close dictionary literal");
        return std::make_unique<Expr>(loc, DictLitExpr{std::move(entries)});
    }

    throw CompileError(tok.loc, std::string("unexpected token in expression: ") + token_kind_name(tok.kind));
}

ExprPtr Parser::parse_fn_expr() {
    SourceLoc loc = expect(TokenKind::KwFn, "expected 'fn'").loc;
    expect(TokenKind::LParen, "expected '(' after 'fn'");
    std::vector<Param> params;
    if (!check(TokenKind::RParen)) {
        while (true) {
            Token ptok = expect(TokenKind::Ident, "expected parameter name in 'fn'");
            std::optional<TypeAnnot> pannot;
            if (match(TokenKind::Colon)) {
                pannot = parse_type_annot();
            }
            params.push_back(Param{ptok.loc, ptok.text, std::move(pannot), nullptr});
            if (!match(TokenKind::Comma)) break;
            if (check(TokenKind::RParen)) break;
        }
    }
    expect(TokenKind::RParen, "expected ')' after 'fn' parameters");
    std::optional<TypeAnnot> ret_annot;
    if (match(TokenKind::Arrow)) {
        ret_annot = parse_type_annot();
    }

    LambdaExpr lam;
    lam.params = std::move(params);
    lam.return_annot = std::move(ret_annot);

    if (match(TokenKind::FatArrow)) {
        lam.is_expr_body = true;
        lam.expr_body = parse_expr();
        return std::make_unique<Expr>(loc, std::move(lam));
    }
    if (check(TokenKind::Colon)) {
        throw CompileError(peek().loc, "NewPy 'fn' blocks do not use ':' (use '=>' for single-expression lambdas or omit ':' and close with 'end')");
    }
    skip_separators();
    lam.is_expr_body = false;
    struct EmbeddedBlockGuard {
        int& depth;
        explicit EmbeddedBlockGuard(int& d) : depth(d) { ++depth; }
        ~EmbeddedBlockGuard() { --depth; }
    } block_guard(embedded_block_depth_);
    lam.block_body = parse_block({TokenKind::KwEnd});
    expect(TokenKind::KwEnd, "expected 'end' to close 'fn' block");
    return std::make_unique<Expr>(loc, std::move(lam));
}

ExprPtr Parser::parse_lambda_expr() {
    SourceLoc loc = expect(TokenKind::KwLambda, "expected 'lambda'").loc;
    std::vector<Param> params;

    auto parse_lambda_param = [&]() {
        Token ptok = expect(TokenKind::Ident, "expected parameter name in 'lambda'");
        std::optional<TypeAnnot> pannot;
        if (match(TokenKind::Colon)) {
            if (!check(TokenKind::Ident) && !check(TokenKind::LParen) && !check(TokenKind::KwNone)) {
                throw CompileError(peek().loc, "expected '=>' in lambda expression (NewPy uses '=>' instead of ':')");
            }
            pannot = parse_type_annot();
        }
        params.push_back(Param{ptok.loc, ptok.text, std::move(pannot), nullptr});
    };

    if (match(TokenKind::LParen)) {
        if (!check(TokenKind::RParen)) {
            while (true) {
                parse_lambda_param();
                if (!match(TokenKind::Comma)) break;
                if (check(TokenKind::RParen)) break;
            }
        }
        expect(TokenKind::RParen, "expected ')' after lambda parameters");
    } else if (!check(TokenKind::FatArrow)) {
        while (true) {
            parse_lambda_param();
            if (!match(TokenKind::Comma)) break;
        }
    }

    expect(TokenKind::FatArrow, "expected '=>' in lambda expression (NewPy uses '=>' instead of ':')");
    LambdaExpr lam;
    lam.params = std::move(params);
    lam.is_expr_body = true;
    lam.expr_body = parse_expr();
    return std::make_unique<Expr>(loc, std::move(lam));
}

ExprPtr Parser::parse_fstring(const Token& tok) {
    const std::string& raw = tok.text;
    std::vector<ExprPtr> parts;
    std::string lit;
    size_t i = 0;

    auto flush_lit = [&]() {
        if (!lit.empty()) {
            parts.push_back(std::make_unique<Expr>(tok.loc, StringLitExpr{std::move(lit)}));
            lit.clear();
        }
    };

    while (i < raw.size()) {
        char c = raw[i];
        if (c == '\\') {
            if (i + 1 >= raw.size()) {
                throw CompileError(tok.loc, "unterminated escape sequence in f-string");
            }
            char esc = raw[i + 1];
            i += 2;
            switch (esc) {
                case 'n': lit.push_back('\n'); break;
                case 't': lit.push_back('\t'); break;
                case 'r': lit.push_back('\r'); break;
                case '\\': lit.push_back('\\'); break;
                case '"': lit.push_back('"'); break;
                case '\'': lit.push_back('\''); break;
                case '0': lit.push_back('\0'); break;
                default:
                    throw CompileError(tok.loc, std::string("unknown escape sequence '\\") + esc + "' in f-string");
            }
            continue;
        }

        if (c == '}') {
            if (i + 1 < raw.size() && raw[i + 1] == '}') {
                lit.push_back('}');
                i += 2;
                continue;
            }
            throw CompileError(tok.loc, "single '}' is not allowed in f-string (use '}}' for a literal brace)");
        }

        if (c == '{') {
            if (i + 1 < raw.size() && raw[i + 1] == '{') {
                lit.push_back('{');
                i += 2;
                continue;
            }
            flush_lit();
            ++i; // skip '{'
            size_t expr_start = i;
            int depth = 1;
            char inner_quote = '\0';

            while (i < raw.size() && depth > 0) {
                char ec = raw[i];
                if (inner_quote != '\0') {
                    if (ec == '\\') {
                        i += 2;
                        continue;
                    }
                    if (ec == inner_quote) inner_quote = '\0';
                    ++i;
                } else {
                    if (ec == '\'' || ec == '"') {
                        inner_quote = ec;
                    } else if (ec == '{') {
                        depth++;
                    } else if (ec == '}') {
                        depth--;
                        if (depth == 0) break;
                    }
                    ++i;
                }
            }

            if (depth != 0) {
                throw CompileError(tok.loc, "unclosed '{' in f-string");
            }

            std::string expr_src = raw.substr(expr_start, i - expr_start);
            ++i; // skip closing '}'

            bool all_ws = true;
            for (unsigned char wc : expr_src) {
                if (!std::isspace(wc)) {
                    all_ws = false;
                    break;
                }
            }
            if (all_ws) {
                throw CompileError(tok.loc, "empty expression '{}' in f-string");
            }

            // Check for top-level format specifier `expr:spec`
            std::string fmt_spec;
            {
                int pdepth = 0, bdepth = 0, cdepth = 0;
                char q = '\0';
                size_t colon_pos = std::string::npos;
                for (size_t k = 0; k < expr_src.size(); ++k) {
                    char ch = expr_src[k];
                    if (q != '\0') {
                        if (ch == '\\') { ++k; continue; }
                        if (ch == q) q = '\0';
                    } else {
                        if (ch == '\'' || ch == '"') q = ch;
                        else if (ch == '(') pdepth++;
                        else if (ch == ')') pdepth--;
                        else if (ch == '[') bdepth++;
                        else if (ch == ']') bdepth--;
                        else if (ch == '{') cdepth++;
                        else if (ch == '}') cdepth--;
                        else if (ch == ':' && pdepth == 0 && bdepth == 0 && cdepth == 0) {
                            colon_pos = k;
                            break;
                        }
                    }
                }
                if (colon_pos != std::string::npos) {
                    fmt_spec = expr_src.substr(colon_pos + 1);
                    expr_src = expr_src.substr(0, colon_pos);
                }
            }

            Lexer sub_lexer(expr_src, tok.loc.file, tok.loc.line, tok.loc.col);
            auto sub_tokens = sub_lexer.tokenize();
            Parser sub_parser(std::move(sub_tokens));
            ExprPtr sub_expr = sub_parser.parse_expr();
            sub_parser.skip_separators();
            if (!sub_parser.check(TokenKind::Eof)) {
                throw CompileError(tok.loc, "unexpected trailing tokens in f-string expression");
            }
            if (!fmt_spec.empty()) {
                CallExpr fcall;
                VarExpr fve; fve.name = "__fmt";
                fcall.callee = std::make_unique<Expr>(tok.loc, std::move(fve));
                fcall.args.push_back(std::move(sub_expr));
                fcall.args.push_back(std::make_unique<Expr>(tok.loc, StringLitExpr{fmt_spec}));
                sub_expr = std::make_unique<Expr>(tok.loc, std::move(fcall));
            }
            parts.push_back(std::move(sub_expr));
            continue;
        }

        lit.push_back(c);
        ++i;
    }

    flush_lit();
    if (parts.empty()) {
        parts.push_back(std::make_unique<Expr>(tok.loc, StringLitExpr{""}));
    }
    return std::make_unique<Expr>(tok.loc, FStringExpr{std::move(parts)});
}

// =========================================================================
// Deep-clone utilities (for function monomorphization)
// =========================================================================

ExprPtr clone_expr(const Expr& e) {
    return std::visit([&](const auto& n) -> ExprPtr {
        using T = std::decay_t<decltype(n)>;
        if constexpr (std::is_same_v<T, IntLitExpr> ||
                      std::is_same_v<T, FloatLitExpr> ||
                      std::is_same_v<T, BoolLitExpr> ||
                      std::is_same_v<T, StringLitExpr> ||
                      std::is_same_v<T, BytesLitExpr> ||
                      std::is_same_v<T, NoneLitExpr> ||
                      std::is_same_v<T, VarExpr>) {
            return std::make_unique<Expr>(e.loc, n);
        } else if constexpr (std::is_same_v<T, ListLitExpr>) {
            ListLitExpr out;
            for (const auto& el : n.elements) out.elements.push_back(clone_expr(*el));
            return std::make_unique<Expr>(e.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, TupleLitExpr>) {
            TupleLitExpr out;
            for (const auto& el : n.elements) out.elements.push_back(clone_expr(*el));
            return std::make_unique<Expr>(e.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, DictLitExpr>) {
            DictLitExpr out;
            for (const auto& [k, v] : n.entries) {
                out.entries.emplace_back(clone_expr(*k), clone_expr(*v));
            }
            return std::make_unique<Expr>(e.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, ListCompExpr>) {
            ListCompExpr out;
            out.elem_expr = clone_expr(*n.elem_expr);
            out.var_names = n.var_names;
            out.iterable = clone_expr(*n.iterable);
            out.filter_cond = n.filter_cond ? clone_expr(*n.filter_cond) : nullptr;
            return std::make_unique<Expr>(e.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, DictCompExpr>) {
            DictCompExpr out;
            out.key_expr = clone_expr(*n.key_expr);
            out.val_expr = clone_expr(*n.val_expr);
            out.var_names = n.var_names;
            out.iterable = clone_expr(*n.iterable);
            out.filter_cond = n.filter_cond ? clone_expr(*n.filter_cond) : nullptr;
            return std::make_unique<Expr>(e.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, FStringExpr>) {
            FStringExpr out;
            for (const auto& p : n.parts) out.parts.push_back(clone_expr(*p));
            return std::make_unique<Expr>(e.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, UnaryExpr>) {
            return std::make_unique<Expr>(e.loc, UnaryExpr{n.op, clone_expr(*n.operand)});
        } else if constexpr (std::is_same_v<T, BinaryExpr>) {
            return std::make_unique<Expr>(e.loc, BinaryExpr{n.op, clone_expr(*n.lhs), clone_expr(*n.rhs), n.dunder_symbol, n.dunder_swap_args});
        } else if constexpr (std::is_same_v<T, TernaryExpr>) {
            return std::make_unique<Expr>(e.loc, TernaryExpr{clone_expr(*n.then_expr), clone_expr(*n.cond), clone_expr(*n.else_expr)});
        } else if constexpr (std::is_same_v<T, CallExpr>) {
            CallExpr out;
            out.callee = clone_expr(*n.callee);
            out.type_args = n.type_args;
            out.is_optional_chain = n.is_optional_chain;
            for (const auto& a : n.args) out.args.push_back(a ? clone_expr(*a) : nullptr);
            for (const auto& [kw, v] : n.kwargs) out.kwargs.emplace_back(kw, clone_expr(*v));
            return std::make_unique<Expr>(e.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, IndexExpr>) {
            return std::make_unique<Expr>(e.loc, IndexExpr{clone_expr(*n.object), clone_expr(*n.index)});
        } else if constexpr (std::is_same_v<T, SliceExpr>) {
            SliceExpr out;
            out.object = clone_expr(*n.object);
            out.start = n.start ? clone_expr(*n.start) : nullptr;
            out.stop = n.stop ? clone_expr(*n.stop) : nullptr;
            out.step = n.step ? clone_expr(*n.step) : nullptr;
            return std::make_unique<Expr>(e.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, MemberExpr>) {
            MemberExpr out;
            out.object = clone_expr(*n.object);
            out.member = n.member;
            out.type_args = n.type_args;
            out.is_optional_chain = n.is_optional_chain;
            return std::make_unique<Expr>(e.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, MatchExpr>) {
            MatchExpr me;
            me.subject = clone_expr(*n.subject);
            for (const auto& arm : n.arms) {
                MatchExprArm carm;
                carm.loc = arm.loc;
                carm.pattern = arm.pattern;
                carm.alt_patterns = arm.alt_patterns;
                carm.guard = arm.guard ? clone_expr(*arm.guard) : nullptr;
                carm.value = clone_expr(*arm.value);
                me.arms.push_back(std::move(carm));
            }
            return std::make_unique<Expr>(e.loc, std::move(me));
        } else if constexpr (std::is_same_v<T, TryExpr>) {
            TryExpr out;
            out.operand = clone_expr(*n.operand);
            out.is_optional = n.is_optional;
            out.src_enum_name = n.src_enum_name;
            out.src_ok_tag = n.src_ok_tag;
            out.src_err_tag = n.src_err_tag;
            out.err_payload_type = n.err_payload_type;
            out.ret_enum_name = n.ret_enum_name;
            out.ret_err_tag = n.ret_err_tag;
            return std::make_unique<Expr>(e.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, LambdaExpr>) {
            LambdaExpr out;
            out.params = n.params;
            out.return_annot = n.return_annot;
            out.expr_body = n.expr_body ? clone_expr(*n.expr_body) : nullptr;
            out.block_body = clone_stmts(n.block_body);
            out.is_expr_body = n.is_expr_body;
            return std::make_unique<Expr>(e.loc, std::move(out));
        }
    }, e.node);
}

std::vector<StmtPtr> clone_stmts(const std::vector<StmtPtr>& stmts) {
    std::vector<StmtPtr> out;
    out.reserve(stmts.size());
    for (const auto& s : stmts) out.push_back(clone_stmt(*s));
    return out;
}

StmtPtr clone_stmt(const Stmt& s) {
    return std::visit([&](const auto& n) -> StmtPtr {
        using T = std::decay_t<decltype(n)>;
        if constexpr (std::is_same_v<T, ExprStmt>) {
            return std::make_unique<Stmt>(s.loc, ExprStmt{clone_expr(*n.expr)});
        } else if constexpr (std::is_same_v<T, AssignStmt>) {
            AssignStmt out;
            out.target = clone_expr(*n.target);
            out.type_annot = n.type_annot;
            out.aug_op = n.aug_op;
            out.is_const = n.is_const;
            out.value = clone_expr(*n.value);
            return std::make_unique<Stmt>(s.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, UnpackAssignStmt>) {
            UnpackAssignStmt out;
            for (const auto& t : n.targets) out.targets.push_back(clone_expr(*t));
            out.value = clone_expr(*n.value);
            return std::make_unique<Stmt>(s.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, ReturnStmt>) {
            return std::make_unique<Stmt>(s.loc, ReturnStmt{n.value ? clone_expr(*n.value) : nullptr});
        } else if constexpr (std::is_same_v<T, BreakStmt> ||
                             std::is_same_v<T, ContinueStmt> ||
                             std::is_same_v<T, PassStmt>) {
            return std::make_unique<Stmt>(s.loc, n);
        } else if constexpr (std::is_same_v<T, IfStmt>) {
            IfStmt out;
            out.cond = clone_expr(*n.cond);
            out.then_body = clone_stmts(n.then_body);
            for (const auto& br : n.elif_branches) {
                ElifBranch cbr;
                cbr.loc = br.loc;
                cbr.cond = clone_expr(*br.cond);
                cbr.body = clone_stmts(br.body);
                out.elif_branches.push_back(std::move(cbr));
            }
            out.else_body = clone_stmts(n.else_body);
            return std::make_unique<Stmt>(s.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, WhileStmt>) {
            return std::make_unique<Stmt>(s.loc, WhileStmt{clone_expr(*n.cond), clone_stmts(n.body)});
        } else if constexpr (std::is_same_v<T, ForStmt>) {
            ForStmt out;
            out.var_names = n.var_names;
            out.iterable = clone_expr(*n.iterable);
            out.body = clone_stmts(n.body);
            return std::make_unique<Stmt>(s.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, FuncDecl>) {
            FuncDecl out;
            out.loc = n.loc;
            out.name = n.name;
            out.params = n.params;
            out.return_annot = n.return_annot;
            out.body = clone_stmts(n.body);
            out.is_method = n.is_method;
            out.is_struct_method = n.is_struct_method;
            out.is_enum_method = n.is_enum_method;
            out.owner_class = n.owner_class;
            out.is_export = n.is_export;
            out.export_name = n.export_name;
            out.cc = n.cc;
            return std::make_unique<Stmt>(s.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, ExternFuncDecl> ||
                             std::is_same_v<T, ExternBlockDecl> ||
                             std::is_same_v<T, ImportStmt> ||
                             std::is_same_v<T, FromImportStmt>) {
            return std::make_unique<Stmt>(s.loc, n);
        } else if constexpr (std::is_same_v<T, ClassDecl>) {
            ClassDecl out;
            out.loc = n.loc;
            out.name = n.name;
            for (const auto& f : n.fields) {
                FieldDecl cf;
                cf.loc = f.loc;
                cf.name = f.name;
                cf.type_annot = f.type_annot;
                cf.default_value = f.default_value ? clone_expr(*f.default_value) : nullptr;
                out.fields.push_back(std::move(cf));
            }
            for (const auto& m : n.methods) {
                FuncDecl cm;
                cm.loc = m.loc;
                cm.name = m.name;
                cm.params = m.params;
                cm.return_annot = m.return_annot;
                cm.body = clone_stmts(m.body);
                cm.is_method = m.is_method;
                cm.owner_class = m.owner_class;
                out.methods.push_back(std::move(cm));
            }
            return std::make_unique<Stmt>(s.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, StructDecl>) {
            StructDecl out;
            out.loc = n.loc;
            out.name = n.name;
            for (const auto& f : n.fields) {
                StructFieldDecl cf;
                cf.loc = f.loc;
                cf.name = f.name;
                cf.type_annot = f.type_annot;
                cf.default_value = f.default_value ? clone_expr(*f.default_value) : nullptr;
                out.fields.push_back(std::move(cf));
            }
            return std::make_unique<Stmt>(s.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, EnumDecl>) {
            return std::make_unique<Stmt>(s.loc, n);
        } else if constexpr (std::is_same_v<T, TypeAliasDecl>) {
            return std::make_unique<Stmt>(s.loc, n);
        } else if constexpr (std::is_same_v<T, ImplDecl>) {
            ImplDecl out;
            out.loc = n.loc;
            out.target_name = n.target_name;
            out.type_params = n.type_params;
            for (const auto& m : n.methods) {
                FuncDecl cm;
                cm.loc = m.loc;
                cm.name = m.name;
                cm.type_params = m.type_params;
                cm.type_bounds = m.type_bounds;
                cm.params = m.params;
                cm.return_annot = m.return_annot;
                cm.body = clone_stmts(m.body);
                cm.is_method = m.is_method;
                cm.is_struct_method = m.is_struct_method;
                cm.is_enum_method = m.is_enum_method;
                cm.owner_class = m.owner_class;
                cm.is_export = m.is_export;
                cm.export_name = m.export_name;
                cm.cc = m.cc;
                out.methods.push_back(std::move(cm));
            }
            return std::make_unique<Stmt>(s.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, MatchStmt>) {
            MatchStmt out;
            out.subject = clone_expr(*n.subject);
            for (const auto& arm : n.arms) {
                MatchArm carm;
                carm.loc = arm.loc;
                carm.pattern = arm.pattern;
                carm.alt_patterns = arm.alt_patterns;
                if (arm.guard) carm.guard = clone_expr(*arm.guard);
                carm.body = clone_stmts(arm.body);
                out.arms.push_back(std::move(carm));
            }
            return std::make_unique<Stmt>(s.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, RaiseStmt>) {
            RaiseStmt out;
            out.expr = n.expr ? clone_expr(*n.expr) : nullptr;
            return std::make_unique<Stmt>(s.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, TryStmt>) {
            TryStmt out;
            out.try_body = clone_stmts(n.try_body);
            out.catch_var = n.catch_var;
            out.catch_body = clone_stmts(n.catch_body);
            out.resolved_catch_local = n.resolved_catch_local;
            return std::make_unique<Stmt>(s.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, GlobalStmt>) {
            GlobalStmt out;
            out.names = n.names;
            return std::make_unique<Stmt>(s.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, DeferStmt>) {
            DeferStmt out;
            out.stmt = n.stmt ? clone_stmt(*n.stmt) : nullptr;
            return std::make_unique<Stmt>(s.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, WithStmt>) {
            WithStmt out;
            out.expr = n.expr ? clone_expr(*n.expr) : nullptr;
            out.var_name = n.var_name;
            out.body = clone_stmts(n.body);
            return std::make_unique<Stmt>(s.loc, std::move(out));
        } else if constexpr (std::is_same_v<T, TraitDecl>) {
            TraitDecl out = n;
            return std::make_unique<Stmt>(s.loc, std::move(out));
        }
    }, s.node);
}

StmtPtr Parser::parse_try_stmt() {
    SourceLoc loc = expect(TokenKind::KwTry, "expected 'try'").loc;
    if (check(TokenKind::Colon)) {
        throw CompileError(peek().loc, "NewPy blocks do not use ':' (omit ':' and close blocks with 'end')");
    }
    skip_separators();

    TryStmt ts;
    ts.try_body = parse_block({TokenKind::KwCatch});
    expect(TokenKind::KwCatch, "expected 'catch' inside 'try' block");
    if (check(TokenKind::Ident)) {
        ts.catch_var = advance().text;
    }
    if (check(TokenKind::Colon)) {
        throw CompileError(peek().loc, "NewPy blocks do not use ':' (omit ':' and close blocks with 'end')");
    }
    skip_separators();

    ts.catch_body = parse_block({TokenKind::KwEnd});
    expect(TokenKind::KwEnd, "expected 'end' to close 'try'/'catch' block");
    expect_stmt_end();
    return std::make_unique<Stmt>(loc, std::move(ts));
}

StmtPtr Parser::parse_raise_stmt() {
    SourceLoc loc = expect(TokenKind::KwRaise, "expected 'raise'").loc;
    ExprPtr msg = parse_expr();
    expect_stmt_end();
    return std::make_unique<Stmt>(loc, RaiseStmt{std::move(msg)});
}

StmtPtr Parser::parse_global_stmt() {
    SourceLoc loc = expect(TokenKind::KwGlobal, "expected 'global'").loc;
    GlobalStmt gs;
    gs.names.push_back(expect(TokenKind::Ident, "expected identifier after 'global'").text);
    while (match(TokenKind::Comma)) {
        gs.names.push_back(expect(TokenKind::Ident, "expected identifier after ',' in 'global'").text);
    }
    expect_stmt_end();
    return std::make_unique<Stmt>(loc, std::move(gs));
}

StmtPtr Parser::parse_defer_stmt() {
    SourceLoc loc = expect(TokenKind::KwDefer, "expected 'defer'").loc;
    StmtPtr inner = parse_stmt();
    return std::make_unique<Stmt>(loc, DeferStmt{std::move(inner)});
}

StmtPtr Parser::parse_with_stmt() {
    SourceLoc loc = expect(TokenKind::KwWith, "expected 'with'").loc;
    WithStmt ws;
    ws.expr = parse_expr();
    if (match(TokenKind::KwAs)) {
        ws.var_name = expect(TokenKind::Ident, "expected identifier after 'as' in 'with'").text;
    } else {
        static int with_tmp_id = 0;
        ws.var_name = "__np_with_" + std::to_string(++with_tmp_id);
    }
    if (check(TokenKind::Colon)) {
        throw CompileError(peek().loc, "NewPy blocks do not use ':' (omit ':' and close blocks with 'end')");
    }
    skip_separators();
    ws.body = parse_block({TokenKind::KwEnd});
    expect(TokenKind::KwEnd, "expected 'end' to close 'with' block");
    expect_stmt_end();
    return std::make_unique<Stmt>(loc, std::move(ws));
}

StmtPtr Parser::parse_trait_decl() {
    SourceLoc loc = expect(TokenKind::KwTrait, "expected 'trait'").loc;
    Token name_tok = expect(TokenKind::Ident, "expected trait name after 'trait'");
    if (check(TokenKind::Colon)) {
        throw CompileError(peek().loc, "NewPy trait headers do not use ':' (close with 'end')");
    }
    skip_separators();
    TraitDecl td;
    td.name = name_tok.text;
    while (!check(TokenKind::KwEnd) && !check(TokenKind::Eof)) {
        if (check(TokenKind::KwPass)) {
            advance();
            expect_stmt_end();
        } else if (check(TokenKind::KwDef)) {
            SourceLoc mloc = advance().loc;
            TraitMethodSig ms;
            ms.loc = mloc;
            ms.name = expect(TokenKind::Ident, "expected method name in 'trait'").text;
            expect(TokenKind::LParen, "expected '(' after trait method name");
            if (!check(TokenKind::RParen)) {
                while (true) {
                    Param p;
                    p.loc = peek().loc;
                    p.name = expect(TokenKind::Ident, "expected parameter name in trait method").text;
                    if (match(TokenKind::Colon)) {
                        p.type_annot = parse_type_annot();
                    }
                    ms.params.push_back(std::move(p));
                    if (!match(TokenKind::Comma)) break;
                }
            }
            expect(TokenKind::RParen, "expected ')' after trait method parameters");
            if (match(TokenKind::Arrow)) {
                ms.return_annot = parse_type_annot();
            }
            expect_stmt_end();
            td.methods.push_back(std::move(ms));
        } else {
            throw CompileError(peek().loc, "expected 'def' method signature or 'end' inside 'trait'");
        }
        skip_separators();
    }
    expect(TokenKind::KwEnd, "expected 'end' to close 'trait'");
    expect_stmt_end();
    return std::make_unique<Stmt>(loc, std::move(td));
}

} // namespace newpy
