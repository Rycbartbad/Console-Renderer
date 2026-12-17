// ── Transform implementation ───────────────────────────────────
void
Transform::translate(Mesh& m, const Vec4& t) {
    const size_t n = m.vertices.size();
    const bool has_soa = (m.vx.size() == n && m.vy.size() == n && m.vz.size() == n);
    for (size_t i = 0; i < n; ++i) {
        m.vertices[i].x += t.x;
        m.vertices[i].y += t.y;
        m.vertices[i].z += t.z;
        if (has_soa) {
            m.vx[i] = m.vertices[i].x;
            m.vy[i] = m.vertices[i].y;
            m.vz[i] = m.vertices[i].z;
        }
    }
    m.center.x += t.x;
    m.center.y += t.y;
    m.center.z += t.z;
    if (!has_soa || !m.has_aabb) {
        m.sync_soa_vertices();
    } else {
        m.aabb_min.x += t.x; m.aabb_min.y += t.y; m.aabb_min.z += t.z;
        m.aabb_max.x += t.x; m.aabb_max.y += t.y; m.aabb_max.z += t.z;
    }
}
void
Transform::translate(Vec4& p, const Vec4& t) {
    p.x += t.x;
    p.y += t.y;
    p.z += t.z;
}
void
Transform::rotate(Mesh& m, const Vec4& c, Vec4 axis, float a) {
    const Vec4 pivot = c; // c may alias m.center.
    translate(m, Vec4(-pivot.x, -pivot.y, -pivot.z, 0));
    rotate(m, axis, a);
    translate(m, pivot);
}
void
Transform::rotate(Mesh& m, Vec4 axis, float a) {
    axis.normalize();
    const float ca = cosf(a), sa = sinf(a), omc = 1.0f - ca;
    const size_t vn = m.vertices.size();
    const bool has_soa = (m.vx.size() == vn && m.vy.size() == vn && m.vz.size() == vn);
    float mnx = 1e30f, mny = 1e30f, mnz = 1e30f;
    float mxx = -1e30f, mxy = -1e30f, mxz = -1e30f;
    for (size_t idx = 0; idx < vn; ++idx) {
        auto& i = m.vertices[idx];
        i = i * ca + axis.cross3(i) * sa + axis * (axis.dot3(i) * omc);
        i.w = 1;
        if (has_soa) {
            m.vx[idx] = i.x;
            m.vy[idx] = i.y;
            m.vz[idx] = i.z;
        }
        if (i.x < mnx) mnx = i.x;
        if (i.x > mxx) mxx = i.x;
        if (i.y < mny) mny = i.y;
        if (i.y > mxy) mxy = i.y;
        if (i.z < mnz) mnz = i.z;
        if (i.z > mxz) mxz = i.z;
    }
    for (auto& n : m.normals) {
        n = n * ca + axis.cross3(n) * sa + axis * (axis.dot3(n) * omc);
        n.w = 0;
    }
    for (auto& t : m.tangents) {
        const float tw = t.w;
        t = t * ca + axis.cross3(t) * sa + axis * (axis.dot3(t) * omc);
        t.w = tw;
    }
    m.center = m.center * ca + axis.cross3(m.center) * sa + axis * (axis.dot3(m.center) * omc);
    m.center.w = 1;
    if (!has_soa || vn == 0) {
        m.sync_soa_vertices();
    } else {
        m.aabb_min = Vec4(mnx, mny, mnz, 1.0f);
        m.aabb_max = Vec4(mxx, mxy, mxz, 1.0f);
        m.has_aabb = true;
    }
}
void
Transform::rotate(Vec4& d, Vec4 axis, float a) {
    axis.normalize();
    const float ca = cosf(a), sa = sinf(a), omc = 1.0f - ca;
    d = d * ca + axis.cross3(d) * sa + axis * (axis.dot3(d) * omc);
    d.w = 0;
}
void
Transform::rotate(Vec3& p, Vec4 axis, float a) {
    axis.normalize();
    const float ca = cosf(a), sa = sinf(a), omc = 1.0f - ca;
    auto t = Vec4((float)p.x, (float)p.y, (float)p.z, 0);
    p = (t * ca + axis.cross3(t) * sa + axis * (axis.dot3(t) * omc)).to_vec3();
}
void
Transform::scale(Mesh& mesh, float s) {
    mesh.center.x *= s;
    mesh.center.y *= s;
    mesh.center.z *= s;
    const size_t vn = mesh.vertices.size();
    const bool has_soa = (mesh.vx.size() == vn && mesh.vy.size() == vn && mesh.vz.size() == vn);
    for (size_t i = 0; i < vn; ++i) {
        mesh.vertices[i].x *= s;
        mesh.vertices[i].y *= s;
        mesh.vertices[i].z *= s;
        if (has_soa) {
            mesh.vx[i] = mesh.vertices[i].x;
            mesh.vy[i] = mesh.vertices[i].y;
            mesh.vz[i] = mesh.vertices[i].z;
        }
    }
    if (s < 0.0f) {
        for (auto& n : mesh.normals) {
            n.x = -n.x;
            n.y = -n.y;
            n.z = -n.z;
        }
        for (auto& t : mesh.tangents) t = t * -1.0f;
        // A reflection reverses winding. Keep per-corner data attached to its index.
        for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
            std::swap(mesh.indices[i + 1], mesh.indices[i + 2]);
            if (mesh.uvs.size() == mesh.indices.size()) std::swap(mesh.uvs[i + 1], mesh.uvs[i + 2]);
            if (mesh.colors.size() == mesh.indices.size()) std::swap(mesh.colors[i + 1], mesh.colors[i + 2]);
        }
    }
    mesh.bounding_radius *= fabsf(s);
    if (!has_soa || !mesh.has_aabb) {
        mesh.sync_soa_vertices();
    } else {
        Vec4 lo(mesh.aabb_min.x * s, mesh.aabb_min.y * s, mesh.aabb_min.z * s, 1.0f);
        Vec4 hi(mesh.aabb_max.x * s, mesh.aabb_max.y * s, mesh.aabb_max.z * s, 1.0f);
        if (s < 0.0f) std::swap(lo, hi);
        mesh.aabb_min = lo;
        mesh.aabb_max = hi;
    }
}

