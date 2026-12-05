#include "codegen.hpp"
#include "toolchain.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iomanip>

namespace newpy {


std::string CodeGen::emit_builtin(const CallExpr& call, const TypePtr& res_ty, const SourceLoc& loc) {
    const std::string& b = call.builtin_name;

    if (b == "sizeof") {
        return std::to_string(call.resolved_sizeof_bytes);
    }

    if (b == "addr_of") {
        std::string v = emit_expr(*call.args[0]);
        if (call.args[0]->inferred_type->kind == TypeKind::Bytes) {
            std::string r = next_reg("bp");
            emit(r + " = call ptr @np_bytes_ptr(ptr " + v + ")");
            return r;
        }
        return v;
    }

    if (b == "fn_ptr") {
        return "@" + call.callback_symbol;
    }

    if (b == "struct_copy") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string src = emit_expr(*mem.object);
        const TypedStruct* ts = struct_map_.at(call.struct_name);
        std::string dst = next_reg("scopy");
        emit(dst + " = call ptr @np_alloc(i64 " + std::to_string(ts->byte_size) + ")");
        emit("call void @llvm.memcpy.p0.p0.i64(ptr " + dst + ", ptr " + src + ", i64 " +
             std::to_string(ts->byte_size) + ", i1 false)");
        return dst;
    }

