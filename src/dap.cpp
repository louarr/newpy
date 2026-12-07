#include "dap.hpp"
#include "toolchain.hpp"
#include <condition_variable>
#include <deque>
#include <filesystem>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <mutex>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <thread>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbghelp.h>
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

[[maybe_unused]] std::vector<int> extract_breakpoints_lines(const std::string& json) {
    std::vector<int> out;
    std::string needle = "\"breakpoints\"";
    size_t pos = json.find(needle);
    if (pos != std::string::npos) {
        size_t arr_start = json.find('[', pos + needle.size());
        size_t arr_end = (arr_start != std::string::npos) ? json.find(']', arr_start) : std::string::npos;
        if (arr_start != std::string::npos && arr_end != std::string::npos) {
            std::string sub = json.substr(arr_start + 1, arr_end - arr_start - 1);
            size_t cur = 0;
            while (cur < sub.size()) {
                size_t lpos = sub.find("\"line\"", cur);
                if (lpos == std::string::npos) break;
                size_t colon = sub.find(':', lpos + 6);
                if (colon == std::string::npos) break;
                size_t p = colon + 1;
                while (p < sub.size() && std::isspace(static_cast<unsigned char>(sub[p]))) ++p;
                size_t e = p;
                while (e < sub.size() && std::isdigit(static_cast<unsigned char>(sub[e]))) ++e;
                if (e > p) {
                    out.push_back(std::stoi(sub.substr(p, e - p)));
                }
                cur = e;
            }
            if (!out.empty()) return out;
        }
    }
    return extract_int_array(json, "lines");
}

[[maybe_unused]] std::string normalize_path(const std::string& p) {
    std::string out;
    out.reserve(p.size());
    for (unsigned char c : p) {
        if (c == '/') out.push_back('\\');
        else out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

[[maybe_unused]] std::string path_basename(const std::string& p) {
    size_t slash = p.find_last_of("\\/");
    return (slash == std::string::npos) ? p : p.substr(slash + 1);
}

[[maybe_unused]] std::string path_dirname(const std::string& p) {
    size_t slash = p.find_last_of("\\/");
    return (slash == std::string::npos) ? "" : p.substr(0, slash);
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

std::mutex g_dap_send_mtx;
int g_event_seq = 1;

void send_response(int req_seq, const std::string& command, bool success, const std::string& body_json = "{}") {
    std::lock_guard<std::mutex> lk(g_dap_send_mtx);
    std::ostringstream oss;
    oss << "{\"seq\":" << (g_event_seq++) << ",\"type\":\"response\",\"request_seq\":" << req_seq
        << ",\"success\":" << (success ? "true" : "false")
        << ",\"command\":\"" << json_escape(command) << "\",\"body\":" << body_json << "}";
    send_dap_message(oss.str());
}

[[maybe_unused]] void send_event(const std::string& event_name, const std::string& body_json = "{}") {
    std::lock_guard<std::mutex> lk(g_dap_send_mtx);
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
    using SymUnloadModule64Fn = BOOL (WINAPI*)(HANDLE, DWORD64);
    using SymGetLineFromName64Fn = BOOL (WINAPI*)(HANDLE, PCSTR, PCSTR, DWORD, PLONG, PIMAGEHLP_LINE64);
    using SymGetLineFromAddr64Fn = BOOL (WINAPI*)(HANDLE, DWORD64, PDWORD, PIMAGEHLP_LINE64);
    using SymFromAddrFn = BOOL (WINAPI*)(HANDLE, DWORD64, PDWORD64, PSYMBOL_INFO);
    using SymFromNameFn = BOOL (WINAPI*)(HANDLE, PCSTR, PSYMBOL_INFO);
    using StackWalk64Fn = BOOL (WINAPI*)(DWORD, HANDLE, HANDLE, LPSTACKFRAME64, PVOID,
                                         PREAD_PROCESS_MEMORY_ROUTINE64,
                                         PFUNCTION_TABLE_ACCESS_ROUTINE64,
                                         PGET_MODULE_BASE_ROUTINE64,
                                         PTRANSLATE_ADDRESS_ROUTINE64);
    using SymFunctionTableAccess64Fn = PVOID (WINAPI*)(HANDLE, DWORD64);
    using SymGetModuleBase64Fn = DWORD64 (WINAPI*)(HANDLE, DWORD64);
    using SymSetContextFn = BOOL (WINAPI*)(HANDLE, PIMAGEHLP_STACK_FRAME, PIMAGEHLP_CONTEXT);
    using SymEnumSymbolsFn = BOOL (WINAPI*)(HANDLE, ULONG64, PCSTR, PSYM_ENUMERATESYMBOLS_CALLBACK, PVOID);

    SymSetOptionsFn SymSetOptions = nullptr;
    SymInitializeWFn SymInitializeW = nullptr;
    SymCleanupFn SymCleanup = nullptr;
    SymLoadModule64Fn SymLoadModule64 = nullptr;
    SymUnloadModule64Fn SymUnloadModule64 = nullptr;
    SymGetLineFromName64Fn SymGetLineFromName64 = nullptr;
    SymGetLineFromAddr64Fn SymGetLineFromAddr64 = nullptr;
    SymFromAddrFn SymFromAddr = nullptr;
    SymFromNameFn SymFromName = nullptr;
    StackWalk64Fn StackWalk64 = nullptr;
    SymFunctionTableAccess64Fn SymFunctionTableAccess64 = nullptr;
    SymGetModuleBase64Fn SymGetModuleBase64 = nullptr;
    SymSetContextFn SymSetContext = nullptr;
    SymEnumSymbolsFn SymEnumSymbols = nullptr;

    bool load() {
        if (mod) return true;
        mod = LoadLibraryA("dbghelp.dll");
        if (!mod) return false;
        SymSetOptions = (SymSetOptionsFn)GetProcAddress(mod, "SymSetOptions");
        SymInitializeW = (SymInitializeWFn)GetProcAddress(mod, "SymInitializeW");
        SymCleanup = (SymCleanupFn)GetProcAddress(mod, "SymCleanup");
        SymLoadModule64 = (SymLoadModule64Fn)GetProcAddress(mod, "SymLoadModule64");
        SymUnloadModule64 = (SymUnloadModule64Fn)GetProcAddress(mod, "SymUnloadModule64");
        SymGetLineFromName64 = (SymGetLineFromName64Fn)GetProcAddress(mod, "SymGetLineFromName64");
        SymGetLineFromAddr64 = (SymGetLineFromAddr64Fn)GetProcAddress(mod, "SymGetLineFromAddr64");
        SymFromAddr = (SymFromAddrFn)GetProcAddress(mod, "SymFromAddr");
        SymFromName = (SymFromNameFn)GetProcAddress(mod, "SymFromName");
        StackWalk64 = (StackWalk64Fn)GetProcAddress(mod, "StackWalk64");
        SymFunctionTableAccess64 = (SymFunctionTableAccess64Fn)GetProcAddress(mod, "SymFunctionTableAccess64");
        SymGetModuleBase64 = (SymGetModuleBase64Fn)GetProcAddress(mod, "SymGetModuleBase64");
        SymSetContext = (SymSetContextFn)GetProcAddress(mod, "SymSetContext");
        SymEnumSymbols = (SymEnumSymbolsFn)GetProcAddress(mod, "SymEnumSymbols");
        return SymSetOptions && SymInitializeW && SymCleanup && SymLoadModule64 &&
               SymGetLineFromName64 && SymGetLineFromAddr64 && SymFromAddr;
    }
};

struct BreakpointEntry {
    int id = 0;
    DWORD64 addr = 0;
    BYTE orig_byte = 0;
    std::string file;
    int line = 0;
    bool active = false;
    bool is_exception_bp = false;
    std::string condition;
    int hit_target = 0;
    int hit_count = 0;
    std::string log_message;
};

struct StackFrameInfo {
    int id = 0;
    DWORD64 rip = 0;
    DWORD64 rsp = 0;
    DWORD64 rbp = 0;
    std::string func;
    std::string file;
    int line = 0;
};

enum class StepMode {
    None,
    StepIn,
    StepOver,
    StepOut
};

struct DbgFieldMeta {
    std::string name;
    std::string type_tag;
    size_t offset = 0;
};

struct DbgGlobalMeta {
    std::string name;
    std::string llvm_name;
    std::string type_tag;
};

bool extract_json_bool(const std::string& json, const std::string& key, bool& out) {
    std::string pat = "\"" + key + "\"";
    size_t pos = json.find(pat);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos + pat.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) ++pos;
    if (json.compare(pos, 4, "true") == 0) { out = true; return true; }
    if (json.compare(pos, 5, "false") == 0) { out = false; return true; }
    return false;
}

bool extract_json_string_array(const std::string& json, const std::string& key, std::vector<std::string>& out) {
    out.clear();
    std::string pat = "\"" + key + "\"";
    size_t pos = json.find(pat);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos + pat.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) ++pos;
    if (pos >= json.size() || json[pos] != '[') return false;
    ++pos;
    while (pos < json.size()) {
        while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == ',' || json[pos] == '\r' || json[pos] == '\n')) ++pos;
        if (pos >= json.size() || json[pos] == ']') return true;
        if (json[pos] != '"') return false;
        ++pos;
        std::string item;
        while (pos < json.size() && json[pos] != '"') {
            if (json[pos] == '\\' && pos + 1 < json.size()) {
                char e = json[++pos];
                if (e == 'n') item.push_back('\n');
                else if (e == 'r') item.push_back('\r');
                else if (e == 't') item.push_back('\t');
                else item.push_back(e);
                ++pos;
            } else {
                item.push_back(json[pos++]);
            }
        }
        if (pos < json.size() && json[pos] == '"') ++pos;
        out.push_back(std::move(item));
    }
    return true;
}

struct DbgVarNode {
    std::string type_tag;
    DWORD64 addr = 0;
};

struct DapVarItem {
    std::string name;
    std::string value;
    std::string type;
    int var_ref = 0;
};

