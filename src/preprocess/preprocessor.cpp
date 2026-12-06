#include "preprocess/preprocessor.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace cppc {

namespace fs = std::filesystem;

namespace {

bool is_ident_start(char c) {
    unsigned char uc = static_cast<unsigned char>(c);
    return std::isalpha(uc) || c == '_';
}

bool is_ident_char(char c) {
    unsigned char uc = static_cast<unsigned char>(c);
    return std::isalnum(uc) || c == '_';
}

std::string normalize_newlines(const std::string& raw) {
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

std::string canonical_key(const fs::path& p) {
    std::error_code ec;
    fs::path canon = fs::weakly_canonical(p, ec);
    std::string s = ec ? p.lexically_normal().string() : canon.string();
#ifdef _WIN32
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
#endif
    return s;
}

// Constant expression parser for #if / #elif
class ConstExprParser {
public:
    ConstExprParser(std::string src, DiagnosticEngine& diags, SourceSpan span)
        : src_(std::move(src)), diags_(diags), span_(span) {}

    int64_t parse() {
        int64_t val = parse_ternary();
        skip_ws();
        if (pos_ < src_.size()) {
            diags_.error(span_, "unexpected token in #if constant expression");
        }
        return val;
    }

private:
    void skip_ws() {
        while (pos_ < src_.size() &&
               (src_[pos_] == ' ' || src_[pos_] == '\t' || src_[pos_] == '\n')) {
            ++pos_;
        }
    }

    bool match(const char* tok) {
        skip_ws();
        size_t len = std::char_traits<char>::length(tok);
        if (src_.compare(pos_, len, tok) != 0) return false;
        // Avoid matching "<" on "<=" or "<<" etc.
        if (len == 1) {
            char c = tok[0];
            char next = (pos_ + 1 < src_.size()) ? src_[pos_ + 1] : '\0';
            if ((c == '<' || c == '>') && (next == c || next == '=')) return false;
            if ((c == '&' || c == '|') && next == c) return false;
            if ((c == '!' || c == '=') && next == '=') return false;
        }
        pos_ += len;
        return true;
    }

    int64_t parse_ternary() {
        int64_t cond = parse_or();
        if (match("?")) {
            int64_t t = parse_ternary();
            if (!match(":")) {
                diags_.error(span_, "expected ':' in #if ternary expression");
                return 0;
            }
            int64_t f = parse_ternary();
            return cond ? t : f;
        }
        return cond;
    }

    int64_t parse_or() {
        int64_t lhs = parse_and();
        while (match("||")) {
            int64_t rhs = parse_and();
            lhs = (lhs || rhs) ? 1 : 0;
        }
        return lhs;
    }

    int64_t parse_and() {
        int64_t lhs = parse_bitor();
        while (match("&&")) {
            int64_t rhs = parse_bitor();
            lhs = (lhs && rhs) ? 1 : 0;
        }
        return lhs;
    }

    int64_t parse_bitor() {
        int64_t lhs = parse_bitxor();
        while (match("|")) {
            lhs |= parse_bitxor();
        }
        return lhs;
    }

    int64_t parse_bitxor() {
        int64_t lhs = parse_bitand();
        while (match("^")) {
            lhs ^= parse_bitand();
        }
        return lhs;
    }

    int64_t parse_bitand() {
        int64_t lhs = parse_eq();
        while (match("&")) {
            lhs &= parse_eq();
        }
        return lhs;
    }

    int64_t parse_eq() {
        int64_t lhs = parse_rel();
        while (true) {
            if (match("==")) lhs = (lhs == parse_rel()) ? 1 : 0;
            else if (match("!=")) lhs = (lhs != parse_rel()) ? 1 : 0;
            else break;
        }
        return lhs;
    }

    int64_t parse_rel() {
        int64_t lhs = parse_shift();
        while (true) {
            if (match("<=")) lhs = (lhs <= parse_shift()) ? 1 : 0;
            else if (match(">=")) lhs = (lhs >= parse_shift()) ? 1 : 0;
            else if (match("<")) lhs = (lhs < parse_shift()) ? 1 : 0;
            else if (match(">")) lhs = (lhs > parse_shift()) ? 1 : 0;
            else break;
        }
        return lhs;
    }

    int64_t parse_shift() {
        int64_t lhs = parse_add();
        while (true) {
            if (match("<<")) lhs <<= parse_add();
            else if (match(">>")) lhs >>= parse_add();
            else break;
        }
        return lhs;
    }

    int64_t parse_add() {
        int64_t lhs = parse_mul();
        while (true) {
            if (match("+")) lhs += parse_mul();
            else if (match("-")) lhs -= parse_mul();
            else break;
        }
        return lhs;
    }

    int64_t parse_mul() {
        int64_t lhs = parse_unary();
        while (true) {
            if (match("*")) {
                lhs *= parse_unary();
            } else if (match("/")) {
                int64_t rhs = parse_unary();
                if (rhs == 0) {
                    diags_.error(span_, "division by zero in #if expression");
                    return 0;
                }
                lhs /= rhs;
            } else if (match("%")) {
                int64_t rhs = parse_unary();
                if (rhs == 0) {
                    diags_.error(span_, "modulo by zero in #if expression");
                    return 0;
                }
                lhs %= rhs;
            } else {
                break;
            }
        }
        return lhs;
    }

    int64_t parse_unary() {
        if (match("+")) return +parse_unary();
        if (match("-")) return -parse_unary();
        if (match("!")) return !parse_unary() ? 1 : 0;
        if (match("~")) return ~parse_unary();
        return parse_primary();
    }

    int64_t parse_primary() {
        skip_ws();
        if (match("(")) {
            int64_t val = parse_ternary();
            if (!match(")")) {
                diags_.error(span_, "expected ')' in #if expression");
            }
            return val;
        }
        if (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
            int base = 10;
            if (src_[pos_] == '0' && pos_ + 1 < src_.size()) {
                char n = src_[pos_ + 1];
                if (n == 'x' || n == 'X') {
                    base = 16;
                    pos_ += 2;
                } else if (n == 'b' || n == 'B') {
                    base = 2;
                    pos_ += 2;
                } else if (std::isdigit(static_cast<unsigned char>(n))) {
                    base = 8;
                }
            }
            std::string digits;
            while (pos_ < src_.size()) {
                char c = src_[pos_];
                if (c == '\'') {
                    ++pos_;
                    continue;
                }
                bool ok = (base == 16) ? std::isxdigit(static_cast<unsigned char>(c)) != 0
                          : (base == 2) ? (c == '0' || c == '1')
                                        : std::isdigit(static_cast<unsigned char>(c)) != 0;
                if (!ok) break;
                digits.push_back(c);
                ++pos_;
            }
            while (pos_ < src_.size() &&
                   (src_[pos_] == 'u' || src_[pos_] == 'U' || src_[pos_] == 'l' ||
                    src_[pos_] == 'L')) {
                ++pos_;
            }
            return digits.empty() ? 0 : static_cast<int64_t>(std::strtoll(digits.c_str(), nullptr, base));
        }
        if (pos_ < src_.size() && is_ident_start(src_[pos_])) {
            while (pos_ < src_.size() && is_ident_char(src_[pos_])) {
                ++pos_;
            }
            // Any remaining undefined identifier in #if evaluates to 0 per C++ standard
            return 0;
        }
        diags_.error(span_, "invalid token in #if constant expression");
        if (pos_ < src_.size()) ++pos_;
        return 0;
    }

    std::string src_;
    DiagnosticEngine& diags_;
    SourceSpan span_;
    size_t pos_ = 0;
};

}  // namespace

Preprocessor::Preprocessor(SourceManager& sm, DiagnosticEngine& diags,
                           std::vector<std::string> include_dirs)
    : sm_(sm), diags_(diags), include_dirs_(std::move(include_dirs)) {
    init_predefined_macros();
}

void Preprocessor::init_predefined_macros() {
    define_macro("__CPPC__", "1");
    define_macro("_WIN64", "1");
    define_macro("__cplusplus", "202002L");
}

void Preprocessor::define_macro(const std::string& name, const std::string& value) {
    macros_[name] = Macro{false, {}, value};
}

std::string Preprocessor::trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\n')) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\n')) {
        --end;
    }
    return s.substr(start, end - start);
}