    if (b == "struct_write_to") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string src = emit_expr(*mem.object);
        std::string dst = emit_expr(*call.args[0]);
        const TypedStruct* ts = struct_map_.at(call.struct_name);
        emit("call void @np_checked_memcpy(ptr " + dst + ", ptr " + src + ", i64 " +
             std::to_string(ts->byte_size) + ")");
        return "0";
    }

    if (b == "print") {
        for (size_t i = 0; i < call.args.size(); ++i) {
            if (i > 0) emit("call void @np_print_space()");
            std::string v = emit_expr(*call.args[i]);
            emit_print_value(v, call.args[i]->inferred_type);
        }
        emit("call void @np_print_newline()");
        return "0";
    }

    if (b == "len") {
        std::string v = emit_expr(*call.args[0]);
        TypeKind k = call.args[0]->inferred_type->kind;
        if (k == TypeKind::Tuple) {
            return std::to_string(call.args[0]->inferred_type->tuple_elems.size());
        }
        if (k == TypeKind::FixedArray) {
            return std::to_string(call.args[0]->inferred_type->array_size);
        }
        std::string r = next_reg("len");
        if (k == TypeKind::Str) {
            emit(r + " = call i64 @np_str_len(ptr " + v + ")");
        } else if (k == TypeKind::Dict || k == TypeKind::Set) {
            emit(r + " = call i64 @np_dict_len(ptr " + v + ")");
        } else if (k == TypeKind::Bytes) {
            emit(r + " = call i64 @np_bytes_len(ptr " + v + ")");
        } else {
            emit(r + " = call i64 @np_list_len(ptr " + v + ")");
        }
        return r;
    }

    if (b == "enumerate") {
        std::string v = emit_expr(*call.args[0]);
        std::string r = next_reg("enum");
        emit(r + " = call ptr @np_list_enumerate(ptr " + v + ")");
        return r;
    }

    if (b == "zip") {
        std::string a = emit_expr(*call.args[0]);
        std::string c = emit_expr(*call.args[1]);
        std::string r = next_reg("zip");
        emit(r + " = call ptr @np_list_zip(ptr " + a + ", ptr " + c + ")");
        return r;
    }

    if (b == "str") {
        std::string v = emit_expr(*call.args[0]);
        return emit_to_string(v, call.args[0]->inferred_type);
    }

    if (b == "int") {
        std::string v = emit_expr(*call.args[0]);
        TypePtr at = call.args[0]->inferred_type;
        if (at->kind == TypeKind::Int) return v;
        std::string r = next_reg("toint");
        if (at->kind == TypeKind::Float) emit(r + " = fptosi double " + v + " to i64");
        else if (at->kind == TypeKind::Bool) emit(r + " = zext i1 " + v + " to i64");
        else if (at->kind == TypeKind::Str) emit(r + " = call i64 @np_str_to_int(ptr " + v + ")");
        return r;
    }

    if (b == "float") {
        std::string v = emit_expr(*call.args[0]);
        TypePtr at = call.args[0]->inferred_type;
        if (at->kind == TypeKind::Float) return v;
        std::string r = next_reg("toflt");
        if (at->kind == TypeKind::Int) emit(r + " = sitofp i64 " + v + " to double");
        else if (at->kind == TypeKind::Bool) emit(r + " = uitofp i1 " + v + " to double");
        else if (at->kind == TypeKind::Str) emit(r + " = call double @np_str_to_float(ptr " + v + ")");
        return r;
    }

    if (b == "bool") {
        std::string v = emit_expr(*call.args[0]);
        TypePtr at = call.args[0]->inferred_type;
        if (at->kind == TypeKind::Bool) return v;
        std::string r = next_reg("tobool");
        if (at->kind == TypeKind::Int) {
            emit(r + " = icmp ne i64 " + v + ", 0");
        } else if (at->kind == TypeKind::Float) {
            emit(r + " = fcmp one double " + v + ", 0.0");
        } else if (at->kind == TypeKind::Str) {
            std::string sl = next_reg("slen");
            emit(sl + " = call i64 @np_str_len(ptr " + v + ")");
            emit(r + " = icmp sgt i64 " + sl + ", 0");
        }
        return r;
    }

    if (b == "abs") {
        std::string v = emit_expr(*call.args[0]);
        if (res_ty->kind == TypeKind::Float) {
            std::string r = next_reg("fabs");
            emit(r + " = call double @llvm.fabs.f64(double " + v + ")");
            return r;
        }
        std::string neg = next_reg("neg");
        std::string isneg = next_reg("isneg");
        std::string r = next_reg("iabs");
        emit(neg + " = sub i64 0, " + v);
        emit(isneg + " = icmp slt i64 " + v + ", 0");
        emit(r + " = select i1 " + isneg + ", i64 " + neg + ", i64 " + v);
        return r;
    }

    if (b == "min" || b == "max") {
        std::string a = emit_expr(*call.args[0]);
        std::string c = emit_expr(*call.args[1]);
        bool is_min = (b == "min");
        if (res_ty->kind == TypeKind::Float) {
            a = to_double(a, call.args[0]->inferred_type);
            c = to_double(c, call.args[1]->inferred_type);
            std::string cmp = next_reg("mcmp");
            std::string r = next_reg("mres");
            emit(cmp + " = fcmp " + std::string(is_min ? "olt" : "ogt") + " double " + a + ", " + c);
            emit(r + " = select i1 " + cmp + ", double " + a + ", double " + c);
            return r;
        }
        std::string cmp = next_reg("mcmp");
        std::string r = next_reg("mres");
        emit(cmp + " = icmp " + std::string(is_min ? "slt" : "sgt") + " i64 " + a + ", " + c);
        emit(r + " = select i1 " + cmp + ", i64 " + a + ", i64 " + c);
        return r;
    }

    if (b == "sqrt") {
        std::string v = to_double(emit_expr(*call.args[0]), call.args[0]->inferred_type);
        std::string r = next_reg("sqrt");
        emit(r + " = call double @llvm.sqrt.f64(double " + v + ")");
        return r;
    }

    if (b == "assert") {
        std::string cond = emit_expr(*call.args[0]);
        std::string msg = (call.args.size() == 2) ? emit_expr(*call.args[1]) : intern_string("");
        std::string ok_lbl = next_label("assert.ok");
        std::string fail_lbl = next_label("assert.fail");
        emit("br i1 " + cond + ", label %" + ok_lbl + ", label %" + fail_lbl);
        emit_label(fail_lbl);
        emit("call void @np_assert_fail(ptr " + msg + ", i64 " + std::to_string(loc.line) + ")");
        emit("unreachable");
        block_terminated_ = true;
        emit_label(ok_lbl);
        return "0";
    }

    if (b == "list_append") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string lptr = emit_expr(*mem.object);
        std::string val = emit_expr(*call.args[0]);
        std::string packed = pack_to_i64(val, call.args[0]->inferred_type);
        emit("call void @np_list_push(ptr " + lptr + ", i64 " + packed + ")");
        return "0";
    }

    if (b == "list_pop") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string lptr = emit_expr(*mem.object);
        std::string raw = next_reg("pop");
        emit(raw + " = call i64 @np_list_pop(ptr " + lptr + ")");
        return unpack_from_i64(raw, res_ty);
    }

    if (b == "list_clear") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string lptr = emit_expr(*mem.object);
        emit("call void @np_list_clear(ptr " + lptr + ")");
        return "";
    }

    if (b == "list_insert") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string lptr = emit_expr(*mem.object);
        std::string idx = emit_expr(*call.args[0]);
        std::string val = emit_expr(*call.args[1]);
        std::string pval = pack_to_i64(val, call.args[1]->inferred_type);
        emit("call void @np_list_insert(ptr " + lptr + ", i64 " + idx + ", i64 " + pval + ")");
        return "";
    }

    if (b == "list_index") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string lptr = emit_expr(*mem.object);
        std::string target = emit_expr(*call.args[0]);
        TypePtr list_ty = mem.object->inferred_type;
        TypePtr elem_ty = list_ty->elem;

        std::string res_slot = next_reg("lidx_res");
        emit(res_slot + " = alloca i64");
        emit("store i64 -1, ptr " + res_slot);

        std::string len = next_reg("lidx_len");
        emit(len + " = call i64 @np_list_len(ptr " + lptr + ")");
        std::string islot = next_reg("lidx_i");
        emit(islot + " = alloca i64");
        emit("store i64 0, ptr " + islot);

        std::string cond_lbl = next_label("lidx.cond");
        std::string body_lbl = next_label("lidx.body");
        std::string hit_lbl = next_label("lidx.hit");
        std::string step_lbl = next_label("lidx.step");
        std::string miss_lbl = next_label("lidx.miss");
        std::string end_lbl = next_label("lidx.end");

        emit("br label %" + cond_lbl);
        emit_label(cond_lbl);
        std::string ci = next_reg("lidx_ci");
        std::string cmp_len = next_reg("lidx_clen");
        emit(ci + " = load i64, ptr " + islot);
        emit(cmp_len + " = icmp slt i64 " + ci + ", " + len);
        emit("br i1 " + cmp_len + ", label %" + body_lbl + ", label %" + miss_lbl);

        emit_label(body_lbl);
        std::string raw = next_reg("lidx_raw");
        emit(raw + " = call i64 @np_list_get(ptr " + lptr + ", i64 " + ci + ")");
        std::string elem = unpack_from_i64(raw, elem_ty);
        std::string eq = emit_value_eq(target, elem, elem_ty);
        emit("br i1 " + eq + ", label %" + hit_lbl + ", label %" + step_lbl);

        emit_label(hit_lbl);
        emit("store i64 " + ci + ", ptr " + res_slot);
        emit("br label %" + end_lbl);

        emit_label(step_lbl);
        std::string ni = next_reg("lidx_ni");
        emit(ni + " = add i64 " + ci + ", 1");
        emit("store i64 " + ni + ", ptr " + islot);
        emit("br label %" + cond_lbl);

        emit_label(miss_lbl);
        std::string nf = next_reg("lidx_nf");
        emit(nf + " = call i64 @np_list_index_not_found()");
        emit("store i64 " + nf + ", ptr " + res_slot);
        emit("br label %" + end_lbl);

        emit_label(end_lbl);
        std::string out = next_reg("lidx_out");
        emit(out + " = load i64, ptr " + res_slot);
        return out;
    }

    if (b == "list_extend") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string dst = emit_expr(*mem.object);
        std::string src = emit_expr(*call.args[0]);
        emit("call void @np_list_extend(ptr " + dst + ", ptr " + src + ")");
        return "";
    }

    if (b == "list_len") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string lptr = emit_expr(*mem.object);
        std::string r = next_reg("llen");
        emit(r + " = call i64 @np_list_len(ptr " + lptr + ")");
        return r;
    }

    if (b == "dict_keys") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string dptr = emit_expr(*mem.object);
        std::string r = next_reg("dkeys");
        emit(r + " = call ptr @np_dict_keys(ptr " + dptr + ")");
        return r;
    }

    if (b == "dict_clear") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string dptr = emit_expr(*mem.object);
        emit("call void @np_dict_clear(ptr " + dptr + ")");
        return "";
    }

    if (b == "set_empty") {
        int kk = dict_key_kind(res_ty->elem);
        std::string r = next_reg("set");
        emit(r + " = call ptr @np_dict_new(i64 " + std::to_string(kk) + ")");
        return r;
    }

    if (b == "set_from_list") {
        std::string lptr = emit_expr(*call.args[0]);
        int kk = dict_key_kind(res_ty->elem);
        std::string sptr = next_reg("set");
        emit(sptr + " = call ptr @np_dict_new(i64 " + std::to_string(kk) + ")");
        std::string len = next_reg("slen");
        emit(len + " = call i64 @np_list_len(ptr " + lptr + ")");
        std::string islot = next_reg("si");
        emit(islot + " = alloca i64");
        emit("store i64 0, ptr " + islot);
        std::string cond_lbl = next_label("set.cond");
        std::string body_lbl = next_label("set.body");
        std::string end_lbl = next_label("set.end");
        emit("br label %" + cond_lbl);
        emit_label(cond_lbl);
        std::string iv = next_reg("siv");
        emit(iv + " = load i64, ptr " + islot);
        std::string cmp = next_reg("scmp");
        emit(cmp + " = icmp slt i64 " + iv + ", " + len);
        emit("br i1 " + cmp + ", label %" + body_lbl + ", label %" + end_lbl);
        emit_label(body_lbl);
        std::string el = next_reg("sel");
        emit(el + " = call i64 @np_list_get(ptr " + lptr + ", i64 " + iv + ")");
        emit("call void @np_dict_set(ptr " + sptr + ", i64 " + el + ", i64 1)");
        std::string nxt = next_reg("snxt");
        emit(nxt + " = add i64 " + iv + ", 1");
        emit("store i64 " + nxt + ", ptr " + islot);
        emit("br label %" + cond_lbl);
        emit_label(end_lbl);
        return sptr;
    }

    if (b == "set_copy") {
        std::string a = emit_expr(*call.args[0]);
        std::string r = next_reg("setcp");
        emit(r + " = call ptr @np_set_union(ptr " + a + ", ptr null)");
        return r;
    }

    if (b == "set_add") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string sptr = emit_expr(*mem.object);
        std::string v = emit_expr(*call.args[0]);
        std::string pv = pack_to_i64(v, call.args[0]->inferred_type);
        emit("call void @np_dict_set(ptr " + sptr + ", i64 " + pv + ", i64 1)");
        return "";
    }

    if (b == "set_remove") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string sptr = emit_expr(*mem.object);
        std::string v = emit_expr(*call.args[0]);
        std::string pv = pack_to_i64(v, call.args[0]->inferred_type);
        std::string ig = next_reg("srem");
        emit(ig + " = call i64 @np_dict_pop(ptr " + sptr + ", i64 " + pv + ")");
        return "";
    }

    if (b == "set_discard") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string sptr = emit_expr(*mem.object);
        std::string v = emit_expr(*call.args[0]);
        std::string pv = pack_to_i64(v, call.args[0]->inferred_type);
        emit("call void @np_dict_discard(ptr " + sptr + ", i64 " + pv + ")");
        return "";
    }

    if (b == "set_clear") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string sptr = emit_expr(*mem.object);
        emit("call void @np_dict_clear(ptr " + sptr + ")");
        return "";
    }

    if (b == "set_to_list") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string sptr = emit_expr(*mem.object);
        std::string r = next_reg("slist");
        emit(r + " = call ptr @np_dict_keys(ptr " + sptr + ")");
        return r;
    }

    if (b == "set_union" || b == "set_intersection" || b == "set_difference") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string a = emit_expr(*mem.object);
        std::string bptr = emit_expr(*call.args[0]);
        std::string r = next_reg("setop");
        emit(r + " = call ptr @np_" + b + "(ptr " + a + ", ptr " + bptr + ")");
        return r;
    }

    if (b == "dict_values") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string dptr = emit_expr(*mem.object);
        std::string r = next_reg("dvals");
        emit(r + " = call ptr @np_dict_values(ptr " + dptr + ")");
        return r;
    }

    if (b == "dict_pop") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string dptr = emit_expr(*mem.object);
        std::string kv = emit_expr(*call.args[0]);
        std::string pk = pack_to_i64(kv, call.args[0]->inferred_type);
        std::string raw = next_reg("dpop");
        emit(raw + " = call i64 @np_dict_pop(ptr " + dptr + ", i64 " + pk + ")");
        return unpack_from_i64(raw, res_ty);
    }

    if (b == "dict_update") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string dst = emit_expr(*mem.object);
        std::string src = emit_expr(*call.args[0]);
        emit("call void @np_dict_update(ptr " + dst + ", ptr " + src + ")");
        return "";
    }

    if (b == "dict_setdefault") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string dptr = emit_expr(*mem.object);
        std::string kv = emit_expr(*call.args[0]);
        std::string dv = emit_expr(*call.args[1]);
        std::string pk = pack_to_i64(kv, call.args[0]->inferred_type);
        std::string pd = pack_to_i64(dv, call.args[1]->inferred_type);
        std::string raw = next_reg("dsetdef");
        emit(raw + " = call i64 @np_dict_setdefault(ptr " + dptr + ", i64 " + pk + ", i64 " + pd + ")");
        return unpack_from_i64(raw, res_ty);
    }

    if (b == "dict_get") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string dptr = emit_expr(*mem.object);
        std::string kv = emit_expr(*call.args[0]);
        std::string dv = emit_expr(*call.args[1]);
        std::string pk = pack_to_i64(kv, call.args[0]->inferred_type);
        std::string pdef = pack_to_i64(dv, call.args[1]->inferred_type);
        std::string raw = next_reg("dgetdef");
        emit(raw + " = call i64 @np_dict_get_default(ptr " + dptr + ", i64 " + pk + ", i64 " + pdef + ")");
        return unpack_from_i64(raw, res_ty);
    }

    if (b == "dict_len") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string dptr = emit_expr(*mem.object);
        std::string r = next_reg("dlen");
        emit(r + " = call i64 @np_dict_len(ptr " + dptr + ")");
        return r;
    }

    if (b == "dict_items") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string dptr = emit_expr(*mem.object);
        std::string r = next_reg("ditems");
        emit(r + " = call ptr @np_dict_items(ptr " + dptr + ")");
        return r;
    }

    if (b == "list_reverse") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string lptr = emit_expr(*mem.object);
        emit("call void @np_list_reverse(ptr " + lptr + ")");
        return "0";
    }

    if (b == "list_clear") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string lptr = emit_expr(*mem.object);
        emit("call void @np_list_clear(ptr " + lptr + ")");
        return "0";
    }

    if (b == "list_copy") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string lptr = emit_expr(*mem.object);
        std::string r = next_reg("lcopy");
        emit(r + " = call ptr @np_list_copy(ptr " + lptr + ")");
        return r;
    }

    if (b == "list_extend") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string lptr = emit_expr(*mem.object);
        std::string other = emit_expr(*call.args[0]);
        emit("call void @np_list_extend(ptr " + lptr + ", ptr " + other + ")");
        return "0";
    }

    if (b == "map") {
        std::string clos = emit_expr(*call.args[0]);
        std::string lst = emit_expr(*call.args[1]);
        auto [fn_ptr, env_ptr] = emit_extract_closure(clos);
        TypePtr in_ty = call.args[1]->inferred_type->elem;
        TypePtr out_ty = res_ty->elem;
        std::string in_lty = llvm_type(in_ty);
        std::string out_lty = llvm_type(out_ty);

        std::string len = next_reg("mlen");
        emit(len + " = call i64 @np_list_len(ptr " + lst + ")");
        std::string out = next_reg("mout");
        emit(out + " = call ptr @np_list_new(i64 " + len + ")");

        std::string islot = next_reg("mi");
        emit(islot + " = alloca i64");
        emit("store i64 0, ptr " + islot);

        std::string cond_lbl = next_label("map.cond");
        std::string body_lbl = next_label("map.body");
        std::string end_lbl = next_label("map.end");
        emit("br label %" + cond_lbl);
        emit_label(cond_lbl);
        std::string ci = next_reg("mci");
        std::string cmp = next_reg("mcmp");
        emit(ci + " = load i64, ptr " + islot);
        emit(cmp + " = icmp slt i64 " + ci + ", " + len);
        emit("br i1 " + cmp + ", label %" + body_lbl + ", label %" + end_lbl);

        emit_label(body_lbl);
        std::string raw = next_reg("mraw");
        emit(raw + " = call i64 @np_list_get(ptr " + lst + ", i64 " + ci + ")");
        std::string ev = unpack_from_i64(raw, in_ty);
        std::string mv = next_reg("mval");
        emit(mv + " = call " + out_lty + " " + fn_ptr + "(ptr " + env_ptr + ", " + in_lty + " " + ev + ")");
        std::string pk = pack_to_i64(mv, out_ty);
        emit("call void @np_list_push(ptr " + out + ", i64 " + pk + ")");
        std::string nxt = next_reg("mnxt");
        emit(nxt + " = add i64 " + ci + ", 1");
        emit("store i64 " + nxt + ", ptr " + islot);
        emit("br label %" + cond_lbl);

        emit_label(end_lbl);
        return out;
    }

    if (b == "filter") {
        std::string clos = emit_expr(*call.args[0]);
        std::string lst = emit_expr(*call.args[1]);
        auto [fn_ptr, env_ptr] = emit_extract_closure(clos);
        TypePtr elem_ty = call.args[1]->inferred_type->elem;
        std::string elem_lty = llvm_type(elem_ty);

        std::string len = next_reg("flen");
        emit(len + " = call i64 @np_list_len(ptr " + lst + ")");
        std::string out = next_reg("fout");
        emit(out + " = call ptr @np_list_new(i64 4)");

        std::string islot = next_reg("fi");
        emit(islot + " = alloca i64");
        emit("store i64 0, ptr " + islot);

        std::string cond_lbl = next_label("flt.cond");
        std::string body_lbl = next_label("flt.body");
        std::string push_lbl = next_label("flt.push");
        std::string step_lbl = next_label("flt.step");
        std::string end_lbl = next_label("flt.end");
        emit("br label %" + cond_lbl);
        emit_label(cond_lbl);
        std::string ci = next_reg("fci");
        std::string cmp = next_reg("fcmp");
        emit(ci + " = load i64, ptr " + islot);
        emit(cmp + " = icmp slt i64 " + ci + ", " + len);
        emit("br i1 " + cmp + ", label %" + body_lbl + ", label %" + end_lbl);

        emit_label(body_lbl);
        std::string raw = next_reg("fraw");
        emit(raw + " = call i64 @np_list_get(ptr " + lst + ", i64 " + ci + ")");
        std::string ev = unpack_from_i64(raw, elem_ty);
        std::string keep = next_reg("fkeep");
        emit(keep + " = call i1 " + fn_ptr + "(ptr " + env_ptr + ", " + elem_lty + " " + ev + ")");
        emit("br i1 " + keep + ", label %" + push_lbl + ", label %" + step_lbl);

        emit_label(push_lbl);
        emit("call void @np_list_push(ptr " + out + ", i64 " + raw + ")");
        emit("br label %" + step_lbl);

        emit_label(step_lbl);
        std::string nxt = next_reg("fnxt");
        emit(nxt + " = add i64 " + ci + ", 1");
        emit("store i64 " + nxt + ", ptr " + islot);
        emit("br label %" + cond_lbl);

        emit_label(end_lbl);
        return out;
    }

    if (b == "sum") {
        std::string lst = emit_expr(*call.args[0]);
        bool is_flt = (res_ty->kind == TypeKind::Float);
        std::string lty = is_flt ? "double" : "i64";
        std::string acc = next_reg("sumacc");
        emit(acc + " = alloca " + lty);
        emit("store " + lty + " " + (is_flt ? "0.0" : "0") + ", ptr " + acc);
        std::string len = next_reg("slen");
        emit(len + " = call i64 @np_list_len(ptr " + lst + ")");
        std::string idx = next_reg("sidx");
        emit(idx + " = alloca i64");
        emit("store i64 0, ptr " + idx);
        std::string c_lbl = next_label("sum.c"), b_lbl = next_label("sum.b"), e_lbl = next_label("sum.e");
        emit("br label %" + c_lbl);
        emit_label(c_lbl);
        std::string ci = next_reg("sci"), cmp = next_reg("scmp");
        emit(ci + " = load i64, ptr " + idx);
        emit(cmp + " = icmp slt i64 " + ci + ", " + len);
        emit("br i1 " + cmp + ", label %" + b_lbl + ", label %" + e_lbl);
        emit_label(b_lbl);
        std::string raw = next_reg("sraw");
        emit(raw + " = call i64 @np_list_get(ptr " + lst + ", i64 " + ci + ")");
        std::string ev = unpack_from_i64(raw, res_ty);
        std::string cur = next_reg("scur"), nxtv = next_reg("snxtv");
        emit(cur + " = load " + lty + ", ptr " + acc);
        emit(nxtv + (is_flt ? " = fadd double " : " = add i64 ") + cur + ", " + ev);
        emit("store " + lty + " " + nxtv + ", ptr " + acc);
        std::string ni = next_reg("sni");
        emit(ni + " = add i64 " + ci + ", 1");
        emit("store i64 " + ni + ", ptr " + idx);
        emit("br label %" + c_lbl);
        emit_label(e_lbl);
        std::string out = next_reg("sumres");
        emit(out + " = load " + lty + ", ptr " + acc);
        return out;
    }

    if (b == "any" || b == "all") {
        bool is_any = (b == "any");
        std::string lst = emit_expr(*call.args[0]);
        std::string acc = next_reg("ba");
        emit(acc + " = alloca i1");
        emit("store i1 " + std::string(is_any ? "false" : "true") + ", ptr " + acc);
        std::string len = next_reg("blen");
        emit(len + " = call i64 @np_list_len(ptr " + lst + ")");
        std::string idx = next_reg("bidx");
        emit(idx + " = alloca i64");
        emit("store i64 0, ptr " + idx);
        std::string c_lbl = next_label("ba.c"), b_lbl = next_label("ba.b"), hit_lbl = next_label("ba.hit"), step_lbl = next_label("ba.step"), e_lbl = next_label("ba.e");
        emit("br label %" + c_lbl);
        emit_label(c_lbl);
        std::string ci = next_reg("bci"), cmp = next_reg("bcmp");
        emit(ci + " = load i64, ptr " + idx);
        emit(cmp + " = icmp slt i64 " + ci + ", " + len);
        emit("br i1 " + cmp + ", label %" + b_lbl + ", label %" + e_lbl);
        emit_label(b_lbl);
        std::string raw = next_reg("braw");
        emit(raw + " = call i64 @np_list_get(ptr " + lst + ", i64 " + ci + ")");
        std::string bv = next_reg("bbv");
        emit(bv + " = icmp ne i64 " + raw + ", 0");
        if (is_any) emit("br i1 " + bv + ", label %" + hit_lbl + ", label %" + step_lbl);
        else emit("br i1 " + bv + ", label %" + step_lbl + ", label %" + hit_lbl);
        emit_label(hit_lbl);
        emit("store i1 " + std::string(is_any ? "true" : "false") + ", ptr " + acc);
        emit("br label %" + e_lbl);
        emit_label(step_lbl);
        std::string ni = next_reg("bni");
        emit(ni + " = add i64 " + ci + ", 1");
        emit("store i64 " + ni + ", ptr " + idx);
        emit("br label %" + c_lbl);
        emit_label(e_lbl);
        std::string out = next_reg("bares");
        emit(out + " = load i1, ptr " + acc);
        return out;
    }

    if (b == "reversed") {
        std::string lst = emit_expr(*call.args[0]);
        std::string len = next_reg("rlen");
        emit(len + " = call i64 @np_list_len(ptr " + lst + ")");
        std::string out = next_reg("rout");
        emit(out + " = call ptr @np_list_new(i64 " + len + ")");
        std::string idx = next_reg("ridx");
        emit(idx + " = alloca i64");
        std::string init_i = next_reg("rinit");
        emit(init_i + " = sub i64 " + len + ", 1");
        emit("store i64 " + init_i + ", ptr " + idx);
        std::string c_lbl = next_label("rev.c"), b_lbl = next_label("rev.b"), e_lbl = next_label("rev.e");
        emit("br label %" + c_lbl);
        emit_label(c_lbl);
        std::string ci = next_reg("rci"), cmp = next_reg("rcmp");
        emit(ci + " = load i64, ptr " + idx);
        emit(cmp + " = icmp sge i64 " + ci + ", 0");
        emit("br i1 " + cmp + ", label %" + b_lbl + ", label %" + e_lbl);
        emit_label(b_lbl);
        std::string raw = next_reg("rraw");
        emit(raw + " = call i64 @np_list_get(ptr " + lst + ", i64 " + ci + ")");
        emit("call void @np_list_push(ptr " + out + ", i64 " + raw + ")");
        std::string ni = next_reg("rni");
        emit(ni + " = sub i64 " + ci + ", 1");
        emit("store i64 " + ni + ", ptr " + idx);
        emit("br label %" + c_lbl);
        emit_label(e_lbl);
        return out;
    }

    if (b == "enumerate") {
        std::string lst = emit_expr(*call.args[0]);
        std::string len = next_reg("elen");
        emit(len + " = call i64 @np_list_len(ptr " + lst + ")");
        std::string out = next_reg("eout");
        emit(out + " = call ptr @np_list_new(i64 " + len + ")");
        std::string idx = next_reg("eidx");
        emit(idx + " = alloca i64");
        emit("store i64 0, ptr " + idx);
        std::string c_lbl = next_label("en.c"), b_lbl = next_label("en.b"), e_lbl = next_label("en.e");
        emit("br label %" + c_lbl);
        emit_label(c_lbl);
        std::string ci = next_reg("eci"), cmp = next_reg("ecmp");
        emit(ci + " = load i64, ptr " + idx);
        emit(cmp + " = icmp slt i64 " + ci + ", " + len);
        emit("br i1 " + cmp + ", label %" + b_lbl + ", label %" + e_lbl);
        emit_label(b_lbl);
        std::string raw = next_reg("eraw");
        emit(raw + " = call i64 @np_list_get(ptr " + lst + ", i64 " + ci + ")");
        std::string tup = next_reg("etup");
        emit(tup + " = call ptr @np_alloc(i64 16)");
        emit("store i64 " + ci + ", ptr " + tup);
        std::string p1 = next_reg("ep1");
        emit(p1 + " = getelementptr inbounds i64, ptr " + tup + ", i64 1");
        emit("store i64 " + raw + ", ptr " + p1);
        std::string pk = next_reg("epk");
        emit(pk + " = ptrtoint ptr " + tup + " to i64");
        emit("call void @np_list_push(ptr " + out + ", i64 " + pk + ")");
        std::string ni = next_reg("eni");
        emit(ni + " = add i64 " + ci + ", 1");
        emit("store i64 " + ni + ", ptr " + idx);
        emit("br label %" + c_lbl);
        emit_label(e_lbl);
        return out;
    }

    if (b == "zip") {
        std::string l1 = emit_expr(*call.args[0]);
        std::string l2 = emit_expr(*call.args[1]);
        std::string n1 = next_reg("zn1"), n2 = next_reg("zn2"), cmpn = next_reg("zcmpn"), len = next_reg("zlen");
        emit(n1 + " = call i64 @np_list_len(ptr " + l1 + ")");
        emit(n2 + " = call i64 @np_list_len(ptr " + l2 + ")");
        emit(cmpn + " = icmp slt i64 " + n1 + ", " + n2);
        emit(len + " = select i1 " + cmpn + ", i64 " + n1 + ", i64 " + n2);
        std::string out = next_reg("zout");
        emit(out + " = call ptr @np_list_new(i64 " + len + ")");
        std::string idx = next_reg("zidx");
        emit(idx + " = alloca i64");
        emit("store i64 0, ptr " + idx);
        std::string c_lbl = next_label("zip.c"), b_lbl = next_label("zip.b"), e_lbl = next_label("zip.e");
        emit("br label %" + c_lbl);
        emit_label(c_lbl);
        std::string ci = next_reg("zci"), cmp = next_reg("zcmp");
        emit(ci + " = load i64, ptr " + idx);
        emit(cmp + " = icmp slt i64 " + ci + ", " + len);
        emit("br i1 " + cmp + ", label %" + b_lbl + ", label %" + e_lbl);
        emit_label(b_lbl);
        std::string r1 = next_reg("zr1"), r2 = next_reg("zr2");
        emit(r1 + " = call i64 @np_list_get(ptr " + l1 + ", i64 " + ci + ")");
        emit(r2 + " = call i64 @np_list_get(ptr " + l2 + ", i64 " + ci + ")");
        std::string tup = next_reg("ztup");
        emit(tup + " = call ptr @np_alloc(i64 16)");
        emit("store i64 " + r1 + ", ptr " + tup);
        std::string p1 = next_reg("zp1");
        emit(p1 + " = getelementptr inbounds i64, ptr " + tup + ", i64 1");
        emit("store i64 " + r2 + ", ptr " + p1);
        std::string pk = next_reg("zpk");
        emit(pk + " = ptrtoint ptr " + tup + " to i64");
        emit("call void @np_list_push(ptr " + out + ", i64 " + pk + ")");
        std::string ni = next_reg("zni");
        emit(ni + " = add i64 " + ci + ", 1");
        emit("store i64 " + ni + ", ptr " + idx);
        emit("br label %" + c_lbl);
        emit_label(e_lbl);
        return out;
    }

    if (b == "sort" || b == "list_sort") {
        bool is_method = (b == "list_sort");
        const Expr& list_expr = is_method ? *std::get<MemberExpr>(call.callee->node).object : *call.args[0];
        std::string src = emit_expr(list_expr);
        TypePtr elem_ty = list_expr.inferred_type->elem;
        std::string target = is_method ? src : next_reg("scpy");
        if (!is_method) {
            emit(target + " = call ptr @np_list_copy(ptr " + src + ")");
        }
        const Expr* key_arg = is_method
            ? (call.args.empty() ? nullptr : call.args[0].get())
            : (call.args.size() < 2 ? nullptr : call.args[1].get());
        if (!key_arg) {
            emit("call void @np_list_sort_default(ptr " + target + ", i64 " + std::to_string(dict_key_kind(elem_ty)) + ")");
        } else {
            std::string kclos = emit_expr(*key_arg);
            auto [kfn, kenv] = emit_extract_closure(kclos);
            TypePtr key_ty = key_arg->inferred_type->return_type;
            std::string elem_lty = llvm_type(elem_ty);
            std::string key_lty = llvm_type(key_ty);

            std::string len = next_reg("klen");
            emit(len + " = call i64 @np_list_len(ptr " + target + ")");
            std::string keys = next_reg("keys");
            emit(keys + " = call ptr @np_list_new(i64 " + len + ")");

            std::string islot = next_reg("ki");
            emit(islot + " = alloca i64");
            emit("store i64 0, ptr " + islot);

            std::string cond_lbl = next_label("srt.cond");
            std::string body_lbl = next_label("srt.body");
            std::string end_lbl = next_label("srt.end");
            emit("br label %" + cond_lbl);
            emit_label(cond_lbl);
            std::string ci = next_reg("kci");
            std::string cmp = next_reg("kcmp");
            emit(ci + " = load i64, ptr " + islot);
            emit(cmp + " = icmp slt i64 " + ci + ", " + len);
            emit("br i1 " + cmp + ", label %" + body_lbl + ", label %" + end_lbl);

            emit_label(body_lbl);
            std::string raw = next_reg("kraw");
            emit(raw + " = call i64 @np_list_get(ptr " + target + ", i64 " + ci + ")");
            std::string ev = unpack_from_i64(raw, elem_ty);
            std::string kv = next_reg("kval");
            emit(kv + " = call " + key_lty + " " + kfn + "(ptr " + kenv + ", " + elem_lty + " " + ev + ")");
            std::string pk = pack_to_i64(kv, key_ty);
            emit("call void @np_list_push(ptr " + keys + ", i64 " + pk + ")");
            std::string nxt = next_reg("knxt");
            emit(nxt + " = add i64 " + ci + ", 1");
            emit("store i64 " + nxt + ", ptr " + islot);
            emit("br label %" + cond_lbl);

            emit_label(end_lbl);
            emit("call void @np_list_sort_by_keys(ptr " + target + ", ptr " + keys + ", i64 " + std::to_string(dict_key_kind(key_ty)) + ")");
        }
        return is_method ? "0" : target;
    }

    if (b == "str_strip") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string s = emit_expr(*mem.object);
        std::string r = next_reg("sstrip");
        emit(r + " = call ptr @np_str_strip(ptr " + s + ")");
        return r;
    }

    if (b == "str_lstrip") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string s = emit_expr(*mem.object);
        std::string r = next_reg("slstrip");
        emit(r + " = call ptr @np_str_lstrip(ptr " + s + ")");
        return r;
    }

    if (b == "str_rstrip") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string s = emit_expr(*mem.object);
        std::string r = next_reg("srstrip");
        emit(r + " = call ptr @np_str_rstrip(ptr " + s + ")");
        return r;
    }

    if (b == "str_count") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string s = emit_expr(*mem.object);
        std::string sub = emit_expr(*call.args[0]);
        std::string r = next_reg("scnt");
        emit(r + " = call i64 @np_str_count(ptr " + s + ", ptr " + sub + ")");
        return r;
    }

    if (b == "str_isdigit") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string s = emit_expr(*mem.object);
        std::string r = next_reg("sdig");
        emit(r + " = call i1 @np_str_isdigit(ptr " + s + ")");
        return r;
    }

    if (b == "str_isalnum") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string s = emit_expr(*mem.object);
        std::string r = next_reg("salnum");
        emit(r + " = call i1 @np_str_isalnum(ptr " + s + ")");
        return r;
    }

    if (b == "str_isspace") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string s = emit_expr(*mem.object);
        std::string r = next_reg("sspace");
        emit(r + " = call i1 @np_str_isspace(ptr " + s + ")");
        return r;
    }

    if (b == "str_removeprefix") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string s = emit_expr(*mem.object);
        std::string pre = emit_expr(*call.args[0]);
        std::string r = next_reg("srempre");
        emit(r + " = call ptr @np_str_removeprefix(ptr " + s + ", ptr " + pre + ")");
        return r;
    }

    if (b == "str_removesuffix") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string s = emit_expr(*mem.object);
        std::string suf = emit_expr(*call.args[0]);
        std::string r = next_reg("sremsuf");
        emit(r + " = call ptr @np_str_removesuffix(ptr " + s + ", ptr " + suf + ")");
        return r;
    }

    if (b == "str_isalpha") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string s = emit_expr(*mem.object);
        std::string r = next_reg("salp");
        emit(r + " = call i1 @np_str_isalpha(ptr " + s + ")");
        return r;
    }

    if (b == "str_splitlines") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string s = emit_expr(*mem.object);
        std::string r = next_reg("slines");
        emit(r + " = call ptr @np_str_splitlines(ptr " + s + ")");
        return r;
    }

    if (b == "str_upper") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string s = emit_expr(*mem.object);
        std::string r = next_reg("supper");
        emit(r + " = call ptr @np_str_upper(ptr " + s + ")");
        return r;
    }

    if (b == "str_lower") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string s = emit_expr(*mem.object);
        std::string r = next_reg("slower");
        emit(r + " = call ptr @np_str_lower(ptr " + s + ")");
        return r;
    }

    if (b == "str_startswith") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string s = emit_expr(*mem.object);
        std::string p = emit_expr(*call.args[0]);
        std::string r = next_reg("ssw");
        emit(r + " = call i1 @np_str_startswith(ptr " + s + ", ptr " + p + ")");
        return r;
    }

    if (b == "str_endswith") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string s = emit_expr(*mem.object);
        std::string p = emit_expr(*call.args[0]);
        std::string r = next_reg("sew");
        emit(r + " = call i1 @np_str_endswith(ptr " + s + ", ptr " + p + ")");
        return r;
    }

    if (b == "str_find") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string s = emit_expr(*mem.object);
        std::string sub = emit_expr(*call.args[0]);
        std::string r = next_reg("sfind");
        emit(r + " = call i64 @np_str_find(ptr " + s + ", ptr " + sub + ")");
        return r;
    }

    if (b == "str_rfind") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string s = emit_expr(*mem.object);
        std::string sub = emit_expr(*call.args[0]);
        std::string r = next_reg("srfind");
        emit(r + " = call i64 @np_str_rfind(ptr " + s + ", ptr " + sub + ")");
        return r;
    }

    if (b == "str_replace") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string s = emit_expr(*mem.object);
        std::string old_s = emit_expr(*call.args[0]);
        std::string new_s = emit_expr(*call.args[1]);
        std::string r = next_reg("srep");
        emit(r + " = call ptr @np_str_replace(ptr " + s + ", ptr " + old_s + ", ptr " + new_s + ")");
        return r;
    }

    if (b == "str_split") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string s = emit_expr(*mem.object);
        std::string sep = call.args.empty() ? "null" : emit_expr(*call.args[0]);
        std::string r = next_reg("ssplit");
        emit(r + " = call ptr @np_str_split(ptr " + s + ", ptr " + sep + ")");
        return r;
    }

    if (b == "str_join") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string sep = emit_expr(*mem.object);
        std::string parts = emit_expr(*call.args[0]);
        std::string r = next_reg("sjoin");
        emit(r + " = call ptr @np_str_join(ptr " + sep + ", ptr " + parts + ")");
        return r;
    }

    if (b == "args") {
        std::string r = next_reg("args");
        emit(r + " = call ptr @np_args()");
        return r;
    }

    if (b == "input") {
        std::string prompt = call.args.empty() ? intern_string("") : emit_expr(*call.args[0]);
        std::string r = next_reg("inp");
        emit(r + " = call ptr @np_input(ptr " + prompt + ")");
        return r;
    }

    if (b == "read_file") {
        std::string path = emit_expr(*call.args[0]);
        std::string r = next_reg("rf");
        emit(r + " = call ptr @np_read_file(ptr " + path + ")");
        return r;
    }

    if (b == "write_file") {
        std::string path = emit_expr(*call.args[0]);
        std::string content = emit_expr(*call.args[1]);
        emit("call void @np_write_file(ptr " + path + ", ptr " + content + ")");
        return "0";
    }

    if (b == "file_exists") {
        std::string path = emit_expr(*call.args[0]);
        std::string r = next_reg("fex");
        emit(r + " = call i1 @np_file_exists(ptr " + path + ")");
        return r;
    }

    if (b == "exit") {
        std::string code = call.args.empty() ? "0" : emit_expr(*call.args[0]);
        emit("call void @np_exit(i64 " + code + ")");
        emit("unreachable");
        block_terminated_ = true;
        return "0";
    }

    if (b == "gc_collect") {
        std::string r = next_reg("gccol");
        emit(r + " = call i64 @np_gc_collect()");
        return r;
    }

    if (b == "gc_stats") {
        std::string objs = next_reg("gcobj");
        std::string bytes = next_reg("gcbyt");
        emit(objs + " = call i64 @np_gc_live_objects()");
        emit(bytes + " = call i64 @np_gc_live_bytes()");
        std::string tup = next_reg("gctup");
        emit(tup + " = call ptr @np_alloc(i64 16)");
        std::string p0 = next_reg("gcp0");
        std::string p1 = next_reg("gcp1");
        emit(p0 + " = getelementptr inbounds i64, ptr " + tup + ", i64 0");
        emit("store i64 " + objs + ", ptr " + p0);
        emit(p1 + " = getelementptr inbounds i64, ptr " + tup + ", i64 1");
        emit("store i64 " + bytes + ", ptr " + p1);
        return tup;
    }

    if (b == "null_ptr") {
        return "null";
    }

    if (b == "bytes_empty") {
        std::string r = next_reg("bempty");
        emit(r + " = call ptr @np_bytes_new(i64 0)");
        return r;
    }

    if (b == "bytes_alloc") {
        std::string n = emit_expr(*call.args[0]);
        std::string r = next_reg("balloc");
        emit(r + " = call ptr @np_bytes_new(i64 " + n + ")");
        return r;
    }

    if (b == "bytes_from_str") {
        std::string s = emit_expr(*call.args[0]);
        std::string r = next_reg("bstr");
        emit(r + " = call ptr @np_bytes_from_str(ptr " + s + ")");
        return r;
    }

    if (b == "bytes_copy") {
        std::string src = emit_expr(*call.args[0]);
        std::string r = next_reg("bcp");
        emit(r + " = call ptr @np_bytes_slice(ptr " + src + ", i64 0, i64 0, i64 0, i64 0, i64 1)");
        return r;
    }

    if (b == "bytes_from_list") {
        std::string xs = emit_expr(*call.args[0]);
        std::string r = next_reg("blst");
        emit(r + " = call ptr @np_bytes_from_list(ptr " + xs + ")");
        return r;
    }

    if (b == "bytes_from_hex") {
        std::string s = emit_expr(*call.args[0]);
        std::string r = next_reg("bhex");
        emit(r + " = call ptr @np_bytes_from_hex(ptr " + s + ")");
        return r;
    }

    if (b == "bytes_append" || b == "bytes_extend" || b == "bytes_to_str" ||
        b == "bytes_to_hex" || b == "bytes_ptr" || b == "bytes_len") {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string recv = emit_expr(*mem.object);
        if (b == "bytes_append") {
            std::string val = emit_expr(*call.args[0]);
            emit("call void @np_bytes_push(ptr " + recv + ", i64 " + val + ")");
            return "0";
        }
        if (b == "bytes_extend") {
            std::string other = emit_expr(*call.args[0]);
            emit("call void @np_bytes_extend(ptr " + recv + ", ptr " + other + ")");
            return "0";
        }
        if (b == "bytes_to_str") {
            std::string r = next_reg("btos");
            emit(r + " = call ptr @np_bytes_to_str(ptr " + recv + ")");
            return r;
        }
        if (b == "bytes_to_hex") {
            std::string r = next_reg("btoh");
            emit(r + " = call ptr @np_bytes_to_hex(ptr " + recv + ")");
            return r;
        }
        if (b == "bytes_ptr") {
            std::string r = next_reg("bptr");
            emit(r + " = call ptr @np_bytes_ptr(ptr " + recv + ")");
            return r;
        }
        std::string r = next_reg("blen");
        emit(r + " = call i64 @np_bytes_len(ptr " + recv + ")");
        return r;
    }

    if (b == "__fmt") {
        std::string val = emit_expr(*call.args[0]);
        std::string spec = emit_expr(*call.args[1]);
        TypePtr vty = call.args[0]->inferred_type;
        std::string r = next_reg("fmt");
        if (vty->kind == TypeKind::Int) {
            emit(r + " = call ptr @np_format_int(i64 " + val + ", ptr " + spec + ")");
        } else if (vty->kind == TypeKind::Float) {
            emit(r + " = call ptr @np_format_float(double " + val + ", ptr " + spec + ")");
        } else {
            std::string s = (vty->kind == TypeKind::Str) ? val : emit_to_string(val, vty);
            emit(r + " = call ptr @np_format_str(ptr " + s + ", ptr " + spec + ")");
        }
        return r;
    }
    if (b == "chr") {
        std::string code = emit_expr(*call.args[0]);
        std::string r = next_reg("chr");
        emit(r + " = call ptr @np_chr(i64 " + code + ")");
        return r;
    }

    if (b == "ord") {
        std::string s = emit_expr(*call.args[0]);
        std::string r = next_reg("ord");
        emit(r + " = call i64 @np_ord(ptr " + s + ")");
        return r;
    }

    return "0";
}

