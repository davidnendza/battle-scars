// Runs the real mesh builders of the game (the exe is only mapped, not started) on a made-up vehicle body, with our hooks on the
// calls, and counts the faces they draw.  test_holes.exe <stormworks64.exe of build 0x6b21ad68>
#include "../src/ram.h"
#define NOMINMAX
#include <windows.h>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
using namespace holes;

static bool g_on = true; // the mod
static uint8_t* g_stub = nullptr;
static int g_bad = 0, g_rebuilds = 0;
static std::set<Int3> g_faces, g_overlay_faces; // by position: a block on the upper edge of a chunk is drawn by both chunks
static bool g_in_overlay = false;
struct Vert { float p[3]; uint32_t colour; float n[3]; };
static std::vector<Vert> g_verts; // everything uploaded, in order
static double g_worst_normal = 1;
static void check(const char* what, long long got, long long want) {
    printf("%-74s %lld%s\n", what, got, got == want ? "" : "   <-- WRONG");
    if (got != want) printf("    wanted %lld\n", want), ++g_bad;
}
static void put(uintptr_t at, const void* p, size_t n) {
    DWORD old;
    VirtualProtect(reinterpret_cast<void*>(at), n, PAGE_EXECUTE_READWRITE, &old);
    std::memcpy(reinterpret_cast<void*>(at), p, n);
}
template <class F> void replace(uintptr_t rva, F f) { // whole function
    uint8_t b[12] = {0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xe0};
    const uintptr_t t = reinterpret_cast<uintptr_t>(f);
    std::memcpy(b + 2, &t, 8), put(g_base + rva, b, 12);
}
template <class F> void redirect(uintptr_t call_rva, uintptr_t was, F f) { // one call
    if (rd<uint8_t>(g_base + call_rva) != 0xe8 || g_base + call_rva + 5 + rd<int>(g_base + call_rva + 1) != g_base + was) printf("%llx doesn't call %llx\n", (unsigned long long)call_rva, (unsigned long long)was), exit(2);
    uint8_t b[12] = {0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xe0};
    const uintptr_t t = reinterpret_cast<uintptr_t>(f);
    std::memcpy(b + 2, &t, 8), std::memcpy(g_stub, b, 12);
    const int rel = int(reinterpret_cast<uintptr_t>(g_stub) - (g_base + call_rva + 5));
    put(g_base + call_rva + 1, &rel, 4), g_stub += 16;
}

static uintptr_t __fastcall h_query(uintptr_t t, Ring* o, const Int3* a, const Int3* b) { const auto r = g_query(t, o, a, b); if (g_on) after_query(o); return r; }
static uintptr_t __fastcall h_covered(uintptr_t a, uintptr_t s, uintptr_t c, uintptr_t n) { return g_on && uncovers(n) ? 0 : g_covered(a, s, c, n); }
static uintptr_t __fastcall h_build(uintptr_t b, const Int3* m, uintptr_t o, uintptr_t f) {
    ++g_rebuilds;
    if (g_on) before_build(b, m, (f & 0xff) != 0);
    const auto r = g_build(b, m, o, f);
    if (g_on) after_build(o);
    return r;
}
static uintptr_t __fastcall h_overlay_build(uintptr_t b, const Int3* m, uintptr_t o) { if (g_on) before_overlay_build(b); const auto r = g_overlay_build(b, m, o); if (g_on) after_overlay_build(b, m, o); return r; }
static void* __fastcall m_new(size_t n) { return calloc(1, n); }
static void* __fastcall m_alloc(size_t n, size_t a) { return _aligned_malloc(n, a); }
static void __fastcall m_free(void* p) { _aligned_free(p); }
static void __fastcall m_delete(void* p, size_t) { free(p); }
static uint8_t g_dummy[256];
static void* __fastcall gpu_entry(uintptr_t, uintptr_t) { return g_dummy; }
static void __fastcall gpu_nothing(uintptr_t, uintptr_t, uintptr_t) {}
static void __fastcall gpu_upload(uintptr_t, uintptr_t, uintptr_t sub) {
    const Ring v = rd<Ring>(sub), n = rd<Ring>(sub + 0x48);
    if (v.count % 4 || n.count != v.count / 4 * 6) printf("odd mesh: %u corners, %u indices\n", v.count, n.count), ++g_bad;
    for (uint32_t i = 0; i < v.count; i += 4) {
        const Vert* q = reinterpret_cast<const Vert*>(v.data) + i;
        float f[3] = {0, 0, 0}; // the middle of the face
        for (int k = 0; k < 12; ++k) f[k % 3] += q[k / 3].p[k % 3] / 4;
        g_verts.insert(g_verts.end(), q, q + 4);
        const auto across = [&](int a, int b, int c, double* n) {
            double e[2][3], l = 0;
            for (int k = 0; k < 3; ++k) e[0][k] = q[b].p[k] - q[a].p[k], e[1][k] = q[c].p[k] - q[a].p[k];
            for (int k = 0; k < 3; ++k) n[k] = e[0][(k + 1) % 3] * e[1][(k + 2) % 3] - e[0][(k + 2) % 3] * e[1][(k + 1) % 3], l += n[k] * n[k];
            for (int k = 0; k < 3; ++k) n[k] /= std::sqrt(l);
        };
        double t[2][3], both[3], l = 0; // triangles 0 1 2 and 0 2 3; corners 0 and 2 belong to both
        across(0, 1, 2, t[0]), across(0, 2, 3, t[1]);
        for (int k = 0; k < 3; ++k) both[k] = t[0][k] + t[1][k], l += both[k] * both[k];
        for (int k = 0; k < 3; ++k) both[k] /= std::sqrt(l);
        for (int c = 0; c < 4; ++c) {
            const double* n = c == 1 ? t[0] : c == 3 ? t[1] : both;
            double dot = 0;
            for (int k = 0; k < 3; ++k) dot -= n[k] * q[c].n[k]; // clockwise, as the game's blocks are
            g_worst_normal = std::min(g_worst_normal, dot);
        }
        (g_in_overlay ? g_overlay_faces : g_faces).insert({int(std::lround(f[0] * 8)), int(std::lround(f[1] * 8)), int(std::lround(f[2] * 8))});
    }
}
static uintptr_t __fastcall zero() { return 0; }

struct Body {
    std::vector<uint8_t> mem = std::vector<uint8_t>(0x2000);
    std::map<Int3, uintptr_t> parts;
    uintptr_t at() { return reinterpret_cast<uintptr_t>(mem.data()); }
    template <class T> static void w(uintptr_t a, T v) { *reinterpret_cast<T*>(a) = v; }
    void cell(Int3 p, uintptr_t comp) { // the game's tree: 8 octants of 256, halved down to 1
        const uintptr_t tree = at() + 0x350;
        ++*reinterpret_cast<int*>(tree);
        uintptr_t slot = tree + 8 + 8 * ((p.x >= 0) | (p.y >= 0) << 1 | (p.z >= 0) << 2);
        int b[3] = {p.x < 0 ? -256 : 0, p.y < 0 ? -256 : 0, p.z < 0 ? -256 : 0};
        for (int size = 256;; size /= 2) {
            if (!rd<uintptr_t>(slot)) w(slot, reinterpret_cast<uintptr_t>(calloc(1, 64)));
            const uintptr_t node = rd<uintptr_t>(slot);
            if (size == 1) {
                const uintptr_t c = reinterpret_cast<uintptr_t>(calloc(1, 0x40));
                w(c, comp), w(c + 8, p), w(node, c);
                return;
            }
            const int h = size / 2, q[3] = {p.x, p.y, p.z};
            int k = 0;
            for (int i = 0; i < 3; ++i)
                if (q[i] >= b[i] + h) k |= 1 << i, b[i] += h;
            slot = node + 8 * k;
        }
    }
    void part(Int3 p, uintptr_t def, uintptr_t vt, int length = 1) {
        const uintptr_t c = reinterpret_cast<uintptr_t>(calloc(1, 0x400));
        w(c, vt), w(c + 0x18, p), w(c + 0x58, def);
        for (int i : {0, 4, 8}) w(c + 0x30 + i * 4, 1);
        for (int i = 0; i < length; ++i) cell({p.x + i, p.y, p.z}, c), parts[{p.x + i, p.y, p.z}] = c;
    }
    void damage(Int3 p, uint32_t d) { w(parts.at(p) + 8, d); }
};
static void ring(uintptr_t at, void* data, uint32_t n) { Body::w(at, data), Body::w(at + 8, n), Body::w(at + 0xc, 0u), Body::w(at + 0x10, n); }
static uintptr_t definition(uint32_t type, int length = 1) {
    const uintptr_t def = reinterpret_cast<uintptr_t>(calloc(1, 0x1000));
    static uint16_t idx[6] = {0, 1, 2, 0, 2, 3};
    uintptr_t* list = static_cast<uintptr_t*>(calloc(6 * length, 8));
    int n = 0;
    for (int v = 0; v < length; ++v)
        for (int o = 0; o < 6; ++o) {
            const uintptr_t s = reinterpret_cast<uintptr_t>(calloc(1, 0x130));
            Body::w(s, v), Body::w(s + 0xc, o), Body::w(s + 0x38, 1);
            for (int i : {0, 4, 8}) Body::w(s + 0x14 + i * 4, 1);
            float* verts = static_cast<float*>(calloc(4, 28)); // all four corners in the middle of the face
            for (int i = 0; i < 4; ++i) { // real corners, wound clockwise like the game's own
                float* p = verts + i * 7;
                const int a = o / 2, b1 = (a + 1) % 3, b2 = (a + 2) % 3, flip = 1 - o % 2;
                p[a] = p[4 + a] = flip ? 1.0f : -1.0f, p[a] *= 0.125f;
                p[flip ? b2 : b1] = (i == 1 || i == 2) ? 0.125f : -0.125f, p[flip ? b1 : b2] = i >= 2 ? 0.125f : -0.125f;
                p[0] += v * 0.25f;
            }
            ring(s + 0x40, idx, 6), ring(s + 0x58, verts, 4), ring(s + 0xb8, idx, 6), ring(s + 0xd0, verts, 4), list[n++] = s;
        }
    ring(def + 0x48, list, n), ring(def + 0xa8, calloc(length, 0x3c), length), Body::w(def + 0x2ac, type);
    return def;
}
static int draw(Body& b, uintptr_t flag = 0) { // faces of the normal mesh, all chunks around 0
    g_faces.clear(), g_verts.clear(), g_worst_normal = 1;
    for (int i = 0; i < 27; ++i) {
        Int3 m{(i % 3 - 1) * 16, (i / 3 % 3 - 1) * 16, (i / 9 - 1) * 16};
        reinterpret_cast<uintptr_t(__fastcall*)(uintptr_t, uintptr_t, const Int3*, uintptr_t)>(g_base + kRebuild)(b.at(), 1, &m, flag);
    }
    return int(g_faces.size());
}
static int draw_overlay(Body& b) {
    g_verts.clear(), g_worst_normal = 1, g_overlay_faces.clear(), g_in_overlay = true;
    for (int i = 0; i < 27; ++i) {
        Int3 m{(i % 3 - 1) * 16, (i / 3 % 3 - 1) * 16, (i / 9 - 1) * 16};
        g_overlay(b.at(), 1, &m);
    }
    g_in_overlay = false;
    return int(g_overlay_faces.size());
}

