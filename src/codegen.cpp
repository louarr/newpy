#include "codegen.hpp"
#include "toolchain.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iomanip>

namespace newpy {

static std::string escape_md_string(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else out.push_back(c);
    }
    return out;
}

std::string CodeGen::llvm_type(const TypePtr& t) const {
    if (!t) return "void";
    switch (t->kind) {
        case TypeKind::Int: return "i64";
        case TypeKind::Float: return "double";
        case TypeKind::Bool: return "i1";
        case TypeKind::Str: return "ptr";
        case TypeKind::Void: return "void";
        case TypeKind::Ptr: return "ptr";
        case TypeKind::Bytes: return "ptr";
        case TypeKind::List: return "ptr";
        case TypeKind::Set: return "ptr";
        case TypeKind::Dict: return "ptr";
        case TypeKind::Tuple: return "ptr";
        case TypeKind::Class: return "ptr";
        case TypeKind::Struct: return "ptr";
        case TypeKind::FixedArray: return "ptr";
        case TypeKind::Optional: return "ptr";
        case TypeKind::Enum: return "ptr";
        case TypeKind::Func: return "ptr";
        case TypeKind::TypeVar: return "i64";
    }
    return "void";
}

std::string CodeGen::llvm_zero(const TypePtr& t) const {
    if (!t) return "0";
    switch (t->kind) {
        case TypeKind::Int: return "0";
        case TypeKind::Float: return "0.0";
        case TypeKind::Bool: return "false";
        case TypeKind::Str:
        case TypeKind::Ptr:
        case TypeKind::Bytes:
        case TypeKind::List:
        case TypeKind::Set:
        case TypeKind::Dict:
        case TypeKind::Tuple:
        case TypeKind::Class:
        case TypeKind::Struct:
        case TypeKind::FixedArray:
        case TypeKind::Optional:
        case TypeKind::Enum:
        case TypeKind::Func:
            return "null";
        default: return "0";
    }
}

std::string CodeGen::ffi_llvm_type(FfiType t) const {
    switch (t) {
        case FfiType::I8:
        case FfiType::U8: return "i8";
        case FfiType::I16:
        case FfiType::U16: return "i16";
        case FfiType::I32:
        case FfiType::U32: return "i32";
        case FfiType::I64:
        case FfiType::U64:
        case FfiType::None: return "i64";
        case FfiType::F32: return "float";
        case FfiType::F64: return "double";
        case FfiType::Bool: return "i1";
        case FfiType::Str:
        case FfiType::Struct:
        case FfiType::Ptr: return "ptr";
        case FfiType::Void: return "void";
    }
    return "i64";
}

std::string CodeGen::ffi_struct_field_llvm_type(const TypedStructField& sf) const {
    std::string elem_ty;
    if (sf.ffi_kind == FfiType::Struct) {
        elem_ty = "%struct." + sf.sub_struct_key;
    } else if (sf.ffi_kind == FfiType::Bool) {
        elem_ty = "i8";
    } else {
        elem_ty = ffi_llvm_type(sf.ffi_kind);
    }
    if (sf.array_size > 0) {
        return "[" + std::to_string(sf.array_size) + " x " + elem_ty + "]";
    }
    return elem_ty;
}

std::string CodeGen::ffi_struct_reg_type(size_t sz) const {
    if (sz == 1) return "i8";
    if (sz == 2) return "i16";
    if (sz == 4) return "i32";
    if (sz == 8) return "i64";
    return "";
}

bool CodeGen::ffi_needs_sret(const FfiTypeSpec& spec) const {
    if (spec.kind != FfiType::Struct) return false;
    const TypedStruct* ts = struct_map_.at(spec.struct_key);
    return ffi_struct_reg_type(ts->byte_size).empty();
}

std::string CodeGen::ffi_param_llvm_type(const FfiTypeSpec& spec) const {
    if (spec.kind == FfiType::Struct) {
        const TypedStruct* ts = struct_map_.at(spec.struct_key);
        std::string reg = ffi_struct_reg_type(ts->byte_size);
        return reg.empty() ? "ptr" : reg;
    }
    return ffi_llvm_type(spec.kind);
}

std::string CodeGen::ffi_ret_llvm_type(const FfiTypeSpec& spec) const {
    if (spec.kind == FfiType::Struct) {
        const TypedStruct* ts = struct_map_.at(spec.struct_key);
        std::string reg = ffi_struct_reg_type(ts->byte_size);
        return reg.empty() ? "void" : reg;
    }
    return ffi_llvm_type(spec.kind);
}

std::string CodeGen::ffi_llvm_cc(CallingConv cc) const {
    const bool is_x64 = (target_triple_.rfind("x86_64", 0) == 0);
    switch (cc) {
        case CallingConv::C:
            return "";
        case CallingConv::Stdcall:
            if (!is_windows_target_) return "";
            return is_x64 ? "win64cc" : "x86_stdcallcc";
        case CallingConv::Fastcall:
            if (!is_windows_target_) return "";
            return is_x64 ? "win64cc" : "x86_fastcallcc";
        case CallingConv::Vectorcall:
            return "x86_vectorcallcc";
        case CallingConv::Win64:
            return "win64cc";
        case CallingConv::SysV64:
            return "x86_64_sysvcc";
    }
    return "";
}

std::string CodeGen::ffi_cc_prefix(CallingConv cc) const {
    std::string name = ffi_llvm_cc(cc);
    return name.empty() ? "" : (name + " ");
}


