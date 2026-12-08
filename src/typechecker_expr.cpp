#include "typechecker.hpp"
#include "parser.hpp"
#include <algorithm>
#include <sstream>

namespace newpy {

TypePtr TypeChecker::check_expr(Expr& expr, Scope& scope) {
    return check_expr_with_expected(expr, scope, nullptr);
}

TypePtr TypeChecker::check_lambda_expr(
    LambdaExpr& lam,
    const SourceLoc& loc,
    Scope& scope,
    TypePtr expected
) {
    TypePtr exp = expected ? te_.resolve(expected) : nullptr;
    if (exp && exp->kind == TypeKind::Optional) exp = te_.resolve(exp->elem);

    std::vector<TypePtr> param_types;
    std::vector<TypedVar> typed_params;
    std::unordered_set<std::string> seen_params;
    param_types.reserve(lam.params.size());
    typed_params.reserve(lam.params.size());

    for (size_t i = 0; i < lam.params.size(); ++i) {
        const Param& p = lam.params[i];
        if (!seen_params.insert(p.name).second) {
            throw CompileError(p.loc, "duplicate parameter '" + p.name + "' in lambda");
        }
        TypePtr pty;
        if (p.type_annot.has_value()) {
            pty = resolve_annot(*p.type_annot);
        } else if (exp && exp->kind == TypeKind::Func && exp->param_types.size() == lam.params.size()) {
            pty = te_.resolve(exp->param_types[i]);
        } else {
            throw CompileError(p.loc, "cannot infer type of lambda parameter '" + p.name +
                "'; add a type annotation or provide an expected function type");
        }
        if (pty->kind == TypeKind::Void) {
            throw CompileError(p.loc, "lambda parameter '" + p.name + "' cannot have type 'void'");
        }
        if (te_.contains_typevar(pty)) {
            throw CompileError(p.loc, "cannot infer concrete type of lambda parameter '" + p.name + "'");
        }
        param_types.push_back(pty);
        typed_params.push_back(TypedVar{p.name, pty, ""});
    }

    TypePtr ret_type;
    bool has_expected_ret = false;
    if (lam.return_annot.has_value()) {
        ret_type = resolve_annot(*lam.return_annot);
        has_expected_ret = true;
    } else if (exp && exp->kind == TypeKind::Func && !te_.contains_typevar(exp->return_type)) {
        ret_type = te_.resolve(exp->return_type);
        has_expected_ret = true;
    } else {
        ret_type = te_.fresh_var();
    }

    std::unordered_map<std::string, CaptureInfo> cap_map;
    std::vector<std::string> cap_order;

    Scope lam_scope;
    lam_scope.is_global = false;
    lam_scope.parent = &scope;
    lam_scope.is_lambda = true;
    lam_scope.return_type = ret_type;
    lam_scope.captures_out = &cap_map;
    lam_scope.capture_order_out = &cap_order;
    for (size_t i = 0; i < lam.params.size(); ++i) {
        lam_scope.vars[lam.params[i].name] = param_types[i];
    }

    std::vector<StmtPtr> body;
    if (lam.is_expr_body) {
        ExprPtr expr_copy = clone_expr(*lam.expr_body);
        TypePtr expr_exp = has_expected_ret ? ret_type : nullptr;
        TypePtr bty = check_expr_with_expected(*expr_copy, lam_scope, expr_exp);
        if (has_expected_ret) {
            unify_or_lift(ret_type, *expr_copy, "lambda return expression");
        } else {
            te_.unify(ret_type, bty, lam.expr_body->loc, "lambda return expression");
        }
        TypePtr final_ret = te_.resolve(ret_type);
        if (final_ret->kind == TypeKind::Void) {
            body.push_back(std::make_unique<Stmt>(loc, ExprStmt{std::move(expr_copy)}));
        } else {
            body.push_back(std::make_unique<Stmt>(loc, ReturnStmt{std::move(expr_copy)}));
        }
    } else {
        body = clone_stmts(lam.block_body);
        bool saw_return = false;
        check_stmts(body, lam_scope, ret_type, false, saw_return);
        TypePtr final_ret = te_.resolve(ret_type);
        if (!saw_return) {
            if (lam.return_annot.has_value() && final_ret->kind != TypeKind::Void) {
                throw CompileError(loc, "lambda is declared to return '" + te_.to_string(final_ret) +
                    "' but has no 'return' statement");
            }
            if (final_ret->kind == TypeKind::TypeVar) {
                te_.unify(final_ret, te_.t_void(), loc, "implicit void return in lambda");
            }
        } else if (final_ret->kind != TypeKind::Void && !definitely_returns(body)) {
            throw CompileError(loc, "not all code paths in lambda return a value of type '" +
                te_.to_string(final_ret) + "'");
        }
    }

    TypePtr final_ret = te_.resolve(ret_type);
    std::string symbol = "np_lam_" + std::to_string(lambda_counter_++);

    std::vector<TypedVar> captures;
    lam.captures.clear();
    for (const auto& cname : cap_order) {
        CaptureInfo ci = cap_map.at(cname);
        ci.type = te_.resolve(ci.type);
        lam.captures.push_back(ci);
        captures.push_back(TypedVar{ci.name, ci.type, ""});
    }

    std::vector<TypedVar> locals;
    for (const auto& vname : lam_scope.var_order) {
        locals.push_back(TypedVar{vname, te_.resolve(lam_scope.vars[vname]), ""});
    }

    TypedFunc tf;
    tf.symbol = symbol;
    tf.display_name = symbol;
    tf.loc = loc;
    tf.params = std::move(typed_params);
    tf.return_type = final_ret;
    tf.locals = std::move(locals);
    tf.body = std::move(body);
    tf.is_closure = true;
    tf.captures = std::move(captures);
    typed_funcs_.push_back(std::move(tf));

    lam.resolved_symbol = symbol;
    return te_.t_func(std::move(param_types), final_ret);
}

TypePtr TypeChecker::check_expr_with_expected(Expr& expr, Scope& scope, TypePtr expected) {
    TypePtr exp_inner = expected ? te_.resolve(expected) : nullptr;
    if (exp_inner && exp_inner->kind == TypeKind::Optional) {
        exp_inner = te_.resolve(exp_inner->elem);
    }

    TypePtr result = std::visit([&](auto& n) -> TypePtr {
        using T = std::decay_t<decltype(n)>;

        if constexpr (std::is_same_v<T, IntLitExpr>) {
            return te_.t_int();
        } else if constexpr (std::is_same_v<T, FloatLitExpr>) {
            return te_.t_float();
        } else if constexpr (std::is_same_v<T, BoolLitExpr>) {
            return te_.t_bool();
        } else if constexpr (std::is_same_v<T, StringLitExpr>) {
            return te_.t_str();
        } else if constexpr (std::is_same_v<T, BytesLitExpr>) {
            return te_.t_bytes();
        } else if constexpr (std::is_same_v<T, NoneLitExpr>) {
            if (exp_inner && exp_inner->kind == TypeKind::Ptr) {
                return te_.t_ptr();
            }
            return te_.t_optional(te_.fresh_var());
        } else if constexpr (std::is_same_v<T, LambdaExpr>) {
            return check_lambda_expr(n, expr.loc, scope, exp_inner);
        } else if constexpr (std::is_same_v<T, VarExpr>) {
            VarLookupResult vres = lookup_var_recursive(n.name, scope);
            if (vres.type) {
                scope.used_vars.insert(n.name);
                if (!vres.local_name.empty()) scope.used_vars.insert(vres.local_name);
                n.resolved_global_symbol = vres.global_sym;
                n.resolved_local_name = vres.local_name;
                n.unwrap_optional = vres.unwrap_optional;
                return vres.type;
            }
            const auto& cur = mod_states_[cur_mod_];
            auto fit = cur.func_decls.find(n.name);
            if (fit != cur.func_decls.end()) {
                n.is_func_value = true;
                return resolve_named_func_value(*fit->second, cur_mod_, expr.loc, exp_inner, n.resolved_func_symbol);
            }
            auto eit = cur.extern_funcs.find(n.name);
            if (eit != cur.extern_funcs.end()) {
                const TypedExternFunc& ext = eit->second;
                n.is_func_value = true;
                n.resolved_func_symbol = register_func_wrapper(ext.thunk_symbol, ext.param_types, ext.return_type, true, ext.key);
                return te_.t_func(ext.param_types, ext.return_type);
            }
            auto iit = cur.imported_symbols.find(n.name);
            if (iit != cur.imported_symbols.end()) cur.used_imported_symbols.insert(n.name);
            if (iit != cur.imported_symbols.end()) {
                int target_id = iit->second.first;
                const std::string& orig = iit->second.second;
                const auto& target = mod_states_[target_id];
                auto tfit = target.func_decls.find(orig);
                if (tfit != target.func_decls.end()) {
                    n.is_func_value = true;
                    return resolve_named_func_value(*tfit->second, target_id, expr.loc, exp_inner, n.resolved_func_symbol);
                }
                auto teit = target.extern_funcs.find(orig);
                if (teit != target.extern_funcs.end()) {
                    const TypedExternFunc& ext = teit->second;
                    n.is_func_value = true;
                    n.resolved_func_symbol = register_func_wrapper(ext.thunk_symbol, ext.param_types, ext.return_type, true, ext.key);
                    return te_.t_func(ext.param_types, ext.return_type);
                }
            }
            std::vector<std::string> cands;
            for (const auto& kv : scope.vars) cands.push_back(kv.first);
            for (const auto& kv : cur.global_scope.vars) cands.push_back(kv.first);
            for (const auto& kv : cur.func_decls) cands.push_back(kv.first);
            for (const auto& kv : cur.imported_symbols) cands.push_back(kv.first);
            throw CompileError(expr.loc, "undefined variable '" + n.name + "'" + suggest_closest(n.name, cands));
        } else if constexpr (std::is_same_v<T, ListLitExpr>) {
            if (n.elements.empty()) {
                return te_.t_list(te_.fresh_var());
            }
            TypePtr exp_elem = (exp_inner && exp_inner->kind == TypeKind::List) ? te_.resolve(exp_inner->elem) : nullptr;
            std::vector<TypePtr> etypes;
            etypes.reserve(n.elements.size());
            TypePtr opt_ty = nullptr;
            for (auto& el : n.elements) {
                TypePtr et = te_.resolve(check_expr_with_expected(*el, scope, exp_elem ? exp_elem : (etypes.empty() ? nullptr : etypes[0])));
                etypes.push_back(et);
                if (!opt_ty && et->kind == TypeKind::Optional) {
                    opt_ty = et;
                }
            }
            TypePtr elem_ty = opt_ty ? opt_ty : etypes[0];
            for (size_t i = 0; i < n.elements.size(); ++i) {
                unify_or_lift(elem_ty, *n.elements[i], "list element " + std::to_string(i));
            }
            return te_.t_list(te_.resolve(elem_ty));
        } else if constexpr (std::is_same_v<T, TupleLitExpr>) {
            std::vector<TypePtr> elems;
            elems.reserve(n.elements.size());
            for (auto& el : n.elements) {
                TypePtr et = te_.resolve(check_expr(*el, scope));
                if (et->kind == TypeKind::Void) {
                    throw CompileError(el->loc, "tuple cannot contain 'void' element");
                }
                elems.push_back(std::move(et));
            }
            return te_.t_tuple(std::move(elems));
        } else if constexpr (std::is_same_v<T, DictLitExpr>) {
            if (n.entries.empty()) {
                return te_.t_dict(te_.fresh_var(), te_.fresh_var());
            }
            TypePtr opt_val_ty = nullptr;
            TypePtr key_ty = check_expr(*n.entries[0].first, scope);
            validate_dict_key_type(key_ty, n.entries[0].first->loc);
            TypePtr first_vt = te_.resolve(check_expr(*n.entries[0].second, scope));
            if (first_vt->kind == TypeKind::Optional) opt_val_ty = first_vt;
            for (size_t i = 1; i < n.entries.size(); ++i) {
                TypePtr kt = check_expr(*n.entries[i].first, scope);
                te_.unify(key_ty, kt, n.entries[i].first->loc, "dict key " + std::to_string(i));
                validate_dict_key_type(key_ty, n.entries[i].first->loc);
                TypePtr vt = te_.resolve(check_expr(*n.entries[i].second, scope));
                if (!opt_val_ty && vt->kind == TypeKind::Optional) opt_val_ty = vt;
            }
            TypePtr val_ty = opt_val_ty ? opt_val_ty : te_.resolve(n.entries[0].second->inferred_type);
            for (size_t i = 0; i < n.entries.size(); ++i) {
                unify_or_lift(val_ty, *n.entries[i].second, "dict value " + std::to_string(i));
            }
            return te_.t_dict(te_.resolve(key_ty), te_.resolve(val_ty));
        } else if constexpr (std::is_same_v<T, ListCompExpr>) {
            auto check_comp_iter = [&](Expr& iter_expr, const std::vector<std::string>& vnames,
                                       bool& out_is_range, TypePtr& out_vty, std::vector<TypePtr>& out_vtys) {
                TypePtr raw_elem_ty = nullptr;
                if (auto* rcall = std::get_if<CallExpr>(&iter_expr.node)) {
                    if (auto* rv = std::get_if<VarExpr>(&rcall->callee->node); rv && rv->name == "range") {
                        if (rcall->args.empty() || rcall->args.size() > 3) {
                            throw CompileError(iter_expr.loc, "'range()' expects 1 to 3 arguments");
                        }
                        for (auto& a : rcall->args) {
                            te_.unify(te_.t_int(), check_expr(*a, scope), a->loc, "range() argument");
                        }
                        out_is_range = true;
                        raw_elem_ty = te_.t_int();
                    }
                }
                if (!out_is_range) {
                    TypePtr it_ty = te_.resolve(check_expr(iter_expr, scope));
                    if (it_ty->kind == TypeKind::List) raw_elem_ty = te_.resolve(it_ty->elem);
                    else if (it_ty->kind == TypeKind::Dict) raw_elem_ty = te_.resolve(it_ty->key_type);
                    else if (it_ty->kind == TypeKind::Str) raw_elem_ty = te_.t_str();
                    else if (it_ty->kind == TypeKind::Bytes) raw_elem_ty = te_.t_int();
                    else throw CompileError(iter_expr.loc, "cannot iterate over type '" + te_.to_string(it_ty) + "' in comprehension");
                }
                out_vty = raw_elem_ty;
                if (vnames.size() == 1) {
                    out_vtys.push_back(raw_elem_ty);
                } else {
                    if (raw_elem_ty->kind != TypeKind::Tuple || raw_elem_ty->tuple_elems.size() != vnames.size()) {
                        throw CompileError(iter_expr.loc, "cannot unpack comprehension item of type '" + te_.to_string(raw_elem_ty) + "'");
                    }
                    for (const auto& el : raw_elem_ty->tuple_elems) out_vtys.push_back(te_.resolve(el));
                }
            };
            check_comp_iter(*n.iterable, n.var_names, n.is_range_loop, n.var_type, n.var_types);
            auto saved_aliases = scope.var_aliases;
            for (size_t i = 0; i < n.var_names.size(); ++i) {
                std::string slot = "__comp_" + std::to_string(match_bind_counter_++) + "_" + n.var_names[i];
                n.resolved_var_locals.push_back(slot);
                scope.var_aliases[n.var_names[i]] = {slot, n.var_types[i]};
            }
            if (n.filter_cond) {
                TypePtr fty = check_expr(*n.filter_cond, scope);
                te_.unify(te_.t_bool(), fty, n.filter_cond->loc, "comprehension 'if' filter must be 'bool'");
            }
            TypePtr et = te_.resolve(check_expr(*n.elem_expr, scope));
            scope.var_aliases = std::move(saved_aliases);
            return te_.t_list(et);
        } else if constexpr (std::is_same_v<T, DictCompExpr>) {
            TypePtr raw_elem_ty = nullptr;
            if (auto* rcall = std::get_if<CallExpr>(&n.iterable->node)) {
                if (auto* rv = std::get_if<VarExpr>(&rcall->callee->node); rv && rv->name == "range") {
                    if (rcall->args.empty() || rcall->args.size() > 3) {
                        throw CompileError(n.iterable->loc, "'range()' expects 1 to 3 arguments");
                    }
                    for (auto& a : rcall->args) {
                        te_.unify(te_.t_int(), check_expr(*a, scope), a->loc, "range() argument");
                    }
                    n.is_range_loop = true;
                    raw_elem_ty = te_.t_int();
                }
            }
            if (!n.is_range_loop) {
                TypePtr it_ty = te_.resolve(check_expr(*n.iterable, scope));
                if (it_ty->kind == TypeKind::List) raw_elem_ty = te_.resolve(it_ty->elem);
                else if (it_ty->kind == TypeKind::Dict) raw_elem_ty = te_.resolve(it_ty->key_type);
                else if (it_ty->kind == TypeKind::Str) raw_elem_ty = te_.t_str();
                else if (it_ty->kind == TypeKind::Bytes) raw_elem_ty = te_.t_int();
                else throw CompileError(n.iterable->loc, "cannot iterate over type '" + te_.to_string(it_ty) + "' in dict comprehension");
            }
            n.var_type = raw_elem_ty;
            if (n.var_names.size() == 1) {
                n.var_types.push_back(raw_elem_ty);
            } else {
                if (raw_elem_ty->kind != TypeKind::Tuple || raw_elem_ty->tuple_elems.size() != n.var_names.size()) {
                    throw CompileError(n.iterable->loc, "cannot unpack dict comprehension item of type '" + te_.to_string(raw_elem_ty) + "'");
                }
                for (const auto& el : raw_elem_ty->tuple_elems) n.var_types.push_back(te_.resolve(el));
            }
            auto saved_aliases = scope.var_aliases;
            for (size_t i = 0; i < n.var_names.size(); ++i) {
                std::string slot = "__comp_" + std::to_string(match_bind_counter_++) + "_" + n.var_names[i];
                n.resolved_var_locals.push_back(slot);
                scope.var_aliases[n.var_names[i]] = {slot, n.var_types[i]};
            }
            if (n.filter_cond) {
                TypePtr fty = check_expr(*n.filter_cond, scope);
                te_.unify(te_.t_bool(), fty, n.filter_cond->loc, "dict comprehension 'if' filter must be 'bool'");
            }
            TypePtr kt = te_.resolve(check_expr(*n.key_expr, scope));
            validate_dict_key_type(kt, n.key_expr->loc);
            TypePtr vt = te_.resolve(check_expr(*n.val_expr, scope));
            scope.var_aliases = std::move(saved_aliases);
            return te_.t_dict(kt, vt);
        } else if constexpr (std::is_same_v<T, FStringExpr>) {
            for (auto& part : n.parts) {
                TypePtr pt = te_.resolve(check_expr(*part, scope));
                if (pt->kind == TypeKind::Void) {
                    throw CompileError(part->loc, "cannot format 'void' expression inside f-string");
                }
            }
            return te_.t_str();
        } else if constexpr (std::is_same_v<T, UnaryExpr>) {
            TypePtr op_ty = te_.resolve(check_expr(*n.operand, scope));
            if (n.op == UnaryOp::Not) {
                te_.unify(te_.t_bool(), op_ty, expr.loc, "'not' operand");
                return te_.t_bool();
            }
            if (n.op == UnaryOp::BitNot) {
                te_.unify(te_.t_int(), op_ty, expr.loc, "'~' bitwise operand");
                return te_.t_int();
            }
            if (n.op == UnaryOp::Neg && op_ty->kind == TypeKind::Class && class_methods_[op_ty->class_name].count("__neg__")) {
                const FuncDecl* neg_decl = class_methods_[op_ty->class_name].at("__neg__");
                FuncSig sig = instantiate_function(*neg_decl, class_owner_mod_[op_ty->class_name], {op_ty}, expr.loc);
                n.dunder_symbol = sig.symbol;
                return te_.resolve(sig.return_type);
            }
            if (!TypeEngine::is_numeric(op_ty)) {
                throw CompileError(expr.loc, "unary arithmetic operator requires 'int' or 'float', got '" + te_.to_string(op_ty) + "'");
            }
            return op_ty;
        } else if constexpr (std::is_same_v<T, BinaryExpr>) {
            TypePtr lt = te_.resolve(check_expr(*n.lhs, scope));
            if (n.op == BinOp::Coalesce) {
                if (lt->kind != TypeKind::Optional) {
                    throw CompileError(n.lhs->loc, "'?\?' left operand must be an optional type 'T?', got '" + te_.to_string(lt) + "'");
                }
                TypePtr inner = te_.resolve(lt->elem);
                TypePtr rt = te_.resolve(check_expr_with_expected(*n.rhs, scope, inner));
                te_.unify(inner, rt, n.rhs->loc, "'?\?' fallback operand");
                return te_.resolve(inner);
            }
            TypePtr rt;
            if (n.op == BinOp::And) {
                std::vector<std::string> non_null_vars;
                extract_all_non_null_checks(*n.lhs, non_null_vars);
                if (!non_null_vars.empty()) {
                    auto saved = scope.narrowed_vars;
                    for (const auto& vname : non_null_vars) {
                        auto vres = lookup_var_recursive(vname, scope);
                        if (vres.type && vres.type->kind == TypeKind::Optional) {
                            scope.narrowed_vars[vname] = te_.resolve(vres.type->elem);
                        }
                    }
                    rt = te_.resolve(check_expr(*n.rhs, scope));
                    scope.narrowed_vars = std::move(saved);
                } else {
                    rt = te_.resolve(check_expr(*n.rhs, scope));
                }
            } else if (n.op == BinOp::Or) {
                std::vector<std::string> null_vars;
                extract_all_null_checks(*n.lhs, null_vars);
                if (!null_vars.empty()) {
                    auto saved = scope.narrowed_vars;
                    for (const auto& vname : null_vars) {
                        auto vres = lookup_var_recursive(vname, scope);
                        if (vres.type && vres.type->kind == TypeKind::Optional) {
                            scope.narrowed_vars[vname] = te_.resolve(vres.type->elem);
                        }
                    }
                    rt = te_.resolve(check_expr(*n.rhs, scope));
                    scope.narrowed_vars = std::move(saved);
                } else {
                    rt = te_.resolve(check_expr(*n.rhs, scope));
                }
            } else {
                rt = te_.resolve(check_expr(*n.rhs, scope));
            }

            switch (n.op) {
                case BinOp::Coalesce:
                    return lt;
                case BinOp::BitAnd:
                case BinOp::BitOr:
                case BinOp::BitXor:
                case BinOp::Shl:
                case BinOp::Shr:
                    te_.unify(te_.t_int(), lt, n.lhs->loc, "bitwise operator operand");
                    te_.unify(te_.t_int(), rt, n.rhs->loc, "bitwise operator operand");
                    return te_.t_int();
                case BinOp::And:
                case BinOp::Or:
                    te_.unify(te_.t_bool(), lt, n.lhs->loc, "logical operator operand");
                    te_.unify(te_.t_bool(), rt, n.rhs->loc, "logical operator operand");
                    return te_.t_bool();

                case BinOp::Eq:
                case BinOp::Neq: {
                    if (TypeEngine::is_numeric(lt) && TypeEngine::is_numeric(rt)) {
                        return te_.t_bool();
                    }
                    if (lt->kind == TypeKind::Ptr && std::holds_alternative<NoneLitExpr>(n.rhs->node)) {
                        n.rhs->inferred_type = te_.t_ptr();
                        return te_.t_bool();
                    }
                    if (rt->kind == TypeKind::Ptr && std::holds_alternative<NoneLitExpr>(n.lhs->node)) {
                        n.lhs->inferred_type = te_.t_ptr();
                        return te_.t_bool();
                    }
                    if (lt->kind == TypeKind::Optional && rt->kind != TypeKind::Optional && rt->kind != TypeKind::TypeVar) {
                        unify_or_lift(lt, *n.rhs, "equality comparison");
                    } else if (rt->kind == TypeKind::Optional && lt->kind != TypeKind::Optional && lt->kind != TypeKind::TypeVar) {
                        unify_or_lift(rt, *n.lhs, "equality comparison");
                    } else {
                        te_.unify(lt, rt, expr.loc, "equality comparison");
                    }
                    lt = te_.resolve(n.lhs->inferred_type);
                    TypePtr cls_ty = (lt->kind == TypeKind::Optional) ? te_.resolve(lt->elem) : lt;
                    if (cls_ty->kind == TypeKind::Class && class_methods_[cls_ty->class_name].count("__eq__")) {
                        if (typed_classes_[cls_ty->class_name].eq_symbol.empty()) {
                            const FuncDecl* eqd = class_methods_[cls_ty->class_name].at("__eq__");
                            if (eqd->params.size() != 2) {
                                throw CompileError(eqd->loc, "'__eq__' must take 2 parameters (self, other)");
                            }
                            FuncSig sig = instantiate_function(*eqd, class_owner_mod_[cls_ty->class_name], {cls_ty, cls_ty}, expr.loc);
                            te_.unify(te_.t_bool(), sig.return_type, eqd->loc, "'__eq__' must return 'bool'");
                            typed_classes_[cls_ty->class_name].eq_symbol = sig.symbol;
                        }
                    }
                    return te_.t_bool();
                }

                case BinOp::Lt:
                case BinOp::Le:
                case BinOp::Gt:
                case BinOp::Ge: {
                    if (TypeEngine::is_numeric(lt) && TypeEngine::is_numeric(rt)) {
                        return te_.t_bool();
                    }
                    if (lt->kind == TypeKind::Str && rt->kind == TypeKind::Str) {
                        return te_.t_bool();
                    }
                    const char* cmp_dunder =
                        (n.op == BinOp::Lt) ? "__lt__" :
                        (n.op == BinOp::Le) ? "__le__" :
                        (n.op == BinOp::Gt) ? "__gt__" : "__ge__";
                    if (lt->kind == TypeKind::Class && class_methods_[lt->class_name].count(cmp_dunder)) {
                        const FuncDecl* ddecl = class_methods_[lt->class_name].at(cmp_dunder);
                        FuncSig sig = instantiate_function(
                            *ddecl, class_owner_mod_[lt->class_name], {lt, rt}, expr.loc);
                        te_.unify(te_.t_bool(), sig.return_type, ddecl->loc, std::string("'") + cmp_dunder + "' must return 'bool'");
                        n.dunder_symbol = sig.symbol;
                        return te_.t_bool();
                    }
                    throw CompileError(expr.loc, "cannot compare '" + te_.to_string(lt) + "' and '" + te_.to_string(rt) + "'");
                }

                case BinOp::Add:
                    if (lt->kind == TypeKind::Str && rt->kind == TypeKind::Str) return te_.t_str();
                    if (lt->kind == TypeKind::Bytes && rt->kind == TypeKind::Bytes) return te_.t_bytes();
                    if (lt->kind == TypeKind::List && rt->kind == TypeKind::List) {
                        te_.unify(lt->elem, rt->elem, expr.loc, "list concatenation");
                        return te_.t_list(te_.resolve(lt->elem));
                    }
                    if (lt->kind == TypeKind::Class && class_methods_[lt->class_name].count("__add__")) {
                        const FuncDecl* add_decl = class_methods_[lt->class_name].at("__add__");
                        FuncSig sig = instantiate_function(
                            *add_decl, class_owner_mod_[lt->class_name], {lt, rt}, expr.loc);
                        n.dunder_symbol = sig.symbol;
                        return te_.resolve(sig.return_type);
                    }
                    if (rt->kind == TypeKind::Class && class_methods_[rt->class_name].count("__radd__")) {
                        const FuncDecl* rdecl = class_methods_[rt->class_name].at("__radd__");
                        FuncSig sig = instantiate_function(
                            *rdecl, class_owner_mod_[rt->class_name], {rt, lt}, expr.loc);
                        n.dunder_symbol = sig.symbol;
                        n.dunder_swap_args = true;
                        return te_.resolve(sig.return_type);
                    }
                    if (TypeEngine::is_numeric(lt) && TypeEngine::is_numeric(rt)) {
                        return (lt->kind == TypeKind::Float || rt->kind == TypeKind::Float) ? te_.t_float() : te_.t_int();
                    }
                    throw CompileError(expr.loc, "cannot apply '+' to '" + te_.to_string(lt) + "' and '" + te_.to_string(rt) + "'");

                case BinOp::Mul:
                    if ((lt->kind == TypeKind::Str && rt->kind == TypeKind::Int) ||
                        (lt->kind == TypeKind::Int && rt->kind == TypeKind::Str)) {
                        return te_.t_str();
                    }
                    if (lt->kind == TypeKind::Class && class_methods_[lt->class_name].count("__mul__")) {
                        const FuncDecl* mul_decl = class_methods_[lt->class_name].at("__mul__");
                        FuncSig sig = instantiate_function(
                            *mul_decl, class_owner_mod_[lt->class_name], {lt, rt}, expr.loc);
                        n.dunder_symbol = sig.symbol;
                        return te_.resolve(sig.return_type);
                    }
                    if (rt->kind == TypeKind::Class && class_methods_[rt->class_name].count("__rmul__")) {
                        const FuncDecl* rdecl = class_methods_[rt->class_name].at("__rmul__");
                        FuncSig sig = instantiate_function(
                            *rdecl, class_owner_mod_[rt->class_name], {rt, lt}, expr.loc);
                        n.dunder_symbol = sig.symbol;
                        n.dunder_swap_args = true;
                        return te_.resolve(sig.return_type);
                    }
                    if (TypeEngine::is_numeric(lt) && TypeEngine::is_numeric(rt)) {
                        return (lt->kind == TypeKind::Float || rt->kind == TypeKind::Float) ? te_.t_float() : te_.t_int();
                    }
                    throw CompileError(expr.loc, "cannot apply '*' to '" + te_.to_string(lt) + "' and '" + te_.to_string(rt) + "'");

                case BinOp::Sub:
                case BinOp::Mod: {
                    const char* dname = (n.op == BinOp::Sub) ? "__sub__" : "__mod__";
                    const char* rdname = (n.op == BinOp::Sub) ? "__rsub__" : "__rmod__";
                    if (lt->kind == TypeKind::Class && class_methods_[lt->class_name].count(dname)) {
                        const FuncDecl* ddecl = class_methods_[lt->class_name].at(dname);
                        FuncSig sig = instantiate_function(
                            *ddecl, class_owner_mod_[lt->class_name], {lt, rt}, expr.loc);
                        n.dunder_symbol = sig.symbol;
                        return te_.resolve(sig.return_type);
                    }
                    if (rt->kind == TypeKind::Class && class_methods_[rt->class_name].count(rdname)) {
                        const FuncDecl* rdecl = class_methods_[rt->class_name].at(rdname);
                        FuncSig sig = instantiate_function(
                            *rdecl, class_owner_mod_[rt->class_name], {rt, lt}, expr.loc);
                        n.dunder_symbol = sig.symbol;
                        n.dunder_swap_args = true;
                        return te_.resolve(sig.return_type);
                    }
                    if (TypeEngine::is_numeric(lt) && TypeEngine::is_numeric(rt)) {
                        return (lt->kind == TypeKind::Float || rt->kind == TypeKind::Float) ? te_.t_float() : te_.t_int();
                    }
                    throw CompileError(expr.loc, "arithmetic operator requires numeric operands, got '" +
                        te_.to_string(lt) + "' and '" + te_.to_string(rt) + "'");
                }

                case BinOp::Div:
                    if (lt->kind == TypeKind::Class && class_methods_[lt->class_name].count("__truediv__")) {
                        const FuncDecl* div_decl = class_methods_[lt->class_name].at("__truediv__");
                        FuncSig sig = instantiate_function(
                            *div_decl, class_owner_mod_[lt->class_name], {lt, rt}, expr.loc);
                        n.dunder_symbol = sig.symbol;
                        return te_.resolve(sig.return_type);
                    }
                    if (rt->kind == TypeKind::Class && class_methods_[rt->class_name].count("__rtruediv__")) {
                        const FuncDecl* rdecl = class_methods_[rt->class_name].at("__rtruediv__");
                        FuncSig sig = instantiate_function(
                            *rdecl, class_owner_mod_[rt->class_name], {rt, lt}, expr.loc);
                        n.dunder_symbol = sig.symbol;
                        n.dunder_swap_args = true;
                        return te_.resolve(sig.return_type);
                    }
                    if (TypeEngine::is_numeric(lt) && TypeEngine::is_numeric(rt)) {
                        return te_.t_float();
                    }
                    throw CompileError(expr.loc, "'/' requires numeric operands, got '" +
                        te_.to_string(lt) + "' and '" + te_.to_string(rt) + "'");

                case BinOp::FloorDiv:
                    if (lt->kind == TypeKind::Class && class_methods_[lt->class_name].count("__floordiv__")) {
                        const FuncDecl* fdiv_decl = class_methods_[lt->class_name].at("__floordiv__");
                        FuncSig sig = instantiate_function(
                            *fdiv_decl, class_owner_mod_[lt->class_name], {lt, rt}, expr.loc);
                        n.dunder_symbol = sig.symbol;
                        return te_.resolve(sig.return_type);
                    }
                    if (rt->kind == TypeKind::Class && class_methods_[rt->class_name].count("__rfloordiv__")) {
                        const FuncDecl* rdecl = class_methods_[rt->class_name].at("__rfloordiv__");
                        FuncSig sig = instantiate_function(
                            *rdecl, class_owner_mod_[rt->class_name], {rt, lt}, expr.loc);
                        n.dunder_symbol = sig.symbol;
                        n.dunder_swap_args = true;
                        return te_.resolve(sig.return_type);
                    }
                    if (lt->kind == TypeKind::Int && rt->kind == TypeKind::Int) return te_.t_int();
                    if (TypeEngine::is_numeric(lt) && TypeEngine::is_numeric(rt)) return te_.t_float();
                    throw CompileError(expr.loc, "'//' requires numeric operands, got '" +
                        te_.to_string(lt) + "' and '" + te_.to_string(rt) + "'");

                case BinOp::Pow:
                    if (lt->kind == TypeKind::Int && rt->kind == TypeKind::Int) return te_.t_int();
                    if (TypeEngine::is_numeric(lt) && TypeEngine::is_numeric(rt)) return te_.t_float();
                    throw CompileError(expr.loc, "'**' requires numeric operands, got '" +
                        te_.to_string(lt) + "' and '" + te_.to_string(rt) + "'");

                case BinOp::In:
                case BinOp::NotIn:
                    if (rt->kind == TypeKind::Set) {
                        te_.unify(rt->elem, lt, expr.loc, "set membership check");
                        validate_dict_key_type(rt->elem, n.lhs->loc);
                        return te_.t_bool();
                    }
                    if (rt->kind == TypeKind::Dict) {
                        te_.unify(rt->key_type, lt, expr.loc, "dict membership check");
                        validate_dict_key_type(rt->key_type, n.lhs->loc);
                        return te_.t_bool();
                    }
                    if (rt->kind == TypeKind::List) {
                        te_.unify(rt->elem, lt, expr.loc, "list membership check");
                        if (lt->kind == TypeKind::Class && class_methods_[lt->class_name].count("__eq__") &&
                            typed_classes_[lt->class_name].eq_symbol.empty()) {
                            const FuncDecl* eqd = class_methods_[lt->class_name].at("__eq__");
                            FuncSig sig = instantiate_function(*eqd, class_owner_mod_[lt->class_name], {lt, lt}, expr.loc);
                            te_.unify(te_.t_bool(), sig.return_type, eqd->loc, "'__eq__' must return 'bool'");
                            typed_classes_[lt->class_name].eq_symbol = sig.symbol;
                        }
                        return te_.t_bool();
                    }
                    if (rt->kind == TypeKind::Str) {
                        te_.unify(te_.t_str(), lt, n.lhs->loc, "substring check");
                        return te_.t_bool();
                    }
                    if (rt->kind == TypeKind::Bytes) {
                        if (lt->kind != TypeKind::Int && lt->kind != TypeKind::Bytes) {
                            throw CompileError(expr.loc, "membership operator on 'bytes' requires 'int' (byte) or 'bytes' on left-hand side, got '" +
                                te_.to_string(lt) + "'");
                        }
                        return te_.t_bool();
                    }
                    throw CompileError(expr.loc, "membership operator requires 'dict', 'list', 'str', or 'bytes' on right-hand side, got '" +
                        te_.to_string(rt) + "'");
            }
            return te_.t_void();
        } else if constexpr (std::is_same_v<T, IndexExpr>) {
            TypePtr obj_ty = te_.resolve(check_expr(*n.object, scope));
            TypePtr idx_ty = te_.resolve(check_expr(*n.index, scope));
            if (obj_ty->kind == TypeKind::List) {
                te_.unify(te_.t_int(), idx_ty, n.index->loc, "index expression");
                return te_.resolve(obj_ty->elem);
            }
            if (obj_ty->kind == TypeKind::Str) {
                te_.unify(te_.t_int(), idx_ty, n.index->loc, "index expression");
                return te_.t_str();
            }
            if (obj_ty->kind == TypeKind::Bytes) {
                te_.unify(te_.t_int(), idx_ty, n.index->loc, "bytes index");
                return te_.t_int();
            }
            if (obj_ty->kind == TypeKind::FixedArray) {
                te_.unify(te_.t_int(), idx_ty, n.index->loc, "fixed array index");
                return te_.resolve(obj_ty->elem);
            }
            if (obj_ty->kind == TypeKind::Dict) {
                te_.unify(obj_ty->key_type, idx_ty, n.index->loc, "dict key");
                validate_dict_key_type(obj_ty->key_type, n.index->loc);
                return te_.resolve(obj_ty->val_type);
            }
            if (obj_ty->kind == TypeKind::Tuple) {
                te_.unify(te_.t_int(), idx_ty, n.index->loc, "tuple index");
                int64_t tidx = 0;
                bool is_const = false;
                if (auto* ilit = std::get_if<IntLitExpr>(&n.index->node)) {
                    tidx = ilit->value;
                    is_const = true;
                } else if (auto* u = std::get_if<UnaryExpr>(&n.index->node)) {
                    if (auto* inner = std::get_if<IntLitExpr>(&u->operand->node)) {
                        if (u->op == UnaryOp::Neg) { tidx = -inner->value; is_const = true; }
                        else if (u->op == UnaryOp::Pos) { tidx = inner->value; is_const = true; }
                    }
                }
                if (!is_const) {
                    throw CompileError(n.index->loc, "tuple index must be a compile-time integer constant");
                }
                int64_t sz = static_cast<int64_t>(obj_ty->tuple_elems.size());
                if (tidx < 0) tidx += sz;
                if (tidx < 0 || tidx >= sz) {
                    throw CompileError(n.index->loc, "tuple index " + std::to_string(tidx) +
                        " out of range for tuple of size " + std::to_string(sz));
                }
                n.resolved_tuple_index = static_cast<int>(tidx);
                return te_.resolve(obj_ty->tuple_elems[static_cast<size_t>(tidx)]);
            }
            if (obj_ty->kind == TypeKind::Class) {
                if (idx_ty->kind == TypeKind::Tuple && idx_ty->tuple_elems.size() == 2 &&
                    class_methods_[obj_ty->class_name].count("__getitem2__")) {
                    const FuncDecl* g2 = class_methods_[obj_ty->class_name].at("__getitem2__");
                    FuncSig sig = instantiate_function(
                        *g2, class_owner_mod_[obj_ty->class_name],
                        {obj_ty, te_.resolve(idx_ty->tuple_elems[0]), te_.resolve(idx_ty->tuple_elems[1])}, expr.loc);
                    n.getitem_symbol = sig.symbol;
                    n.getitem_unpack2 = true;
                    return te_.resolve(sig.return_type);
                }
                if (class_methods_[obj_ty->class_name].count("__getitem__")) {
                    const FuncDecl* gdecl = class_methods_[obj_ty->class_name].at("__getitem__");
                    FuncSig sig = instantiate_function(*gdecl, class_owner_mod_[obj_ty->class_name], {obj_ty, idx_ty}, expr.loc);
                    n.getitem_symbol = sig.symbol;
                    return te_.resolve(sig.return_type);
                }
            }
            throw CompileError(expr.loc, "cannot index into type '" + te_.to_string(obj_ty) + "'");
        } else if constexpr (std::is_same_v<T, SliceExpr>) {
            TypePtr obj_ty = te_.resolve(check_expr(*n.object, scope));
            if (obj_ty->kind != TypeKind::List && obj_ty->kind != TypeKind::Str && obj_ty->kind != TypeKind::Bytes) {
                throw CompileError(expr.loc, "cannot slice type '" + te_.to_string(obj_ty) + "' (expected 'list', 'str', or 'bytes')");
            }
            if (n.start) {
                te_.unify(te_.t_int(), check_expr(*n.start, scope), n.start->loc, "slice start");
            }
            if (n.stop) {
                te_.unify(te_.t_int(), check_expr(*n.stop, scope), n.stop->loc, "slice stop");
            }
            if (n.step) {
                te_.unify(te_.t_int(), check_expr(*n.step, scope), n.step->loc, "slice step");
            }
            return obj_ty;
        } else if constexpr (std::is_same_v<T, MemberExpr>) {
            auto resolve_enum_key = [&](const Expr& obj) -> std::string {
                const auto& cur = mod_states_[cur_mod_];
                if (auto* v = std::get_if<VarExpr>(&obj.node)) {
                    auto [var_ty, _] = lookup_var_with_global(v->name, scope);
                    if (!var_ty && !scope.var_aliases.count(v->name)) {
                        auto eit = cur.enum_keys.find(v->name);
                        if (eit != cur.enum_keys.end()) return eit->second;
                        std::string aekey = resolve_concrete_enum_alias(cur_mod_, v->name, obj.loc);
                        if (!aekey.empty()) return aekey;
                        auto iit = cur.imported_symbols.find(v->name);
                        if (iit != cur.imported_symbols.end()) cur.used_imported_symbols.insert(v->name);
                        if (iit != cur.imported_symbols.end()) {
                            const auto& target = mod_states_[iit->second.first];
                            auto teit = target.enum_keys.find(iit->second.second);
                            if (teit != target.enum_keys.end()) return teit->second;
                            std::string iaekey = resolve_concrete_enum_alias(iit->second.first, iit->second.second, obj.loc);
                            if (!iaekey.empty()) return iaekey;
                        }
                    }
                } else if (auto* inner_mem = std::get_if<MemberExpr>(&obj.node)) {
                    if (auto* mod_var = std::get_if<VarExpr>(&inner_mem->object->node)) {
                        auto [var_ty, _] = lookup_var_with_global(mod_var->name, scope);
                        auto ait = cur.module_aliases.find(mod_var->name);
                        if (!var_ty && !scope.var_aliases.count(mod_var->name) && ait != cur.module_aliases.end()) {
                            cur.used_module_aliases.insert(mod_var->name);
                            const auto& target = mod_states_[ait->second];
                            auto teit = target.enum_keys.find(inner_mem->member);
                            if (teit != target.enum_keys.end()) return teit->second;
                            std::string maekey = resolve_concrete_enum_alias(ait->second, inner_mem->member, obj.loc);
                            if (!maekey.empty()) return maekey;
                        }
                    }
                }
                return "";
            };

            std::string ekey;
            if (!n.type_args.empty()) {
                ekey = resolve_generic_enum_key(*n.object, n.type_args, scope, expr.loc);
            } else if (auto* idx_e = std::get_if<IndexExpr>(&n.object->node)) {
                TypeAnnot ta;
                if (expr_to_type_annot(*idx_e->index, ta)) {
                    ekey = resolve_generic_enum_key(*idx_e->object, {ta}, scope, expr.loc);
                }
            }
            if (ekey.empty()) ekey = resolve_enum_key(*n.object);
            if (!ekey.empty()) {
                const TypedEnum& ten = typed_enums_.at(ekey);
                auto vit = ten.variant_tags.find(n.member);
                if (vit == ten.variant_tags.end()) {
                    throw CompileError(expr.loc, "enum '" + ten.display_name + "' has no variant '" + n.member + "'");
                }
                const TypedEnumVariant& tv = ten.variants[vit->second];
                if (!tv.payload_types.empty()) {
                    throw CompileError(expr.loc, "enum variant '" + ten.display_name + "." + tv.name +
                        "' requires " + std::to_string(tv.payload_types.size()) + " argument(s)");
                }
                n.is_enum_unit = true;
                n.enum_name = ekey;
                n.enum_tag = vit->second;
                return te_.t_enum(ekey);
            }

            // Check module attribute access: `mod.GLOBAL_VAR` or `mod.func` as first-class value
            if (auto* v = std::get_if<VarExpr>(&n.object->node)) {
                auto [var_ty, _] = lookup_var_with_global(v->name, scope);
                const auto& cur = mod_states_[cur_mod_];
                auto ait = cur.module_aliases.find(v->name);
                if (!var_ty && !lookup_var_recursive(v->name, scope).type && ait != cur.module_aliases.end()) {
                    cur.used_module_aliases.insert(v->name);
                    const auto& target = mod_states_[ait->second];
                    auto git = target.global_scope.vars.find(n.member);
                    if (git != target.global_scope.vars.end()) {
                        n.resolved_global_symbol = "@np_glob_" + target.sym_prefix + n.member;
                        return te_.resolve(git->second);
                    }
                    auto fit = target.func_decls.find(n.member);
                    if (fit != target.func_decls.end()) {
                        n.is_func_value = true;
                        return resolve_named_func_value(*fit->second, ait->second, expr.loc, exp_inner, n.resolved_func_symbol);
                    }
                    auto eit = target.extern_funcs.find(n.member);
                    if (eit != target.extern_funcs.end()) {
                        const TypedExternFunc& ext = eit->second;
                        n.is_func_value = true;
                        n.resolved_func_symbol = register_func_wrapper(ext.thunk_symbol, ext.param_types, ext.return_type, true, ext.key);
                        return te_.t_func(ext.param_types, ext.return_type);
                    }
                    throw CompileError(expr.loc, "module '" + target.name + "' has no global or function '" + n.member + "'");
                }
            }

            TypePtr obj_ty = te_.resolve(check_expr(*n.object, scope));
            if (n.is_optional_chain) {
                if (obj_ty->kind != TypeKind::Optional) {
                    throw CompileError(expr.loc, "optional chaining '?.' requires an optional type 'T?', got '" + te_.to_string(obj_ty) + "'");
                }
                obj_ty = te_.resolve(obj_ty->elem);
            }
            auto wrap_opt_res = [&](TypePtr fty) -> TypePtr {
                fty = te_.resolve(fty);
                if (!n.is_optional_chain) return fty;
                return (fty->kind == TypeKind::Optional) ? fty : te_.t_optional(fty);
            };
            if (obj_ty->kind == TypeKind::Struct) {
                const TypedStruct& tst = typed_structs_.at(obj_ty->struct_name);
                for (size_t i = 0; i < tst.fields.size(); ++i) {
                    if (tst.fields[i].name == n.member) {
                        n.field_index = static_cast<int>(i);
                        return wrap_opt_res(tst.fields[i].type);
                    }
                }
                std::vector<std::string> fnames;
                for (const auto& f : tst.fields) fnames.push_back(f.name);
                throw CompileError(expr.loc, "struct '" + tst.display_name + "' has no field '" + n.member + "'" + suggest_closest(n.member, fnames));
            }
            if (obj_ty->kind != TypeKind::Class) {
                throw CompileError(expr.loc, "type '" + te_.to_string(obj_ty) + "' has no field '" + n.member + "'");
            }
            const TypedClass& tcls = typed_classes_.at(obj_ty->class_name);
            for (size_t i = 0; i < tcls.fields.size(); ++i) {
                if (tcls.fields[i].name == n.member) {
                    n.field_index = static_cast<int>(i);
                    return wrap_opt_res(tcls.fields[i].type);
                }
            }
            std::vector<std::string> fnames;
            for (const auto& f : tcls.fields) fnames.push_back(f.name);
            throw CompileError(expr.loc, "class '" + tcls.display_name + "' has no field '" + n.member + "'" + suggest_closest(n.member, fnames));
        } else if constexpr (std::is_same_v<T, TernaryExpr>) {
            TypePtr cty = te_.resolve(check_expr(*n.cond, scope));
            te_.unify(te_.t_bool(), cty, n.cond->loc, "conditional expression condition must be 'bool'");
            TypePtr tt = te_.resolve(check_expr(*n.then_expr, scope));
            TypePtr et = te_.resolve(check_expr(*n.else_expr, scope));
            if (tt->kind == TypeKind::Optional && et->kind != TypeKind::Optional) {
                unify_or_lift(tt, *n.else_expr, "conditional expression 'else' branch");
                return te_.resolve(tt);
            }
            if (et->kind == TypeKind::Optional && tt->kind != TypeKind::Optional) {
                unify_or_lift(et, *n.then_expr, "conditional expression 'then' branch");
                return te_.resolve(et);
            }
            te_.unify(tt, et, expr.loc, "conditional expression branches must have matching types");
            return te_.resolve(tt);
        } else if constexpr (std::is_same_v<T, MatchExpr>) {
            TypePtr subj_ty = te_.resolve(check_expr(*n.subject, scope));
            bool has_catchall = false;
            bool covered_none = false;
            bool covered_some = false;
            bool covered_true = false;
            bool covered_false = false;
            std::unordered_set<int> covered_tags;

            TypePtr res_ty = nullptr;

            for (auto& arm : n.arms) {
                if (has_catchall) {
                    warnings_.emplace_back(arm.loc, "unreachable match arm (previous arm already matches all remaining cases)");
                }
                auto saved_aliases = scope.var_aliases;
                auto make_slot = [&](const std::string& bname, const TypePtr& bty) -> std::string {
                    std::string slot = "__m" + std::to_string(match_bind_counter_++) + "_" + bname;
                    scope.vars[slot] = bty;
                    scope.var_order.push_back(slot);
                    scope.var_aliases[bname] = {slot, bty};
                    if (scope.is_global) {
                        return "@np_glob_" + mod_states_[cur_mod_].sym_prefix + slot;
                    }
                    return slot;
                };

                bool multi_pat = !arm.alt_patterns.empty();
                auto check_one_pat = [&](MatchPattern& pat) {
                    switch (pat.kind) {
                        case PatternKind::Wildcard:
                            if (!arm.guard) has_catchall = true;
                            break;
                        case PatternKind::NoneLit:
                            if (subj_ty->kind != TypeKind::Optional) {
                                throw CompileError(pat.loc, "'case None' can only match an optional type, got '" +
                                    te_.to_string(subj_ty) + "'");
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
                            if (subj_ty->kind == TypeKind::Bool && !arm.guard) {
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
                            if (multi_pat) {
                                throw CompileError(pat.loc, "variable binding '" + bname + "' is not allowed inside an OR-pattern ('|')");
                            }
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
                                            if (teit != target.enum_keys.end()) pat_ekey = teit->second;
                                            else pat_ekey = resolve_concrete_enum_alias(iit->second.first, iit->second.second, pat.loc);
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
                            if (multi_pat) {
                                for (const auto& b : pat.bindings) {
                                    if (b != "_") {
                                        throw CompileError(pat.loc, "named payload binding '" + b + "' is not allowed inside an OR-pattern ('|'); use '_'");
                                    }
                                }
                            }
                            if (pat.bindings.size() != tv.payload_types.size()) {
                                throw CompileError(pat.loc, "variant '" + tv.name + "' expects " +
                                    std::to_string(tv.payload_types.size()) + " binding(s), got " +
                                    std::to_string(pat.bindings.size()));
                            }
                            pat.resolved_tag = tag;
                            pat.resolved_enum_name = pat_ekey;
                            pat.resolved_binding_names.clear();
                            for (size_t bi = 0; bi < pat.bindings.size(); ++bi) {
                                if (pat.bindings[bi] == "_") {
                                    pat.resolved_binding_names.push_back("");
                                } else {
                                    pat.resolved_binding_names.push_back(make_slot(pat.bindings[bi], tv.payload_types[bi]));
                                }
                            }
                            if (subj_ty->kind == TypeKind::Enum && !arm.guard) {
                                covered_tags.insert(tag);
                            }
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
                                    if (multi_pat) {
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
                };

                check_one_pat(arm.pattern);
                for (auto& ap : arm.alt_patterns) {
                    check_one_pat(ap);
                }
                if (arm.guard) {
                    TypePtr gty = te_.resolve(check_expr(*arm.guard, scope));
                    te_.unify(te_.t_bool(), gty, arm.guard->loc, "match guard must be 'bool'");
                }
                TypePtr vty = te_.resolve(check_expr_with_expected(*arm.value, scope, expected));
                scope.var_aliases = std::move(saved_aliases);

                if (!res_ty) {
                    res_ty = vty;
                } else if (res_ty->kind == TypeKind::Optional && vty->kind != TypeKind::Optional) {
                    unify_or_lift(res_ty, *arm.value, "match expression arm");
                    res_ty = te_.resolve(res_ty);
                } else if (vty->kind == TypeKind::Optional && res_ty->kind != TypeKind::Optional) {
                    res_ty = vty;
                } else {
                    te_.unify(res_ty, vty, arm.value->loc, "all match expression arms must return compatible types");
                    res_ty = te_.resolve(res_ty);
                }
            }

            if (res_ty && res_ty->kind == TypeKind::Optional) {
                for (auto& arm : n.arms) {
                    TypePtr at = te_.resolve(arm.value->inferred_type);
                    if (at && at->kind != TypeKind::Optional) {
                        unify_or_lift(res_ty, *arm.value, "match expression arm");
                    }
                }
            }

            bool exhaustive = has_catchall;
            if (!exhaustive && subj_ty->kind == TypeKind::Enum) {
                const TypedEnum& ten = typed_enums_.at(subj_ty->enum_name);
                exhaustive = (covered_tags.size() == ten.variants.size());
            } else if (!exhaustive && subj_ty->kind == TypeKind::Bool) {
                exhaustive = (covered_true && covered_false);
            } else if (!exhaustive && subj_ty->kind == TypeKind::Optional) {
                exhaustive = (covered_none && covered_some);
            }
            if (!exhaustive) {
                throw CompileError(expr.loc, "match expression must be exhaustive (add a 'case _' fallback arm)");
            }
            return res_ty ? te_.resolve(res_ty) : te_.t_void();
        } else if constexpr (std::is_same_v<T, TryExpr>) {
            if (scope.is_global || !scope.return_type) {
                throw CompileError(expr.loc, "'?' operator can only be used inside a function");
            }
            TypePtr op_ty = te_.resolve(check_expr(*n.operand, scope));
            TypePtr ret_ty = te_.resolve(scope.return_type);
            if (op_ty->kind == TypeKind::Optional) {
                if (ret_ty->kind == TypeKind::TypeVar) {
                    te_.unify(ret_ty, te_.t_optional(te_.fresh_var()), expr.loc, "'?' optional propagation");
                    ret_ty = te_.resolve(scope.return_type);
                }
                if (ret_ty->kind != TypeKind::Optional) {
                    throw CompileError(expr.loc,
                        "'?' on optional type '" + te_.to_string(op_ty) +
                        "' requires enclosing function to return an optional type (got '" +
                        te_.to_string(ret_ty) + "')");
                }
                n.is_optional = true;
                return te_.resolve(op_ty->elem);
            }
            if (op_ty->kind == TypeKind::Enum) {
                const TypedEnum& src_en = typed_enums_.at(op_ty->enum_name);
                auto ok_it = src_en.variant_tags.find("Ok");
                auto err_it = src_en.variant_tags.find("Err");
                if (ok_it == src_en.variant_tags.end() || err_it == src_en.variant_tags.end()) {
                    throw CompileError(expr.loc,
                        "'?' operator requires an optional type or a Result-like enum with Ok(T) and Err(E) variants (got '" +
                        te_.to_string(op_ty) + "')");
                }
                const TypedEnumVariant& ok_var = src_en.variants[ok_it->second];
                const TypedEnumVariant& err_var = src_en.variants[err_it->second];
                if (ok_var.payload_types.size() != 1 || err_var.payload_types.size() != 1) {
                    throw CompileError(expr.loc,
                        "'?' operator requires Ok(T) and Err(E) variants to each have 1 payload field in '" +
                        src_en.display_name + "'");
                }
                if (ret_ty->kind == TypeKind::TypeVar) {
                    te_.unify(ret_ty, op_ty, expr.loc, "'?' Result propagation");
                    ret_ty = te_.resolve(scope.return_type);
                }
                if (ret_ty->kind != TypeKind::Enum) {
                    throw CompileError(expr.loc,
                        "'?' on Result-like enum '" + src_en.display_name +
                        "' requires enclosing function to return a Result-like enum (got '" +
                        te_.to_string(ret_ty) + "')");
                }
                const TypedEnum& ret_en = typed_enums_.at(ret_ty->enum_name);
                auto ret_ok_it = ret_en.variant_tags.find("Ok");
                auto ret_err_it = ret_en.variant_tags.find("Err");
                if (ret_ok_it == ret_en.variant_tags.end() || ret_err_it == ret_en.variant_tags.end() ||
                    ret_en.variants[ret_err_it->second].payload_types.size() != 1) {
                    throw CompileError(expr.loc,
                        "'?' on Result-like enum '" + src_en.display_name +
                        "' requires enclosing function to return a Result-like enum with Ok(T) and Err(E) variants (got '" +
                        ret_en.display_name + "')");
                }
                TypePtr src_err_ty = te_.resolve(err_var.payload_types[0]);
                TypePtr ret_err_ty = te_.resolve(ret_en.variants[ret_err_it->second].payload_types[0]);
                te_.unify(ret_err_ty, src_err_ty, expr.loc, "'?' error type mismatch");
                n.is_optional = false;
                n.src_enum_name = op_ty->enum_name;
                n.src_ok_tag = ok_it->second;
                n.src_err_tag = err_it->second;
                n.err_payload_type = src_err_ty;
                n.ret_enum_name = ret_ty->enum_name;
                n.ret_err_tag = ret_err_it->second;
                return te_.resolve(ok_var.payload_types[0]);
            }
            throw CompileError(expr.loc,
                "'?' operator can only be applied to optional types (T?) or Result-like enums (Ok(T)/Err(E)), got '" +
                te_.to_string(op_ty) + "'");
        } else {
            static_assert(std::is_same_v<T, CallExpr>);
            return check_call(n, expr.loc, scope);
        }
    }, expr.node);

    expr.inferred_type = te_.resolve(result);
    return expr.inferred_type;
}


} // namespace newpy
