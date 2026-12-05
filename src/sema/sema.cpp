#include "sema/sema.hpp"

#include <algorithm>

namespace cppc {

namespace {

int integer_rank(TypeKind k) {
    switch (k) {
        case TypeKind::Bool: return 1;
        case TypeKind::Char:
        case TypeKind::UChar: return 2;
        case TypeKind::Short:
        case TypeKind::UShort: return 3;
        case TypeKind::Int:
        case TypeKind::UInt: return 4;
        case TypeKind::Long:
        case TypeKind::ULong: return 5;
        case TypeKind::LongLong:
        case TypeKind::ULongLong: return 6;
        default: return 0;
    }
}

}  // namespace

Sema::Sema(TypeArena& types, DiagnosticEngine& diags) : types_(types), diags_(diags) {}

std::string Sema::make_mangled_name(const FunctionDecl& fn) {
    if (fn.name == "main" || fn.is_extern_c) {
        return fn.name;
    }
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
            case BuiltinTypeExpr::Kind::Char: return types_.char_type();
            case BuiltinTypeExpr::Kind::UChar: return types_.uchar_type();
            case BuiltinTypeExpr::Kind::Short: return types_.short_type();
            case BuiltinTypeExpr::Kind::UShort: return types_.ushort_type();
            case BuiltinTypeExpr::Kind::Int: return types_.int_type();
            case BuiltinTypeExpr::Kind::UInt: return types_.uint_type();
            case BuiltinTypeExpr::Kind::Long: return types_.long_type();
            case BuiltinTypeExpr::Kind::ULong: return types_.ulong_type();
            case BuiltinTypeExpr::Kind::LongLong: return types_.long_long_type();
            case BuiltinTypeExpr::Kind::ULongLong: return types_.ulong_long_type();
            case BuiltinTypeExpr::Kind::Double: return types_.double_type();
        }
    }
    if (auto* n = dynamic_cast<const NamedTypeExpr*>(te)) {
        Symbol* sym = symbols_.lookup(n->name);
        if (!sym || sym->kind != SymbolKind::TypeAlias) {
            diags_.error(n->span, "unknown type name '" + n->name + "'");
            return types_.error_type();
        }
        return sym->type;
    }
    if (auto* q = dynamic_cast<const QualTypeExpr*>(te)) {
        const Type* inner = resolve_type_expr(q->inner.get());
        return q->is_const ? types_.get_const_type(inner) : inner;
    }
    if (auto* p = dynamic_cast<const PointerTypeExpr*>(te)) {
        const Type* pt = resolve_type_expr(p->pointee.get());
        if (pt->is_reference()) {
            diags_.error(p->span, "cannot form pointer to reference type");
            return types_.error_type();
        }
        return types_.get_pointer_type(pt);
    }
    if (auto* r = dynamic_cast<const ReferenceTypeExpr*>(te)) {
        const Type* pt = resolve_type_expr(r->pointee.get());
        if (pt->is_void()) {
            diags_.error(r->span, "cannot form reference to 'void'");
            return types_.error_type();
        }
        if (pt->is_reference()) {
            return pt;  // reference collapsing to lvalue reference
        }
        return types_.get_reference_type(pt);
    }
    if (auto* a = dynamic_cast<const ArrayTypeExpr*>(te)) {
        const Type* elem = resolve_type_expr(a->element.get());
        if (elem->is_void() || elem->is_reference()) {
            diags_.error(a->span, "cannot form array of '" + elem->to_string() + "'");
            return types_.error_type();
        }
        if (!a->size.has_value()) {
            diags_.error(a->span, "array size missing");
            return types_.error_type();
        }
        if (*a->size == 0) {
            diags_.error(a->span, "array size cannot be zero");
            return types_.error_type();
        }
        return types_.get_array_type(elem, *a->size);
    }
    return types_.error_type();
}

const Type* Sema::decay_type(const Type* t) {
    if (!t) return types_.error_type();
    const Type* no_ref = t->strip_ref();
    if (auto* arr = dynamic_cast<const ArrayType*>(no_ref->unqualified())) {
        return types_.get_pointer_type(arr->element_type());
    }
    return no_ref->unqualified();
}

const Type* Sema::usual_arithmetic_conversion(const Type* a, const Type* b) {
    a = a->base_type();
    b = b->base_type();
    if (a->is_error() || b->is_error()) return types_.error_type();
    if (a->is_floating() || b->is_floating()) return types_.double_type();

    // Integer promotion to at least int
    auto promote = [&](const Type* t) -> const Type* {
        if (integer_rank(t->kind()) < integer_rank(TypeKind::Int)) {
            return types_.int_type();
        }
        return t;
    };
    a = promote(a);
    b = promote(b);
    if (a == b) return a;

    int ra = integer_rank(a->kind());
    int rb = integer_rank(b->kind());
    if (a->is_signed() == b->is_signed()) {
        return (ra >= rb) ? a : b;
    }
    const Type* u = a->is_unsigned() ? a : b;
    const Type* s = a->is_signed() ? a : b;
    if (integer_rank(u->kind()) >= integer_rank(s->kind())) {
        return u;
    }
    if (s->size_bytes() > u->size_bytes()) {
        return s;
    }
    // Same size, signed vs unsigned -> unsigned counterpart of s
    switch (s->kind()) {
        case TypeKind::Long: return types_.ulong_type();
        case TypeKind::LongLong: return types_.ulong_long_type();
        default: return types_.uint_type();
    }
}

