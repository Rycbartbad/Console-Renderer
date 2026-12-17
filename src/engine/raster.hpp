// ============================================================
//  Graphics: Line & Triangle
// ============================================================
struct LightPrecomp {
    Vec4 pos;
    float intensity;
    float dr, dg, db;
    float sr, sg, sb;
};

struct ScreenTriangle {
    Vec2 p0, p1, p2;
    Vec4 v0, v1, v2;
    Vec4 normal;
    Vec3 ambient_col;
    Material mat;
    int light_offset = 0;
    int light_count = 0;
    float max_inv_z = 0.0f;
    Vec4 n0{ 0, 0, 0, 0 }, n1{ 0, 0, 0, 0 }, n2{ 0, 0, 0, 0 };
    bool smooth = false;
    Vec2f uv0{ 0.0f, 0.0f }, uv1{ 0.0f, 0.0f }, uv2{ 0.0f, 0.0f };
    const Texture* tex = nullptr;
    Vec4 t0{ 1, 0, 0, 1 }, t1{ 1, 0, 0, 1 }, t2{ 1, 0, 0, 1 };
    Vec3 base_color_srgb{ 255, 255, 255 };
    const Texture* normal_tex = nullptr;
    const Texture* mr_tex = nullptr;
    const Texture* ao_tex = nullptr;
    const Texture* emissive_tex = nullptr;
    bool has_uv = false;
    int16_t tile_id = -1;
    bool linear_lighting = false; // false for legacy, manually prelit triangles
};

struct TriBatch {
    Material mat;
    Vec3 base_color_srgb{ 255, 255, 255 };
    Vec3 ambient_col{ 0, 0, 0 };
    int light_offset = 0;
    int light_count = 0;
    const Texture* tex = nullptr;
    const Texture* normal_tex = nullptr;
    const Texture* mr_tex = nullptr;
    const Texture* ao_tex = nullptr;
    const Texture* emissive_tex = nullptr;
    bool smooth = false;
    bool has_uv = false;
    bool linear_lighting = false;
    bool moving = false;
    // Precomputed per-batch PBR invariants (computed once per batch instead of per triangle!)
    float base_lin_r = 1.0f, base_lin_g = 1.0f, base_lin_b = 1.0f;
    float f0_dielectric = 0.04f;
    float c_metal = 0.0f, c_rough = 0.5f, c_alpha = 0.25f, c_alpha2 = 0.0625f;
    float c_oma_vis = 0.75f, c_om_m = 1.0f, c_one_m_r = 0.5f;
    float em_r = 0.0f, em_g = 0.0f, em_b = 0.0f;
    const float* dfg_r0 = nullptr;
    const float* dfg_r1 = nullptr;
    const int32_t* dfg_r0_u32 = nullptr;
    const int32_t* dfg_r1_u32 = nullptr;
    float dfg_ty = 0.0f, dfg_oty = 1.0f;
    float tile_u_scale = 1.0f, tile_v_scale = 1.0f;
    float tex_tile_w_f = 0.0f, tex_tile_h_f = 0.0f;
    float tex_full_w_f = 0.0f, tex_full_h_f = 0.0f;
    float alpha_cut = 0.5f;
    bool const_mat = true;
    bool do_mip = false;
    bool do_alpha = false;
    bool has_atlas_tiles = false;
    bool albedo_avx2_fast = false;

