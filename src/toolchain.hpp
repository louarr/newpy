#pragma once

#include <filesystem>
#include <string>

namespace newpy {

struct BuildOptions {
    std::filesystem::path input_path;
    std::filesystem::path output_exe_path;
    std::filesystem::path output_ll_path;
    int opt_level = 2;          // 0, 1, 2, 3
    bool emit_ll_only = false;
    bool keep_ll = false;
    bool keep_obj = false;
    bool verbose = false;
    bool run_after_build = false;
    bool debug_info = false;
    std::string target_triple; // empty => host default
};

struct ToolchainPaths {
    std::filesystem::path clang_exe;
    std::filesystem::path msvc_link_exe;
    std::filesystem::path msvc_lib_dir;
    std::filesystem::path ucrt_lib_dir;
    std::filesystem::path um_lib_dir;
    std::filesystem::path runtime_lib;
};

std::string default_host_target_triple();
ToolchainPaths discover_toolchain(bool verbose);
int compile_ll_to_exe(const BuildOptions& opts, const ToolchainPaths& tc);
int run_executable(const std::filesystem::path& exe_path);

} // namespace newpy