std::string CodeGen::format_double(double v) const {
    if (!std::isfinite(v)) {
        uint64_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        char buf[32];
        std::snprintf(buf, sizeof(buf), "0x%016llX", static_cast<unsigned long long>(bits));
        return buf;
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.17e", v);
    return buf;
}

std::string CodeGen::next_reg(const std::string& hint) {
    return "%" + hint + "." + std::to_string(reg_counter_++);
}

std::string CodeGen::next_label(const std::string& hint) {
    return hint + "." + std::to_string(label_counter_++);
}

void CodeGen::emit_label(const std::string& label) {
    body_out_ << label << ":\n";
    current_block_ = label;
    block_terminated_ = false;
    last_trace_line_ = -1;
}

void CodeGen::emit(const std::string& line) {
    if (block_terminated_) return;
    body_out_ << "  " << line;
    if (cg_opts_.debug_info && current_dbg_loc_id_ >= 0) {
        body_out_ << ", !dbg !" << current_dbg_loc_id_;
    }
    body_out_ << "\n";
}

int CodeGen::get_or_create_di_file(const std::string& filepath) {
    std::string key = filepath.empty() ? "<module>" : filepath;
    auto it = di_file_cache_.find(key);
    if (it != di_file_cache_.end()) return it->second;

    std::string fname = key;
    std::string dir = ".";
    if (key != "<module>") {
        std::filesystem::path p(key);
        if (p.has_filename()) fname = p.filename().string();
        if (p.has_parent_path() && !p.parent_path().empty()) {
            dir = p.parent_path().string();
        }
    }
    int id = next_md_id_++;
    dbg_metadata_lines_.push_back(
        "!" + std::to_string(id) + " = !DIFile(filename: \"" + escape_md_string(fname) +
        "\", directory: \"" + escape_md_string(dir) + "\")"
    );
    di_file_cache_[key] = id;
    return id;
}

int CodeGen::create_di_subprogram(
    const std::string& name,
    const std::string& linkage_name,
    const SourceLoc& loc
) {
    std::string fpath = !loc.file.empty() ? loc.file : cg_opts_.source_file;
    int file_id = get_or_create_di_file(fpath);
    int line = (loc.line > 0) ? loc.line : 1;
    int id = next_md_id_++;
    dbg_metadata_lines_.push_back(
        "!" + std::to_string(id) + " = distinct !DISubprogram(name: \"" + escape_md_string(name) +
        "\", linkageName: \"" + escape_md_string(linkage_name) +
        "\", scope: !" + std::to_string(file_id) +
        ", file: !" + std::to_string(file_id) +
        ", line: " + std::to_string(line) +
        ", type: !" + std::to_string(sub_type_md_id_) +
        ", scopeLine: " + std::to_string(line) +
        ", spFlags: DISPFlagDefinition, unit: !" + std::to_string(cu_md_id_) + ")"
    );
    return id;
}

int CodeGen::get_or_create_di_loc(int line, int col, int scope_id) {
    int safe_line = (line > 0) ? line : 1;
    int safe_col = (col > 0) ? col : 1;
    std::string key = std::to_string(scope_id) + ":" + std::to_string(safe_line) + ":" + std::to_string(safe_col);
    auto it = di_loc_cache_.find(key);
    if (it != di_loc_cache_.end()) return it->second;

    int id = next_md_id_++;
    dbg_metadata_lines_.push_back(
        "!" + std::to_string(id) + " = !DILocation(line: " + std::to_string(safe_line) +
        ", column: " + std::to_string(safe_col) +
        ", scope: !" + std::to_string(scope_id) + ")"
    );
    di_loc_cache_[key] = id;
    return id;
}

int CodeGen::get_di_type(const TypePtr& t) const {
    if (!t) return di_type_i64_;
    TypePtr r = t;
    if (r->kind == TypeKind::Float) return di_type_f64_;
    if (r->kind == TypeKind::Bool) return di_type_bool_;
    if (r->kind == TypeKind::Int) return di_type_i64_;
    return di_type_ptr_;
}

void CodeGen::emit_dbg_local_var(const std::string& name, const std::string& slot, const TypePtr& t, int line, int arg_idx) {
    if (!cg_opts_.debug_info || current_sp_md_id_ < 0 || cu_file_md_id_ < 0) return;
    int var_id = next_md_id_++;
    int safe_line = line > 0 ? line : 1;
    std::ostringstream oss;
    oss << "!" << var_id << " = !DILocalVariable(name: \"" << escape_md_string(name) << "\"";
    if (arg_idx > 0) oss << ", arg: " << arg_idx;
    oss << ", scope: !" << current_sp_md_id_
        << ", file: !" << cu_file_md_id_
        << ", line: " << safe_line
        << ", type: !" << get_di_type(t) << ")";
    dbg_metadata_lines_.push_back(oss.str());
    emit("call void @llvm.dbg.declare(metadata ptr " + slot + ", metadata !" + std::to_string(var_id) + ", metadata !DIExpression())");
}

std::string CodeGen::intern_string(const std::string& s) {
    auto it = string_intern_.find(s);
    if (it != string_intern_.end()) return it->second;
    std::string gname = "@.str." + std::to_string(string_literals_.size());
    string_literals_.push_back({gname, s});
    string_intern_[s] = gname;
    return gname;
}

std::string CodeGen::var_ptr(const std::string& name) const {
    auto it = local_ptrs_.find(name);
    if (it != local_ptrs_.end()) return it->second;
    return "@np_glob_" + name;
}

TypePtr CodeGen::var_type(const std::string& name) const {
    auto it = local_types_.find(name);
    if (it != local_types_.end()) return it->second;
    return global_types_.at(name);
}

std::string CodeGen::pack_to_i64(const std::string& val, const TypePtr& ty) {
    switch (ty->kind) {
        case TypeKind::Int:
            return val;
        case TypeKind::Float: {
            std::string r = next_reg("pack");
            emit(r + " = bitcast double " + val + " to i64");
            return r;
        }
        case TypeKind::Bool: {
            std::string r = next_reg("pack");
            emit(r + " = zext i1 " + val + " to i64");
            return r;
        }
        case TypeKind::Str:
        case TypeKind::Ptr:
        case TypeKind::Bytes:
        case TypeKind::List:
        case TypeKind::Set:
        case TypeKind::Dict:
        case TypeKind::Tuple:
        case TypeKind::Class:
        case TypeKind::Struct:
        case TypeKind::FixedArray:
        case TypeKind::Optional:
        case TypeKind::Enum:
        case TypeKind::Func: {
            std::string r = next_reg("pack");
            emit(r + " = ptrtoint ptr " + val + " to i64");
            return r;
        }
        default:
            return "0";
    }
}

std::string CodeGen::unpack_from_i64(const std::string& raw, const TypePtr& ty) {
    switch (ty->kind) {
        case TypeKind::Int:
            return raw;
        case TypeKind::Float: {
            std::string r = next_reg("unpack");
            emit(r + " = bitcast i64 " + raw + " to double");
            return r;
        }
        case TypeKind::Bool: {
            std::string r = next_reg("unpack");
            emit(r + " = trunc i64 " + raw + " to i1");
            return r;
        }
        case TypeKind::Str:
        case TypeKind::Ptr:
        case TypeKind::Bytes:
        case TypeKind::List:
        case TypeKind::Set:
        case TypeKind::Dict:
        case TypeKind::Tuple:
        case TypeKind::Class:
        case TypeKind::Struct:
        case TypeKind::FixedArray:
        case TypeKind::Optional:
        case TypeKind::Enum:
        case TypeKind::Func: {
            std::string r = next_reg("unpack");
            emit(r + " = inttoptr i64 " + raw + " to ptr");
            return r;
        }
        default:
            return "0";
    }
}

std::string CodeGen::emit_box_optional(const std::string& val, const TypePtr& inner_ty) {
    std::string p = next_reg("optbox");
    emit(p + " = call ptr @np_alloc(i64 8)");
    std::string pk = pack_to_i64(val, inner_ty);
    emit("store i64 " + pk + ", ptr " + p);
    return p;
}

std::string CodeGen::emit_unbox_optional(const std::string& opt_ptr, const TypePtr& inner_ty) {
    std::string raw = next_reg("optu_raw");
    emit(raw + " = load i64, ptr " + opt_ptr);
    return unpack_from_i64(raw, inner_ty);
}

std::string CodeGen::emit_box_closure(const std::string& fn_sym, const std::string& env_ptr) {
    std::string cptr = next_reg("clos");
    emit(cptr + " = call ptr @np_alloc(i64 16)");
    emit("store ptr @" + fn_sym + ", ptr " + cptr);
    std::string eslot = next_reg("clos_envp");
    emit(eslot + " = getelementptr inbounds ptr, ptr " + cptr + ", i64 1");
    emit("store ptr " + env_ptr + ", ptr " + eslot);
    return cptr;
}

std::pair<std::string, std::string> CodeGen::emit_extract_closure(const std::string& closure_ptr) {
    std::string fn_ptr = next_reg("fnptr");
    emit(fn_ptr + " = load ptr, ptr " + closure_ptr);
    std::string env_slot = next_reg("envslot");
    emit(env_slot + " = getelementptr inbounds ptr, ptr " + closure_ptr + ", i64 1");
    std::string env_ptr = next_reg("envptr");
    emit(env_ptr + " = load ptr, ptr " + env_slot);
    return {fn_ptr, env_ptr};
}

std::string CodeGen::to_double(const std::string& val, const TypePtr& ty) {
    if (ty->kind == TypeKind::Float) return val;
    std::string r = next_reg("itof");
    emit(r + " = sitofp i64 " + val + " to double");
    return r;
}

int CodeGen::dict_key_kind(const TypePtr& key_ty) const {
    if (!key_ty) return 0;
    if (key_ty->kind == TypeKind::Float) return 1;
    if (key_ty->kind == TypeKind::Str) return 2;
    return 0; // Int or Bool
}

std::string CodeGen::emit_to_string(const std::string& val, const TypePtr& ty) {
    if (!ty) return intern_string("");
    switch (ty->kind) {
        case TypeKind::Str:
            return val;
        case TypeKind::Int: {
            std::string r = next_reg("str");
            emit(r + " = call ptr @np_int_to_str(i64 " + val + ")");
            return r;
        }
        case TypeKind::Float: {
            std::string r = next_reg("str");
            emit(r + " = call ptr @np_float_to_str(double " + val + ")");
            return r;
        }
        case TypeKind::Bool: {
            std::string r = next_reg("str");
            emit(r + " = call ptr @np_bool_to_str(i1 " + val + ")");
            return r;
        }
        case TypeKind::Class: {
            const TypedClass* tcls = class_map_.at(ty->class_name);
            if (!tcls->str_symbol.empty()) {
                std::string r = next_reg("cstr");
                emit(r + " = call ptr @" + tcls->str_symbol + "(ptr " + val + ")");
                return r;
            }
            return intern_string("<" + tcls->display_name + " object>");
        }
        case TypeKind::List: {
            std::string acc_slot = next_reg("lstr_acc");
            emit(acc_slot + " = alloca ptr");
            emit("store ptr " + intern_string("[") + ", ptr " + acc_slot);

            std::string len = next_reg("lslen");
            emit(len + " = call i64 @np_list_len(ptr " + val + ")");
            std::string islot = next_reg("lsi");
            emit(islot + " = alloca i64");
            emit("store i64 0, ptr " + islot);

            std::string cond_lbl = next_label("lstr.cond");
            std::string body_lbl = next_label("lstr.body");
            std::string comma_lbl = next_label("lstr.comma");
            std::string elem_lbl = next_label("lstr.elem");
            std::string end_lbl = next_label("lstr.end");

            emit("br label %" + cond_lbl);
            emit_label(cond_lbl);
            std::string ci = next_reg("lsci");
            std::string cmp = next_reg("lscmp");
            emit(ci + " = load i64, ptr " + islot);
            emit(cmp + " = icmp slt i64 " + ci + ", " + len);
            emit("br i1 " + cmp + ", label %" + body_lbl + ", label %" + end_lbl);

            emit_label(body_lbl);
            std::string gt0 = next_reg("lsgt0");
            emit(gt0 + " = icmp sgt i64 " + ci + ", 0");
            emit("br i1 " + gt0 + ", label %" + comma_lbl + ", label %" + elem_lbl);

            emit_label(comma_lbl);
            std::string cur_c = next_reg("lscurc");
            std::string with_c = next_reg("lswcomma");
            emit(cur_c + " = load ptr, ptr " + acc_slot);
            emit(with_c + " = call ptr @np_str_concat(ptr " + cur_c + ", ptr " + intern_string(", ") + ")");
            emit("store ptr " + with_c + ", ptr " + acc_slot);
            emit("br label %" + elem_lbl);

            emit_label(elem_lbl);
            std::string raw = next_reg("lsraw");
            emit(raw + " = call i64 @np_list_get(ptr " + val + ", i64 " + ci + ")");
            std::string ev = unpack_from_i64(raw, ty->elem);
            std::string es = emit_to_string(ev, ty->elem);
            std::string cur_e = next_reg("lscure");
            std::string with_e = next_reg("lswelem");
            emit(cur_e + " = load ptr, ptr " + acc_slot);
            emit(with_e + " = call ptr @np_str_concat(ptr " + cur_e + ", ptr " + es + ")");
            emit("store ptr " + with_e + ", ptr " + acc_slot);
            std::string nxt = next_reg("lsnxt");
            emit(nxt + " = add i64 " + ci + ", 1");
            emit("store i64 " + nxt + ", ptr " + islot);
            emit("br label %" + cond_lbl);

            emit_label(end_lbl);
            std::string cur_end = next_reg("lscurend");
            std::string res = next_reg("lstr");
            emit(cur_end + " = load ptr, ptr " + acc_slot);
            emit(res + " = call ptr @np_str_concat(ptr " + cur_end + ", ptr " + intern_string("]") + ")");
            return res;
        }
        case TypeKind::Dict: {
            std::string acc_slot = next_reg("dstr_acc");
            emit(acc_slot + " = alloca ptr");
            emit("store ptr " + intern_string("{") + ", ptr " + acc_slot);

            std::string keys = next_reg("dkeys");
            std::string vals = next_reg("dvals");
            std::string len = next_reg("dslen");
            emit(keys + " = call ptr @np_dict_keys(ptr " + val + ")");
            emit(vals + " = call ptr @np_dict_values(ptr " + val + ")");
            emit(len + " = call i64 @np_list_len(ptr " + keys + ")");
            std::string islot = next_reg("dsi");
            emit(islot + " = alloca i64");
            emit("store i64 0, ptr " + islot);

            std::string cond_lbl = next_label("dstr.cond");
            std::string body_lbl = next_label("dstr.body");
            std::string comma_lbl = next_label("dstr.comma");
            std::string elem_lbl = next_label("dstr.elem");
            std::string end_lbl = next_label("dstr.end");

            emit("br label %" + cond_lbl);
            emit_label(cond_lbl);
            std::string ci = next_reg("dsci");
            std::string cmp = next_reg("dscmp");
            emit(ci + " = load i64, ptr " + islot);
            emit(cmp + " = icmp slt i64 " + ci + ", " + len);
            emit("br i1 " + cmp + ", label %" + body_lbl + ", label %" + end_lbl);

            emit_label(body_lbl);
            std::string gt0 = next_reg("dsgt0");
            emit(gt0 + " = icmp sgt i64 " + ci + ", 0");
            emit("br i1 " + gt0 + ", label %" + comma_lbl + ", label %" + elem_lbl);

            emit_label(comma_lbl);
            std::string cur_c = next_reg("dscurc");
            std::string with_c = next_reg("dswcomma");
            emit(cur_c + " = load ptr, ptr " + acc_slot);
            emit(with_c + " = call ptr @np_str_concat(ptr " + cur_c + ", ptr " + intern_string(", ") + ")");
            emit("store ptr " + with_c + ", ptr " + acc_slot);
            emit("br label %" + elem_lbl);

            emit_label(elem_lbl);
            std::string raw_k = next_reg("dsrk");
            std::string raw_v = next_reg("dsrv");
            emit(raw_k + " = call i64 @np_list_get(ptr " + keys + ", i64 " + ci + ")");
            emit(raw_v + " = call i64 @np_list_get(ptr " + vals + ", i64 " + ci + ")");
            std::string kv = unpack_from_i64(raw_k, ty->key_type);
            std::string vv = unpack_from_i64(raw_v, ty->val_type);
            std::string ks = emit_to_string(kv, ty->key_type);
            std::string vs = emit_to_string(vv, ty->val_type);

            std::string cur_e = next_reg("dscure");
            std::string s1 = next_reg("dss1");
            std::string s2 = next_reg("dss2");
            std::string s3 = next_reg("dss3");
            emit(cur_e + " = load ptr, ptr " + acc_slot);
            emit(s1 + " = call ptr @np_str_concat(ptr " + cur_e + ", ptr " + ks + ")");
            emit(s2 + " = call ptr @np_str_concat(ptr " + s1 + ", ptr " + intern_string(": ") + ")");
            emit(s3 + " = call ptr @np_str_concat(ptr " + s2 + ", ptr " + vs + ")");
            emit("store ptr " + s3 + ", ptr " + acc_slot);

            std::string nxt = next_reg("dsnxt");
            emit(nxt + " = add i64 " + ci + ", 1");
            emit("store i64 " + nxt + ", ptr " + islot);
            emit("br label %" + cond_lbl);

            emit_label(end_lbl);
            std::string cur_end = next_reg("dscurend");
            std::string res = next_reg("dstr");
            emit(cur_end + " = load ptr, ptr " + acc_slot);
            emit(res + " = call ptr @np_str_concat(ptr " + cur_end + ", ptr " + intern_string("}") + ")");
            return res;
        }
        case TypeKind::Tuple: {
            std::string acc = intern_string("(");
            for (size_t i = 0; i < ty->tuple_elems.size(); ++i) {
                if (i > 0) {
                    std::string c = next_reg("tcat");
                    emit(c + " = call ptr @np_str_concat(ptr " + acc + ", ptr " + intern_string(", ") + ")");
                    acc = c;
                }
                std::string ep = next_reg("telem_p");
                std::string raw = next_reg("telem_r");
                emit(ep + " = getelementptr inbounds i64, ptr " + val + ", i64 " + std::to_string(i));
                emit(raw + " = load i64, ptr " + ep);
                std::string ev = unpack_from_i64(raw, ty->tuple_elems[i]);
                std::string es = emit_to_string(ev, ty->tuple_elems[i]);
                std::string joined = next_reg("tjoin");
                emit(joined + " = call ptr @np_str_concat(ptr " + acc + ", ptr " + es + ")");
                acc = joined;
            }
            std::string tail = (ty->tuple_elems.size() == 1) ? ",)" : ")";
            std::string res = next_reg("tstr");
            emit(res + " = call ptr @np_str_concat(ptr " + acc + ", ptr " + intern_string(tail) + ")");
            return res;
        }
        case TypeKind::Optional: {
            std::string res_slot = next_reg("optstr_res");
            emit(res_slot + " = alloca ptr");
            std::string is_null = next_reg("optisnull");
            emit(is_null + " = icmp eq ptr " + val + ", null");
            std::string null_lbl = next_label("optstr.null");
            std::string some_lbl = next_label("optstr.some");
            std::string end_lbl = next_label("optstr.end");
            emit("br i1 " + is_null + ", label %" + null_lbl + ", label %" + some_lbl);

            emit_label(null_lbl);
            emit("store ptr " + intern_string("None") + ", ptr " + res_slot);
            emit("br label %" + end_lbl);

            emit_label(some_lbl);
            std::string iv = emit_unbox_optional(val, ty->elem);
            std::string is = emit_to_string(iv, ty->elem);
            emit("store ptr " + is + ", ptr " + res_slot);
            emit("br label %" + end_lbl);

            emit_label(end_lbl);
            std::string res = next_reg("optstr");
            emit(res + " = load ptr, ptr " + res_slot);
            return res;
        }
        case TypeKind::Enum: {
            const TypedEnum* ten = enum_map_.at(ty->enum_name);
            std::string r = next_reg("estr");
            if (!ten->str_symbol.empty()) {
                emit(r + " = call ptr @" + ten->str_symbol + "(ptr " + val + ")");
            } else {
                emit(r + " = call ptr @__np_enum_str_" + ty->enum_name + "(ptr " + val + ")");
            }
            return r;
        }
        case TypeKind::Struct: {
            const TypedStruct* ts = struct_map_.at(ty->struct_name);
            std::string r = next_reg("sstr");
            if (!ts->str_symbol.empty()) {
                emit(r + " = call ptr @" + ts->str_symbol + "(ptr " + val + ")");
            } else {
                emit(r + " = call ptr @__np_struct_str_" + ty->struct_name + "(ptr " + val + ")");
            }
            return r;
        }
        case TypeKind::FixedArray: {
            std::string elem_llvm;
            if (ty->ffi_elem == FfiType::Struct) elem_llvm = "%struct." + ty->elem_struct_key;
            else if (ty->ffi_elem == FfiType::Bool) elem_llvm = "i8";
            else elem_llvm = ffi_llvm_type(ty->ffi_elem);
            std::string acc = intern_string("[");
            for (int64_t i = 0; i < ty->array_size; ++i) {
                if (i > 0) {
                    std::string c = next_reg("fcomma");
                    emit(c + " = call ptr @np_str_concat(ptr " + acc + ", ptr " + intern_string(", ") + ")");
                    acc = c;
                }
                std::string ep = next_reg("fa_sp");
                emit(ep + " = getelementptr inbounds [" + std::to_string(ty->array_size) + " x " + elem_llvm +
                     "], ptr " + val + ", i64 0, i64 " + std::to_string(i));
                std::string ev = emit_fixed_elem_load(ep, ty->ffi_elem, ty->elem_struct_key);
                std::string es = emit_to_string(ev, ty->elem);
                std::string nxt = next_reg("fcat");
                emit(nxt + " = call ptr @np_str_concat(ptr " + acc + ", ptr " + es + ")");
                acc = nxt;
            }
            std::string fin = next_reg("fend");
            emit(fin + " = call ptr @np_str_concat(ptr " + acc + ", ptr " + intern_string("]") + ")");
            return fin;
        }
        case TypeKind::Func:
            return intern_string("<function>");
        case TypeKind::Ptr: {
            std::string pi = next_reg("pi");
            emit(pi + " = ptrtoint ptr " + val + " to i64");
            std::string ps = next_reg("pstr");
            emit(ps + " = call ptr @np_int_to_str(i64 " + pi + ")");
            return ps;
        }
        case TypeKind::Bytes: {
            std::string bs = next_reg("bstr");
            emit(bs + " = call ptr @np_bytes_to_repr(ptr " + val + ")");
            return bs;
        }
        default:
            return intern_string("");
    }
}

std::string CodeGen::emit_value_eq(const std::string& lhs, const std::string& rhs, const TypePtr& ty) {
    if (ty->kind == TypeKind::Optional) {
        std::string res_slot = next_reg("oeq_res");
        emit(res_slot + " = alloca i1");
        emit("store i1 false, ptr " + res_slot);

        std::string lnull = next_reg("oln");
        std::string rnull = next_reg("orn");
        std::string both_null = next_reg("obn");
        std::string any_null = next_reg("oan");
        emit(lnull + " = icmp eq ptr " + lhs + ", null");
        emit(rnull + " = icmp eq ptr " + rhs + ", null");
        emit(both_null + " = and i1 " + lnull + ", " + rnull);
        emit(any_null + " = or i1 " + lnull + ", " + rnull);

        std::string same_null_lbl = next_label("oeq.nulls");
        std::string chk_any_lbl = next_label("oeq.chkany");
        std::string both_some_lbl = next_label("oeq.some");
        std::string end_lbl = next_label("oeq.end");

        emit("br i1 " + both_null + ", label %" + same_null_lbl + ", label %" + chk_any_lbl);
        emit_label(same_null_lbl);
        emit("store i1 true, ptr " + res_slot);
        emit("br label %" + end_lbl);

        emit_label(chk_any_lbl);
        emit("br i1 " + any_null + ", label %" + end_lbl + ", label %" + both_some_lbl);

        emit_label(both_some_lbl);
        std::string lv = emit_unbox_optional(lhs, ty->elem);
        std::string rv = emit_unbox_optional(rhs, ty->elem);
        std::string ieq = emit_value_eq(lv, rv, ty->elem);
        emit("store i1 " + ieq + ", ptr " + res_slot);
        emit("br label %" + end_lbl);

        emit_label(end_lbl);
        std::string res = next_reg("oeq");
        emit(res + " = load i1, ptr " + res_slot);
        return res;
    }
    if (ty->kind == TypeKind::Enum) {
        const TypedEnum* ten = enum_map_.at(ty->enum_name);
        std::string r = next_reg("eeq");
        if (!ten->eq_symbol.empty()) {
            emit(r + " = call i1 @" + ten->eq_symbol + "(ptr " + lhs + ", ptr " + rhs + ")");
        } else {
            emit(r + " = call i1 @__np_enum_eq_" + ty->enum_name + "(ptr " + lhs + ", ptr " + rhs + ")");
        }
        return r;
    }
    if (ty->kind == TypeKind::Bytes) {
        std::string r = next_reg("beq");
        emit(r + " = call i1 @np_bytes_eq(ptr " + lhs + ", ptr " + rhs + ")");
        return r;
    }
    if (ty->kind == TypeKind::List) {
        std::string res_slot = next_reg("leq_res");
        emit(res_slot + " = alloca i1");
        emit("store i1 false, ptr " + res_slot);

        std::string same_ptr = next_reg("lsame");
        std::string same_lbl = next_label("leq.same");
        std::string cmp_lbl = next_label("leq.cmp");
        std::string null_lbl = next_label("leq.nonnull");
        std::string len_lbl = next_label("leq.len");
        std::string loop_cond = next_label("leq.cond");
        std::string loop_body = next_label("leq.body");
        std::string loop_step = next_label("leq.step");
        std::string match_lbl = next_label("leq.match");
        std::string end_lbl = next_label("leq.end");

        emit(same_ptr + " = icmp eq ptr " + lhs + ", " + rhs);
        emit("br i1 " + same_ptr + ", label %" + same_lbl + ", label %" + cmp_lbl);
        emit_label(same_lbl);
        emit("store i1 true, ptr " + res_slot);
        emit("br label %" + end_lbl);

        emit_label(cmp_lbl);
        std::string lnull = next_reg("lln");
        std::string rnull = next_reg("lrn");
        std::string any_null = next_reg("lan");
        emit(lnull + " = icmp eq ptr " + lhs + ", null");
        emit(rnull + " = icmp eq ptr " + rhs + ", null");
        emit(any_null + " = or i1 " + lnull + ", " + rnull);
        emit("br i1 " + any_null + ", label %" + end_lbl + ", label %" + null_lbl);

        emit_label(null_lbl);
        std::string llen = next_reg("llen");
        std::string rlen = next_reg("rlen");
        std::string leq = next_reg("lleq");
        emit(llen + " = call i64 @np_list_len(ptr " + lhs + ")");
        emit(rlen + " = call i64 @np_list_len(ptr " + rhs + ")");
        emit(leq + " = icmp eq i64 " + llen + ", " + rlen);
        emit("br i1 " + leq + ", label %" + len_lbl + ", label %" + end_lbl);

        emit_label(len_lbl);
        std::string islot = next_reg("leq_i");
        emit(islot + " = alloca i64");
        emit("store i64 0, ptr " + islot);
        emit("br label %" + loop_cond);

        emit_label(loop_cond);
        std::string ci = next_reg("leq_ci");
        std::string clt = next_reg("leq_clt");
        emit(ci + " = load i64, ptr " + islot);
        emit(clt + " = icmp slt i64 " + ci + ", " + llen);
        emit("br i1 " + clt + ", label %" + loop_body + ", label %" + match_lbl);

        emit_label(loop_body);
        std::string lraw = next_reg("lraw");
        std::string rraw = next_reg("rraw");
        emit(lraw + " = call i64 @np_list_get(ptr " + lhs + ", i64 " + ci + ")");
        emit(rraw + " = call i64 @np_list_get(ptr " + rhs + ", i64 " + ci + ")");
        std::string lv = unpack_from_i64(lraw, ty->elem);
        std::string rv = unpack_from_i64(rraw, ty->elem);
        std::string eeq = emit_value_eq(lv, rv, ty->elem);
        emit("br i1 " + eeq + ", label %" + loop_step + ", label %" + end_lbl);

        emit_label(loop_step);
        std::string nxt = next_reg("leq_nxt");
        emit(nxt + " = add i64 " + ci + ", 1");
        emit("store i64 " + nxt + ", ptr " + islot);
        emit("br label %" + loop_cond);

        emit_label(match_lbl);
        emit("store i1 true, ptr " + res_slot);
        emit("br label %" + end_lbl);

        emit_label(end_lbl);
        std::string res = next_reg("leq");
        emit(res + " = load i1, ptr " + res_slot);
        return res;
    }
    if (ty->kind == TypeKind::Dict) {
        std::string res_slot = next_reg("deq_res");
        emit(res_slot + " = alloca i1");
        emit("store i1 false, ptr " + res_slot);

        std::string same_ptr = next_reg("dsame");
        std::string same_lbl = next_label("deq.same");
        std::string cmp_lbl = next_label("deq.cmp");
        std::string null_lbl = next_label("deq.nonnull");
        std::string len_lbl = next_label("deq.len");
        std::string loop_cond = next_label("deq.cond");
        std::string loop_body = next_label("deq.body");
        std::string has_lbl = next_label("deq.has");
        std::string loop_step = next_label("deq.step");
        std::string match_lbl = next_label("deq.match");
        std::string end_lbl = next_label("deq.end");

        emit(same_ptr + " = icmp eq ptr " + lhs + ", " + rhs);
        emit("br i1 " + same_ptr + ", label %" + same_lbl + ", label %" + cmp_lbl);
        emit_label(same_lbl);
        emit("store i1 true, ptr " + res_slot);
        emit("br label %" + end_lbl);

        emit_label(cmp_lbl);
        std::string lnull = next_reg("dln");
        std::string rnull = next_reg("drn");
        std::string any_null = next_reg("dan");
        emit(lnull + " = icmp eq ptr " + lhs + ", null");
        emit(rnull + " = icmp eq ptr " + rhs + ", null");
        emit(any_null + " = or i1 " + lnull + ", " + rnull);
        emit("br i1 " + any_null + ", label %" + end_lbl + ", label %" + null_lbl);

        emit_label(null_lbl);
        std::string llen = next_reg("dlen");
        std::string rlen = next_reg("drlen");
        std::string leq = next_reg("dleq");
        emit(llen + " = call i64 @np_dict_len(ptr " + lhs + ")");
        emit(rlen + " = call i64 @np_dict_len(ptr " + rhs + ")");
        emit(leq + " = icmp eq i64 " + llen + ", " + rlen);
        emit("br i1 " + leq + ", label %" + len_lbl + ", label %" + end_lbl);

        emit_label(len_lbl);
        std::string klist = next_reg("dk");
        emit(klist + " = call ptr @np_dict_keys(ptr " + lhs + ")");
        std::string islot = next_reg("deq_i");
        emit(islot + " = alloca i64");
        emit("store i64 0, ptr " + islot);
        emit("br label %" + loop_cond);

        emit_label(loop_cond);
        std::string ci = next_reg("deq_ci");
        std::string clt = next_reg("deq_clt");
        emit(ci + " = load i64, ptr " + islot);
        emit(clt + " = icmp slt i64 " + ci + ", " + llen);
        emit("br i1 " + clt + ", label %" + loop_body + ", label %" + match_lbl);

        emit_label(loop_body);
        std::string rawk = next_reg("drawk");
        emit(rawk + " = call i64 @np_list_get(ptr " + klist + ", i64 " + ci + ")");
        std::string hask = next_reg("dhask");
        emit(hask + " = call i1 @np_dict_contains(ptr " + rhs + ", i64 " + rawk + ")");
        emit("br i1 " + hask + ", label %" + has_lbl + ", label %" + end_lbl);

        emit_label(has_lbl);
        std::string lraw = next_reg("dlraw");
        std::string rraw = next_reg("drraw");
        emit(lraw + " = call i64 @np_dict_get(ptr " + lhs + ", i64 " + rawk + ")");
        emit(rraw + " = call i64 @np_dict_get(ptr " + rhs + ", i64 " + rawk + ")");
        std::string lv = unpack_from_i64(lraw, ty->val_type);
        std::string rv = unpack_from_i64(rraw, ty->val_type);
        std::string veq = emit_value_eq(lv, rv, ty->val_type);
        emit("br i1 " + veq + ", label %" + loop_step + ", label %" + end_lbl);

        emit_label(loop_step);
        std::string nxt = next_reg("deq_nxt");
        emit(nxt + " = add i64 " + ci + ", 1");
        emit("store i64 " + nxt + ", ptr " + islot);
        emit("br label %" + loop_cond);

        emit_label(match_lbl);
        emit("store i1 true, ptr " + res_slot);
        emit("br label %" + end_lbl);

        emit_label(end_lbl);
        std::string res = next_reg("deq");
        emit(res + " = load i1, ptr " + res_slot);
        return res;
    }
    if (ty->kind == TypeKind::Str) {
        std::string r = next_reg("seq");
        emit(r + " = call i1 @np_str_eq(ptr " + lhs + ", ptr " + rhs + ")");
        return r;
    }
    if (ty->kind == TypeKind::Float) {
        std::string r = next_reg("feq");
        emit(r + " = fcmp oeq double " + lhs + ", " + rhs);
        return r;
    }
    if (ty->kind == TypeKind::Tuple) {
        std::string acc = "true";
        for (size_t i = 0; i < ty->tuple_elems.size(); ++i) {
            std::string lp = next_reg("tlp");
            std::string rp = next_reg("trp");
            std::string lr = next_reg("tlr");
            std::string rr = next_reg("trr");
            emit(lp + " = getelementptr inbounds i64, ptr " + lhs + ", i64 " + std::to_string(i));
            emit(rp + " = getelementptr inbounds i64, ptr " + rhs + ", i64 " + std::to_string(i));
            emit(lr + " = load i64, ptr " + lp);
            emit(rr + " = load i64, ptr " + rp);
            std::string lv = unpack_from_i64(lr, ty->tuple_elems[i]);
            std::string rv = unpack_from_i64(rr, ty->tuple_elems[i]);
            std::string eq_i = emit_value_eq(lv, rv, ty->tuple_elems[i]);
            if (i == 0) {
                acc = eq_i;
            } else {
                std::string nxt = next_reg("teq");
                emit(nxt + " = and i1 " + acc + ", " + eq_i);
                acc = nxt;
            }
        }
        return acc;
    }
    if (ty->kind == TypeKind::Class) {
        const TypedClass* tcls = class_map_.at(ty->class_name);
        if (!tcls->eq_symbol.empty()) {
            std::string r = next_reg("ceq");
            emit(r + " = call i1 @" + tcls->eq_symbol + "(ptr " + lhs + ", ptr " + rhs + ")");
            return r;
        }
    }
    if (ty->kind == TypeKind::Struct) {
        const TypedStruct* ts = struct_map_.at(ty->struct_name);
        std::string r = next_reg("seq");
        if (!ts->eq_symbol.empty()) {
            emit(r + " = call i1 @" + ts->eq_symbol + "(ptr " + lhs + ", ptr " + rhs + ")");
        } else {
            emit(r + " = call i1 @__np_struct_eq_" + ty->struct_name + "(ptr " + lhs + ", ptr " + rhs + ")");
        }
        return r;
    }
    if (ty->kind == TypeKind::FixedArray) {
        if (ty->array_size <= 0) return "1";
        std::string elem_llvm;
        if (ty->ffi_elem == FfiType::Struct) elem_llvm = "%struct." + ty->elem_struct_key;
        else if (ty->ffi_elem == FfiType::Bool) elem_llvm = "i8";
        else elem_llvm = ffi_llvm_type(ty->ffi_elem);
        std::string acc = "1";
        for (int64_t i = 0; i < ty->array_size; ++i) {
            std::string lp = next_reg("falp");
            std::string rp = next_reg("farp");
            emit(lp + " = getelementptr inbounds [" + std::to_string(ty->array_size) + " x " + elem_llvm +
                 "], ptr " + lhs + ", i64 0, i64 " + std::to_string(i));
            emit(rp + " = getelementptr inbounds [" + std::to_string(ty->array_size) + " x " + elem_llvm +
                 "], ptr " + rhs + ", i64 0, i64 " + std::to_string(i));
            std::string lv = emit_fixed_elem_load(lp, ty->ffi_elem, ty->elem_struct_key);
            std::string rv = emit_fixed_elem_load(rp, ty->ffi_elem, ty->elem_struct_key);
            std::string eeq = emit_value_eq(lv, rv, ty->elem);
            if (i == 0) {
                acc = eeq;
            } else {
                std::string nxt = next_reg("faeq");
                emit(nxt + " = and i1 " + acc + ", " + eeq);
                acc = nxt;
            }
        }
        return acc;
    }
    std::string r = next_reg("veq");
    emit(r + " = icmp eq " + llvm_type(ty) + " " + lhs + ", " + rhs);
    return r;
}

void CodeGen::emit_store_target(const Expr& target, const std::string& val, const TypePtr& val_ty) {
    if (auto* var = std::get_if<VarExpr>(&target.node)) {
        std::string ptr = !var->resolved_global_symbol.empty() ? var->resolved_global_symbol : var_ptr(var->name);
        emit("store " + llvm_type(val_ty) + " " + val + ", ptr " + ptr);
    } else if (auto* idx = std::get_if<IndexExpr>(&target.node)) {
        std::string obj_ptr = emit_expr(*idx->object);
        std::string idx_val = emit_expr(*idx->index);
        if (idx->object->inferred_type->kind == TypeKind::Dict) {
            std::string pk = pack_to_i64(idx_val, idx->index->inferred_type);
            std::string pv = pack_to_i64(val, val_ty);
            emit("call void @np_dict_set(ptr " + obj_ptr + ", i64 " + pk + ", i64 " + pv + ")");
        } else if (idx->object->inferred_type->kind == TypeKind::Bytes) {
            emit("call void @np_bytes_set(ptr " + obj_ptr + ", i64 " + idx_val + ", i64 " + val + ")");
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
            emit_fixed_elem_store(ep, obj_ty->ffi_elem, obj_ty->elem_struct_key, val);
        } else {
            std::string pv = pack_to_i64(val, val_ty);
            emit("call void @np_list_set(ptr " + obj_ptr + ", i64 " + idx_val + ", i64 " + pv + ")");
        }
    } else if (auto* mem = std::get_if<MemberExpr>(&target.node)) {
        std::string obj_ptr = emit_expr(*mem->object);
        if (mem->object->inferred_type->kind == TypeKind::Struct) {
            const TypedStruct* ts = struct_map_.at(mem->object->inferred_type->struct_name);
            const TypedStructField& sf = ts->fields[mem->field_index];
            std::string fptr = next_reg("sfptr");
            emit(fptr + " = getelementptr inbounds %struct." + ts->name + ", ptr " + obj_ptr +
                 ", i32 0, i32 " + std::to_string(mem->field_index));
            emit_struct_field_store(fptr, sf, val, val_ty);
            return;
        }
        const std::string& cname = mem->object->inferred_type->class_name;
        std::string fptr = next_reg("fptr");
        emit(fptr + " = getelementptr inbounds %class." + cname + ", ptr " + obj_ptr +
             ", i32 0, i32 " + std::to_string(mem->field_index));
        emit("store " + llvm_type(val_ty) + " " + val + ", ptr " + fptr);
    }
}

static std::string escape_llvm_string(const std::string& s) {
    std::ostringstream out;
    for (unsigned char c : s) {
        if (c >= 32 && c <= 126 && c != '"' && c != '\\') {
            out << static_cast<char>(c);
        } else {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "\\%02X", c);
            out << buf;
        }
    }
    out << "\\00";
    return out.str();
}