bool Preprocessor::is_currently_active() const {
    return cond_stack_.empty() || cond_stack_.back().this_active;
}

std::string Preprocessor::strip_comments_and_splice(const std::string& raw, uint32_t file_id) {
    std::string norm = normalize_newlines(raw);
    // Splice backslash-newline continuations
    std::string spliced;
    spliced.reserve(norm.size());
    for (size_t i = 0; i < norm.size(); ++i) {
        if (norm[i] == '\\' && i + 1 < norm.size() && norm[i + 1] == '\n') {
            ++i;
            continue;
        }
        spliced.push_back(norm[i]);
    }

    // Strip // and /* ... */ comments outside string/char literals
    std::string out;
    out.reserve(spliced.size());
    size_t i = 0;
    while (i < spliced.size()) {
        char c = spliced[i];
        if (c == '"' || c == '\'') {
            char quote = c;
            out.push_back(spliced[i++]);
            while (i < spliced.size()) {
                char sc = spliced[i++];
                out.push_back(sc);
                if (sc == '\\' && i < spliced.size()) {
                    out.push_back(spliced[i++]);
                } else if (sc == quote) {
                    break;
                } else if (sc == '\n') {
                    break;
                }
            }
            continue;
        }
        if (c == '/' && i + 1 < spliced.size() && spliced[i + 1] == '/') {
            i += 2;
            while (i < spliced.size() && spliced[i] != '\n') {
                ++i;
            }
            continue;
        }
        if (c == '/' && i + 1 < spliced.size() && spliced[i + 1] == '*') {
            uint32_t start = static_cast<uint32_t>(i);
            i += 2;
            bool closed = false;
            while (i < spliced.size()) {
                if (spliced[i] == '*' && i + 1 < spliced.size() && spliced[i + 1] == '/') {
                    i += 2;
                    closed = true;
                    break;
                }
                if (spliced[i] == '\n') {
                    out.push_back('\n');
                }
                ++i;
            }
            if (!closed) {
                diags_.error(SourceSpan{file_id, start, start + 2}, "unterminated block comment");
            } else {
                out.push_back(' ');
            }
            continue;
        }
        out.push_back(spliced[i++]);
    }
    return out;
}

