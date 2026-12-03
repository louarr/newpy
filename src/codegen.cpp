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

template <typename EmitFn, typename RegFn>
static std::string marshal_to_ffi(const std::string& val, FfiType t, EmitFn&& emit_fn, RegFn&& reg_fn) {
    switch (t) {
        case FfiType::I8:
        case FfiType::U8: {
            std::string r = reg_fn("ffi_t8");
            emit_fn(r + " = trunc i64 " + val + " to i8");
            return r;
        }
        case FfiType::I16:
        case FfiType::U16: {
            std::string r = reg_fn("ffi_t16");
            emit_fn(r + " = trunc i64 " + val + " to i16");
            return r;
        }
        case FfiType::I32:
        case FfiType::U32: {
            std::string r = reg_fn("ffi_t32");
            emit_fn(r + " = trunc i64 " + val + " to i32");
            return r;
        }
        case FfiType::F32: {
            std::string r = reg_fn("ffi_f32");
            emit_fn(r + " = fptrunc double " + val + " to float");
            return r;
        }
        default:
            return val;
    }
}

template <typename EmitFn, typename RegFn>
static std::string marshal_from_ffi(const std::string& val, FfiType t, EmitFn&& emit_fn, RegFn&& reg_fn) {
    switch (t) {
        case FfiType::I8: {
            std::string r = reg_fn("ffi_s8");
            emit_fn(r + " = sext i8 " + val + " to i64");
            return r;
        }
        case FfiType::U8: {
            std::string r = reg_fn("ffi_z8");
            emit_fn(r + " = zext i8 " + val + " to i64");
            return r;
        }
        case FfiType::I16: {
            std::string r = reg_fn("ffi_s16");
            emit_fn(r + " = sext i16 " + val + " to i64");
            return r;
        }
        case FfiType::U16: {
            std::string r = reg_fn("ffi_z16");
            emit_fn(r + " = zext i16 " + val + " to i64");
            return r;
        }
        case FfiType::I32: {
            std::string r = reg_fn("ffi_s32");
            emit_fn(r + " = sext i32 " + val + " to i64");
            return r;
        }
        case FfiType::U32: {
            std::string r = reg_fn("ffi_z32");
            emit_fn(r + " = zext i32 " + val + " to i64");
            return r;
        }
        case FfiType::F32: {
            std::string r = reg_fn("ffi_f64");
            emit_fn(r + " = fpext float " + val + " to double");
            return r;
        }
        default:
            return val;
    }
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
            std::string r = next_reg("estr");
            emit(r + " = call ptr @__np_enum_str_" + ty->enum_name + "(ptr " + val + ")");
            return r;
        }
        case TypeKind::Struct: {
            std::string r = next_reg("sstr");
            emit(r + " = call ptr @__np_struct_str_" + ty->struct_name + "(ptr " + val + ")");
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
        std::string r = next_reg("eeq");
        emit(r + " = call i1 @__np_enum_eq_" + ty->enum_name + "(ptr " + lhs + ", ptr " + rhs + ")");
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
        std::string r = next_reg("seq");
        emit(r + " = call i1 @__np_struct_eq_" + ty->struct_name + "(ptr " + lhs + ", ptr " + rhs + ")");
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
    if (cg_opts_.debug_info) {
        cu_md_id_ = next_md_id_++;
        int cu_file_id = get_or_create_di_file(cg_opts_.source_file.empty() ? "<module>" : cg_opts_.source_file);
        int empty_id = next_md_id_++;
        sub_type_md_id_ = next_md_id_++;
        dbg_metadata_lines_.push_back(
            "!" + std::to_string(cu_md_id_) +
            " = distinct !DICompileUnit(language: DW_LANG_Python, file: !" + std::to_string(cu_file_id) +
            ", producer: \"newpyc\", isOptimized: false, runtimeVersion: 0, emissionKind: FullDebug)"
        );
        dbg_metadata_lines_.push_back("!" + std::to_string(empty_id) + " = !{}");
        dbg_metadata_lines_.push_back(
            "!" + std::to_string(sub_type_md_id_) + " = !DISubroutineType(types: !" + std::to_string(empty_id) + ")"
        );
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
    if (!prog.globals.empty()) {
        mod << "; Global variables\n";
        for (const auto& g : prog.globals) {
            mod << "@" << g.llvm_name << " = internal global "
                << llvm_type(g.type) << " " << llvm_zero(g.type) << "\n";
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
    for (const auto& p : fn.params) {
        std::string slot = "%p." + p.name;
        std::string ty = llvm_type(p.type);
        emit(slot + " = alloca " + ty);
        emit("store " + ty + " %arg." + p.name + ", ptr " + slot);
        local_ptrs_[p.name] = slot;
        local_types_[p.name] = p.type;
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
    }

    std::string trace_fn = intern_string(fn.display_name);
    std::string trace_file = intern_string(fn.loc.file.empty() ? "<unknown>" : fn.loc.file);
    emit("call void @np_trace_push(ptr " + trace_fn + ", ptr " + trace_file + ", i64 " + std::to_string(fn.loc.line) + ")");

    emit_stmts(fn.body);

    if (!block_terminated_) {
        emit_defers_down_to(0);
    }
    defer_stack_.clear();

    if (!block_terminated_) {
        emit("call void @np_trace_pop()");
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
                emit("ret i32 " + r32);
            } else {
                std::string rty = llvm_type(prog.entry_main_return_type);
                if (rty == "void") {
                    emit("call void @" + prog.entry_main_symbol + "()");
                } else {
                    std::string r = next_reg("ignored");
                    emit(r + " = call " + rty + " @" + prog.entry_main_symbol + "()");
                }
                emit("ret i32 0");
            }
        } else {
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
        default: break;
    }
    return r;
}

void CodeGen::emit_stmt(const Stmt& stmt) {
    if (block_terminated_) return;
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

                if (idx->object->inferred_type->kind == TypeKind::Dict) {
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
                emit("call void @np_trace_pop()");
                emit("ret " + llvm_type(current_ret_type_) + " " + v);
            } else {
                emit_defers_down_to(0);
                for (int td = 0; td < try_depth_; ++td) {
                    emit("call void @np_try_pop()");
                }
                emit("call void @np_trace_pop()");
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

std::string CodeGen::emit_expr(const Expr& expr) {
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
            // Neg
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

    if (bin.op == BinOp::Add && !bin.dunder_symbol.empty()) {
        std::string r = next_reg("dadd");
        emit(r + " = call " + llvm_type(res_ty) + " @" + bin.dunder_symbol + "(" +
             llvm_type(lt) + " " + lhs + ", " + llvm_type(rt) + " " + rhs + ")");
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
