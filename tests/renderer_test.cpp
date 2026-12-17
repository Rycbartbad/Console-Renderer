#define RENDER_ENGINE_NO_GLOBAL_ALIASES
#include "render_engine.h"
#include "../example/rubik_cube.h"
#include <cassert>

namespace re = render_engine;
struct Mesh {}; // Clean inclusion must not reserve the host application’s names.

static re::Mesh cube(float z) {
    return re::Mesh::Cube({0, 0, z, 1}, 0.75f, {{180, 120, 60}}, re::Material{1,0,0});
}

static void stable_groups() {
    re::Renderer r(re::Renderer::Output::Offscreen);
    auto a = r.add_meshes({cube(2)});
    auto b = r.add_meshes({cube(5)});
    auto* mesh = r.get_meshes(b).front();
    const re::Light lamp{{0,1,0,1}, {255,255,255}, 1};
    auto l1 = r.add_lights({lamp}), l2 = r.add_lights({lamp});
    auto* light = r.get_lights(l2).front();
    r.add_meshes(std::vector<re::Mesh>(32, cube(8)));
    r.add_lights(std::vector<re::Light>(32, lamp));
    r.remove_meshes(a); r.remove_meshes(a); r.remove_lights(l1);
    r.remove_meshes(l2); r.remove_lights(b);
    assert(r.get_meshes(a).empty() && r.get_lights(l1).empty());
    assert(r.get_meshes(b).front() == mesh && mesh->center.z == 5);
    assert(r.get_lights(l2).front() == light && light->intensity == 1);
    re::Transform::rotate(*mesh, mesh->center, {0,1,0,0}, re::pi / 2);
    assert(mesh->center.z == 5 && std::abs(mesh->center.x) < 1e-5f);
    mesh->vx.clear();
    mesh->tangents.assign(8, {1,0,0,1});
    re::Transform::scale(*mesh, -2);
    assert(mesh->bounding_radius > 0 && mesh->vx.size() == 8 && mesh->tangents[0].w == -1);
    r.clear_meshes(); r.clear_lights();
    r.add_meshes({cube(3)}); r.add_lights({lamp});
    assert(r.get_meshes(b).empty() && r.get_lights(l2).empty());
}

static void render_and_restart() {
    re::Renderer r(re::Renderer::Output::Offscreen);
    r.set_resolution(96, 64);
    r.set_dithering(false); r.set_tone_mapping(false);
    r.set_thread_count(1); r.launch();
    auto front = r.add_meshes({cube(3)});
    r.add_meshes({cube(6)});
    auto& s = *r.get_screen();
    r.render_frame();
    assert(s.output_buf.empty() && s.prev_buffer.empty());
    auto center = 32*96 + 48;
    assert(s.z_buffer[center] > 0.3f);
    auto c = re::unpack_color(s.buffer[center]);
    assert(std::abs(c.x - 180) <= 2 && std::abs(c.y - 120) <= 2 && std::abs(c.z - 60) <= 2);
    const auto reference = s.buffer;
    for (int n : {4, 2, 1, 6, 3}) {
        r.set_thread_count(n);
        for (int frame = 0; frame < 4; ++frame) {
            r.render_frame();
            assert(s.buffer == reference);
        }
    }
    r.remove_meshes(front); r.render_frame();
    assert(s.z_buffer[center] > 0 && s.z_buffer[center] < 0.25f);
    r.set_aa(re::AA::TAA); r.render_frame(); r.render_frame();
    assert(s.get_taa_frame_count() == 2);
    r.set_camera_pos({0.35f, 0, 0, 1});
    r.render_frame();
    assert(s.get_taa_frame_count() == 3); // Camera-only movement reprojects.
    for (size_t i = 0; i < s.buffer.size(); ++i)
        if (s.z_buffer[i] == 0) assert(s.buffer[i] == 0);
    r.set_camera_pos({0,0,0,1});
    auto* m = r.get_meshes({0,1}).front();
    m->vertices[2].x += 0.3f; // Not the first, middle or last vertex.
    r.render_frame();
    assert(s.get_taa_frame_count() == 4 && m->vx[2] == m->vertices[2].x);
    r.set_resolution(64,96); r.render_frame();
    assert(s.get_taa_frame_count() == 1);
    for (auto mode : {re::AA::FXAA, re::AA::SSAA, re::AA::NOAA}) {
        r.set_aa(mode); r.render_frame();
        assert(s.z_buffer[48*64 + 32] > 0);
    }
    r.clear_meshes(); r.render_frame();
    assert(std::all_of(s.z_buffer.begin(), s.z_buffer.end(), [](float z){ return z == 0; }));
    r.shutdown();
}

