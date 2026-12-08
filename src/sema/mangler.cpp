#include "sema/mangler.hpp"

#include <sstream>

namespace cppc {

namespace {

std::string encode_len_name(const std::string& s) {
    return std::to_string(s.size()) + s;
}

std::string encode_operator_or_name(const std::string& name) {
    if (name == "operator+") return "pl";
    if (name == "operator-") return "mi";
    if (name == "operator*") return "ml";
    if (name == "operator/") return "dv";
    if (name == "operator%") return "rm";
    if (name == "operator==") return "eq";
    if (name == "operator!=") return "ne";
    if (name == "operator<") return "lt";
    if (name == "operator<=") return "le";
    if (name == "operator>") return "gt";
    if (name == "operator>=") return "ge";
    if (name == "operator<<") return "ls";
    if (name == "operator>>") return "rs";
    if (name == "operator+=") return "pL";
    if (name == "operator-=") return "mI";
    if (name == "operator=") return "aS";
    if (name == "operator[]") return "ix";
    if (name == "operator()") return "cl";
    if (name == "operator->") return "pt";
    if (name == "operator!") return "nt";
    return encode_len_name(name);
}

}  // namespace

std::string Mangler::mangle_type(const Type* type) {
    if (!type) return "v";
    switch (type->kind()) {
        case TypeKind::Error: return "v";
        case TypeKind::Void: return "v";
        case TypeKind::Bool: return "b";
        case TypeKind::Char: return "c";
        case TypeKind::UChar: return "h";
        case TypeKind::Short: return "s";
        case TypeKind::UShort: return "t";
        case TypeKind::Int: return "i";
        case TypeKind::UInt: return "j";
        case TypeKind::Long: return "l";
        case TypeKind::ULong: return "m";
        case TypeKind::LongLong: return "x";
        case TypeKind::ULongLong: return "y";
        case TypeKind::Double: return "d";
        case TypeKind::Nullptr: return "Dn";
        case TypeKind::Const: {
            auto* ct = static_cast<const ConstType*>(type);
            return "K" + mangle_type(ct->inner());
        }
        case TypeKind::Pointer: {
            auto* pt = static_cast<const PointerType*>(type);
            return "P" + mangle_type(pt->pointee());
        }
        case TypeKind::Reference: {
            auto* rt = static_cast<const ReferenceType*>(type);
            return (rt->is_rvalue() ? "O" : "R") + mangle_type(rt->pointee());
        }
        case TypeKind::Array: {
            auto* at = static_cast<const ArrayType*>(type);
            return "A" + std::to_string(at->count()) + "_" + mangle_type(at->element_type());
        }
        case TypeKind::Enum: {
            auto* et = static_cast<const EnumType*>(type);
            if (et->ns_path().empty()) {
                return encode_len_name(et->name());
            }
            std::ostringstream ss;
            ss << "N";
            for (const auto& ns : et->ns_path()) {
                ss << encode_len_name(ns);
            }
            ss << encode_len_name(et->name()) << "E";
            return ss.str();
        }
        case TypeKind::Struct: {
            auto* st = static_cast<const StructType*>(type);
            if (st->ns_path().empty()) {
                return encode_len_name(st->name());
            }
            std::ostringstream ss;
            ss << "N";
            for (const auto& ns : st->ns_path()) {
                ss << encode_len_name(ns);
            }
            ss << encode_len_name(st->name()) << "E";
            return ss.str();
        }
        case TypeKind::Function:
            return "F";
    }
    return "v";
}

std::string Mangler::mangle_function(const std::vector<std::string>& ns_path,
                                     const std::string& name,
                                     const std::vector<const Type*>& param_types,
                                     bool is_extern_c, bool is_variadic) {
    if (is_extern_c || (ns_path.empty() && name == "main")) {
        return name;
    }

    std::ostringstream ss;
    ss << "_Z";
    if (!ns_path.empty()) {
        ss << "N";
        for (const auto& ns : ns_path) {
            ss << encode_len_name(ns);
        }
        ss << encode_operator_or_name(name) << "E";
    } else {
        ss << encode_operator_or_name(name);
    }

    if (param_types.empty() && !is_variadic) {
        ss << "v";
    } else {
        for (const Type* pt : param_types) {
            ss << mangle_type(pt);
        }
        if (is_variadic) {
            ss << "z";
        }
    }
    return ss.str();
}

std::string Mangler::mangle_method(const std::vector<std::string>& ns_path,
                                   const std::string& struct_name,
                                   const std::string& method_name,
                                   const std::vector<const Type*>& param_types,
                                   bool is_const_method, bool is_ctor, bool is_dtor) {
    std::ostringstream ss;
    ss << "_ZN";
    if (is_const_method) ss << "K";
    for (const auto& ns : ns_path) {
        ss << encode_len_name(ns);
    }
    ss << encode_len_name(struct_name);
    if (is_ctor) {
        ss << "C1";
    } else if (is_dtor) {
        ss << "D1";
    } else {
        ss << encode_operator_or_name(method_name);
    }
    ss << "E";
    if (param_types.empty()) {
        ss << "v";
    } else {
        for (const Type* pt : param_types) {
            ss << mangle_type(pt);
        }
    }
    return ss.str();
}

std::string Mangler::mangle_global(const std::vector<std::string>& ns_path,
                                   const std::string& name, bool is_extern_c) {
    if (is_extern_c) {
        return name;
    }
    if (ns_path.empty()) {
        return "_ZGV" + encode_len_name(name);
    }
    std::ostringstream ss;
    ss << "_ZN";
    for (const auto& ns : ns_path) {
        ss << encode_len_name(ns);
    }
    ss << encode_len_name(name) << "E";
    return ss.str();
}

std::string Mangler::mangle_vtable(const std::vector<std::string>& ns_path,
                                   const std::string& struct_name) {
    if (ns_path.empty()) {
        return "_ZTV" + encode_len_name(struct_name);
    }
    std::ostringstream ss;
    ss << "_ZTVN";
    for (const auto& ns : ns_path) {
        ss << encode_len_name(ns);
    }
    ss << encode_len_name(struct_name) << "E";
    return ss.str();
}

std::string Mangler::mangle_template_function(const std::vector<std::string>& ns_path,
                                              const std::string& name,
                                              const std::string& mangled_targs,
                                              const std::vector<const Type*>& param_types) {
    std::ostringstream ss;
    ss << "_Z";
    if (!ns_path.empty()) {
        ss << "N";
        for (const auto& ns : ns_path) {
            ss << encode_len_name(ns);
        }
        ss << encode_operator_or_name(name) << "I" << mangled_targs << "EE";
    } else {
        ss << encode_operator_or_name(name) << "I" << mangled_targs << "E";
    }
    if (param_types.empty()) {
        ss << "v";
    } else {
        for (const Type* pt : param_types) {
            ss << mangle_type(pt);
        }
    }
    return ss.str();
}

}  // namespace cppc
