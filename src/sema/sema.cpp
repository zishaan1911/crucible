#include "sema/sema.hpp"

namespace cppc {

Sema::Sema(TypeArena& types, DiagnosticEngine& diags) : types_(types), diags_(diags) {}

std::string Sema::make_mangled_name(const FunctionDecl& fn) {
    if (fn.name == "main" || fn.is_extern_c) {
        return fn.name;
    }
    // Simple unique mangling for M1 that avoids C library symbol collisions (abs, div, exit, etc.)
    return "_Z" + std::to_string(fn.name.size()) + fn.name;
}

const Type* Sema::resolve_type_expr(const TypeExpr* te) {
    if (!te) {
        return types_.error_type();
    }
    if (auto* b = dynamic_cast<const BuiltinTypeExpr*>(te)) {
        switch (b->kind) {
            case BuiltinTypeExpr::Kind::Void: return types_.void_type();
            case BuiltinTypeExpr::Kind::Bool: return types_.bool_type();
            case BuiltinTypeExpr::Kind::Int: return types_.int_type();
        }
    }
    if (auto* n = dynamic_cast<const NamedTypeExpr*>(te)) {
        diags_.error(n->span, "unknown type name '" + n->name + "'");
        return types_.error_type();
    }
    return types_.error_type();
}

bool Sema::is_assignable(const Type* dst, const Type* src) const {
    if (!dst || !src) return false;
    if (dst->is_error() || src->is_error()) return true;
    if (dst == src) return true;
    if (dst->is_integral() && src->is_integral()) return true;
    return false;
}

bool Sema::is_lvalue(const Expr* e) const {
    return dynamic_cast<const IdentifierExpr*>(e) != nullptr;
}

bool Sema::analyze(TranslationUnit& tu) {
    for (auto& fn : tu.functions) {
        register_function(*fn);
    }
    for (auto& fn : tu.functions) {
        if (fn->body) {
            analyze_function(*fn);
        }
    }
    return !diags_.has_errors();
}

void Sema::register_function(FunctionDecl& fn) {
    const Type* ret_type = resolve_type_expr(fn.return_type.get());
    std::vector<const Type*> param_types;
    param_types.reserve(fn.params.size());
    for (const auto& p : fn.params) {
        const Type* pt = resolve_type_expr(p.type.get());
        if (pt->is_void()) {
            diags_.error(p.span, "parameter cannot have type 'void'");
            pt = types_.error_type();
        }
        param_types.push_back(pt);
    }

    const FunctionType* fn_type = types_.get_function_type(ret_type, std::move(param_types));
    fn.resolved_type = fn_type;
    fn.mangled_name = make_mangled_name(fn);

    Symbol* existing = symbols_.lookup_current_scope(fn.name);
    if (existing) {
        if (existing->kind != SymbolKind::Function) {
            diags_.error(fn.span, "redefinition of '" + fn.name + "' as different kind of symbol");
            return;
        }
        if (existing->type != fn_type) {
            diags_.error(fn.span, "conflicting types for function '" + fn.name + "'");
            diags_.note(existing->decl_span, "previous declaration is here");
            return;
        }
        if (fn.body && existing->func_decl && existing->func_decl->body) {
            diags_.error(fn.span, "redefinition of function '" + fn.name + "'");
            diags_.note(existing->decl_span, "previous definition is here");
            return;
        }
        if (fn.body && existing->func_decl && !existing->func_decl->body) {
            // Upgrade canonical FunctionDecl in symbol table to the definition
            existing->func_decl = &fn;
            existing->decl_span = fn.span;
        }
        return;
    }

    symbols_.declare(SymbolKind::Function, fn.name, fn_type, fn.span, &fn);
}

void Sema::analyze_function(FunctionDecl& fn) {
    const auto* fn_type = dynamic_cast<const FunctionType*>(fn.resolved_type);
    if (!fn_type) return;

    current_return_type_ = fn_type->return_type();
    current_function_name_ = fn.name;

    symbols_.push_scope();
    for (size_t i = 0; i < fn.params.size(); ++i) {
        auto& p = fn.params[i];
        const Type* pt = fn_type->params()[i];
        if (!p.name.empty()) {
            Symbol* sym = symbols_.declare(SymbolKind::Parameter, p.name, pt, p.span);
            if (!sym) {
                diags_.error(p.span, "redefinition of parameter '" + p.name + "'");
            }
            p.resolved_symbol = sym;
        }
    }

    if (fn.body) {
        analyze_block(*fn.body, false);
    }

    symbols_.pop_scope();
    current_return_type_ = nullptr;
    current_function_name_.clear();
}

void Sema::analyze_block(BlockStmt& block, bool push_new_scope) {
    if (push_new_scope) {
        symbols_.push_scope();
    }
    for (auto& st : block.stmts) {
        analyze_stmt(*st);
    }
    if (push_new_scope) {
        symbols_.pop_scope();
    }
}

void Sema::analyze_stmt(Stmt& stmt) {
    if (auto* b = dynamic_cast<BlockStmt*>(&stmt)) {
        analyze_block(*b, true);
    } else if (auto* v = dynamic_cast<VarDeclStmt*>(&stmt)) {
        analyze_var_decl(*v);
    } else if (auto* e = dynamic_cast<ExprStmt*>(&stmt)) {
        if (e->expr) {
            analyze_expr(*e->expr);
        }
    } else if (auto* i = dynamic_cast<IfStmt*>(&stmt)) {
        const Type* ct = analyze_expr(*i->cond);
        if (!ct->is_error() && !ct->is_integral()) {
            diags_.error(i->cond->span, "condition in 'if' must be convertible to 'bool'");
        }
        analyze_stmt(*i->then_branch);
        if (i->else_branch) {
            analyze_stmt(*i->else_branch);
        }
    } else if (auto* w = dynamic_cast<WhileStmt*>(&stmt)) {
        const Type* ct = analyze_expr(*w->cond);
        if (!ct->is_error() && !ct->is_integral()) {
            diags_.error(w->cond->span, "condition in 'while' must be convertible to 'bool'");
        }
        ++loop_depth_;
        analyze_stmt(*w->body);
        --loop_depth_;
    } else if (auto* dw = dynamic_cast<DoWhileStmt*>(&stmt)) {
        ++loop_depth_;
        analyze_stmt(*dw->body);
        --loop_depth_;
        const Type* ct = analyze_expr(*dw->cond);
        if (!ct->is_error() && !ct->is_integral()) {
            diags_.error(dw->cond->span, "condition in 'do/while' must be convertible to 'bool'");
        }
    } else if (auto* f = dynamic_cast<ForStmt*>(&stmt)) {
        symbols_.push_scope();
        if (f->init) {
            analyze_stmt(*f->init);
        }
        if (f->cond) {
            const Type* ct = analyze_expr(*f->cond);
            if (!ct->is_error() && !ct->is_integral()) {
                diags_.error(f->cond->span, "condition in 'for' must be convertible to 'bool'");
            }
        }
        if (f->step) {
            analyze_expr(*f->step);
        }
        ++loop_depth_;
        analyze_stmt(*f->body);
        --loop_depth_;
        symbols_.pop_scope();
    } else if (auto* br = dynamic_cast<BreakStmt*>(&stmt)) {
        if (loop_depth_ <= 0) {
            diags_.error(br->span, "'break' statement not within a loop");
        }
    } else if (auto* cn = dynamic_cast<ContinueStmt*>(&stmt)) {
        if (loop_depth_ <= 0) {
            diags_.error(cn->span, "'continue' statement not within a loop");
        }
    } else if (auto* r = dynamic_cast<ReturnStmt*>(&stmt)) {
        if (current_return_type_->is_void()) {
            if (r->value) {
                analyze_expr(*r->value);
                diags_.error(r->span, "void function '" + current_function_name_ +
                                          "' should not return a value");
            }
        } else {
            if (!r->value) {
                diags_.error(r->span, "non-void function '" + current_function_name_ +
                                          "' should return a value");
            } else {
                const Type* vt = analyze_expr(*r->value);
                if (!is_assignable(current_return_type_, vt)) {
                    diags_.error(r->value->span,
                                 "cannot convert return value from '" + vt->to_string() +
                                     "' to '" + current_return_type_->to_string() + "'");
                }
            }
        }
    }
}

void Sema::analyze_var_decl(VarDeclStmt& decl) {
    const Type* var_type = resolve_type_expr(decl.type.get());
    if (var_type->is_void()) {
        diags_.error(decl.type->span, "variable cannot have type 'void'");
        var_type = types_.error_type();
    }
    for (auto& item : decl.items) {
        if (item.init) {
            const Type* init_type = analyze_expr(*item.init);
            if (!is_assignable(var_type, init_type)) {
                diags_.error(item.init->span,
                             "cannot initialize variable of type '" + var_type->to_string() +
                                 "' with value of type '" + init_type->to_string() + "'");
            }
        }
        Symbol* sym = symbols_.declare(SymbolKind::Variable, item.name, var_type, item.span);
        if (!sym) {
            diags_.error(item.span, "redeclaration of variable '" + item.name + "'");
        }
        item.resolved_symbol = sym;
    }
}

const Type* Sema::analyze_expr(Expr& expr) {
    if (dynamic_cast<IntLiteralExpr*>(&expr)) {
        expr.resolved_type = types_.int_type();
        return expr.resolved_type;
    }
    if (dynamic_cast<BoolLiteralExpr*>(&expr)) {
        expr.resolved_type = types_.bool_type();
        return expr.resolved_type;
    }
    if (auto* id = dynamic_cast<IdentifierExpr*>(&expr)) {
        Symbol* sym = symbols_.lookup(id->name);
        if (!sym) {
            diags_.error(id->span, "use of undeclared identifier '" + id->name + "'");
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        id->resolved_symbol = sym;
        expr.resolved_type = sym->type;
        return expr.resolved_type;
    }
    if (auto* u = dynamic_cast<UnaryExpr*>(&expr)) {
        const Type* ot = analyze_expr(*u->operand);
        if (ot->is_error()) {
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        switch (u->op) {
            case UnaryOp::Neg:
            case UnaryOp::Pos:
            case UnaryOp::BitNot:
                if (!ot->is_integral()) {
                    diags_.error(u->span, "invalid operand type '" + ot->to_string() + "' for unary operator");
                    expr.resolved_type = types_.error_type();
                } else {
                    expr.resolved_type = types_.int_type();
                }
                return expr.resolved_type;
            case UnaryOp::LogicalNot:
                if (!ot->is_integral()) {
                    diags_.error(u->span, "invalid operand type '" + ot->to_string() + "' for '!'");
                    expr.resolved_type = types_.error_type();
                } else {
                    expr.resolved_type = types_.bool_type();
                }
                return expr.resolved_type;
            case UnaryOp::PreInc:
            case UnaryOp::PreDec:
            case UnaryOp::PostInc:
            case UnaryOp::PostDec:
                if (!is_lvalue(u->operand.get())) {
                    diags_.error(u->operand->span, "expression is not assignable");
                    expr.resolved_type = types_.error_type();
                } else if (!ot->is_int()) {
                    diags_.error(u->operand->span, "increment/decrement requires 'int' operand");
                    expr.resolved_type = types_.error_type();
                } else {
                    expr.resolved_type = ot;
                }
                return expr.resolved_type;
        }
    }
    if (auto* b = dynamic_cast<BinaryExpr*>(&expr)) {
        const Type* lt = analyze_expr(*b->lhs);
        const Type* rt = analyze_expr(*b->rhs);
        if (lt->is_error() || rt->is_error()) {
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        switch (b->op) {
            case BinaryOp::Comma:
                expr.resolved_type = rt;
                return expr.resolved_type;
            case BinaryOp::Assign:
                if (!is_lvalue(b->lhs.get())) {
                    diags_.error(b->lhs->span, "expression is not assignable");
                    expr.resolved_type = types_.error_type();
                } else if (!is_assignable(lt, rt)) {
                    diags_.error(b->span, "cannot assign '" + rt->to_string() + "' to '" + lt->to_string() + "'");
                    expr.resolved_type = types_.error_type();
                } else {
                    expr.resolved_type = lt;
                }
                return expr.resolved_type;
            case BinaryOp::AddAssign:
            case BinaryOp::SubAssign:
            case BinaryOp::MulAssign:
            case BinaryOp::DivAssign:
            case BinaryOp::ModAssign:
            case BinaryOp::BitAndAssign:
            case BinaryOp::BitOrAssign:
            case BinaryOp::BitXorAssign:
            case BinaryOp::ShlAssign:
            case BinaryOp::ShrAssign:
                if (!is_lvalue(b->lhs.get())) {
                    diags_.error(b->lhs->span, "expression is not assignable");
                    expr.resolved_type = types_.error_type();
                } else if (!lt->is_int() || !rt->is_integral()) {
                    diags_.error(b->span, "invalid operands to compound assignment");
                    expr.resolved_type = types_.error_type();
                } else {
                    expr.resolved_type = lt;
                }
                return expr.resolved_type;
            case BinaryOp::LogicalAnd:
            case BinaryOp::LogicalOr:
                if (!lt->is_integral() || !rt->is_integral()) {
                    diags_.error(b->span, "logical operator requires integral/bool operands");
                    expr.resolved_type = types_.error_type();
                } else {
                    expr.resolved_type = types_.bool_type();
                }
                return expr.resolved_type;
            case BinaryOp::Eq:
            case BinaryOp::Ne:
            case BinaryOp::Lt:
            case BinaryOp::Le:
            case BinaryOp::Gt:
            case BinaryOp::Ge:
                if (!lt->is_integral() || !rt->is_integral()) {
                    diags_.error(b->span, "comparison operator requires integral operands");
                    expr.resolved_type = types_.error_type();
                } else {
                    expr.resolved_type = types_.bool_type();
                }
                return expr.resolved_type;
            case BinaryOp::Add:
            case BinaryOp::Sub:
            case BinaryOp::Mul:
            case BinaryOp::Div:
            case BinaryOp::Mod:
            case BinaryOp::BitAnd:
            case BinaryOp::BitOr:
            case BinaryOp::BitXor:
            case BinaryOp::Shl:
            case BinaryOp::Shr:
                if (!lt->is_integral() || !rt->is_integral()) {
                    diags_.error(b->span, "arithmetic operator requires integral operands");
                    expr.resolved_type = types_.error_type();
                } else {
                    expr.resolved_type = types_.int_type();
                }
                return expr.resolved_type;
        }
    }
    if (auto* t = dynamic_cast<TernaryExpr*>(&expr)) {
        const Type* ct = analyze_expr(*t->cond);
        const Type* tt = analyze_expr(*t->then_expr);
        const Type* et = analyze_expr(*t->else_expr);
        if (ct->is_error() || tt->is_error() || et->is_error()) {
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        if (!ct->is_integral()) {
            diags_.error(t->cond->span, "ternary condition must be convertible to 'bool'");
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        if (tt == et) {
            expr.resolved_type = tt;
        } else if (tt->is_integral() && et->is_integral()) {
            expr.resolved_type = types_.int_type();
        } else {
            diags_.error(t->span, "incompatible types in ternary expression: '" + tt->to_string() +
                                      "' and '" + et->to_string() + "'");
            expr.resolved_type = types_.error_type();
        }
        return expr.resolved_type;
    }
    if (auto* c = dynamic_cast<CallExpr*>(&expr)) {
        std::vector<const Type*> arg_types;
        bool arg_error = false;
        for (auto& arg : c->args) {
            const Type* at = analyze_expr(*arg);
            if (at->is_error()) arg_error = true;
            arg_types.push_back(at);
        }

        if (c->callee_name.empty()) {
            diags_.error(c->span, "called object is not a function");
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        Symbol* sym = symbols_.lookup(c->callee_name);
        if (!sym) {
            diags_.error(c->span, "call to undeclared function '" + c->callee_name + "'");
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        if (sym->kind != SymbolKind::Function || !sym->func_decl) {
            diags_.error(c->span, "'" + c->callee_name + "' is not a function");
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        const auto* fn_type = dynamic_cast<const FunctionType*>(sym->type);
        if (!fn_type) {
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        if (c->args.size() != fn_type->params().size()) {
            diags_.error(c->span, "no matching function for call to '" + c->callee_name +
                                      "': expected " + std::to_string(fn_type->params().size()) +
                                      " arguments, got " + std::to_string(c->args.size()));
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        if (!arg_error) {
            for (size_t i = 0; i < c->args.size(); ++i) {
                if (!is_assignable(fn_type->params()[i], arg_types[i])) {
                    diags_.error(c->args[i]->span,
                                 "cannot convert argument " + std::to_string(i + 1) + " from '" +
                                     arg_types[i]->to_string() + "' to '" +
                                     fn_type->params()[i]->to_string() + "'");
                }
            }
        }
        c->resolved_callee = sym->func_decl;
        expr.resolved_type = fn_type->return_type();
        return expr.resolved_type;
    }

    expr.resolved_type = types_.error_type();
    return expr.resolved_type;
}

}  // namespace cppc
