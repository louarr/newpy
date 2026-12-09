#include "typechecker.hpp"
#include "parser.hpp"
#include <algorithm>
#include <sstream>

namespace newpy {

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
    auto wrap_opt = [&](TypePtr base) -> TypePtr {
        if (!annot.is_optional) return base;
        if (base->kind == TypeKind::Void) {
            throw CompileError(annot.loc, "cannot create optional type from 'void'");
        }
        if (base->kind == TypeKind::Optional) {
            throw CompileError(annot.loc, "nested optional type is not supported");
        }
        return te_.t_optional(std::move(base));
    };

    if (annot.is_func) {
        std::vector<TypePtr> ptypes;
        ptypes.reserve(annot.param_annots.size());
        for (const auto& pa : annot.param_annots) {
            TypePtr pt = resolve_annot(pa);
            if (pt->kind == TypeKind::Void) {
                throw CompileError(pa.loc, "function parameter type cannot be 'void'");
            }
            ptypes.push_back(std::move(pt));
        }
        TypePtr rt = annot.return_annot ? resolve_annot(*annot.return_annot) : te_.t_void();
        return wrap_opt(te_.t_func(std::move(ptypes), std::move(rt)));
    }

    if (annot.array_size >= 0) {
        if (annot.is_optional) {
            throw CompileError(annot.loc, "fixed-size C array type cannot be optional");
        }
        TypeAnnot base_annot = annot;
        base_annot.array_size = -1;
        auto [ffi_spec, np_el] = resolve_ffi_annot(base_annot, false);
        return te_.t_fixed_array(np_el, annot.array_size, ffi_spec.kind, ffi_spec.struct_key);
    }

    if (!annot.module_qualifier.empty()) {
        const auto& mod = mod_states_[cur_mod_];
        auto mit = mod.module_aliases.find(annot.module_qualifier);
        if (mit != mod.module_aliases.end()) mod.used_module_aliases.insert(annot.module_qualifier);
        if (mit == mod.module_aliases.end()) {
            throw CompileError(annot.loc, "unknown module '" + annot.module_qualifier + "' in type annotation");
        }
        const auto& target = mod_states_[mit->second];
        auto cit = target.class_keys.find(annot.name);
        if (cit != target.class_keys.end()) {
            if (!annot.type_args.empty()) {
                throw CompileError(annot.loc, "class '" + annot.name + "' does not take type arguments");
            }
            return wrap_opt(te_.t_class(cit->second));
        }
        auto sit = target.struct_keys.find(annot.name);
        if (sit != target.struct_keys.end()) {
            if (!annot.type_args.empty()) {
                throw CompileError(annot.loc, "struct '" + annot.name + "' does not take type arguments");
            }
            return wrap_opt(te_.t_struct(sit->second));
        }
        auto gcit = target.generic_classes.find(annot.name);
        if (gcit != target.generic_classes.end()) {
            const ClassDecl* gcls = gcit->second;
            if (annot.type_args.size() != gcls->type_params.size()) {
                throw CompileError(annot.loc, "generic class '" + annot.name + "' expects " +
                    std::to_string(gcls->type_params.size()) + " type argument(s), got " +
                    std::to_string(annot.type_args.size()));
            }
            std::vector<TypePtr> targs;
            targs.reserve(annot.type_args.size());
            for (const auto& ta : annot.type_args) targs.push_back(te_.resolve(resolve_annot(ta)));
            if (allow_unresolved_generic_) {
                for (const auto& ta : targs) if (te_.contains_typevar(ta)) return wrap_opt(te_.fresh_var());
            }
            std::string key = instantiate_generic_class(mit->second, annot.name, targs, annot.loc);
            return wrap_opt(te_.t_class(key));
        }
        auto geit = target.generic_enums.find(annot.name);
        if (geit != target.generic_enums.end()) {
            const EnumDecl* gen = geit->second;
            if (annot.type_args.size() != gen->type_params.size()) {
                throw CompileError(annot.loc, "generic enum '" + annot.name + "' expects " +
                    std::to_string(gen->type_params.size()) + " type argument(s), got " +
                    std::to_string(annot.type_args.size()));
            }
            std::vector<TypePtr> targs;
            targs.reserve(annot.type_args.size());
            for (const auto& ta : annot.type_args) targs.push_back(te_.resolve(resolve_annot(ta)));
            if (allow_unresolved_generic_) {
                for (const auto& ta : targs) if (te_.contains_typevar(ta)) return wrap_opt(te_.fresh_var());
            }
            std::string key = instantiate_generic_enum(mit->second, annot.name, targs, annot.loc);
            return wrap_opt(te_.t_enum(key));
        }
        auto tait = target.type_aliases.find(annot.name);
        if (tait != target.type_aliases.end()) {
            return wrap_opt(resolve_type_alias(mit->second, *tait->second, annot.type_args, annot.loc));
        }
        auto eit = target.enum_keys.find(annot.name);
        if (eit != target.enum_keys.end()) {
            if (!annot.type_args.empty()) {
                throw CompileError(annot.loc, "enum '" + annot.name + "' does not take type arguments");
            }
            return wrap_opt(te_.t_enum(eit->second));
        }
        throw CompileError(annot.loc, "module '" + target.name + "' has no class, struct, enum, or type alias '" + annot.name + "'");
    }

    if (annot.module_qualifier.empty()) {
        auto tpit = active_type_params_.find(annot.name);
        if (tpit != active_type_params_.end()) {
            if (!annot.type_args.empty()) {
                throw CompileError(annot.loc, "type parameter '" + annot.name + "' does not take type arguments");
            }
            return wrap_opt(te_.resolve(tpit->second));
        }
    }

    if (annot.name == "int" || annot.name == "i8" || annot.name == "u8" || annot.name == "i16" ||
        annot.name == "u16" || annot.name == "i32" || annot.name == "u32" || annot.name == "i64" ||
        annot.name == "u64" || annot.name == "c_char" || annot.name == "c_uchar" || annot.name == "byte" ||
        annot.name == "c_short" || annot.name == "c_ushort" || annot.name == "c_int" || annot.name == "c_uint" ||
        annot.name == "c_longlong" || annot.name == "c_ulonglong") {
        if (!annot.type_args.empty()) throw CompileError(annot.loc, "'" + annot.name + "' does not take type arguments");
        return wrap_opt(te_.t_int());
    }
    if (annot.name == "float" || annot.name == "f32" || annot.name == "f64" ||
        annot.name == "c_float" || annot.name == "c_double") {
        if (!annot.type_args.empty()) throw CompileError(annot.loc, "'" + annot.name + "' does not take type arguments");
        return wrap_opt(te_.t_float());
    }
    if (annot.name == "bool" || annot.name == "c_bool") {
        if (!annot.type_args.empty()) throw CompileError(annot.loc, "'bool' does not take type arguments");
        return wrap_opt(te_.t_bool());
    }
    if (annot.name == "str" || annot.name == "c_str") {
        if (!annot.type_args.empty()) throw CompileError(annot.loc, "'str' does not take type arguments");
        return wrap_opt(te_.t_str());
    }
    if (annot.name == "void" || annot.name == "None") {
        if (!annot.type_args.empty()) throw CompileError(annot.loc, "'void' does not take type arguments");
        return wrap_opt(te_.t_void());
    }
    if (annot.name == "ptr" || annot.name == "c_ptr" || annot.name == "void_ptr") {
        if (!annot.type_args.empty()) throw CompileError(annot.loc, "'ptr' does not take type arguments");
        return wrap_opt(te_.t_ptr());
    }
    if (annot.name == "bytes") {
        if (!annot.type_args.empty()) throw CompileError(annot.loc, "'bytes' does not take type arguments");
        return wrap_opt(te_.t_bytes());
    }
    if (annot.name == "list") {
        if (annot.type_args.size() != 1) {
            throw CompileError(annot.loc, "'list' requires exactly 1 type argument, e.g. list[int]");
        }
        return wrap_opt(te_.t_list(resolve_annot(annot.type_args[0])));
    }
    if (annot.name == "set") {
        if (annot.type_args.size() != 1) {
            throw CompileError(annot.loc, "'set' requires exactly 1 type argument, e.g. set[int]");
        }
        TypePtr et = resolve_annot(annot.type_args[0]);
        validate_dict_key_type(et, annot.type_args[0].loc);
        return wrap_opt(te_.t_set(et));
    }
    if (annot.name == "dict") {
        if (annot.type_args.size() != 2) {
            throw CompileError(annot.loc, "'dict' requires exactly 2 type arguments, e.g. dict[str, int]");
        }
        TypePtr kt = resolve_annot(annot.type_args[0]);
        validate_dict_key_type(kt, annot.type_args[0].loc);
        TypePtr vt = resolve_annot(annot.type_args[1]);
        return wrap_opt(te_.t_dict(std::move(kt), std::move(vt)));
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
        return wrap_opt(te_.t_tuple(std::move(elems)));
    }

    const auto& cur = mod_states_[cur_mod_];
    auto tait = cur.type_aliases.find(annot.name);
    if (tait != cur.type_aliases.end()) {
        return wrap_opt(resolve_type_alias(cur_mod_, *tait->second, annot.type_args, annot.loc));
    }
    auto gcit = cur.generic_classes.find(annot.name);
    if (gcit != cur.generic_classes.end()) {
        const ClassDecl* gcls = gcit->second;
        if (annot.type_args.size() != gcls->type_params.size()) {
            throw CompileError(annot.loc, "generic class '" + annot.name + "' expects " +
                std::to_string(gcls->type_params.size()) + " type argument(s), got " +
                std::to_string(annot.type_args.size()));
        }
        std::vector<TypePtr> targs;
        targs.reserve(annot.type_args.size());
        for (const auto& ta : annot.type_args) targs.push_back(te_.resolve(resolve_annot(ta)));
        if (allow_unresolved_generic_) {
            for (const auto& ta : targs) if (te_.contains_typevar(ta)) return wrap_opt(te_.fresh_var());
        }
        std::string key = instantiate_generic_class(cur_mod_, annot.name, targs, annot.loc);
        return wrap_opt(te_.t_class(key));
    }
    auto imp_gcit = cur.imported_symbols.find(annot.name);
    if (imp_gcit != cur.imported_symbols.end()) cur.used_imported_symbols.insert(annot.name);
    if (imp_gcit != cur.imported_symbols.end()) {
        int tid = imp_gcit->second.first;
        const std::string& orig = imp_gcit->second.second;
        auto tgcit = mod_states_[tid].generic_classes.find(orig);
        if (tgcit != mod_states_[tid].generic_classes.end()) {
            const ClassDecl* gcls = tgcit->second;
            if (annot.type_args.size() != gcls->type_params.size()) {
                throw CompileError(annot.loc, "generic class '" + annot.name + "' expects " +
                    std::to_string(gcls->type_params.size()) + " type argument(s), got " +
                    std::to_string(annot.type_args.size()));
            }
            std::vector<TypePtr> targs;
            targs.reserve(annot.type_args.size());
            for (const auto& ta : annot.type_args) targs.push_back(te_.resolve(resolve_annot(ta)));
            if (allow_unresolved_generic_) {
                for (const auto& ta : targs) if (te_.contains_typevar(ta)) return wrap_opt(te_.fresh_var());
            }
            std::string key = instantiate_generic_class(tid, orig, targs, annot.loc);
            return wrap_opt(te_.t_class(key));
        }
        auto tgeit = mod_states_[tid].generic_enums.find(orig);
        if (tgeit != mod_states_[tid].generic_enums.end()) {
            const EnumDecl* gen = tgeit->second;
            if (annot.type_args.size() != gen->type_params.size()) {
                throw CompileError(annot.loc, "generic enum '" + annot.name + "' expects " +
                    std::to_string(gen->type_params.size()) + " type argument(s), got " +
                    std::to_string(annot.type_args.size()));
            }
            std::vector<TypePtr> targs;
            targs.reserve(annot.type_args.size());
            for (const auto& ta : annot.type_args) targs.push_back(te_.resolve(resolve_annot(ta)));
            if (allow_unresolved_generic_) {
                for (const auto& ta : targs) if (te_.contains_typevar(ta)) return wrap_opt(te_.fresh_var());
            }
            std::string key = instantiate_generic_enum(tid, orig, targs, annot.loc);
            return wrap_opt(te_.t_enum(key));
        }
        auto ttait = mod_states_[tid].type_aliases.find(orig);
        if (ttait != mod_states_[tid].type_aliases.end()) {
            return wrap_opt(resolve_type_alias(tid, *ttait->second, annot.type_args, annot.loc));
        }
    }

