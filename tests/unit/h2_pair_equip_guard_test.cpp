#include "game/interaction/h2_pair_equip_guard.hpp"
#include <cassert>
#include <cstdio>
#include <map>
#include <vector>
struct Memory {
    std::map<std::uint32_t, unsigned char> bytes;
    template <class T> void Put(std::uint32_t address, const T& value) {
        const auto* p = reinterpret_cast<const unsigned char*>(&value);
        for (unsigned i = 0; i < sizeof value; ++i)
            bytes[address + i] = p[i];
    }
    template <class T> bool Get(std::uint32_t address, T& value) const {
        auto* p = reinterpret_cast<unsigned char*>(&value);
        for (unsigned i = 0; i < sizeof value; ++i) {
            const auto it = bytes.find(address + i);
            if (it == bytes.end())
                return false;
            p[i] = it->second;
        }
        return true;
    }
    void Text(std::uint32_t at, const char* value) {
        do {
            bytes[at++] = static_cast<unsigned char>(*value);
        } while (*value++);
    }
};
int main() {
    using namespace H2PairEquipGuard;
    constexpr std::uint32_t img = 0x400000, player = 0x1000000, system = 0x1100000, db = 0x1200000,
                            locator = 0x1300000;
    constexpr std::uint32_t item = 0x1400000, pickup = 0x1500000, group = 0x1600000, normal = 0x1700000,
                            root = 0x1800000;
    constexpr std::uint32_t listNode = 0x1900000, property = 0x1a00000, definition = 0x1b00000,
                            geom = 0x1c00000, info = 0x1d00000;
    constexpr std::uint32_t groups = 0x1e00000, classes = 0x1f00000, groupvt = 0x2000000,
                            normalvt = 0x2100000;
    constexpr std::uint32_t pickupName = 0x2200000, normalName = 0x2300000;
    Memory m;
    auto put = [&](std::uint32_t at, std::uint32_t value) { m.Put(at, value); };
    put(player, img + 0x258b60);
    put(img + 0x2a8c64, system);
    put(system + 0x98, db);
    put(item + 0x60, 2);
    put(pickup + 4, pickupName);
    m.Text(pickupName, "GunHardballerSilenced_PICKUP");
    const auto list = db + 0x1c4b + 0x4008;
    put(db + 0x1c4b, img + 0x23b2c0);
    put(list, img + 0x23b438);
    put(list + 4, listNode);
    put(list + 8, listNode);
    put(list + 0x10, 4);
    put(list + 0x18, 1);
    put(listNode + 4, 0);
    put(listNode + 8, 1);
    put(listNode + 0x10, property);
    put(property, sizeof("WeaponsGroup"));
    put(property + 4, definition);
    put(property + 8, 4);
    m.Put(definition + 0x10, static_cast<unsigned char>(4));
    m.Text(property + 0xc, "WeaponsGroup");
    put(property + 0xc + sizeof("WeaponsGroup"), 3);
    put(group, groupvt);
    put(groupvt + 0x240, img + 0x410e0);
    put(group + 0x50, geom);
    put(geom + 0x54, normal);
    put(geom + 0x60, 0);
    put(normal + 0xc, info);
    put(info + 0x23, 0x1007d4);
    put(normal + 0x30, 0);
    put(normal + 4, normalName);
    m.Text(normalName, "GunHardballerSilenced");
    put(normal, normalvt);
    put(normalvt + 0x2a8, img + 0x72cf0);
    put(normalvt + 0x2ac, img + 0x103e30);
    put(img + 0x2abb3c + 0x23, 0x1007d2);
    put(img + 0x2afaac + 0x23, 0x10042a);
    put(db + 0x5d23, 0);
    put(db + 0xad8, root);
    put(root, img + 0x245888);
    put(img + 0x245888 + 0x27c, img + 0x40480);
    put(db + 4, locator);
    put(locator, img + 0x23f598);
    put(img + 0x23f598 + 0x1c, img + 0x28e00);
    put(locator + 0x48, 1);
    put(locator + 0x40, groups);
    put(locator + 0x44, classes);
    put(groups, 0x4954454d);
    put(groups + 4, 0);
    put(groups + 8, 2);
    put(classes, 0x1007d2);
    put(classes + 4, 50);
    put(classes + 8, 0x10042a);
    put(classes + 12, 1);
    const auto read = [&](auto at, auto& value) { return m.Get(static_cast<std::uint32_t>(at), value); };
    const auto resolve = [&](std::uint32_t ref) {
        return ref == 1 ? item : ref == 2 ? pickup : ref == 3 ? group : 0u;
    };
    auto run = [&]() { return Check(img, player, 1, read, resolve); };
    auto r = run();
    assert(r.decision == Decision::DenyInsufficient && r.remaining == 1 && r.classId == 0x10042a);
    put(classes + 12, 2);
    r = run();
    assert(r.decision == Decision::Allow && r.remaining == 2);
    // The normal target template, not the PICKUP template, chooses the pool.
    put(normalvt + 0x2ac, img + 0x74e80);
    put(classes + 4, 1);
    r = run();
    assert(r.classId == 0x1007d2 && r.decision == Decision::DenyInsufficient);
    put(normalvt + 0x2ac, img + 0x103e30);
    put(classes + 12, 2);
    put(db + 0x5d23, 1);
    assert(run().decision == Decision::DenyUnknown);
    put(db + 0x5d23, 0);
    put(normalvt + 0x2ac, 0);
    assert(run().decision == Decision::DenyUnknown);
    put(normalvt + 0x2ac, img + 0x103e30);
    put(geom + 0x60, geom);
    m.Text(normalName, "OTHER");
    assert(run().decision == Decision::DenyUnknown);
    put(geom + 0x60, 0);
    m.Text(normalName, "GunHardballerSilenced");
    put(property + 8, 64);
    assert(run().decision == Decision::DenyUnknown);
    put(property + 8, 4);
    put(list + 0x18, 2);
    assert(run().decision == Decision::DenyUnknown);
    put(list + 0x18, 1);
    m.Text(pickupName, "UnrelatedWeapon");
    assert(run().decision == Decision::Other);
    // Real H2 dynamic references compare the stored generation bits, not only
    // their slot. Static references use the vector and deleted-geometry bit.
    constexpr std::uint32_t bitmap = 0x2400000, storage = 0x2500000, array = 0x2600000, vector = 0x2700000,
                            staticBase = 0x2800000;
    put(locator + 8, bitmap);
    put(bitmap, img + 0x25f244);
    put(bitmap + 0x10, 0xfff);
    put(bitmap + 4, storage);
    put(locator + 0xc, array);
    put(storage + 0x345 * 4, 0x12345);
    put(array + 0x345 * 4, geom);
    put(geom + 0x54, item);
    auto reader = read;
    assert(ResolveRef(img, locator, 0x12345, reader) == item);
    assert(ResolveRef(img, locator, 0x22345, reader) == 0);
    put(locator + 0x14, vector);
    put(vector + 4, staticBase);
    put(staticBase + 0x100 + 0x3c, 0);
    put(staticBase + 0x100 + 0x54, normal);
    assert(ResolveRef(img, locator, 0x40000100, reader) == normal);
    put(staticBase + 0x100 + 0x3c, 0x4000000);
    assert(ResolveRef(img, locator, 0x40000100, reader) == 0);
    std::puts(
        "H2 dual Silverballer preflight: synthetic property tree, template class, quota and refusal PASS");
}