static uintptr_t v, block, machine, long_block; // the parts' function table, and some definitions

static void test_destroyed_blocks() {
    Body b;
    b.part({0, 0, 0}, block, v), b.part({1, 0, 0}, block, v);
    check("two blocks side by side: faces drawn", draw(b), 10);
    b.damage({1, 0, 0}, 49);
    check("one at 49 damage: still there", draw(b), 10);
    check("  its scorch overlay", draw_overlay(b), 5);
    b.damage({1, 0, 0}, 50);
    check("at 50: gone, and the other shows the side it hid", draw(b), 6);
    check("  no scorch overlay floating in the hole", draw_overlay(b), 0);
    check("  the workbench still shows it", draw(b, 1), 10);
    g_on = false;
    check("  mod off: as the game draws it", draw(b), 10);
    g_on = true;
}

static void test_machines_and_long_parts() {
    Body b;
    b.part({0, 0, 0}, block, v), b.part({1, 0, 0}, machine, v), b.part({0, 1, 0}, long_block, v, 2);
    const int all = draw(b);
    b.damage({1, 0, 0}, 50);
    check("a machine at 50 stays", draw(b), all);
    b.damage({0, 1, 0}, 50);
    check("a two-block part at 50 goes whole", draw(b), 10);
}

// a hull plate 36 x 36 x 1 across several chunks, shot through at a chunk corner
static void test_plate_across_chunks() {
    Body b;
    for (int x = -16; x < 20; ++x)
        for (int y = -16; y < 20; ++y) b.part({x, y, 0}, block, v);
    const int whole = draw(b);
    check("plate of 36 x 36: faces", whole, 2 * 1296 + 144);
    b.w<float>(b.at() + 0x6c8, 0.5f); // centre of mass offset, so the hit is at -0.5 m
    // a made-up game with this one vehicle in it
    std::vector<uint8_t> app(0x17000), entry(0x40), vehicle(0x40);
    uintptr_t entries[1] = {reinterpret_cast<uintptr_t>(entry.data())}, bodies[1] = {b.at()};
    ring(reinterpret_cast<uintptr_t>(app.data()) + 0x16da8, entries, 1), ring(reinterpret_cast<uintptr_t>(vehicle.data()), bodies, 1);
    b.w(entries[0] + 8, vehicle.data()), b.w(entries[0] + 0x10, 5);
    const auto run = [&] { return step(reinterpret_cast<uintptr_t>(app.data()), 1, [] { return true; }); };
    const float hit[3] = {-0.5f, 0, 0};
    mark_hit(b.at(), hit, 1);
    check("hit without damage: chunks made again", run(), 0);
    b.damage({0, 0, 0}, 50);
    for (int i = 0; i < 80; ++i) mark_hit(b.at(), hit, 1);
    g_rebuilds = 0;
    check("block 0,0,0 destroyed by 80 fragments at once: chunks made again", run(), 8);
    check("  built once each", g_rebuilds, 8);
    mark_hit(b.at(), hit, 1);
    check("same hit again: nothing to do", run(), 0);
    check("whole plate now", draw(b), whole - 2 + 4);
    b.damage({0, 0, 0}, 0), mark_chunk(b.at(), {0, 0, 0});
    b.w(entries[0], uint8_t(1));
    check("welded, but the vehicle is on its way out: left alone", run(), 0);
    b.w(entries[0], uint8_t(0)), mark_chunk(b.at(), {0, 0, 0});
    check("welded: chunks made again", run(), 8);
    check("whole plate as before", draw(b), whole);
    int budget = 0;
    b.damage({0, 0, 0}, 50), mark_hit(b.at(), hit, 1);
    while (!g_dirty.order.empty()) step(reinterpret_cast<uintptr_t>(app.data()), 1, [] { return false; }), ++budget;
    check("no time left: one chunk a step, all get their turn", budget > 1 && built({b.at(), {-16, -16, 0}}) && built({b.at(), {0, 0, 0}}), 1);
    b.damage({0, 0, 0}, 0), mark_chunk(b.at(), {0, 0, 0}), run();
    LARGE_INTEGER t0, t1, f;
    QueryPerformanceFrequency(&f), QueryPerformanceCounter(&t0);
    for (int i = 0; i < 20; ++i) { Int3 m{0, 0, 0}; reinterpret_cast<uintptr_t(__fastcall*)(uintptr_t, uintptr_t, const Int3*, uintptr_t)>(g_base + kRebuild)(b.at(), 1, &m, 0); }
    QueryPerformanceCounter(&t1);
    printf("hull chunk of 289 blocks made again: %.2f ms\n", double(t1.QuadPart - t0.QuadPart) * 50 / double(f.QuadPart));
    b.damage({5, 5, 0}, 50), refresh(b.at(), 1, {0, 0, 0}), b.damage({5, 5, 0}, 0);
    check("whole plate as before", draw(b), whole);
    check("nothing remembered", (long long)g_built.size(), 0);
}

// cost: a solid 16-block cube, the worst chunk there is
static void test_solid_cube() {
    Body b;
    for (int i = 0; i < 4096; ++i) b.part({i % 16, i / 16 % 16, i / 256}, block, v);
    check("solid cube of 16: faces", draw(b), 6 * 256);
    b.damage({8, 8, 15}, 50);
    LARGE_INTEGER t0, t1, f;
    QueryPerformanceFrequency(&f), QueryPerformanceCounter(&t0);
    const bool did = refresh(b.at(), 1, {0, 0, 0});
    QueryPerformanceCounter(&t1);
    const double ms = double(t1.QuadPart - t0.QuadPart) * 1000 / double(f.QuadPart);
    QueryPerformanceCounter(&t0);
    for (int i = 0; i < 100; ++i) refresh(b.at(), 1, {0, 0, 0});
    QueryPerformanceCounter(&t1);
    printf("solid chunk made again: %.2f ms; a look with nothing new: %.3f ms\n", ms, double(t1.QuadPart - t0.QuadPart) * 10 / double(f.QuadPart));
    check("  made again", did, 1);
    check("  faces with the hole", draw(b), 6 * 256 - 1 + 5);
}

// dents: a hull two chunks wide with a step in it and a machine
static void test_dents() {
    g_limit = 5;
    Body b;
    for (int x = -8; x < 8; ++x)
        for (int y = -8; y < 8; ++y)
            for (int z = 0; z < (x < 3 ? 2 : 1); ++z)
                if (!(x == 6 && y == 6)) b.part({x, y, z}, block, v);
    b.part({6, 6, 0}, machine, v);
    uint32_t seed = 7;
    for (int x = -4; x < 7; ++x)
        for (int y = -4; y < 8; ++y) b.damage({x, y, 0}, x == 6 && y == 6 ? 0 : (seed = seed * 1103515245 + 12345) >> 16 & 7);
    const auto shape = [&](bool overlay, float dent) { g_dent = dent, overlay ? draw_overlay(b) : draw(b); return g_verts; };
    std::map<std::tuple<int, int, int>, std::array<float, 3>> to; // where each corner of the grid went
    double most = 0;
    int cracks = 0, moved = 0, far_moved = 0, machine_moved = 0, bad_colour = 0;
    for (const bool overlay : {false, true}) {
        const auto plain = shape(overlay, 0), dented = shape(overlay, 1);
        check(overlay ? "dented scorch overlay: same number of corners" : "dented hull: same number of corners", dented.size(), plain.size());
        printf("    %zu corners, worst normal %.3f\n", plain.size(), g_worst_normal);
        check("  normals follow the dents", g_worst_normal > 0.99, 1);
        for (size_t i = 0; i < plain.size() && i < dented.size(); ++i) {
            const float *p = plain[i].p, *q = dented[i].p;
            const int c[3] = {int(std::lround(p[0] * 8)), int(std::lround(p[1] * 8)), int(std::lround(p[2] * 8))};
            double d = 0;
            for (int k = 0; k < 3; ++k) d = std::max(d, double(std::fabs(q[k] - p[k])));
            const auto [it, fresh] = to.insert({{c[0], c[1], c[2]}, {q[0], q[1], q[2]}});
            for (int k = 0; k < 3; ++k) if (std::fabs(it->second[k] - q[k]) > 1e-5) { ++cracks; break; }
            most = std::max(most, d), moved += d > 0.02, bad_colour += plain[i].colour != dented[i].colour;
            if (c[0] < -10) far_moved += d > 0;
            if (std::abs(c[0] - 12) <= 1 && std::abs(c[1] - 12) <= 1) machine_moved += d > 0;
        }
    }
    check("  corners that no longer meet (hull, both chunks and overlay)", cracks, 0);
    check("  corners away from the damage that moved", far_moved, 0);
    check("  corners at the machine that moved", machine_moved, 0);
    check("  colours changed", bad_colour, 0);
    printf("    %d corners moved more than 2 cm, the most is %.3f m\n", moved, most);
    check("  enough to see, less than half a block", moved > 100 && most > 0.05 && most <= 0.101, 1);
    const auto once = shape(false, 1), twice = shape(false, 1);
    check("  same shape every time", once.size() == twice.size() && !std::memcmp(once.data(), twice.data(), once.size() * sizeof(Vert)), 1);
    for (auto& p : b.parts) Body::w(p.second + 8, 0u);
    const auto healed = shape(false, 1), flat = shape(false, 0);
    check("  repaired: flat again", healed.size() == flat.size() && !std::memcmp(healed.data(), flat.data(), flat.size() * sizeof(Vert)), 1);
    LARGE_INTEGER t0, t1, f;
    QueryPerformanceFrequency(&f);
    for (auto& p : b.parts) Body::w(p.second + 8, 3u);
    g_dent = 1, QueryPerformanceCounter(&t0);
    for (int i = 0; i < 20; ++i) set_built({b.at(), {0, 0, 0}}, 1), refresh(b.at(), 1, {0, 0, 0});
    QueryPerformanceCounter(&t1);
    printf("fully dented hull chunk, both meshes: %.2f ms\n", double(t1.QuadPart - t0.QuadPart) * 50 / double(f.QuadPart));
}

