// Dents: how far the corners of a chunk's blocks move, and the mesh that follows them.
//
// A corner of the voxel grid moves by an amount that depends only on the 8 voxels around it, and everything between corners moves along
// with them. So blocks that share a corner stay joined, also across chunks. A long slope has corners only at its ends, so a gap can open
// where a small block's corner lies along its edge.
#pragma once
#include "parts.h"

namespace holes {
inline float g_dent = 1; // 0 = no dents from damage, 1 = up to 10 cm
inline bool g_shards = true; // torn metal in the holes (shards.h)

struct Hash { // FNV-1a
    uint64_t value = 14695981039346656037ull;
    void add(uint64_t v) { value = (value ^ v) * 1099511628211ull; }
};

constexpr int kChunk = 16;                      // voxels; the game draws min..min+16, upper edge included
constexpr int kReach = 5;                       // how far past the chunk we look: a slope of 4 voxels sticks out of it
constexpr int kSide = kChunk + 1 + 2 * kReach;
constexpr int kCells = kSide * kSide * kSide;
// A voxel or corner of that cube, counted from its first one.
inline int index_of(const Int3& p) { return (p.z * kSide + p.y) * kSide + p.x; }
inline bool inside(const Int3& p, int lo, int hi) { // hi included
    return p.x >= lo && p.y >= lo && p.z >= lo && p.x <= hi && p.y <= hi && p.z <= hi;
}

// The damage in and around one chunk.
class Field {
public:
    // What the chunk's mesh depends on, as one number. 0 = no damage here.
    uint64_t signature() const { return signature_; }
    bool has_parts() const { return !cells_.empty(); }

    void clear() { signature_ = 0; }
    template <class F> void each_part(F f) const { for (const Cell& c : cells_) f(c.part, c.at); } // f(part, voxel from lo())
    const Int3& lo() const { return lo_; }
    // Also forgets what is bent on this body where it was repaired.
    void load(uintptr_t body, const Int3& min) {
        lo_ = min + -kReach;
        signature_ = 0, pushed_ = false;
        cells_.clear();
        load_bent(body);
        if (Box{min, min + kChunk}.in_body().empty()) return;
        each_cell(body, {lo_, lo_ + (kSide - 1)}, [&](const Part& part, const Int3& voxel) {
            if (inside(voxel - lo_, 0, kSide - 1)) cells_.push_back({part, voxel - lo_});
        });
        forget_repaired_parts(body);
        if (std::none_of(cells_.begin(), cells_.end(), [](const Cell& c) { return c.part.damage() && soft(c.part.definition()); })) {
            forget_push(body);
            return;
        }
        load_levels();
        load_relevant();
        load_push(body);
        signature_ = make_signature();
    }

    bool dents_anything() const { return signature_ && (g_dent > 0 || pushed_); }
    // Moves a place in the mesh along with the corners around it. False: it stays.
    bool move(V3f& p) const {
        Int3 cell;
        V3f f; // where in that cell, 0 to 1
        const auto split = [](float place, int lo, int& whole, float& rest) {
            const float u = place * 4 + 0.5f - float(lo);
            if (!(u >= 0 && u < kSide)) return false;
            whole = int(u), rest = u - float(whole);
            return true;
        };
        if (!split(p.x, lo_.x, cell.x, f.x) || !split(p.y, lo_.y, cell.y, f.y) || !split(p.z, lo_.z, cell.z, f.z)) return false;
        V3f d;
        for (int i = 0; i < 8; ++i) {
            const Int3 c = cube_corner(i);
            const float weight = (c.x ? f.x : 1 - f.x) * (c.y ? f.y : 1 - f.y) * (c.z ? f.z : 1 - f.z);
            if (weight >= 1e-5f) d += corner(cell + c) * weight;
        }
        if (d.x == 0 && d.y == 0 && d.z == 0) return false;
        p += d;
        return true;
    }

private:
    enum Solid : uint8_t { kEmpty, kSoft, kFixed };
    static constexpr uint8_t kGone = 10; // a level
    struct Cell { Part part; Int3 at; };

    // Everything here counts voxels and corners from lo_.
    Int3 lo_{};
    uint64_t signature_ = 0;
    std::vector<Cell> cells_;
    // Only filled when something is damaged:
    uint8_t damage_[kCells]; // of soft parts, 0 to 50
    uint8_t level_[kCells];  // how much it dents, 0 to 9, or kGone
    Solid solid_[kCells];
    bool relevant_[kCells];  // damage here can change this chunk's mesh
    bool pushed_ = false;    // a collision moved corners here
    V3f push_[kCells];       // only filled when pushed_

