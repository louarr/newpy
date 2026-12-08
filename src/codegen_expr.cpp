#include "codegen.hpp"
#include "toolchain.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iomanip>

namespace newpy {

std::string CodeGen::emit_expr(const Expr& expr) {
    if (opt_chain_recv_expr_ && &expr == opt_chain_recv_expr_) {
        return opt_chain_recv_val_;
    }
    TypePtr raw_ty = expr.wrap_as_optional ? expr.inner_type_before_wrap : expr.inferred_type;
    std::string val = emit_expr_inner(expr, raw_ty);
    if (expr.wrap_as_optional) {
        return emit_box_optional(val, expr.inner_type_before_wrap);
    }
    return val;
}

std::string CodeGen::emit_expr_inner(const Expr& expr, const TypePtr& val_ty) {
    return std::visit([&](const auto& n) -> std::string {
        using T = std::decay_t<decltype(n)>;

        if constexpr (std::is_same_v<T, IntLitExpr>) {
            return std::to_string(n.value);
        } else if constexpr (std::is_same_v<T, FloatLitExpr>) {
            return format_double(n.value);
        } else if constexpr (std::is_same_v<T, BoolLitExpr>) {
            return n.value ? "true" : "false";
        } else if constexpr (std::is_same_v<T, StringLitExpr>) {
            return intern_string(n.value);
        } else if constexpr (std::is_same_v<T, BytesLitExpr>) {
            std::string raw_g = intern_string(n.value);
            std::string r = next_reg("bytes");
            emit(r + " = call ptr @np_bytes_from_raw(ptr " + raw_g + ", i64 " + std::to_string(n.value.size()) + ")");
            return r;
        } else if constexpr (std::is_same_v<T, NoneLitExpr>) {
            return "null";
        } else if constexpr (std::is_same_v<T, LambdaExpr>) {
            std::string env_ptr = "null";
            if (!n.captures.empty()) {
                int64_t bytes = static_cast<int64_t>(n.captures.size()) * 8;
                env_ptr = next_reg("env");
                emit(env_ptr + " = call ptr @np_alloc(i64 " + std::to_string(bytes) + ")");
                for (size_t i = 0; i < n.captures.size(); ++i) {
                    const CaptureInfo& ci = n.captures[i];
                    const std::string& src_name = ci.outer_local_name.empty() ? ci.name : ci.outer_local_name;
                    std::string ptr = var_ptr(src_name);
                    std::string val;
                    if (ci.unwrap_optional) {
                        std::string opt_p = next_reg("cap_opt");
                        emit(opt_p + " = load ptr, ptr " + ptr);
                        val = emit_unbox_optional(opt_p, ci.type);
                    } else {
                        val = next_reg("cap_v");
                        emit(val + " = load " + llvm_type(ci.type) + ", ptr " + ptr);
                    }
                    std::string pk = pack_to_i64(val, ci.type);
                    std::string ep = next_reg("cap_ep");
                    emit(ep + " = getelementptr inbounds i64, ptr " + env_ptr + ", i64 " + std::to_string(i));
                    emit("store i64 " + pk + ", ptr " + ep);
                }
            }
            return emit_box_closure(n.resolved_symbol, env_ptr);
        } else if constexpr (std::is_same_v<T, VarExpr>) {
            if (n.is_func_value) {
                return emit_box_closure(n.resolved_func_symbol, "null");
            }
            std::string ptr = !n.resolved_global_symbol.empty()
                ? n.resolved_global_symbol
                : var_ptr(!n.resolved_local_name.empty() ? n.resolved_local_name : n.name);
            if (n.unwrap_optional) {
                std::string opt_ptr = next_reg("optp");
                emit(opt_ptr + " = load ptr, ptr " + ptr);
                return emit_unbox_optional(opt_ptr, val_ty);
            }
            std::string r = next_reg("v");
            emit(r + " = load " + llvm_type(val_ty) + ", ptr " + ptr);
            return r;
        } else if constexpr (std::is_same_v<T, ListLitExpr>) {
            size_t cap = n.elements.size() < 4 ? 4 : n.elements.size();
            std::string lptr = next_reg("list");
            emit(lptr + " = call ptr @np_list_new(i64 " + std::to_string(cap) + ")");
            for (const auto& el : n.elements) {
                std::string ev = emit_expr(*el);
                std::string packed = pack_to_i64(ev, el->inferred_type);
                emit("call void @np_list_push(ptr " + lptr + ", i64 " + packed + ")");
            }
            return lptr;
        } else if constexpr (std::is_same_v<T, TupleLitExpr>) {
            int64_t bytes = static_cast<int64_t>(n.elements.size()) * 8;
            std::string tptr = next_reg("tup");
            emit(tptr + " = call ptr @np_alloc(i64 " + std::to_string(bytes) + ")");
            for (size_t i = 0; i < n.elements.size(); ++i) {
                std::string ev = emit_expr(*n.elements[i]);
                std::string pk = pack_to_i64(ev, n.elements[i]->inferred_type);
                std::string ep = next_reg("tup_p");
                emit(ep + " = getelementptr inbounds i64, ptr " + tptr + ", i64 " + std::to_string(i));
                emit("store i64 " + pk + ", ptr " + ep);
            }
            return tptr;
        } else if constexpr (std::is_same_v<T, DictLitExpr>) {
            int kk = dict_key_kind(val_ty->key_type);
            std::string dptr = next_reg("dict");
            emit(dptr + " = call ptr @np_dict_new(i64 " + std::to_string(kk) + ")");
            for (const auto& [k, v] : n.entries) {
                std::string kv = emit_expr(*k);
                std::string vv = emit_expr(*v);
                std::string pk = pack_to_i64(kv, k->inferred_type);
                std::string pv = pack_to_i64(vv, v->inferred_type);
                emit("call void @np_dict_set(ptr " + dptr + ", i64 " + pk + ", i64 " + pv + ")");
            }
            return dptr;
        } else if constexpr (std::is_same_v<T, ListCompExpr> || std::is_same_v<T, DictCompExpr>) {
            std::string out;
            if constexpr (std::is_same_v<T, ListCompExpr>) {
                out = next_reg("lcomp");
                emit(out + " = call ptr @np_list_new(i64 4)");
            } else {
                int kk = dict_key_kind(val_ty->key_type);
                out = next_reg("dcomp");
                emit(out + " = call ptr @np_dict_new(i64 " + std::to_string(kk) + ")");
            }

            std::vector<std::string> var_slots;
            var_slots.reserve(n.var_names.size());
            for (size_t j = 0; j < n.var_names.size(); ++j) {
                TypePtr vt = (n.var_names.size() == 1) ? n.var_type : n.var_types[j];
                std::string slot = next_reg("cvar");
                emit(slot + " = alloca " + llvm_type(vt));
                var_slots.push_back(slot);
                local_ptrs_[n.resolved_var_locals[j]] = slot;
                local_types_[n.resolved_var_locals[j]] = vt;
            }

            auto emit_comp_body = [&](const std::string& step_lbl) {
                if (n.filter_cond) {
                    std::string keep = emit_expr(*n.filter_cond);
                    std::string add_lbl = next_label("comp.add");
                    emit("br i1 " + keep + ", label %" + add_lbl + ", label %" + step_lbl);
                    emit_label(add_lbl);
                }
                if constexpr (std::is_same_v<T, ListCompExpr>) {
                    std::string ev = emit_expr(*n.elem_expr);
                    std::string pk = pack_to_i64(ev, n.elem_expr->inferred_type);
                    emit("call void @np_list_push(ptr " + out + ", i64 " + pk + ")");
                } else {
                    std::string kv = emit_expr(*n.key_expr);
                    std::string vv = emit_expr(*n.val_expr);
                    std::string pk = pack_to_i64(kv, n.key_expr->inferred_type);
                    std::string pv = pack_to_i64(vv, n.val_expr->inferred_type);
                    emit("call void @np_dict_set(ptr " + out + ", i64 " + pk + ", i64 " + pv + ")");
                }
                emit("br label %" + step_lbl);
            };

            if (n.is_range_loop) {
                const auto& call = std::get<CallExpr>(n.iterable->node);
                std::string start_v = "0";
                std::string stop_v;
                std::string step_v = "1";
                if (call.args.size() == 1) {
                    stop_v = emit_expr(*call.args[0]);
                } else if (call.args.size() == 2) {
                    start_v = emit_expr(*call.args[0]);
                    stop_v = emit_expr(*call.args[1]);
                } else {
                    start_v = emit_expr(*call.args[0]);
                    stop_v = emit_expr(*call.args[1]);
                    step_v = emit_expr(*call.args[2]);
                }

                emit("store i64 " + start_v + ", ptr " + var_slots[0]);
                std::string cond_lbl = next_label("comp.cond");
                std::string body_lbl = next_label("comp.body");
                std::string step_lbl = next_label("comp.step");
                std::string end_lbl = next_label("comp.end");

                emit("br label %" + cond_lbl);
                emit_label(cond_lbl);
                std::string cur = next_reg("ci");
                emit(cur + " = load i64, ptr " + var_slots[0]);
                std::string pos_step = next_reg("cspos");
                std::string neg_step = next_reg("csneg");
                std::string cmp_lt = next_reg("cclt");
                std::string cmp_gt = next_reg("ccgt");
                std::string ok_pos = next_reg("cokp");
                std::string ok_neg = next_reg("cokn");
                std::string keep_going = next_reg("ckeep");
                emit(pos_step + " = icmp sgt i64 " + step_v + ", 0");
                emit(neg_step + " = icmp slt i64 " + step_v + ", 0");
                emit(cmp_lt + " = icmp slt i64 " + cur + ", " + stop_v);
                emit(cmp_gt + " = icmp sgt i64 " + cur + ", " + stop_v);
                emit(ok_pos + " = and i1 " + pos_step + ", " + cmp_lt);
                emit(ok_neg + " = and i1 " + neg_step + ", " + cmp_gt);
                emit(keep_going + " = or i1 " + ok_pos + ", " + ok_neg);
                emit("br i1 " + keep_going + ", label %" + body_lbl + ", label %" + end_lbl);

                emit_label(body_lbl);
                emit_comp_body(step_lbl);

                emit_label(step_lbl);
                std::string cur2 = next_reg("ci2");
                std::string nxt = next_reg("cinxt");
                emit(cur2 + " = load i64, ptr " + var_slots[0]);
                emit(nxt + " = add i64 " + cur2 + ", " + step_v);
                emit("store i64 " + nxt + ", ptr " + var_slots[0]);
                emit("br label %" + cond_lbl);

                emit_label(end_lbl);
            } else {
                std::string seq_ptr = emit_expr(*n.iterable);
                TypePtr iter_ty = n.iterable->inferred_type;
                bool is_str = (iter_ty->kind == TypeKind::Str);
                bool is_bytes = (iter_ty->kind == TypeKind::Bytes);
                if (iter_ty->kind == TypeKind::Set) {
                    std::string klist = next_reg("skeys");
                    emit(klist + " = call ptr @np_dict_keys(ptr " + seq_ptr + ")");
                    seq_ptr = klist;
                } else if (iter_ty->kind == TypeKind::Dict) {
                    std::string klist = next_reg("cdkeys");
                    emit(klist + " = call ptr @np_dict_keys(ptr " + seq_ptr + ")");
                    seq_ptr = klist;
                }

                std::string idx_slot = next_reg("cidx");
                emit(idx_slot + " = alloca i64");
                emit("store i64 0, ptr " + idx_slot);

                std::string len_val = next_reg("clen");
                if (is_str) {
                    emit(len_val + " = call i64 @np_str_len(ptr " + seq_ptr + ")");
                } else if (is_bytes) {
                    emit(len_val + " = call i64 @np_bytes_len(ptr " + seq_ptr + ")");
                } else {
                    emit(len_val + " = call i64 @np_list_len(ptr " + seq_ptr + ")");
                }

                std::string cond_lbl = next_label("comp.cond");
                std::string body_lbl = next_label("comp.body");
                std::string step_lbl = next_label("comp.step");
                std::string end_lbl = next_label("comp.end");

                emit("br label %" + cond_lbl);
                emit_label(cond_lbl);
                std::string cur_idx = next_reg("cix");
                std::string cmp = next_reg("ccmp");
                emit(cur_idx + " = load i64, ptr " + idx_slot);
                emit(cmp + " = icmp slt i64 " + cur_idx + ", " + len_val);
                emit("br i1 " + cmp + ", label %" + body_lbl + ", label %" + end_lbl);

                emit_label(body_lbl);
                if (is_str) {
                    std::string ch = next_reg("cch");
                    emit(ch + " = call ptr @np_str_index(ptr " + seq_ptr + ", i64 " + cur_idx + ")");
                    emit("store ptr " + ch + ", ptr " + var_slots[0]);
                } else if (is_bytes) {
                    std::string bval = next_reg("cbv");
                    emit(bval + " = call i64 @np_bytes_get(ptr " + seq_ptr + ", i64 " + cur_idx + ")");
                    emit("store i64 " + bval + ", ptr " + var_slots[0]);
                } else {
                    std::string raw = next_reg("celraw");
                    emit(raw + " = call i64 @np_list_get(ptr " + seq_ptr + ", i64 " + cur_idx + ")");
                    std::string val = unpack_from_i64(raw, n.var_type);
                    if (n.var_names.size() == 1) {
                        emit("store " + llvm_type(n.var_type) + " " + val + ", ptr " + var_slots[0]);
                    } else {
                        for (size_t j = 0; j < n.var_names.size(); ++j) {
                            std::string ep = next_reg("ctup_p");
                            std::string er = next_reg("ctup_r");
                            emit(ep + " = getelementptr inbounds i64, ptr " + val + ", i64 " + std::to_string(j));
                            emit(er + " = load i64, ptr " + ep);
                            std::string ev = unpack_from_i64(er, n.var_types[j]);
                            emit("store " + llvm_type(n.var_types[j]) + " " + ev + ", ptr " + var_slots[j]);
                        }
                    }
                }

                emit_comp_body(step_lbl);

                emit_label(step_lbl);
                std::string idx2 = next_reg("cidx2");
                std::string nxt = next_reg("cidxn");
                emit(idx2 + " = load i64, ptr " + idx_slot);
                emit(nxt + " = add i64 " + idx2 + ", 1");
                emit("store i64 " + nxt + ", ptr " + idx_slot);
                emit("br label %" + cond_lbl);

                emit_label(end_lbl);
            }

            for (const auto& loc : n.resolved_var_locals) {
                local_ptrs_.erase(loc);
                local_types_.erase(loc);
            }
            return out;
        } else if constexpr (std::is_same_v<T, FStringExpr>) {
            std::string acc = intern_string("");
            bool first = true;
            for (const auto& part : n.parts) {
                std::string pv = emit_expr(*part);
                std::string ps = emit_to_string(pv, part->inferred_type);
                if (first) {
                    acc = ps;
                    first = false;
                } else {
                    std::string joined = next_reg("fcat");
                    emit(joined + " = call ptr @np_str_concat(ptr " + acc + ", ptr " + ps + ")");
                    acc = joined;
                }
            }
            return acc;
        } else if constexpr (std::is_same_v<T, UnaryExpr>) {
            std::string opv = emit_expr(*n.operand);
            if (n.op == UnaryOp::Pos) return opv;
            if (n.op == UnaryOp::Not) {
                std::string r = next_reg("not");
                emit(r + " = xor i1 " + opv + ", true");
                return r;
            }
            if (n.op == UnaryOp::BitNot) {
                std::string r = next_reg("bnot");
                emit(r + " = xor i64 " + opv + ", -1");
                return r;
            }
            // Neg
            if (!n.dunder_symbol.empty()) {
                std::string r = next_reg("dneg");
                emit(r + " = call " + llvm_type(val_ty) + " @" + n.dunder_symbol + "(" +
                     llvm_type(n.operand->inferred_type) + " " + opv + ")");
                return r;
            }
            std::string r = next_reg("neg");
            if (val_ty->kind == TypeKind::Float) {
                emit(r + " = fneg double " + opv);
            } else {
                emit(r + " = sub i64 0, " + opv);
            }
            return r;
        } else if constexpr (std::is_same_v<T, BinaryExpr>) {
            return emit_binary(n, val_ty);
        } else if constexpr (std::is_same_v<T, TernaryExpr>) {
            std::string lty = llvm_type(val_ty);
            std::string slot = next_reg("tern");
            emit(slot + " = alloca " + lty);
            std::string c = emit_expr(*n.cond);
            std::string t_lbl = next_label("tern.then");
            std::string e_lbl = next_label("tern.else");
            std::string end_lbl = next_label("tern.end");
            emit("br i1 " + c + ", label %" + t_lbl + ", label %" + e_lbl);

            emit_label(t_lbl);
            std::string tv = emit_expr(*n.then_expr);
            emit("store " + lty + " " + tv + ", ptr " + slot);
            emit("br label %" + end_lbl);

            emit_label(e_lbl);
            std::string ev = emit_expr(*n.else_expr);
            emit("store " + lty + " " + ev + ", ptr " + slot);
            emit("br label %" + end_lbl);

            emit_label(end_lbl);
            std::string res = next_reg("ternv");
            emit(res + " = load " + lty + ", ptr " + slot);
            return res;
        } else if constexpr (std::is_same_v<T, MatchExpr>) {
            std::string lty = llvm_type(val_ty);
            std::string slot = next_reg("mexpr");
            emit(slot + " = alloca " + lty);
            TypePtr subj_ty = n.subject->inferred_type;
            std::string subj_val = emit_expr(*n.subject);
            std::string end_lbl = next_label("mexpr.end");

            auto store_binding = [&](const std::string& bname, const std::string& val, const TypePtr& bty) {
                if (bname.empty()) return;
                std::string ptr = (bname[0] == '@') ? bname : var_ptr(bname);
                emit("store " + llvm_type(bty) + " " + val + ", ptr " + ptr);
            };

            auto emit_pat_cmp = [&](const MatchPattern& p, const std::string& vtm, const std::string& cmp) {
                if (p.kind == PatternKind::IntLit) {
                    emit(cmp + " = icmp eq i64 " + vtm + ", " + std::to_string(p.int_val));
                } else if (p.kind == PatternKind::IntRange) {
                    std::string rlo = next_reg("mrlo");
                    std::string rhi = next_reg("mrhi");
                    emit(rlo + " = icmp sge i64 " + vtm + ", " + std::to_string(p.int_val));
                    emit(rhi + " = icmp " + std::string(p.range_inclusive ? "sle" : "slt") + " i64 " + vtm + ", " + std::to_string(p.range_end));
                    emit(cmp + " = and i1 " + rlo + ", " + rhi);
                } else if (p.kind == PatternKind::BoolLit) {
                    emit(cmp + " = icmp eq i1 " + vtm + ", " + (p.bool_val ? "true" : "false"));
                } else if (p.kind == PatternKind::StrLit) {
                    emit(cmp + " = call i1 @np_str_eq(ptr " + vtm + ", ptr " + intern_string(p.str_val) + ")");
                } else if (p.kind == PatternKind::EnumVariant) {
                    std::string tag = next_reg("mtag");
                    emit(tag + " = load i64, ptr " + vtm);
                    emit(cmp + " = icmp eq i64 " + tag + ", " + std::to_string(p.resolved_tag));
                } else {
                    emit(cmp + " = icmp eq i1 true, false");
                }
            };

            for (size_t i = 0; i < n.arms.size(); ++i) {
                const auto& arm = n.arms[i];
                const auto& pat = arm.pattern;
                bool is_last = (i + 1 == n.arms.size());
                std::string arm_lbl = next_label("mexpr.arm");
                std::string next_lbl = is_last ? end_lbl : next_label("mexpr.next");

                if (!arm.alt_patterns.empty()) {
                    std::vector<const MatchPattern*> pats;
                    pats.push_back(&pat);
                    for (const auto& ap : arm.alt_patterns) pats.push_back(&ap);
                    for (size_t pi = 0; pi < pats.size(); ++pi) {
                        const MatchPattern& ap = *pats[pi];
                        bool last_p = (pi + 1 == pats.size());
                        std::string fail_lbl = last_p ? next_lbl : next_label("mexpr.or");
                        if (ap.kind == PatternKind::Wildcard) {
                            emit("br label %" + arm_lbl);
                            if (!last_p) emit_label(fail_lbl);
                            continue;
                        }
                        if (ap.kind == PatternKind::NoneLit) {
                            std::string cmp = next_reg("mnone");
                            emit(cmp + " = icmp eq ptr " + subj_val + ", null");
                            emit("br i1 " + cmp + ", label %" + arm_lbl + ", label %" + fail_lbl);
                            if (!last_p) emit_label(fail_lbl);
                            continue;
                        }
                        std::string vtm = subj_val;
                        if (subj_ty->kind == TypeKind::Optional) {
                            std::string nn_lbl = next_label("mopt.nn");
                            std::string nn = next_reg("moptnn");
                            emit(nn + " = icmp ne ptr " + subj_val + ", null");
                            emit("br i1 " + nn + ", label %" + nn_lbl + ", label %" + fail_lbl);
                            emit_label(nn_lbl);
                            vtm = emit_unbox_optional(subj_val, subj_ty->elem);
                        }
                        std::string cmp = next_reg("mor");
                        emit_pat_cmp(ap, vtm, cmp);
                        emit("br i1 " + cmp + ", label %" + arm_lbl + ", label %" + fail_lbl);
                        if (!last_p) emit_label(fail_lbl);
                    }
                    emit_label(arm_lbl);
                } else if (pat.kind == PatternKind::Wildcard ||
                           (pat.kind == PatternKind::BindVar && subj_ty->kind != TypeKind::Optional)) {
                    emit("br label %" + arm_lbl);
                    emit_label(arm_lbl);
                    if (pat.kind == PatternKind::BindVar) {
                        store_binding(pat.resolved_var_bind_name, subj_val, subj_ty);
                    }
                } else if (pat.kind == PatternKind::NoneLit) {
                    std::string cmp = next_reg("mnone");
                    emit(cmp + " = icmp eq ptr " + subj_val + ", null");
                    emit("br i1 " + cmp + ", label %" + arm_lbl + ", label %" + next_lbl);
                    emit_label(arm_lbl);
                } else if (pat.kind == PatternKind::BindVar && subj_ty->kind == TypeKind::Optional) {
                    std::string cmp = next_reg("msome");
                    emit(cmp + " = icmp ne ptr " + subj_val + ", null");
                    emit("br i1 " + cmp + ", label %" + arm_lbl + ", label %" + next_lbl);
                    emit_label(arm_lbl);
                    std::string inner_v = emit_unbox_optional(subj_val, subj_ty->elem);
                    store_binding(pat.resolved_var_bind_name, inner_v, subj_ty->elem);
                } else if (pat.kind == PatternKind::Tuple) {
                    std::vector<std::string> elem_vals;
                    elem_vals.reserve(pat.tuple_elems.size());
                    for (size_t ti = 0; ti < pat.tuple_elems.size(); ++ti) {
                        std::string ep = next_reg("mtep");
                        std::string raw = next_reg("mter");
                        emit(ep + " = getelementptr inbounds i64, ptr " + subj_val + ", i64 " + std::to_string(ti));
                        emit(raw + " = load i64, ptr " + ep);
                        std::string ev = unpack_from_i64(raw, subj_ty->tuple_elems[ti]);
                        elem_vals.push_back(ev);
                        const MatchPattern& tep = pat.tuple_elems[ti];
                        if (tep.kind == PatternKind::Wildcard || tep.kind == PatternKind::BindVar) continue;
                        std::string cmp = next_reg("mtcmp");
                        if (tep.kind == PatternKind::NoneLit) {
                            emit(cmp + " = icmp eq ptr " + ev + ", null");
                        } else {
                            emit_pat_cmp(tep, ev, cmp);
                        }
                        std::string ok_lbl = next_label("mtup.ok");
                        emit("br i1 " + cmp + ", label %" + ok_lbl + ", label %" + next_lbl);
                        emit_label(ok_lbl);
                    }
                    emit("br label %" + arm_lbl);
                    emit_label(arm_lbl);
                    for (size_t ti = 0; ti < pat.tuple_elems.size(); ++ti) {
                        const MatchPattern& tep = pat.tuple_elems[ti];
                        if (tep.kind == PatternKind::BindVar && !tep.resolved_var_bind_name.empty()) {
                            store_binding(tep.resolved_var_bind_name, elem_vals[ti], subj_ty->tuple_elems[ti]);
                        }
                    }
                } else {
                    std::string vtm = subj_val;
                    if (subj_ty->kind == TypeKind::Optional) {
                        std::string nn_lbl = next_label("mopt.nn");
                        std::string nn = next_reg("moptnn");
                        emit(nn + " = icmp ne ptr " + subj_val + ", null");
                        emit("br i1 " + nn + ", label %" + nn_lbl + ", label %" + next_lbl);
                        emit_label(nn_lbl);
                        vtm = emit_unbox_optional(subj_val, subj_ty->elem);
                    }
                    std::string cmp = next_reg("mpat");
                    emit_pat_cmp(pat, vtm, cmp);
                    emit("br i1 " + cmp + ", label %" + arm_lbl + ", label %" + next_lbl);
                    emit_label(arm_lbl);
                    if (pat.kind == PatternKind::EnumVariant && !pat.resolved_binding_names.empty()) {
                        const TypedEnum* ten = enum_map_.at(pat.resolved_enum_name);
                        const TypedEnumVariant& tv = ten->variants[pat.resolved_tag];
                        for (size_t bi = 0; bi < pat.resolved_binding_names.size(); ++bi) {
                            if (pat.resolved_binding_names[bi].empty()) continue;
                            std::string ep = next_reg("mep");
                            std::string raw = next_reg("mer");
                            emit(ep + " = getelementptr inbounds i64, ptr " + vtm + ", i64 " + std::to_string(bi + 1));
                            emit(raw + " = load i64, ptr " + ep);
                            std::string uv = unpack_from_i64(raw, tv.payload_types[bi]);
                            store_binding(pat.resolved_binding_names[bi], uv, tv.payload_types[bi]);
                        }
                    }
                }

                if (arm.guard) {
                    std::string gv = emit_expr(*arm.guard);
                    std::string gok = next_label("mexpr.gok");
                    emit("br i1 " + gv + ", label %" + gok + ", label %" + next_lbl);
                    emit_label(gok);
                }
                std::string av = emit_expr(*arm.value);
                emit("store " + lty + " " + av + ", ptr " + slot);
                emit("br label %" + end_lbl);
                if (!is_last) emit_label(next_lbl);
            }

            emit_label(end_lbl);
            std::string res = next_reg("mexprv");
            emit(res + " = load " + lty + ", ptr " + slot);
            return res;
        } else if constexpr (std::is_same_v<T, IndexExpr>) {
            std::string obj = emit_expr(*n.object);
            if (n.object->inferred_type->kind == TypeKind::Tuple) {
                std::string ep = next_reg("tidx_p");
                std::string raw = next_reg("tidx_r");
                emit(ep + " = getelementptr inbounds i64, ptr " + obj + ", i64 " + std::to_string(n.resolved_tuple_index));
                emit(raw + " = load i64, ptr " + ep);
                return unpack_from_i64(raw, val_ty);
            }
            std::string idx = emit_expr(*n.index);
            if (!n.getitem_symbol.empty()) {
                std::string r = next_reg("dget");
                if (n.getitem_unpack2) {
                    TypePtr k0 = n.index->inferred_type->tuple_elems[0];
                    TypePtr k1 = n.index->inferred_type->tuple_elems[1];
                    std::string p0 = next_reg("g2p0"), r0 = next_reg("g2r0");
                    std::string p1 = next_reg("g2p1"), r1 = next_reg("g2r1");
                    emit(p0 + " = getelementptr inbounds i64, ptr " + idx + ", i64 0");
                    emit(r0 + " = load i64, ptr " + p0);
                    emit(p1 + " = getelementptr inbounds i64, ptr " + idx + ", i64 1");
                    emit(r1 + " = load i64, ptr " + p1);
                    std::string u0 = unpack_from_i64(r0, k0);
                    std::string u1 = unpack_from_i64(r1, k1);
                    emit(r + " = call " + llvm_type(val_ty) + " @" + n.getitem_symbol + "(" +
                         llvm_type(n.object->inferred_type) + " " + obj + ", " +
                         llvm_type(k0) + " " + u0 + ", " + llvm_type(k1) + " " + u1 + ")");
                    return r;
                }
                emit(r + " = call " + llvm_type(val_ty) + " @" + n.getitem_symbol + "(" +
                     llvm_type(n.object->inferred_type) + " " + obj + ", " +
                     llvm_type(n.index->inferred_type) + " " + idx + ")");
                return r;
            }
            if (n.object->inferred_type->kind == TypeKind::Str) {
                std::string r = next_reg("sch");
                emit(r + " = call ptr @np_str_index(ptr " + obj + ", i64 " + idx + ")");
                return r;
            }
            if (n.object->inferred_type->kind == TypeKind::Bytes) {
                std::string r = next_reg("bch");
                emit(r + " = call i64 @np_bytes_get(ptr " + obj + ", i64 " + idx + ")");
                return r;
            }
            if (n.object->inferred_type->kind == TypeKind::FixedArray) {
                TypePtr obj_ty = n.object->inferred_type;
                std::string elem_llvm;
                if (obj_ty->ffi_elem == FfiType::Struct) elem_llvm = "%struct." + obj_ty->elem_struct_key;
                else if (obj_ty->ffi_elem == FfiType::Bool) elem_llvm = "i8";
                else elem_llvm = ffi_llvm_type(obj_ty->ffi_elem);
                std::string ni = next_reg("faidx");
                emit(ni + " = call i64 @np_fixed_index_check(i64 " + idx + ", i64 " + std::to_string(obj_ty->array_size) + ")");
                std::string ep = next_reg("faep");
                emit(ep + " = getelementptr inbounds [" + std::to_string(obj_ty->array_size) + " x " + elem_llvm +
                     "], ptr " + obj + ", i64 0, i64 " + ni);
                return emit_fixed_elem_load(ep, obj_ty->ffi_elem, obj_ty->elem_struct_key);
            }
            if (n.object->inferred_type->kind == TypeKind::Dict) {
                std::string pkey = pack_to_i64(idx, n.index->inferred_type);
                std::string raw = next_reg("dget");
                emit(raw + " = call i64 @np_dict_get(ptr " + obj + ", i64 " + pkey + ")");
                return unpack_from_i64(raw, val_ty);
            }
            std::string raw = next_reg("lget");
            emit(raw + " = call i64 @np_list_get(ptr " + obj + ", i64 " + idx + ")");
            return unpack_from_i64(raw, val_ty);
        } else if constexpr (std::is_same_v<T, SliceExpr>) {
            std::string obj = emit_expr(*n.object);
            std::string has_start = n.start ? "1" : "0";
            std::string start_v = n.start ? emit_expr(*n.start) : "0";
            std::string has_stop = n.stop ? "1" : "0";
            std::string stop_v = n.stop ? emit_expr(*n.stop) : "0";
            std::string step_v = n.step ? emit_expr(*n.step) : "1";
            std::string r = next_reg("slice");
            if (n.object->inferred_type->kind == TypeKind::Str) {
                emit(r + " = call ptr @np_str_slice(ptr " + obj +
                     ", i64 " + has_start + ", i64 " + start_v +
                     ", i64 " + has_stop + ", i64 " + stop_v +
                     ", i64 " + step_v + ")");
            } else if (n.object->inferred_type->kind == TypeKind::Bytes) {
                emit(r + " = call ptr @np_bytes_slice(ptr " + obj +
                     ", i64 " + has_start + ", i64 " + start_v +
                     ", i64 " + has_stop + ", i64 " + stop_v +
                     ", i64 " + step_v + ")");
            } else {
                emit(r + " = call ptr @np_list_slice(ptr " + obj +
                     ", i64 " + has_start + ", i64 " + start_v +
                     ", i64 " + has_stop + ", i64 " + stop_v +
                     ", i64 " + step_v + ")");
            }
            return r;
        } else if constexpr (std::is_same_v<T, MemberExpr>) {
            if (n.is_func_value) {
                return emit_box_closure(n.resolved_func_symbol, "null");
            }
            if (n.is_enum_unit) {
                std::string eptr = next_reg("eunit");
                emit(eptr + " = call ptr @np_alloc(i64 8)");
                emit("store i64 " + std::to_string(n.enum_tag) + ", ptr " + eptr);
                return eptr;
            }
            if (!n.resolved_global_symbol.empty()) {
                std::string val = next_reg("mglob");
                emit(val + " = load " + llvm_type(val_ty) + ", ptr " + n.resolved_global_symbol);
                return val;
            }
            if (n.is_optional_chain) {
                std::string slot = next_reg("ochain");
                emit(slot + " = alloca ptr");
                emit("store ptr null, ptr " + slot);
                std::string opt_ptr = emit_expr(*n.object);
                std::string is_null = next_reg("ocnull");
                emit(is_null + " = icmp eq ptr " + opt_ptr + ", null");
                std::string some_lbl = next_label("ochain.some");
                std::string end_lbl = next_label("ochain.end");
                emit("br i1 " + is_null + ", label %" + end_lbl + ", label %" + some_lbl);
                emit_label(some_lbl);
                TypePtr inner_obj_ty = n.object->inferred_type->elem;
                std::string obj = emit_unbox_optional(opt_ptr, inner_obj_ty);
                std::string fval;
                TypePtr fty;
                if (inner_obj_ty->kind == TypeKind::Struct) {
                    const TypedStruct* ts = struct_map_.at(inner_obj_ty->struct_name);
                    const TypedStructField& sf = ts->fields[n.field_index];
                    fty = sf.type;
                    std::string fptr = next_reg("sfptr");
                    emit(fptr + " = getelementptr inbounds %struct." + ts->name + ", ptr " + obj +
                         ", i32 0, i32 " + std::to_string(n.field_index));
                    fval = emit_struct_field_load(fptr, sf);
                } else {
                    const std::string& cname = inner_obj_ty->class_name;
                    const TypedClass* tcls = class_map_.at(cname);
                    fty = tcls->fields[n.field_index].type;
                    std::string fptr = next_reg("fptr");
                    emit(fptr + " = getelementptr inbounds %class." + cname + ", ptr " + obj +
                         ", i32 0, i32 " + std::to_string(n.field_index));
                    fval = next_reg("fval");
                    emit(fval + " = load " + llvm_type(fty) + ", ptr " + fptr);
                }
                std::string boxed = (fty->kind == TypeKind::Optional) ? fval : emit_box_optional(fval, fty);
                emit("store ptr " + boxed + ", ptr " + slot);
                emit("br label %" + end_lbl);
                emit_label(end_lbl);
                std::string res = next_reg("ochainv");
                emit(res + " = load ptr, ptr " + slot);
                return res;
            }
            std::string obj = emit_expr(*n.object);
            if (n.object->inferred_type->kind == TypeKind::Struct) {
                const TypedStruct* ts = struct_map_.at(n.object->inferred_type->struct_name);
                const TypedStructField& sf = ts->fields[n.field_index];
                std::string fptr = next_reg("sfptr");
                emit(fptr + " = getelementptr inbounds %struct." + ts->name + ", ptr " + obj +
                     ", i32 0, i32 " + std::to_string(n.field_index));
                return emit_struct_field_load(fptr, sf);
            }
            const std::string& cname = n.object->inferred_type->class_name;
            std::string fptr = next_reg("fptr");
            emit(fptr + " = getelementptr inbounds %class." + cname + ", ptr " + obj +
                 ", i32 0, i32 " + std::to_string(n.field_index));
            std::string val = next_reg("fval");
            emit(val + " = load " + llvm_type(val_ty) + ", ptr " + fptr);
            return val;
        } else if constexpr (std::is_same_v<T, TryExpr>) {
            std::string op_val = emit_expr(*n.operand);
            std::string err_lbl = next_label("try.err");
            std::string ok_lbl = next_label("try.ok");
            if (n.is_optional) {
                std::string is_null = next_reg("trynull");
                emit(is_null + " = icmp eq ptr " + op_val + ", null");
                emit("br i1 " + is_null + ", label %" + err_lbl + ", label %" + ok_lbl);
                emit_label(err_lbl);
                emit_defers_down_to(0);
                if (!block_terminated_) {
                    for (int td = 0; td < try_depth_; ++td) {
                        emit("call void @np_try_pop()");
                    }
                    if (cg_opts_.emit_trace) emit("call void @np_trace_pop()");
                    emit("ret ptr null");
                }
                emit_label(ok_lbl);
                return emit_unbox_optional(op_val, val_ty);
            } else {
                std::string tag = next_reg("trytag");
                emit(tag + " = load i64, ptr " + op_val);
                std::string is_err = next_reg("tryerr");
                emit(is_err + " = icmp eq i64 " + tag + ", " + std::to_string(n.src_err_tag));
                emit("br i1 " + is_err + ", label %" + err_lbl + ", label %" + ok_lbl);
                emit_label(err_lbl);
                std::string ret_val;
                if (n.src_enum_name == n.ret_enum_name && n.src_err_tag == n.ret_err_tag) {
                    ret_val = op_val;
                } else {
                    std::string src_ep = next_reg("tryep");
                    std::string raw_err = next_reg("tryeraw");
                    emit(src_ep + " = getelementptr inbounds i64, ptr " + op_val + ", i64 1");
                    emit(raw_err + " = load i64, ptr " + src_ep);
                    std::string new_enum = next_reg("tryreenum");
                    emit(new_enum + " = call ptr @np_alloc(i64 16)");
                    emit("store i64 " + std::to_string(n.ret_err_tag) + ", ptr " + new_enum);
                    std::string dst_ep = next_reg("trydstep");
                    emit(dst_ep + " = getelementptr inbounds i64, ptr " + new_enum + ", i64 1");
                    emit("store i64 " + raw_err + ", ptr " + dst_ep);
                    ret_val = new_enum;
                }
                emit_defers_down_to(0);
                if (!block_terminated_) {
                    for (int td = 0; td < try_depth_; ++td) {
                        emit("call void @np_try_pop()");
                    }
                    if (cg_opts_.emit_trace) emit("call void @np_trace_pop()");
                    emit("ret ptr " + ret_val);
                }
                emit_label(ok_lbl);
                std::string ok_ep = next_reg("tryokp");
                std::string raw_ok = next_reg("tryokraw");
                emit(ok_ep + " = getelementptr inbounds i64, ptr " + op_val + ", i64 1");
                emit(raw_ok + " = load i64, ptr " + ok_ep);
                return unpack_from_i64(raw_ok, val_ty);
            }
        } else if constexpr (std::is_same_v<T, CallExpr>) {
            return emit_call(n, val_ty, expr.loc);
        }
        return "0";
    }, expr.node);
}

std::string CodeGen::emit_binary(const BinaryExpr& bin, const TypePtr& res_ty) {
    if (bin.op == BinOp::Coalesce) {
        std::string lty = llvm_type(res_ty);
        std::string slot = next_reg("coal");
        emit(slot + " = alloca " + lty);
        std::string opt_ptr = emit_expr(*bin.lhs);
        std::string is_null = next_reg("cnull");
        emit(is_null + " = icmp eq ptr " + opt_ptr + ", null");
        std::string fb_lbl = next_label("coal.fb");
        std::string ok_lbl = next_label("coal.ok");
        std::string end_lbl = next_label("coal.end");
        emit("br i1 " + is_null + ", label %" + fb_lbl + ", label %" + ok_lbl);

        emit_label(ok_lbl);
        std::string unboxed = emit_unbox_optional(opt_ptr, res_ty);
        emit("store " + lty + " " + unboxed + ", ptr " + slot);
        emit("br label %" + end_lbl);

        emit_label(fb_lbl);
        std::string fb = emit_expr(*bin.rhs);
        emit("store " + lty + " " + fb + ", ptr " + slot);
        emit("br label %" + end_lbl);

        emit_label(end_lbl);
        std::string res = next_reg("coalv");
        emit(res + " = load " + lty + ", ptr " + slot);
        return res;
    }
    // Short-circuiting logical AND / OR
    if (bin.op == BinOp::And || bin.op == BinOp::Or) {
        std::string lhs = emit_expr(*bin.lhs);
        std::string lhs_block = current_block_;
        std::string rhs_lbl = next_label(bin.op == BinOp::And ? "and.rhs" : "or.rhs");
        std::string end_lbl = next_label(bin.op == BinOp::And ? "and.end" : "or.end");

        if (bin.op == BinOp::And) {
            emit("br i1 " + lhs + ", label %" + rhs_lbl + ", label %" + end_lbl);
        } else {
            emit("br i1 " + lhs + ", label %" + end_lbl + ", label %" + rhs_lbl);
        }

        emit_label(rhs_lbl);
        std::string rhs = emit_expr(*bin.rhs);
        std::string rhs_end_block = current_block_;
        emit("br label %" + end_lbl);

        emit_label(end_lbl);
        std::string res = next_reg("logic");
        std::string short_val = (bin.op == BinOp::And) ? "false" : "true";
        emit(res + " = phi i1 [ " + short_val + ", %" + lhs_block + " ], [ " + rhs + ", %" + rhs_end_block + " ]");
        return res;
    }

    std::string lhs = emit_expr(*bin.lhs);
    std::string rhs = emit_expr(*bin.rhs);
    TypePtr lt = bin.lhs->inferred_type;
    TypePtr rt = bin.rhs->inferred_type;

    // Membership operators: `in` / `not in`
    if (bin.op == BinOp::In || bin.op == BinOp::NotIn) {
        std::string found;
        if (rt->kind == TypeKind::Dict || rt->kind == TypeKind::Set) {
            std::string pkey = pack_to_i64(lhs, lt);
            found = next_reg("din");
            emit(found + " = call i1 @np_dict_contains(ptr " + rhs + ", i64 " + pkey + ")");
        } else if (rt->kind == TypeKind::Str) {
            found = next_reg("sin");
            emit(found + " = call i1 @np_str_contains(ptr " + rhs + ", ptr " + lhs + ")");
        } else if (rt->kind == TypeKind::Bytes) {
            found = next_reg("bin");
            if (lt->kind == TypeKind::Int) {
                emit(found + " = call i1 @np_bytes_contains_byte(ptr " + rhs + ", i64 " + lhs + ")");
            } else {
                emit(found + " = call i1 @np_bytes_contains_bytes(ptr " + rhs + ", ptr " + lhs + ")");
            }
        } else {
            // List membership loop
            std::string res_slot = next_reg("lin_res");
            emit(res_slot + " = alloca i1");
            emit("store i1 false, ptr " + res_slot);

            std::string len = next_reg("lin_len");
            emit(len + " = call i64 @np_list_len(ptr " + rhs + ")");
            std::string islot = next_reg("lin_i");
            emit(islot + " = alloca i64");
            emit("store i64 0, ptr " + islot);

            std::string cond_lbl = next_label("lin.cond");
            std::string body_lbl = next_label("lin.body");
            std::string hit_lbl = next_label("lin.hit");
            std::string step_lbl = next_label("lin.step");
            std::string end_lbl = next_label("lin.end");

            emit("br label %" + cond_lbl);
            emit_label(cond_lbl);
            std::string ci = next_reg("lin_ci");
            std::string cmp_len = next_reg("lin_clen");
            emit(ci + " = load i64, ptr " + islot);
            emit(cmp_len + " = icmp slt i64 " + ci + ", " + len);
            emit("br i1 " + cmp_len + ", label %" + body_lbl + ", label %" + end_lbl);

            emit_label(body_lbl);
            std::string raw = next_reg("lin_raw");
            emit(raw + " = call i64 @np_list_get(ptr " + rhs + ", i64 " + ci + ")");
            std::string elem = unpack_from_i64(raw, rt->elem);
            std::string eq = emit_value_eq(lhs, elem, lt);
            emit("br i1 " + eq + ", label %" + hit_lbl + ", label %" + step_lbl);

            emit_label(hit_lbl);
            emit("store i1 true, ptr " + res_slot);
            emit("br label %" + end_lbl);

            emit_label(step_lbl);
            std::string nxt = next_reg("lin_nxt");
            emit(nxt + " = add i64 " + ci + ", 1");
            emit("store i64 " + nxt + ", ptr " + islot);
            emit("br label %" + cond_lbl);

            emit_label(end_lbl);
            found = next_reg("lin");
            emit(found + " = load i1, ptr " + res_slot);
        }

        if (bin.op == BinOp::NotIn) {
            std::string neg = next_reg("notin");
            emit(neg + " = xor i1 " + found + ", true");
            return neg;
        }
        return found;
    }

    if (!bin.dunder_symbol.empty()) {
        std::string arg0 = bin.dunder_swap_args ? rhs : lhs;
        TypePtr ty0 = bin.dunder_swap_args ? rt : lt;
        std::string arg1 = bin.dunder_swap_args ? lhs : rhs;
        TypePtr ty1 = bin.dunder_swap_args ? lt : rt;
        for (const auto& fn : prog_->functions) {
            if (fn.symbol == bin.dunder_symbol && fn.params.size() == 2) {
                if (fn.params[1].type->kind == TypeKind::Float && ty1->kind == TypeKind::Int) {
                    arg1 = to_double(arg1, ty1);
                    ty1 = fn.params[1].type;
                }
                break;
            }
        }
        std::string r = next_reg("dop");
        emit(r + " = call " + llvm_type(res_ty) + " @" + bin.dunder_symbol + "(" +
             llvm_type(ty0) + " " + arg0 + ", " + llvm_type(ty1) + " " + arg1 + ")");
        return r;
    }
    if (bin.op == BinOp::Add && lt->kind == TypeKind::Str && rt->kind == TypeKind::Str) {
        std::string r = next_reg("scat");
        emit(r + " = call ptr @np_str_concat(ptr " + lhs + ", ptr " + rhs + ")");
        return r;
    }
    if (bin.op == BinOp::Add && lt->kind == TypeKind::Bytes && rt->kind == TypeKind::Bytes) {
        std::string r = next_reg("bcat");
        emit(r + " = call ptr @np_bytes_concat(ptr " + lhs + ", ptr " + rhs + ")");
        return r;
    }
    if (bin.op == BinOp::Add && lt->kind == TypeKind::List && rt->kind == TypeKind::List) {
        std::string r = next_reg("lcat");
        emit(r + " = call ptr @np_list_concat(ptr " + lhs + ", ptr " + rhs + ")");
        return r;
    }
    if (bin.op == BinOp::Mul && lt->kind == TypeKind::Str && rt->kind == TypeKind::Int) {
        std::string r = next_reg("srep");
        emit(r + " = call ptr @np_str_repeat(ptr " + lhs + ", i64 " + rhs + ")");
        return r;
    }
    if (bin.op == BinOp::Mul && lt->kind == TypeKind::Int && rt->kind == TypeKind::Str) {
        std::string r = next_reg("srep");
        emit(r + " = call ptr @np_str_repeat(ptr " + rhs + ", i64 " + lhs + ")");
        return r;
    }

    // String comparisons
    if (lt->kind == TypeKind::Str && rt->kind == TypeKind::Str) {
        std::string cmp = next_reg("scmp");
        emit(cmp + " = call i64 @np_str_cmp(ptr " + lhs + ", ptr " + rhs + ")");
        std::string r = next_reg("scmpres");
        const char* pred = "eq";
        switch (bin.op) {
            case BinOp::Eq: pred = "eq"; break;
            case BinOp::Neq: pred = "ne"; break;
            case BinOp::Lt: pred = "slt"; break;
            case BinOp::Le: pred = "sle"; break;
            case BinOp::Gt: pred = "sgt"; break;
            case BinOp::Ge: pred = "sge"; break;
            default: break;
        }
        emit(r + " = icmp " + std::string(pred) + " i64 " + cmp + ", 0");
        return r;
    }

    // Bool / bytes / list / dict / tuple / class / pointer equality
    if ((bin.op == BinOp::Eq || bin.op == BinOp::Neq) &&
        !TypeEngine::is_numeric(lt)) {
        if (lt->kind == TypeKind::Tuple ||
            lt->kind == TypeKind::List ||
            lt->kind == TypeKind::Dict ||
            lt->kind == TypeKind::Bytes ||
            lt->kind == TypeKind::Optional ||
            lt->kind == TypeKind::Enum ||
            lt->kind == TypeKind::Struct ||
            lt->kind == TypeKind::FixedArray ||
            (lt->kind == TypeKind::Class && !class_map_.at(lt->class_name)->eq_symbol.empty())) {
            std::string eq = emit_value_eq(lhs, rhs, lt);
            if (bin.op == BinOp::Eq) return eq;
            std::string neq = next_reg("tneq");
            emit(neq + " = xor i1 " + eq + ", true");
            return neq;
        }
        std::string r = next_reg("cmp");
        std::string pred = (bin.op == BinOp::Eq) ? "eq" : "ne";
        emit(r + " = icmp " + pred + " " + llvm_type(lt) + " " + lhs + ", " + rhs);
        return r;
    }

    // Numeric operations
    bool use_float = (lt->kind == TypeKind::Float || rt->kind == TypeKind::Float || bin.op == BinOp::Div);
    if (use_float) {
        std::string fl = to_double(lhs, lt);
        std::string fr = to_double(rhs, rt);
        std::string r = next_reg("fop");
        switch (bin.op) {
            case BinOp::Add: emit(r + " = fadd double " + fl + ", " + fr); break;
            case BinOp::Sub: emit(r + " = fsub double " + fl + ", " + fr); break;
            case BinOp::Mul: emit(r + " = fmul double " + fl + ", " + fr); break;
            case BinOp::Div: emit(r + " = fdiv double " + fl + ", " + fr); break;
            case BinOp::FloorDiv: {
                std::string q = next_reg("fq");
                emit(q + " = fdiv double " + fl + ", " + fr);
                emit(r + " = call double @llvm.floor.f64(double " + q + ")");
                break;
            }
            case BinOp::Mod: emit(r + " = frem double " + fl + ", " + fr); break;
            case BinOp::Pow: emit(r + " = call double @llvm.pow.f64(double " + fl + ", double " + fr + ")"); break;
            case BinOp::Eq: emit(r + " = fcmp oeq double " + fl + ", " + fr); break;
            case BinOp::Neq: emit(r + " = fcmp one double " + fl + ", " + fr); break;
            case BinOp::Lt: emit(r + " = fcmp olt double " + fl + ", " + fr); break;
            case BinOp::Le: emit(r + " = fcmp ole double " + fl + ", " + fr); break;
            case BinOp::Gt: emit(r + " = fcmp ogt double " + fl + ", " + fr); break;
            case BinOp::Ge: emit(r + " = fcmp oge double " + fl + ", " + fr); break;
            default: break;
        }
        return r;
    }

    // Pure integer operations
    std::string r = next_reg("iop");
    switch (bin.op) {
        case BinOp::Add: emit(r + " = add i64 " + lhs + ", " + rhs); break;
        case BinOp::Sub: emit(r + " = sub i64 " + lhs + ", " + rhs); break;
        case BinOp::Mul: emit(r + " = mul i64 " + lhs + ", " + rhs); break;
        case BinOp::FloorDiv: emit(r + " = call i64 @np_floordiv(i64 " + lhs + ", i64 " + rhs + ")"); break;
        case BinOp::Mod: emit(r + " = call i64 @np_floormod(i64 " + lhs + ", i64 " + rhs + ")"); break;
        case BinOp::Pow: emit(r + " = call i64 @np_ipow(i64 " + lhs + ", i64 " + rhs + ")"); break;
        case BinOp::BitAnd: emit(r + " = and i64 " + lhs + ", " + rhs); break;
        case BinOp::BitOr:  emit(r + " = or i64 " + lhs + ", " + rhs); break;
        case BinOp::BitXor: emit(r + " = xor i64 " + lhs + ", " + rhs); break;
        case BinOp::Shl:    emit(r + " = shl i64 " + lhs + ", " + rhs); break;
        case BinOp::Shr:    emit(r + " = ashr i64 " + lhs + ", " + rhs); break;
        case BinOp::Eq: emit(r + " = icmp eq i64 " + lhs + ", " + rhs); break;
        case BinOp::Neq: emit(r + " = icmp ne i64 " + lhs + ", " + rhs); break;
        case BinOp::Lt: emit(r + " = icmp slt i64 " + lhs + ", " + rhs); break;
        case BinOp::Le: emit(r + " = icmp sle i64 " + lhs + ", " + rhs); break;
        case BinOp::Gt: emit(r + " = icmp sgt i64 " + lhs + ", " + rhs); break;
        case BinOp::Ge: emit(r + " = icmp sge i64 " + lhs + ", " + rhs); break;
        default: break;
    }
    (void)res_ty;
    return r;
}

void CodeGen::emit_print_value(const std::string& val, const TypePtr& ty) {
    switch (ty->kind) {
        case TypeKind::Int:
            emit("call void @np_print_int(i64 " + val + ")");
            break;
        case TypeKind::Float:
            emit("call void @np_print_float(double " + val + ")");
            break;
        case TypeKind::Bool:
            emit("call void @np_print_bool(i1 " + val + ")");
            break;
        case TypeKind::Str:
            emit("call void @np_print_str(ptr " + val + ")");
            break;
        case TypeKind::List: {
            std::string lb = intern_string("[");
            std::string rb = intern_string("]");
            std::string comma = intern_string(", ");
            emit("call void @np_print_str(ptr " + lb + ")");

            std::string len = next_reg("plen");
            emit(len + " = call i64 @np_list_len(ptr " + val + ")");
            std::string islot = next_reg("pi");
            emit(islot + " = alloca i64");
            emit("store i64 0, ptr " + islot);

            std::string cond_lbl = next_label("plist.cond");
            std::string body_lbl = next_label("plist.body");
            std::string comma_lbl = next_label("plist.comma");
            std::string elem_lbl = next_label("plist.elem");
            std::string end_lbl = next_label("plist.end");

            emit("br label %" + cond_lbl);
            emit_label(cond_lbl);
            std::string ci = next_reg("pci");
            std::string cmp = next_reg("pcmp");
            emit(ci + " = load i64, ptr " + islot);
            emit(cmp + " = icmp slt i64 " + ci + ", " + len);
            emit("br i1 " + cmp + ", label %" + body_lbl + ", label %" + end_lbl);

            emit_label(body_lbl);
            std::string gt0 = next_reg("pgt0");
            emit(gt0 + " = icmp sgt i64 " + ci + ", 0");
            emit("br i1 " + gt0 + ", label %" + comma_lbl + ", label %" + elem_lbl);

            emit_label(comma_lbl);
            emit("call void @np_print_str(ptr " + comma + ")");
            emit("br label %" + elem_lbl);

            emit_label(elem_lbl);
            std::string raw = next_reg("praw");
            emit(raw + " = call i64 @np_list_get(ptr " + val + ", i64 " + ci + ")");
            std::string ev = unpack_from_i64(raw, ty->elem);
            emit_print_value(ev, ty->elem);
            std::string nxt = next_reg("pnxt");
            emit(nxt + " = add i64 " + ci + ", 1");
            emit("store i64 " + nxt + ", ptr " + islot);
            emit("br label %" + cond_lbl);

            emit_label(end_lbl);
            emit("call void @np_print_str(ptr " + rb + ")");
            break;
        }
        case TypeKind::Dict: {
            std::string ds = emit_to_string(val, ty);
            emit("call void @np_print_str(ptr " + ds + ")");
            break;
        }
        case TypeKind::Tuple: {
            std::string ts = emit_to_string(val, ty);
            emit("call void @np_print_str(ptr " + ts + ")");
            break;
        }
        case TypeKind::Class: {
            std::string cs = emit_to_string(val, ty);
            emit("call void @np_print_str(ptr " + cs + ")");
            break;
        }
        case TypeKind::Optional:
        case TypeKind::Enum:
        case TypeKind::Struct:
        case TypeKind::FixedArray:
        case TypeKind::Func:
        case TypeKind::Ptr:
        case TypeKind::Bytes: {
            std::string s = emit_to_string(val, ty);
            emit("call void @np_print_str(ptr " + s + ")");
            break;
        }
        default:
            break;
    }
}


} // namespace newpy
