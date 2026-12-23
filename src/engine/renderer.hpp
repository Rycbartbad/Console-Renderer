// ============================================================
//  Renderer — main engine API
// ============================================================
enum class DebugView {
    Shaded = 0,   // Standard lit PBR + postprocessing
    Depth,        // Linearized inverse-Z depth heatmap
    SSAO,         // Real ambient occlusion visibility buffer
    Motion,       // TAA per-pixel optical flow vectors
    Edges,        // Depth-gradient geometric silhouettes
    ShadowMap,    // Light 0 unwrapped cubemap depth cross
};

class Renderer {
  public:
    enum class Output { Console, Offscreen };
    Renderer();
    explicit Renderer(Output output);
    ~Renderer();
    void launch();
    void shutdown();
    void update();
    void controller();

    void poll_events() { input_state.poll_events(); }
    bool poll_event(Event& ev) { return input_state.poll_event(ev); }
    InputState& input() { return input_state; }
    const InputState& input() const { return input_state; }

    void set_camera_pos(const Vec4& pos);
    void set_aa(AA mode);
    [[nodiscard]] AA get_aa() const { return aa_mode; }
    void set_async_io(bool enabled);
    // Interactive mode: when a frame is queued, skip presentation, not rendering.
    // The default remains lossless for callers that need every submitted frame.
    void set_skip_busy_frames(bool enabled) { skip_busy_frames = enabled; }
    void set_color_threshold(int threshold);
    void set_ansi_tolerance(int tolerance) {
        base_ansi_tolerance = std::clamp(tolerance, 0, 32);
        screen.ansi_tolerance = base_ansi_tolerance;
    }
    void set_terminal_protocol(TerminalProtocol proto) {
        base_protocol = proto;
        screen.protocol = proto;
    }
    [[nodiscard]] TerminalProtocol terminal_protocol() const { return base_protocol; }
    static TerminalProtocol detect_terminal_protocol();
    void set_scroll_compensation(bool enabled) { scroll_compensation_enabled = enabled; }
    [[nodiscard]] bool scroll_compensation() const { return scroll_compensation_enabled; }
    void set_adaptive_ansi(bool enabled) {
        adaptive_ansi_enabled = enabled;
        if (!enabled) {
            screen.adaptive_encode_level = 0;
            screen.adaptive_tol_boost = 0;
            screen.color_diff_threshold = base_color_threshold;
            smooth_motion_cps = 0.0f;
        }
    }
    [[nodiscard]] bool adaptive_ansi() const { return adaptive_ansi_enabled; }
    void set_fog(bool enabled, Vec3 color = Vec3(18, 22, 32), float start = 15.0f, float end = 65.0f);
    void set_shadows(bool enabled, int resolution = 512, float bias = 0.25f);
    void invalidate_shadow_map() { for (auto& e : shadow_caches) e.valid = false; }
    // First N lights cast shadows. Set to one for the previous memory budget.
    void set_shadow_light_limit(size_t count) {
        if (count > (size_t)INT32_MAX / (6 * 128)) throw std::length_error("Too many shadow lights");
        if (shadow_limit != count) screen.reset_taa();
        shadow_limit = count;
    }
    size_t shadow_light_count() const { return shadow_caches.size(); }
    const ShadowMap& get_shadow_map(size_t light = 0) const {
        return light < shadow_caches.size() ? shadow_caches[light].map : shadow_map;
    }
    void invalidate_history() { hiz_clear(); screen.reset_taa(); invalidate_shadow_map(); }
    // Radius is in world units. SSAO affects indirect light only; enabled by default.
    void set_ssao(bool enabled, float radius = 1.5f, float strength = 1.0f, int samples = 12);
    const std::vector<float>& get_ssao() const { return ao_visibility; }
    void set_smooth_shading(bool enabled);
    void set_tone_mapping(bool enabled);
    void set_dithering(bool enabled);
    void set_ibl(bool enabled, float intensity = 1.0f);
    void set_ibl_environment(std::shared_ptr<EnvironmentIBL> env);
    void set_exposure(float exposure);
    void set_debug_view(DebugView view) { debug_view_mode = view; }
    [[nodiscard]] DebugView debug_view() const { return debug_view_mode; }
    void toggle_fps();
    void set_hud_text(std::string text) { hud_text = std::move(text); }
    void add_layer(const Layer2D* layer) {
        if (layer && std::find(overlay_layers.begin(), overlay_layers.end(), layer) == overlay_layers.end())
            overlay_layers.push_back(layer);
    }
    void remove_layer(const Layer2D* layer) {
        overlay_layers.erase(std::remove(overlay_layers.begin(), overlay_layers.end(), layer), overlay_layers.end());
    }
    void clear_layers() { overlay_layers.clear(); }
    void set_target_fps(int fps);
    void set_thread_count(int total_threads);
    int get_thread_count() const { return num_threads + 1; }

