int Screen::fps = 0;
double Screen::fps_min = 1e9;
double Screen::fps_max = 0;
std::string Screen::fps_display = "FPS: 0/0";

Screen::Screen() {
    width = height = 0;
    SSAA = false;
    show_fps = false;
}
void
Screen::init() {
    platform::console_init();
}
void
Screen::update() {
    if (protocol == TerminalProtocol::Ansi)
        platform::console_get_size(width, height, 2, 2);
    else if (protocol == TerminalProtocol::AnsiHalf)
        platform::console_get_size(width, height, 1, 2);
    else if (protocol == TerminalProtocol::AnsiFull)
        platform::console_get_size(width, height, 1, 1);
    else
        platform::console_get_pixel_size(width, height);
}

void
Screen::set_pixel(const int& x, const int& y, const Vec3& color, const float& z) {
    if (x < 0 || x >= width || y < 0 || y >= height)
        return;
    const float iz = (z > 1e-6f) ? (1.0f / z) : 1e6f;
    size_t i = (size_t)x + (size_t)y * (size_t)width;
    if (iz <= z_buffer[i])
        return;
    z_buffer[i] = iz;
    buffer[i] = pack_color(color);
}
bool
Screen::depth_test(int x, int y, float z) const {
    if (x < 0 || x >= width || y < 0 || y >= height)
        return false;
    const float iz = (z > 1e-6f) ? (1.0f / z) : 1e6f;
    size_t i = (size_t)x + (size_t)y * (size_t)width;
    return iz > z_buffer[i];
}

void
Screen::clear() {
    const size_t count = width > 0 && height > 0 ? (size_t)width * (size_t)height : 0;
    buffer.assign(count, 0);
    z_buffer.assign(count, 0);
    clear_overlay();
}

void
Screen::clear_overlay() {
    if (!overlay_buffer.empty())
        std::fill(overlay_buffer.begin(), overlay_buffer.end(), 0);
    if (!overlay_row_active.empty())
        std::fill(overlay_row_active.begin(), overlay_row_active.end(), 0);
    has_overlay = false;
}

void
Screen::set_overlay_pixel(int x, int y, Color rgb) {
    if (x < 0 || x >= width || y < 0 || y >= height)
        return;
    const size_t pc = (size_t)width * (size_t)height;
    if (overlay_buffer.size() != pc)
        overlay_buffer.assign(pc, 0);
    const size_t rows = (size_t)(height / 2);
    if (overlay_row_active.size() != rows)
        overlay_row_active.assign(rows, 0);
    overlay_buffer[(size_t)y * (size_t)width + (size_t)x] = 0xFF000000u | (rgb & 0xFFFFFFu);
    has_overlay = true;
    const size_t cy = (size_t)(y >> 1);
    if (cy < rows)
        overlay_row_active[cy] = 1;
}

void
Screen::flatten_overlay_to_buffer() {
    if (!has_overlay || overlay_buffer.size() != buffer.size())
        return;
    const size_t n = buffer.size();
    for (size_t i = 0; i < n; ++i) {
        const Color ov = overlay_buffer[i];
        if (ov & 0xFF000000u)
            buffer[i] = ov & 0xFFFFFFu;
    }
}

struct U8AnsiLut {
    uint32_t semi_word[256];
    uint8_t semi_len[256];
    uint32_t end_word[256];
    uint8_t end_len[256];
    uint32_t plain_word[256];
    uint8_t plain_len[256];
    U8AnsiLut() {
        for (int i = 0; i < 256; ++i) {
            char b[4] = { 0, 0, 0, 0 };
            int n = 0;
            if (i >= 100) {
                b[0] = (char)('0' + i / 100);
                b[1] = (char)('0' + (i / 10) % 10);
                b[2] = (char)('0' + i % 10);
                n = 3;
            } else if (i >= 10) {
                b[0] = (char)('0' + i / 10);
                b[1] = (char)('0' + i % 10);
                n = 2;
            } else {
                b[0] = (char)('0' + i);
                n = 1;
            }
            std::memcpy(&plain_word[i], b, 4);
            plain_len[i] = (uint8_t)n;
            b[n] = ';';
            std::memcpy(&semi_word[i], b, 4);
            semi_len[i] = (uint8_t)(n + 1);
            b[n] = 'm';
            std::memcpy(&end_word[i], b, 4);
            end_len[i] = (uint8_t)(n + 1);
        }
    }
    static inline const U8AnsiLut& get() {
        static const U8AnsiLut inst;
        return inst;
    }
};

static inline void
write_u8_raw(char*& dst, int v) {
    const auto& lut = U8AnsiLut::get();
    const int idx = v & 0xFF;
    std::memcpy(dst, &lut.plain_word[idx], 4);
    dst += lut.plain_len[idx];
}

static inline void
write_uint_raw(char*& dst, int v) {
    if (v < 256 && v >= 0) {
        write_u8_raw(dst, v);
        return;
    }
    char tmp[12];
    int n = 0;
    unsigned u = (unsigned)v;
    do {
        tmp[n++] = (char)('0' + (u % 10u));
        u /= 10u;
    } while (u);
    while (n > 0)
        *dst++ = tmp[--n];
}

static inline void
write_spans_raw(char*& dst, int cnt) {
    if (cnt <= 0)
        return;
    std::memset(dst, ' ', (size_t)cnt);
    dst += cnt;
}