    auto geit = cur.generic_enums.find(annot.name);
    if (geit != cur.generic_enums.end()) {
        const EnumDecl* gen = geit->second;
        if (annot.type_args.size() != gen->type_params.size()) {
            throw CompileError(annot.loc, "generic enum '" + annot.name + "' expects " +
                std::to_string(gen->type_params.size()) + " type argument(s), got " +
                std::to_string(annot.type_args.size()));
        }
        std::vector<TypePtr> targs;
        targs.reserve(annot.type_args.size());
        for (const auto& ta : annot.type_args) targs.push_back(te_.resolve(resolve_annot(ta)));
        if (allow_unresolved_generic_) {
            for (const auto& ta : targs) if (te_.contains_typevar(ta)) return wrap_opt(te_.fresh_var());
        }
        std::string key = instantiate_generic_enum(cur_mod_, annot.name, targs, annot.loc);
        return wrap_opt(te_.t_enum(key));
    }

    auto cit = cur.class_keys.find(annot.name);
    if (cit != cur.class_keys.end()) {
        if (!annot.type_args.empty()) {
            throw CompileError(annot.loc, "class '" + annot.name + "' does not take type arguments");
        }
        return wrap_opt(te_.t_class(cit->second));
    }

    auto sit = cur.struct_keys.find(annot.name);
    if (sit != cur.struct_keys.end()) {
        if (!annot.type_args.empty()) {
            throw CompileError(annot.loc, "struct '" + annot.name + "' does not take type arguments");
        }
        return wrap_opt(te_.t_struct(sit->second));
    }

    auto eit = cur.enum_keys.find(annot.name);
    if (eit != cur.enum_keys.end()) {
        if (!annot.type_args.empty()) {
            throw CompileError(annot.loc, "enum '" + annot.name + "' does not take type arguments");
        }
        return wrap_opt(te_.t_enum(eit->second));
    }

