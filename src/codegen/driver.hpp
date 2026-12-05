#pragma once

#include <string>
#include <vector>

namespace cppc {

struct DriverResult {
    int exit_code = -1;
    std::string std_err;
};

class Driver {
public:
    static DriverResult assemble_and_link(const std::string& asm_text, const std::string& output_path,
                                          bool emit_obj_only, std::string* error_msg = nullptr);
    static DriverResult run_process(const std::string& exe_path,
                                    const std::vector<std::string>& args,
                                    std::string* std_out = nullptr,
                                    std::string* std_err = nullptr);
};

}  // namespace cppc
