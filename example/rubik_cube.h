#pragma once
#include "render_engine.h"

namespace render_engine {

// ============================================================
//  RubikCube demo helper
// ============================================================
class RubikCube {
  public:
    explicit RubikCube(float length);
    void control(Vec3* blocks, const std::vector<Mesh*>& meshes);
    Vec3 block_indices[27];
    std::vector<Mesh> meshes;

  private:
    Vec4 ab[3] = { Vec4(1, 0, 0, 0), Vec4(0, 1, 0, 0), Vec4(0, 0, 1, 0) };
    bool anim = false;
    int af = 0, afr = 0;
    std::vector<int> ablk;
    int p1x = 0, p1y = 0, p2x = 0, p2y = 0;
    static Mesh gen_block(const Vec4& pos, float len);
};

// ── RubikCube implementation ──────────────────────────────────────────────────
inline RubikCube::RubikCube(float l) {
    float len = l / 3;
    for (int i = 0; i < 27; ++i) {
        meshes.push_back(gen_block(Vec4(i % 3 - 1, i / 3 % 3 - 1, i / 9 - 1, 1), len));
        block_indices[i] = Vec3(i % 3 - 1, i / 3 % 3 - 1, i / 9 - 1);
    }
}
inline Mesh
RubikCube::gen_block(const Vec4& p, float l) {
    constexpr Material mt{ 0.4f, 0.8f, 0.3f };
    Vec3 col[6] = { Vec3(255, 0, 0), Vec3(0, 255, 0),   Vec3(255, 88, 0),
                    Vec3(0, 0, 255), Vec3(255, 255, 0), Vec3(255, 255, 255) };
    Vec4 ctr = p * l * 1.04f;
    float r = l / 2;
    std::vector<Vec4> verts = { { ctr.x - r, ctr.y - r, ctr.z - r, 1 }, { ctr.x + r, ctr.y - r, ctr.z - r, 1 },
                                { ctr.x + r, ctr.y + r, ctr.z - r, 1 }, { ctr.x - r, ctr.y + r, ctr.z - r, 1 },
                                { ctr.x - r, ctr.y - r, ctr.z + r, 1 }, { ctr.x + r, ctr.y - r, ctr.z + r, 1 },
                                { ctr.x + r, ctr.y + r, ctr.z + r, 1 }, { ctr.x - r, ctr.y + r, ctr.z + r, 1 } };
    static const int fi[6][6] = { { 0, 1, 2, 2, 3, 0 }, { 1, 5, 6, 6, 2, 1 }, { 5, 4, 7, 7, 6, 5 },
                                  { 4, 0, 3, 3, 7, 4 }, { 3, 2, 6, 6, 7, 3 }, { 1, 0, 4, 4, 5, 1 } };
    Vec3 fc[6] = { p.z == -1 ? col[0] : Vec3(200, 200, 200), p.x == 1 ? col[1] : Vec3(200, 200, 200),
                   p.z == 1 ? col[2] : Vec3(200, 200, 200),  p.x == -1 ? col[3] : Vec3(200, 200, 200),
                   p.y == 1 ? col[4] : Vec3(200, 200, 200),  p.y == -1 ? col[5] : Vec3(200, 200, 200) };
    std::vector<int> idx;
    std::vector<Vec3> mc;
    for (int f = 0; f < 6; f++)
        for (int j = 0; j < 6; j++) {
            idx.push_back(fi[f][j]);
            mc.push_back(fc[f]);
        }
    Mesh m;
    m.center = ctr;
    m.vertices = std::move(verts);
    m.indices = std::move(idx);
    m.colors = std::move(mc);
    m.material = mt;
    m.bounding_radius = 1.7320508f * r;
    return m;
}
inline void
RubikCube::control(Vec3* blk, const std::vector<Mesh*>& meshes) {
    if (!blk || meshes.size() < 27) return;
    static constexpr int TF = 9;
    if (!anim && platform::kbhit()) {
        Vec4 wa;
        std::vector<int> bk;
        int face = -1;
        bool rot = false;
        switch (platform::getch()) {
            case 'f':
                wa = Vec4(0, 0, -1, 0);
                face = 0;
                for (int i = 0; i < 27; ++i)
                    if (blk[i].z == -1) {
                        bk.push_back(i);
                        rot = true;
                    }
                break;
            case 'b':
                wa = Vec4(0, 0, 1, 0);
                face = 1;
                for (int i = 0; i < 27; ++i)
                    if (blk[i].z == 1) {
                        bk.push_back(i);
                        rot = true;
                    }
                break;
            case 'l':
                wa = Vec4(-1, 0, 0, 0);
                face = 2;
                for (int i = 0; i < 27; ++i)
                    if (blk[i].x == -1) {
                        bk.push_back(i);
                        rot = true;
                    }
                break;
            case 'r':
                wa = Vec4(1, 0, 0, 0);
                face = 3;
                for (int i = 0; i < 27; ++i)
                    if (blk[i].x == 1) {
                        bk.push_back(i);
                        rot = true;
                    }
                break;
            case 'd':
                wa = Vec4(0, -1, 0, 0);
                face = 4;
                for (int i = 0; i < 27; ++i)
                    if (blk[i].y == -1) {
                        bk.push_back(i);
                        rot = true;
                    }
                break;
            case 'u':
                wa = Vec4(0, 1, 0, 0);
                face = 5;
                for (int i = 0; i < 27; ++i)
                    if (blk[i].y == 1) {
                        bk.push_back(i);
                        rot = true;
                    }
                break;
            default:
                break;
        }
        if (rot) {
            for (int i : bk)
                Transform::rotate(blk[i], wa, pi / 2);
            anim = true;
            af = face;
            ablk = std::move(bk);
            afr = TF;
        }
    }
    if (anim) {
        static const Vec4 fa[6] = { Vec4(0, 0, -1, 0), Vec4(0, 0, 1, 0),  Vec4(-1, 0, 0, 0),
                                    Vec4(1, 0, 0, 0),  Vec4(0, -1, 0, 0), Vec4(0, 1, 0, 0) };
        const Vec4& b = fa[af];
        Vec4 sa(b.x * ab[0].x + b.y * ab[1].x + b.z * ab[2].x,
                b.x * ab[0].y + b.y * ab[1].y + b.z * ab[2].y,
                b.x * ab[0].z + b.y * ab[1].z + b.z * ab[2].z,
                0);
        for (int i : ablk)
            Transform::rotate(*meshes[i], sa, pi / 18);
        if (--afr <= 0)
            anim = false;
    }
    platform::get_cursor_pos(p1x, p1y);
    float ax = (p2x - p1x) * pi / 360, ay = (p2y - p1y) * pi / 360;
    p2x = p1x;
    p2y = p1y;
    if (platform::key_down(0x02 /* right mouse button */)) {
        for (auto& a : ab) {
            Transform::rotate(a, Vec4(0, 1, 0, 0), ax);
            Transform::rotate(a, Vec4(1, 0, 0, 0), ay);
        }
        for (auto& m : meshes) {
            Transform::rotate(*m, Vec4(0, 1, 0, 0), ax);
            Transform::rotate(*m, Vec4(1, 0, 0, 0), ay);
        }
    }
}

} // namespace render_engine
#ifndef RENDER_ENGINE_NO_GLOBAL_ALIASES
using render_engine::RubikCube;
#endif
