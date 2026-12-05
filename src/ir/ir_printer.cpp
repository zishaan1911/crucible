#include "ir/ir_printer.hpp"

#include <sstream>

namespace cppc {

namespace {

const char* opcode_name(Opcode op) {
    switch (op) {
        case Opcode::Alloca: return "alloca";
        case Opcode::GlobalAddr: return "global_addr";
        case Opcode::Load: return "load";
        case Opcode::Store: return "store";
        case Opcode::Memcpy: return "memcpy";
        case Opcode::Add: return "add";
        case Opcode::Sub: return "sub";
        case Opcode::Mul: return "mul";
        case Opcode::SDiv: return "sdiv";
        case Opcode::UDiv: return "udiv";
        case Opcode::SRem: return "srem";
        case Opcode::URem: return "urem";
        case Opcode::And: return "and";
        case Opcode::Or: return "or";
        case Opcode::Xor: return "xor";
        case Opcode::Shl: return "shl";
        case Opcode::AShr: return "ashr";
        case Opcode::LShr: return "lshr";
        case Opcode::Neg: return "neg";
        case Opcode::BitNot: return "bitnot";
        case Opcode::FAdd: return "fadd";
        case Opcode::FSub: return "fsub";
        case Opcode::FMul: return "fmul";
        case Opcode::FDiv: return "fdiv";
        case Opcode::FNeg: return "fneg";
        case Opcode::ICmpEq: return "icmp eq";
        case Opcode::ICmpNe: return "icmp ne";
        case Opcode::ICmpSLt: return "icmp slt";
        case Opcode::ICmpSLe: return "icmp sle";
        case Opcode::ICmpSGt: return "icmp sgt";
        case Opcode::ICmpSGe: return "icmp sge";
        case Opcode::ICmpULt: return "icmp ult";
        case Opcode::ICmpULe: return "icmp ule";
        case Opcode::ICmpUGt: return "icmp ugt";
        case Opcode::ICmpUGe: return "icmp uge";
        case Opcode::FCmpEq: return "fcmp eq";
        case Opcode::FCmpNe: return "fcmp ne";
        case Opcode::FCmpLt: return "fcmp lt";
        case Opcode::FCmpLe: return "fcmp le";
        case Opcode::FCmpGt: return "fcmp gt";
        case Opcode::FCmpGe: return "fcmp ge";
        case Opcode::PtrAdd: return "ptradd";
        case Opcode::ZExt: return "zext";
        case Opcode::SExt: return "sext";
        case Opcode::Trunc: return "trunc";
        case Opcode::IntToBool: return "int_to_bool";
        case Opcode::SIToFP: return "sitofp";
        case Opcode::UIToFP: return "uitofp";
        case Opcode::FPToSI: return "fptosi";
        case Opcode::FPToUI: return "fptoui";
        case Opcode::FloatToBool: return "float_to_bool";
        case Opcode::PtrToInt: return "ptrtoint";
        case Opcode::IntToPtr: return "inttoptr";
        case Opcode::Call: return "call";
        case Opcode::CallIndirect: return "call_indirect";
        case Opcode::Br: return "br";
        case Opcode::CondBr: return "cond_br";
        case Opcode::Ret: return "ret";
    }
    return "?";
}

void print_operand(const Operand& op, std::ostream& os) {
    switch (op.kind) {
        case Operand::Kind::None:
            os << "<none>";
            break;
        case Operand::Kind::VReg:
            os << ir_type_name(op.type) << " %v" << op.vreg_id;
            break;
        case Operand::Kind::ConstInt:
            os << ir_type_name(op.type) << " " << op.int_val;
            break;
        case Operand::Kind::ConstBool:
            os << "i1 " << (op.bool_val ? "true" : "false");
            break;
        case Operand::Kind::ConstFloat:
            os << "f64 " << op.float_val;
            break;
    }
}

void print_inst(const Instruction& inst, const IRFunction& fn, std::ostream& os) {
    os << "  ";
    if (inst.dst_vreg >= 0) {
        os << "%v" << inst.dst_vreg << " = ";
    }
    os << opcode_name(inst.op);

    switch (inst.op) {
        case Opcode::Alloca:
            os << " " << ir_type_name(inst.type) << ", size " << inst.alloc_size << ", align "
               << inst.alloc_align;
            break;
        case Opcode::GlobalAddr:
            os << " @" << inst.symbol_name;
            break;
        case Opcode::Load:
            os << " " << ir_type_name(inst.type) << ", ";
            if (!inst.operands.empty()) print_operand(inst.operands[0], os);
            break;
        case Opcode::Store:
            os << " ";
            if (inst.operands.size() >= 2) {
                print_operand(inst.operands[1], os);
                os << ", ";
                print_operand(inst.operands[0], os);
            }
            break;
        case Opcode::Memcpy:
            os << " ";
            if (inst.operands.size() >= 2) {
                print_operand(inst.operands[0], os);
                os << ", ";
                print_operand(inst.operands[1], os);
                os << ", size " << inst.alloc_size;
            }
            break;
        case Opcode::Call:
            os << " " << ir_type_name(inst.type) << " @" << inst.callee_name << "(";
            for (size_t i = 0; i < inst.operands.size(); ++i) {
                if (i > 0) os << ", ";
                print_operand(inst.operands[i], os);
            }
            os << ")";
            break;
        case Opcode::CallIndirect:
            os << " " << ir_type_name(inst.type) << " ";
            if (!inst.operands.empty()) print_operand(inst.operands[0], os);
            os << "(";
            for (size_t i = 1; i < inst.operands.size(); ++i) {
                if (i > 1) os << ", ";
                print_operand(inst.operands[i], os);
            }
            os << ")";
            break;
        case Opcode::Br:
            os << " %" << fn.blocks[inst.target_true].label;
            break;
        case Opcode::CondBr:
            os << " ";
            if (!inst.operands.empty()) print_operand(inst.operands[0], os);
            os << ", %" << fn.blocks[inst.target_true].label << ", %"
               << fn.blocks[inst.target_false].label;
            break;
        case Opcode::Ret:
            if (!inst.operands.empty()) {
                os << " ";
                print_operand(inst.operands[0], os);
            } else {
                os << " void";
            }
            break;
        default:
            for (size_t i = 0; i < inst.operands.size(); ++i) {
                os << (i == 0 ? " " : ", ");
                print_operand(inst.operands[i], os);
            }
            if (inst.op == Opcode::ZExt || inst.op == Opcode::SExt || inst.op == Opcode::Trunc) {
                os << " to " << ir_type_name(inst.type);
            }
            break;
    }
    os << "\n";
}

}  // namespace

void IRPrinter::print(const IRModule& mod, std::ostream& os) {
    for (const auto& s : mod.strings) {
        os << "@" << s.label << " = private constant c\"" << s.value << "\"\n";
    }
    for (const auto& g : mod.globals) {
        os << "@" << g.name << " = global size " << g.size_bytes << ", align " << g.align_bytes
           << (g.is_zero_init ? " zeroinit" : " initialized");
        if (!g.init_symbols.empty()) {
            os << " vtable [";
            for (size_t i = 0; i < g.init_symbols.size(); ++i) {
                if (i > 0) os << ", ";
                os << (g.init_symbols[i].empty() ? "null" : ("@" + g.init_symbols[i]));
            }
            os << "]";
        }
        os << "\n";
    }
    if ((!mod.strings.empty() || !mod.globals.empty()) && !mod.functions.empty()) {
        os << "\n";
    }
    for (size_t i = 0; i < mod.functions.size(); ++i) {
        if (i > 0) os << "\n";
        print_function(mod.functions[i], os);
    }
}

void IRPrinter::print_function(const IRFunction& fn, std::ostream& os) {
    os << (fn.is_declaration ? "declare " : "define ") << ir_type_name(fn.return_type) << " @"
       << fn.name << "(";
    for (size_t i = 0; i < fn.params.size(); ++i) {
        if (i > 0) os << ", ";
        os << ir_type_name(fn.params[i].type) << " %v" << fn.params[i].vreg_id;
        if (!fn.params[i].name.empty()) {
            os << " (" << fn.params[i].name << ")";
        }
    }
    os << ")";
    if (fn.is_declaration) {
        os << "\n";
        return;
    }
    os << " {\n";
    for (const auto& bb : fn.blocks) {
        os << bb.label << ":\n";
        for (const auto& inst : bb.insts) {
            print_inst(inst, fn, os);
        }
    }
    os << "}\n";
}

std::string IRPrinter::to_string(const IRModule& mod) {
    std::ostringstream ss;
    print(mod, ss);
    return ss.str();
}

}  // namespace cppc
