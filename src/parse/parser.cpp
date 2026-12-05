#include "parse/parser.hpp"

#include <optional>

namespace cppc {

namespace {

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
    return peek().kind == kind;
}

bool Parser::at_end() const {
    return peek().kind == TokenKind::Eof;
}

const Token& Parser::advance() {
    if (!at_end()) {
        ++pos_;
    }
    return previous();
}

bool Parser::match(TokenKind kind) {
    if (check(kind)) {
        advance();
        return true;
    }
    return false;
}

bool Parser::expect(TokenKind kind, const std::string& msg) {
    if (check(kind)) {
        advance();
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
        if (starts_type() || check(TokenKind::KwExtern)) {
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
            case TokenKind::KwInt:
            case TokenKind::KwBool:
            case TokenKind::KwVoid:
                return;
            default:
                advance();
                break;
        }
    }
}

bool Parser::starts_type() const {
    switch (peek().kind) {
        case TokenKind::KwVoid:
        case TokenKind::KwBool:
        case TokenKind::KwInt:
            return true;
        default:
            return false;
    }
}

std::unique_ptr<TypeExpr> Parser::parse_type() {
    const Token& tok = peek();
    if (match(TokenKind::KwVoid)) {
        return std::make_unique<BuiltinTypeExpr>(tok.span, BuiltinTypeExpr::Kind::Void);
    }
    if (match(TokenKind::KwBool)) {
        return std::make_unique<BuiltinTypeExpr>(tok.span, BuiltinTypeExpr::Kind::Bool);
    }
    if (match(TokenKind::KwInt)) {
        return std::make_unique<BuiltinTypeExpr>(tok.span, BuiltinTypeExpr::Kind::Int);
    }
    diags_.error(tok.span, std::string("expected type specifier, got ") + token_kind_name(tok.kind));
    return nullptr;
}

std::unique_ptr<TranslationUnit> Parser::parse_translation_unit() {
    auto tu = std::make_unique<TranslationUnit>();
    while (!at_end()) {
        parse_top_level_into(*tu, false);
    }
    return tu;
}

void Parser::parse_top_level_into(TranslationUnit& tu, bool is_extern_c) {
    if (match(TokenKind::Semicolon)) {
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
                parse_top_level_into(tu, true);
            }
            expect(TokenKind::RBrace, "expected '}' to close extern \"C\" block");
            return;
        }
        auto fn = parse_function_decl(true);
        if (fn) {
            tu.functions.push_back(std::move(fn));
        } else {
            synchronize_top_level();
        }
        return;
    }

    auto fn = parse_function_decl(is_extern_c);
    if (fn) {
        tu.functions.push_back(std::move(fn));
    } else {
        synchronize_top_level();
    }
}

std::unique_ptr<FunctionDecl> Parser::parse_function_decl(bool is_extern_c) {
    SourceSpan start_span = peek().span;
    auto ret_type = parse_type();
    if (!ret_type) {
        return nullptr;
    }

    if (!check(TokenKind::Identifier)) {
        diags_.error(peek().span, std::string("expected function name, got ") + token_kind_name(peek().kind));
        return nullptr;
    }
    Token name_tok = advance();

    if (!expect(TokenKind::LParen, "expected '(' after function name")) {
        return nullptr;
    }

    std::vector<ParamDecl> params;
    if (!check(TokenKind::RParen)) {
        // Handle C-style fn(void)
        if (check(TokenKind::KwVoid) && peek(1).kind == TokenKind::RParen) {
            advance();
        } else {
            while (true) {
                SourceSpan pstart = peek().span;
                auto ptype = parse_type();
                if (!ptype) {
                    return nullptr;
                }
                std::string pname;
                SourceSpan pend = previous().span;
                if (check(TokenKind::Identifier)) {
                    Token pt = advance();
                    pname = pt.lexeme;
                    pend = pt.span;
                }
                params.push_back(ParamDecl{SourceSpan::merge(pstart, pend), std::move(ptype),
                                           std::move(pname), nullptr});
                if (!match(TokenKind::Comma)) {
                    break;
                }
            }
        }
    }

    if (!expect(TokenKind::RParen, "expected ')' after parameter list")) {
        return nullptr;
    }

    auto fn = std::make_unique<FunctionDecl>();
    fn->return_type = std::move(ret_type);
    fn->name = name_tok.lexeme;
    fn->params = std::move(params);
    fn->is_extern_c = is_extern_c;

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
    return std::make_unique<BlockStmt>(SourceSpan::merge(start_span, previous().span), std::move(stmts));
}

