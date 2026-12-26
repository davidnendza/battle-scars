// The part of the mod that works on game memory. test/ runs it against the real game code, without the game.
//
// - body+0x350 = tree of cells (one per voxel), each cell's first field is the component in it.
// - component: damage u32 +8 (0x38bfd0 caps it at 50), voxel position int[3] +0x18, definition +0x58.
//   definition: type +0x2ac, ring of voxels +0xa8, name +0x298.
// - A body is drawn as one mesh per 16-voxel chunk. 0x507860(body, ctx, int min[3], flag) makes one chunk's mesh again with the
//   builder 0x509400(body, {min, max}, out, flag). 0x507aa0(body, ctx, min) does the same for the scorch overlay (builder 0x5080a0).
//   flag is 0 for vehicles in the world and 1 in the workbench.
// - Both builders get their components from 0x935710(tree, ring* out, min, max) and leave a face out when
//   0x513410(?, surface, component, neighbour) says the neighbour covers it. Nothing else calls these two.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <tuple>
#include <vector>

namespace holes {
constexpr uintptr_t kQuery = 0x935710, kCovered = 0x513410, kBuild = 0x509400, kOverlay = 0x507aa0, kDamage = 0x504250;
constexpr uintptr_t kOverlayBuild = 0x5080a0, kStep = 0x8c36d0;
constexpr uintptr_t kRebuild = 0x507860, kBounds = 0x4d69b0, kFree = 0xa679c8;

struct Int3 { int x, y, z; };
inline bool operator<(const Int3& a, const Int3& b) { return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z); }
struct Ring { uintptr_t data = 0; uint32_t cap = 0, head = 0, count = 0; };

using QueryFn = uintptr_t(__fastcall*)(uintptr_t, Ring*, const Int3*, const Int3*);
using CoveredFn = uintptr_t(__fastcall*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);
using BuildFn = uintptr_t(__fastcall*)(uintptr_t, const Int3*, uintptr_t, uintptr_t);
using OverlayBuildFn = uintptr_t(__fastcall*)(uintptr_t, const Int3*, uintptr_t);
using OverlayFn = uintptr_t(__fastcall*)(uintptr_t, uintptr_t, const Int3*);

inline uintptr_t g_base = 0;
inline bool g_on = false;
inline uint32_t g_limit = 25;
inline float g_dent = 1;                // 0 = no dents, 1 = up to 10 cm
inline QueryFn g_query = nullptr;       // the game's own functions, behind the hooks
inline CoveredFn g_covered = nullptr;
inline BuildFn g_build = nullptr;
inline OverlayFn g_overlay = nullptr;
inline OverlayBuildFn g_overlay_build = nullptr;
inline thread_local bool t_workbench = false; // building a mesh for the workbench, which shows every block

template <class T> T rd(uintptr_t a) { return *reinterpret_cast<const T*>(a); }
inline int chunk_of(int v) { return v & ~15; }

// The parts that dent and disappear: blocks and slopes (type 0), one-voxel pipes (6), one-voxel parts of type 9 and windows of
// any size. The chunk mesh draws those completely. Machines have meshes of their own; bigger parts of type 9 can be tyres.
inline bool soft(uintptr_t def) {
    if (!def) return false;
    const uint32_t type = rd<uint32_t>(def + 0x2ac);
    if (type == 0) return true;
    if (type != 6 && type != 9) return false;
    if (rd<uint32_t>(def + 0xb8) == 1) return true;
    const char* name = rd<const char*>(def + 0x298);
    return type == 9 && name && std::strncmp(name, "Window", 6) == 0;
}

