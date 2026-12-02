#include "codegen.hpp"
#include "common.hpp"
#include "module_loader.hpp"
#include "toolchain.hpp"
#include "typechecker.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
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
        << "NewPy Compiler (newpyc) - Python-like static language with 'end' blocks -> LLVM IR -> MSVC .exe/.dll\n\n"
        << "Usage:\n"
        << "  newpyc <input.np> [options]\n\n"
        << "Options:\n"
        << "  -o <path>          Output path (.exe/.dll on Windows, or .ll when --emit-ll is set)\n"
        << "  --shared, --dll    Build a shared library (.dll + import .lib on Windows, .so/.dylib on POSIX)\n"
        << "  --windows, --gui   Build a Windows GUI executable (/SUBSYSTEM:WINDOWS, no console window)\n"
        << "  --subsystem=<kind> Set Windows subsystem ('windows' or 'console', default: console)\n"
        << "  --emit-stub[=path] Emit an importable .np FFI stub alongside a --shared library\n"
        << "  -I <dir>           Add a module search directory (checked before NEWPY_PATH and stdlib)\n"
        << "  -L <dir>           Add a library search directory for linking\n"
        << "  -l <lib>           Link an additional import library or native library\n"
        << "  --emit-ll, -S     Emit LLVM IR (.ll) only without linking an executable\n"
        << "  --keep-ll         Keep the generated .ll file alongside the executable\n"
        << "  --keep-obj        Keep the intermediate object file\n"
        << "  -g, --debug       Emit LLVM debug info (!dbg) and PDB/DWARF debug symbols\n"
        << "  --target <triple> Override LLVM target triple (default: host target)\n"
        << "  -O0/-O1/-O2/-O3   Set LLVM optimization level (default: -O2, or -O0 with -g)\n"
        << "  -r, --run         Run the compiled executable immediately after building\n"
        << "  -- <args...>      Pass remaining arguments to the program when using --run\n"
        << "  -V, --version     Show compiler version\n"
        << "  -v, --verbose     Show toolchain discovery and linker commands\n"
        << "  -h, --help        Show this help message\n";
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

struct ProjectManifest {
    std::string name = "app";
    std::string entry = "src/main.np";
    std::string subsystem = "console";
    int opt = 2;
};

static bool load_project_manifest(const fs::path& path, ProjectManifest& out) {
    std::ifstream in(path);
    if (!in) return false;
    std::string line;
    while (std::getline(in, line)) {
        auto hash = line.find('#');
        if (hash != std::string::npos) line = line.substr(0, hash);
        line = trim_str(line);
        if (line.empty() || line[0] == '[') continue;
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trim_str(line.substr(0, eq));
        std::string val = unquote_toml_str(line.substr(eq + 1));
        if (key == "name" && !val.empty()) out.name = val;
        else if (key == "entry" && !val.empty()) out.entry = val;
        else if (key == "subsystem" && !val.empty()) out.subsystem = val;
        else if (key == "opt" && !val.empty()) out.opt = std::atoi(val.c_str());
    }
    return true;
}

