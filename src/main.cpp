// ── Multi-Model Showcase & Benchmark Scene ──────────────────────────────
// Uses Morgan McGuire's Computer Graphics Archive models under assets/mcguire/
// (with procedural fallback if assets are absent). Automatically cycles through
// scenes on a timer while supporting interactive camera and manual switching.

#define RENDER_ENGINE_IMPLEMENTATION
#include "render_engine.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

struct AtlasRepackSpec {
    int src_size;
    int stride;
    int pad;
    int src_tile;
    int dst_tile;
    int grid_cols;
    int grid_rows;
};

struct RailKeyframe {
    Vec4 pos;
    Vec4 target;
    float seg_sec; // Slow segments in closeups boost texture readability & ANSI CellCache hits
};

enum class RailKind {
    Orbit,
    SponzaAtrium,
    VokseliaSpline,
    LostEmpireSpline,
};

struct SceneSpec {
    const char* name;
    const char* obj_path;
    float target_extent;
    float cam_radius;
    float cam_height;
    float look_y;
    float cam_focal_n;     // camera focal length n (higher = narrower/natural FOV, 1.0 ≈ 53° vert)
    float showcase_sec;    // per-scene auto-switch duration (overridden only if --interval is passed)
    float ibl_intensity;
    float exposure;
    float pbr_metallic;
    float pbr_roughness;
    RailKind rail_kind;
    bool flatten_tex_tint;
    bool enable_shadows;
    Vec3 fallback_color;
    Vec3 fog_color;
    float fog_start;
    float fog_end;
    AtlasRepackSpec atlas;
};

static const SceneSpec kScenes[] = {
    // 1. Teapot: ceramic sculpture on pedestal
    { "TEAPOT",         "assets/mcguire/teapot/teapot.obj",
      14.0f, 14.5f, 7.0f, 3.2f, 1.00f,  7.0f, 0.60f, 0.95f, 0.05f, 0.28f,
      RailKind::Orbit, false, true,  Vec3(230, 215, 200), Vec3(24, 28, 36), 45.0f, 120.0f,
      {} },
    // 2. Stanford Bunny: studio statue
    { "BUNNY",          "assets/mcguire/bunny/bunny.obj",
      11.0f, 17.5f, 8.2f, 5.2f, 1.00f,  7.0f, 0.60f, 0.95f, 0.12f, 0.40f,
      RailKind::Orbit, false, true,  Vec3(215, 185, 155), Vec3(24, 28, 36), 45.0f, 120.0f,
      {} },
    // 3. Stanford Dragon: jade statue
    { "DRAGON",         "assets/mcguire/dragon/dragon.obj",
      14.0f, 17.0f, 8.4f, 4.6f, 1.00f,  8.0f, 0.60f, 0.95f, 0.08f, 0.32f,
      RailKind::Orbit, false, false, Vec3(135, 205, 160), Vec3(24, 28, 36), 45.0f, 120.0f,
      {} },
    // 4. Vokselia Spawn: vista + ultra-close harbor/canal/cottage flythrough
    { "VOKSELIA SPAWN", "assets/mcguire/vokselia_spawn/vokselia_spawn.obj",
      52.0f, 20.0f, 9.0f, 3.2f, 0.90f, 22.0f, 0.65f, 0.90f, 0.00f, 0.88f,
      RailKind::VokseliaSpline, true,  false, Vec3(255, 255, 255), Vec3(135, 185, 235), 42.0f, 115.0f,
      { 2048, 72, 4, 64, 64, 32, 32 } },
    // 5. Lost Empire: vista + close courtyard/temple/canyon flythrough
    { "LOST EMPIRE",    "assets/mcguire/lost-empire/lost_empire.obj",
      64.0f, 18.0f, 14.0f, 9.5f, 0.90f, 22.0f, 0.65f, 0.90f, 0.00f, 0.88f,
      RailKind::LostEmpireSpline, false, false, Vec3(255, 255, 255), Vec3(135, 185, 235), 48.0f, 130.0f,
      { 8192, 258, 1, 256, 64, 32, 16 } },
    // 6. Crytek Sponza: grand atrium flythrough
    { "CRYTEK SPONZA",  "assets/mcguire/sponza/sponza.obj",
      48.0f, 12.0f, 4.8f, 6.2f, 0.80f, 14.0f, 0.50f, 0.92f, 0.00f, 0.80f,
      RailKind::SponzaAtrium, false, false, Vec3(235, 225, 210), Vec3(24, 28, 38), 28.0f, 76.0f,
      {} },
};