// What collisions left behind (made in ram.h). Kept by keep.h when the vehicle unloads.
struct Push { float d[3]; uint32_t peak; }; // how far a corner of the voxel grid moved, at which damage
struct Bends {
    std::map<Int3, Push> push; // by corner: the one between voxels x-1 and x (y, z the same) is x
    std::map<Int3, int> bent;  // parts, by their first voxel, that a collision damaged: they bend and don't disappear. And what gunfire did since
    std::map<Int3, int> pending; // the same, but we don't know yet what they hit: in how many waiting contacts
    std::pair<uint32_t, uint32_t> key{}; // vehicle number and body, see keep.h; 0 = not known yet
    uint32_t gone_since = 0; // counts up with every vehicle that goes away; 0 = from the save
};
inline std::mutex g_bend_lock; // never held together with g_lock
inline std::map<uintptr_t, Bends> g_bends;
inline thread_local std::vector<Int3> t_bent; // sorted, of the body being looked at
inline void load_bent(uintptr_t body) {
    t_bent.clear();
    const std::lock_guard lock(g_bend_lock);
    const auto i = g_bends.find(body);
    if (i == g_bends.end()) return;
    for (const auto& p : i->second.bent) t_bent.push_back(p.first);
    if (i->second.pending.empty()) return;
    for (const auto& p : i->second.pending) t_bent.push_back(p.first);
    std::sort(t_bent.begin(), t_bent.end());
    t_bent.erase(std::unique(t_bent.begin(), t_bent.end(), [](const Int3& x, const Int3& y) { return !(x < y); }), t_bent.end());
}
inline bool bent(uintptr_t c) { return !t_bent.empty() && std::binary_search(t_bent.begin(), t_bent.end(), rd<Int3>(c + 0x18)); }
// For the body of the last load_bent on this thread.
inline bool gone(uintptr_t c) { return c && rd<uint32_t>(c + 8) >= g_limit && soft(rd<uintptr_t>(c + 0x58)) && !bent(c); }

inline uintptr_t* item(const Ring& r, uint32_t i) { return reinterpret_cast<uintptr_t*>(r.data) + (r.head + i) % r.cap; }

// Takes the destroyed parts out of a builder's list of cells.
inline void drop_gone(Ring& r) {
    if (!r.cap) return;
    uint32_t kept = 0;
    for (uint32_t i = 0; i < r.count; ++i) {
        const uintptr_t cell = *item(r, i);
        if (!cell || !gone(rd<uintptr_t>(cell))) *item(r, kept++) = cell;
    }
    r.count = kept;
}

// The damage in and around one chunk. A corner of the voxel grid moves by an amount that depends only on the 8 voxels around it,
// and everything between corners moves along with them. So blocks that share a corner stay joined, also across chunks. A long slope
// has corners only at its ends, so a gap can open where a small block's corner lies along its edge.
constexpr int kReach = 5;               // how far past the chunk we look: a slope of 4 voxels sticks out of it
constexpr int kSide = 17 + 2 * kReach; // the game draws min..min+16, upper edge included
struct Field {
    enum : uint8_t { kEmpty, kSoft, kFixed };
    Int3 lo{};
    uint64_t sig = 0;   // 0 = no damage here
    bool cells = false; // anything here at all
    uint8_t level[kSide * kSide * kSide], solid[kSide * kSide * kSide], counts[kSide * kSide * kSide]; // only filled when sig is not 0
    bool pushed = false; // a collision moved corners here
    uint8_t raw[kSide * kSide * kSide]; // damage of soft parts, 0 to 50
    float push[kSide * kSide * kSide][3]; // only filled when pushed

    static int at(int x, int y, int z) { return (z * kSide + y) * kSide + x; }

