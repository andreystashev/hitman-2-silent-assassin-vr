#pragma once
#include "shared/h2_exe_profile.hpp"
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>

// Read-only preflight for H2's native dual-Silverballer conversion.
// No game allocations, calls, modifications or resource release occur here.
namespace H2PairEquipGuard {
enum class Decision { Other, Allow, DenyUnknown, DenyInsufficient };
struct Result {
    Decision decision = Decision::Other;
    std::uint32_t classId = 0, remaining = 0;
};
inline bool Add(std::uint32_t a, std::uint32_t b, std::uint32_t& out) {
    if (b > std::numeric_limits<std::uint32_t>::max() - a)
        return false;
    out = a + b;
    return true;
}
// 428400/5B02F0: checked entity-reference decode, including generation.
template <class Read>
std::uint32_t ResolveRef(std::uint32_t image, std::uint32_t locator, std::uint32_t ref, Read& read) {
    std::uint32_t vt = 0, base = 0, geom = 0, owner = 0, at = 0;
    if (!ref || !locator || !read(locator, vt) || vt != image + H2ExeProfile::Rva(0x23f598))
        return 0;
    if (ref & 0x40000000u) {
        std::uint32_t vector = 0, flags = 0;
        if (!read(locator + 0x14, vector) || !read(vector + 4, base) || !Add(base, ref & 0x3fffffffu, geom) ||
            !read(geom + 0x3c, flags) || (flags & 0x4000000u))
            return 0;
    } else {
        std::uint32_t bitmap = 0, mask = 0, storage = 0, generation = 0, array = 0;
        if (!read(locator + 8, bitmap) || !read(bitmap, vt) || vt != image + H2ExeProfile::Rva(0x25f244) ||
            !read(bitmap + 0x10, mask) || mask > 0x0fffffffu || (mask & (mask + 1)) ||
            !read(bitmap + 4, storage) || !storage || !Add(storage, (ref & mask) * 4, at) ||
            !read(at, generation) || (generation & ~mask) != (ref & ~mask) || !read(locator + 0xc, array) ||
            !array || !Add(array, (ref & mask) * 4, at) || !read(at, geom) || !geom)
            return 0;
    }
    if (!read(geom + 0x54, owner))
        return 0;
    return owner;
}
template <class Read> bool Name(std::uint32_t object, const char* name, Read& read) {
    std::uint32_t text = 0;
    if (!read(object + 4, text) || !text)
        return false;
    const auto length = std::strlen(name) + 1;
    if (length > 64)
        return false;
    for (std::size_t i = 0; i < length; ++i) {
        unsigned char c = 0;
        if (!read(text + static_cast<std::uint32_t>(i), c) || c != static_cast<unsigned char>(name[i]))
            return false;
    }
    return true;
}
// ZROOM::FindObject(name,0) traverses the direct child chain at object+50;
// each BaseGeom links +60 and owns its entity at +54 (441272..4412D9).
template <class Read>
bool FindChild(std::uint32_t group, const char* name, Read& read, std::uint32_t& result) {
    std::uint32_t node = 0;
    if (!read(group + 0x50, node))
        return false;
    std::array<std::uint32_t, 4096> seen{};
    unsigned visited = 0;
    while (node) {
        if (visited == seen.size())
            return false;
        for (unsigned i = 0; i < visited; ++i)
            if (seen[i] == node)
                return false;
        seen[visited++] = node;
        std::uint32_t object = 0, next = 0;
        if (!read(node + 0x54, object) || !read(node + 0x60, next))
            return false;
        if (object) {
            std::uint32_t info = 0, type = 0, flags = 0;
            if (!read(object + 0xc, info) || !info || !read(info + 0x23, type) || !read(object + 0x30, flags))
                return false;
            if ((!(type & 0x100000) || (flags & 0x802) == 0) && Name(object, name, read)) {
                result = object;
                return true;
            }
        }
        node = next;
    }
    return false;
}
// 5B1790/5AE270/5AE2F0: DB property table's fixed-size linked blocks.
// 5B0D60's checked property payload is at entry+0xC+nameLength.
template <class Read>
bool WeaponsGroupRef(std::uint32_t image, std::uint32_t db, Read& read, std::uint32_t& reference) {
    std::uint32_t table = 0, list = 0, vt = 0, head = 0, tail = 0, capacity = 0, stride = 0;
    if (!Add(db, 0x1c4b, table) || !read(table, vt) || vt != image + H2ExeProfile::Rva(0x23b2c0) ||
        !Add(table, 0x4008, list) || !read(list, vt) || vt != image + H2ExeProfile::Rva(0x23b438) ||
        !read(list + 4, head) || !read(list + 8, tail) || !read(list + 0x10, capacity) || capacity == 0 ||
        capacity > 4096 || !read(list + 0x18, stride) || stride != 1)
        return false;
    std::array<std::uint32_t, 1024> seen{};
    unsigned blocks = 0;
    for (auto node = head; node;) {
        if (blocks == seen.size())
            return false;
        for (unsigned i = 0; i < blocks; ++i)
            if (seen[i] == node)
                return false;
        seen[blocks++] = node;
        std::uint32_t next = 0, count = capacity;
        if (!read(node + 4, next))
            return false;
        if (node == tail && (!read(node + 8, count) || count > capacity))
            return false;
        for (unsigned i = 0; i < count; ++i) {
            std::uint32_t slot = 0, entry = 0;
            if (!Add(node, 0x10 + i * 4, slot) || !read(slot, entry) || !entry)
                return false;
            std::uint32_t length = 0;
            if (!read(entry, length) || length != sizeof("WeaponsGroup"))
                continue;
            std::array<char, sizeof("WeaponsGroup")> key{};
            std::uint32_t keyAt = 0;
            if (!Add(entry, 0xc, keyAt) || !read(keyAt, key))
                return false;
            if (std::memcmp(key.data(), "WeaponsGroup", key.size()))
                continue;
            std::uint32_t definition = 0, size = 0, payload = 0;
            unsigned char flags = 0;
            if (!read(entry + 4, definition) || !definition || !read(definition + 0x10, flags) ||
                !(flags & 4) || !read(entry + 8, size) || size != 4 || !Add(keyAt, length, payload) ||
                !read(payload, reference) || !reference)
                return false;
            return true;
        }
        if (node == tail)
            return false;
        node = next;
    }
    return false;
}
template <class Read>
bool Pool(std::uint32_t image, std::uint32_t db, std::uint32_t classId, Read& read,
          std::uint32_t& remaining) {
    std::uint32_t locator = 0, table = 0, vt = 0, fn = 0, groupCount = 0, groups = 0, classes = 0, root = 0,
                  mode = 0;
    if (!read(db + 0x5d23, mode) || mode || !read(db + 0xad8, root) || !root || !read(root, vt) ||
        vt != image + H2ExeProfile::Rva(0x245888) || !read(vt + 0x27c, fn) ||
        fn != image + H2ExeProfile::Rva(0x40480) || !read(db + 4, locator) || !locator ||
        !read(locator, vt) || vt != image + H2ExeProfile::Rva(0x23f598) || !read(vt + 0x1c, fn) ||
        fn != image + H2ExeProfile::Rva(0x28e00) || !read(locator + 0x48, groupCount) || !groupCount ||
        groupCount > 255 || !read(locator + 0x40, groups) || !groups || !read(locator + 0x44, classes) ||
        !classes)
        return false;
    for (std::uint32_t i = 0; i < groupCount; ++i) {
        std::uint32_t at = 0, tag = 0, start = 0, count = 0;
        if (!Add(groups, i * 12, at) || !read(at, tag) || !read(at + 4, start) || !read(at + 8, count))
            return false;
        if (tag != 0x4954454du)
            continue;
        if (start > 1000000 || count > 1000000 || start + count < start || start + count > 1000000)
            return false;
        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint32_t id = 0, entry = 0;
            if (!Add(classes, (start + n) * 8, entry) || !read(entry, id) || !read(entry + 4, table))
                return false;
            if (id == classId) {
                remaining = table;
                return true;
            }
        }
        return false;
    }
    return false;
}
template <class Read, class Resolve>
Result Check(std::uint32_t image, std::uint32_t player, std::uint32_t reference, Read read, Resolve resolve) {
    Result result;
    std::uint32_t vt = 0, system = 0, db = 0, item = 0, typeRef = 0, type = 0;
    if (!image || !player || !reference || !read(player, vt) || vt != image + H2ExeProfile::Rva(0x258b60) ||
        !read(image + H2ExeProfile::Rva(0x2a8c64), system) || !system || !read(system + 0x98, db) || !db ||
        (item = resolve(reference)) == 0 || !read(item + 0x60, typeRef) || !typeRef ||
        (type = resolve(typeRef)) == 0)
        return result;
    const bool quiet = Name(type, "GunHardballerSilenced_PICKUP", read),
               regular = Name(type, "GunHardballer_PICKUP", read);
    if (!quiet && !regular)
        return result;
    result.decision = Decision::DenyUnknown;
    std::uint32_t groupRef = 0, group = 0, normal = 0, groupVtable = 0, find = 0, normalVtable = 0,
                  create = 0, classMethod = 0;
    if (!WeaponsGroupRef(image, db, read, groupRef) || (group = resolve(groupRef)) == 0 ||
        !read(group, groupVtable) || !read(groupVtable + 0x240, find) ||
        find != image + H2ExeProfile::Rva(0x410e0) ||
        !FindChild(group, quiet ? "GunHardballerSilenced" : "GunHardballer", read, normal) || !normal ||
        !read(normal, normalVtable) || !read(normalVtable + 0x2a8, create) ||
        create != image + H2ExeProfile::Rva(0x72cf0) || !read(normalVtable + 0x2ac, classMethod))
        return result;
    std::uint32_t registered = 0;
    if (classMethod == image + H2ExeProfile::Rva(0x74e80)) {
        if (!read(image + H2ExeProfile::Rva(0x2abb3c) + 0x23, registered) || registered != 0x1007d2)
            return result;
        result.classId = registered;
    } else if (classMethod == image + H2ExeProfile::Rva(0x103e30)) {
        if (!read(image + H2ExeProfile::Rva(0x2afaac) + 0x23, registered) || registered != 0x10042a)
            return result;
        result.classId = registered;
    } else
        return result;
    if (!Pool(image, db, result.classId, read, result.remaining))
        return result;
    result.decision = result.remaining < 2 ? Decision::DenyInsufficient : Decision::Allow;
    return result;
}
} // namespace H2PairEquipGuard
