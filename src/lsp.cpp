#include "lsp.hpp"

#include "common.hpp"
#include "lexer.hpp"
#include "parser.hpp"
#include "module_loader.hpp"
#include "typechecker.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace fs = std::filesystem;

namespace newpy {

namespace {

// ---- Minimal JSON helpers for LSP JSON-RPC 2.0 ----

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

bool extract_json_string(const std::string& json, const std::string& key, std::string& out, size_t start_pos = 0) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle, start_pos);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
    if (pos >= json.size() || json[pos] != '"') return false;
    ++pos;
    std::string res;
    while (pos < json.size()) {
        char c = json[pos++];
        if (c == '"') {
            out = res;
            return true;
        }
        if (c == '\\' && pos < json.size()) {
            char e = json[pos++];
            switch (e) {
                case '"': res.push_back('"'); break;
                case '\\': res.push_back('\\'); break;
                case '/': res.push_back('/'); break;
                case 'b': res.push_back('\b'); break;
                case 'f': res.push_back('\f'); break;
                case 'n': res.push_back('\n'); break;
                case 'r': res.push_back('\r'); break;
                case 't': res.push_back('\t'); break;
                default: res.push_back(e); break;
            }
        } else {
            res.push_back(c);
        }
    }
    return false;
}

bool extract_json_int(const std::string& json, const std::string& key, int& out, size_t start_pos = 0) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle, start_pos);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
    if (pos >= json.size()) return false;
    size_t end = pos;
    if (json[end] == '-') ++end;
    while (end < json.size() && std::isdigit(static_cast<unsigned char>(json[end]))) ++end;
    if (end == pos) return false;
    out = std::stoi(json.substr(pos, end - pos));
    return true;
}

bool extract_json_bool(const std::string& json, const std::string& key, bool& out, size_t start_pos = 0) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle, start_pos);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
    if (json.compare(pos, 4, "true") == 0) { out = true; return true; }
    if (json.compare(pos, 5, "false") == 0) { out = false; return true; }
    return false;
}

bool extract_json_id(const std::string& json, std::string& raw_id) {
    std::string needle = "\"id\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
    if (pos >= json.size()) return false;
    if (json[pos] == '"') {
        size_t end = json.find('"', pos + 1);
        if (end == std::string::npos) return false;
        raw_id = json.substr(pos, end - pos + 1);
        return true;
    }
    size_t end = pos;
    if (json[end] == '-') ++end;
    while (end < json.size() && std::isdigit(static_cast<unsigned char>(json[end]))) ++end;
    if (end == pos) return false;
    raw_id = json.substr(pos, end - pos);
    return true;
}

std::string uri_to_path(const std::string& uri) {
    std::string p = uri;
    if (p.rfind("file:///", 0) == 0) {
        p = p.substr(8);
#ifndef _WIN32
        p = "/" + p;
#endif
    } else if (p.rfind("file://", 0) == 0) {
        p = p.substr(7);
    }
    // Decode %XX
    std::string out;
    for (size_t i = 0; i < p.size(); ++i) {
        if (p[i] == '%' && i + 2 < p.size() &&
            std::isxdigit(static_cast<unsigned char>(p[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(p[i + 2]))) {
            int val = std::stoi(p.substr(i + 1, 2), nullptr, 16);
            out.push_back(static_cast<char>(val));
            i += 2;
        } else {
            out.push_back(p[i]);
        }
    }
    return out;
}

void send_lsp_message(const std::string& body) {
    std::cout << "Content-Length: " << body.size() << "\r\n\r\n" << body;
    std::cout.flush();
}

bool read_lsp_message(std::string& body) {
    int content_length = -1;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) break;
        const std::string prefix = "Content-Length:";
        if (line.size() >= prefix.size() &&
            std::equal(prefix.begin(), prefix.end(), line.begin(),
                       [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); })) {
            std::string val = line.substr(prefix.size());
            size_t s = 0;
            while (s < val.size() && std::isspace(static_cast<unsigned char>(val[s]))) ++s;
            content_length = std::stoi(val.substr(s));
        }
    }
    if (content_length < 0 || !std::cin) return false;
    body.assign(static_cast<size_t>(content_length), '\0');
    std::cin.read(body.data(), content_length);
    return std::cin.gcount() == content_length;
}

std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> lines;
    std::string cur;
    for (char c : text) {
        if (c == '\n') {
            if (!cur.empty() && cur.back() == '\r') cur.pop_back();
            lines.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    lines.push_back(cur);
    return lines;
}

bool is_ident_char(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

std::string word_at(const std::string& text, int line0, int col0) {
    auto lines = split_lines(text);
    if (line0 < 0 || static_cast<size_t>(line0) >= lines.size()) return "";
    const std::string& line = lines[static_cast<size_t>(line0)];
    if (line.empty()) return "";
    int c = std::clamp(col0, 0, static_cast<int>(line.size()) - 1);
    if (!is_ident_char(line[static_cast<size_t>(c)]) && c > 0) --c;
    if (!is_ident_char(line[static_cast<size_t>(c)])) return "";
    int start = c;
    while (start > 0 && is_ident_char(line[static_cast<size_t>(start - 1)])) --start;
    int end = c + 1;
    while (end < static_cast<int>(line.size()) && is_ident_char(line[static_cast<size_t>(end)])) ++end;
    return line.substr(static_cast<size_t>(start), static_cast<size_t>(end - start));
}

struct SymbolDef {
    std::string name;
    std::string signature;
    int line0 = 0;
    int kind = 12; // 12=Function, 5=Class
};

std::string format_type_annot_lsp(const TypeAnnot& ta) {
    std::string out;
    if (ta.is_func) {
        out += "(";
        for (size_t i = 0; i < ta.param_annots.size(); ++i) {
            if (i > 0) out += ", ";
            out += format_type_annot_lsp(ta.param_annots[i]);
        }
        out += ") -> ";
        out += ta.return_annot ? format_type_annot_lsp(*ta.return_annot) : "void";
    } else {
        if (!ta.module_qualifier.empty()) out += ta.module_qualifier + ".";
        out += ta.name;
        if (!ta.type_args.empty()) {
            out += "[";
            for (size_t i = 0; i < ta.type_args.size(); ++i) {
                if (i > 0) out += ", ";
                out += format_type_annot_lsp(ta.type_args[i]);
            }
            out += "]";
        }
        if (ta.array_size >= 0) {
            out += "[" + std::to_string(ta.array_size) + "]";
        }
    }
    if (ta.is_optional) out += "?";
    return out;
}

std::string format_func_sig_lsp(const FuncDecl& fn) {
    std::string out = "def " + fn.name;
    if (!fn.type_params.empty()) {
        out += "[";
        for (size_t i = 0; i < fn.type_params.size(); ++i) {
            if (i > 0) out += ", ";
            out += fn.type_params[i];
        }
        out += "]";
    }
    out += "(";
    for (size_t i = 0; i < fn.params.size(); ++i) {
        if (i > 0) out += ", ";
        out += fn.params[i].name;
        if (fn.params[i].type_annot) {
            out += ": " + format_type_annot_lsp(*fn.params[i].type_annot);
        }
    }
    out += ")";
    if (fn.return_annot) {
        out += " -> " + format_type_annot_lsp(*fn.return_annot);
    }
    return out;
}

bool parse_ast_for_lsp(const std::string& text, Program& out_prog) {
    try {
        Lexer lex(text, "<lsp>");
        auto toks = lex.tokenize();
        Parser parser(std::move(toks));
        out_prog = parser.parse_program();
        return true;
    } catch (...) {
        return false;
    }
}

std::vector<SymbolDef> extract_symbols_fallback(const std::string& text) {
    std::vector<SymbolDef> syms;
    auto lines = split_lines(text);
    bool in_extern = false;
    for (size_t i = 0; i < lines.size(); ++i) {
        std::string s = lines[i];
        size_t p = 0;
        while (p < s.size() && std::isspace(static_cast<unsigned char>(s[p]))) ++p;
        s = s.substr(p);
        if (s == "extern" || s.rfind("extern ", 0) == 0) {
            in_extern = true;
            continue;
        }
        if (in_extern) {
            if (s == "end") in_extern = false;
            continue;
        }
        if (s.rfind("def ", 0) == 0) {
            size_t end = 4;
            while (end < s.size() && is_ident_char(s[end])) ++end;
            if (end > 4) {
                syms.push_back({s.substr(4, end - 4), s, static_cast<int>(i), 12});
            }
        } else if (s.rfind("class ", 0) == 0) {
            size_t end = 6;
            while (end < s.size() && is_ident_char(s[end])) ++end;
            if (end > 6) {
                syms.push_back({s.substr(6, end - 6), s, static_cast<int>(i), 5});
            }
        } else if (s.rfind("struct ", 0) == 0) {
            size_t end = 7;
            while (end < s.size() && is_ident_char(s[end])) ++end;
            if (end > 7) {
                syms.push_back({s.substr(7, end - 7), s, static_cast<int>(i), 23});
            }
        } else if (s.rfind("enum ", 0) == 0) {
            size_t end = 5;
            while (end < s.size() && is_ident_char(s[end])) ++end;
            if (end > 5) {
                syms.push_back({s.substr(5, end - 5), s, static_cast<int>(i), 10});
            }
        } else if (s.rfind("trait ", 0) == 0) {
            size_t end = 6;
            while (end < s.size() && is_ident_char(s[end])) ++end;
            if (end > 6) {
                syms.push_back({s.substr(6, end - 6), s, static_cast<int>(i), 11});
            }
        } else if (s.rfind("type ", 0) == 0) {
            size_t end = 5;
            while (end < s.size() && is_ident_char(s[end])) ++end;
            if (end > 5 && s.find('=', end) != std::string::npos) {
                syms.push_back({s.substr(5, end - 5), s, static_cast<int>(i), 26});
            }
        } else if (s.rfind("const ", 0) == 0) {
            size_t end = 6;
            while (end < s.size() && is_ident_char(s[end])) ++end;
            if (end > 6) {
                syms.push_back({s.substr(6, end - 6), s, static_cast<int>(i), 14});
            }
        }
    }
    return syms;
}

std::vector<SymbolDef> extract_symbols(const std::string& text) {
    Program prog;
    if (!parse_ast_for_lsp(text, prog)) {
        return extract_symbols_fallback(text);
    }
    std::vector<SymbolDef> syms;
    for (const auto& stmt : prog.statements) {
        if (auto* fn = std::get_if<FuncDecl>(&stmt->node)) {
            int ln = std::max(0, fn->loc.line - 1);
            syms.push_back({fn->name, format_func_sig_lsp(*fn), ln, 12});
        } else if (auto* cls = std::get_if<ClassDecl>(&stmt->node)) {
            int ln = std::max(0, cls->loc.line - 1);
            std::string sig = "class " + cls->name;
            if (!cls->type_params.empty()) {
                sig += "[";
                for (size_t i = 0; i < cls->type_params.size(); ++i) {
                    if (i > 0) sig += ", ";
                    sig += cls->type_params[i];
                }
                sig += "]";
            }
            syms.push_back({cls->name, sig, ln, 5});
            for (const auto& m : cls->methods) {
                syms.push_back({m.name, format_func_sig_lsp(m), std::max(0, m.loc.line - 1), 6});
            }
        } else if (auto* st = std::get_if<StructDecl>(&stmt->node)) {
            syms.push_back({st->name, "struct " + st->name, std::max(0, st->loc.line - 1), 23});
        } else if (auto* en = std::get_if<EnumDecl>(&stmt->node)) {
            std::string sig = "enum " + en->name;
            if (!en->type_params.empty()) {
                sig += "[";
                for (size_t i = 0; i < en->type_params.size(); ++i) {
                    if (i > 0) sig += ", ";
                    sig += en->type_params[i];
                }
                sig += "]";
            }
            syms.push_back({en->name, sig, std::max(0, en->loc.line - 1), 10});
        } else if (auto* tr = std::get_if<TraitDecl>(&stmt->node)) {
            syms.push_back({tr->name, "trait " + tr->name, std::max(0, stmt->loc.line - 1), 11});
            for (const auto& m : tr->methods) {
                std::string msig = "def " + m.name + "(...)";
                if (m.return_annot) msig += " -> " + format_type_annot_lsp(*m.return_annot);
                syms.push_back({m.name, msig, std::max(0, m.loc.line - 1), 6});
            }
        } else if (auto* imp = std::get_if<ImplDecl>(&stmt->node)) {
            for (const auto& m : imp->methods) {
                syms.push_back({m.name, format_func_sig_lsp(m), std::max(0, m.loc.line - 1), 6});
            }
        } else if (auto* ta = std::get_if<TypeAliasDecl>(&stmt->node)) {
            std::string sig = "type " + ta->name;
            if (!ta->type_params.empty()) {
                sig += "[";
                for (size_t i = 0; i < ta->type_params.size(); ++i) {
                    if (i > 0) sig += ", ";
                    sig += ta->type_params[i];
                }
                sig += "]";
            }
            sig += " = " + format_type_annot_lsp(ta->target);
            syms.push_back({ta->name, sig, std::max(0, ta->loc.line - 1), 26});
        } else if (auto* asgn = std::get_if<AssignStmt>(&stmt->node)) {
            if (asgn->is_const) {
                if (auto* v = std::get_if<VarExpr>(&asgn->target->node)) {
                    std::string sig = "const " + v->name;
                    if (asgn->type_annot) sig += ": " + format_type_annot_lsp(*asgn->type_annot);
                    syms.push_back({v->name, sig, std::max(0, stmt->loc.line - 1), 14});
                }
            }
        }
    }
    return syms;
}

std::vector<SymbolDef> extract_class_members_fallback(const std::string& text, const std::string& class_name) {
    std::vector<SymbolDef> out;
    std::unordered_set<std::string> seen;
    auto lines = split_lines(text);
    bool in_block = false;
    bool in_enum = false;
    int block_indent = 0;
    auto matches_header = [&](const std::string& s, const std::string& kw) {
        std::string prefix = kw + " " + class_name;
        return s == prefix || s.rfind(prefix + " ", 0) == 0 ||
               s.rfind(prefix + "(", 0) == 0 || s.rfind(prefix + "[", 0) == 0;
    };
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::string& raw = lines[i];
        size_t p = 0;
        while (p < raw.size() && (raw[p] == ' ' || raw[p] == '\t')) ++p;
        std::string s = raw.substr(p);
        if (s.empty() || s[0] == '#') continue;

        if (!in_block) {
            if (matches_header(s, "class") || matches_header(s, "struct") || matches_header(s, "impl")) {
                in_block = true;
                in_enum = false;
                block_indent = static_cast<int>(p);
            } else if (matches_header(s, "enum")) {
                in_block = true;
                in_enum = true;
                block_indent = static_cast<int>(p);
            }
            continue;
        }
        if (static_cast<int>(p) <= block_indent && s == "end") {
            in_block = false;
            in_enum = false;
            continue;
        }
        if (in_enum) {
            size_t end = 0;
            while (end < s.size() && is_ident_char(s[end])) ++end;
            if (end > 0) {
                std::string vname = s.substr(0, end);
                if (vname != "pass" && seen.insert(vname).second) {
                    out.push_back({vname, s, static_cast<int>(i), 20});
                }
            }
        } else if (s.rfind("def ", 0) == 0) {
            size_t end = 4;
            while (end < s.size() && is_ident_char(s[end])) ++end;
            if (end > 4) {
                std::string mname = s.substr(4, end - 4);
                if (mname != "__init__" && seen.insert(mname).second) {
                    out.push_back({mname, s, static_cast<int>(i), 2});
                }
            }
        } else {
            size_t colon = s.find(':');
            if (colon != std::string::npos && colon > 0) {
                std::string fname = s.substr(0, colon);
                bool ok = true;
                for (char c : fname) {
                    if (!is_ident_char(c)) { ok = false; break; }
                }
                if (ok && !fname.empty() && seen.insert(fname).second) {
                    out.push_back({fname, s, static_cast<int>(i), 5});
                }
            }
        }
    }
    return out;
}

std::vector<SymbolDef> extract_class_members(const std::string& text, const std::string& class_name) {
    Program prog;
    if (!parse_ast_for_lsp(text, prog)) {
        return extract_class_members_fallback(text, class_name);
    }
    // Follow local type alias chains (e.g. `type IntRes = Result[int, str]`)
    std::string target_name = class_name;
    for (int hop = 0; hop < 4; ++hop) {
        bool changed = false;
        for (const auto& stmt : prog.statements) {
            if (auto* ta = std::get_if<TypeAliasDecl>(&stmt->node)) {
                if (ta->name == target_name && !ta->target.name.empty()) {
                    target_name = ta->target.name;
                    changed = true;
                    break;
                }
            }
        }
        if (!changed) break;
    }

    std::vector<SymbolDef> out;
    std::unordered_set<std::string> seen;
    for (const auto& stmt : prog.statements) {
        if (auto* cls = std::get_if<ClassDecl>(&stmt->node)) {
            if (cls->name != target_name) continue;
            for (const auto& f : cls->fields) {
                if (seen.insert(f.name).second) {
                    std::string sig = f.name + (f.type_annot ? (": " + format_type_annot_lsp(*f.type_annot)) : "");
                    out.push_back({f.name, sig, std::max(0, f.loc.line - 1), 5});
                }
            }
            for (const auto& m : cls->methods) {
                if (m.name != "__init__" && seen.insert(m.name).second) {
                    out.push_back({m.name, format_func_sig_lsp(m), std::max(0, m.loc.line - 1), 2});
                }
            }
        } else if (auto* st = std::get_if<StructDecl>(&stmt->node)) {
            if (st->name != target_name) continue;
            for (const auto& f : st->fields) {
                if (seen.insert(f.name).second) {
                    out.push_back({f.name, f.name + ": " + format_type_annot_lsp(f.type_annot), std::max(0, f.loc.line - 1), 5});
                }
            }
        } else if (auto* en = std::get_if<EnumDecl>(&stmt->node)) {
            if (en->name != target_name) continue;
            for (const auto& v : en->variants) {
                if (seen.insert(v.name).second) {
                    std::string sig = v.name;
                    if (!v.payload_annots.empty()) {
                        sig += "(";
                        for (size_t i = 0; i < v.payload_annots.size(); ++i) {
                            if (i > 0) sig += ", ";
                            sig += format_type_annot_lsp(v.payload_annots[i]);
                        }
                        sig += ")";
                    }
                    out.push_back({v.name, sig, std::max(0, v.loc.line - 1), 20});
                }
            }
        } else if (auto* imp = std::get_if<ImplDecl>(&stmt->node)) {
            if (imp->target_name != target_name) continue;
            for (const auto& m : imp->methods) {
                if (m.name != "__init__" && seen.insert(m.name).second) {
                    out.push_back({m.name, format_func_sig_lsp(m), std::max(0, m.loc.line - 1), 2});
                }
            }
        }
    }
    return out;
}

std::string find_dot_receiver(const std::string& text, int line0, int col0) {
    auto lines = split_lines(text);
    if (line0 < 0 || static_cast<size_t>(line0) >= lines.size()) return "";
    const std::string& line = lines[static_cast<size_t>(line0)];
    if (line.empty()) return "";
    int c = std::clamp(col0, 0, static_cast<int>(line.size()));
    while (c > 0 && is_ident_char(line[static_cast<size_t>(c - 1)])) --c;
    if (c <= 0 || line[static_cast<size_t>(c - 1)] != '.') return "";
    int end = c - 1;
    int start = end;
    while (start > 0 && is_ident_char(line[static_cast<size_t>(start - 1)])) --start;
    if (start == end) return "";
    return line.substr(static_cast<size_t>(start), static_cast<size_t>(end - start));
}

bool read_file_text(const fs::path& p, std::string& out) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) return false;
    std::ostringstream oss;
    oss << ifs.rdbuf();
    out = oss.str();
    return true;
}

