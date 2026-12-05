#include "sema/type.hpp"

#include <sstream>

namespace cppc {

std::string BuiltinType::to_string() const {
    switch (kind_) {
        case TypeKind::Error: return "<error>";
        case TypeKind::Void: return "void";
        case TypeKind::Bool: return "bool";
        case TypeKind::Int: return "int";
        case TypeKind::Function: return "<fn>";
    }
    return "<unknown>";
}

uint32_t BuiltinType::size_bytes() const {
    switch (kind_) {
        case TypeKind::Bool: return 1;
        case TypeKind::Int: return 4;
        default: return 0;
    }
}

uint32_t BuiltinType::align_bytes() const {
    switch (kind_) {
        case TypeKind::Bool: return 1;
        case TypeKind::Int: return 4;
        default: return 1;
    }
}

std::string FunctionType::to_string() const {
    std::ostringstream ss;
    ss << return_type_->to_string() << "(";
    for (size_t i = 0; i < params_.size(); ++i) {
        if (i > 0) ss << ", ";
        ss << params_[i]->to_string();
    }
    ss << ")";
    return ss.str();
}

TypeArena::TypeArena()
    : error_(std::make_unique<BuiltinType>(TypeKind::Error)),
      void_(std::make_unique<BuiltinType>(TypeKind::Void)),
      bool_(std::make_unique<BuiltinType>(TypeKind::Bool)),
      int_(std::make_unique<BuiltinType>(TypeKind::Int)) {}

const FunctionType* TypeArena::get_function_type(const Type* ret, std::vector<const Type*> params) {
    for (const auto& existing : fn_types_) {
        if (existing->return_type() == ret && existing->params() == params) {
            return existing.get();
        }
    }
    auto created = std::make_unique<FunctionType>(ret, std::move(params));
    const FunctionType* ptr = created.get();
    fn_types_.push_back(std::move(created));
    return ptr;
}

}  // namespace cppc
