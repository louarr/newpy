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
        auto eit = target.enum_keys.find(annot.name);
        if (eit != target.enum_keys.end()) {
            if (!annot.type_args.empty()) {
                throw CompileError(annot.loc, "enum '" + annot.name + "' does not take type arguments");
            }
            return wrap_opt(te_.t_enum(eit->second));
        }
        throw CompileError(annot.loc, "module '" + target.name + "' has no class, struct, or enum '" + annot.name + "'");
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
        std::string key = instantiate_generic_class(cur_mod_, annot.name, targs, annot.loc);
        return wrap_opt(te_.t_class(key));
    }
    auto imp_gcit = cur.imported_symbols.find(annot.name);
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
            std::string key = instantiate_generic_class(tid, orig, targs, annot.loc);
            return wrap_opt(te_.t_class(key));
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
    typed_funcs_.clear();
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
        ms.global_scope.is_global = true;

        for (const auto& stmt : lm.ast.statements) {
            if (auto* td = std::get_if<TraitDecl>(&stmt->node)) {
                if (ms.trait_decls.count(td->name)) {
                    throw CompileError(stmt->loc, "duplicate trait declaration '" + td->name + "'");
                }
                ms.trait_decls[td->name] = td;
            } else if (auto* cls = std::get_if<ClassDecl>(&stmt->node)) {
                if (ms.class_decls.count(cls->name) || ms.generic_classes.count(cls->name) ||
                    ms.struct_decls.count(cls->name) || ms.enum_decls.count(cls->name) || ms.generic_enums.count(cls->name)) {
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
                if (ms.struct_decls.count(st->name) || ms.class_decls.count(st->name) || ms.enum_decls.count(st->name)) {
                    throw CompileError(st->loc, "duplicate type definition '" + st->name + "'");
                }
                std::string skey = ms.sym_prefix + st->name;
                ms.struct_decls[st->name] = st;
                ms.struct_keys[st->name] = skey;
                struct_owner_mod_[skey] = m;
            } else if (auto* en = std::get_if<EnumDecl>(&stmt->node)) {
                if (ms.enum_decls.count(en->name) || ms.generic_enums.count(en->name) ||
                    ms.class_decls.count(en->name) || ms.generic_classes.count(en->name) || ms.struct_decls.count(en->name)) {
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
                ms.module_aliases[imp->alias] = imp->resolved_module_id;
            } else if (auto* fimp = std::get_if<FromImportStmt>(&stmt->node)) {
                for (const auto& item : fimp->items) {
                    ms.imported_symbols[item.alias] = {fimp->resolved_module_id, item.name};
                }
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
    for (const auto& ekey : enum_order_) {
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
    out.warnings = std::move(warnings_);
    if (!errors_.empty()) {
        throw CompileErrorList(errors_);
    }
    return out;
}

struct TypeParamGuard {
    std::unordered_map<std::string, TypePtr>& ref;
    std::unordered_map<std::string, TypePtr> saved;
    explicit TypeParamGuard(std::unordered_map<std::string, TypePtr>& r) : ref(r), saved(r) {}
    ~TypeParamGuard() { ref = std::move(saved); }
};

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
                if (concrete->kind != TypeKind::Class) {
                    throw CompileError(loc, "type '" + te_.to_string(concrete) +
                        "' does not satisfy trait '" + tname + "': missing method '" + req.name + "'");
                }
                auto cmit = class_methods_.find(concrete->class_name);
                if (cmit == class_methods_.end() || !cmit->second.count(req.name)) {
                    throw CompileError(loc, "type '" + te_.to_string(concrete) +
                        "' does not satisfy trait '" + tname + "': missing method '" + req.name + "'");
                }
                const FuncDecl* impl = cmit->second.at(req.name);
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
    for (size_t i = 0; i < gcls->type_params.size(); ++i) {
        TypePtr resolved = te_.resolve(type_args[i]);
        active_type_params_[gcls->type_params[i]] = resolved;
        bindings[gcls->type_params[i]] = resolved;
    }
    check_trait_bounds(owner_mod, gcls->type_bounds, bindings, loc);
    class_type_bindings_[mangled] = bindings;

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
    for (size_t i = 0; i < gen->type_params.size(); ++i) {
        active_type_params_[gen->type_params[i]] = te_.resolve(type_args[i]);
    }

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
        ten.variants.push_back(std::move(tv));
    }

    ms.enum_keys[mangled] = mangled;
    enum_owner_mod_[mangled] = owner_mod;
    enum_order_.push_back(mangled);
    typed_enums_[mangled] = std::move(ten);
    return mangled;
}

TypeChecker::FuncSig TypeChecker::instantiate_function(
    const FuncDecl& decl,
    int owner_mod,
    const std::vector<TypePtr>& arg_types,
    const SourceLoc& call_loc,
    std::vector<ExprPtr>* call_args,
    bool has_self_prepended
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
            TypePtr expected = te_.t_class(ms.class_keys.at(decl.owner_class));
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
        if (!vname.empty() && vname[0] != '_' && vname != "self" &&
            !fn_scope.used_vars.count(vname) && !fn_scope.captured_vars.count(vname)) {
            warnings_.emplace_back(decl.loc, "unused local variable '" + vname + "' in function '" + decl.name + "'");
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
                    if (scope.is_global) {
                        var->resolved_global_symbol = "@np_glob_" + mod_states_[cur_mod_].sym_prefix + var->name;
                    }
                    n.target->inferred_type = var_ty;
                    n.var_type = var_ty;
                    n.is_new_var = true;
                } else {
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
                } else {
                    throw CompileError(stmt.loc, "index assignment requires a list, dict, bytes, or fixed array, got '" + te_.to_string(obj_ty) + "'");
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
                subj_ty->kind != TypeKind::Str) {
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
                        covered_none = true;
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
                        const auto& cur = mod_states_[cur_mod_];
                        std::string pat_ekey;
                        if (!pat.module_qualifier.empty()) {
                            auto mit = cur.module_aliases.find(pat.module_qualifier);
                            if (mit == cur.module_aliases.end()) {
                                throw CompileError(pat.loc, "unknown module '" + pat.module_qualifier + "' in pattern");
                            }
                            const auto& target = mod_states_[mit->second];
                            auto eit = target.enum_keys.find(pat.enum_name);
                            if (eit == target.enum_keys.end()) {
                                throw CompileError(pat.loc, "module '" + target.name + "' has no enum '" + pat.enum_name + "'");
                            }
                            pat_ekey = eit->second;
                        } else {
                            auto eit = cur.enum_keys.find(pat.enum_name);
                            if (eit != cur.enum_keys.end()) {
                                pat_ekey = eit->second;
                            } else {
                                auto iit = cur.imported_symbols.find(pat.enum_name);
                                if (iit != cur.imported_symbols.end()) {
                                    const auto& target = mod_states_[iit->second.first];
                                    auto teit = target.enum_keys.find(iit->second.second);
                                    if (teit != target.enum_keys.end()) {
                                        pat_ekey = teit->second;
                                    }
                                }
                            }
                            if (pat_ekey.empty()) {
                                throw CompileError(pat.loc, "unknown enum '" + pat.enum_name + "' in pattern");
                            }
                        }

                        TypePtr base = (subj_ty->kind == TypeKind::Optional) ? te_.resolve(subj_ty->elem) : subj_ty;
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
                        covered_tags[static_cast<size_t>(tag)] = true;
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
                        auto iit = cur.imported_symbols.find(v->name);
                        if (iit != cur.imported_symbols.end()) {
                            const auto& target = mod_states_[iit->second.first];
                            auto teit = target.enum_keys.find(iit->second.second);
                            if (teit != target.enum_keys.end()) return teit->second;
                        }
                    }
                } else if (auto* inner_mem = std::get_if<MemberExpr>(&obj.node)) {
                    if (auto* mod_var = std::get_if<VarExpr>(&inner_mem->object->node)) {
                        auto [var_ty, _] = lookup_var_with_global(mod_var->name, scope);
                        auto ait = cur.module_aliases.find(mod_var->name);
                        if (!var_ty && !scope.var_aliases.count(mod_var->name) && ait != cur.module_aliases.end()) {
                            const auto& target = mod_states_[ait->second];
                            auto teit = target.enum_keys.find(inner_mem->member);
                            if (teit != target.enum_keys.end()) return teit->second;
                        }
                    }
                }
                return "";
            };

            std::string ekey = resolve_enum_key(*n.object);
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
            if (obj_ty->kind == TypeKind::Struct) {
                const TypedStruct& tst = typed_structs_.at(obj_ty->struct_name);
                for (size_t i = 0; i < tst.fields.size(); ++i) {
                    if (tst.fields[i].name == n.member) {
                        n.field_index = static_cast<int>(i);
                        return tst.fields[i].type;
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
                    return tcls.fields[i].type;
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
                            const auto& cur = mod_states_[cur_mod_];
                            std::string pat_ekey;
                            if (!pat.module_qualifier.empty()) {
                                auto mit = cur.module_aliases.find(pat.module_qualifier);
                                if (mit == cur.module_aliases.end()) {
                                    throw CompileError(pat.loc, "unknown module '" + pat.module_qualifier + "' in pattern");
                                }
                                const auto& target = mod_states_[mit->second];
                                auto eit = target.enum_keys.find(pat.enum_name);
                                if (eit == target.enum_keys.end()) {
                                    throw CompileError(pat.loc, "module '" + target.name + "' has no enum '" + pat.enum_name + "'");
                                }
                                pat_ekey = eit->second;
                            } else {
                                auto eit = cur.enum_keys.find(pat.enum_name);
                                if (eit != cur.enum_keys.end()) {
                                    pat_ekey = eit->second;
                                } else {
                                    auto iit = cur.imported_symbols.find(pat.enum_name);
                                    if (iit != cur.imported_symbols.end()) {
                                        const auto& target = mod_states_[iit->second.first];
                                        auto teit = target.enum_keys.find(iit->second.second);
                                        if (teit != target.enum_keys.end()) pat_ekey = teit->second;
                                    }
                                }
                                if (pat_ekey.empty()) {
                                    throw CompileError(pat.loc, "unknown enum '" + pat.enum_name + "' in pattern");
                                }
                            }
                            TypePtr base = (subj_ty->kind == TypeKind::Optional) ? te_.resolve(subj_ty->elem) : subj_ty;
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
        for (size_t i = 0; i < call.args.size(); ++i) {
            TypePtr exp_ty = nullptr;
            if (i + 1 < init_decl.params.size() && init_decl.params[i + 1].type_annot.has_value()) {
                ModGuard guard(cur_mod_, owner_m);
                exp_ty = resolve_annot(*init_decl.params[i + 1].type_annot);
            }
            if (!call.args[i]) {
                ModGuard guard(cur_mod_, owner_m);
                call.args[i] = clone_expr(*init_decl.params[i + 1].default_value);
                arg_types.push_back(te_.resolve(check_expr_with_expected(*call.args[i], mod_states_[owner_m].global_scope, exp_ty)));
            } else {
                arg_types.push_back(te_.resolve(check_expr_with_expected(*call.args[i], scope, exp_ty)));
            }
        }
        fill_default_args(call, init_decl, owner_m, true, arg_types);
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

    auto check_decl_args = [&](const FuncDecl& decl, int owner_mod, bool has_self_prepended, TypePtr self_ty) {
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
            active_type_params_[tp] = te_.fresh_var();
        }
        std::vector<TypePtr> arg_types;
        if (has_self_prepended) arg_types.push_back(self_ty);
        for (size_t i = 0; i < call.args.size(); ++i) {
            size_t pidx = i + (has_self_prepended ? 1 : 0);
            TypePtr exp_ty = nullptr;
            if (pidx < decl.params.size() && decl.params[pidx].type_annot.has_value()) {
                ModGuard guard(cur_mod_, owner_mod);
                exp_ty = decl.is_export
                    ? resolve_ffi_annot(*decl.params[pidx].type_annot, false).second
                    : resolve_annot(*decl.params[pidx].type_annot);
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
                    auto iit = cur.imported_symbols.find(v->name);
                    if (iit != cur.imported_symbols.end()) {
                        const auto& target = mod_states_[iit->second.first];
                        auto teit = target.enum_keys.find(iit->second.second);
                        if (teit != target.enum_keys.end()) return teit->second;
                    }
                }
            } else if (auto* inner_mem = std::get_if<MemberExpr>(&obj.node)) {
                if (auto* mod_var = std::get_if<VarExpr>(&inner_mem->object->node)) {
                    auto [var_ty, _] = lookup_var_with_global(mod_var->name, scope);
                    auto ait = cur.module_aliases.find(mod_var->name);
                    if (!var_ty && !scope.var_aliases.count(mod_var->name) && ait != cur.module_aliases.end()) {
                        const auto& target = mod_states_[ait->second];
                        auto teit = target.enum_keys.find(inner_mem->member);
                        if (teit != target.enum_keys.end()) return teit->second;
                    }
                }
            }
            return "";
        };

        std::string ekey = resolve_enum_key_for_call(*mem->object);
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
                int target_id = ait->second;
                const auto& target = mod_states_[target_id];
                const std::string& sym_name = mem->member;

                if (target.class_keys.count(sym_name)) {
                    return check_class_constructor(call, target.class_keys.at(sym_name), sym_name, loc, scope);
                }
                if (target.struct_keys.count(sym_name)) {
                    return check_struct_constructor(call, target.struct_keys.at(sym_name), sym_name, loc, scope);
                }
                if (target.extern_funcs.count(sym_name)) {
                    return check_extern_call(call, target.extern_funcs.at(sym_name), loc, scope);
                }
                auto fit = target.func_decls.find(sym_name);
                if (fit != target.func_decls.end()) {
                    std::vector<TypePtr> arg_types = check_decl_args(*fit->second, target_id, false, nullptr);
                    FuncSig sig = instantiate_function(*fit->second, target_id, arg_types, loc, &call.args, false);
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
                suggest_closest(mem->member, {"add", "remove", "discard", "clear", "len", "copy"}));
        }

        if (obj_ty->kind == TypeKind::Dict) {
            return check_dict_method(call, *mem, obj_ty, loc, scope);
        }

        if (obj_ty->kind == TypeKind::Str) {
            return check_str_method(call, *mem, loc, scope);
        }

        if (obj_ty->kind == TypeKind::Bytes) {
            return check_bytes_method(call, *mem, loc, scope);
        }

        if (obj_ty->kind == TypeKind::Struct) {
            call.is_builtin = true;
            call.is_method_call = true;
            call.struct_name = obj_ty->struct_name;
            if (mem->member == "copy") {
                if (!call.args.empty()) {
                    throw CompileError(loc, "'" + typed_structs_.at(obj_ty->struct_name).display_name + ".copy()' takes 0 arguments");
                }
                call.builtin_name = "struct_copy";
                return obj_ty;
            }
            if (mem->member == "write_to") {
                if (call.args.size() != 1) {
                    throw CompileError(loc, "'" + typed_structs_.at(obj_ty->struct_name).display_name + ".write_to()' expects 1 'ptr' argument");
                }
                check_expr_with_expected(*call.args[0], scope, te_.t_ptr());
                unify_or_lift(te_.t_ptr(), *call.args[0], "struct.write_to");
                call.builtin_name = "struct_write_to";
                return te_.t_void();
            }
            throw CompileError(loc, "struct '" + typed_structs_.at(obj_ty->struct_name).display_name + "' has no method '" + mem->member + "'");
        }

        if (obj_ty->kind == TypeKind::Class) {
            auto mit = class_methods_[obj_ty->class_name].find(mem->member);
            if (mit != class_methods_[obj_ty->class_name].end()) {
                const FuncDecl* mdecl = mit->second;
                int owner_m = class_owner_mod_[obj_ty->class_name];
                std::vector<TypePtr> arg_types = check_decl_args(*mdecl, owner_m, true, obj_ty);
                FuncSig sig = instantiate_function(*mdecl, owner_m, arg_types, loc, &call.args, true);
                call.is_method_call = true;
                call.resolved_callee_symbol = sig.symbol;
                return te_.resolve(sig.return_type);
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
            TypeParamGuard tp_guard(active_type_params_);
            active_type_params_ = explicit_tp;
            std::vector<TypePtr> arg_types = check_decl_args(fd, cur_mod_, false, nullptr);
            FuncSig sig = instantiate_function(fd, cur_mod_, arg_types, loc, &call.args, false);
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

void TypeChecker::bind_assign_target(Expr& target, TypePtr rhs_ty, const SourceLoc& loc, Scope& scope) {
    if (auto* var = std::get_if<VarExpr>(&target.node)) {
        scope.narrowed_vars.erase(var->name);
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
