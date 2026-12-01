#pragma once

#include "common.hpp"
#include <memory>
#include <string>

namespace newpy {

enum class TypeKind {
    Int,
    Float,
    Bool,
    Str,
    Void,
    Ptr,
    Bytes,
    List,
    Dict,
    Tuple,
    Class,
    Optional,
    Enum,
    Func,
    TypeVar
};

struct Type {
    TypeKind kind;
    std::shared_ptr<Type> elem;      // for List and Optional
    std::shared_ptr<Type> key_type;  // for Dict
    std::shared_ptr<Type> val_type;  // for Dict
    std::vector<std::shared_ptr<Type>> tuple_elems; // for Tuple
    std::vector<std::shared_ptr<Type>> param_types; // for Func
    std::shared_ptr<Type> return_type;              // for Func
    std::string class_name;          // for Class
    std::string enum_name;           // for Enum
    int var_id = -1;                 // for TypeVar
    std::shared_ptr<Type> link;      // for Union-Find resolution of TypeVar

    static std::shared_ptr<Type> make_prim(TypeKind k) {
        auto t = std::make_shared<Type>();
        t->kind = k;
        return t;
    }

    static std::shared_ptr<Type> make_list(std::shared_ptr<Type> el) {
        auto t = std::make_shared<Type>();
        t->kind = TypeKind::List;
        t->elem = std::move(el);
        return t;
    }

    static std::shared_ptr<Type> make_dict(std::shared_ptr<Type> k, std::shared_ptr<Type> v) {
        auto t = std::make_shared<Type>();
        t->kind = TypeKind::Dict;
        t->key_type = std::move(k);
        t->val_type = std::move(v);
        return t;
    }

    static std::shared_ptr<Type> make_tuple(std::vector<std::shared_ptr<Type>> elems) {
        auto t = std::make_shared<Type>();
        t->kind = TypeKind::Tuple;
        t->tuple_elems = std::move(elems);
        return t;
    }

    static std::shared_ptr<Type> make_class(std::string name) {
        auto t = std::make_shared<Type>();
        t->kind = TypeKind::Class;
        t->class_name = std::move(name);
        return t;
    }

    static std::shared_ptr<Type> make_optional(std::shared_ptr<Type> inner) {
        auto t = std::make_shared<Type>();
        t->kind = TypeKind::Optional;
        t->elem = std::move(inner);
        return t;
    }

    static std::shared_ptr<Type> make_enum(std::string name) {
        auto t = std::make_shared<Type>();
        t->kind = TypeKind::Enum;
        t->enum_name = std::move(name);
        return t;
    }

    static std::shared_ptr<Type> make_func(std::vector<std::shared_ptr<Type>> params, std::shared_ptr<Type> ret) {
        auto t = std::make_shared<Type>();
        t->kind = TypeKind::Func;
        t->param_types = std::move(params);
        t->return_type = std::move(ret);
        return t;
    }

    static std::shared_ptr<Type> make_var(int id) {
        auto t = std::make_shared<Type>();
        t->kind = TypeKind::TypeVar;
        t->var_id = id;
        return t;
    }
};

using TypePtr = std::shared_ptr<Type>;

class TypeEngine {
public:
    TypeEngine()
        : int_(Type::make_prim(TypeKind::Int)),
          float_(Type::make_prim(TypeKind::Float)),
          bool_(Type::make_prim(TypeKind::Bool)),
          str_(Type::make_prim(TypeKind::Str)),
          void_(Type::make_prim(TypeKind::Void)),
          ptr_(Type::make_prim(TypeKind::Ptr)),
          bytes_(Type::make_prim(TypeKind::Bytes)) {}

    TypePtr t_int() const { return int_; }
    TypePtr t_float() const { return float_; }
    TypePtr t_bool() const { return bool_; }
    TypePtr t_str() const { return str_; }
    TypePtr t_void() const { return void_; }
    TypePtr t_ptr() const { return ptr_; }
    TypePtr t_bytes() const { return bytes_; }
    TypePtr t_list(TypePtr elem) const { return Type::make_list(std::move(elem)); }
    TypePtr t_dict(TypePtr k, TypePtr v) const { return Type::make_dict(std::move(k), std::move(v)); }
    TypePtr t_tuple(std::vector<TypePtr> elems) const { return Type::make_tuple(std::move(elems)); }
    TypePtr t_class(const std::string& name) const { return Type::make_class(name); }
    TypePtr t_optional(TypePtr inner) const { return Type::make_optional(std::move(inner)); }
    TypePtr t_enum(const std::string& name) const { return Type::make_enum(name); }
    TypePtr t_func(std::vector<TypePtr> params, TypePtr ret) const {
        return Type::make_func(std::move(params), std::move(ret));
    }
    TypePtr fresh_var() { return Type::make_var(next_var_id_++); }