static inline uint64_t
load_u64_unaligned(const void* p) {
    uint64_t v;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

size_t
Screen::draw_band_raw(int y_start, int y_end, bool full, char* base_ptr) {
    const int w = width;
    const int cols = w / 2;
    const int thresh = std::clamp(color_diff_threshold, 0, 255);
    if (!base_ptr || !draw_band_max_bytes(y_start, y_end) || buffer.size() < (size_t)w * (size_t)height)
        return 0;
    // Standalone callers can request a delta without having allocated history.
    full = full || prev_buffer.size() != buffer.size();

    char* dst = base_ptr;
    const auto& lut = U8AnsiLut::get();

    static constexpr char kQuadGlyphs[16][4] = {
        "   ",          // 0000
        "\xE2\x96\x98", // 0001 ▘ TL
        "\xE2\x96\x9D", // 0010 ▝ TR
        "\xE2\x96\x80", // 0011 ▀ TL+TR
        "\xE2\x96\x96", // 0100 ▖ BL
        "\xE2\x96\x8C", // 0101 ▌ TL+BL
        "\xE2\x96\x9E", // 0110 ▞ TR+BL
        "\xE2\x96\x9B", // 0111 ▛ TL+TR+BL
        "\xE2\x96\x97", // 1000 ▗ BR
        "\xE2\x96\x9A", // 1001 ▚ TL+BR
        "\xE2\x96\x90", // 1010 ▐ TR+BR
        "\xE2\x96\x9C", // 1011 ▜ TL+TR+BR
        "\xE2\x96\x84", // 1100 ▄ BL+BR
        "\xE2\x96\x99", // 1101 ▙ TL+BL+BR
        "\xE2\x96\x9F", // 1110 ▟ TR+BL+BR
        "\xE2\x96\x88"  // 1111 █
    };

    auto write_rgb_m = [&](Color c) {
        const uint32_t r = (c >> 16) & 0xFFu, g = (c >> 8) & 0xFFu, b = c & 0xFFu;
        std::memcpy(dst, &lut.semi_word[r], 4); dst += lut.semi_len[r];
        std::memcpy(dst, &lut.semi_word[g], 4); dst += lut.semi_len[g];
        std::memcpy(dst, &lut.end_word[b], 4);  dst += lut.end_len[b];
    };
    auto write_rgb_semi = [&](Color c) {
        const uint32_t r = (c >> 16) & 0xFFu, g = (c >> 8) & 0xFFu, b = c & 0xFFu;
        std::memcpy(dst, &lut.semi_word[r], 4); dst += lut.semi_len[r];
        std::memcpy(dst, &lut.semi_word[g], 4); dst += lut.semi_len[g];
        std::memcpy(dst, &lut.semi_word[b], 4); dst += lut.semi_len[b];
    };

    Color last_fg = 0xFFFFFFFFu, last_bg = 0xFFFFFFFFu;
    auto emit_bg = [&](Color c) {
        if (c != last_bg) {
            std::memcpy(dst, "\x1b[48;2; ", 8);
            dst += 7;
            write_rgb_m(c);
            last_bg = c;
        }
    };
    auto emit_fg_bg = [&](Color fg, Color bg) {
        const bool ch_fg = (fg != last_fg);
        const bool ch_bg = (bg != last_bg);
        if (ch_fg && ch_bg) {
            std::memcpy(dst, "\x1b[38;2; ", 8);
            dst += 7;
            write_rgb_semi(fg);
            std::memcpy(dst, "48;2;   ", 8);
            dst += 5;
            write_rgb_m(bg);
            last_fg = fg;
            last_bg = bg;
        } else if (ch_fg) {
            std::memcpy(dst, "\x1b[38;2; ", 8);
            dst += 7;
            write_rgb_m(fg);
            last_fg = fg;
        } else if (ch_bg) {
            emit_bg(bg);
        }
    };
    const int tolerance = std::clamp(ansi_tolerance + adaptive_tol_boost, 0, 32);
    auto near_color = [](Color a, Color b, int limit) {
        if (a == b) return true;
        if (!limit || b > 0xffffffu) return false;
        return std::abs(int(a >> 16) - int(b >> 16)) <= limit &&
               std::abs(int((a >> 8) & 255) - int((b >> 8) & 255)) <= limit &&
               std::abs(int(a & 255) - int(b & 255)) <= limit;
    };
    auto emit_solid_raw = [&](Color c, int run, Color& emitted_fg, Color& emitted_bg, uint8_t& emitted_mask) {
        if (last_bg == c || (tolerance && near_color(c, last_bg, tolerance))) {
            write_spans_raw(dst, run);
            emitted_fg = 0u; emitted_bg = last_bg; emitted_mask = 0;
        } else if (run <= 4 && (last_fg == c || (tolerance && near_color(c, last_fg, tolerance)))) {
            // A short run of full blocks costs less than an SGR background change.
            for (int i = 0; i < run; ++i) {
                std::memcpy(dst, kQuadGlyphs[15], 4);
                dst += 3;
            }
            emitted_fg = last_fg; emitted_bg = 0u; emitted_mask = 15;
        } else {
            emit_bg(c);
            write_spans_raw(dst, run);
            emitted_fg = 0u; emitted_bg = c; emitted_mask = 0;
        }
    };
    auto pack_avg = [](int sr, int sg, int sb, int cnt) -> Color {
        if (cnt == 1)
            return ((Color)sr << 16) | ((Color)sg << 8) | (Color)sb;
        if (cnt == 2)
            return ((Color)(sr >> 1) << 16) | ((Color)(sg >> 1) << 8) | (Color)(sb >> 1);
        // Exact integer division by 3 for 0..765: (sum * 21846) >> 16
        return ((Color)((sr * 21846) >> 16) << 16) |
               ((Color)((sg * 21846) >> 16) << 8) |
               (Color)((sb * 21846) >> 16);
    };
    const bool use_cell_cache = (prev_cells.size() == (size_t)cols * (size_t)(height / 2));
    const bool ov_cur = has_overlay && overlay_buffer.size() == (size_t)w * (size_t)height;
    const bool ov_prev = !full && prev_has_overlay && prev_overlay_buffer.size() == (size_t)w * (size_t)height;
    auto cell_is_solid = [](const EncodedCell& e) { return e.mask == 0 || e.mask == 15; };
    auto cell_solid_color = [](const EncodedCell& e) { return e.mask == 0 ? e.bg : e.fg; };
    auto cell_matches_tol = [&](const EncodedCell& a, const EncodedCell& b, int limit) {
        if (b.mask == 255) return false;
        if (cell_is_solid(a) && cell_is_solid(b))
            return near_color(cell_solid_color(a), cell_solid_color(b), limit);
        if (a.mask == b.mask)
            return near_color(a.fg, b.fg, limit) && near_color(a.bg, b.bg, limit);
        if (a.mask == (uint8_t)(b.mask ^ 15))
            return near_color(a.fg, b.bg, limit) && near_color(a.bg, b.fg, limit);
        return false;
    };
    auto avg4_color = [](Color c0, Color c1, Color c2, Color c3) -> Color {
        const int r = (int)((c0 >> 16) & 0xFF) + (int)((c1 >> 16) & 0xFF) + (int)((c2 >> 16) & 0xFF) + (int)((c3 >> 16) & 0xFF);
        const int g = (int)((c0 >> 8) & 0xFF) + (int)((c1 >> 8) & 0xFF) + (int)((c2 >> 8) & 0xFF) + (int)((c3 >> 8) & 0xFF);
        const int b = (int)(c0 & 0xFF) + (int)(c1 & 0xFF) + (int)(c2 & 0xFF) + (int)(c3 & 0xFF);
        return ((Color)(r >> 2) << 16) | ((Color)(g >> 2) << 8) | (Color)(b >> 2);
    };

    const bool resharpen = !full && (adaptive_encode_level < prev_encode_level);
    // A mask covers 32 console cells. Compute it once even when most of the row
    // changes, instead of probing the same vector again after each emitted glyph.
    for (int y = y_start; y < y_end; ++y) {
        const size_t offset = (size_t)(2 * y) * w;
        const size_t row_cell_off = (size_t)y * (size_t)cols;
        const Color* top = buffer.data() + offset;
        const Color* bottom = top + w;
        Color* old_top = prev_buffer.size() == buffer.size() ? prev_buffer.data() + offset : nullptr;
        Color* old_bottom = old_top ? old_top + w : nullptr;
        const bool row_ov_now = ov_cur && (size_t)y < overlay_row_active.size() && overlay_row_active[(size_t)y] != 0;
        const bool row_ov_prev = ov_prev && (size_t)y < prev_overlay_row_active.size() && prev_overlay_row_active[(size_t)y] != 0;
        const Color* ov_top = row_ov_now ? overlay_buffer.data() + offset : nullptr;
        const Color* ov_bot = ov_top ? ov_top + w : nullptr;
        Color* old_ov_top = prev_overlay_buffer.size() == buffer.size() ? prev_overlay_buffer.data() + offset : nullptr;
        Color* old_ov_bot = old_ov_top ? old_ov_top + w : nullptr;

        if (!full && !resharpen && old_top && std::memcmp(top, old_top, (size_t)w * 2 * sizeof(Color)) == 0) {
            if (!row_ov_now && !row_ov_prev) continue;
            if (row_ov_now && row_ov_prev && old_ov_top &&
                std::memcmp(ov_top, old_ov_top, (size_t)w * 2 * sizeof(Color)) == 0)
                continue;
        }
        int cursor = -1;
        auto position = [&](int col) {
            if (cursor == col) return;
            *dst++ = '\x1b'; *dst++ = '[';
            if (cursor < 0) {
                write_uint_raw(dst, y + 1);
                if (col) { *dst++ = ';'; write_uint_raw(dst, col + 1); }
                *dst++ = 'H'; // CUP defaults to column one.
            } else {
                const int skip = col - cursor;
                if (skip != 1) write_uint_raw(dst, skip);
                *dst++ = 'C';
            }
            cursor = col;
        };
        auto emit_solid_raw_tol = [&](Color c, int run, int tol, Color& emitted_fg, Color& emitted_bg, uint8_t& emitted_mask) {
            if (last_bg == c || (tol && near_color(c, last_bg, tol))) {
                write_spans_raw(dst, run);
                emitted_fg = 0u; emitted_bg = last_bg; emitted_mask = 0;
            } else if (run <= 7 && (last_fg == c || (tol && near_color(c, last_fg, tol)))) {
                for (int i = 0; i < run; ++i) {
                    std::memcpy(dst, kQuadGlyphs[15], 4);
                    dst += 3;
                }
                emitted_fg = last_fg; emitted_bg = 0u; emitted_mask = 15;
            } else {
                emit_bg(c);
                write_spans_raw(dst, run);
                emitted_fg = 0u; emitted_bg = c; emitted_mask = 0;
            }
        };
        auto emit_solid_cells_tol = [&](Color c, int col_begin, int run, int tol) {
            if (full || !use_cell_cache) {
                position(col_begin);
                Color efg = 0, ebg = 0; uint8_t emask = 0;
                emit_solid_raw_tol(c, run, tol, efg, ebg, emask);
                cursor = col_begin + run;
                if (use_cell_cache) {
                    EncodedCell ec{ efg, ebg, emask };
                    for (int k = 0; k < run; ++k) prev_cells[row_cell_off + (size_t)(col_begin + k)] = ec;
                }
                return;
            }
            int k = 0;
            while (k < run) {
                while (k < run) {
                    const EncodedCell& pc = prev_cells[row_cell_off + (size_t)(col_begin + k)];
                    if (pc.mask != 255 && cell_is_solid(pc) && near_color(cell_solid_color(pc), c, tol)) { ++k; continue; }
                    break;
                }
                if (k >= run) break;
                int sub_b = k;
                while (k < run) {
                    const EncodedCell& pc = prev_cells[row_cell_off + (size_t)(col_begin + k)];
                    if (pc.mask != 255 && cell_is_solid(pc) && near_color(cell_solid_color(pc), c, tol)) break;
                    ++k;
                }
                int sub_run = k - sub_b;
                position(col_begin + sub_b);
                Color efg = 0, ebg = 0; uint8_t emask = 0;
                emit_solid_raw_tol(c, sub_run, tol, efg, ebg, emask);
                cursor = col_begin + k;
                EncodedCell ec{ efg, ebg, emask };
                for (int j = sub_b; j < k; ++j) prev_cells[row_cell_off + (size_t)(col_begin + j)] = ec;
            }
        };
        auto emit_quad_ex = [&](int col, Color c0, Color c1, Color c2, Color c3, int enc_level, int tol) {
            if (enc_level >= 2) {
                emit_solid_cells_tol(avg4_color(c0, c1, c2, c3), col, 1, tol);
                return;
            }
            const int solid_tol = (enc_level == 1)
                ? std::max(24, tol * 3)
                : (tol > 0 ? std::min(18, tol * 2 + 2) : 0);
            if (enc_level == 1) {
                Color fg = pack_avg((int)((c0 >> 16) & 0xFF) + (int)((c1 >> 16) & 0xFF),
                                    (int)((c0 >> 8) & 0xFF) + (int)((c1 >> 8) & 0xFF),
                                    (int)(c0 & 0xFF) + (int)(c1 & 0xFF), 2);
                Color bg = pack_avg((int)((c2 >> 16) & 0xFF) + (int)((c3 >> 16) & 0xFF),
                                    (int)((c2 >> 8) & 0xFF) + (int)((c3 >> 8) & 0xFF),
                                    (int)(c2 & 0xFF) + (int)(c3 & 0xFF), 2);
                int mask = 3; // 0011: top two pixels (▀)
                if (fg == bg || (solid_tol && near_color(fg, bg, solid_tol))) {
                    emit_solid_cells_tol(avg4_color(c0, c1, c2, c3), col, 1, tol);
                    return;
                }
                if (tol) {
                    const bool keep_fg = near_color(fg, last_fg, tol);
                    const bool keep_bg = near_color(bg, last_bg, tol);
                    const bool flip_fg = near_color(fg, last_bg, tol);
                    const bool flip_bg = near_color(bg, last_fg, tol);
                    if (flip_fg + flip_bg > keep_fg + keep_bg) {
                        std::swap(fg, bg); mask ^= 15;
                        if (flip_bg) fg = last_fg;
                        if (flip_fg) bg = last_bg;
                    } else {
                        if (keep_fg) fg = last_fg;
                        if (keep_bg) bg = last_bg;
                    }
                } else if ((bg == last_fg) + (fg == last_bg) > (fg == last_fg) + (bg == last_bg)) {
                    std::swap(fg, bg); mask ^= 15;
                }
                EncodedCell target{ fg, bg, (uint8_t)mask };
                if (!full && use_cell_cache && cell_matches_tol(target, prev_cells[row_cell_off + (size_t)col], tol))
                    return;
                position(col);
                emit_fg_bg(fg, bg);
                std::memcpy(dst, kQuadGlyphs[mask], 4);
                dst += 3;
                cursor = col + 1;
                if (use_cell_cache) prev_cells[row_cell_off + (size_t)col] = target;
                return;
            }
            const Color cs[4] = { c0, c1, c2, c3 };
            Color fg = c0, bg = c0;
            bool has_second = false;
            bool two_colors = true;
            int mask = 1;
            for (int k = 1; k < 4; ++k) {
                if (cs[k] == fg) {
                    mask |= (1 << k);
                } else if (!has_second) {
                    bg = cs[k];
                    has_second = true;
                } else if (cs[k] != bg) {
                    two_colors = false;
                    break;
                }
            }
            if (!two_colors) {
                const int r[4] = { (int)((c0 >> 16) & 0xFF), (int)((c1 >> 16) & 0xFF), (int)((c2 >> 16) & 0xFF), (int)((c3 >> 16) & 0xFF) };
                const int g[4] = { (int)((c0 >> 8) & 0xFF), (int)((c1 >> 8) & 0xFF), (int)((c2 >> 8) & 0xFF), (int)((c3 >> 8) & 0xFF) };
                const int b[4] = { (int)(c0 & 0xFF), (int)(c1 & 0xFF), (int)(c2 & 0xFF), (int)(c3 & 0xFF) };
                auto d2 = [&](int i, int j) -> int {
                    const int dr = r[i] - r[j], dg = g[i] - g[j], db = b[i] - b[j];
                    return dr * dr + dg * dg + db * db;
                };
                int dist[4][4];
                dist[0][0] = dist[1][1] = dist[2][2] = dist[3][3] = 0;
                dist[0][1] = dist[1][0] = d2(0, 1);
                dist[0][2] = dist[2][0] = d2(0, 2);
                dist[0][3] = dist[3][0] = d2(0, 3);
                dist[1][2] = dist[2][1] = d2(1, 2);
                dist[1][3] = dist[3][1] = d2(1, 3);
                dist[2][3] = dist[3][2] = d2(2, 3);

                int best_d = dist[0][1], ia = 0, ib = 1;
                if (dist[0][2] > best_d) { best_d = dist[0][2]; ia = 0; ib = 2; }
                if (dist[0][3] > best_d) { best_d = dist[0][3]; ia = 0; ib = 3; }
                if (dist[1][2] > best_d) { best_d = dist[1][2]; ia = 1; ib = 2; }
                if (dist[1][3] > best_d) { best_d = dist[1][3]; ia = 1; ib = 3; }
                if (dist[2][3] > best_d) { best_d = dist[2][3]; ia = 2; ib = 3; }

                int fr = r[ia], fg_c = g[ia], fb = b[ia], fc = 1;
                int br = r[ib], bg_c = g[ib], bb = b[ib], bc = 1;
                mask = (1 << ia);
                for (int k = 0; k < 4; ++k) {
                    if (k == ia || k == ib) continue;
                    if (dist[k][ia] <= dist[k][ib]) {
                        mask |= (1 << k);
                        fr += r[k]; fg_c += g[k]; fb += b[k]; ++fc;
                    } else {
                        br += r[k]; bg_c += g[k]; bb += b[k]; ++bc;
                    }
                }
                fg = pack_avg(fr, fg_c, fb, fc);
                bg = pack_avg(br, bg_c, bb, bc);
            }
            if (fg == bg || mask == 0 || mask == 15) {
                emit_solid_cells_tol(mask ? fg : bg, col, 1, tol);
                return;
            }
            if (solid_tol && near_color(fg, bg, solid_tol)) {
                emit_solid_cells_tol(avg4_color(c0, c1, c2, c3), col, 1, tol);
                return;
            }
            if (tol) {
                const bool keep_fg = near_color(fg, last_fg, tol);
                const bool keep_bg = near_color(bg, last_bg, tol);
                const bool flip_fg = near_color(fg, last_bg, tol);
                const bool flip_bg = near_color(bg, last_fg, tol);
                if (flip_fg + flip_bg > keep_fg + keep_bg) {
                    std::swap(fg, bg); mask ^= 15;
                    if (flip_bg) fg = last_fg;
                    if (flip_fg) bg = last_bg;
                } else {
                    if (keep_fg) fg = last_fg;
                    if (keep_bg) bg = last_bg;
                }
            } else if ((bg == last_fg) + (fg == last_bg) > (fg == last_fg) + (bg == last_bg)) {
                std::swap(fg, bg); mask ^= 15;
            }
            EncodedCell target{ fg, bg, (uint8_t)mask };
            if (!full && use_cell_cache && cell_matches_tol(target, prev_cells[row_cell_off + (size_t)col], tol))
                return;
            position(col);
            emit_fg_bg(fg, bg);
            std::memcpy(dst, kQuadGlyphs[mask], 4);
            dst += 3;
            cursor = col + 1;
            if (use_cell_cache) prev_cells[row_cell_off + (size_t)col] = target;
        };
        auto emit_quad = [&](int col, Color c0, Color c1, Color c2, Color c3) {
            emit_quad_ex(col, c0, c1, c2, c3, adaptive_encode_level, tolerance);
        };
        auto emit_solid_cells = [&](Color c, int col_begin, int run) {
            emit_solid_cells_tol(c, col_begin, run, tolerance);
        };
        auto dirty_mask = [&](int start, int count) {
            uint32_t bits = 0;
            int k = 0;
#if RENDER_ENGINE_HAS_AVX2
            const __m256i limit = _mm256_set1_epi8((char)std::min(thresh, 255));
            for (; k + 4 <= count; k += 4) {
                const int px = 2 * (start + k);
                auto delta = [&](const Color* row, const Color* old) {
                    const auto a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + px));
                    const auto b = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(old + px));
                    if (thresh == 0) return _mm256_xor_si256(a, b);
                    const auto d = _mm256_or_si256(_mm256_subs_epu8(a,b), _mm256_subs_epu8(b,a));
                    return _mm256_subs_epu8(d, limit);
                };
                const auto d = _mm256_or_si256(delta(top, old_top), delta(bottom, old_bottom));
                const auto same = _mm256_cmpeq_epi64(d, _mm256_setzero_si256());
                bits |= (uint32_t(15 ^ _mm256_movemask_pd(_mm256_castsi256_pd(same))) << k);
            }
#endif
            for (; k < count; ++k) {
                const int px = 2 * (start + k);
                const bool same = thresh == 0
                    ? load_u64_unaligned(top+px) == load_u64_unaligned(old_top+px) &&
                      load_u64_unaligned(bottom+px) == load_u64_unaligned(old_bottom+px)
                    : near_color(top[px], old_top[px], thresh) && near_color(top[px+1], old_top[px+1], thresh) &&
                      near_color(bottom[px], old_bottom[px], thresh) && near_color(bottom[px+1], old_bottom[px+1], thresh);
                if (!same) bits |= 1u << k;
            }
            return bits;
        };
        auto span = [&](int first, int end) {
            for (int col = first; col < end;) {
                const int px = 2 * col;
                const Color a = top[px], b = top[px+1], c = bottom[px], d = bottom[px+1];
                if ((a ^ b) | (a ^ c) | (a ^ d)) {
                    emit_quad(col, a, b, c, d);
                    ++col;
                } else {
                    const int begin = col++;
                    const uint64_t pair = uint64_t(a) * 0x100000001ULL;
                    while (col < end && load_u64_unaligned(top+col*2) == pair &&
                           load_u64_unaligned(bottom+col*2) == pair) ++col;
                    emit_solid_cells(a, begin, col - begin);
                }
            }
            if (!full && thresh > 0) {
                // Suppressed differences must accumulate against the last submitted frame.
                const size_t bytes = (size_t)(end-first) * 2 * sizeof(Color);
                std::memcpy(old_top + 2*first, top + 2*first, bytes);
                std::memcpy(old_bottom + 2*first, bottom + 2*first, bytes);
            }
        };
        if (row_ov_now || row_ov_prev) {
            for (int col = 0; col < cols; ++col) {
                const int px = 2 * col;
                const Color o0 = row_ov_now ? ov_top[px] : 0u;
                const Color o1 = row_ov_now ? ov_top[px + 1] : 0u;
                const Color o2 = row_ov_now ? ov_bot[px] : 0u;
                const Color o3 = row_ov_now ? ov_bot[px + 1] : 0u;
                const Color p0 = (row_ov_prev && old_ov_top) ? old_ov_top[px] : 0u;
                const Color p1 = (row_ov_prev && old_ov_top) ? old_ov_top[px + 1] : 0u;
                const Color p2 = (row_ov_prev && old_ov_bot) ? old_ov_bot[px] : 0u;
                const Color p3 = (row_ov_prev && old_ov_bot) ? old_ov_bot[px + 1] : 0u;
                const bool ov_same = (o0 == p0 && o1 == p1 && o2 == p2 && o3 == p3);
                const bool sc_same = (!full && !resharpen && old_top) && (thresh == 0
                    ? (load_u64_unaligned(top + px) == load_u64_unaligned(old_top + px) &&
                       load_u64_unaligned(bottom + px) == load_u64_unaligned(old_bottom + px))
                    : (near_color(top[px], old_top[px], thresh) && near_color(top[px + 1], old_top[px + 1], thresh) &&
                       near_color(bottom[px], old_bottom[px], thresh) && near_color(bottom[px + 1], old_bottom[px + 1], thresh)));
                if (!full && !resharpen && ov_same && sc_same)
                    continue;
                const Color a = top[px], b = top[px + 1], c = bottom[px], d = bottom[px + 1];
                if ((o0 | o1 | o2 | o3) & 0xFF000000u) {
                    const Color f0 = (o0 & 0xFF000000u) ? (o0 & 0xFFFFFFu) : a;
                    const Color f1 = (o1 & 0xFF000000u) ? (o1 & 0xFFFFFFu) : b;
                    const Color f2 = (o2 & 0xFF000000u) ? (o2 & 0xFFFFFFu) : c;
                    const Color f3 = (o3 & 0xFF000000u) ? (o3 & 0xFFFFFFu) : d;
                    emit_quad_ex(col, f0, f1, f2, f3, 0, 0);
                } else {
                    emit_quad(col, a, b, c, d);
                }
                if (!full && thresh > 0 && old_top) {
                    old_top[px] = a; old_top[px + 1] = b;
                    old_bottom[px] = c; old_bottom[px + 1] = d;
                }
            }
        } else if (full || resharpen) {
            span(0, cols);
        } else {
            int begin = -1;
            for (int col = 0; col < cols; col += 32) {
                const int count = std::min(32, cols - col);
                uint32_t dirty = dirty_mask(col, count);
                if (begin >= 0 && !(dirty & 1u)) { span(begin, col); begin = -1; }
                while (dirty) {
                    const int bit = std::countr_zero(dirty);
                    if (begin < 0) begin = col + bit;
                    const int end = bit + std::countr_one(dirty >> bit);
                    if (end == count) break;
                    span(begin, col + end);
                    begin = -1;
                    dirty &= ~0u << end;
                }
            }
            if (begin >= 0) span(begin, cols);
        }
        if (old_top && (full || thresh == 0))
            std::memcpy(old_top, top, (size_t)w * 2 * sizeof(Color));
        if (old_ov_top && (full || row_ov_now || row_ov_prev)) {
            if (row_ov_now)
                std::memcpy(old_ov_top, ov_top, (size_t)w * 2 * sizeof(Color));
            else if (row_ov_prev)
                std::memset(old_ov_top, 0, (size_t)w * 2 * sizeof(Color));
        }
        if ((size_t)y < prev_overlay_row_active.size())
            prev_overlay_row_active[(size_t)y] = row_ov_now ? 1 : 0;
    }
    return (size_t)(dst - base_ptr);
}

