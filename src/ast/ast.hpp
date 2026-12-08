#pragma once

#include "common/source_manager.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace cppc {

class Type;
class EnumType;
class StructType;
struct FieldInfo;
struct Symbol;
struct FunctionDecl;
struct StructDecl;
struct Expr;

// ============================================================
// Type Expressions (AST representation of written types)
// ============================================================

struct TypeExpr {
    SourceSpan span{};
    virtual ~TypeExpr() = default;
};

struct TemplateParam {
    enum class Kind {
        Type,
        NonTypeInt,
    };
    SourceSpan span{};
    Kind kind = Kind::Type;
    std::string name;
};

struct TemplateArg {
    bool is_type = true;
    std::unique_ptr<TypeExpr> type_arg;
    std::unique_ptr<Expr> expr_arg;

    TemplateArg();
    ~TemplateArg();
    TemplateArg(TemplateArg&&) noexcept;
    TemplateArg& operator=(TemplateArg&&) noexcept;
};

struct BuiltinTypeExpr : TypeExpr {
    enum class Kind {
        Void,
        Bool,
        Char,
        UChar,
        Short,
        UShort,
        Int,
        UInt,
        Long,
        ULong,
        LongLong,
        ULongLong,
        Double,
    };
    Kind kind;

    BuiltinTypeExpr(SourceSpan s, Kind k) : kind(k) { span = s; }
};

struct NamedTypeExpr : TypeExpr {
    std::vector<std::string> ns_parts;
    bool is_global_qualified = false;
    std::string name;
    std::vector<TemplateArg> template_args;

    NamedTypeExpr(SourceSpan s, std::string n, std::vector<std::string> ns = {},
                  bool global_qual = false, std::vector<TemplateArg> targs = {})
        : ns_parts(std::move(ns)),
          is_global_qualified(global_qual),
          name(std::move(n)),
          template_args(std::move(targs)) {
        span = s;
    }
};

struct ResolvedTypeExpr : TypeExpr {
    const Type* resolved = nullptr;

    ResolvedTypeExpr(SourceSpan s, const Type* t) : resolved(t) { span = s; }
};

struct AutoTypeExpr : TypeExpr {
    explicit AutoTypeExpr(SourceSpan s) { span = s; }
};

struct QualTypeExpr : TypeExpr {
    bool is_const = true;
    std::unique_ptr<TypeExpr> inner;

    QualTypeExpr(SourceSpan s, bool c, std::unique_ptr<TypeExpr> in)
        : is_const(c), inner(std::move(in)) {
        span = s;
    }
};

struct PointerTypeExpr : TypeExpr {
    std::unique_ptr<TypeExpr> pointee;

    PointerTypeExpr(SourceSpan s, std::unique_ptr<TypeExpr> p) : pointee(std::move(p)) {
        span = s;
    }
};

struct ReferenceTypeExpr : TypeExpr {
    std::unique_ptr<TypeExpr> pointee;
    bool is_rvalue = false;

    ReferenceTypeExpr(SourceSpan s, std::unique_ptr<TypeExpr> p, bool rval = false)
        : pointee(std::move(p)), is_rvalue(rval) {
        span = s;
    }
};

struct ArrayTypeExpr : TypeExpr {
    std::unique_ptr<TypeExpr> element;
    std::optional<uint64_t> size;
    std::string size_param;

    ArrayTypeExpr(SourceSpan s, std::unique_ptr<TypeExpr> elem, std::optional<uint64_t> sz,
                  std::string sparam = {})
        : element(std::move(elem)), size(sz), size_param(std::move(sparam)) {
        span = s;
    }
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
    uint64_t value;
    bool is_unsigned = false;
    bool is_long = false;
    bool is_long_long = false;

    IntLiteralExpr(SourceSpan s, uint64_t v, bool u = false, bool l = false, bool ll = false)
        : value(v), is_unsigned(u), is_long(l), is_long_long(ll) {
        span = s;
    }
};

