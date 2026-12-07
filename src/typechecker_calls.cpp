#include "typechecker.hpp"
#include "parser.hpp"
#include <algorithm>
#include <sstream>

namespace newpy {

TypePtr TypeChecker::check_class_constructor(
    CallExpr& call,
    const std::string& class_key,
    const std::string& display_name,
    const SourceLoc& loc,
    Scope& scope
) {
    const TypedClass& tcls = typed_classes_.at(class_key);
    auto& methods = class_methods_[class_key];
    auto init_it = methods.find("__init__");

    if (init_it != methods.end()) {
        std::vector<TypePtr> arg_types;
        arg_types.push_back(te_.t_class(class_key)); // self
        const FuncDecl& init_decl = *init_it->second;
        int owner_m = class_owner_mod_[class_key];
        if (!call.kwargs.empty()) {
            std::vector<std::string> pnames;
            std::vector<bool> hdef;
            for (size_t i = 1; i < init_decl.params.size(); ++i) {
                pnames.push_back(init_decl.params[i].name);
                hdef.push_back(init_decl.params[i].default_value != nullptr);
            }
            reorder_kwargs(call, pnames, hdef, "constructor '" + display_name + "'", loc);
        }
        auto bit_ctor = class_type_bindings_.find(class_key);
        for (size_t i = 0; i < call.args.size(); ++i) {
            TypePtr exp_ty = nullptr;
            if (i + 1 < init_decl.params.size() && init_decl.params[i + 1].type_annot.has_value()) {
                ModGuard guard(cur_mod_, owner_m);
                TypeParamGuard tp_guard(active_type_params_);
                if (bit_ctor != class_type_bindings_.end()) {
                    for (const auto& [k, v] : bit_ctor->second) active_type_params_[k] = v;
                }
                exp_ty = resolve_annot(*init_decl.params[i + 1].type_annot);
            }
            if (!call.args[i]) {
                ModGuard guard(cur_mod_, owner_m);
                TypeParamGuard tp_guard(active_type_params_);
                if (bit_ctor != class_type_bindings_.end()) {
                    for (const auto& [k, v] : bit_ctor->second) active_type_params_[k] = v;
                }
                call.args[i] = clone_expr(*init_decl.params[i + 1].default_value);
                arg_types.push_back(te_.resolve(check_expr_with_expected(*call.args[i], mod_states_[owner_m].global_scope, exp_ty)));
            } else {
                arg_types.push_back(te_.resolve(check_expr_with_expected(*call.args[i], scope, exp_ty)));
            }
        }
        {
            TypeParamGuard tp_guard(active_type_params_);
            if (bit_ctor != class_type_bindings_.end()) {
                for (const auto& [k, v] : bit_ctor->second) active_type_params_[k] = v;
            }
            fill_default_args(call, init_decl, owner_m, true, arg_types);
        }
        FuncSig sig = instantiate_function(init_decl, owner_m, arg_types, loc, &call.args, true);
        if (te_.resolve(sig.return_type)->kind != TypeKind::Void) {
            throw CompileError(init_it->second->loc, "'__init__' must not return a value");
        }
        call.is_constructor = true;
        call.class_name = class_key;
        call.init_symbol = sig.symbol;
        return te_.t_class(class_key);
    }

    if (!call.kwargs.empty()) {
        std::vector<std::string> fnames;
        std::vector<bool> hdef;
        for (const auto& f : tcls.fields) {
            fnames.push_back(f.name);
            hdef.push_back(f.default_value != nullptr);
        }
        reorder_kwargs(call, fnames, hdef, "constructor '" + display_name + "'", loc);
        for (size_t i = 0; i < call.args.size(); ++i) {
            if (!call.args[i]) {
                call.args[i] = clone_expr(*tcls.fields[i].default_value);
            }
        }
    }

    if (call.args.size() > tcls.fields.size()) {
        throw CompileError(loc, "constructor '" + display_name + "' takes at most " +
            std::to_string(tcls.fields.size()) + " argument(s), got " + std::to_string(call.args.size()));
    }
    for (size_t i = 0; i < call.args.size(); ++i) {
        check_expr_with_expected(*call.args[i], scope, tcls.fields[i].type);
        unify_or_lift(tcls.fields[i].type, *call.args[i],
            "field '" + tcls.fields[i].name + "' of '" + display_name + "'");
    }
    for (size_t i = call.args.size(); i < tcls.fields.size(); ++i) {
        if (!tcls.fields[i].default_value) {
            throw CompileError(loc, "missing required field '" + tcls.fields[i].name +
                "' in constructor call '" + display_name + "'");
        }
    }
    call.is_constructor = true;
    call.class_name = class_key;
    return te_.t_class(class_key);
}

static CallingConv parse_callback_cc(const std::string& raw, const SourceLoc& loc) {
    std::string low;
    low.reserve(raw.size());
    for (char c : raw) low.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    if (low == "c" || low == "cdecl") return CallingConv::C;
    if (low == "stdcall" || low == "winapi") return CallingConv::Stdcall;
    if (low == "fastcall") return CallingConv::Fastcall;
    if (low == "vectorcall") return CallingConv::Vectorcall;
    if (low == "win64") return CallingConv::Win64;
    if (low == "sysv64") return CallingConv::SysV64;
    throw CompileError(loc, "unknown calling convention '" + raw +
        "' (expected one of: C, cdecl, stdcall, winapi, fastcall, vectorcall, win64, sysv64)");
}

TypePtr TypeChecker::check_struct_constructor(
    CallExpr& call,
    const std::string& struct_key,
    const std::string& display_name,
    const SourceLoc& loc,
    Scope& scope
) {
    const TypedStruct& tst = typed_structs_.at(struct_key);
    if (!call.kwargs.empty()) {
        std::vector<std::string> fnames;
        std::vector<bool> hdef;
        for (const auto& f : tst.fields) {
            fnames.push_back(f.name);
            hdef.push_back(true); // structs zero-initialize any omitted field
        }
        reorder_kwargs(call, fnames, hdef, "struct constructor '" + display_name + "'", loc);
    }
    if (call.args.size() > tst.fields.size()) {
        throw CompileError(loc, "struct constructor '" + display_name + "' takes at most " +
            std::to_string(tst.fields.size()) + " argument(s), got " + std::to_string(call.args.size()));
    }
    for (size_t i = 0; i < call.args.size(); ++i) {
        if (!call.args[i]) continue; // omitted gap -> zero-init or default in codegen
        const auto& sf = tst.fields[i];
        TypePtr actual = te_.resolve(check_expr_with_expected(*call.args[i], scope, sf.type));
        if (sf.array_size > 0 && (sf.ffi_kind == FfiType::U8 || sf.ffi_kind == FfiType::I8) &&
            actual->kind == TypeKind::Bytes) {
            // Allowed: copy bytes into fixed u8/i8 array field
        } else {
            te_.unify(sf.type, actual, call.args[i]->loc,
                "field '" + sf.name + "' of struct '" + display_name + "'");
        }
    }
    call.is_struct_constructor = true;
    call.struct_name = struct_key;
    return te_.t_struct(struct_key);
}

std::string TypeChecker::register_callback_trampoline(
    const FuncDecl& decl,
    int owner_mod,
    CallingConv cc,
    const SourceLoc& loc
) {
    if (!is_fully_annotated(decl)) {
        throw CompileError(loc, "fn_ptr() requires '" + decl.name + "' to have explicit type annotations on all parameters");
    }
    ModGuard guard(cur_mod_, owner_mod);
    std::vector<TypePtr> np_params;
    std::vector<FfiTypeSpec> ffi_params;
    for (const auto& p : decl.params) {
        auto [fp, np] = resolve_ffi_annot(*p.type_annot, false);
        ffi_params.push_back(fp);
        np_params.push_back(std::move(np));
    }
    FfiTypeSpec ffi_ret{FfiType::Void, ""};
    TypePtr exp_ret = te_.t_void();
    if (decl.return_annot) {
        auto [fr, nr] = resolve_ffi_annot(*decl.return_annot, true);
        ffi_ret = fr;
        exp_ret = std::move(nr);
    }

    FuncSig sig = instantiate_function(decl, owner_mod, np_params, loc);
    te_.unify(exp_ret, sig.return_type, loc, "callback '" + decl.name + "' return type");

    std::string cache_key = sig.symbol + "#" + std::to_string(static_cast<int>(cc));
    auto it = callback_cache_.find(cache_key);
    if (it != callback_cache_.end()) {
        return it->second;
    }

    std::string cb_sym = "__np_cb_" + std::to_string(callbacks_.size()) + "_" + decl.name;
    TypedCallbackTrampoline cb;
    cb.symbol = cb_sym;
    cb.target_symbol = sig.symbol;
    cb.cc = cc;
    cb.param_types = std::move(np_params);
    cb.ffi_param_types = std::move(ffi_params);
    cb.return_type = te_.resolve(sig.return_type);
    cb.ffi_return_type = ffi_ret;
    callbacks_.push_back(std::move(cb));
    callback_cache_[cache_key] = cb_sym;
    return cb_sym;
}

TypePtr TypeChecker::check_call(CallExpr& call, const SourceLoc& loc, Scope& scope) {
    auto finish_indirect_call = [&](TypePtr callee_ty) -> TypePtr {
        callee_ty = te_.resolve(callee_ty);
        if (callee_ty->kind != TypeKind::Func) {
            throw CompileError(loc, "cannot call value of non-function type '" + te_.to_string(callee_ty) + "'");
        }
        if (call.args.size() != callee_ty->param_types.size()) {
            throw CompileError(loc, "function value expects " +
                std::to_string(callee_ty->param_types.size()) + " argument(s), got " +
                std::to_string(call.args.size()));
        }
        for (size_t i = 0; i < call.args.size(); ++i) {
            check_expr_with_expected(*call.args[i], scope, callee_ty->param_types[i]);
            unify_or_lift(callee_ty->param_types[i], *call.args[i],
                "argument " + std::to_string(i + 1) + " in function call");
        }
        call.is_indirect_call = true;
        return te_.resolve(callee_ty->return_type);
    };

    auto check_decl_args = [&](const FuncDecl& decl, int owner_mod, bool has_self_prepended, TypePtr self_ty,
                               const std::unordered_map<std::string, TypePtr>* explicit_tp = nullptr) {
        if (!call.kwargs.empty()) {
            std::vector<std::string> pnames;
            std::vector<bool> hdef;
            size_t start_p = has_self_prepended ? 1 : 0;
            for (size_t i = start_p; i < decl.params.size(); ++i) {
                pnames.push_back(decl.params[i].name);
                hdef.push_back(decl.params[i].default_value != nullptr);
            }
            reorder_kwargs(call, pnames, hdef, "function '" + decl.name + "'", loc);
        }
        TypeParamGuard arg_tpguard(active_type_params_);
        if (decl.is_method) {
            auto bit = class_type_bindings_.find(decl.owner_class);
            if (bit != class_type_bindings_.end()) {
                for (const auto& [k, v] : bit->second) active_type_params_[k] = v;
            }
        }
        for (const auto& tp : decl.type_params) {
            if (explicit_tp) {
                auto eit = explicit_tp->find(tp);
                if (eit != explicit_tp->end()) {
                    active_type_params_[tp] = eit->second;
                    continue;
                }
            }
            active_type_params_[tp] = te_.fresh_var();
        }
        std::vector<TypePtr> arg_types;
        if (has_self_prepended) arg_types.push_back(self_ty);
        for (size_t i = 0; i < call.args.size(); ++i) {
            size_t pidx = i + (has_self_prepended ? 1 : 0);
            TypePtr exp_ty = nullptr;
            if (pidx < decl.params.size() && decl.params[pidx].type_annot.has_value()) {
                ModGuard guard(cur_mod_, owner_mod);
                bool prev_allow = allow_unresolved_generic_;
                allow_unresolved_generic_ = !decl.type_params.empty();
                exp_ty = decl.is_export
                    ? resolve_ffi_annot(*decl.params[pidx].type_annot, false).second
                    : resolve_annot(*decl.params[pidx].type_annot);
                allow_unresolved_generic_ = prev_allow;
            }
            if (!call.args[i]) {
                // Defaulted gap from keyword argument reordering
                ModGuard guard(cur_mod_, owner_mod);
                call.args[i] = clone_expr(*decl.params[pidx].default_value);
                arg_types.push_back(te_.resolve(check_expr_with_expected(*call.args[i], mod_states_[owner_mod].global_scope, exp_ty)));
            } else {
                arg_types.push_back(te_.resolve(check_expr_with_expected(*call.args[i], scope, exp_ty)));
            }
        }
        fill_default_args(call, decl, owner_mod, has_self_prepended, arg_types);
        return arg_types;
    };

    // Module-qualified call (`mod.func(...)`), enum payload constructor (`Shape.Circle(...)` / `mod.Shape.Circle(...)`), or method/field call
    if (auto* mem = std::get_if<MemberExpr>(&call.callee->node)) {
        // Check enum variant payload constructor first
        auto resolve_enum_key_for_call = [&](const Expr& obj) -> std::string {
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
        if (!mem->type_args.empty()) {
            ekey = resolve_generic_enum_key(*mem->object, mem->type_args, scope, loc);
        } else if (auto* idx_e = std::get_if<IndexExpr>(&mem->object->node)) {
            TypeAnnot ta;
            if (expr_to_type_annot(*idx_e->index, ta)) {
                ekey = resolve_generic_enum_key(*idx_e->object, {ta}, scope, loc);
            }
        }
        if (ekey.empty()) ekey = resolve_enum_key_for_call(*mem->object);
        if (ekey.empty() == false) {
            const TypedEnum& ten = typed_enums_.at(ekey);
            auto vit = ten.variant_tags.find(mem->member);
            if (vit == ten.variant_tags.end()) {
                throw CompileError(loc, "enum '" + ten.display_name + "' has no variant '" + mem->member + "'");
            }
            const TypedEnumVariant& tv = ten.variants[vit->second];
            if (call.args.size() != tv.payload_types.size()) {
                throw CompileError(loc, "enum variant '" + ten.display_name + "." + tv.name + "' expects " +
                    std::to_string(tv.payload_types.size()) + " argument(s), got " + std::to_string(call.args.size()));
            }
            for (size_t i = 0; i < call.args.size(); ++i) {
                check_expr(*call.args[i], scope);
                unify_or_lift(tv.payload_types[i], *call.args[i],
                    "argument " + std::to_string(i + 1) + " of '" + ten.display_name + "." + tv.name + "'");
            }
            call.is_enum_constructor = true;
            call.enum_name = ekey;
            call.enum_tag = vit->second;
            return te_.t_enum(ekey);
        }

        // Check Struct.from_ptr(p) and mod.Struct.from_ptr(p)
        auto resolve_struct_key_for_call = [&](const Expr& obj) -> std::string {
            const auto& cur = mod_states_[cur_mod_];
            if (auto* v = std::get_if<VarExpr>(&obj.node)) {
                auto [var_ty, _] = lookup_var_with_global(v->name, scope);
                if (!var_ty && !scope.var_aliases.count(v->name)) {
                    auto sit = cur.struct_keys.find(v->name);
                    if (sit != cur.struct_keys.end()) return sit->second;
                    auto iit = cur.imported_symbols.find(v->name);
                    if (iit != cur.imported_symbols.end()) cur.used_imported_symbols.insert(v->name);
                    if (iit != cur.imported_symbols.end()) {
                        const auto& target = mod_states_[iit->second.first];
                        auto tsit = target.struct_keys.find(iit->second.second);
                        if (tsit != target.struct_keys.end()) return tsit->second;
                    }
                }
            } else if (auto* inner_mem = std::get_if<MemberExpr>(&obj.node)) {
                if (auto* mod_var = std::get_if<VarExpr>(&inner_mem->object->node)) {
                    auto [var_ty, _] = lookup_var_with_global(mod_var->name, scope);
                    auto ait = cur.module_aliases.find(mod_var->name);
                    if (!var_ty && !scope.var_aliases.count(mod_var->name) && ait != cur.module_aliases.end()) {
                        cur.used_module_aliases.insert(mod_var->name);
                        const auto& target = mod_states_[ait->second];
                        auto tsit = target.struct_keys.find(inner_mem->member);
                        if (tsit != target.struct_keys.end()) return tsit->second;
                    }
                }
            }
            return "";
        };

        std::string skey = resolve_struct_key_for_call(*mem->object);
        if (!skey.empty()) {
            const TypedStruct& tst = typed_structs_.at(skey);
            if (mem->member == "from_ptr") {
                if (call.args.size() != 1) {
                    throw CompileError(loc, "'" + tst.display_name + ".from_ptr()' expects 1 'ptr' argument");
                }
                TypePtr pt = te_.resolve(check_expr_with_expected(*call.args[0], scope, te_.t_ptr()));
                unify_or_lift(te_.t_ptr(), *call.args[0], tst.display_name + ".from_ptr");
                call.is_struct_from_ptr = true;
                call.struct_name = skey;
                return te_.t_struct(skey);
            }
            throw CompileError(loc, "struct '" + tst.display_name + "' has no static method '" + mem->member + "'");
        }

        if (auto* v = std::get_if<VarExpr>(&mem->object->node)) {
            auto [var_ty, _] = lookup_var_with_global(v->name, scope);
            const auto& cur = mod_states_[cur_mod_];
            auto ait = cur.module_aliases.find(v->name);
            if (!var_ty && ait != cur.module_aliases.end()) {
                cur.used_module_aliases.insert(v->name);
                int target_id = ait->second;
                const auto& target = mod_states_[target_id];
                const std::string& sym_name = mem->member;

                if (target.class_keys.count(sym_name)) {
                    return check_class_constructor(call, target.class_keys.at(sym_name), sym_name, loc, scope);
                }
                if (target.generic_classes.count(sym_name)) {
                    const ClassDecl* gcls = target.generic_classes.at(sym_name);
                    if (!call.type_args.empty()) {
                        if (call.type_args.size() != gcls->type_params.size()) {
                            throw CompileError(loc, "generic class '" + sym_name + "' expects " +
                                std::to_string(gcls->type_params.size()) + " type argument(s), got " +
                                std::to_string(call.type_args.size()));
                        }
                        std::vector<TypePtr> targs;
                        targs.reserve(call.type_args.size());
                        for (const auto& ta : call.type_args) targs.push_back(te_.resolve(resolve_annot(ta)));
                        std::string key = instantiate_generic_class(target_id, sym_name, targs, loc);
                        return check_class_constructor(call, key, sym_name, loc, scope);
                    }
                    std::unordered_map<std::string, TypePtr> tv_map;
                    std::vector<TypePtr> inferred_targs;
                    for (const auto& tp : gcls->type_params) {
                        TypePtr tv = te_.fresh_var();
                        tv_map[tp] = tv;
                        inferred_targs.push_back(tv);
                    }
                    TypeParamGuard tp_guard(active_type_params_);
                    active_type_params_ = tv_map;
                    const FuncDecl* init_m = nullptr;
                    for (const auto& m : gcls->methods) {
                        if (m.name == "__init__") { init_m = &m; break; }
                    }
                    for (size_t i = 0; i < call.args.size(); ++i) {
                        TypePtr at = te_.resolve(check_expr(*call.args[i], scope));
                        ModGuard mg(cur_mod_, target_id);
                        if (init_m && i + 1 < init_m->params.size() && init_m->params[i + 1].type_annot.has_value()) {
                            TypePtr pt = resolve_annot(*init_m->params[i + 1].type_annot);
                            te_.unify(pt, at, call.args[i]->loc, "generic constructor '" + sym_name + "'");
                        } else if (!init_m && i < gcls->fields.size() && gcls->fields[i].type_annot.has_value()) {
                            TypePtr ft = resolve_annot(*gcls->fields[i].type_annot);
                            te_.unify(ft, at, call.args[i]->loc, "generic constructor '" + sym_name + "'");
                        }
                    }
                    for (auto& ta : inferred_targs) {
                        ta = te_.resolve(ta);
                        if (te_.contains_typevar(ta)) {
                            throw CompileError(loc, "cannot infer type argument for generic class '" + sym_name + "'");
                        }
                    }
                    std::string key = instantiate_generic_class(target_id, sym_name, inferred_targs, loc);
                    return check_class_constructor(call, key, sym_name, loc, scope);
                }
                if (target.struct_keys.count(sym_name)) {
                    return check_struct_constructor(call, target.struct_keys.at(sym_name), sym_name, loc, scope);
                }
                if (target.extern_funcs.count(sym_name)) {
                    return check_extern_call(call, target.extern_funcs.at(sym_name), loc, scope);
                }
                auto fit = target.func_decls.find(sym_name);
                if (fit != target.func_decls.end()) {
                    const FuncDecl& fd = *fit->second;
                    if (!call.type_args.empty()) {
                        if (call.type_args.size() != fd.type_params.size()) {
                            throw CompileError(loc, "function '" + sym_name + "' expects " +
                                std::to_string(fd.type_params.size()) + " type argument(s), got " +
                                std::to_string(call.type_args.size()));
                        }
                        std::unordered_map<std::string, TypePtr> explicit_tp;
                        for (size_t i = 0; i < fd.type_params.size(); ++i) {
                            explicit_tp[fd.type_params[i]] = te_.resolve(resolve_annot(call.type_args[i]));
                        }
                        std::vector<TypePtr> arg_types = check_decl_args(fd, target_id, false, nullptr, &explicit_tp);
                        FuncSig sig = instantiate_function(fd, target_id, arg_types, loc, &call.args, false, &explicit_tp);
                        call.resolved_callee_symbol = sig.symbol;
                        return te_.resolve(sig.return_type);
                    }
                    std::vector<TypePtr> arg_types = check_decl_args(fd, target_id, false, nullptr);
                    FuncSig sig = instantiate_function(fd, target_id, arg_types, loc, &call.args, false);
                    call.resolved_callee_symbol = sig.symbol;
                    return te_.resolve(sig.return_type);
                }
                throw CompileError(loc, "module '" + target.name + "' has no function or class '" + sym_name + "'");
            }
        }

        TypePtr obj_ty = te_.resolve(check_expr(*mem->object, scope));
        if (call.is_optional_chain) {
            if (obj_ty->kind != TypeKind::Optional) {
                throw CompileError(loc, "optional chaining '?.' requires an optional type 'T?', got '" + te_.to_string(obj_ty) + "'");
            }
            obj_ty = te_.resolve(obj_ty->elem);
        }
        auto wrap_opt_call = [&](TypePtr rty) -> TypePtr {
            rty = te_.resolve(rty);
            if (!call.is_optional_chain) return rty;
            if (rty->kind == TypeKind::Void) return rty;
            if (rty->kind == TypeKind::Optional) { call.opt_chain_already_optional = true; return rty; }
            return te_.t_optional(rty);
        };

        if (obj_ty->kind == TypeKind::List) {
            return wrap_opt_call(check_list_method(call, *mem, obj_ty, loc, scope));
        }

        if (obj_ty->kind == TypeKind::Set) {
            call.is_builtin = true;
            TypePtr elem_ty = te_.resolve(obj_ty->elem);
            if (mem->member == "add") {
                if (call.args.size() != 1) throw CompileError(loc, "'set.add' expects 1 argument");
                TypePtr at = check_expr(*call.args[0], scope);
                te_.unify(elem_ty, at, call.args[0]->loc, "set.add");
                validate_dict_key_type(elem_ty, call.args[0]->loc);
                call.builtin_name = "set_add";
                return te_.t_void();
            }
            if (mem->member == "remove") {
                if (call.args.size() != 1) throw CompileError(loc, "'set.remove' expects 1 argument");
                TypePtr at = check_expr(*call.args[0], scope);
                te_.unify(elem_ty, at, call.args[0]->loc, "set.remove");
                call.builtin_name = "set_remove";
                return te_.t_void();
            }
            if (mem->member == "discard") {
                if (call.args.size() != 1) throw CompileError(loc, "'set.discard' expects 1 argument");
                TypePtr at = check_expr(*call.args[0], scope);
                te_.unify(elem_ty, at, call.args[0]->loc, "set.discard");
                call.builtin_name = "set_discard";
                return te_.t_void();
            }
            if (mem->member == "clear") {
                if (!call.args.empty()) throw CompileError(loc, "'set.clear' takes 0 arguments");
                call.builtin_name = "set_clear";
                return te_.t_void();
            }
            if (mem->member == "to_list") {
                if (!call.args.empty()) throw CompileError(loc, "'set.to_list' takes 0 arguments");
                call.builtin_name = "set_to_list";
                return te_.t_list(elem_ty);
            }
            if (mem->member == "union" || mem->member == "intersection" || mem->member == "difference") {
                if (call.args.size() != 1) throw CompileError(loc, "'set." + mem->member + "' expects 1 argument");
                TypePtr ot = check_expr(*call.args[0], scope);
                te_.unify(te_.t_set(elem_ty), ot, call.args[0]->loc, "set." + mem->member);
                call.builtin_name = "set_" + mem->member;
                return te_.t_set(te_.resolve(elem_ty));
            }
            throw CompileError(loc, "set has no method '" + mem->member + "'" +
                suggest_closest(mem->member, {"add", "remove", "discard", "clear", "len", "copy", "to_list", "union", "intersection", "difference"}));
        }

        if (obj_ty->kind == TypeKind::Dict) {
            return wrap_opt_call(check_dict_method(call, *mem, obj_ty, loc, scope));
        }

        if (obj_ty->kind == TypeKind::Str) {
            return wrap_opt_call(check_str_method(call, *mem, loc, scope));
        }

        if (obj_ty->kind == TypeKind::Bytes) {
            return wrap_opt_call(check_bytes_method(call, *mem, loc, scope));
        }

        if (obj_ty->kind == TypeKind::Struct) {
            if (mem->member == "copy") {
                call.is_builtin = true;
                call.is_method_call = true;
                call.struct_name = obj_ty->struct_name;
                if (!call.args.empty()) {
                    throw CompileError(loc, "'" + typed_structs_.at(obj_ty->struct_name).display_name + ".copy()' takes 0 arguments");
                }
                call.builtin_name = "struct_copy";
                return wrap_opt_call(obj_ty);
            }
            if (mem->member == "write_to") {
                call.is_builtin = true;
                call.is_method_call = true;
                call.struct_name = obj_ty->struct_name;
                if (call.args.size() != 1) {
                    throw CompileError(loc, "'" + typed_structs_.at(obj_ty->struct_name).display_name + ".write_to()' expects 1 'ptr' argument");
                }
                check_expr_with_expected(*call.args[0], scope, te_.t_ptr());
                unify_or_lift(te_.t_ptr(), *call.args[0], "struct.write_to");
                call.builtin_name = "struct_write_to";
                return te_.t_void();
            }
            auto smit = struct_methods_[obj_ty->struct_name].find(mem->member);
            if (smit != struct_methods_[obj_ty->struct_name].end()) {
                const FuncDecl* mdecl = smit->second;
                int owner_m = struct_owner_mod_[obj_ty->struct_name];
                std::unordered_map<std::string, TypePtr> explicit_tp;
                if (!call.type_args.empty()) {
                    if (call.type_args.size() != mdecl->type_params.size()) {
                        throw CompileError(loc, "method '" + mem->member + "' expects " +
                            std::to_string(mdecl->type_params.size()) + " type argument(s), got " +
                            std::to_string(call.type_args.size()));
                    }
                    for (size_t i = 0; i < mdecl->type_params.size(); ++i) {
                        explicit_tp[mdecl->type_params[i]] = te_.resolve(resolve_annot(call.type_args[i]));
                    }
                }
                const auto* tp_ptr = explicit_tp.empty() ? nullptr : &explicit_tp;
                std::vector<TypePtr> arg_types = check_decl_args(*mdecl, owner_m, true, obj_ty, tp_ptr);
                FuncSig sig = instantiate_function(*mdecl, owner_m, arg_types, loc, &call.args, true, tp_ptr);
                call.is_method_call = true;
                call.resolved_callee_symbol = sig.symbol;
                return wrap_opt_call(sig.return_type);
            }
            throw CompileError(loc, "struct '" + typed_structs_.at(obj_ty->struct_name).display_name + "' has no method '" + mem->member + "'");
        }

        if (obj_ty->kind == TypeKind::Enum) {
            auto emit = enum_methods_[obj_ty->enum_name].find(mem->member);
            if (emit != enum_methods_[obj_ty->enum_name].end()) {
                const FuncDecl* mdecl = emit->second;
                int owner_m = enum_owner_mod_[obj_ty->enum_name];
                std::unordered_map<std::string, TypePtr> explicit_tp;
                if (!call.type_args.empty()) {
                    if (call.type_args.size() != mdecl->type_params.size()) {
                        throw CompileError(loc, "method '" + mem->member + "' expects " +
                            std::to_string(mdecl->type_params.size()) + " type argument(s), got " +
                            std::to_string(call.type_args.size()));
                    }
                    for (size_t i = 0; i < mdecl->type_params.size(); ++i) {
                        explicit_tp[mdecl->type_params[i]] = te_.resolve(resolve_annot(call.type_args[i]));
                    }
                }
                const auto* tp_ptr = explicit_tp.empty() ? nullptr : &explicit_tp;
                std::vector<TypePtr> arg_types = check_decl_args(*mdecl, owner_m, true, obj_ty, tp_ptr);
                FuncSig sig = instantiate_function(*mdecl, owner_m, arg_types, loc, &call.args, true, tp_ptr);
                call.is_method_call = true;
                call.resolved_callee_symbol = sig.symbol;
                return wrap_opt_call(sig.return_type);
            }
            std::vector<std::string> ecands;
            for (const auto& kv : enum_methods_[obj_ty->enum_name]) ecands.push_back(kv.first);
            throw CompileError(loc, "enum '" + typed_enums_.at(obj_ty->enum_name).display_name + "' has no method '" + mem->member + "'" +
                suggest_closest(mem->member, ecands));
        }

        if (obj_ty->kind == TypeKind::Class) {
            auto mit = class_methods_[obj_ty->class_name].find(mem->member);
            if (mit != class_methods_[obj_ty->class_name].end()) {
                const FuncDecl* mdecl = mit->second;
                int owner_m = class_owner_mod_[obj_ty->class_name];
                std::unordered_map<std::string, TypePtr> explicit_tp;
                if (!call.type_args.empty()) {
                    if (call.type_args.size() != mdecl->type_params.size()) {
                        throw CompileError(loc, "method '" + mem->member + "' expects " +
                            std::to_string(mdecl->type_params.size()) + " type argument(s), got " +
                            std::to_string(call.type_args.size()));
                    }
                    for (size_t i = 0; i < mdecl->type_params.size(); ++i) {
                        explicit_tp[mdecl->type_params[i]] = te_.resolve(resolve_annot(call.type_args[i]));
                    }
                }
                const auto* tp_ptr = explicit_tp.empty() ? nullptr : &explicit_tp;
                std::vector<TypePtr> arg_types = check_decl_args(*mdecl, owner_m, true, obj_ty, tp_ptr);
                FuncSig sig = instantiate_function(*mdecl, owner_m, arg_types, loc, &call.args, true, tp_ptr);
                call.is_method_call = true;
                call.resolved_callee_symbol = sig.symbol;
                return wrap_opt_call(sig.return_type);
            }
            const TypedClass& tcls = typed_classes_.at(obj_ty->class_name);
            for (size_t i = 0; i < tcls.fields.size(); ++i) {
                if (tcls.fields[i].name == mem->member) {
                    mem->field_index = static_cast<int>(i);
                    call.callee->inferred_type = tcls.fields[i].type;
                    return finish_indirect_call(tcls.fields[i].type);
                }
            }
            std::vector<std::string> mcands;
            for (const auto& kv : class_methods_[obj_ty->class_name]) mcands.push_back(kv.first);
            for (const auto& f : tcls.fields) mcands.push_back(f.name);
            throw CompileError(loc, "class '" + tcls.display_name + "' has no method or field '" + mem->member + "'" +
                suggest_closest(mem->member, mcands));
        }

        throw CompileError(loc, "type '" + te_.to_string(obj_ty) + "' has no method '" + mem->member + "'");
    }

    // Check indirect call on arbitrary non-VarExpr callee (e.g. (fn(x: int) => x + 1)(5), funcs[0](10), make_adder(5)(10))
    auto* var = std::get_if<VarExpr>(&call.callee->node);
    if (!var) {
        TypePtr callee_ty = te_.resolve(check_expr(*call.callee, scope));
        return finish_indirect_call(callee_ty);
    }

    const std::string& name = var->name;

    // 1. Built-in functions
    static const std::vector<std::string> builtins = {
        "print", "len", "str", "int", "float", "bool", "abs", "min", "max", "sqrt", "assert",
        "sum", "any", "all", "reversed", "enumerate", "zip", "map", "filter", "sort", "args", "input", "read_file", "write_file",
        "file_exists", "exit", "gc_collect", "gc_stats", "null_ptr",
        "bytes", "set", "bytes_from_hex", "chr", "ord", "__fmt", "sizeof", "addr_of", "fn_ptr"
    };
    if (std::find(builtins.begin(), builtins.end(), name) != builtins.end()) {
        return check_builtin_call(call, name, loc, scope);
    }

    // 2. Local / captured / global variable holding a first-class function
    VarLookupResult vres = lookup_var_recursive(name, scope);
    if (vres.type) {
        scope.used_vars.insert(name);
        if (!vres.local_name.empty()) scope.used_vars.insert(vres.local_name);
        var->resolved_global_symbol = vres.global_sym;
        var->resolved_local_name = vres.local_name;
        var->unwrap_optional = vres.unwrap_optional;
        call.callee->inferred_type = vres.type;
        return finish_indirect_call(vres.type);
    }

    const auto& cur = mod_states_[cur_mod_];

    // 3. Local module class or struct constructor
    if (cur.class_keys.count(name)) {
        return check_class_constructor(call, cur.class_keys.at(name), name, loc, scope);
    }
    if (cur.generic_classes.count(name)) {
        const ClassDecl* gcls = cur.generic_classes.at(name);
        if (!call.type_args.empty()) {
            if (call.type_args.size() != gcls->type_params.size()) {
                throw CompileError(loc, "generic class '" + name + "' expects " +
                    std::to_string(gcls->type_params.size()) + " type argument(s), got " +
                    std::to_string(call.type_args.size()));
            }
            std::vector<TypePtr> targs;
            targs.reserve(call.type_args.size());
            for (const auto& ta : call.type_args) targs.push_back(te_.resolve(resolve_annot(ta)));
            std::string key = instantiate_generic_class(cur_mod_, name, targs, loc);
            return check_class_constructor(call, key, name, loc, scope);
        }
        TypeParamGuard tpguard(active_type_params_);
        std::vector<TypePtr> inferred_targs;
        for (const auto& tp : gcls->type_params) {
            TypePtr tv = te_.fresh_var();
            active_type_params_[tp] = tv;
            inferred_targs.push_back(tv);
        }
        // Infer type params from __init__ or field annotations
        const FuncDecl* init_m = nullptr;
        for (const auto& m : gcls->methods) {
            if (m.name == "__init__") { init_m = &m; break; }
        }
        for (size_t i = 0; i < call.args.size(); ++i) {
            TypePtr at = te_.resolve(check_expr(*call.args[i], scope));
            if (init_m && i + 1 < init_m->params.size() && init_m->params[i + 1].type_annot.has_value()) {
                TypePtr pt = resolve_annot(*init_m->params[i + 1].type_annot);
                te_.unify(pt, at, call.args[i]->loc, "generic constructor '" + name + "'");
            } else if (!init_m && i < gcls->fields.size() && gcls->fields[i].type_annot.has_value()) {
                TypePtr ft = resolve_annot(*gcls->fields[i].type_annot);
                te_.unify(ft, at, call.args[i]->loc, "generic constructor '" + name + "'");
            }
        }
        for (auto& ta : inferred_targs) {
            ta = te_.resolve(ta);
            if (te_.contains_typevar(ta)) {
                throw CompileError(loc, "cannot infer type argument for generic class '" + name + "'");
            }
        }
        std::string key = instantiate_generic_class(cur_mod_, name, inferred_targs, loc);
        return check_class_constructor(call, key, name, loc, scope);
    }
    auto imp_gc_call = cur.imported_symbols.find(name);
    if (imp_gc_call != cur.imported_symbols.end()) cur.used_imported_symbols.insert(name);
    if (imp_gc_call != cur.imported_symbols.end()) {
        int tid = imp_gc_call->second.first;
        const std::string& orig = imp_gc_call->second.second;
        if (mod_states_[tid].generic_classes.count(orig)) {
            const ClassDecl* gcls = mod_states_[tid].generic_classes.at(orig);
            if (!call.type_args.empty()) {
                if (call.type_args.size() != gcls->type_params.size()) {
                    throw CompileError(loc, "generic class '" + name + "' expects " +
                        std::to_string(gcls->type_params.size()) + " type argument(s), got " +
                        std::to_string(call.type_args.size()));
                }
                std::vector<TypePtr> targs;
                targs.reserve(call.type_args.size());
                for (const auto& ta : call.type_args) targs.push_back(te_.resolve(resolve_annot(ta)));
                std::string key = instantiate_generic_class(tid, orig, targs, loc);
                return check_class_constructor(call, key, name, loc, scope);
            }
            std::unordered_map<std::string, TypePtr> tv_map;
            std::vector<TypePtr> inferred_targs;
            for (const auto& tp : gcls->type_params) {
                TypePtr tv = te_.fresh_var();
                tv_map[tp] = tv;
                inferred_targs.push_back(tv);
            }
            TypeParamGuard tp_guard(active_type_params_);
            active_type_params_ = tv_map;
            const FuncDecl* init_m = nullptr;
            for (const auto& m : gcls->methods) {
                if (m.name == "__init__") { init_m = &m; break; }
            }
            for (size_t i = 0; i < call.args.size(); ++i) {
                TypePtr at = te_.resolve(check_expr(*call.args[i], scope));
                ModGuard mg(cur_mod_, tid);
                if (init_m && i + 1 < init_m->params.size() && init_m->params[i + 1].type_annot.has_value()) {
                    TypePtr pt = resolve_annot(*init_m->params[i + 1].type_annot);
                    te_.unify(pt, at, call.args[i]->loc, "generic constructor '" + name + "'");
                } else if (!init_m && i < gcls->fields.size() && gcls->fields[i].type_annot.has_value()) {
                    TypePtr ft = resolve_annot(*gcls->fields[i].type_annot);
                    te_.unify(ft, at, call.args[i]->loc, "generic constructor '" + name + "'");
                }
            }
            for (auto& ta : inferred_targs) {
                ta = te_.resolve(ta);
                if (te_.contains_typevar(ta)) {
                    throw CompileError(loc, "cannot infer type argument for generic class '" + name + "'");
                }
            }
            std::string key = instantiate_generic_class(tid, orig, inferred_targs, loc);
            return check_class_constructor(call, key, name, loc, scope);
        }
    }
    if (cur.struct_keys.count(name)) {
        return check_struct_constructor(call, cur.struct_keys.at(name), name, loc, scope);
    }

    // 4. Local module extern C / DLL function
    if (cur.extern_funcs.count(name)) {
        return check_extern_call(call, cur.extern_funcs.at(name), loc, scope);
    }

    // 5. Local module user-defined function
    auto fit = cur.func_decls.find(name);
    if (fit != cur.func_decls.end()) {
        if (!call.type_args.empty()) {
            const FuncDecl& fd = *fit->second;
            if (call.type_args.size() != fd.type_params.size()) {
                throw CompileError(loc, "function '" + name + "' expects " +
                    std::to_string(fd.type_params.size()) + " type argument(s), got " +
                    std::to_string(call.type_args.size()));
            }
            std::unordered_map<std::string, TypePtr> explicit_tp;
            for (size_t i = 0; i < fd.type_params.size(); ++i) {
                explicit_tp[fd.type_params[i]] = te_.resolve(resolve_annot(call.type_args[i]));
            }
            std::vector<TypePtr> arg_types = check_decl_args(fd, cur_mod_, false, nullptr, &explicit_tp);
            FuncSig sig = instantiate_function(fd, cur_mod_, arg_types, loc, &call.args, false, &explicit_tp);
            call.resolved_callee_symbol = sig.symbol;
            return te_.resolve(sig.return_type);
        }
        std::vector<TypePtr> arg_types = check_decl_args(*fit->second, cur_mod_, false, nullptr);
        FuncSig sig = instantiate_function(*fit->second, cur_mod_, arg_types, loc, &call.args, false);
        call.resolved_callee_symbol = sig.symbol;
        return te_.resolve(sig.return_type);
    }

    // 6. Symbol imported via `from mod import name`
    auto iit = cur.imported_symbols.find(name);
    if (iit != cur.imported_symbols.end()) cur.used_imported_symbols.insert(name);
    if (iit != cur.imported_symbols.end()) {
        int target_id = iit->second.first;
        const std::string& orig = iit->second.second;
        const auto& target = mod_states_[target_id];

        if (target.class_keys.count(orig)) {
            return check_class_constructor(call, target.class_keys.at(orig), orig, loc, scope);
        }
        if (target.struct_keys.count(orig)) {
            return check_struct_constructor(call, target.struct_keys.at(orig), orig, loc, scope);
        }
        if (target.extern_funcs.count(orig)) {
            return check_extern_call(call, target.extern_funcs.at(orig), loc, scope);
        }
        auto tfit = target.func_decls.find(orig);
        if (tfit != target.func_decls.end()) {
            std::vector<TypePtr> arg_types = check_decl_args(*tfit->second, target_id, false, nullptr);
            FuncSig sig = instantiate_function(*tfit->second, target_id, arg_types, loc, &call.args, false);
            call.resolved_callee_symbol = sig.symbol;
            return te_.resolve(sig.return_type);
        }
    }

    throw CompileError(loc, "undefined function '" + name + "'");
}

void TypeChecker::fill_default_args(
    CallExpr& call,
    const FuncDecl& decl,
    int owner_m,
    bool has_self_prepended,
    std::vector<TypePtr>& arg_types
) {
    size_t start_pidx = call.args.size() + (has_self_prepended ? 1 : 0);
    for (size_t pidx = start_pidx; pidx < decl.params.size(); ++pidx) {
        if (!decl.params[pidx].default_value) break;
        ModGuard guard(cur_mod_, owner_m);
        TypePtr exp_ty = nullptr;
        if (decl.params[pidx].type_annot.has_value()) {
            exp_ty = decl.is_export
                ? resolve_ffi_annot(*decl.params[pidx].type_annot, false).second
                : resolve_annot(*decl.params[pidx].type_annot);
        }
        ExprPtr def_copy = clone_expr(*decl.params[pidx].default_value);
        TypePtr dt = te_.resolve(check_expr_with_expected(*def_copy, mod_states_[owner_m].global_scope, exp_ty));
        arg_types.push_back(dt);
        call.args.push_back(std::move(def_copy));
    }
}

TypePtr TypeChecker::check_bytes_method(
    CallExpr& call,
    MemberExpr& mem,
    const SourceLoc& loc,
    Scope& scope
) {
    call.is_builtin = true;
    call.is_method_call = true;

    if (mem.member == "append") {
        if (call.args.size() != 1) throw CompileError(loc, "'bytes.append' expects 1 argument");
        te_.unify(te_.t_int(), check_expr(*call.args[0], scope), call.args[0]->loc, "bytes.append");
        call.builtin_name = "bytes_append";
        return te_.t_void();
    }
    if (mem.member == "extend") {
        if (call.args.size() != 1) throw CompileError(loc, "'bytes.extend' expects 1 argument");
        te_.unify(te_.t_bytes(), check_expr(*call.args[0], scope), call.args[0]->loc, "bytes.extend");
        call.builtin_name = "bytes_extend";
        return te_.t_void();
    }
    if (mem.member == "to_str") {
        if (!call.args.empty()) throw CompileError(loc, "'bytes.to_str' takes 0 arguments");
        call.builtin_name = "bytes_to_str";
        return te_.t_str();
    }
    if (mem.member == "to_hex") {
        if (!call.args.empty()) throw CompileError(loc, "'bytes.to_hex' takes 0 arguments");
        call.builtin_name = "bytes_to_hex";
        return te_.t_str();
    }
    if (mem.member == "ptr") {
        if (!call.args.empty()) throw CompileError(loc, "'bytes.ptr' takes 0 arguments");
        call.builtin_name = "bytes_ptr";
        return te_.t_ptr();
    }
    if (mem.member == "len") {
        if (!call.args.empty()) throw CompileError(loc, "'bytes.len' takes 0 arguments");
        call.builtin_name = "bytes_len";
        return te_.t_int();
    }
    throw CompileError(loc, "bytes has no method '" + mem.member + "'" +
        suggest_closest(mem.member, {"append", "extend", "to_str", "to_hex", "ptr", "len"}));
}

TypePtr TypeChecker::check_extern_call(
    CallExpr& call,
    const TypedExternFunc& ext,
    const SourceLoc& loc,
    Scope& scope
) {
    if (call.args.size() != ext.param_types.size()) {
        throw CompileError(loc, "extern function '" + ext.name + "' expects " +
            std::to_string(ext.param_types.size()) + " argument(s), got " + std::to_string(call.args.size()));
    }
    for (size_t i = 0; i < call.args.size(); ++i) {
        check_expr_with_expected(*call.args[i], scope, ext.param_types[i]);
        unify_or_lift(ext.param_types[i], *call.args[i], "extern call '" + ext.name + "'");
    }
    call.is_extern_call = true;
    call.extern_key = ext.key;
    call.resolved_callee_symbol = ext.thunk_symbol;
    return ext.return_type;
}

TypePtr TypeChecker::check_list_method(
    CallExpr& call,
    MemberExpr& mem,
    TypePtr list_ty,
    const SourceLoc& loc,
    Scope& scope
) {
    call.is_builtin = true;
    call.is_method_call = true;

    if (mem.member == "append") {
        if (call.args.size() != 1) {
            throw CompileError(loc, "'list.append' expects 1 argument");
        }
        check_expr(*call.args[0], scope);
        unify_or_lift(list_ty->elem, *call.args[0], "list.append");
        call.builtin_name = "list_append";
        return te_.t_void();
    }
    if (mem.member == "pop") {
        if (!call.args.empty()) {
            throw CompileError(loc, "'list.pop' takes 0 arguments");
        }
        call.builtin_name = "list_pop";
        return te_.resolve(list_ty->elem);
    }
    if (mem.member == "clear") {
        if (!call.args.empty()) {
            throw CompileError(loc, "'list.clear' takes 0 arguments");
        }
        call.builtin_name = "list_clear";
        return te_.t_void();
    }
    if (mem.member == "extend") {
        if (call.args.size() != 1) {
            throw CompileError(loc, "'list.extend' expects 1 argument");
        }
        TypePtr other_ty = check_expr(*call.args[0], scope);
        te_.unify(te_.t_list(list_ty->elem), other_ty, call.args[0]->loc, "list.extend");
        call.builtin_name = "list_extend";
        return te_.t_void();
    }
    if (mem.member == "len") {
        if (!call.args.empty()) {
            throw CompileError(loc, "'list.len' takes 0 arguments");
        }
        call.builtin_name = "list_len";
        return te_.t_int();
    }
    if (mem.member == "reverse") {
        if (!call.args.empty()) {
            throw CompileError(loc, "'list.reverse' takes 0 arguments");
        }
        call.builtin_name = "list_reverse";
        return te_.t_void();
    }
    if (mem.member == "clear") {
        if (!call.args.empty()) {
            throw CompileError(loc, "'list.clear' takes 0 arguments");
        }
        call.builtin_name = "list_clear";
        return te_.t_void();
    }
    if (mem.member == "insert") {
        if (call.args.size() != 2) {
            throw CompileError(loc, "'list.insert' expects 2 arguments: insert(index, value)");
        }
        te_.unify(te_.t_int(), check_expr(*call.args[0], scope), call.args[0]->loc, "list.insert index");
        check_expr(*call.args[1], scope);
        unify_or_lift(list_ty->elem, *call.args[1], "list.insert value");
        call.builtin_name = "list_insert";
        return te_.t_void();
    }
    if (mem.member == "index") {
        if (call.args.size() != 1) {
            throw CompileError(loc, "'list.index' expects 1 argument");
        }
        check_expr(*call.args[0], scope);
        unify_or_lift(list_ty->elem, *call.args[0], "list.index value");
        call.builtin_name = "list_index";
        return te_.t_int();
    }
    if (mem.member == "copy") {
        if (!call.args.empty()) {
            throw CompileError(loc, "'list.copy' takes 0 arguments");
        }
        call.builtin_name = "list_copy";
        return te_.t_list(te_.resolve(list_ty->elem));
    }
    if (mem.member == "extend") {
        if (call.args.size() != 1) {
            throw CompileError(loc, "'list.extend' expects 1 argument");
        }
        TypePtr other_ty = te_.resolve(check_expr(*call.args[0], scope));
        if (other_ty->kind != TypeKind::List) {
            throw CompileError(call.args[0]->loc, "'list.extend' expects a list argument, got '" + te_.to_string(other_ty) + "'");
        }
        te_.unify(list_ty->elem, other_ty->elem, call.args[0]->loc, "list.extend");
        call.builtin_name = "list_extend";
        return te_.t_void();
    }
    if (mem.member == "sort") {
        if (call.args.size() > 1) {
            throw CompileError(loc, "'list.sort' expects 0 or 1 argument (optional key function)");
        }
        TypePtr elem_ty = te_.resolve(list_ty->elem);
        if (te_.contains_typevar(elem_ty)) {
            throw CompileError(loc, "cannot sort list with unknown element type");
        }
        if (call.args.empty()) {
            validate_comparable_sort_key(elem_ty, loc);
        } else {
            TypePtr exp_fn = te_.t_func({elem_ty}, te_.fresh_var());
            TypePtr fn_ty = te_.resolve(check_expr_with_expected(*call.args[0], scope, exp_fn));
            if (fn_ty->kind != TypeKind::Func || fn_ty->param_types.size() != 1) {
                throw CompileError(call.args[0]->loc, "'list.sort' key must be a 1-argument function, got '" +
                    te_.to_string(fn_ty) + "'");
            }
            te_.unify(elem_ty, fn_ty->param_types[0], call.args[0]->loc, "list.sort key parameter");
            validate_comparable_sort_key(fn_ty->return_type, call.args[0]->loc);
        }
        call.builtin_name = "list_sort";
        return te_.t_void();
    }
    throw CompileError(loc, "list has no method '" + mem.member + "'" +
        suggest_closest(mem.member, {"append", "pop", "clear", "extend", "len", "reverse", "copy", "sort"}));
}

TypePtr TypeChecker::check_dict_method(
    CallExpr& call,
    MemberExpr& mem,
    TypePtr dict_ty,
    const SourceLoc& loc,
    Scope& scope
) {
    call.is_builtin = true;
    call.is_method_call = true;

    if (mem.member == "keys") {
        if (!call.args.empty()) {
            throw CompileError(loc, "'dict.keys' takes 0 arguments");
        }
        call.builtin_name = "dict_keys";
        return te_.t_list(te_.resolve(dict_ty->key_type));
    }
    if (mem.member == "clear") {
        if (!call.args.empty()) {
            throw CompileError(loc, "'dict.clear' takes 0 arguments");
        }
        call.builtin_name = "dict_clear";
        return te_.t_void();
    }
    if (mem.member == "values") {
        if (!call.args.empty()) {
            throw CompileError(loc, "'dict.values' takes 0 arguments");
        }
        call.builtin_name = "dict_values";
        return te_.t_list(te_.resolve(dict_ty->val_type));
    }
    if (mem.member == "pop") {
        if (call.args.size() != 1) {
            throw CompileError(loc, "'dict.pop' expects 1 argument");
        }
        TypePtr kty = check_expr(*call.args[0], scope);
        te_.unify(dict_ty->key_type, kty, call.args[0]->loc, "dict.pop key");
        validate_dict_key_type(dict_ty->key_type, call.args[0]->loc);
        call.builtin_name = "dict_pop";
        return te_.resolve(dict_ty->val_type);
    }
    if (mem.member == "get") {
        if (call.args.size() != 2) {
            throw CompileError(loc, "'dict.get' expects 2 arguments: get(key, default)");
        }
        TypePtr kty = check_expr(*call.args[0], scope);
        te_.unify(dict_ty->key_type, kty, call.args[0]->loc, "dict.get key");
        validate_dict_key_type(dict_ty->key_type, call.args[0]->loc);
        check_expr(*call.args[1], scope);
        unify_or_lift(dict_ty->val_type, *call.args[1], "dict.get default");
        call.builtin_name = "dict_get";
        return te_.resolve(dict_ty->val_type);
    }
    if (mem.member == "len") {
        if (!call.args.empty()) {
            throw CompileError(loc, "'dict.len' takes 0 arguments");
        }
        call.builtin_name = "dict_len";
        return te_.t_int();
    }
    if (mem.member == "update") {
        if (call.args.size() != 1) {
            throw CompileError(loc, "'dict.update' expects 1 argument");
        }
        TypePtr other_ty = te_.resolve(check_expr(*call.args[0], scope));
        te_.unify(te_.t_dict(dict_ty->key_type, dict_ty->val_type), other_ty, call.args[0]->loc, "dict.update");
        call.builtin_name = "dict_update";
        return te_.t_void();
    }
    if (mem.member == "setdefault") {
        if (call.args.size() != 2) {
            throw CompileError(loc, "'dict.setdefault' expects 2 arguments: setdefault(key, default)");
        }
        TypePtr kty = check_expr(*call.args[0], scope);
        te_.unify(dict_ty->key_type, kty, call.args[0]->loc, "dict.setdefault key");
        validate_dict_key_type(dict_ty->key_type, call.args[0]->loc);
        check_expr(*call.args[1], scope);
        unify_or_lift(dict_ty->val_type, *call.args[1], "dict.setdefault default");
        call.builtin_name = "dict_setdefault";
        return te_.resolve(dict_ty->val_type);
    }
    if (mem.member == "items") {
        if (!call.args.empty()) {
            throw CompileError(loc, "'dict.items' takes 0 arguments");
        }
        call.builtin_name = "dict_items";
        return te_.t_list(te_.t_tuple({te_.resolve(dict_ty->key_type), te_.resolve(dict_ty->val_type)}));
    }
    throw CompileError(loc, "dict has no method '" + mem.member + "'" +
        suggest_closest(mem.member, {"keys", "values", "items", "get", "pop", "clear", "len"}));
}

TypePtr TypeChecker::check_str_method(
    CallExpr& call,
    MemberExpr& mem,
    const SourceLoc& loc,
    Scope& scope
) {
    call.is_builtin = true;
    call.is_method_call = true;

    if (mem.member == "strip") {
        if (!call.args.empty()) throw CompileError(loc, "'str.strip' takes 0 arguments");
        call.builtin_name = "str_strip";
        return te_.t_str();
    }
    if (mem.member == "upper") {
        if (!call.args.empty()) throw CompileError(loc, "'str.upper' takes 0 arguments");
        call.builtin_name = "str_upper";
        return te_.t_str();
    }
    if (mem.member == "lower") {
        if (!call.args.empty()) throw CompileError(loc, "'str.lower' takes 0 arguments");
        call.builtin_name = "str_lower";
        return te_.t_str();
    }
    if (mem.member == "isalnum") {
        if (!call.args.empty()) throw CompileError(loc, "'str.isalnum' takes 0 arguments");
        call.builtin_name = "str_isalnum";
        return te_.t_bool();
    }
    if (mem.member == "isspace") {
        if (!call.args.empty()) throw CompileError(loc, "'str.isspace' takes 0 arguments");
        call.builtin_name = "str_isspace";
        return te_.t_bool();
    }
    if (mem.member == "removeprefix") {
        if (call.args.size() != 1) throw CompileError(loc, "'str.removeprefix' expects 1 argument");
        te_.unify(te_.t_str(), check_expr(*call.args[0], scope), call.args[0]->loc, "str.removeprefix");
        call.builtin_name = "str_removeprefix";
        return te_.t_str();
    }
    if (mem.member == "removesuffix") {
        if (call.args.size() != 1) throw CompileError(loc, "'str.removesuffix' expects 1 argument");
        te_.unify(te_.t_str(), check_expr(*call.args[0], scope), call.args[0]->loc, "str.removesuffix");
        call.builtin_name = "str_removesuffix";
        return te_.t_str();
    }
    if (mem.member == "startswith") {
        if (call.args.size() != 1) throw CompileError(loc, "'str.startswith' expects 1 argument");
        te_.unify(te_.t_str(), check_expr(*call.args[0], scope), call.args[0]->loc, "str.startswith");
        call.builtin_name = "str_startswith";
        return te_.t_bool();
    }
    if (mem.member == "endswith") {
        if (call.args.size() != 1) throw CompileError(loc, "'str.endswith' expects 1 argument");
        te_.unify(te_.t_str(), check_expr(*call.args[0], scope), call.args[0]->loc, "str.endswith");
        call.builtin_name = "str_endswith";
        return te_.t_bool();
    }
    if (mem.member == "find") {
        if (call.args.size() != 1) throw CompileError(loc, "'str.find' expects 1 argument");
        te_.unify(te_.t_str(), check_expr(*call.args[0], scope), call.args[0]->loc, "str.find");
        call.builtin_name = "str_find";
        return te_.t_int();
    }
    if (mem.member == "rfind") {
        if (call.args.size() != 1) throw CompileError(loc, "'str.rfind' expects 1 argument");
        te_.unify(te_.t_str(), check_expr(*call.args[0], scope), call.args[0]->loc, "str.rfind");
        call.builtin_name = "str_rfind";
        return te_.t_int();
    }
    if (mem.member == "replace") {
        if (call.args.size() != 2) throw CompileError(loc, "'str.replace' expects 2 arguments");
        te_.unify(te_.t_str(), check_expr(*call.args[0], scope), call.args[0]->loc, "str.replace old");
        te_.unify(te_.t_str(), check_expr(*call.args[1], scope), call.args[1]->loc, "str.replace new");
        call.builtin_name = "str_replace";
        return te_.t_str();
    }
    if (mem.member == "split") {
        if (call.args.size() > 1) throw CompileError(loc, "'str.split' expects 0 or 1 argument");
        if (call.args.size() == 1) {
            te_.unify(te_.t_str(), check_expr(*call.args[0], scope), call.args[0]->loc, "str.split separator");
        }
        call.builtin_name = "str_split";
        return te_.t_list(te_.t_str());
    }
    if (mem.member == "join") {
        if (call.args.size() != 1) throw CompileError(loc, "'str.join' expects 1 argument");
        TypePtr arg_ty = te_.resolve(check_expr(*call.args[0], scope));
        te_.unify(te_.t_list(te_.t_str()), arg_ty, call.args[0]->loc, "str.join");
        call.builtin_name = "str_join";
        return te_.t_str();
    }
    if (mem.member == "lstrip") {
        if (!call.args.empty()) throw CompileError(loc, "'str.lstrip' takes 0 arguments");
        call.builtin_name = "str_lstrip";
        return te_.t_str();
    }
    if (mem.member == "rstrip") {
        if (!call.args.empty()) throw CompileError(loc, "'str.rstrip' takes 0 arguments");
        call.builtin_name = "str_rstrip";
        return te_.t_str();
    }
    if (mem.member == "count") {
        if (call.args.size() != 1) throw CompileError(loc, "'str.count' expects 1 'str' argument");
        TypePtr at = te_.resolve(check_expr(*call.args[0], scope));
        te_.unify(te_.t_str(), at, call.args[0]->loc, "str.count");
        call.builtin_name = "str_count";
        return te_.t_int();
    }
    if (mem.member == "isdigit") {
        if (!call.args.empty()) throw CompileError(loc, "'str.isdigit' takes 0 arguments");
        call.builtin_name = "str_isdigit";
        return te_.t_bool();
    }
    if (mem.member == "isalpha") {
        if (!call.args.empty()) throw CompileError(loc, "'str.isalpha' takes 0 arguments");
        call.builtin_name = "str_isalpha";
        return te_.t_bool();
    }
    if (mem.member == "splitlines") {
        if (!call.args.empty()) throw CompileError(loc, "'str.splitlines' takes 0 arguments");
        call.builtin_name = "str_splitlines";
        return te_.t_list(te_.t_str());
    }
    throw CompileError(loc, "str has no method '" + mem.member + "'" +
        suggest_closest(mem.member, {"strip", "lstrip", "rstrip", "upper", "lower", "startswith", "endswith", "find", "replace", "split", "splitlines", "join", "count", "isdigit", "isalpha"}));
}

TypePtr TypeChecker::check_builtin_call(
    CallExpr& call,
    const std::string& name,
    const SourceLoc& loc,
    Scope& scope
) {
    call.is_builtin = true;
    call.builtin_name = name;

    if (name == "sizeof") {
        if (call.args.size() != 1) {
            throw CompileError(loc, "'sizeof()' expects 1 argument (a type name or struct/array expression)");
        }
        const Expr& arg = *call.args[0];
        auto scalar_name_size = [](const std::string& tname) -> int64_t {
            if (tname == "i8" || tname == "u8" || tname == "c_char" || tname == "c_uchar" ||
                tname == "byte" || tname == "bool" || tname == "c_bool") return 1;
            if (tname == "i16" || tname == "u16" || tname == "c_short" || tname == "c_ushort") return 2;
            if (tname == "i32" || tname == "u32" || tname == "c_int" || tname == "c_uint" ||
                tname == "f32" || tname == "c_float") return 4;
            if (tname == "i64" || tname == "u64" || tname == "int" || tname == "c_longlong" ||
                tname == "c_ulonglong" || tname == "f64" || tname == "float" || tname == "c_double" ||
                tname == "str" || tname == "c_str" || tname == "ptr" || tname == "c_ptr" ||
                tname == "void_ptr") return 8;
            return -1;
        };

        int64_t sz = -1;
        if (auto* v = std::get_if<VarExpr>(&arg.node)) {
            int64_t s_sz = scalar_name_size(v->name);
            if (s_sz > 0) {
                sz = s_sz;
            } else {
                auto [var_ty, _] = lookup_var_with_global(v->name, scope);
                if (!var_ty && !lookup_var_recursive(v->name, scope).type) {
                    const auto& cur = mod_states_[cur_mod_];
                    auto sit = cur.struct_keys.find(v->name);
                    if (sit != cur.struct_keys.end()) {
                        sz = static_cast<int64_t>(typed_structs_.at(sit->second).byte_size);
                    } else {
                        auto iit = cur.imported_symbols.find(v->name);
                        if (iit != cur.imported_symbols.end()) cur.used_imported_symbols.insert(v->name);
                        if (iit != cur.imported_symbols.end()) {
                            const auto& target = mod_states_[iit->second.first];
                            auto tsit = target.struct_keys.find(iit->second.second);
                            if (tsit != target.struct_keys.end()) {
                                sz = static_cast<int64_t>(typed_structs_.at(tsit->second).byte_size);
                            }
                        }
                    }
                }
            }
        } else if (auto* mem = std::get_if<MemberExpr>(&arg.node)) {
            if (auto* mv = std::get_if<VarExpr>(&mem->object->node)) {
                auto [var_ty, _] = lookup_var_with_global(mv->name, scope);
                const auto& cur = mod_states_[cur_mod_];
                auto ait = cur.module_aliases.find(mv->name);
                if (!var_ty && !lookup_var_recursive(mv->name, scope).type && ait != cur.module_aliases.end()) {
                    cur.used_module_aliases.insert(mv->name);
                    const auto& target = mod_states_[ait->second];
                    auto tsit = target.struct_keys.find(mem->member);
                    if (tsit != target.struct_keys.end()) {
                        sz = static_cast<int64_t>(typed_structs_.at(tsit->second).byte_size);
                    }
                }
            }
        }

        if (sz < 0) {
            TypePtr ty = te_.resolve(check_expr(*call.args[0], scope));
            if (ty->kind == TypeKind::Struct) {
                sz = static_cast<int64_t>(typed_structs_.at(ty->struct_name).byte_size);
            } else if (ty->kind == TypeKind::FixedArray) {
                size_t el_sz = (ty->ffi_elem == FfiType::Struct)
                    ? typed_structs_.at(ty->elem_struct_key).byte_size
                    : scalar_ffi_size_align(ty->ffi_elem).first;
                sz = static_cast<int64_t>(el_sz) * ty->array_size;
            } else if (ty->kind == TypeKind::Bool) {
                sz = 1;
            } else if (ty->kind == TypeKind::Int || ty->kind == TypeKind::Float ||
                       ty->kind == TypeKind::Ptr || ty->kind == TypeKind::Str) {
                sz = 8;
            } else {
                throw CompileError(arg.loc, "'sizeof()' does not support type '" + te_.to_string(ty) + "'");
            }
        }
        call.resolved_sizeof_bytes = sz;
        return te_.t_int();
    }

    if (name == "addr_of") {
        if (call.args.size() != 1) {
            throw CompileError(loc, "'addr_of()' expects 1 argument (a struct, fixed array, or bytes value)");
        }
        TypePtr ty = te_.resolve(check_expr(*call.args[0], scope));
        if (ty->kind != TypeKind::Struct && ty->kind != TypeKind::FixedArray && ty->kind != TypeKind::Bytes) {
            throw CompileError(call.args[0]->loc, "'addr_of()' requires a struct, fixed array, or bytes value, got '" +
                te_.to_string(ty) + "'");
        }
        return te_.t_ptr();
    }

    if (name == "fn_ptr") {
        if (call.args.size() < 1 || call.args.size() > 2) {
            throw CompileError(loc, "'fn_ptr()' expects 1 or 2 arguments: fn_ptr(func[, calling_conv])");
        }
        CallingConv cc = CallingConv::C;
        if (call.args.size() == 2) {
            auto* slit = std::get_if<StringLitExpr>(&call.args[1]->node);
            if (!slit) {
                throw CompileError(call.args[1]->loc, "'fn_ptr()' calling convention must be a string literal");
            }
            cc = parse_callback_cc(slit->value, call.args[1]->loc);
        }

        const FuncDecl* target_fn = nullptr;
        int owner_mod = cur_mod_;
        const auto& cur = mod_states_[cur_mod_];

        if (auto* v = std::get_if<VarExpr>(&call.args[0]->node)) {
            if (lookup_var_recursive(v->name, scope).type) {
                throw CompileError(call.args[0]->loc, "'fn_ptr()' requires a top-level 'def' function, not a variable or closure");
            }
            auto fit = cur.func_decls.find(v->name);
            if (fit != cur.func_decls.end()) {
                target_fn = fit->second;
                owner_mod = cur_mod_;
            } else {
                auto iit = cur.imported_symbols.find(v->name);
                if (iit != cur.imported_symbols.end()) cur.used_imported_symbols.insert(v->name);
                if (iit != cur.imported_symbols.end()) {
                    owner_mod = iit->second.first;
                    const auto& tmod = mod_states_[owner_mod];
                    auto tfit = tmod.func_decls.find(iit->second.second);
                    if (tfit != tmod.func_decls.end()) {
                        target_fn = tfit->second;
                    }
                }
            }
        } else if (auto* mem = std::get_if<MemberExpr>(&call.args[0]->node)) {
            if (auto* mv = std::get_if<VarExpr>(&mem->object->node)) {
                auto ait = cur.module_aliases.find(mv->name);
                if (!lookup_var_recursive(mv->name, scope).type && ait != cur.module_aliases.end()) {
                    cur.used_module_aliases.insert(mv->name);
                    owner_mod = ait->second;
                    const auto& tmod = mod_states_[owner_mod];
                    auto tfit = tmod.func_decls.find(mem->member);
                    if (tfit != tmod.func_decls.end()) {
                        target_fn = tfit->second;
                    }
                }
            }
        }
        if (!target_fn) {
            throw CompileError(call.args[0]->loc, "'fn_ptr()' requires a top-level 'def' function");
        }
        call.is_fn_ptr = true;
        call.callback_symbol = register_callback_trampoline(*target_fn, owner_mod, cc, loc);
        return te_.t_ptr();
    }

    if (name == "map") {
        if (call.args.size() != 2) {
            throw CompileError(loc, "'map()' expects 2 arguments: map(fn, list)");
        }
        TypePtr list_ty = te_.resolve(check_expr(*call.args[1], scope));
        if (list_ty->kind != TypeKind::List) {
            throw CompileError(call.args[1]->loc, "'map()' second argument must be a 'list', got '" +
                te_.to_string(list_ty) + "'");
        }
        TypePtr elem_ty = te_.resolve(list_ty->elem);
        if (te_.contains_typevar(elem_ty)) {
            throw CompileError(call.args[1]->loc, "cannot infer element type of list passed to 'map()'");
        }
        TypePtr exp_fn = te_.t_func({elem_ty}, te_.fresh_var());
        TypePtr fn_ty = te_.resolve(check_expr_with_expected(*call.args[0], scope, exp_fn));
        if (fn_ty->kind != TypeKind::Func || fn_ty->param_types.size() != 1) {
            throw CompileError(call.args[0]->loc, "'map()' first argument must be a 1-argument function, got '" +
                te_.to_string(fn_ty) + "'");
        }
        te_.unify(elem_ty, fn_ty->param_types[0], call.args[0]->loc, "map() callback parameter");
        TypePtr ret_ty = te_.resolve(fn_ty->return_type);
        if (ret_ty->kind == TypeKind::Void) {
            throw CompileError(call.args[0]->loc, "function passed to 'map()' cannot return 'void'");
        }
        if (te_.contains_typevar(ret_ty)) {
            throw CompileError(call.args[0]->loc, "cannot infer return type of function passed to 'map()'");
        }
        return te_.t_list(ret_ty);
    }

    if (name == "filter") {
        if (call.args.size() != 2) {
            throw CompileError(loc, "'filter()' expects 2 arguments: filter(pred, list)");
        }
        TypePtr list_ty = te_.resolve(check_expr(*call.args[1], scope));
        if (list_ty->kind != TypeKind::List) {
            throw CompileError(call.args[1]->loc, "'filter()' second argument must be a 'list', got '" +
                te_.to_string(list_ty) + "'");
        }
        TypePtr elem_ty = te_.resolve(list_ty->elem);
        if (te_.contains_typevar(elem_ty)) {
            throw CompileError(call.args[1]->loc, "cannot infer element type of list passed to 'filter()'");
        }
        TypePtr exp_fn = te_.t_func({elem_ty}, te_.t_bool());
        TypePtr fn_ty = te_.resolve(check_expr_with_expected(*call.args[0], scope, exp_fn));
        if (fn_ty->kind != TypeKind::Func || fn_ty->param_types.size() != 1) {
            throw CompileError(call.args[0]->loc, "'filter()' first argument must be a 1-argument predicate function, got '" +
                te_.to_string(fn_ty) + "'");
        }
        te_.unify(elem_ty, fn_ty->param_types[0], call.args[0]->loc, "filter() predicate parameter");
        te_.unify(te_.t_bool(), fn_ty->return_type, call.args[0]->loc, "predicate passed to 'filter()' must return 'bool'");
        return te_.t_list(elem_ty);
    }

    if (name == "sum" || name == "any" || name == "all" || name == "reversed" || name == "enumerate") {
        if (call.args.size() != 1) {
            throw CompileError(loc, "'" + name + "()' expects exactly 1 list argument");
        }
        TypePtr lt = te_.resolve(check_expr(*call.args[0], scope));
        if (lt->kind != TypeKind::List) {
            throw CompileError(call.args[0]->loc, "'" + name + "()' expects a 'list', got '" + te_.to_string(lt) + "'");
        }
        TypePtr et = te_.resolve(lt->elem);
        if (name == "sum") {
            if (et->kind != TypeKind::Int && et->kind != TypeKind::Float) {
                throw CompileError(call.args[0]->loc, "'sum()' expects 'list[int]' or 'list[float]', got 'list[" + te_.to_string(et) + "]'");
            }
            return et;
        }
        if (name == "any" || name == "all") {
            te_.unify(te_.t_bool(), et, call.args[0]->loc, "'" + name + "()' expects 'list[bool]'");
            return te_.t_bool();
        }
        if (name == "reversed") {
            return te_.t_list(et);
        }
        return te_.t_list(te_.t_tuple({te_.t_int(), et}));
    }

    if (name == "zip") {
        if (call.args.size() != 2) {
            throw CompileError(loc, "'zip()' expects exactly 2 list arguments");
        }
        TypePtr l1 = te_.resolve(check_expr(*call.args[0], scope));
        TypePtr l2 = te_.resolve(check_expr(*call.args[1], scope));
        if (l1->kind != TypeKind::List || l2->kind != TypeKind::List) {
            throw CompileError(loc, "'zip()' expects two 'list' arguments");
        }
        return te_.t_list(te_.t_tuple({te_.resolve(l1->elem), te_.resolve(l2->elem)}));
    }

    if (name == "sort") {
        if (call.args.size() < 1 || call.args.size() > 2) {
            throw CompileError(loc, "'sort()' expects 1 or 2 arguments: sort(list[, key_fn])");
        }
        TypePtr list_ty = te_.resolve(check_expr(*call.args[0], scope));
        if (list_ty->kind != TypeKind::List) {
            throw CompileError(call.args[0]->loc, "'sort()' first argument must be a 'list', got '" +
                te_.to_string(list_ty) + "'");
        }
        TypePtr elem_ty = te_.resolve(list_ty->elem);
        if (te_.contains_typevar(elem_ty)) {
            throw CompileError(call.args[0]->loc, "cannot infer element type of list passed to 'sort()'");
        }
        if (call.args.size() == 1) {
            validate_comparable_sort_key(elem_ty, loc);
        } else {
            TypePtr exp_fn = te_.t_func({elem_ty}, te_.fresh_var());
            TypePtr fn_ty = te_.resolve(check_expr_with_expected(*call.args[1], scope, exp_fn));
            if (fn_ty->kind != TypeKind::Func || fn_ty->param_types.size() != 1) {
                throw CompileError(call.args[1]->loc, "'sort()' key must be a 1-argument function, got '" +
                    te_.to_string(fn_ty) + "'");
            }
            te_.unify(elem_ty, fn_ty->param_types[0], call.args[1]->loc, "sort() key parameter");
            validate_comparable_sort_key(fn_ty->return_type, call.args[1]->loc);
        }
        return te_.t_list(elem_ty);
    }

    std::vector<TypePtr> arg_types;
    for (auto& a : call.args) {
        arg_types.push_back(te_.resolve(check_expr(*a, scope)));
    }

    if (name == "print") {
        for (size_t i = 0; i < arg_types.size(); ++i) {
            TypePtr t = te_.resolve(arg_types[i]);
            if (t->kind == TypeKind::Void) {
                throw CompileError(call.args[i]->loc, "cannot print 'void' value");
            }
            if (t->kind == TypeKind::Optional && te_.resolve(t->elem)->kind == TypeKind::TypeVar) {
                te_.unify(t->elem, te_.t_int(), call.args[i]->loc, "standalone None");
            }
        }
        return te_.t_void();
    }

    if (name == "len") {
        if (arg_types.size() != 1) throw CompileError(loc, "'len()' expects 1 argument");
        TypePtr t = arg_types[0];
        if (t->kind != TypeKind::Str && t->kind != TypeKind::List &&
            t->kind != TypeKind::Set && t->kind != TypeKind::Dict &&
            t->kind != TypeKind::Tuple &&
            t->kind != TypeKind::Bytes && t->kind != TypeKind::FixedArray) {
            throw CompileError(loc, "'len()' expects 'str', 'list', 'dict', 'tuple', 'bytes', or fixed array, got '" + te_.to_string(t) + "'");
        }
        return te_.t_int();
    }

    if (name == "enumerate") {
        if (arg_types.size() != 1) throw CompileError(loc, "'enumerate()' expects 1 argument");
        TypePtr t = arg_types[0];
        if (t->kind != TypeKind::List) {
            throw CompileError(loc, "'enumerate()' expects a 'list[T]', got '" + te_.to_string(t) + "'");
        }
        return te_.t_list(te_.t_tuple({te_.t_int(), te_.resolve(t->elem)}));
    }

    if (name == "zip") {
        if (arg_types.size() != 2) throw CompileError(loc, "'zip()' expects 2 arguments");
        if (arg_types[0]->kind != TypeKind::List || arg_types[1]->kind != TypeKind::List) {
            throw CompileError(loc, "'zip()' expects two 'list' arguments");
        }
        return te_.t_list(te_.t_tuple({te_.resolve(arg_types[0]->elem), te_.resolve(arg_types[1]->elem)}));
    }

    if (name == "str") {
        if (arg_types.size() != 1) throw CompileError(loc, "'str()' expects 1 argument");
        TypePtr t = te_.resolve(arg_types[0]);
        if (t->kind == TypeKind::Void) {
            throw CompileError(loc, "'str()' cannot convert type 'void'");
        }
        if (t->kind == TypeKind::Optional && te_.resolve(t->elem)->kind == TypeKind::TypeVar) {
            te_.unify(t->elem, te_.t_int(), call.args[0]->loc, "standalone None");
        }
        return te_.t_str();
    }

    if (name == "int") {
        if (arg_types.size() != 1) throw CompileError(loc, "'int()' expects 1 argument");
        TypePtr t = arg_types[0];
        if (t->kind != TypeKind::Int && t->kind != TypeKind::Float &&
            t->kind != TypeKind::Bool && t->kind != TypeKind::Str) {
            throw CompileError(loc, "'int()' cannot convert type '" + te_.to_string(t) + "'");
        }
        return te_.t_int();
    }

    if (name == "float") {
        if (arg_types.size() != 1) throw CompileError(loc, "'float()' expects 1 argument");
        TypePtr t = arg_types[0];
        if (t->kind != TypeKind::Int && t->kind != TypeKind::Float &&
            t->kind != TypeKind::Bool && t->kind != TypeKind::Str) {
            throw CompileError(loc, "'float()' cannot convert type '" + te_.to_string(t) + "'");
        }
        return te_.t_float();
    }

    if (name == "bool") {
        if (arg_types.size() != 1) throw CompileError(loc, "'bool()' expects 1 argument");
        TypePtr t = arg_types[0];
        if (t->kind != TypeKind::Int && t->kind != TypeKind::Float &&
            t->kind != TypeKind::Bool && t->kind != TypeKind::Str) {
            throw CompileError(loc, "'bool()' cannot convert type '" + te_.to_string(t) + "'");
        }
        return te_.t_bool();
    }

    if (name == "abs") {
        if (arg_types.size() != 1 || !TypeEngine::is_numeric(arg_types[0])) {
            throw CompileError(loc, "'abs()' expects 1 numeric argument");
        }
        return arg_types[0];
    }

    if (name == "min" || name == "max") {
        if (arg_types.size() != 2 || !TypeEngine::is_numeric(arg_types[0]) || !TypeEngine::is_numeric(arg_types[1])) {
            throw CompileError(loc, "'" + name + "()' expects 2 numeric arguments");
        }
        return (arg_types[0]->kind == TypeKind::Float || arg_types[1]->kind == TypeKind::Float)
            ? te_.t_float()
            : te_.t_int();
    }

    if (name == "sqrt") {
        if (arg_types.size() != 1 || !TypeEngine::is_numeric(arg_types[0])) {
            throw CompileError(loc, "'sqrt()' expects 1 numeric argument");
        }
        return te_.t_float();
    }

    if (name == "assert") {
        if (arg_types.size() < 1 || arg_types.size() > 2) {
            throw CompileError(loc, "'assert()' expects 1 or 2 arguments");
        }
        te_.unify(te_.t_bool(), arg_types[0], call.args[0]->loc, "assert condition");
        if (arg_types.size() == 2) {
            te_.unify(te_.t_str(), arg_types[1], call.args[1]->loc, "assert message");
        }
        return te_.t_void();
    }

    if (name == "args") {
        if (!arg_types.empty()) throw CompileError(loc, "'args()' takes 0 arguments");
        return te_.t_list(te_.t_str());
    }

    if (name == "input") {
        if (arg_types.size() > 1) throw CompileError(loc, "'input()' expects 0 or 1 argument");
        if (arg_types.size() == 1) {
            te_.unify(te_.t_str(), arg_types[0], call.args[0]->loc, "input prompt");
        }
        return te_.t_str();
    }

    if (name == "read_file") {
        if (arg_types.size() != 1) throw CompileError(loc, "'read_file()' expects 1 argument");
        te_.unify(te_.t_str(), arg_types[0], call.args[0]->loc, "file path");
        return te_.t_str();
    }

    if (name == "write_file") {
        if (arg_types.size() != 2) throw CompileError(loc, "'write_file()' expects 2 arguments (path, content)");
        te_.unify(te_.t_str(), arg_types[0], call.args[0]->loc, "file path");
        te_.unify(te_.t_str(), arg_types[1], call.args[1]->loc, "file content");
        return te_.t_void();
    }

    if (name == "file_exists") {
        if (arg_types.size() != 1) throw CompileError(loc, "'file_exists()' expects 1 argument");
        te_.unify(te_.t_str(), arg_types[0], call.args[0]->loc, "file path");
        return te_.t_bool();
    }

    if (name == "exit") {
        if (arg_types.size() > 1) throw CompileError(loc, "'exit()' expects 0 or 1 argument");
        if (arg_types.size() == 1) {
            te_.unify(te_.t_int(), arg_types[0], call.args[0]->loc, "exit code");
        }
        return te_.t_void();
    }

    if (name == "gc_collect") {
        if (!arg_types.empty()) throw CompileError(loc, "'gc_collect()' takes 0 arguments");
        return te_.t_int();
    }

    if (name == "gc_stats") {
        if (!arg_types.empty()) throw CompileError(loc, "'gc_stats()' takes 0 arguments");
        return te_.t_tuple({te_.t_int(), te_.t_int()});
    }

    if (name == "null_ptr") {
        if (!arg_types.empty()) throw CompileError(loc, "'null_ptr()' takes 0 arguments");
        return te_.t_ptr();
    }

    if (name == "set") {
        if (arg_types.empty()) {
            call.builtin_name = "set_empty";
            return te_.t_set(te_.fresh_var());
        }
        if (arg_types.size() != 1) {
            throw CompileError(loc, "'set()' expects 0 or 1 argument");
        }
        TypePtr t = te_.resolve(arg_types[0]);
        if (t->kind == TypeKind::List) {
            TypePtr et = te_.resolve(t->elem);
            validate_dict_key_type(et, call.args[0]->loc);
            call.builtin_name = "set_from_list";
            return te_.t_set(et);
        }
        if (t->kind == TypeKind::Set) {
            call.builtin_name = "set_copy";
            return te_.t_set(te_.resolve(t->elem));
        }
        throw CompileError(loc, "'set()' argument must be a list or set, got '" + te_.to_string(t) + "'");
    }

    if (name == "bytes") {
        if (arg_types.empty()) {
            call.builtin_name = "bytes_empty";
            return te_.t_bytes();
        }
        if (arg_types.size() != 1) {
            throw CompileError(loc, "'bytes()' expects 0 or 1 argument");
        }
        TypePtr t = arg_types[0];
        if (t->kind == TypeKind::Int) {
            call.builtin_name = "bytes_alloc";
            return te_.t_bytes();
        }
        if (t->kind == TypeKind::Str) {
            call.builtin_name = "bytes_from_str";
            return te_.t_bytes();
        }
        if (t->kind == TypeKind::Bytes) {
            call.builtin_name = "bytes_copy";
            return te_.t_bytes();
        }
        if (t->kind == TypeKind::List) {
            te_.unify(te_.t_int(), t->elem, call.args[0]->loc, "bytes(list[int])");
            call.builtin_name = "bytes_from_list";
            return te_.t_bytes();
        }
        throw CompileError(loc, "'bytes()' cannot convert type '" + te_.to_string(t) + "'");
    }

    if (name == "bytes_from_hex") {
        if (arg_types.size() != 1) throw CompileError(loc, "'bytes_from_hex()' expects 1 argument");
        te_.unify(te_.t_str(), arg_types[0], call.args[0]->loc, "bytes_from_hex");
        return te_.t_bytes();
    }

    if (name == "__fmt") {
        if (call.args.size() != 2) {
            throw CompileError(loc, "'__fmt' expects 2 arguments");
        }
        check_expr(*call.args[0], scope);
        TypePtr st = te_.resolve(check_expr(*call.args[1], scope));
        te_.unify(te_.t_str(), st, call.args[1]->loc, "f-string format spec must be 'str'");
        call.is_builtin = true;
        call.builtin_name = "__fmt";
        return te_.t_str();
    }
    if (name == "chr") {
        if (arg_types.size() != 1) throw CompileError(loc, "'chr()' expects 1 argument");
        te_.unify(te_.t_int(), arg_types[0], call.args[0]->loc, "chr");
        return te_.t_str();
    }

    if (name == "ord") {
        if (arg_types.size() != 1) throw CompileError(loc, "'ord()' expects 1 argument");
        te_.unify(te_.t_str(), arg_types[0], call.args[0]->loc, "ord");
        return te_.t_int();
    }

    throw CompileError(loc, "unknown builtin '" + name + "'");
}


} // namespace newpy