struct DapState {
    std::unordered_map<std::string, std::vector<DbgFieldMeta>> dbg_classes;
    std::vector<DbgGlobalMeta> dbg_globals;
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> dbg_locals;
    std::unordered_map<int, DbgVarNode> var_nodes;
    int next_var_ref = 200000;
    bool stop_on_entry = false;
    bool pause_requested = false;
    bool live_reconfig_pending = false;
    bool auto_resume_after_reconfig = false;
    bool break_on_raised = false;
    DbgHelpApi dbg;
    HANDLE hProcess = nullptr;
    HANDLE hThread = nullptr;
    HANDLE hOutRead = nullptr;
    std::thread out_thread;
    DWORD pid = 0;
    DWORD64 main_mod_base = 0;
    DWORD tid = 0;
    bool running = false;
    bool sym_init = false;
    int next_bp_id = 1;
    std::vector<BreakpointEntry> bps;
    DWORD64 rearm_bp_addr = 0;
    DWORD64 temp_bp_addr = 0;
    BYTE temp_bp_orig = 0;
    bool temp_bp_active = false;
    std::vector<DWORD> threads;
    StepMode step_mode = StepMode::None;
    size_t step_start_depth = 0;
    DWORD step_thread_id = 0;
    int last_stop_line = -1;
    std::string last_stop_file;
    bool has_pending_event = false;
    DEBUG_EVENT pending_ev{};
    std::vector<StackFrameInfo> cached_frames;
};

std::wstring u8_to_w(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

bool patch_byte(HANDLE hProcess, DWORD64 addr, BYTE new_byte, BYTE& orig_byte) {
    if (!hProcess || addr == 0) return false;
    SIZE_T rd = 0;
    if (!ReadProcessMemory(hProcess, (LPCVOID)addr, &orig_byte, 1, &rd) || rd != 1) return false;
    SIZE_T wr = 0;
    if (!WriteProcessMemory(hProcess, (LPVOID)addr, &new_byte, 1, &wr) || wr != 1) return false;
    FlushInstructionCache(hProcess, (LPCVOID)addr, 1);
    return true;
}

bool unpatch_byte(HANDLE hProcess, DWORD64 addr, BYTE orig_byte) {
    if (!hProcess || addr == 0) return false;
    SIZE_T wr = 0;
    if (!WriteProcessMemory(hProcess, (LPVOID)addr, &orig_byte, 1, &wr) || wr != 1) return false;
    FlushInstructionCache(hProcess, (LPCVOID)addr, 1);
    return true;
}

bool patch_bp(DapState& st, BreakpointEntry& bp) {
    if (bp.active) return false;
    if (!patch_byte(st.hProcess, bp.addr, 0xCC, bp.orig_byte)) return false;
    bp.active = true;
    return true;
}

bool unpatch_bp(DapState& st, BreakpointEntry& bp) {
    if (!bp.active) return false;
    if (!unpatch_byte(st.hProcess, bp.addr, bp.orig_byte)) return false;
    bp.active = false;
    return true;
}

bool set_temp_bp(DapState& st, DWORD64 addr) {
    for (const auto& bp : st.bps) {
        if (bp.active && bp.addr == addr) {
            return false;
        }
    }
    if (st.temp_bp_active) {
        unpatch_byte(st.hProcess, st.temp_bp_addr, st.temp_bp_orig);
        st.temp_bp_active = false;
    }
    if (!patch_byte(st.hProcess, addr, 0xCC, st.temp_bp_orig)) return false;
    st.temp_bp_addr = addr;
    st.temp_bp_active = true;
    return true;
}

void clear_temp_bp(DapState& st) {
    if (st.temp_bp_active) {
        unpatch_byte(st.hProcess, st.temp_bp_addr, st.temp_bp_orig);
        st.temp_bp_active = false;
        st.temp_bp_addr = 0;
    }
}

void set_trap_flag(DWORD tid, bool enable) {
    HANDLE th = OpenThread(THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE, tid);
    if (!th) return;
    CONTEXT ctx{};
    ctx.ContextFlags = CONTEXT_CONTROL;
    if (GetThreadContext(th, &ctx)) {
        if (enable) ctx.EFlags |= 0x100;
        else ctx.EFlags &= ~0x100UL;
        SetThreadContext(th, &ctx);
    }
    CloseHandle(th);
}

void rewind_rip(DWORD tid, DWORD64 addr) {
    HANDLE th = OpenThread(THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE, tid);
    if (!th) return;
    CONTEXT ctx{};
    ctx.ContextFlags = CONTEXT_CONTROL;
    if (GetThreadContext(th, &ctx)) {
        ctx.Rip = addr;
        SetThreadContext(th, &ctx);
    }
    CloseHandle(th);
}

void query_location(DapState& st, DWORD64 addr, std::string& out_func, std::string& out_file, int& out_line) {
    out_func = "<unknown>";
    out_file.clear();
    out_line = 0;
    if (!st.sym_init || !st.hProcess || addr == 0) return;

    alignas(SYMBOL_INFO) char sym_buf[sizeof(SYMBOL_INFO) + 256]{};
    PSYMBOL_INFO sym = reinterpret_cast<PSYMBOL_INFO>(sym_buf);
    sym->SizeOfStruct = sizeof(SYMBOL_INFO);
    sym->MaxNameLen = 255;
    DWORD64 disp64 = 0;
    if (st.dbg.SymFromAddr(st.hProcess, addr, &disp64, sym)) {
        out_func = sym->Name;
    }

    IMAGEHLP_LINE64 ln{};
    ln.SizeOfStruct = sizeof(IMAGEHLP_LINE64);
    DWORD disp32 = 0;
    if (st.dbg.SymGetLineFromAddr64(st.hProcess, addr, &disp32, &ln) && ln.FileName) {
        DWORD lnum = ln.LineNumber;
        if (lnum != 0 && lnum != 0xFEEFEE && lnum != 0xF00F00) {
            out_file = ln.FileName;
            out_line = static_cast<int>(lnum);
        }
    }
}

std::vector<StackFrameInfo> capture_stack(DapState& st, DWORD tid, int max_frames = 64) {
    std::vector<StackFrameInfo> frames;
    if (!st.hProcess) return frames;
    HANDLE th = OpenThread(THREAD_GET_CONTEXT, FALSE, tid);
    if (!th) return frames;

    CONTEXT ctx{};
    ctx.ContextFlags = CONTEXT_FULL;
    if (!GetThreadContext(th, &ctx)) {
        CloseHandle(th);
        return frames;
    }

    if (st.dbg.StackWalk64 && st.dbg.SymFunctionTableAccess64 && st.dbg.SymGetModuleBase64) {
        STACKFRAME64 sf{};
        sf.AddrPC.Offset = ctx.Rip;
        sf.AddrPC.Mode = AddrModeFlat;
        sf.AddrFrame.Offset = ctx.Rbp;
        sf.AddrFrame.Mode = AddrModeFlat;
        sf.AddrStack.Offset = ctx.Rsp;
        sf.AddrStack.Mode = AddrModeFlat;

        CONTEXT walk_ctx = ctx;
        for (int i = 0; i < max_frames; ++i) {
            if (!st.dbg.StackWalk64(IMAGE_FILE_MACHINE_AMD64, st.hProcess, th, &sf, &walk_ctx,
                                    nullptr, st.dbg.SymFunctionTableAccess64, st.dbg.SymGetModuleBase64, nullptr)) {
                break;
            }
            if (sf.AddrPC.Offset == 0) break;
            StackFrameInfo info;
            info.id = i + 1;
            info.rip = sf.AddrPC.Offset;
            info.rsp = sf.AddrStack.Offset;
            info.rbp = sf.AddrFrame.Offset;
            DWORD64 query_addr = (i == 0) ? sf.AddrPC.Offset : (sf.AddrPC.Offset - 1);
            query_location(st, query_addr, info.func, info.file, info.line);
            frames.push_back(std::move(info));
        }
    }

    if (frames.empty()) {
        StackFrameInfo info;
        info.id = 1;
        info.rip = ctx.Rip;
        info.rsp = ctx.Rsp;
        info.rbp = ctx.Rbp;
        query_location(st, ctx.Rip, info.func, info.file, info.line);
        frames.push_back(std::move(info));
    }

    CloseHandle(th);
    return frames;
}

void stop_output_reader(DapState& st) {
    if (st.hOutRead) {
        CloseHandle(st.hOutRead);
        st.hOutRead = nullptr;
    }
    if (st.out_thread.joinable()) {
        st.out_thread.join();
    }
}

void emit_stopped(const char* reason, DWORD tid, const std::string& desc = "") {
    std::ostringstream oss;
    oss << "{\"reason\":\"" << reason << "\",\"threadId\":" << tid << ",\"allThreadsStopped\":true";
    if (!desc.empty()) {
        oss << ",\"description\":\"" << json_escape(desc) << "\"";
    }
    oss << "}";
    send_event("stopped", oss.str());
}

struct DapInputQueue {
    std::mutex mtx;
    std::condition_variable cv;
    std::deque<std::string> q;
    bool eof = false;

    void push(std::string m) {
        {
            std::lock_guard<std::mutex> lk(mtx);
            q.push_back(std::move(m));
        }
        cv.notify_one();
    }
    void mark_eof() {
        {
            std::lock_guard<std::mutex> lk(mtx);
            eof = true;
        }
        cv.notify_all();
    }
    bool pop(std::string& out) {
        std::unique_lock<std::mutex> lk(mtx);
        cv.wait(lk, [&]() { return !q.empty() || eof; });
        if (q.empty()) return false;
        out = std::move(q.front());
        q.pop_front();
        return true;
    }
    bool peek_command(std::string& out_cmd) {
        std::lock_guard<std::mutex> lk(mtx);
        if (q.empty()) return false;
        return extract_json_string(q.front(), "command", out_cmd);
    }
    bool try_pop(std::string& out) {
        std::lock_guard<std::mutex> lk(mtx);
        if (q.empty()) return false;
        out = std::move(q.front());
        q.pop_front();
        return true;
    }
};

struct BpSpec {
    int line = 0;
    std::string condition;
    int hit_target = 0;
    std::string log_message;
};

std::vector<BpSpec> extract_breakpoint_specs(const std::string& json) {
    std::vector<BpSpec> out;
    size_t pos = json.find("\"breakpoints\"");
    if (pos == std::string::npos) return out;
    size_t lb = json.find('[', pos);
    if (lb == std::string::npos) return out;
    size_t i = lb + 1;
    while (i < json.size()) {
        while (i < json.size() && json[i] != '{' && json[i] != ']') ++i;
        if (i >= json.size() || json[i] == ']') break;
        int depth = 0;
        size_t obj_start = i;
        bool in_str = false;
        while (i < json.size()) {
            char c = json[i++];
            if (in_str) {
                if (c == '\\' && i < json.size()) { ++i; continue; }
                if (c == '"') in_str = false;
            } else {
                if (c == '"') in_str = true;
                else if (c == '{') ++depth;
                else if (c == '}') {
                    --depth;
                    if (depth == 0) break;
                }
            }
        }
        std::string obj = json.substr(obj_start, i - obj_start);
        BpSpec sp;
        if (extract_json_int(obj, "line", sp.line) && sp.line > 0) {
            extract_json_string(obj, "condition", sp.condition);
            std::string hc;
            if (extract_json_string(obj, "hitCondition", hc) && !hc.empty()) {
                sp.hit_target = std::atoi(hc.c_str());
            }
            extract_json_string(obj, "logMessage", sp.log_message);
            out.push_back(std::move(sp));
        }
    }
    return out;
}

std::string dap_trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::vector<DapVarItem> collect_locals(DapState& st, const StackFrameInfo& frame);
std::vector<DapVarItem> collect_globals(DapState& st);

bool eval_bp_condition(DapState& st, DWORD tid, const std::string& cond_raw) {
    std::string cond = dap_trim(cond_raw);
    if (cond.empty()) return true;
    auto frames = capture_stack(st, tid, 4);
    std::unordered_map<std::string, std::string> vals;
    for (const auto& g : collect_globals(st)) vals[g.name] = g.value;
    if (!frames.empty()) {
        for (const auto& lv : collect_locals(st, frames[0])) vals[lv.name] = lv.value;
    }
    auto resolve_tok = [&](const std::string& tok) -> std::string {
        std::string t = dap_trim(tok);
        auto it = vals.find(t);
        if (it != vals.end()) return it->second;
        return t;
    };
    auto strip_quotes = [](std::string s) -> std::string {
        if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\''))) {
            return s.substr(1, s.size() - 2);
        }
        return s;
    };
    auto parse_num = [](const std::string& s, double& out) -> bool {
        try {
            size_t idx = 0;
            out = std::stod(s, &idx);
            return idx == s.size() || (idx < s.size() && s[idx] == ' ');
        } catch (...) {
            return false;
        }
    };
    const char* ops[] = {"==", "!=", ">=", "<=", ">", "<"};
    for (const char* op : ops) {
        size_t pos = cond.find(op);
        if (pos != std::string::npos) {
            std::string lhs = resolve_tok(cond.substr(0, pos));
            std::string rhs = resolve_tok(cond.substr(pos + std::strlen(op)));
            double ln = 0.0, rn = 0.0;
            if (parse_num(lhs, ln) && parse_num(rhs, rn)) {
                if (std::strcmp(op, "==") == 0) return ln == rn;
                if (std::strcmp(op, "!=") == 0) return ln != rn;
                if (std::strcmp(op, ">=") == 0) return ln >= rn;
                if (std::strcmp(op, "<=") == 0) return ln <= rn;
                if (std::strcmp(op, ">") == 0) return ln > rn;
                if (std::strcmp(op, "<") == 0) return ln < rn;
            }
            std::string ls = strip_quotes(lhs);
            std::string rs = strip_quotes(rhs);
            if (std::strcmp(op, "==") == 0) return ls == rs;
            if (std::strcmp(op, "!=") == 0) return ls != rs;
            if (std::strcmp(op, ">=") == 0) return ls >= rs;
            if (std::strcmp(op, "<=") == 0) return ls <= rs;
            if (std::strcmp(op, ">") == 0) return ls > rs;
            if (std::strcmp(op, "<") == 0) return ls < rs;
        }
    }
    std::string v = strip_quotes(resolve_tok(cond));
    return !v.empty() && v != "0" && v != "False" && v != "false" && v != "None" && v != "<unavailable>";
}

