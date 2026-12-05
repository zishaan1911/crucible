#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace cppc {

struct SourceLocation {
    uint32_t file_id = 0;
    uint32_t offset = 0;
};

struct SourceSpan {
    uint32_t file_id = 0;
    uint32_t begin = 0;
    uint32_t end = 0;

    static SourceSpan merge(SourceSpan a, SourceSpan b) {
        if (a.file_id != b.file_id) {
            return a;
        }
        uint32_t mn = a.begin < b.begin ? a.begin : b.begin;
        uint32_t mx = a.end > b.end ? a.end : b.end;
        return SourceSpan{a.file_id, mn, mx};
    }
};

struct LineCol {
    uint32_t line = 1;
    uint32_t col = 1;
};

class SourceManager {
public:
    std::optional<uint32_t> load_file(const std::string& path);
    uint32_t add_virtual_file(std::string name, std::string content);

    const std::string& get_filename(uint32_t file_id) const;
    const std::string& get_content(uint32_t file_id) const;

    LineCol get_line_col(uint32_t file_id, uint32_t offset) const;
    std::string get_line_text(uint32_t file_id, uint32_t line) const;
    uint32_t file_count() const { return static_cast<uint32_t>(files_.size()); }

private:
    struct FileEntry {
        std::string name;
        std::string content;
        std::vector<uint32_t> line_starts;
    };

    static std::string normalize_newlines(const std::string& raw);
    static std::vector<uint32_t> compute_line_starts(const std::string& content);

    std::vector<FileEntry> files_;
};

}  // namespace cppc
