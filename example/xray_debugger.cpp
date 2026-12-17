// ── Terminal Real-Time Render Pipeline X-Ray Debugger ───────────────────
// Inspect internal rasterization, depth, SSAO, TAA optical flow, geometric
// edges, and cubemap shadow-map depth buffers live inside the terminal, with
// a decoupled Layer2D FrameProfile waterfall panel on the Overlay Plane.

#define RENDER_ENGINE_IMPLEMENTATION
#include "render_engine.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct DemoAsset {
    const char* label;
    const char* path; // nullptr = built-in procedural PBR test rig
    float extent;
    float cam_radius;
    float cam_height;
    float look_y;
    bool enable_shadows;
};

static const DemoAsset kBuiltinAssets[] = {
    { "PBR LAB",   nullptr,                                     14.0f, 16.5f, 7.2f, 2.5f, true },
    { "TEAPOT",    "assets/mcguire/teapot/teapot.obj",          12.0f, 14.5f, 6.8f, 3.0f, true },
    { "BUNNY",     "assets/mcguire/bunny/bunny.obj",            11.0f, 16.5f, 7.6f, 4.6f, true },
    { "DRAGON",    "assets/mcguire/dragon/dragon.obj",          13.0f, 16.5f, 8.0f, 4.4f, true },
    { "SPONZA",    "assets/mcguire/sponza/sponza.obj",          44.0f, 14.0f, 5.2f, 5.5f, false },
    { "VOKSELIA",  "assets/mcguire/vokselia_spawn/vokselia_spawn.obj", 48.0f, 24.0f, 12.0f, 4.0f, false },
};

static void aim_camera(Camera& cam, const Vec4& pos, const Vec4& target) {
    cam.pos = pos;
    float dx = target.x - pos.x;
    float dy = target.y - pos.y;
    float dz = target.z - pos.z;
    float len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (len > 1e-5f) {
        dx /= len; dy /= len; dz /= len;
        cam.a_y = -std::asin(std::clamp(dy, -0.99f, 0.99f));
        cam.a_x = std::atan2(dx, dz);
    }
}

static size_t normalize_and_center(std::vector<Mesh>& meshes, float target_extent) {
    Vec4 bmin(1e9f, 1e9f, 1e9f, 1.0f), bmax(-1e9f, -1e9f, -1e9f, 1.0f);
    size_t tris = 0;
    for (const auto& m : meshes) {
        tris += m.indices.size() / 3;
        for (const auto& v : m.vertices) {
            bmin.x = std::min(bmin.x, v.x); bmin.y = std::min(bmin.y, v.y); bmin.z = std::min(bmin.z, v.z);
            bmax.x = std::max(bmax.x, v.x); bmax.y = std::max(bmax.y, v.y); bmax.z = std::max(bmax.z, v.z);
        }
    }
    if (tris == 0) return 0;
    const float cx = 0.5f * (bmin.x + bmax.x);
    const float cz = 0.5f * (bmin.z + bmax.z);
    const float span = std::max({ bmax.x - bmin.x, bmax.y - bmin.y, bmax.z - bmin.z, 1e-4f });
    const float scale = target_extent / span;
    for (auto& m : meshes) {
        if (m.normals.size() != m.vertices.size()) m.compute_smooth_normals();
        for (auto& v : m.vertices) {
            v.x = (v.x - cx) * scale;
            v.y = (v.y - bmin.y) * scale;
            v.z = (v.z - cz) * scale;
            v.w = 1.0f;
        }
        if (m.texture && m.texture->width >= 16 && m.texture->height >= 16 && !m.texture->mipmap_enabled)
            m.texture->generate_mipmaps();
        m.center = Vec4(0, 0, 0, 0);
        for (const auto& v : m.vertices) m.center = m.center + v;
        if (!m.vertices.empty()) m.center = m.center * (1.0f / (float)m.vertices.size());
        m.center.w = 1.0f;
        float r = 0.0f;
        for (const auto& v : m.vertices) {
            float dx = v.x - m.center.x, dy = v.y - m.center.y, dz = v.z - m.center.z;
            r = std::max(r, std::sqrt(dx * dx + dy * dy + dz * dz));
        }
        m.bounding_radius = r;
        m.sync_soa_vertices();
    }
    return tris;
}

