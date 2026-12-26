// Battle Scars: damaged blocks of a vehicle dent, and destroyed ones are no longer drawn. Look only.
//
// Game build 0x6b21ad68 = v1.15.33 (2026-12-16) only; every address is an RVA in stormworks64.exe. How it works: holes.h.
// - 0x504250(body, ctx, .., float pos[3], float D, float radius, ..) adds a hit's damage. Welding (0x505420), parts that report a
//   change (0x505bd0) and a loaded or reset vehicle (0x507ec0) make the overlay of the chunks they touch again (0x507aa0).
//   Both only mark chunks here.
// - 0x8c36d0(app, .., .., ctx, ..) handles one tick's events on the host and on clients: client hits, and the end of a vehicle's
//   load. The marked chunks are made again right after it, with the same ctx its own mesh uploads use.
// - 0x64d850 starts a world and 0x6577b0 saves it: keep.h.
#include "ram.h"
#include "game.h"
#include "hooks.h"
#include "log.h"
#include "sdk.h"
#include "sdk_v2.hpp"

#include <windows.h>
#include <atomic>
#include <cwchar>
#include <string>
#include <utility>

namespace {
constexpr uint32_t kBuildId = 0x6b21ad68;

// Not the first bytes of a function: another mod may have hooked it.
struct Check { uintptr_t rva; uint8_t len; uint8_t b[24]; };
const Check kChecks[] = {
#include "checks.inc"
};

using namespace holes;
using DamageFn = uintptr_t(__fastcall*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, const float*, uintptr_t, uintptr_t, uintptr_t,
                                        uintptr_t, uintptr_t, uintptr_t);
DamageFn g_damage = nullptr;
using StepFn = uintptr_t(__fastcall*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
StepFn g_step = nullptr;
using Fn8 = uintptr_t(__fastcall*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
Fn8 g_world_start = nullptr, g_save = nullptr;
constexpr uintptr_t kWorldStart = 0x64d850, kSave = 0x6577b0, kIsHost = 0xdc35af;
std::atomic<int> g_lines{0};

void fault(const char* where, unsigned long code) {
    g_on = false;
    swlog("fault %08lx in %s: no new holes until the game restarts", code, where);
    mod_status("Off: a game memory access faulted (see battle_scars.log)");
}
double ms_since(LARGE_INTEGER a) {
    LARGE_INTEGER z, f;
    QueryPerformanceCounter(&z), QueryPerformanceFrequency(&f);
    return double(z.QuadPart - a.QuadPart) * 1000 / double(f.QuadPart);
}
// About 2 ms a tick on average. One thick chunk can take 20 ms and can't be split, so the next ticks pay for it.
constexpr double kBudget = 2;
void after_step(uintptr_t app, uintptr_t ctx) {
    static double debt = 0, worst = 0;
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    static const LARGE_INTEGER start = t;
    rams(app, ms_since(start) / 1000, [&] { return ms_since(t) < kBudget; }, [&](const Ram& r, uintptr_t other, const Pressed& p) {
        static int lines = 0;
        if (!p.again && lines++ < 1000)
            swlog("collision: body %llx with %llx, strength %.0f, radius %.1f m, %.1f m/s, dent %.2f m, %d corners moved, %.2f ms", static_cast<unsigned long long>(r.body),
                  static_cast<unsigned long long>(other), r.power, r.radius, p.speed, p.depth, p.corners, ms_since(t));
    });
    if (g_restored) swlog("%d vehicle parts got their bends back", std::exchange(g_restored, 0));
    static double logged = 0;
    if (g_hits && ms_since(start) - logged > 1000) {
        swlog("gunfire or fragments: %d hits on bent vehicles, %d bent parts broken", g_hits, g_broke);
        logged = ms_since(start), g_hits = g_broke = 0;
    }
    // Long collisions must not stop the redraws: the debt has a limit, and every 8th tick is for them.
    static int waited = 0;
    debt = std::min(debt + ms_since(t), 20.0);
    if (debt >= kBudget && ++waited < 8) {
        debt -= kBudget;
        return;
    }
    waited = 0;
    QueryPerformanceCounter(&t);
    const int chunks = step(app, ctx, [&] { return ms_since(t) < kBudget; });
    const double ms = ms_since(t);
    debt = std::max(0.0, debt + ms - kBudget);
    if (!chunks) return;
    const bool slowest = ms > worst;
    if (slowest) worst = ms;
    if (g_lines++ < 500 || slowest) swlog("%d chunk(s) drawn again, %.2f ms%s", chunks, ms, slowest ? " (slowest so far)" : "");
}

uintptr_t __fastcall query_detour(uintptr_t tree, Ring* out, const Int3* lo, const Int3* hi) {
    const uintptr_t r = g_query(tree, out, lo, hi);
    __try { after_query(out); } __except (EXCEPTION_EXECUTE_HANDLER) { fault("a part list", GetExceptionCode()); }
    return r;
}
uintptr_t __fastcall covered_detour(uintptr_t a, uintptr_t surface, uintptr_t part, uintptr_t neighbour) {
    __try {
        if (uncovers(neighbour)) return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { fault("a face", GetExceptionCode()); }
    return g_covered(a, surface, part, neighbour);
}
uintptr_t __fastcall build_detour(uintptr_t body, const Int3* box, uintptr_t out, uintptr_t flag) {
    __try { before_build(body, box, (flag & 0xff) != 0); } __except (EXCEPTION_EXECUTE_HANDLER) { fault("a mesh", GetExceptionCode()); }
    const uintptr_t r = g_build(body, box, out, flag);
    __try { after_build(out); } __except (EXCEPTION_EXECUTE_HANDLER) { fault("a dent", GetExceptionCode()); }
    return r;
}
uintptr_t __fastcall overlay_build_detour(uintptr_t body, const Int3* box, uintptr_t out) {
    __try { before_overlay_build(body); } __except (EXCEPTION_EXECUTE_HANDLER) { fault("a scorch mark", GetExceptionCode()); }
    const uintptr_t r = g_overlay_build(body, box, out);
    __try { after_overlay_build(body, box, out); } __except (EXCEPTION_EXECUTE_HANDLER) { fault("a scorch mark", GetExceptionCode()); }
    return r;
}
uintptr_t __fastcall overlay_detour(uintptr_t body, uintptr_t ctx, const Int3* min) {
    const Int3 m = *min;
    const uintptr_t r = g_overlay(body, ctx, min);
    if (g_on) {
        __try { mark_chunk(body, m); } __except (EXCEPTION_EXECUTE_HANDLER) { fault("a repair", GetExceptionCode()); }
    }
    return r;
}
uintptr_t __fastcall damage_detour(uintptr_t body, uintptr_t ctx, uintptr_t c, uintptr_t d, const float* pos, uintptr_t amount, uintptr_t radius,
                                   uintptr_t h, uintptr_t i, uintptr_t j, uintptr_t k) {
    const float at[3] = {pos[0], pos[1], pos[2]};
    float r, power;
    std::memcpy(&r, &radius, sizeof r), std::memcpy(&power, &amount, sizeof power);
    if (g_on) {
        __try { before_hit(body, pos, power, r); } __except (EXCEPTION_EXECUTE_HANDLER) { fault("a collision", GetExceptionCode()); }
    }
    const uintptr_t ret = g_damage(body, ctx, c, d, pos, amount, radius, h, i, j, k);
    if (g_on) {
        __try { mark_hit(body, at, r); } __except (EXCEPTION_EXECUTE_HANDLER) { fault("a hit", GetExceptionCode()); }
    }
    return ret;
}

uintptr_t __fastcall step_detour(uintptr_t app, uintptr_t b, uintptr_t c, uintptr_t ctx, uintptr_t e, uintptr_t f) {
    const uintptr_t r = g_step(app, b, c, ctx, e, f);
    if (g_on) {
        __try { after_step(app, ctx); } __except (EXCEPTION_EXECUTE_HANDLER) { fault("a redraw", GetExceptionCode()); }
    }
    return r;
}

std::wstring game_file(const wchar_t* name) { // only to read
    wchar_t p[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(L"APPDATA", p, MAX_PATH);
    return n && n < MAX_PATH ? std::wstring(p) + L"\\Stormworks\\" + name : std::wstring();
}
std::wstring data_dir() { return std::wstring(mod_dir()) + L"\\data\\"; }
void world_starts(bool from_save) {
    const bool ours = from_save && rd<uint8_t>(g_base + kIsHost);
    const int n = load_kept(data_dir(), ours ? game_file(L"working\\scene.xml") : L"");
    if (n < 0) swlog("the bends of this save are damaged: none loaded");
    else if (ours) swlog("%d bent vehicle parts in this save", n);
}
void saved(const std::map<Key, Bends>& bends) {
    const int n = save_kept(bends, data_dir(), game_file(L"working\\scene.xml"), game_file(L"saves\\"));
    if (n < 0) swlog("couldn't keep the bends for this save");
    else if (n) swlog("kept the bends of %d vehicle parts for this save", n);
}
uintptr_t __fastcall world_start_detour(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d, uintptr_t e, uintptr_t f, uintptr_t g, uintptr_t h) {
    const uintptr_t r = g_world_start(a, b, c, d, e, f, g, h);
    if (g_on) {
        __try { world_starts((r & 0xff) != 0); } __except (EXCEPTION_EXECUTE_HANDLER) { fault("a world start", GetExceptionCode()); }
    }
    return r;
}
void take_bends(std::map<Key, Bends>& to) { to = all_bends(); }
void before_save(std::map<Key, Bends>& bends) {
    __try {
        if (rd<uint8_t>(g_base + kIsHost)) take_bends(bends);
    } __except (EXCEPTION_EXECUTE_HANDLER) { fault("a save", GetExceptionCode()); }
}
void after_save(const std::map<Key, Bends>& bends) {
    __try { saved(bends); } __except (EXCEPTION_EXECUTE_HANDLER) { fault("a save", GetExceptionCode()); }
}
uintptr_t __fastcall save_detour(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d, uintptr_t e, uintptr_t f, uintptr_t g, uintptr_t h) {
    std::map<Key, Bends> bends; // as they are when the game writes the damage
    if (g_on) before_save(bends);
    const uintptr_t r = g_save(a, b, c, d, e, f, g, h);
    if (g_on && !bends.empty()) after_save(bends);
    return r;
}

template <class F> bool hook(uintptr_t rva, F detour, F& original) {
    return hook_address(g_base + rva, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(&original));
}
bool g_ready = false;
bool install() {
    if (!g_ready) return true;
    // The ones that start a rebuild come last: nothing is hidden or made again until all are in and g_on is set.
    if (hook(kQuery, &query_detour, g_query) && hook(kCovered, &covered_detour, g_covered) && hook(kBuild, &build_detour, g_build) &&
        hook(kOverlayBuild, &overlay_build_detour, g_overlay_build) && hook(kStep, &step_detour, g_step) &&
        hook(kWorldStart, &world_start_detour, g_world_start) && hook(kSave, &save_detour, g_save) &&
        hook(kOverlay, &overlay_detour, g_overlay) && hook(kDamage, &damage_detour, g_damage)) {
        g_on = true;
        return true;
    }
    swlog("a hook failed: off");
    mod_status("Off: couldn't hook the game");
    return false;
}
HookRegistrar g_reg{{"battle scars", false, &install}};

bool setup() {
    if (dedicated_server()) return true;
    if (game_build() != kBuildId) {
        swlog("game build %08x, made for %08x: off", game_build(), kBuildId);
        mod_status("Off: made for game build %08x only", kBuildId);
        return false; // or the SDK writes "OK" over it
    }
    g_base = game_base();
    for (const Check& c : kChecks)
        if (std::memcmp(reinterpret_cast<const void*>(g_base + c.rva), c.b, c.len) != 0) {
            swlog("code at rva %llx doesn't match: off", static_cast<unsigned long long>(c.rva));
            mod_status("Off: the game code it needs looks different");
            return false;
        }
    std::wstring v;
    if (swml2::setting(L"scars", L"damage", v) == SWML_OK && !v.empty()) {
        const int n = _wtoi(v.c_str());
        if (n > 0) g_limit = uint32_t(std::min(n, 50));
    }
    if (swml2::setting(L"scars", L"dent", v) == SWML_OK && !v.empty()) g_dent = float(std::clamp(_wtoi(v.c_str()), 0, 100)) / 100;
    if (swml2::setting(L"scars", L"ram", v) == SWML_OK && !v.empty()) g_ram = float(std::clamp(_wtoi(v.c_str()), 0, 200)) / 100;
    g_ready = true;
    swlog("ready: blocks dent up to %.0f %% and disappear at %u damage; collisions press in up to %.2f m", g_dent * 100, g_limit, g_ram);
    return true;
}
ModSetup registration{setup};
} // namespace