[[maybe_unused]] std::string infer_var_class(const std::string& text, const std::string& var_name, int line0) {
    auto lines = split_lines(text);
    if (var_name == "self") {
        for (int i = std::min(line0, static_cast<int>(lines.size()) - 1); i >= 0; --i) {
            std::string s = lines[static_cast<size_t>(i)];
            size_t p = 0;
            while (p < s.size() && std::isspace(static_cast<unsigned char>(s[p]))) ++p;
            s = s.substr(p);
            if (s.rfind("class ", 0) == 0) {
                size_t end = 6;
                while (end < s.size() && is_ident_char(s[end])) ++end;
                return s.substr(6, end - 6);
            }
        }
        return "";
    }
    for (const auto& raw : lines) {
        size_t p = 0;
        while (p < raw.size() && std::isspace(static_cast<unsigned char>(raw[p]))) ++p;
        std::string s = raw.substr(p);
        // Match: var_name = ClassName( or var_name = mod.ClassName(
        std::string assign_pfx = var_name + " = ";
        if (s.rfind(assign_pfx, 0) == 0) {
            std::string rhs = s.substr(assign_pfx.size());
            size_t lp = rhs.find('(');
            if (lp != std::string::npos) {
                std::string callee = rhs.substr(0, lp);
                size_t br = callee.find('[');
                if (br != std::string::npos) callee = callee.substr(0, br);
                size_t dot = callee.rfind('.');
                if (dot != std::string::npos) callee = callee.substr(dot + 1);
                if (!callee.empty() && std::isupper(static_cast<unsigned char>(callee[0]))) {
                    return callee;
                }
            }
        }
        // Match: var_name: ClassName
        std::string annot_pfx = var_name + ": ";
        if (s.rfind(annot_pfx, 0) == 0) {
            std::string ty = s.substr(annot_pfx.size());
            size_t dot = ty.rfind('.');
            if (dot != std::string::npos) ty = ty.substr(dot + 1);
            size_t end = 0;
            while (end < ty.size() && is_ident_char(ty[end])) ++end;
            if (end > 0) return ty.substr(0, end);
        }
    }
    return "";
}

bool resolve_module_file(const std::string& uri, const std::string& mod_name, const std::string& self_exe, fs::path& out_path, std::string& out_src) {
    std::error_code ec;
    std::string doc_path = uri_to_path(uri);
    if (!doc_path.empty()) {
        fs::path cand = fs::path(doc_path).parent_path() / (mod_name + ".np");
        if (fs::exists(cand, ec) && read_file_text(cand, out_src)) {
            out_path = cand;
            return true;
        }
    }
    fs::path cand = fs::path(self_exe).parent_path() / "std" / (mod_name + ".np");
    if (fs::exists(cand, ec) && read_file_text(cand, out_src)) {
        out_path = cand;
        return true;
    }
    return false;
}

std::string path_to_uri(const fs::path& p) {
    std::string s = p.generic_string();
    if (!s.empty() && s[0] != '/') return "file:///" + s;
    return "file://" + s;
}

std::vector<SymbolDef> builtin_type_members(const std::string& type_name) {
    if (type_name == "str") {
        return {
            {"split", "def split(self, sep: str = \"\") -> list[str]", 0, 2},
            {"join", "def join(self, items: list[str]) -> str", 0, 2},
            {"strip", "def strip(self) -> str", 0, 2},
            {"lstrip", "def lstrip(self) -> str", 0, 2},
            {"rstrip", "def rstrip(self) -> str", 0, 2},
            {"replace", "def replace(self, old: str, new: str) -> str", 0, 2},
            {"find", "def find(self, sub: str) -> int", 0, 2},
            {"startswith", "def startswith(self, prefix: str) -> bool", 0, 2},
            {"endswith", "def endswith(self, suffix: str) -> bool", 0, 2},
            {"lower", "def lower(self) -> str", 0, 2},
            {"upper", "def upper(self) -> str", 0, 2},
            {"count", "def count(self, sub: str) -> int", 0, 2},
            {"isdigit", "def isdigit(self) -> bool", 0, 2},
            {"isalpha", "def isalpha(self) -> bool", 0, 2},
            {"isalnum", "def isalnum(self) -> bool", 0, 2},
            {"isspace", "def isspace(self) -> bool", 0, 2},
            {"encode", "def encode(self) -> bytes", 0, 2},
        };
    }
    if (type_name == "list") {
        return {
            {"append", "def append(self, item: T) -> void", 0, 2},
            {"pop", "def pop(self, index: int = -1) -> T", 0, 2},
            {"extend", "def extend(self, other: list[T]) -> void", 0, 2},
            {"insert", "def insert(self, index: int, item: T) -> void", 0, 2},
            {"remove", "def remove(self, item: T) -> void", 0, 2},
            {"clear", "def clear(self) -> void", 0, 2},
            {"reverse", "def reverse(self) -> void", 0, 2},
            {"sort", "def sort(self) -> void", 0, 2},
            {"index", "def index(self, item: T) -> int", 0, 2},
            {"count", "def count(self, item: T) -> int", 0, 2},
            {"copy", "def copy(self) -> list[T]", 0, 2},
        };
    }
    if (type_name == "dict") {
        return {
            {"keys", "def keys(self) -> list[K]", 0, 2},
            {"values", "def values(self) -> list[V]", 0, 2},
            {"items", "def items(self) -> list[tuple[K, V]]", 0, 2},
            {"get", "def get(self, key: K, default: V) -> V", 0, 2},
            {"pop", "def pop(self, key: K) -> V", 0, 2},
            {"clear", "def clear(self) -> void", 0, 2},
            {"update", "def update(self, other: dict[K, V]) -> void", 0, 2},
            {"setdefault", "def setdefault(self, key: K, default: V) -> V", 0, 2},
            {"copy", "def copy(self) -> dict[K, V]", 0, 2},
        };
    }
    if (type_name == "bytes") {
        return {
            {"decode", "def decode(self) -> str", 0, 2},
            {"hex", "def hex(self) -> str", 0, 2},
            {"find", "def find(self, sub: bytes) -> int", 0, 2},
            {"startswith", "def startswith(self, prefix: bytes) -> bool", 0, 2},
            {"endswith", "def endswith(self, suffix: bytes) -> bool", 0, 2},
            {"slice", "def slice(self, start: int, end: int) -> bytes", 0, 2},
        };
    }
    if (type_name == "set") {
        return {
            {"add", "def add(self, item: T) -> void", 0, 2},
            {"remove", "def remove(self, item: T) -> void", 0, 2},
            {"discard", "def discard(self, item: T) -> void", 0, 2},
            {"clear", "def clear(self) -> void", 0, 2},
            {"union", "def union(self, other: set[T]) -> set[T]", 0, 2},
            {"intersection", "def intersection(self, other: set[T]) -> set[T]", 0, 2},
            {"difference", "def difference(self, other: set[T]) -> set[T]", 0, 2},
            {"copy", "def copy(self) -> set[T]", 0, 2},
        };
    }
    return {};
}

