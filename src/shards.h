// Torn metal: what a destroyed block leaves behind, so that a hole doesn't look like a way through. You still bump into it.
//
// Every torn voxel has a hub near its middle. Strips run from there to the hull around it and to the torn voxels next to it, where both
// sides work out the same joint, so that the metal hangs together across the whole hole, also from chunk to chunk. Plates fill some of
// the corners between two strips, and spikes stick out of the hull's edge. Everything comes from a hash of the place: it looks the same
// each time, and there is nothing to save. A window only leaves teeth in its frame.
#pragma once
#include "dents.h"

namespace holes {
// Random numbers that are always the same for one place.
class Dice {
public:
    Dice(const Int3& p, int what) : h_(uint32_t(p.x) * 73856093u ^ uint32_t(p.y) * 19349663u ^ uint32_t(p.z) * 83492791u ^ uint32_t(what) * 2654435761u) {}
    float roll(float lo, float hi) {
        h_ += 0x9e3779b9u;
        uint32_t v = (h_ ^ h_ >> 16) * 0x85ebca6bu;
        v = (v ^ v >> 13) * 0xc2b2ae35u, v ^= v >> 16;
        return lo + (hi - lo) * float(v & 0xffffff) / float(0xffffff);
    }
    bool chance(float p) { return roll(0, 1) < p; }
private:
    uint32_t h_;
};

class Shards {
public:
    // The torn metal of the field's chunk, four corners for each face.
    const std::vector<Vertex>& make(const Field& field) {
        out_.clear();
        if (!load(field)) return out_;
        for (const Torn& t : torn_)
            if (inside(t.at, kReach, kReach + kChunk - 1) && in_sight(t.at)) tear(t, t.at + field.lo());
        return out_;
    }

private:
    enum Kind : uint8_t { kAir, kOther, kHull, kTorn, kPane }; // kOther: a machine or a bare pipe. kPane: a destroyed window
    struct Torn { Part part; Int3 at; };
    struct Joint { V3f at, across; }; // where a strip crosses from one voxel to the next, and half its width there

    // Voxels count from the field's first one, as in Field.
    Kind kind_[kCells];
    std::vector<Torn> torn_;
    std::vector<Vertex> out_;

    static Int3 step(int axis, int side) { return {axis == 0 ? side : 0, axis == 1 ? side : 0, axis == 2 ? side : 0}; }
    static V3f along(int axis, float length) {
        V3f v;
        v[axis] = length;
        return v;
    }
    static Kind kind_of(const Part& part) {
        const Definition def = part.definition();
        if (!def.at) return kOther;
        const bool block = def.type() == 0 || (def.type() == 6 && soft(def) && def.has_full_side()); // or a pipe enclosed in one
        if (!block && !def.is_window()) return kOther;
        return !gone(part) ? kHull : block ? kTorn : kPane;
    }
    bool load(const Field& field) { // false: nothing torn
        torn_.clear();
        field.each_part([&](const Part& part, const Int3& at) {
            if (const Kind kind = kind_of(part); kind == kTorn || kind == kPane) torn_.push_back({part, at});
        });
        if (torn_.empty()) return false;
        std::memset(kind_, kAir, sizeof kind_);
        field.each_part([&](const Part& part, const Int3& at) { kind_[index_of(at)] = kind_of(part); });
        return true;
    }
    Kind kind(const Int3& p) const { return kind_[index_of(p)]; }
    int open(const Int3& p) const { return kind(p) <= kOther; }
    bool in_sight(const Int3& p) const { // the inside of a thick hull has no use for it
        for (int axis = 0; axis < 3; ++axis)
            if (open(p + step(axis, -1)) || open(p + step(axis, 1))) return true;
        return false;
    }
    // Of two axes, the one that goes through the plating: more open on both sides of p and q.
    int thin_axis(const Int3& p, const Int3& q, int b, int c, Dice& dice) const {
        const auto count = [&](int axis) {
            const Int3 up = step(axis, 1), down = step(axis, -1);
            return open(p + up) + open(p + down) + open(q + up) + open(q + down);
        };
        const int more = count(b) - count(c);
        return more ? (more > 0 ? b : c) : dice.chance(0.5f) ? b : c;
    }
    bool torn(const Int3& p) const { return kind(p) == kTorn && in_sight(p); }
    // The way the metal at p always goes on, or -1 when it holds on to the hull there. Only ever up an axis: so it can't go round in circles
    // and ends at the hull, unless the hole reaches the edge of the ship. Only damage right next to p can change it.
    int way_on(const Int3& p, const Int3& voxel) const {
        int ways[3], count = 0;
        for (int axis = 0; axis < 3; ++axis) {
            const Int3 q = p + step(axis, 1);
            if (kind(q) == kHull) return -1;
            if (torn(q)) ways[count++] = axis;
        }
        return count ? ways[int(Dice(voxel, 5).roll(0, float(count) - 0.001f))] : -1;
    }
    // The strip between p and the voxel next to it. voxel: p in the body. Both voxels get the same one.
    bool joint(const Int3& p, const Int3& voxel, int axis, int side, Joint& out) const {
        const Int3 q = p + step(axis, side);
        const bool held = kind(q) == kHull;
        if (!held && !(torn(p) && torn(q))) return false;
        const Int3 lower = side > 0 ? voxel : voxel + step(axis, -1);
        Dice dice(lower, 1 + axis);
        if (!held && !dice.chance(0.25f) && way_on(side > 0 ? p : q, lower) != axis) return false;
        const int b = (axis + 1) % 3, c = (axis + 2) % 3, thin = thin_axis(p, q, b, c, dice), wide = b + c - thin;
        const float jitter = held ? 0.02f : 0.075f, twist = held ? dice.roll(-0.2f, 0.2f) : dice.roll(-0.8f, 0.8f);
        const float half = held ? dice.roll(0.07f, 0.11f) : dice.roll(0.035f, 0.08f);
        // In the hull it starts at the middle of the block: on a slope that is where the metal is.
        out.at = narrow(middle_of(voxel)) + along(axis, (held ? 0.25f : 0.125f) * float(side));
        out.at[wide] += dice.roll(-jitter, jitter), out.at[thin] += dice.roll(-jitter, jitter) * 0.7f;
        out.across = along(wide, half * std::cos(twist)) + along(thin, half * std::sin(twist));
        return true;
    }

