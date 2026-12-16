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

static void
test_mtl_maps_and_gltf() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "cr_gltf_test";
    fs::create_directories(dir);
    const fs::path bmp_path = dir / "albedo.bmp";
    const fs::path obj_path = dir / "quad.obj";
    const fs::path mtl_path = dir / "quad.mtl";
    const fs::path gltf_path = dir / "tri.gltf";
    const fs::path glb_path = dir / "tri.glb";

    // Write 1x1 24-bit BMP
    std::vector<uint8_t> bmp(54 + 4, 0);
    bmp[0] = 'B'; bmp[1] = 'M'; bmp[10] = 54; bmp[14] = 40;
    bmp[18] = 1; bmp[22] = 1; bmp[26] = 1; bmp[28] = 24;
    bmp[54] = 0x10; bmp[55] = 0x20; bmp[56] = 0x30;
    {
        FILE* f = fopen(bmp_path.string().c_str(), "wb");
        assert(f && fwrite(bmp.data(), 1, bmp.size(), f) == bmp.size());
        fclose(f);
    }
    {
        FILE* f = fopen(mtl_path.string().c_str(), "w");
        assert(f);
        fputs("newmtl pbr_mat\nKd 1 1 1\nPm 0.8\nPr 0.25\nKe 0.5 0.1 0.0\n"
              "map_Kd albedo.bmp\nmap_Bump albedo.bmp\n", f);
        fclose(f);
    }
    {
        FILE* f = fopen(obj_path.string().c_str(), "w");
        assert(f);
        fputs("mtllib quad.mtl\nusemtl pbr_mat\n"
              "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
              "vt 0 0\nvt 1 0\nvt 0 1\n"
              "vn 0 0 1\n"
              "f 1/1/1 2/2/1 3/3/1\n", f);
        fclose(f);
    }
    auto obj_meshes = Mesh::LoadOBJ(obj_path.string().c_str());
    assert(obj_meshes.size() == 1);
    assert(obj_meshes[0].material.pbr && fabsf(obj_meshes[0].material.metallic - 0.8f) < 1e-4f);
    assert(fabsf(obj_meshes[0].material.roughness - 0.25f) < 1e-4f);
    assert(obj_meshes[0].material.emissive_strength == 1.0f && obj_meshes[0].material.emissive_r == 0.5f);
    assert(obj_meshes[0].texture && obj_meshes[0].texture->pixels[0] == 0x302010u);
    assert(obj_meshes[0].normal_map && obj_meshes[0].tangents.size() == 3);

    // Build minimal .bin buffer: 3 vec3 positions + 3 vec2 uvs + 3 uint16 indices (padded)
    std::vector<uint8_t> bin(3 * 12 + 3 * 8 + 8, 0);
    float pos[9] = { 0,0,0, 1,0,0, 0,1,0 };
    float uvs[6] = { 0,0, 1,0, 0,1 };
    uint16_t idx[3] = { 0, 1, 2 };
    std::memcpy(bin.data(), pos, sizeof(pos));
    std::memcpy(bin.data() + 36, uvs, sizeof(uvs));
    std::memcpy(bin.data() + 60, idx, sizeof(idx));

    auto to_b64 = [](const std::vector<uint8_t>& in) {
        static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string out;
        for (size_t i = 0; i < in.size(); i += 3) {
            uint32_t v = (uint32_t)in[i] << 16;
            if (i + 1 < in.size()) v |= (uint32_t)in[i + 1] << 8;
            if (i + 2 < in.size()) v |= (uint32_t)in[i + 2];
            out.push_back(tbl[(v >> 18) & 63]);
            out.push_back(tbl[(v >> 12) & 63]);
            out.push_back(i + 1 < in.size() ? tbl[(v >> 6) & 63] : '=');
            out.push_back(i + 2 < in.size() ? tbl[v & 63] : '=');
        }
        return out;
    };

    const std::string json =
        "{"
        "\"asset\":{\"version\":\"2.0\"},"
        "\"scene\":0,\"scenes\":[{\"nodes\":[0]}],"
        "\"nodes\":[{\"mesh\":0,\"translation\":[10,0,0]}],"
        "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"TEXCOORD_0\":1},\"indices\":2,\"material\":0}]}],"
        "\"materials\":[{\"pbrMetallicRoughness\":{\"metallicFactor\":0.9,\"roughnessFactor\":0.3,\"baseColorTexture\":{\"index\":0}}}],"
        "\"textures\":[{\"source\":0}],"
        "\"images\":[{\"uri\":\"albedo.bmp\"}],"
        "\"buffers\":[{\"byteLength\":" + std::to_string(bin.size()) + ",\"uri\":\"data:application/octet-stream;base64," + to_b64(bin) + "\"}],"
        "\"bufferViews\":["
            "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
            "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":24},"
            "{\"buffer\":0,\"byteOffset\":60,\"byteLength\":6}"
        "],"
        "\"accessors\":["
            "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
            "{\"bufferView\":1,\"componentType\":5126,\"count\":3,\"type\":\"VEC2\"},"
            "{\"bufferView\":2,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}"
        "]"
        "}";
    {
        FILE* f = fopen(gltf_path.string().c_str(), "w");
        assert(f && fwrite(json.data(), 1, json.size(), f) == json.size());
        fclose(f);
    }
    auto gltf_meshes = Mesh::LoadGLTF(gltf_path.string().c_str());
    assert(gltf_meshes.size() == 1);
    assert(fabsf(gltf_meshes[0].vertices[0].x - 10.0f) < 1e-4f);
    assert(gltf_meshes[0].indices.size() == 3 && gltf_meshes[0].indices[0] == 0 && gltf_meshes[0].indices[1] == 2 && gltf_meshes[0].indices[2] == 1);
    assert(gltf_meshes[0].material.pbr && fabsf(gltf_meshes[0].material.metallic - 0.9f) < 1e-4f);
    assert(gltf_meshes[0].texture && gltf_meshes[0].texture->pixels[0] == 0x302010u);

    // Build .glb binary container with embedded JSON + BIN
    std::string glb_json =
        "{"
        "\"asset\":{\"version\":\"2.0\"},"
        "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":1}]}],"
        "\"buffers\":[{\"byteLength\":" + std::to_string(bin.size()) + "}],"
        "\"bufferViews\":["
            "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
            "{\"buffer\":0,\"byteOffset\":60,\"byteLength\":6}"
        "],"
        "\"accessors\":["
            "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
            "{\"bufferView\":1,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}"
        "]"
        "}";
    while (glb_json.size() % 4 != 0) glb_json.push_back(' ');
    std::vector<uint8_t> glb(12 + 8 + glb_json.size() + 8 + bin.size(), 0);
    auto put_u32 = [&](size_t off, uint32_t v) { std::memcpy(glb.data() + off, &v, 4); };
    put_u32(0, 0x46546C67u);
    put_u32(4, 2);
    put_u32(8, (uint32_t)glb.size());
    put_u32(12, (uint32_t)glb_json.size());
    put_u32(16, 0x4E4F534Au);
    std::memcpy(glb.data() + 20, glb_json.data(), glb_json.size());
    size_t bin_hdr = 20 + glb_json.size();
    put_u32(bin_hdr, (uint32_t)bin.size());
    put_u32(bin_hdr + 4, 0x004E4942u);
    std::memcpy(glb.data() + bin_hdr + 8, bin.data(), bin.size());
    {
        FILE* f = fopen(glb_path.string().c_str(), "wb");
        assert(f && fwrite(glb.data(), 1, glb.size(), f) == glb.size());
        fclose(f);
    }
    auto glb_meshes = Mesh::LoadGLTF(glb_path.string().c_str());
    assert(glb_meshes.size() == 1 && glb_meshes[0].vertices.size() == 3 && glb_meshes[0].indices.size() == 3);

    fs::remove(bmp_path);
    fs::remove(obj_path);
    fs::remove(mtl_path);
    fs::remove(gltf_path);
    fs::remove(glb_path);
    fs::remove(dir);
}

int main() {
    test_mesh_attributes();
    test_obj();
    test_mtl_maps_and_gltf();
}
