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
    for (int x = 0; x < 6; ++x) cell(x, 0x123456);
    s.draw();
    cell(0, 0); cell(3, 0); s.draw();
    assert(s.output_buf.find("\x1b[2C") != std::string::npos);
    cell(0, 0x123456); cell(3, 0x123456); s.draw();
    assert(s.output_buf == "\x1b[?2026h\x1b[1H\x1b[48;2;18;52;86m    \x1b[?2026l");
}

static void test_ansi_lookahead() {
    Screen s;
    s.width = 8; s.height = 2; s.clear();
    auto cell = [&](int col, Color top, Color bottom) {
        s.buffer[col*2] = s.buffer[col*2+1] = top;
        s.buffer[col*2+8] = s.buffer[col*2+9] = bottom;
    };
    for (int col = 0; col < 4; ++col) {
        const Color c = col % 2 ? 0xabcdef : 0x123456;
        cell(col, c, c);
    }
    s.draw();
    assert(s.output_buf.find("\x1b[38;2;171;205;239;48;2;18;52;86m \xe2\x96\x88 \xe2\x96\x88") != std::string::npos);
    // Both channels can share their midpoint at the tolerance boundary.
    s.ansi_tolerance = 4;
    cell(0, 0x102030, 0xb0c0d0);
    cell(1, 0x182838, 0xb8c8d8);
    cell(2, 0x192939, 0xb9c9d9);
    s.draw();
    assert(s.output_buf.find("38;2;20;36;52;48;2;180;196;212m\xe2\x96\x80\xe2\x96\x80\x1b[") != std::string::npos);
    // Delta comparison must use the actual midpoint, not either source color.
    cell(0, 0x0f1f2f, 0xafbfcf);
    s.draw();
    assert(s.output_buf.find("38;2;15;31;47;48;2;175;191;207m") != std::string::npos);
    s.ansi_tolerance = 0;
    cell(0, 0, 0); cell(1, 0x123456, 0xabcdef); cell(2, 0, 0);
    s.draw();
    cell(0, 0xabcdef, 0x123456); cell(2, 0xabcdef, 0x123456);
    s.draw();
    assert(s.output_buf.find("\xe2\x96\x80\xe2\x96\x84\xe2\x96\x80") != std::string::npos);
}

static void test_idle_refinement() {
    Screen s;
    s.width = 80; s.height = 48; s.clear();
    s.ansi_tolerance = 4;
    s.color_diff_threshold = 3;
    s.draw();
    std::fill(s.buffer.begin(), s.buffer.end(), 0x020202u);
    s.draw();
    assert(s.refine_ansi(16) == 0);
    s.adaptive_encode_level = 1;
    assert(s.refine_ansi(2048) == 0);
    s.adaptive_encode_level = 0;
    int corrections = 0;
    for (int frame = 0; frame < 80; ++frame) {
        s.draw();
        s.output_buf.clear(); // Renderer trims the unchanged frame.
        const size_t bytes = s.refine_ansi(1024);
        assert(bytes == s.output_buf.size() && bytes <= 1024);
        if (!bytes) continue;
        assert(s.output_buf.starts_with("\x1b[?2026h") && s.output_buf.ends_with("\x1b[?2026l"));
        const auto n = std::count(s.output_buf.begin(), s.output_buf.end(), 'H');
        assert(n > 0 && n <= 30);
        corrections += int(n);
        if (!frame) {
            unsigned quadrants = 0;
            for (int y = 0; y < s.height; y += 2) for (int x = 0; x < s.width; x += 2)
                if (s.prev_buffer[y*s.width+x]) quadrants |= 1u << ((x >= 40) + 2*(y >= 24));
            assert(quadrants == 15);
        }
    }
    assert(corrections == 40*24 && s.prev_buffer == s.buffer);
    assert(s.refine_ansi(2048) == 0);

    Screen mixed;
    mixed.width = 4; mixed.height = 2; mixed.ansi_tolerance = 4;
    mixed.buffer = {0x404040,0x404040,0,0, 0x484848,0x484848,0,0};
    mixed.set_overlay_pixel(2, 0, 0x112233);
    mixed.draw();
    const auto initial = mixed.output_buf.size();
    const size_t added = mixed.refine_ansi(128);
    assert(added > 0 && mixed.output_buf.size() == initial + added);
    assert(mixed.output_buf.ends_with("\x1b[1H\x1b[38;2;64;64;64;48;2;72;72;72m\xe2\x96\x80\x1b[?2026l"));
    assert(mixed.refine_ansi(128) == 0); // No repeat and no overlay overwrite.
    mixed.draw();
    assert(mixed.output_buf == "\x1b[?2026h\x1b[?2026l");
}