void run_until_stop(DapState& st, DapInputQueue& iq) {
    while (st.running) {
        if (st.has_pending_event) {
            ContinueDebugEvent(st.pending_ev.dwProcessId, st.pending_ev.dwThreadId, DBG_CONTINUE);
            st.has_pending_event = false;
        }
        DEBUG_EVENT ev{};
        if (!WaitForDebugEvent(&ev, 25)) {
            if (GetLastError() == ERROR_SEM_TIMEOUT) {
                std::string qcmd;
                if (iq.peek_command(qcmd)) {
                    if (qcmd == "pause") {
                        std::string pmsg;
                        if (iq.try_pop(pmsg)) {
                            int pseq = 1;
                            extract_json_int(pmsg, "seq", pseq);
                            send_response(pseq, "pause", true, "{}");
                            st.pause_requested = true;
                            if (st.hProcess) DebugBreakProcess(st.hProcess);
                        }
                    } else if (qcmd == "terminate" || qcmd == "disconnect") {
                        break;
                    } else if (qcmd == "setBreakpoints" || qcmd == "setExceptionBreakpoints") {
                        st.live_reconfig_pending = true;
                        if (st.hProcess) DebugBreakProcess(st.hProcess);
                    }
                }
                continue;
            }
            break;
        }

        if (ev.dwDebugEventCode == CREATE_THREAD_DEBUG_EVENT) {
            st.threads.push_back(ev.dwThreadId);
        } else if (ev.dwDebugEventCode == EXIT_THREAD_DEBUG_EVENT) {
            st.threads.erase(std::remove(st.threads.begin(), st.threads.end(), ev.dwThreadId), st.threads.end());
        } else if (ev.dwDebugEventCode == LOAD_DLL_DEBUG_EVENT) {
            if (st.sym_init && ev.u.LoadDll.lpBaseOfDll) {
                st.dbg.SymLoadModule64(st.hProcess, ev.u.LoadDll.hFile, nullptr, nullptr,
                                       (DWORD64)ev.u.LoadDll.lpBaseOfDll, 0);
            }
            if (ev.u.LoadDll.hFile) CloseHandle(ev.u.LoadDll.hFile);
        } else if (ev.dwDebugEventCode == UNLOAD_DLL_DEBUG_EVENT) {
            if (st.sym_init && st.dbg.SymUnloadModule64 && ev.u.UnloadDll.lpBaseOfDll) {
                st.dbg.SymUnloadModule64(st.hProcess, (DWORD64)ev.u.UnloadDll.lpBaseOfDll);
            }
        } else if (ev.dwDebugEventCode == EXIT_PROCESS_DEBUG_EVENT) {
            DWORD exit_code = ev.u.ExitProcess.dwExitCode;
            st.running = false;
            ContinueDebugEvent(ev.dwProcessId, ev.dwThreadId, DBG_CONTINUE);
            send_event("terminated", "{}");
            std::ostringstream oss;
            oss << "{\"exitCode\":" << exit_code << "}";
            send_event("exited", oss.str());
            break;
        } else if (ev.dwDebugEventCode == EXCEPTION_DEBUG_EVENT) {
            DWORD code = ev.u.Exception.ExceptionRecord.ExceptionCode;
            DWORD64 ex_addr = (DWORD64)ev.u.Exception.ExceptionRecord.ExceptionAddress;

            if (code == EXCEPTION_BREAKPOINT) {
                if (st.temp_bp_active && ex_addr == st.temp_bp_addr) {
                    clear_temp_bp(st);
                    rewind_rip(ev.dwThreadId, ex_addr);
                    std::string fn, fl;
                    int ln = 0;
                    query_location(st, ex_addr, fn, fl, ln);
                    bool same_line = (ln == 0) ||
                                     (ln == st.last_stop_line &&
                                      normalize_path(fl) == normalize_path(st.last_stop_file));
                    if (st.step_mode == StepMode::StepOver && same_line) {
                        set_trap_flag(ev.dwThreadId, true);
                        ContinueDebugEvent(ev.dwProcessId, ev.dwThreadId, DBG_CONTINUE);
                        continue;
                    }
                    st.pending_ev = ev;
                    st.has_pending_event = true;
                    st.step_mode = StepMode::None;
                    st.step_thread_id = 0;
                    st.last_stop_file = fl;
                    st.last_stop_line = ln;
                    emit_stopped("step", ev.dwThreadId);
                    break;
                }

                if (st.pause_requested) {
                    st.pause_requested = false;
                    clear_temp_bp(st);
                    st.pending_ev = ev;
                    st.has_pending_event = true;
                    st.step_mode = StepMode::None;
                    st.step_thread_id = 0;
                    std::string fn, fl;
                    int ln = 0;
                    query_location(st, ex_addr, fn, fl, ln);
                    st.last_stop_file = fl;
                    st.last_stop_line = ln;
                    emit_stopped("pause", ev.dwThreadId);
                    break;
                }
                if (st.live_reconfig_pending) {
                    st.live_reconfig_pending = false;
                    st.auto_resume_after_reconfig = true;
                    st.pending_ev = ev;
                    st.has_pending_event = true;
                    break;
                }

                BreakpointEntry* hit_bp = nullptr;
                for (auto& bp : st.bps) {
                    if (bp.active && bp.addr == ex_addr) {
                        unpatch_bp(st, bp);
                        rewind_rip(ev.dwThreadId, ex_addr);
                        st.rearm_bp_addr = ex_addr;
                        hit_bp = &bp;
                        break;
                    }
                }
                if (hit_bp) {
                    hit_bp->hit_count++;
                    bool should_stop = true;
                    if (hit_bp->hit_target > 0 && hit_bp->hit_count < hit_bp->hit_target) {
                        should_stop = false;
                    }
                    if (should_stop && !hit_bp->condition.empty()) {
                        if (!eval_bp_condition(st, ev.dwThreadId, hit_bp->condition)) {
                            should_stop = false;
                        }
                    }
                    if (should_stop && !hit_bp->log_message.empty()) {
                        send_event("output", "{\"category\":\"console\",\"output\":\"" + json_escape(hit_bp->log_message + "\n") + "\"}");
                        should_stop = false;
                    }
                    if (!should_stop) {
                        set_trap_flag(ev.dwThreadId, true);
                        ContinueDebugEvent(ev.dwProcessId, ev.dwThreadId, DBG_CONTINUE);
                        continue;
                    }
                    clear_temp_bp(st);
                    st.pending_ev = ev;
                    st.has_pending_event = true;
                    st.step_mode = StepMode::None;
                    st.step_thread_id = 0;
                    std::string fn, fl;
                    int ln = 0;
                    query_location(st, ex_addr, fn, fl, ln);
                    st.last_stop_file = fl;
                    st.last_stop_line = ln;
                    if (hit_bp->is_exception_bp) {
                        emit_stopped("exception", ev.dwThreadId, "NewPy raised exception");
                    } else {
                        emit_stopped("breakpoint", ev.dwThreadId);
                    }
                    break;
                }
            } else if (code == EXCEPTION_SINGLE_STEP) {
                if (st.rearm_bp_addr != 0) {
                    for (auto& bp : st.bps) {
                        if (bp.addr == st.rearm_bp_addr && !bp.active) {
                            patch_bp(st, bp);
                            break;
                        }
                    }
                    st.rearm_bp_addr = 0;
                    if (st.step_mode == StepMode::None) {
                        ContinueDebugEvent(ev.dwProcessId, ev.dwThreadId, DBG_CONTINUE);
                        continue;
                    }
                }

                if (st.step_mode != StepMode::None &&
                    (st.step_thread_id == 0 || ev.dwThreadId == st.step_thread_id)) {
                    std::string fn, fl;
                    int ln = 0;
                    query_location(st, ex_addr, fn, fl, ln);

                    if (st.step_mode == StepMode::StepOver && st.step_start_depth > 0) {
                        auto frames = capture_stack(st, ev.dwThreadId, 64);
                        if (frames.size() > st.step_start_depth) {
                            if (frames.size() >= 2 && frames[1].rip != 0 && set_temp_bp(st, frames[1].rip)) {
                                ContinueDebugEvent(ev.dwProcessId, ev.dwThreadId, DBG_CONTINUE);
                                continue;
                            }
                            set_trap_flag(ev.dwThreadId, true);
                            ContinueDebugEvent(ev.dwProcessId, ev.dwThreadId, DBG_CONTINUE);
                            continue;
                        }
                    }

                    bool line_changed = (ln > 0) &&
                                        (ln != st.last_stop_line ||
                                         normalize_path(fl) != normalize_path(st.last_stop_file));
                    if (line_changed) {
                        st.pending_ev = ev;
                        st.has_pending_event = true;
                        st.step_mode = StepMode::None;
                        st.step_thread_id = 0;
                        st.last_stop_file = fl;
                        st.last_stop_line = ln;
                        emit_stopped("step", ev.dwThreadId);
                        break;
                    }
                    set_trap_flag(ev.dwThreadId, true);
                }
            } else {
                if (!ev.u.Exception.dwFirstChance) {
                    st.pending_ev = ev;
                    st.has_pending_event = true;
                    st.step_mode = StepMode::None;
                    char buf[64];
                    std::snprintf(buf, sizeof(buf), "Unhandled exception 0x%08lx", (unsigned long)code);
                    emit_stopped("exception", ev.dwThreadId, buf);
                    break;
                }
                ContinueDebugEvent(ev.dwProcessId, ev.dwThreadId, DBG_EXCEPTION_NOT_HANDLED);
                continue;
            }
        }
        ContinueDebugEvent(ev.dwProcessId, ev.dwThreadId, DBG_CONTINUE);
    }
}

