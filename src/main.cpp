#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "codegen.hpp"
#include "common.hpp"
#include "lsp.hpp"
#include "dap.hpp"
#include "module_loader.hpp"
#include "toolchain.hpp"
#include "typechecker.hpp"

#include <algorithm>
#include <chrono>
#include <atomic>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fs = std::filesystem;

static std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else out.push_back(static_cast<char>(c));
    }
    return out;
}

static void print_usage() {
    std::cout
        << "NewPy Compiler (newpyc) - Python-like static language with 'end' blocks -> LLVM IR -> native binary\n\n"
        << "Usage:\n"
        << "  newpyc <input.np> [options]        Compile a single NewPy file\n"
        << "  newpyc -e \"<code>\" [-- args...]    Compile and run an inline NewPy snippet\n"
        << "  newpyc new <name> [--cli|--gui|--lib]  Create a new project folder from a template\n"
        << "  newpyc init [dir] [--cli|--gui|--lib]  Initialize newpy.toml in the current or given dir\n"
        << "  newpyc add <name> --path <dir> | --git <url> [--tag <ref>]  Add/fetch a dependency\n"
        << "  newpyc remove <name>               Remove a dependency from newpy.toml\n"
        << "  newpyc deps [folder] [--fetch]     List, fetch, or update project dependencies & search paths\n"
        << "  newpyc build [folder] [--release]  Build the project defined by newpy.toml\n"
        << "  newpyc install [folder] [--dir p]  Build release binary and install to PATH bin dir\n"
        << "  newpyc run [file.np] [-- args...]  Build & run the project, or a single .np file\n"
        << "  newpyc test [filter] [--parallel|-j N] [--list]  Discover/list/run tests/*_test.np\n"
        << "  newpyc clean [folder] [--all]      Remove target/ (and .newpy/ cache with --all)\n"
        << "  newpyc doc [module]                List stdlib modules or show a module's public API\n"
        << "  newpyc doctor                      Check compiler, stdlib, runtime, and linker toolchain\n"
        << "  newpyc check [file|folder]         Type-check a file or project (newpy.toml + tests)\n"
        << "  newpyc run --watch <file.np>       Re-run automatically when .np files change\n"
        << "  newpyc fmt [paths...] [--check]    Format NewPy source files (4-space indentation)\n"
        << "  newpyc repl                        Start an interactive NewPy REPL session\n"
        << "  newpyc lsp                         Start the built-in LSP server over stdio\n"
        << "  newpyc dap                         Start the built-in DAP debugger over stdio\n\n"
        << "Options:\n"
        << "  -o <path>          Output path (.exe/.dll on Windows, or .ll when --emit-ll is set)\n"
        << "  --shared, --dll    Build a shared library (.dll + import .lib on Windows, .so/.dylib on POSIX)\n"
        << "  --windows, --gui   Build a Windows GUI executable (/SUBSYSTEM:WINDOWS, no console window)\n"
        << "  --subsystem=<kind> Set Windows subsystem ('windows' or 'console', default: console)\n"
        << "  --emit-stub[=path] Emit an importable .np FFI stub alongside a --shared library\n"
        << "  --check            Type-check only without emitting LLVM IR or linking\n"
        << "  --json             Emit diagnostics as JSON (for editor / LSP integration)\n"
        << "  --warn             Emit compiler warnings (e.g. unused local variables)\n"
        << "  --deny-warnings    Treat compiler warnings as errors\n"
        << "  --time             Print per-phase compilation timings (ms) to stderr\n"
        << "  -I <dir>           Add a module search directory (checked before NEWPY_PATH and stdlib)\n"
        << "  -L <dir>           Add a library search directory for linking\n"
        << "  -l <lib>           Link an additional import library or native library\n"
        << "  --emit-ll, -S      Emit LLVM IR (.ll) only without linking an executable\n"
        << "  --keep-ll          Keep the generated .ll file alongside the executable\n"
        << "  --keep-obj         Keep the intermediate object file\n"
        << "  --no-trace         Disable runtime traceback frames for maximum release speed\n"
        << "  --trace-lines      Force exact per-line tracebacks even at -O2/-O3\n"
        << "  -g, --debug        Emit LLVM debug info (!dbg) and PDB/DWARF debug symbols\n"
        << "  --target <triple>  Override LLVM target triple (default: host target)\n"
        << "  -O0/-O1/-O2/-O3/-Os/-Oz  Set LLVM optimization level (-Os/-Oz optimize for size + strip)\n"
        << "  -r, --run          Run the compiled executable immediately after building\n"
        << "  -- <args...>       Pass remaining arguments to the program when using --run\n"
        << "  -V, --version      Show compiler version\n"
        << "  -v, --verbose      Show toolchain discovery and linker commands\n"
        << "  -h, --help         Show this help message\n";
}

static std::string trim_str(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
    return s.substr(a, b - a);
}

static std::string unquote_toml_str(const std::string& s) {
    std::string t = trim_str(s);
    if (t.size() >= 2 && ((t.front() == '"' && t.back() == '"') || (t.front() == '\'' && t.back() == '\''))) {
        return t.substr(1, t.size() - 2);
    }
    return t;
}

static std::vector<std::string> parse_toml_str_list(const std::string& s) {
    std::vector<std::string> out;
    std::string t = trim_str(s);
    if (t.size() >= 2 && t.front() == '[' && t.back() == ']') {
        t = t.substr(1, t.size() - 2);
    }
    std::stringstream ss(t);
    std::string item;
    while (std::getline(ss, item, ',')) {
        std::string v = unquote_toml_str(item);
        if (!v.empty()) out.push_back(v);
    }
    return out;
}

struct DepSpec {
    std::string name;
    std::string path;
    std::string git_url;
    std::string git_tag;
};

struct ProjectManifest {
    std::string name = "app";
    std::string version = "0.1.0";
    std::string entry = "src/main.np";
    std::string kind = "cli";
    std::string subsystem = "console";
    int opt = 2;
    bool debug = false;
    std::vector<std::string> include_dirs;
    std::vector<std::string> link_dirs;
    std::vector<std::string> link_libs;
    std::vector<std::string> native_dlls;
    std::vector<std::string> flags;
    std::vector<DepSpec> dependencies;
};

static bool load_project_manifest(const fs::path& path, ProjectManifest& out) {
    std::ifstream in(path);
    if (!in) return false;
    std::string line;
    std::string section;
    fs::path manifest_dir = path.parent_path();
    auto strip_toml_comment = [](const std::string& s) -> std::string {
        char quote = 0;
        bool esc = false;
        for (size_t i = 0; i < s.size(); ++i) {
            char c = s[i];
            if (quote != 0) {
                if (quote == '"' && esc) { esc = false; continue; }
                if (quote == '"' && c == '\\') { esc = true; continue; }
                if (c == quote) quote = 0;
            } else {
                if (c == '"' || c == '\'') quote = c;
                else if (c == '#') return s.substr(0, i);
            }
        }
        return s;
    };
    auto parse_inline_table = [](const std::string& s) -> std::unordered_map<std::string, std::string> {
        std::unordered_map<std::string, std::string> kv;
        size_t i = 0, n = s.size();
        while (i < n && s[i] != '{') ++i;
        if (i >= n) return kv;
        ++i;
        while (i < n) {
            while (i < n && (s[i] == ' ' || s[i] == '\t' || s[i] == ',')) ++i;
            if (i >= n || s[i] == '}') break;
            size_t ks = i;
            while (i < n && s[i] != '=' && s[i] != ',' && s[i] != '}') ++i;
            std::string fk = trim_str(s.substr(ks, i - ks));
            if (i >= n || s[i] != '=') break;
            ++i;
            while (i < n && (s[i] == ' ' || s[i] == '\t')) ++i;
            std::string fv;
            if (i < n && (s[i] == '"' || s[i] == '\'')) {
                char q = s[i++];
                bool esc = false;
                while (i < n) {
                    char c = s[i++];
                    if (q == '"' && esc) { fv.push_back(c); esc = false; continue; }
                    if (q == '"' && c == '\\') { esc = true; continue; }
                    if (c == q) break;
                    fv.push_back(c);
                }
            } else {
                size_t vs = i;
                while (i < n && s[i] != ',' && s[i] != '}') ++i;
                fv = trim_str(s.substr(vs, i - vs));
            }
            if (!fk.empty()) kv[fk] = fv;
        }
        return kv;
    };
    while (std::getline(in, line)) {
        line = trim_str(strip_toml_comment(line));
        if (line.empty()) continue;
        if (line.front() == '[' && line.back() == ']') {
            section = trim_str(line.substr(1, line.size() - 2));
            continue;
        }
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trim_str(line.substr(0, eq));
        std::string raw_val = trim_str(line.substr(eq + 1));
        std::string val = unquote_toml_str(raw_val);
        if (section == "dependencies") {
            DepSpec ds;
            ds.name = key;
            if (!raw_val.empty() && raw_val.front() == '{') {
                auto tbl = parse_inline_table(raw_val);
                if (tbl.count("path")) ds.path = tbl["path"];
                if (tbl.count("git")) ds.git_url = tbl["git"];
                if (tbl.count("tag")) ds.git_tag = tbl["tag"];
            } else {
                ds.path = val;
            }
            fs::path dp;
            if (!ds.path.empty()) {
                dp = fs::path(ds.path);
                if (dp.is_relative() && !manifest_dir.empty()) dp = manifest_dir / dp;
            } else if (!ds.git_url.empty()) {
                dp = (manifest_dir.empty() ? fs::current_path() : manifest_dir) / ".newpy" / "deps" / key;
            }
            if (!dp.empty()) {
                out.dependencies.push_back(ds);
                fs::path dp_src = dp / "src";
                if (fs::exists(dp_src) && fs::is_directory(dp_src)) {
                    out.include_dirs.push_back(dp_src.string());
                }
                out.include_dirs.push_back(dp.string());
                fs::path dp_target = dp / "target";
                if (fs::exists(dp_target) && fs::is_directory(dp_target)) {
                    out.link_dirs.push_back(dp_target.string());
                }
                out.link_dirs.push_back(dp.string());
            }
            continue;
        }
        if (section == "native") {
            auto resolve_rel = [&](const std::string& pstr) -> std::string {
                fs::path fp(pstr);
                if (fp.is_relative() && !manifest_dir.empty()) fp = manifest_dir / fp;
                return fp.string();
            };
            auto append_dirs = [&](const std::vector<std::string>& vals) {
                for (const auto& v : vals) out.link_dirs.push_back(resolve_rel(v));
            };
            auto append_libs = [&](const std::vector<std::string>& vals) {
                out.link_libs.insert(out.link_libs.end(), vals.begin(), vals.end());
            };
            auto append_dlls = [&](const std::vector<std::string>& vals) {
                for (const auto& v : vals) out.native_dlls.push_back(resolve_rel(v));
            };
            if (key == "lib_dirs" || key == "link_dirs") append_dirs(parse_toml_str_list(raw_val));
            else if (key == "libs" || key == "link_libs") append_libs(parse_toml_str_list(raw_val));
            else if (key == "dlls" || key == "copy_files" || key == "runtime_libs") append_dlls(parse_toml_str_list(raw_val));
#ifdef _WIN32
            else if (key == "windows_lib_dirs") append_dirs(parse_toml_str_list(raw_val));
            else if (key == "windows_libs") append_libs(parse_toml_str_list(raw_val));
            else if (key == "windows_dlls") append_dlls(parse_toml_str_list(raw_val));
#elif defined(__APPLE__)
            else if (key == "macos_lib_dirs") append_dirs(parse_toml_str_list(raw_val));
            else if (key == "macos_libs") append_libs(parse_toml_str_list(raw_val));
            else if (key == "macos_dlls") append_dlls(parse_toml_str_list(raw_val));
#else
            else if (key == "linux_lib_dirs") append_dirs(parse_toml_str_list(raw_val));
            else if (key == "linux_libs") append_libs(parse_toml_str_list(raw_val));
            else if (key == "linux_dlls") append_dlls(parse_toml_str_list(raw_val));
#endif
            continue;
        }
        if (key == "name" && !val.empty()) out.name = val;
        else if (key == "version" && !val.empty()) out.version = val;
        else if (key == "entry" && !val.empty()) out.entry = val;
        else if (key == "kind" && !val.empty()) out.kind = val;
        else if (key == "subsystem" && !val.empty()) out.subsystem = val;
        else if (key == "opt" && !val.empty()) out.opt = std::atoi(val.c_str());
        else if (key == "debug") out.debug = (val == "true" || val == "1");
        else if (key == "include_dirs") {
            auto vals = parse_toml_str_list(raw_val);
            out.include_dirs.insert(out.include_dirs.end(), vals.begin(), vals.end());
        } else if (key == "link_dirs") {
            auto vals = parse_toml_str_list(raw_val);
            out.link_dirs.insert(out.link_dirs.end(), vals.begin(), vals.end());
        }
        else if (key == "link_libs") out.link_libs = parse_toml_str_list(raw_val);
        else if (key == "flags") out.flags = parse_toml_str_list(raw_val);
    }
    return true;
}

