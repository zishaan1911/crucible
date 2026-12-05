#pragma once

#include "ast/ast.hpp"
#include "ir/ir.hpp"
#include "sema/type.hpp"

#include <unordered_map>
#include <vector>

namespace cppc {

class IRBuilder {
public:
    IRModule build(const TranslationUnit& tu);

private:
    static IRType map_type(const Type* t);

    std::string intern_string(const std::string& val);
    void collect_decls(
        const std::vector<std::unique_ptr<GlobalVarDecl>>& globals,
        const std::vector<std::unique_ptr<FunctionDecl>>& functions,
        const std::vector<std::unique_ptr<NamespaceDecl>>& namespaces, IRModule& mod,
        std::unordered_map<std::string, const FunctionDecl*>& unique_fns,
        std::vector<std::string>& order);
    void build_global(const GlobalVarDecl& gv, IRModule& mod);
    bool eval_const_scalar(const Expr* e, const Type* target_type, std::vector<uint8_t>& out_bytes,
                           std::string& out_str_label);
    void build_function(const FunctionDecl& fn_decl);
    void lower_stmt(const Stmt& stmt);
    Operand lower_expr(const Expr& expr);
    Operand lower_lvalue_addr(const Expr& expr);
    Operand coerce_to(Operand val, const Type* from_t, const Type* to_t);
    Operand coerce_ir(Operand val, bool src_signed, IRType target);
    Operand to_bool(Operand val);
    Operand zero_const(IRType t);

    uint32_t create_entry_alloca(IRType elem_type, uint32_t size, uint32_t align);
    bool current_block_terminated() const;
    void emit(Instruction inst);
    void emit_br(uint32_t target);
    void emit_cond_br(Operand cond, uint32_t t_bb, uint32_t f_bb);
    Operand emit_unary(Opcode op, IRType res_type, Operand src);
    Operand emit_binary(Opcode op, IRType res_type, Operand lhs, Operand rhs);
    Operand emit_ptr_offset(Operand base_ptr, Operand index, const Type* index_type,
                            int64_t elem_size, bool negate);

    IRModule* cur_mod_ = nullptr;
    IRFunction* cur_fn_ = nullptr;
    uint32_t cur_bb_ = 0;
    const Type* cur_ret_ast_type_ = nullptr;
    std::unordered_map<const Symbol*, uint32_t> local_allocas_;  // Symbol* -> ptr vreg id
    std::unordered_map<std::string, std::string> string_pool_;
    std::vector<uint32_t> break_stack_;
    std::vector<uint32_t> continue_stack_;
};

}  // namespace cppc
