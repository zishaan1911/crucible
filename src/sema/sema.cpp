#include "sema/sema.hpp"
#include "sema/mangler.hpp"

#include <algorithm>
#include <unordered_set>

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

enum class ConvRank {
    Exact = 0,
    Promotion = 1,
    Conversion = 2,
    Ellipsis = 3,
    Invalid = 4,
};

}  // namespace

Sema::Sema(TypeArena& types, DiagnosticEngine& diags)
    : types_(types), diags_(diags), root_ns_(std::make_unique<NamespaceScope>()) {
    current_ns_ = root_ns_.get();
    block_using_stack_.emplace_back();
}

NamespaceScope* Sema::get_or_create_child_ns(NamespaceScope* parent, const std::string& name) {
    auto it = parent->children.find(name);
    if (it != parent->children.end()) {
        return it->second.get();
    }
    auto child = std::make_unique<NamespaceScope>();
    child->name = name;
    child->parent = parent;
    NamespaceScope* ptr = child.get();
    parent->children.emplace(name, std::move(child));
    return ptr;
}

NamespaceScope* Sema::resolve_namespace_path(const std::vector<std::string>& parts,
                                             bool is_global_qualified, SourceSpan err_span) {
    if (is_global_qualified) {
        NamespaceScope* cur = root_ns_.get();
        for (const auto& p : parts) {
            auto it = cur->children.find(p);
            if (it == cur->children.end()) {
                diags_.error(err_span, "no namespace named '" + p + "'");
                return nullptr;
            }
            cur = it->second.get();
        }
        return cur;
    }

    if (parts.empty()) {
        return current_ns_;
    }

    NamespaceScope* start = nullptr;
    for (NamespaceScope* scope = current_ns_; scope != nullptr; scope = scope->parent) {
        auto it = scope->children.find(parts[0]);
        if (it != scope->children.end()) {
            start = it->second.get();
            break;
        }
    }
    if (!start) {
        // Also search active block/namespace using-directives for first segment
        for (auto bit = block_using_stack_.rbegin(); !start && bit != block_using_stack_.rend(); ++bit) {
            for (NamespaceScope* uns : *bit) {
                auto it = uns->children.find(parts[0]);
                if (it != uns->children.end()) {
                    start = it->second.get();
                    break;
                }
            }
        }
    }
    if (!start) {
        diags_.error(err_span, "use of undeclared namespace '" + parts[0] + "'");
        return nullptr;
    }
    NamespaceScope* cur = start;
    for (size_t i = 1; i < parts.size(); ++i) {
        auto it = cur->children.find(parts[i]);
        if (it == cur->children.end()) {
            diags_.error(err_span, "no member namespace '" + parts[i] + "' in '" + cur->name + "'");
            return nullptr;
        }
        cur = it->second.get();
    }
    return cur;
}

Symbol* Sema::lookup_symbol(const std::vector<std::string>& ns_parts, bool is_global_qualified,
                            const std::string& name) {
    if (is_global_qualified || !ns_parts.empty()) {
        // Resolve without emitting error here; caller emits if nullptr
        NamespaceScope* cur = is_global_qualified ? root_ns_.get() : nullptr;
        if (!is_global_qualified) {
            for (NamespaceScope* sc = current_ns_; sc != nullptr; sc = sc->parent) {
                auto it = sc->children.find(ns_parts[0]);
                if (it != sc->children.end()) {
                    cur = it->second.get();
                    break;
                }
            }
            if (!cur) return nullptr;
            for (size_t i = 1; i < ns_parts.size(); ++i) {
                auto it = cur->children.find(ns_parts[i]);
                if (it == cur->children.end()) return nullptr;
                cur = it->second.get();
            }
        } else {
            for (const auto& p : ns_parts) {
                auto it = cur->children.find(p);
                if (it == cur->children.end()) return nullptr;
                cur = it->second.get();
            }
        }
        auto sit = cur->symbols.find(name);
        return (sit != cur->symbols.end()) ? sit->second : nullptr;
    }

    // 1. Lexical local scopes (variables, parameters, block type aliases)
    if (Symbol* local = symbols_.lookup(name)) {
        return local;
    }

    // 2. Walk enclosing namespaces + active using-directives
    std::unordered_set<const NamespaceScope*> visited;
    auto search_ns_tree = [&](auto& self, NamespaceScope* ns) -> Symbol* {
        if (!ns || !visited.insert(ns).second) return nullptr;
        auto it = ns->symbols.find(name);
        if (it != ns->symbols.end()) return it->second;
        for (NamespaceScope* uns : ns->using_namespaces) {
            if (Symbol* found = self(self, uns)) return found;
        }
        return nullptr;
    };

    for (auto bit = block_using_stack_.rbegin(); bit != block_using_stack_.rend(); ++bit) {
        for (NamespaceScope* uns : *bit) {
            if (Symbol* found = search_ns_tree(search_ns_tree, uns)) return found;
        }
    }

    for (NamespaceScope* sc = current_ns_; sc != nullptr; sc = sc->parent) {
        if (Symbol* found = search_ns_tree(search_ns_tree, sc)) return found;
    }
    return nullptr;
}

