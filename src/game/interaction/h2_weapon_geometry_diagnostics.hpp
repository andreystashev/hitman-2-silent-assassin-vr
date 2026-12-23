#pragma once
#include "shared/h2_exe_profile.hpp"
#include "game/player/native_camera_math.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

// Passive reads only. Item +68 and +64 are ZREFs resolved by the game's
// signature-checked virtual getters. A resolved anchor may be a container,
// so it is never claimed to be the actual rendered mesh unless it has one.
namespace H2WeaponGeometry {
using namespace NativeCameraMath;
enum class State : unsigned { Absent, Unresolved, Container, Mesh, Invalid };
struct Mesh {
    std::uintptr_t address = 0;
    std::uint32_t vertexOffset = 0;
    unsigned vertices = 0;
    bool boundsVerified = false;
    std::array<std::uint8_t, 0x3c> bounds{};
};
struct Anchor {
    State state = State::Absent;
    std::uint32_t reference = 0;
    std::uintptr_t object = 0, base = 0;
    std::uint32_t primitiveOffset = 0;
    float axisLengths[3]{};
    float position[3]{};
    float determinant = 0;
    unsigned chainLength = 0, meshCount = 0;
    std::array<Mesh, 8> meshes{};
};
enum class ChildrenState : unsigned { Unavailable, Complete, Truncated, Invalid };
struct Child {
    char name[48]{};
    std::uintptr_t object = 0, base = 0;
    std::uint32_t primitiveOffset = 0, vertexOffset = 0;
    unsigned vertices = 0, chainLength = 0;
    float axisLengths[3]{}, position[3]{};
    bool prefixVerified = false;
    std::array<std::uint8_t, 0x3c> prefix{};
};
struct Snapshot {
    std::uintptr_t item = 0;
    char templateName[64]{};
    Anchor main{}, visual{};
    ChildrenState childrenState = ChildrenState::Unavailable;
    unsigned childCount = 0;
    std::array<Child, 12> children{};
};
inline Vec3 Transform(const Basis& b, Vec3 p) {
    return Add(Add(Scale(b.right, p.x), Scale(b.up, p.y)), Scale(b.forward, p.z));
}
inline bool BasisFinite(const Basis& b) {
    if (!Finite(b.forward) || !Finite(b.up) || !Finite(b.right))
        return false;
    for (const auto& v : {b.right, b.up, b.forward}) {
        const float length = std::sqrt(Dot(v, v));
        if (!std::isfinite(length) || length < 1e-5f || length > 1000.f)
            return false;
    }
    return true;
}
template <class Read> bool Chain(std::uintptr_t base, Read& read, Anchor& result) {
    std::uintptr_t cursor = base;
    std::array<std::uintptr_t, 32> seen{};
    unsigned n = 0;
    Basis world{{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
    Vec3 position{};
    while (cursor) {
        if (n == seen.size())
            return false;
        for (unsigned i = 0; i < n; ++i)
            if (seen[i] == cursor)
                return false;
        seen[n++] = cursor;
        CameraPose local;
        std::uintptr_t parent = 0;
        if (!read(cursor, local) || !read(cursor + 0x50, parent) || !BasisFinite(local.basis) ||
            !Finite(local.position))
            return false;
        world = {Transform(local.basis, world.forward), Transform(local.basis, world.up),
                 Transform(local.basis, world.right)};
        position = Add(Transform(local.basis, position), local.position);
        if (!BasisFinite(world) || !Finite(position))
            return false;
        cursor = parent;
    }
    const Vec3 axes[] = {world.right, world.up, world.forward};
    for (unsigned i = 0; i < 3; ++i)
        result.axisLengths[i] = std::sqrt(Dot(axes[i], axes[i]));
    result.position[0] = position.x;
    result.position[1] = position.y;
    result.position[2] = position.z;
    result.determinant = Dot(Cross(world.up, world.forward), world.right);
    result.chainLength = n;
    return std::isfinite(result.determinant) && std::fabs(result.determinant) > 1e-8f;
}
template <class Read>
bool ReadMeshes(std::uintptr_t resources, std::uint32_t offset, Read& read, Anchor& out) {
    if (!resources || !offset || offset > std::numeric_limits<std::uintptr_t>::max() - resources)
        return false;
    std::uintptr_t cursor = resources + offset;
    std::array<std::uintptr_t, 8> seen{};
    while (cursor && out.meshCount < out.meshes.size()) {
        for (unsigned i = 0; i < out.meshCount; ++i)
            if (seen[i] == cursor)
                return false;
        seen[out.meshCount] = cursor;
        Mesh m;
        m.address = cursor;
        std::uint16_t count = 0;
        std::uint32_t next = 0, bounds = 0;
        if (!read(cursor + 8, next) || !read(cursor + 0x16, count) || !read(cursor + 0x18, bounds) ||
            !read(cursor + 0x1c, m.vertexOffset))
            return false;
        m.vertices = count;
        // Classic H2 model back-pointer validates where the 60-byte prefix is;
        // its fields are not decoded or claimed to be a bounding box here.
        if (cursor >= resources && cursor - resources >= 0x3c && cursor - resources - 0x3c == bounds) {
            if (!read(resources + bounds, m.bounds))
                return false;
            m.boundsVerified = true;
        }
        out.meshes[out.meshCount++] = m;
        if (!next)
            return true;
        if (next > std::numeric_limits<std::uintptr_t>::max() - resources)
            return false;
        cursor = resources + next;
    }
    // A longer chain is explicitly incomplete, not a complete model bound.
    return cursor == 0;
}
template <class Read, class Resolve>
Anchor CaptureAnchor(std::uint32_t reference, std::uintptr_t resources, Read& read, Resolve& resolve) {
    Anchor result;
    result.reference = reference;
    if (!reference)
        return result;
    result.object = resolve(reference);
    if (!result.object) {
        result.state = State::Unresolved;
        return result;
    }
    std::uintptr_t owner = 0;
    if (!read(result.object + 8, result.base) || !result.base || !read(result.base + 0x54, owner) ||
        owner != result.object || !Chain(result.base, read, result) ||
        !read(result.base + 0x68, result.primitiveOffset)) {
        result.state = State::Invalid;
        return result;
    }
    if (!result.primitiveOffset) {
        result.state = State::Container;
        return result;
    }
    if (!ReadMeshes(resources, result.primitiveOffset, read, result)) {
        result.state = State::Invalid;
        return result;
    }
    result.state = State::Mesh;
    return result;
}
// The confirmed H2 4410E0 child search uses object+50 for the first node,
// node+60 for the next sibling and node+54 for its entity. Read only; do not
// call the game method. Unknown overrides are never treated as containers.
template <class Read>
ChildrenState Children(std::uintptr_t image, std::uintptr_t item, std::uintptr_t resources, Read& read,
                       Snapshot& out) {
    constexpr std::array<std::uint8_t, 11> expected = {0x53, 0x55, 0x56, 0x8b, 0xd9, 0x8b,
                                                       0x03, 0x57, 0xff, 0x50, 0x24};
    std::uintptr_t table = 0, method = 0;
    std::array<std::uint8_t, 11> code{};
    if (!read(item, table) || !read(table + 0x240, method) || method != image + H2ExeProfile::Rva(0x410e0) ||
        !read(method, code) || code != expected)
        return ChildrenState::Unavailable;
    struct Pending {
        std::uintptr_t node = 0;
        unsigned depth = 0;
    };
    std::array<Pending, 64> pending{};
    std::array<std::uintptr_t, 64> seen{};
    unsigned queued = 0, visited = 0;
    std::uintptr_t first = 0;
    bool incomplete = false;
    if (!read(item + 0x50, first))
        return ChildrenState::Invalid;
    if (first)
        pending[queued++] = {first, 1};
    while (queued) {
        const auto current = pending[--queued];
        for (unsigned i = 0; i < visited; ++i)
            if (seen[i] == current.node)
                return ChildrenState::Invalid;
        if (visited == seen.size())
            return ChildrenState::Truncated;
        seen[visited++] = current.node;
        std::uintptr_t object = 0, next = 0, base = 0, objectTable = 0, nameAddress = 0, childMethod = 0,
                       firstChild = 0;
        if (!read(current.node + 0x54, object) || !read(current.node + 0x60, next) || !object ||
            !read(object + 8, base) || base != current.node || !read(object, objectTable) ||
            !read(object + 4, nameAddress))
            return ChildrenState::Invalid;
        if (next) {
            if (queued == pending.size())
                return ChildrenState::Truncated;
            pending[queued++] = {next, current.depth};
        }
        // Only a verified inherited 4410E0 method proves object+50 is a child list.
        if (!read(objectTable + 0x240, childMethod))
            return ChildrenState::Invalid;
        if (childMethod == method) {
            if (!read(object + 0x50, firstChild))
                return ChildrenState::Invalid;
            if (firstChild) {
                if (current.depth >= 4 || queued == pending.size())
                    return ChildrenState::Truncated;
                pending[queued++] = {firstChild, current.depth + 1};
            }
        } else
            incomplete = true;
        Child entry;
        entry.object = object;
        entry.base = base;
        if (nameAddress) {
            bool terminated = false;
            for (unsigned i = 0; i < sizeof(entry.name); ++i) {
                if (!read(nameAddress + i, entry.name[i]))
                    return ChildrenState::Invalid;
                if (!entry.name[i]) {
                    terminated = true;
                    break;
                }
            }
            if (!terminated)
                return ChildrenState::Invalid;
        }
        Anchor chain;
        if (!Chain(base, read, chain) || !read(base + 0x68, entry.primitiveOffset))
            return ChildrenState::Invalid;
        entry.chainLength = chain.chainLength;
        std::memcpy(entry.axisLengths, chain.axisLengths, sizeof(entry.axisLengths));
        std::memcpy(entry.position, chain.position, sizeof(entry.position));
        if (entry.primitiveOffset) {
            if (entry.primitiveOffset > std::numeric_limits<std::uintptr_t>::max() - resources)
                return ChildrenState::Invalid;
            const auto mesh = resources + entry.primitiveOffset;
            std::uint16_t count = 0;
            std::uint32_t prefix = 0;
            if (!read(mesh + 0x16, count) || !read(mesh + 0x18, prefix) ||
                !read(mesh + 0x1c, entry.vertexOffset))
                return ChildrenState::Invalid;
            entry.vertices = count;
            if (entry.primitiveOffset >= 0x3c && prefix == entry.primitiveOffset - 0x3c) {
                if (!read(resources + prefix, entry.prefix))
                    return ChildrenState::Invalid;
                entry.prefixVerified = true;
            }
        }
        std::uintptr_t checkOwner = 0, checkNext = 0, checkBase = 0;
        if (!read(current.node + 0x54, checkOwner) || checkOwner != object ||
            !read(current.node + 0x60, checkNext) || checkNext != next || !read(object + 8, checkBase) ||
            checkBase != base)
            return ChildrenState::Invalid;
        if (childMethod == method && (!read(object + 0x50, checkNext) || checkNext != firstChild))
            return ChildrenState::Invalid;
        if (entry.name[0]) {
            if (out.childCount == out.children.size())
                return ChildrenState::Truncated;
            out.children[out.childCount++] = entry;
        }
    }
    std::uintptr_t checkFirst = 0, checkTable = 0;
    if (!read(item + 0x50, checkFirst) || checkFirst != first || !read(item, checkTable) ||
        checkTable != table)
        return ChildrenState::Invalid;
    return incomplete ? ChildrenState::Truncated : ChildrenState::Complete;
}
template <class Read, class Resolve>
bool Capture(std::uintptr_t image, std::uintptr_t item, Read read, Resolve resolve, Snapshot& result) {
    if (!image || !item)
        return false;
    std::uintptr_t table = 0, getMain = 0, getVisual = 0, system = 0, db = 0, resources = 0;
    std::uint32_t mainRef = 0, visualRef = 0, typeRef = 0;
    std::array<std::uint8_t, 8> mainCode{}, visualCode{};
    const std::array<std::uint8_t, 8> mainExpected = {0x8b, 0x41, 0x68, 0x85, 0xc0, 0x75, 0x01, 0xc3};
    const std::array<std::uint8_t, 8> visualExpected = {0x8b, 0x41, 0x64, 0x85, 0xc0, 0x75, 0x01, 0xc3};
    if (!read(item, table) || !read(table + 0x2b8, getMain) ||
        getMain != image + H2ExeProfile::Rva(0x74350) || !read(table + 0x2d0, getVisual) ||
        getVisual != image + H2ExeProfile::Rva(0x74190) || !read(getMain, mainCode) ||
        mainCode != mainExpected || !read(getVisual, visualCode) || visualCode != visualExpected ||
        !read(item + 0x68, mainRef) || !read(item + 0x64, visualRef) || !read(item + 0x60, typeRef) ||
        !read(image + H2ExeProfile::Rva(0x2a8c64), system) || !system || !read(system + 0x18a0, db) || !db ||
        !read(db + 0x20, resources) || !resources)
        return false;
    Snapshot next;
    next.item = item;
    const auto type = typeRef ? resolve(typeRef) : 0;
    std::uintptr_t text = 0;
    std::array<char, 64> name{};
    if (type && read(type + 4, text) && text && read(text, name) && std::memchr(name.data(), 0, name.size()))
        std::memcpy(next.templateName, name.data(), name.size());
    next.main = CaptureAnchor(mainRef, resources, read, resolve);
    next.visual = CaptureAnchor(visualRef, resources, read, resolve);
    next.childrenState = Children(image, item, resources, read, next);
    if (next.childrenState == ChildrenState::Invalid) {
        next.childCount = 0;
        next.children = {};
    }
    std::uint32_t checkMain = 0, checkVisual = 0, checkType = 0;
    if (!read(item + 0x68, checkMain) || !read(item + 0x64, checkVisual) || !read(item + 0x60, checkType) ||
        mainRef != checkMain || visualRef != checkVisual || typeRef != checkType)
        return false;
    result = next;
    return true;
}
} // namespace H2WeaponGeometry
