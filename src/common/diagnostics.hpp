#pragma once

#include "common/source_manager.hpp"

#include <ostream>
#include <string>
#include <vector>

namespace cppc {

enum class DiagLevel {
    Note,
    Warning,
    Error,
};

struct Diagnostic {
    DiagLevel level;
    SourceSpan span;
    std::string message;
};

class DiagnosticEngine {
public:
    explicit DiagnosticEngine(const SourceManager& sm) : sm_(sm) {}

    void error(SourceSpan span, std::string msg);
    void warning(SourceSpan span, std::string msg);
    void note(SourceSpan span, std::string msg);

    bool has_errors() const { return error_count_ > 0; }
    size_t error_count() const { return error_count_; }
    const std::vector<Diagnostic>& diagnostics() const { return diags_; }

    void print_all(std::ostream& os) const;

private:
    const SourceManager& sm_;
    std::vector<Diagnostic> diags_;
    size_t error_count_ = 0;
};

}  // namespace cppc
