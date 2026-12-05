#pragma once

#include "common/diagnostics.hpp"
#include "common/source_manager.hpp"
#include "lex/token.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace cppc {

class Lexer {
public:
    Lexer(const SourceManager& sm, uint32_t file_id, DiagnosticEngine& diags);

    Token next_token();
    std::vector<Token> tokenize_all();

private:
    char peek(size_t offset = 0) const;
    char advance();
    bool at_end() const;

    void skip_whitespace_and_comments();
    Token lex_identifier_or_keyword();
    Token lex_number();
    Token lex_char_literal();
    Token lex_string_literal();
    Token lex_punctuator();
    uint32_t parse_escape_sequence(uint32_t esc_start);

    const std::string& src_;
    uint32_t file_id_;
    DiagnosticEngine& diags_;
    uint32_t pos_ = 0;
};

}  // namespace cppc