std::string CodeGen::generate(const TypedProgram& prog, const CodeGenOptions& opts) {
    prog_ = &prog;
    cg_opts_ = opts;
    class_map_.clear();
    struct_map_.clear();
    enum_map_.clear();
    global_types_.clear();
    string_literals_.clear();
    string_intern_.clear();
    body_out_.str("");
    body_out_.clear();

    next_md_id_ = 0;
    cu_md_id_ = -1;
    sub_type_md_id_ = -1;
    current_sp_md_id_ = -1;
    current_dbg_loc_id_ = -1;
    dbg_metadata_lines_.clear();
    di_file_cache_.clear();
    di_loc_cache_.clear();

    std::string triple = cg_opts_.target_triple.empty() ? default_host_target_triple() : cg_opts_.target_triple;
    target_triple_ = triple;
    is_windows_target_ = (triple.find("windows") != std::string::npos || triple.find("msvc") != std::string::npos);

    int flag_fmt_id = -1;
    int flag_ver_id = -1;
    di_global_expr_ids_.clear();
    if (cg_opts_.debug_info) {
        cu_md_id_ = next_md_id_++;
        cu_file_md_id_ = get_or_create_di_file(cg_opts_.source_file.empty() ? "<module>" : cg_opts_.source_file);
        int empty_id = next_md_id_++;
        sub_type_md_id_ = next_md_id_++;
        di_globals_list_id_ = next_md_id_++;
        di_type_i64_ = next_md_id_++;
        di_type_f64_ = next_md_id_++;
        di_type_bool_ = next_md_id_++;
        di_type_ptr_ = next_md_id_++;
        dbg_metadata_lines_.push_back(
            "!" + std::to_string(cu_md_id_) +
            " = distinct !DICompileUnit(language: DW_LANG_Python, file: !" + std::to_string(cu_file_md_id_) +
            ", producer: \"newpyc\", isOptimized: false, runtimeVersion: 0, emissionKind: FullDebug, globals: !" +
            std::to_string(di_globals_list_id_) + ")"
        );
        dbg_metadata_lines_.push_back("!" + std::to_string(empty_id) + " = !{}");
        dbg_metadata_lines_.push_back(
            "!" + std::to_string(sub_type_md_id_) + " = !DISubroutineType(types: !" + std::to_string(empty_id) + ")"
        );
        dbg_metadata_lines_.push_back("!" + std::to_string(di_type_i64_) + " = !DIBasicType(name: \"int\", size: 64, encoding: DW_ATE_signed)");
        dbg_metadata_lines_.push_back("!" + std::to_string(di_type_f64_) + " = !DIBasicType(name: \"float\", size: 64, encoding: DW_ATE_float)");
        dbg_metadata_lines_.push_back("!" + std::to_string(di_type_bool_) + " = !DIBasicType(name: \"bool\", size: 8, encoding: DW_ATE_boolean)");
        dbg_metadata_lines_.push_back("!" + std::to_string(di_type_ptr_) + " = !DIDerivedType(tag: DW_TAG_pointer_type, baseType: null, size: 64)");
        flag_fmt_id = next_md_id_++;
        flag_ver_id = next_md_id_++;
        if (is_windows_target_) {
            dbg_metadata_lines_.push_back("!" + std::to_string(flag_fmt_id) + " = !{i32 2, !\"CodeView\", i32 1}");
        } else {
            dbg_metadata_lines_.push_back("!" + std::to_string(flag_fmt_id) + " = !{i32 7, !\"Dwarf Version\", i32 4}");
        }
        dbg_metadata_lines_.push_back("!" + std::to_string(flag_ver_id) + " = !{i32 2, !\"Debug Info Version\", i32 3}");
    }

    for (const auto& cls : prog.classes) {
        class_map_[cls.name] = &cls;
    }
    for (const auto& st : prog.structs) {
        struct_map_[st.name] = &st;
    }
    for (const auto& en : prog.enums) {
        enum_map_[en.name] = &en;
    }
    for (const auto& g : prog.globals) {
        global_types_[g.llvm_name] = g.type;
    }

    // Generate all enum/struct helpers and functions first (so string literals are collected before emitting header)
    for (const auto& en : prog.enums) {
        emit_enum_helpers(en);
    }
    for (const auto& st : prog.structs) {
        emit_struct_helpers(st);
    }
    for (const auto& fn : prog.functions) {
        emit_function(fn);
    }
    const bool need_shared_init = cg_opts_.shared_lib || !prog.exports.empty();
    if (need_shared_init) {
        emit_shared_init(prog);
    }
    if (!cg_opts_.shared_lib) {
        emit_main(prog);
    }

    // Intern DLL loader metadata strings before emitting string literals
    std::unordered_map<std::string, std::array<std::string, 3>> dyn_str_globals;
    for (const auto& ext : prog.externs) {
        if (ext.link_mode == ExternLinkMode::Dynamic) {
            std::string lib_g = intern_string(ext.library);
            std::string sym_g = intern_string(ext.link_name);
            std::string fb;
            if (is_windows_target_ && ext.cc == CallingConv::Vectorcall) {
                fb = ext.link_name + "@@" + std::to_string(ext.ffi_param_types.size() * 8);
            }
            std::string fb_g = intern_string(fb);
            dyn_str_globals[ext.key] = {lib_g, sym_g, fb_g};
        }
    }

    // Assemble final LLVM IR module
    std::ostringstream mod;
    mod << "; =========================================================================\n";
    mod << "; LLVM IR generated by NewPy Compiler (newpyc)\n";
    mod << "; Target: " << triple << "\n";
    mod << "; =========================================================================\n\n";
    if (triple == "x86_64-pc-windows-msvc") {
        mod << "target datalayout = \"e-m:w-p270:32:32-p271:32:32-p272:64:64-i64:64-i128:128-f80:128-n8:16:32:64-S128\"\n";
    } else if (triple.rfind("x86_64", 0) == 0 && triple.find("linux") != std::string::npos) {
        mod << "target datalayout = \"e-m:e-p270:32:32-p271:32:32-p272:64:64-i64:64-f80:128-n8:16:32:64-S128\"\n";
    }
    mod << "target triple = \"" << triple << "\"\n\n";

    // Class struct type definitions
    if (!prog.classes.empty()) {
        mod << "; Class definitions\n";
        for (const auto& cls : prog.classes) {
            mod << "%class." << cls.name << " = type { ";
            if (cls.fields.empty()) {
                mod << "i8";
            } else {
                for (size_t i = 0; i < cls.fields.size(); ++i) {
                    if (i > 0) mod << ", ";
                    mod << llvm_type(cls.fields[i].type);
                }
            }
            mod << " }\n";
        }
        mod << "\n";
    }

    // C-layout FFI struct definitions (topological order)
    if (!prog.structs.empty()) {
        mod << "; C FFI struct definitions\n";
        for (const auto& st : prog.structs) {
            mod << "%struct." << st.name << " = type { ";
            if (st.fields.empty()) {
                mod << "i8";
            } else {
                for (size_t i = 0; i < st.fields.size(); ++i) {
                    if (i > 0) mod << ", ";
                    mod << ffi_struct_field_llvm_type(st.fields[i]);
                }
            }
            mod << " }\n";
        }
        mod << "\n";
    }

    // Runtime declarations
    mod << "; NewPy Runtime declarations\n";
    mod << "declare ptr @np_alloc(i64)\n";
    mod << "declare void @np_gc_init(ptr)\n";
    mod << "declare void @np_gc_add_root(ptr)\n";
    mod << "declare i64 @np_gc_collect()\n";
    mod << "declare i64 @np_gc_live_objects()\n";
    mod << "declare i64 @np_gc_live_bytes()\n";
    mod << "declare void @np_assert_fail(ptr, i64)\n";
    mod << "declare void @np_trace_push(ptr, ptr, i64)\n";
    mod << "declare void @np_trace_pop()\n";
    mod << "declare void @np_trace_set_line(i64)\n";
    mod << "declare i64 @np_ipow(i64, i64)\n";
    mod << "declare i64 @np_floordiv(i64, i64)\n";
    mod << "declare i64 @np_floormod(i64, i64)\n";
    mod << "declare i64 @np_str_len(ptr)\n";
    mod << "declare ptr @np_str_concat(ptr, ptr)\n";
    mod << "declare ptr @np_str_repeat(ptr, i64)\n";
    mod << "declare ptr @np_str_index(ptr, i64)\n";
    mod << "declare i64 @np_str_cmp(ptr, ptr)\n";
    mod << "declare i1 @np_str_eq(ptr, ptr)\n";
    mod << "declare i1 @np_str_contains(ptr, ptr)\n";
    mod << "declare ptr @np_int_to_str(i64)\n";
    mod << "declare ptr @np_format_int(i64, ptr)\n";
    mod << "declare ptr @np_format_float(double, ptr)\n";
    mod << "declare ptr @np_format_str(ptr, ptr)\n";
    mod << "declare ptr @np_float_to_str(double)\n";
    mod << "declare ptr @np_bool_to_str(i1)\n";
    mod << "declare i64 @np_str_to_int(ptr)\n";
    mod << "declare double @np_str_to_float(ptr)\n";
    mod << "declare void @np_print_int(i64)\n";
    mod << "declare void @np_print_float(double)\n";
    mod << "declare void @np_print_bool(i1)\n";
    mod << "declare void @np_print_str(ptr)\n";
    mod << "declare void @np_print_space()\n";
    mod << "declare void @np_print_newline()\n";
    mod << "declare ptr @np_list_new(i64)\n";
    mod << "declare i64 @np_list_len(ptr)\n";
    mod << "declare void @np_list_push(ptr, i64)\n";
    mod << "declare i64 @np_list_pop(ptr)\n";
    mod << "declare i64 @np_list_get(ptr, i64)\n";
    mod << "declare void @np_list_set(ptr, i64, i64)\n";
    mod << "declare ptr @np_dict_new(i64)\n";
    mod << "declare i64 @np_dict_len(ptr)\n";
    mod << "declare void @np_dict_clear(ptr)\n";
    mod << "declare void @np_dict_discard(ptr, i64)\n";
    mod << "declare ptr @np_set_union(ptr, ptr)\n";
    mod << "declare ptr @np_set_intersection(ptr, ptr)\n";
    mod << "declare ptr @np_set_difference(ptr, ptr)\n";
    mod << "declare void @np_dict_set(ptr, i64, i64)\n";
    mod << "declare i64 @np_dict_get(ptr, i64)\n";
    mod << "declare i64 @np_dict_get_default(ptr, i64, i64)\n";
    mod << "declare void @np_dict_update(ptr, ptr)\n";
    mod << "declare i64 @np_dict_setdefault(ptr, i64, i64)\n";
    mod << "declare i1 @np_dict_contains(ptr, i64)\n";
    mod << "declare i64 @np_dict_pop(ptr, i64)\n";
    mod << "declare ptr @np_dict_keys(ptr)\n";
    mod << "declare ptr @np_dict_values(ptr)\n";
    mod << "declare ptr @np_dict_items(ptr)\n";
    mod << "declare ptr @np_str_slice(ptr, i64, i64, i64, i64, i64)\n";
    mod << "declare ptr @np_str_strip(ptr)\n";
    mod << "declare ptr @np_str_lstrip(ptr)\n";
    mod << "declare ptr @np_str_rstrip(ptr)\n";
    mod << "declare i64 @np_str_count(ptr, ptr)\n";
    mod << "declare i1 @np_str_isdigit(ptr)\n";
    mod << "declare i1 @np_str_isalnum(ptr)\n";
    mod << "declare i1 @np_str_isspace(ptr)\n";
    mod << "declare ptr @np_str_removeprefix(ptr, ptr)\n";
    mod << "declare ptr @np_str_removesuffix(ptr, ptr)\n";
    mod << "declare i1 @np_str_isalpha(ptr)\n";
    mod << "declare ptr @np_str_splitlines(ptr)\n";
    mod << "declare ptr @np_str_upper(ptr)\n";
    mod << "declare ptr @np_str_lower(ptr)\n";
    mod << "declare i1 @np_str_startswith(ptr, ptr)\n";
    mod << "declare i1 @np_str_endswith(ptr, ptr)\n";
    mod << "declare i64 @np_str_find(ptr, ptr)\n";
    mod << "declare i64 @np_str_rfind(ptr, ptr)\n";
    mod << "declare ptr @np_str_replace(ptr, ptr, ptr)\n";
    mod << "declare ptr @np_str_split(ptr, ptr)\n";
    mod << "declare ptr @np_str_join(ptr, ptr)\n";
    mod << "declare ptr @np_list_slice(ptr, i64, i64, i64, i64, i64)\n";
    mod << "declare void @np_list_reverse(ptr)\n";
    mod << "declare void @np_list_clear(ptr)\n";
    mod << "declare ptr @np_list_copy(ptr)\n";
    mod << "declare void @np_list_extend(ptr, ptr)\n";
    mod << "declare void @np_list_insert(ptr, i64, i64)\n";
    mod << "declare i64 @np_list_index_not_found()\n";
    mod << "declare ptr @np_list_concat(ptr, ptr)\n";
    mod << "declare ptr @np_list_enumerate(ptr)\n";
    mod << "declare ptr @np_list_zip(ptr, ptr)\n";
    mod << "declare void @np_list_sort_default(ptr, i64)\n";
    mod << "declare void @np_list_sort_by_keys(ptr, ptr, i64)\n";
    mod << "declare void @np_init_args(i32, ptr)\n";
    mod << "declare ptr @np_args()\n";
    mod << "declare ptr @np_input(ptr)\n";
    mod << "declare ptr @np_read_file(ptr)\n";
    mod << "declare void @np_write_file(ptr, ptr)\n";
    mod << "declare i1 @np_file_exists(ptr)\n";
    mod << "declare void @np_exit(i64)\n";
    mod << "declare ptr @np_dll_sym(ptr, ptr, ptr)\n";
    mod << "declare ptr @np_try_push()\n";
    mod << "declare void @np_try_pop()\n";
    mod << "declare void @np_throw(ptr)\n";
    mod << "declare ptr @np_get_error()\n";
    mod << "declare ptr @np_bytes_new(i64)\n";
    mod << "declare ptr @np_bytes_from_raw(ptr, i64)\n";
    mod << "declare ptr @np_bytes_from_str(ptr)\n";
    mod << "declare ptr @np_bytes_from_list(ptr)\n";
    mod << "declare ptr @np_bytes_to_str(ptr)\n";
    mod << "declare ptr @np_bytes_to_hex(ptr)\n";
    mod << "declare ptr @np_bytes_from_hex(ptr)\n";
    mod << "declare ptr @np_bytes_to_repr(ptr)\n";
    mod << "declare i64 @np_bytes_len(ptr)\n";
    mod << "declare i64 @np_bytes_get(ptr, i64)\n";
    mod << "declare void @np_bytes_set(ptr, i64, i64)\n";
    mod << "declare void @np_bytes_push(ptr, i64)\n";
    mod << "declare void @np_bytes_extend(ptr, ptr)\n";
    mod << "declare ptr @np_bytes_concat(ptr, ptr)\n";
    mod << "declare ptr @np_bytes_slice(ptr, i64, i64, i64, i64, i64)\n";
    mod << "declare i1 @np_bytes_eq(ptr, ptr)\n";
    mod << "declare i1 @np_bytes_contains_byte(ptr, i64)\n";
    mod << "declare i1 @np_bytes_contains_bytes(ptr, ptr)\n";
    mod << "declare ptr @np_bytes_ptr(ptr)\n";
    mod << "declare ptr @np_chr(i64)\n";
    mod << "declare i64 @np_ord(ptr)\n";
    mod << "declare ptr @np_cstr_safe(ptr)\n";
    mod << "declare void @np_checked_memcpy(ptr, ptr, i64)\n";
    mod << "declare i64 @np_fixed_index_check(i64, i64)\n";
    mod << "declare void @np_copy_bytes_into_fixed(ptr, i64, ptr)\n";
    if (is_windows_target_) {
        mod << "declare ptr @llvm.frameaddress.p0(i32 immarg)\n";
        mod << "declare i32 @_setjmp(ptr, ptr) #0\n";
    } else {
        mod << "declare i32 @setjmp(ptr) #0\n";
    }
    mod << "\n";

    // LLVM intrinsics
    mod << "; LLVM intrinsics\n";
    mod << "declare void @llvm.memcpy.p0.p0.i64(ptr, ptr, i64, i1)\n";
    mod << "declare double @llvm.sqrt.f64(double)\n";
    mod << "declare double @llvm.pow.f64(double, double)\n";
    mod << "declare double @llvm.fabs.f64(double)\n";
    mod << "declare double @llvm.floor.f64(double)\n\n";

    // User extern declarations & dynamic DLL thunks
    if (!prog.externs.empty()) {
        mod << "; Extern C / DLL declarations\n";
        for (const auto& ext : prog.externs) {
            bool sret = ffi_needs_sret(ext.ffi_return_type);
            std::string rty = ffi_ret_llvm_type(ext.ffi_return_type);
            std::string cc_pref = ffi_cc_prefix(ext.cc);
            std::ostringstream ptypes;
            if (sret) {
                ptypes << "ptr sret(%struct." << ext.ffi_return_type.struct_key << ")";
            }
            for (size_t i = 0; i < ext.ffi_param_types.size(); ++i) {
                if (sret || i > 0) ptypes << ", ";
                ptypes << ffi_param_llvm_type(ext.ffi_param_types[i]);
            }
            if (ext.link_mode == ExternLinkMode::Dynamic) {
                std::string fp_glob = "@__np_fp_" + ext.thunk_symbol;
                mod << fp_glob << " = internal global ptr null\n";
                mod << "define internal " << rty << " @" << ext.thunk_symbol << "(";
                if (sret) {
                    mod << "ptr sret(%struct." << ext.ffi_return_type.struct_key << ") %__sret";
                }
                for (size_t i = 0; i < ext.ffi_param_types.size(); ++i) {
                    if (sret || i > 0) mod << ", ";
                    mod << ffi_param_llvm_type(ext.ffi_param_types[i]) << " %p" << i;
                }
                mod << ") {\nentry:\n";
                mod << "  %fp0 = load ptr, ptr " << fp_glob << "\n";
                mod << "  %isnull = icmp eq ptr %fp0, null\n";
                mod << "  br i1 %isnull, label %load_sym, label %call_sym\n";
                mod << "load_sym:\n";
                const auto& strs = dyn_str_globals.at(ext.key);
                mod << "  %fp1 = call ptr @np_dll_sym(ptr " << strs[0]
                    << ", ptr " << strs[1] << ", ptr " << strs[2] << ")\n";
                mod << "  store ptr %fp1, ptr " << fp_glob << "\n";
                mod << "  br label %call_sym\n";
                mod << "call_sym:\n";
                mod << "  %fp = phi ptr [ %fp0, %entry ], [ %fp1, %load_sym ]\n";
                std::ostringstream cargs;
                if (sret) {
                    cargs << "ptr sret(%struct." << ext.ffi_return_type.struct_key << ") %__sret";
                }
                for (size_t i = 0; i < ext.ffi_param_types.size(); ++i) {
                    if (sret || i > 0) cargs << ", ";
                    cargs << ffi_param_llvm_type(ext.ffi_param_types[i]) << " %p" << i;
                }
                if (rty == "void") {
                    mod << "  call " << cc_pref << "void %fp(" << cargs.str() << ")\n";
                    mod << "  ret void\n";
                } else {
                    mod << "  %res = call " << cc_pref << rty << " %fp(" << cargs.str() << ")\n";
                    mod << "  ret " << rty << " %res\n";
                }
                mod << "}\n";
            } else {
                std::string dll_attr = (is_windows_target_ && ext.link_mode == ExternLinkMode::ImportLib)
                    ? "dllimport " : "";
                mod << "declare " << dll_attr << cc_pref << rty << " @" << ext.thunk_symbol
                    << "(" << ptypes.str() << ")\n";
            }
        }
        mod << "\n";
    }

    // String constants
    if (!string_literals_.empty()) {
        mod << "; String literals\n";
        for (const auto& [gname, raw] : string_literals_) {
            size_t len = raw.size() + 1;
            mod << gname << " = private unnamed_addr constant [" << len << " x i8] c\""
                << escape_llvm_string(raw) << "\", align 1\n";
        }
        mod << "\n";
    }

    // Global variables
    if (cg_opts_.debug_info) {
        mod << "declare void @llvm.dbg.declare(metadata, metadata, metadata)\n\n";
    }
    if (!prog.globals.empty()) {
        mod << "; Global variables\n";
        for (const auto& g : prog.globals) {
            mod << "@" << g.llvm_name << " = internal global "
                << llvm_type(g.type) << " " << llvm_zero(g.type);
            if (cg_opts_.debug_info && cu_file_md_id_ >= 0) {
                int gv_id = next_md_id_++;
                int gve_id = next_md_id_++;
                dbg_metadata_lines_.push_back(
                    "!" + std::to_string(gv_id) +
                    " = distinct !DIGlobalVariable(name: \"" + escape_md_string(g.name) +
                    "\", linkageName: \"" + escape_md_string(g.llvm_name) +
                    "\", scope: !" + std::to_string(cu_md_id_) +
                    ", file: !" + std::to_string(cu_file_md_id_) +
                    ", line: 1, type: !" + std::to_string(get_di_type(g.type)) +
                    ", isLocal: true, isDefinition: true)"
                );
                dbg_metadata_lines_.push_back(
                    "!" + std::to_string(gve_id) +
                    " = !DIGlobalVariableExpression(var: !" + std::to_string(gv_id) +
                    ", expr: !DIExpression())"
                );
                di_global_expr_ids_.push_back(gve_id);
                mod << ", !dbg !" << gve_id;
            }
            mod << "\n";
        }
        mod << "\n";
    }
    if (need_shared_init) {
        mod << "@__np_dll_inited = internal global i1 false\n";
        mod << "@__np_dll_gc_anchor = internal global i64 0\n\n";
    }

    // First-class function trampolines (adapting direct C/NewPy ABI to closure ABI)
    if (!prog.func_wrappers.empty()) {
        mod << "; First-class function trampolines\n";
        for (const auto& w : prog.func_wrappers) {
            std::string rty = llvm_type(w.return_type);
            mod << "define " << rty << " @" << w.wrapper_symbol << "(ptr %__env";
            for (size_t i = 0; i < w.param_types.size(); ++i) {
                mod << ", " << llvm_type(w.param_types[i]) << " %a" << i;
            }
            mod << ") {\nentry:\n";
            if (w.is_extern) {
                const TypedExternFunc& ext = prog.extern_map.at(w.extern_key);
                int wreg = 0;
                auto w_emit = [&](const std::string& line) { mod << "  " << line << "\n"; };
                auto w_reg = [&](const std::string& hint) { return "%" + hint + "." + std::to_string(wreg++); };
                bool sret = ffi_needs_sret(ext.ffi_return_type);
                std::string sret_buf;
                std::ostringstream call_args;
                if (sret) {
                    const TypedStruct* rts = struct_map_.at(ext.ffi_return_type.struct_key);
                    sret_buf = w_reg("wsret");
                    w_emit(sret_buf + " = call ptr @np_alloc(i64 " + std::to_string(rts->byte_size) + ")");
                    call_args << "ptr sret(%struct." << rts->name << ") " << sret_buf;
                }
                for (size_t i = 0; i < ext.ffi_param_types.size(); ++i) {
                    if (sret || i > 0) call_args << ", ";
                    const FfiTypeSpec& ps = ext.ffi_param_types[i];
                    std::string arg_val = "%a" + std::to_string(i);
                    if (ps.kind == FfiType::Struct) {
                        const TypedStruct* pts = struct_map_.at(ps.struct_key);
                        std::string reg_ty = ffi_struct_reg_type(pts->byte_size);
                        if (!reg_ty.empty()) {
                            std::string lv = w_reg("wsreg");
                            w_emit(lv + " = load " + reg_ty + ", ptr " + arg_val);
                            call_args << reg_ty << " " << lv;
                        } else {
                            std::string cp = w_reg("wscp");
                            w_emit(cp + " = call ptr @np_alloc(i64 " + std::to_string(pts->byte_size) + ")");
                            w_emit("call void @llvm.memcpy.p0.p0.i64(ptr " + cp + ", ptr " + arg_val +
                                   ", i64 " + std::to_string(pts->byte_size) + ", i1 false)");
                            call_args << "ptr " << cp;
                        }
                    } else {
                        std::string mv = marshal_to_ffi(arg_val, ps.kind, w_emit, w_reg);
                        call_args << ffi_llvm_type(ps.kind) << " " << mv;
                    }
                }
                std::string cc_pref = (ext.link_mode == ExternLinkMode::Dynamic) ? "" : ffi_cc_prefix(ext.cc);
                std::string ffi_rty = ffi_ret_llvm_type(ext.ffi_return_type);
                if (sret) {
                    w_emit("call " + cc_pref + "void @" + ext.thunk_symbol + "(" + call_args.str() + ")");
                    w_emit("ret ptr " + sret_buf);
                } else if (ffi_rty == "void") {
                    w_emit("call " + cc_pref + "void @" + ext.thunk_symbol + "(" + call_args.str() + ")");
                    w_emit("ret void");
                } else if (ext.ffi_return_type.kind == FfiType::Struct) {
                    const TypedStruct* rts = struct_map_.at(ext.ffi_return_type.struct_key);
                    w_emit("%raw = call " + cc_pref + ffi_rty + " @" + ext.thunk_symbol + "(" + call_args.str() + ")");
                    w_emit("%rbuf = call ptr @np_alloc(i64 " + std::to_string(rts->byte_size) + ")");
                    w_emit("store " + ffi_rty + " %raw, ptr %rbuf");
                    w_emit("ret ptr %rbuf");
                } else {
                    w_emit("%raw = call " + cc_pref + ffi_rty + " @" + ext.thunk_symbol + "(" + call_args.str() + ")");
                    std::string res = marshal_from_ffi("%raw", ext.ffi_return_type.kind, w_emit, w_reg);
                    w_emit("ret " + rty + " " + res);
                }
            } else {
                std::ostringstream call_args;
                for (size_t i = 0; i < w.param_types.size(); ++i) {
                    if (i > 0) call_args << ", ";
                    call_args << llvm_type(w.param_types[i]) << " %a" << i;
                }
                if (rty == "void") {
                    mod << "  call void @" << w.target_symbol << "(" << call_args.str() << ")\n";
                    mod << "  ret void\n";
                } else {
                    mod << "  %res = call " << rty << " @" << w.target_symbol << "(" << call_args.str() << ")\n";
                    mod << "  ret " << rty << " %res\n";
                }
            }
            mod << "}\n\n";
        }
    }

    auto emit_ffi_callee_trampoline = [&](
        const std::string& linkage_prefix,
        const std::string& sym_name,
        CallingConv cc,
        const std::vector<TypePtr>& param_types,
        const std::vector<FfiTypeSpec>& ffi_params,
        const TypePtr& ret_type,
        const FfiTypeSpec& ffi_ret,
        const std::string& target_symbol,
        bool call_module_init
    ) {
        std::string cc_pref = ffi_cc_prefix(cc);
        bool sret = ffi_needs_sret(ffi_ret);
        std::string ffi_rty = ffi_ret_llvm_type(ffi_ret);
        mod << "define " << linkage_prefix << cc_pref << ffi_rty << " @" << sym_name << "(";
        if (sret) {
            mod << "ptr sret(%struct." << ffi_ret.struct_key << ") %__sret";
        }
        for (size_t i = 0; i < ffi_params.size(); ++i) {
            if (sret || i > 0) mod << ", ";
            mod << ffi_param_llvm_type(ffi_params[i]) << " %arg" << i;
        }
        mod << ") {\nentry:\n";
        int ereg = 0;
        auto e_emit = [&](const std::string& line) { mod << "  " << line << "\n"; };
        auto e_reg = [&](const std::string& hint) { return "%" + hint + "." + std::to_string(ereg++); };
        if (call_module_init) {
            e_emit("call void @__np_module_init()");
        }
        std::ostringstream np_args;
        for (size_t i = 0; i < ffi_params.size(); ++i) {
            if (i > 0) np_args << ", ";
            const FfiTypeSpec& ps = ffi_params[i];
            std::string arg_name = "%arg" + std::to_string(i);
            std::string npv;
            if (ps.kind == FfiType::Struct) {
                const TypedStruct* pts = struct_map_.at(ps.struct_key);
                std::string reg_ty = ffi_struct_reg_type(pts->byte_size);
                npv = e_reg("sp");
                e_emit(npv + " = call ptr @np_alloc(i64 " + std::to_string(pts->byte_size) + ")");
                if (!reg_ty.empty()) {
                    e_emit("store " + reg_ty + " " + arg_name + ", ptr " + npv);
                } else {
                    e_emit("call void @llvm.memcpy.p0.p0.i64(ptr " + npv + ", ptr " + arg_name +
                           ", i64 " + std::to_string(pts->byte_size) + ", i1 false)");
                }
            } else {
                npv = marshal_from_ffi(arg_name, ps.kind, e_emit, e_reg);
            }
            np_args << llvm_type(param_types[i]) << " " << npv;
        }
        std::string np_rty = llvm_type(ret_type);
        if (sret) {
            const TypedStruct* rts = struct_map_.at(ffi_ret.struct_key);
            e_emit("%npres = call ptr @" + target_symbol + "(" + np_args.str() + ")");
            e_emit("call void @llvm.memcpy.p0.p0.i64(ptr %__sret, ptr %npres, i64 " +
                   std::to_string(rts->byte_size) + ", i1 false)");
            e_emit("ret void");
        } else if (ffi_rty == "void") {
            if (np_rty == "void") {
                e_emit("call void @" + target_symbol + "(" + np_args.str() + ")");
            } else {
                e_emit("%ignored = call " + np_rty + " @" + target_symbol + "(" + np_args.str() + ")");
            }
            e_emit("ret void");
        } else if (ffi_ret.kind == FfiType::Struct) {
            e_emit("%npres = call ptr @" + target_symbol + "(" + np_args.str() + ")");
            std::string sret_v = e_reg("srreg");
            e_emit(sret_v + " = load " + ffi_rty + ", ptr %npres");
            e_emit("ret " + ffi_rty + " " + sret_v);
        } else {
            e_emit("%npres = call " + np_rty + " @" + target_symbol + "(" + np_args.str() + ")");
            std::string ffires = marshal_to_ffi("%npres", ffi_ret.kind, e_emit, e_reg);
            e_emit("ret " + ffi_rty + " " + ffires);
        }
        mod << "}\n\n";
    };

    // Exported DLL / shared-library entry points
    if (!prog.exports.empty()) {
        mod << "; Exported DLL / shared-library functions\n";
        std::string dll_attr = is_windows_target_ ? "dllexport " : "";
        for (const auto& ex : prog.exports) {
            emit_ffi_callee_trampoline(
                dll_attr, ex.export_name, ex.cc, ex.param_types, ex.ffi_param_types,
                ex.return_type, ex.ffi_return_type, ex.target_symbol, true
            );
        }
    }

    // C-ABI callback trampolines (`fn_ptr(...)`)
    if (!prog.callbacks.empty()) {
        mod << "; C callback trampolines (fn_ptr)\n";
        for (const auto& cb : prog.callbacks) {
            emit_ffi_callee_trampoline(
                "internal ", cb.symbol, cb.cc, cb.param_types, cb.ffi_param_types,
                cb.return_type, cb.ffi_return_type, cb.target_symbol, need_shared_init
            );
        }
    }

    mod << body_out_.str();
    mod << "\nattributes #0 = { returns_twice }\n";

    if (cg_opts_.debug_info) {
        std::ostringstream gl_oss;
        gl_oss << "!" << di_globals_list_id_ << " = !{";
        for (size_t gi = 0; gi < di_global_expr_ids_.size(); ++gi) {
            if (gi > 0) gl_oss << ", ";
            gl_oss << "!" << di_global_expr_ids_[gi];
        }
        gl_oss << "}";
        dbg_metadata_lines_.push_back(gl_oss.str());
        mod << "\n!llvm.dbg.cu = !{!" << cu_md_id_ << "}\n";
        mod << "!llvm.module.flags = !{!" << flag_fmt_id << ", !" << flag_ver_id << "}\n\n";
        for (const auto& ml : dbg_metadata_lines_) {
            mod << ml << "\n";
        }
    }
    return mod.str();
}

