#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace cppc {

struct FunctionDecl;
struct StructDecl;

enum class TypeKind {
    Error,
    Void,
    Bool,
    Char,
    UChar,
    Short,
    UShort,
    Int,
    UInt,
    Long,
    ULong,
    LongLong,
    ULongLong,
    Double,
    Nullptr,
    Pointer,
    Reference,
    Array,
    Const,
    Enum,
    Struct,
    Function,
};

class Type {
public:
    virtual ~Type() = default;
    virtual TypeKind kind() const = 0;
    virtual std::string to_string() const = 0;
    virtual uint32_t size_bytes() const = 0;
    virtual uint32_t align_bytes() const = 0;

    virtual const Type* unqualified() const { return this; }
    virtual const Type* strip_ref() const { return this; }
    const Type* base_type() const { return strip_ref()->unqualified(); }

    bool is_const() const { return kind() == TypeKind::Const; }
    bool is_error() const { return unqualified()->kind() == TypeKind::Error; }
    bool is_void() const { return unqualified()->kind() == TypeKind::Void; }
    bool is_bool() const { return unqualified()->kind() == TypeKind::Bool; }
    bool is_int() const { return unqualified()->kind() == TypeKind::Int; }
    bool is_floating() const { return unqualified()->kind() == TypeKind::Double; }
    bool is_nullptr() const { return unqualified()->kind() == TypeKind::Nullptr; }
    bool is_pointer() const { return unqualified()->kind() == TypeKind::Pointer; }
    bool is_reference() const { return kind() == TypeKind::Reference; }
    virtual bool is_rvalue_ref() const { return false; }
    bool is_lvalue_reference() const { return kind() == TypeKind::Reference && !is_rvalue_ref(); }
    bool is_rvalue_reference() const { return kind() == TypeKind::Reference && is_rvalue_ref(); }
    bool is_array() const { return unqualified()->kind() == TypeKind::Array; }
    bool is_enum() const { return unqualified()->kind() == TypeKind::Enum; }
    bool is_struct() const { return unqualified()->kind() == TypeKind::Struct; }

    bool is_integer() const {
        switch (unqualified()->kind()) {
            case TypeKind::Bool:
            case TypeKind::Char:
            case TypeKind::UChar:
            case TypeKind::Short:
            case TypeKind::UShort:
            case TypeKind::Int:
            case TypeKind::UInt:
            case TypeKind::Long:
            case TypeKind::ULong:
            case TypeKind::LongLong:
            case TypeKind::ULongLong:
                return true;
            default:
                return false;
        }
    }

    bool is_signed() const {
        switch (unqualified()->kind()) {
            case TypeKind::Char:
            case TypeKind::Short:
            case TypeKind::Int:
            case TypeKind::Long:
            case TypeKind::LongLong:
                return true;
            default:
                return false;
        }
    }

    bool is_unsigned() const {
        switch (unqualified()->kind()) {
            case TypeKind::Bool:
            case TypeKind::UChar:
            case TypeKind::UShort:
            case TypeKind::UInt:
            case TypeKind::ULong:
            case TypeKind::ULongLong:
                return true;
            default:
                return false;
        }
    }

    bool is_integral() const { return is_integer(); }
    bool is_arithmetic() const { return is_integer() || is_floating(); }
    bool is_scalar() const { return is_arithmetic() || is_pointer() || is_nullptr() || is_enum(); }
};

class BuiltinType : public Type {
public:
    explicit BuiltinType(TypeKind k) : kind_(k) {}

    TypeKind kind() const override { return kind_; }
    std::string to_string() const override;
    uint32_t size_bytes() const override;
    uint32_t align_bytes() const override;

private:
    TypeKind kind_;
};

class ConstType : public Type {
public:
    explicit ConstType(const Type* inner) : inner_(inner) {}

    TypeKind kind() const override { return TypeKind::Const; }
    std::string to_string() const override { return "const " + inner_->to_string(); }
    uint32_t size_bytes() const override { return inner_->size_bytes(); }
    uint32_t align_bytes() const override { return inner_->align_bytes(); }
    const Type* unqualified() const override { return inner_->unqualified(); }
    const Type* inner() const { return inner_; }

private:
    const Type* inner_;
};

class PointerType : public Type {
public:
    explicit PointerType(const Type* pointee) : pointee_(pointee) {}

    TypeKind kind() const override { return TypeKind::Pointer; }
    std::string to_string() const override { return pointee_->to_string() + "*"; }
    uint32_t size_bytes() const override { return 8; }
    uint32_t align_bytes() const override { return 8; }
    const Type* pointee() const { return pointee_; }

private:
    const Type* pointee_;
};

class ReferenceType : public Type {
public:
    explicit ReferenceType(const Type* pointee, bool is_rvalue = false)
        : pointee_(pointee), is_rvalue_(is_rvalue) {}

