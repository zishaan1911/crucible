#include "codegen/x64_emitter.hpp"
#include "codegen/regalloc.hpp"

#include <algorithm>
#include <cstring>
#include <iomanip>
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

const char* xmm_for_arg(size_t idx) {
    switch (idx) {
        case 0: return "xmm0";
        case 1: return "xmm1";
        case 2: return "xmm2";
        case 3: return "xmm3";
        default: return nullptr;
    }
}

const char* phys_gpr64(int idx) {
    static const char* const kRegs[7] = {"rbx", "rsi", "rdi", "r12", "r13", "r14", "r15"};
    return (idx >= 0 && idx < 7) ? kRegs[idx] : nullptr;
}

const char* phys_gpr32(int idx) {
    static const char* const kRegs[7] = {"ebx", "esi", "edi", "r12d", "r13d", "r14d", "r15d"};
    return (idx >= 0 && idx < 7) ? kRegs[idx] : nullptr;
}

const char* phys_gpr16(int idx) {
    static const char* const kRegs[7] = {"bx", "si", "di", "r12w", "r13w", "r14w", "r15w"};
    return (idx >= 0 && idx < 7) ? kRegs[idx] : nullptr;
}

const char* phys_gpr8(int idx) {
    static const char* const kRegs[7] = {"bl", "sil", "dil", "r12b", "r13b", "r14b", "r15b"};
    return (idx >= 0 && idx < 7) ? kRegs[idx] : nullptr;
}

const char* phys_xmm(int idx) {
    static const char* const kRegs[6] = {"xmm6", "xmm7", "xmm8", "xmm9", "xmm10", "xmm11"};
    return (idx >= 0 && idx < 6) ? kRegs[idx] : nullptr;
}

}  // namespace

std::string X64Emitter::emit_module(const IRModule& mod, int opt_level) {
    std::ostringstream ss;
    emit_module(mod, ss, opt_level);
    return ss.str();
}

