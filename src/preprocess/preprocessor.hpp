#pragma once

#include "common/diagnostics.hpp"
#include "common/source_manager.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cppc {

struct Macro {
    bool is_function_like = false;
    std::vector<std::string> params;
    std::string body;
};

class Preprocessor {
public:
    Preprocessor(SourceManager& sm, DiagnosticEngine& diags,
                 std::vector<std::string> include_dirs = {});

    void define_macro(const std::string& name, const std::string& value);

    std::optional<uint32_t> preprocess_file(const std::string& path);
    std::optional<uint32_t> preprocess_string(const std::string& virtual_name,
                                              const std::string& source,
                                              const std::string& base_dir = "");

private:
    struct CondFrame {
        bool parent_active = true;
        bool this_active = false;
        bool any_taken = false;
        bool seen_else = false;
        uint32_t file_id = 0;
        uint32_t offset = 0;
    };

    void init_predefined_macros();
    bool process_text(const std::string& filename, const std::string& raw_text,
                      const std::string& current_dir, int depth, std::string& out);
    void handle_directive(const std::string& line, uint32_t file_id, uint32_t line_offset,
                          const std::string& current_dir, int depth, bool& pragma_once_seen,
                          std::string& out);
    bool is_currently_active() const;

    std::string strip_comments_and_splice(const std::string& raw, uint32_t file_id);
    std::string expand_macros(const std::string& text,
                              const std::unordered_set<std::string>& expanding);
    std::string substitute_func_macro(const Macro& m, const std::vector<std::string>& args,
                                      const std::unordered_set<std::string>& expanding);
    static std::string stringize(const std::string& raw);
    static std::string trim(const std::string& s);

    int64_t eval_if_expr(const std::string& expr, uint32_t file_id, uint32_t offset);
    std::string resolve_defined(const std::string& expr);

    std::optional<std::string> resolve_include_path(const std::string& header, bool is_angled,
                                                    const std::string& current_dir) const;

    SourceManager& sm_;
    DiagnosticEngine& diags_;
    std::vector<std::string> include_dirs_;
    std::unordered_map<std::string, Macro> macros_;
    std::unordered_set<std::string> pragma_once_files_;
    std::vector<CondFrame> cond_stack_;
};

}  // namespace cppc
