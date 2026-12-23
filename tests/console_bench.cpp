#include "render_engine.h"
#include <cstdio>
#include <iostream>
#include <io.h>

// Run in a private console. Keep the report separate from the timed output.
static constexpr int cols = 160, rows = 50, frames = 12, rounds = 5;
static FILE* report;
static HANDLE out;

static void check(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(report, "%s failed (Win32 %lu)\n", what, GetLastError());
    std::exit(1);
}

static int convert(const std::string& text, wchar_t* dest) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), (int)text.size(), dest, (int)text.size());
    check(n > 0, "UTF-8 conversion");
    return n;
}

static void write_bytes(const std::string& text, size_t limit) {
    for (size_t pos = 0; pos < text.size();) {
        size_t end = std::min(text.size(), pos + limit);
        while (end < text.size() && (text[end] & 0xc0) == 0x80) --end;
        DWORD n = 0;
        check(WriteFile(out, text.data()+pos, DWORD(end-pos), &n, nullptr) && n == end-pos, "WriteFile");
        pos = end;
    }
}

static void run(bool sparse) {
    Screen s;
    s.width = cols*2; s.height = rows*2; s.clear();
    std::vector<std::string> data;
    std::vector<std::wstring> wide;
    size_t bytes = 0, capacity = 0;
    for (int f = 0; f <= frames; ++f) {
        for (int y = 0; y < s.height; ++y) for (int x = 0; x < s.width; ++x) {
            const int c = x/2;
            const Color color = (c*317 + (y < rows ? y/2 : y)*917 + f*12345) & 0xffffffu;
            s.buffer[y*s.width+x] = sparse && c%16 != 0 ? 0x203040u : color;
        }
        s.draw();
        data.push_back(s.output_buf);
        if (f) bytes += data.back().size();
        capacity = std::max(capacity, data.back().size());
        auto& w = wide.emplace_back(data.back().size(), L'\0');
        w.resize(convert(data.back(), w.data()));
    }
    std::wstring scratch(capacity, L'\0');
    const char* names[] = {"cout.write", "printf", "fwrite", "WriteFile64K", "WriteFile128K",
                           "WriteFileFrame", "WriteConsoleW", "convert+WriteConsoleW"};
    constexpr int count = sizeof(names)/sizeof(names[0]);
    std::vector<double> samples[count];
    unsigned long long writes[count]{};
    std::vector<CHAR_INFO> reference;
    std::fprintf(report, "%s %zu bytes/frame\n", sparse ? "sparse" : "dense", bytes/frames);
    auto emit = [&](int id, int f) {
        const auto& a = data[f];
        switch (id) {
        case 0: check(bool(std::cout.write(a.data(), a.size()).flush()), "cout"); break;
        case 1: check(std::printf("%s", a.c_str()) == int(a.size()) && !std::fflush(stdout), "printf"); break;
        case 2: check(std::fwrite(a.data(), 1, a.size(), stdout) == a.size() && !std::fflush(stdout), "fwrite"); break;
        case 3: write_bytes(a, 65536); break;
        case 4: write_bytes(a, 131072); break;
        case 5: write_bytes(a, a.size()); break;
        default: {
            const DWORD len = id == 6 ? DWORD(wide[f].size()) : DWORD(convert(a, scratch.data()));
            const auto* ptr = id == 6 ? wide[f].data() : scratch.data();
            DWORD n = 0;
            check(WriteConsoleW(out, ptr, len, &n, nullptr) && n == len, "WriteConsoleW");
        }
        }
    };
    using Clock = std::chrono::steady_clock;
    for (int r = 0; r < rounds; ++r) for (int k = 0; k < count; ++k) {
        const int id = (k + r*3) % count;
        emit(id, 0);
        IO_COUNTERS before{}, after{};
        check(GetProcessIoCounters(GetCurrentProcess(), &before), "I/O counters");
        const auto start = Clock::now();
        for (int f = 1; f <= frames; ++f) emit(id, f);
        const auto elapsed = Clock::now() - start;
        check(GetProcessIoCounters(GetCurrentProcess(), &after), "I/O counters");
        writes[id] += after.WriteOperationCount - before.WriteOperationCount;
        samples[id].push_back(std::chrono::duration<double, std::micro>(elapsed).count()/frames);
        std::vector<CHAR_INFO> cells(cols*rows);
        SMALL_RECT area{0, 0, cols-1, rows-1};
        check(ReadConsoleOutputW(out, cells.data(), {cols,rows}, {0,0}, &area), "readback");
        if (reference.empty()) reference = cells;
        for (size_t i = 0; i < cells.size(); ++i)
            check(cells[i].Char.UnicodeChar == reference[i].Char.UnicodeChar &&
                  cells[i].Attributes == reference[i].Attributes, names[id]);
    }
    for (int id = 0; id < count; ++id) {
        auto& v = samples[id];
        std::sort(v.begin(), v.end());
        std::fprintf(report, "%-23s %.2f us/frame [%.2f, %.2f], ", names[id], v[rounds/2], v.front(), v.back());
        if (id >= 6) std::fprintf(report, "1 WriteConsoleW call/frame\n");
        else std::fprintf(report, "%.1f OS write operations/frame\n", double(writes[id])/(rounds*frames));
    }
}

