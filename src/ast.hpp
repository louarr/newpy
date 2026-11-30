#pragma once

#include "common.hpp"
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
    std::string name;                        // "int", "float", "bool", "str", "void", "list", or class name
    std::vector<TypeAnnot> type_args;        // e.g. list[int] -> type_args = {int}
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
struct NoneLitExpr {};

struct VarExpr {
    std::string name;
    std::string resolved_global_symbol; // e.g. "@np_glob_x" or "@np_glob_m0_PI" when referencing a global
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

struct FStringExpr {
    std::vector<ExprPtr> parts;
};

enum class UnaryOp { Neg, Pos, Not };
struct UnaryExpr {
    UnaryOp op;
    ExprPtr operand;
};

enum class BinOp {
    Add, Sub, Mul, Div, FloorDiv, Mod, Pow,
    Eq, Neq, Lt, Le, Gt, Ge,
    In, NotIn,
    And, Or
};

struct BinaryExpr {
    BinOp op;
    ExprPtr lhs;
    ExprPtr rhs;
    std::string dunder_symbol; // set when + dispatches to __add__
};

struct CallExpr {
    ExprPtr callee;
    std::vector<ExprPtr> args;
    // Filled in by typechecker for codegen:
    std::string resolved_callee_symbol;   // mangled LLVM symbol name or builtin tag
    bool is_builtin = false;
    bool is_constructor = false;
    bool is_method_call = false;          // callee is MemberExpr; receiver is object
    std::string builtin_name;
    std::string class_name;
    std::string init_symbol;              // set when constructor invokes __init__
};

struct IndexExpr {
    ExprPtr object;
    ExprPtr index;
    int resolved_tuple_index = -1;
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
    // Filled in by typechecker:
    int field_index = -1;
    std::string resolved_global_symbol; // set when mod.GLOBAL reads an imported module's global
};

struct Expr {
    SourceLoc loc;
    std::variant<
        IntLitExpr,
        FloatLitExpr,
        BoolLitExpr,
        StringLitExpr,
        NoneLitExpr,
        VarExpr,
        ListLitExpr,
        TupleLitExpr,
        DictLitExpr,
        FStringExpr,
        UnaryExpr,
        BinaryExpr,
        CallExpr,
        IndexExpr,
        SliceExpr,
        MemberExpr
    > node;

    // Inferred static type (filled by TypeChecker)
    TypePtr inferred_type;

    template <typename T>
    Expr(SourceLoc l, T&& n) : loc(std::move(l)), node(std::forward<T>(n)) {}
};

// =========================================================================
// Statements
// =========================================================================

struct Stmt;
using StmtPtr = std::unique_ptr<Stmt>;

struct ExprStmt {
    ExprPtr expr;
};

struct AssignStmt {
    ExprPtr target; // VarExpr, IndexExpr, or MemberExpr
    std::optional<TypeAnnot> type_annot; // only valid when target is VarExpr
    std::optional<BinOp> aug_op;         // for +=, -=, *=, /=, %=
    ExprPtr value;
    // Filled by TypeChecker:
    bool is_new_var = false;
    TypePtr var_type;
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

struct Param {
    SourceLoc loc;
    std::string name;
    std::optional<TypeAnnot> type_annot;
};

struct FuncDecl {
    SourceLoc loc;
    std::string name;
    std::vector<Param> params;
    std::optional<TypeAnnot> return_annot;
    std::vector<StmtPtr> body;
    bool is_method = false;
    std::string owner_class;
};

struct ExternFuncDecl {
    SourceLoc loc;
    std::string name;
    std::vector<Param> params;
    std::optional<TypeAnnot> return_annot;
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
    std::vector<FieldDecl> fields;
    std::vector<FuncDecl> methods;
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
        ClassDecl,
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