    TypePtr resolve(TypePtr t) const {
        if (!t) return nullptr;
        while (t->kind == TypeKind::TypeVar && t->link) {
            t = t->link;
        }
        if ((t->kind == TypeKind::List || t->kind == TypeKind::Optional) && t->elem) {
            TypePtr r = resolve(t->elem);
            if (r != t->elem) {
                t->elem = r;
            }
        } else if (t->kind == TypeKind::Dict) {
            if (t->key_type) {
                TypePtr rk = resolve(t->key_type);
                if (rk != t->key_type) t->key_type = rk;
            }
            if (t->val_type) {
                TypePtr rv = resolve(t->val_type);
                if (rv != t->val_type) t->val_type = rv;
            }
        } else if (t->kind == TypeKind::Tuple) {
            for (auto& el : t->tuple_elems) {
                el = resolve(el);
            }
        } else if (t->kind == TypeKind::Func) {
            for (auto& pt : t->param_types) {
                pt = resolve(pt);
            }
            if (t->return_type) {
                t->return_type = resolve(t->return_type);
            }
        }
        return t;
    }

    bool occurs(int var_id, TypePtr t) const {
        t = resolve(t);
        if (!t) return false;
        if (t->kind == TypeKind::TypeVar) return t->var_id == var_id;
        if (t->kind == TypeKind::List || t->kind == TypeKind::Optional) return occurs(var_id, t->elem);
        if (t->kind == TypeKind::Dict) return occurs(var_id, t->key_type) || occurs(var_id, t->val_type);
        if (t->kind == TypeKind::Tuple) {
            for (const auto& el : t->tuple_elems) {
                if (occurs(var_id, el)) return true;
            }
        }
        if (t->kind == TypeKind::Func) {
            for (const auto& pt : t->param_types) {
                if (occurs(var_id, pt)) return true;
            }
            if (occurs(var_id, t->return_type)) return true;
        }
        return false;
    }

    bool contains_typevar(TypePtr t) const {
        t = resolve(t);
        if (!t) return false;
        if (t->kind == TypeKind::TypeVar) return true;
        if (t->kind == TypeKind::List || t->kind == TypeKind::Optional) return contains_typevar(t->elem);
        if (t->kind == TypeKind::Dict) return contains_typevar(t->key_type) || contains_typevar(t->val_type);
        if (t->kind == TypeKind::Tuple) {
            for (const auto& el : t->tuple_elems) {
                if (contains_typevar(el)) return true;
            }
        }
        if (t->kind == TypeKind::Func) {
            for (const auto& pt : t->param_types) {
                if (contains_typevar(pt)) return true;
            }
            if (contains_typevar(t->return_type)) return true;
        }
        return false;
    }

    bool equals(TypePtr a, TypePtr b) const {
        a = resolve(a);
        b = resolve(b);
        if (a == b) return true;
        if (!a || !b || a->kind != b->kind) return false;
        switch (a->kind) {
            case TypeKind::List: return equals(a->elem, b->elem);
            case TypeKind::Optional: return equals(a->elem, b->elem);
            case TypeKind::Dict: return equals(a->key_type, b->key_type) && equals(a->val_type, b->val_type);
            case TypeKind::Tuple:
                if (a->tuple_elems.size() != b->tuple_elems.size()) return false;
                for (size_t i = 0; i < a->tuple_elems.size(); ++i) {
                    if (!equals(a->tuple_elems[i], b->tuple_elems[i])) return false;
                }
                return true;
            case TypeKind::Func:
                if (a->param_types.size() != b->param_types.size()) return false;
                for (size_t i = 0; i < a->param_types.size(); ++i) {
                    if (!equals(a->param_types[i], b->param_types[i])) return false;
                }
                return equals(a->return_type, b->return_type);
            case TypeKind::Class: return a->class_name == b->class_name;
            case TypeKind::Enum: return a->enum_name == b->enum_name;
            case TypeKind::TypeVar: return a->var_id == b->var_id;
            default: return true;
        }
    }