static void split_mesh() {
    re::Renderer r(re::Renderer::Output::Offscreen);
    r.set_resolution(98, 61);
    auto ball = re::Mesh::Sphere({0,0,4,1}, 1.2f, 48, 48, {{100,200,180}}, re::Material{1,0,0});
    assert(ball.indices.size() / 3 >= 2048);
    r.add_meshes({ball}); r.render_frame();
    auto reference = r.get_screen()->buffer;
    assert(std::count(reference.begin(), reference.end(), 0u) < (int)reference.size());
    r.set_thread_count(4); r.launch();
    r.render_frame();
    assert(reference == r.get_screen()->buffer);
    r.set_thread_count(1); r.render_frame();
    assert(reference == r.get_screen()->buffer);
}

static void motion_vectors() {
    for (int mode = 0; mode < 3; ++mode) {
        re::Renderer r(re::Renderer::Output::Offscreen);
        r.set_resolution(96,64); r.set_aa(re::AA::TAA); r.set_ibl(false);
        auto m = cube(5);
        if (mode) {
            m.texture = std::make_shared<re::Texture>();
            m.texture->width = m.texture->height = 1;
            m.texture->pixels = {0xffffff};
        }
        if (mode == 2) m.material = re::Material::PBR();
        const auto id = r.add_meshes({m});
        r.set_thread_count(3); r.launch();
        auto* s = r.get_screen();
        r.render_frame();
        auto* object = r.get_meshes(id)[0];
        re::Transform::translate(*object, {0.25f,0,0,0});
        r.render_frame();
        assert(s->get_taa_frame_count() == 2);
        const auto v = s->motion_vectors().at(32*96 + 48);
        assert(std::abs(v.u - 128.0f * 0.25f / 4.25f) < 0.1f && std::abs(v.v) < 0.1f);
        object->indices.resize(3);
        r.render_frame();
        assert(s->get_taa_frame_count() == 1);
    }
}

static void ambient_occlusion() {
    re::Renderer r(re::Renderer::Output::Offscreen);
    r.set_resolution(121, 65); r.set_tone_mapping(false); r.set_dithering(false);
    auto rear = cube(6);
    re::Transform::scale(rear, 3);
    re::Transform::translate(rear, {0,0,-10,0});
    r.add_meshes({rear, cube(5)});
    r.render_frame();
    auto* s = r.get_screen();
    assert(r.get_ssao().size() == s->buffer.size()); // Enabled without an explicit setter.
    r.set_ssao(false); r.render_frame();
    const auto rgb = s->buffer; const auto depth = s->z_buffer;
    assert(r.get_ssao().empty());
    r.set_ssao(true, 3, 1.6f, 16); r.render_frame();
    const auto ao = r.get_ssao();
    assert(ao.size() == rgb.size() && s->z_buffer == depth);
    int darkened = 0;
    for (size_t i = 0; i < rgb.size(); ++i) {
        assert(ao[i] > 0 && ao[i] <= 1.00001f);
        if (depth[i] == 0) assert(ao[i] == 1 && s->buffer[i] == rgb[i]);
        if ((s->buffer[i] & 255) < (rgb[i] & 255)) ++darkened;
    }
    assert(darkened > 0);
    assert(ao[32*121 + 60] > 0.99f);
    r.set_thread_count(4); r.launch(); r.render_frame();
    assert(ao == r.get_ssao());
    // A thin foreground occluder must cast less AO without changing depth.
    auto faces = r.get_meshes({0,2});
    faces[1]->face_ao_opacity.assign(faces[1]->indices.size()/3, 102);
    r.render_frame();
    assert(s->z_buffer == depth);
    int relieved = 0;
    for (size_t i = 0; i < ao.size(); ++i) {
        const float v = r.get_ssao()[i];
        assert(v + 1e-5f >= ao[i]);
        if (v > ao[i] + 0.01f) ++relieved;
    }
    assert(relieved > 0);
    faces[1]->face_ao_opacity.clear();
    faces[0]->face_ao_opacity.assign(faces[0]->indices.size()/3, 102);
    r.render_frame();
    assert(*std::min_element(r.get_ssao().begin(), r.get_ssao().end()) > 0.647f);
    faces[0]->face_ao_opacity.clear();
    r.render_frame();
    assert(ao == r.get_ssao());
    r.set_aa(re::AA::SSAA); r.render_frame();
    assert(r.get_ssao().size() == 4 * rgb.size());
    r.set_aa(re::AA::NOAA); r.set_ssao(false); r.render_frame();
    assert(s->buffer == rgb && r.get_ssao().empty());
    r.set_resolution(1, 1); r.set_ssao(true); r.render_frame();
    assert(r.get_ssao().size() == 1 && std::isfinite(r.get_ssao()[0]));
}