    void tear(const Torn& t, const Int3& voxel) {
        const bool pane = kind(t.at) == kPane;
        Dice dice(voxel, 7);
        V3f hub = narrow(middle_of(voxel));
        for (int axis = 0; axis < 3; ++axis) hub[axis] += dice.roll(-0.07f, 0.07f);
        const float thickness = dice.roll(0.3f, 0.6f);

        struct Arm { Joint joint; int axis; bool held; };
        Arm arms[6];
        int count = 0;
        for (int axis = 0; axis < 3; ++axis)
            for (const int side : {-1, 1}) {
                Arm& arm = arms[count];
                if (!joint(t.at, voxel, axis, side, arm.joint)) continue;
                arm.axis = axis, arm.held = kind(t.at + step(axis, side)) == kHull, ++count;
            }
        for (int i = 0; i < count; ++i) {
            const Arm& arm = arms[i];
            const V3f& from = arm.joint.at;
            const V3f& across = arm.joint.across;
            if (pane) { // teeth
                spike(t.part, from, across, from + (hub - from) * dice.roll(0.7f, 1.1f), 1);
                continue;
            }
            const bool ends = count == 1; // nothing on the other side
            const V3f to = ends ? hub + (hub - from).unit() * 0.05f : hub;
            const V3f there = across.unit() * (ends ? 0.004f : 0.05f * (0.5f + thickness));
            quad(t.part, from + across, from - across, to - there, to + there, arm.held ? 0.9f : 0.5f, ends ? 0.35f : 0.6f);
            if (!arm.held) continue;
            // a splinter beside it
            const V3f wide = across.unit() * (dice.chance(0.5f) ? 0.085f : -0.085f);
            const V3f inwards = along(arm.axis, from[arm.axis] < hub[arm.axis] ? 1.0f : -1.0f);
            const V3f tip = from + wide * dice.roll(0.4f, 1.2f) + inwards * dice.roll(0.17f, 0.3f) + across.unit().cross(inwards) * dice.roll(-0.07f, 0.07f);
            spike(t.part, from + wide * 0.75f, across.unit() * 0.035f, tip, 0.9f);
        }
        if (pane) return;
        int plates = 0;
        for (int i = 0; i < count && plates < 2; ++i)
            for (int k = i + 1; k < count && plates < 2; ++k) {
                if (arms[i].axis == arms[k].axis || !dice.chance(0.6f)) continue;
                const V3f a = edge(arms[i].joint.at, hub, arms[i].held), b = edge(arms[k].joint.at, hub, arms[k].held);
                const V3f corner = hub + (a + b - hub * 2) * dice.roll(0.45f, 0.95f);
                quad(t.part, hub, a, corner, b, 0.6f, 0.75f), ++plates;
            }
    }
    // Where a strip leaves the voxel: one that is held starts in the block beyond.
    static V3f edge(const V3f& joint, const V3f& hub, bool held) { return held ? hub + (joint - hub) * 0.55f : joint; }

    void spike(const Part& part, const V3f& from, const V3f& across, const V3f& tip, float light) {
        const V3f end = across.unit() * 0.003f;
        quad(part, from + across, from - across, tip - end, tip + end, light, light * 0.35f);
    }
    // A plate you see from both sides, in the block's paint on that side. near is how light a and b are, far the other two: scorched metal.
    void quad(const Part& part, const V3f& a, const V3f& b, const V3f& c, const V3f& d, float near, float far) {
        const V3f front = (d - b).cross(c - a).unit(), behind = front * -1; // the game's faces are wound clockwise
        const uint32_t paint = paint_of(part, front), other = paint_of(part, behind);
        const auto add = [&](const V3f& at, const V3f& normal, uint32_t colour, float light) { out_.push_back({at, darker(colour, light), normal}); };
        add(a, front, paint, near), add(b, front, paint, near), add(c, front, paint, far), add(d, front, paint, far);
        add(a, behind, other, near), add(d, behind, other, far), add(c, behind, other, far), add(b, behind, other, near); // the same triangles
    }
    static uint32_t darker(uint32_t colour, float light) { // the top byte is alpha
        uint32_t out = colour & 0xff000000;
        for (int shift = 0; shift < 24; shift += 8) out |= uint32_t(float(colour >> shift & 0xff) * light) << shift;
        return out;
    }
    static uint32_t paint_of(const Part& part, const V3f& normal) {
        int axis = 0;
        for (int i = 1; i < 3; ++i)
            if (std::fabs(normal[i]) > std::fabs(normal[axis])) axis = i;
        return part.paint(step(axis, normal[axis] < 0 ? -1 : 1));
    }
};
} // namespace holes
