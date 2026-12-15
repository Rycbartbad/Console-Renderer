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

int main() {
    motion_vectors();
    ambient_occlusion();
    stable_groups();
    render_and_restart();
    split_mesh();
}