std::vector<FunctionDecl*> Sema::collect_overload_candidates(
    const std::vector<std::string>& ns_parts, bool is_global_qualified, const std::string& name) {
    std::vector<FunctionDecl*> result;
    std::unordered_set<FunctionDecl*> seen_fns;
    auto add_from_ns = [&](NamespaceScope* ns) {
        if (!ns) return;
        auto it = ns->overloads.find(name);
        if (it != ns->overloads.end()) {
            for (FunctionDecl* fn : it->second) {
                if (seen_fns.insert(fn).second) {
                    result.push_back(fn);
                }
            }
        }
    };

    if (is_global_qualified || !ns_parts.empty()) {
        NamespaceScope* cur = is_global_qualified ? root_ns_.get() : nullptr;
        if (!is_global_qualified) {
            for (NamespaceScope* sc = current_ns_; sc != nullptr; sc = sc->parent) {
                auto it = sc->children.find(ns_parts[0]);
                if (it != sc->children.end()) {
                    cur = it->second.get();
                    break;
                }
            }
            if (!cur) return result;
            for (size_t i = 1; i < ns_parts.size(); ++i) {
                auto it = cur->children.find(ns_parts[i]);
                if (it == cur->children.end()) return result;
                cur = it->second.get();
            }
        } else {
            for (const auto& p : ns_parts) {
                auto it = cur->children.find(p);
                if (it == cur->children.end()) return result;
                cur = it->second.get();
            }
        }
        add_from_ns(cur);
        return result;
    }

    std::unordered_set<const NamespaceScope*> visited;
    auto collect_ns_and_usings = [&](auto& self, NamespaceScope* ns) -> void {
        if (!ns || !visited.insert(ns).second) return;
        add_from_ns(ns);
        for (NamespaceScope* uns : ns->using_namespaces) {
            self(self, uns);
        }
    };

    // Check enclosing namespaces + block using-directives at innermost level
    bool checked_blocks = false;
    for (NamespaceScope* sc = current_ns_; sc != nullptr; sc = sc->parent) {
        if (!checked_blocks) {
            checked_blocks = true;
            for (auto bit = block_using_stack_.rbegin(); bit != block_using_stack_.rend(); ++bit) {
                for (NamespaceScope* uns : *bit) {
                    collect_ns_and_usings(collect_ns_and_usings, uns);
                }
            }
        }
        collect_ns_and_usings(collect_ns_and_usings, sc);
        if (!result.empty()) {
            break;
        }
    }
    return result;
}