void load_npdbg_sidecar(DapState& st, const std::string& exe_path) {
    st.dbg_classes.clear();
    st.dbg_globals.clear();
    st.dbg_locals.clear();
    std::ifstream in(exe_path + ".npdbg");
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        std::vector<std::string> parts;
        size_t start = 0;
        while (true) {
            size_t tab = line.find('\t', start);
            if (tab == std::string::npos) {
                parts.push_back(line.substr(start));
                break;
            }
            parts.push_back(line.substr(start, tab - start));
            start = tab + 1;
        }
        if (parts.size() >= 5 && parts[0] == "C") {
            DbgFieldMeta fm;
            fm.name = parts[2];
            fm.type_tag = parts[3];
            fm.offset = static_cast<size_t>(std::stoull(parts[4]));
            st.dbg_classes[parts[1]].push_back(std::move(fm));
        } else if (parts.size() >= 4 && parts[0] == "G") {
            DbgGlobalMeta gm{parts[1], parts[2], parts[3]};
            st.dbg_globals.push_back(std::move(gm));
        } else if (parts.size() >= 4 && parts[0] == "L") {
            st.dbg_locals[parts[1]][parts[2]] = parts[3];
        }
    }
}

std::string format_sym_value(DapState& st, DWORD64 addr, ULONG sz);

std::string lookup_local_type(const DapState& st, const std::string& func_name, const std::string& var_name) {
    auto it = st.dbg_locals.find(func_name);
    if (it != st.dbg_locals.end()) {
        auto vit = it->second.find(var_name);
        if (vit != it->second.end()) return vit->second;
    }
    return "";
}

std::string format_typed_value(DapState& st, const std::string& type_tag, DWORD64 addr, int depth = 0) {
    if (addr == 0 || !st.hProcess) return "<unavailable>";
    if (type_tag.empty()) return format_sym_value(st, addr, 8);

    if (type_tag == "bool") {
        uint8_t b = 0;
        SIZE_T rd = 0;
        if (ReadProcessMemory(st.hProcess, (LPCVOID)addr, &b, 1, &rd) && rd == 1) {
            return b ? "True" : "False";
        }
        return "<unavailable>";
    }
    if (type_tag == "int") {
        int64_t v = 0;
        SIZE_T rd = 0;
        if (ReadProcessMemory(st.hProcess, (LPCVOID)addr, &v, 8, &rd) && rd == 8) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%lld", (long long)v);
            return buf;
        }
        return "<unavailable>";
    }
    if (type_tag == "float") {
        double d = 0.0;
        SIZE_T rd = 0;
        if (ReadProcessMemory(st.hProcess, (LPCVOID)addr, &d, 8, &rd) && rd == 8) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%.6g", d);
            std::string s(buf);
            if (s.find('.') == std::string::npos && s.find('e') == std::string::npos &&
                s.find('E') == std::string::npos && s != "nan" && s != "inf" && s != "-inf") {
                s += ".0";
            }
            return s;
        }
        return "<unavailable>";
    }
    if (type_tag == "str") {
        uint64_t ptr = 0;
        SIZE_T rd = 0;
        if (!ReadProcessMemory(st.hProcess, (LPCVOID)addr, &ptr, 8, &rd) || rd != 8) return "<unavailable>";
        if (ptr == 0) return "None";
        char sbuf[129]{};
        SIZE_T srd = 0;
        if (!ReadProcessMemory(st.hProcess, (LPCVOID)ptr, sbuf, 128, &srd) || srd == 0) {
            char pbuf[32];
            std::snprintf(pbuf, sizeof(pbuf), "str@0x%llx", (unsigned long long)ptr);
            return pbuf;
        }
        sbuf[srd] = '\0';
        std::string out = "\"";
        for (size_t i = 0; i < srd && sbuf[i] != '\0'; ++i) {
            unsigned char ch = static_cast<unsigned char>(sbuf[i]);
            if (ch == '\n') out += "\\n";
            else if (ch == '\r') out += "\\r";
            else if (ch == '\t') out += "\\t";
            else if (ch == '\"') out += "\\\"";
            else if (ch >= 32 && ch < 127) out.push_back(static_cast<char>(ch));
            else out.push_back('?');
        }
        out += "\"";
        return out;
    }
    if (type_tag == "list" || type_tag.rfind("list:", 0) == 0) {
        std::string elem_tag = (type_tag.size() > 5) ? type_tag.substr(5) : "int";
        uint64_t ptr = 0;
        SIZE_T rd = 0;
        if (!ReadProcessMemory(st.hProcess, (LPCVOID)addr, &ptr, 8, &rd) || rd != 8) return "<unavailable>";
        if (ptr == 0) return "None";
        uint64_t data_ptr = 0;
        int64_t len = 0;
        if (!ReadProcessMemory(st.hProcess, (LPCVOID)ptr, &data_ptr, 8, &rd) || rd != 8 ||
            !ReadProcessMemory(st.hProcess, (LPCVOID)(ptr + 8), &len, 8, &rd) || rd != 8 ||
            len < 0 || len > 100000000) {
            char pbuf[32];
            std::snprintf(pbuf, sizeof(pbuf), "list@0x%llx", (unsigned long long)ptr);
            return pbuf;
        }
        if (depth >= 2 || data_ptr == 0) {
            return "list(len=" + std::to_string(len) + ")";
        }
        std::string out = "[";
        int64_t show_n = (len < 6) ? len : 6;
        for (int64_t i = 0; i < show_n; ++i) {
            if (i > 0) out += ", ";
            out += format_typed_value(st, elem_tag, data_ptr + static_cast<uint64_t>(i) * 8, depth + 1);
        }
        if (len > show_n) {
            out += ", ... (len=" + std::to_string(len) + ")";
        }
        out += "]";
        return out;
    }
    if (type_tag == "dict" || type_tag.rfind("dict:", 0) == 0) {
        std::string key_tag = "str";
        std::string val_tag = "int";
        if (type_tag.size() > 5) {
            std::string rest = type_tag.substr(5);
            size_t bar = rest.find('|');
            if (bar != std::string::npos) {
                key_tag = rest.substr(0, bar);
                val_tag = rest.substr(bar + 1);
            }
        }
        uint64_t ptr = 0;
        SIZE_T rd = 0;
        if (!ReadProcessMemory(st.hProcess, (LPCVOID)addr, &ptr, 8, &rd) || rd != 8) return "<unavailable>";
        if (ptr == 0) return "None";
        uint64_t entries_ptr = 0;
        int64_t entries_len = 0;
        int64_t count = 0;
        if (!ReadProcessMemory(st.hProcess, (LPCVOID)(ptr + 8), &entries_ptr, 8, &rd) || rd != 8 ||
            !ReadProcessMemory(st.hProcess, (LPCVOID)(ptr + 16), &entries_len, 8, &rd) || rd != 8 ||
            !ReadProcessMemory(st.hProcess, (LPCVOID)(ptr + 32), &count, 8, &rd) || rd != 8 ||
            entries_len < 0 || entries_len > 100000000 || count < 0 || count > 100000000) {
            char pbuf[32];
            std::snprintf(pbuf, sizeof(pbuf), "dict@0x%llx", (unsigned long long)ptr);
            return pbuf;
        }
        if (depth >= 2 || entries_ptr == 0) {
            return "dict(len=" + std::to_string(count) + ")";
        }
        std::string out = "{";
        int shown = 0;
        int64_t scan_limit = (entries_len < 64) ? entries_len : 64;
        for (int64_t i = 0; i < scan_limit && shown < 6; ++i) {
            uint64_t ent_addr = entries_ptr + static_cast<uint64_t>(i) * 24;
            uint8_t del = 0;
            if (!ReadProcessMemory(st.hProcess, (LPCVOID)(ent_addr + 16), &del, 1, &rd) || rd != 1) break;
            if (del != 0) continue;
            if (shown > 0) out += ", ";
            out += format_typed_value(st, key_tag, ent_addr, depth + 1);
            out += ": ";
            out += format_typed_value(st, val_tag, ent_addr + 8, depth + 1);
            shown++;
        }
        if (count > shown) {
            out += ", ... (len=" + std::to_string(count) + ")";
        }
        out += "}";
        return out;
    }
    if (type_tag.rfind("class:", 0) == 0) {
        std::string cls_name = type_tag.substr(6);
        uint64_t obj = 0;
        SIZE_T rd = 0;
        if (!ReadProcessMemory(st.hProcess, (LPCVOID)addr, &obj, 8, &rd) || rd != 8) return "<unavailable>";
        if (obj == 0) return "None";
        auto cit = st.dbg_classes.find(cls_name);
        if (cit == st.dbg_classes.end() || depth >= 2) {
            char pbuf[64];
            std::snprintf(pbuf, sizeof(pbuf), "%s@0x%llx", cls_name.c_str(), (unsigned long long)obj);
            return pbuf;
        }
        std::string out = cls_name + "(";
        for (size_t i = 0; i < cit->second.size(); ++i) {
            if (i > 0) out += ", ";
            const auto& f = cit->second[i];
            out += f.name + "=" + format_typed_value(st, f.type_tag, obj + f.offset, depth + 1);
        }
        out += ")";
        return out;
    }
    return format_sym_value(st, addr, 8);
}

