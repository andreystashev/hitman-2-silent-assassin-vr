#pragma once
#include "shared/h2_exe_profile.hpp"
#include "game/h2_geometry_layout.hpp"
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
        H2GeometryLayout::TransformNode transform{};
        CameraPose local;
        std::uintptr_t parent = 0, again = 0;
        if (read(node, transform)) {
            local = transform.local;
            parent = transform.parent;
        } else if (!read(node, local) || !read(node + 0x50, parent))
            return false;
        if (!H2WeaponScaleMath::ValidBasis(local.basis) || !H2WeaponScaleMath::Bounded(local.position) ||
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
// Copy the verified native records in contiguous reads. The independent
// owner/backlink checks still protect against a replaced or foreign node.
template <class Read>
bool GroupRoot(std::uintptr_t image, std::uintptr_t item, Read& read, std::uintptr_t& root,
               std::uintptr_t& method) {
    if (!image || !item)
        return false;
    H2GeometryLayout::ObjectHeader header{};
    std::uintptr_t table = 0, owner = 0;
    if (read(item, header)) {
        table = header.table;
        root = header.base;
    } else if (!read(item, table) || !read(item + 8, root))
        return false;
    return read(table + 0x240, method) && method == image + H2ExeProfile::Rva(0x410E0) && root &&
           read(root + 0x54, owner) && owner == item;
}
struct OwnedChild {
    std::uintptr_t entity = 0, next = 0, table = 0;
    bool headerRead = false;
};
template <class Read> bool Child(std::uintptr_t node, Read& read, OwnedChild& child) {
    H2GeometryLayout::ChildLinks links{};
    if (read(node + 0x54, links)) {
        child.entity = links.owner;
        child.next = links.next;
    } else if (!read(node + 0x54, child.entity) || !read(node + 0x60, child.next))
        return false;
    if (!child.entity)
        return false;
    H2GeometryLayout::ObjectHeader header{};
    std::uintptr_t base = 0, check = 0;
    child.headerRead = read(child.entity, header);
    if (child.headerRead) {
        base = header.base;
        child.table = header.table;
    } else if (!read(child.entity + 8, base))
        return false;
    return base == node && read(node + 0x54, check) && check == child.entity;
}
template <class Read>
bool ChildGroup(OwnedChild& child, Read& read, std::uintptr_t method, std::uintptr_t& first) {
    std::uintptr_t childMethod = 0;
    if ((!child.headerRead && !read(child.entity, child.table)) || !read(child.table + 0x240, childMethod))
        return false;
    return childMethod != method || read(child.entity + 0x50, first);
}
// Exactly the H2 child-list layout of EXE+410E0; bounded even for cycles,
// missing metadata, unsupported containers or models with unnamed nodes.
template <class Read>
bool Contains(std::uintptr_t image, std::uintptr_t item, std::uintptr_t wanted, Read read) {
    if (!wanted)
        return false;
    std::uintptr_t method = 0, root = 0;
    if (!GroupRoot(image, item, read, root, method))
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
        OwnedChild link;
        if (!Child(current.node, read, link))
            return false;
        if (current.node == wanted)
            return true;
        if (link.next) {
            if (queued == queue.size())
                return false;
            queue[queued++] = {link.next, current.depth};
        }
        std::uintptr_t child = 0;
        if (!ChildGroup(link, read, method, child))
            return false;
        if (child) {
            if (current.depth >= 4 || queued == queue.size())
                return false;
            queue[queued++] = {child, current.depth + 1};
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
    std::uintptr_t method = 0, root = 0, first = 0;
    if (!GroupRoot(image, item, read, root, method) || !read(item + 0x50, first))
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
        OwnedChild link;
        std::uintptr_t child = 0;
        if (!Child(current.node, read, link) || !ChildGroup(link, read, method, child))
            return false;
        result[found++] = current.node;
        if (link.next) {
            if (queued == queue.size())
                return false;
            queue[queued++] = {link.next, current.depth};
        }
        if (child) {
            if (current.depth >= 4 || queued == queue.size())
                return false;
            queue[queued++] = {child, current.depth + 1};
        }
    }
    std::uintptr_t again = 0;
    if (!read(item + 0x50, again) || again != first || !read(item + 8, again) || again != root)
        return false;
    bases = result;
    count = found;
    return true;
}

// The primitive's back-reference and authored mesh bounds share one
// contiguous resource range. Resolve the back-reference before using bounds.
struct MeshBoundsBlock {
    Vec3 bounds[2];
    unsigned char other[0x18];
    std::uint32_t header;
};
static_assert(offsetof(MeshBoundsBlock, header) == 0x30 && sizeof(MeshBoundsBlock) == 0x34,
              "H2 mesh bounds layout");
template <class Read>
bool MeshBounds(std::uintptr_t resources, std::uint32_t mesh, Read& read, Vec3 (&bounds)[2]) {
    if (!resources || mesh < 0x3c || resources > UINTPTR_MAX - mesh || resources + mesh > UINTPTR_MAX - 0x1b)
        return false;
    MeshBoundsBlock block{};
    if (read(resources + mesh - 0x18, block)) {
        if (block.header != mesh - 0x3c)
            return false;
        bounds[0] = block.bounds[0];
        bounds[1] = block.bounds[1];
    } else {
        std::uint32_t header = 0;
        if (!read(resources + mesh + 0x18, header) || header != mesh - 0x3c ||
            !read(resources + header + 0x24, bounds))
            return false;
    }
    return Finite(bounds[0]) && Finite(bounds[1]);
}

template <class Read>
bool ModelBounds(const std::array<std::uintptr_t, 65>& bases, unsigned count, std::uintptr_t resources,
                 float units, Read read, Vec3& low, Vec3& high) {
    if (!resources || !count || count > bases.size())
        return false;
    Vec3 minimum{20.f * units, 20.f * units, 20.f * units}, maximum = Scale(minimum, -1.f);
    bool found = false;
    for (unsigned i = 0; i < count; ++i) {
        std::uint32_t mesh = 0;
        Vec3 bounds[2];
        CameraPose local;
        if (!read(bases[i] + 0x68, mesh) || !MeshBounds(resources, mesh, read, bounds) ||
            !Local(bases[i], bases[0], read, local))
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
