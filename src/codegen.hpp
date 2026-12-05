#pragma once

#include "typechecker.hpp"
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace newpy {

struct CodeGenOptions {
    bool debug_info = false;
    std::string source_file;
    std::string target_triple; // empty => host default
    bool shared_lib = false;   // true => build DLL / shared library without @main
    bool emit_trace = true;       // emit function-level np_trace_push/pop frames
    bool emit_line_trace = false; // emit per-statement np_trace_set_line updates (-g / -O0 / --trace-lines)
};

class CodeGen {
public:
    std::string generate(const TypedProgram& prog, const CodeGenOptions& opts = {});

private:
    struct LoopTargets {
        std::string continue_label;
        std::string break_label;
        int try_depth = 0;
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

    // LLVM !dbg metadata helpers
    int get_or_create_di_file(const std::string& filepath);
    int create_di_subprogram(const std::string& name, const std::string& linkage_name, const SourceLoc& loc);
    int get_or_create_di_loc(int line, int col, int scope_id);

    // Variable pointer lookup (local alloca or global)
    std::string var_ptr(const std::string& name) const;
    TypePtr var_type(const std::string& name) const;

    // Pack/unpack values for 8-byte list/dict slots & Optionals
    std::string pack_to_i64(const std::string& val, const TypePtr& ty);
    std::string unpack_from_i64(const std::string& raw, const TypePtr& ty);
    std::string emit_box_optional(const std::string& val, const TypePtr& inner_ty);
    std::string emit_unbox_optional(const std::string& opt_ptr, const TypePtr& inner_ty);
    std::string emit_box_closure(const std::string& fn_sym, const std::string& env_ptr);
    std::pair<std::string, std::string> emit_extract_closure(const std::string& closure_ptr);
    std::string to_double(const std::string& val, const TypePtr& ty);
    int dict_key_kind(const TypePtr& key_ty) const;
    std::string emit_to_string(const std::string& val, const TypePtr& ty);
    std::string emit_value_eq(const std::string& lhs, const std::string& rhs, const TypePtr& ty);
    void emit_store_target(const Expr& target, const std::string& val, const TypePtr& val_ty);

    // Print helper
    void emit_print_value(const std::string& val, const TypePtr& ty);

    // Function & statement generation
    void emit_function(const TypedFunc& fn);
    void emit_enum_helpers(const TypedEnum& ten);
    void emit_struct_helpers(const TypedStruct& ts);
    std::string emit_struct_field_load(const std::string& fptr, const TypedStructField& sf);
    void emit_struct_field_store(const std::string& fptr, const TypedStructField& sf,
                                 const std::string& val, const TypePtr& val_ty);
    std::string emit_fixed_elem_load(const std::string& eptr, FfiType ffi_el, const std::string& sub_key);
    void emit_fixed_elem_store(const std::string& eptr, FfiType ffi_el, const std::string& sub_key,
                               const std::string& val);
    void emit_shared_init(const TypedProgram& prog);
    void emit_main(const TypedProgram& prog);
    void emit_stmts(const std::vector<StmtPtr>& stmts);
    void emit_stmt(const Stmt& stmt);

    // Expression generation -> returns SSA operand (e.g. "%t1", "42", "@.str.0")
    std::string emit_expr(const Expr& expr);
    std::string emit_expr_inner(const Expr& expr, const TypePtr& val_ty);
    std::string emit_binary(const BinaryExpr& bin, const TypePtr& res_ty);
    std::string emit_call(const CallExpr& call, const TypePtr& res_ty, const SourceLoc& loc);
    std::string emit_builtin(const CallExpr& call, const TypePtr& res_ty, const SourceLoc& loc);
    std::string emit_constructor(const CallExpr& call);
    std::string emit_aug_op(BinOp op, const std::string& lhs_val, const TypePtr& lhs_ty,
                            const std::string& rhs_val, const TypePtr& rhs_ty);

    // Program metadata
    const TypedProgram* prog_ = nullptr;
    std::unordered_map<std::string, const TypedClass*> class_map_;
    std::unordered_map<std::string, const TypedStruct*> struct_map_;
    std::unordered_map<std::string, const TypedEnum*> enum_map_;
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
    int try_depth_ = 0;
    std::vector<const Stmt*> defer_stack_;
    const Expr* opt_chain_recv_expr_ = nullptr;
    std::string opt_chain_recv_val_;
    void emit_defers_down_to(size_t target_depth);

    // FFI & calling convention helpers
    std::string ffi_llvm_type(FfiType t) const;
    std::string ffi_struct_field_llvm_type(const TypedStructField& sf) const;
    std::string ffi_struct_reg_type(size_t sz) const;
    bool ffi_needs_sret(const FfiTypeSpec& spec) const;
    std::string ffi_param_llvm_type(const FfiTypeSpec& spec) const;
    std::string ffi_ret_llvm_type(const FfiTypeSpec& spec) const;
    std::string ffi_llvm_cc(CallingConv cc) const;
    std::string ffi_cc_prefix(CallingConv cc) const;

    // Buffers
    std::ostringstream body_out_;
    std::vector<std::pair<std::string, std::string>> string_literals_; // (global_name, raw_bytes)
    std::unordered_map<std::string, std::string> string_intern_;

    // Debug metadata & target configuration
    CodeGenOptions cg_opts_;
    std::string target_triple_;
    bool is_windows_target_ = true;
    int next_md_id_ = 0;
    int cu_md_id_ = -1;
    int cu_file_md_id_ = -1;
    int sub_type_md_id_ = -1;
    int di_type_i64_ = -1;
    int di_type_f64_ = -1;
    int di_type_bool_ = -1;
    int di_type_ptr_ = -1;
    int di_globals_list_id_ = -1;
    int current_sp_md_id_ = -1;
    int current_dbg_loc_id_ = -1;
    std::string current_trace_file_;
    int last_trace_line_ = -1;
    std::vector<int> di_global_expr_ids_;
    std::vector<std::string> dbg_metadata_lines_;
    std::unordered_map<std::string, int> di_file_cache_;
    std::unordered_map<std::string, int> di_loc_cache_;
    int get_di_type(const TypePtr& t) const;
    void emit_dbg_local_var(const std::string& name, const std::string& slot, const TypePtr& t, int line, int arg_idx);
};


template <typename EmitFn, typename RegFn>
inline std::string marshal_to_ffi(const std::string& val, FfiType t, EmitFn&& emit_fn, RegFn&& reg_fn) {
    switch (t) {
        case FfiType::I8:
        case FfiType::U8: {
            std::string r = reg_fn("ffi_t8");
            emit_fn(r + " = trunc i64 " + val + " to i8");
            return r;
        }
        case FfiType::I16:
        case FfiType::U16: {
            std::string r = reg_fn("ffi_t16");
            emit_fn(r + " = trunc i64 " + val + " to i16");
            return r;
        }
        case FfiType::I32:
        case FfiType::U32: {
            std::string r = reg_fn("ffi_t32");
            emit_fn(r + " = trunc i64 " + val + " to i32");
            return r;
        }
        case FfiType::F32: {
            std::string r = reg_fn("ffi_f32");
            emit_fn(r + " = fptrunc double " + val + " to float");
            return r;
        }
        default:
            return val;
    }
}

template <typename EmitFn, typename RegFn>
inline std::string marshal_from_ffi(const std::string& val, FfiType t, EmitFn&& emit_fn, RegFn&& reg_fn) {
    switch (t) {
        case FfiType::I8: {
            std::string r = reg_fn("ffi_s8");
            emit_fn(r + " = sext i8 " + val + " to i64");
            return r;
        }
        case FfiType::U8: {
            std::string r = reg_fn("ffi_z8");
            emit_fn(r + " = zext i8 " + val + " to i64");
            return r;
        }
        case FfiType::I16: {
            std::string r = reg_fn("ffi_s16");
            emit_fn(r + " = sext i16 " + val + " to i64");
            return r;
        }
        case FfiType::U16: {
            std::string r = reg_fn("ffi_z16");
            emit_fn(r + " = zext i16 " + val + " to i64");
            return r;
        }
        case FfiType::I32: {
            std::string r = reg_fn("ffi_s32");
            emit_fn(r + " = sext i32 " + val + " to i64");
            return r;
        }
        case FfiType::U32: {
            std::string r = reg_fn("ffi_z32");
            emit_fn(r + " = zext i32 " + val + " to i64");
            return r;
        }
        case FfiType::F32: {
            std::string r = reg_fn("ffi_f64");
            emit_fn(r + " = fpext float " + val + " to double");
            return r;
        }
        default:
            return val;
    }
}

} // namespace newpy