// Torn metal in a hole across four chunks, seen as what the mod adds to the clean hole.
static void test_torn_metal() {
    g_limit = 25, g_dent = 0;
    Body b;
    for (int x = -12; x < 12; ++x)
        for (int y = -12; y < 12; ++y) b.part({x, y, 0}, block, v);
    for (auto& p : b.parts) { // every side its own paint
        uint32_t* colours = static_cast<uint32_t*>(calloc(6, 4));
        for (uint32_t i = 0; i < 6; ++i) colours[i] = 0xff000000 | (i + 1) * 40;
        Body::w(p.second + 0x70, colours), Body::w(p.second + 0x78, 6u);
    }
    using Corner = std::array<uint8_t, sizeof(Vert)>;
    const auto shape = [&](bool shards, uintptr_t flag = 0) {
        g_shards = shards, draw(b, flag);
        std::multiset<Corner> out;
        for (const Vert& q : g_verts) { Corner c; std::memcpy(c.data(), &q, sizeof q), out.insert(c); }
        return out;
    };
    const auto whole = shape(false);
    check("torn metal: an undamaged hull has none", shape(true) == whole, 1);
    std::set<Int3> torn;
    for (int x = -4; x < 4; ++x)
        for (int y = -4; y < 4; ++y)
            if (x * x + y * y < 14) torn.insert({x, y, 0}), b.damage({x, y, 0}, 25);
    const auto hole = shape(false), filled = shape(true);
    std::vector<Vert> added;
    for (const Corner& c : filled)
        if (!hole.count(c)) added.emplace_back(), std::memcpy(&added.back(), c.data(), sizeof(Vert));
    check("  the hull around it is drawn as with a clean hole", filled.size() - added.size(), hole.size());
    printf("    %zu corners for %zu blocks\n", added.size(), torn.size());
    check("  not too many", added.size() < torn.size() * 60, 1);
    check("  same every time", shape(true) == filled, 1);
    check("  the workbench doesn't show it", shape(true, 1) == shape(false, 1), 1);
    std::set<Int3> reached;
    int outside = 0, not_unit = 0, wrong_paint = 0;
    for (const Vert& q : added) {
        Int3 at;
        voxel_of({q.p[0], q.p[1], q.p[2]}, at), reached.insert(at);
        outside += std::fabs(q.p[2]) > 0.25f || std::hypot(q.p[0] + 0.125f, q.p[1] + 0.125f) > 1.4f;
        not_unit += std::fabs(q.n[0] * q.n[0] + q.n[1] * q.n[1] + q.n[2] * q.n[2] - 1) > 0.001f;
        const float up = std::fabs(q.n[2]) > 0.75f ? q.n[2] : 0; // front: +z = surface 4 = 200, back: 240
        if (up != 0) wrong_paint += [&](float paint) { for (float light : {0.9f, 0.75f, 0.6f, 0.5f, 0.35f, 0.9f * 0.35f}) if (q.colour == (0xff000000 | uint32_t(paint * light))) return 0; return 1; }(up > 0 ? 200.0f : 240.0f);
    }
    for (auto& p : b.parts) Body::w(p.second + 0x78, 0u); // unpainted is white, so the light can be read back
    std::map<Int3, int> joints; // where strips go on in the next block: half light
    shape(true);
    printf("    worst normal %.3f\n", g_worst_normal);
    for (const Vert& q : g_verts)
        if (q.colour == 0xff7f7f7f) ++joints[{int(std::lround(q.p[0] * 1e4)), int(std::lround(q.p[1] * 1e4)), int(std::lround(q.p[2] * 1e4))}];
    int empty = 0, loose = 0;
    for (const Int3& t : torn) empty += !reached.count(t);
    for (const auto& [at, n] : joints) loose += n % 4 != 0; // two sides each, from both blocks
    check("  destroyed blocks without any", empty, 0);
    check("  corners far from the hole", outside, 0);
    check("  normals that aren't one long", not_unit, 0);
    check("  sides in the wrong paint", wrong_paint, 0);
    check("  strips between two blocks", !joints.empty(), 1);
    check("  that don't meet at the next block", loose, 0);
    printf("    %zu ends between two blocks\n", joints.size() / 2);
    g_dent = 1, shape(true);
    check("  dented too: normals still fit", g_worst_normal > 0.9, 1);
    printf("    worst normal %.3f\n", g_worst_normal);
    g_dent = 0;
    for (const Int3& t : torn) b.damage(t, 0);
    check("  welded: the hull as before", shape(true) == shape(false) && g_verts.size() == whole.size(), 1);
    LARGE_INTEGER t0, t1, f;
    QueryPerformanceFrequency(&f);
    for (auto& p : b.parts) Body::w(p.second + 8, 25u);
    for (const bool shards : {false, true}) {
        g_shards = shards, QueryPerformanceCounter(&t0);
        for (int i = 0; i < 20; ++i) set_built({b.at(), {0, 0, 0}}, 1), refresh(b.at(), 1, {0, 0, 0});
        QueryPerformanceCounter(&t1);
        printf("144 destroyed blocks in a chunk, %s: %.2f ms\n", shards ? "torn metal" : "clean hole", double(t1.QuadPart - t0.QuadPart) * 50 / double(f.QuadPart));
    }
    { // a strip that holds on to the block before its chunk, x = -1, moves when the block before that one is hit
        Body p;
        for (int x = -4; x < 5; ++x)
            for (int y = 3; y < 8; ++y) p.part({x, y, 5}, block, v);
        g_shards = true, g_dent = 1, p.damage({0, 5, 5}, 25), draw(p);
        const auto was = g_verts;
        p.damage({-2, 5, 5}, 20);
        check("  a hit two blocks before the chunk: made again", refresh(p.at(), 1, {0, 0, 0}), 1);
        draw(p), g_dent = 0;
        check("  and looks different", was.size() != g_verts.size() || std::memcmp(was.data(), g_verts.data(), was.size() * sizeof(Vert)), 1);
    }
    { // a dent that gunfire makes a hole in: the torn metal is where the dent is
        Body p;
        for (int x = 1; x < 14; ++x)
            for (int y = 1; y < 14; ++y) p.part({x, y, 5}, block, v), p.damage({x, y, 5}, x > 4 && x < 10 && y > 4 && y < 10 ? 25 : 10);
        for (int i = 0; i < 15 * 15 * 2; ++i) g_bends[p.at()].push[{i % 15, i / 15 % 15, 5 + i / 225}] = {{0, 0, -0.8f}, 25};
        for (auto& c : g_bends[p.at()].push) c.second.peak = 10;
        g_shards = true, draw(p);
        float top = -100;
        for (const Vert& q : g_verts) top = std::max(top, q.p[2]);
        check("  a hole in a dent: nothing stays where the hull was", top < 1.25f - 0.8f + 0.2f, 1);
        g_bends.clear();
    }
    // a solid block of armour: only what you can see gets some
    Body thick;
    for (int i = 0; i < 1000; ++i) thick.part({1 + i % 10, 1 + i / 10 % 10, 1 + i / 100}, block, v), thick.damage({1 + i % 10, 1 + i / 10 % 10, 1 + i / 100}, 25);
    draw(thick);
    int inside = 0;
    for (const Vert& q : g_verts) inside += q.p[0] > 0.5f && q.p[0] < 2.25f && q.p[1] > 0.5f && q.p[1] < 2.25f && q.p[2] > 0.5f && q.p[2] < 2.25f;
    check("  a thick destroyed block: some outside", !g_verts.empty(), 1);
    check("  and none deep inside", inside, 0);
    // a pipe enclosed in a block tears like one, a bare pipe is just gone
    for (const bool enclosed : {true, false}) {
        const uintptr_t pipe = definition(6);
        if (!enclosed) each_item(Definition{pipe}.surfaces(), [](uintptr_t s, uint32_t) { Body::w(s + 0x38, 2); });
        Body p;
        for (int x = 0; x < 3; ++x) p.part({x, 0, 0}, x == 1 ? pipe : block, v);
        p.damage({1, 0, 0}, 25), g_shards = false, draw(p);
        const size_t clean = g_verts.size();
        g_shards = true, draw(p);
        check(enclosed ? "  a destroyed pipe in a block: torn metal" : "  a bare one: none", g_verts.size() > clean, enclosed);
    }
    // a window leaves teeth in its frame, nothing in the middle
    static const char name[] = "Window 1x1";
    const uintptr_t window = definition(9);
    Body::w(window + 0x298, name);
    Body w;
    for (int x = 0; x < 7; ++x)
        for (int y = 0; y < 7; ++y) w.part({x, y, 5}, x > 0 && x < 6 && y > 0 && y < 6 ? window : block, v);
    g_shards = false, draw(w);
    for (int x = 1; x < 6; ++x)
        for (int y = 1; y < 6; ++y) w.damage({x, y, 5}, 25);
    draw(w);
    const size_t frame = g_verts.size();
    g_shards = true, draw(w);
    int middle = 0;
    for (const Vert& q : g_verts) middle += std::fabs(q.p[0] - 0.75f) < 0.35f && std::fabs(q.p[1] - 0.75f) < 0.35f;
    check("  a destroyed window: teeth in the frame", g_verts.size() > frame, 1);
    check("  and an open middle", middle, 0);
    g_shards = false;
}

