#pragma once

#include "ir/ir.hpp"

#include <cstdint>
#include <vector>

namespace cppc {

struct LiveInterval {
    uint32_t vreg_id = 0;
    bool is_fp = false;
    uint32_t start = 0;
    uint32_t end = 0;
};

struct RegAllocResult {
    std::vector<int> vreg_phys_reg;
    std::vector<bool> vreg_is_fp;
    std::vector<bool> vreg_defined;
    std::vector<int> used_gprs;
    std::vector<int> used_xmms;
    std::vector<LiveInterval> intervals;
};

class LinearScanRegAlloc {
public:
    static constexpr int kNumGprs = 7;  // rbx, rsi, rdi, r12, r13, r14, r15
    static constexpr int kNumXmms = 6;  // xmm6 .. xmm11

    static RegAllocResult allocate(const IRFunction& fn);
};

}  // namespace cppc
