#include "game/interaction/h2_weapon_scale_ownership.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <type_traits>
using namespace NativeCameraMath;
namespace {
unsigned checks = 0;
void Check(bool okay, const char* why) {
    ++checks;
    if (!okay) {
        std::fprintf(stderr, "FAIL: %s\n", why);
        std::exit(1);
    }
}
struct Memory {
    std::map<std::uintptr_t, unsigned char> data;
    template <class T> void Put(std::uintptr_t address, const T& value) {
        const auto* bytes = reinterpret_cast<const unsigned char*>(&value);
        for (std::size_t i = 0; i < sizeof value; ++i)
            data[address + i] = bytes[i];
    }
    template <class T> bool Read(std::uintptr_t address, T& value) const {
        T result{};
        auto* bytes = reinterpret_cast<unsigned char*>(&result);
        for (std::size_t i = 0; i < sizeof value; ++i) {
            const auto found = data.find(address + i);
            if (found == data.end())
                return false;
            bytes[i] = found->second;
        }
        std::memcpy(&value, &result, sizeof value);
        return true;
    }
};
struct CountingReader {
    const Memory* memory;
    unsigned* calls;
    bool rejectBlocks;
    template <class T> bool operator()(std::uintptr_t p, T& value) const {
        ++*calls;
        if constexpr (std::is_same_v<T, H2GeometryLayout::TransformNode> ||
                      std::is_same_v<T, H2GeometryLayout::ChildLinks> ||
                      std::is_same_v<T, H2GeometryLayout::ObjectHeader> ||
                      std::is_same_v<T, H2WeaponScaleOwner::MeshBoundsBlock>) {
            if (rejectBlocks) {
                std::memset(&value, 0, sizeof value);
                return false;
            }
        }
        return memory->Read(p, value);
    }
};
bool Near(float a, float b) {
    return std::fabs(a - b) < .001f;
}
} // namespace
int main() {
    constexpr std::uintptr_t image = 0x400000, item = 0x10000, root = 0x20000, marker = 0x30000,
                             child = 0x40000, other = 0x50000;
    constexpr std::uintptr_t itemTable = 0x60000, childEntity = 0x70000, childTable = 0x80000;
    Memory m;
    auto read = [&](auto p, auto& v) { return m.Read(p, v); };
    const auto ptr = [&](std::uintptr_t at, std::uintptr_t value) { m.Put(at, value); };
    CameraPose identity;
    identity.basis = {{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
    CameraPose markerLocal = identity;
    markerLocal.position = {1, 2, 3};
    CameraPose childLocal = identity;
    childLocal.position = {4, 0, 0};
    ptr(item, itemTable);
    ptr(itemTable + 0x240, image + 0x410E0);
    ptr(item + 8, root);
    ptr(root + 0x54, item);
    ptr(item + 0x50, child);
    ptr(child + 0x54, childEntity);
    ptr(child + 0x60, 0);
    ptr(childEntity + 8, child);
    ptr(childEntity, childTable);
    ptr(childTable + 0x240, image + 0x410E0);
    ptr(childEntity + 0x50, 0);
    m.Put(marker, markerLocal);
    ptr(marker + 0x50, root);
    m.Put(child, childLocal);
    ptr(child + 0x50, root);
    CameraPose c, mark;
    Check(H2WeaponScaleOwner::Local(marker, root, read, mark) && Near(mark.position.x, 1) &&
              Near(mark.position.z, 3),
          "marker chain reaches exact item root");
    Vec3 rawMarker;
    Check(H2WeaponScaleOwner::NativeMarker(markerLocal, rawMarker) && Near(rawMarker.x, 1) &&
              Near(rawMarker.z, 3),
          "native marker uses raw local geometry, not its parent chain");
    CameraPose invalidMarker = markerLocal;
    invalidMarker.basis.right = {0, 0, 0};
    Check(!H2WeaponScaleOwner::NativeMarker(invalidMarker, rawMarker),
          "invalid native marker basis is rejected");
    Check(H2WeaponScaleOwner::Local(child, root, read, c) && Near(c.position.x, 4) &&
              Near(c.basis.forward.z, 1) && Near(c.basis.right.x, 1),
          "child chain starts from identity F/U/R basis");
    std::array<std::uintptr_t, 65> owned{};
    unsigned count = 0;
    Check(H2WeaponScaleOwner::Enumerate(image, item, read, owned, count) && count == 2 && owned[0] == root &&
              owned[1] == child,
          "bounded candidate set includes exact item and unnamed child");
    const H2WeaponScaleOwner::FrameKey frame{7, 15, 0, 0, true};
    Check(H2WeaponScaleOwner::SameFrame(frame, {7, 15, 3, 0, true}) &&
              !H2WeaponScaleOwner::SameFrame(frame, {7, 15, 0, 1, true}) &&
              !H2WeaponScaleOwner::SameFrame(frame, {7, 16, 0, 0, true}) &&
              !H2WeaponScaleOwner::SameFrame(frame, {8, 15, 0, 0, true}),
          "candidate set expires on next eye, frame or scene, not on timing within one camera frame");
    Check(H2WeaponScaleOwner::SameFrame({7, 0, 10, 0, false}, {7, 0, 10, 1, false}) &&
              !H2WeaponScaleOwner::SameFrame({7, 0, 10, 0, false}, {7, 0, 11, 0, false}),
          "optic fallback refreshes once per bounded time quantum");
    Check(H2WeaponScaleOwner::Contains(image, item, child, read),
          "unnamed held geometry is recognised by object identity");
    Check(H2WeaponScaleOwner::Contains(image, item, root, read), "item root geometry is recognised");
    Check(!H2WeaponScaleOwner::Contains(image, item, other, read),
          "another object and shared template do not qualify");
    ptr(childEntity + 8, other);
    Check(!H2WeaponScaleOwner::Contains(image, item, child, read), "forged child base is rejected");
    ptr(childEntity + 8, child);
    ptr(root + 0x54, other);
    Check(!H2WeaponScaleOwner::Contains(image, item, child, read), "foreign root owner is rejected");
    ptr(root + 0x54, item);
    ptr(marker + 0x50, other);
    Check(!H2WeaponScaleOwner::Local(marker, root, read, mark), "marker outside item root is rejected");
    ptr(marker + 0x50, marker);
    Check(!H2WeaponScaleOwner::Local(marker, root, read, mark), "cyclic geometry is bounded");
    ptr(marker + 0x50, root);
    ptr(child + 0x60, child);
    Check(!H2WeaponScaleOwner::Contains(image, item, other, read), "cyclic child graph is bounded");
    Check(!H2WeaponScaleOwner::Enumerate(image, item, read, owned, count) && count == 0,
          "cyclic enumeration publishes no stale candidates");
    ptr(child + 0x60, 0);
    CameraPose draw = identity, scaled;
    draw.position = {20, 30, 40};
    Check(H2WeaponScaleMath::ScaleDraw(draw, c, markerLocal.position, 1.5f, scaled),
          "validated child has a scaled render copy");
    Vec3 pivot;
    Check(H2WeaponScaleMath::Inverse(c.basis, Subtract(markerLocal.position, c.position), pivot),
          "child marker inverse is valid");
    const auto before = Add(draw.position, H2WeaponScaleMath::Transform(draw.basis, pivot));
    const auto after = Add(scaled.position, H2WeaponScaleMath::Transform(scaled.basis, pivot));
    Check(Near(before.x, after.x) && Near(before.y, after.y) && Near(before.z, after.z),
          "scaled child keeps common item marker fixed");
    // Contiguous headers from real geometry should preserve the exact
    // candidate order and model bounds even after a short read.
    m.Put(item, H2GeometryLayout::ObjectHeader{static_cast<std::uint32_t>(itemTable), 0,
                                               static_cast<std::uint32_t>(root), 0});
    m.Put(childEntity, H2GeometryLayout::ObjectHeader{static_cast<std::uint32_t>(childTable), 0,
                                                      static_cast<std::uint32_t>(child), 0});
    m.Put(child + 0x54, H2GeometryLayout::ChildLinks{static_cast<std::uint32_t>(childEntity), {0, 0}, 0});
    m.Put(child, H2GeometryLayout::TransformNode{childLocal, {}, static_cast<std::uint32_t>(root)});
    constexpr std::uintptr_t resources = 0x90000;
    constexpr std::uint32_t rootMesh = 0x100, childMesh = 0x200;
    m.Put(root + 0x68, rootMesh);
    m.Put(child + 0x68, childMesh);
    m.Put(resources + rootMesh - 0x18,
          H2WeaponScaleOwner::MeshBoundsBlock{{{2, 2, 2}, {-2, -2, -2}}, {}, rootMesh - 0x3c});
    m.Put(resources + childMesh - 0x18,
          H2WeaponScaleOwner::MeshBoundsBlock{{{3, 2, 1}, {-3, -2, -1}}, {}, childMesh - 0x3c});
    unsigned calls = 0, scalarCalls = 0;
    CountingReader batch{&m, &calls, false}, scalar{&m, &scalarCalls, true};
    std::array<std::uintptr_t, 65> fallback{};
    unsigned fallbackCount = 0;
    Check(H2WeaponScaleOwner::Enumerate(image, item, batch, owned, count) &&
              H2WeaponScaleOwner::Enumerate(image, item, scalar, fallback, fallbackCount) && count == 2 &&
              owned == fallback && count == fallbackCount && calls < scalarCalls,
          "complete group reads reduce transfers and preserve the exact ordered ownership set");
    calls = scalarCalls = 0;
    Check(H2WeaponScaleOwner::Contains(image, item, child, batch) &&
              H2WeaponScaleOwner::Contains(image, item, child, scalar) && calls < scalarCalls,
          "both readers check the live child backlink");
    Vec3 low, high, scalarLow, scalarHigh;
    calls = scalarCalls = 0;
    Check(
        H2WeaponScaleOwner::ModelBounds(owned, count, resources, 100.f, batch, low, high) &&
            H2WeaponScaleOwner::ModelBounds(owned, count, resources, 100.f, scalar, scalarLow, scalarHigh) &&
            Near(low.x, -2) && Near(high.x, 7) && !std::memcmp(&low, &scalarLow, sizeof low) &&
            !std::memcmp(&high, &scalarHigh, sizeof high) && calls < scalarCalls,
        "contiguous mesh and transform reads preserve the original eight-corner bounds");
    m.Put(resources + childMesh + 0x18, std::uint32_t(0));
    Check(H2WeaponScaleOwner::ModelBounds(owned, count, resources, 100.f, batch, low, high) &&
              Near(high.x, 2),
          "incorrect native mesh back-reference excludes the foreign bounds");
    m.Put(resources + childMesh + 0x18, childMesh - 0x3c);
    ptr(childEntity + 8, other);
    Check(!H2WeaponScaleOwner::Enumerate(image, item, batch, owned, count) && count == 0 &&
              !H2WeaponScaleOwner::Contains(image, item, child, batch),
          "bulk reads reject a foreign live geometry backlink");
    ptr(childEntity + 8, child);
    ptr(child + 0x60, child);
    Check(!H2WeaponScaleOwner::Enumerate(image, item, batch, owned, count) && count == 0,
          "bulk graph traversal still rejects cycles without publishing the previous set");
    std::printf("H2 weapon scale ownership: %u checks passed.\n", checks);
}
