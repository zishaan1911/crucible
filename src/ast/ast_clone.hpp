#pragma once

#include "ast/ast.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>

namespace cppc {

struct TemplateSubst {
    std::unordered_map<std::string, const Type*> type_map;
    std::unordered_map<std::string, int64_t> nontype_map;
};

class ASTCloner {
public:
    static std::unique_ptr<TypeExpr> clone_type(const TypeExpr* te, const TemplateSubst& subst);
    static TemplateArg clone_template_arg(const TemplateArg& arg, const TemplateSubst& subst);
    static std::unique_ptr<Expr> clone_expr(const Expr* e, const TemplateSubst& subst);
    static std::unique_ptr<Stmt> clone_stmt(const Stmt* s, const TemplateSubst& subst);
    static std::unique_ptr<BlockStmt> clone_block(const BlockStmt* b, const TemplateSubst& subst);
    static std::unique_ptr<FunctionDecl> clone_function(const FunctionDecl& fn,
                                                        const TemplateSubst& subst);
    static std::unique_ptr<StructDecl> clone_struct(const StructDecl& sd,
                                                    const std::string& inst_name,
                                                    const StructType* inst_st,
                                                    const TemplateSubst& subst);
};

}  // namespace cppc