static ID load_asset_into(Renderer& r, const DemoAsset& spec,
                          const std::shared_ptr<EnvironmentIBL>& studio,
                          const std::shared_ptr<EnvironmentIBL>& sky,
                          ID& out_moving_id, Vec4& out_moving_pos,
                          ID& out_light_id, Vec4& out_light_base) {
    r.clear_meshes();
    r.clear_lights();
    r.invalidate_history();
    out_moving_id = {};
    out_light_id = {};

    std::vector<Mesh> meshes;
    if (spec.path && fs::exists(spec.path)) {
        std::string ext = fs::path(spec.path).extension().string();
        for (char& ch : ext) ch = (char)std::tolower((unsigned char)ch);
        if (ext == ".gltf" || ext == ".glb")
            meshes = Mesh::LoadGLTF(spec.path);
        else
            meshes = Mesh::LoadOBJ(spec.path, { Vec3(220, 210, 195) }, Material::PBR(0.15f, 0.38f));
        normalize_and_center(meshes, spec.extent);
    }

    if (meshes.empty()) {
        // Rich procedural PBR rig with corners (SSAO), curved spheres (Depth/FXAA),
        // pillars (Shadows), and a moving metallic cube (TAA optical flow!).
        Mesh plinth = Mesh::Cube(Vec4(0, -0.5f, 0, 1), 1.0f, { Vec3(72, 78, 92) }, Material::PBR(0.05f, 0.85f));
        for (auto& v : plinth.vertices) {
            v.x *= 26.0f;
            v.y = (v.y < -0.5f) ? -1.0f : 0.0f;
            v.z *= 26.0f;
        }
        plinth.bounding_radius = 20.0f;
        plinth.sync_soa_vertices();
        meshes.push_back(std::move(plinth));

        Mesh center_ball = Mesh::Sphere(Vec4(0.0f, 3.2f, 0.0f, 1.0f), 2.8f, 36, 24,
                                        { Vec3(235, 195, 125) }, Material::PBR(0.85f, 0.22f));
        meshes.push_back(std::move(center_ball));

        for (int i = 0; i < 4; ++i) {
            float a = (float)i * (pi * 0.5f) + 0.4f;
            float px = std::cos(a) * 5.2f;
            float pz = std::sin(a) * 5.2f;
            Mesh pillar = Mesh::Cube(Vec4(px, 2.4f, pz, 1.0f), 1.2f,
                                     { Vec3(110 + i * 30, 165, 225 - i * 25) },
                                     Material::PBR(0.1f, 0.42f));
            for (auto& v : pillar.vertices) v.y *= 2.0f;
            pillar.sync_soa_vertices();
            meshes.push_back(std::move(pillar));
        }
    } else if (spec.extent <= 20.0f) {
        Mesh floor = Mesh::Cube(Vec4(0, -0.5f, 0, 1), 1.0f, { Vec3(72, 76, 86) }, Material::PBR(0.03f, 0.84f));
        for (auto& v : floor.vertices) {
            v.x *= 28.0f;
            v.y = (v.y < -0.5f) ? -1.0f : 0.0f;
            v.z *= 28.0f;
        }
        floor.bounding_radius = 22.0f;
        floor.sync_soa_vertices();
        meshes.push_back(std::move(floor));
    }

    ID main_id = r.add_meshes(meshes);

    // Add a continuously orbiting metallic satellite so MOTION view shows per-object flow even when static
    out_moving_pos = Vec4(spec.cam_radius * 0.45f, spec.look_y + 2.2f, 0.0f, 1.0f);
    float sat_sz = std::clamp(spec.extent * 0.11f, 1.1f, 2.4f);
    Mesh sat = Mesh::Cube(out_moving_pos, sat_sz, { Vec3(255, 130, 75) }, Material::PBR(0.85f, 0.20f));
    out_moving_id = r.add_meshes({ sat });

    if (spec.extent > 25.0f) {
        r.set_ibl_environment(sky);
        r.set_ibl(true, 0.72f);
        r.set_fog(true, Vec3(120, 165, 215), 40.0f, 125.0f);
        out_light_base = Vec4(26.0f, 34.0f, 22.0f, 1.0f);
        out_light_id = r.add_lights({
            Light{ out_light_base, Vec3(255, 244, 220), 6200.0f },
            Light{ Vec4(-28.0f, 22.0f, -24.0f, 1.0f), Vec3(150, 195, 255), 2200.0f },
        });
    } else {
        r.set_ibl_environment(studio);
        r.set_ibl(true, 0.65f);
        r.set_fog(true, Vec3(20, 24, 34), 38.0f, 110.0f);
        out_light_base = Vec4(10.0f, 14.0f, 9.0f, 1.0f);
        out_light_id = r.add_lights({
            Light{ out_light_base, Vec3(255, 244, 224), 950.0f },
            Light{ Vec4(-14.0f, 10.0f, -12.0f, 1.0f), Vec3(150, 195, 255), 420.0f },
        });
    }

    r.set_exposure(0.95f);
    r.set_shadows(spec.enable_shadows, 192, 0.06f);
    r.set_shadow_light_limit(1);
    r.get_camera()->n = 0.85f;
    r.get_camera()->f = 160.0f;
    return main_id;
}

