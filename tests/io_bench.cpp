#include "render_engine.h"
#include <cstdio>

// Use --write to include the stdout sink; statistics always go to stderr.
int main(int argc, char** argv) {
    using Clock = std::chrono::steady_clock;
    const bool write = argc == 2 && std::string_view(argv[1]) == "--write";
    constexpr int cols = 160, rows = 50, frames = 100;
    for (auto mode : {TerminalProtocol::Ansi, TerminalProtocol::AnsiHalf, TerminalProtocol::AnsiFull}) {
        const int cw = mode == TerminalProtocol::Ansi ? 2 : 1;
        const int ch = mode == TerminalProtocol::AnsiFull ? 1 : 2;
        for (bool sparse : {false, true}) {
            Screen s;
            s.protocol = mode;
            s.width = cols * cw; s.height = rows * ch;
            s.clear();
            size_t bytes = 0;
            Clock::duration encode{}, io{};
            for (int f = -2; f < frames; ++f) {
                for (int y = 0; y < s.height; ++y) for (int x = 0; x < s.width; ++x) {
                    const int col = x / cw;
                    const Color rgb = sparse ? ((col % 3 == 0 && (f & 1)) ? 0x224466u : 0x102030u)
                        : (Color(col * 317 + (y < s.height/2 ? y/ch : y) * 917 + f * 12345) & 0xffffffu);
                    s.buffer[y * s.width + x] = rgb;
                }
                const auto start = Clock::now();
                s.draw();
                const auto ready = Clock::now();
                if (write) platform::console_write(s.output_buf.data(), s.output_buf.size());
                const auto end = Clock::now();
                if (f < 0) continue;
                bytes += s.output_buf.size();
                encode += ready - start; io += end - ready;
            }
            auto us = [](Clock::duration t) { return std::chrono::duration<double, std::micro>(t).count() / frames; };
            std::fprintf(stderr, "%dx%d %s: %zu B/frame, encode %.1f us, write %.1f us\n",
                         cw, ch, sparse ? "sparse" : "dense", bytes / frames, us(encode), write ? us(io) : 0.0);
        }
    }
}