void CodeGen::emit_enum_helpers(const TypedEnum& ten) {
    // 1. __np_enum_str_<name>(ptr %val) -> ptr
    local_ptrs_.clear();
    local_types_.clear();
    loop_stack_.clear();
    reg_counter_ = 0;
    label_counter_ = 0;
    try_depth_ = 0;
    current_ret_type_ = Type::make_prim(TypeKind::Str);
    block_terminated_ = false;
    current_sp_md_id_ = -1;
    current_dbg_loc_id_ = -1;

    body_out_ << "define internal ptr @__np_enum_str_" << ten.name << "(ptr %val) {\n";
    emit_label("entry");
    std::string res_slot = next_reg("estr_res");
    emit(res_slot + " = alloca ptr");
    emit("store ptr " + intern_string(ten.display_name) + ", ptr " + res_slot);

    std::string is_null = next_reg("enull");
    std::string nonnull_lbl = next_label("estr.nonnull");
    std::string end_lbl = next_label("estr.end");
    emit(is_null + " = icmp eq ptr %val, null");
    emit("br i1 " + is_null + ", label %" + end_lbl + ", label %" + nonnull_lbl);

    emit_label(nonnull_lbl);
    std::string tag = next_reg("etag");
    emit(tag + " = load i64, ptr %val");
    for (size_t i = 0; i < ten.variants.size(); ++i) {
        const auto& v = ten.variants[i];
        std::string match_lbl = next_label("estr.v");
        bool is_last = (i + 1 == ten.variants.size());
        std::string next_lbl = is_last ? end_lbl : next_label("estr.n");
        if (is_last) {
            emit("br label %" + match_lbl);
        } else {
            std::string cmp = next_reg("ecmp");
            emit(cmp + " = icmp eq i64 " + tag + ", " + std::to_string(v.tag));
            emit("br i1 " + cmp + ", label %" + match_lbl + ", label %" + next_lbl);
        }
        emit_label(match_lbl);
        if (v.payload_types.empty()) {
            emit("store ptr " + intern_string(ten.display_name + "." + v.name) + ", ptr " + res_slot);
        } else {
            std::string acc = intern_string(ten.display_name + "." + v.name + "(");
            for (size_t j = 0; j < v.payload_types.size(); ++j) {
                if (j > 0) {
                    std::string c = next_reg("ecat");
                    emit(c + " = call ptr @np_str_concat(ptr " + acc + ", ptr " + intern_string(", ") + ")");
                    acc = c;
                }
                std::string ep = next_reg("eep");
                std::string raw = next_reg("eer");
                emit(ep + " = getelementptr inbounds i64, ptr %val, i64 " + std::to_string(j + 1));
                emit(raw + " = load i64, ptr " + ep);
                std::string pv = unpack_from_i64(raw, v.payload_types[j]);
                std::string ps = emit_to_string(pv, v.payload_types[j]);
                std::string joined = next_reg("ejoin");
                emit(joined + " = call ptr @np_str_concat(ptr " + acc + ", ptr " + ps + ")");
                acc = joined;
            }
            std::string full = next_reg("efull");
            emit(full + " = call ptr @np_str_concat(ptr " + acc + ", ptr " + intern_string(")") + ")");
            emit("store ptr " + full + ", ptr " + res_slot);
        }
        emit("br label %" + end_lbl);
        if (!is_last) emit_label(next_lbl);
    }

    emit_label(end_lbl);
    std::string sres = next_reg("estr");
    emit(sres + " = load ptr, ptr " + res_slot);
    emit("ret ptr " + sres);
    body_out_ << "}\n\n";

    // 2. __np_enum_eq_<name>(ptr %lhs, ptr %rhs) -> i1
    local_ptrs_.clear();
    local_types_.clear();
    loop_stack_.clear();
    reg_counter_ = 0;
    label_counter_ = 0;
    try_depth_ = 0;
    current_ret_type_ = Type::make_prim(TypeKind::Bool);
    block_terminated_ = false;

    body_out_ << "define internal i1 @__np_enum_eq_" << ten.name << "(ptr %lhs, ptr %rhs) {\n";
    emit_label("entry");
    std::string eq_slot = next_reg("eeq_res");
    emit(eq_slot + " = alloca i1");
    emit("store i1 false, ptr " + eq_slot);

    std::string same_ptr = next_reg("esame");
    std::string same_lbl = next_label("eeq.same");
    std::string cmp_lbl = next_label("eeq.cmp");
    std::string nn_lbl = next_label("eeq.nonnull");
    std::string same_tag_lbl = next_label("eeq.sametag");
    std::string eq_end = next_label("eeq.end");

    emit(same_ptr + " = icmp eq ptr %lhs, %rhs");
    emit("br i1 " + same_ptr + ", label %" + same_lbl + ", label %" + cmp_lbl);

    emit_label(same_lbl);
    emit("store i1 true, ptr " + eq_slot);
    emit("br label %" + eq_end);

    emit_label(cmp_lbl);
    std::string ln = next_reg("eln");
    std::string rn = next_reg("ern");
    std::string an = next_reg("ean");
    emit(ln + " = icmp eq ptr %lhs, null");
    emit(rn + " = icmp eq ptr %rhs, null");
    emit(an + " = or i1 " + ln + ", " + rn);
    emit("br i1 " + an + ", label %" + eq_end + ", label %" + nn_lbl);

    emit_label(nn_lbl);
    std::string ltag = next_reg("eltag");
    std::string rtag = next_reg("ertag");
    std::string tag_eq = next_reg("eteq");
    emit(ltag + " = load i64, ptr %lhs");
    emit(rtag + " = load i64, ptr %rhs");
    emit(tag_eq + " = icmp eq i64 " + ltag + ", " + rtag);
    emit("br i1 " + tag_eq + ", label %" + same_tag_lbl + ", label %" + eq_end);

    emit_label(same_tag_lbl);
    for (size_t i = 0; i < ten.variants.size(); ++i) {
        const auto& v = ten.variants[i];
        std::string match_lbl = next_label("eeq.v");
        bool is_last = (i + 1 == ten.variants.size());
        std::string next_lbl = is_last ? eq_end : next_label("eeq.n");
        if (is_last) {
            emit("br label %" + match_lbl);
        } else {
            std::string cmp = next_reg("evcmp");
            emit(cmp + " = icmp eq i64 " + ltag + ", " + std::to_string(v.tag));
            emit("br i1 " + cmp + ", label %" + match_lbl + ", label %" + next_lbl);
        }
        emit_label(match_lbl);
        if (v.payload_types.empty()) {
            emit("store i1 true, ptr " + eq_slot);
        } else {
            std::string acc = "true";
            for (size_t j = 0; j < v.payload_types.size(); ++j) {
                std::string lp = next_reg("elp");
                std::string rp = next_reg("erp");
                std::string lr = next_reg("elr");
                std::string rr = next_reg("err");
                emit(lp + " = getelementptr inbounds i64, ptr %lhs, i64 " + std::to_string(j + 1));
                emit(rp + " = getelementptr inbounds i64, ptr %rhs, i64 " + std::to_string(j + 1));
                emit(lr + " = load i64, ptr " + lp);
                emit(rr + " = load i64, ptr " + rp);
                std::string lv = unpack_from_i64(lr, v.payload_types[j]);
                std::string rv = unpack_from_i64(rr, v.payload_types[j]);
                std::string eq_j = emit_value_eq(lv, rv, v.payload_types[j]);
                if (j == 0) {
                    acc = eq_j;
                } else {
                    std::string nxt = next_reg("eand");
                    emit(nxt + " = and i1 " + acc + ", " + eq_j);
                    acc = nxt;
                }
            }
            emit("store i1 " + acc + ", ptr " + eq_slot);
        }
        emit("br label %" + eq_end);
        if (!is_last) emit_label(next_lbl);
    }

    emit_label(eq_end);
    std::string eres = next_reg("eeq");
    emit(eres + " = load i1, ptr " + eq_slot);
    emit("ret i1 " + eres);
    body_out_ << "}\n\n";
}

