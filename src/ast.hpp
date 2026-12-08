#pragma once

#include "common.hpp"
#include "types.hpp"
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace newpy {

struct Type;
using TypePtr = std::shared_ptr<Type>;

// =========================================================================
// Syntactic Type Annotations
// =========================================================================

struct TypeAnnot {
    SourceLoc loc;
    std::string module_qualifier;            // optional module alias, e.g. "geom" in geom.Vec2
    std::string name;                        // "int", "float", "bool", "str", "void", "list", or class/struct name
    std::vector<TypeAnnot> type_args;        // e.g. list[int] -> type_args = {int}
    int64_t array_size = -1;                 // >= 0 for fixed C array e.g. u8[16]
    bool is_optional = false;                // e.g. int? -> is_optional = true
    bool is_func = false;                    // e.g. (int, int) -> int
    std::vector<TypeAnnot> param_annots;
    std::shared_ptr<TypeAnnot> return_annot;
};

struct Expr;

struct Param {
    SourceLoc loc;
    std::string name;
    std::optional<TypeAnnot> type_annot;
    std::shared_ptr<Expr> default_value;
};

// =========================================================================
// Expressions
// =========================================================================

struct Expr;
using ExprPtr = std::unique_ptr<Expr>;

struct IntLitExpr { int64_t value; };
struct FloatLitExpr { double value; };
struct BoolLitExpr { bool value; };
struct StringLitExpr { std::string value; };
struct BytesLitExpr { std::string value; };
struct NoneLitExpr {};

struct VarExpr {
    std::string name;
    std::string resolved_global_symbol; // e.g. "@np_glob_x" or "@np_glob_m0_PI" when referencing a global
    std::string resolved_local_name;    // non-empty for match-bound aliases in scoped slots
    bool unwrap_optional = false;       // true when narrowed from T? to T inside an if/elif/else branch
    bool is_func_value = false;         // true when referencing a named def / extern def as a first-class value
    std::string resolved_func_symbol;   // wrapper symbol @np_wrap_... when is_func_value is true
};

struct ListLitExpr {
    std::vector<ExprPtr> elements;
};

struct TupleLitExpr {
    std::vector<ExprPtr> elements;
};

struct DictLitExpr {
    std::vector<std::pair<ExprPtr, ExprPtr>> entries;
};

struct ListCompExpr {
    ExprPtr elem_expr;
    std::vector<std::string> var_names;
    ExprPtr iterable;
    ExprPtr filter_cond; // optional
    // Filled by TypeChecker:
    TypePtr var_type;
    std::vector<TypePtr> var_types;
    std::vector<std::string> resolved_var_locals;
    bool is_range_loop = false;
};

struct DictCompExpr {
    ExprPtr key_expr;
    ExprPtr val_expr;
    std::vector<std::string> var_names;
    ExprPtr iterable;
    ExprPtr filter_cond; // optional
    // Filled by TypeChecker:
    TypePtr var_type;
    std::vector<TypePtr> var_types;
    std::vector<std::string> resolved_var_locals;
    bool is_range_loop = false;
};

struct FStringExpr {
    std::vector<ExprPtr> parts;
};

enum class UnaryOp { Neg, Pos, Not, BitNot };
struct UnaryExpr {
    UnaryOp op;
    ExprPtr operand;
    std::string dunder_symbol = ""; // set when unary - dispatches to __neg__
};

enum class BinOp {
    Add, Sub, Mul, Div, FloorDiv, Mod, Pow,
    BitAnd, BitOr, BitXor, Shl, Shr,
    Eq, Neq, Lt, Le, Gt, Ge,
    In, NotIn,
    And, Or,
    Coalesce
};

struct TernaryExpr {
    ExprPtr then_expr;
    ExprPtr cond;
    ExprPtr else_expr;
};

struct BinaryExpr {
    BinOp op;
    ExprPtr lhs;
    ExprPtr rhs;
    std::string dunder_symbol = ""; // set when operator dispatches to forward/reverse dunder
    bool dunder_swap_args = false;  // true for reverse dunders (__radd__, __rmul__, etc.)
};

enum class CallingConv {
    C,
    Stdcall,
    Fastcall,
    Vectorcall,
    Win64,
    SysV64
};

enum class ExternLinkMode {
    CRT,       // Default C runtime (libc / UCRT)
    ImportLib, // Linker import library (.lib / .a / bare name)
    Dynamic    // Runtime dynamic load (.dll / .so / .dylib)
};

struct CallExpr {
    ExprPtr callee;
    std::vector<TypeAnnot> type_args;     // optional explicit generic type arguments, e.g. Channel[str]()
    std::vector<ExprPtr> args;
    std::vector<std::pair<std::string, ExprPtr>> kwargs;
    // Filled in by typechecker for codegen:
    std::string resolved_callee_symbol;   // mangled LLVM symbol name or builtin tag
    bool is_builtin = false;
    bool is_constructor = false;
    bool is_method_call = false;          // callee is MemberExpr; receiver is object
    bool is_optional_chain = false;       // true for obj?.method(...)
    bool opt_chain_already_optional = false;
    std::string builtin_name;
    std::string class_name;
    std::string init_symbol;              // set when constructor invokes __init__
    bool is_enum_constructor = false;     // set when constructing a payload enum variant
    std::string enum_name;
    int enum_tag = -1;
    bool is_struct_constructor = false;   // set when constructing a C-layout struct
    std::string struct_name;
    bool is_struct_from_ptr = false;      // set when calling Struct.from_ptr(p)
    int64_t resolved_sizeof_bytes = -1;   // set for sizeof(...)
    bool is_fn_ptr = false;               // set for fn_ptr(...)
    std::string callback_symbol;          // generated C ABI trampoline symbol for fn_ptr
    bool is_indirect_call = false;        // set when calling a first-class closure value
    bool is_extern_call = false;          // set when calling an extern C/DLL function directly
    std::string extern_key;               // key in TypedProgram::extern_map
};

struct IndexExpr {
    ExprPtr object;
    ExprPtr index;
    int resolved_tuple_index = -1;
    std::string getitem_symbol = ""; // set when obj[idx] dispatches to __getitem__ or __getitem2__
    bool getitem_unpack2 = false;    // true when dispatching (r, c) to __getitem2__(self, r, c)
};

struct SliceExpr {
    ExprPtr object;
    ExprPtr start; // may be null
    ExprPtr stop;  // may be null
    ExprPtr step;  // may be null
};

struct MemberExpr {
    ExprPtr object;
    std::string member;
    std::vector<TypeAnnot> type_args;     // optional explicit generic enum type args, e.g. Result[int, str].Ok
    bool is_optional_chain = false;       // true for obj?.member
    // Filled in by typechecker:
    int field_index = -1;
    std::string resolved_global_symbol; // set when mod.GLOBAL reads an imported module's global
    bool is_enum_unit = false;          // set when Enum.Variant produces a unit enum value
    std::string enum_name;
    int enum_tag = -1;
    bool is_func_value = false;         // set when mod.fn references a module function as a first-class value
    std::string resolved_func_symbol;   // wrapper symbol
};

struct Stmt;
using StmtPtr = std::unique_ptr<Stmt>;

struct CaptureInfo {
    std::string name;
    TypePtr type;
    std::string outer_local_name; // non-empty when capturing a match-bound alias or outer local
    bool unwrap_optional = false; // true when capturing a narrowed T? variable as T
};

struct LambdaExpr {
    std::vector<Param> params;
    std::optional<TypeAnnot> return_annot;
    ExprPtr expr_body;
    std::vector<StmtPtr> block_body;
    bool is_expr_body = true;

    // Filled by typechecker:
    std::string resolved_symbol;
    std::vector<CaptureInfo> captures;
};

enum class PatternKind {
    Wildcard,
    NoneLit,
    IntLit,
    IntRange,
    BoolLit,
    StrLit,
    EnumVariant,
    BindVar,
    Tuple
};

struct MatchPattern {
    SourceLoc loc;
    PatternKind kind = PatternKind::Wildcard;
    int64_t int_val = 0;
    int64_t range_end = 0;
    bool range_inclusive = false;
    bool bool_val = false;
    std::string str_val;
    std::string module_qualifier;
    std::string enum_name;
    std::string variant_name;
    std::vector<std::string> bindings; // "_" for ignored slots, otherwise var name
    std::vector<MatchPattern> tuple_elems; // for PatternKind::Tuple
    // Filled by typechecker:
    int resolved_tag = -1;
    std::string resolved_enum_name;
    std::vector<std::string> resolved_binding_names; // same length as bindings
    std::string resolved_var_bind_name;              // for BindVar
};

struct MatchExprArm {
    SourceLoc loc;
    MatchPattern pattern;
    std::vector<MatchPattern> alt_patterns;
    ExprPtr guard;
    ExprPtr value;
};

struct MatchExpr {
    ExprPtr subject;
    std::vector<MatchExprArm> arms;
};

struct TryExpr {
    ExprPtr operand;
    // Filled by TypeChecker:
    bool is_optional = false;
    std::string src_enum_name;
    int src_ok_tag = -1;
    int src_err_tag = -1;
    TypePtr err_payload_type;
    std::string ret_enum_name;
    int ret_err_tag = -1;
};

struct Expr {
    SourceLoc loc;
    std::variant<
        IntLitExpr,
        FloatLitExpr,
        BoolLitExpr,
        StringLitExpr,
        BytesLitExpr,
        NoneLitExpr,
        VarExpr,
        ListLitExpr,
        TupleLitExpr,
        DictLitExpr,
        ListCompExpr,
        DictCompExpr,
        FStringExpr,
        UnaryExpr,
        BinaryExpr,
        TernaryExpr,
        CallExpr,
        IndexExpr,
        SliceExpr,
        MemberExpr,
        LambdaExpr,
        MatchExpr,
        TryExpr
    > node;

    // Inferred static type (filled by TypeChecker)
    TypePtr inferred_type;
    bool wrap_as_optional = false;       // codegen lifts result from T to T?
    TypePtr inner_type_before_wrap;      // original T when wrap_as_optional is true

    template <typename T>
    Expr(SourceLoc l, T&& n) : loc(std::move(l)), node(std::forward<T>(n)) {}
};

// =========================================================================
// Statements
// =========================================================================

struct ExprStmt {
    ExprPtr expr;
};

struct AssignStmt {
    ExprPtr target; // VarExpr, IndexExpr, or MemberExpr
    std::optional<TypeAnnot> type_annot; // only valid when target is VarExpr
    std::optional<BinOp> aug_op;         // for +=, -=, *=, /=, %=
    ExprPtr value;
    // Filled by TypeChecker:
    bool is_const = false;
    bool is_new_var = false;
    TypePtr var_type;
    std::string setitem_symbol; // set when obj[idx] = val dispatches to __setitem__
    std::string getitem_symbol = ""; // set when obj[idx] op= val also dispatches to __getitem__
    bool setitem_unpack2 = false; // set when obj[r, c] = val dispatches to __setitem2__(self, r, c, val)
};

struct UnpackAssignStmt {
    std::vector<ExprPtr> targets;
    ExprPtr value;
};

struct ReturnStmt {
    ExprPtr value; // may be null for bare `return`
};

struct BreakStmt {};
struct ContinueStmt {};
struct PassStmt {};

struct ElifBranch {
    SourceLoc loc;
    ExprPtr cond;
    std::vector<StmtPtr> body;
};

struct IfStmt {
    ExprPtr cond;
    std::vector<StmtPtr> then_body;
    std::vector<ElifBranch> elif_branches;
    std::vector<StmtPtr> else_body;
};

struct WhileStmt {
    ExprPtr cond;
    std::vector<StmtPtr> body;
};

struct ForStmt {
    std::vector<std::string> var_names;
    ExprPtr iterable; // either range(...) call or list[T] / dict[K, V] / str expression
    std::vector<StmtPtr> body;

    // Filled by TypeChecker:
    TypePtr var_type;
    std::vector<TypePtr> var_types;
    std::vector<std::string> resolved_var_globals;
    bool is_range_loop = false;
    // If is_range_loop, we lower range(stop), range(start, stop), range(start, stop, step)
};

struct ImportStmt {
    std::vector<std::string> module_path;
    std::string alias;
    int resolved_module_id = -1;
};

struct FromImportItem {
    SourceLoc loc;
    std::string name;
    std::string alias;
};

struct FromImportStmt {
    std::vector<std::string> module_path;
    std::vector<FromImportItem> items;
    int resolved_module_id = -1;
};

struct FuncDecl {
    SourceLoc loc;
    std::string name;
    std::vector<std::string> type_params;
    std::vector<std::pair<std::string, std::vector<std::string>>> type_bounds;
    std::vector<Param> params;
    std::optional<TypeAnnot> return_annot;
    std::vector<StmtPtr> body;
    bool is_method = false;
    bool is_struct_method = false;
    bool is_enum_method = false;
    std::string owner_class;
    bool is_export = false;
    std::string export_name;
    CallingConv cc = CallingConv::C;
};

struct ExternFuncDecl {
    SourceLoc loc;
    std::string name;
    std::string link_name; // external C/DLL symbol name (from `as ...` or defaults to `name`)
    std::string library;   // empty = CRT, otherwise DLL/lib path or name
    CallingConv cc = CallingConv::C;
    std::vector<Param> params;
    std::optional<TypeAnnot> return_annot;
};

struct ExternBlockDecl {
    SourceLoc loc;
    std::string library;
    CallingConv cc = CallingConv::C;
    std::vector<ExternFuncDecl> decls;
};

struct FieldDecl {
    SourceLoc loc;
    std::string name;
    std::optional<TypeAnnot> type_annot;
    ExprPtr default_value; // optional
};

struct ClassDecl {
    SourceLoc loc;
    std::string name;
    std::vector<std::string> type_params;
    std::vector<std::pair<std::string, std::vector<std::string>>> type_bounds;
    std::vector<FieldDecl> fields;
    std::vector<FuncDecl> methods;
};

struct StructFieldDecl {
    SourceLoc loc;
    std::string name;
    TypeAnnot type_annot;
    ExprPtr default_value; // optional
};

struct StructDecl {
    SourceLoc loc;
    std::string name;
    std::vector<StructFieldDecl> fields;
};

struct EnumVariantDecl {
    SourceLoc loc;
    std::string name;
    std::vector<TypeAnnot> payload_annots; // empty for unit variants
};

struct EnumDecl {
    SourceLoc loc;
    std::string name;
    std::vector<std::string> type_params;
    std::vector<EnumVariantDecl> variants;
};

struct TypeAliasDecl {
    SourceLoc loc;
    std::string name;
    std::vector<std::string> type_params;
    TypeAnnot target;
};

struct ImplDecl {
    SourceLoc loc;
    std::string target_name;
    std::vector<std::string> type_params;
    std::vector<FuncDecl> methods;
};

struct MatchArm {
    SourceLoc loc;
    MatchPattern pattern;
    std::vector<MatchPattern> alt_patterns; // OR-patterns: `case p1 | p2 | p3`
    ExprPtr guard; // optional `if <cond>` guard
    std::vector<StmtPtr> body;
};

struct MatchStmt {
    ExprPtr subject;
    std::vector<MatchArm> arms;
};

struct RaiseStmt {
    ExprPtr expr;
};

struct TryStmt {
    std::vector<StmtPtr> try_body;
    std::string catch_var;
    std::vector<StmtPtr> catch_body;
    // Filled by TypeChecker:
    std::string resolved_catch_local;
};

struct TraitMethodSig {
    SourceLoc loc;
    std::string name;
    std::vector<Param> params;
    std::optional<TypeAnnot> return_annot;
};

struct TraitDecl {
    std::string name;
    std::vector<TraitMethodSig> methods;
};

struct GlobalStmt {
    std::vector<std::string> names;
};

struct DeferStmt {
    StmtPtr stmt;
};

struct WithStmt {
    ExprPtr expr;
    std::string var_name;
    std::vector<StmtPtr> body;
    // Filled by TypeChecker:
    TypePtr var_type;
    StmtPtr close_stmt;
};

struct Stmt {
    SourceLoc loc;
    std::variant<
        ExprStmt,
        AssignStmt,
        UnpackAssignStmt,
        ReturnStmt,
        BreakStmt,
        ContinueStmt,
        PassStmt,
        IfStmt,
        WhileStmt,
        ForStmt,
        FuncDecl,
        ExternFuncDecl,
        ExternBlockDecl,
        ClassDecl,
        StructDecl,
        EnumDecl,
        TypeAliasDecl,
        ImplDecl,
        MatchStmt,
        RaiseStmt,
        TryStmt,
        GlobalStmt,
        DeferStmt,
        WithStmt,
        TraitDecl,
        ImportStmt,
        FromImportStmt
    > node;

    template <typename T>
    Stmt(SourceLoc l, T&& n) : loc(std::move(l)), node(std::forward<T>(n)) {}
};

struct Program {
    std::vector<StmtPtr> statements;
};

} // namespace newpy
