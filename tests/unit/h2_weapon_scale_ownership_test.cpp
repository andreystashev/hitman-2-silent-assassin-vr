#include "game/interaction/h2_weapon_scale_ownership.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <vector>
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
    std::map<std::uintptr_t, std::vector<unsigned char>> data;
    template <class T> void Put(std::uintptr_t address, const T& value) {
        std::vector<unsigned char> b(sizeof value);
        std::memcpy(b.data(), &value, sizeof value);
        data[address] = b;
    }
    template <class T> bool Read(std::uintptr_t address, T& value) const {
        const auto it = data.find(address);
        if (it == data.end() || it->second.size() != sizeof value)
            return false;
        std::memcpy(&value, it->second.data(), sizeof value);
        return true;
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
    std::printf("H2 weapon scale ownership: %u checks passed.\n", checks);
}
