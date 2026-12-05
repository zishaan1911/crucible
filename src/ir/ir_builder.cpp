#include "ir/ir_builder.hpp"
#include "sema/symbol_table.hpp"

#include <algorithm>

namespace cppc {

IRType IRBuilder::map_type(const Type* t) {
    if (!t) return IRType::Void;
    switch (t->kind()) {
        case TypeKind::Void: return IRType::Void;
        case TypeKind::Bool: return IRType::I1;
        case TypeKind::Int: return IRType::I32;
        default: return IRType::I32;
    }
}

IRModule IRBuilder::build(const TranslationUnit& tu) {
    IRModule mod;
    // Deduplicate declarations vs definitions: prefer definitions or first declaration per mangled name
    std::unordered_map<std::string, const FunctionDecl*> unique_fns;
    std::vector<std::string> order;
    for (const auto& fn : tu.functions) {
        auto it = unique_fns.find(fn->mangled_name);
        if (it == unique_fns.end()) {
            unique_fns.emplace(fn->mangled_name, fn.get());
            order.push_back(fn->mangled_name);
        } else if (fn->body && !it->second->body) {
            it->second = fn.get();
        }
    }

    for (const auto& name : order) {
        mod.functions.emplace_back();
        cur_fn_ = &mod.functions.back();
        build_function(*unique_fns[name]);
    }
    cur_fn_ = nullptr;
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
    // Insert right after existing allocas at top of entry block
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
    if (current_block_terminated()) {
        return;
    }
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
    if (val.type == IRType::I1) {
        return val;
    }
    return emit_unary(Opcode::IntToBool, IRType::I1, val);
}

Operand IRBuilder::coerce_to(Operand val, IRType target) {
    if (val.type == target) {
        return val;
    }
    if (target == IRType::I1) {
        return to_bool(val);
    }
    if (val.type == IRType::I1 && target == IRType::I32) {
        return emit_unary(Opcode::ZExt, IRType::I32, val);
    }
    if (ir_type_size(val.type) < ir_type_size(target)) {
        return emit_unary(Opcode::SExt, target, val);
    }
    return emit_unary(Opcode::Trunc, target, val);
}

void IRBuilder::build_function(const FunctionDecl& fn_decl) {
    local_allocas_.clear();
    loop_stack_.clear();

    const auto* fn_type = dynamic_cast<const FunctionType*>(fn_decl.resolved_type);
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
        } else if (cur_fn_->name == "main" && cur_fn_->return_type == IRType::I32) {
            Instruction ret;
            ret.op = Opcode::Ret;
            ret.type = IRType::Void;
            ret.operands.push_back(Operand::const_int(0, IRType::I32));
            emit(std::move(ret));
        } else {
            // Fallback return 0 for non-void control path without explicit return
            Instruction ret;
            ret.op = Opcode::Ret;
            ret.type = IRType::Void;
            Operand zero = (cur_fn_->return_type == IRType::I1)
                               ? Operand::const_bool(false)
                               : Operand::const_int(0, cur_fn_->return_type);
            ret.operands.push_back(zero);
            emit(std::move(ret));
        }
    }
}

