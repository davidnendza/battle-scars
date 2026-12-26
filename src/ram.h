// Collisions: finds out what hit what, and has press.h bend it. Look only, like everything here.
//
// The server sends every client a contact's place, strength and radius, but not what was hit. We look for the nearest other vehicle.
#pragma once
#include "press.h"

namespace holes {
struct Shot { uintptr_t body; std::map<Int3, int> parts; }; // a gun hit or fragment on a bent vehicle, and the damage it does to each part
struct Recent { uintptr_t body, other; V3 at; float power; double t; }; // a contact that was already worked out
inline std::vector<Ram> g_rams;     // contacts that wait; under g_bend_lock
inline std::vector<Shot> g_shots;   // under g_bend_lock
inline std::vector<Recent> g_recent; // game thread only
inline int g_hits = 0, g_broke = 0; // for the log: shots, bent parts they broke; game thread only

inline void add_shot(uintptr_t body, const Int3& voxel, int reach, float power) {
    {
        const std::lock_guard lock(g_bend_lock);
        if (!g_bends.count(body) || g_shots.size() >= 10000) return;
    }
    Shot shot{body, {}};
    each_cell(body, Box::around(voxel, reach), [&](const Part& part, const Int3& p) {
        // The part's own counter stops at 50, so it can't tell.
        const Int3 d = p - voxel;
        const double away = V3{double(d.x), double(d.y), double(d.z)}.length();
        const int damage = damage_at(power, away);
        if (away > reach - 1 || damage <= 0) return;
        int& most = shot.parts[part.voxel()];
        most = std::max(most, damage);
    });
    const std::lock_guard lock(g_bend_lock);
    g_shots.push_back(std::move(shot));
}
// The waiting contact that this one belongs to. Several hits at one spot count as one, the strongest. A full queue takes in no new spots.
// Under g_bend_lock.
inline Ram* ram_for(uintptr_t body, const V3& at, float power, float radius) {
    Ram* fallback = nullptr; // this body's first one, for when the queue is full
    for (auto i = g_rams.rbegin(); i != g_rams.rend(); ++i) {
        if (i->body != body) continue;
        if ((i->at - at).length() < 0.75) {
            if (power > i->power) i->at = at, i->power = power, i->radius = radius;
            return &*i;
        }
        fallback = &*i;
    }
    if (fallback && g_rams.size() >= 64) return fallback;
    if (g_rams.size() >= 256) return nullptr;
    return &g_rams.emplace_back(Ram{body, at, power, radius, {}});
}
inline void add_contact(uintptr_t body, const V3& at, const Int3& voxel, int reach, float power, float radius) {
    std::vector<std::pair<Int3, bool>> parts; // and whether it is past the limit
    each_cell(body, Box::around(voxel, reach), [&](const Part& part, const Int3&) {
        if (soft(part.definition())) parts.push_back({part.voxel(), part.damage() >= g_limit});
    });
    const std::lock_guard lock(g_bend_lock);
    Ram* const ram = ram_for(body, at, power, radius);
    if (!ram) return;
    Bends& b = g_bends[body];
    for (const auto& [part, broken] : parts) {
        const bool there = !broken || b.bent.count(part) || b.pending.count(part);
        if (there && ram->parts.insert(part).second) ++b.pending[part];
    }
}
// Right before the game adds a hit's damage, on any thread. Parts that are still there won't disappear if it was a collision.
inline void before_hit(uintptr_t body, const float* pos, float power, float radius) {
    if (g_ram <= 0) return;
    const V3 at{pos[0], pos[1], pos[2]};
    Int3 voxel;
    if (!voxel_of(at + centre_of(body), voxel)) return;
    const int reach = 2 + int(std::clamp(radius, 0.0f, 4.0f) * 4);
    if (is_contact(body, pos)) add_contact(body, at, voxel, reach, power, radius);
    else add_shot(body, voxel, reach, power);
}

template <class Parts> void mark_parts(uintptr_t body, const Parts& parts) {
    if (parts.empty()) return;
    Box box{*parts.begin(), *parts.begin()};
    for (const Int3& p : parts) box = box.with(p);
    mark_box(body, box.grown(kReach + 1));
}
// Gunfire breaks bent plating once it did as much as it takes for a whole block. One hit is not enough: a crash can make things explode,
// and the fragments would take away everything it bent.
inline void work_out_shots() {
    std::map<uintptr_t, std::set<Int3>> broke;
    {
        const std::lock_guard lock(g_bend_lock);
        for (const Shot& s : std::exchange(g_shots, {})) {
            const auto b = g_bends.find(s.body);
            if (b == g_bends.end()) continue;
            ++g_hits;
            for (const auto& [part, damage] : s.parts) {
                const auto i = b->second.bent.find(part);
                if (i == b->second.bent.end() || (i->second += damage) < int(g_limit)) continue;
                b->second.bent.erase(i), broke[s.body].insert(part), ++g_broke;
                for (Ram& r : g_rams) // also while the ships still touch
                    if (r.body == s.body && r.parts.erase(part)) b->second.not_pending(part);
            }
        }
    }
    for (const auto& [body, parts] : broke) if (g_tracks.count(body)) mark_parts(body, parts);
}

// The other vehicle's body nearest to a place, if it is close enough to touch. 0 = the ground, or something without blocks.
inline uintptr_t who_hit(const Track& me, const V3& place) {
    double best = 1e9;
    uintptr_t found = 0;
    for (const auto& [other, track] : g_tracks) {
        if (track.vehicle == me.vehicle || track.past.empty()) continue;
        const V3 mesh = track.past.back().pose.local(place) + centre_of(other);
        Int3 voxel;
        if (!voxel_of(mesh, voxel)) continue;
        const double limit = tolerance(approach(track, me, place).length());
        each_cell(other, Box::around(voxel, int(limit * 4) + 1), [&, other = other](const Part&, const Int3& p) {
            const double away = (middle_of(p) - mesh).length();
            if (away < limit && away < best) best = away, found = other;
        });
    }
    return found;
}
// Bends the hull at one contact.
inline Pressed work_out(const Ram& ram, const Track& me, double now) {
    Pressed did;
    did.touched = true;
    if (me.past.empty()) return did; // can't tell, but don't let the hull vanish
    // Ships that scrape or push hit the same spot every tick: four times a second is enough.
    for (const Recent& r : g_recent)
        if (r.body == ram.body && (r.at - ram.at).length() < 0.5 && ram.power < r.power * 1.3f) {
            did.other = r.other, did.again = true;
            return did;
        }
    did = press(who_hit(me, me.past.back().pose.world(ram.at)), ram);
    if (!did.touched) did = press(0, ram);
    g_recent.push_back({ram.body, did.other, ram.at, ram.power, now});
    return did;
}
inline bool next_ram(Ram& out) {
    const std::lock_guard lock(g_bend_lock);
    if (g_rams.empty()) return false;
    out = std::move(g_rams.front()), g_rams.erase(g_rams.begin());
    return true;
}
// Another world: the same address can be another vehicle now.
inline void forget_old_world() {
    static int world = 0;
    const std::lock_guard lock(g_bend_lock);
    if (world == g_world) return;
    world = g_world;
    g_tracks.clear(), g_recent.clear(), g_rams.clear(), g_shots.clear();
}

// On the game thread, once a step. Takes contacts until time() says stop, but at least one. told(ram, what it did) is for the log.
template <class Time, class Told> void rams(uintptr_t app, double now, Time time, Told told) {
    if (g_ram <= 0) return;
    forget_old_world();
    follow(app, now);
    std::erase_if(g_recent, [&](const Recent& r) { return now - r.t > 0.25 || !g_tracks.count(r.other ? r.other : r.body); });
    work_out_shots();
    Ram ram;
    do {
        if (!next_ram(ram)) return;
        const auto me = g_tracks.find(ram.body);
        if (me == g_tracks.end()) continue; // unloaded
        const Pressed did = work_out(ram, me->second, now);
        {
            const std::lock_guard lock(g_bend_lock);
            Bends& b = g_bends[ram.body];
            for (const Int3& part : ram.parts) b.not_pending(part), b.bent.try_emplace(part, 0);
        }
        mark_parts(ram.body, ram.parts);
        const int reach = 3 + kReach + int(std::clamp(ram.radius, 0.75f, 4.0f) * 4);
        if (Int3 voxel; voxel_of(ram.at + centre_of(ram.body), voxel)) mark_box(ram.body, Box::around(voxel, reach));
        told(ram, did);
    } while (time());
}
} // namespace holes
