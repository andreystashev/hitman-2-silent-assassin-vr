#pragma once
#include "player/native_camera_math.hpp"
#include <cstddef>
#include <cstdint>

namespace H2GeometryLayout {
// ZBaseGeom: local pose and parent used by GetRootTM.
struct TransformNode {
    NativeCameraMath::CameraPose local;
    unsigned char other[0x20];
    std::uint32_t parent;
};
static_assert(offsetof(TransformNode, parent) == 0x50 && sizeof(TransformNode) == 0x54,
              "H2 BaseGeom transform layout");
// ZBaseGeom +0x54 through +0x60, used by the native group iterator.
struct ChildLinks {
    std::uint32_t owner, other[2], next;
};
static_assert(offsetof(ChildLinks, next) == 0x0c && sizeof(ChildLinks) == 0x10, "H2 group link layout");
// ZGEOM supplies its virtual table and its BaseGeom in the same header.
struct ObjectHeader {
    std::uint32_t table, name, base, info;
};
static_assert(offsetof(ObjectHeader, base) == 8 && sizeof(ObjectHeader) == 0x10, "H2 geometry object layout");
} // namespace H2GeometryLayout
