#pragma once

#include "common.hpp"
#include <cstdint>
#include <string>

namespace newpy {

enum class TokenKind {
    // End of file & statement separators
    Eof,
    Newline,

    // Literals & Identifiers
    Ident,
    IntLit,
    FloatLit,
    StringLit,
    FStringLit,
    BytesLit,

    // Keywords
    KwDef,
    KwEnd,
    KwIf,
    KwElif,
    KwElse,
    KwWhile,
    KwFor,
    KwIn,
    KwReturn,
    KwBreak,
    KwContinue,
    KwClass,
    KwPass,
    KwAnd,
    KwOr,
    KwNot,
    KwTrue,
    KwFalse,
    KwNone,
    KwExtern,
    KwImport,
    KwFrom,
    KwAs,
    KwEnum,
    KwMatch,
    KwCase,
    KwIs,
    KwFn,
    KwLambda,
    KwExport,
    KwTry,
    KwCatch,
    KwRaise,
    KwStruct,
    KwGlobal,
    KwDefer,
    KwWith,
    KwTrait,
    KwConst,

    // Operators
    Plus,        // +
    Minus,       // -
    Star,        // *
    Slash,       // /
    SlashSlash,  // //
    Percent,     // %
    StarStar,    // **
    Amp,         // &
    Pipe,        // |
    Caret,       // ^
    Tilde,       // ~
    ShiftLeft,   // <<
    ShiftRight,  // >>

    Equal,       // =
    PlusEq,      // +=
    MinusEq,     // -=
    StarEq,      // *=
    SlashEq,     // /=
    PercentEq,   // %=
    AmpEq,       // &=
    PipeEq,      // |=
    CaretEq,     // ^=
    ShiftLeftEq, // <<=
    ShiftRightEq,// >>=

    EqEq,        // ==
    BangEq,      // !=
    Less,        // <
    LessEq,      // <=
    Greater,     // >
    GreaterEq,   // >=

    Arrow,       // ->
    FatArrow,    // =>

    // Delimiters
    LParen,      // (
    RParen,      // )
    LBracket,    // [
    RBracket,    // ]
    LBrace,      // {
    RBrace,      // }
    Comma,       // ,
    Colon,       // :  (only for type annotations & dict literals, NOT blocks!)
    Dot,         // .
    DotDot,      // ..
    DotDotEq,    // ..=
    Semicolon,   // ;
    Question,    // ?
    QuestionQuestion, // ??
    QuestionDot,      // ?.
};

struct Token {
    TokenKind kind = TokenKind::Eof;
    std::string text;
    int64_t int_val = 0;
    double float_val = 0.0;
    SourceLoc loc;
};

inline const char* token_kind_name(TokenKind k) {
    switch (k) {
        case TokenKind::Eof: return "end of file";
        case TokenKind::Newline: return "newline";
        case TokenKind::Ident: return "identifier";
        case TokenKind::IntLit: return "integer literal";
        case TokenKind::FloatLit: return "float literal";
        case TokenKind::StringLit: return "string literal";
        case TokenKind::FStringLit: return "f-string literal";
        case TokenKind::BytesLit: return "bytes literal";
        case TokenKind::KwDef: return "'def'";
        case TokenKind::KwEnd: return "'end'";
        case TokenKind::KwIf: return "'if'";
        case TokenKind::KwElif: return "'elif'";
        case TokenKind::KwElse: return "'else'";
        case TokenKind::KwWhile: return "'while'";
        case TokenKind::KwFor: return "'for'";
        case TokenKind::KwIn: return "'in'";
        case TokenKind::KwReturn: return "'return'";
        case TokenKind::KwBreak: return "'break'";
        case TokenKind::KwContinue: return "'continue'";
        case TokenKind::KwClass: return "'class'";
        case TokenKind::KwPass: return "'pass'";
        case TokenKind::KwAnd: return "'and'";
        case TokenKind::KwOr: return "'or'";
        case TokenKind::KwNot: return "'not'";
        case TokenKind::KwTrue: return "'True'";
        case TokenKind::KwFalse: return "'False'";
        case TokenKind::KwNone: return "'None'";
        case TokenKind::KwExtern: return "'extern'";
        case TokenKind::KwImport: return "'import'";
        case TokenKind::KwFrom: return "'from'";
        case TokenKind::KwAs: return "'as'";
        case TokenKind::KwEnum: return "'enum'";
        case TokenKind::KwMatch: return "'match'";
        case TokenKind::KwCase: return "'case'";
        case TokenKind::KwIs: return "'is'";
        case TokenKind::KwFn: return "'fn'";
        case TokenKind::KwLambda: return "'lambda'";
        case TokenKind::KwExport: return "'export'";
        case TokenKind::KwTry: return "'try'";
        case TokenKind::KwCatch: return "'catch'";
        case TokenKind::KwRaise: return "'raise'";
        case TokenKind::KwStruct: return "'struct'";
        case TokenKind::KwGlobal: return "'global'";
        case TokenKind::KwDefer: return "'defer'";
        case TokenKind::KwWith: return "'with'";
        case TokenKind::KwTrait: return "'trait'";
        case TokenKind::KwConst: return "'const'";
        case TokenKind::Plus: return "'+'";
        case TokenKind::Minus: return "'-'";
        case TokenKind::Star: return "'*'";
        case TokenKind::Slash: return "'/'";
        case TokenKind::SlashSlash: return "'//'";
        case TokenKind::Percent: return "'%'";
        case TokenKind::StarStar: return "'**'";
        case TokenKind::Amp: return "'&'";
        case TokenKind::Pipe: return "'|'";
        case TokenKind::Caret: return "'^'";
        case TokenKind::Tilde: return "'~'";
        case TokenKind::ShiftLeft: return "'<<'";
        case TokenKind::ShiftRight: return "'>>'";
        case TokenKind::Equal: return "'='";
        case TokenKind::PlusEq: return "'+='";
        case TokenKind::MinusEq: return "'-='";
        case TokenKind::StarEq: return "'*='";
        case TokenKind::SlashEq: return "'/='";
        case TokenKind::PercentEq: return "'%='";
        case TokenKind::AmpEq: return "'&='";
        case TokenKind::PipeEq: return "'|='";
        case TokenKind::CaretEq: return "'^='";
        case TokenKind::ShiftLeftEq: return "'<<='";
        case TokenKind::ShiftRightEq: return "'>>='";
        case TokenKind::EqEq: return "'=='";
        case TokenKind::BangEq: return "'!='";
        case TokenKind::Less: return "'<'";
        case TokenKind::LessEq: return "'<='";
        case TokenKind::Greater: return "'>'";
        case TokenKind::GreaterEq: return "'>='";
        case TokenKind::Arrow: return "'->'";
        case TokenKind::FatArrow: return "'=>'";
        case TokenKind::LParen: return "'('";
        case TokenKind::RParen: return "')'";
        case TokenKind::LBracket: return "'['";
        case TokenKind::RBracket: return "']'";
        case TokenKind::LBrace: return "'{'";
        case TokenKind::RBrace: return "'}'";
        case TokenKind::Comma: return "','";
        case TokenKind::Colon: return "':'";
        case TokenKind::Dot: return "'.'";
        case TokenKind::DotDot: return "'..'";
        case TokenKind::DotDotEq: return "'..='";
        case TokenKind::Semicolon: return "';'";
        case TokenKind::Question: return "'?'";
        case TokenKind::QuestionQuestion: return "'?\?'";
        case TokenKind::QuestionDot: return "'?.'";
    }
    return "unknown";
}

} // namespace newpy
