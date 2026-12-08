#pragma once

#include "ast/ast.hpp"
#include "ast/ast_clone.hpp"
#include "common/diagnostics.hpp"
#include "sema/symbol_table.hpp"
#include "sema/type.hpp"

#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace cppc {

struct NamespaceScope {
    std::string name;
    NamespaceScope* parent = nullptr;
    std::unordered_map<std::string, std::unique_ptr<NamespaceScope>> children;
    std::unordered_map<std::string, Symbol*> symbols;
    std::unordered_map<std::string, EnumType*> enums;
    std::unordered_map<std::string, std::vector<FunctionDecl*>> overloads;
    std::unordered_map<std::string, StructDecl*> struct_templates;
    std::unordered_map<std::string, std::vector<FunctionDecl*>> func_templates;
    std::vector<NamespaceScope*> using_namespaces;
};

class Sema {
public:
    Sema(TypeArena& types, DiagnosticEngine& diags);

    bool analyze(TranslationUnit& tu);

private:
    const Type* resolve_type_expr(const TypeExpr* te);
    const Type* decay_type(const Type* t);
    const Type* usual_arithmetic_conversion(const Type* a, const Type* b);
    bool is_assignable(const Type* dst, const Type* src) const;
    bool can_bind_reference(const ReferenceType* ref_type, const Expr& init_expr,
                            const Type* init_type) const;
    bool is_lvalue(const Expr* e) const;
    bool is_xvalue(const Expr* e) const;
    bool is_modifiable_lvalue(const Expr* e) const;
    bool check_access(Access acc, const StructType* owner, SourceSpan sp,
                      const std::string& what);

    NamespaceScope* get_or_create_child_ns(NamespaceScope* parent, const std::string& name);
    NamespaceScope* resolve_namespace_path(const std::vector<std::string>& parts,
                                           bool is_global_qualified, SourceSpan err_span);
    NamespaceScope* find_qualified_namespace(const std::vector<std::string>& ns_parts,
                                             bool is_global_qualified) const;
    Symbol* lookup_symbol(const std::vector<std::string>& ns_parts, bool is_global_qualified,
                          const std::string& name);
    std::vector<FunctionDecl*> collect_overload_candidates(
        const std::vector<std::string>& ns_parts, bool is_global_qualified,
        const std::string& name);
    std::pair<StructDecl*, NamespaceScope*> lookup_struct_template(
        const std::vector<std::string>& ns_parts, bool is_global_qualified,
        const std::string& name);
    std::vector<std::pair<FunctionDecl*, NamespaceScope*>> collect_func_template_candidates(
        const std::vector<std::string>& ns_parts, bool is_global_qualified,
        const std::string& name);
    std::optional<int64_t> eval_const_int_expr(const Expr* e);
    const Type* instantiate_struct_template(StructDecl* tmpl, NamespaceScope* owner_ns,
                                            const std::vector<TemplateArg>& args,
                                            SourceSpan use_span);
    FunctionDecl* instantiate_func_template(FunctionDecl* tmpl, NamespaceScope* owner_ns,
                                            const TemplateSubst& subst,
                                            const std::string& mangled_targs, SourceSpan use_span);
    bool deduce_from_type(const TypeExpr* param_te, const Type* arg_type,
                          const std::unordered_set<std::string>& type_param_names,
                          const std::unordered_set<std::string>& nontype_param_names,
                          TemplateSubst& subst);
    bool deduce_template_args(const FunctionDecl* tmpl,
                              const std::vector<TemplateArg>& explicit_args,
                              const std::vector<const Type*>& arg_types, TemplateSubst& out_subst,
                              std::string& out_mangled_targs, SourceSpan call_span);
    FunctionDecl* resolve_overload(const std::vector<FunctionDecl*>& candidates,
                                   const std::vector<std::unique_ptr<Expr>>& args,
                                   const std::vector<const Type*>& arg_types,
                                   SourceSpan call_span, const std::string& callee_name,
                                   bool emit_diag = true,
                                   std::optional<bool> obj_const = std::nullopt);
    FunctionDecl* resolve_overload_exprs(const std::vector<FunctionDecl*>& candidates,
                                         const std::vector<const Expr*>& args,
                                         const std::vector<const Type*>& arg_types,
                                         SourceSpan call_span, const std::string& callee_name,
                                         bool emit_diag = true,
                                         std::optional<bool> obj_const = std::nullopt);