static const char* debug_view_name(DebugView v) {
    switch (v) {
        case DebugView::Shaded:    return "SHADED";
        case DebugView::Depth:     return "DEPTH (1/Z)";
        case DebugView::SSAO:      return "SSAO";
        case DebugView::Motion:    return "MOTION (TAA)";
        case DebugView::Edges:     return "EDGES (Z-GRAD)";
        case DebugView::ShadowMap: return "SHADOW CUBE";
        default:                   return "UNKNOWN";
    }
}

static const char* aa_name(AA a) {
    switch (a) {
        case AA::NOAA: return "NOAA";
        case AA::FXAA: return "FXAA";
        case AA::TAA:  return "TAA";
        case AA::SSAA: return "SSAA";
        default:       return "?";
    }
}

static const char* proto_name(TerminalProtocol p) {
    switch (p) {
        case TerminalProtocol::Ansi:     return "ANSI 2x2";
        case TerminalProtocol::AnsiHalf: return "HALF 1x2";
        case TerminalProtocol::AnsiFull: return "FULL 1x1";
        case TerminalProtocol::Sixel:    return "SIXEL";
        case TerminalProtocol::Kitty:    return "KITTY";
        default:                         return "?";
    }
}

static void draw_pixel_str(Layer2D& l, int x, int y, const std::string& text,
                           Vec3 fg, int sx, int sy, int max_x = INT32_MAX, int max_y = INT32_MAX) {
    const int adv = 4 * sx;
    if (y < 0 || y + 5 * sy > max_y) return;
    for (size_t ci = 0; ci < text.size(); ++ci) {
        const int gx = x + (int)ci * adv;
        if (gx + 3 * sx > max_x) break;
        unsigned char ch = (unsigned char)text[ci];
        if (ch < 32 || ch > 126) ch = '?';
        const uint8_t* bits = render_engine::s_font3x5 + (ch - 32) * 5;
        for (int r = 0; r < 5; ++r) {
            if (!bits[r]) continue;
            for (int c = 0; c < 3; ++c) {
                if (!(bits[r] & (0x80 >> c))) continue;
                for (int dy = 0; dy < sy; ++dy)
                    for (int dx = 0; dx < sx; ++dx)
                        l.set_cell(gx + c * sx + dx, y + r * sy + dy, ' ', fg, fg);
            }
        }
    }
}

