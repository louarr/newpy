#pragma once

#include "ast.hpp"
#include "module_loader.hpp"
#include "types.hpp"
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace newpy {

struct TypedField {
    std::string name;
    TypePtr type;
    ExprPtr default_value; // may be null
};

struct TypedClass {
    std::string name;         // unique internal/LLVM struct key (e.g. "Vec2" or "m0_Vec2")
    std::string display_name; // user-facing class name (e.g. "Vec2")
    std::vector<TypedField> fields;
    std::string str_symbol;   // mangled __str__ symbol (empty if none)
    std::string eq_symbol;    // mangled __eq__ symbol (empty if none)
};

struct TypedStructField {
    std::string name;
    TypePtr type;                     // NewPy type (int, float, bool, str, ptr, Struct, FixedArray)
    FfiType ffi_kind = FfiType::None; // Scalar FFI kind (or Struct, or element kind if array)
    std::string sub_struct_key;       // Non-empty if field (or array element) is a struct
    int64_t array_size = -1;          // > 0 if fixed C array
    size_t byte_offset = 0;
    size_t byte_size = 0;
    size_t align = 1;
    ExprPtr default_value;            // may be null
};

struct TypedStruct {
    std::string name;         // unique internal/LLVM key (e.g. "Point" or "m0_Point")
    std::string display_name; // user-facing struct name (e.g. "Point")
    std::vector<TypedStructField> fields;
    size_t byte_size = 1;
    size_t align = 1;
    std::string str_symbol;
    std::string eq_symbol;
};

struct TypedCallbackTrampoline {
    std::string symbol;       // e.g. "__np_cb_0"
    std::string target_symbol;
    CallingConv cc = CallingConv::C;
    std::vector<TypePtr> param_types;
    std::vector<FfiTypeSpec> ffi_param_types;
    TypePtr return_type;
    FfiTypeSpec ffi_return_type;
};

struct TypedEnumVariant {
    std::string name;
    int tag = 0;
    std::vector<TypePtr> payload_types;
};

struct TypedEnum {
    std::string name;         // unique internal/LLVM key (e.g. "Color" or "m0_Color")
    std::string display_name; // user-facing enum name (e.g. "Color")
    std::vector<TypedEnumVariant> variants;
    std::unordered_map<std::string, int> variant_tags;
    std::string str_symbol;
    std::string eq_symbol;
};

struct TypedExternFunc {
    std::string key;
    std::string name;
    std::string link_name;
    std::string thunk_symbol;
    std::string library;
    ExternLinkMode link_mode = ExternLinkMode::CRT;
    CallingConv cc = CallingConv::C;
    std::vector<TypePtr> param_types;
    std::vector<FfiTypeSpec> ffi_param_types;
    TypePtr return_type;
    FfiTypeSpec ffi_return_type;
};

struct TypedExportFunc {
    std::string export_name;
    std::string target_symbol;
    CallingConv cc = CallingConv::C;
    std::vector<TypePtr> param_types;
    std::vector<FfiTypeSpec> ffi_param_types;
    TypePtr return_type;
    FfiTypeSpec ffi_return_type;
};

struct TypedVar {
    std::string name;
    TypePtr type;
    std::string llvm_name;    // for globals: "np_glob_<sym_prefix><name>"
};

struct TypedFuncWrapper {
    std::string wrapper_symbol;
    std::string target_symbol;
    std::vector<TypePtr> param_types;
    TypePtr return_type;
    bool is_extern = false;
    std::string extern_key;
};

struct TypedFunc {
    std::string symbol;
    std::string display_name;
    SourceLoc loc;
    std::vector<TypedVar> params;
    TypePtr return_type;
    std::vector<TypedVar> locals; // all local variables (excluding params)
    std::vector<StmtPtr> body;
    bool is_closure = false;
    std::vector<TypedVar> captures; // closure captures in env slot order
};

struct TypedProgram {
    std::vector<TypedClass> classes;
    std::vector<TypedStruct> structs;
    std::vector<TypedEnum> enums;
    std::vector<TypedExternFunc> externs;
    std::unordered_map<std::string, TypedExternFunc> extern_map;
    std::vector<TypedExportFunc> exports;
    std::vector<TypedCallbackTrampoline> callbacks;
    std::vector<std::string> link_libraries;
    std::vector<TypedVar> globals;
    std::vector<TypedFuncWrapper> func_wrappers;
    std::vector<TypedFunc> functions;
    std::vector<StmtPtr> top_level_stmts;
    std::vector<CompileError> warnings;

    // Optional auto-invoked `def main()` when there are no top-level executable statements
    std::string entry_main_symbol;
    TypePtr entry_main_return_type;
};

class TypeChecker {
public:
    TypedProgram check(const ModuleGraph& graph);
    TypedProgram check(const Program& prog);

private:
    struct Scope {
        std::unordered_map<std::string, TypePtr> vars;
        std::vector<std::string> var_order; // deterministic local declaration order
        bool is_global = false;
        Scope* parent = nullptr;
        bool is_lambda = false;
        std::unordered_set<std::string> captured_vars;
        std::unordered_map<std::string, CaptureInfo>* captures_out = nullptr;
        std::vector<std::string>* capture_order_out = nullptr;
        std::unordered_map<std::string, TypePtr> narrowed_vars; // var -> unwrapped inner T when proven non-None
        std::unordered_map<std::string, std::pair<std::string, TypePtr>> var_aliases; // match bind name -> {unique local slot, T}
        std::unordered_set<std::string> declared_globals; // names declared with 'global x' in this function
        std::unordered_set<std::string> used_vars;        // locals/params read at least once
        std::unordered_map<std::string, SourceLoc> var_locs; // declaration location for locals
        std::unordered_set<std::string> const_vars;       // immutable const bindings
        TypePtr return_type;                              // enclosing function/lambda return type (null at top-level)
    };

    struct FuncSig {
        std::string symbol;
        std::vector<TypePtr> param_types;
        TypePtr return_type;
        bool is_extern = false;
    };

    struct ModuleState {
        int id = 0;
        std::string name;
        std::string sym_prefix; // "" for entry module, "m<id>_" for imported modules
        bool is_stdlib = false;
        std::unordered_map<std::string, const FuncDecl*> func_decls;
        std::unordered_map<std::string, const ClassDecl*> class_decls;
        std::unordered_map<std::string, const ClassDecl*> generic_classes;
        std::unordered_map<std::string, std::string> class_keys; // local class name -> unique key
        std::unordered_map<std::string, const StructDecl*> struct_decls;
        std::unordered_map<std::string, std::string> struct_keys; // local struct name -> unique key
        std::unordered_map<std::string, const EnumDecl*> enum_decls;
        std::unordered_map<std::string, const EnumDecl*> generic_enums;
        std::unordered_map<std::string, std::string> enum_keys; // local enum name -> unique key
        std::unordered_map<std::string, const TypeAliasDecl*> type_aliases;
        std::unordered_map<std::string, std::vector<const ImplDecl*>> generic_enum_impls;
        std::unordered_map<std::string, const TraitDecl*> trait_decls;
        std::unordered_map<std::string, TypedExternFunc> extern_funcs;
        std::vector<std::string> extern_order;
        Scope global_scope;

        // import mod [as alias] -> target module id
        std::unordered_map<std::string, int> module_aliases;
        std::unordered_map<std::string, SourceLoc> module_alias_locs;
        std::vector<std::string> module_alias_order;
        mutable std::unordered_set<std::string> used_module_aliases;
        // from mod import sym [as alias] -> (target module id, original symbol name)
        std::unordered_map<std::string, std::pair<int, std::string>> imported_symbols;
        std::unordered_map<std::string, SourceLoc> imported_symbol_locs;
        std::vector<std::string> imported_symbol_order;
        mutable std::unordered_set<std::string> used_imported_symbols;
    };

    // Resolve syntactic TypeAnnot to TypePtr in current module
    std::unordered_map<std::string, TypePtr> active_type_params_;
    std::unordered_set<std::string> resolving_aliases_;
    struct GenericOrigin {
        int owner_mod = 0;
        std::string base_name;
        std::vector<TypePtr> type_args;
    };
    std::unordered_map<std::string, std::unordered_map<std::string, TypePtr>> class_type_bindings_;
    std::unordered_map<std::string, GenericOrigin> class_generic_origin_;
    std::unordered_map<std::string, GenericOrigin> enum_generic_origin_;
    bool allow_unresolved_generic_ = false;
    std::vector<std::unique_ptr<ClassDecl>> instantiated_generic_classes_;
    std::string instantiate_generic_class(
        int owner_mod,
        const std::string& name,
        const std::vector<TypePtr>& type_args,
        const SourceLoc& loc
    );
    void check_trait_bounds(
        int owner_mod,
        const std::vector<std::pair<std::string, std::vector<std::string>>>& bounds,
        const std::unordered_map<std::string, TypePtr>& bindings,
        const SourceLoc& loc
    );
    std::string instantiate_generic_enum(
        int owner_mod,
        const std::string& name,
        const std::vector<TypePtr>& type_args,
        const SourceLoc& loc
    );
    TypePtr resolve_type_alias(
        int owner_mod,
        const TypeAliasDecl& alias,
        const std::vector<TypeAnnot>& arg_annots,
        const SourceLoc& loc
    );
    std::string resolve_concrete_enum_alias(
        int owner_mod,
        const std::string& name,
        const SourceLoc& loc
    );
    std::string resolve_generic_enum_key(
        const Expr& obj,
        const std::vector<TypeAnnot>& targs,
        const Scope& scope,
        const SourceLoc& loc
    );
    std::string resolve_generic_enum_match(
        const MatchPattern& pat,
        const TypePtr& base_subj
    );
    static bool expr_to_type_annot(const Expr& e, TypeAnnot& out);

    TypePtr resolve_annot(const TypeAnnot& annot);
    void bind_type_params_from_actual(const TypeAnnot& annot, TypePtr actual, const SourceLoc& loc);
    std::pair<FfiTypeSpec, TypePtr> resolve_ffi_annot(const TypeAnnot& annot, bool is_return);
    void resolve_struct_type_by_key(
        const std::string& skey,
        std::unordered_set<std::string>& visiting,
        std::unordered_set<std::string>& visited
    );
    static std::pair<size_t, size_t> scalar_ffi_size_align(FfiType t);
    static ExternLinkMode classify_extern_library(const std::string& library);
    void validate_dict_key_type(const TypePtr& key_ty, const SourceLoc& loc) const;

    // Function & method monomorphization
    FuncSig instantiate_function(
        const FuncDecl& decl,
        int owner_mod,
        const std::vector<TypePtr>& arg_types,
        const SourceLoc& call_loc,
        std::vector<ExprPtr>* call_args = nullptr,
        bool has_self_prepended = false,
        const std::unordered_map<std::string, TypePtr>* explicit_type_args = nullptr
    );

    bool is_fully_annotated(const FuncDecl& decl) const;
    bool definitely_returns(const std::vector<StmtPtr>& stmts) const;

    // Statement & expression type checking
    void check_stmts(std::vector<StmtPtr>& stmts, Scope& scope, TypePtr expected_ret, bool in_loop, bool& saw_return);
    void check_stmt(Stmt& stmt, Scope& scope, TypePtr expected_ret, bool in_loop, bool& saw_return);
    TypePtr check_expr(Expr& expr, Scope& scope);
    TypePtr check_expr_with_expected(Expr& expr, Scope& scope, TypePtr expected);
    TypePtr check_lambda_expr(LambdaExpr& lam, const SourceLoc& loc, Scope& scope, TypePtr expected);
    TypePtr check_call(CallExpr& call, const SourceLoc& loc, Scope& scope);
    TypePtr check_class_constructor(CallExpr& call, const std::string& class_key, const std::string& display_name,
                                    const SourceLoc& loc, Scope& scope);
    TypePtr check_struct_constructor(CallExpr& call, const std::string& struct_key, const std::string& display_name,
                                     const SourceLoc& loc, Scope& scope);
    std::string register_callback_trampoline(const FuncDecl& decl, int owner_mod, CallingConv cc,
                                             const SourceLoc& loc);
    TypePtr check_builtin_call(CallExpr& call, const std::string& name, const SourceLoc& loc, Scope& scope);
    TypePtr check_list_method(CallExpr& call, MemberExpr& mem, TypePtr list_ty, const SourceLoc& loc, Scope& scope);
    TypePtr check_dict_method(CallExpr& call, MemberExpr& mem, TypePtr dict_ty, const SourceLoc& loc, Scope& scope);
    TypePtr check_str_method(CallExpr& call, MemberExpr& mem, const SourceLoc& loc, Scope& scope);
    TypePtr check_bytes_method(CallExpr& call, MemberExpr& mem, const SourceLoc& loc, Scope& scope);
    TypePtr check_extern_call(CallExpr& call, const TypedExternFunc& ext, const SourceLoc& loc, Scope& scope);
    void fill_default_args(CallExpr& call, const FuncDecl& decl, int owner_m,
                           bool has_self_prepended, std::vector<TypePtr>& arg_types);
    void reorder_kwargs(CallExpr& call, const std::vector<std::string>& param_names,
                        const std::vector<bool>& has_default, const std::string& callee_desc,
                        const SourceLoc& loc);
    void extract_all_non_null_checks(const Expr& cond, std::vector<std::string>& out) const;
    void extract_all_null_checks(const Expr& cond, std::vector<std::string>& out) const;
    void bind_assign_target(Expr& target, TypePtr rhs_ty, const SourceLoc& loc, Scope& scope);

    // First-class function & closure helpers
    struct VarLookupResult {
        TypePtr type;
        std::string global_sym;
        std::string local_name;
        bool unwrap_optional = false;
        bool is_captured = false;
    };
    VarLookupResult lookup_var_recursive(const std::string& name, Scope& scope);
    std::string register_func_wrapper(const std::string& target_sym, const std::vector<TypePtr>& param_types, TypePtr ret_type,
                                      bool is_extern = false, const std::string& extern_key = "");
    TypePtr resolve_named_func_value(const FuncDecl& decl, int owner_mod, const SourceLoc& loc,
                                     TypePtr expected, std::string& out_wrapper_sym);
    void validate_comparable_sort_key(const TypePtr& ty, const SourceLoc& loc) const;

    // Variable lookup: returns {resolved_type, "@np_glob_..." or "" if local}
    std::pair<TypePtr, std::string> lookup_var_with_global(const std::string& name, const Scope& scope) const;

    // Optional implicit lifting (T -> T?) and flow-sensitive null-check recognition
    bool unify_or_lift(TypePtr expected, Expr& rhs_expr, const std::string& context);
    std::pair<std::string, bool> extract_null_check(const Expr& cond) const;

    // Finalization pass: ensure no unresolved TypeVars remain
    void finalize_stmts(std::vector<StmtPtr>& stmts);
    void finalize_expr(Expr& expr);

    TypeEngine te_;

    std::vector<ModuleState> mod_states_;
    int cur_mod_ = 0;

    std::unordered_map<std::string, std::unordered_map<std::string, const FuncDecl*>> class_methods_;
    std::unordered_map<std::string, int> class_owner_mod_;
    std::unordered_map<std::string, TypedClass> typed_classes_;
    std::vector<std::string> class_order_;

    std::unordered_map<std::string, int> struct_owner_mod_;
    std::unordered_map<std::string, TypedStruct> typed_structs_;
    std::vector<std::string> struct_order_;

    std::unordered_map<std::string, std::unordered_map<std::string, const FuncDecl*>> struct_methods_;
    std::unordered_map<std::string, std::unordered_map<std::string, const FuncDecl*>> enum_methods_;
    std::vector<std::unique_ptr<FuncDecl>> owned_impl_methods_;
    std::unordered_map<std::string, int> enum_owner_mod_;
    std::unordered_map<std::string, TypedEnum> typed_enums_;
    std::vector<std::string> enum_order_;
    int match_bind_counter_ = 0;

    // Deduplicated global extern declarations, exports, callbacks, and link libraries
    std::unordered_map<std::string, TypedExternFunc> all_externs_;
    std::vector<std::string> all_extern_order_;
    std::vector<TypedExportFunc> typed_exports_;
    std::vector<TypedCallbackTrampoline> callbacks_;
    std::unordered_map<std::string, std::string> callback_cache_;
    std::vector<std::string> link_libraries_;

    // Cache of instantiated / checked functions by mangled symbol
    std::unordered_map<std::string, FuncSig> instantiated_sigs_;
    std::vector<TypedFunc> typed_funcs_;
    int lambda_counter_ = 0;
    std::unordered_map<std::string, TypedFuncWrapper> func_wrapper_map_;
    std::vector<std::string> func_wrapper_order_;
    std::vector<CompileError> errors_;
    std::vector<CompileError> warnings_;
};


struct ModGuard {
    int& cur;
    int prev;
    ModGuard(int& c, int next) : cur(c), prev(c) { cur = next; }
    ~ModGuard() { cur = prev; }
};

struct TypeParamGuard {
    std::unordered_map<std::string, TypePtr>& ref;
    std::unordered_map<std::string, TypePtr> saved;
    explicit TypeParamGuard(std::unordered_map<std::string, TypePtr>& r) : ref(r), saved(r) {}
    ~TypeParamGuard() { ref = std::move(saved); }
};

} // namespace newpy