    void load(uintptr_t body, const Int3& min) {
        lo = {min.x - kReach, min.y - kReach, min.z - kReach};
        sig = 0, cells = false, pushed = false;
        load_bent(body);
        if (min.x < -272 || min.x > 256 || min.y < -272 || min.y > 256 || min.z < -272 || min.z > 256) return;
        const Int3 a{std::max(lo.x, -256), std::max(lo.y, -256), std::max(lo.z, -256)};
        const Int3 b{std::min(lo.x + kSide - 1, 255), std::min(lo.y + kSide - 1, 255), std::min(lo.z + kSide - 1, 255)};
        Ring r;
        g_query(body + 0x350, &r, &a, &b);
        cells = r.cap && r.count;
        bool damaged = false;
        if (cells && !t_bent.empty()) { // a repaired part is like any other again
            static thread_local std::vector<Int3> whole;
            whole.clear();
            for (uint32_t i = 0; i < r.count; ++i) {
                const uintptr_t cell = *item(r, i), c = cell ? rd<uintptr_t>(cell) : 0;
                if (c && !rd<uint32_t>(c + 8) && bent(c)) whole.push_back(rd<Int3>(c + 0x18));
            }
            const std::lock_guard lock(g_bend_lock);
            const auto k = whole.empty() ? g_bends.end() : g_bends.find(body);
            if (k != g_bends.end()) for (const Int3& p : whole) k->second.bent.erase(p);
        }
        for (uint32_t i = 0; cells && !damaged && i < r.count; ++i) {
            const uintptr_t cell = *item(r, i), c = cell ? rd<uintptr_t>(cell) : 0;
            damaged = c && rd<uint32_t>(c + 8) && soft(rd<uintptr_t>(c + 0x58));
        }
        if (!damaged) {
            const std::lock_guard lock(g_bend_lock); // all repaired: forget the moved corners, or the next bullet brings them back
            const auto k = g_bends.find(body);
            if (k != g_bends.end())
                std::erase_if(k->second.push, [&](const auto& p) {
                    const int x = p.first.x - lo.x, y = p.first.y - lo.y, z = p.first.z - lo.z;
                    return x >= 1 && y >= 1 && z >= 1 && x < kSide && y < kSide && z < kSide;
                });
        } else {
            std::memset(level, 0, sizeof level), std::memset(solid, 0, sizeof solid), std::memset(counts, 0, sizeof counts);
            std::memset(raw, 0, sizeof raw);
            // Only damage that can change this chunk's mesh counts for sig: in it or one voxel around it, and around every part
            // of several voxels that has one in it, because the chunk draws all of such a part.
            const auto around = [&](int x, int y, int z) {
                for (int i = std::max(z - 1, 0); i <= std::min(z + 1, kSide - 1); ++i)
                    for (int j = std::max(y - 1, 0); j <= std::min(y + 1, kSide - 1); ++j)
                        for (int k = std::max(x - 1, 0); k <= std::min(x + 1, kSide - 1); ++k) counts[at(k, j, i)] = 1;
            };
            for (int z = kReach - 1; z <= kReach + 17; ++z)
                for (int y = kReach - 1; y <= kReach + 17; ++y) std::memset(counts + at(kReach - 1, y, z), 1, 19);
            static thread_local std::vector<uintptr_t> big;
            big.clear();
            for (uint32_t i = 0; i < r.count; ++i) {
                const uintptr_t cell = *item(r, i), c = cell ? rd<uintptr_t>(cell) : 0;
                if (!c) continue;
                const Int3 p = rd<Int3>(cell + 8);
                const int x = p.x - lo.x, y = p.y - lo.y, z = p.z - lo.z;
                if (x < 0 || y < 0 || z < 0 || x >= kSide || y >= kSide || z >= kSide) continue;
                const int k = at(x, y, z);
                const uintptr_t def = rd<uintptr_t>(c + 0x58);
                const bool one = !def || rd<uint32_t>(def + 0xb8) <= 1;
                const auto in = [](int v) { return v >= kReach && v <= kReach + 16; };
                if (!one && in(x) && in(y) && in(z)) big.push_back(c);
                if (!soft(def)) { solid[k] = kFixed; continue; }
                const uint32_t damage = std::min(rd<uint32_t>(c + 8), g_limit);
                raw[k] = uint8_t(std::min(rd<uint32_t>(c + 8), 50u));
                const bool out = damage >= g_limit && !bent(c);
                // A long window has no corners along its edges, so it doesn't bend, and the hull stays joined to its frame.
                const bool stiff = !one && rd<uint32_t>(def + 0x2ac) == 9;
                level[k] = uint8_t(!damage ? 0 : out ? 10 : stiff || g_dent <= 0 ? 0 : std::min(1 + damage * 9 / g_limit, 9u)); // 10 = gone
                solid[k] = out ? kEmpty : stiff ? kFixed : kSoft;
            }
            std::sort(big.begin(), big.end());
            for (uint32_t i = 0; !big.empty() && i < r.count; ++i) {
                const uintptr_t cell = *item(r, i), c = cell ? rd<uintptr_t>(cell) : 0;
                if (!c || !std::binary_search(big.begin(), big.end(), c)) continue;
                const Int3 p = rd<Int3>(cell + 8);
                around(p.x - lo.x, p.y - lo.y, p.z - lo.z);
            }
            uint64_t h = 1469598103934665603ull;
            bool any = false;
            for (int k = 0; k < kSide * kSide * kSide; ++k)
                if (level[k] && counts[k]) h = (h ^ uint32_t(k << 8 | level[k])) * 1099511628211ull, any = true;
            load_push(body);
            for (int k = 0; pushed && k < kSide * kSide * kSide; ++k)
                if (counts[k])
                    for (int i = 0; i < 3; ++i)
                        if (const int mm = int(std::lround(push[k][i] * 1000))) h = (h ^ (uint64_t(k) << 18 | uint64_t(i) << 16 | uint16_t(mm))) * 1099511628211ull, any = true;
            if (any) sig = h ? h : 1;
        }
        if (r.cap) reinterpret_cast<void(__fastcall*)(uintptr_t)>(g_base + kFree)(r.data);
    }