// More faces than one mesh can have.
static void test_full_meshes() {
    std::vector<Vertex> faces(200000);
    for (size_t i = 0; i < faces.size(); ++i) faces[i].at = {float(i), 0, 0};
    for (const uint32_t before : {0u, 40u, 0xfff8u}) {
        uintptr_t built[8] = {};
        const uintptr_t out = reinterpret_cast<uintptr_t>(built);
        if (before) add_faces(out, std::vector<Vertex>(before));
        add_faces(out, faces);
        size_t next = 0, wrong = 0, most = 0, corners = 0;
        each_mesh(out, [&](const Ring& list, const Ring& indices) {
            if (!list.count) return;
            corners += list.count, most = std::max<size_t>(most, list.count), wrong += list.count % 4 || indices.count != list.count / 4 * 6;
            for (uint32_t i = 0; i < indices.count; ++i) wrong += rd<uint16_t>(indices.data + i * 2) != i / 6 * 4 + std::array<uint32_t, 6>{0, 1, 2, 0, 2, 3}[i % 6];
            for (uint32_t i = 0; i < list.count; ++i)
                if (corners - list.count + i >= before) wrong += rd<Vertex>(list.data + i * sizeof(Vertex)).at.x != float(next++);
        });
        check("200000 corners more: all there, in meshes the indices can reach", next == faces.size() && !wrong && most < 0xffff, 1);
    }
}

// Random damage on a hull with long parts, windows and machines across chunk borders: a chunk that isn't made again
// because its sig is the same must really look the same.
static void test_random_damage() {
    const uintptr_t slope = definition(0, 4), window = definition(9, 3), long_machine = definition(16, 3);
    static const char name[] = "Window 1x3";
    Body::w(window + 0x298, name);
    uint32_t seed = 99;
    const auto roll = [&](uint32_t n) { return (seed = seed * 1103515245 + 12345) >> 16 & 0x7fff, (seed >> 16 & 0x7fff) % n; };
    for (const float dent : {1.0f, 0.0f}) {
        g_limit = 20, g_dent = dent, g_shards = true;
        Body b;
        for (int y = -10; y < 10; ++y)
            for (int z = -2; z < 2; ++z)
                for (int x = -20; x < 20;) {
                    const uint32_t kind = roll(10);
                    const int n = kind < 2 ? 4 : kind == 2 || kind == 3 ? 3 : 1;
                    if (x + n > 20 || kind == 9) { ++x; continue; }
                    b.part({x, y, z}, kind < 2 ? slope : kind == 2 ? window : kind == 3 ? long_machine : block, v, n), x += n;
                }
        std::vector<uintptr_t> parts;
        for (auto& p : b.parts) parts.push_back(p.second);
        struct Look { uint64_t sig; std::vector<Vert> mesh, overlay; };
        const auto look = [&](Int3 m) {
            Look l;
            Int3 a = m;
            g_verts.clear();
            reinterpret_cast<uintptr_t(__fastcall*)(uintptr_t, uintptr_t, const Int3*, uintptr_t)>(g_base + kRebuild)(b.at(), 1, &a, 0);
            l.mesh = g_verts, l.sig = built({b.at(), m}), a = m, g_verts.clear(), g_in_overlay = true;
            g_overlay(b.at(), 1, &a);
            l.overlay = g_verts, g_in_overlay = false;
            return l;
        };
        const auto same = [](std::vector<Vert> a, std::vector<Vert> b, bool colour) { // the overlay's colour is the damage itself
            if (!colour) for (auto* v : {&a, &b}) for (Vert& q : *v) q.colour = 0;
            return a.size() == b.size() && (a.empty() || !std::memcmp(a.data(), b.data(), a.size() * sizeof(Vert)));
        };
        std::map<Int3, Look> now;
        const auto each = [&](auto f) { for (int x = -32; x < 32; x += 16) for (int y = -16; y < 16; y += 16) for (int z = -16; z < 16; z += 16) f(Int3{x, y, z}); };
        each([&](Int3 m) { now[m] = look(m); });
        int stale = 0, stale_overlay = 0, again = 0, changed = 0;
        for (int round = 0; round < 250; ++round) {
            const uintptr_t c = parts[roll(uint32_t(parts.size()))];
            Body::w(c + 8, roll(4) == 0 ? 0u : std::min(50u, rd<uint32_t>(c + 8) + 1 + roll(12)));
            each([&](Int3 m) {
                Look l = look(m);
                const bool as_before = same(l.mesh, now[m].mesh, true);
                changed += !as_before;
                if (l.sig == now[m].sig) stale += !as_before, stale_overlay += l.overlay.size() == now[m].overlay.size() && !same(l.overlay, now[m].overlay, false);
                else ++again;
                now[m] = std::move(l);
            });
        }
        printf("random damage, dents %s: %d chunk meshes changed, %d made again\n", dent > 0 ? "on" : "off", changed, again);
        check("  changed but not made again", stale, 0);
        check("  scorch marks that no longer fit", stale_overlay, 0);
    }
    g_limit = 5, g_dent = 1, g_shards = false;
    Body b;
    for (int x = -16; x < 20; ++x)
        for (int y = -16; y < 20; ++y) b.part({x, y, 0}, block, v);
    g_built.clear(), b.damage({8, 8, 0}, 2);
    int n = 0;
    for (int i = 0; i < 27; ++i) n += refresh(b.at(), 1, {(i % 3 - 1) * 16, (i / 3 % 3 - 1) * 16, (i / 9 - 1) * 16});
    check("one block in the middle of a plate dented: chunks made again", n, 2);
}

