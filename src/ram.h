// Collisions between two vehicles: the hull takes the shape of what hit it. Look only, like everything here.
//
// - The server sends every client a contact's place, strength D and radius, but not what was hit. The game puts it in the body's
//   ring at +0x1e0 (0x505d20) and adds the damage a little later (0x5032c0 -> 0x504250, with the place still inside that ring).
//   Gun hits don't go through the ring.
// - Pose of a body: 4x4 doubles at [body+0x6c0]+0x18, axes first, then the place of its centre of mass. A place in the mesh is a
//   place from the centre of mass + float3 body+0x6c8.
// - We look for the nearest other vehicle, and press its front into the hull along the direction they met.
#pragma once
#include "keep.h"
#include <array>

namespace holes {
inline float g_ram = 1; // deepest dent in metres, 0 = off

struct V3 {
    double x = 0, y = 0, z = 0;
    V3 operator+(const V3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    V3 operator-(const V3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    V3 operator*(double f) const { return {x * f, y * f, z * f}; }
    double dot(const V3& o) const { return x * o.x + y * o.y + z * o.z; }
    double length() const { return std::sqrt(dot(*this)); }
    V3 unit() const { const double l = length(); return l > 1e-9 ? *this * (1 / l) : V3{}; }
    V3 cross(const V3& o) const { return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x}; }
};
struct Pose {
    V3 a[3], at;
    V3 turn(const V3& p) const { return a[0] * p.x + a[1] * p.y + a[2] * p.z; }
    V3 world(const V3& p) const { return turn(p) + at; }
    V3 turn_back(const V3& p) const { return {a[0].dot(p), a[1].dot(p), a[2].dot(p)}; }
    V3 local(const V3& p) const { return turn_back(p - at); }
};
inline bool pose_of(uintptr_t body, Pose& out) {
    const uintptr_t object = rd<uintptr_t>(body + 0x6c0);
    if (!object) return false;
    const auto m = rd<std::array<double, 16>>(object + 0x18);
    for (int i = 0; i < 3; ++i) out.a[i] = {m[i * 4], m[i * 4 + 1], m[i * 4 + 2]};
    out.at = {m[12], m[13], m[14]};
    for (int i = 0; i < 3; ++i) if (!(std::fabs(out.a[i].length() - 1) < 0.01)) return false;
    return out.at.length() < 1e7;
}
inline V3 centre_of(uintptr_t body) { return {rd<float>(body + 0x6c8), rd<float>(body + 0x6cc), rd<float>(body + 0x6d0)}; }

struct Ram { uintptr_t body; V3 at; float power, radius; std::set<Int3> parts; };
struct Shot { uintptr_t body; std::map<Int3, int> parts; }; // and the damage it does to each
inline int g_hits = 0, g_broke = 0; // for the log: gun hits and fragments on bent vehicles, bent parts they broke; game thread only
inline std::vector<Ram> g_rams;   // under g_bend_lock
inline std::vector<Shot> g_shots; // under g_bend_lock

// Is this hit from the ring of contacts?
inline bool is_contact(uintptr_t body, const float* pos) {
    const uintptr_t data = rd<uintptr_t>(body + 0x1e0), p = reinterpret_cast<uintptr_t>(pos);
    return data && p >= data && p < data + uintptr_t(rd<uint32_t>(body + 0x1e8)) * 0x28;
}
template <class F> void each_cell(uintptr_t body, Int3 a, Int3 b, F f) { // f(cell, component, voxel)
    a = {std::max(a.x, -256), std::max(a.y, -256), std::max(a.z, -256)}, b = {std::min(b.x, 255), std::min(b.y, 255), std::min(b.z, 255)};
    if (a.x > b.x || a.y > b.y || a.z > b.z) return;
    Ring r;
    g_query(body + 0x350, &r, &a, &b);
    for (uint32_t i = 0; r.cap && i < r.count; ++i) {
        const uintptr_t cell = *item(r, i), c = cell ? rd<uintptr_t>(cell) : 0;
        if (c) f(c, rd<Int3>(cell + 8));
    }
    if (r.cap) reinterpret_cast<void(__fastcall*)(uintptr_t)>(g_base + kFree)(r.data);
}
inline bool voxel_of(const V3& mesh, Int3& out) {
    const V3 v = mesh * 4;
    if (!(std::fabs(v.x) < 1000 && std::fabs(v.y) < 1000 && std::fabs(v.z) < 1000)) return false;
    out = {int(std::floor(v.x + 0.5)), int(std::floor(v.y + 0.5)), int(std::floor(v.z + 0.5))};
    return true;
}
inline Int3 plus(const Int3& a, int n) { return {a.x + n, a.y + n, a.z + n}; }

// Right before the game adds a hit's damage, on any thread. Parts that are still there won't disappear if it was a collision.
inline void before_hit(uintptr_t body, const float* pos, float power, float radius) {
    if (g_ram <= 0) return;
    const V3 at{pos[0], pos[1], pos[2]};
    Int3 v;
    if (!voxel_of(at + centre_of(body), v)) return;
    const int reach = 2 + int(std::clamp(radius, 0.0f, 4.0f) * 4);
    if (!is_contact(body, pos)) {
        {
            const std::lock_guard lock(g_bend_lock);
            if (!g_bends.count(body) || g_shots.size() >= 10000) return;
        }
        Shot shot{body, {}};
        each_cell(body, plus(v, -reach), plus(v, reach), [&](uintptr_t c, const Int3& p) {
            // As in 0x504250. The counter itself stops at 50, so it can't tell.
            const double x = p.x - v.x, y = p.y - v.y, z = p.z - v.z, away = std::sqrt(x * x + y * y + z * z);
            const int does = (int(std::clamp(power / 2000, 0.0f, 100.0f)) * 4 - int(away + 0.5)) / 3 + 1;
            if (away > reach - 1 || does <= 0) return;
            int& most = shot.parts[rd<Int3>(c + 0x18)];
            most = std::max(most, does);
        });
        const std::lock_guard lock(g_bend_lock);
        g_shots.push_back(std::move(shot));
        return;
    }
    std::vector<std::pair<Int3, bool>> parts; // and whether it is past the limit
    each_cell(body, plus(v, -reach), plus(v, reach), [&](uintptr_t c, const Int3&) {
        if (soft(rd<uintptr_t>(c + 0x58))) parts.push_back({rd<Int3>(c + 0x18), rd<uint32_t>(c + 8) >= g_limit});
    });
    const std::lock_guard lock(g_bend_lock);
    // Several hits at one spot count as one, the strongest. A full queue takes in no new spots.
    Ram* same = nullptr;
    for (Ram& r : g_rams)
        if (r.body == body && ((r.at - at).length() < 0.75 || (!same && g_rams.size() >= 64))) same = &r;
    if (!same) {
        if (g_rams.size() >= 256) return;
        g_rams.push_back({body, at, power, radius, {}}), same = &g_rams.back();
    }
    Ram& ram = *same;
    if (power > ram.power && (ram.at - at).length() < 0.75) ram.at = at, ram.power = power, ram.radius = radius;
    Bends& b = g_bends[body];
    for (const auto& [p, broken] : parts)
        if (!broken || b.bent.count(p) || b.pending.count(p)) if (ram.parts.insert(p).second) ++b.pending[p];
}

struct Recent { uintptr_t body, other; V3 at; float power; double t; }; // contacts already worked out
inline std::vector<Recent> g_recent; // game thread only
// Where the bodies were in the last half second.
struct Sample { double t; Pose pose; };
struct Track { std::deque<Sample> past; uintptr_t vehicle = 0; Key key{}; int tries = 0; };
inline std::map<uintptr_t, Track> g_tracks; // game thread only
inline int g_restored = 0;                       // for the log; game thread only
// A vehicle went away: keep what is bent, it may come back.
inline void keep(uintptr_t body, const Key& key) {
    const std::lock_guard lock(g_bend_lock);
    const auto b = g_bends.find(body);
    if (b == g_bends.end()) return;
    for (const auto& p : b->second.pending) b->second.bent.try_emplace(p.first, 0);
    b->second.pending.clear();
    static uint32_t count = 0;
    b->second.gone_since = ++count;
    if (key.first && !b->second.bent.empty()) g_kept.try_emplace(key, std::move(b->second)); // one that is still kept is the better one
    g_bends.erase(b);
    // Most of them were deleted and never come back, which nobody tells us: only the last 40 stay.
    auto oldest = g_kept.end();
    int n = 0;
    for (auto i = g_kept.begin(); i != g_kept.end(); ++i)
        if (i->second.gone_since && (++n, oldest == g_kept.end() || i->second.gone_since < oldest->second.gone_since)) oldest = i;
    if (n > 40) g_kept.erase(oldest);
}
// Gives a loaded body back what was kept for it, once its damage is there. True = done with it.
inline bool give_back(uintptr_t body, const Key& key, bool last_try) {
    std::vector<std::pair<Key, Bends>> all; // the bodies of a vehicle could come in another order
    {
        const std::lock_guard lock(g_bend_lock);
        for (auto i = g_kept.lower_bound({key.first, 0}); i != g_kept.end() && i->first.first == key.first; ++i) all.push_back(*i);
    }
    std::stable_partition(all.begin(), all.end(), [&](const auto& k) { return k.first == key; });
    for (auto& [from, b] : all) {
        if (b.bent.empty()) continue;
        Int3 lo = b.bent.begin()->first, hi = lo;
        for (const auto& [p, gun] : b.bent) lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)}, hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        std::map<Int3, uint32_t> parts;
        each_cell(body, lo, hi, [&](uintptr_t c, const Int3&) { if (soft(rd<uintptr_t>(c + 0x58))) parts[rd<Int3>(c + 0x18)] = rd<uint32_t>(c + 8); });
        size_t there = 0, damaged = 0;
        for (const auto& [p, gun] : b.bent)
            if (const auto i = parts.find(p); i != parts.end()) ++there, damaged += i->second != 0;
        if (there * 5 < b.bent.size() * 4) continue;           // not this body
        if (damaged * 2 < there && !(last_try && damaged)) continue; // not all loaded yet, or repaired
        std::erase_if(b.bent, [&](const auto& p) { const auto i = parts.find(p.first); return i == parts.end() || !i->second; });
        {
            const std::lock_guard lock(g_bend_lock);
            Bends& to = g_bends[body];
            to.key = key;
            for (const auto& p : b.bent) to.bent.insert(p);
            for (const auto& p : b.push) to.push.insert(p);
            g_kept.erase(from);
        }
        for (const auto& p : b.bent) mark_box(body, {p.first.x - kReach, p.first.y - kReach, p.first.z - kReach}, {p.first.x + kReach, p.first.y + kReach, p.first.z + kReach});
        ++g_restored;
        return true;
    }
    return all.empty();
}
inline void follow(uintptr_t app, double now) {
    struct Place { uintptr_t vehicle; Key key; };
    std::map<uintptr_t, Place> live; // by body
    const Ring entries = rd<Ring>(app + 0x16a88 + 0x320);
    for (uint32_t i = 0; entries.cap && i < entries.count; ++i) {
        const uintptr_t e = *item(entries, i);
        if (!e || rd<uint8_t>(e) || rd<uint32_t>(e + 0x10) != 5) continue;
        const uintptr_t v = rd<uintptr_t>(e + 8);
        if (!v) continue;
        const Ring bodies = rd<Ring>(v);
        for (uint32_t k = 0; bodies.cap && k < bodies.count; ++k)
            if (const uintptr_t b = *item(bodies, k)) live[b] = {v, {rd<uint32_t>(e + 4), k}};
    }
    {
        static int world = 0;
        const std::lock_guard lock(g_bend_lock);
        if (world != g_world) g_tracks.clear(), g_recent.clear(), g_rams.clear(), g_shots.clear(), world = g_world; // the same address can be another vehicle now
    }
    std::erase_if(g_tracks, [&](const auto& t) {
        const auto i = live.find(t.first);
        if (i != live.end() && i->second.vehicle == t.second.vehicle && i->second.key == t.second.key) return false;
        keep(t.first, t.second.key);
        return true;
    });
    for (const auto& [body, place] : live) {
        const auto [found, fresh] = g_tracks.try_emplace(body);
        Track& t = found->second;
        if (fresh) {
            t.vehicle = place.vehicle, t.key = place.key;
            const std::lock_guard lock(g_bend_lock);
            const auto i = g_kept.lower_bound({t.key.first, 0});
            if (i != g_kept.end() && i->first.first == t.key.first) t.tries = 600;
        }
        // At once, then twice a second for 10 seconds.
        if (t.tries > 0 && --t.tries % 30 == 29 && give_back(body, t.key, false)) t.tries = 0;
        if (t.tries == 1) {
            give_back(body, t.key, true), t.tries = 0;
            const std::lock_guard lock(g_bend_lock);
            g_kept.erase(t.key); // repaired or changed
        }
        Pose p;
        if (!pose_of(body, p)) { t.past.clear(); continue; }
        t.past.push_back({now, p});
        while (t.past.size() > 40 || now - t.past.front().t > 0.5) t.past.pop_front();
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
    V3 best;
    const size_t n = std::min(a.past.size(), b.past.size());
    const auto sample = [](const Track& t, size_t i) -> const Sample& { return t.past[t.past.size() - 1 - i]; };
    if (!n) return best;
    const V3 pa = a.past.back().pose.local(at), pb = b.past.back().pose.local(at);
    for (size_t i = 0, j = 0; i < n; ++i) {
        while (j < n && sample(a, i).t - sample(a, j).t < 0.05) ++j;
        if (j >= n) break;
        const double dt = sample(a, i).t - sample(a, j).t;
        if (sample(b, i).t != sample(a, i).t || sample(b, j).t != sample(a, j).t) break;
        const V3 v = (sample(a, i).pose.world(pa) - sample(a, j).pose.world(pa) - sample(b, i).pose.world(pb) + sample(b, j).pose.world(pb)) * (1 / dt);
        if (v.length() < 300 && v.length() > best.length()) best = v; // faster = somebody was teleported
    }
    return best;
}

// A picture of one body from the side the hit came from: how far each spot sticks out.
constexpr int kMap = 81;           // cells
constexpr double kCell = 0.125;    // metres
constexpr double kHalf = kMap / 2 * kCell;
constexpr float kNone = -1e9f;
using Map = std::array<float, kMap * kMap>;
struct View { V3 u, v, d; }; // d = the way the hit went
inline void splat(Map& m, double u, double v, float s) { // a voxel as a disc that just covers its face
    constexpr double r = 0.18;
    const int x0 = std::max(0, int(std::ceil((u - r + kHalf) / kCell))), x1 = std::min(kMap - 1, int(std::floor((u + r + kHalf) / kCell)));
    const int y0 = std::max(0, int(std::ceil((v - r + kHalf) / kCell))), y1 = std::min(kMap - 1, int(std::floor((v + r + kHalf) / kCell)));
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
            const double a = x * kCell - kHalf - u, b = y * kCell - kHalf - v;
            if (a * a + b * b > r * r) continue;
            float& c = m[y * kMap + x];
            c = std::max(c, s + 0.125f);
        }
}
inline float look_up(const Map& m, double u, double v) {
    const int x = int(std::lround((u + kHalf) / kCell)), y = int(std::lround((v + kHalf) / kCell));
    return x < 0 || y < 0 || x >= kMap || y >= kMap ? kNone : m[y * kMap + x];
}

