// ============================================================
//  Platform abstraction
// ============================================================
struct Stopwatch {
    std::chrono::high_resolution_clock::time_point start;
    Stopwatch()
      : start(std::chrono::high_resolution_clock::now()) {}
    [[nodiscard]] double elapsed_ms() const {
        auto end = std::chrono::high_resolution_clock::now();
        return std::chrono::duration<double, std::milli>(end - start).count();
    }
    void reset() { start = std::chrono::high_resolution_clock::now(); }
};

// Arrow-to-mouse look state (non-Windows; inline avoids multi-TU ODR violations)
inline int s_arrow_dx = 0;
inline int s_arrow_dy = 0;

namespace platform {

#ifdef _WIN32
inline UINT& orig_output_cp() {
    static UINT cp = 0;
    return cp;
}
inline DWORD& orig_console_mode() {
    static DWORD mode = 0;
    return mode;
}
inline std::atomic<bool>& console_state_saved() {
    static std::atomic<bool> saved{ false };
    return saved;
}
inline bool& orig_cursor_visible() {
    static bool visible = true;
    return visible;
}
#else
inline termios& orig_termios() {
    static termios t{};
    return t;
}
inline volatile std::sig_atomic_t& termios_saved() {
    static volatile std::sig_atomic_t saved = 0;
    return saved;
}
inline int& peeked_char() {
    static int ch = -1;
    return ch;
}
inline volatile std::sig_atomic_t cursor_hidden = 0;
#endif

inline void console_write(const char* data, size_t len);
inline void
console_restore() {
#ifdef _WIN32
    if (!console_state_saved().exchange(false))
        return;
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    const char* seq = orig_cursor_visible() ? "\x1b[0m\x1b[?25h" : "\x1b[0m";
    console_write(seq, std::strlen(seq));
    SetConsoleMode(hOut, orig_console_mode());
    if (orig_output_cp() != 0)
        SetConsoleOutputCP(orig_output_cp());
#else
    if (termios_saved()) {
        while (tcsetattr(STDIN_FILENO, TCSANOW, &orig_termios()) < 0 && errno == EINTR) {}
        termios_saved() = 0;
    }
    if (cursor_hidden) {
        const char seq[] = "\x1b[0m\x1b[?25h";
        console_write(seq, sizeof(seq) - 1);
        cursor_hidden = 0;
    }
#endif
}

#ifdef _WIN32
inline BOOL WINAPI
console_ctrl_handler(DWORD ctrl_type) {
    if (ctrl_type == CTRL_C_EVENT || ctrl_type == CTRL_BREAK_EVENT || ctrl_type == CTRL_CLOSE_EVENT) {
        console_restore();
    }
    return FALSE;
}
#else
inline void
console_signal_handler(int sig) {
    // SA_RESETHAND has already restored the default disposition. Keep this
    // path limited to async-signal-safe POSIX calls (no stdio or allocation).
    console_restore();
    raise(sig);
}
#endif

inline void
console_init() {
    static const bool registered = std::atexit(console_restore) == 0;
    if (!registered)
        return;
#ifdef _WIN32
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (console_state_saved() || !GetConsoleMode(hOut, &mode))
        return; // Redirected stdout must not change the process console code page.
    orig_output_cp() = GetConsoleOutputCP();
    orig_console_mode() = mode;
    CONSOLE_CURSOR_INFO cursor{};
    orig_cursor_visible() = !GetConsoleCursorInfo(hOut, &cursor) || cursor.bVisible;
    static const BOOL handler_registered = SetConsoleCtrlHandler(console_ctrl_handler, TRUE);
    (void)handler_registered;
    console_state_saved() = true;
    if (orig_output_cp() != 0)
        SetConsoleOutputCP(CP_UTF8);
    SetConsoleMode(hOut, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
#else
    const bool tty_out = isatty(STDOUT_FILENO) != 0;
    if (!tty_out && !isatty(STDIN_FILENO))
        return;
    for (int sig : { SIGINT, SIGTERM }) {
        struct sigaction sa{};
        // Do not replace application handlers or a deliberately ignored signal.
        if (sigaction(sig, nullptr, &sa) == 0 && sa.sa_handler == SIG_DFL) {
            sa.sa_handler = console_signal_handler;
            sigemptyset(&sa.sa_mask);
            sa.sa_flags = SA_RESETHAND;
            sigaction(sig, &sa, nullptr);
        }
    }
    if (!termios_saved() && tcgetattr(STDIN_FILENO, &orig_termios()) == 0) {
        termios t = orig_termios();
        t.c_lflag &= ~(ICANON | ECHO);
        t.c_cc[VMIN] = 1;
        t.c_cc[VTIME] = 0;
        termios_saved() = 1;
        if (tcsetattr(STDIN_FILENO, TCSANOW, &t) < 0)
            termios_saved() = 0;
    }
    if (!tty_out || cursor_hidden)
        return;
    cursor_hidden = 1;
#endif
    const char hide[] = "\x1b[?25l";
    console_write(hide, sizeof(hide) - 1);
}

inline void
console_get_size(int& width, int& height, int scale_x = 2, int scale_y = 2) {
#ifdef _WIN32
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_SCREEN_BUFFER_INFO c;
    if (GetConsoleScreenBufferInfo(h, &c)) {
        const int cols = (int)(c.srWindow.Right - c.srWindow.Left + 1);
        const int rows = (int)(c.srWindow.Bottom - c.srWindow.Top + 1);
        if (cols > 0 && rows > 0) {
            width = cols * scale_x;
            height = rows * scale_y;
        }
    }
#else
    winsize ws{};
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        width = ws.ws_col * scale_x;
        height = ws.ws_row * scale_y;
    }
#endif
}

inline void
console_get_pixel_size(int& width, int& height) {
    static int cached_cols = 0, cached_rows = 0, cached_w = 0, cached_h = 0;
#ifdef _WIN32
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_SCREEN_BUFFER_INFO c;
    if (GetConsoleScreenBufferInfo(h, &c)) {
        const int cols = (int)(c.srWindow.Right - c.srWindow.Left + 1);
        const int rows = (int)(c.srWindow.Bottom - c.srWindow.Top + 1);
        if (cols > 0 && rows > 0) {
            if (cols == cached_cols && rows == cached_rows && cached_w > 0 && cached_h > 0) {
                width = cached_w;
                height = cached_h;
                return;
            }
            int qw = 0, qh = 0;
            HANDLE hin = GetStdHandle(STD_INPUT_HANDLE);
            DWORD out_mode = 0, in_mode = 0;
            if (GetConsoleMode(h, &out_mode) && GetConsoleMode(hin, &in_mode)) {
                SetConsoleMode(hin, (in_mode | ENABLE_VIRTUAL_TERMINAL_INPUT) & ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT));
                const char req[] = "\x1b[14t";
                console_write(req, sizeof(req) - 1);
                std::string resp;
                auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(40);
                while (std::chrono::steady_clock::now() < deadline) {
                    DWORD avail = 0;
                    if (PeekNamedPipe(hin, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                        char buf[64];
                        DWORD got = 0;
                        if (ReadFile(hin, buf, std::min<DWORD>(avail, sizeof(buf)), &got, nullptr) && got > 0)
                            resp.append(buf, got);
                    } else if (_kbhit()) {
                        resp.push_back((char)_getch());
                    } else {
                        Sleep(1);
                    }
                    auto p = resp.find("\x1b[4;");
                    if (p != std::string::npos) {
                        auto tpos = resp.find('t', p + 4);
                        if (tpos != std::string::npos) {
                            int rh = 0, rw = 0;
                            if (std::sscanf(resp.c_str() + p + 4, "%d;%d", &rh, &rw) == 2 && rw > 0 && rh > 0) {
                                qw = rw;
                                qh = rh;
                            }
                            break;
                        }
                    }
                }
                SetConsoleMode(hin, in_mode);
            }
            if (qw > 0 && qh > 0) {
                cached_cols = cols; cached_rows = rows;
                cached_w = qw & ~1; cached_h = qh & ~1;
            } else {
                CONSOLE_FONT_INFO fi{};
                COORD font = GetCurrentConsoleFont(h, FALSE, &fi) ? fi.dwFontSize : COORD{ 0, 0 };
                int fw = (font.X > 2 && font.X <= 64) ? (int)font.X : 10;
                int fh = (font.Y > 4 && font.Y <= 128) ? (int)font.Y : 20;
                cached_cols = cols; cached_rows = rows;
                cached_w = (cols * fw) & ~1;
                cached_h = (rows * fh) & ~1;
            }
            width = cached_w;
            height = cached_h;
        }
    }
#else
    winsize ws{};
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        if (ws.ws_xpixel > 0 && ws.ws_ypixel > 0) {
            width = (int)ws.ws_xpixel & ~1;
            height = (int)ws.ws_ypixel & ~1;
        } else {
            (void)cached_cols; (void)cached_rows; (void)cached_w; (void)cached_h;
            width = (int)ws.ws_col * 10;
            height = (int)ws.ws_row * 20;
        }
    }
#endif
}