    ID add_meshes(const std::vector<Mesh>& meshes);
    void remove_meshes(ID id);
    void clear_meshes();
    std::vector<Mesh*> get_meshes(ID id);
    size_t mesh_count() const { return meshes.size(); }

    ID add_lights(const std::vector<Light>& lights);
    void remove_lights(ID id);
    void clear_lights();
    std::vector<Light*> get_lights(ID id);
    size_t light_count() const { return lights.size(); }

    struct FrameProfile {
        double cull_ms = 0.0;
        double shadow_ms = 0.0;
        double geom_bin_ms = 0.0;
        double raster_ms = 0.0;
        double hiz_ms = 0.0;
        double ssao_ms = 0.0;
        double fxaa_ms = 0.0;
        double draw_band_ms = 0.0;
        size_t ansi_bytes = 0;
        double io_ms = 0.0;
        bool presentation_skipped = false;
        size_t refinement_bytes = 0;
    };
    void set_profiling(bool enabled) { profiling_enabled = enabled; }
    const FrameProfile& get_last_profile() const { return last_profile; }

    void set_resolution(int width, int height);
    void render_frame();

    Screen* get_screen() { return &screen; }
    Camera* get_camera() { return &camera; }

  private:
    Mat4 build_view_matrix() const;
    Mat4 build_inv_view_matrix() const;
    uint64_t compute_scene_hash(bool include_coverage);
    void render_shadow_map();
    void run_shadow_slice(int worker_idx);
    void run_shadow_strip(int strip_idx, std::vector<Vec4>& lverts);
    void run_draw_slice(int worker_idx);
    void run_rows();
    template<class Fn> void parallel_rows(int height, const Fn& fn) {
        if (!running || num_threads == 0 || height < 16) { fn(0, height); return; }
        row_count = height;
        row_chunks = std::min(height, (num_threads + 1) * 4);
        row_chunk_idx.store(0, std::memory_order_relaxed);
        // The phase barrier joins all row readers before fn goes out of scope.
        row_context = &fn;
        row_task = [](const void* ctx, int first, int last) { (*static_cast<const Fn*>(ctx))(first, last); };
        dispatch_phase(WorkerPhase::ROWS, [&] { run_rows(); });
        row_context = nullptr;
    }
    void prepare_frame(const Mat4& vm);
    void composite_frame();
    void wait_io_idle();
    struct alignas(64) WorkerGeom {
        std::vector<float> proj_x, proj_y, proj_z, proj_w, proj_iw;
        std::vector<int> proj_sx, proj_sy;
        std::vector<uint32_t> proj_clip;
        std::vector<Vec4> shadow_lverts;
        ScreenTriangleSoA tris;
        std::vector<LightPrecomp> lights;
        std::vector<std::vector<int>> tile_bins;
    };
    enum class WorkerPhase { GEOM_BIN, RASTERIZE, SHADOW_MAP, DRAW_BANDS, ROWS };
    void render_tile(int tile_id, const Tile& tile, TileScreen& ts);
    void run_geom_slice(int worker_idx);
    void worker_loop(int thread_id);
    void io_loop();
    void record_write(size_t bytes, double ms);
    size_t refinement_budget(size_t normal_bytes);
    void frustum_cull(const Mat4& vm);
    bool hiz_cam_static = false;
    uint64_t hiz_scene_hash = 0;
    void hiz_clear();
    bool hiz_test(float cx, float cy, float cz, float radius) const;
    void composite_layers();
    void apply_debug_view();

