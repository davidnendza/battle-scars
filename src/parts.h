// Which parts bend, which ones are gone, and what collisions left behind on each body.
#pragma once
#include "engine.h"
#include <map>
#include <mutex>
#include <utility>
#include <vector>

namespace holes {
inline uint32_t g_limit = 25; // the damage at which a part disappears

// The parts that dent and disappear: blocks and slopes (type 0), one-voxel pipes (6), one-voxel parts of type 9 and windows of any
// size. The chunk mesh draws those completely. Machines have meshes of their own; bigger parts of type 9 can be tyres.
inline bool soft(const Definition& def) {
    if (!def.at) return false;
    const uint32_t type = def.type();
    if (type == 0) return true;
    if (type != 6 && type != 9) return false;
    if (def.voxels() == 1) return true;
    const char* name = def.name();
    return type == 9 && name && std::strncmp(name, "Window", 6) == 0;
}
// A long window has no corners along its edges, so it doesn't bend, and the hull stays joined to its frame.
inline bool stiff(const Definition& def) { return !soft(def) || (def.type() == 9 && def.voxels() > 1); }

struct Key { // finds a body again after its vehicle was unloaded
    uint32_t vehicle = 0, body = 0; // the vehicle's number, 0 = not known yet; which of its bodies
    auto operator<=>(const Key&) const = default;
};
struct Push { V3f d; uint32_t peak; }; // how far a corner of the voxel grid moved, at which damage
struct Bends {
    std::map<Int3, Push> push; // by corner
    // By the first voxel of a part:
    std::map<Int3, int> bent;    // a collision damaged it, so it bends and doesn't disappear. And the damage gunfire did since
    std::map<Int3, int> pending; // the same, but we don't know yet what it hit. And in how many waiting contacts it is
    Key key;
    uint32_t gone_since = 0; // counts up with every vehicle that goes away; 0 = from the save

    void not_pending(const Int3& part) { // one contact less
        const auto i = pending.find(part);
        if (i != pending.end() && --i->second <= 0) pending.erase(i);
    }
    void bend_pending() { // whatever it was, don't let the hull vanish
        for (const auto& [part, contacts] : pending) bent.try_emplace(part, 0);
        pending.clear();
    }
};
// Never held together with g_lock (holes.h), nor while reading the game's memory: a fault there would leave it locked for good.
inline std::mutex g_bend_lock;
inline std::map<uintptr_t, Bends> g_bends; // by body

// The bent parts of the body this thread is looking at. bent() and gone() are about that one.
inline thread_local std::vector<Int3> t_bent; // sorted
inline void load_bent(uintptr_t body) {
    t_bent.clear();
    const std::lock_guard lock(g_bend_lock);
    const auto i = g_bends.find(body);
    if (i == g_bends.end()) return;
    for (const auto* parts : {&i->second.bent, &i->second.pending})
        for (const auto& [part, count] : *parts) t_bent.push_back(part);
    std::sort(t_bent.begin(), t_bent.end());
}
inline bool bent(const Part& p) { return !t_bent.empty() && std::binary_search(t_bent.begin(), t_bent.end(), p.voxel()); }
inline bool gone(const Part& p) { return p && p.damage() >= g_limit && soft(p.definition()) && !bent(p); }
} // namespace holes
