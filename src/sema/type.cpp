#include "sema/type.hpp"

#include <sstream>

namespace cppc {

std::string BuiltinType::to_string() const {
    switch (kind_) {
        case TypeKind::Error: return "<error>";
        case TypeKind::Void: return "void";
        case TypeKind::Bool: return "bool";
        case TypeKind::Char: return "char";
        case TypeKind::UChar: return "unsigned char";
        case TypeKind::Short: return "short";
        case TypeKind::UShort: return "unsigned short";
        case TypeKind::Int: return "int";
        case TypeKind::UInt: return "unsigned int";
        case TypeKind::Long: return "long";
        case TypeKind::ULong: return "unsigned long";
        case TypeKind::LongLong: return "long long";
        case TypeKind::ULongLong: return "unsigned long long";
        case TypeKind::Double: return "double";
        case TypeKind::Nullptr: return "std::nullptr_t";
        default: return "<builtin>";
    }
}

uint32_t BuiltinType::size_bytes() const {
    switch (kind_) {
        case TypeKind::Bool:
        case TypeKind::Char:
        case TypeKind::UChar:
            return 1;
        case TypeKind::Short:
        case TypeKind::UShort:
            return 2;
        case TypeKind::Int:
        case TypeKind::UInt:
        case TypeKind::Long:
        case TypeKind::ULong:
            return 4;
        case TypeKind::LongLong:
        case TypeKind::ULongLong:
        case TypeKind::Double:
        case TypeKind::Nullptr:
            return 8;
        default:
            return 0;
    }
}

uint32_t BuiltinType::align_bytes() const {
    return size_bytes() ? size_bytes() : 1;
}

std::string ArrayType::to_string() const {
    return elem_->to_string() + "[" + std::to_string(count_) + "]";
}

std::string FunctionType::to_string() const {
    std::ostringstream ss;
    ss << return_type_->to_string() << "(";
    for (size_t i = 0; i < params_.size(); ++i) {
        if (i > 0) ss << ", ";
        ss << params_[i]->to_string();
    }
    if (is_variadic_) {
        if (!params_.empty()) ss << ", ";
        ss << "...";
    }
    ss << ")";
    return ss.str();
}

std::string StructType::to_string() const {
    if (ns_path_.empty()) return name_;
    std::string out;
    for (const auto& ns : ns_path_) {
        out += ns + "::";
    }
    return out + name_;
}

const FieldInfo* StructType::find_own_field(const std::string& fname) const {
    for (const auto& f : fields_) {
        if (f.name == fname) return &f;
    }
    return nullptr;
}

std::pair<const FieldInfo*, const StructType*> StructType::find_field_with_owner(
    const std::string& fname) const {
    if (const FieldInfo* f = find_own_field(fname)) {
        return {f, this};
    }
    if (base_) {
        return base_->find_field_with_owner(fname);
    }
    return {nullptr, nullptr};
}

const FieldInfo* StructType::find_field(const std::string& fname) const {
    return find_field_with_owner(fname).first;
}

bool StructType::is_derived_from(const StructType* potential_base) const {
    for (const StructType* cur = this; cur != nullptr; cur = cur->base_) {
        if (cur == potential_base) return true;
    }
    return false;
}

FunctionDecl* StructType::effective_destructor() const {
    for (const StructType* cur = this; cur != nullptr; cur = cur->base_) {
        if (cur->dtor_) return cur->dtor_;
    }
    return nullptr;
}

void StructType::compute_layout() {
    uint32_t offset = 0;
    uint32_t max_align = 1;
    if (base_) {
        offset = base_->size_bytes();
        max_align = base_->align_bytes();
        if (base_->has_vptr_) {
            vptr_offset_ = base_->vptr_offset_;
        } else if (has_vptr_) {
            uint32_t rem = offset % 8;
            if (rem != 0) offset += (8 - rem);
            vptr_offset_ = offset;
            offset += 8;
            if (max_align < 8) max_align = 8;
        }
    } else if (has_vptr_) {
        vptr_offset_ = 0;
        offset = 8;
        max_align = 8;
    }
    for (auto& f : fields_) {
        uint32_t fa = f.type ? f.type->align_bytes() : 1;
        uint32_t fs = f.type ? f.type->size_bytes() : 1;
        if (fa == 0) fa = 1;
        if (fs == 0) fs = 1;
        uint32_t rem = offset % fa;
        if (rem != 0) offset += (fa - rem);
        f.offset = offset;
        offset += fs;
        if (fa > max_align) max_align = fa;
    }
    if (offset == 0) {
        offset = 1;  // C++ empty struct has size >= 1
    } else {
        uint32_t rem = offset % max_align;
        if (rem != 0) offset += (max_align - rem);
    }
    size_ = offset;
    align_ = max_align;
    is_complete_ = true;
}

std::string EnumType::to_string() const {
    if (ns_path_.empty()) return name_;
    std::string out;
    for (const auto& ns : ns_path_) {
        out += ns + "::";
    }
    return out + name_;
}

std::optional<int64_t> EnumType::find_enumerator(const std::string& name) const {
    for (const auto& [ename, val] : enumerators_) {
        if (ename == name) return val;
    }
    return std::nullopt;
}

TypeArena::TypeArena()
    : error_(std::make_unique<BuiltinType>(TypeKind::Error)),
      void_(std::make_unique<BuiltinType>(TypeKind::Void)),
      bool_(std::make_unique<BuiltinType>(TypeKind::Bool)),
      char_(std::make_unique<BuiltinType>(TypeKind::Char)),
      uchar_(std::make_unique<BuiltinType>(TypeKind::UChar)),
      short_(std::make_unique<BuiltinType>(TypeKind::Short)),
      ushort_(std::make_unique<BuiltinType>(TypeKind::UShort)),
      int_(std::make_unique<BuiltinType>(TypeKind::Int)),
      uint_(std::make_unique<BuiltinType>(TypeKind::UInt)),
      long_(std::make_unique<BuiltinType>(TypeKind::Long)),
      ulong_(std::make_unique<BuiltinType>(TypeKind::ULong)),
      long_long_(std::make_unique<BuiltinType>(TypeKind::LongLong)),
      ulong_long_(std::make_unique<BuiltinType>(TypeKind::ULongLong)),
      double_(std::make_unique<BuiltinType>(TypeKind::Double)),
      nullptr_(std::make_unique<BuiltinType>(TypeKind::Nullptr)) {}

const Type* TypeArena::get_const_type(const Type* inner) {
    if (!inner || inner->is_const() || inner->is_reference() || inner->is_void() ||
        inner->is_error()) {
        return inner;
    }
    if (auto* arr = dynamic_cast<const ArrayType*>(inner)) {
        return get_array_type(get_const_type(arr->element_type()), arr->count());
    }
    for (const auto& existing : const_types_) {
        if (existing->inner() == inner) {
            return existing.get();
        }
    }
    auto created = std::make_unique<ConstType>(inner);
    const Type* ptr = created.get();
    const_types_.push_back(std::move(created));
    return ptr;
}

const PointerType* TypeArena::get_pointer_type(const Type* pointee) {
    for (const auto& existing : ptr_types_) {
        if (existing->pointee() == pointee) {
            return existing.get();
        }
    }
    auto created = std::make_unique<PointerType>(pointee);
    const PointerType* ptr = created.get();
    ptr_types_.push_back(std::move(created));
    return ptr;
}

const ReferenceType* TypeArena::get_reference_type(const Type* pointee, bool is_rvalue) {
    // C++ reference collapsing: (& + &) -> &, (& + &&) -> &, (&& + &) -> &, (&& + &&) -> &&
    if (pointee && pointee->is_reference()) {
        auto* inner = static_cast<const ReferenceType*>(pointee);
        bool collapsed_rval = inner->is_rvalue() && is_rvalue;
        return get_reference_type(inner->pointee(), collapsed_rval);
    }
    for (const auto& existing : ref_types_) {
        if (existing->pointee() == pointee && existing->is_rvalue() == is_rvalue) {
            return existing.get();
        }
    }
    auto created = std::make_unique<ReferenceType>(pointee, is_rvalue);
    const ReferenceType* ptr = created.get();
    ref_types_.push_back(std::move(created));
    return ptr;
}

const ArrayType* TypeArena::get_array_type(const Type* elem, uint64_t count) {
    for (const auto& existing : arr_types_) {
        if (existing->element_type() == elem && existing->count() == count) {
            return existing.get();
        }
    }
    auto created = std::make_unique<ArrayType>(elem, count);
    const ArrayType* ptr = created.get();
    arr_types_.push_back(std::move(created));
    return ptr;
}

const FunctionType* TypeArena::get_function_type(const Type* ret, std::vector<const Type*> params,
                                                 bool is_variadic) {
    for (const auto& existing : fn_types_) {
        if (existing->return_type() == ret && existing->params() == params &&
            existing->is_variadic() == is_variadic) {
            return existing.get();
        }
    }
    auto created = std::make_unique<FunctionType>(ret, std::move(params), is_variadic);
    const FunctionType* ptr = created.get();
    fn_types_.push_back(std::move(created));
    return ptr;
}

StructType* TypeArena::create_struct_type(std::string name, std::vector<std::string> ns_path,
                                           bool is_class) {
    auto created = std::make_unique<StructType>(std::move(name), std::move(ns_path), is_class);
    StructType* ptr = created.get();
    struct_types_.push_back(std::move(created));
    return ptr;
}

EnumType* TypeArena::create_enum_type(std::string name, std::vector<std::string> ns_path,
                                       bool is_scoped, const Type* underlying) {
    auto created = std::make_unique<EnumType>(std::move(name), std::move(ns_path), is_scoped,
                                            underlying ? underlying : int_type());
    EnumType* ptr = created.get();
    enum_types_.push_back(std::move(created));
    return ptr;
}

}  // namespace cppc