    const Output output;
    Camera camera;
    Screen screen;
    InputState input_state;
    // The indirection keeps returned addresses stable when unrelated groups move or grow.
    template<class T>
    class SceneObjects {
        struct Entry {
            uint64_t group;
            std::unique_ptr<T> object;
            bool exposed = false;
            uint64_t geometry_hash = 0, layout_hash = 0;
        };
        std::vector<Entry> entries;
        static bool matches(ID id, size_t index, uint64_t group) {
            return id.group_id ? id.group_id == group :
                id.begin >= 0 && id.end > id.begin && index >= (size_t)id.begin && index < (size_t)id.end;
        }
      public:
        size_t size() const { return entries.size(); }
        bool empty() const { return entries.empty(); }
        const T& operator[](size_t i) const { return *entries[i].object; }
        T& operator[](size_t i) { return *entries[i].object; }
        void clear() { entries.clear(); }
        ID add(const std::vector<T>& objects, uint64_t group) {
            const size_t start = size();
            if (objects.size() > (size_t)std::numeric_limits<int>::max() - start)
                throw std::length_error("Too many scene objects");
            try {
                for (const T& object : objects) {
                    auto value = std::make_unique<T>(object);
                    if constexpr (std::is_same_v<T, Mesh>) value->sync_soa_vertices();
                    entries.push_back({group, std::move(value)});
                }
            } catch (...) {
                entries.resize(start);
                throw;
            }
            return { (int)start, (int)size(), group };
        }
        bool exposed(size_t i) const { return entries[i].exposed; }
        uint64_t& geometry_hash(size_t i) { return entries[i].geometry_hash; }
        uint64_t& layout_hash(size_t i) { return entries[i].layout_hash; }
        uint64_t group(size_t i) const { return entries[i].group; }
        std::vector<T*> get(ID id) {
            std::vector<T*> result;
            for (size_t i = 0; i < size(); ++i)
                if (matches(id, i, entries[i].group)) {
                    entries[i].exposed = true;
                    result.push_back(entries[i].object.get());
                }
            return result;
        }
        void remove(ID id) {
            if (!id.group_id && id.end > (int)size()) return;
            size_t dst = 0;
            for (size_t i = 0; i < size(); ++i) {
                if (matches(id, i, entries[i].group)) continue;
                if (dst != i) entries[dst] = std::move(entries[i]);
                ++dst;
            }
            entries.resize(dst);
        }
    };
    inline static std::atomic<uint64_t> next_group_id{1};
    SceneObjects<Mesh> meshes;
    SceneObjects<Light> lights;
    std::vector<Light> frame_lights;
    std::vector<std::pair<float, int>> visible_depth_order;
    std::vector<int> visible_mesh_order;
    std::vector<int> geom_slice_bounds;
    bool split_single_mesh = false;
    std::vector<WorkerGeom> worker_geoms;
    int active_geom_slices = 1;
    struct ShadowCache {
        ShadowMap map;
        Vec4 pos;
        uint64_t scene = 0;
        bool valid = false;
    };
    size_t shadow_limit = 4;
    std::vector<ShadowCache> shadow_caches;
    std::vector<RenderEffects> shadow_views;
    std::vector<size_t> dirty_lights;
    bool draw_is_full = true;
    int draw_num_chunks = 1, draw_first_row = 0, draw_row_count = 0;
    std::atomic<int> draw_chunk_idx{ 0 };
    alignas(64) std::atomic<int> row_chunk_idx{ 0 };
    int row_chunks = 0, row_count = 0;
    const void* row_context = nullptr;
    void (*row_task)(const void*, int, int) = nullptr;
    struct alignas(64) RawBandBuf {
        std::unique_ptr<char[]> data;
        size_t cap = 0;
        size_t len = 0;
        void ensure(size_t n) {
            if (n > cap) {
                data.reset(new char[n]);
                cap = n;
            }
        }
    };
    std::vector<RawBandBuf> draw_band_bufs;
    int shadow_num_strips = 1;
    std::atomic<int> shadow_strip_idx{ 0 };
    int requested_threads = 0;
    Mat4 frame_vm, taa_prev_view;
    Vec2f taa_jitter{}, taa_prev_jitter{};
    RenderEffects frame_fx;
    const RenderEffects* frame_fx_ptr = nullptr;
    int frame_eff_w = 0, frame_eff_h = 0, frame_scale = 1;
    int tile_cols = 0, tile_rows = 0, tile_w = 1, tile_h = 1;
    std::vector<float> hiz_buffer;
    int hiz_w = 0, hiz_h = 0;
    int prev_width = 0, prev_height = 0;
    float prev_near = 0, prev_far = 0, prev_aspect = 0;
    std::vector<Light> prev_lights;
    struct MotionHistory {
        std::vector<Vec4> positions;
        uint64_t hash = 0;
    };
    std::vector<MotionHistory> prev_meshes;
    std::vector<const Vec4*> moving_positions;
    uint64_t previous_layout = 0;
    bool track_motion = false;
    bool taa_relit = false;
    int taa_static_frames = 0;
    std::vector<Vec2f> motion_vis_buf;
    std::chrono::steady_clock::time_point motion_vis_time{};
    Vec4 prev_cam_pos{ 1e9f, 1e9f, 1e9f, 1 };
    float prev_cam_ax = 1e9f, prev_cam_ay = 1e9f;
    bool scroll_compensation_enabled = false;
    bool adaptive_ansi_enabled = false;
    int base_ansi_tolerance = 0;
    int base_color_threshold = 0;
    TerminalProtocol base_protocol = TerminalProtocol::Ansi;
    bool pres_cam_valid = false;
    Mat4 pres_view;
    bool adapt_cam_valid = false;
    Mat4 adapt_inv_view;
    float adapt_fx = 0.0f, adapt_fy = 0.0f;
    float smooth_motion_cps = 0.0f;
    std::chrono::steady_clock::time_point adapt_last_time{};
    TileScreen main_ts{ 0, 0, 0, 0, 0, 0 };
    std::vector<std::thread> workers;
    std::mutex mtx;
    std::condition_variable cv;
    alignas(64) std::atomic<uint64_t> phase_epoch{ 0 };
    alignas(64) std::atomic<int> phase_done{ 0 };
    std::atomic<int> phase_kind{ 0 };
    std::atomic<int> sleeping_workers{ 0 };
    std::atomic<bool> running{ false };

