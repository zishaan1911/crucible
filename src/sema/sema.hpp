#pragma once

#include "ast/ast.hpp"
#include "common/diagnostics.hpp"
#include "sema/symbol_table.hpp"
#include "sema/type.hpp"

#include <string>

namespace cppc {

class Sema {
public:
    Sema(TypeArena& types, DiagnosticEngine& diags);

    bool analyze(TranslationUnit& tu);

private:
    const Type* resolve_type_expr(const TypeExpr* te);
    bool is_assignable(const Type* dst, const Type* src) const;
    bool is_lvalue(const Expr* e) const;

    void register_function(FunctionDecl& fn);
    void analyze_function(FunctionDecl& fn);

    void analyze_stmt(Stmt& stmt);
    void analyze_block(BlockStmt& block, bool push_new_scope);
    void analyze_var_decl(VarDeclStmt& decl);
    const Type* analyze_expr(Expr& expr);

    static std::string make_mangled_name(const FunctionDecl& fn);

    TypeArena& types_;
    DiagnosticEngine& diags_;
    SymbolTable symbols_;

    const Type* current_return_type_ = nullptr;
    std::string current_function_name_;
    int loop_depth_ = 0;
};

}  // namespace cppc