struct FloatLiteralExpr : Expr {
    double value;

    FloatLiteralExpr(SourceSpan s, double v) : value(v) { span = s; }
};

struct CharLiteralExpr : Expr {
    char value;

    CharLiteralExpr(SourceSpan s, char v) : value(v) { span = s; }
};

struct StringLiteralExpr : Expr {
    std::string value;

    StringLiteralExpr(SourceSpan s, std::string v) : value(std::move(v)) { span = s; }
};

struct BoolLiteralExpr : Expr {
    bool value;

    BoolLiteralExpr(SourceSpan s, bool v) : value(v) { span = s; }
};

struct NullptrExpr : Expr {
    explicit NullptrExpr(SourceSpan s) { span = s; }
};

struct IdentifierExpr : Expr {
    std::vector<std::string> ns_parts;
    bool is_global_qualified = false;
    std::string name;
    Symbol* resolved_symbol = nullptr;
    const FieldInfo* resolved_member_field = nullptr;
    std::optional<int64_t> resolved_enum_value;

    IdentifierExpr(SourceSpan s, std::string n, std::vector<std::string> ns = {},
                   bool global_qual = false)
        : ns_parts(std::move(ns)), is_global_qualified(global_qual), name(std::move(n)) {
        span = s;
    }
};

struct ThisExpr : Expr {
    explicit ThisExpr(SourceSpan s) { span = s; }
};

struct MemberAccessExpr : Expr {
    std::unique_ptr<Expr> object;
    std::string member_name;
    bool is_arrow = false;
    const FieldInfo* resolved_field = nullptr;
    FunctionDecl* resolved_arrow_op = nullptr;

    MemberAccessExpr(SourceSpan s, std::unique_ptr<Expr> obj, std::string name, bool arrow)
        : object(std::move(obj)), member_name(std::move(name)), is_arrow(arrow) {
        span = s;
    }
};

struct MethodCallExpr : Expr {
    std::unique_ptr<Expr> object;
    std::string method_name;
    bool is_arrow = false;
    std::vector<std::unique_ptr<Expr>> args;
    FunctionDecl* resolved_method = nullptr;
    FunctionDecl* resolved_arrow_op = nullptr;
    bool is_nonvirtual_call = false;

    MethodCallExpr(SourceSpan s, std::unique_ptr<Expr> obj, std::string name, bool arrow,
                   std::vector<std::unique_ptr<Expr>> a)
        : object(std::move(obj)),
          method_name(std::move(name)),
          is_arrow(arrow),
          args(std::move(a)) {
        span = s;
    }
};

struct ConstructExpr : Expr {
    std::unique_ptr<TypeExpr> type;
    std::vector<std::unique_ptr<Expr>> args;
    FunctionDecl* resolved_ctor = nullptr;

    ConstructExpr(SourceSpan s, std::unique_ptr<TypeExpr> t, std::vector<std::unique_ptr<Expr>> a)
        : type(std::move(t)), args(std::move(a)) {
        span = s;
    }
};

struct NewExpr : Expr {
    std::unique_ptr<TypeExpr> alloc_type;
    std::unique_ptr<Expr> array_size;
    std::vector<std::unique_ptr<Expr>> args;
    bool has_parens = false;
    const Type* elem_type = nullptr;
    FunctionDecl* resolved_ctor = nullptr;

    NewExpr(SourceSpan s, std::unique_ptr<TypeExpr> t, std::unique_ptr<Expr> arr_sz,
            std::vector<std::unique_ptr<Expr>> a, bool parens = false)
        : alloc_type(std::move(t)),
          array_size(std::move(arr_sz)),
          args(std::move(a)),
          has_parens(parens) {
        span = s;
    }
};

struct DeleteExpr : Expr {
    std::unique_ptr<Expr> expr;
    bool is_array = false;
    const Type* elem_type = nullptr;
    FunctionDecl* resolved_dtor = nullptr;

