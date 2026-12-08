#include "ast/ast_clone.hpp"
#include "sema/type.hpp"

namespace cppc {

TemplateArg::TemplateArg() = default;
TemplateArg::~TemplateArg() = default;
TemplateArg::TemplateArg(TemplateArg&&) noexcept = default;
TemplateArg& TemplateArg::operator=(TemplateArg&&) noexcept = default;

TemplateArg ASTCloner::clone_template_arg(const TemplateArg& arg, const TemplateSubst& subst) {
    TemplateArg out;
    out.is_type = arg.is_type;
    if (arg.type_arg) out.type_arg = clone_type(arg.type_arg.get(), subst);
    if (arg.expr_arg) out.expr_arg = clone_expr(arg.expr_arg.get(), subst);
    return out;
}

std::unique_ptr<TypeExpr> ASTCloner::clone_type(const TypeExpr* te, const TemplateSubst& subst) {
    if (!te) return nullptr;
    if (auto* rt = dynamic_cast<const ResolvedTypeExpr*>(te)) {
        return std::make_unique<ResolvedTypeExpr>(rt->span, rt->resolved);
    }
    if (auto* au = dynamic_cast<const AutoTypeExpr*>(te)) {
        return std::make_unique<AutoTypeExpr>(au->span);
    }
    if (auto* b = dynamic_cast<const BuiltinTypeExpr*>(te)) {
        return std::make_unique<BuiltinTypeExpr>(b->span, b->kind);
    }
    if (auto* n = dynamic_cast<const NamedTypeExpr*>(te)) {
        if (!n->is_global_qualified && n->ns_parts.empty() && n->template_args.empty()) {
            auto it = subst.type_map.find(n->name);
            if (it != subst.type_map.end()) {
                return std::make_unique<ResolvedTypeExpr>(n->span, it->second);
            }
        }
        std::vector<TemplateArg> targs;
        targs.reserve(n->template_args.size());
        for (const auto& ta : n->template_args) {
            targs.push_back(clone_template_arg(ta, subst));
        }
        return std::make_unique<NamedTypeExpr>(n->span, n->name, n->ns_parts,
                                               n->is_global_qualified, std::move(targs));
    }
    if (auto* q = dynamic_cast<const QualTypeExpr*>(te)) {
        return std::make_unique<QualTypeExpr>(q->span, q->is_const,
                                              clone_type(q->inner.get(), subst));
    }
    if (auto* p = dynamic_cast<const PointerTypeExpr*>(te)) {
        return std::make_unique<PointerTypeExpr>(p->span, clone_type(p->pointee.get(), subst));
    }
    if (auto* r = dynamic_cast<const ReferenceTypeExpr*>(te)) {
        return std::make_unique<ReferenceTypeExpr>(r->span, clone_type(r->pointee.get(), subst),
                                                   r->is_rvalue);
    }
    if (auto* a = dynamic_cast<const ArrayTypeExpr*>(te)) {
        std::optional<uint64_t> sz = a->size;
        std::string sparam = a->size_param;
        if (!sparam.empty()) {
            auto it = subst.nontype_map.find(sparam);
            if (it != subst.nontype_map.end()) {
                sz = static_cast<uint64_t>(it->second);
                sparam.clear();
            }
        }
        return std::make_unique<ArrayTypeExpr>(a->span, clone_type(a->element.get(), subst), sz,
                                               std::move(sparam));
    }
    return nullptr;
}

std::unique_ptr<Expr> ASTCloner::clone_expr(const Expr* e, const TemplateSubst& subst) {
    if (!e) return nullptr;
    if (auto* il = dynamic_cast<const IntLiteralExpr*>(e)) {
        return std::make_unique<IntLiteralExpr>(il->span, il->value, il->is_unsigned, il->is_long,
                                                il->is_long_long);
    }
    if (auto* fl = dynamic_cast<const FloatLiteralExpr*>(e)) {
        return std::make_unique<FloatLiteralExpr>(fl->span, fl->value);
    }
    if (auto* cl = dynamic_cast<const CharLiteralExpr*>(e)) {
        return std::make_unique<CharLiteralExpr>(cl->span, cl->value);
    }
    if (auto* sl = dynamic_cast<const StringLiteralExpr*>(e)) {
        return std::make_unique<StringLiteralExpr>(sl->span, sl->value);
    }
    if (auto* bl = dynamic_cast<const BoolLiteralExpr*>(e)) {
        return std::make_unique<BoolLiteralExpr>(bl->span, bl->value);
    }
    if (auto* np = dynamic_cast<const NullptrExpr*>(e)) {
        return std::make_unique<NullptrExpr>(np->span);
    }
    if (auto* id = dynamic_cast<const IdentifierExpr*>(e)) {
        if (!id->is_global_qualified && id->ns_parts.empty()) {
            auto it = subst.nontype_map.find(id->name);
            if (it != subst.nontype_map.end()) {
                int64_t val = it->second;
                if (val >= 0) {
                    return std::make_unique<IntLiteralExpr>(id->span, static_cast<uint64_t>(val));
                }
                auto lit = std::make_unique<IntLiteralExpr>(id->span, static_cast<uint64_t>(-val));
                return std::make_unique<UnaryExpr>(id->span, UnaryOp::Neg, std::move(lit));
            }
        }
        return std::make_unique<IdentifierExpr>(id->span, id->name, id->ns_parts,
                                                id->is_global_qualified);
    }
    if (auto* th = dynamic_cast<const ThisExpr*>(e)) {
        return std::make_unique<ThisExpr>(th->span);
    }
    if (auto* ma = dynamic_cast<const MemberAccessExpr*>(e)) {
        return std::make_unique<MemberAccessExpr>(ma->span, clone_expr(ma->object.get(), subst),
                                                  ma->member_name, ma->is_arrow);
    }
    if (auto* mc = dynamic_cast<const MethodCallExpr*>(e)) {
        std::vector<std::unique_ptr<Expr>> args;
        args.reserve(mc->args.size());
        for (const auto& a : mc->args) args.push_back(clone_expr(a.get(), subst));
        return std::make_unique<MethodCallExpr>(mc->span, clone_expr(mc->object.get(), subst),
                                                mc->method_name, mc->is_arrow, std::move(args));
    }
    if (auto* ce = dynamic_cast<const ConstructExpr*>(e)) {
        std::vector<std::unique_ptr<Expr>> args;
        args.reserve(ce->args.size());
        for (const auto& a : ce->args) args.push_back(clone_expr(a.get(), subst));
        return std::make_unique<ConstructExpr>(ce->span, clone_type(ce->type.get(), subst),
                                               std::move(args));
    }
    if (auto* ne = dynamic_cast<const NewExpr*>(e)) {
        std::vector<std::unique_ptr<Expr>> args;
        args.reserve(ne->args.size());
        for (const auto& a : ne->args) args.push_back(clone_expr(a.get(), subst));
        return std::make_unique<NewExpr>(ne->span, clone_type(ne->alloc_type.get(), subst),
                                         clone_expr(ne->array_size.get(), subst), std::move(args),
                                         ne->has_parens);
    }
    if (auto* de = dynamic_cast<const DeleteExpr*>(e)) {
        return std::make_unique<DeleteExpr>(de->span, clone_expr(de->expr.get(), subst),
                                            de->is_array);
    }
    if (auto* u = dynamic_cast<const UnaryExpr*>(e)) {
        return std::make_unique<UnaryExpr>(u->span, u->op, clone_expr(u->operand.get(), subst));
    }
    if (auto* b = dynamic_cast<const BinaryExpr*>(e)) {
        return std::make_unique<BinaryExpr>(b->span, b->op, clone_expr(b->lhs.get(), subst),
                                            clone_expr(b->rhs.get(), subst));
    }
    if (auto* t = dynamic_cast<const TernaryExpr*>(e)) {
        return std::make_unique<TernaryExpr>(t->span, clone_expr(t->cond.get(), subst),
                                             clone_expr(t->then_expr.get(), subst),
                                             clone_expr(t->else_expr.get(), subst));
    }
    if (auto* c = dynamic_cast<const CallExpr*>(e)) {
        std::vector<std::unique_ptr<Expr>> args;
        args.reserve(c->args.size());
        for (const auto& a : c->args) args.push_back(clone_expr(a.get(), subst));
        auto out = std::make_unique<CallExpr>(c->span, c->callee_name,
                                              clone_expr(c->callee.get(), subst), std::move(args));
        out->template_args.reserve(c->template_args.size());
        for (const auto& ta : c->template_args) {
            out->template_args.push_back(clone_template_arg(ta, subst));
        }
        return out;
    }
    if (auto* s = dynamic_cast<const SubscriptExpr*>(e)) {
        return std::make_unique<SubscriptExpr>(s->span, clone_expr(s->base.get(), subst),
                                               clone_expr(s->index.get(), subst));
    }
    if (auto* cs = dynamic_cast<const CastExpr*>(e)) {
        return std::make_unique<CastExpr>(cs->span, cs->kind,
                                          clone_type(cs->target_type.get(), subst),
                                          clone_expr(cs->operand.get(), subst));
    }
    if (auto* sz = dynamic_cast<const SizeofExpr*>(e)) {
        return std::make_unique<SizeofExpr>(sz->span, clone_type(sz->type_arg.get(), subst),
                                            clone_expr(sz->expr_arg.get(), subst));
    }
    if (auto* ilist = dynamic_cast<const InitListExpr*>(e)) {
        std::vector<std::unique_ptr<Expr>> elems;
        elems.reserve(ilist->elements.size());
        for (const auto& el : ilist->elements) elems.push_back(clone_expr(el.get(), subst));
        return std::make_unique<InitListExpr>(ilist->span, std::move(elems));
    }
    if (auto* lam = dynamic_cast<const LambdaExpr*>(e)) {
        auto out = std::make_unique<LambdaExpr>();
        out->span = lam->span;
        out->capture_default = lam->capture_default;
        out->is_mutable = lam->is_mutable;
        out->return_type = clone_type(lam->return_type.get(), subst);
        out->body = clone_block(lam->body.get(), subst);
        for (const auto& c : lam->captures) {
            LambdaCapture nc;
            nc.span = c.span;
            nc.name = c.name;
            nc.by_ref = c.by_ref;
            out->captures.push_back(std::move(nc));
        }
        out->params.reserve(lam->params.size());
        for (const auto& p : lam->params) {
            ParamDecl np;
            np.span = p.span;
            np.type = clone_type(p.type.get(), subst);
            np.name = p.name;
            np.default_value = clone_expr(p.default_value.get(), subst);
            out->params.push_back(std::move(np));
        }
        return out;
    }
    return nullptr;
}

std::unique_ptr<BlockStmt> ASTCloner::clone_block(const BlockStmt* b, const TemplateSubst& subst) {
    if (!b) return nullptr;
    std::vector<std::unique_ptr<Stmt>> stmts;
    stmts.reserve(b->stmts.size());
    for (const auto& st : b->stmts) {
        if (auto c = clone_stmt(st.get(), subst)) {
            stmts.push_back(std::move(c));
        }
    }
    return std::make_unique<BlockStmt>(b->span, std::move(stmts));
}

std::unique_ptr<Stmt> ASTCloner::clone_stmt(const Stmt* s, const TemplateSubst& subst) {
    if (!s) return nullptr;
    if (auto* b = dynamic_cast<const BlockStmt*>(s)) {
        return clone_block(b, subst);
    }
    if (auto* v = dynamic_cast<const VarDeclStmt*>(s)) {
        std::vector<VarDeclItem> items;
        items.reserve(v->items.size());
        for (const auto& it : v->items) {
            VarDeclItem ni;
            ni.span = it.span;
            ni.type = clone_type(it.type.get(), subst);
            ni.name = it.name;
            ni.init = clone_expr(it.init.get(), subst);
            ni.is_direct_init = it.is_direct_init;
            ni.is_static = it.is_static;
            ni.ctor_args.reserve(it.ctor_args.size());
            for (const auto& ca : it.ctor_args) {
                ni.ctor_args.push_back(clone_expr(ca.get(), subst));
            }
            items.push_back(std::move(ni));
        }
        return std::make_unique<VarDeclStmt>(v->span, std::move(items));
    }
    if (auto* ta = dynamic_cast<const TypeAliasStmt*>(s)) {
        TypeAliasDecl ad;
        ad.span = ta->alias.span;
        ad.name = ta->alias.name;
        ad.target_type = clone_type(ta->alias.target_type.get(), subst);
        return std::make_unique<TypeAliasStmt>(ta->span, std::move(ad));
    }
    if (auto* un = dynamic_cast<const UsingNamespaceStmt*>(s)) {
        return std::make_unique<UsingNamespaceStmt>(un->span, un->directive);
    }
    if (auto* es = dynamic_cast<const ExprStmt*>(s)) {
        return std::make_unique<ExprStmt>(es->span, clone_expr(es->expr.get(), subst));
    }
    if (auto* ifs = dynamic_cast<const IfStmt*>(s)) {
        return std::make_unique<IfStmt>(ifs->span, clone_expr(ifs->cond.get(), subst),
                                        clone_stmt(ifs->then_branch.get(), subst),
                                        clone_stmt(ifs->else_branch.get(), subst));
    }
    if (auto* ws = dynamic_cast<const WhileStmt*>(s)) {
        return std::make_unique<WhileStmt>(ws->span, clone_expr(ws->cond.get(), subst),
                                           clone_stmt(ws->body.get(), subst));
    }
    if (auto* dws = dynamic_cast<const DoWhileStmt*>(s)) {
        return std::make_unique<DoWhileStmt>(dws->span, clone_stmt(dws->body.get(), subst),
                                             clone_expr(dws->cond.get(), subst));
    }
    if (auto* fs = dynamic_cast<const ForStmt*>(s)) {
        return std::make_unique<ForStmt>(fs->span, clone_stmt(fs->init.get(), subst),
                                         clone_expr(fs->cond.get(), subst),
                                         clone_expr(fs->step.get(), subst),
                                         clone_stmt(fs->body.get(), subst));
    }
    if (auto* rfs = dynamic_cast<const RangeForStmt*>(s)) {
        return std::make_unique<RangeForStmt>(
            rfs->span, clone_type(rfs->var_type.get(), subst), rfs->var_name, rfs->var_span,
            clone_expr(rfs->range_expr.get(), subst), clone_stmt(rfs->body.get(), subst));
    }
    if (auto* bs = dynamic_cast<const BreakStmt*>(s)) {
        return std::make_unique<BreakStmt>(bs->span);
    }
    if (auto* cs = dynamic_cast<const ContinueStmt*>(s)) {
        return std::make_unique<ContinueStmt>(cs->span);
    }
    if (auto* rs = dynamic_cast<const ReturnStmt*>(s)) {
        return std::make_unique<ReturnStmt>(rs->span, clone_expr(rs->value.get(), subst));
    }
    if (auto* sw = dynamic_cast<const SwitchStmt*>(s)) {
        std::vector<SwitchCase> cases;
        cases.reserve(sw->cases.size());
        for (const auto& c : sw->cases) {
            SwitchCase sc;
            sc.span = c.span;
            sc.value = c.value;
            sc.value_expr = clone_expr(c.value_expr.get(), subst);
            sc.stmts.reserve(c.stmts.size());
            for (const auto& st : c.stmts) {
                sc.stmts.push_back(clone_stmt(st.get(), subst));
            }
            cases.push_back(std::move(sc));
        }
        return std::make_unique<SwitchStmt>(sw->span, clone_expr(sw->cond.get(), subst),
                                            std::move(cases));
    }
    return nullptr;
}

std::unique_ptr<FunctionDecl> ASTCloner::clone_function(const FunctionDecl& fn,
                                                        const TemplateSubst& subst) {
    auto out = std::make_unique<FunctionDecl>();
    out->span = fn.span;
    out->return_type = clone_type(fn.return_type.get(), subst);
    out->name = fn.name;
    out->params.reserve(fn.params.size());
    for (const auto& p : fn.params) {
        ParamDecl np;
        np.span = p.span;
        np.type = clone_type(p.type.get(), subst);
        np.name = p.name;
        np.default_value = clone_expr(p.default_value.get(), subst);
        out->params.push_back(std::move(np));
    }
    out->body = clone_block(fn.body.get(), subst);
    out->is_extern_c = fn.is_extern_c;
    out->is_variadic = fn.is_variadic;
    out->is_method = fn.is_method;
    out->is_const_method = fn.is_const_method;
    out->is_constructor = fn.is_constructor;
    out->is_destructor = fn.is_destructor;
    out->is_virtual = fn.is_virtual;
    out->is_override = fn.is_override;
    out->is_pure_virtual = fn.is_pure_virtual;
    out->is_static = fn.is_static;
    out->access = fn.access;
    out->owner_struct_name = fn.owner_struct_name;
    out->member_inits.reserve(fn.member_inits.size());
    for (const auto& mi : fn.member_inits) {
        MemberInit nmi;
        nmi.span = mi.span;
        nmi.field_name = mi.field_name;
        nmi.args.reserve(mi.args.size());
        for (const auto& a : mi.args) {
            nmi.args.push_back(clone_expr(a.get(), subst));
        }
        out->member_inits.push_back(std::move(nmi));
    }
    out->namespace_path = fn.namespace_path;
    return out;
}

std::unique_ptr<StructDecl> ASTCloner::clone_struct(const StructDecl& sd,
                                                    const std::string& inst_name,
                                                    const StructType* inst_st,
                                                    const TemplateSubst& subst) {
    TemplateSubst inner = subst;
    if (inst_st) {
        inner.type_map[sd.name] = inst_st;
    }

    auto out = std::make_unique<StructDecl>();
    out->span = sd.span;
    out->is_class = sd.is_class;
    out->name = inst_name;
    out->namespace_path = sd.namespace_path;
    out->base_type = clone_type(sd.base_type.get(), inner);
    out->base_access = sd.base_access;
    out->resolved_type = const_cast<StructType*>(inst_st);

    out->fields.reserve(sd.fields.size());
    for (const auto& f : sd.fields) {
        out->fields.push_back(FieldDecl{f.span, clone_type(f.type.get(), inner), f.name,
                                        clone_expr(f.default_init.get(), inner), f.access});
    }

    out->methods.reserve(sd.methods.size());
    for (const auto& m : sd.methods) {
        auto cm = clone_function(*m, inner);
        if (cm->is_constructor) {
            cm->name = inst_name;
        } else if (cm->is_destructor) {
            cm->name = "~" + inst_name;
        }
        cm->owner_struct_name = inst_name;
        out->methods.push_back(std::move(cm));
    }
    return out;
}

}  // namespace cppc
