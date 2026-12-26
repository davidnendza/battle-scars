// What collisions bent, kept by vehicle: while it is unloaded, and for each save.
//
// - A vehicle keeps its number (entry+4, <vehicle id=".."> in scene.xml) in a save, and its parts keep their voxels.
// - The save job 0x6577b0 writes working/scene.xml and copies the working folder to saves/<name>. A world starts in 0x64d850, which
//   copies it back. So scene.xml is the same, byte for byte, after a save and at the next start of that world.
// - Our files stay in this mod's own data folder, which SWML keeps when it updates the mod. Their name comes from the scene.xml they
//   belong to. The game's files are only read.
// - Clients have no save. They keep the shapes until they join another world.
#pragma once
#include "holes.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdio>
#include <string>
#include <string_view>

namespace holes {
using Key = std::pair<uint32_t, uint32_t>;   // vehicle number, which of its bodies
inline std::map<Key, Bends> g_kept;          // under g_bend_lock
inline int g_world = 0;                      // counts worlds; under g_bend_lock

// Text would be 5 times as long. All little endian: magic, count, then per body: vehicle, body, how many bent, how many push,
// bent = 3 x int16 voxel, uint8 gun damage; push = 3 x int16 corner, 3 x int16 mm, uint8 damage. Last a checksum of it all.
constexpr std::string_view kMagic = "BSCARS1\n";
inline uint32_t checksum(const char* p, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; ++i) h = (h ^ uint8_t(p[i])) * 16777619u;
    return h;
}
inline std::string pack(const std::map<Key, Bends>& all) {
    std::string s(kMagic);
    const auto put = [&](auto v) { s.append(reinterpret_cast<const char*>(&v), sizeof v); };
    const auto put3 = [&](const Int3& p) { put(int16_t(p.x)), put(int16_t(p.y)), put(int16_t(p.z)); };
    put(uint32_t(all.size()));
    for (const auto& [key, b] : all) {
        put(key.first), put(key.second), put(uint32_t(b.bent.size())), put(uint32_t(b.push.size()));
        for (const auto& [p, gun] : b.bent) put3(p), put(uint8_t(std::clamp(gun, 0, 255)));
        for (const auto& [c, p] : b.push) {
            put3(c);
            for (const float d : p.d) put(int16_t(std::lround(std::clamp(d, -30.0f, 30.0f) * 1000)));
            put(uint8_t(std::min(p.peak, 50u)));
        }
    }
    put(checksum(s.data(), s.size()));
    return s;
}
inline bool unpack(const std::string& s, std::map<Key, Bends>& out) { // false, and nothing in out: not ours, or damaged
    out.clear();
    if (s.size() < kMagic.size() + 8 || !s.starts_with(kMagic)) return false;
    const size_t end = s.size() - 4;
    if (rd<uint32_t>(uintptr_t(s.data()) + end) != checksum(s.data(), end)) return false;
    size_t at = kMagic.size();
    bool ok = true;
    const auto get = [&](auto v) {
        if (end - at < sizeof v) return ok = false, decltype(v){};
        std::memcpy(&v, s.data() + at, sizeof v), at += sizeof v;
        return v;
    };
    const auto get3 = [&] { Int3 p; p.x = get(int16_t()), p.y = get(int16_t()), p.z = get(int16_t()); return p; };
    for (uint32_t n = get(uint32_t()); ok && n; --n) {
        const uint32_t vehicle = get(uint32_t()), body = get(uint32_t()), bent = get(uint32_t()), push = get(uint32_t());
        Bends b;
        for (uint32_t i = 0; ok && i < bent; ++i) { const Int3 p = get3(); b.bent[p] = get(uint8_t()); }
        for (uint32_t i = 0; ok && i < push; ++i) {
            const Int3 c = get3();
            Push p;
            for (float& d : p.d) d = std::clamp(get(int16_t()) / 1000.0f, -3.0f, 3.0f);
            p.peak = std::min<uint32_t>(get(uint8_t()), 50);
            b.push[c] = p;
        }
        if (ok) out[{vehicle, body}] = std::move(b);
    }
    if (!ok || at != end) return out.clear(), false;
    return true;
}

