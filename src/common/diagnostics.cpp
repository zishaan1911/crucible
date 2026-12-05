#include "common/diagnostics.hpp"

#include <algorithm>

namespace cppc {

void DiagnosticEngine::error(SourceSpan span, std::string msg) {
    diags_.push_back(Diagnostic{DiagLevel::Error, span, std::move(msg)});
    ++error_count_;
}

void DiagnosticEngine::warning(SourceSpan span, std::string msg) {
    diags_.push_back(Diagnostic{DiagLevel::Warning, span, std::move(msg)});
}

void DiagnosticEngine::note(SourceSpan span, std::string msg) {
    diags_.push_back(Diagnostic{DiagLevel::Note, span, std::move(msg)});
}

static const char* level_str(DiagLevel level) {
    switch (level) {
        case DiagLevel::Note:
            return "note";
        case DiagLevel::Warning:
            return "warning";
        case DiagLevel::Error:
            return "error";
    }
    return "error";
}

void DiagnosticEngine::print_all(std::ostream& os) const {
    for (const auto& d : diags_) {
        if (d.span.file_id < sm_.file_count()) {
            LineCol lc = sm_.get_line_col(d.span.file_id, d.span.begin);
            os << sm_.get_filename(d.span.file_id) << ":" << lc.line << ":" << lc.col << ": "
               << level_str(d.level) << ": " << d.message << "\n";

            std::string line_text = sm_.get_line_text(d.span.file_id, lc.line);
            os << "  " << line_text << "\n";
            os << "  ";

            uint32_t caret_pos = lc.col > 0 ? lc.col - 1 : 0;
            for (uint32_t i = 0; i < caret_pos; ++i) {
                char c = (i < line_text.size() && line_text[i] == '\t') ? '\t' : ' ';
                os << c;
            }
            os << '^';

            uint32_t span_len = (d.span.end > d.span.begin) ? (d.span.end - d.span.begin) : 1;
            uint32_t max_underline =
                (caret_pos < line_text.size()) ? static_cast<uint32_t>(line_text.size()) - caret_pos : 1;
            uint32_t tildes = std::min(span_len, max_underline);
            if (tildes > 1) {
                for (uint32_t i = 1; i < tildes; ++i) {
                    os << '~';
                }
            }
            os << "\n";
        } else {
            os << level_str(d.level) << ": " << d.message << "\n";
        }
    }
}

}  // namespace cppc
