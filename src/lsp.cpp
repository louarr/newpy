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
    for (size_t i = 0; i < lines.size(); ++i) {
        std::string s = lines[i];
        size_t p = 0;
        while (p < s.size() && std::isspace(static_cast<unsigned char>(s[p]))) ++p;
        s = s.substr(p);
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
        }
    }
    return syms;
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

int run_lsp_server(const std::string& self_exe) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif

    std::unordered_map<std::string, std::string> docs;
    bool shutdown_requested = false;

    std::string msg;
    while (read_lsp_message(msg)) {
        std::string method;
        extract_json_string(msg, "method", method);
        std::string raw_id;
        bool has_id = extract_json_id(msg, raw_id);

        if (method == "initialize") {
            std::string resp =
                "{\"jsonrpc\":\"2.0\",\"id\":" + (has_id ? raw_id : "null") +
                ",\"result\":{\"capabilities\":{"
                "\"textDocumentSync\":1,"
                "\"hoverProvider\":true,"
                "\"definitionProvider\":true,"
                "\"completionProvider\":{\"triggerCharacters\":[\".\"]}"
                "},\"serverInfo\":{\"name\":\"newpyc-lsp\",\"version\":\"0.5.0\"}}}";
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
                for (const auto& s : extract_symbols(it->second)) {
                    if (s.name == sym) {
                        hover_text = "```newpy\n" + s.signature + "\n```";
                        break;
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
            auto it = docs.find(uri);
            if (it != docs.end()) {
                std::string sym = word_at(it->second, line0, col0);
                for (const auto& s : extract_symbols(it->second)) {
                    if (s.name == sym) {
                        def_line = s.line0;
                        break;
                    }
                }
            }
            if (def_line < 0) {
                send_lsp_message("{\"jsonrpc\":\"2.0\",\"id\":" + raw_id + ",\"result\":null}");
            } else {
                std::ostringstream oss;
                oss << "{\"jsonrpc\":\"2.0\",\"id\":" << raw_id
                    << ",\"result\":{\"uri\":\"" << json_escape(uri)
                    << "\",\"range\":{\"start\":{\"line\":" << def_line << ",\"character\":0},"
                    << "\"end\":{\"line\":" << def_line << ",\"character\":0}}}}";
                send_lsp_message(oss.str());
            }
        } else if (method == "textDocument/completion" && has_id) {
            std::string uri;
            extract_json_string(msg, "uri", uri);
            static const char* kKeywords[] = {
                "def", "class", "end", "if", "elif", "else", "while", "for", "in",
                "return", "import", "from", "as", "try", "catch", "raise", "match",
                "enum", "extern", "True", "False", "None", "and", "or", "not"
            };
            std::ostringstream oss;
            oss << "{\"jsonrpc\":\"2.0\",\"id\":" << raw_id << ",\"result\":[";
            bool first = true;
            for (const char* kw : kKeywords) {
                if (!first) oss << ",";
                first = false;
                oss << "{\"label\":\"" << kw << "\",\"kind\":14}";
            }
            auto it = docs.find(uri);
            if (it != docs.end()) {
                for (const auto& s : extract_symbols(it->second)) {
                    if (!first) oss << ",";
                    first = false;
                    oss << "{\"label\":\"" << json_escape(s.name) << "\",\"kind\":" << s.kind
                        << ",\"detail\":\"" << json_escape(s.signature) << "\"}";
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
