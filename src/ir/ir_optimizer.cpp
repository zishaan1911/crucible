#include "ir/ir_optimizer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace cppc {

namespace {

uint32_t bit_width(IRType t) {
    switch (t) {
        case IRType::I1: return 1;
        case IRType::I8: return 8;
        case IRType::I16: return 16;
        case IRType::I32: return 32;
        case IRType::I64:
        case IRType::Ptr: return 64;
        default: return 0;
    }
}

uint64_t width_mask(IRType t) {
    uint32_t w = bit_width(t);
    if (w >= 64) return ~uint64_t{0};
    if (w == 0) return 0;
    return (uint64_t{1} << w) - 1;
}

int64_t sext_value(int64_t val, IRType t) {
    uint32_t w = bit_width(t);
    if (w == 0 || w >= 64) return val;
    uint64_t u = static_cast<uint64_t>(val) & width_mask(t);
    uint64_t sign_bit = uint64_t{1} << (w - 1);
    if (u & sign_bit) {
        u |= ~width_mask(t);
    }
    return static_cast<int64_t>(u);
}

uint64_t zext_value(int64_t val, IRType t) {
    return static_cast<uint64_t>(val) & width_mask(t);
}

Operand make_int_or_bool_const(int64_t val, IRType t) {
    if (t == IRType::I1) {
        return Operand::const_bool((val & 1) != 0);
    }
    return Operand::const_int(sext_value(val, t), t);
}

std::optional<int64_t> get_const_int(const Operand& op) {
    if (op.kind == Operand::Kind::ConstInt) return op.int_val;
    if (op.kind == Operand::Kind::ConstBool) return op.bool_val ? 1 : 0;
    return std::nullopt;
}

std::optional<double> get_const_float(const Operand& op) {
    if (op.kind == Operand::Kind::ConstFloat) return op.float_val;
    return std::nullopt;
}

bool operands_equal(const Operand& a, const Operand& b) {
    if (a.kind != b.kind || a.type != b.type) return false;
    switch (a.kind) {
        case Operand::Kind::None: return true;
        case Operand::Kind::VReg: return a.vreg_id == b.vreg_id;
        case Operand::Kind::ConstInt: return a.int_val == b.int_val;
        case Operand::Kind::ConstBool: return a.bool_val == b.bool_val;
        case Operand::Kind::ConstFloat: return a.float_val == b.float_val;
    }
    return false;
}

void replace_all_uses(IRFunction& fn, uint32_t old_vreg, const Operand& replacement) {
    for (auto& bb : fn.blocks) {
        for (auto& inst : bb.insts) {
            for (auto& op : inst.operands) {
                if (op.is_vreg() && op.vreg_id == old_vreg) {
                    op = replacement;
                }
            }
        }
    }
}

bool is_side_effecting(const Instruction& inst) {
    switch (inst.op) {
        case Opcode::Store:
        case Opcode::Memcpy:
        case Opcode::Call:
        case Opcode::CallIndirect:
        case Opcode::Br:
        case Opcode::CondBr:
        case Opcode::Ret:
            return true;
        case Opcode::SDiv:
        case Opcode::UDiv:
        case Opcode::SRem:
        case Opcode::URem: {
            if (inst.operands.size() == 2) {
                auto dv = get_const_int(inst.operands[1]);
                if (dv && *dv != 0) {
                    if ((inst.op == Opcode::SDiv || inst.op == Opcode::SRem) && *dv == -1) {
                        return true;
                    }
                    return false;
                }
            }
            return true;
        }
        default:
            return false;
    }
}

bool promote_allocas(IRFunction& fn) {
    bool changed = false;

    struct AllocaInfo {
        bool valid = false;
        size_t def_block = 0;
        std::vector<std::pair<size_t, size_t>> stores;
        std::vector<std::pair<size_t, size_t>> loads;
    };

    std::unordered_map<uint32_t, AllocaInfo> allocas;
    for (size_t bi = 0; bi < fn.blocks.size(); ++bi) {
        for (size_t ii = 0; ii < fn.blocks[bi].insts.size(); ++ii) {
            const auto& inst = fn.blocks[bi].insts[ii];
            if (inst.op == Opcode::Alloca && inst.dst_vreg >= 0 && inst.alloc_size <= 8) {
                AllocaInfo info;
                info.valid = true;
                info.def_block = bi;
                allocas[static_cast<uint32_t>(inst.dst_vreg)] = std::move(info);
            }
        }
    }
    if (allocas.empty()) return false;

    for (size_t bi = 0; bi < fn.blocks.size(); ++bi) {
        const auto& bb = fn.blocks[bi];
        for (size_t ii = 0; ii < bb.insts.size(); ++ii) {
            const auto& inst = bb.insts[ii];
            for (size_t oi = 0; oi < inst.operands.size(); ++oi) {
                const auto& op = inst.operands[oi];
                if (!op.is_vreg()) continue;
                auto it = allocas.find(op.vreg_id);
                if (it == allocas.end() || !it->second.valid) continue;
                if (oi == 0 && inst.op == Opcode::Load) {
                    it->second.loads.emplace_back(bi, ii);
                } else if (oi == 0 && inst.op == Opcode::Store) {
                    it->second.stores.emplace_back(bi, ii);
                } else {
                    it->second.valid = false;
                }
            }
        }
    }

    // Pass A: Block-local store-to-load forwarding and redundant unread store elimination.
    for (size_t bi = 0; bi < fn.blocks.size(); ++bi) {
        auto& insts = fn.blocks[bi].insts;
        std::unordered_map<uint32_t, Operand> known_val;
        std::unordered_map<uint32_t, size_t> unread_store_idx;
        std::vector<bool> remove_inst(insts.size(), false);

        for (size_t ii = 0; ii < insts.size(); ++ii) {
            const auto& inst = insts[ii];
            if (inst.op == Opcode::Store && inst.operands[0].is_vreg()) {
                uint32_t av = inst.operands[0].vreg_id;
                auto ait = allocas.find(av);
                if (ait != allocas.end() && ait->second.valid) {
                    auto us = unread_store_idx.find(av);
                    if (us != unread_store_idx.end()) {
                        remove_inst[us->second] = true;
                        changed = true;
                    }
                    known_val[av] = inst.operands[1];
                    unread_store_idx[av] = ii;
                }
            } else if (inst.op == Opcode::Load && inst.dst_vreg >= 0 && inst.operands[0].is_vreg()) {
                uint32_t av = inst.operands[0].vreg_id;
                auto ait = allocas.find(av);
                if (ait != allocas.end() && ait->second.valid) {
                    auto kit = known_val.find(av);
                    if (kit != known_val.end() && kit->second.type == inst.type) {
                        uint32_t ld_vreg = static_cast<uint32_t>(inst.dst_vreg);
                        Operand repl = kit->second;
                        replace_all_uses(fn, ld_vreg, repl);
                        for (auto& [k_av, kv] : known_val) {
                            (void)k_av;
                            if (kv.is_vreg() && kv.vreg_id == ld_vreg) kv = repl;
                        }
                        remove_inst[ii] = true;
                        changed = true;
                    } else {
                        unread_store_idx.erase(av);
                    }
                }
            }
        }
        bool any_rem = std::any_of(remove_inst.begin(), remove_inst.end(),
                                   [](bool r) { return r; });
        if (any_rem) {
            std::vector<Instruction> filtered;
            filtered.reserve(insts.size());
            for (size_t ii = 0; ii < insts.size(); ++ii) {
                if (!remove_inst[ii]) filtered.push_back(std::move(insts[ii]));
            }
            insts = std::move(filtered);
        }
    }

    // Re-collect store/load sites for Pass B (single-store entry-block promotion) and C (dead alloca).
    for (auto& [av, info] : allocas) {
        (void)av;
        info.stores.clear();
        info.loads.clear();
    }
    for (size_t bi = 0; bi < fn.blocks.size(); ++bi) {
        const auto& bb = fn.blocks[bi];
        for (size_t ii = 0; ii < bb.insts.size(); ++ii) {
            const auto& inst = bb.insts[ii];
            if (inst.op == Opcode::Load && inst.operands[0].is_vreg()) {
                auto it = allocas.find(inst.operands[0].vreg_id);
                if (it != allocas.end() && it->second.valid) {
                    it->second.loads.emplace_back(bi, ii);
                }
            } else if (inst.op == Opcode::Store && inst.operands[0].is_vreg()) {
                auto it = allocas.find(inst.operands[0].vreg_id);
                if (it != allocas.end() && it->second.valid) {
                    it->second.stores.emplace_back(bi, ii);
                }
            }
        }
    }

    std::unordered_set<uint32_t> dead_allocas;
    std::vector<std::pair<size_t, size_t>> loads_to_erase;
    for (const auto& [av, info] : allocas) {
        if (!info.valid) continue;
        if (info.loads.empty()) {
            dead_allocas.insert(av);
            continue;
        }
        if (info.stores.size() == 1 && info.stores[0].first == 0) {
            size_t store_ii = info.stores[0].second;
            Operand stored = fn.blocks[0].insts[store_ii].operands[1];
            bool all_ok = true;
            for (const auto& [lbi, lii] : info.loads) {
                if (lbi == 0 && lii < store_ii) {
                    all_ok = false;
                    break;
                }
                if (fn.blocks[lbi].insts[lii].type != stored.type) {
                    all_ok = false;
                    break;
                }
            }
            if (all_ok) {
                for (const auto& [lbi, lii] : info.loads) {
                    uint32_t ld_vreg =
                        static_cast<uint32_t>(fn.blocks[lbi].insts[lii].dst_vreg);
                    replace_all_uses(fn, ld_vreg, stored);
                    loads_to_erase.emplace_back(lbi, lii);
                }
                dead_allocas.insert(av);
                changed = true;
            }
        }
    }

    if (!loads_to_erase.empty() || !dead_allocas.empty()) {
        std::unordered_map<size_t, std::unordered_set<size_t>> erase_by_block;
        for (const auto& [bi, ii] : loads_to_erase) {
            erase_by_block[bi].insert(ii);
        }
        for (size_t bi = 0; bi < fn.blocks.size(); ++bi) {
            auto& insts = fn.blocks[bi].insts;
            auto ebit = erase_by_block.find(bi);
            std::vector<Instruction> filtered;
            filtered.reserve(insts.size());
            for (size_t ii = 0; ii < insts.size(); ++ii) {
                const auto& inst = insts[ii];
                if (ebit != erase_by_block.end() && ebit->second.count(ii)) {
                    changed = true;
                    continue;
                }
                if (inst.op == Opcode::Alloca && inst.dst_vreg >= 0 &&
                    dead_allocas.count(static_cast<uint32_t>(inst.dst_vreg))) {
                    changed = true;
                    continue;
                }
                if (inst.op == Opcode::Store && inst.operands[0].is_vreg() &&
                    dead_allocas.count(inst.operands[0].vreg_id)) {
                    changed = true;
                    continue;
                }
                filtered.push_back(std::move(insts[ii]));
            }
            insts = std::move(filtered);
        }
    }

    return changed;
}

bool fold_and_simplify(IRFunction& fn) {
    bool changed = false;

    for (auto& bb : fn.blocks) {
        std::vector<Instruction> kept;
        kept.reserve(bb.insts.size());
        std::vector<std::pair<uint32_t, Operand>> replacements;

        for (auto& inst : bb.insts) {
            auto apply_repls = [&](Operand& op) {
                if (!op.is_vreg()) return;
                for (const auto& [ov, rep] : replacements) {
                    if (op.is_vreg() && op.vreg_id == ov) op = rep;
                }
            };
            for (auto& op : inst.operands) apply_repls(op);

            if (inst.op == Opcode::CondBr && !inst.operands.empty()) {
                if (auto cv = get_const_int(inst.operands[0])) {
                    inst.op = Opcode::Br;
                    inst.operands.clear();
                    inst.target_true = (*cv != 0) ? inst.target_true : inst.target_false;
                    inst.target_false = -1;
                    changed = true;
                } else if (inst.target_true == inst.target_false) {
                    inst.op = Opcode::Br;
                    inst.operands.clear();
                    inst.target_false = -1;
                    changed = true;
                }
                kept.push_back(std::move(inst));
                continue;
            }

            if (inst.dst_vreg < 0) {
                kept.push_back(std::move(inst));
                continue;
            }

            uint32_t dst = static_cast<uint32_t>(inst.dst_vreg);
            std::optional<Operand> folded;

            // Unary constant fold
            if (inst.operands.size() == 1) {
                auto c0 = get_const_int(inst.operands[0]);
                auto f0 = get_const_float(inst.operands[0]);
                switch (inst.op) {
                    case Opcode::Neg:
                        if (c0) {
                            uint64_t r = uint64_t{0} - static_cast<uint64_t>(*c0);
                            folded = make_int_or_bool_const(static_cast<int64_t>(r), inst.type);
                        }
                        break;
                    case Opcode::BitNot:
                        if (c0) {
                            folded = make_int_or_bool_const(~(*c0), inst.type);
                        }
                        break;
                    case Opcode::FNeg:
                        if (f0) folded = Operand::const_float(-(*f0));
                        break;
                    case Opcode::ZExt:
                        if (c0) {
                            uint64_t uv = zext_value(*c0, inst.operands[0].type);
                            folded = make_int_or_bool_const(static_cast<int64_t>(uv), inst.type);
                        }
                        break;
                    case Opcode::SExt:
                        if (c0) {
                            int64_t sv = sext_value(*c0, inst.operands[0].type);
                            folded = make_int_or_bool_const(sv, inst.type);
                        }
                        break;
                    case Opcode::Trunc:
                        if (c0) {
                            uint64_t uv = static_cast<uint64_t>(*c0) & width_mask(inst.type);
                            folded = make_int_or_bool_const(static_cast<int64_t>(uv), inst.type);
                        }
                        break;
                    case Opcode::IntToBool:
                        if (c0) {
                            uint64_t uv = zext_value(*c0, inst.operands[0].type);
                            folded = Operand::const_bool(uv != 0);
                        }
                        break;
                    case Opcode::SIToFP:
                        if (c0) {
                            int64_t sv = sext_value(*c0, inst.operands[0].type);
                            folded = Operand::const_float(static_cast<double>(sv));
                        }
                        break;
                    case Opcode::UIToFP:
                        if (c0) {
                            uint64_t uv = zext_value(*c0, inst.operands[0].type);
                            folded = Operand::const_float(static_cast<double>(uv));
                        }
                        break;
                    case Opcode::FPToSI:
                        if (f0 && std::isfinite(*f0) && *f0 >= -0x1p63 && *f0 < 0x1p63) {
                            int64_t sv = static_cast<int64_t>(*f0);
                            folded = make_int_or_bool_const(sv, inst.type);
                        }
                        break;
                    case Opcode::FPToUI:
                        if (f0 && std::isfinite(*f0) && *f0 >= 0.0 && *f0 < 0x1p64) {
                            uint64_t uv = static_cast<uint64_t>(*f0);
                            folded = make_int_or_bool_const(static_cast<int64_t>(uv), inst.type);
                        }
                        break;
                    case Opcode::FloatToBool:
                        if (f0) folded = Operand::const_bool(*f0 != 0.0);
                        break;
                    default:
                        break;
                }
            }

            // Binary constant folding & algebraic simplification
            if (!folded && inst.operands.size() == 2) {
                const Operand& lhs = inst.operands[0];
                const Operand& rhs = inst.operands[1];
                auto lc = get_const_int(lhs);
                auto rc = get_const_int(rhs);
                auto lf = get_const_float(lhs);
                auto rf = get_const_float(rhs);

                if (lc && rc) {
                    uint32_t w = bit_width(inst.type);
                    int64_t ls = sext_value(*lc, lhs.type);
                    int64_t rs = sext_value(*rc, rhs.type);
                    uint64_t lu = zext_value(*lc, lhs.type);
                    uint64_t ru = zext_value(*rc, rhs.type);
                    switch (inst.op) {
                        case Opcode::Add:
                            folded = make_int_or_bool_const(static_cast<int64_t>(lu + ru),
                                                            inst.type);
                            break;
                        case Opcode::Sub:
                            folded = make_int_or_bool_const(static_cast<int64_t>(lu - ru),
                                                            inst.type);
                            break;
                        case Opcode::Mul:
                            folded = make_int_or_bool_const(static_cast<int64_t>(lu * ru),
                                                            inst.type);
                            break;
                        case Opcode::SDiv:
                            if (rs != 0 &&
                                !(rs == -1 && ls == sext_value(std::numeric_limits<int64_t>::min(),
                                                               inst.type))) {
                                folded = make_int_or_bool_const(ls / rs, inst.type);
                            }
                            break;
                        case Opcode::UDiv:
                            if (ru != 0) {
                                folded = make_int_or_bool_const(static_cast<int64_t>(lu / ru),
                                                                inst.type);
                            }
                            break;
                        case Opcode::SRem:
                            if (rs != 0 &&
                                !(rs == -1 && ls == sext_value(std::numeric_limits<int64_t>::min(),
                                                               inst.type))) {
                                folded = make_int_or_bool_const(ls % rs, inst.type);
                            }
                            break;
                        case Opcode::URem:
                            if (ru != 0) {
                                folded = make_int_or_bool_const(static_cast<int64_t>(lu % ru),
                                                                inst.type);
                            }
                            break;
                        case Opcode::And:
                            folded = make_int_or_bool_const(static_cast<int64_t>(lu & ru),
                                                            inst.type);
                            break;
                        case Opcode::Or:
                            folded = make_int_or_bool_const(static_cast<int64_t>(lu | ru),
                                                            inst.type);
                            break;
                        case Opcode::Xor:
                            folded = make_int_or_bool_const(static_cast<int64_t>(lu ^ ru),
                                                            inst.type);
                            break;
                        case Opcode::Shl:
                            if (ru < w) {
                                folded = make_int_or_bool_const(static_cast<int64_t>(lu << ru),
                                                                inst.type);
                            }
                            break;
                        case Opcode::AShr:
                            if (ru < w) {
                                folded = make_int_or_bool_const(ls >> ru, inst.type);
                            }
                            break;
                        case Opcode::LShr:
                            if (ru < w) {
                                folded = make_int_or_bool_const(static_cast<int64_t>(lu >> ru),
                                                                inst.type);
                            }
                            break;
                        case Opcode::ICmpEq: folded = Operand::const_bool(lu == ru); break;
                        case Opcode::ICmpNe: folded = Operand::const_bool(lu != ru); break;
                        case Opcode::ICmpSLt: folded = Operand::const_bool(ls < rs); break;
                        case Opcode::ICmpSLe: folded = Operand::const_bool(ls <= rs); break;
                        case Opcode::ICmpSGt: folded = Operand::const_bool(ls > rs); break;
                        case Opcode::ICmpSGe: folded = Operand::const_bool(ls >= rs); break;
                        case Opcode::ICmpULt: folded = Operand::const_bool(lu < ru); break;
                        case Opcode::ICmpULe: folded = Operand::const_bool(lu <= ru); break;
                        case Opcode::ICmpUGt: folded = Operand::const_bool(lu > ru); break;
                        case Opcode::ICmpUGe: folded = Operand::const_bool(lu >= ru); break;
                        default: break;
                    }
                } else if (lf && rf) {
                    switch (inst.op) {
                        case Opcode::FAdd: folded = Operand::const_float(*lf + *rf); break;
                        case Opcode::FSub: folded = Operand::const_float(*lf - *rf); break;
                        case Opcode::FMul: folded = Operand::const_float(*lf * *rf); break;
                        case Opcode::FDiv:
                            if (*rf != 0.0) folded = Operand::const_float(*lf / *rf);
                            break;
                        case Opcode::FCmpEq: folded = Operand::const_bool(*lf == *rf); break;
                        case Opcode::FCmpNe: folded = Operand::const_bool(*lf != *rf); break;
                        case Opcode::FCmpLt: folded = Operand::const_bool(*lf < *rf); break;
                        case Opcode::FCmpLe: folded = Operand::const_bool(*lf <= *rf); break;
                        case Opcode::FCmpGt: folded = Operand::const_bool(*lf > *rf); break;
                        case Opcode::FCmpGe: folded = Operand::const_bool(*lf >= *rf); break;
                        default: break;
                    }
                }

                // Algebraic identities (non-constant or mixed operands)
                if (!folded) {
                    switch (inst.op) {
                        case Opcode::Add:
                            if (rc && *rc == 0 && lhs.type == inst.type) folded = lhs;
                            else if (lc && *lc == 0 && rhs.type == inst.type) folded = rhs;
                            break;
                        case Opcode::Sub:
                            if (rc && *rc == 0 && lhs.type == inst.type) folded = lhs;
                            else if (operands_equal(lhs, rhs))
                                folded = make_int_or_bool_const(0, inst.type);
                            break;
                        case Opcode::Mul:
                            if ((rc && *rc == 0) || (lc && *lc == 0))
                                folded = make_int_or_bool_const(0, inst.type);
                            else if (rc && *rc == 1 && lhs.type == inst.type) folded = lhs;
                            else if (lc && *lc == 1 && rhs.type == inst.type) folded = rhs;
                            break;
                        case Opcode::SDiv:
                        case Opcode::UDiv:
                            if (rc && *rc == 1 && lhs.type == inst.type) folded = lhs;
                            break;
                        case Opcode::And:
                            if ((rc && *rc == 0) || (lc && *lc == 0))
                                folded = make_int_or_bool_const(0, inst.type);
                            else if (operands_equal(lhs, rhs) && lhs.type == inst.type)
                                folded = lhs;
                            break;
                        case Opcode::Or:
                            if (rc && *rc == 0 && lhs.type == inst.type) folded = lhs;
                            else if (lc && *lc == 0 && rhs.type == inst.type) folded = rhs;
                            else if (operands_equal(lhs, rhs) && lhs.type == inst.type)
                                folded = lhs;
                            break;
                        case Opcode::Xor:
                            if (rc && *rc == 0 && lhs.type == inst.type) folded = lhs;
                            else if (lc && *lc == 0 && rhs.type == inst.type) folded = rhs;
                            else if (operands_equal(lhs, rhs))
                                folded = make_int_or_bool_const(0, inst.type);
                            break;
                        case Opcode::Shl:
                        case Opcode::AShr:
                        case Opcode::LShr:
                            if (rc && *rc == 0 && lhs.type == inst.type) folded = lhs;
                            break;
                        case Opcode::PtrAdd:
                            if (rc && *rc == 0 && lhs.type == IRType::Ptr) folded = lhs;
                            break;
                        default:
                            break;
                    }
                }
            }

            if (folded && folded->type == inst.type) {
                replacements.emplace_back(dst, *folded);
                changed = true;
                continue;
            }
            kept.push_back(std::move(inst));
        }

        bb.insts = std::move(kept);
        for (const auto& [old_v, rep] : replacements) {
            replace_all_uses(fn, old_v, rep);
        }
    }

    return changed;
}

bool eliminate_dead_code(IRFunction& fn) {
    bool any_changed = false;
    bool progress = true;
    while (progress) {
        progress = false;
        std::vector<uint32_t> use_count(fn.next_vreg, 0);
        for (const auto& bb : fn.blocks) {
            for (const auto& inst : bb.insts) {
                for (const auto& op : inst.operands) {
                    if (op.is_vreg() && op.vreg_id < fn.next_vreg) {
                        ++use_count[op.vreg_id];
                    }
                }
            }
        }
        for (auto& bb : fn.blocks) {
            std::vector<Instruction> kept;
            kept.reserve(bb.insts.size());
            for (auto& inst : bb.insts) {
                if (inst.dst_vreg >= 0 && !is_side_effecting(inst) &&
                    static_cast<uint32_t>(inst.dst_vreg) < fn.next_vreg &&
                    use_count[static_cast<uint32_t>(inst.dst_vreg)] == 0) {
                    progress = true;
                    any_changed = true;
                    continue;
                }
                kept.push_back(std::move(inst));
            }
            bb.insts = std::move(kept);
        }
    }
    return any_changed;
}

bool simplify_cfg(IRFunction& fn) {
    if (fn.blocks.empty()) return false;
    bool changed = false;

    // 1. Thread trivial jump-only blocks (b != 0).
    auto resolve_target = [&](int32_t target) -> int32_t {
        size_t steps = 0;
        while (target > 0 && static_cast<size_t>(target) < fn.blocks.size() &&
               steps < fn.blocks.size()) {
            const auto& tb = fn.blocks[static_cast<size_t>(target)];
            if (tb.insts.size() == 1 && tb.insts[0].op == Opcode::Br &&
                tb.insts[0].target_true != target) {
                target = tb.insts[0].target_true;
                ++steps;
            } else {
                break;
            }
        }
        return target;
    };

    for (auto& bb : fn.blocks) {
        if (bb.insts.empty()) continue;
        auto& term = bb.insts.back();
        if (term.op == Opcode::Br) {
            int32_t nt = resolve_target(term.target_true);
            if (nt != term.target_true) {
                term.target_true = nt;
                changed = true;
            }
        } else if (term.op == Opcode::CondBr) {
            int32_t nt = resolve_target(term.target_true);
            int32_t nf = resolve_target(term.target_false);
            if (nt != term.target_true || nf != term.target_false) {
                term.target_true = nt;
                term.target_false = nf;
                changed = true;
            }
            if (term.target_true == term.target_false) {
                term.op = Opcode::Br;
                term.operands.clear();
                term.target_false = -1;
                changed = true;
            }
        }
    }

    // 2. Merge single-predecessor straight-line chains a -> b (b != 0).
    bool merged = true;
    while (merged) {
        merged = false;
        std::vector<size_t> pred_count(fn.blocks.size(), 0);
        for (const auto& bb : fn.blocks) {
            if (bb.insts.empty()) continue;
            const auto& term = bb.insts.back();
            if (term.op == Opcode::Br && term.target_true >= 0 &&
                static_cast<size_t>(term.target_true) < fn.blocks.size()) {
                ++pred_count[static_cast<size_t>(term.target_true)];
            } else if (term.op == Opcode::CondBr) {
                if (term.target_true >= 0 &&
                    static_cast<size_t>(term.target_true) < fn.blocks.size()) {
                    ++pred_count[static_cast<size_t>(term.target_true)];
                }
                if (term.target_false >= 0 &&
                    static_cast<size_t>(term.target_false) < fn.blocks.size()) {
                    ++pred_count[static_cast<size_t>(term.target_false)];
                }
            }
        }
        for (size_t a = 0; a < fn.blocks.size(); ++a) {
            auto& ba = fn.blocks[a];
            if (ba.insts.empty()) continue;
            const auto& term = ba.insts.back();
            if (term.op == Opcode::Br && term.target_true > 0) {
                size_t b = static_cast<size_t>(term.target_true);
                if (b < fn.blocks.size() && b != a && pred_count[b] == 1 &&
                    !fn.blocks[b].insts.empty()) {
                    ba.insts.pop_back();
                    for (auto& inst : fn.blocks[b].insts) {
                        ba.insts.push_back(std::move(inst));
                    }
                    fn.blocks[b].insts.clear();
                    merged = true;
                    changed = true;
                    break;
                }
            }
        }
    }

    // 3. Remove unreachable blocks and compact block IDs.
    std::vector<bool> reachable(fn.blocks.size(), false);
    std::vector<size_t> work{0};
    reachable[0] = true;
    while (!work.empty()) {
        size_t u = work.back();
        work.pop_back();
        if (fn.blocks[u].insts.empty()) continue;
        const auto& term = fn.blocks[u].insts.back();
        auto visit = [&](int32_t t) {
            if (t >= 0 && static_cast<size_t>(t) < fn.blocks.size() && !reachable[t]) {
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

    bool need_compact = false;
    for (size_t i = 0; i < fn.blocks.size(); ++i) {
        if (!reachable[i]) {
            need_compact = true;
            changed = true;
            break;
        }
    }
    if (need_compact) {
        std::vector<int32_t> remap(fn.blocks.size(), -1);
        std::vector<BasicBlock> new_blocks;
        new_blocks.reserve(fn.blocks.size());
        for (size_t i = 0; i < fn.blocks.size(); ++i) {
            if (!reachable[i]) continue;
            remap[i] = static_cast<int32_t>(new_blocks.size());
            BasicBlock nb = std::move(fn.blocks[i]);
            nb.id = static_cast<uint32_t>(remap[i]);
            new_blocks.push_back(std::move(nb));
        }
        for (auto& bb : new_blocks) {
            if (bb.insts.empty()) continue;
            auto& term = bb.insts.back();
            if (term.op == Opcode::Br) {
                term.target_true = remap[static_cast<size_t>(term.target_true)];
            } else if (term.op == Opcode::CondBr) {
                term.target_true = remap[static_cast<size_t>(term.target_true)];
                term.target_false = remap[static_cast<size_t>(term.target_false)];
            }
        }
        fn.blocks = std::move(new_blocks);
    }

    return changed;
}

}  // namespace

void IROptimizer::optimize(IRModule& mod) {
    for (auto& fn : mod.functions) {
        if (!fn.is_declaration) {
            optimize_function(fn);
        }
    }
}

void IROptimizer::optimize_function(IRFunction& fn) {
    if (fn.is_declaration || fn.blocks.empty()) return;
    for (int iter = 0; iter < 8; ++iter) {
        bool c = false;
        c |= promote_allocas(fn);
        c |= fold_and_simplify(fn);
        c |= eliminate_dead_code(fn);
        c |= simplify_cfg(fn);
        if (!c) break;
    }
}

}  // namespace cppc