static void aim_camera(Camera& cam, const Vec4& pos, const Vec4& target) {
    cam.pos = pos;
    float dx = target.x - pos.x;
    float dy = target.y - pos.y;
    float dz = target.z - pos.z;
    float len = sqrtf(dx * dx + dy * dy + dz * dz);
    if (len > 1e-5f) {
        dx /= len; dy /= len; dz /= len;
        cam.a_y = -asinf(std::clamp(dy, -0.99f, 0.99f));
        cam.a_x = atan2f(dx, dz);
    }
}

static size_t normalize_meshes(std::vector<Mesh>& meshes, const SceneSpec& spec) {
    Vec4 bmin(1e9f, 1e9f, 1e9f, 1.0f), bmax(-1e9f, -1e9f, -1e9f, 1.0f);
    size_t total_tris = 0;
    for (const auto& m : meshes) {
        total_tris += m.indices.size() / 3;
        for (const auto& v : m.vertices) {
            bmin.x = std::min(bmin.x, v.x); bmin.y = std::min(bmin.y, v.y); bmin.z = std::min(bmin.z, v.z);
            bmax.x = std::max(bmax.x, v.x); bmax.y = std::max(bmax.y, v.y); bmax.z = std::max(bmax.z, v.z);
        }
    }
    if (total_tris == 0) return 0;

    const float cx = 0.5f * (bmin.x + bmax.x);
    const float cz = 0.5f * (bmin.z + bmax.z);
    const float min_y = bmin.y;
    const float max_span = std::max({ bmax.x - bmin.x, bmax.y - bmin.y, bmax.z - bmin.z, 1e-4f });
    const float scale = spec.target_extent / max_span;

    for (auto& m : meshes) {
        if (m.normals.size() != m.vertices.size()) m.compute_smooth_normals();
        for (auto& v : m.vertices) {
            v.x = (v.x - cx) * scale;
            v.y = (v.y - min_y) * scale;
            v.z = (v.z - cz) * scale;
            v.w = 1.0f;
        }
        if (spec.flatten_tex_tint && m.texture) {
            std::fill(m.colors.begin(), m.colors.end(), Vec3(255, 255, 255));
        }
        // Convert all loaded materials to calibrated PBR so exposure & IBL are physically consistent
        const float em_r = m.material.emissive_r;
        const float em_g = m.material.emissive_g;
        const float em_b = m.material.emissive_b;
        const float em_s = m.material.emissive_strength;
        m.material = Material::PBR(spec.pbr_metallic, spec.pbr_roughness, 1.0f);
        m.material.emissive_r = em_r;
        m.material.emissive_g = em_g;
        m.material.emissive_b = em_b;
        m.material.emissive_strength = em_s;

        m.center = Vec4(0, 0, 0, 0);
        for (const auto& v : m.vertices) m.center = m.center + v;
        if (!m.vertices.empty()) m.center = m.center * (1.0f / (float)m.vertices.size());
        m.center.w = 1.0f;
        float r = 0.0f;
        for (const auto& v : m.vertices) {
            float dx = v.x - m.center.x, dy = v.y - m.center.y, dz = v.z - m.center.z;
            r = std::max(r, sqrtf(dx * dx + dy * dy + dz * dz));
        }
        m.bounding_radius = r;
        m.sync_soa_vertices();
    }
    return total_tris;
}