std::vector<SymbolDef> extract_enclosing_params(const std::string& text, int line0) {
    std::vector<SymbolDef> out;
    auto lines = split_lines(text);
    if (lines.empty()) return out;
    int start_i = std::clamp(line0, 0, static_cast<int>(lines.size()) - 1);
    int def_line = -1;
    std::string def_header;
    for (int i = start_i; i >= 0; --i) {
        const std::string& raw = lines[static_cast<size_t>(i)];
        size_t p = 0;
        while (p < raw.size() && (raw[p] == ' ' || raw[p] == '\t')) ++p;
        std::string s = raw.substr(p);
        if (s.rfind("def ", 0) == 0) {
            def_line = i;
            def_header = s;
            break;
        }
        if (p == 0 && s == "end" && i < start_i) {
            break;
        }
    }
    if (def_line < 0) return out;
    size_t lp = def_header.find('(');
    size_t rp = def_header.rfind(')');
    if (lp == std::string::npos || rp == std::string::npos || rp <= lp + 1) return out;
    std::string params_str = def_header.substr(lp + 1, rp - lp - 1);

    std::vector<std::string> parts;
    std::string cur;
    int depth = 0;
    for (char c : params_str) {
        if (c == '[' || c == '(') ++depth;
        else if ((c == ']' || c == ')') && depth > 0) --depth;
        if (c == ',' && depth == 0) {
            parts.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) parts.push_back(cur);

    for (auto& part : parts) {
        size_t s = 0;
        while (s < part.size() && std::isspace(static_cast<unsigned char>(part[s]))) ++s;
        size_t e = part.size();
        while (e > s && std::isspace(static_cast<unsigned char>(part[e - 1]))) --e;
        std::string trimmed = part.substr(s, e - s);
        if (trimmed.empty() || trimmed == "self" || trimmed == "_") continue;
        size_t id_end = 0;
        while (id_end < trimmed.size() && is_ident_char(trimmed[id_end])) ++id_end;
        if (id_end == 0) continue;
        std::string pname = trimmed.substr(0, id_end);
        if (pname == "self" || pname == "_") continue;
        out.push_back({pname, trimmed, def_line, 6});
    }
    return out;
}

bool infer_receiver_type(const std::string& text, const std::string& var_name, int line0,
                         std::string& out_mod, std::string& out_cls) {
    out_mod.clear();
    out_cls.clear();
    if (var_name == "str" || var_name == "list" || var_name == "dict" ||
        var_name == "bytes" || var_name == "set") {
        out_cls = var_name;
        return true;
    }
    auto lines = split_lines(text);
    if (var_name == "self") {
        for (int i = std::min(line0, static_cast<int>(lines.size()) - 1); i >= 0; --i) {
            std::string s = lines[static_cast<size_t>(i)];
            size_t p = 0;
            while (p < s.size() && std::isspace(static_cast<unsigned char>(s[p]))) ++p;
            s = s.substr(p);
            if (s.rfind("class ", 0) == 0) {
                size_t end = 6;
                while (end < s.size() && is_ident_char(s[end])) ++end;
                out_cls = s.substr(6, end - 6);
                return !out_cls.empty();
            }
        }
        return false;
    }
    for (const auto& raw : lines) {
        size_t p = 0;
        while (p < raw.size() && std::isspace(static_cast<unsigned char>(raw[p]))) ++p;
        std::string s = raw.substr(p);

        std::string assign_pfx = var_name + " = ";
        if (s.rfind(assign_pfx, 0) == 0) {
            std::string rhs = s.substr(assign_pfx.size());
            size_t rp = 0;
            while (rp < rhs.size() && std::isspace(static_cast<unsigned char>(rhs[rp]))) ++rp;
            rhs = rhs.substr(rp);
            if (!rhs.empty()) {
                if (rhs[0] == '[') { out_cls = "list"; return true; }
                if (rhs[0] == '{') { out_cls = "dict"; return true; }
                if (rhs[0] == '"' || rhs.rfind("f\"", 0) == 0) { out_cls = "str"; return true; }
                if (rhs.rfind("b\"", 0) == 0) { out_cls = "bytes"; return true; }
            }
            size_t lp = rhs.find('(');
            if (lp != std::string::npos) {
                std::string callee = rhs.substr(0, lp);
                size_t dot = callee.rfind('.');
                if (dot != std::string::npos) {
                    std::string mod = callee.substr(0, dot);
                    std::string cls = callee.substr(dot + 1);
                    if (!cls.empty() && std::isupper(static_cast<unsigned char>(cls[0]))) {
                        out_mod = mod;
                        out_cls = cls;
                        return true;
                    }
                } else if (!callee.empty() && std::isupper(static_cast<unsigned char>(callee[0]))) {
                    out_cls = callee;
                    return true;
                }
            }
        }

        std::string annot_pfx = var_name + ": ";
        if (s.rfind(annot_pfx, 0) == 0) {
            std::string ty = s.substr(annot_pfx.size());
            size_t eq = ty.find('=');
            if (eq != std::string::npos) ty = ty.substr(0, eq);
            while (!ty.empty() && (ty.back() == ' ' || ty.back() == '?')) ty.pop_back();
            if (ty.rfind("list[", 0) == 0 || ty == "list") { out_cls = "list"; return true; }
            if (ty.rfind("dict[", 0) == 0 || ty == "dict") { out_cls = "dict"; return true; }
            if (ty.rfind("set[", 0) == 0 || ty == "set") { out_cls = "set"; return true; }
            if (ty == "str" || ty == "bytes") { out_cls = ty; return true; }
            size_t br = ty.find('[');
            if (br != std::string::npos) ty = ty.substr(0, br);
            size_t dot = ty.rfind('.');
            if (dot != std::string::npos) {
                out_mod = ty.substr(0, dot);
                ty = ty.substr(dot + 1);
            }
            size_t end = 0;
            while (end < ty.size() && is_ident_char(ty[end])) ++end;
            if (end > 0) {
                out_cls = ty.substr(0, end);
                return true;
            }
        }
    }
    for (const auto& pm : extract_enclosing_params(text, line0)) {
        if (pm.name != var_name) continue;
        size_t colon = pm.signature.find(':');
        if (colon == std::string::npos) continue;
        std::string ty = pm.signature.substr(colon + 1);
        size_t eq = ty.find('=');
        if (eq != std::string::npos) ty = ty.substr(0, eq);
        size_t p = 0;
        while (p < ty.size() && std::isspace(static_cast<unsigned char>(ty[p]))) ++p;
        ty = ty.substr(p);
        while (!ty.empty() && (ty.back() == ' ' || ty.back() == '?')) ty.pop_back();
        if (ty.rfind("list[", 0) == 0 || ty == "list") { out_cls = "list"; return true; }
        if (ty.rfind("dict[", 0) == 0 || ty == "dict") { out_cls = "dict"; return true; }
        if (ty.rfind("set[", 0) == 0 || ty == "set") { out_cls = "set"; return true; }
        if (ty == "str" || ty == "bytes") { out_cls = ty; return true; }
        size_t br = ty.find('[');
        if (br != std::string::npos) ty = ty.substr(0, br);
        size_t dot = ty.rfind('.');
        if (dot != std::string::npos) {
            out_mod = ty.substr(0, dot);
            ty = ty.substr(dot + 1);
        }
        size_t end = 0;
        while (end < ty.size() && is_ident_char(ty[end])) ++end;
        if (end > 0) {
            out_cls = ty.substr(0, end);
            return true;
        }
    }
    return false;
}

std::string extract_return_type(const std::string& sig) {
    size_t arrow = sig.rfind("->");
    if (arrow == std::string::npos) return "";
    std::string ty = sig.substr(arrow + 2);
    size_t p = 0;
    while (p < ty.size() && std::isspace(static_cast<unsigned char>(ty[p]))) ++p;
    ty = ty.substr(p);
    while (!ty.empty() && (std::isspace(static_cast<unsigned char>(ty.back())) || ty.back() == '?')) ty.pop_back();
    if (ty.rfind("list[", 0) == 0 || ty == "list") return "list";
    if (ty.rfind("dict[", 0) == 0 || ty == "dict") return "dict";
    if (ty.rfind("set[", 0) == 0 || ty == "set") return "set";
    size_t dot = ty.rfind('.');
    if (dot != std::string::npos) ty = ty.substr(dot + 1);
    size_t end = 0;
    while (end < ty.size() && is_ident_char(ty[end])) ++end;
    return ty.substr(0, end);
}

std::vector<SymbolDef> resolve_member_symbols(const std::string& uri, const std::string& text,
                                              const std::string& recv, int line0,
                                              const std::string& self_exe, int depth = 0) {
    if (depth > 3) return {};
    auto bi = builtin_type_members(recv);
    if (!bi.empty()) return bi;

    fs::path mod_path;
    std::string mod_src;
    if (resolve_module_file(uri, recv, self_exe, mod_path, mod_src)) {
        std::vector<SymbolDef> out;
        for (const auto& s : extract_symbols(mod_src)) {
            if (!s.name.empty() && s.name[0] != '_') out.push_back(s);
        }
        return out;
    }

    std::string mod, cls;
    if (infer_receiver_type(text, recv, line0, mod, cls)) {
        auto cls_bi = builtin_type_members(cls);
        if (!cls_bi.empty()) return cls_bi;
        if (!mod.empty()) {
            if (resolve_module_file(uri, mod, self_exe, mod_path, mod_src)) {
                return extract_class_members(mod_src, cls);
            }
        }
        auto local_m = extract_class_members(text, cls);
        if (!local_m.empty()) return local_m;

        for (const auto& raw : split_lines(text)) {
            size_t p = 0;
            while (p < raw.size() && std::isspace(static_cast<unsigned char>(raw[p]))) ++p;
            std::string s = raw.substr(p);
            if (s.rfind("import ", 0) == 0) {
                std::string mname = s.substr(7);
                size_t sp = mname.find(' ');
                if (sp != std::string::npos) mname = mname.substr(0, sp);
                if (resolve_module_file(uri, mname, self_exe, mod_path, mod_src)) {
                    auto m = extract_class_members(mod_src, cls);
                    if (!m.empty()) return m;
                }
            }
        }
    }

    if (!recv.empty() && std::isupper(static_cast<unsigned char>(recv[0]))) {
        auto local_m = extract_class_members(text, recv);
        if (!local_m.empty()) return local_m;
        for (const auto& raw : split_lines(text)) {
            size_t p = 0;
            while (p < raw.size() && std::isspace(static_cast<unsigned char>(raw[p]))) ++p;
            std::string s = raw.substr(p);
            if (s.rfind("import ", 0) == 0) {
                std::string mname = s.substr(7);
                size_t sp = mname.find(' ');
                if (sp != std::string::npos) mname = mname.substr(0, sp);
                if (resolve_module_file(uri, mname, self_exe, mod_path, mod_src)) {
                    auto m = extract_class_members(mod_src, recv);
                    if (!m.empty()) return m;
                }
            }
        }
    }

    // Method-call return type inference: recv = base.method(...)
    for (const auto& raw : split_lines(text)) {
        size_t p = 0;
        while (p < raw.size() && std::isspace(static_cast<unsigned char>(raw[p]))) ++p;
        std::string s = raw.substr(p);
        std::string assign_pfx = recv + " = ";
        if (s.rfind(assign_pfx, 0) != 0) continue;
        std::string rhs = s.substr(assign_pfx.size());
        size_t lp = rhs.find('(');
        if (lp == std::string::npos) continue;
        std::string callee = rhs.substr(0, lp);
        size_t dot = callee.rfind('.');
        if (dot == std::string::npos || dot == 0) continue;
        std::string base = callee.substr(0, dot);
        std::string method = callee.substr(dot + 1);
        if (base == recv) continue;
        for (const auto& ms : resolve_member_symbols(uri, text, base, line0, self_exe, depth + 1)) {
            if (ms.name == method) {
                std::string ret = extract_return_type(ms.signature);
                if (!ret.empty()) {
                    return resolve_member_symbols(uri, text, ret, line0, self_exe, depth + 1);
                }
            }
        }
    }
    return {};
}

std::string extract_init_signature(const std::string& text, const std::string& class_name) {
    auto lines = split_lines(text);
    bool in_class = false;
    int class_indent = 0;
    std::string cls_prefix = "class " + class_name;
    for (const auto& raw : lines) {
        size_t p = 0;
        while (p < raw.size() && (raw[p] == ' ' || raw[p] == '\t')) ++p;
        std::string s = raw.substr(p);
        if (s.empty() || s[0] == '#') continue;
        if (!in_class) {
            if (s == cls_prefix || s.rfind(cls_prefix + " ", 0) == 0 || s.rfind(cls_prefix + "(", 0) == 0) {
                in_class = true;
                class_indent = static_cast<int>(p);
            }
            continue;
        }
        if (static_cast<int>(p) <= class_indent && s == "end") break;
        if (s.rfind("def __init__(", 0) == 0) {
            size_t lp = s.find('(');
            size_t rp = s.rfind(')');
            if (lp != std::string::npos && rp != std::string::npos && rp > lp) {
                std::string params = s.substr(lp + 1, rp - lp - 1);
                if (params.rfind("self, ", 0) == 0) params = params.substr(6);
                else if (params == "self") params.clear();
                return class_name + "(" + params + ")";
            }
            return class_name + "()";
        }
    }
    return in_class ? ("class " + class_name) : "";
}

void publish_diagnostics(const std::string& uri, const std::string& text, const std::string& self_exe) {
    std::error_code ec;
    fs::path tmp_dir = fs::temp_directory_path(ec) / "newpy_lsp";
    fs::create_directories(tmp_dir, ec);
    fs::path tmp_file = tmp_dir / "check_doc.np";
    {
        std::ofstream ofs(tmp_file, std::ios::binary);
        ofs << text;
    }

    std::vector<fs::path> include_dirs;
    std::string doc_path = uri_to_path(uri);
    if (!doc_path.empty()) {
        fs::path dp(doc_path);
        if (dp.has_parent_path()) include_dirs.push_back(dp.parent_path());
    }
    fs::path exe_dir = fs::path(self_exe).parent_path();
    if (fs::exists(exe_dir / "std", ec)) {
        include_dirs.push_back(exe_dir / "std");
    }

    struct LspDiag {
        int line0;
        int col0;
        int severity; // 1=Error, 2=Warning
        std::string msg;
    };
    std::vector<LspDiag> diags;

    try {
        ModuleGraph graph = load_module_graph(tmp_file, include_dirs);
        TypeChecker checker;
        TypedProgram typed = checker.check(graph);
        for (const auto& w : typed.warnings) {
            diags.push_back({std::max(0, w.loc.line - 1), std::max(0, w.loc.col - 1), 2, w.raw_message});
        }
    } catch (const CompileErrorList& el) {
        for (const auto& e : el.errors) {
            diags.push_back({std::max(0, e.loc.line - 1), std::max(0, e.loc.col - 1), 1, e.raw_message});
        }
    } catch (const CompileError& e) {
        diags.push_back({std::max(0, e.loc.line - 1), std::max(0, e.loc.col - 1), 1, e.raw_message});
    } catch (const std::exception& e) {
        diags.push_back({0, 0, 1, e.what()});
    }

    std::ostringstream oss;
    oss << "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":{"
        << "\"uri\":\"" << json_escape(uri) << "\",\"diagnostics\":[";
    for (size_t i = 0; i < diags.size(); ++i) {
        if (i > 0) oss << ",";
        oss << "{\"range\":{\"start\":{\"line\":" << diags[i].line0 << ",\"character\":" << diags[i].col0
            << "},\"end\":{\"line\":" << diags[i].line0 << ",\"character\":" << (diags[i].col0 + 6)
            << "}},\"severity\":" << diags[i].severity
            << ",\"source\":\"newpyc\",\"message\":\"" << json_escape(diags[i].msg) << "\"}";
    }
    oss << "]}}";
    send_lsp_message(oss.str());
}

} // namespace


static bool lsp_is_ident_ch(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

static std::vector<size_t> lsp_find_call_cols(const std::string& line, const std::string& name) {
    std::vector<size_t> cols;
    if (name.empty()) return cols;
    bool in_str = false;
    char quote = '\0';
    size_t n = line.size(), m = name.size();
    for (size_t i = 0; i < n; ++i) {
        char c = line[i];
        if (in_str) {
            if (c == '\\' && i + 1 < n) { ++i; continue; }
            if (c == quote) in_str = false;
            continue;
        }
        if (c == '"' || c == '\'') { in_str = true; quote = c; continue; }
        if (c == '#') break;
        if (i + m < n && line.compare(i, m, name) == 0 && line[i + m] == '(') {
            if (i == 0 || !lsp_is_ident_ch(line[i - 1])) {
                cols.push_back(i);
            }
        }
    }
    return cols;
}

static std::vector<size_t> lsp_find_ident_cols(const std::string& line, const std::string& name, bool skip_dot_member = false) {
    std::vector<size_t> cols;
    if (name.empty()) return cols;
    bool in_str = false;
    char quote = '\0';
    size_t n = line.size(), m = name.size();
    for (size_t i = 0; i < n; ++i) {
        char c = line[i];
        if (in_str) {
            if (c == '\\' && i + 1 < n) { ++i; continue; }
            if (c == quote) in_str = false;
            continue;
        }
        if (c == '"' || c == '\'') { in_str = true; quote = c; continue; }
        if (c == '#') break;
        if (i + m <= n && line.compare(i, m, name) == 0) {
            bool left_ok = (i == 0 || !lsp_is_ident_ch(line[i - 1]));
            bool right_ok = (i + m == n || !lsp_is_ident_ch(line[i + m]));
            if (left_ok && right_ok) {
                if (skip_dot_member && i > 0 && line[i - 1] == '.') {
                    i += m - 1;
                    continue;
                }
                cols.push_back(i);
                i += m - 1;
            }
        }
    }
    return cols;
}

static bool lsp_is_keyword(const std::string& w) {
    static const std::unordered_set<std::string> kws = {
        "if", "elif", "else", "while", "for", "in", "def", "class", "struct",
        "enum", "trait", "impl", "type", "const", "return", "break", "continue",
        "end", "and", "or", "not", "is", "None", "True", "False", "import",
        "from", "as", "match", "case", "try", "catch", "raise", "defer",
        "with", "global", "extern", "export", "fn", "lambda", "let", "self"
    };
    return kws.count(w) > 0;
}

static std::string lsp_word_range_at(const std::string& text, int line0, int col0,
                                     size_t& out_start, size_t& out_end) {
    out_start = out_end = 0;
    auto lines = split_lines(text);
    if (line0 < 0 || line0 >= static_cast<int>(lines.size())) return "";
    const std::string& line = lines[static_cast<size_t>(line0)];
    if (line.empty()) return "";
    size_t c = static_cast<size_t>(std::clamp(col0, 0, static_cast<int>(line.size())));
    if (c == line.size() && c > 0) --c;
    if (!lsp_is_ident_ch(line[c])) {
        if (c > 0 && lsp_is_ident_ch(line[c - 1])) --c;
        else return "";
    }
    size_t s = c, e = c + 1;
    while (s > 0 && lsp_is_ident_ch(line[s - 1])) --s;
    while (e < line.size() && lsp_is_ident_ch(line[e])) ++e;
    out_start = s;
    out_end = e;
    return line.substr(s, e - s);
}

static std::string lsp_strip_line_comment(const std::string& line) {
    bool in_str = false;
    char q = '\0';
    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (in_str) {
            if (c == '\\' && i + 1 < line.size()) { ++i; continue; }
            if (c == q) in_str = false;
            continue;
        }
        if (c == '"' || c == '\'') { in_str = true; q = c; continue; }
        if (c == '#') return line.substr(0, i);
    }
    return line;
}

static bool lsp_starts_kw(const std::string& s, const char* kw) {
    size_t klen = std::strlen(kw);
    if (s.size() < klen || s.compare(0, klen, kw) != 0) return false;
    return s.size() == klen || !lsp_is_ident_ch(s[klen]);
}

static bool lsp_find_enclosing_fn_range(const std::vector<std::string>& lines, int line0,
                                        int& out_start, int& out_end) {
    struct BlockFrame { bool is_def; int start_line; };
    std::vector<BlockFrame> stack;
    std::vector<std::pair<int, int>> fn_ranges;
    for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
        std::string code = lsp_strip_line_comment(lines[static_cast<size_t>(i)]);
        size_t p = 0;
        while (p < code.size() && (code[p] == ' ' || code[p] == '\t')) ++p;
        size_t e = code.size();
        while (e > p && (code[e - 1] == ' ' || code[e - 1] == '\t' || code[e - 1] == '\r')) --e;
        std::string t = code.substr(p, e - p);
        if (t.empty()) continue;

        if (lsp_starts_kw(t, "end")) {
            if (!stack.empty()) {
                auto fr = stack.back();
                stack.pop_back();
                if (fr.is_def) fn_ranges.emplace_back(fr.start_line, i);
            }
            continue;
        }
        // Track block-opening statements (skip single-line extern/export/trait declarations)
        if (lsp_starts_kw(t, "def") || lsp_starts_kw(t, "export")) {
            bool is_def_line = lsp_starts_kw(t, "def") || (t.find(" def ") != std::string::npos);
            if (is_def_line) {
                // Inside trait/extern block, bodyless def does not open a block
                bool in_bodyless = false;
                if (!stack.empty()) {
                    const std::string& parent_line = lines[static_cast<size_t>(stack.back().start_line)];
                    size_t pp = 0;
                    while (pp < parent_line.size() && (parent_line[pp] == ' ' || parent_line[pp] == '\t')) ++pp;
                    std::string pt = parent_line.substr(pp);
                    if (lsp_starts_kw(pt, "trait") || lsp_starts_kw(pt, "extern")) in_bodyless = true;
                }
                if (!in_bodyless) stack.push_back({true, i});
            }
        } else if (lsp_starts_kw(t, "if") || lsp_starts_kw(t, "while") || lsp_starts_kw(t, "for") ||
                   lsp_starts_kw(t, "match") || lsp_starts_kw(t, "try") || lsp_starts_kw(t, "with") ||
                   lsp_starts_kw(t, "class") || lsp_starts_kw(t, "struct") || lsp_starts_kw(t, "enum") ||
                   lsp_starts_kw(t, "trait") || lsp_starts_kw(t, "impl")) {
            stack.push_back({false, i});
        } else if (lsp_starts_kw(t, "extern")) {
            // Only `extern "..."` block without `def` opens a block
            if (t.find(" def ") == std::string::npos) {
                stack.push_back({false, i});
            }
        }
    }
    // Any unclosed def (e.g. while user is typing) extends to end of file
    for (const auto& fr : stack) {
        if (fr.is_def) fn_ranges.emplace_back(fr.start_line, static_cast<int>(lines.size()) - 1);
    }

    int best_s = -1, best_e = -1;
    for (const auto& r : fn_ranges) {
        if (line0 >= r.first && line0 <= r.second) {
            if (best_s < 0 || (r.second - r.first) < (best_e - best_s)) {
                best_s = r.first;
                best_e = r.second;
            }
        }
    }
    if (best_s >= 0) {
        out_start = best_s;
        out_end = best_e;
        return true;
    }
    return false;
}