static void debug_views() {
    re::Renderer r(re::Renderer::Output::Offscreen);
    r.set_resolution(64, 48);
    r.set_aa(re::AA::TAA);
    r.set_shadows(true, 128, 0.08f);
    r.set_ssao(true, 1.5f, 1.0f, 8);
    r.add_meshes({cube(5.0f), re::Mesh::Cube({0, -2, 6, 1}, 4.0f, {{120, 140, 160}}, re::Material::PBR())});
    const auto l_id = r.add_lights({re::Light{{4, 6, 1, 1}, {255, 245, 220}, 60.0f}});
    r.launch();

    r.set_debug_view(re::DebugView::Shaded);
    r.render_frame();
    const auto shaded = r.get_screen()->buffer;

    // Move camera + move light simultaneously: relit must not zero out optical flow / Motion view
    r.set_camera_pos({0.35f, 0, 0, 1});
    r.get_lights(l_id).front()->pos.x += 0.5f;
    r.set_debug_view(re::DebugView::Motion);
    r.render_frame();
    assert(!r.get_screen()->motion_vectors().empty());
    bool has_vivid_flow = false;
    for (re::Color px : r.get_screen()->buffer) {
        int cr = (px >> 16) & 255, cg = (px >> 8) & 255, cb = px & 255;
        if (std::max({cr, cg, cb}) >= 90 && (std::max({cr, cg, cb}) - std::min({cr, cg, cb})) >= 30) {
            has_vivid_flow = true;
            break;
        }
    }
    assert(has_vivid_flow);

    for (auto v : {re::DebugView::Depth, re::DebugView::SSAO, re::DebugView::Motion, re::DebugView::Edges, re::DebugView::ShadowMap}) {
        r.set_debug_view(v);
        r.render_frame();
        assert(r.debug_view() == v);
        const auto& buf = r.get_screen()->buffer;
        assert(buf.size() == 64u * 48u);
        assert(buf != shaded);
    }

    // Returning to Shaded must leave TAA/SSAO intact without corruption
    r.set_debug_view(re::DebugView::Shaded);
    r.render_frame();
    assert(r.get_screen()->get_taa_frame_count() >= 2);

    // Static TAA must settle after 16 samples and produce bit-identical idle frames (zero shimmer)
    for (int f = 0; f < 18; ++f) r.render_frame();
    const auto settled_a = r.get_screen()->buffer;
    r.render_frame();
    const auto settled_b = r.get_screen()->buffer;
    assert(settled_a == settled_b);

    // Mode 5 (Edges) under ANSI must compensate 1:2 pixel aspect: 2px vertical border vs 1px horizontal border
    re::Renderer er(re::Renderer::Output::Offscreen);
    er.set_resolution(64, 48);
    er.set_terminal_protocol(re::TerminalProtocol::Ansi);
    er.set_aa(re::AA::NOAA);
    er.set_ssao(false);
    er.set_debug_view(re::DebugView::Edges);
    er.add_meshes({cube(5.0f)});
    er.launch();
    er.render_frame();
    int horiz_thick = 0, vert_thick = 0;
    const auto& eb = er.get_screen()->buffer;
    auto is_lit_edge = [](re::Color c) { return ((c >> 8) & 255) > 150; };
    for (int y = 0; y < 48; ++y)
        if (is_lit_edge(eb[(size_t)y * 64 + 32])) ++horiz_thick;
    for (int x = 0; x < 64; ++x)
        if (is_lit_edge(eb[(size_t)24 * 64 + (size_t)x])) ++vert_thick;
    // Two silhouette crossings on a single centered cube: 1px vertically per edge (2 total), 2px horizontally per edge (4 total)
    assert(horiz_thick == 2 && vert_thick == 4);

    // TAA sky pixels (z == 0) compute rotational motion vectors during camera yaw rather than zeros
    er.set_aa(re::AA::TAA);
    er.set_debug_view(re::DebugView::Shaded);
    er.render_frame();
    er.get_camera()->a_x += 0.03f;
    er.render_frame();
    const auto sky_vel = er.get_screen()->motion_vectors().at(2 * 64 + 2);
    assert(std::abs(sky_vel.u) > 0.2f);
}

