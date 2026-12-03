#include "dap.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#endif

namespace newpy {

namespace {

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
        if (c == '"') { out = res; return true; }
        if (c == '\\' && pos < json.size()) {
            char e = json[pos++];
            switch (e) {
                case '"': res.push_back('"'); break;
                case '\\': res.push_back('\\'); break;
                case '/': res.push_back('/'); break;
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

bool extract_json_int(const std::string& json, const std::string& key, int& out) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle);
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

std::vector<int> extract_int_array(const std::string& json, const std::string& key) {
    std::vector<int> out;
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return out;
    pos = json.find('[', pos + needle.size());
    if (pos == std::string::npos) return out;
    size_t end = json.find(']', pos);
    if (end == std::string::npos) return out;
    std::string sub = json.substr(pos + 1, end - pos - 1);
    size_t i = 0;
    while (i < sub.size()) {
        while (i < sub.size() && !std::isdigit(static_cast<unsigned char>(sub[i]))) ++i;
        if (i >= sub.size()) break;
        size_t j = i;
        while (j < sub.size() && std::isdigit(static_cast<unsigned char>(sub[j]))) ++j;
        out.push_back(std::stoi(sub.substr(i, j - i)));
        i = j;
    }
    return out;
}

void send_dap_message(const std::string& body) {
    std::cout << "Content-Length: " << body.size() << "\r\n\r\n" << body;
    std::cout.flush();
}

bool read_dap_message(std::string& body) {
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

int g_event_seq = 1;

void send_response(int req_seq, const std::string& command, bool success, const std::string& body_json = "{}") {
    std::ostringstream oss;
    oss << "{\"seq\":" << (g_event_seq++) << ",\"type\":\"response\",\"request_seq\":" << req_seq
        << ",\"success\":" << (success ? "true" : "false")
        << ",\"command\":\"" << json_escape(command) << "\",\"body\":" << body_json << "}";
    send_dap_message(oss.str());
}

void send_event(const std::string& event_name, const std::string& body_json = "{}") {
    std::ostringstream oss;
    oss << "{\"seq\":" << (g_event_seq++) << ",\"type\":\"event\",\"event\":\"" << json_escape(event_name)
        << "\",\"body\":" << body_json << "}";
    send_dap_message(oss.str());
}

#ifdef _WIN32

struct DbgHelpApi {
    HMODULE mod = nullptr;
    using SymSetOptionsFn = DWORD (WINAPI*)(DWORD);
    using SymInitializeWFn = BOOL (WINAPI*)(HANDLE, PCWSTR, BOOL);
    using SymCleanupFn = BOOL (WINAPI*)(HANDLE);
    using SymLoadModule64Fn = DWORD64 (WINAPI*)(HANDLE, HANDLE, PCSTR, PCSTR, DWORD64, DWORD);
    using SymGetLineFromName64Fn = BOOL (WINAPI*)(HANDLE, PCSTR, PCSTR, DWORD, PLONG, void*);
    using SymGetLineFromAddr64Fn = BOOL (WINAPI*)(HANDLE, DWORD64, PDWORD, void*);
    using SymFromAddrFn = BOOL (WINAPI*)(HANDLE, DWORD64, PDWORD64, void*);

    SymSetOptionsFn SymSetOptions = nullptr;
    SymInitializeWFn SymInitializeW = nullptr;
    SymCleanupFn SymCleanup = nullptr;
    SymLoadModule64Fn SymLoadModule64 = nullptr;
    SymGetLineFromName64Fn SymGetLineFromName64 = nullptr;
    SymGetLineFromAddr64Fn SymGetLineFromAddr64 = nullptr;
    SymFromAddrFn SymFromAddr = nullptr;

    bool load() {
        if (mod) return true;
        mod = LoadLibraryA("dbghelp.dll");
        if (!mod) return false;
        SymSetOptions = (SymSetOptionsFn)GetProcAddress(mod, "SymSetOptions");
        SymInitializeW = (SymInitializeWFn)GetProcAddress(mod, "SymInitializeW");
        SymCleanup = (SymCleanupFn)GetProcAddress(mod, "SymCleanup");
        SymLoadModule64 = (SymLoadModule64Fn)GetProcAddress(mod, "SymLoadModule64");
        SymGetLineFromName64 = (SymGetLineFromName64Fn)GetProcAddress(mod, "SymGetLineFromName64");
        SymGetLineFromAddr64 = (SymGetLineFromAddr64Fn)GetProcAddress(mod, "SymGetLineFromAddr64");
        SymFromAddr = (SymFromAddrFn)GetProcAddress(mod, "SymFromAddr");
        return SymSetOptions && SymInitializeW && SymCleanup && SymLoadModule64 &&
               SymGetLineFromName64 && SymGetLineFromAddr64 && SymFromAddr;
    }
};

#pragma pack(push, 8)
struct NpImageHlpLine64 {
    DWORD SizeOfStruct;
    PVOID Key;
    DWORD LineNumber;
    PCHAR FileName;
    DWORD64 Address;
};
struct NpSymbolInfo {
    ULONG SizeOfStruct;
    ULONG TypeIndex;
    ULONG64 Reserved[2];
    ULONG Index;
    ULONG Size;
    ULONG64 ModBase;
    ULONG Flags;
    ULONG64 Value;
    ULONG64 Address;
    ULONG Register;
    ULONG Scope;
    ULONG Tag;
    ULONG NameLen;
    ULONG MaxNameLen;
    CHAR Name[256];
};
#pragma pack(pop)

struct BreakpointEntry {
    DWORD64 addr = 0;
    BYTE orig_byte = 0;
    std::string file;
    int line = 0;
    bool active = false;
};

struct DapState {
    DbgHelpApi dbg;
    HANDLE hProcess = nullptr;
    HANDLE hThread = nullptr;
    DWORD pid = 0;
    DWORD tid = 0;
    bool running = false;
    bool sym_init = false;
    std::vector<BreakpointEntry> bps;
    int last_stop_line = -1;
    std::string last_stop_file;
    bool single_stepping = false;
    bool has_pending_event = false;
    DEBUG_EVENT pending_ev{};
};

std::wstring u8_to_w(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

bool patch_bp(DapState& st, BreakpointEntry& bp) {
    if (!st.hProcess || bp.addr == 0 || bp.active) return false;
    BYTE orig = 0;
    SIZE_T rd = 0;
    if (!ReadProcessMemory(st.hProcess, (LPCVOID)bp.addr, &orig, 1, &rd) || rd != 1) return false;
    BYTE int3 = 0xCC;
    SIZE_T wr = 0;
    if (!WriteProcessMemory(st.hProcess, (LPVOID)bp.addr, &int3, 1, &wr) || wr != 1) return false;
    FlushInstructionCache(st.hProcess, (LPCVOID)bp.addr, 1);
    bp.orig_byte = orig;
    bp.active = true;
    return true;
}

bool unpatch_bp(DapState& st, BreakpointEntry& bp) {
    if (!st.hProcess || bp.addr == 0 || !bp.active) return false;
    SIZE_T wr = 0;
    if (!WriteProcessMemory(st.hProcess, (LPVOID)bp.addr, &bp.orig_byte, 1, &wr) || wr != 1) return false;
    FlushInstructionCache(st.hProcess, (LPCVOID)bp.addr, 1);
    bp.active = false;
    return true;
}

void query_location(DapState& st, DWORD64 addr, std::string& out_func, std::string& out_file, int& out_line) {
    out_func = "<unknown>";
    out_file.clear();
    out_line = 0;
    if (!st.sym_init || !st.hProcess) return;
    NpSymbolInfo sym{};
    sym.SizeOfStruct = sizeof(NpSymbolInfo) - 255;
    sym.MaxNameLen = 255;
    DWORD64 disp64 = 0;
    if (st.dbg.SymFromAddr(st.hProcess, addr, &disp64, &sym)) {
        out_func = sym.Name;
    }
    NpImageHlpLine64 ln{};
    ln.SizeOfStruct = sizeof(NpImageHlpLine64);
    DWORD disp32 = 0;
    if (st.dbg.SymGetLineFromAddr64(st.hProcess, addr, &disp32, &ln) && ln.FileName) {
        out_file = ln.FileName;
        out_line = static_cast<int>(ln.LineNumber);
    }
}

void run_until_stop(DapState& st) {
    while (st.running) {
        if (st.has_pending_event) {
            ContinueDebugEvent(st.pending_ev.dwProcessId, st.pending_ev.dwThreadId, DBG_CONTINUE);
            st.has_pending_event = false;
        }
        DEBUG_EVENT ev{};
        if (!WaitForDebugEvent(&ev, INFINITE)) break;
        if (ev.dwDebugEventCode == EXIT_PROCESS_DEBUG_EVENT) {
            st.running = false;
            send_event("terminated", "{}");
            send_event("exited", "{\"exitCode\":0}");
            break;
        }
        if (ev.dwDebugEventCode == EXCEPTION_DEBUG_EVENT) {
            DWORD code = ev.u.Exception.ExceptionRecord.ExceptionCode;
            if (code == EXCEPTION_BREAKPOINT) {
                DWORD64 ex_addr = (DWORD64)ev.u.Exception.ExceptionRecord.ExceptionAddress;
                bool hit_user_bp = false;
                for (auto& bp : st.bps) {
                    if (bp.active && bp.addr == ex_addr) {
                        unpatch_bp(st, bp);
                        HANDLE th = OpenThread(THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE, ev.dwThreadId);
                        if (th) {
                            CONTEXT ctx{};
                            ctx.ContextFlags = CONTEXT_CONTROL;
                            if (GetThreadContext(th, &ctx)) {
                                ctx.Rip = ex_addr;
                                SetThreadContext(th, &ctx);
                            }
                            CloseHandle(th);
                        }
                        hit_user_bp = true;
                        break;
                    }
                }
                if (hit_user_bp) {
                    st.pending_ev = ev;
                    st.has_pending_event = true;
                    st.single_stepping = false;
                    std::string fn, fl;
                    int ln = 0;
                    query_location(st, ex_addr, fn, fl, ln);
                    st.last_stop_file = fl;
                    st.last_stop_line = ln;
                    send_event("stopped", "{\"reason\":\"breakpoint\",\"threadId\":1,\"allThreadsStopped\":true}");
                    break;
                }
            } else if (code == EXCEPTION_SINGLE_STEP && st.single_stepping) {
                DWORD64 ex_addr = (DWORD64)ev.u.Exception.ExceptionRecord.ExceptionAddress;
                std::string fn, fl;
                int ln = 0;
                query_location(st, ex_addr, fn, fl, ln);
                if (ln > 0 && (ln != st.last_stop_line || fl != st.last_stop_file)) {
                    st.pending_ev = ev;
                    st.has_pending_event = true;
                    st.single_stepping = false;
                    st.last_stop_file = fl;
                    st.last_stop_line = ln;
                    send_event("stopped", "{\"reason\":\"step\",\"threadId\":1,\"allThreadsStopped\":true}");
                    break;
                }
                HANDLE th = OpenThread(THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE, ev.dwThreadId);
                if (th) {
                    CONTEXT ctx{};
                    ctx.ContextFlags = CONTEXT_CONTROL;
                    if (GetThreadContext(th, &ctx)) {
                        ctx.EFlags |= 0x100;
                        SetThreadContext(th, &ctx);
                    }
                    CloseHandle(th);
                }
            }
        }
        ContinueDebugEvent(ev.dwProcessId, ev.dwThreadId, DBG_CONTINUE);
    }
}

#endif

} // namespace

int run_dap_server(const std::string& self_exe) {
    (void)self_exe;
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);

    DapState st;
    st.dbg.load();

    std::string msg;
    while (read_dap_message(msg)) {
        std::string cmd;
        extract_json_string(msg, "command", cmd);
        int req_seq = 1;
        extract_json_int(msg, "seq", req_seq);

        if (cmd == "initialize") {
            send_response(req_seq, cmd, true, "{\"supportsConfigurationDoneRequest\":true}");
            send_event("initialized", "{}");
        } else if (cmd == "launch") {
            std::string prog;
            extract_json_string(msg, "program", prog);
            std::wstring wprog = u8_to_w(prog);
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            PROCESS_INFORMATION pi{};
            BOOL ok = CreateProcessW(wprog.c_str(), nullptr, nullptr, nullptr, FALSE,
                                     DEBUG_ONLY_THIS_PROCESS | CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
            if (!ok) {
                send_response(req_seq, cmd, false, "{\"message\":\"Failed to launch debug target\"}");
                continue;
            }
            st.hProcess = pi.hProcess;
            st.hThread = pi.hThread;
            st.pid = pi.dwProcessId;
            st.tid = pi.dwThreadId;
            st.running = true;
            if (st.dbg.load()) {
                st.dbg.SymSetOptions(0x00000010 /* SYMOPT_LOAD_LINES */ | 0x00000002 /* SYMOPT_UNDNAME */);
                st.sym_init = st.dbg.SymInitializeW(st.hProcess, nullptr, FALSE) != FALSE;
            }
            DEBUG_EVENT ev{};
            if (WaitForDebugEvent(&ev, 5000)) {
                if (ev.dwDebugEventCode == CREATE_PROCESS_DEBUG_EVENT && st.sym_init) {
                    st.dbg.SymLoadModule64(st.hProcess, ev.u.CreateProcessInfo.hFile, prog.c_str(), nullptr,
                                           (DWORD64)ev.u.CreateProcessInfo.lpBaseOfImage, 0);
                }
                st.pending_ev = ev;
                st.has_pending_event = true;
            }
            send_response(req_seq, cmd, true, "{}");
        } else if (cmd == "setBreakpoints") {
            std::string src_path;
            extract_json_string(msg, "path", src_path);
            auto lines = extract_int_array(msg, "lines");
            for (auto& bp : st.bps) unpatch_bp(st, bp);
            st.bps.clear();

            std::ostringstream oss;
            oss << "{\"breakpoints\":[";
            for (size_t i = 0; i < lines.size(); ++i) {
                if (i > 0) oss << ",";
                bool verified = false;
                if (st.sym_init && st.hProcess && !src_path.empty()) {
                    NpImageHlpLine64 ln{};
                    ln.SizeOfStruct = sizeof(NpImageHlpLine64);
                    LONG disp = 0;
                    BOOL found_ln = st.dbg.SymGetLineFromName64(st.hProcess, nullptr, src_path.c_str(), static_cast<DWORD>(lines[i]), &disp, &ln);
                    if (!found_ln) {
                        size_t slash = src_path.find_last_of("\\/");
                        if (slash != std::string::npos) {
                            std::string base = src_path.substr(slash + 1);
                            found_ln = st.dbg.SymGetLineFromName64(st.hProcess, nullptr, base.c_str(), static_cast<DWORD>(lines[i]), &disp, &ln);
                        }
                    }
                    if (found_ln) {
                        BreakpointEntry bp;
                        bp.addr = ln.Address;
                        bp.file = src_path;
                        bp.line = lines[i];
                        if (patch_bp(st, bp)) {
                            st.bps.push_back(bp);
                            verified = true;
                        }
                    }
                }
                oss << "{\"verified\":" << (verified ? "true" : "false") << ",\"line\":" << lines[i] << "}";
            }
            oss << "]}";
            send_response(req_seq, cmd, true, oss.str());
        } else if (cmd == "configurationDone" || cmd == "continue") {
            send_response(req_seq, cmd, true, "{\"allThreadsContinued\":true}");
            run_until_stop(st);
        } else if (cmd == "next" || cmd == "stepIn") {
            send_response(req_seq, cmd, true, "{}");
            if (st.running && st.has_pending_event) {
                HANDLE th = OpenThread(THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE, st.pending_ev.dwThreadId);
                if (th) {
                    CONTEXT ctx{};
                    ctx.ContextFlags = CONTEXT_CONTROL;
                    if (GetThreadContext(th, &ctx)) {
                        ctx.EFlags |= 0x100;
                        SetThreadContext(th, &ctx);
                    }
                    CloseHandle(th);
                }
                st.single_stepping = true;
                run_until_stop(st);
            }
        } else if (cmd == "stackTrace") {
            DWORD64 rip = 0;
            if (st.has_pending_event) {
                HANDLE th = OpenThread(THREAD_GET_CONTEXT, FALSE, st.pending_ev.dwThreadId);
                if (th) {
                    CONTEXT ctx{};
                    ctx.ContextFlags = CONTEXT_CONTROL;
                    if (GetThreadContext(th, &ctx)) rip = ctx.Rip;
                    CloseHandle(th);
                }
            }
            std::string fn, fl;
            int ln = 0;
            query_location(st, rip, fn, fl, ln);
            std::ostringstream oss;
            oss << "{\"stackFrames\":[{\"id\":1,\"name\":\"" << json_escape(fn)
                << "\",\"source\":{\"path\":\"" << json_escape(fl)
                << "\"},\"line\":" << ln << ",\"column\":1}],\"totalFrames\":1}";
            send_response(req_seq, cmd, true, oss.str());
        } else if (cmd == "scopes") {
            send_response(req_seq, cmd, true, "{\"scopes\":[{\"name\":\"Registers\",\"variablesReference\":1,\"expensive\":false}]}");
        } else if (cmd == "variables") {
            std::ostringstream oss;
            oss << "{\"variables\":[";
            if (st.has_pending_event) {
                HANDLE th = OpenThread(THREAD_GET_CONTEXT, FALSE, st.pending_ev.dwThreadId);
                if (th) {
                    CONTEXT ctx{};
                    ctx.ContextFlags = CONTEXT_INTEGER | CONTEXT_CONTROL;
                    if (GetThreadContext(th, &ctx)) {
                        auto add_reg = [&](const char* name, DWORD64 val, bool comma) {
                            char buf[32];
                            std::snprintf(buf, sizeof(buf), "0x%llx", (unsigned long long)val);
                            if (comma) oss << ",";
                            oss << "{\"name\":\"" << name << "\",\"value\":\"" << buf << "\",\"variablesReference\":0}";
                        };
                        add_reg("RIP", ctx.Rip, false);
                        add_reg("RSP", ctx.Rsp, true);
                        add_reg("RBP", ctx.Rbp, true);
                        add_reg("RAX", ctx.Rax, true);
                        add_reg("RBX", ctx.Rbx, true);
                        add_reg("RCX", ctx.Rcx, true);
                        add_reg("RDX", ctx.Rdx, true);
                    }
                    CloseHandle(th);
                }
            }
            oss << "]}";
            send_response(req_seq, cmd, true, oss.str());
        } else if (cmd == "disconnect" || cmd == "terminate") {
            if (st.running && st.hProcess) {
                TerminateProcess(st.hProcess, 0);
                st.running = false;
            }
            if (st.sym_init && st.hProcess) {
                st.dbg.SymCleanup(st.hProcess);
                st.sym_init = false;
            }
            if (st.hThread) { CloseHandle(st.hThread); st.hThread = nullptr; }
            if (st.hProcess) { CloseHandle(st.hProcess); st.hProcess = nullptr; }
            send_response(req_seq, cmd, true, "{}");
            break;
        } else {
            send_response(req_seq, cmd, true, "{}");
        }
    }
    return 0;
#else
    std::string msg;
    while (read_dap_message(msg)) {
        std::string cmd;
        extract_json_string(msg, "command", cmd);
        int req_seq = 1;
        extract_json_int(msg, "seq", req_seq);
        if (cmd == "disconnect" || cmd == "terminate") {
            send_response(req_seq, cmd, true, "{}");
            break;
        }
        send_response(req_seq, cmd, false, "{\"message\":\"newpyc dap is currently supported on Windows\"}");
    }
    return 0;
#endif
}

} // namespace newpy
