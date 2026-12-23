#include "render_engine.h"

#include <cassert>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/wait.h>
#endif

// Make sure tests still perform their I/O in release builds.
#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "line %d: %s failed\n", __LINE__, #expr); std::abort(); } } while (0)

static void redirected_output() {
    std::string bytes(65535, ' ');
    bytes += "\xe2\x96\x88\x1b[0m";
    bytes += std::string(80000, 'x');
    std::string got;
#ifdef _WIN32
    HANDLE read_end, write_end;
    CHECK(CreatePipe(&read_end, &write_end, nullptr, 4096));
    HANDLE saved = GetStdHandle(STD_OUTPUT_HANDLE);
    UINT cp = GetConsoleOutputCP();
    CHECK(SetStdHandle(STD_OUTPUT_HANDLE, write_end));
#else
    int fd[2];
    CHECK(pipe(fd) == 0);
    int saved = dup(STDOUT_FILENO);
    CHECK(saved >= 0 && dup2(fd[1], STDOUT_FILENO) >= 0);
    close(fd[1]);
#endif
    // Hold the reader back until the render thread has submitted more than the
    // two available slots. The first frame is larger than the pipe buffer.
    Renderer stalled;
    stalled.set_thread_count(1);
    stalled.set_skip_busy_frames(true);
    stalled.set_resolution(1024, 512);
    stalled.set_ssao(false);
    stalled.launch();
    Screen baseline;
    baseline.width = 1024; baseline.height = 512;
    std::string expected;
    int skipped = 0;
    for (int i = 0; i < 5; ++i) {
        const Vec3 color(10 + i, 30, 80);
        stalled.set_fog(true, color);
        stalled.render_frame();
        const auto& profile = stalled.get_last_profile();
        auto* screen = stalled.get_screen();
        CHECK(screen->buffer.front() == pack_color(color));
        if (profile.presentation_skipped) {
            ++skipped;
            CHECK(profile.ansi_bytes == 0 && screen->prev_buffer == baseline.prev_buffer);
        } else {
            baseline.buffer = screen->buffer;
            baseline.draw();
            expected += baseline.output_buf;
        }
        if (i == 0) {
            // This change is below the temporal threshold, but would qualify
            // for exact refinement if the first frame were not blocking output.
            stalled.set_adaptive_ansi(true);
            stalled.set_color_threshold(2);
            stalled.set_fog(true, {11, 30, 80});
            stalled.render_frame();
            CHECK(profile.refinement_bytes == 0 && profile.ansi_bytes == 0);
            CHECK(screen->prev_buffer == baseline.prev_buffer);
            stalled.set_color_threshold(0);
            stalled.set_adaptive_ansi(false);
        }
    }
    CHECK(skipped > 0);
    std::thread reader([&] {
        char buf[997];
#ifdef _WIN32
        DWORD n;
        while (ReadFile(read_end, buf, sizeof(buf), &n, nullptr) && n)
#else
        ssize_t n;
        while ((n = read(fd[0], buf, sizeof(buf))) > 0)
#endif
            got.append(buf, (size_t)n);
    });
    // Resubmit the last skipped state. It must be diffed against the last queued
    // state, not against a frame the terminal never received.
    stalled.set_async_io(false);
    stalled.render_frame();
    baseline.buffer = stalled.get_screen()->buffer;
    baseline.draw();
    expected += baseline.output_buf;
    CHECK(stalled.get_last_profile().ansi_bytes == baseline.output_buf.size());
    stalled.shutdown();
    platform::console_init();
    platform::console_write(bytes.data(), bytes.size());
    // Force more than one pending delta and compare the actual pipe byte stream
    // to the synchronously encoded frames, including restarts and disable/drain.
    Renderer r;
    r.set_thread_count(3);
    r.set_resolution(1024, 12);
    r.launch();
    expected += bytes;
    Screen reference;
    reference.width = 1024; reference.height = 12;
    for (int i = 0; i < 18; ++i) {
        if (i == 7) r.set_async_io(false);
        if (i == 9) r.set_async_io(true);
        if (i == 13) r.set_thread_count(2);
        r.set_fog(true, {i * 10, 20, 200});
        r.render_frame();
        reference.buffer = r.get_screen()->buffer;
        reference.draw();
        expected += reference.output_buf;
        r.render_frame(); // An idle frame must not enqueue even the sync wrappers.
        CHECK(r.get_last_profile().ansi_bytes == 0);
    }
    r.shutdown();
    platform::console_restore();
    platform::console_restore();
#ifdef _WIN32
    CHECK(GetConsoleOutputCP() == cp);
    CHECK(SetStdHandle(STD_OUTPUT_HANDLE, saved));
    CloseHandle(write_end);
    reader.join();
    CloseHandle(read_end);
#else
    CHECK(dup2(saved, STDOUT_FILENO) >= 0);
    close(saved);
    reader.join();
    close(fd[0]);
#endif
    CHECK(got == expected);
}

