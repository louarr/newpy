#include "codegen.hpp"
#include "toolchain.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iomanip>

namespace newpy {

void CodeGen::emit_stmts(const std::vector<StmtPtr>& stmts) {
    for (const auto& s : stmts) {
        if (block_terminated_) break;
        emit_stmt(*s);
    }
}

std::string CodeGen::emit_aug_op(
    BinOp op,
    const std::string& lhs_val,
    const TypePtr& lhs_ty,
    const std::string& rhs_val,
    const TypePtr& rhs_ty
) {
    if (op == BinOp::Add && lhs_ty->kind == TypeKind::Str) {
        std::string r = next_reg("scat");
        emit(r + " = call ptr @np_str_concat(ptr " + lhs_val + ", ptr " + rhs_val + ")");
        return r;
    }

    if (lhs_ty->kind == TypeKind::Float) {
        std::string rval = to_double(rhs_val, rhs_ty);
        std::string r = next_reg("faug");
        switch (op) {
            case BinOp::Add: emit(r + " = fadd double " + lhs_val + ", " + rval); break;
            case BinOp::Sub: emit(r + " = fsub double " + lhs_val + ", " + rval); break;
            case BinOp::Mul: emit(r + " = fmul double " + lhs_val + ", " + rval); break;
            case BinOp::Div: emit(r + " = fdiv double " + lhs_val + ", " + rval); break;
            case BinOp::Mod: emit(r + " = frem double " + lhs_val + ", " + rval); break;
            default: break;
        }
        return r;
    }

    // Integer
    std::string r = next_reg("iaug");
    switch (op) {
        case BinOp::Add: emit(r + " = add i64 " + lhs_val + ", " + rhs_val); break;
        case BinOp::Sub: emit(r + " = sub i64 " + lhs_val + ", " + rhs_val); break;
        case BinOp::Mul: emit(r + " = mul i64 " + lhs_val + ", " + rhs_val); break;
        case BinOp::Mod: emit(r + " = call i64 @np_floormod(i64 " + lhs_val + ", i64 " + rhs_val + ")"); break;
        case BinOp::BitAnd: emit(r + " = and i64 " + lhs_val + ", " + rhs_val); break;
        case BinOp::BitOr:  emit(r + " = or i64 " + lhs_val + ", " + rhs_val); break;
        case BinOp::BitXor: emit(r + " = xor i64 " + lhs_val + ", " + rhs_val); break;
        case BinOp::Shl:    emit(r + " = shl i64 " + lhs_val + ", " + rhs_val); break;
        case BinOp::Shr:    emit(r + " = ashr i64 " + lhs_val + ", " + rhs_val); break;
        default: break;
    }
    return r;
}

void CodeGen::emit_stmt(const Stmt& stmt) {
    if (block_terminated_) return;
    if (cg_opts_.emit_line_trace && stmt.loc.line > 0 && stmt.loc.line != last_trace_line_ &&
        (current_trace_file_.empty() || stmt.loc.file.empty() || stmt.loc.file == current_trace_file_)) {
        emit("call void @np_trace_set_line(i64 " + std::to_string(stmt.loc.line) + ")");
        last_trace_line_ = stmt.loc.line;
    }
    if (cg_opts_.debug_info && current_sp_md_id_ >= 0 && stmt.loc.line > 0) {
        current_dbg_loc_id_ = get_or_create_di_loc(stmt.loc.line, stmt.loc.col, current_sp_md_id_);
    }

    std::visit([&](const auto& n) {
        using T = std::decay_t<decltype(n)>;

        if constexpr (std::is_same_v<T, ExprStmt>) {
            emit_expr(*n.expr);
        } else if constexpr (std::is_same_v<T, PassStmt>) {
            // no-op
        } else if constexpr (std::is_same_v<T, AssignStmt>) {
            if (auto* var = std::get_if<VarExpr>(&n.target->node)) {
                std::string ptr = !var->resolved_global_symbol.empty() ? var->resolved_global_symbol : var_ptr(var->name);
                TypePtr vty = n.var_type;
                std::string ltype = llvm_type(vty);
                std::string rhs = emit_expr(*n.value);

                if (n.aug_op.has_value()) {
                    std::string cur = next_reg("cur");
                    emit(cur + " = load " + ltype + ", ptr " + ptr);
                    std::string res = emit_aug_op(*n.aug_op, cur, vty, rhs, n.value->inferred_type);
                    emit("store " + ltype + " " + res + ", ptr " + ptr);
                } else {
                    emit("store " + ltype + " " + rhs + ", ptr " + ptr);
                }
            } else if (auto* idx = std::get_if<IndexExpr>(&n.target->node)) {
                std::string obj_ptr = emit_expr(*idx->object);
                std::string idx_val = emit_expr(*idx->index);
                std::string rhs = emit_expr(*n.value);

                if (!n.setitem_symbol.empty()) {
                    std::string val_to_store = rhs;
                    TypePtr store_ty = n.value->inferred_type;
                    if (n.setitem_unpack2) {
                        TypePtr k0 = idx->index->inferred_type->tuple_elems[0];
                        TypePtr k1 = idx->index->inferred_type->tuple_elems[1];
                        std::string p0 = next_reg("s2p0"), r0 = next_reg("s2r0");
                        std::string p1 = next_reg("s2p1"), r1 = next_reg("s2r1");
                        emit(p0 + " = getelementptr inbounds i64, ptr " + idx_val + ", i64 0");
                        emit(r0 + " = load i64, ptr " + p0);
                        emit(p1 + " = getelementptr inbounds i64, ptr " + idx_val + ", i64 1");
                        emit(r1 + " = load i64, ptr " + p1);
                        std::string u0 = unpack_from_i64(r0, k0);
                        std::string u1 = unpack_from_i64(r1, k1);
                        if (n.aug_op.has_value()) {
                            std::string cur = next_reg("dcur2");
                            emit(cur + " = call " + llvm_type(n.target->inferred_type) + " @" + n.getitem_symbol + "(" +
                                 llvm_type(idx->object->inferred_type) + " " + obj_ptr + ", " +
                                 llvm_type(k0) + " " + u0 + ", " + llvm_type(k1) + " " + u1 + ")");
                            val_to_store = emit_aug_op(*n.aug_op, cur, n.target->inferred_type, rhs, n.value->inferred_type);
                            store_ty = n.target->inferred_type;
                        }
                        for (const auto& fn : prog_->functions) {
                            if (fn.symbol == n.setitem_symbol && fn.params.size() == 4) {
                                if (fn.params[3].type->kind == TypeKind::Float && store_ty->kind == TypeKind::Int) {
                                    val_to_store = to_double(val_to_store, store_ty);
                                    store_ty = fn.params[3].type;
                                }
                                break;
                            }
                        }
                        emit("call void @" + n.setitem_symbol + "(" +
                             llvm_type(idx->object->inferred_type) + " " + obj_ptr + ", " +
                             llvm_type(k0) + " " + u0 + ", " + llvm_type(k1) + " " + u1 + ", " +
                             llvm_type(store_ty) + " " + val_to_store + ")");
                    } else {
                        if (n.aug_op.has_value()) {
                            std::string cur = next_reg("dcur");
                            emit(cur + " = call " + llvm_type(n.target->inferred_type) + " @" + n.getitem_symbol + "(" +
                                 llvm_type(idx->object->inferred_type) + " " + obj_ptr + ", " +
                                 llvm_type(idx->index->inferred_type) + " " + idx_val + ")");
                            val_to_store = emit_aug_op(*n.aug_op, cur, n.target->inferred_type, rhs, n.value->inferred_type);
                            store_ty = n.target->inferred_type;
                        }
                        for (const auto& fn : prog_->functions) {
                            if (fn.symbol == n.setitem_symbol && fn.params.size() == 3) {
                                if (fn.params[2].type->kind == TypeKind::Float && store_ty->kind == TypeKind::Int) {
                                    val_to_store = to_double(val_to_store, store_ty);
                                    store_ty = fn.params[2].type;
                                }
                                break;
                            }
                        }
                        emit("call void @" + n.setitem_symbol + "(" +
                             llvm_type(idx->object->inferred_type) + " " + obj_ptr + ", " +
                             llvm_type(idx->index->inferred_type) + " " + idx_val + ", " +
                             llvm_type(store_ty) + " " + val_to_store + ")");
                    }
                } else if (idx->object->inferred_type->kind == TypeKind::Dict) {
                    TypePtr val_ty = idx->object->inferred_type->val_type;
                    std::string pkey = pack_to_i64(idx_val, idx->index->inferred_type);
                    if (n.aug_op.has_value()) {
                        std::string raw_cur = next_reg("dcur");
                        emit(raw_cur + " = call i64 @np_dict_get(ptr " + obj_ptr + ", i64 " + pkey + ")");
                        std::string cur = unpack_from_i64(raw_cur, val_ty);
                        std::string res = emit_aug_op(*n.aug_op, cur, val_ty, rhs, n.value->inferred_type);
                        std::string pval = pack_to_i64(res, val_ty);
                        emit("call void @np_dict_set(ptr " + obj_ptr + ", i64 " + pkey + ", i64 " + pval + ")");
                    } else {
                        std::string pval = pack_to_i64(rhs, val_ty);
                        emit("call void @np_dict_set(ptr " + obj_ptr + ", i64 " + pkey + ", i64 " + pval + ")");
                    }
                } else if (idx->object->inferred_type->kind == TypeKind::Bytes) {
                    if (n.aug_op.has_value()) {
                        std::string cur = next_reg("bcur");
                        emit(cur + " = call i64 @np_bytes_get(ptr " + obj_ptr + ", i64 " + idx_val + ")");
                        std::string res = emit_aug_op(*n.aug_op, cur, n.target->inferred_type, rhs, n.value->inferred_type);
                        emit("call void @np_bytes_set(ptr " + obj_ptr + ", i64 " + idx_val + ", i64 " + res + ")");
                    } else {
                        emit("call void @np_bytes_set(ptr " + obj_ptr + ", i64 " + idx_val + ", i64 " + rhs + ")");
                    }
                } else if (idx->object->inferred_type->kind == TypeKind::FixedArray) {
                    TypePtr obj_ty = idx->object->inferred_type;
                    std::string elem_llvm;
                    if (obj_ty->ffi_elem == FfiType::Struct) elem_llvm = "%struct." + obj_ty->elem_struct_key;
                    else if (obj_ty->ffi_elem == FfiType::Bool) elem_llvm = "i8";
                    else elem_llvm = ffi_llvm_type(obj_ty->ffi_elem);
                    std::string ni = next_reg("faidx");
                    emit(ni + " = call i64 @np_fixed_index_check(i64 " + idx_val + ", i64 " + std::to_string(obj_ty->array_size) + ")");
                    std::string ep = next_reg("faep");
                    emit(ep + " = getelementptr inbounds [" + std::to_string(obj_ty->array_size) + " x " + elem_llvm +
                         "], ptr " + obj_ptr + ", i64 0, i64 " + ni);
                    if (n.aug_op.has_value()) {
                        std::string cur = emit_fixed_elem_load(ep, obj_ty->ffi_elem, obj_ty->elem_struct_key);
                        std::string res = emit_aug_op(*n.aug_op, cur, obj_ty->elem, rhs, n.value->inferred_type);
                        emit_fixed_elem_store(ep, obj_ty->ffi_elem, obj_ty->elem_struct_key, res);
                    } else {
                        emit_fixed_elem_store(ep, obj_ty->ffi_elem, obj_ty->elem_struct_key, rhs);
                    }
                } else {
                    TypePtr elem_ty = idx->object->inferred_type->elem;
                    if (n.aug_op.has_value()) {
                        std::string raw_cur = next_reg("lcur");
                        emit(raw_cur + " = call i64 @np_list_get(ptr " + obj_ptr + ", i64 " + idx_val + ")");
                        std::string cur = unpack_from_i64(raw_cur, elem_ty);
                        std::string res = emit_aug_op(*n.aug_op, cur, elem_ty, rhs, n.value->inferred_type);
                        std::string packed = pack_to_i64(res, elem_ty);
                        emit("call void @np_list_set(ptr " + obj_ptr + ", i64 " + idx_val + ", i64 " + packed + ")");
                    } else {
                        std::string packed = pack_to_i64(rhs, elem_ty);
                        emit("call void @np_list_set(ptr " + obj_ptr + ", i64 " + idx_val + ", i64 " + packed + ")");
                    }
                }
            } else if (auto* mem = std::get_if<MemberExpr>(&n.target->node)) {
                std::string obj_ptr = emit_expr(*mem->object);
                if (mem->object->inferred_type->kind == TypeKind::Struct) {
                    const TypedStruct* ts = struct_map_.at(mem->object->inferred_type->struct_name);
                    const TypedStructField& sf = ts->fields[mem->field_index];
                    std::string fptr = next_reg("sfptr");
                    emit(fptr + " = getelementptr inbounds %struct." + ts->name + ", ptr " + obj_ptr +
                         ", i32 0, i32 " + std::to_string(mem->field_index));
                    std::string rhs = emit_expr(*n.value);
                    if (n.aug_op.has_value()) {
                        std::string cur = emit_struct_field_load(fptr, sf);
                        std::string res = emit_aug_op(*n.aug_op, cur, sf.type, rhs, n.value->inferred_type);
                        emit_struct_field_store(fptr, sf, res, sf.type);
                    } else {
                        emit_struct_field_store(fptr, sf, rhs, n.value->inferred_type);
                    }
                    return;
                }
                const std::string& cname = mem->object->inferred_type->class_name;
                const TypedClass* tcls = class_map_.at(cname);
                TypePtr fty = tcls->fields[mem->field_index].type;
                std::string flty = llvm_type(fty);
                std::string fptr = next_reg("fptr");
                emit(fptr + " = getelementptr inbounds %class." + cname + ", ptr " + obj_ptr +
                     ", i32 0, i32 " + std::to_string(mem->field_index));
                std::string rhs = emit_expr(*n.value);

                if (n.aug_op.has_value()) {
                    std::string cur = next_reg("fcur");
                    emit(cur + " = load " + flty + ", ptr " + fptr);
                    std::string res = emit_aug_op(*n.aug_op, cur, fty, rhs, n.value->inferred_type);
                    emit("store " + flty + " " + res + ", ptr " + fptr);
                } else {
                    emit("store " + flty + " " + rhs + ", ptr " + fptr);
                }
            }
        } else if constexpr (std::is_same_v<T, UnpackAssignStmt>) {
            std::string tup_ptr = emit_expr(*n.value);
            TypePtr tup_ty = n.value->inferred_type;
            std::vector<std::string> vals;
            vals.reserve(n.targets.size());
            for (size_t i = 0; i < n.targets.size(); ++i) {
                std::string ep = next_reg("unp_p");
                std::string raw = next_reg("unp_r");
                emit(ep + " = getelementptr inbounds i64, ptr " + tup_ptr + ", i64 " + std::to_string(i));
                emit(raw + " = load i64, ptr " + ep);
                vals.push_back(unpack_from_i64(raw, tup_ty->tuple_elems[i]));
            }
            for (size_t i = 0; i < n.targets.size(); ++i) {
                emit_store_target(*n.targets[i], vals[i], tup_ty->tuple_elems[i]);
            }
        } else if constexpr (std::is_same_v<T, ReturnStmt>) {
            if (n.value) {
                std::string v = emit_expr(*n.value);
                emit_defers_down_to(0);
                for (int td = 0; td < try_depth_; ++td) {
                    emit("call void @np_try_pop()");
                }
                if (cg_opts_.emit_trace) emit("call void @np_trace_pop()");
                emit("ret " + llvm_type(current_ret_type_) + " " + v);
            } else {
                emit_defers_down_to(0);
                for (int td = 0; td < try_depth_; ++td) {
                    emit("call void @np_try_pop()");
                }
                if (cg_opts_.emit_trace) emit("call void @np_trace_pop()");
                emit("ret void");
            }
            block_terminated_ = true;
        } else if constexpr (std::is_same_v<T, BreakStmt>) {
            int pops = try_depth_ - loop_stack_.back().try_depth;
            for (int td = 0; td < pops; ++td) {
                emit("call void @np_try_pop()");
            }
            emit("br label %" + loop_stack_.back().break_label);
            block_terminated_ = true;
        } else if constexpr (std::is_same_v<T, ContinueStmt>) {
            int pops = try_depth_ - loop_stack_.back().try_depth;
            for (int td = 0; td < pops; ++td) {
                emit("call void @np_try_pop()");
            }
            emit("br label %" + loop_stack_.back().continue_label);
            block_terminated_ = true;
        } else if constexpr (std::is_same_v<T, IfStmt>) {
            std::string end_lbl = next_label("if.end");
            std::string then_lbl = next_label("if.then");
            std::string next_lbl = (!n.elif_branches.empty() || !n.else_body.empty())
                ? next_label("if.next")
                : end_lbl;

            std::string cond = emit_expr(*n.cond);
            emit("br i1 " + cond + ", label %" + then_lbl + ", label %" + next_lbl);

            emit_label(then_lbl);
            emit_stmts(n.then_body);
            if (!block_terminated_) emit("br label %" + end_lbl);

            for (size_t i = 0; i < n.elif_branches.size(); ++i) {
                emit_label(next_lbl);
                std::string ethen_lbl = next_label("elif.then");
                bool has_more = (i + 1 < n.elif_branches.size()) || !n.else_body.empty();
                next_lbl = has_more ? next_label("elif.next") : end_lbl;

                std::string econd = emit_expr(*n.elif_branches[i].cond);
                emit("br i1 " + econd + ", label %" + ethen_lbl + ", label %" + next_lbl);

                emit_label(ethen_lbl);
                emit_stmts(n.elif_branches[i].body);
                if (!block_terminated_) emit("br label %" + end_lbl);
            }

            if (!n.else_body.empty()) {
                emit_label(next_lbl);
                emit_stmts(n.else_body);
                if (!block_terminated_) emit("br label %" + end_lbl);
            }

            emit_label(end_lbl);
        } else if constexpr (std::is_same_v<T, WhileStmt>) {
            std::string cond_lbl = next_label("while.cond");
            std::string body_lbl = next_label("while.body");
            std::string end_lbl = next_label("while.end");

            emit("br label %" + cond_lbl);
            emit_label(cond_lbl);
            std::string cond = emit_expr(*n.cond);
            emit("br i1 " + cond + ", label %" + body_lbl + ", label %" + end_lbl);

            emit_label(body_lbl);
            loop_stack_.push_back({cond_lbl, end_lbl, try_depth_});
            emit_stmts(n.body);
            loop_stack_.pop_back();
            if (!block_terminated_) emit("br label %" + cond_lbl);

            emit_label(end_lbl);
        } else if constexpr (std::is_same_v<T, ForStmt>) {
            auto loop_var_ptr = [&](size_t idx) -> std::string {
                if (idx < n.resolved_var_globals.size() && !n.resolved_var_globals[idx].empty()) {
                    return n.resolved_var_globals[idx];
                }
                return var_ptr(n.var_names[idx]);
            };

            if (n.is_range_loop) {
                std::string vptr = loop_var_ptr(0);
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

                // Store loop index
                emit("store i64 " + start_v + ", ptr " + vptr);

                std::string cond_lbl = next_label("for.cond");
                std::string body_lbl = next_label("for.body");
                std::string step_lbl = next_label("for.step");
                std::string end_lbl = next_label("for.end");

                emit("br label %" + cond_lbl);
                emit_label(cond_lbl);
                std::string cur = next_reg("i");
                emit(cur + " = load i64, ptr " + vptr);
                // Handle both positive and negative steps:
                // (step > 0 && cur < stop) || (step < 0 && cur > stop)
                std::string pos_step = next_reg("spos");
                std::string neg_step = next_reg("sneg");
                std::string cmp_lt = next_reg("clt");
                std::string cmp_gt = next_reg("cgt");
                std::string ok_pos = next_reg("okp");
                std::string ok_neg = next_reg("okn");
                std::string keep_going = next_reg("keep");
                emit(pos_step + " = icmp sgt i64 " + step_v + ", 0");
                emit(neg_step + " = icmp slt i64 " + step_v + ", 0");
                emit(cmp_lt + " = icmp slt i64 " + cur + ", " + stop_v);
                emit(cmp_gt + " = icmp sgt i64 " + cur + ", " + stop_v);
                emit(ok_pos + " = and i1 " + pos_step + ", " + cmp_lt);
                emit(ok_neg + " = and i1 " + neg_step + ", " + cmp_gt);
                emit(keep_going + " = or i1 " + ok_pos + ", " + ok_neg);
                emit("br i1 " + keep_going + ", label %" + body_lbl + ", label %" + end_lbl);

                emit_label(body_lbl);
                loop_stack_.push_back({step_lbl, end_lbl, try_depth_});
                emit_stmts(n.body);
                loop_stack_.pop_back();
                if (!block_terminated_) emit("br label %" + step_lbl);

                emit_label(step_lbl);
                std::string cur2 = next_reg("i2");
                std::string nxt = next_reg("inxt");
                emit(cur2 + " = load i64, ptr " + vptr);
                emit(nxt + " = add i64 " + cur2 + ", " + step_v);
                emit("store i64 " + nxt + ", ptr " + vptr);
                emit("br label %" + cond_lbl);

                emit_label(end_lbl);
            } else {
                // Iterate over list[T], dict[K, V] (keys), str, or bytes
                std::string seq_ptr = emit_expr(*n.iterable);
                TypePtr iter_ty = n.iterable->inferred_type;
                bool is_str = (iter_ty->kind == TypeKind::Str);
                bool is_bytes = (iter_ty->kind == TypeKind::Bytes);
                if (iter_ty->kind == TypeKind::Set) {
                    std::string klist = next_reg("skeys");
                    emit(klist + " = call ptr @np_dict_keys(ptr " + seq_ptr + ")");
                    seq_ptr = klist;
                } else if (iter_ty->kind == TypeKind::Dict) {
                    if (n.var_names.size() == 2) {
                        std::string ilist = next_reg("ditems");
                        emit(ilist + " = call ptr @np_dict_items(ptr " + seq_ptr + ")");
                        seq_ptr = ilist;
                    } else {
                        std::string klist = next_reg("dkeys");
                        emit(klist + " = call ptr @np_dict_keys(ptr " + seq_ptr + ")");
                        seq_ptr = klist;
                    }
                }

                std::string idx_slot = next_reg("fidx");
                emit(idx_slot + " = alloca i64");
                emit("store i64 0, ptr " + idx_slot);

                std::string len_val = next_reg("flen");
                if (is_str) {
                    emit(len_val + " = call i64 @np_str_len(ptr " + seq_ptr + ")");
                } else if (is_bytes) {
                    emit(len_val + " = call i64 @np_bytes_len(ptr " + seq_ptr + ")");
                } else {
                    emit(len_val + " = call i64 @np_list_len(ptr " + seq_ptr + ")");
                }

                std::string cond_lbl = next_label("for.cond");
                std::string body_lbl = next_label("for.body");
                std::string step_lbl = next_label("for.step");
                std::string end_lbl = next_label("for.end");

                emit("br label %" + cond_lbl);
                emit_label(cond_lbl);
                std::string cur_idx = next_reg("idx");
                std::string cmp = next_reg("fcmp");
                emit(cur_idx + " = load i64, ptr " + idx_slot);
                emit(cmp + " = icmp slt i64 " + cur_idx + ", " + len_val);
                emit("br i1 " + cmp + ", label %" + body_lbl + ", label %" + end_lbl);

                emit_label(body_lbl);
                if (is_str) {
                    std::string ch = next_reg("ch");
                    emit(ch + " = call ptr @np_str_index(ptr " + seq_ptr + ", i64 " + cur_idx + ")");
                    emit("store ptr " + ch + ", ptr " + loop_var_ptr(0));
                } else if (is_bytes) {
                    std::string bval = next_reg("bval");
                    emit(bval + " = call i64 @np_bytes_get(ptr " + seq_ptr + ", i64 " + cur_idx + ")");
                    emit("store i64 " + bval + ", ptr " + loop_var_ptr(0));
                } else {
                    std::string raw = next_reg("elemraw");
                    emit(raw + " = call i64 @np_list_get(ptr " + seq_ptr + ", i64 " + cur_idx + ")");
                    std::string val = unpack_from_i64(raw, n.var_type);
                    if (n.var_names.size() == 1) {
                        emit("store " + llvm_type(n.var_type) + " " + val + ", ptr " + loop_var_ptr(0));
                    } else {
                        for (size_t j = 0; j < n.var_names.size(); ++j) {
                            std::string ep = next_reg("ftup_p");
                            std::string er = next_reg("ftup_r");
                            emit(ep + " = getelementptr inbounds i64, ptr " + val + ", i64 " + std::to_string(j));
                            emit(er + " = load i64, ptr " + ep);
                            std::string ev = unpack_from_i64(er, n.var_types[j]);
                            emit("store " + llvm_type(n.var_types[j]) + " " + ev + ", ptr " + loop_var_ptr(j));
                        }
                    }
                }

                loop_stack_.push_back({step_lbl, end_lbl, try_depth_});
                emit_stmts(n.body);
                loop_stack_.pop_back();
                if (!block_terminated_) emit("br label %" + step_lbl);

                emit_label(step_lbl);
                std::string idx2 = next_reg("idx2");
                std::string nxt = next_reg("idxn");
                emit(idx2 + " = load i64, ptr " + idx_slot);
                emit(nxt + " = add i64 " + idx2 + ", 1");
                emit("store i64 " + nxt + ", ptr " + idx_slot);
                emit("br label %" + cond_lbl);

                emit_label(end_lbl);
            }
        } else if constexpr (std::is_same_v<T, MatchStmt>) {
            std::string subj_val = emit_expr(*n.subject);
            TypePtr subj_ty = n.subject->inferred_type;
            std::string end_lbl = next_label("match.end");

            auto store_binding = [&](const std::string& bname, const std::string& val, const TypePtr& bty) {
                if (bname.empty()) return;
                std::string ptr = (bname[0] == '@') ? bname : var_ptr(bname);
                emit("store " + llvm_type(bty) + " " + val + ", ptr " + ptr);
            };

            for (size_t i = 0; i < n.arms.size(); ++i) {
                const auto& arm = n.arms[i];
                const MatchPattern& pat = arm.pattern;
                std::string arm_lbl = next_label("match.arm");
                bool is_last = (i + 1 == n.arms.size());
                std::string next_lbl = is_last ? end_lbl : next_label("match.next");

                if (!arm.alt_patterns.empty()) {
                    std::vector<const MatchPattern*> all_pats;
                    all_pats.push_back(&arm.pattern);
                    for (const auto& ap : arm.alt_patterns) all_pats.push_back(&ap);
                    for (size_t pi = 0; pi < all_pats.size(); ++pi) {
                        const MatchPattern& ap = *all_pats[pi];
                        bool last_p = (pi + 1 == all_pats.size());
                        std::string fail_lbl = last_p ? next_lbl : next_label("match.or");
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
                        if (ap.kind == PatternKind::IntLit) {
                            emit(cmp + " = icmp eq i64 " + vtm + ", " + std::to_string(ap.int_val));
                        } else if (ap.kind == PatternKind::IntRange) {
                            std::string rlo = next_reg("mrlo");
                            std::string rhi = next_reg("mrhi");
                            emit(rlo + " = icmp sge i64 " + vtm + ", " + std::to_string(ap.int_val));
                            emit(rhi + " = icmp " + std::string(ap.range_inclusive ? "sle" : "slt") + " i64 " + vtm + ", " + std::to_string(ap.range_end));
                            emit(cmp + " = and i1 " + rlo + ", " + rhi);
                        } else if (ap.kind == PatternKind::BoolLit) {
                            emit(cmp + " = icmp eq i1 " + vtm + ", " + (ap.bool_val ? "true" : "false"));
                        } else if (ap.kind == PatternKind::StrLit) {
                            emit(cmp + " = call i1 @np_str_eq(ptr " + vtm + ", ptr " + intern_string(ap.str_val) + ")");
                        } else if (ap.kind == PatternKind::EnumVariant) {
                            std::string tag = next_reg("mtag");
                            emit(tag + " = load i64, ptr " + vtm);
                            emit(cmp + " = icmp eq i64 " + tag + ", " + std::to_string(ap.resolved_tag));
                        } else {
                            emit(cmp + " = icmp eq i1 true, false");
                        }
                        emit("br i1 " + cmp + ", label %" + arm_lbl + ", label %" + fail_lbl);
                        if (!last_p) emit_label(fail_lbl);
                    }
                    emit_label(arm_lbl);
                    if (arm.guard) {
                        std::string gv = emit_expr(*arm.guard);
                        std::string gok = next_label("match.gok");
                        emit("br i1 " + gv + ", label %" + gok + ", label %" + next_lbl);
                        emit_label(gok);
                    }
                    emit_stmts(arm.body);
                    if (!block_terminated_) emit("br label %" + end_lbl);
                    if (!is_last) emit_label(next_lbl);
                    continue;
                }

                if (pat.kind == PatternKind::Wildcard ||
                    (pat.kind == PatternKind::BindVar && subj_ty->kind != TypeKind::Optional)) {
                    emit("br label %" + arm_lbl);
                    emit_label(arm_lbl);
                    if (pat.kind == PatternKind::BindVar) {
                        store_binding(pat.resolved_var_bind_name, subj_val, subj_ty);
                    }
                    if (arm.guard) {
                        std::string gv = emit_expr(*arm.guard);
                        std::string gok = next_label("match.gok");
                        emit("br i1 " + gv + ", label %" + gok + ", label %" + next_lbl);
                        emit_label(gok);
                        emit_stmts(arm.body);
                        if (!block_terminated_) emit("br label %" + end_lbl);
                        if (!is_last) emit_label(next_lbl);
                        continue;
                    }
                    emit_stmts(arm.body);
                    if (!block_terminated_) emit("br label %" + end_lbl);
                    break;
                }

                if (pat.kind == PatternKind::NoneLit) {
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
                } else {
                    std::string val_to_match = subj_val;
                    TypePtr match_ty = subj_ty;
                    if (subj_ty->kind == TypeKind::Optional) {
                        std::string not_null_lbl = next_label("mopt.nn");
                        std::string nn = next_reg("moptnn");
                        emit(nn + " = icmp ne ptr " + subj_val + ", null");
                        emit("br i1 " + nn + ", label %" + not_null_lbl + ", label %" + next_lbl);
                        emit_label(not_null_lbl);
                        val_to_match = emit_unbox_optional(subj_val, subj_ty->elem);
                        match_ty = subj_ty->elem;
                    }

                    if (pat.kind == PatternKind::IntLit) {
                        std::string cmp = next_reg("mint");
                        emit(cmp + " = icmp eq i64 " + val_to_match + ", " + std::to_string(pat.int_val));
                        emit("br i1 " + cmp + ", label %" + arm_lbl + ", label %" + next_lbl);
                        emit_label(arm_lbl);
                    } else if (pat.kind == PatternKind::IntRange) {
                        std::string rlo = next_reg("mrlo");
                        std::string rhi = next_reg("mrhi");
                        std::string cmp = next_reg("mrng");
                        emit(rlo + " = icmp sge i64 " + val_to_match + ", " + std::to_string(pat.int_val));
                        emit(rhi + " = icmp " + std::string(pat.range_inclusive ? "sle" : "slt") + " i64 " + val_to_match + ", " + std::to_string(pat.range_end));
                        emit(cmp + " = and i1 " + rlo + ", " + rhi);
                        emit("br i1 " + cmp + ", label %" + arm_lbl + ", label %" + next_lbl);
                        emit_label(arm_lbl);
                    } else if (pat.kind == PatternKind::BoolLit) {
                        std::string cmp = next_reg("mbool");
                        emit(cmp + " = icmp eq i1 " + val_to_match + ", " + (pat.bool_val ? "true" : "false"));
                        emit("br i1 " + cmp + ", label %" + arm_lbl + ", label %" + next_lbl);
                        emit_label(arm_lbl);
                    } else if (pat.kind == PatternKind::StrLit) {
                        std::string cmp = next_reg("mstr");
                        emit(cmp + " = call i1 @np_str_eq(ptr " + val_to_match + ", ptr " + intern_string(pat.str_val) + ")");
                        emit("br i1 " + cmp + ", label %" + arm_lbl + ", label %" + next_lbl);
                        emit_label(arm_lbl);
                    } else if (pat.kind == PatternKind::EnumVariant) {
                        std::string tag = next_reg("mtag");
                        std::string cmp = next_reg("meq");
                        emit(tag + " = load i64, ptr " + val_to_match);
                        emit(cmp + " = icmp eq i64 " + tag + ", " + std::to_string(pat.resolved_tag));
                        emit("br i1 " + cmp + ", label %" + arm_lbl + ", label %" + next_lbl);
                        emit_label(arm_lbl);

                        const TypedEnum* ten = enum_map_.at(pat.resolved_enum_name);
                        const TypedEnumVariant& tv = ten->variants[pat.resolved_tag];
                        for (size_t j = 0; j < pat.resolved_binding_names.size(); ++j) {
                            if (pat.resolved_binding_names[j].empty()) continue;
                            std::string ep = next_reg("mep");
                            std::string raw = next_reg("mer");
                            emit(ep + " = getelementptr inbounds i64, ptr " + val_to_match + ", i64 " + std::to_string(j + 1));
                            emit(raw + " = load i64, ptr " + ep);
                            std::string uv = unpack_from_i64(raw, tv.payload_types[j]);
                            store_binding(pat.resolved_binding_names[j], uv, tv.payload_types[j]);
                        }
                    } else if (pat.kind == PatternKind::Tuple) {
                        std::vector<std::string> elem_vals;
                        elem_vals.reserve(pat.tuple_elems.size());
                        for (size_t ti = 0; ti < pat.tuple_elems.size(); ++ti) {
                            std::string ep = next_reg("mtep");
                            std::string raw = next_reg("mter");
                            emit(ep + " = getelementptr inbounds i64, ptr " + val_to_match + ", i64 " + std::to_string(ti));
                            emit(raw + " = load i64, ptr " + ep);
                            std::string ev = unpack_from_i64(raw, match_ty->tuple_elems[ti]);
                            elem_vals.push_back(ev);
                            const MatchPattern& tep = pat.tuple_elems[ti];
                            if (tep.kind == PatternKind::Wildcard || tep.kind == PatternKind::BindVar) continue;
                            std::string cmp = next_reg("mtcmp");
                            if (tep.kind == PatternKind::IntLit) {
                                emit(cmp + " = icmp eq i64 " + ev + ", " + std::to_string(tep.int_val));
                            } else if (tep.kind == PatternKind::IntRange) {
                                std::string rlo = next_reg("mtrlo");
                                std::string rhi = next_reg("mtrhi");
                                emit(rlo + " = icmp sge i64 " + ev + ", " + std::to_string(tep.int_val));
                                emit(rhi + " = icmp " + std::string(tep.range_inclusive ? "sle" : "slt") + " i64 " + ev + ", " + std::to_string(tep.range_end));
                                emit(cmp + " = and i1 " + rlo + ", " + rhi);
                            } else if (tep.kind == PatternKind::BoolLit) {
                                emit(cmp + " = icmp eq i1 " + ev + ", " + (tep.bool_val ? "true" : "false"));
                            } else if (tep.kind == PatternKind::StrLit) {
                                emit(cmp + " = call i1 @np_str_eq(ptr " + ev + ", ptr " + intern_string(tep.str_val) + ")");
                            } else if (tep.kind == PatternKind::NoneLit) {
                                emit(cmp + " = icmp eq ptr " + ev + ", null");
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
                                store_binding(tep.resolved_var_bind_name, elem_vals[ti], match_ty->tuple_elems[ti]);
                            }
                        }
                    }
                }

                if (arm.guard) {
                    std::string gv = emit_expr(*arm.guard);
                    std::string gok = next_label("match.gok");
                    emit("br i1 " + gv + ", label %" + gok + ", label %" + next_lbl);
                    emit_label(gok);
                }
                emit_stmts(arm.body);
                if (!block_terminated_) emit("br label %" + end_lbl);
                if (!is_last) emit_label(next_lbl);
            }

            emit_label(end_lbl);
        } else if constexpr (std::is_same_v<T, RaiseStmt>) {
            std::string msg = n.expr ? emit_expr(*n.expr) : intern_string("RuntimeError");
            emit("call void @np_throw(ptr " + msg + ")");
            emit("unreachable");
            block_terminated_ = true;
        } else if constexpr (std::is_same_v<T, TryStmt>) {
            std::string body_lbl = next_label("try.body");
            std::string catch_lbl = next_label("try.catch");
            std::string end_lbl = next_label("try.end");

            std::string jbuf = next_reg("jbuf");
            emit(jbuf + " = call ptr @np_try_push()");
            std::string sj = next_reg("sj");
            if (is_windows_target_) {
                std::string fa = next_reg("fa");
                emit(fa + " = call ptr @llvm.frameaddress.p0(i32 0)");
                emit(sj + " = call i32 @_setjmp(ptr " + jbuf + ", ptr " + fa + ") #0");
            } else {
                emit(sj + " = call i32 @setjmp(ptr " + jbuf + ") #0");
            }
            std::string ok = next_reg("tryok");
            emit(ok + " = icmp eq i32 " + sj + ", 0");
            emit("br i1 " + ok + ", label %" + body_lbl + ", label %" + catch_lbl);

            emit_label(body_lbl);
            try_depth_++;
            emit_stmts(n.try_body);
            try_depth_--;
            bool body_term = block_terminated_;
            if (!body_term) {
                emit("call void @np_try_pop()");
                emit("br label %" + end_lbl);
            }

            emit_label(catch_lbl);
            if (!n.resolved_catch_local.empty()) {
                std::string err_msg = next_reg("catch_err");
                emit(err_msg + " = call ptr @np_get_error()");
                std::string ep = (n.resolved_catch_local[0] == '@')
                    ? n.resolved_catch_local
                    : var_ptr(n.resolved_catch_local);
                emit("store ptr " + err_msg + ", ptr " + ep);
            }
            emit_stmts(n.catch_body);
            bool catch_term = block_terminated_;
            if (!catch_term) {
                emit("br label %" + end_lbl);
            }

            if (!body_term || !catch_term) {
                emit_label(end_lbl);
            } else {
                block_terminated_ = true;
            }
        } else if constexpr (std::is_same_v<T, GlobalStmt> || std::is_same_v<T, TraitDecl>) {
            // Resolved in TypeChecker; no runtime code needed
        } else if constexpr (std::is_same_v<T, DeferStmt>) {
            if (n.stmt) {
                defer_stack_.push_back(n.stmt.get());
            }
        } else if constexpr (std::is_same_v<T, WithStmt>) {
            std::string val = emit_expr(*n.expr);
            std::string slot = var_ptr(n.var_name);
            emit("store " + llvm_type(n.var_type) + " " + val + ", ptr " + slot);

            size_t base_depth = defer_stack_.size();
            if (n.close_stmt) {
                defer_stack_.push_back(n.close_stmt.get());
            }
            emit_stmts(n.body);
            if (!block_terminated_) {
                emit_defers_down_to(base_depth);
            }
            defer_stack_.resize(base_depth);
        }
    }, stmt.node);
}


} // namespace newpy
