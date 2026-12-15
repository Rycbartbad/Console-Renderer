#include "render_engine.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <stdexcept>

static void test_mesh_attributes() {
    const Vec4 center(0, 0, 0, 1);
    Mesh m = Mesh::Cube(center, 1, {}, Material{});
    m.colors.clear();
    for (int i = 0; i < 12; ++i) m.colors.emplace_back(i, 0, 0);
    for (int i = 0; i < 12; ++i) assert(mesh_face_color(m, i * 3).x == i);
    m.colors.resize(6);
    for (int i = 0; i < 12; ++i) assert(mesh_face_color(m, i * 3).x == i / 2);
    m.colors.clear();
    assert(mesh_face_color(m, 0) == Vec3(255, 255, 255));

    std::vector<Vec3> colors;
    for (int i = 0; i < 108; ++i) colors.emplace_back(i, 1, 2);
    const Mesh sphere = Mesh::Sphere(center, 1, 4, 6, colors, Material{});
    assert(sphere.indices.size() == 108 && sphere.colors == colors);
    assert(Mesh::Sphere(center, 1, INT32_MAX, INT32_MAX, {}, Material{}).vertices.empty());

    m.vertices = {center, center};
    m.indices.clear();
    m.uvs.clear();
    m.normals = {Vec4(1, 0, 0, 0), Vec4(0, 0, 0, 0)};
    m.compute_tangents();
    assert(m.normals[0].dot3(m.tangents[0]) == 0.0f);
    for (const Vec4& t : m.tangents) assert(t.dot3(t) == 1.0f && t.w == 1.0f);
    m.vertices.clear();
    m.compute_tangents();
    assert(m.tangents.empty());
}

static void test_obj() {
    namespace fs = std::filesystem;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path dir = fs::current_path() / ("renderer_obj_" + std::to_string(stamp));
    if (!fs::create_directory(dir)) throw std::runtime_error("Cannot create test directory");
    const auto obj = dir / "test.obj";
    const auto mtl = dir / "sample material.mtl";
    std::ofstream(mtl) << "  newmtl Red Brick\n  Ka 0.25 0.25 0.25\n  Kd 1e30 -1 0.5\n  Ns 41\n"
                          "  newmtl no color\n  Kd nan 0 1\n  Ns 3\n";
    std::ofstream(obj) << "  mtllib sample material.mtl # spaces\n"
                          "  v 0 0 0\n v 1 0 0\n v 0 1 0\n v 0 0 1\n"
                          "  vt 0 0\n vt 1 0\n vt 0 1\n vt 0.25\n"
                          "  vn 0 0 2\n vn 0 1 0\n  usemtl Red Brick\n"
                          " f 1/1/1 2/2/1 " << std::string(5000, ' ') << "3/3/1 # long line\n"
                          " f -4/1/-1 -1/3/-1 -3/2/-1\n"
                          " f 1/4/1 2/2/1 3/3/1\n"
                          " f 1 2 3 0\n f 1 2 3 99999999999999999999\n f 1 2 3 1/5\n"
                          " f 1 2 3 1//3\n f 1 2 3 4junk\n"
                          " usemtl no color\n f 1//1 2 3\n"
                          " usemtl unknown\n f 1 2 3 4 # fan";
    const Vec3 fallback(9, 8, 7);
    const auto meshes = Mesh::LoadOBJ(obj.string().c_str(), {fallback});
    std::ofstream(obj) << "v nan 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    const auto invalid = Mesh::LoadOBJ(obj.string().c_str());
    fs::remove(obj);
    fs::remove(mtl);
    fs::remove(dir);
    assert(invalid.empty());
    assert(meshes.size() == 3);
    Mesh first = meshes[0];
    assert(first.indices.size() == 9 && first.vertices.size() == 7);
    assert(first.colors[0] == Vec3(255, 0, 128));
    assert(first.material.ns == 41 && first.material.k_ambient == 0.25f);
    assert(first.normals[first.indices[0]].z == 1 && first.normals[first.indices[3]].y == 1);
    assert(first.indices[0] != first.indices[6] && first.uvs[6].u == 0.25f);
    first.compute_tangents();
    for (size_t i = 0; i < first.vertices.size(); ++i) {
        const auto& t = first.tangents[i];
        assert(fabsf(t.dot3(t) - 1.0f) < 1e-5f && fabsf(t.dot3(first.normals[i])) < 1e-5f);
    }
    assert(meshes[1].colors[0] == fallback && meshes[1].material.ns == 3);
    for (const auto& n : meshes[1].normals) assert(n.z == 1.0f);
    assert(meshes[2].colors[0] == fallback && meshes[2].material.ns == Material{}.ns);
    assert(meshes[2].indices.size() == 6 && meshes[2].uvs.empty() && meshes[2].normals.empty());
}

int main() {
    test_mesh_attributes();
    test_obj();
}