#ifndef _WIN32
static void input_bytes() {
    int fd[2];
    CHECK(pipe(fd) == 0 && dup2(fd[0], STDIN_FILENO) >= 0);
    close(fd[0]);
    CHECK(!platform::kbhit());
    CHECK(write(fd[1], "\xffW\x1b[A", 5) == 5);
    CHECK(platform::kbhit() && platform::kbhit() && platform::getch() == 255);
    CHECK(platform::kbhit() && platform::key_down('w'));
    CHECK(!platform::key_down(0x1b));
    int x = 0, y = 0;
    platform::get_cursor_pos(x, y);
    CHECK(x == 0 && y == -8);
    CHECK(write(fd[1], "\x1b", 1) == 1 && !platform::key_down(0x1b));
    CHECK(write(fd[1], "[C", 2) == 2);
    platform::sleep_ms(60);
    CHECK(!platform::key_down(0x1b));
    platform::get_cursor_pos(x, y);
    CHECK(x == 8 && y == -8);
    CHECK(write(fd[1], "\x1b", 1) == 1);
    CHECK(!platform::key_down(0x1b));
    platform::sleep_ms(60);
    CHECK(platform::key_down(0x1b));
    close(fd[1]);
    CHECK(!platform::kbhit() && platform::getch() == -1);
}

static void tty_restore(int sig) {
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    CHECK(master >= 0 && grantpt(master) == 0 && unlockpt(master) == 0);
    int tty = open(ptsname(master), O_RDWR | O_NOCTTY);
    termios orig{};
    CHECK(tty >= 0 && tcgetattr(tty, &orig) == 0);
    pid_t child = fork();
    CHECK(child >= 0);
    if (child == 0) {
        CHECK(dup2(tty, STDIN_FILENO) >= 0 && dup2(tty, STDOUT_FILENO) >= 0);
        signal(SIGTERM, sig == 0 ? SIG_IGN : SIG_DFL);
        signal(SIGINT, SIG_DFL);
        platform::console_init();
        platform::console_init();
        termios raw{};
        CHECK(tcgetattr(tty, &raw) == 0 && !(raw.c_lflag & (ECHO | ICANON)));
        if (sig) {
            raise(sig);
            _exit(1);
        }
        raise(SIGTERM); // an application-supplied SIG_IGN must survive console_init
        platform::console_restore();
        _exit(0);
    }
    int status;
    CHECK(waitpid(child, &status, 0) == child);
    if (sig)
        CHECK(WIFSIGNALED(status) && WTERMSIG(status) == sig);
    else
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    termios after{};
    CHECK(tcgetattr(tty, &after) == 0 && after.c_lflag == orig.c_lflag);
    close(tty);
    close(master);
}
#endif

