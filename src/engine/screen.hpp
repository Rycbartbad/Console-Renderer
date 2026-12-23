// ============================================================
//  Tile partition helper
// ============================================================
inline std::vector<Tile>
partition_tiles(int width, int height, int num_tiles) {
    if (width <= 0 || height <= 0) return {};
    if (num_tiles <= 1)
        return { { 0, width, 0, height } };
    float aspect = (float)width / (float)height;
    int cols = (int)ceil(sqrt((float)num_tiles * aspect)), rows = (num_tiles + cols - 1) / cols;
    int tw = (width + cols - 1) / cols, th = (height + rows - 1) / rows;
    std::vector<Tile> tiles;
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols; c++) {
            int x0 = c * tw, y0 = r * th, x1 = std::min(x0 + tw, width), y1 = std::min(y0 + th, height);
            if (x1 > x0 && y1 > y0)
                tiles.emplace_back(Tile{ x0, x1, y0, y1 });
        }
    return tiles;
}

// ============================================================
//  Screen & TileScreen
// ============================================================
// Backward projection for a moving triangle. Previous-view positions are
// interpolated with the current frame’s perspective weights, even on clipped edges.
struct MotionTriangle {
    Vec4 a, b, c;
    int x0, y0, x1, y1, x2, y2;
    Vec4 previous_at(int x, int y) const {
        const int px = x * 16 + 8, py = y * 16 + 8;
        auto edge = [&](int ax, int ay, int bx, int by) {
            return (float)((int64_t)(ax - px) * (by - py) - (int64_t)(ay - py) * (bx - px));
        };
        const Vec4 q = a * edge(x1,y1,x2,y2) + b * edge(x2,y2,x0,y0) + c * edge(x0,y0,x1,y1);
        return q.w != 0 ? q / q.w : Vec4{};
    }
};

enum class TerminalProtocol {
    Ansi = 0,     // Default: Unicode quarter-blocks (2x2 per cell) + 24-bit ANSI
    AnsiHalf = 1, // Unicode half-blocks (1x2 per cell, '▀') + 24-bit ANSI
    AnsiFull = 2, // Full-block spaces (1x1 per cell) + 24-bit ANSI background
    Kitty = 3,    // Kitty Graphics Protocol (24-bit RGB Base64)
    Sixel = 4,    // DEC Sixel graphics (adaptive 256-color palette + RLE)
};

class Screen {
  public:
    Screen();
    virtual ~Screen() = default;
    static void init();
    void update();
    virtual void set_pixel(const int& x, const int& y, const Vec3& color, const float& z);
    [[nodiscard]] virtual bool depth_test(int x, int y, float z) const;
    void clear();
    void draw();
    // Append scattered exact corrections to the most recent ANSI draw, within a byte limit.
    size_t refine_ansi(size_t max_bytes);
    void draw_ansi_half();
    void draw_ansi_full();
    void draw_kitty();
    void draw_sixel();
    bool apply_terminal_scroll(int d_cols, int d_rows, std::string& out_prefix);
    struct MotionFlowStats {
        float med_dx_px = 0.0f;
        float med_dy_px = 0.0f;
        float mean_speed_cells = 0.0f;
        float consensus = 0.0f; // fraction of samples within +/- 1.5 cells of median
    };
    MotionFlowStats estimate_motion_flow(const Mat4& view_xform,
                                         float src_fx, float src_fy,
                                         float dst_fx, float dst_fy,
                                         int dst_w, int dst_h,
                                         int cell_w, int cell_h) const;
    [[nodiscard]] size_t draw_band_max_bytes(int y_start, int y_end) const {
        const int cols = width / 2;
        if (y_start < 0 || y_end > height / 2 || y_start >= y_end || cols <= 0) return 0;
        return (size_t)(y_end - y_start) * ((size_t)cols * 54u + 24u) + 16u;
    }
    size_t draw_band_raw(int y_start, int y_end, bool full, char* base_ptr);
    void draw_band(int y_start, int y_end, bool full, std::string& out);
    static void calculate_fps(double frame_time_ms);
    static int get_fps() { return fps; }
    static const std::string& get_fps_display() { return fps_display; }
    void show() const;
    static Color resolve_ssaa(Color a, Color b, Color c, Color d);
    void apply_ssaa();
    void apply_fxaa();
    void apply_fxaa_band(int y_start, int y_end);
    void apply_taa();
    void reset_taa() { taa_history.clear(); taa_depth.clear(); velocity.clear(); motion_hits.clear(); taa_frame_count = 0; }
    [[nodiscard]] int get_taa_frame_count() const { return taa_frame_count; }
    static Vec2f halton_jitter(int index);
    static Vec2 halton_sequence(int index);
    std::string output_buf;
    std::vector<Color> buffer;         // 3D Scene framebuffer (0x00RRGGBB)
    std::vector<Color> overlay_buffer; // Independent UI/Overlay plane (0 = transparent, 0xFF000000|rgb = opaque)
    std::vector<uint8_t> overlay_row_active; // Per-console-row activity flag (width/2 x height/2 grid)
    bool has_overlay = false;
    void clear_overlay();
    void set_overlay_pixel(int x, int y, Color rgb);
    void flatten_overlay_to_buffer();
    std::vector<float> z_buffer;
    // Optional per-tile visibility attachment. Write only lanes that actually
    // committed depth, so transparent texels cannot steal motion from behind.
  private:
    template<bool Half> void draw_ansi_blocks();
    std::vector<const MotionTriangle*> motion_hits;
    const MotionTriangle* current_motion = nullptr;
  public:
    void commit_motion(const float* z, unsigned mask = 1) {
        if (motion_hits.empty()) return;
        const size_t offset = (size_t)(z - z_buffer.data());
        for (; mask; mask &= mask - 1)
            motion_hits[offset + std::countr_zero(mask)] = current_motion;
    }
    // Unjittered motion in pixels: current sample minus previous sample.
    const std::vector<Vec2f>& motion_vectors() const { return velocity; }
    std::vector<Color> prev_buffer;
    int width = 0, height = 0;
    int color_diff_threshold = 0;
    int ansi_tolerance = 0; // Max per-channel deviation from a computed foreground/background color.
    int adaptive_tol_boost = 0; // Transient adaptive encoder tolerance (does not force \x1b[2J clear).
    int adaptive_encode_level = 0; // 0 = quarter (2x2), 1 = half-block (1x2), 2 = full-block (1x1) without changing resolution
    TerminalProtocol protocol = TerminalProtocol::Ansi;
    bool SSAA = false, show_fps = false;

