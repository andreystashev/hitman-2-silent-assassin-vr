#pragma once
#include "shared/h2_exe_profile.hpp"
#include "native_camera_math.hpp"
#include <array>
#include <cstdint>
#include <cstring>

// GOG H2: audited against 613880/618C80/618CC0 and the live player.
// Resource offsets and cache records differ from Contracts.
namespace H2Skeleton {
constexpr unsigned MaximumBones = 96;
struct Definition {
    std::uint32_t prefix[3], parent, data[3];
    char name[20];
};
static_assert(sizeof(Definition) == 48, "H2 definition stride");
inline bool Named(const Definition& d, const char* name) {
    const auto n = std::strlen(name) + 1;
    return n <= sizeof(d.name) && !std::memcmp(d.name, name, n);
}
struct Metadata {
    std::uintptr_t base = 0, resources = 0, primitive = 0, definitions = 0, lookup = 0, standing = 0;
    unsigned count = 0;
    std::array<Definition, MaximumBones> definition{};
    unsigned Find(const char* name) const {
        for (unsigned i = 0; i < count; ++i)
            if (Named(definition[i], name))
                return i;
        return MaximumBones;
    }
};
// Readers may provide an exact-length bulk read. Other callers keep the
// original per-definition behavior, including when a bulk read fails.
template <class Read>
auto ReadDefinitions(Read& read, std::uintptr_t at, Definition* definitions, unsigned count, int)
    -> decltype(read.ReadDefinitions(at, definitions, count), bool()) {
    return read.ReadDefinitions(at, definitions, count);
}
template <class Read> bool ReadDefinitions(Read&, std::uintptr_t, Definition*, unsigned, long) {
    return false;
}
template <class Read> bool LoadGeometry(std::uintptr_t image, std::uintptr_t base, Read read, Metadata& out) {
    Metadata m;
    std::uintptr_t system = 0, render = 0;
    std::uint32_t handle = 0, offset = 0;
    m.base = base;
    if (!base || !read(image + H2ExeProfile::Rva(0x2A8C64), system) || !system ||
        !read(system + 0x18A0, render) || !render || !read(render + 0x20, m.resources) || !m.resources ||
        !read(m.base + 0x68, handle) || !handle)
        return false;
    m.primitive = m.resources + handle;
    if (m.primitive < m.resources || !read(m.primitive + 0x84, m.count) || m.count < 2 ||
        m.count > MaximumBones || !read(m.primitive + 0x98, offset) || !offset)
        return false;
    m.definitions = m.resources + offset;
    const auto bytes = static_cast<std::uintptr_t>(m.count) * sizeof(Definition);
    if (m.definitions < m.resources || m.definitions > UINTPTR_MAX - (bytes - 1))
        return false;
    if (!ReadDefinitions(read, m.definitions, m.definition.data(), m.count, 0))
        for (unsigned i = 0; i < m.count; ++i)
            if (!read(m.definitions + i * 48, m.definition[i]))
                return false;
    for (unsigned i = 1; i < m.count; ++i)
        if (m.definition[i].parent >= i)
            return false;
    if (!read(m.primitive + 0x9C, offset) || !offset)
        return false;
    m.lookup = m.resources + offset;
    if (!read(m.primitive + 0x90, offset) || !offset)
        return false;
    m.standing = m.resources + offset;
    out = m;
    return true;
}
template <class Read> bool Load(std::uintptr_t image, std::uintptr_t player, Read read, Metadata& out) {
    std::uint32_t table = 0;
    std::uintptr_t base = 0;
    return read(player, table) && table == image + H2ExeProfile::Rva(0x258B60) && read(player + 8, base) &&
           LoadGeometry(image, base, read, out);
}
template <class Read> bool Animated(std::uintptr_t image, const Metadata& m, Read read, std::uintptr_t& out) {
    std::uintptr_t system = 0, main = 0, manager = 0, owner = 0, bones = 0;
    std::uint16_t handle = 0;
    if (!read(image + H2ExeProfile::Rva(0x2A8C64), system) || !system || !read(system + 0x170C, main) ||
        !main || !read(main + 0xB1, manager) || !manager || !read(m.base + 0x5A, handle) || !handle)
        return false;
    const auto cache = manager + 0x1FF8 + (handle & 0x7FFFu) * 0x3C;
    if (!read(cache, owner) || owner != m.base || !read(cache + 0x18, bones) || !bones)
        return false;
    out = bones;
    return true;
}
} // namespace H2Skeleton
