/* =========================================================================
 * NewPy Runtime: Native Terminal UI Backend (std/tui)
 * Supports Windows Console / Windows Terminal (VT100 + ReadConsoleInputW +
 * UTF-8 output) and POSIX terminals (termios + select + ANSI VT100).
 * ========================================================================= */

#define _CRT_SECURE_NO_WARNINGS
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void* np_alloc(int64_t bytes);

static char* tui_strdup_gc(const char* s) {
    if (!s) s = "";
    size_t n = strlen(s);
    char* out = (char*)np_alloc((int64_t)(n + 1));
    if (n > 0) memcpy(out, s, n);
    out[n] = '\0';
    return out;
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>

static int g_tui_active = 0;
static int g_tui_atexit = 0;
static DWORD g_orig_out_mode = 0;
static DWORD g_orig_in_mode = 0;
static UINT g_orig_out_cp = 0;

static void tui_write_stdout(const char* s, size_t n) {
    if (!s || n == 0) return;
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (h != INVALID_HANDLE_VALUE && GetConsoleMode(h, &mode)) {
        DWORD written = 0;
        WriteFile(h, s, (DWORD)n, &written, NULL);
    } else {
        fwrite(s, 1, n, stdout);
        fflush(stdout);
    }
}

void np_tui_exit(void) {
    if (!g_tui_active) return;
    g_tui_active = 0;
    const char* seq = "\x1b[0m\x1b[?25h\x1b[?1049l";
    tui_write_stdout(seq, strlen(seq));
    HANDLE hout = GetStdHandle(STD_OUTPUT_HANDLE);
    HANDLE hin  = GetStdHandle(STD_INPUT_HANDLE);
    if (hout != INVALID_HANDLE_VALUE) SetConsoleMode(hout, g_orig_out_mode);
    if (hin != INVALID_HANDLE_VALUE) SetConsoleMode(hin, g_orig_in_mode);
    if (g_orig_out_cp) SetConsoleOutputCP(g_orig_out_cp);
}

int64_t np_tui_is_tty(void) {
    HANDLE hout = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    return (hout != INVALID_HANDLE_VALUE && GetConsoleMode(hout, &mode)) ? 1 : 0;
}

void np_tui_enter(void) {
    if (g_tui_active) return;
    HANDLE hout = GetStdHandle(STD_OUTPUT_HANDLE);
    HANDLE hin  = GetStdHandle(STD_INPUT_HANDLE);
    g_orig_out_cp = GetConsoleOutputCP();
    SetConsoleOutputCP(CP_UTF8);

    if (hout != INVALID_HANDLE_VALUE && GetConsoleMode(hout, &g_orig_out_mode)) {
        DWORD om = g_orig_out_mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING | DISABLE_NEWLINE_AUTO_RETURN;
        SetConsoleMode(hout, om);
    }
    if (hin != INVALID_HANDLE_VALUE && GetConsoleMode(hin, &g_orig_in_mode)) {
        DWORD im = ENABLE_WINDOW_INPUT | ENABLE_EXTENDED_FLAGS;
        SetConsoleMode(hin, im);
    }
    g_tui_active = 1;
    if (!g_tui_atexit) {
        atexit(np_tui_exit);
        g_tui_atexit = 1;
    }
    const char* seq = "\x1b[?1049h\x1b[?25l\x1b[2J\x1b[H";
    tui_write_stdout(seq, strlen(seq));
}

int64_t np_tui_cols(void) {
    HANDLE hout = GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    if (hout != INVALID_HANDLE_VALUE && GetConsoleScreenBufferInfo(hout, &csbi)) {
        int c = (csbi.srWindow.Right - csbi.srWindow.Left) + 1;
        return c > 0 ? (int64_t)c : 80;
    }
    return 80;
}

int64_t np_tui_rows(void) {
    HANDLE hout = GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    if (hout != INVALID_HANDLE_VALUE && GetConsoleScreenBufferInfo(hout, &csbi)) {
        int r = (csbi.srWindow.Bottom - csbi.srWindow.Top) + 1;
        return r > 0 ? (int64_t)r : 24;
    }
    return 24;
}

void np_tui_write(const char* s) {
    if (!s) return;
    tui_write_stdout(s, strlen(s));
}

char* np_tui_poll_key(int64_t timeout_ms) {
    HANDLE hin = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    if (hin == INVALID_HANDLE_VALUE || !GetConsoleMode(hin, &mode)) {
        return tui_strdup_gc("");
    }
    DWORD wait_ms = (timeout_ms < 0) ? INFINITE : (DWORD)timeout_ms;
    DWORD start_tick = GetTickCount();

    while (1) {
        DWORD rem = wait_ms;
        if (wait_ms != INFINITE) {
            DWORD elapsed = GetTickCount() - start_tick;
            if (elapsed >= wait_ms) return tui_strdup_gc("");
            rem = wait_ms - elapsed;
        }
        DWORD wr = WaitForSingleObject(hin, rem);
        if (wr != WAIT_OBJECT_0) return tui_strdup_gc("");

        INPUT_RECORD rec;
        DWORD nread = 0;
        if (!ReadConsoleInputW(hin, &rec, 1, &nread) || nread == 0) {
            return tui_strdup_gc("");
        }
        if (rec.EventType == WINDOW_BUFFER_SIZE_EVENT) {
            return tui_strdup_gc("resize");
        }
        if (rec.EventType != KEY_EVENT || !rec.Event.KeyEvent.bKeyDown) {
            continue;
        }
        WORD vk = rec.Event.KeyEvent.wVirtualKeyCode;
        WCHAR ch = rec.Event.KeyEvent.uChar.UnicodeChar;
        DWORD ctrl = rec.Event.KeyEvent.dwControlKeyState;
        int has_ctrl = (ctrl & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0;

        switch (vk) {
            case VK_UP:     return tui_strdup_gc("up");
            case VK_DOWN:   return tui_strdup_gc("down");
            case VK_LEFT:   return tui_strdup_gc("left");
            case VK_RIGHT:  return tui_strdup_gc("right");
            case VK_RETURN: return tui_strdup_gc("enter");
            case VK_ESCAPE: return tui_strdup_gc("esc");
            case VK_TAB:    return tui_strdup_gc((ctrl & SHIFT_PRESSED) ? "shift+tab" : "tab");
            case VK_BACK:   return tui_strdup_gc("backspace");
            case VK_DELETE: return tui_strdup_gc("delete");
            case VK_HOME:   return tui_strdup_gc("home");
            case VK_END:    return tui_strdup_gc("end");
            case VK_PRIOR:  return tui_strdup_gc("pgup");
            case VK_NEXT:   return tui_strdup_gc("pgdn");
            default: break;
        }
        if (vk >= VK_F1 && vk <= VK_F12) {
            char fbuf[8];
            snprintf(fbuf, sizeof(fbuf), "f%d", (int)(vk - VK_F1 + 1));
            return tui_strdup_gc(fbuf);
        }
        if (has_ctrl && vk >= 'A' && vk <= 'Z') {
            char cbuf[12];
            snprintf(cbuf, sizeof(cbuf), "ctrl+%c", (char)(vk - 'A' + 'a'));
            return tui_strdup_gc(cbuf);
        }
        if (ch >= 32) {
            wchar_t wbuf[2] = { ch, 0 };
            char u8[8] = {0};
            WideCharToMultiByte(CP_UTF8, 0, wbuf, 1, u8, (int)sizeof(u8) - 1, NULL, NULL);
            return tui_strdup_gc(u8);
        }
    }
}

#else
#include <sys/ioctl.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>

static int g_tui_active = 0;
static struct termios g_orig_termios;

void np_tui_exit(void) {
    if (!g_tui_active) return;
    g_tui_active = 0;
    const char* seq = "\x1b[0m\x1b[?25h\x1b[?1049l";
    (void)write(STDOUT_FILENO, seq, strlen(seq));
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_orig_termios);
}

int64_t np_tui_is_tty(void) { return isatty(STDOUT_FILENO) ? 1 : 0; }

void np_tui_enter(void) {
    if (g_tui_active) return;
    if (isatty(STDIN_FILENO)) {
        tcgetattr(STDIN_FILENO, &g_orig_termios);
        struct termios raw = g_orig_termios;
        raw.c_lflag &= ~(ECHO | ICANON | ISIG);
        raw.c_iflag &= ~(IXON | ICRNL);
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
    }
    g_tui_active = 1;
    atexit(np_tui_exit);
    const char* seq = "\x1b[?1049h\x1b[?25l\x1b[2J\x1b[H";
    (void)write(STDOUT_FILENO, seq, strlen(seq));
}

int64_t np_tui_cols(void) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) return (int64_t)ws.ws_col;
    return 80;
}