    // The corners a collision moved. They go back as the blocks around them are repaired, and what is repaired stays so.
    void load_push(uintptr_t body) {
        const std::lock_guard lock(g_bend_lock);
        const auto b = g_bends.find(body);
        if (b == g_bends.end()) return;
        auto& all = b->second.push;
        for (auto i = all.lower_bound({lo.x + 1, -100000, -100000}); i != all.end() && i->first.x < lo.x + kSide;) {
            const int x = i->first.x - lo.x, y = i->first.y - lo.y, z = i->first.z - lo.z;
            if (y < 1 || z < 1 || y >= kSide || z >= kSide) { ++i; continue; }
            uint32_t now = 0;
            for (int j = 0; j < 8; ++j) now = std::max<uint32_t>(now, raw[at(x - 1 + (j & 1), y - 1 + (j >> 1 & 1), z - 1 + (j >> 2))]);
            if (!now) { i = all.erase(i); continue; }
            Push& p = i->second;
            if (now < p.peak) for (float& d : p.d) d *= float(now) / float(p.peak);
            p.peak = now;
            if (!pushed) std::memset(push, 0, sizeof push), pushed = true;
            std::memcpy(push[at(x, y, z)], p.d, sizeof p.d);
            ++i;
        }
    }

    // How far the corner between voxels x-1 and x (y, z the same) moves, in metres. By damage alone at most 0.1 per axis: less
    // than half a block, so opposite sides never cross. Towards the solid side, plus a crumple that is always the same for that
    // corner. A collision's push comes on top.
    void corner(int x, int y, int z, float out[3]) const {
        out[0] = out[1] = out[2] = 0;
        if (x < 1 || y < 1 || z < 1 || x >= kSide || y >= kSide || z >= kSide) return;
        int most = 0, n = 0, in[3] = {0, 0, 0};
        for (int i = 0; i < 8; ++i) {
            const int k = at(x - 1 + (i & 1), y - 1 + (i >> 1 & 1), z - 1 + (i >> 2));
            if (solid[k] == kFixed) return; // stays with the machine
            most = std::max(most, int(level[k]));
            if (solid[k] != kSoft) continue;
            ++n, in[0] += (i & 1) * 2 - 1, in[1] += (i >> 1 & 1) * 2 - 1, in[2] += (i >> 2) * 2 - 1;
        }
        if (!n) return;
        if (pushed) std::memcpy(out, push[at(x, y, z)], 12);
        if (!most) return;
        uint32_t h = uint32_t(x + lo.x) * 73856093u ^ uint32_t(y + lo.y) * 19349663u ^ uint32_t(z + lo.z) * 83492791u;
        for (int i = 0; i < 3; ++i) {
            h = (h ^ h >> 15) * 0x2c1b3c6du, h ^= h >> 12;
            out[i] += g_dent * float(most) * 0.1f * (0.055f * float(in[i]) / float(n) + 0.045f * (float(h & 0xffff) / 32767.5f - 1));
        }
    }
    bool move(float* p) const {
        int c[3];
        float f[3], d[3] = {0, 0, 0};
        const int l[3] = {lo.x, lo.y, lo.z};
        for (int i = 0; i < 3; ++i) {
            const float u = p[i] * 4 + 0.5f - float(l[i]);
            if (!(u >= 0 && u < kSide)) return false;
            c[i] = int(u), f[i] = u - float(c[i]);
        }
        for (int i = 0; i < 8; ++i) {
            const float w = (i & 1 ? f[0] : 1 - f[0]) * (i & 2 ? f[1] : 1 - f[1]) * (i & 4 ? f[2] : 1 - f[2]);
            if (w < 1e-5f) continue;
            float m[3];
            corner(c[0] + (i & 1), c[1] + (i >> 1 & 1), c[2] + (i >> 2), m);
            for (int k = 0; k < 3; ++k) d[k] += w * m[k];
        }
        if (d[0] == 0 && d[1] == 0 && d[2] == 0) return false;
        for (int k = 0; k < 3; ++k) p[k] += d[k];
        return true;
    }
};
inline thread_local Field t_field; // vehicles load on another thread