// Repack Mineways-style guttered voxel atlases into a power-of-two tile grid so
// Texture::generate_mipmaps() and tile-clamped bilinear sampling stay bleed-free.
static void repack_padded_atlases(std::vector<Mesh>& meshes, const AtlasRepackSpec& spec) {
    if (spec.src_size <= 0 || spec.stride <= 0 || spec.src_tile <= 0 || spec.dst_tile <= 0) return;

    std::unordered_map<const Texture*, std::shared_ptr<Texture>> cache;
    const int out_w = spec.grid_cols * spec.dst_tile;
    const int out_h = spec.grid_rows * spec.dst_tile;
    const int block = std::max(1, spec.src_tile / spec.dst_tile);

    auto convert_tex = [&](const std::shared_ptr<Texture>& src) -> std::shared_ptr<Texture> {
        if (!src || src->empty() || src->width != spec.src_size || src->height != spec.src_size) return src;
        auto it = cache.find(src.get());
        if (it != cache.end()) return it->second;

        auto dst = std::make_shared<Texture>();
        dst->width = out_w;
        dst->height = out_h;
        dst->bilinear = src->bilinear;
        dst->repeat = false;
        dst->mag_nearest = src->mag_nearest;
        dst->alpha_nearest = src->alpha_nearest;
        dst->is_linear_data = src->is_linear_data;
        dst->atlas_tile_w = spec.dst_tile;
        dst->atlas_tile_h = spec.dst_tile;
        dst->pixels.assign((size_t)out_w * (size_t)out_h, 0);

        const bool use_a = src->has_alpha && src->alpha.size() == (size_t)src->width * (size_t)src->height;
        dst->has_alpha = use_a;
        if (use_a) dst->alpha.assign((size_t)out_w * (size_t)out_h, 255);

        const float inv_area = 1.0f / (float)(block * block);
        for (int r = 0; r < spec.grid_rows; ++r) {
            const int sy0 = r * spec.stride + spec.pad;
            if (sy0 + spec.src_tile > src->height) continue;
            for (int c = 0; c < spec.grid_cols; ++c) {
                const int sx0 = c * spec.stride + spec.pad;
                if (sx0 + spec.src_tile > src->width) continue;
                for (int dy = 0; dy < spec.dst_tile; ++dy) {
                    const int dst_row = r * spec.dst_tile + dy;
                    for (int dx = 0; dx < spec.dst_tile; ++dx) {
                        const size_t dst_i = (size_t)dst_row * (size_t)out_w + (size_t)(c * spec.dst_tile + dx);
                        if (block == 1) {
                            const size_t src_i = (size_t)(sy0 + dy) * (size_t)src->width + (size_t)(sx0 + dx);
                            dst->pixels[dst_i] = src->pixels[src_i];
                            if (use_a) dst->alpha[dst_i] = src->alpha[src_i];
                        } else {
                            int rs = 0, gs = 0, bs = 0, as = 0;
                            const int by0 = sy0 + dy * block;
                            const int bx0 = sx0 + dx * block;
                            for (int oy = 0; oy < block; ++oy) {
                                const size_t srow = (size_t)(by0 + oy) * (size_t)src->width + (size_t)bx0;
                                for (int ox = 0; ox < block; ++ox) {
                                    const Color px = src->pixels[srow + (size_t)ox];
                                    rs += (px >> 16) & 0xFF;
                                    gs += (px >> 8) & 0xFF;
                                    bs += px & 0xFF;
                                    if (use_a) as += src->alpha[srow + (size_t)ox];
                                }
                            }
                            const int r8 = std::clamp((int)(rs * inv_area + 0.5f), 0, 255);
                            const int g8 = std::clamp((int)(gs * inv_area + 0.5f), 0, 255);
                            const int b8 = std::clamp((int)(bs * inv_area + 0.5f), 0, 255);
                            dst->pixels[dst_i] = (Color)((r8 << 16) | (g8 << 8) | b8);
                            if (use_a) dst->alpha[dst_i] = (uint8_t)std::clamp((int)(as * inv_area + 0.5f), 0, 255);
                        }
                    }
                }
            }
        }
        cache[src.get()] = dst;
        return dst;
    };

    for (auto& m : meshes) {
        if (!m.texture || m.texture->width != spec.src_size || m.texture->height != spec.src_size) continue;
        m.texture = convert_tex(m.texture);
        for (auto& uv : m.uvs) {
            const float u_px = uv.u * (float)spec.src_size;
            const float v_px = uv.v * (float)spec.src_size;
            const int col = std::clamp((int)floorf((u_px - 0.5f) / (float)spec.stride), 0, spec.grid_cols - 1);
            const int row = std::clamp((int)floorf((v_px - 0.5f) / (float)spec.stride), 0, spec.grid_rows - 1);
            const float lu = std::clamp((u_px - (float)(col * spec.stride + spec.pad)) / (float)spec.src_tile, 0.001f, 0.999f);
            const float lv = std::clamp((v_px - (float)(row * spec.stride + spec.pad)) / (float)spec.src_tile, 0.001f, 0.999f);
            uv.u = ((float)col + lu) / (float)spec.grid_cols;
            uv.v = ((float)row + lv) / (float)spec.grid_rows;
        }
    }
}

