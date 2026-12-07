#include "toolchain.hpp"
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <limits.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#endif

namespace newpy {

namespace fs = std::filesystem;

std::string default_host_target_triple() {
#ifdef _WIN32
#if defined(_M_ARM64) || defined(__aarch64__)
    return "aarch64-pc-windows-msvc";
#else
    return "x86_64-pc-windows-msvc";
#endif
#elif defined(__APPLE__)
#if defined(__aarch64__) || defined(__arm64__)
    return "arm64-apple-darwin";
#else
    return "x86_64-apple-darwin";
#endif
#else
#if defined(__aarch64__)
    return "aarch64-unknown-linux-gnu";
#else
    return "x86_64-unknown-linux-gnu";
#endif
#endif
}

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

    std::string exe_str = exe.string();
    const char* app_name = exe.has_parent_path() ? exe_str.c_str() : nullptr;
    BOOL ok = CreateProcessA(
        app_name,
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

    std::string exe_str = exe.string();
    const char* app_name = exe.has_parent_path() ? exe_str.c_str() : nullptr;
    BOOL ok = CreateProcessA(
        app_name,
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

static int run_process_capture_rc(const fs::path& exe, const std::vector<std::string>& args, std::string& output) {
    output.clear();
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
    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0)) return 1;
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = write_pipe;
    si.hStdError = write_pipe;

    PROCESS_INFORMATION pi{};
    std::vector<char> mutable_cmd(cmdline.begin(), cmdline.end());
    mutable_cmd.push_back('\0');

    std::string exe_str = exe.string();
    const char* app_name = exe.has_parent_path() ? exe_str.c_str() : nullptr;
    BOOL ok = CreateProcessA(
        app_name,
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

    DWORD exit_code = 1;
    if (ok) {
        char buf[1024];
        DWORD bytes_read = 0;
        while (ReadFile(read_pipe, buf, sizeof(buf), &bytes_read, nullptr) && bytes_read > 0) {
            output.append(buf, bytes_read);
        }
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &exit_code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    } else {
        DWORD err = GetLastError();
        output = "error: failed to launch '" + exe.string() + "' (Win32 error " + std::to_string(err) + ")\n";
    }
    CloseHandle(read_pipe);
    return static_cast<int>(exit_code);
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
#else
static int run_process(const fs::path& exe, const std::vector<std::string>& args, bool verbose) {
    if (verbose) {
        std::cout << "[cmd] " << quote_arg(exe.string());
        for (const auto& a : args) {
            std::cout << " " << quote_arg(a);
        }
        std::cout << "\n";
    }
    std::cout.flush();
    std::cerr.flush();

    pid_t pid = fork();
    if (pid < 0) {
        std::cerr << "error: fork() failed launching '" << exe.string() << "'\n";
        return 1;
    }
    if (pid == 0) {
        std::vector<char*> argv_exec;
        std::string exe_str = exe.string();
        argv_exec.push_back(const_cast<char*>(exe_str.c_str()));
        for (const auto& a : args) {
            argv_exec.push_back(const_cast<char*>(a.c_str()));
        }
        argv_exec.push_back(nullptr);
        execvp(exe_str.c_str(), argv_exec.data());
        _exit(127);
    }

    int status = 0;
    if (waitpid(pid, &status, 0) < 0) {
        return 1;
    }
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    return 1;
}

static int run_process_capture_rc(const fs::path& exe, const std::vector<std::string>& args, std::string& output) {
    output.clear();
    int pipefd[2];
    if (pipe(pipefd) != 0) return 1;

    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        output = "error: fork() failed launching '" + exe.string() + "'\n";
        return 1;
    }
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[1]);
        std::vector<char*> argv_exec;
        std::string exe_str = exe.string();
        argv_exec.push_back(const_cast<char*>(exe_str.c_str()));
        for (const auto& a : args) {
            argv_exec.push_back(const_cast<char*>(a.c_str()));
        }
        argv_exec.push_back(nullptr);
        execvp(exe_str.c_str(), argv_exec.data());
        _exit(127);
    }
    close(pipefd[1]);
    char buf[1024];
    ssize_t n = 0;
    while ((n = read(pipefd[0], buf, sizeof(buf))) > 0) {
        output.append(buf, static_cast<size_t>(n));
    }
    close(pipefd[0]);
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return 1;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return 1;
}