inline void
console_write(const char* data, size_t len) {
    if (!data || len == 0)
        return;
#ifdef _WIN32
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    size_t offset = 0;
    while (offset < len) {
        // Do not split a UTF-8 block glyph across console writes. WriteFile also
        // works for redirected output, where WriteConsoleA always fails.
        DWORD chunk = (DWORD)std::min<size_t>(len - offset, 65536u);
        if (offset + chunk < len) {
            DWORD end = chunk;
            while (end && ((unsigned char)data[offset + end] & 0xc0) == 0x80)
                --end;
            if (end)
                chunk = end;
        }
        DWORD written = 0;
        if (!WriteFile(h, data + offset, chunk, &written, nullptr) || written == 0)
            break;
        offset += (size_t)written;
    }
#else
    size_t offset = 0;
    while (offset < len) {
        ssize_t n = write(STDOUT_FILENO, data + offset, len - offset);
        if (n > 0) {
            offset += (size_t)n;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
#endif
}

#ifndef _WIN32
// O_NONBLOCK belongs to the open file description: toggling it on stdin can
// also make terminal writes on dup-ed stdout fail spuriously with EAGAIN.
inline ssize_t
read_available(unsigned char* data, size_t len) {
    pollfd fd{ STDIN_FILENO, POLLIN, 0 };
    for (;;) {
        int ready = poll(&fd, 1, 0);
        if (ready < 0 && errno == EINTR)
            continue;
        if (ready <= 0 || !(fd.revents & POLLIN))
            return 0;
        ssize_t n = read(STDIN_FILENO, data, len);
        if (n >= 0 || errno != EINTR)
            return n;
    }
}
#endif

inline bool
kbhit() {
#ifdef _WIN32
    return _kbhit() != 0;
#else
    if (peeked_char() != -1)
        return true;
    unsigned char c = 0;
    if (read_available(&c, 1) == 1) {
        peeked_char() = (int)c;
        return true;
    }
    return false;
#endif
}

inline int
getch() {
#ifdef _WIN32
    return _getch();
#else
    if (peeked_char() != -1) {
        int c = peeked_char();
        peeked_char() = -1;
        return c;
    }
    unsigned char c = 0;
    while (true) {
        ssize_t n = read(STDIN_FILENO, &c, 1);
        if (n == 1)
            return (int)c;
        if (n < 0 && errno == EINTR)
            continue;
        return -1;
    }
#endif
}

inline bool console_has_focus();

inline void
get_cursor_pos(int& x, int& y) {
#ifdef _WIN32
    POINT p{};
    if (console_has_focus() && GetCursorPos(&p)) {
        x = p.x;
        y = p.y;
    }
#else
    // Arrow key → mouse simulation (no decay: offset persists when released)
    x = s_arrow_dx * 8;
    y = s_arrow_dy * 8;
#endif
}

#ifdef _WIN32
inline bool
at_monitor_edge(POINT p, RECT bounds) {
    return p.x <= bounds.left || p.x >= bounds.right - 1 ||
           p.y <= bounds.top || p.y >= bounds.bottom - 1;
}

// Only warp during an explicit right-button drag. Uncaptured mouse look
// must not trap the cursor on the monitor or interfere with other apps.
inline void
continue_mouse_drag(int& x, int& y) {
    if (!console_has_focus() || !(GetAsyncKeyState(VK_RBUTTON) & 0x8000))
        return;
    POINT p{ x, y };
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfo(MonitorFromPoint(p, MONITOR_DEFAULTTONULL), &info) ||
        !at_monitor_edge(p, info.rcMonitor))
        return;
    const RECT& r = info.rcMonitor;
    if (SetCursorPos(r.left + (r.right - r.left) / 2, r.top + (r.bottom - r.top) / 2) && GetCursorPos(&p)) {
        x = p.x;
        y = p.y;
    }
}
#endif

inline bool
console_has_focus() {
#ifdef _WIN32
    HWND cw = GetConsoleWindow();
    HWND fg = GetForegroundWindow();
    if (!cw || !fg || IsIconic(cw) || IsIconic(fg) || !IsWindowVisible(fg))
        return false;
    HWND root = GetAncestor(cw, GA_ROOTOWNER);
    if (fg == cw || (root && root != cw && fg == root))
        return true;
    if (root && root != cw && IsWindowVisible(root))
        return false;
    // Some ConPTY hosts expose only a message-only HWND. Bind to one
    // matching host rather than accepting every foreground application.
    char cls[64]{};
    if (IsWindowVisible(cw) && (!GetClassNameA(cw, cls, (int)sizeof(cls)) ||
                                 std::strcmp(cls, "PseudoConsoleWindow") != 0))
        return false;
    static std::atomic<HWND> host{ nullptr };
    if (HWND bound = host.load())
        return fg == bound;
    if (!GetClassNameA(fg, cls, (int)sizeof(cls)))
        return false;
    if (std::strcmp(cls, "CASCADIA_HOSTING_WINDOW_CLASS") == 0 && std::getenv("WT_SESSION")) {
        host.store(fg);
        return true;
    }
    // Electron and browsers share a window class, so require the IDE process.
    const char* ide = std::getenv("VSCODE_PID");
    DWORD pid = 0;
    return ide && GetWindowThreadProcessId(fg, &pid) && pid && pid == std::strtoul(ide, nullptr, 10);
#else
    return true;
#endif
}

inline bool
key_down(int vk) {
#ifdef _WIN32
    if (!console_has_focus())
        return false;
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
#else
    static bool state[256] = {};
    static std::chrono::steady_clock::time_point lt[256];
    static constexpr auto HOLD = std::chrono::milliseconds(150);
    static int esc_state = 0;
    static std::chrono::steady_clock::time_point esc_start;
    auto process_byte = [&](unsigned char b) {
        if (esc_state == 1) {
            if (b == '[' || b == 'O') { esc_state = 2; return; }
            esc_state = 0;
        } else if (esc_state == 2) {
            if (b == 'A')      s_arrow_dy -= 1;
            else if (b == 'B') s_arrow_dy += 1;
            else if (b == 'C') s_arrow_dx += 1;
            else if (b == 'D') s_arrow_dx -= 1;
            esc_state = 0;
            return;
        }
        if (b == 0x1b) {
            esc_start = std::chrono::steady_clock::now();
            esc_state = 1;
            return;
        }
        unsigned u = b;
        if (u >= 'a' && u <= 'z')
            u -= 32;
        if (u >= 32 && u <= 126) {
            lt[u] = std::chrono::steady_clock::now();
            state[u] = true;
        }
    };
    if (peeked_char() != -1) {
        unsigned char b = (unsigned char)peeked_char();
        peeked_char() = -1;
        process_byte(b);
    }
    unsigned char buf[64];
    ssize_t n;
    while ((n = read_available(buf, sizeof(buf))) > 0) {
        for (ssize_t i = 0; i < n; ++i)
            process_byte(buf[i]);
    }
    // Drain queued continuations first: rendering a frame can exceed the
    // timeout even when the terminal sent arrow bytes back to back.
    if (esc_state && std::chrono::steady_clock::now() - esc_start > std::chrono::milliseconds(40)) {
        if (esc_state == 1) {
            lt[0x1b] = std::chrono::steady_clock::now();
            state[0x1b] = true;
        }
        esc_state = 0;
    }
    unsigned u = (unsigned char)vk;
    if (u >= 'a' && u <= 'z')
        u -= 32;
    if (state[u] && std::chrono::steady_clock::now() - lt[u] > HOLD)
        state[u] = false;
    return state[u];
#endif
}

inline void
sleep_ms(int ms) {
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
#endif
}

} // namespace platform