    DeleteExpr(SourceSpan s, std::unique_ptr<Expr> e, bool arr)
        : expr(std::move(e)), is_array(arr) {
        span = s;
    }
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
    AddrOf,
    Deref,
};

struct UnaryExpr : Expr {
    UnaryOp op;
    std::unique_ptr<Expr> operand;
    FunctionDecl* resolved_operator = nullptr;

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
    FunctionDecl* resolved_operator = nullptr;
    bool is_member_operator = false;

    BinaryExpr(SourceSpan s, BinaryOp o, std::unique_ptr<Expr> l, std::unique_ptr<Expr> r)
        : op(o), lhs(std::move(l)), rhs(std::move(r)) {
        span = s;
    }
};

struct TernaryExpr : Expr {
    std::unique_ptr<Expr> cond;
    std::unique_ptr<Expr> then_expr;
    std::unique_ptr<Expr> else_expr;

    TernaryExpr(SourceSpan s, std::unique_ptr<Expr> c, std::unique_ptr<Expr> t,
                std::unique_ptr<Expr> e)
        : cond(std::move(c)), then_expr(std::move(t)), else_expr(std::move(e)) {
        span = s;
    }
};

struct CallExpr : Expr {
    std::string callee_name;
    std::unique_ptr<Expr> callee;
    std::vector<TemplateArg> template_args;
    std::vector<std::unique_ptr<Expr>> args;
    FunctionDecl* resolved_callee = nullptr;
    bool is_implicit_this_call = false;
    bool is_functor_call = false;
    bool is_nonvirtual_call = false;

    CallExpr(SourceSpan s, std::string name, std::unique_ptr<Expr> c,
             std::vector<std::unique_ptr<Expr>> a)
        : callee_name(std::move(name)), callee(std::move(c)), args(std::move(a)) {
        span = s;
    }
};

struct SubscriptExpr : Expr {
    std::unique_ptr<Expr> base;
    std::unique_ptr<Expr> index;
    FunctionDecl* resolved_operator = nullptr;
    bool is_member_operator = false;

    SubscriptExpr(SourceSpan s, std::unique_ptr<Expr> b, std::unique_ptr<Expr> idx)
        : base(std::move(b)), index(std::move(idx)) {
        span = s;
    }
};

struct CastExpr : Expr {
    enum class Kind {
        CStyle,
        StaticCast,
    };
    Kind kind;
    std::unique_ptr<TypeExpr> target_type;
    std::unique_ptr<Expr> operand;

    CastExpr(SourceSpan s, Kind k, std::unique_ptr<TypeExpr> t, std::unique_ptr<Expr> op)
        : kind(k), target_type(std::move(t)), operand(std::move(op)) {
        span = s;
    }
};

struct SizeofExpr : Expr {
    std::unique_ptr<TypeExpr> type_arg;
    std::unique_ptr<Expr> expr_arg;
    uint64_t evaluated_size = 0;

    SizeofExpr(SourceSpan s, std::unique_ptr<TypeExpr> t, std::unique_ptr<Expr> e)
        : type_arg(std::move(t)), expr_arg(std::move(e)) {
        span = s;
    }
};

struct InitListExpr : Expr {
    std::vector<std::unique_ptr<Expr>> elements;

    InitListExpr(SourceSpan s, std::vector<std::unique_ptr<Expr>> elems)
        : elements(std::move(elems)) {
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
    std::unique_ptr<TypeExpr> type;
    std::string name;
    std::unique_ptr<Expr> init;
    std::vector<std::unique_ptr<Expr>> ctor_args;
    bool is_direct_init = false;
    bool is_static = false;
    std::string static_mangled_name;
    std::string static_guard_name;
    FunctionDecl* resolved_ctor = nullptr;
    Symbol* resolved_symbol = nullptr;
};

struct VarDeclStmt : Stmt {
    std::vector<VarDeclItem> items;

