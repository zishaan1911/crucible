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
};

struct Symbol {
    SymbolKind kind;
    std::string name;
    const Type* type = nullptr;
    SourceSpan decl_span{};
    FunctionDecl* func_decl = nullptr;
    bool is_global = false;
    std::string mangled_name;
};

class SymbolTable {
public:
    SymbolTable();

    void push_scope();
    void pop_scope();

    Symbol* declare(SymbolKind kind, const std::string& name, const Type* type,
                    SourceSpan decl_span, FunctionDecl* func_decl = nullptr);

    Symbol* lookup(const std::string& name) const;
    Symbol* lookup_current_scope(const std::string& name) const;

private:
    std::vector<std::unique_ptr<Symbol>> arena_;
    std::vector<std::unordered_map<std::string, Symbol*>> scopes_;
};

}  // namespace cppc