    void precompute_pbr() {
        if (!mat.pbr) return;
        base_lin_r = PBRTables::srgb_u8_to_linear(base_color_srgb.x);
        base_lin_g = PBRTables::srgb_u8_to_linear(base_color_srgb.y);
        base_lin_b = PBRTables::srgb_u8_to_linear(base_color_srgb.z);
        const float ior_t = (mat.ior - 1.0f) / (mat.ior + 1.0f);
        f0_dielectric = ior_t * ior_t;
        c_metal = std::isfinite(mat.metallic) ? std::clamp(mat.metallic, 0.0f, 1.0f) : 0.0f;
        c_rough = std::isfinite(mat.roughness) ? std::clamp(mat.roughness, 0.045f, 1.0f) : 0.5f;
        c_alpha = c_rough * c_rough;
        c_alpha2 = c_alpha * c_alpha;
        c_oma_vis = 1.0f - c_alpha;
        c_om_m = 1.0f - c_metal;
        c_one_m_r = 1.0f - c_rough;
        em_r = mat.emissive_r * mat.emissive_strength;
        em_g = mat.emissive_g * mat.emissive_strength;
        em_b = mat.emissive_b * mat.emissive_strength;
        const bool valid_mr = (mr_tex && !mr_tex->empty());
        const bool valid_ao = (ao_tex && !ao_tex->empty());
        const_mat = (!valid_mr && !valid_ao);
        if (const_mat) {
            const float dv = c_rough * (float)(EnvironmentIBL::DFG_SIZE - 1);
            const int dy0 = std::clamp((int)dv, 0, EnvironmentIBL::DFG_SIZE - 1);
            const int dy1 = std::min(dy0 + 1, EnvironmentIBL::DFG_SIZE - 1);
            dfg_ty = dv - (float)dy0;
            dfg_oty = 1.0f - dfg_ty;
            const auto& dlut = EnvironmentIBL::dfg_lut();
            dfg_r0 = dlut.data + (size_t)dy0 * (size_t)EnvironmentIBL::DFG_SIZE * 2;
            dfg_r1 = dlut.data + (size_t)dy1 * (size_t)EnvironmentIBL::DFG_SIZE * 2;
            dfg_r0_u32 = reinterpret_cast<const int32_t*>(dlut.data_u32 + (size_t)dy0 * (size_t)EnvironmentIBL::DFG_SIZE);
            dfg_r1_u32 = reinterpret_cast<const int32_t*>(dlut.data_u32 + (size_t)dy1 * (size_t)EnvironmentIBL::DFG_SIZE);
        }
        const Texture* at = (tex && !tex->empty()) ? tex : nullptr;
        do_mip = (at && at->mipmap_enabled && has_uv);
        do_alpha = (at && at->has_alpha && has_uv);
        alpha_cut = at ? at->alpha_cutoff : 0.5f;
        has_atlas_tiles = (at && at->atlas_tile_w > 0 && at->atlas_tile_h > 0 && at->width > 0 && at->height > 0);
        tile_u_scale = has_atlas_tiles ? ((float)at->atlas_tile_w / (float)at->width) : 1.0f;
        tile_v_scale = has_atlas_tiles ? ((float)at->atlas_tile_h / (float)at->height) : 1.0f;
        tex_tile_w_f = has_atlas_tiles ? (float)at->atlas_tile_w : (at ? (float)at->width : 0.0f);
        tex_tile_h_f = has_atlas_tiles ? (float)at->atlas_tile_h : (at ? (float)at->height : 0.0f);
        tex_full_w_f = at ? (float)at->width : 0.0f;
        tex_full_h_f = at ? (float)at->height : 0.0f;
        albedo_avx2_fast = (at != nullptr && at->lin_fast_avx2 && at->valid_linear_cache() && at->bilinear &&
                            at->atlas_tile_w == at->lin_cached_tw && at->atlas_tile_h == at->lin_cached_th);
    }
};

struct ScreenTriangleSoA {
    // Compact cold per-triangle payload (120 bytes = 2 cache lines; replaces 27 scattered vectors!)
    struct TriData {
        int32_t x0, y0, x1, y1, x2, y2;
        float v0x, v0y, v0z, iz0;
        float v1x, v1y, v1z, iz1;
        float v2x, v2y, v2z, iz2;
        float nx, ny, nz;
        float u0, v0, u1, v1, u2, v2;
        int32_t smooth_idx;
        int32_t tan_idx;
        int16_t tile_id;
        uint8_t ao_opacity = 255;
    };
    struct SmoothNormals {
        float n0x, n0y, n0z, n1x, n1y, n1z, n2x, n2y, n2z;
    };
    struct TriTangents {
        float t0x, t0y, t0z, t0w, t1x, t1y, t1z, t1w, t2x, t2y, t2z, t2w;
    };

    std::vector<TriBatch> batches;
    // Hot Early-Z culling stream (4 bytes/tri -> 16 tris per cache line)
    std::vector<float> max_inv_z;
    // Compact batch id (4 bytes/tri)
    std::vector<uint32_t> batch_id;
    // Packed per-triangle geometry data (only fetched after Early-Z passes!)
    std::vector<TriData> data;
    // Optional side streams for smooth vertex normals & tangents (0 bytes when flat / no normal map)
    std::vector<SmoothNormals> smooth_normals;
    std::vector<TriTangents> tri_tangents;
    std::vector<MotionTriangle> motion;

    void clear() {
        batches.clear();
        max_inv_z.clear();
        batch_id.clear();
        data.clear();
        smooth_normals.clear();
        tri_tangents.clear();
        motion.clear();
    }
    inline size_t size() const { return max_inv_z.size(); }