std::string CodeGen::emit_fixed_elem_load(const std::string& eptr, FfiType ffi_el, const std::string& sub_key) {
    (void)sub_key;
    if (ffi_el == FfiType::Struct) {
        return eptr;
    }
    if (ffi_el == FfiType::Bool) {
        std::string raw = next_reg("fb8");
        std::string r = next_reg("fb1");
        emit(raw + " = load i8, ptr " + eptr);
        emit(r + " = icmp ne i8 " + raw + ", 0");
        return r;
    }
    std::string el_ty = ffi_llvm_type(ffi_el);
    std::string raw = next_reg("fal");
    emit(raw + " = load " + el_ty + ", ptr " + eptr);
    if (ffi_el == FfiType::Str) {
        std::string safe = next_reg("fsafe");
        emit(safe + " = call ptr @np_cstr_safe(ptr " + raw + ")");
        return safe;
    }
    return marshal_from_ffi(raw, ffi_el,
        [&](const std::string& line) { emit(line); },
        [&](const std::string& hint) { return next_reg(hint); });
}

void CodeGen::emit_fixed_elem_store(
    const std::string& eptr,
    FfiType ffi_el,
    const std::string& sub_key,
    const std::string& val
) {
    if (ffi_el == FfiType::Struct) {
        const TypedStruct* sub = struct_map_.at(sub_key);
        emit("call void @llvm.memcpy.p0.p0.i64(ptr " + eptr + ", ptr " + val + ", i64 " +
             std::to_string(sub->byte_size) + ", i1 false)");
        return;
    }
    if (ffi_el == FfiType::Bool) {
        std::string b8 = next_reg("fb8w");
        emit(b8 + " = zext i1 " + val + " to i8");
        emit("store i8 " + b8 + ", ptr " + eptr);
        return;
    }
    std::string mv = marshal_to_ffi(val, ffi_el,
        [&](const std::string& line) { emit(line); },
        [&](const std::string& hint) { return next_reg(hint); });
    emit("store " + ffi_llvm_type(ffi_el) + " " + mv + ", ptr " + eptr);
}