    void unify(TypePtr a, TypePtr b, const SourceLoc& loc, const std::string& context = "") {
        a = resolve(a);
        b = resolve(b);
        if (a == b) return;

        if (a->kind == TypeKind::TypeVar) {
            if (occurs(a->var_id, b)) {
                throw CompileError(loc, "infinite recursive type detected while inferring " + to_string(b));
            }
            a->link = b;
            return;
        }
        if (b->kind == TypeKind::TypeVar) {
            if (occurs(b->var_id, a)) {
                throw CompileError(loc, "infinite recursive type detected while inferring " + to_string(a));
            }
            b->link = a;
            return;
        }

        if (a->kind == TypeKind::List && b->kind == TypeKind::List) {
            unify(a->elem, b->elem, loc, context);
            return;
        }

        if (a->kind == TypeKind::Optional && b->kind == TypeKind::Optional) {
            unify(a->elem, b->elem, loc, context);
            return;
        }

        if (a->kind == TypeKind::Dict && b->kind == TypeKind::Dict) {
            unify(a->key_type, b->key_type, loc, context);
            unify(a->val_type, b->val_type, loc, context);
            return;
        }

        if (a->kind == TypeKind::Tuple && b->kind == TypeKind::Tuple &&
            a->tuple_elems.size() == b->tuple_elems.size()) {
            for (size_t i = 0; i < a->tuple_elems.size(); ++i) {
                unify(a->tuple_elems[i], b->tuple_elems[i], loc, context);
            }
            return;
        }

        if (a->kind == TypeKind::Class && b->kind == TypeKind::Class &&
            a->class_name == b->class_name) {
            return;
        }

        if (a->kind == TypeKind::Enum && b->kind == TypeKind::Enum &&
            a->enum_name == b->enum_name) {
            return;
        }

        if (a->kind == TypeKind::Func && b->kind == TypeKind::Func &&
            a->param_types.size() == b->param_types.size()) {
            for (size_t i = 0; i < a->param_types.size(); ++i) {
                unify(a->param_types[i], b->param_types[i], loc, context);
            }
            unify(a->return_type, b->return_type, loc, context);
            return;
        }

        if (a->kind == b->kind &&
            a->kind != TypeKind::List &&
            a->kind != TypeKind::Optional &&
            a->kind != TypeKind::Dict &&
            a->kind != TypeKind::Tuple &&
            a->kind != TypeKind::Class &&
            a->kind != TypeKind::Enum &&
            a->kind != TypeKind::Func) {
            return;
        }

        std::string msg = "type mismatch: expected '" + to_string(a) + "', got '" + to_string(b) + "'";
        if (!context.empty()) msg += " (" + context + ")";
        throw CompileError(loc, msg);
    }

    std::string to_string(TypePtr t) const {
        t = resolve(t);
        if (!t) return "<null>";
        switch (t->kind) {
            case TypeKind::Int: return "int";
            case TypeKind::Float: return "float";
            case TypeKind::Bool: return "bool";
            case TypeKind::Str: return "str";
            case TypeKind::Void: return "void";
            case TypeKind::Ptr: return "ptr";
            case TypeKind::Bytes: return "bytes";
            case TypeKind::List: return "list[" + to_string(t->elem) + "]";
            case TypeKind::Dict: return "dict[" + to_string(t->key_type) + ", " + to_string(t->val_type) + "]";
            case TypeKind::Tuple: {
                std::string s = "tuple[";
                for (size_t i = 0; i < t->tuple_elems.size(); ++i) {
                    if (i > 0) s += ", ";
                    s += to_string(t->tuple_elems[i]);
                }
                s += "]";
                return s;
            }
            case TypeKind::Class: return t->class_name;
            case TypeKind::Optional: return to_string(t->elem) + "?";
            case TypeKind::Enum: return t->enum_name;
            case TypeKind::Func: {
                std::string s = "(";
                for (size_t i = 0; i < t->param_types.size(); ++i) {
                    if (i > 0) s += ", ";
                    s += to_string(t->param_types[i]);
                }
                s += ") -> " + to_string(t->return_type);
                return s;
            }
            case TypeKind::TypeVar: return "?T" + std::to_string(t->var_id);
        }
        return "<unknown>";
    }

    std::string mangle(TypePtr t) const {
        t = resolve(t);
        switch (t->kind) {
            case TypeKind::Int: return "int";
            case TypeKind::Float: return "float";
            case TypeKind::Bool: return "bool";
            case TypeKind::Str: return "str";
            case TypeKind::Void: return "void";
            case TypeKind::Ptr: return "ptr";
            case TypeKind::Bytes: return "bytes";
            case TypeKind::List: return "list_" + mangle(t->elem);
            case TypeKind::Optional: return "opt_" + mangle(t->elem);
            case TypeKind::Dict: return "dict_" + mangle(t->key_type) + "_" + mangle(t->val_type);
            case TypeKind::Tuple: {
                std::string s = "tup_" + std::to_string(t->tuple_elems.size());
                for (const auto& el : t->tuple_elems) {
                    s += "_" + mangle(el);
                }
                return s;
            }
            case TypeKind::Class: return "cls_" + t->class_name;
            case TypeKind::Enum: return "enum_" + t->enum_name;
            case TypeKind::Func: {
                std::string s = "fn_" + std::to_string(t->param_types.size());
                for (const auto& pt : t->param_types) {
                    s += "_" + mangle(pt);
                }
                s += "_r_" + mangle(t->return_type);
                return s;
            }
            case TypeKind::TypeVar: return "tvar_" + std::to_string(t->var_id);
        }
        return "unk";
    }

    static bool is_numeric(TypePtr t) {
        return t && (t->kind == TypeKind::Int || t->kind == TypeKind::Float);
    }

private:
    TypePtr int_;
    TypePtr float_;
    TypePtr bool_;
    TypePtr str_;
    TypePtr void_;
    TypePtr ptr_;
    TypePtr bytes_;
    int next_var_id_ = 0;
};

} // namespace newpy