    [[nodiscard]] ScreenTriangle unpack(size_t idx) const {
        const TriBatch& batch = batches[batch_id[idx]];
        const TriData& td = data[idx];
        const bool do_smooth = batch.smooth && td.smooth_idx >= 0;
        ScreenTriangle tri;
        tri.p0 = Vec2(td.x0, td.y0);
        tri.p1 = Vec2(td.x1, td.y1);
        tri.p2 = Vec2(td.x2, td.y2);
        tri.v0 = Vec4(td.v0x, td.v0y, td.v0z, td.iz0);
        tri.v1 = Vec4(td.v1x, td.v1y, td.v1z, td.iz1);
        tri.v2 = Vec4(td.v2x, td.v2y, td.v2z, td.iz2);
        tri.normal = Vec4(td.nx, td.ny, td.nz, 0.0f);
        tri.ambient_col = batch.ambient_col;
        tri.linear_lighting = batch.linear_lighting;
        tri.mat = batch.mat;
        tri.light_offset = batch.light_offset;
        tri.light_count = batch.light_count;
        tri.max_inv_z = max_inv_z[idx];
        tri.smooth = do_smooth;
        if (do_smooth) {
            const auto& sn = smooth_normals[(size_t)td.smooth_idx];
            tri.n0 = Vec4(sn.n0x, sn.n0y, sn.n0z, 0.0f);
            tri.n1 = Vec4(sn.n1x, sn.n1y, sn.n1z, 0.0f);
            tri.n2 = Vec4(sn.n2x, sn.n2y, sn.n2z, 0.0f);
        }
        tri.uv0 = { td.u0, td.v0 };
        tri.uv1 = { td.u1, td.v1 };
        tri.uv2 = { td.u2, td.v2 };
        tri.tex = batch.tex;
        tri.base_color_srgb = batch.base_color_srgb;
        tri.has_uv = batch.has_uv;
        tri.tile_id = td.tile_id;
        tri.normal_tex = batch.normal_tex;
        tri.mr_tex = batch.mr_tex;
        tri.ao_tex = batch.ao_tex;
        tri.emissive_tex = batch.emissive_tex;
        if (td.tan_idx >= 0) {
            const auto& t = tri_tangents[(size_t)td.tan_idx];
            tri.t0 = { t.t0x, t.t0y, t.t0z, t.t0w };
            tri.t1 = { t.t1x, t.t1y, t.t1z, t.t1w };
            tri.t2 = { t.t2x, t.t2y, t.t2z, t.t2w };
        }
        return tri;
    }
};

class Line {
  public:
    static void draw(Screen&, const Vec2& a, const Vec2& b, const Vec3& color);

  protected:
    static void fast_draw(Screen&,
                          const Vec2& a,
                          const Vec2& b,
                          const Material&,
                          const LightPrecomp* lights,
                          int light_count,
                          const Vec2* verts,
                          const Vec4* v,
                          const Vec4& normal,
                          const Vec3& ambient_col,
                          const Tile* scissor = nullptr);
};

class Triangle : public Line {
  public:
    static void scan_draw(Screen&,
                          const Vec2& a,
                          const Vec2& b,
                          const Vec2& c,
                          const Vec3& color,
                          const Material&,
                          const std::vector<Light>&,
                          const Vec4* v,
                          const Vec4& dir,
                          const Tile* scissor = nullptr);
    static void scan_draw_binned(Screen&,
                                 const ScreenTriangle& tri,
                                 const LightPrecomp* all_lights,
                                 const Tile* scissor,
                                 const RenderEffects* fx = nullptr);
    static void scan_draw_binned_soa(Screen&,
                                     const ScreenTriangleSoA& soa,
                                     int tri_idx,
                                     const LightPrecomp* all_lights,
                                     const Tile* scissor,
                                     const RenderEffects* fx = nullptr);
    static void scan_draw(Screen&, const Vec2& a, const Vec2& b, const Vec2& c, const Vec3& color);
};

// ============================================================
//  Transform
// ============================================================
class Transform {
  public:
    static void translate(Mesh&, const Vec4&);
    static void translate(Vec4&, const Vec4&);
    static void rotate(Mesh&, const Vec4& center, Vec4 axis, float angle);
    static void rotate(Mesh&, Vec4 axis, float angle);
    static void rotate(Vec4& dir, Vec4 axis, float angle);
    static void rotate(Vec3& point, Vec4 axis, float angle);
    static void scale(Mesh& mesh, float s);
};