// Collisions: a V-shaped bow, turned and far from the origin, into the side of a ship; the same with a flat front.
static void test_collisions() {
    g_limit = 25, g_dent = 0, g_ram = 1;
    const auto place = [&](Body& b, double turn, V3 at) { // turned about y
        static std::map<uintptr_t, std::vector<double>> object;
        auto& o = object[b.at()];
        o.assign(0x100 / 8, 0);
        const double m[16] = {std::cos(turn), 0, -std::sin(turn), 0, 0, 1, 0, 0, std::sin(turn), 0, std::cos(turn), 0, at.x, at.y, at.z, 1};
        std::memcpy(&o[3], m, sizeof m), Body::w(b.at() + 0x6c0, o.data());
    };
    for (const bool sharp : {true, false}) {
        printf("%s:\n", sharp ? "sharp bow" : "flat bow");
        Body side, bow;
        for (int x = -30; x <= 30; ++x)
            for (int y = -10; y <= 10; ++y)
                for (int z : {0, 1, 12}) side.part({x, y, z}, x == 9 && z == 1 && std::abs(y) < 3 ? machine : block, v);
        // the ship comes along +z in its own axes; its tip is at z = 0
        for (int z = -40; z <= 0; ++z)
            for (int y = -6; y <= 6; ++y)
                for (int x = -8; x <= 8; ++x) {
                    const int wide = sharp ? std::min(8, -z) : 8;
                    if (std::abs(x) == wide || (!sharp && z == 0) || (sharp && std::abs(x) < wide && std::abs(y) == 6)) bow.part({x, y, z}, block, v);
                }
        Body::w(side.at() + 0x6d0, 1.5f), Body::w(bow.at() + 0x6d0, -5.0f);
        std::vector<uint8_t> app(0x17000), e1(0x40), e2(0x40), v1(0x40), v2(0x40);
        uintptr_t entries[2] = {uintptr_t(e1.data()), uintptr_t(e2.data())}, b1[1] = {side.at()}, b2[1] = {bow.at()};
        ring(uintptr_t(app.data()) + 0x16da8, entries, 2), ring(uintptr_t(v1.data()), b1, 1), ring(uintptr_t(v2.data()), b2, 1);
        Body::w(entries[0] + 8, v1.data()), Body::w(entries[0] + 0x10, 5), Body::w(entries[1] + 8, v2.data()), Body::w(entries[1] + 0x10, 5);
        const uintptr_t a = uintptr_t(app.data());
        const double turn = 0.6;
        const V3 base{12000, 3, -8000}, ahead{std::sin(turn), 0, std::cos(turn)};
        place(side, turn, base);
        const auto nothing = [](const Ram&, const Pressed&) {};
        // the side's face is at mesh z -0.125 = -1.625 from its centre; the tip at +0.125 = +5.125 from the bow's
        double now = 0;
        for (int i = 30; i >= 0; --i) place(bow, turn, base + ahead * (-1.625 - 5.125 - i / 60.0 * 8)), rams(a, now += 1 / 60.0, [] { return true; }, nothing);
        const int whole = draw(side);
        const auto flat = g_verts;
        // the contact as the game does it: into the ring, then the damage
        alignas(8) static uint8_t contacts[0x28 * 4];
        Body::w(side.at() + 0x1e0, contacts), Body::w(side.at() + 0x1e8, 4u);
        float* at = reinterpret_cast<float*>(contacts + 0x28 + 4);
        at[0] = 0, at[1] = 0, at[2] = -1.625f;
        const auto hit = [&](float power, bool contact) {
            float other[3] = {at[0], at[1], at[2]};
            before_hit(side.at(), contact ? at : other, power, std::min(power / 2000, 4.0f));
            for (auto& [p, c] : side.parts) {
                const double r = std::sqrt(double(p.x * p.x + p.y * p.y + p.z * p.z));
                const int d = (int(power / 2000) * 4 - int(r + 0.5)) / 3 + 1;
                if (r < 17 && d > 0) Body::w(c + 8, std::min(50u, rd<uint32_t>(c + 8) + d));
            }
        };
        Pressed did;
        uintptr_t who = 0;
        int calls = 0;
        LARGE_INTEGER t0, t1, f;
        const auto tick = [&] { rams(a, now += 1 / 60.0, [] { return true; }, [&](const Ram&, const Pressed& p) { did = p, who = p.other, ++calls; }); };
        for (int i = 0; i < 3; ++i) hit(20000, true);
        QueryPerformanceFrequency(&f), QueryPerformanceCounter(&t0), tick(), QueryPerformanceCounter(&t1);
        printf("    speed %.2f, depth %.2f, corners %d, 3 contacts at one spot in %.2f ms\n", did.speed, did.depth, did.corners, double(t1.QuadPart - t0.QuadPart) * 1000 / double(f.QuadPart));
        check("  found the other ship", who == bow.at() && calls == 1, 1);
        check("  measured 8 m/s", std::lround(did.speed), 8);
        check("  nothing disappeared", draw(side), whole);
        const auto pressed = g_verts;
        // how deep the outer face went, along the hull at half height
        std::map<int, double> deep;
        double most = 0;
        int turned = 0, machine_moved = 0;
        for (size_t i = 0; i < flat.size() && i < pressed.size(); ++i) {
            const double d = pressed[i].p[2] - flat[i].p[2];
            if (std::fabs(flat[i].p[2] + 0.125) < 0.01 && std::fabs(flat[i].p[1] - 0.125) < 0.01) deep[int(std::lround((flat[i].p[0] - 0.125) * 4))] = d;
            most = std::max(most, d), turned += d < -0.12;
            if (std::fabs(flat[i].p[0] - 9 * 0.25) < 0.13 && flat[i].p[2] > 0.1 && flat[i].p[2] < 0.4 && std::fabs(flat[i].p[1]) < 0.6) machine_moved += d != 0;
        }
        printf("    depth in cm along the hull:");
        for (const auto& [x, d] : deep) if (std::abs(x) < 16) printf(" %.0f", d * 100);
        printf("\n");
        check("  as deep as it said", std::fabs(most - did.depth) < 0.1, 1);
        check("  pushed outwards", turned, 0);
        check("  machine moved", machine_moved, 0);
        if (sharp) check("  V: deepest at the tip, half a metre to the side clearly less", deep[-1] > did.depth - 0.12 && deep[-4] < deep[-1] - 0.2 && deep[-5] < deep[-3], 1);
        else check("  flat: as deep 1.25 m to the side", std::fabs(deep[-6] - deep[-1]) < 0.12, 1);
        int cracks = 0;
        std::map<std::tuple<int, int, int>, std::array<float, 3>> to;
        draw_overlay(side);
        const auto marks = g_verts;
        for (size_t i = 0; i < flat.size(); ++i) {
            const auto [it, fresh] = to.insert({{int(std::lround(flat[i].p[0] * 8)), int(std::lround(flat[i].p[1] * 8)), int(std::lround(flat[i].p[2] * 8))}, {pressed[i].p[0], pressed[i].p[1], pressed[i].p[2]}});
            for (int k = 0; k < 3; ++k) if (std::fabs(it->second[k] - pressed[i].p[k]) > 1e-5) { ++cracks; break; }
        }
        check("  corners that no longer meet", cracks, 0);
        check("  scorch overlay drawn", !marks.empty(), 1);
        // chunks made again only if they changed
        int again = 0;
        while (!g_dirty.order.empty()) again += step(a, 1, [] { return true; });
        check("  all drawn by now, nothing to do again", again, 0);
        hit(20000, true), tick();
        check("  same collision again: no corner moves", did.corners, 0);
        draw(side); // the game's marks make this happen after every hit
        // weld halfway, then all the way
        for (auto& [p, c] : side.parts) Body::w(c + 8, rd<uint32_t>(c + 8) / 2);
        draw(side);
        double half = 0;
        for (size_t i = 0; i < flat.size() && i < g_verts.size(); ++i) half = std::max(half, double(g_verts[i].p[2] - flat[i].p[2]));
        printf("    deepest %.2f, welded halfway %.2f\n", most, half);
        check("  welded halfway: half the dent", std::fabs(half - most / 2) < 0.08, 1);
        for (auto& [p, c] : side.parts) Body::w(c + 8, rd<uint32_t>(c + 8) * 2);
        draw(side);
        half = 0;
        for (size_t i = 0; i < flat.size() && i < g_verts.size(); ++i) half = std::max(half, double(g_verts[i].p[2] - flat[i].p[2]));
        check("  damaged again: the welded part stays welded", std::fabs(half - most / 2) < 0.08, 1);
        { // a crash makes something explode: fragments everywhere, a few on each block, up to 50 on the counter
            const size_t bent_parts = g_bends[side.at()].bent.size();
            const auto counters = [&] { std::vector<uint32_t> all; for (auto& [p, c] : side.parts) all.push_back(rd<uint32_t>(c + 8)); return all; };
            const auto was = counters();
            for (int i = 0; i < 600; ++i) {
                const float frag[3] = {float(i % 30) * 0.25f - 3.75f, float(i / 30) * 0.25f - 2.5f, -1.5f};
                before_hit(side.at(), frag, 300, 0.15f);
                if (i % 10 == 9) tick();
            }
            for (auto& [p, c] : side.parts) if (rd<uint32_t>(c + 8)) Body::w(c + 8, 50u);
            draw(side);
            check("  fragments after a crash: nothing disappears", bent_parts > 0 && bent_parts == g_bends[side.at()].bent.size() && g_verts.size() == flat.size(), 1);
            size_t i = 0;
            for (auto& [p, c] : side.parts) Body::w(c + 8, was[i++]);
        }
        for (int i = 0; i < 20; ++i) hit(2000, false), tick();
        check("  a gun hit then breaks bent blocks", draw(side) != whole, 1);
        for (auto& [p, c] : side.parts) Body::w(c + 8, 0u);
        draw(side);
        check("  welded: flat again", g_verts.size() == flat.size() && !std::memcmp(g_verts.data(), flat.data(), flat.size() * sizeof(Vert)), 1);
        check("  no moved corners left", (long long)g_bends[side.at()].push.size(), 0);
        // the ground: nobody near
        g_recent.clear(), place(bow, turn, base + ahead * 50), tick();
        calls = 0, hit(20000, true), hit(20000, true), hit(20000, true), tick(), tick();
        check("  hit on the ground: no other ship", calls == 1 && !who, 1);
        check("  standing still: no dent, but nothing disappears", draw(side) == whole && g_bends[side.at()].push.empty(), 1);
        g_ram = 0;
        for (auto& [p, c] : side.parts) Body::w(c + 8, 0u);
        draw(side), g_bends.clear();
        hit(20000, true), hit(20000, true), hit(20000, true), tick();
        check("  collision dents off: blocks disappear as before", draw(side) != whole, 1);
        g_ram = 1;
        const auto heal = [&] { for (auto& [p, c] : side.parts) Body::w(c + 8, 0u); draw(side); g_recent.clear(); };
        const auto run_in = [&](double gap, double sideways, double speed) { // ends with this gap, moving ahead or along the hull
            const V3 along{std::cos(turn), 0, -std::sin(turn)};
            for (int i = 40; i >= 0; --i) place(bow, turn, base + (sideways ? along * (i / 60.0 * speed) : ahead * (-i / 60.0 * speed)) + ahead * (-1.625 - 5.125 - gap)), tick();
        };
        heal(), run_in(2, 1, 5), hit(20000, true), tick();
        check("  hit on the ground, a ship passes 2 m away: not that one", !who && g_bends[side.at()].push.empty(), 1);
        { // our ship runs into a dock at 6 m/s, straight, then slides along it
            const V3 along{std::cos(turn), 0, -std::sin(turn)};
            for (const bool slide : {false, true}) {
                heal(), g_bends.clear(), g_tracks.clear();
                place(bow, turn, base + ahead * 80);
                for (int i = 40; i >= 0; --i) place(side, turn, base + (slide ? along : ahead) * (i / 60.0 * 6)), tick();
                for (int i = 0; i < 3; ++i) hit(38000, true);
                tick();
                draw(side);
                double deepest = 0, wide = 0, out = 0;
                for (size_t i = 0; i < flat.size() && i < g_verts.size(); ++i) {
                    const double d = g_verts[i].p[2] - flat[i].p[2];
                    deepest = std::max(deepest, d), out = std::min(out, d);
                    if (d > 0.1) wide = std::max(wide, std::fabs(double(flat[i].p[0])));
                }
                printf("    dock, %s: speed %.1f, depth %.2f, deepest %.2f, reaches %.2f m to the side\n", slide ? "sliding" : "straight", did.speed, did.depth, deepest, wide);
                check("  dock: a dent, nothing disappears", g_verts.size() == flat.size() && !who && did.touched && std::fabs(did.speed - 6) < 0.2 && deepest > did.depth * 0.6 && deepest < 1, 1);
                check("  dock: round, not outwards", wide > 0.8 && wide < 3.2 && out > -0.12, 1);
            }
            // scraping along it for 5 s
            int presses = 0;
            double spent = 0;
            for (int i = 0; i < 300; ++i) {
                const double x = 3 - i / 50.0;
                place(side, turn, base - along * x), at[0] = float(x), before_hit(side.at(), at, 38000, 4);
                QueryPerformanceCounter(&t0), tick(), QueryPerformanceCounter(&t1);
                spent += double(t1.QuadPart - t0.QuadPart) * 1000 / double(f.QuadPart), presses += !did.again;
            }
            draw(side);
            printf("    dock scrape for 5 s: %d of 300 contacts worked out, %.2f ms a tick\n", presses, spent / 300);
            check("  dock scrape: most contacts skipped", presses > 5 && presses < 60 && g_verts.size() == flat.size(), 1); // not draw(): it counts two bent faces at one spot once
            at[0] = 0, place(side, turn, base), heal(), g_bends.clear(), g_tracks.clear();
        }
        heal(), run_in(0, 0, 8), hit(3900, true), tick(), draw(side);
        double worst_step = 0, last = 0;
        deep.clear();
        for (size_t i = 0; i < flat.size() && i < g_verts.size(); ++i)
            if (std::fabs(flat[i].p[2] + 0.125) < 0.01 && std::fabs(flat[i].p[1] - 0.125) < 0.01) deep[int(std::lround((flat[i].p[0] - 0.125) * 4))] = g_verts[i].p[2] - flat[i].p[2];
        for (const auto& [x, d] : deep) worst_step = std::max(worst_step, std::fabs(d - last)), last = d;
        printf("    weak hit: depth %.2f, biggest step %.2f\n", did.depth, worst_step);
        check("  weak hit: no sharp step at its edge", did.depth > 0.05 && worst_step < (sharp ? 0.26 : 0.18), 1); // the V itself is a 45 degree slope
        // from one side, then from the other: the wall is one block thick there (z 12 is far behind, z 0 and 1 together are two)
        heal(), run_in(0, 0, 8), hit(20000, true), tick();
        const size_t before = g_bends[side.at()].push.size();
        for (int i = 40; i >= 0; --i) place(bow, turn + 3.14159265358979, base + ahead * (-1.5 + 0.375 + 5.125 + i / 60.0 * 8)), tick();
        g_recent.clear(), at[2] = -1.5f + 0.375f, hit(20000, true), tick(), draw(side);
        double near_far = 1e9; // thickness left of the wall, per corner column
        std::map<std::pair<int, int>, std::pair<double, double>> wall;
        for (size_t i = 0; i < flat.size() && i < g_verts.size(); ++i) {
            const std::pair k{int(std::lround(flat[i].p[0] * 8)), int(std::lround(flat[i].p[1] * 8))};
            if (std::fabs(flat[i].p[2] + 0.125) < 0.01) wall.try_emplace(k, 1e9, 1e9).first->second.first = g_verts[i].p[2];
            if (std::fabs(flat[i].p[2] - 0.375) < 0.01) wall.try_emplace(k, 1e9, 1e9).first->second.second = g_verts[i].p[2];
        }
        for (const auto& [k, w] : wall) if (w.first < 1e8 && w.second < 1e8) near_far = std::min(near_far, w.second - w.first);
        printf("    hit from both sides: thinnest %.2f m of 0.50, %zu then %zu corners\n", near_far, before, g_bends[side.at()].push.size());
        check("  a wall hit from both sides doesn't turn inside out", near_far > 0.02 && did.touched, 1);
        at[2] = -1.625f;
        // scraping: along the hull for 5 s, a contact each tick
        heal();
        int presses = 0;
        double spent = 0, slowest = 0;
        const V3 along{std::cos(turn), 0, -std::sin(turn)};
        for (int i = 0; i < 300; ++i) {
            const double x = -3 + i / 50.0;
            place(bow, turn, base + along * x + ahead * (-1.625 - 5.125));
            at[0] = float(x), before_hit(side.at(), at, 20000, 4);
            QueryPerformanceCounter(&t0), tick(), QueryPerformanceCounter(&t1);
            const double ms = double(t1.QuadPart - t0.QuadPart) * 1000 / double(f.QuadPart);
            spent += ms, slowest = std::max(slowest, ms), presses += !did.again;
        }
        printf("    scraping for 5 s: %d of 300 contacts worked out, %.2f ms a tick, slowest %.2f\n", presses, spent / 300, slowest);
        check("  most contacts of a scrape are skipped, none wait", presses < 60 && presses > 5 && g_rams.empty(), 1);
        at[0] = 0;
        for (int i = 0; i < 400; ++i) at[1] = float(i % 20), at[2] = float(i / 20), before_hit(side.at(), at, 9000, 4);
        at[1] = 0, at[2] = -1.625f;
        check("  a flood of contacts stays short", g_rams.size() <= 64, 1);
        if (sharp) { // a hollow hull hits a dock in many ways
            g_rams.clear(), g_shots.clear(), g_tracks.clear(), g_bends.clear(), g_recent.clear();
            const uintptr_t was_body = b1[0];
            Body::w(entries[1] + 0x10, 4); // no other ship
            const auto bent_blocks = [&](Body& b, double* worst) { // turned inside out; the biggest jump between neighbour corners
                const auto& push = g_bends[b.at()].push;
                const auto at_corner = [&](int x, int y, int z) {
                    const auto i = push.find({x, y, z});
                    const V3 p{x * 0.25, y * 0.25, z * 0.25};
                    return i == push.end() ? p : p + V3{i->second.d[0], i->second.d[1], i->second.d[2]};
                };
                int inverted = 0;
                *worst = 0;
                for (auto& [p, c] : b.parts) {
                    bool bad = false;
                    for (int k = 0; k < 8; ++k) {
                        const int sx = k & 1 ? -1 : 1, sy = k & 2 ? -1 : 1, sz = k & 4 ? -1 : 1, x = p.x + (k & 1), y = p.y + (k >> 1 & 1), z = p.z + (k >> 2);
                        const V3 q = at_corner(x, y, z), ex = (at_corner(x + sx, y, z) - q) * sx, ey = (at_corner(x, y + sy, z) - q) * sy, ez = (at_corner(x, y, z + sz) - q) * sz;
                        bad |= ex.cross(ey).dot(ez) <= 0;
                        for (const V3& e : {ex, ey, ez}) *worst = std::max(*worst, e.length());
                    }
                    inverted += bad;
                }
                return inverted;
            };
            struct Case { const char* name; int half; V3 speed[2], contact[2]; float power; int most_inverted; };
            const double z6 = 24 * 0.25 + 0.125; // the bow of a hull of +-24 voxels
            const auto run = [&](const Case& cs) {
                Body hull;
                for (int x = -cs.half; x <= cs.half; ++x)
                    for (int y = -8; y <= 8; ++y)
                        for (int z = -24; z <= 24; ++z)
                            if (std::abs(x) == cs.half || y == -8 || std::abs(z) == 24) hull.part({x, y, z}, block, v); // open at the top
                b1[0] = hull.at(), g_tracks.clear(), g_bends.clear(), g_recent.clear();
                Body::w(hull.at() + 0x1e0, contacts), Body::w(hull.at() + 0x1e8, 4u);
                int moved_out = 0;
                double worst = 0, off = 0;
                for (int n = 0; n < 2 && cs.power > 0 && (n == 0 || cs.speed[1].length() > 0); ++n) {
                    for (int i = 40; i >= 0; --i) place(hull, 0, base - cs.speed[n] * (i / 60.0)), tick();
                    at[0] = float(cs.contact[n].x), at[1] = float(cs.contact[n].y), at[2] = float(cs.contact[n].z);
                    before_hit(hull.at(), at, cs.power, 4);
                    for (auto& [p, c] : hull.parts) {
                        const V3 far_off = V3{p.x * 0.25, p.y * 0.25, p.z * 0.25} - cs.contact[n];
                        const int d = (int(cs.power / 2000) * 4 - int(far_off.length() * 4 + 0.5)) / 3 + 1;
                        if (far_off.length() < 4.25 && d > 0) Body::w(c + 8, std::min(50u, rd<uint32_t>(c + 8) + d));
                    }
                    tick();
                    // where the dent is deepest, and which way it went
                    const V3 inward = n == 0 && std::fabs(cs.contact[0].z) > 5 ? V3{0, 0, -1} : V3{cs.contact[n].x > 0 ? -1.0 : 1.0, 0, 0};
                    double best = 0;
                    V3 where;
                    for (const auto& [c, p] : g_bends[hull.at()].push) {
                        const double in = V3{p.d[0], p.d[1], p.d[2]}.dot(inward);
                        const V3 q = V3{(c.x - 0.5) * 0.25, (c.y - 0.5) * 0.25, (c.z - 0.5) * 0.25};
                        if ((q - cs.contact[n]).length() < 1.5 && in < -0.05) ++moved_out;
                        if ((q - cs.contact[n]).length() < 4 && in > best + 0.02) best = in, where = q;
                    }
                    off = std::max(off, best > 0 ? (where - cs.contact[n]).length() : 9);
                    printf("    %s, hit %d: %.2f m in, %.2f m from the contact\n", cs.name, n + 1, best, (where - cs.contact[n]).length());
                    if (best < 0.2 * did.depth / 0.8 || did.depth < 0.2) off = 9;
                }
                const int inverted = bent_blocks(hull, &worst);
                printf("      %d blocks inside out, longest edge %.2f m, %d corners outwards\n", inverted, worst, moved_out);
                check("  goes in, at the contact", off < 0.8 && !moved_out, 1);
                check("  blocks inside out", inverted <= cs.most_inverted ? 0 : inverted, 0);
                b1[0] = was_body;
            };
            const double x2 = 8 * 0.25 + 0.125;
            for (const double deep_in : {0.0, 0.1, 0.15, 0.3}) {
                printf("   contact %.2f m inside the skin\n", deep_in);
                run({"bow head-on", 8, {{0, 0, 8}}, {{0, 0, z6 - deep_in}}, 38000, 0});
                run({"side, moving mostly ahead", 8, {{3, 0, 6}}, {{x2 - deep_in, 0, 0}}, 38000, 0});
                run({"slide", 8, {{0, 0, 6}}, {{x2 - deep_in, 0, 1}}, 38000, 0});
            }
            run({"slide near the top edge", 8, {{0, 0, 6}}, {{x2, 1.8, 0}}, 38000, 0});
            run({"slide, a bit inwards", 8, {{0.5, 0, 6}}, {{x2, 0, 0}}, 38000, 0});
            run({"slide, a bit inwards, weak", 8, {{0.5, 0, 6}}, {{x2, 0, 0}}, 5000, 0});
            run({"slide, more inwards", 8, {{2, 0, 6}}, {{x2, 0, 0}}, 38000, 0});
            run({"slide, a bit outwards", 8, {{-0.5, 0, 6}}, {{x2, 0, 0}}, 38000, 0});
            for (const int half : {4, 5, 8}) {
                printf("   hull %.2f m wide\n", half * 0.5 + 0.25);
                const double x = half * 0.25 + 0.125;
                run({"both sides", half, {{4, 0, 0}, {-4, 0, 0}}, {{x, 0, 0}, {-x, 0, 0}}, 38000, 0});
                run({"bow then side", half, {{0, 0, 8}, {4, 0, 0}}, {{0, 0, z6}, {x, 0, z6 - 0.6}}, 38000, 0});
            }
            Body::w(entries[1] + 0x10, 5), at[0] = 0, at[1] = 0, at[2] = -1.625f, g_tracks.clear(), g_bends.clear(), g_recent.clear(), g_rams.clear();
        }
        { // shot while the ships still touch, a contact every tick
            g_rams.clear(), g_bends.clear(), heal(), run_in(0, 0, 8);
            for (int i = 0; i < 8; ++i) hit(20000, true), tick();
            const int bent_look = draw(side);
            for (int i = 0; i < 20; ++i) hit(2000, false), hit(20000, true), tick();
            hit(20000, true), tick();
            check("  gunfire breaks bent blocks while the ships still touch", draw(side) != bent_look, 1);
            check("  nothing stays pending", (long long)g_bends[side.at()].pending.size(), 0);
            // two contacts wait for the same blocks: the first one's end doesn't free them
            heal(), g_bends.clear();
            before_hit(side.at(), at, 20000, 4), at[0] = 2, before_hit(side.at(), at, 20000, 4), at[0] = 0;
            const size_t both = g_bends[side.at()].pending.size();
            rams(a, now += 1 / 60.0, [] { return false; }, nothing);
            check("  one of two waiting contacts done: the other keeps its blocks", g_rams.size() == 1 && g_bends[side.at()].pending.size() == g_rams[0].parts.size() && both > 0, 1);
            tick();
            check("  both done: nothing pending", (long long)g_bends[side.at()].pending.size(), 0);
            // a body without a usable place
            before_hit(side.at(), at, 20000, 4);
            Body::w(side.at() + 0x6c0, uintptr_t(0)), tick(), place(side, turn, base);
            check("  no place known: nothing stays pending", (long long)g_bends[side.at()].pending.size(), 0);
        }
        { // a long slope, bent, then shot at its far end
            heal(), g_rams.clear(), g_bends.clear();
            Body b;
            b.part({0, 0, 0}, definition(0, 4), v, 4), b.damage({0, 0, 0}, 50);
            Body::w(b.at() + 0x1e0, contacts), Body::w(b.at() + 0x1e8, 4u);
            g_bends[b.at()].bent[{0, 0, 0}] = 0;
            const float far_end[3] = {0.75f, 0, 0};
            before_hit(b.at(), far_end, 300, 0.15f);
            check("  a shot at the far end of a bent slope counts", g_shots.size() == 1 && g_shots[0].parts.size() >= 1 && g_shots[0].parts.begin()->first.x == 0, 1);
            g_shots.clear(), g_bends.clear(), g_bends[side.at()];
        }
        Body::w(entries[0] + 0x10, 4), tick();
        check("  ship gone: forgotten", (long long)g_bends.count(side.at()), 0);
        g_dirty.order.clear(), g_dirty.in.clear(), g_tracks.clear(), g_bends.clear();
    }
}