    template<typename Fn>
    void dispatch_phase(WorkerPhase ph, Fn&& main_work) {
        phase_kind.store((int)ph, std::memory_order_relaxed);
        phase_done.store(0, std::memory_order_relaxed);
        phase_epoch.fetch_add(1, std::memory_order_seq_cst);
        if (sleeping_workers.load(std::memory_order_seq_cst) > 0) {
            std::lock_guard<std::mutex> lock(mtx);
            cv.notify_all();
        }
        main_work();
        int spin = 0;
        while (phase_done.load(std::memory_order_acquire) < num_threads) {
            if (++spin < 4096)
                cpu_pause();
            else
                std::this_thread::yield();
        }
    }
    int num_threads{ 0 };
    std::thread io_thread;
    std::mutex io_mtx;
    std::condition_variable io_cv;
    std::condition_variable io_done_cv;
    std::string io_pending_buf, io_active_buf;
    bool io_has_pending{ false };
    bool io_writing{ false };
    bool io_running{ false };
    bool async_io_enabled{ true };
    bool skip_busy_frames{ false };
    std::atomic<double> io_last_write_ms{ 0.0 };
    double io_bytes_per_ms = 1024.0;
    std::chrono::steady_clock::time_point refine_after{};
    std::atomic<bool> io_had_recent_write{ false };
    std::vector<Tile> tiles;
    int cached_tile_w = 0, cached_tile_h = 0;
    std::vector<std::pair<size_t, int>> tile_queue;
    alignas(64) std::atomic<int> tile_index{ 0 };
    AA aa_mode{ AA::NOAA };
    FogConfig fog_cfg;
    ShadowMap shadow_map;
    bool ssao_enabled = true;
    float ao_radius = 1.5f, ao_strength = 1.0f;
    int ao_samples = 12;
    std::vector<float> ao_depth, ao_raw, ao_visibility, ao_opacity;
    void build_ssao();
    void ao_depth_tile(int index);
    bool smooth_shading_enabled{ true };
    bool tone_mapping_enabled{ true };
    bool dithering_enabled{ true };
    bool ibl_enabled = true;
    float ibl_intensity = 1.0f;
    float hdr_exposure = 1.0f;
    std::shared_ptr<EnvironmentIBL> ibl_env = nullptr;
    std::string hud_text;
    std::vector<const Layer2D*> overlay_layers;
    DebugView debug_view_mode{ DebugView::Shaded };
    bool profiling_enabled = false;
    FrameProfile last_profile{};
    int m_target_fps = 0;
    std::chrono::steady_clock::time_point m_last_frame;
};

