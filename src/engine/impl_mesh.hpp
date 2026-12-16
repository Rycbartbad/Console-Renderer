// ============================================================
//  ── IMPLEMENTATION ────────────────────────────────────────
//  Define RENDER_ENGINE_IMPLEMENTATION before including this
//  header in exactly ONE translation unit.
// ============================================================
#ifdef RENDER_ENGINE_IMPLEMENTATION

// ── 5×5 bitmap font (from saveData, 95 chars) ─────────────────
static const uint8_t s_font3x5[95*5] = {
    0x00,0x00,0x00,0x00,0x00,0x40,0x40,0x40,0x00,0x40,0xA0,0xA0,0x00,0x00,0x00,0xA0,0xE0,0xA0,0xE0,0xA0,
    0x40,0xE0,0x40,0xE0,0x40,0x80,0x20,0x40,0x80,0x20,0x40,0x20,0xC0,0xA0,0x40,0x40,0x40,0x00,0x00,0x00,
    0x40,0x80,0x80,0x80,0x40,0x40,0x20,0x20,0x20,0x40,0x00,0x40,0xA0,0x40,0x00,0x00,0x40,0xE0,0x40,0x00,
    0x00,0x00,0x00,0x40,0x40,0x00,0x00,0xE0,0x00,0x00,0x00,0x00,0x00,0x40,0x00,0x00,0x20,0x40,0x80,0x00,
    0xE0,0xA0,0xA0,0xA0,0xE0,0xC0,0x40,0x40,0x40,0xE0,0xE0,0x20,0xE0,0x80,0xE0,0xE0,0x20,0x60,0x20,0xE0,
    0xA0,0xA0,0xE0,0x20,0x20,0xE0,0x80,0xE0,0x20,0xE0,0xE0,0x80,0xE0,0xA0,0xE0,0xE0,0x20,0x20,0x20,0x20,
    0xE0,0xA0,0xE0,0xA0,0xE0,0xE0,0xA0,0xE0,0x20,0xE0,0x00,0x40,0x00,0x40,0x00,0x00,0x40,0x00,0x40,0x40,
    0x20,0x40,0x80,0x40,0x20,0x00,0xE0,0x00,0xE0,0x00,0x80,0x40,0x20,0x40,0x80,0xE0,0x20,0x40,0x00,0x40,
    0xE0,0xA0,0xA0,0x80,0xE0,0x40,0xA0,0xE0,0xA0,0xA0,0xC0,0xA0,0xC0,0xA0,0xE0,0xE0,0x80,0x80,0x80,0xE0,
    0xC0,0xA0,0xA0,0xA0,0xC0,0xE0,0x80,0xE0,0x80,0xE0,0xE0,0x80,0xE0,0x80,0x80,0xE0,0x80,0xA0,0xA0,0xE0,
    0xA0,0xA0,0xE0,0xA0,0xA0,0xE0,0x40,0x40,0x40,0xE0,0xE0,0x40,0x40,0x40,0xC0,0x80,0xE0,0x80,0xC0,0xA0,
    0x80,0x80,0x80,0x80,0xE0,0xA0,0xE0,0xE0,0xA0,0xA0,0xE0,0xA0,0xA0,0xA0,0xA0,0x40,0xA0,0xA0,0xA0,0x40,
    0xE0,0xA0,0xE0,0x80,0x80,0xE0,0xA0,0xE0,0x20,0x20,0x80,0xE0,0x80,0x80,0x80,0xE0,0x80,0x40,0x20,0xE0,
    0xE0,0x40,0x40,0x40,0x40,0xA0,0xA0,0xA0,0xA0,0xE0,0xA0,0xA0,0xA0,0xA0,0x40,0xA0,0xA0,0xE0,0xE0,0xA0,
    0xA0,0xA0,0x40,0xA0,0xA0,0xA0,0xA0,0xA0,0x40,0x40,0xE0,0x20,0x40,0x80,0xE0,0xC0,0x80,0x80,0x80,0xC0,
    0x00,0x80,0x40,0x20,0x00,0x60,0x20,0x20,0x20,0x60,0x40,0xA0,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xE0,
    0x40,0x20,0x00,0x00,0x00,0xE0,0xA0,0xE0,0xA0,0xA0,0x80,0x80,0xE0,0xA0,0xE0,0xE0,0xA0,0x80,0x80,0xE0,
    0x20,0x20,0xE0,0xA0,0xE0,0xE0,0xA0,0xE0,0x80,0xE0,0xE0,0x80,0xC0,0x80,0x80,0xE0,0xA0,0xE0,0x20,0x60,
    0x80,0x80,0xE0,0xA0,0xA0,0x40,0x00,0x40,0x40,0x40,0x40,0x00,0x40,0x40,0xC0,0x80,0xA0,0xC0,0xA0,0xA0,
    0x40,0x40,0x40,0x40,0x60,0x00,0xA0,0xE0,0xA0,0xA0,0x00,0xE0,0xA0,0xA0,0xA0,0x00,0x40,0xA0,0xA0,0x40,
    0x00,0xE0,0xA0,0xE0,0x80,0x00,0xE0,0xA0,0xE0,0x20,0x00,0x80,0xC0,0x80,0x80,0x60,0x80,0x40,0x20,0xC0,
    0x40,0xE0,0x40,0x40,0x60,0x00,0xA0,0xA0,0xA0,0xE0,0x00,0xA0,0xA0,0xA0,0x40,0x00,0xA0,0xA0,0xE0,0xA0,
    0x00,0xA0,0x40,0xA0,0x00,0xA0,0xA0,0xE0,0x20,0xE0,0x00,0xE0,0x40,0x80,0xE0,0x20,0x40,0xC0,0x40,0x20,
    0x40,0x40,0x40,0x40,0x40,0x80,0x40,0x60,0x40,0x80,0x00,0x20,0xE0,0x80,0x00,
};

// ── auto_color & safe face-color helpers ───────────────────────
static std::vector<Vec3>
auto_color(const std::vector<Vec3>& colors, int size) {
    if (size <= 0)
        return {};
    if (colors.empty())
        return std::vector<Vec3>((size_t)size, Vec3(200, 200, 200));
    if (colors.size() == (size_t)size)
        return colors;
    if (colors.size() == 1)
        return std::vector<Vec3>((size_t)size, colors.front());
    const size_t stride = size % 6 == 0 && colors.size() == (size_t)size / 6 ? 6 : 3;
    std::vector<Vec3> c((size_t)size);
    for (size_t i = 0; i < c.size(); ++i)
        c[i] = colors[(i / stride) % colors.size()];
    return c;
}

// ── Mesh implementation ────────────────────────────────────────
Mesh
Mesh::Cube(const Vec4& center, float r, const std::vector<Vec3>& colors, const Material& material) {
    Mesh m;
    m.center = center;
    m.vertices = {
        { center.x - r, center.y - r, center.z - r, 1 }, { center.x + r, center.y - r, center.z - r, 1 },
        { center.x + r, center.y + r, center.z - r, 1 }, { center.x - r, center.y + r, center.z - r, 1 },
        { center.x - r, center.y - r, center.z + r, 1 }, { center.x + r, center.y - r, center.z + r, 1 },
        { center.x + r, center.y + r, center.z + r, 1 }, { center.x - r, center.y + r, center.z + r, 1 },
    };
    m.indices = { 0, 1, 2, 2, 3, 0, 1, 5, 6, 6, 2, 1, 5, 4, 7, 7, 6, 5,
                  4, 0, 3, 3, 7, 4, 3, 2, 6, 6, 7, 3, 1, 0, 4, 4, 5, 1 };
    m.uvs.reserve(36);
    for (int f = 0; f < 6; ++f) {
        m.uvs.push_back({ 0.0f, 1.0f });
        m.uvs.push_back({ 1.0f, 1.0f });
        m.uvs.push_back({ 1.0f, 0.0f });
        m.uvs.push_back({ 1.0f, 0.0f });
        m.uvs.push_back({ 0.0f, 0.0f });
        m.uvs.push_back({ 0.0f, 1.0f });
    }
    m.colors = auto_color(colors, (int)m.indices.size());
    m.material = material;
    m.bounding_radius = 1.7320508f * fabsf(r);
    return m;
}
void
Mesh::compute_smooth_normals() {
    normals.assign(vertices.size(), Vec4(0, 0, 0, 0));
    for (size_t i = 0; i + 2 < indices.size(); i += 3) {
        int ia = indices[i], ib = indices[i + 1], ic = indices[i + 2];
        if (ia < 0 || ib < 0 || ic < 0 ||
            (size_t)ia >= vertices.size() || (size_t)ib >= vertices.size() || (size_t)ic >= vertices.size())
            continue;
        Vec4 fn = (vertices[ic] - vertices[ia]).cross3(vertices[ib] - vertices[ia]);
        normals[ia] = normals[ia] + fn;
        normals[ib] = normals[ib] + fn;
        normals[ic] = normals[ic] + fn;
    }
    for (auto& n : normals) {
        n.w = 0.0f;
        n.normalize();
    }
}

static Vec4
mesh_fallback_tangent(const Vec4& n) {
    Vec4 t = fabsf(n.y) < 0.99f ? Vec4(n.z, 0, -n.x, 0) : Vec4(n.y, -n.x, 0, 0);
    const float len = sqrtf(t.dot3(t));
    if (!(len > 0.0f) || !std::isfinite(len)) return Vec4(1, 0, 0, 1);
    return Vec4(t.x / len, t.y / len, t.z / len, 1);
}

void
Mesh::compute_tangents() {
    const size_t vn = vertices.size();
    if (vn == 0) {
        tangents.clear();
        return;
    }
    if (normals.size() != vn)
        compute_smooth_normals();
    const bool uv_per_idx = (uvs.size() == indices.size() && !indices.empty());
    const bool uv_per_vert = !uv_per_idx && (uvs.size() == vn);
    tangents.assign(vn, Vec4(1, 0, 0, 1));
    if (!uv_per_idx && !uv_per_vert) {
        for (size_t i = 0; i < vn; ++i)
            tangents[i] = mesh_fallback_tangent(normals[i]);
        return;
    }
    std::vector<Vec4> tan1(vn, Vec4(0, 0, 0, 0));
    std::vector<Vec4> tan2(vn, Vec4(0, 0, 0, 0));
    for (size_t i = 0; i + 2 < indices.size(); i += 3) {
        const int ia = indices[i], ib = indices[i + 1], ic = indices[i + 2];
        if (ia < 0 || ib < 0 || ic < 0 || (size_t)ia >= vn || (size_t)ib >= vn || (size_t)ic >= vn)
            continue;
        const Vec4& p0 = vertices[(size_t)ia];
        const Vec4& p1 = vertices[(size_t)ib];
        const Vec4& p2 = vertices[(size_t)ic];
        const Vec2f w0 = uv_per_idx ? uvs[i] : uvs[(size_t)ia];
        const Vec2f w1 = uv_per_idx ? uvs[i + 1] : uvs[(size_t)ib];
        const Vec2f w2 = uv_per_idx ? uvs[i + 2] : uvs[(size_t)ic];
        const float x1 = p1.x - p0.x, y1 = p1.y - p0.y, z1 = p1.z - p0.z;
        const float x2 = p2.x - p0.x, y2 = p2.y - p0.y, z2 = p2.z - p0.z;
        const float s1 = w1.u - w0.u, t1 = w1.v - w0.v;
        const float s2 = w2.u - w0.u, t2 = w2.v - w0.v;
        const float det = s1 * t2 - s2 * t1;
        if (fabsf(det) < 1e-8f) continue;
        const float r = 1.0f / det;
        const Vec4 sdir((t2 * x1 - t1 * x2) * r, (t2 * y1 - t1 * y2) * r, (t2 * z1 - t1 * z2) * r, 0.0f);
        const Vec4 tdir((s1 * x2 - s2 * x1) * r, (s1 * y2 - s2 * y1) * r, (s1 * z2 - s2 * z1) * r, 0.0f);
        tan1[(size_t)ia] = tan1[(size_t)ia] + sdir;
        tan1[(size_t)ib] = tan1[(size_t)ib] + sdir;
        tan1[(size_t)ic] = tan1[(size_t)ic] + sdir;
        tan2[(size_t)ia] = tan2[(size_t)ia] + tdir;
        tan2[(size_t)ib] = tan2[(size_t)ib] + tdir;
        tan2[(size_t)ic] = tan2[(size_t)ic] + tdir;
    }
    for (size_t i = 0; i < vn; ++i) {
        const Vec4& n = normals[i];
        const Vec4& t = tan1[i];
        // Gram-Schmidt orthogonalize
        const float ndt = n.x * t.x + n.y * t.y + n.z * t.z;
        float tx = t.x - n.x * ndt;
        float ty = t.y - n.y * ndt;
        float tz = t.z - n.z * ndt;
        const float l2 = tx * tx + ty * ty + tz * tz;
        if (l2 > 1e-10f && std::isfinite(l2)) {
            const float il = 1.0f / sqrtf(l2);
            tx *= il; ty *= il; tz *= il;
        } else {
            tangents[i] = mesh_fallback_tangent(n);
            continue;
        }
        // Compute bitangent handedness
        const float cx = n.y * tz - n.z * ty;
        const float cy = n.z * tx - n.x * tz;
        const float cz = n.x * ty - n.y * tx;
        const float handed = (cx * tan2[i].x + cy * tan2[i].y + cz * tan2[i].z < 0.0f) ? -1.0f : 1.0f;
        tangents[i] = Vec4(tx, ty, tz, handed);
    }
}