static void stage_native_dlls(const ProjectManifest& pm, const fs::path& dest_dir) {
    if (pm.native_dlls.empty()) return;
    std::error_code ec;
    fs::create_directories(dest_dir, ec);
    auto copy_one = [&](const fs::path& src) {
        std::error_code cec;
        if (!fs::is_regular_file(src, cec)) return;
        fs::path dst = dest_dir / src.filename();
        bool need = !fs::exists(dst, cec);
        if (!need) {
            auto s_sz = fs::file_size(src, cec);
            auto d_sz = fs::file_size(dst, cec);
            auto s_tm = fs::last_write_time(src, cec);
            auto d_tm = fs::last_write_time(dst, cec);
            if (cec || s_sz != d_sz || s_tm > d_tm) need = true;
        }
        if (need) {
            fs::copy_file(src, dst, fs::copy_options::overwrite_existing, cec);
        }
    };
    for (const auto& item : pm.native_dlls) {
        fs::path sp(item);
        if (fs::is_directory(sp, ec)) {
            for (const auto& entry : fs::directory_iterator(sp, ec)) {
                std::string ext = entry.path().extension().string();
                if (ext == ".dll" || ext == ".DLL" || ext == ".so" || ext == ".dylib") {
                    copy_one(entry.path());
                }
            }
        } else if (fs::is_regular_file(sp, ec)) {
            copy_one(sp);
        } else {
            std::cerr << "warning: [native] runtime file not found: " << sp.string() << "\n";
        }
    }
}

static std::string get_self_exe_path(const char* argv0) {
#ifdef _WIN32
    char buf[4096];
    DWORD n = GetModuleFileNameA(nullptr, buf, static_cast<DWORD>(sizeof(buf)));
    if (n > 0 && n < sizeof(buf)) {
        return std::string(buf, n);
    }
#endif
    std::error_code ec;
    auto p = fs::absolute(argv0 ? argv0 : "", ec);
    return ec ? std::string(argv0 ? argv0 : "") : p.string();
}

static fs::path find_std_dir(const std::string& self_exe) {
    fs::path exe_dir = fs::path(self_exe).parent_path();
    fs::path cand1 = exe_dir / "std";
    if (fs::exists(cand1) && fs::is_directory(cand1)) return cand1;
    fs::path cand2 = exe_dir.parent_path() / "std";
    if (fs::exists(cand2) && fs::is_directory(cand2)) return cand2;
    fs::path cand3 = fs::current_path() / "std";
    if (fs::exists(cand3) && fs::is_directory(cand3)) return cand3;
    return {};
}

static void print_module_doc(const fs::path& mod_path, bool markdown) {
    if (markdown) {
        std::cout << "## `std/" << mod_path.stem().string() << "`\n\n```ruby\n";
    }
    std::ifstream in(mod_path);
    std::string line;
    bool in_extern = false;
    bool in_type = false;
    bool in_enum = false;
    bool in_class_or_struct = false;
    bool in_method_body = false;
    size_t member_indent = 0;
    bool printed_header = false;
    while (std::getline(in, line)) {
        std::string trimmed = trim_str(line);
        if (!printed_header && !trimmed.empty() && trimmed[0] == '#') {
            std::cout << trimmed << "\n";
            continue;
        }
        if (!trimmed.empty()) printed_header = true;

        if (trimmed == "extern" || trimmed.rfind("extern ", 0) == 0 || trimmed.rfind("extern\"", 0) == 0) {
            if (trimmed.find(" def ") == std::string::npos) {
                in_extern = true;
            }
            continue;
        }
        if (in_extern) {
            if (trimmed == "end") in_extern = false;
            continue;
        }

        size_t indent = 0;
        while (indent < line.size() && (line[indent] == ' ' || line[indent] == '\t')) indent++;
        bool is_top_level = !line.empty() && indent == 0;
        if (is_top_level) {
            if (trimmed == "end") {
                in_type = false;
                in_enum = false;
                in_class_or_struct = false;
                in_method_body = false;
                member_indent = 0;
                continue;
            }
            if (trimmed.rfind("class ", 0) == 0 || trimmed.rfind("enum ", 0) == 0 ||
                trimmed.rfind("struct ", 0) == 0 || trimmed.rfind("trait ", 0) == 0 ||
                trimmed.rfind("impl ", 0) == 0) {
                std::cout << "\n" << trimmed << "\n";
                in_type = true;
                in_enum = (trimmed.rfind("enum ", 0) == 0);
                in_class_or_struct = (trimmed.rfind("class ", 0) == 0 || trimmed.rfind("struct ", 0) == 0);
                in_method_body = false;
                member_indent = 0;
            } else if (trimmed.rfind("type ", 0) == 0) {
                if (trimmed.rfind("type _", 0) != 0) {
                    std::cout << trimmed << "\n";
                }
            } else if (trimmed.rfind("const ", 0) == 0) {
                if (trimmed.rfind("const _", 0) != 0) {
                    std::cout << trimmed << "\n";
                }
            } else if (trimmed.rfind("def ", 0) == 0) {
                if (trimmed.rfind("def _", 0) != 0) {
                    std::cout << trimmed << "\n";
                }
            }
        } else if (in_type && !trimmed.empty() && trimmed[0] != '#') {
            if (member_indent == 0) member_indent = indent;
            if (indent == member_indent) {
                if (trimmed == "end") {
                    in_method_body = false;
                    continue;
                }
                if (trimmed.rfind("def ", 0) == 0) {
                    in_method_body = true;
                    if (trimmed.rfind("def __", 0) == 0 || trimmed.rfind("def _", 0) != 0) {
                        std::cout << "  " << trimmed << "\n";
                    }
                } else if (in_enum) {
                    std::cout << "  " << trimmed << "\n";
                } else if (in_class_or_struct && !in_method_body) {
                    size_t colon = trimmed.find(':');
                    if (colon != std::string::npos && trimmed[0] != '_') {
                        std::cout << "  " << trimmed << "\n";
                    }
                }
            }
        }
    }
    if (markdown) {
        std::cout << "```\n\n";
    }
}

static int run_doc_command(const std::string& self_exe, int argc, char** argv) {
    fs::path std_dir = find_std_dir(self_exe);
    if (std_dir.empty()) {
        std::cerr << "error: could not locate NewPy std/ directory\n";
        return 1;
    }
    bool markdown = false;
    std::string mod_name;
    for (int k = 2; k < argc; ++k) {
        std::string a = argv[k];
        if (a == "--markdown" || a == "--md") markdown = true;
        else if (!a.empty() && a[0] != '-') mod_name = a;
    }

    if (mod_name.empty()) {
        std::vector<fs::path> mods;
        for (const auto& entry : fs::directory_iterator(std_dir)) {
            if (entry.is_regular_file() && entry.path().extension() == ".np") {
                mods.push_back(entry.path());
            }
        }
        std::sort(mods.begin(), mods.end());
        if (markdown) {
            std::cout << "# NewPy Standard Library Reference\n\n";
            for (const auto& m : mods) {
                print_module_doc(m, true);
            }
            return 0;
        }
        std::cout << "Available NewPy standard library modules (" << mods.size() << "):\n\n";
        for (const auto& m : mods) {
            std::string name = m.stem().string();
            std::string summary;
            std::ifstream in(m);
            std::string line;
            if (std::getline(in, line)) {
                std::string t = trim_str(line);
                if (!t.empty() && t[0] == '#') {
                    summary = trim_str(t.substr(1));
                }
            }
            std::cout << "  " << name;
            if (name.size() < 14) std::cout << std::string(14 - name.size(), ' ');
            else std::cout << "  ";
            std::cout << summary << "\n";
        }
        std::cout << "\nRun 'newpyc doc <module>' to view a module's public API (or '--markdown' for Markdown).\n";
        return 0;
    }

    if (mod_name.size() > 3 && mod_name.substr(mod_name.size() - 3) == ".np") {
        mod_name = mod_name.substr(0, mod_name.size() - 3);
    }
    fs::path mod_path = std_dir / (mod_name + ".np");
    if (!fs::exists(mod_path)) {
        std::cerr << "error: stdlib module '" << mod_name << "' not found in " << std_dir.string() << "\n";
        return 1;
    }

    print_module_doc(mod_path, markdown);
    return 0;
}

static std::string first_word(const std::string& s) {
    size_t i = 0;
    while (i < s.size() && (std::isalnum(static_cast<unsigned char>(s[i])) || s[i] == '_')) ++i;
    return s.substr(0, i);
}

static bool has_fat_arrow_outside_str(const std::string& s) {
    char quote = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (quote != 0) {
            if (c == '\\' && i + 1 < s.size()) {
                ++i;
            } else if (c == quote) {
                quote = 0;
            }
            continue;
        }
        if (c == '#') break;
        if (c == '"' || c == '\'') {
            quote = c;
            continue;
        }
        if (c == '=' && i + 1 < s.size() && s[i + 1] == '>') {
            return true;
        }
    }
    return false;
}

static bool line_opens_block(const std::string& trimmed) {
    if (trimmed.empty() || trimmed[0] == '#') return false;
    std::string w = first_word(trimmed);
    if (w == "case") {
        // Single-line match expression arm `case pat => value` does not open a multi-line block
        return !has_fat_arrow_outside_str(trimmed);
    }
    if (w == "if" || w == "elif" || w == "else" || w == "while" || w == "for" ||
        w == "class" || w == "struct" || w == "enum" || w == "match" ||
        w == "try" || w == "catch" || w == "with" || w == "trait" || w == "impl") {
        // Single-line ternary `x = a if b else c` doesn't start with `if`
        return true;
    }
    if (w == "def") return true;
    if (w == "export") {
        return trimmed.find(" def ") != std::string::npos;
    }
    if (w == "extern") {
        // Single-line `extern ... def ...` does not open a block; `extern` / `extern "lib"` does
        return trimmed.find(" def ") == std::string::npos;
    }
    // Multi-statement `fn(...) ...` (not single-line `=>`), including inside calls/collections
    if (!has_fat_arrow_outside_str(trimmed)) {
        char q = 0;
        for (size_t i = 0; i + 2 < trimmed.size(); ++i) {
            char c = trimmed[i];
            if (q != 0) {
                if (c == '\\' && i + 1 < trimmed.size()) ++i;
                else if (c == q) q = 0;
                continue;
            }
            if (c == '#') break;
            if (c == '"' || c == '\'') { q = c; continue; }
            if (trimmed[i] == 'f' && trimmed[i + 1] == 'n' && trimmed[i + 2] == '(') {
                bool word_start = (i == 0) || (!std::isalnum(static_cast<unsigned char>(trimmed[i - 1])) && trimmed[i - 1] != '_');
                if (word_start) return true;
            }
        }
    }
    // Match expression assigned or returned: `x = match ...` / `return match ...`
    if (trimmed.find("= match ") != std::string::npos || trimmed.rfind("return match ", 0) == 0) {
        return true;
    }
    return false;
}