void IRBuilder::lower_stmt(const Stmt& stmt) {
    if (current_block_terminated()) {
        return;
    }
    if (auto* b = dynamic_cast<const BlockStmt*>(&stmt)) {
        for (const auto& s : b->stmts) {
            if (current_block_terminated()) break;
            lower_stmt(*s);
        }
        return;
    }
    if (auto* v = dynamic_cast<const VarDeclStmt*>(&stmt)) {
        for (const auto& item : v->items) {
            if (!item.resolved_symbol) continue;
            IRType vt = map_type(item.resolved_symbol->type);
            uint32_t ptr = create_entry_alloca(vt, ir_type_size(vt), ir_type_size(vt));
            local_allocas_[item.resolved_symbol] = ptr;
            if (item.init) {
                Operand val = coerce_to(lower_expr(*item.init), vt);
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
        if (e->expr) {
            lower_expr(*e->expr);
        }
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
        if (!current_block_terminated()) {
            emit_br(merge_bb);
        }

        if (i->else_branch) {
            cur_bb_ = else_bb;
            lower_stmt(*i->else_branch);
            if (!current_block_terminated()) {
                emit_br(merge_bb);
            }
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

        loop_stack_.push_back(LoopTargets{cond_bb, end_bb});
        cur_bb_ = body_bb;
        lower_stmt(*w->body);
        if (!current_block_terminated()) {
            emit_br(cond_bb);
        }
        loop_stack_.pop_back();

        cur_bb_ = end_bb;
        return;
    }
    if (auto* dw = dynamic_cast<const DoWhileStmt*>(&stmt)) {
        uint32_t body_bb = cur_fn_->add_block("do.body");
        uint32_t cond_bb = cur_fn_->add_block("do.cond");
        uint32_t end_bb = cur_fn_->add_block("do.end");

        emit_br(body_bb);

        loop_stack_.push_back(LoopTargets{cond_bb, end_bb});
        cur_bb_ = body_bb;
        lower_stmt(*dw->body);
        if (!current_block_terminated()) {
            emit_br(cond_bb);
        }
        loop_stack_.pop_back();

        cur_bb_ = cond_bb;
        Operand cond = to_bool(lower_expr(*dw->cond));
        emit_cond_br(cond, body_bb, end_bb);

        cur_bb_ = end_bb;
        return;
    }
    if (auto* f = dynamic_cast<const ForStmt*>(&stmt)) {
        if (f->init) {
            lower_stmt(*f->init);
        }
        uint32_t cond_bb = cur_fn_->add_block("for.cond");
        uint32_t body_bb = cur_fn_->add_block("for.body");
        uint32_t step_bb = cur_fn_->add_block("for.step");
        uint32_t end_bb = cur_fn_->add_block("for.end");

        emit_br(cond_bb);

        cur_bb_ = cond_bb;
        if (f->cond) {
            Operand cond = to_bool(lower_expr(*f->cond));
            emit_cond_br(cond, body_bb, end_bb);
        } else {
            emit_br(body_bb);
        }

        loop_stack_.push_back(LoopTargets{step_bb, end_bb});
        cur_bb_ = body_bb;
        lower_stmt(*f->body);
        if (!current_block_terminated()) {
            emit_br(step_bb);
        }
        loop_stack_.pop_back();

        cur_bb_ = step_bb;
        if (f->step) {
            lower_expr(*f->step);
        }
        emit_br(cond_bb);

        cur_bb_ = end_bb;
        return;
    }
    if (dynamic_cast<const BreakStmt*>(&stmt)) {
        if (!loop_stack_.empty()) {
            emit_br(loop_stack_.back().break_bb);
        }
        return;
    }
    if (dynamic_cast<const ContinueStmt*>(&stmt)) {
        if (!loop_stack_.empty()) {
            emit_br(loop_stack_.back().continue_bb);
        }
        return;
    }
    if (auto* r = dynamic_cast<const ReturnStmt*>(&stmt)) {
        Instruction ret;
        ret.op = Opcode::Ret;
        ret.type = IRType::Void;
        if (r->value && cur_fn_->return_type != IRType::Void) {
            Operand val = coerce_to(lower_expr(*r->value), cur_fn_->return_type);
            ret.operands.push_back(val);
        }
        emit(std::move(ret));
        return;
    }
}

Operand IRBuilder::lower_lvalue_addr(const Expr& expr) {
    if (auto* id = dynamic_cast<const IdentifierExpr*>(&expr)) {
        auto it = local_allocas_.find(id->resolved_symbol);
        if (it != local_allocas_.end()) {
            return Operand::vreg(it->second, IRType::Ptr);
        }
    }
    return Operand::none();
}

Operand IRBuilder::lower_expr(const Expr& expr) {
    if (auto* il = dynamic_cast<const IntLiteralExpr*>(&expr)) {
        return Operand::const_int(il->value, IRType::I32);
    }
    if (auto* bl = dynamic_cast<const BoolLiteralExpr*>(&expr)) {
        return Operand::const_bool(bl->value);
    }
    if (auto* id = dynamic_cast<const IdentifierExpr*>(&expr)) {
        Operand addr = lower_lvalue_addr(*id);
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
    if (auto* u = dynamic_cast<const UnaryExpr*>(&expr)) {
        switch (u->op) {
            case UnaryOp::Pos:
                return coerce_to(lower_expr(*u->operand), IRType::I32);
            case UnaryOp::Neg:
                return emit_unary(Opcode::Neg, IRType::I32,
                                  coerce_to(lower_expr(*u->operand), IRType::I32));
            case UnaryOp::BitNot:
                return emit_unary(Opcode::BitNot, IRType::I32,
                                  coerce_to(lower_expr(*u->operand), IRType::I32));
            case UnaryOp::LogicalNot: {
                Operand b = to_bool(lower_expr(*u->operand));
                return emit_binary(Opcode::ICmpEq, IRType::I1, b, Operand::const_bool(false));
            }
            case UnaryOp::PreInc:
            case UnaryOp::PreDec:
            case UnaryOp::PostInc:
            case UnaryOp::PostDec: {
                Operand addr = lower_lvalue_addr(*u->operand);
                IRType vt = map_type(u->operand->resolved_type);
                uint32_t old_v = cur_fn_->new_vreg();
                Instruction ld;
                ld.op = Opcode::Load;
                ld.type = vt;
                ld.dst_vreg = static_cast<int32_t>(old_v);
                ld.operands.push_back(addr);
                emit(std::move(ld));
                Operand old_op = Operand::vreg(old_v, vt);

                Opcode arith = (u->op == UnaryOp::PreInc || u->op == UnaryOp::PostInc)
                                   ? Opcode::Add
                                   : Opcode::Sub;
                Operand next_op = emit_binary(arith, vt, old_op, Operand::const_int(1, vt));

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
            IRType lt = map_type(b->lhs->resolved_type);
            Operand rval = coerce_to(lower_expr(*b->rhs), lt);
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
            IRType lt = map_type(b->lhs->resolved_type);
            uint32_t lhs_v = cur_fn_->new_vreg();
            Instruction ld;
            ld.op = Opcode::Load;
            ld.type = lt;
            ld.dst_vreg = static_cast<int32_t>(lhs_v);
            ld.operands.push_back(addr);
            emit(std::move(ld));
            Operand lval = Operand::vreg(lhs_v, lt);
            Operand rval = coerce_to(lower_expr(*b->rhs), lt);

            Opcode opc = Opcode::Add;
            switch (b->op) {
                case BinaryOp::AddAssign: opc = Opcode::Add; break;
                case BinaryOp::SubAssign: opc = Opcode::Sub; break;
                case BinaryOp::MulAssign: opc = Opcode::Mul; break;
                case BinaryOp::DivAssign: opc = Opcode::SDiv; break;
                case BinaryOp::ModAssign: opc = Opcode::SRem; break;
                case BinaryOp::BitAndAssign: opc = Opcode::And; break;
                case BinaryOp::BitOrAssign: opc = Opcode::Or; break;
                case BinaryOp::BitXorAssign: opc = Opcode::Xor; break;
                case BinaryOp::ShlAssign: opc = Opcode::Shl; break;
                case BinaryOp::ShrAssign: opc = Opcode::AShr; break;
                default: break;
            }
            Operand res = emit_binary(opc, lt, lval, rval);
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

            uint32_t rhs_bb = cur_fn_->add_block(b->op == BinaryOp::LogicalAnd ? "and.rhs" : "or.rhs");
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

        // Standard arithmetic / bitwise / comparison binary ops (promote bool -> i32)
        Operand lval = coerce_to(lower_expr(*b->lhs), IRType::I32);
        Operand rval = coerce_to(lower_expr(*b->rhs), IRType::I32);
        switch (b->op) {
            case BinaryOp::Add: return emit_binary(Opcode::Add, IRType::I32, lval, rval);
            case BinaryOp::Sub: return emit_binary(Opcode::Sub, IRType::I32, lval, rval);
            case BinaryOp::Mul: return emit_binary(Opcode::Mul, IRType::I32, lval, rval);
            case BinaryOp::Div: return emit_binary(Opcode::SDiv, IRType::I32, lval, rval);
            case BinaryOp::Mod: return emit_binary(Opcode::SRem, IRType::I32, lval, rval);
            case BinaryOp::BitAnd: return emit_binary(Opcode::And, IRType::I32, lval, rval);
            case BinaryOp::BitOr: return emit_binary(Opcode::Or, IRType::I32, lval, rval);
            case BinaryOp::BitXor: return emit_binary(Opcode::Xor, IRType::I32, lval, rval);
            case BinaryOp::Shl: return emit_binary(Opcode::Shl, IRType::I32, lval, rval);
            case BinaryOp::Shr: return emit_binary(Opcode::AShr, IRType::I32, lval, rval);
            case BinaryOp::Eq: return emit_binary(Opcode::ICmpEq, IRType::I1, lval, rval);
            case BinaryOp::Ne: return emit_binary(Opcode::ICmpNe, IRType::I1, lval, rval);
            case BinaryOp::Lt: return emit_binary(Opcode::ICmpSLt, IRType::I1, lval, rval);
            case BinaryOp::Le: return emit_binary(Opcode::ICmpSLe, IRType::I1, lval, rval);
            case BinaryOp::Gt: return emit_binary(Opcode::ICmpSGt, IRType::I1, lval, rval);
            case BinaryOp::Ge: return emit_binary(Opcode::ICmpSGe, IRType::I1, lval, rval);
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
            Operand tv = coerce_to(lower_expr(*t->then_expr), res_t);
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
            Operand ev = coerce_to(lower_expr(*t->else_expr), res_t);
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
        for (size_t i = 0; i < c->args.size(); ++i) {
            Operand av = lower_expr(*c->args[i]);
            if (fn_type && i < fn_type->params().size()) {
                av = coerce_to(av, map_type(fn_type->params()[i]));
            }
            call.operands.push_back(av);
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