// ============================================================
//  Public Input & Event API
// ============================================================
enum class Key : int {
    None = 0,
    Backspace = 8,
    Tab = 9,
    Enter = 13,
    Shift = 16,
    Ctrl = 17,
    Alt = 18,
    Escape = 27,
    Space = 32,
    Left = 37,
    Up = 38,
    Right = 39,
    Down = 40,
    MouseLeft = 256,
    MouseRight = 257,
    MouseMiddle = 258,
};

enum class EventType {
    None = 0,
    KeyDown,
    KeyUp,
    MouseMove,
    MouseDown,
    MouseUp,
    Resize,
};

struct Event {
    EventType type = EventType::None;
    int key = 0;
    char ch = 0;
    int x = 0;
    int y = 0;
    int dx = 0;
    int dy = 0;
};

class InputState {
  public:
    static constexpr int MAX_KEYS = 260;

    void begin_frame() {
        std::memset(pressed, 0, sizeof(pressed));
        std::memset(released, 0, sizeof(released));
        mouse_dx = 0;
        mouse_dy = 0;
        resized_this_frame = false;
        events.clear();
        event_cursor = 0;
    }

    void feed_key(Key k, bool is_down, char ch = 0) { feed_key((int)k, is_down, ch); }

    void feed_key(int key, bool is_down, char ch = 0) {
        feed_raw_key(normalize_key(key), is_down, ch);
    }

