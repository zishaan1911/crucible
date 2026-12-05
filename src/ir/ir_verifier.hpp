#pragma once

#include "ir/ir.hpp"

#include <string>

namespace cppc {

class IRVerifier {
public:
    static bool verify(const IRModule& mod, std::string* err_out = nullptr);
    static bool verify_function(const IRFunction& fn, std::string* err_out = nullptr);
};

}  // namespace cppc