FunctionDecl* Sema::resolve_overload(const std::vector<FunctionDecl*>& candidates,
                                     const std::vector<std::unique_ptr<Expr>>& args,
                                     const std::vector<const Type*>& arg_types,
                                     SourceSpan call_span, const std::string& callee_name) {
    struct Viable {
        FunctionDecl* fn;
        std::vector<ConvRank> ranks;
    };
    std::vector<Viable> viable;

    for (FunctionDecl* fn : candidates) {
        const auto* fn_type = dynamic_cast<const FunctionType*>(fn->resolved_type);
        if (!fn_type) continue;

        size_t max_params = fn_type->params().size();
        size_t min_params = max_params;
        while (min_params > 0 && fn->params[min_params - 1].default_value != nullptr) {
            --min_params;
        }

        if (args.size() < min_params) continue;
        if (!fn_type->is_variadic() && args.size() > max_params) continue;

        std::vector<ConvRank> ranks;
        bool ok = true;
        for (size_t i = 0; i < args.size(); ++i) {
            if (i >= max_params) {
                if (!decay_type(arg_types[i])->is_scalar()) {
                    ok = false;
                    break;
                }
                ranks.push_back(ConvRank::Ellipsis);
                continue;
            }
            const Type* pt = fn_type->params()[i];
            if (auto* ref = dynamic_cast<const ReferenceType*>(pt)) {
                if (!can_bind_reference(ref, *args[i], arg_types[i])) {
                    ok = false;
                    break;
                }
                bool same_const = (ref->pointee()->is_const() == arg_types[i]->strip_ref()->is_const());
                ranks.push_back(same_const ? ConvRank::Exact : ConvRank::Promotion);
            } else {
                const Type* dst_u = pt->unqualified();
                const Type* src_d = decay_type(arg_types[i]);
                if (dst_u == src_d) {
                    ranks.push_back(ConvRank::Exact);
                } else if (dst_u->is_int() &&
                           (src_d->is_bool() || src_d->kind() == TypeKind::Char ||
                            src_d->kind() == TypeKind::UChar || src_d->kind() == TypeKind::Short ||
                            src_d->kind() == TypeKind::UShort)) {
                    ranks.push_back(ConvRank::Promotion);
                } else if (is_assignable(pt, arg_types[i])) {
                    ranks.push_back(ConvRank::Conversion);
                } else {
                    ok = false;
                    break;
                }
            }
        }
        if (ok) {
            viable.push_back(Viable{fn, std::move(ranks)});
        }
    }

    if (viable.empty()) {
        diags_.error(call_span, "no matching function for call to '" + callee_name + "'");
        return nullptr;
    }
    if (viable.size() == 1) {
        return viable[0].fn;
    }

    auto is_better = [](const Viable& a, const Viable& b) {
        bool strictly_better_somewhere = false;
        for (size_t i = 0; i < a.ranks.size(); ++i) {
            if (static_cast<int>(a.ranks[i]) > static_cast<int>(b.ranks[i])) {
                return false;
            }
            if (static_cast<int>(a.ranks[i]) < static_cast<int>(b.ranks[i])) {
                strictly_better_somewhere = true;
            }
        }
        return strictly_better_somewhere;
    };

    for (size_t i = 0; i < viable.size(); ++i) {
        bool beats_all = true;
        for (size_t j = 0; j < viable.size(); ++j) {
            if (i == j) continue;
            if (!is_better(viable[i], viable[j])) {
                beats_all = false;
                break;
            }
        }
        if (beats_all) {
            return viable[i].fn;
        }
    }

    diags_.error(call_span, "call to '" + callee_name + "' is ambiguous");
    for (const auto& v : viable) {
        diags_.note(v.fn->span, "candidate function");
    }
    return nullptr;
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
        Symbol* sym = lookup_symbol(n->ns_parts, n->is_global_qualified, n->name);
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
            return pt;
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
            if (s_pt->is_const() && !d_pt->is_const()) return false;
            if (d_pt->is_void()) return true;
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

void Sema::predeclare_namespaces(const std::vector<std::unique_ptr<NamespaceDecl>>& nss,
                                 NamespaceScope* parent) {
    for (const auto& ns : nss) {
        NamespaceScope* child = get_or_create_child_ns(parent, ns->name);
        predeclare_namespaces(ns->namespaces, child);
    }
}

void Sema::register_container(const std::vector<TypeAliasDecl>& aliases,
                              const std::vector<UsingNamespaceDecl>& usings,
                              const std::vector<std::unique_ptr<GlobalVarDecl>>& globals,
                              const std::vector<std::unique_ptr<FunctionDecl>>& functions,
                              const std::vector<std::unique_ptr<NamespaceDecl>>& sub_nss,
                              NamespaceScope* scope) {
    NamespaceScope* prev_ns = current_ns_;
    current_ns_ = scope;

    for (const auto& ud : usings) {
        if (NamespaceScope* target =
                resolve_namespace_path(ud.ns_parts, ud.is_global_qualified, ud.span)) {
            scope->using_namespaces.push_back(target);
        }
    }
    for (const auto& al : aliases) {
        register_alias(al, scope);
    }
    for (const auto& gv : globals) {
        register_global(*gv, scope);
    }
    for (const auto& fn : functions) {
        register_function(*fn, scope);
    }
    for (const auto& sub : sub_nss) {
        NamespaceScope* child = get_or_create_child_ns(scope, sub->name);
        register_container(sub->aliases, sub->using_directives, sub->globals, sub->functions,
                           sub->namespaces, child);
    }

    current_ns_ = prev_ns;
}

void Sema::analyze_namespace_bodies(const NamespaceDecl& ns, NamespaceScope* scope) {
    NamespaceScope* prev_ns = current_ns_;
    current_ns_ = scope;

    for (const auto& fn : ns.functions) {
        if (fn->body) {
            analyze_function(*fn);
        }
    }
    for (const auto& sub : ns.namespaces) {
        NamespaceScope* child = get_or_create_child_ns(scope, sub->name);
        analyze_namespace_bodies(*sub, child);
    }

    current_ns_ = prev_ns;
}

bool Sema::analyze(TranslationUnit& tu) {
    predeclare_namespaces(tu.namespaces, root_ns_.get());
    register_container(tu.aliases, tu.using_directives, tu.globals, tu.functions, tu.namespaces,
                       root_ns_.get());

    current_ns_ = root_ns_.get();
    for (auto& fn : tu.functions) {
        if (fn->body) {
            analyze_function(*fn);
        }
    }
    for (const auto& ns : tu.namespaces) {
        NamespaceScope* child = get_or_create_child_ns(root_ns_.get(), ns->name);
        analyze_namespace_bodies(*ns, child);
    }
    return !diags_.has_errors();
}

void Sema::register_alias(const TypeAliasDecl& al, NamespaceScope* ns_scope) {
    const Type* target = resolve_type_expr(al.target_type.get());
    if (ns_scope) {
        if (ns_scope->symbols.count(al.name)) {
            diags_.error(al.span, "redeclaration of type alias '" + al.name + "'");
            return;
        }
        auto sym =
            std::make_unique<Symbol>(Symbol{SymbolKind::TypeAlias, al.name, target, al.span,
                                            nullptr, false, {}});
        ns_scope->symbols.emplace(al.name, sym.get());
        global_sym_arena_.push_back(std::move(sym));
    } else {
        Symbol* sym = symbols_.declare(SymbolKind::TypeAlias, al.name, target, al.span);
        if (!sym) {
            diags_.error(al.span, "redeclaration of type alias '" + al.name + "'");
        }
    }
}

void Sema::register_global(GlobalVarDecl& gv, NamespaceScope* ns_scope) {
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

    gv.mangled_name = Mangler::mangle_global(gv.namespace_path, gv.name, gv.is_extern_c);
    if (ns_scope->symbols.count(gv.name)) {
        diags_.error(gv.span, "redeclaration of global '" + gv.name + "'");
        return;
    }
    auto sym = std::make_unique<Symbol>(
        Symbol{SymbolKind::Variable, gv.name, var_type, gv.span, nullptr, true, gv.mangled_name});
    Symbol* ptr = sym.get();
    global_sym_arena_.push_back(std::move(sym));
    ns_scope->symbols.emplace(gv.name, ptr);
    gv.resolved_symbol = ptr;
}

void Sema::register_function(FunctionDecl& fn, NamespaceScope* ns_scope) {
    const Type* ret_type = resolve_type_expr(fn.return_type.get());
    std::vector<const Type*> param_types;
    param_types.reserve(fn.params.size());
    bool seen_default = false;
    for (auto& p : fn.params) {
        const Type* pt = nullptr;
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
        if (p.default_value) {
            seen_default = true;
            const Type* dt = analyze_expr(*p.default_value);
            if (!is_assignable(pt, dt)) {
                diags_.error(p.default_value->span,
                             "cannot convert default argument from '" + dt->to_string() +
                                 "' to '" + pt->to_string() + "'");
            }
        } else if (seen_default) {
            diags_.error(p.span, "missing default argument on parameter '" + p.name + "'");
        }
        param_types.push_back(pt);
    }

    const FunctionType* fn_type =
        types_.get_function_type(ret_type, param_types, fn.is_variadic);
    fn.resolved_type = fn_type;
    fn.mangled_name = Mangler::mangle_function(fn.namespace_path, fn.name, param_types,
                                               fn.is_extern_c, fn.is_variadic);

    if (ns_scope->symbols.count(fn.name)) {
        diags_.error(fn.span, "redefinition of '" + fn.name + "' as different kind of symbol");
        return;
    }

    auto& candidates = ns_scope->overloads[fn.name];
    for (FunctionDecl*& existing : candidates) {
        const auto* ex_type = dynamic_cast<const FunctionType*>(existing->resolved_type);
        if (!ex_type) continue;
        // Same parameter list (overload signature check)
        if (ex_type->params() == fn_type->params() &&
            ex_type->is_variadic() == fn_type->is_variadic()) {
            if (ex_type->return_type() != fn_type->return_type()) {
                diags_.error(fn.span, "functions that differ only in return type cannot be overloaded");
                diags_.note(existing->span, "previous declaration is here");
                return;
            }
            if (fn.body && existing->body) {
                diags_.error(fn.span, "redefinition of function '" + fn.name + "'");
                diags_.note(existing->span, "previous definition is here");
                return;
            }
            if (fn.body && !existing->body) {
                // Carry over any default arguments from the forward declaration
                for (size_t i = 0; i < fn.params.size(); ++i) {
                    if (!fn.params[i].default_value && existing->params[i].default_value) {
                        fn.params[i].default_value = std::move(existing->params[i].default_value);
                    }
                }
                existing = &fn;
            }
            return;
        }
    }

    candidates.push_back(&fn);
}

void Sema::analyze_function(FunctionDecl& fn) {
    const auto* fn_type = dynamic_cast<const FunctionType*>(fn.resolved_type);
    if (!fn_type) return;

    current_return_type_ = fn_type->return_type();
    current_function_name_ = fn.name;

    symbols_.push_scope();
    block_using_stack_.emplace_back();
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

    block_using_stack_.pop_back();
    symbols_.pop_scope();
    current_return_type_ = nullptr;
    current_function_name_.clear();
}

void Sema::analyze_block(BlockStmt& block, bool push_new_scope) {
    if (push_new_scope) {
        symbols_.push_scope();
        block_using_stack_.emplace_back();
    }
    for (auto& st : block.stmts) {
        analyze_stmt(*st);
    }
    if (push_new_scope) {
        block_using_stack_.pop_back();
        symbols_.pop_scope();
    }
}

void Sema::analyze_stmt(Stmt& stmt) {
    if (auto* b = dynamic_cast<BlockStmt*>(&stmt)) {
        analyze_block(*b, true);
    } else if (auto* al = dynamic_cast<TypeAliasStmt*>(&stmt)) {
        register_alias(al->alias, nullptr);
    } else if (auto* us = dynamic_cast<UsingNamespaceStmt*>(&stmt)) {
        if (NamespaceScope* target = resolve_namespace_path(
                us->directive.ns_parts, us->directive.is_global_qualified, us->span)) {
            block_using_stack_.back().push_back(target);
        }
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
        block_using_stack_.emplace_back();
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
        block_using_stack_.pop_back();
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
        block_using_stack_.emplace_back();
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
        block_using_stack_.pop_back();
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
        Symbol* sym = lookup_symbol(id->ns_parts, id->is_global_qualified, id->name);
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
                        (base->is_integer() &&
                         integer_rank(base->kind()) < integer_rank(TypeKind::Int))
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
                    diags_.error(u->operand->span,
                                 "increment/decrement requires arithmetic or pointer");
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

        const auto* id_callee = dynamic_cast<const IdentifierExpr*>(c->callee.get());
        if (!id_callee || id_callee->name.empty()) {
            diags_.error(c->span, "called object is not a function");
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }

        auto candidates = collect_overload_candidates(
            id_callee->ns_parts, id_callee->is_global_qualified, id_callee->name);
        if (candidates.empty()) {
            diags_.error(c->span, "call to undeclared function '" + id_callee->name + "'");
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        if (arg_error) {
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }

        FunctionDecl* chosen =
            resolve_overload(candidates, c->args, arg_types, c->span, id_callee->name);
        if (!chosen) {
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        const auto* fn_type = dynamic_cast<const FunctionType*>(chosen->resolved_type);
        c->resolved_callee = chosen;
        expr.resolved_type = fn_type->return_type();
        return expr.resolved_type;
    }

    expr.resolved_type = types_.error_type();
    return expr.resolved_type;
}

}  // namespace cppc