    // A corner that has all 8 voxels around it in the field, and one of those.
    static bool is_corner(const Int3& p) { return inside(p, 1, kSide - 1); }
    static int index_beside(const Int3& corner, int i) { return index_of(corner + -1 + cube_corner(i)); }

    void forget_repaired_parts(uintptr_t body) { // a repaired part is like any other again
        if (t_bent.empty()) return;
        static thread_local std::vector<Int3> repaired;
        repaired.clear();
        for (const Cell& c : cells_)
            if (!c.part.damage() && bent(c.part)) repaired.push_back(c.part.voxel());
        if (repaired.empty()) return;
        const std::lock_guard lock(g_bend_lock);
        const auto b = g_bends.find(body);
        if (b == g_bends.end()) return;
        for (const Int3& part : repaired) b->second.bent.erase(part);
    }
    void forget_push(uintptr_t body) { // all repaired: or the next bullet brings the moved corners back
        const std::lock_guard lock(g_bend_lock);
        const auto b = g_bends.find(body);
        if (b != g_bends.end()) std::erase_if(b->second.push, [&](const auto& p) { return is_corner(p.first - lo_); });
    }
    void load_levels() {
        std::memset(damage_, 0, sizeof damage_), std::memset(level_, 0, sizeof level_), std::memset(solid_, kEmpty, sizeof solid_);
        for (const Cell& c : cells_) {
            const int i = index_of(c.at);
            const Definition def = c.part.definition();
            if (!soft(def)) { solid_[i] = kFixed; continue; }
            const uint32_t damage = c.part.damage();
            damage_[i] = uint8_t(std::min(damage, 50u));
            if (gone(c.part)) { level_[i] = kGone; continue; }
            solid_[i] = stiff(def) ? kFixed : kSoft;
            if (damage && g_dent > 0 && !stiff(def)) level_[i] = uint8_t(std::min(1 + std::min(damage, g_limit) * 9 / g_limit, 9u));
        }
    }
    // Damage counts in the chunk and one voxel around it, and around every part of several voxels that has one in the chunk, because
    // the chunk draws all of such a part. Torn metal holds on to the middle of the block before the chunk, which takes one more.
    void load_relevant() {
        std::memset(relevant_, 0, sizeof relevant_);
        const auto mark = [&](const Int3& from, const Int3& to) {
            const Int3 a = highest(from, {0, 0, 0}), b = lowest(to, {kSide - 1, kSide - 1, kSide - 1});
            for (int z = a.z; z <= b.z; ++z)
                for (int y = a.y; y <= b.y; ++y)
                    for (int x = a.x; x <= b.x; ++x) relevant_[index_of({x, y, z})] = true;
        };
        const Int3 first{kReach, kReach, kReach};
        mark(first + (g_shards ? -2 : -1), first + (kChunk + 1));
        static thread_local std::vector<uintptr_t> drawn;
        drawn.clear();
        for (const Cell& c : cells_)
            if (c.part.definition().voxels() > 1 && inside(c.at, kReach, kReach + kChunk)) drawn.push_back(c.part.at);
        if (drawn.empty()) return;
        std::sort(drawn.begin(), drawn.end());
        for (const Cell& c : cells_)
            if (std::binary_search(drawn.begin(), drawn.end(), c.part.at)) mark(c.at + -1, c.at + 1);
    }
    // The corners a collision moved. They go back as the blocks around them are repaired, and what is repaired stays so.
    void load_push(uintptr_t body) {
        const std::lock_guard lock(g_bend_lock);
        const auto b = g_bends.find(body);
        if (b == g_bends.end()) return;
        auto& all = b->second.push;
        for (auto i = all.lower_bound({lo_.x + 1, INT_MIN, INT_MIN}); i != all.end() && i->first.x < lo_.x + kSide;) {
            const Int3 at = i->first - lo_;
            if (!is_corner(at)) { ++i; continue; }
            uint32_t damage = 0;
            for (int k = 0; k < 8; ++k) damage = std::max<uint32_t>(damage, damage_[index_beside(at, k)]);
            if (!damage) { i = all.erase(i); continue; }
            Push& p = i->second;
            if (damage < p.peak) p.d = p.d * (float(damage) / float(p.peak));
            p.peak = damage;
            if (!pushed_) std::fill(std::begin(push_), std::end(push_), V3f{}), pushed_ = true;
            push_[index_of(at)] = p.d;
            ++i;
        }
    }
    uint64_t make_signature() const {
        Hash h;
        bool any = false;
        for (int i = 0; i < kCells; ++i) {
            if (!relevant_[i]) continue;
            if (level_[i]) h.add(uint32_t(i) << 8 | level_[i]), any = true;
            for (int axis = 0; pushed_ && axis < 3; ++axis)
                if (const int mm = int(std::lround(push_[i][axis] * 1000)))
                    h.add(uint64_t(1) << 40 | uint64_t(i) << 18 | uint64_t(axis) << 16 | uint16_t(mm)), any = true;
        }
        return any ? std::max<uint64_t>(h.value, 1) : 0;
    }