    auto iit = cur.imported_symbols.find(annot.name);
    if (iit != cur.imported_symbols.end()) cur.used_imported_symbols.insert(annot.name);
    if (iit != cur.imported_symbols.end()) {
        const auto& target = mod_states_[iit->second.first];
        auto tcit = target.class_keys.find(iit->second.second);
        if (tcit != target.class_keys.end()) {
            if (!annot.type_args.empty()) {
                throw CompileError(annot.loc, "class '" + annot.name + "' does not take type arguments");
            }
            return wrap_opt(te_.t_class(tcit->second));
        }
        auto tsit = target.struct_keys.find(iit->second.second);
        if (tsit != target.struct_keys.end()) {
            if (!annot.type_args.empty()) {
                throw CompileError(annot.loc, "struct '" + annot.name + "' does not take type arguments");
            }
            return wrap_opt(te_.t_struct(tsit->second));
        }
        auto teit = target.enum_keys.find(iit->second.second);
        if (teit != target.enum_keys.end()) {
            if (!annot.type_args.empty()) {
                throw CompileError(annot.loc, "enum '" + annot.name + "' does not take type arguments");
            }
            return wrap_opt(te_.t_enum(teit->second));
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
    if (!decl.type_params.empty()) return false;
    for (size_t i = 0; i < decl.params.size(); ++i) {
        if (decl.is_method && i == 0 && decl.params[i].name == "self") continue;
        if (!decl.params[i].type_annot.has_value()) return false;
    }
    return true;
}

bool TypeChecker::definitely_returns(const std::vector<StmtPtr>& stmts) const {
    for (const auto& s : stmts) {
        if (std::holds_alternative<ReturnStmt>(s->node) ||
            std::holds_alternative<RaiseStmt>(s->node)) {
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
        if (auto* ms = std::get_if<MatchStmt>(&s->node)) {
            if (ms->arms.empty()) continue;
            bool all_arms = true;
            for (const auto& arm : ms->arms) {
                if (!definitely_returns(arm.body)) {
                    all_arms = false;
                    break;
                }
            }
            if (all_arms) {
                return true;
            }
        }
        if (auto* ts = std::get_if<TryStmt>(&s->node)) {
            if (definitely_returns(ts->try_body) && definitely_returns(ts->catch_body)) {
                return true;
            }
        }
        if (auto* ws = std::get_if<WithStmt>(&s->node)) {
            if (definitely_returns(ws->body)) {
                return true;
            }
        }
    }
    return false;
}

ExternLinkMode TypeChecker::classify_extern_library(const std::string& library) {
    if (library.empty()) return ExternLinkMode::CRT;
    std::string low;
    low.reserve(library.size());
    for (char c : library) {
        low.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    auto ends_with = [&](const std::string& suf) {
        return low.size() >= suf.size() && low.compare(low.size() - suf.size(), suf.size(), suf) == 0;
    };
    if (ends_with(".dll") || ends_with(".so") || ends_with(".dylib") || low.find(".so.") != std::string::npos) {
        return ExternLinkMode::Dynamic;
    }
    return ExternLinkMode::ImportLib;
}

std::pair<size_t, size_t> TypeChecker::scalar_ffi_size_align(FfiType t) {
    switch (t) {
        case FfiType::I8:
        case FfiType::U8:
        case FfiType::Bool:
            return {1, 1};
        case FfiType::I16:
        case FfiType::U16:
            return {2, 2};
        case FfiType::I32:
        case FfiType::U32:
        case FfiType::F32:
            return {4, 4};
        case FfiType::I64:
        case FfiType::U64:
        case FfiType::F64:
        case FfiType::Str:
        case FfiType::Ptr:
        case FfiType::None:
            return {8, 8};
        case FfiType::Struct:
        case FfiType::Void:
            return {0, 1};
    }
    return {8, 8};
}

std::pair<FfiTypeSpec, TypePtr> TypeChecker::resolve_ffi_annot(const TypeAnnot& annot, bool is_return) {
    if (annot.is_func || annot.array_size >= 0 || !annot.type_args.empty() || annot.is_optional) {
        throw CompileError(annot.loc, "FFI boundary type must be a non-optional scalar, 'str', 'ptr', struct, or 'void'");
    }
    const std::string& n = annot.name;
    auto scalar = [](FfiType k) -> FfiTypeSpec { return FfiTypeSpec{k, ""}; };

    if (!annot.module_qualifier.empty()) {
        const auto& cur = mod_states_[cur_mod_];
        auto mit = cur.module_aliases.find(annot.module_qualifier);
        if (mit != cur.module_aliases.end()) cur.used_module_aliases.insert(annot.module_qualifier);
        if (mit == cur.module_aliases.end()) {
            throw CompileError(annot.loc, "unknown module '" + annot.module_qualifier + "' in FFI type annotation");
        }
        const auto& target = mod_states_[mit->second];
        auto sit = target.struct_keys.find(n);
        if (sit != target.struct_keys.end()) {
            return {FfiTypeSpec{FfiType::Struct, sit->second}, te_.t_struct(sit->second)};
        }
        throw CompileError(annot.loc, "module '" + target.name + "' has no FFI struct '" + n + "'");
    }

    if (n == "i8" || n == "c_char") return {scalar(FfiType::I8), te_.t_int()};
    if (n == "u8" || n == "c_uchar" || n == "byte") return {scalar(FfiType::U8), te_.t_int()};
    if (n == "i16" || n == "c_short") return {scalar(FfiType::I16), te_.t_int()};
    if (n == "u16" || n == "c_ushort") return {scalar(FfiType::U16), te_.t_int()};
    if (n == "i32" || n == "c_int") return {scalar(FfiType::I32), te_.t_int()};
    if (n == "u32" || n == "c_uint") return {scalar(FfiType::U32), te_.t_int()};
    if (n == "i64" || n == "int" || n == "c_longlong") return {scalar(FfiType::I64), te_.t_int()};
    if (n == "u64" || n == "c_ulonglong") return {scalar(FfiType::U64), te_.t_int()};
    if (n == "f32" || n == "c_float") return {scalar(FfiType::F32), te_.t_float()};
    if (n == "f64" || n == "float" || n == "c_double") return {scalar(FfiType::F64), te_.t_float()};
    if (n == "bool" || n == "c_bool") return {scalar(FfiType::Bool), te_.t_bool()};
    if (n == "str" || n == "c_str") return {scalar(FfiType::Str), te_.t_str()};
    if (n == "ptr" || n == "c_ptr" || n == "void_ptr") return {scalar(FfiType::Ptr), te_.t_ptr()};
    if (n == "void" || n == "None") {
        if (!is_return) {
            throw CompileError(annot.loc, "FFI parameter type cannot be 'void'");
        }
        return {scalar(FfiType::Void), te_.t_void()};
    }

    const auto& cur = mod_states_[cur_mod_];
    auto sit = cur.struct_keys.find(n);
    if (sit != cur.struct_keys.end()) {
        return {FfiTypeSpec{FfiType::Struct, sit->second}, te_.t_struct(sit->second)};
    }
    auto iit = cur.imported_symbols.find(n);
    if (iit != cur.imported_symbols.end()) cur.used_imported_symbols.insert(n);
    if (iit != cur.imported_symbols.end()) {
        const auto& target = mod_states_[iit->second.first];
        auto tsit = target.struct_keys.find(iit->second.second);
        if (tsit != target.struct_keys.end()) {
            return {FfiTypeSpec{FfiType::Struct, tsit->second}, te_.t_struct(tsit->second)};
        }
    }

    throw CompileError(annot.loc, "unsupported FFI type '" + n +
        "' (supported: i8, u8, i16, u16, i32, u32, i64, u64, f32, f64, int, float, bool, str, ptr, structs, void)");
}

void TypeChecker::resolve_struct_type_by_key(
    const std::string& skey,
    std::unordered_set<std::string>& visiting,
    std::unordered_set<std::string>& visited
) {
    if (visited.count(skey)) return;
    int owner_m = struct_owner_mod_.at(skey);
    const auto& ms = mod_states_[owner_m];
    const StructDecl* st = nullptr;
    for (const auto& [sname, k] : ms.struct_keys) {
        if (k == skey) {
            st = ms.struct_decls.at(sname);
            break;
        }
    }
    if (visiting.count(skey)) {
        throw CompileError(st->loc, "recursive struct '" + st->name + "' has infinite size");
    }
    visiting.insert(skey);

    ModGuard guard(cur_mod_, owner_m);
    TypedStruct ts;
    ts.name = skey;
    ts.display_name = st->name;

    std::unordered_set<std::string> seen_fields;
    size_t cur_off = 0;
    size_t max_align = 1;

    for (const auto& f : st->fields) {
        if (!seen_fields.insert(f.name).second) {
            throw CompileError(f.loc, "duplicate field '" + f.name + "' in struct '" + st->name + "'");
        }
        TypedStructField tf;
        tf.name = f.name;
        tf.array_size = f.type_annot.array_size;

        size_t f_size = 0;
        size_t f_align = 1;
        if (f.type_annot.array_size >= 0) {
            TypeAnnot base_annot = f.type_annot;
            base_annot.array_size = -1;
            auto [elem_spec, elem_np] = resolve_ffi_annot(base_annot, false);
            tf.ffi_kind = elem_spec.kind;
            tf.sub_struct_key = elem_spec.struct_key;
            tf.type = te_.t_fixed_array(elem_np, f.type_annot.array_size, elem_spec.kind, elem_spec.struct_key);

            size_t elem_sz = 0;
            size_t elem_al = 1;
            if (elem_spec.kind == FfiType::Struct) {
                resolve_struct_type_by_key(elem_spec.struct_key, visiting, visited);
                const TypedStruct& sub = typed_structs_.at(elem_spec.struct_key);
                elem_sz = sub.byte_size;
                elem_al = sub.align;
            } else {
                auto sa = scalar_ffi_size_align(elem_spec.kind);
                elem_sz = sa.first;
                elem_al = sa.second;
            }
            f_size = elem_sz * static_cast<size_t>(f.type_annot.array_size);
            f_align = elem_al;
        } else {
            auto [fspec, np_ty] = resolve_ffi_annot(f.type_annot, false);
            tf.ffi_kind = fspec.kind;
            tf.sub_struct_key = fspec.struct_key;
            tf.type = np_ty;
            if (fspec.kind == FfiType::Struct) {
                resolve_struct_type_by_key(fspec.struct_key, visiting, visited);
                const TypedStruct& sub = typed_structs_.at(fspec.struct_key);
                f_size = sub.byte_size;
                f_align = sub.align;
            } else {
                auto sa = scalar_ffi_size_align(fspec.kind);
                f_size = sa.first;
                f_align = sa.second;
            }
        }

        cur_off = (cur_off + f_align - 1) & ~(f_align - 1);
        tf.byte_offset = cur_off;
        tf.byte_size = f_size;
        tf.align = f_align;
        cur_off += f_size;
        if (f_align > max_align) max_align = f_align;

        if (f.default_value) {
            tf.default_value = clone_expr(*f.default_value);
            TypePtr def_ty = te_.resolve(check_expr_with_expected(*tf.default_value, mod_states_[owner_m].global_scope, tf.type));
            if (tf.array_size > 0 && (tf.ffi_kind == FfiType::U8 || tf.ffi_kind == FfiType::I8) &&
                def_ty->kind == TypeKind::Bytes) {
                // Allowed: copy bytes into fixed u8/i8 buffer field
            } else {
                te_.unify(tf.type, def_ty, f.loc, "default value for struct field '" + f.name + "'");
            }
        }
        ts.fields.push_back(std::move(tf));
    }

    ts.align = max_align;
    ts.byte_size = (cur_off == 0) ? 1 : ((cur_off + max_align - 1) & ~(max_align - 1));
    typed_structs_[skey] = std::move(ts);
    visiting.erase(skey);
    visited.insert(skey);
    struct_order_.push_back(skey);
}

bool TypeChecker::unify_or_lift(TypePtr expected, Expr& rhs_expr, const std::string& context) {
    TypePtr exp = te_.resolve(expected);
    if (exp->kind == TypeKind::Ptr && std::holds_alternative<NoneLitExpr>(rhs_expr.node)) {
        rhs_expr.inferred_type = te_.t_ptr();
        return false;
    }
    TypePtr actual = te_.resolve(rhs_expr.inferred_type);
    if (exp->kind == TypeKind::Optional && actual->kind != TypeKind::Optional && actual->kind != TypeKind::TypeVar) {
        te_.unify(exp->elem, actual, rhs_expr.loc, context);
        rhs_expr.inner_type_before_wrap = te_.resolve(actual);
        rhs_expr.wrap_as_optional = true;
        rhs_expr.inferred_type = te_.resolve(exp);
        return true;
    }
    te_.unify(exp, actual, rhs_expr.loc, context);
    return false;
}

std::pair<std::string, bool> TypeChecker::extract_null_check(const Expr& cond) const {
    if (auto* u = std::get_if<UnaryExpr>(&cond.node)) {
        if (u->op == UnaryOp::Not) {
            auto inner = extract_null_check(*u->operand);
            if (!inner.first.empty()) {
                return {inner.first, !inner.second};
            }
        }
        return {"", false};
    }
    if (auto* b = std::get_if<BinaryExpr>(&cond.node)) {
        if (b->op == BinOp::Eq || b->op == BinOp::Neq) {
            bool is_not_none = (b->op == BinOp::Neq);
            if (auto* v = std::get_if<VarExpr>(&b->lhs->node)) {
                if (std::holds_alternative<NoneLitExpr>(b->rhs->node)) {
                    return {v->name, is_not_none};
                }
            }
            if (auto* v = std::get_if<VarExpr>(&b->rhs->node)) {
                if (std::holds_alternative<NoneLitExpr>(b->lhs->node)) {
                    return {v->name, is_not_none};
                }
            }
        }
    }
    return {"", false};
}

void TypeChecker::extract_all_non_null_checks(const Expr& cond, std::vector<std::string>& out) const {
    if (auto* b = std::get_if<BinaryExpr>(&cond.node)) {
        if (b->op == BinOp::And) {
            extract_all_non_null_checks(*b->lhs, out);
            extract_all_non_null_checks(*b->rhs, out);
            return;
        }
    }
    auto single = extract_null_check(cond);
    if (!single.first.empty() && single.second) {
        out.push_back(single.first);
    }
}

void TypeChecker::extract_all_null_checks(const Expr& cond, std::vector<std::string>& out) const {
    if (auto* b = std::get_if<BinaryExpr>(&cond.node)) {
        if (b->op == BinOp::Or) {
            extract_all_null_checks(*b->lhs, out);
            extract_all_null_checks(*b->rhs, out);
            return;
        }
    }
    auto single = extract_null_check(cond);
    if (!single.first.empty() && !single.second) {
        out.push_back(single.first);
    }
}

void TypeChecker::reorder_kwargs(
    CallExpr& call,
    const std::vector<std::string>& param_names,
    const std::vector<bool>& has_default,
    const std::string& callee_desc,
    const SourceLoc& loc
) {
    if (call.kwargs.empty()) return;
    size_t nparams = param_names.size();
    if (call.args.size() > nparams) {
        throw CompileError(loc, callee_desc + " takes at most " + std::to_string(nparams) +
            " argument(s), got " + std::to_string(call.args.size() + call.kwargs.size()));
    }
    // Validate all keyword arguments before moving any AST nodes
    std::vector<int> kw_indices;
    kw_indices.reserve(call.kwargs.size());
    std::vector<bool> filled_check(nparams, false);
    for (size_t i = 0; i < call.args.size(); ++i) filled_check[i] = true;
    for (const auto& [kw, val] : call.kwargs) {
        int found = -1;
        for (size_t i = 0; i < nparams; ++i) {
            if (param_names[i] == kw) {
                found = static_cast<int>(i);
                break;
            }
        }
        if (found < 0) {
            throw CompileError(val ? val->loc : loc, callee_desc + " got an unexpected keyword argument '" + kw + "'");
        }
        if (filled_check[static_cast<size_t>(found)]) {
            throw CompileError(val ? val->loc : loc, callee_desc + " got multiple values for argument '" + kw + "'");
        }
        filled_check[static_cast<size_t>(found)] = true;
        kw_indices.push_back(found);
    }

    std::vector<ExprPtr> ordered(nparams);
    std::vector<bool> filled(nparams, false);
    for (size_t i = 0; i < call.args.size(); ++i) {
        ordered[i] = std::move(call.args[i]);
        filled[i] = true;
    }
    for (size_t k = 0; k < call.kwargs.size(); ++k) {
        size_t idx = static_cast<size_t>(kw_indices[k]);
        ordered[idx] = std::move(call.kwargs[k].second);
        filled[idx] = true;
    }
    call.kwargs.clear();
    // Ensure all non-defaulted parameters are supplied (or leave trailing defaults to fill_default_args)
    size_t last_filled = 0;
    for (size_t i = 0; i < nparams; ++i) {
        if (filled[i]) last_filled = i + 1;
    }
    for (size_t i = 0; i < last_filled; ++i) {
        if (!filled[i] && !has_default[i]) {
            throw CompileError(loc, callee_desc + " missing required argument '" + param_names[i] + "'");
        }
    }
    call.args.clear();
    call.args.reserve(last_filled);
    for (size_t i = 0; i < last_filled; ++i) {
        call.args.push_back(std::move(ordered[i])); // may be null if defaulted gap -> filled by caller
    }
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
    if (iit != mod.imported_symbols.end()) mod.used_imported_symbols.insert(name);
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

TypeChecker::VarLookupResult TypeChecker::lookup_var_recursive(const std::string& name, Scope& scope) {
    auto ait = scope.var_aliases.find(name);
    if (ait != scope.var_aliases.end()) {
        if (scope.is_global && ait->second.first.rfind("__comp_", 0) != 0) {
            return {te_.resolve(ait->second.second), "@np_glob_" + mod_states_[cur_mod_].sym_prefix + ait->second.first, "", false, false};
        }
        return {te_.resolve(ait->second.second), "", ait->second.first, false, false};
    }

    auto it = scope.vars.find(name);
    if (it != scope.vars.end()) {
        TypePtr ty = te_.resolve(it->second);
        std::string gsym = scope.is_global ? ("@np_glob_" + mod_states_[cur_mod_].sym_prefix + name) : "";
        std::string lname = scope.is_global ? "" : name;
        auto nit = scope.narrowed_vars.find(name);
        if (nit != scope.narrowed_vars.end() && ty->kind == TypeKind::Optional) {
            return {te_.resolve(nit->second), gsym, lname, true, false};
        }
        return {ty, gsym, lname, false, false};
    }

    if (scope.parent != nullptr) {
        VarLookupResult res = lookup_var_recursive(name, *scope.parent);
        if (!res.type) return res;
        if (!res.global_sym.empty()) {
            // Module global accessed inside a closure
            return res;
        }
        if (scope.is_lambda) {
            CaptureInfo ci;
            ci.name = name;
            ci.type = te_.resolve(res.type);
            ci.outer_local_name = res.local_name;
            ci.unwrap_optional = res.unwrap_optional;
            if (scope.captures_out && !scope.captures_out->count(name)) {
                (*scope.captures_out)[name] = ci;
                if (scope.capture_order_out) scope.capture_order_out->push_back(name);
            }
            scope.vars[name] = ci.type;
            scope.captured_vars.insert(name);
            return {ci.type, "", name, false, true};
        }
        return res;
    }

    if (!scope.is_global) {
        const auto& mod = mod_states_[cur_mod_];
        auto git = mod.global_scope.vars.find(name);
        if (git != mod.global_scope.vars.end()) {
            TypePtr ty = te_.resolve(git->second);
            std::string gsym = "@np_glob_" + mod.sym_prefix + name;
            auto nit = scope.narrowed_vars.find(name);
            if (nit != scope.narrowed_vars.end() && ty->kind == TypeKind::Optional) {
                return {te_.resolve(nit->second), gsym, "", true, false};
            }
            return {ty, gsym, "", false, false};
        }
    }

    const auto& mod = mod_states_[cur_mod_];
    auto iit = mod.imported_symbols.find(name);
    if (iit != mod.imported_symbols.end()) mod.used_imported_symbols.insert(name);
    if (iit != mod.imported_symbols.end()) {
        const auto& target = mod_states_[iit->second.first];
        const std::string& orig = iit->second.second;
        auto git = target.global_scope.vars.find(orig);
        if (git != target.global_scope.vars.end()) {
            TypePtr ty = te_.resolve(git->second);
            std::string gsym = "@np_glob_" + target.sym_prefix + orig;
            auto nit = scope.narrowed_vars.find(name);
            if (nit != scope.narrowed_vars.end() && ty->kind == TypeKind::Optional) {
                return {te_.resolve(nit->second), gsym, "", true, false};
            }
            return {ty, gsym, "", false, false};
        }
    }

    return {};
}

std::string TypeChecker::register_func_wrapper(
    const std::string& target_sym,
    const std::vector<TypePtr>& param_types,
    TypePtr ret_type,
    bool is_extern,
    const std::string& extern_key
) {
    std::string wsym = (is_extern ? "np_wrap_ext_" : "np_wrap_") + target_sym;
    if (!func_wrapper_map_.count(wsym)) {
        TypedFuncWrapper w;
        w.wrapper_symbol = wsym;
        w.target_symbol = target_sym;
        w.param_types = param_types;
        w.return_type = te_.resolve(ret_type);
        w.is_extern = is_extern;
        w.extern_key = extern_key;
        func_wrapper_map_[wsym] = std::move(w);
        func_wrapper_order_.push_back(wsym);
    }
    return wsym;
}

TypePtr TypeChecker::resolve_named_func_value(
    const FuncDecl& decl,
    int owner_mod,
    const SourceLoc& loc,
    TypePtr expected,
    std::string& out_wrapper_sym
) {
    TypePtr exp = expected ? te_.resolve(expected) : nullptr;
    if (exp && exp->kind == TypeKind::Optional) exp = te_.resolve(exp->elem);

    std::vector<TypePtr> param_types;
    param_types.reserve(decl.params.size());
    {
        ModGuard guard(cur_mod_, owner_mod);
        for (size_t i = 0; i < decl.params.size(); ++i) {
            if (decl.params[i].type_annot.has_value()) {
                param_types.push_back(decl.is_export
                    ? resolve_ffi_annot(*decl.params[i].type_annot, false).second
                    : resolve_annot(*decl.params[i].type_annot));
            } else if (exp && exp->kind == TypeKind::Func && exp->param_types.size() == decl.params.size()) {
                TypePtr pt = te_.resolve(exp->param_types[i]);
                if (te_.contains_typevar(pt)) {
                    throw CompileError(loc, "cannot infer concrete type for unannotated function '" +
                        decl.name + "' used as a value; add parameter annotations or a contextual function type");
                }
                param_types.push_back(pt);
            } else {
                throw CompileError(loc, "cannot infer concrete type for unannotated function '" +
                    decl.name + "' used as a value; add parameter annotations or a contextual function type");
            }
        }
    }

    FuncSig sig = instantiate_function(decl, owner_mod, param_types, loc);
    TypePtr ret = te_.resolve(sig.return_type);
    out_wrapper_sym = register_func_wrapper(sig.symbol, sig.param_types, ret);
    return te_.t_func(sig.param_types, ret);
}

void TypeChecker::validate_comparable_sort_key(const TypePtr& ty, const SourceLoc& loc) const {
    TypePtr t = te_.resolve(ty);
    if (!t || (t->kind != TypeKind::Int && t->kind != TypeKind::Float &&
               t->kind != TypeKind::Bool && t->kind != TypeKind::Str)) {
        throw CompileError(loc, "cannot sort type '" + te_.to_string(t) +
            "' without a key function (expected 'int', 'float', 'bool', or 'str')");
    }
}

TypedProgram TypeChecker::check(const ModuleGraph& graph) {
    mod_states_.clear();
    class_methods_.clear();
    class_owner_mod_.clear();
    typed_classes_.clear();
    class_order_.clear();
    enum_owner_mod_.clear();
    typed_enums_.clear();
    enum_order_.clear();
    match_bind_counter_ = 0;
    all_externs_.clear();
    all_extern_order_.clear();
    typed_exports_.clear();
    link_libraries_.clear();
    instantiated_sigs_.clear();
    struct_methods_.clear();
    enum_methods_.clear();
    owned_impl_methods_.clear();
    class_type_bindings_.clear();
    class_generic_origin_.clear();
    enum_generic_origin_.clear();
    typed_funcs_.clear();
    resolving_aliases_.clear();
    lambda_counter_ = 0;
    func_wrapper_map_.clear();
    func_wrapper_order_.clear();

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
        ms.is_stdlib = lm.is_stdlib;
        ms.global_scope.is_global = true;

        for (const auto& stmt : lm.ast.statements) {
            if (auto* td = std::get_if<TraitDecl>(&stmt->node)) {
                if (ms.trait_decls.count(td->name)) {
                    throw CompileError(stmt->loc, "duplicate trait declaration '" + td->name + "'");
                }
                ms.trait_decls[td->name] = td;
            } else if (auto* cls = std::get_if<ClassDecl>(&stmt->node)) {
                if (ms.class_decls.count(cls->name) || ms.generic_classes.count(cls->name) ||
                    ms.struct_decls.count(cls->name) || ms.enum_decls.count(cls->name) || ms.generic_enums.count(cls->name) ||
                    ms.type_aliases.count(cls->name)) {
                    throw CompileError(cls->loc, "duplicate type definition '" + cls->name + "'");
                }
                if (!cls->type_params.empty()) {
                    ms.generic_classes[cls->name] = cls;
                } else {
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
                }
            } else if (auto* st = std::get_if<StructDecl>(&stmt->node)) {
                if (ms.struct_decls.count(st->name) || ms.class_decls.count(st->name) || ms.generic_classes.count(st->name) ||
                    ms.enum_decls.count(st->name) || ms.generic_enums.count(st->name) || ms.type_aliases.count(st->name)) {
                    throw CompileError(st->loc, "duplicate type definition '" + st->name + "'");
                }
                std::string skey = ms.sym_prefix + st->name;
                ms.struct_decls[st->name] = st;
                ms.struct_keys[st->name] = skey;
                struct_owner_mod_[skey] = m;
            } else if (auto* en = std::get_if<EnumDecl>(&stmt->node)) {
                if (ms.enum_decls.count(en->name) || ms.generic_enums.count(en->name) ||
                    ms.class_decls.count(en->name) || ms.generic_classes.count(en->name) || ms.struct_decls.count(en->name) ||
                    ms.type_aliases.count(en->name)) {
                    throw CompileError(en->loc, "duplicate type definition '" + en->name + "'");
                }
                if (!en->type_params.empty()) {
                    ms.generic_enums[en->name] = en;
                } else {
                    std::string ekey = ms.sym_prefix + en->name;
                    ms.enum_decls[en->name] = en;
                    ms.enum_keys[en->name] = ekey;
                    enum_owner_mod_[ekey] = m;
                    enum_order_.push_back(ekey);
                }
            } else if (auto* ta = std::get_if<TypeAliasDecl>(&stmt->node)) {
                if (ms.type_aliases.count(ta->name) || ms.class_decls.count(ta->name) || ms.generic_classes.count(ta->name) ||
                    ms.struct_decls.count(ta->name) || ms.enum_decls.count(ta->name) || ms.generic_enums.count(ta->name)) {
                    throw CompileError(ta->loc, "duplicate type definition '" + ta->name + "'");
                }
                ms.type_aliases[ta->name] = ta;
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
            } else if (auto* blk = std::get_if<ExternBlockDecl>(&stmt->node)) {
                for (const auto& d : blk->decls) {
                    if (ms.extern_funcs.count(d.name) || ms.func_decls.count(d.name)) {
                        throw CompileError(d.loc, "duplicate function definition '" + d.name + "'");
                    }
                    ms.extern_order.push_back(d.name);
                    ms.extern_funcs[d.name] = TypedExternFunc{};
                }
            } else if (auto* imp = std::get_if<ImportStmt>(&stmt->node)) {
                if (!ms.module_aliases.count(imp->alias)) {
                    ms.module_alias_order.push_back(imp->alias);
                }
                ms.module_aliases[imp->alias] = imp->resolved_module_id;
                ms.module_alias_locs[imp->alias] = stmt->loc;
            } else if (auto* fimp = std::get_if<FromImportStmt>(&stmt->node)) {
                for (const auto& item : fimp->items) {
                    if (!ms.imported_symbols.count(item.alias)) {
                        ms.imported_symbol_order.push_back(item.alias);
                    }
                    ms.imported_symbols[item.alias] = {fimp->resolved_module_id, item.name};
                    ms.imported_symbol_locs[item.alias] = stmt->loc;
                }
            }
        }
    }

    // Pass 1b: Attach contextual `impl` blocks to structs, enums, generic enums, and classes
    auto clone_impl_method = [&](const FuncDecl& m, const std::string& owner, bool is_struct, bool is_enum) -> const FuncDecl* {
        auto cm = std::make_unique<FuncDecl>();
        cm->loc = m.loc;
        cm->name = m.name;
        cm->type_params = m.type_params;
        cm->type_bounds = m.type_bounds;
        cm->params = m.params;
        cm->return_annot = m.return_annot;
        cm->body = clone_stmts(m.body);
        cm->is_method = true;
        cm->is_struct_method = is_struct;
        cm->is_enum_method = is_enum;
        cm->owner_class = owner;
        cm->is_export = m.is_export;
        cm->export_name = m.export_name;
        cm->cc = m.cc;
        const FuncDecl* ptr = cm.get();
        owned_impl_methods_.push_back(std::move(cm));
        return ptr;
    };
    for (int m = 0; m < num_mods; ++m) {
        auto& ms = mod_states_[m];
        for (const auto& stmt : graph.modules[m].ast.statements) {
            auto* imp = std::get_if<ImplDecl>(&stmt->node);
            if (!imp) continue;
            if (ms.struct_decls.count(imp->target_name)) {
                if (!imp->type_params.empty()) {
                    throw CompileError(imp->loc, "struct '" + imp->target_name + "' is not generic");
                }
                const std::string& skey = ms.struct_keys.at(imp->target_name);
                for (const auto& meth : imp->methods) {
                    if (struct_methods_[skey].count(meth.name)) {
                        throw CompileError(meth.loc, "duplicate method '" + meth.name + "' in impl '" + imp->target_name + "'");
                    }
                    struct_methods_[skey][meth.name] = clone_impl_method(meth, imp->target_name, true, false);
                }
            } else if (ms.enum_decls.count(imp->target_name)) {
                if (!imp->type_params.empty()) {
                    throw CompileError(imp->loc, "enum '" + imp->target_name + "' is not generic");
                }
                const std::string& ekey = ms.enum_keys.at(imp->target_name);
                for (const auto& meth : imp->methods) {
                    if (enum_methods_[ekey].count(meth.name)) {
                        throw CompileError(meth.loc, "duplicate method '" + meth.name + "' in impl '" + imp->target_name + "'");
                    }
                    enum_methods_[ekey][meth.name] = clone_impl_method(meth, imp->target_name, false, true);
                }
            } else if (ms.generic_enums.count(imp->target_name)) {
                const EnumDecl* gen = ms.generic_enums.at(imp->target_name);
                if (imp->type_params.size() != gen->type_params.size()) {
                    throw CompileError(imp->loc, "impl '" + imp->target_name + "' expects " +
                        std::to_string(gen->type_params.size()) + " type parameter(s), got " +
                        std::to_string(imp->type_params.size()));
                }
                ms.generic_enum_impls[imp->target_name].push_back(imp);
            } else if (ms.class_decls.count(imp->target_name)) {
                if (!imp->type_params.empty()) {
                    throw CompileError(imp->loc, "class '" + imp->target_name + "' is not generic");
                }
                const std::string& ckey = ms.class_keys.at(imp->target_name);
                for (const auto& meth : imp->methods) {
                    if (class_methods_[ckey].count(meth.name)) {
                        throw CompileError(meth.loc, "duplicate method '" + meth.name + "' in impl '" + imp->target_name + "'");
                    }
                    class_methods_[ckey][meth.name] = clone_impl_method(meth, imp->target_name, false, false);
                }
            } else {
                throw CompileError(imp->loc, "unknown struct, enum, or class '" + imp->target_name + "' in 'impl' block");
            }
        }
    }

    // Pass 2: Resolve extern function signatures per module
    auto sanitize_sym = [](const std::string& raw) {
        std::string out;
        out.reserve(raw.size());
        for (char c : raw) {
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') {
                out.push_back(c);
            } else {
                out.push_back('_');
            }
        }
        return out;
    };
    auto add_link_lib = [&](const std::string& lib) {
        if (lib.empty()) return;
        if (std::find(link_libraries_.begin(), link_libraries_.end(), lib) == link_libraries_.end()) {
            link_libraries_.push_back(lib);
        }
    };
    auto register_extern = [&](ModuleState& ms, const ExternFuncDecl& ext) {
        TypedExternFunc tf;
        tf.name = ext.name;
        tf.link_name = ext.link_name.empty() ? ext.name : ext.link_name;
        tf.library = ext.library;
        tf.link_mode = classify_extern_library(ext.library);
        tf.cc = ext.cc;
        for (const auto& p : ext.params) {
            auto [ffi_p, np_p] = resolve_ffi_annot(*p.type_annot, false);
            tf.ffi_param_types.push_back(ffi_p);
            tf.param_types.push_back(std::move(np_p));
        }
        if (ext.return_annot) {
            auto [ffi_r, np_r] = resolve_ffi_annot(*ext.return_annot, true);
            tf.ffi_return_type = ffi_r;
            tf.return_type = std::move(np_r);
        } else {
            tf.ffi_return_type = FfiTypeSpec{FfiType::Void, ""};
            tf.return_type = te_.t_void();
        }

        if (tf.link_mode == ExternLinkMode::Dynamic) {
            tf.key = "dyn::" + tf.library + "::" + tf.link_name;
        } else {
            tf.key = tf.link_name;
            if (tf.link_mode == ExternLinkMode::ImportLib) {
                add_link_lib(tf.library);
            }
        }

        auto existing = all_externs_.find(tf.key);
        if (existing == all_externs_.end()) {
            if (tf.link_mode == ExternLinkMode::Dynamic) {
                tf.thunk_symbol = "np_dyn_" + std::to_string(all_extern_order_.size()) + "_" + sanitize_sym(tf.link_name);
            } else {
                tf.thunk_symbol = tf.link_name;
            }
            all_externs_[tf.key] = tf;
            all_extern_order_.push_back(tf.key);
        } else {
            tf.thunk_symbol = existing->second.thunk_symbol;
            if (existing->second.link_mode == ExternLinkMode::CRT && tf.link_mode == ExternLinkMode::ImportLib) {
                existing->second.link_mode = ExternLinkMode::ImportLib;
                existing->second.library = tf.library;
            }
        }
        ms.extern_funcs[ext.name] = tf;
    };

    for (int m = 0; m < num_mods; ++m) {
        ModGuard guard(cur_mod_, m);
        auto& ms = mod_states_[m];
        for (const auto& stmt : graph.modules[m].ast.statements) {
            if (auto* ext = std::get_if<ExternFuncDecl>(&stmt->node)) {
                register_extern(ms, *ext);
            } else if (auto* blk = std::get_if<ExternBlockDecl>(&stmt->node)) {
                for (const auto& d : blk->decls) {
                    register_extern(ms, d);
                }
            }
        }
    }

    // Pass 3a: Resolve C-layout structs (topological order, cycle detection, layout)
    {
        std::unordered_set<std::string> visiting;
        std::unordered_set<std::string> visited;
        for (const auto& [skey, _] : struct_owner_mod_) {
            resolve_struct_type_by_key(skey, visiting, visited);
        }
    }

    // Pass 3: Resolve class field types & default values
    const std::vector<std::string> initial_classes = class_order_;
    for (const auto& ckey : initial_classes) {
        if (typed_classes_.count(ckey)) continue;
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
                    unify_or_lift(annot_ty, *tf.default_value, "default value for field '" + f.name + "'");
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

    // Pass 3b: Resolve enum variant payloads
    const std::vector<std::string> initial_enums = enum_order_;
    for (const auto& ekey : initial_enums) {
        if (typed_enums_.count(ekey)) continue;
        int owner_m = enum_owner_mod_[ekey];
        ModGuard guard(cur_mod_, owner_m);
        const auto& ms = mod_states_[owner_m];
        const EnumDecl* ed = nullptr;
        for (const auto& [ename, k] : ms.enum_keys) {
            if (k == ekey) {
                ed = ms.enum_decls.at(ename);
                break;
            }
        }
        TypedEnum ten;
        ten.name = ekey;
        ten.display_name = ed->name;
        for (size_t i = 0; i < ed->variants.size(); ++i) {
            const auto& v = ed->variants[i];
            if (ten.variant_tags.count(v.name)) {
                throw CompileError(v.loc, "duplicate variant '" + v.name + "' in enum '" + ed->name + "'");
            }
            TypedEnumVariant tv;
            tv.name = v.name;
            tv.tag = static_cast<int>(i);
            for (const auto& pa : v.payload_annots) {
                TypePtr pt = resolve_annot(pa);
                if (pt->kind == TypeKind::Void) {
                    throw CompileError(pa.loc, "enum variant payload cannot be 'void'");
                }
                tv.payload_types.push_back(std::move(pt));
            }
            ten.variant_tags[v.name] = tv.tag;
            ten.variants.push_back(std::move(tv));
        }
        typed_enums_[ekey] = std::move(ten);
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
                                  target.generic_classes.count(item.name) > 0 ||
                                  target.struct_decls.count(item.name) > 0 ||
                                  target.enum_decls.count(item.name) > 0 ||
                                  target.generic_enums.count(item.name) > 0 ||
                                  target.type_aliases.count(item.name) > 0 ||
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
                std::holds_alternative<ExternBlockDecl>(stmt->node) ||
                std::holds_alternative<ClassDecl>(stmt->node) ||
                std::holds_alternative<StructDecl>(stmt->node) ||
                std::holds_alternative<EnumDecl>(stmt->node) ||
                std::holds_alternative<TypeAliasDecl>(stmt->node) ||
                std::holds_alternative<ImplDecl>(stmt->node) ||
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
                if (fn->is_export) {
                    std::string exp_name = fn->export_name.empty() ? fn->name : fn->export_name;
                    for (const auto& prev : typed_exports_) {
                        if (prev.export_name == exp_name) {
                            throw CompileError(fn->loc, "duplicate exported symbol '" + exp_name + "'");
                        }
                    }
                    std::vector<TypePtr> ptypes;
                    std::vector<FfiTypeSpec> ffi_ptypes;
                    for (const auto& p : fn->params) {
                        if (!p.type_annot) {
                            throw CompileError(p.loc, "exported function parameter '" + p.name + "' must have an explicit type annotation");
                        }
                        auto [ffi_p, np_p] = resolve_ffi_annot(*p.type_annot, false);
                        ffi_ptypes.push_back(ffi_p);
                        ptypes.push_back(std::move(np_p));
                    }
                    FfiTypeSpec ffi_ret{FfiType::Void, ""};
                    TypePtr expected_rt = te_.t_void();
                    if (fn->return_annot) {
                        auto [fr, nr] = resolve_ffi_annot(*fn->return_annot, true);
                        ffi_ret = fr;
                        expected_rt = std::move(nr);
                    }
                    FuncSig sig = instantiate_function(*fn, m, ptypes, fn->loc);
                    te_.unify(expected_rt, sig.return_type, fn->loc, "export function '" + exp_name + "' return type");
                    TypedExportFunc tex;
                    tex.export_name = exp_name;
                    tex.target_symbol = sig.symbol;
                    tex.cc = fn->cc;
                    tex.param_types = std::move(ptypes);
                    tex.ffi_param_types = std::move(ffi_ptypes);
                    tex.return_type = te_.resolve(sig.return_type);
                    tex.ffi_return_type = ffi_ret;
                    typed_exports_.push_back(std::move(tex));
                } else if (is_fully_annotated(*fn)) {
                    std::vector<TypePtr> ptypes;
                    for (const auto& p : fn->params) ptypes.push_back(resolve_annot(*p.type_annot));
                    instantiate_function(*fn, m, ptypes, fn->loc);
                }
            } else if (auto* cls = std::get_if<ClassDecl>(&stmt->node)) {
                if (!cls->type_params.empty()) continue;
                std::string ckey = mod_states_[m].class_keys.at(cls->name);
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

    // Pass 5b: Wire __str__ and __eq__ from struct/enum impl blocks (including instantiated generic enums)
    for (const auto& skey : struct_order_) {
        auto smit = struct_methods_.find(skey);
        if (smit == struct_methods_.end()) continue;
        int owner_m = struct_owner_mod_[skey];
        ModGuard guard(cur_mod_, owner_m);
        auto str_it = smit->second.find("__str__");
        if (str_it != smit->second.end()) {
            const FuncDecl* meth = str_it->second;
            if (meth->params.size() != 1) throw CompileError(meth->loc, "'__str__' must take exactly 1 parameter (self)");
            FuncSig sig = instantiate_function(*meth, owner_m, {te_.t_struct(skey)}, meth->loc);
            te_.unify(te_.t_str(), sig.return_type, meth->loc, "'__str__' must return 'str'");
            typed_structs_[skey].str_symbol = sig.symbol;
        }
        auto eq_it = smit->second.find("__eq__");
        if (eq_it != smit->second.end()) {
            const FuncDecl* meth = eq_it->second;
            if (meth->params.size() != 2) throw CompileError(meth->loc, "'__eq__' must take exactly 2 parameters (self, other)");
            FuncSig sig = instantiate_function(*meth, owner_m, {te_.t_struct(skey), te_.t_struct(skey)}, meth->loc);
            te_.unify(te_.t_bool(), sig.return_type, meth->loc, "'__eq__' must return 'bool'");
            typed_structs_[skey].eq_symbol = sig.symbol;
        }
    }
    for (size_t ei = 0; ei < enum_order_.size(); ++ei) {
        std::string ekey = enum_order_[ei];
        auto emit = enum_methods_.find(ekey);
        if (emit == enum_methods_.end()) continue;
        const FuncDecl* str_meth = nullptr;
        const FuncDecl* eq_meth = nullptr;
        if (auto it = emit->second.find("__str__"); it != emit->second.end()) str_meth = it->second;
        if (auto it = emit->second.find("__eq__"); it != emit->second.end()) eq_meth = it->second;
        int owner_m = enum_owner_mod_[ekey];
        ModGuard guard(cur_mod_, owner_m);
        if (str_meth) {
            if (str_meth->params.size() != 1) throw CompileError(str_meth->loc, "'__str__' must take exactly 1 parameter (self)");
            FuncSig sig = instantiate_function(*str_meth, owner_m, {te_.t_enum(ekey)}, str_meth->loc);
            te_.unify(te_.t_str(), sig.return_type, str_meth->loc, "'__str__' must return 'str'");
            typed_enums_[ekey].str_symbol = sig.symbol;
        }
        if (eq_meth) {
            if (eq_meth->params.size() != 2) throw CompileError(eq_meth->loc, "'__eq__' must take exactly 2 parameters (self, other)");
            FuncSig sig = instantiate_function(*eq_meth, owner_m, {te_.t_enum(ekey), te_.t_enum(ekey)}, eq_meth->loc);
            te_.unify(te_.t_bool(), sig.return_type, eq_meth->loc, "'__eq__' must return 'bool'");
            typed_enums_[ekey].eq_symbol = sig.symbol;
        }
    }

    // Pass 6: If entry module has no executable top-level statements (only optional variable/const
    // initializers that do not call `main`) and a 0-arg `def main()` exists, auto-invoke it.
    std::string entry_main_sym;
    TypePtr entry_main_ret;
    bool entry_only_inits = true;
    for (const auto& s : entry_top_level) {
        if (!s) continue;
        if (const auto* asg = std::get_if<AssignStmt>(&s->node)) {
            if (asg->aug_op.has_value() || !asg->target || !std::holds_alternative<VarExpr>(asg->target->node)) {
                entry_only_inits = false;
                break;
            }
            if (asg->value) {
                if (const auto* ce = std::get_if<CallExpr>(&asg->value->node)) {
                    if (ce->callee) {
                        if (const auto* ve = std::get_if<VarExpr>(&ce->callee->node)) {
                            if (ve->name == "main") {
                                entry_only_inits = false;
                                break;
                            }
                        }
                    }
                }
            }
        } else {
            entry_only_inits = false;
            break;
        }
    }
    if (entry_only_inits && mod_states_[entry_id].func_decls.count("main")) {
        ModGuard guard(cur_mod_, entry_id);
        const FuncDecl* main_decl = mod_states_[entry_id].func_decls["main"];
        if (main_decl->params.empty()) {
            FuncSig sig = instantiate_function(*main_decl, entry_id, {}, main_decl->loc);
            entry_main_sym = sig.symbol;
            entry_main_ret = te_.resolve(sig.return_type);
        }
    }

    if (!errors_.empty()) {
        throw CompileErrorList(errors_);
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
        for (auto& c : fn.captures) {
            c.type = te_.resolve(c.type);
            if (te_.contains_typevar(c.type)) {
                throw CompileError(SourceLoc{"<module>", 1, 1},
                    "cannot infer type of captured variable '" + c.name + "' in closure");
            }
        }
        finalize_stmts(fn.body);
    }

    TypedProgram out;
    for (const auto& ckey : class_order_) {
        out.classes.push_back(std::move(typed_classes_[ckey]));
    }
    for (const auto& skey : struct_order_) {
        out.structs.push_back(std::move(typed_structs_[skey]));
    }
    for (const auto& ekey : enum_order_) {
        out.enums.push_back(std::move(typed_enums_[ekey]));
    }
    for (const auto& ename : all_extern_order_) {
        out.externs.push_back(all_externs_[ename]);
    }
    out.extern_map = all_externs_;
    out.exports = typed_exports_;
    out.callbacks = callbacks_;
    out.link_libraries = link_libraries_;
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
    for (const auto& wsym : func_wrapper_order_) {
        out.func_wrappers.push_back(func_wrapper_map_[wsym]);
    }
    out.functions = std::move(typed_funcs_);
    out.top_level_stmts = std::move(all_top_level);
    out.entry_main_symbol = entry_main_sym;
    out.entry_main_return_type = entry_main_ret;
    if (entry_id >= 0 && static_cast<size_t>(entry_id) < mod_states_.size()) {
        const auto& ms0 = mod_states_[static_cast<size_t>(entry_id)];
        for (const auto& alias : ms0.module_alias_order) {
            if (!alias.empty() && alias[0] != '_' && !ms0.used_module_aliases.count(alias)) {
                warnings_.emplace_back(ms0.module_alias_locs.at(alias), "unused import '" + alias + "'");
            }
        }
        for (const auto& alias : ms0.imported_symbol_order) {
            if (!alias.empty() && alias[0] != '_' && !ms0.used_imported_symbols.count(alias)) {
                warnings_.emplace_back(ms0.imported_symbol_locs.at(alias), "unused import '" + alias + "'");
            }
        }
    }
    out.warnings = std::move(warnings_);
    if (!errors_.empty()) {
        throw CompileErrorList(errors_);
    }
    return out;
}

void TypeChecker::check_trait_bounds(
    int owner_mod,
    const std::vector<std::pair<std::string, std::vector<std::string>>>& bounds,
    const std::unordered_map<std::string, TypePtr>& bindings,
    const SourceLoc& loc
) {
    if (bounds.empty()) return;
    for (const auto& [tp_name, trait_names] : bounds) {
        auto bit = bindings.find(tp_name);
        if (bit == bindings.end()) continue;
        TypePtr concrete = te_.resolve(bit->second);
        for (const auto& tname : trait_names) {
            const TraitDecl* td = nullptr;
            auto it = mod_states_[owner_mod].trait_decls.find(tname);
            if (it != mod_states_[owner_mod].trait_decls.end()) {
                td = it->second;
            } else {
                auto cit = mod_states_[cur_mod_].trait_decls.find(tname);
                if (cit != mod_states_[cur_mod_].trait_decls.end()) td = cit->second;
            }
            if (!td) {
                throw CompileError(loc, "unknown trait '" + tname + "' in bound for type parameter '" + tp_name + "'");
            }
            for (const auto& req : td->methods) {
                const FuncDecl* impl = nullptr;
                if (concrete->kind == TypeKind::Class) {
                    auto cmit = class_methods_.find(concrete->class_name);
                    if (cmit != class_methods_.end() && cmit->second.count(req.name)) impl = cmit->second.at(req.name);
                } else if (concrete->kind == TypeKind::Struct) {
                    auto smit = struct_methods_.find(concrete->struct_name);
                    if (smit != struct_methods_.end() && smit->second.count(req.name)) impl = smit->second.at(req.name);
                } else if (concrete->kind == TypeKind::Enum) {
                    auto emit = enum_methods_.find(concrete->enum_name);
                    if (emit != enum_methods_.end() && emit->second.count(req.name)) impl = emit->second.at(req.name);
                }
                if (!impl) {
                    throw CompileError(loc, "type '" + te_.to_string(concrete) +
                        "' does not satisfy trait '" + tname + "': missing method '" + req.name + "'");
                }
                if (impl->params.size() != req.params.size()) {
                    throw CompileError(loc, "type '" + te_.to_string(concrete) +
                        "' does not satisfy trait '" + tname + "': method '" + req.name +
                        "' expects " + std::to_string(req.params.size()) + " parameter(s), got " +
                        std::to_string(impl->params.size()));
                }
            }
        }
    }
}

std::string TypeChecker::instantiate_generic_class(
    int owner_mod,
    const std::string& name,
    const std::vector<TypePtr>& type_args,
    const SourceLoc& loc
) {
    ModGuard mguard(cur_mod_, owner_mod);
    auto& ms = mod_states_[owner_mod];
    const ClassDecl* gcls = ms.generic_classes.at(name);
    if (type_args.size() != gcls->type_params.size()) {
        throw CompileError(loc, "generic class '" + name + "' expects " +
            std::to_string(gcls->type_params.size()) + " type argument(s)");
    }
    std::ostringstream key_ss;
    key_ss << ms.sym_prefix << name;
    for (const auto& ta : type_args) {
        key_ss << "__" << te_.mangle(te_.resolve(ta));
    }
    std::string mangled = key_ss.str();
    if (typed_classes_.count(mangled)) return mangled;

    TypeParamGuard tpguard(active_type_params_);
    std::unordered_map<std::string, TypePtr> bindings;
    std::vector<TypePtr> resolved_args;
    resolved_args.reserve(gcls->type_params.size());
    for (size_t i = 0; i < gcls->type_params.size(); ++i) {
        TypePtr resolved = te_.resolve(type_args[i]);
        active_type_params_[gcls->type_params[i]] = resolved;
        bindings[gcls->type_params[i]] = resolved;
        resolved_args.push_back(resolved);
    }
    check_trait_bounds(owner_mod, gcls->type_bounds, bindings, loc);
    class_type_bindings_[mangled] = bindings;
    class_generic_origin_[mangled] = GenericOrigin{owner_mod, name, std::move(resolved_args)};

    auto cloned_cls = std::make_unique<ClassDecl>();
    cloned_cls->loc = gcls->loc;
    cloned_cls->name = mangled;
    for (const auto& m : gcls->methods) {
        FuncDecl cm;
        cm.loc = m.loc;
        cm.name = m.name;
        cm.type_params = m.type_params;
        cm.params = m.params;
        cm.return_annot = m.return_annot;
        cm.is_method = true;
        cm.owner_class = mangled;
        cm.is_export = m.is_export;
        cm.export_name = m.export_name;
        cm.cc = m.cc;
        for (const auto& st : m.body) cm.body.push_back(clone_stmt(*st));
        cloned_cls->methods.push_back(std::move(cm));
    }

    TypedClass tcls;
    tcls.name = mangled;
    tcls.display_name = name;
    for (const auto& f : gcls->fields) {
        TypedField tf;
        tf.name = f.name;
        if (f.type_annot.has_value()) {
            tf.type = te_.resolve(resolve_annot(*f.type_annot));
        } else if (f.default_value) {
            ExprPtr dv = clone_expr(*f.default_value);
            tf.type = te_.resolve(check_expr(*dv, ms.global_scope));
            tf.default_value = std::move(dv);
        } else {
            throw CompileError(f.loc, "field '" + f.name + "' of generic class '" + name + "' requires a type annotation");
        }
        if (f.default_value && !tf.default_value) {
            ExprPtr dv = clone_expr(*f.default_value);
            check_expr_with_expected(*dv, ms.global_scope, tf.type);
            unify_or_lift(tf.type, *dv, "default value of field '" + f.name + "'");
            tf.default_value = std::move(dv);
        }
        tcls.fields.push_back(std::move(tf));
    }

    ms.class_decls[mangled] = cloned_cls.get();
    ms.class_keys[mangled] = mangled;
    class_owner_mod_[mangled] = owner_mod;
    class_order_.push_back(mangled);
    typed_classes_[mangled] = std::move(tcls);
    class_methods_[mangled]; // ensure key exists even if class has no methods
    for (const auto& meth : cloned_cls->methods) {
        class_methods_[mangled][meth.name] = &meth;
    }
    instantiated_generic_classes_.push_back(std::move(cloned_cls));
    return mangled;
}

std::string TypeChecker::instantiate_generic_enum(
    int owner_mod,
    const std::string& name,
    const std::vector<TypePtr>& type_args,
    const SourceLoc& loc
) {
    ModGuard mguard(cur_mod_, owner_mod);
    auto& ms = mod_states_[owner_mod];
    const EnumDecl* gen = ms.generic_enums.at(name);
    if (type_args.size() != gen->type_params.size()) {
        throw CompileError(loc, "generic enum '" + name + "' expects " +
            std::to_string(gen->type_params.size()) + " type argument(s)");
    }
    std::ostringstream key_ss;
    key_ss << ms.sym_prefix << name;
    for (const auto& ta : type_args) {
        key_ss << "__" << te_.mangle(te_.resolve(ta));
    }
    std::string mangled = key_ss.str();
    if (typed_enums_.count(mangled)) return mangled;

    TypeParamGuard tpguard(active_type_params_);
    std::unordered_map<std::string, TypePtr> bindings;
    std::vector<TypePtr> resolved_args;
    resolved_args.reserve(gen->type_params.size());
    for (size_t i = 0; i < gen->type_params.size(); ++i) {
        TypePtr resolved = te_.resolve(type_args[i]);
        active_type_params_[gen->type_params[i]] = resolved;
        bindings[gen->type_params[i]] = resolved;
        resolved_args.push_back(resolved);
    }
    auto iit = ms.generic_enum_impls.find(name);
    if (iit != ms.generic_enum_impls.end()) {
        for (const ImplDecl* imp : iit->second) {
            for (size_t i = 0; i < imp->type_params.size(); ++i) {
                bindings[imp->type_params[i]] = te_.resolve(type_args[i]);
            }
        }
    }
    class_type_bindings_[mangled] = bindings;
    enum_generic_origin_[mangled] = GenericOrigin{owner_mod, name, std::move(resolved_args)};

    TypedEnum ten;
    ten.name = mangled;
    ten.display_name = name;
    int tag = 0;
    for (const auto& v : gen->variants) {
        TypedEnumVariant tv;
        tv.name = v.name;
        tv.tag = tag++;
        for (const auto& pa : v.payload_annots) {
            tv.payload_types.push_back(te_.resolve(resolve_annot(pa)));
        }
        ten.variant_tags[tv.name] = tv.tag;
        ten.variants.push_back(std::move(tv));
    }

    ms.enum_keys[mangled] = mangled;
    enum_owner_mod_[mangled] = owner_mod;
    enum_order_.push_back(mangled);
    typed_enums_[mangled] = std::move(ten);

    if (iit != ms.generic_enum_impls.end()) {
        for (const ImplDecl* imp : iit->second) {
            for (const auto& m : imp->methods) {
                if (enum_methods_[mangled].count(m.name)) {
                    throw CompileError(m.loc, "duplicate method '" + m.name + "' in impl '" + name + "'");
                }
                auto cm = std::make_unique<FuncDecl>();
                cm->loc = m.loc;
                cm->name = m.name;
                cm->type_params = m.type_params;
                cm->type_bounds = m.type_bounds;
                cm->params = m.params;
                cm->return_annot = m.return_annot;
                cm->body = clone_stmts(m.body);
                cm->is_method = true;
                cm->is_enum_method = true;
                cm->owner_class = mangled;
                cm->is_export = m.is_export;
                cm->export_name = m.export_name;
                cm->cc = m.cc;
                enum_methods_[mangled][m.name] = cm.get();
                owned_impl_methods_.push_back(std::move(cm));
            }
        }
    }
    return mangled;
}

TypePtr TypeChecker::resolve_type_alias(
    int owner_mod,
    const TypeAliasDecl& alias,
    const std::vector<TypeAnnot>& arg_annots,
    const SourceLoc& loc
) {
    if (arg_annots.size() != alias.type_params.size()) {
        if (alias.type_params.empty()) {
            throw CompileError(loc, "type alias '" + alias.name + "' does not take type arguments");
        }
        throw CompileError(loc, "generic type alias '" + alias.name + "' expects " +
            std::to_string(alias.type_params.size()) + " type argument(s), got " +
            std::to_string(arg_annots.size()));
    }
    // Resolve type arguments in the caller's module and type parameter scope first
    std::vector<TypePtr> resolved_args;
    resolved_args.reserve(arg_annots.size());
    for (const auto& ta : arg_annots) {
        resolved_args.push_back(te_.resolve(resolve_annot(ta)));
    }
    std::string guard_key = std::to_string(owner_mod) + "::" + alias.name;
    if (resolving_aliases_.count(guard_key)) {
        throw CompileError(loc, "cyclic type alias '" + alias.name + "'");
    }
    struct AliasGuard {
        std::unordered_set<std::string>& set;
        std::string key;
        AliasGuard(std::unordered_set<std::string>& s, std::string k) : set(s), key(std::move(k)) { set.insert(key); }
        ~AliasGuard() { set.erase(key); }
    } aguard(resolving_aliases_, guard_key);
    ModGuard mguard(cur_mod_, owner_mod);
    TypeParamGuard tpguard(active_type_params_);
    active_type_params_.clear();
    for (size_t i = 0; i < alias.type_params.size(); ++i) {
        active_type_params_[alias.type_params[i]] = resolved_args[i];
    }
    return te_.resolve(resolve_annot(alias.target));
}

std::string TypeChecker::resolve_concrete_enum_alias(
    int owner_mod,
    const std::string& name,
    const SourceLoc& loc
) {
    const auto& ms = mod_states_[owner_mod];
    auto it = ms.type_aliases.find(name);
    if (it == ms.type_aliases.end() || !it->second->type_params.empty()) return "";
    TypePtr resolved = te_.resolve(resolve_type_alias(owner_mod, *it->second, {}, loc));
    if (resolved && resolved->kind == TypeKind::Enum) {
        return resolved->enum_name;
    }
    return "";
}

bool TypeChecker::expr_to_type_annot(const Expr& e, TypeAnnot& out) {
    out = TypeAnnot{};
    out.loc = e.loc;
    if (auto* v = std::get_if<VarExpr>(&e.node)) {
        out.name = v->name;
        return true;
    }
    if (auto* m = std::get_if<MemberExpr>(&e.node)) {
        if (auto* mv = std::get_if<VarExpr>(&m->object->node)) {
            out.module_qualifier = mv->name;
            out.name = m->member;
            return true;
        }
        return false;
    }
    if (auto* t = std::get_if<TryExpr>(&e.node)) {
        if (expr_to_type_annot(*t->operand, out)) {
            out.is_optional = true;
            return true;
        }
        return false;
    }
    if (auto* idx = std::get_if<IndexExpr>(&e.node)) {
        TypeAnnot base_ta, arg_ta;
        if (expr_to_type_annot(*idx->object, base_ta) && expr_to_type_annot(*idx->index, arg_ta)) {
            base_ta.type_args.push_back(std::move(arg_ta));
            out = std::move(base_ta);
            return true;
        }
        return false;
    }
    return false;
}

std::string TypeChecker::resolve_generic_enum_key(
    const Expr& obj,
    const std::vector<TypeAnnot>& targs,
    const Scope& scope,
    const SourceLoc& loc
) {
    if (targs.empty()) return "";
    const auto& cur = mod_states_[cur_mod_];
    int target_mod = -1;
    std::string orig_name;
    if (auto* v = std::get_if<VarExpr>(&obj.node)) {
        auto [var_ty, _] = lookup_var_with_global(v->name, scope);
        if (var_ty || scope.var_aliases.count(v->name)) return "";
        if (cur.generic_enums.count(v->name)) {
            target_mod = cur_mod_;
            orig_name = v->name;
        } else {
            auto iit = cur.imported_symbols.find(v->name);
            if (iit != cur.imported_symbols.end()) {
                int tid = iit->second.first;
                const std::string& orig = iit->second.second;
                if (mod_states_[tid].generic_enums.count(orig)) {
                    cur.used_imported_symbols.insert(v->name);
                    target_mod = tid;
                    orig_name = orig;
                }
            }
        }
    } else if (auto* inner_mem = std::get_if<MemberExpr>(&obj.node)) {
        if (auto* mod_var = std::get_if<VarExpr>(&inner_mem->object->node)) {
            auto [var_ty, _] = lookup_var_with_global(mod_var->name, scope);
            auto ait = cur.module_aliases.find(mod_var->name);
            if (!var_ty && !scope.var_aliases.count(mod_var->name) && ait != cur.module_aliases.end()) {
                int tid = ait->second;
                if (mod_states_[tid].generic_enums.count(inner_mem->member)) {
                    cur.used_module_aliases.insert(mod_var->name);
                    target_mod = tid;
                    orig_name = inner_mem->member;
                }
            }
        }
    }
    if (target_mod < 0) return "";
    std::vector<TypePtr> resolved_args;
    resolved_args.reserve(targs.size());
    for (const auto& ta : targs) {
        resolved_args.push_back(te_.resolve(resolve_annot(ta)));
    }
    return instantiate_generic_enum(target_mod, orig_name, resolved_args, loc);
}

std::string TypeChecker::resolve_generic_enum_match(
    const MatchPattern& pat,
    const TypePtr& base_subj
) {
    if (!base_subj || base_subj->kind != TypeKind::Enum) return "";
    const auto& ten = typed_enums_.at(base_subj->enum_name);
    int subj_owner = enum_owner_mod_.at(base_subj->enum_name);
    const auto& cur = mod_states_[cur_mod_];
    if (!pat.module_qualifier.empty()) {
        auto mit = cur.module_aliases.find(pat.module_qualifier);
        if (mit != cur.module_aliases.end()) {
            int tid = mit->second;
            if (tid == subj_owner && mod_states_[tid].generic_enums.count(pat.enum_name) && ten.display_name == pat.enum_name) {
                cur.used_module_aliases.insert(pat.module_qualifier);
                return base_subj->enum_name;
            }
        }
        return "";
    }
    if (cur_mod_ == subj_owner && cur.generic_enums.count(pat.enum_name) && ten.display_name == pat.enum_name) {
        return base_subj->enum_name;
    }
    auto iit = cur.imported_symbols.find(pat.enum_name);
    if (iit != cur.imported_symbols.end()) {
        int tid = iit->second.first;
        const std::string& orig = iit->second.second;
        if (tid == subj_owner && mod_states_[tid].generic_enums.count(orig) && ten.display_name == orig) {
            cur.used_imported_symbols.insert(pat.enum_name);
            return base_subj->enum_name;
        }
    }
    return "";
}

void TypeChecker::bind_type_params_from_actual(const TypeAnnot& annot, TypePtr actual, const SourceLoc& loc) {
    actual = te_.resolve(actual);
    if (!actual || actual->kind == TypeKind::TypeVar) return;
    if (annot.is_optional) {
        if (actual->kind == TypeKind::Optional && actual->elem) {
            TypeAnnot inner = annot;
            inner.is_optional = false;
            bind_type_params_from_actual(inner, actual->elem, loc);
        }
        return;
    }
    if (annot.is_func) {
        if (actual->kind == TypeKind::Func && annot.param_annots.size() == actual->param_types.size()) {
            for (size_t i = 0; i < annot.param_annots.size(); ++i) {
                bind_type_params_from_actual(annot.param_annots[i], actual->param_types[i], loc);
            }
            if (annot.return_annot && actual->return_type) {
                bind_type_params_from_actual(*annot.return_annot, actual->return_type, loc);
            }
        }
        return;
    }
    if (annot.module_qualifier.empty()) {
        auto tpit = active_type_params_.find(annot.name);
        if (tpit != active_type_params_.end()) {
            te_.unify(tpit->second, actual, loc, "generic type parameter '" + annot.name + "'");
            return;
        }
        if (annot.name == "list" && actual->kind == TypeKind::List && annot.type_args.size() == 1 && actual->elem) {
            bind_type_params_from_actual(annot.type_args[0], actual->elem, loc);
            return;
        }
        if (annot.name == "set" && actual->kind == TypeKind::Set && annot.type_args.size() == 1 && actual->elem) {
            bind_type_params_from_actual(annot.type_args[0], actual->elem, loc);
            return;
        }
        if (annot.name == "dict" && actual->kind == TypeKind::Dict && annot.type_args.size() == 2 && actual->key_type && actual->val_type) {
            bind_type_params_from_actual(annot.type_args[0], actual->key_type, loc);
            bind_type_params_from_actual(annot.type_args[1], actual->val_type, loc);
            return;
        }
        if (annot.name == "tuple" && actual->kind == TypeKind::Tuple && annot.type_args.size() == actual->tuple_elems.size()) {
            for (size_t i = 0; i < annot.type_args.size(); ++i) {
                bind_type_params_from_actual(annot.type_args[i], actual->tuple_elems[i], loc);
            }
            return;
        }
    }
    if (actual->kind == TypeKind::Enum && !annot.type_args.empty()) {
        auto oit = enum_generic_origin_.find(actual->enum_name);
        if (oit != enum_generic_origin_.end() && oit->second.type_args.size() == annot.type_args.size()) {
            const auto& cur = mod_states_[cur_mod_];
            int expect_mod = cur_mod_;
            std::string expect_name = annot.name;
            if (!annot.module_qualifier.empty()) {
                auto mit = cur.module_aliases.find(annot.module_qualifier);
                if (mit != cur.module_aliases.end()) expect_mod = mit->second;
            } else {
                auto imp = cur.imported_symbols.find(annot.name);
                if (imp != cur.imported_symbols.end()) {
                    expect_mod = imp->second.first;
                    expect_name = imp->second.second;
                }
            }
            if (oit->second.owner_mod == expect_mod && oit->second.base_name == expect_name) {
                for (size_t i = 0; i < annot.type_args.size(); ++i) {
                    bind_type_params_from_actual(annot.type_args[i], oit->second.type_args[i], loc);
                }
            }
        }
        return;
    }
    if (actual->kind == TypeKind::Class && !annot.type_args.empty()) {
        auto oit = class_generic_origin_.find(actual->class_name);
        if (oit != class_generic_origin_.end() && oit->second.type_args.size() == annot.type_args.size()) {
            const auto& cur = mod_states_[cur_mod_];
            int expect_mod = cur_mod_;
            std::string expect_name = annot.name;
            if (!annot.module_qualifier.empty()) {
                auto mit = cur.module_aliases.find(annot.module_qualifier);
                if (mit != cur.module_aliases.end()) expect_mod = mit->second;
            } else {
                auto imp = cur.imported_symbols.find(annot.name);
                if (imp != cur.imported_symbols.end()) {
                    expect_mod = imp->second.first;
                    expect_name = imp->second.second;
                }
            }
            if (oit->second.owner_mod == expect_mod && oit->second.base_name == expect_name) {
                for (size_t i = 0; i < annot.type_args.size(); ++i) {
                    bind_type_params_from_actual(annot.type_args[i], oit->second.type_args[i], loc);
                }
            }
        }
    }
}

TypeChecker::FuncSig TypeChecker::instantiate_function(
    const FuncDecl& decl,
    int owner_mod,
    const std::vector<TypePtr>& arg_types,
    const SourceLoc& call_loc,
    std::vector<ExprPtr>* call_args,
    bool has_self_prepended,
    const std::unordered_map<std::string, TypePtr>* explicit_type_args
) {
    ModGuard guard(cur_mod_, owner_mod);
    TypeParamGuard tpguard(active_type_params_);
    if (decl.is_method) {
        auto bit = class_type_bindings_.find(decl.owner_class);
        if (bit != class_type_bindings_.end()) {
            for (const auto& [k, v] : bit->second) active_type_params_[k] = v;
        }
    }
    for (const auto& tp : decl.type_params) {
        if (explicit_type_args) {
            auto eit = explicit_type_args->find(tp);
            if (eit != explicit_type_args->end()) {
                active_type_params_[tp] = eit->second;
                continue;
            }
        }
        active_type_params_[tp] = te_.fresh_var();
    }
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
        if (decl.params[i].type_annot.has_value()) {
            if (!decl.type_params.empty() && !decl.is_export) {
                bind_type_params_from_actual(*decl.params[i].type_annot, actual, call_loc);
            }
            TypePtr expected = decl.is_export
                ? resolve_ffi_annot(*decl.params[i].type_annot, false).second
                : resolve_annot(*decl.params[i].type_annot);
            int arg_idx = static_cast<int>(i) - (has_self_prepended ? 1 : 0);
            if (call_args && arg_idx >= 0 && static_cast<size_t>(arg_idx) < call_args->size()) {
                unify_or_lift(expected, *(*call_args)[static_cast<size_t>(arg_idx)],
                    "argument '" + decl.params[i].name + "' of '" + decl.name + "'");
            } else {
                te_.unify(expected, actual, call_loc,
                    "argument '" + decl.params[i].name + "' of '" + decl.name + "'");
            }
            TypePtr resolved = te_.resolve(expected);
            if (te_.contains_typevar(resolved)) {
                throw CompileError(
                    call_loc,
                    "cannot infer concrete type for argument " + std::to_string(i + 1) +
                    " in call to '" + decl.name + "'"
                );
            }
            concrete_params.push_back(resolved);
        } else if (decl.is_method && i == 0 && decl.params[i].name == "self") {
            TypePtr expected = decl.is_struct_method
                ? te_.t_struct(ms.struct_keys.at(decl.owner_class))
                : (decl.is_enum_method
                    ? te_.t_enum(ms.enum_keys.at(decl.owner_class))
                    : te_.t_class(ms.class_keys.at(decl.owner_class)));
            te_.unify(expected, actual, call_loc, "method receiver 'self'");
            concrete_params.push_back(expected);
        } else {
            if (te_.contains_typevar(actual)) {
                throw CompileError(
                    call_loc,
                    "cannot infer concrete type for argument " + std::to_string(i + 1) +
                    " in call to '" + decl.name + "'"
                );
            }
            concrete_params.push_back(actual);
        }
    }
    if (!decl.type_bounds.empty()) {
        check_trait_bounds(owner_mod, decl.type_bounds, active_type_params_, call_loc);
    }

    // Build deterministic mangled symbol name
    std::ostringstream sym;
    if (decl.is_struct_method) {
        sym << "np_sm_" << ms.struct_keys.at(decl.owner_class) << "_" << decl.name;
    } else if (decl.is_enum_method) {
        sym << "np_em_" << ms.enum_keys.at(decl.owner_class) << "_" << decl.name;
    } else if (decl.is_method) {
        sym << "np_m_" << ms.class_keys.at(decl.owner_class) << "_" << decl.name;
    } else {
        sym << "np_fn_" << ms.sym_prefix << decl.name;
    }
    for (const auto& pt : concrete_params) {
        sym << "__" << te_.mangle(pt);
    }
    if (!decl.type_params.empty()) {
        sym << "__tp";
        for (const auto& tp : decl.type_params) {
            auto tpit = active_type_params_.find(tp);
            if (tpit != active_type_params_.end()) {
                TypePtr rtp = te_.resolve(tpit->second);
                if (!te_.contains_typevar(rtp)) {
                    sym << "_" << te_.mangle(rtp);
                }
            }
        }
    }
    std::string symbol = sym.str();

    auto it = instantiated_sigs_.find(symbol);
    if (it != instantiated_sigs_.end()) {
        return it->second;
    }

    TypePtr ret_type = decl.return_annot
        ? (decl.is_export ? resolve_ffi_annot(*decl.return_annot, true).second : resolve_annot(*decl.return_annot))
        : te_.fresh_var();
    FuncSig sig;
    sig.symbol = symbol;
    sig.param_types = concrete_params;
    sig.return_type = ret_type;
    instantiated_sigs_[symbol] = sig;

    Scope fn_scope;
    fn_scope.is_global = false;
    fn_scope.return_type = ret_type;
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
    bool emit_unused_local = !ms.is_stdlib || ms.sym_prefix.empty();
    for (const auto& vname : fn_scope.var_order) {
        if (emit_unused_local && !vname.empty() && vname[0] != '_' && vname != "self" &&
            !fn_scope.used_vars.count(vname) && !fn_scope.captured_vars.count(vname)) {
            auto lit = fn_scope.var_locs.find(vname);
            const SourceLoc& wloc = (lit != fn_scope.var_locs.end()) ? lit->second : decl.loc;
            warnings_.emplace_back(wloc, "unused local variable '" + vname + "' in function '" + decl.name + "'");
        }
        locals.push_back(TypedVar{vname, te_.resolve(fn_scope.vars[vname]), ""});
    }

    TypedFunc tf;
    tf.symbol = symbol;
    tf.display_name = decl.is_method ? (decl.owner_class + "." + decl.name) : decl.name;
    tf.loc = decl.loc;
    tf.params = std::move(typed_params);
    tf.return_type = final_ret;
    tf.locals = std::move(locals);
    tf.body = std::move(body);
    typed_funcs_.push_back(std::move(tf));

    return instantiated_sigs_[symbol];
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
            } else if constexpr (std::is_same_v<T, MatchStmt>) {
                finalize_expr(*n.subject);
                for (auto& arm : n.arms) {
                    if (arm.guard) finalize_expr(*arm.guard);
                    finalize_stmts(arm.body);
                }
            } else if constexpr (std::is_same_v<T, RaiseStmt>) {
                if (n.expr) finalize_expr(*n.expr);
            } else if constexpr (std::is_same_v<T, TryStmt>) {
                finalize_stmts(n.try_body);
                finalize_stmts(n.catch_body);
            } else if constexpr (std::is_same_v<T, TraitDecl>) {
            // Registered in collect_top_level_decls; compile-time only
        } else if constexpr (std::is_same_v<T, GlobalStmt>) {
                // no-op
            } else if constexpr (std::is_same_v<T, DeferStmt>) {
                if (n.stmt) {
                    std::vector<StmtPtr> tmp;
                    // finalize inner stmt expression/nested stmts
                    std::visit([&](auto& inner) {
                        using IT = std::decay_t<decltype(inner)>;
                        if constexpr (std::is_same_v<IT, ExprStmt>) finalize_expr(*inner.expr);
                        else if constexpr (std::is_same_v<IT, AssignStmt>) {
                            finalize_expr(*inner.target);
                            finalize_expr(*inner.value);
                            if (inner.var_type) inner.var_type = te_.resolve(inner.var_type);
                        }
                    }, n.stmt->node);
                }
            } else if constexpr (std::is_same_v<T, WithStmt>) {
                finalize_expr(*n.expr);
                if (n.var_type) n.var_type = te_.resolve(n.var_type);
                if (n.close_stmt) {
                    if (auto* es = std::get_if<ExprStmt>(&n.close_stmt->node)) finalize_expr(*es->expr);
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
    if (expr.inner_type_before_wrap) {
        expr.inner_type_before_wrap = te_.resolve(expr.inner_type_before_wrap);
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
        } else if constexpr (std::is_same_v<T, ListCompExpr>) {
            finalize_expr(*n.elem_expr);
            finalize_expr(*n.iterable);
            if (n.filter_cond) finalize_expr(*n.filter_cond);
        } else if constexpr (std::is_same_v<T, DictCompExpr>) {
            finalize_expr(*n.key_expr);
            finalize_expr(*n.val_expr);
            finalize_expr(*n.iterable);
            if (n.filter_cond) finalize_expr(*n.filter_cond);
        } else if constexpr (std::is_same_v<T, FStringExpr>) {
            for (auto& p : n.parts) finalize_expr(*p);
        } else if constexpr (std::is_same_v<T, UnaryExpr>) {
            finalize_expr(*n.operand);
        } else if constexpr (std::is_same_v<T, BinaryExpr>) {
            finalize_expr(*n.lhs);
            finalize_expr(*n.rhs);
        } else if constexpr (std::is_same_v<T, TernaryExpr>) {
            finalize_expr(*n.cond);
            finalize_expr(*n.then_expr);
            finalize_expr(*n.else_expr);
        } else if constexpr (std::is_same_v<T, MatchExpr>) {
            finalize_expr(*n.subject);
            for (auto& arm : n.arms) {
                if (arm.guard) finalize_expr(*arm.guard);
                finalize_expr(*arm.value);
            }
        } else if constexpr (std::is_same_v<T, TryExpr>) {
            finalize_expr(*n.operand);
            if (n.err_payload_type) {
                n.err_payload_type = te_.resolve(n.err_payload_type);
            }
        } else if constexpr (std::is_same_v<T, CallExpr>) {
            if (n.is_indirect_call) {
                finalize_expr(*n.callee);
            } else if (auto* mem = std::get_if<MemberExpr>(&n.callee->node)) {
                if (mem->resolved_global_symbol.empty() && !n.is_constructor && !n.is_enum_constructor &&
                    (!mem->object->inferred_type || mem->object->inferred_type->kind != TypeKind::Void)) {
                    // Only finalize receiver if it was typechecked (not a module alias)
                    if (mem->object->inferred_type) {
                        finalize_expr(*mem->object);
                    }
                }
            }
            for (auto& a : n.args) {
                if (a) finalize_expr(*a);
            }
        } else if constexpr (std::is_same_v<T, IndexExpr>) {
            finalize_expr(*n.object);
            finalize_expr(*n.index);
        } else if constexpr (std::is_same_v<T, SliceExpr>) {
            finalize_expr(*n.object);
            if (n.start) finalize_expr(*n.start);
            if (n.stop) finalize_expr(*n.stop);
            if (n.step) finalize_expr(*n.step);
        } else if constexpr (std::is_same_v<T, MemberExpr>) {
            if (n.resolved_global_symbol.empty() && !n.is_enum_unit && !n.is_func_value && n.object->inferred_type) {
                finalize_expr(*n.object);
            }
        }
    }, expr.node);
}


} // namespace newpy