// ── Layer2D implementation ─────────────────────────────────────
Layer2D::Layer2D(int w, int h, int z)
  : m_width(std::max(0, w))
  , m_height(std::max(0, h))
  , m_z(z)
  , m_cells((size_t)std::max(0, w) * (size_t)std::max(0, h)) {
    clear();
}
void
Layer2D::clear(Vec3 bg) {
    Cell e;
    e.bg = bg;
    e.fg = Vec3(255, 255, 255);
    e.ch = ' ';
    e.transparent = true;
    e.has_text = false;
    std::fill(m_cells.begin(), m_cells.end(), e);
}
void
Layer2D::set_cell(int x, int y, char ch, Vec3 fg, Vec3 bg) {
    if (x < 0 || x >= m_width || y < 0 || y >= m_height)
        return;
    auto& c = cell(x, y);
    c.bg = bg;
    c.fg = fg;
    c.ch = ch;
    c.transparent = false;
    c.has_text = (ch != ' ');
    if (c.has_text) {
        // The anchor paints the whole glyph. Discard earlier pixels beneath it,
        // while allowing subsequent drawing to cover individual glyph pixels.
        for (int dy = 0; dy < std::min(5, m_height - y); ++dy)
            for (int dx = dy == 0 ? 1 : 0; dx < std::min(3, m_width - x); ++dx)
                cell(x + dx, y + dy).transparent = true;
    }
}
static int
n2x(float n, int dim) {
    if (!std::isfinite(n)) return 0;
    // Keep room for endpoint addition and the doubled Bresenham error.
    constexpr int limit = INT32_MAX / 8;
    return (int)std::clamp(n * dim, -(float)limit, (float)limit);
}
void
Layer2D::fill_rect(float nx, float ny, float nw, float nh, Vec3 bg) {
    int x = n2x(nx, m_width), y = n2x(ny, m_height), w = n2x(nw, m_width), h = n2x(nh, m_height);
    int x0 = std::max(0, x), y0 = std::max(0, y), x1 = std::min(m_width, x + w), y1 = std::min(m_height, y + h);
    for (int r = y0; r < y1; r++)
        for (int c = x0; c < x1; c++)
            set_cell(c, r, ' ', bg, bg);
}
void
Layer2D::set_stroke(int sx, int sy) {
    m_stroke_x = std::max(1, sx);
    m_stroke_y = std::max(1, sy);
}
void
Layer2D::set_stroke_for(TerminalProtocol proto, int base) {
    const int by = std::max(1, base);
    const bool tall = (proto == TerminalProtocol::Ansi || proto == TerminalProtocol::AnsiFull);
    set_stroke(tall ? by * 2 : by, by);
}
void
Layer2D::draw_border(float nx, float ny, float nw, float nh, Vec3 col) {
    int x = n2x(nx, m_width), y = n2x(ny, m_height), w = n2x(nw, m_width), h = n2x(nh, m_height);
    if (w <= 0 || h <= 0)
        return;
    const int tx = std::min(m_stroke_x, w);
    const int ty = std::min(m_stroke_y, h);
    const int x_end = std::min(m_width, x + w);
    const int y_end = std::min(m_height, y + h);
    for (int py = std::max(0, y); py < y_end; ++py) {
        const bool y_edge = (py < y + ty || py >= y + h - ty);
        if (y_edge) {
            for (int px = std::max(0, x); px < x_end; ++px)
                set_cell(px, py, ' ', col, col);
        } else {
            for (int px = std::max(0, x); px < std::min(x_end, x + tx); ++px)
                set_cell(px, py, ' ', col, col);
            for (int px = std::max(0, x + w - tx); px < x_end; ++px)
                set_cell(px, py, ' ', col, col);
        }
    }
}