bool is_expandable_type(const std::string& type_tag) {
    return type_tag == "list" || type_tag.rfind("list:", 0) == 0 ||
           type_tag == "dict" || type_tag.rfind("dict:", 0) == 0 ||
           type_tag.rfind("class:", 0) == 0;
}

int alloc_var_ref(DapState& st, const std::string& type_tag, DWORD64 addr) {
    if (addr == 0 || !is_expandable_type(type_tag)) return 0;
    uint64_t ptr = 0;
    SIZE_T rd = 0;
    if (!st.hProcess || !ReadProcessMemory(st.hProcess, (LPCVOID)addr, &ptr, 8, &rd) || rd != 8 || ptr == 0) {
        return 0;
    }
    int ref = st.next_var_ref++;
    st.var_nodes[ref] = DbgVarNode{type_tag, addr};
    return ref;
}

std::vector<DapVarItem> collect_var_children(DapState& st, const DbgVarNode& node) {
    std::vector<DapVarItem> out;
    if (!st.hProcess || node.addr == 0) return out;
    const std::string& tt = node.type_tag;
    SIZE_T rd = 0;
    if (tt.rfind("class:", 0) == 0) {
        std::string cls_name = tt.substr(6);
        auto cit = st.dbg_classes.find(cls_name);
        if (cit == st.dbg_classes.end()) return out;
        uint64_t obj = 0;
        if (!ReadProcessMemory(st.hProcess, (LPCVOID)node.addr, &obj, 8, &rd) || rd != 8 || obj == 0) return out;
        for (const auto& f : cit->second) {
            DWORD64 faddr = obj + f.offset;
            DapVarItem item;
            item.name = f.name;
            item.value = format_typed_value(st, f.type_tag, faddr, 1);
            item.type = f.type_tag;
            item.var_ref = alloc_var_ref(st, f.type_tag, faddr);
            out.push_back(std::move(item));
        }
        return out;
    }
    if (tt == "list" || tt.rfind("list:", 0) == 0) {
        std::string elem_tag = (tt.size() > 5) ? tt.substr(5) : "int";
        uint64_t lptr = 0, dptr = 0;
        int64_t len = 0;
        if (!ReadProcessMemory(st.hProcess, (LPCVOID)node.addr, &lptr, 8, &rd) || rd != 8 || lptr == 0) return out;
        if (!ReadProcessMemory(st.hProcess, (LPCVOID)lptr, &dptr, 8, &rd) || rd != 8 || dptr == 0) return out;
        if (!ReadProcessMemory(st.hProcess, (LPCVOID)(lptr + 8), &len, 8, &rd) || rd != 8 || len < 0 || len > 100000000) return out;
        int64_t lim = (len < 64) ? len : 64;
        for (int64_t i = 0; i < lim; ++i) {
            DWORD64 eaddr = dptr + static_cast<uint64_t>(i) * 8;
            DapVarItem item;
            item.name = "[" + std::to_string(i) + "]";
            item.value = format_typed_value(st, elem_tag, eaddr, 1);
            item.type = elem_tag;
            item.var_ref = alloc_var_ref(st, elem_tag, eaddr);
            out.push_back(std::move(item));
        }
        return out;
    }
    if (tt == "dict" || tt.rfind("dict:", 0) == 0) {
        std::string key_tag = "str", val_tag = "int";
        if (tt.size() > 5) {
            std::string rest = tt.substr(5);
            size_t bar = rest.find('|');
            if (bar != std::string::npos) {
                key_tag = rest.substr(0, bar);
                val_tag = rest.substr(bar + 1);
            }
        }
        uint64_t dptr = 0, entries_ptr = 0;
        int64_t entries_len = 0;
        if (!ReadProcessMemory(st.hProcess, (LPCVOID)node.addr, &dptr, 8, &rd) || rd != 8 || dptr == 0) return out;
        if (!ReadProcessMemory(st.hProcess, (LPCVOID)(dptr + 8), &entries_ptr, 8, &rd) || rd != 8 || entries_ptr == 0) return out;
        if (!ReadProcessMemory(st.hProcess, (LPCVOID)(dptr + 16), &entries_len, 8, &rd) || rd != 8 || entries_len < 0 || entries_len > 100000000) return out;
        int64_t scan_lim = (entries_len < 256) ? entries_len : 256;
        int shown = 0;
        for (int64_t i = 0; i < scan_lim && shown < 64; ++i) {
            uint64_t ent_addr = entries_ptr + static_cast<uint64_t>(i) * 24;
            uint8_t del = 0;
            if (!ReadProcessMemory(st.hProcess, (LPCVOID)(ent_addr + 16), &del, 1, &rd) || rd != 1) break;
            if (del != 0) continue;
            DapVarItem item;
            item.name = format_typed_value(st, key_tag, ent_addr, 1);
            item.value = format_typed_value(st, val_tag, ent_addr + 8, 1);
            item.type = val_tag;
            item.var_ref = alloc_var_ref(st, val_tag, ent_addr + 8);
            out.push_back(std::move(item));
            shown++;
        }
        return out;
    }
    return out;
}

struct EnumLocalsCtx {
    DapState* st;
    const StackFrameInfo* frame;
    std::vector<DapVarItem> vars;
    std::unordered_map<std::string, DWORD64> addrs;
};

BOOL CALLBACK enum_locals_cb(PSYMBOL_INFO pSymInfo, ULONG /*SymbolSize*/, PVOID UserContext) {
    auto* ctx = static_cast<EnumLocalsCtx*>(UserContext);
    if (!pSymInfo || !pSymInfo->NameLen) return TRUE;
    std::string name(pSymInfo->Name, pSymInfo->NameLen);

    DWORD64 addr = 0;
    if (pSymInfo->Flags & SYMFLAG_REGREL) {
        // x64 CV_AMD64_RBP = 334, CV_AMD64_RSP = 335
        DWORD64 base = (pSymInfo->Register == 335) ? ctx->frame->rsp : ctx->frame->rbp;
        addr = static_cast<DWORD64>(static_cast<int64_t>(base) + static_cast<int64_t>(pSymInfo->Address));
    } else if (pSymInfo->Flags & SYMFLAG_LOCAL) {
        addr = pSymInfo->Address;
    } else if (pSymInfo->Address != 0) {
        addr = pSymInfo->Address;
    }

    if (addr != 0) ctx->addrs[name] = addr;
    std::string ttag = ctx->frame ? lookup_local_type(*ctx->st, ctx->frame->func, name) : "";
    DapVarItem item;
    item.name = std::move(name);
    item.value = !ttag.empty()
        ? format_typed_value(*ctx->st, ttag, addr)
        : format_sym_value(*ctx->st, addr, pSymInfo->Size);
    item.type = ttag;
    item.var_ref = !ttag.empty() ? alloc_var_ref(*ctx->st, ttag, addr) : 0;
    ctx->vars.push_back(std::move(item));
    return TRUE;
}

std::vector<DapVarItem> collect_locals(DapState& st, const StackFrameInfo& frame) {
    EnumLocalsCtx ctx{&st, &frame, {}, {}};
    if (!st.sym_init || !st.hProcess || !st.dbg.SymSetContext || !st.dbg.SymEnumSymbols || frame.rip == 0) {
        return ctx.vars;
    }
    IMAGEHLP_STACK_FRAME sf{};
    sf.InstructionOffset = frame.rip;
    if (st.dbg.SymSetContext(st.hProcess, &sf, nullptr)) {
        st.dbg.SymEnumSymbols(st.hProcess, 0, nullptr, enum_locals_cb, &ctx);
    }
    return ctx.vars;
}