    // How far a corner moves, in metres. By damage alone at most 0.1 per axis: less than half a block, so opposite sides never cross.
    // Towards the solid side, plus a crumple that is always the same for that corner. A collision's push comes on top.
    V3f corner(const Int3& at) const {
        if (!is_corner(at)) return {};
        int most = 0, blocks = 0;
        Int3 in{0, 0, 0};
        for (int i = 0; i < 8; ++i) {
            const int k = index_beside(at, i);
            if (solid_[k] == kFixed) return {}; // stays with the machine
            most = std::max(most, int(level_[k]));
            if (solid_[k] != kSoft) continue;
            const Int3 side = cube_corner(i);
            ++blocks, in = in + side + side + -1;
        }
        V3f out = pushed_ ? push_[index_of(at)] : V3f{};
        if (!blocks) return out; // in a hole, where only torn metal is
        if (!most) return out;
        const Int3 p = at + lo_;
        uint32_t h = uint32_t(p.x) * 73856093u ^ uint32_t(p.y) * 19349663u ^ uint32_t(p.z) * 83492791u;
        const auto crumple = [&](int side) {
            h = (h ^ h >> 15) * 0x2c1b3c6du, h ^= h >> 12;
            const float random = float(h & 0xffff) / 32767.5f - 1;
            return g_dent * float(most) * 0.1f * (0.055f * float(side) / float(blocks) + 0.045f * random);
        };
        out.x += crumple(in.x), out.y += crumple(in.y), out.z += crumple(in.z);
        return out;
    }
};

// False: no area.
inline bool normal_of(const V3f& a, const V3f& b, const V3f& c, V3f& out) {
    const V3f n = (b - a).cross(c - a);
    const float length = n.length();
    if (!(length > 1e-9f)) return false;
    out = n / length;
    return true;
}
// Moves one list of corners, as a builder just made it, and turns each normal by what happened to the triangles at its corner.
inline void dent_mesh(const Field& field, const Ring& corners, const Ring& indices) {
    if (!corners.cap || !corners.count || !indices.cap || corners.head || indices.head) return;
    if (corners.count > corners.cap || indices.count > indices.cap) return;
    Vertex* vertices = reinterpret_cast<Vertex*>(corners.data);
    struct Change { V3f was, turn; int triangles = 0; bool moved = false; };
    static thread_local std::vector<Change> changes;
    changes.assign(corners.count, {});
    bool any = false;
    for (uint32_t i = 0; i < corners.count; ++i) {
        changes[i].was = vertices[i].at;
        any |= changes[i].moved = field.move(vertices[i].at);
    }
    if (!any) return;
    const uint16_t* id = reinterpret_cast<const uint16_t*>(indices.data);
    for (uint32_t t = 0; t + 2 < indices.count; t += 3) {
        const uint32_t a = id[t], b = id[t + 1], c = id[t + 2];
        if (a >= corners.count || b >= corners.count || c >= corners.count) continue;
        if (!changes[a].moved && !changes[b].moved && !changes[c].moved) continue;
        V3f before, after;
        if (!normal_of(changes[a].was, changes[b].was, changes[c].was, before)) continue;
        if (!normal_of(vertices[a].at, vertices[b].at, vertices[c].at, after)) continue;
        for (const uint32_t k : {a, b, c}) {
            const float side = before.dot(vertices[k].normal) < 0 ? -1.0f : 1.0f;
            changes[k].turn += (after - before) * side;
            ++changes[k].triangles;
        }
    }
    for (uint32_t i = 0; i < corners.count; ++i) {
        if (!changes[i].triangles) continue;
        const V3f n = vertices[i].normal + changes[i].turn / float(changes[i].triangles);
        const float length = n.length();
        if (length > 0.1f) vertices[i].normal = n / length;
    }
}
inline void dent(const Field& field, uintptr_t built) {
    if (field.dents_anything()) each_mesh(built, [&](const Ring& corners, const Ring& indices) { dent_mesh(field, corners, indices); });
}
} // namespace holes