// Advance one square per glyph: the first three of five columns carry ink.
static int
glyph_size(int height, float scale) {
    return std::max(5, n2x(scale, height));
}

static const uint8_t*
glyph_rows(unsigned char c) {
    if (c < 32 || c > 126) c = '?';
    return s_font3x5 + (c - 32) * 5;
}

void
Layer2D::draw_text(float nx, float ny, const std::string& text, Vec3 fg, Vec3 bg, float scale) {
    text_pixels(n2x(nx, m_width), n2x(ny, m_height), text, fg, &bg, glyph_size(m_height, scale), m_width, m_height);
}

void
Layer2D::text_pixels(int x, int y, const std::string& text, Vec3 fg, const Vec3* bg, int size, int right, int bottom) {
    right = std::min(right, m_width);
    bottom = std::min(bottom, m_height);
    if (y >= bottom || y + size <= 0) return;
    for (unsigned char c : text) {
        if (x >= right) break;
        const auto* rows = glyph_rows(c);
        for (int py = std::max(0, y); py < std::min(bottom, y + size); ++py) {
            const auto bits = rows[(int64_t)(py - y) * 5 / size];
            for (int px = std::max(0, x); px < std::min(right, x + size); ++px) {
                const int col = (int)((int64_t)(px - x) * 5 / size);
                const bool ink = (bits & (0x80 >> col)) != 0;
                if (!ink && !bg) continue;
                const Vec3 color = ink ? fg : *bg;
                set_cell(px, py, ' ', color, color);
            }
        }
        x += size;
    }
}
void
Layer2D::draw_line(float nx0, float ny0, float nx1, float ny1, Vec3 col) {
    int x0 = n2x(nx0, m_width), y0 = n2x(ny0, m_height), x1 = n2x(nx1, m_width), y1 = n2x(ny1, m_height);
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
    const int ox = m_stroke_x / 2, oy = m_stroke_y / 2;
    while (true) {
        for (int bdy = 0; bdy < m_stroke_y; ++bdy)
            for (int bdx = 0; bdx < m_stroke_x; ++bdx)
                set_cell(x0 - ox + bdx, y0 - oy + bdy, ' ', col, col);
        if (x0 == x1 && y0 == y1)
            break;
        int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}
template<class Emit>
static void
layer2d_walk_pixels(const Cell* cells, int mw, int mh, int tw, int th, Emit&& emit) {
    const int w = std::min(mw, tw), h = std::min(mh, th);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const auto& c = cells[(size_t)x + (size_t)y * mw];
            if (c.transparent) continue;
            const Color bg = pack_color(c.bg);
            if (!c.has_text || c.ch == ' ') {
                emit(x, y, bg);
                continue;
            }
            const Color fg = pack_color(c.fg);
            const auto* rows = glyph_rows((unsigned char)c.ch);
            for (int dy = 0; dy < std::min(5, h - y); ++dy)
                for (int dx = 0; dx < std::min(3, w - x); ++dx)
                    emit(x + dx, y + dy, (rows[dy] & (0x80 >> dx)) ? fg : bg);
        }
}
void
Layer2D::composite_to(std::vector<Color>& t, int tw, int th) const {
    if (!m_visible || tw <= 0 || th <= 0 || t.size() < (size_t)tw * th)
        return;
    layer2d_walk_pixels(m_cells.data(), m_width, m_height, tw, th,
                        [&](int x, int y, Color col) { t[(size_t)y * tw + x] = col; });
}
void
Layer2D::composite_overlay(Screen& target) const {
    if (!m_visible || target.width <= 0 || target.height <= 0)
        return;
    layer2d_walk_pixels(m_cells.data(), m_width, m_height, target.width, target.height,
                        [&](int x, int y, Color col) { target.set_overlay_pixel(x, y, col); });
}

