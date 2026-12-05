#pragma once

#include "common/source_manager.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace cppc {

class Type;
struct Symbol;
struct FunctionDecl;

// ============================================================
// Type Expressions (AST representation of written types)
// ============================================================

struct TypeExpr {
    SourceSpan span{};
    virtual ~TypeExpr() = default;
};

struct BuiltinTypeExpr : TypeExpr {
    enum class Kind {
        Void,
        Bool,
        Int,
    };
    Kind kind;

    BuiltinTypeExpr(SourceSpan s, Kind k) : kind(k) { span = s; }
};

struct NamedTypeExpr : TypeExpr {
    std::string name;

    NamedTypeExpr(SourceSpan s, std::string n) : name(std::move(n)) { span = s; }
};

// ============================================================
// Expressions
// ============================================================

struct Expr {
    SourceSpan span{};
    const Type* resolved_type = nullptr;
    virtual ~Expr() = default;
};

struct IntLiteralExpr : Expr {
    int64_t value;

    IntLiteralExpr(SourceSpan s, int64_t v) : value(v) { span = s; }
};

struct BoolLiteralExpr : Expr {
    bool value;

    BoolLiteralExpr(SourceSpan s, bool v) : value(v) { span = s; }
};

struct IdentifierExpr : Expr {
    std::string name;
    Symbol* resolved_symbol = nullptr;

    IdentifierExpr(SourceSpan s, std::string n) : name(std::move(n)) { span = s; }
};

enum class UnaryOp {
    Neg,
    Pos,
    LogicalNot,
    BitNot,
    PreInc,
    PreDec,
    PostInc,
    PostDec,
};

struct UnaryExpr : Expr {
    UnaryOp op;
    std::unique_ptr<Expr> operand;

    UnaryExpr(SourceSpan s, UnaryOp o, std::unique_ptr<Expr> expr)
        : op(o), operand(std::move(expr)) {
        span = s;
    }
};

enum class BinaryOp {
    Add,
    Sub,
    Mul,
    Div,
    Mod,
    BitAnd,
    BitOr,
    BitXor,
    Shl,
    Shr,
    Eq,
    Ne,
    Lt,
    Le,
    Gt,
    Ge,
    LogicalAnd,
    LogicalOr,
    Assign,
    AddAssign,
    SubAssign,
    MulAssign,
    DivAssign,
    ModAssign,
    BitAndAssign,
    BitOrAssign,
    BitXorAssign,
    ShlAssign,
    ShrAssign,
    Comma,
};

struct BinaryExpr : Expr {
    BinaryOp op;
    std::unique_ptr<Expr> lhs;
    std::unique_ptr<Expr> rhs;

    BinaryExpr(SourceSpan s, BinaryOp o, std::unique_ptr<Expr> l, std::unique_ptr<Expr> r)
        : op(o), lhs(std::move(l)), rhs(std::move(r)) {
        span = s;
    }
};

struct TernaryExpr : Expr {
    std::unique_ptr<Expr> cond;
    std::unique_ptr<Expr> then_expr;
    std::unique_ptr<Expr> else_expr;

    TernaryExpr(SourceSpan s, std::unique_ptr<Expr> c, std::unique_ptr<Expr> t, std::unique_ptr<Expr> e)
        : cond(std::move(c)), then_expr(std::move(t)), else_expr(std::move(e)) {
        span = s;
    }
};

struct CallExpr : Expr {
    std::string callee_name;
    std::unique_ptr<Expr> callee;
    std::vector<std::unique_ptr<Expr>> args;
    FunctionDecl* resolved_callee = nullptr;

    CallExpr(SourceSpan s, std::string name, std::unique_ptr<Expr> c,
             std::vector<std::unique_ptr<Expr>> a)
        : callee_name(std::move(name)), callee(std::move(c)), args(std::move(a)) {
        span = s;
    }
};

// ============================================================
// Statements
// ============================================================

struct Stmt {
    SourceSpan span{};
    virtual ~Stmt() = default;
};