    // Feed an unnormalized virtual-key / slot index directly (used by Win32 VK polling
    // so VK_NUMPAD1..VK_F11 [97..122] never collide with normalized ASCII 'a'..'z').
    void feed_raw_key(int idx, bool is_down, char ch = 0) {
        if (idx < 0 || idx >= MAX_KEYS) return;
        const bool was_down = down[idx];
        if (is_down && !was_down) {
            down[idx] = true;
            bool allow_press = true;
            if (debounce_ms_val > 0) {
                const auto now = std::chrono::steady_clock::now();
                const auto prev = last_keydown[idx];
                if (prev != std::chrono::steady_clock::time_point{} &&
                    std::chrono::duration_cast<std::chrono::milliseconds>(now - prev).count() < debounce_ms_val) {
                    allow_press = false;
                } else {
                    last_keydown[idx] = now;
                }
            }
            if (allow_press) {
                pressed[idx] = true;
                Event ev;
                ev.type = (idx >= (int)Key::MouseLeft) ? EventType::MouseDown : EventType::KeyDown;
                ev.key = idx;
                ev.ch = ch;
                ev.x = mouse_x;
                ev.y = mouse_y;
                events.push_back(ev);
            }
        } else if (!is_down && was_down) {
            down[idx] = false;
            released[idx] = true;
            Event ev;
            ev.type = (idx >= (int)Key::MouseLeft) ? EventType::MouseUp : EventType::KeyUp;
            ev.key = idx;
            ev.x = mouse_x;
            ev.y = mouse_y;
            events.push_back(ev);
        }
    }