static fs::path get_self_dir() {
#if defined(__APPLE__)
    uint32_t sz = 0;
    _NSGetExecutablePath(nullptr, &sz);
    std::string buf(sz, '\0');
    if (_NSGetExecutablePath(buf.data(), &sz) == 0) {
        return fs::path(buf.c_str()).parent_path();
    }
#elif defined(__linux__)
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = '\0';
        return fs::path(buf).parent_path();
    }
#endif
    return fs::current_path();
}

static fs::path find_in_path(const std::string& filename) {
    const char* path_env = std::getenv("PATH");
    if (!path_env) return {};
    std::string paths(path_env);
    size_t start = 0;
    while (start <= paths.size()) {
        size_t sep = paths.find(':', start);
        std::string dir = (sep == std::string::npos) ? paths.substr(start) : paths.substr(start, sep - start);
        if (!dir.empty()) {
            fs::path cand = fs::path(dir) / filename;
            if (fs::exists(cand) && access(cand.c_str(), X_OK) == 0) {
                return cand;
            }
        }
        if (sep == std::string::npos) break;
        start = sep + 1;
    }
    return {};
}
#endif

fs::path get_executable_dir() {
    return get_self_dir();
}

[[maybe_unused]] static std::string trim_str(std::string s) {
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
    // 0. Check for bundled portable MinGW-UCRT toolchain (<exe_dir>\toolchain\)
    {
        fs::path self_dir = get_self_dir();
        fs::path pt_root = self_dir / "toolchain";
        fs::path pt_rt = pt_root / "lib" / "libnewpy_rt.a";
        fs::path pt_syslib = pt_root / "x86_64-w64-mingw32" / "lib";
        if (!fs::exists(pt_syslib)) pt_syslib = pt_root / "mingw-lib";
        fs::path pt_clang = pt_root / "bin" / "clang.exe";
        fs::path pt_llc = pt_root / "bin" / "llc.exe";
        fs::path pt_lld = pt_root / "bin" / "ld.lld.exe";
        if (!fs::exists(pt_lld)) pt_lld = pt_root / "bin" / "lld.exe";

        bool has_backend = fs::exists(pt_clang) || fs::exists(pt_llc);
        if (fs::exists(pt_rt) && fs::exists(pt_syslib) && has_backend && fs::exists(pt_lld)) {
            tc.use_portable_mingw = true;
            tc.portable_root = pt_root;
            tc.mingw_lib_dir = pt_syslib;
            tc.runtime_lib = pt_rt;
            tc.lld_exe = pt_lld;
            if (fs::exists(pt_clang)) {
                tc.clang_exe = pt_clang;
                tc.use_llc = false;
            } else {
                tc.llc_exe = pt_llc;
                tc.use_llc = true;
            }
            if (verbose) {
                std::cout << "[toolchain] mode    : portable MinGW-UCRT\n";
                std::cout << "[toolchain] root    : " << tc.portable_root.string() << "\n";
                std::cout << "[toolchain] backend : " << (tc.use_llc ? tc.llc_exe.string() : tc.clang_exe.string()) << "\n";
                std::cout << "[toolchain] linker  : " << tc.lld_exe.string() << "\n";
                std::cout << "[toolchain] runtime : " << tc.runtime_lib.string() << "\n";
            }
            return tc;
        }
    }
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
#else
    tc.clang_exe = find_in_path("clang");
    if (tc.clang_exe.empty()) {
        throw std::runtime_error("could not find 'clang' in PATH");
    }
    fs::path self_dir = get_self_dir();
    std::vector<fs::path> rt_candidates = {
        self_dir / "libnewpy_rt.a",
        self_dir.parent_path() / "libnewpy_rt.a",
        fs::current_path() / "build" / "libnewpy_rt.a",
        fs::current_path() / "libnewpy_rt.a"
    };
    for (const auto& cand : rt_candidates) {
        if (fs::exists(cand)) {
            tc.runtime_lib = cand;
            break;
        }
    }
    if (tc.runtime_lib.empty()) {
        throw std::runtime_error("could not find NewPy runtime library 'libnewpy_rt.a'");
    }
    if (verbose) {
        std::cout << "[toolchain] clang   : " << tc.clang_exe.string() << "\n";
        std::cout << "[toolchain] runtime : " << tc.runtime_lib.string() << "\n";
    }
#endif

    return tc;
}