static void draw_telemetry_panel(Layer2D& layer,
                                 const Renderer& r,
                                 const DemoAsset& asset,
                                 bool ssao_on,
                                 bool shadows_on,
                                 bool frozen) {
    const int w = layer.width();
    const int h = layer.height();
    layer.clear();
    if (w < 120 || h < 50) return;

    const auto proto = r.terminal_protocol();
    const bool tall_px = (proto == TerminalProtocol::Ansi || proto == TerminalProtocol::AnsiFull);
    const int sy = std::max(1, (int)std::lround((float)h * 0.022f / 5.0f));
    const int sx = tall_px ? (sy * 2) : sy;
    layer.set_stroke(sx, sy);
    const int line_h = 5 * sy + std::max(2, sy * 2);
    const int char_w = 4 * sx;

    const int panel_chars = 31;
    const int bx = sx;
    const int by = sy;
    const int pad_x = 2 * sx;
    const int pad_y = 2 * sy;
    const int margin_y = std::max(1, (int)std::lround(0.01f * (float)h));
    const int margin_x = tall_px ? (margin_y * 2) : margin_y;
    const int pw = std::min(w - 2 * margin_x, panel_chars * char_w + 2 * pad_x);
    const int num_lines = 13;
    const int ph = std::min(h - 2 * margin_y, (num_lines - 1) * line_h + 5 * sy + 2 * pad_y);
    if (pw < 20 || ph < 20) return;

    const int x0 = w - pw - margin_x;
    const int y0 = margin_y;
    const int max_x = x0 + pw - pad_x;
    const int max_y = y0 + ph - by;
    const Vec3 bg(16, 20, 28);
    const Vec3 border(66, 92, 130);
    const Vec3 title_col(110, 225, 255);
    const Vec3 text_col(232, 238, 246);
    const Vec3 dim_col(140, 155, 178);
    const Vec3 hot_col(255, 195, 70);

    for (int py = y0; py < y0 + ph; ++py) {
        for (int px = x0; px < x0 + pw; ++px) {
            const bool edge = (px < x0 + bx || px >= x0 + pw - bx || py < y0 + by || py >= y0 + ph - by);
            layer.set_cell(px, py, ' ', edge ? border : bg, edge ? border : bg);
        }
    }

    const auto& prof = r.get_last_profile();
    const double total_ms = std::max(0.05,
        prof.cull_ms + prof.shadow_ms + prof.geom_bin_ms + prof.raster_ms +
        prof.hiz_ms + prof.ssao_ms + prof.fxaa_ms + prof.draw_band_ms + prof.io_ms);

    int cy = y0 + pad_y;
    const int tx = x0 + pad_x;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "X-RAY: %s", debug_view_name(r.debug_view()));
    draw_pixel_str(layer, tx, cy, buf, title_col, sx, sy, max_x, max_y); cy += line_h;

    std::snprintf(buf, sizeof(buf), "SCENE: %s%s", asset.label, frozen ? " [PAUSED]" : "");
    draw_pixel_str(layer, tx, cy, buf, text_col, sx, sy, max_x, max_y); cy += line_h;

    std::snprintf(buf, sizeof(buf), "AA:%-4s %s %s",
                  aa_name(r.get_aa()), proto_name(proto),
                  r.adaptive_ansi() ? "ADAPT" : "FIXED");
    draw_pixel_str(layer, tx, cy, buf, hot_col, sx, sy, max_x, max_y); cy += line_h;

    std::snprintf(buf, sizeof(buf), "SSAO:%s SHDW:%s KB:%zu",
                  ssao_on ? "ON " : "OFF", shadows_on ? "ON " : "OFF",
                  prof.ansi_bytes / 1024u);
    draw_pixel_str(layer, tx, cy, buf, dim_col, sx, sy, max_x, max_y); cy += line_h;

    auto draw_stage = [&](const char* name, double ms, Vec3 bar_col) {
        if (cy + 5 * sy > max_y) return;
        std::snprintf(buf, sizeof(buf), "%-4s %5.2fms", name, ms);
        draw_pixel_str(layer, tx, cy, buf, text_col, sx, sy, max_x, max_y);

        const int bar_x = tx + 13 * char_w;
        const int bar_w = std::max(4, pw - 2 * pad_x - 13 * char_w);
        const int fill_w = std::clamp((int)std::lround((ms / total_ms) * (double)bar_w), 0, bar_w);
        const int bar_y0 = cy + sy;
        const int bar_y1 = cy + 4 * sy;
        for (int by_i = bar_y0; by_i < bar_y1; ++by_i) {
            for (int bx_i = 0; bx_i < bar_w; ++bx_i) {
                const Vec3 col = (bx_i < fill_w) ? bar_col : Vec3(34, 42, 56);
                layer.set_cell(bar_x + bx_i, by_i, ' ', col, col);
            }
        }
        cy += line_h;
    };

    draw_stage("CULL", prof.cull_ms, Vec3(110, 190, 255));
    draw_stage("SHDW", prof.shadow_ms, Vec3(255, 165, 80));
    draw_stage("GEOM", prof.geom_bin_ms, Vec3(145, 225, 145));
    draw_stage("RAST", prof.raster_ms, Vec3(95, 215, 250));
    draw_stage("SSAO", prof.ssao_ms, Vec3(215, 155, 255));
    draw_stage("AA  ", prof.fxaa_ms, Vec3(255, 220, 105));
    draw_stage("BAND", prof.draw_band_ms, Vec3(255, 115, 145));
    draw_stage("IO  ", prof.io_ms, Vec3(170, 235, 195));

    draw_pixel_str(layer, tx, cy, "1-6:VIEW X:AA O:AO L:SH V:PT H", dim_col, sx, sy, max_x, max_y);
}

} // namespace

