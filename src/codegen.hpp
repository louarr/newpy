#pragma once

#include "typechecker.hpp"
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace newpy {

class CodeGen {
public:
    std::string generate(const TypedProgram& prog);

private:
    struct LoopTargets {
        std::string continue_label;
        std::string break_label;
    };

    // Type helpers
    std::string llvm_type(const TypePtr& t) const;
    std::string llvm_zero(const TypePtr& t) const;
    std::string format_double(double v) const;

    // SSA & label helpers
    std::string next_reg(const std::string& hint = "t");
    std::string next_label(const std::string& hint);
    void emit_label(const std::string& label);
    void emit(const std::string& line);

    // String constant interning
    std::string intern_string(const std::string& s);

    // Variable pointer lookup (local alloca or global)
    std::string var_ptr(const std::string& name) const;
    TypePtr var_type(const std::string& name) const;

    // Pack/unpack values for 8-byte list/dict slots
    std::string pack_to_i64(const std::string& val, const TypePtr& ty);
    std::string unpack_from_i64(const std::string& raw, const TypePtr& ty);
    std::string to_double(const std::string& val, const TypePtr& ty);
    int dict_key_kind(const TypePtr& key_ty) const;
    std::string emit_to_string(const std::string& val, const TypePtr& ty);
    std::string emit_value_eq(const std::string& lhs, const std::string& rhs, const TypePtr& ty);
    void emit_store_target(const Expr& target, const std::string& val, const TypePtr& val_ty);

    // Print helper
    void emit_print_value(const std::string& val, const TypePtr& ty);

    // Function & statement generation
    void emit_function(const TypedFunc& fn);
    void emit_main(const TypedProgram& prog);
    void emit_stmts(const std::vector<StmtPtr>& stmts);
    void emit_stmt(const Stmt& stmt);

    // Expression generation -> returns SSA operand (e.g. "%t1", "42", "@.str.0")
    std::string emit_expr(const Expr& expr);
    std::string emit_binary(const BinaryExpr& bin, const TypePtr& res_ty);
    std::string emit_call(const CallExpr& call, const TypePtr& res_ty, const SourceLoc& loc);
    std::string emit_builtin(const CallExpr& call, const TypePtr& res_ty, const SourceLoc& loc);
    std::string emit_constructor(const CallExpr& call);
    std::string emit_aug_op(BinOp op, const std::string& lhs_val, const TypePtr& lhs_ty,
                            const std::string& rhs_val, const TypePtr& rhs_ty);

    // Program metadata
    const TypedProgram* prog_ = nullptr;
    std::unordered_map<std::string, const TypedClass*> class_map_;
    std::unordered_map<std::string, TypePtr> global_types_;

    // Current function state
    std::unordered_map<std::string, std::string> local_ptrs_;
    std::unordered_map<std::string, TypePtr> local_types_;
    std::vector<LoopTargets> loop_stack_;
    TypePtr current_ret_type_;
    std::string current_block_;
    bool block_terminated_ = false;
    int reg_counter_ = 0;
    int label_counter_ = 0;

    // Buffers
    std::ostringstream body_out_;
    std::vector<std::pair<std::string, std::string>> string_literals_; // (global_name, raw_bytes)
    std::unordered_map<std::string, std::string> string_intern_;
};

} // namespace newpy
