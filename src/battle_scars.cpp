// Battle Scars: damaged blocks of a vehicle dent, and destroyed ones leave a hole with torn metal in it. Look only.
//
// This file hooks the game (one build only, see engine.h). The rest, each on top of the one before it:
//   engine.h  the game's memory            holes.h   chunk meshes without destroyed parts    press.h  one body dents another
//   parts.h   which parts bend, are gone   save.h    bends in a file for each save           ram.h    contacts and gunfire
//   dents.h   where corners move to        tracks.h  vehicles that come and go
//   shards.h  torn metal in the holes
//
// - kDamage(body, ctx, .., float pos[3], float strength, float radius, ..) adds a hit's damage. Welding (0x505420), parts that report a
//   change (0x505bd0) and a loaded or reset vehicle (0x507ec0) make the overlay of the chunks they touch again (kOverlay).
//   Both only mark chunks here.
// - kStep(app, .., .., ctx, ..) handles one tick's events: client hits, and the end of a vehicle's load. The marked chunks are made again
//   right after it, with the same ctx its own mesh uploads use.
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
using namespace holes;
constexpr uint32_t kBuildId = 0x6b21ad68;

// Not the first bytes of a function: another mod may have hooked it.
struct Check { uintptr_t rva; uint8_t len; uint8_t b[24]; };
const Check kChecks[] = {
#include "checks.inc"
};

bool g_on = false;
void fault(const char* where, unsigned long code) {
    g_on = false;
    swlog("fault %08lx in %s: no new holes until the game restarts", code, where);
    mod_status("Off: a game memory access faulted (see battle_scars.log)");
}
// Everything we do in the game's threads goes through here: a bad pointer turns the mod off and doesn't take the game down.
template <class F> void guarded(const char* where, F f) {
    if (!g_on) return;
    __try { f(); } __except (EXCEPTION_EXECUTE_HANDLER) { fault(where, GetExceptionCode()); }
}

class Stopwatch {
public:
    Stopwatch() { QueryPerformanceCounter(&start_); }
    double ms() const {
        LARGE_INTEGER now, frequency;
        QueryPerformanceCounter(&now), QueryPerformanceFrequency(&frequency);
        return double(now.QuadPart - start_.QuadPart) * 1000 / double(frequency.QuadPart);
    }
private:
    LARGE_INTEGER start_;
};
const Stopwatch g_clock; // since the mod was loaded

// The log lines of one step. Game thread only.
void log_ram(const Ram& r, const Pressed& p, double ms) {
    static int lines = 0;
    if (p.again || lines++ >= 1000) return;
    swlog("collision: body %llx with %llx, strength %.0f, radius %.1f m, %.1f m/s, dent %.2f m, %d corners moved, %.2f ms",
          static_cast<unsigned long long>(r.body), static_cast<unsigned long long>(p.other), r.power, r.radius, p.speed, p.depth, p.corners, ms);
}
void log_counts() {
    static double logged = 0;
    if (g_restored) swlog("%d vehicle parts got their bends back", std::exchange(g_restored, 0));
    if (!g_hits || g_clock.ms() - logged <= 1000) return;
    swlog("gunfire or fragments: %d hits on bent vehicles, %d bent parts broken", g_hits, g_broke);
    logged = g_clock.ms(), g_hits = g_broke = 0;
}
void log_redraw(int chunks, double ms) {
    static int lines = 0;
    static double worst = 0;
    const bool slowest = ms > worst;
    if (slowest) worst = ms;
    if (lines++ < 500 || slowest) swlog("%d chunk(s) drawn again, %.2f ms%s", chunks, ms, slowest ? " (slowest so far)" : "");
}
// About 2 ms a tick on average: one thick chunk can take 20 ms and can't be split, so the next ticks pay
// for it. Game thread only.
constexpr double kBudget = 2;
void after_step(uintptr_t app, uintptr_t ctx) {
    static double debt = 0;
    static int waited = 0;
    const Stopwatch bending;
    rams(app, g_clock.ms() / 1000, [&] { return bending.ms() < kBudget; },
         [&](const Ram& r, const Pressed& p) { log_ram(r, p, bending.ms()); });
    log_counts();
    // Long collisions must not stop the redraws: the debt has a limit, and every 8th tick is for them.
    debt = std::min(debt + bending.ms(), 20.0);
    if (debt >= kBudget && ++waited < 8) {
        debt -= kBudget;
        return;
    }
    waited = 0;
    const Stopwatch drawing;
    const int chunks = step(app, ctx, [&] { return drawing.ms() < kBudget; });
    const double ms = drawing.ms();
    debt = std::max(0.0, debt + ms - kBudget);
    if (chunks) log_redraw(chunks, ms);
}