static size_t load_scene_into(Renderer& r, const SceneSpec& spec, bool ssao_enabled,
                              const std::shared_ptr<EnvironmentIBL>& sky,
                              const std::shared_ptr<EnvironmentIBL>& studio) {
    r.clear_meshes();
    r.clear_lights();
    r.invalidate_history();

    std::vector<Mesh> meshes;
    if (spec.obj_path && fs::exists(spec.obj_path)) {
        meshes = Mesh::LoadOBJ(spec.obj_path, { spec.fallback_color }, Material::PBR(spec.pbr_metallic, spec.pbr_roughness));
    }
    if (meshes.empty()) {
        for (int x = -2; x <= 2; ++x)
            for (int z = -2; z <= 2; ++z)
                meshes.push_back(Mesh::Cube(Vec4(x * 3.5f, 1.5f, z * 3.5f, 1), 1.3f,
                                            { Vec3(140 + (x + 2) * 25, 180, 220 - (z + 2) * 20) },
                                            Material::PBR(0.2f, 0.4f)));
    }

    const size_t total_tris = normalize_meshes(meshes, spec);
    repack_padded_atlases(meshes, spec.atlas);

    // Build mipmaps on shared albedo & normal textures to eliminate distant texture/normal Moire
    std::unordered_set<const Texture*> mip_done;
    auto ensure_mips = [&](const std::shared_ptr<Texture>& tex) {
        if (!tex || tex->empty() || tex->mipmap_enabled) return;
        if (tex->mag_nearest && tex->atlas_tile_w == 0) return; // Avoid bleeding irregular UV atlases
        if (!mip_done.insert(tex.get()).second) return;
        if (tex->width >= 16 && tex->height >= 16) tex->generate_mipmaps();
    };
    for (const auto& m : meshes) {
        ensure_mips(m.texture);
        ensure_mips(m.normal_map);
    }

    // Subtle matte studio pedestal for standalone statues/objects
    if (spec.rail_kind == RailKind::Orbit && total_tris > 0 && spec.target_extent <= 20.0f) {
        Mesh floor = Mesh::Cube(Vec4(0, -0.5f, 0, 1), 1.0f, { Vec3(75, 80, 90) }, Material::PBR(0.02f, 0.82f));
        for (auto& v : floor.vertices) {
            v.x *= 32.0f;
            v.y = (v.y < -0.5f) ? -1.0f : 0.0f;
            v.z *= 32.0f;
        }
        floor.bounding_radius = 24.0f;
        floor.sync_soa_vertices();
        meshes.push_back(std::move(floor));
    }

    r.add_meshes(meshes);
    r.set_exposure(spec.exposure);
    r.set_fog(true, spec.fog_color, spec.fog_start, spec.fog_end);

    if (spec.rail_kind == RailKind::SponzaAtrium) {
        // Sponza courtyard: overhead warm skylight + soft colonnade bounce lights
        r.set_ibl_environment(studio);
        r.set_ibl(true, spec.ibl_intensity);
        r.set_shadows(false);
        r.add_lights({
            Light{ Vec4(0.0f, 34.0f, 0.0f, 1.0f),   Vec3(255, 236, 205), 2200.0f },
            Light{ Vec4(-11.0f, 8.5f, 0.0f, 1.0f),  Vec3(255, 210, 165), 110.0f },
            Light{ Vec4( 11.0f, 8.5f, 0.0f, 1.0f),  Vec3(180, 210, 255), 110.0f },
        });
    } else if (spec.target_extent <= 20.0f) {
        // Studio sculptures (Teapot, Bunny, Dragon)
        r.set_ibl_environment(studio);
        r.set_ibl(true, spec.ibl_intensity);
        r.set_shadows(spec.enable_shadows, 256, 0.06f);
        r.set_shadow_light_limit(1);
        r.add_lights({
            Light{ Vec4(16.0f, 22.0f, 14.0f, 1.0f),  Vec3(255, 244, 224), 2200.0f },
            Light{ Vec4(-15.0f, 12.0f, -14.0f, 1.0f),Vec3(165, 200, 255), 750.0f },
        });
    } else {
        // Outdoor voxel worlds (Vokselia Spawn, Lost Empire)
        r.set_ibl_environment(sky);
        r.set_ibl(true, spec.ibl_intensity);
        r.set_shadows(false);
        r.add_lights({
            Light{ Vec4(40.0f, 55.0f, 30.0f, 1.0f),  Vec3(255, 245, 220), 11500.0f },
            Light{ Vec4(-35.0f, 30.0f, -30.0f, 1.0f),Vec3(160, 200, 255), 3000.0f },
        });
    }

    r.set_ssao(ssao_enabled, 1.6f, 1.15f, 12);
    r.get_camera()->n = spec.cam_focal_n;
    r.get_camera()->f = 160.0f;
    return total_tris;
}