void
Screen::draw_band(int y_start, int y_end, bool full, std::string& out) {
    const size_t max_b = draw_band_max_bytes(y_start, y_end);
    if (max_b == 0) {
        out.clear();
        return;
    }
    out.resize(max_b);
    const size_t len = draw_band_raw(y_start, y_end, full, out.data());
    out.resize(len);
}

bool
Screen::prepare_draw(bool* out_clear) {
    // Equal pixel counts need not imply equal row strides after a resize.
    const size_t pc = (size_t)width * (size_t)height;
    const bool need_clear = prev_width != width || prev_buffer.size() != pc || prev_tolerance != ansi_tolerance;
    const bool full = need_clear || prev_protocol != protocol;
    if (out_clear) *out_clear = need_clear;
    prev_tolerance = ansi_tolerance;
    prev_protocol = protocol;
    prev_width = width;
    if (full) {
        prev_buffer.resize(pc);
        if (protocol == TerminalProtocol::Ansi)
            prev_cells.assign((size_t)(width / 2) * (size_t)(height / 2), EncodedCell{});
        else
            prev_cells.clear();
        prev_overlay_buffer.clear();
        prev_overlay_row_active.clear();
        prev_has_overlay = false;
    }
    if (has_overlay || prev_has_overlay) {
        if (prev_overlay_buffer.size() != pc) prev_overlay_buffer.assign(pc, 0);
        const size_t rows = (size_t)(height / 2);
        if (prev_overlay_row_active.size() != rows) prev_overlay_row_active.assign(rows, 0);
    }
    return full;
}