bool Sema::is_assignable(const Type* dst, const Type* src) const {
    if (!dst || !src) return false;
    dst = dst->unqualified();
    src = src->strip_ref();
    // Array-to-pointer decay for src when assigning to pointer
    if (auto* arr = dynamic_cast<const ArrayType*>(src->unqualified())) {
        src = types_.get_pointer_type(arr->element_type());
    } else {
        src = src->unqualified();
    }

    if (dst->is_error() || src->is_error()) return true;
    if (dst == src) return true;
    if (dst->is_arithmetic() && src->is_arithmetic()) return true;

    if (auto* dp = dynamic_cast<const PointerType*>(dst)) {
        if (src->is_nullptr()) return true;
        if (auto* sp = dynamic_cast<const PointerType*>(src)) {
            const Type* d_pt = dp->pointee();
            const Type* s_pt = sp->pointee();
            // Cannot discard const qualifier
            if (s_pt->is_const() && !d_pt->is_const()) return false;
            if (d_pt->is_void()) return true;  // T* -> void* / const void*
            return d_pt->unqualified() == s_pt->unqualified();
        }
    }
    return false;
}

bool Sema::can_bind_reference(const ReferenceType* ref_type, const Expr& init_expr,
                              const Type* init_type) const {
    const Type* target = ref_type->pointee();
    const Type* src_base = init_type->base_type();
    const Type* dst_base = target->unqualified();
    if (src_base->is_error() || dst_base->is_error()) return true;

    if (target->is_const()) {
        return is_assignable(dst_base, init_type);
    }
    // Non-const reference requires modifiable lvalue of exact same base type
    if (!is_modifiable_lvalue(&init_expr)) {
        return false;
    }
    return src_base == dst_base;
}

bool Sema::is_lvalue(const Expr* e) const {
    if (!e) return false;
    if (auto* id = dynamic_cast<const IdentifierExpr*>(e)) {
        return id->resolved_symbol && id->resolved_symbol->kind != SymbolKind::Function;
    }
    if (auto* u = dynamic_cast<const UnaryExpr*>(e)) {
        return u->op == UnaryOp::Deref;
    }
    if (dynamic_cast<const SubscriptExpr*>(e)) {
        return true;
    }
    if (auto* c = dynamic_cast<const CallExpr*>(e)) {
        return c->resolved_callee && c->resolved_type && c->resolved_type->is_reference();
    }
    if (auto* t = dynamic_cast<const TernaryExpr*>(e)) {
        return is_lvalue(t->then_expr.get()) && is_lvalue(t->else_expr.get()) &&
               t->then_expr->resolved_type && t->else_expr->resolved_type &&
               t->then_expr->resolved_type->base_type() == t->else_expr->resolved_type->base_type();
    }
    return false;
}

bool Sema::is_modifiable_lvalue(const Expr* e) const {
    if (!is_lvalue(e) || !e->resolved_type) return false;
    const Type* t = e->resolved_type->strip_ref();
    return !t->is_const() && !t->is_array();
}

void Sema::register_alias(const TypeAliasDecl& al) {
    const Type* target = resolve_type_expr(al.target_type.get());
    Symbol* sym = symbols_.declare(SymbolKind::TypeAlias, al.name, target, al.span);
    if (!sym) {
        diags_.error(al.span, "redeclaration of type alias '" + al.name + "'");
    }
}

