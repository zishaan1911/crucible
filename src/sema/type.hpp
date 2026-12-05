#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace cppc {

enum class TypeKind {
    Error,
    Void,
    Bool,
    Int,
    Function,
};

class Type {
public:
    virtual ~Type() = default;
    virtual TypeKind kind() const = 0;
    virtual std::string to_string() const = 0;
    virtual uint32_t size_bytes() const = 0;
    virtual uint32_t align_bytes() const = 0;

    bool is_error() const { return kind() == TypeKind::Error; }
    bool is_void() const { return kind() == TypeKind::Void; }
    bool is_bool() const { return kind() == TypeKind::Bool; }
    bool is_int() const { return kind() == TypeKind::Int; }
    bool is_integral() const { return is_bool() || is_int(); }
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

class FunctionType : public Type {
public:
    FunctionType(const Type* ret, std::vector<const Type*> params)
        : return_type_(ret), params_(std::move(params)) {}

    TypeKind kind() const override { return TypeKind::Function; }
    std::string to_string() const override;
    uint32_t size_bytes() const override { return 8; }
    uint32_t align_bytes() const override { return 8; }

    const Type* return_type() const { return return_type_; }
    const std::vector<const Type*>& params() const { return params_; }

private:
    const Type* return_type_;
    std::vector<const Type*> params_;
};

class TypeArena {
public:
    TypeArena();

    const Type* error_type() const { return error_.get(); }
    const Type* void_type() const { return void_.get(); }
    const Type* bool_type() const { return bool_.get(); }
    const Type* int_type() const { return int_.get(); }

    const FunctionType* get_function_type(const Type* ret, std::vector<const Type*> params);

private:
    std::unique_ptr<BuiltinType> error_;
    std::unique_ptr<BuiltinType> void_;
    std::unique_ptr<BuiltinType> bool_;
    std::unique_ptr<BuiltinType> int_;
    std::vector<std::unique_ptr<FunctionType>> fn_types_;
};

}  // namespace cppc
