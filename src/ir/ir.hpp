#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace cppc {

enum class IRType {
    Void,
    I1,
    I8,
    I16,
    I32,
    I64,
    F64,
    Ptr,
};

inline const char* ir_type_name(IRType t) {
    switch (t) {
        case IRType::Void: return "void";
        case IRType::I1: return "i1";
        case IRType::I8: return "i8";
        case IRType::I16: return "i16";
        case IRType::I32: return "i32";
        case IRType::I64: return "i64";
        case IRType::F64: return "f64";
        case IRType::Ptr: return "ptr";
    }
    return "?";
}

inline uint32_t ir_type_size(IRType t) {
    switch (t) {
        case IRType::Void: return 0;
        case IRType::I1:
        case IRType::I8: return 1;
        case IRType::I16: return 2;
        case IRType::I32: return 4;
        case IRType::I64:
        case IRType::F64:
        case IRType::Ptr: return 8;
    }
    return 0;
}

struct Operand {
    enum class Kind {
        None,
        VReg,
        ConstInt,
        ConstBool,
        ConstFloat,
    };

    Kind kind = Kind::None;
    IRType type = IRType::Void;
    uint32_t vreg_id = 0;
    int64_t int_val = 0;
    bool bool_val = false;
    double float_val = 0.0;

    static Operand none() { return Operand{}; }
    static Operand vreg(uint32_t id, IRType t) {
        Operand o;
        o.kind = Kind::VReg;
        o.type = t;
        o.vreg_id = id;
        return o;
    }
    static Operand const_int(int64_t val, IRType t = IRType::I32) {
        Operand o;
        o.kind = Kind::ConstInt;
        o.type = t;
        o.int_val = val;
        return o;
    }
    static Operand const_bool(bool val) {
        Operand o;
        o.kind = Kind::ConstBool;
        o.type = IRType::I1;
        o.bool_val = val;
        return o;
    }
    static Operand const_float(double val) {
        Operand o;
        o.kind = Kind::ConstFloat;
        o.type = IRType::F64;
        o.float_val = val;
        return o;
    }

    bool is_none() const { return kind == Kind::None; }
    bool is_vreg() const { return kind == Kind::VReg; }
};

enum class Opcode {
    // Memory
    Alloca,
    GlobalAddr,
    Load,
    Store,
    Memcpy,

    // Integer Arithmetic / Bitwise
    Add,
    Sub,
    Mul,
    SDiv,
    UDiv,
    SRem,
    URem,
    And,
    Or,
    Xor,
    Shl,
    AShr,
    LShr,
    Neg,
    BitNot,

    // Floating-Point Arithmetic (F64)
    FAdd,
    FSub,
    FMul,
    FDiv,
    FNeg,

    // Integer Comparisons (result I1)
    ICmpEq,
    ICmpNe,
    ICmpSLt,
    ICmpSLe,
    ICmpSGt,
    ICmpSGe,
    ICmpULt,
    ICmpULe,
    ICmpUGt,
    ICmpUGe,

    // Floating-Point Comparisons (result I1)
    FCmpEq,
    FCmpNe,
    FCmpLt,
    FCmpLe,
    FCmpGt,
    FCmpGe,

    // Pointer arithmetic
    PtrAdd,  // (ptr, i64 byte_offset) -> ptr

    // Conversions
    ZExt,
    SExt,
    Trunc,
    IntToBool,
    SIToFP,
    UIToFP,
    FPToSI,
    FPToUI,
    FloatToBool,
    PtrToInt,
    IntToPtr,

    // Calls & Control Flow
    Call,
    CallIndirect,
    Br,
    CondBr,
    Ret,
};

struct Instruction {
    Opcode op;
    IRType type = IRType::Void;        // Result type (or allocated type for Alloca)
    int32_t dst_vreg = -1;             // -1 if no result
    std::vector<Operand> operands;
    uint32_t alloc_size = 0;           // For Alloca
    uint32_t alloc_align = 0;          // For Alloca
    std::string symbol_name;           // For GlobalAddr
    std::string callee_name;           // For Call
    bool is_variadic = false;          // For Call
    int32_t target_true = -1;          // For Br / CondBr
    int32_t target_false = -1;         // For CondBr

    bool is_terminator() const {
        return op == Opcode::Br || op == Opcode::CondBr || op == Opcode::Ret;
    }
};

struct BasicBlock {
    uint32_t id = 0;
    std::string label;
    std::vector<Instruction> insts;
};

struct IRParam {
    std::string name;
    IRType type;
    uint32_t vreg_id = 0;
};

struct IRFunction {
    std::string name;  // Mangled / linkage name
    IRType return_type = IRType::Void;
    std::vector<IRParam> params;
    std::vector<BasicBlock> blocks;
    uint32_t next_vreg = 0;
    bool is_declaration = false;
    bool is_extern_c = false;

    uint32_t new_vreg() { return next_vreg++; }
    uint32_t add_block(std::string label);
};

struct IRGlobal {
    std::string name;
    uint32_t size_bytes = 0;
    uint32_t align_bytes = 1;
    bool is_zero_init = true;
    std::vector<uint8_t> init_bytes;
    std::string init_str_label;
    std::vector<std::string> init_symbols;
};

struct IRStringLiteral {
    std::string label;
    std::string value;
};

struct IRModule {
    std::vector<IRStringLiteral> strings;
    std::vector<IRGlobal> globals;
    std::vector<IRFunction> functions;
};

}  // namespace cppc
