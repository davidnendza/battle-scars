// Battle Scars: damaged blocks of a vehicle dent, and destroyed ones are no longer drawn. Look only.
//
// Game build 0x6b21ad68 = v1.15.33 (2026-12-16) only; every address is an RVA in stormworks64.exe. How it works: holes.h.
// - 0x504250(body, ctx, .., float pos[3], float D, float radius, ..) adds a hit's damage. Welding (0x505420), parts that report a
//   change (0x505bd0) and a loaded or reset vehicle (0x507ec0) make the overlay of the chunks they touch again (0x507aa0).
//   Both only mark chunks here.
// - 0x8c36d0(app, .., .., ctx, ..) handles one tick's events on the host and on clients: client hits, and the end of a vehicle's
//   load. The marked chunks are made again right after it, with the same ctx its own mesh uploads use.
#include "holes.h"
#include "game.h"
#include "hooks.h"
#include "log.h"
#include "sdk.h"
#include "sdk_v2.hpp"

#include <windows.h>
#include <atomic>
#include <cwchar>
#include <string>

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
    if (debt >= kBudget) {
        debt -= kBudget;
        return;
    }
    LARGE_INTEGER t;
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
    float r;
    std::memcpy(&r, &radius, sizeof r);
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

template <class F> bool hook(uintptr_t rva, F detour, F& original) {
    return hook_address(g_base + rva, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(&original));
}
bool g_ready = false;
bool install() {
    if (!g_ready) return true;
    // The ones that start a rebuild come last: nothing is hidden or made again until all are in and g_on is set.
    if (hook(kQuery, &query_detour, g_query) && hook(kCovered, &covered_detour, g_covered) && hook(kBuild, &build_detour, g_build) &&
        hook(kOverlayBuild, &overlay_build_detour, g_overlay_build) && hook(kStep, &step_detour, g_step) &&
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
    g_ready = true;
    swlog("ready: blocks dent up to %.0f %% and disappear at %u damage", g_dent * 100, g_limit);
    return true;
}
ModSetup registration{setup};
} // namespace
