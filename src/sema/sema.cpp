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

Access to_sema_access(AccessSpecifier a) {
    switch (a) {
        case AccessSpecifier::Public: return Access::Public;
        case AccessSpecifier::Protected: return Access::Protected;
        case AccessSpecifier::Private: return Access::Private;
    }
    return Access::Public;
}

std::vector<FunctionDecl*> collect_struct_methods(const StructType* st,
                                                  const std::string& name) {
    std::vector<FunctionDecl*> result;
    for (const StructType* cur = st; cur != nullptr; cur = cur->base()) {
        for (FunctionDecl* m : cur->methods()) {
            if (m->name == name) result.push_back(m);
        }
        if (!result.empty()) break;  // standard C++ name hiding
    }
    return result;
}

bool method_sigs_match(const FunctionDecl* d, const FunctionDecl* b) {
    if (d->is_destructor || b->is_destructor) {
        return d->is_destructor && b->is_destructor;
    }
    if (d->name != b->name || d->is_const_method != b->is_const_method) return false;
    const auto* d_ft = dynamic_cast<const FunctionType*>(d->resolved_type);
    const auto* b_ft = dynamic_cast<const FunctionType*>(b->resolved_type);
    if (!d_ft || !b_ft) return false;
    return d_ft->params() == b_ft->params();
}

bool is_covariant_return(const Type* d_ret, const Type* b_ret) {
    if (d_ret == b_ret) return true;
    if (auto* dp = dynamic_cast<const PointerType*>(d_ret)) {
        if (auto* bp = dynamic_cast<const PointerType*>(b_ret)) {
            if (dp->pointee()->is_const() != bp->pointee()->is_const()) return false;
            const auto* d_st = dynamic_cast<const StructType*>(dp->pointee()->unqualified());
            const auto* b_st = dynamic_cast<const StructType*>(bp->pointee()->unqualified());
            return d_st && b_st && d_st->is_derived_from(b_st);
        }
    }
    if (auto* dr = dynamic_cast<const ReferenceType*>(d_ret)) {
        if (auto* br = dynamic_cast<const ReferenceType*>(b_ret)) {
            if (dr->pointee()->is_const() != br->pointee()->is_const()) return false;
            const auto* d_st = dynamic_cast<const StructType*>(dr->pointee()->unqualified());
            const auto* b_st = dynamic_cast<const StructType*>(br->pointee()->unqualified());
            return d_st && b_st && d_st->is_derived_from(b_st);
        }
    }
    return false;
}

}  // namespace

Sema::Sema(TypeArena& types, DiagnosticEngine& diags)
    : types_(types), diags_(diags), root_ns_(std::make_unique<NamespaceScope>()) {
    current_ns_ = root_ns_.get();
    block_using_stack_.emplace_back();
}