static void pbr_tile_continuity() {
    auto render_sphere = [](int threads) {
        re::Renderer r(re::Renderer::Output::Offscreen);
        r.set_resolution(192, 128);
        r.set_thread_count(threads);
        r.set_aa(re::AA::NOAA);
        r.set_ssao(false);
        r.set_shadows(false);
        r.set_ibl(false);
        r.set_dithering(false);
        r.set_exposure(0.95f);
        r.add_meshes({ re::Mesh::Sphere({0.0f, 3.2f, 0.0f, 1.0f}, 2.8f, 36, 24,
                                        {{235, 195, 125}}, re::Material::PBR(0.85f, 0.22f)) });
        r.add_lights({ re::Light{{10.0f, 14.0f, 9.0f, 1.0f}, {255, 244, 224}, 950.0f} });
        r.get_camera()->pos = {4.2f, 4.2f, 3.5f, 1.0f};
        r.get_camera()->a_y = 0.22f;
        r.get_camera()->a_x = -2.28f;
        r.launch();
        r.render_frame();
        return std::pair<std::vector<re::Color>, std::vector<float>>{
            r.get_screen()->buffer, r.get_screen()->z_buffer
        };
    };
    const auto [b1, z1] = render_sphere(1);
    const auto [b8, z8] = render_sphere(8);
    (void)z1;
    const int w = 192, h = 128;
    for (int i = 0; i < w * h; ++i) {
        int g1 = (b1[i] >> 8) & 255, g8 = (b8[i] >> 8) & 255;
        assert(std::abs(g1 - g8) <= 2);
    }
    for (int x = 2; x < w - 2; ++x) {
        int trough_rows = 0;
        for (int y = 2; y < h - 2; ++y) {
            if (z8[y * w + x] <= 0.0f || z8[y * w + x - 1] <= 0.0f || z8[y * w + x + 1] <= 0.0f) continue;
            int gm = (b8[y * w + x - 1] >> 8) & 255;
            int g0 = (b8[y * w + x] >> 8) & 255;
            int gp = (b8[y * w + x + 1] >> 8) & 255;
            if (g0 > 80 && (gm - 2 * g0 + gp) > 6) ++trough_rows;
        }
        assert(trough_rows < 6);
    }
}

int main() {
    motion_vectors();
    ambient_occlusion();
    stable_groups();
    render_and_restart();
    split_mesh();
    debug_views();
    pbr_tile_continuity();
}
