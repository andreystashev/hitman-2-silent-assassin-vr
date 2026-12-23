#include "game/interaction/h2_weapon_geometry_diagnostics.hpp"
#include <cassert>
#include <map>
#include <cstring>
struct Memory {
    std::map<std::uintptr_t, unsigned char> bytes;
    template <class T> void Put(std::uintptr_t addr, const T& value) {
        const auto* p = reinterpret_cast<const unsigned char*>(&value);
        for (std::size_t i = 0; i < sizeof value; ++i)
            bytes[addr + i] = p[i];
    }
    template <class T> bool operator()(std::uintptr_t addr, T& value) const {
        auto* p = reinterpret_cast<unsigned char*>(&value);
        for (std::size_t i = 0; i < sizeof value; ++i) {
            auto at = bytes.find(addr + i);
            if (at == bytes.end())
                return false;
            p[i] = at->second;
        }
        return true;
    }
};
int main() {
    using namespace H2WeaponGeometry;
    const std::uintptr_t image = 0x10000000, item = 0x20000000, table = 0x21000000, system = 0x22000000,
                         db = 0x23000000, resources = 0x24000000;
    const std::uintptr_t mainObject = 0x25000000, visualObject = 0x26000000, mainBase = 0x27000000,
                         visualBase = 0x28000000, parent = 0x29000000, type = 0x2a000000, name = 0x2b000000;
    Memory memory;
    auto ptr = [&](std::uintptr_t at, std::uintptr_t value) { memory.Put(at, value); };
    ptr(item, table);
    ptr(table + 0x2b8, image + 0x74350);
    ptr(table + 0x2d0, image + 0x74190);
    const std::array<std::uint8_t, 8> mainCode = {0x8b, 0x41, 0x68, 0x85, 0xc0, 0x75, 0x01, 0xc3},
                                      visualCode = {0x8b, 0x41, 0x64, 0x85, 0xc0, 0x75, 0x01, 0xc3};
    memory.Put(image + 0x74350, mainCode);
    memory.Put(image + 0x74190, visualCode);
    memory.Put(item + 0x68, std::uint32_t(1));
    memory.Put(item + 0x64, std::uint32_t(2));
    memory.Put(item + 0x60, std::uint32_t(3));
    ptr(image + 0x2a8c64, system);
    ptr(system + 0x18a0, db);
    ptr(db + 0x20, resources);
    ptr(type + 4, name);
    std::array<char, 64> text{};
    std::memcpy(text.data(), "GunHardballerSilenced", 22);
    memory.Put(name, text);
    ptr(mainObject + 8, mainBase);
    ptr(mainBase + 0x54, mainObject);
    ptr(visualObject + 8, visualBase);
    ptr(visualBase + 0x54, visualObject);
    CameraPose identity;
    identity.basis = {{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
    memory.Put(mainBase, identity);
    ptr(mainBase + 0x50, 0);
    memory.Put(mainBase + 0x68, std::uint32_t(0));
    memory.Put(visualBase, identity);
    ptr(visualBase + 0x50, parent);
    memory.Put(visualBase + 0x68, std::uint32_t(0x100));
    CameraPose scaled = identity;
    scaled.basis.right = {2, 0, 0};
    scaled.basis.up = {0, .5f, 0};
    scaled.basis.forward = {0, 0, 1.25f};
    scaled.position = {3, 4, 5};
    memory.Put(parent, scaled);
    ptr(parent + 0x50, 0);
    const auto mesh = resources + 0x100;
    memory.Put(mesh + 8, std::uint32_t(0));
    memory.Put(mesh + 0x16, std::uint16_t(10));
    memory.Put(mesh + 0x18, std::uint32_t(0xc4));
    memory.Put(mesh + 0x1c, std::uint32_t(0x200));
    std::array<std::uint8_t, 0x3c> prefix{};
    prefix[0] = 42;
    memory.Put(resources + 0xc4, prefix);
    auto read = [&](auto addr, auto& v) { return memory(addr, v); };
    auto resolve = [&](std::uint32_t ref) -> std::uintptr_t {
        return ref == 1 ? mainObject : ref == 2 ? visualObject : ref == 3 ? type : 0;
    };
    Snapshot snap;
    assert(Capture(image, item, read, resolve, snap));
    assert(!std::strcmp(snap.templateName, "GunHardballerSilenced"));
    assert(snap.main.state == State::Container && snap.main.axisLengths[0] == 1.f &&
           snap.main.chainLength == 1);
    assert(snap.visual.state == State::Mesh && snap.visual.axisLengths[0] == 2.f &&
           snap.visual.axisLengths[1] == .5f && snap.visual.axisLengths[2] == 1.25f);
    assert(snap.visual.position[0] == 3 && snap.visual.position[1] == 4 && snap.visual.position[2] == 5 &&
           snap.visual.meshCount == 1 && snap.visual.meshes[0].boundsVerified &&
           snap.visual.meshes[0].bounds[0] == 42);
    memory.Put(mesh + 0x18, std::uint32_t(0));
    assert(Capture(image, item, read, resolve, snap) && !snap.visual.meshes[0].boundsVerified);
    const auto search = image + 0x410e0;
    ptr(table + 0x240, search);
    const std::array<std::uint8_t, 11> code = {0x53, 0x55, 0x56, 0x8b, 0xd9, 0x8b,
                                               0x03, 0x57, 0xff, 0x50, 0x24};
    memory.Put(search, code);
    const std::uintptr_t child = 0x30000000, childBase = 0x31000000, childTable = 0x32000000,
                         childName = 0x33000000;
    ptr(item + 0x50, childBase);
    ptr(child, childTable);
    ptr(child + 4, childName);
    ptr(child + 8, childBase);
    const char slide[] = "Slide";
    memory.Put(childName, slide);
    ptr(childTable + 0x240, search);
    ptr(child + 0x50, 0);
    memory.Put(childBase, identity);
    ptr(childBase + 0x50, 0);
    ptr(childBase + 0x54, child);
    ptr(childBase + 0x60, 0);
    memory.Put(childBase + 0x68, std::uint32_t(0x100));
    memory.Put(mesh + 0x18, std::uint32_t(0xc4));
    assert(Capture(image, item, read, resolve, snap));
    assert(snap.childrenState == ChildrenState::Complete && snap.childCount == 1);
    assert(!std::strcmp(snap.children[0].name, "Slide") && snap.children[0].base == childBase &&
           snap.children[0].vertices == 10 && snap.children[0].vertexOffset == 0x200 &&
           snap.children[0].prefixVerified && snap.children[0].axisLengths[0] == 1.f);
    const std::uintptr_t part = 0x34000000, partBase = 0x35000000, partName = 0x36000000;
    ptr(child + 0x50, partBase);
    ptr(part, childTable);
    ptr(part + 4, partName);
    ptr(part + 8, partBase);
    const char silencer[] = "Silencer";
    memory.Put(partName, silencer);
    ptr(part + 0x50, 0);
    memory.Put(partBase, scaled);
    ptr(partBase + 0x50, childBase);
    ptr(partBase + 0x54, part);
    ptr(partBase + 0x60, 0);
    memory.Put(partBase + 0x68, std::uint32_t(0x100));
    assert(Capture(image, item, read, resolve, snap) && snap.childrenState == ChildrenState::Complete &&
           snap.childCount == 2);
    assert(!std::strcmp(snap.children[1].name, "Silencer") && snap.children[1].chainLength == 2 &&
           snap.children[1].axisLengths[0] == 2.f && snap.children[1].axisLengths[1] == .5f &&
           snap.children[1].axisLengths[2] == 1.25f);
    ptr(child + 0x50, 0);
    // A sibling loop, bad owner, stale root and changed method cannot be
    // published as a complete snapshot. The existing anchors remain intact.
    ptr(childBase + 0x60, childBase);
    assert(Capture(image, item, read, resolve, snap) && snap.childrenState == ChildrenState::Invalid &&
           snap.childCount == 0);
    ptr(childBase + 0x60, 0);
    ptr(child + 8, 0);
    assert(Capture(image, item, read, resolve, snap) && snap.childrenState == ChildrenState::Invalid &&
           snap.childCount == 0);
    ptr(child + 8, childBase);
    auto mutateRoot = [&](auto at, auto& v) {
        bool okay = memory(at, v);
        if (at == childBase + 0x60)
            ptr(item + 0x50, 0);
        return okay;
    };
    assert(Capture(image, item, mutateRoot, resolve, snap) && snap.childrenState == ChildrenState::Invalid &&
           snap.childCount == 0);
    ptr(item + 0x50, childBase);
    ptr(table + 0x240, search + 1);
    assert(Capture(image, item, read, resolve, snap) && snap.childrenState == ChildrenState::Unavailable &&
           snap.childCount == 0);
    ptr(table + 0x240, search);
    ptr(parent + 0x50, visualBase);
    assert(Capture(image, item, read, resolve, snap) && snap.visual.state == State::Invalid);
    ptr(parent + 0x50, 0);
    auto bad = mainCode;
    bad[2] = 0x69;
    memory.Put(image + 0x74350, bad);
    snap.item = 0xdeadbeef;
    assert(!Capture(image, item, read, resolve, snap) && snap.item == 0xdeadbeef);
}
