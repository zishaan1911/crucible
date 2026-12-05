#include "ir/ir_verifier.hpp"

#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cppc {

namespace {

bool fail(std::string* err_out, const std::string& msg) {
    if (err_out) {
        *err_out = msg;
    }
    return false;
}

bool is_int_type(IRType t) {
    return t == IRType::I1 || t == IRType::I8 || t == IRType::I16 || t == IRType::I32 ||
           t == IRType::I64;
}

}  // namespace

bool IRVerifier::verify(const IRModule& mod, std::string* err_out) {
    std::unordered_set<std::string> fn_names;
    for (const auto& fn : mod.functions) {
        if (!fn_names.insert(fn.name).second) {
            return fail(err_out, "duplicate IR function name: @" + fn.name);
        }
        if (!verify_function(fn, err_out)) {
            return false;
        }
    }
    return true;
}

bool IRVerifier::verify_function(const IRFunction& fn, std::string* err_out) {
    if (fn.is_declaration) {
        if (!fn.blocks.empty()) {
            return fail(err_out, "IR declaration @" + fn.name + " must not have basic blocks");
        }
        return true;
    }

    if (fn.blocks.empty()) {
        return fail(err_out, "IR definition @" + fn.name + " must have at least one basic block");
    }

    const size_t n_blocks = fn.blocks.size();
    std::vector<std::vector<size_t>> preds(n_blocks);

    // 1. Validate block structure, terminators, and branch targets
    for (size_t bi = 0; bi < n_blocks; ++bi) {
        const auto& bb = fn.blocks[bi];
        if (bb.id != bi) {
            return fail(err_out, "block id mismatch in @" + fn.name);
        }
        if (bb.insts.empty()) {
            return fail(err_out, "empty basic block '" + bb.label + "' in @" + fn.name);
        }
        for (size_t ii = 0; ii < bb.insts.size(); ++ii) {
            const auto& inst = bb.insts[ii];
            bool is_last = (ii + 1 == bb.insts.size());
            if (inst.is_terminator() && !is_last) {
                return fail(err_out, "terminator before end of block '" + bb.label + "' in @" + fn.name);
            }
            if (!inst.is_terminator() && is_last) {
                return fail(err_out, "block '" + bb.label + "' in @" + fn.name +
                                         " does not end with a terminator");
            }
            if (inst.op == Opcode::Br) {
                if (inst.target_true < 0 || static_cast<size_t>(inst.target_true) >= n_blocks) {
                    return fail(err_out, "invalid br target in @" + fn.name);
                }
                preds[inst.target_true].push_back(bi);
            } else if (inst.op == Opcode::CondBr) {
                if (inst.target_true < 0 || static_cast<size_t>(inst.target_true) >= n_blocks ||
                    inst.target_false < 0 || static_cast<size_t>(inst.target_false) >= n_blocks) {
                    return fail(err_out, "invalid cond_br target in @" + fn.name);
                }
                preds[inst.target_true].push_back(bi);
                preds[inst.target_false].push_back(bi);
            }
        }
    }

    // 2. Compute reachable blocks from entry (block 0) and dominator sets
    std::vector<bool> reachable(n_blocks, false);
    std::vector<size_t> work{0};
    reachable[0] = true;
    while (!work.empty()) {
        size_t u = work.back();
        work.pop_back();
        const auto& term = fn.blocks[u].insts.back();
        auto visit = [&](int32_t t) {
            if (t >= 0 && !reachable[t]) {
                reachable[t] = true;
                work.push_back(static_cast<size_t>(t));
            }
        };
        if (term.op == Opcode::Br) {
            visit(term.target_true);
        } else if (term.op == Opcode::CondBr) {
            visit(term.target_true);
            visit(term.target_false);
        }
    }

    // dom[b][d] == true iff block d dominates block b (for reachable blocks)
    std::vector<std::vector<bool>> dom(n_blocks, std::vector<bool>(n_blocks, true));
    dom[0].assign(n_blocks, false);
    dom[0][0] = true;
    bool changed = true;
    while (changed) {
        changed = false;
        for (size_t b = 1; b < n_blocks; ++b) {
            if (!reachable[b]) continue;
            std::vector<bool> new_dom(n_blocks, true);
            bool any_reach_pred = false;
            for (size_t p : preds[b]) {
                if (!reachable[p]) continue;
                any_reach_pred = true;
                for (size_t k = 0; k < n_blocks; ++k) {
                    new_dom[k] = new_dom[k] && dom[p][k];
                }
            }
            if (!any_reach_pred) {
                new_dom.assign(n_blocks, false);
            }
            new_dom[b] = true;
            if (new_dom != dom[b]) {
                dom[b] = std::move(new_dom);
                changed = true;
            }
        }
    }

    // 3. Check VReg single-definition, operand type consistency, and dominance
    struct DefSite {
        size_t block;
        int64_t inst_idx;
        IRType type;
    };
    std::unordered_map<uint32_t, DefSite> defs;
    for (const auto& param : fn.params) {
        if (param.vreg_id >= fn.next_vreg) {
            return fail(err_out, "param vreg id exceeds next_vreg in @" + fn.name);
        }
        if (!defs.emplace(param.vreg_id, DefSite{0, -1, param.type}).second) {
            return fail(err_out, "multiple definitions of param %v" +
                                     std::to_string(param.vreg_id) + " in @" + fn.name);
        }
    }
    for (size_t bi = 0; bi < n_blocks; ++bi) {
        const auto& bb = fn.blocks[bi];
        for (size_t ii = 0; ii < bb.insts.size(); ++ii) {
            const auto& inst = bb.insts[ii];
            if (inst.dst_vreg >= 0) {
                uint32_t id = static_cast<uint32_t>(inst.dst_vreg);
                if (id >= fn.next_vreg) {
                    return fail(err_out, "vreg id exceeds next_vreg in @" + fn.name);
                }
                IRType def_t = (inst.op == Opcode::Alloca) ? IRType::Ptr : inst.type;
                if (!defs.emplace(id, DefSite{bi, static_cast<int64_t>(ii), def_t}).second) {
                    return fail(err_out, "multiple definitions of %v" + std::to_string(id) +
                                             " in @" + fn.name);
                }
            }
        }
    }

    for (size_t bi = 0; bi < n_blocks; ++bi) {
        if (!reachable[bi]) continue;
        const auto& bb = fn.blocks[bi];
        for (size_t ii = 0; ii < bb.insts.size(); ++ii) {
            const auto& inst = bb.insts[ii];
            for (const auto& op : inst.operands) {
                if (op.kind == Operand::Kind::None) {
                    return fail(err_out, "uninitialized operand in @" + fn.name);
                }
                if (op.is_vreg()) {
                    auto it = defs.find(op.vreg_id);
                    if (it == defs.end()) {
                        return fail(err_out, "use of undefined %v" + std::to_string(op.vreg_id) +
                                                 " in @" + fn.name);
                    }
                    const DefSite& ds = it->second;
                    if (ds.block == bi) {
                        if (ds.inst_idx >= static_cast<int64_t>(ii)) {
                            return fail(err_out, "vreg %v" + std::to_string(op.vreg_id) +
                                                     " used before definition in @" + fn.name);
                        }
                    } else if (!dom[bi][ds.block]) {
                        return fail(err_out, "vreg %v" + std::to_string(op.vreg_id) +
                                                 " does not dominate use in @" + fn.name);
                    }
                    if (ds.type != op.type) {
                        return fail(err_out, "vreg %v" + std::to_string(op.vreg_id) +
                                                 " type mismatch at use in @" + fn.name);
                    }
                }
            }

            // Per-opcode operand count & type invariants
            switch (inst.op) {
                case Opcode::Alloca:
                    if (inst.dst_vreg < 0 || inst.alloc_size == 0 || inst.alloc_align == 0) {
                        return fail(err_out, "invalid alloca in @" + fn.name);
                    }
                    break;
                case Opcode::GlobalAddr:
                    if (inst.dst_vreg < 0 || inst.type != IRType::Ptr ||
                        inst.symbol_name.empty()) {
                        return fail(err_out, "invalid global_addr in @" + fn.name);
                    }
                    break;
                case Opcode::Load:
                    if (inst.dst_vreg < 0 || inst.operands.size() != 1 ||
                        inst.operands[0].type != IRType::Ptr) {
                        return fail(err_out, "invalid load in @" + fn.name);
                    }
                    break;
                case Opcode::Store:
                    if (inst.dst_vreg >= 0 || inst.operands.size() != 2 ||
                        inst.operands[0].type != IRType::Ptr) {
                        return fail(err_out, "invalid store in @" + fn.name);
                    }
                    break;
                case Opcode::Memcpy:
                    if (inst.dst_vreg >= 0 || inst.operands.size() != 2 ||
                        inst.operands[0].type != IRType::Ptr ||
                        inst.operands[1].type != IRType::Ptr || inst.alloc_size == 0) {
                        return fail(err_out, "invalid memcpy in @" + fn.name);
                    }
                    break;
                case Opcode::Add:
                case Opcode::Sub:
                case Opcode::Mul:
                case Opcode::SDiv:
                case Opcode::UDiv:
                case Opcode::SRem:
                case Opcode::URem:
                case Opcode::And:
                case Opcode::Or:
                case Opcode::Xor:
                case Opcode::Shl:
                case Opcode::AShr:
                case Opcode::LShr:
                    if (inst.dst_vreg < 0 || inst.operands.size() != 2 ||
                        inst.operands[0].type != inst.type || inst.operands[1].type != inst.type ||
                        !is_int_type(inst.type)) {
                        return fail(err_out, "invalid binary int op in @" + fn.name);
                    }
                    break;
                case Opcode::Neg:
                case Opcode::BitNot:
                    if (inst.dst_vreg < 0 || inst.operands.size() != 1 ||
                        inst.operands[0].type != inst.type || !is_int_type(inst.type)) {
                        return fail(err_out, "invalid unary int op in @" + fn.name);
                    }
                    break;
                case Opcode::FAdd:
                case Opcode::FSub:
                case Opcode::FMul:
                case Opcode::FDiv:
                    if (inst.dst_vreg < 0 || inst.type != IRType::F64 ||
                        inst.operands.size() != 2 || inst.operands[0].type != IRType::F64 ||
                        inst.operands[1].type != IRType::F64) {
                        return fail(err_out, "invalid f64 binary op in @" + fn.name);
                    }
                    break;
                case Opcode::FNeg:
                    if (inst.dst_vreg < 0 || inst.type != IRType::F64 ||
                        inst.operands.size() != 1 || inst.operands[0].type != IRType::F64) {
                        return fail(err_out, "invalid fneg in @" + fn.name);
                    }
                    break;
                case Opcode::ICmpEq:
                case Opcode::ICmpNe:
                case Opcode::ICmpSLt:
                case Opcode::ICmpSLe:
                case Opcode::ICmpSGt:
                case Opcode::ICmpSGe:
                case Opcode::ICmpULt:
                case Opcode::ICmpULe:
                case Opcode::ICmpUGt:
                case Opcode::ICmpUGe:
                    if (inst.dst_vreg < 0 || inst.type != IRType::I1 ||
                        inst.operands.size() != 2 ||
                        inst.operands[0].type != inst.operands[1].type) {
                        return fail(err_out, "invalid icmp in @" + fn.name);
                    }
                    break;
                case Opcode::FCmpEq:
                case Opcode::FCmpNe:
                case Opcode::FCmpLt:
                case Opcode::FCmpLe:
                case Opcode::FCmpGt:
                case Opcode::FCmpGe:
                    if (inst.dst_vreg < 0 || inst.type != IRType::I1 ||
                        inst.operands.size() != 2 || inst.operands[0].type != IRType::F64 ||
                        inst.operands[1].type != IRType::F64) {
                        return fail(err_out, "invalid fcmp in @" + fn.name);
                    }
                    break;
                case Opcode::PtrAdd:
                    if (inst.dst_vreg < 0 || inst.type != IRType::Ptr ||
                        inst.operands.size() != 2 || inst.operands[0].type != IRType::Ptr ||
                        inst.operands[1].type != IRType::I64) {
                        return fail(err_out, "invalid ptradd in @" + fn.name);
                    }
                    break;
                case Opcode::ZExt:
                case Opcode::SExt:
                case Opcode::Trunc:
                    if (inst.dst_vreg < 0 || inst.operands.size() != 1 ||
                        !is_int_type(inst.type) || !is_int_type(inst.operands[0].type)) {
                        return fail(err_out, "invalid integer cast in @" + fn.name);
                    }
                    break;
                case Opcode::IntToBool:
                    if (inst.dst_vreg < 0 || inst.type != IRType::I1 ||
                        inst.operands.size() != 1 ||
                        (!is_int_type(inst.operands[0].type) &&
                         inst.operands[0].type != IRType::Ptr)) {
                        return fail(err_out, "invalid int_to_bool in @" + fn.name);
                    }
                    break;
                case Opcode::SIToFP:
                case Opcode::UIToFP:
                    if (inst.dst_vreg < 0 || inst.type != IRType::F64 ||
                        inst.operands.size() != 1 || !is_int_type(inst.operands[0].type)) {
                        return fail(err_out, "invalid int-to-float cast in @" + fn.name);
                    }
                    break;
                case Opcode::FPToSI:
                case Opcode::FPToUI:
                    if (inst.dst_vreg < 0 || !is_int_type(inst.type) ||
                        inst.operands.size() != 1 || inst.operands[0].type != IRType::F64) {
                        return fail(err_out, "invalid float-to-int cast in @" + fn.name);
                    }
                    break;
                case Opcode::FloatToBool:
                    if (inst.dst_vreg < 0 || inst.type != IRType::I1 ||
                        inst.operands.size() != 1 || inst.operands[0].type != IRType::F64) {
                        return fail(err_out, "invalid float_to_bool in @" + fn.name);
                    }
                    break;
                case Opcode::PtrToInt:
                    if (inst.dst_vreg < 0 || !is_int_type(inst.type) ||
                        inst.operands.size() != 1 || inst.operands[0].type != IRType::Ptr) {
                        return fail(err_out, "invalid ptrtoint in @" + fn.name);
                    }
                    break;
                case Opcode::IntToPtr:
                    if (inst.dst_vreg < 0 || inst.type != IRType::Ptr ||
                        inst.operands.size() != 1 || !is_int_type(inst.operands[0].type)) {
                        return fail(err_out, "invalid inttoptr in @" + fn.name);
                    }
                    break;
                case Opcode::Call:
                    if (inst.callee_name.empty()) {
                        return fail(err_out, "call with empty callee in @" + fn.name);
                    }
                    if (inst.type == IRType::Void && inst.dst_vreg >= 0) {
                        return fail(err_out, "void call cannot produce a vreg in @" + fn.name);
                    }
                    if (inst.type != IRType::Void && inst.dst_vreg < 0) {
                        return fail(err_out, "non-void call must produce a vreg in @" + fn.name);
                    }
                    break;
                case Opcode::CallIndirect:
                    if (inst.operands.empty() || inst.operands[0].type != IRType::Ptr) {
                        return fail(err_out, "call_indirect requires ptr target in @" + fn.name);
                    }
                    if (inst.type == IRType::Void && inst.dst_vreg >= 0) {
                        return fail(err_out,
                                    "void call_indirect cannot produce a vreg in @" + fn.name);
                    }
                    if (inst.type != IRType::Void && inst.dst_vreg < 0) {
                        return fail(err_out,
                                    "non-void call_indirect must produce a vreg in @" + fn.name);
                    }
                    break;
                case Opcode::Br:
                    if (!inst.operands.empty()) {
                        return fail(err_out, "br must have no operands in @" + fn.name);
                    }
                    break;
                case Opcode::CondBr:
                    if (inst.operands.size() != 1 || inst.operands[0].type != IRType::I1) {
                        return fail(err_out, "cond_br requires i1 condition in @" + fn.name);
                    }
                    break;
                case Opcode::Ret:
                    if (fn.return_type == IRType::Void) {
                        if (!inst.operands.empty()) {
                            return fail(err_out, "void function cannot return a value in @" + fn.name);
                        }
                    } else {
                        if (inst.operands.size() != 1 || inst.operands[0].type != fn.return_type) {
                            return fail(err_out, "ret type mismatch in @" + fn.name);
                        }
                    }
                    break;
            }
        }
    }

    return true;
}

}  // namespace cppc