// How far apart two bodies can look when they touch: blocks are measured from their middle, and a client sees them a bit late.
inline double tolerance(double speed) { return 0.6 + std::min(speed * 0.1, 1.5); }
// What the game damages around a hit (0x504250): the smaller of its reach and where the amount gets to 0.
inline double damaged_reach(float power, float radius) {
    return 0.25 * std::min(std::min(16.0, 1.0 + int(4 * std::max(radius, 0.0f))), 4.0 * int(std::clamp(power / 2000, 0.0f, 100.0f)) + 2.5);
}

// Which way is into the hull at a contact with something we know nothing about: from the open faces of the blocks around it. at = the
// contact from the centre of mass, way = how the other thing moved. Both decide which side of a thin wall is the outside.
inline V3 into_hull(const std::vector<V3>& mine, const V3& at, const V3& way) {
    if (mine.empty()) return way;
    std::set<Int3> cells; // mine is on a 0.25 m grid with some offset
    const V3 o = mine[0];
    const auto cell = [&](const V3& p) { return Int3{int(std::lround((p.x - o.x) * 4)), int(std::lround((p.y - o.y) * 4)), int(std::lround((p.z - o.z) * 4))}; };
    double nearest = 1e9;
    for (const V3& p : mine) nearest = std::min(nearest, p.length());
    for (const V3& p : mine) if (p.length() < nearest + 1.75) cells.insert(cell(p));
    V3 sum;
    const double w[3] = {way.x, way.y, way.z}, c[3] = {-at.x, -at.y, -at.z};
    for (const V3& p : mine) {
        const double weight = 1 - (p.length() - nearest) / 1.25;
        if (weight <= 0) continue;
        const Int3 q = cell(p);
        for (int axis = 0; axis < 3; ++axis) {
            const double in = std::fabs(w[axis]) > 0.5 ? w[axis] : std::fabs(c[axis]) > 0.3 ? c[axis] : std::fabs(w[axis]) > 0.1 ? w[axis] : 0;
            for (const int side : {-1, 1}) {
                if (in * side > 0) continue; // an inner side; with in 0 both count and cancel out
                const Int3 next{q.x + (axis == 0 ? side : 0), q.y + (axis == 1 ? side : 0), q.z + (axis == 2 ? side : 0)};
                if (cells.count(next)) continue;
                (axis == 0 ? sum.x : axis == 1 ? sum.y : sum.z) -= side * weight;
            }
        }
    }
    return sum.length() > 0.5 ? sum.unit() : way;
}