bool Sema::check_access(Access acc, const StructType* owner, SourceSpan sp,
                        const std::string& what) {
    if (acc == Access::Public || current_struct_ == owner) {
        return true;
    }
    if (acc == Access::Protected && current_struct_ && owner &&
        current_struct_->is_derived_from(owner)) {
        return true;
    }
    diags_.error(sp, "'" + what + "' is " +
                         std::string(acc == Access::Private ? "private" : "protected") +
                         " within this context");
    return false;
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
        for (auto bit = block_using_stack_.rbegin(); !start && bit != block_using_stack_.rend();
             ++bit) {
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

NamespaceScope* Sema::find_qualified_namespace(const std::vector<std::string>& ns_parts,
                                               bool is_global_qualified) const {
    if (is_global_qualified) {
        NamespaceScope* cur = root_ns_.get();
        for (const auto& p : ns_parts) {
            auto it = cur->children.find(p);
            if (it == cur->children.end()) return nullptr;
            cur = it->second.get();
        }
        return cur;
    }
    if (ns_parts.empty()) {
        return current_ns_;
    }

    NamespaceScope* cur = nullptr;
    for (NamespaceScope* sc = current_ns_; !cur && sc != nullptr; sc = sc->parent) {
        auto it = sc->children.find(ns_parts[0]);
        if (it != sc->children.end()) {
            cur = it->second.get();
            break;
        }
        for (NamespaceScope* uns : sc->using_namespaces) {
            auto uit = uns->children.find(ns_parts[0]);
            if (uit != uns->children.end()) {
                cur = uit->second.get();
                break;
            }
        }
    }
    for (auto bit = block_using_stack_.rbegin(); !cur && bit != block_using_stack_.rend(); ++bit) {
        for (NamespaceScope* uns : *bit) {
            auto uit = uns->children.find(ns_parts[0]);
            if (uit != uns->children.end()) {
                cur = uit->second.get();
                break;
            }
        }
    }
    if (!cur) return nullptr;
    for (size_t i = 1; i < ns_parts.size(); ++i) {
        auto it = cur->children.find(ns_parts[i]);
        if (it == cur->children.end()) return nullptr;
        cur = it->second.get();
    }
    return cur;
}

Symbol* Sema::lookup_symbol(const std::vector<std::string>& ns_parts, bool is_global_qualified,
                            const std::string& name) {
    if (is_global_qualified || !ns_parts.empty()) {
        NamespaceScope* cur = find_qualified_namespace(ns_parts, is_global_qualified);
        if (!cur) return nullptr;
        auto sit = cur->symbols.find(name);
        return (sit != cur->symbols.end()) ? sit->second : nullptr;
    }

    if (Symbol* local = symbols_.lookup_above(name, local_min_depth_)) {
        return local;
    }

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
        NamespaceScope* cur = find_qualified_namespace(ns_parts, is_global_qualified);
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

namespace {

std::string binary_op_operator_name(BinaryOp op) {
    switch (op) {
        case BinaryOp::Add: return "operator+";
        case BinaryOp::Sub: return "operator-";
        case BinaryOp::Mul: return "operator*";
        case BinaryOp::Div: return "operator/";
        case BinaryOp::Mod: return "operator%";
        case BinaryOp::Eq: return "operator==";
        case BinaryOp::Ne: return "operator!=";
        case BinaryOp::Lt: return "operator<";
        case BinaryOp::Le: return "operator<=";
        case BinaryOp::Gt: return "operator>";
        case BinaryOp::Ge: return "operator>=";
        case BinaryOp::Shl: return "operator<<";
        case BinaryOp::Shr: return "operator>>";
        case BinaryOp::AddAssign: return "operator+=";
        case BinaryOp::SubAssign: return "operator-=";
        case BinaryOp::Assign: return "operator=";
        default: return "";
    }
}

}  // namespace

FunctionDecl* Sema::resolve_overload(const std::vector<FunctionDecl*>& candidates,
                                     const std::vector<std::unique_ptr<Expr>>& args,
                                     const std::vector<const Type*>& arg_types,
                                     SourceSpan call_span, const std::string& callee_name,
                                     bool emit_diag, std::optional<bool> obj_const) {
    std::vector<const Expr*> ptrs;
    ptrs.reserve(args.size());
    for (const auto& a : args) ptrs.push_back(a.get());
    return resolve_overload_exprs(candidates, ptrs, arg_types, call_span, callee_name, emit_diag,
                                  obj_const);
}

FunctionDecl* Sema::resolve_overload_exprs(const std::vector<FunctionDecl*>& candidates,
                                           const std::vector<const Expr*>& args,
                                           const std::vector<const Type*>& arg_types,
                                           SourceSpan call_span, const std::string& callee_name,
                                           bool emit_diag, std::optional<bool> obj_const) {
    struct Viable {
        FunctionDecl* fn;
        std::vector<ConvRank> ranks;
    };
    std::vector<Viable> viable;

    bool has_const_cand = false;
    if (obj_const.has_value() && *obj_const) {
        for (FunctionDecl* fn : candidates) {
            if (fn->is_const_method) {
                has_const_cand = true;
                break;
            }
        }
    }

    for (FunctionDecl* fn : candidates) {
        const auto* fn_type = dynamic_cast<const FunctionType*>(fn->resolved_type);
        if (!fn_type) continue;
        if (obj_const.has_value() && *obj_const && has_const_cand && !fn->is_const_method) {
            continue;
        }

        size_t max_params = fn_type->params().size();
        size_t min_params = max_params;
        while (min_params > 0 && fn->params[min_params - 1].default_value != nullptr) {
            --min_params;
        }

        if (args.size() < min_params) continue;
        if (!fn_type->is_variadic() && args.size() > max_params) continue;

        std::vector<ConvRank> ranks;
        if (obj_const.has_value() && !(*obj_const)) {
            ranks.push_back(fn->is_const_method ? ConvRank::Promotion : ConvRank::Exact);
        }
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
                const Type* ref_target = ref->pointee()->unqualified();
                const Type* arg_u = arg_types[i]->base_type();
                if (ref_target != arg_u) {
                    ranks.push_back(ConvRank::Conversion);
                } else if (ref->is_rvalue()) {
                    ranks.push_back(ConvRank::Exact);
                } else if (!is_lvalue(args[i])) {
                    // Rvalue/xvalue binding to const T& is worse than binding to T&&
                    ranks.push_back(ConvRank::Promotion);
                } else {
                    bool same_const =
                        (ref->pointee()->is_const() == arg_types[i]->strip_ref()->is_const());
                    ranks.push_back(same_const ? ConvRank::Exact : ConvRank::Promotion);
                }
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
        if (emit_diag) {
            diags_.error(call_span, "no matching function for call to '" + callee_name + "'");
        }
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
    if (auto* rt = dynamic_cast<const ResolvedTypeExpr*>(te)) {
        return rt->resolved ? rt->resolved : types_.error_type();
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
        if (!n->template_args.empty()) {
            auto [tmpl, owner_ns] =
                lookup_struct_template(n->ns_parts, n->is_global_qualified, n->name);
            if (!tmpl) {
                diags_.error(n->span, "'" + n->name + "' is not a class template");
                return types_.error_type();
            }
            return instantiate_struct_template(tmpl, owner_ns, n->template_args, n->span);
        }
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
        return types_.get_reference_type(pt, r->is_rvalue);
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
            if (d_pt->unqualified() == s_pt->unqualified()) return true;
            const auto* d_st = dynamic_cast<const StructType*>(d_pt->unqualified());
            const auto* s_st = dynamic_cast<const StructType*>(s_pt->unqualified());
            if (d_st && s_st && s_st->is_derived_from(d_st)) return true;
            return false;
        }
    }
    if (const auto* d_st = dynamic_cast<const StructType*>(dst)) {
        if (const auto* s_st = dynamic_cast<const StructType*>(src)) {
            if (s_st->is_derived_from(d_st)) return true;
        }
    }
    if (dst->is_arithmetic()) {
        if (const auto* et = dynamic_cast<const EnumType*>(src->unqualified())) {
            if (!et->is_scoped()) return true;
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

    const auto* src_st = dynamic_cast<const StructType*>(src_base);
    const auto* dst_st = dynamic_cast<const StructType*>(dst_base);
    bool compatible_struct = (src_base == dst_base) || (src_st && dst_st && src_st->is_derived_from(dst_st));

    if (ref_type->is_rvalue()) {
        if (is_lvalue(&init_expr)) {
            return false;
        }
        if (!target->is_const() && init_type->strip_ref()->is_const()) {
            return false;
        }
        return compatible_struct || is_assignable(dst_base, init_type);
    }

    if (target->is_const()) {
        return compatible_struct || is_assignable(dst_base, init_type);
    }
    if (!is_modifiable_lvalue(&init_expr)) {
        return false;
    }
    return compatible_struct;
}

bool Sema::is_xvalue(const Expr* e) const {
    if (!e || !e->resolved_type || !e->resolved_type->is_rvalue_reference()) return false;
    if (dynamic_cast<const CastExpr*>(e)) return true;
    if (auto* c = dynamic_cast<const CallExpr*>(e)) return c->resolved_callee != nullptr;
    if (auto* mc = dynamic_cast<const MethodCallExpr*>(e)) return mc->resolved_method != nullptr;
    if (auto* sub = dynamic_cast<const SubscriptExpr*>(e)) return sub->resolved_operator != nullptr;
    if (auto* b = dynamic_cast<const BinaryExpr*>(e)) return b->resolved_operator != nullptr;
    if (auto* u = dynamic_cast<const UnaryExpr*>(e)) return u->resolved_operator != nullptr;
    return false;
}

bool Sema::is_lvalue(const Expr* e) const {
    if (!e) return false;
    if (auto* id = dynamic_cast<const IdentifierExpr*>(e)) {
        return (id->resolved_symbol && id->resolved_symbol->kind != SymbolKind::Function) ||
               id->resolved_member_field != nullptr;
    }
    if (auto* u = dynamic_cast<const UnaryExpr*>(e)) {
        if (u->resolved_operator) {
            return u->resolved_type && u->resolved_type->is_lvalue_reference();
        }
        return u->op == UnaryOp::Deref;
    }
    if (auto* sub = dynamic_cast<const SubscriptExpr*>(e)) {
        if (sub->resolved_operator) {
            return sub->resolved_type && sub->resolved_type->is_lvalue_reference();
        }
        return true;
    }
    if (dynamic_cast<const MemberAccessExpr*>(e)) {
        return true;
    }
    if (auto* b = dynamic_cast<const BinaryExpr*>(e)) {
        return b->resolved_operator && b->resolved_type && b->resolved_type->is_lvalue_reference();
    }
    if (auto* c = dynamic_cast<const CallExpr*>(e)) {
        return c->resolved_callee && c->resolved_type && c->resolved_type->is_lvalue_reference();
    }
    if (auto* mc = dynamic_cast<const MethodCallExpr*>(e)) {
        return mc->resolved_method && mc->resolved_type && mc->resolved_type->is_lvalue_reference();
    }
    if (auto* cs = dynamic_cast<const CastExpr*>(e)) {
        return cs->resolved_type && cs->resolved_type->is_lvalue_reference();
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

void Sema::predeclare_structs(const std::vector<std::unique_ptr<StructDecl>>& structs,
                              const std::vector<std::unique_ptr<NamespaceDecl>>& nss,
                              NamespaceScope* scope) {
    for (const auto& sd : structs) {
        if (!sd->template_params.empty()) {
            scope->struct_templates[sd->name] = sd.get();
            struct_tmpl_ns_[sd.get()] = scope;
            continue;
        }
        auto it = scope->symbols.find(sd->name);
        if (it != scope->symbols.end()) {
            if (it->second->kind == SymbolKind::TypeAlias && it->second->type &&
                it->second->type->is_struct()) {
                sd->resolved_type =
                    const_cast<StructType*>(static_cast<const StructType*>(it->second->type));
                continue;
            }
            diags_.error(sd->span, "redefinition of '" + sd->name + "'");
            continue;
        }
        StructType* st = types_.create_struct_type(sd->name, sd->namespace_path, sd->is_class);
        sd->resolved_type = st;
        auto sym = std::make_unique<Symbol>(
            Symbol{SymbolKind::TypeAlias, sd->name, st, sd->span, nullptr, false, {}});
        scope->symbols.emplace(sd->name, sym.get());
        global_sym_arena_.push_back(std::move(sym));
    }
    for (const auto& ns : nss) {
        NamespaceScope* child = get_or_create_child_ns(scope, ns->name);
        predeclare_structs(ns->structs, ns->namespaces, child);
    }
}

void Sema::register_struct_definition(StructDecl& sd, NamespaceScope* ns_scope) {
    (void)ns_scope;
    StructType* st = sd.resolved_type;
    if (!st) return;

    const StructType* prev_struct = current_struct_;
    current_struct_ = st;

    const StructType* base_st = nullptr;
    if (sd.base_type) {
        const Type* bt = resolve_type_expr(sd.base_type.get());
        base_st = dynamic_cast<const StructType*>(bt->unqualified());
        if (!base_st || !base_st->is_complete()) {
            diags_.error(sd.base_type->span, "base class '" + bt->to_string() +
                                                 "' is not a complete struct/class type");
            base_st = nullptr;
        } else if (base_st == st) {
            diags_.error(sd.base_type->span, "class '" + sd.name + "' cannot inherit from itself");
            base_st = nullptr;
        } else {
            st->set_base(base_st, to_sema_access(sd.base_access));
        }
    }

    bool needs_vptr = (base_st && base_st->has_vptr());
    for (const auto& m : sd.methods) {
        if (m->is_virtual) {
            needs_vptr = true;
            break;
        }
    }
    st->set_has_vptr(needs_vptr);

    for (auto& fd : sd.fields) {
        const Type* ft = resolve_type_expr(fd.type.get());
        if (ft->is_void()) {
            diags_.error(fd.span, "field '" + fd.name + "' cannot have type 'void'");
            ft = types_.error_type();
        }
        if (auto* fst = dynamic_cast<const StructType*>(ft->unqualified())) {
            if (!fst->is_complete()) {
                diags_.error(fd.span, "field '" + fd.name + "' has incomplete type '" +
                                          fst->to_string() + "'");
                ft = types_.error_type();
            } else if (fst->is_abstract()) {
                diags_.error(fd.span, "field '" + fd.name + "' has abstract class type '" +
                                          fst->to_string() + "'");
            }
        }
        if (st->find_own_field(fd.name)) {
            diags_.error(fd.span, "duplicate member '" + fd.name + "'");
            continue;
        }
        if (fd.default_init) {
            const Type* dt = analyze_expr(*fd.default_init);
            if (!is_assignable(ft, dt)) {
                diags_.error(fd.default_init->span,
                             "cannot initialize field '" + fd.name + "' with '" + dt->to_string() +
                                 "'");
            }
        }
        st->fields().push_back(FieldInfo{fd.name, ft, 0, to_sema_access(fd.access)});
    }
    st->compute_layout();

    for (auto& m : sd.methods) {
        m->owner_struct = st;
        if (m->is_pure_virtual && !m->is_virtual) {
            diags_.error(m->span, "pure specifier '= 0' requires 'virtual' function");
        }
        const Type* ret_type = resolve_type_expr(m->return_type.get());
        if (!ret_type->is_reference()) {
            if (auto* rst = dynamic_cast<const StructType*>(ret_type->unqualified())) {
                if (rst->is_abstract()) {
                    diags_.error(m->span, "return type cannot be abstract class '" +
                                              rst->to_string() + "'");
                }
            }
        }
        std::vector<const Type*> param_types;
        param_types.reserve(m->params.size());
        bool seen_default = false;
        for (auto& p : m->params) {
            const Type* pt = nullptr;
            if (auto* arr = dynamic_cast<const ArrayTypeExpr*>(p.type.get())) {
                pt = types_.get_pointer_type(resolve_type_expr(arr->element.get()));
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
            if (!pt->is_reference()) {
                if (auto* pst = dynamic_cast<const StructType*>(pt->unqualified())) {
                    if (pst->is_abstract()) {
                        diags_.error(p.span, "parameter cannot have abstract class type '" +
                                                  pst->to_string() + "'");
                    }
                }
            }
            if (p.default_value) {
                seen_default = true;
                const Type* dt = analyze_expr(*p.default_value);
                if (!is_assignable(pt, dt)) {
                    diags_.error(p.default_value->span, "incompatible default argument");
                }
            } else if (seen_default) {
                diags_.error(p.span, "missing default argument on parameter '" + p.name + "'");
            }
            param_types.push_back(pt);
        }
        m->resolved_type = types_.get_function_type(ret_type, param_types, false);
        m->mangled_name =
            Mangler::mangle_method(sd.namespace_path, sd.name, m->name, param_types,
                                   m->is_const_method, m->is_constructor, m->is_destructor);
        if (m->is_constructor) {
            st->ctors().push_back(m.get());
        } else if (m->is_destructor) {
            if (st->destructor()) {
                diags_.error(m->span, "duplicate destructor for '" + sd.name + "'");
            } else {
                st->set_destructor(m.get());
            }
        } else {
            st->methods().push_back(m.get());
        }
    }

    if (base_st) {
        st->vtable() = base_st->vtable();
    }
    for (auto& m : sd.methods) {
        if (m->is_constructor) continue;
        int32_t found_slot = -1;
        for (size_t slot = 0; slot < st->vtable().size(); ++slot) {
            if (method_sigs_match(m.get(), st->vtable()[slot])) {
                found_slot = static_cast<int32_t>(slot);
                break;
            }
        }
        if (found_slot >= 0) {
            FunctionDecl* base_m = st->vtable()[static_cast<size_t>(found_slot)];
            if (!m->is_destructor) {
                const auto* d_ft = dynamic_cast<const FunctionType*>(m->resolved_type);
                const auto* b_ft = dynamic_cast<const FunctionType*>(base_m->resolved_type);
                if (d_ft && b_ft && !is_covariant_return(d_ft->return_type(), b_ft->return_type())) {
                    diags_.error(m->span, "virtual function '" + m->name +
                                              "' has incompatible return type overriding base");
                }
            }
            m->is_virtual = true;
            m->vtable_index = found_slot;
            st->vtable()[static_cast<size_t>(found_slot)] = m.get();
        } else {
            if (m->is_override) {
                diags_.error(m->span, "method '" + m->name +
                                          "' marked 'override' does not override any virtual method");
            }
            if (m->is_virtual) {
                m->vtable_index = static_cast<int32_t>(st->vtable().size());
                st->vtable().push_back(m.get());
            }
        }
    }

    if (st->has_vptr() || !st->vtable().empty()) {
        st->set_has_vptr(true);
        st->set_vtable_symbol(Mangler::mangle_vtable(sd.namespace_path, sd.name));
        for (FunctionDecl* vf : st->vtable()) {
            if (vf->is_pure_virtual) {
                st->set_abstract(true);
                break;
            }
        }
    }

    current_struct_ = prev_struct;
}

void Sema::register_enum(EnumDecl& ed, NamespaceScope* ns_scope) {
    const Type* underlying = types_.int_type();
    if (ed.underlying_type) {
        underlying = resolve_type_expr(ed.underlying_type.get());
        if (!underlying->is_error() && !underlying->is_integer()) {
            diags_.error(ed.underlying_type->span, "enum underlying type must be integral");
            underlying = types_.int_type();
        }
    }
    EnumType* et = types_.create_enum_type(ed.name, ed.namespace_path, ed.is_scoped, underlying);
    int64_t next_val = 0;
    for (auto& e : ed.enumerators) {
        int64_t val = next_val;
        if (e.value) {
            auto cv = eval_const_int_expr(e.value.get());
            if (!cv) {
                diags_.error(e.value->span, "enumerator value must be an integer constant expression");
            } else {
                val = *cv;
            }
        }
        e.resolved_value = val;
        et->add_enumerator(e.name, val);
        next_val = val + 1;
    }
    ed.resolved_type = et;
    if (ns_scope) {
        if (ns_scope->symbols.count(ed.name)) {
            diags_.error(ed.span, "redeclaration of '" + ed.name + "'");
            return;
        }
        ns_scope->enums[ed.name] = et;
        auto type_sym = std::make_unique<Symbol>(
            Symbol{SymbolKind::TypeAlias, ed.name, et, ed.span, nullptr, false, {}, 0});
        ns_scope->symbols.emplace(ed.name, type_sym.get());
        global_sym_arena_.push_back(std::move(type_sym));

        if (!ed.is_scoped) {
            for (const auto& e : ed.enumerators) {
                if (ns_scope->symbols.count(e.name)) {
                    diags_.error(e.span, "redeclaration of enumerator '" + e.name + "'");
                    continue;
                }
                auto esym = std::make_unique<Symbol>(Symbol{
                    SymbolKind::EnumConstant, e.name, et, e.span, nullptr, false, {},
                    e.resolved_value});
                ns_scope->symbols.emplace(e.name, esym.get());
                global_sym_arena_.push_back(std::move(esym));
            }
        }
    }
}

const EnumType* Sema::lookup_enum(const std::vector<std::string>& ns_parts,
                                  bool is_global_qualified, const std::string& name) const {
    if (is_global_qualified || !ns_parts.empty()) {
        NamespaceScope* cur = find_qualified_namespace(ns_parts, is_global_qualified);
        if (!cur) return nullptr;
        auto eit = cur->enums.find(name);
        return (eit != cur->enums.end()) ? eit->second : nullptr;
    }
    std::unordered_set<const NamespaceScope*> visited;
    auto search = [&](auto& self, NamespaceScope* ns) -> const EnumType* {
        if (!ns || !visited.insert(ns).second) return nullptr;
        auto it = ns->enums.find(name);
        if (it != ns->enums.end()) return it->second;
        for (NamespaceScope* uns : ns->using_namespaces) {
            if (const EnumType* found = self(self, uns)) return found;
        }
        return nullptr;
    };
    for (auto bit = block_using_stack_.rbegin(); bit != block_using_stack_.rend(); ++bit) {
        for (NamespaceScope* uns : *bit) {
            if (const EnumType* found = search(search, uns)) return found;
        }
    }
    for (NamespaceScope* sc = current_ns_; sc != nullptr; sc = sc->parent) {
        if (const EnumType* found = search(search, sc)) return found;
    }
    return nullptr;
}

void Sema::register_container(const std::vector<TypeAliasDecl>& aliases,
                              const std::vector<UsingNamespaceDecl>& usings,
                              const std::vector<std::unique_ptr<EnumDecl>>& enums,
                              const std::vector<std::unique_ptr<StructDecl>>& structs,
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
    for (const auto& ed : enums) {
        register_enum(*ed, scope);
    }
    for (const auto& al : aliases) {
        register_alias(al, scope);
    }
    for (const auto& sd : structs) {
        if (!sd->template_params.empty()) continue;
        register_struct_definition(*sd, scope);
    }
    for (const auto& gv : globals) {
        register_global(*gv, scope);
    }
    for (const auto& fn : functions) {
        if (!fn->template_params.empty()) {
            scope->func_templates[fn->name].push_back(fn.get());
            func_tmpl_ns_[fn.get()] = scope;
            continue;
        }
        register_function(*fn, scope);
    }
    for (const auto& sub : sub_nss) {
        NamespaceScope* child = get_or_create_child_ns(scope, sub->name);
        register_container(sub->aliases, sub->using_directives, sub->enums, sub->structs,
                           sub->globals, sub->functions, sub->namespaces, child);
    }

    current_ns_ = prev_ns;
}

void Sema::analyze_struct_methods(StructDecl& sd) {
    const StructType* prev_struct = current_struct_;
    current_struct_ = sd.resolved_type;
    for (auto& m : sd.methods) {
        if (m->body) {
            analyze_function(*m);
        }
    }
    current_struct_ = prev_struct;
}

void Sema::analyze_namespace_bodies(const NamespaceDecl& ns, NamespaceScope* scope) {
    NamespaceScope* prev_ns = current_ns_;
    current_ns_ = scope;

    for (const auto& sd : ns.structs) {
        if (!sd->template_params.empty()) continue;
        analyze_struct_methods(*sd);
    }
    for (const auto& fn : ns.functions) {
        if (!fn->template_params.empty()) continue;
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
    current_tu_ = &tu;
    predeclare_namespaces(tu.namespaces, root_ns_.get());
    predeclare_structs(tu.structs, tu.namespaces, root_ns_.get());
    register_container(tu.aliases, tu.using_directives, tu.enums, tu.structs, tu.globals,
                       tu.functions, tu.namespaces, root_ns_.get());

    current_ns_ = root_ns_.get();
    for (const auto& sd : tu.structs) {
        if (!sd->template_params.empty()) continue;
        analyze_struct_methods(*sd);
    }
    for (auto& fn : tu.functions) {
        if (!fn->template_params.empty()) continue;
        if (fn->body) {
            analyze_function(*fn);
        }
    }
    for (const auto& ns : tu.namespaces) {
        NamespaceScope* child = get_or_create_child_ns(root_ns_.get(), ns->name);
        analyze_namespace_bodies(*ns, child);
    }

    while (!pending_struct_bodies_.empty() || !pending_func_bodies_.empty()) {
        auto s_batch = std::move(pending_struct_bodies_);
        pending_struct_bodies_.clear();
        for (auto& [sd, ns] : s_batch) {
            NamespaceScope* prev = current_ns_;
            current_ns_ = ns ? ns : root_ns_.get();
            analyze_struct_methods(*sd);
            current_ns_ = prev;
        }
        auto f_batch = std::move(pending_func_bodies_);
        pending_func_bodies_.clear();
        for (auto& [fn, ns] : f_batch) {
            NamespaceScope* prev = current_ns_;
            current_ns_ = ns ? ns : root_ns_.get();
            if (fn->body) analyze_function(*fn);
            current_ns_ = prev;
        }
    }

    current_tu_ = nullptr;
    return !diags_.has_errors();
}

void Sema::register_alias(const TypeAliasDecl& al, NamespaceScope* ns_scope) {
    const Type* target = resolve_type_expr(al.target_type.get());
    if (ns_scope) {
        if (ns_scope->symbols.count(al.name)) {
            diags_.error(al.span, "redeclaration of type alias '" + al.name + "'");
            return;
        }
        auto sym = std::make_unique<Symbol>(
            Symbol{SymbolKind::TypeAlias, al.name, target, al.span, nullptr, false, {}});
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
    const Type* pre_init_t = nullptr;
    if (contains_auto(gv.type.get())) {
        if (!gv.init) {
            diags_.error(gv.span, "declaration of variable '" + gv.name +
                                      "' with deduced type 'auto' requires an initializer");
            var_type = types_.error_type();
        } else {
            pre_init_t = analyze_expr(*gv.init);
            const Type* deduced = deduce_auto_type(gv.type.get(), pre_init_t, gv.span);
            var_type = substitute_auto(gv.type.get(), deduced);
        }
    } else if (auto* arr_expr = dynamic_cast<ArrayTypeExpr*>(gv.type.get())) {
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
            const Type* it = pre_init_t ? pre_init_t : analyze_expr(*gv.init);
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
    const Type* ret_type = nullptr;
    if (contains_auto(fn.return_type.get())) {
        fn.has_auto_return = true;
        ret_type = types_.void_type();
    } else {
        ret_type = resolve_type_expr(fn.return_type.get());
    }
    if (!ret_type->is_reference()) {
        if (auto* rst = dynamic_cast<const StructType*>(ret_type->unqualified())) {
            if (rst->is_abstract()) {
                diags_.error(fn.span, "return type cannot be abstract class '" +
                                          rst->to_string() + "'");
            }
        }
    }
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
        if (!pt->is_reference()) {
            if (auto* pst = dynamic_cast<const StructType*>(pt->unqualified())) {
                if (pst->is_abstract()) {
                    diags_.error(p.span, "parameter cannot have abstract class type '" +
                                             pst->to_string() + "'");
                }
            }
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
        if (ex_type->params() == fn_type->params() &&
            ex_type->is_variadic() == fn_type->is_variadic()) {
            if (ex_type->return_type() != fn_type->return_type()) {
                diags_.error(fn.span,
                             "functions that differ only in return type cannot be overloaded");
                diags_.note(existing->span, "previous declaration is here");
                return;
            }
            if (fn.body && existing->body) {
                diags_.error(fn.span, "redefinition of function '" + fn.name + "'");
                diags_.note(existing->span, "previous definition is here");
                return;
            }
            if (fn.body && !existing->body) {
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
    if (analyzed_functions_.count(&fn) || analyzing_functions_.count(&fn)) return;
    const auto* fn_type = dynamic_cast<const FunctionType*>(fn.resolved_type);
    if (!fn_type) return;
    analyzing_functions_.insert(&fn);

    const StructType* prev_struct = current_struct_;
    bool prev_const_method = current_method_const_;
    const Type* prev_ret_type = current_return_type_;
    std::string prev_fn_name = current_function_name_;
    bool prev_deducing_ret = deducing_return_type_;
    const Type* prev_deduced_ret = deduced_return_type_;
    size_t prev_min_depth = local_min_depth_;
    int prev_break_depth = break_depth_;
    int prev_cont_depth = continue_depth_;

    current_return_type_ = fn_type->return_type();
    current_function_name_ = fn.name;
    deducing_return_type_ = fn.has_auto_return;
    deduced_return_type_ = nullptr;
    local_min_depth_ = 0;
    break_depth_ = 0;
    continue_depth_ = 0;
    if (fn.is_method) {
        current_struct_ = fn.owner_struct;
        current_method_const_ = fn.is_const_method;
    }

    symbols_.push_scope();
    block_using_stack_.emplace_back();

    if (fn.is_method && !fn.is_static && current_struct_) {
        const Type* pointee =
            fn.is_const_method ? types_.get_const_type(current_struct_) : current_struct_;
        fn.this_symbol =
            symbols_.declare(SymbolKind::Parameter, "this", types_.get_pointer_type(pointee), fn.span);
    }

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

    if (fn.is_constructor && current_struct_) {
        std::unordered_set<std::string> seen_inits;
        for (auto& mi : fn.member_inits) {
            if (!seen_inits.insert(mi.field_name).second) {
                diags_.error(mi.span, "duplicate member initializer '" + mi.field_name + "'");
                continue;
            }
            if (current_struct_->base() && mi.field_name == current_struct_->base()->name()) {
                mi.is_base_init = true;
                const StructType* base_st = current_struct_->base();
                std::vector<const Type*> arg_ts;
                for (auto& a : mi.args) {
                    arg_ts.push_back(analyze_expr(*a));
                }
                if (!base_st->ctors().empty()) {
                    FunctionDecl* chosen = resolve_overload(base_st->ctors(), mi.args, arg_ts,
                                                            mi.span, base_st->name());
                    if (chosen) {
                        check_access(to_sema_access(chosen->access), base_st, mi.span,
                                     base_st->name());
                        mi.resolved_ctor = chosen;
                    }
                } else if (!mi.args.empty()) {
                    diags_.error(mi.span, "no matching constructor for base class '" +
                                              base_st->to_string() + "'");
                }
                continue;
            }
            const FieldInfo* fi = current_struct_->find_own_field(mi.field_name);
            if (!fi) {
                diags_.error(mi.span, "class '" + current_struct_->name() +
                                          "' does not have any field named '" + mi.field_name + "'");
                continue;
            }
            mi.resolved_field = fi;
            std::vector<const Type*> arg_ts;
            for (auto& a : mi.args) {
                arg_ts.push_back(analyze_expr(*a));
            }
            if (auto* sub_st = dynamic_cast<const StructType*>(fi->type->unqualified())) {
                if (!sub_st->ctors().empty()) {
                    if (mi.args.size() == 1 && arg_ts[0]->base_type() == sub_st) {
                        FunctionDecl* found = resolve_overload(
                            sub_st->ctors(), mi.args, arg_ts, mi.span, sub_st->name(), false);
                        if (found) {
                            check_access(to_sema_access(found->access), sub_st, mi.span,
                                         sub_st->name());
                            mi.resolved_ctor = found;
                        }
                    } else {
                        FunctionDecl* found = resolve_overload(sub_st->ctors(), mi.args, arg_ts,
                                                               mi.span, sub_st->name());
                        if (found) {
                            check_access(to_sema_access(found->access), sub_st, mi.span,
                                         sub_st->name());
                            mi.resolved_ctor = found;
                        }
                    }
                } else if (mi.args.size() == 1 &&
                           !is_assignable(fi->type, arg_ts[0])) {
                    diags_.error(mi.span, "incompatible member initializer for '" + mi.field_name + "'");
                }
            } else {
                if (mi.args.size() > 1) {
                    diags_.error(mi.span, "scalar member initializer takes at most 1 argument");
                } else if (mi.args.size() == 1 && !is_assignable(fi->type, arg_ts[0])) {
                    diags_.error(mi.span, "cannot initialize field '" + mi.field_name +
                                              "' of type '" + fi->type->to_string() + "' with '" +
                                              arg_ts[0]->to_string() + "'");
                }
            }
        }
    }

    if (fn.body) {
        analyze_block(*fn.body, false);
    }

    if (fn.has_auto_return) {
        const Type* final_ret = types_.void_type();
        if (deduced_return_type_) {
            final_ret = substitute_auto(fn.return_type.get(), deduced_return_type_);
        }
        fn.resolved_type = types_.get_function_type(final_ret, fn_type->params(), fn.is_variadic);
        fn.has_auto_return = false;
    }

    block_using_stack_.pop_back();
    symbols_.pop_scope();
    current_return_type_ = prev_ret_type;
    current_function_name_ = std::move(prev_fn_name);
    current_struct_ = prev_struct;
    current_method_const_ = prev_const_method;
    deducing_return_type_ = prev_deducing_ret;
    deduced_return_type_ = prev_deduced_ret;
    local_min_depth_ = prev_min_depth;
    break_depth_ = prev_break_depth;
    continue_depth_ = prev_cont_depth;
    analyzing_functions_.erase(&fn);
    analyzed_functions_.insert(&fn);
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
    } else if (auto* rf = dynamic_cast<RangeForStmt*>(&stmt)) {
        const Type* rt = analyze_expr(*rf->range_expr);
        rf->resolved_range_type = rt;
        const Type* elem_t = types_.error_type();
        if (!rt->is_error()) {
            const Type* stripped = rt->strip_ref();
            if (auto* arr = dynamic_cast<const ArrayType*>(stripped->unqualified())) {
                rf->is_array_range = true;
                rf->array_count = arr->count();
                elem_t = stripped->is_const() ? types_.get_const_type(arr->element_type())
                                              : arr->element_type();
            } else if (auto* st = dynamic_cast<const StructType*>(stripped->unqualified())) {
                bool obj_const = stripped->is_const();
                std::vector<FunctionDecl*> b_cands = collect_struct_methods(st, "begin");
                std::vector<FunctionDecl*> e_cands = collect_struct_methods(st, "end");
                std::vector<const Expr*> no_exprs;
                std::vector<const Type*> no_types;
                FunctionDecl* bf =
                    b_cands.empty()
                        ? nullptr
                        : resolve_overload_exprs(b_cands, no_exprs, no_types, rf->range_expr->span,
                                                 "begin", true, obj_const);
                FunctionDecl* ef =
                    e_cands.empty()
                        ? nullptr
                        : resolve_overload_exprs(e_cands, no_exprs, no_types, rf->range_expr->span,
                                                 "end", true, obj_const);
                if (!bf || !ef) {
                    diags_.error(rf->range_expr->span,
                                 "range type '" + stripped->to_string() +
                                     "' must provide begin() and end()");
                } else {
                    const auto* bft = dynamic_cast<const FunctionType*>(bf->resolved_type);
                    const auto* eft = dynamic_cast<const FunctionType*>(ef->resolved_type);
                    const auto* bpt =
                        bft ? dynamic_cast<const PointerType*>(bft->return_type()->unqualified())
                            : nullptr;
                    const auto* ept =
                        eft ? dynamic_cast<const PointerType*>(eft->return_type()->unqualified())
                            : nullptr;
                    if (!bpt || !ept ||
                        bpt->pointee()->unqualified() != ept->pointee()->unqualified()) {
                        diags_.error(rf->range_expr->span,
                                     "range begin()/end() must return matching pointer iterators");
                    } else {
                        rf->begin_method = bf;
                        rf->end_method = ef;
                        rf->iter_type = bpt;
                        elem_t = bpt->pointee();
                    }
                }
            } else {
                diags_.error(rf->range_expr->span,
                             "invalid range expression of type '" + rt->to_string() +
                                 "' in range-based 'for'");
            }
        }
        rf->elem_type = elem_t;

        const Type* var_t = nullptr;
        if (contains_auto(rf->var_type.get())) {
            const Type* d = deduce_auto_type(rf->var_type.get(), elem_t, rf->var_span);
            var_t = substitute_auto(rf->var_type.get(), d);
        } else {
            var_t = resolve_type_expr(rf->var_type.get());
        }
        rf->resolved_var_type = var_t;

        if (!elem_t->is_error() && !var_t->is_error()) {
            if (auto* ref = dynamic_cast<const ReferenceType*>(var_t)) {
                const Type* dst_base = ref->pointee()->unqualified();
                const Type* src_base = elem_t->unqualified();
                if (elem_t->is_const() && !ref->pointee()->is_const()) {
                    diags_.error(rf->var_span,
                                 "binding reference discards qualifiers in range 'for'");
                } else if (dst_base != src_base) {
                    diags_.error(rf->var_span, "incompatible reference type in range 'for'");
                }
            } else if (auto* est = dynamic_cast<const StructType*>(var_t->unqualified())) {
                if (!est->ctors().empty()) {
                    IdentifierExpr dummy_id(rf->var_span, "__elem");
                    Symbol dummy_sym{
                        SymbolKind::Variable, "__elem", elem_t, rf->var_span, nullptr, false, {},
                        0};
                    dummy_id.resolved_symbol = &dummy_sym;
                    std::vector<const Expr*> one_e{&dummy_id};
                    std::vector<const Type*> one_t{elem_t};
                    FunctionDecl* cc = resolve_overload_exprs(
                        est->ctors(), one_e, one_t, rf->var_span, est->name(), false);
                    if (cc) {
                        check_access(to_sema_access(cc->access), est, rf->var_span, est->name());
                        rf->elem_copy_ctor = cc;
                    } else if (elem_t->unqualified() != est) {
                        diags_.error(rf->var_span, "cannot initialize loop variable");
                    }
                } else if (!is_assignable(var_t, elem_t)) {
                    diags_.error(rf->var_span, "cannot initialize loop variable");
                }
            } else if (!is_assignable(var_t, elem_t)) {
                diags_.error(rf->var_span, "cannot initialize loop variable of type '" +
                                               var_t->to_string() + "' with element of type '" +
                                               elem_t->to_string() + "'");
            }
        }

        symbols_.push_scope();
        block_using_stack_.emplace_back();
        Symbol* vsym = symbols_.declare(SymbolKind::Variable, rf->var_name, var_t, rf->var_span);
        if (!vsym) {
            diags_.error(rf->var_span, "redeclaration of variable '" + rf->var_name + "'");
        }
        rf->resolved_var = vsym;
        ++break_depth_;
        ++continue_depth_;
        analyze_stmt(*rf->body);
        --continue_depth_;
        --break_depth_;
        block_using_stack_.pop_back();
        symbols_.pop_scope();
    } else if (auto* sw = dynamic_cast<SwitchStmt*>(&stmt)) {
        const Type* ct = analyze_expr(*sw->cond);
        if (!ct->is_error() && !ct->is_integer() && !ct->is_enum()) {
            diags_.error(sw->cond->span, "switch condition must have integer or enum type");
        }
        const auto* scoped_enum = dynamic_cast<const EnumType*>(ct->unqualified());
        if (scoped_enum && !scoped_enum->is_scoped()) scoped_enum = nullptr;

        std::vector<int64_t> seen_cases;
        bool seen_default = false;
        ++break_depth_;
        symbols_.push_scope();
        block_using_stack_.emplace_back();
        for (auto& c : sw->cases) {
            if (c.value_expr) {
                const Type* vt = analyze_expr(*c.value_expr);
                if (scoped_enum && !vt->is_error() && vt->unqualified() != scoped_enum) {
                    diags_.error(c.value_expr->span,
                                 "case value type '" + vt->to_string() +
                                     "' does not match switch enum type '" +
                                     scoped_enum->to_string() + "'");
                }
                auto cv = eval_const_int_expr(c.value_expr.get());
                if (!cv) {
                    diags_.error(c.value_expr->span, "case label does not reduce to an integer constant");
                } else {
                    c.value = *cv;
                }
            }
            if (c.value.has_value()) {
                if (std::find(seen_cases.begin(), seen_cases.end(), *c.value) != seen_cases.end()) {
                    diags_.error(c.span, "duplicate case value '" + std::to_string(*c.value) + "'");
                } else {
                    seen_cases.push_back(*c.value);
                }
            } else if (!c.value_expr) {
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
        if (deducing_return_type_) {
            if (!r->value) {
                if (deduced_return_type_ && !deduced_return_type_->is_void()) {
                    diags_.error(r->span, "inconsistent deduction for 'auto' return type");
                } else {
                    deduced_return_type_ = types_.void_type();
                }
            } else {
                const Type* vt = analyze_expr(*r->value);
                const Type* dec = vt->is_error() ? vt : decay_type(vt);
                if (!dec->is_error()) {
                    if (!deduced_return_type_) {
                        deduced_return_type_ = dec;
                    } else if (deduced_return_type_ != dec && !is_assignable(deduced_return_type_, dec)) {
                        diags_.error(r->span, "inconsistent deduction for 'auto' return type");
                    }
                }
            }
        } else if (current_return_type_->is_void()) {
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
        const Type* pre_init_t = nullptr;
        if (contains_auto(item.type.get())) {
            if (item.is_direct_init && item.ctor_args.size() == 1) {
                pre_init_t = analyze_expr(*item.ctor_args[0]);
                const Type* d = deduce_auto_type(item.type.get(), pre_init_t, item.span);
                var_type = substitute_auto(item.type.get(), d);
            } else if (item.init && !dynamic_cast<const InitListExpr*>(item.init.get())) {
                pre_init_t = analyze_expr(*item.init);
                const Type* d = deduce_auto_type(item.type.get(), pre_init_t, item.span);
                var_type = substitute_auto(item.type.get(), d);
            } else {
                diags_.error(item.span, "declaration of variable '" + item.name +
                                            "' with deduced type 'auto' requires an initializer");
                var_type = types_.error_type();
            }
        } else if (auto* arr_expr = dynamic_cast<ArrayTypeExpr*>(item.type.get())) {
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
        if (var_type->is_reference() && !item.init && !item.is_direct_init) {
            diags_.error(item.span, "reference variable '" + item.name + "' requires an initializer");
        }
        if (var_type->is_const() && !var_type->is_array() && !var_type->is_struct() &&
            !item.init && !item.is_direct_init) {
            diags_.error(item.span, "const variable '" + item.name + "' requires an initializer");
        }

        const auto* st = dynamic_cast<const StructType*>(var_type->unqualified());
        if (st && st->is_abstract() && !var_type->is_reference()) {
            diags_.error(item.span,
                         "cannot declare variable of abstract class '" + st->to_string() + "'");
        }

        if (item.is_direct_init) {
            std::vector<const Type*> arg_ts;
            if (pre_init_t && item.ctor_args.size() == 1) {
                arg_ts.push_back(pre_init_t);
            } else {
                for (auto& a : item.ctor_args) {
                    arg_ts.push_back(analyze_expr(*a));
                }
            }
            if (st) {
                if (item.ctor_args.size() == 1 && arg_ts[0]->base_type() == st &&
                    st->ctors().empty()) {
                    // Trivial copy construction
                } else if (!st->ctors().empty()) {
                    FunctionDecl* chosen =
                        resolve_overload(st->ctors(), item.ctor_args, arg_ts, item.span, st->name());
                    if (chosen) {
                        check_access(to_sema_access(chosen->access), st, item.span, st->name());
                        item.resolved_ctor = chosen;
                    }
                } else if (!item.ctor_args.empty()) {
                    diags_.error(item.span, "no matching constructor for '" + st->to_string() + "'");
                }
            } else {
                if (item.ctor_args.size() != 1 || !is_assignable(var_type, arg_ts[0])) {
                    diags_.error(item.span, "invalid direct initialization for '" +
                                                var_type->to_string() + "'");
                }
            }
        } else if (item.init) {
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
                } else if (st) {
                    std::vector<const Type*> el_ts;
                    for (auto& el : ilist->elements) {
                        el_ts.push_back(analyze_expr(*el));
                    }
                    if (!st->ctors().empty()) {
                        FunctionDecl* chosen =
                            resolve_overload(st->ctors(), ilist->elements, el_ts, ilist->span,
                                             st->name());
                        if (chosen) {
                            check_access(to_sema_access(chosen->access), st, ilist->span, st->name());
                            item.resolved_ctor = chosen;
                        }
                    } else {
                        if (ilist->elements.size() > st->fields().size()) {
                            diags_.error(ilist->span, "too many initializers for struct '" +
                                                          st->name() + "'");
                        }
                        for (size_t k = 0;
                             k < ilist->elements.size() && k < st->fields().size(); ++k) {
                            if (!is_assignable(st->fields()[k].type, el_ts[k])) {
                                diags_.error(ilist->elements[k]->span,
                                             "cannot initialize field '" + st->fields()[k].name +
                                                 "' with '" + el_ts[k]->to_string() + "'");
                            }
                        }
                    }
                    ilist->resolved_type = st;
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
                const Type* init_type = pre_init_t ? pre_init_t : analyze_expr(*item.init);
                if (auto* ref = dynamic_cast<const ReferenceType*>(var_type)) {
                    if (!can_bind_reference(ref, *item.init, init_type)) {
                        diags_.error(item.init->span,
                                     "cannot bind reference '" + ref->to_string() + "' to '" +
                                         init_type->to_string() + "'");
                    }
                } else if (var_type->is_array()) {
                    diags_.error(item.init->span, "array must be initialized with brace list");
                } else if (st && !st->ctors().empty()) {
                    std::vector<const Expr*> one_expr{item.init.get()};
                    std::vector<const Type*> one_type{init_type};
                    FunctionDecl* found_ctor = resolve_overload_exprs(
                        st->ctors(), one_expr, one_type, item.init->span, st->name(), false);
                    if (found_ctor) {
                        check_access(to_sema_access(found_ctor->access), st, item.init->span,
                                     st->name());
                        item.resolved_ctor = found_ctor;
                    } else if (init_type->base_type() == st) {
                        bool has_move_ctor = false;
                        for (FunctionDecl* c : st->ctors()) {
                            auto* ft = dynamic_cast<const FunctionType*>(c->resolved_type);
                            if (ft && ft->params().size() == 1 &&
                                ft->params()[0]->is_rvalue_reference() &&
                                ft->params()[0]->base_type() == st) {
                                has_move_ctor = true;
                                break;
                            }
                        }
                        if (has_move_ctor) {
                            diags_.error(item.init->span,
                                         "cannot copy move-only type '" + st->to_string() + "'");
                        }
                    } else if (!is_assignable(var_type, init_type)) {
                        diags_.error(item.init->span, "cannot convert '" + init_type->to_string() +
                                                          "' to '" + st->to_string() + "'");
                    }
                } else if (!is_assignable(var_type, init_type)) {
                    diags_.error(item.init->span,
                                 "cannot initialize variable of type '" + var_type->to_string() +
                                     "' with value of type '" + init_type->to_string() + "'");
                }
            }
        } else if (st && !st->ctors().empty()) {
            // Default constructor check for `T x;`
            std::vector<std::unique_ptr<Expr>> no_args;
            std::vector<const Type*> no_types;
            FunctionDecl* chosen =
                resolve_overload(st->ctors(), no_args, no_types, item.span, st->name());
            if (chosen) {
                check_access(to_sema_access(chosen->access), st, item.span, st->name());
                item.resolved_ctor = chosen;
            }
        }

        Symbol* sym = symbols_.declare(SymbolKind::Variable, item.name, var_type, item.span);
        if (!sym) {
            diags_.error(item.span, "redeclaration of variable '" + item.name + "'");
        } else if (item.is_static) {
            sym->is_global = true;
            std::string base =
                "__static_" + std::to_string(static_local_counter_++) + "_" + item.name;
            item.static_mangled_name = base;
            item.static_guard_name = base + "_guard";
            sym->mangled_name = base;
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
    if (auto* th = dynamic_cast<ThisExpr*>(&expr)) {
        if (!current_struct_) {
            diags_.error(th->span, "invalid use of 'this' outside of a non-static member function");
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        const Type* pt =
            current_method_const_ ? types_.get_const_type(current_struct_) : current_struct_;
        expr.resolved_type = types_.get_pointer_type(pt);
        return expr.resolved_type;
    }
    if (auto* lam = dynamic_cast<LambdaExpr*>(&expr)) {
        return analyze_lambda(*lam);
    }
    if (auto* id = dynamic_cast<IdentifierExpr*>(&expr)) {
        if (!id->ns_parts.empty()) {
            std::vector<std::string> outer_ns(id->ns_parts.begin(), id->ns_parts.end() - 1);
            if (const EnumType* et =
                    lookup_enum(outer_ns, id->is_global_qualified, id->ns_parts.back())) {
                if (auto val = et->find_enumerator(id->name)) {
                    id->resolved_enum_value = *val;
                    expr.resolved_type = et;
                    return expr.resolved_type;
                }
                diags_.error(id->span, "no enumerator named '" + id->name + "' in '" +
                                           et->to_string() + "'");
                expr.resolved_type = types_.error_type();
                return expr.resolved_type;
            }
        }
        Symbol* sym = lookup_symbol(id->ns_parts, id->is_global_qualified, id->name);
        if (sym) {
            id->resolved_symbol = sym;
            if (sym->kind == SymbolKind::EnumConstant) {
                id->resolved_enum_value = sym->enum_value;
            }
            expr.resolved_type = sym->type->strip_ref();
            return expr.resolved_type;
        }
        if (current_struct_ && !id->is_global_qualified && id->ns_parts.empty()) {
            auto [fi, owner] = current_struct_->find_field_with_owner(id->name);
            if (fi) {
                check_access(fi->access, owner, id->span, id->name);
                id->resolved_member_field = fi;
                if (fi->type->is_reference()) {
                    expr.resolved_type = fi->type->strip_ref();
                } else {
                    expr.resolved_type =
                        current_method_const_ ? types_.get_const_type(fi->type) : fi->type;
                }
                return expr.resolved_type;
            }
        }
        if (local_min_depth_ > 0 && !id->is_global_qualified && id->ns_parts.empty() &&
            symbols_.lookup(id->name) != nullptr) {
            diags_.error(id->span, "variable '" + id->name +
                                       "' cannot be implicitly captured in a lambda");
        } else {
            diags_.error(id->span, "use of undeclared identifier '" + id->name + "'");
        }
        expr.resolved_type = types_.error_type();
        return expr.resolved_type;
    }
    if (auto* ma = dynamic_cast<MemberAccessExpr*>(&expr)) {
        const Type* ot = analyze_expr(*ma->object);
        if (ot->is_error()) {
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        const StructType* st = nullptr;
        bool obj_const = false;
        if (ma->is_arrow) {
            const Type* ptr_t = ot->base_type();
            if (ot->strip_ref()->is_struct()) {
                const Type* stripped = ot->strip_ref();
                const auto* owner_st = static_cast<const StructType*>(stripped->unqualified());
                std::vector<FunctionDecl*> arrow_cands =
                    collect_struct_methods(owner_st, "operator->");
                if (!arrow_cands.empty()) {
                    std::vector<const Expr*> no_args;
                    std::vector<const Type*> no_types;
                    FunctionDecl* chosen =
                        resolve_overload_exprs(arrow_cands, no_args, no_types, ma->span,
                                               "operator->", true, stripped->is_const());
                    if (!chosen) {
                        expr.resolved_type = types_.error_type();
                        return expr.resolved_type;
                    }
                    check_access(to_sema_access(chosen->access),
                                 chosen->owner_struct ? chosen->owner_struct : owner_st, ma->span,
                                 "operator->");
                    ma->resolved_arrow_op = chosen;
                    auto* ft = static_cast<const FunctionType*>(chosen->resolved_type);
                    ptr_t = ft->return_type()->base_type();
                }
            }
            const auto* pt = dynamic_cast<const PointerType*>(ptr_t);
            if (!pt || !pt->pointee()->is_struct()) {
                diags_.error(ma->span, "member reference base type '" + ot->to_string() +
                                           "' is not a pointer to struct/class");
                expr.resolved_type = types_.error_type();
                return expr.resolved_type;
            }
            obj_const = pt->pointee()->is_const();
            st = static_cast<const StructType*>(pt->pointee()->unqualified());
        } else {
            const Type* stripped = ot->strip_ref();
            if (!stripped->is_struct()) {
                diags_.error(ma->span, "member reference base type '" + ot->to_string() +
                                           "' is not a struct/class");
                expr.resolved_type = types_.error_type();
                return expr.resolved_type;
            }
            obj_const = stripped->is_const();
            st = static_cast<const StructType*>(stripped->unqualified());
        }

        auto [fi, owner] = st->find_field_with_owner(ma->member_name);
        if (!fi) {
            diags_.error(ma->span, "no member named '" + ma->member_name + "' in '" +
                                       st->to_string() + "'");
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        check_access(fi->access, owner, ma->span, ma->member_name);
        ma->resolved_field = fi;
        expr.resolved_type = obj_const ? types_.get_const_type(fi->type) : fi->type;
        return expr.resolved_type;
    }
    if (auto* mc = dynamic_cast<MethodCallExpr*>(&expr)) {
        const Type* ot = analyze_expr(*mc->object);
        std::vector<const Type*> arg_ts;
        bool arg_err = false;
        for (auto& a : mc->args) {
            const Type* at = analyze_expr(*a);
            if (at->is_error()) arg_err = true;
            arg_ts.push_back(at);
        }
        if (ot->is_error() || arg_err) {
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        const StructType* st = nullptr;
        bool obj_const = false;
        if (mc->is_arrow) {
            const Type* ptr_t = ot->base_type();
            if (ot->strip_ref()->is_struct()) {
                const Type* stripped = ot->strip_ref();
                const auto* owner_st = static_cast<const StructType*>(stripped->unqualified());
                std::vector<FunctionDecl*> arrow_cands =
                    collect_struct_methods(owner_st, "operator->");
                if (!arrow_cands.empty()) {
                    std::vector<const Expr*> no_args;
                    std::vector<const Type*> no_types;
                    FunctionDecl* chosen =
                        resolve_overload_exprs(arrow_cands, no_args, no_types, mc->span,
                                               "operator->", true, stripped->is_const());
                    if (!chosen) {
                        expr.resolved_type = types_.error_type();
                        return expr.resolved_type;
                    }
                    check_access(to_sema_access(chosen->access),
                                 chosen->owner_struct ? chosen->owner_struct : owner_st, mc->span,
                                 "operator->");
                    mc->resolved_arrow_op = chosen;
                    auto* ft = static_cast<const FunctionType*>(chosen->resolved_type);
                    ptr_t = ft->return_type()->base_type();
                }
            }
            const auto* pt = dynamic_cast<const PointerType*>(ptr_t);
            if (!pt || !pt->pointee()->is_struct()) {
                diags_.error(mc->span, "member reference base type '" + ot->to_string() +
                                           "' is not a pointer to struct/class");
                expr.resolved_type = types_.error_type();
                return expr.resolved_type;
            }
            obj_const = pt->pointee()->is_const();
            st = static_cast<const StructType*>(pt->pointee()->unqualified());
        } else {
            const Type* stripped = ot->strip_ref();
            if (!stripped->is_struct()) {
                diags_.error(mc->span, "member reference base type '" + ot->to_string() +
                                           "' is not a struct/class");
                expr.resolved_type = types_.error_type();
                return expr.resolved_type;
            }
            obj_const = stripped->is_const();
            st = static_cast<const StructType*>(stripped->unqualified());
        }

        std::vector<FunctionDecl*> cands = collect_struct_methods(st, mc->method_name);
        if (cands.empty()) {
            diags_.error(mc->span, "no member named '" + mc->method_name + "' in '" +
                                       st->to_string() + "'");
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        FunctionDecl* chosen =
            resolve_overload(cands, mc->args, arg_ts, mc->span, mc->method_name, true, obj_const);
        if (!chosen) {
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        check_access(to_sema_access(chosen->access),
                     chosen->owner_struct ? chosen->owner_struct : st, mc->span,
                     mc->method_name);
        if (obj_const && !chosen->is_const_method && !chosen->is_static) {
            diags_.error(mc->span, "cannot call non-const method '" + mc->method_name +
                                       "' on const object");
        }
        if (chosen->has_auto_return && chosen->body && !analyzing_functions_.count(chosen) &&
            !analyzed_functions_.count(chosen)) {
            analyze_function(*chosen);
        }
        mc->resolved_method = chosen;
        const auto* ft = dynamic_cast<const FunctionType*>(chosen->resolved_type);
        expr.resolved_type = ft ? ft->return_type() : types_.error_type();
        return expr.resolved_type;
    }
    if (auto* ce = dynamic_cast<ConstructExpr*>(&expr)) {
        const Type* t = resolve_type_expr(ce->type.get());
        std::vector<const Type*> arg_ts;
        bool arg_err = false;
        for (auto& a : ce->args) {
            const Type* at = analyze_expr(*a);
            if (at->is_error()) arg_err = true;
            arg_ts.push_back(at);
        }
        if (t->is_error() || arg_err) {
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        const auto* st = dynamic_cast<const StructType*>(t->unqualified());
        if (!st) {
            const Type* scalar_t = t->unqualified();
            if (scalar_t->is_scalar() && !scalar_t->is_void()) {
                if (ce->args.size() > 1) {
                    diags_.error(ce->span, "too many initializers for scalar type '" +
                                               t->to_string() + "'");
                    expr.resolved_type = types_.error_type();
                    return expr.resolved_type;
                }
                if (ce->args.size() == 1 && !is_assignable(scalar_t, arg_ts[0])) {
                    diags_.error(ce->span, "cannot convert '" + arg_ts[0]->to_string() + "' to '" +
                                               t->to_string() + "'");
                    expr.resolved_type = types_.error_type();
                    return expr.resolved_type;
                }
                expr.resolved_type = scalar_t;
                return expr.resolved_type;
            }
            diags_.error(ce->span, "'" + t->to_string() + "' is not a struct/class type");
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        if (st->is_abstract()) {
            diags_.error(ce->span, "cannot instantiate abstract class '" + st->to_string() + "'");
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        if (!st->ctors().empty()) {
            FunctionDecl* chosen =
                resolve_overload(st->ctors(), ce->args, arg_ts, ce->span, st->name());
            if (!chosen) {
                expr.resolved_type = types_.error_type();
                return expr.resolved_type;
            }
            check_access(to_sema_access(chosen->access), st, ce->span, st->name());
            ce->resolved_ctor = chosen;
        } else if (!ce->args.empty()) {
            diags_.error(ce->span, "no matching constructor for '" + st->to_string() + "'");
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        expr.resolved_type = st;
        return expr.resolved_type;
    }
    if (auto* ne = dynamic_cast<NewExpr*>(&expr)) {
        const Type* et = resolve_type_expr(ne->alloc_type.get());
        ne->elem_type = et;
        if (et->is_error()) {
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        if (et->is_void()) {
            diags_.error(ne->span, "cannot allocate object of type 'void' with 'new'");
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        if (et->is_reference()) {
            diags_.error(ne->span, "cannot allocate reference type with 'new'");
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        if (ne->array_size) {
            const Type* st = analyze_expr(*ne->array_size);
            if (!st->is_error() && !decay_type(st)->is_integer()) {
                diags_.error(ne->array_size->span, "array size in 'new' must have integer type");
                expr.resolved_type = types_.error_type();
                return expr.resolved_type;
            }
            if (const auto* struct_t = dynamic_cast<const StructType*>(et->unqualified())) {
                if (struct_t->is_abstract()) {
                    diags_.error(ne->span, "cannot allocate object of abstract class '" +
                                               struct_t->to_string() + "'");
                    expr.resolved_type = types_.error_type();
                    return expr.resolved_type;
                }
                if (!struct_t->ctors().empty()) {
                    std::vector<const Expr*> empty_args;
                    std::vector<const Type*> empty_ts;
                    FunctionDecl* chosen = resolve_overload_exprs(
                        struct_t->ctors(), empty_args, empty_ts, ne->span, struct_t->name());
                    if (!chosen) {
                        expr.resolved_type = types_.error_type();
                        return expr.resolved_type;
                    }
                    check_access(to_sema_access(chosen->access), struct_t, ne->span,
                                 struct_t->name());
                    ne->resolved_ctor = chosen;
                }
            }
        } else {
            std::vector<const Type*> arg_ts;
            bool arg_err = false;
            for (auto& a : ne->args) {
                const Type* at = analyze_expr(*a);
                if (at->is_error()) arg_err = true;
                arg_ts.push_back(at);
            }
            if (arg_err) {
                expr.resolved_type = types_.error_type();
                return expr.resolved_type;
            }
            if (const auto* struct_t = dynamic_cast<const StructType*>(et->unqualified())) {
                if (struct_t->is_abstract()) {
                    diags_.error(ne->span, "cannot allocate object of abstract class '" +
                                               struct_t->to_string() + "'");
                    expr.resolved_type = types_.error_type();
                    return expr.resolved_type;
                }
                if (!struct_t->ctors().empty()) {
                    FunctionDecl* chosen = resolve_overload(struct_t->ctors(), ne->args, arg_ts,
                                                            ne->span, struct_t->name());
                    if (!chosen) {
                        expr.resolved_type = types_.error_type();
                        return expr.resolved_type;
                    }
                    check_access(to_sema_access(chosen->access), struct_t, ne->span,
                                 struct_t->name());
                    ne->resolved_ctor = chosen;
                } else if (!ne->args.empty()) {
                    diags_.error(ne->span,
                                 "no matching constructor for '" + struct_t->to_string() + "'");
                    expr.resolved_type = types_.error_type();
                    return expr.resolved_type;
                }
            } else {
                if (ne->args.size() > 1) {
                    diags_.error(ne->span, "too many initializers in 'new' expression");
                    expr.resolved_type = types_.error_type();
                    return expr.resolved_type;
                }
                if (ne->args.size() == 1 && !is_assignable(et->unqualified(), arg_ts[0])) {
                    diags_.error(ne->span, "cannot initialize '" + et->to_string() +
                                               "' with value of type '" + arg_ts[0]->to_string() +
                                               "'");
                    expr.resolved_type = types_.error_type();
                    return expr.resolved_type;
                }
            }
        }
        expr.resolved_type = types_.get_pointer_type(et);
        return expr.resolved_type;
    }
    if (auto* de = dynamic_cast<DeleteExpr*>(&expr)) {
        const Type* et = analyze_expr(*de->expr);
        if (et->is_error()) {
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        const Type* dt = decay_type(et);
        const auto* pt = dynamic_cast<const PointerType*>(dt);
        if (!pt) {
            diags_.error(de->span, "cannot delete expression of type '" + et->to_string() + "'");
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        if (pt->pointee()->is_void()) {
            diags_.error(de->span, "cannot delete pointer to 'void'");
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        de->elem_type = pt->pointee();
        if (const auto* st = dynamic_cast<const StructType*>(pt->pointee()->unqualified())) {
            if (FunctionDecl* dtor = st->effective_destructor()) {
                check_access(to_sema_access(dtor->access),
                             dtor->owner_struct ? dtor->owner_struct : st, de->span, dtor->name);
                de->resolved_dtor = dtor;
            }
        }
        expr.resolved_type = types_.void_type();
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
        } else if ((dst_base->is_arithmetic() || dst_base->is_enum()) &&
                   (src_decayed->is_arithmetic() || src_decayed->is_enum())) {
            ok = true;
        } else if (dst_base->is_pointer() &&
                   (src_decayed->is_pointer() || src_decayed->is_nullptr())) {
            ok = true;
        } else if (cs->kind == CastExpr::Kind::CStyle &&
                   ((dst_base->is_pointer() && src_decayed->is_integer()) ||
                    (dst_base->is_integer() && src_decayed->is_pointer()))) {
            ok = true;
        } else if (target->is_reference()) {
            const Type* target_unq = target->strip_ref()->unqualified();
            const Type* src_unq = src->strip_ref()->unqualified();
            bool drops_const = !target->strip_ref()->is_const() && src->strip_ref()->is_const();
            const auto* dst_st = dynamic_cast<const StructType*>(target_unq);
            const auto* src_st = dynamic_cast<const StructType*>(src_unq);
            bool related = (target_unq == src_unq) ||
                           (dst_st && src_st &&
                            (dst_st->is_derived_from(src_st) || src_st->is_derived_from(dst_st)));
            if (related && !drops_const) {
                if (target->is_rvalue_reference()) {
                    ok = true;
                } else if (is_lvalue(cs->operand.get()) || target->strip_ref()->is_const()) {
                    ok = true;
                }
            }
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
        const Type* bt_raw = analyze_expr(*sub->base);
        const Type* it_raw = analyze_expr(*sub->index);
        if (bt_raw->is_error() || it_raw->is_error()) {
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        if (bt_raw->strip_ref()->is_struct()) {
            const Type* stripped = bt_raw->strip_ref();
            const auto* st = static_cast<const StructType*>(stripped->unqualified());
            std::vector<FunctionDecl*> cands = collect_struct_methods(st, "operator[]");
            if (cands.empty()) {
                diags_.error(sub->span, "type '" + stripped->to_string() +
                                            "' does not provide a subscript operator");
                expr.resolved_type = types_.error_type();
                return expr.resolved_type;
            }
            std::vector<const Expr*> idx_exprs{sub->index.get()};
            std::vector<const Type*> idx_types{it_raw};
            FunctionDecl* chosen = resolve_overload_exprs(
                cands, idx_exprs, idx_types, sub->span, "operator[]", true, stripped->is_const());
            if (!chosen) {
                expr.resolved_type = types_.error_type();
                return expr.resolved_type;
            }
            check_access(to_sema_access(chosen->access),
                         chosen->owner_struct ? chosen->owner_struct : st, sub->span,
                         "operator[]");
            if (stripped->is_const() && !chosen->is_const_method) {
                diags_.error(sub->span, "cannot call non-const 'operator[]' on const object");
            }
            sub->resolved_operator = chosen;
            sub->is_member_operator = true;
            const auto* ft = dynamic_cast<const FunctionType*>(chosen->resolved_type);
            expr.resolved_type = ft ? ft->return_type() : types_.error_type();
            return expr.resolved_type;
        }
        const Type* bt = decay_type(bt_raw);
        const Type* it = decay_type(it_raw);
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
                if (ot->strip_ref()->is_struct()) {
                    const Type* stripped = ot->strip_ref();
                    const auto* st = static_cast<const StructType*>(stripped->unqualified());
                    std::vector<FunctionDecl*> cands = collect_struct_methods(st, "operator*");
                    if (!cands.empty()) {
                        std::vector<const Expr*> no_args;
                        std::vector<const Type*> no_types;
                        FunctionDecl* chosen =
                            resolve_overload_exprs(cands, no_args, no_types, u->span, "operator*",
                                                   true, stripped->is_const());
                        if (!chosen) {
                            expr.resolved_type = types_.error_type();
                            return expr.resolved_type;
                        }
                        check_access(to_sema_access(chosen->access),
                                     chosen->owner_struct ? chosen->owner_struct : st, u->span,
                                     "operator*");
                        u->resolved_operator = chosen;
                        auto* ft = static_cast<const FunctionType*>(chosen->resolved_type);
                        expr.resolved_type = ft->return_type();
                        return expr.resolved_type;
                    }
                }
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
                if (ot->strip_ref()->is_struct()) {
                    const Type* stripped = ot->strip_ref();
                    const auto* st = static_cast<const StructType*>(stripped->unqualified());
                    std::vector<FunctionDecl*> cands = collect_struct_methods(st, "operator!");
                    if (!cands.empty()) {
                        std::vector<const Expr*> no_args;
                        std::vector<const Type*> no_types;
                        FunctionDecl* chosen =
                            resolve_overload_exprs(cands, no_args, no_types, u->span, "operator!",
                                                   true, stripped->is_const());
                        if (!chosen) {
                            expr.resolved_type = types_.error_type();
                            return expr.resolved_type;
                        }
                        check_access(to_sema_access(chosen->access),
                                     chosen->owner_struct ? chosen->owner_struct : st, u->span,
                                     "operator!");
                        u->resolved_operator = chosen;
                        auto* ft = static_cast<const FunctionType*>(chosen->resolved_type);
                        expr.resolved_type = ft->return_type();
                        return expr.resolved_type;
                    }
                }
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

        std::string op_name = binary_op_operator_name(b->op);
        if (!op_name.empty() &&
            (lt_raw->strip_ref()->is_struct() || rt_raw->strip_ref()->is_struct())) {
            std::vector<FunctionDecl*> member_cands;
            const StructType* lst = nullptr;
            bool lhs_const = false;
            if (lt_raw->strip_ref()->is_struct()) {
                const Type* stripped = lt_raw->strip_ref();
                lhs_const = stripped->is_const();
                lst = static_cast<const StructType*>(stripped->unqualified());
                member_cands = collect_struct_methods(lst, op_name);
            }
            if (!member_cands.empty()) {
                std::vector<const Expr*> rhs_exprs{b->rhs.get()};
                std::vector<const Type*> rhs_types{rt_raw};
                FunctionDecl* chosen =
                    resolve_overload_exprs(member_cands, rhs_exprs, rhs_types, b->span, op_name,
                                           false, lhs_const);
                if (chosen) {
                    check_access(to_sema_access(chosen->access),
                                 chosen->owner_struct ? chosen->owner_struct : lst, b->span,
                                 op_name);
                    if (lhs_const && !chosen->is_const_method) {
                        diags_.error(b->span, "cannot call non-const '" + op_name +
                                                  "' on const object");
                    }
                    b->resolved_operator = chosen;
                    b->is_member_operator = true;
                    const auto* ft = dynamic_cast<const FunctionType*>(chosen->resolved_type);
                    expr.resolved_type = ft ? ft->return_type() : types_.error_type();
                    return expr.resolved_type;
                }
            }

            if (b->op != BinaryOp::Assign) {
                std::vector<FunctionDecl*> free_cands =
                    collect_overload_candidates({}, false, op_name);
                std::unordered_set<FunctionDecl*> seen(free_cands.begin(), free_cands.end());
                auto add_adl = [&](const Type* t) {
                    const Type* s = t->strip_ref()->unqualified();
                    const auto* st = dynamic_cast<const StructType*>(s);
                    if (!st || st->ns_path().empty()) return;
                    NamespaceScope* ns = find_qualified_namespace(st->ns_path(), true);
                    if (!ns) return;
                    auto it = ns->overloads.find(op_name);
                    if (it != ns->overloads.end()) {
                        for (FunctionDecl* fn : it->second) {
                            if (seen.insert(fn).second) free_cands.push_back(fn);
                        }
                    }
                };
                add_adl(lt_raw);
                add_adl(rt_raw);

                if (!free_cands.empty()) {
                    std::vector<const Expr*> both_exprs{b->lhs.get(), b->rhs.get()};
                    std::vector<const Type*> both_types{lt_raw, rt_raw};
                    FunctionDecl* chosen = resolve_overload_exprs(
                        free_cands, both_exprs, both_types, b->span, op_name, true);
                    if (!chosen) {
                        expr.resolved_type = types_.error_type();
                        return expr.resolved_type;
                    }
                    b->resolved_operator = chosen;
                    b->is_member_operator = false;
                    const auto* ft = dynamic_cast<const FunctionType*>(chosen->resolved_type);
                    expr.resolved_type = ft ? ft->return_type() : types_.error_type();
                    return expr.resolved_type;
                }
                if (!member_cands.empty()) {
                    std::vector<const Expr*> rhs_exprs{b->rhs.get()};
                    std::vector<const Type*> rhs_types{rt_raw};
                    resolve_overload_exprs(member_cands, rhs_exprs, rhs_types, b->span, op_name,
                                           true, lhs_const);
                    expr.resolved_type = types_.error_type();
                    return expr.resolved_type;
                }
            }
        }

        const Type* lt = decay_type(lt_raw);
        const Type* rt = decay_type(rt_raw);
        auto promote_enum = [](const Type* t) -> const Type* {
            if (const auto* et = dynamic_cast<const EnumType*>(t->unqualified())) {
                if (!et->is_scoped() && et->underlying()) return et->underlying();
            }
            return t;
        };
        const Type* plt = promote_enum(lt);
        const Type* prt = promote_enum(rt);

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
                if (lt->is_enum() && rt->is_enum() && lt->unqualified() == rt->unqualified()) {
                    ok = true;
                } else if (plt->is_arithmetic() && prt->is_arithmetic()) {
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
                if (lt->is_pointer() && prt->is_integer()) {
                    auto* pt = dynamic_cast<const PointerType*>(lt);
                    if (pt->pointee()->is_void()) {
                        diags_.error(b->span, "pointer arithmetic on 'void*' is not allowed");
                        expr.resolved_type = types_.error_type();
                    } else {
                        expr.resolved_type = lt;
                    }
                    return expr.resolved_type;
                }
                if (plt->is_integer() && rt->is_pointer()) {
                    auto* pt = dynamic_cast<const PointerType*>(rt);
                    if (pt->pointee()->is_void()) {
                        diags_.error(b->span, "pointer arithmetic on 'void*' is not allowed");
                        expr.resolved_type = types_.error_type();
                    } else {
                        expr.resolved_type = rt;
                    }
                    return expr.resolved_type;
                }
                if (plt->is_arithmetic() && prt->is_arithmetic()) {
                    expr.resolved_type = usual_arithmetic_conversion(plt, prt);
                } else {
                    diags_.error(b->span, "invalid operands to '+'");
                    expr.resolved_type = types_.error_type();
                }
                return expr.resolved_type;
            case BinaryOp::Sub:
                if (lt->is_pointer() && prt->is_integer()) {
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
                if (plt->is_arithmetic() && prt->is_arithmetic()) {
                    expr.resolved_type = usual_arithmetic_conversion(plt, prt);
                } else {
                    diags_.error(b->span, "invalid operands to '-'");
                    expr.resolved_type = types_.error_type();
                }
                return expr.resolved_type;
            case BinaryOp::Mul:
            case BinaryOp::Div:
                if (!plt->is_arithmetic() || !prt->is_arithmetic()) {
                    diags_.error(b->span, "arithmetic operator requires numeric operands");
                    expr.resolved_type = types_.error_type();
                } else {
                    expr.resolved_type = usual_arithmetic_conversion(plt, prt);
                }
                return expr.resolved_type;
            case BinaryOp::Mod:
            case BinaryOp::BitAnd:
            case BinaryOp::BitOr:
            case BinaryOp::BitXor:
            case BinaryOp::Shl:
            case BinaryOp::Shr:
                if (!plt->is_integer() || !prt->is_integer()) {
                    diags_.error(b->span, "operator requires integer operands");
                    expr.resolved_type = types_.error_type();
                } else {
                    expr.resolved_type = usual_arithmetic_conversion(plt, prt);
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

        auto invoke_functor = [&](const Type* obj_type) -> const Type* {
            const Type* stripped = obj_type->strip_ref();
            const auto* st = dynamic_cast<const StructType*>(stripped->unqualified());
            if (!st) {
                diags_.error(c->span, "called object is not a function");
                expr.resolved_type = types_.error_type();
                return expr.resolved_type;
            }
            if (arg_error) {
                expr.resolved_type = types_.error_type();
                return expr.resolved_type;
            }
            std::vector<FunctionDecl*> op_cands = collect_struct_methods(st, "operator()");
            if (op_cands.empty()) {
                diags_.error(c->span,
                             "type '" + stripped->to_string() + "' does not define 'operator()'");
                expr.resolved_type = types_.error_type();
                return expr.resolved_type;
            }
            FunctionDecl* chosen = resolve_overload(
                op_cands, c->args, arg_types, c->span, "operator()", true, stripped->is_const());
            if (!chosen) {
                expr.resolved_type = types_.error_type();
                return expr.resolved_type;
            }
            check_access(to_sema_access(chosen->access),
                         chosen->owner_struct ? chosen->owner_struct : st, c->span,
                         "operator()");
            if (stripped->is_const() && !chosen->is_const_method) {
                diags_.error(c->span, "cannot call non-const 'operator()' on const object");
            }
            c->resolved_callee = chosen;
            c->is_functor_call = true;
            const auto* fn_type = dynamic_cast<const FunctionType*>(chosen->resolved_type);
            expr.resolved_type = fn_type ? fn_type->return_type() : types_.error_type();
            return expr.resolved_type;
        };

        const auto* id_callee = dynamic_cast<const IdentifierExpr*>(c->callee.get());
        if (!id_callee || id_callee->name.empty()) {
            const Type* ct = analyze_expr(*c->callee);
            if (ct->is_error()) {
                expr.resolved_type = types_.error_type();
                return expr.resolved_type;
            }
            return invoke_functor(ct);
        }

        // Check qualified struct/class method call: ClassName::foo(...) or Base::foo(...)
        if (!id_callee->ns_parts.empty()) {
            std::vector<std::string> ns_prefix(id_callee->ns_parts.begin(),
                                               id_callee->ns_parts.end() - 1);
            const std::string& type_name = id_callee->ns_parts.back();
            const StructType* qual_st = nullptr;
            if (current_struct_ && !id_callee->is_global_qualified &&
                id_callee->ns_parts.size() == 1) {
                for (const StructType* cur = current_struct_; cur != nullptr; cur = cur->base()) {
                    if (cur->name() == type_name) {
                        qual_st = cur;
                        break;
                    }
                }
            }
            if (!qual_st) {
                Symbol* tsym =
                    lookup_symbol(ns_prefix, id_callee->is_global_qualified, type_name);
                if (tsym && tsym->kind == SymbolKind::TypeAlias && tsym->type &&
                    tsym->type->is_struct()) {
                    qual_st = static_cast<const StructType*>(tsym->type->unqualified());
                }
            }
            if (qual_st) {
                std::vector<FunctionDecl*> qual_cands =
                    collect_struct_methods(qual_st, id_callee->name);
                if (!qual_cands.empty()) {
                    if (arg_error) {
                        expr.resolved_type = types_.error_type();
                        return expr.resolved_type;
                    }
                    bool has_this_obj =
                        current_struct_ && (current_struct_ == qual_st ||
                                            current_struct_->is_derived_from(qual_st));
                    FunctionDecl* chosen =
                        resolve_overload(qual_cands, c->args, arg_types, c->span, id_callee->name,
                                         true, has_this_obj ? std::optional<bool>(current_method_const_)
                                                            : std::nullopt);
                    if (!chosen) {
                        expr.resolved_type = types_.error_type();
                        return expr.resolved_type;
                    }
                    check_access(to_sema_access(chosen->access),
                                 chosen->owner_struct ? chosen->owner_struct : qual_st, c->span,
                                 id_callee->name);
                    if (!chosen->is_static) {
                        if (!has_this_obj) {
                            diags_.error(c->span, "cannot call non-static member function '" +
                                                      id_callee->name + "' without an object");
                        } else if (current_method_const_ && !chosen->is_const_method) {
                            diags_.error(c->span, "cannot call non-const method '" +
                                                      id_callee->name + "' from const method");
                        }
                    }
                    c->resolved_callee = chosen;
                    c->is_implicit_this_call = !chosen->is_static;
                    c->is_nonvirtual_call = true;
                    const auto* fn_type =
                        dynamic_cast<const FunctionType*>(chosen->resolved_type);
                    expr.resolved_type = fn_type ? fn_type->return_type() : types_.error_type();
                    return expr.resolved_type;
                }
            }
        }

        // Check implicit `this` method call inside a class/struct method
        if (current_struct_ && !id_callee->is_global_qualified && id_callee->ns_parts.empty()) {
            std::vector<FunctionDecl*> method_cands =
                collect_struct_methods(current_struct_, id_callee->name);
            if (!method_cands.empty()) {
                if (arg_error) {
                    expr.resolved_type = types_.error_type();
                    return expr.resolved_type;
                }
                FunctionDecl* chosen = resolve_overload(
                    method_cands, c->args, arg_types, c->span, id_callee->name, true,
                    current_method_const_);
                if (!chosen) {
                    expr.resolved_type = types_.error_type();
                    return expr.resolved_type;
                }
                check_access(to_sema_access(chosen->access),
                             chosen->owner_struct ? chosen->owner_struct : current_struct_,
                             c->span, id_callee->name);
                if (current_method_const_ && !chosen->is_const_method && !chosen->is_static) {
                    diags_.error(c->span, "cannot call non-const method '" + id_callee->name +
                                              "' from const method");
                }
                c->resolved_callee = chosen;
                c->is_implicit_this_call = !chosen->is_static;
                if (chosen->is_static) {
                    c->is_nonvirtual_call = true;
                }
                const auto* fn_type = dynamic_cast<const FunctionType*>(chosen->resolved_type);
                expr.resolved_type = fn_type->return_type();
                return expr.resolved_type;
            }
            if (const FieldInfo* fi = current_struct_->find_field(id_callee->name)) {
                if (fi->type && fi->type->strip_ref()->is_struct()) {
                    const Type* ct = analyze_expr(*c->callee);
                    return ct->is_error() ? ct : invoke_functor(ct);
                }
            }
        }

        if (Symbol* var_sym =
                lookup_symbol(id_callee->ns_parts, id_callee->is_global_qualified, id_callee->name)) {
            if (var_sym->kind != SymbolKind::Function && var_sym->type &&
                var_sym->type->strip_ref()->is_struct()) {
                const Type* ct = analyze_expr(*c->callee);
                return ct->is_error() ? ct : invoke_functor(ct);
            }
        }

        if (!c->template_args.empty()) {
            auto tmpl_cands = collect_func_template_candidates(
                id_callee->ns_parts, id_callee->is_global_qualified, id_callee->name);
            if (tmpl_cands.empty()) {
                diags_.error(c->span, "no template named '" + id_callee->name + "'");
                expr.resolved_type = types_.error_type();
                return expr.resolved_type;
            }
            if (arg_error) {
                expr.resolved_type = types_.error_type();
                return expr.resolved_type;
            }
            std::vector<FunctionDecl*> inst_cands;
            for (auto& [tmpl, owner_ns] : tmpl_cands) {
                TemplateSubst subst;
                std::string m_targs;
                if (deduce_template_args(tmpl, c->template_args, arg_types, subst, m_targs,
                                         c->span)) {
                    if (FunctionDecl* inst = instantiate_func_template(tmpl, owner_ns, subst,
                                                                       m_targs, c->span)) {
                        inst_cands.push_back(inst);
                    }
                }
            }
            if (inst_cands.empty()) {
                diags_.error(c->span,
                             "no matching function template for call to '" + id_callee->name + "'");
                expr.resolved_type = types_.error_type();
                return expr.resolved_type;
            }
            FunctionDecl* chosen =
                resolve_overload(inst_cands, c->args, arg_types, c->span, id_callee->name);
            if (!chosen) {
                expr.resolved_type = types_.error_type();
                return expr.resolved_type;
            }
            if (chosen->has_auto_return && chosen->body && !analyzing_functions_.count(chosen) &&
                !analyzed_functions_.count(chosen)) {
                analyze_function(*chosen);
            }
            const auto* fn_type = dynamic_cast<const FunctionType*>(chosen->resolved_type);
            c->resolved_callee = chosen;
            expr.resolved_type = fn_type->return_type();
            return expr.resolved_type;
        }

        auto candidates = collect_overload_candidates(
            id_callee->ns_parts, id_callee->is_global_qualified, id_callee->name);
        auto tmpl_cands = collect_func_template_candidates(
            id_callee->ns_parts, id_callee->is_global_qualified, id_callee->name);
        if (candidates.empty() && tmpl_cands.empty()) {
            diags_.error(c->span, "call to undeclared function '" + id_callee->name + "'");
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        if (arg_error) {
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }

        FunctionDecl* chosen = nullptr;
        if (tmpl_cands.empty()) {
            chosen = resolve_overload(candidates, c->args, arg_types, c->span, id_callee->name);
        } else {
            std::vector<FunctionDecl*> inst_cands;
            std::vector<TemplateArg> no_explicit;
            for (auto& [tmpl, owner_ns] : tmpl_cands) {
                TemplateSubst subst;
                std::string m_targs;
                if (deduce_template_args(tmpl, no_explicit, arg_types, subst, m_targs, c->span)) {
                    if (FunctionDecl* inst = instantiate_func_template(tmpl, owner_ns, subst,
                                                                       m_targs, c->span)) {
                        inst_cands.push_back(inst);
                    }
                }
            }
            if (candidates.empty()) {
                if (inst_cands.empty()) {
                    diags_.error(c->span, "no matching function for call to '" + id_callee->name +
                                              "'");
                    expr.resolved_type = types_.error_type();
                    return expr.resolved_type;
                }
                chosen = resolve_overload(inst_cands, c->args, arg_types, c->span, id_callee->name);
            } else if (inst_cands.empty()) {
                chosen = resolve_overload(candidates, c->args, arg_types, c->span, id_callee->name);
            } else {
                std::vector<FunctionDecl*> combined = candidates;
                combined.insert(combined.end(), inst_cands.begin(), inst_cands.end());
                auto cp = diags_.checkpoint();
                chosen = resolve_overload(combined, c->args, arg_types, c->span, id_callee->name,
                                          false);
                if (!chosen) {
                    // Prefer non-template over template on exact tie; otherwise report combined error
                    diags_.restore(cp);
                    auto cp2 = diags_.checkpoint();
                    chosen = resolve_overload(candidates, c->args, arg_types, c->span,
                                              id_callee->name, false);
                    if (!chosen) {
                        diags_.restore(cp2);
                        chosen = resolve_overload(combined, c->args, arg_types, c->span,
                                                  id_callee->name, true);
                    }
                }
            }
        }
        if (!chosen) {
            expr.resolved_type = types_.error_type();
            return expr.resolved_type;
        }
        if (chosen->has_auto_return && chosen->body && !analyzing_functions_.count(chosen) &&
            !analyzed_functions_.count(chosen)) {
            analyze_function(*chosen);
        }
        const auto* fn_type = dynamic_cast<const FunctionType*>(chosen->resolved_type);
        c->resolved_callee = chosen;
        expr.resolved_type = fn_type->return_type();
        return expr.resolved_type;
    }

    expr.resolved_type = types_.error_type();
    return expr.resolved_type;
}

std::pair<StructDecl*, NamespaceScope*> Sema::lookup_struct_template(
    const std::vector<std::string>& ns_parts, bool is_global_qualified, const std::string& name) {
    auto find_in_ns = [&](auto& self, NamespaceScope* ns,
                          std::unordered_set<const NamespaceScope*>& vis)
        -> std::pair<StructDecl*, NamespaceScope*> {
        if (!ns || !vis.insert(ns).second) return {nullptr, nullptr};
        auto it = ns->struct_templates.find(name);
        if (it != ns->struct_templates.end()) return {it->second, ns};
        for (NamespaceScope* uns : ns->using_namespaces) {
            auto r = self(self, uns, vis);
            if (r.first) return r;
        }
        return {nullptr, nullptr};
    };

    if (is_global_qualified || !ns_parts.empty()) {
        NamespaceScope* cur = find_qualified_namespace(ns_parts, is_global_qualified);
        if (!cur) return {nullptr, nullptr};
        auto it = cur->struct_templates.find(name);
        if (it != cur->struct_templates.end()) return {it->second, cur};
        return {nullptr, nullptr};
    }

    for (auto bit = block_using_stack_.rbegin(); bit != block_using_stack_.rend(); ++bit) {
        for (NamespaceScope* uns : *bit) {
            std::unordered_set<const NamespaceScope*> vis;
            auto r = find_in_ns(find_in_ns, uns, vis);
            if (r.first) return r;
        }
    }
    for (NamespaceScope* sc = current_ns_; sc != nullptr; sc = sc->parent) {
        std::unordered_set<const NamespaceScope*> vis;
        auto r = find_in_ns(find_in_ns, sc, vis);
        if (r.first) return r;
    }
    return {nullptr, nullptr};
}

std::vector<std::pair<FunctionDecl*, NamespaceScope*>> Sema::collect_func_template_candidates(
    const std::vector<std::string>& ns_parts, bool is_global_qualified, const std::string& name) {
    std::vector<std::pair<FunctionDecl*, NamespaceScope*>> result;
    std::unordered_set<FunctionDecl*> seen;
    auto add_from_ns = [&](NamespaceScope* ns) {
        if (!ns) return;
        auto it = ns->func_templates.find(name);
        if (it != ns->func_templates.end()) {
            for (FunctionDecl* fn : it->second) {
                if (seen.insert(fn).second) result.emplace_back(fn, ns);
            }
        }
    };

    if (is_global_qualified || !ns_parts.empty()) {
        NamespaceScope* cur = find_qualified_namespace(ns_parts, is_global_qualified);
        add_from_ns(cur);
        return result;
    }

    std::unordered_set<const NamespaceScope*> vis;
    auto collect_rec = [&](auto& self, NamespaceScope* ns) -> void {
        if (!ns || !vis.insert(ns).second) return;
        add_from_ns(ns);
        for (NamespaceScope* uns : ns->using_namespaces) {
            self(self, uns);
        }
    };

    bool checked_blocks = false;
    for (NamespaceScope* sc = current_ns_; sc != nullptr; sc = sc->parent) {
        if (!checked_blocks) {
            checked_blocks = true;
            for (auto bit = block_using_stack_.rbegin(); bit != block_using_stack_.rend(); ++bit) {
                for (NamespaceScope* uns : *bit) {
                    collect_rec(collect_rec, uns);
                }
            }
        }
        collect_rec(collect_rec, sc);
        if (!result.empty()) break;
    }
    return result;
}

std::optional<int64_t> Sema::eval_const_int_expr(const Expr* e) {
    if (!e) return std::nullopt;
    if (auto* il = dynamic_cast<const IntLiteralExpr*>(e)) {
        return static_cast<int64_t>(il->value);
    }
    if (auto* cl = dynamic_cast<const CharLiteralExpr*>(e)) {
        return static_cast<int64_t>(cl->value);
    }
    if (auto* bl = dynamic_cast<const BoolLiteralExpr*>(e)) {
        return bl->value ? 1 : 0;
    }
    if (auto* id = dynamic_cast<const IdentifierExpr*>(e)) {
        if (id->resolved_enum_value.has_value()) {
            return *id->resolved_enum_value;
        }
        if (!id->ns_parts.empty()) {
            std::vector<std::string> outer_ns(id->ns_parts.begin(), id->ns_parts.end() - 1);
            if (const EnumType* et =
                    lookup_enum(outer_ns, id->is_global_qualified, id->ns_parts.back())) {
                if (auto val = et->find_enumerator(id->name)) {
                    return *val;
                }
            }
        }
        if (Symbol* sym =
                const_cast<Sema*>(this)->lookup_symbol(id->ns_parts, id->is_global_qualified,
                                                       id->name)) {
            if (sym->kind == SymbolKind::EnumConstant) {
                return sym->enum_value;
            }
        }
        return std::nullopt;
    }
    if (auto* u = dynamic_cast<const UnaryExpr*>(e)) {
        auto v = eval_const_int_expr(u->operand.get());
        if (!v) return std::nullopt;
        if (u->op == UnaryOp::Pos) return *v;
        if (u->op == UnaryOp::Neg) return -(*v);
        if (u->op == UnaryOp::BitNot) return ~(*v);
        if (u->op == UnaryOp::LogicalNot) return (*v == 0) ? 1 : 0;
        return std::nullopt;
    }
    if (auto* b = dynamic_cast<const BinaryExpr*>(e)) {
        auto lv = eval_const_int_expr(b->lhs.get());
        auto rv = eval_const_int_expr(b->rhs.get());
        if (!lv || !rv) return std::nullopt;
        switch (b->op) {
            case BinaryOp::Add: return *lv + *rv;
            case BinaryOp::Sub: return *lv - *rv;
            case BinaryOp::Mul: return *lv * *rv;
            case BinaryOp::Div: return (*rv != 0) ? std::optional<int64_t>(*lv / *rv) : std::nullopt;
            case BinaryOp::Mod: return (*rv != 0) ? std::optional<int64_t>(*lv % *rv) : std::nullopt;
            case BinaryOp::Shl: return *lv << *rv;
            case BinaryOp::Shr: return *lv >> *rv;
            default: return std::nullopt;
        }
    }
    return std::nullopt;
}

static std::string encode_nontype_mangle(int64_t v) {
    if (v < 0) return "Ln" + std::to_string(-v) + "E";
    return "L" + std::to_string(v) + "E";
}

const Type* Sema::instantiate_struct_template(StructDecl* tmpl, NamespaceScope* owner_ns,
                                              const std::vector<TemplateArg>& args,
                                              SourceSpan use_span) {
    if (!tmpl || !current_tu_) return types_.error_type();
    if (args.size() != tmpl->template_params.size()) {
        diags_.error(use_span, "wrong number of template arguments for '" + tmpl->name + "'");
        return types_.error_type();
    }

    TemplateSubst subst;
    std::string mangled_targs;
    std::vector<const Type*> targs_vec;
    std::vector<std::optional<int64_t>> ntargs_vec;

    for (size_t i = 0; i < tmpl->template_params.size(); ++i) {
        const auto& tp = tmpl->template_params[i];
        const auto& arg = args[i];
        if (tp.kind == TemplateParam::Kind::Type) {
            if (!arg.is_type) {
                diags_.error(use_span, "expected type for template parameter '" + tp.name + "'");
                return types_.error_type();
            }
            const Type* resolved_t = resolve_type_expr(arg.type_arg.get());
            if (resolved_t->is_error()) return types_.error_type();
            subst.type_map[tp.name] = resolved_t;
            mangled_targs += Mangler::mangle_type(resolved_t);
            targs_vec.push_back(resolved_t);
            ntargs_vec.push_back(std::nullopt);
        } else {
            if (arg.is_type) {
                diags_.error(use_span,
                             "expected constant integer for template parameter '" + tp.name + "'");
                return types_.error_type();
            }
            auto iv = eval_const_int_expr(arg.expr_arg.get());
            if (!iv) {
                diags_.error(use_span, "template non-type argument must be a constant integer");
                return types_.error_type();
            }
            subst.nontype_map[tp.name] = *iv;
            mangled_targs += encode_nontype_mangle(*iv);
            targs_vec.push_back(nullptr);
            ntargs_vec.push_back(*iv);
        }
    }

    std::string cache_key =
        std::to_string(reinterpret_cast<uintptr_t>(tmpl)) + "#" + mangled_targs;
    if (auto it = struct_inst_cache_.find(cache_key); it != struct_inst_cache_.end()) {
        return it->second;
    }

    if (total_instantiations_ >= 256) {
        diags_.error(use_span, "template instantiation depth/limit exceeded");
        return types_.error_type();
    }
    ++total_instantiations_;

    std::string inst_name = tmpl->name + "_I_" + mangled_targs + "_E";
    StructType* inst_st =
        types_.create_struct_type(inst_name, tmpl->namespace_path, tmpl->is_class);
    inst_st->set_template_instantiation(tmpl, std::move(targs_vec), std::move(ntargs_vec));
    struct_inst_cache_[cache_key] = inst_st;

    auto inst_sd = ASTCloner::clone_struct(*tmpl, inst_name, inst_st, subst);
    StructDecl* raw_sd = inst_sd.get();
    current_tu_->instantiated_structs.push_back(std::move(inst_sd));

    NamespaceScope* prev_ns = current_ns_;
    current_ns_ = owner_ns ? owner_ns : root_ns_.get();
    register_struct_definition(*raw_sd, current_ns_);
    current_ns_ = prev_ns;

    pending_struct_bodies_.emplace_back(raw_sd, owner_ns ? owner_ns : root_ns_.get());
    return inst_st;
}

bool Sema::deduce_from_type(const TypeExpr* param_te, const Type* arg_type,
                            const std::unordered_set<std::string>& type_param_names,
                            const std::unordered_set<std::string>& nontype_param_names,
                            TemplateSubst& subst) {
    if (!param_te || !arg_type) return false;
    if (auto* q = dynamic_cast<const QualTypeExpr*>(param_te)) {
        return deduce_from_type(q->inner.get(), arg_type->strip_ref()->unqualified(),
                                type_param_names, nontype_param_names, subst);
    }
    if (auto* r = dynamic_cast<const ReferenceTypeExpr*>(param_te)) {
        return deduce_from_type(r->pointee.get(), arg_type->strip_ref(), type_param_names,
                                nontype_param_names, subst);
    }
    if (auto* p = dynamic_cast<const PointerTypeExpr*>(param_te)) {
        const Type* dt = decay_type(arg_type);
        const auto* pt = dynamic_cast<const PointerType*>(dt);
        if (!pt) return false;
        return deduce_from_type(p->pointee.get(), pt->pointee(), type_param_names,
                                nontype_param_names, subst);
    }
    if (auto* n = dynamic_cast<const NamedTypeExpr*>(param_te)) {
        if (!n->is_global_qualified && n->ns_parts.empty() && n->template_args.empty() &&
            type_param_names.count(n->name) > 0) {
            const Type* candidate = decay_type(arg_type);
            if (auto it = subst.type_map.find(n->name); it != subst.type_map.end()) {
                return it->second == candidate;
            }
            subst.type_map[n->name] = candidate;
            return true;
        }
        if (!n->template_args.empty()) {
            const Type* stripped = arg_type->strip_ref()->unqualified();
            const auto* arg_st = dynamic_cast<const StructType*>(stripped);
            if (!arg_st || !arg_st->template_origin()) return false;
            auto [tmpl, owner_ns] =
                lookup_struct_template(n->ns_parts, n->is_global_qualified, n->name);
            (void)owner_ns;
            if (!tmpl || arg_st->template_origin() != tmpl) return false;
            if (n->template_args.size() != tmpl->template_params.size()) return false;
            for (size_t k = 0; k < tmpl->template_params.size(); ++k) {
                const auto& tp = tmpl->template_params[k];
                const auto& ta = n->template_args[k];
                if (tp.kind == TemplateParam::Kind::Type) {
                    if (!ta.is_type || k >= arg_st->template_type_args().size() ||
                        !arg_st->template_type_args()[k]) {
                        return false;
                    }
                    if (!deduce_from_type(ta.type_arg.get(), arg_st->template_type_args()[k],
                                          type_param_names, nontype_param_names, subst)) {
                        return false;
                    }
                } else {
                    if (ta.is_type || k >= arg_st->template_nontype_args().size() ||
                        !arg_st->template_nontype_args()[k].has_value()) {
                        return false;
                    }
                    int64_t val = *arg_st->template_nontype_args()[k];
                    if (auto* id = dynamic_cast<const IdentifierExpr*>(ta.expr_arg.get())) {
                        if (nontype_param_names.count(id->name) > 0) {
                            if (auto it = subst.nontype_map.find(id->name);
                                it != subst.nontype_map.end()) {
                                if (it->second != val) return false;
                            } else {
                                subst.nontype_map[id->name] = val;
                            }
                            continue;
                        }
                    }
                    auto cv = eval_const_int_expr(ta.expr_arg.get());
                    if (!cv || *cv != val) return false;
                }
            }
            return true;
        }
    }
    return true;
}

bool Sema::deduce_template_args(const FunctionDecl* tmpl,
                                const std::vector<TemplateArg>& explicit_args,
                                const std::vector<const Type*>& arg_types, TemplateSubst& out_subst,
                                std::string& out_mangled_targs, SourceSpan call_span) {
    (void)call_span;
    if (!tmpl) return false;
    if (explicit_args.size() > tmpl->template_params.size()) return false;

    size_t min_p = tmpl->params.size();
    while (min_p > 0 && tmpl->params[min_p - 1].default_value != nullptr) --min_p;
    if (arg_types.size() < min_p || arg_types.size() > tmpl->params.size()) return false;

    std::unordered_set<std::string> type_names;
    std::unordered_set<std::string> nontype_names;
    for (size_t i = explicit_args.size(); i < tmpl->template_params.size(); ++i) {
        const auto& tp = tmpl->template_params[i];
        if (tp.kind == TemplateParam::Kind::Type) type_names.insert(tp.name);
        else nontype_names.insert(tp.name);
    }

    NamespaceScope* prev_ns = current_ns_;
    auto it_ns = func_tmpl_ns_.find(tmpl);
    if (it_ns != func_tmpl_ns_.end() && it_ns->second) {
        current_ns_ = it_ns->second;
    }

    for (size_t i = 0; i < explicit_args.size(); ++i) {
        const auto& tp = tmpl->template_params[i];
        const auto& ea = explicit_args[i];
        if (tp.kind == TemplateParam::Kind::Type) {
            if (!ea.is_type) {
                current_ns_ = prev_ns;
                return false;
            }
            const Type* rt = resolve_type_expr(ea.type_arg.get());
            if (rt->is_error()) {
                current_ns_ = prev_ns;
                return false;
            }
            out_subst.type_map[tp.name] = rt;
        } else {
            if (ea.is_type) {
                current_ns_ = prev_ns;
                return false;
            }
            auto iv = eval_const_int_expr(ea.expr_arg.get());
            if (!iv) {
                current_ns_ = prev_ns;
                return false;
            }
            out_subst.nontype_map[tp.name] = *iv;
        }
    }

    for (size_t i = 0; i < arg_types.size(); ++i) {
        if (!deduce_from_type(tmpl->params[i].type.get(), arg_types[i], type_names, nontype_names,
                              out_subst)) {
            current_ns_ = prev_ns;
            return false;
        }
    }
    current_ns_ = prev_ns;

    out_mangled_targs.clear();
    for (const auto& tp : tmpl->template_params) {
        if (tp.kind == TemplateParam::Kind::Type) {
            auto it = out_subst.type_map.find(tp.name);
            if (it == out_subst.type_map.end()) return false;
            out_mangled_targs += Mangler::mangle_type(it->second);
        } else {
            auto it = out_subst.nontype_map.find(tp.name);
            if (it == out_subst.nontype_map.end()) return false;
            out_mangled_targs += encode_nontype_mangle(it->second);
        }
    }
    return true;
}

FunctionDecl* Sema::instantiate_func_template(FunctionDecl* tmpl, NamespaceScope* owner_ns,
                                              const TemplateSubst& subst,
                                              const std::string& mangled_targs,
                                              SourceSpan use_span) {
    if (!tmpl || !current_tu_) return nullptr;
    std::string cache_key =
        std::to_string(reinterpret_cast<uintptr_t>(tmpl)) + "#" + mangled_targs;
    if (auto it = func_inst_cache_.find(cache_key); it != func_inst_cache_.end()) {
        return it->second;
    }
    if (total_instantiations_ >= 256) {
        diags_.error(use_span, "template instantiation depth/limit exceeded");
        return nullptr;
    }
    ++total_instantiations_;

    auto inst_fn = ASTCloner::clone_function(*tmpl, subst);
    FunctionDecl* raw_fn = inst_fn.get();

    NamespaceScope* prev_ns = current_ns_;
    current_ns_ = owner_ns ? owner_ns : root_ns_.get();

    const Type* ret_type = nullptr;
    if (contains_auto(raw_fn->return_type.get())) {
        raw_fn->has_auto_return = true;
        ret_type = types_.void_type();
    } else {
        ret_type = resolve_type_expr(raw_fn->return_type.get());
    }
    std::vector<const Type*> param_types;
    param_types.reserve(raw_fn->params.size());
    for (auto& p : raw_fn->params) {
        const Type* pt = nullptr;
        if (auto* arr = dynamic_cast<const ArrayTypeExpr*>(p.type.get())) {
            pt = types_.get_pointer_type(resolve_type_expr(arr->element.get()));
        } else {
            pt = resolve_type_expr(p.type.get());
            if (auto* at = dynamic_cast<const ArrayType*>(pt->unqualified())) {
                pt = types_.get_pointer_type(at->element_type());
            }
        }
        if (p.default_value) analyze_expr(*p.default_value);
        param_types.push_back(pt);
    }
    current_ns_ = prev_ns;

    raw_fn->resolved_type = types_.get_function_type(ret_type, param_types, false);
    raw_fn->mangled_name = Mangler::mangle_template_function(raw_fn->namespace_path, raw_fn->name,
                                                             mangled_targs, param_types);

    func_inst_cache_[cache_key] = raw_fn;
    current_tu_->instantiated_functions.push_back(std::move(inst_fn));
    pending_func_bodies_.emplace_back(raw_fn, owner_ns ? owner_ns : root_ns_.get());
    return raw_fn;
}

bool Sema::contains_auto(const TypeExpr* te) const {
    if (!te) return false;
    if (dynamic_cast<const AutoTypeExpr*>(te)) return true;
    if (auto* q = dynamic_cast<const QualTypeExpr*>(te)) return contains_auto(q->inner.get());
    if (auto* p = dynamic_cast<const PointerTypeExpr*>(te)) return contains_auto(p->pointee.get());
    if (auto* r = dynamic_cast<const ReferenceTypeExpr*>(te)) return contains_auto(r->pointee.get());
    return false;
}

const Type* Sema::deduce_auto_type(const TypeExpr* decl_te, const Type* init_type, SourceSpan sp) {
    if (!init_type || init_type->is_error()) return types_.error_type();
    if (auto* r = dynamic_cast<const ReferenceTypeExpr*>(decl_te)) {
        const TypeExpr* inner = r->pointee.get();
        if (auto* q = dynamic_cast<const QualTypeExpr*>(inner)) {
            if (q->is_const) {
                return init_type->base_type();
            }
            inner = q->inner.get();
        }
        return deduce_auto_type(inner, init_type->strip_ref(), sp);
    }
    if (auto* q = dynamic_cast<const QualTypeExpr*>(decl_te)) {
        return deduce_auto_type(q->inner.get(), init_type, sp);
    }
    if (auto* p = dynamic_cast<const PointerTypeExpr*>(decl_te)) {
        const Type* dt = decay_type(init_type);
        auto* pt = dynamic_cast<const PointerType*>(dt);
        if (!pt) {
            diags_.error(sp, "cannot deduce pointer 'auto*' from non-pointer type '" +
                                 init_type->to_string() + "'");
            return types_.error_type();
        }
        return deduce_auto_type(p->pointee.get(), pt->pointee(), sp);
    }
    if (dynamic_cast<const AutoTypeExpr*>(decl_te)) {
        return decay_type(init_type);
    }
    return types_.error_type();
}

const Type* Sema::substitute_auto(const TypeExpr* decl_te, const Type* deduced) {
    if (!deduced || deduced->is_error()) return types_.error_type();
    if (dynamic_cast<const AutoTypeExpr*>(decl_te)) return deduced;
    if (auto* q = dynamic_cast<const QualTypeExpr*>(decl_te)) {
        const Type* inner = substitute_auto(q->inner.get(), deduced);
        return q->is_const ? types_.get_const_type(inner) : inner;
    }
    if (auto* p = dynamic_cast<const PointerTypeExpr*>(decl_te)) {
        const Type* pt = substitute_auto(p->pointee.get(), deduced);
        return types_.get_pointer_type(pt);
    }
    if (auto* r = dynamic_cast<const ReferenceTypeExpr*>(decl_te)) {
        const Type* pt = substitute_auto(r->pointee.get(), deduced);
        return types_.get_reference_type(pt);
    }
    return deduced;
}

namespace {

void collect_expr_ids(const Expr* e, std::unordered_set<std::string>& bound,
                      std::vector<std::string>& refs);
void collect_stmt_ids(const Stmt* s, std::unordered_set<std::string>& bound,
                      std::vector<std::string>& refs);

void collect_expr_ids(const Expr* e, std::unordered_set<std::string>& bound,
                      std::vector<std::string>& refs) {
    if (!e) return;
    if (auto* id = dynamic_cast<const IdentifierExpr*>(e)) {
        if (!id->is_global_qualified && id->ns_parts.empty() && !bound.count(id->name)) {
            refs.push_back(id->name);
        }
        return;
    }
    if (auto* u = dynamic_cast<const UnaryExpr*>(e)) {
        collect_expr_ids(u->operand.get(), bound, refs);
    } else if (auto* b = dynamic_cast<const BinaryExpr*>(e)) {
        collect_expr_ids(b->lhs.get(), bound, refs);
        collect_expr_ids(b->rhs.get(), bound, refs);
    } else if (auto* t = dynamic_cast<const TernaryExpr*>(e)) {
        collect_expr_ids(t->cond.get(), bound, refs);
        collect_expr_ids(t->then_expr.get(), bound, refs);
        collect_expr_ids(t->else_expr.get(), bound, refs);
    } else if (auto* c = dynamic_cast<const CallExpr*>(e)) {
        collect_expr_ids(c->callee.get(), bound, refs);
        for (const auto& ta : c->template_args) {
            if (!ta.is_type && ta.expr_arg) collect_expr_ids(ta.expr_arg.get(), bound, refs);
        }
        for (const auto& a : c->args) collect_expr_ids(a.get(), bound, refs);
    } else if (auto* mc = dynamic_cast<const MethodCallExpr*>(e)) {
        collect_expr_ids(mc->object.get(), bound, refs);
        for (const auto& a : mc->args) collect_expr_ids(a.get(), bound, refs);
    } else if (auto* ma = dynamic_cast<const MemberAccessExpr*>(e)) {
        collect_expr_ids(ma->object.get(), bound, refs);
    } else if (auto* sub = dynamic_cast<const SubscriptExpr*>(e)) {
        collect_expr_ids(sub->base.get(), bound, refs);
        collect_expr_ids(sub->index.get(), bound, refs);
    } else if (auto* cs = dynamic_cast<const CastExpr*>(e)) {
        collect_expr_ids(cs->operand.get(), bound, refs);
    } else if (auto* ce = dynamic_cast<const ConstructExpr*>(e)) {
        for (const auto& a : ce->args) collect_expr_ids(a.get(), bound, refs);
    } else if (auto* ne = dynamic_cast<const NewExpr*>(e)) {
        collect_expr_ids(ne->array_size.get(), bound, refs);
        for (const auto& a : ne->args) collect_expr_ids(a.get(), bound, refs);
    } else if (auto* de = dynamic_cast<const DeleteExpr*>(e)) {
        collect_expr_ids(de->expr.get(), bound, refs);
    } else if (auto* sz = dynamic_cast<const SizeofExpr*>(e)) {
        collect_expr_ids(sz->expr_arg.get(), bound, refs);
    } else if (auto* ilist = dynamic_cast<const InitListExpr*>(e)) {
        for (const auto& el : ilist->elements) collect_expr_ids(el.get(), bound, refs);
    } else if (auto* lam = dynamic_cast<const LambdaExpr*>(e)) {
        for (const auto& cap : lam->captures) {
            if (!bound.count(cap.name)) refs.push_back(cap.name);
        }
        if (lam->capture_default != CaptureDefault::None && lam->body) {
            auto sub_bound = bound;
            for (const auto& p : lam->params) {
                if (!p.name.empty()) sub_bound.insert(p.name);
            }
            collect_stmt_ids(lam->body.get(), sub_bound, refs);
        }
    }
}

void collect_stmt_ids(const Stmt* s, std::unordered_set<std::string>& bound,
                      std::vector<std::string>& refs) {
    if (!s) return;
    if (auto* b = dynamic_cast<const BlockStmt*>(s)) {
        auto inner = bound;
        for (const auto& st : b->stmts) collect_stmt_ids(st.get(), inner, refs);
    } else if (auto* v = dynamic_cast<const VarDeclStmt*>(s)) {
        for (const auto& item : v->items) {
            collect_expr_ids(item.init.get(), bound, refs);
            for (const auto& ca : item.ctor_args) collect_expr_ids(ca.get(), bound, refs);
            bound.insert(item.name);
        }
    } else if (auto* es = dynamic_cast<const ExprStmt*>(s)) {
        collect_expr_ids(es->expr.get(), bound, refs);
    } else if (auto* ifs = dynamic_cast<const IfStmt*>(s)) {
        collect_expr_ids(ifs->cond.get(), bound, refs);
        collect_stmt_ids(ifs->then_branch.get(), bound, refs);
        collect_stmt_ids(ifs->else_branch.get(), bound, refs);
    } else if (auto* ws = dynamic_cast<const WhileStmt*>(s)) {
        collect_expr_ids(ws->cond.get(), bound, refs);
        collect_stmt_ids(ws->body.get(), bound, refs);
    } else if (auto* dws = dynamic_cast<const DoWhileStmt*>(s)) {
        collect_stmt_ids(dws->body.get(), bound, refs);
        collect_expr_ids(dws->cond.get(), bound, refs);
    } else if (auto* fs = dynamic_cast<const ForStmt*>(s)) {
        auto inner = bound;
        collect_stmt_ids(fs->init.get(), inner, refs);
        collect_expr_ids(fs->cond.get(), inner, refs);
        collect_expr_ids(fs->step.get(), inner, refs);
        collect_stmt_ids(fs->body.get(), inner, refs);
    } else if (auto* rfs = dynamic_cast<const RangeForStmt*>(s)) {
        collect_expr_ids(rfs->range_expr.get(), bound, refs);
        auto inner = bound;
        inner.insert(rfs->var_name);
        collect_stmt_ids(rfs->body.get(), inner, refs);
    } else if (auto* sw = dynamic_cast<const SwitchStmt*>(s)) {
        collect_expr_ids(sw->cond.get(), bound, refs);
        auto inner = bound;
        for (const auto& c : sw->cases) {
            collect_expr_ids(c.value_expr.get(), inner, refs);
            for (const auto& st : c.stmts) collect_stmt_ids(st.get(), inner, refs);
        }
    } else if (auto* rs = dynamic_cast<const ReturnStmt*>(s)) {
        collect_expr_ids(rs->value.get(), bound, refs);
    }
}

}  // namespace

const Type* Sema::analyze_lambda(LambdaExpr& lam) {
    if (!current_tu_) return types_.error_type();

    std::unordered_set<std::string> seen_caps;
    for (auto& cap : lam.captures) {
        if (!seen_caps.insert(cap.name).second) {
            diags_.error(cap.span, "duplicate capture '" + cap.name + "'");
            continue;
        }
        Symbol* osym = symbols_.lookup_above(cap.name, local_min_depth_);
        if (osym && (osym->kind == SymbolKind::Variable || osym->kind == SymbolKind::Parameter) &&
            !osym->is_global) {
            cap.resolved_outer_sym = osym;
            continue;
        }
        if (current_struct_) {
            if (const FieldInfo* ofi = current_struct_->find_own_field(cap.name)) {
                cap.resolved_outer_field = ofi;
                continue;
            }
        }
        diags_.error(cap.span, "cannot capture '" + cap.name + "' in lambda");
    }

    if (lam.capture_default != CaptureDefault::None && lam.body) {
        std::unordered_set<std::string> bound;
        for (const auto& p : lam.params) {
            if (!p.name.empty()) bound.insert(p.name);
        }
        std::vector<std::string> ref_names;
        collect_stmt_ids(lam.body.get(), bound, ref_names);
        for (const std::string& name : ref_names) {
            if (seen_caps.count(name)) continue;
            Symbol* osym = symbols_.lookup_above(name, local_min_depth_);
            const FieldInfo* ofi =
                (!osym && current_struct_) ? current_struct_->find_own_field(name) : nullptr;
            if (osym &&
                (osym->kind == SymbolKind::Variable || osym->kind == SymbolKind::Parameter) &&
                !osym->is_global) {
                LambdaCapture nc;
                nc.span = lam.span;
                nc.name = name;
                nc.by_ref = (lam.capture_default == CaptureDefault::ByRef);
                nc.resolved_outer_sym = osym;
                lam.captures.push_back(std::move(nc));
                seen_caps.insert(name);
            } else if (ofi) {
                LambdaCapture nc;
                nc.span = lam.span;
                nc.name = name;
                nc.by_ref = (lam.capture_default == CaptureDefault::ByRef);
                nc.resolved_outer_field = ofi;
                lam.captures.push_back(std::move(nc));
                seen_caps.insert(name);
            }
        }
    }

    std::string cname = "__lambda_" + std::to_string(lambda_counter_++);
    auto sd = std::make_unique<StructDecl>();
    sd->span = lam.span;
    sd->is_class = true;
    sd->name = cname;
    StructType* closure_st = types_.create_struct_type(cname, {}, true);
    sd->resolved_type = closure_st;

    bool needs_dtor = false;
    for (auto& cap : lam.captures) {
        const Type* raw_t = cap.resolved_outer_sym
                                ? cap.resolved_outer_sym->type
                                : (cap.resolved_outer_field ? cap.resolved_outer_field->type
                                                            : types_.error_type());
        if (raw_t->is_error()) continue;
        if (cap.by_ref) {
            const Type* ftype = types_.get_reference_type(raw_t->strip_ref());
            cap.captured_type = ftype;
            closure_st->fields().push_back(FieldInfo{cap.name, ftype, 0, Access::Private});
        } else {
            const Type* val_t = raw_t->strip_ref()->unqualified();
            cap.captured_type = val_t;
            if (auto* vst = dynamic_cast<const StructType*>(val_t)) {
                if (!vst->ctors().empty()) {
                    IdentifierExpr dummy_id(cap.span, cap.name);
                    Symbol dummy_sym{
                        SymbolKind::Variable, cap.name, val_t, cap.span, nullptr, false, {}, 0};
                    dummy_id.resolved_symbol = &dummy_sym;
                    std::vector<const Expr*> one_e{&dummy_id};
                    std::vector<const Type*> one_t{val_t};
                    FunctionDecl* cc = resolve_overload_exprs(
                        vst->ctors(), one_e, one_t, cap.span, vst->name(), false);
                    if (cc) {
                        check_access(to_sema_access(cc->access), vst, cap.span, vst->name());
                        cap.copy_ctor = cc;
                    }
                }
                if (vst->effective_destructor()) needs_dtor = true;
            }
            closure_st->fields().push_back(FieldInfo{cap.name, val_t, 0, Access::Private});
        }
    }
    closure_st->compute_layout();

    auto op_fn = std::make_unique<FunctionDecl>();
    op_fn->span = lam.span;
    op_fn->name = "operator()";
    op_fn->is_method = true;
    op_fn->is_const_method = !lam.is_mutable;
    op_fn->access = AccessSpecifier::Public;
    op_fn->owner_struct_name = cname;
    op_fn->owner_struct = closure_st;
    op_fn->return_type = std::move(lam.return_type);
    op_fn->params = std::move(lam.params);
    op_fn->body = std::move(lam.body);

    const Type* explicit_ret =
        op_fn->return_type ? resolve_type_expr(op_fn->return_type.get()) : nullptr;
    op_fn->has_auto_return = (explicit_ret == nullptr);

    std::vector<const Type*> param_types;
    param_types.reserve(op_fn->params.size());
    for (auto& p : op_fn->params) {
        const Type* pt = nullptr;
        if (auto* arr = dynamic_cast<const ArrayTypeExpr*>(p.type.get())) {
            pt = types_.get_pointer_type(resolve_type_expr(arr->element.get()));
        } else {
            pt = resolve_type_expr(p.type.get());
            if (auto* at = dynamic_cast<const ArrayType*>(pt->unqualified())) {
                pt = types_.get_pointer_type(at->element_type());
            }
        }
        param_types.push_back(pt);
    }

    op_fn->resolved_type = types_.get_function_type(
        explicit_ret ? explicit_ret : types_.void_type(), param_types, false);
    op_fn->mangled_name = Mangler::mangle_method({}, cname, "operator()", param_types,
                                                 op_fn->is_const_method, false, false);
    FunctionDecl* raw_op = op_fn.get();
    closure_st->methods().push_back(raw_op);
    sd->methods.push_back(std::move(op_fn));

    if (needs_dtor) {
        auto dtor_fn = std::make_unique<FunctionDecl>();
        dtor_fn->span = lam.span;
        dtor_fn->name = "~" + cname;
        dtor_fn->is_method = true;
        dtor_fn->is_destructor = true;
        dtor_fn->access = AccessSpecifier::Public;
        dtor_fn->owner_struct_name = cname;
        dtor_fn->owner_struct = closure_st;
        dtor_fn->body =
            std::make_unique<BlockStmt>(lam.span, std::vector<std::unique_ptr<Stmt>>{});
        dtor_fn->resolved_type = types_.get_function_type(types_.void_type(), {}, false);
        dtor_fn->mangled_name =
            Mangler::mangle_method({}, cname, dtor_fn->name, {}, false, false, true);
        closure_st->set_destructor(dtor_fn.get());
        sd->methods.push_back(std::move(dtor_fn));
    }

    // Analyze operator() body in isolated local scope
    const StructType* prev_struct = current_struct_;
    bool prev_const_method = current_method_const_;
    const Type* prev_ret_type = current_return_type_;
    std::string prev_fn_name = current_function_name_;
    bool prev_deducing_ret = deducing_return_type_;
    const Type* prev_deduced_ret = deduced_return_type_;
    size_t prev_min_depth = local_min_depth_;
    int prev_break = break_depth_;
    int prev_cont = continue_depth_;

    current_struct_ = closure_st;
    current_method_const_ = raw_op->is_const_method;
    current_return_type_ = explicit_ret ? explicit_ret : types_.void_type();
    current_function_name_ = raw_op->name;
    deducing_return_type_ = raw_op->has_auto_return;
    deduced_return_type_ = nullptr;
    local_min_depth_ = symbols_.depth();
    break_depth_ = 0;
    continue_depth_ = 0;

    symbols_.push_scope();
    block_using_stack_.emplace_back();
    const Type* this_pointee =
        raw_op->is_const_method ? types_.get_const_type(closure_st) : closure_st;
    raw_op->this_symbol = symbols_.declare(SymbolKind::Parameter, "this",
                                           types_.get_pointer_type(this_pointee), raw_op->span);
    for (size_t i = 0; i < raw_op->params.size(); ++i) {
        auto& p = raw_op->params[i];
        if (!p.name.empty()) {
            Symbol* psym =
                symbols_.declare(SymbolKind::Parameter, p.name, param_types[i], p.span);
            if (!psym) {
                diags_.error(p.span, "redefinition of lambda parameter '" + p.name + "'");
            }
            p.resolved_symbol = psym;
        }
    }
    if (raw_op->body) {
        analyze_block(*raw_op->body, false);
    }
    if (raw_op->has_auto_return) {
        const Type* final_ret = deduced_return_type_ ? deduced_return_type_ : types_.void_type();
        raw_op->resolved_type = types_.get_function_type(final_ret, param_types, false);
        raw_op->has_auto_return = false;
    }
    analyzed_functions_.insert(raw_op);
    block_using_stack_.pop_back();
    symbols_.pop_scope();

    current_struct_ = prev_struct;
    current_method_const_ = prev_const_method;
    current_return_type_ = prev_ret_type;
    current_function_name_ = std::move(prev_fn_name);
    deducing_return_type_ = prev_deducing_ret;
    deduced_return_type_ = prev_deduced_ret;
    local_min_depth_ = prev_min_depth;
    break_depth_ = prev_break;
    continue_depth_ = prev_cont;

    lam.synthesized_struct = sd.get();
    lam.closure_type = closure_st;
    lam.resolved_type = closure_st;
    current_tu_->instantiated_structs.push_back(std::move(sd));
    return closure_st;
}

}  // namespace cppc