static Vec4 eval_catmull(const Vec4& p0, const Vec4& p1, const Vec4& p2, const Vec4& p3, float u) {
    const float u2 = u * u;
    const float u3 = u2 * u;
    return (p1 * 2.0f
          + (p2 - p0) * u
          + (p0 * 2.0f - p1 * 5.0f + p2 * 4.0f - p3) * u2
          + (p1 * 3.0f - p0 - p2 * 3.0f + p3) * u3) * 0.5f;
}

static void follow_closed_rail(Camera& cam, const RailKeyframe* pts, int n, float t) {
    float total_sec = 0.0f;
    for (int i = 0; i < n; ++i) total_sec += pts[i].seg_sec;
    float wt = std::fmod(t, total_sec);
    if (wt < 0.0f) wt += total_sec;
    int i1 = n - 1;
    float u = 0.0f;
    float acc = 0.0f;
    for (int i = 0; i < n; ++i) {
        if (wt < acc + pts[i].seg_sec || i == n - 1) {
            i1 = i;
            u = (wt - acc) / std::max(0.01f, pts[i].seg_sec);
            break;
        }
        acc += pts[i].seg_sec;
    }
    const int i0 = (i1 + n - 1) % n;
    const int i2 = (i1 + 1) % n;
    const int i3 = (i1 + 2) % n;
    Vec4 pos = eval_catmull(pts[i0].pos, pts[i1].pos, pts[i2].pos, pts[i3].pos, u);
    Vec4 tgt = eval_catmull(pts[i0].target, pts[i1].target, pts[i2].target, pts[i3].target, u);
    pos.w = 1.0f;
    tgt.w = 1.0f;
    aim_camera(cam, pos, tgt);
}

