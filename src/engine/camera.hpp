// ============================================================
//  Camera
// ============================================================
struct ScreenBounds {
    float mnx = 0, mxx = 0, mny = 0, mxy = 0;
    bool valid = false;
};

struct LightPrecomp;
struct ScreenTriangle;
struct TriBatch;
struct ScreenTriangleSoA;

class Camera {
  public:
    Camera();
    void update_from(const Screen& screen);
    void load(Screen& screen,
              const Mesh& mesh,
              const std::vector<Light>& lights,
              const Tile* clip_tile = nullptr,
              const Vec4* proj_verts = nullptr,
              const ScreenBounds* bounds = nullptr) const;
    void controller();
    void set_jitter(float jx, float jy);
    [[nodiscard]] Vec4 get_dir() const;
    void pre_project_verts(const std::vector<Mesh>& meshes, std::vector<Vec4>& out) const;
    void pre_project_visible(const std::vector<Mesh>& meshes,
                             const std::vector<bool>& visible,
                             const Mat4& vm,
                             int screen_w,
                             int screen_h,
                             std::vector<Vec4>& out_proj,
                             std::vector<size_t>& out_offsets,
                             std::vector<ScreenBounds>& out_bounds) const;
    void bin_visible_triangles(const std::vector<Mesh>& meshes,
                               const std::vector<int>& visible_order,
                               const std::vector<Light>& lights,
                               const std::vector<Vec4>& proj_verts,
                               const std::vector<size_t>& vert_offsets,
                               int eff_w,
                               int eff_h,
                               int tile_cols,
                               int tile_rows,
                               int tile_w_eff,
                               int tile_h_eff,
                               std::vector<ScreenTriangle>& out_tris,
                               std::vector<LightPrecomp>& out_tri_lights,
                               std::vector<std::vector<int>>& out_tile_bins) const;
    void project_and_bin_slice(const std::vector<Mesh>& meshes,
                               const int* mesh_indices,
                               int mesh_count,
                               const Mat4& vm,
                               const std::vector<Light>& lights,
                               int eff_w,
                               int eff_h,
                               int tile_cols,
                               int tile_rows,
                               int tile_w_eff,
                               int tile_h_eff,
                               std::vector<Vec4>& scratch_proj,
                               std::vector<ScreenTriangle>& out_tris,
                               std::vector<LightPrecomp>& out_tri_lights,
                               std::vector<std::vector<int>>& out_tile_bins,
                               bool smooth_shading = false) const;
    void project_and_bin_slice_soa(const std::vector<Mesh>& meshes,
                                   const int* mesh_indices,
                                   int mesh_count,
                                   const Mat4& vm,
                                   const std::vector<Light>& lights,
                                   int eff_w,
                                   int eff_h,
                                   int tile_cols,
                                   int tile_rows,
                                   int tile_w_eff,
                                   int tile_h_eff,
                                   std::vector<float>& proj_x,
                                   std::vector<float>& proj_y,
                                   std::vector<float>& proj_z,
                                   std::vector<float>& proj_w,
                                   std::vector<float>& proj_iw,
                                   std::vector<int>& proj_sx,
                                   std::vector<int>& proj_sy,
                                   std::vector<uint32_t>& proj_clip,
                                   ScreenTriangleSoA& out_soa,
                                   std::vector<LightPrecomp>& out_tri_lights,
                                   std::vector<std::vector<int>>& out_tile_bins,
                                   bool smooth_shading = false) const;
  private:
    friend class Renderer;
    template<class MeshRange>
    void project_mesh_range(const MeshRange& meshes,
                                   const int* mesh_indices,
                                   int mesh_count,
                                   const Mat4& vm,
                                   const std::vector<Light>& lights,
                                   int eff_w,
                                   int eff_h,
                                   int tile_cols,
                                   int tile_rows,
                                   int tile_w_eff,
                                   int tile_h_eff,
                                   std::vector<float>& proj_x,
                                   std::vector<float>& proj_y,
                                   std::vector<float>& proj_z,
                                   std::vector<float>& proj_w,
                                   std::vector<float>& proj_iw,
                                   std::vector<int>& proj_sx,
                                   std::vector<int>& proj_sy,
                                   std::vector<uint32_t>& proj_clip,
                                   ScreenTriangleSoA& out_soa,
                                   std::vector<LightPrecomp>& out_tri_lights,
                                   std::vector<std::vector<int>>& out_tile_bins,
                                   bool smooth_shading, int part, int parts, const Vec4* const* previous = nullptr) const;
  public:
    Vec4 pos;
    float a_x = 0, a_y = 0;
    int p1x = 0, p1y = 0, p2x = 0, p2y = 0;
    Vec4 dir;
    float width = 1, height = 1, n = 1, f = 100;

  private:
    std::chrono::steady_clock::time_point last_control{};
#ifdef _WIN32
    bool reset_mouse = true;
#endif
    float jitter_x = 0, jitter_y = 0;
};