static bool lsp_is_local_in_fn(const std::string& text, const std::vector<std::string>& lines,
                               int fn_start, int fn_end, const std::string& name) {
    // 1. If declared `global <name>` inside the function, it is NOT a local
    for (int ln = fn_start + 1; ln <= fn_end && ln < static_cast<int>(lines.size()); ++ln) {
        std::string code = lsp_strip_line_comment(lines[static_cast<size_t>(ln)]);
        size_t p = 0;
        while (p < code.size() && (code[p] == ' ' || code[p] == '\t')) ++p;
        std::string t = code.substr(p);
        if (lsp_starts_kw(t, "global")) {
            if (!lsp_find_ident_cols(t.substr(6), name).empty()) return false;
        }
    }
    // 2. Check function parameters
    for (const auto& pm : extract_enclosing_params(text, fn_start)) {
        if (pm.name == name) return true;
    }
    // 3. Check local bindings inside function body
    for (int ln = fn_start + 1; ln <= fn_end && ln < static_cast<int>(lines.size()); ++ln) {
        std::string code = lsp_strip_line_comment(lines[static_cast<size_t>(ln)]);
        size_t p = 0;
        while (p < code.size() && (code[p] == ' ' || code[p] == '\t')) ++p;
        std::string t = code.substr(p);
        if (t.empty()) continue;
        // for x in ... / for k, v in ...
        if (lsp_starts_kw(t, "for")) {
            size_t in_pos = t.find(" in ");
            if (in_pos != std::string::npos && !lsp_find_ident_cols(t.substr(3, in_pos - 3), name).empty()) {
                return true;
            }
            continue;
        }
        // catch err
        if (lsp_starts_kw(t, "catch")) {
            if (!lsp_find_ident_cols(t.substr(5), name).empty()) return true;
            continue;
        }
        // with expr as name
        if (lsp_starts_kw(t, "with")) {
            size_t as_pos = t.rfind(" as ");
            if (as_pos != std::string::npos && !lsp_find_ident_cols(t.substr(as_pos + 4), name).empty()) {
                return true;
            }
            continue;
        }
        // if let name = ... / while let name = ...
        if (lsp_starts_kw(t, "if") || lsp_starts_kw(t, "while")) {
            size_t let_pos = t.find(" let ");
            if (let_pos != std::string::npos) {
                size_t eq_pos = t.find('=', let_pos + 5);
                if (eq_pos != std::string::npos && !lsp_find_ident_cols(t.substr(let_pos + 5, eq_pos - (let_pos + 5)), name).empty()) {
                    return true;
                }
            }
            continue;
        }
        // Assignment: [const] name [: Type] = ... or a, name = ...
        std::string lhs_scan = t;
        if (lsp_starts_kw(lhs_scan, "const")) {
            lhs_scan = lhs_scan.substr(5);
            size_t q = 0;
            while (q < lhs_scan.size() && (lhs_scan[q] == ' ' || lhs_scan[q] == '\t')) ++q;
            lhs_scan = lhs_scan.substr(q);
        }
        // Find top-level single '=' (not ==, !=, <=, >=, =>)
        int depth = 0;
        size_t eq_pos = std::string::npos;
        for (size_t i = 0; i < lhs_scan.size(); ++i) {
            char c = lhs_scan[i];
            if (c == '(' || c == '[' || c == '{') ++depth;
            else if ((c == ')' || c == ']' || c == '}') && depth > 0) --depth;
            else if (depth == 0 && c == '=') {
                char prev = (i > 0) ? lhs_scan[i - 1] : '\0';
                char next = (i + 1 < lhs_scan.size()) ? lhs_scan[i + 1] : '\0';
                if (prev != '!' && prev != '<' && prev != '>' && prev != '=' && next != '=' && next != '>') {
                    eq_pos = i;
                    break;
                }
            }
        }
        if (eq_pos != std::string::npos) {
            std::string lhs = lhs_scan.substr(0, eq_pos);
            // Strip optional `: Type` annotation on single-var assignment
            size_t colon = lhs.find(':');
            if (colon != std::string::npos && lhs.find(',') == std::string::npos) {
                lhs = lhs.substr(0, colon);
            }
            // Skip attribute/index assignments like obj.x = 1 or arr[i] = 1
            if (lhs.find('.') == std::string::npos && lhs.find('[') == std::string::npos) {
                if (!lsp_find_ident_cols(lhs, name).empty()) return true;
            }
        }
    }
    return false;
}

static std::string lsp_path_to_uri(const fs::path& p) {
    std::string s = p.generic_string();
    if (!s.empty() && s[0] == '/') return "file://" + s;
    return "file:///" + s;
}

