#include "render_engine.h"
#include <cassert>
#include <limits>

int main() {
    Camera camera;
    camera.n = 1; camera.f = 3;
    std::vector<Mesh> meshes(1);
    auto& mesh = meshes.front();
    mesh.vertices = { { -0.25f, -0.25f, 2, 1 }, { 0.25f, -0.25f, 2, 1 }, { 0, 0.25f, 4, 1 } };
    mesh.vertices.resize(8, Vec4{0, 0, 2, 1}); // Exercise AVX2 with an entire group.
    mesh.indices = {0, 1, 2};
    mesh.colors = {{200, 100, 50}};
    mesh.normals = {{1,0,0,0}, {0,1,0,0}, {0,0,1,0}};
    mesh.normals.resize(8);
    mesh.tangents = {{1,0,0,-1}, {0,1,0,-1}, {0,0,1,-1}};
    mesh.tangents.resize(8);
    mesh.uvs = {{0,0},{1,0},{0,1}};
    mesh.material = Material::PBR();
    mesh.normal_map = std::make_shared<Texture>();
    mesh.normal_map->width = mesh.normal_map->height = 1;
    mesh.normal_map->pixels = {0x8080ff};
    std::vector<Light> lights{{{0,0,0,1}, {255,255,255}, 1}};
    std::vector<LightPrecomp> terms;
    std::vector<Vec4> scratch;
    std::vector<ScreenTriangle> tris;
    std::vector<std::vector<int>> bins;
    const int id = 0;
    auto render = [&] {
        camera.project_and_bin_slice(meshes, &id, 1, Mat4{}, lights, 128, 128, 1, 1, 128, 128,
                                     scratch, tris, terms, bins, true);
        assert(bins.size() == 1 && bins[0].size() == tris.size());
        for (const auto& t : tris) {
            assert(t.smooth);
            for (auto p : { t.p0, t.p1, t.p2 })
                assert(p.x >= 0 && p.x <= 128*16 && p.y >= 0 && p.y <= 128*16);
            for (auto v : { t.v0, t.v1, t.v2 })
                assert(v.z >= 0.9999f && v.z <= 3.0001f && std::abs(v.w * v.z - 1) < 1e-5f);
        }
    };
    mesh.sync_soa_vertices();
    render();
    assert(tris.size() == 2 && terms.size() == 1);
    for (const auto& t : tris) {
        assert(t.normal_tex == mesh.normal_map.get() && t.has_uv);
        auto check = [](Vec4 v, Vec2f uv, Vec4 n, Vec4 tangent) {
            if (v.z > 2.9f) {
                assert(std::abs(uv.v - 0.5f) < 1e-5f);
                assert(std::abs(n.z - (n.x + n.y)) < 1e-4f && n.z > 0.4f);
                assert(std::abs(tangent.z - n.z) < 1e-4f && tangent.w == -1);
            }
        };
        check(t.v0, t.uv0, t.n0, t.t0);
        check(t.v1, t.uv1, t.n1, t.t1);
        check(t.v2, t.uv2, t.n2, t.t2);
    }
    camera.pre_project_verts(meshes, scratch);
    camera.bin_visible_triangles(meshes, {0}, lights, scratch, {0}, 128, 128, 1, 1, 128, 128, tris, terms, bins);
    assert(tris.size() == 2 && tris[0].has_uv && tris[0].v0.z <= 3.0001f);
    mesh.vertices[0].z = mesh.vertices[1].z = 0;
    mesh.vertices[2].z = 2;
    mesh.vy.clear(); // Incomplete SoA cache must fall back to the scalar path.
    render();
    assert(tris.size() == 1 && tris[0].smooth && tris[0].t0.w == -1);
    assert(std::abs(tris[0].uv0.v - 0.5f) < 1e-5f && tris[0].n0.z > 0.4f);
    mesh.vertices[0] = {-1e25f, -1e25f, 2, 1};
    mesh.vertices[1] = {1e25f, -1e25f, 2, 1};
    mesh.vertices[2] = {0, 1e25f, 2, 1};
    render();
    assert(tris.size() == 2);
    mesh.vertices[0].x = std::numeric_limits<float>::quiet_NaN();
    mesh.sync_soa_vertices();
    render();
    assert(tris.empty());
    mesh.vertices[0].x = -1e25f;
    mesh.material = Material{};
    mesh.sync_soa_vertices();
    render();
    assert(tris.size() == 2 && terms.size() == 1);
    const auto ambient = tris[0].ambient_col;
    const auto key = terms[0];
    lights.push_back({{0,0,0,1}, {0,0,0}, 0});
    render();
    assert(terms.size() == 2 && terms[0].dr == key.dr && terms[0].sr == key.sr);
    assert(tris[0].ambient_col == ambient);

    // Each face changes color, so a 16-bit material batch index would wrap here.
    mesh.vertices[0] = {-0.25f, -0.25f, 2, 1};
    mesh.vertices[1] = { 0.25f, -0.25f, 2, 1};
    mesh.vertices[2] = {0, 0.25f, 2, 1};
    mesh.sync_soa_vertices();
    mesh.indices.clear(); mesh.colors.clear();
    for (int i = 0; i <= 65536; ++i) {
        mesh.indices.insert(mesh.indices.end(), {0, 1, 2});
        mesh.colors.emplace_back(i & 255, (i >> 8) & 255, i >> 16);
    }
    render();
    assert(tris.size() == 65537 && tris.back().base_color_srgb == Vec3(0, 0, 1));
}