    void set_debounce_ms(int ms) { debounce_ms_val = ms > 0 ? ms : 0; }
    [[nodiscard]] int debounce_ms() const { return debounce_ms_val; }

    void feed_mouse_pos(int x, int y) {
        if (!has_mouse) {
            mouse_x = x;
            mouse_y = y;
            has_mouse = true;
            return;
        }
        const int dx = x - mouse_x;
        const int dy = y - mouse_y;
        if (dx != 0 || dy != 0) {
            mouse_x = x;
            mouse_y = y;
            mouse_dx += dx;
            mouse_dy += dy;
            Event ev;
            ev.type = EventType::MouseMove;
            ev.x = x;
            ev.y = y;
            ev.dx = dx;
            ev.dy = dy;
            events.push_back(ev);
        }
    }

    void feed_resize(int width, int height) {
        if (width <= 0 || height <= 0) return;
        if (width != last_width || height != last_height) {
            const bool had_prev = (last_width > 0 && last_height > 0);
            last_width = width;
            last_height = height;
            if (had_prev) {
                resized_this_frame = true;
                Event ev;
                ev.type = EventType::Resize;
                ev.x = width;
                ev.y = height;
                events.push_back(ev);
            }
        }
    }

    void poll_events() {
        begin_frame();
        int w = 0, h = 0;
        platform::console_get_size(w, h);
        if (w > 0 && h > 0) feed_resize(w, h);

#ifdef _WIN32
        if (!platform::console_has_focus()) {
            for (int i = 0; i < MAX_KEYS; ++i)
                if (down[i]) feed_raw_key(i, false);
            has_mouse = false;
            return;
        }
        feed_raw_key((int)Key::MouseLeft, (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0);
        feed_raw_key((int)Key::MouseRight, (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0);
        feed_raw_key((int)Key::MouseMiddle, (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0);
        for (int vk = 8; vk < 256; ++vk) {
            const bool is_down = (GetAsyncKeyState(vk) & 0x8000) != 0;
            char ch = (vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9') || vk == ' ' ? (char)vk : 0;
            feed_raw_key(vk, is_down, ch);
        }
        POINT p{};
        if (GetCursorPos(&p)) feed_mouse_pos((int)p.x, (int)p.y);
#else
        static constexpr auto HOLD = std::chrono::milliseconds(150);
        auto now = std::chrono::steady_clock::now();
        auto process_byte = [&](unsigned char b) {
            if (posix_esc_state == 1) {
                if (b == '[' || b == 'O') { posix_esc_state = 2; return; }
                posix_esc_state = 0;
            } else if (posix_esc_state == 2) {
                int arrow = 0;
                if (b == 'A')      { arrow = (int)Key::Up;    --s_arrow_dy; }
                else if (b == 'B') { arrow = (int)Key::Down;  ++s_arrow_dy; }
                else if (b == 'C') { arrow = (int)Key::Right; ++s_arrow_dx; }
                else if (b == 'D') { arrow = (int)Key::Left;  --s_arrow_dx; }
                if (arrow) {
                    posix_lt[arrow] = now;
                    feed_key(arrow, true);
                }
                posix_esc_state = 0;
                return;
            }
            if (b == 0x1b) {
                posix_esc_start = now;
                posix_esc_state = 1;
                return;
            }
            int k = (int)b;
            if (b == '\n' || b == '\r') k = (int)Key::Enter;
            else if (b == 127 || b == 8) k = (int)Key::Backspace;
            int idx = normalize_key(k);
            if (idx >= 0 && idx < 256) {
                posix_lt[idx] = now;
                char ch = (b >= 32 && b <= 126) ? (char)b : 0;
                feed_key(idx, true, ch);
            }
        };

        if (platform::peeked_char() != -1) {
            unsigned char b = (unsigned char)platform::peeked_char();
            platform::peeked_char() = -1;
            process_byte(b);
        }
        unsigned char buf[64];
        ssize_t n;
        while ((n = platform::read_available(buf, sizeof(buf))) > 0) {
            for (ssize_t i = 0; i < n; ++i)
                process_byte(buf[i]);
        }
        if (posix_esc_state && now - posix_esc_start > std::chrono::milliseconds(40)) {
            if (posix_esc_state == 1) {
                posix_lt[(int)Key::Escape] = now;
                feed_key((int)Key::Escape, true);
            }
            posix_esc_state = 0;
        }
        for (int i = 0; i < 256; ++i) {
            if (down[i] && now - posix_lt[i] > HOLD)
                feed_key(i, false);
        }
        feed_mouse_pos(s_arrow_dx * 8, s_arrow_dy * 8);
#endif
    }

    bool poll_event(Event& out) {
        if (event_cursor >= events.size()) return false;
        out = events[event_cursor++];
        return true;
    }

    [[nodiscard]] bool is_key_down(int key) const {
        int idx = normalize_key(key);
        return idx >= 0 && idx < MAX_KEYS && down[idx];
    }
    [[nodiscard]] bool is_key_down(Key k) const { return is_key_down((int)k); }

    [[nodiscard]] bool is_key_pressed(int key) const {
        int idx = normalize_key(key);
        return idx >= 0 && idx < MAX_KEYS && pressed[idx];
    }
    [[nodiscard]] bool is_key_pressed(Key k) const { return is_key_pressed((int)k); }

    [[nodiscard]] bool is_key_released(int key) const {
        int idx = normalize_key(key);
        return idx >= 0 && idx < MAX_KEYS && released[idx];
    }
    [[nodiscard]] bool is_key_released(Key k) const { return is_key_released((int)k); }

    [[nodiscard]] bool is_mouse_down(Key btn) const { return is_key_down((int)btn); }

    void mouse_pos(int& x, int& y) const { x = mouse_x; y = mouse_y; }
    void mouse_delta(int& dx, int& dy) const { dx = mouse_dx; dy = mouse_dy; }

    [[nodiscard]] bool was_resized(int& width, int& height) const {
        if (!resized_this_frame) return false;
        width = last_width;
        height = last_height;
        return true;
    }

    [[nodiscard]] int width() const { return last_width; }
    [[nodiscard]] int height() const { return last_height; }

  private:
    static int normalize_key(int key) {
        if (key >= 'a' && key <= 'z') return key - 32;
        return key;
    }

    bool down[MAX_KEYS]{};
    bool pressed[MAX_KEYS]{};
    bool released[MAX_KEYS]{};
    int debounce_ms_val = 0;
    std::chrono::steady_clock::time_point last_keydown[MAX_KEYS]{};
    int mouse_x = 0, mouse_y = 0;
    int mouse_dx = 0, mouse_dy = 0;
    bool has_mouse = false;
    int last_width = 0, last_height = 0;
    bool resized_this_frame = false;
    std::vector<Event> events;
    size_t event_cursor = 0;
#ifndef _WIN32
    std::chrono::steady_clock::time_point posix_lt[256]{};
    int posix_esc_state = 0;
    std::chrono::steady_clock::time_point posix_esc_start{};
#endif
};


