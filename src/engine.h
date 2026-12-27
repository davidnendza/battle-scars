// The game's memory and functions, build 0x6b21ad68 = v1.15.33. The only file that knows addresses and offsets, besides checks.inc.
#pragma once
#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <compare>
#include <cstdint>
#include <cstring>
#include <vector>

namespace holes {
// Functions, as RVAs in stormworks64.exe. tools/make_checks.py --verify looks each of them up.
constexpr uintptr_t kQuery = 0x935710;        // the cells of a tree inside a box
constexpr uintptr_t kCovered = 0x513410;      // does the neighbour cover this face?
constexpr uintptr_t kRebuild = 0x507860;      // makes one chunk's mesh again, with kBuild
constexpr uintptr_t kBuild = 0x509400;
constexpr uintptr_t kOverlay = 0x507aa0;      // makes one chunk's scorch overlay again, with kOverlayBuild
constexpr uintptr_t kOverlayBuild = 0x5080a0;
constexpr uintptr_t kBounds = 0x4d69b0;       // the bounds of a mesh list, after a rebuild
constexpr uintptr_t kDamage = 0x504250;       // adds a hit's damage
constexpr uintptr_t kStep = 0x8c36d0;         // one tick's events, on the host and on clients
constexpr uintptr_t kWorldStart = 0x64d850;
constexpr uintptr_t kSave = 0x6577b0;
constexpr uintptr_t kFree = 0xa679c8;
constexpr uintptr_t kNewMesh = 0x921150;      // one more mesh in a builder's list
constexpr uintptr_t kGrowCorners = 0x94ce60;  // room for this many in a mesh's list of corners
constexpr uintptr_t kGrowIndices = 0x9509a0;

inline uintptr_t g_base = 0; // where the exe is loaded

template <class T> T rd(uintptr_t a) { return *reinterpret_cast<const T*>(a); }
template <class Function> Function* game(uintptr_t rva) { return reinterpret_cast<Function*>(g_base + rva); }
inline bool is_host() { return rd<uint8_t>(g_base + 0xdc35af) != 0; }

struct Int3 {
    int x, y, z;
    auto operator<=>(const Int3&) const = default;
    Int3 operator+(int n) const { return {x + n, y + n, z + n}; }
    Int3 operator+(const Int3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Int3 operator-(const Int3& o) const { return {x - o.x, y - o.y, z - o.z}; }
};
inline Int3 lowest(const Int3& a, const Int3& b) { return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)}; }
inline Int3 highest(const Int3& a, const Int3& b) { return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)}; }
struct Box { // both ends included
    Int3 lo, hi;
    static Box around(const Int3& p, int reach) { return {p + -reach, p + reach}; }
    Box grown(int n) const { return {lo + -n, hi + n}; }
    Box with(const Int3& p) const { return {lowest(lo, p), highest(hi, p)}; }
    Box in_body() const { return {highest(lo, {-256, -256, -256}), lowest(hi, {255, 255, 255})}; } // a body's voxels are -256 to 255
    bool empty() const { return lo.x > hi.x || lo.y > hi.y || lo.z > hi.z; }
};
// Corner i (0 to 7) of a unit cube.
inline Int3 cube_corner(int i) { return {i & 1, i >> 1 & 1, i >> 2 & 1}; }