bool
Screen::apply_terminal_scroll(int d_cols, int d_rows, std::string& out_prefix) {
    out_prefix.clear();
    if (d_cols == 0 && d_rows == 0) return false;
    if (protocol != TerminalProtocol::Ansi &&
        protocol != TerminalProtocol::AnsiHalf &&
        protocol != TerminalProtocol::AnsiFull)
        return false;
    const size_t pc = (size_t)width * (size_t)height;
    if (prev_width != width || prev_buffer.size() != pc || buffer.size() != pc ||
        prev_tolerance != ansi_tolerance || prev_protocol != protocol)
        return false;
    const int cw = (protocol == TerminalProtocol::Ansi) ? 2 : 1;
    const int ch = (protocol == TerminalProtocol::AnsiFull) ? 1 : 2;
    const int cols = width / cw;
    const int rows = height / ch;
    if (cols < 4 || rows < 4 || std::abs(d_cols) >= cols / 2 || std::abs(d_rows) >= rows / 2)
        return false;

    char seq[32];
    out_prefix.append("\x1b[0m");
    if (d_rows < 0) {
        int len = std::snprintf(seq, sizeof(seq), "\x1b[%dS", -d_rows); // Scroll Up
        out_prefix.append(seq, (size_t)len);
    } else if (d_rows > 0) {
        int len = std::snprintf(seq, sizeof(seq), "\x1b[%dT", d_rows); // Scroll Down
        out_prefix.append(seq, (size_t)len);
    }
    if (d_cols != 0) {
        const int r0 = std::max(0, d_rows);
        const int r1 = std::min(rows, rows + d_rows);
        const char op = (d_cols < 0) ? 'P' : '@'; // DCH (shift left) / ICH (shift right)
        const int mag = std::abs(d_cols);
        for (int r = r0; r < r1; ++r) {
            int len = std::snprintf(seq, sizeof(seq), "\x1b[%d;1H\x1b[%d%c", r + 1, mag, op);
            out_prefix.append(seq, (size_t)len);
        }
    }

    // Shift prev_buffer pixels and prev_cells identically, invalidating newly exposed borders.
    const int dx_px = d_cols * cw;
    const int dy_px = d_rows * ch;
    std::vector<Color> next_prev(pc);
    for (int y = 0; y < height; ++y) {
        const int sy = y - dy_px;
        Color* dst_row = next_prev.data() + (size_t)y * (size_t)width;
        const Color* cur_row = buffer.data() + (size_t)y * (size_t)width;
        if (sy < 0 || sy >= height) {
            for (int x = 0; x < width; ++x) dst_row[x] = cur_row[x] ^ 0xFFFFFFu;
            continue;
        }
        const Color* src_row = prev_buffer.data() + (size_t)sy * (size_t)width;
        for (int x = 0; x < width; ++x) {
            const int sx = x - dx_px;
            dst_row[x] = (sx >= 0 && sx < width) ? src_row[sx] : (cur_row[x] ^ 0xFFFFFFu);
        }
    }
    prev_buffer.swap(next_prev);

    if (prev_cells.size() == (size_t)cols * (size_t)rows) {
        std::vector<EncodedCell> next_cells((size_t)cols * (size_t)rows);
        for (int r = 0; r < rows; ++r) {
            const int sr = r - d_rows;
            if (sr < 0 || sr >= rows) continue;
            for (int c = 0; c < cols; ++c) {
                const int sc = c - d_cols;
                if (sc >= 0 && sc < cols)
                    next_cells[(size_t)r * (size_t)cols + (size_t)c] =
                        prev_cells[(size_t)sr * (size_t)cols + (size_t)sc];
            }
        }
        prev_cells.swap(next_cells);
    }

    // Shift the previously presented Overlay plane cleanly along with the terminal scroll,
    // so stale scrolled UI smears are cleared and stationary UI redraws crisply in place.
    if (prev_has_overlay && prev_overlay_buffer.size() == pc) {
        std::vector<Color> next_ov(pc, 0);
        std::vector<uint8_t> next_ov_rows((size_t)rows, 0);
        for (int y = 0; y < height; ++y) {
            const int sy = y - dy_px;
            if (sy < 0 || sy >= height) continue;
            const Color* src_row = prev_overlay_buffer.data() + (size_t)sy * (size_t)width;
            Color* dst_row = next_ov.data() + (size_t)y * (size_t)width;
            bool row_active = false;
            for (int x = 0; x < width; ++x) {
                const int sx = x - dx_px;
                const Color v = (sx >= 0 && sx < width) ? src_row[sx] : 0u;
                dst_row[x] = v;
                if (v) row_active = true;
            }
            if (row_active && (size_t)(y / ch) < next_ov_rows.size())
                next_ov_rows[(size_t)(y / ch)] = 1;
        }
        prev_overlay_buffer.swap(next_ov);
        prev_overlay_row_active.swap(next_ov_rows);
    }
    return true;
}

Screen::MotionFlowStats
Screen::estimate_motion_flow(const Mat4& view_xform,
                             float src_fx, float src_fy,
                             float dst_fx, float dst_fy,
                             int dst_w, int dst_h,
                             int cell_w, int cell_h) const {
    MotionFlowStats stats{};
    if (width <= 0 || height <= 0 || dst_w <= 0 || dst_h <= 0 ||
        src_fx <= 0.0f || src_fy <= 0.0f || dst_fx <= 0.0f || dst_fy <= 0.0f ||
        cell_w <= 0 || cell_h <= 0 || z_buffer.size() != (size_t)width * (size_t)height)
        return stats;

    constexpr int GX = 16, GY = 8;
    float dxs[GX * GY];
    float dys[GX * GY];
    int n = 0;
    double speed_sum = 0.0;
    const float sx_scale = (float)dst_w / (float)width;
    const float sy_scale = (float)dst_h / (float)height;
    const float inv_cw = 1.0f / (float)cell_w;
    const float inv_ch = 1.0f / (float)cell_h;

    for (int gy = 0; gy < GY; ++gy) {
        const int y = (height * (gy * 2 + 1)) / (GY * 2);
        for (int gx = 0; gx < GX; ++gx) {
            const int x = (width * (gx * 2 + 1)) / (GX * 2);
            const float iz = z_buffer[(size_t)y * (size_t)width + (size_t)x];
            Vec4 p;
            if (iz > 0.0f) {
                const float z = 1.0f / iz;
                const float vx = ((float)x + 0.5f - (float)width * 0.5f) * z / src_fx;
                const float vy = ((float)height * 0.5f - (float)y - 0.5f) * z / src_fy;
                p = view_xform * Vec4(vx, vy, z, 1.0f);
            } else {
                const float vx = ((float)x + 0.5f - (float)width * 0.5f) / src_fx;
                const float vy = ((float)height * 0.5f - (float)y - 0.5f) / src_fy;
                p = view_xform * Vec4(vx, vy, 1.0f, 0.0f);
            }
            if (!(p.z > 1e-4f)) continue;
            const float u = (float)dst_w * 0.5f + dst_fx * p.x / p.z;
            const float v = (float)dst_h * 0.5f - dst_fy * p.y / p.z;
            if (!std::isfinite(u) || !std::isfinite(v)) continue;
            const float cur_x = ((float)x + 0.5f) * sx_scale;
            const float cur_y = ((float)y + 0.5f) * sy_scale;
            const float dx = u - cur_x;
            const float dy = v - cur_y;
            dxs[n] = dx;
            dys[n] = dy;
            speed_sum += std::hypotf(dx * inv_cw, dy * inv_ch);
            ++n;
        }
    }
    if (n == 0) return stats;
    stats.mean_speed_cells = (float)(speed_sum / (double)n);

    std::vector<float> sx(dxs, dxs + n);
    std::vector<float> sy(dys, dys + n);
    std::nth_element(sx.begin(), sx.begin() + n / 2, sx.end());
    std::nth_element(sy.begin(), sy.begin() + n / 2, sy.end());
    stats.med_dx_px = sx[(size_t)n / 2];
    stats.med_dy_px = sy[(size_t)n / 2];

    int agree = 0;
    const float tol_x = 1.5f * (float)cell_w;
    const float tol_y = 1.5f * (float)cell_h;
    for (int i = 0; i < n; ++i) {
        if (std::fabs(dxs[i] - stats.med_dx_px) <= tol_x &&
            std::fabs(dys[i] - stats.med_dy_px) <= tol_y)
            ++agree;
    }
    stats.consensus = (float)agree / (float)n;
    return stats;
}

void
Screen::draw_kitty() {
    if (width <= 0 || height <= 0 || buffer.size() != (size_t)width * (size_t)height) {
        prev_buffer.clear();
        output_buf.clear();
        return;
    }
    bool need_clear = false;
    const bool full = prepare_draw(&need_clear);
    const size_t pc = buffer.size();
    const bool ov_cur = has_overlay && overlay_buffer.size() == pc;
    const bool ov_prev = !full && prev_has_overlay && prev_overlay_buffer.size() == pc;
    auto ov_same = [&]() {
        if (ov_cur != ov_prev) return false;
        if (!ov_cur) return true;
        return std::memcmp(overlay_buffer.data(), prev_overlay_buffer.data(), pc * sizeof(Color)) == 0;
    };
    if (!full && std::memcmp(buffer.data(), prev_buffer.data(), pc * sizeof(Color)) == 0 && ov_same()) {
        output_buf.clear();
        return;
    }
    std::memcpy(prev_buffer.data(), buffer.data(), pc * sizeof(Color));
    if (ov_cur && prev_overlay_buffer.size() == pc)
        std::memcpy(prev_overlay_buffer.data(), overlay_buffer.data(), pc * sizeof(Color));
    else if (!prev_overlay_buffer.empty())
        std::fill(prev_overlay_buffer.begin(), prev_overlay_buffer.end(), 0);
    prev_has_overlay = ov_cur;

    // Pack 0x00RRGGBB -> tightly packed 24-bit RGB bytes (compositing Overlay over Scene)
    const size_t rgb_bytes = pc * 3u;
    if (draw_scratch.size() < rgb_bytes) draw_scratch.resize(rgb_bytes);
    uint8_t* dst = (uint8_t*)draw_scratch.data();
    for (size_t i = 0; i < pc; ++i) {
        const Color ov = ov_cur ? overlay_buffer[i] : 0u;
        Color c = (ov & 0xFF000000u) ? (ov & 0xFFFFFFu) : buffer[i];
        dst[i * 3 + 0] = (uint8_t)((c >> 16) & 0xFF);
        dst[i * 3 + 1] = (uint8_t)((c >> 8) & 0xFF);
        dst[i * 3 + 2] = (uint8_t)(c & 0xFF);
    }

    static constexpr char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const size_t b64_len = ((rgb_bytes + 2u) / 3u) * 4u;
    constexpr size_t CHUNK = 4096u;
    output_buf.clear();
    output_buf.reserve(b64_len + (b64_len / CHUNK + 2u) * 32u + 64u);
    output_buf.append(need_clear ? "\x1b[?2026h\x1b[2J\x1b[H" : "\x1b[?2026h\x1b[H");

    // Encode Base64 in 4096-byte chunks (3072 raw bytes -> 4096 Base64 chars)
    constexpr size_t RAW_PER_CHUNK = 3072u;
    char hdr[64];
    size_t off = 0;
    bool first = true;
    while (off < rgb_bytes) {
        const size_t take = std::min(RAW_PER_CHUNK, rgb_bytes - off);
        const bool more = (off + take) < rgb_bytes;
        int hlen = 0;
        if (first) {
            hlen = std::snprintf(hdr, sizeof(hdr), "\x1b_Ga=T,f=24,s=%d,v=%d,i=1,C=1,q=2,m=%d;",
                                 width, height, more ? 1 : 0);
            first = false;
        } else {
            hlen = std::snprintf(hdr, sizeof(hdr), "\x1b_Gm=%d;", more ? 1 : 0);
        }
        output_buf.append(hdr, (size_t)hlen);
        for (size_t i = 0; i < take; i += 3) {
            uint32_t v = (uint32_t)dst[off + i] << 16;
            if (i + 1 < take) v |= (uint32_t)dst[off + i + 1] << 8;
            if (i + 2 < take) v |= (uint32_t)dst[off + i + 2];
            char quad[4] = {
                b64[(v >> 18) & 63],
                b64[(v >> 12) & 63],
                (i + 1 < take) ? b64[(v >> 6) & 63] : '=',
                (i + 2 < take) ? b64[v & 63] : '='
            };
            output_buf.append(quad, 4);
        }
        output_buf.append("\x1b\\");
        off += take;
    }
    output_buf.append("\x1b[?2026l");
}