Mesh
Mesh::Plane(const Vec4& center, float r, const std::vector<Vec3>& colors, const Material& m) {
    Mesh mesh;
    mesh.center = center;
    mesh.vertices = { { center.x - r, center.y, center.z - r, 1 },
                      { center.x + r, center.y, center.z - r, 1 },
                      { center.x + r, center.y, center.z + r, 1 },
                      { center.x - r, center.y, center.z + r, 1 } };
    mesh.indices = { 0, 1, 2, 2, 3, 0 };
    mesh.uvs = { { 0.0f, 1.0f }, { 1.0f, 1.0f }, { 1.0f, 0.0f }, { 0.0f, 0.0f } };
    mesh.colors = auto_color(colors, (int)mesh.indices.size());
    mesh.material = m;
    mesh.bounding_radius = 1.4142136f * fabsf(r);
    return mesh;
}

Mesh
Mesh::Sphere(const Vec4& center,
             float r,
             int stacks,
             int slices,
             const std::vector<Vec3>& colors,
             const Material& m) {
    stacks = std::max(4, stacks);
    slices = std::max(6, slices);
    Mesh mesh;
    mesh.center = center;
    mesh.material = m;
    mesh.bounding_radius = fabsf(r);
    // The renderer addresses both vertices and index offsets using signed int.
    if (stacks - 1 > INT32_MAX / 6 / slices)
        return mesh;
    const size_t count = ((size_t)stacks + 1) * ((size_t)slices + 1);
    mesh.vertices.reserve(count);
    mesh.normals.reserve(count);
    mesh.uvs.reserve(count);
    for (int i = 0; i <= stacks; ++i) {
        float phi = pi * (float)i / (float)stacks;
        float sp = sinf(phi), cp = cosf(phi);
        float vf = (float)i / (float)stacks;
        for (int j = 0; j <= slices; ++j) {
            float theta = 2.0f * pi * (float)j / (float)slices;
            float nx = sp * cosf(theta);
            float ny = cp;
            float nz = sp * sinf(theta);
            mesh.vertices.push_back({ center.x + nx * r, center.y + ny * r, center.z + nz * r, 1.0f });
            mesh.normals.push_back({ nx, ny, nz, 0.0f });
            mesh.uvs.push_back({ (float)j / (float)slices, vf });
        }
    }
    mesh.indices.reserve((size_t)(stacks - 1) * (size_t)slices * 6);
    const int ring = slices + 1;
    for (int i = 0; i < stacks; ++i) {
        for (int j = 0; j < slices; ++j) {
            int a = i * ring + j;
            int b = a + 1;
            int c = (i + 1) * ring + j;
            int d = c + 1;
            if (i != 0) {
                mesh.indices.push_back(a);
                mesh.indices.push_back(c);
                mesh.indices.push_back(b);
            }
            if (i != stacks - 1) {
                mesh.indices.push_back(b);
                mesh.indices.push_back(c);
                mesh.indices.push_back(d);
            }
        }
    }
    mesh.colors = auto_color(colors, (int)mesh.indices.size());
    return mesh;
}