int main(int argc, char** argv) {
    bool ssao = true, shadows = true, adaptive = true, scroll_comp = false, show_hud = true, bench = false;
    double duration_sec = 0.0;
    DebugView start_view = DebugView::Shaded;
    TerminalProtocol proto = TerminalProtocol::Ansi;
    std::string custom_model;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--sixel") == 0) proto = TerminalProtocol::Sixel;
        else if (strcmp(argv[i], "--kitty") == 0) proto = TerminalProtocol::Kitty;
        else if (strcmp(argv[i], "--half") == 0) proto = TerminalProtocol::AnsiHalf;
        else if (strcmp(argv[i], "--full") == 0) proto = TerminalProtocol::AnsiFull;
        else if (strcmp(argv[i], "--ansi") == 0) proto = TerminalProtocol::Ansi;
        else if (strcmp(argv[i], "--adaptive") == 0) adaptive = true;
        else if (strcmp(argv[i], "--no-adaptive") == 0) adaptive = false;
        else if (strcmp(argv[i], "--scroll-comp") == 0) scroll_comp = true;
        else if (strcmp(argv[i], "--no-ssao") == 0) ssao = false;
        else if (strcmp(argv[i], "--no-hud") == 0) show_hud = false;
        else if (strcmp(argv[i], "--bench") == 0) bench = true;
        else if (strcmp(argv[i], "--duration") == 0 && i + 1 < argc) duration_sec = std::atof(argv[++i]);
        else if (strcmp(argv[i], "--view") == 0 && i + 1 < argc) {
            int v = std::clamp(std::atoi(argv[++i]), 1, 6);
            start_view = static_cast<DebugView>(v - 1);
        } else if (argv[i][0] != '-') {
            custom_model = argv[i];
        }
    }

    std::vector<DemoAsset> assets;
    if (!custom_model.empty()) {
        assets.push_back({ "CUSTOM", custom_model.c_str(), 14.0f, 16.5f, 7.2f, 3.0f, true });
    }
    assets.push_back(kBuiltinAssets[0]);
    for (size_t i = 1; i < sizeof(kBuiltinAssets) / sizeof(kBuiltinAssets[0]); ++i) {
        if (kBuiltinAssets[i].path && fs::exists(kBuiltinAssets[i].path))
            assets.push_back(kBuiltinAssets[i]);
    }

    auto studio = EnvironmentIBL::Studio(1.0f);
    auto sky = EnvironmentIBL::OutdoorSky(1.0f);

    if (bench) {
        Renderer r(Renderer::Output::Offscreen);
        r.set_resolution(320, 180);
        r.set_profiling(true);
        r.set_aa(AA::FXAA);
        r.set_ssao(true, 1.5f, 1.15f, 10);
        r.launch();
        ID mov_id{}, l_id{};
        Vec4 mov_base{}, l_base{};
        load_asset_into(r, assets[0], studio, sky, mov_id, mov_base, l_id, l_base);
        aim_camera(*r.get_camera(), Vec4(0, 7.2f, -16.5f, 1), Vec4(0, 2.5f, 0, 1));
        for (int v = 0; v < 6; ++v) {
            const auto view = static_cast<DebugView>(v);
            r.set_aa(view == DebugView::Motion ? AA::TAA : AA::FXAA);
            r.set_debug_view(view);
            if (auto* sat = r.get_meshes(mov_id).front()) {
                Transform::translate(*sat, Vec4(0.18f, 0.0f, 0.05f, 0.0f));
            }
            r.render_frame();
            const auto& p = r.get_last_profile();
            std::printf("XRAY %-15s: cull=%.3f shdw=%.3f geom=%.3f rast=%.3f ssao=%.3f aa=%.3f\n",
                        debug_view_name(static_cast<DebugView>(v)),
                        p.cull_ms, p.shadow_ms, p.geom_bin_ms, p.raster_ms, p.ssao_ms, p.fxaa_ms);
        }
        return 0;
    }

    Renderer r;
    r.set_aa(start_view == DebugView::Motion ? AA::TAA : AA::FXAA);
    r.set_ssao(ssao, 1.5f, 1.15f, 10);
    r.set_ansi_tolerance(2);
    r.set_terminal_protocol(proto);
    r.set_adaptive_ansi(adaptive);
    r.set_scroll_compensation(scroll_comp);
    r.set_skip_busy_frames(true);
    r.set_profiling(true);
    r.set_debug_view(start_view);
    r.input().set_debounce_ms(120);
    r.toggle_fps();
    r.launch();

    size_t asset_idx = 0;
    ID mov_id{}, l_id{};
    Vec4 mov_base{}, l_base{};
    load_asset_into(r, assets[asset_idx], studio, sky, mov_id, mov_base, l_id, l_base);
    shadows = assets[asset_idx].enable_shadows;

    bool auto_orbit = true;
    bool frozen = false;
    float sim_t = 0.0f;
    Vec4 cur_sat_pos = mov_base;
    Layer2D panel(1, 1, 10);
    panel.set_visible(show_hud);
    r.add_layer(&panel);

    auto app_t0 = std::chrono::steady_clock::now();
    auto prev_t = app_t0;

    while (true) {
        r.poll_events();
        if (r.input().is_key_down(Key::Escape))
            break;

        auto now = std::chrono::steady_clock::now();
        float dt = std::clamp(std::chrono::duration<float>(now - prev_t).count(), 0.001f, 0.1f);
        prev_t = now;
        if (duration_sec > 0.0 && std::chrono::duration<double>(now - app_t0).count() >= duration_sec)
            break;

        Event ev;
        while (r.poll_event(ev)) {
            if (ev.type != EventType::KeyDown) continue;
            if (ev.key >= '1' && ev.key <= '6') {
                auto nv = static_cast<DebugView>(ev.key - '1');
                r.set_debug_view(nv);
                if (nv == DebugView::Motion && r.get_aa() != AA::TAA) r.set_aa(AA::TAA);
                if (nv == DebugView::SSAO && !ssao) { ssao = true; r.set_ssao(true, 1.5f, 1.15f, 10); }
                if (nv == DebugView::ShadowMap && !shadows) { shadows = true; r.set_shadows(true, 192, 0.06f); }
            } else if (ev.key == 'X') {
                static constexpr AA kOrder[] = { AA::FXAA, AA::TAA, AA::SSAA, AA::NOAA };
                int cur = 0;
                for (int i = 0; i < 4; ++i) if (r.get_aa() == kOrder[i]) cur = i;
                r.set_aa(kOrder[(cur + 1) % 4]);
            } else if (ev.key == 'O') {
                ssao = !ssao;
                r.set_ssao(ssao, 1.5f, 1.15f, 10);
            } else if (ev.key == 'L') {
                shadows = !shadows;
                r.set_shadows(shadows, 192, 0.06f);
            } else if (ev.key == 'T') {
                adaptive = !adaptive;
                r.set_adaptive_ansi(adaptive);
            } else if (ev.key == 'C') {
                scroll_comp = !scroll_comp;
                r.set_scroll_compensation(scroll_comp);
            } else if (ev.key == 'V' || ev.key == (int)Key::Tab) {
                static constexpr TerminalProtocol kProtos[] = {
                    TerminalProtocol::Ansi, TerminalProtocol::AnsiHalf,
                    TerminalProtocol::AnsiFull, TerminalProtocol::Sixel, TerminalProtocol::Kitty
                };
                int cur = 0;
                for (int i = 0; i < 5; ++i) if (r.terminal_protocol() == kProtos[i]) cur = i;
                r.set_terminal_protocol(kProtos[(cur + 1) % 5]);
            } else if (ev.key == 'H') {
                show_hud = !show_hud;
                panel.set_visible(show_hud);
            } else if (ev.key == 'F') {
                frozen = !frozen;
            } else if (ev.key == (int)Key::Space) {
                auto_orbit = !auto_orbit;
            } else if (ev.key == 'R') {
                auto_orbit = true;
            } else if (ev.key == 'M' || ev.key == 'N' || ev.key == (int)Key::Right) {
                asset_idx = (asset_idx + 1) % assets.size();
                load_asset_into(r, assets[asset_idx], studio, sky, mov_id, mov_base, l_id, l_base);
                shadows = assets[asset_idx].enable_shadows;
                cur_sat_pos = mov_base;
                sim_t = 0.0f;
            }
        }

        if (r.input().is_key_down('W') || r.input().is_key_down('A') ||
            r.input().is_key_down('S') || r.input().is_key_down('D') ||
            r.input().is_key_down('Q') || r.input().is_key_down('E')) {
            auto_orbit = false;
        }
        int mdx = 0, mdy = 0;
        r.input().mouse_delta(mdx, mdy);
        if (std::abs(mdx) + std::abs(mdy) >= 6 || r.input().is_mouse_down(Key::MouseRight))
            auto_orbit = false;

        if (!frozen) {
            sim_t += dt;
            // Animate satellite cube smoothly so MOTION optical flow stays alive
            auto mov_list = r.get_meshes(mov_id);
            if (!mov_list.empty()) {
                Vec4 next_sat(
                    mov_base.x * std::cos(sim_t * 1.4f),
                    mov_base.y + std::sin(sim_t * 2.1f) * 1.1f,
                    mov_base.x * std::sin(sim_t * 1.4f),
                    1.0f);
                Transform::translate(*mov_list[0], next_sat - cur_sat_pos);
                cur_sat_pos = next_sat;
            }
            // Orbit primary point light only during ShadowMap inspection so TAA accumulates steadily otherwise
            if (r.debug_view() == DebugView::ShadowMap) {
                auto l_list = r.get_lights(l_id);
                if (!l_list.empty()) {
                    float r_l = std::hypot(l_base.x, l_base.z);
                    l_list[0]->pos.x = std::cos(sim_t * 0.6f) * r_l;
                    l_list[0]->pos.z = std::sin(sim_t * 0.6f) * r_l;
                }
            }
        }

        if (auto_orbit) {
            const auto& a = assets[asset_idx];
            float ang = sim_t * 0.45f;
            aim_camera(*r.get_camera(),
                       Vec4(std::cos(ang) * a.cam_radius, a.cam_height, std::sin(ang) * a.cam_radius, 1.0f),
                       Vec4(0.0f, a.look_y, 0.0f, 1.0f));
        } else {
            r.controller();
        }

        // Resize & redraw decoupled Layer2D telemetry overlay at current terminal subpixel size
        const int sw = r.get_screen()->width;
        const int sh = r.get_screen()->height;
        if (show_hud && sw > 0 && sh > 0) {
            if (panel.width() != sw || panel.height() != sh)
                panel = Layer2D(sw, sh, 10);
            panel.set_visible(true);
            draw_telemetry_panel(panel, r, assets[asset_idx], ssao, shadows, frozen);
        }

        r.update();
    }
    return 0;
}
