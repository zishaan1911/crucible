#include "codegen/x64_emitter.hpp"

#include <algorithm>
#include <sstream>

namespace cppc {

namespace {

uint32_t align_up(uint32_t val, uint32_t align) {
    if (align == 0) return val;
    uint32_t rem = val % align;
    return rem == 0 ? val : (val + align - rem);
}

const char* reg64_for_arg(size_t idx) {
    switch (idx) {
        case 0: return "rcx";
        case 1: return "rdx";
        case 2: return "r8";
        case 3: return "r9";
        default: return nullptr;
    }
}

const char* reg32_for_arg(size_t idx) {
    switch (idx) {
        case 0: return "ecx";
        case 1: return "edx";
        case 2: return "r8d";
        case 3: return "r9d";
        default: return nullptr;
    }
}

const char* reg8_for_arg(size_t idx) {
    switch (idx) {
        case 0: return "cl";
        case 1: return "dl";
        case 2: return "r8b";
        case 3: return "r9b";
        default: return nullptr;
    }
}

}  // namespace

std::string X64Emitter::emit_module(const IRModule& mod) {
    std::ostringstream ss;
    emit_module(mod, ss);
    return ss.str();
}

void X64Emitter::emit_module(const IRModule& mod, std::ostream& os) {
    X64Emitter emitter(os);
    os << ".intel_syntax noprefix\n";
    os << ".text\n\n";

    for (size_t i = 0; i < mod.functions.size(); ++i) {
        const auto& fn = mod.functions[i];
        if (fn.is_declaration) {
            continue;
        }
        emitter.emit_function(fn, i);
        os << "\n";
    }
}

std::string X64Emitter::block_label(size_t fn_index, const IRFunction& fn, int32_t bb_id) const {
    return ".Lfn" + std::to_string(fn_index) + "_bb" + std::to_string(bb_id) + "_" +
           fn.blocks[static_cast<size_t>(bb_id)].label;
}

X64Emitter::FrameLayout X64Emitter::compute_frame_layout(const IRFunction& fn) const {
    FrameLayout layout;
    layout.vreg_rbp_offset.assign(fn.next_vreg, 0);
    layout.alloca_rbp_offset.assign(fn.next_vreg, 0);

    uint32_t cursor = 0;
    size_t max_call_args = 0;

    // Assign space for all Alloca buffers
    for (const auto& bb : fn.blocks) {
        for (const auto& inst : bb.insts) {
            if (inst.op == Opcode::Alloca && inst.dst_vreg >= 0) {
                uint32_t sz = std::max<uint32_t>(inst.alloc_size, 8);
                uint32_t al = std::max<uint32_t>(inst.alloc_align, 8);
                cursor = align_up(cursor + sz, al);
                layout.alloca_rbp_offset[static_cast<size_t>(inst.dst_vreg)] =
                    static_cast<int32_t>(cursor);
            } else if (inst.op == Opcode::Call) {
                max_call_args = std::max(max_call_args, inst.operands.size());
            }
        }
    }

    // Assign 8-byte spill slot for every VReg
    for (uint32_t v = 0; v < fn.next_vreg; ++v) {
        cursor = align_up(cursor + 8, 8);
        layout.vreg_rbp_offset[v] = static_cast<int32_t>(cursor);
    }

    // Win64 outgoing call area: 32-byte shadow space + stack args beyond 4
    uint32_t outgoing_bytes = 32;
    if (max_call_args > 4) {
        outgoing_bytes += static_cast<uint32_t>((max_call_args - 4) * 8);
    }

    layout.frame_size = align_up(cursor + outgoing_bytes, 16);
    if (layout.frame_size < 32) {
        layout.frame_size = 32;
    }
    return layout;
}

void X64Emitter::load_operand_to_reg(const Operand& op, const char* reg64, const char* reg32,
                                     const char* reg8, const FrameLayout& frame) {
    if (op.kind == Operand::Kind::ConstBool) {
        os_ << "  mov " << reg32 << ", " << (op.bool_val ? 1 : 0) << "\n";
        return;
    }
    if (op.kind == Operand::Kind::ConstInt) {
        if (op.type == IRType::I64 || op.type == IRType::Ptr ||
            op.int_val < INT32_MIN || op.int_val > INT32_MAX) {
            os_ << "  mov " << reg64 << ", " << op.int_val << "\n";
        } else {
            os_ << "  mov " << reg32 << ", " << static_cast<int32_t>(op.int_val) << "\n";
        }
        return;
    }
    if (op.kind == Operand::Kind::VReg) {
        int32_t off = frame.vreg_rbp_offset[op.vreg_id];
        switch (op.type) {
            case IRType::I1:
            case IRType::I8:
                os_ << "  movzx " << reg32 << ", BYTE PTR [rbp - " << off << "]\n";
                (void)reg8;
                break;
            case IRType::I16:
                os_ << "  movsx " << reg32 << ", WORD PTR [rbp - " << off << "]\n";
                break;
            case IRType::I32:
                os_ << "  mov " << reg32 << ", DWORD PTR [rbp - " << off << "]\n";
                break;
            case IRType::I64:
            case IRType::Ptr:
                os_ << "  mov " << reg64 << ", QWORD PTR [rbp - " << off << "]\n";
                break;
            default:
                os_ << "  mov " << reg32 << ", DWORD PTR [rbp - " << off << "]\n";
                break;
        }
    }
}

void X64Emitter::store_reg_to_vreg(uint32_t vreg_id, IRType t, const char* reg64, const char* reg32,
                                   const char* reg8, const FrameLayout& frame) {
    int32_t off = frame.vreg_rbp_offset[vreg_id];
    switch (t) {
        case IRType::I1:
        case IRType::I8:
            os_ << "  mov BYTE PTR [rbp - " << off << "], " << reg8 << "\n";
            break;
        case IRType::I16:
            os_ << "  mov DWORD PTR [rbp - " << off << "], " << reg32 << "\n";
            break;
        case IRType::I32:
            os_ << "  mov DWORD PTR [rbp - " << off << "], " << reg32 << "\n";
            break;
        case IRType::I64:
        case IRType::Ptr:
            os_ << "  mov QWORD PTR [rbp - " << off << "], " << reg64 << "\n";
            break;
        default:
            break;
    }
}

void X64Emitter::emit_function(const IRFunction& fn, size_t fn_index) {
    FrameLayout frame = compute_frame_layout(fn);

    os_ << ".globl " << fn.name << "\n";
    os_ << fn.name << ":\n";
    os_ << "  push rbp\n";
    os_ << "  mov rbp, rsp\n";
    os_ << "  sub rsp, " << frame.frame_size << "\n";

    // Store incoming Win64 arguments into parameter vreg slots
    for (size_t i = 0; i < fn.params.size(); ++i) {
        const auto& p = fn.params[i];
        if (i < 4) {
            store_reg_to_vreg(p.vreg_id, p.type, reg64_for_arg(i), reg32_for_arg(i),
                              reg8_for_arg(i), frame);
        } else {
            int32_t caller_off = 48 + static_cast<int32_t>((i - 4) * 8);
            os_ << "  mov rax, QWORD PTR [rbp + " << caller_off << "]\n";
            store_reg_to_vreg(p.vreg_id, p.type, "rax", "eax", "al", frame);
        }
    }

    for (const auto& bb : fn.blocks) {
        os_ << block_label(fn_index, fn, static_cast<int32_t>(bb.id)) << ":\n";
        for (const auto& inst : bb.insts) {
            emit_instruction(inst, fn, fn_index, frame);
        }
    }
}

void X64Emitter::emit_instruction(const Instruction& inst, const IRFunction& fn, size_t fn_index,
                                  const FrameLayout& frame) {
    switch (inst.op) {
        case Opcode::Alloca: {
            uint32_t dst = static_cast<uint32_t>(inst.dst_vreg);
            int32_t buf_off = frame.alloca_rbp_offset[dst];
            os_ << "  lea rax, [rbp - " << buf_off << "]\n";
            store_reg_to_vreg(dst, IRType::Ptr, "rax", "eax", "al", frame);
            break;
        }
        case Opcode::Load: {
            load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            uint32_t dst = static_cast<uint32_t>(inst.dst_vreg);
            switch (inst.type) {
                case IRType::I1:
                case IRType::I8:
                    os_ << "  movzx ecx, BYTE PTR [rax]\n";
                    store_reg_to_vreg(dst, inst.type, "rcx", "ecx", "cl", frame);
                    break;
                case IRType::I32:
                    os_ << "  mov ecx, DWORD PTR [rax]\n";
                    store_reg_to_vreg(dst, inst.type, "rcx", "ecx", "cl", frame);
                    break;
                case IRType::I64:
                case IRType::Ptr:
                    os_ << "  mov rcx, QWORD PTR [rax]\n";
                    store_reg_to_vreg(dst, inst.type, "rcx", "ecx", "cl", frame);
                    break;
                default:
                    os_ << "  mov ecx, DWORD PTR [rax]\n";
                    store_reg_to_vreg(dst, inst.type, "rcx", "ecx", "cl", frame);
                    break;
            }
            break;
        }
        case Opcode::Store: {
            load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            load_operand_to_reg(inst.operands[1], "rcx", "ecx", "cl", frame);
            IRType val_t = inst.operands[1].type;
            switch (val_t) {
                case IRType::I1:
                case IRType::I8:
                    os_ << "  mov BYTE PTR [rax], cl\n";
                    break;
                case IRType::I32:
                    os_ << "  mov DWORD PTR [rax], ecx\n";
                    break;
                case IRType::I64:
                case IRType::Ptr:
                    os_ << "  mov QWORD PTR [rax], rcx\n";
                    break;
                default:
                    os_ << "  mov DWORD PTR [rax], ecx\n";
                    break;
            }
            break;
        }
        case Opcode::Add:
        case Opcode::Sub:
        case Opcode::Mul:
        case Opcode::And:
        case Opcode::Or:
        case Opcode::Xor: {
            load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            load_operand_to_reg(inst.operands[1], "rcx", "ecx", "cl", frame);
            const char* mnem = "add";
            if (inst.op == Opcode::Sub) mnem = "sub";
            else if (inst.op == Opcode::Mul) mnem = "imul";
            else if (inst.op == Opcode::And) mnem = "and";
            else if (inst.op == Opcode::Or) mnem = "or";
            else if (inst.op == Opcode::Xor) mnem = "xor";
            if (inst.type == IRType::I64) {
                os_ << "  " << mnem << " rax, rcx\n";
            } else {
                os_ << "  " << mnem << " eax, ecx\n";
            }
            store_reg_to_vreg(static_cast<uint32_t>(inst.dst_vreg), inst.type, "rax", "eax", "al",
                              frame);
            break;
        }
        case Opcode::SDiv:
        case Opcode::SRem: {
            load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            load_operand_to_reg(inst.operands[1], "rcx", "ecx", "cl", frame);
            if (inst.type == IRType::I64) {
                os_ << "  cqo\n";
                os_ << "  idiv rcx\n";
            } else {
                os_ << "  cdq\n";
                os_ << "  idiv ecx\n";
            }
            if (inst.op == Opcode::SDiv) {
                store_reg_to_vreg(static_cast<uint32_t>(inst.dst_vreg), inst.type, "rax", "eax",
                                  "al", frame);
            } else {
                store_reg_to_vreg(static_cast<uint32_t>(inst.dst_vreg), inst.type, "rdx", "edx",
                                  "dl", frame);
            }
            break;
        }
        case Opcode::Shl:
        case Opcode::AShr: {
            load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            load_operand_to_reg(inst.operands[1], "rcx", "ecx", "cl", frame);
            const char* mnem = (inst.op == Opcode::Shl) ? "shl" : "sar";
            if (inst.type == IRType::I64) {
                os_ << "  " << mnem << " rax, cl\n";
            } else {
                os_ << "  " << mnem << " eax, cl\n";
            }
            store_reg_to_vreg(static_cast<uint32_t>(inst.dst_vreg), inst.type, "rax", "eax", "al",
                              frame);
            break;
        }
        case Opcode::Neg:
        case Opcode::BitNot: {
            load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            const char* mnem = (inst.op == Opcode::Neg) ? "neg" : "not";
            if (inst.type == IRType::I64) {
                os_ << "  " << mnem << " rax\n";
            } else {
                os_ << "  " << mnem << " eax\n";
            }
            store_reg_to_vreg(static_cast<uint32_t>(inst.dst_vreg), inst.type, "rax", "eax", "al",
                              frame);
            break;
        }
        case Opcode::ICmpEq:
        case Opcode::ICmpNe:
        case Opcode::ICmpSLt:
        case Opcode::ICmpSLe:
        case Opcode::ICmpSGt:
        case Opcode::ICmpSGe: {
            load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            load_operand_to_reg(inst.operands[1], "rcx", "ecx", "cl", frame);
            if (inst.operands[0].type == IRType::I64 || inst.operands[0].type == IRType::Ptr) {
                os_ << "  cmp rax, rcx\n";
            } else {
                os_ << "  cmp eax, ecx\n";
            }
            const char* setcc = "sete";
            switch (inst.op) {
                case Opcode::ICmpEq: setcc = "sete"; break;
                case Opcode::ICmpNe: setcc = "setne"; break;
                case Opcode::ICmpSLt: setcc = "setl"; break;
                case Opcode::ICmpSLe: setcc = "setle"; break;
                case Opcode::ICmpSGt: setcc = "setg"; break;
                case Opcode::ICmpSGe: setcc = "setge"; break;
                default: break;
            }
            os_ << "  " << setcc << " al\n";
            store_reg_to_vreg(static_cast<uint32_t>(inst.dst_vreg), IRType::I1, "rax", "eax", "al",
                              frame);
            break;
        }
        case Opcode::ZExt: {
            load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            if (inst.operands[0].type == IRType::I1 || inst.operands[0].type == IRType::I8) {
                os_ << "  movzx eax, al\n";
            }
            store_reg_to_vreg(static_cast<uint32_t>(inst.dst_vreg), inst.type, "rax", "eax", "al",
                              frame);
            break;
        }
        case Opcode::SExt: {
            load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            if (inst.type == IRType::I64 && inst.operands[0].type == IRType::I32) {
                os_ << "  movsxd rax, eax\n";
            }
            store_reg_to_vreg(static_cast<uint32_t>(inst.dst_vreg), inst.type, "rax", "eax", "al",
                              frame);
            break;
        }
        case Opcode::Trunc: {
            load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            if (inst.type == IRType::I1) {
                os_ << "  and eax, 1\n";
            }
            store_reg_to_vreg(static_cast<uint32_t>(inst.dst_vreg), inst.type, "rax", "eax", "al",
                              frame);
            break;
        }
        case Opcode::IntToBool: {
            load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            if (inst.operands[0].type == IRType::I64 || inst.operands[0].type == IRType::Ptr) {
                os_ << "  test rax, rax\n";
            } else {
                os_ << "  test eax, eax\n";
            }
            os_ << "  setne al\n";
            store_reg_to_vreg(static_cast<uint32_t>(inst.dst_vreg), IRType::I1, "rax", "eax", "al",
                              frame);
            break;
        }
        case Opcode::Call: {
            // Stack args (index >= 4) placed at [rsp + 32 + (i - 4) * 8]
            for (size_t i = 4; i < inst.operands.size(); ++i) {
                load_operand_to_reg(inst.operands[i], "rax", "eax", "al", frame);
                uint32_t slot_off = 32 + static_cast<uint32_t>((i - 4) * 8);
                os_ << "  mov QWORD PTR [rsp + " << slot_off << "], rax\n";
            }
            // Register args (index 0..3) placed in rcx, rdx, r8, r9
            size_t reg_args = std::min<size_t>(inst.operands.size(), 4);
            for (size_t i = 0; i < reg_args; ++i) {
                load_operand_to_reg(inst.operands[i], reg64_for_arg(i), reg32_for_arg(i),
                                    reg8_for_arg(i), frame);
            }
            os_ << "  call " << inst.callee_name << "\n";
            if (inst.dst_vreg >= 0 && inst.type != IRType::Void) {
                store_reg_to_vreg(static_cast<uint32_t>(inst.dst_vreg), inst.type, "rax", "eax",
                                  "al", frame);
            }
            break;
        }
        case Opcode::Br: {
            os_ << "  jmp " << block_label(fn_index, fn, inst.target_true) << "\n";
            break;
        }
        case Opcode::CondBr: {
            load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            os_ << "  test al, al\n";
            os_ << "  jnz " << block_label(fn_index, fn, inst.target_true) << "\n";
            os_ << "  jmp " << block_label(fn_index, fn, inst.target_false) << "\n";
            break;
        }
        case Opcode::Ret: {
            if (!inst.operands.empty()) {
                load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            }
            os_ << "  mov rsp, rbp\n";
            os_ << "  pop rbp\n";
            os_ << "  ret\n";
            break;
        }
    }
}

}  // namespace cppc
