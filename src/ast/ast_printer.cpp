#include "ast/ast_printer.hpp"
#include "sema/type.hpp"

#include <sstream>

namespace cppc {

namespace {

const char* unary_op_str(UnaryOp op) {
    switch (op) {
        case UnaryOp::Neg: return "-";
        case UnaryOp::Pos: return "+";
        case UnaryOp::LogicalNot: return "!";
        case UnaryOp::BitNot: return "~";
        case UnaryOp::PreInc: return "++(pre)";
        case UnaryOp::PreDec: return "--(pre)";
        case UnaryOp::PostInc: return "(post)++";
        case UnaryOp::PostDec: return "(post)--";
        case UnaryOp::AddrOf: return "&";
        case UnaryOp::Deref: return "*";
    }
    return "?";
}

const char* binary_op_str(BinaryOp op) {
    switch (op) {
        case BinaryOp::Add: return "+";
        case BinaryOp::Sub: return "-";
        case BinaryOp::Mul: return "*";
        case BinaryOp::Div: return "/";
        case BinaryOp::Mod: return "%";
        case BinaryOp::BitAnd: return "&";
        case BinaryOp::BitOr: return "|";
        case BinaryOp::BitXor: return "^";
        case BinaryOp::Shl: return "<<";
        case BinaryOp::Shr: return ">>";
        case BinaryOp::Eq: return "==";
        case BinaryOp::Ne: return "!=";
        case BinaryOp::Lt: return "<";
        case BinaryOp::Le: return "<=";
        case BinaryOp::Gt: return ">";
        case BinaryOp::Ge: return ">=";
        case BinaryOp::LogicalAnd: return "&&";
        case BinaryOp::LogicalOr: return "||";
        case BinaryOp::Assign: return "=";
        case BinaryOp::AddAssign: return "+=";
        case BinaryOp::SubAssign: return "-=";
        case BinaryOp::MulAssign: return "*=";
        case BinaryOp::DivAssign: return "/=";
        case BinaryOp::ModAssign: return "%=";
        case BinaryOp::BitAndAssign: return "&=";
        case BinaryOp::BitOrAssign: return "|=";
        case BinaryOp::BitXorAssign: return "^=";
        case BinaryOp::ShlAssign: return "<<=";
        case BinaryOp::ShrAssign: return ">>=";
        case BinaryOp::Comma: return ",";
    }
    return "?";
}

}  // namespace

void ASTPrinter::print(const TranslationUnit& tu, std::ostream& os) {
    ASTPrinter printer(os);
    os << "TranslationUnit\n";
    printer.depth_ = 1;
    for (const auto& al : tu.aliases) {
        printer.indent();
        os << "TypeAlias " << al.name << " = ";
        printer.print_type(al.target_type.get());
        os << "\n";
    }
    for (const auto& ud : tu.using_directives) {
        printer.indent();
        os << "UsingNamespace ";
        if (ud.is_global_qualified) os << "::";
        for (size_t i = 0; i < ud.ns_parts.size(); ++i) {
            if (i > 0) os << "::";
            os << ud.ns_parts[i];
        }
        os << "\n";
    }
    for (const auto& gv : tu.globals) {
        printer.indent();
        os << "GlobalVarDecl " << (gv->is_extern_c ? "extern \"C\" " : "");
        printer.print_type(gv->type.get());
        os << " " << gv->name << "\n";
        if (gv->init) {
            printer.depth_ = 2;
            printer.print_expr(*gv->init);
            printer.depth_ = 1;
        }
    }
    for (const auto& ed : tu.enums) {
        printer.indent();
        os << "EnumDecl " << (ed->is_scoped ? "class " : "") << ed->name << "\n";
    }
    for (const auto& st : tu.structs) {
        printer.print_struct(*st);
    }
    for (const auto& ns : tu.namespaces) {
        printer.print_namespace(*ns);
    }
    for (const auto& fn : tu.functions) {
        printer.print_function(*fn);
    }
}

std::string ASTPrinter::to_string(const TranslationUnit& tu) {
    std::ostringstream ss;
    print(tu, ss);
    return ss.str();
}

void ASTPrinter::indent() {
    for (int i = 0; i < depth_; ++i) {
        os_ << "  ";
    }
}

void ASTPrinter::print_type(const TypeExpr* t) {
    if (!t) {
        os_ << "<null-type>";
        return;
    }
    if (auto* b = dynamic_cast<const BuiltinTypeExpr*>(t)) {
        switch (b->kind) {
            case BuiltinTypeExpr::Kind::Void: os_ << "void"; break;
            case BuiltinTypeExpr::Kind::Bool: os_ << "bool"; break;
            case BuiltinTypeExpr::Kind::Char: os_ << "char"; break;
            case BuiltinTypeExpr::Kind::UChar: os_ << "unsigned char"; break;
            case BuiltinTypeExpr::Kind::Short: os_ << "short"; break;
            case BuiltinTypeExpr::Kind::UShort: os_ << "unsigned short"; break;
            case BuiltinTypeExpr::Kind::Int: os_ << "int"; break;
            case BuiltinTypeExpr::Kind::UInt: os_ << "unsigned int"; break;
            case BuiltinTypeExpr::Kind::Long: os_ << "long"; break;
            case BuiltinTypeExpr::Kind::ULong: os_ << "unsigned long"; break;
            case BuiltinTypeExpr::Kind::LongLong: os_ << "long long"; break;
            case BuiltinTypeExpr::Kind::ULongLong: os_ << "unsigned long long"; break;
            case BuiltinTypeExpr::Kind::Double: os_ << "double"; break;
        }
        return;
    }
    if (auto* rt = dynamic_cast<const ResolvedTypeExpr*>(t)) {
        os_ << (rt->resolved ? rt->resolved->to_string() : "<resolved>");
        return;
    }
    if (dynamic_cast<const AutoTypeExpr*>(t)) {
        os_ << "auto";
        return;
    }
    if (auto* n = dynamic_cast<const NamedTypeExpr*>(t)) {
        if (n->is_global_qualified) os_ << "::";
        for (const auto& p : n->ns_parts) {
            os_ << p << "::";
        }
        os_ << n->name;
        if (!n->template_args.empty()) {
            os_ << "<";
            for (size_t i = 0; i < n->template_args.size(); ++i) {
                if (i > 0) os_ << ", ";
                if (n->template_args[i].is_type) {
                    print_type(n->template_args[i].type_arg.get());
                } else {
                    os_ << "<expr>";
                }
            }
            os_ << ">";
        }
        return;
    }
    if (auto* q = dynamic_cast<const QualTypeExpr*>(t)) {
        if (q->is_const) os_ << "const ";
        print_type(q->inner.get());
        return;
    }
    if (auto* p = dynamic_cast<const PointerTypeExpr*>(t)) {
        print_type(p->pointee.get());
        os_ << "*";
        return;
    }
    if (auto* r = dynamic_cast<const ReferenceTypeExpr*>(t)) {
        print_type(r->pointee.get());
        os_ << (r->is_rvalue ? "&&" : "&");
        return;
    }
    if (auto* a = dynamic_cast<const ArrayTypeExpr*>(t)) {
        print_type(a->element.get());
        os_ << "[";
        if (a->size.has_value()) os_ << *a->size;
        else if (!a->size_param.empty()) os_ << a->size_param;
        os_ << "]";
        return;
    }
    os_ << "<type>";
}

void ASTPrinter::print_struct(const StructDecl& st) {
    indent();
    if (!st.template_params.empty()) {
        os_ << "template<...> ";
    }
    os_ << (st.is_class ? "ClassDecl " : "StructDecl ") << st.name;
    if (st.base_type) {
        os_ << " : ";
        print_type(st.base_type.get());
    }
    os_ << "\n";
    ++depth_;
    for (const auto& f : st.fields) {
        indent();
        os_ << "Field ";
        print_type(f.type.get());
        os_ << " " << f.name << "\n";
    }
    for (const auto& m : st.methods) {
        print_function(*m);
    }
    --depth_;
}

void ASTPrinter::print_namespace(const NamespaceDecl& ns) {
    indent();
    os_ << "NamespaceDecl " << ns.name << "\n";
    ++depth_;
    for (const auto& al : ns.aliases) {
        indent();
        os_ << "TypeAlias " << al.name << " = ";
        print_type(al.target_type.get());
        os_ << "\n";
    }
    for (const auto& ud : ns.using_directives) {
        indent();
        os_ << "UsingNamespace ";
        if (ud.is_global_qualified) os_ << "::";
        for (size_t i = 0; i < ud.ns_parts.size(); ++i) {
            if (i > 0) os_ << "::";
            os_ << ud.ns_parts[i];
        }
        os_ << "\n";
    }
    for (const auto& gv : ns.globals) {
        indent();
        os_ << "GlobalVarDecl ";
        print_type(gv->type.get());
        os_ << " " << gv->name << "\n";
    }
    for (const auto& ed : ns.enums) {
        indent();
        os_ << "EnumDecl " << (ed->is_scoped ? "class " : "") << ed->name << "\n";
    }
    for (const auto& st : ns.structs) {
        print_struct(*st);
    }
    for (const auto& sub : ns.namespaces) {
        print_namespace(*sub);
    }
    for (const auto& fn : ns.functions) {
        print_function(*fn);
    }
    --depth_;
}

void ASTPrinter::print_function(const FunctionDecl& fn) {
    indent();
    if (!fn.template_params.empty()) {
        os_ << "template<...> ";
    }
    os_ << "FunctionDecl " << (fn.is_extern_c ? "extern \"C\" " : "");
    print_type(fn.return_type.get());
    os_ << " " << fn.name << "(";
    for (size_t i = 0; i < fn.params.size(); ++i) {
        if (i > 0) os_ << ", ";
        print_type(fn.params[i].type.get());
        if (!fn.params[i].name.empty()) {
            os_ << " " << fn.params[i].name;
        }
    }
    if (fn.is_variadic) {
        if (!fn.params.empty()) os_ << ", ";
        os_ << "...";
    }
    os_ << ")";
    if (fn.is_const_method) os_ << " const";
    if (fn.is_virtual) os_ << " virtual";
    if (fn.is_override) os_ << " override";
    if (fn.is_pure_virtual) os_ << " = 0";
    if (!fn.body) {
        os_ << " [decl]\n";
        return;
    }
    os_ << "\n";
    ++depth_;
    print_stmt(*fn.body);
    --depth_;
}

void ASTPrinter::print_stmt(const Stmt& s) {
    indent();
    if (auto* b = dynamic_cast<const BlockStmt*>(&s)) {
        os_ << "BlockStmt\n";
        ++depth_;
        for (const auto& st : b->stmts) {
            print_stmt(*st);
        }
        --depth_;
    } else if (auto* v = dynamic_cast<const VarDeclStmt*>(&s)) {
        os_ << "VarDeclStmt\n";
        ++depth_;
        for (const auto& item : v->items) {
            indent();
            os_ << "Var ";
            print_type(item.type.get());
            os_ << " " << item.name << "\n";
            if (item.init) {
                ++depth_;
                print_expr(*item.init);
                --depth_;
            }
        }
        --depth_;
    } else if (auto* al = dynamic_cast<const TypeAliasStmt*>(&s)) {
        os_ << "TypeAliasStmt " << al->alias.name << " = ";
        print_type(al->alias.target_type.get());
        os_ << "\n";
    } else if (auto* us = dynamic_cast<const UsingNamespaceStmt*>(&s)) {
        os_ << "UsingNamespaceStmt ";
        if (us->directive.is_global_qualified) os_ << "::";
        for (size_t i = 0; i < us->directive.ns_parts.size(); ++i) {
            if (i > 0) os_ << "::";
            os_ << us->directive.ns_parts[i];
        }
        os_ << "\n";
    } else if (auto* e = dynamic_cast<const ExprStmt*>(&s)) {
        os_ << "ExprStmt\n";
        if (e->expr) {
            ++depth_;
            print_expr(*e->expr);
            --depth_;
        }
    } else if (auto* i = dynamic_cast<const IfStmt*>(&s)) {
        os_ << "IfStmt\n";
        ++depth_;
        print_expr(*i->cond);
        print_stmt(*i->then_branch);
        if (i->else_branch) {
            print_stmt(*i->else_branch);
        }
        --depth_;
    } else if (auto* w = dynamic_cast<const WhileStmt*>(&s)) {
        os_ << "WhileStmt\n";
        ++depth_;
        print_expr(*w->cond);
        print_stmt(*w->body);
        --depth_;
    } else if (auto* dw = dynamic_cast<const DoWhileStmt*>(&s)) {
        os_ << "DoWhileStmt\n";
        ++depth_;
        print_stmt(*dw->body);
        print_expr(*dw->cond);
        --depth_;
    } else if (auto* f = dynamic_cast<const ForStmt*>(&s)) {
        os_ << "ForStmt\n";
        ++depth_;
        if (f->init) print_stmt(*f->init);
        if (f->cond) print_expr(*f->cond);
        if (f->step) print_expr(*f->step);
        print_stmt(*f->body);
        --depth_;
    } else if (auto* rf = dynamic_cast<const RangeForStmt*>(&s)) {
        os_ << "RangeForStmt ";
        print_type(rf->var_type.get());
        os_ << " " << rf->var_name << "\n";
        ++depth_;
        print_expr(*rf->range_expr);
        print_stmt(*rf->body);
        --depth_;
    } else if (dynamic_cast<const BreakStmt*>(&s)) {
        os_ << "BreakStmt\n";
    } else if (dynamic_cast<const ContinueStmt*>(&s)) {
        os_ << "ContinueStmt\n";
    } else if (auto* r = dynamic_cast<const ReturnStmt*>(&s)) {
        os_ << "ReturnStmt\n";
        if (r->value) {
            ++depth_;
            print_expr(*r->value);
            --depth_;
        }
    } else if (auto* sw = dynamic_cast<const SwitchStmt*>(&s)) {
        os_ << "SwitchStmt\n";
        ++depth_;
        print_expr(*sw->cond);
        for (const auto& c : sw->cases) {
            indent();
            if (c.value.has_value()) os_ << "Case " << *c.value << "\n";
            else os_ << "Default\n";
            ++depth_;
            for (const auto& st : c.stmts) print_stmt(*st);
            --depth_;
        }
        --depth_;
    } else {
        os_ << "<unknown-stmt>\n";
    }
}

void ASTPrinter::print_expr(const Expr& e) {
    indent();
    if (auto* il = dynamic_cast<const IntLiteralExpr*>(&e)) {
        os_ << "IntLiteral " << il->value << "\n";
    } else if (auto* fl = dynamic_cast<const FloatLiteralExpr*>(&e)) {
        os_ << "FloatLiteral " << fl->value << "\n";
    } else if (auto* cl = dynamic_cast<const CharLiteralExpr*>(&e)) {
        os_ << "CharLiteral " << static_cast<int>(cl->value) << "\n";
    } else if (auto* sl = dynamic_cast<const StringLiteralExpr*>(&e)) {
        os_ << "StringLiteral \"" << sl->value << "\"\n";
    } else if (auto* bl = dynamic_cast<const BoolLiteralExpr*>(&e)) {
        os_ << "BoolLiteral " << (bl->value ? "true" : "false") << "\n";
    } else if (dynamic_cast<const NullptrExpr*>(&e)) {
        os_ << "Nullptr\n";
    } else if (auto* id = dynamic_cast<const IdentifierExpr*>(&e)) {
        os_ << "Identifier ";
        if (id->is_global_qualified) os_ << "::";
        for (const auto& p : id->ns_parts) {
            os_ << p << "::";
        }
        os_ << id->name << "\n";
    } else if (dynamic_cast<const ThisExpr*>(&e)) {
        os_ << "ThisExpr\n";
    } else if (auto* ma = dynamic_cast<const MemberAccessExpr*>(&e)) {
        os_ << "MemberAccess " << (ma->is_arrow ? "->" : ".") << ma->member_name << "\n";
        ++depth_;
        print_expr(*ma->object);
        --depth_;
    } else if (auto* mc = dynamic_cast<const MethodCallExpr*>(&e)) {
        os_ << "MethodCall " << (mc->is_arrow ? "->" : ".") << mc->method_name << "\n";
        ++depth_;
        print_expr(*mc->object);
        for (const auto& arg : mc->args) print_expr(*arg);
        --depth_;
    } else if (auto* ce = dynamic_cast<const ConstructExpr*>(&e)) {
        os_ << "ConstructExpr ";
        print_type(ce->type.get());
        os_ << "\n";
        ++depth_;
        for (const auto& arg : ce->args) print_expr(*arg);
        --depth_;
    } else if (auto* ne = dynamic_cast<const NewExpr*>(&e)) {
        os_ << "NewExpr ";
        print_type(ne->alloc_type.get());
        os_ << "\n";
        ++depth_;
        if (ne->array_size) print_expr(*ne->array_size);
        for (const auto& arg : ne->args) print_expr(*arg);
        --depth_;
    } else if (auto* de = dynamic_cast<const DeleteExpr*>(&e)) {
        os_ << "DeleteExpr" << (de->is_array ? "[]" : "") << "\n";
        ++depth_;
        if (de->expr) print_expr(*de->expr);
        --depth_;
    } else if (auto* u = dynamic_cast<const UnaryExpr*>(&e)) {
        os_ << "UnaryExpr " << unary_op_str(u->op) << "\n";
        ++depth_;
        print_expr(*u->operand);
        --depth_;
    } else if (auto* b = dynamic_cast<const BinaryExpr*>(&e)) {
        os_ << "BinaryExpr " << binary_op_str(b->op) << "\n";
        ++depth_;
        print_expr(*b->lhs);
        print_expr(*b->rhs);
        --depth_;
    } else if (auto* t = dynamic_cast<const TernaryExpr*>(&e)) {
        os_ << "TernaryExpr\n";
        ++depth_;
        print_expr(*t->cond);
        print_expr(*t->then_expr);
        print_expr(*t->else_expr);
        --depth_;
    } else if (auto* c = dynamic_cast<const CallExpr*>(&e)) {
        os_ << "CallExpr " << c->callee_name << "\n";
        ++depth_;
        for (const auto& arg : c->args) {
            print_expr(*arg);
        }
        --depth_;
    } else if (auto* s = dynamic_cast<const SubscriptExpr*>(&e)) {
        os_ << "SubscriptExpr\n";
        ++depth_;
        print_expr(*s->base);
        print_expr(*s->index);
        --depth_;
    } else if (auto* cs = dynamic_cast<const CastExpr*>(&e)) {
        os_ << "CastExpr ";
        print_type(cs->target_type.get());
        os_ << "\n";
        ++depth_;
        print_expr(*cs->operand);
        --depth_;
    } else if (auto* sz = dynamic_cast<const SizeofExpr*>(&e)) {
        os_ << "SizeofExpr";
        if (sz->type_arg) {
            os_ << " ";
            print_type(sz->type_arg.get());
            os_ << "\n";
        } else {
            os_ << "\n";
            ++depth_;
            if (sz->expr_arg) print_expr(*sz->expr_arg);
            --depth_;
        }
    } else if (auto* ilist = dynamic_cast<const InitListExpr*>(&e)) {
        os_ << "InitListExpr\n";
        ++depth_;
        for (const auto& el : ilist->elements) {
            print_expr(*el);
        }
        --depth_;
    } else if (auto* lam = dynamic_cast<const LambdaExpr*>(&e)) {
        os_ << "LambdaExpr\n";
        if (lam->body) {
            ++depth_;
            print_stmt(*lam->body);
            --depth_;
        }
    } else {
        os_ << "<unknown-expr>\n";
    }
}

}  // namespace cppc