static void test_block_output() {
    for (auto mode : {TerminalProtocol::AnsiHalf, TerminalProtocol::AnsiFull}) {
        Screen s;
        s.protocol = mode;
        s.width = 320; s.height = 2;
        s.clear(); s.draw();
        s.set_overlay_pixel(0, 0, 0xffffff);
        s.set_overlay_pixel(319, 0, 0xffffff);
        s.draw();
        assert(s.output_buf.find("\x1b[318C") != std::string::npos);
        s.buffer[0] = 0x010203;
        s.draw();
        assert(s.output_buf.empty());
        s.clear_overlay(); s.draw();
        assert(s.output_buf.find(";2;1;2;3") != std::string::npos);
        s.draw();
        assert(s.output_buf.empty());
    }
}

int main() {
    test_ansi_spans();
    test_ansi_lookahead();
    test_idle_refinement();
    test_block_output();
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

    // Kitty Graphics Protocol & Sixel encoding checks
    Screen ps;
    ps.width = 40;
    ps.height = 30;
    ps.buffer.assign(40 * 30, 0xFF0000u);
    ps.protocol = TerminalProtocol::Kitty;
    ps.draw();
    assert(ps.output_buf.find("\x1b_Ga=T,f=24,s=40,v=30,i=1,C=1,q=2,m=1;") != std::string::npos);
    assert(ps.output_buf.find("\x1b_Gm=0;") != std::string::npos);
    assert(ps.output_buf.find("\x1b[?2026l") != std::string::npos);
    ps.draw();
    assert(ps.output_buf.empty()); // idle frame emits 0 bytes

    // Switch to Sixel: should force full frame + emit DCS + palette + RLE + ST
    ps.protocol = TerminalProtocol::Sixel;
    ps.buffer[0] = 0x00FF00u;
    ps.draw();
    assert(ps.output_buf.find("\x1bP0;1;0q\"1;1;40;30") != std::string::npos);
    assert(ps.output_buf.find(";2;100;0;0") != std::string::npos);
    assert(ps.output_buf.find(";2;0;100;0") != std::string::npos);
    assert(ps.output_buf.find("!40") != std::string::npos); // RLE run of 40 pixels
    assert(ps.output_buf.find("\x1b\\") != std::string::npos);
    ps.draw();
    assert(ps.output_buf.empty()); // idle frame emits 0 bytes

    // Half-block and Full-block ANSI modes
    ps.protocol = TerminalProtocol::AnsiHalf;
    ps.width = 4; ps.height = 4;
    ps.buffer.assign(16, 0x112233u);
    ps.draw();
    assert(ps.output_buf.find("\x1b[48;2;17;34;51m    ") != std::string::npos);
    ps.buffer[0] = 0xff0000;
    ps.buffer[1] = 0x00ff00;
    ps.buffer[6] = 0x0000ff;
    ps.buffer[2] = ps.buffer[1];
    ps.draw();
    assert(ps.output_buf == "\x1b[?2026h\x1b[1H\x1b[38;2;255;0;0;48;2;17;34;51m\xE2\x96\x80"
                            "\x1b[38;2;0;255;0m\xE2\x96\x80\x1b[48;2;0;0;255m\xE2\x96\x80\x1b[?2026l");
    ps.draw();
    assert(ps.output_buf.empty());

    ps.protocol = TerminalProtocol::AnsiFull;
    ps.width = 4; ps.height = 2;
    ps.buffer.assign(8, 0x445566u);
    ps.draw();
    assert(ps.output_buf.find("\x1b[48;2;68;85;102m ") != std::string::npos);
    ps.draw();
    assert(ps.output_buf.empty());

    // Cell-level state diffing: pixels changing while resolving to the exact same (fg, bg, mask) emit nothing.
    Screen cc;
    cc.width = 16; cc.height = 8; // 8x4 cells
    cc.clear();
    cc.buffer[0] = 0x000000u; cc.buffer[1] = 0x000000u;
    cc.buffer[cc.width] = 0x101010u; cc.buffer[cc.width + 1] = 0x101010u;
    cc.draw();
    // Change bottom two pixels to (0x0E0E0E, 0x121212) -> 2-color cluster averages to 0x101010!
    // Wait: 3 distinct colors triggers clustering; (0x00,0x00) and (0x0E,0x12) -> avg(0x0E,0x12)=0x10!
    cc.buffer[cc.width] = 0x0E0E0Eu; cc.buffer[cc.width + 1] = 0x121212u;
    cc.draw();
    assert(cc.output_buf == "\x1b[?2026h\x1b[?2026l");

    // Terminal scroll pre-compensation (DCH / SU) shifts prev_buffer & emits scroll prefix
    Screen sc;
    sc.width = 20; sc.height = 12; // 10x6 cells
    sc.clear();
    for (int y = 0; y < sc.height; ++y)
        for (int x = 0; x < sc.width; ++x)
            sc.buffer[(size_t)y * (size_t)sc.width + (size_t)x] = (x >= 4 && x < 12) ? 0xAABBCCu : 0x102030u;
    sc.draw();
    // Shift content left by 2 cells (4 pixels) and up by 1 cell (2 pixels)
    std::vector<Color> shifted(sc.buffer.size(), 0x445566u);
    for (int y = 0; y < sc.height - 2; ++y)
        for (int x = 0; x < sc.width - 4; ++x)
            shifted[(size_t)y * (size_t)sc.width + (size_t)x] =
                sc.buffer[(size_t)(y + 2) * (size_t)sc.width + (size_t)(x + 4)];
    sc.buffer.swap(shifted);
    std::string sprefix;
    assert(sc.apply_terminal_scroll(-2, -1, sprefix));
    assert(sprefix.find("\x1b[1S") != std::string::npos);
    assert(sprefix.find("2P") != std::string::npos);
    sc.draw();
    // Interior cells matched via shifted prev_buffer, so only the exposed right/bottom border is redrawn
    assert(sc.output_buf.find("\x1b[1;1H") == std::string::npos);

    // Motion flow estimation: horizontal pan produces high consensus and exact shift; forward zoom produces low consensus
    Screen mf;
    mf.width = 160; mf.height = 80;
    mf.z_buffer.assign(160 * 80, 0.1f); // z = 10 everywhere
    // Translate camera right by +2.0m -> points move left in view space (x' = x - 2)
    Mat4 pan_mat(Vec4(1, 0, 0, -2.0f), Vec4(0, 1, 0, 0), Vec4(0, 0, 1, 0), Vec4(0, 0, 0, 1));
    auto flow_pan = mf.estimate_motion_flow(pan_mat, 80.0f, 80.0f, 80.0f, 80.0f, 160, 80, 2, 2);
    assert(flow_pan.consensus > 0.9f);
    assert(std::fabs(flow_pan.med_dx_px - (-16.0f)) < 0.1f); // -2/10 * 80 = -16px
    assert(std::fabs(flow_pan.med_dy_px) < 0.1f);

    // Forward zoom (z' = z - 4 -> z = 6): radial expansion has low consensus around median (0, 0)
    Mat4 zoom_mat(Vec4(1, 0, 0, 0), Vec4(0, 1, 0, 0), Vec4(0, 0, 1, -4.0f), Vec4(0, 0, 0, 1));
    auto flow_zoom = mf.estimate_motion_flow(zoom_mat, 80.0f, 80.0f, 80.0f, 80.0f, 160, 80, 2, 2);
    assert(flow_zoom.consensus < 0.4f && flow_zoom.mean_speed_cells > 5.0f);

    // Adaptive encode level: downsamples 2x2 -> 1x2 / 1x1 without changing resolution or emitting \x1b[2J
    Screen ad;
    ad.width = 16; ad.height = 8;
    ad.clear();
    ad.buffer[0] = 0x200000u; ad.buffer[1] = 0x200000u;
    ad.buffer[ad.width] = 0x000040u; ad.buffer[ad.width + 1] = 0x000040u;
    ad.adaptive_encode_level = 2; // full-block avg4 = 0x100020
    ad.draw();
    assert(ad.output_buf.find("48;2;16;0;32m") != std::string::npos);
    ad.adaptive_encode_level = 0; // resharpen to quarter-block without \x1b[2J clear!
    ad.draw();
    assert(ad.output_buf.find("\x1b[2J") == std::string::npos);
    assert(ad.output_buf.find("\xE2\x96\x80") != std::string::npos); // ▀ sharpens cell 0

    // Protocol switch at same dimensions does not emit \x1b[2J
    ad.protocol = TerminalProtocol::AnsiHalf;
    ad.draw();
    assert(ad.output_buf.find("\x1b[2J") == std::string::npos);
    assert(ad.output_buf.find("\x1b[?2026h\x1b[H") != std::string::npos);

    // Architectural two-plane separation: Overlay plane stays crisp quarter-block & exact RGB
    // even when adaptive_encode_level == 2 (AnsiFull) and ansi_tolerance > 0 degrade Scene cells.
    Screen ov;
    ov.width = 16; ov.height = 8;
    ov.clear();
    // Scene cell (col=1): mixed colors -> downsampled to avg4 solid space under adaptive=2
    ov.buffer[2] = 0x200000u; ov.buffer[3] = 0x200000u;
    ov.buffer[ov.width + 2] = 0x000040u; ov.buffer[ov.width + 3] = 0x000040u;
    // Overlay pixel at cell (col=0) top-left subpixel only -> crisp ▘ (mask=1) with exact RGB!
    ov.set_overlay_pixel(0, 0, 0xF0F4F8u);
    ov.adaptive_encode_level = 2;
    ov.ansi_tolerance = 16;
    ov.draw();
    assert(ov.output_buf.find("\xE2\x96\x98") != std::string::npos); // ▘ crisp overlay cell!
    assert(ov.output_buf.find("38;2;240;244;248") != std::string::npos); // exact UI fg!
    assert(ov.output_buf.find("48;2;16;0;32m") != std::string::npos);    // scene col=1 still degraded!
    // Scene buffer must remain completely untouched by UI overlay in Console presenter path
    assert(ov.buffer[0] == 0u);
    // Clearing overlay cleanly restores underlying Scene pixel on next frame
    ov.clear_overlay();
    ov.draw();
    assert(ov.output_buf.find("\xE2\x96\x98") == std::string::npos);

    // Layer2D composited onto Screen Overlay plane + flatten_overlay_to_buffer (Offscreen contract)
    Screen lscr;
    lscr.width = 16; lscr.height = 8;
    lscr.clear();
    std::fill(lscr.buffer.begin(), lscr.buffer.end(), 0x102030u);
    Layer2D ui(16, 8);
    ui.set_cell(4, 2, ' ', Vec3(255, 255, 255), Vec3(220, 40, 60));
    ui.composite_overlay(lscr);
    assert(lscr.has_overlay && lscr.buffer[(size_t)2 * 16 + 4] == 0x102030u);
    lscr.flatten_overlay_to_buffer();
    assert(lscr.buffer[(size_t)2 * 16 + 4] == pack_color(Vec3(220, 40, 60)));

    // Aspect-compensated Layer2D border & line stroke width under ANSI (1:2 pixel aspect)
    Layer2D ansi_ui(16, 8);
    ansi_ui.set_stroke_for(TerminalProtocol::Ansi, 1);
    assert(ansi_ui.stroke_x() == 2 && ansi_ui.stroke_y() == 1);
    ansi_ui.draw_border(0.0f, 0.0f, 1.0f, 1.0f, Vec3(255, 255, 255));
    // Left edge is 2px thick, interior starts at x=2, top/bottom edges are 1px thick
    assert(!ansi_ui.cell(0, 3).transparent && !ansi_ui.cell(1, 3).transparent && ansi_ui.cell(2, 3).transparent);
    assert(!ansi_ui.cell(14, 3).transparent && !ansi_ui.cell(15, 3).transparent && ansi_ui.cell(13, 3).transparent);
    assert(!ansi_ui.cell(8, 0).transparent && ansi_ui.cell(8, 1).transparent);
    assert(!ansi_ui.cell(8, 7).transparent && ansi_ui.cell(8, 6).transparent);
    ansi_ui.clear();
    ansi_ui.draw_line(0.5f, 0.25f, 0.5f, 0.75f, Vec3(255, 0, 0)); // vertical line at x=8 -> 2px wide
    assert(!ansi_ui.cell(7, 4).transparent && !ansi_ui.cell(8, 4).transparent && ansi_ui.cell(9, 4).transparent);
    ansi_ui.set_stroke_for(TerminalProtocol::Sixel, 1);
    assert(ansi_ui.stroke_x() == 1 && ansi_ui.stroke_y() == 1);

    // Low-contrast 2x2 collapse + tolerant prev_cells cache skipping + adaptive_tol_boost without \x1b[2J
    Screen comp;
    comp.width = 16; comp.height = 8;
    comp.clear();
    comp.ansi_tolerance = 4;
    comp.buffer[0] = 0x404040u; comp.buffer[1] = 0x404040u;
    comp.buffer[comp.width] = 0x484848u; comp.buffer[comp.width + 1] = 0x484848u; // contrast=8 <= solid_tol(10)
    comp.draw();
    assert(comp.output_buf.find("48;2;68;68;68m") != std::string::npos); // collapsed to exact avg4 (0x44)
    comp.buffer[0] = 0x424242u; comp.buffer[1] = 0x424242u;
    comp.buffer[comp.width] = 0x464646u; comp.buffer[comp.width + 1] = 0x464646u; // still 0x44 avg4 / within tol
    comp.adaptive_tol_boost = 2; // dynamic boost must NOT emit \x1b[2J
    comp.draw();
    assert(comp.output_buf.find("\x1b[2J") == std::string::npos);
    assert(comp.output_buf == "\x1b[?2026h\x1b[?2026l");
}