std::unique_ptr<Stmt> Parser::parse_stmt() {
    if (check(TokenKind::LBrace)) {
        return parse_block();
    }
    if (starts_type()) {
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
    return std::make_unique<ExprStmt>(SourceSpan::merge(start_span, previous().span), std::move(expr));
}

std::unique_ptr<Stmt> Parser::parse_var_decl_stmt(bool expect_semicolon) {
    SourceSpan start_span = peek().span;
    auto type = parse_type();
    if (!type) {
        return nullptr;
    }

    std::vector<VarDeclItem> items;
    while (true) {
        if (!check(TokenKind::Identifier)) {
            diags_.error(peek().span, "expected variable name in declaration");
            return nullptr;
        }
        Token name_tok = advance();
        std::unique_ptr<Expr> init;
        SourceSpan end_span = name_tok.span;
        if (match(TokenKind::Assign)) {
            init = parse_assignment_expr();
            if (!init) {
                return nullptr;
            }
            end_span = init->span;
        }
        items.push_back(VarDeclItem{SourceSpan::merge(name_tok.span, end_span), name_tok.lexeme,
                                    std::move(init), nullptr});
        if (!match(TokenKind::Comma)) {
            break;
        }
    }

    if (expect_semicolon) {
        expect(TokenKind::Semicolon, "expected ';' after variable declaration");
    }
    return std::make_unique<VarDeclStmt>(SourceSpan::merge(start_span, previous().span),
                                         std::move(type), std::move(items));
}

std::unique_ptr<Stmt> Parser::parse_if_stmt() {
    SourceSpan start_span = advance().span;  // 'if'
    expect(TokenKind::LParen, "expected '(' after 'if'");
    auto cond = parse_expr();
    if (!cond) {
        return nullptr;
    }
    expect(TokenKind::RParen, "expected ')' after 'if' condition");
    auto then_br = parse_stmt();
    if (!then_br) {
        return nullptr;
    }
    std::unique_ptr<Stmt> else_br;
    if (match(TokenKind::KwElse)) {
        else_br = parse_stmt();
        if (!else_br) {
            return nullptr;
        }
    }
    return std::make_unique<IfStmt>(SourceSpan::merge(start_span, previous().span), std::move(cond),
                                    std::move(then_br), std::move(else_br));
}

std::unique_ptr<Stmt> Parser::parse_while_stmt() {
    SourceSpan start_span = advance().span;  // 'while'
    expect(TokenKind::LParen, "expected '(' after 'while'");
    auto cond = parse_expr();
    if (!cond) {
        return nullptr;
    }
    expect(TokenKind::RParen, "expected ')' after 'while' condition");
    auto body = parse_stmt();
    if (!body) {
        return nullptr;
    }
    return std::make_unique<WhileStmt>(SourceSpan::merge(start_span, previous().span),
                                       std::move(cond), std::move(body));
}

std::unique_ptr<Stmt> Parser::parse_do_while_stmt() {
    SourceSpan start_span = advance().span;  // 'do'
    auto body = parse_stmt();
    if (!body) {
        return nullptr;
    }
    expect(TokenKind::KwWhile, "expected 'while' after 'do' body");
    expect(TokenKind::LParen, "expected '(' after 'while'");
    auto cond = parse_expr();
    if (!cond) {
        return nullptr;
    }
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
        init = parse_var_decl_stmt(true);
        if (!init) {
            return nullptr;
        }
    } else {
        SourceSpan isp = peek().span;
        auto e = parse_expr();
        if (!e) {
            return nullptr;
        }
        expect(TokenKind::Semicolon, "expected ';' after 'for' initializer");
        init = std::make_unique<ExprStmt>(SourceSpan::merge(isp, previous().span), std::move(e));
    }

    std::unique_ptr<Expr> cond;
    if (!check(TokenKind::Semicolon)) {
        cond = parse_expr();
        if (!cond) {
            return nullptr;
        }
    }
    expect(TokenKind::Semicolon, "expected ';' after 'for' condition");

    std::unique_ptr<Expr> step;
    if (!check(TokenKind::RParen)) {
        step = parse_expr();
        if (!step) {
            return nullptr;
        }
    }
    expect(TokenKind::RParen, "expected ')' after 'for' clauses");

    auto body = parse_stmt();
    if (!body) {
        return nullptr;
    }
    return std::make_unique<ForStmt>(SourceSpan::merge(start_span, previous().span),
                                     std::move(init), std::move(cond), std::move(step),
                                     std::move(body));
}