inline bool read_file(const std::wstring& path, std::string& out) {
    FILE* f = nullptr;
    out.clear();
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
    char part[65536];
    for (size_t n; (n = fread(part, 1, sizeof part, f)) != 0 && out.size() < (256u << 20);) out.append(part, n);
    fclose(f);
    return true;
}
// All that is bent now, for a save.
inline std::map<Key, Bends> all_bends() {
    std::map<Key, Bends> all;
    const std::lock_guard lock(g_bend_lock);
    for (const auto& [body, b] : g_bends) {
        if (!b.key.first || (b.bent.empty() && b.pending.empty())) continue;
        Bends& to = all[b.key];
        to.bent = b.bent, to.push = b.push;
        for (const auto& p : b.pending) to.bent.try_emplace(p.first, 0);
    }
    for (const auto& [key, b] : g_kept) all[key] = b; // not given back yet, so what is on the body now is less
    return all;
}
// Our file for a world: bends_<hash>_<size>.bin of its scene.xml. A copy of a save finds the same file.
inline std::wstring file_for(const std::string& scene) {
    uint64_t h = 14695981039346656037ull;
    for (const char c : scene) h = (h ^ uint8_t(c)) * 1099511628211ull;
    wchar_t name[64];
    swprintf_s(name, L"bends_%016llx_%zu.bin", static_cast<unsigned long long>(h), scene.size());
    return name;
}
// The files in a folder that match a pattern, the oldest first.
struct Found { uint64_t time, size; std::wstring name; };
inline std::vector<Found> list(const std::wstring& pattern) {
    std::vector<Found> out;
    WIN32_FIND_DATAW d;
    const HANDLE h = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &d, FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE) return out;
    do out.push_back({uint64_t(d.ftLastWriteTime.dwHighDateTime) << 32 | d.ftLastWriteTime.dwLowDateTime, uint64_t(d.nFileSizeHigh) << 32 | d.nFileSizeLow, d.cFileName});
    while (FindNextFileW(h, &d));
    FindClose(h);
    std::sort(out.begin(), out.end(), [](const Found& a, const Found& b) { return a.time < b.time; });
    return out;
}
// Every autosave leaves a file. Above 40, the oldest ones go whose world no save has any more (by the size of its scene.xml).
inline void tidy(const std::wstring& dir, const std::wstring& saves, const std::wstring& current) {
    std::vector<Found> files = list(dir + L"bends_*.bin");
    if (files.size() <= 40) return;
    std::set<std::wstring> sizes;
    for (const Found& s : list(saves + L"*"))
        for (const Found& f : list(saves + s.name + L"\\scene.xml")) sizes.insert(L"_" + std::to_wstring(f.size) + L".bin");
    if (sizes.empty()) return; // can't tell
    size_t left = files.size();
    for (const Found& f : files) {
        if (left <= 40) break;
        const size_t at = f.name.rfind(L'_');
        if (f.name == current || at == f.name.npos || sizes.count(f.name.substr(at))) continue;
        left -= DeleteFileW((dir + f.name).c_str()) != 0;
    }
}
// The game has just written this scene. dir = our own folder, with a \ at the end. -1 = couldn't write, else how many bodies.
inline int save_kept(const std::map<Key, Bends>& all, const std::wstring& dir, const std::wstring& scene, const std::wstring& saves) {
    std::string s;
    if (all.empty()) return 0;
    if (!read_file(scene, s) || s.empty()) return -1;
    const std::wstring name = file_for(s), path = dir + name, beside = dir + L"bends.tmp";
    CreateDirectoryW(dir.c_str(), nullptr);
    s = pack(all);
    FILE* f = nullptr;
    if (_wfopen_s(&f, beside.c_str(), L"wb") != 0 || !f) return -1;
    bool ok = fwrite(s.data(), 1, s.size(), f) == s.size();
    ok = fclose(f) == 0 && ok;
    for (int i = 0; ok && !MoveFileExW(beside.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING); ++i) {
        if (i == 20) return -1;
        Sleep(10);
    }
    if (ok) tidy(dir, saves, name);
    return ok ? int(all.size()) : -1;
}
// A world starts. scene empty = nothing to load (a new world, or somebody else's). Vehicles that aren't in it are left out.
// -1 = the file is no good, else how many bodies.
inline int load_kept(const std::wstring& dir, const std::wstring& scene) {
    std::map<Key, Bends> all;
    std::string s, ours;
    bool good = true;
    if (!scene.empty() && !list(dir + L"bends_*.bin").empty() && read_file(scene, s) && read_file(dir + file_for(s), ours)) {
        good = unpack(ours, all);
        std::set<uint32_t> there;
        constexpr char tag[] = "<vehicle id=\"";
        for (size_t i = s.find(tag); i != s.npos; i = s.find(tag, i + 1)) there.insert(uint32_t(strtoul(s.c_str() + i + sizeof tag - 1, nullptr, 10)));
        std::erase_if(all, [&](const auto& k) { return !there.count(k.first.first); });
    }
    const std::lock_guard lock(g_bend_lock);
    g_bends.clear(), g_kept = std::move(all), ++g_world;
    return good ? int(g_kept.size()) : -1;
}
} // namespace holes
