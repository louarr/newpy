#include "typechecker.hpp"
#include "parser.hpp"
#include <algorithm>
#include <sstream>

namespace newpy {

namespace {
struct ModGuard {
    int& cur;
    int prev;
    ModGuard(int& c, int next) : cur(c), prev(c) { cur = next; }
    ~ModGuard() { cur = prev; }
};
} // namespace

TypedProgram TypeChecker::check(const Program& prog) {
    ModuleGraph g;
    LoadedModule m;
    m.id = 0;
    m.name = "<module>";
    m.filepath = "<module>";
    for (const auto& s : prog.statements) {
        m.ast.statements.push_back(clone_stmt(*s));
    }
    g.modules.push_back(std::move(m));
    return check(g);
}

TypePtr TypeChecker::resolve_annot(const TypeAnnot& annot) {
    if (!annot.module_qualifier.empty()) {
        const auto& mod = mod_states_[cur_mod_];
        auto mit = mod.module_aliases.find(annot.module_qualifier);
        if (mit == mod.module_aliases.end()) {
            throw CompileError(annot.loc, "unknown module '" + annot.module_qualifier + "' in type annotation");
        }
        const auto& target = mod_states_[mit->second];
        auto cit = target.class_keys.find(annot.name);
        if (cit == target.class_keys.end()) {
            throw CompileError(annot.loc, "module '" + target.name + "' has no class '" + annot.name + "'");
        }
        if (!annot.type_args.empty()) {
            throw CompileError(annot.loc, "class '" + annot.name + "' does not take type arguments");
        }
        return te_.t_class(cit->second);
    }

    if (annot.name == "int") {
        if (!annot.type_args.empty()) throw CompileError(annot.loc, "'int' does not take type arguments");
        return te_.t_int();
    }
    if (annot.name == "float") {
        if (!annot.type_args.empty()) throw CompileError(annot.loc, "'float' does not take type arguments");
        return te_.t_float();
    }
    if (annot.name == "bool") {
        if (!annot.type_args.empty()) throw CompileError(annot.loc, "'bool' does not take type arguments");
        return te_.t_bool();
    }
    if (annot.name == "str") {
        if (!annot.type_args.empty()) throw CompileError(annot.loc, "'str' does not take type arguments");
        return te_.t_str();
    }
    if (annot.name == "void" || annot.name == "None") {
        if (!annot.type_args.empty()) throw CompileError(annot.loc, "'void' does not take type arguments");
        return te_.t_void();
    }
    if (annot.name == "list") {
        if (annot.type_args.size() != 1) {
            throw CompileError(annot.loc, "'list' requires exactly 1 type argument, e.g. list[int]");
        }
        return te_.t_list(resolve_annot(annot.type_args[0]));
    }
    if (annot.name == "dict") {
        if (annot.type_args.size() != 2) {
            throw CompileError(annot.loc, "'dict' requires exactly 2 type arguments, e.g. dict[str, int]");
        }
        TypePtr kt = resolve_annot(annot.type_args[0]);
        validate_dict_key_type(kt, annot.type_args[0].loc);
        TypePtr vt = resolve_annot(annot.type_args[1]);
        return te_.t_dict(std::move(kt), std::move(vt));
    }
    if (annot.name == "tuple") {
        if (annot.type_args.empty()) {
            throw CompileError(annot.loc, "'tuple' requires at least 1 type argument, e.g. tuple[int, str]");
        }
        std::vector<TypePtr> elems;
        elems.reserve(annot.type_args.size());
        for (const auto& ta : annot.type_args) {
            elems.push_back(resolve_annot(ta));
        }
        return te_.t_tuple(std::move(elems));
    }

    const auto& cur = mod_states_[cur_mod_];
    auto cit = cur.class_keys.find(annot.name);
    if (cit != cur.class_keys.end()) {
        if (!annot.type_args.empty()) {
            throw CompileError(annot.loc, "class '" + annot.name + "' does not take type arguments");
        }
        return te_.t_class(cit->second);
    }

    auto iit = cur.imported_symbols.find(annot.name);
    if (iit != cur.imported_symbols.end()) {
        const auto& target = mod_states_[iit->second.first];
        auto tcit = target.class_keys.find(iit->second.second);
        if (tcit != target.class_keys.end()) {
            if (!annot.type_args.empty()) {
                throw CompileError(annot.loc, "class '" + annot.name + "' does not take type arguments");
            }
            return te_.t_class(tcit->second);
        }
    }

    throw CompileError(annot.loc, "unknown type '" + annot.name + "'");
}

void TypeChecker::validate_dict_key_type(const TypePtr& key_ty, const SourceLoc& loc) const {
    TypePtr k = te_.resolve(key_ty);
    if (!k || k->kind == TypeKind::TypeVar) return;
    if (k->kind != TypeKind::Int && k->kind != TypeKind::Float &&
        k->kind != TypeKind::Bool && k->kind != TypeKind::Str) {
        throw CompileError(loc, "unhashable dict key type '" + te_.to_string(k) +
            "' (expected 'int', 'float', 'bool', or 'str')");
    }
}

bool TypeChecker::is_fully_annotated(const FuncDecl& decl) const {
    for (size_t i = 0; i < decl.params.size(); ++i) {
        if (decl.is_method && i == 0 && decl.params[i].name == "self") continue;
        if (!decl.params[i].type_annot.has_value()) return false;
    }
    return true;
}

bool TypeChecker::definitely_returns(const std::vector<StmtPtr>& stmts) const {
    for (const auto& s : stmts) {
        if (std::holds_alternative<ReturnStmt>(s->node)) {
            return true;
        }
        if (auto* es = std::get_if<ExprStmt>(&s->node)) {
            if (auto* call = std::get_if<CallExpr>(&es->expr->node)) {
                if (call->is_builtin && call->builtin_name == "exit") {
                    return true;
                }
            }
        }
        if (auto* ifs = std::get_if<IfStmt>(&s->node)) {
            if (ifs->else_body.empty()) continue;
            if (!definitely_returns(ifs->then_body)) continue;
            bool all_elif = true;
            for (const auto& br : ifs->elif_branches) {
                if (!definitely_returns(br.body)) {
                    all_elif = false;
                    break;
                }
            }
            if (all_elif && definitely_returns(ifs->else_body)) {
                return true;
            }
        }
    }
    return false;
}

std::pair<TypePtr, std::string> TypeChecker::lookup_var_with_global(
    const std::string& name,
    const Scope& scope
) const {
    auto it = scope.vars.find(name);
    if (it != scope.vars.end()) {
        if (scope.is_global) {
            return {te_.resolve(it->second), "@np_glob_" + mod_states_[cur_mod_].sym_prefix + name};
        }
        return {te_.resolve(it->second), ""};
    }

    if (!scope.is_global) {
        const auto& mod = mod_states_[cur_mod_];
        auto git = mod.global_scope.vars.find(name);
        if (git != mod.global_scope.vars.end()) {
            return {te_.resolve(git->second), "@np_glob_" + mod.sym_prefix + name};
        }
    }

    const auto& mod = mod_states_[cur_mod_];
    auto iit = mod.imported_symbols.find(name);
    if (iit != mod.imported_symbols.end()) {
        const auto& target = mod_states_[iit->second.first];
        const std::string& orig = iit->second.second;
        auto git = target.global_scope.vars.find(orig);
        if (git != target.global_scope.vars.end()) {
            return {te_.resolve(git->second), "@np_glob_" + target.sym_prefix + orig};
        }
    }

    return {nullptr, ""};
}

TypedProgram TypeChecker::check(const ModuleGraph& graph) {
    mod_states_.clear();
    class_methods_.clear();
    class_owner_mod_.clear();
    typed_classes_.clear();
    class_order_.clear();
    all_externs_.clear();
    all_extern_order_.clear();
    instantiated_sigs_.clear();
    typed_funcs_.clear();

    const int num_mods = static_cast<int>(graph.modules.size());
    const int entry_id = graph.entry_module_id();
    mod_states_.resize(static_cast<size_t>(num_mods));

    // Pass 1: Collect declarations and import tables per module
    for (int m = 0; m < num_mods; ++m) {
        const auto& lm = graph.modules[m];
        auto& ms = mod_states_[m];
        ms.id = m;
        ms.name = lm.name;
        ms.sym_prefix = (m == entry_id) ? "" : ("m" + std::to_string(m) + "_");
        ms.global_scope.is_global = true;

        for (const auto& stmt : lm.ast.statements) {
            if (auto* cls = std::get_if<ClassDecl>(&stmt->node)) {
                if (ms.class_decls.count(cls->name)) {
                    throw CompileError(cls->loc, "duplicate class definition '" + cls->name + "'");
                }
                std::string ckey = ms.sym_prefix + cls->name;
                ms.class_decls[cls->name] = cls;
                ms.class_keys[cls->name] = ckey;
                class_owner_mod_[ckey] = m;
                class_order_.push_back(ckey);
                for (const auto& meth : cls->methods) {
                    if (class_methods_[ckey].count(meth.name)) {
                        throw CompileError(meth.loc, "duplicate method '" + meth.name + "' in class '" + cls->name + "'");
                    }
                    class_methods_[ckey][meth.name] = &meth;
                }
            } else if (auto* fn = std::get_if<FuncDecl>(&stmt->node)) {
                if (ms.func_decls.count(fn->name)) {
                    throw CompileError(fn->loc, "duplicate function definition '" + fn->name + "'");
                }
                ms.func_decls[fn->name] = fn;
            } else if (auto* ext = std::get_if<ExternFuncDecl>(&stmt->node)) {
                if (ms.extern_funcs.count(ext->name) || ms.func_decls.count(ext->name)) {
                    throw CompileError(ext->loc, "duplicate function definition '" + ext->name + "'");
                }
                ms.extern_order.push_back(ext->name);
                ms.extern_funcs[ext->name] = TypedExternFunc{};
            } else if (auto* imp = std::get_if<ImportStmt>(&stmt->node)) {
                ms.module_aliases[imp->alias] = imp->resolved_module_id;
            } else if (auto* fimp = std::get_if<FromImportStmt>(&stmt->node)) {
                for (const auto& item : fimp->items) {
                    ms.imported_symbols[item.alias] = {fimp->resolved_module_id, item.name};
                }
            }
        }
    }

    // Pass 2: Resolve extern function signatures per module
    for (int m = 0; m < num_mods; ++m) {
        ModGuard guard(cur_mod_, m);
        auto& ms = mod_states_[m];
        for (const auto& stmt : graph.modules[m].ast.statements) {
            if (auto* ext = std::get_if<ExternFuncDecl>(&stmt->node)) {
                TypedExternFunc tf;
                tf.name = ext->name;
                for (const auto& p : ext->params) {
                    tf.param_types.push_back(resolve_annot(*p.type_annot));
                }
                tf.return_type = ext->return_annot ? resolve_annot(*ext->return_annot) : te_.t_void();
                ms.extern_funcs[ext->name] = tf;
                if (!all_externs_.count(ext->name)) {
                    all_externs_[ext->name] = tf;
                    all_extern_order_.push_back(ext->name);
                }
            }
        }
    }

    // Pass 3: Resolve class field types & default values
    for (const auto& ckey : class_order_) {
        int owner_m = class_owner_mod_[ckey];
        ModGuard guard(cur_mod_, owner_m);
        const auto& ms = mod_states_[owner_m];
        // Find ClassDecl by matching ckey
        const ClassDecl* cls = nullptr;
        for (const auto& [cname, k] : ms.class_keys) {
            if (k == ckey) {
                cls = ms.class_decls.at(cname);
                break;
            }
        }

        TypedClass tcls;
        tcls.name = ckey;
        tcls.display_name = cls->name;
        for (const auto& f : cls->fields) {
            TypedField tf;
            tf.name = f.name;
            TypePtr annot_ty = f.type_annot ? resolve_annot(*f.type_annot) : nullptr;
            if (f.default_value) {
                tf.default_value = clone_expr(*f.default_value);
                TypePtr def_ty = check_expr(*tf.default_value, mod_states_[owner_m].global_scope);
                if (annot_ty) {
                    te_.unify(annot_ty, def_ty, f.loc, "default value for field '" + f.name + "'");
                    tf.type = te_.resolve(annot_ty);
                } else {
                    tf.type = te_.resolve(def_ty);
                }
            } else {
                tf.type = annot_ty;
            }
            if (te_.contains_typevar(tf.type)) {
                throw CompileError(f.loc, "cannot infer type for field '" + f.name + "' in class '" + cls->name + "'");
            }
            tcls.fields.push_back(std::move(tf));
        }
        typed_classes_[ckey] = std::move(tcls);
    }

    // Pass 4: Typecheck top-level statements in topological order (dependencies first, entry module last)
    std::vector<StmtPtr> all_top_level;
    std::vector<StmtPtr> entry_top_level;
    for (int m = 0; m < num_mods; ++m) {
        ModGuard guard(cur_mod_, m);
        auto& ms = mod_states_[m];

        // Validate `from mod import item` targets exist in already-initialized dependencies
        for (const auto& stmt : graph.modules[m].ast.statements) {
            if (auto* fimp = std::get_if<FromImportStmt>(&stmt->node)) {
                const auto& target = mod_states_[fimp->resolved_module_id];
                for (const auto& item : fimp->items) {
                    bool exists = target.func_decls.count(item.name) > 0 ||
                                  target.class_decls.count(item.name) > 0 ||
                                  target.extern_funcs.count(item.name) > 0 ||
                                  target.global_scope.vars.count(item.name) > 0;
                    if (!exists) {
                        throw CompileError(item.loc, "cannot import name '" + item.name +
                            "' from module '" + target.name + "'");
                    }
                }
            }
        }

        std::vector<StmtPtr> mod_top;
        for (const auto& stmt : graph.modules[m].ast.statements) {
            if (std::holds_alternative<FuncDecl>(stmt->node) ||
                std::holds_alternative<ExternFuncDecl>(stmt->node) ||
                std::holds_alternative<ClassDecl>(stmt->node) ||
                std::holds_alternative<ImportStmt>(stmt->node) ||
                std::holds_alternative<FromImportStmt>(stmt->node)) {
                continue;
            }
            mod_top.push_back(clone_stmt(*stmt));
        }

        bool dummy_ret = false;
        check_stmts(mod_top, ms.global_scope, nullptr, false, dummy_ret);

        bool is_entry = (m == entry_id);
        for (auto& st : mod_top) {
            if (is_entry) {
                entry_top_level.push_back(clone_stmt(*st));
            }
            all_top_level.push_back(std::move(st));
        }
    }

    // Pass 5: Eagerly check fully-annotated functions and class methods (including __str__ and __eq__)
    for (int m = 0; m < num_mods; ++m) {
        ModGuard guard(cur_mod_, m);
        for (const auto& stmt : graph.modules[m].ast.statements) {
            if (auto* fn = std::get_if<FuncDecl>(&stmt->node)) {
                if (is_fully_annotated(*fn)) {
                    std::vector<TypePtr> ptypes;
                    for (const auto& p : fn->params) ptypes.push_back(resolve_annot(*p.type_annot));
                    instantiate_function(*fn, m, ptypes, fn->loc);
                }
            } else if (auto* cls = std::get_if<ClassDecl>(&stmt->node)) {
                const std::string& ckey = mod_states_[m].class_keys.at(cls->name);
                for (const auto& meth : cls->methods) {
                    if (meth.name == "__str__") {
                        if (meth.params.size() != 1) {
                            throw CompileError(meth.loc, "'__str__' must take exactly 1 parameter (self)");
                        }
                        FuncSig sig = instantiate_function(meth, m, {te_.t_class(ckey)}, meth.loc);
                        te_.unify(te_.t_str(), sig.return_type, meth.loc, "'__str__' must return 'str'");
                        typed_classes_[ckey].str_symbol = sig.symbol;
                    } else if (meth.name == "__eq__") {
                        if (meth.params.size() != 2) {
                            throw CompileError(meth.loc, "'__eq__' must take exactly 2 parameters (self, other)");
                        }
                        FuncSig sig = instantiate_function(
                            meth, m, {te_.t_class(ckey), te_.t_class(ckey)}, meth.loc);
                        te_.unify(te_.t_bool(), sig.return_type, meth.loc, "'__eq__' must return 'bool'");
                        typed_classes_[ckey].eq_symbol = sig.symbol;
                    } else if (is_fully_annotated(meth)) {
                        std::vector<TypePtr> ptypes;
                        for (size_t i = 0; i < meth.params.size(); ++i) {
                            if (i == 0 && meth.params[i].name == "self") {
                                ptypes.push_back(te_.t_class(ckey));
                            } else {
                                ptypes.push_back(resolve_annot(*meth.params[i].type_annot));
                            }
                        }
                        instantiate_function(meth, m, ptypes, meth.loc);
                    }
                }
            }
        }
    }

    // Pass 6: If entry module has no top-level statements and a 0-arg `def main()` exists, auto-invoke it
    std::string entry_main_sym;
    TypePtr entry_main_ret;
    if (entry_top_level.empty() && mod_states_[entry_id].func_decls.count("main")) {
        ModGuard guard(cur_mod_, entry_id);
        const FuncDecl* main_decl = mod_states_[entry_id].func_decls["main"];
        if (main_decl->params.empty()) {
            FuncSig sig = instantiate_function(*main_decl, entry_id, {}, main_decl->loc);
            entry_main_sym = sig.symbol;
            entry_main_ret = te_.resolve(sig.return_type);
        }
    }

    // Pass 7: Finalize all types and verify no unresolved TypeVars remain
    finalize_stmts(all_top_level);
    for (auto& fn : typed_funcs_) {
        fn.return_type = te_.resolve(fn.return_type);
        if (te_.contains_typevar(fn.return_type)) {
            if (fn.return_type->kind == TypeKind::TypeVar) {
                fn.return_type = te_.t_void();
            } else {
                throw CompileError(SourceLoc{"<module>", 1, 1},
                    "cannot fully infer return type of function '" + fn.display_name + "'");
            }
        }
        for (auto& p : fn.params) {
            p.type = te_.resolve(p.type);
            if (te_.contains_typevar(p.type)) {
                throw CompileError(SourceLoc{"<module>", 1, 1},
                    "cannot infer type of parameter '" + p.name + "' in function '" + fn.display_name + "'");
            }
            if (p.type->kind == TypeKind::Dict) validate_dict_key_type(p.type->key_type, SourceLoc{"<module>", 1, 1});
        }
        for (auto& l : fn.locals) {
            l.type = te_.resolve(l.type);
            if (te_.contains_typevar(l.type)) {
                throw CompileError(SourceLoc{"<module>", 1, 1},
                    "cannot infer type of local variable '" + l.name + "' in function '" + fn.display_name +
                    "'; add a type annotation");
            }
            if (l.type->kind == TypeKind::Dict) validate_dict_key_type(l.type->key_type, SourceLoc{"<module>", 1, 1});
        }
        finalize_stmts(fn.body);
    }

    TypedProgram out;
    for (const auto& ckey : class_order_) {
        out.classes.push_back(std::move(typed_classes_[ckey]));
    }
    for (const auto& ename : all_extern_order_) {
        out.externs.push_back(all_externs_[ename]);
    }
    for (int m = 0; m < num_mods; ++m) {
        const auto& ms = mod_states_[m];
        for (const auto& gname : ms.global_scope.var_order) {
            TypePtr gt = te_.resolve(ms.global_scope.vars.at(gname));
            if (te_.contains_typevar(gt)) {
                throw CompileError(SourceLoc{graph.modules[m].filepath, 1, 1},
                    "cannot infer type of variable '" + gname + "'; add a type annotation");
            }
            if (gt->kind == TypeKind::Dict) {
                validate_dict_key_type(gt->key_type, SourceLoc{graph.modules[m].filepath, 1, 1});
            }
            out.globals.push_back(TypedVar{gname, gt, "np_glob_" + ms.sym_prefix + gname});
        }
    }
    out.functions = std::move(typed_funcs_);
    out.top_level_stmts = std::move(all_top_level);
    out.entry_main_symbol = entry_main_sym;
    out.entry_main_return_type = entry_main_ret;
    return out;
}

TypeChecker::FuncSig TypeChecker::instantiate_function(
    const FuncDecl& decl,
    int owner_mod,
    const std::vector<TypePtr>& arg_types,
    const SourceLoc& call_loc
) {
    ModGuard guard(cur_mod_, owner_mod);
    const auto& ms = mod_states_[owner_mod];

    if (arg_types.size() != decl.params.size()) {
        throw CompileError(
            call_loc,
            "function '" + decl.name + "' expects " + std::to_string(decl.params.size()) +
            " argument(s), got " + std::to_string(arg_types.size())
        );
    }

    // Resolve and validate against parameter annotations
    std::vector<TypePtr> concrete_params;
    concrete_params.reserve(decl.params.size());
    for (size_t i = 0; i < decl.params.size(); ++i) {
        TypePtr actual = te_.resolve(arg_types[i]);
        if (te_.contains_typevar(actual)) {
            throw CompileError(
                call_loc,
                "cannot infer concrete type for argument " + std::to_string(i + 1) +
                " in call to '" + decl.name + "'"
            );
        }
        if (decl.params[i].type_annot.has_value()) {
            TypePtr expected = resolve_annot(*decl.params[i].type_annot);
            te_.unify(expected, actual, call_loc,
                "argument '" + decl.params[i].name + "' of '" + decl.name + "'");
            concrete_params.push_back(te_.resolve(expected));
        } else if (decl.is_method && i == 0 && decl.params[i].name == "self") {
            TypePtr expected = te_.t_class(ms.class_keys.at(decl.owner_class));
            te_.unify(expected, actual, call_loc, "method receiver 'self'");
            concrete_params.push_back(expected);
        } else {
            concrete_params.push_back(actual);
        }
    }

    // Build deterministic mangled symbol name
    std::ostringstream sym;
    if (decl.is_method) {
        sym << "np_m_" << ms.class_keys.at(decl.owner_class) << "_" << decl.name;
    } else {
        sym << "np_fn_" << ms.sym_prefix << decl.name;
    }
    for (const auto& pt : concrete_params) {
        sym << "__" << te_.mangle(pt);
    }
    std::string symbol = sym.str();

    auto it = instantiated_sigs_.find(symbol);
    if (it != instantiated_sigs_.end()) {
        return it->second;
    }

    TypePtr ret_type = decl.return_annot ? resolve_annot(*decl.return_annot) : te_.fresh_var();
    FuncSig sig;
    sig.symbol = symbol;
    sig.param_types = concrete_params;
    sig.return_type = ret_type;
    instantiated_sigs_[symbol] = sig;

    Scope fn_scope;
    fn_scope.is_global = false;
    std::vector<TypedVar> typed_params;
    for (size_t i = 0; i < decl.params.size(); ++i) {
        fn_scope.vars[decl.params[i].name] = concrete_params[i];
        typed_params.push_back(TypedVar{decl.params[i].name, concrete_params[i], ""});
    }

    std::vector<StmtPtr> body = clone_stmts(decl.body);
    bool saw_return = false;
    check_stmts(body, fn_scope, ret_type, false, saw_return);

    TypePtr final_ret = te_.resolve(ret_type);
    if (!saw_return) {
        if (decl.return_annot.has_value() && final_ret->kind != TypeKind::Void) {
            throw CompileError(decl.loc,
                "function '" + decl.name + "' is declared to return '" + te_.to_string(final_ret) +
                "' but has no 'return' statement");
        }
        if (final_ret->kind == TypeKind::TypeVar) {
            te_.unify(final_ret, te_.t_void(), decl.loc, "implicit void return");
            final_ret = te_.t_void();
        }
    } else if (final_ret->kind != TypeKind::Void && !definitely_returns(body)) {
        throw CompileError(decl.loc,
            "not all code paths in function '" + decl.name + "' return a value of type '" +
            te_.to_string(final_ret) + "'");
    }
    instantiated_sigs_[symbol].return_type = final_ret;

    std::vector<TypedVar> locals;
    for (const auto& vname : fn_scope.var_order) {
        locals.push_back(TypedVar{vname, te_.resolve(fn_scope.vars[vname]), ""});
    }

    TypedFunc tf;
    tf.symbol = symbol;
    tf.display_name = decl.is_method ? (decl.owner_class + "." + decl.name) : decl.name;
    tf.params = std::move(typed_params);
    tf.return_type = final_ret;
    tf.locals = std::move(locals);
    tf.body = std::move(body);
    typed_funcs_.push_back(std::move(tf));

    return instantiated_sigs_[symbol];
}

void TypeChecker::check_stmts(
    std::vector<StmtPtr>& stmts,
    Scope& scope,
    TypePtr expected_ret,
    bool in_loop,
    bool& saw_return
) {
    for (auto& s : stmts) {
        check_stmt(*s, scope, expected_ret, in_loop, saw_return);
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
                    auto [cur_ty, gsym] = lookup_var_with_global(var->name, scope);
                    if (!cur_ty) {
                        throw CompileError(stmt.loc, "cannot use augmented assignment on undefined variable '" + var->name + "'");
                    }
                    var->resolved_global_symbol = gsym;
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

                TypePtr rhs_ty = check_expr(*n.value, scope);
                if (rhs_ty->kind == TypeKind::Void) {
                    throw CompileError(stmt.loc, "cannot assign 'void' expression to variable '" + var->name + "'");
                }

                auto it = scope.vars.find(var->name);
                if (it == scope.vars.end()) {
                    TypePtr var_ty = rhs_ty;
                    if (n.type_annot.has_value()) {
                        TypePtr annot_ty = resolve_annot(*n.type_annot);
                        te_.unify(annot_ty, rhs_ty, stmt.loc, "initializing '" + var->name + "'");
                        var_ty = te_.resolve(annot_ty);
                    }
                    scope.vars[var->name] = var_ty;
                    scope.var_order.push_back(var->name);
                    if (scope.is_global) {
                        var->resolved_global_symbol = "@np_glob_" + mod_states_[cur_mod_].sym_prefix + var->name;
                    }
                    n.target->inferred_type = var_ty;
                    n.var_type = var_ty;
                    n.is_new_var = true;
                } else {
                    if (n.type_annot.has_value()) {
                        TypePtr annot_ty = resolve_annot(*n.type_annot);
                        te_.unify(it->second, annot_ty, stmt.loc, "re-annotation of '" + var->name + "'");
                    }
                    te_.unify(it->second, rhs_ty, stmt.loc, "assignment to '" + var->name + "'");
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
                        te_.unify(elem_ty, rhs_ty, stmt.loc, "list element assignment");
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
                        te_.unify(val_ty, rhs_ty, stmt.loc, "dict value assignment");
                    }
                    n.target->inferred_type = te_.resolve(val_ty);
                    n.var_type = n.target->inferred_type;
                } else {
                    throw CompileError(stmt.loc, "index assignment requires a list or dict, got '" + te_.to_string(obj_ty) + "'");
                }
            } else if (auto* mem = std::get_if<MemberExpr>(&n.target->node)) {
                if (n.type_annot.has_value()) {
                    throw CompileError(stmt.loc, "type annotations are only allowed on variable assignments");
                }
                TypePtr obj_ty = te_.resolve(check_expr(*mem->object, scope));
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
                TypePtr rhs_ty = te_.resolve(check_expr(*n.value, scope));
                if (n.aug_op.has_value()) {
                    if (!TypeEngine::is_numeric(field_ty) || !TypeEngine::is_numeric(rhs_ty)) {
                        throw CompileError(stmt.loc, "invalid augmented assignment on field '" + mem->member + "'");
                    }
                    if (field_ty->kind == TypeKind::Int && (rhs_ty->kind == TypeKind::Float || *n.aug_op == BinOp::Div)) {
                        throw CompileError(stmt.loc, "cannot assign 'float' to 'int' field '" + mem->member + "'");
                    }
                } else {
                    te_.unify(field_ty, rhs_ty, stmt.loc, "field assignment '" + mem->member + "'");
                }
                n.target->inferred_type = field_ty;
                n.var_type = field_ty;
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
                TypePtr val_ty = check_expr(*n.value, scope);
                te_.unify(expected_ret, val_ty, stmt.loc, "return value");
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
            TypePtr cty = check_expr(*n.cond, scope);
            te_.unify(te_.t_bool(), cty, n.cond->loc, "'if' condition must be 'bool'");
            check_stmts(n.then_body, scope, expected_ret, in_loop, saw_return);
            for (auto& br : n.elif_branches) {
                TypePtr ecty = check_expr(*br.cond, scope);
                te_.unify(te_.t_bool(), ecty, br.cond->loc, "'elif' condition must be 'bool'");
                check_stmts(br.body, scope, expected_ret, in_loop, saw_return);
            }
            check_stmts(n.else_body, scope, expected_ret, in_loop, saw_return);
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
                } else if (iter_ty->kind == TypeKind::Dict) {
                    n.var_type = te_.resolve(iter_ty->key_type);
                } else if (iter_ty->kind == TypeKind::Str) {
                    n.var_type = te_.t_str();
                } else {
                    throw CompileError(n.iterable->loc,
                        "cannot iterate over type '" + te_.to_string(iter_ty) + "' (expected range(...), list[T], dict[K, V], or str)");
                }
            }

            auto bind_loop_var = [&](const std::string& vname, TypePtr vty) -> TypePtr {
                auto it = scope.vars.find(vname);
                if (it == scope.vars.end()) {
                    scope.vars[vname] = vty;
                    scope.var_order.push_back(vname);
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
        } else {
            throw CompileError(stmt.loc, "nested function/class/import declarations are not supported");
        }
    }, stmt.node);
}