// ── Image Decoders (PNG, BMP, TGA, PPM) ──────────────────────────
namespace detail {

inline uint16_t read_u16_le(const uint8_t* p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
inline uint32_t read_u32_le(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
inline int32_t read_i32_le(const uint8_t* p) {
    return (int32_t)read_u32_le(p);
}
inline uint32_t read_u32_be(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

struct BitReader {
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t byte_pos = 0;
    uint32_t bit_buf = 0;
    int bit_count = 0;

    bool ensure(int n) {
        while (bit_count < n) {
            if (byte_pos >= size) return false;
            bit_buf |= (uint32_t)data[byte_pos++] << bit_count;
            bit_count += 8;
        }
        return true;
    }
    bool read_bits(int n, uint32_t& out) {
        if (!ensure(n)) return false;
        out = bit_buf & ((1u << n) - 1u);
        bit_buf >>= n;
        bit_count -= n;
        return true;
    }
    void align_byte() {
        int drop = bit_count & 7;
        bit_buf >>= drop;
        bit_count -= drop;
    }
    bool read_bytes(uint8_t* dst, size_t n) {
        align_byte();
        while (n > 0 && bit_count >= 8) {
            *dst++ = (uint8_t)(bit_buf & 0xFF);
            bit_buf >>= 8;
            bit_count -= 8;
            --n;
        }
        if (byte_pos + n > size) return false;
        if (n > 0) {
            std::memcpy(dst, data + byte_pos, n);
            byte_pos += n;
        }
        return true;
    }
};

struct HuffTree {
    static constexpr int MAX_BITS = 15;
    int counts[MAX_BITS + 1]{};
    int offsets[MAX_BITS + 1]{};
    std::vector<int> symbols;

    bool build(const int* lengths, int num_syms) {
        std::memset(counts, 0, sizeof(counts));
        for (int i = 0; i < num_syms; ++i) {
            if (lengths[i] < 0 || lengths[i] > MAX_BITS) return false;
            if (lengths[i] > 0) counts[lengths[i]]++;
        }
        int total = 0;
        for (int b = 1; b <= MAX_BITS; ++b) {
            offsets[b] = total;
            total += counts[b];
        }
        symbols.assign((size_t)total, 0);
        int cur[MAX_BITS + 1]{};
        std::memcpy(cur, offsets, sizeof(offsets));
        for (int i = 0; i < num_syms; ++i) {
            int len = lengths[i];
            if (len > 0) symbols[(size_t)cur[len]++] = i;
        }
        return true;
    }

    bool decode(BitReader& br, int& sym) const {
        int code = 0;
        int first = 0;
        for (int len = 1; len <= MAX_BITS; ++len) {
            uint32_t bit = 0;
            if (!br.read_bits(1, bit)) return false;
            code |= (int)bit;
            int count = counts[len];
            if (code - count < first) {
                int idx = offsets[len] + (code - first);
                if (idx < 0 || (size_t)idx >= symbols.size()) return false;
                sym = symbols[(size_t)idx];
                return true;
            }
            first += count;
            first <<= 1;
            code <<= 1;
        }
        return false;
    }
};

inline bool inflate_zlib(const uint8_t* src, size_t src_len, std::vector<uint8_t>& out, size_t max_out) {
    if (!src || src_len < 6) return false;
    uint8_t cmf = src[0], flg = src[1];
    if ((cmf & 0x0F) != 8 || (cmf >> 4) > 7) return false;
    if (((uint32_t)cmf * 256u + (uint32_t)flg) % 31u != 0) return false;
    if (flg & 0x20) return false; // FDICT not supported

    BitReader br{ src + 2, src_len - 2, 0, 0, 0 };
    static constexpr int len_base[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258
    };
    static constexpr int len_extra[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static constexpr int dist_base[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,
        1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
    };
    static constexpr int dist_extra[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };
    static constexpr int cl_order[19] = {
        16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15
    };

    out.clear();
    uint32_t bfinal = 0;
    do {
        uint32_t btype = 0;
        if (!br.read_bits(1, bfinal) || !br.read_bits(2, btype)) return false;
        if (btype == 0) {
            uint8_t hdr[4]{};
            if (!br.read_bytes(hdr, 4)) return false;
            uint16_t len = read_u16_le(hdr);
            uint16_t nlen = read_u16_le(hdr + 2);
            if ((uint16_t)(len ^ 0xFFFFu) != nlen) return false;
            if (out.size() + len > max_out) return false;
            size_t old_sz = out.size();
            out.resize(old_sz + len);
            if (!br.read_bytes(out.data() + old_sz, len)) return false;
        } else if (btype == 1 || btype == 2) {
            HuffTree lit_tree, dist_tree;
            if (btype == 1) {
                int ll[288]{}, dl[32]{};
                for (int i = 0; i <= 143; ++i) ll[i] = 8;
                for (int i = 144; i <= 255; ++i) ll[i] = 9;
                for (int i = 256; i <= 279; ++i) ll[i] = 7;
                for (int i = 280; i <= 287; ++i) ll[i] = 8;
                for (int i = 0; i < 32; ++i) dl[i] = 5;
                if (!lit_tree.build(ll, 288) || !dist_tree.build(dl, 32)) return false;
            } else {
                uint32_t hlit = 0, hdist = 0, hclen = 0;
                if (!br.read_bits(5, hlit) || !br.read_bits(5, hdist) || !br.read_bits(4, hclen)) return false;
                int nlit = (int)hlit + 257;
                int ndist = (int)hdist + 1;
                int ncl = (int)hclen + 4;
                if (nlit > 286 || ndist > 30) return false;
                int cl_lens[19]{};
                for (int i = 0; i < ncl; ++i) {
                    uint32_t v = 0;
                    if (!br.read_bits(3, v)) return false;
                    cl_lens[cl_order[i]] = (int)v;
                }
                HuffTree cl_tree;
                if (!cl_tree.build(cl_lens, 19)) return false;
                int all_lens[286 + 30]{};
                int total = nlit + ndist;
                int idx = 0;
                while (idx < total) {
                    int sym = 0;
                    if (!cl_tree.decode(br, sym)) return false;
                    if (sym < 16) {
                        all_lens[idx++] = sym;
                    } else {
                        int rep = 0, val = 0;
                        uint32_t extra = 0;
                        if (sym == 16) {
                            if (idx == 0 || !br.read_bits(2, extra)) return false;
                            val = all_lens[idx - 1];
                            rep = 3 + (int)extra;
                        } else if (sym == 17) {
                            if (!br.read_bits(3, extra)) return false;
                            rep = 3 + (int)extra;
                        } else if (sym == 18) {
                            if (!br.read_bits(7, extra)) return false;
                            rep = 11 + (int)extra;
                        } else {
                            return false;
                        }
                        if (idx + rep > total) return false;
                        for (int k = 0; k < rep; ++k) all_lens[idx++] = val;
                    }
                }
                if (!lit_tree.build(all_lens, nlit) || !dist_tree.build(all_lens + nlit, ndist)) return false;
            }

            while (true) {
                int sym = 0;
                if (!lit_tree.decode(br, sym)) return false;
                if (sym < 256) {
                    if (out.size() >= max_out) return false;
                    out.push_back((uint8_t)sym);
                } else if (sym == 256) {
                    break;
                } else {
                    int lidx = sym - 257;
                    if (lidx < 0 || lidx >= 29) return false;
                    uint32_t lex = 0;
                    if (len_extra[lidx] > 0 && !br.read_bits(len_extra[lidx], lex)) return false;
                    int match_len = len_base[lidx] + (int)lex;
                    int dsym = 0;
                    if (!dist_tree.decode(br, dsym) || dsym < 0 || dsym >= 30) return false;
                    uint32_t dex = 0;
                    if (dist_extra[dsym] > 0 && !br.read_bits(dist_extra[dsym], dex)) return false;
                    size_t dist = (size_t)(dist_base[dsym] + (int)dex);
                    if (dist == 0 || dist > out.size() || out.size() + (size_t)match_len > max_out) return false;
                    for (int k = 0; k < match_len; ++k)
                        out.push_back(out[out.size() - dist]);
                }
            }
        } else {
            return false;
        }
    } while (!bfinal);
    return true;
}

inline uint8_t paeth_predictor(int a, int b, int c) {
    int p = a + b - c;
    int pa = std::abs(p - a);
    int pb = std::abs(p - b);
    int pc = std::abs(p - c);
    if (pa <= pb && pa <= pc) return (uint8_t)a;
    if (pb <= pc) return (uint8_t)b;
    return (uint8_t)c;
}

inline bool png_unfilter(const uint8_t* src, size_t src_stride, size_t row_bytes, int h, int bpp, std::vector<uint8_t>& out) {
    if (src_stride != row_bytes + 1) return false;
    out.assign((size_t)h * row_bytes, 0);
    for (int y = 0; y < h; ++y) {
        const uint8_t* in_row = src + (size_t)y * src_stride;
        uint8_t* cur = out.data() + (size_t)y * row_bytes;
        const uint8_t* prev = (y > 0) ? (out.data() + (size_t)(y - 1) * row_bytes) : nullptr;
        uint8_t ftype = in_row[0];
        const uint8_t* raw = in_row + 1;
        for (size_t i = 0; i < row_bytes; ++i) {
            uint8_t a = (i >= (size_t)bpp) ? cur[i - (size_t)bpp] : 0;
            uint8_t b = prev ? prev[i] : 0;
            uint8_t c = (prev && i >= (size_t)bpp) ? prev[i - (size_t)bpp] : 0;
            uint8_t val = raw[i];
            switch (ftype) {
                case 0: cur[i] = val; break;
                case 1: cur[i] = (uint8_t)(val + a); break;
                case 2: cur[i] = (uint8_t)(val + b); break;
                case 3: cur[i] = (uint8_t)(val + ((int)a + (int)b) / 2); break;
                case 4: cur[i] = (uint8_t)(val + paeth_predictor(a, b, c)); break;
                default: return false;
            }
        }
    }
    return true;
}

inline std::shared_ptr<Texture> decode_png(const uint8_t* data, size_t size) {
    static constexpr uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    if (size < 8 || std::memcmp(data, sig, 8) != 0) return nullptr;

    int width = 0, height = 0, bit_depth = 0, color_type = 0, interlace = 0;
    bool has_ihdr = false;
    std::vector<uint8_t> plte, trns, idat;
    size_t pos = 8;
    while (pos + 12 <= size) {
        uint32_t clen = read_u32_be(data + pos);
        const char* ctype = (const char*)(data + pos + 4);
        pos += 8;
        if ((uint64_t)pos + clen + 4 > size) return nullptr;
        const uint8_t* cdata = data + pos;
        if (std::memcmp(ctype, "IHDR", 4) == 0) {
            if (clen != 13) return nullptr;
            width = (int)read_u32_be(cdata);
            height = (int)read_u32_be(cdata + 4);
            bit_depth = cdata[8];
            color_type = cdata[9];
            if (cdata[10] != 0 || cdata[11] != 0) return nullptr;
            interlace = cdata[12];
            if (width <= 0 || height <= 0 || width > 32768 || height > 32768) return nullptr;
            if ((bit_depth != 1 && bit_depth != 2 && bit_depth != 4 && bit_depth != 8 && bit_depth != 16) ||
                (interlace != 0 && interlace != 1)) return nullptr;
            if (color_type != 0 && color_type != 2 && color_type != 3 && color_type != 4 && color_type != 6) return nullptr;
            if (bit_depth < 8 && color_type != 0 && color_type != 3) return nullptr;
            if (color_type == 3 && bit_depth == 16) return nullptr;
            has_ihdr = true;
        } else if (std::memcmp(ctype, "PLTE", 4) == 0) {
            plte.assign(cdata, cdata + clen);
        } else if (std::memcmp(ctype, "tRNS", 4) == 0) {
            trns.assign(cdata, cdata + clen);
        } else if (std::memcmp(ctype, "IDAT", 4) == 0) {
            idat.insert(idat.end(), cdata, cdata + clen);
        } else if (std::memcmp(ctype, "IEND", 4) == 0) {
            break;
        }
        pos += (size_t)clen + 4;
    }
    if (!has_ihdr || idat.empty()) return nullptr;
    if (color_type == 3 && plte.size() < 3) return nullptr;

    int channels = 1;
    if (color_type == 2) channels = 3;
    else if (color_type == 4) channels = 2;
    else if (color_type == 6) channels = 4;
    const int bpp = std::max(1, (channels * bit_depth + 7) / 8);

    const size_t full_row_bytes = ((size_t)width * (size_t)channels * (size_t)bit_depth + 7u) / 8u;
    const size_t max_raw = (size_t)height * (full_row_bytes + 16u) + 64u;
    std::vector<uint8_t> raw;
    if (!inflate_zlib(idat.data(), idat.size(), raw, max_raw)) return nullptr;

    auto tex = std::make_shared<Texture>();
    tex->width = width;
    tex->height = height;
    tex->pixels.resize((size_t)width * (size_t)height, 0);
    std::vector<uint8_t> alpha_buf((size_t)width * (size_t)height, 255);
    bool any_alpha = false;

    auto emit_sample = [&](int x, int y, const uint8_t* row_ptr, int px_idx) {
        uint8_t r = 0, g = 0, b = 0, a = 255;
        if (bit_depth < 8) {
            const int bit_pos = px_idx * bit_depth;
            const int shift = 8 - bit_depth - (bit_pos & 7);
            const uint8_t mask = (uint8_t)((1u << bit_depth) - 1u);
            const uint8_t val = (row_ptr[bit_pos >> 3] >> shift) & mask;
            if (color_type == 0) {
                r = g = b = (uint8_t)((int)val * 255 / (int)mask);
                if (trns.size() >= 2 && val == trns[1]) a = 0;
            } else {
                size_t pidx = (size_t)val * 3;
                if (pidx + 2 < plte.size()) { r = plte[pidx]; g = plte[pidx + 1]; b = plte[pidx + 2]; }
                if (val < trns.size()) a = trns[val];
            }
        } else {
            const int step = bit_depth / 8;
            const uint8_t* px = row_ptr + (size_t)px_idx * (size_t)bpp;
            if (color_type == 0) {
                r = g = b = px[0];
                if (trns.size() >= 2 && step == 1 && px[0] == trns[1]) a = 0;
            } else if (color_type == 2) {
                r = px[0]; g = px[step]; b = px[2 * step];
                if (trns.size() >= 6 && step == 1 && r == trns[1] && g == trns[3] && b == trns[5]) a = 0;
            } else if (color_type == 3) {
                size_t pidx = (size_t)px[0] * 3;
                if (pidx + 2 < plte.size()) { r = plte[pidx]; g = plte[pidx + 1]; b = plte[pidx + 2]; }
                if (px[0] < trns.size()) a = trns[px[0]];
            } else if (color_type == 4) {
                r = g = b = px[0];
                a = px[step];
            } else if (color_type == 6) {
                r = px[0]; g = px[step]; b = px[2 * step]; a = px[3 * step];
            }
        }
        size_t idx = (size_t)y * (size_t)width + (size_t)x;
        tex->pixels[idx] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        alpha_buf[idx] = a;
        if (a < 255) any_alpha = true;
    };

    if (interlace == 0) {
        const size_t stride = full_row_bytes + 1u;
        if (raw.size() < stride * (size_t)height) return nullptr;
        std::vector<uint8_t> unfilt;
        if (!png_unfilter(raw.data(), stride, full_row_bytes, height, bpp, unfilt)) return nullptr;
        for (int y = 0; y < height; ++y) {
            const uint8_t* rptr = unfilt.data() + (size_t)y * full_row_bytes;
            for (int x = 0; x < width; ++x)
                emit_sample(x, y, rptr, x);
        }
    } else {
        static constexpr int x0[7] = { 0, 4, 0, 2, 0, 1, 0 };
        static constexpr int y0[7] = { 0, 0, 4, 0, 2, 0, 1 };
        static constexpr int xs[7] = { 8, 8, 4, 4, 2, 2, 1 };
        static constexpr int ys[7] = { 8, 8, 8, 4, 4, 2, 2 };
        size_t offset = 0;
        for (int p = 0; p < 7; ++p) {
            int pw = (width - x0[p] + xs[p] - 1) / xs[p];
            int ph = (height - y0[p] + ys[p] - 1) / ys[p];
            if (pw <= 0 || ph <= 0) continue;
            size_t prow_bytes = ((size_t)pw * (size_t)channels * (size_t)bit_depth + 7u) / 8u;
            size_t stride = prow_bytes + 1u;
            size_t pass_bytes = stride * (size_t)ph;
            if (offset + pass_bytes > raw.size()) return nullptr;
            std::vector<uint8_t> unfilt;
            if (!png_unfilter(raw.data() + offset, stride, prow_bytes, ph, bpp, unfilt)) return nullptr;
            offset += pass_bytes;
            for (int py = 0; py < ph; ++py) {
                const uint8_t* rptr = unfilt.data() + (size_t)py * prow_bytes;
                for (int px = 0; px < pw; ++px)
                    emit_sample(x0[p] + px * xs[p], y0[p] + py * ys[p], rptr, px);
            }
        }
    }

    if (any_alpha) {
        tex->alpha = std::move(alpha_buf);
        tex->has_alpha = true;
    }
    return tex;
}

inline std::shared_ptr<Texture> decode_bmp(const uint8_t* data, size_t size) {
    if (size < 54 || data[0] != 'B' || data[1] != 'M') return nullptr;
    uint32_t data_off = read_u32_le(data + 10);
    uint32_t dib_size = read_u32_le(data + 14);
    if (dib_size < 40 || data_off > size) return nullptr;
    int32_t w = read_i32_le(data + 18);
    int32_t h_raw = read_i32_le(data + 22);
    uint16_t planes = read_u16_le(data + 26);
    uint16_t bpp = read_u16_le(data + 28);
    uint32_t comp = read_u32_le(data + 30);
    bool top_down = h_raw < 0;
    int32_t h = top_down ? -h_raw : h_raw;
    if (w <= 0 || h <= 0 || w > 32768 || h > 32768 || planes != 1) return nullptr;
    if ((bpp != 24 && bpp != 32) || (comp != 0 && !(bpp == 32 && comp == 3))) return nullptr;

    size_t row_bytes = (((size_t)w * (size_t)(bpp / 8) + 3u) / 4u) * 4u;
    if ((uint64_t)data_off + (uint64_t)row_bytes * (uint64_t)h > size) return nullptr;

    auto tex = std::make_shared<Texture>();
    tex->width = w;
    tex->height = h;
    tex->pixels.resize((size_t)w * (size_t)h);
    std::vector<uint8_t> alpha_buf((size_t)w * (size_t)h, 255);
    bool any_alpha = false;
    const int ch = bpp / 8;

    for (int y = 0; y < h; ++y) {
        int dst_y = top_down ? y : (h - 1 - y);
        const uint8_t* row = data + data_off + (size_t)y * row_bytes;
        for (int x = 0; x < w; ++x) {
            uint8_t b = row[(size_t)x * ch + 0];
            uint8_t g = row[(size_t)x * ch + 1];
            uint8_t r = row[(size_t)x * ch + 2];
            uint8_t a = (ch == 4) ? row[(size_t)x * ch + 3] : 255;
            size_t idx = (size_t)dst_y * (size_t)w + (size_t)x;
            tex->pixels[idx] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
            alpha_buf[idx] = a;
            if (a < 255) any_alpha = true;
        }
    }
    if (any_alpha) {
        tex->alpha = std::move(alpha_buf);
        tex->has_alpha = true;
    }
    return tex;
}

inline std::shared_ptr<Texture> decode_tga(const uint8_t* data, size_t size) {
    if (size < 18) return nullptr;
    uint8_t id_len = data[0];
    uint8_t cmap_type = data[1];
    uint8_t img_type = data[2];
    uint16_t cmap_len = read_u16_le(data + 5);
    uint8_t cmap_bpp = data[7];
    int w = (int)read_u16_le(data + 12);
    int h = (int)read_u16_le(data + 14);
    int bpp = data[16];
    uint8_t desc = data[17];
    if (w <= 0 || h <= 0 || w > 32768 || h > 32768) return nullptr;
    if (img_type != 2 && img_type != 3 && img_type != 10 && img_type != 11) return nullptr;
    if (bpp != 8 && bpp != 24 && bpp != 32) return nullptr;

    size_t pos = 18 + (size_t)id_len;
    if (cmap_type == 1) pos += (size_t)cmap_len * (size_t)((cmap_bpp + 7) / 8);
    if (pos >= size) return nullptr;

    const size_t count = (size_t)w * (size_t)h;
    const int ch = bpp / 8;
    const bool rle = (img_type == 10 || img_type == 11);
    const bool top_down = (desc & 0x20) != 0;

    auto tex = std::make_shared<Texture>();
    tex->width = w;
    tex->height = h;
    tex->pixels.resize(count);
    std::vector<uint8_t> alpha_buf(count, 255);
    bool any_alpha = false;

    auto write_px = [&](size_t idx, const uint8_t* px) {
        int x = (int)(idx % (size_t)w);
        int y = (int)(idx / (size_t)w);
        int dst_y = top_down ? y : (h - 1 - y);
        size_t di = (size_t)dst_y * (size_t)w + (size_t)x;
        uint8_t r = 0, g = 0, b = 0, a = 255;
        if (ch == 1) { r = g = b = px[0]; }
        else { b = px[0]; g = px[1]; r = px[2]; if (ch == 4) a = px[3]; }
        tex->pixels[di] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        alpha_buf[di] = a;
        if (a < 255) any_alpha = true;
    };

    if (!rle) {
        if (pos + count * (size_t)ch > size) return nullptr;
        for (size_t i = 0; i < count; ++i)
            write_px(i, data + pos + i * (size_t)ch);
    } else {
        size_t idx = 0;
        while (idx < count) {
            if (pos >= size) return nullptr;
            uint8_t hdr = data[pos++];
            size_t run = (size_t)(hdr & 0x7F) + 1;
            if (idx + run > count) return nullptr;
            if (hdr & 0x80) {
                if (pos + (size_t)ch > size) return nullptr;
                for (size_t k = 0; k < run; ++k) write_px(idx++, data + pos);
                pos += (size_t)ch;
            } else {
                if (pos + run * (size_t)ch > size) return nullptr;
                for (size_t k = 0; k < run; ++k) {
                    write_px(idx++, data + pos);
                    pos += (size_t)ch;
                }
            }
        }
    }
    if (any_alpha) {
        tex->alpha = std::move(alpha_buf);
        tex->has_alpha = true;
    }
    return tex;
}

} // namespace detail

std::shared_ptr<Texture>
Texture::LoadFromMemory(const uint8_t* data, size_t size) {
    if (!data || size < 4) return nullptr;
    if (size >= 8 && data[0] == 137 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G')
        return detail::decode_png(data, size);
    if (data[0] == 'B' && data[1] == 'M')
        return detail::decode_bmp(data, size);
    if (data[0] == 'P' && (data[1] == '2' || data[1] == '3' || data[1] == '5' || data[1] == '6')) {
        // Netpbm from memory: write or parse via temp? Parse directly in-memory for P5/P6/P2/P3.
        const char* p = (const char*)data;
        const char* end = p + size;
        auto is_sp = [](char c) { return c == ' ' || (c >= '\t' && c <= '\r'); };
        auto read_num = [&](int limit, int& val) -> bool {
            while (p < end && (is_sp(*p) || *p == '#')) {
                if (*p == '#') while (p < end && *p != '\n' && *p != '\r') ++p;
                else ++p;
            }
            if (p >= end || *p < '0' || *p > '9') return false;
            val = 0;
            while (p < end && *p >= '0' && *p <= '9') {
                val = val * 10 + (*p++ - '0');
                if (val > limit) return false;
            }
            return true;
        };
        char kind = p[1];
        p += 2;
        if (p >= end || !is_sp(*p)) return nullptr;
        int w = 0, h = 0, maxval = 0;
        if (!read_num(32768, w) || !w || !read_num(32768, h) || !h || !read_num(65535, maxval) || !maxval)
            return nullptr;
        int channels = (kind == '2' || kind == '5') ? 1 : 3;
        bool binary = (kind == '5' || kind == '6');
        if (binary) {
            if (p >= end || !is_sp(*p)) return nullptr;
            if (*p == '\r' && p + 1 < end && p[1] == '\n') p += 2;
            else ++p;
        }
        auto tex = std::make_shared<Texture>();
        tex->width = w;
        tex->height = h;
        tex->pixels.reserve((size_t)w * (size_t)h);
        int bytes = maxval > 255 ? 2 : 1;
        for (int i = 0; i < w * h; ++i) {
            int rgb[3]{};
            for (int c = 0; c < channels; ++c) {
                int s = 0;
                if (binary) {
                    if (p + bytes > end) return nullptr;
                    s = (uint8_t)*p++;
                    if (bytes == 2) s = (s << 8) | (uint8_t)*p++;
                    if (s > maxval) return nullptr;
                } else if (!read_num(maxval, s)) return nullptr;
                rgb[c] = s * 255 / maxval;
            }
            if (channels == 1) rgb[1] = rgb[2] = rgb[0];
            tex->pixels.push_back(pack_color(Vec3(rgb[0], rgb[1], rgb[2])));
        }
        return tex;
    }
    return detail::decode_tga(data, size);
}

std::shared_ptr<Texture>
Texture::Load(const char* path) {
    if (!path) return nullptr;
    detail::File fp(fopen(path, "rb"));
    if (!fp) return nullptr;
    if (fseek(fp.get(), 0, SEEK_END) != 0) return nullptr;
    long sz = ftell(fp.get());
    if (sz <= 0 || sz > 256L * 1024L * 1024L) return nullptr;
    rewind(fp.get());
    std::vector<uint8_t> buf((size_t)sz);
    if (fread(buf.data(), 1, buf.size(), fp.get()) != buf.size()) return nullptr;
    return LoadFromMemory(buf.data(), buf.size());
}

// ── OBJ + MTL loader ─────────────────────────────────────────────
//  Parses Wavefront .obj files with optional .mtl material library.
//  - Handles v/vt/vn and fan-triangulated faces, o/g grouping, mtllib / usemtl
//  - MTL: newmtl, Ka, Kd, Ks, Ns
//  - Returns one Mesh per (o/g) × (usemtl) combination.
//  - Vertex indices: 1-based → 0-based, negative = relative.
//
//  Usage:
//    auto meshes = Mesh::LoadOBJ("model.obj");
//    ID id = renderer.add_meshes(meshes);
//
struct MtlEntry {
    std::string name;
    Vec3 diffuse = Vec3(200, 200, 200);
    Material mat = Material{ 0.4f, 0.8f, 0.3f };
    bool has_ka = false, has_kd = false, has_ks = false, has_ns = false;
    bool has_ke = false, has_pm = false, has_pr = false;
    bool nearest_mag = false;
    std::string map_kd, map_bump, map_d, map_ke;
};

static bool
read_line_dynamic(FILE* fp, std::string& out) {
    out.clear();
    char buf[1024];
    bool any = false;
    while (fgets(buf, sizeof(buf), fp)) {
        any = true;
        out.append(buf);
        if (!out.empty() && out.back() == '\n')
            break;
    }
    return any;
}

static std::string
trim_ws_and_comment(const char* p) {
    while (*p == ' ' || *p == '\t') ++p;
    const char* end = p;
    while (*end && *end != '\r' && *end != '\n' && *end != '#') ++end;
    while (end > p && (end[-1] == ' ' || end[-1] == '\t')) --end;
    return std::string(p, (size_t)(end - p));
}

// Parse exactly one numeric component, leaving any optional components to the caller.
static bool
obj_float(const char*& p, float& value) {
    char* end = nullptr;
    value = std::strtof(p, &end);
    if (end == p || (*end && !std::strchr(" \t\r\n#", *end))) return false;
    p = end;
    // Keep this check effective even in builds using -ffast-math.
    return (std::bit_cast<uint32_t>(value) & 0x7f800000u) != 0x7f800000u;
}

static bool
obj_float3(const char* p, float& x, float& y, float& z) {
    return obj_float(p, x) && obj_float(p, y) && obj_float(p, z);
}

static std::string
mtl_map_path(const char* p) {
    std::string s = trim_ws_and_comment(p);
    // If MTL map line includes flags (e.g. -bm 1.0 tex.png), keep the trailing path token.
    if (!s.empty() && s[0] == '-') {
        auto sp = s.find_last_of(" \t");
        if (sp != std::string::npos) s = s.substr(sp + 1);
    }
    for (char& ch : s) if (ch == '\\') ch = '/';
    return s;
}

static bool
kw_ieq(const char* kw, size_t kw_len, const char* target) {
    size_t tlen = std::strlen(target);
    if (kw_len != tlen) return false;
    for (size_t i = 0; i < kw_len; ++i) {
        char a = (kw[i] >= 'A' && kw[i] <= 'Z') ? (char)(kw[i] + 32) : kw[i];
        char b = (target[i] >= 'A' && target[i] <= 'Z') ? (char)(target[i] + 32) : target[i];
        if (a != b) return false;
    }
    return true;
}

// ── Parse a .mtl file ──────────────────────────────────────────
static std::vector<MtlEntry>
load_mtl(const char* path) {
    std::vector<MtlEntry> result;
    detail::File fp(fopen(path, "r"));
    if (!fp) return result;

    std::string line;
    MtlEntry cur;
    std::string cur_name;

    auto flush = [&]() {
        if (!cur_name.empty()) {
            cur.name = cur_name;
            result.push_back(cur);
            cur_name.clear();
        }
    };

    while (read_line_dynamic(fp.get(), line)) {
        const char* p = line.c_str();
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '\0' || *p == '\r' || *p == '\n' || *p == '#') continue;

        const char* kw = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') ++p;
        const size_t kw_len = (size_t)(p - kw);

        if (kw_len == 6 && strncmp(kw, "newmtl", 6) == 0) {
            flush();
            cur_name = trim_ws_and_comment(p);
            cur = MtlEntry();
        } else if (kw_len == 2 && strncmp(kw, "Ka", 2) == 0) {
            float r, g, b;
            if (obj_float3(p, r, g, b)) {
                cur.mat.k_ambient = (float)(((double)r + g + b) / 3.0);
                cur.has_ka = true;
            }
        } else if (kw_len == 2 && strncmp(kw, "Kd", 2) == 0) {
            float r, g, b;
            if (obj_float3(p, r, g, b)) {
                auto channel = [](float x) { return (int)(std::clamp(x, 0.0f, 1.0f) * 255.0f + 0.5f); };
                cur.diffuse = Vec3(channel(r), channel(g), channel(b));
                cur.has_kd = true;
            }
        } else if (kw_len == 2 && strncmp(kw, "Ks", 2) == 0) {
            float r, g, b;
            if (obj_float3(p, r, g, b)) {
                cur.mat.k_specular = (float)(((double)r + g + b) / 3.0);
                cur.has_ks = true;
            }
        } else if (kw_len == 2 && strncmp(kw, "Ns", 2) == 0) {
            float ns;
            if (obj_float(p, ns)) {
                cur.mat.ns = ns;
                cur.has_ns = true;
            }
        } else if (kw_len == 2 && strncmp(kw, "Ke", 2) == 0) {
            float r, g, b;
            if (obj_float3(p, r, g, b)) {
                cur.mat.emissive_r = std::max(0.0f, r);
                cur.mat.emissive_g = std::max(0.0f, g);
                cur.mat.emissive_b = std::max(0.0f, b);
                cur.mat.emissive_strength = (r > 0.0f || g > 0.0f || b > 0.0f) ? 1.0f : 0.0f;
                cur.has_ke = true;
            }
        } else if (kw_len == 2 && strncmp(kw, "Pm", 2) == 0) {
            float pm;
            if (obj_float(p, pm)) {
                cur.mat.metallic = std::clamp(pm, 0.0f, 1.0f);
                cur.mat.pbr = true;
                cur.has_pm = true;
            }
        } else if (kw_len == 2 && strncmp(kw, "Pr", 2) == 0) {
            float pr;
            if (obj_float(p, pr)) {
                cur.mat.roughness = std::clamp(pr, 0.045f, 1.0f);
                cur.mat.pbr = true;
                cur.has_pr = true;
            }
        } else if (kw_ieq(kw, kw_len, "map_Kd")) {
            cur.map_kd = mtl_map_path(p);
        } else if (kw_ieq(kw, kw_len, "map_Bump") || kw_ieq(kw, kw_len, "bump")) {
            cur.map_bump = mtl_map_path(p);
        } else if (kw_ieq(kw, kw_len, "map_d")) {
            cur.map_d = mtl_map_path(p);
        } else if (kw_ieq(kw, kw_len, "map_Ke")) {
            cur.map_ke = mtl_map_path(p);
        } else if (kw_ieq(kw, kw_len, "interpolateMode")) {
            std::string mode = trim_ws_and_comment(p);
            if (mode.find("NEAREST") != std::string::npos) cur.nearest_mag = true;
        }
    }
    flush();
    return result;
}

// Valid OBJ indices are nonzero and resolve relative to the current attribute count.
static bool
obj_read_index(const char*& p, size_t count, int& out) {
    const bool negative = *p == '-';
    if (negative || *p == '+') ++p;
    int value = 0;
    while (*p >= '0' && *p <= '9') {
        const int digit = *p++ - '0';
        if (value > (INT32_MAX - digit) / 10) return false;
        value = value * 10 + digit;
    }
    if (value == 0 || (size_t)value > count || count > INT32_MAX) return false;
    out = negative ? (int)count - value : value - 1;
    return true;
}

static std::string
obj_dir(const char* path) {
    std::string p(path);
    auto pos = p.find_last_of("/\\");
    if (pos != std::string::npos)
        p.resize(pos + 1);
    else
        p.clear();
    return p;
}

static const MtlEntry*
obj_find_mtl(const std::vector<MtlEntry>& lib, const std::string& name) {
    for (auto& e : lib)
        if (e.name == name) return &e;
    return nullptr;
}

std::vector<Mesh>
Mesh::LoadOBJ(const char* path, const std::vector<Vec3>& colors, const Material& material) {
    std::vector<Mesh> result;
    if (!path) return result;
    detail::File fp(fopen(path, "r"));
    if (!fp) return result;

    // ── Pass 1: load referenced .mtl files ──────────────────────
    std::vector<MtlEntry> mtl_lib;
    std::string base = obj_dir(path);
    std::string line;
    {
        while (read_line_dynamic(fp.get(), line)) {
            const char* p = line.c_str();
            while (*p == ' ' || *p == '\t') ++p;
            if (strncmp(p, "mtllib", 6) == 0 && (p[6] == ' ' || p[6] == '\t')) {
                std::string mtl_rel = trim_ws_and_comment(p + 6);
                if (!mtl_rel.empty()) {
                    auto loaded = load_mtl((base + mtl_rel).c_str());
                    mtl_lib.insert(mtl_lib.end(), loaded.begin(), loaded.end());
                }
            }
        }
    }
    rewind(fp.get());

    // ── Pass 2: parse geometry ─────────────────────────────────
    std::vector<Vec4> verts;
    verts.reserve(4096);
    std::vector<Vec2f> texcoords;
    texcoords.reserve(4096);
    std::vector<Vec4> vnorms;
    vnorms.reserve(4096);
    struct Corner {
        int v = -1, vt = -1, vn = -1;
        bool operator==(const Corner&) const = default;
    };
    struct CornerHash {
        size_t operator()(const Corner& c) const {
            size_t h = (size_t)c.v;
            h ^= (size_t)c.vt + 0x9e3779b9u + (h << 6) + (h >> 2);
            return h ^ ((size_t)c.vn + 0x9e3779b9u + (h << 6) + (h >> 2));
        }
    };
    // A position can have several hard normals or UV seams. Do not average them.
    std::unordered_map<Corner, int, CornerHash> remap;
    std::vector<Corner> face;
    Mesh mesh;
    bool mesh_has_vn = false, missing_vn = false;
    auto emit = [&](const Corner& c) {
        auto [it, inserted] = remap.try_emplace(c, (int)mesh.vertices.size());
        if (inserted) {
            mesh.vertices.push_back(verts[(size_t)c.v]);
            mesh_has_vn |= c.vn >= 0;
            missing_vn |= c.vn < 0;
        }
        if (c.vt >= 0 || !mesh.uvs.empty()) {
            if (mesh.uvs.empty()) mesh.uvs.resize(mesh.indices.size());
            mesh.uvs.push_back(c.vt >= 0 ? texcoords[(size_t)c.vt] : Vec2f{});
        }
        mesh.indices.push_back(it->second);
    };

    const Vec3 default_color = colors.empty() ? Vec3(200, 200, 200) : colors.front();
    Vec3 cur_color = default_color;
    Material cur_mat = material;
    std::shared_ptr<Texture> cur_tex, cur_normal_map, cur_emissive_map;
    std::unordered_map<std::string, std::shared_ptr<Texture>> tex_cache;
    auto load_cached_tex = [&](const std::string& rel) -> std::shared_ptr<Texture> {
        if (rel.empty()) return nullptr;
        auto it = tex_cache.find(rel);
        if (it != tex_cache.end()) return it->second;
        auto t = Texture::Load((base + rel).c_str());
        if (!t) t = Texture::Load(rel.c_str());
        tex_cache[rel] = t;
        return t;
    };
    std::unordered_map<std::string, std::shared_ptr<Texture>> bump_cache;
    auto load_cached_bump = [&](const std::string& rel) -> std::shared_ptr<Texture> {
        if (rel.empty()) return nullptr;
        auto it = bump_cache.find(rel);
        if (it != bump_cache.end()) return it->second;
        auto raw = load_cached_tex(rel);
        if (!raw || raw->empty()) { bump_cache[rel] = nullptr; return nullptr; }
        bool grayscale = true;
        const size_t step = std::max<size_t>(1, raw->pixels.size() / 256);
        for (size_t i = 0; i < raw->pixels.size(); i += step) {
            Color c = raw->pixels[i];
            if (((c >> 16) & 0xFF) != ((c >> 8) & 0xFF) || ((c >> 8) & 0xFF) != (c & 0xFF)) {
                grayscale = false;
                break;
            }
        }
        if (grayscale) {
            std::vector<float> h(raw->pixels.size());
            for (size_t i = 0; i < raw->pixels.size(); ++i)
                h[i] = (float)(raw->pixels[i] & 0xFF) / 255.0f;
            auto nm = Texture::NormalMapFromHeight(h, raw->width, raw->height, 2.5f);
            if (nm) nm->is_linear_data = true;
            bump_cache[rel] = nm;
            return nm;
        }
        raw->is_linear_data = true;
        bump_cache[rel] = raw;
        return raw;
    };
    auto flush = [&]() {
        if (mesh.indices.empty()) return;
        mesh.colors.assign(mesh.indices.size(), cur_color);
        mesh.material = cur_mat;
        mesh.texture = cur_tex;
        mesh.normal_map = cur_normal_map;
        mesh.emissive_map = cur_emissive_map;
        if (mesh_has_vn) {
            if (missing_vn) mesh.compute_smooth_normals();
            else mesh.normals.resize(mesh.vertices.size());
            for (const auto& [corner, index] : remap)
                if (corner.vn >= 0) mesh.normals[(size_t)index] = vnorms[(size_t)corner.vn];
        }
        if (mesh.normal_map && mesh.tangents.size() != mesh.vertices.size())
            mesh.compute_tangents();
        remap.clear();
        mesh_has_vn = missing_vn = false;

        // centroid
        Vec4 c{ 0, 0, 0, 0 };
        for (auto& v : mesh.vertices) c = c + v;
        if (!mesh.vertices.empty())
            c = c * (1.0f / (float)mesh.vertices.size());
        c.w = 1;
        mesh.center = c;

        float r = 0;
        for (auto& v : mesh.vertices) {
            float dx = v.x - c.x, dy = v.y - c.y, dz = v.z - c.z;
            float d = sqrtf(dx * dx + dy * dy + dz * dz);
            if (d > r) r = d;
        }
        mesh.bounding_radius = r;

        result.push_back(std::move(mesh));
        mesh = Mesh{};
    };

    while (read_line_dynamic(fp.get(), line)) {
        const char* p = line.c_str();
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '\0' || *p == '\r' || *p == '\n' || *p == '#') continue;

        const char* kw = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') ++p;
        const size_t kw_len = (size_t)(p - kw);

        if (kw_len == 1 && kw[0] == 'v') {
            float x, y, z;
            if (!obj_float3(p, x, y, z)) return {};
            verts.push_back({ x, y, z, 1 });
        } else if (kw_len == 2 && kw[0] == 'v' && kw[1] == 't') {
            float u = 0.0f, v = 0.0f;
            if (!obj_float(p, u)) return {};
            while (*p == ' ' || *p == '\t') ++p;
            if (*p && !std::strchr("\r\n#", *p) && !obj_float(p, v)) return {};
            texcoords.push_back({ u, 1.0f - v });
        } else if (kw_len == 2 && kw[0] == 'v' && kw[1] == 'n') {
            float nx = 0.0f, ny = 0.0f, nz = 0.0f;
            if (!obj_float3(p, nx, ny, nz)) return {};
            const float scale = std::max({ fabsf(nx), fabsf(ny), fabsf(nz) });
            Vec4 nrm(nx, ny, nz, 0.0f);
            if (scale > 0.0f) {
                nrm = nrm / scale;
                nrm.normalize();
            }
            vnorms.push_back(nrm);
        } else if (kw_len == 6 && strncmp(kw, "usemtl", 6) == 0) {
            flush();
            cur_color = default_color;
            cur_mat = material;
            cur_tex.reset();
            cur_normal_map.reset();
            cur_emissive_map.reset();
            std::string name = trim_ws_and_comment(p);
            auto* entry = obj_find_mtl(mtl_lib, name);
            if (entry) {
                if (entry->has_kd) cur_color = entry->diffuse;
                if (entry->has_ka) cur_mat.k_ambient = entry->mat.k_ambient;
                if (entry->has_ks) cur_mat.k_specular = entry->mat.k_specular;
                if (entry->has_ns) cur_mat.ns = entry->mat.ns;
                if (entry->has_ke) {
                    cur_mat.emissive_r = entry->mat.emissive_r;
                    cur_mat.emissive_g = entry->mat.emissive_g;
                    cur_mat.emissive_b = entry->mat.emissive_b;
                    cur_mat.emissive_strength = entry->mat.emissive_strength;
                }
                if (entry->has_pm) { cur_mat.metallic = entry->mat.metallic; cur_mat.pbr = true; }
                if (entry->has_pr) { cur_mat.roughness = entry->mat.roughness; cur_mat.pbr = true; }
                const std::string kd_key = entry->map_kd + "|" + entry->map_d + "|" + (entry->nearest_mag ? "N" : "L");
                auto cached = tex_cache.find(kd_key);
                if (cached != tex_cache.end()) {
                    cur_tex = cached->second;
                } else {
                    auto base_tex = load_cached_tex(entry->map_kd);
                    if (base_tex) {
                        if ((!entry->map_d.empty() && !base_tex->has_alpha) || entry->nearest_mag) {
                            auto copy_tex = std::make_shared<Texture>(*base_tex);
                            if (entry->nearest_mag) {
                                copy_tex->mag_nearest = true;
                                copy_tex->alpha_nearest = true;
                            }
                            if (!entry->map_d.empty() && !copy_tex->has_alpha) {
                                auto mask = load_cached_tex(entry->map_d);
                                if (mask && mask->width == copy_tex->width && mask->height == copy_tex->height) {
                                    copy_tex->alpha.resize(copy_tex->pixels.size());
                                    for (size_t i = 0; i < copy_tex->pixels.size(); ++i)
                                        copy_tex->alpha[i] = (uint8_t)((mask->pixels[i] >> 16) & 0xFF);
                                    copy_tex->has_alpha = true;
                                }
                            }
                            cur_tex = copy_tex;
                        } else {
                            cur_tex = base_tex;
                        }
                    }
                    tex_cache[kd_key] = cur_tex;
                }
                cur_normal_map = load_cached_bump(entry->map_bump);
                cur_emissive_map = load_cached_tex(entry->map_ke);
            }
        } else if (kw_len == 1 && (kw[0] == 'o' || kw[0] == 'g')) {
            flush();
        } else if (kw_len == 1 && kw[0] == 'f') {
            // Validate the whole polygon before emitting anything: a bad corner
            // must not turn a malformed quad into an unrelated triangle.
            face.clear();
            bool valid = true;
            while (*p) {
                while (*p == ' ' || *p == '\t') ++p;
                if (!*p || std::strchr("\r\n#", *p)) break;
                Corner c;
                valid = obj_read_index(p, verts.size(), c.v);
                if (valid && *p == '/') {
                    ++p;
                    if (*p != '/') valid = obj_read_index(p, texcoords.size(), c.vt);
                    if (valid && *p == '/') {
                        ++p;
                        valid = obj_read_index(p, vnorms.size(), c.vn);
                        if (valid && vnorms[(size_t)c.vn].dot3(vnorms[(size_t)c.vn]) == 0.0f)
                            c.vn = -1; // A zero vector cannot define a normal.
                    }
                }
                if (!valid || (*p && !std::strchr(" \t\r\n#", *p))) {
                    valid = false;
                    break;
                }
                face.push_back(c);
            }
            if (!valid || face.size() < 3) continue;
            if (face.size() - 2 > (INT32_MAX - mesh.indices.size()) / 3) return {};

            // Reverse each fan triangle for the renderer's winding convention.
            for (size_t k = 1; k + 1 < face.size(); ++k) {
                emit(face[0]);
                emit(face[k + 1]);
                emit(face[k]);
            }
        }
    }
    flush();
    return result;
}

// ── glTF 2.0 (.gltf / .glb) loader ──────────────────────────────
namespace detail {

struct JsonVal {
    enum Type { Null, Bool, Num, Str, Arr, Obj };
    Type type = Null;
    bool b = false;
    double num = 0.0;
    std::string str;
    std::vector<JsonVal> arr;
    std::unordered_map<std::string, JsonVal> obj;

    const JsonVal* get(const char* key) const {
        if (type != Obj) return nullptr;
        auto it = obj.find(key);
        return it == obj.end() ? nullptr : &it->second;
    }
    double as_num(double def = 0.0) const { return type == Num ? num : def; }
    int as_int(int def = 0) const { return type == Num ? (int)num : def; }
    bool as_bool(bool def = false) const { return type == Bool ? b : def; }
    const std::string& as_str() const {
        static const std::string empty;
        return type == Str ? str : empty;
    }
};

struct JsonParser {
    const char* p = nullptr;
    const char* end = nullptr;

    void skip_ws() {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    }
    bool parse_str(std::string& out) {
        if (p >= end || *p != '"') return false;
        ++p;
        out.clear();
        while (p < end) {
            char c = *p++;
            if (c == '"') return true;
            if (c == '\\') {
                if (p >= end) return false;
                char e = *p++;
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (p + 4 > end) return false;
                        uint32_t cp = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = p[i];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= (uint32_t)(h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= (uint32_t)(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') cp |= (uint32_t)(h - 'A' + 10);
                            else return false;
                        }
                        p += 4;
                        if (cp < 0x80) out.push_back((char)cp);
                        else if (cp < 0x800) {
                            out.push_back((char)(0xC0 | (cp >> 6)));
                            out.push_back((char)(0x80 | (cp & 0x3F)));
                        } else {
                            out.push_back((char)(0xE0 | (cp >> 12)));
                            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                            out.push_back((char)(0x80 | (cp & 0x3F)));
                        }
                        break;
                    }
                    default: return false;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parse_val(JsonVal& out, int depth = 0) {
        if (depth > 64) return false;
        skip_ws();
        if (p >= end) return false;
        char c = *p;
        if (c == '"') {
            out = JsonVal{};
            out.type = JsonVal::Str;
            return parse_str(out.str);
        }
        if (c == '{') {
            ++p;
            out = JsonVal{};
            out.type = JsonVal::Obj;
            skip_ws();
            if (p < end && *p == '}') { ++p; return true; }
            while (p < end) {
                skip_ws();
                std::string key;
                if (!parse_str(key)) return false;
                skip_ws();
                if (p >= end || *p != ':') return false;
                ++p;
                JsonVal val;
                if (!parse_val(val, depth + 1)) return false;
                out.obj.emplace(std::move(key), std::move(val));
                skip_ws();
                if (p < end && *p == ',') { ++p; continue; }
                if (p < end && *p == '}') { ++p; return true; }
                return false;
            }
            return false;
        }
        if (c == '[') {
            ++p;
            out = JsonVal{};
            out.type = JsonVal::Arr;
            skip_ws();
            if (p < end && *p == ']') { ++p; return true; }
            while (p < end) {
                JsonVal val;
                if (!parse_val(val, depth + 1)) return false;
                out.arr.push_back(std::move(val));
                skip_ws();
                if (p < end && *p == ',') { ++p; continue; }
                if (p < end && *p == ']') { ++p; return true; }
                return false;
            }
            return false;
        }
        if (c == 't' && p + 4 <= end && std::memcmp(p, "true", 4) == 0) {
            p += 4; out = JsonVal{}; out.type = JsonVal::Bool; out.b = true; return true;
        }
        if (c == 'f' && p + 5 <= end && std::memcmp(p, "false", 5) == 0) {
            p += 5; out = JsonVal{}; out.type = JsonVal::Bool; out.b = false; return true;
        }
        if (c == 'n' && p + 4 <= end && std::memcmp(p, "null", 4) == 0) {
            p += 4; out = JsonVal{}; out.type = JsonVal::Null; return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            char* num_end = nullptr;
            double v = std::strtod(p, &num_end);
            if (num_end == p || num_end > end || !std::isfinite(v)) return false;
            p = num_end;
            out = JsonVal{};
            out.type = JsonVal::Num;
            out.num = v;
            return true;
        }
        return false;
    }
};

inline bool read_file_bytes(const char* path, std::vector<uint8_t>& out) {
    if (!path) return false;
    File fp(fopen(path, "rb"));
    if (!fp) return false;
    if (fseek(fp.get(), 0, SEEK_END) != 0) return false;
    long sz = ftell(fp.get());
    if (sz < 0 || sz > 512L * 1024L * 1024L) return false;
    rewind(fp.get());
    out.resize((size_t)sz);
    return sz == 0 || fread(out.data(), 1, out.size(), fp.get()) == out.size();
}

inline bool decode_base64(const char* s, size_t len, std::vector<uint8_t>& out) {
    auto b64_val = [](unsigned char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    out.clear();
    out.reserve((len * 3) / 4);
    uint32_t buf = 0;
    int bits = 0;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c == '=') break;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        int v = b64_val(c);
        if (v < 0) return false;
        buf = (buf << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back((uint8_t)((buf >> bits) & 0xFF));
        }
    }
    return true;
}

inline bool decode_data_uri(const std::string& uri, std::vector<uint8_t>& out) {
    if (uri.compare(0, 5, "data:") != 0) return false;
    auto comma = uri.find(',');
    if (comma == std::string::npos) return false;
    if (uri.find(";base64", 5) == std::string::npos) return false;
    return decode_base64(uri.c_str() + comma + 1, uri.size() - comma - 1, out);
}

inline Mat4 mat4_from_trs(const JsonVal& node) {
    if (const auto* m = node.get("matrix"); m && m->type == JsonVal::Arr && m->arr.size() == 16) {
        auto at = [&](int r, int c) { return (float)m->arr[(size_t)r * 4 + (size_t)c].as_num(); };
        return Mat4(
            Vec4(at(0,0), at(0,1), at(0,2), at(0,3)),
            Vec4(at(1,0), at(1,1), at(1,2), at(1,3)),
            Vec4(at(2,0), at(2,1), at(2,2), at(2,3)),
            Vec4(at(3,0), at(3,1), at(3,2), at(3,3)));
    }
    Vec3 t(0, 0, 0), s(1, 1, 1);
    float qx = 0, qy = 0, qz = 0, qw = 1;
    if (const auto* tv = node.get("translation"); tv && tv->type == JsonVal::Arr && tv->arr.size() == 3)
        t = Vec3((float)tv->arr[0].as_num(), (float)tv->arr[1].as_num(), (float)tv->arr[2].as_num());
    if (const auto* sv = node.get("scale"); sv && sv->type == JsonVal::Arr && sv->arr.size() == 3)
        s = Vec3((float)sv->arr[0].as_num(1.0), (float)sv->arr[1].as_num(1.0), (float)sv->arr[2].as_num(1.0));
    if (const auto* rv = node.get("rotation"); rv && rv->type == JsonVal::Arr && rv->arr.size() == 4) {
        qx = (float)rv->arr[0].as_num(); qy = (float)rv->arr[1].as_num();
        qz = (float)rv->arr[2].as_num(); qw = (float)rv->arr[3].as_num(1.0);
    }
    const float xx = qx * qx, yy = qy * qy, zz = qz * qz;
    const float xy = qx * qy, xz = qx * qz, yz = qy * qz;
    const float wx = qw * qx, wy = qw * qy, wz = qw * qz;
    return Mat4(
        Vec4((1.0f - 2.0f * (yy + zz)) * s.x, (2.0f * (xy + wz)) * s.x, (2.0f * (xz - wy)) * s.x, 0.0f),
        Vec4((2.0f * (xy - wz)) * s.y, (1.0f - 2.0f * (xx + zz)) * s.y, (2.0f * (yz + wx)) * s.y, 0.0f),
        Vec4((2.0f * (xz + wy)) * s.z, (2.0f * (yz - wx)) * s.z, (1.0f - 2.0f * (xx + yy)) * s.z, 0.0f),
        Vec4(t.x, t.y, t.z, 1.0f));
}

inline Mat4 mat4_mul(const Mat4& a, const Mat4& b) {
    return a * b;
}

inline Vec4 mat4_mul_point(const Vec4& v, const Mat4& m) {
    const Vec4& r0 = m.row(0), &r1 = m.row(1), &r2 = m.row(2), &r3 = m.row(3);
    return Vec4(
        v.x * r0.x + v.y * r1.x + v.z * r2.x + r3.x,
        v.x * r0.y + v.y * r1.y + v.z * r2.y + r3.y,
        v.x * r0.z + v.y * r1.z + v.z * r2.z + r3.z,
        1.0f);
}

inline Vec4 mat4_mul_vec(const Vec4& v, const Mat4& m) {
    const Vec4& r0 = m.row(0), &r1 = m.row(1), &r2 = m.row(2);
    return Vec4(
        v.x * r0.x + v.y * r1.x + v.z * r2.x,
        v.x * r0.y + v.y * r1.y + v.z * r2.y,
        v.x * r0.z + v.y * r1.z + v.z * r2.z,
        0.0f);
}

inline float mat4_det3(const Mat4& m) {
    const Vec4& r0 = m.row(0), &r1 = m.row(1), &r2 = m.row(2);
    return r0.x * (r1.y * r2.z - r1.z * r2.y)
         - r0.y * (r1.x * r2.z - r1.z * r2.x)
         + r0.z * (r1.x * r2.y - r1.y * r2.x);
}

} // namespace detail

std::vector<Mesh>
Mesh::LoadGLTF(const char* path) {
    std::vector<Mesh> result;
    std::vector<uint8_t> file_bytes;
    if (!detail::read_file_bytes(path, file_bytes) || file_bytes.empty()) return result;

    const char* json_ptr = (const char*)file_bytes.data();
    size_t json_len = file_bytes.size();
    std::vector<uint8_t> glb_bin;
    bool is_glb = false;

    if (file_bytes.size() >= 12 && detail::read_u32_le(file_bytes.data()) == 0x46546C67u) {
        is_glb = true;
        uint32_t version = detail::read_u32_le(file_bytes.data() + 4);
        uint32_t total_len = detail::read_u32_le(file_bytes.data() + 8);
        if (version != 2 || total_len > file_bytes.size()) return result;
        size_t pos = 12;
        bool found_json = false;
        while (pos + 8 <= total_len) {
            uint32_t clen = detail::read_u32_le(file_bytes.data() + pos);
            uint32_t ctype = detail::read_u32_le(file_bytes.data() + pos + 4);
            pos += 8;
            if (pos + clen > total_len) return result;
            if (ctype == 0x4E4F534Au && !found_json) {
                json_ptr = (const char*)(file_bytes.data() + pos);
                json_len = clen;
                found_json = true;
            } else if (ctype == 0x004E4942u && glb_bin.empty()) {
                glb_bin.assign(file_bytes.data() + pos, file_bytes.data() + pos + clen);
            }
            pos += clen;
        }
        if (!found_json) return result;
    }

    detail::JsonParser jp{ json_ptr, json_ptr + json_len };
    detail::JsonVal root;
    if (!jp.parse_val(root) || root.type != detail::JsonVal::Obj) return result;

    std::string base = obj_dir(path);

    // Load buffers
    std::vector<std::vector<uint8_t>> buffers;
    if (const auto* bufs = root.get("buffers"); bufs && bufs->type == detail::JsonVal::Arr) {
        for (size_t i = 0; i < bufs->arr.size(); ++i) {
            std::vector<uint8_t> bdata;
            const auto* uri_v = bufs->arr[i].get("uri");
            if (!uri_v || uri_v->type != detail::JsonVal::Str) {
                if (is_glb && i == 0) bdata = glb_bin;
            } else if (!detail::decode_data_uri(uri_v->as_str(), bdata)) {
                detail::read_file_bytes((base + uri_v->as_str()).c_str(), bdata);
            }
            buffers.push_back(std::move(bdata));
        }
    }

    auto read_accessor = [&](int acc_idx, std::vector<float>& f_out, std::vector<uint32_t>& u_out,
                             int& num_comp, int& count) -> bool {
        const auto* accs = root.get("accessors");
        const auto* bvs = root.get("bufferViews");
        if (!accs || accs->type != detail::JsonVal::Arr || acc_idx < 0 || (size_t)acc_idx >= accs->arr.size())
            return false;
        const auto& acc = accs->arr[(size_t)acc_idx];
        const auto* bv_v = acc.get("bufferView");
        if (!bv_v || !bvs || bvs->type != detail::JsonVal::Arr) return false;
        int bv_idx = bv_v->as_int(-1);
        if (bv_idx < 0 || (size_t)bv_idx >= bvs->arr.size()) return false;
        const auto& bv = bvs->arr[(size_t)bv_idx];
        int buf_idx = bv.get("buffer") ? bv.get("buffer")->as_int(-1) : -1;
        if (buf_idx < 0 || (size_t)buf_idx >= buffers.size()) return false;
        const auto& buf = buffers[(size_t)buf_idx];

        const std::string& tstr = acc.get("type") ? acc.get("type")->as_str() : "";
        if (tstr == "SCALAR") num_comp = 1;
        else if (tstr == "VEC2") num_comp = 2;
        else if (tstr == "VEC3") num_comp = 3;
        else if (tstr == "VEC4") num_comp = 4;
        else return false;

        count = acc.get("count") ? acc.get("count")->as_int(0) : 0;
        int comp_type = acc.get("componentType") ? acc.get("componentType")->as_int(0) : 0;
        bool normalized = acc.get("normalized") ? acc.get("normalized")->as_bool(false) : false;
        if (count <= 0) return false;

        int comp_size = 0;
        if (comp_type == 5120 || comp_type == 5121) comp_size = 1;
        else if (comp_type == 5122 || comp_type == 5123) comp_size = 2;
        else if (comp_type == 5125 || comp_type == 5126) comp_size = 4;
        else return false;

        size_t bv_off = (size_t)std::max(0, bv.get("byteOffset") ? bv.get("byteOffset")->as_int(0) : 0);
        size_t acc_off = (size_t)std::max(0, acc.get("byteOffset") ? acc.get("byteOffset")->as_int(0) : 0);
        size_t stride = (size_t)std::max(0, bv.get("byteStride") ? bv.get("byteStride")->as_int(0) : 0);
        if (stride == 0) stride = (size_t)num_comp * (size_t)comp_size;
        size_t start = bv_off + acc_off;
        if (start + (size_t)(count - 1) * stride + (size_t)num_comp * (size_t)comp_size > buf.size())
            return false;

        f_out.resize((size_t)count * (size_t)num_comp);
        u_out.resize((size_t)count * (size_t)num_comp);
        for (int i = 0; i < count; ++i) {
            const uint8_t* elem = buf.data() + start + (size_t)i * stride;
            for (int c = 0; c < num_comp; ++c) {
                const uint8_t* cp = elem + (size_t)c * (size_t)comp_size;
                double fv = 0.0;
                uint32_t uv = 0;
                if (comp_type == 5126) {
                    float f = 0.0f;
                    std::memcpy(&f, cp, 4);
                    fv = f; uv = (uint32_t)std::max(0.0f, f);
                } else if (comp_type == 5125) {
                    uv = detail::read_u32_le(cp); fv = (double)uv;
                } else if (comp_type == 5123) {
                    uv = detail::read_u16_le(cp);
                    fv = normalized ? ((double)uv / 65535.0) : (double)uv;
                } else if (comp_type == 5121) {
                    uv = cp[0];
                    fv = normalized ? ((double)uv / 255.0) : (double)uv;
                } else if (comp_type == 5122) {
                    int16_t sv = (int16_t)detail::read_u16_le(cp);
                    fv = normalized ? std::max(-1.0, (double)sv / 32767.0) : (double)sv;
                    uv = (uint32_t)std::max(0, (int)sv);
                } else if (comp_type == 5120) {
                    int8_t sv = (int8_t)cp[0];
                    fv = normalized ? std::max(-1.0, (double)sv / 127.0) : (double)sv;
                    uv = (uint32_t)std::max(0, (int)sv);
                }
                size_t idx = (size_t)i * (size_t)num_comp + (size_t)c;
                f_out[idx] = (float)fv;
                u_out[idx] = uv;
            }
        }
        return true;
    };

    // Load images & textures
    std::vector<std::shared_ptr<Texture>> images;
    if (const auto* imgs = root.get("images"); imgs && imgs->type == detail::JsonVal::Arr) {
        for (const auto& img : imgs->arr) {
            std::shared_ptr<Texture> tex;
            if (const auto* uri_v = img.get("uri"); uri_v && uri_v->type == detail::JsonVal::Str) {
                std::vector<uint8_t> dec;
                if (detail::decode_data_uri(uri_v->as_str(), dec))
                    tex = Texture::LoadFromMemory(dec.data(), dec.size());
                else
                    tex = Texture::Load((base + uri_v->as_str()).c_str());
            } else if (const auto* bv_v = img.get("bufferView")) {
                const auto* bvs = root.get("bufferViews");
                int bv_idx = bv_v->as_int(-1);
                if (bvs && bvs->type == detail::JsonVal::Arr && bv_idx >= 0 && (size_t)bv_idx < bvs->arr.size()) {
                    const auto& bv = bvs->arr[(size_t)bv_idx];
                    int buf_idx = bv.get("buffer") ? bv.get("buffer")->as_int(-1) : -1;
                    size_t off = (size_t)std::max(0, bv.get("byteOffset") ? bv.get("byteOffset")->as_int(0) : 0);
                    size_t len = (size_t)std::max(0, bv.get("byteLength") ? bv.get("byteLength")->as_int(0) : 0);
                    if (buf_idx >= 0 && (size_t)buf_idx < buffers.size() && off + len <= buffers[(size_t)buf_idx].size())
                        tex = Texture::LoadFromMemory(buffers[(size_t)buf_idx].data() + off, len);
                }
            }
            images.push_back(std::move(tex));
        }
    }

    auto resolve_texture = [&](const detail::JsonVal* tex_info) -> std::shared_ptr<Texture> {
        if (!tex_info || tex_info->type != detail::JsonVal::Obj) return nullptr;
        const auto* idx_v = tex_info->get("index");
        const auto* texs = root.get("textures");
        if (!idx_v || !texs || texs->type != detail::JsonVal::Arr) return nullptr;
        int tid = idx_v->as_int(-1);
        if (tid < 0 || (size_t)tid >= texs->arr.size()) return nullptr;
        const auto* src_v = texs->arr[(size_t)tid].get("source");
        if (!src_v) return nullptr;
        int img_id = src_v->as_int(-1);
        if (img_id < 0 || (size_t)img_id >= images.size()) return nullptr;
        return images[(size_t)img_id];
    };

    auto emit_primitive = [&](const detail::JsonVal& prim, const Mat4& world_mat) {
        int mode = prim.get("mode") ? prim.get("mode")->as_int(4) : 4;
        if (mode != 4) return; // TRIANGLES only
        const auto* attrs = prim.get("attributes");
        if (!attrs || attrs->type != detail::JsonVal::Obj) return;
        const auto* pos_acc = attrs->get("POSITION");
        if (!pos_acc) return;

        std::vector<float> pos_f, nrm_f, uv_f, tan_f, col_f;
        std::vector<uint32_t> tmp_u, idx_u;
        int nc = 0, vcount = 0;
        if (!read_accessor(pos_acc->as_int(-1), pos_f, tmp_u, nc, vcount) || nc != 3) return;

        bool has_nrm = false, has_uv = false, has_tan = false, has_col = false;
        int n_c = 0, n_cnt = 0;
        if (const auto* a = attrs->get("NORMAL"))
            has_nrm = read_accessor(a->as_int(-1), nrm_f, tmp_u, n_c, n_cnt) && n_c == 3 && n_cnt == vcount;
        if (const auto* a = attrs->get("TEXCOORD_0"))
            has_uv = read_accessor(a->as_int(-1), uv_f, tmp_u, n_c, n_cnt) && n_c == 2 && n_cnt == vcount;
        if (const auto* a = attrs->get("TANGENT"))
            has_tan = read_accessor(a->as_int(-1), tan_f, tmp_u, n_c, n_cnt) && n_c == 4 && n_cnt == vcount;
        if (const auto* a = attrs->get("COLOR_0"))
            has_col = read_accessor(a->as_int(-1), col_f, tmp_u, n_c, n_cnt) && (n_c == 3 || n_c == 4) && n_cnt == vcount;

        std::vector<uint32_t> raw_indices;
        if (const auto* idx_acc = prim.get("indices")) {
            std::vector<float> dummy_f;
            int ic = 0, icnt = 0;
            if (!read_accessor(idx_acc->as_int(-1), dummy_f, raw_indices, ic, icnt) || ic != 1) return;
        } else {
            raw_indices.resize((size_t)vcount);
            for (int i = 0; i < vcount; ++i) raw_indices[(size_t)i] = (uint32_t)i;
        }

        Mesh mesh;
        const bool flip_winding = detail::mat4_det3(world_mat) >= 0.0f;
        mesh.vertices.resize((size_t)vcount);
        for (int i = 0; i < vcount; ++i) {
            Vec4 p(pos_f[(size_t)i * 3 + 0], pos_f[(size_t)i * 3 + 1], pos_f[(size_t)i * 3 + 2], 1.0f);
            mesh.vertices[(size_t)i] = detail::mat4_mul_point(p, world_mat);
        }
        if (has_nrm) {
            mesh.normals.resize((size_t)vcount);
            for (int i = 0; i < vcount; ++i) {
                Vec4 n(nrm_f[(size_t)i * 3 + 0], nrm_f[(size_t)i * 3 + 1], nrm_f[(size_t)i * 3 + 2], 0.0f);
                n = detail::mat4_mul_vec(n, world_mat);
                n.normalize();
                mesh.normals[(size_t)i] = n;
            }
        }
        if (has_uv) {
            mesh.uvs.resize((size_t)vcount);
            for (int i = 0; i < vcount; ++i)
                mesh.uvs[(size_t)i] = Vec2f{ uv_f[(size_t)i * 2 + 0], uv_f[(size_t)i * 2 + 1] };
        }
        if (has_tan) {
            mesh.tangents.resize((size_t)vcount);
            for (int i = 0; i < vcount; ++i) {
                Vec4 t(tan_f[(size_t)i * 4 + 0], tan_f[(size_t)i * 4 + 1], tan_f[(size_t)i * 4 + 2], 0.0f);
                t = detail::mat4_mul_vec(t, world_mat);
                t.normalize();
                t.w = tan_f[(size_t)i * 4 + 3];
                mesh.tangents[(size_t)i] = t;
            }
        }

        mesh.indices.reserve(raw_indices.size());
        for (size_t i = 0; i + 2 < raw_indices.size(); i += 3) {
            uint32_t i0 = raw_indices[i], i1 = raw_indices[i + 1], i2 = raw_indices[i + 2];
            if (i0 >= (uint32_t)vcount || i1 >= (uint32_t)vcount || i2 >= (uint32_t)vcount) continue;
            mesh.indices.push_back((int)i0);
            if (flip_winding) {
                mesh.indices.push_back((int)i2);
                mesh.indices.push_back((int)i1);
            } else {
                mesh.indices.push_back((int)i1);
                mesh.indices.push_back((int)i2);
            }
        }
        if (mesh.indices.empty()) return;

        Vec3 base_rgb(255, 255, 255);
        mesh.material = Material::PBR(0.0f, 1.0f, 1.0f);
        if (const auto* mat_v = prim.get("material")) {
            const auto* mats = root.get("materials");
            int mid = mat_v->as_int(-1);
            if (mats && mats->type == detail::JsonVal::Arr && mid >= 0 && (size_t)mid < mats->arr.size()) {
                const auto& m = mats->arr[(size_t)mid];
                if (const auto* pbr = m.get("pbrMetallicRoughness")) {
                    if (const auto* bcf = pbr->get("baseColorFactor"); bcf && bcf->type == detail::JsonVal::Arr && bcf->arr.size() >= 3) {
                        auto lin_to_srgb = [](double lin) -> float {
                            lin = std::clamp(lin, 0.0, 1.0);
                            double s = (lin <= 0.0031308) ? (lin * 12.92) : (1.055 * std::pow(lin, 1.0 / 2.4) - 0.055);
                            return (float)(s * 255.0);
                        };
                        base_rgb = Vec3(lin_to_srgb(bcf->arr[0].as_num(1.0)),
                                        lin_to_srgb(bcf->arr[1].as_num(1.0)),
                                        lin_to_srgb(bcf->arr[2].as_num(1.0)));
                    }
                    if (const auto* mf = pbr->get("metallicFactor"))
                        mesh.material.metallic = std::clamp((float)mf->as_num(1.0), 0.0f, 1.0f);
                    if (const auto* rf = pbr->get("roughnessFactor"))
                        mesh.material.roughness = std::clamp((float)rf->as_num(1.0), 0.045f, 1.0f);
                    mesh.texture = resolve_texture(pbr->get("baseColorTexture"));
                    mesh.metallic_roughness_map = resolve_texture(pbr->get("metallicRoughnessTexture"));
                }
                if (const auto* nt = m.get("normalTexture")) {
                    mesh.normal_map = resolve_texture(nt);
                    if (mesh.normal_map) mesh.normal_map->is_linear_data = true;
                    if (const auto* sc = nt->get("scale"))
                        mesh.material.normal_scale = (float)sc->as_num(1.0);
                }
                if (const auto* ot = m.get("occlusionTexture")) {
                    mesh.ao_map = resolve_texture(ot);
                    if (const auto* st = ot->get("strength"))
                        mesh.material.ao = std::clamp((float)st->as_num(1.0), 0.0f, 1.0f);
                }
                mesh.emissive_map = resolve_texture(m.get("emissiveTexture"));
                if (const auto* ef = m.get("emissiveFactor"); ef && ef->type == detail::JsonVal::Arr && ef->arr.size() >= 3) {
                    mesh.material.emissive_r = std::max(0.0f, (float)ef->arr[0].as_num());
                    mesh.material.emissive_g = std::max(0.0f, (float)ef->arr[1].as_num());
                    mesh.material.emissive_b = std::max(0.0f, (float)ef->arr[2].as_num());
                    if (mesh.material.emissive_r > 0.0f || mesh.material.emissive_g > 0.0f ||
                        mesh.material.emissive_b > 0.0f || mesh.emissive_map)
                        mesh.material.emissive_strength = 1.0f;
                }
                if (mesh.texture && m.get("alphaMode") && m.get("alphaMode")->as_str() == "MASK") {
                    if (const auto* ac = m.get("alphaCutoff"))
                        mesh.texture->alpha_cutoff = std::clamp((float)ac->as_num(0.5), 0.0f, 1.0f);
                }
            }
        }

        if (has_col) {
            mesh.colors.resize(mesh.indices.size(), base_rgb);
            for (size_t i = 0; i < mesh.indices.size(); ++i) {
                int vi = mesh.indices[i];
                int stride_c = n_cnt == vcount ? (int)(col_f.size() / (size_t)vcount) : 3;
                mesh.colors[i] = Vec3(col_f[(size_t)vi * stride_c + 0] * 255.0f,
                                      col_f[(size_t)vi * stride_c + 1] * 255.0f,
                                      col_f[(size_t)vi * stride_c + 2] * 255.0f);
            }
        } else {
            mesh.colors.assign(mesh.indices.size(), base_rgb);
        }

        if (!has_nrm) mesh.compute_smooth_normals();
        if (mesh.normal_map && !has_tan) mesh.compute_tangents();

        Vec4 c(0, 0, 0, 0);
        for (const auto& v : mesh.vertices) c = c + v;
        if (!mesh.vertices.empty()) c = c * (1.0f / (float)mesh.vertices.size());
        c.w = 1.0f;
        mesh.center = c;
        float r = 0.0f;
        for (const auto& v : mesh.vertices) {
            float dx = v.x - c.x, dy = v.y - c.y, dz = v.z - c.z;
            float d = sqrtf(dx * dx + dy * dy + dz * dz);
            if (d > r) r = d;
        }
        mesh.bounding_radius = r;
        result.push_back(std::move(mesh));
    };

    const auto* nodes = root.get("nodes");
    const auto* meshes_json = root.get("meshes");
    auto traverse_node = [&](auto& self, int node_idx, const Mat4& parent_mat, int depth) -> void {
        if (depth > 64 || !nodes || nodes->type != detail::JsonVal::Arr ||
            node_idx < 0 || (size_t)node_idx >= nodes->arr.size()) return;
        const auto& node = nodes->arr[(size_t)node_idx];
        Mat4 world = detail::mat4_mul(detail::mat4_from_trs(node), parent_mat);
        if (const auto* mid_v = node.get("mesh"); mid_v && meshes_json && meshes_json->type == detail::JsonVal::Arr) {
            int mid = mid_v->as_int(-1);
            if (mid >= 0 && (size_t)mid < meshes_json->arr.size()) {
                if (const auto* prims = meshes_json->arr[(size_t)mid].get("primitives"); prims && prims->type == detail::JsonVal::Arr) {
                    for (const auto& prim : prims->arr) emit_primitive(prim, world);
                }
            }
        }
        if (const auto* kids = node.get("children"); kids && kids->type == detail::JsonVal::Arr) {
            for (const auto& k : kids->arr) self(self, k.as_int(-1), world, depth + 1);
        }
    };

    Mat4 ident;

    const auto* scenes = root.get("scenes");
    int scene_idx = root.get("scene") ? root.get("scene")->as_int(0) : 0;
    if (scenes && scenes->type == detail::JsonVal::Arr && scene_idx >= 0 && (size_t)scene_idx < scenes->arr.size()) {
        if (const auto* rnodes = scenes->arr[(size_t)scene_idx].get("nodes"); rnodes && rnodes->type == detail::JsonVal::Arr) {
            for (const auto& rn : rnodes->arr) traverse_node(traverse_node, rn.as_int(-1), ident, 0);
        }
    } else if (meshes_json && meshes_json->type == detail::JsonVal::Arr) {
        for (const auto& m : meshes_json->arr) {
            if (const auto* prims = m.get("primitives"); prims && prims->type == detail::JsonVal::Arr)
                for (const auto& prim : prims->arr) emit_primitive(prim, ident);
        }
    }
    return result;
}