void
Screen::draw_sixel() {
    if (width <= 0 || height <= 0 || buffer.size() != (size_t)width * (size_t)height) {
        prev_buffer.clear();
        output_buf.clear();
        return;
    }
    bool need_clear = false;
    const bool full = prepare_draw(&need_clear);
    const size_t pc = (size_t)width * (size_t)height;
    const bool ov_cur = has_overlay && overlay_buffer.size() == pc;
    const bool ov_prev = !full && prev_has_overlay && prev_overlay_buffer.size() == pc;
    auto ov_same = [&]() {
        if (ov_cur != ov_prev) return false;
        if (!ov_cur) return true;
        return std::memcmp(overlay_buffer.data(), prev_overlay_buffer.data(), pc * sizeof(Color)) == 0;
    };
    if (!full && std::memcmp(buffer.data(), prev_buffer.data(), pc * sizeof(Color)) == 0 && ov_same()) {
        output_buf.clear();
        return;
    }
    std::memcpy(prev_buffer.data(), buffer.data(), pc * sizeof(Color));
    if (ov_cur && prev_overlay_buffer.size() == pc)
        std::memcpy(prev_overlay_buffer.data(), overlay_buffer.data(), pc * sizeof(Color));
    else if (!prev_overlay_buffer.empty())
        std::fill(prev_overlay_buffer.begin(), prev_overlay_buffer.end(), 0);
    prev_has_overlay = ov_cur;

    // Adaptive 256-color Median-Cut quantization over 5:5:5 RGB histogram + 4x4 Bayer dither.
    if (draw_scratch.size() < pc) draw_scratch.resize(pc);
    uint8_t* qidx = (uint8_t*)draw_scratch.data();

    struct HistBin { uint16_t rgb555; uint32_t count; };
    std::vector<uint32_t> hist(32768, 0);
    for (size_t i = 0; i < pc; ++i) {
        const Color ov = ov_cur ? overlay_buffer[i] : 0u;
        Color c = (ov & 0xFF000000u) ? (ov & 0xFFFFFFu) : buffer[i];
        uint16_t k = (uint16_t)((((c >> 19) & 31u) << 10) | (((c >> 11) & 31u) << 5) | ((c >> 3) & 31u));
        hist[k]++;
    }

    std::vector<HistBin> bins;
    bins.reserve(1024);
    for (uint32_t k = 0; k < 32768; ++k) {
        if (hist[k]) bins.push_back({ (uint16_t)k, hist[k] });
    }

    struct ColorBox { size_t begin, end; uint32_t pop; uint8_t r_span, g_span, b_span; };
    auto make_box = [&](size_t begin, size_t end) -> ColorBox {
        uint8_t rmin = 31, rmax = 0, gmin = 31, gmax = 0, bmin = 31, bmax = 0;
        uint32_t pop = 0;
        for (size_t i = begin; i < end; ++i) {
            uint16_t k = bins[i].rgb555;
            uint8_t r = (uint8_t)((k >> 10) & 31), g = (uint8_t)((k >> 5) & 31), b = (uint8_t)(k & 31);
            rmin = std::min(rmin, r); rmax = std::max(rmax, r);
            gmin = std::min(gmin, g); gmax = std::max(gmax, g);
            bmin = std::min(bmin, b); bmax = std::max(bmax, b);
            pop += bins[i].count;
        }
        return { begin, end, pop, (uint8_t)(rmax - rmin), (uint8_t)(gmax - gmin), (uint8_t)(bmax - bmin) };
    };

    std::vector<ColorBox> boxes;
    boxes.reserve(256);
    if (!bins.empty()) boxes.push_back(make_box(0, bins.size()));
    while (boxes.size() < 256) {
        int best = -1;
        uint64_t best_score = 0;
        for (size_t i = 0; i < boxes.size(); ++i) {
            const auto& bx = boxes[i];
            if (bx.end - bx.begin < 2) continue;
            uint8_t mspan = std::max({ bx.r_span, bx.g_span, bx.b_span });
            uint64_t score = (uint64_t)mspan * (uint64_t)bx.pop;
            if (score > best_score) { best_score = score; best = (int)i; }
        }
        if (best < 0) break;
        ColorBox bx = boxes[(size_t)best];
        int axis = 0;
        if (bx.g_span >= bx.r_span && bx.g_span >= bx.b_span) axis = 1;
        else if (bx.b_span >= bx.r_span && bx.b_span >= bx.g_span) axis = 2;
        std::sort(bins.begin() + (ptrdiff_t)bx.begin, bins.begin() + (ptrdiff_t)bx.end,
                  [axis](const HistBin& a, const HistBin& b) {
                      int shift = (axis == 0) ? 10 : (axis == 1 ? 5 : 0);
                      return ((a.rgb555 >> shift) & 31) < ((b.rgb555 >> shift) & 31);
                  });
        uint32_t half = bx.pop / 2, acc = 0;
        size_t mid = bx.begin + 1;
        for (size_t i = bx.begin; i + 1 < bx.end; ++i) {
            acc += bins[i].count;
            mid = i + 1;
            if (acc >= half) break;
        }
        boxes[(size_t)best] = make_box(bx.begin, mid);
        boxes.push_back(make_box(mid, bx.end));
    }

    const int pal_count = (int)boxes.size();
    uint8_t pal_r[256]{}, pal_g[256]{}, pal_b[256]{};
    std::vector<int16_t> lut(32768, -1);
    for (int p = 0; p < pal_count; ++p) {
        uint64_t sr = 0, sg = 0, sb = 0, sp = 0;
        for (size_t i = boxes[(size_t)p].begin; i < boxes[(size_t)p].end; ++i) {
            uint16_t k = bins[i].rgb555;
            uint32_t c = bins[i].count;
            uint8_t r8 = (uint8_t)(((k >> 10) & 31) * 255 / 31);
            uint8_t g8 = (uint8_t)(((k >> 5) & 31) * 255 / 31);
            uint8_t b8 = (uint8_t)((k & 31) * 255 / 31);
            sr += (uint64_t)r8 * c;
            sg += (uint64_t)g8 * c;
            sb += (uint64_t)b8 * c;
            sp += c;
            lut[k] = (int16_t)p;
        }
        if (sp > 0) {
            pal_r[p] = (uint8_t)(sr / sp);
            pal_g[p] = (uint8_t)(sg / sp);
            pal_b[p] = (uint8_t)(sb / sp);
        }
    }

    static constexpr int bayer4[4][4] = {
        { -7,  1, -5,  3 },
        {  5, -3,  7, -1 },
        { -4,  4, -6,  2 },
        {  8,  0,  6, -2 }
    };
    for (int y = 0; y < height; ++y) {
        const Color* row = buffer.data() + (size_t)y * (size_t)width;
        const Color* ov_row = ov_cur ? overlay_buffer.data() + (size_t)y * (size_t)width : nullptr;
        uint8_t* qrow = qidx + (size_t)y * (size_t)width;
        const int* brow = bayer4[y & 3];
        for (int x = 0; x < width; ++x) {
            const Color ov = ov_row ? ov_row[x] : 0u;
            Color c = (ov & 0xFF000000u) ? (ov & 0xFFFFFFu) : row[x];
            int d = brow[x & 3];
            int r = std::clamp((int)((c >> 16) & 0xFF) + d, 0, 255);
            int g = std::clamp((int)((c >> 8) & 0xFF) + d, 0, 255);
            int b = std::clamp((int)(c & 0xFF) + d, 0, 255);
            uint16_t dk = (uint16_t)(((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3));
            int16_t pid = lut[dk];
            if (pid < 0) {
                uint16_t sk = (uint16_t)((((c >> 19) & 31u) << 10) | (((c >> 11) & 31u) << 5) | ((c >> 3) & 31u));
                pid = lut[sk];
                if (pid < 0) pid = 0;
            }
            qrow[x] = (uint8_t)pid;
        }
    }

    output_buf.clear();
    output_buf.reserve(pc / 2 + 4096u);
    output_buf.append(need_clear ? "\x1b[?2026h\x1b[2J\x1b[H" : "\x1b[?2026h\x1b[H");
    char hdr[64];
    int hlen = std::snprintf(hdr, sizeof(hdr), "\x1bP0;1;0q\"1;1;%d;%d", width, height);
    output_buf.append(hdr, (size_t)hlen);

    for (int idx = 0; idx < pal_count; ++idx) {
        int r100 = ((int)pal_r[idx] * 100 + 127) / 255;
        int g100 = ((int)pal_g[idx] * 100 + 127) / 255;
        int b100 = ((int)pal_b[idx] * 100 + 127) / 255;
        int plen = std::snprintf(hdr, sizeof(hdr), "#%d;2;%d;%d;%d", idx, r100, g100, b100);
        output_buf.append(hdr, (size_t)plen);
    }

    std::vector<uint8_t> band_masks((size_t)width);
    for (int y0 = 0; y0 < height; y0 += 6) {
        const int bh = std::min(6, height - y0);
        bool band_used[256]{};
        for (int dy = 0; dy < bh; ++dy) {
            const uint8_t* row = qidx + (size_t)(y0 + dy) * (size_t)width;
            for (int x = 0; x < width; ++x) band_used[row[x]] = true;
        }
        bool first_color = true;
        for (int idx = 0; idx < pal_count; ++idx) {
            if (!band_used[idx]) continue;
            if (!first_color) output_buf.push_back('$');
            first_color = false;
            int clen = std::snprintf(hdr, sizeof(hdr), "#%d", idx);
            output_buf.append(hdr, (size_t)clen);

            int last_nonzero = -1;
            for (int x = 0; x < width; ++x) {
                uint8_t m = 0;
                for (int dy = 0; dy < bh; ++dy) {
                    if (qidx[(size_t)(y0 + dy) * (size_t)width + (size_t)x] == idx)
                        m |= (uint8_t)(1u << dy);
                }
                band_masks[(size_t)x] = m;
                if (m) last_nonzero = x;
            }
            if (last_nonzero < 0) continue;
            int x = 0;
            while (x <= last_nonzero) {
                uint8_t m = band_masks[(size_t)x];
                int run = 1;
                while (x + run <= last_nonzero && band_masks[(size_t)(x + run)] == m) ++run;
                char ch = (char)(63 + m);
                if (run >= 4) {
                    int rlen = std::snprintf(hdr, sizeof(hdr), "!%d%c", run, ch);
                    output_buf.append(hdr, (size_t)rlen);
                } else {
                    output_buf.append((size_t)run, ch);
                }
                x += run;
            }
        }
        if (y0 + 6 < height) output_buf.push_back('-');
    }
    output_buf.append("\x1b\\\x1b[?2026l");
}

void
Screen::draw_ansi_half() {
    if (width < 1 || height < 2 || buffer.size() != (size_t)width * (size_t)height) {
        prev_buffer.clear();
        output_buf.clear();
        return;
    }
    bool need_clear = false;
    const bool full = prepare_draw(&need_clear);
    const int rows = height / 2;
    const int tol = ansi_tolerance;
    const size_t pc = (size_t)width * (size_t)height;
    const bool ov_cur = has_overlay && overlay_buffer.size() == pc;
    const bool ov_prev = !full && prev_has_overlay && prev_overlay_buffer.size() == pc;
    auto close_rgb = [&](Color a, Color b, int lim) {
        if (a == b) return true;
        if (lim == 0) return false;
        return std::abs((int)((a >> 16) & 0xFF) - (int)((b >> 16) & 0xFF)) <= lim &&
               std::abs((int)((a >> 8) & 0xFF) - (int)((b >> 8) & 0xFF)) <= lim &&
               std::abs((int)(a & 0xFF) - (int)(b & 0xFF)) <= lim;
    };
    output_buf.clear();
    output_buf.reserve((size_t)width * (size_t)rows * 16u + 64u);
    output_buf.append(need_clear ? "\x1b[?2026h\x1b[2J\x1b[H" : (full ? "\x1b[?2026h\x1b[H" : "\x1b[?2026h"));
    Color last_fg = ~0u, last_bg = ~0u;
    int cur_r = -1, cur_c = -1;
    bool any = false;
    char seq[64];
    for (int r = 0; r < rows; ++r) {
        const size_t off = (size_t)(r * 2) * (size_t)width;
        const Color* top = buffer.data() + off;
        const Color* bot = top + (size_t)width;
        Color* ptop = prev_buffer.data() + off;
        Color* pbot = ptop + (size_t)width;
        const Color* ovt = ov_cur ? overlay_buffer.data() + off : nullptr;
        const Color* ovb = ovt ? ovt + (size_t)width : nullptr;
        Color* povt = (prev_overlay_buffer.size() == pc) ? prev_overlay_buffer.data() + off : nullptr;
        Color* povb = povt ? povt + (size_t)width : nullptr;
        for (int c = 0; c < width; ++c) {
            const Color ot = ovt ? ovt[c] : 0u;
            const Color ob = ovb ? ovb[c] : 0u;
            const Color pot = (ov_prev && povt) ? povt[c] : 0u;
            const Color pob = (ov_prev && povb) ? povb[c] : 0u;
            const Color ct = (ot & 0xFF000000u) ? (ot & 0xFFFFFFu) : top[c];
            const Color cb = (ob & 0xFF000000u) ? (ob & 0xFFFFFFu) : bot[c];
            const int cell_tol = ((ot | ob) & 0xFF000000u) ? 0 : tol;
            const bool ov_changed = (ot != pot || ob != pob);
            if (!full && !ov_changed && close_rgb(ct, ptop[c], cell_tol) && close_rgb(cb, pbot[c], cell_tol))
                continue;
            ptop[c] = top[c];
            pbot[c] = bot[c];
            if (povt) povt[c] = ot;
            if (povb) povb[c] = ob;
            any = true;
            if (cur_r != r || cur_c != c) {
                int len = std::snprintf(seq, sizeof(seq), "\x1b[%d;%dH", r + 1, c + 1);
                output_buf.append(seq, (size_t)len);
            }
            const bool need_fg = (last_fg == ~0u || !close_rgb(ct, last_fg, cell_tol));
            const bool need_bg = (last_bg == ~0u || !close_rgb(cb, last_bg, cell_tol));
            if (need_fg && need_bg) {
                int len = std::snprintf(seq, sizeof(seq), "\x1b[38;2;%u;%u;%u;48;2;%u;%u;%um",
                                        (ct >> 16) & 0xFF, (ct >> 8) & 0xFF, ct & 0xFF,
                                        (cb >> 16) & 0xFF, (cb >> 8) & 0xFF, cb & 0xFF);
                output_buf.append(seq, (size_t)len);
                last_fg = ct; last_bg = cb;
            } else if (need_fg) {
                int len = std::snprintf(seq, sizeof(seq), "\x1b[38;2;%u;%u;%um",
                                        (ct >> 16) & 0xFF, (ct >> 8) & 0xFF, ct & 0xFF);
                output_buf.append(seq, (size_t)len);
                last_fg = ct;
            } else if (need_bg) {
                int len = std::snprintf(seq, sizeof(seq), "\x1b[48;2;%u;%u;%um",
                                        (cb >> 16) & 0xFF, (cb >> 8) & 0xFF, cb & 0xFF);
                output_buf.append(seq, (size_t)len);
                last_bg = cb;
            }
            output_buf.append("\xE2\x96\x80", 3); // U+2580 UPPER HALF BLOCK
            cur_r = r;
            cur_c = c + 1;
        }
    }
    prev_has_overlay = ov_cur;
    if (!any && !full) output_buf.clear();
    else output_buf.append("\x1b[?2026l");
}

void
Screen::draw_ansi_full() {
    if (width < 1 || height < 1 || buffer.size() != (size_t)width * (size_t)height) {
        prev_buffer.clear();
        output_buf.clear();
        return;
    }
    bool need_clear = false;
    const bool full = prepare_draw(&need_clear);
    const int tol = ansi_tolerance;
    const size_t pc = (size_t)width * (size_t)height;
    const bool ov_cur = has_overlay && overlay_buffer.size() == pc;
    const bool ov_prev = !full && prev_has_overlay && prev_overlay_buffer.size() == pc;
    auto close_rgb = [&](Color a, Color b, int lim) {
        if (a == b) return true;
        if (lim == 0) return false;
        return std::abs((int)((a >> 16) & 0xFF) - (int)((b >> 16) & 0xFF)) <= lim &&
               std::abs((int)((a >> 8) & 0xFF) - (int)((b >> 8) & 0xFF)) <= lim &&
               std::abs((int)(a & 0xFF) - (int)(b & 0xFF)) <= lim;
    };
    output_buf.clear();
    output_buf.reserve((size_t)width * (size_t)height * 12u + 64u);
    output_buf.append(need_clear ? "\x1b[?2026h\x1b[2J\x1b[H" : (full ? "\x1b[?2026h\x1b[H" : "\x1b[?2026h"));
    Color last_bg = ~0u;
    int cur_r = -1, cur_c = -1;
    bool any = false;
    char seq[48];
    for (int r = 0; r < height; ++r) {
        const size_t off = (size_t)r * (size_t)width;
        const Color* row = buffer.data() + off;
        Color* prow = prev_buffer.data() + off;
        const Color* ovr = ov_cur ? overlay_buffer.data() + off : nullptr;
        Color* povr = (prev_overlay_buffer.size() == pc) ? prev_overlay_buffer.data() + off : nullptr;
        for (int c = 0; c < width; ++c) {
            const Color ov = ovr ? ovr[c] : 0u;
            const Color pov = (ov_prev && povr) ? povr[c] : 0u;
            Color cb = (ov & 0xFF000000u) ? (ov & 0xFFFFFFu) : row[c];
            const int cell_tol = (ov & 0xFF000000u) ? 0 : tol;
            if (!full && ov == pov && close_rgb(cb, prow[c], cell_tol)) continue;
            prow[c] = row[c];
            if (povr) povr[c] = ov;
            any = true;
            if (cur_r != r || cur_c != c) {
                int len = std::snprintf(seq, sizeof(seq), "\x1b[%d;%dH", r + 1, c + 1);
                output_buf.append(seq, (size_t)len);
            }
            if (last_bg == ~0u || !close_rgb(cb, last_bg, cell_tol)) {
                int len = std::snprintf(seq, sizeof(seq), "\x1b[48;2;%u;%u;%um",
                                        (cb >> 16) & 0xFF, (cb >> 8) & 0xFF, cb & 0xFF);
                output_buf.append(seq, (size_t)len);
                last_bg = cb;
            }
            output_buf.push_back(' ');
            cur_r = r;
            cur_c = c + 1;
        }
    }
    prev_has_overlay = ov_cur;
    if (!any && !full) output_buf.clear();
    else output_buf.append("\x1b[?2026l");
}

void
Screen::draw() {
    if (protocol == TerminalProtocol::AnsiHalf) { draw_ansi_half(); return; }
    if (protocol == TerminalProtocol::AnsiFull) { draw_ansi_full(); return; }
    if (protocol == TerminalProtocol::Kitty) { draw_kitty(); return; }
    if (protocol == TerminalProtocol::Sixel) { draw_sixel(); return; }
    if (width < 2 || height < 2 || buffer.size() != (size_t)width * (size_t)height) {
        prev_buffer.clear();
        output_buf.clear();
        return;
    }
    const int rows = height / 2;
    bool need_clear = false;
    const bool full = prepare_draw(&need_clear);
    output_buf = need_clear ? "\x1b[?2026h\x1b[2J\x1b[H" : (full ? "\x1b[?2026h\x1b[H" : "\x1b[?2026h");
    const size_t capacity = draw_band_max_bytes(0, rows);
    if (capacity > draw_scratch.size()) draw_scratch.resize(capacity);
    const size_t written = draw_band_raw(0, rows, full, draw_scratch.data());
    prev_encode_level = adaptive_encode_level;
    prev_has_overlay = has_overlay && overlay_buffer.size() == (size_t)width * (size_t)height;
    output_buf.append(draw_scratch.data(), written);
    output_buf.append("\x1b[?2026l");
}
void
Screen::calculate_fps(double ft) {
    static int bc = 0;
    static double bm = 0.0;
    static auto lu = std::chrono::steady_clock::now();
    if (!(ft > 0.0) || !std::isfinite(ft))
        return;
    bm += ft;
    ++bc;
    auto now = std::chrono::steady_clock::now();
    const double dt_disp = std::chrono::duration<double>(now - lu).count();
    if (bc >= 10 || dt_disp >= 0.5) {
        const double avg_ms = bm / (double)bc;
        const double avg = 1000.0 / std::max(1e-6, avg_ms);
        fps = (int)std::lround(avg);
        if (avg < fps_min)
            fps_min = avg;
        if (avg > fps_max)
            fps_max = avg;
        if (dt_disp >= 1.0) {
            char buf[64];
            snprintf(buf, sizeof(buf), "FPS: %.0f/%.0f", fps_min, fps_max);
            fps_display = buf;
            fps_min = 1e9;
            fps_max = 0.0;
            lu = now;
        }
        bm = 0.0;
        bc = 0;
    }
}

// Filter in linear light, then round back to the display-referred sRGB buffer.
Color
Screen::resolve_ssaa(Color a, Color b, Color c, Color d) {
    if (a == b && a == c && a == d)
        return a;
    const auto& lin = PBRTables::get().srgb_to_lin;
    auto channel = [&](int shift) -> Color {
        const float sum = lin[(a >> shift) & 255] + lin[(b >> shift) & 255] +
                          lin[(c >> shift) & 255] + lin[(d >> shift) & 255];
        return (Color)(PBRTables::linear_to_srgb_255(sum * 0.25f) + 0.5f);
    };
    return (channel(16) << 16) | (channel(8) << 8) | channel(0);
}

void
Screen::apply_ssaa() {
    if (width < 2 || height < 2 || buffer.size() != (size_t)width * (size_t)height)
        return;
    const int nw = width / 2, nh = height / 2;
    aa_scratch.resize((size_t)nw * (size_t)nh);
    for (int y = 0; y < nh; ++y)
        for (int x = 0; x < nw; ++x) {
            const size_t s = (size_t)(x * 2) + (size_t)(y * 2) * (size_t)width;
            aa_scratch[(size_t)y * nw + x] = resolve_ssaa(buffer[s], buffer[s + 1],
                                                        buffer[s + width], buffer[s + width + 1]);
        }
    buffer.swap(aa_scratch);
    z_buffer.assign(buffer.size(), 0);
    width = nw;
    height = nh;
}

void
Screen::apply_fxaa_band(int y_start, int y_end) {
    const int w = width;
    const int h = height;
    if (w <= 0 || h <= 0 || buffer.size() != (size_t)w * (size_t)h || aa_scratch.size() != buffer.size())
        return;
    const Color* src = buffer.data();
    Color* dst = aa_scratch.data();
    auto fast_lum = [](Color c) -> int {
        return (((int)((c >> 16) & 0xFF) * 77 + (int)((c >> 8) & 0xFF) * 150 + (int)(c & 0xFF) * 29) >> 8);
    };
#if RENDER_ENGINE_HAS_AVX2
    const __m256i v_mff = _mm256_set1_epi32(0xFF);
    const __m256i v_c77 = _mm256_set1_epi32(77);
    const __m256i v_c150 = _mm256_set1_epi32(150);
    const __m256i v_c29 = _mm256_set1_epi32(29);
    const __m256i v_c21 = _mm256_set1_epi32(21);
    const __m256i v_c14 = _mm256_set1_epi32(14);
    const __m256i v_c256 = _mm256_set1_epi32(256);
    const __m256i v_c128 = _mm256_set1_epi32(128);
    const __m256 v_f25 = _mm256_set1_ps(2.5f);
    const __m256 v_f1 = _mm256_set1_ps(1.0f);
    const __m256 v_f045 = _mm256_set1_ps(0.45f);
    const __m256 v_f256 = _mm256_set1_ps(256.0f);
    const __m256 v_fhalf = _mm256_set1_ps(0.5f);
    const __m256 v_fzero = _mm256_setzero_ps();
    auto avx2_lum8 = [&](__m256i c) -> __m256i {
        const __m256i r = _mm256_and_si256(_mm256_srli_epi32(c, 16), v_mff);
        const __m256i g = _mm256_and_si256(_mm256_srli_epi32(c, 8), v_mff);
        const __m256i b = _mm256_and_si256(c, v_mff);
        return _mm256_srli_epi32(
            _mm256_add_epi32(_mm256_add_epi32(_mm256_mullo_epi32(r, v_c77), _mm256_mullo_epi32(g, v_c150)),
                             _mm256_mullo_epi32(b, v_c29)),
            8);
    };
#endif
    const int ys = std::max(0, y_start);
    const int ye = std::min(h, y_end);
    for (int y = ys; y < ye; ++y) {
        const Color* row = src + (size_t)y * (size_t)w;
        Color* out = dst + (size_t)y * (size_t)w;
        if (w <= 2 || y == 0 || y == h - 1) {
            std::memcpy(out, row, (size_t)w * sizeof(Color));
            continue;
        }
        const Color* row_up = row - w;
        const Color* row_dn = row + w;
        out[0] = row[0];
        out[w - 1] = row[w - 1];
        int x = 1;
#if RENDER_ENGINE_HAS_AVX2
        for (; x + 7 < w - 1; x += 8) {
            const __m256i v_cc = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + x));
            const __m256i v_cl = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + x - 1));
            const __m256i v_cr = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + x + 1));
            const __m256i v_ct = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row_up + x));
            const __m256i v_cb = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row_dn + x));
            // 4-instruction uniform-region fast skip (sky, flat walls, flat fog)
            const __m256i v_diff = _mm256_or_si256(
                _mm256_or_si256(_mm256_xor_si256(v_cc, v_cl), _mm256_xor_si256(v_cc, v_cr)),
                _mm256_or_si256(_mm256_xor_si256(v_cc, v_ct), _mm256_xor_si256(v_cc, v_cb)));
            if (_mm256_testz_si256(v_diff, v_diff)) {
                _mm256_storeu_si256(reinterpret_cast<__m256i*>(out + x), v_cc);
                continue;
            }
            const __m256i v_lc = avx2_lum8(v_cc);
            const __m256i v_ll = avx2_lum8(v_cl);
            const __m256i v_lr = avx2_lum8(v_cr);
            const __m256i v_lt = avx2_lum8(v_ct);
            const __m256i v_lb = avx2_lum8(v_cb);
            const __m256i v_mn = _mm256_min_epi32(_mm256_min_epi32(v_lc, _mm256_min_epi32(v_ll, v_lr)),
                                                  _mm256_min_epi32(v_lt, v_lb));
            const __m256i v_mx = _mm256_max_epi32(_mm256_max_epi32(v_lc, _mm256_max_epi32(v_ll, v_lr)),
                                                  _mm256_max_epi32(v_lt, v_lb));
            const __m256i v_range = _mm256_sub_epi32(v_mx, v_mn);
            const __m256i v_minth = _mm256_max_epi32(v_c14, _mm256_srli_epi32(_mm256_mullo_epi32(v_mx, v_c21), 8));
            const __m256i v_edge = _mm256_cmpgt_epi32(v_range, v_minth);
            if (_mm256_testz_si256(v_edge, v_edge)) {
                _mm256_storeu_si256(reinterpret_cast<__m256i*>(out + x), v_cc);
                continue;
            }
            const __m256 v_den = _mm256_max_ps(_mm256_mul_ps(_mm256_cvtepi32_ps(v_minth), v_f25), v_f1);
            const __m256 v_blend = _mm256_min_ps(
                _mm256_max_ps(_mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_sub_epi32(v_range, v_minth)), avx2_rcp_nr(v_den)), v_fzero),
                v_f045);
            const __m256i v_wi = _mm256_cvttps_epi32(_mm256_add_ps(_mm256_mul_ps(v_blend, v_f256), v_fhalf));
            const __m256i v_iwi = _mm256_sub_epi32(v_c256, v_wi);
            const __m256i v_horiz = _mm256_cmpgt_epi32(
                _mm256_abs_epi32(_mm256_sub_epi32(v_ll, v_lr)),
                _mm256_abs_epi32(_mm256_sub_epi32(v_lt, v_lb)));
            const __m256i v_a = _mm256_blendv_epi8(v_cl, v_ct, v_horiz);
            const __m256i v_b = _mm256_blendv_epi8(v_cr, v_cb, v_horiz);
            const __m256i v_avg = _mm256_avg_epu8(v_a, v_b);
            const __m256i v_cr_c = _mm256_and_si256(_mm256_srli_epi32(v_cc, 16), v_mff);
            const __m256i v_cg_c = _mm256_and_si256(_mm256_srli_epi32(v_cc, 8), v_mff);
            const __m256i v_cb_c = _mm256_and_si256(v_cc, v_mff);
            const __m256i v_ar = _mm256_and_si256(_mm256_srli_epi32(v_avg, 16), v_mff);
            const __m256i v_ag = _mm256_and_si256(_mm256_srli_epi32(v_avg, 8), v_mff);
            const __m256i v_ab = _mm256_and_si256(v_avg, v_mff);
            const __m256i v_nr = _mm256_srli_epi32(_mm256_add_epi32(_mm256_add_epi32(_mm256_mullo_epi32(v_cr_c, v_iwi), _mm256_mullo_epi32(v_ar, v_wi)), v_c128), 8);
            const __m256i v_ng = _mm256_srli_epi32(_mm256_add_epi32(_mm256_add_epi32(_mm256_mullo_epi32(v_cg_c, v_iwi), _mm256_mullo_epi32(v_ag, v_wi)), v_c128), 8);
            const __m256i v_nb = _mm256_srli_epi32(_mm256_add_epi32(_mm256_add_epi32(_mm256_mullo_epi32(v_cb_c, v_iwi), _mm256_mullo_epi32(v_ab, v_wi)), v_c128), 8);
            const __m256i v_blended = _mm256_or_si256(_mm256_or_si256(_mm256_slli_epi32(v_nr, 16), _mm256_slli_epi32(v_ng, 8)), v_nb);
            _mm256_storeu_si256(reinterpret_cast<__m256i*>(out + x), _mm256_blendv_epi8(v_cc, v_blended, v_edge));
        }