int compile_ll_to_exe(const BuildOptions& opts, const ToolchainPaths& tc) {
    std::string target = opts.target_triple.empty() ? default_host_target_triple() : opts.target_triple;
    std::string opt_str = opts.opt_flag.empty() ? std::to_string(opts.opt_level) : opts.opt_flag;
    bool opt_size = (opts.opt_flag == "s" || opts.opt_flag == "z");
    fs::path obj_path = opts.output_exe_path;
#ifdef _WIN32
    if (tc.use_portable_mingw) {
        std::string gnu_target = opts.target_triple.empty() ? "x86_64-w64-windows-gnu" : opts.target_triple;
        obj_path.replace_extension(".o");

        // Step 1: Lower .ll -> COFF .o via bundled clang.exe or llc.exe
        int rc = 0;
        if (tc.use_llc) {
            std::vector<std::string> llc_args = {
                "-filetype=obj",
                "-O" + std::to_string(opts.opt_level),
                "-mtriple=" + gnu_target,
                opts.output_ll_path.string(),
                "-o",
                obj_path.string()
            };
            rc = run_process(tc.llc_exe, llc_args, opts.verbose);
            if (rc != 0) {
                std::cerr << "error: LLVM IR lowering failed (llc exit code " << rc << ")\n";
                return rc;
            }
        } else {
            std::vector<std::string> clang_args = {
                "-c",
                "-O" + opt_str,
                "--target=" + gnu_target,
                "-Wno-override-module",
            };
            if (opt_size) {
                clang_args.push_back("-ffunction-sections");
                clang_args.push_back("-fdata-sections");
            }
            clang_args.push_back(opts.output_ll_path.string());
            clang_args.push_back("-o");
            clang_args.push_back(obj_path.string());
            rc = run_process(tc.clang_exe, clang_args, opts.verbose);
            if (rc != 0) {
                std::cerr << "error: LLVM IR lowering failed (clang exit code " << rc << ")\n";
                return rc;
            }
        }

        // Step 2: Link .o + libnewpy_rt.a -> native Windows .exe or .dll via bundled lld / clang
        if (!tc.use_llc && !tc.clang_exe.empty()) {
            std::vector<std::string> link_args = {
                "--target=" + gnu_target,
                "--sysroot=" + tc.portable_root.string(),
                "--rtlib=compiler-rt",
                "--unwindlib=none",
                "-fuse-ld=lld",
                "-L" + tc.mingw_lib_dir.string(),
                obj_path.string(),
                tc.runtime_lib.string(),
                "-o",
                opts.output_exe_path.string()
            };
            if (opts.shared_lib) {
                fs::path implib_path = opts.output_exe_path;
                implib_path.replace_extension(".lib");
                link_args.push_back("-shared");
                link_args.push_back("-Wl,--out-implib," + implib_path.string());
            } else if (opts.windows_subsystem) {
                link_args.push_back("-mwindows");
            }
            if (opts.debug_info) {
                fs::path pdb_path = opts.output_exe_path;
                pdb_path.replace_extension(".pdb");
                link_args.push_back("-Wl,--pdb=" + pdb_path.string());
            } else if (opt_size) {
                link_args.push_back("-Wl,--gc-sections");
                link_args.push_back("-Wl,-s");
            }
            for (const auto& dir : opts.link_lib_dirs) {
                if (!dir.empty()) link_args.push_back("-L" + dir);
            }
            for (const auto& raw_lib : opts.link_libs) {
                fs::path lp(raw_lib);
                bool has_dir = lp.has_parent_path() || raw_lib.find('/') != std::string::npos || raw_lib.find('\\') != std::string::npos;
                if (!lp.has_extension() && !has_dir) link_args.push_back("-l" + raw_lib);
                else link_args.push_back(raw_lib);
            }
            const char* sys_libs[] = {
                "-lkernel32", "-lws2_32", "-lwinhttp", "-lole32", "-loleaut32",
                "-luser32", "-lgdi32", "-lcomctl32", "-lcomdlg32", "-lshell32",
                "-ldwmapi", "-lshlwapi", "-luuid", "-ladvapi32"
            };
            for (const char* sl : sys_libs) link_args.push_back(sl);
            rc = run_process(tc.clang_exe, link_args, opts.verbose);
        } else {
            std::vector<std::string> lld_args = {
                "-m", "i386pep",
                "--subsystem", opts.windows_subsystem ? "windows" : "console",
                "-L" + tc.mingw_lib_dir.string(),
                "-o", opts.output_exe_path.string()
            };
            if (opts.shared_lib) {
                fs::path implib_path = opts.output_exe_path;
                implib_path.replace_extension(".lib");
                lld_args.push_back("--shared");
                lld_args.push_back("--out-implib=" + implib_path.string());
                lld_args.push_back((tc.mingw_lib_dir / "dllcrt2.o").string());
            } else {
                lld_args.push_back((tc.mingw_lib_dir / "crt2.o").string());
            }
            if (fs::exists(tc.mingw_lib_dir / "crtbegin.o")) {
                lld_args.push_back((tc.mingw_lib_dir / "crtbegin.o").string());
            }
            lld_args.push_back(obj_path.string());
            lld_args.push_back(tc.runtime_lib.string());
            for (const auto& dir : opts.link_lib_dirs) {
                if (!dir.empty()) lld_args.push_back("-L" + dir);
            }
            for (const auto& raw_lib : opts.link_libs) {
                fs::path lp(raw_lib);
                bool has_dir = lp.has_parent_path() || raw_lib.find('/') != std::string::npos || raw_lib.find('\\') != std::string::npos;
                if (!lp.has_extension() && !has_dir) lld_args.push_back("-l" + raw_lib);
                else lld_args.push_back(raw_lib);
            }
            lld_args.push_back("--start-group");
            const char* core_libs[] = {
                "-lmingw32", "-lmingwex", "-lmoldname", "-lucrt",
                "-lkernel32", "-lws2_32", "-lwinhttp", "-lole32", "-loleaut32",
                "-luser32", "-lgdi32", "-lcomctl32", "-lcomdlg32", "-lshell32",
                "-ldwmapi", "-lshlwapi", "-luuid", "-ladvapi32"
            };
            for (const char* sl : core_libs) lld_args.push_back(sl);
            if (fs::exists(tc.mingw_lib_dir / "libclang_rt.builtins-x86_64.a")) {
                lld_args.push_back("-lclang_rt.builtins-x86_64");
            }
            lld_args.push_back("--end-group");
            if (fs::exists(tc.mingw_lib_dir / "crtend.o")) {
                lld_args.push_back((tc.mingw_lib_dir / "crtend.o").string());
            }
            if (opts.debug_info) {
                fs::path pdb_path = opts.output_exe_path;
                pdb_path.replace_extension(".pdb");
                lld_args.push_back("--pdb=" + pdb_path.string());
            } else if (opt_size) {
                lld_args.push_back("--gc-sections");
                lld_args.push_back("-s");
            }
            rc = run_process(tc.lld_exe, lld_args, opts.verbose);
        }
        if (rc != 0) {
            std::cerr << "error: portable MinGW linker failed (exit code " << rc << ")\n";
            return rc;
        }
        if (!opts.keep_obj) {
            std::error_code ec;
            fs::remove(obj_path, ec);
        }
        return 0;
    }
    obj_path.replace_extension(".obj");

    // Step 1: Compile LLVM IR (.ll) -> COFF object file (.obj)
    std::vector<std::string> clang_args = {
        "-c",
        "-O" + opt_str,
        "--target=" + target,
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

    // Step 2: Link COFF .obj + newpy_rt.lib -> native Windows .exe or .dll using MSVC link.exe
    std::vector<std::string> link_args = {
        "/NOLOGO",
        "/MACHINE:X64",
        "/OUT:" + opts.output_exe_path.string(),
        obj_path.string(),
        tc.runtime_lib.string(),
        "msvcrt.lib",
        "vcruntime.lib",
        "ucrt.lib",
        "kernel32.lib",
        "ws2_32.lib",
        "winhttp.lib",
        "ole32.lib",
        "oleaut32.lib",
        "legacy_stdio_definitions.lib"
    };
    if (opts.shared_lib) {
        fs::path implib_path = opts.output_exe_path;
        implib_path.replace_extension(".lib");
        link_args.insert(link_args.begin() + 1, "/DLL");
        link_args.push_back("/IMPLIB:" + implib_path.string());
    } else if (opts.windows_subsystem) {
        link_args.insert(link_args.begin() + 1, "/SUBSYSTEM:WINDOWS");
        link_args.insert(link_args.begin() + 2, "/ENTRY:mainCRTStartup");
    } else {
        link_args.insert(link_args.begin() + 1, "/SUBSYSTEM:CONSOLE");
    }
    for (const auto& raw_lib : opts.link_libs) {
        fs::path lp(raw_lib);
        bool has_dir = lp.has_parent_path() || raw_lib.find('/') != std::string::npos || raw_lib.find('\\') != std::string::npos;
        if (!lp.has_extension() && !has_dir) {
            link_args.push_back(raw_lib + ".lib");
        } else {
            link_args.push_back(raw_lib);
        }
    }
    if (opts.debug_info) {
        fs::path pdb_path = opts.output_exe_path;
        pdb_path.replace_extension(".pdb");
        link_args.push_back("/DEBUG");
        link_args.push_back("/PDB:" + pdb_path.string());
    } else if (opt_size) {
        link_args.push_back("/OPT:REF");
        link_args.push_back("/OPT:ICF");
    }
    for (const auto& dir : opts.link_lib_dirs) {
        if (!dir.empty()) {
            link_args.push_back("/LIBPATH:" + dir);
        }
    }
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
#else
    obj_path.replace_extension(".o");

    // Step 1: Compile LLVM IR (.ll) -> ELF/Mach-O object file (.o)
    std::vector<std::string> clang_args = {
        "-c",
        "-O" + opt_str,
        "--target=" + target,
        "-Wno-override-module",
    };
    if (opt_size) {
        clang_args.push_back("-ffunction-sections");
        clang_args.push_back("-fdata-sections");
    }
    if (opts.shared_lib) {
        clang_args.push_back("-fPIC");
    }
    clang_args.push_back(opts.output_ll_path.string());
    clang_args.push_back("-o");
    clang_args.push_back(obj_path.string());
    int rc = run_process(tc.clang_exe, clang_args, opts.verbose);
    if (rc != 0) {
        std::cerr << "error: LLVM IR lowering failed (clang exit code " << rc << ")\n";
        return rc;
    }

    // Step 2: Link .o + libnewpy_rt.a -> native executable or shared library via clang
    std::vector<std::string> link_args;
    if (opts.shared_lib) {
        link_args.push_back("-shared");
    }
    if (opts.debug_info) {
        link_args.push_back("-g");
    }
    link_args.push_back(obj_path.string());
    link_args.push_back(tc.runtime_lib.string());
    for (const auto& dir : opts.link_lib_dirs) {
        if (!dir.empty()) {
            link_args.push_back("-L" + dir);
        }
    }
    for (const auto& raw_lib : opts.link_libs) {
        fs::path lp(raw_lib);
        bool has_dir = lp.has_parent_path() || raw_lib.find('/') != std::string::npos || raw_lib.find('\\') != std::string::npos;
        if (has_dir || lp.extension() == ".a" || lp.extension() == ".so" || lp.extension() == ".dylib") {
            link_args.push_back(raw_lib);
        } else {
            link_args.push_back("-l" + raw_lib);
        }
    }
    link_args.push_back("-lm");
#if defined(__linux__)
    link_args.push_back("-ldl");
#endif
    link_args.push_back("-o");
    link_args.push_back(opts.output_exe_path.string());

    rc = run_process(tc.clang_exe, link_args, opts.verbose);
    if (rc != 0) {
        std::cerr << "error: linker failed (clang exit code " << rc << ")\n";
        return rc;
    }
#endif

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

int run_executable(const fs::path& exe_path, const std::vector<std::string>& args) {
    return run_process(exe_path, args, false);
}

int run_executable_capture(const fs::path& exe_path, const std::vector<std::string>& args, std::string& captured_output) {
    return run_process_capture_rc(exe_path, args, captured_output);
}

} // namespace newpy
