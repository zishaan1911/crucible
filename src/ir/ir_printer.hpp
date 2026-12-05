#pragma once

#include "ir/ir.hpp"

#include <ostream>
#include <string>

namespace cppc {

class IRPrinter {
public:
    static void print(const IRModule& mod, std::ostream& os);
    static void print_function(const IRFunction& fn, std::ostream& os);
    static std::string to_string(const IRModule& mod);
};

}  // namespace cppc