static std::vector<std::pair<std::string, std::string>> lsp_collect_ws_docs(
    const std::string& seed_uri,
    const std::unordered_map<std::string, std::string>& open_docs) {
    std::vector<std::pair<std::string, std::string>> out;
    std::unordered_map<std::string, size_t> seen;
    auto norm_key = [](std::string u) {
        for (char& c : u) {
            if (c == '\\') c = '/';
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        return u;
    };
    for (const auto& kv : open_docs) {
        seen[norm_key(kv.first)] = out.size();
        out.emplace_back(kv.first, kv.second);
    }
    fs::path seed_path = uri_to_path(seed_uri);
    std::error_code ec;
    fs::path root;
    if (!seed_path.empty()) {
        if (fs::is_directory(seed_path, ec)) root = seed_path;
        else if (fs::exists(seed_path.parent_path(), ec)) root = seed_path.parent_path();
    }
    if (!root.empty()) {
        if (root.filename() == "src" && fs::exists(root.parent_path() / "newpy.toml", ec)) {
            root = root.parent_path();
        }
        int added = 0;
        for (auto it = fs::recursive_directory_iterator(root, ec);
             !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (it->is_directory(ec)) {
                std::string dn = it->path().filename().string();
                if (dn == ".git" || dn == "build" || dn == "target" || dn == "node_modules" || dn == ".vs") {
                    it.disable_recursion_pending();
                }
                continue;
            }
            if (!it->is_regular_file(ec) || it->path().extension() != ".np") continue;
            std::string u = lsp_path_to_uri(it->path());
            std::string k = norm_key(u);
            if (seen.count(k)) continue;
            std::ifstream ifs(it->path(), std::ios::binary);
            if (!ifs) continue;
            std::ostringstream ss;
            ss << ifs.rdbuf();
            seen[k] = out.size();
            out.emplace_back(u, ss.str());
            if (++added >= 120) break;
        }
    }
    return out;
}

struct LspInlayHint {
    int line0;
    int col0;
    std::string label;
    int kind; // 1=Type, 2=Parameter
};

static void collect_stmt_inlay_hints(
    const std::vector<StmtPtr>& stmts,
    const std::string& target_file,
    const std::vector<std::string>& src_lines,
    int range_start_line,
    int range_end_line,
    std::vector<LspInlayHint>& out,
    std::unordered_map<uint64_t, bool>& seen) {
    TypeEngine te;
    for (const auto& s : stmts) {
        if (!s) continue;
        if (const auto* asg = std::get_if<AssignStmt>(&s->node)) {
            if (asg->is_new_var && !asg->type_annot.has_value() && !asg->aug_op.has_value() &&
                asg->var_type && asg->target) {
                if (const auto* ve = std::get_if<VarExpr>(&asg->target->node)) {
                    if (asg->target->loc.file == target_file && ve->name != "_" && !ve->name.empty()) {
                        int ln0 = asg->target->loc.line - 1;
                        int col0 = asg->target->loc.col - 1;
                        if (ln0 >= range_start_line && ln0 <= range_end_line &&
                            ln0 >= 0 && static_cast<size_t>(ln0) < src_lines.size()) {
                            std::string tstr = te.to_string(asg->var_type);
                            if (!tstr.empty() && tstr != "void" && tstr.find("?") != 0 && tstr.find("<") == std::string::npos) {
                                int end_col = col0 + static_cast<int>(ve->name.size());
                                uint64_t key = (static_cast<uint64_t>(ln0) << 32) | static_cast<uint32_t>(end_col);
                                if (!seen.count(key)) {
                                    seen[key] = true;
                                    out.push_back({ln0, end_col, ": " + tstr, 1});
                                }
                            }
                        }
                    }
                }
            }
        } else if (const auto* ifs = std::get_if<IfStmt>(&s->node)) {
            collect_stmt_inlay_hints(ifs->then_body, target_file, src_lines, range_start_line, range_end_line, out, seen);
            for (const auto& eb : ifs->elif_branches) {
                collect_stmt_inlay_hints(eb.body, target_file, src_lines, range_start_line, range_end_line, out, seen);
            }
            collect_stmt_inlay_hints(ifs->else_body, target_file, src_lines, range_start_line, range_end_line, out, seen);
        } else if (const auto* ws = std::get_if<WhileStmt>(&s->node)) {
            collect_stmt_inlay_hints(ws->body, target_file, src_lines, range_start_line, range_end_line, out, seen);
        } else if (const auto* fs_stmt = std::get_if<ForStmt>(&s->node)) {
            collect_stmt_inlay_hints(fs_stmt->body, target_file, src_lines, range_start_line, range_end_line, out, seen);
        } else if (const auto* ms = std::get_if<MatchStmt>(&s->node)) {
            for (const auto& arm : ms->arms) {
                collect_stmt_inlay_hints(arm.body, target_file, src_lines, range_start_line, range_end_line, out, seen);
            }
        } else if (const auto* ts = std::get_if<TryStmt>(&s->node)) {
            collect_stmt_inlay_hints(ts->try_body, target_file, src_lines, range_start_line, range_end_line, out, seen);
            collect_stmt_inlay_hints(ts->catch_body, target_file, src_lines, range_start_line, range_end_line, out, seen);
        } else if (const auto* withs = std::get_if<WithStmt>(&s->node)) {
            collect_stmt_inlay_hints(withs->body, target_file, src_lines, range_start_line, range_end_line, out, seen);
        }
    }
}

static std::vector<LspInlayHint> compute_inlay_hints(
    const std::string& self_exe,
    const std::string& uri,
    const std::string& text,
    int range_start_line,
    int range_end_line) {
    std::vector<LspInlayHint> hints;
    std::error_code ec;
    fs::path tmp_dir = fs::temp_directory_path(ec) / "newpy_lsp";
    fs::create_directories(tmp_dir, ec);
    fs::path tmp_file = tmp_dir / "inlay_check.np";
    {
        std::ofstream out(tmp_file, std::ios::binary);
        out << text;
    }

    std::vector<fs::path> include_dirs;
    std::string doc_path = uri_to_path(uri);
    if (!doc_path.empty()) {
        fs::path dp(doc_path);
        if (dp.has_parent_path()) include_dirs.push_back(dp.parent_path());
    }
    fs::path exe_dir = fs::path(self_exe).parent_path();
    if (fs::exists(exe_dir / "std", ec)) {
        include_dirs.push_back(exe_dir / "std");
    }

    auto src_lines = split_lines(text);
    std::string target_file = tmp_file.string();

    try {
        ModuleGraph graph = load_module_graph(tmp_file, include_dirs);
        if (!graph.modules.empty()) {
            target_file = graph.modules.back().filepath;
        }
        TypeChecker checker;
        TypedProgram typed = checker.check(graph);
        std::unordered_map<uint64_t, bool> seen;
        collect_stmt_inlay_hints(typed.top_level_stmts, target_file, src_lines, range_start_line, range_end_line, hints, seen);

        TypeEngine te;
        // Track unannotated function return types by declaration line (skip polymorphic conflicting instantiations)
        std::unordered_map<int, std::string> fn_ret_by_line;
        for (const auto& fn : typed.functions) {
            collect_stmt_inlay_hints(fn.body, target_file, src_lines, range_start_line, range_end_line, hints, seen);
            if (fn.loc.file == target_file && !fn.is_closure && fn.return_type) {
                int ln0 = fn.loc.line - 1;
                if (ln0 >= range_start_line && ln0 <= range_end_line &&
                    ln0 >= 0 && static_cast<size_t>(ln0) < src_lines.size()) {
                    const std::string& ltxt = src_lines[static_cast<size_t>(ln0)];
                    if (ltxt.find("->") == std::string::npos) {
                        std::string rstr = te.to_string(fn.return_type);
                        if (!rstr.empty() && rstr != "void" && rstr.find("<") == std::string::npos) {
                            auto it_fn = fn_ret_by_line.find(ln0);
                            if (it_fn == fn_ret_by_line.end()) {
                                fn_ret_by_line[ln0] = rstr;
                            } else if (it_fn->second != rstr) {
                                it_fn->second = ""; // polymorphic conflict -> suppress
                            }
                        }
                    }
                }
            }
        }
        for (const auto& kv : fn_ret_by_line) {
            if (kv.second.empty()) continue;
            const std::string& ltxt = src_lines[static_cast<size_t>(kv.first)];
            size_t rp = ltxt.rfind(')');
            if (rp != std::string::npos) {
                int col = static_cast<int>(rp + 1);
                uint64_t key = (static_cast<uint64_t>(kv.first) << 32) | static_cast<uint32_t>(col);
                if (!seen.count(key)) {
                    seen[key] = true;
                    hints.push_back({kv.first, col, " -> " + kv.second, 1});
                }
            }
        }
    } catch (...) {
        // Incomplete/broken code while typing: return empty hints gracefully
    }

    std::sort(hints.begin(), hints.end(), [](const LspInlayHint& a, const LspInlayHint& b) {
        if (a.line0 != b.line0) return a.line0 < b.line0;
        return a.col0 < b.col0;
    });
    return hints;
}

int run_lsp_server(const std::string& self_exe) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif

    std::unordered_map<std::string, std::string> docs;
    std::string workspace_root_uri;
    bool shutdown_requested = false;
    bool inlay_hints_enabled = true;

    std::string msg;
    while (read_lsp_message(msg)) {
        std::string method;
        extract_json_string(msg, "method", method);
        std::string raw_id;
        bool has_id = extract_json_id(msg, raw_id);

        if (method == "initialize") {
            bool ih_opt = true;
            if (extract_json_bool(msg, "inlayHints", ih_opt)) {
                inlay_hints_enabled = ih_opt;
            }
            std::string ruri;
            if (extract_json_string(msg, "rootUri", ruri) && !ruri.empty()) {
                workspace_root_uri = ruri;
            } else if (extract_json_string(msg, "rootPath", ruri) && !ruri.empty()) {
                workspace_root_uri = lsp_path_to_uri(fs::path(ruri));
            }
            std::string resp =
                "{\"jsonrpc\":\"2.0\",\"id\":" + (has_id ? raw_id : "null") +
                ",\"result\":{\"capabilities\":{"
                "\"textDocumentSync\":1,"
                "\"hoverProvider\":true,"
                "\"definitionProvider\":true,"
                "\"referencesProvider\":true,"
                "\"documentHighlightProvider\":true,"
                "\"foldingRangeProvider\":true,"
                "\"documentFormattingProvider\":true,"
                "\"inlayHintProvider\":true,"
                "\"documentSymbolProvider\":true,"
                "\"workspaceSymbolProvider\":true,"
                "\"signatureHelpProvider\":{\"triggerCharacters\":[\"(\",\",\"]},"
                "\"callHierarchyProvider\":true,"
                "\"renameProvider\":{\"prepareProvider\":true},"
                "\"codeActionProvider\":true,"
                "\"completionProvider\":{\"triggerCharacters\":[\".\"]}"
                "},\"serverInfo\":{\"name\":\"newpyc-lsp\",\"version\":\"0.48.22\"}}}";
            send_lsp_message(resp);
        } else if (method == "shutdown") {
            shutdown_requested = true;
            send_lsp_message("{\"jsonrpc\":\"2.0\",\"id\":" + (has_id ? raw_id : "null") + ",\"result\":null}");
        } else if (method == "exit") {
            return shutdown_requested ? 0 : 1;
        } else if (method == "textDocument/didOpen") {
            std::string uri, text;
            if (extract_json_string(msg, "uri", uri) && extract_json_string(msg, "text", text)) {
                docs[uri] = text;
                publish_diagnostics(uri, text, self_exe);
            }
        } else if (method == "textDocument/didChange") {
            std::string uri, text;
            if (extract_json_string(msg, "uri", uri) && extract_json_string(msg, "text", text)) {
                docs[uri] = text;
                publish_diagnostics(uri, text, self_exe);
            }
        } else if (method == "textDocument/didSave") {
            std::string uri;
            if (extract_json_string(msg, "uri", uri)) {
                std::string text;
                if (extract_json_string(msg, "text", text)) {
                    docs[uri] = text;
                }
                auto it = docs.find(uri);
                if (it != docs.end()) {
                    publish_diagnostics(uri, it->second, self_exe);
                }
            }
        } else if (method == "textDocument/didClose") {
            std::string uri;
            if (extract_json_string(msg, "uri", uri)) {
                docs.erase(uri);
                send_lsp_message(
                    "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":{\"uri\":\"" +
                    json_escape(uri) + "\",\"diagnostics\":[]}}");
            }
        } else if (method == "textDocument/hover" && has_id) {
            std::string uri;
            int line0 = 0, col0 = 0;
            extract_json_string(msg, "uri", uri);
            extract_json_int(msg, "line", line0);
            extract_json_int(msg, "character", col0);
            std::string hover_text;
            auto it = docs.find(uri);
            if (it != docs.end()) {
                std::string sym = word_at(it->second, line0, col0);
                std::string recv = find_dot_receiver(it->second, line0, col0);
                if (!recv.empty() && !sym.empty()) {
                    for (const auto& s : resolve_member_symbols(uri, it->second, recv, line0, self_exe)) {
                        if (s.name == sym) {
                            hover_text = "```newpy\n" + s.signature + "\n```";
                            break;
                        }
                    }
                }
                if (hover_text.empty()) {
                    for (const auto& s : extract_symbols(it->second)) {
                        if (s.name == sym) {
                            hover_text = "```newpy\n" + s.signature + "\n```";
                            break;
                        }
                    }
                }
                if (hover_text.empty() && !sym.empty()) {
                    for (const auto& pm : extract_enclosing_params(it->second, line0)) {
                        if (pm.name == sym) {
                            hover_text = "```newpy\n(param) " + pm.signature + "\n```";
                            break;
                        }
                    }
                }
                if (hover_text.empty() && !sym.empty()) {
                    static const char* kBuiltins[] = {
                        "print", "len", "range", "int", "float", "str", "bool", "abs",
                        "min", "max", "sum", "sort", "sorted", "map", "filter", "enumerate",
                        "zip", "chr", "ord", "bytes", "assert", "fn_ptr", "sizeof", "input",
                        "exit", "args", "gc_collect", "gc_stats", "open", "reversed", "any", "all"
                    };
                    for (const char* bi : kBuiltins) {
                        if (sym == bi) {
                            hover_text = "```newpy\n(builtin) " + sym + "\n```";
                            break;
                        }
                    }
                }
                if (hover_text.empty() && !sym.empty()) {
                    for (const auto& raw : split_lines(it->second)) {
                        size_t p = 0;
                        while (p < raw.size() && std::isspace(static_cast<unsigned char>(raw[p]))) ++p;
                        std::string s = raw.substr(p);
                        if (s == ("import " + sym) || s.rfind(" as " + sym, 0) != std::string::npos ||
                            (s.rfind("import ", 0) == 0 && s.size() > 7 && s.substr(s.size() - sym.size()) == sym &&
                             s.rfind(" as " + sym) == s.size() - sym.size() - 4)) {
                            hover_text = "```newpy\nmodule " + sym + "\n```";
                            break;
                        }
                        if (s.rfind(sym + ": ", 0) == 0 || s.rfind(sym + " = ", 0) == 0) {
                            hover_text = "```newpy\n" + s + "\n```";
                            break;
                        }
                    }
                }
            }
            if (hover_text.empty()) {
                send_lsp_message("{\"jsonrpc\":\"2.0\",\"id\":" + raw_id + ",\"result\":null}");
            } else {
                send_lsp_message("{\"jsonrpc\":\"2.0\",\"id\":" + raw_id +
                                 ",\"result\":{\"contents\":{\"kind\":\"markdown\",\"value\":\"" +
                                 json_escape(hover_text) + "\"}}}");
            }
        } else if (method == "textDocument/definition" && has_id) {
            std::string uri;
            int line0 = 0, col0 = 0;
            extract_json_string(msg, "uri", uri);
            extract_json_int(msg, "line", line0);
            extract_json_int(msg, "character", col0);
            int def_line = -1;
            std::string def_uri = uri;
            auto it = docs.find(uri);
            if (it != docs.end()) {
                std::string sym = word_at(it->second, line0, col0);
                std::string recv = find_dot_receiver(it->second, line0, col0);
                if (!recv.empty() && !sym.empty()) {
                    fs::path mod_path;
                    std::string mod_src;
                    if (resolve_module_file(uri, recv, self_exe, mod_path, mod_src)) {
                        for (const auto& s : extract_symbols(mod_src)) {
                            if (s.name == sym) {
                                def_line = s.line0;
                                def_uri = path_to_uri(mod_path);
                                break;
                            }
                        }
                    }
                }
                if (def_line < 0) {
                    for (const auto& s : extract_symbols(it->second)) {
                        if (s.name == sym) {
                            def_line = s.line0;
                            break;
                        }
                    }
                }
                if (def_line < 0) {
                    for (const auto& pm : extract_enclosing_params(it->second, line0)) {
                        if (pm.name == sym) {
                            def_line = pm.line0;
                            break;
                        }
                    }
                }
            }
            if (def_line < 0) {
                send_lsp_message("{\"jsonrpc\":\"2.0\",\"id\":" + raw_id + ",\"result\":null}");
            } else {
                std::ostringstream oss;
                oss << "{\"jsonrpc\":\"2.0\",\"id\":" << raw_id
                    << ",\"result\":{\"uri\":\"" << json_escape(def_uri)
                    << "\",\"range\":{\"start\":{\"line\":" << def_line << ",\"character\":0},"
                    << "\"end\":{\"line\":" << def_line << ",\"character\":0}}}}";
                send_lsp_message(oss.str());
            }
        } else if (method == "textDocument/documentSymbol" && has_id) {
            std::string uri;
            extract_json_string(msg, "uri", uri);
            std::ostringstream oss;
            oss << "{\"jsonrpc\":\"2.0\",\"id\":" << raw_id << ",\"result\":[";
            auto it = docs.find(uri);
            if (it != docs.end()) {
                bool first = true;
                for (const auto& s : extract_symbols(it->second)) {
                    if (!first) oss << ",";
                    first = false;
                    oss << "{\"name\":\"" << json_escape(s.name) << "\",\"kind\":" << s.kind
                        << ",\"range\":{\"start\":{\"line\":" << s.line0 << ",\"character\":0},"
                        << "\"end\":{\"line\":" << s.line0 << ",\"character\":0}},"
                        << "\"selectionRange\":{\"start\":{\"line\":" << s.line0 << ",\"character\":0},"
                        << "\"end\":{\"line\":" << s.line0 << ",\"character\":0}}}";
                }
            }
            oss << "]}";
            send_lsp_message(oss.str());
        } else if (method == "workspace/symbol" && has_id) {
            std::string query;
            extract_json_string(msg, "query", query);
            std::string qlow = query;
            for (char& c : qlow) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            std::string seed = workspace_root_uri;
            if (seed.empty() && !docs.empty()) seed = docs.begin()->first;
            auto ws_docs = lsp_collect_ws_docs(seed, docs);
            std::ostringstream oss;
            oss << "{\"jsonrpc\":\"2.0\",\"id\":" << raw_id << ",\"result\":[";
            bool first = true;
            int count = 0;
            for (const auto& [u, content] : ws_docs) {
                for (const auto& s : extract_symbols(content)) {
                    if (!qlow.empty()) {
                        std::string nlow = s.name;
                        for (char& c : nlow) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                        if (nlow.find(qlow) == std::string::npos) continue;
                    }
                    if (!first) oss << ",";
                    first = false;
                    oss << "{\"name\":\"" << json_escape(s.name) << "\",\"kind\":" << s.kind
                        << ",\"location\":{\"uri\":\"" << json_escape(u)
                        << "\",\"range\":{\"start\":{\"line\":" << s.line0 << ",\"character\":0},"
                        << "\"end\":{\"line\":" << s.line0 << ",\"character\":0}}}}";
                    if (++count >= 200) break;
                }
                if (count >= 200) break;
            }
            oss << "]}";
            send_lsp_message(oss.str());
        } else if (method == "textDocument/signatureHelp" && has_id) {
            std::string uri;
            int line0 = 0, col0 = 0;
            extract_json_string(msg, "uri", uri);
            extract_json_int(msg, "line", line0);
            extract_json_int(msg, "character", col0);
            std::string sig;
            int active_param = 0;
            auto it = docs.find(uri);
            if (it != docs.end()) {
                auto lines = split_lines(it->second);
                if (line0 >= 0 && static_cast<size_t>(line0) < lines.size()) {
                    const std::string& line = lines[static_cast<size_t>(line0)];
                    int c = std::clamp(col0, 0, static_cast<int>(line.size()));
                    int depth = 0;
                    int open_pos = -1;
                    for (int i = c - 1; i >= 0; --i) {
                        char ch = line[static_cast<size_t>(i)];
                        if (ch == ')') ++depth;
                        else if (ch == '(') {
                            if (depth == 0) { open_pos = i; break; }
                            --depth;
                        } else if (ch == ',' && depth == 0) {
                            ++active_param;
                        }
                    }
                    if (open_pos > 0) {
                        int end = open_pos;
                        int start = end;
                        while (start > 0 && is_ident_char(line[static_cast<size_t>(start - 1)])) --start;
                        std::string callee = line.substr(static_cast<size_t>(start), static_cast<size_t>(end - start));
                        std::string recv;
                        if (start > 1 && line[static_cast<size_t>(start - 1)] == '.') {
                            int rend = start - 1;
                            int rstart = rend;
                            while (rstart > 0 && is_ident_char(line[static_cast<size_t>(rstart - 1)])) --rstart;
                            recv = line.substr(static_cast<size_t>(rstart), static_cast<size_t>(rend - rstart));
                        }
                        if (!recv.empty()) {
                            for (const auto& s : resolve_member_symbols(uri, it->second, recv, line0, self_exe)) {
                                if (s.name == callee) {
                                    if (s.kind == 5) {
                                        fs::path mp;
                                        std::string ms;
                                        if (resolve_module_file(uri, recv, self_exe, mp, ms)) {
                                            sig = extract_init_signature(ms, callee);
                                        }
                                    } else {
                                        sig = s.signature;
                                    }
                                    break;
                                }
                            }
                        }
                        if (sig.empty()) {
                            for (const auto& s : extract_symbols(it->second)) {
                                if (s.name == callee) {
                                    sig = (s.kind == 5) ? extract_init_signature(it->second, callee) : s.signature;
                                    break;
                                }
                            }
                        }
                    }
                }
            }
            if (sig.empty()) {
                send_lsp_message("{\"jsonrpc\":\"2.0\",\"id\":" + raw_id + ",\"result\":null}");
            } else {
                std::ostringstream oss;
                oss << "{\"jsonrpc\":\"2.0\",\"id\":" << raw_id
                    << ",\"result\":{\"signatures\":[{\"label\":\"" << json_escape(sig)
                    << "\"}],\"activeSignature\":0,\"activeParameter\":" << active_param << "}}";
                send_lsp_message(oss.str());
            }
        } else if (method == "textDocument/prepareCallHierarchy" && has_id) {
            std::string uri;
            int line0 = 0, col0 = 0;
            extract_json_string(msg, "uri", uri);
            extract_json_int(msg, "line", line0);
            extract_json_int(msg, "character", col0);
            int found_line = -1;
            std::string found_name, found_uri;
            auto it = docs.find(uri);
            if (it != docs.end()) {
                std::string sym = word_at(it->second, line0, col0);
                if (!sym.empty()) {
                    for (const auto& s : extract_symbols(it->second)) {
                        if (s.name == sym) {
                            found_name = s.name;
                            found_line = s.line0;
                            found_uri = uri;
                            break;
                        }
                    }
                    if (found_line < 0) {
                        auto ws = lsp_collect_ws_docs(uri, docs);
                        for (const auto& doc : ws) {
                            for (const auto& s : extract_symbols(doc.second)) {
                                if (s.name == sym) {
                                    found_name = s.name;
                                    found_line = s.line0;
                                    found_uri = doc.first;
                                    break;
                                }
                            }
                            if (found_line >= 0) break;
                        }
                    }
                }
            }
            if (found_line < 0) {
                send_lsp_message("{\"jsonrpc\":\"2.0\",\"id\":" + raw_id + ",\"result\":[]}");
            } else {
                std::string det = fs::path(uri_to_path(found_uri)).filename().string() + ":" + std::to_string(found_line + 1);
                std::ostringstream oss;
                oss << "{\"jsonrpc\":\"2.0\",\"id\":" << raw_id
                    << ",\"result\":[{\"name\":\"" << json_escape(found_name)
                    << "\",\"detail\":\"" << json_escape(det)
                    << "\",\"kind\":12,\"uri\":\"" << json_escape(found_uri)
                    << "\",\"range\":{\"start\":{\"line\":" << found_line << ",\"character\":0},"
                    << "\"end\":{\"line\":" << found_line << ",\"character\":0}},"
                    << "\"selectionRange\":{\"start\":{\"line\":" << found_line << ",\"character\":0},"
                    << "\"end\":{\"line\":" << found_line << ",\"character\":0}}}]}";
                send_lsp_message(oss.str());
            }
        } else if (method == "callHierarchy/incomingCalls" && has_id) {
            std::string target_name, uri;
            extract_json_string(msg, "name", target_name);
            extract_json_string(msg, "uri", uri);
            std::ostringstream oss;
            oss << "{\"jsonrpc\":\"2.0\",\"id\":" << raw_id << ",\"result\":[";
            if (!target_name.empty()) {
                auto ws = lsp_collect_ws_docs(uri, docs);
                bool first = true;
                for (const auto& doc : ws) {
                    const std::string& doc_uri = doc.first;
                    auto lines = split_lines(doc.second);
                    auto syms = extract_symbols(doc.second);
                    std::string fname = fs::path(uri_to_path(doc_uri)).filename().string();
                    for (size_t si = 0; si < syms.size(); ++si) {
                        if (syms[si].name == target_name && doc_uri == uri) continue;
                        int start_ln = syms[si].line0 + 1;
                        int end_ln = (si + 1 < syms.size()) ? syms[si + 1].line0 : static_cast<int>(lines.size());
                        std::vector<std::pair<int, size_t>> hits;
                        for (int ln = start_ln; ln < end_ln && ln < static_cast<int>(lines.size()); ++ln) {
                            auto cols = lsp_find_call_cols(lines[static_cast<size_t>(ln)], target_name);
                            for (size_t col : cols) hits.emplace_back(ln, col);
                        }
                        if (!hits.empty()) {
                            if (!first) oss << ",";
                            first = false;
                            std::string det = fname + ":" + std::to_string(syms[si].line0 + 1);
                            oss << "{\"from\":{\"name\":\"" << json_escape(syms[si].name)
                                << "\",\"detail\":\"" << json_escape(det)
                                << "\",\"kind\":12,\"uri\":\"" << json_escape(doc_uri)
                                << "\",\"range\":{\"start\":{\"line\":" << syms[si].line0 << ",\"character\":0},"
                                << "\"end\":{\"line\":" << syms[si].line0 << ",\"character\":0}},"
                                << "\"selectionRange\":{\"start\":{\"line\":" << syms[si].line0 << ",\"character\":0},"
                                << "\"end\":{\"line\":" << syms[si].line0 << ",\"character\":0}}},\"fromRanges\":[";
                            for (size_t hi = 0; hi < hits.size(); ++hi) {
                                if (hi > 0) oss << ",";
                                oss << "{\"start\":{\"line\":" << hits[hi].first << ",\"character\":" << hits[hi].second
                                    << "},\"end\":{\"line\":" << hits[hi].first << ",\"character\":" << (hits[hi].second + target_name.size()) << "}}";
                            }
                            oss << "]}";
                        }
                    }
                }
            }
            oss << "]}";
            send_lsp_message(oss.str());
        } else if (method == "callHierarchy/outgoingCalls" && has_id) {
            std::string src_name, uri;
            extract_json_string(msg, "name", src_name);
            extract_json_string(msg, "uri", uri);
            std::ostringstream oss;
            oss << "{\"jsonrpc\":\"2.0\",\"id\":" << raw_id << ",\"result\":[";
            if (!src_name.empty()) {
                auto ws = lsp_collect_ws_docs(uri, docs);
                const std::string* src_text = nullptr;
                auto it = docs.find(uri);
                if (it != docs.end()) src_text = &it->second;
                else {
                    for (const auto& d : ws) {
                        if (d.first == uri) { src_text = &d.second; break; }
                    }
                }
                if (src_text) {
                    auto lines = split_lines(*src_text);
                    auto local_syms = extract_symbols(*src_text);
                    int start_ln = -1, end_ln = static_cast<int>(lines.size());
                    for (size_t si = 0; si < local_syms.size(); ++si) {
                        if (local_syms[si].name == src_name) {
                            start_ln = local_syms[si].line0 + 1;
                            if (si + 1 < local_syms.size()) end_ln = local_syms[si + 1].line0;
                            break;
                        }
                    }
                    if (start_ln >= 0) {
                        /* Build workspace symbol map (same-file symbols take precedence) */
                        struct TargetSym { std::string name; std::string uri; int line0; };
                        std::unordered_map<std::string, TargetSym> sym_map;
                        for (const auto& d : ws) {
                            for (const auto& s : extract_symbols(d.second)) {
                                if (!sym_map.count(s.name)) sym_map[s.name] = {s.name, d.first, s.line0};
                            }
                        }
                        for (const auto& s : local_syms) {
                            sym_map[s.name] = {s.name, uri, s.line0};
                        }
                        bool first = true;
                        for (const auto& kv : sym_map) {
                            const auto& callee = kv.second;
                            if (callee.name == src_name && callee.uri == uri) continue;
                            std::vector<std::pair<int, size_t>> hits;
                            for (int ln = start_ln; ln < end_ln && ln < static_cast<int>(lines.size()); ++ln) {
                                auto cols = lsp_find_call_cols(lines[static_cast<size_t>(ln)], callee.name);
                                for (size_t col : cols) hits.emplace_back(ln, col);
                            }
                            if (!hits.empty()) {
                                if (!first) oss << ",";
                                first = false;
                                std::string det = fs::path(uri_to_path(callee.uri)).filename().string() + ":" + std::to_string(callee.line0 + 1);
                                oss << "{\"to\":{\"name\":\"" << json_escape(callee.name)
                                    << "\",\"detail\":\"" << json_escape(det)
                                    << "\",\"kind\":12,\"uri\":\"" << json_escape(callee.uri)
                                    << "\",\"range\":{\"start\":{\"line\":" << callee.line0 << ",\"character\":0},"
                                    << "\"end\":{\"line\":" << callee.line0 << ",\"character\":0}},"
                                    << "\"selectionRange\":{\"start\":{\"line\":" << callee.line0 << ",\"character\":0},"
                                    << "\"end\":{\"line\":" << callee.line0 << ",\"character\":0}}},\"fromRanges\":[";
                                for (size_t hi = 0; hi < hits.size(); ++hi) {
                                    if (hi > 0) oss << ",";
                                    oss << "{\"start\":{\"line\":" << hits[hi].first << ",\"character\":" << hits[hi].second
                                        << "},\"end\":{\"line\":" << hits[hi].first << ",\"character\":" << (hits[hi].second + callee.name.size()) << "}}";
                                }
                                oss << "]}";
                            }
                        }
                    }
                }
            }
            oss << "]}";
            send_lsp_message(oss.str());
        } else if (method == "textDocument/completion" && has_id) {
            std::string uri;
            int line0 = 0, col0 = 0;
            extract_json_string(msg, "uri", uri);
            extract_json_int(msg, "line", line0);
            extract_json_int(msg, "character", col0);

            std::vector<SymbolDef> members;
            bool is_member_query = false;
            auto it = docs.find(uri);
            if (it != docs.end()) {
                std::string recv = find_dot_receiver(it->second, line0, col0);
                if (!recv.empty()) {
                    is_member_query = true;
                    members = resolve_member_symbols(uri, it->second, recv, line0, self_exe);
                }
            }

            std::ostringstream oss;
            oss << "{\"jsonrpc\":\"2.0\",\"id\":" << raw_id << ",\"result\":[";
            bool first = true;
            if (is_member_query) {
                for (const auto& s : members) {
                    if (!first) oss << ",";
                    first = false;
                    oss << "{\"label\":\"" << json_escape(s.name) << "\",\"kind\":" << s.kind
                        << ",\"detail\":\"" << json_escape(s.signature) << "\"}";
                }
            } else {
                static const char* kKeywords[] = {
                    "def", "class", "end", "if", "elif", "else", "while", "for", "in",
                    "return", "import", "from", "as", "try", "catch", "raise", "match",
                    "enum", "extern", "struct", "trait", "impl", "with", "defer", "lambda",
                    "True", "False", "None", "and", "or", "not", "break", "continue", "pass"
                };
                for (const char* kw : kKeywords) {
                    if (!first) oss << ",";
                    first = false;
                    oss << "{\"label\":\"" << kw << "\",\"kind\":14}";
                }
                static const char* kBuiltins[] = {
                    "print", "len", "range", "int", "float", "str", "bool", "abs",
                    "min", "max", "sum", "sort", "sorted", "map", "filter", "enumerate",
                    "zip", "chr", "ord", "bytes", "assert", "fn_ptr", "sizeof", "input",
                    "exit", "args", "gc_collect", "gc_stats", "open", "reversed", "any", "all"
                };
                for (const char* bi : kBuiltins) {
                    if (!first) oss << ",";
                    first = false;
                    oss << "{\"label\":\"" << bi << "\",\"kind\":3,\"detail\":\"builtin\"}";
                }
                if (it != docs.end()) {
                    for (const auto& pm : extract_enclosing_params(it->second, line0)) {
                        if (!first) oss << ",";
                        first = false;
                        oss << "{\"label\":\"" << json_escape(pm.name) << "\",\"kind\":6"
                            << ",\"detail\":\"" << json_escape(pm.signature) << "\"}";
                    }
                    for (const auto& s : extract_symbols(it->second)) {
                        if (!first) oss << ",";
                        first = false;
                        oss << "{\"label\":\"" << json_escape(s.name) << "\",\"kind\":" << s.kind
                            << ",\"detail\":\"" << json_escape(s.signature) << "\"}";
                    }
                }
            }
            oss << "]}";
            send_lsp_message(oss.str());
        } else if (method == "textDocument/prepareRename" && has_id) {
            std::string uri;
            int line0 = 0, col0 = 0;
            extract_json_string(msg, "uri", uri);
            extract_json_int(msg, "line", line0);
            extract_json_int(msg, "character", col0);
            auto it = docs.find(uri);
            size_t ws_col = 0, we_col = 0;
            std::string word = (it != docs.end()) ? lsp_word_range_at(it->second, line0, col0, ws_col, we_col) : "";
            if (word.empty() || lsp_is_keyword(word)) {
                send_lsp_message("{\"jsonrpc\":\"2.0\",\"id\":" + raw_id + ",\"result\":null}");
            } else {
                std::ostringstream oss;
                oss << "{\"jsonrpc\":\"2.0\",\"id\":" << raw_id
                    << ",\"result\":{\"range\":{\"start\":{\"line\":" << line0
                    << ",\"character\":" << ws_col
                    << "},\"end\":{\"line\":" << line0
                    << ",\"character\":" << we_col
                    << "}},\"placeholder\":\"" << json_escape(word) << "\"}}";
                send_lsp_message(oss.str());
            }
        } else if (method == "textDocument/rename" && has_id) {
            std::string uri, new_name;
            int line0 = 0, col0 = 0;
            extract_json_string(msg, "uri", uri);
            extract_json_string(msg, "newName", new_name);
            extract_json_int(msg, "line", line0);
            extract_json_int(msg, "character", col0);
            std::string old_name;
            auto it = docs.find(uri);
            if (it != docs.end()) {
                old_name = word_at(it->second, line0, col0);
            }
            if (old_name.empty() || new_name.empty() || old_name == new_name || lsp_is_keyword(old_name)) {
                send_lsp_message("{\"jsonrpc\":\"2.0\",\"id\":" + raw_id + ",\"result\":{\"changes\":{}}}");
            } else {
                bool is_local_scope = false;
                int fn_s = 0, fn_e = 0;
                if (it != docs.end()) {
                    std::string dot_recv = find_dot_receiver(it->second, line0, col0);
                    auto cur_lines = split_lines(it->second);
                    if (dot_recv.empty() && lsp_find_enclosing_fn_range(cur_lines, line0, fn_s, fn_e) &&
                        lsp_is_local_in_fn(it->second, cur_lines, fn_s, fn_e, old_name)) {
                        is_local_scope = true;
                    }
                }
                std::vector<std::pair<std::string, std::string>> target_docs;
                if (is_local_scope && it != docs.end()) {
                    target_docs.emplace_back(uri, it->second);
                } else {
                    target_docs = lsp_collect_ws_docs(uri, docs);
                }
                std::ostringstream oss;
                oss << "{\"jsonrpc\":\"2.0\",\"id\":" << raw_id << ",\"result\":{\"changes\":{";
                bool first_doc = true;
                for (const auto& doc : target_docs) {
                    auto lines = split_lines(doc.second);
                    int ln_lo = is_local_scope ? std::max(0, fn_s) : 0;
                    int ln_hi = is_local_scope ? std::min(static_cast<int>(lines.size()) - 1, fn_e) : (static_cast<int>(lines.size()) - 1);
                    std::vector<std::pair<int, size_t>> edits;
                    for (int ln = ln_lo; ln <= ln_hi; ++ln) {
                        for (size_t col : lsp_find_ident_cols(lines[static_cast<size_t>(ln)], old_name, is_local_scope)) {
                            edits.emplace_back(ln, col);
                        }
                    }
                    if (edits.empty()) continue;
                    if (!first_doc) oss << ",";
                    first_doc = false;
                    oss << "\"" << json_escape(doc.first) << "\":[";
                    for (size_t ei = 0; ei < edits.size(); ++ei) {
                        if (ei > 0) oss << ",";
                        oss << "{\"range\":{\"start\":{\"line\":" << edits[ei].first
                            << ",\"character\":" << edits[ei].second
                            << "},\"end\":{\"line\":" << edits[ei].first
                            << ",\"character\":" << (edits[ei].second + old_name.size())
                            << "}},\"newText\":\"" << json_escape(new_name) << "\"}";
                    }
                    oss << "]";
                }
                oss << "}}}";
                send_lsp_message(oss.str());
            }
        } else if (method == "textDocument/codeAction" && has_id) {
            std::string uri, diag_msg;
            int line0 = 0, col0 = 0;
            extract_json_string(msg, "uri", uri);
            extract_json_int(msg, "line", line0);
            extract_json_int(msg, "character", col0);
            extract_json_string(msg, "message", diag_msg);
            std::ostringstream oss;
            oss << "{\"jsonrpc\":\"2.0\",\"id\":" << raw_id << ",\"result\":[";
            bool emitted = false;
            auto it = docs.find(uri);
            if (it != docs.end() && !diag_msg.empty()) {
                size_t dym = diag_msg.find("did you mean '");
                if (dym != std::string::npos) {
                    size_t s0 = dym + 14;
                    size_t s1 = diag_msg.find('\'', s0);
                    if (s1 != std::string::npos && s1 > s0) {
                        std::string sugg = diag_msg.substr(s0, s1 - s0);
                        std::string cur_w = word_at(it->second, line0, col0);
                        auto lines = split_lines(it->second);
                        if (!cur_w.empty() && line0 >= 0 && static_cast<size_t>(line0) < lines.size()) {
                            const std::string& ln_txt = lines[static_cast<size_t>(line0)];
                            size_t c = static_cast<size_t>(std::clamp(col0, 0, static_cast<int>(ln_txt.size())));
                            while (c > 0 && is_ident_char(ln_txt[c - 1])) --c;
                            oss << "{\"title\":\"Replace with '" << json_escape(sugg)
                                << "'\",\"kind\":\"quickfix\",\"edit\":{\"changes\":{\""
                                << json_escape(uri) << "\":[{\"range\":{\"start\":{\"line\":" << line0
                                << ",\"character\":" << c << "},\"end\":{\"line\":" << line0
                                << ",\"character\":" << (c + cur_w.size())
                                << "}},\"newText\":\"" << json_escape(sugg) << "\"}]}}}";
                            emitted = true;
                        }
                    }
                }
                size_t unu = diag_msg.find("unused local variable '");
                if (!emitted && unu != std::string::npos) {
                    size_t s0 = unu + 23;
                    size_t s1 = diag_msg.find('\'', s0);
                    if (s1 != std::string::npos && s1 > s0) {
                        std::string vname = diag_msg.substr(s0, s1 - s0);
                        auto lines = split_lines(it->second);
                        for (int ln = std::max(0, line0); ln < static_cast<int>(lines.size()); ++ln) {
                            auto cols = lsp_find_ident_cols(lines[static_cast<size_t>(ln)], vname);
                            if (!cols.empty()) {
                                oss << "{\"title\":\"Prefix '" << json_escape(vname)
                                    << "' with '_'\",\"kind\":\"quickfix\",\"edit\":{\"changes\":{\""
                                    << json_escape(uri) << "\":[{\"range\":{\"start\":{\"line\":" << ln
                                    << ",\"character\":" << cols[0] << "},\"end\":{\"line\":" << ln
                                    << ",\"character\":" << (cols[0] + vname.size())
                                    << "}},\"newText\":\"_" << json_escape(vname) << "\"}]}}}";
                                emitted = true;
                                break;
                            }
                        }
                    }
                }
                size_t uimp = diag_msg.find("unused import '");
                if (!emitted && uimp != std::string::npos) {
                    size_t s0 = uimp + 15;
                    size_t s1 = diag_msg.find('\'', s0);
                    if (s1 != std::string::npos && s1 > s0) {
                        std::string iname = diag_msg.substr(s0, s1 - s0);
                        auto lines = split_lines(it->second);
                        if (line0 >= 0 && static_cast<size_t>(line0) < lines.size()) {
                            int end_ln = (static_cast<size_t>(line0 + 1) < lines.size()) ? (line0 + 1) : line0;
                            size_t end_ch = (end_ln > line0) ? 0 : lines[static_cast<size_t>(line0)].size();
                            oss << "{\"title\":\"Remove unused import '" << json_escape(iname)
                                << "'\",\"kind\":\"quickfix\",\"edit\":{\"changes\":{\""
                                << json_escape(uri) << "\":[{\"range\":{\"start\":{\"line\":" << line0
                                << ",\"character\":0},\"end\":{\"line\":" << end_ln
                                << ",\"character\":" << end_ch
                                << "}},\"newText\":\"\"}]}}}";
                            emitted = true;
                        }
                    }
                }
            }
            oss << "]}";
            send_lsp_message(oss.str());
        } else if (method == "workspace/didChangeConfiguration") {
            bool ih_val = true;
            if (extract_json_bool(msg, "inlayHints", ih_val)) {
                inlay_hints_enabled = ih_val;
            } else {
                size_t ih_pos = msg.find("\"inlayHints\"");
                if (ih_pos != std::string::npos && extract_json_bool(msg, "enabled", ih_val, ih_pos)) {
                    inlay_hints_enabled = ih_val;
                }
            }
        } else if (method == "textDocument/documentHighlight" && has_id) {
            std::string uri;
            int line0 = 0, col0 = 0;
            extract_json_string(msg, "uri", uri);
            extract_json_int(msg, "line", line0);
            extract_json_int(msg, "character", col0);
            auto it = docs.find(uri);
            std::string name = (it != docs.end()) ? word_at(it->second, line0, col0) : "";
            if (name.empty() || it == docs.end()) {
                send_lsp_message("{\"jsonrpc\":\"2.0\",\"id\":" + raw_id + ",\"result\":[]}");
            } else {
                auto lines = split_lines(it->second);
                bool is_local_scope = false;
                int fn_s = 0, fn_e = 0;
                std::string dot_recv = find_dot_receiver(it->second, line0, col0);
                if (dot_recv.empty() && lsp_find_enclosing_fn_range(lines, line0, fn_s, fn_e) &&
                    lsp_is_local_in_fn(it->second, lines, fn_s, fn_e, name)) {
                    is_local_scope = true;
                }
                int ln_lo = is_local_scope ? std::max(0, fn_s) : 0;
                int ln_hi = is_local_scope ? std::min(static_cast<int>(lines.size()) - 1, fn_e) : (static_cast<int>(lines.size()) - 1);
                std::ostringstream oss;
                oss << "{\"jsonrpc\":\"2.0\",\"id\":" << raw_id << ",\"result\":[";
                bool first = true;
                for (int ln = ln_lo; ln <= ln_hi; ++ln) {
                    const std::string& ltxt_line = lines[static_cast<size_t>(ln)];
                    for (size_t col : lsp_find_ident_cols(ltxt_line, name, is_local_scope)) {
                        if (!first) oss << ",";
                        first = false;
                        oss << "{\"range\":{\"start\":{\"line\":" << ln << ",\"character\":" << col
                            << "},\"end\":{\"line\":" << ln << ",\"character\":" << (col + name.size())
                            << "}},\"kind\":1}";
                    }
                }
                oss << "]}";
                send_lsp_message(oss.str());
            }
        } else if (method == "textDocument/foldingRange" && has_id) {
            std::string uri;
            extract_json_string(msg, "uri", uri);
            auto it = docs.find(uri);
            if (it == docs.end()) {
                send_lsp_message("{\"jsonrpc\":\"2.0\",\"id\":" + raw_id + ",\"result\":[]}");
            } else {
                auto lines = split_lines(it->second);
                struct FoldItem { int start_line; int end_line; const char* kind; };
                struct OpenBlock { int line; bool is_trait; };
                std::vector<FoldItem> folds;
                std::vector<OpenBlock> block_stack;
                int comment_start = -1;
                char triple_quote = 0; // '"' or '\'' when inside a multiline string
                auto is_word_prefix = [](const std::string& t, const char* kw) {
                    size_t n = std::strlen(kw);
                    if (t.size() < n || t.compare(0, n, kw) != 0) return false;
                    if (t.size() == n) return true;
                    char c = t[n];
                    return c == ' ' || c == '\t' || c == '(' || c == '[' || c == '"';
                };
                auto update_triple_quote = [](const std::string& line, char& tq) {
                    size_t i = 0, n = line.size();
                    while (i < n) {
                        if (tq != 0) {
                            if (line[i] == '\\' && i + 1 < n) { i += 2; continue; }
                            if (i + 2 < n && line[i] == tq && line[i + 1] == tq && line[i + 2] == tq) {
                                tq = 0;
                                i += 3;
                                continue;
                            }
                            ++i;
                        } else {
                            if (line[i] == '#') break;
                            if (i + 2 < n && ((line[i] == '"' && line[i + 1] == '"' && line[i + 2] == '"') ||
                                              (line[i] == '\'' && line[i + 1] == '\'' && line[i + 2] == '\''))) {
                                tq = line[i];
                                i += 3;
                                continue;
                            }
                            if (line[i] == '"' || line[i] == '\'') {
                                char q = line[i++];
                                while (i < n) {
                                    if (line[i] == '\\' && i + 1 < n) { i += 2; continue; }
                                    if (line[i] == q) { ++i; break; }
                                    ++i;
                                }
                                continue;
                            }
                            ++i;
                        }
                    }
                };
                for (int ln = 0; ln < static_cast<int>(lines.size()); ++ln) {
                    const std::string& raw = lines[static_cast<size_t>(ln)];
                    if (triple_quote != 0) {
                        update_triple_quote(raw, triple_quote);
                        continue;
                    }
                    size_t s = 0;
                    while (s < raw.size() && (raw[s] == ' ' || raw[s] == '\t')) ++s;
                    std::string t = raw.substr(s);
                    while (!t.empty() && (t.back() == '\r' || t.back() == ' ' || t.back() == '\t')) t.pop_back();
                    if (!t.empty() && t[0] == '#') {
                        if (comment_start < 0) comment_start = ln;
                        continue;
                    } else if (comment_start >= 0) {
                        if (ln - 1 > comment_start) folds.push_back({comment_start, ln - 1, "comment"});
                        comment_start = -1;
                    }
                    if (t.empty()) continue;
                    bool in_trait = !block_stack.empty() && block_stack.back().is_trait;
                    if (t == "end" || t.rfind("end ", 0) == 0 || t.rfind("end#", 0) == 0) {
                        if (!block_stack.empty()) {
                            int st = block_stack.back().line;
                            block_stack.pop_back();
                            if (ln > st) folds.push_back({st, ln, "region"});
                        }
                        update_triple_quote(raw, triple_quote);
                        continue;
                    }
                    bool is_trait_kw = is_word_prefix(t, "trait");
                    bool is_def_kw = is_word_prefix(t, "def");
                    bool opens =
                        (is_def_kw && !in_trait) || is_word_prefix(t, "class") ||
                        is_word_prefix(t, "struct") || is_word_prefix(t, "enum") ||
                        is_trait_kw || is_word_prefix(t, "impl") ||
                        is_word_prefix(t, "match") || is_word_prefix(t, "if") ||
                        is_word_prefix(t, "while") || is_word_prefix(t, "for") ||
                        is_word_prefix(t, "try") || is_word_prefix(t, "with") ||
                        (is_word_prefix(t, "extern") && t.find(" def ") == std::string::npos) ||
                        (is_word_prefix(t, "export") && t.find(" def ") != std::string::npos);
                    if (opens) {
                        if (!(t.size() >= 4 && t.compare(t.size() - 4, 4, " end") == 0)) {
                            block_stack.push_back({ln, is_trait_kw});
                        }
                    }
                    update_triple_quote(raw, triple_quote);
                }
                if (comment_start >= 0 && static_cast<int>(lines.size()) - 1 > comment_start) {
                    folds.push_back({comment_start, static_cast<int>(lines.size()) - 1, "comment"});
                }
                std::ostringstream oss;
                oss << "{\"jsonrpc\":\"2.0\",\"id\":" << raw_id << ",\"result\":[";
                for (size_t i = 0; i < folds.size(); ++i) {
                    if (i > 0) oss << ",";
                    oss << "{\"startLine\":" << folds[i].start_line
                        << ",\"endLine\":" << folds[i].end_line
                        << ",\"kind\":\"" << folds[i].kind << "\"}";
                }
                oss << "]}";
                send_lsp_message(oss.str());
            }
        } else if (method == "textDocument/references" && has_id) {
            std::string uri;
            int line0 = 0, col0 = 0;
            bool include_decl = true;
            extract_json_string(msg, "uri", uri);
            extract_json_int(msg, "line", line0);
            extract_json_int(msg, "character", col0);
            extract_json_bool(msg, "includeDeclaration", include_decl);
            std::string name;
            auto it = docs.find(uri);
            if (it != docs.end()) {
                name = word_at(it->second, line0, col0);
            }
            if (name.empty()) {
                send_lsp_message("{\"jsonrpc\":\"2.0\",\"id\":" + raw_id + ",\"result\":[]}");
            } else {
                bool is_local_scope = false;
                int fn_s = 0, fn_e = 0;
                if (it != docs.end()) {
                    std::string dot_recv = find_dot_receiver(it->second, line0, col0);
                    auto cur_lines = split_lines(it->second);
                    if (dot_recv.empty() && lsp_find_enclosing_fn_range(cur_lines, line0, fn_s, fn_e) &&
                        lsp_is_local_in_fn(it->second, cur_lines, fn_s, fn_e, name)) {
                        is_local_scope = true;
                    }
                }
                std::vector<std::pair<std::string, std::string>> target_docs;
                if (is_local_scope && it != docs.end()) {
                    target_docs.emplace_back(uri, it->second);
                } else {
                    target_docs = lsp_collect_ws_docs(uri, docs);
                }
                std::ostringstream oss;
                oss << "{\"jsonrpc\":\"2.0\",\"id\":" << raw_id << ",\"result\":[";
                bool first = true;
                for (const auto& doc : target_docs) {
                    auto lines = split_lines(doc.second);
                    int ln_lo = is_local_scope ? std::max(0, fn_s) : 0;
                    int ln_hi = is_local_scope ? std::min(static_cast<int>(lines.size()) - 1, fn_e) : (static_cast<int>(lines.size()) - 1);
                    for (int ln = ln_lo; ln <= ln_hi; ++ln) {
                        const std::string& ltxt_line = lines[static_cast<size_t>(ln)];
                        for (size_t col : lsp_find_ident_cols(ltxt_line, name, is_local_scope)) {
                            if (!include_decl && doc.first == uri && ln == line0) {
                                size_t s = 0;
                                while (s < ltxt_line.size() && (ltxt_line[s] == ' ' || ltxt_line[s] == '\t')) ++s;
                                std::string t = ltxt_line.substr(s);
                                if (t.rfind("def ", 0) == 0 || t.rfind("class ", 0) == 0 ||
                                    t.rfind("struct ", 0) == 0 || t.rfind("enum ", 0) == 0 ||
                                    t.rfind("trait ", 0) == 0 || t.rfind("type ", 0) == 0 ||
                                    t.rfind("const ", 0) == 0) {
                                    continue;
                                }
                            }
                            if (!first) oss << ",";
                            first = false;
                            oss << "{\"uri\":\"" << json_escape(doc.first)
                                << "\",\"range\":{\"start\":{\"line\":" << ln
                                << ",\"character\":" << col
                                << "},\"end\":{\"line\":" << ln
                                << ",\"character\":" << (col + name.size()) << "}}}";
                        }
                    }
                }
                oss << "]}";
                send_lsp_message(oss.str());
            }
        } else if (method == "textDocument/formatting" && has_id) {
            std::string uri;
            extract_json_string(msg, "uri", uri);
            auto it = docs.find(uri);
            if (it == docs.end()) {
                send_lsp_message("{\"jsonrpc\":\"2.0\",\"id\":" + raw_id + ",\"result\":[]}");
            } else {
                const std::string& orig = it->second;
                std::string formatted = newpy::format_newpy_source(orig);
                std::string orig_lf;
                orig_lf.reserve(orig.size());
                for (char c : orig) if (c != '\r') orig_lf.push_back(c);
                if (orig_lf == formatted) {
                    send_lsp_message("{\"jsonrpc\":\"2.0\",\"id\":" + raw_id + ",\"result\":[]}");
                } else {
                    auto lines = split_lines(orig);
                    int last_line = lines.empty() ? 0 : static_cast<int>(lines.size() - 1);
                    size_t last_char = lines.empty() ? 0 : lines.back().size();
                    std::ostringstream oss;
                    oss << "{\"jsonrpc\":\"2.0\",\"id\":" << raw_id
                        << ",\"result\":[{\"range\":{\"start\":{\"line\":0,\"character\":0},\"end\":{\"line\":"
                        << last_line << ",\"character\":" << last_char
                        << "}},\"newText\":\"" << json_escape(formatted) << "\"}]}";
                    send_lsp_message(oss.str());
                }
            }
        } else if (method == "textDocument/inlayHint" && has_id) {
            std::string uri;
            extract_json_string(msg, "uri", uri);
            auto it = docs.find(uri);
            if (!inlay_hints_enabled || it == docs.end()) {
                send_lsp_message("{\"jsonrpc\":\"2.0\",\"id\":" + raw_id + ",\"result\":[]}");
            } else {
                int start_line = 0;
                int end_line = 1000000;
                size_t rpos = msg.find("\"range\"");
                if (rpos != std::string::npos) {
                    size_t spos = msg.find("\"start\"", rpos);
                    size_t epos = msg.find("\"end\"", rpos);
                    if (spos != std::string::npos) extract_json_int(msg, "line", start_line, spos);
                    if (epos != std::string::npos) extract_json_int(msg, "line", end_line, epos);
                }
                auto hints = compute_inlay_hints(self_exe, uri, it->second, start_line, end_line);
                std::ostringstream oss;
                oss << "{\"jsonrpc\":\"2.0\",\"id\":" << raw_id << ",\"result\":[";
                for (size_t i = 0; i < hints.size(); ++i) {
                    if (i > 0) oss << ",";
                    oss << "{\"position\":{\"line\":" << hints[i].line0
                        << ",\"character\":" << hints[i].col0
                        << "},\"label\":\"" << json_escape(hints[i].label)
                        << "\",\"kind\":" << hints[i].kind
                        << ",\"paddingLeft\":false,\"paddingRight\":false}";
                }
                oss << "]}";
                send_lsp_message(oss.str());
            }
        } else if (has_id) {
            send_lsp_message("{\"jsonrpc\":\"2.0\",\"id\":" + raw_id + ",\"result\":null}");
        }
    }
    return 0;
}

} // namespace newpy