TypePtr TypeChecker::check_expr(Expr& expr, Scope& scope) {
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
        } else if constexpr (std::is_same_v<T, NoneLitExpr>) {
            return te_.t_void();
        } else if constexpr (std::is_same_v<T, VarExpr>) {
            auto [ty, gsym] = lookup_var_with_global(n.name, scope);
            if (!ty) {
                throw CompileError(expr.loc, "undefined variable '" + n.name + "'");
            }
            n.resolved_global_symbol = gsym;
            return ty;
        } else if constexpr (std::is_same_v<T, ListLitExpr>) {
            if (n.elements.empty()) {
                return te_.t_list(te_.fresh_var());
            }
            TypePtr elem_ty = check_expr(*n.elements[0], scope);
            for (size_t i = 1; i < n.elements.size(); ++i) {
                TypePtr et = check_expr(*n.elements[i], scope);
                te_.unify(elem_ty, et, n.elements[i]->loc, "list element " + std::to_string(i));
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
            TypePtr key_ty = check_expr(*n.entries[0].first, scope);
            validate_dict_key_type(key_ty, n.entries[0].first->loc);
            TypePtr val_ty = check_expr(*n.entries[0].second, scope);
            for (size_t i = 1; i < n.entries.size(); ++i) {
                TypePtr kt = check_expr(*n.entries[i].first, scope);
                te_.unify(key_ty, kt, n.entries[i].first->loc, "dict key " + std::to_string(i));
                validate_dict_key_type(key_ty, n.entries[i].first->loc);
                TypePtr vt = check_expr(*n.entries[i].second, scope);
                te_.unify(val_ty, vt, n.entries[i].second->loc, "dict value " + std::to_string(i));
            }
            return te_.t_dict(te_.resolve(key_ty), te_.resolve(val_ty));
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
            if (!TypeEngine::is_numeric(op_ty)) {
                throw CompileError(expr.loc, "unary arithmetic operator requires 'int' or 'float', got '" + te_.to_string(op_ty) + "'");
            }
            return op_ty;
        } else if constexpr (std::is_same_v<T, BinaryExpr>) {
            TypePtr lt = te_.resolve(check_expr(*n.lhs, scope));
            TypePtr rt = te_.resolve(check_expr(*n.rhs, scope));

            switch (n.op) {
                case BinOp::And:
                case BinOp::Or:
                    te_.unify(te_.t_bool(), lt, n.lhs->loc, "logical operator operand");
                    te_.unify(te_.t_bool(), rt, n.rhs->loc, "logical operator operand");
                    return te_.t_bool();

                case BinOp::Eq:
                case BinOp::Neq:
                    if (TypeEngine::is_numeric(lt) && TypeEngine::is_numeric(rt)) {
                        return te_.t_bool();
                    }
                    te_.unify(lt, rt, expr.loc, "equality comparison");
                    if (lt->kind == TypeKind::Class && class_methods_[lt->class_name].count("__eq__")) {
                        if (typed_classes_[lt->class_name].eq_symbol.empty()) {
                            const FuncDecl* eqd = class_methods_[lt->class_name].at("__eq__");
                            if (eqd->params.size() != 2) {
                                throw CompileError(eqd->loc, "'__eq__' must take 2 parameters (self, other)");
                            }
                            FuncSig sig = instantiate_function(*eqd, class_owner_mod_[lt->class_name], {lt, rt}, expr.loc);
                            te_.unify(te_.t_bool(), sig.return_type, eqd->loc, "'__eq__' must return 'bool'");
                            typed_classes_[lt->class_name].eq_symbol = sig.symbol;
                        }
                    }
                    return te_.t_bool();

                case BinOp::Lt:
                case BinOp::Le:
                case BinOp::Gt:
                case BinOp::Ge:
                    if (TypeEngine::is_numeric(lt) && TypeEngine::is_numeric(rt)) {
                        return te_.t_bool();
                    }
                    if (lt->kind == TypeKind::Str && rt->kind == TypeKind::Str) {
                        return te_.t_bool();
                    }
                    throw CompileError(expr.loc, "cannot compare '" + te_.to_string(lt) + "' and '" + te_.to_string(rt) + "'");

                case BinOp::Add:
                    if (lt->kind == TypeKind::Str && rt->kind == TypeKind::Str) return te_.t_str();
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
                    if (TypeEngine::is_numeric(lt) && TypeEngine::is_numeric(rt)) {
                        return (lt->kind == TypeKind::Float || rt->kind == TypeKind::Float) ? te_.t_float() : te_.t_int();
                    }
                    throw CompileError(expr.loc, "cannot apply '+' to '" + te_.to_string(lt) + "' and '" + te_.to_string(rt) + "'");

                case BinOp::Mul:
                    if ((lt->kind == TypeKind::Str && rt->kind == TypeKind::Int) ||
                        (lt->kind == TypeKind::Int && rt->kind == TypeKind::Str)) {
                        return te_.t_str();
                    }
                    if (TypeEngine::is_numeric(lt) && TypeEngine::is_numeric(rt)) {
                        return (lt->kind == TypeKind::Float || rt->kind == TypeKind::Float) ? te_.t_float() : te_.t_int();
                    }
                    throw CompileError(expr.loc, "cannot apply '*' to '" + te_.to_string(lt) + "' and '" + te_.to_string(rt) + "'");

                case BinOp::Sub:
                case BinOp::Mod:
                    if (TypeEngine::is_numeric(lt) && TypeEngine::is_numeric(rt)) {
                        return (lt->kind == TypeKind::Float || rt->kind == TypeKind::Float) ? te_.t_float() : te_.t_int();
                    }
                    throw CompileError(expr.loc, "arithmetic operator requires numeric operands, got '" +
                        te_.to_string(lt) + "' and '" + te_.to_string(rt) + "'");

                case BinOp::Div:
                    if (TypeEngine::is_numeric(lt) && TypeEngine::is_numeric(rt)) {
                        return te_.t_float();
                    }
                    throw CompileError(expr.loc, "'/' requires numeric operands, got '" +
                        te_.to_string(lt) + "' and '" + te_.to_string(rt) + "'");

                case BinOp::FloorDiv:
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
                    throw CompileError(expr.loc, "membership operator requires 'dict', 'list', or 'str' on right-hand side, got '" +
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
            throw CompileError(expr.loc, "cannot index into type '" + te_.to_string(obj_ty) + "'");
        } else if constexpr (std::is_same_v<T, SliceExpr>) {
            TypePtr obj_ty = te_.resolve(check_expr(*n.object, scope));
            if (obj_ty->kind != TypeKind::List && obj_ty->kind != TypeKind::Str) {
                throw CompileError(expr.loc, "cannot slice type '" + te_.to_string(obj_ty) + "' (expected 'list' or 'str')");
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
            // Check module attribute access: `mod.GLOBAL_VAR`
            if (auto* v = std::get_if<VarExpr>(&n.object->node)) {
                auto [var_ty, _] = lookup_var_with_global(v->name, scope);
                const auto& cur = mod_states_[cur_mod_];
                auto ait = cur.module_aliases.find(v->name);
                if (!var_ty && ait != cur.module_aliases.end()) {
                    const auto& target = mod_states_[ait->second];
                    auto git = target.global_scope.vars.find(n.member);
                    if (git == target.global_scope.vars.end()) {
                        throw CompileError(expr.loc, "module '" + target.name + "' has no global '" + n.member + "'");
                    }
                    n.resolved_global_symbol = "@np_glob_" + target.sym_prefix + n.member;
                    return te_.resolve(git->second);
                }
            }

            TypePtr obj_ty = te_.resolve(check_expr(*n.object, scope));
            if (obj_ty->kind != TypeKind::Class) {
                throw CompileError(expr.loc, "type '" + te_.to_string(obj_ty) + "' has no field '" + n.member + "'");
            }
            const TypedClass& tcls = typed_classes_.at(obj_ty->class_name);
            for (size_t i = 0; i < tcls.fields.size(); ++i) {
                if (tcls.fields[i].name == n.member) {
                    n.field_index = static_cast<int>(i);
                    return tcls.fields[i].type;
                }
            }
            throw CompileError(expr.loc, "class '" + tcls.display_name + "' has no field '" + n.member + "'");
        } else {
            static_assert(std::is_same_v<T, CallExpr>);
            return check_call(n, expr.loc, scope);
        }
    }, expr.node);

    expr.inferred_type = te_.resolve(result);
    return expr.inferred_type;
}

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
        for (auto& a : call.args) {
            arg_types.push_back(te_.resolve(check_expr(*a, scope)));
        }
        FuncSig sig = instantiate_function(*init_it->second, class_owner_mod_[class_key], arg_types, loc);
        if (te_.resolve(sig.return_type)->kind != TypeKind::Void) {
            throw CompileError(init_it->second->loc, "'__init__' must not return a value");
        }
        call.is_constructor = true;
        call.class_name = class_key;
        call.init_symbol = sig.symbol;
        return te_.t_class(class_key);
    }

    if (call.args.size() > tcls.fields.size()) {
        throw CompileError(loc, "constructor '" + display_name + "' takes at most " +
            std::to_string(tcls.fields.size()) + " argument(s), got " + std::to_string(call.args.size()));
    }
    for (size_t i = 0; i < call.args.size(); ++i) {
        TypePtr aty = check_expr(*call.args[i], scope);
        te_.unify(tcls.fields[i].type, aty, call.args[i]->loc,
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

TypePtr TypeChecker::check_call(CallExpr& call, const SourceLoc& loc, Scope& scope) {
    // Module-qualified call (`mod.func(...)`) or method call (`obj.method(...)`)
    if (auto* mem = std::get_if<MemberExpr>(&call.callee->node)) {
        if (auto* v = std::get_if<VarExpr>(&mem->object->node)) {
            auto [var_ty, _] = lookup_var_with_global(v->name, scope);
            const auto& cur = mod_states_[cur_mod_];
            auto ait = cur.module_aliases.find(v->name);
            if (!var_ty && ait != cur.module_aliases.end()) {
                int target_id = ait->second;
                const auto& target = mod_states_[target_id];
                const std::string& sym_name = mem->member;

                if (target.class_keys.count(sym_name)) {
                    return check_class_constructor(call, target.class_keys.at(sym_name), sym_name, loc, scope);
                }
                if (target.extern_funcs.count(sym_name)) {
                    const TypedExternFunc& ext = target.extern_funcs.at(sym_name);
                    if (call.args.size() != ext.param_types.size()) {
                        throw CompileError(loc, "extern function '" + sym_name + "' expects " +
                            std::to_string(ext.param_types.size()) + " argument(s), got " + std::to_string(call.args.size()));
                    }
                    for (size_t i = 0; i < call.args.size(); ++i) {
                        TypePtr aty = check_expr(*call.args[i], scope);
                        te_.unify(ext.param_types[i], aty, call.args[i]->loc, "extern call '" + sym_name + "'");
                    }
                    call.resolved_callee_symbol = sym_name;
                    return ext.return_type;
                }
                auto fit = target.func_decls.find(sym_name);
                if (fit != target.func_decls.end()) {
                    std::vector<TypePtr> arg_types;
                    for (auto& a : call.args) {
                        arg_types.push_back(te_.resolve(check_expr(*a, scope)));
                    }
                    FuncSig sig = instantiate_function(*fit->second, target_id, arg_types, loc);
                    call.resolved_callee_symbol = sig.symbol;
                    return te_.resolve(sig.return_type);
                }
                throw CompileError(loc, "module '" + target.name + "' has no function or class '" + sym_name + "'");
            }
        }

        TypePtr obj_ty = te_.resolve(check_expr(*mem->object, scope));

        if (obj_ty->kind == TypeKind::List) {
            return check_list_method(call, *mem, obj_ty, loc, scope);
        }

        if (obj_ty->kind == TypeKind::Dict) {
            return check_dict_method(call, *mem, obj_ty, loc, scope);
        }

        if (obj_ty->kind == TypeKind::Str) {
            return check_str_method(call, *mem, loc, scope);
        }

        if (obj_ty->kind == TypeKind::Class) {
            auto mit = class_methods_[obj_ty->class_name].find(mem->member);
            if (mit == class_methods_[obj_ty->class_name].end()) {
                throw CompileError(loc, "class '" + typed_classes_.at(obj_ty->class_name).display_name +
                    "' has no method '" + mem->member + "'");
            }
            const FuncDecl* mdecl = mit->second;
            std::vector<TypePtr> arg_types;
            arg_types.push_back(obj_ty); // self
            for (auto& a : call.args) {
                arg_types.push_back(te_.resolve(check_expr(*a, scope)));
            }
            FuncSig sig = instantiate_function(*mdecl, class_owner_mod_[obj_ty->class_name], arg_types, loc);
            call.is_method_call = true;
            call.resolved_callee_symbol = sig.symbol;
            return te_.resolve(sig.return_type);
        }

        throw CompileError(loc, "type '" + te_.to_string(obj_ty) + "' has no method '" + mem->member + "'");
    }

    // Direct call: `name(args...)`
    auto* var = std::get_if<VarExpr>(&call.callee->node);
    if (!var) {
        throw CompileError(loc, "callee must be a function name, class name, or method");
    }

    const std::string& name = var->name;

    // 1. Built-in functions
    static const std::vector<std::string> builtins = {
        "print", "len", "str", "int", "float", "bool", "abs", "min", "max", "sqrt", "assert",
        "enumerate", "zip", "args", "input", "read_file", "write_file", "file_exists", "exit"
    };
    if (std::find(builtins.begin(), builtins.end(), name) != builtins.end()) {
        return check_builtin_call(call, name, loc, scope);
    }

    const auto& cur = mod_states_[cur_mod_];

    // 2. Local module class constructor
    if (cur.class_keys.count(name)) {
        return check_class_constructor(call, cur.class_keys.at(name), name, loc, scope);
    }

    // 3. Local module extern C function
    if (cur.extern_funcs.count(name)) {
        const TypedExternFunc& ext = cur.extern_funcs.at(name);
        if (call.args.size() != ext.param_types.size()) {
            throw CompileError(loc, "extern function '" + name + "' expects " +
                std::to_string(ext.param_types.size()) + " argument(s), got " + std::to_string(call.args.size()));
        }
        for (size_t i = 0; i < call.args.size(); ++i) {
            TypePtr aty = check_expr(*call.args[i], scope);
            te_.unify(ext.param_types[i], aty, call.args[i]->loc, "extern call '" + name + "'");
        }
        call.resolved_callee_symbol = name;
        return ext.return_type;
    }

    // 4. Local module user-defined function
    auto fit = cur.func_decls.find(name);
    if (fit != cur.func_decls.end()) {
        std::vector<TypePtr> arg_types;
        for (auto& a : call.args) {
            arg_types.push_back(te_.resolve(check_expr(*a, scope)));
        }
        FuncSig sig = instantiate_function(*fit->second, cur_mod_, arg_types, loc);
        call.resolved_callee_symbol = sig.symbol;
        return te_.resolve(sig.return_type);
    }

    // 5. Symbol imported via `from mod import name`
    auto iit = cur.imported_symbols.find(name);
    if (iit != cur.imported_symbols.end()) {
        int target_id = iit->second.first;
        const std::string& orig = iit->second.second;
        const auto& target = mod_states_[target_id];

        if (target.class_keys.count(orig)) {
            return check_class_constructor(call, target.class_keys.at(orig), orig, loc, scope);
        }
        if (target.extern_funcs.count(orig)) {
            const TypedExternFunc& ext = target.extern_funcs.at(orig);
            if (call.args.size() != ext.param_types.size()) {
                throw CompileError(loc, "extern function '" + orig + "' expects " +
                    std::to_string(ext.param_types.size()) + " argument(s), got " + std::to_string(call.args.size()));
            }
            for (size_t i = 0; i < call.args.size(); ++i) {
                TypePtr aty = check_expr(*call.args[i], scope);
                te_.unify(ext.param_types[i], aty, call.args[i]->loc, "extern call '" + orig + "'");
            }
            call.resolved_callee_symbol = orig;
            return ext.return_type;
        }
        auto tfit = target.func_decls.find(orig);
        if (tfit != target.func_decls.end()) {
            std::vector<TypePtr> arg_types;
            for (auto& a : call.args) {
                arg_types.push_back(te_.resolve(check_expr(*a, scope)));
            }
            FuncSig sig = instantiate_function(*tfit->second, target_id, arg_types, loc);
            call.resolved_callee_symbol = sig.symbol;
            return te_.resolve(sig.return_type);
        }
    }

    throw CompileError(loc, "undefined function '" + name + "'");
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
        TypePtr val_ty = check_expr(*call.args[0], scope);
        te_.unify(list_ty->elem, val_ty, call.args[0]->loc, "list.append");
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
    throw CompileError(loc, "list has no method '" + mem.member + "'");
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
        TypePtr dty = check_expr(*call.args[1], scope);
        te_.unify(dict_ty->val_type, dty, call.args[1]->loc, "dict.get default");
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
    if (mem.member == "items") {
        if (!call.args.empty()) {
            throw CompileError(loc, "'dict.items' takes 0 arguments");
        }
        call.builtin_name = "dict_items";
        return te_.t_list(te_.t_tuple({te_.resolve(dict_ty->key_type), te_.resolve(dict_ty->val_type)}));
    }
    throw CompileError(loc, "dict has no method '" + mem.member + "'");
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
    throw CompileError(loc, "str has no method '" + mem.member + "'");
}

void TypeChecker::bind_assign_target(Expr& target, TypePtr rhs_ty, const SourceLoc& loc, Scope& scope) {
    if (auto* var = std::get_if<VarExpr>(&target.node)) {
        auto it = scope.vars.find(var->name);
        if (it == scope.vars.end()) {
            scope.vars[var->name] = rhs_ty;
            scope.var_order.push_back(var->name);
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
        throw CompileError(loc, "index assignment requires a list or dict");
    }
    if (auto* mem = std::get_if<MemberExpr>(&target.node)) {
        TypePtr obj_ty = te_.resolve(check_expr(*mem->object, scope));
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

TypePtr TypeChecker::check_builtin_call(
    CallExpr& call,
    const std::string& name,
    const SourceLoc& loc,
    Scope& scope
) {
    call.is_builtin = true;
    call.builtin_name = name;

    std::vector<TypePtr> arg_types;
    for (auto& a : call.args) {
        arg_types.push_back(te_.resolve(check_expr(*a, scope)));
    }

    if (name == "print") {
        for (size_t i = 0; i < arg_types.size(); ++i) {
            TypePtr t = arg_types[i];
            if (t->kind == TypeKind::Void) {
                throw CompileError(call.args[i]->loc, "cannot print 'void' value");
            }
        }
        return te_.t_void();
    }

    if (name == "len") {
        if (arg_types.size() != 1) throw CompileError(loc, "'len()' expects 1 argument");
        TypePtr t = arg_types[0];
        if (t->kind != TypeKind::Str && t->kind != TypeKind::List &&
            t->kind != TypeKind::Dict && t->kind != TypeKind::Tuple) {
            throw CompileError(loc, "'len()' expects 'str', 'list', 'dict', or 'tuple', got '" + te_.to_string(t) + "'");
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
        if (arg_types[0]->kind == TypeKind::Void) {
            throw CompileError(loc, "'str()' cannot convert type 'void'");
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

    throw CompileError(loc, "unknown builtin '" + name + "'");
}

void TypeChecker::finalize_stmts(std::vector<StmtPtr>& stmts) {
    for (auto& s : stmts) {
        std::visit([&](auto& n) {
            using T = std::decay_t<decltype(n)>;
            if constexpr (std::is_same_v<T, ExprStmt>) {
                finalize_expr(*n.expr);
            } else if constexpr (std::is_same_v<T, AssignStmt>) {
                finalize_expr(*n.target);
                finalize_expr(*n.value);
                if (n.var_type) {
                    n.var_type = te_.resolve(n.var_type);
                    if (te_.contains_typevar(n.var_type)) {
                        throw CompileError(s->loc, "cannot infer concrete type; add a type annotation");
                    }
                }
            } else if constexpr (std::is_same_v<T, UnpackAssignStmt>) {
                for (auto& t : n.targets) finalize_expr(*t);
                finalize_expr(*n.value);
            } else if constexpr (std::is_same_v<T, ReturnStmt>) {
                if (n.value) finalize_expr(*n.value);
            } else if constexpr (std::is_same_v<T, IfStmt>) {
                finalize_expr(*n.cond);
                finalize_stmts(n.then_body);
                for (auto& br : n.elif_branches) {
                    finalize_expr(*br.cond);
                    finalize_stmts(br.body);
                }
                finalize_stmts(n.else_body);
            } else if constexpr (std::is_same_v<T, WhileStmt>) {
                finalize_expr(*n.cond);
                finalize_stmts(n.body);
            } else if constexpr (std::is_same_v<T, ForStmt>) {
                finalize_expr(*n.iterable);
                if (n.var_type) {
                    n.var_type = te_.resolve(n.var_type);
                    if (te_.contains_typevar(n.var_type)) {
                        throw CompileError(s->loc, "cannot infer loop variable type");
                    }
                }
                for (auto& vt : n.var_types) {
                    vt = te_.resolve(vt);
                    if (te_.contains_typevar(vt)) {
                        throw CompileError(s->loc, "cannot infer loop variable type");
                    }
                }
                finalize_stmts(n.body);
            }
        }, s->node);
    }
}

void TypeChecker::finalize_expr(Expr& expr) {
    if (expr.inferred_type) {
        expr.inferred_type = te_.resolve(expr.inferred_type);
        if (te_.contains_typevar(expr.inferred_type)) {
            throw CompileError(expr.loc, "cannot infer concrete type for expression (got '" +
                te_.to_string(expr.inferred_type) + "'); add a type annotation");
        }
        if (expr.inferred_type->kind == TypeKind::Dict) {
            validate_dict_key_type(expr.inferred_type->key_type, expr.loc);
        }
    }
    std::visit([&](auto& n) {
        using T = std::decay_t<decltype(n)>;
        if constexpr (std::is_same_v<T, ListLitExpr>) {
            for (auto& el : n.elements) finalize_expr(*el);
        } else if constexpr (std::is_same_v<T, TupleLitExpr>) {
            for (auto& el : n.elements) finalize_expr(*el);
        } else if constexpr (std::is_same_v<T, DictLitExpr>) {
            for (auto& [k, v] : n.entries) {
                finalize_expr(*k);
                finalize_expr(*v);
            }
        } else if constexpr (std::is_same_v<T, FStringExpr>) {
            for (auto& p : n.parts) finalize_expr(*p);
        } else if constexpr (std::is_same_v<T, UnaryExpr>) {
            finalize_expr(*n.operand);
        } else if constexpr (std::is_same_v<T, BinaryExpr>) {
            finalize_expr(*n.lhs);
            finalize_expr(*n.rhs);
        } else if constexpr (std::is_same_v<T, CallExpr>) {
            if (auto* mem = std::get_if<MemberExpr>(&n.callee->node)) {
                if (mem->resolved_global_symbol.empty() && !n.is_constructor &&
                    (!mem->object->inferred_type || mem->object->inferred_type->kind != TypeKind::Void)) {
                    // Only finalize receiver if it was typechecked (not a module alias)
                    if (mem->object->inferred_type) {
                        finalize_expr(*mem->object);
                    }
                }
            }
            for (auto& a : n.args) finalize_expr(*a);
        } else if constexpr (std::is_same_v<T, IndexExpr>) {
            finalize_expr(*n.object);
            finalize_expr(*n.index);
        } else if constexpr (std::is_same_v<T, SliceExpr>) {
            finalize_expr(*n.object);
            if (n.start) finalize_expr(*n.start);
            if (n.stop) finalize_expr(*n.stop);
            if (n.step) finalize_expr(*n.step);
        } else if constexpr (std::is_same_v<T, MemberExpr>) {
            if (n.resolved_global_symbol.empty() && n.object->inferred_type) {
                finalize_expr(*n.object);
            }
        }
    }, expr.node);
}

} // namespace newpy