static void run_refinement() {
    Renderer renderer;
    renderer.set_resolution(cols * 2, rows * 2);
    renderer.set_ssao(false);
    renderer.set_async_io(false);
    renderer.set_ansi_tolerance(4);
    renderer.set_adaptive_ansi(true);
    renderer.set_profiling(true);
    renderer.set_fog(true, {32, 48, 64});
    renderer.render_frame();
    renderer.set_fog(true, {34, 50, 66});
    std::vector<double> times;
    size_t max_bytes = 0;
    int corrected = 0;
    const auto start = std::chrono::steady_clock::now();
    for (int frame = 0; frame < 600; ++frame) {
        renderer.render_frame();
        const auto& p = renderer.get_last_profile();
        if (p.refinement_bytes) {
            check(p.ansi_bytes == p.refinement_bytes && p.ansi_bytes <= 2048, "refinement budget");
            const auto& text = renderer.get_screen()->output_buf;
            corrected += int(std::count(text.begin(), text.end(), 'H'));
            times.push_back(p.io_ms);
            max_bytes = std::max(p.ansi_bytes, max_bytes);
        } else if (corrected == cols * rows) break;
        else platform::sleep_ms(2);
    }
    check(corrected == cols * rows, "refinement coverage");
    const double elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::sort(times.begin(), times.end());
    std::fprintf(report, "%d cells, %zu writes, max %zu bytes, io median %.3f p95 %.3f max %.3f ms, elapsed %.1f ms\n",
                 corrected, times.size(), max_bytes, times[times.size()/2], times[times.size()*95/100], times.back(), elapsed);
}

int main(int argc, char** argv) {
    const bool refine = argc == 2 && std::string_view(argv[1]) == "--refine";
    const bool buffered = argc == 2 && std::string_view(argv[1]) == "--buffered";
    report = std::fopen(refine ? "console_refine.log" : buffered ? "console_buffered.log" : "console_bench.log", "w");
    if (!report) return 1;
    std::setvbuf(report, nullptr, _IONBF, 0);
    FreeConsole();
    check(AllocConsole(), "AllocConsole");
    check(std::freopen("CONOUT$", "r+b", stdout) != nullptr, "CONOUT$");
    static char storage[256 * 1024];
    if (buffered) check(std::setvbuf(stdout, storage, _IOFBF, sizeof(storage)) == 0, "setvbuf");
    out = (HANDLE)_get_osfhandle(_fileno(stdout));
    DWORD mode = 0;
    check(GetConsoleMode(out, &mode) && SetConsoleMode(out, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING), "VT");
    check(SetConsoleOutputCP(CP_UTF8), "codepage");
    CONSOLE_SCREEN_BUFFER_INFO info{};
    check(GetConsoleScreenBufferInfo(out, &info), "console size");
    check(SetConsoleScreenBufferSize(out, {std::max<SHORT>(cols+1, info.dwSize.X),
                                           std::max<SHORT>(rows+1, info.dwSize.Y)}), "buffer size");
    SMALL_RECT window{0, 0, cols, rows};
    check(SetConsoleWindowInfo(out, TRUE, &window), "window size");
    if (refine) {
        run_refinement();
        std::fclose(report);
        return 0;
    }
    std::fprintf(report, "%dx%d VT CP%u, %d rounds of %d frames, stdout: %s\n", cols, rows,
                 GetConsoleOutputCP(), rounds, frames, buffered ? "256 KiB" : "default");
    run(false);
    run(true);
    std::fclose(report);
}