namespace newpy {
std::string format_newpy_source(const std::string& src) {
    enum class FmtBlockKind { Normal, Match, MatchCase, Trait };
    std::istringstream in(src);
    std::ostringstream out;
    std::string line;
    std::vector<FmtBlockKind> block_stack;
    bool in_triple_dq = false;
    bool in_triple_sq = false;

    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();

        if (in_triple_dq || in_triple_sq) {
            out << line << "\n";
            if (in_triple_dq && line.find("\"\"\"") != std::string::npos) in_triple_dq = false;
            if (in_triple_sq && line.find("'''") != std::string::npos) in_triple_sq = false;
            continue;
        }

        std::string trimmed = trim_str(line);
        if (trimmed.empty()) {
            out << "\n";
            continue;
        }

        std::string w = first_word(trimmed);
        bool is_mid_clause = (w == "elif" || w == "else" || w == "catch");
        if (w == "end") {
            if (!block_stack.empty() && block_stack.back() == FmtBlockKind::MatchCase) {
                block_stack.pop_back();
            }
            if (!block_stack.empty()) {
                block_stack.pop_back();
            }
        } else if (w == "case") {
            if (!block_stack.empty() && block_stack.back() == FmtBlockKind::MatchCase) {
                block_stack.pop_back();
            }
        }

        int cur_indent = static_cast<int>(block_stack.size());
        if (is_mid_clause && cur_indent > 0) cur_indent--;

        for (int i = 0; i < cur_indent; ++i) out << "    ";
        out << trimmed << "\n";

        // Track triple-quoted multiline strings opened on this line
        size_t pos_dq = trimmed.find("\"\"\"");
        if (pos_dq != std::string::npos && trimmed.find("\"\"\"", pos_dq + 3) == std::string::npos) {
            in_triple_dq = true;
        }
        size_t pos_sq = trimmed.find("'''");
        if (pos_sq != std::string::npos && trimmed.find("'''", pos_sq + 3) == std::string::npos) {
            in_triple_sq = true;
        }

        if (!is_mid_clause && line_opens_block(trimmed)) {
            if (w == "def" && !block_stack.empty() && block_stack.back() == FmtBlockKind::Trait) {
                // Trait method declarations (`def foo(...) -> T`) have no body or `end`
            } else if (w == "trait") {
                block_stack.push_back(FmtBlockKind::Trait);
            } else if (w == "match" || trimmed.find("= match ") != std::string::npos ||
                       trimmed.rfind("return match ", 0) == 0) {
                block_stack.push_back(FmtBlockKind::Match);
            } else if (w == "case") {
                block_stack.push_back(FmtBlockKind::MatchCase);
            } else {
                block_stack.push_back(FmtBlockKind::Normal);
            }
        }
    }
    return out.str();
}

} // namespace newpy