std::unique_ptr<Stmt> Parser::parse_return_stmt() {
    SourceSpan start_span = advance().span;  // 'return'
    std::unique_ptr<Expr> value;
    if (!check(TokenKind::Semicolon)) {
        value = parse_expr();
        if (!value) {
            return nullptr;
        }
    }
    expect(TokenKind::Semicolon, "expected ';' after 'return'");
    return std::make_unique<ReturnStmt>(SourceSpan::merge(start_span, previous().span),
                                        std::move(value));
}

std::unique_ptr<Expr> Parser::parse_assignment_expr() {
    // Precedence 2 skips Comma (precedence 1)
    return parse_expr(2);
}

std::unique_ptr<Expr> Parser::parse_expr(int min_prec) {
    auto lhs = parse_unary_expr();
    if (!lhs) {
        return nullptr;
    }

    while (!at_end()) {
        TokenKind kind = peek().kind;
        int prec = get_binary_precedence(kind);
        if (prec < min_prec) {
            break;
        }

        if (kind == TokenKind::Question) {
            advance();  // '?'
            auto then_e = parse_expr(0);  // inside ? : full expression allowed
            if (!then_e) {
                return nullptr;
            }
            if (!expect(TokenKind::Colon, "expected ':' in ternary conditional expression")) {
                return nullptr;
            }
            auto else_e = parse_expr(prec);  // right-associative
            if (!else_e) {
                return nullptr;
            }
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
        if (!rhs) {
            return nullptr;
        }
        SourceSpan sp = SourceSpan::merge(lhs->span, rhs->span);
        lhs = std::make_unique<BinaryExpr>(sp, *bop, std::move(lhs), std::move(rhs));
    }

    return lhs;
}

std::unique_ptr<Expr> Parser::parse_unary_expr() {
    const Token& tok = peek();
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
    return parse_postfix_expr();
}

std::unique_ptr<Expr> Parser::parse_postfix_expr() {
    auto expr = parse_primary_expr();
    if (!expr) {
        return nullptr;
    }

    while (!at_end()) {
        if (match(TokenKind::LParen)) {
            std::vector<std::unique_ptr<Expr>> args;
            if (!check(TokenKind::RParen)) {
                while (true) {
                    auto arg = parse_assignment_expr();
                    if (!arg) {
                        return nullptr;
                    }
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
        return std::make_unique<IntLiteralExpr>(tok.span, static_cast<int64_t>(tok.int_value));
    }
    if (match(TokenKind::KwTrue)) {
        return std::make_unique<BoolLiteralExpr>(tok.span, true);
    }
    if (match(TokenKind::KwFalse)) {
        return std::make_unique<BoolLiteralExpr>(tok.span, false);
    }
    if (match(TokenKind::Identifier)) {
        return std::make_unique<IdentifierExpr>(tok.span, tok.lexeme);
    }
    if (match(TokenKind::LParen)) {
        auto inner = parse_expr();
        if (!inner) {
            return nullptr;
        }
        expect(TokenKind::RParen, "expected ')' after parenthesized expression");
        inner->span = SourceSpan::merge(tok.span, previous().span);
        return inner;
    }

    diags_.error(tok.span, std::string("expected expression, got ") + token_kind_name(tok.kind));
    return nullptr;
}

}  // namespace cppc
