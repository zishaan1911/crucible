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

    struct LoopTargets {
        uint32_t continue_bb;
        uint32_t break_bb;
    };

    IRFunction* cur_fn_ = nullptr;
    uint32_t cur_bb_ = 0;
    const Type* cur_ret_ast_type_ = nullptr;
    std::unordered_map<const Symbol*, uint32_t> local_allocas_;  // Symbol* -> ptr vreg id
    std::vector<LoopTargets> loop_stack_;
};

}  // namespace cppc