std::string CodeGen::emit_struct_field_load(const std::string& fptr, const TypedStructField& sf) {
    if (sf.array_size >= 0 || sf.ffi_kind == FfiType::Struct) {
        return fptr;
    }
    return emit_fixed_elem_load(fptr, sf.ffi_kind, sf.sub_struct_key);
}

void CodeGen::emit_struct_field_store(
    const std::string& fptr,
    const TypedStructField& sf,
    const std::string& val,
    const TypePtr& val_ty
) {
    if (sf.array_size >= 0) {
        if (val_ty && val_ty->kind == TypeKind::Bytes) {
            emit("call void @np_copy_bytes_into_fixed(ptr " + fptr + ", i64 " +
                 std::to_string(sf.array_size) + ", ptr " + val + ")");
        } else {
            emit("call void @llvm.memcpy.p0.p0.i64(ptr " + fptr + ", ptr " + val + ", i64 " +
                 std::to_string(sf.byte_size) + ", i1 false)");
        }
        return;
    }
    emit_fixed_elem_store(fptr, sf.ffi_kind, sf.sub_struct_key, val);
}

void CodeGen::emit_struct_helpers(const TypedStruct& ts) {
    // 1. @__np_struct_str_<name>(ptr %val) -> ptr
    local_ptrs_.clear();
    local_types_.clear();
    loop_stack_.clear();
    reg_counter_ = 0;
    label_counter_ = 0;
    try_depth_ = 0;
    current_ret_type_ = Type::make_prim(TypeKind::Str);
    block_terminated_ = false;
    current_sp_md_id_ = -1;
    current_dbg_loc_id_ = -1;

    body_out_ << "define internal ptr @__np_struct_str_" << ts.name << "(ptr %val) {\n";
    emit_label("entry");
    std::string is_null = next_reg("snull");
    std::string null_lbl = next_label("sstr.null");
    std::string ok_lbl = next_label("sstr.ok");
    emit(is_null + " = icmp eq ptr %val, null");
    emit("br i1 " + is_null + ", label %" + null_lbl + ", label %" + ok_lbl);

    emit_label(null_lbl);
    emit("ret ptr " + intern_string(ts.display_name + "(null)"));

    emit_label(ok_lbl);
    std::string acc = intern_string(ts.display_name + "(");
    for (size_t i = 0; i < ts.fields.size(); ++i) {
        const auto& sf = ts.fields[i];
        std::string prefix = (i == 0 ? "" : ", ") + sf.name + "=";
        std::string p1 = next_reg("ssp");
        emit(p1 + " = call ptr @np_str_concat(ptr " + acc + ", ptr " + intern_string(prefix) + ")");
        std::string fptr = next_reg("sfp");
        emit(fptr + " = getelementptr inbounds %struct." + ts.name + ", ptr %val, i32 0, i32 " + std::to_string(i));
        std::string fv = emit_struct_field_load(fptr, sf);
        std::string fs = emit_to_string(fv, sf.type);
        std::string p2 = next_reg("ssc");
        emit(p2 + " = call ptr @np_str_concat(ptr " + p1 + ", ptr " + fs + ")");
        acc = p2;
    }
    std::string fin = next_reg("ssfin");
    emit(fin + " = call ptr @np_str_concat(ptr " + acc + ", ptr " + intern_string(")") + ")");
    emit("ret ptr " + fin);
    body_out_ << "}\n\n";

    // 2. @__np_struct_eq_<name>(ptr %lhs, ptr %rhs) -> i1
    local_ptrs_.clear();
    local_types_.clear();
    loop_stack_.clear();
    reg_counter_ = 0;
    label_counter_ = 0;
    try_depth_ = 0;
    current_ret_type_ = Type::make_prim(TypeKind::Bool);
    block_terminated_ = false;
    current_sp_md_id_ = -1;
    current_dbg_loc_id_ = -1;

    body_out_ << "define internal i1 @__np_struct_eq_" << ts.name << "(ptr %lhs, ptr %rhs) {\n";
    emit_label("entry");
    std::string same = next_reg("same");
    std::string ret_true_lbl = next_label("seq.true");
    std::string chk_null_lbl = next_label("seq.chknull");
    std::string ret_false_lbl = next_label("seq.false");
    std::string cmp_lbl = next_label("seq.cmp");
    emit(same + " = icmp eq ptr %lhs, %rhs");
    emit("br i1 " + same + ", label %" + ret_true_lbl + ", label %" + chk_null_lbl);

    emit_label(ret_true_lbl);
    emit("ret i1 true");

    emit_label(chk_null_lbl);
    std::string lnull = next_reg("lnull");
    std::string rnull = next_reg("rnull");
    std::string any_null = next_reg("anull");
    emit(lnull + " = icmp eq ptr %lhs, null");
    emit(rnull + " = icmp eq ptr %rhs, null");
    emit(any_null + " = or i1 " + lnull + ", " + rnull);
    emit("br i1 " + any_null + ", label %" + ret_false_lbl + ", label %" + cmp_lbl);

    emit_label(ret_false_lbl);
    emit("ret i1 false");

    emit_label(cmp_lbl);
    std::string eq_acc = "true";
    for (size_t i = 0; i < ts.fields.size(); ++i) {
        const auto& sf = ts.fields[i];
        std::string lp = next_reg("slp");
        std::string rp = next_reg("srp");
        emit(lp + " = getelementptr inbounds %struct." + ts.name + ", ptr %lhs, i32 0, i32 " + std::to_string(i));
        emit(rp + " = getelementptr inbounds %struct." + ts.name + ", ptr %rhs, i32 0, i32 " + std::to_string(i));
        std::string lv = emit_struct_field_load(lp, sf);
        std::string rv = emit_struct_field_load(rp, sf);
        std::string eq_i = emit_value_eq(lv, rv, sf.type);
        if (i == 0) {
            eq_acc = eq_i;
        } else {
            std::string nxt = next_reg("sand");
            emit(nxt + " = and i1 " + eq_acc + ", " + eq_i);
            eq_acc = nxt;
        }
    }
    emit("ret i1 " + eq_acc);
    body_out_ << "}\n\n";
}