static void update_showcase_camera(Camera& cam, const SceneSpec& spec, float t) {
    // Timed rails: mix high panoramic vistas with slow low-altitude closeups (~1.5 u/s)
    // so mipmap transitions stay visible in vistas while closeups keep textures sharp & CellCache warm.
    static const RailKeyframe kVokseliaRail[] = {
        { Vec4( 13.5f, 11.8f, -13.5f, 1.0f), Vec4(-1.0f,  2.5f,  0.5f, 1.0f), 2.0f }, // Vista 1: SE island overview
        { Vec4(  3.6f,  3.8f, -10.5f, 1.0f), Vec4( 0.2f,  2.2f, -4.0f, 1.0f), 3.6f }, // Macro Closeup 1: SE harbor water & docks
        { Vec4(  2.2f,  2.8f,  -4.5f, 1.0f), Vec4(-0.5f,  2.6f,  0.5f, 1.0f), 3.8f }, // Macro Closeup 2: 1.5u over canal facing cottages & tower
        { Vec4(  3.0f,  5.6f,  -1.0f, 1.0f), Vec4(-0.5f,  3.0f,  2.0f, 1.0f), 2.2f }, // Rise over central canal bridge
        { Vec4(  4.2f,  6.8f,   2.4f, 1.0f), Vec4(-1.0f,  3.0f,  2.0f, 1.0f), 2.2f }, // Past east balcony of spire
        { Vec4( -1.2f,  5.2f,   5.8f, 1.0f), Vec4(-1.5f,  2.8f,  2.5f, 1.0f), 2.2f }, // Descend into west cove
        { Vec4( -3.5f,  2.6f,   6.0f, 1.0f), Vec4( 0.8f,  3.0f,  1.5f, 1.0f), 3.8f }, // Macro Closeup 3: low inside cove looking up at spire
        { Vec4( -4.2f,  4.2f,   8.2f, 1.0f), Vec4( 0.5f,  2.8f,  3.0f, 1.0f), 2.6f }, // Climb out of west waterfront
        { Vec4(-12.0f, 11.2f,  10.5f, 1.0f), Vec4( 1.0f,  2.8f, -1.0f, 1.0f), 2.4f }, // Clear west canopy
        { Vec4( 12.5f, 11.5f,   6.5f, 1.0f), Vec4(-1.0f,  2.8f, -1.0f, 1.0f), 2.4f }, // Vista 2: NE panoramic sweep
    };
    static const RailKeyframe kLostEmpireRail[] = {
        { Vec4(  6.0f, 19.6f,  26.5f, 1.0f), Vec4(-1.0f, 10.0f, -2.0f, 1.0f), 2.2f }, // Vista 1: SE wide valley panorama
        { Vec4( -4.2f,  9.6f,  23.0f, 1.0f), Vec4( 0.0f, 10.2f, 16.5f, 1.0f), 4.0f }, // Macro Closeup 1: ~1.2u over lower pool facing temple pillar
        { Vec4( -4.6f, 10.0f,  17.0f, 1.0f), Vec4( 0.4f, 11.2f,  9.5f, 1.0f), 4.0f }, // Macro Closeup 2: courtyard floor beside waterfall & steps
        { Vec4( -5.4f, 13.2f,  10.2f, 1.0f), Vec4( 1.0f, 12.0f,  4.0f, 1.0f), 3.8f }, // Macro Closeup 3: beside temple cliff wall & torches
        { Vec4( -6.6f, 14.0f,   1.0f, 1.0f), Vec4( 1.5f, 11.8f, -7.5f, 1.0f), 3.0f }, // Canyon corridor glide
        { Vec4( -5.0f, 19.2f, -16.5f, 1.0f), Vec4( 1.5f, 11.5f,  4.0f, 1.0f), 2.5f }, // Climb over northern pass
        { Vec4(  7.2f, 20.6f,   4.5f, 1.0f), Vec4(-1.5f,  9.8f,  8.0f, 1.0f), 2.5f }, // Vista 2: high eastern ridge panorama
    };

    switch (spec.rail_kind) {
    case RailKind::VokseliaSpline:
        follow_closed_rail(cam, kVokseliaRail, 10, t);
        break;
    case RailKind::LostEmpireSpline:
        follow_closed_rail(cam, kLostEmpireRail, 7, t);
        break;
    case RailKind::SponzaAtrium: {
        float x = cosf(t * 0.28f) * spec.cam_radius;
        float z = sinf(t * 0.36f) * 2.2f;
        float y = spec.cam_height + sinf(t * 0.45f) * 0.6f;
        aim_camera(cam, Vec4(x, y, z, 1.0f), Vec4(-x * 0.35f, spec.look_y, 0.0f, 1.0f));
        break;
    }
    case RailKind::Orbit:
    default: {
        float angle = t * 0.45f;
        aim_camera(cam,
                   Vec4(cosf(angle) * spec.cam_radius, spec.cam_height, sinf(angle) * spec.cam_radius, 1.0f),
                   Vec4(0.0f, spec.look_y, 0.0f, 1.0f));
        break;
    }
    }
}