    void predeclare_namespaces(const std::vector<std::unique_ptr<NamespaceDecl>>& nss,
                               NamespaceScope* parent);
    void predeclare_structs(const std::vector<std::unique_ptr<StructDecl>>& structs,
                            const std::vector<std::unique_ptr<NamespaceDecl>>& nss,
                            NamespaceScope* scope);
    void register_container(const std::vector<TypeAliasDecl>& aliases,
                            const std::vector<UsingNamespaceDecl>& usings,
                            const std::vector<std::unique_ptr<EnumDecl>>& enums,
                            const std::vector<std::unique_ptr<StructDecl>>& structs,
                            const std::vector<std::unique_ptr<GlobalVarDecl>>& globals,
                            const std::vector<std::unique_ptr<FunctionDecl>>& functions,
                            const std::vector<std::unique_ptr<NamespaceDecl>>& sub_nss,
                            NamespaceScope* scope);
    void analyze_namespace_bodies(const NamespaceDecl& ns, NamespaceScope* scope);

    void register_enum(EnumDecl& ed, NamespaceScope* ns_scope);
    const EnumType* lookup_enum(const std::vector<std::string>& ns_parts,
                                bool is_global_qualified, const std::string& name) const;
    bool contains_auto(const TypeExpr* te) const;
    const Type* deduce_auto_type(const TypeExpr* decl_te, const Type* init_type, SourceSpan sp);
    const Type* substitute_auto(const TypeExpr* decl_te, const Type* deduced);
    const Type* analyze_lambda(LambdaExpr& lam);
    void register_struct_definition(StructDecl& sd, NamespaceScope* ns_scope);
    void analyze_struct_methods(StructDecl& sd);
    void register_alias(const TypeAliasDecl& al, NamespaceScope* ns_scope);
    void register_global(GlobalVarDecl& gv, NamespaceScope* ns_scope);
    void register_function(FunctionDecl& fn, NamespaceScope* ns_scope);
    void analyze_function(FunctionDecl& fn);

    void analyze_stmt(Stmt& stmt);
    void analyze_block(BlockStmt& block, bool push_new_scope);
    void analyze_var_decl(VarDeclStmt& decl);
    const Type* analyze_expr(Expr& expr);

    TypeArena& types_;
    DiagnosticEngine& diags_;
    SymbolTable symbols_;
    std::vector<std::unique_ptr<Symbol>> global_sym_arena_;

    std::unique_ptr<NamespaceScope> root_ns_;
    NamespaceScope* current_ns_ = nullptr;
    std::vector<std::vector<NamespaceScope*>> block_using_stack_;

    const StructType* current_struct_ = nullptr;
    bool current_method_const_ = false;
    const Type* current_return_type_ = nullptr;
    std::string current_function_name_;
    int break_depth_ = 0;
    int continue_depth_ = 0;

    TranslationUnit* current_tu_ = nullptr;
    std::unordered_map<const StructDecl*, NamespaceScope*> struct_tmpl_ns_;
    std::unordered_map<const FunctionDecl*, NamespaceScope*> func_tmpl_ns_;
    std::unordered_map<std::string, StructType*> struct_inst_cache_;
    std::unordered_map<std::string, FunctionDecl*> func_inst_cache_;
    std::vector<std::pair<StructDecl*, NamespaceScope*>> pending_struct_bodies_;
    std::vector<std::pair<FunctionDecl*, NamespaceScope*>> pending_func_bodies_;
    size_t total_instantiations_ = 0;
    size_t local_min_depth_ = 0;
    bool deducing_return_type_ = false;
    const Type* deduced_return_type_ = nullptr;
    size_t lambda_counter_ = 0;
    size_t static_local_counter_ = 0;
    std::unordered_set<const FunctionDecl*> analyzed_functions_;
    std::unordered_set<const FunctionDecl*> analyzing_functions_;
};

}  // namespace cppc