static int run_fmt_command(int argc, char** argv) {
    bool check_only = false;
    std::vector<fs::path> targets;
    for (int k = 2; k < argc; ++k) {
        std::string a = argv[k];
        if (a == "--check") check_only = true;
        else if (!a.empty() && a[0] != '-') targets.emplace_back(a);
    }
    if (targets.empty()) {
        targets.push_back(fs::current_path());
    }

    std::vector<fs::path> files;
    for (const auto& t : targets) {
        if (fs::is_regular_file(t)) {
            files.push_back(t);
        } else if (fs::is_directory(t)) {
            for (const auto& entry : fs::recursive_directory_iterator(t)) {
                if (entry.is_regular_file() && entry.path().extension() == ".np") {
                    std::string p = entry.path().string();
                    if (p.find("build") != std::string::npos || p.find("target") != std::string::npos) continue;
                    files.push_back(entry.path());
                }
            }
        } else {
            std::cerr << "error: path not found: " << t.string() << "\n";
            return 1;
        }
    }

    int changed = 0;
    for (const auto& f : files) {
        std::ifstream in(f, std::ios::binary);
        if (!in) continue;
        std::string orig((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::string formatted = newpy::format_newpy_source(orig);
        // Normalize CRLF for comparison
        std::string orig_lf;
        orig_lf.reserve(orig.size());
        for (char c : orig) if (c != '\r') orig_lf.push_back(c);
        if (orig_lf != formatted) {
            changed++;
            if (check_only) {
                std::cout << "Needs formatting: " << f.string() << "\n";
            } else {
                std::ofstream out(f, std::ios::binary);
                out << formatted;
                std::cout << "Formatted: " << f.string() << "\n";
            }
        }
    }
    if (check_only && changed > 0) {
        std::cerr << changed << " file(s) need formatting.\n";
        return 1;
    }
    if (!check_only && changed == 0) {
        std::cout << "All " << files.size() << " file(s) already formatted.\n";
    }
    return 0;
}

static bool is_repl_bare_expr(const std::string& trimmed) {
    if (trimmed.empty() || trimmed[0] == '#') return false;
    std::string w = first_word(trimmed);
    if (w == "def" || w == "class" || w == "struct" || w == "enum" || w == "trait" ||
        w == "impl" || w == "import" || w == "from" || w == "if" || w == "elif" ||
        w == "else" || w == "while" || w == "for" || w == "match" || w == "case" ||
        w == "try" || w == "catch" || w == "with" || w == "return" || w == "raise" ||
        w == "defer" || w == "pass" || w == "break" || w == "continue" || w == "assert" ||
        w == "print" || w == "global" || w == "const" || w == "type" || w == "extern" ||
        w == "export" || w == "end") {
        return false;
    }
    char quote = 0;
    int paren = 0, brack = 0, brace = 0;
    for (size_t i = 0; i < trimmed.size(); ++i) {
        char c = trimmed[i];
        if (quote != 0) {
            if (c == '\\' && i + 1 < trimmed.size()) ++i;
            else if (c == quote) quote = 0;
            continue;
        }
        if (c == '#') break;
        if (c == '"' || c == '\'') { quote = c; continue; }
        if (c == '(') { paren++; continue; }
        if (c == ')') { if (paren > 0) paren--; continue; }
        if (c == '[') { brack++; continue; }
        if (c == ']') { if (brack > 0) brack--; continue; }
        if (c == '{') { brace++; continue; }
        if (c == '}') { if (brace > 0) brace--; continue; }
        if (paren == 0 && brack == 0 && brace == 0) {
            if (c == ';') return false;
            if (c == '=') {
                char prev = (i > 0) ? trimmed[i - 1] : '\0';
                char next = (i + 1 < trimmed.size()) ? trimmed[i + 1] : '\0';
                if (next == '=' || next == '>') { ++i; continue; }
                if (prev == '!' || prev == '<' || prev == '>') continue;
                return false; // top-level assignment or augmented assignment
            }
        }
    }
    return true;
}

static bool repl_check_source_ok(const fs::path& src_path) {
    try {
        newpy::ModuleGraph graph = newpy::load_module_graph(src_path, {});
        newpy::TypeChecker checker;
        (void)checker.check(graph);
        return true;
    } catch (...) {
        return false;
    }
}

static int run_repl_command(const std::string& self_exe) {
    std::cout << "NewPy REPL (type ':help' for commands, ':quit' to exit)\n";
    std::vector<std::string> history_stmts;
    std::error_code ec;
    fs::path tmp_dir = fs::temp_directory_path(ec) / "newpy_repl";
    fs::create_directories(tmp_dir, ec);
    fs::path repl_src = tmp_dir / "session.np";
#ifdef _WIN32
    fs::path repl_exe = tmp_dir / "session.exe";
#else
    fs::path repl_exe = tmp_dir / "session";
#endif

    std::string pending;
    int depth = 0;
    bool in_trait = false;
    std::string line;
    while (true) {
        std::cout << (depth > 0 ? "... " : ">>> ") << std::flush;
        if (!std::getline(std::cin, line)) break;
        std::string trimmed = trim_str(line);
        if (depth == 0) {
            if (trimmed.empty()) continue;
            if (trimmed == ":quit" || trimmed == ":q" || trimmed == "exit") break;
            if (trimmed == ":reset") {
                history_stmts.clear();
                std::cout << "(session cleared)\n";
                continue;
            }
            if (trimmed == ":help") {
                std::cout << "Commands:\n  :help   Show this help\n  :reset  Clear session definitions\n  :quit   Exit REPL\n";
                continue;
            }
        }

        std::string w = first_word(trimmed);
        if (w == "end" && depth > 0) {
            depth--;
            if (depth == 0) in_trait = false;
        } else if (w == "trait") {
            in_trait = true;
            depth++;
        } else if (line_opens_block(trimmed) && w != "elif" && w != "else" && w != "catch" && w != "case") {
            if (!(in_trait && w == "def")) {
                depth++;
            }
        }

        pending += line + "\n";
        if (depth > 0) continue;

        std::string snippet = pending;
        pending.clear();
        std::string trimmed_snippet = trim_str(snippet);

        // Build full session source: prior defs/assignments + current snippet
        std::ostringstream history_buf;
        for (const auto& h : history_stmts) history_buf << h;

        bool auto_printed = false;
        if (snippet.find('\n') == snippet.size() - 1 && is_repl_bare_expr(trimmed_snippet)) {
            std::string wrapped = history_buf.str() + "print(" + trimmed_snippet + ")\n";
            {
                std::ofstream out(repl_src, std::ios::binary);
                out << wrapped;
            }
            if (repl_check_source_ok(repl_src)) {
                auto_printed = true;
            }
        }

        if (!auto_printed) {
            std::ofstream out(repl_src, std::ios::binary);
            out << history_buf.str() << snippet;
        }

        int rc = newpy::run_executable(
            fs::path(self_exe),
            {repl_src.string(), "-O0", "-o", repl_exe.string(), "--run"});
        if (rc == 0 && !auto_printed) {
            // Persist declarations & assignments (skip bare print(...) calls so they don't replay)
            std::string sw = first_word(trimmed_snippet);
            if (sw == "def" || sw == "class" || sw == "struct" || sw == "enum" ||
                sw == "trait" || sw == "impl" || sw == "const" || sw == "type" ||
                sw == "import" || sw == "from" ||
                (snippet.find('=') != std::string::npos && sw != "print")) {
                history_stmts.push_back(snippet);
            }
        }
    }
    return 0;
}

static int run_doctor_command(const std::string& self_exe) {
    std::cout << "NewPy Toolchain Doctor (newpyc 0.48.32)\n";
    int missing = 0;
    std::error_code ec;

    std::cout << "  [OK]      newpyc: " << self_exe << "\n";

    fs::path std_dir = find_std_dir(self_exe);
    if (!std_dir.empty() && fs::exists(std_dir, ec)) {
        int mod_count = 0;
        for (const auto& entry : fs::directory_iterator(std_dir, ec)) {
            if (entry.is_regular_file(ec) && entry.path().extension() == ".np") mod_count++;
        }
        std::cout << "  [OK]      std/:   " << std_dir.string() << " (" << mod_count << " modules)\n";
    } else {
        std::cout << "  [MISSING] std/:   standard library directory not found next to newpyc\n";
        missing++;
    }

    try {
        newpy::ToolchainPaths tc = newpy::discover_toolchain(false);
        if (tc.use_portable_mingw) {
            std::cout << "  [OK]      mode:   portable MinGW-UCRT (" << tc.portable_root.string() << ")\n";
            std::cout << "  [OK]      backend:" << (tc.use_llc ? (" " + tc.llc_exe.string()) : (" " + tc.clang_exe.string())) << "\n";
            std::cout << "  [OK]      linker: " << tc.lld_exe.string() << "\n";
            std::cout << "  [OK]      rtlib:  " << tc.runtime_lib.string() << "\n";
            std::cout << "  [OK]      syslib: " << tc.mingw_lib_dir.string() << "\n";
        } else {
        if (!tc.clang_exe.empty() && fs::exists(tc.clang_exe, ec)) {
            std::cout << "  [OK]      clang:  " << tc.clang_exe.string() << "\n";
        } else {
            std::cout << "  [MISSING] clang:  not found in PATH\n";
            missing++;
        }
        if (!tc.runtime_lib.empty() && fs::exists(tc.runtime_lib, ec)) {
            std::cout << "  [OK]      rtlib:  " << tc.runtime_lib.string() << "\n";
        } else {
            std::cout << "  [MISSING] rtlib:  newpy_rt library not found\n";
            missing++;
        }
#ifdef _WIN32
        if (!tc.msvc_link_exe.empty() && fs::exists(tc.msvc_link_exe, ec)) {
            std::cout << "  [OK]      link:   " << tc.msvc_link_exe.string() << "\n";
        } else {
            std::cout << "  [MISSING] link:   MSVC link.exe not found\n";
            missing++;
        }
        if (!tc.msvc_lib_dir.empty() && fs::exists(tc.msvc_lib_dir, ec)) {
            std::cout << "  [OK]      msvc:   " << tc.msvc_lib_dir.string() << "\n";
        } else {
            std::cout << "  [MISSING] msvc:   MSVC lib directory not found\n";
            missing++;
        }
        if (!tc.ucrt_lib_dir.empty() && fs::exists(tc.ucrt_lib_dir, ec)) {
            std::cout << "  [OK]      ucrt:   " << tc.ucrt_lib_dir.string() << "\n";
        } else {
            std::cout << "  [MISSING] ucrt:   Windows UCRT lib directory not found\n";
            missing++;
        }
        if (!tc.um_lib_dir.empty() && fs::exists(tc.um_lib_dir, ec)) {
            std::cout << "  [OK]      winsdk: " << tc.um_lib_dir.string() << "\n";
        } else {
            std::cout << "  [MISSING] winsdk: Windows SDK um lib directory not found\n";
            missing++;
        }
#endif
        }
    } catch (const std::exception& e) {
        std::cout << "  [MISSING] toolchain: " << e.what() << "\n";
        missing++;
    }

    if (missing == 0) {
        std::cout << "\nAll checks passed — ready to compile native NewPy executables.\n";
        return 0;
    }
    std::cout << "\n" << missing << " issue(s) found. Ensure LLVM/clang is in PATH"
#ifdef _WIN32
              << ", Visual Studio C++ Build Tools (vcvars64.bat) are installed,"
#endif
              << " and rebuild with 'cmake --build build'.\n";
    return 1;
}

static int run_check_command(const std::string& self_exe, int argc, char** argv) {
    fs::path target = fs::current_path();
    bool target_given = false;
    std::vector<std::string> extra_flags;
    for (int k = 2; k < argc; ++k) {
        std::string a = argv[k];
        if (a == "--warn" || a == "--deny-warnings" || a == "--json") {
            extra_flags.push_back(a);
        } else if (a == "-I" && k + 1 < argc) {
            extra_flags.push_back(a);
            extra_flags.push_back(argv[++k]);
        } else if (!a.empty() && a[0] != '-' && !target_given) {
            target = fs::path(a);
            target_given = true;
        }
    }

    std::error_code ec;
    if (!fs::exists(target, ec)) {
        std::cerr << "error: path not found: " << target.string() << "\n";
        return 1;
    }
    if (fs::is_regular_file(target, ec)) {
        std::vector<std::string> args = {target.string(), "--check"};
        for (const auto& f : extra_flags) args.push_back(f);
        return newpy::run_executable(fs::path(self_exe), args) == 0 ? 0 : 1;
    }

    // Directory / project check
    fs::path root = fs::absolute(target, ec);
    std::vector<std::pair<fs::path, std::vector<std::string>>> jobs;
    fs::path manifest_path = root / "newpy.toml";
    if (fs::exists(manifest_path, ec)) {
        ProjectManifest m;
        if (!load_project_manifest(manifest_path, m)) {
            std::cerr << "error: failed to parse " << manifest_path.string() << "\n";
            return 1;
        }
        std::vector<std::string> inc_args;
        for (const auto& inc : m.include_dirs) {
            inc_args.push_back("-I");
            inc_args.push_back((root / inc).string());
        }
        fs::path src_dir = root / "src";
        if (fs::exists(src_dir, ec)) {
            inc_args.push_back("-I");
            inc_args.push_back(src_dir.string());
        }
        fs::path entry_p = root / m.entry;
        if (fs::exists(entry_p, ec)) {
            jobs.emplace_back(entry_p, inc_args);
        }
        fs::path tests_dir = root / "tests";
        if (fs::exists(tests_dir, ec) && fs::is_directory(tests_dir, ec)) {
            std::vector<fs::path> tfiles;
            for (const auto& entry : fs::directory_iterator(tests_dir, ec)) {
                if (entry.is_regular_file(ec) && entry.path().extension() == ".np") {
                    std::string fn = entry.path().filename().string();
                    if (fn.size() > 8 && fn.substr(fn.size() - 8) == "_test.np") {
                        tfiles.push_back(entry.path());
                    }
                }
            }
            std::sort(tfiles.begin(), tfiles.end());
            for (const auto& tf : tfiles) jobs.emplace_back(tf, inc_args);
        }
    } else {
        std::vector<fs::path> all_np;
        for (const auto& entry : fs::recursive_directory_iterator(root, ec)) {
            if (entry.is_regular_file(ec) && entry.path().extension() == ".np") {
                std::string p = entry.path().string();
                if (p.find("build") != std::string::npos || p.find("target") != std::string::npos) continue;
                all_np.push_back(entry.path());
            }
        }
        std::sort(all_np.begin(), all_np.end());
        for (const auto& f : all_np) jobs.emplace_back(f, std::vector<std::string>{});
    }

    if (jobs.empty()) {
        std::cout << "No .np files found to check in " << root.string() << "\n";
        return 0;
    }

    int passed = 0, failed = 0;
    for (const auto& job : jobs) {
        std::vector<std::string> args = {job.first.string(), "--check"};
        for (const auto& ia : job.second) args.push_back(ia);
        for (const auto& f : extra_flags) args.push_back(f);
        int rc = newpy::run_executable(fs::path(self_exe), args);
        std::string rel = fs::relative(job.first, root, ec).generic_string();
        if (rel.empty()) rel = job.first.filename().string();
        if (rc == 0) {
            std::cout << "  [OK]   " << rel << "\n";
            passed++;
        } else {
            std::cout << "  [FAIL] " << rel << "\n";
            failed++;
        }
    }
    std::cout << "Checked " << (passed + failed) << " file(s): " << passed << " passed, " << failed << " failed.\n";
    return failed == 0 ? 0 : 1;
}

static std::unordered_map<std::string, fs::file_time_type> snapshot_np_mtimes(const fs::path& watch_dir) {
    std::unordered_map<std::string, fs::file_time_type> snap;
    std::error_code ec;
    if (!fs::exists(watch_dir, ec)) return snap;
    for (const auto& entry : fs::directory_iterator(watch_dir, ec)) {
        if (entry.is_regular_file(ec) && entry.path().extension() == ".np") {
            auto wt = entry.last_write_time(ec);
            if (!ec) snap[entry.path().string()] = wt;
        }
    }
    return snap;
}

static int run_watch_file(const std::string& self_exe, const fs::path& file_path,
                          const std::vector<std::string>& passthrough_args, bool once_only) {
    std::error_code ec;
    fs::path abs_file = fs::absolute(file_path, ec);
    fs::path watch_dir = abs_file.has_parent_path() ? abs_file.parent_path() : fs::current_path();
    auto snap = snapshot_np_mtimes(watch_dir);

    auto run_once = [&]() -> int {
        std::cout << "[watch] running " << file_path.string() << "...\n" << std::flush;
        std::vector<std::string> args = {abs_file.string(), "-O0", "--run"};
        for (const auto& a : passthrough_args) args.push_back(a);
        return newpy::run_executable(fs::path(self_exe), args);
    };

    int last_rc = run_once();
    if (once_only) return last_rc == 0 ? 0 : 1;

    std::cout << "[watch] watching " << watch_dir.string() << " for .np changes (Ctrl+C to stop)...\n" << std::flush;
    while (true) {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        auto cur = snapshot_np_mtimes(watch_dir);
        if (cur != snap) {
            snap = std::move(cur);
            std::cout << "\n[watch] change detected — re-running...\n" << std::flush;
            (void)run_once();
        }
    }
    return 0;
}

static int run_subcommand(const std::string& self_exe, const std::string& cmd, int argc, char** argv) {
    if (cmd == "doc") {
        return run_doc_command(self_exe, argc, argv);
    }
    if (cmd == "doctor") {
        return run_doctor_command(self_exe);
    }
    if (cmd == "check") {
        return run_check_command(self_exe, argc, argv);
    }
    if (cmd == "fmt") {
        return run_fmt_command(argc, argv);
    }
    if (cmd == "repl") {
        return run_repl_command(self_exe);
    }
    if (cmd == "lsp") {
        return newpy::run_lsp_server(self_exe);
    }
    if (cmd == "dap") {
        return newpy::run_dap_server(self_exe);
    }

    if (cmd == "init" || cmd == "new") {
        fs::path root = fs::current_path();
        bool force = false;
        std::string kind = "cli";
        bool got_dir = false;
        for (int k = 2; k < argc; ++k) {
            std::string a = argv[k];
            if (a == "--force" || a == "-f") force = true;
            else if (a == "--gui") kind = "gui";
            else if (a == "--lib") kind = "lib";
            else if (a == "--cli") kind = "cli";
            else if (!a.empty() && a[0] != '-') {
                root = fs::path(a);
                got_dir = true;
            }
        }
        if (cmd == "new" && !got_dir) {
            std::cerr << "error: usage: newpyc new <name> [--cli | --gui | --lib] [--force]\n";
            return 1;
        }
        if (cmd == "new" && !force && fs::exists(root / "newpy.toml")) {
            std::cerr << "error: '" << (root / "newpy.toml").string() << "' already exists (use --force to overwrite)\n";
            return 1;
        }
        std::string proj_name = root.filename().string();
        if (proj_name.empty()) proj_name = "newpy_app";
        fs::create_directories(root / "src");
        fs::create_directories(root / "tests");

        auto write_if_missing = [&](const fs::path& p, const std::string& content) {
            if (!force && fs::exists(p)) {
                std::cout << "Skipped existing " << p.filename().string() << " (use --force to overwrite)\n";
                return;
            }
            std::ofstream f(p);
            f << content;
        };

        std::string entry_file = (kind == "lib") ? "src/lib.np" : "src/main.np";
        std::string toml =
            "[package]\n"
            "name = \"" + proj_name + "\"\n"
            "version = \"0.1.0\"\n"
            "entry = \"" + entry_file + "\"\n"
            "kind = \"" + kind + "\"\n";
        if (kind == "gui") toml += "subsystem = \"windows\"\n";
        toml += "opt = 2\n";
        write_if_missing(root / "newpy.toml", toml);
        write_if_missing(root / ".gitignore", "target/\n.newpy/\n*.obj\n*.ll\n*.pdb\n*.ilk\n");

        if (kind == "gui") {
            write_if_missing(root / "src" / "main.np",
                "# " + proj_name + " Win32 GUI entry point\n"
                "import gui\n\n"
                "def main() -> void\n"
                "    win = gui.Window(\"" + proj_name + "\", 420, 220)\n"
                "    win.center_on_screen()\n"
                "    clicks = [0]\n"
                "    lbl = win.label(\"Welcome to " + proj_name + "\", 0, 0, 320, 28)\n"
                "    on_click = fn() -> void\n"
                "        clicks[0] = clicks[0] + 1\n"
                "        lbl.set_text(f\"Clicked {clicks[0]} times\")\n"
                "    end\n"
                "    btn = win.button_fn(\"Click Me\", 0, 0, 120, 34, on_click)\n"
                "    box = gui.VBox(padding=20, gap=12, justify=\"center\")\n"
                "    box.add(lbl.hwnd(), height=28)\n"
                "    box.add(btn.hwnd(), width=140, height=34, align=\"start\")\n"
                "    win.set_vbox(box)\n"
                "    win.run()\n"
                "end\n");
        } else if (kind == "lib") {
            write_if_missing(root / "src" / "lib.np",
                "# " + proj_name + " shared library entry point\n\n"
                "export def add(a: int, b: int) -> int\n"
                "    return a + b\n"
                "end\n");
        } else {
            write_if_missing(root / "src" / "main.np",
                "# " + proj_name + " entry point\n\n"
                "def greet(who: str) -> str\n"
                "    return f\"Hello from {who}!\"\n"
                "end\n\n"
                "print(greet(\"" + proj_name + "\"))\n");
        }

        write_if_missing(root / "tests" / "basic_test.np",
            "# Basic unit test\n"
            "assert(2 + 2 == 4)\n"
            "print(\"basic_test ok\")\n");

        std::cout << (cmd == "new" ? "Created" : "Initialized") << " NewPy " << kind
                  << " project '" << proj_name << "' in " << root.string() << "\n";
        return 0;
    }

    // Convenience: `newpyc run [--watch] <file.np> [-- args...]` works even without newpy.toml
    if (cmd == "run" && argc >= 3) {
        bool watch_mode = false;
        bool watch_once = false;
        std::string np_file;
        std::vector<std::string> extra;
        bool after_dd = false;
        for (int k = 2; k < argc; ++k) {
            std::string a = argv[k];
            if (!after_dd && a == "--") {
                after_dd = true;
                extra.push_back(a);
            } else if (!after_dd && (a == "--watch" || a == "-w")) {
                watch_mode = true;
            } else if (!after_dd && a == "--once") {
                watch_once = true;
            } else if (!after_dd && np_file.empty() && a.size() > 3 && a.substr(a.size() - 3) == ".np") {
                np_file = a;
            } else {
                extra.push_back(a);
            }
        }
        if (!np_file.empty()) {
            if (watch_mode) {
                return run_watch_file(self_exe, fs::path(np_file), extra, watch_once);
            }
            std::vector<std::string> run_cmd_args = {np_file, "--run"};
            for (const auto& a : extra) run_cmd_args.push_back(a);
            int rc = newpy::run_executable(fs::path(self_exe), run_cmd_args);
            return rc == 0 ? 0 : 1;
        }
    }

    int sub_arg_start = 2;
    if ((cmd == "build" || cmd == "run" || cmd == "clean" || cmd == "test" || cmd == "deps" || cmd == "install") && argc >= 3) {
        std::string cand = argv[2];
        if (!cand.empty() && cand[0] != '-' && cand != "--") {
            std::error_code ec;
            fs::path dir_path = fs::absolute(cand, ec);
            if (!ec && fs::exists(dir_path, ec) && fs::is_directory(dir_path, ec)) {
                fs::current_path(dir_path, ec);
                if (ec) {
                    std::cerr << "error: failed to enter directory '" << cand << "': " << ec.message() << "\n";
                    return 1;
                }
                sub_arg_start = 3;
            }
        }
    }

    fs::path manifest_path = fs::current_path() / "newpy.toml";
    if (!fs::exists(manifest_path)) {
        std::cerr << "error: 'newpy.toml' not found in " << fs::current_path().string() << " (run 'newpyc init' first)\n";
        return 1;
    }

    if (cmd == "clean") {
        bool clean_all = false;
        for (int k = sub_arg_start; k < argc; ++k) {
            if (std::string(argv[k]) == "--all") clean_all = true;
        }
        bool removed_any = false;
        fs::path target_dir = fs::current_path() / "target";
        if (fs::exists(target_dir)) {
            std::error_code ec;
            fs::remove_all(target_dir, ec);
            if (ec) {
                std::cerr << "error: failed to remove target/: " << ec.message() << "\n";
                return 1;
            }
            std::cout << "Removed " << target_dir.string() << "\n";
            removed_any = true;
        }
        if (clean_all) {
            fs::path cache_dir = fs::current_path() / ".newpy";
            if (fs::exists(cache_dir)) {
                std::error_code ec;
                fs::remove_all(cache_dir, ec);
                if (ec) {
                    std::cerr << "error: failed to remove .newpy/: " << ec.message() << "\n";
                    return 1;
                }
                std::cout << "Removed " << cache_dir.string() << "\n";
                removed_any = true;
            }
        }
        if (!removed_any) {
            std::cout << "Nothing to clean.\n";
        }
        return 0;
    }

    auto is_valid_dep_name = [](const std::string& name) -> bool {
        if (name.empty() || name == "." || name == "..") return false;
        for (char c : name) {
            bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                      (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
            if (!ok) return false;
        }
        return true;
    };

    auto fetch_git_dep = [&](const std::string& name, const std::string& url, const std::string& tag) -> bool {
        if (!is_valid_dep_name(name)) {
            std::cerr << "error: invalid dependency name '" << name << "'\n";
            return false;
        }
        if (url.empty() || url[0] == '-') {
            std::cerr << "error: invalid git URL '" << url << "'\n";
            return false;
        }
        if (!tag.empty() && tag[0] == '-') {
            std::cerr << "error: invalid git tag/ref '" << tag << "'\n";
            return false;
        }
        fs::path deps_root = fs::current_path() / ".newpy" / "deps";
        std::error_code ec;
        fs::create_directories(deps_root, ec);
        fs::path dest = deps_root / name;
        if (fs::exists(dest, ec)) {
            std::vector<std::string> gargs = {"-C", dest.string(), "fetch", "--depth", "1", "origin"};
            if (!tag.empty()) gargs.push_back(tag);
            int frc = newpy::run_executable(fs::path("git"), gargs);
            if (frc != 0) {
                std::cerr << "error: git fetch failed for '" << name << "' (" << url << ")\n";
                return false;
            }
            int crc = newpy::run_executable(fs::path("git"), {"-C", dest.string(), "checkout", "--force", "FETCH_HEAD"});
            if (crc != 0) {
                std::cerr << "error: git checkout failed for '" << name << "' (" << (tag.empty() ? "HEAD" : tag) << ")\n";
                return false;
            }
            std::cout << "Updated git dependency '" << name << "' at " << dest.string() << "\n";
            return true;
        }
        std::vector<std::string> gargs = {"clone", "--depth", "1"};
        if (!tag.empty()) {
            gargs.push_back("--branch");
            gargs.push_back(tag);
        }
        gargs.push_back("--");
        gargs.push_back(url);
        gargs.push_back(dest.string());
        int grc = newpy::run_executable(fs::path("git"), gargs);
        if (grc != 0) {
            std::cerr << "error: git clone failed for '" << name << "' (" << url << ")\n";
            return false;
        }
        return true;
    };

    if (cmd == "add" || cmd == "remove") {
        std::string dep_name;
        std::string dep_path;
        std::string dep_git;
        std::string dep_tag;
        bool no_fetch = false;
        for (int k = 2; k < argc; ++k) {
            std::string a = argv[k];
            if (a == "--path" && k + 1 < argc) {
                dep_path = argv[++k];
            } else if (a == "--git" && k + 1 < argc) {
                dep_git = argv[++k];
            } else if (a == "--tag" && k + 1 < argc) {
                dep_tag = argv[++k];
            } else if (a == "--no-fetch") {
                no_fetch = true;
            } else if (!a.empty() && a[0] != '-') {
                if (dep_name.empty()) dep_name = a;
                else if (dep_path.empty() && dep_git.empty()) dep_path = a;
            }
        }
        if (dep_name.empty() || (cmd == "add" && dep_path.empty() && dep_git.empty())) {
            std::cerr << (cmd == "add"
                ? "error: usage: newpyc add <name> --path <dir> | --git <url> [--tag <ref>]\n"
                : "error: usage: newpyc remove <name>\n");
            return 1;
        }
        if (!is_valid_dep_name(dep_name)) {
            std::cerr << "error: invalid dependency name '" << dep_name << "' (use letters, digits, '.', '_', '-')\n";
            return 1;
        }
        auto has_bad_toml_chars = [](const std::string& s) {
            return s.find('"') != std::string::npos || s.find('\n') != std::string::npos || s.find('\r') != std::string::npos;
        };
        if (cmd == "add" && (has_bad_toml_chars(dep_path) || has_bad_toml_chars(dep_git) || has_bad_toml_chars(dep_tag))) {
            std::cerr << "error: dependency path/url/tag must not contain quotes or newlines\n";
            return 1;
        }
        if (cmd == "add" && !dep_git.empty() && dep_git[0] == '-') {
            std::cerr << "error: invalid git URL '" << dep_git << "'\n";
            return 1;
        }
        if (cmd == "add" && !dep_tag.empty() && dep_tag[0] == '-') {
            std::cerr << "error: invalid git tag/ref '" << dep_tag << "'\n";
            return 1;
        }
        std::ifstream in(manifest_path);
        std::vector<std::string> lines;
        std::string ln;
        while (std::getline(in, ln)) lines.push_back(ln);
        in.close();

        bool in_deps = false;
        int deps_header_idx = -1;
        int deps_insert_idx = -1;
        int existing_idx = -1;
        for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
            std::string t = trim_str(lines[static_cast<size_t>(i)]);
            if (!t.empty() && t.front() == '[' && t.back() == ']') {
                if (in_deps && deps_insert_idx < 0) deps_insert_idx = i;
                std::string sec = trim_str(t.substr(1, t.size() - 2));
                in_deps = (sec == "dependencies");
                if (in_deps) deps_header_idx = i;
                continue;
            }
            if (in_deps) {
                auto eq = t.find('=');
                if (eq != std::string::npos) {
                    std::string k = trim_str(t.substr(0, eq));
                    if (k == dep_name) existing_idx = i;
                }
            }
        }
        if (cmd == "remove") {
            if (existing_idx < 0) {
                std::cerr << "error: dependency '" << dep_name << "' not found in newpy.toml\n";
                return 1;
            }
            lines.erase(lines.begin() + existing_idx);
            std::ofstream out(manifest_path);
            for (const auto& l : lines) out << l << "\n";
            std::cout << "Removed dependency '" << dep_name << "' from newpy.toml\n";
            return 0;
        }
        std::string entry_line;
        std::string target_desc;
        if (!dep_git.empty()) {
            entry_line = dep_name + " = { git = \"" + dep_git + "\"";
            if (!dep_tag.empty()) entry_line += ", tag = \"" + dep_tag + "\"";
            entry_line += " }";
            target_desc = dep_git + (dep_tag.empty() ? "" : ("@" + dep_tag));
        } else {
            std::string norm_path = dep_path;
            for (char& ch : norm_path) if (ch == '\\') ch = '/';
            entry_line = dep_name + " = { path = \"" + norm_path + "\" }";
            target_desc = norm_path;
        }
        if (existing_idx >= 0) {
            lines[static_cast<size_t>(existing_idx)] = entry_line;
        } else if (deps_header_idx >= 0) {
            int pos = (deps_insert_idx >= 0) ? deps_insert_idx : static_cast<int>(lines.size());
            lines.insert(lines.begin() + pos, entry_line);
        } else {
            if (!lines.empty() && !lines.back().empty()) lines.push_back("");
            lines.push_back("[dependencies]");
            lines.push_back(entry_line);
        }
        std::ofstream out(manifest_path);
        for (const auto& l : lines) out << l << "\n";
        std::cout << (existing_idx >= 0 ? "Updated" : "Added") << " dependency '" << dep_name
                  << "' -> " << target_desc << "\n";
        if (!dep_git.empty() && !no_fetch) {
            if (!fetch_git_dep(dep_name, dep_git, dep_tag)) return 1;
        }
        return 0;
    }

    ProjectManifest pm;
    load_project_manifest(manifest_path, pm);

    if (cmd == "deps") {
        bool do_fetch = false;
        for (int k = sub_arg_start; k < argc; ++k) {
            if (std::string(argv[k]) == "--fetch") do_fetch = true;
        }
        bool fetch_failed = false;
        std::cout << pm.name << " v" << pm.version << " (" << pm.kind << ", entry=" << pm.entry << ")\n";
        if (pm.dependencies.empty()) {
            std::cout << "  Dependencies: (none)\n";
        } else {
            std::cout << "  Dependencies:\n";
            for (const auto& d : pm.dependencies) {
                std::error_code ec;
                if (!d.git_url.empty()) {
                    fs::path dp = fs::current_path() / ".newpy" / "deps" / d.name;
                    if (do_fetch) {
                        if (!fetch_git_dep(d.name, d.git_url, d.git_tag)) {
                            fetch_failed = true;
                        }
                    }
                    bool ok = fs::exists(dp, ec);
                    std::cout << "    " << (ok ? "[OK]     " : "[UNFETCHED]") << " " << d.name
                              << " -> git:" << d.git_url << (d.git_tag.empty() ? "" : ("@" + d.git_tag)) << "\n";
                } else {
                    fs::path dp(d.path);
                    if (dp.is_relative()) dp = fs::current_path() / dp;
                    bool ok = fs::exists(dp, ec);
                    std::cout << "    " << (ok ? "[OK]     " : "[MISSING]") << " " << d.name << " -> " << d.path << "\n";
                }
            }
        }
        if (!pm.include_dirs.empty()) {
            std::cout << "  Include dirs:\n";
            for (const auto& inc : pm.include_dirs) std::cout << "    -I " << inc << "\n";
        }
        if (!pm.link_libs.empty()) {
            std::cout << "  Link libs:\n";
            for (const auto& lib : pm.link_libs) std::cout << "    -l " << lib << "\n";
        }
        if (!pm.link_dirs.empty()) {
            std::cout << "  Link dirs:\n";
            for (const auto& ld : pm.link_dirs) std::cout << "    -L " << ld << "\n";
        }
        if (!pm.native_dlls.empty()) {
            std::cout << "  Native runtime files:\n";
            for (const auto& nd : pm.native_dlls) std::cout << "    stage " << nd << "\n";
        }
        return fetch_failed ? 1 : 0;
    }

    if (cmd == "install") {
        fs::path bin_dir;
        bool force = false;
        for (int k = sub_arg_start; k < argc; ++k) {
            std::string a = argv[k];
            if (a == "--force" || a == "-f") force = true;
            else if (a == "--dir" && k + 1 < argc) bin_dir = fs::path(argv[++k]);
        }
        if (bin_dir.empty()) {
#ifdef _WIN32
            const char* local_app = std::getenv("LOCALAPPDATA");
            bin_dir = local_app ? (fs::path(local_app) / "newpy" / "bin") : (fs::current_path() / "bin");
#else
            const char* home = std::getenv("HOME");
            bin_dir = home ? (fs::path(home) / ".local" / "bin") : (fs::current_path() / "bin");
#endif
        }
        std::vector<std::string> bargs = {"build", "--release"};
        if (force) bargs.push_back("--force");
        int rc = newpy::run_executable(fs::path(self_exe), bargs);
        if (rc != 0) return 1;
        fs::path target_dir = fs::current_path() / "target";
#ifdef _WIN32
        std::string ext = (pm.kind == "lib") ? ".dll" : ".exe";
#else
        std::string ext = (pm.kind == "lib") ? ".so" : "";
#endif
        fs::path src_bin = target_dir / (pm.name + ext);
        if (!fs::exists(src_bin)) {
            std::cerr << "error: built binary not found at " << src_bin.string() << "\n";
            return 1;
        }
        std::error_code ec;
        fs::create_directories(bin_dir, ec);
        fs::path dst_bin = bin_dir / src_bin.filename();
        fs::copy_file(src_bin, dst_bin, fs::copy_options::overwrite_existing, ec);
        if (ec) {
            std::cerr << "error: failed to install to " << dst_bin.string() << ": " << ec.message() << "\n";
            return 1;
        }
        for (const auto& entry : fs::directory_iterator(target_dir, ec)) {
            if (entry.is_regular_file(ec) && entry.path().extension() == ".dll" && entry.path() != src_bin) {
                fs::copy_file(entry.path(), bin_dir / entry.path().filename(), fs::copy_options::overwrite_existing, ec);
            }
        }
        std::cout << "Installed " << dst_bin.string() << "\n";
        return 0;
    }

    if (cmd == "build" || cmd == "run") {
        fs::path target_dir = fs::current_path() / "target";
        fs::create_directories(target_dir);
        stage_native_dlls(pm, target_dir);
#ifdef _WIN32
        fs::path out_exe = target_dir / (pm.name + ((pm.kind == "lib") ? ".dll" : ".exe"));
#else
        fs::path out_exe = target_dir / (pm.name + ((pm.kind == "lib") ? ".so" : ""));
#endif
        int eff_opt = pm.opt;
        std::string eff_opt_flag;
        bool eff_debug = pm.debug;
        if (eff_debug && pm.opt == 2) eff_opt = 0;
        bool force_rebuild = false;
        std::vector<std::string> extra_flags;
        for (int k = sub_arg_start; k < argc; ++k) {
            std::string a = argv[k];
            if (a == "--") break;
            if (a == "--force" || a == "-f") force_rebuild = true;
            else if (a == "-O0") { eff_opt = 0; force_rebuild = true; }
            else if (a == "-O1") { eff_opt = 1; force_rebuild = true; }
            else if (a == "-O2") { eff_opt = 2; force_rebuild = true; }
            else if (a == "-O3") { eff_opt = 3; eff_opt_flag.clear(); force_rebuild = true; }
            else if (a == "-Os") { eff_opt = 2; eff_opt_flag = "s"; force_rebuild = true; }
            else if (a == "-Oz") { eff_opt = 2; eff_opt_flag = "z"; force_rebuild = true; }
            else if (a == "--release") { eff_opt = 2; eff_debug = false; extra_flags.push_back("--no-trace"); force_rebuild = true; }
            else if (a == "-g" || a == "--debug") { eff_debug = true; eff_opt = 0; force_rebuild = true; }
            else if (a == "-v" || a == "--verbose" || a == "--keep-ll" || a == "--keep-obj") {
                extra_flags.push_back(a);
                force_rebuild = true;
            }
        }

        // Incremental build check: skip recompiling if output is newer than newpy.toml and all src/*.np files
        if (!force_rebuild && fs::exists(out_exe)) {
            std::error_code ec;
            auto exe_time = fs::last_write_time(out_exe, ec);
            bool up_to_date = !ec && fs::last_write_time(manifest_path, ec) <= exe_time;
            if (up_to_date && !self_exe.empty() && fs::exists(self_exe, ec)) {
                if (fs::last_write_time(self_exe, ec) > exe_time) up_to_date = false;
            }
            if (up_to_date && fs::exists(pm.entry, ec)) {
                if (fs::last_write_time(pm.entry, ec) > exe_time) up_to_date = false;
            }
            for (const auto& inc : pm.include_dirs) {
                if (!up_to_date) break;
                fs::path inc_dir = fs::path(inc);
                if (fs::exists(inc_dir, ec) && fs::is_directory(inc_dir, ec)) {
                    for (const auto& entry : fs::recursive_directory_iterator(inc_dir, ec)) {
                        if (entry.is_regular_file() && entry.path().extension() == ".np") {
                            if (fs::last_write_time(entry.path(), ec) > exe_time) {
                                up_to_date = false;
                                break;
                            }
                        }
                    }
                }
            }
            fs::path src_dir = fs::current_path() / "src";
            if (up_to_date && fs::exists(src_dir, ec) && fs::is_directory(src_dir, ec)) {
                for (const auto& entry : fs::recursive_directory_iterator(src_dir, ec)) {
                    if (entry.is_regular_file() && entry.path().extension() == ".np") {
                        if (fs::last_write_time(entry.path(), ec) > exe_time) {
                            up_to_date = false;
                            break;
                        }
                    }
                }
            }
            if (up_to_date) {
                if (cmd == "build") {
                    std::cout << "Up to date: " << out_exe.string() << "\n";
                    return 0;
                }
                std::vector<std::string> run_args;
                for (int k = 2; k < argc; ++k) {
                    if (std::string(argv[k]) == "--") {
                        for (int j = k + 1; j < argc; ++j) run_args.emplace_back(argv[j]);
                        break;
                    }
                }
                return newpy::run_executable(out_exe, run_args);
            }
        }
        std::vector<std::string> build_args = {
            pm.entry, "-I", "src", "-O" + (eff_opt_flag.empty() ? std::to_string(eff_opt) : eff_opt_flag), "-o", out_exe.string()
        };
        for (const auto& d : pm.include_dirs) { build_args.push_back("-I"); build_args.push_back(d); }
        for (const auto& d : pm.link_dirs) { build_args.push_back("-L"); build_args.push_back(d); }
        for (const auto& l : pm.link_libs) { build_args.push_back("-l"); build_args.push_back(l); }
        for (const auto& fl : pm.flags) build_args.push_back(fl);
        if (eff_debug) build_args.push_back("-g");
        if (pm.kind == "lib") { build_args.push_back("--shared"); build_args.push_back("--emit-stub"); }
        if (pm.kind == "gui" || pm.subsystem == "windows" || pm.subsystem == "gui") build_args.push_back("--windows");
        for (const auto& ef : extra_flags) build_args.push_back(ef);
        if (cmd == "run") {
            build_args.push_back("--run");
            for (int k = 2; k < argc; ++k) {
                if (std::string(argv[k]) == "--") {
                    build_args.push_back("--");
                    for (int j = k + 1; j < argc; ++j) {
                        build_args.emplace_back(argv[j]);
                    }
                    break;
                }
            }
        }
        int rc = newpy::run_executable(fs::path(self_exe), build_args);
        return rc == 0 ? 0 : 1;
    }

    if (cmd == "test") {
        fs::path tests_dir = fs::current_path() / "tests";
        if (!fs::exists(tests_dir)) {
            std::cout << "No tests/ directory found.\n";
            return 0;
        }
        std::string filter;
        int eff_opt = 0;
        bool fail_fast = false;
        bool list_only = false;
        int jobs = 1;
        for (int k = sub_arg_start; k < argc; ++k) {
            std::string a = argv[k];
            if (a == "--fail-fast") fail_fast = true;
            else if (a == "--list") list_only = true;
            else if (a == "--parallel") {
                unsigned hc = std::thread::hardware_concurrency();
                jobs = static_cast<int>(hc > 0 ? std::min<unsigned>(hc, 4u) : 2u);
            } else if (a == "-j" && k + 1 < argc) {
                jobs = std::max(1, std::atoi(argv[++k]));
            } else if (a.rfind("-j", 0) == 0 && a.size() > 2) {
                jobs = std::max(1, std::atoi(a.substr(2).c_str()));
            }
            else if (a == "-O0") eff_opt = 0;
            else if (a == "-O1") eff_opt = 1;
            else if (a == "-O2") eff_opt = 2;
            else if (a == "-O3" || a == "--release") eff_opt = 3;
            else if (!a.empty() && a[0] != '-') filter = a;
        }
        std::vector<fs::path> test_files;
        for (const auto& entry : fs::directory_iterator(tests_dir)) {
            if (!entry.is_regular_file()) continue;
            std::string fn = entry.path().filename().string();
            if (fn.size() > 8 && fn.substr(fn.size() - 8) == "_test.np") {
                if (filter.empty() || fn.find(filter) != std::string::npos) {
                    test_files.push_back(entry.path());
                }
            }
        }
        std::sort(test_files.begin(), test_files.end());
        if (list_only) {
            for (const auto& tf : test_files) {
                std::cout << tf.filename().string() << "\n";
            }
            return 0;
        }
        std::atomic<int> passed{0};
        std::atomic<int> failed{0};
        std::atomic<bool> stop_flag{false};
        std::atomic<size_t> next_idx{0};
        std::mutex io_mtx;
        fs::path target_tests = fs::current_path() / "target" / "tests";
        fs::create_directories(target_tests);

        int n_workers = std::min<int>(jobs, static_cast<int>(test_files.size()));
        bool capture_per_test = (n_workers > 1);

        auto worker = [&]() {
            while (true) {
                if (stop_flag.load()) break;
                size_t idx = next_idx.fetch_add(1);
                if (idx >= test_files.size()) break;
                const fs::path& tf = test_files[idx];
                std::string stem = tf.stem().string();
                fs::path test_out_dir = capture_per_test ? (target_tests / stem) : target_tests;
                if (capture_per_test) {
                    std::error_code ec;
                    fs::create_directories(test_out_dir, ec);
                }
                stage_native_dlls(pm, test_out_dir);
#ifdef _WIN32
                fs::path out_exe = test_out_dir / (stem + ".exe");
#else
                fs::path out_exe = test_out_dir / stem;
#endif
                std::vector<std::string> test_args = {
                    tf.string(), "-I", "src", "-O" + std::to_string(eff_opt), "-o", out_exe.string(), "--run"
                };
                for (const auto& d : pm.include_dirs) { test_args.push_back("-I"); test_args.push_back(d); }
                for (const auto& d : pm.link_dirs) { test_args.push_back("-L"); test_args.push_back(d); }
                for (const auto& l : pm.link_libs) { test_args.push_back("-l"); test_args.push_back(l); }
                std::string captured;
                int rc = capture_per_test
                    ? newpy::run_executable_capture(fs::path(self_exe), test_args, captured)
                    : newpy::run_executable(fs::path(self_exe), test_args);
                {
                    std::lock_guard<std::mutex> lk(io_mtx);
                    if (rc == 0) {
                        std::cout << "[PASS] " << tf.filename().string() << "\n" << std::flush;
                        passed.fetch_add(1);
                    } else {
                        std::cout << "[FAIL] " << tf.filename().string() << "\n";
                        if (capture_per_test && !captured.empty()) {
                            std::cout << captured;
                            if (captured.back() != '\n') std::cout << "\n";
                        }
                        std::cout << std::flush;
                        failed.fetch_add(1);
                        if (fail_fast) stop_flag.store(true);
                    }
                }
            }
        };
        if (n_workers <= 1) {
            worker();
        } else {
            std::vector<std::thread> pool;
            pool.reserve(static_cast<size_t>(n_workers));
            for (int w = 0; w < n_workers; ++w) pool.emplace_back(worker);
            for (auto& th : pool) th.join();
        }
        std::cout << "Test summary: " << passed.load() << " passed, " << failed.load() << " failed\n";
        return failed.load() == 0 ? 0 : 1;
    }
    return 1;
}

int main(int argc, char** argv) {
    using namespace newpy;

    if (argc < 2) {
        print_usage();
        return 1;
    }

    std::string first_arg = argv[1];
    if (first_arg == "init" || first_arg == "new" || first_arg == "add" ||
        first_arg == "remove" || first_arg == "deps" || first_arg == "install" ||
        first_arg == "build" || first_arg == "run" ||
        first_arg == "test" || first_arg == "clean" || first_arg == "doc" ||
        first_arg == "fmt" || first_arg == "repl" || first_arg == "lsp" || first_arg == "dap" ||
        first_arg == "doctor" || first_arg == "check") {
        return run_subcommand(get_self_exe_path(argv[0]), first_arg, argc, argv);
    }

    BuildOptions opts;
    bool output_specified = false;
    bool opt_specified = false;
    bool check_only = false;
    bool json_diagnostics = false;
    bool show_warnings = false;
    bool no_trace = false;
    bool force_trace_lines = false;
    bool deny_warnings = false;
    bool show_timing = false;
    std::string eval_code;
    bool has_eval = false;
    fs::path output_arg;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            print_usage();
            return 0;
        } else if (arg == "-e" || arg == "--eval") {
            if (i + 1 >= argc) {
                std::cerr << "error: expected code string after '" << arg << "'\n";
                return 1;
            }
            eval_code = argv[++i];
            has_eval = true;
            opts.run_after_build = true;
        } else if (arg == "--emit-ll" || arg == "-S") {
            opts.emit_ll_only = true;
        } else if (arg == "--check") {
            check_only = true;
        } else if (arg == "-V" || arg == "--version") {
            std::cout << "newpyc 0.48.32 (NewPy LLVM Native Compiler)\n";
            return 0;
        } else if (arg == "--json") {
            json_diagnostics = true;
        } else if (arg == "--no-trace") {
            no_trace = true;
        } else if (arg == "--trace-lines") {
            force_trace_lines = true;
        } else if (arg == "--warn") {
            show_warnings = true;
        } else if (arg == "--deny-warnings") {
            show_warnings = true;
            deny_warnings = true;
        } else if (arg == "--time") {
            show_timing = true;
        } else if (arg == "--shared" || arg == "--dll") {
            opts.shared_lib = true;
        } else if (arg == "--windows" || arg == "--gui" || arg == "--subsystem=windows") {
            opts.windows_subsystem = true;
        } else if (arg == "--subsystem=console") {
            opts.windows_subsystem = false;
        } else if (arg.rfind("--subsystem=", 0) == 0) {
            std::cerr << "error: unknown subsystem '" << arg.substr(12) << "' (expected 'windows' or 'console')\n";
            return 1;
        } else if (arg == "--emit-stub") {
            opts.emit_stub = true;
        } else if (arg.rfind("--emit-stub=", 0) == 0) {
            opts.emit_stub = true;
            opts.stub_path = arg.substr(12);
        } else if (arg == "-I") {
            if (i + 1 >= argc) {
                std::cerr << "error: expected module search directory after '-I'\n";
                return 1;
            }
            opts.include_dirs.emplace_back(argv[++i]);
        } else if (arg.rfind("-I", 0) == 0 && arg.size() > 2) {
            opts.include_dirs.emplace_back(arg.substr(2));
        } else if (arg == "-L") {
            if (i + 1 >= argc) {
                std::cerr << "error: expected library directory after '-L'\n";
                return 1;
            }
            opts.link_lib_dirs.push_back(argv[++i]);
        } else if (arg.rfind("-L", 0) == 0 && arg.size() > 2) {
            opts.link_lib_dirs.push_back(arg.substr(2));
        } else if (arg == "-l") {
            if (i + 1 >= argc) {
                std::cerr << "error: expected library name after '-l'\n";
                return 1;
            }
            opts.link_libs.push_back(argv[++i]);
        } else if (arg.rfind("-l", 0) == 0 && arg.size() > 2) {
            opts.link_libs.push_back(arg.substr(2));
        } else if (arg == "--keep-ll") {
            opts.keep_ll = true;
        } else if (arg == "--keep-obj") {
            opts.keep_obj = true;
        } else if (arg == "-g" || arg == "--debug") {
            opts.debug_info = true;
        } else if (arg == "--target") {
            if (i + 1 >= argc) {
                std::cerr << "error: expected target triple after '--target'\n";
                return 1;
            }
            opts.target_triple = argv[++i];
        } else if (arg == "-v" || arg == "--verbose") {
            opts.verbose = true;
        } else if (arg == "--") {
            for (int j = i + 1; j < argc; ++j) {
                opts.run_args.push_back(argv[j]);
            }
            break;
        } else if (arg == "-r" || arg == "--run") {
            opts.run_after_build = true;
        } else if (arg == "-O0") {
            opts.opt_level = 0;
            opt_specified = true;
        } else if (arg == "-O1") {
            opts.opt_level = 1;
            opt_specified = true;
        } else if (arg == "-O2") {
            opts.opt_level = 2;
            opt_specified = true;
        } else if (arg == "-O3") {
            opts.opt_level = 3;
            opts.opt_flag.clear();
            opt_specified = true;
        } else if (arg == "-Os") {
            opts.opt_level = 2;
            opts.opt_flag = "s";
            opt_specified = true;
        } else if (arg == "-Oz") {
            opts.opt_level = 2;
            opts.opt_flag = "z";
            opt_specified = true;
        } else if (arg == "-o") {
            if (i + 1 >= argc) {
                std::cerr << "error: expected path after '-o'\n";
                return 1;
            }
            output_specified = true;
            output_arg = argv[++i];
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "error: unknown option '" << arg << "'\n";
            return 1;
        } else {
            if (!opts.input_path.empty()) {
                std::cerr << "error: multiple input files specified\n";
                return 1;
            }
            opts.input_path = arg;
        }
    }

    if (has_eval) {
        if (!opts.input_path.empty()) {
            std::cerr << "error: cannot combine '-e/--eval' with an input file\n";
            return 1;
        }
        std::error_code ec;
        fs::path tmp_dir = fs::temp_directory_path(ec) / "newpy_run";
        fs::create_directories(tmp_dir, ec);
        fs::path eval_path = tmp_dir / "eval_snippet.np";
        std::ofstream ef(eval_path, std::ios::binary);
        if (!ef) {
            std::cerr << "error: cannot create temporary eval file\n";
            return 1;
        }
        ef << eval_code << "\n";
        opts.input_path = eval_path;
        if (!opt_specified) {
            opts.opt_level = 0;
        }
    }

    if (opts.input_path.empty()) {
        std::cerr << "error: no input file specified\n";
        return 1;
    }

    if (!fs::exists(opts.input_path)) {
        std::cerr << "error: input file not found: " << opts.input_path.string() << "\n";
        return 1;
    }

    if (opts.shared_lib && opts.run_after_build) {
        std::cerr << "error: cannot use '--run' when building a shared library ('--shared' / '--dll')\n";
        return 1;
    }
    if (opts.shared_lib && opts.windows_subsystem) {
        std::cerr << "error: cannot combine '--windows' with '--shared' / '--dll'\n";
        return 1;
    }
    if (opts.emit_stub && !opts.shared_lib) {
        std::cerr << "error: '--emit-stub' requires '--shared' / '--dll'\n";
        return 1;
    }

    if (opts.debug_info && !opt_specified) {
        opts.opt_level = 0;
    }

    // Determine output paths
    if (output_specified) {
        if (opts.emit_ll_only) {
            opts.output_ll_path = output_arg;
        } else {
            opts.output_exe_path = output_arg;
            if (opts.shared_lib) {
                if (opts.output_exe_path.extension().empty()) {
#ifdef _WIN32
                    opts.output_exe_path.replace_extension(".dll");
#elif defined(__APPLE__)
                    opts.output_exe_path.replace_extension(".dylib");
#else
                    opts.output_exe_path.replace_extension(".so");
#endif
                }
            } else {
#ifdef _WIN32
                if (opts.output_exe_path.extension().empty()) {
                    opts.output_exe_path.replace_extension(".exe");
                }
#endif
            }
            opts.output_ll_path = opts.output_exe_path;
            opts.output_ll_path.replace_extension(".ll");
        }
    } else {
        fs::path base_out = opts.input_path;
        if (opts.run_after_build && !opts.shared_lib && !opts.emit_ll_only && !opts.keep_ll && !opts.keep_obj) {
            std::error_code ec;
            fs::path tmp_dir = fs::temp_directory_path(ec) / "newpy_run";
            if (!ec) {
                fs::create_directories(tmp_dir, ec);
                base_out = tmp_dir / opts.input_path.filename();
            }
        }
        opts.output_exe_path = base_out;
        if (opts.shared_lib) {
#ifdef _WIN32
            opts.output_exe_path.replace_extension(".dll");
#elif defined(__APPLE__)
            opts.output_exe_path.replace_extension(".dylib");
#else
            opts.output_exe_path.replace_extension(".so");
#endif
        } else {
#ifdef _WIN32
            opts.output_exe_path.replace_extension(".exe");
#else
            opts.output_exe_path.replace_extension("");
#endif
        }
        opts.output_ll_path = base_out;
        opts.output_ll_path.replace_extension(".ll");
    }

    ModuleGraph graph;
    try {
        using Clock = std::chrono::steady_clock;
        auto ms_since = [](Clock::time_point a, Clock::time_point b) -> double {
            return std::chrono::duration<double, std::milli>(b - a).count();
        };
        auto t0 = Clock::now();
        // 1-3. Load entry module & imported dependency modules (lex + parse)
        graph = load_module_graph(opts.input_path, opts.include_dirs);
        auto t_parse = Clock::now();

        // 4. Static type-check, type inference, and cross-module resolution
        TypeChecker checker;
        TypedProgram typed = checker.check(graph);
        auto t_check = Clock::now();

        if (show_warnings && !typed.warnings.empty()) {
            for (const auto& w : typed.warnings) {
                std::cerr << "warning: " << w.raw_message << "\n  --> " << w.loc.to_string() << "\n";
            }
            if (deny_warnings) {
                std::cerr << "error: aborting due to " << typed.warnings.size() << " warning(s) (--deny-warnings)\n";
                return 1;
            }
        }

        auto add_unique = [](std::vector<std::string>& vec, const std::string& val) {
            if (!val.empty() && std::find(vec.begin(), vec.end(), val) == vec.end()) {
                vec.push_back(val);
            }
        };
        if (opts.input_path.has_parent_path()) {
            add_unique(opts.link_lib_dirs, opts.input_path.parent_path().string());
        }
        if (opts.output_exe_path.has_parent_path()) {
            add_unique(opts.link_lib_dirs, opts.output_exe_path.parent_path().string());
        }
        for (const auto& lm : graph.modules) {
            fs::path mod_parent = fs::path(lm.filepath).parent_path();
            if (!mod_parent.empty()) {
                add_unique(opts.link_lib_dirs, mod_parent.string());
            }
        }
        for (const auto& lib : typed.link_libraries) {
            add_unique(opts.link_libs, lib);
        }

        if (check_only) {
            if (show_timing) {
                std::cerr << "[time] parse=" << static_cast<long long>(ms_since(t0, t_parse))
                          << "ms typecheck=" << static_cast<long long>(ms_since(t_parse, t_check))
                          << "ms total=" << static_cast<long long>(ms_since(t0, t_check)) << "ms\n";
            }
            if (json_diagnostics) {
                std::cout << "[]\n";
            }
            return 0;
        }

        // 5. Generate LLVM IR
        CodeGenOptions cg_opts;
        cg_opts.debug_info = opts.debug_info;
        cg_opts.source_file = fs::absolute(opts.input_path).string();
        cg_opts.target_triple = opts.target_triple;
        cg_opts.shared_lib = opts.shared_lib;
        cg_opts.emit_trace = !no_trace;
        cg_opts.emit_line_trace = cg_opts.emit_trace && (opts.debug_info || opts.opt_level == 0 || force_trace_lines);

        auto t_cg0 = Clock::now();
        CodeGen codegen;
        std::string ir = codegen.generate(typed, cg_opts);
        auto t_cg1 = Clock::now();

        // 6. Write .ll file
        if (opts.output_ll_path.has_parent_path()) {
            fs::create_directories(opts.output_ll_path.parent_path());
        }
        {
            std::ofstream out_ll(opts.output_ll_path, std::ios::binary);
            if (!out_ll) {
                std::cerr << "error: cannot write '" << opts.output_ll_path.string() << "'\n";
                return 1;
            }
            out_ll << ir;
        }

        if (opts.emit_ll_only) {
            if (show_timing) {
                std::cerr << "[time] parse=" << static_cast<long long>(ms_since(t0, t_parse))
                          << "ms typecheck=" << static_cast<long long>(ms_since(t_parse, t_check))
                          << "ms codegen=" << static_cast<long long>(ms_since(t_cg0, t_cg1))
                          << "ms total=" << static_cast<long long>(ms_since(t0, t_cg1)) << "ms\n";
            }
            if (opts.verbose) {
                std::cout << "Emitted LLVM IR: " << opts.output_ll_path.string() << "\n";
            }
            return 0;
        }

        // 7. Compile .ll -> .obj -> .exe via LLVM + MSVC link.exe
        ToolchainPaths tc = discover_toolchain(opts.verbose);
        if (opts.debug_info) {
            std::function<std::string(const TypePtr&)> dbg_type_tag = [&](const TypePtr& t) -> std::string {
                if (!t) return "int";
                switch (t->kind) {
                    case TypeKind::Int: return "int";
                    case TypeKind::Float: return "float";
                    case TypeKind::Bool: return "bool";
                    case TypeKind::Str: return "str";
                    case TypeKind::List: return "list:" + dbg_type_tag(t->elem);
                    case TypeKind::Set: return "list:" + dbg_type_tag(t->elem);
                    case TypeKind::Dict: return "dict:" + dbg_type_tag(t->key_type) + "|" + dbg_type_tag(t->val_type);
                    case TypeKind::Bytes: return "bytes";
                    case TypeKind::Class: return "class:" + t->class_name;
                    default: return "ptr";
                }
            };
            fs::path npdbg_path = opts.output_exe_path;
            npdbg_path += ".npdbg";
            std::ofstream dof(npdbg_path, std::ios::binary);
            if (dof) {
                for (const auto& cls : typed.classes) {
                    size_t off = 0;
                    for (const auto& f : cls.fields) {
                        size_t sz = (f.type && f.type->kind == TypeKind::Bool) ? 1 : 8;
                        off = (off + sz - 1) & ~(sz - 1);
                        dof << "C\t" << cls.name << "\t" << f.name << "\t"
                            << dbg_type_tag(f.type) << "\t" << off << "\n";
                        off += sz;
                    }
                }
                for (const auto& g : typed.globals) {
                    dof << "G\t" << g.name << "\t" << g.llvm_name << "\t"
                        << dbg_type_tag(g.type) << "\n";
                }
                for (const auto& fn : typed.functions) {
                    for (const auto& p : fn.params) {
                        dof << "L\t" << fn.symbol << "\t" << p.name << "\t"
                            << dbg_type_tag(p.type) << "\n";
                    }
                    for (const auto& l : fn.locals) {
                        dof << "L\t" << fn.symbol << "\t" << l.name << "\t"
                            << dbg_type_tag(l.type) << "\n";
                    }
                }
            }
        }
        int build_rc = compile_ll_to_exe(opts, tc);
        if (build_rc != 0) {
            return build_rc;
        }

        if (opts.verbose) {
            std::cout << (opts.shared_lib ? "Built shared library: " : "Built executable: ")
                      << opts.output_exe_path.string() << "\n";
        }

        // Stage local dynamic libraries referenced by extern declarations next to the output binary
        if (!opts.shared_lib) {
            fs::path out_dir = opts.output_exe_path.has_parent_path()
                ? opts.output_exe_path.parent_path() : fs::current_path();
            for (const auto& ext : typed.externs) {
                if (ext.link_mode != ExternLinkMode::Dynamic) continue;
                fs::path lib_p(ext.library);
                if (lib_p.is_absolute()) continue;
                for (const auto& sdir : opts.link_lib_dirs) {
                    fs::path cand = fs::path(sdir) / lib_p;
                    if (fs::exists(cand) && fs::is_regular_file(cand)) {
                        fs::path dst = out_dir / lib_p.filename();
                        std::error_code ec;
                        if (!fs::equivalent(cand, dst, ec)) {
                            fs::create_directories(out_dir, ec);
                            fs::copy_file(cand, dst, fs::copy_options::overwrite_existing, ec);
                            if (opts.verbose && !ec) {
                                std::cout << "Staged native library: " << dst.string() << "\n";
                            }
                        }
                        break;
                    }
                }
            }
        }

        // Optionally emit an importable .np FFI stub for shared libraries
        if (opts.emit_stub) {
            std::unordered_map<std::string, const TypedStruct*> st_map;
            for (const auto& st : typed.structs) st_map[st.name] = &st;

            auto ffi_scalar_name = [](FfiType t) -> std::string {
                switch (t) {
                    case FfiType::I8: return "i8";
                    case FfiType::U8: return "u8";
                    case FfiType::I16: return "i16";
                    case FfiType::U16: return "u16";
                    case FfiType::I32: return "i32";
                    case FfiType::U32: return "u32";
                    case FfiType::I64:
                    case FfiType::None: return "i64";
                    case FfiType::U64: return "u64";
                    case FfiType::F32: return "f32";
                    case FfiType::F64: return "f64";
                    case FfiType::Bool: return "bool";
                    case FfiType::Str: return "str";
                    case FfiType::Ptr: return "ptr";
                    case FfiType::Struct: return "ptr";
                    case FfiType::Void: return "void";
                }
                return "i64";
            };
            auto ffi_spec_name = [&](const FfiTypeSpec& spec) -> std::string {
                if (spec.kind == FfiType::Struct) {
                    auto it = st_map.find(spec.struct_key);
                    if (it != st_map.end()) return it->second->display_name;
                }
                return ffi_scalar_name(spec.kind);
            };
            auto cc_name = [](CallingConv cc) -> std::string {
                switch (cc) {
                    case CallingConv::C: return "C";
                    case CallingConv::Stdcall: return "stdcall";
                    case CallingConv::Fastcall: return "fastcall";
                    case CallingConv::Vectorcall: return "vectorcall";
                    case CallingConv::Win64: return "win64";
                    case CallingConv::SysV64: return "sysv64";
                }
                return "C";
            };

            std::vector<const TypedStruct*> stub_structs;
            std::unordered_set<std::string> seen_stub_structs;
            auto collect_struct = [&](auto& self, const std::string& skey) -> void {
                if (skey.empty() || seen_stub_structs.count(skey)) return;
                auto it = st_map.find(skey);
                if (it == st_map.end()) return;
                seen_stub_structs.insert(skey);
                for (const auto& f : it->second->fields) {
                    if (!f.sub_struct_key.empty()) {
                        self(self, f.sub_struct_key);
                    }
                }
                stub_structs.push_back(it->second);
            };
            for (const auto& ex : typed.exports) {
                for (const auto& ps : ex.ffi_param_types) {
                    if (ps.kind == FfiType::Struct) collect_struct(collect_struct, ps.struct_key);
                }
                if (ex.ffi_return_type.kind == FfiType::Struct) {
                    collect_struct(collect_struct, ex.ffi_return_type.struct_key);
                }
            }

            fs::path stub_out = opts.stub_path;
            if (stub_out.empty()) {
                stub_out = opts.output_exe_path;
                stub_out.replace_extension(".np");
                std::error_code ec;
                if (fs::equivalent(stub_out, opts.input_path, ec)) {
                    stub_out = opts.output_exe_path.parent_path() /
                               (opts.output_exe_path.stem().string() + "_stub.np");
                }
            }
            if (stub_out.has_parent_path()) {
                fs::create_directories(stub_out.parent_path());
            }
            std::ofstream stub_f(stub_out, std::ios::binary);
            if (!stub_f) {
                std::cerr << "error: cannot write stub '" << stub_out.string() << "'\n";
                return 1;
            }
            std::string dll_name = opts.output_exe_path.filename().string();
            stub_f << "# Auto-generated NewPy native module stub for " << dll_name << "\n\n";
            for (const auto* st : stub_structs) {
                stub_f << "struct " << st->display_name << "\n";
                for (const auto& f : st->fields) {
                    std::string fty = !f.sub_struct_key.empty()
                        ? st_map.at(f.sub_struct_key)->display_name
                        : ffi_scalar_name(f.ffi_kind);
                    if (f.array_size > 0) {
                        fty += "[" + std::to_string(f.array_size) + "]";
                    }
                    stub_f << "    " << f.name << ": " << fty << "\n";
                }
                stub_f << "end\n\n";
            }
            for (const auto& ex : typed.exports) {
                stub_f << "extern \"" << dll_name << "\"";
                if (ex.cc != CallingConv::C) {
                    stub_f << " \"" << cc_name(ex.cc) << "\"";
                }
                stub_f << " def " << ex.export_name << "(";
                for (size_t i = 0; i < ex.ffi_param_types.size(); ++i) {
                    if (i > 0) stub_f << ", ";
                    stub_f << "p" << i << ": " << ffi_spec_name(ex.ffi_param_types[i]);
                }
                stub_f << ") -> " << ffi_spec_name(ex.ffi_return_type) << "\n";
            }
            if (opts.verbose) {
                std::cout << "Emitted native stub: " << stub_out.string() << "\n";
            }
        }

        auto t_end = Clock::now();
        if (show_timing) {
            std::cerr << "[time] parse=" << static_cast<long long>(ms_since(t0, t_parse))
                      << "ms typecheck=" << static_cast<long long>(ms_since(t_parse, t_check))
                      << "ms codegen=" << static_cast<long long>(ms_since(t_cg0, t_cg1))
                      << "ms backend=" << static_cast<long long>(ms_since(t_cg1, t_end))
                      << "ms total=" << static_cast<long long>(ms_since(t0, t_end)) << "ms\n";
        }

        // 8. Optionally run the compiled executable
        if (opts.run_after_build) {
            return run_executable(opts.output_exe_path, opts.run_args);
        }
        return 0;
    } catch (const CompileErrorList& list) {
        if (json_diagnostics) {
            std::cout << "[";
            for (size_t i = 0; i < list.errors.size(); ++i) {
                const auto& err = list.errors[i];
                if (i > 0) std::cout << ",";
                std::cout << "{\"file\":\"" << json_escape(err.loc.file)
                          << "\",\"line\":" << err.loc.line
                          << ",\"col\":" << err.loc.col
                          << ",\"message\":\"" << json_escape(err.what()) << "\"}";
            }
            std::cout << "]\n";
            return 1;
        }
        for (size_t i = 0; i < list.errors.size(); ++i) {
            const auto& err = list.errors[i];
            std::string src;
            auto it = graph.sources.find(err.loc.file);
            if (it != graph.sources.end()) {
                src = it->second;
            }
            if (i > 0) std::cerr << "\n";
            std::cerr << format_compile_error(err, src) << "\n";
        }
        if (list.errors.size() > 1) {
            std::cerr << "\nerror: aborting due to " << list.errors.size() << " previous errors\n";
        }
        return 1;
    } catch (const CompileError& err) {
        if (json_diagnostics) {
            std::cout << "[{\"file\":\"" << json_escape(err.loc.file)
                      << "\",\"line\":" << err.loc.line
                      << ",\"col\":" << err.loc.col
                      << ",\"message\":\"" << json_escape(err.what()) << "\"}]\n";
            return 1;
        }
        std::string src;
        auto it = graph.sources.find(err.loc.file);
        if (it != graph.sources.end()) {
            src = it->second;
        }
        std::cerr << format_compile_error(err, src) << "\n";
        return 1;
    } catch (const std::exception& err) {
        if (json_diagnostics) {
            std::cout << "[{\"file\":\"\",\"line\":1,\"col\":1,\"message\":\""
                      << json_escape(err.what()) << "\"}]\n";
            return 1;
        }
        std::cerr << "error: " << err.what() << "\n";
        return 1;
    }
}
