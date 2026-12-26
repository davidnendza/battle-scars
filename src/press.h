// Presses the front of one body into another: the hull takes the shape of what hit it.
//
// We look at both from the side the hit came from. A relief says how far each spot sticks out: the front of the thing that hits, and the
// near side of the hull. Where they overlap is how deep the hull is pressed in, and the corners of its blocks move by that.
#pragma once
#include "tracks.h"

namespace holes {
inline float g_ram = 1; // deepest dent in metres, 0 = off

struct Ram { uintptr_t body; V3 at; float power, radius; std::set<Int3> parts; }; // a contact; at = from the body's centre of mass
struct Pressed { // what a contact did; other = the body that hit, 0 = a dock, the ground
    uintptr_t other = 0;
    bool touched = false, again = false;
    double speed = 0, depth = 0;
    int corners = 0;
};

struct View { V3 u, v, d; }; // d = the way the hit went, u and v across it
class Relief {
public:
    static constexpr int kSpots = 81; // on each side
    static constexpr double kSpot = 0.125; // metres
    static constexpr float kNone = -1e9f;

    void fill(float height) { heights_.fill(height); }
    template <class F> void each_spot(F f) const { // f(u, v, number)
        for (int i = 0; i < kSpots * kSpots; ++i) f(i % kSpots * kSpot - kHalf, i / kSpots * kSpot - kHalf, i);
    }
    float& operator[](int i) { return heights_[i]; }
    float operator[](int i) const { return heights_[i]; }
    float at(double u, double v) const {
        const int x = int(std::lround((u + kHalf) / kSpot)), y = int(std::lround((v + kHalf) / kSpot));
        return has(x, y) ? heights_[y * kSpots + x] : kNone;
    }
    void add_voxel(double u, double v, double height) { // as a disc that just covers its face
        constexpr double r = 0.18;
        const auto first = [](double from) { return std::max(0, int(std::ceil((from + kHalf) / kSpot))); };
        const auto last = [](double to) { return std::min(kSpots - 1, int(std::floor((to + kHalf) / kSpot))); };
        const int x0 = first(u - r), x1 = last(u + r), y1 = last(v + r);
        for (int y = first(v - r); y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const double a = x * kSpot - kHalf - u, b = y * kSpot - kHalf - v;
                float& spot = heights_[y * kSpots + x];
                if (a * a + b * b <= r * r) spot = std::max(spot, float(height) + 0.125f);
            }
    }
    void limit_slope() { // to 45 degrees, by raising what is around a high spot
        constexpr float flat = float(kSpot), slant = flat * 1.4142f;
        const auto pull = [&](int x, int y, int dx, int dy) {
            if (!has(x + dx, y + dy)) return;
            float& spot = heights_[y * kSpots + x];
            spot = std::max(spot, heights_[(y + dy) * kSpots + x + dx] - (dx && dy ? slant : flat));
        };
        for (int y = 0; y < kSpots; ++y)
            for (int x = 0; x < kSpots; ++x) pull(x, y, -1, 0), pull(x, y, -1, -1), pull(x, y, 0, -1), pull(x, y, 1, -1);
        for (int y = kSpots; y-- > 0;)
            for (int x = kSpots; x-- > 0;) pull(x, y, 1, 0), pull(x, y, 1, 1), pull(x, y, 0, 1), pull(x, y, -1, 1);
    }

private:
    static constexpr double kHalf = kSpots / 2 * kSpot;
    static bool has(int x, int y) { return x >= 0 && y >= 0 && x < kSpots && y < kSpots; }
    std::array<float, kSpots * kSpots> heights_;
};

// How far apart two bodies can look when they touch: blocks are measured from their middle, and a client sees them a bit late.
inline double tolerance(double speed) { return 0.6 + std::min(speed * 0.1, 1.5); }

inline double nearest_of(const std::vector<V3>& places) {
    double nearest = 1e9;
    for (const V3& p : places) nearest = std::min(nearest, p.length());
    return nearest;
}
// The middle of the part that is nearest to the contact.
inline V3 middle_of_nearest(const std::vector<V3>& places) {
    const double nearest = nearest_of(places);
    V3 sum;
    int n = 0;
    for (const V3& p : places) if (p.length() < nearest + 1) sum += p, ++n;
    return sum * (1.0 / n);
}
// Which way is into the hull at a contact with something we know nothing about: from the open faces of the blocks around it. at = the
// contact from the centre of mass, way = how the other thing moved. Both decide which side of a thin wall is the outside.
inline V3 into_hull(const std::vector<V3>& mine, const V3& at, const V3& way) {
    const V3 origin = mine[0]; // they are on a 0.25 m grid with some offset
    const auto cell_of = [&](const V3& p) {
        const V3 v = (p - origin) * 4;
        return Int3{int(std::lround(v.x)), int(std::lround(v.y)), int(std::lround(v.z))};
    };
    const double nearest = nearest_of(mine);
    std::set<Int3> cells;
    for (const V3& p : mine) if (p.length() < nearest + 1.75) cells.insert(cell_of(p));
    V3 inwards; // along each axis, 0 = can't tell
    for (int axis = 0; axis < 3; ++axis) {
        const double moving = way[axis], to_centre = -at[axis];
        inwards[axis] = std::fabs(moving) > 0.5 ? moving : std::fabs(to_centre) > 0.3 ? to_centre : std::fabs(moving) > 0.1 ? moving : 0;
    }
    V3 sum;
    for (const V3& p : mine) {
        const double weight = 1 - (p.length() - nearest) / 1.25;
        if (weight <= 0) continue;
        const Int3 cell = cell_of(p);
        for (int axis = 0; axis < 3; ++axis)
            for (const int side : {-1, 1}) {
                if (inwards[axis] * side > 0) continue; // an inner side; with 0 both count and cancel out
                const Int3 step{axis == 0 ? side : 0, axis == 1 ? side : 0, axis == 2 ? side : 0};
                if (!cells.count(cell + step)) sum[axis] -= side * weight;
            }
    }
    return sum.length() > 0.5 ? sum.unit() : way;
}
// The way to press. At a ship that is the way the surfaces face: from the middle of their nearest part to the middle of ours, so one that
// slides along the hull still presses inwards.
inline View view_of(const std::vector<V3>& mine, const std::vector<V3>& theirs, const V3& at, const V3& way) {
    View view;
    if (theirs.empty()) view.d = into_hull(mine, at, way);
    else {
        const V3 facing = (middle_of_nearest(mine) - middle_of_nearest(theirs)).unit();
        view.d = facing.dot(way) > 0.05 ? (facing + way).unit() : facing.length() > 0.5 ? facing : way;
    }
    view.u = view.d.cross(std::fabs(view.d.y) < 0.8 ? V3{0, 1, 0} : V3{1, 0, 0}).unit();
    view.v = view.d.cross(view.u);
    return view;
}

// How far the front is in the hull at its deepest spot near the contact. kNone = nowhere. A ball lands right at the contact, a ship
// where it sticks out most.
inline float deepest_overlap(const Relief& front, const Relief& back, bool ship) {
    float most = Relief::kNone;
    for (const double near_by : {0.3, 0.75, 1.5, 3.0}) {
        if (ship && near_by < 1) continue;
        front.each_spot([&](double u, double v, int i) {
            if (front[i] > Relief::kNone && back[i] > Relief::kNone && u * u + v * v < near_by * near_by) most = std::max(most, front[i] + back[i]);
        });
        if (most > Relief::kNone) break;
    }
    return most;
}

// One corner of the hull that moves.
struct Move { Int3 corner; V3 from; double in, behind, length; V3 was, now; };
// The corners within reach of the hit. The first layer goes in all the way, what is behind it less and less, so nothing turns inside out.
// mine is from the contact, contact is in the mesh.
inline std::vector<Move> corners_to_move(const std::vector<V3>& mine, const V3& contact, const View& view, double edge, const Relief& deep, const Relief& back) {
    std::set<Int3> corners;
    for (const V3& p : mine) {
        Int3 voxel;
        if (std::hypot(p.dot(view.u), p.dot(view.v)) > edge + 0.25 || !voxel_of(p + contact, voxel)) continue;
        for (int i = 0; i < 8; ++i) corners.insert(voxel + cube_corner(i));
    }
    std::vector<Move> moves;
    for (const Int3& c : corners) {
        const V3 from = place_of_corner(c), p = from - contact;
        const double u = p.dot(view.u), v = p.dot(view.v), s = p.dot(view.d), away = std::hypot(u, v) / edge; // the same for all layers of a wall
        const float in = deep.at(u, v), near_side = back.at(u, v);
        if (in <= 0.01f || away >= 1) continue;
        const double fade = std::min(1.0, 3 * (1 - away)); // nothing jumps at the edge of the damage
        const double behind = std::max(0.0, near_side > Relief::kNone ? s + near_side : s);
        moves.push_back({c, from, in * fade, behind, 2 * in + 0.75, {}, {}});
    }
    return moves;
}
// How far a corner can go before it is at a machine. Those keep their shape, so the hull stops in front of them.
inline double free_way(const V3& from, const View& view, double go, const std::set<Int3>& machines) {
    for (double a = 0.05; a < go + 0.1; a += 0.1)
        for (int i = 0; i < 4; ++i) { // a corner on a machine's edge is at the machine too
            Int3 voxel;
            const V3 place = from + view.d * a + view.u * (i & 1 ? 0.06 : -0.06) + view.v * (i & 2 ? 0.06 : -0.06);
            if (voxel_of(place, voxel) && machines.count(voxel)) return a - 0.15;
        }
    return go;
}
// Each layer that was b behind the surface is pressed to b + in at the surface, and less and less until nothing moves at length. This never
// changes the order of the layers. A dent that is already there: the deeper one counts, also when the same hit comes again. One from the
// other side of a thin hull is pressed back from where it is now.
inline V3 pressed_to(const Move& m, const View& view, const std::set<Int3>& machines) {
    const double was = m.was.dot(view.d), b = m.behind + std::min(was, 0.0);
    const double layer = b < m.length ? b + m.in * (1 - b / m.length) : b;
    const double go = std::max(was, free_way(m.from, view, std::max(was, layer - m.behind), machines));
    const V3 now = m.was + view.d * (go - was);
    return now.length() > g_ram ? now * (g_ram / now.length()) : now;
}
// Moves the corners of a body. Returns how many.
inline int move_corners(uintptr_t body, std::vector<Move>& moves, const View& view, const std::set<Int3>& machines) {
    {
        const std::lock_guard lock(g_bend_lock);
        const auto& push = g_bends[body].push;
        for (Move& m : moves)
            if (const auto old = push.find(m.corner); old != push.end()) m.was = wide(old->second.d);
    }
    for (Move& m : moves) m.now = pressed_to(m, view, machines);
    int moved = 0;
    const std::lock_guard lock(g_bend_lock);
    auto& push = g_bends[body].push;
    for (const Move& m : moves)
        if ((m.now - m.was).length() > 0.01) push[m.corner] = {narrow(m.now), 0}, ++moved;
    return moved;
}

// f(part, its voxel, its middle from the centre of mass) for what is still there of a body around a place, which is from there too.
// False: the place makes no sense.
template <class F> bool each_part_near(uintptr_t body, const V3& place, F f) {
    constexpr int kAround = 20; // voxels
    const V3 centre = centre_of(body);
    Int3 middle;
    if (!voxel_of(place + centre, middle)) return false;
    load_bent(body);
    each_cell(body, Box::around(middle, kAround), [&](const Part& part, const Int3& voxel) {
        if (!gone(part)) f(part, voxel, middle_of(voxel) - centre);
    });
    return true;
}
// Presses body other into the ram's body. other 0 = a dock, the ground: nobody tells us its shape, so it makes a round dent.
inline Pressed press(uintptr_t other, const Ram& ram) {
    const uintptr_t body = ram.body;
    const Track& me = g_tracks[body];
    Track still; // something that doesn't move
    if (!other) for (const Sample& s : me.past) still.past.push_back({s.t, {{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, {}}});
    const Track& hitter = other ? g_tracks[other] : still;
    const Pose my_pose = me.past.back().pose, their_pose = hitter.past.back().pose;
    const V3 place = my_pose.world(ram.at), at_theirs = their_pose.local(place);
    const V3 speed = approach(hitter, me, place);
    Pressed out;
    out.other = other, out.touched = true, out.speed = speed.length();
    if (out.speed < 0.3) return out; // resting against each other

    // Everything of both bodies near the contact, measured from it in our axes.
    std::vector<V3> mine, theirs;
    std::set<Int3> machines;
    const bool found = each_part_near(body, ram.at, [&](const Part& part, const Int3& voxel, const V3& p) {
        mine.push_back(p - ram.at);
        if (stiff(part.definition())) machines.insert(voxel);
    });
    if (!found || mine.empty()) return out;
    if (other) each_part_near(other, at_theirs, [&](const Part&, const Int3&, const V3& p) { theirs.push_back(my_pose.local(their_pose.world(p)) - ram.at); });
    if (other && theirs.empty()) return out;

    const View view = view_of(mine, theirs, ram.at, my_pose.turn_back(speed).unit());
    // Long ways through a ship are stiffer than short ones: a bow gives less than the side it hits.
    const double my_length = std::fabs(ram.at.dot(view.d)) + 0.5;
    const double their_length = std::fabs(at_theirs.dot(their_pose.turn_back(my_pose.turn(view.d)))) + 0.5;
    const double share = other ? their_length / (my_length + their_length) : 0.8;
    out.depth = g_ram * (1 - std::exp(-double(ram.power) / 8000)) * share;
    if (!(out.depth > 0.02)) return out;

    static thread_local Relief front, back, deep; // their front, our near side (negated), how deep it is pressed in
    front.fill(Relief::kNone), back.fill(Relief::kNone), deep.fill(0);
    const auto add = [&](Relief& to, const V3& p, double height, double most) {
        if (std::fabs(height) < most) to.add_voxel(p.dot(view.u), p.dot(view.v), height);
    };
    for (const V3& p : mine) add(back, p, -p.dot(view.d), 3);
    for (const V3& p : theirs) add(front, p, p.dot(view.d), 4);
    if (!other) front.each_spot([&](double u, double v, int i) { front[i] = float((u * u + v * v) / -4); }); // a ball of 2 m
    const float overlap = deepest_overlap(front, back, other != 0);
    if (other && overlap < -tolerance(out.speed)) { // they passed next to each other
        out.touched = false;
        return out;
    }
    if (overlap == Relief::kNone) return out;
    // Bodies don't really go into each other, and a client sees them a bit late. So slide the other ship along the line until its deepest
    // spot near the contact is in by exactly the depth. The plating around it gets pulled in too.
    const float depth = float(out.depth), slide = depth - overlap;
    deep.each_spot([&](double, double, int i) {
        if (front[i] > Relief::kNone && back[i] > Relief::kNone) deep[i] = std::clamp(front[i] + back[i] + slide, 0.0f, depth);
    });
    deep.limit_slope();
    auto moves = corners_to_move(mine, ram.at + centre_of(body), view, damaged_reach(ram.power, ram.radius), deep, back);
    out.corners = move_corners(body, moves, view, machines);
    return out;
}
} // namespace holes