// One list of corners (28 bytes: position, colour, normal) and its triangles, as a builder just made them.
inline void dent_mesh(const Field& field, const Ring& v, const Ring& index) {
    if (!v.cap || !v.count || !index.cap || v.head || index.head || v.count > v.cap || index.count > index.cap) return;
    static thread_local std::vector<float> old, turn;
    static thread_local std::vector<uint8_t> moved;
    const auto vert = [&](uint32_t i) { return reinterpret_cast<float*>(v.data + uintptr_t(i) * 28); };
    old.resize(size_t(v.count) * 3), moved.assign(v.count, 0);
    bool any = false;
    for (uint32_t i = 0; i < v.count; ++i) {
        std::memcpy(&old[size_t(i) * 3], vert(i), 12);
        any |= (moved[i] = field.move(vert(i))) != 0;
    }
    if (!any) return;
    // Turn each normal by what happened to the triangles at its corner.
    turn.assign(size_t(v.count) * 3, 0);
    const auto normal = [](const float* a, const float* b, const float* c, float* n) {
        const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, w[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        n[0] = u[1] * w[2] - u[2] * w[1], n[1] = u[2] * w[0] - u[0] * w[2], n[2] = u[0] * w[1] - u[1] * w[0];
        const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (!(l > 1e-9f)) return false;
        for (int i = 0; i < 3; ++i) n[i] /= l;
        return true;
    };
    const uint16_t* id = reinterpret_cast<const uint16_t*>(index.data);
    for (uint32_t t = 0; t + 2 < index.count; t += 3) {
        const uint32_t a = id[t], b = id[t + 1], c = id[t + 2];
        if (a >= v.count || b >= v.count || c >= v.count || !((moved[a] | moved[b] | moved[c]) & 1)) continue;
        float before[3], after[3];
        if (!normal(&old[a * 3], &old[b * 3], &old[c * 3], before) || !normal(vert(a), vert(b), vert(c), after)) continue;
        for (const uint32_t k : {a, b, c}) {
            const float* n = vert(k) + 4;
            const float side = before[0] * n[0] + before[1] * n[1] + before[2] * n[2] < 0 ? -1.0f : 1.0f;
            for (int i = 0; i < 3; ++i) turn[k * 3 + i] += side * (after[i] - before[i]);
            moved[k] = uint8_t(std::min(moved[k] + 2, 253)); // bits above the first: how many triangles
        }
    }
    for (uint32_t i = 0; i < v.count; ++i) {
        const int triangles = moved[i] >> 1;
        if (!triangles) continue;
        float* n = vert(i) + 4;
        float m[3];
        for (int k = 0; k < 3; ++k) m[k] = n[k] + turn[size_t(i) * 3 + k] / float(triangles);
        const float l = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
        if (l > 0.1f)
            for (int k = 0; k < 3; ++k) n[k] = m[k] / l;
    }
}
// A builder's result: ring at +0x10 of 0x90-byte meshes, each with three lists of corners (+0) and three of indices (+0x48).
inline void dent(const Field& field, uintptr_t out) {
    if (!field.sig || (g_dent <= 0 && !field.pushed)) return;
    const Ring meshes = rd<Ring>(out + 0x10);
    for (uint32_t i = 0; meshes.cap && i < meshes.count; ++i) {
        const uintptr_t m = meshes.data + uintptr_t((meshes.head + i) % meshes.cap) * 0x90;
        for (int k = 0; k < 3; ++k) dent_mesh(field, rd<Ring>(m + k * 0x18), rd<Ring>(m + 0x48 + k * 0x18));
    }
}

// What each chunk's mesh was built with. No entry = no damage. Written by every build, so a new body at an old address starts right.
using Chunk = std::pair<uintptr_t, Int3>;
inline std::mutex g_lock; // vehicles load on another thread
inline std::map<Chunk, uint64_t> g_built;
inline uint64_t built(const Chunk& c) {
    const std::lock_guard lock(g_lock);
    const auto i = g_built.find(c);
    return i == g_built.end() ? 0 : i->second;
}
inline void set_built(const Chunk& c, uint64_t s) {
    const std::lock_guard lock(g_lock);
    if (s) g_built[c] = s;
    else g_built.erase(c);
}

// Makes the chunk's two meshes again if the damage is different from when they were made. True if it did.
inline bool refresh(uintptr_t body, uintptr_t ctx, const Int3& min) {
    t_field.load(body, min);
    if (!t_field.cells || t_field.sig == built({body, min})) return false;
    Int3 m = min;
    reinterpret_cast<uintptr_t(__fastcall*)(uintptr_t, uintptr_t, const Int3*, uintptr_t)>(g_base + kRebuild)(body, ctx, &m, 0);
    m = min;
    g_overlay(body, ctx, &m);
    reinterpret_cast<uintptr_t(__fastcall*)(uintptr_t)>(g_base + kBounds)(body + 0x4e8);
    return true;
}

// Chunks to look at in the next step. A burst of fragments then costs one redraw, and bodies are only touched once we have
// seen them in the list of live vehicles in that same step.
struct Dirty { std::deque<Chunk> order; std::set<Chunk> in; };
inline Dirty g_dirty; // under g_lock
inline void mark_box(uintptr_t body, Int3 a, Int3 b) {
    const std::lock_guard lock(g_lock);
    for (int x = chunk_of(std::max(a.x, -256)); x <= std::min(b.x, 255); x += 16)
        for (int y = chunk_of(std::max(a.y, -256)); y <= std::min(b.y, 255); y += 16)
            for (int z = chunk_of(std::max(a.z, -256)); z <= std::min(b.z, 255); z += 16) {
                const Chunk c{body, {x, y, z}};
                if (g_dirty.in.size() < 100000 && g_dirty.in.insert(c).second) g_dirty.order.push_back(c);
            }
}
// The game made this chunk's overlay again: a repair, a hit or a load.
inline void mark_chunk(uintptr_t body, const Int3& m) {
    mark_box(body, {m.x - kReach, m.y - kReach, m.z - kReach}, {m.x + 16 + kReach, m.y + 16 + kReach, m.z + 16 + kReach});
}
// pos is what the game's own code turns into a voxel (0x504516).
inline void mark_hit(uintptr_t body, const float* pos, float radius) {
    int c[3]; // the voxel, give or take one
    for (int i = 0; i < 3; ++i) {
        const double v = (double(pos[i]) + rd<float>(body + 0x6c8 + i * 4)) * 4;
        if (!(v > -1000 && v < 1000)) return;
        c[i] = int(v < 0 ? v - 1 : v);
    }
    const int r = 3 + kReach + (radius > 0 ? int(std::min(radius * 4, 16.0f)) : 0);
    mark_box(body, {c[0] - r, c[1] - r, c[2] - r}, {c[0] + r, c[1] + r, c[2] + r});
}

// The bodies of all loaded vehicles, looked up as the game does it (0x5aef90, 0x5ab800): ring of entries at app+0x16da8,
// an entry has state 5 when loaded and its vehicle, a ring of bodies, at +8.
inline std::set<uintptr_t> live_bodies(uintptr_t app) {
    std::set<uintptr_t> out;
    const Ring entries = rd<Ring>(app + 0x16a88 + 0x320);
    for (uint32_t i = 0; entries.cap && i < entries.count; ++i) {
        const uintptr_t e = *item(entries, i);
        if (!e || rd<uint8_t>(e) || rd<uint32_t>(e + 0x10) != 5) continue; // +0: on its way out
        const uintptr_t v = rd<uintptr_t>(e + 8);
        if (!v) continue;
        const Ring bodies = rd<Ring>(v);
        for (uint32_t k = 0; bodies.cap && k < bodies.count; ++k)
            if (const uintptr_t b = *item(bodies, k)) out.insert(b);
    }
    return out;
}
// Works through the marked chunks until time() says stop. Marks for bodies that aren't there are dropped: a vehicle that is
// still loading gets its overlays made, and so is marked, in the step that makes it live.
template <class Time> int step(uintptr_t app, uintptr_t ctx, Time time) {
    {
        const std::lock_guard lock(g_lock);
        if (g_dirty.order.empty()) return 0;
    }
    const std::set<uintptr_t> live = live_bodies(app);
    int n = 0;
    do {
        Chunk c;
        {
            const std::lock_guard lock(g_lock);
            if (g_dirty.order.empty()) break;
            c = g_dirty.order.front();
            g_dirty.order.pop_front(), g_dirty.in.erase(c);
            if (g_built.size() > 20000) std::erase_if(g_built, [&](const auto& b) { return !live.count(b.first.first); });
        }
        if (live.count(c.first)) n += refresh(c.first, ctx, c.second);
    } while (time());
    return n;
}

// What the hooks do.
inline void after_query(Ring* out) {
    if (g_on && out && !t_workbench) drop_gone(*out);
}
inline bool uncovers(uintptr_t neighbour) { return g_on && !t_workbench && gone(neighbour); }
inline void before_build(uintptr_t body, const Int3* min, bool workbench) {
    t_workbench = workbench;
    if (!g_on) return;
    if (workbench) t_field.sig = 0;
    else t_field.load(body, *min);
    set_built({body, *min}, t_field.sig);
}
inline void after_build(uintptr_t out) {
    if (g_on && !t_workbench) dent(t_field, out);
    t_workbench = false;
}
inline void before_overlay_build(uintptr_t body) {
    if (g_on) load_bent(body);
}
inline void after_overlay_build(uintptr_t body, const Int3* min, uintptr_t out) {
    if (!g_on) return;
    t_field.load(body, *min);
    dent(t_field, out);
}
} // namespace holes