void CodeGen::emit_function(const TypedFunc& fn) {
    local_ptrs_.clear();
    local_types_.clear();
    loop_stack_.clear();
    reg_counter_ = 0;
    label_counter_ = 0;
    try_depth_ = 0;
    defer_stack_.clear();
    current_ret_type_ = fn.return_type;
    block_terminated_ = false;

    if (cg_opts_.debug_info) {
        current_sp_md_id_ = create_di_subprogram(fn.display_name, fn.symbol, fn.loc);
        current_dbg_loc_id_ = get_or_create_di_loc(fn.loc.line, fn.loc.col, current_sp_md_id_);
    } else {
        current_sp_md_id_ = -1;
        current_dbg_loc_id_ = -1;
    }

    body_out_ << "; Function: " << fn.display_name << "\n";
    body_out_ << "define " << llvm_type(fn.return_type) << " @" << fn.symbol << "(";
    bool first_param = true;
    if (fn.is_closure) {
        body_out_ << "ptr %__env";
        first_param = false;
    }
    for (size_t i = 0; i < fn.params.size(); ++i) {
        if (!first_param) body_out_ << ", ";
        first_param = false;
        body_out_ << llvm_type(fn.params[i].type) << " %arg." << fn.params[i].name;
    }
    body_out_ << ")";
    if (cg_opts_.debug_info && current_sp_md_id_ >= 0) {
        body_out_ << " !dbg !" << current_sp_md_id_;
    }
    body_out_ << " {\n";

    emit_label("entry");

    // Allocate slots for parameters so they are mutable like Python locals
    for (size_t pi = 0; pi < fn.params.size(); ++pi) {
        const auto& p = fn.params[pi];
        std::string slot = "%p." + p.name;
        std::string ty = llvm_type(p.type);
        emit(slot + " = alloca " + ty);
        emit("store " + ty + " %arg." + p.name + ", ptr " + slot);
        local_ptrs_[p.name] = slot;
        local_types_[p.name] = p.type;
        emit_dbg_local_var(p.name, slot, p.type, fn.loc.line, static_cast<int>(pi + 1));
    }

    // Unpack closure captures from %__env
    if (fn.is_closure) {
        for (size_t i = 0; i < fn.captures.size(); ++i) {
            const auto& c = fn.captures[i];
            std::string ep = next_reg("ce_p");
            std::string raw = next_reg("ce_r");
            emit(ep + " = getelementptr inbounds i64, ptr %__env, i64 " + std::to_string(i));
            emit(raw + " = load i64, ptr " + ep);
            std::string val = unpack_from_i64(raw, c.type);
            std::string slot = "%cap." + c.name;
            std::string cty = llvm_type(c.type);
            emit(slot + " = alloca " + cty);
            emit("store " + cty + " " + val + ", ptr " + slot);
            local_ptrs_[c.name] = slot;
            local_types_[c.name] = c.type;
        }
    }

    // Allocate & zero-initialize all function locals in entry block (guarantees SSA dominance)
    for (const auto& l : fn.locals) {
        std::string slot = "%v." + l.name;
        std::string ty = llvm_type(l.type);
        emit(slot + " = alloca " + ty);
        emit("store " + ty + " " + llvm_zero(l.type) + ", ptr " + slot);
        local_ptrs_[l.name] = slot;
        local_types_[l.name] = l.type;
        emit_dbg_local_var(l.name, slot, l.type, fn.loc.line, 0);
    }

    current_trace_file_ = fn.loc.file;
    last_trace_line_ = fn.loc.line;
    if (cg_opts_.emit_trace) {
        std::string trace_fn = intern_string(fn.display_name);
        std::string trace_file = intern_string(fn.loc.file.empty() ? "<unknown>" : fn.loc.file);
        emit("call void @np_trace_push(ptr " + trace_fn + ", ptr " + trace_file + ", i64 " + std::to_string(fn.loc.line) + ")");
    }

    emit_stmts(fn.body);

    if (!block_terminated_) {
        emit_defers_down_to(0);
    }
    defer_stack_.clear();

    if (!block_terminated_) {
        if (cg_opts_.emit_trace) {
            emit("call void @np_trace_pop()");
        }
        if (fn.return_type->kind == TypeKind::Void) {
            emit("ret void");
        } else {
            emit("ret " + llvm_type(fn.return_type) + " " + llvm_zero(fn.return_type));
        }
    }

    body_out_ << "}\n\n";
    current_sp_md_id_ = -1;
    current_dbg_loc_id_ = -1;
}

