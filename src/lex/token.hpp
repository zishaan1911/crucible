#pragma once

#include "common/source_manager.hpp"

#include <cstdint>
#include <string>

namespace cppc {

enum class TokenKind {
    Eof,
    Invalid,

    // Literals & identifiers
    IntLiteral,
    FloatLiteral,
    CharLiteral,
    StringLiteral,
    Identifier,

    // C++ keywords
    KwAuto,
    KwBool,
    KwBreak,
    KwCase,
    KwChar,
    KwClass,
    KwConst,
    KwContinue,
    KwDefault,
    KwDelete,
    KwDo,
    KwDouble,
    KwElse,
    KwEnum,
    KwExtern,
    KwFalse,
    KwFloat,
    KwFor,
    KwIf,
    KwInline,
    KwInt,
    KwLong,
    KwMutable,
    KwNamespace,
    KwNew,
    KwNullptr,
    KwOperator,
    KwOverride,
    KwPrivate,
    KwProtected,
    KwPublic,
    KwReturn,
    KwShort,
    KwSigned,
    KwSizeof,
    KwStatic,
    KwStaticCast,
    KwStruct,
    KwSwitch,
    KwTemplate,
    KwThis,
    KwTrue,
    KwTypedef,
    KwTypename,
    KwUnsigned,
    KwUsing,
    KwVirtual,
    KwVoid,
    KwWhile,

