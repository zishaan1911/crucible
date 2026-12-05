#pragma once

#include "ir/ir.hpp"

#include <ostream>
#include <string>
#include <vector>

namespace cppc {

class X64Emitter {
public:
    static std::string emit_module(const IRModule& mod);
    static void emit_module(const IRModule& mod, std::ostream& os);

private:
    explicit X64Emitter(std::ostream& os) : os_(os) {}

    struct FrameLayout {
        std::vector<int32_t> vreg_rbp_offset;    // negative offset from rbp (e.g., 8 -> [rbp - 8])
        std::vector<int32_t> alloca_rbp_offset;  // indexed by vreg_id of Alloca dst
        uint32_t frame_size = 32;
    };

    FrameLayout compute_frame_layout(const IRFunction& fn) const;
    void emit_function(const IRFunction& fn, size_t fn_index);
    void emit_instruction(const Instruction& inst, const IRFunction& fn, size_t fn_index,
                          const FrameLayout& frame);

    void load_operand_to_reg(const Operand& op, const char* reg64, const char* reg32,
                             const char* reg8, const FrameLayout& frame);
    void store_reg_to_vreg(uint32_t vreg_id, IRType t, const char* reg64, const char* reg32,
                           const char* reg8, const FrameLayout& frame);
    std::string block_label(size_t fn_index, const IRFunction& fn, int32_t bb_id) const;

    std::ostream& os_;
};

}  // namespace cppc
