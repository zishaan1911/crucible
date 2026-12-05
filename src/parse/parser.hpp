#pragma once

#include "ast/ast.hpp"
#include "common/diagnostics.hpp"
#include "lex/token.hpp"

#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace cppc {

class Parser {
public:
    Parser(std::vector<Token> tokens, DiagnosticEngine& diags);

    std::unique_ptr<TranslationUnit> parse_translation_unit();

private:
    const Token& peek(size_t offset = 0) const;
    const Token& previous() const;
    bool check(TokenKind kind) const;
    bool at_end() const;
    const Token& advance();
    bool match(TokenKind kind);
    bool expect(TokenKind kind, const std::string& msg);

    struct SaveState {
        size_t pos = 0;
        int pending_gt = 0;
    };
    SaveState save() const { return SaveState{pos_, pending_gt_}; }
    void restore(SaveState saved) {
        pos_ = saved.pos;
        pending_gt_ = saved.pending_gt;
    }

    bool check_template_gt() const;
    bool match_template_gt();
    bool expect_template_gt(const std::string& msg);

    void synchronize_top_level();
    void synchronize_stmt();

    bool starts_type(size_t offset = 0) const;
    bool starts_qualified_name(size_t offset = 0) const;
    std::unique_ptr<TypeExpr> parse_base_type();
    std::unique_ptr<TypeExpr> parse_ptr_ref_prefixes(std::unique_ptr<TypeExpr> base);
    std::unique_ptr<TypeExpr> parse_array_suffixes(std::unique_ptr<TypeExpr> elem);
    std::unique_ptr<TypeExpr> parse_type_id();

    struct DeclContainer {
        std::vector<TypeAliasDecl>& aliases;
        std::vector<UsingNamespaceDecl>& using_directives;
        std::vector<std::unique_ptr<EnumDecl>>& enums;
        std::vector<std::unique_ptr<StructDecl>>& structs;
        std::vector<std::unique_ptr<GlobalVarDecl>>& globals;
        std::vector<std::unique_ptr<FunctionDecl>>& functions;
        std::vector<std::unique_ptr<NamespaceDecl>>& namespaces;
    };

    void parse_container_item(DeclContainer target, bool is_extern_c);
    void parse_func_or_global_into(DeclContainer target, bool is_extern_c,
                                   std::vector<TemplateParam> template_params = {});
    void parse_namespace_into(DeclContainer target);
    void parse_struct_into(DeclContainer target,
                           std::vector<TemplateParam> template_params = {});
    void parse_enum_into(DeclContainer target);
    std::vector<TemplateParam> parse_template_param_list();
    std::vector<TemplateArg> parse_template_arg_list();
    std::optional<UsingNamespaceDecl> parse_using_namespace();
    std::optional<TypeAliasDecl> parse_typedef_decl();
    std::optional<TypeAliasDecl> parse_using_alias_decl();
    std::unique_ptr<FunctionDecl> parse_function_rest(
        SourceSpan start_span, std::unique_ptr<TypeExpr> ret_type, std::string name,
        bool is_extern_c, bool allow_const_qualifier = false);
    std::unique_ptr<FunctionDecl> parse_ctor_or_dtor(const std::string& struct_name,
                                                     bool is_dtor, AccessSpecifier access,
                                                     bool is_virtual = false);
    std::string parse_operator_name();
    void register_alias_name(const std::string& name);

    std::unique_ptr<BlockStmt> parse_block();
    std::unique_ptr<Stmt> parse_stmt();
    std::unique_ptr<Stmt> parse_var_decl_stmt(bool expect_semicolon);
    std::unique_ptr<Stmt> parse_if_stmt();
    std::unique_ptr<Stmt> parse_while_stmt();
    std::unique_ptr<Stmt> parse_do_while_stmt();
    std::unique_ptr<Stmt> parse_for_stmt();
    std::unique_ptr<Stmt> parse_switch_stmt();
    std::unique_ptr<Stmt> parse_return_stmt();

    // Expressions (Pratt / precedence climbing)
    std::unique_ptr<Expr> parse_expr(int min_prec = 0);
    std::unique_ptr<Expr> parse_assignment_expr();
    std::unique_ptr<Expr> parse_initializer();
    std::unique_ptr<Expr> parse_init_list();
    std::unique_ptr<Expr> parse_unary_expr();
    std::unique_ptr<Expr> parse_postfix_expr();
    std::unique_ptr<Expr> parse_primary_expr();
    std::unique_ptr<Expr> parse_lambda_expr();

    std::vector<Token> tokens_;
    DiagnosticEngine& diags_;
    size_t pos_ = 0;
    int pending_gt_ = 0;
    std::unordered_set<std::string> known_type_names_;
    std::unordered_set<std::string> template_nontype_params_;
    std::unordered_set<std::string> known_namespaces_;
    std::vector<std::string> namespace_stack_;
};

}  // namespace cppc
