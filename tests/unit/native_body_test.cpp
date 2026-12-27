#include "game/player/native_body.hpp"
#include "game/player/h2_gait_anchor.hpp"
#include <map>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <type_traits>
using namespace NativeCameraMath;
struct Memory {
    std::map<std::uintptr_t, unsigned char> bytes;
    template <class T> void Put(std::uintptr_t at, const T& value) {
        const auto* p = reinterpret_cast<const unsigned char*>(&value);
        for (std::size_t i = 0; i < sizeof(T); ++i)
            bytes[at + i] = p[i];
    }
    template <class T> bool Read(std::uintptr_t at, T& value) const {
        T result;
        auto* p = reinterpret_cast<unsigned char*>(&result);
        for (std::size_t i = 0; i < sizeof(T); ++i) {
            const auto found = bytes.find(at + i);
            if (found == bytes.end())
                return false;
            p[i] = found->second;
        }
        value = result;
        return true;
    }
};
struct BulkReader {
    const Memory* memory;
    unsigned* calls;
    unsigned* bytes;
    bool fail;
    template <class T> bool operator()(std::uintptr_t at, T& value) const { return memory->Read(at, value); }
    bool ReadDefinitions(std::uintptr_t at, H2Skeleton::Definition* data, unsigned count) const {
        ++*calls;
        *bytes = count * sizeof(*data);
        if (fail) {
            data[0] = {};
            return false;
        } // simulate a partially written failed bulk read
        for (unsigned i = 0; i < count; ++i)
            if (!memory->Read(at + i * sizeof(*data), data[i]))
                return false;
        return true;
    }
};
struct BlockReader {
    const Memory* memory;
    unsigned* calls;
    bool rejectBlocks;
    template <class T> bool operator()(std::uintptr_t at, T& value) const {
        ++*calls;
        if constexpr (std::is_same_v<T, NativeBody::RootNode> ||
                      std::is_same_v<T, H2Skeleton::PrimitiveFields>) {
            if (rejectBlocks) {
                value = {};
                return false;
            }
        }
        return memory->Read(at, value);
    }
};
void Check(bool ok, const char* message) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}
bool Close(Vec3 a, Vec3 b) {
    return std::fabs(a.x - b.x) < .001f && std::fabs(a.y - b.y) < .001f && std::fabs(a.z - b.z) < .001f;
}
int main() {
    Memory m;
    constexpr std::uintptr_t image = 0x400000, player = 0x10000, base = 0x20000, parent = 0x21000,
                             engine = 0x30000, render = 0x31000, resource = 0x1000000, control = 0x40000,
                             manager = 0x41000, bones = 0x51000;
    constexpr auto cache = manager + 0x1FF8 + 0x143 * 0x3C;
    const Basis identity{{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
    const Basis turned{{.6f, 0, .8f}, {0, 1, 0}, {.8f, 0, -.6f}};
    m.Put(player + 4, std::uintptr_t(0xDEADBEEF));
    m.Put(player + 8, base);
    m.Put(base, identity);
    m.Put(base + 0x24, Vec3{});
    m.Put(base + 0x50, parent);
    m.Put(parent, turned);
    m.Put(parent + 0x24, Vec3{100, 10, 200});
    m.Put(parent + 0x50, std::uintptr_t(0));
    m.Put(player, std::uint32_t(image + 0x258B60));
    m.Put(image + 0x2A8C64, engine);
    m.Put(engine + 0x18A0, render);
    m.Put(render + 0x20, resource);
    m.Put(base + 0x68, std::uint32_t(0x100));
    m.Put(resource + 0x100 + 0x9C, std::uint32_t(0x1000));
    m.Put(resource + 0x100 + 0x90, std::uint32_t(0x2000));
    m.Put(resource + 0x100 + 0x98, std::uint32_t(0x3000));
    m.Put(resource + 0x100 + 0x84, unsigned(8));
    for (unsigned i = 0; i < 8; ++i) {
        H2Skeleton::Definition d{};
        d.parent = i ? i - 1 : 0;
        const char* names[] = {"GROUND", "PELVIS", "SPINE",    "SPINE_1",
                               "NECK",   "HEAD",   "LEFT_EYE", "RIGHT_EYE"};
        std::strcpy(d.name, names[i]);
        if (i > 5)
            d.parent = 5;
        m.Put(resource + 0x3000 + i * 48, d);
    }
    m.Put(resource + 0x2000 + 5 * 48 + 36, Vec3{0, 157, 1});
    m.Put(resource + 0x2000 + 6 * 48 + 36, Vec3{3, 167, -8});
    m.Put(resource + 0x2000 + 7 * 48 + 36, Vec3{-3, 167, -8});
    m.Put(engine + 0x170C, control);
    m.Put(control + 0xB1, manager);
    m.Put(base + 0x5A, std::uint16_t(0x8143));
    m.Put(cache, base);
    m.Put(cache + 0x18, bones);
    m.Put(bones + 5 * 48 + 36, Vec3{2, 100, -3});
    m.Put(bones + 6 * 48 + 36, Vec3{5, 110, -12});
    m.Put(bones + 7 * 48 + 36, Vec3{-1, 110, -12});
    auto read = [&](auto at, auto& value) { return m.Read(at, value); };
    NativeBody::EyeAnchor anchor;
    Check(NativeBody::ReadEyeAnchor(image, player, read, anchor), "animated head readable");
    Check(anchor.animated && anchor.headIndex == 5, "head ID lookup, live cache and +8 BaseGeom");
    Check(Close(anchor.headWorld, {99.8f, 110, 196.4f}),
          "animated crouching head transforms through parents");
    Check(anchor.eyes && Close(anchor.eyeLocal, {2, 110, -12}),
          "named actual eyes, independent of Contracts bone IDs");
    // The real BaseGeom and primitive headers are contiguous. Verify that
    // batch reads are equivalent to the original sparse-field path.
    NativeBody::RootNode baseNode{{identity, {}}, {}, static_cast<std::uint32_t>(parent)};
    NativeBody::RootNode parentNode{{turned, {100, 10, 200}}, {}, 0};
    m.Put(base, baseNode);
    m.Put(parent, parentNode);
    H2Skeleton::PrimitiveFields primitiveFields{8, {0, 0}, 0x2000, 0, 0x3000, 0x1000};
    m.Put(resource + 0x100 + 0x84, primitiveFields);
    unsigned blockCalls = 0;
    CameraPose batchedRoot{}, scalarRoot{};
    Check(NativeBody::WorldRoot(player, BlockReader{&m, &blockCalls, false}, batchedRoot) &&
              blockCalls == 3 && Close(batchedRoot.position, anchor.root.position) &&
              Close(batchedRoot.basis.forward, anchor.root.basis.forward),
          "two native parent nodes need one complete transfer each");
    blockCalls = 0;
    Check(NativeBody::WorldRoot(player, BlockReader{&m, &blockCalls, true}, scalarRoot) && blockCalls == 9 &&
              Close(scalarRoot.position, batchedRoot.position) &&
              Close(scalarRoot.basis.forward, batchedRoot.basis.forward),
          "failed complete pose reads retry fields without retaining partial bytes");
    H2Skeleton::Metadata batchMeta, scalarMeta;
    blockCalls = 0;
    Check(H2Skeleton::Load(image, player, BlockReader{&m, &blockCalls, false}, batchMeta),
          "contiguous primitive header loads the authored skeleton");
    const auto batchReads = blockCalls;
    blockCalls = 0;
    Check(H2Skeleton::Load(image, player, BlockReader{&m, &blockCalls, true}, scalarMeta) &&
              blockCalls == batchReads + 4 && batchMeta.count == scalarMeta.count &&
              batchMeta.definitions == scalarMeta.definitions && batchMeta.lookup == scalarMeta.lookup &&
              batchMeta.standing == scalarMeta.standing &&
              !std::memcmp(batchMeta.definition.data(), scalarMeta.definition.data(),
                           batchMeta.count * sizeof(H2Skeleton::Definition)),
          "primitive header failure retries the four exact fields and preserves the definitions");
    const auto rawAnchor = anchor;
    auto lateral = anchor;
    Check(NativeBody::StabilizeGameplayLateral(lateral, true) &&
              Close(lateral.eyeLocal, {anchor.standingEyeLocal.x, anchor.eyeLocal.y, anchor.eyeLocal.z}),
          "gameplay eye lateral drift is removed without changing height or depth");
    Check(NativeBody::StabilizeGameplayEyes(anchor, true) && Close(anchor.eyeLocal, {0, 110, -8}),
          "explicit standing-axis option projects X/Z while retaining current eye height");
    Check(Close(anchor.eyeWorld,
                Add(anchor.root.position, NativeBody::Transform(anchor.root.basis, {0, 110, -8}))),
          "the stable model eye axis follows the actual body root and yaw");
    auto action = rawAnchor;
    Check(!NativeBody::StabilizeGameplayEyes(action, false) && Close(action.eyeWorld, rawAnchor.eyeWorld),
          "action and cinematic observers retain their complete animated eye anchor");
    auto rifle = rawAnchor;
    rifle.eyeLocal = {-15, 146, 52};
    Check(NativeBody::StabilizeGameplayEyes(rifle, true) && Close(rifle.eyeLocal, {0, 146, -8}),
          "explicit standing-axis option can suppress native rifle head translation");
    auto unknown = rawAnchor;
    unknown.standingEyes = false;
    Check(!NativeBody::StabilizeGameplayEyes(unknown, true) && Close(unknown.eyeLocal, rawAnchor.eyeLocal),
          "missing anatomical standing eyes leave the original camera anchor unchanged");
    anchor = rawAnchor;
    m.Put(resource + 0x2000 + 4 * 48 + 36, Vec3{0, 150, 2});
    m.Put(bones + 4 * 48 + 36, Vec3{0, 156, -15});
    m.Put(bones + 5 * 48 + 36, Vec3{0, 155, -2});
    m.Put(bones + 6 * 48 + 36, Vec3{3, 165, -11});
    m.Put(bones + 7 * 48 + 36, Vec3{-3, 165, -11});
    NativeBody::EyeAnchor running;
    Check(NativeBody::ReadEyeAnchor(image, player, read, running) && running.neckValid,
          "running eye and the direct named neck come from the same outfit cache");
    H2GaitAnchor::Filter gait;
    H2GaitAnchor::Sample sample{player,    running.primitive,        1,    100,
                                {0, 0, 0}, running.standingEyeLocal, 100.f};
    gait.Update(sample);
    H2GaitAnchor::Filter::Result run;
    for (unsigned i = 0; i < 30; ++i) {
        sample.tick += 15;
        sample.root.z += 4.5f;
        sample.eyes = Add(running.eyeLocal, {0, (i % 2 ? 1.f : -1.f), 0});
        run = gait.Update(sample);
    }
    Check(run.holdHeight && run.speed > 2.9f && run.correction.z == 0.f &&
              std::fabs(sample.eyes.y + run.correction.y - running.eyeLocal.y) < 3.f,
          "running eye height stays near its locomotion level");
    sample.root.z += 150.f;
    sample.tick += 12;
    Check(gait.Update(sample).speed == 0.f, "teleport invalidates the previous running sample");
    m.Put(bones + 5 * 48 + 36, Vec3{2, 100, -3});
    m.Put(bones + 6 * 48 + 36, Vec3{5, 110, -12});
    m.Put(bones + 7 * 48 + 36, Vec3{-1, 110, -12});
    unsigned calls = 0, bytes = 0;
    NativeBody::EyeAnchor batched;
    Check(NativeBody::ReadEyeAnchor(image, player, BulkReader{&m, &calls, &bytes, false}, batched) &&
              calls == 1 && bytes == 8 * sizeof(H2Skeleton::Definition) &&
              Close(batched.eyeWorld, anchor.eyeWorld),
          "one exact-length bulk read preserves the ordinary anchor");
    calls = bytes = 0;
    Check(NativeBody::ReadEyeAnchor(image, player, BulkReader{&m, &calls, &bytes, true}, batched) &&
              calls == 1 && Close(batched.eyeWorld, anchor.eyeWorld),
          "failed bulk read falls back to individual definitions");
    m.Put(cache, std::uintptr_t(0x99999));
    Check(NativeBody::ReadEyeAnchor(image, player, read, anchor) && !anchor.animated,
          "reused H2 cache owner rejected");
    Check(Close(anchor.headWorld, {100.6f, 167, 200.8f}),
          "authored fallback transforms through current body root");
    m.Put(cache, base);
    m.Put(resource + 0x100 + 0x84, unsigned(97));
    const auto beforeInvalid = anchor;
    Check(!NativeBody::ReadEyeAnchor(image, player, read, anchor) &&
              Close(anchor.eyeWorld, beforeInvalid.eyeWorld),
          "invalid H2 bone count leaves output untouched");
    calls = bytes = 0;
    Check(!NativeBody::ReadEyeAnchor(image, player, BulkReader{&m, &calls, &bytes, false}, batched) &&
              calls == 0,
          "invalid count is rejected before any bulk read");
    m.Put(resource + 0x100 + 0x84, unsigned(8));
    m.Put(bones + 5 * 48 + 36, Vec3{900, 100, 0});
    Check(!NativeBody::ReadEyeAnchor(image, player, read, anchor), "corrupt live head rejected");
    m.Put(bones + 5 * 48 + 36, Vec3{2, 100, -3});
    m.Put(resource + 0x3000 + 6 * 48 + 12, unsigned(7));
    Check(!NativeBody::ReadEyeAnchor(image, player, read, anchor), "cyclic bone hierarchy rejected");
    Check(!NativeBody::ReadEyeAnchor(image, player, BulkReader{&m, &calls, &bytes, false}, batched),
          "bulk definitions still validate hierarchy");
    m.Put(resource + 0x3000 + 6 * 48 + 12, unsigned(5));
    m.Put(parent + 0x50, base);
    NativeBody::EyeAnchor before = anchor;
    Check(!NativeBody::ReadEyeAnchor(image, player, read, anchor) &&
              Close(before.headWorld, anchor.headWorld),
          "cycle rejected without output mutation");
    std::puts("Native body anchor tests passed.");
}