    VarDeclStmt(SourceSpan s, std::vector<VarDeclItem> it) : items(std::move(it)) { span = s; }
};

struct TypeAliasDecl {
    SourceSpan span{};
    std::string name;
    std::unique_ptr<TypeExpr> target_type;
};

struct TypeAliasStmt : Stmt {
    TypeAliasDecl alias;

    TypeAliasStmt(SourceSpan s, TypeAliasDecl a) : alias(std::move(a)) { span = s; }
};

struct UsingNamespaceDecl {
    SourceSpan span{};
    std::vector<std::string> ns_parts;
    bool is_global_qualified = false;
};

struct UsingNamespaceStmt : Stmt {
    UsingNamespaceDecl directive;

    UsingNamespaceStmt(SourceSpan s, UsingNamespaceDecl d) : directive(std::move(d)) {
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

struct RangeForStmt : Stmt {
    std::unique_ptr<TypeExpr> var_type;
    std::string var_name;
    SourceSpan var_span{};
    std::unique_ptr<Expr> range_expr;
    std::unique_ptr<Stmt> body;

    Symbol* resolved_var = nullptr;
    const Type* resolved_var_type = nullptr;
    const Type* resolved_range_type = nullptr;
    bool is_array_range = false;
    uint64_t array_count = 0;
    FunctionDecl* begin_method = nullptr;
    FunctionDecl* end_method = nullptr;
    const Type* iter_type = nullptr;
    const Type* elem_type = nullptr;
    FunctionDecl* elem_copy_ctor = nullptr;

    RangeForStmt(SourceSpan s, std::unique_ptr<TypeExpr> vt, std::string vn, SourceSpan vsp,
                 std::unique_ptr<Expr> re, std::unique_ptr<Stmt> b)
        : var_type(std::move(vt)),
          var_name(std::move(vn)),
          var_span(vsp),
          range_expr(std::move(re)),
          body(std::move(b)) {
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

struct SwitchCase {
    SourceSpan span{};
    std::optional<int64_t> value;  // std::nullopt for default:
    std::unique_ptr<Expr> value_expr;
    std::vector<std::unique_ptr<Stmt>> stmts;
};

struct SwitchStmt : Stmt {
    std::unique_ptr<Expr> cond;
    std::vector<SwitchCase> cases;

    SwitchStmt(SourceSpan s, std::unique_ptr<Expr> c, std::vector<SwitchCase> cs)
        : cond(std::move(c)), cases(std::move(cs)) {
        span = s;
    }
};

// ============================================================
// Declarations
// ============================================================

struct ParamDecl {
    SourceSpan span{};
    std::unique_ptr<TypeExpr> type;
    std::string name;
    std::unique_ptr<Expr> default_value;
    Symbol* resolved_symbol = nullptr;
};

enum class CaptureDefault {
    None,
    ByValue,
    ByRef,
};

struct LambdaCapture {
    SourceSpan span{};
    std::string name;
    bool by_ref = false;
    Symbol* resolved_outer_sym = nullptr;
    const FieldInfo* resolved_outer_field = nullptr;
    const Type* captured_type = nullptr;
    FunctionDecl* copy_ctor = nullptr;
};

struct LambdaExpr : Expr {
    CaptureDefault capture_default = CaptureDefault::None;
    std::vector<LambdaCapture> captures;
    std::vector<ParamDecl> params;
    bool is_mutable = false;
    std::unique_ptr<TypeExpr> return_type;
    std::unique_ptr<BlockStmt> body;
    StructDecl* synthesized_struct = nullptr;
    const StructType* closure_type = nullptr;
};

enum class AccessSpecifier {
    Public,
    Protected,
    Private,
};

struct MemberInit {
    SourceSpan span{};
    std::string field_name;
    std::vector<std::unique_ptr<Expr>> args;
    const FieldInfo* resolved_field = nullptr;
    FunctionDecl* resolved_arrow_op = nullptr;
    bool is_base_init = false;
    FunctionDecl* resolved_ctor = nullptr;
};

struct FieldDecl {
    SourceSpan span{};
    std::unique_ptr<TypeExpr> type;
    std::string name;
    std::unique_ptr<Expr> default_init;
    AccessSpecifier access = AccessSpecifier::Public;
};

struct FunctionDecl {
    SourceSpan span{};
    std::vector<TemplateParam> template_params;
    std::unique_ptr<TypeExpr> return_type;
    std::string name;
    std::vector<ParamDecl> params;
    std::unique_ptr<BlockStmt> body;  // nullptr for forward declaration / prototype
    bool is_extern_c = false;
    bool is_variadic = false;
    bool is_static = false;
    bool is_method = false;
    bool is_const_method = false;
    bool is_constructor = false;
    bool is_destructor = false;
    bool is_virtual = false;
    bool is_override = false;
    bool is_pure_virtual = false;
    bool has_auto_return = false;
    int32_t vtable_index = -1;
    AccessSpecifier access = AccessSpecifier::Public;
    std::string owner_struct_name;
    const StructType* owner_struct = nullptr;
    std::vector<MemberInit> member_inits;
    Symbol* this_symbol = nullptr;
    std::vector<std::string> namespace_path;
    const Type* resolved_type = nullptr;
    std::string mangled_name;
};

struct StructDecl {
    SourceSpan span{};
    std::vector<TemplateParam> template_params;
    bool is_class = false;
    std::string name;
    std::vector<std::string> namespace_path;
    std::unique_ptr<TypeExpr> base_type;
    AccessSpecifier base_access = AccessSpecifier::Public;
    std::vector<FieldDecl> fields;
    std::vector<std::unique_ptr<FunctionDecl>> methods;
    StructType* resolved_type = nullptr;
};

struct GlobalVarDecl {
    SourceSpan span{};
    std::unique_ptr<TypeExpr> type;
    std::string name;
    std::unique_ptr<Expr> init;
    bool is_extern_c = false;
    bool is_static = false;
    std::vector<std::string> namespace_path;
    Symbol* resolved_symbol = nullptr;
    std::string mangled_name;
};

struct Enumerator {
    SourceSpan span{};
    std::string name;
    std::unique_ptr<Expr> value;
    int64_t resolved_value = 0;
};

struct EnumDecl {
    SourceSpan span{};
    std::string name;
    bool is_scoped = false;
    std::unique_ptr<TypeExpr> underlying_type;
    std::vector<Enumerator> enumerators;
    std::vector<std::string> namespace_path;
    const EnumType* resolved_type = nullptr;
};

struct NamespaceDecl {
    SourceSpan span{};
    std::string name;
    std::vector<TypeAliasDecl> aliases;
    std::vector<UsingNamespaceDecl> using_directives;
    std::vector<std::unique_ptr<EnumDecl>> enums;
    std::vector<std::unique_ptr<StructDecl>> structs;
    std::vector<std::unique_ptr<GlobalVarDecl>> globals;
    std::vector<std::unique_ptr<FunctionDecl>> functions;
    std::vector<std::unique_ptr<NamespaceDecl>> namespaces;
};

struct TranslationUnit {
    std::vector<TypeAliasDecl> aliases;
    std::vector<UsingNamespaceDecl> using_directives;
    std::vector<std::unique_ptr<EnumDecl>> enums;
    std::vector<std::unique_ptr<StructDecl>> structs;
    std::vector<std::unique_ptr<GlobalVarDecl>> globals;
    std::vector<std::unique_ptr<FunctionDecl>> functions;
    std::vector<std::unique_ptr<NamespaceDecl>> namespaces;
    std::vector<std::unique_ptr<StructDecl>> instantiated_structs;
    std::vector<std::unique_ptr<FunctionDecl>> instantiated_functions;
};

}  // namespace cppc
