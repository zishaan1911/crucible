#include "ir/ir_builder.hpp"
#include "sema/symbol_table.hpp"

#include <algorithm>
#include <cstring>

namespace cppc {

IRType IRBuilder::map_type(const Type* t) {
    if (!t) return IRType::Void;
    if (t->is_reference()) return IRType::Ptr;
    const Type* u = t->unqualified();
    switch (u->kind()) {
        case TypeKind::Void: return IRType::Void;
        case TypeKind::Bool: return IRType::I1;
        case TypeKind::Char:
        case TypeKind::UChar: return IRType::I8;
        case TypeKind::Short:
        case TypeKind::UShort: return IRType::I16;
        case TypeKind::Int:
        case TypeKind::UInt:
        case TypeKind::Long:
        case TypeKind::ULong: return IRType::I32;
        case TypeKind::LongLong:
        case TypeKind::ULongLong: return IRType::I64;
        case TypeKind::Double: return IRType::F64;
        case TypeKind::Pointer:
        case TypeKind::Nullptr:
        case TypeKind::Array: return IRType::Ptr;
        default: return IRType::I32;
    }
}

Operand IRBuilder::zero_const(IRType t) {
    if (t == IRType::I1) return Operand::const_bool(false);
    if (t == IRType::F64) return Operand::const_float(0.0);
    return Operand::const_int(0, t);
}

std::string IRBuilder::intern_string(const std::string& val) {
    auto it = string_pool_.find(val);
    if (it != string_pool_.end()) {
        return it->second;
    }
    std::string label = ".Lstr_" + std::to_string(cur_mod_->strings.size());
    cur_mod_->strings.push_back(IRStringLiteral{label, val});
    string_pool_.emplace(val, label);
    return label;
}

bool IRBuilder::eval_const_scalar(const Expr* e, const Type* target_type,
                                  std::vector<uint8_t>& out_bytes, std::string& out_str_label) {
    if (!e || !target_type) return false;
    const Type* t = target_type->unqualified();
    uint32_t sz = t->size_bytes();

    if (auto* sl = dynamic_cast<const StringLiteralExpr*>(e)) {
        if (t->is_pointer()) {
            out_str_label = intern_string(sl->value);
            return true;
        }
        return false;
    }
    if (dynamic_cast<const NullptrExpr*>(e)) {
        out_bytes.assign(8, 0);
        return true;
    }

    auto append_int = [&](int64_t v) {
        for (uint32_t b = 0; b < sz; ++b) {
            out_bytes.push_back(static_cast<uint8_t>((static_cast<uint64_t>(v) >> (b * 8)) & 0xFF));
        }
    };
    auto append_double = [&](double d) {
        uint64_t bits = 0;
        std::memcpy(&bits, &d, 8);
        for (uint32_t b = 0; b < 8; ++b) {
            out_bytes.push_back(static_cast<uint8_t>((bits >> (b * 8)) & 0xFF));
        }
    };

    if (auto* il = dynamic_cast<const IntLiteralExpr*>(e)) {
        if (t->is_floating()) append_double(static_cast<double>(il->value));
        else if (t->is_bool()) append_int(il->value ? 1 : 0);
        else append_int(static_cast<int64_t>(il->value));
        return true;
    }
    if (auto* cl = dynamic_cast<const CharLiteralExpr*>(e)) {
        if (t->is_floating()) append_double(static_cast<double>(cl->value));
        else append_int(static_cast<int64_t>(cl->value));
        return true;
    }
    if (auto* bl = dynamic_cast<const BoolLiteralExpr*>(e)) {
        if (t->is_floating()) append_double(bl->value ? 1.0 : 0.0);
        else append_int(bl->value ? 1 : 0);
        return true;
    }
    if (auto* fl = dynamic_cast<const FloatLiteralExpr*>(e)) {
        if (t->is_floating()) append_double(fl->value);
        else append_int(static_cast<int64_t>(fl->value));
        return true;
    }
    if (auto* u = dynamic_cast<const UnaryExpr*>(e)) {
        if (u->op == UnaryOp::Neg || u->op == UnaryOp::Pos) {
            if (auto* il = dynamic_cast<const IntLiteralExpr*>(u->operand.get())) {
                int64_t v = static_cast<int64_t>(il->value);
                if (u->op == UnaryOp::Neg) v = -v;
                if (t->is_floating()) append_double(static_cast<double>(v));
                else append_int(v);
                return true;
            }
            if (auto* fl = dynamic_cast<const FloatLiteralExpr*>(u->operand.get())) {
                double d = (u->op == UnaryOp::Neg) ? -fl->value : fl->value;
                if (t->is_floating()) append_double(d);
                else append_int(static_cast<int64_t>(d));
                return true;
            }
        }
    }
    return false;
}

void IRBuilder::build_global(const GlobalVarDecl& gv, IRModule& mod) {
    if (!gv.resolved_symbol) return;
    const Type* vt = gv.resolved_symbol->type->unqualified();
    IRGlobal ig;
    ig.name = gv.mangled_name;
    ig.size_bytes = std::max<uint32_t>(vt->size_bytes(), 1);
    ig.align_bytes = std::max<uint32_t>(vt->align_bytes(), 1);
    ig.is_zero_init = true;

    if (gv.init) {
        if (auto* at = dynamic_cast<const ArrayType*>(vt)) {
            if (auto* ilist = dynamic_cast<const InitListExpr*>(gv.init.get())) {
                ig.is_zero_init = false;
                uint32_t elem_sz = at->element_type()->size_bytes();
                for (uint64_t idx = 0; idx < at->count(); ++idx) {
                    if (idx < ilist->elements.size()) {
                        std::string unused_lbl;
                        if (!eval_const_scalar(ilist->elements[idx].get(), at->element_type(),
                                               ig.init_bytes, unused_lbl)) {
                            ig.init_bytes.insert(ig.init_bytes.end(), elem_sz, 0);
                        }
                    } else {
                        ig.init_bytes.insert(ig.init_bytes.end(), elem_sz, 0);
                    }
                }
            }
        } else {
            const Expr* init_e = gv.init.get();
            if (auto* ilist = dynamic_cast<const InitListExpr*>(init_e)) {
                if (!ilist->elements.empty()) init_e = ilist->elements[0].get();
            }
            std::string str_lbl;
            std::vector<uint8_t> bytes;
            if (eval_const_scalar(init_e, vt, bytes, str_lbl)) {
                if (!str_lbl.empty()) {
                    ig.is_zero_init = false;
                    ig.init_str_label = str_lbl;
                } else {
                    bool all_zero = std::all_of(bytes.begin(), bytes.end(),
                                                [](uint8_t b) { return b == 0; });
                    if (!all_zero) {
                        ig.is_zero_init = false;
                        ig.init_bytes = std::move(bytes);
                    }
                }
            }
        }
    }

    mod.globals.push_back(std::move(ig));
}

void IRBuilder::collect_decls(
    const std::vector<std::unique_ptr<GlobalVarDecl>>& globals,
    const std::vector<std::unique_ptr<FunctionDecl>>& functions,
    const std::vector<std::unique_ptr<NamespaceDecl>>& namespaces, IRModule& mod,
    std::unordered_map<std::string, const FunctionDecl*>& unique_fns,
    std::vector<std::string>& order) {
    for (const auto& gv : globals) {
        build_global(*gv, mod);
    }
    for (const auto& fn : functions) {
        auto it = unique_fns.find(fn->mangled_name);
        if (it == unique_fns.end()) {
            unique_fns.emplace(fn->mangled_name, fn.get());
            order.push_back(fn->mangled_name);
        } else if (fn->body && !it->second->body) {
            it->second = fn.get();
        }
    }
    for (const auto& ns : namespaces) {
        collect_decls(ns->globals, ns->functions, ns->namespaces, mod, unique_fns, order);
    }
}

IRModule IRBuilder::build(const TranslationUnit& tu) {
    IRModule mod;
    cur_mod_ = &mod;
    string_pool_.clear();

    std::unordered_map<std::string, const FunctionDecl*> unique_fns;
    std::vector<std::string> order;
    collect_decls(tu.globals, tu.functions, tu.namespaces, mod, unique_fns, order);

    for (const auto& name : order) {
        mod.functions.emplace_back();
        cur_fn_ = &mod.functions.back();
        build_function(*unique_fns[name]);
    }
    cur_fn_ = nullptr;
    cur_mod_ = nullptr;
    return mod;
}

uint32_t IRBuilder::create_entry_alloca(IRType elem_type, uint32_t size, uint32_t align) {
    uint32_t vreg = cur_fn_->new_vreg();
    Instruction inst;
    inst.op = Opcode::Alloca;
    inst.type = elem_type;
    inst.dst_vreg = static_cast<int32_t>(vreg);
    inst.alloc_size = std::max<uint32_t>(size, 1);
    inst.alloc_align = std::max<uint32_t>(align, 1);
    auto& entry_insts = cur_fn_->blocks[0].insts;
    size_t insert_pos = 0;
    while (insert_pos < entry_insts.size() && entry_insts[insert_pos].op == Opcode::Alloca) {
        ++insert_pos;
    }
    entry_insts.insert(entry_insts.begin() + static_cast<ptrdiff_t>(insert_pos), std::move(inst));
    return vreg;
}

bool IRBuilder::current_block_terminated() const {
    const auto& insts = cur_fn_->blocks[cur_bb_].insts;
    return !insts.empty() && insts.back().is_terminator();
}

void IRBuilder::emit(Instruction inst) {
    if (current_block_terminated()) return;
    cur_fn_->blocks[cur_bb_].insts.push_back(std::move(inst));
}

void IRBuilder::emit_br(uint32_t target) {
    if (current_block_terminated()) return;
    Instruction inst;
    inst.op = Opcode::Br;
    inst.type = IRType::Void;
    inst.target_true = static_cast<int32_t>(target);
    emit(std::move(inst));
}

void IRBuilder::emit_cond_br(Operand cond, uint32_t t_bb, uint32_t f_bb) {
    if (current_block_terminated()) return;
    Instruction inst;
    inst.op = Opcode::CondBr;
    inst.type = IRType::Void;
    inst.operands.push_back(to_bool(cond));
    inst.target_true = static_cast<int32_t>(t_bb);
    inst.target_false = static_cast<int32_t>(f_bb);
    emit(std::move(inst));
}

Operand IRBuilder::emit_unary(Opcode op, IRType res_type, Operand src) {
    uint32_t dst = cur_fn_->new_vreg();
    Instruction inst;
    inst.op = op;
    inst.type = res_type;
    inst.dst_vreg = static_cast<int32_t>(dst);
    inst.operands.push_back(src);
    emit(std::move(inst));
    return Operand::vreg(dst, res_type);
}

Operand IRBuilder::emit_binary(Opcode op, IRType res_type, Operand lhs, Operand rhs) {
    uint32_t dst = cur_fn_->new_vreg();
    Instruction inst;
    inst.op = op;
    inst.type = res_type;
    inst.dst_vreg = static_cast<int32_t>(dst);
    inst.operands.push_back(lhs);
    inst.operands.push_back(rhs);
    emit(std::move(inst));
    return Operand::vreg(dst, res_type);
}

Operand IRBuilder::to_bool(Operand val) {
    if (val.type == IRType::I1) return val;
    if (val.type == IRType::F64) return emit_unary(Opcode::FloatToBool, IRType::I1, val);
    return emit_unary(Opcode::IntToBool, IRType::I1, val);
}

Operand IRBuilder::coerce_ir(Operand val, bool src_signed, IRType target) {
    if (val.type == target) return val;
    if (target == IRType::I1) return to_bool(val);
    if (target == IRType::F64) {
        return emit_unary(src_signed ? Opcode::SIToFP : Opcode::UIToFP, IRType::F64, val);
    }
    if (val.type == IRType::F64) {
        // Note: FPToSI/FPToUI target signedness isn't passed here; handled in coerce_to
        return emit_unary(Opcode::FPToSI, target, val);
    }
    if (val.type == IRType::Ptr && target != IRType::Ptr) {
        Operand i64v = emit_unary(Opcode::PtrToInt, IRType::I64, val);
        return (target == IRType::I64) ? i64v : coerce_ir(i64v, false, target);
    }
    if (val.type != IRType::Ptr && target == IRType::Ptr) {
        Operand i64v = coerce_ir(val, src_signed, IRType::I64);
        return emit_unary(Opcode::IntToPtr, IRType::Ptr, i64v);
    }
    uint32_t src_sz = ir_type_size(val.type);
    uint32_t dst_sz = ir_type_size(target);
    if (src_sz == dst_sz) {
        // Same byte width (e.g. i1 -> i8, or signed/unsigned same-width): zext/bitcast
        return (val.type == IRType::I1) ? emit_unary(Opcode::ZExt, target, val) : val;
    }
    if (src_sz < dst_sz) {
        return emit_unary(src_signed ? Opcode::SExt : Opcode::ZExt, target, val);
    }
    return emit_unary(Opcode::Trunc, target, val);
}

Operand IRBuilder::coerce_to(Operand val, const Type* from_t, const Type* to_t) {
    IRType target = map_type(to_t);
    if (val.type == target) return val;
    if (target == IRType::I1) return to_bool(val);
    bool src_signed = from_t ? from_t->is_signed() : true;
    bool dst_unsigned = to_t ? to_t->is_unsigned() : false;
    if (val.type == IRType::F64 && target != IRType::F64) {
        return emit_unary(dst_unsigned ? Opcode::FPToUI : Opcode::FPToSI, target, val);
    }
    return coerce_ir(val, src_signed, target);
}

Operand IRBuilder::emit_ptr_offset(Operand base_ptr, Operand index, const Type* index_type,
                                   int64_t elem_size, bool negate) {
    Operand idx64 = coerce_ir(index, index_type ? index_type->is_signed() : true, IRType::I64);
    int64_t scale = negate ? -elem_size : elem_size;
    Operand byte_off = emit_binary(Opcode::Mul, IRType::I64, idx64, Operand::const_int(scale, IRType::I64));
    return emit_binary(Opcode::PtrAdd, IRType::Ptr, base_ptr, byte_off);
}

void IRBuilder::build_function(const FunctionDecl& fn_decl) {
    local_allocas_.clear();
    break_stack_.clear();
    continue_stack_.clear();

    const auto* fn_type = dynamic_cast<const FunctionType*>(fn_decl.resolved_type);
    cur_ret_ast_type_ = fn_type->return_type();
    cur_fn_->name = fn_decl.mangled_name;
    cur_fn_->return_type = map_type(fn_type->return_type());
    cur_fn_->is_extern_c = fn_decl.is_extern_c;
    cur_fn_->is_declaration = (fn_decl.body == nullptr);

    for (size_t i = 0; i < fn_decl.params.size(); ++i) {
        IRType pt = map_type(fn_type->params()[i]);
        uint32_t pv = cur_fn_->new_vreg();
        cur_fn_->params.push_back(IRParam{fn_decl.params[i].name, pt, pv});
    }

    if (cur_fn_->is_declaration) {
        return;
    }

    cur_bb_ = cur_fn_->add_block("entry");

    for (size_t i = 0; i < fn_decl.params.size(); ++i) {
        const auto& p = fn_decl.params[i];
        IRType pt = cur_fn_->params[i].type;
        uint32_t pv = cur_fn_->params[i].vreg_id;
        uint32_t alloca_ptr = create_entry_alloca(pt, ir_type_size(pt), ir_type_size(pt));
        if (p.resolved_symbol) {
            local_allocas_[p.resolved_symbol] = alloca_ptr;
        }
        Instruction st;
        st.op = Opcode::Store;
        st.type = IRType::Void;
        st.operands.push_back(Operand::vreg(alloca_ptr, IRType::Ptr));
        st.operands.push_back(Operand::vreg(pv, pt));
        emit(std::move(st));
    }

    if (fn_decl.body) {
        lower_stmt(*fn_decl.body);
    }

    if (!current_block_terminated()) {
        if (cur_fn_->return_type == IRType::Void) {
            Instruction ret;
            ret.op = Opcode::Ret;
            ret.type = IRType::Void;
            emit(std::move(ret));
        } else {
            Instruction ret;
            ret.op = Opcode::Ret;
            ret.type = IRType::Void;
            ret.operands.push_back(zero_const(cur_fn_->return_type));
            emit(std::move(ret));
        }
    }
}

void IRBuilder::lower_stmt(const Stmt& stmt) {
    if (current_block_terminated()) return;

    if (auto* b = dynamic_cast<const BlockStmt*>(&stmt)) {
        for (const auto& s : b->stmts) {
            if (current_block_terminated()) break;
            lower_stmt(*s);
        }
        return;
    }
    if (dynamic_cast<const TypeAliasStmt*>(&stmt)) {
        return;
    }
    if (auto* v = dynamic_cast<const VarDeclStmt*>(&stmt)) {
        for (const auto& item : v->items) {
            if (!item.resolved_symbol) continue;
            const Type* var_t = item.resolved_symbol->type;

            if (auto* ref = dynamic_cast<const ReferenceType*>(var_t)) {
                uint32_t ptr = create_entry_alloca(IRType::Ptr, 8, 8);
                local_allocas_[item.resolved_symbol] = ptr;
                if (item.init) {
                    Operand addr = lower_lvalue_addr(*item.init);
                    if (addr.is_none()) {
                        // const T& bound to rvalue: materialize into a temporary alloca
                        const Type* elem_t = ref->pointee()->unqualified();
                        IRType elem_ir = map_type(elem_t);
                        uint32_t tmp = create_entry_alloca(elem_ir, elem_t->size_bytes(),
                                                           elem_t->align_bytes());
                        Operand val = coerce_to(lower_expr(*item.init), item.init->resolved_type,
                                                elem_t);
                        Instruction st_tmp;
                        st_tmp.op = Opcode::Store;
                        st_tmp.type = IRType::Void;
                        st_tmp.operands.push_back(Operand::vreg(tmp, IRType::Ptr));
                        st_tmp.operands.push_back(val);
                        emit(std::move(st_tmp));
                        addr = Operand::vreg(tmp, IRType::Ptr);
                    }
                    Instruction st;
                    st.op = Opcode::Store;
                    st.type = IRType::Void;
                    st.operands.push_back(Operand::vreg(ptr, IRType::Ptr));
                    st.operands.push_back(addr);
                    emit(std::move(st));
                }
                continue;
            }

            if (auto* arr = dynamic_cast<const ArrayType*>(var_t->unqualified())) {
                const Type* elem_t = arr->element_type();
                IRType elem_ir = map_type(elem_t);
                uint32_t arr_ptr =
                    create_entry_alloca(elem_ir, arr->size_bytes(), arr->align_bytes());
                local_allocas_[item.resolved_symbol] = arr_ptr;
                if (auto* ilist = dynamic_cast<const InitListExpr*>(item.init.get())) {
                    uint32_t elem_sz = elem_t->size_bytes();
                    for (uint64_t idx = 0; idx < arr->count(); ++idx) {
                        Operand val = (idx < ilist->elements.size())
                                          ? coerce_to(lower_expr(*ilist->elements[idx]),
                                                      ilist->elements[idx]->resolved_type, elem_t)
                                          : zero_const(elem_ir);
                        Operand dst_ptr =
                            (idx == 0)
                                ? Operand::vreg(arr_ptr, IRType::Ptr)
                                : emit_binary(
                                      Opcode::PtrAdd, IRType::Ptr,
                                      Operand::vreg(arr_ptr, IRType::Ptr),
                                      Operand::const_int(static_cast<int64_t>(idx * elem_sz),
                                                         IRType::I64));
                        Instruction st;
                        st.op = Opcode::Store;
                        st.type = IRType::Void;
                        st.operands.push_back(dst_ptr);
                        st.operands.push_back(val);
                        emit(std::move(st));
                    }
                }
                continue;
            }

            IRType vt = map_type(var_t);
            uint32_t ptr =
                create_entry_alloca(vt, var_t->size_bytes(), var_t->align_bytes());
            local_allocas_[item.resolved_symbol] = ptr;
            if (item.init) {
                const Expr* init_expr = item.init.get();
                if (auto* ilist = dynamic_cast<const InitListExpr*>(init_expr)) {
                    if (!ilist->elements.empty()) {
                        init_expr = ilist->elements[0].get();
                    }
                }
                Operand val = coerce_to(lower_expr(*init_expr), init_expr->resolved_type, var_t);
                Instruction st;
                st.op = Opcode::Store;
                st.type = IRType::Void;
                st.operands.push_back(Operand::vreg(ptr, IRType::Ptr));
                st.operands.push_back(val);
                emit(std::move(st));
            }
        }
        return;
    }
    if (auto* e = dynamic_cast<const ExprStmt*>(&stmt)) {
        if (e->expr) lower_expr(*e->expr);
        return;
    }
    if (auto* i = dynamic_cast<const IfStmt*>(&stmt)) {
        Operand cond = to_bool(lower_expr(*i->cond));
        uint32_t then_bb = cur_fn_->add_block("if.then");
        uint32_t else_bb = i->else_branch ? cur_fn_->add_block("if.else") : 0;
        uint32_t merge_bb = cur_fn_->add_block("if.end");

        emit_cond_br(cond, then_bb, i->else_branch ? else_bb : merge_bb);

        cur_bb_ = then_bb;
        lower_stmt(*i->then_branch);
        if (!current_block_terminated()) emit_br(merge_bb);

        if (i->else_branch) {
            cur_bb_ = else_bb;
            lower_stmt(*i->else_branch);
            if (!current_block_terminated()) emit_br(merge_bb);
        }

        cur_bb_ = merge_bb;
        return;
    }
    if (auto* w = dynamic_cast<const WhileStmt*>(&stmt)) {
        uint32_t cond_bb = cur_fn_->add_block("while.cond");
        uint32_t body_bb = cur_fn_->add_block("while.body");
        uint32_t end_bb = cur_fn_->add_block("while.end");

        emit_br(cond_bb);
        cur_bb_ = cond_bb;
        Operand cond = to_bool(lower_expr(*w->cond));
        emit_cond_br(cond, body_bb, end_bb);

        break_stack_.push_back(end_bb);
        continue_stack_.push_back(cond_bb);
        cur_bb_ = body_bb;
        lower_stmt(*w->body);
        if (!current_block_terminated()) emit_br(cond_bb);
        continue_stack_.pop_back();
        break_stack_.pop_back();

        cur_bb_ = end_bb;
        return;
    }
    if (auto* dw = dynamic_cast<const DoWhileStmt*>(&stmt)) {
        uint32_t body_bb = cur_fn_->add_block("do.body");
        uint32_t cond_bb = cur_fn_->add_block("do.cond");
        uint32_t end_bb = cur_fn_->add_block("do.end");

        emit_br(body_bb);
        break_stack_.push_back(end_bb);
        continue_stack_.push_back(cond_bb);
        cur_bb_ = body_bb;
        lower_stmt(*dw->body);
        if (!current_block_terminated()) emit_br(cond_bb);
        continue_stack_.pop_back();
        break_stack_.pop_back();

        cur_bb_ = cond_bb;
        Operand cond = to_bool(lower_expr(*dw->cond));
        emit_cond_br(cond, body_bb, end_bb);

        cur_bb_ = end_bb;
        return;
    }
    if (auto* f = dynamic_cast<const ForStmt*>(&stmt)) {
        if (f->init) lower_stmt(*f->init);
        uint32_t cond_bb = cur_fn_->add_block("for.cond");
        uint32_t body_bb = cur_fn_->add_block("for.body");
        uint32_t step_bb = cur_fn_->add_block("for.step");
        uint32_t end_bb = cur_fn_->add_block("for.end");

        emit_br(cond_bb);
        cur_bb_ = cond_bb;
        if (f->cond) {
            emit_cond_br(to_bool(lower_expr(*f->cond)), body_bb, end_bb);
        } else {
            emit_br(body_bb);
        }

        break_stack_.push_back(end_bb);
        continue_stack_.push_back(step_bb);
        cur_bb_ = body_bb;
        lower_stmt(*f->body);
        if (!current_block_terminated()) emit_br(step_bb);
        continue_stack_.pop_back();
        break_stack_.pop_back();

        cur_bb_ = step_bb;
        if (f->step) lower_expr(*f->step);
        emit_br(cond_bb);

        cur_bb_ = end_bb;
        return;
    }
    if (auto* sw = dynamic_cast<const SwitchStmt*>(&stmt)) {
        Operand cond_raw = lower_expr(*sw->cond);
        Operand cond_val =
            coerce_ir(cond_raw, sw->cond->resolved_type ? sw->cond->resolved_type->is_signed() : true,
                      IRType::I64);
        if (sw->cases.empty()) {
            return;
        }
        std::vector<uint32_t> case_bbs;
        case_bbs.reserve(sw->cases.size());
        int32_t default_idx = -1;
        for (size_t k = 0; k < sw->cases.size(); ++k) {
            if (sw->cases[k].value.has_value()) {
                case_bbs.push_back(cur_fn_->add_block("sw.case"));
            } else {
                default_idx = static_cast<int32_t>(k);
                case_bbs.push_back(cur_fn_->add_block("sw.default"));
            }
        }
        uint32_t end_bb = cur_fn_->add_block("sw.end");
        uint32_t default_target = (default_idx >= 0) ? case_bbs[default_idx] : end_bb;

        for (size_t k = 0; k < sw->cases.size(); ++k) {
            if (!sw->cases[k].value.has_value()) continue;
            Operand cmp = emit_binary(Opcode::ICmpEq, IRType::I1, cond_val,
                                      Operand::const_int(*sw->cases[k].value, IRType::I64));
            uint32_t next_disp = cur_fn_->add_block("sw.disp");
            emit_cond_br(cmp, case_bbs[k], next_disp);
            cur_bb_ = next_disp;
        }
        emit_br(default_target);

        break_stack_.push_back(end_bb);
        for (size_t k = 0; k < sw->cases.size(); ++k) {
            cur_bb_ = case_bbs[k];
            for (const auto& st : sw->cases[k].stmts) {
                if (current_block_terminated()) break;
                lower_stmt(*st);
            }
            if (!current_block_terminated()) {
                uint32_t fallthrough = (k + 1 < sw->cases.size()) ? case_bbs[k + 1] : end_bb;
                emit_br(fallthrough);
            }
        }
        break_stack_.pop_back();

        cur_bb_ = end_bb;
        return;
    }
    if (dynamic_cast<const BreakStmt*>(&stmt)) {
        if (!break_stack_.empty()) emit_br(break_stack_.back());
        return;
    }
    if (dynamic_cast<const ContinueStmt*>(&stmt)) {
        if (!continue_stack_.empty()) emit_br(continue_stack_.back());
        return;
    }
    if (auto* r = dynamic_cast<const ReturnStmt*>(&stmt)) {
        Instruction ret;
        ret.op = Opcode::Ret;
        ret.type = IRType::Void;
        if (r->value && cur_fn_->return_type != IRType::Void) {
            if (cur_ret_ast_type_ && cur_ret_ast_type_->is_reference()) {
                ret.operands.push_back(lower_lvalue_addr(*r->value));
            } else {
                ret.operands.push_back(
                    coerce_to(lower_expr(*r->value), r->value->resolved_type, cur_ret_ast_type_));
            }
        }
        emit(std::move(ret));
        return;
    }
}

Operand IRBuilder::lower_lvalue_addr(const Expr& expr) {
    if (auto* id = dynamic_cast<const IdentifierExpr*>(&expr)) {
        if (id->resolved_symbol && id->resolved_symbol->is_global) {
            uint32_t dst = cur_fn_->new_vreg();
            Instruction ga;
            ga.op = Opcode::GlobalAddr;
            ga.type = IRType::Ptr;
            ga.dst_vreg = static_cast<int32_t>(dst);
            ga.symbol_name = id->resolved_symbol->mangled_name;
            emit(std::move(ga));
            return Operand::vreg(dst, IRType::Ptr);
        }
        auto it = local_allocas_.find(id->resolved_symbol);
        if (it != local_allocas_.end()) {
            Operand alloca_ptr = Operand::vreg(it->second, IRType::Ptr);
            if (id->resolved_symbol && id->resolved_symbol->type->is_reference()) {
                uint32_t dst = cur_fn_->new_vreg();
                Instruction ld;
                ld.op = Opcode::Load;
                ld.type = IRType::Ptr;
                ld.dst_vreg = static_cast<int32_t>(dst);
                ld.operands.push_back(alloca_ptr);
                emit(std::move(ld));
                return Operand::vreg(dst, IRType::Ptr);
            }
            return alloca_ptr;
        }
        return Operand::none();
    }
    if (auto* u = dynamic_cast<const UnaryExpr*>(&expr)) {
        if (u->op == UnaryOp::Deref) {
            return lower_expr(*u->operand);
        }
        return Operand::none();
    }
    if (auto* sub = dynamic_cast<const SubscriptExpr*>(&expr)) {
        const Type* bt = sub->base->resolved_type->strip_ref()->unqualified();
        const Type* it = sub->index->resolved_type->strip_ref()->unqualified();
        const Expr* ptr_expr = sub->base.get();
        const Expr* idx_expr = sub->index.get();
        if (!bt->is_pointer() && !bt->is_array()) {
            ptr_expr = sub->index.get();
            idx_expr = sub->base.get();
            std::swap(bt, it);
        }
        int64_t elem_sz = 1;
        if (auto* pt = dynamic_cast<const PointerType*>(bt)) {
            elem_sz = pt->pointee()->size_bytes();
        } else if (auto* at = dynamic_cast<const ArrayType*>(bt)) {
            elem_sz = at->element_type()->size_bytes();
        }
        Operand base_ptr = lower_expr(*ptr_expr);
        Operand idx = lower_expr(*idx_expr);
        return emit_ptr_offset(base_ptr, idx, it, elem_sz, false);
    }
    if (auto* c = dynamic_cast<const CallExpr*>(&expr)) {
        if (c->resolved_type && c->resolved_type->is_reference()) {
            return lower_expr(*c);
        }
    }
    if (auto* t = dynamic_cast<const TernaryExpr*>(&expr)) {
        uint32_t tmp_ptr = create_entry_alloca(IRType::Ptr, 8, 8);
        Operand cond = to_bool(lower_expr(*t->cond));
        uint32_t then_bb = cur_fn_->add_block("ltern.then");
        uint32_t else_bb = cur_fn_->add_block("ltern.else");
        uint32_t merge_bb = cur_fn_->add_block("ltern.end");
        emit_cond_br(cond, then_bb, else_bb);

        cur_bb_ = then_bb;
        {
            Operand ta = lower_lvalue_addr(*t->then_expr);
            Instruction st;
            st.op = Opcode::Store;
            st.type = IRType::Void;
            st.operands.push_back(Operand::vreg(tmp_ptr, IRType::Ptr));
            st.operands.push_back(ta);
            emit(std::move(st));
            emit_br(merge_bb);
        }
        cur_bb_ = else_bb;
        {
            Operand ea = lower_lvalue_addr(*t->else_expr);
            Instruction st;
            st.op = Opcode::Store;
            st.type = IRType::Void;
            st.operands.push_back(Operand::vreg(tmp_ptr, IRType::Ptr));
            st.operands.push_back(ea);
            emit(std::move(st));
            emit_br(merge_bb);
        }
        cur_bb_ = merge_bb;
        uint32_t dst = cur_fn_->new_vreg();
        Instruction ld;
        ld.op = Opcode::Load;
        ld.type = IRType::Ptr;
        ld.dst_vreg = static_cast<int32_t>(dst);
        ld.operands.push_back(Operand::vreg(tmp_ptr, IRType::Ptr));
        emit(std::move(ld));
        return Operand::vreg(dst, IRType::Ptr);
    }
    return Operand::none();
}

Operand IRBuilder::lower_expr(const Expr& expr) {
    if (auto* il = dynamic_cast<const IntLiteralExpr*>(&expr)) {
        IRType t = map_type(expr.resolved_type);
        return Operand::const_int(static_cast<int64_t>(il->value), t);
    }
    if (auto* fl = dynamic_cast<const FloatLiteralExpr*>(&expr)) {
        return Operand::const_float(fl->value);
    }
    if (auto* cl = dynamic_cast<const CharLiteralExpr*>(&expr)) {
        return Operand::const_int(static_cast<int64_t>(cl->value), IRType::I8);
    }
    if (auto* sl = dynamic_cast<const StringLiteralExpr*>(&expr)) {
        std::string label = intern_string(sl->value);
        uint32_t dst = cur_fn_->new_vreg();
        Instruction ga;
        ga.op = Opcode::GlobalAddr;
        ga.type = IRType::Ptr;
        ga.dst_vreg = static_cast<int32_t>(dst);
        ga.symbol_name = label;
        emit(std::move(ga));
        return Operand::vreg(dst, IRType::Ptr);
    }
    if (auto* bl = dynamic_cast<const BoolLiteralExpr*>(&expr)) {
        return Operand::const_bool(bl->value);
    }
    if (dynamic_cast<const NullptrExpr*>(&expr)) {
        return Operand::const_int(0, IRType::Ptr);
    }
    if (auto* sz = dynamic_cast<const SizeofExpr*>(&expr)) {
        return Operand::const_int(static_cast<int64_t>(sz->evaluated_size), IRType::I64);
    }
    if (auto* id = dynamic_cast<const IdentifierExpr*>(&expr)) {
        Operand addr = lower_lvalue_addr(*id);
        if (expr.resolved_type && expr.resolved_type->is_array()) {
            return addr;  // Array decays to pointer to first element
        }
        IRType vt = map_type(expr.resolved_type);
        uint32_t dst = cur_fn_->new_vreg();
        Instruction ld;
        ld.op = Opcode::Load;
        ld.type = vt;
        ld.dst_vreg = static_cast<int32_t>(dst);
        ld.operands.push_back(addr);
        emit(std::move(ld));
        return Operand::vreg(dst, vt);
    }
    if (auto* sub = dynamic_cast<const SubscriptExpr*>(&expr)) {
        Operand addr = lower_lvalue_addr(*sub);
        if (expr.resolved_type && expr.resolved_type->is_array()) {
            return addr;
        }
        IRType vt = map_type(expr.resolved_type);
        uint32_t dst = cur_fn_->new_vreg();
        Instruction ld;
        ld.op = Opcode::Load;
        ld.type = vt;
        ld.dst_vreg = static_cast<int32_t>(dst);
        ld.operands.push_back(addr);
        emit(std::move(ld));
        return Operand::vreg(dst, vt);
    }
    if (auto* cs = dynamic_cast<const CastExpr*>(&expr)) {
        Operand op = lower_expr(*cs->operand);
        if (expr.resolved_type && expr.resolved_type->is_void()) {
            return Operand::none();
        }
        return coerce_to(op, cs->operand->resolved_type, expr.resolved_type);
    }
    if (auto* u = dynamic_cast<const UnaryExpr*>(&expr)) {
        switch (u->op) {
            case UnaryOp::AddrOf:
                return lower_lvalue_addr(*u->operand);
            case UnaryOp::Deref: {
                Operand ptr = lower_expr(*u->operand);
                if (expr.resolved_type && expr.resolved_type->is_array()) {
                    return ptr;
                }
                IRType vt = map_type(expr.resolved_type);
                uint32_t dst = cur_fn_->new_vreg();
                Instruction ld;
                ld.op = Opcode::Load;
                ld.type = vt;
                ld.dst_vreg = static_cast<int32_t>(dst);
                ld.operands.push_back(ptr);
                emit(std::move(ld));
                return Operand::vreg(dst, vt);
            }
            case UnaryOp::Pos:
                return coerce_to(lower_expr(*u->operand), u->operand->resolved_type,
                                 expr.resolved_type);
            case UnaryOp::Neg: {
                Operand v = coerce_to(lower_expr(*u->operand), u->operand->resolved_type,
                                      expr.resolved_type);
                IRType rt = map_type(expr.resolved_type);
                return emit_unary(rt == IRType::F64 ? Opcode::FNeg : Opcode::Neg, rt, v);
            }
            case UnaryOp::BitNot: {
                Operand v = coerce_to(lower_expr(*u->operand), u->operand->resolved_type,
                                      expr.resolved_type);
                return emit_unary(Opcode::BitNot, map_type(expr.resolved_type), v);
            }
            case UnaryOp::LogicalNot: {
                Operand b = to_bool(lower_expr(*u->operand));
                return emit_binary(Opcode::ICmpEq, IRType::I1, b, Operand::const_bool(false));
            }
            case UnaryOp::PreInc:
            case UnaryOp::PreDec:
            case UnaryOp::PostInc:
            case UnaryOp::PostDec: {
                Operand addr = lower_lvalue_addr(*u->operand);
                const Type* vt_ast = u->operand->resolved_type->base_type();
                IRType vt = map_type(vt_ast);
                uint32_t old_v = cur_fn_->new_vreg();
                Instruction ld;
                ld.op = Opcode::Load;
                ld.type = vt;
                ld.dst_vreg = static_cast<int32_t>(old_v);
                ld.operands.push_back(addr);
                emit(std::move(ld));
                Operand old_op = Operand::vreg(old_v, vt);

                bool is_inc = (u->op == UnaryOp::PreInc || u->op == UnaryOp::PostInc);
                Operand next_op;
                if (auto* pt = dynamic_cast<const PointerType*>(vt_ast)) {
                    int64_t step = is_inc ? static_cast<int64_t>(pt->pointee()->size_bytes())
                                          : -static_cast<int64_t>(pt->pointee()->size_bytes());
                    next_op = emit_binary(Opcode::PtrAdd, IRType::Ptr, old_op,
                                          Operand::const_int(step, IRType::I64));
                } else if (vt == IRType::F64) {
                    next_op = emit_binary(is_inc ? Opcode::FAdd : Opcode::FSub, IRType::F64, old_op,
                                          Operand::const_float(1.0));
                } else {
                    next_op = emit_binary(is_inc ? Opcode::Add : Opcode::Sub, vt, old_op,
                                          Operand::const_int(1, vt));
                }

                Instruction st;
                st.op = Opcode::Store;
                st.type = IRType::Void;
                st.operands.push_back(addr);
                st.operands.push_back(next_op);
                emit(std::move(st));

                return (u->op == UnaryOp::PreInc || u->op == UnaryOp::PreDec) ? next_op : old_op;
            }
        }
    }
    if (auto* b = dynamic_cast<const BinaryExpr*>(&expr)) {
        if (b->op == BinaryOp::Comma) {
            lower_expr(*b->lhs);
            return lower_expr(*b->rhs);
        }
        if (b->op == BinaryOp::Assign) {
            Operand addr = lower_lvalue_addr(*b->lhs);
            const Type* dst_t = b->lhs->resolved_type->strip_ref();
            Operand rval = coerce_to(lower_expr(*b->rhs), b->rhs->resolved_type, dst_t);
            Instruction st;
            st.op = Opcode::Store;
            st.type = IRType::Void;
            st.operands.push_back(addr);
            st.operands.push_back(rval);
            emit(std::move(st));
            return rval;
        }
        if (b->op >= BinaryOp::AddAssign && b->op <= BinaryOp::ShrAssign) {
            Operand addr = lower_lvalue_addr(*b->lhs);
            const Type* lt_ast = b->lhs->resolved_type->base_type();
            IRType lt = map_type(lt_ast);
            uint32_t lhs_v = cur_fn_->new_vreg();
            Instruction ld;
            ld.op = Opcode::Load;
            ld.type = lt;
            ld.dst_vreg = static_cast<int32_t>(lhs_v);
            ld.operands.push_back(addr);
            emit(std::move(ld));
            Operand lval = Operand::vreg(lhs_v, lt);

            Operand res;
            if (auto* pt = dynamic_cast<const PointerType*>(lt_ast)) {
                Operand rval = lower_expr(*b->rhs);
                res = emit_ptr_offset(lval, rval, b->rhs->resolved_type,
                                      pt->pointee()->size_bytes(),
                                      b->op == BinaryOp::SubAssign);
            } else {
                Operand rval = coerce_to(lower_expr(*b->rhs), b->rhs->resolved_type, lt_ast);
                bool is_uns = lt_ast->is_unsigned();
                bool is_flt = lt_ast->is_floating();
                Opcode opc = Opcode::Add;
                switch (b->op) {
                    case BinaryOp::AddAssign: opc = is_flt ? Opcode::FAdd : Opcode::Add; break;
                    case BinaryOp::SubAssign: opc = is_flt ? Opcode::FSub : Opcode::Sub; break;
                    case BinaryOp::MulAssign: opc = is_flt ? Opcode::FMul : Opcode::Mul; break;
                    case BinaryOp::DivAssign:
                        opc = is_flt ? Opcode::FDiv : (is_uns ? Opcode::UDiv : Opcode::SDiv);
                        break;
                    case BinaryOp::ModAssign: opc = is_uns ? Opcode::URem : Opcode::SRem; break;
                    case BinaryOp::BitAndAssign: opc = Opcode::And; break;
                    case BinaryOp::BitOrAssign: opc = Opcode::Or; break;
                    case BinaryOp::BitXorAssign: opc = Opcode::Xor; break;
                    case BinaryOp::ShlAssign: opc = Opcode::Shl; break;
                    case BinaryOp::ShrAssign: opc = is_uns ? Opcode::LShr : Opcode::AShr; break;
                    default: break;
                }
                res = emit_binary(opc, lt, lval, rval);
            }

            Instruction st;
            st.op = Opcode::Store;
            st.type = IRType::Void;
            st.operands.push_back(addr);
            st.operands.push_back(res);
            emit(std::move(st));
            return res;
        }
        if (b->op == BinaryOp::LogicalAnd || b->op == BinaryOp::LogicalOr) {
            uint32_t tmp_ptr = create_entry_alloca(IRType::I1, 1, 1);
            Operand lhs_b = to_bool(lower_expr(*b->lhs));

            uint32_t rhs_bb =
                cur_fn_->add_block(b->op == BinaryOp::LogicalAnd ? "and.rhs" : "or.rhs");
            uint32_t short_bb =
                cur_fn_->add_block(b->op == BinaryOp::LogicalAnd ? "and.false" : "or.true");
            uint32_t merge_bb =
                cur_fn_->add_block(b->op == BinaryOp::LogicalAnd ? "and.end" : "or.end");

            if (b->op == BinaryOp::LogicalAnd) {
                emit_cond_br(lhs_b, rhs_bb, short_bb);
            } else {
                emit_cond_br(lhs_b, short_bb, rhs_bb);
            }

            cur_bb_ = short_bb;
            {
                Instruction st;
                st.op = Opcode::Store;
                st.type = IRType::Void;
                st.operands.push_back(Operand::vreg(tmp_ptr, IRType::Ptr));
                st.operands.push_back(Operand::const_bool(b->op == BinaryOp::LogicalOr));
                emit(std::move(st));
                emit_br(merge_bb);
            }

            cur_bb_ = rhs_bb;
            {
                Operand rhs_b = to_bool(lower_expr(*b->rhs));
                Instruction st;
                st.op = Opcode::Store;
                st.type = IRType::Void;
                st.operands.push_back(Operand::vreg(tmp_ptr, IRType::Ptr));
                st.operands.push_back(rhs_b);
                emit(std::move(st));
                emit_br(merge_bb);
            }

            cur_bb_ = merge_bb;
            uint32_t res_v = cur_fn_->new_vreg();
            Instruction ld;
            ld.op = Opcode::Load;
            ld.type = IRType::I1;
            ld.dst_vreg = static_cast<int32_t>(res_v);
            ld.operands.push_back(Operand::vreg(tmp_ptr, IRType::Ptr));
            emit(std::move(ld));
            return Operand::vreg(res_v, IRType::I1);
        }

        const Type* lt_ast = b->lhs->resolved_type->strip_ref()->unqualified();
        const Type* rt_ast = b->rhs->resolved_type->strip_ref()->unqualified();
        bool lhs_ptr = lt_ast->is_pointer() || lt_ast->is_array();
        bool rhs_ptr = rt_ast->is_pointer() || rt_ast->is_array();

        // Pointer arithmetic: ptr + int, int + ptr, ptr - int, ptr - ptr
        if (b->op == BinaryOp::Add && (lhs_ptr || rhs_ptr)) {
            const Expr* pexpr = lhs_ptr ? b->lhs.get() : b->rhs.get();
            const Expr* iexpr = lhs_ptr ? b->rhs.get() : b->lhs.get();
            const Type* pt_ast = lhs_ptr ? lt_ast : rt_ast;
            const Type* it_ast = lhs_ptr ? rt_ast : lt_ast;
            uint32_t elem_sz = 1;
            if (auto* pt = dynamic_cast<const PointerType*>(pt_ast)) {
                elem_sz = pt->pointee()->size_bytes();
            } else if (auto* at = dynamic_cast<const ArrayType*>(pt_ast)) {
                elem_sz = at->element_type()->size_bytes();
            }
            return emit_ptr_offset(lower_expr(*pexpr), lower_expr(*iexpr), it_ast, elem_sz, false);
        }
        if (b->op == BinaryOp::Sub && lhs_ptr && !rhs_ptr) {
            uint32_t elem_sz = 1;
            if (auto* pt = dynamic_cast<const PointerType*>(lt_ast)) {
                elem_sz = pt->pointee()->size_bytes();
            } else if (auto* at = dynamic_cast<const ArrayType*>(lt_ast)) {
                elem_sz = at->element_type()->size_bytes();
            }
            return emit_ptr_offset(lower_expr(*b->lhs), lower_expr(*b->rhs), rt_ast, elem_sz, true);
        }
        if (b->op == BinaryOp::Sub && lhs_ptr && rhs_ptr) {
            uint32_t elem_sz = 1;
            if (auto* pt = dynamic_cast<const PointerType*>(lt_ast)) {
                elem_sz = pt->pointee()->size_bytes();
            } else if (auto* at = dynamic_cast<const ArrayType*>(lt_ast)) {
                elem_sz = at->element_type()->size_bytes();
            }
            Operand lp = emit_unary(Opcode::PtrToInt, IRType::I64, lower_expr(*b->lhs));
            Operand rp = emit_unary(Opcode::PtrToInt, IRType::I64, lower_expr(*b->rhs));
            Operand diff = emit_binary(Opcode::Sub, IRType::I64, lp, rp);
            if (elem_sz > 1) {
                return emit_binary(Opcode::SDiv, IRType::I64, diff,
                                   Operand::const_int(static_cast<int64_t>(elem_sz), IRType::I64));
            }
            return diff;
        }

        // Pointer comparisons (including nullptr)
        if (lhs_ptr || rhs_ptr || lt_ast->is_nullptr() || rt_ast->is_nullptr()) {
            Operand lval = lower_expr(*b->lhs);
            Operand rval = lower_expr(*b->rhs);
            Opcode opc = Opcode::ICmpEq;
            switch (b->op) {
                case BinaryOp::Eq: opc = Opcode::ICmpEq; break;
                case BinaryOp::Ne: opc = Opcode::ICmpNe; break;
                case BinaryOp::Lt: opc = Opcode::ICmpULt; break;
                case BinaryOp::Le: opc = Opcode::ICmpULe; break;
                case BinaryOp::Gt: opc = Opcode::ICmpUGt; break;
                case BinaryOp::Ge: opc = Opcode::ICmpUGe; break;
                default: break;
            }
            return emit_binary(opc, IRType::I1, lval, rval);
        }

        // Arithmetic / bitwise / comparisons
        bool is_cmp = (b->op >= BinaryOp::Eq && b->op <= BinaryOp::Ge);
        // Determine common type for operands
        IRType common_ir = map_type(expr.resolved_type);
        bool common_unsigned = expr.resolved_type ? expr.resolved_type->is_unsigned() : false;
        if (is_cmp) {
            // Re-derive common arithmetic type from lhs/rhs
            if (lt_ast->is_floating() || rt_ast->is_floating()) {
                common_ir = IRType::F64;
                common_unsigned = false;
            } else if (lt_ast->size_bytes() == 8 || rt_ast->size_bytes() == 8) {
                common_ir = IRType::I64;
                common_unsigned =
                    (lt_ast->size_bytes() == 8 && lt_ast->is_unsigned()) ||
                    (rt_ast->size_bytes() == 8 && rt_ast->is_unsigned());
            } else {
                common_ir = IRType::I32;
                common_unsigned =
                    (lt_ast->size_bytes() == 4 && lt_ast->is_unsigned()) ||
                    (rt_ast->size_bytes() == 4 && rt_ast->is_unsigned());
            }
        }

        Operand lval = coerce_ir(lower_expr(*b->lhs), lt_ast->is_signed(), common_ir);
        Operand rval = coerce_ir(lower_expr(*b->rhs), rt_ast->is_signed(), common_ir);

        if (common_ir == IRType::F64) {
            switch (b->op) {
                case BinaryOp::Add: return emit_binary(Opcode::FAdd, IRType::F64, lval, rval);
                case BinaryOp::Sub: return emit_binary(Opcode::FSub, IRType::F64, lval, rval);
                case BinaryOp::Mul: return emit_binary(Opcode::FMul, IRType::F64, lval, rval);
                case BinaryOp::Div: return emit_binary(Opcode::FDiv, IRType::F64, lval, rval);
                case BinaryOp::Eq: return emit_binary(Opcode::FCmpEq, IRType::I1, lval, rval);
                case BinaryOp::Ne: return emit_binary(Opcode::FCmpNe, IRType::I1, lval, rval);
                case BinaryOp::Lt: return emit_binary(Opcode::FCmpLt, IRType::I1, lval, rval);
                case BinaryOp::Le: return emit_binary(Opcode::FCmpLe, IRType::I1, lval, rval);
                case BinaryOp::Gt: return emit_binary(Opcode::FCmpGt, IRType::I1, lval, rval);
                case BinaryOp::Ge: return emit_binary(Opcode::FCmpGe, IRType::I1, lval, rval);
                default: break;
            }
        }

        switch (b->op) {
            case BinaryOp::Add: return emit_binary(Opcode::Add, common_ir, lval, rval);
            case BinaryOp::Sub: return emit_binary(Opcode::Sub, common_ir, lval, rval);
            case BinaryOp::Mul: return emit_binary(Opcode::Mul, common_ir, lval, rval);
            case BinaryOp::Div:
                return emit_binary(common_unsigned ? Opcode::UDiv : Opcode::SDiv, common_ir, lval,
                                   rval);
            case BinaryOp::Mod:
                return emit_binary(common_unsigned ? Opcode::URem : Opcode::SRem, common_ir, lval,
                                   rval);
            case BinaryOp::BitAnd: return emit_binary(Opcode::And, common_ir, lval, rval);
            case BinaryOp::BitOr: return emit_binary(Opcode::Or, common_ir, lval, rval);
            case BinaryOp::BitXor: return emit_binary(Opcode::Xor, common_ir, lval, rval);
            case BinaryOp::Shl: return emit_binary(Opcode::Shl, common_ir, lval, rval);
            case BinaryOp::Shr:
                return emit_binary(common_unsigned ? Opcode::LShr : Opcode::AShr, common_ir, lval,
                                   rval);
            case BinaryOp::Eq: return emit_binary(Opcode::ICmpEq, IRType::I1, lval, rval);
            case BinaryOp::Ne: return emit_binary(Opcode::ICmpNe, IRType::I1, lval, rval);
            case BinaryOp::Lt:
                return emit_binary(common_unsigned ? Opcode::ICmpULt : Opcode::ICmpSLt, IRType::I1,
                                   lval, rval);
            case BinaryOp::Le:
                return emit_binary(common_unsigned ? Opcode::ICmpULe : Opcode::ICmpSLe, IRType::I1,
                                   lval, rval);
            case BinaryOp::Gt:
                return emit_binary(common_unsigned ? Opcode::ICmpUGt : Opcode::ICmpSGt, IRType::I1,
                                   lval, rval);
            case BinaryOp::Ge:
                return emit_binary(common_unsigned ? Opcode::ICmpUGe : Opcode::ICmpSGe, IRType::I1,
                                   lval, rval);
            default: break;
        }
    }
    if (auto* t = dynamic_cast<const TernaryExpr*>(&expr)) {
        IRType res_t = map_type(expr.resolved_type);
        uint32_t tmp_ptr = create_entry_alloca(res_t, ir_type_size(res_t), ir_type_size(res_t));
        Operand cond = to_bool(lower_expr(*t->cond));

        uint32_t then_bb = cur_fn_->add_block("tern.then");
        uint32_t else_bb = cur_fn_->add_block("tern.else");
        uint32_t merge_bb = cur_fn_->add_block("tern.end");

        emit_cond_br(cond, then_bb, else_bb);

        cur_bb_ = then_bb;
        {
            Operand tv = coerce_to(lower_expr(*t->then_expr), t->then_expr->resolved_type,
                                   expr.resolved_type);
            Instruction st;
            st.op = Opcode::Store;
            st.type = IRType::Void;
            st.operands.push_back(Operand::vreg(tmp_ptr, IRType::Ptr));
            st.operands.push_back(tv);
            emit(std::move(st));
            emit_br(merge_bb);
        }

        cur_bb_ = else_bb;
        {
            Operand ev = coerce_to(lower_expr(*t->else_expr), t->else_expr->resolved_type,
                                   expr.resolved_type);
            Instruction st;
            st.op = Opcode::Store;
            st.type = IRType::Void;
            st.operands.push_back(Operand::vreg(tmp_ptr, IRType::Ptr));
            st.operands.push_back(ev);
            emit(std::move(st));
            emit_br(merge_bb);
        }

        cur_bb_ = merge_bb;
        uint32_t dst = cur_fn_->new_vreg();
        Instruction ld;
        ld.op = Opcode::Load;
        ld.type = res_t;
        ld.dst_vreg = static_cast<int32_t>(dst);
        ld.operands.push_back(Operand::vreg(tmp_ptr, IRType::Ptr));
        emit(std::move(ld));
        return Operand::vreg(dst, res_t);
    }
    if (auto* c = dynamic_cast<const CallExpr*>(&expr)) {
        const auto* fn_type =
            c->resolved_callee ? dynamic_cast<const FunctionType*>(c->resolved_callee->resolved_type)
                               : nullptr;
        IRType ret_t = map_type(expr.resolved_type);
        Instruction call;
        call.op = Opcode::Call;
        call.type = ret_t;
        call.callee_name = c->resolved_callee ? c->resolved_callee->mangled_name : c->callee_name;
        call.is_variadic = fn_type && fn_type->is_variadic();
        for (size_t i = 0; i < c->args.size(); ++i) {
            if (fn_type && i < fn_type->params().size() && fn_type->params()[i]->is_reference()) {
                Operand addr = lower_lvalue_addr(*c->args[i]);
                if (addr.is_none()) {
                    const Type* elem_t = fn_type->params()[i]->strip_ref()->unqualified();
                    IRType elem_ir = map_type(elem_t);
                    uint32_t tmp = create_entry_alloca(elem_ir, elem_t->size_bytes(),
                                                       elem_t->align_bytes());
                    Operand val = coerce_to(lower_expr(*c->args[i]), c->args[i]->resolved_type,
                                            elem_t);
                    Instruction st_tmp;
                    st_tmp.op = Opcode::Store;
                    st_tmp.type = IRType::Void;
                    st_tmp.operands.push_back(Operand::vreg(tmp, IRType::Ptr));
                    st_tmp.operands.push_back(val);
                    emit(std::move(st_tmp));
                    addr = Operand::vreg(tmp, IRType::Ptr);
                }
                call.operands.push_back(addr);
            } else {
                Operand av = lower_expr(*c->args[i]);
                if (fn_type && i < fn_type->params().size()) {
                    av = coerce_to(av, c->args[i]->resolved_type, fn_type->params()[i]);
                } else if (fn_type && fn_type->is_variadic()) {
                    // C variadic default argument promotion: small ints -> i32
                    if (av.type == IRType::I1 || av.type == IRType::I8 || av.type == IRType::I16) {
                        bool src_signed = c->args[i]->resolved_type
                                              ? c->args[i]->resolved_type->is_signed()
                                              : true;
                        av = coerce_ir(av, src_signed, IRType::I32);
                    }
                }
                call.operands.push_back(av);
            }
        }
        // Fill omitted trailing default arguments
        if (fn_type && c->resolved_callee) {
            for (size_t i = c->args.size(); i < fn_type->params().size(); ++i) {
                const Expr* def_e = c->resolved_callee->params[i].default_value.get();
                if (!def_e) continue;
                if (fn_type->params()[i]->is_reference()) {
                    const Type* elem_t = fn_type->params()[i]->strip_ref()->unqualified();
                    IRType elem_ir = map_type(elem_t);
                    uint32_t tmp = create_entry_alloca(elem_ir, elem_t->size_bytes(),
                                                       elem_t->align_bytes());
                    Operand val = coerce_to(lower_expr(*def_e), def_e->resolved_type, elem_t);
                    Instruction st_tmp;
                    st_tmp.op = Opcode::Store;
                    st_tmp.type = IRType::Void;
                    st_tmp.operands.push_back(Operand::vreg(tmp, IRType::Ptr));
                    st_tmp.operands.push_back(val);
                    emit(std::move(st_tmp));
                    call.operands.push_back(Operand::vreg(tmp, IRType::Ptr));
                } else {
                    Operand dv = coerce_to(lower_expr(*def_e), def_e->resolved_type,
                                           fn_type->params()[i]);
                    call.operands.push_back(dv);
                }
            }
        }
        if (ret_t != IRType::Void) {
            uint32_t dst = cur_fn_->new_vreg();
            call.dst_vreg = static_cast<int32_t>(dst);
            emit(std::move(call));
            return Operand::vreg(dst, ret_t);
        }
        emit(std::move(call));
        return Operand::none();
    }

    return Operand::none();
}

}  // namespace cppc
