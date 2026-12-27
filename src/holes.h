// Drawing: destroyed parts are left out of the chunk meshes, and chunks are made again when their damage changes.
//
// - A body is drawn as one mesh per 16-voxel chunk, plus a scorch overlay. Both builders get their parts from kQuery, and leave a face out
//   when kCovered says the neighbour covers it. Nothing else calls these two.
// - kBuild's flag is 0 for vehicles in the world and 1 in the workbench, which shows every block.
#pragma once
#include "shards.h"
#include <deque>
#include <set>

namespace holes {
using CoveredFn = uintptr_t(__fastcall*)(uintptr_t, uintptr_t surface, uintptr_t part, uintptr_t neighbour);
using BuildFn = uintptr_t(__fastcall*)(uintptr_t body, const Int3* box, uintptr_t out, uintptr_t flag);
using OverlayBuildFn = uintptr_t(__fastcall*)(uintptr_t body, const Int3* box, uintptr_t out);
using OverlayFn = uintptr_t(__fastcall*)(uintptr_t body, uintptr_t ctx, const Int3* min);
inline CoveredFn g_covered = nullptr; // the game's own, behind our hooks
inline BuildFn g_build = nullptr;
inline OverlayFn g_overlay = nullptr;
inline OverlayBuildFn g_overlay_build = nullptr;

// Vehicles load on another thread, so each has its own.
inline thread_local bool t_workbench = false; // building a mesh for the workbench
inline thread_local Field t_field;
inline thread_local Shards t_shards;

struct Chunk {
    uintptr_t body;
    Int3 min;
    auto operator<=>(const Chunk&) const = default;
};
inline std::mutex g_lock; // for g_built and g_dirty
// The signature each chunk's mesh was built with. No entry = no damage. Written by every build, so a new body at an old address starts right.
inline std::map<Chunk, uint64_t> g_built;
// Chunks to look at in the next step. A burst of fragments then costs one redraw, and bodies are only touched once we have seen them in
// the list of live vehicles in that same step.
struct Dirty { std::deque<Chunk> order; std::set<Chunk> in; };
inline Dirty g_dirty;

inline uint64_t built(const Chunk& c) {
    const std::lock_guard lock(g_lock);
    const auto i = g_built.find(c);
    return i == g_built.end() ? 0 : i->second;
}
inline void set_built(const Chunk& c, uint64_t signature) {
    const std::lock_guard lock(g_lock);
    if (signature) g_built[c] = signature;
    else g_built.erase(c);
}

// Marks the chunks that have a voxel in the box.
inline void mark_box(uintptr_t body, const Box& where) {
    const auto chunk_of = [](int v) { return v & ~(kChunk - 1); };
    const Box box = where.in_body();
    const std::lock_guard lock(g_lock);
    for (int x = chunk_of(box.lo.x); x <= box.hi.x; x += kChunk)
        for (int y = chunk_of(box.lo.y); y <= box.hi.y; y += kChunk)
            for (int z = chunk_of(box.lo.z); z <= box.hi.z; z += kChunk) {
                const Chunk c{body, {x, y, z}};
                if (g_dirty.in.size() < 100000 && g_dirty.in.insert(c).second) g_dirty.order.push_back(c);
            }
}
// The game made this chunk's overlay again: a repair, a hit or a load.
inline void mark_chunk(uintptr_t body, const Int3& min) { mark_box(body, Box{min, min + kChunk}.grown(kReach)); }
// pos is from the centre of mass. The voxel can be one off from the game's own (0x504516), which the 3 allows for.
inline void mark_hit(uintptr_t body, const float* pos, float radius) {
    Int3 voxel;
    if (!voxel_of(V3{pos[0], pos[1], pos[2]} + centre_of(body), voxel)) return;
    const int hit = radius > 0 ? int(std::min(radius * 4, 16.0f)) : 0;
    mark_box(body, Box::around(voxel, hit + kReach + 3));
}

// Makes the chunk's two meshes again if the damage is different from when they were made. True if it did.
inline bool refresh(uintptr_t body, uintptr_t ctx, const Int3& min) {
    t_field.load(body, min);
    if (!t_field.has_parts() || t_field.signature() == built({body, min})) return false;
    Int3 m = min; // the game may write to it
    game<uintptr_t(uintptr_t, uintptr_t, const Int3*, uintptr_t)>(kRebuild)(body, ctx, &m, 0);
    m = min;
    g_overlay(body, ctx, &m);
    update_bounds(body);
    return true;
}
// Works through the marked chunks until time() says stop, but at least one. Marks for bodies that aren't there are dropped: a vehicle that
// is still loading gets its overlays made, and so is marked, in the step that makes it live. Returns how many were made again.
template <class Time> int step(uintptr_t app, uintptr_t ctx, Time time) {
    const auto next = [](Chunk& c) {
        const std::lock_guard lock(g_lock);
        if (g_dirty.order.empty()) return false;
        c = g_dirty.order.front();
        g_dirty.order.pop_front(), g_dirty.in.erase(c);
        return true;
    };
    Chunk c;
    if (!next(c)) return 0;
    std::set<uintptr_t> live;
    each_loaded_body(app, [&](uintptr_t body, uintptr_t, uint32_t, uint32_t) { live.insert(body); });
    {
        const std::lock_guard lock(g_lock);
        if (g_built.size() > 20000) std::erase_if(g_built, [&](const auto& b) { return !live.count(b.first.body); });
    }
    int made = 0;
    do {
        if (live.count(c.body)) made += refresh(c.body, ctx, c.min);
    } while (time() && next(c));
    return made;
}

// What the hooks do.
inline void after_query(Ring* cells) { // takes the destroyed parts out of a builder's list
    if (t_workbench || !cells || !cells->cap) return;
    uint32_t kept = 0;
    for (uint32_t i = 0; i < cells->count; ++i) {
        const uintptr_t cell = *item(*cells, i);
        if (!cell || !gone(part_of_cell(cell))) *item(*cells, kept++) = cell;
    }
    cells->count = kept;
}
inline bool uncovers(uintptr_t neighbour) { return !t_workbench && gone({neighbour}); }
inline void before_build(uintptr_t body, const Int3* min, bool workbench) {
    t_workbench = workbench;
    if (workbench) t_field.clear();
    else t_field.load(body, *min);
    set_built({body, *min}, t_field.signature());
}
inline void after_build(uintptr_t out) {
    if (!t_workbench) {
        if (g_shards && t_field.signature()) add_faces(out, t_shards.make(t_field)); // first: they bend along with the hull
        dent(t_field, out);
    }
    t_workbench = false;
}
inline void before_overlay_build(uintptr_t body) { load_bent(body); }
inline void after_overlay_build(uintptr_t body, const Int3* min, uintptr_t out) {
    t_field.load(body, *min);
    dent(t_field, out);
}
} // namespace holes