int64_t np_tui_rows(void) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 0) return (int64_t)ws.ws_row;
    return 24;
}

void np_tui_write(const char* s) {
    if (!s) return;
    (void)write(STDOUT_FILENO, s, strlen(s));
}

char* np_tui_poll_key(int64_t timeout_ms) {
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(STDIN_FILENO, &rfds);
    struct timeval tv;
    struct timeval* ptv = NULL;
    if (timeout_ms >= 0) {
        tv.tv_sec = (long)(timeout_ms / 1000);
        tv.tv_usec = (long)((timeout_ms % 1000) * 1000);
        ptv = &tv;
    }
    if (select(STDIN_FILENO + 1, &rfds, NULL, NULL, ptv) <= 0) return tui_strdup_gc("");
    unsigned char ch = 0;
    if (read(STDIN_FILENO, &ch, 1) <= 0) return tui_strdup_gc("");
    if (ch == 27) {
        FD_ZERO(&rfds); FD_SET(STDIN_FILENO, &rfds);
        tv.tv_sec = 0; tv.tv_usec = 10000;
        if (select(STDIN_FILENO + 1, &rfds, NULL, NULL, &tv) > 0) {
            unsigned char b1 = 0, b2 = 0;
            if (read(STDIN_FILENO, &b1, 1) == 1 && b1 == '[' && read(STDIN_FILENO, &b2, 1) == 1) {
                if (b2 == 'A') return tui_strdup_gc("up");
                if (b2 == 'B') return tui_strdup_gc("down");
                if (b2 == 'C') return tui_strdup_gc("right");
                if (b2 == 'D') return tui_strdup_gc("left");
            }
        }
        return tui_strdup_gc("esc");
    }
    if (ch == '\r' || ch == '\n') return tui_strdup_gc("enter");
    if (ch == '\t') return tui_strdup_gc("tab");
    if (ch == 127 || ch == 8) return tui_strdup_gc("backspace");
    if (ch >= 1 && ch <= 26) {
        char cbuf[12];
        snprintf(cbuf, sizeof(cbuf), "ctrl+%c", (char)('a' + ch - 1));
        return tui_strdup_gc(cbuf);
    }
    char out[2] = { (char)ch, '\0' };
    return tui_strdup_gc(out);
}
#endif
