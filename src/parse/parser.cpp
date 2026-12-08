#include "parse/parser.hpp"
#include "ast/ast_clone.hpp"

#include <optional>

namespace cppc {

namespace {

std::unique_ptr<TypeExpr> clone_type_expr(const TypeExpr* t) {
    return ASTCloner::clone_type(t, TemplateSubst{});
}

int get_binary_precedence(TokenKind k) {
    switch (k) {
        case TokenKind::Comma:
            return 1;
        case TokenKind::Assign:
        case TokenKind::PlusEq:
        case TokenKind::MinusEq:
        case TokenKind::StarEq:
        case TokenKind::SlashEq:
        case TokenKind::PercentEq:
        case TokenKind::AmpEq:
        case TokenKind::PipeEq:
        case TokenKind::CaretEq:
        case TokenKind::LessLessEq:
        case TokenKind::GreaterGreaterEq:
            return 2;
        case TokenKind::Question:
            return 3;
        case TokenKind::PipePipe:
            return 4;
        case TokenKind::AmpAmp:
            return 5;
        case TokenKind::Pipe:
            return 6;
        case TokenKind::Caret:
            return 7;
        case TokenKind::Amp:
            return 8;
        case TokenKind::EqEq:
        case TokenKind::BangEq:
            return 9;
        case TokenKind::Less:
        case TokenKind::LessEq:
        case TokenKind::Greater:
        case TokenKind::GreaterEq:
            return 10;
        case TokenKind::LessLess:
        case TokenKind::GreaterGreater:
            return 11;
        case TokenKind::Plus:
        case TokenKind::Minus:
            return 12;
        case TokenKind::Star:
        case TokenKind::Slash:
        case TokenKind::Percent:
            return 13;
        default:
            return -1;
    }
}

bool is_right_associative(TokenKind k) {
    switch (k) {
        case TokenKind::Assign:
        case TokenKind::PlusEq:
        case TokenKind::MinusEq:
        case TokenKind::StarEq:
        case TokenKind::SlashEq:
        case TokenKind::PercentEq:
        case TokenKind::AmpEq:
        case TokenKind::PipeEq:
        case TokenKind::CaretEq:
        case TokenKind::LessLessEq:
        case TokenKind::GreaterGreaterEq:
        case TokenKind::Question:
            return true;
        default:
            return false;
    }
}

std::optional<BinaryOp> token_to_binary_op(TokenKind k) {
    switch (k) {
        case TokenKind::Plus: return BinaryOp::Add;
        case TokenKind::Minus: return BinaryOp::Sub;
        case TokenKind::Star: return BinaryOp::Mul;
        case TokenKind::Slash: return BinaryOp::Div;
        case TokenKind::Percent: return BinaryOp::Mod;
        case TokenKind::Amp: return BinaryOp::BitAnd;
        case TokenKind::Pipe: return BinaryOp::BitOr;
        case TokenKind::Caret: return BinaryOp::BitXor;
        case TokenKind::LessLess: return BinaryOp::Shl;
        case TokenKind::GreaterGreater: return BinaryOp::Shr;
        case TokenKind::EqEq: return BinaryOp::Eq;
        case TokenKind::BangEq: return BinaryOp::Ne;
        case TokenKind::Less: return BinaryOp::Lt;
        case TokenKind::LessEq: return BinaryOp::Le;
        case TokenKind::Greater: return BinaryOp::Gt;
        case TokenKind::GreaterEq: return BinaryOp::Ge;
        case TokenKind::AmpAmp: return BinaryOp::LogicalAnd;
        case TokenKind::PipePipe: return BinaryOp::LogicalOr;
        case TokenKind::Assign: return BinaryOp::Assign;
        case TokenKind::PlusEq: return BinaryOp::AddAssign;
        case TokenKind::MinusEq: return BinaryOp::SubAssign;
        case TokenKind::StarEq: return BinaryOp::MulAssign;
        case TokenKind::SlashEq: return BinaryOp::DivAssign;
        case TokenKind::PercentEq: return BinaryOp::ModAssign;
        case TokenKind::AmpEq: return BinaryOp::BitAndAssign;
        case TokenKind::PipeEq: return BinaryOp::BitOrAssign;
        case TokenKind::CaretEq: return BinaryOp::BitXorAssign;
        case TokenKind::LessLessEq: return BinaryOp::ShlAssign;
        case TokenKind::GreaterGreaterEq: return BinaryOp::ShrAssign;
        case TokenKind::Comma: return BinaryOp::Comma;
        default: return std::nullopt;
    }
}

bool can_start_unary_expr(TokenKind k) {
    switch (k) {
        case TokenKind::IntLiteral:
        case TokenKind::FloatLiteral:
        case TokenKind::CharLiteral:
        case TokenKind::StringLiteral:
        case TokenKind::Identifier:
        case TokenKind::KwTrue:
        case TokenKind::KwFalse:
        case TokenKind::KwThis:
        case TokenKind::KwNullptr:
        case TokenKind::KwSizeof:
        case TokenKind::KwNew:
        case TokenKind::KwDelete:
        case TokenKind::KwStaticCast:
        case TokenKind::LParen:
        case TokenKind::Plus:
        case TokenKind::Minus:
        case TokenKind::Bang:
        case TokenKind::Tilde:
        case TokenKind::PlusPlus:
        case TokenKind::MinusMinus:
        case TokenKind::Star:
        case TokenKind::Amp:
            return true;
        default:
            return false;
    }
}

}  // namespace

Parser::Parser(std::vector<Token> tokens, DiagnosticEngine& diags)
    : tokens_(std::move(tokens)), diags_(diags) {
    if (tokens_.empty() || tokens_.back().kind != TokenKind::Eof) {
        Token eof;
        eof.kind = TokenKind::Eof;
        tokens_.push_back(eof);
    }
}

const Token& Parser::peek(size_t offset) const {
    if (pos_ + offset >= tokens_.size()) {
        return tokens_.back();
    }
    return tokens_[pos_ + offset];
}

const Token& Parser::previous() const {
    if (pos_ == 0) {
        return tokens_[0];
    }
    return tokens_[pos_ - 1];
}

bool Parser::check(TokenKind kind) const {
    if (pending_gt_ > 0) {
        return kind == TokenKind::Greater;
    }
    return peek().kind == kind;
}

bool Parser::at_end() const {
    return pending_gt_ == 0 && peek().kind == TokenKind::Eof;
}

const Token& Parser::advance() {
    if (pending_gt_ > 0) {
        --pending_gt_;
        return previous();
    }
    if (!at_end()) {
        ++pos_;
    }
    return previous();
}

bool Parser::match(TokenKind kind) {
    if (pending_gt_ > 0) {
        if (kind == TokenKind::Greater) {
            --pending_gt_;
            return true;
        }
        return false;
    }
    if (check(kind)) {
        advance();
        return true;
    }
    return false;
}

bool Parser::expect(TokenKind kind, const std::string& msg) {
    if (match(kind)) {
        return true;
    }
    diags_.error(peek().span, msg + " (got " + token_kind_name(peek().kind) + ")");
    return false;
}

bool Parser::check_template_gt() const {
    if (pending_gt_ > 0) return true;
    return peek().kind == TokenKind::Greater || peek().kind == TokenKind::GreaterGreater;
}

bool Parser::match_template_gt() {
    if (pending_gt_ > 0) {
        --pending_gt_;
        return true;
    }
    if (peek().kind == TokenKind::Greater) {
        advance();
        return true;
    }
    if (peek().kind == TokenKind::GreaterGreater) {
        advance();
        pending_gt_ = 1;
        return true;
    }
    return false;
}

bool Parser::expect_template_gt(const std::string& msg) {
    if (match_template_gt()) {
        return true;
    }
    diags_.error(peek().span, msg + " (got " + token_kind_name(peek().kind) + ")");
    return false;
}

void Parser::synchronize_top_level() {
    while (!at_end()) {
        if (previous().kind == TokenKind::Semicolon || previous().kind == TokenKind::RBrace) {
            return;
        }
        if (starts_type() || check(TokenKind::KwExtern) || check(TokenKind::KwTypedef) ||
            check(TokenKind::KwUsing) || check(TokenKind::KwNamespace) ||
            check(TokenKind::KwStruct) || check(TokenKind::KwClass) ||
            check(TokenKind::KwTemplate)) {
            return;
        }
        advance();
    }
}

void Parser::synchronize_stmt() {
    while (!at_end()) {
        if (previous().kind == TokenKind::Semicolon) {
            return;
        }
        switch (peek().kind) {
            case TokenKind::RBrace:
            case TokenKind::KwIf:
            case TokenKind::KwWhile:
            case TokenKind::KwDo:
            case TokenKind::KwFor:
            case TokenKind::KwReturn:
            case TokenKind::KwBreak:
            case TokenKind::KwContinue:
            case TokenKind::KwTypedef:
            case TokenKind::KwUsing:
                return;
            default:
                if (starts_type()) return;
                advance();
                break;
        }
    }
}

bool Parser::starts_type(size_t offset) const {
    if (pending_gt_ > 0 && offset == 0) {
        return false;
    }
    const Token& tok = peek(offset);
    switch (tok.kind) {
        case TokenKind::KwConst:
        case TokenKind::KwVoid:
        case TokenKind::KwBool:
        case TokenKind::KwChar:
        case TokenKind::KwShort:
        case TokenKind::KwInt:
        case TokenKind::KwLong:
        case TokenKind::KwSigned:
        case TokenKind::KwUnsigned:
        case TokenKind::KwDouble:
        case TokenKind::KwAuto:
            return true;
        case TokenKind::Identifier:
        case TokenKind::ColonColon: {
            size_t i = offset;
            bool had_cc = false;
            if (peek(i).kind == TokenKind::ColonColon) {
                had_cc = true;
                ++i;
            }
            std::string qname;
            while (peek(i).kind == TokenKind::Identifier &&
                   peek(i + 1).kind == TokenKind::ColonColon) {
                if (!qname.empty()) qname += "::";
                qname += peek(i).lexeme;
                i += 2;
            }
            if (peek(i).kind != TokenKind::Identifier) return false;
            if (qname.empty() && !had_cc) {
                return known_type_names_.count(peek(i).lexeme) > 0;
            }
            if (!qname.empty()) {
                return known_type_names_.count(qname + "::" + peek(i).lexeme) > 0;
            }
            return known_type_names_.count(peek(i).lexeme) > 0;
        }
        default:
            return false;
    }
}

void Parser::register_alias_name(const std::string& name) {
    known_type_names_.insert(name);
    if (!namespace_stack_.empty()) {
        std::string q;
        for (size_t idx = 0; idx < namespace_stack_.size(); ++idx) {
            if (idx > 0) q += "::";
            q += namespace_stack_[idx];
        }
        known_type_names_.insert(q + "::" + name);
    }
}

std::unique_ptr<TypeExpr> Parser::parse_base_type() {
    SourceSpan start_span = peek().span;
    bool is_const = false;
    bool seen_signed = false;
    bool seen_unsigned = false;
    bool seen_short = false;
    int long_count = 0;
    bool seen_char = false;
    bool seen_int = false;
    bool seen_void = false;
    bool seen_bool = false;
    bool seen_double = false;
    bool seen_auto = false;
    std::string alias_name;
    std::vector<std::string> alias_ns;
    bool alias_global_qual = false;
    std::vector<TemplateArg> alias_targs;

    bool any = false;
    while (!at_end()) {
        if (match(TokenKind::KwConst)) {
            is_const = true;
            any = true;
        } else if (match(TokenKind::KwSigned)) {
            seen_signed = true;
            any = true;
        } else if (match(TokenKind::KwUnsigned)) {
            seen_unsigned = true;
            any = true;
        } else if (match(TokenKind::KwShort)) {
            seen_short = true;
            any = true;
        } else if (match(TokenKind::KwLong)) {
            ++long_count;
            any = true;
        } else if (match(TokenKind::KwChar)) {
            seen_char = true;
            any = true;
        } else if (match(TokenKind::KwInt)) {
            seen_int = true;
            any = true;
        } else if (match(TokenKind::KwVoid) && !any) {
            seen_void = true;
            any = true;
            break;
        } else if (match(TokenKind::KwBool) && !any) {
            seen_bool = true;
            any = true;
            break;
        } else if (match(TokenKind::KwDouble)) {
            seen_double = true;
            any = true;
            break;
        } else if (match(TokenKind::KwAuto) && !any) {
            seen_auto = true;
            any = true;
            break;
        } else if (!seen_void && !seen_bool && !seen_double && !seen_char && !seen_int &&
                   !seen_short && long_count == 0 && !seen_signed && !seen_unsigned &&
                   (check(TokenKind::Identifier) || check(TokenKind::ColonColon)) &&
                   starts_type()) {
            alias_global_qual = match(TokenKind::ColonColon);
            while (check(TokenKind::Identifier) && peek(1).kind == TokenKind::ColonColon) {
                alias_ns.push_back(advance().lexeme);
                advance();  // '::'
            }
            if (check(TokenKind::Identifier)) {
                alias_name = advance().lexeme;
                any = true;
                if (check(TokenKind::Less)) {
                    alias_targs = parse_template_arg_list();
                }
            }
            break;
        } else {
            break;
        }
    }

    // Trailing const (e.g., "int const" or "MyType const")
    while (match(TokenKind::KwConst)) {
        is_const = true;
    }

    if (!any) {
        diags_.error(peek().span,
                     std::string("expected type specifier, got ") + token_kind_name(peek().kind));
        return nullptr;
    }

    SourceSpan full_span = SourceSpan::merge(start_span, previous().span);
    std::unique_ptr<TypeExpr> base;

    if (!alias_name.empty()) {
        base = std::make_unique<NamedTypeExpr>(full_span, std::move(alias_name),
                                               std::move(alias_ns), alias_global_qual,
                                               std::move(alias_targs));
    } else if (seen_auto) {
        base = std::make_unique<AutoTypeExpr>(full_span);
    } else if (seen_void) {
        base = std::make_unique<BuiltinTypeExpr>(full_span, BuiltinTypeExpr::Kind::Void);
    } else if (seen_bool) {
        base = std::make_unique<BuiltinTypeExpr>(full_span, BuiltinTypeExpr::Kind::Bool);
    } else if (seen_double) {
        base = std::make_unique<BuiltinTypeExpr>(full_span, BuiltinTypeExpr::Kind::Double);
    } else if (seen_char) {
        base = std::make_unique<BuiltinTypeExpr>(
            full_span, seen_unsigned ? BuiltinTypeExpr::Kind::UChar : BuiltinTypeExpr::Kind::Char);
    } else if (seen_short) {
        base = std::make_unique<BuiltinTypeExpr>(
            full_span, seen_unsigned ? BuiltinTypeExpr::Kind::UShort : BuiltinTypeExpr::Kind::Short);
    } else if (long_count >= 2) {
        base = std::make_unique<BuiltinTypeExpr>(
            full_span,
            seen_unsigned ? BuiltinTypeExpr::Kind::ULongLong : BuiltinTypeExpr::Kind::LongLong);
    } else if (long_count == 1) {
        base = std::make_unique<BuiltinTypeExpr>(
            full_span, seen_unsigned ? BuiltinTypeExpr::Kind::ULong : BuiltinTypeExpr::Kind::Long);
    } else {
        (void)seen_signed;
        (void)seen_int;
        base = std::make_unique<BuiltinTypeExpr>(
            full_span, seen_unsigned ? BuiltinTypeExpr::Kind::UInt : BuiltinTypeExpr::Kind::Int);
    }

    if (is_const) {
        base = std::make_unique<QualTypeExpr>(full_span, true, std::move(base));
    }
    return base;
}

std::unique_ptr<TypeExpr> Parser::parse_ptr_ref_prefixes(std::unique_ptr<TypeExpr> base) {
    while (true) {
        if (match(TokenKind::Star)) {
            SourceSpan sp = SourceSpan::merge(base->span, previous().span);
            base = std::make_unique<PointerTypeExpr>(sp, std::move(base));
            if (match(TokenKind::KwConst)) {
                sp = SourceSpan::merge(base->span, previous().span);
                base = std::make_unique<QualTypeExpr>(sp, true, std::move(base));
            }
        } else if (match(TokenKind::Amp)) {
            SourceSpan sp = SourceSpan::merge(base->span, previous().span);
            base = std::make_unique<ReferenceTypeExpr>(sp, std::move(base), false);
        } else if (match(TokenKind::AmpAmp)) {
            SourceSpan sp = SourceSpan::merge(base->span, previous().span);
            base = std::make_unique<ReferenceTypeExpr>(sp, std::move(base), true);
        } else {
            break;
        }
    }
    return base;
}

std::unique_ptr<TypeExpr> Parser::parse_array_suffixes(std::unique_ptr<TypeExpr> elem) {
    while (match(TokenKind::LBracket)) {
        std::optional<uint64_t> sz;
        std::string sparam;
        if (!check(TokenKind::RBracket)) {
            if (check(TokenKind::IntLiteral)) {
                sz = advance().int_value;
            } else if (check(TokenKind::Identifier) &&
                       template_nontype_params_.count(peek().lexeme) > 0) {
                sparam = advance().lexeme;
            } else {
                diags_.error(peek().span, "expected constant integer array bound");
                return nullptr;
            }
        }
        if (!expect(TokenKind::RBracket, "expected ']' after array bound")) {
            return nullptr;
        }
        SourceSpan sp = SourceSpan::merge(elem->span, previous().span);
        elem = std::make_unique<ArrayTypeExpr>(sp, std::move(elem), sz, std::move(sparam));
    }
    return elem;
}

std::unique_ptr<TypeExpr> Parser::parse_type_id() {
    auto base = parse_base_type();
    if (!base) return nullptr;
    base = parse_ptr_ref_prefixes(std::move(base));
    return parse_array_suffixes(std::move(base));
}

std::unique_ptr<TranslationUnit> Parser::parse_translation_unit() {
    auto tu = std::make_unique<TranslationUnit>();
    DeclContainer root{tu->aliases, tu->using_directives, tu->enums, tu->structs, tu->globals,
                       tu->functions, tu->namespaces};
    while (!at_end()) {
        parse_container_item(root, false);
    }
    return tu;
}

std::optional<TypeAliasDecl> Parser::parse_typedef_decl() {
    SourceSpan start_span = advance().span;  // 'typedef'
    auto base = parse_base_type();
    if (!base) return std::nullopt;
    auto target = parse_ptr_ref_prefixes(std::move(base));
    if (!check(TokenKind::Identifier)) {
        diags_.error(peek().span, "expected type alias name in typedef");
        return std::nullopt;
    }
    std::string name = advance().lexeme;
    target = parse_array_suffixes(std::move(target));
    if (!target) return std::nullopt;
    expect(TokenKind::Semicolon, "expected ';' after typedef");
    register_alias_name(name);
    return TypeAliasDecl{SourceSpan::merge(start_span, previous().span), std::move(name),
                         std::move(target)};
}

std::optional<TypeAliasDecl> Parser::parse_using_alias_decl() {
    SourceSpan start_span = advance().span;  // 'using'
    if (!check(TokenKind::Identifier)) {
        diags_.error(peek().span, "expected identifier after 'using'");
        return std::nullopt;
    }
    std::string name = advance().lexeme;
    if (!expect(TokenKind::Assign, "expected '=' in 'using' type alias")) {
        return std::nullopt;
    }
    auto target = parse_type_id();
    if (!target) return std::nullopt;
    expect(TokenKind::Semicolon, "expected ';' after 'using' alias");
    register_alias_name(name);
    return TypeAliasDecl{SourceSpan::merge(start_span, previous().span), std::move(name),
                         std::move(target)};
}

std::optional<UsingNamespaceDecl> Parser::parse_using_namespace() {
    SourceSpan start_span = advance().span;  // 'using'
    advance();                               // 'namespace'
    bool is_global = match(TokenKind::ColonColon);
    std::vector<std::string> parts;
    if (!check(TokenKind::Identifier)) {
        diags_.error(peek().span, "expected namespace name after 'using namespace'");
        return std::nullopt;
    }
    parts.push_back(advance().lexeme);
    while (match(TokenKind::ColonColon)) {
        if (!check(TokenKind::Identifier)) {
            diags_.error(peek().span, "expected identifier after '::'");
            return std::nullopt;
        }
        parts.push_back(advance().lexeme);
    }
    expect(TokenKind::Semicolon, "expected ';' after 'using namespace'");
    return UsingNamespaceDecl{SourceSpan::merge(start_span, previous().span), std::move(parts),
                              is_global};
}

void Parser::parse_namespace_into(DeclContainer target) {
    SourceSpan start_span = advance().span;  // 'namespace'
    std::vector<std::string> names;
    if (!check(TokenKind::Identifier)) {
        diags_.error(peek().span, "expected namespace identifier");
        synchronize_top_level();
        return;
    }
    names.push_back(advance().lexeme);
    while (match(TokenKind::ColonColon)) {
        if (!check(TokenKind::Identifier)) {
            diags_.error(peek().span, "expected identifier after '::' in namespace");
            synchronize_top_level();
            return;
        }
        names.push_back(advance().lexeme);
    }

    if (!expect(TokenKind::LBrace, "expected '{' after namespace name")) {
        synchronize_top_level();
        return;
    }

    // Build nested NamespaceDecls (e.g., namespace a::b { ... })
    std::vector<std::unique_ptr<NamespaceDecl>> chain;
    for (const auto& n : names) {
        auto ns = std::make_unique<NamespaceDecl>();
        ns->span = start_span;
        ns->name = n;
        known_namespaces_.insert(n);
        namespace_stack_.push_back(n);
        chain.push_back(std::move(ns));
    }

    NamespaceDecl* innermost = chain.back().get();
    DeclContainer inner_target{innermost->aliases, innermost->using_directives, innermost->enums,
                               innermost->structs, innermost->globals, innermost->functions,
                               innermost->namespaces};
    while (!at_end() && !check(TokenKind::RBrace)) {
        parse_container_item(inner_target, false);
    }
    expect(TokenKind::RBrace, "expected '}' to close namespace");

    for (size_t i = 0; i < names.size(); ++i) {
        namespace_stack_.pop_back();
    }
    for (size_t i = chain.size(); i > 1; --i) {
        chain[i - 2]->span = SourceSpan::merge(chain[i - 2]->span, previous().span);
        chain[i - 2]->namespaces.push_back(std::move(chain[i - 1]));
    }
    chain[0]->span = SourceSpan::merge(chain[0]->span, previous().span);
    target.namespaces.push_back(std::move(chain[0]));
}

std::vector<TemplateParam> Parser::parse_template_param_list() {
    std::vector<TemplateParam> params;
    if (!expect(TokenKind::KwTemplate, "expected 'template'")) return params;
    if (!expect(TokenKind::Less, "expected '<' after 'template'")) return params;
    if (!check_template_gt()) {
        while (true) {
            SourceSpan pstart = peek().span;
            if (match(TokenKind::KwTypename) || match(TokenKind::KwClass)) {
                if (!check(TokenKind::Identifier)) {
                    diags_.error(peek().span, "expected template type parameter name");
                    break;
                }
                Token id = advance();
                params.push_back(TemplateParam{SourceSpan::merge(pstart, id.span),
                                               TemplateParam::Kind::Type, id.lexeme});
            } else {
                auto pt = parse_base_type();
                if (!pt || !check(TokenKind::Identifier)) {
                    diags_.error(peek().span, "expected template parameter name");
                    break;
                }
                Token id = advance();
                params.push_back(TemplateParam{SourceSpan::merge(pstart, id.span),
                                               TemplateParam::Kind::NonTypeInt, id.lexeme});
            }
            if (!match(TokenKind::Comma)) break;
        }
    }
    expect_template_gt("expected '>' after template parameter list");
    return params;
}

std::vector<TemplateArg> Parser::parse_template_arg_list() {
    std::vector<TemplateArg> args;
    if (!expect(TokenKind::Less, "expected '<' for template argument list")) return args;
    if (!check_template_gt()) {
        while (true) {
            TemplateArg ta;
            if (starts_type()) {
                ta.is_type = true;
                ta.type_arg = parse_type_id();
                if (!ta.type_arg) break;
            } else {
                ta.is_type = false;
                ta.expr_arg = parse_expr(12);
                if (!ta.expr_arg) break;
            }
            args.push_back(std::move(ta));
            if (!match(TokenKind::Comma)) break;
        }
    }
    expect_template_gt("expected '>' after template argument list");
    return args;
}

void Parser::parse_struct_into(DeclContainer target, std::vector<TemplateParam> template_params) {
    SourceSpan start_span = peek().span;
    bool is_class = match(TokenKind::KwClass);
    if (!is_class) advance();  // 'struct'

    if (!check(TokenKind::Identifier)) {
        diags_.error(peek().span, "expected struct/class name");
        synchronize_top_level();
        return;
    }
    Token name_tok = advance();
    std::string sname = name_tok.lexeme;
    register_alias_name(sname);

    auto sd = std::make_unique<StructDecl>();
    sd->template_params = std::move(template_params);
    sd->is_class = is_class;
    sd->name = sname;
    sd->namespace_path = namespace_stack_;

    if (match(TokenKind::Semicolon)) {
        sd->span = SourceSpan::merge(start_span, previous().span);
        target.structs.push_back(std::move(sd));
        return;
    }

    if (match(TokenKind::Colon)) {
        AccessSpecifier base_acc = is_class ? AccessSpecifier::Private : AccessSpecifier::Public;
        if (match(TokenKind::KwPublic)) base_acc = AccessSpecifier::Public;
        else if (match(TokenKind::KwProtected)) base_acc = AccessSpecifier::Protected;
        else if (match(TokenKind::KwPrivate)) base_acc = AccessSpecifier::Private;
        sd->base_access = base_acc;
        sd->base_type = parse_base_type();
        if (!sd->base_type) {
            synchronize_top_level();
            return;
        }
    }

    if (!expect(TokenKind::LBrace, "expected '{' after struct/class name")) {
        synchronize_top_level();
        return;
    }

    AccessSpecifier cur_access =
        is_class ? AccessSpecifier::Private : AccessSpecifier::Public;

    while (!at_end() && !check(TokenKind::RBrace)) {
        if (match(TokenKind::Semicolon)) {
            continue;
        }
        if (match(TokenKind::KwPublic)) {
            expect(TokenKind::Colon, "expected ':' after 'public'");
            cur_access = AccessSpecifier::Public;
            continue;
        }
        if (match(TokenKind::KwProtected)) {
            expect(TokenKind::Colon, "expected ':' after 'protected'");
            cur_access = AccessSpecifier::Protected;
            continue;
        }
        if (match(TokenKind::KwPrivate)) {
            expect(TokenKind::Colon, "expected ':' after 'private'");
            cur_access = AccessSpecifier::Private;
            continue;
        }

        bool is_virtual = false;
        bool is_static = false;
        SourceSpan spec_start = peek().span;
        while (check(TokenKind::KwVirtual) || check(TokenKind::KwStatic) ||
               check(TokenKind::KwInline)) {
            if (match(TokenKind::KwVirtual)) {
                is_virtual = true;
            } else if (match(TokenKind::KwStatic)) {
                is_static = true;
            } else {
                advance();
            }
        }
        if (is_virtual && is_static) {
            diags_.error(spec_start, "member cannot be both 'static' and 'virtual'");
        }

        // Destructor: ~Name()
        if (check(TokenKind::Tilde)) {
            if (is_static) {
                diags_.error(spec_start, "destructors cannot be declared 'static'");
            }
            auto dtor = parse_ctor_or_dtor(sname, true, cur_access, is_virtual);
            if (dtor) {
                sd->methods.push_back(std::move(dtor));
            } else {
                synchronize_stmt();
            }
            continue;
        }

        // Constructor: Name(...)
        if (check(TokenKind::Identifier) && peek().lexeme == sname &&
            peek(1).kind == TokenKind::LParen) {
            if (is_virtual) {
                diags_.error(spec_start, "constructors cannot be declared 'virtual'");
            }
            if (is_static) {
                diags_.error(spec_start, "constructors cannot be declared 'static'");
            }
            auto ctor = parse_ctor_or_dtor(sname, false, cur_access, false);
            if (ctor) {
                sd->methods.push_back(std::move(ctor));
            } else {
                synchronize_stmt();
            }
            continue;
        }

        // Field or method
        SourceSpan mstart = (is_virtual || is_static) ? spec_start : peek().span;
        auto base_t = parse_base_type();
        if (!base_t) {
            synchronize_stmt();
            continue;
        }
        auto first_t = parse_ptr_ref_prefixes(clone_type_expr(base_t.get()));
        Token mname_tok;
        std::string mname;
        bool is_op = false;
        if (check(TokenKind::KwOperator)) {
            is_op = true;
            mname_tok = peek();
            mname = parse_operator_name();
            if (mname.empty()) {
                synchronize_stmt();
                continue;
            }
        } else {
            if (!check(TokenKind::Identifier)) {
                diags_.error(peek().span, "expected member name");
                synchronize_stmt();
                continue;
            }
            mname_tok = advance();
            mname = mname_tok.lexeme;
        }

        if (check(TokenKind::LParen)) {
            auto fn = parse_function_rest(mstart, std::move(first_t), mname, false, true);
            if (fn) {
                fn->is_method = true;
                fn->is_static = is_static;
                fn->is_virtual = is_virtual;
                fn->access = cur_access;
                fn->owner_struct_name = sname;
                fn->namespace_path = namespace_stack_;
                sd->methods.push_back(std::move(fn));
            } else {
                synchronize_stmt();
            }
            continue;
        }
        if (is_virtual) {
            diags_.error(mstart, "fields cannot be declared 'virtual'");
        }
        if (is_static) {
            diags_.error(mstart, "static data members are not yet supported (use static methods)");
        }
        if (is_op) {
            diags_.error(peek().span, "expected '(' after operator name");
            synchronize_stmt();
            continue;
        }

        // Field declaration(s)
        bool first = true;
        while (true) {
            std::unique_ptr<TypeExpr> ftype;
            std::string fname;
            SourceSpan fspan_start = mstart;
            if (first) {
                ftype = std::move(first_t);
                fname = mname_tok.lexeme;
                fspan_start = mname_tok.span;
                first = false;
            } else {
                ftype = parse_ptr_ref_prefixes(clone_type_expr(base_t.get()));
                if (!check(TokenKind::Identifier)) {
                    diags_.error(peek().span, "expected field name");
                    break;
                }
                Token ft = advance();
                fname = ft.lexeme;
                fspan_start = ft.span;
            }
            ftype = parse_array_suffixes(std::move(ftype));
            if (!ftype) break;
            std::unique_ptr<Expr> def_init;
            SourceSpan fend = previous().span;
            if (match(TokenKind::Assign)) {
                def_init = parse_initializer();
                if (!def_init) break;
                fend = def_init->span;
            }
            sd->fields.push_back(FieldDecl{SourceSpan::merge(fspan_start, fend), std::move(ftype),
                                           std::move(fname), std::move(def_init), cur_access});
            if (!match(TokenKind::Comma)) break;
        }
        expect(TokenKind::Semicolon, "expected ';' after field declaration");
    }

    expect(TokenKind::RBrace, "expected '}' to close struct/class");
    expect(TokenKind::Semicolon, "expected ';' after struct/class definition");
    sd->span = SourceSpan::merge(start_span, previous().span);
    target.structs.push_back(std::move(sd));
}

std::unique_ptr<FunctionDecl> Parser::parse_ctor_or_dtor(const std::string& struct_name,
                                                           bool is_dtor, AccessSpecifier access,
                                                           bool is_virtual) {
    SourceSpan start_span = peek().span;
    if (is_dtor) {
        advance();  // '~'
    }
    if (!check(TokenKind::Identifier) || peek().lexeme != struct_name) {
        diags_.error(peek().span, "expected '" + struct_name + "'");
        return nullptr;
    }
    Token name_tok = advance();
    if (!expect(TokenKind::LParen, "expected '('")) {
        return nullptr;
    }

    std::vector<ParamDecl> params;
    if (!check(TokenKind::RParen)) {
        if (check(TokenKind::KwVoid) && peek(1).kind == TokenKind::RParen) {
            advance();
        } else if (!is_dtor) {
            while (true) {
                SourceSpan pstart = peek().span;
                auto pbase = parse_base_type();
                if (!pbase) return nullptr;
                auto ptype = parse_ptr_ref_prefixes(std::move(pbase));
                std::string pname;
                SourceSpan pend = previous().span;
                if (check(TokenKind::Identifier)) {
                    Token pt = advance();
                    pname = pt.lexeme;
                    pend = pt.span;
                }
                ptype = parse_array_suffixes(std::move(ptype));
                if (!ptype) return nullptr;
                std::unique_ptr<Expr> def_val;
                if (match(TokenKind::Assign)) {
                    def_val = parse_assignment_expr();
                    if (!def_val) return nullptr;
                    pend = def_val->span;
                }
                params.push_back(ParamDecl{SourceSpan::merge(pstart, pend), std::move(ptype),
                                           std::move(pname), std::move(def_val), nullptr});
                if (!match(TokenKind::Comma)) break;
            }
        }
    }
    if (!expect(TokenKind::RParen, "expected ')'")) {
        return nullptr;
    }

    bool is_override = false;
    if (is_dtor && match(TokenKind::KwOverride)) {
        is_override = true;
    }

    std::vector<MemberInit> member_inits;
    if (!is_dtor && match(TokenKind::Colon)) {
        while (true) {
            if (!check(TokenKind::Identifier)) {
                diags_.error(peek().span, "expected member name in initializer list");
                return nullptr;
            }
            Token ftok = advance();
            std::vector<std::unique_ptr<Expr>> args;
            if (match(TokenKind::LParen)) {
                if (!check(TokenKind::RParen)) {
                    while (true) {
                        auto a = parse_assignment_expr();
                        if (!a) return nullptr;
                        args.push_back(std::move(a));
                        if (!match(TokenKind::Comma)) break;
                    }
                }
                expect(TokenKind::RParen, "expected ')' in member initializer");
            } else if (match(TokenKind::LBrace)) {
                if (!check(TokenKind::RBrace)) {
                    while (true) {
                        auto a = parse_assignment_expr();
                        if (!a) return nullptr;
                        args.push_back(std::move(a));
                        if (!match(TokenKind::Comma)) break;
                    }
                }
                expect(TokenKind::RBrace, "expected '}' in member initializer");
            } else {
                diags_.error(peek().span, "expected '(' or '{' in member initializer");
                return nullptr;
            }
            member_inits.push_back(MemberInit{SourceSpan::merge(ftok.span, previous().span),
                                              ftok.lexeme, std::move(args), nullptr});
            if (!match(TokenKind::Comma)) break;
        }
    }

    auto fn = std::make_unique<FunctionDecl>();
    fn->return_type = std::make_unique<BuiltinTypeExpr>(start_span, BuiltinTypeExpr::Kind::Void);
    fn->name = is_dtor ? ("~" + struct_name) : struct_name;
    fn->params = std::move(params);
    fn->is_method = true;
    fn->is_constructor = !is_dtor;
    fn->is_destructor = is_dtor;
    fn->is_virtual = is_virtual;
    fn->is_override = is_override;
    fn->access = access;
    fn->owner_struct_name = struct_name;
    fn->member_inits = std::move(member_inits);
    fn->namespace_path = namespace_stack_;

    if (match(TokenKind::Semicolon)) {
        fn->span = SourceSpan::merge(start_span, previous().span);
        return fn;
    }
    if (check(TokenKind::LBrace)) {
        fn->body = parse_block();
        fn->span = SourceSpan::merge(start_span, previous().span);
        return fn;
    }
    diags_.error(peek().span, "expected ';' or '{' after constructor/destructor");
    return nullptr;
}

void Parser::parse_container_item(DeclContainer target, bool is_extern_c) {
    if (match(TokenKind::Semicolon)) {
        return;
    }
    if (!is_extern_c && check(TokenKind::KwEnum)) {
        parse_enum_into(target);
        return;
    }
    if (!is_extern_c && check(TokenKind::KwTemplate)) {
        std::vector<std::string> added_types;
        std::vector<std::string> added_nontypes;
        auto tparams = parse_template_param_list();
        for (const auto& tp : tparams) {
            if (tp.kind == TemplateParam::Kind::Type) {
                if (known_type_names_.insert(tp.name).second) {
                    added_types.push_back(tp.name);
                }
            } else {
                if (template_nontype_params_.insert(tp.name).second) {
                    added_nontypes.push_back(tp.name);
                }
            }
        }
        if (check(TokenKind::KwStruct) || check(TokenKind::KwClass)) {
            parse_struct_into(target, std::move(tparams));
        } else {
            parse_func_or_global_into(target, false, std::move(tparams));
        }
        for (const auto& n : added_types) known_type_names_.erase(n);
        for (const auto& n : added_nontypes) template_nontype_params_.erase(n);
        return;
    }
    if (!is_extern_c && (check(TokenKind::KwStruct) || check(TokenKind::KwClass))) {
        parse_struct_into(target);
        return;
    }
    if (!is_extern_c && check(TokenKind::KwNamespace)) {
        parse_namespace_into(target);
        return;
    }
    if (!is_extern_c && check(TokenKind::KwTypedef)) {
        auto al = parse_typedef_decl();
        if (al.has_value()) {
            target.aliases.push_back(std::move(*al));
        } else {
            synchronize_top_level();
        }
        return;
    }
    if (!is_extern_c && check(TokenKind::KwUsing)) {
        if (peek(1).kind == TokenKind::KwNamespace) {
            auto ud = parse_using_namespace();
            if (ud.has_value()) {
                target.using_directives.push_back(std::move(*ud));
            } else {
                synchronize_top_level();
            }
        } else {
            auto al = parse_using_alias_decl();
            if (al.has_value()) {
                target.aliases.push_back(std::move(*al));
            } else {
                synchronize_top_level();
            }
        }
        return;
    }
    if (!is_extern_c && match(TokenKind::KwExtern)) {
        if (check(TokenKind::StringLiteral)) {
            Token lang = advance();
            if (lang.lexeme != "C") {
                diags_.error(lang.span, "unsupported linkage specification \"" + lang.lexeme + "\"");
            }
        } else {
            diags_.error(peek().span, "expected linkage string \"C\" after 'extern'");
        }
        if (match(TokenKind::LBrace)) {
            while (!at_end() && !check(TokenKind::RBrace)) {
                parse_container_item(target, true);
            }
            expect(TokenKind::RBrace, "expected '}' to close extern \"C\" block");
            return;
        }
        parse_func_or_global_into(target, true);
        return;
    }

    parse_func_or_global_into(target, is_extern_c);
}

void Parser::parse_func_or_global_into(DeclContainer target, bool is_extern_c,
                                       std::vector<TemplateParam> template_params) {
    SourceSpan start_span = peek().span;
    bool is_static = false;
    while (check(TokenKind::KwStatic) || check(TokenKind::KwInline)) {
        if (match(TokenKind::KwStatic)) {
            is_static = true;
        } else {
            advance();
        }
    }
    auto base_type = parse_base_type();
    if (!base_type) {
        synchronize_top_level();
        return;
    }

    auto first_type = parse_ptr_ref_prefixes(clone_type_expr(base_type.get()));
    Token name_tok;
    std::string decl_name;
    bool is_op = false;
    if (check(TokenKind::KwOperator)) {
        is_op = true;
        name_tok = peek();
        decl_name = parse_operator_name();
        if (decl_name.empty()) {
            synchronize_top_level();
            return;
        }
    } else {
        if (!check(TokenKind::Identifier)) {
            diags_.error(peek().span, std::string("expected declaration name, got ") +
                                           token_kind_name(peek().kind));
            synchronize_top_level();
            return;
        }
        name_tok = advance();
        decl_name = name_tok.lexeme;
    }

    if (check(TokenKind::LParen)) {
        auto fn = parse_function_rest(start_span, std::move(first_type), decl_name, is_extern_c);
        if (fn) {
            fn->is_static = is_static;
            fn->template_params = std::move(template_params);
            fn->namespace_path = namespace_stack_;
            target.functions.push_back(std::move(fn));
        } else {
            synchronize_top_level();
        }
        return;
    }
    if (!template_params.empty()) {
        diags_.error(peek().span, "variable templates are not supported");
        synchronize_top_level();
        return;
    }
    if (is_op) {
        diags_.error(peek().span, "expected '(' after operator name");
        synchronize_top_level();
        return;
    }

    bool first = true;
    while (true) {
        std::unique_ptr<TypeExpr> decl_type;
        std::string gname;
        SourceSpan gspan_start = start_span;
        if (first) {
            decl_type = std::move(first_type);
            gname = name_tok.lexeme;
            gspan_start = name_tok.span;
            first = false;
        } else {
            decl_type = parse_ptr_ref_prefixes(clone_type_expr(base_type.get()));
            if (!check(TokenKind::Identifier)) {
                diags_.error(peek().span, "expected global variable name");
                synchronize_top_level();
                return;
            }
            Token nt = advance();
            gname = nt.lexeme;
            gspan_start = nt.span;
        }
        decl_type = parse_array_suffixes(std::move(decl_type));
        if (!decl_type) {
            synchronize_top_level();
            return;
        }
        std::unique_ptr<Expr> init;
        SourceSpan end_span = previous().span;
        if (match(TokenKind::Assign)) {
            init = parse_initializer();
            if (!init) {
                synchronize_top_level();
                return;
            }
            end_span = init->span;
        }
        auto gv = std::make_unique<GlobalVarDecl>();
        gv->span = SourceSpan::merge(gspan_start, end_span);
        gv->type = std::move(decl_type);
        gv->name = std::move(gname);
        gv->init = std::move(init);
        gv->is_extern_c = is_extern_c;
        gv->namespace_path = namespace_stack_;
        target.globals.push_back(std::move(gv));

        if (!match(TokenKind::Comma)) {
            break;
        }
    }
    expect(TokenKind::Semicolon, "expected ';' after global variable declaration");
}

std::unique_ptr<FunctionDecl> Parser::parse_function_rest(
    SourceSpan start_span, std::unique_ptr<TypeExpr> ret_type, std::string name,
    bool is_extern_c, bool allow_const_qualifier) {
    if (!expect(TokenKind::LParen, "expected '(' after function name")) {
        return nullptr;
    }

    std::vector<ParamDecl> params;
    bool is_variadic = false;
    if (!check(TokenKind::RParen)) {
        if (check(TokenKind::KwVoid) && peek(1).kind == TokenKind::RParen) {
            advance();
        } else {
            while (true) {
                if (match(TokenKind::Ellipsis)) {
                    is_variadic = true;
                    break;
                }
                SourceSpan pstart = peek().span;
                auto pbase = parse_base_type();
                if (!pbase) {
                    return nullptr;
                }
                auto ptype = parse_ptr_ref_prefixes(std::move(pbase));
                std::string pname;
                SourceSpan pend = previous().span;
                if (check(TokenKind::Identifier)) {
                    Token pt = advance();
                    pname = pt.lexeme;
                    pend = pt.span;
                }
                ptype = parse_array_suffixes(std::move(ptype));
                if (!ptype) {
                    return nullptr;
                }
                std::unique_ptr<Expr> def_val;
                if (match(TokenKind::Assign)) {
                    def_val = parse_assignment_expr();
                    if (!def_val) {
                        return nullptr;
                    }
                    pend = def_val->span;
                }
                params.push_back(ParamDecl{SourceSpan::merge(pstart, pend), std::move(ptype),
                                           std::move(pname), std::move(def_val), nullptr});
                if (!match(TokenKind::Comma)) {
                    break;
                }
            }
        }
    }

    if (!expect(TokenKind::RParen, "expected ')' after parameter list")) {
        return nullptr;
    }

    bool is_const_method = false;
    bool is_override = false;
    if (allow_const_qualifier) {
        if (match(TokenKind::KwConst)) {
            is_const_method = true;
        }
        if (match(TokenKind::KwOverride)) {
            is_override = true;
        }
    }

    auto fn = std::make_unique<FunctionDecl>();
    fn->return_type = std::move(ret_type);
    fn->name = std::move(name);
    fn->params = std::move(params);
    fn->is_extern_c = is_extern_c;
    fn->is_variadic = is_variadic;
    fn->is_const_method = is_const_method;
    fn->is_override = is_override;

    if (allow_const_qualifier && match(TokenKind::Assign)) {
        if (!check(TokenKind::IntLiteral) || peek().int_value != 0) {
            diags_.error(peek().span, "expected '0' in pure-virtual specifier");
            return nullptr;
        }
        advance();
        if (!expect(TokenKind::Semicolon, "expected ';' after '= 0'")) {
            return nullptr;
        }
        fn->is_pure_virtual = true;
        fn->span = SourceSpan::merge(start_span, previous().span);
        return fn;
    }

    if (match(TokenKind::Semicolon)) {
        fn->span = SourceSpan::merge(start_span, previous().span);
        return fn;
    }

    if (check(TokenKind::LBrace)) {
        fn->body = parse_block();
        fn->span = SourceSpan::merge(start_span, previous().span);
        return fn;
    }

    diags_.error(peek().span, "expected ';' or '{' after function signature");
    return nullptr;
}

std::unique_ptr<BlockStmt> Parser::parse_block() {
    SourceSpan start_span = peek().span;
    if (!expect(TokenKind::LBrace, "expected '{'")) {
        return nullptr;
    }
    std::vector<std::unique_ptr<Stmt>> stmts;
    while (!at_end() && !check(TokenKind::RBrace)) {
        size_t before = pos_;
        auto st = parse_stmt();
        if (st) {
            stmts.push_back(std::move(st));
        } else {
            synchronize_stmt();
            if (pos_ == before && !at_end() && !check(TokenKind::RBrace)) {
                advance();
            }
        }
    }
    expect(TokenKind::RBrace, "expected '}'");
    return std::make_unique<BlockStmt>(SourceSpan::merge(start_span, previous().span),
                                       std::move(stmts));
}

std::unique_ptr<Stmt> Parser::parse_stmt() {
    if (check(TokenKind::LBrace)) {
        return parse_block();
    }
    if (check(TokenKind::KwTypedef)) {
        SourceSpan sp = peek().span;
        auto al = parse_typedef_decl();
        if (!al.has_value()) return nullptr;
        return std::make_unique<TypeAliasStmt>(sp, std::move(*al));
    }
    if (check(TokenKind::KwUsing)) {
        SourceSpan sp = peek().span;
        if (peek(1).kind == TokenKind::KwNamespace) {
            auto ud = parse_using_namespace();
            if (!ud.has_value()) return nullptr;
            return std::make_unique<UsingNamespaceStmt>(sp, std::move(*ud));
        }
        auto al = parse_using_alias_decl();
        if (!al.has_value()) return nullptr;
        return std::make_unique<TypeAliasStmt>(sp, std::move(*al));
    }
    if (check(TokenKind::KwStatic) || starts_type()) {
        return parse_var_decl_stmt(true);
    }
    if (check(TokenKind::KwIf)) {
        return parse_if_stmt();
    }
    if (check(TokenKind::KwWhile)) {
        return parse_while_stmt();
    }
    if (check(TokenKind::KwDo)) {
        return parse_do_while_stmt();
    }
    if (check(TokenKind::KwFor)) {
        return parse_for_stmt();
    }
    if (check(TokenKind::KwSwitch)) {
        return parse_switch_stmt();
    }
    if (match(TokenKind::KwBreak)) {
        SourceSpan sp = previous().span;
        expect(TokenKind::Semicolon, "expected ';' after 'break'");
        return std::make_unique<BreakStmt>(SourceSpan::merge(sp, previous().span));
    }
    if (match(TokenKind::KwContinue)) {
        SourceSpan sp = previous().span;
        expect(TokenKind::Semicolon, "expected ';' after 'continue'");
        return std::make_unique<ContinueStmt>(SourceSpan::merge(sp, previous().span));
    }
    if (check(TokenKind::KwReturn)) {
        return parse_return_stmt();
    }
    if (match(TokenKind::Semicolon)) {
        return std::make_unique<ExprStmt>(previous().span, nullptr);
    }

    SourceSpan start_span = peek().span;
    auto expr = parse_expr();
    if (!expr) {
        return nullptr;
    }
    expect(TokenKind::Semicolon, "expected ';' after expression");
    return std::make_unique<ExprStmt>(SourceSpan::merge(start_span, previous().span),
                                      std::move(expr));
}

std::unique_ptr<Stmt> Parser::parse_var_decl_stmt(bool expect_semicolon) {
    SourceSpan start_span = peek().span;
    bool is_static = match(TokenKind::KwStatic);
    auto base_type = parse_base_type();
    if (!base_type) {
        return nullptr;
    }

    std::vector<VarDeclItem> items;
    while (true) {
        auto decl_type = parse_ptr_ref_prefixes(clone_type_expr(base_type.get()));
        if (!check(TokenKind::Identifier)) {
            diags_.error(peek().span, "expected variable name in declaration");
            return nullptr;
        }
        Token name_tok = advance();
        decl_type = parse_array_suffixes(std::move(decl_type));
        if (!decl_type) {
            return nullptr;
        }

        std::unique_ptr<Expr> init;
        std::vector<std::unique_ptr<Expr>> ctor_args;
        bool is_direct_init = false;
        SourceSpan end_span = previous().span;
        if (match(TokenKind::Assign)) {
            init = parse_initializer();
            if (!init) {
                return nullptr;
            }
            end_span = init->span;
        } else if (match(TokenKind::LParen)) {
            is_direct_init = true;
            if (!check(TokenKind::RParen)) {
                while (true) {
                    auto arg = parse_assignment_expr();
                    if (!arg) return nullptr;
                    ctor_args.push_back(std::move(arg));
                    if (!match(TokenKind::Comma)) break;
                }
            }
            expect(TokenKind::RParen, "expected ')' after constructor arguments");
            end_span = previous().span;
        }
        VarDeclItem item;
        item.span = SourceSpan::merge(name_tok.span, end_span);
        item.type = std::move(decl_type);
        item.name = name_tok.lexeme;
        item.init = std::move(init);
        item.ctor_args = std::move(ctor_args);
        item.is_direct_init = is_direct_init;
        item.is_static = is_static;
        items.push_back(std::move(item));
        if (!match(TokenKind::Comma)) {
            break;
        }
    }

    if (expect_semicolon) {
        expect(TokenKind::Semicolon, "expected ';' after variable declaration");
    }
    return std::make_unique<VarDeclStmt>(SourceSpan::merge(start_span, previous().span),
                                         std::move(items));
}

std::unique_ptr<Stmt> Parser::parse_if_stmt() {
    SourceSpan start_span = advance().span;  // 'if'
    expect(TokenKind::LParen, "expected '(' after 'if'");
    auto cond = parse_expr();
    if (!cond) return nullptr;
    expect(TokenKind::RParen, "expected ')' after 'if' condition");
    auto then_br = parse_stmt();
    if (!then_br) return nullptr;
    std::unique_ptr<Stmt> else_br;
    if (match(TokenKind::KwElse)) {
        else_br = parse_stmt();
        if (!else_br) return nullptr;
    }
    return std::make_unique<IfStmt>(SourceSpan::merge(start_span, previous().span), std::move(cond),
                                    std::move(then_br), std::move(else_br));
}

std::unique_ptr<Stmt> Parser::parse_while_stmt() {
    SourceSpan start_span = advance().span;  // 'while'
    expect(TokenKind::LParen, "expected '(' after 'while'");
    auto cond = parse_expr();
    if (!cond) return nullptr;
    expect(TokenKind::RParen, "expected ')' after 'while' condition");
    auto body = parse_stmt();
    if (!body) return nullptr;
    return std::make_unique<WhileStmt>(SourceSpan::merge(start_span, previous().span),
                                       std::move(cond), std::move(body));
}

std::unique_ptr<Stmt> Parser::parse_do_while_stmt() {
    SourceSpan start_span = advance().span;  // 'do'
    auto body = parse_stmt();
    if (!body) return nullptr;
    expect(TokenKind::KwWhile, "expected 'while' after 'do' body");
    expect(TokenKind::LParen, "expected '(' after 'while'");
    auto cond = parse_expr();
    if (!cond) return nullptr;
    expect(TokenKind::RParen, "expected ')' after 'do/while' condition");
    expect(TokenKind::Semicolon, "expected ';' after 'do/while'");
    return std::make_unique<DoWhileStmt>(SourceSpan::merge(start_span, previous().span),
                                         std::move(body), std::move(cond));
}

std::unique_ptr<Stmt> Parser::parse_for_stmt() {
    SourceSpan start_span = advance().span;  // 'for'
    expect(TokenKind::LParen, "expected '(' after 'for'");

    std::unique_ptr<Stmt> init;
    if (match(TokenKind::Semicolon)) {
        init = nullptr;
    } else if (starts_type()) {
        auto saved = save();
        auto cp = diags_.checkpoint();
        auto base_t = parse_base_type();
        if (base_t && diags_.error_count() == cp.err_count) {
            auto vt = parse_ptr_ref_prefixes(std::move(base_t));
            if (vt && check(TokenKind::Identifier)) {
                Token var_tok = advance();
                vt = parse_array_suffixes(std::move(vt));
                if (vt && diags_.error_count() == cp.err_count && match(TokenKind::Colon)) {
                    auto range_expr = parse_expr();
                    if (!range_expr) return nullptr;
                    expect(TokenKind::RParen, "expected ')' after range-based 'for' header");
                    auto body = parse_stmt();
                    if (!body) return nullptr;
                    return std::make_unique<RangeForStmt>(
                        SourceSpan::merge(start_span, previous().span), std::move(vt),
                        var_tok.lexeme, var_tok.span, std::move(range_expr), std::move(body));
                }
            }
        }
        restore(saved);
        diags_.restore(cp);
        init = parse_var_decl_stmt(true);
        if (!init) return nullptr;
    } else {
        SourceSpan isp = peek().span;
        auto e = parse_expr();
        if (!e) return nullptr;
        expect(TokenKind::Semicolon, "expected ';' after 'for' initializer");
        init = std::make_unique<ExprStmt>(SourceSpan::merge(isp, previous().span), std::move(e));
    }

    std::unique_ptr<Expr> cond;
    if (!check(TokenKind::Semicolon)) {
        cond = parse_expr();
        if (!cond) return nullptr;
    }
    expect(TokenKind::Semicolon, "expected ';' after 'for' condition");

    std::unique_ptr<Expr> step;
    if (!check(TokenKind::RParen)) {
        step = parse_expr();
        if (!step) return nullptr;
    }
    expect(TokenKind::RParen, "expected ')' after 'for' clauses");

    auto body = parse_stmt();
    if (!body) return nullptr;
    return std::make_unique<ForStmt>(SourceSpan::merge(start_span, previous().span),
                                     std::move(init), std::move(cond), std::move(step),
                                     std::move(body));
}

std::unique_ptr<Stmt> Parser::parse_switch_stmt() {
    SourceSpan start_span = advance().span;  // 'switch'
    expect(TokenKind::LParen, "expected '(' after 'switch'");
    auto cond = parse_expr();
    if (!cond) return nullptr;
    expect(TokenKind::RParen, "expected ')' after 'switch' condition");
    if (!expect(TokenKind::LBrace, "expected '{' after 'switch'")) {
        return nullptr;
    }

    std::vector<SwitchCase> cases;
    while (!at_end() && !check(TokenKind::RBrace)) {
        if (check(TokenKind::KwCase)) {
            SourceSpan csp = advance().span;
            auto val_expr = parse_expr(4);
            if (!val_expr) {
                diags_.error(peek().span, "expected constant expression in 'case' label");
            }
            expect(TokenKind::Colon, "expected ':' after 'case' value");
            cases.push_back(SwitchCase{SourceSpan::merge(csp, previous().span), std::nullopt,
                                       std::move(val_expr), {}});
        } else if (check(TokenKind::KwDefault)) {
            SourceSpan dsp = advance().span;
            expect(TokenKind::Colon, "expected ':' after 'default'");
            cases.push_back(SwitchCase{SourceSpan::merge(dsp, previous().span), std::nullopt,
                                       nullptr, {}});
        } else {
            if (cases.empty()) {
                diags_.error(peek().span, "statement in 'switch' before any 'case' or 'default'");
                advance();
                continue;
            }
            size_t before = pos_;
            auto st = parse_stmt();
            if (st) {
                cases.back().stmts.push_back(std::move(st));
            } else {
                synchronize_stmt();
                if (pos_ == before && !at_end() && !check(TokenKind::RBrace)) {
                    advance();
                }
            }
        }
    }
    expect(TokenKind::RBrace, "expected '}' to close 'switch'");
    return std::make_unique<SwitchStmt>(SourceSpan::merge(start_span, previous().span),
                                        std::move(cond), std::move(cases));
}

std::unique_ptr<Stmt> Parser::parse_return_stmt() {
    SourceSpan start_span = advance().span;  // 'return'
    std::unique_ptr<Expr> value;
    if (!check(TokenKind::Semicolon)) {
        value = parse_expr();
        if (!value) return nullptr;
    }
    expect(TokenKind::Semicolon, "expected ';' after 'return'");
    return std::make_unique<ReturnStmt>(SourceSpan::merge(start_span, previous().span),
                                        std::move(value));
}

std::unique_ptr<Expr> Parser::parse_initializer() {
    if (check(TokenKind::LBrace)) {
        return parse_init_list();
    }
    return parse_assignment_expr();
}

std::unique_ptr<Expr> Parser::parse_init_list() {
    SourceSpan start_span = advance().span;  // '{'
    std::vector<std::unique_ptr<Expr>> elements;
    while (!at_end() && !check(TokenKind::RBrace)) {
        auto el = parse_initializer();
        if (!el) return nullptr;
        elements.push_back(std::move(el));
        if (!match(TokenKind::Comma)) {
            break;
        }
    }
    expect(TokenKind::RBrace, "expected '}' to close initializer list");
    return std::make_unique<InitListExpr>(SourceSpan::merge(start_span, previous().span),
                                          std::move(elements));
}

std::unique_ptr<Expr> Parser::parse_assignment_expr() {
    return parse_expr(2);
}

std::unique_ptr<Expr> Parser::parse_expr(int min_prec) {
    auto lhs = parse_unary_expr();
    if (!lhs) return nullptr;

    while (!at_end()) {
        TokenKind kind = peek().kind;
        int prec = get_binary_precedence(kind);
        if (prec < min_prec) {
            break;
        }

        if (kind == TokenKind::Question) {
            advance();
            auto then_e = parse_expr(0);
            if (!then_e) return nullptr;
            if (!expect(TokenKind::Colon, "expected ':' in ternary conditional expression")) {
                return nullptr;
            }
            auto else_e = parse_expr(prec);
            if (!else_e) return nullptr;
            SourceSpan sp = SourceSpan::merge(lhs->span, else_e->span);
            lhs = std::make_unique<TernaryExpr>(sp, std::move(lhs), std::move(then_e),
                                                std::move(else_e));
            continue;
        }

        auto bop = token_to_binary_op(kind);
        if (!bop.has_value()) {
            break;
        }
        advance();
        int next_min = is_right_associative(kind) ? prec : (prec + 1);
        auto rhs = parse_expr(next_min);
        if (!rhs) return nullptr;
        SourceSpan sp = SourceSpan::merge(lhs->span, rhs->span);
        lhs = std::make_unique<BinaryExpr>(sp, *bop, std::move(lhs), std::move(rhs));
    }

    return lhs;
}

std::string Parser::parse_operator_name() {
    expect(TokenKind::KwOperator, "expected 'operator'");
    const Token& op = peek();
    switch (op.kind) {
        case TokenKind::Plus: advance(); return "operator+";
        case TokenKind::Minus: advance(); return "operator-";
        case TokenKind::Star: advance(); return "operator*";
        case TokenKind::Slash: advance(); return "operator/";
        case TokenKind::Percent: advance(); return "operator%";
        case TokenKind::EqEq: advance(); return "operator==";
        case TokenKind::BangEq: advance(); return "operator!=";
        case TokenKind::Less: advance(); return "operator<";
        case TokenKind::LessEq: advance(); return "operator<=";
        case TokenKind::Greater: advance(); return "operator>";
        case TokenKind::GreaterEq: advance(); return "operator>=";
        case TokenKind::LessLess: advance(); return "operator<<";
        case TokenKind::GreaterGreater: advance(); return "operator>>";
        case TokenKind::PlusEq: advance(); return "operator+=";
        case TokenKind::MinusEq: advance(); return "operator-=";
        case TokenKind::Assign: advance(); return "operator=";
        case TokenKind::LBracket:
            advance();
            if (!expect(TokenKind::RBracket, "expected ']' in operator[]")) return "";
            return "operator[]";
        case TokenKind::LParen:
            advance();
            if (!expect(TokenKind::RParen, "expected ')' in operator()")) return "";
            return "operator()";
        case TokenKind::Arrow: advance(); return "operator->";
        case TokenKind::Bang: advance(); return "operator!";
        default:
            diags_.error(op.span, std::string("unsupported overloadable operator '") +
                                      op.lexeme + "'");
            return "";
    }
}

std::unique_ptr<Expr> Parser::parse_unary_expr() {
    const Token& tok = peek();

    // Speculative check for C-style cast: (Type)expr
    if (tok.kind == TokenKind::LParen && starts_type(1)) {
        auto saved = save();
        auto cp = diags_.checkpoint();
        advance();  // '('
        auto target = parse_type_id();
        if (target && diags_.error_count() == cp.err_count && match(TokenKind::RParen) &&
            can_start_unary_expr(peek().kind)) {
            auto operand = parse_unary_expr();
            if (!operand) return nullptr;
            SourceSpan sp = SourceSpan::merge(tok.span, operand->span);
            return std::make_unique<CastExpr>(sp, CastExpr::Kind::CStyle, std::move(target),
                                              std::move(operand));
        }
        restore(saved);
        diags_.restore(cp);
    }

    if (match(TokenKind::KwSizeof)) {
        SourceSpan start_span = tok.span;
        if (match(TokenKind::LParen)) {
            if (starts_type()) {
                auto saved = save();
                auto cp = diags_.checkpoint();
                auto t = parse_type_id();
                if (t && diags_.error_count() == cp.err_count && match(TokenKind::RParen)) {
                    return std::make_unique<SizeofExpr>(
                        SourceSpan::merge(start_span, previous().span), std::move(t), nullptr);
                }
                restore(saved);
                diags_.restore(cp);
            }
            auto e = parse_expr();
            if (!e) return nullptr;
            expect(TokenKind::RParen, "expected ')' after sizeof expression");
            return std::make_unique<SizeofExpr>(SourceSpan::merge(start_span, previous().span),
                                                nullptr, std::move(e));
        }
        auto e = parse_unary_expr();
        if (!e) return nullptr;
        return std::make_unique<SizeofExpr>(SourceSpan::merge(start_span, e->span), nullptr,
                                            std::move(e));
    }

    if (match(TokenKind::KwNew)) {
        SourceSpan start_span = tok.span;
        auto base = parse_base_type();
        if (!base) return nullptr;
        auto alloc_t = parse_ptr_ref_prefixes(std::move(base));
        std::unique_ptr<Expr> arr_sz;
        std::vector<std::unique_ptr<Expr>> args;
        bool has_parens = false;
        if (match(TokenKind::LBracket)) {
            arr_sz = parse_expr();
            if (!arr_sz) return nullptr;
            if (!expect(TokenKind::RBracket, "expected ']' after new array size")) return nullptr;
        } else if (match(TokenKind::LParen)) {
            has_parens = true;
            if (!check(TokenKind::RParen)) {
                while (true) {
                    auto arg = parse_assignment_expr();
                    if (!arg) return nullptr;
                    args.push_back(std::move(arg));
                    if (!match(TokenKind::Comma)) break;
                }
            }
            if (!expect(TokenKind::RParen, "expected ')' after new arguments")) return nullptr;
        }
        SourceSpan sp = SourceSpan::merge(start_span, previous().span);
        return std::make_unique<NewExpr>(sp, std::move(alloc_t), std::move(arr_sz),
                                         std::move(args), has_parens);
    }

    if (match(TokenKind::KwDelete)) {
        SourceSpan start_span = tok.span;
        bool is_arr = false;
        if (match(TokenKind::LBracket)) {
            if (!expect(TokenKind::RBracket, "expected ']' after 'delete['")) return nullptr;
            is_arr = true;
        }
        auto operand = parse_unary_expr();
        if (!operand) return nullptr;
        SourceSpan sp = SourceSpan::merge(start_span, operand->span);
        return std::make_unique<DeleteExpr>(sp, std::move(operand), is_arr);
    }

    if (match(TokenKind::Minus)) {
        auto sub = parse_unary_expr();
        if (!sub) return nullptr;
        return std::make_unique<UnaryExpr>(SourceSpan::merge(tok.span, sub->span), UnaryOp::Neg,
                                           std::move(sub));
    }
    if (match(TokenKind::Plus)) {
        auto sub = parse_unary_expr();
        if (!sub) return nullptr;
        return std::make_unique<UnaryExpr>(SourceSpan::merge(tok.span, sub->span), UnaryOp::Pos,
                                           std::move(sub));
    }
    if (match(TokenKind::Bang)) {
        auto sub = parse_unary_expr();
        if (!sub) return nullptr;
        return std::make_unique<UnaryExpr>(SourceSpan::merge(tok.span, sub->span),
                                           UnaryOp::LogicalNot, std::move(sub));
    }
    if (match(TokenKind::Tilde)) {
        auto sub = parse_unary_expr();
        if (!sub) return nullptr;
        return std::make_unique<UnaryExpr>(SourceSpan::merge(tok.span, sub->span), UnaryOp::BitNot,
                                           std::move(sub));
    }
    if (match(TokenKind::PlusPlus)) {
        auto sub = parse_unary_expr();
        if (!sub) return nullptr;
        return std::make_unique<UnaryExpr>(SourceSpan::merge(tok.span, sub->span), UnaryOp::PreInc,
                                           std::move(sub));
    }
    if (match(TokenKind::MinusMinus)) {
        auto sub = parse_unary_expr();
        if (!sub) return nullptr;
        return std::make_unique<UnaryExpr>(SourceSpan::merge(tok.span, sub->span), UnaryOp::PreDec,
                                           std::move(sub));
    }
    if (match(TokenKind::Amp)) {
        auto sub = parse_unary_expr();
        if (!sub) return nullptr;
        return std::make_unique<UnaryExpr>(SourceSpan::merge(tok.span, sub->span), UnaryOp::AddrOf,
                                           std::move(sub));
    }
    if (match(TokenKind::Star)) {
        auto sub = parse_unary_expr();
        if (!sub) return nullptr;
        return std::make_unique<UnaryExpr>(SourceSpan::merge(tok.span, sub->span), UnaryOp::Deref,
                                           std::move(sub));
    }
    return parse_postfix_expr();
}

std::unique_ptr<Expr> Parser::parse_postfix_expr() {
    auto expr = parse_primary_expr();
    if (!expr) return nullptr;

    while (!at_end()) {
        if (match(TokenKind::LParen)) {
            std::vector<std::unique_ptr<Expr>> args;
            if (!check(TokenKind::RParen)) {
                while (true) {
                    auto arg = parse_assignment_expr();
                    if (!arg) return nullptr;
                    args.push_back(std::move(arg));
                    if (!match(TokenKind::Comma)) {
                        break;
                    }
                }
            }
            expect(TokenKind::RParen, "expected ')' after function call arguments");
            std::string callee_name;
            if (auto* id = dynamic_cast<IdentifierExpr*>(expr.get())) {
                callee_name = id->name;
            }
            SourceSpan sp = SourceSpan::merge(expr->span, previous().span);
            expr = std::make_unique<CallExpr>(sp, std::move(callee_name), std::move(expr),
                                              std::move(args));
        } else if (match(TokenKind::LBracket)) {
            auto idx = parse_expr();
            if (!idx) return nullptr;
            expect(TokenKind::RBracket, "expected ']' after subscript index");
            SourceSpan sp = SourceSpan::merge(expr->span, previous().span);
            expr = std::make_unique<SubscriptExpr>(sp, std::move(expr), std::move(idx));
        } else if (match(TokenKind::Dot) || match(TokenKind::Arrow)) {
            bool is_arrow = (previous().kind == TokenKind::Arrow);
            if (!check(TokenKind::Identifier)) {
                diags_.error(peek().span, "expected member name after '.' or '->'");
                return nullptr;
            }
            Token mem = advance();
            if (match(TokenKind::LParen)) {
                std::vector<std::unique_ptr<Expr>> args;
                if (!check(TokenKind::RParen)) {
                    while (true) {
                        auto arg = parse_assignment_expr();
                        if (!arg) return nullptr;
                        args.push_back(std::move(arg));
                        if (!match(TokenKind::Comma)) break;
                    }
                }
                expect(TokenKind::RParen, "expected ')' after method call arguments");
                SourceSpan sp = SourceSpan::merge(expr->span, previous().span);
                expr = std::make_unique<MethodCallExpr>(sp, std::move(expr), mem.lexeme, is_arrow,
                                                        std::move(args));
            } else {
                SourceSpan sp = SourceSpan::merge(expr->span, mem.span);
                expr = std::make_unique<MemberAccessExpr>(sp, std::move(expr), mem.lexeme,
                                                          is_arrow);
            }
        } else if (check(TokenKind::Less) && dynamic_cast<const IdentifierExpr*>(expr.get())) {
            auto saved = save();
            auto cp = diags_.checkpoint();
            auto targs = parse_template_arg_list();
            if (diags_.error_count() == cp.err_count && !targs.empty() &&
                match(TokenKind::LParen)) {
                std::vector<std::unique_ptr<Expr>> args;
                if (!check(TokenKind::RParen)) {
                    while (true) {
                        auto arg = parse_assignment_expr();
                        if (!arg) return nullptr;
                        args.push_back(std::move(arg));
                        if (!match(TokenKind::Comma)) break;
                    }
                }
                expect(TokenKind::RParen, "expected ')' after function call arguments");
                std::string callee_name;
                if (auto* id = dynamic_cast<IdentifierExpr*>(expr.get())) {
                    callee_name = id->name;
                }
                SourceSpan sp = SourceSpan::merge(expr->span, previous().span);
                auto call = std::make_unique<CallExpr>(sp, std::move(callee_name), std::move(expr),
                                                       std::move(args));
                call->template_args = std::move(targs);
                expr = std::move(call);
            } else {
                restore(saved);
                diags_.restore(cp);
                break;
            }
        } else if (match(TokenKind::PlusPlus)) {
            SourceSpan sp = SourceSpan::merge(expr->span, previous().span);
            expr = std::make_unique<UnaryExpr>(sp, UnaryOp::PostInc, std::move(expr));
        } else if (match(TokenKind::MinusMinus)) {
            SourceSpan sp = SourceSpan::merge(expr->span, previous().span);
            expr = std::make_unique<UnaryExpr>(sp, UnaryOp::PostDec, std::move(expr));
        } else {
            break;
        }
    }
    return expr;
}

std::unique_ptr<Expr> Parser::parse_primary_expr() {
    const Token& tok = peek();
    if (match(TokenKind::IntLiteral)) {
        return std::make_unique<IntLiteralExpr>(tok.span, tok.int_value, tok.has_unsigned_suffix,
                                                tok.has_long_suffix, tok.has_long_long_suffix);
    }
    if (match(TokenKind::FloatLiteral)) {
        return std::make_unique<FloatLiteralExpr>(tok.span, tok.float_value);
    }
    if (match(TokenKind::CharLiteral)) {
        return std::make_unique<CharLiteralExpr>(tok.span, static_cast<char>(tok.int_value));
    }
    if (match(TokenKind::StringLiteral)) {
        std::string combined = tok.lexeme;
        SourceSpan full_sp = tok.span;
        while (check(TokenKind::StringLiteral)) {
            Token next = advance();
            combined += next.lexeme;
            full_sp = SourceSpan::merge(full_sp, next.span);
        }
        return std::make_unique<StringLiteralExpr>(full_sp, std::move(combined));
    }
    if (match(TokenKind::KwTrue)) {
        return std::make_unique<BoolLiteralExpr>(tok.span, true);
    }
    if (match(TokenKind::KwFalse)) {
        return std::make_unique<BoolLiteralExpr>(tok.span, false);
    }
    if (match(TokenKind::KwNullptr)) {
        return std::make_unique<NullptrExpr>(tok.span);
    }
    if (match(TokenKind::KwStaticCast)) {
        SourceSpan start_span = tok.span;
        expect(TokenKind::Less, "expected '<' after 'static_cast'");
        auto target = parse_type_id();
        if (!target) return nullptr;
        expect_template_gt("expected '>' after static_cast target type");
        expect(TokenKind::LParen, "expected '(' for static_cast operand");
        auto op = parse_expr();
        if (!op) return nullptr;
        expect(TokenKind::RParen, "expected ')' after static_cast operand");
        return std::make_unique<CastExpr>(SourceSpan::merge(start_span, previous().span),
                                          CastExpr::Kind::StaticCast, std::move(target),
                                          std::move(op));
    }
    if (match(TokenKind::KwThis)) {
        return std::make_unique<ThisExpr>(tok.span);
    }
    if (check(TokenKind::LBracket)) {
        return parse_lambda_expr();
    }
    if (starts_type()) {
        auto saved = save();
        auto cp = diags_.checkpoint();
        auto t = parse_base_type();
        if (t && diags_.error_count() == cp.err_count && match(TokenKind::LParen)) {
            std::vector<std::unique_ptr<Expr>> args;
            if (!check(TokenKind::RParen)) {
                while (true) {
                    auto arg = parse_assignment_expr();
                    if (!arg) return nullptr;
                    args.push_back(std::move(arg));
                    if (!match(TokenKind::Comma)) break;
                }
            }
            expect(TokenKind::RParen, "expected ')' after constructor arguments");
            return std::make_unique<ConstructExpr>(SourceSpan::merge(tok.span, previous().span),
                                                   std::move(t), std::move(args));
        }
        restore(saved);
        diags_.restore(cp);
    }
    if (check(TokenKind::Identifier) || check(TokenKind::ColonColon)) {
        SourceSpan start_sp = tok.span;
        bool is_global = match(TokenKind::ColonColon);
        std::vector<std::string> ns_parts;
        while (check(TokenKind::Identifier) && peek(1).kind == TokenKind::ColonColon) {
            ns_parts.push_back(advance().lexeme);
            advance();  // '::'
        }
        if (check(TokenKind::Identifier)) {
            Token id = advance();
            return std::make_unique<IdentifierExpr>(SourceSpan::merge(start_sp, id.span), id.lexeme,
                                                    std::move(ns_parts), is_global);
        }
        diags_.error(peek().span, "expected identifier after '::'");
        return nullptr;
    }
    if (match(TokenKind::LParen)) {
        auto inner = parse_expr();
        if (!inner) return nullptr;
        expect(TokenKind::RParen, "expected ')' after parenthesized expression");
        inner->span = SourceSpan::merge(tok.span, previous().span);
        return inner;
    }

    diags_.error(tok.span, std::string("expected expression, got ") + token_kind_name(tok.kind));
    return nullptr;
}

void Parser::parse_enum_into(DeclContainer target) {
    SourceSpan start_span = advance().span;  // 'enum'
    bool is_scoped = match(TokenKind::KwClass) || match(TokenKind::KwStruct);
    if (!check(TokenKind::Identifier)) {
        diags_.error(peek().span, "expected enum name");
        synchronize_top_level();
        return;
    }
    Token name_tok = advance();
    auto ed = std::make_unique<EnumDecl>();
    ed->name = name_tok.lexeme;
    ed->is_scoped = is_scoped;
    ed->namespace_path = namespace_stack_;
    register_alias_name(ed->name);

    if (match(TokenKind::Colon)) {
        ed->underlying_type = parse_type_id();
        if (!ed->underlying_type) {
            synchronize_top_level();
            return;
        }
    }

    if (!expect(TokenKind::LBrace, "expected '{' after enum header")) {
        synchronize_top_level();
        return;
    }
    while (!at_end() && !check(TokenKind::RBrace)) {
        if (!check(TokenKind::Identifier)) {
            diags_.error(peek().span, "expected enumerator name");
            synchronize_top_level();
            return;
        }
        Token etok = advance();
        Enumerator e;
        e.span = etok.span;
        e.name = etok.lexeme;
        if (match(TokenKind::Assign)) {
            e.value = parse_assignment_expr();
            if (!e.value) {
                synchronize_top_level();
                return;
            }
            e.span = SourceSpan::merge(etok.span, e.value->span);
        }
        ed->enumerators.push_back(std::move(e));
        if (!match(TokenKind::Comma)) {
            break;
        }
    }
    expect(TokenKind::RBrace, "expected '}' after enumerators");
    expect(TokenKind::Semicolon, "expected ';' after enum declaration");
    ed->span = SourceSpan::merge(start_span, previous().span);
    target.enums.push_back(std::move(ed));
}

std::unique_ptr<Expr> Parser::parse_lambda_expr() {
    SourceSpan start_span = advance().span;  // '['
    auto lam = std::make_unique<LambdaExpr>();

    if (!check(TokenKind::RBracket)) {
        bool first = true;
        while (!at_end() && !check(TokenKind::RBracket)) {
            if (first && match(TokenKind::Assign)) {
                lam->capture_default = CaptureDefault::ByValue;
            } else if (first && check(TokenKind::Amp) &&
                       (peek(1).kind == TokenKind::RBracket || peek(1).kind == TokenKind::Comma)) {
                advance();
                lam->capture_default = CaptureDefault::ByRef;
            } else {
                bool by_ref = match(TokenKind::Amp);
                if (!check(TokenKind::Identifier)) {
                    diags_.error(peek().span, "expected identifier in lambda capture list");
                    return nullptr;
                }
                Token ctok = advance();
                LambdaCapture cap;
                cap.span = ctok.span;
                cap.name = ctok.lexeme;
                cap.by_ref = by_ref;
                lam->captures.push_back(std::move(cap));
            }
            first = false;
            if (!match(TokenKind::Comma)) {
                break;
            }
        }
    }
    if (!expect(TokenKind::RBracket, "expected ']' after lambda capture list")) {
        return nullptr;
    }

    if (match(TokenKind::LParen)) {
        if (!check(TokenKind::RParen)) {
            if (check(TokenKind::KwVoid) && peek(1).kind == TokenKind::RParen) {
                advance();
            } else {
                while (true) {
                    SourceSpan pstart = peek().span;
                    auto pbase = parse_base_type();
                    if (!pbase) return nullptr;
                    auto ptype = parse_ptr_ref_prefixes(std::move(pbase));
                    std::string pname;
                    SourceSpan pend = previous().span;
                    if (check(TokenKind::Identifier)) {
                        Token pt = advance();
                        pname = pt.lexeme;
                        pend = pt.span;
                    }
                    ptype = parse_array_suffixes(std::move(ptype));
                    if (!ptype) return nullptr;
                    std::unique_ptr<Expr> def_val;
                    if (match(TokenKind::Assign)) {
                        def_val = parse_assignment_expr();
                        if (!def_val) return nullptr;
                        pend = def_val->span;
                    }
                    lam->params.push_back(ParamDecl{SourceSpan::merge(pstart, pend),
                                                    std::move(ptype), std::move(pname),
                                                    std::move(def_val), nullptr});
                    if (!match(TokenKind::Comma)) break;
                }
            }
        }
        if (!expect(TokenKind::RParen, "expected ')' after lambda parameters")) {
            return nullptr;
        }
    }

    lam->is_mutable = match(TokenKind::KwMutable);
    if (match(TokenKind::Arrow)) {
        lam->return_type = parse_type_id();
        if (!lam->return_type) return nullptr;
    }

    lam->body = parse_block();
    if (!lam->body) return nullptr;
    lam->span = SourceSpan::merge(start_span, previous().span);
    return lam;
}

}  // namespace cppc
