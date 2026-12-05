#pragma once

#include "ast/ast.hpp"

#include <ostream>
#include <string>

namespace cppc {

class ASTPrinter {
public:
    static void print(const TranslationUnit& tu, std::ostream& os);
    static std::string to_string(const TranslationUnit& tu);

private:
    explicit ASTPrinter(std::ostream& os) : os_(os) {}

    void indent();
    void print_type(const TypeExpr* t);
    void print_struct(const StructDecl& st);
    void print_namespace(const NamespaceDecl& ns);
    void print_function(const FunctionDecl& fn);
    void print_stmt(const Stmt& s);
    void print_expr(const Expr& e);

    std::ostream& os_;
    int depth_ = 0;
};

}  // namespace cppc