static int run_subcommand(const std::string& self_exe, const std::string& cmd, int argc, char** argv) {
    if (cmd == "init") {
        fs::path root = (argc >= 3) ? fs::path(argv[2]) : fs::current_path();
        std::string proj_name = root.filename().string();
        if (proj_name.empty()) proj_name = "newpy_app";
        fs::create_directories(root / "src");
        fs::create_directories(root / "tests");

        std::ofstream mf(root / "newpy.toml");
        mf << "[package]\n"
           << "name = \"" << proj_name << "\"\n"
           << "version = \"0.1.0\"\n"
           << "entry = \"src/main.np\"\n"
           << "opt = 2\n";

        std::ofstream main_f(root / "src" / "main.np");
        main_f << "# " << proj_name << " entry point\n\n"
               << "def greet(who: str) -> str\n"
               << "    return f\"Hello from {who}!\"\n"
               << "end\n\n"
               << "print(greet(\"" << proj_name << "\"))\n";

        std::ofstream test_f(root / "tests" / "basic_test.np");
        test_f << "# Basic unit test\n"
               << "assert(2 + 2 == 4)\n"
               << "print(\"basic_test ok\")\n";

        std::cout << "Initialized NewPy project '" << proj_name << "' in " << root.string() << "\n";
        return 0;
    }

    fs::path manifest_path = fs::current_path() / "newpy.toml";
    if (!fs::exists(manifest_path)) {
        std::cerr << "error: 'newpy.toml' not found in current directory (run 'newpyc init' first)\n";
        return 1;
    }
    ProjectManifest pm;
    load_project_manifest(manifest_path, pm);

    if (cmd == "build" || cmd == "run") {
        fs::path target_dir = fs::current_path() / "target";
        fs::create_directories(target_dir);
#ifdef _WIN32
        fs::path out_exe = target_dir / (pm.name + ".exe");
#else
        fs::path out_exe = target_dir / pm.name;
#endif
        int eff_opt = pm.opt;
        bool eff_debug = false;
        for (int k = 2; k < argc; ++k) {
            std::string a = argv[k];
            if (a == "--") break;
            if (a == "-O0") eff_opt = 0;
            else if (a == "-O1") eff_opt = 1;
            else if (a == "-O2") eff_opt = 2;
            else if (a == "-O3" || a == "--release") eff_opt = 3;
            else if (a == "-g" || a == "--debug") { eff_debug = true; eff_opt = 0; }
        }
        std::string quoted_self = "\"" + self_exe + "\"";
        std::string cl = quoted_self + " \"" + pm.entry + "\" -I src -O" + std::to_string(eff_opt) +
                         " -o \"" + out_exe.string() + "\"";
        if (eff_debug) cl += " -g";
        if (pm.subsystem == "windows" || pm.subsystem == "gui") cl += " --windows";
        if (cmd == "run") {
            cl += " --run";
            for (int k = 2; k < argc; ++k) {
                std::string a = argv[k];
                if (a == "--") {
                    cl += " --";
                    for (int j = k + 1; j < argc; ++j) {
                        cl += " \"" + std::string(argv[j]) + "\"";
                    }
                    break;
                }
            }
        }
#ifdef _WIN32
        int rc = std::system(("\"" + cl + "\"").c_str());
#else
        int rc = std::system(cl.c_str());
#endif
        return rc == 0 ? 0 : 1;
    }

    if (cmd == "test") {
        fs::path tests_dir = fs::current_path() / "tests";
        if (!fs::exists(tests_dir)) {
            std::cout << "No tests/ directory found.\n";
            return 0;
        }
        std::vector<fs::path> test_files;
        for (const auto& entry : fs::directory_iterator(tests_dir)) {
            if (!entry.is_regular_file()) continue;
            std::string fn = entry.path().filename().string();
            if (fn.size() > 8 && fn.substr(fn.size() - 8) == "_test.np") {
                test_files.push_back(entry.path());
            }
        }
        std::sort(test_files.begin(), test_files.end());
        int passed = 0, failed = 0;
        fs::path target_tests = fs::current_path() / "target" / "tests";
        fs::create_directories(target_tests);
        for (const auto& tf : test_files) {
            std::string stem = tf.stem().string();
            fs::path out_exe = target_tests / (stem + ".exe");
            std::string cl = "\"" + self_exe + "\" \"" + tf.string() + "\" -I src -o \"" + out_exe.string() + "\" --run";
#ifdef _WIN32
            int rc = std::system(("\"" + cl + "\"").c_str());
#else
            int rc = std::system(cl.c_str());
#endif
            if (rc == 0) {
                std::cout << "[PASS] " << tf.filename().string() << "\n";
                passed++;
            } else {
                std::cout << "[FAIL] " << tf.filename().string() << "\n";
                failed++;
            }
        }
        std::cout << "Test summary: " << passed << " passed, " << failed << " failed\n";
        return failed == 0 ? 0 : 1;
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
    if (first_arg == "init" || first_arg == "build" || first_arg == "run" || first_arg == "test") {
        return run_subcommand(fs::absolute(argv[0]).string(), first_arg, argc, argv);
    }

    BuildOptions opts;
    bool output_specified = false;
    bool opt_specified = false;
    bool check_only = false;
    bool json_diagnostics = false;
    fs::path output_arg;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            print_usage();
            return 0;
        } else if (arg == "--emit-ll" || arg == "-S") {
            opts.emit_ll_only = true;
        } else if (arg == "--check") {
            check_only = true;
        } else if (arg == "-V" || arg == "--version") {
            std::cout << "newpyc 0.2.0 (NewPy LLVM Native Compiler)\n";
            return 0;
        } else if (arg == "--json") {
            json_diagnostics = true;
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
        opts.output_exe_path = opts.input_path;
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
        opts.output_ll_path = opts.input_path;
        opts.output_ll_path.replace_extension(".ll");
    }

    ModuleGraph graph;
    try {
        // 1-3. Load entry module & imported dependency modules (lex + parse)
        graph = load_module_graph(opts.input_path, opts.include_dirs);

        // 4. Static type-check, type inference, and cross-module resolution
        TypeChecker checker;
        TypedProgram typed = checker.check(graph);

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

        CodeGen codegen;
        std::string ir = codegen.generate(typed, cg_opts);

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
            if (opts.verbose) {
                std::cout << "Emitted LLVM IR: " << opts.output_ll_path.string() << "\n";
            }
            return 0;
        }

        // 7. Compile .ll -> .obj -> .exe via LLVM + MSVC link.exe
        ToolchainPaths tc = discover_toolchain(opts.verbose);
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

        // 8. Optionally run the compiled executable
        if (opts.run_after_build) {
            return run_executable(opts.output_exe_path, opts.run_args);
        }
        return 0;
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
