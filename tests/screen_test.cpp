#include "render_engine.h"
#include <cassert>
#include <limits>

static void test_ansi_spans() {
    Screen s;
    s.width = 146; s.height = 4; // 73 cells, including two mask boundaries and a tail.
    s.clear(); s.draw();
    auto cell = [&](int x, Color c) {
        const int i = 2*x;
        s.buffer[i] = s.buffer[i+1] = s.buffer[i+s.width] = s.buffer[i+s.width+1] = c;
    };
    for (int x : {0,2,31,32,33,63,64,72}) cell(x,0x112233);
    s.draw();
    assert(s.output_buf == "\x1b[?2026h\x1b[1H\x1b[48;2;17;34;51m \x1b[C \x1b[28C   \x1b[29C  \x1b[7C \x1b[?2026l");
    assert(s.prev_buffer == s.buffer);
    s.color_diff_threshold = 2;
    cell(32,0x112235); cell(33,0x112236); s.draw();
    assert(s.prev_buffer[64] == 0x112233 && s.prev_buffer[66] == 0x112236);
    cell(32,0x112236); s.draw();
    assert(s.prev_buffer[64] == 0x112236);
    s.color_diff_threshold = 0;
    for (int x=0; x<73; ++x) cell(x,0x303030 + x);
    s.prev_buffer.clear(); s.draw();
    const auto exact = s.output_buf;
    s.ansi_tolerance = 4; s.draw();
    assert(s.output_buf.find("\x1b[2J") != std::string::npos && s.output_buf.size() < exact.size());
    assert(s.output_buf.find("48;2;48;48;53m") != std::string::npos); // no tolerance drift
    s.ansi_tolerance = 0; s.draw();
    assert(s.output_buf == exact);
}

int main() {
    test_ansi_spans();
    Screen s;
    s.width = 4;
    s.height = 2;
    s.clear();
    s.draw();
    assert(s.output_buf.find("\x1b[2J") != std::string::npos);
    s.draw();
    assert(s.output_buf == "\x1b[?2026h\x1b[?2026l");
    s.width = 2;
    s.height = 4;
    s.draw();
    assert(s.output_buf.find("\x1b[2J") != std::string::npos);
    std::string band;
    s.draw_band(-1, 1, false, band);
    assert(band.empty());
    s.draw_band(0, 3, false, band);
    assert(band.empty());
    s.prev_buffer.clear();
    s.draw_band(0, 2, false, band);
    assert(!band.empty());
    s.width = 40;
    s.height = 2;
    s.clear();
    s.draw();
    assert(s.output_buf.find(std::string(20, ' ')) != std::string::npos);
    s.color_diff_threshold = 1;
    s.buffer[0] = 1;
    s.draw();
    assert(s.prev_buffer[0] == 0);
    s.buffer[0] = 2;
    s.draw();
    assert(s.prev_buffer[0] == 2);

    for (int i = 0; i < 10; ++i) {
        Screen::calculate_fps(0);
        Screen::calculate_fps(std::numeric_limits<double>::quiet_NaN());
        Screen::calculate_fps(20);
    }
    assert(Screen::get_fps() == 50);
    const auto jitter = Screen::halton_jitter(1);
    assert(jitter.u == 0 && std::abs(jitter.v + 1.0f / 6.0f) < 1e-6f);
    s.width = s.height = 2;
    s.buffer = { 0, 0xffffff, 0, 0xffffff };
    s.apply_fxaa();
    assert(s.buffer[1] == 0xffffff);
    s.apply_taa();
    s.buffer = { 0xffffff, 0, 0xffffff, 0 };
    s.apply_taa();
    assert(s.buffer[0] == 0xbcbcbc);
    s.width = 4;
    s.height = 1;
    s.buffer = { 0, 0xffffff, 0, 0xffffff };
    s.apply_taa();
    assert(s.get_taa_frame_count() == 1 && s.buffer[0] == 0);
    s.width = s.height = 2;
    s.apply_ssaa();
    assert(s.buffer.size() == 1 && s.buffer[0] == 0xbcbcbc);

    Layer2D l(40, 20);
    const Vec3 fg(255, 0, 0), bg(0, 0, 255);
    std::vector<Color> out(800, 123);
    l.set_cell(1, 1, 'A', fg, bg);
    l.set_cell(5, 5, ' ', fg, bg);
    l.composite_to(out, 40, 20);
    assert(out[0] == 123 && out[41] == pack_color(bg) && out[42] == pack_color(fg));
    assert(out[205] == pack_color(bg));
    l.fill_rect(0, 0, 1, 1, bg);
    assert(!l.cell(1, 1).has_text);
    l.set_cell(1, 1, 'A', fg, bg);
    l.composite_to(out, 40, 20);
    assert(out[42] == pack_color(fg));
    l.clear();
    Label label(0, 0, "A", fg);
    label.draw(l);
    assert(l.cell(0, 0).transparent && !l.cell(1, 0).transparent);
    l.draw_text(0, 0, "A", fg, bg, 0.03f);
    l.composite_to(out, 40, 20);
    assert(out[0] == pack_color(bg) && out[1] == pack_color(fg));
    int clicks = 0;
    Button button(0.25f, 0.25f, "OK", [&] { ++clicks; }, bg, fg);
    l.clear();
    button.draw(l);
    for (int y = 0; y < 20; ++y)
        for (int x = 0; x < 40; ++x) {
            const bool hit = button.handle_click((x + 0.5f) / 40, (y + 0.5f) / 20);
            assert(hit == !l.cell(x, y).transparent);
        }
    assert(clicks == 14 * 9);
    button.set_size(0.25f, 0.25f);
    l.clear();
    button.draw(l);
    assert(!l.cell(19, 9).transparent && l.cell(20, 9).transparent);
    assert(!button.handle_click(0.5f, 0.25f));
}