bool Sema::analyze(TranslationUnit& tu) {
    for (const auto& al : tu.aliases) {
        register_alias(al);
    }
    for (auto& gv : tu.globals) {
        register_global(*gv);
    }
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

void Sema::register_global(GlobalVarDecl& gv) {
    const Type* var_type = nullptr;
    if (auto* arr_expr = dynamic_cast<ArrayTypeExpr*>(gv.type.get())) {
        if (!arr_expr->size.has_value()) {
            auto* ilist = dynamic_cast<InitListExpr*>(gv.init.get());
            if (!ilist || ilist->elements.empty()) {
                diags_.error(gv.span, "unsized global array requires non-empty initializer list");
                var_type = types_.error_type();
            } else {
                const Type* elem = resolve_type_expr(arr_expr->element.get());
                var_type = types_.get_array_type(elem, ilist->elements.size());
            }
        } else {
            var_type = resolve_type_expr(gv.type.get());
        }
    } else {
        var_type = resolve_type_expr(gv.type.get());
    }

    if (var_type->is_void()) {
        diags_.error(gv.type->span, "global variable cannot have type 'void'");
        var_type = types_.error_type();
    }
    if (gv.init) {
        if (auto* ilist = dynamic_cast<InitListExpr*>(gv.init.get())) {
            if (auto* at = dynamic_cast<const ArrayType*>(var_type->unqualified())) {
                if (ilist->elements.size() > at->count()) {
                    diags_.error(ilist->span, "too many initializers for global array");
                }
                for (auto& el : ilist->elements) {
                    const Type* et = analyze_expr(*el);
                    if (!is_assignable(at->element_type(), et)) {
                        diags_.error(el->span, "incompatible array element initializer");
                    }
                }
                ilist->resolved_type = at;
            } else if (ilist->elements.size() == 1) {
                const Type* et = analyze_expr(*ilist->elements[0]);
                if (!is_assignable(var_type, et)) {
                    diags_.error(ilist->span, "incompatible global initializer");
                }
                ilist->resolved_type = var_type;
            } else {
                diags_.error(ilist->span, "excess elements in scalar global initializer");
            }
        } else {
            const Type* it = analyze_expr(*gv.init);
            if (!is_assignable(var_type, it)) {
                diags_.error(gv.init->span,
                             "cannot initialize global '" + gv.name + "' of type '" +
                                 var_type->to_string() + "' with '" + it->to_string() + "'");
            }
        }
    }

    gv.mangled_name = gv.is_extern_c ? gv.name : ("_ZGV" + std::to_string(gv.name.size()) + gv.name);
    Symbol* sym = symbols_.declare(SymbolKind::Variable, gv.name, var_type, gv.span);
    if (!sym) {
        diags_.error(gv.span, "redeclaration of global '" + gv.name + "'");
        return;
    }
    sym->is_global = true;
    sym->mangled_name = gv.mangled_name;
    gv.resolved_symbol = sym;
}

void Sema::register_function(FunctionDecl& fn) {
    const Type* ret_type = resolve_type_expr(fn.return_type.get());
    std::vector<const Type*> param_types;
    param_types.reserve(fn.params.size());
    for (const auto& p : fn.params) {
        const Type* pt = nullptr;
        // Parameter arrays `T a[]` or `T a[N]` decay to `T*`
        if (auto* arr = dynamic_cast<const ArrayTypeExpr*>(p.type.get())) {
            const Type* elem = resolve_type_expr(arr->element.get());
            pt = types_.get_pointer_type(elem);
        } else {
            pt = resolve_type_expr(p.type.get());
            if (auto* at = dynamic_cast<const ArrayType*>(pt->unqualified())) {
                pt = types_.get_pointer_type(at->element_type());
            }
        }
        if (pt->is_void()) {
            diags_.error(p.span, "parameter cannot have type 'void'");
            pt = types_.error_type();
        }
        param_types.push_back(pt);
    }

    const FunctionType* fn_type =
        types_.get_function_type(ret_type, std::move(param_types), fn.is_variadic);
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
    } else if (auto* al = dynamic_cast<TypeAliasStmt*>(&stmt)) {
        register_alias(al->alias);
    } else if (auto* v = dynamic_cast<VarDeclStmt*>(&stmt)) {
        analyze_var_decl(*v);
    } else if (auto* e = dynamic_cast<ExprStmt*>(&stmt)) {
        if (e->expr) {
            analyze_expr(*e->expr);
        }
    } else if (auto* i = dynamic_cast<IfStmt*>(&stmt)) {
        const Type* ct = analyze_expr(*i->cond);
        if (!ct->is_error() && !ct->is_scalar()) {
            diags_.error(i->cond->span, "condition in 'if' must be scalar/convertible to 'bool'");
        }
        analyze_stmt(*i->then_branch);
        if (i->else_branch) {
            analyze_stmt(*i->else_branch);
        }
    } else if (auto* w = dynamic_cast<WhileStmt*>(&stmt)) {
        const Type* ct = analyze_expr(*w->cond);
        if (!ct->is_error() && !ct->is_scalar()) {
            diags_.error(w->cond->span, "condition in 'while' must be scalar/convertible to 'bool'");
        }
        ++break_depth_;
        ++continue_depth_;
        analyze_stmt(*w->body);
        --continue_depth_;
        --break_depth_;
    } else if (auto* dw = dynamic_cast<DoWhileStmt*>(&stmt)) {
        ++break_depth_;
        ++continue_depth_;
        analyze_stmt(*dw->body);
        --continue_depth_;
        --break_depth_;
        const Type* ct = analyze_expr(*dw->cond);
        if (!ct->is_error() && !ct->is_scalar()) {
            diags_.error(dw->cond->span,
                         "condition in 'do/while' must be scalar/convertible to 'bool'");
        }
    } else if (auto* f = dynamic_cast<ForStmt*>(&stmt)) {
        symbols_.push_scope();
        if (f->init) {
            analyze_stmt(*f->init);
        }
        if (f->cond) {
            const Type* ct = analyze_expr(*f->cond);
            if (!ct->is_error() && !ct->is_scalar()) {
                diags_.error(f->cond->span, "condition in 'for' must be scalar/convertible to 'bool'");
            }
        }
        if (f->step) {
            analyze_expr(*f->step);
        }
        ++break_depth_;
        ++continue_depth_;
        analyze_stmt(*f->body);
        --continue_depth_;
        --break_depth_;
        symbols_.pop_scope();
    } else if (auto* sw = dynamic_cast<SwitchStmt*>(&stmt)) {
        const Type* ct = analyze_expr(*sw->cond);
        if (!ct->is_error() && !ct->is_integer()) {
            diags_.error(sw->cond->span, "switch condition must have integer type");
        }
        std::vector<int64_t> seen_cases;
        bool seen_default = false;
        ++break_depth_;
        symbols_.push_scope();
        for (auto& c : sw->cases) {
            if (c.value.has_value()) {
                if (std::find(seen_cases.begin(), seen_cases.end(), *c.value) != seen_cases.end()) {
                    diags_.error(c.span, "duplicate case value '" + std::to_string(*c.value) + "'");
                } else {
                    seen_cases.push_back(*c.value);
                }
            } else {
                if (seen_default) {
                    diags_.error(c.span, "multiple default labels in one switch");
                }
                seen_default = true;
            }
            for (auto& st : c.stmts) {
                analyze_stmt(*st);
            }
        }
        symbols_.pop_scope();
        --break_depth_;
    } else if (auto* br = dynamic_cast<BreakStmt*>(&stmt)) {
        if (break_depth_ <= 0) {
            diags_.error(br->span, "'break' statement not within a loop or switch");
        }
    } else if (auto* cn = dynamic_cast<ContinueStmt*>(&stmt)) {
        if (continue_depth_ <= 0) {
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
                if (auto* ref = dynamic_cast<const ReferenceType*>(current_return_type_)) {
                    if (!can_bind_reference(ref, *r->value, vt)) {
                        diags_.error(r->value->span,
                                     "cannot bind return reference of type '" +
                                         ref->to_string() + "' to '" + vt->to_string() + "'");
                    }
                } else if (!is_assignable(current_return_type_, vt)) {
                    diags_.error(r->value->span,
                                 "cannot convert return value from '" + vt->to_string() +
                                     "' to '" + current_return_type_->to_string() + "'");
                }
            }
        }
    }
}