std::string CodeGen::emit_constructor(const CallExpr& call) {
    const TypedClass* tcls = class_map_.at(call.class_name);
    std::string stype = "%class." + tcls->name;

    // Portable LLVM sizeof(%class.T)
    std::string sz_ptr = next_reg("szp");
    std::string sz = next_reg("sz");
    std::string obj = next_reg("obj");
    emit(sz_ptr + " = getelementptr " + stype + ", ptr null, i32 1");
    emit(sz + " = ptrtoint ptr " + sz_ptr + " to i64");
    emit(obj + " = call ptr @np_alloc(i64 " + sz + ")");

    for (size_t i = 0; i < tcls->fields.size(); ++i) {
        std::string val;
        if (call.init_symbol.empty() && i < call.args.size()) {
            val = emit_expr(*call.args[i]);
        } else if (tcls->fields[i].default_value) {
            val = emit_expr(*tcls->fields[i].default_value);
        } else {
            val = llvm_zero(tcls->fields[i].type);
        }
        std::string fptr = next_reg("cfptr");
        emit(fptr + " = getelementptr inbounds " + stype + ", ptr " + obj +
             ", i32 0, i32 " + std::to_string(i));
        emit("store " + llvm_type(tcls->fields[i].type) + " " + val + ", ptr " + fptr);
    }

    if (!call.init_symbol.empty()) {
        std::ostringstream args_str;
        args_str << "ptr " << obj;
        for (const auto& a : call.args) {
            std::string av = emit_expr(*a);
            args_str << ", " << llvm_type(a->inferred_type) << " " << av;
        }
        emit("call void @" + call.init_symbol + "(" + args_str.str() + ")");
    }
    return obj;
}