// Saving: crash, save, unload, load as another object, look the same.
static void test_saving() {
    printf("saving:\n");
    g_limit = 25, g_dent = 0, g_ram = 1;
    g_rams.clear(), g_shots.clear(), g_tracks.clear(), g_bends.clear(), g_recent.clear(), g_kept.clear(), g_dirty.order.clear(), g_dirty.in.clear();
    const auto build = [&](Body& b, int side) { // a plate and a second one behind it
        for (int x = -20; x <= 20; ++x)
            for (int y = -8; y <= 8; ++y)
                for (int z : {0, 1, 12 + side}) b.part({x, y, z}, block, v);
    };
    static std::map<uintptr_t, std::vector<double>> object;
    const auto place = [&](Body& b, V3 at) {
        auto& o = object[b.at()];
        o.assign(0x100 / 8, 0);
        const double m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, at.x, at.y, at.z, 1};
        std::memcpy(&o[3], m, sizeof m), Body::w(b.at() + 0x6c0, o.data());
    };
    std::vector<uint8_t> app(0x17000), e1(0x40), v1(0x40);
    uintptr_t entries[1] = {uintptr_t(e1.data())};
    ring(uintptr_t(app.data()) + 0x16da8, entries, 1);
    const uintptr_t a = uintptr_t(app.data()), e = entries[0];
    Body::w(e + 4, 3050u), Body::w(e + 8, v1.data());
    double now = 1000;
    const auto tick = [&](int n = 1) { while (n--) rams(a, now += 1 / 60.0, [] { return true; }, [](const Ram&, const Pressed&) {}); };
    const auto put_bodies = [&](std::vector<uintptr_t>& bs) { ring(uintptr_t(v1.data()), bs.data(), uint32_t(bs.size())), Body::w(e + 0x10, 5); };
    const auto damage_of = [](Body& b) { std::map<Int3, uint32_t> d; for (auto& [p, c] : b.parts) d[p] = rd<uint32_t>(c + 8); return d; };
    const auto set_damage = [](Body& b, const std::map<Int3, uint32_t>& d) { for (auto& [p, c] : b.parts) Body::w(c + 8, d.at(p)); };
    // Another object lists its faces in another order, and the file has whole mm: every corner needs one of the other mesh within 2 mm.
    const auto same = [](const std::vector<Vert>& x, const std::vector<Vert>& y) {
        const auto alone = [](const std::vector<Vert>& from, const std::vector<Vert>& in) {
            std::multimap<Int3, const Vert*> cm;
            const auto cell = [](const Vert& v, int i, int j, int k) { return Int3{int(std::floor(v.p[0] * 100)) + i, int(std::floor(v.p[1] * 100)) + j, int(std::floor(v.p[2] * 100)) + k}; };
            for (const Vert& v : in) cm.insert({cell(v, 0, 0, 0), &v});
            int n = 0;
            for (const Vert& v : from) {
                bool found = false;
                for (int k = 0; k < 27 && !found; ++k) {
                    const auto [a, b] = cm.equal_range(cell(v, k % 3 - 1, k / 3 % 3 - 1, k / 9 - 1));
                    for (auto i = a; i != b && !found; ++i) {
                        found = i->second->colour == v.colour;
                        for (int q = 0; q < 3; ++q) found &= std::fabs(i->second->p[q] - v.p[q]) < 0.002f && std::fabs(i->second->n[q] - v.n[q]) < 0.05f;
                    }
                }
                n += !found;
            }
            return n;
        };
        size_t in_order = 0;
        for (size_t i = 0; i < x.size() && i < y.size(); ++i) in_order += std::fabs(x[i].p[0] - y[i].p[0]) < 0.002f && std::fabs(x[i].p[1] - y[i].p[1]) < 0.002f && std::fabs(x[i].p[2] - y[i].p[2]) < 0.002f;
        const int a = alone(x, y), b = alone(y, x);
        printf("    %zu and %zu corners, %zu at the same place in the list, without a partner %d and %d\n", x.size(), y.size(), in_order, a, b);
        return x.size() == y.size() && !a && !b;
    };
    Body one, two;
    build(one, 0), build(two, 3);
    std::vector<uintptr_t> bs{two.at(), one.at()};
    put_bodies(bs), place(two, {0, 0, 0});
    alignas(8) static uint8_t contacts[0x28 * 4];
    Body::w(one.at() + 0x1e0, contacts), Body::w(one.at() + 0x1e8, 4u);
    float* at = reinterpret_cast<float*>(contacts + 4);
    at[0] = at[1] = 0, at[2] = -0.125f;
    for (int i = 40; i >= 0; --i) place(one, {0, 0, i * 0.1}), tick();
    before_hit(one.at(), at, 38000, 4);
    for (auto& [p, c] : one.parts) if (p.x * p.x + p.y * p.y + p.z * p.z < 280) Body::w(c + 8, 30u);
    tick(2), draw(one);
    const auto crashed = g_verts;
    const auto d1 = damage_of(one), d2 = damage_of(two);
    const Bends before = g_bends[one.at()];
    const size_t bent = g_bends[one.at()].bent.size(), push = g_bends[one.at()].push.size();
    check("  crash bent something", bent > 100 && push > 50, 1);
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring dir = std::wstring(tmp) + L"battle_scars_test_" + std::to_wstring(GetCurrentProcessId()) + L"\\", data = dir + L"data\\", saves = dir + L"saves\\", scene = dir + L"scene.xml";
    CreateDirectoryW(dir.c_str(), nullptr), CreateDirectoryW(saves.c_str(), nullptr);
    const auto save = [&] { return save_kept(all_bends(), data, scene, saves); };
    std::wstring file; // set after the first save
    const auto write = [](const std::wstring& path, const std::string& s) { FILE* f = nullptr; if (_wfopen_s(&f, path.c_str(), L"wb") == 0 && f) fwrite(s.data(), 1, s.size(), f), fclose(f); };
    write(scene, "<vehicles><vehicle id=\"3049\" x=\"\"/><vehicle id=\"3050\" y=\"1\"/></vehicles>");
    check("  nothing in the folder yet", load_kept(data, scene), 0), g_bends[one.at()] = before;
    g_bends[one.at()].key = {3050, 1};
    check("  saved: bodies", save(), 1);
    { std::string s; read_file(scene, s), file = data + file_for(s); }
    check("  under the name of this scene", list(data + L"*.bin").size() == 1 && GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES && list(data + L"*.tmp").empty(), 1);
    std::string bytes;
    read_file(file, bytes);
    printf("    %zu bent blocks, %zu corners: %zu bytes\n", bent, push, bytes.size());
    {
        Kept back;
        int accepted = 0;
        for (size_t i = 0; i < bytes.size(); i += 7) { std::string s = bytes; s[i] ^= 0x41; accepted += unpack(s, back); }
        for (size_t n = 0; n < bytes.size(); n += 13) accepted += unpack(bytes.substr(0, n), back);
        // a right checksum over nonsense counts
        for (const uint32_t n : {5u, 0xffffffffu}) {
            std::string s = bytes.substr(0, bytes.size() - 4);
            std::memcpy(&s[8], &n, 4);
            const uint32_t c = checksum(s.data(), s.size());
            s.append(reinterpret_cast<const char*>(&c), 4), accepted += unpack(s, back);
        }
        check("  damaged files that were taken", accepted, 0);
        check("  read back the same", unpack(bytes, back) && pack(back) == bytes, 1);
    }
    // the world is loaded again: other objects, the two bodies the other way round, the damage a bit late
    Body::w(e + 0x10, 4);
    check("  loaded: bodies", load_kept(data, scene), 1);
    Body new_one, new_two;
    build(new_one, 0), build(new_two, 3), place(new_one, {5, 5, 5}), place(new_two, {5, 5, 5});
    bs = {new_one.at(), new_two.at()}, put_bodies(bs);
    tick(40);
    check("  no damage yet: waits", g_bends.empty() && g_kept.size() == 1, 1);
    set_damage(new_one, d1), set_damage(new_two, d2);
    check("  saved again while it waits: still in there", save(), 1);
    draw(new_one);
    check("  before that it has holes", g_verts.size() < crashed.size(), 1);
    g_dirty.order.clear(), g_dirty.in.clear();
    tick(40);
    check("  marked to be drawn again", !g_dirty.order.empty(), 1);
    draw(new_one);
    check("  looks as before the save", same(g_verts, crashed) && g_kept.empty() && !g_bends.count(new_two.at()), 1);
    // the same addresses again after another load of the same save
    check("  loaded once more", load_kept(data, scene), 1);
    tick(2), draw(new_one);
    check("  the same object, another world: as before the save", same(g_verts, crashed), 1);
    // out of sight and back, no save involved (also for clients)
    Body::w(e + 0x10, 4), tick(3);
    check("  unloaded: kept", g_bends.empty() && g_kept.size() == 1, 1);
    check("  saved while it is unloaded", save(), 1);
    Body::w(e + 0x10, 5), tick(2), draw(new_one);
    check("  back in sight: as before", same(g_verts, crashed), 1);
    // another vehicle with other parts, and one that was repaired
    Body other;
    other.part({0, 0, 40}, block, v), place(other, {5, 5, 5});
    load_kept(data, scene), bs = {other.at()}, put_bodies(bs), tick(700);
    check("  other parts: nothing given back, and forgotten", g_bends.empty() && g_kept.empty(), 1);
    for (auto& [p, c] : new_one.parts) Body::w(c + 8, 0u);
    load_kept(data, scene), bs = {new_one.at()}, put_bodies(bs), tick(700);
    check("  repaired: the same", g_bends.empty() && g_kept.empty(), 1);
    write(scene, "<vehicles><vehicle id=\"3049\"/></vehicles>");
    check("  another world: not its bends", load_kept(data, scene), 0);
    { std::string s; read_file(scene, s), write(data + file_for(s), bytes); }
    check("  a vehicle that is no longer in the world", load_kept(data, scene), 0);
    check("  a new world: nothing", load_kept(data, L""), 0);
    write(scene, "<vehicles><vehicle id=\"3049\" x=\"\"/><vehicle id=\"3050\" y=\"1\"/></vehicles>"), write(file, bytes.substr(0, 100));
    check("  half a file", load_kept(data, scene), -1);
    check("  nothing bent: nothing to write", save(), 0);
    { // many autosaves: the ones that a save still has stay
        for (const Found& f : list(data + L"*.bin")) DeleteFileW((data + f.name).c_str());
        const auto world = [](int i) { return "<vehicles><vehicle id=\"3050\"/></vehicles>" + std::string(size_t(i), ' '); };
        Kept one_bend;
        one_bend[{3050, 0}].bent[{0, 0, 0}] = 1;
        for (int i : {0, 3}) {
            const std::wstring s = saves + std::to_wstring(i) + L"\\";
            CreateDirectoryW(s.c_str(), nullptr), write(s + L"scene.xml", world(i));
        }
        write(data + L"notes.txt", "mine");
        int bad = 0;
        for (int i = 0; i < 60; ++i) write(scene, world(i)), bad += save_kept(one_bend, data, scene, saves) != 1, Sleep(2);
        const auto has = [&](int i) { write(scene, world(i)); return load_kept(data, scene) == 1; };
        check("  60 saves: 40 files stay", !bad && list(data + L"bends_*.bin").size() == 40, 1);
        check("  those of saves that exist and the newest, and nobody else's", has(0) && has(3) && has(59) && has(22) && !has(1) && !has(4) && !has(21) && list(data + L"notes.txt").size() == 1, 1);
        for (int i : {0, 3}) DeleteFileW((saves + std::to_wstring(i) + L"\\scene.xml").c_str()), RemoveDirectoryW((saves + std::to_wstring(i)).c_str());
    }
    for (const Found& f : list(data + L"*.*")) DeleteFileW((data + f.name).c_str());
    DeleteFileW(scene.c_str()), RemoveDirectoryW(data.c_str()), RemoveDirectoryW(saves.c_str());
    check("  temporary files gone", RemoveDirectoryW(dir.c_str()) != 0, 1);
    { // a big scene.xml
        const std::string s(10 << 20, 'x');
        LARGE_INTEGER t0, t1, f;
        QueryPerformanceFrequency(&f), QueryPerformanceCounter(&t0);
        const std::wstring n = file_for(s);
        QueryPerformanceCounter(&t1);
        printf("    10 MB scene: %.0f ms (%zu)\n", double(t1.QuadPart - t0.QuadPart) * 1000 / double(f.QuadPart), n.size());
    }
    { // many wrecks that are deleted, and one from the save that is far away
        g_kept.clear(), g_bends.clear();
        g_kept[{7, 0}].bent[{0, 0, 0}] = 1;
        for (uint32_t k = 100; k < 300; ++k) g_bends[k].bent[{0, 0, 0}] = 1, keep(k, {k, 0});
        check("  200 wrecks deleted: only the last 40 stay, and the one from the save", g_kept.size() == 41 && g_kept.count({7, 0}) && g_kept.count({299, 0}) && g_kept.count({260, 0}) && !g_kept.count({259, 0}), 1);
        g_kept.clear();
    }
    { // cost of a big one
        Kept big;
        for (uint32_t k = 1; k <= 20; ++k)
            for (int i = 0; i < 20000; ++i) big[{k, 0}].bent[{i % 100, i / 100, int(k)}] = 1, big[{k, 0}].push[{i % 100, i / 100, int(k)}] = {{0.1f, 0.2f, 0.3f}, 7};
        LARGE_INTEGER t0, t1, t2, f;
        QueryPerformanceFrequency(&f), QueryPerformanceCounter(&t0);
        const std::string s = pack(big);
        QueryPerformanceCounter(&t1);
        Kept back;
        const bool ok = unpack(s, back);
        QueryPerformanceCounter(&t2);
        printf("    20 wrecks of 20000 blocks: %.1f MB, packed in %.0f ms, unpacked in %.0f ms\n", s.size() / 1e6, double(t1.QuadPart - t0.QuadPart) * 1000 / double(f.QuadPart), double(t2.QuadPart - t1.QuadPart) * 1000 / double(f.QuadPart));
        check("  and the same", ok && pack(back) == s, 1);
    }
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    const HMODULE exe = argc > 1 ? LoadLibraryExA(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES) : nullptr;
    if (!exe) return printf("can't map the exe (%lu)\n", GetLastError()), 2;
    g_base = reinterpret_cast<uintptr_t>(exe);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(exe);
    const DWORD stamp = reinterpret_cast<const IMAGE_NT_HEADERS*>(g_base + dos->e_lfanew)->FileHeader.TimeDateStamp;
    if (stamp != 0x6b21ad68) return printf("wrong build %lx\n", stamp), 2;
    for (uintptr_t a = g_base + 0x1000000; !g_stub && a < g_base + 0x70000000; a += 0x10000)
        g_stub = static_cast<uint8_t*>(VirtualAlloc(reinterpret_cast<void*>(a), 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));

    g_query = reinterpret_cast<QueryFn>(g_base + kQuery), g_covered = reinterpret_cast<CoveredFn>(g_base + kCovered);
    g_build = reinterpret_cast<BuildFn>(g_base + kBuild), g_overlay = reinterpret_cast<OverlayFn>(g_base + kOverlay), g_overlay_build = reinterpret_cast<OverlayBuildFn>(g_base + kOverlayBuild);
    g_limit = 50, g_dent = 0, g_shards = false; // the first tests count faces
    replace(0x9bd998, &m_new), replace(0x9bd58c, &m_delete), replace(0xa679e4, &m_alloc), replace(kFree, &m_free);
    replace(0x4d6650, &gpu_entry), replace(0x4d6500, &gpu_entry), replace(0x4d6590, &gpu_nothing), replace(0x4d6760, &gpu_nothing), replace(0x4d61f0, &gpu_upload);
    redirect(0x5094ec, kQuery, &h_query), redirect(0x50818b, kQuery, &h_query);
    redirect(0x50a3fb, kCovered, &h_covered), redirect(0x5090d3, kCovered, &h_covered), redirect(0x5079b0, kBuild, &h_build), redirect(0x507be6, kOverlayBuild, &h_overlay_build);

    // The game's own block functions where the builders use them; no extra meshes.
    static uintptr_t vt[256];
    for (auto& f : vt) f = reinterpret_cast<uintptr_t>(&zero);
    const uintptr_t block_vt = 0xc4e960;
    vt[0x280 / 8] = rd<uintptr_t>(g_base + block_vt + 0x280);
    vt[0x288 / 8] = rd<uintptr_t>(g_base + block_vt + 0x288), vt[0x290 / 8] = rd<uintptr_t>(g_base + block_vt + 0x290);
    v = reinterpret_cast<uintptr_t>(vt), block = definition(0), machine = definition(16), long_block = definition(0, 2);

    test_destroyed_blocks(), test_machines_and_long_parts(), test_plate_across_chunks(), test_solid_cube(), test_dents();
    test_torn_metal(), test_full_meshes();
    test_random_damage(), test_collisions(), test_saving();
    printf(g_bad ? "%d WRONG\n" : "all good\n", g_bad);
    return g_bad != 0;
}