void X64Emitter::emit_module(const IRModule& mod, std::ostream& os, int opt_level) {
    X64Emitter emitter(os, opt_level);
    emitter.collect_constants(mod);

    os << ".intel_syntax noprefix\n";
    if (!emitter.f64_consts_.empty() || !mod.strings.empty()) {
        os << ".section .rdata,\"dr\"\n";
        if (!emitter.f64_consts_.empty()) {
            os << ".align 8\n";
            for (size_t i = 0; i < emitter.f64_consts_.size(); ++i) {
                os << ".LC_f64_" << i << ":\n";
                os << "  .quad 0x" << std::hex << emitter.f64_consts_[i] << std::dec << "\n";
            }
        }
        for (const auto& s : mod.strings) {
            os << s.label << ":\n";
            os << "  .byte ";
            for (unsigned char ch : s.value) {
                os << static_cast<unsigned int>(ch) << ", ";
            }
            os << "0\n";
        }
        os << "\n";
    }

    bool any_data = false;
    bool any_bss = false;
    for (const auto& g : mod.globals) {
        if (g.is_zero_init) any_bss = true;
        else any_data = true;
    }
    if (any_data) {
        os << ".data\n";
        for (const auto& g : mod.globals) {
            if (g.is_zero_init) continue;
            os << ".globl " << g.name << "\n";
            os << ".balign " << g.align_bytes << "\n";
            os << g.name << ":\n";
            if (!g.init_symbols.empty()) {
                for (const auto& sym : g.init_symbols) {
                    os << "  .quad " << (sym.empty() ? "0" : sym) << "\n";
                }
            } else if (!g.init_str_label.empty()) {
                os << "  .quad " << g.init_str_label << "\n";
            } else if (!g.init_bytes.empty()) {
                os << "  .byte ";
                for (size_t b = 0; b < g.init_bytes.size(); ++b) {
                    if (b > 0) os << ", ";
                    os << static_cast<unsigned int>(g.init_bytes[b]);
                }
                os << "\n";
            } else {
                os << "  .zero " << g.size_bytes << "\n";
            }
        }
        os << "\n";
    }
    if (any_bss) {
        os << ".bss\n";
        for (const auto& g : mod.globals) {
            if (!g.is_zero_init) continue;
            os << ".globl " << g.name << "\n";
            os << ".balign " << g.align_bytes << "\n";
            os << g.name << ":\n";
            os << "  .zero " << g.size_bytes << "\n";
        }
        os << "\n";
    }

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

uint32_t X64Emitter::intern_f64(double val) {
    uint64_t bits = 0;
    std::memcpy(&bits, &val, sizeof(bits));
    auto it = f64_map_.find(bits);
    if (it != f64_map_.end()) {
        return it->second;
    }
    uint32_t idx = static_cast<uint32_t>(f64_consts_.size());
    f64_consts_.push_back(bits);
    f64_map_[bits] = idx;
    return idx;
}

void X64Emitter::collect_constants(const IRModule& mod) {
    for (const auto& fn : mod.functions) {
        for (const auto& bb : fn.blocks) {
            for (const auto& inst : bb.insts) {
                for (const auto& op : inst.operands) {
                    if (op.kind == Operand::Kind::ConstFloat) {
                        intern_f64(op.float_val);
                    }
                }
            }
        }
    }
}

std::string X64Emitter::block_label(size_t fn_index, const IRFunction& fn, int32_t bb_id) const {
    return ".Lfn" + std::to_string(fn_index) + "_bb" + std::to_string(bb_id) + "_" +
           fn.blocks[static_cast<size_t>(bb_id)].label;
}

X64Emitter::FrameLayout X64Emitter::compute_frame_layout(const IRFunction& fn) const {
    FrameLayout layout;
    layout.vreg_phys_reg.assign(fn.next_vreg, -1);
    layout.vreg_rbp_offset.assign(fn.next_vreg, 0);
    layout.alloca_rbp_offset.assign(fn.next_vreg, 0);

    uint32_t cursor = 0;
    size_t max_call_args = 0;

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
            } else if (inst.op == Opcode::CallIndirect) {
                if (inst.operands.size() > 1) {
                    max_call_args = std::max(max_call_args, inst.operands.size() - 1);
                }
            }
        }
    }

    if (opt_level_ >= 1) {
        RegAllocResult ra = LinearScanRegAlloc::allocate(fn);
        if (ra.vreg_phys_reg.size() == fn.next_vreg) {
            layout.vreg_phys_reg = std::move(ra.vreg_phys_reg);
        }
        for (uint32_t v = 0; v < fn.next_vreg; ++v) {
            if (v < ra.vreg_defined.size() && ra.vreg_defined[v] &&
                layout.vreg_phys_reg[v] < 0) {
                cursor = align_up(cursor + 8, 8);
                layout.vreg_rbp_offset[v] = static_cast<int32_t>(cursor);
            }
        }
        for (int g : ra.used_gprs) {
            cursor = align_up(cursor + 8, 8);
            layout.saved_gprs.emplace_back(g, static_cast<int32_t>(cursor));
        }
        for (int x : ra.used_xmms) {
            cursor = align_up(cursor + 16, 16);
            layout.saved_xmms.emplace_back(x, static_cast<int32_t>(cursor));
        }
    } else {
        for (uint32_t v = 0; v < fn.next_vreg; ++v) {
            cursor = align_up(cursor + 8, 8);
            layout.vreg_rbp_offset[v] = static_cast<int32_t>(cursor);
        }
    }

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
    (void)reg8;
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
        int phys = (op.vreg_id < frame.vreg_phys_reg.size()) ? frame.vreg_phys_reg[op.vreg_id] : -1;
        if (phys >= 0) {
            switch (op.type) {
                case IRType::I1:
                case IRType::I8:
                    os_ << "  movzx " << reg32 << ", " << phys_gpr8(phys) << "\n";
                    break;
                case IRType::I16:
                    os_ << "  movzx " << reg32 << ", " << phys_gpr16(phys) << "\n";
                    break;
                case IRType::I32:
                    os_ << "  mov " << reg32 << ", " << phys_gpr32(phys) << "\n";
                    break;
                case IRType::I64:
                case IRType::Ptr:
                    os_ << "  mov " << reg64 << ", " << phys_gpr64(phys) << "\n";
                    break;
                default:
                    os_ << "  mov " << reg32 << ", " << phys_gpr32(phys) << "\n";
                    break;
            }
            return;
        }
        int32_t off = frame.vreg_rbp_offset[op.vreg_id];
        switch (op.type) {
            case IRType::I1:
            case IRType::I8:
                os_ << "  movzx " << reg32 << ", BYTE PTR [rbp - " << off << "]\n";
                break;
            case IRType::I16:
                os_ << "  movzx " << reg32 << ", WORD PTR [rbp - " << off << "]\n";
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
    int phys = (vreg_id < frame.vreg_phys_reg.size()) ? frame.vreg_phys_reg[vreg_id] : -1;
    if (phys >= 0) {
        switch (t) {
            case IRType::I1:
            case IRType::I8:
                os_ << "  movzx " << phys_gpr32(phys) << ", " << reg8 << "\n";
                break;
            case IRType::I16:
            case IRType::I32:
                os_ << "  mov " << phys_gpr32(phys) << ", " << reg32 << "\n";
                break;
            case IRType::I64:
            case IRType::Ptr:
                os_ << "  mov " << phys_gpr64(phys) << ", " << reg64 << "\n";
                break;
            default:
                break;
        }
        return;
    }
    int32_t off = frame.vreg_rbp_offset[vreg_id];
    if (off == 0) return;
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

void X64Emitter::load_operand_to_xmm(const Operand& op, const char* xmm_reg,
                                     const FrameLayout& frame) {
    if (op.kind == Operand::Kind::ConstFloat) {
        uint32_t idx = intern_f64(op.float_val);
        os_ << "  movsd " << xmm_reg << ", QWORD PTR [rip + .LC_f64_" << idx << "]\n";
        return;
    }
    if (op.kind == Operand::Kind::VReg) {
        int phys = (op.vreg_id < frame.vreg_phys_reg.size()) ? frame.vreg_phys_reg[op.vreg_id] : -1;
        if (phys >= 0) {
            if (std::string(xmm_reg) != phys_xmm(phys)) {
                os_ << "  movsd " << xmm_reg << ", " << phys_xmm(phys) << "\n";
            }
            return;
        }
        int32_t off = frame.vreg_rbp_offset[op.vreg_id];
        os_ << "  movsd " << xmm_reg << ", QWORD PTR [rbp - " << off << "]\n";
    }
}

void X64Emitter::store_xmm_to_vreg(uint32_t vreg_id, const char* xmm_reg,
                                   const FrameLayout& frame) {
    int phys = (vreg_id < frame.vreg_phys_reg.size()) ? frame.vreg_phys_reg[vreg_id] : -1;
    if (phys >= 0) {
        if (std::string(xmm_reg) != phys_xmm(phys)) {
            os_ << "  movsd " << phys_xmm(phys) << ", " << xmm_reg << "\n";
        }
        return;
    }
    int32_t off = frame.vreg_rbp_offset[vreg_id];
    if (off == 0) return;
    os_ << "  movsd QWORD PTR [rbp - " << off << "], " << xmm_reg << "\n";
}

void X64Emitter::emit_function(const IRFunction& fn, size_t fn_index) {
    FrameLayout frame = compute_frame_layout(fn);

    os_ << ".globl " << fn.name << "\n";
    os_ << fn.name << ":\n";
    os_ << "  push rbp\n";
    os_ << "  mov rbp, rsp\n";
    os_ << "  sub rsp, " << frame.frame_size << "\n";

    for (const auto& [g, off] : frame.saved_gprs) {
        os_ << "  mov QWORD PTR [rbp - " << off << "], " << phys_gpr64(g) << "\n";
    }
    for (const auto& [x, off] : frame.saved_xmms) {
        os_ << "  movdqu XMMWORD PTR [rbp - " << off << "], " << phys_xmm(x) << "\n";
    }

    for (size_t i = 0; i < fn.params.size(); ++i) {
        const auto& p = fn.params[i];
        if (i < 4) {
            if (p.type == IRType::F64) {
                store_xmm_to_vreg(p.vreg_id, xmm_for_arg(i), frame);
            } else {
                store_reg_to_vreg(p.vreg_id, p.type, reg64_for_arg(i), reg32_for_arg(i),
                                  reg8_for_arg(i), frame);
            }
        } else {
            int32_t caller_off = 48 + static_cast<int32_t>((i - 4) * 8);
            if (p.type == IRType::F64) {
                os_ << "  movsd xmm0, QWORD PTR [rbp + " << caller_off << "]\n";
                store_xmm_to_vreg(p.vreg_id, "xmm0", frame);
            } else {
                os_ << "  mov rax, QWORD PTR [rbp + " << caller_off << "]\n";
                store_reg_to_vreg(p.vreg_id, p.type, "rax", "eax", "al", frame);
            }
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
        case Opcode::GlobalAddr: {
            uint32_t dst = static_cast<uint32_t>(inst.dst_vreg);
            os_ << "  lea rax, [rip + " << inst.symbol_name << "]\n";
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
                case IRType::I16:
                    os_ << "  movzx ecx, WORD PTR [rax]\n";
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
                case IRType::F64:
                    os_ << "  movsd xmm0, QWORD PTR [rax]\n";
                    store_xmm_to_vreg(dst, "xmm0", frame);
                    break;
                default:
                    break;
            }
            break;
        }
        case Opcode::Store: {
            load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            IRType val_t = inst.operands[1].type;
            if (val_t == IRType::F64) {
                load_operand_to_xmm(inst.operands[1], "xmm0", frame);
                os_ << "  movsd QWORD PTR [rax], xmm0\n";
                break;
            }
            load_operand_to_reg(inst.operands[1], "rcx", "ecx", "cl", frame);
            switch (val_t) {
                case IRType::I1:
                case IRType::I8:
                    os_ << "  mov BYTE PTR [rax], cl\n";
                    break;
                case IRType::I16:
                    os_ << "  mov WORD PTR [rax], cx\n";
                    break;
                case IRType::I32:
                    os_ << "  mov DWORD PTR [rax], ecx\n";
                    break;
                case IRType::I64:
                case IRType::Ptr:
                    os_ << "  mov QWORD PTR [rax], rcx\n";
                    break;
                default:
                    break;
            }
            break;
        }
        case Opcode::Memcpy: {
            load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            load_operand_to_reg(inst.operands[1], "rcx", "ecx", "cl", frame);
            uint32_t off = 0;
            uint32_t rem = inst.alloc_size;
            while (rem >= 8) {
                os_ << "  mov r8, QWORD PTR [rcx + " << off << "]\n";
                os_ << "  mov QWORD PTR [rax + " << off << "], r8\n";
                off += 8;
                rem -= 8;
            }
            if (rem >= 4) {
                os_ << "  mov r8d, DWORD PTR [rcx + " << off << "]\n";
                os_ << "  mov DWORD PTR [rax + " << off << "], r8d\n";
                off += 4;
                rem -= 4;
            }
            if (rem >= 2) {
                os_ << "  mov r8w, WORD PTR [rcx + " << off << "]\n";
                os_ << "  mov WORD PTR [rax + " << off << "], r8w\n";
                off += 2;
                rem -= 2;
            }
            if (rem >= 1) {
                os_ << "  mov r8b, BYTE PTR [rcx + " << off << "]\n";
                os_ << "  mov BYTE PTR [rax + " << off << "], r8b\n";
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
        case Opcode::UDiv:
        case Opcode::URem: {
            load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            load_operand_to_reg(inst.operands[1], "rcx", "ecx", "cl", frame);
            os_ << "  xor edx, edx\n";
            if (inst.type == IRType::I64) {
                os_ << "  div rcx\n";
            } else {
                os_ << "  div ecx\n";
            }
            if (inst.op == Opcode::UDiv) {
                store_reg_to_vreg(static_cast<uint32_t>(inst.dst_vreg), inst.type, "rax", "eax",
                                  "al", frame);
            } else {
                store_reg_to_vreg(static_cast<uint32_t>(inst.dst_vreg), inst.type, "rdx", "edx",
                                  "dl", frame);
            }
            break;
        }
        case Opcode::Shl:
        case Opcode::AShr:
        case Opcode::LShr: {
            load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            load_operand_to_reg(inst.operands[1], "rcx", "ecx", "cl", frame);
            const char* mnem = "shl";
            if (inst.op == Opcode::AShr) mnem = "sar";
            else if (inst.op == Opcode::LShr) mnem = "shr";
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
        case Opcode::FAdd:
        case Opcode::FSub:
        case Opcode::FMul:
        case Opcode::FDiv: {
            load_operand_to_xmm(inst.operands[0], "xmm0", frame);
            load_operand_to_xmm(inst.operands[1], "xmm1", frame);
            const char* mnem = "addsd";
            if (inst.op == Opcode::FSub) mnem = "subsd";
            else if (inst.op == Opcode::FMul) mnem = "mulsd";
            else if (inst.op == Opcode::FDiv) mnem = "divsd";
            os_ << "  " << mnem << " xmm0, xmm1\n";
            store_xmm_to_vreg(static_cast<uint32_t>(inst.dst_vreg), "xmm0", frame);
            break;
        }
        case Opcode::FNeg: {
            load_operand_to_xmm(inst.operands[0], "xmm0", frame);
            os_ << "  movq rax, xmm0\n";
            os_ << "  mov rcx, 1\n";
            os_ << "  shl rcx, 63\n";
            os_ << "  xor rax, rcx\n";
            os_ << "  movq xmm0, rax\n";
            store_xmm_to_vreg(static_cast<uint32_t>(inst.dst_vreg), "xmm0", frame);
            break;
        }
        case Opcode::ICmpEq:
        case Opcode::ICmpNe:
        case Opcode::ICmpSLt:
        case Opcode::ICmpSLe:
        case Opcode::ICmpSGt:
        case Opcode::ICmpSGe:
        case Opcode::ICmpULt:
        case Opcode::ICmpULe:
        case Opcode::ICmpUGt:
        case Opcode::ICmpUGe: {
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
                case Opcode::ICmpULt: setcc = "setb"; break;
                case Opcode::ICmpULe: setcc = "setbe"; break;
                case Opcode::ICmpUGt: setcc = "seta"; break;
                case Opcode::ICmpUGe: setcc = "setae"; break;
                default: break;
            }
            os_ << "  " << setcc << " al\n";
            store_reg_to_vreg(static_cast<uint32_t>(inst.dst_vreg), IRType::I1, "rax", "eax", "al",
                              frame);
            break;
        }
        case Opcode::FCmpEq:
        case Opcode::FCmpNe:
        case Opcode::FCmpLt:
        case Opcode::FCmpLe:
        case Opcode::FCmpGt:
        case Opcode::FCmpGe: {
            load_operand_to_xmm(inst.operands[0], "xmm0", frame);
            load_operand_to_xmm(inst.operands[1], "xmm1", frame);
            if (inst.op == Opcode::FCmpLt || inst.op == Opcode::FCmpLe) {
                os_ << "  ucomisd xmm1, xmm0\n";
                os_ << (inst.op == Opcode::FCmpLt ? "  seta al\n" : "  setae al\n");
            } else if (inst.op == Opcode::FCmpGt || inst.op == Opcode::FCmpGe) {
                os_ << "  ucomisd xmm0, xmm1\n";
                os_ << (inst.op == Opcode::FCmpGt ? "  seta al\n" : "  setae al\n");
            } else if (inst.op == Opcode::FCmpEq) {
                os_ << "  ucomisd xmm0, xmm1\n";
                os_ << "  sete al\n";
                os_ << "  setnp cl\n";
                os_ << "  and al, cl\n";
            } else {
                os_ << "  ucomisd xmm0, xmm1\n";
                os_ << "  setne al\n";
                os_ << "  setp cl\n";
                os_ << "  or al, cl\n";
            }
            store_reg_to_vreg(static_cast<uint32_t>(inst.dst_vreg), IRType::I1, "rax", "eax", "al",
                              frame);
            break;
        }
        case Opcode::PtrAdd: {
            load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            load_operand_to_reg(inst.operands[1], "rcx", "ecx", "cl", frame);
            os_ << "  add rax, rcx\n";
            store_reg_to_vreg(static_cast<uint32_t>(inst.dst_vreg), IRType::Ptr, "rax", "eax", "al",
                              frame);
            break;
        }
        case Opcode::ZExt: {
            load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            IRType src_t = inst.operands[0].type;
            if (src_t == IRType::I1 || src_t == IRType::I8) {
                os_ << "  movzx eax, al\n";
            } else if (src_t == IRType::I16) {
                os_ << "  movzx eax, ax\n";
            } else if (src_t == IRType::I32 && inst.type == IRType::I64) {
                os_ << "  mov eax, eax\n";
            }
            store_reg_to_vreg(static_cast<uint32_t>(inst.dst_vreg), inst.type, "rax", "eax", "al",
                              frame);
            break;
        }
        case Opcode::SExt: {
            load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            IRType src_t = inst.operands[0].type;
            if (src_t == IRType::I1 || src_t == IRType::I8) {
                if (inst.type == IRType::I64) os_ << "  movsx rax, al\n";
                else os_ << "  movsx eax, al\n";
            } else if (src_t == IRType::I16) {
                if (inst.type == IRType::I64) os_ << "  movsx rax, ax\n";
                else os_ << "  movsx eax, ax\n";
            } else if (src_t == IRType::I32 && inst.type == IRType::I64) {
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
        case Opcode::SIToFP: {
            load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            IRType src_t = inst.operands[0].type;
            if (src_t == IRType::I8) os_ << "  movsx eax, al\n";
            else if (src_t == IRType::I16) os_ << "  movsx eax, ax\n";
            if (src_t == IRType::I64) {
                os_ << "  cvtsi2sd xmm0, rax\n";
            } else {
                os_ << "  cvtsi2sd xmm0, eax\n";
            }
            store_xmm_to_vreg(static_cast<uint32_t>(inst.dst_vreg), "xmm0", frame);
            break;
        }
        case Opcode::UIToFP: {
            load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            if (inst.operands[0].type == IRType::I64) {
                os_ << "  cvtsi2sd xmm0, rax\n";
            } else {
                os_ << "  mov eax, eax\n";
                os_ << "  cvtsi2sd xmm0, rax\n";
            }
            store_xmm_to_vreg(static_cast<uint32_t>(inst.dst_vreg), "xmm0", frame);
            break;
        }
        case Opcode::FPToSI:
        case Opcode::FPToUI: {
            load_operand_to_xmm(inst.operands[0], "xmm0", frame);
            if (inst.type == IRType::I64 || inst.op == Opcode::FPToUI) {
                os_ << "  cvttsd2si rax, xmm0\n";
            } else {
                os_ << "  cvttsd2si eax, xmm0\n";
            }
            store_reg_to_vreg(static_cast<uint32_t>(inst.dst_vreg), inst.type, "rax", "eax", "al",
                              frame);
            break;
        }
        case Opcode::FloatToBool: {
            load_operand_to_xmm(inst.operands[0], "xmm0", frame);
            os_ << "  xorpd xmm1, xmm1\n";
            os_ << "  ucomisd xmm0, xmm1\n";
            os_ << "  setne al\n";
            os_ << "  setp cl\n";
            os_ << "  or al, cl\n";
            store_reg_to_vreg(static_cast<uint32_t>(inst.dst_vreg), IRType::I1, "rax", "eax", "al",
                              frame);
            break;
        }
        case Opcode::PtrToInt: {
            load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            store_reg_to_vreg(static_cast<uint32_t>(inst.dst_vreg), inst.type, "rax", "eax", "al",
                              frame);
            break;
        }
        case Opcode::IntToPtr: {
            load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
            store_reg_to_vreg(static_cast<uint32_t>(inst.dst_vreg), IRType::Ptr, "rax", "eax", "al",
                              frame);
            break;
        }
        case Opcode::Call: {
            for (size_t i = 4; i < inst.operands.size(); ++i) {
                uint32_t slot_off = 32 + static_cast<uint32_t>((i - 4) * 8);
                if (inst.operands[i].type == IRType::F64) {
                    load_operand_to_xmm(inst.operands[i], "xmm0", frame);
                    os_ << "  movsd QWORD PTR [rsp + " << slot_off << "], xmm0\n";
                } else {
                    load_operand_to_reg(inst.operands[i], "rax", "eax", "al", frame);
                    os_ << "  mov QWORD PTR [rsp + " << slot_off << "], rax\n";
                }
            }
            size_t reg_args = std::min<size_t>(inst.operands.size(), 4);
            for (size_t i = 0; i < reg_args; ++i) {
                if (inst.operands[i].type == IRType::F64) {
                    load_operand_to_xmm(inst.operands[i], xmm_for_arg(i), frame);
                    if (inst.is_variadic) {
                        // Win64 ABI requires variadic float args in both XMMn and matching GPR
                        os_ << "  movq " << reg64_for_arg(i) << ", " << xmm_for_arg(i) << "\n";
                    }
                } else {
                    load_operand_to_reg(inst.operands[i], reg64_for_arg(i), reg32_for_arg(i),
                                        reg8_for_arg(i), frame);
                }
            }
            os_ << "  call " << inst.callee_name << "\n";
            if (inst.dst_vreg >= 0 && inst.type != IRType::Void) {
                if (inst.type == IRType::F64) {
                    store_xmm_to_vreg(static_cast<uint32_t>(inst.dst_vreg), "xmm0", frame);
                } else {
                    store_reg_to_vreg(static_cast<uint32_t>(inst.dst_vreg), inst.type, "rax", "eax",
                                      "al", frame);
                }
            }
            break;
        }
        case Opcode::CallIndirect: {
            for (size_t i = 5; i < inst.operands.size(); ++i) {
                uint32_t slot_off = 32 + static_cast<uint32_t>((i - 5) * 8);
                if (inst.operands[i].type == IRType::F64) {
                    load_operand_to_xmm(inst.operands[i], "xmm0", frame);
                    os_ << "  movsd QWORD PTR [rsp + " << slot_off << "], xmm0\n";
                } else {
                    load_operand_to_reg(inst.operands[i], "rax", "eax", "al", frame);
                    os_ << "  mov QWORD PTR [rsp + " << slot_off << "], rax\n";
                }
            }
            size_t num_args = inst.operands.size() > 1 ? inst.operands.size() - 1 : 0;
            size_t reg_args = std::min<size_t>(num_args, 4);
            for (size_t i = 0; i < reg_args; ++i) {
                const Operand& arg = inst.operands[i + 1];
                if (arg.type == IRType::F64) {
                    load_operand_to_xmm(arg, xmm_for_arg(i), frame);
                    if (inst.is_variadic) {
                        os_ << "  movq " << reg64_for_arg(i) << ", " << xmm_for_arg(i) << "\n";
                    }
                } else {
                    load_operand_to_reg(arg, reg64_for_arg(i), reg32_for_arg(i), reg8_for_arg(i),
                                        frame);
                }
            }
            load_operand_to_reg(inst.operands[0], "r10", "r10d", "r10b", frame);
            os_ << "  call r10\n";
            if (inst.dst_vreg >= 0 && inst.type != IRType::Void) {
                if (inst.type == IRType::F64) {
                    store_xmm_to_vreg(static_cast<uint32_t>(inst.dst_vreg), "xmm0", frame);
                } else {
                    store_reg_to_vreg(static_cast<uint32_t>(inst.dst_vreg), inst.type, "rax", "eax",
                                      "al", frame);
                }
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
                if (inst.operands[0].type == IRType::F64) {
                    load_operand_to_xmm(inst.operands[0], "xmm0", frame);
                } else {
                    load_operand_to_reg(inst.operands[0], "rax", "eax", "al", frame);
                }
            }
            for (const auto& [x, off] : frame.saved_xmms) {
                os_ << "  movdqu " << phys_xmm(x) << ", XMMWORD PTR [rbp - " << off << "]\n";
            }
            for (const auto& [g, off] : frame.saved_gprs) {
                os_ << "  mov " << phys_gpr64(g) << ", QWORD PTR [rbp - " << off << "]\n";
            }
            os_ << "  mov rsp, rbp\n";
            os_ << "  pop rbp\n";
            os_ << "  ret\n";
            break;
        }
    }
}

}  // namespace cppc
