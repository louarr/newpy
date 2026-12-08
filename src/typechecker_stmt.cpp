#include "typechecker.hpp"
#include "parser.hpp"
#include <algorithm>
#include <sstream>

namespace newpy {

void TypeChecker::check_stmts(
    std::vector<StmtPtr>& stmts,
    Scope& scope,
    TypePtr expected_ret,
    bool in_loop,
    bool& saw_return
) {
    for (auto& s : stmts) {
        try {
            check_stmt(*s, scope, expected_ret, in_loop, saw_return);
        } catch (const CompileError& e) {
            errors_.push_back(e);
            if (errors_.size() >= 20) {
                throw CompileErrorList(errors_);
            }
        }
    }
}

void TypeChecker::check_stmt(
    Stmt& stmt,
    Scope& scope,
    TypePtr expected_ret,
    bool in_loop,
    bool& saw_return
) {
    std::visit([&](auto& n) {
        using T = std::decay_t<decltype(n)>;

        if constexpr (std::is_same_v<T, ExprStmt>) {
            check_expr(*n.expr, scope);
        } else if constexpr (std::is_same_v<T, AssignStmt>) {
            if (auto* var = std::get_if<VarExpr>(&n.target->node)) {
                if (n.aug_op.has_value()) {
                    VarLookupResult cur_res = lookup_var_recursive(var->name, scope);
                    if (!cur_res.type) {
                        throw CompileError(stmt.loc, "cannot use augmented assignment on undefined variable '" + var->name + "'");
                    }
                    if (cur_res.is_captured) {
                        throw CompileError(stmt.loc, "cannot mutate captured variable '" + var->name + "' inside closure");
                    }
                    if (scope.const_vars.count(var->name) ||
                        (!cur_res.global_sym.empty() && mod_states_[cur_mod_].global_scope.const_vars.count(var->name))) {
                        throw CompileError(stmt.loc, "cannot mutate const variable '" + var->name + "'");
                    }
                    TypePtr cur_ty = cur_res.type;
                    var->resolved_global_symbol = cur_res.global_sym;
                    TypePtr rhs_ty = check_expr(*n.value, scope);
                    if (*n.aug_op == BinOp::Add && cur_ty->kind == TypeKind::Str && rhs_ty->kind == TypeKind::Str) {
                        // ok
                    } else if (TypeEngine::is_numeric(cur_ty) && TypeEngine::is_numeric(rhs_ty)) {
                        if (*n.aug_op == BinOp::Div) {
                            if (cur_ty->kind != TypeKind::Float) {
                                throw CompileError(stmt.loc, "cannot use '/=' on 'int' variable '" + var->name + "' (division produces 'float')");
                            }
                        } else if (cur_ty->kind == TypeKind::Int && rhs_ty->kind == TypeKind::Float) {
                            throw CompileError(stmt.loc, "cannot assign 'float' result to 'int' variable '" + var->name + "'");
                        }
                    } else {
                        throw CompileError(stmt.loc, "invalid augmented assignment between '" +
                            te_.to_string(cur_ty) + "' and '" + te_.to_string(rhs_ty) + "'");
                    }
                    n.target->inferred_type = cur_ty;
                    n.var_type = cur_ty;
                    n.is_new_var = false;
                    return;
                }

                if (scope.var_aliases.count(var->name)) {
                    throw CompileError(stmt.loc, "cannot reassign pattern binding variable '" + var->name + "'");
                }
                if (scope.captured_vars.count(var->name)) {
                    throw CompileError(stmt.loc, "cannot reassign captured variable '" + var->name + "' inside closure");
                }

                if (!scope.is_global && scope.declared_globals.count(var->name)) {
                    auto& gvars = mod_states_[cur_mod_].global_scope.vars;
                    auto git = gvars.find(var->name);
                    if (git == gvars.end()) {
                        throw CompileError(stmt.loc, "global variable '" + var->name + "' is not defined at module scope");
                    }
                    if (mod_states_[cur_mod_].global_scope.const_vars.count(var->name)) {
                        throw CompileError(stmt.loc, "cannot reassign const variable '" + var->name + "'");
                    }
                    scope.narrowed_vars.erase(var->name);
                    TypePtr expected_rhs = te_.resolve(git->second);
                    if (n.type_annot.has_value()) {
                        te_.unify(git->second, resolve_annot(*n.type_annot), stmt.loc, "re-annotation of global '" + var->name + "'");
                    }
                    TypePtr rhs_ty = check_expr_with_expected(*n.value, scope, expected_rhs);
                    if (rhs_ty->kind == TypeKind::Void) {
                        throw CompileError(stmt.loc, "cannot assign 'void' expression to global '" + var->name + "'");
                    }
                    unify_or_lift(git->second, *n.value, "assignment to global '" + var->name + "'");
                    TypePtr resolved = te_.resolve(git->second);
                    var->resolved_global_symbol = "@np_glob_" + mod_states_[cur_mod_].sym_prefix + var->name;
                    n.target->inferred_type = resolved;
                    n.var_type = resolved;
                    n.is_new_var = false;
                    return;
                }

                auto it = scope.vars.find(var->name);
                TypePtr expected_rhs = nullptr;
                if (n.type_annot.has_value()) {
                    expected_rhs = resolve_annot(*n.type_annot);
                } else if (it != scope.vars.end()) {
                    expected_rhs = te_.resolve(it->second);
                }

                TypePtr rhs_ty = check_expr_with_expected(*n.value, scope, expected_rhs);
                if (rhs_ty->kind == TypeKind::Void) {
                    throw CompileError(stmt.loc, "cannot assign 'void' expression to variable '" + var->name + "'");
                }

                if (it == scope.vars.end()) {
                    TypePtr var_ty = rhs_ty;
                    if (n.type_annot.has_value()) {
                        TypePtr annot_ty = expected_rhs;
                        unify_or_lift(annot_ty, *n.value, "initializing '" + var->name + "'");
                        var_ty = te_.resolve(annot_ty);
                    }
                    scope.vars[var->name] = var_ty;
                    scope.var_order.push_back(var->name);
                    scope.var_locs[var->name] = stmt.loc;
                    if (n.is_const) {
                        scope.const_vars.insert(var->name);
                    }
                    if (scope.is_global) {
                        var->resolved_global_symbol = "@np_glob_" + mod_states_[cur_mod_].sym_prefix + var->name;
                    }
                    n.target->inferred_type = var_ty;
                    n.var_type = var_ty;
                    n.is_new_var = true;
                } else {
                    if (scope.const_vars.count(var->name)) {
                        throw CompileError(stmt.loc, "cannot reassign const variable '" + var->name + "'");
                    }
                    if (n.is_const) {
                        throw CompileError(stmt.loc, "cannot redeclare '" + var->name + "' as 'const'");
                    }
                    scope.narrowed_vars.erase(var->name);
                    if (n.type_annot.has_value()) {
                        te_.unify(it->second, expected_rhs, stmt.loc, "re-annotation of '" + var->name + "'");
                    }
                    unify_or_lift(it->second, *n.value, "assignment to '" + var->name + "'");
                    TypePtr resolved = te_.resolve(it->second);
                    if (scope.is_global) {
                        var->resolved_global_symbol = "@np_glob_" + mod_states_[cur_mod_].sym_prefix + var->name;
                    }
                    n.target->inferred_type = resolved;
                    n.var_type = resolved;
                    n.is_new_var = false;
                }
            } else if (auto* idx = std::get_if<IndexExpr>(&n.target->node)) {
                if (n.type_annot.has_value()) {
                    throw CompileError(stmt.loc, "type annotations are only allowed on variable assignments");
                }
                TypePtr obj_ty = te_.resolve(check_expr(*idx->object, scope));
                TypePtr idx_ty = te_.resolve(check_expr(*idx->index, scope));
                if (obj_ty->kind == TypeKind::List) {
                    te_.unify(te_.t_int(), idx_ty, idx->index->loc, "list index");
                    TypePtr elem_ty = te_.resolve(obj_ty->elem);
                    TypePtr rhs_ty = te_.resolve(check_expr(*n.value, scope));
                    if (n.aug_op.has_value()) {
                        if (elem_ty->kind == TypeKind::TypeVar) {
                            if (*n.aug_op == BinOp::Add && rhs_ty->kind == TypeKind::Str) {
                                te_.unify(elem_ty, te_.t_str(), stmt.loc, "list element assignment");
                            } else if (TypeEngine::is_numeric(rhs_ty)) {
                                TypePtr target_ty = (*n.aug_op == BinOp::Div) ? te_.t_float() : rhs_ty;
                                te_.unify(elem_ty, target_ty, stmt.loc, "list element assignment");
                            }
                            elem_ty = te_.resolve(elem_ty);
                        }
                        if (*n.aug_op == BinOp::Add && elem_ty->kind == TypeKind::Str && rhs_ty->kind == TypeKind::Str) {
                            // ok
                        } else if (TypeEngine::is_numeric(elem_ty) && TypeEngine::is_numeric(rhs_ty)) {
                            if (*n.aug_op == BinOp::Div && elem_ty->kind != TypeKind::Float) {
                                throw CompileError(stmt.loc, "cannot use '/=' on 'list[int]'");
                            }
                            if (elem_ty->kind == TypeKind::Int && rhs_ty->kind == TypeKind::Float) {
                                throw CompileError(stmt.loc, "cannot store 'float' into 'list[int]'");
                            }
                        } else {
                            throw CompileError(stmt.loc, "invalid augmented assignment on list element");
                        }
                    } else {
                        unify_or_lift(elem_ty, *n.value, "list element assignment");
                    }
                    n.target->inferred_type = te_.resolve(elem_ty);
                    n.var_type = n.target->inferred_type;
                } else if (obj_ty->kind == TypeKind::Dict) {
                    te_.unify(obj_ty->key_type, idx_ty, idx->index->loc, "dict key");
                    validate_dict_key_type(obj_ty->key_type, idx->index->loc);
                    TypePtr val_ty = te_.resolve(obj_ty->val_type);
                    TypePtr rhs_ty = te_.resolve(check_expr(*n.value, scope));
                    if (n.aug_op.has_value()) {
                        if (val_ty->kind == TypeKind::TypeVar) {
                            if (*n.aug_op == BinOp::Add && rhs_ty->kind == TypeKind::Str) {
                                te_.unify(val_ty, te_.t_str(), stmt.loc, "dict value assignment");
                            } else if (TypeEngine::is_numeric(rhs_ty)) {
                                TypePtr target_ty = (*n.aug_op == BinOp::Div) ? te_.t_float() : rhs_ty;
                                te_.unify(val_ty, target_ty, stmt.loc, "dict value assignment");
                            }
                            val_ty = te_.resolve(val_ty);
                        }
                        if (*n.aug_op == BinOp::Add && val_ty->kind == TypeKind::Str && rhs_ty->kind == TypeKind::Str) {
                            // ok
                        } else if (TypeEngine::is_numeric(val_ty) && TypeEngine::is_numeric(rhs_ty)) {
                            if (*n.aug_op == BinOp::Div) {
                                if (val_ty->kind != TypeKind::Float) {
                                    throw CompileError(stmt.loc, "cannot use '/=' on 'int' dict value");
                                }
                            } else if (val_ty->kind == TypeKind::Int && rhs_ty->kind == TypeKind::Float) {
                                throw CompileError(stmt.loc, "cannot assign 'float' result to 'int' dict value");
                            }
                        } else {
                            throw CompileError(stmt.loc, "invalid augmented assignment on dict value");
                        }
                    } else {
                        unify_or_lift(val_ty, *n.value, "dict value assignment");
                    }
                    n.target->inferred_type = te_.resolve(val_ty);
                    n.var_type = n.target->inferred_type;
                } else if (obj_ty->kind == TypeKind::Bytes) {
                    te_.unify(te_.t_int(), idx_ty, idx->index->loc, "bytes index");
                    TypePtr rhs_ty = te_.resolve(check_expr(*n.value, scope));
                    te_.unify(te_.t_int(), rhs_ty, n.value->loc, "bytes element assignment");
                    if (n.aug_op.has_value() && *n.aug_op == BinOp::Div) {
                        throw CompileError(stmt.loc, "cannot use '/=' on 'bytes' element");
                    }
                    n.target->inferred_type = te_.t_int();
                    n.var_type = te_.t_int();
                } else if (obj_ty->kind == TypeKind::FixedArray) {
                    te_.unify(te_.t_int(), idx_ty, idx->index->loc, "fixed array index");
                    TypePtr elem_ty = te_.resolve(obj_ty->elem);
                    TypePtr rhs_ty = te_.resolve(check_expr_with_expected(*n.value, scope, n.aug_op.has_value() ? nullptr : elem_ty));
                    if (n.aug_op.has_value()) {
                        if (!TypeEngine::is_numeric(elem_ty) || !TypeEngine::is_numeric(rhs_ty)) {
                            throw CompileError(stmt.loc, "invalid augmented assignment on fixed array element");
                        }
                        if (elem_ty->kind == TypeKind::Int && (rhs_ty->kind == TypeKind::Float || *n.aug_op == BinOp::Div)) {
                            throw CompileError(stmt.loc, "cannot store 'float' into integer fixed array");
                        }
                    } else {
                        te_.unify(elem_ty, rhs_ty, n.value->loc, "fixed array element assignment");
                    }
                    n.target->inferred_type = elem_ty;
                    n.var_type = elem_ty;
                } else if (obj_ty->kind == TypeKind::Class &&
                           idx_ty->kind == TypeKind::Tuple && idx_ty->tuple_elems.size() == 2 &&
                           class_methods_[obj_ty->class_name].count("__setitem2__")) {
                    const FuncDecl* s2 = class_methods_[obj_ty->class_name].at("__setitem2__");
                    TypePtr k0 = te_.resolve(idx_ty->tuple_elems[0]);
                    TypePtr k1 = te_.resolve(idx_ty->tuple_elems[1]);
                    TypePtr rhs_ty = te_.resolve(check_expr(*n.value, scope));
                    if (n.aug_op.has_value()) {
                        if (!class_methods_[obj_ty->class_name].count("__getitem2__")) {
                            throw CompileError(stmt.loc, "augmented 2D index assignment requires both '__getitem2__' and '__setitem2__'");
                        }
                        const FuncDecl* g2 = class_methods_[obj_ty->class_name].at("__getitem2__");
                        FuncSig gsig = instantiate_function(*g2, class_owner_mod_[obj_ty->class_name], {obj_ty, k0, k1}, stmt.loc);
                        TypePtr elem_ty = te_.resolve(gsig.return_type);
                        if (!TypeEngine::is_numeric(elem_ty) || !TypeEngine::is_numeric(rhs_ty)) {
                            throw CompileError(stmt.loc, "invalid augmented assignment on 2D indexed element");
                        }
                        FuncSig ssig = instantiate_function(*s2, class_owner_mod_[obj_ty->class_name], {obj_ty, k0, k1, elem_ty}, stmt.loc);
                        n.getitem_symbol = gsig.symbol;
                        n.setitem_symbol = ssig.symbol;
                        n.setitem_unpack2 = true;
                        n.target->inferred_type = elem_ty;
                        n.var_type = elem_ty;
                    } else {
                        FuncSig ssig = instantiate_function(*s2, class_owner_mod_[obj_ty->class_name], {obj_ty, k0, k1, rhs_ty}, stmt.loc);
                        n.setitem_symbol = ssig.symbol;
                        n.setitem_unpack2 = true;
                        n.target->inferred_type = rhs_ty;
                        n.var_type = rhs_ty;
                    }
                } else if (obj_ty->kind == TypeKind::Class && class_methods_[obj_ty->class_name].count("__setitem__")) {
                    const FuncDecl* sdecl = class_methods_[obj_ty->class_name].at("__setitem__");
                    TypePtr rhs_ty = te_.resolve(check_expr(*n.value, scope));
                    if (n.aug_op.has_value()) {
                        if (!class_methods_[obj_ty->class_name].count("__getitem__")) {
                            throw CompileError(stmt.loc, "augmented index assignment requires both '__getitem__' and '__setitem__'");
                        }
                        const FuncDecl* gdecl = class_methods_[obj_ty->class_name].at("__getitem__");
                        FuncSig gsig = instantiate_function(*gdecl, class_owner_mod_[obj_ty->class_name], {obj_ty, idx_ty}, stmt.loc);
                        TypePtr elem_ty = te_.resolve(gsig.return_type);
                        if (*n.aug_op == BinOp::Add && elem_ty->kind == TypeKind::Str && rhs_ty->kind == TypeKind::Str) {
                            // ok
                        } else if (TypeEngine::is_numeric(elem_ty) && TypeEngine::is_numeric(rhs_ty)) {
                            if (*n.aug_op == BinOp::Div && elem_ty->kind != TypeKind::Float) {
                                throw CompileError(stmt.loc, "cannot use '/=' on integer indexed element");
                            }
                            if (elem_ty->kind == TypeKind::Int && rhs_ty->kind == TypeKind::Float) {
                                throw CompileError(stmt.loc, "cannot store 'float' into integer indexed element");
                            }
                        } else {
                            throw CompileError(stmt.loc, "invalid augmented assignment on indexed element");
                        }
                        FuncSig ssig = instantiate_function(*sdecl, class_owner_mod_[obj_ty->class_name], {obj_ty, idx_ty, elem_ty}, stmt.loc);
                        n.getitem_symbol = gsig.symbol;
                        n.setitem_symbol = ssig.symbol;
                        n.target->inferred_type = elem_ty;
                        n.var_type = elem_ty;
                    } else {
                        FuncSig ssig = instantiate_function(*sdecl, class_owner_mod_[obj_ty->class_name], {obj_ty, idx_ty, rhs_ty}, stmt.loc);
                        n.setitem_symbol = ssig.symbol;
                        n.target->inferred_type = rhs_ty;
                        n.var_type = rhs_ty;
                    }
                } else {
                    throw CompileError(stmt.loc, "index assignment requires a list, dict, bytes, fixed array, or class with '__setitem__', got '" + te_.to_string(obj_ty) + "'");
                }
            } else if (auto* mem = std::get_if<MemberExpr>(&n.target->node)) {
                if (n.type_annot.has_value()) {
                    throw CompileError(stmt.loc, "type annotations are only allowed on variable assignments");
                }
                TypePtr obj_ty = te_.resolve(check_expr(*mem->object, scope));
                if (obj_ty->kind == TypeKind::Struct) {
                    const TypedStruct& tst = typed_structs_.at(obj_ty->struct_name);
                    int fidx = -1;
                    for (size_t i = 0; i < tst.fields.size(); ++i) {
                        if (tst.fields[i].name == mem->member) {
                            fidx = static_cast<int>(i);
                            break;
                        }
                    }
                    if (fidx < 0) {
                        throw CompileError(stmt.loc, "struct '" + tst.display_name + "' has no field '" + mem->member + "'");
                    }
                    mem->field_index = fidx;
                    const TypedStructField& sf = tst.fields[fidx];
                    TypePtr field_ty = sf.type;
                    TypePtr rhs_ty = te_.resolve(check_expr_with_expected(*n.value, scope, n.aug_op.has_value() ? nullptr : field_ty));
                    if (n.aug_op.has_value()) {
                        if (field_ty->kind == TypeKind::Struct || field_ty->kind == TypeKind::FixedArray ||
                            !TypeEngine::is_numeric(field_ty) || !TypeEngine::is_numeric(rhs_ty)) {
                            throw CompileError(stmt.loc, "invalid augmented assignment on struct field '" + mem->member + "'");
                        }
                        if (field_ty->kind == TypeKind::Int && (rhs_ty->kind == TypeKind::Float || *n.aug_op == BinOp::Div)) {
                            throw CompileError(stmt.loc, "cannot assign 'float' to integer struct field '" + mem->member + "'");
                        }
                    } else if (sf.array_size > 0 && (sf.ffi_kind == FfiType::U8 || sf.ffi_kind == FfiType::I8) &&
                               rhs_ty->kind == TypeKind::Bytes) {
                        // Allowed: copy bytes into fixed u8/i8 buffer field
                    } else if (field_ty->kind == TypeKind::FixedArray) {
                        throw CompileError(stmt.loc, "cannot assign fixed array field '" + mem->member + "' directly; index elements with '[i]'");
                    } else {
                        te_.unify(field_ty, rhs_ty, n.value->loc, "struct field assignment '" + mem->member + "'");
                    }
                    n.target->inferred_type = field_ty;
                    n.var_type = field_ty;
                } else {
                    if (obj_ty->kind != TypeKind::Class) {
                        throw CompileError(stmt.loc, "cannot assign field '" + mem->member + "' on non-class type '" + te_.to_string(obj_ty) + "'");
                    }
                    const TypedClass& tcls = typed_classes_.at(obj_ty->class_name);
                    int fidx = -1;
                    for (size_t i = 0; i < tcls.fields.size(); ++i) {
                        if (tcls.fields[i].name == mem->member) {
                            fidx = static_cast<int>(i);
                            break;
                        }
                    }
                    if (fidx < 0) {
                        throw CompileError(stmt.loc, "class '" + tcls.display_name + "' has no field '" + mem->member + "'");
                    }
                    mem->field_index = fidx;
                    TypePtr field_ty = tcls.fields[fidx].type;
                    TypePtr rhs_ty = te_.resolve(check_expr_with_expected(*n.value, scope, n.aug_op.has_value() ? nullptr : field_ty));
                    if (n.aug_op.has_value()) {
                        if (!TypeEngine::is_numeric(field_ty) || !TypeEngine::is_numeric(rhs_ty)) {
                            throw CompileError(stmt.loc, "invalid augmented assignment on field '" + mem->member + "'");
                        }
                        if (field_ty->kind == TypeKind::Int && (rhs_ty->kind == TypeKind::Float || *n.aug_op == BinOp::Div)) {
                            throw CompileError(stmt.loc, "cannot assign 'float' to 'int' field '" + mem->member + "'");
                        }
                    } else {
                        unify_or_lift(field_ty, *n.value, "field assignment '" + mem->member + "'");
                    }
                    n.target->inferred_type = field_ty;
                    n.var_type = field_ty;
                }
            } else {
                throw CompileError(stmt.loc, "invalid assignment target");
            }
        } else if constexpr (std::is_same_v<T, UnpackAssignStmt>) {
            TypePtr rhs_ty = te_.resolve(check_expr(*n.value, scope));
            if (rhs_ty->kind != TypeKind::Tuple) {
                throw CompileError(stmt.loc, "cannot unpack non-tuple type '" + te_.to_string(rhs_ty) + "'");
            }
            if (rhs_ty->tuple_elems.size() != n.targets.size()) {
                throw CompileError(stmt.loc, "cannot unpack tuple of size " +
                    std::to_string(rhs_ty->tuple_elems.size()) + " into " +
                    std::to_string(n.targets.size()) + " target(s)");
            }
            for (size_t i = 0; i < n.targets.size(); ++i) {
                bind_assign_target(*n.targets[i], te_.resolve(rhs_ty->tuple_elems[i]), n.targets[i]->loc, scope);
            }
        } else if constexpr (std::is_same_v<T, ReturnStmt>) {
            if (!expected_ret) {
                throw CompileError(stmt.loc, "'return' statement outside of a function");
            }
            saw_return = true;
            if (n.value) {
                check_expr_with_expected(*n.value, scope, expected_ret);
                unify_or_lift(expected_ret, *n.value, "return value");
            } else {
                te_.unify(expected_ret, te_.t_void(), stmt.loc, "bare return");
            }
        } else if constexpr (std::is_same_v<T, BreakStmt>) {
            if (!in_loop) throw CompileError(stmt.loc, "'break' outside of loop");
        } else if constexpr (std::is_same_v<T, ContinueStmt>) {
            if (!in_loop) throw CompileError(stmt.loc, "'continue' outside of loop");
        } else if constexpr (std::is_same_v<T, PassStmt>) {
            // no-op
        } else if constexpr (std::is_same_v<T, IfStmt>) {
            auto base_narrow = scope.narrowed_vars;
            auto surviving = base_narrow;
            std::unordered_map<std::string, TypePtr> negated_non_none;

            auto lookup_opt_elem = [&](const std::string& vname) -> TypePtr {
                auto [vty, _] = lookup_var_with_global(vname, scope);
                if (vty) {
                    vty = te_.resolve(vty);
                    if (vty->kind == TypeKind::Optional) {
                        return te_.resolve(vty->elem);
                    }
                }
                return nullptr;
            };
            auto prune_surviving = [&](const std::vector<StmtPtr>& branch_body) {
                if (definitely_returns(branch_body)) return;
                for (auto it = surviving.begin(); it != surviving.end(); ) {
                    if (!scope.narrowed_vars.count(it->first)) it = surviving.erase(it);
                    else ++it;
                }
            };

            TypePtr cty = check_expr(*n.cond, scope);
            te_.unify(te_.t_bool(), cty, n.cond->loc, "'if' condition must be 'bool'");

            auto first_chk = extract_null_check(*n.cond);
            scope.narrowed_vars = base_narrow;
            if (!first_chk.first.empty()) {
                if (first_chk.second) {
                    if (TypePtr inner = lookup_opt_elem(first_chk.first)) {
                        scope.narrowed_vars[first_chk.first] = inner;
                    }
                } else {
                    if (TypePtr inner = lookup_opt_elem(first_chk.first)) {
                        negated_non_none[first_chk.first] = inner;
                    }
                }
            }
            {
                std::vector<std::string> multi_nn;
                extract_all_non_null_checks(*n.cond, multi_nn);
                for (const auto& vname : multi_nn) {
                    if (TypePtr inner = lookup_opt_elem(vname)) {
                        scope.narrowed_vars[vname] = inner;
                    }
                }
            }
            check_stmts(n.then_body, scope, expected_ret, in_loop, saw_return);
            prune_surviving(n.then_body);

            for (auto& br : n.elif_branches) {
                scope.narrowed_vars = base_narrow;
                for (const auto& [vn, vt] : negated_non_none) {
                    scope.narrowed_vars[vn] = vt;
                }
                TypePtr ecty = check_expr(*br.cond, scope);
                te_.unify(te_.t_bool(), ecty, br.cond->loc, "'elif' condition must be 'bool'");
                auto bchk = extract_null_check(*br.cond);
                if (!bchk.first.empty()) {
                    if (bchk.second) {
                        if (TypePtr inner = lookup_opt_elem(bchk.first)) {
                            scope.narrowed_vars[bchk.first] = inner;
                        }
                    } else {
                        if (TypePtr inner = lookup_opt_elem(bchk.first)) {
                            negated_non_none[bchk.first] = inner;
                        }
                    }
                }
                check_stmts(br.body, scope, expected_ret, in_loop, saw_return);
                prune_surviving(br.body);
            }

            if (!n.else_body.empty()) {
                scope.narrowed_vars = base_narrow;
                for (const auto& [vn, vt] : negated_non_none) {
                    scope.narrowed_vars[vn] = vt;
                }
                check_stmts(n.else_body, scope, expected_ret, in_loop, saw_return);
                prune_surviving(n.else_body);
            }

            scope.narrowed_vars = std::move(surviving);
            auto definitely_exits = [&](const std::vector<StmtPtr>& body) -> bool {
                if (definitely_returns(body)) return true;
                for (const auto& st : body) {
                    if (std::holds_alternative<BreakStmt>(st->node) ||
                        std::holds_alternative<ContinueStmt>(st->node)) {
                        return true;
                    }
                }
                return false;
            };
            auto collect_or_nulls = [&](const Expr& root, std::vector<std::string>& out) {
                std::vector<const Expr*> stack;
                stack.push_back(&root);
                while (!stack.empty()) {
                    const Expr* cur = stack.back();
                    stack.pop_back();
                    if (auto* bin = std::get_if<BinaryExpr>(&cur->node)) {
                        if (bin->op == BinOp::Or) {
                            stack.push_back(bin->lhs.get());
                            stack.push_back(bin->rhs.get());
                            continue;
                        }
                    }
                    auto chk = extract_null_check(*cur);
                    if (!chk.first.empty() && !chk.second) {
                        out.push_back(chk.first);
                    }
                }
            };
            if (n.elif_branches.empty() && n.else_body.empty() && definitely_exits(n.then_body)) {
                std::vector<std::string> null_vars;
                collect_or_nulls(*n.cond, null_vars);
                for (const auto& vname : null_vars) {
                    if (TypePtr inner = lookup_opt_elem(vname)) {
                        scope.narrowed_vars[vname] = inner;
                    }
                }
            } else if (n.elif_branches.empty() && !n.else_body.empty() &&
                       !first_chk.first.empty() && first_chk.second && definitely_exits(n.else_body)) {
                if (TypePtr inner = lookup_opt_elem(first_chk.first)) {
                    scope.narrowed_vars[first_chk.first] = inner;
                }
            }
        } else if constexpr (std::is_same_v<T, WhileStmt>) {
            TypePtr cty = check_expr(*n.cond, scope);
            te_.unify(te_.t_bool(), cty, n.cond->loc, "'while' condition must be 'bool'");
            check_stmts(n.body, scope, expected_ret, true, saw_return);
        } else if constexpr (std::is_same_v<T, ForStmt>) {
            bool is_range = false;
            if (auto* call = std::get_if<CallExpr>(&n.iterable->node)) {
                if (auto* v = std::get_if<VarExpr>(&call->callee->node)) {
                    if (v->name == "range") {
                        is_range = true;
                        if (call->args.empty() || call->args.size() > 3) {
                            throw CompileError(n.iterable->loc, "'range()' expects 1, 2, or 3 arguments");
                        }
                        for (auto& arg : call->args) {
                            TypePtr aty = check_expr(*arg, scope);
                            te_.unify(te_.t_int(), aty, arg->loc, "'range()' argument must be 'int'");
                        }
                        n.is_range_loop = true;
                        n.var_type = te_.t_int();
                    }
                }
            }

            if (!is_range) {
                TypePtr iter_ty = te_.resolve(check_expr(*n.iterable, scope));
                if (iter_ty->kind == TypeKind::List) {
                    n.var_type = te_.resolve(iter_ty->elem);
                } else if (iter_ty->kind == TypeKind::Set) {
                    n.var_type = te_.resolve(iter_ty->elem);
                } else if (iter_ty->kind == TypeKind::Dict) {
                    if (n.var_names.size() == 2) {
                        n.var_type = te_.t_tuple({te_.resolve(iter_ty->key_type), te_.resolve(iter_ty->val_type)});
                    } else {
                        n.var_type = te_.resolve(iter_ty->key_type);
                    }
                } else if (iter_ty->kind == TypeKind::Str) {
                    n.var_type = te_.t_str();
                } else if (iter_ty->kind == TypeKind::Bytes) {
                    n.var_type = te_.t_int();
                } else {
                    throw CompileError(n.iterable->loc,
                        "cannot iterate over type '" + te_.to_string(iter_ty) + "' (expected range(...), list[T], dict[K, V], str, or bytes)");
                }
            }

            auto bind_loop_var = [&](const std::string& vname, TypePtr vty) -> TypePtr {
                auto it = scope.vars.find(vname);
                if (it == scope.vars.end()) {
                    scope.vars[vname] = vty;
                    scope.var_order.push_back(vname);
                    scope.var_locs[vname] = stmt.loc;
                    return vty;
                }
                te_.unify(it->second, vty, stmt.loc, "for-loop variable '" + vname + "'");
                return te_.resolve(it->second);
            };

            n.var_types.clear();
            n.resolved_var_globals.clear();
            if (n.var_names.size() == 1) {
                n.var_type = bind_loop_var(n.var_names[0], n.var_type);
                n.var_types.push_back(n.var_type);
                n.resolved_var_globals.push_back(
                    scope.is_global ? ("@np_glob_" + mod_states_[cur_mod_].sym_prefix + n.var_names[0]) : "");
            } else {
                if (n.var_type->kind != TypeKind::Tuple) {
                    throw CompileError(stmt.loc, "cannot unpack non-tuple element type '" +
                        te_.to_string(n.var_type) + "' in 'for' loop");
                }
                if (n.var_type->tuple_elems.size() != n.var_names.size()) {
                    throw CompileError(stmt.loc, "cannot unpack tuple of size " +
                        std::to_string(n.var_type->tuple_elems.size()) + " into " +
                        std::to_string(n.var_names.size()) + " loop variables");
                }
                for (size_t i = 0; i < n.var_names.size(); ++i) {
                    TypePtr resolved = bind_loop_var(n.var_names[i], te_.resolve(n.var_type->tuple_elems[i]));
                    n.var_types.push_back(resolved);
                    n.resolved_var_globals.push_back(
                        scope.is_global ? ("@np_glob_" + mod_states_[cur_mod_].sym_prefix + n.var_names[i]) : "");
                }
            }

            check_stmts(n.body, scope, expected_ret, true, saw_return);
        } else if constexpr (std::is_same_v<T, MatchStmt>) {
            TypePtr subj_ty = te_.resolve(check_expr(*n.subject, scope));
            if (te_.contains_typevar(subj_ty)) {
                throw CompileError(n.subject->loc, "cannot infer concrete type of 'match' subject");
            }
            if (subj_ty->kind == TypeKind::Void) {
                throw CompileError(n.subject->loc, "cannot match on 'void' expression");
            }
            if (subj_ty->kind != TypeKind::Enum && subj_ty->kind != TypeKind::Optional &&
                subj_ty->kind != TypeKind::Int && subj_ty->kind != TypeKind::Bool &&
                subj_ty->kind != TypeKind::Str && subj_ty->kind != TypeKind::Tuple) {
                throw CompileError(n.subject->loc, "'match' does not support type '" + te_.to_string(subj_ty) + "'");
            }

            bool has_catchall = false;
            bool covered_none = false;
            bool covered_some = false;
            bool covered_true = false;
            bool covered_false = false;
            std::vector<bool> covered_tags;
            const TypedEnum* subj_enum = nullptr;
            if (subj_ty->kind == TypeKind::Enum) {
                subj_enum = &typed_enums_.at(subj_ty->enum_name);
                covered_tags.assign(subj_enum->variants.size(), false);
            } else if (subj_ty->kind == TypeKind::Optional && subj_ty->elem->kind == TypeKind::Enum) {
                subj_enum = &typed_enums_.at(subj_ty->elem->enum_name);
                covered_tags.assign(subj_enum->variants.size(), false);
            }

            for (auto& arm : n.arms) {
                if (has_catchall) {
                    warnings_.emplace_back(arm.loc, "unreachable match arm (previous arm already matches all remaining cases)");
                }
                auto saved_aliases = scope.var_aliases;
                auto saved_narrow = scope.narrowed_vars;
                auto make_slot = [&](const std::string& bname, TypePtr bty) -> std::string {
                    std::string slot = "__m" + std::to_string(match_bind_counter_++) + "_" + bname;
                    scope.vars[slot] = bty;
                    scope.var_order.push_back(slot);
                    scope.var_aliases[bname] = {slot, bty};
                    if (scope.is_global) {
                        return "@np_glob_" + mod_states_[cur_mod_].sym_prefix + slot;
                    }
                    return slot;
                };

                bool has_or = !arm.alt_patterns.empty();
                std::vector<MatchPattern*> all_pats;
                all_pats.push_back(&arm.pattern);
                for (auto& ap : arm.alt_patterns) all_pats.push_back(&ap);

                for (MatchPattern* pat_ptr : all_pats) {
                MatchPattern& pat = *pat_ptr;
                if (has_or && pat.kind == PatternKind::BindVar) {
                    throw CompileError(pat.loc, "variable binding '" + (pat.bindings.empty() ? "" : pat.bindings[0]) + "' is not allowed inside an OR-pattern ('|')");
                }
                if (has_or && pat.kind == PatternKind::EnumVariant) {
                    for (const auto& b : pat.bindings) {
                        if (b != "_") {
                            throw CompileError(pat.loc, "named payload binding '" + b + "' is not allowed inside an OR-pattern ('|'); use '_'");
                        }
                    }
                }

                switch (pat.kind) {
                    case PatternKind::Wildcard:
                        has_catchall = true;
                        break;
                    case PatternKind::NoneLit:
                        if (subj_ty->kind != TypeKind::Optional) {
                            throw CompileError(pat.loc, "'case None' can only match an optional type, got '" +
                                te_.to_string(subj_ty) + "'");
                        }
                        if (!has_catchall && !arm.guard && !has_or && covered_none) {
                            warnings_.emplace_back(pat.loc, "unreachable match arm ('case None' already covered)");
                        }
                        if (!arm.guard) covered_none = true;
                        break;
                    case PatternKind::IntLit: {
                        TypePtr base = (subj_ty->kind == TypeKind::Optional) ? te_.resolve(subj_ty->elem) : subj_ty;
                        if (base->kind != TypeKind::Int) {
                            throw CompileError(pat.loc, "integer pattern cannot match type '" + te_.to_string(subj_ty) + "'");
                        }
                        break;
                    }
                    case PatternKind::IntRange: {
                        TypePtr base = (subj_ty->kind == TypeKind::Optional) ? te_.resolve(subj_ty->elem) : subj_ty;
                        if (base->kind != TypeKind::Int) {
                            throw CompileError(pat.loc, "integer range pattern cannot match type '" + te_.to_string(subj_ty) + "'");
                        }
                        if ((pat.range_inclusive && pat.int_val > pat.range_end) ||
                            (!pat.range_inclusive && pat.int_val >= pat.range_end)) {
                            throw CompileError(pat.loc, "empty integer range pattern: start must be <= end (or < end for '..')");
                        }
                        break;
                    }
                    case PatternKind::BoolLit: {
                        TypePtr base = (subj_ty->kind == TypeKind::Optional) ? te_.resolve(subj_ty->elem) : subj_ty;
                        if (base->kind != TypeKind::Bool) {
                            throw CompileError(pat.loc, "boolean pattern cannot match type '" + te_.to_string(subj_ty) + "'");
                        }
                        if (subj_ty->kind == TypeKind::Bool) {
                            if (pat.bool_val) covered_true = true;
                            else covered_false = true;
                        }
                        break;
                    }
                    case PatternKind::StrLit: {
                        TypePtr base = (subj_ty->kind == TypeKind::Optional) ? te_.resolve(subj_ty->elem) : subj_ty;
                        if (base->kind != TypeKind::Str) {
                            throw CompileError(pat.loc, "string pattern cannot match type '" + te_.to_string(subj_ty) + "'");
                        }
                        break;
                    }
                    case PatternKind::BindVar: {
                        const std::string& bname = pat.bindings[0];
                        if (subj_ty->kind == TypeKind::Optional) {
                            if (!arm.guard) covered_some = true;
                            pat.resolved_var_bind_name = make_slot(bname, te_.resolve(subj_ty->elem));
                        } else {
                            if (!arm.guard) has_catchall = true;
                            pat.resolved_var_bind_name = make_slot(bname, subj_ty);
                        }
                        break;
                    }
                    case PatternKind::EnumVariant: {
                        TypePtr base = (subj_ty->kind == TypeKind::Optional) ? te_.resolve(subj_ty->elem) : subj_ty;
                        const auto& cur = mod_states_[cur_mod_];
                        std::string pat_ekey;
                        if (!pat.module_qualifier.empty()) {
                            auto mit = cur.module_aliases.find(pat.module_qualifier);
                            if (mit != cur.module_aliases.end()) cur.used_module_aliases.insert(pat.module_qualifier);
                            if (mit == cur.module_aliases.end()) {
                                throw CompileError(pat.loc, "unknown module '" + pat.module_qualifier + "' in pattern");
                            }
                            const auto& target = mod_states_[mit->second];
                            auto eit = target.enum_keys.find(pat.enum_name);
                            if (eit != target.enum_keys.end()) {
                                pat_ekey = eit->second;
                            } else {
                                pat_ekey = resolve_concrete_enum_alias(mit->second, pat.enum_name, pat.loc);
                            }
                            if (pat_ekey.empty()) {
                                pat_ekey = resolve_generic_enum_match(pat, base);
                            }
                            if (pat_ekey.empty()) {
                                throw CompileError(pat.loc, "module '" + target.name + "' has no enum '" + pat.enum_name + "'");
                            }
                        } else {
                            auto eit = cur.enum_keys.find(pat.enum_name);
                            if (eit != cur.enum_keys.end()) {
                                pat_ekey = eit->second;
                            } else {
                                pat_ekey = resolve_concrete_enum_alias(cur_mod_, pat.enum_name, pat.loc);
                                if (pat_ekey.empty()) {
                                    auto iit = cur.imported_symbols.find(pat.enum_name);
                                    if (iit != cur.imported_symbols.end()) cur.used_imported_symbols.insert(pat.enum_name);
                                    if (iit != cur.imported_symbols.end()) {
                                        const auto& target = mod_states_[iit->second.first];
                                        auto teit = target.enum_keys.find(iit->second.second);
                                        if (teit != target.enum_keys.end()) {
                                            pat_ekey = teit->second;
                                        } else {
                                            pat_ekey = resolve_concrete_enum_alias(iit->second.first, iit->second.second, pat.loc);
                                        }
                                    }
                                }
                            }
                            if (pat_ekey.empty()) {
                                pat_ekey = resolve_generic_enum_match(pat, base);
                            }
                            if (pat_ekey.empty()) {
                                throw CompileError(pat.loc, "unknown enum '" + pat.enum_name + "' in pattern");
                            }
                        }
                        if (base->kind != TypeKind::Enum || base->enum_name != pat_ekey) {
                            throw CompileError(pat.loc, "pattern enum '" + typed_enums_.at(pat_ekey).display_name +
                                "' does not match subject type '" + te_.to_string(subj_ty) + "'");
                        }
                        const TypedEnum& ten = typed_enums_.at(pat_ekey);
                        auto vit = ten.variant_tags.find(pat.variant_name);
                        if (vit == ten.variant_tags.end()) {
                            throw CompileError(pat.loc, "enum '" + ten.display_name + "' has no variant '" + pat.variant_name + "'");
                        }
                        int tag = vit->second;
                        const TypedEnumVariant& tv = ten.variants[tag];
                        if (pat.bindings.size() != tv.payload_types.size()) {
                            throw CompileError(pat.loc, "variant '" + ten.display_name + "." + tv.name + "' has " +
                                std::to_string(tv.payload_types.size()) + " payload field(s), got " +
                                std::to_string(pat.bindings.size()) + " binding(s)");
                        }
                        pat.resolved_tag = tag;
                        pat.resolved_enum_name = pat_ekey;
                        pat.resolved_binding_names.clear();
                        std::vector<std::string> seen_binds;
                        for (size_t i = 0; i < pat.bindings.size(); ++i) {
                            const std::string& bname = pat.bindings[i];
                            if (bname == "_") {
                                pat.resolved_binding_names.push_back("");
                            } else {
                                if (std::find(seen_binds.begin(), seen_binds.end(), bname) != seen_binds.end()) {
                                    throw CompileError(pat.loc, "duplicate binding variable '" + bname + "' in pattern");
                                }
                                seen_binds.push_back(bname);
                                pat.resolved_binding_names.push_back(make_slot(bname, te_.resolve(tv.payload_types[i])));
                            }
                        }
                        if (!has_catchall && !arm.guard && !has_or && covered_tags[static_cast<size_t>(tag)]) {
                            warnings_.emplace_back(pat.loc, "unreachable match arm (variant '" + ten.display_name + "." + tv.name + "' already covered)");
                        }
                        if (!arm.guard) covered_tags[static_cast<size_t>(tag)] = true;
                        break;
                    }
                    case PatternKind::Tuple: {
                        if (subj_ty->kind != TypeKind::Tuple) {
                            throw CompileError(pat.loc, "tuple pattern cannot match non-tuple type '" + te_.to_string(subj_ty) + "'");
                        }
                        if (pat.tuple_elems.size() != subj_ty->tuple_elems.size()) {
                            throw CompileError(pat.loc, "tuple pattern has " + std::to_string(pat.tuple_elems.size()) +
                                " element(s), but subject tuple has " + std::to_string(subj_ty->tuple_elems.size()));
                        }
                        bool all_irrefutable = true;
                        for (size_t ti = 0; ti < pat.tuple_elems.size(); ++ti) {
                            MatchPattern& ep = pat.tuple_elems[ti];
                            TypePtr ety = te_.resolve(subj_ty->tuple_elems[ti]);
                            if (ep.kind == PatternKind::Wildcard) {
                                continue;
                            } else if (ep.kind == PatternKind::BindVar) {
                                if (has_or) {
                                    throw CompileError(ep.loc, "variable binding is not allowed inside an OR-pattern ('|')");
                                }
                                ep.resolved_var_bind_name = make_slot(ep.bindings[0], ety);
                            } else if (ep.kind == PatternKind::IntLit) {
                                all_irrefutable = false;
                                if (ety->kind != TypeKind::Int) throw CompileError(ep.loc, "integer pattern cannot match tuple element of type '" + te_.to_string(ety) + "'");
                            } else if (ep.kind == PatternKind::IntRange) {
                                all_irrefutable = false;
                                if (ety->kind != TypeKind::Int) throw CompileError(ep.loc, "integer range pattern cannot match tuple element of type '" + te_.to_string(ety) + "'");
                            } else if (ep.kind == PatternKind::BoolLit) {
                                all_irrefutable = false;
                                if (ety->kind != TypeKind::Bool) throw CompileError(ep.loc, "boolean pattern cannot match tuple element of type '" + te_.to_string(ety) + "'");
                            } else if (ep.kind == PatternKind::StrLit) {
                                all_irrefutable = false;
                                if (ety->kind != TypeKind::Str) throw CompileError(ep.loc, "string pattern cannot match tuple element of type '" + te_.to_string(ety) + "'");
                            } else if (ep.kind == PatternKind::NoneLit) {
                                all_irrefutable = false;
                                if (ety->kind != TypeKind::Optional) throw CompileError(ep.loc, "'None' pattern cannot match non-optional tuple element of type '" + te_.to_string(ety) + "'");
                            } else {
                                throw CompileError(ep.loc, "nested pattern kind not supported inside tuple pattern");
                            }
                        }
                        if (all_irrefutable && !arm.guard) has_catchall = true;
                        break;
                    }
                }

                }
                if (arm.guard) {
                    TypePtr gty = te_.resolve(check_expr(*arm.guard, scope));
                    te_.unify(te_.t_bool(), gty, arm.guard->loc, "match guard must be 'bool'");
                }
                check_stmts(arm.body, scope, expected_ret, in_loop, saw_return);
                scope.var_aliases = std::move(saved_aliases);
                scope.narrowed_vars = std::move(saved_narrow);
            }

            if (!has_catchall) {
                if (subj_ty->kind == TypeKind::Enum) {
                    std::string missing;
                    for (size_t i = 0; i < covered_tags.size(); ++i) {
                        if (!covered_tags[i]) {
                            if (!missing.empty()) missing += ", ";
                            missing += subj_enum->display_name + "." + subj_enum->variants[i].name;
                        }
                    }
                    if (!missing.empty()) {
                        throw CompileError(stmt.loc, "non-exhaustive match on enum '" + subj_enum->display_name +
                            "'; missing case(s): " + missing);
                    }
                } else if (subj_ty->kind == TypeKind::Optional) {
                    bool all_enum_variants = false;
                    if (subj_ty->elem->kind == TypeKind::Enum && !covered_tags.empty()) {
                        all_enum_variants = true;
                        for (bool c : covered_tags) {
                            if (!c) { all_enum_variants = false; break; }
                        }
                    }
                    if (!covered_none) {
                        throw CompileError(stmt.loc, "non-exhaustive match on optional '" + te_.to_string(subj_ty) +
                            "'; missing 'case None'");
                    }
                    if (!covered_some && !all_enum_variants) {
                        throw CompileError(stmt.loc, "non-exhaustive match on optional '" + te_.to_string(subj_ty) +
                            "'; missing value case or 'case _'");
                    }
                } else if (subj_ty->kind == TypeKind::Bool) {
                    if (!covered_true || !covered_false) {
                        throw CompileError(stmt.loc, "non-exhaustive match on 'bool'; add missing 'True'/'False' case or 'case _'");
                    }
                } else {
                    throw CompileError(stmt.loc, "non-exhaustive match on '" + te_.to_string(subj_ty) + "'; add a wildcard 'case _'");
                }
            }
        } else if constexpr (std::is_same_v<T, RaiseStmt>) {
            if (n.expr) {
                TypePtr ety = te_.resolve(check_expr_with_expected(*n.expr, scope, te_.t_str()));
                te_.unify(te_.t_str(), ety, n.expr->loc, "'raise' message must be 'str'");
            }
        } else if constexpr (std::is_same_v<T, TryStmt>) {
            auto saved_narrow = scope.narrowed_vars;
            bool try_ret = false;
            check_stmts(n.try_body, scope, expected_ret, in_loop, try_ret);

            scope.narrowed_vars = saved_narrow;
            auto saved_aliases = scope.var_aliases;
            if (!n.catch_var.empty()) {
                std::string slot = "__catch_" + std::to_string(match_bind_counter_++);
                scope.vars[slot] = te_.t_str();
                scope.var_order.push_back(slot);
                scope.var_aliases[n.catch_var] = {slot, te_.t_str()};
                n.resolved_catch_local = scope.is_global
                    ? ("@np_glob_" + mod_states_[cur_mod_].sym_prefix + slot)
                    : slot;
            }
            bool catch_ret = false;
            check_stmts(n.catch_body, scope, expected_ret, in_loop, catch_ret);
            scope.var_aliases = std::move(saved_aliases);
            scope.narrowed_vars = std::move(saved_narrow);

            if (try_ret && catch_ret) {
                saw_return = true;
            }
        } else if constexpr (std::is_same_v<T, TraitDecl>) {
            // Registered in collect_top_level_decls; compile-time only
        } else if constexpr (std::is_same_v<T, GlobalStmt>) {
            if (!scope.is_global) {
                const auto& gvars = mod_states_[cur_mod_].global_scope.vars;
                for (const auto& gname : n.names) {
                    if (!gvars.count(gname)) {
                        throw CompileError(stmt.loc, "global variable '" + gname + "' is not defined at module scope");
                    }
                    scope.declared_globals.insert(gname);
                }
            }
        } else if constexpr (std::is_same_v<T, DeferStmt>) {
            bool dummy_ret = false;
            check_stmt(*n.stmt, scope, expected_ret, in_loop, dummy_ret);
        } else if constexpr (std::is_same_v<T, WithStmt>) {
            TypePtr ety = te_.resolve(check_expr(*n.expr, scope));
            if (ety->kind == TypeKind::Void) {
                throw CompileError(stmt.loc, "'with' expression cannot be 'void'");
            }
            auto it = scope.vars.find(n.var_name);
            if (it == scope.vars.end()) {
                scope.vars[n.var_name] = ety;
                scope.var_order.push_back(n.var_name);
                scope.var_locs[n.var_name] = stmt.loc;
            } else {
                te_.unify(it->second, ety, stmt.loc, "'with' binding '" + n.var_name + "'");
            }
            n.var_type = te_.resolve(ety);

            // Synthesize cleanup call: var.__exit__() if defined, else var.close()
            std::string cleanup_method = "close";
            if (n.var_type->kind == TypeKind::Class) {
                auto cit = class_methods_.find(n.var_type->class_name);
                if (cit != class_methods_.end() && cit->second.count("__exit__")) {
                    cleanup_method = "__exit__";
                }
            }
            VarExpr ve;
            ve.name = n.var_name;
            auto obj_expr = std::make_unique<Expr>(stmt.loc, std::move(ve));
            MemberExpr me;
            me.object = std::move(obj_expr);
            me.member = cleanup_method;
            auto mem_expr = std::make_unique<Expr>(stmt.loc, std::move(me));
            CallExpr ce;
            ce.callee = std::move(mem_expr);
            auto call_expr = std::make_unique<Expr>(stmt.loc, std::move(ce));
            ExprStmt es;
            es.expr = std::move(call_expr);
            n.close_stmt = std::make_unique<Stmt>(stmt.loc, std::move(es));
            bool close_ret = false;
            check_stmt(*n.close_stmt, scope, expected_ret, in_loop, close_ret);

            check_stmts(n.body, scope, expected_ret, in_loop, saw_return);
        } else {
            throw CompileError(stmt.loc, "nested function/class/enum/import declarations are not supported");
        }
    }, stmt.node);
}

void TypeChecker::bind_assign_target(Expr& target, TypePtr rhs_ty, const SourceLoc& loc, Scope& scope) {
    if (auto* var = std::get_if<VarExpr>(&target.node)) {
        if (scope.const_vars.count(var->name)) {
            throw CompileError(loc, "cannot reassign const variable '" + var->name + "'");
        }
        scope.narrowed_vars.erase(var->name);
        auto it = scope.vars.find(var->name);
        if (it == scope.vars.end()) {
            scope.vars[var->name] = rhs_ty;
            scope.var_order.push_back(var->name);
            scope.var_locs[var->name] = loc;
            target.inferred_type = rhs_ty;
        } else {
            te_.unify(it->second, rhs_ty, loc, "unpacking assignment to '" + var->name + "'");
            target.inferred_type = te_.resolve(it->second);
        }
        if (scope.is_global) {
            var->resolved_global_symbol = "@np_glob_" + mod_states_[cur_mod_].sym_prefix + var->name;
        }
        return;
    }
    if (auto* idx = std::get_if<IndexExpr>(&target.node)) {
        TypePtr obj_ty = te_.resolve(check_expr(*idx->object, scope));
        TypePtr idx_ty = te_.resolve(check_expr(*idx->index, scope));
        if (obj_ty->kind == TypeKind::List) {
            te_.unify(te_.t_int(), idx_ty, idx->index->loc, "list index");
            te_.unify(obj_ty->elem, rhs_ty, loc, "unpacking list element assignment");
            target.inferred_type = te_.resolve(obj_ty->elem);
            return;
        }
        if (obj_ty->kind == TypeKind::Dict) {
            te_.unify(obj_ty->key_type, idx_ty, idx->index->loc, "dict key");
            validate_dict_key_type(obj_ty->key_type, idx->index->loc);
            te_.unify(obj_ty->val_type, rhs_ty, loc, "unpacking dict value assignment");
            target.inferred_type = te_.resolve(obj_ty->val_type);
            return;
        }
        if (obj_ty->kind == TypeKind::FixedArray) {
            te_.unify(te_.t_int(), idx_ty, idx->index->loc, "fixed array index");
            te_.unify(obj_ty->elem, rhs_ty, loc, "unpacking fixed array element assignment");
            target.inferred_type = te_.resolve(obj_ty->elem);
            return;
        }
        throw CompileError(loc, "index assignment requires a list, dict, or fixed array");
    }
    if (auto* mem = std::get_if<MemberExpr>(&target.node)) {
        TypePtr obj_ty = te_.resolve(check_expr(*mem->object, scope));
        if (obj_ty->kind == TypeKind::Struct) {
            const TypedStruct& tst = typed_structs_.at(obj_ty->struct_name);
            int fidx = -1;
            for (size_t i = 0; i < tst.fields.size(); ++i) {
                if (tst.fields[i].name == mem->member) {
                    fidx = static_cast<int>(i);
                    break;
                }
            }
            if (fidx < 0) {
                throw CompileError(loc, "struct '" + tst.display_name + "' has no field '" + mem->member + "'");
            }
            mem->field_index = fidx;
            te_.unify(tst.fields[fidx].type, rhs_ty, loc, "unpacking struct field assignment '" + mem->member + "'");
            target.inferred_type = tst.fields[fidx].type;
            return;
        }
        if (obj_ty->kind != TypeKind::Class) {
            throw CompileError(loc, "cannot assign field '" + mem->member + "' on non-class type");
        }
        const TypedClass& tcls = typed_classes_.at(obj_ty->class_name);
        int fidx = -1;
        for (size_t i = 0; i < tcls.fields.size(); ++i) {
            if (tcls.fields[i].name == mem->member) {
                fidx = static_cast<int>(i);
                break;
            }
        }
        if (fidx < 0) {
            throw CompileError(loc, "class '" + tcls.display_name + "' has no field '" + mem->member + "'");
        }
        mem->field_index = fidx;
        te_.unify(tcls.fields[fidx].type, rhs_ty, loc, "unpacking field assignment '" + mem->member + "'");
        target.inferred_type = tcls.fields[fidx].type;
        return;
    }
    throw CompileError(loc, "invalid unpacking assignment target");
}


} // namespace newpy