static void
input_api() {
    InputState in;
    in.begin_frame();
    in.feed_key('w', true, 'w');
    in.feed_key((int)Key::MouseLeft, true);
    in.feed_mouse_pos(10, 20); // initial baseline
    in.feed_mouse_pos(15, 25); // delta (+5, +5)
    in.feed_resize(160, 80);   // initial size (no Resize event yet)
    in.feed_resize(240, 120);  // actual resize

    CHECK(in.is_key_down('W') && in.is_key_down('w'));
    CHECK(in.is_key_pressed('W'));
    CHECK(!in.is_key_released('W'));
    CHECK(in.is_mouse_down(Key::MouseLeft));
    int mx = 0, my = 0, dx = 0, dy = 0, rw = 0, rh = 0;
    in.mouse_pos(mx, my);
    in.mouse_delta(dx, dy);
    CHECK(mx == 15 && my == 25 && dx == 5 && dy == 5);
    CHECK(in.was_resized(rw, rh) && rw == 240 && rh == 120);

    Event ev;
    CHECK(in.poll_event(ev) && ev.type == EventType::KeyDown && ev.key == 'W' && ev.ch == 'w');
    CHECK(in.poll_event(ev) && ev.type == EventType::MouseDown && ev.key == (int)Key::MouseLeft);
    CHECK(in.poll_event(ev) && ev.type == EventType::MouseMove && ev.dx == 5 && ev.dy == 5);
    CHECK(in.poll_event(ev) && ev.type == EventType::Resize && ev.x == 240 && ev.y == 120);
    CHECK(!in.poll_event(ev));

    in.begin_frame();
    in.feed_key('W', false);
    CHECK(!in.is_key_down('W') && !in.is_key_pressed('W') && in.is_key_released('W'));
    CHECK(in.poll_event(ev) && ev.type == EventType::KeyUp && ev.key == 'W');

    Renderer off(Renderer::Output::Offscreen);
    off.input().feed_key(Key::Space, true, ' ');
    CHECK(off.poll_event(ev) && ev.type == EventType::KeyDown && ev.key == (int)Key::Space);

    // Win32 virtual-key polling must not fold VK_NUMPAD1..VK_F11 (97..122) into 'A'..'Z'
    InputState raw;
    raw.begin_frame();
    raw.feed_raw_key('V', true, 'V');
    raw.feed_raw_key(118, false); // VK_F7 == 'v'
    CHECK(raw.is_key_down('V') && raw.is_key_pressed('V'));
    CHECK(raw.poll_event(ev) && ev.type == EventType::KeyDown && ev.key == 'V');
    CHECK(!raw.poll_event(ev));
    raw.begin_frame();
    raw.feed_raw_key('V', true, 'V'); // held across frames: must not re-trigger KeyDown
    raw.feed_raw_key(118, false);
    CHECK(raw.is_key_down('V') && !raw.is_key_pressed('V') && !raw.poll_event(ev));

    // Cooldown debounce suppresses rapid bounce edges within debounce_ms while keeping down[] live
    raw.set_debounce_ms(100);
    raw.begin_frame();
    raw.feed_raw_key('H', true, 'H');
    CHECK(raw.is_key_pressed('H') && raw.is_key_down('H'));
    raw.begin_frame();
    raw.feed_raw_key('H', false);
    raw.begin_frame();
    raw.feed_raw_key('H', true, 'H'); // immediate bounce within 100ms
    CHECK(raw.is_key_down('H') && !raw.is_key_pressed('H') && !raw.poll_event(ev));
}

int main() {
#ifdef _WIN32
    const RECT monitor{ -1920, -200, 0, 880 };
    CHECK(platform::at_monitor_edge({ -4, -200 }, monitor));
    CHECK(platform::at_monitor_edge({ -1, 120 }, monitor));
    CHECK(!platform::at_monitor_edge({ -30, 130 }, monitor));
#else
    tty_restore(0);
    tty_restore(SIGINT);
    tty_restore(SIGTERM);
    input_bytes();
#endif
    input_api();
    redirected_output();
    std::puts("platform regression passed");
}
