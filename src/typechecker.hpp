#pragma once

#include "ast.hpp"
#include "module_loader.hpp"
#include "types.hpp"
#include <string>
#include <unordered_map>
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

struct TypedExternFunc {
    std::string name;
    std::vector<TypePtr> param_types;
    TypePtr return_type;
};

struct TypedVar {
    std::string name;
    TypePtr type;
    std::string llvm_name;    // for globals: "np_glob_<sym_prefix><name>"
};

struct TypedFunc {
    std::string symbol;
    std::string display_name;
    std::vector<TypedVar> params;
    TypePtr return_type;
    std::vector<TypedVar> locals; // all local variables (excluding params)
    std::vector<StmtPtr> body;
};

struct TypedProgram {
    std::vector<TypedClass> classes;
    std::vector<TypedExternFunc> externs;
    std::vector<TypedVar> globals;
    std::vector<TypedFunc> functions;
    std::vector<StmtPtr> top_level_stmts;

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
        std::unordered_map<std::string, const FuncDecl*> func_decls;
        std::unordered_map<std::string, const ClassDecl*> class_decls;
        std::unordered_map<std::string, std::string> class_keys; // local class name -> unique key
        std::unordered_map<std::string, TypedExternFunc> extern_funcs;
        std::vector<std::string> extern_order;
        Scope global_scope;

        // import mod [as alias] -> target module id
        std::unordered_map<std::string, int> module_aliases;
        // from mod import sym [as alias] -> (target module id, original symbol name)
        std::unordered_map<std::string, std::pair<int, std::string>> imported_symbols;
    };

    // Resolve syntactic TypeAnnot to TypePtr in current module
    TypePtr resolve_annot(const TypeAnnot& annot);
    void validate_dict_key_type(const TypePtr& key_ty, const SourceLoc& loc) const;

    // Function & method monomorphization
    FuncSig instantiate_function(
        const FuncDecl& decl,
        int owner_mod,
        const std::vector<TypePtr>& arg_types,
        const SourceLoc& call_loc
    );

    bool is_fully_annotated(const FuncDecl& decl) const;
    bool definitely_returns(const std::vector<StmtPtr>& stmts) const;

    // Statement & expression type checking
    void check_stmts(std::vector<StmtPtr>& stmts, Scope& scope, TypePtr expected_ret, bool in_loop, bool& saw_return);
    void check_stmt(Stmt& stmt, Scope& scope, TypePtr expected_ret, bool in_loop, bool& saw_return);
    TypePtr check_expr(Expr& expr, Scope& scope);
    TypePtr check_call(CallExpr& call, const SourceLoc& loc, Scope& scope);
    TypePtr check_class_constructor(CallExpr& call, const std::string& class_key, const std::string& display_name,
                                    const SourceLoc& loc, Scope& scope);
    TypePtr check_builtin_call(CallExpr& call, const std::string& name, const SourceLoc& loc, Scope& scope);
    TypePtr check_list_method(CallExpr& call, MemberExpr& mem, TypePtr list_ty, const SourceLoc& loc, Scope& scope);
    TypePtr check_dict_method(CallExpr& call, MemberExpr& mem, TypePtr dict_ty, const SourceLoc& loc, Scope& scope);
    TypePtr check_str_method(CallExpr& call, MemberExpr& mem, const SourceLoc& loc, Scope& scope);
    void bind_assign_target(Expr& target, TypePtr rhs_ty, const SourceLoc& loc, Scope& scope);

    // Variable lookup: returns {resolved_type, "@np_glob_..." or "" if local}
    std::pair<TypePtr, std::string> lookup_var_with_global(const std::string& name, const Scope& scope) const;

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

    // Deduplicated global extern declarations by C symbol name
    std::unordered_map<std::string, TypedExternFunc> all_externs_;
    std::vector<std::string> all_extern_order_;

    // Cache of instantiated / checked functions by mangled symbol
    std::unordered_map<std::string, FuncSig> instantiated_sigs_;
    std::vector<TypedFunc> typed_funcs_;
};

} // namespace newpy
