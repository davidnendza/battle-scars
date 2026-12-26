// What collisions bent, in a file for each save.
//
// - A vehicle keeps its number (entry+4, <vehicle id=".."> in scene.xml) in a save, and its parts keep their voxels.
// - The save job 0x6577b0 writes working/scene.xml and copies the working folder to saves/<name>. A world starts in 0x64d850, which
//   copies it back. So scene.xml is the same, byte for byte, after a save and at the next start of that world.
// - Our files stay in this mod's own data folder, which SWML keeps when it updates the mod. Their name comes from the scene.xml they
//   belong to. The game's files are only read.
// - Clients have no save. They keep the shapes until they join another world (tracks.h).
#pragma once
#include "dents.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdio>
#include <set>
#include <string>
#include <string_view>

namespace holes {
using Kept = std::map<Key, Bends>;
inline Kept g_kept;     // of vehicles that aren't loaded; under g_bend_lock
inline int g_world = 0; // counts worlds; under g_bend_lock

// The file, all little endian: magic, count, then for each body: vehicle, body, how many bent, how many push, bent = 3 x int16 voxel,
// uint8 gun damage; push = 3 x int16 corner, 3 x int16 mm, uint8 damage. Last a checksum of it all. Text would be 5 times as long.
constexpr std::string_view kMagic = "BSCARS1\n";
inline uint32_t checksum(const char* p, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; ++i) h = (h ^ uint8_t(p[i])) * 16777619u;
    return h;
}
inline std::string pack(const Kept& all) {
    std::string s(kMagic);
    const auto put = [&](auto v) { s.append(reinterpret_cast<const char*>(&v), sizeof v); };
    const auto put3 = [&](const Int3& p) { put(int16_t(p.x)), put(int16_t(p.y)), put(int16_t(p.z)); };
    const auto put_mm = [&](float metres) { put(int16_t(std::lround(std::clamp(metres, -30.0f, 30.0f) * 1000))); };
    put(uint32_t(all.size()));
    for (const auto& [key, b] : all) {
        put(key.vehicle), put(key.body), put(uint32_t(b.bent.size())), put(uint32_t(b.push.size()));
        for (const auto& [part, gun] : b.bent) put3(part), put(uint8_t(std::clamp(gun, 0, 255)));
        for (const auto& [corner, p] : b.push) {
            put3(corner), put_mm(p.d.x), put_mm(p.d.y), put_mm(p.d.z);
            put(uint8_t(std::min(p.peak, 50u)));
        }
    }
    put(checksum(s.data(), s.size()));
    return s;
}
inline bool unpack(const std::string& s, Kept& out) { // false, and nothing in out: not ours, or damaged
    out.clear();
    if (s.size() < kMagic.size() + 8 || !s.starts_with(kMagic)) return false;
    const size_t end = s.size() - 4;
    if (rd<uint32_t>(uintptr_t(s.data()) + end) != checksum(s.data(), end)) return false;
    size_t at = kMagic.size();
    bool ok = true;
    const auto get = [&]<class T>(T& v) {
        if (end - at < sizeof v) { ok = false, v = {}; return; }
        std::memcpy(&v, s.data() + at, sizeof v), at += sizeof v;
    };
    const auto get3 = [&] { int16_t x, y, z; get(x), get(y), get(z); return Int3{x, y, z}; };
    const auto get_mm = [&] { int16_t mm; get(mm); return std::clamp(mm / 1000.0f, -3.0f, 3.0f); };
    uint32_t bodies;
    get(bodies);
    for (; ok && bodies; --bodies) {
        Key key;
        uint32_t bent, push;
        get(key.vehicle), get(key.body), get(bent), get(push);
        Bends b;
        for (; ok && bent; --bent) {
            const Int3 part = get3();
            uint8_t gun;
            get(gun), b.bent[part] = gun;
        }
        for (; ok && push; --push) {
            const Int3 corner = get3();
            const float x = get_mm(), y = get_mm(), z = get_mm();
            uint8_t peak;
            get(peak), b.push[corner] = {{x, y, z}, std::min<uint32_t>(peak, 50)};
        }
        if (ok) out[key] = std::move(b);
    }
    if (ok && at == end) return true;
    out.clear();
    return false;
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
inline bool write_file(const std::wstring& path, const std::string& s) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"wb") != 0 || !f) return false;
    const bool written = fwrite(s.data(), 1, s.size(), f) == s.size();
    return fclose(f) == 0 && written;
}
// Puts a finished file in the place of another one. A virus scanner can hold on to it for a moment.
inline bool move_file(const std::wstring& from, const std::wstring& to) {
    for (int tries = 0; tries < 21; ++tries) {
        if (tries) Sleep(10);
        if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    }
    return false;
}
// All that is bent now, for a save.
inline Kept all_bends() {
    Kept all;
    const std::lock_guard lock(g_bend_lock);
    for (const auto& [body, b] : g_bends) {
        if (!b.key.vehicle || (b.bent.empty() && b.pending.empty())) continue;
        Bends& to = all[b.key];
        to = b, to.bend_pending();
    }
    for (const auto& [key, b] : g_kept) all[key] = b; // not given back yet, so what is on the body now is less
    return all;
}
// Our file for a world: bends_<hash>_<size>.bin of its scene.xml. A copy of a save finds the same file.
inline std::wstring file_for(const std::string& scene) {
    Hash h;
    for (const char c : scene) h.add(uint8_t(c));
    wchar_t name[64];
    swprintf_s(name, L"bends_%016llx_%zu.bin", static_cast<unsigned long long>(h.value), scene.size());
    return name;
}
// The files in a folder that match a pattern, the oldest first.
struct Found { uint64_t time, size; std::wstring name; };
inline std::vector<Found> list(const std::wstring& pattern) {
    std::vector<Found> out;
    WIN32_FIND_DATAW d;
    const HANDLE h = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &d, FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE) return out;
    const auto whole = [](DWORD high, DWORD low) { return uint64_t(high) << 32 | low; };
    do out.push_back({whole(d.ftLastWriteTime.dwHighDateTime, d.ftLastWriteTime.dwLowDateTime), whole(d.nFileSizeHigh, d.nFileSizeLow), d.cFileName});
    while (FindNextFileW(h, &d));
    FindClose(h);
    std::sort(out.begin(), out.end(), [](const Found& a, const Found& b) { return a.time < b.time; });
    return out;
}
constexpr size_t kMostFiles = 40;
// Every autosave leaves a file. Above kMostFiles, the oldest ones go whose world no save has any more (by the size of its scene.xml).
inline void tidy(const std::wstring& dir, const std::wstring& saves, const std::wstring& current) {
    std::vector<Found> files = list(dir + L"bends_*.bin");
    if (files.size() <= kMostFiles) return;
    std::set<std::wstring> sizes;
    for (const Found& s : list(saves + L"*"))
        for (const Found& f : list(saves + s.name + L"\\scene.xml")) sizes.insert(L"_" + std::to_wstring(f.size) + L".bin");
    if (sizes.empty()) return; // can't tell
    size_t left = files.size();
    for (const Found& f : files) {
        if (left <= kMostFiles) break;
        const size_t at = f.name.rfind(L'_');
        if (f.name == current || at == f.name.npos || sizes.count(f.name.substr(at))) continue;
        left -= DeleteFileW((dir + f.name).c_str()) != 0;
    }
}
// The game has just written this scene. dir = our own folder, with a \ at the end. -1 = couldn't write, else how many bodies.
inline int save_kept(const Kept& all, const std::wstring& dir, const std::wstring& scene, const std::wstring& saves) {
    if (all.empty()) return 0;
    std::string world;
    if (!read_file(scene, world) || world.empty()) return -1;
    const std::wstring name = file_for(world), beside = dir + L"bends.tmp";
    CreateDirectoryW(dir.c_str(), nullptr);
    if (!write_file(beside, pack(all)) || !move_file(beside, dir + name)) return -1;
    tidy(dir, saves, name);
    return int(all.size());
}
// The numbers of the vehicles in a scene.xml.
inline std::set<uint32_t> vehicles_in(const std::string& scene) {
    constexpr std::string_view tag = "<vehicle id=\"";
    std::set<uint32_t> out;
    for (size_t i = scene.find(tag); i != scene.npos; i = scene.find(tag, i + 1))
        out.insert(uint32_t(strtoul(scene.c_str() + i + tag.size(), nullptr, 10)));
    return out;
}
// A world starts. scene empty = nothing to load (a new world, or somebody else's). Vehicles that aren't in it are left out.
// -1 = the file is no good, else how many bodies.
inline int load_kept(const std::wstring& dir, const std::wstring& scene) {
    Kept all;
    std::string world, ours;
    bool good = true;
    const bool any = !scene.empty() && !list(dir + L"bends_*.bin").empty(); // or don't read all of a big scene
    if (any && read_file(scene, world) && read_file(dir + file_for(world), ours)) {
        good = unpack(ours, all);
        const std::set<uint32_t> there = vehicles_in(world);
        std::erase_if(all, [&](const auto& k) { return !there.count(k.first.vehicle); });
    }
    const std::lock_guard lock(g_bend_lock);
    g_bends.clear(), g_kept = std::move(all), ++g_world;
    return good ? int(g_kept.size()) : -1;
}
} // namespace holes