std::string format_sym_value(DapState& st, DWORD64 addr, ULONG sz) {
    if (addr == 0 || !st.hProcess) return "<unavailable>";
    uint64_t raw = 0;
    if (sz == 0 || sz > 8) sz = 8;
    SIZE_T rd = 0;
    if (!ReadProcessMemory(st.hProcess, (LPCVOID)addr, &raw, sz, &rd) || rd != sz) {
        return "<unavailable>";
    }
    char buf[64];
    if (sz == 1) {
        std::snprintf(buf, sizeof(buf), "%u (0x%02x)", (unsigned)(raw & 0xFF), (unsigned)(raw & 0xFF));
    } else if (sz == 4) {
        int32_t v32 = static_cast<int32_t>(raw & 0xFFFFFFFFULL);
        std::snprintf(buf, sizeof(buf), "%d (0x%x)", v32, (unsigned)v32);
    } else {
        int64_t v64 = static_cast<int64_t>(raw);
        std::snprintf(buf, sizeof(buf), "%lld (0x%llx)", (long long)v64, (unsigned long long)raw);
    }
    return buf;
}

BOOL CALLBACK enum_globals_cb(PSYMBOL_INFO pSymInfo, ULONG /*SymbolSize*/, PVOID UserContext) {
    auto* ctx = static_cast<EnumLocalsCtx*>(UserContext);
    if (!pSymInfo || !pSymInfo->NameLen || pSymInfo->Address == 0) return TRUE;
    std::string name(pSymInfo->Name, pSymInfo->NameLen);
    if (name.rfind("np_glob_", 0) == 0) {
        name = name.substr(8);
    }
    ctx->vars.push_back(DapVarItem{std::move(name), format_sym_value(*ctx->st, pSymInfo->Address, pSymInfo->Size), "", 0});
    return TRUE;
}

DWORD64 resolve_global_addr(DapState& st, const std::string& name, const std::string& llvm_name) {
    if (!st.sym_init || !st.hProcess || !st.dbg.SymFromName) return 0;
    alignas(SYMBOL_INFO) char sym_buf[sizeof(SYMBOL_INFO) + 256]{};
    PSYMBOL_INFO sym = reinterpret_cast<PSYMBOL_INFO>(sym_buf);
    sym->SizeOfStruct = sizeof(SYMBOL_INFO);
    sym->MaxNameLen = 255;
    if (st.dbg.SymFromName(st.hProcess, name.c_str(), sym) && sym->Address != 0) {
        return sym->Address;
    }
    if (!llvm_name.empty() && st.dbg.SymFromName(st.hProcess, llvm_name.c_str(), sym) && sym->Address != 0) {
        return sym->Address;
    }
    return 0;
}

std::vector<DapVarItem> collect_globals(DapState& st) {
    std::vector<DapVarItem> out;
    if (!st.sym_init || !st.hProcess) return out;
    if (!st.dbg_globals.empty()) {
        for (const auto& g : st.dbg_globals) {
            DWORD64 addr = resolve_global_addr(st, g.name, g.llvm_name);
            if (addr != 0) {
                out.push_back(DapVarItem{g.name, format_typed_value(st, g.type_tag, addr), g.type_tag, alloc_var_ref(st, g.type_tag, addr)});
            }
        }
        return out;
    }
    if (!st.dbg.SymEnumSymbols || st.main_mod_base == 0) return out;
    EnumLocalsCtx ctx{&st, nullptr, {}, {}};
    st.dbg.SymEnumSymbols(st.hProcess, st.main_mod_base, "np_glob_*", enum_globals_cb, &ctx);
    return ctx.vars;
}