int main(int argc, char** argv) {
    bool bench_mode = false, ssao = true, adaptive = true;
    int ansi_tolerance = 4;
    int start_scene = 0;
    double interval_override = 0.0;
    double duration_sec = 0.0;
    TerminalProtocol proto = TerminalProtocol::Ansi;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--bench") == 0) bench_mode = true;
        else if (strcmp(argv[i], "--ssao") == 0) ssao = true;
        else if (strcmp(argv[i], "--no-ssao") == 0) ssao = false;
        else if (strcmp(argv[i], "--sixel") == 0) proto = TerminalProtocol::Sixel;
        else if (strcmp(argv[i], "--kitty") == 0) proto = TerminalProtocol::Kitty;
        else if (strcmp(argv[i], "--ansi") == 0 || strcmp(argv[i], "--quarter") == 0) proto = TerminalProtocol::Ansi;
        else if (strcmp(argv[i], "--half") == 0 || strcmp(argv[i], "--ansi-half") == 0) proto = TerminalProtocol::AnsiHalf;
        else if (strcmp(argv[i], "--full") == 0 || strcmp(argv[i], "--ansi-full") == 0) proto = TerminalProtocol::AnsiFull;
        else if (strcmp(argv[i], "--auto-protocol") == 0) proto = Renderer::detect_terminal_protocol();
        else if (strcmp(argv[i], "--adaptive") == 0) adaptive = true;
        else if (strcmp(argv[i], "--no-adaptive") == 0) adaptive = false;
        else if (strcmp(argv[i], "--ansi-tolerance") == 0 && i + 1 < argc)
            ansi_tolerance = std::clamp(std::atoi(argv[++i]), 0, 32);
        else if (strcmp(argv[i], "--interval") == 0 && i + 1 < argc)
            interval_override = std::max(1.0, std::atof(argv[++i]));
        else if (strcmp(argv[i], "--duration") == 0 && i + 1 < argc)
            duration_sec = std::max(0.0, std::atof(argv[++i]));
        else if (strcmp(argv[i], "--scene") == 0 && i + 1 < argc)
            start_scene = std::max(0, std::atoi(argv[++i]) - 1);
    }

    std::vector<SceneSpec> scenes;
    for (const auto& s : kScenes) {
        if (fs::exists(s.obj_path)) scenes.push_back(s);
    }
    if (scenes.empty()) {
        scenes.push_back(SceneSpec{
            "PROCEDURAL", nullptr, 14.0f, 16.0f, 7.0f, 2.0f, 1.0f, 10.0f, 0.65f, 0.95f, 0.2f, 0.4f,
            RailKind::Orbit, false, true, Vec3(180, 200, 220), Vec3(24, 28, 36), 45.0f, 120.0f, {}
        });
    }

    auto sky = EnvironmentIBL::OutdoorSky(1.0f);
    auto studio = EnvironmentIBL::Studio(1.0f);

    if (bench_mode) {
        for (size_t si = 0; si < scenes.size(); ++si) {
            Renderer r(Renderer::Output::Offscreen);
            r.set_resolution(640, 160);
            r.set_aa(AA::FXAA);
            r.set_tone_mapping(true);
            r.launch();
            auto t0 = std::chrono::steady_clock::now();
            size_t tris = load_scene_into(r, scenes[si], ssao, sky, studio);
            auto t1 = std::chrono::steady_clock::now();
            double load_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

            for (int f = 0; f < 4; ++f) {
                update_showcase_camera(*r.get_camera(), scenes[si], f * 0.25f);
                r.render_frame();
            }
            const int frames = 16;
            auto rt0 = std::chrono::steady_clock::now();
            for (int f = 0; f < frames; ++f) {
                update_showcase_camera(*r.get_camera(), scenes[si], f * 0.12f);
                r.render_frame();
            }
            auto rt1 = std::chrono::steady_clock::now();
            double avg_ms = std::chrono::duration<double, std::milli>(rt1 - rt0).count() / frames;

            // Diagnostic brightness stats on final offscreen buffer
            const auto& buf = r.get_screen()->buffer;
            double lsum = 0.0;
            size_t clipped = 0;
            for (Color c : buf) {
                double r8 = (c >> 16) & 0xFF, g8 = (c >> 8) & 0xFF, b8 = c & 0xFF;
                lsum += 0.2126 * r8 + 0.7152 * g8 + 0.0722 * b8;
                if (r8 >= 250 && g8 >= 250 && b8 >= 250) ++clipped;
            }
            double avg_luma = buf.empty() ? 0.0 : lsum / (double)buf.size();
            double clip_pct = buf.empty() ? 0.0 : 100.0 * (double)clipped / (double)buf.size();

            std::printf("[%zu/%zu] %-14s tris=%7zu load=%7.1fms | avg=%6.2fms (%5.1f FPS) | luma=%5.1f clip=%.2f%%\n",
                        si + 1, scenes.size(), scenes[si].name, tris, load_ms, avg_ms, 1000.0 / avg_ms,
                        avg_luma, clip_pct);
            std::fflush(stdout);
        }
        return 0;
    }

    Renderer r;
    r.set_aa(AA::FXAA);
    r.set_tone_mapping(true);
    r.set_dithering(false);
    r.set_ansi_tolerance(ansi_tolerance);
    r.set_terminal_protocol(proto);
    r.set_adaptive_ansi(adaptive);
    r.set_skip_busy_frames(true);
    r.toggle_fps();
    r.launch();

    size_t cur_idx = (size_t)start_scene % scenes.size();
    size_t cur_tris = load_scene_into(r, scenes[cur_idx], ssao, sky, studio);

    bool auto_cycle = true;
    bool auto_orbit = true;
    float orbit_t = 0.0f;
    auto app_start = std::chrono::steady_clock::now();
    auto scene_start = app_start;
    auto prev_t = app_start;

    while (true) {
        r.poll_events();
        if (r.input().is_key_down(Key::Escape)) break;

        auto now = std::chrono::steady_clock::now();
        float dt = std::clamp(std::chrono::duration<float>(now - prev_t).count(), 0.001f, 0.1f);
        prev_t = now;
        if (duration_sec > 0.0 && std::chrono::duration<double>(now - app_start).count() >= duration_sec)
            break;

        int next_idx = -1;
        Event ev;
        while (r.poll_event(ev)) {
            if (ev.type != EventType::KeyDown) continue;
            if (ev.key == 'N' || ev.key == (int)Key::Right || ev.key == (int)Key::Tab) {
                next_idx = (int)((cur_idx + 1) % scenes.size());
            } else if (ev.key == 'P' || ev.key == (int)Key::Left) {
                next_idx = (int)((cur_idx + scenes.size() - 1) % scenes.size());
            } else if (ev.key == (int)Key::Space) {
                auto_cycle = !auto_cycle;
                auto_orbit = auto_cycle;
            } else if (ev.key == 'R') {
                auto_orbit = true;
            } else if (ev.key >= '1' && ev.key <= '6') {
                size_t pick = (size_t)(ev.key - '1');
                if (pick < scenes.size()) next_idx = (int)pick;
            }
        }

        if (r.input().is_key_down('W') || r.input().is_key_down('A') ||
            r.input().is_key_down('S') || r.input().is_key_down('D') ||
            r.input().is_key_down('Q') || r.input().is_key_down('E')) {
            auto_orbit = false;
        }

        const double cur_interval = (interval_override > 0.0) ? interval_override : (double)scenes[cur_idx].showcase_sec;
        double scene_elapsed = std::chrono::duration<double>(now - scene_start).count();
        if (auto_cycle && scenes.size() > 1 && scene_elapsed >= cur_interval) {
            next_idx = (int)((cur_idx + 1) % scenes.size());
        }

        if (next_idx >= 0 && (size_t)next_idx != cur_idx) {
            cur_idx = (size_t)next_idx;
            cur_tris = load_scene_into(r, scenes[cur_idx], ssao, sky, studio);
            scene_start = std::chrono::steady_clock::now();
            prev_t = scene_start;
            orbit_t = 0.0f;
            auto_orbit = true;
        }

        if (auto_orbit) {
            orbit_t += dt;
            update_showcase_camera(*r.get_camera(), scenes[cur_idx], orbit_t);
        } else {
            r.controller();
        }

        char title[128];
        int rem = auto_cycle ? std::max(0, (int)std::ceil(cur_interval - scene_elapsed)) : 0;
        if (auto_cycle) {
            std::snprintf(title, sizeof(title), "[%zu/%zu] %s (%zuK TRIS) %ds",
                          cur_idx + 1, scenes.size(), scenes[cur_idx].name,
                          (cur_tris + 500) / 1000, rem);
        } else {
            std::snprintf(title, sizeof(title), "[%zu/%zu] %s (%zuK TRIS) PAUSED",
                          cur_idx + 1, scenes.size(), scenes[cur_idx].name,
                          (cur_tris + 500) / 1000);
        }
        r.set_hud_text(title);

        r.update();
    }
    return 0;
}
