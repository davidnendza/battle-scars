// Runs the real mesh builders of the game (the exe is only mapped, not started) on a made-up vehicle body, with our hooks on the
// calls, and counts the faces they draw.  test_holes.exe <stormworks64.exe of build 0x6b21ad68>
#include "../src/holes.h"
#define NOMINMAX
#include <windows.h>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
using namespace holes;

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

static uintptr_t __fastcall h_query(uintptr_t t, Ring* o, const Int3* a, const Int3* b) { const auto r = g_query(t, o, a, b); after_query(o); return r; }
static uintptr_t __fastcall h_covered(uintptr_t a, uintptr_t s, uintptr_t c, uintptr_t n) { return uncovers(n) ? 0 : g_covered(a, s, c, n); }
static uintptr_t __fastcall h_build(uintptr_t b, const Int3* m, uintptr_t o, uintptr_t f) {
    ++g_rebuilds, before_build(b, m, (f & 0xff) != 0);
    const auto r = g_build(b, m, o, f);
    after_build(o);
    return r;
}
static uintptr_t __fastcall h_overlay_build(uintptr_t b, const Int3* m, uintptr_t o) { const auto r = g_overlay_build(b, m, o); after_overlay_build(b, m, o); return r; }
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
            for (int k = 0; k < 3; ++k) dot += n[k] * q[c].n[k];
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
            for (int i = 0; i < 4; ++i) { // real corners, all wound the same way round
                float* p = verts + i * 7;
                const int a = o / 2, b1 = (a + 1) % 3, b2 = (a + 2) % 3, flip = o % 2;
                p[a] = p[4 + a] = flip ? -1.0f : 1.0f, p[a] *= 0.125f;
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
    g_limit = 50, g_dent = 0; // the first tests count faces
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
    const uintptr_t v = reinterpret_cast<uintptr_t>(vt), block = definition(0), machine = definition(16), long_block = definition(0, 2);

    g_on = true;
    {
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
    {
        Body b;
        b.part({0, 0, 0}, block, v), b.part({1, 0, 0}, machine, v), b.part({0, 1, 0}, long_block, v, 2);
        const int all = draw(b);
        b.damage({1, 0, 0}, 50);
        check("a machine at 50 stays", draw(b), all);
        b.damage({0, 1, 0}, 50);
        check("a two-block part at 50 goes whole", draw(b), 10);
    }
    { // a hull plate 36 x 36 x 1 across several chunks, shot through at a chunk corner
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
    { // cost: a solid 16-block cube, the worst chunk there is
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
    { // dents: a hull two chunks wide with a step in it and a machine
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
    { // Random damage on a hull with long parts, windows and machines across chunk borders: a chunk that isn't made again
      // because its sig is the same must really look the same.
        const uintptr_t slope = definition(0, 4), window = definition(9, 3), long_machine = definition(16, 3);
        static const char name[] = "Window 1x3";
        Body::w(window + 0x298, name);
        uint32_t seed = 99;
        const auto roll = [&](uint32_t n) { return (seed = seed * 1103515245 + 12345) >> 16 & 0x7fff, (seed >> 16 & 0x7fff) % n; };
        for (const float dent : {1.0f, 0.0f}) {
            g_limit = 20, g_dent = dent;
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
        g_limit = 5, g_dent = 1;
        Body b;
        for (int x = -16; x < 20; ++x)
            for (int y = -16; y < 20; ++y) b.part({x, y, 0}, block, v);
        g_built.clear(), b.damage({8, 8, 0}, 2);
        int n = 0;
        for (int i = 0; i < 27; ++i) n += refresh(b.at(), 1, {(i % 3 - 1) * 16, (i / 3 % 3 - 1) * 16, (i / 9 - 1) * 16});
        check("one block in the middle of a plate dented: chunks made again", n, 2);
    }
    printf(g_bad ? "%d WRONG\n" : "all good\n", g_bad);
    return g_bad != 0;
}