// ── TUI implementation ─────────────────────────────────────────
Label::Label(float nx, float ny, const std::string& text, Vec3 fg, float fs)
  : Widget(nx, ny, 0, 0)
  , m_text(text)
  , m_fg(fg)
  , m_scale(fs) {}
void
Label::draw(Layer2D& l) {
    if (l.width() <= 0 || l.height() <= 0) return;
    const int size = glyph_size(l.height(), m_scale);
    const int x = n2x(m_nx, l.width()), y = n2x(m_ny, l.height());
    const int right = m_explicit_size ? x + n2x(m_nw, l.width()) : l.width();
    const int bottom = m_explicit_size ? y + n2x(m_nh, l.height()) : l.height();
    l.text_pixels(x, y, m_text, m_fg, nullptr, size, right, bottom);
}
Button::Button(float nx, float ny, const std::string& text, std::function<void()> cb, Vec3 bg, Vec3 fg, float fs)
  : Widget(nx, ny, 0, 0)
  , m_text(text)
  , m_cb(cb)
  , m_bg(bg)
  , m_fg(fg)
  , m_scale(fs) {}
void
Button::draw(Layer2D& l) {
    m_layer_w = l.width();
    m_layer_h = l.height();
    if (m_layer_w <= 0 || m_layer_h <= 0) return;
    const int size = glyph_size(m_layer_h, m_scale);
    const int x = n2x(m_nx, m_layer_w), y = n2x(m_ny, m_layer_h);
    // One pixel of border and one pixel of padding on each side.
    const int padding = 2;
    m_button_w = m_explicit_size ? n2x(m_nw, m_layer_w) :
        (int)std::min<size_t>(m_text.size(), (INT32_MAX / 4) / size) * size + 2 * padding;
    m_button_h = m_explicit_size ? n2x(m_nh, m_layer_h) : size + 2 * padding;
    const int right = x + m_button_w, bottom = y + m_button_h;
    const int bx = std::min(l.m_stroke_x, std::max(1, m_button_w / 2));
    const int by = std::min(l.m_stroke_y, std::max(1, m_button_h / 2));
    for (int py = std::max(0, y); py < std::min(bottom, m_layer_h); ++py)
        for (int px = std::max(0, x); px < std::min(right, m_layer_w); ++px) {
            const bool edge = px < x + bx || px >= right - bx || py < y + by || py >= bottom - by;
            const Vec3 color = edge ? m_fg : m_bg;
            l.set_cell(px, py, ' ', color, color);
        }
    l.text_pixels(x + padding, y + padding, m_text, m_fg, nullptr, size, right - padding, bottom - padding);
}
bool
Button::handle_click(float nmx, float nmy) {
    if (m_layer_w <= 0 || m_layer_h <= 0 || !(nmx >= 0 && nmx < 1 && nmy >= 0 && nmy < 1))
        return false;
    const int dx = n2x(nmx, m_layer_w) - n2x(m_nx, m_layer_w);
    const int dy = n2x(nmy, m_layer_h) - n2x(m_ny, m_layer_h);
    if (dx < 0 || dx >= m_button_w || dy < 0 || dy >= m_button_h)
        return false;
    if (m_cb) m_cb();
    return true;
}

