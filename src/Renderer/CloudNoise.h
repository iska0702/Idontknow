#pragma once
// Tileable noise for the cloud shaders (shaders/cloud_common.hlsl).
//   R  billowy cloud masses: gradient noise carved by large cells
//   G  medium round cells
//   B  fine round cells
//   A  smooth gradient noise for weather, wisps and bending
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <thread>
#include <vector>

namespace CloudNoise {
constexpr int Size = 128;
constexpr int Mips = 6;

inline uint32_t Hash(uint32_t x, uint32_t y, uint32_t z, uint32_t seed) {
    uint32_t h = x * 0x8da6b343u ^ y * 0xd8163841u ^ z * 0xcb1ab31fu ^ seed * 0x9e3779b9u;
    h ^= h >> 15; h *= 0x2c1b3c6du;
    h ^= h >> 12; h *= 0x297a2d39u;
    return h ^ (h >> 15);
}

// One minus the distance to the nearest random point; repeats every `cells` cells.
class Cells {
public:
    Cells(int cells, uint32_t seed) : m_cells(cells), m_points(size_t(cells) * cells * cells) {
        for (int z = 0; z < cells; ++z) for (int y = 0; y < cells; ++y) for (int x = 0; x < cells; ++x) {
            const uint32_t h = Hash(x, y, z, seed);
            m_points[Index(x, y, z)] = {float(h & 1023) / 1023.f, float((h >> 10) & 1023) / 1023.f, float((h >> 20) & 1023) / 1023.f};
        }
    }
    float operator()(float x, float y, float z) const {
        x *= m_cells; y *= m_cells; z *= m_cells;
        const int cx = int(x), cy = int(y), cz = int(z);
        float nearest = 4;
        for (int dz = -1; dz <= 1; ++dz) for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
            const auto& p = m_points[Index(Wrap(cx + dx), Wrap(cy + dy), Wrap(cz + dz))];
            const float ox = cx + dx + p[0] - x, oy = cy + dy + p[1] - y, oz = cz + dz + p[2] - z;
            nearest = (std::min)(nearest, ox * ox + oy * oy + oz * oz);
        }
        return 1 - (std::min)(1.f, std::sqrt(nearest));
    }
private:
    int Wrap(int v) const { return v < 0 ? v + m_cells : v >= m_cells ? v - m_cells : v; }
    size_t Index(int x, int y, int z) const { return (size_t(z) * m_cells + y) * m_cells + x; }
    int m_cells;
    std::vector<std::array<float, 3>> m_points;
};

// Gradient noise, about -1..1, repeating every `cells` cells.
inline float Gradient(float x, float y, float z, int cells, uint32_t seed) {
    x *= cells; y *= cells; z *= cells;
    const int cx = int(x), cy = int(y), cz = int(z);
    const float fx = x - cx, fy = y - cy, fz = z - cz;
    const auto corner = [&](int dx, int dy, int dz) {
        const float ox = fx - dx, oy = fy - dy, oz = fz - dz;
        switch (Hash((cx + dx) % cells, (cy + dy) % cells, (cz + dz) % cells, seed) % 12) {
            case 0: return ox + oy; case 1: return -ox + oy; case 2: return ox - oy; case 3: return -ox - oy;
            case 4: return ox + oz; case 5: return -ox + oz; case 6: return ox - oz; case 7: return -ox - oz;
            case 8: return oy + oz; case 9: return -oy + oz; case 10: return oy - oz; default: return -oy - oz;
        }
    };
    const auto fade = [](float t) { return t * t * t * (t * (t * 6 - 15) + 10); };
    const auto mix = [](float a, float b, float t) { return a + (b - a) * t; };
    const float u = fade(fx), v = fade(fy), w = fade(fz);
    return mix(mix(mix(corner(0,0,0), corner(1,0,0), u), mix(corner(0,1,0), corner(1,1,0), u), v),
               mix(mix(corner(0,0,1), corner(1,0,1), u), mix(corner(0,1,1), corner(1,1,1), u), v), w);
}

inline float GradientOctaves(float x, float y, float z, int cells, int octaves, uint32_t seed) {
    float sum = 0, weight = 1;
    for (int i = 0; i < octaves; ++i, cells *= 2, weight *= .5f) sum += weight * Gradient(x, y, z, cells, seed + i);
    return std::clamp(.5f + .5f * sum, 0.f, 1.f);
}

// RGBA8 texels of every mip level, largest first.
inline std::vector<std::vector<uint8_t>> Generate() {
    const Cells cells4(4, 11), cells8(8, 23), cells16(16, 37), cells32(32, 53);
    std::vector<std::vector<uint8_t>> mips(Mips);
    mips[0].resize(size_t(Size) * Size * Size * 4);
    const auto slices = [&](int first, int step) {
        for (int z = first; z < Size; z += step) {
            uint8_t* out = mips[0].data() + size_t(z) * Size * Size * 4;
            for (int y = 0; y < Size; ++y) for (int x = 0; x < Size; ++x, out += 4) {
                const float u = (x + .5f) / Size, v = (y + .5f) / Size, w = (z + .5f) / Size;
                const float c4 = cells4(u, v, w), c8 = cells8(u, v, w), c16 = cells16(u, v, w), c32 = cells32(u, v, w);
                const float mass = GradientOctaves(u, v, w, 4, 4, 71);
                const float cells = c4 * .625f + c8 * .25f + c16 * .125f;
                const float values[4] = {
                    cells + (1 - cells) * mass * mass * 1.35f,
                    c8 * .625f + c16 * .25f + c32 * .125f,
                    c16 * .62f + c32 * .38f,
                    GradientOctaves(u, v, w, 4, 5, 101)};
                for (int c = 0; c < 4; ++c) out[c] = uint8_t(std::clamp(values[c], 0.f, 1.f) * 255.f + .5f);
            }
        }
    };
    const int count = std::clamp(int(std::thread::hardware_concurrency()), 1, 16);
    std::vector<std::thread> workers;
    for (int i = 1; i < count; ++i) workers.emplace_back(slices, i, count);
    slices(0, count);
    for (auto& worker : workers) worker.join();

    for (int level = 1, size = Size / 2; level < Mips; ++level, size /= 2) {
        const auto& source = mips[level - 1];
        auto& target = mips[level];
        target.resize(size_t(size) * size * size * 4);
        const auto at = [&](int x, int y, int z, int c) { return int(source[((size_t(z) * size * 2 + y) * size * 2 + x) * 4 + c]); };
        size_t out = 0;
        for (int z = 0; z < size; ++z) for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) for (int c = 0; c < 4; ++c) {
            int sum = 4;
            for (int i = 0; i < 8; ++i) sum += at(x * 2 + (i & 1), y * 2 + ((i >> 1) & 1), z * 2 + (i >> 2), c);
            target[out++] = uint8_t(sum / 8);
        }
    }
    return mips;
}
}
