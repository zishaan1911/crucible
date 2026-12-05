#pragma once

#include "sema/type.hpp"

#include <string>
#include <vector>

namespace cppc {

class Mangler {
public:
    static std::string mangle_function(const std::vector<std::string>& ns_path,
                                       const std::string& name,
                                       const std::vector<const Type*>& param_types,
                                       bool is_extern_c, bool is_variadic = false);

    static std::string mangle_method(const std::vector<std::string>& ns_path,
                                     const std::string& struct_name,
                                     const std::string& method_name,
                                     const std::vector<const Type*>& param_types,
                                     bool is_const_method, bool is_ctor = false,
                                     bool is_dtor = false);

    static std::string mangle_global(const std::vector<std::string>& ns_path,
                                     const std::string& name, bool is_extern_c);

    static std::string mangle_vtable(const std::vector<std::string>& ns_path,
                                     const std::string& struct_name);

    static std::string mangle_template_function(const std::vector<std::string>& ns_path,
                                                const std::string& name,
                                                const std::string& mangled_targs,
                                                const std::vector<const Type*>& param_types);

    static std::string mangle_type(const Type* type);
};

}  // namespace cppc