std::string CodeGen::emit_call(const CallExpr& call, const TypePtr& res_ty, const SourceLoc& loc) {
    if (call.is_optional_chain && !opt_chain_recv_expr_) {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        bool is_void = (!res_ty || res_ty->kind == TypeKind::Void);
        std::string slot;
        if (!is_void) {
            slot = next_reg("occall");
            emit(slot + " = alloca ptr");
            emit("store ptr null, ptr " + slot);
        }
        std::string opt_ptr = emit_expr(*mem.object);
        std::string is_null = next_reg("occnull");
        emit(is_null + " = icmp eq ptr " + opt_ptr + ", null");
        std::string some_lbl = next_label("occall.some");
        std::string end_lbl = next_label("occall.end");
        emit("br i1 " + is_null + ", label %" + end_lbl + ", label %" + some_lbl);
        emit_label(some_lbl);
        TypePtr inner_obj_ty = mem.object->inferred_type->elem;
        std::string unboxed = emit_unbox_optional(opt_ptr, inner_obj_ty);

        opt_chain_recv_expr_ = mem.object.get();
        opt_chain_recv_val_ = unboxed;
        TypePtr raw_res_ty = (is_void || call.opt_chain_already_optional) ? res_ty : res_ty->elem;
        std::string raw_val = emit_call(call, raw_res_ty, loc);
        opt_chain_recv_expr_ = nullptr;
        opt_chain_recv_val_.clear();

        if (!is_void) {
            std::string boxed = call.opt_chain_already_optional ? raw_val : emit_box_optional(raw_val, raw_res_ty);
            emit("store ptr " + boxed + ", ptr " + slot);
        }
        emit("br label %" + end_lbl);
        emit_label(end_lbl);
        if (is_void) return "0";
        std::string res = next_reg("occallv");
        emit(res + " = load ptr, ptr " + slot);
        return res;
    }
    if (call.is_builtin) {
        return emit_builtin(call, res_ty, loc);
    }
    if (call.is_constructor) {
        return emit_constructor(call);
    }
    if (call.is_struct_constructor) {
        const TypedStruct* ts = struct_map_.at(call.struct_name);
        std::string obj = next_reg("st");
        emit(obj + " = call ptr @np_alloc(i64 " + std::to_string(ts->byte_size) + ")");
        for (size_t i = 0; i < ts->fields.size(); ++i) {
            const auto& sf = ts->fields[i];
            if (i < call.args.size() && call.args[i]) {
                std::string av = emit_expr(*call.args[i]);
                std::string fptr = next_reg("sfp");
                emit(fptr + " = getelementptr inbounds %struct." + ts->name + ", ptr " + obj +
                     ", i32 0, i32 " + std::to_string(i));
                emit_struct_field_store(fptr, sf, av, call.args[i]->inferred_type);
            } else if (sf.default_value) {
                std::string dv = emit_expr(*sf.default_value);
                std::string fptr = next_reg("sfp");
                emit(fptr + " = getelementptr inbounds %struct." + ts->name + ", ptr " + obj +
                     ", i32 0, i32 " + std::to_string(i));
                emit_struct_field_store(fptr, sf, dv, sf.default_value->inferred_type);
            }
        }
        return obj;
    }
    if (call.is_struct_from_ptr) {
        const TypedStruct* ts = struct_map_.at(call.struct_name);
        std::string src = emit_expr(*call.args[0]);
        std::string dst = next_reg("sfp");
        emit(dst + " = call ptr @np_alloc(i64 " + std::to_string(ts->byte_size) + ")");
        emit("call void @np_checked_memcpy(ptr " + dst + ", ptr " + src + ", i64 " +
             std::to_string(ts->byte_size) + ")");
        return dst;
    }
    if (call.is_enum_constructor) {
        int64_t bytes = static_cast<int64_t>(1 + call.args.size()) * 8;
        std::string eptr = next_reg("enum");
        emit(eptr + " = call ptr @np_alloc(i64 " + std::to_string(bytes) + ")");
        emit("store i64 " + std::to_string(call.enum_tag) + ", ptr " + eptr);
        for (size_t i = 0; i < call.args.size(); ++i) {
            std::string av = emit_expr(*call.args[i]);
            std::string pk = pack_to_i64(av, call.args[i]->inferred_type);
            std::string ep = next_reg("efp");
            emit(ep + " = getelementptr inbounds i64, ptr " + eptr + ", i64 " + std::to_string(i + 1));
            emit("store i64 " + pk + ", ptr " + ep);
        }
        return eptr;
    }
    if (call.is_indirect_call) {
        std::string cptr = emit_expr(*call.callee);
        auto [fn_ptr, env_ptr] = emit_extract_closure(cptr);
        std::ostringstream args_str;
        args_str << "ptr " << env_ptr;
        for (const auto& a : call.args) {
            std::string av = emit_expr(*a);
            args_str << ", " << llvm_type(a->inferred_type) << " " << av;
        }
        std::string rty = llvm_type(res_ty);
        if (rty == "void") {
            emit("call void " + fn_ptr + "(" + args_str.str() + ")");
            return "0";
        }
        std::string r = next_reg("icall");
        emit(r + " = call " + rty + " " + fn_ptr + "(" + args_str.str() + ")");
        return r;
    }
    if (call.is_extern_call) {
        const TypedExternFunc& ext = prog_->extern_map.at(call.extern_key);
        auto c_emit = [&](const std::string& line) { emit(line); };
        auto c_reg = [&](const std::string& hint) { return next_reg(hint); };
        bool sret = ffi_needs_sret(ext.ffi_return_type);
        std::string sret_buf;
        std::ostringstream args_str;
        if (sret) {
            const TypedStruct* rts = struct_map_.at(ext.ffi_return_type.struct_key);
            sret_buf = next_reg("esret");
            emit(sret_buf + " = call ptr @np_alloc(i64 " + std::to_string(rts->byte_size) + ")");
            args_str << "ptr sret(%struct." << rts->name << ") " << sret_buf;
        }
        for (size_t i = 0; i < call.args.size(); ++i) {
            if (sret || i > 0) args_str << ", ";
            std::string av = emit_expr(*call.args[i]);
            const FfiTypeSpec& ps = ext.ffi_param_types[i];
            if (ps.kind == FfiType::Struct) {
                const TypedStruct* pts = struct_map_.at(ps.struct_key);
                std::string reg_ty = ffi_struct_reg_type(pts->byte_size);
                if (!reg_ty.empty()) {
                    std::string lv = next_reg("esreg");
                    emit(lv + " = load " + reg_ty + ", ptr " + av);
                    args_str << reg_ty << " " << lv;
                } else {
                    std::string cp = next_reg("escp");
                    emit(cp + " = call ptr @np_alloc(i64 " + std::to_string(pts->byte_size) + ")");
                    emit("call void @llvm.memcpy.p0.p0.i64(ptr " + cp + ", ptr " + av +
                         ", i64 " + std::to_string(pts->byte_size) + ", i1 false)");
                    args_str << "ptr " << cp;
                }
            } else {
                std::string mv = marshal_to_ffi(av, ps.kind, c_emit, c_reg);
                args_str << ffi_llvm_type(ps.kind) << " " << mv;
            }
        }
        std::string cc_pref = (ext.link_mode == ExternLinkMode::Dynamic) ? "" : ffi_cc_prefix(ext.cc);
        std::string ffi_rty = ffi_ret_llvm_type(ext.ffi_return_type);
        if (sret) {
            emit("call " + cc_pref + "void @" + ext.thunk_symbol + "(" + args_str.str() + ")");
            return sret_buf;
        }
        if (ffi_rty == "void") {
            emit("call " + cc_pref + "void @" + ext.thunk_symbol + "(" + args_str.str() + ")");
            return "0";
        }
        if (ext.ffi_return_type.kind == FfiType::Struct) {
            const TypedStruct* rts = struct_map_.at(ext.ffi_return_type.struct_key);
            std::string raw = next_reg("extc");
            emit(raw + " = call " + cc_pref + ffi_rty + " @" + ext.thunk_symbol + "(" + args_str.str() + ")");
            std::string rbuf = next_reg("esrbuf");
            emit(rbuf + " = call ptr @np_alloc(i64 " + std::to_string(rts->byte_size) + ")");
            emit("store " + ffi_rty + " " + raw + ", ptr " + rbuf);
            return rbuf;
        }
        std::string raw = next_reg("extc");
        emit(raw + " = call " + cc_pref + ffi_rty + " @" + ext.thunk_symbol + "(" + args_str.str() + ")");
        return marshal_from_ffi(raw, ext.ffi_return_type.kind, c_emit, c_reg);
    }

    std::vector<std::pair<std::string, std::string>> lowered_args;
    if (call.is_method_call) {
        const auto& mem = std::get<MemberExpr>(call.callee->node);
        std::string recv = emit_expr(*mem.object);
        lowered_args.push_back({"ptr", recv});
    }
    for (const auto& a : call.args) {
        std::string av = emit_expr(*a);
        lowered_args.push_back({llvm_type(a->inferred_type), av});
    }

    std::ostringstream args_str;
    for (size_t i = 0; i < lowered_args.size(); ++i) {
        if (i > 0) args_str << ", ";
        args_str << lowered_args[i].first << " " << lowered_args[i].second;
    }

    std::string rty = llvm_type(res_ty);
    if (rty == "void") {
        emit("call void @" + call.resolved_callee_symbol + "(" + args_str.str() + ")");
        return "0";
    }
    std::string r = next_reg("call");
    emit(r + " = call " + rty + " @" + call.resolved_callee_symbol + "(" + args_str.str() + ")");
    return r;
}


} // namespace newpy