std::string Preprocessor::stringize(const std::string& raw) {
    std::string trimmed = trim(raw);
    std::string out = "\"";
    bool prev_ws = false;
    for (char c : trimmed) {
        if (c == ' ' || c == '\t' || c == '\n') {
            if (!prev_ws) {
                out.push_back(' ');
                prev_ws = true;
            }
            continue;
        }
        prev_ws = false;
        if (c == '\\' || c == '"') {
            out.push_back('\\');
        }
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}

std::string Preprocessor::substitute_func_macro(const Macro& m,
                                                const std::vector<std::string>& args,
                                                const std::unordered_set<std::string>& expanding) {
    std::unordered_map<std::string, size_t> param_index;
    for (size_t i = 0; i < m.params.size(); ++i) {
        param_index[m.params[i]] = i;
    }

    // First pass: handle #param stringification and parameter substitution
    std::string raw_sub;
    const std::string& body = m.body;
    size_t i = 0;
    while (i < body.size()) {
        char c = body[i];
        if (c == '"' || c == '\'') {
            char quote = c;
            raw_sub.push_back(body[i++]);
            while (i < body.size()) {
                char sc = body[i++];
                raw_sub.push_back(sc);
                if (sc == '\\' && i < body.size()) {
                    raw_sub.push_back(body[i++]);
                } else if (sc == quote) {
                    break;
                }
            }
            continue;
        }
        if (c == '#' && i + 1 < body.size() && body[i + 1] == '#') {
            raw_sub += "##";
            i += 2;
            continue;
        }
        if (c == '#') {
            size_t j = i + 1;
            while (j < body.size() && (body[j] == ' ' || body[j] == '\t')) ++j;
            if (j < body.size() && is_ident_start(body[j])) {
                size_t k = j;
                while (k < body.size() && is_ident_char(body[k])) ++k;
                std::string pname = body.substr(j, k - j);
                auto pit = param_index.find(pname);
                if (pit != param_index.end()) {
                    raw_sub += stringize(args[pit->second]);
                    i = k;
                    continue;
                }
            }
        }
        if (is_ident_start(c)) {
            size_t start = i;
            while (i < body.size() && is_ident_char(body[i])) ++i;
            std::string ident = body.substr(start, i - start);
            auto pit = param_index.find(ident);
            if (pit != param_index.end()) {
                // Check if adjacent to ## (do not pre-expand pasted raw token)
                size_t left_ws = start;
                while (left_ws > 0 && (body[left_ws - 1] == ' ' || body[left_ws - 1] == '\t')) {
                    --left_ws;
                }
                bool paste_left = (left_ws >= 2 && body[left_ws - 1] == '#' && body[left_ws - 2] == '#');
                size_t right_ws = i;
                while (right_ws < body.size() && (body[right_ws] == ' ' || body[right_ws] == '\t')) {
                    ++right_ws;
                }
                bool paste_right =
                    (right_ws + 1 < body.size() && body[right_ws] == '#' && body[right_ws + 1] == '#');
                if (paste_left || paste_right) {
                    raw_sub += trim(args[pit->second]);
                } else {
                    raw_sub += expand_macros(trim(args[pit->second]), expanding);
                }
            } else {
                raw_sub += ident;
            }
            continue;
        }
        raw_sub.push_back(body[i++]);
    }

    // Second pass: perform ## token pasting outside string/char literals
    std::string pasted;
    pasted.reserve(raw_sub.size());
    i = 0;
    while (i < raw_sub.size()) {
        char c = raw_sub[i];
        if (c == '"' || c == '\'') {
            char quote = c;
            pasted.push_back(raw_sub[i++]);
            while (i < raw_sub.size()) {
                char sc = raw_sub[i++];
                pasted.push_back(sc);
                if (sc == '\\' && i < raw_sub.size()) {
                    pasted.push_back(raw_sub[i++]);
                } else if (sc == quote) {
                    break;
                }
            }
            continue;
        }
        if (c == '#' && i + 1 < raw_sub.size() && raw_sub[i + 1] == '#') {
            while (!pasted.empty() && (pasted.back() == ' ' || pasted.back() == '\t')) {
                pasted.pop_back();
            }
            i += 2;
            while (i < raw_sub.size() && (raw_sub[i] == ' ' || raw_sub[i] == '\t')) {
                ++i;
            }
            continue;
        }
        pasted.push_back(raw_sub[i++]);
    }

    return expand_macros(pasted, expanding);
}

std::string Preprocessor::expand_macros(const std::string& text,
                                        const std::unordered_set<std::string>& expanding) {
    std::string out;
    out.reserve(text.size());
    size_t i = 0;
    while (i < text.size()) {
        char c = text[i];
        if (c == '"' || c == '\'') {
            char quote = c;
            out.push_back(text[i++]);
            while (i < text.size()) {
                char sc = text[i++];
                out.push_back(sc);
                if (sc == '\\' && i < text.size()) {
                    out.push_back(text[i++]);
                } else if (sc == quote) {
                    break;
                }
            }
            continue;
        }
        if (is_ident_start(c)) {
            size_t start = i;
            while (i < text.size() && is_ident_char(text[i])) ++i;
            std::string ident = text.substr(start, i - start);
            auto it = macros_.find(ident);
            if (it == macros_.end() || expanding.count(ident)) {
                out += ident;
                continue;
            }
            const Macro& m = it->second;
            if (!m.is_function_like) {
                auto next_exp = expanding;
                next_exp.insert(ident);
                out += expand_macros(m.body, next_exp);
                continue;
            }
            // Function-like macro invocation: skip horizontal whitespace before '('
            size_t j = i;
            while (j < text.size() && (text[j] == ' ' || text[j] == '\t')) ++j;
            if (j >= text.size() || text[j] != '(') {
                out += ident;
                continue;
            }
            ++j;  // consume '('
            std::vector<std::string> args;
            std::string cur_arg;
            int paren_depth = 1;
            bool closed = false;
            while (j < text.size()) {
                char ac = text[j++];
                if (ac == '"' || ac == '\'') {
                    char quote = ac;
                    cur_arg.push_back(ac);
                    while (j < text.size()) {
                        char sc = text[j++];
                        cur_arg.push_back(sc);
                        if (sc == '\\' && j < text.size()) {
                            cur_arg.push_back(text[j++]);
                        } else if (sc == quote) {
                            break;
                        }
                    }
                    continue;
                }
                if (ac == '(') {
                    ++paren_depth;
                    cur_arg.push_back(ac);
                } else if (ac == ')') {
                    --paren_depth;
                    if (paren_depth == 0) {
                        if (!m.params.empty() || !trim(cur_arg).empty()) {
                            args.push_back(cur_arg);
                        }
                        closed = true;
                        break;
                    }
                    cur_arg.push_back(ac);
                } else if (ac == ',' && paren_depth == 1) {
                    args.push_back(cur_arg);
                    cur_arg.clear();
                } else {
                    cur_arg.push_back(ac);
                }
            }
            if (!closed || args.size() != m.params.size()) {
                out += ident;
                continue;
            }
            i = j;
            auto next_exp = expanding;
            next_exp.insert(ident);
            out += substitute_func_macro(m, args, next_exp);
            continue;
        }
        out.push_back(text[i++]);
    }
    return out;
}

std::string Preprocessor::resolve_defined(const std::string& expr) {
    std::string out;
    size_t i = 0;
    while (i < expr.size()) {
        if (is_ident_start(expr[i])) {
            size_t start = i;
            while (i < expr.size() && is_ident_char(expr[i])) ++i;
            std::string ident = expr.substr(start, i - start);
            if (ident == "defined") {
                size_t j = i;
                while (j < expr.size() && (expr[j] == ' ' || expr[j] == '\t')) ++j;
                bool has_paren = false;
                if (j < expr.size() && expr[j] == '(') {
                    has_paren = true;
                    ++j;
                    while (j < expr.size() && (expr[j] == ' ' || expr[j] == '\t')) ++j;
                }
                size_t id_start = j;
                while (j < expr.size() && is_ident_char(expr[j])) ++j;
                std::string target = expr.substr(id_start, j - id_start);
                if (has_paren) {
                    while (j < expr.size() && (expr[j] == ' ' || expr[j] == '\t')) ++j;
                    if (j < expr.size() && expr[j] == ')') ++j;
                }
                i = j;
                out += macros_.count(target) ? "1" : "0";
                continue;
            }
            out += ident;
        } else {
            out.push_back(expr[i++]);
        }
    }
    return out;
}

int64_t Preprocessor::eval_if_expr(const std::string& expr, uint32_t file_id, uint32_t offset) {
    std::string with_defined = resolve_defined(expr);
    std::string expanded = expand_macros(with_defined, {});
    SourceSpan sp{file_id, offset, offset + 1};
    ConstExprParser parser(expanded, diags_, sp);
    return parser.parse();
}

std::optional<std::string> Preprocessor::resolve_include_path(const std::string& header,
                                                              bool is_angled,
                                                              const std::string& current_dir) const {
    std::error_code ec;
    if (!is_angled && !current_dir.empty()) {
        fs::path candidate = fs::path(current_dir) / header;
        if (fs::exists(candidate, ec) && fs::is_regular_file(candidate, ec)) {
            return candidate.string();
        }
    }
    for (const auto& dir : include_dirs_) {
        fs::path candidate = fs::path(dir) / header;
        if (fs::exists(candidate, ec) && fs::is_regular_file(candidate, ec)) {
            return candidate.string();
        }
    }
#ifdef _WIN32
    {
        char exe_buf[MAX_PATH];
        DWORD len = GetModuleFileNameA(nullptr, exe_buf, MAX_PATH);
        if (len > 0 && len < MAX_PATH) {
            fs::path rel_inc = fs::path(exe_buf).parent_path() / "include" / header;
            if (fs::exists(rel_inc, ec) && fs::is_regular_file(rel_inc, ec)) {
                return rel_inc.string();
            }
        }
    }
#endif
    fs::path builtin_inc = fs::path(CPPC_INCLUDE_DIR) / header;
    if (fs::exists(builtin_inc, ec) && fs::is_regular_file(builtin_inc, ec)) {
        return builtin_inc.string();
    }
    return std::nullopt;
}

void Preprocessor::handle_directive(const std::string& line, uint32_t file_id,
                                    uint32_t line_offset, const std::string& current_dir,
                                    int depth, bool& pragma_once_seen, std::string& out) {
    size_t i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
    if (i < line.size() && line[i] == '#') ++i;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;

    size_t cmd_start = i;
    while (i < line.size() && is_ident_char(line[i])) ++i;
    std::string cmd = line.substr(cmd_start, i - cmd_start);
    std::string rest = trim(line.substr(i));
    SourceSpan sp{file_id, line_offset, line_offset + static_cast<uint32_t>(line.size())};

    if (cmd.empty()) {
        return;  // null directive '#'
    }

    // Conditionals must always be processed even in inactive branches
    if (cmd == "ifdef" || cmd == "ifndef") {
        bool parent = is_currently_active();
        bool cond = false;
        if (parent) {
            bool is_def = macros_.count(rest) > 0;
            cond = (cmd == "ifdef") ? is_def : !is_def;
        }
        cond_stack_.push_back(CondFrame{parent, parent && cond, cond, false, file_id, line_offset});
        return;
    }
    if (cmd == "if") {
        bool parent = is_currently_active();
        bool cond = parent ? (eval_if_expr(rest, file_id, line_offset) != 0) : false;
        cond_stack_.push_back(CondFrame{parent, parent && cond, cond, false, file_id, line_offset});
        return;
    }
    if (cmd == "elif") {
        if (cond_stack_.empty() || cond_stack_.back().seen_else) {
            diags_.error(sp, "stray #elif without matching #if");
            return;
        }
        CondFrame& top = cond_stack_.back();
        if (!top.parent_active || top.any_taken) {
            top.this_active = false;
        } else {
            bool cond = (eval_if_expr(rest, file_id, line_offset) != 0);
            top.this_active = cond;
            if (cond) top.any_taken = true;
        }
        return;
    }
    if (cmd == "else") {
        if (cond_stack_.empty() || cond_stack_.back().seen_else) {
            diags_.error(sp, "stray #else without matching #if");
            return;
        }
        CondFrame& top = cond_stack_.back();
        top.seen_else = true;
        top.this_active = top.parent_active && !top.any_taken;
        top.any_taken = true;
        return;
    }
    if (cmd == "endif") {
        if (cond_stack_.empty()) {
            diags_.error(sp, "stray #endif without matching #if");
            return;
        }
        cond_stack_.pop_back();
        return;
    }

    if (!is_currently_active()) {
        return;
    }

    if (cmd == "define") {
        // Parse macro name from untrimmed text right after "define"
        size_t p = i;
        while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
        size_t nstart = p;
        while (p < line.size() && is_ident_char(line[p])) ++p;
        std::string name = line.substr(nstart, p - nstart);
        if (name.empty()) {
            diags_.error(sp, "expected macro name in #define");
            return;
        }
        Macro m;
        // Function-like iff '(' immediately follows macro name with NO whitespace
        if (p < line.size() && line[p] == '(') {
            m.is_function_like = true;
            ++p;
            while (p < line.size()) {
                while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
                if (p < line.size() && line[p] == ')') {
                    ++p;
                    break;
                }
                size_t pstart = p;
                while (p < line.size() && is_ident_char(line[p])) ++p;
                std::string param = line.substr(pstart, p - pstart);
                if (!param.empty()) {
                    m.params.push_back(param);
                }
                while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
                if (p < line.size() && line[p] == ',') {
                    ++p;
                } else if (p < line.size() && line[p] == ')') {
                    ++p;
                    break;
                } else {
                    diags_.error(sp, "malformed macro parameter list");
                    return;
                }
            }
        }
        while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
        m.body = trim(line.substr(p));
        macros_[name] = std::move(m);
        return;
    }
    if (cmd == "undef") {
        macros_.erase(rest);
        return;
    }
    if (cmd == "pragma") {
        if (rest == "once") {
            pragma_once_seen = true;
        }
        return;
    }
    if (cmd == "include") {
        if (depth > 64) {
            diags_.error(sp, "#include nested too deeply (exceeded 64)");
            return;
        }
        std::string target = rest;
        if (!target.empty() && target[0] != '"' && target[0] != '<') {
            target = trim(expand_macros(target, {}));
        }
        bool is_angled = false;
        std::string header;
        if (target.size() >= 2 && target.front() == '"' && target.back() == '"') {
            header = target.substr(1, target.size() - 2);
            is_angled = false;
        } else if (target.size() >= 2 && target.front() == '<' && target.back() == '>') {
            header = target.substr(1, target.size() - 2);
            is_angled = true;
        } else {
            diags_.error(sp, "expected \"filename\" or <filename> after #include");
            return;
        }
        auto resolved = resolve_include_path(header, is_angled, current_dir);
        if (!resolved.has_value()) {
            diags_.error(sp, "file not found: '" + header + "'");
            return;
        }
        std::string key = canonical_key(*resolved);
        if (pragma_once_files_.count(key)) {
            return;
        }
        std::ifstream in(*resolved, std::ios::binary);
        if (!in) {
            diags_.error(sp, "could not read included file: '" + *resolved + "'");
            return;
        }
        std::ostringstream ss;
        ss << in.rdbuf();
        std::string inc_dir = fs::path(*resolved).parent_path().string();
        std::string inc_out;
        process_text(*resolved, ss.str(), inc_dir, depth + 1, inc_out);
        out += inc_out;
        out.push_back('\n');
        return;
    }
    if (cmd == "error") {
        diags_.error(sp, "#error " + rest);
        return;
    }
}

bool Preprocessor::process_text(const std::string& filename, const std::string& raw_text,
                                const std::string& current_dir, int depth, std::string& out) {
    uint32_t raw_id = sm_.add_virtual_file(filename + " (raw)", raw_text);
    std::string cleaned = strip_comments_and_splice(raw_text, raw_id);
    if (diags_.has_errors()) {
        return false;
    }

    size_t saved_cond_depth = cond_stack_.size();
    bool pragma_once_seen = false;
    std::string key = canonical_key(filename);

    size_t pos = 0;
    while (pos < cleaned.size()) {
        size_t line_end = cleaned.find('\n', pos);
        bool has_nl = (line_end != std::string::npos);
        std::string line =
            has_nl ? cleaned.substr(pos, line_end - pos) : cleaned.substr(pos);
        uint32_t line_offset = static_cast<uint32_t>(pos);
        pos = has_nl ? (line_end + 1) : cleaned.size();

        size_t first_non_ws = 0;
        while (first_non_ws < line.size() &&
               (line[first_non_ws] == ' ' || line[first_non_ws] == '\t')) {
            ++first_non_ws;
        }
        if (first_non_ws < line.size() && line[first_non_ws] == '#') {
            handle_directive(line, raw_id, line_offset, current_dir, depth, pragma_once_seen, out);
            out.push_back('\n');
        } else if (is_currently_active()) {
            out += expand_macros(line, {});
            if (has_nl) out.push_back('\n');
        } else if (has_nl) {
            out.push_back('\n');
        }
    }

    if (pragma_once_seen) {
        pragma_once_files_.insert(key);
    }

    while (cond_stack_.size() > saved_cond_depth) {
        CondFrame unclosed = cond_stack_.back();
        cond_stack_.pop_back();
        diags_.error(SourceSpan{unclosed.file_id, unclosed.offset, unclosed.offset + 1},
                     "unterminated #if / #ifdef / #ifndef directive");
    }

    return !diags_.has_errors();
}

std::optional<uint32_t> Preprocessor::preprocess_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string dir = fs::path(path).parent_path().string();
    return preprocess_string(path, ss.str(), dir);
}

std::optional<uint32_t> Preprocessor::preprocess_string(const std::string& virtual_name,
                                                        const std::string& source,
                                                        const std::string& base_dir) {
    pragma_once_files_.clear();
    cond_stack_.clear();
    std::string expanded;
    if (!process_text(virtual_name, source, base_dir, 0, expanded)) {
        return std::nullopt;
    }
    return sm_.add_virtual_file(virtual_name, std::move(expanded));
}

}  // namespace cppc
