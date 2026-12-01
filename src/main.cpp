#include "codegen.hpp"
#include "common.hpp"
#include "module_loader.hpp"
#include "toolchain.hpp"
#include "typechecker.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

static void print_usage() {
    std::cout
        << "NewPy Compiler (newpyc) - Python-like static language with 'end' blocks -> LLVM IR -> MSVC .exe\n\n"
        << "Usage:\n"
        << "  newpyc <input.np> [options]\n\n"
        << "Options:\n"
        << "  -o <path>         Output path (.exe on Windows, or .ll when --emit-ll is set)\n"
        << "  --emit-ll, -S     Emit LLVM IR (.ll) only without linking an executable\n"
        << "  --keep-ll         Keep the generated .ll file alongside the executable\n"
        << "  --keep-obj        Keep the intermediate object file\n"
        << "  -g, --debug       Emit LLVM debug info (!dbg) and PDB/DWARF debug symbols\n"
        << "  --target <triple> Override LLVM target triple (default: host target)\n"
        << "  -O0/-O1/-O2/-O3   Set LLVM optimization level (default: -O2, or -O0 with -g)\n"
        << "  -r, --run         Run the compiled executable immediately after building\n"
        << "  -v, --verbose     Show toolchain discovery and linker commands\n"
        << "  -h, --help        Show this help message\n";
}

int main(int argc, char** argv) {
    using namespace newpy;

    if (argc < 2) {
        print_usage();
        return 1;
    }

    BuildOptions opts;
    bool output_specified = false;
    bool opt_specified = false;
    fs::path output_arg;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            print_usage();
            return 0;
        } else if (arg == "--emit-ll" || arg == "-S") {
            opts.emit_ll_only = true;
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

    if (opts.debug_info && !opt_specified) {
        opts.opt_level = 0;
    }

    // Determine output paths
    if (output_specified) {
        if (opts.emit_ll_only) {
            opts.output_ll_path = output_arg;
        } else {
            opts.output_exe_path = output_arg;
#ifdef _WIN32
            if (opts.output_exe_path.extension().empty()) {
                opts.output_exe_path.replace_extension(".exe");
            }
#endif
            opts.output_ll_path = opts.output_exe_path;
            opts.output_ll_path.replace_extension(".ll");
        }
    } else {
        opts.output_exe_path = opts.input_path;
#ifdef _WIN32
        opts.output_exe_path.replace_extension(".exe");
#else
        opts.output_exe_path.replace_extension("");
#endif
        opts.output_ll_path = opts.input_path;
        opts.output_ll_path.replace_extension(".ll");
    }

    ModuleGraph graph;
    try {
        // 1-3. Load entry module & imported dependency modules (lex + parse)
        graph = load_module_graph(opts.input_path);

        // 4. Static type-check, type inference, and cross-module resolution
        TypeChecker checker;
        TypedProgram typed = checker.check(graph);

        // 5. Generate LLVM IR
        CodeGenOptions cg_opts;
        cg_opts.debug_info = opts.debug_info;
        cg_opts.source_file = fs::absolute(opts.input_path).string();
        cg_opts.target_triple = opts.target_triple;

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
            std::cout << "Built executable: " << opts.output_exe_path.string() << "\n";
        }

        // 8. Optionally run the compiled executable
        if (opts.run_after_build) {
            return run_executable(opts.output_exe_path);
        }
        return 0;
    } catch (const CompileError& err) {
        std::string src;
        auto it = graph.sources.find(err.loc.file);
        if (it != graph.sources.end()) {
            src = it->second;
        }
        std::cerr << format_compile_error(err, src) << "\n";
        return 1;
    } catch (const std::exception& err) {
        std::cerr << "error: " << err.what() << "\n";
        return 1;
    }
}