struct Pressed { bool touched = false, again = false; double speed = 0, depth = 0; int corners = 0; };
// Presses body h into body t. h 0 = a dock, the ground: nobody tells us its shape, so it makes a round dent. at = the contact from t's centre of mass.
inline Pressed press(uintptr_t t, uintptr_t h, const Ram& ram) {
    Pressed out;
    Track still; // something that doesn't move
    if (!h) for (const Sample& s : g_tracks[t].past) still.past.push_back({s.t, {{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, {}}});
    const Track& hitter = h ? g_tracks[h] : still;
    const Pose tp = g_tracks[t].past.back().pose, hp = hitter.past.back().pose;
    const V3 place = tp.world(ram.at), tc = centre_of(t), hc = h ? centre_of(h) : V3{};
    const V3 at_h = hp.local(place);
    const V3 speed = approach(hitter, g_tracks[t], place);
    out.speed = speed.length();
    out.touched = true;
    if (out.speed < 0.3) return out; // resting against each other
    // Everything of both bodies near the contact, measured from it in t's axes.
    std::vector<V3> mine, theirs;
    Int3 tv, hv;
    if (!voxel_of(ram.at + tc, tv) || (h && !voxel_of(at_h + hc, hv))) return out;
    const double edge = damaged_reach(ram.power, ram.radius);
    const int box = 20;
    load_bent(t);
    std::set<Int3> machines;
    each_cell(t, plus(tv, -box), plus(tv, box), [&](uintptr_t c, const Int3& p) {
        if (gone(c)) return;
        mine.push_back(V3{p.x * 0.25, p.y * 0.25, p.z * 0.25} - tc - ram.at);
        const uintptr_t def = rd<uintptr_t>(c + 0x58);
        if (!soft(def) || (rd<uint32_t>(def + 0xb8) > 1 && rd<uint32_t>(def + 0x2ac) == 9)) machines.insert(p);
    });
    if (h) load_bent(h);
    if (h) each_cell(h, plus(hv, -box), plus(hv, box), [&](uintptr_t c, const Int3& p) {
        if (!gone(c)) theirs.push_back(tp.local(hp.world(V3{p.x * 0.25, p.y * 0.25, p.z * 0.25} - hc)) - ram.at);
    });
    if (mine.empty() || (h && theirs.empty())) return out;
    // Which way the surfaces face: from the middle of their nearest part to the middle of ours. A ship that slides along the hull
    // then still presses inwards.
    const auto middle = [](const std::vector<V3>& all) {
        double nearest = 1e9;
        for (const V3& p : all) nearest = std::min(nearest, p.length());
        V3 sum;
        int n = 0;
        for (const V3& p : all) if (p.length() < nearest + 1) sum = sum + p, ++n;
        return sum * (1.0 / n);
    };
    const V3 way = tp.turn_back(speed).unit(), facing = h ? (middle(mine) - middle(theirs)).unit() : into_hull(mine, ram.at, way);
    View view;
    view.d = !h ? facing : facing.dot(way) <= 0.05 ? (facing.length() > 0.5 ? facing : way) : (facing + way).unit();
    view.u = view.d.cross(std::fabs(view.d.y) < 0.8 ? V3{0, 1, 0} : V3{1, 0, 0}).unit(), view.v = view.d.cross(view.u);
    // Long ways through a ship are stiffer than short ones: a bow gives less than the side it hits.
    const double long_t = std::fabs(ram.at.dot(view.d)) + 0.5, long_h = std::fabs(at_h.dot(hp.turn_back(tp.turn(view.d)))) + 0.5;
    out.depth = g_ram * (1 - std::exp(-double(ram.power) / 8000)) * (h ? long_h / (long_t + long_h) : 0.8);
    if (!(out.depth > 0.02)) return out;

    static thread_local Map front, back, deep; // their front, our near side (negated), how deep it is pressed in
    front.fill(kNone), back.fill(kNone), deep.fill(0);
    for (const V3& p : theirs) {
        const double s = p.dot(view.d);
        if (std::fabs(s) < 4) splat(front, p.dot(view.u), p.dot(view.v), float(s));
    }
    if (!h)
        for (int i = 0; i < kMap * kMap; ++i) {
            const double u = i % kMap * kCell - kHalf, v = i / kMap * kCell - kHalf;
            front[i] = float((u * u + v * v) / -4); // a ball of 2 m
        }
    for (const V3& p : mine) {
        const double s = p.dot(view.d);
        if (std::fabs(s) < 3) splat(back, p.dot(view.u), p.dot(view.v), float(-s));
    }
    // Bodies don't really go into each other, and a client sees them a bit late. So slide the other ship along the line until its
    // deepest spot near the contact is in by exactly the depth.
    float most = kNone;
    for (const double near_by : {0.3, 0.75, 1.5, 3.0}) {
        if (h && near_by < 1) continue; // a ball lands right at the contact, a ship where it sticks out most
        for (int i = 0; i < kMap * kMap; ++i) {
            const double u = i % kMap * kCell - kHalf, v = i / kMap * kCell - kHalf;
            if (front[i] > kNone && back[i] > kNone && u * u + v * v < near_by * near_by) most = std::max(most, front[i] + back[i]);
        }
        if (most > kNone) break;
    }
    if (most == kNone && !h) return out;
    if (h && most < -tolerance(out.speed)) { // they passed next to each other
        out.touched = false;
        return out;
    }
    const float slide = float(out.depth) - most, limit = float(out.depth);
    for (int i = 0; i < kMap * kMap; ++i)
        if (front[i] > kNone && back[i] > kNone) deep[i] = std::clamp(front[i] + back[i] + slide, 0.0f, limit);
    // The plating around it gets pulled in too: at most 45 degrees.
    constexpr float flat = float(kCell), slant = flat * 1.4142f;
    const auto pull = [&](int x, int y, int dx, int dy) {
        const int a = x + dx, b = y + dy;
        if (a >= 0 && b >= 0 && a < kMap && b < kMap) deep[y * kMap + x] = std::max(deep[y * kMap + x], deep[b * kMap + a] - (dx && dy ? slant : flat));
    };
    for (int y = 0; y < kMap; ++y) for (int x = 0; x < kMap; ++x) pull(x, y, -1, 0), pull(x, y, -1, -1), pull(x, y, 0, -1), pull(x, y, 1, -1);
    for (int y = kMap; y-- > 0;) for (int x = kMap; x-- > 0;) pull(x, y, 1, 0), pull(x, y, 1, 1), pull(x, y, 0, 1), pull(x, y, -1, 1);

    // Move the corners of our blocks. The first layer goes in all the way, what is behind it less and less, so nothing turns inside out.
    std::set<Int3> corners;
    for (const V3& p : mine) {
        Int3 q;
        if (std::hypot(p.dot(view.u), p.dot(view.v)) > edge + 0.25 || !voxel_of(p + ram.at + tc, q)) continue;
        for (int i = 0; i < 8; ++i) corners.insert({q.x + (i & 1), q.y + (i >> 1 & 1), q.z + (i >> 2)});
    }
    struct Move { Int3 corner; V3 from; double in, behind, length; };
    std::vector<Move> moves;
    for (const Int3& c : corners) {
        const V3 mesh{(c.x - 0.5) * 0.25, (c.y - 0.5) * 0.25, (c.z - 0.5) * 0.25}, p = mesh - tc - ram.at;
        const double u = p.dot(view.u), v = p.dot(view.v), s = p.dot(view.d), away = std::hypot(u, v) / edge; // the same for all layers of a wall
        const float in = look_up(deep, u, v), near_side = look_up(back, u, v);
        if (in <= 0.01f || away >= 1) continue;
        const double fade = std::min(1.0, 3 * (1 - away)); // nothing jumps at the edge of the damage
        const double behind = std::max(0.0, near_side > kNone ? s + near_side : s), length = 2 * in + 0.75;
        moves.push_back({c, mesh, in * fade, behind, length});
    }
    // Each layer that was b behind the surface is pressed to b + in at the surface, and less and less until nothing moves at length.
    // This never changes the order of the layers. A dent that is already there: the deeper one counts, also when the same hit comes
    // again. One from the other side of a thin hull is pressed back from where it is now.
    std::vector<std::pair<Int3, V3>> done;
    {
        const std::lock_guard lock(g_bend_lock);
        const auto& push = g_bends[t].push;
        for (const Move& m : moves) {
            const auto old = push.find(m.corner);
            done.push_back({m.corner, old == push.end() ? V3{} : V3{old->second.d[0], old->second.d[1], old->second.d[2]}});
        }
    }
    for (size_t k = 0; k < moves.size(); ++k) {
        const Move& m = moves[k];
        const V3 was = done[k].second;
        const double w = was.dot(view.d), b = m.behind + std::min(w, 0.0), pressed = b < m.length ? b + m.in * (1 - b / m.length) : b;
        double go = std::max(w, pressed - m.behind);
        // Machines keep their shape, so the hull stops in front of them.
        for (double a = 0.05; a < go + 0.1; a += 0.1) {
            bool blocked = false;
            for (int i = 0; i < 4; ++i) { // a corner on a machine's edge is at the machine too
                Int3 q;
                blocked |= voxel_of(m.from + view.d * a + view.u * (i & 1 ? 0.06 : -0.06) + view.v * (i & 2 ? 0.06 : -0.06), q) && machines.count(q);
            }
            if (blocked) { go = std::max(w, a - 0.15); break; }
        }
        V3 now = was + view.d * (go - w);
        if (now.length() > g_ram) now = now * (g_ram / now.length());
        done[k].second = now, moves[k].in = (now - was).length();
    }
    const std::lock_guard lock(g_bend_lock);
    auto& push = g_bends[t].push;
    for (size_t k = 0; k < moves.size(); ++k)
        if (const V3& now = done[k].second; moves[k].in > 0.01) push[moves[k].corner] = {{float(now.x), float(now.y), float(now.z)}, 0}, ++out.corners;
    return out;
}

inline void not_pending(Bends& b, const Int3& p) {
    const auto i = b.pending.find(p);
    if (i != b.pending.end() && --i->second <= 0) b.pending.erase(i);
}
template <class Parts> void mark_parts(uintptr_t body, const Parts& parts) {
    if (parts.empty()) return;
    Int3 a = *parts.begin(), b = a;
    for (const Int3& p : parts) a = {std::min(a.x, p.x), std::min(a.y, p.y), std::min(a.z, p.z)}, b = {std::max(b.x, p.x), std::max(b.y, p.y), std::max(b.z, p.z)};
    mark_box(body, plus(a, -kReach - 1), plus(b, kReach + 1));
}

// The other vehicle's body nearest to a place, if it is close enough to touch. 0 = the ground, or something without blocks.
inline uintptr_t who_hit(uintptr_t body, const V3& place) {
    const auto me = g_tracks.find(body);
    double best = 1e9;
    uintptr_t found = 0;
    for (const auto& [other, track] : g_tracks) {
        if (track.vehicle == me->second.vehicle || track.past.empty()) continue;
        const V3 mesh = track.past.back().pose.local(place) + centre_of(other);
        Int3 v;
        if (!voxel_of(mesh, v)) continue;
        const double limit = tolerance(approach(track, me->second, place).length());
        const int reach = int(limit * 4) + 1;
        each_cell(other, plus(v, -reach), plus(v, reach), [&](uintptr_t, const Int3& p) {
            const double far_off = (V3{p.x * 0.25, p.y * 0.25, p.z * 0.25} - mesh).length();
            if (far_off < limit && far_off < best) best = far_off, found = other;
        });
    }
    return found;
}

// On the game thread, once a step. Takes contacts until time() says stop, but at least one. told(ram, what it did) is for the log.
template <class Time, class Told> void rams(uintptr_t app, double now, Time time, Told told) {
    if (g_ram <= 0) return;
    follow(app, now);
    std::erase_if(g_recent, [&](const Recent& r) { return now - r.t > 0.25 || !g_tracks.count(r.other ? r.other : r.body); });
    std::vector<Shot> shots;
    std::map<uintptr_t, std::set<Int3>> broke;
    {
        const std::lock_guard lock(g_bend_lock);
        shots.swap(g_shots);
        // Gunfire breaks bent plating once it did as much as it takes for a whole block. One hit is not enough: a crash can make
        // things explode, and the fragments would take away everything it bent.
        for (const Shot& s : shots) {
            const auto b = g_bends.find(s.body);
            if (b == g_bends.end()) continue;
            ++g_hits;
            for (const auto& [p, does] : s.parts) {
                const auto i = b->second.bent.find(p);
                if (i == b->second.bent.end() || (i->second += does) < int(g_limit)) continue;
                b->second.bent.erase(i), broke[s.body].insert(p), ++g_broke;
                for (Ram& r : g_rams) // also while the ships still touch
                    if (r.body == s.body && r.parts.erase(p)) not_pending(b->second, p);
            }
        }
    }
    for (const auto& [body, parts] : broke) if (g_tracks.count(body)) mark_parts(body, parts);
    do {
        Ram ram;
        {
            const std::lock_guard lock(g_bend_lock);
            if (g_rams.empty()) return;
            ram = std::move(g_rams.front()), g_rams.erase(g_rams.begin());
        }
        const auto me = g_tracks.find(ram.body);
        if (me == g_tracks.end()) continue; // unloaded
        const bool placed = !me->second.past.empty();
        // Ships that scrape or push hit the same spot every tick: four times a second is enough.
        const auto last = !placed ? g_recent.end() : std::find_if(g_recent.begin(), g_recent.end(), [&](const Recent& r) {
            return r.body == ram.body && (r.at - ram.at).length() < 0.5 && ram.power < r.power * 1.3f;
        });
        uintptr_t other = 0;
        Pressed did;
        if (last != g_recent.end()) other = last->other, did.touched = did.again = true;
        else if (!placed) did.touched = true; // can't tell, but don't let the hull vanish
        else {
            other = who_hit(ram.body, me->second.past.back().pose.world(ram.at));
            if (other) did = press(ram.body, other, ram);
            if (!did.touched) other = 0, did = press(ram.body, 0, ram);
            if (did.touched) g_recent.push_back({ram.body, other, ram.at, ram.power, now});
        }
        {
            const std::lock_guard lock(g_bend_lock);
            Bends& b = g_bends[ram.body];
            for (const Int3& p : ram.parts) {
                not_pending(b, p);
                if (did.touched) b.bent.try_emplace(p, 0);
            }
        }
        mark_parts(ram.body, ram.parts);
        const V3 mesh = ram.at + centre_of(ram.body);
        Int3 v;
        const int reach = 3 + kReach + int(std::clamp(ram.radius, 0.75f, 4.0f) * 4);
        if (voxel_of(mesh, v)) mark_box(ram.body, plus(v, -reach), plus(v, reach));
        told(ram, other, did);
    } while (time());
}
} // namespace holes