#endif
        for (; x < w - 1; ++x) {
            const Color cc = row[x];
            const Color cl = row[x - 1];
            const Color cr = row[x + 1];
            const Color ct = row_up[x];
            const Color cb = row_dn[x];
            const int lc = fast_lum(cc);
            const int ll = fast_lum(cl);
            const int lr = fast_lum(cr);
            const int lt = fast_lum(ct);
            const int lb = fast_lum(cb);
            int mn = lc, mx = lc;
            if (ll < mn) mn = ll; else if (ll > mx) mx = ll;
            if (lr < mn) mn = lr; else if (lr > mx) mx = lr;
            if (lt < mn) mn = lt; else if (lt > mx) mx = lt;
            if (lb < mn) mn = lb; else if (lb > mx) mx = lb;
            const int range = mx - mn;
            const int min_th = std::max(14, (mx * 21) >> 8); // ~0.082 * mx
            if (range <= min_th) {
                out[x] = cc;
                continue;
            }
            const float blend = std::min((float)(range - min_th) / std::max((float)min_th * 2.5f, 1.0f), 0.45f);
            const int w_i = (int)(blend * 256.0f + 0.5f);
            const int iw_i = 256 - w_i;
            const Color a = (std::abs(ll - lr) > std::abs(lt - lb)) ? ct : cl;
            const Color b = (std::abs(ll - lr) > std::abs(lt - lb)) ? cb : cr;
            const int cr_c = (int)((cc >> 16) & 0xFF), cg_c = (int)((cc >> 8) & 0xFF), cb_c = (int)(cc & 0xFF);
            const int avg_r = ((int)((a >> 16) & 0xFF) + (int)((b >> 16) & 0xFF) + 1) >> 1;
            const int avg_g = ((int)((a >> 8) & 0xFF) + (int)((b >> 8) & 0xFF) + 1) >> 1;
            const int avg_b = ((int)(a & 0xFF) + (int)(b & 0xFF) + 1) >> 1;
            const int nr = (cr_c * iw_i + avg_r * w_i + 128) >> 8;
            const int ng = (cg_c * iw_i + avg_g * w_i + 128) >> 8;
            const int nb = (cb_c * iw_i + avg_b * w_i + 128) >> 8;
            out[x] = (Color)((nr << 16) | (ng << 8) | nb);
        }
    }
}