template <class T> struct Vec {
    T x = 0, y = 0, z = 0;
    T operator[](int i) const { return i == 0 ? x : i == 1 ? y : z; }
    T& operator[](int i) { return i == 0 ? x : i == 1 ? y : z; }
    Vec operator+(const Vec& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec operator-(const Vec& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec operator*(T f) const { return {x * f, y * f, z * f}; }
    Vec operator/(T f) const { return {x / f, y / f, z / f}; }
    Vec& operator+=(const Vec& o) { return *this = *this + o; }
    T dot(const Vec& o) const { return x * o.x + y * o.y + z * o.z; }
    Vec cross(const Vec& o) const { return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x}; }
    T length() const { return std::sqrt(dot(*this)); }
    Vec unit() const { const T l = length(); return l > T(1e-9) ? *this * (1 / l) : Vec{}; }
};
using V3 = Vec<double>;
using V3f = Vec<float>;
inline V3 wide(const V3f& v) { return {v.x, v.y, v.z}; }
inline V3f narrow(const V3& v) { return {float(v.x), float(v.y), float(v.z)}; }

// Voxels are 0.25 m, and voxel 0 has its middle at 0. Corner p of the voxel grid is the one between voxels p-1 and p.
constexpr double kVoxel = 0.25;
inline V3 middle_of(const Int3& voxel) { return {voxel.x * kVoxel, voxel.y * kVoxel, voxel.z * kVoxel}; }
inline V3 place_of_corner(const Int3& c) { return {(c.x - 0.5) * kVoxel, (c.y - 0.5) * kVoxel, (c.z - 0.5) * kVoxel}; }
inline bool voxel_of(const V3& mesh, Int3& out) { // false: far outside of any vehicle, or not a number
    const V3 v = mesh * 4;
    if (!(std::fabs(v.x) < 1000 && std::fabs(v.y) < 1000 && std::fabs(v.z) < 1000)) return false;
    out = {int(std::floor(v.x + 0.5)), int(std::floor(v.y + 0.5)), int(std::floor(v.z + 0.5))};
    return true;
}

// The game's list type: a ring buffer.
struct Ring { uintptr_t data = 0; uint32_t cap = 0, head = 0, count = 0; };
inline uintptr_t* item(const Ring& r, uint32_t i) { return reinterpret_cast<uintptr_t*>(r.data) + (r.head + i) % r.cap; }
template <class F> void each_item(const Ring& r, F f) { // f(pointer, its number), without the empty ones
    for (uint32_t i = 0; r.cap && i < r.count; ++i)
        if (const uintptr_t p = *item(r, i)) f(p, i);
}

// What kind of part something is. Can be missing.
struct Definition {
    uintptr_t at;
    uint32_t type() const { return rd<uint32_t>(at + 0x2ac); }
    uint32_t voxels() const { return at ? rd<uint32_t>(at + 0xa8 + 0x10) : 0; } // how many
    const char* name() const { return rd<const char*>(at + 0x298); }
    bool is_window() const { return type() == 9 && name() && std::strncmp(name(), "Window", 6) == 0; }
    Ring surfaces() const { return rd<Ring>(at + 0x48); } // each with its shape at +0x38, 0 = not drawn, 1 = the whole side of a voxel
    bool has_full_side() const {
        bool found = false;
        each_item(surfaces(), [&](uintptr_t surface, uint32_t) { found |= rd<uint32_t>(surface + 0x38) == 1; });
        return found;
    }
};
// One part of a vehicle.
struct Part {
    uintptr_t at;
    uint32_t damage() const { return rd<uint32_t>(at + 8); } // 0x38bfd0 caps it at 50
    Int3 voxel() const { return rd<Int3>(at + 0x18); }        // its first one: the same in every save
    Definition definition() const { return {rd<uintptr_t>(at + 0x58)}; }
    explicit operator bool() const { return at != 0; }
    // The paint of the side that faces this way along an axis of the body; without one, of its first side. A part has a colour for each
    // surface of its definition (0x50b1a6), which it turns with its own nine whole numbers at +0x30.
    uint32_t paint(const Int3& way) const {
        const uint32_t* colours = rd<const uint32_t*>(at + 0x70);
        const uint32_t count = rd<uint32_t>(at + 0x78);
        if (!colours || !count) return 0xffffffff;
        const auto turn = rd<std::array<int, 9>>(at + 0x30);
        uint32_t found = 0;
        each_item(definition().surfaces(), [&](uintptr_t surface, uint32_t i) {
            const uint32_t faces = rd<uint32_t>(surface + 0xc); // +x -x +y -y +z -z
            if (found || i >= count || faces > 5) return;
            const int axis = int(faces / 2) * 3, side = faces % 2 ? -1 : 1;
            if (Int3{turn[axis] * side, turn[axis + 1] * side, turn[axis + 2] * side} == way) found = i + 1;
        });
        return colours[found ? found - 1 : 0];
    }
};
inline Part part_of_cell(uintptr_t cell) { return {rd<uintptr_t>(cell)}; }

using QueryFn = uintptr_t(__fastcall*)(uintptr_t tree, Ring* out, const Int3* min, const Int3* max);
inline QueryFn g_query = nullptr; // the game's own, behind our hook
// f(part, voxel) for every voxel of a body inside the box. A body keeps a tree of cells at +0x350, one for each voxel.
template <class F> void each_cell(uintptr_t body, const Box& where, F f) {
    const Box box = where.in_body();
    if (box.empty()) return;
    Ring cells;
    g_query(body + 0x350, &cells, &box.lo, &box.hi);
    each_item(cells, [&](uintptr_t cell, uint32_t) {
        if (const Part part = part_of_cell(cell)) f(part, rd<Int3>(cell + 8));
    });
    if (cells.cap) game<void(uintptr_t)>(kFree)(cells.data);
}

// f(body, its vehicle, the vehicle's number, which of its bodies) for all loaded vehicles, looked up as the game does it (0x5aef90,
// 0x5ab800). app+0x16da8 is a ring of entries: +0 = on its way out, +4 = number (<vehicle id=".."> in scene.xml), +8 = vehicle, which
// starts with its ring of bodies, +0x10 = state, 5 when loaded.
template <class F> void each_loaded_body(uintptr_t app, F f) {
    each_item(rd<Ring>(app + 0x16da8), [&](uintptr_t entry, uint32_t) {
        if (rd<uint8_t>(entry) || rd<uint32_t>(entry + 0x10) != 5) return;
        const uintptr_t vehicle = rd<uintptr_t>(entry + 8);
        if (vehicle) each_item(rd<Ring>(vehicle), [&](uintptr_t body, uint32_t i) { f(body, vehicle, rd<uint32_t>(entry + 4), i); });
    });
}

// Where a body is: 4x4 doubles at [body+0x6c0]+0x18, axes first, then the place of its centre of mass.
struct Pose {
    V3 axis[3], at;
    V3 turn(const V3& p) const { return axis[0] * p.x + axis[1] * p.y + axis[2] * p.z; }
    V3 turn_back(const V3& p) const { return {axis[0].dot(p), axis[1].dot(p), axis[2].dot(p)}; }
    V3 world(const V3& p) const { return turn(p) + at; }
    V3 local(const V3& p) const { return turn_back(p - at); }
};
inline bool pose_of(uintptr_t body, Pose& out) {
    const uintptr_t object = rd<uintptr_t>(body + 0x6c0);
    if (!object) return false;
    const auto m = rd<std::array<double, 16>>(object + 0x18);
    for (int i = 0; i < 3; ++i) {
        out.axis[i] = {m[i * 4], m[i * 4 + 1], m[i * 4 + 2]};
        if (!(std::fabs(out.axis[i].length() - 1) < 0.01)) return false;
    }
    out.at = {m[12], m[13], m[14]};
    return out.at.length() < 1e7;
}
// A place in the mesh is a place from the centre of mass + this.
inline V3 centre_of(uintptr_t body) { return wide(rd<V3f>(body + 0x6c8)); }

// A collision goes through the body's ring of contacts at +0x1e0 (0x505d20): 0x28 bytes each. Its damage comes a little later (0x5032c0
// -> kDamage), with the place still inside that ring. Gun hits don't go through it.
inline bool is_contact(uintptr_t body, const float* pos) {
    const Ring contacts = rd<Ring>(body + 0x1e0);
    const uintptr_t p = reinterpret_cast<uintptr_t>(pos);
    return contacts.data && p >= contacts.data && p < contacts.data + uintptr_t(contacts.cap) * 0x28;
}
// What a hit does to a voxel that is this many voxels away, as in 0x504250.
inline int damage_steps(float power) { return int(std::clamp(power / 2000, 0.0f, 100.0f)); }
inline int damage_at(float power, double away) { return (damage_steps(power) * 4 - int(away + 0.5)) / 3 + 1; }
// And how many metres that goes: the smaller of its reach and where the amount gets to 0.
inline double damaged_reach(float power, float radius) {
    return kVoxel * std::min(std::min(16.0, 1.0 + int(4 * std::max(radius, 0.0f))), 4.0 * damage_steps(power) + 2.5);
}

// After a chunk's mesh was made again: the bounds of all of the body's meshes.
inline void update_bounds(uintptr_t body) { game<uintptr_t(uintptr_t)>(kBounds)(body + 0x4e8); }
// A corner of a chunk's mesh.
struct Vertex { V3f at; uint32_t colour; V3f normal; };
static_assert(sizeof(Vertex) == 28);
// f(corners, indices) for each list a mesh builder made: a ring at +0x10 of 0x90-byte meshes, with three lists of corners at +0 and three
// of indices at +0x48.
template <class F> void each_mesh(uintptr_t built, F f) {
    const Ring meshes = rd<Ring>(built + 0x10);
    for (uint32_t i = 0; meshes.cap && i < meshes.count; ++i) {
        const uintptr_t mesh = meshes.data + uintptr_t((meshes.head + i) % meshes.cap) * 0x90;
        for (int k = 0; k < 3; ++k) f(rd<Ring>(mesh + k * sizeof(Ring)), rd<Ring>(mesh + 0x48 + k * sizeof(Ring)));
    }
}
// Adds faces of four corners to the last mesh of what a builder made, and to new ones when that is full: an index has 16 bits.
inline void add_faces(uintptr_t built, const std::vector<Vertex>& corners) {
    constexpr uint32_t most = 0xfffc;
    const Ring meshes = rd<Ring>(built + 0x10);
    uintptr_t mesh = meshes.cap && meshes.count ? meshes.data + uintptr_t((meshes.head + meshes.count - 1) % meshes.cap) * 0x90 : 0;
    for (size_t done = 0; done < corners.size();) {
        Ring list = mesh ? rd<Ring>(mesh) : Ring{}, indices = mesh ? rd<Ring>(mesh + 0x48) : Ring{};
        if (!mesh || list.head || indices.head || list.count + 4 > most) {
            mesh = game<uintptr_t(uintptr_t)>(kNewMesh)(built + 0x10);
            list = rd<Ring>(mesh), indices = rd<Ring>(mesh + 0x48);
        }
        const uint32_t n = uint32_t(std::min<size_t>(corners.size() - done, (most - list.count) / 4 * 4)), more = n / 4 * 6;
        if (list.count + n > list.cap) game<void(uintptr_t, uint32_t)>(kGrowCorners)(mesh, std::max(list.count + n, list.cap * 2));
        if (indices.count + more > indices.cap) game<void(uintptr_t, uint32_t)>(kGrowIndices)(mesh + 0x48, std::max(indices.count + more, indices.cap * 2));
        std::memcpy(rd<Vertex*>(mesh) + list.count, &corners[done], n * sizeof(Vertex));
        uint16_t* id = rd<uint16_t*>(mesh + 0x48) + indices.count;
        for (uint32_t face = list.count; face < list.count + n; face += 4)
            for (const int corner : {0, 1, 2, 0, 2, 3}) *id++ = uint16_t(face + corner);
        reinterpret_cast<Ring*>(mesh)->count += n, reinterpret_cast<Ring*>(mesh + 0x48)->count += more;
        done += n;
    }
}
} // namespace holes
