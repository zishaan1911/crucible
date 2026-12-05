#include "sema/symbol_table.hpp"

namespace cppc {

SymbolTable::SymbolTable() {
    push_scope();  // Global scope
}

void SymbolTable::push_scope() {
    scopes_.emplace_back();
}

void SymbolTable::pop_scope() {
    if (scopes_.size() > 1) {
        scopes_.pop_back();
    }
}

Symbol* SymbolTable::declare(SymbolKind kind, const std::string& name, const Type* type,
                             SourceSpan decl_span, FunctionDecl* func_decl) {
    auto& current = scopes_.back();
    if (current.find(name) != current.end()) {
        return nullptr;
    }
    auto sym =
        std::make_unique<Symbol>(Symbol{kind, name, type, decl_span, func_decl, false, {}, 0});
    Symbol* ptr = sym.get();
    arena_.push_back(std::move(sym));
    current.emplace(name, ptr);
    return ptr;
}

Symbol* SymbolTable::lookup(const std::string& name) const {
    return lookup_above(name, 0);
}

Symbol* SymbolTable::lookup_above(const std::string& name, size_t min_index) const {
    for (size_t i = scopes_.size(); i > min_index; --i) {
        const auto& scope = scopes_[i - 1];
        auto found = scope.find(name);
        if (found != scope.end()) {
            return found->second;
        }
    }
    return nullptr;
}

std::unordered_map<std::string, Symbol*> SymbolTable::collect_locals(size_t min_index) const {
    std::unordered_map<std::string, Symbol*> result;
    for (size_t i = min_index; i < scopes_.size(); ++i) {
        for (const auto& [name, sym] : scopes_[i]) {
            result[name] = sym;
        }
    }
    return result;
}

Symbol* SymbolTable::lookup_current_scope(const std::string& name) const {
    const auto& current = scopes_.back();
    auto found = current.find(name);
    return (found != current.end()) ? found->second : nullptr;
}

}  // namespace cppc