    TypeKind kind() const override { return TypeKind::Reference; }
    std::string to_string() const override {
        return pointee_->to_string() + (is_rvalue_ ? "&&" : "&");
    }
    uint32_t size_bytes() const override { return 8; }
    uint32_t align_bytes() const override { return 8; }
    const Type* strip_ref() const override { return pointee_; }
    bool is_rvalue_ref() const override { return is_rvalue_; }
    const Type* pointee() const { return pointee_; }
    bool is_rvalue() const { return is_rvalue_; }

private:
    const Type* pointee_;
    bool is_rvalue_ = false;
};

class ArrayType : public Type {
public:
    ArrayType(const Type* elem, uint64_t count) : elem_(elem), count_(count) {}

    TypeKind kind() const override { return TypeKind::Array; }
    std::string to_string() const override;
    uint32_t size_bytes() const override {
        return static_cast<uint32_t>(elem_->size_bytes() * count_);
    }
    uint32_t align_bytes() const override { return elem_->align_bytes(); }
    const Type* element_type() const { return elem_; }
    uint64_t count() const { return count_; }

private:
    const Type* elem_;
    uint64_t count_;
};

class FunctionType : public Type {
public:
    FunctionType(const Type* ret, std::vector<const Type*> params, bool is_variadic = false)
        : return_type_(ret), params_(std::move(params)), is_variadic_(is_variadic) {}

    TypeKind kind() const override { return TypeKind::Function; }
    std::string to_string() const override;
    uint32_t size_bytes() const override { return 8; }
    uint32_t align_bytes() const override { return 8; }

    const Type* return_type() const { return return_type_; }
    const std::vector<const Type*>& params() const { return params_; }
    bool is_variadic() const { return is_variadic_; }

private:
    const Type* return_type_;
    std::vector<const Type*> params_;
    bool is_variadic_ = false;
};

enum class Access {
    Public,
    Protected,
    Private,
};

struct FieldInfo {
    std::string name;
    const Type* type = nullptr;
    uint32_t offset = 0;
    Access access = Access::Public;
};

class StructType : public Type {
public:
    StructType(std::string name, std::vector<std::string> ns_path, bool is_class)
        : name_(std::move(name)), ns_path_(std::move(ns_path)), is_class_(is_class) {}

    TypeKind kind() const override { return TypeKind::Struct; }
    std::string to_string() const override;
    uint32_t size_bytes() const override { return size_; }
    uint32_t align_bytes() const override { return align_; }

    const std::string& name() const { return name_; }
    const std::vector<std::string>& ns_path() const { return ns_path_; }
    bool is_class() const { return is_class_; }
    bool is_complete() const { return is_complete_; }

    std::vector<FieldInfo>& fields() { return fields_; }
    const std::vector<FieldInfo>& fields() const { return fields_; }
    std::vector<FunctionDecl*>& methods() { return methods_; }
    const std::vector<FunctionDecl*>& methods() const { return methods_; }
    std::vector<FunctionDecl*>& ctors() { return ctors_; }
    const std::vector<FunctionDecl*>& ctors() const { return ctors_; }
    FunctionDecl* destructor() const { return dtor_; }
    void set_destructor(FunctionDecl* d) { dtor_ = d; }
    FunctionDecl* effective_destructor() const;

    const StructType* base() const { return base_; }
    void set_base(const StructType* b, Access acc) {
        base_ = b;
        base_access_ = acc;
    }
    Access base_access() const { return base_access_; }
    bool is_derived_from(const StructType* potential_base) const;

    bool has_vptr() const { return has_vptr_; }
    void set_has_vptr(bool v) { has_vptr_ = v; }
    uint32_t vptr_offset() const { return vptr_offset_; }
    bool is_abstract() const { return is_abstract_; }
    void set_abstract(bool a) { is_abstract_ = a; }

    std::vector<FunctionDecl*>& vtable() { return vtable_; }
    const std::vector<FunctionDecl*>& vtable() const { return vtable_; }
    const std::string& vtable_symbol() const { return vtable_symbol_; }
    void set_vtable_symbol(std::string s) { vtable_symbol_ = std::move(s); }

    const StructDecl* template_origin() const { return template_origin_; }
    const std::vector<const Type*>& template_type_args() const { return template_type_args_; }
    const std::vector<std::optional<int64_t>>& template_nontype_args() const {
        return template_nontype_args_;
    }
    void set_template_instantiation(const StructDecl* origin, std::vector<const Type*> targs,
                                    std::vector<std::optional<int64_t>> ntargs) {
        template_origin_ = origin;
        template_type_args_ = std::move(targs);
        template_nontype_args_ = std::move(ntargs);
    }