// ============================================================
//  Layer2D
// ============================================================
class Layer2D {
  public:
    Layer2D(int width, int height, int z_order = 0);
    int width() const { return m_width; }
    int height() const { return m_height; }
    int z() const { return m_z; }
    void set_z(int z) { m_z = z; }
    void set_visible(bool v) { m_visible = v; }
    bool visible() const { return m_visible; }
    void clear(Vec3 bg = Vec3(0, 0, 0));
    // Stroke size (in layer pixels) used by draw_border, draw_line, and Button borders.
    void set_stroke(int sx, int sy);
    void set_stroke_for(TerminalProtocol proto, int base = 1);
    int stroke_x() const { return m_stroke_x; }
    int stroke_y() const { return m_stroke_y; }
    // Pixel coordinates: space paints bg; a character anchors a 3x5 bitmap at (x,y).
    void set_cell(int x, int y, char ch, Vec3 fg = Vec3(255, 255, 255), Vec3 bg = Vec3(0, 0, 0));
    void fill_rect(float nx, float ny, float nw, float nh, Vec3 bg);
    void draw_border(float nx, float ny, float nw, float nh, Vec3 color = Vec3(200, 200, 200));
    void draw_text(float nx,
                   float ny,
                   const std::string& text,
                   Vec3 fg = Vec3(255, 255, 255),
                   Vec3 bg = Vec3(0, 0, 0),
                   float scale = 1.0f);
    void draw_line(float nx0, float ny0, float nx1, float ny1, Vec3 color = Vec3(200, 200, 200));
    const Cell& cell(int x, int y) const { return m_cells[(size_t)x + (size_t)y * m_width]; }
    Cell& cell(int x, int y) { return m_cells[(size_t)x + (size_t)y * m_width]; }
    void composite_to(std::vector<Color>& target, int tw, int th) const;
    void composite_overlay(Screen& target) const;

  private:
    friend class Button;
    friend class Label;
    void text_pixels(int x, int y, const std::string& text, Vec3 fg, const Vec3* bg, int size, int right, int bottom);
    int m_width, m_height, m_z;
    int m_stroke_x = 1, m_stroke_y = 1;
    bool m_visible = true;
    std::vector<Cell> m_cells;
};

// ============================================================
//  TUI Widgets
// ============================================================
class Widget {
  public:
    Widget(float nx, float ny, float nw, float nh)
      : m_nx(nx)
      , m_ny(ny)
      , m_nw(nw)
      , m_nh(nh) {}
    virtual ~Widget() = default;
    virtual void draw(Layer2D&) = 0;
    virtual bool handle_click(float /*nmx*/, float /*nmy*/) { return false; }
    void set_pos(float nx, float ny) {
        m_nx = nx;
        m_ny = ny;
    }
    void set_size(float nw, float nh) {
        m_nw = nw;
        m_nh = nh;
        m_explicit_size = true;
    }

  protected:
    float m_nx, m_ny, m_nw, m_nh;
    bool m_explicit_size = false;
};

class Label : public Widget {
  public:
    Label(float nx, float ny, const std::string& text, Vec3 fg = Vec3(200, 200, 200), float font_scale = 0.03f);
    void draw(Layer2D&) override;
    void set_text(const std::string& t) { m_text = t; }

  private:
    std::string m_text;
    Vec3 m_fg;
    float m_scale;
};

class Button : public Widget {
  public:
    Button(float nx,
           float ny,
           const std::string& text,
           std::function<void()> cb,
           Vec3 bg = Vec3(60, 60, 60),
           Vec3 fg = Vec3(220, 220, 220),
           float font_scale = 0.03f);
    void draw(Layer2D&) override;
    bool handle_click(float nmx, float nmy) override;

  private:
    std::string m_text;
    std::function<void()> m_cb;
    Vec3 m_bg, m_fg;
    float m_scale;
    int m_layer_w = 0, m_layer_h = 0, m_button_w = 0, m_button_h = 0;
};

class TUI {
  public:
    void add(std::unique_ptr<Widget> w) { m_widgets.push_back(std::move(w)); }
    void draw(Layer2D& l) {
        for (auto& w : m_widgets)
            w->draw(l);
    }
    bool handle_click(float nmx, float nmy) {
        for (auto& w : m_widgets)
            if (w->handle_click(nmx, nmy))
                return true;
        return false;
    }

  private:
    std::vector<std::unique_ptr<Widget>> m_widgets;
};

