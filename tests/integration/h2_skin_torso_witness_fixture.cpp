// Exercises the production exact-profile witness on private captured assets.
// One process per profile avoids the production one-second sampling throttle.
#include "game/player/native_skin.cpp"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <vector>
namespace NativeCamera {
Frame CurrentFrame() {
    return {};
}
long InputContext() {
    return 0;
}
} // namespace NativeCamera
namespace VRBridge {
bool Ready() {
    return false;
}
} // namespace VRBridge
namespace H2RendererBackend {
bool VerifyOpenGL(HMODULE) {
    return false;
}
} // namespace H2RendererBackend
namespace {
std::vector<unsigned char> Load(const char* path) {
    std::ifstream in(path, std::ios::binary);
    return {(std::istreambuf_iterator<char>(in)), {}};
}
template <class T> void Store(unsigned char* data, unsigned offset, T value) {
    std::memcpy(data + offset, &value, sizeof value);
}
} // namespace
int main(int argc, char** argv) {
    if (argc != 4 && argc != 5)
        return 1;
    auto body = Load(argv[1]);
    const unsigned count = static_cast<unsigned>(std::strtoul(argv[2], nullptr, 10));
    const auto snapshot = Load(argv[3]);
    if ((count != 612 && count != 789) || body.size() != count * 52 || snapshot.size() != 4 + 4 * 69 * 48)
        return 2;
    const bool corrupt = argc == 5;
    if (corrupt)
        body[111] ^= 1;
    std::vector<unsigned char> memory(70000);
    const auto resources = reinterpret_cast<std::uintptr_t>(memory.data());
    constexpr unsigned mesh = 64, vertices = 1024, segments = 60000;
    Store(memory.data(), mesh + 0x16, static_cast<std::uint16_t>(count));
    Store(memory.data(), mesh + 0x1c, vertices);
    Store(memory.data(), mesh + 0xa0, count == 789 ? 5u : 6u);
    Store(memory.data(), mesh + 0xa4, segments);
    constexpr H2CoatRebind::Segment coat[] = {{60, 12}, {12, 84}, {48, 276}, {48, 504}, {96, 732}};
    constexpr H2CoatRebind::Segment suit[] = {{60, 12}, {12, 96}, {36, 276}, {36, 504}, {24, 732}, {24, 780}};
    std::memcpy(memory.data() + segments, count == 789 ? coat : suit,
                count == 789 ? sizeof coat : sizeof suit);
    std::memcpy(memory.data() + vertices, body.data(), body.size());
    Palette record;
    record.metadata.count = 69;
    record.metadata.resources = resources;
    record.metadata.primitive = resources + mesh;
    std::memcpy(record.metadata.definition.data(), snapshot.data() + 4, 69 * 48);
    NativeSkinUpload::Batch batch;
    std::memcpy(batch.original.data(), snapshot.data() + 4 + 3 * 69 * 48, 69 * 48);
    batch.matrices = batch.original;
    std::array<Definition, MaximumBones> definitions{};
    std::memcpy(definitions.data(), snapshot.data() + 4, 69 * 48);
    bool mask[MaximumBones]{};
    CameraPose neck;
    std::memcpy(&neck, snapshot.data() + 4 + 69 * 48 + 4 * 48, sizeof neck);
    unsigned hidden = 0;
    if (!H2HeadSkinPolicy::Mask(definitions.data(), 69, 5, 4, mask) ||
        !CopyWithoutHead(batch.original.data(), 69, mask, neck.position, batch.matrices.data(), hidden))
        return 3;
    CaptureTorsoWitness(record, batch);
    const auto witness = NativeSkin::Snapshot().torsoWitness;
    if (corrupt) {
        if (witness.valid || witness.profileMatched)
            return 4;
    } else if (!witness.valid || !witness.profileMatched || witness.vertices != count ||
               witness.indices[0] != (count == 789 ? 140u : 100u) ||
               witness.indices[4] != (count == 789 ? 225u : 202u))
        return 5;
    std::printf("Production torso witness%u exact asset %s PASS\n", count,
                corrupt ? "hash refusal" : "sampling");
}
