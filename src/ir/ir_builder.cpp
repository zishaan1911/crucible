#include "ir/ir_builder.hpp"
#include "sema/symbol_table.hpp"

#include <algorithm>
#include <cstring>

namespace cppc {

namespace {

const FunctionDecl* find_default_ctor(const StructType* st) {
    if (!st) return nullptr;
    for (FunctionDecl* c : st->ctors()) {
        const auto* cft = dynamic_cast<const FunctionType*>(c->resolved_type);
        if (!cft) continue;
        size_t min_p = cft->params().size();
        while (min_p > 0 && c->params[min_p - 1].default_value != nullptr) {
            --min_p;
        }
        if (min_p == 0) return c;
    }
    return nullptr;
}

bool type_is_signed(const Type* t) {
    if (!t) return true;
    const Type* u = t->base_type();
    if (const auto* et = dynamic_cast<const EnumType*>(u)) {
        return et->underlying() ? et->underlying()->is_signed() : true;
    }
    return u->is_signed();
}

}  // namespace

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
        case TypeKind::Enum: {
            auto* et = static_cast<const EnumType*>(u);
            return et->underlying() ? map_type(et->underlying()) : IRType::I32;
        }
        case TypeKind::Pointer:
        case TypeKind::Nullptr:
        case TypeKind::Array:
        case TypeKind::Struct: return IRType::Ptr;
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
            out_bytes.push_back(
                static_cast<uint8_t>((static_cast<uint64_t>(v) >> (b * 8)) & 0xFF));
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
    if (auto* id = dynamic_cast<const IdentifierExpr*>(e)) {
        if (id->resolved_enum_value.has_value()) {
            if (t->is_floating()) append_double(static_cast<double>(*id->resolved_enum_value));
            else append_int(*id->resolved_enum_value);
            return true;
        }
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
                    bool all_zero =
                        std::all_of(bytes.begin(), bytes.end(), [](uint8_t b) { return b == 0; });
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
    const std::vector<std::unique_ptr<StructDecl>>& structs,
    const std::vector<std::unique_ptr<GlobalVarDecl>>& globals,
    const std::vector<std::unique_ptr<FunctionDecl>>& functions,
    const std::vector<std::unique_ptr<NamespaceDecl>>& namespaces, IRModule& mod,
    std::unordered_map<std::string, const FunctionDecl*>& unique_fns,
    std::vector<std::string>& order) {
    for (const auto& gv : globals) {
        build_global(*gv, mod);
    }
    for (const auto& sd : structs) {
        if (!sd->template_params.empty()) continue;
        if (sd->resolved_type && sd->resolved_type->has_vptr() &&
            !sd->resolved_type->vtable_symbol().empty()) {
            const StructType* st = sd->resolved_type;
            bool already = false;
            for (const auto& g : mod.globals) {
                if (g.name == st->vtable_symbol()) {
                    already = true;
                    break;
                }
            }
            if (!already) {
                IRGlobal vt;
                vt.name = st->vtable_symbol();
                vt.size_bytes =
                    std::max<uint32_t>(static_cast<uint32_t>(st->vtable().size() * 8), 8);
                vt.align_bytes = 8;
                vt.is_zero_init = false;
                for (FunctionDecl* vf : st->vtable()) {
                    vt.init_symbols.push_back(vf->is_pure_virtual ? std::string() : vf->mangled_name);
                }
                mod.globals.push_back(std::move(vt));
            }
        }
        for (const auto& m : sd->methods) {
            auto it = unique_fns.find(m->mangled_name);
            if (it == unique_fns.end()) {
                unique_fns.emplace(m->mangled_name, m.get());
                order.push_back(m->mangled_name);
            } else if (m->body && !it->second->body) {
                it->second = m.get();
            }
        }
    }
    for (const auto& fn : functions) {
        if (!fn->template_params.empty()) continue;
        auto it = unique_fns.find(fn->mangled_name);
        if (it == unique_fns.end()) {
            unique_fns.emplace(fn->mangled_name, fn.get());
            order.push_back(fn->mangled_name);
        } else if (fn->body && !it->second->body) {
            it->second = fn.get();
        }
    }
    for (const auto& ns : namespaces) {
        collect_decls(ns->structs, ns->globals, ns->functions, ns->namespaces, mod, unique_fns,
                      order);
    }
}

IRModule IRBuilder::build(const TranslationUnit& tu) {
    IRModule mod;
    cur_mod_ = &mod;
    string_pool_.clear();
    needs_rt_alloc_decls_ = false;

    std::unordered_map<std::string, const FunctionDecl*> unique_fns;
    std::vector<std::string> order;
    collect_decls(tu.structs, tu.globals, tu.functions, tu.namespaces, mod, unique_fns, order);
    std::vector<std::unique_ptr<GlobalVarDecl>> no_globals;
    std::vector<std::unique_ptr<NamespaceDecl>> no_ns;
    collect_decls(tu.instantiated_structs, no_globals, tu.instantiated_functions, no_ns, mod,
                  unique_fns, order);

    for (const auto& name : order) {
        mod.functions.emplace_back();
        cur_fn_ = &mod.functions.back();
        build_function(*unique_fns[name]);
    }
    cur_fn_ = nullptr;

    if (needs_rt_alloc_decls_) {
        if (unique_fns.find("__cppc_new") == unique_fns.end()) {
            IRFunction f;
            f.name = "__cppc_new";
            f.return_type = IRType::Ptr;
            f.is_declaration = true;
            f.is_extern_c = true;
            f.params.push_back(IRParam{"sz", IRType::I64, 0});
            mod.functions.push_back(std::move(f));
        }
        if (unique_fns.find("__cppc_delete") == unique_fns.end()) {
            IRFunction f;
            f.name = "__cppc_delete";
            f.return_type = IRType::Void;
            f.is_declaration = true;
            f.is_extern_c = true;
            f.params.push_back(IRParam{"p", IRType::Ptr, 0});
            mod.functions.push_back(std::move(f));
        }
    }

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

void IRBuilder::emit_memcpy(Operand dst_ptr, Operand src_ptr, uint32_t size_bytes) {
    Instruction inst;
    inst.op = Opcode::Memcpy;
    inst.type = IRType::Void;
    inst.alloc_size = std::max<uint32_t>(size_bytes, 1);
    inst.operands.push_back(dst_ptr);
    inst.operands.push_back(src_ptr);
    emit(std::move(inst));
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
    bool src_signed = type_is_signed(from_t);
    bool dst_unsigned = to_t ? to_t->strip_ref()->is_unsigned() : false;
    if (val.type == IRType::F64 && target != IRType::F64) {
        return emit_unary(dst_unsigned ? Opcode::FPToUI : Opcode::FPToSI, target, val);
    }
    return coerce_ir(val, src_signed, target);
}

Operand IRBuilder::emit_ptr_offset(Operand base_ptr, Operand index, const Type* index_type,
                                   int64_t elem_size, bool negate) {
    Operand idx64 = coerce_ir(index, index_type ? index_type->is_signed() : true, IRType::I64);
    int64_t scale = negate ? -elem_size : elem_size;
    Operand byte_off =
        emit_binary(Opcode::Mul, IRType::I64, idx64, Operand::const_int(scale, IRType::I64));
    return emit_binary(Opcode::PtrAdd, IRType::Ptr, base_ptr, byte_off);
}

void IRBuilder::push_dtor_scope() {
    dtor_scopes_.emplace_back();
}

void IRBuilder::emit_dtors_for_scope(const std::vector<DestructibleVar>& scope) {
    for (auto it = scope.rbegin(); it != scope.rend(); ++it) {
        if (current_block_terminated()) break;
        FunctionDecl* dtor = it->type ? it->type->effective_destructor() : nullptr;
        if (dtor) {
            Instruction call;
            call.op = Opcode::Call;
            call.type = IRType::Void;
            call.callee_name = dtor->mangled_name;
            call.operands.push_back(Operand::vreg(it->ptr_vreg, IRType::Ptr));
            emit(std::move(call));
        }
    }
}

void IRBuilder::emit_dtors_down_to(size_t target_depth) {
    for (size_t d = dtor_scopes_.size(); d > target_depth; --d) {
        emit_dtors_for_scope(dtor_scopes_[d - 1]);
    }
}

void IRBuilder::pop_dtor_scope(bool emit_dtors) {
    if (dtor_scopes_.empty()) return;
    if (emit_dtors && !current_block_terminated()) {
        emit_dtors_for_scope(dtor_scopes_.back());
    }
    dtor_scopes_.pop_back();
}

void IRBuilder::flush_temp_dtors() {
    if (!temp_dtors_.empty()) {
        emit_dtors_for_scope(temp_dtors_);
        temp_dtors_.clear();
    }
}

void IRBuilder::emit_init_vptr(const StructType* st, Operand obj_ptr) {
    if (!st || !st->has_vptr() || st->vtable_symbol().empty()) return;
    uint32_t vt_vreg = cur_fn_->new_vreg();
    Instruction ga;
    ga.op = Opcode::GlobalAddr;
    ga.type = IRType::Ptr;
    ga.dst_vreg = static_cast<int32_t>(vt_vreg);
    ga.symbol_name = st->vtable_symbol();
    emit(std::move(ga));
    Operand slot_ptr =
        (st->vptr_offset() == 0)
            ? obj_ptr
            : emit_binary(Opcode::PtrAdd, IRType::Ptr, obj_ptr,
                          Operand::const_int(static_cast<int64_t>(st->vptr_offset()), IRType::I64));
    Instruction st_i;
    st_i.op = Opcode::Store;
    st_i.type = IRType::Void;
    st_i.operands.push_back(slot_ptr);
    st_i.operands.push_back(Operand::vreg(vt_vreg, IRType::Ptr));
    emit(std::move(st_i));
}

void IRBuilder::emit_default_init_struct(const StructType* st, Operand obj_ptr, bool zero_scalars) {
    if (!st) return;
    if (st->base()) {
        if (const FunctionDecl* base_ctor = find_default_ctor(st->base())) {
            std::vector<std::unique_ptr<Expr>> none;
            lower_ctor_call(base_ctor, st->base(), obj_ptr, none);
        } else {
            emit_default_init_struct(st->base(), obj_ptr, zero_scalars);
        }
    }
    emit_init_vptr(st, obj_ptr);
    for (const auto& fi : st->fields()) {
        Operand fptr =
            (fi.offset == 0)
                ? obj_ptr
                : emit_binary(Opcode::PtrAdd, IRType::Ptr, obj_ptr,
                              Operand::const_int(static_cast<int64_t>(fi.offset), IRType::I64));
        if (auto* sub_st = dynamic_cast<const StructType*>(fi.type->unqualified())) {
            if (const FunctionDecl* sub_ctor = find_default_ctor(sub_st)) {
                std::vector<std::unique_ptr<Expr>> none;
                lower_ctor_call(sub_ctor, sub_st, fptr, none);
            } else {
                emit_default_init_struct(sub_st, fptr, zero_scalars);
            }
        } else if (zero_scalars && fi.type->unqualified()->is_scalar()) {
            IRType ft = map_type(fi.type);
            Instruction st_i;
            st_i.op = Opcode::Store;
            st_i.type = IRType::Void;
            st_i.operands.push_back(fptr);
            st_i.operands.push_back(zero_const(ft));
            emit(std::move(st_i));
        }
    }
}

void IRBuilder::emit_dtor_epilogue() {
    if (!cur_fn_is_dtor_ || !cur_struct_ || this_param_vreg_ < 0 ||
        current_block_terminated()) {
        return;
    }
    Operand this_ptr = Operand::vreg(static_cast<uint32_t>(this_param_vreg_), IRType::Ptr);
    for (auto it = cur_struct_->fields().rbegin(); it != cur_struct_->fields().rend(); ++it) {
        if (auto* fst = dynamic_cast<const StructType*>(it->type->unqualified())) {
            if (FunctionDecl* fdtor = fst->effective_destructor()) {
                Operand fptr =
                    (it->offset == 0)
                        ? this_ptr
                        : emit_binary(Opcode::PtrAdd, IRType::Ptr, this_ptr,
                                      Operand::const_int(static_cast<int64_t>(it->offset),
                                                         IRType::I64));
                Instruction call;
                call.op = Opcode::Call;
                call.type = IRType::Void;
                call.callee_name = fdtor->mangled_name;
                call.operands.push_back(fptr);
                emit(std::move(call));
            }
        }
    }
    if (cur_struct_->base()) {
        if (FunctionDecl* bdtor = cur_struct_->base()->effective_destructor()) {
            Instruction call;
            call.op = Opcode::Call;
            call.type = IRType::Void;
            call.callee_name = bdtor->mangled_name;
            call.operands.push_back(this_ptr);
            emit(std::move(call));
        }
    }
}

Operand IRBuilder::emit_vtable_lookup(const StructType* st, Operand obj_ptr, int32_t slot) {
    Operand vptr_addr =
        (st && st->vptr_offset() != 0)
            ? emit_binary(Opcode::PtrAdd, IRType::Ptr, obj_ptr,
                          Operand::const_int(static_cast<int64_t>(st->vptr_offset()), IRType::I64))
            : obj_ptr;
    uint32_t vt_vreg = cur_fn_->new_vreg();
    Instruction ld_vt;
    ld_vt.op = Opcode::Load;
    ld_vt.type = IRType::Ptr;
    ld_vt.dst_vreg = static_cast<int32_t>(vt_vreg);
    ld_vt.operands.push_back(vptr_addr);
    emit(std::move(ld_vt));
    Operand vt_ptr = Operand::vreg(vt_vreg, IRType::Ptr);

    Operand slot_ptr =
        (slot == 0)
            ? vt_ptr
            : emit_binary(Opcode::PtrAdd, IRType::Ptr, vt_ptr,
                          Operand::const_int(static_cast<int64_t>(slot) * 8, IRType::I64));
    uint32_t fn_vreg = cur_fn_->new_vreg();
    Instruction ld_fn;
    ld_fn.op = Opcode::Load;
    ld_fn.type = IRType::Ptr;
    ld_fn.dst_vreg = static_cast<int32_t>(fn_vreg);
    ld_fn.operands.push_back(slot_ptr);
    emit(std::move(ld_fn));
    return Operand::vreg(fn_vreg, IRType::Ptr);
}

void IRBuilder::build_function(const FunctionDecl& fn_decl) {
    local_allocas_.clear();
    break_stack_.clear();
    continue_stack_.clear();
    dtor_scopes_.clear();
    temp_dtors_.clear();
    sret_param_vreg_ = -1;
    this_param_vreg_ = -1;

    const auto* fn_type = dynamic_cast<const FunctionType*>(fn_decl.resolved_type);
    cur_ret_ast_type_ = fn_type->return_type();
    cur_struct_ = fn_decl.owner_struct;
    cur_fn_is_dtor_ = fn_decl.is_destructor;

    bool has_sret = !fn_decl.is_constructor && !fn_decl.is_destructor &&
                    cur_ret_ast_type_->unqualified()->is_struct();

    cur_fn_->name = fn_decl.mangled_name;
    cur_fn_->return_type = has_sret ? IRType::Void : map_type(cur_ret_ast_type_);
    cur_fn_->is_extern_c = fn_decl.is_extern_c;
    cur_fn_->is_declaration = (fn_decl.body == nullptr);

    if (has_sret) {
        uint32_t sv = cur_fn_->new_vreg();
        sret_param_vreg_ = static_cast<int32_t>(sv);
        cur_fn_->params.push_back(IRParam{"__sret", IRType::Ptr, sv});
    }
    if (fn_decl.is_method && !fn_decl.is_static) {
        uint32_t tv = cur_fn_->new_vreg();
        this_param_vreg_ = static_cast<int32_t>(tv);
        cur_fn_->params.push_back(IRParam{"this", IRType::Ptr, tv});
    }
    size_t regular_param_start = cur_fn_->params.size();
    for (size_t i = 0; i < fn_decl.params.size(); ++i) {
        IRType pt = map_type(fn_type->params()[i]);
        uint32_t pv = cur_fn_->new_vreg();
        cur_fn_->params.push_back(IRParam{fn_decl.params[i].name, pt, pv});
    }

    if (cur_fn_->is_declaration) {
        cur_struct_ = nullptr;
        return;
    }

    cur_bb_ = cur_fn_->add_block("entry");
    push_dtor_scope();

    for (size_t i = 0; i < fn_decl.params.size(); ++i) {
        const auto& p = fn_decl.params[i];
        const Type* pt_ast = fn_type->params()[i];
        IRType pt = cur_fn_->params[regular_param_start + i].type;
        uint32_t pv = cur_fn_->params[regular_param_start + i].vreg_id;

        if (auto* pst = dynamic_cast<const StructType*>(pt_ast->unqualified())) {
            uint32_t copy_ptr = create_entry_alloca(IRType::Ptr, pst->size_bytes(), pst->align_bytes());
            emit_memcpy(Operand::vreg(copy_ptr, IRType::Ptr), Operand::vreg(pv, IRType::Ptr),
                        pst->size_bytes());
            if (p.resolved_symbol) {
                local_allocas_[p.resolved_symbol] = copy_ptr;
            }
            if (pst->effective_destructor()) {
                dtor_scopes_.back().push_back(DestructibleVar{copy_ptr, pst});
            }
        } else {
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
    }

    // Constructor base + vptr + member initialization
    if (fn_decl.is_constructor && cur_struct_ && this_param_vreg_ >= 0) {
        Operand this_ptr = Operand::vreg(static_cast<uint32_t>(this_param_vreg_), IRType::Ptr);
        const MemberInit* base_mi = nullptr;
        std::unordered_map<std::string, const MemberInit*> init_map;
        for (const auto& mi : fn_decl.member_inits) {
            if (mi.is_base_init) base_mi = &mi;
            else init_map[mi.field_name] = &mi;
        }
        if (cur_struct_->base()) {
            if (base_mi && base_mi->resolved_ctor) {
                lower_ctor_call(base_mi->resolved_ctor, cur_struct_->base(), this_ptr,
                                base_mi->args);
            } else if (const FunctionDecl* bctor = find_default_ctor(cur_struct_->base())) {
                std::vector<std::unique_ptr<Expr>> none;
                lower_ctor_call(bctor, cur_struct_->base(), this_ptr, none);
            } else {
                emit_default_init_struct(cur_struct_->base(), this_ptr, false);
            }
        }
        emit_init_vptr(cur_struct_, this_ptr);
        for (const auto& fi : cur_struct_->fields()) {
            Operand fptr =
                (fi.offset == 0)
                    ? this_ptr
                    : emit_binary(Opcode::PtrAdd, IRType::Ptr, this_ptr,
                                  Operand::const_int(static_cast<int64_t>(fi.offset), IRType::I64));
            auto mit = init_map.find(fi.name);
            if (mit != init_map.end()) {
                const MemberInit* mi = mit->second;
                if (auto* sub_st = dynamic_cast<const StructType*>(fi.type->unqualified())) {
                    if (mi->resolved_ctor) {
                        lower_ctor_call(mi->resolved_ctor, sub_st, fptr, mi->args);
                    } else if (mi->args.size() == 1) {
                        lower_struct_expr(*mi->args[0], fptr);
                    } else if (mi->args.empty()) {
                        if (const FunctionDecl* dc = find_default_ctor(sub_st)) {
                            std::vector<std::unique_ptr<Expr>> none;
                            lower_ctor_call(dc, sub_st, fptr, none);
                        } else {
                            emit_default_init_struct(sub_st, fptr, true);
                        }
                    }
                } else if (!mi->args.empty()) {
                    Operand val = coerce_to(lower_expr(*mi->args[0]),
                                            mi->args[0]->resolved_type, fi.type);
                    Instruction st;
                    st.op = Opcode::Store;
                    st.type = IRType::Void;
                    st.operands.push_back(fptr);
                    st.operands.push_back(val);
                    emit(std::move(st));
                } else if (fi.type->unqualified()->is_scalar()) {
                    IRType ft = map_type(fi.type);
                    Instruction st;
                    st.op = Opcode::Store;
                    st.type = IRType::Void;
                    st.operands.push_back(fptr);
                    st.operands.push_back(zero_const(ft));
                    emit(std::move(st));
                }
            } else if (auto* sub_st = dynamic_cast<const StructType*>(fi.type->unqualified())) {
                if (const FunctionDecl* sub_ctor = find_default_ctor(sub_st)) {
                    std::vector<std::unique_ptr<Expr>> none;
                    lower_ctor_call(sub_ctor, sub_st, fptr, none);
                } else {
                    emit_default_init_struct(sub_st, fptr, false);
                }
            }
        }
        flush_temp_dtors();
    }

    if (fn_decl.is_destructor && cur_struct_ && this_param_vreg_ >= 0) {
        Operand this_ptr = Operand::vreg(static_cast<uint32_t>(this_param_vreg_), IRType::Ptr);
        emit_init_vptr(cur_struct_, this_ptr);
    }

    if (fn_decl.body) {
        lower_block(*fn_decl.body, false);
    }

    pop_dtor_scope(true);
    emit_dtor_epilogue();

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

    cur_struct_ = nullptr;
}

void IRBuilder::lower_block(const BlockStmt& block, bool push_scope) {
    if (push_scope) push_dtor_scope();
    for (const auto& s : block.stmts) {
        if (current_block_terminated()) break;
        lower_stmt(*s);
    }
    if (push_scope) pop_dtor_scope(true);
}

void IRBuilder::lower_call_args(const FunctionType* fn_type, const FunctionDecl* callee,
                                const std::vector<std::unique_ptr<Expr>>& args,
                                std::vector<Operand>& out_operands) {
    std::vector<const Expr*> ptrs;
    ptrs.reserve(args.size());
    for (const auto& a : args) ptrs.push_back(a.get());
    lower_call_arg_ptrs(fn_type, callee, ptrs, out_operands);
}

void IRBuilder::lower_call_arg_ptrs(const FunctionType* fn_type, const FunctionDecl* callee,
                                    const std::vector<const Expr*>& args,
                                    std::vector<Operand>& out_operands) {
    for (size_t i = 0; i < args.size(); ++i) {
        if (fn_type && i < fn_type->params().size() && fn_type->params()[i]->is_reference()) {
            Operand addr = lower_lvalue_addr(*args[i]);
            if (addr.is_none()) {
                const Type* elem_t = fn_type->params()[i]->strip_ref()->unqualified();
                if (auto* st = dynamic_cast<const StructType*>(elem_t)) {
                    uint32_t tmp = create_entry_alloca(IRType::Ptr, st->size_bytes(), st->align_bytes());
                    lower_struct_expr(*args[i], Operand::vreg(tmp, IRType::Ptr));
                    addr = Operand::vreg(tmp, IRType::Ptr);
                    if (st->effective_destructor()) temp_dtors_.push_back(DestructibleVar{tmp, st});
                } else {
                    IRType elem_ir = map_type(elem_t);
                    uint32_t tmp =
                        create_entry_alloca(elem_ir, elem_t->size_bytes(), elem_t->align_bytes());
                    Operand val = coerce_to(lower_expr(*args[i]), args[i]->resolved_type, elem_t);
                    Instruction st_tmp;
                    st_tmp.op = Opcode::Store;
                    st_tmp.type = IRType::Void;
                    st_tmp.operands.push_back(Operand::vreg(tmp, IRType::Ptr));
                    st_tmp.operands.push_back(val);
                    emit(std::move(st_tmp));
                    addr = Operand::vreg(tmp, IRType::Ptr);
                }
            }
            out_operands.push_back(addr);
        } else if (fn_type && i < fn_type->params().size() &&
                   fn_type->params()[i]->unqualified()->is_struct()) {
            const auto* st = static_cast<const StructType*>(fn_type->params()[i]->unqualified());
            uint32_t tmp = create_entry_alloca(IRType::Ptr, st->size_bytes(), st->align_bytes());
            lower_struct_expr(*args[i], Operand::vreg(tmp, IRType::Ptr));
            out_operands.push_back(Operand::vreg(tmp, IRType::Ptr));
            if (st->effective_destructor()) {
                temp_dtors_.push_back(DestructibleVar{tmp, st});
            }
        } else {
            Operand av = lower_expr(*args[i]);
            if (fn_type && i < fn_type->params().size()) {
                av = coerce_to(av, args[i]->resolved_type, fn_type->params()[i]);
            } else if (fn_type && fn_type->is_variadic()) {
                if (av.type == IRType::I1 || av.type == IRType::I8 || av.type == IRType::I16) {
                    bool src_signed =
                        args[i]->resolved_type ? args[i]->resolved_type->is_signed() : true;
                    av = coerce_ir(av, src_signed, IRType::I32);
                }
            }
            out_operands.push_back(av);
        }
    }
    if (fn_type && callee) {
        for (size_t i = args.size(); i < fn_type->params().size(); ++i) {
            const Expr* def_e = callee->params[i].default_value.get();
            if (!def_e) continue;
            if (fn_type->params()[i]->is_reference()) {
                const Type* elem_t = fn_type->params()[i]->strip_ref()->unqualified();
                IRType elem_ir = map_type(elem_t);
                uint32_t tmp =
                    create_entry_alloca(elem_ir, elem_t->size_bytes(), elem_t->align_bytes());
                Operand val = coerce_to(lower_expr(*def_e), def_e->resolved_type, elem_t);
                Instruction st_tmp;
                st_tmp.op = Opcode::Store;
                st_tmp.type = IRType::Void;
                st_tmp.operands.push_back(Operand::vreg(tmp, IRType::Ptr));
                st_tmp.operands.push_back(val);
                emit(std::move(st_tmp));
                out_operands.push_back(Operand::vreg(tmp, IRType::Ptr));
            } else {
                out_operands.push_back(
                    coerce_to(lower_expr(*def_e), def_e->resolved_type, fn_type->params()[i]));
            }
        }
    }
}

void IRBuilder::lower_ctor_call(const FunctionDecl* ctor, const StructType* st, Operand this_ptr,
                                const std::vector<std::unique_ptr<Expr>>& args) {
    (void)st;
    if (!ctor) return;
    const auto* fn_type = dynamic_cast<const FunctionType*>(ctor->resolved_type);
    Instruction call;
    call.op = Opcode::Call;
    call.type = IRType::Void;
    call.callee_name = ctor->mangled_name;
    call.operands.push_back(this_ptr);
    lower_call_args(fn_type, ctor, args, call.operands);
    emit(std::move(call));
}

Operand IRBuilder::load_if_scalar_ref(Operand val, const Type* ast_type) {
    if (ast_type && ast_type->is_reference() && !val.is_none()) {
        const Type* pointee = ast_type->strip_ref()->unqualified();
        if (!pointee->is_struct() && !pointee->is_array()) {
            IRType vt = map_type(pointee);
            uint32_t dst = cur_fn_->new_vreg();
            Instruction ld;
            ld.op = Opcode::Load;
            ld.type = vt;
            ld.dst_vreg = static_cast<int32_t>(dst);
            ld.operands.push_back(val);
            emit(std::move(ld));
            return Operand::vreg(dst, vt);
        }
    }
    return val;
}

Operand IRBuilder::lower_call_raw(const CallExpr& c) {
    const auto* fn_type =
        c.resolved_callee ? dynamic_cast<const FunctionType*>(c.resolved_callee->resolved_type)
                          : nullptr;
    IRType ret_t = map_type(c.resolved_type);
    bool is_virt = c.resolved_callee && c.resolved_callee->is_virtual &&
                   c.resolved_callee->vtable_index >= 0 && !c.is_nonvirtual_call &&
                   (c.is_functor_call || c.is_implicit_this_call);
    Instruction call;
    call.type = ret_t;
    call.is_variadic = fn_type && fn_type->is_variadic();
    Operand obj_ptr = Operand::none();
    if (c.is_functor_call) {
        obj_ptr = lower_lvalue_addr(*c.callee);
        if (obj_ptr.is_none()) obj_ptr = lower_expr(*c.callee);
    } else if (c.is_implicit_this_call && this_param_vreg_ >= 0) {
        obj_ptr = Operand::vreg(static_cast<uint32_t>(this_param_vreg_), IRType::Ptr);
    }
    if (is_virt && !obj_ptr.is_none()) {
        call.op = Opcode::CallIndirect;
        const StructType* vowner =
            c.resolved_callee->owner_struct ? c.resolved_callee->owner_struct : cur_struct_;
        call.operands.push_back(
            emit_vtable_lookup(vowner, obj_ptr, c.resolved_callee->vtable_index));
    } else {
        call.op = Opcode::Call;
        call.callee_name = c.resolved_callee ? c.resolved_callee->mangled_name : c.callee_name;
    }
    if (!obj_ptr.is_none()) {
        call.operands.push_back(obj_ptr);
    }
    lower_call_args(fn_type, c.resolved_callee, c.args, call.operands);
    if (ret_t != IRType::Void) {
        uint32_t dst = cur_fn_->new_vreg();
        call.dst_vreg = static_cast<int32_t>(dst);
        emit(std::move(call));
        return Operand::vreg(dst, ret_t);
    }
    emit(std::move(call));
    return Operand::none();
}

Operand IRBuilder::lower_method_call_raw(const MethodCallExpr& mc) {
    const auto* fn_type =
        mc.resolved_method ? dynamic_cast<const FunctionType*>(mc.resolved_method->resolved_type)
                           : nullptr;
    IRType ret_t = map_type(mc.resolved_type);
    bool is_static = mc.resolved_method && mc.resolved_method->is_static;
    Operand obj_ptr = Operand::none();
    if (!is_static) {
        if (mc.is_arrow && mc.resolved_arrow_op) {
            obj_ptr = lower_op_call_raw(mc.resolved_arrow_op, true, mc.object.get(), nullptr);
        } else {
            obj_ptr = mc.is_arrow ? lower_expr(*mc.object) : lower_lvalue_addr(*mc.object);
            if (obj_ptr.is_none()) obj_ptr = lower_expr(*mc.object);
        }
    }
    bool is_virt = !is_static && mc.resolved_method && mc.resolved_method->is_virtual &&
                   mc.resolved_method->vtable_index >= 0 && !mc.is_nonvirtual_call;
    Instruction call;
    call.type = ret_t;
    if (is_virt) {
        call.op = Opcode::CallIndirect;
        call.operands.push_back(emit_vtable_lookup(mc.resolved_method->owner_struct, obj_ptr,
                                                   mc.resolved_method->vtable_index));
    } else {
        call.op = Opcode::Call;
        call.callee_name = mc.resolved_method ? mc.resolved_method->mangled_name : mc.method_name;
    }
    if (!is_static) {
        call.operands.push_back(obj_ptr);
    }
    lower_call_args(fn_type, mc.resolved_method, mc.args, call.operands);
    if (ret_t != IRType::Void) {
        uint32_t dst = cur_fn_->new_vreg();
        call.dst_vreg = static_cast<int32_t>(dst);
        emit(std::move(call));
        return Operand::vreg(dst, ret_t);
    }
    emit(std::move(call));
    return Operand::none();
}

Operand IRBuilder::lower_op_call_raw(const FunctionDecl* op_fn, bool is_member, const Expr* lhs,
                                      const Expr* rhs) {
    const auto* fn_type =
        op_fn ? dynamic_cast<const FunctionType*>(op_fn->resolved_type) : nullptr;
    const Type* ret_ast = fn_type ? fn_type->return_type() : nullptr;
    IRType ret_t = map_type(ret_ast);
    bool is_virt = is_member && op_fn && op_fn->is_virtual && op_fn->vtable_index >= 0;
    Instruction call;
    call.type = ret_t;
    if (is_member) {
        Operand obj_ptr = lower_lvalue_addr(*lhs);
        if (obj_ptr.is_none()) obj_ptr = lower_expr(*lhs);
        if (is_virt) {
            call.op = Opcode::CallIndirect;
            call.operands.push_back(
                emit_vtable_lookup(op_fn->owner_struct, obj_ptr, op_fn->vtable_index));
        } else {
            call.op = Opcode::Call;
            call.callee_name = op_fn ? op_fn->mangled_name : "";
        }
        call.operands.push_back(obj_ptr);
        if (rhs) {
            lower_call_arg_ptrs(fn_type, op_fn, {rhs}, call.operands);
        }
    } else {
        call.op = Opcode::Call;
        call.callee_name = op_fn ? op_fn->mangled_name : "";
        lower_call_arg_ptrs(fn_type, op_fn, {lhs, rhs}, call.operands);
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

void IRBuilder::lower_struct_expr(const Expr& expr, Operand dst_ptr) {
    const auto* st =
        expr.resolved_type ? dynamic_cast<const StructType*>(expr.resolved_type->base_type())
                           : nullptr;
    uint32_t sz = st ? st->size_bytes() : 1;

    if (auto* ce = dynamic_cast<const ConstructExpr*>(&expr)) {
        if (ce->resolved_ctor) {
            lower_ctor_call(ce->resolved_ctor, st, dst_ptr, ce->args);
        } else if (st) {
            emit_default_init_struct(st, dst_ptr, true);
        }
        return;
    }

    if (auto* lam = dynamic_cast<const LambdaExpr*>(&expr)) {
        const StructType* cst = lam->closure_type ? lam->closure_type : st;
        if (!cst) return;
        for (size_t i = 0; i < lam->captures.size() && i < cst->fields().size(); ++i) {
            const auto& cap = lam->captures[i];
            const auto& fi = cst->fields()[i];
            Operand fptr =
                (fi.offset == 0)
                    ? dst_ptr
                    : emit_binary(Opcode::PtrAdd, IRType::Ptr, dst_ptr,
                                  Operand::const_int(static_cast<int64_t>(fi.offset), IRType::I64));
            Operand src_addr = Operand::none();
            if (cap.resolved_outer_sym) {
                auto it = local_allocas_.find(cap.resolved_outer_sym);
                if (it != local_allocas_.end()) {
                    src_addr = Operand::vreg(it->second, IRType::Ptr);
                    if (cap.resolved_outer_sym->type &&
                        cap.resolved_outer_sym->type->is_reference()) {
                        uint32_t dst = cur_fn_->new_vreg();
                        Instruction ld;
                        ld.op = Opcode::Load;
                        ld.type = IRType::Ptr;
                        ld.dst_vreg = static_cast<int32_t>(dst);
                        ld.operands.push_back(src_addr);
                        emit(std::move(ld));
                        src_addr = Operand::vreg(dst, IRType::Ptr);
                    }
                }
            } else if (cap.resolved_outer_field && this_param_vreg_ >= 0) {
                Operand this_ptr =
                    Operand::vreg(static_cast<uint32_t>(this_param_vreg_), IRType::Ptr);
                src_addr =
                    (cap.resolved_outer_field->offset == 0)
                        ? this_ptr
                        : emit_binary(
                              Opcode::PtrAdd, IRType::Ptr, this_ptr,
                              Operand::const_int(static_cast<int64_t>(cap.resolved_outer_field->offset),
                                                 IRType::I64));
                if (cap.resolved_outer_field->type &&
                    cap.resolved_outer_field->type->is_reference()) {
                    uint32_t dst = cur_fn_->new_vreg();
                    Instruction ld;
                    ld.op = Opcode::Load;
                    ld.type = IRType::Ptr;
                    ld.dst_vreg = static_cast<int32_t>(dst);
                    ld.operands.push_back(src_addr);
                    emit(std::move(ld));
                    src_addr = Operand::vreg(dst, IRType::Ptr);
                }
            }
            if (src_addr.is_none()) continue;
            if (cap.by_ref) {
                Instruction st_ref;
                st_ref.op = Opcode::Store;
                st_ref.type = IRType::Void;
                st_ref.operands.push_back(fptr);
                st_ref.operands.push_back(src_addr);
                emit(std::move(st_ref));
            } else if (auto* fst = dynamic_cast<const StructType*>(fi.type->unqualified())) {
                if (cap.copy_ctor) {
                    Instruction call;
                    call.op = Opcode::Call;
                    call.type = IRType::Void;
                    call.callee_name = cap.copy_ctor->mangled_name;
                    call.operands.push_back(fptr);
                    call.operands.push_back(src_addr);
                    emit(std::move(call));
                } else {
                    emit_memcpy(fptr, src_addr, fst->size_bytes());
                }
            } else {
                IRType ft = map_type(fi.type);
                uint32_t ld_r = cur_fn_->new_vreg();
                Instruction ld;
                ld.op = Opcode::Load;
                ld.type = ft;
                ld.dst_vreg = static_cast<int32_t>(ld_r);
                ld.operands.push_back(src_addr);
                emit(std::move(ld));
                Instruction st_v;
                st_v.op = Opcode::Store;
                st_v.type = IRType::Void;
                st_v.operands.push_back(fptr);
                st_v.operands.push_back(Operand::vreg(ld_r, ft));
                emit(std::move(st_v));
            }
        }
        return;
    }

    bool returns_ref = expr.resolved_type && expr.resolved_type->is_reference();

    if (!returns_ref) {
    if (auto* c = dynamic_cast<const CallExpr*>(&expr)) {
        const auto* fn_type =
            c->resolved_callee ? dynamic_cast<const FunctionType*>(c->resolved_callee->resolved_type)
                               : nullptr;
        bool is_virt = c->resolved_callee && c->resolved_callee->is_virtual &&
                       c->resolved_callee->vtable_index >= 0 && !c->is_nonvirtual_call &&
                       (c->is_functor_call || c->is_implicit_this_call);
        Operand obj_ptr = Operand::none();
        if (c->is_functor_call) {
            obj_ptr = lower_lvalue_addr(*c->callee);
            if (obj_ptr.is_none()) obj_ptr = lower_expr(*c->callee);
        } else if (c->is_implicit_this_call && this_param_vreg_ >= 0) {
            obj_ptr = Operand::vreg(static_cast<uint32_t>(this_param_vreg_), IRType::Ptr);
        }
        Instruction call;
        call.type = IRType::Void;
        if (is_virt && !obj_ptr.is_none()) {
            call.op = Opcode::CallIndirect;
            const StructType* vowner =
                c->resolved_callee->owner_struct ? c->resolved_callee->owner_struct : cur_struct_;
            call.operands.push_back(
                emit_vtable_lookup(vowner, obj_ptr, c->resolved_callee->vtable_index));
        } else {
            call.op = Opcode::Call;
            call.callee_name = c->resolved_callee ? c->resolved_callee->mangled_name : c->callee_name;
        }
        call.operands.push_back(dst_ptr);  // sret
        if (!obj_ptr.is_none()) {
            call.operands.push_back(obj_ptr);  // this
        }
        lower_call_args(fn_type, c->resolved_callee, c->args, call.operands);
        emit(std::move(call));
        return;
    }

    if (auto* b = dynamic_cast<const BinaryExpr*>(&expr)) {
        if (b->resolved_operator) {
            const auto* fn_type =
                dynamic_cast<const FunctionType*>(b->resolved_operator->resolved_type);
            bool is_virt = b->is_member_operator && b->resolved_operator->is_virtual &&
                           b->resolved_operator->vtable_index >= 0;
            Instruction call;
            call.type = IRType::Void;
            if (b->is_member_operator) {
                Operand obj_ptr = lower_lvalue_addr(*b->lhs);
                if (obj_ptr.is_none()) obj_ptr = lower_expr(*b->lhs);
                if (is_virt) {
                    call.op = Opcode::CallIndirect;
                    call.operands.push_back(emit_vtable_lookup(
                        b->resolved_operator->owner_struct, obj_ptr,
                        b->resolved_operator->vtable_index));
                } else {
                    call.op = Opcode::Call;
                    call.callee_name = b->resolved_operator->mangled_name;
                }
                call.operands.push_back(dst_ptr);  // sret
                call.operands.push_back(obj_ptr);  // this
                lower_call_arg_ptrs(fn_type, b->resolved_operator, {b->rhs.get()}, call.operands);
            } else {
                call.op = Opcode::Call;
                call.callee_name = b->resolved_operator->mangled_name;
                call.operands.push_back(dst_ptr);  // sret
                lower_call_arg_ptrs(fn_type, b->resolved_operator, {b->lhs.get(), b->rhs.get()},
                                    call.operands);
            }
            emit(std::move(call));
            return;
        }
    }

    if (auto* sub = dynamic_cast<const SubscriptExpr*>(&expr)) {
        if (sub->resolved_operator) {
            const auto* fn_type =
                dynamic_cast<const FunctionType*>(sub->resolved_operator->resolved_type);
            Operand obj_ptr = lower_lvalue_addr(*sub->base);
            if (obj_ptr.is_none()) obj_ptr = lower_expr(*sub->base);
            bool is_virt = sub->is_member_operator && sub->resolved_operator->is_virtual &&
                           sub->resolved_operator->vtable_index >= 0;
            Instruction call;
            call.type = IRType::Void;
            if (is_virt) {
                call.op = Opcode::CallIndirect;
                call.operands.push_back(emit_vtable_lookup(
                    sub->resolved_operator->owner_struct, obj_ptr,
                    sub->resolved_operator->vtable_index));
            } else {
                call.op = Opcode::Call;
                call.callee_name = sub->resolved_operator->mangled_name;
            }
            call.operands.push_back(dst_ptr);  // sret
            call.operands.push_back(obj_ptr);  // this
            lower_call_arg_ptrs(fn_type, sub->resolved_operator, {sub->index.get()}, call.operands);
            emit(std::move(call));
            return;
        }
    }

    if (auto* mc = dynamic_cast<const MethodCallExpr*>(&expr)) {
        const auto* fn_type =
            mc->resolved_method ? dynamic_cast<const FunctionType*>(mc->resolved_method->resolved_type)
                                : nullptr;
        bool is_static = mc->resolved_method && mc->resolved_method->is_static;
        Operand obj_ptr = Operand::none();
        if (!is_static) {
            if (mc->is_arrow && mc->resolved_arrow_op) {
                obj_ptr = lower_op_call_raw(mc->resolved_arrow_op, true, mc->object.get(), nullptr);
            } else {
                obj_ptr =
                    mc->is_arrow ? lower_expr(*mc->object) : lower_lvalue_addr(*mc->object);
                if (obj_ptr.is_none()) obj_ptr = lower_expr(*mc->object);
            }
        }
        bool is_virt = !is_static && mc->resolved_method && mc->resolved_method->is_virtual &&
                       mc->resolved_method->vtable_index >= 0 && !mc->is_nonvirtual_call;
        Instruction call;
        call.type = IRType::Void;
        if (is_virt) {
            call.op = Opcode::CallIndirect;
            call.operands.push_back(emit_vtable_lookup(mc->resolved_method->owner_struct, obj_ptr,
                                                       mc->resolved_method->vtable_index));
        } else {
            call.op = Opcode::Call;
            call.callee_name = mc->resolved_method ? mc->resolved_method->mangled_name : mc->method_name;
        }
        call.operands.push_back(dst_ptr);  // sret
        if (!is_static) {
            call.operands.push_back(obj_ptr);  // this
        }
        lower_call_args(fn_type, mc->resolved_method, mc->args, call.operands);
        emit(std::move(call));
        return;
    }
    }  // !returns_ref

    Operand src = lower_lvalue_addr(expr);
    if (src.is_none()) {
        src = lower_expr(expr);
    }
    if (const auto* st = dynamic_cast<const StructType*>(
            expr.resolved_type ? expr.resolved_type->strip_ref()->unqualified() : nullptr)) {
        bool want_move = expr.resolved_type->is_rvalue_reference();
        FunctionDecl* chosen_ctor = nullptr;
        if (want_move) {
            for (FunctionDecl* c : st->ctors()) {
                auto* ft = dynamic_cast<const FunctionType*>(c->resolved_type);
                if (ft && ft->params().size() == 1 && ft->params()[0]->is_rvalue_reference() &&
                    ft->params()[0]->base_type() == st) {
                    chosen_ctor = c;
                    break;
                }
            }
        }
        if (!chosen_ctor) {
            for (FunctionDecl* c : st->ctors()) {
                auto* ft = dynamic_cast<const FunctionType*>(c->resolved_type);
                if (ft && ft->params().size() == 1 && ft->params()[0]->is_lvalue_reference() &&
                    ft->params()[0]->base_type() == st) {
                    chosen_ctor = c;
                    break;
                }
            }
        }
        if (chosen_ctor) {
            Instruction call;
            call.op = Opcode::Call;
            call.type = IRType::Void;
            call.callee_name = chosen_ctor->mangled_name;
            call.operands.push_back(dst_ptr);
            call.operands.push_back(src);
            emit(std::move(call));
            return;
        }
    }
    emit_memcpy(dst_ptr, src, sz);
}

void IRBuilder::lower_stmt(const Stmt& stmt) {
    if (current_block_terminated()) return;

    if (auto* b = dynamic_cast<const BlockStmt*>(&stmt)) {
        lower_block(*b, true);
        return;
    }
    if (dynamic_cast<const TypeAliasStmt*>(&stmt) ||
        dynamic_cast<const UsingNamespaceStmt*>(&stmt)) {
        return;
    }
    if (auto* v = dynamic_cast<const VarDeclStmt*>(&stmt)) {
        for (const auto& item : v->items) {
            if (!item.resolved_symbol) continue;
            const Type* var_t = item.resolved_symbol->type;

            if (item.is_static && !item.static_mangled_name.empty()) {
                const Type* vt = var_t->unqualified();
                IRGlobal ig;
                ig.name = item.static_mangled_name;
                ig.size_bytes = std::max<uint32_t>(vt->size_bytes(), 1);
                ig.align_bytes = std::max<uint32_t>(vt->align_bytes(), 1);
                ig.is_zero_init = true;

                bool const_done = false;
                if (!item.init && !item.resolved_ctor && !vt->is_struct()) {
                    const_done = true;
                } else if (item.init && !vt->is_struct() && !vt->is_array() && !vt->is_reference()) {
                    const Expr* init_e = item.init.get();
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
                        const_done = true;
                    }
                }
                cur_mod_->globals.push_back(std::move(ig));
                if (const_done) {
                    continue;
                }

                // Runtime once-initialization guarded by a hidden i8 flag
                IRGlobal guard_g;
                guard_g.name = item.static_guard_name;
                guard_g.size_bytes = 1;
                guard_g.align_bytes = 1;
                guard_g.is_zero_init = true;
                cur_mod_->globals.push_back(std::move(guard_g));

                uint32_t gptr_v = cur_fn_->new_vreg();
                Instruction ga_guard;
                ga_guard.op = Opcode::GlobalAddr;
                ga_guard.type = IRType::Ptr;
                ga_guard.dst_vreg = static_cast<int32_t>(gptr_v);
                ga_guard.symbol_name = item.static_guard_name;
                emit(std::move(ga_guard));
                Operand guard_ptr = Operand::vreg(gptr_v, IRType::Ptr);

                uint32_t gval_v = cur_fn_->new_vreg();
                Instruction ld_guard;
                ld_guard.op = Opcode::Load;
                ld_guard.type = IRType::I8;
                ld_guard.dst_vreg = static_cast<int32_t>(gval_v);
                ld_guard.operands.push_back(guard_ptr);
                emit(std::move(ld_guard));

                Operand is_inited =
                    emit_binary(Opcode::ICmpNe, IRType::I1, Operand::vreg(gval_v, IRType::I8),
                                Operand::const_int(0, IRType::I8));
                uint32_t init_bb = cur_fn_->add_block("static.init");
                uint32_t done_bb = cur_fn_->add_block("static.done");
                emit_cond_br(is_inited, done_bb, init_bb);

                cur_bb_ = init_bb;
                uint32_t vptr_v = cur_fn_->new_vreg();
                Instruction ga_var;
                ga_var.op = Opcode::GlobalAddr;
                ga_var.type = IRType::Ptr;
                ga_var.dst_vreg = static_cast<int32_t>(vptr_v);
                ga_var.symbol_name = item.static_mangled_name;
                emit(std::move(ga_var));
                Operand dst = Operand::vreg(vptr_v, IRType::Ptr);

                if (auto* st = dynamic_cast<const StructType*>(vt)) {
                    if (item.resolved_ctor) {
                        if (item.is_direct_init) {
                            lower_ctor_call(item.resolved_ctor, st, dst, item.ctor_args);
                        } else if (auto* ilist = dynamic_cast<const InitListExpr*>(item.init.get())) {
                            lower_ctor_call(item.resolved_ctor, st, dst, ilist->elements);
                        } else if (item.init) {
                            const auto* ft =
                                dynamic_cast<const FunctionType*>(item.resolved_ctor->resolved_type);
                            Instruction call;
                            call.op = Opcode::Call;
                            call.type = IRType::Void;
                            call.callee_name = item.resolved_ctor->mangled_name;
                            call.operands.push_back(dst);
                            std::vector<const Expr*> one{item.init.get()};
                            lower_call_arg_ptrs(ft, item.resolved_ctor, one, call.operands);
                            emit(std::move(call));
                        } else {
                            std::vector<std::unique_ptr<Expr>> none;
                            lower_ctor_call(item.resolved_ctor, st, dst, none);
                        }
                    } else if (item.init) {
                        lower_struct_expr(*item.init, dst);
                        if (st->has_vptr()) emit_init_vptr(st, dst);
                    } else {
                        emit_default_init_struct(st, dst, false);
                    }
                } else if (item.init) {
                    const Expr* init_e = item.init.get();
                    if (auto* ilist = dynamic_cast<const InitListExpr*>(init_e)) {
                        if (!ilist->elements.empty()) init_e = ilist->elements[0].get();
                    }
                    Operand val = coerce_to(lower_expr(*init_e), init_e->resolved_type, var_t);
                    Instruction st_i;
                    st_i.op = Opcode::Store;
                    st_i.type = IRType::Void;
                    st_i.operands.push_back(dst);
                    st_i.operands.push_back(val);
                    emit(std::move(st_i));
                }
                flush_temp_dtors();
                Instruction st_guard;
                st_guard.op = Opcode::Store;
                st_guard.type = IRType::Void;
                st_guard.operands.push_back(guard_ptr);
                st_guard.operands.push_back(Operand::const_int(1, IRType::I8));
                emit(std::move(st_guard));
                emit_br(done_bb);

                cur_bb_ = done_bb;
                continue;
            }

            if (auto* ref = dynamic_cast<const ReferenceType*>(var_t)) {
                uint32_t ptr = create_entry_alloca(IRType::Ptr, 8, 8);
                local_allocas_[item.resolved_symbol] = ptr;
                if (item.init) {
                    Operand addr = lower_lvalue_addr(*item.init);
                    if (addr.is_none()) {
                        const Type* elem_t = ref->pointee()->unqualified();
                        if (auto* st = dynamic_cast<const StructType*>(elem_t)) {
                            uint32_t tmp = create_entry_alloca(IRType::Ptr, st->size_bytes(),
                                                               st->align_bytes());
                            lower_struct_expr(*item.init, Operand::vreg(tmp, IRType::Ptr));
                            addr = Operand::vreg(tmp, IRType::Ptr);
                            if (st->destructor() && !dtor_scopes_.empty()) {
                                dtor_scopes_.back().push_back(DestructibleVar{tmp, st});
                            }
                        } else {
                            IRType elem_ir = map_type(elem_t);
                            uint32_t tmp = create_entry_alloca(elem_ir, elem_t->size_bytes(),
                                                               elem_t->align_bytes());
                            Operand val =
                                coerce_to(lower_expr(*item.init), item.init->resolved_type, elem_t);
                            Instruction st_tmp;
                            st_tmp.op = Opcode::Store;
                            st_tmp.type = IRType::Void;
                            st_tmp.operands.push_back(Operand::vreg(tmp, IRType::Ptr));
                            st_tmp.operands.push_back(val);
                            emit(std::move(st_tmp));
                            addr = Operand::vreg(tmp, IRType::Ptr);
                        }
                    }
                    Instruction st;
                    st.op = Opcode::Store;
                    st.type = IRType::Void;
                    st.operands.push_back(Operand::vreg(ptr, IRType::Ptr));
                    st.operands.push_back(addr);
                    emit(std::move(st));
                }
                flush_temp_dtors();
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
                        Operand dst_ptr =
                            (idx == 0)
                                ? Operand::vreg(arr_ptr, IRType::Ptr)
                                : emit_binary(
                                      Opcode::PtrAdd, IRType::Ptr,
                                      Operand::vreg(arr_ptr, IRType::Ptr),
                                      Operand::const_int(static_cast<int64_t>(idx * elem_sz),
                                                         IRType::I64));
                        if (elem_t->unqualified()->is_struct()) {
                            if (idx < ilist->elements.size()) {
                                lower_struct_expr(*ilist->elements[idx], dst_ptr);
                            }
                        } else {
                            Operand val =
                                (idx < ilist->elements.size())
                                    ? coerce_to(lower_expr(*ilist->elements[idx]),
                                                ilist->elements[idx]->resolved_type, elem_t)
                                    : zero_const(elem_ir);
                            Instruction st;
                            st.op = Opcode::Store;
                            st.type = IRType::Void;
                            st.operands.push_back(dst_ptr);
                            st.operands.push_back(val);
                            emit(std::move(st));
                        }
                    }
                }
                flush_temp_dtors();
                continue;
            }

            if (auto* st = dynamic_cast<const StructType*>(var_t->unqualified())) {
                uint32_t obj_ptr =
                    create_entry_alloca(IRType::Ptr, st->size_bytes(), st->align_bytes());
                local_allocas_[item.resolved_symbol] = obj_ptr;
                Operand dst = Operand::vreg(obj_ptr, IRType::Ptr);

                if (item.resolved_ctor) {
                    if (item.is_direct_init) {
                        lower_ctor_call(item.resolved_ctor, st, dst, item.ctor_args);
                    } else if (auto* ilist = dynamic_cast<const InitListExpr*>(item.init.get())) {
                        lower_ctor_call(item.resolved_ctor, st, dst, ilist->elements);
                    } else if (item.init) {
                        const auto* ft =
                            dynamic_cast<const FunctionType*>(item.resolved_ctor->resolved_type);
                        Instruction call;
                        call.op = Opcode::Call;
                        call.type = IRType::Void;
                        call.callee_name = item.resolved_ctor->mangled_name;
                        call.operands.push_back(dst);
                        std::vector<const Expr*> one{item.init.get()};
                        lower_call_arg_ptrs(ft, item.resolved_ctor, one, call.operands);
                        emit(std::move(call));
                    } else {
                        std::vector<std::unique_ptr<Expr>> none;
                        lower_ctor_call(item.resolved_ctor, st, dst, none);
                    }
                } else if (item.is_direct_init && item.ctor_args.size() == 1) {
                    lower_struct_expr(*item.ctor_args[0], dst);
                    if (st->has_vptr()) emit_init_vptr(st, dst);
                } else if (auto* ilist = dynamic_cast<const InitListExpr*>(item.init.get())) {
                    if (st->has_vptr()) emit_init_vptr(st, dst);
                    // Aggregate initialization of fields
                    for (size_t k = 0; k < st->fields().size(); ++k) {
                        const auto& fi = st->fields()[k];
                        Operand fptr =
                            (fi.offset == 0)
                                ? dst
                                : emit_binary(
                                      Opcode::PtrAdd, IRType::Ptr, dst,
                                      Operand::const_int(static_cast<int64_t>(fi.offset),
                                                         IRType::I64));
                        if (fi.type->unqualified()->is_struct()) {
                            if (k < ilist->elements.size()) {
                                lower_struct_expr(*ilist->elements[k], fptr);
                            }
                        } else {
                            Operand val =
                                (k < ilist->elements.size())
                                    ? coerce_to(lower_expr(*ilist->elements[k]),
                                                ilist->elements[k]->resolved_type, fi.type)
                                    : zero_const(map_type(fi.type));
                            Instruction st_i;
                            st_i.op = Opcode::Store;
                            st_i.type = IRType::Void;
                            st_i.operands.push_back(fptr);
                            st_i.operands.push_back(val);
                            emit(std::move(st_i));
                        }
                    }
                } else if (item.init) {
                    lower_struct_expr(*item.init, dst);
                    if (st->has_vptr()) emit_init_vptr(st, dst);
                } else {
                    emit_default_init_struct(st, dst, false);
                }

                if (st->effective_destructor() && !dtor_scopes_.empty()) {
                    dtor_scopes_.back().push_back(DestructibleVar{obj_ptr, st});
                }
                flush_temp_dtors();
                continue;
            }

            IRType vt = map_type(var_t);
            uint32_t ptr =
                create_entry_alloca(vt, var_t->size_bytes(), var_t->align_bytes());
            local_allocas_[item.resolved_symbol] = ptr;
            if (item.is_direct_init && !item.ctor_args.empty()) {
                Operand val = coerce_to(lower_expr(*item.ctor_args[0]),
                                        item.ctor_args[0]->resolved_type, var_t);
                Instruction st;
                st.op = Opcode::Store;
                st.type = IRType::Void;
                st.operands.push_back(Operand::vreg(ptr, IRType::Ptr));
                st.operands.push_back(val);
                emit(std::move(st));
            } else if (item.init) {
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
            flush_temp_dtors();
        }
        return;
    }
    if (auto* e = dynamic_cast<const ExprStmt*>(&stmt)) {
        if (e->expr) {
            lower_expr(*e->expr);
            flush_temp_dtors();
        }
        return;
    }
    if (auto* i = dynamic_cast<const IfStmt*>(&stmt)) {
        Operand cond = to_bool(lower_expr(*i->cond));
        flush_temp_dtors();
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
        flush_temp_dtors();
        emit_cond_br(cond, body_bb, end_bb);

        size_t loop_depth = dtor_scopes_.size();
        break_stack_.push_back(BranchTarget{end_bb, loop_depth});
        continue_stack_.push_back(BranchTarget{cond_bb, loop_depth});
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
        size_t loop_depth = dtor_scopes_.size();
        break_stack_.push_back(BranchTarget{end_bb, loop_depth});
        continue_stack_.push_back(BranchTarget{cond_bb, loop_depth});
        cur_bb_ = body_bb;
        lower_stmt(*dw->body);
        if (!current_block_terminated()) emit_br(cond_bb);
        continue_stack_.pop_back();
        break_stack_.pop_back();

        cur_bb_ = cond_bb;
        Operand cond = to_bool(lower_expr(*dw->cond));
        flush_temp_dtors();
        emit_cond_br(cond, body_bb, end_bb);

        cur_bb_ = end_bb;
        return;
    }
    if (auto* f = dynamic_cast<const ForStmt*>(&stmt)) {
        push_dtor_scope();
        if (f->init) lower_stmt(*f->init);
        uint32_t cond_bb = cur_fn_->add_block("for.cond");
        uint32_t body_bb = cur_fn_->add_block("for.body");
        uint32_t step_bb = cur_fn_->add_block("for.step");
        uint32_t end_bb = cur_fn_->add_block("for.end");

        emit_br(cond_bb);
        cur_bb_ = cond_bb;
        if (f->cond) {
            Operand cond = to_bool(lower_expr(*f->cond));
            flush_temp_dtors();
            emit_cond_br(cond, body_bb, end_bb);
        } else {
            emit_br(body_bb);
        }

        size_t loop_depth = dtor_scopes_.size();
        break_stack_.push_back(BranchTarget{end_bb, loop_depth});
        continue_stack_.push_back(BranchTarget{step_bb, loop_depth});
        cur_bb_ = body_bb;
        lower_stmt(*f->body);
        if (!current_block_terminated()) emit_br(step_bb);
        continue_stack_.pop_back();
        break_stack_.pop_back();

        cur_bb_ = step_bb;
        if (f->step) {
            lower_expr(*f->step);
            flush_temp_dtors();
        }
        emit_br(cond_bb);

        cur_bb_ = end_bb;
        pop_dtor_scope(true);
        return;
    }
    if (auto* rf = dynamic_cast<const RangeForStmt*>(&stmt)) {
        push_dtor_scope();
        size_t loop_depth = dtor_scopes_.size();

        Operand beg_ptr = Operand::none();
        Operand end_ptr = Operand::none();
        uint32_t elem_sz =
            rf->elem_type ? std::max<uint32_t>(rf->elem_type->size_bytes(), 1) : 1;

        if (rf->is_array_range) {
            Operand arr_addr = lower_lvalue_addr(*rf->range_expr);
            if (arr_addr.is_none()) arr_addr = lower_expr(*rf->range_expr);
            beg_ptr = arr_addr;
            end_ptr = emit_binary(
                Opcode::PtrAdd, IRType::Ptr, arr_addr,
                Operand::const_int(static_cast<int64_t>(rf->array_count * elem_sz), IRType::I64));
        } else if (rf->begin_method && rf->end_method) {
            Operand obj_addr = lower_lvalue_addr(*rf->range_expr);
            if (obj_addr.is_none()) {
                if (auto* rst = dynamic_cast<const StructType*>(
                        rf->resolved_range_type->strip_ref()->unqualified())) {
                    uint32_t tmp =
                        create_entry_alloca(IRType::Ptr, rst->size_bytes(), rst->align_bytes());
                    obj_addr = Operand::vreg(tmp, IRType::Ptr);
                    lower_struct_expr(*rf->range_expr, obj_addr);
                    if (rst->effective_destructor() && !dtor_scopes_.empty()) {
                        dtor_scopes_.back().push_back(DestructibleVar{tmp, rst});
                    }
                } else {
                    obj_addr = lower_expr(*rf->range_expr);
                }
            }
            Instruction cb;
            cb.op = Opcode::Call;
            cb.type = IRType::Ptr;
            uint32_t bv = cur_fn_->new_vreg();
            cb.dst_vreg = static_cast<int32_t>(bv);
            cb.callee_name = rf->begin_method->mangled_name;
            cb.operands.push_back(obj_addr);
            emit(std::move(cb));
            beg_ptr = Operand::vreg(bv, IRType::Ptr);

            Instruction ce;
            ce.op = Opcode::Call;
            ce.type = IRType::Ptr;
            uint32_t ev = cur_fn_->new_vreg();
            ce.dst_vreg = static_cast<int32_t>(ev);
            ce.callee_name = rf->end_method->mangled_name;
            ce.operands.push_back(obj_addr);
            emit(std::move(ce));
            end_ptr = Operand::vreg(ev, IRType::Ptr);
        }
        flush_temp_dtors();

        uint32_t cur_alloca = create_entry_alloca(IRType::Ptr, 8, 8);
        Instruction st_beg;
        st_beg.op = Opcode::Store;
        st_beg.type = IRType::Void;
        st_beg.operands.push_back(Operand::vreg(cur_alloca, IRType::Ptr));
        st_beg.operands.push_back(beg_ptr);
        emit(std::move(st_beg));

        uint32_t end_alloca = create_entry_alloca(IRType::Ptr, 8, 8);
        Instruction st_end;
        st_end.op = Opcode::Store;
        st_end.type = IRType::Void;
        st_end.operands.push_back(Operand::vreg(end_alloca, IRType::Ptr));
        st_end.operands.push_back(end_ptr);
        emit(std::move(st_end));

        uint32_t cond_bb = cur_fn_->add_block("rfor.cond");
        uint32_t body_bb = cur_fn_->add_block("rfor.body");
        uint32_t step_bb = cur_fn_->add_block("rfor.step");
        uint32_t end_bb = cur_fn_->add_block("rfor.end");
        emit_br(cond_bb);

        cur_bb_ = cond_bb;
        uint32_t cur_v = cur_fn_->new_vreg();
        Instruction ld_c;
        ld_c.op = Opcode::Load;
        ld_c.type = IRType::Ptr;
        ld_c.dst_vreg = static_cast<int32_t>(cur_v);
        ld_c.operands.push_back(Operand::vreg(cur_alloca, IRType::Ptr));
        emit(std::move(ld_c));

        uint32_t end_v = cur_fn_->new_vreg();
        Instruction ld_e;
        ld_e.op = Opcode::Load;
        ld_e.type = IRType::Ptr;
        ld_e.dst_vreg = static_cast<int32_t>(end_v);
        ld_e.operands.push_back(Operand::vreg(end_alloca, IRType::Ptr));
        emit(std::move(ld_e));

        Operand has_more = emit_binary(Opcode::ICmpNe, IRType::I1, Operand::vreg(cur_v, IRType::Ptr),
                                       Operand::vreg(end_v, IRType::Ptr));
        emit_cond_br(has_more, body_bb, end_bb);

        cur_bb_ = body_bb;
        push_dtor_scope();
        if (rf->resolved_var && rf->resolved_var_type) {
            Operand elem_ptr = Operand::vreg(cur_v, IRType::Ptr);
            if (rf->resolved_var_type->is_reference()) {
                uint32_t va = create_entry_alloca(IRType::Ptr, 8, 8);
                local_allocas_[rf->resolved_var] = va;
                Instruction st_ref;
                st_ref.op = Opcode::Store;
                st_ref.type = IRType::Void;
                st_ref.operands.push_back(Operand::vreg(va, IRType::Ptr));
                st_ref.operands.push_back(elem_ptr);
                emit(std::move(st_ref));
            } else if (auto* est =
                           dynamic_cast<const StructType*>(rf->resolved_var_type->unqualified())) {
                uint32_t va =
                    create_entry_alloca(IRType::Ptr, est->size_bytes(), est->align_bytes());
                local_allocas_[rf->resolved_var] = va;
                Operand var_ptr = Operand::vreg(va, IRType::Ptr);
                if (rf->elem_copy_ctor) {
                    Instruction cc;
                    cc.op = Opcode::Call;
                    cc.type = IRType::Void;
                    cc.callee_name = rf->elem_copy_ctor->mangled_name;
                    cc.operands.push_back(var_ptr);
                    cc.operands.push_back(elem_ptr);
                    emit(std::move(cc));
                } else {
                    emit_memcpy(var_ptr, elem_ptr, est->size_bytes());
                }
                if (est->effective_destructor() && !dtor_scopes_.empty()) {
                    dtor_scopes_.back().push_back(DestructibleVar{va, est});
                }
            } else {
                IRType vt = map_type(rf->resolved_var_type);
                uint32_t va = create_entry_alloca(vt, rf->resolved_var_type->size_bytes(),
                                                  rf->resolved_var_type->align_bytes());
                local_allocas_[rf->resolved_var] = va;
                IRType et_ir = map_type(rf->elem_type);
                uint32_t ev_r = cur_fn_->new_vreg();
                Instruction ld_val;
                ld_val.op = Opcode::Load;
                ld_val.type = et_ir;
                ld_val.dst_vreg = static_cast<int32_t>(ev_r);
                ld_val.operands.push_back(elem_ptr);
                emit(std::move(ld_val));
                Operand coerced =
                    coerce_to(Operand::vreg(ev_r, et_ir), rf->elem_type, rf->resolved_var_type);
                Instruction st_v;
                st_v.op = Opcode::Store;
                st_v.type = IRType::Void;
                st_v.operands.push_back(Operand::vreg(va, IRType::Ptr));
                st_v.operands.push_back(coerced);
                emit(std::move(st_v));
            }
        }

        break_stack_.push_back(BranchTarget{end_bb, loop_depth});
        continue_stack_.push_back(BranchTarget{step_bb, loop_depth});
        lower_stmt(*rf->body);
        if (!current_block_terminated()) {
            pop_dtor_scope(true);
            if (!current_block_terminated()) emit_br(step_bb);
        } else {
            dtor_scopes_.pop_back();
        }
        continue_stack_.pop_back();
        break_stack_.pop_back();

        cur_bb_ = step_bb;
        uint32_t cur_s = cur_fn_->new_vreg();
        Instruction ld_s;
        ld_s.op = Opcode::Load;
        ld_s.type = IRType::Ptr;
        ld_s.dst_vreg = static_cast<int32_t>(cur_s);
        ld_s.operands.push_back(Operand::vreg(cur_alloca, IRType::Ptr));
        emit(std::move(ld_s));
        Operand next_ptr =
            emit_binary(Opcode::PtrAdd, IRType::Ptr, Operand::vreg(cur_s, IRType::Ptr),
                        Operand::const_int(static_cast<int64_t>(elem_sz), IRType::I64));
        Instruction st_n;
        st_n.op = Opcode::Store;
        st_n.type = IRType::Void;
        st_n.operands.push_back(Operand::vreg(cur_alloca, IRType::Ptr));
        st_n.operands.push_back(next_ptr);
        emit(std::move(st_n));
        emit_br(cond_bb);

        cur_bb_ = end_bb;
        pop_dtor_scope(true);
        return;
    }
    if (auto* sw = dynamic_cast<const SwitchStmt*>(&stmt)) {
        Operand cond_raw = lower_expr(*sw->cond);
        flush_temp_dtors();
        Operand cond_val =
            coerce_ir(cond_raw, type_is_signed(sw->cond->resolved_type), IRType::I64);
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

        push_dtor_scope();
        size_t sw_depth = dtor_scopes_.size();
        break_stack_.push_back(BranchTarget{end_bb, sw_depth});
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
        pop_dtor_scope(true);
        return;
    }
    if (dynamic_cast<const BreakStmt*>(&stmt)) {
        if (!break_stack_.empty()) {
            emit_dtors_down_to(break_stack_.back().dtor_scope_depth);
            emit_br(break_stack_.back().bb);
        }
        return;
    }
    if (dynamic_cast<const ContinueStmt*>(&stmt)) {
        if (!continue_stack_.empty()) {
            emit_dtors_down_to(continue_stack_.back().dtor_scope_depth);
            emit_br(continue_stack_.back().bb);
        }
        return;
    }
    if (auto* r = dynamic_cast<const ReturnStmt*>(&stmt)) {
        if (sret_param_vreg_ >= 0 && r->value) {
            lower_struct_expr(*r->value,
                              Operand::vreg(static_cast<uint32_t>(sret_param_vreg_), IRType::Ptr));
            flush_temp_dtors();
            emit_dtors_down_to(0);
            emit_dtor_epilogue();
            Instruction ret;
            ret.op = Opcode::Ret;
            ret.type = IRType::Void;
            emit(std::move(ret));
            return;
        }
        Operand ret_val = Operand::none();
        if (r->value && cur_fn_->return_type != IRType::Void) {
            if (cur_ret_ast_type_ && cur_ret_ast_type_->is_reference()) {
                ret_val = lower_lvalue_addr(*r->value);
            } else {
                ret_val = coerce_to(lower_expr(*r->value), r->value->resolved_type,
                                    cur_ret_ast_type_);
            }
        }
        flush_temp_dtors();
        emit_dtors_down_to(0);
        emit_dtor_epilogue();
        Instruction ret;
        ret.op = Opcode::Ret;
        ret.type = IRType::Void;
        if (!ret_val.is_none()) {
            ret.operands.push_back(ret_val);
        }
        emit(std::move(ret));
        return;
    }
}

Operand IRBuilder::lower_lvalue_addr(const Expr& expr) {
    if (auto* id = dynamic_cast<const IdentifierExpr*>(&expr)) {
        if (id->resolved_member_field && this_param_vreg_ >= 0) {
            Operand this_ptr = Operand::vreg(static_cast<uint32_t>(this_param_vreg_), IRType::Ptr);
            Operand fptr =
                (id->resolved_member_field->offset == 0)
                    ? this_ptr
                    : emit_binary(
                          Opcode::PtrAdd, IRType::Ptr, this_ptr,
                          Operand::const_int(
                              static_cast<int64_t>(id->resolved_member_field->offset), IRType::I64));
            if (id->resolved_member_field->type &&
                id->resolved_member_field->type->is_reference()) {
                uint32_t dst = cur_fn_->new_vreg();
                Instruction ld;
                ld.op = Opcode::Load;
                ld.type = IRType::Ptr;
                ld.dst_vreg = static_cast<int32_t>(dst);
                ld.operands.push_back(fptr);
                emit(std::move(ld));
                return Operand::vreg(dst, IRType::Ptr);
            }
            return fptr;
        }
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
    if (auto* ma = dynamic_cast<const MemberAccessExpr*>(&expr)) {
        Operand obj_ptr = Operand::none();
        if (ma->is_arrow && ma->resolved_arrow_op) {
            obj_ptr = lower_op_call_raw(ma->resolved_arrow_op, true, ma->object.get(), nullptr);
        } else {
            obj_ptr = ma->is_arrow ? lower_expr(*ma->object) : lower_lvalue_addr(*ma->object);
            if (obj_ptr.is_none()) {
                obj_ptr = lower_expr(*ma->object);
            }
        }
        Operand fptr =
            (!ma->resolved_field || ma->resolved_field->offset == 0)
                ? obj_ptr
                : emit_binary(
                      Opcode::PtrAdd, IRType::Ptr, obj_ptr,
                      Operand::const_int(static_cast<int64_t>(ma->resolved_field->offset),
                                         IRType::I64));
        if (ma->resolved_field && ma->resolved_field->type &&
            ma->resolved_field->type->is_reference()) {
            uint32_t dst = cur_fn_->new_vreg();
            Instruction ld;
            ld.op = Opcode::Load;
            ld.type = IRType::Ptr;
            ld.dst_vreg = static_cast<int32_t>(dst);
            ld.operands.push_back(fptr);
            emit(std::move(ld));
            return Operand::vreg(dst, IRType::Ptr);
        }
        return fptr;
    }
    if (auto* u = dynamic_cast<const UnaryExpr*>(&expr)) {
        if (u->resolved_operator && u->resolved_type && u->resolved_type->is_reference()) {
            return lower_op_call_raw(u->resolved_operator, true, u->operand.get(), nullptr);
        }
        if (u->op == UnaryOp::Deref) {
            return lower_expr(*u->operand);
        }
        return Operand::none();
    }
    if (auto* sub = dynamic_cast<const SubscriptExpr*>(&expr)) {
        if (sub->resolved_operator) {
            if (sub->resolved_type && sub->resolved_type->is_reference()) {
                return lower_op_call_raw(sub->resolved_operator, sub->is_member_operator,
                                         sub->base.get(), sub->index.get());
            }
            return Operand::none();
        }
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
    if (auto* b = dynamic_cast<const BinaryExpr*>(&expr)) {
        if (b->resolved_operator && b->resolved_type && b->resolved_type->is_reference()) {
            return lower_op_call_raw(b->resolved_operator, b->is_member_operator, b->lhs.get(),
                                     b->rhs.get());
        }
        return Operand::none();
    }
    if (auto* c = dynamic_cast<const CallExpr*>(&expr)) {
        if (c->resolved_type && c->resolved_type->is_reference()) {
            return lower_call_raw(*c);
        }
    }
    if (auto* mc = dynamic_cast<const MethodCallExpr*>(&expr)) {
        if (mc->resolved_type && mc->resolved_type->is_reference()) {
            return lower_method_call_raw(*mc);
        }
    }
    if (auto* cs = dynamic_cast<const CastExpr*>(&expr)) {
        if (cs->resolved_type && cs->resolved_type->is_reference()) {
            return lower_lvalue_addr(*cs->operand);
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
    if (dynamic_cast<const ThisExpr*>(&expr)) {
        return Operand::vreg(static_cast<uint32_t>(this_param_vreg_), IRType::Ptr);
    }
    if (auto* ce = dynamic_cast<const ConstructExpr*>(&expr)) {
        const auto* st =
            expr.resolved_type ? dynamic_cast<const StructType*>(expr.resolved_type->unqualified())
                               : nullptr;
        if (!st) {
            if (ce->args.empty()) {
                return zero_const(map_type(expr.resolved_type));
            }
            return coerce_to(lower_expr(*ce->args[0]), ce->args[0]->resolved_type,
                             expr.resolved_type);
        }
        uint32_t sz = st->size_bytes();
        uint32_t al = st->align_bytes();
        uint32_t tmp = create_entry_alloca(IRType::Ptr, sz, al);
        Operand ptr = Operand::vreg(tmp, IRType::Ptr);
        lower_struct_expr(*ce, ptr);
        if (st->effective_destructor()) {
            temp_dtors_.push_back(DestructibleVar{tmp, st});
        }
        return ptr;
    }
    if (auto* ne = dynamic_cast<const NewExpr*>(&expr)) {
        needs_rt_alloc_decls_ = true;
        uint32_t elem_sz =
            ne->elem_type ? std::max<uint32_t>(ne->elem_type->size_bytes(), 1) : 1;
        const auto* st =
            ne->elem_type ? dynamic_cast<const StructType*>(ne->elem_type->unqualified())
                          : nullptr;
        if (ne->array_size) {
            bool cnt_signed = ne->array_size->resolved_type
                                  ? ne->array_size->resolved_type->strip_ref()->is_signed()
                                  : true;
            Operand cnt = coerce_ir(lower_expr(*ne->array_size), cnt_signed, IRType::I64);
            bool needs_cookie = (st && st->effective_destructor() != nullptr);
            Operand total = emit_binary(Opcode::Mul, IRType::I64, cnt,
                                        Operand::const_int(static_cast<int64_t>(elem_sz),
                                                           IRType::I64));
            if (needs_cookie) {
                total = emit_binary(Opcode::Add, IRType::I64, total,
                                    Operand::const_int(8, IRType::I64));
            }
            uint32_t raw_vreg = cur_fn_->new_vreg();
            Instruction alloc_call;
            alloc_call.op = Opcode::Call;
            alloc_call.type = IRType::Ptr;
            alloc_call.dst_vreg = static_cast<int32_t>(raw_vreg);
            alloc_call.callee_name = "__cppc_new";
            alloc_call.operands.push_back(total);
            emit(std::move(alloc_call));
            Operand raw_ptr = Operand::vreg(raw_vreg, IRType::Ptr);
            Operand data_ptr = raw_ptr;
            if (needs_cookie) {
                Instruction st_cnt;
                st_cnt.op = Opcode::Store;
                st_cnt.type = IRType::Void;
                st_cnt.operands.push_back(raw_ptr);
                st_cnt.operands.push_back(cnt);
                emit(std::move(st_cnt));
                data_ptr = emit_binary(Opcode::PtrAdd, IRType::Ptr, raw_ptr,
                                       Operand::const_int(8, IRType::I64));
            }
            if (st && (ne->resolved_ctor || st->has_vptr() || st->base())) {
                uint32_t i_alloca = create_entry_alloca(IRType::I64, 8, 8);
                Instruction st_zero;
                st_zero.op = Opcode::Store;
                st_zero.type = IRType::Void;
                st_zero.operands.push_back(Operand::vreg(i_alloca, IRType::Ptr));
                st_zero.operands.push_back(Operand::const_int(0, IRType::I64));
                emit(std::move(st_zero));

                uint32_t cond_bb = cur_fn_->add_block("newarr.cond");
                uint32_t body_bb = cur_fn_->add_block("newarr.body");
                uint32_t end_bb = cur_fn_->add_block("newarr.end");
                emit_br(cond_bb);

                cur_bb_ = cond_bb;
                uint32_t i_v = cur_fn_->new_vreg();
                Instruction ld_i;
                ld_i.op = Opcode::Load;
                ld_i.type = IRType::I64;
                ld_i.dst_vreg = static_cast<int32_t>(i_v);
                ld_i.operands.push_back(Operand::vreg(i_alloca, IRType::Ptr));
                emit(std::move(ld_i));
                Operand has_more = emit_binary(Opcode::ICmpSLt, IRType::I1,
                                               Operand::vreg(i_v, IRType::I64), cnt);
                emit_cond_br(has_more, body_bb, end_bb);

                cur_bb_ = body_bb;
                uint32_t cur_iv = cur_fn_->new_vreg();
                Instruction ld_cur;
                ld_cur.op = Opcode::Load;
                ld_cur.type = IRType::I64;
                ld_cur.dst_vreg = static_cast<int32_t>(cur_iv);
                ld_cur.operands.push_back(Operand::vreg(i_alloca, IRType::Ptr));
                emit(std::move(ld_cur));
                Operand cur_i = Operand::vreg(cur_iv, IRType::I64);
                Operand off = emit_binary(Opcode::Mul, IRType::I64, cur_i,
                                          Operand::const_int(static_cast<int64_t>(elem_sz),
                                                             IRType::I64));
                Operand elem_ptr = emit_binary(Opcode::PtrAdd, IRType::Ptr, data_ptr, off);
                if (ne->resolved_ctor) {
                    std::vector<std::unique_ptr<Expr>> no_args;
                    lower_ctor_call(ne->resolved_ctor, st, elem_ptr, no_args);
                } else {
                    emit_default_init_struct(st, elem_ptr, false);
                }
                flush_temp_dtors();
                Operand next_i = emit_binary(Opcode::Add, IRType::I64, cur_i,
                                             Operand::const_int(1, IRType::I64));
                Instruction st_next;
                st_next.op = Opcode::Store;
                st_next.type = IRType::Void;
                st_next.operands.push_back(Operand::vreg(i_alloca, IRType::Ptr));
                st_next.operands.push_back(next_i);
                emit(std::move(st_next));
                emit_br(cond_bb);

                cur_bb_ = end_bb;
            }
            return data_ptr;
        }

        uint32_t ptr_vreg = cur_fn_->new_vreg();
        Instruction alloc_call;
        alloc_call.op = Opcode::Call;
        alloc_call.type = IRType::Ptr;
        alloc_call.dst_vreg = static_cast<int32_t>(ptr_vreg);
        alloc_call.callee_name = "__cppc_new";
        alloc_call.operands.push_back(
            Operand::const_int(static_cast<int64_t>(elem_sz), IRType::I64));
        emit(std::move(alloc_call));
        Operand ptr = Operand::vreg(ptr_vreg, IRType::Ptr);

        if (st) {
            if (ne->resolved_ctor) {
                lower_ctor_call(ne->resolved_ctor, st, ptr, ne->args);
            } else {
                emit_default_init_struct(st, ptr, ne->has_parens);
            }
        } else {
            if (ne->args.size() == 1) {
                Operand v =
                    coerce_to(lower_expr(*ne->args[0]), ne->args[0]->resolved_type, ne->elem_type);
                Instruction st_v;
                st_v.op = Opcode::Store;
                st_v.type = IRType::Void;
                st_v.operands.push_back(ptr);
                st_v.operands.push_back(v);
                emit(std::move(st_v));
            } else if (ne->has_parens) {
                Instruction st_z;
                st_z.op = Opcode::Store;
                st_z.type = IRType::Void;
                st_z.operands.push_back(ptr);
                st_z.operands.push_back(zero_const(map_type(ne->elem_type)));
                emit(std::move(st_z));
            }
        }
        return ptr;
    }
    if (auto* de = dynamic_cast<const DeleteExpr*>(&expr)) {
        needs_rt_alloc_decls_ = true;
        Operand ptr = lower_expr(*de->expr);
        Operand nonnull =
            emit_binary(Opcode::ICmpNe, IRType::I1, ptr, Operand::const_int(0, IRType::Ptr));
        uint32_t body_bb = cur_fn_->add_block("del.body");
        uint32_t end_bb = cur_fn_->add_block("del.end");
        emit_cond_br(nonnull, body_bb, end_bb);

        cur_bb_ = body_bb;
        if (de->is_array && de->resolved_dtor) {
            const auto* st = de->elem_type
                                 ? dynamic_cast<const StructType*>(de->elem_type->unqualified())
                                 : nullptr;
            uint32_t elem_sz = st ? std::max<uint32_t>(st->size_bytes(), 1) : 1;
            Operand raw_ptr =
                emit_binary(Opcode::PtrAdd, IRType::Ptr, ptr, Operand::const_int(-8, IRType::I64));
            uint32_t cnt_v = cur_fn_->new_vreg();
            Instruction ld_cnt;
            ld_cnt.op = Opcode::Load;
            ld_cnt.type = IRType::I64;
            ld_cnt.dst_vreg = static_cast<int32_t>(cnt_v);
            ld_cnt.operands.push_back(raw_ptr);
            emit(std::move(ld_cnt));
            Operand cnt = Operand::vreg(cnt_v, IRType::I64);

            uint32_t i_alloca = create_entry_alloca(IRType::I64, 8, 8);
            Instruction st_cnt;
            st_cnt.op = Opcode::Store;
            st_cnt.type = IRType::Void;
            st_cnt.operands.push_back(Operand::vreg(i_alloca, IRType::Ptr));
            st_cnt.operands.push_back(cnt);
            emit(std::move(st_cnt));

            uint32_t lcond = cur_fn_->add_block("delarr.cond");
            uint32_t lbody = cur_fn_->add_block("delarr.body");
            uint32_t lend = cur_fn_->add_block("delarr.end");
            emit_br(lcond);

            cur_bb_ = lcond;
            uint32_t iv = cur_fn_->new_vreg();
            Instruction ld_i;
            ld_i.op = Opcode::Load;
            ld_i.type = IRType::I64;
            ld_i.dst_vreg = static_cast<int32_t>(iv);
            ld_i.operands.push_back(Operand::vreg(i_alloca, IRType::Ptr));
            emit(std::move(ld_i));
            Operand has_more = emit_binary(Opcode::ICmpSGt, IRType::I1,
                                           Operand::vreg(iv, IRType::I64),
                                           Operand::const_int(0, IRType::I64));
            emit_cond_br(has_more, lbody, lend);

            cur_bb_ = lbody;
            uint32_t cur_iv = cur_fn_->new_vreg();
            Instruction ld_cur;
            ld_cur.op = Opcode::Load;
            ld_cur.type = IRType::I64;
            ld_cur.dst_vreg = static_cast<int32_t>(cur_iv);
            ld_cur.operands.push_back(Operand::vreg(i_alloca, IRType::Ptr));
            emit(std::move(ld_cur));
            Operand idx = emit_binary(Opcode::Sub, IRType::I64, Operand::vreg(cur_iv, IRType::I64),
                                      Operand::const_int(1, IRType::I64));
            Instruction st_idx;
            st_idx.op = Opcode::Store;
            st_idx.type = IRType::Void;
            st_idx.operands.push_back(Operand::vreg(i_alloca, IRType::Ptr));
            st_idx.operands.push_back(idx);
            emit(std::move(st_idx));

            Operand off = emit_binary(Opcode::Mul, IRType::I64, idx,
                                      Operand::const_int(static_cast<int64_t>(elem_sz),
                                                         IRType::I64));
            Operand elem_ptr = emit_binary(Opcode::PtrAdd, IRType::Ptr, ptr, off);
            Instruction dcall;
            dcall.op = Opcode::Call;
            dcall.type = IRType::Void;
            dcall.callee_name = de->resolved_dtor->mangled_name;
            dcall.operands.push_back(elem_ptr);
            emit(std::move(dcall));
            emit_br(lcond);

            cur_bb_ = lend;
            Instruction fcall;
            fcall.op = Opcode::Call;
            fcall.type = IRType::Void;
            fcall.callee_name = "__cppc_delete";
            fcall.operands.push_back(raw_ptr);
            emit(std::move(fcall));
        } else {
            if (!de->is_array && de->resolved_dtor) {
                if (de->resolved_dtor->is_virtual && de->resolved_dtor->vtable_index >= 0) {
                    const auto* st =
                        de->elem_type ? dynamic_cast<const StructType*>(de->elem_type->unqualified())
                                      : nullptr;
                    Operand fn_ptr =
                        emit_vtable_lookup(st, ptr, de->resolved_dtor->vtable_index);
                    Instruction dcall;
                    dcall.op = Opcode::CallIndirect;
                    dcall.type = IRType::Void;
                    dcall.operands.push_back(fn_ptr);
                    dcall.operands.push_back(ptr);
                    emit(std::move(dcall));
                } else {
                    Instruction dcall;
                    dcall.op = Opcode::Call;
                    dcall.type = IRType::Void;
                    dcall.callee_name = de->resolved_dtor->mangled_name;
                    dcall.operands.push_back(ptr);
                    emit(std::move(dcall));
                }
            }
            Instruction fcall;
            fcall.op = Opcode::Call;
            fcall.type = IRType::Void;
            fcall.callee_name = "__cppc_delete";
            fcall.operands.push_back(ptr);
            emit(std::move(fcall));
        }
        emit_br(end_bb);

        cur_bb_ = end_bb;
        return Operand::none();
    }
    if (auto* sz = dynamic_cast<const SizeofExpr*>(&expr)) {
        return Operand::const_int(static_cast<int64_t>(sz->evaluated_size), IRType::I64);
    }
    if (auto* lam = dynamic_cast<const LambdaExpr*>(&expr)) {
        const StructType* cst =
            lam->closure_type
                ? lam->closure_type
                : (expr.resolved_type
                       ? dynamic_cast<const StructType*>(expr.resolved_type->unqualified())
                       : nullptr);
        if (!cst) return Operand::none();
        uint32_t tmp = create_entry_alloca(IRType::Ptr, cst->size_bytes(), cst->align_bytes());
        Operand ptr = Operand::vreg(tmp, IRType::Ptr);
        lower_struct_expr(*lam, ptr);
        if (cst->effective_destructor()) {
            temp_dtors_.push_back(DestructibleVar{tmp, cst});
        }
        return ptr;
    }
    if (auto* id = dynamic_cast<const IdentifierExpr*>(&expr)) {
        if (id->resolved_enum_value.has_value()) {
            return Operand::const_int(*id->resolved_enum_value, map_type(id->resolved_type));
        }
        Operand addr = lower_lvalue_addr(*id);
        if (expr.resolved_type &&
            (expr.resolved_type->strip_ref()->is_array() ||
             expr.resolved_type->strip_ref()->is_struct())) {
            return addr;
        }
        IRType vt = map_type(expr.resolved_type ? expr.resolved_type->strip_ref() : nullptr);
        uint32_t dst = cur_fn_->new_vreg();
        Instruction ld;
        ld.op = Opcode::Load;
        ld.type = vt;
        ld.dst_vreg = static_cast<int32_t>(dst);
        ld.operands.push_back(addr);
        emit(std::move(ld));
        return Operand::vreg(dst, vt);
    }
    if (auto* ma = dynamic_cast<const MemberAccessExpr*>(&expr)) {
        Operand addr = lower_lvalue_addr(*ma);
        if (expr.resolved_type &&
            (expr.resolved_type->strip_ref()->is_array() ||
             expr.resolved_type->strip_ref()->is_struct())) {
            return addr;
        }
        IRType vt = map_type(expr.resolved_type ? expr.resolved_type->strip_ref() : nullptr);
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
        if (sub->resolved_operator) {
            if (expr.resolved_type && !expr.resolved_type->is_reference() &&
                expr.resolved_type->unqualified()->is_struct()) {
                const auto* st =
                    static_cast<const StructType*>(expr.resolved_type->unqualified());
                uint32_t tmp =
                    create_entry_alloca(IRType::Ptr, st->size_bytes(), st->align_bytes());
                Operand tmp_ptr = Operand::vreg(tmp, IRType::Ptr);
                lower_struct_expr(*sub, tmp_ptr);
                if (st->effective_destructor()) temp_dtors_.push_back(DestructibleVar{tmp, st});
                return tmp_ptr;
            }
            return load_if_scalar_ref(
                lower_op_call_raw(sub->resolved_operator, sub->is_member_operator, sub->base.get(),
                                  sub->index.get()),
                expr.resolved_type);
        }
        Operand addr = lower_lvalue_addr(*sub);
        if (expr.resolved_type &&
            (expr.resolved_type->strip_ref()->is_array() ||
             expr.resolved_type->strip_ref()->is_struct())) {
            return addr;
        }
        IRType vt = map_type(expr.resolved_type ? expr.resolved_type->strip_ref() : nullptr);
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
        if (expr.resolved_type && expr.resolved_type->is_reference()) {
            return lower_lvalue_addr(*cs->operand);
        }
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
                if (u->resolved_operator) {
                    return load_if_scalar_ref(
                        lower_op_call_raw(u->resolved_operator, true, u->operand.get(), nullptr),
                        expr.resolved_type);
                }
                Operand ptr = lower_expr(*u->operand);
                if (expr.resolved_type &&
                    (expr.resolved_type->is_array() || expr.resolved_type->is_struct())) {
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
                if (u->resolved_operator) {
                    return load_if_scalar_ref(
                        lower_op_call_raw(u->resolved_operator, true, u->operand.get(), nullptr),
                        expr.resolved_type);
                }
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
        if (b->resolved_operator) {
            if (expr.resolved_type && !expr.resolved_type->is_reference() &&
                expr.resolved_type->unqualified()->is_struct()) {
                const auto* st =
                    static_cast<const StructType*>(expr.resolved_type->unqualified());
                uint32_t tmp =
                    create_entry_alloca(IRType::Ptr, st->size_bytes(), st->align_bytes());
                Operand tmp_ptr = Operand::vreg(tmp, IRType::Ptr);
                lower_struct_expr(*b, tmp_ptr);
                if (st->effective_destructor()) temp_dtors_.push_back(DestructibleVar{tmp, st});
                return tmp_ptr;
            }
            return load_if_scalar_ref(
                lower_op_call_raw(b->resolved_operator, b->is_member_operator, b->lhs.get(),
                                  b->rhs.get()),
                expr.resolved_type);
        }
        if (b->op == BinaryOp::Comma) {
            lower_expr(*b->lhs);
            return lower_expr(*b->rhs);
        }
        if (b->op == BinaryOp::Assign) {
            Operand addr = lower_lvalue_addr(*b->lhs);
            const Type* dst_t = b->lhs->resolved_type->strip_ref();
            if (dst_t->unqualified()->is_struct()) {
                lower_struct_expr(*b->rhs, addr);
                return addr;
            }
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

        bool is_cmp = (b->op >= BinaryOp::Eq && b->op <= BinaryOp::Ge);
        IRType common_ir = map_type(expr.resolved_type);
        bool common_unsigned = expr.resolved_type ? expr.resolved_type->is_unsigned() : false;
        if (is_cmp) {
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

        Operand lval = coerce_ir(lower_expr(*b->lhs), type_is_signed(lt_ast), common_ir);
        Operand rval = coerce_ir(lower_expr(*b->rhs), type_is_signed(rt_ast), common_ir);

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
        if (expr.resolved_type && !expr.resolved_type->is_reference() &&
            expr.resolved_type->unqualified()->is_struct()) {
            const auto* st = static_cast<const StructType*>(expr.resolved_type->unqualified());
            uint32_t tmp = create_entry_alloca(IRType::Ptr, st->size_bytes(), st->align_bytes());
            Operand tmp_ptr = Operand::vreg(tmp, IRType::Ptr);
            lower_struct_expr(*c, tmp_ptr);
            if (st->effective_destructor()) {
                temp_dtors_.push_back(DestructibleVar{tmp, st});
            }
            return tmp_ptr;
        }
        return load_if_scalar_ref(lower_call_raw(*c), expr.resolved_type);
    }
    if (auto* mc = dynamic_cast<const MethodCallExpr*>(&expr)) {
        if (expr.resolved_type && !expr.resolved_type->is_reference() &&
            expr.resolved_type->unqualified()->is_struct()) {
            const auto* st = static_cast<const StructType*>(expr.resolved_type->unqualified());
            uint32_t tmp = create_entry_alloca(IRType::Ptr, st->size_bytes(), st->align_bytes());
            Operand tmp_ptr = Operand::vreg(tmp, IRType::Ptr);
            lower_struct_expr(*mc, tmp_ptr);
            if (st->effective_destructor()) {
                temp_dtors_.push_back(DestructibleVar{tmp, st});
            }
            return tmp_ptr;
        }
        return load_if_scalar_ref(lower_method_call_raw(*mc), expr.resolved_type);
    }

    return Operand::none();
}

}  // namespace cppc
