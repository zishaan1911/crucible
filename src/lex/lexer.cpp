#include "lex/lexer.hpp"

#include <cctype>
#include <cstdlib>
#include <unordered_map>

namespace cppc {

namespace {

const std::unordered_map<std::string, TokenKind>& keyword_map() {
    static const std::unordered_map<std::string, TokenKind> kw = {
        {"auto", TokenKind::KwAuto},
        {"bool", TokenKind::KwBool},
        {"break", TokenKind::KwBreak},
        {"case", TokenKind::KwCase},
        {"char", TokenKind::KwChar},
        {"class", TokenKind::KwClass},
        {"const", TokenKind::KwConst},
        {"continue", TokenKind::KwContinue},
        {"default", TokenKind::KwDefault},
        {"delete", TokenKind::KwDelete},
        {"do", TokenKind::KwDo},
        {"double", TokenKind::KwDouble},
        {"else", TokenKind::KwElse},
        {"enum", TokenKind::KwEnum},
        {"extern", TokenKind::KwExtern},
        {"false", TokenKind::KwFalse},
        {"float", TokenKind::KwFloat},
        {"for", TokenKind::KwFor},
        {"if", TokenKind::KwIf},
        {"inline", TokenKind::KwInline},
        {"int", TokenKind::KwInt},
        {"long", TokenKind::KwLong},
        {"mutable", TokenKind::KwMutable},
        {"namespace", TokenKind::KwNamespace},
        {"new", TokenKind::KwNew},
        {"nullptr", TokenKind::KwNullptr},
        {"operator", TokenKind::KwOperator},
        {"override", TokenKind::KwOverride},
        {"private", TokenKind::KwPrivate},
        {"protected", TokenKind::KwProtected},
        {"public", TokenKind::KwPublic},
        {"return", TokenKind::KwReturn},
        {"short", TokenKind::KwShort},
        {"signed", TokenKind::KwSigned},
        {"sizeof", TokenKind::KwSizeof},
        {"static", TokenKind::KwStatic},
        {"static_cast", TokenKind::KwStaticCast},
        {"struct", TokenKind::KwStruct},
        {"switch", TokenKind::KwSwitch},
        {"template", TokenKind::KwTemplate},
        {"this", TokenKind::KwThis},
        {"true", TokenKind::KwTrue},
        {"typedef", TokenKind::KwTypedef},
        {"typename", TokenKind::KwTypename},
        {"unsigned", TokenKind::KwUnsigned},
        {"using", TokenKind::KwUsing},
        {"virtual", TokenKind::KwVirtual},
        {"void", TokenKind::KwVoid},
        {"while", TokenKind::KwWhile},
    };
    return kw;
}

bool is_ident_start(char c) {
    unsigned char uc = static_cast<unsigned char>(c);
    return std::isalpha(uc) || c == '_';
}

bool is_ident_continue(char c) {
    unsigned char uc = static_cast<unsigned char>(c);
    return std::isalnum(uc) || c == '_';
}

bool is_hex_digit(char c) {
    unsigned char uc = static_cast<unsigned char>(c);
    return std::isxdigit(uc) != 0;
}

}  // namespace

Lexer::Lexer(const SourceManager& sm, uint32_t file_id, DiagnosticEngine& diags)
    : src_(sm.get_content(file_id)), file_id_(file_id), diags_(diags) {}

char Lexer::peek(size_t offset) const {
    if (pos_ + offset >= src_.size()) {
        return '\0';
    }
    return src_[pos_ + offset];
}

char Lexer::advance() {
    if (pos_ >= src_.size()) {
        return '\0';
    }
    return src_[pos_++];
}

bool Lexer::at_end() const {
    return pos_ >= src_.size();
}

void Lexer::skip_whitespace_and_comments() {
    while (!at_end()) {
        char c = peek();
        if (c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f') {
            advance();
            continue;
        }
        if (c == '/' && peek(1) == '/') {
            advance();
            advance();
            while (!at_end() && peek() != '\n') {
                advance();
            }
            continue;
        }
        if (c == '/' && peek(1) == '*') {
            uint32_t start = pos_;
            advance();
            advance();
            bool closed = false;
            while (!at_end()) {
                if (peek() == '*' && peek(1) == '/') {
                    advance();
                    advance();
                    closed = true;
                    break;
                }
                advance();
            }
            if (!closed) {
                diags_.error(SourceSpan{file_id_, start, start + 2}, "unterminated block comment");
            }
            continue;
        }
        break;
    }
}

Token Lexer::lex_identifier_or_keyword() {
    uint32_t start = pos_;
    while (!at_end() && is_ident_continue(peek())) {
        advance();
    }
    std::string text = src_.substr(start, pos_ - start);
    Token tok;
    tok.span = SourceSpan{file_id_, start, pos_};
    tok.lexeme = text;
    const auto& kw = keyword_map();
    auto it = kw.find(text);
    tok.kind = (it != kw.end()) ? it->second : TokenKind::Identifier;
    return tok;
}

Token Lexer::lex_number() {
    uint32_t start = pos_;
    bool is_float = false;
    int base = 10;

    if (peek() == '0') {
        char p1 = peek(1);
        if (p1 == 'x' || p1 == 'X') {
            base = 16;
            advance();
            advance();
        } else if (p1 == 'b' || p1 == 'B') {
            base = 2;
            advance();
            advance();
        }
    }

    auto is_valid_digit = [&](char c) -> bool {
        if (base == 16) return is_hex_digit(c);
        if (base == 2) return c == '0' || c == '1';
        return std::isdigit(static_cast<unsigned char>(c)) != 0;
    };

    std::string digits;
    while (!at_end()) {
        char c = peek();
        if (is_valid_digit(c)) {
            digits.push_back(c);
            advance();
        } else if (c == '\'' && is_valid_digit(peek(1))) {
            advance();  // C++14 digit separator
        } else {
            break;
        }
    }

    if (base == 10) {
        if (peek() == '.' && (std::isdigit(static_cast<unsigned char>(peek(1))) || peek(1) != '.')) {
            // Check not '..' or '...'
            if (std::isdigit(static_cast<unsigned char>(peek(1))) || !digits.empty()) {
                is_float = true;
                digits.push_back(advance());  // '.'
                while (!at_end()) {
                    char c = peek();
                    if (std::isdigit(static_cast<unsigned char>(c))) {
                        digits.push_back(c);
                        advance();
                    } else if (c == '\'' && std::isdigit(static_cast<unsigned char>(peek(1)))) {
                        advance();
                    } else {
                        break;
                    }
                }
            }
        }
        if (peek() == 'e' || peek() == 'E') {
            is_float = true;
            digits.push_back(advance());
            if (peek() == '+' || peek() == '-') {
                digits.push_back(advance());
            }
            if (!std::isdigit(static_cast<unsigned char>(peek()))) {
                diags_.error(SourceSpan{file_id_, start, pos_}, "invalid exponent in floating literal");
            }
            while (!at_end() && std::isdigit(static_cast<unsigned char>(peek()))) {
                digits.push_back(advance());
            }
        }
    } else if (digits.empty()) {
        diags_.error(SourceSpan{file_id_, start, pos_}, "invalid integer literal");
    }

    Token tok;
    if (is_float) {
        if (peek() == 'f' || peek() == 'F' || peek() == 'l' || peek() == 'L') {
            advance();
        }
        tok.kind = TokenKind::FloatLiteral;
        tok.span = SourceSpan{file_id_, start, pos_};
        tok.lexeme = src_.substr(start, pos_ - start);
        tok.float_value = std::strtod(digits.c_str(), nullptr);
        return tok;
    }

    // Parse integer base 8 if leading 0 in decimal
    if (base == 10 && digits.size() > 1 && digits[0] == '0') {
        base = 8;
        for (size_t i = 1; i < digits.size(); ++i) {
            if (digits[i] < '0' || digits[i] > '7') {
                diags_.error(SourceSpan{file_id_, start, pos_}, "invalid octal digit in integer literal");
                break;
            }
        }
    }

    // Integer suffixes (u/U, l/L, ll/LL)
    bool seen_u = false;
    bool seen_l = false;
    for (int i = 0; i < 2; ++i) {
        char c = peek();
        if (!seen_u && (c == 'u' || c == 'U')) {
            seen_u = true;
            tok.has_unsigned_suffix = true;
            advance();
        } else if (!seen_l && (c == 'l' || c == 'L')) {
            seen_l = true;
            char next = peek(1);
            if (next == c) {
                tok.has_long_long_suffix = true;
                advance();
                advance();
            } else {
                tok.has_long_suffix = true;
                advance();
            }
        } else {
            break;
        }
    }

    uint64_t val = 0;
    if (!digits.empty()) {
        val = std::strtoull(digits.c_str(), nullptr, base);
    }

    tok.kind = TokenKind::IntLiteral;
    tok.span = SourceSpan{file_id_, start, pos_};
    tok.lexeme = src_.substr(start, pos_ - start);
    tok.int_value = val;
    return tok;
}

uint32_t Lexer::parse_escape_sequence(uint32_t esc_start) {
    if (at_end()) {
        diags_.error(SourceSpan{file_id_, esc_start, pos_}, "unterminated escape sequence");
        return 0;
    }
    char c = advance();
    switch (c) {
        case 'n': return '\n';
        case 't': return '\t';
        case 'r': return '\r';
        case '\\': return '\\';
        case '\'': return '\'';
        case '"': return '"';
        case '0': return '\0';
        case 'a': return '\a';
        case 'b': return '\b';
        case 'f': return '\f';
        case 'v': return '\v';
        case 'x': {
            if (!is_hex_digit(peek())) {
                diags_.error(SourceSpan{file_id_, esc_start, pos_}, "invalid hex escape sequence");
                return 0;
            }
            uint32_t val = 0;
            while (is_hex_digit(peek())) {
                char h = advance();
                val <<= 4;
                if (h >= '0' && h <= '9') val += static_cast<uint32_t>(h - '0');
                else if (h >= 'a' && h <= 'f') val += static_cast<uint32_t>(h - 'a' + 10);
                else val += static_cast<uint32_t>(h - 'A' + 10);
            }
            return val & 0xFFu;
        }
        default:
            diags_.warning(SourceSpan{file_id_, esc_start, pos_},
                           std::string("unknown escape sequence '\\") + c + "'");
            return static_cast<unsigned char>(c);
    }
}

Token Lexer::lex_char_literal() {
    uint32_t start = pos_;
    advance();  // '\''
    uint32_t val = 0;
    if (at_end() || peek() == '\n') {
        diags_.error(SourceSpan{file_id_, start, pos_}, "unterminated character literal");
    } else if (peek() == '\'') {
        advance();
        diags_.error(SourceSpan{file_id_, start, pos_}, "empty character literal");
    } else {
        if (peek() == '\\') {
            uint32_t esc_start = pos_;
            advance();
            val = parse_escape_sequence(esc_start);
        } else {
            val = static_cast<unsigned char>(advance());
        }
        if (peek() != '\'') {
            diags_.error(SourceSpan{file_id_, start, pos_}, "unterminated character literal");
            while (!at_end() && peek() != '\'' && peek() != '\n') {
                advance();
            }
        }
        if (peek() == '\'') {
            advance();
        }
    }
    Token tok;
    tok.kind = TokenKind::CharLiteral;
    tok.span = SourceSpan{file_id_, start, pos_};
    tok.lexeme = src_.substr(start, pos_ - start);
    tok.int_value = val;
    return tok;
}

Token Lexer::lex_string_literal() {
    uint32_t start = pos_;
    advance();  // '"'
    std::string value;
    bool closed = false;
    while (!at_end()) {
        char c = peek();
        if (c == '"') {
            advance();
            closed = true;
            break;
        }
        if (c == '\n') {
            break;
        }
        if (c == '\\') {
            uint32_t esc_start = pos_;
            advance();
            value.push_back(static_cast<char>(parse_escape_sequence(esc_start)));
        } else {
            value.push_back(advance());
        }
    }
    if (!closed) {
        diags_.error(SourceSpan{file_id_, start, pos_}, "unterminated string literal");
    }
    Token tok;
    tok.kind = TokenKind::StringLiteral;
    tok.span = SourceSpan{file_id_, start, pos_};
    tok.lexeme = value;
    return tok;
}

Token Lexer::lex_punctuator() {
    uint32_t start = pos_;
    char c = advance();
    TokenKind kind = TokenKind::Invalid;

    switch (c) {
        case '(': kind = TokenKind::LParen; break;
        case ')': kind = TokenKind::RParen; break;
        case '{': kind = TokenKind::LBrace; break;
        case '}': kind = TokenKind::RBrace; break;
        case '[': kind = TokenKind::LBracket; break;
        case ']': kind = TokenKind::RBracket; break;
        case ';': kind = TokenKind::Semicolon; break;
        case ',': kind = TokenKind::Comma; break;
        case '?': kind = TokenKind::Question; break;
        case '~': kind = TokenKind::Tilde; break;
        case ':':
            if (peek() == ':') {
                advance();
                kind = TokenKind::ColonColon;
            } else {
                kind = TokenKind::Colon;
            }
            break;
        case '.':
            if (peek() == '.' && peek(1) == '.') {
                advance();
                advance();
                kind = TokenKind::Ellipsis;
            } else if (peek() == '*') {
                advance();
                kind = TokenKind::DotStar;
            } else {
                kind = TokenKind::Dot;
            }
            break;
        case '#':
            if (peek() == '#') {
                advance();
                kind = TokenKind::HashHash;
            } else {
                kind = TokenKind::Hash;
            }
            break;
        case '!':
            if (peek() == '=') {
                advance();
                kind = TokenKind::BangEq;
            } else {
                kind = TokenKind::Bang;
            }
            break;
        case '=':
            if (peek() == '=') {
                advance();
                kind = TokenKind::EqEq;
            } else {
                kind = TokenKind::Assign;
            }
            break;
        case '+':
            if (peek() == '+') {
                advance();
                kind = TokenKind::PlusPlus;
            } else if (peek() == '=') {
                advance();
                kind = TokenKind::PlusEq;
            } else {
                kind = TokenKind::Plus;
            }
            break;
        case '-':
            if (peek() == '-') {
                advance();
                kind = TokenKind::MinusMinus;
            } else if (peek() == '=') {
                advance();
                kind = TokenKind::MinusEq;
            } else if (peek() == '>') {
                advance();
                if (peek() == '*') {
                    advance();
                    kind = TokenKind::ArrowStar;
                } else {
                    kind = TokenKind::Arrow;
                }
            } else {
                kind = TokenKind::Minus;
            }
            break;
        case '*':
            if (peek() == '=') {
                advance();
                kind = TokenKind::StarEq;
            } else {
                kind = TokenKind::Star;
            }
            break;
        case '/':
            if (peek() == '=') {
                advance();
                kind = TokenKind::SlashEq;
            } else {
                kind = TokenKind::Slash;
            }
            break;
        case '%':
            if (peek() == '=') {
                advance();
                kind = TokenKind::PercentEq;
            } else {
                kind = TokenKind::Percent;
            }
            break;
        case '&':
            if (peek() == '&') {
                advance();
                kind = TokenKind::AmpAmp;
            } else if (peek() == '=') {
                advance();
                kind = TokenKind::AmpEq;
            } else {
                kind = TokenKind::Amp;
            }
            break;
        case '|':
            if (peek() == '|') {
                advance();
                kind = TokenKind::PipePipe;
            } else if (peek() == '=') {
                advance();
                kind = TokenKind::PipeEq;
            } else {
                kind = TokenKind::Pipe;
            }
            break;
        case '^':
            if (peek() == '=') {
                advance();
                kind = TokenKind::CaretEq;
            } else {
                kind = TokenKind::Caret;
            }
            break;
        case '<':
            if (peek() == '<') {
                advance();
                if (peek() == '=') {
                    advance();
                    kind = TokenKind::LessLessEq;
                } else {
                    kind = TokenKind::LessLess;
                }
            } else if (peek() == '=') {
                advance();
                if (peek() == '>') {
                    advance();
                    kind = TokenKind::Spaceship;
                } else {
                    kind = TokenKind::LessEq;
                }
            } else {
                kind = TokenKind::Less;
            }
            break;
        case '>':
            if (peek() == '>') {
                advance();
                if (peek() == '=') {
                    advance();
                    kind = TokenKind::GreaterGreaterEq;
                } else {
                    kind = TokenKind::GreaterGreater;
                }
            } else if (peek() == '=') {
                advance();
                kind = TokenKind::GreaterEq;
            } else {
                kind = TokenKind::Greater;
            }
            break;
        default:
            diags_.error(SourceSpan{file_id_, start, pos_},
                         std::string("unexpected character '") + c + "'");
            kind = TokenKind::Invalid;
            break;
    }

    Token tok;
    tok.kind = kind;
    tok.span = SourceSpan{file_id_, start, pos_};
    tok.lexeme = src_.substr(start, pos_ - start);
    return tok;
}

Token Lexer::next_token() {
    skip_whitespace_and_comments();
    if (at_end()) {
        return Token{TokenKind::Eof, SourceSpan{file_id_, pos_, pos_}, "", 0, 0.0, false, false, false};
    }

    char c = peek();
    if (is_ident_start(c)) {
        return lex_identifier_or_keyword();
    }
    if (std::isdigit(static_cast<unsigned char>(c)) ||
        (c == '.' && std::isdigit(static_cast<unsigned char>(peek(1))))) {
        return lex_number();
    }
    if (c == '\'') {
        return lex_char_literal();
    }
    if (c == '"') {
        return lex_string_literal();
    }
    return lex_punctuator();
}

std::vector<Token> Lexer::tokenize_all() {
    std::vector<Token> tokens;
    while (true) {
        Token tok = next_token();
        TokenKind k = tok.kind;
        tokens.push_back(std::move(tok));
        if (k == TokenKind::Eof) {
            break;
        }
    }
    return tokens;
}

}  // namespace cppc
