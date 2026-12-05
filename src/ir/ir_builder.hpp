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
        const std::vector<std::unique_ptr<StructDecl>>& structs,
        const std::vector<std::unique_ptr<GlobalVarDecl>>& globals,
        const std::vector<std::unique_ptr<FunctionDecl>>& functions,
        const std::vector<std::unique_ptr<NamespaceDecl>>& namespaces, IRModule& mod,
        std::unordered_map<std::string, const FunctionDecl*>& unique_fns,
        std::vector<std::string>& order);
    void build_global(const GlobalVarDecl& gv, IRModule& mod);
    bool eval_const_scalar(const Expr* e, const Type* target_type,
                           std::vector<uint8_t>& out_bytes, std::string& out_str_label);
    void build_function(const FunctionDecl& fn_decl);

    void lower_stmt(const Stmt& stmt);
    void lower_block(const BlockStmt& block, bool push_scope);
    Operand lower_expr(const Expr& expr);
    Operand lower_lvalue_addr(const Expr& expr);
    void lower_struct_expr(const Expr& expr, Operand dst_ptr);
    void lower_ctor_call(const FunctionDecl* ctor, const StructType* st, Operand this_ptr,
                         const std::vector<std::unique_ptr<Expr>>& args);
    void lower_call_args(const FunctionType* fn_type, const FunctionDecl* callee,
                         const std::vector<std::unique_ptr<Expr>>& args,
                         std::vector<Operand>& out_operands);
    void lower_call_arg_ptrs(const FunctionType* fn_type, const FunctionDecl* callee,
                             const std::vector<const Expr*>& args,
                             std::vector<Operand>& out_operands);
    Operand lower_call_raw(const CallExpr& c);
    Operand lower_method_call_raw(const MethodCallExpr& mc);
    Operand lower_op_call_raw(const FunctionDecl* op_fn, bool is_member, const Expr* lhs,
                              const Expr* rhs);
    Operand load_if_scalar_ref(Operand val, const Type* ast_type);

    Operand coerce_to(Operand val, const Type* from_t, const Type* to_t);
    Operand coerce_ir(Operand val, bool src_signed, IRType target);
    Operand to_bool(Operand val);
    Operand zero_const(IRType t);

    uint32_t create_entry_alloca(IRType elem_type, uint32_t size, uint32_t align);
    bool current_block_terminated() const;
    void emit(Instruction inst);
    void emit_memcpy(Operand dst_ptr, Operand src_ptr, uint32_t size_bytes);
    void emit_br(uint32_t target);
    void emit_cond_br(Operand cond, uint32_t t_bb, uint32_t f_bb);
    Operand emit_unary(Opcode op, IRType res_type, Operand src);
    Operand emit_binary(Opcode op, IRType res_type, Operand lhs, Operand rhs);
    Operand emit_ptr_offset(Operand base_ptr, Operand index, const Type* index_type,
                            int64_t elem_size, bool negate);

    struct DestructibleVar {
        uint32_t ptr_vreg;
        const StructType* type;
    };
    struct BranchTarget {
        uint32_t bb;
        size_t dtor_scope_depth;
    };

    void push_dtor_scope();
    void pop_dtor_scope(bool emit_dtors);
    void emit_dtors_for_scope(const std::vector<DestructibleVar>& scope);
    void emit_dtors_down_to(size_t target_depth);
    void flush_temp_dtors();
    void emit_init_vptr(const StructType* st, Operand obj_ptr);
    void emit_default_init_struct(const StructType* st, Operand obj_ptr, bool zero_scalars = false);
    void emit_dtor_epilogue();
    Operand emit_vtable_lookup(const StructType* st, Operand obj_ptr, int32_t slot);

    IRModule* cur_mod_ = nullptr;
    IRFunction* cur_fn_ = nullptr;
    uint32_t cur_bb_ = 0;
    const Type* cur_ret_ast_type_ = nullptr;
    int32_t sret_param_vreg_ = -1;
    int32_t this_param_vreg_ = -1;
    const StructType* cur_struct_ = nullptr;

    std::unordered_map<const Symbol*, uint32_t> local_allocas_;  // Symbol* -> ptr vreg id
    std::unordered_map<std::string, std::string> string_pool_;
    std::vector<BranchTarget> break_stack_;
    std::vector<BranchTarget> continue_stack_;
    std::vector<std::vector<DestructibleVar>> dtor_scopes_;
    std::vector<DestructibleVar> temp_dtors_;
    bool needs_rt_alloc_decls_ = false;
    bool cur_fn_is_dtor_ = false;
};

}  // namespace cppc