void Sema::analyze_var_decl(VarDeclStmt& decl) {
    for (auto& item : decl.items) {
        const Type* var_type = nullptr;
        // Support unsized array `T a[] = { ... };`
        if (auto* arr_expr = dynamic_cast<ArrayTypeExpr*>(item.type.get())) {
            if (!arr_expr->size.has_value()) {
                auto* ilist = dynamic_cast<InitListExpr*>(item.init.get());
                if (!ilist || ilist->elements.empty()) {
                    diags_.error(item.span, "unsized array requires non-empty initializer list");
                    var_type = types_.error_type();
                } else {
                    const Type* elem = resolve_type_expr(arr_expr->element.get());
                    var_type = types_.get_array_type(elem, ilist->elements.size());
                }
            } else {
                var_type = resolve_type_expr(item.type.get());
            }
        } else {
            var_type = resolve_type_expr(item.type.get());
        }

        if (var_type->is_void()) {
            diags_.error(item.type->span, "variable cannot have type 'void'");
            var_type = types_.error_type();
        }
        if (var_type->is_reference() && !item.init) {
            diags_.error(item.span, "reference variable '" + item.name + "' requires an initializer");
        }
        if (var_type->is_const() && !var_type->is_array() && !item.init) {
            diags_.error(item.span, "const variable '" + item.name + "' requires an initializer");
        }

        if (item.init) {
            if (auto* ilist = dynamic_cast<InitListExpr*>(item.init.get())) {
                if (auto* at = dynamic_cast<const ArrayType*>(var_type->unqualified())) {
                    if (ilist->elements.size() > at->count()) {
                        diags_.error(ilist->span, "too many initializers for array of size " +
                                                       std::to_string(at->count()));
                    }
                    for (auto& el : ilist->elements) {
                        const Type* et = analyze_expr(*el);
                        if (!is_assignable(at->element_type(), et)) {
                            diags_.error(el->span, "cannot initialize array element of type '" +
                                                        at->element_type()->to_string() +
                                                        "' with '" + et->to_string() + "'");
                        }
                    }
                    ilist->resolved_type = at;
                } else if (ilist->elements.size() == 1) {
                    const Type* et = analyze_expr(*ilist->elements[0]);
                    if (!is_assignable(var_type, et)) {
                        diags_.error(ilist->span, "cannot initialize '" + var_type->to_string() +
                                                       "' with '" + et->to_string() + "'");
                    }
                    ilist->resolved_type = var_type;
                } else {
                    diags_.error(ilist->span, "excess elements in scalar initializer");
                    ilist->resolved_type = types_.error_type();
                }
            } else {
                const Type* init_type = analyze_expr(*item.init);
                if (auto* ref = dynamic_cast<const ReferenceType*>(var_type)) {
                    if (!can_bind_reference(ref, *item.init, init_type)) {
                        diags_.error(item.init->span,
                                     "cannot bind reference '" + ref->to_string() + "' to '" +
                                         init_type->to_string() + "'");
                    }
                } else if (var_type->is_array()) {
                    diags_.error(item.init->span, "array must be initialized with brace list");
                } else if (!is_assignable(var_type, init_type)) {
                    diags_.error(item.init->span,
                                 "cannot initialize variable of type '" + var_type->to_string() +
                                     "' with value of type '" + init_type->to_string() + "'");
                }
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
    if (auto* il = dynamic_cast<IntLiteralExpr*>(&expr)) {
        if (il->is_long_long) {
            expr.resolved_type =
                il->is_unsigned ? types_.ulong_long_type() : types_.long_long_type();
        } else if (il->is_long) {
            expr.resolved_type = il->is_unsigned ? types_.ulong_type() : types_.long_type();
        } else if (il->is_unsigned) {
            expr.resolved_type = types_.uint_type();
        } else if (il->value > 2147483647ULL) {
            expr.resolved_type = types_.long_long_type();
        } else {
            expr.resolved_type = types_.int_type();
        }
        return expr.resolved_type;
    }
    if (dynamic_cast<FloatLiteralExpr*>(&expr)) {
        expr.resolved_type = types_.double_type();
        return expr.resolved_type;
    }
    if (dynamic_cast<CharLiteralExpr*>(&expr)) {
        expr.resolved_type = types_.char_type();
        return expr.resolved_type;
    }
    if (dynamic_cast<StringLiteralExpr*>(&expr)) {
        expr.resolved_type = types_.get_pointer_type(types_.get_const_type(types_.char_type()));
        return expr.resolved_type;
    }
    if (dynamic_cast<BoolLiteralExpr*>(&expr)) {
        expr.resolved_type = types_.bool_type();
        return expr.resolved_type;
    }
    if (dynamic_cast<NullptrExpr*>(&expr)) {
        expr.resolved_type = types_.nullptr_type();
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
        expr.resolved_type = sym->type->strip_ref();
        return expr.resolved_type;
    }
    if (auto* sz = dynamic_cast<SizeofExpr*>(&expr)) {
        if (sz->type_arg) {
            const Type* t = resolve_type_expr(sz->type_arg.get());
            if (t->is_void()) {
                diags_.error(sz->span, "invalid application of 'sizeof' to 'void'");
            }
            sz->evaluated_size = t->strip_ref()->size_bytes();
        } else if (sz->expr_arg) {
            const Type* t = analyze_expr(*sz->expr_arg);
            if (t->is_void()) {
                diags_.error(sz->span, "invalid application of 'sizeof' to 'void'");
            }
            sz->evaluated_size = t->strip_ref()->size_bytes();
        }
        expr.resolved_type = types_.ulong_long_type();
        return expr.resolved_type;
    }
    if (auto* cs = dynamic_cast<CastExpr*>(&expr)) {
        const Type* target = resolve_type_expr(cs->target_type.get());
        const Type* src = analyze_expr(*cs->operand);
        if (target->is_error() || src->is_error()) {
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        const Type* dst_base = target->unqualified();
        const Type* src_decayed = decay_type(src);
        bool ok = false;
        if (dst_base->is_void()) {
            ok = true;
        } else if (dst_base->is_arithmetic() && src_decayed->is_arithmetic()) {
            ok = true;
        } else if (dst_base->is_pointer() &&
                   (src_decayed->is_pointer() || src_decayed->is_nullptr())) {
            ok = true;
        } else if (cs->kind == CastExpr::Kind::CStyle &&
                   ((dst_base->is_pointer() && src_decayed->is_integer()) ||
                    (dst_base->is_integer() && src_decayed->is_pointer()))) {
            ok = true;
        }
        if (!ok) {
            diags_.error(cs->span, "cannot cast from '" + src->to_string() + "' to '" +
                                       target->to_string() + "'");
            expr.resolved_type = types_.error_type();
        } else {
            expr.resolved_type = target;
        }
        return expr.resolved_type;
    }
    if (auto* sub = dynamic_cast<SubscriptExpr*>(&expr)) {
        const Type* bt = decay_type(analyze_expr(*sub->base));
        const Type* it = decay_type(analyze_expr(*sub->index));
        if (bt->is_error() || it->is_error()) {
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        const PointerType* pt = dynamic_cast<const PointerType*>(bt);
        const Type* idx_t = it;
        if (!pt) {
            pt = dynamic_cast<const PointerType*>(it);
            idx_t = bt;
        }
        if (!pt || !idx_t->is_integer()) {
            diags_.error(sub->span, "subscripted value is not a pointer or array");
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        if (pt->pointee()->is_void()) {
            diags_.error(sub->span, "cannot subscript pointer to 'void'");
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        expr.resolved_type = pt->pointee();
        return expr.resolved_type;
    }
    if (auto* u = dynamic_cast<UnaryExpr*>(&expr)) {
        const Type* ot = analyze_expr(*u->operand);
        if (ot->is_error()) {
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        switch (u->op) {
            case UnaryOp::AddrOf:
                if (!is_lvalue(u->operand.get())) {
                    diags_.error(u->operand->span, "cannot take address of rvalue");
                    expr.resolved_type = types_.error_type();
                } else {
                    expr.resolved_type = types_.get_pointer_type(ot->strip_ref());
                }
                return expr.resolved_type;
            case UnaryOp::Deref: {
                const Type* dt = decay_type(ot);
                auto* pt = dynamic_cast<const PointerType*>(dt);
                if (!pt || pt->pointee()->is_void()) {
                    diags_.error(u->span, "indirection requires non-void pointer operand");
                    expr.resolved_type = types_.error_type();
                } else {
                    expr.resolved_type = pt->pointee();
                }
                return expr.resolved_type;
            }
            case UnaryOp::Neg:
            case UnaryOp::Pos: {
                const Type* base = ot->base_type();
                if (!base->is_arithmetic()) {
                    diags_.error(u->span, "invalid operand type '" + ot->to_string() + "'");
                    expr.resolved_type = types_.error_type();
                } else {
                    expr.resolved_type =
                        (base->is_integer() && integer_rank(base->kind()) < integer_rank(TypeKind::Int))
                            ? types_.int_type()
                            : base;
                }
                return expr.resolved_type;
            }
            case UnaryOp::BitNot: {
                const Type* base = ot->base_type();
                if (!base->is_integer()) {
                    diags_.error(u->span, "bitwise '~' requires integer operand");
                    expr.resolved_type = types_.error_type();
                } else {
                    expr.resolved_type =
                        integer_rank(base->kind()) < integer_rank(TypeKind::Int) ? types_.int_type()
                                                                                 : base;
                }
                return expr.resolved_type;
            }
            case UnaryOp::LogicalNot:
                if (!decay_type(ot)->is_scalar()) {
                    diags_.error(u->span, "invalid operand type '" + ot->to_string() + "' for '!'");
                    expr.resolved_type = types_.error_type();
                } else {
                    expr.resolved_type = types_.bool_type();
                }
                return expr.resolved_type;
            case UnaryOp::PreInc:
            case UnaryOp::PreDec:
            case UnaryOp::PostInc:
            case UnaryOp::PostDec: {
                if (!is_modifiable_lvalue(u->operand.get())) {
                    diags_.error(u->operand->span, "expression is not modifiable");
                    expr.resolved_type = types_.error_type();
                    return expr.resolved_type;
                }
                const Type* base = ot->base_type();
                if (auto* pt = dynamic_cast<const PointerType*>(base)) {
                    if (pt->pointee()->is_void()) {
                        diags_.error(u->operand->span, "cannot increment/decrement 'void*'");
                        expr.resolved_type = types_.error_type();
                        return expr.resolved_type;
                    }
                    expr.resolved_type = base;
                    return expr.resolved_type;
                }
                if (!base->is_arithmetic()) {
                    diags_.error(u->operand->span, "increment/decrement requires arithmetic or pointer");
                    expr.resolved_type = types_.error_type();
                } else {
                    expr.resolved_type = base;
                }
                return expr.resolved_type;
            }
        }
    }
    if (auto* b = dynamic_cast<BinaryExpr*>(&expr)) {
        const Type* lt_raw = analyze_expr(*b->lhs);
        const Type* rt_raw = analyze_expr(*b->rhs);
        if (lt_raw->is_error() || rt_raw->is_error()) {
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        const Type* lt = decay_type(lt_raw);
        const Type* rt = decay_type(rt_raw);

        switch (b->op) {
            case BinaryOp::Comma:
                expr.resolved_type = rt;
                return expr.resolved_type;
            case BinaryOp::Assign:
                if (!is_modifiable_lvalue(b->lhs.get())) {
                    diags_.error(b->lhs->span, "expression is not modifiable");
                    expr.resolved_type = types_.error_type();
                } else if (!is_assignable(lt_raw->strip_ref(), rt_raw)) {
                    diags_.error(b->span, "cannot assign '" + rt_raw->to_string() + "' to '" +
                                              lt_raw->to_string() + "'");
                    expr.resolved_type = types_.error_type();
                } else {
                    expr.resolved_type = lt_raw->base_type();
                }
                return expr.resolved_type;
            case BinaryOp::AddAssign:
            case BinaryOp::SubAssign:
                if (!is_modifiable_lvalue(b->lhs.get())) {
                    diags_.error(b->lhs->span, "expression is not modifiable");
                    expr.resolved_type = types_.error_type();
                } else if (lt->is_pointer() && rt->is_integer()) {
                    auto* pt = dynamic_cast<const PointerType*>(lt);
                    if (pt->pointee()->is_void()) {
                        diags_.error(b->span, "pointer arithmetic on 'void*' is not allowed");
                        expr.resolved_type = types_.error_type();
                    } else {
                        expr.resolved_type = lt;
                    }
                } else if (lt->is_arithmetic() && rt->is_arithmetic()) {
                    expr.resolved_type = lt;
                } else {
                    diags_.error(b->span, "invalid operands to compound assignment");
                    expr.resolved_type = types_.error_type();
                }
                return expr.resolved_type;
            case BinaryOp::MulAssign:
            case BinaryOp::DivAssign:
                if (!is_modifiable_lvalue(b->lhs.get())) {
                    diags_.error(b->lhs->span, "expression is not modifiable");
                    expr.resolved_type = types_.error_type();
                } else if (!lt->is_arithmetic() || !rt->is_arithmetic()) {
                    diags_.error(b->span, "invalid operands to compound assignment");
                    expr.resolved_type = types_.error_type();
                } else {
                    expr.resolved_type = lt;
                }
                return expr.resolved_type;
            case BinaryOp::ModAssign:
            case BinaryOp::BitAndAssign:
            case BinaryOp::BitOrAssign:
            case BinaryOp::BitXorAssign:
            case BinaryOp::ShlAssign:
            case BinaryOp::ShrAssign:
                if (!is_modifiable_lvalue(b->lhs.get())) {
                    diags_.error(b->lhs->span, "expression is not modifiable");
                    expr.resolved_type = types_.error_type();
                } else if (!lt->is_integer() || !rt->is_integer()) {
                    diags_.error(b->span, "integer operands required for compound assignment");
                    expr.resolved_type = types_.error_type();
                } else {
                    expr.resolved_type = lt;
                }
                return expr.resolved_type;
            case BinaryOp::LogicalAnd:
            case BinaryOp::LogicalOr:
                if (!lt->is_scalar() || !rt->is_scalar()) {
                    diags_.error(b->span, "logical operator requires scalar operands");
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
            case BinaryOp::Ge: {
                bool ok = false;
                if (lt->is_arithmetic() && rt->is_arithmetic()) {
                    ok = true;
                } else if (lt->is_pointer() && rt->is_pointer()) {
                    auto* lp = dynamic_cast<const PointerType*>(lt);
                    auto* rp = dynamic_cast<const PointerType*>(rt);
                    ok = (lp->pointee()->unqualified() == rp->pointee()->unqualified()) ||
                         lp->pointee()->is_void() || rp->pointee()->is_void();
                } else if ((b->op == BinaryOp::Eq || b->op == BinaryOp::Ne) &&
                           ((lt->is_pointer() && rt->is_nullptr()) ||
                            (lt->is_nullptr() && rt->is_pointer()) ||
                            (lt->is_nullptr() && rt->is_nullptr()))) {
                    ok = true;
                }
                if (!ok) {
                    diags_.error(b->span, "incompatible operand types '" + lt->to_string() +
                                              "' and '" + rt->to_string() + "' for comparison");
                    expr.resolved_type = types_.error_type();
                } else {
                    expr.resolved_type = types_.bool_type();
                }
                return expr.resolved_type;
            }
            case BinaryOp::Add:
                if (lt->is_pointer() && rt->is_integer()) {
                    auto* pt = dynamic_cast<const PointerType*>(lt);
                    if (pt->pointee()->is_void()) {
                        diags_.error(b->span, "pointer arithmetic on 'void*' is not allowed");
                        expr.resolved_type = types_.error_type();
                    } else {
                        expr.resolved_type = lt;
                    }
                    return expr.resolved_type;
                }
                if (lt->is_integer() && rt->is_pointer()) {
                    auto* pt = dynamic_cast<const PointerType*>(rt);
                    if (pt->pointee()->is_void()) {
                        diags_.error(b->span, "pointer arithmetic on 'void*' is not allowed");
                        expr.resolved_type = types_.error_type();
                    } else {
                        expr.resolved_type = rt;
                    }
                    return expr.resolved_type;
                }
                if (lt->is_arithmetic() && rt->is_arithmetic()) {
                    expr.resolved_type = usual_arithmetic_conversion(lt, rt);
                } else {
                    diags_.error(b->span, "invalid operands to '+'");
                    expr.resolved_type = types_.error_type();
                }
                return expr.resolved_type;
            case BinaryOp::Sub:
                if (lt->is_pointer() && rt->is_integer()) {
                    auto* pt = dynamic_cast<const PointerType*>(lt);
                    if (pt->pointee()->is_void()) {
                        diags_.error(b->span, "pointer arithmetic on 'void*' is not allowed");
                        expr.resolved_type = types_.error_type();
                    } else {
                        expr.resolved_type = lt;
                    }
                    return expr.resolved_type;
                }
                if (lt->is_pointer() && rt->is_pointer()) {
                    auto* lp = dynamic_cast<const PointerType*>(lt);
                    auto* rp = dynamic_cast<const PointerType*>(rt);
                    if (lp->pointee()->unqualified() != rp->pointee()->unqualified() ||
                        lp->pointee()->is_void()) {
                        diags_.error(b->span, "incompatible pointer types for '-'");
                        expr.resolved_type = types_.error_type();
                    } else {
                        expr.resolved_type = types_.long_long_type();
                    }
                    return expr.resolved_type;
                }
                if (lt->is_arithmetic() && rt->is_arithmetic()) {
                    expr.resolved_type = usual_arithmetic_conversion(lt, rt);
                } else {
                    diags_.error(b->span, "invalid operands to '-'");
                    expr.resolved_type = types_.error_type();
                }
                return expr.resolved_type;
            case BinaryOp::Mul:
            case BinaryOp::Div:
                if (!lt->is_arithmetic() || !rt->is_arithmetic()) {
                    diags_.error(b->span, "arithmetic operator requires numeric operands");
                    expr.resolved_type = types_.error_type();
                } else {
                    expr.resolved_type = usual_arithmetic_conversion(lt, rt);
                }
                return expr.resolved_type;
            case BinaryOp::Mod:
            case BinaryOp::BitAnd:
            case BinaryOp::BitOr:
            case BinaryOp::BitXor:
            case BinaryOp::Shl:
            case BinaryOp::Shr:
                if (!lt->is_integer() || !rt->is_integer()) {
                    diags_.error(b->span, "operator requires integer operands");
                    expr.resolved_type = types_.error_type();
                } else {
                    expr.resolved_type = usual_arithmetic_conversion(lt, rt);
                }
                return expr.resolved_type;
        }
    }
    if (auto* t = dynamic_cast<TernaryExpr*>(&expr)) {
        const Type* ct = analyze_expr(*t->cond);
        const Type* tt_raw = analyze_expr(*t->then_expr);
        const Type* et_raw = analyze_expr(*t->else_expr);
        const Type* tt = decay_type(tt_raw);
        const Type* et = decay_type(et_raw);
        if (ct->is_error() || tt->is_error() || et->is_error()) {
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        if (!ct->is_scalar()) {
            diags_.error(t->cond->span, "ternary condition must be scalar");
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        if (is_lvalue(t->then_expr.get()) && is_lvalue(t->else_expr.get()) &&
            tt_raw->base_type() == et_raw->base_type()) {
            bool either_const = tt_raw->strip_ref()->is_const() || et_raw->strip_ref()->is_const();
            expr.resolved_type =
                either_const ? types_.get_const_type(tt_raw->base_type()) : tt_raw->base_type();
            return expr.resolved_type;
        }
        if (tt == et) {
            expr.resolved_type = tt;
        } else if (tt->is_arithmetic() && et->is_arithmetic()) {
            expr.resolved_type = usual_arithmetic_conversion(tt, et);
        } else if (tt->is_pointer() && et->is_nullptr()) {
            expr.resolved_type = tt;
        } else if (tt->is_nullptr() && et->is_pointer()) {
            expr.resolved_type = et;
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
        bool too_few = c->args.size() < fn_type->params().size();
        bool wrong_exact = !fn_type->is_variadic() && c->args.size() != fn_type->params().size();
        if (too_few || wrong_exact) {
            diags_.error(c->span, "no matching function for call to '" + c->callee_name +
                                      "': expected " + std::to_string(fn_type->params().size()) +
                                      (fn_type->is_variadic() ? "+" : "") + " arguments, got " +
                                      std::to_string(c->args.size()));
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        if (!arg_error) {
            for (size_t i = 0; i < fn_type->params().size(); ++i) {
                const Type* pt = fn_type->params()[i];
                if (auto* ref = dynamic_cast<const ReferenceType*>(pt)) {
                    if (!can_bind_reference(ref, *c->args[i], arg_types[i])) {
                        diags_.error(c->args[i]->span,
                                     "cannot bind reference parameter " + std::to_string(i + 1) +
                                         " of type '" + ref->to_string() + "' to '" +
                                         arg_types[i]->to_string() + "'");
                    }
                } else if (!is_assignable(pt, arg_types[i])) {
                    diags_.error(c->args[i]->span,
                                 "cannot convert argument " + std::to_string(i + 1) + " from '" +
                                     arg_types[i]->to_string() + "' to '" + pt->to_string() + "'");
                }
            }
            for (size_t i = fn_type->params().size(); i < c->args.size(); ++i) {
                const Type* dt = decay_type(arg_types[i]);
                if (!dt->is_scalar()) {
                    diags_.error(c->args[i]->span,
                                 "cannot pass non-scalar variadic argument of type '" +
                                     arg_types[i]->to_string() + "'");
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
