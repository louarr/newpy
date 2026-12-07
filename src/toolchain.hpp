#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace newpy {

struct BuildOptions {
    std::filesystem::path input_path;
    std::filesystem::path output_exe_path;
    std::filesystem::path output_ll_path;
    int opt_level = 2;          // 0, 1, 2, 3
    std::string opt_flag;       // optional override: "s" (-Os) or "z" (-Oz)
    bool emit_ll_only = false;
    bool keep_ll = false;
    bool keep_obj = false;
    bool verbose = false;
    bool run_after_build = false;
    bool debug_info = false;
    bool shared_lib = false;
    bool windows_subsystem = false;
    bool emit_stub = false;
    std::string target_triple; // empty => host default
    std::vector<std::filesystem::path> include_dirs;
    std::filesystem::path stub_path;
    std::vector<std::string> link_lib_dirs;
    std::vector<std::string> link_libs;
    std::vector<std::string> run_args;
};

struct ToolchainPaths {
    bool use_portable_mingw = false;
    bool use_llc = false;
    std::filesystem::path portable_root;
    std::filesystem::path mingw_lib_dir;
    std::filesystem::path llc_exe;
    std::filesystem::path lld_exe;
    std::filesystem::path clang_exe;
    std::filesystem::path msvc_link_exe;
    std::filesystem::path msvc_lib_dir;
    std::filesystem::path ucrt_lib_dir;
    std::filesystem::path um_lib_dir;
    std::filesystem::path runtime_lib;
};

std::string default_host_target_triple();
std::filesystem::path get_executable_dir();
ToolchainPaths discover_toolchain(bool verbose);
int compile_ll_to_exe(const BuildOptions& opts, const ToolchainPaths& tc);
int run_executable(const std::filesystem::path& exe_path, const std::vector<std::string>& args = {});
int run_executable_capture(const std::filesystem::path& exe_path, const std::vector<std::string>& args, std::string& captured_output);

} // namespace newpy
