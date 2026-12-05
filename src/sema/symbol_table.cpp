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
        std::make_unique<Symbol>(Symbol{kind, name, type, decl_span, func_decl, false, {}});
    Symbol* ptr = sym.get();
    arena_.push_back(std::move(sym));
    current.emplace(name, ptr);
    return ptr;
}

Symbol* SymbolTable::lookup(const std::string& name) const {
    for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
        auto found = it->find(name);
        if (found != it->end()) {
            return found->second;
        }
    }
    return nullptr;
}

Symbol* SymbolTable::lookup_current_scope(const std::string& name) const {
    const auto& current = scopes_.back();
    auto found = current.find(name);
    return (found != current.end()) ? found->second : nullptr;
}

}  // namespace cppc