std::vector<std::pair<std::string, std::string>> collect_registers(DapState& st) {
    std::vector<std::pair<std::string, std::string>> regs;
    if (!st.has_pending_event) return regs;
    HANDLE th = OpenThread(THREAD_GET_CONTEXT, FALSE, st.pending_ev.dwThreadId);
    if (!th) return regs;
    CONTEXT ctx{};
    ctx.ContextFlags = CONTEXT_INTEGER | CONTEXT_CONTROL;
    if (GetThreadContext(th, &ctx)) {
        auto add_reg = [&](const char* name, DWORD64 val) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "0x%llx", (unsigned long long)val);
            regs.emplace_back(name, buf);
        };
        add_reg("RIP", ctx.Rip);
        add_reg("RSP", ctx.Rsp);
        add_reg("RBP", ctx.Rbp);
        add_reg("RAX", ctx.Rax);
        add_reg("RBX", ctx.Rbx);
        add_reg("RCX", ctx.Rcx);
        add_reg("RDX", ctx.Rdx);
        add_reg("RSI", ctx.Rsi);
        add_reg("RDI", ctx.Rdi);
        add_reg("R8", ctx.R8);
        add_reg("R9", ctx.R9);
        add_reg("R10", ctx.R10);
        add_reg("R11", ctx.R11);
        add_reg("R12", ctx.R12);
        add_reg("R13", ctx.R13);
        add_reg("R14", ctx.R14);
        add_reg("R15", ctx.R15);
        add_reg("RFLAGS", ctx.EFlags);
    }
    CloseHandle(th);
    return regs;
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
    DapInputQueue iq;
    std::thread reader_thread([&iq]() {
        std::string incoming;
        while (read_dap_message(incoming)) {
            iq.push(std::move(incoming));
        }
        iq.mark_eof();
    });
    reader_thread.detach();

    std::string msg;
    while (iq.pop(msg)) {
        std::string cmd;
        extract_json_string(msg, "command", cmd);
        int req_seq = 1;
        extract_json_int(msg, "seq", req_seq);

        if (cmd == "initialize") {
            send_response(req_seq, cmd, true,
                          "{\"supportsConfigurationDoneRequest\":true,\"supportsTerminateRequest\":true,\"supportsEvaluateForHovers\":true,"
                          "\"supportsConditionalBreakpoints\":true,\"supportsHitConditionalBreakpoints\":true,\"supportsLogPoints\":true,"
                          "\"exceptionBreakpointFilters\":[{\"filter\":\"raised\",\"label\":\"NewPy Raised Exceptions\",\"default\":false}]}");
            send_event("initialized", "{}");
        } else if (cmd == "launch") {
            std::string prog, cwd, args_str;
            std::vector<std::string> args_arr;
            bool stop_on_entry = false;
            extract_json_string(msg, "program", prog);
            extract_json_string(msg, "cwd", cwd);
            if (extract_json_string_array(msg, "args", args_arr) && !args_arr.empty()) {
                for (size_t ai = 0; ai < args_arr.size(); ++ai) {
                    if (ai > 0) args_str += " ";
                    if (args_arr[ai].find(' ') != std::string::npos || args_arr[ai].find('\t') != std::string::npos) {
                        args_str += "\"" + args_arr[ai] + "\"";
                    } else {
                        args_str += args_arr[ai];
                    }
                }
            } else {
                extract_json_string(msg, "args", args_str);
            }
            extract_json_bool(msg, "stopOnEntry", stop_on_entry);
            st.stop_on_entry = stop_on_entry;
            st.var_nodes.clear();
            st.next_var_ref = 200000;

            // Auto-compile .np source file with debug symbols (-g -O0)
            if (prog.size() >= 3) {
                std::string ext = prog.substr(prog.size() - 3);
                for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (ext == ".np") {
                    namespace fs = std::filesystem;
                    fs::path src_p(prog);
                    if (cwd.empty() && src_p.has_parent_path()) {
                        cwd = src_p.parent_path().string();
                    }
                    std::error_code ec;
                    fs::path tmp_dir = fs::temp_directory_path(ec) / "newpy_dap";
                    fs::create_directories(tmp_dir, ec);
                    fs::path out_exe = tmp_dir / (src_p.stem().string() + "_dbg.exe");
                    send_event("output", "{\"category\":\"console\",\"output\":\"Compiling " + json_escape(prog) + " (-g -O0)...\\n\"}");
                    std::string comp_out;
                    int crc = newpy::run_executable_capture(fs::path(self_exe), {prog, "-g", "-O0", "-o", out_exe.string()}, comp_out);
                    if (crc != 0 || !fs::exists(out_exe, ec)) {
                        if (!comp_out.empty()) {
                            send_event("output", "{\"category\":\"stderr\",\"output\":\"" + json_escape(comp_out) + "\"}");
                        }
                        send_response(req_seq, cmd, false, "{\"message\":\"Failed to compile .np file for debugging\"}");
                        continue;
                    }
                    prog = out_exe.string();
                }
            }

            std::wstring wprog = u8_to_w(prog);
            std::wstring wcwd = u8_to_w(cwd);
            std::wstring wcmdline;
            if (!args_str.empty()) {
                wcmdline = L"\"" + wprog + L"\" " + u8_to_w(args_str);
            }

            stop_output_reader(st);
            HANDLE hPipeRead = nullptr;
            HANDLE hPipeWrite = nullptr;
            SECURITY_ATTRIBUTES sa{};
            sa.nLength = sizeof(sa);
            sa.bInheritHandle = TRUE;
            BOOL has_pipe = CreatePipe(&hPipeRead, &hPipeWrite, &sa, 0);
            if (has_pipe) {
                SetHandleInformation(hPipeRead, HANDLE_FLAG_INHERIT, 0);
            }

            STARTUPINFOW si{};
            si.cb = sizeof(si);
            if (has_pipe) {
                si.dwFlags = STARTF_USESTDHANDLES;
                si.hStdOutput = hPipeWrite;
                si.hStdError = hPipeWrite;
                si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
            }
            PROCESS_INFORMATION pi{};
            BOOL ok = CreateProcessW(
                wprog.c_str(),
                wcmdline.empty() ? nullptr : wcmdline.data(),
                nullptr, nullptr, has_pipe ? TRUE : FALSE,
                DEBUG_ONLY_THIS_PROCESS | CREATE_NO_WINDOW,
                nullptr,
                wcwd.empty() ? nullptr : wcwd.c_str(),
                &si, &pi);
            if (hPipeWrite) CloseHandle(hPipeWrite);
            if (!ok) {
                if (hPipeRead) CloseHandle(hPipeRead);
                send_response(req_seq, cmd, false, "{\"message\":\"Failed to launch debug target\"}");
                continue;
            }
            st.hProcess = pi.hProcess;
            st.hThread = pi.hThread;
            if (hPipeRead) {
                st.hOutRead = hPipeRead;
                st.out_thread = std::thread([hPipeRead]() {
                    char buf[2048];
                    DWORD nread = 0;
                    while (ReadFile(hPipeRead, buf, sizeof(buf) - 1, &nread, nullptr) && nread > 0) {
                        std::string chunk(buf, nread);
                        send_event("output", "{\"category\":\"stdout\",\"output\":\"" + json_escape(chunk) + "\"}");
                    }
                });
            }
            st.pid = pi.dwProcessId;
            st.tid = pi.dwThreadId;
            st.threads.clear();
            st.threads.push_back(st.tid);
            st.running = true;
            load_npdbg_sidecar(st, prog);

            if (st.dbg.load()) {
                st.dbg.SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_FAIL_CRITICAL_ERRORS);
                std::wstring wsym_dir = u8_to_w(path_dirname(prog));
                st.sym_init = st.dbg.SymInitializeW(st.hProcess, wsym_dir.empty() ? nullptr : wsym_dir.c_str(), FALSE) != FALSE;
            }
            DEBUG_EVENT ev{};
            if (WaitForDebugEvent(&ev, 5000)) {
                if (ev.dwDebugEventCode == CREATE_PROCESS_DEBUG_EVENT) {
                    if (st.sym_init) {
                        st.main_mod_base = (DWORD64)ev.u.CreateProcessInfo.lpBaseOfImage;
                        st.dbg.SymLoadModule64(st.hProcess, ev.u.CreateProcessInfo.hFile, prog.c_str(), nullptr,
                                               st.main_mod_base, 0);
                    }
                    if (ev.u.CreateProcessInfo.hFile) CloseHandle(ev.u.CreateProcessInfo.hFile);
                }
                st.pending_ev = ev;
                st.has_pending_event = true;
            }
            send_response(req_seq, cmd, true, "{}");
        } else if (cmd == "setBreakpoints") {
            std::string src_path;
            extract_json_string(msg, "path", src_path);
            auto specs = extract_breakpoint_specs(msg);
            std::string norm_target = normalize_path(src_path);

            for (auto it = st.bps.begin(); it != st.bps.end();) {
                if (!it->is_exception_bp && normalize_path(it->file) == norm_target) {
                    unpatch_bp(st, *it);
                    it = st.bps.erase(it);
                } else {
                    ++it;
                }
            }

            std::ostringstream oss;
            oss << "{\"breakpoints\":[";
            for (size_t i = 0; i < specs.size(); ++i) {
                if (i > 0) oss << ",";
                bool verified = false;
                int bp_id = st.next_bp_id++;
                int resolved_line = specs[i].line;
                if (st.sym_init && st.hProcess && !src_path.empty()) {
                    IMAGEHLP_LINE64 ln{};
                    ln.SizeOfStruct = sizeof(IMAGEHLP_LINE64);
                    LONG disp = 0;
                    BOOL found_ln = st.dbg.SymGetLineFromName64(st.hProcess, nullptr, src_path.c_str(), static_cast<DWORD>(specs[i].line), &disp, &ln);
                    if (!found_ln) {
                        std::string base = path_basename(src_path);
                        if (!base.empty() && base != src_path) {
                            found_ln = st.dbg.SymGetLineFromName64(st.hProcess, nullptr, base.c_str(), static_cast<DWORD>(specs[i].line), &disp, &ln);
                        }
                    }
                    if (found_ln) {
                        BreakpointEntry bp;
                        bp.id = bp_id;
                        bp.addr = ln.Address;
                        bp.file = src_path;
                        bp.line = static_cast<int>(ln.LineNumber);
                        bp.condition = specs[i].condition;
                        bp.hit_target = specs[i].hit_target;
                        bp.log_message = specs[i].log_message;
                        if (patch_bp(st, bp)) {
                            st.bps.push_back(bp);
                            verified = true;
                            resolved_line = bp.line;
                        }
                    }
                }
                oss << "{\"id\":" << bp_id << ",\"verified\":" << (verified ? "true" : "false") << ",\"line\":" << resolved_line << "}";
            }
            oss << "]}";
            send_response(req_seq, cmd, true, oss.str());
            if (st.auto_resume_after_reconfig) {
                st.auto_resume_after_reconfig = false;
                run_until_stop(st, iq);
            }
        } else if (cmd == "setExceptionBreakpoints") {
            std::vector<std::string> filters;
            extract_json_string_array(msg, "filters", filters);
            bool want_raised = false;
            for (const auto& flt : filters) {
                if (flt == "raised" || flt == "all" || flt == "uncaught") want_raised = true;
            }
            st.break_on_raised = want_raised;
            for (auto it = st.bps.begin(); it != st.bps.end();) {
                if (it->is_exception_bp) {
                    unpatch_bp(st, *it);
                    it = st.bps.erase(it);
                } else {
                    ++it;
                }
            }
            if (want_raised && st.sym_init && st.hProcess) {
                const char* throw_syms[] = {"np_throw", "np_throwf"};
                for (const char* tsym : throw_syms) {
                    DWORD64 addr = resolve_global_addr(st, tsym, tsym);
                    if (addr != 0) {
                        BreakpointEntry bp;
                        bp.id = st.next_bp_id++;
                        bp.addr = addr;
                        bp.is_exception_bp = true;
                        bp.file = tsym;
                        if (patch_bp(st, bp)) {
                            st.bps.push_back(bp);
                        }
                    }
                }
            }
            send_response(req_seq, cmd, true, "{}");
            if (st.auto_resume_after_reconfig) {
                st.auto_resume_after_reconfig = false;
                run_until_stop(st, iq);
            }
        } else if (cmd == "pause") {
            send_response(req_seq, cmd, true, "{}");
        } else if (cmd == "configurationDone" || cmd == "continue") {
            st.var_nodes.clear();
            st.next_var_ref = 200000;
            send_response(req_seq, cmd, true, "{\"allThreadsContinued\":true}");
            st.step_mode = StepMode::None;
            if (cmd == "configurationDone" && st.stop_on_entry) {
                st.stop_on_entry = false;
                DWORD64 entry_addr = resolve_global_addr(st, "np_main", "main");
                if (entry_addr != 0) {
                    set_temp_bp(st, entry_addr);
                } else {
                    st.step_mode = StepMode::StepIn;
                    if (st.has_pending_event) set_trap_flag(st.pending_ev.dwThreadId, true);
                }
            }
            if (st.rearm_bp_addr != 0 && st.has_pending_event) {
                set_trap_flag(st.pending_ev.dwThreadId, true);
            }
            run_until_stop(st, iq);
        } else if (cmd == "next" || cmd == "stepIn") {
            st.var_nodes.clear();
            st.next_var_ref = 200000;
            send_response(req_seq, cmd, true, "{}");
            if (st.running && st.has_pending_event) {
                st.step_mode = (cmd == "next") ? StepMode::StepOver : StepMode::StepIn;
                st.step_thread_id = st.pending_ev.dwThreadId;
                st.step_start_depth = 0;
                auto start_frames = capture_stack(st, st.pending_ev.dwThreadId, 64);
                if (!start_frames.empty() && start_frames[0].line > 0) {
                    st.last_stop_file = start_frames[0].file;
                    st.last_stop_line = start_frames[0].line;
                }
                if (cmd == "next") {
                    st.step_start_depth = start_frames.size();
                }
                set_trap_flag(st.pending_ev.dwThreadId, true);
                run_until_stop(st, iq);
            }
        } else if (cmd == "stepOut") {
            st.var_nodes.clear();
            st.next_var_ref = 200000;
            send_response(req_seq, cmd, true, "{}");
            if (st.running && st.has_pending_event) {
                auto frames = capture_stack(st, st.pending_ev.dwThreadId, 2);
                if (frames.size() >= 2 && frames[1].rip != 0 && set_temp_bp(st, frames[1].rip)) {
                    st.step_mode = StepMode::StepOut;
                    if (st.rearm_bp_addr != 0) {
                        set_trap_flag(st.pending_ev.dwThreadId, true);
                    }
                    run_until_stop(st, iq);
                } else {
                    st.step_mode = StepMode::StepIn;
                    set_trap_flag(st.pending_ev.dwThreadId, true);
                    run_until_stop(st, iq);
                }
            }
        } else if (cmd == "threads") {
            std::ostringstream oss;
            oss << "{\"threads\":[";
            for (size_t i = 0; i < st.threads.size(); ++i) {
                if (i > 0) oss << ",";
                DWORD t = st.threads[i];
                oss << "{\"id\":" << t << ",\"name\":\"" << (t == st.tid ? "Main Thread" : ("Thread " + std::to_string(t))) << "\"}";
            }
            oss << "]}";
            send_response(req_seq, cmd, true, oss.str());
        } else if (cmd == "stackTrace") {
            if (st.has_pending_event) {
                st.cached_frames = capture_stack(st, st.pending_ev.dwThreadId);
            } else {
                st.cached_frames.clear();
            }
            std::ostringstream oss;
            oss << "{\"stackFrames\":[";
            for (size_t i = 0; i < st.cached_frames.size(); ++i) {
                if (i > 0) oss << ",";
                const auto& f = st.cached_frames[i];
                char rip_buf[32];
                std::snprintf(rip_buf, sizeof(rip_buf), "0x%llx", (unsigned long long)f.rip);
                oss << "{\"id\":" << f.id << ",\"name\":\"" << json_escape(f.func) << "\"";
                if (!f.file.empty()) {
                    oss << ",\"source\":{\"name\":\"" << json_escape(path_basename(f.file))
                        << "\",\"path\":\"" << json_escape(f.file) << "\"}";
                }
                oss << ",\"line\":" << f.line << ",\"column\":1,\"instructionPointerReference\":\"" << rip_buf << "\"}";
            }
            oss << "],\"totalFrames\":" << st.cached_frames.size() << "}";
            send_response(req_seq, cmd, true, oss.str());
        } else if (cmd == "scopes") {
            int frame_id = 1;
            extract_json_int(msg, "frameId", frame_id);
            if (frame_id < 1) frame_id = 1;
            int locals_ref = frame_id * 2;
            int regs_ref = frame_id * 2 + 1;
            std::ostringstream oss;
            oss << "{\"scopes\":["
                << "{\"name\":\"Locals\",\"variablesReference\":" << locals_ref << ",\"expensive\":false},"
                << "{\"name\":\"Globals\",\"variablesReference\":100000,\"expensive\":false},"
                << "{\"name\":\"Registers\",\"variablesReference\":" << regs_ref << ",\"expensive\":false}"
                << "]}";
            send_response(req_seq, cmd, true, oss.str());
        } else if (cmd == "variables") {
            int var_ref = 1;
            extract_json_int(msg, "variablesReference", var_ref);
            std::vector<DapVarItem> vars;
            if (var_ref >= 200000) {
                auto nit = st.var_nodes.find(var_ref);
                if (nit != st.var_nodes.end()) {
                    vars = collect_var_children(st, nit->second);
                }
            } else if (var_ref == 100000) {
                vars = collect_globals(st);
            } else if (var_ref % 2 == 0) {
                size_t frame_idx = static_cast<size_t>((var_ref / 2) - 1);
                if (frame_idx < st.cached_frames.size()) {
                    vars = collect_locals(st, st.cached_frames[frame_idx]);
                }
            } else {
                for (const auto& kv : collect_registers(st)) {
                    vars.push_back(DapVarItem{kv.first, kv.second, "reg", 0});
                }
            }
            std::ostringstream oss;
            oss << "{\"variables\":[";
            for (size_t i = 0; i < vars.size(); ++i) {
                if (i > 0) oss << ",";
                oss << "{\"name\":\"" << json_escape(vars[i].name)
                    << "\",\"value\":\"" << json_escape(vars[i].value) << "\"";
                if (!vars[i].type.empty()) {
                    oss << ",\"type\":\"" << json_escape(vars[i].type) << "\"";
                }
                oss << ",\"variablesReference\":" << vars[i].var_ref << "}";
            }
            oss << "]}";
            send_response(req_seq, cmd, true, oss.str());
        } else if (cmd == "evaluate") {
            std::string expr;
            extract_json_string(msg, "expression", expr);
            int frame_id = 1;
            extract_json_int(msg, "frameId", frame_id);
            std::string result = "<not available>";
            bool found = false;

            // Split dotted expressions (e.g. b.label, a.x, self.y)
            std::vector<std::string> chain;
            size_t cstart = 0;
            while (cstart <= expr.size()) {
                size_t dot = expr.find('.', cstart);
                if (dot == std::string::npos) {
                    chain.push_back(expr.substr(cstart));
                    break;
                }
                chain.push_back(expr.substr(cstart, dot - cstart));
                cstart = dot + 1;
            }
            std::string root_name = chain.empty() ? expr : chain[0];
            DWORD64 cur_addr = 0;
            std::string cur_type;

            size_t frame_idx = (frame_id >= 1) ? static_cast<size_t>(frame_id - 1) : 0;
            if (frame_idx < st.cached_frames.size() && st.sym_init && st.hProcess && st.dbg.SymSetContext && st.dbg.SymEnumSymbols) {
                EnumLocalsCtx lctx{&st, &st.cached_frames[frame_idx], {}, {}};
                IMAGEHLP_STACK_FRAME sf{};
                sf.InstructionOffset = st.cached_frames[frame_idx].rip;
                if (st.dbg.SymSetContext(st.hProcess, &sf, nullptr)) {
                    st.dbg.SymEnumSymbols(st.hProcess, 0, nullptr, enum_locals_cb, &lctx);
                }
                auto ait = lctx.addrs.find(root_name);
                if (ait != lctx.addrs.end()) {
                    cur_addr = ait->second;
                    cur_type = lookup_local_type(st, st.cached_frames[frame_idx].func, root_name);
                }
            }
            if (cur_addr == 0) {
                for (const auto& g : st.dbg_globals) {
                    if (g.name == root_name) {
                        cur_addr = resolve_global_addr(st, g.name, g.llvm_name);
                        cur_type = g.type_tag;
                        break;
                    }
                }
            }
            if (cur_addr == 0) {
                cur_addr = resolve_global_addr(st, root_name, "np_glob_" + root_name);
            }

            auto apply_list_index = [&](const std::string& seg_raw, std::string& out_name, int64_t& out_idx, bool& has_idx) {
                has_idx = false;
                out_idx = 0;
                size_t lb = seg_raw.find('[');
                size_t rb = seg_raw.find(']');
                if (lb != std::string::npos && rb != std::string::npos && rb > lb + 1) {
                    out_name = seg_raw.substr(0, lb);
                    try {
                        out_idx = std::stoll(seg_raw.substr(lb + 1, rb - lb - 1));
                        has_idx = true;
                    } catch (...) {
                        out_name = seg_raw;
                    }
                } else {
                    out_name = seg_raw;
                }
            };
            auto step_list_index = [&](int64_t idx) -> bool {
                if (cur_type.rfind("list:", 0) != 0) return false;
                uint64_t lptr = 0, dptr = 0;
                int64_t llen = 0;
                SIZE_T rd = 0;
                if (!ReadProcessMemory(st.hProcess, (LPCVOID)cur_addr, &lptr, 8, &rd) || rd != 8 || lptr == 0) return false;
                if (!ReadProcessMemory(st.hProcess, (LPCVOID)lptr, &dptr, 8, &rd) || rd != 8 || dptr == 0) return false;
                if (!ReadProcessMemory(st.hProcess, (LPCVOID)(lptr + 8), &llen, 8, &rd) || rd != 8) return false;
                if (idx < 0) idx += llen;
                if (idx < 0 || idx >= llen) return false;
                cur_addr = dptr + static_cast<uint64_t>(idx) * 8;
                cur_type = cur_type.substr(5);
                return true;
            };

            // Re-check root_name if it had [index] (e.g. nums[0])
            int64_t root_idx = 0;
            bool root_has_idx = false;
            std::string root_clean;
            apply_list_index(root_name, root_clean, root_idx, root_has_idx);
            if (root_has_idx && cur_addr == 0) {
                if (frame_idx < st.cached_frames.size() && st.sym_init && st.hProcess && st.dbg.SymSetContext && st.dbg.SymEnumSymbols) {
                    EnumLocalsCtx lctx{&st, &st.cached_frames[frame_idx], {}, {}};
                    IMAGEHLP_STACK_FRAME sf{};
                    sf.InstructionOffset = st.cached_frames[frame_idx].rip;
                    if (st.dbg.SymSetContext(st.hProcess, &sf, nullptr)) {
                        st.dbg.SymEnumSymbols(st.hProcess, 0, nullptr, enum_locals_cb, &lctx);
                    }
                    auto ait = lctx.addrs.find(root_clean);
                    if (ait != lctx.addrs.end()) {
                        cur_addr = ait->second;
                        cur_type = lookup_local_type(st, st.cached_frames[frame_idx].func, root_clean);
                    }
                }
                if (cur_addr == 0) {
                    for (const auto& g : st.dbg_globals) {
                        if (g.name == root_clean) {
                            cur_addr = resolve_global_addr(st, g.name, g.llvm_name);
                            cur_type = g.type_tag;
                            break;
                        }
                    }
                }
            }

            if (cur_addr != 0) {
                bool ok_chain = true;
                if (root_has_idx) {
                    ok_chain = step_list_index(root_idx);
                }
                for (size_t ci = 1; ok_chain && ci < chain.size(); ++ci) {
                    std::string fname;
                    int64_t fidx = 0;
                    bool fhas_idx = false;
                    apply_list_index(chain[ci], fname, fidx, fhas_idx);
                    if (cur_type.rfind("class:", 0) != 0) { ok_chain = false; break; }
                    std::string cname = cur_type.substr(6);
                    auto cit = st.dbg_classes.find(cname);
                    if (cit == st.dbg_classes.end()) { ok_chain = false; break; }
                    uint64_t obj = 0;
                    SIZE_T rd = 0;
                    if (!ReadProcessMemory(st.hProcess, (LPCVOID)cur_addr, &obj, 8, &rd) || rd != 8 || obj == 0) {
                        ok_chain = false;
                        break;
                    }
                    bool ffound = false;
                    for (const auto& fm : cit->second) {
                        if (fm.name == fname) {
                            cur_addr = obj + fm.offset;
                            cur_type = fm.type_tag;
                            ffound = true;
                            break;
                        }
                    }
                    if (!ffound) { ok_chain = false; break; }
                    if (fhas_idx) {
                        ok_chain = step_list_index(fidx);
                    }
                }
                if (ok_chain) {
                    result = format_typed_value(st, cur_type, cur_addr);
                    found = true;
                }
            }
            int eval_ref = (found && cur_addr != 0 && !cur_type.empty()) ? alloc_var_ref(st, cur_type, cur_addr) : 0;
            if (!found && chain.size() == 1) {
                std::string upper_expr = expr;
                for (char& c : upper_expr) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                for (const auto& kv : collect_registers(st)) {
                    if (kv.first == upper_expr) {
                        result = kv.second;
                        found = true;
                        break;
                    }
                }
            }
            std::ostringstream oss;
            oss << "{\"result\":\"" << json_escape(result) << "\"";
            if (found && !cur_type.empty()) {
                oss << ",\"type\":\"" << json_escape(cur_type) << "\"";
            }
            oss << ",\"variablesReference\":" << eval_ref << "}";
            send_response(req_seq, cmd, true, oss.str());
        } else if (cmd == "disconnect" || cmd == "terminate") {
            clear_temp_bp(st);
            for (auto& bp : st.bps) unpatch_bp(st, bp);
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
            stop_output_reader(st);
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
