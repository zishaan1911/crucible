#pragma once

#include "ir/ir.hpp"

#include <cstdint>
#include <ostream>
#include <string>
#include <unordered_map>
#include <vector>

namespace cppc {

class X64Emitter {
public:
    static std::string emit_module(const IRModule& mod);
    static void emit_module(const IRModule& mod, std::ostream& os);

private:
    explicit X64Emitter(std::ostream& os) : os_(os) {}

    struct FrameLayout {
        std::vector<int32_t> vreg_rbp_offset;    // negative offset from rbp
        std::vector<int32_t> alloca_rbp_offset;  // indexed by vreg_id of Alloca dst
        uint32_t frame_size = 32;
    };

    void collect_constants(const IRModule& mod);
    uint32_t intern_f64(double val);

    FrameLayout compute_frame_layout(const IRFunction& fn) const;
    void emit_function(const IRFunction& fn, size_t fn_index);
    void emit_instruction(const Instruction& inst, const IRFunction& fn, size_t fn_index,
                          const FrameLayout& frame);

    void load_operand_to_reg(const Operand& op, const char* reg64, const char* reg32,
                             const char* reg8, const FrameLayout& frame);
    void store_reg_to_vreg(uint32_t vreg_id, IRType t, const char* reg64, const char* reg32,
                           const char* reg8, const FrameLayout& frame);
    void load_operand_to_xmm(const Operand& op, const char* xmm_reg, const FrameLayout& frame);
    void store_xmm_to_vreg(uint32_t vreg_id, const char* xmm_reg, const FrameLayout& frame);
    std::string block_label(size_t fn_index, const IRFunction& fn, int32_t bb_id) const;

    std::ostream& os_;
    std::vector<uint64_t> f64_consts_;
    std::unordered_map<uint64_t, uint32_t> f64_map_;
};

}  // namespace cppc