  private:
    static int fps;
    static double fps_min, fps_max;
    static std::string fps_display;
    friend class Renderer;
    struct EncodedCell {
        Color fg = 0xFFFFFFFFu;
        Color bg = 0xFFFFFFFFu;
        uint8_t mask = 255;
        bool operator==(const EncodedCell&) const = default;
    };
    static EncodedCell exact_quad(Color c0, Color c1, Color c2, Color c3);
    uint32_t refine_cursor = 0;
    bool prepare_draw(bool* out_clear = nullptr);
    std::vector<char> draw_scratch;
    std::vector<EncodedCell> prev_cells;
    std::vector<Color> prev_overlay_buffer;
    std::vector<uint8_t> prev_overlay_row_active;
    bool prev_has_overlay = false;
    int prev_width = 0, taa_width = 0, prev_tolerance = 0, prev_encode_level = 0;
    TerminalProtocol prev_protocol = TerminalProtocol::Ansi;
    std::vector<Color> taa_history, aa_scratch;
    std::vector<float> taa_depth;
    std::vector<Vec2f> velocity;
    template<class RunRows>
    void resolve_taa(const Mat4* current_to_previous, float fx, float fy, Vec2f jitter, Vec2f previous_jitter, RunRows run, bool skip_history_blend = false);
    int taa_frame_count = 0;
};

class TileScreen : public Screen {
  public:
    int tile_x, tile_y, tile_w, tile_h;
    TileScreen(int gw, int gh, int tx, int ty, int tw, int th)
      : tile_x(tx)
      , tile_y(ty)
      , tile_w(tw)
      , tile_h(th) {
        width = gw;
        height = gh;
        buffer.assign(tw * th, 0);
        z_buffer.assign(tw * th, 0.0f);
    }
    void set_pixel(const int& x, const int& y, const Vec3& color, const float& z) override {
        if (x < tile_x || x >= tile_x + tile_w || y < tile_y || y >= tile_y + tile_h)
            return;
        const float iz = (z > 1e-6f) ? (1.0f / z) : 1e6f;
        size_t i = (size_t)(x - tile_x) + (size_t)(y - tile_y) * (size_t)tile_w;
        if (iz <= z_buffer[i])
            return;
        z_buffer[i] = iz;
        buffer[i] = pack_color(color);
    }
    [[nodiscard]] bool depth_test(int x, int y, float z) const override {
        if (x < tile_x || x >= tile_x + tile_w || y < tile_y || y >= tile_y + tile_h)
            return false;
        const float iz = (z > 1e-6f) ? (1.0f / z) : 1e6f;
        size_t i = (size_t)(x - tile_x) + (size_t)(y - tile_y) * (size_t)tile_w;
        return iz > z_buffer[i];
    }
    bool resize_if_needed(int gw, int gh, int tx, int ty, int tw, int th, Color clear_col = 0) {
        const size_t sz = (size_t)tw * (size_t)th;
        const bool same = (sz == buffer.size() && tile_w == tw && tile_h == th);
        tile_x = tx;
        tile_y = ty;
        tile_w = tw;
        tile_h = th;
        width = gw;
        height = gh;
        if (same) {
            std::fill(buffer.begin(), buffer.end(), clear_col);
            std::fill(z_buffer.begin(), z_buffer.end(), 0.0f);
            return true;
        }
        buffer.assign(sz, clear_col);
        z_buffer.assign(sz, 0.0f);
        return false;
    }
};