    // Operators & punctuators
    LParen,        // (
    RParen,        // )
    LBrace,        // {
    RBrace,        // }
    LBracket,      // [
    RBracket,      // ]
    Semicolon,     // ;
    Comma,         // ,
    Dot,           // .
    DotStar,       // .*
    Arrow,         // ->
    ArrowStar,     // ->*
    Ellipsis,      // ...
    Colon,         // :
    ColonColon,    // ::
    Question,      // ?
    Tilde,         // ~
    Bang,          // !
    BangEq,        // !=
    Assign,        // =
    EqEq,          // ==
    Plus,          // +
    PlusPlus,      // ++
    PlusEq,        // +=
    Minus,         // -
    MinusMinus,    // --
    MinusEq,       // -=
    Star,          // *
    StarEq,        // *=
    Slash,         // /
    SlashEq,       // /=
    Percent,       // %
    PercentEq,     // %=
    Amp,           // &
    AmpAmp,        // &&
    AmpEq,         // &=
    Pipe,          // |
    PipePipe,      // ||
    PipeEq,        // |=
    Caret,         // ^
    CaretEq,       // ^=
    Less,          // <
    LessEq,        // <=
    LessLess,      // <<
    LessLessEq,    // <<=
    Spaceship,     // <=>
    Greater,       // >
    GreaterEq,     // >=
    GreaterGreater,   // >>
    GreaterGreaterEq, // >>=
    Hash,          // #
    HashHash,      // ##
};

struct Token {
    TokenKind kind = TokenKind::Invalid;
    SourceSpan span{};
    std::string lexeme;
    uint64_t int_value = 0;
    double float_value = 0.0;
    bool has_unsigned_suffix = false;
    bool has_long_suffix = false;
    bool has_long_long_suffix = false;
};

inline const char* token_kind_name(TokenKind k) {
    switch (k) {
        case TokenKind::Eof: return "<eof>";
        case TokenKind::Invalid: return "<invalid>";
        case TokenKind::IntLiteral: return "int literal";
        case TokenKind::FloatLiteral: return "float literal";
        case TokenKind::CharLiteral: return "char literal";
        case TokenKind::StringLiteral: return "string literal";
        case TokenKind::Identifier: return "identifier";
        case TokenKind::KwAuto: return "'auto'";
        case TokenKind::KwBool: return "'bool'";
        case TokenKind::KwBreak: return "'break'";
        case TokenKind::KwCase: return "'case'";
        case TokenKind::KwChar: return "'char'";
        case TokenKind::KwClass: return "'class'";
        case TokenKind::KwConst: return "'const'";
        case TokenKind::KwContinue: return "'continue'";
        case TokenKind::KwDefault: return "'default'";
        case TokenKind::KwDelete: return "'delete'";
        case TokenKind::KwDo: return "'do'";
        case TokenKind::KwDouble: return "'double'";
        case TokenKind::KwElse: return "'else'";
        case TokenKind::KwEnum: return "'enum'";
        case TokenKind::KwExtern: return "'extern'";
        case TokenKind::KwFalse: return "'false'";
        case TokenKind::KwFloat: return "'float'";
        case TokenKind::KwFor: return "'for'";
        case TokenKind::KwIf: return "'if'";
        case TokenKind::KwInline: return "'inline'";
        case TokenKind::KwInt: return "'int'";
        case TokenKind::KwLong: return "'long'";
        case TokenKind::KwMutable: return "'mutable'";
        case TokenKind::KwNamespace: return "'namespace'";
        case TokenKind::KwNew: return "'new'";
        case TokenKind::KwNullptr: return "'nullptr'";
        case TokenKind::KwOperator: return "'operator'";
        case TokenKind::KwOverride: return "'override'";
        case TokenKind::KwPrivate: return "'private'";
        case TokenKind::KwProtected: return "'protected'";
        case TokenKind::KwPublic: return "'public'";
        case TokenKind::KwReturn: return "'return'";
        case TokenKind::KwShort: return "'short'";
        case TokenKind::KwSigned: return "'signed'";
        case TokenKind::KwSizeof: return "'sizeof'";
        case TokenKind::KwStatic: return "'static'";
        case TokenKind::KwStaticCast: return "'static_cast'";
        case TokenKind::KwStruct: return "'struct'";
        case TokenKind::KwSwitch: return "'switch'";
        case TokenKind::KwTemplate: return "'template'";
        case TokenKind::KwThis: return "'this'";
        case TokenKind::KwTrue: return "'true'";
        case TokenKind::KwTypedef: return "'typedef'";
        case TokenKind::KwTypename: return "'typename'";
        case TokenKind::KwUnsigned: return "'unsigned'";
        case TokenKind::KwUsing: return "'using'";
        case TokenKind::KwVirtual: return "'virtual'";
        case TokenKind::KwVoid: return "'void'";
        case TokenKind::KwWhile: return "'while'";
        case TokenKind::LParen: return "'('";
        case TokenKind::RParen: return "')'";
        case TokenKind::LBrace: return "'{'";
        case TokenKind::RBrace: return "'}'";
        case TokenKind::LBracket: return "'['";
        case TokenKind::RBracket: return "']'";
        case TokenKind::Semicolon: return "';'";
        case TokenKind::Comma: return "','";
        case TokenKind::Dot: return "'.'";
        case TokenKind::DotStar: return "'.*'";
        case TokenKind::Arrow: return "'->'";
        case TokenKind::ArrowStar: return "'->*'";
        case TokenKind::Ellipsis: return "'...'";
        case TokenKind::Colon: return "':'";
        case TokenKind::ColonColon: return "'::'";
        case TokenKind::Question: return "'?'";
        case TokenKind::Tilde: return "'~'";
        case TokenKind::Bang: return "'!'";
        case TokenKind::BangEq: return "'!='";
        case TokenKind::Assign: return "'='";
        case TokenKind::EqEq: return "'=='";
        case TokenKind::Plus: return "'+'";
        case TokenKind::PlusPlus: return "'++'";
        case TokenKind::PlusEq: return "'+='";
        case TokenKind::Minus: return "'-'";
        case TokenKind::MinusMinus: return "'--'";
        case TokenKind::MinusEq: return "'-='";
        case TokenKind::Star: return "'*'";
        case TokenKind::StarEq: return "'*='";
        case TokenKind::Slash: return "'/'";
        case TokenKind::SlashEq: return "'/='";
        case TokenKind::Percent: return "'%'";
        case TokenKind::PercentEq: return "'%='";
        case TokenKind::Amp: return "'&'";
        case TokenKind::AmpAmp: return "'&&'";
        case TokenKind::AmpEq: return "'&='";
        case TokenKind::Pipe: return "'|'";
        case TokenKind::PipePipe: return "'||'";
        case TokenKind::PipeEq: return "'|='";
        case TokenKind::Caret: return "'^'";
        case TokenKind::CaretEq: return "'^='";
        case TokenKind::Less: return "'<'";
        case TokenKind::LessEq: return "'<='";
        case TokenKind::LessLess: return "'<<'";
        case TokenKind::LessLessEq: return "'<<='";
        case TokenKind::Spaceship: return "'<=>'";
        case TokenKind::Greater: return "'>'";
        case TokenKind::GreaterEq: return "'>='";
        case TokenKind::GreaterGreater: return "'>>'";
        case TokenKind::GreaterGreaterEq: return "'>>='";
        case TokenKind::Hash: return "'#'";
        case TokenKind::HashHash: return "'##'";
    }
    return "<unknown>";
}

}  // namespace cppc
