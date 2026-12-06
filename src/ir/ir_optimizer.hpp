#pragma once

#include "ir/ir.hpp"

namespace cppc {

class IROptimizer {
public:
    static void optimize(IRModule& mod);
    static void optimize_function(IRFunction& fn);
};

}  // namespace cppc