    const FieldInfo* find_own_field(const std::string& fname) const;
    std::pair<const FieldInfo*, const StructType*> find_field_with_owner(
        const std::string& fname) const;
    const FieldInfo* find_field(const std::string& fname) const;
    void compute_layout();

private:
    std::string name_;
    std::vector<std::string> ns_path_;
    bool is_class_ = false;
    bool is_complete_ = false;
    uint32_t size_ = 1;
    uint32_t align_ = 1;
    const StructType* base_ = nullptr;
    Access base_access_ = Access::Public;
    bool has_vptr_ = false;
    uint32_t vptr_offset_ = 0;
    bool is_abstract_ = false;
    std::vector<FieldInfo> fields_;
    std::vector<FunctionDecl*> methods_;
    std::vector<FunctionDecl*> ctors_;
    FunctionDecl* dtor_ = nullptr;
    std::vector<FunctionDecl*> vtable_;
    std::string vtable_symbol_;
    const StructDecl* template_origin_ = nullptr;
    std::vector<const Type*> template_type_args_;
    std::vector<std::optional<int64_t>> template_nontype_args_;
};

class EnumType : public Type {
public:
    EnumType(std::string name, std::vector<std::string> ns_path, bool is_scoped,
             const Type* underlying)
        : name_(std::move(name)),
          ns_path_(std::move(ns_path)),
          is_scoped_(is_scoped),
          underlying_(underlying) {}

    TypeKind kind() const override { return TypeKind::Enum; }
    std::string to_string() const override;
    uint32_t size_bytes() const override { return underlying_ ? underlying_->size_bytes() : 4; }
    uint32_t align_bytes() const override { return underlying_ ? underlying_->align_bytes() : 4; }

    const std::string& name() const { return name_; }
    const std::vector<std::string>& ns_path() const { return ns_path_; }
    bool is_scoped() const { return is_scoped_; }
    const Type* underlying() const { return underlying_; }
    const std::vector<std::pair<std::string, int64_t>>& enumerators() const { return enumerators_; }

    void add_enumerator(std::string name, int64_t value) {
        enumerators_.emplace_back(std::move(name), value);
    }
    std::optional<int64_t> find_enumerator(const std::string& name) const;

private:
    std::string name_;
    std::vector<std::string> ns_path_;
    bool is_scoped_ = false;
    const Type* underlying_ = nullptr;
    std::vector<std::pair<std::string, int64_t>> enumerators_;
};

class TypeArena {
public:
    TypeArena();

    const Type* error_type() const { return error_.get(); }
    const Type* void_type() const { return void_.get(); }
    const Type* bool_type() const { return bool_.get(); }
    const Type* char_type() const { return char_.get(); }
    const Type* uchar_type() const { return uchar_.get(); }
    const Type* short_type() const { return short_.get(); }
    const Type* ushort_type() const { return ushort_.get(); }
    const Type* int_type() const { return int_.get(); }
    const Type* uint_type() const { return uint_.get(); }
    const Type* long_type() const { return long_.get(); }
    const Type* ulong_type() const { return ulong_.get(); }
    const Type* long_long_type() const { return long_long_.get(); }
    const Type* ulong_long_type() const { return ulong_long_.get(); }
    const Type* double_type() const { return double_.get(); }
    const Type* nullptr_type() const { return nullptr_.get(); }

    const Type* get_const_type(const Type* inner);
    const PointerType* get_pointer_type(const Type* pointee);
    const ReferenceType* get_reference_type(const Type* pointee, bool is_rvalue = false);
    const ReferenceType* get_rvalue_reference_type(const Type* pointee) {
        return get_reference_type(pointee, true);
    }
    const ArrayType* get_array_type(const Type* elem, uint64_t count);
    const FunctionType* get_function_type(const Type* ret, std::vector<const Type*> params,
                                          bool is_variadic = false);
    StructType* create_struct_type(std::string name, std::vector<std::string> ns_path,
                                   bool is_class);
    EnumType* create_enum_type(std::string name, std::vector<std::string> ns_path, bool is_scoped,
                               const Type* underlying);

private:
    std::unique_ptr<BuiltinType> error_;
    std::unique_ptr<BuiltinType> void_;
    std::unique_ptr<BuiltinType> bool_;
    std::unique_ptr<BuiltinType> char_;
    std::unique_ptr<BuiltinType> uchar_;
    std::unique_ptr<BuiltinType> short_;
    std::unique_ptr<BuiltinType> ushort_;
    std::unique_ptr<BuiltinType> int_;
    std::unique_ptr<BuiltinType> uint_;
    std::unique_ptr<BuiltinType> long_;
    std::unique_ptr<BuiltinType> ulong_;
    std::unique_ptr<BuiltinType> long_long_;
    std::unique_ptr<BuiltinType> ulong_long_;
    std::unique_ptr<BuiltinType> double_;
    std::unique_ptr<BuiltinType> nullptr_;

    std::vector<std::unique_ptr<ConstType>> const_types_;
    std::vector<std::unique_ptr<PointerType>> ptr_types_;
    std::vector<std::unique_ptr<ReferenceType>> ref_types_;
    std::vector<std::unique_ptr<ArrayType>> arr_types_;
    std::vector<std::unique_ptr<FunctionType>> fn_types_;
    std::vector<std::unique_ptr<StructType>> struct_types_;
    std::vector<std::unique_ptr<EnumType>> enum_types_;
};

}  // namespace cppc
