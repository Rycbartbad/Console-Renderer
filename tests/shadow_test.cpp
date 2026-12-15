#include "render_engine.h"
#include <cassert>

int main() {
    Renderer renderer(Renderer::Output::Offscreen);
    renderer.set_resolution(32, 24);
    renderer.set_async_io(false);
    renderer.set_ibl(false);
    renderer.set_camera_pos({0, 0, 0, 1});
    renderer.set_shadows(true, 64, 0.01f);
    renderer.add_lights({ Light{ {0, 0, 0, 1}, {255, 255, 255}, 1.0f } });
    RenderEffects fx;
    auto draw = [&]() {
        renderer.render_frame();
        fx.shadow = &renderer.get_shadow_map();
        fx.precompute_shadow();
    };
    auto visibility = [&](float x, float y, float z) {
        return fx.sample_shadow(x, y, z, 0, 0, 0);
    };

    // A closed cube surrounding the light casts shadows on all six sides,
    // including back-facing polygons, the edge between faces and a corner.
    renderer.add_meshes({ Mesh::Cube({0, 0, 0, 1}, 2, {{255,255,255}}, Material{}) });
    draw();
    assert(fx.shadow->cube && fx.shadow->depth.size() == 6 * 64 * 64);
    for (float d : {-8.f, 8.f}) {
        assert(visibility(d, 0, 0) == 0);
        assert(visibility(0, d, 0) == 0);
        assert(visibility(0, 0, d) == 0);
        assert(visibility(d, d, 0) == 0);
        assert(visibility(d, d, d) == 0);
        assert(visibility(0, 0, d * 0.05f) == 1);
    }
    const auto serial = fx.shadow->depth;
    renderer.set_thread_count(8);
    renderer.launch();
    renderer.invalidate_shadow_map();
    draw();
    assert(fx.shadow->depth == serial);
    renderer.shutdown();
    renderer.clear_meshes();

    // At x/z=0 the sloping sheet intersects the ray at u=1/4. Affine UV
    // interpolation would incorrectly sample the opaque half (u=1/2).
    Mesh m{};
    m.vertices = {{-1,-2,1,1},{3,-2,3,1},{3,2,3,1},{-1,2,1,1}};
    m.uvs = {{0,0},{1,0},{1,1},{0,1}};
    m.indices = {0,1,2, 0,3,2};
    m.colors.assign(6, {255,255,255});
    m.bounding_radius = 6;
    m.texture = std::make_shared<Texture>();
    auto& t = *m.texture;
    t.width = 2; t.height = 1; t.repeat = false; t.has_alpha = true;
    t.alpha = {0, 255};
    t.pixels = {0xffffff, 0xffffff};
    renderer.add_meshes({m});
    draw();
    assert(visibility(0,0,6) == 1);
    assert(visibility(4,0,6) == 0);
    t.alpha[1] = 0; // Shared mask edit must invalidate cached caster coverage.
    draw();
    assert(visibility(4,0,6) == 1);
    t.alpha[1] = 255;
    draw();
    assert(visibility(4,0,6) == 0);
    assert(visibility(-4,0,6) == 1);
    assert(visibility(4,0,-6) == 1);
    assert(visibility(0,0,0) == 1);
    assert(visibility(NAN,0,6) == 1);
    const auto first_depth = fx.shadow->depth;
    auto lights2 = renderer.add_lights({{{4,0,0,1}, {150,100,100}, 5}});
    draw();
    assert(renderer.shadow_light_count() == 2);
    assert(renderer.get_shadow_map().depth == first_depth);
    assert(renderer.get_shadow_map(1).depth != first_depth);
    RenderEffects second;
    second.shadow = &renderer.get_shadow_map(1); second.precompute_shadow();
    assert(second.sample_shadow(4,0,6,0,0,0) == 1);
    auto* lamp = renderer.get_lights(lights2)[0];
    lamp->pos = {0,0,0,1}; draw();
    assert(renderer.get_shadow_map(1).depth == first_depth);
    renderer.set_shadow_light_limit(1); draw();
    assert(renderer.shadow_light_count() == 1 && renderer.get_shadow_map(1).depth.empty());
    renderer.remove_lights(lights2);
    renderer.set_camera_pos({1,0,0,1});
    draw();
    assert(visibility(3,0,6) == 0);
    renderer.clear_lights();
    draw();
    assert(!fx.sm_depth && visibility(3,0,6) == 1);

    // Hand-authored orthographic maps keep linear depth and bilinear PCF.
    ShadowMap map;
    map.enabled = true; map.size = 2; map.half_extent = 1; map.bias = 0;
    map.depth = {1, 1, 10, 10};
    fx.shadow = &map;
    fx.precompute_shadow();
    assert(visibility(0,0,5) == 0.5f);
    map.cube = true;
    fx.precompute_shadow();
    assert(!fx.sm_depth);
}
