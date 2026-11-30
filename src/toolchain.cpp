#include "toolchain.hpp"
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace newpy {

namespace fs = std::filesystem;

static std::string quote_arg(const std::string& s) {
    if (s.find(' ') == std::string::npos && s.find('\t') == std::string::npos) {
        return s;
    }
    return "\"" + s + "\"";
}

#ifdef _WIN32
static int run_process(const fs::path& exe, const std::vector<std::string>& args, bool verbose) {
    std::string cmdline = quote_arg(exe.string());
    for (const auto& a : args) {
        cmdline += " ";
        cmdline += quote_arg(a);
    }

    if (verbose) {
        std::cout << "[cmd] " << cmdline << "\n";
    }
    std::cout.flush();
    std::cerr.flush();

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};

    std::vector<char> mutable_cmd(cmdline.begin(), cmdline.end());
    mutable_cmd.push_back('\0');

    BOOL ok = CreateProcessA(
        exe.string().c_str(),
        mutable_cmd.data(),
        nullptr,
        nullptr,
        TRUE,
        0,
        nullptr,
        nullptr,
        &si,
        &pi
    );

    if (!ok) {
        DWORD err = GetLastError();
        std::cerr << "error: failed to launch '" << exe.string() << "' (Win32 error " << err << ")\n";
        return 1;
    }

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return static_cast<int>(exit_code);
}

static std::string run_process_capture(const fs::path& exe, const std::vector<std::string>& args) {
    std::string cmdline = quote_arg(exe.string());
    for (const auto& a : args) {
        cmdline += " ";
        cmdline += quote_arg(a);
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE read_pipe = nullptr;
    HANDLE write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0)) return "";
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = write_pipe;
    si.hStdError = write_pipe;

    PROCESS_INFORMATION pi{};
    std::vector<char> mutable_cmd(cmdline.begin(), cmdline.end());
    mutable_cmd.push_back('\0');

    BOOL ok = CreateProcessA(
        exe.string().c_str(),
        mutable_cmd.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW,
        nullptr,
        nullptr,
        &si,
        &pi
    );
    CloseHandle(write_pipe);

    std::string output;
    if (ok) {
        char buf[512];
        DWORD bytes_read = 0;
        while (ReadFile(read_pipe, buf, sizeof(buf) - 1, &bytes_read, nullptr) && bytes_read > 0) {
            buf[bytes_read] = '\0';
            output += buf;
        }
        WaitForSingleObject(pi.hProcess, INFINITE);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    CloseHandle(read_pipe);

    while (!output.empty() && (output.back() == '\r' || output.back() == '\n' || output.back() == ' ')) {
        output.pop_back();
    }
    return output;
}

static fs::path get_self_dir() {
    char buf[MAX_PATH];
    DWORD len = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (len == 0) return fs::current_path();
    return fs::path(buf).parent_path();
}

static fs::path find_in_path(const std::string& filename) {
    char buf[MAX_PATH];
    DWORD len = SearchPathA(nullptr, filename.c_str(), nullptr, MAX_PATH, buf, nullptr);
    if (len > 0 && len < MAX_PATH) {
        return fs::path(buf);
    }
    return {};
}
#endif

static std::string trim_str(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) {
        s.pop_back();
    }
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return s.substr(i);
}

