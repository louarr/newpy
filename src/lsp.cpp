#include "lsp.hpp"

#include "common.hpp"
#include "module_loader.hpp"
#include "typechecker.hpp"

#include <algorithm>
#include <cctype>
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

std::vector<SymbolDef> extract_symbols(const std::string& text) {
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

std::vector<SymbolDef> extract_class_members(const std::string& text, const std::string& class_name) {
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

static std::vector<size_t> lsp_find_ident_cols(const std::string& line, const std::string& name) {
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
                cols.push_back(i);
                i += m - 1;
            }
        }
    }
    return cols;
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

int run_lsp_server(const std::string& self_exe) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif

    std::unordered_map<std::string, std::string> docs;
    std::string workspace_root_uri;
    bool shutdown_requested = false;

    std::string msg;
    while (read_lsp_message(msg)) {
        std::string method;
        extract_json_string(msg, "method", method);
        std::string raw_id;
        bool has_id = extract_json_id(msg, raw_id);

        if (method == "initialize") {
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
                "\"documentSymbolProvider\":true,"
                "\"workspaceSymbolProvider\":true,"
                "\"signatureHelpProvider\":{\"triggerCharacters\":[\"(\",\",\"]},"
                "\"callHierarchyProvider\":true,"
                "\"renameProvider\":true,"
                "\"codeActionProvider\":true,"
                "\"completionProvider\":{\"triggerCharacters\":[\".\"]}"
                "},\"serverInfo\":{\"name\":\"newpyc-lsp\",\"version\":\"0.14.1\"}}}";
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
            if (old_name.empty() || new_name.empty() || old_name == new_name) {
                send_lsp_message("{\"jsonrpc\":\"2.0\",\"id\":" + raw_id + ",\"result\":{\"changes\":{}}}");
            } else {
                auto ws = lsp_collect_ws_docs(uri, docs);
                std::ostringstream oss;
                oss << "{\"jsonrpc\":\"2.0\",\"id\":" << raw_id << ",\"result\":{\"changes\":{";
                bool first_doc = true;
                for (const auto& doc : ws) {
                    auto lines = split_lines(doc.second);
                    std::vector<std::pair<int, size_t>> edits;
                    for (int ln = 0; ln < static_cast<int>(lines.size()); ++ln) {
                        for (size_t col : lsp_find_ident_cols(lines[static_cast<size_t>(ln)], old_name)) {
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
        } else if (has_id) {
            send_lsp_message("{\"jsonrpc\":\"2.0\",\"id\":" + raw_id + ",\"result\":null}");
        }
    }
    return 0;
}

} // namespace newpy