// Worlds that start and are saved.
std::wstring game_file(const wchar_t* name) { // only to read
    wchar_t p[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(L"APPDATA", p, MAX_PATH);
    return n && n < MAX_PATH ? std::wstring(p) + L"\\Stormworks\\" + name : std::wstring();
}
std::wstring scene_file() { return game_file(L"working\\scene.xml"); }
std::wstring data_dir() { return std::wstring(mod_dir()) + L"\\data\\"; }
void world_starts(bool from_save) {
    const bool ours = from_save && is_host();
    const int n = load_kept(data_dir(), ours ? scene_file() : L"");
    if (n < 0) swlog("the bends of this save are damaged: none loaded");
    else if (ours) swlog("%d bent vehicle parts in this save", n);
}
void saved(const Kept& bends) {
    const int n = save_kept(bends, data_dir(), scene_file(), game_file(L"saves\\"));
    if (n < 0) swlog("couldn't keep the bends for this save");
    else if (n) swlog("kept the bends of %d vehicle parts for this save", n);
}

// The hooks.
using Arg = uintptr_t;
using DamageFn = Arg(__fastcall*)(Arg body, Arg ctx, Arg, Arg, const float* pos, Arg strength, Arg radius, Arg, Arg, Arg, Arg);
using StepFn = Arg(__fastcall*)(Arg app, Arg, Arg, Arg ctx, Arg, Arg);
using WorldFn = Arg(__fastcall*)(Arg, Arg, Arg, Arg, Arg, Arg, Arg, Arg);
DamageFn g_damage = nullptr;
StepFn g_step = nullptr;
WorldFn g_world_start = nullptr, g_save = nullptr;

Arg __fastcall query_detour(Arg tree, Ring* out, const Int3* lo, const Int3* hi) {
    const Arg r = g_query(tree, out, lo, hi);
    guarded("a part list", [&] { after_query(out); });
    return r;
}
Arg __fastcall covered_detour(Arg a, Arg surface, Arg part, Arg neighbour) {
    bool open = false;
    guarded("a face", [&] { open = uncovers(neighbour); });
    return open ? 0 : g_covered(a, surface, part, neighbour);
}
Arg __fastcall build_detour(Arg body, const Int3* box, Arg out, Arg flag) {
    guarded("a mesh", [&] { before_build(body, box, (flag & 0xff) != 0); });
    const Arg r = g_build(body, box, out, flag);
    guarded("a dent", [&] { after_build(out); });
    return r;
}
Arg __fastcall overlay_build_detour(Arg body, const Int3* box, Arg out) {
    guarded("a scorch mark", [&] { before_overlay_build(body); });
    const Arg r = g_overlay_build(body, box, out);
    guarded("a scorch mark", [&] { after_overlay_build(body, box, out); });
    return r;
}
Arg __fastcall overlay_detour(Arg body, Arg ctx, const Int3* min) {
    const Int3 chunk = *min; // the game may write to it
    const Arg r = g_overlay(body, ctx, min);
    guarded("a repair", [&] { mark_chunk(body, chunk); });
    return r;
}
Arg __fastcall damage_detour(Arg body, Arg ctx, Arg c, Arg d, const float* pos, Arg strength, Arg radius, Arg h, Arg i, Arg j, Arg k) {
    const float at[3] = {pos[0], pos[1], pos[2]}; // it can be gone after the call
    float metres, power;
    std::memcpy(&metres, &radius, sizeof metres), std::memcpy(&power, &strength, sizeof power);
    guarded("a collision", [&] { before_hit(body, pos, power, metres); });
    const Arg r = g_damage(body, ctx, c, d, pos, strength, radius, h, i, j, k);
    guarded("a hit", [&] { mark_hit(body, at, metres); });
    return r;
}
Arg __fastcall step_detour(Arg app, Arg b, Arg c, Arg ctx, Arg e, Arg f) {
    const Arg r = g_step(app, b, c, ctx, e, f);
    guarded("a redraw", [&] { after_step(app, ctx); });
    return r;
}
Arg __fastcall world_start_detour(Arg a, Arg b, Arg c, Arg d, Arg e, Arg f, Arg g, Arg h) {
    const Arg r = g_world_start(a, b, c, d, e, f, g, h);
    guarded("a world start", [&] { world_starts((r & 0xff) != 0); });
    return r;
}
Arg __fastcall save_detour(Arg a, Arg b, Arg c, Arg d, Arg e, Arg f, Arg g, Arg h) {
    Kept bends; // as they are when the game writes the damage
    guarded("a save", [&] { if (is_host()) bends = all_bends(); });
    const Arg r = g_save(a, b, c, d, e, f, g, h);
    if (!bends.empty()) guarded("a save", [&] { saved(bends); });
    return r;
}

template <class F> bool hook(uintptr_t rva, F detour, F& original) {
    return hook_address(g_base + rva, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(&original));
}
bool g_ready = false;
bool install() {
    if (!g_ready) return true;
    // The ones that start a rebuild come last: nothing is hidden or made again until all are in and g_on is set.
    g_on = hook(kQuery, &query_detour, g_query) && hook(kCovered, &covered_detour, g_covered) && hook(kBuild, &build_detour, g_build) &&
           hook(kOverlayBuild, &overlay_build_detour, g_overlay_build) && hook(kStep, &step_detour, g_step) &&
           hook(kWorldStart, &world_start_detour, g_world_start) && hook(kSave, &save_detour, g_save) &&
           hook(kOverlay, &overlay_detour, g_overlay) && hook(kDamage, &damage_detour, g_damage);
    if (g_on) return true;
    swlog("a hook failed: off");
    mod_status("Off: couldn't hook the game");
    return false;
}
HookRegistrar g_reg{{"battle scars", false, &install}};

int setting(const wchar_t* name, int otherwise) {
    std::wstring v;
    return swml2::setting(L"scars", name, v) == SWML_OK && !v.empty() ? _wtoi(v.c_str()) : otherwise;
}
void load_settings() {
    if (const int damage = setting(L"damage", 0); damage > 0) g_limit = uint32_t(std::min(damage, 50));
    g_shards = swml2::boolean(L"scars", L"shards", true);
    g_dent = float(std::clamp(setting(L"dent", 100), 0, 100)) / 100;
    g_ram = float(std::clamp(setting(L"ram", 100), 0, 200)) / 100;
}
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
    load_settings();
    g_ready = true;
    swlog("ready: blocks dent up to %.0f %% and are destroyed at %u damage, %s; collisions press in up to %.2f m", g_dent * 100, g_limit,
          g_shards ? "which leaves torn metal" : "which leaves a hole", g_ram);
    return true;
}
ModSetup registration{setup};
} // namespace