struct BlockStmt : Stmt {
    std::vector<std::unique_ptr<Stmt>> stmts;

    BlockStmt(SourceSpan s, std::vector<std::unique_ptr<Stmt>> st) : stmts(std::move(st)) {
        span = s;
    }
};

struct VarDeclItem {
    SourceSpan span{};
    std::string name;
    std::unique_ptr<Expr> init;
    Symbol* resolved_symbol = nullptr;
};

struct VarDeclStmt : Stmt {
    std::unique_ptr<TypeExpr> type;
    std::vector<VarDeclItem> items;

    VarDeclStmt(SourceSpan s, std::unique_ptr<TypeExpr> t, std::vector<VarDeclItem> it)
        : type(std::move(t)), items(std::move(it)) {
        span = s;
    }
};

struct ExprStmt : Stmt {
    std::unique_ptr<Expr> expr;  // nullptr for empty ';' statement

    ExprStmt(SourceSpan s, std::unique_ptr<Expr> e) : expr(std::move(e)) { span = s; }
};

struct IfStmt : Stmt {
    std::unique_ptr<Expr> cond;
    std::unique_ptr<Stmt> then_branch;
    std::unique_ptr<Stmt> else_branch;

    IfStmt(SourceSpan s, std::unique_ptr<Expr> c, std::unique_ptr<Stmt> t,
           std::unique_ptr<Stmt> e)
        : cond(std::move(c)), then_branch(std::move(t)), else_branch(std::move(e)) {
        span = s;
    }
};

struct WhileStmt : Stmt {
    std::unique_ptr<Expr> cond;
    std::unique_ptr<Stmt> body;

    WhileStmt(SourceSpan s, std::unique_ptr<Expr> c, std::unique_ptr<Stmt> b)
        : cond(std::move(c)), body(std::move(b)) {
        span = s;
    }
};

struct DoWhileStmt : Stmt {
    std::unique_ptr<Stmt> body;
    std::unique_ptr<Expr> cond;

    DoWhileStmt(SourceSpan s, std::unique_ptr<Stmt> b, std::unique_ptr<Expr> c)
        : body(std::move(b)), cond(std::move(c)) {
        span = s;
    }
};

struct ForStmt : Stmt {
    std::unique_ptr<Stmt> init;  // VarDeclStmt, ExprStmt, or nullptr
    std::unique_ptr<Expr> cond;
    std::unique_ptr<Expr> step;
    std::unique_ptr<Stmt> body;

    ForStmt(SourceSpan s, std::unique_ptr<Stmt> i, std::unique_ptr<Expr> c,
            std::unique_ptr<Expr> st, std::unique_ptr<Stmt> b)
        : init(std::move(i)), cond(std::move(c)), step(std::move(st)), body(std::move(b)) {
        span = s;
    }
};

struct BreakStmt : Stmt {
    explicit BreakStmt(SourceSpan s) { span = s; }
};

struct ContinueStmt : Stmt {
    explicit ContinueStmt(SourceSpan s) { span = s; }
};

struct ReturnStmt : Stmt {
    std::unique_ptr<Expr> value;

    ReturnStmt(SourceSpan s, std::unique_ptr<Expr> v) : value(std::move(v)) { span = s; }
};

// ============================================================
// Declarations
// ============================================================

struct ParamDecl {
    SourceSpan span{};
    std::unique_ptr<TypeExpr> type;
    std::string name;
    Symbol* resolved_symbol = nullptr;
};

struct FunctionDecl {
    SourceSpan span{};
    std::unique_ptr<TypeExpr> return_type;
    std::string name;
    std::vector<ParamDecl> params;
    std::unique_ptr<BlockStmt> body;  // nullptr for forward declaration / prototype
    bool is_extern_c = false;
    const Type* resolved_type = nullptr;
    std::string mangled_name;
};

struct TranslationUnit {
    std::vector<std::unique_ptr<FunctionDecl>> functions;
};

}  // namespace cppc