ToolchainPaths discover_toolchain(bool verbose) {
    ToolchainPaths tc;

#ifdef _WIN32
    // 1. Locate clang.exe (used to lower LLVM IR .ll -> x64 COFF .obj)
    tc.clang_exe = find_in_path("clang.exe");
    if (tc.clang_exe.empty()) {
        fs::path fallback = R"(C:\Program Files\LLVM\bin\clang.exe)";
        if (fs::exists(fallback)) tc.clang_exe = fallback;
    }
    if (tc.clang_exe.empty()) {
        throw std::runtime_error("could not find 'clang.exe' (install LLVM or add LLVM/bin to PATH)");
    }

    // 2. Locate Visual Studio / MSVC link.exe and MSVC lib\x64
    fs::path vs_root;
    fs::path vswhere = R"(C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe)";
    if (!fs::exists(vswhere)) {
        vswhere = find_in_path("vswhere.exe");
    }
    if (!vswhere.empty() && fs::exists(vswhere)) {
        std::string found = run_process_capture(vswhere, {
            "-latest", "-products", "*",
            "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
            "-property", "installationPath"
        });
        if (found.empty()) {
            found = run_process_capture(vswhere, {
                "-latest", "-products", "*", "-property", "installationPath"
            });
        }
        if (!found.empty() && fs::exists(found)) {
            vs_root = found;
        }
    }

    if (!vs_root.empty()) {
        fs::path ver_file = vs_root / "VC" / "Auxiliary" / "Build" / "Microsoft.VCToolsVersion.default.txt";
        std::string vc_ver;
        if (fs::exists(ver_file)) {
            std::ifstream f(ver_file);
            std::getline(f, vc_ver);
            vc_ver = trim_str(vc_ver);
        }
        if (!vc_ver.empty()) {
            fs::path msvc_base = vs_root / "VC" / "Tools" / "MSVC" / vc_ver;
            fs::path link_cand = msvc_base / "bin" / "Hostx64" / "x64" / "link.exe";
            fs::path lib_cand = msvc_base / "lib" / "x64";
            if (fs::exists(link_cand) && fs::exists(lib_cand)) {
                tc.msvc_link_exe = link_cand;
                tc.msvc_lib_dir = lib_cand;
            }
        }
    }

    // Fallback: link.exe already in PATH (e.g., Developer Command Prompt)
    if (tc.msvc_link_exe.empty()) {
        tc.msvc_link_exe = find_in_path("link.exe");
    }
    if (tc.msvc_link_exe.empty()) {
        throw std::runtime_error("could not locate MSVC 'link.exe' (install Visual Studio C++ Build Tools)");
    }

    // 3. Locate Windows SDK ucrt\x64 and um\x64 libraries
    fs::path kits_lib = R"(C:\Program Files (x86)\Windows Kits\10\Lib)";
    if (fs::exists(kits_lib)) {
        std::vector<fs::path> versions;
        for (const auto& entry : fs::directory_iterator(kits_lib)) {
            if (!entry.is_directory()) continue;
            std::string name = entry.path().filename().string();
            if (name.rfind("10.", 0) == 0) {
                fs::path ucrt = entry.path() / "ucrt" / "x64";
                fs::path um = entry.path() / "um" / "x64";
                if (fs::exists(ucrt / "ucrt.lib") && fs::exists(um / "kernel32.lib")) {
                    versions.push_back(entry.path());
                }
            }
        }
        std::sort(versions.begin(), versions.end());
        if (!versions.empty()) {
            tc.ucrt_lib_dir = versions.back() / "ucrt" / "x64";
            tc.um_lib_dir = versions.back() / "um" / "x64";
        }
    }

    // 4. Locate newpy_rt.lib next to newpyc.exe
    fs::path self_dir = get_self_dir();
    std::vector<fs::path> rt_candidates = {
        self_dir / "newpy_rt.lib",
        self_dir.parent_path() / "newpy_rt.lib",
        fs::current_path() / "build" / "newpy_rt.lib",
        fs::current_path() / "newpy_rt.lib"
    };
    for (const auto& cand : rt_candidates) {
        if (fs::exists(cand)) {
            tc.runtime_lib = cand;
            break;
        }
    }
    if (tc.runtime_lib.empty()) {
        throw std::runtime_error("could not find NewPy runtime library 'newpy_rt.lib'");
    }

    if (verbose) {
        std::cout << "[toolchain] clang   : " << tc.clang_exe.string() << "\n";
        std::cout << "[toolchain] link.exe: " << tc.msvc_link_exe.string() << "\n";
        std::cout << "[toolchain] MSVC lib: " << tc.msvc_lib_dir.string() << "\n";
        std::cout << "[toolchain] UCRT lib: " << tc.ucrt_lib_dir.string() << "\n";
        std::cout << "[toolchain] UM lib  : " << tc.um_lib_dir.string() << "\n";
        std::cout << "[toolchain] runtime : " << tc.runtime_lib.string() << "\n";
    }
#endif

    return tc;
}

int compile_ll_to_exe(const BuildOptions& opts, const ToolchainPaths& tc) {
    fs::path obj_path = opts.output_exe_path;
    obj_path.replace_extension(".obj");

    // Step 1: Compile LLVM IR (.ll) -> COFF object file (.obj) targeting x86_64-pc-windows-msvc
    std::vector<std::string> clang_args = {
        "-c",
        "-O" + std::to_string(opts.opt_level),
        "--target=x86_64-pc-windows-msvc",
        "-Wno-override-module",
        opts.output_ll_path.string(),
        "-o",
        obj_path.string()
    };
    int rc = run_process(tc.clang_exe, clang_args, opts.verbose);
    if (rc != 0) {
        std::cerr << "error: LLVM IR lowering failed (clang exit code " << rc << ")\n";
        return rc;
    }

    // Step 2: Link COFF .obj + newpy_rt.lib -> native Windows .exe using MSVC link.exe
    std::vector<std::string> link_args = {
        "/NOLOGO",
        "/SUBSYSTEM:CONSOLE",
        "/MACHINE:X64",
        "/OUT:" + opts.output_exe_path.string(),
        obj_path.string(),
        tc.runtime_lib.string(),
        "msvcrt.lib",
        "vcruntime.lib",
        "ucrt.lib",
        "kernel32.lib",
        "legacy_stdio_definitions.lib"
    };
    if (!tc.msvc_lib_dir.empty()) {
        link_args.push_back("/LIBPATH:" + tc.msvc_lib_dir.string());
    }
    if (!tc.ucrt_lib_dir.empty()) {
        link_args.push_back("/LIBPATH:" + tc.ucrt_lib_dir.string());
    }
    if (!tc.um_lib_dir.empty()) {
        link_args.push_back("/LIBPATH:" + tc.um_lib_dir.string());
    }

    rc = run_process(tc.msvc_link_exe, link_args, opts.verbose);
    if (rc != 0) {
        std::cerr << "error: MSVC linker failed (link.exe exit code " << rc << ")\n";
        return rc;
    }

    // Cleanup intermediate files unless requested to keep
    std::error_code ec;
    if (!opts.keep_obj) {
        fs::remove(obj_path, ec);
    }
    if (!opts.keep_ll && !opts.emit_ll_only) {
        fs::remove(opts.output_ll_path, ec);
    }

    return 0;
}

int run_executable(const fs::path& exe_path) {
    return run_process(exe_path, {}, false);
}

} // namespace newpy
