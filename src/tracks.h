// Follows the loaded vehicles: where their bodies were lately, and what is bent on the ones that go away and come back.
#pragma once
#include "holes.h"
#include "save.h"

namespace holes {
struct Sample { double t; Pose pose; };
struct Track {
    std::deque<Sample> past; // the last half second
    uintptr_t vehicle = 0;
    Key key{};
    int tries = 0; // steps left to give back what was kept for it
};
inline std::map<uintptr_t, Track> g_tracks; // by body; game thread only
inline int g_restored = 0;                  // for the log; game thread only

// A vehicle went away: keep what is bent, it may come back.
inline void keep(uintptr_t body, const Key& key) {
    constexpr int most = 40;
    static uint32_t count = 0;
    const std::lock_guard lock(g_bend_lock);
    const auto b = g_bends.find(body);
    if (b == g_bends.end()) return;
    b->second.bend_pending();
    b->second.gone_since = ++count;
    if (key.vehicle && !b->second.bent.empty()) g_kept.try_emplace(key, std::move(b->second)); // one that is still kept is the better one
    g_bends.erase(b);
    // Most of them were deleted and never come back, which nobody tells us: only the last ones stay. And those from the save.
    auto oldest = g_kept.end();
    int n = 0;
    for (auto i = g_kept.begin(); i != g_kept.end(); ++i) {
        if (!i->second.gone_since) continue;
        ++n;
        if (oldest == g_kept.end() || i->second.gone_since < oldest->second.gone_since) oldest = i;
    }
    if (n > most) g_kept.erase(oldest);
}

inline bool any_kept_for(uint32_t vehicle) {
    const std::lock_guard lock(g_bend_lock);
    const auto i = g_kept.lower_bound({vehicle, 0});
    return i != g_kept.end() && i->first.vehicle == vehicle;
}
// What is kept for a vehicle's bodies, this one first: they could come in another order.
inline std::vector<std::pair<Key, Bends>> kept_for(const Key& key) {
    std::vector<std::pair<Key, Bends>> out;
    const std::lock_guard lock(g_bend_lock);
    for (auto i = g_kept.lower_bound({key.vehicle, 0}); i != g_kept.end() && i->first.vehicle == key.vehicle; ++i) out.push_back(*i);
    std::stable_partition(out.begin(), out.end(), [&](const auto& k) { return k.first == key; });
    return out;
}
// Gives a loaded body back what was kept for it, once its damage is there. True = done with it.
inline bool give_back(uintptr_t body, const Key& key, bool last_try) {
    auto kept = kept_for(key);
    for (auto& [from, b] : kept) {
        if (b.bent.empty()) continue;
        const Int3 first = b.bent.begin()->first;
        Box box{first, first};
        for (const auto& [part, gun] : b.bent) box = box.with(part);
        std::map<Int3, uint32_t> damage; // of the soft parts there are
        each_cell(body, box, [&](const Part& p, const Int3&) { if (soft(p.definition())) damage[p.voxel()] = p.damage(); });
        size_t there = 0, damaged = 0;
        for (const auto& [part, gun] : b.bent)
            if (const auto i = damage.find(part); i != damage.end()) ++there, damaged += i->second != 0;
        if (there * 5 < b.bent.size() * 4) continue;                 // not this body
        if (damaged * 2 < there && !(last_try && damaged)) continue; // not all loaded yet, or repaired
        std::erase_if(b.bent, [&](const auto& p) { const auto i = damage.find(p.first); return i == damage.end() || !i->second; });
        {
            const std::lock_guard lock(g_bend_lock);
            Bends& to = g_bends[body];
            to.key = key;
            to.bent.insert(b.bent.begin(), b.bent.end()), to.push.insert(b.push.begin(), b.push.end());
            g_kept.erase(from);
        }
        for (const auto& [part, gun] : b.bent) mark_box(body, Box::around(part, kReach));
        ++g_restored;
        return true;
    }
    return kept.empty();
}
// Tries it at once, then twice a second for 10 seconds.
inline void try_give_back(uintptr_t body, Track& t) {
    if (t.tries <= 0) return;
    if (--t.tries % 30 == 29 && give_back(body, t.key, false)) t.tries = 0;
    if (t.tries != 1) return;
    give_back(body, t.key, true), t.tries = 0;
    const std::lock_guard lock(g_bend_lock);
    g_kept.erase(t.key); // repaired or changed
}

inline void remember_pose(uintptr_t body, Track& t, double now) {
    Pose p;
    if (!pose_of(body, p)) return t.past.clear();
    t.past.push_back({now, p});
    while (t.past.size() > 40 || now - t.past.front().t > 0.5) t.past.pop_front();
}
// Once a step: brings g_tracks and g_bends in line with the vehicles there are.
inline void follow(uintptr_t app, double now) {
    struct Place { uintptr_t vehicle; Key key; };
    std::map<uintptr_t, Place> live; // by body
    each_loaded_body(app, [&](uintptr_t body, uintptr_t vehicle, uint32_t number, uint32_t i) { live[body] = {vehicle, {number, i}}; });
    std::erase_if(g_tracks, [&](const auto& track) {
        const auto& [body, t] = track;
        const auto i = live.find(body);
        if (i != live.end() && i->second.vehicle == t.vehicle && i->second.key == t.key) return false;
        keep(body, t.key);
        return true;
    });
    for (const auto& [body, place] : live) {
        const auto [found, fresh] = g_tracks.try_emplace(body);
        Track& t = found->second;
        if (fresh) t.vehicle = place.vehicle, t.key = place.key, t.tries = any_kept_for(place.key.vehicle) ? 600 : 0;
        try_give_back(body, t);
        remember_pose(body, t, now);
    }
    const std::lock_guard lock(g_bend_lock);
    std::erase_if(g_bends, [&](auto& b) {
        const auto i = live.find(b.first);
        if (i != live.end()) b.second.key = i->second.key;
        return i == live.end();
    });
}

// The fastest the two moved against each other lately, at this place: a's speed as seen from b, in the world.
inline V3 approach(const Track& a, const Track& b, const V3& at) {
    const size_t n = std::min(a.past.size(), b.past.size());
    if (!n) return {};
    const auto sample = [](const Track& t, size_t i) -> const Sample& { return t.past[t.past.size() - 1 - i]; }; // the newest first
    const V3 on_a = a.past.back().pose.local(at), on_b = b.past.back().pose.local(at);
    V3 best;
    for (size_t i = 0, j = 0; i < n; ++i) {
        while (j < n && sample(a, i).t - sample(a, j).t < 0.05) ++j;
        if (j >= n) break;
        const Sample &a_new = sample(a, i), &a_old = sample(a, j), &b_new = sample(b, i), &b_old = sample(b, j);
        if (b_new.t != a_new.t || b_old.t != a_old.t) break;
        const V3 moved = a_new.pose.world(on_a) - a_old.pose.world(on_a) - b_new.pose.world(on_b) + b_old.pose.world(on_b);
        const V3 speed = moved * (1 / (a_new.t - a_old.t));
        if (speed.length() < 300 && speed.length() > best.length()) best = speed; // faster = somebody was teleported
    }
    return best;
}
} // namespace holes
