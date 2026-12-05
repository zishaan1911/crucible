#include "common/source_manager.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace cppc {

std::string SourceManager::normalize_newlines(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\r') {
            if (i + 1 < raw.size() && raw[i + 1] == '\n') {
                ++i;
            }
            out.push_back('\n');
        } else {
            out.push_back(raw[i]);
        }
    }
    return out;
}

std::vector<uint32_t> SourceManager::compute_line_starts(const std::string& content) {
    std::vector<uint32_t> starts;
    starts.push_back(0);
    for (size_t i = 0; i < content.size(); ++i) {
        if (content[i] == '\n') {
            starts.push_back(static_cast<uint32_t>(i + 1));
        }
    }
    return starts;
}

std::optional<uint32_t> SourceManager::load_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return add_virtual_file(path, ss.str());
}

uint32_t SourceManager::add_virtual_file(std::string name, std::string content) {
    std::string normalized = normalize_newlines(content);
    std::vector<uint32_t> starts = compute_line_starts(normalized);
    uint32_t id = static_cast<uint32_t>(files_.size());
    files_.push_back(FileEntry{std::move(name), std::move(normalized), std::move(starts)});
    return id;
}

const std::string& SourceManager::get_filename(uint32_t file_id) const {
    if (file_id >= files_.size()) {
        throw std::out_of_range("Invalid file_id in SourceManager::get_filename");
    }
    return files_[file_id].name;
}

const std::string& SourceManager::get_content(uint32_t file_id) const {
    if (file_id >= files_.size()) {
        throw std::out_of_range("Invalid file_id in SourceManager::get_content");
    }
    return files_[file_id].content;
}

LineCol SourceManager::get_line_col(uint32_t file_id, uint32_t offset) const {
    if (file_id >= files_.size()) {
        return LineCol{1, 1};
    }
    const auto& entry = files_[file_id];
    uint32_t clamped = std::min<uint32_t>(offset, static_cast<uint32_t>(entry.content.size()));
    auto it = std::upper_bound(entry.line_starts.begin(), entry.line_starts.end(), clamped);
    size_t line_idx = static_cast<size_t>(it - entry.line_starts.begin()) - 1;
    uint32_t line = static_cast<uint32_t>(line_idx + 1);
    uint32_t col = clamped - entry.line_starts[line_idx] + 1;
    return LineCol{line, col};
}

std::string SourceManager::get_line_text(uint32_t file_id, uint32_t line) const {
    if (file_id >= files_.size() || line == 0) {
        return "";
    }
    const auto& entry = files_[file_id];
    if (line > entry.line_starts.size()) {
        return "";
    }
    uint32_t start = entry.line_starts[line - 1];
    uint32_t end = (line < entry.line_starts.size())
                       ? entry.line_starts[line] - 1
                       : static_cast<uint32_t>(entry.content.size());
    if (end < start) {
        return "";
    }
    return entry.content.substr(start, end - start);
}

}  // namespace cppc