void CodeGen::emit_shared_init(const TypedProgram& prog) {
    local_ptrs_.clear();
    local_types_.clear();
    loop_stack_.clear();
    reg_counter_ = 0;
    label_counter_ = 0;
    try_depth_ = 0;
    current_ret_type_ = Type::make_prim(TypeKind::Void);
    block_terminated_ = false;
    current_sp_md_id_ = -1;
    current_dbg_loc_id_ = -1;

    body_out_ << "; Shared library / export module initializer\n";
    body_out_ << "define internal void @__np_module_init() {\n";
    emit_label("entry");
    std::string inited = next_reg("inited");
    emit(inited + " = load i1, ptr @__np_dll_inited");
    std::string init_lbl = next_label("init");
    std::string done_lbl = next_label("done");
    emit("br i1 " + inited + ", label %" + done_lbl + ", label %" + init_lbl);

    emit_label(init_lbl);
    emit("store i1 true, ptr @__np_dll_inited");
    emit("call void @np_gc_init(ptr @__np_dll_gc_anchor)");
    for (const auto& g : prog.globals) {
        if (llvm_type(g.type) == "ptr") {
            emit("call void @np_gc_add_root(ptr @" + g.llvm_name + ")");
        }
    }
    if (!prog.top_level_stmts.empty()) {
        emit_stmts(prog.top_level_stmts);
    }
    if (!block_terminated_) {
        emit("br label %" + done_lbl);
    }
    emit_label(done_lbl);
    emit("ret void");
    body_out_ << "}\n\n";
}

void CodeGen::emit_main(const TypedProgram& prog) {
    local_ptrs_.clear();
    local_types_.clear();
    loop_stack_.clear();
    reg_counter_ = 0;
    label_counter_ = 0;
    try_depth_ = 0;
    defer_stack_.clear();
    current_ret_type_ = Type::make_prim(TypeKind::Int);
    block_terminated_ = false;

    if (cg_opts_.debug_info) {
        SourceLoc main_loc{cg_opts_.source_file, 1, 1};
        current_sp_md_id_ = create_di_subprogram("main", "main", main_loc);
        current_dbg_loc_id_ = get_or_create_di_loc(1, 1, current_sp_md_id_);
    } else {
        current_sp_md_id_ = -1;
        current_dbg_loc_id_ = -1;
    }

    body_out_ << "; Program entry point\n";
    body_out_ << "define i32 @main(i32 %argc, ptr %argv)";
    if (cg_opts_.debug_info && current_sp_md_id_ >= 0) {
        body_out_ << " !dbg !" << current_sp_md_id_;
    }
    body_out_ << " {\n";
    emit_label("entry");
    emit("%gc.anchor = alloca i64");
    emit("store i64 0, ptr %gc.anchor");
    emit("call void @np_gc_init(ptr %gc.anchor)");
    for (const auto& g : prog.globals) {
        if (llvm_type(g.type) == "ptr") {
            emit("call void @np_gc_add_root(ptr @" + g.llvm_name + ")");
        }
    }
    emit("call void @np_init_args(i32 %argc, ptr %argv)");
    current_trace_file_ = cg_opts_.source_file;
    last_trace_line_ = 1;
    if (cg_opts_.emit_trace) {
        std::string mod_fn = intern_string("<module>");
        std::string mod_file = intern_string(cg_opts_.source_file.empty() ? "<module>" : cg_opts_.source_file);
        emit("call void @np_trace_push(ptr " + mod_fn + ", ptr " + mod_file + ", i64 1)");
    }

    if (!prog.exports.empty()) {
        emit("call void @__np_module_init()");
    } else if (!prog.top_level_stmts.empty()) {
        emit_stmts(prog.top_level_stmts);
    }

    if (!block_terminated_) {
        emit_defers_down_to(0);
    }
    defer_stack_.clear();

    if (!block_terminated_) {
        if (!prog.entry_main_symbol.empty()) {
            if (prog.entry_main_return_type && prog.entry_main_return_type->kind == TypeKind::Int) {
                std::string r = next_reg("ret");
                std::string r32 = next_reg("ret32");
                emit(r + " = call i64 @" + prog.entry_main_symbol + "()");
                emit(r32 + " = trunc i64 " + r + " to i32");
                if (cg_opts_.emit_trace) emit("call void @np_trace_pop()");
                emit("ret i32 " + r32);
            } else {
                std::string rty = llvm_type(prog.entry_main_return_type);
                if (rty == "void") {
                    emit("call void @" + prog.entry_main_symbol + "()");
                } else {
                    std::string r = next_reg("ignored");
                    emit(r + " = call " + rty + " @" + prog.entry_main_symbol + "()");
                }
                if (cg_opts_.emit_trace) emit("call void @np_trace_pop()");
                emit("ret i32 0");
            }
        } else {
            if (cg_opts_.emit_trace) emit("call void @np_trace_pop()");
            emit("ret i32 0");
        }
    }

    body_out_ << "}\n";
    current_sp_md_id_ = -1;
    current_dbg_loc_id_ = -1;
}

void CodeGen::emit_defers_down_to(size_t target_depth) {
    if (defer_stack_.size() <= target_depth) return;
    // Snapshot and run in LIFO order while preventing recursive re-trigger
    std::vector<const Stmt*> to_run;
    for (size_t i = defer_stack_.size(); i > target_depth; --i) {
        to_run.push_back(defer_stack_[i - 1]);
    }
    auto saved = defer_stack_;
    defer_stack_.resize(target_depth);
    for (const Stmt* ds : to_run) {
        if (ds && !block_terminated_) {
            emit_stmt(*ds);
        }
    }
    defer_stack_ = std::move(saved);
}


} // namespace newpy