void
Screen::apply_fxaa() {
    if (width <= 2 || height <= 2 || buffer.size() != (size_t)width * (size_t)height)
        return;
    if (aa_scratch.size() != buffer.size())
        aa_scratch.resize(buffer.size());
    apply_fxaa_band(0, height);
    buffer.swap(aa_scratch);
}

void
Screen::apply_taa() {
    resolve_taa(nullptr, 0, 0, {}, {}, [&](auto rows) { rows(0, height); });
}

template<class RunRows>
void
Screen::resolve_taa(const Mat4* current_to_previous, float fx, float fy, Vec2f jitter, Vec2f previous_jitter, RunRows run, bool skip_history_blend) {
    if (width <= 0 || height <= 0 || buffer.size() != (size_t)width * (size_t)height)
        return;
    const bool reproject = current_to_previous && fx > 0 && fy > 0 && z_buffer.size() == buffer.size();
    if (reproject) velocity.resize(buffer.size());
    else velocity.clear();
    if (taa_width != width || taa_history.size() != buffer.size() || (reproject && taa_depth.size() != buffer.size())) {
        if (reproject) taa_depth = z_buffer;
        else taa_depth.clear();
        taa_width = width;
        taa_history = buffer;
        taa_frame_count = 1;
        return;
    }
    aa_scratch.resize(buffer.size());
    const auto& lin = PBRTables::get().srgb_to_lin;
    auto blend = [&](int a, int b, float hist_w) -> int {
        if (a == b) return a;
        const float cur_w = 1.0f - hist_w;
        return (int)(PBRTables::linear_to_srgb_255(lin[a] * hist_w + lin[b] * cur_w) + 0.5f);
    };
    run([&](int first_row, int last_row) {
        for (int y = first_row; y < last_row; ++y) {
            for (int x = 0; x < width; x++) {
                size_t i = (size_t)x + (size_t)y * (size_t)width;
                const Color cur_px = buffer[i];
                float hist_w = 0.5f;
                int hx_r = 0, hx_g = 0, hx_b = 0;
                if (reproject) {
                    aa_scratch[i] = cur_px;
                    velocity[i] = {};
                    const bool is_fg = (z_buffer[i] > 0.0f);
                    const float z = is_fg ? (1.0f / z_buffer[i]) : 1.0f;
                    const float vx = (x + 0.5f - width * 0.5f - jitter.u * 0.6f) * z / fx;
                    const float vy = (height * 0.5f + jitter.v * 0.6f - y - 0.5f) * z / fy;
                    const MotionTriangle* motion = (is_fg && !motion_hits.empty()) ? motion_hits[i] : nullptr;
                    // Sky (z == 0) reprojects at infinity using pure camera rotation (w = 0)
                    const Vec4 p = motion
                        ? motion->previous_at(x, y)
                        : (*current_to_previous * Vec4(vx, vy, z, is_fg ? 1.0f : 0.0f));
                    if (!(p.z > 0.0f)) continue;
                    const float u = width * 0.5f + previous_jitter.u * 0.6f + fx * p.x / p.z;
                    const float v = height * 0.5f + previous_jitter.v * 0.6f - fy * p.y / p.z;
                    const float vel_u = x + 0.5f - u + (previous_jitter.u - jitter.u) * 0.6f;
                    const float vel_v = y + 0.5f - v + (previous_jitter.v - jitter.v) * 0.6f;
                    const float hx = x + 0.5f - vel_u;
                    const float hy = y + 0.5f - vel_v;
                    if (!(hx >= 0.0f && hx < (float)width && hy >= 0.0f && hy < (float)height)) continue;
                    velocity[i] = {vel_u, vel_v};

                    auto depth_ok = [&](size_t idx) -> bool {
                        const float td = taa_depth[idx];
                        if (!is_fg) return td <= 0.0f;
                        return td > 0.0f && fabsf(td * p.z - 1.0f) < 0.04f;
                    };

                    // Depth-aware bilinear sampling centered on unjittered (hx, hy)
                    const float gx = hx - 0.5f, gy = hy - 0.5f;
                    const int x0 = std::clamp((int)std::floor(gx), 0, width - 1);
                    const int y0 = std::clamp((int)std::floor(gy), 0, height - 1);
                    const int x1 = std::min(width - 1, x0 + 1);
                    const int y1 = std::min(height - 1, y0 + 1);
                    const float tx = std::clamp(gx - (float)x0, 0.0f, 1.0f);
                    const float ty = std::clamp(gy - (float)y0, 0.0f, 1.0f);
                    const size_t taps[4] = {
                        (size_t)y0 * (size_t)width + (size_t)x0,
                        (size_t)y0 * (size_t)width + (size_t)x1,
                        (size_t)y1 * (size_t)width + (size_t)x0,
                        (size_t)y1 * (size_t)width + (size_t)x1
                    };
                    const float wts[4] = {
                        (1.0f - tx) * (1.0f - ty), tx * (1.0f - ty),
                        (1.0f - tx) * ty,          tx * ty
                    };
                    float wsum = 0.0f, ar = 0.0f, ag = 0.0f, ab = 0.0f;
                    bool all_same_cur = true;
                    for (int t = 0; t < 4; ++t) {
                        if (!depth_ok(taps[t])) { all_same_cur = false; continue; }
                        const Color hc = taa_history[taps[t]];
                        if (hc != cur_px) all_same_cur = false;
                        ar += lin[(hc >> 16) & 255] * wts[t];
                        ag += lin[(hc >> 8) & 255] * wts[t];
                        ab += lin[hc & 255] * wts[t];
                        wsum += wts[t];
                    }
                    bool has_hist = false;
                    if (wsum > 1e-4f) {
                        if (skip_history_blend || all_same_cur) { aa_scratch[i] = cur_px; continue; }
                        const float inv_w = 1.0f / wsum;
                        hx_r = (int)(PBRTables::linear_to_srgb_255(ar * inv_w) + 0.5f);
                        hx_g = (int)(PBRTables::linear_to_srgb_255(ag * inv_w) + 0.5f);
                        hx_b = (int)(PBRTables::linear_to_srgb_255(ab * inv_w) + 0.5f);
                        has_hist = true;
                    } else if (is_fg) {
                        // 3x3 dilated foreground depth fallback at silhouette boundaries
                        const int cx = std::clamp((int)hx, 0, width - 1);
                        const int cy = std::clamp((int)hy, 0, height - 1);
                        float best_err = 0.05f;
                        size_t best_idx = 0;
                        bool found = false;
                        for (int dy = -1; dy <= 1; ++dy) {
                            const int ny = cy + dy;
                            if (ny < 0 || ny >= height) continue;
                            for (int dx = -1; dx <= 1; ++dx) {
                                const int nx = cx + dx;
                                if (nx < 0 || nx >= width) continue;
                                const size_t ni = (size_t)ny * (size_t)width + (size_t)nx;
                                const float td = taa_depth[ni];
                                if (!(td > 0.0f)) continue;
                                const float err = fabsf(td * p.z - 1.0f);
                                if (err < best_err) { best_err = err; best_idx = ni; found = true; }
                            }
                        }
                        if (found) {
                            const Color hc = taa_history[best_idx];
                            if (skip_history_blend || hc == cur_px) { aa_scratch[i] = cur_px; continue; }
                            hx_r = (int)((hc >> 16) & 255);
                            hx_g = (int)((hc >> 8) & 255);
                            hx_b = (int)(hc & 255);
                            has_hist = true;
                        }
                    }
                    if (!has_hist) continue;
                    const float speed = std::fabs(vel_u) + std::fabs(vel_v);
                    hist_w = std::clamp(0.875f - speed * 0.12f, 0.50f, 0.875f);
                } else {
                    const Color hc = taa_history[i];
                    if (skip_history_blend || cur_px == hc) { aa_scratch[i] = cur_px; continue; }
                    hx_r = (int)((hc >> 16) & 255);
                    hx_g = (int)((hc >> 8) & 255);
                    hx_b = (int)(hc & 255);
                }
                Vec3 cur = unpack_color(cur_px);
                int mi[3] = { (int)cur.x, (int)cur.y, (int)cur.z };
                int ma[3] = { (int)cur.x, (int)cur.y, (int)cur.z };
                const float z_cur = reproject ? z_buffer[i] : 0.0f;
                const bool fg_cur = z_cur > 0.0f;
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        int nx = x + dx, ny = y + dy;
                        if (nx < 0 || nx >= width || ny < 0 || ny >= height)
                            continue;
                        const size_t ni = (size_t)nx + (size_t)ny * (size_t)width;
                        if (reproject) {
                            // Never let background/sky or disjoint depths poison the foreground specular AABB
                            const float zn = z_buffer[ni];
                            if (fg_cur) {
                                if (!(zn > 0.0f) || fabsf(zn / z_cur - 1.0f) >= 0.08f) continue;
                            } else {
                                if (zn > 0.0f) continue;
                            }
                        }
                        Vec3 n = unpack_color(buffer[ni]);
                        if (n.x < mi[0]) mi[0] = n.x;
                        if (n.x > ma[0]) ma[0] = n.x;
                        if (n.y < mi[1]) mi[1] = n.y;
                        if (n.y > ma[1]) ma[1] = n.y;
                        if (n.z < mi[2]) mi[2] = n.z;
                        if (n.z > ma[2]) ma[2] = n.z;
                    }
                const int cr = std::clamp(hx_r, mi[0], ma[0]);
                const int cg = std::clamp(hx_g, mi[1], ma[1]);
                const int cb = std::clamp(hx_b, mi[2], ma[2]);
                if (reproject) {
                    const int max_d = std::max({ std::abs(cr - (int)cur.x), std::abs(cg - (int)cur.y), std::abs(cb - (int)cur.z) });
                    hist_w = std::max(0.45f, hist_w / (1.0f + (float)max_d * 0.015f));
                }
                aa_scratch[i] = pack_color(Vec3(blend(cr, (int)cur.x, hist_w),
                                                blend(cg, (int)cur.y, hist_w),
                                                blend(cb, (int)cur.z, hist_w)));
            }
        }
    });
    buffer.swap(aa_scratch);
    taa_history = buffer;
    if (reproject) taa_depth = z_buffer;
    else taa_depth.clear();
    taa_frame_count = skip_history_blend ? 1 : (taa_frame_count == INT32_MAX ? 16 : taa_frame_count + 1);
}

Vec2f
Screen::halton_jitter(int idx) {
    if (idx < 1)
        idx = 1;
    float f = 1.0f, x = 0.0f;
    int i = idx;
    while (i > 0) {
        f *= 0.5f;
        x += (float)(i & 1) * f;
        i >>= 1;
    }
    f = 1.0f;
    float y = 0.0f;
    i = idx;
    while (i > 0) {
        f /= 3.0f;
        y += (float)(i % 3) * f;
        i /= 3;
    }
    return { x - 0.5f, y - 0.5f };
}

// Retain the original fixed-point public API for existing clients.
Vec2
Screen::halton_sequence(int idx) {
    const auto j = halton_jitter(idx);
    return Vec2((int)(j.u * 1000000), (int)(j.v * 1000000));
}

void
Screen::show() const {
    if (!output_buf.empty())
        platform::console_write(output_buf.data(), output_buf.size());
}

