#pragma once

#include "common/source_manager.hpp"

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace cppc {

class Type;
struct FunctionDecl;

enum class SymbolKind {
    Variable,
    Parameter,
    Function,
    TypeAlias,
    EnumConstant,
};

struct Symbol {
    SymbolKind kind;
    std::string name;
    const Type* type = nullptr;
    SourceSpan decl_span{};
    FunctionDecl* func_decl = nullptr;
    bool is_global = false;
    std::string mangled_name;
    int64_t enum_value = 0;
};

class SymbolTable {
public:
    SymbolTable();

    void push_scope();
    void pop_scope();

    Symbol* declare(SymbolKind kind, const std::string& name, const Type* type,
                    SourceSpan decl_span, FunctionDecl* func_decl = nullptr);

    Symbol* lookup(const std::string& name) const;
    Symbol* lookup_above(const std::string& name, size_t min_index) const;
    Symbol* lookup_current_scope(const std::string& name) const;
    size_t depth() const { return scopes_.size(); }
    std::unordered_map<std::string, Symbol*> collect_locals(size_t min_index = 1) const;

private:
    std::vector<std::unique_ptr<Symbol>> arena_;
    std::vector<std::unordered_map<std::string, Symbol*>> scopes_;
};

}  // namespace cppc
