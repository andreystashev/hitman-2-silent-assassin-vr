#pragma once
#include "shared/h2_exe_profile.hpp"
#include "h2_weapon_scale_math.hpp"
#include <array>
#include <cstdint>
namespace H2WeaponScaleOwner {
using namespace NativeCameraMath;
struct FrameKey {
    std::uintptr_t scene = 0;
    std::uint64_t pair = 0;
    std::uint32_t quantum = 0;
    unsigned eye = 0;
    bool camera = false;
};
inline bool SameFrame(const FrameKey& a, const FrameKey& b) {
    return a.scene == b.scene && a.camera == b.camera &&
           (a.camera ? (a.pair == b.pair && a.eye == b.eye) : (a.quantum == b.quantum));
}
// Transform a geometry node into item-base coordinates; the item root's
// transform itself is deliberately excluded. The parent chain must terminate
// at that exact root, never at a similarly named shared resource.
template <class Read> bool Local(std::uintptr_t node, std::uintptr_t root, Read read, CameraPose& out) {
    if (!node || !root)
        return false;
    CameraPose result;
    result.basis = {{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
    std::array<std::uintptr_t, 32> seen{};
    unsigned n = 0;
    while (node != root) {
        if (!node || n == seen.size())
            return false;
        for (unsigned i = 0; i < n; ++i)
            if (seen[i] == node)
                return false;
        seen[n++] = node;
        CameraPose local;
        std::uintptr_t parent = 0, again = 0;
        if (!read(node, local) || !H2WeaponScaleMath::ValidBasis(local.basis) ||
            !H2WeaponScaleMath::Bounded(local.position) || !read(node + 0x50, parent) ||
            !read(node + 0x50, again) || parent != again)
            return false;
        result.position = Add(H2WeaponScaleMath::Transform(local.basis, result.position), local.position);
        result.basis = {H2WeaponScaleMath::Transform(local.basis, result.basis.forward),
                        H2WeaponScaleMath::Transform(local.basis, result.basis.up),
                        H2WeaponScaleMath::Transform(local.basis, result.basis.right)};
        node = parent;
    }
    if (!H2WeaponScaleMath::ValidBasis(result.basis) || !H2WeaponScaleMath::Bounded(result.position))
        return false;
    out = result;
    return true;
}
// EXE+738E0 builds the held-item root from the marker's native local
// orientation and position directly; it does not traverse the marker parent.
inline bool NativeMarker(const CameraPose& raw, Vec3& marker) {
    if (!ValidatePose(raw, .05f) || !H2WeaponScaleMath::Bounded(raw.position))
        return false;
    marker = raw.position;
    return true;
}
// Exactly the H2 child-list layout of EXE+410E0; bounded even for cycles,
// missing metadata, unsupported containers or models with unnamed nodes.
template <class Read>
bool Contains(std::uintptr_t image, std::uintptr_t item, std::uintptr_t wanted, Read read) {
    if (!image || !item || !wanted)
        return false;
    std::uintptr_t table = 0, method = 0, root = 0, owner = 0;
    if (!read(item, table) || !read(table + 0x240, method) || method != image + H2ExeProfile::Rva(0x410E0) ||
        !read(item + 8, root) || !root || !read(root + 0x54, owner) || owner != item)
        return false;
    if (root == wanted)
        return true;
    struct Entry {
        std::uintptr_t node;
        unsigned depth;
    };
    std::array<Entry, 64> queue{};
    std::array<std::uintptr_t, 64> seen{};
    std::uintptr_t first = 0;
    if (!read(item + 0x50, first))
        return false;
    unsigned queued = 0, visited = 0;
    if (first)
        queue[queued++] = {first, 1};
    while (queued) {
        const auto current = queue[--queued];
        for (unsigned i = 0; i < visited; ++i)
            if (seen[i] == current.node)
                return false;
        if (visited == seen.size())
            return false;
        seen[visited++] = current.node;
        std::uintptr_t entity = 0, next = 0, base = 0, check = 0, entityTable = 0, childMethod = 0, child = 0;
        if (!read(current.node + 0x54, entity) || !entity || !read(current.node + 0x60, next) ||
            !read(entity + 8, base) || base != current.node || !read(current.node + 0x54, check) ||
            check != entity)
            return false;
        if (current.node == wanted)
            return true;
        if (next) {
            if (queued == queue.size())
                return false;
            queue[queued++] = {next, current.depth};
        }
        if (!read(entity, entityTable) || !read(entityTable + 0x240, childMethod))
            return false;
        if (childMethod == method) {
            if (!read(entity + 0x50, child))
                return false;
            if (child) {
                if (current.depth >= 4 || queued == queue.size())
                    return false;
                queue[queued++] = {child, current.depth + 1};
            }
        }
    }
    return false;
}
// Build the exact live ownership set once per render frame. Partial, cyclic
// and overlarge graphs fail closed and cannot leave a usable candidate set.
template <class Read>
bool Enumerate(std::uintptr_t image, std::uintptr_t item, Read read, std::array<std::uintptr_t, 65>& bases,
               unsigned& count) {
    count = 0;
    std::uintptr_t table = 0, method = 0, root = 0, owner = 0, first = 0;
    if (!image || !item || !read(item, table) || !read(table + 0x240, method) ||
        method != image + H2ExeProfile::Rva(0x410E0) || !read(item + 8, root) || !root ||
        !read(root + 0x54, owner) || owner != item || !read(item + 0x50, first))
        return false;
    std::array<std::uintptr_t, 65> result{};
    result[0] = root;
    unsigned found = 1;
    struct Entry {
        std::uintptr_t node;
        unsigned depth;
    };
    std::array<Entry, 64> queue{};
    std::array<std::uintptr_t, 64> seen{};
    unsigned queued = 0, visited = 0;
    if (first)
        queue[queued++] = {first, 1};
    while (queued) {
        const auto current = queue[--queued];
        for (unsigned i = 0; i < visited; ++i)
            if (seen[i] == current.node)
                return false;
        if (visited == seen.size() || found == result.size())
            return false;
        seen[visited++] = current.node;
        std::uintptr_t entity = 0, next = 0, base = 0, check = 0, entityTable = 0, childMethod = 0, child = 0;
        if (!read(current.node + 0x54, entity) || !entity || !read(current.node + 0x60, next) ||
            !read(entity + 8, base) || base != current.node || !read(current.node + 0x54, check) ||
            check != entity || !read(entity, entityTable) || !read(entityTable + 0x240, childMethod))
            return false;
        result[found++] = current.node;
        if (next) {
            if (queued == queue.size())
                return false;
            queue[queued++] = {next, current.depth};
        }
        if (childMethod == method) {
            if (!read(entity + 0x50, child))
                return false;
            if (child) {
                if (current.depth >= 4 || queued == queue.size())
                    return false;
                queue[queued++] = {child, current.depth + 1};
            }
        }
    }
    std::uintptr_t again = 0;
    if (!read(item + 0x50, again) || again != first || !read(item + 8, again) || again != root)
        return false;
    bases = result;
    count = found;
    return true;
}

template <class Read>
bool ModelBounds(const std::array<std::uintptr_t, 65>& bases, unsigned count, std::uintptr_t resources,
                 float units, Read read, Vec3& low, Vec3& high) {
    if (!resources || !count || count > bases.size())
        return false;
    Vec3 minimum{20.f * units, 20.f * units, 20.f * units}, maximum = Scale(minimum, -1.f);
    bool found = false;
    for (unsigned i = 0; i < count; ++i) {
        std::uint32_t mesh = 0, header = 0;
        Vec3 bounds[2];
        CameraPose local;
        if (!read(bases[i] + 0x68, mesh) || mesh < 0x3c || !read(resources + mesh + 0x18, header) ||
            header != mesh - 0x3c || !read(resources + header + 0x24, bounds) || !Finite(bounds[0]) ||
            !Finite(bounds[1]) || !Local(bases[i], bases[0], read, local))
            continue;
        const auto span = Subtract(bounds[0], bounds[1]);
        if (span.x < 0 || span.y < 0 || span.z < 0 || Dot(span, span) > 3.24f * units * units ||
            Dot(local.position, local.position) > 3.24f * units * units)
            continue;
        for (unsigned corner = 0; corner < 8; ++corner) {
            const Vec3 point{bounds[corner & 1].x, bounds[(corner >> 1) & 1].y, bounds[(corner >> 2) & 1].z};
            const auto p = Add(local.position, H2WeaponScaleMath::Transform(local.basis, point));
            minimum = {std::min(minimum.x, p.x), std::min(minimum.y, p.y), std::min(minimum.z, p.z)};
            maximum = {std::max(maximum.x, p.x), std::max(maximum.y, p.y), std::max(maximum.z, p.z)};
        }
        found = true;
    }
    if (!found)
        return false;
    low = minimum;
    high = maximum;
    return true;
}
} // namespace H2WeaponScaleOwner
