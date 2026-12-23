#include "game/player/h2_aim_pose_channels.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
using namespace H2AimPoseChannels;
namespace {
unsigned checks = 0;
void Check(bool ok, const char* why) {
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", why);
        std::exit(1);
    }
}
void Make(H2Skeleton::Metadata& m) {
    m = {};
    m.count = 12;
    const char* names[] = {"GROUND",       "PELVIS",    "SPINE",          "SPINE_1",
                           "NECK",         "HEAD",      "LEFT_CLAVICLE",  "LEFT_UPPER_ARM",
                           "LEFT_FOREARM", "LEFT_HAND", "RIGHT_CLAVICLE", "RIGHT_UPPER_ARM"};
    for (unsigned i = 0; i < m.count; ++i)
        std::strcpy(m.definition[i].name, names[i]);
    const unsigned parents[] = {0, 0, 1, 2, 3, 4, 4, 6, 7, 8, 4, 10};
    for (unsigned i = 0; i < m.count; ++i)
        m.definition[i].parent = parents[i];
    m.count = 14;
    std::strcpy(m.definition[12].name, "RIGHT_FOREARM");
    m.definition[12].parent = 11;
    std::strcpy(m.definition[13].name, "RIGHT_HAND");
    m.definition[13].parent = 12;
}
void Exercise(const H2Skeleton::Metadata& m) {
    Mask mask;
    Check(BodyMask(m, mask), "validated H2 head, neck and two complete clavicle-to-hand chains accepted");
    auto left = m.Find("LEFT_CLAVICLE"), right = m.Find("RIGHT_CLAVICLE"), spine = m.Find("SPINE_1");
    const auto leftUpper = m.Find("LEFT_UPPER_ARM"), rightUpper = m.Find("RIGHT_UPPER_ARM");
    Check(mask[left] && mask[right] && mask[spine], "spine and clavicles keep the same pre-AIM body pose");
    Check(!mask[leftUpper] && !mask[rightUpper],
          "upper arms and their descendants retain authored AIM animations");
    Lease lease;
    lease.valid = true;
    lease.key.stack = 1;
    lease.key.player = 2;
    lease.key.count = m.count;
    lease.key.itemRef = 55;
    lease.body = mask;
    std::array<Descriptor, Max> out{}, modified{};
    for (unsigned i = 0; i < m.count; ++i)
        for (unsigned j = 0; j < Stride; ++j) {
            lease.saved[i].bytes[j] = static_cast<unsigned char>(i * 37 + j);
            out[i].bytes[j] = static_cast<unsigned char>(i * 19 + j + 71);
        }
    modified = out;
    Key key = lease.key;
    const auto count = Commit(lease, key, true, out.data(), m.count);
    Check(count > 0 && !lease.valid, "matching lease commits exactly once");
    for (unsigned i = 0; i < m.count; ++i)
        Check(std::memcmp(&out[i], mask[i] ? &lease.saved[i] : &modified[i], Stride) == 0,
              "body descriptors restored and arm descriptors untouched byte for byte");
    Check(!Commit(lease, key, true, out.data(), m.count), "completed lease cannot be replayed");
    Check(!std::memcmp(&out[left], &lease.saved[left], Stride) &&
              !std::memcmp(&out[right], &lease.saved[right], Stride),
          "both complete clavicle descriptors, including AIM translations, are restored");
    for (const auto upper : {leftUpper, rightUpper})
        for (unsigned i = upper; i < m.count; ++i)
            if (Below(i, upper, m))
                Check(!std::memcmp(&out[i], &modified[i], Stride),
                      "native elbow wrist and finger channels stay byte-identical");
    auto reject = [&](Key altered, bool clip, unsigned count) {
        Lease l = lease;
        l.valid = true;
        out = modified;
        Check(!Commit(l, altered, clip, out.data(), count) && !l.valid &&
                  !std::memcmp(out.data(), modified.data(), sizeof(out)),
              "identity/clip/size rejection leaves descriptors untouched");
    };
    auto wrong = key;
    wrong.player++;
    reject(wrong, true, m.count);
    wrong = key;
    wrong.itemRef++;
    reject(wrong, true, m.count);
    wrong = key;
    wrong.descriptors++;
    reject(wrong, true, m.count);
    wrong = key;
    wrong.stack++;
    reject(wrong, true, m.count);
    wrong = key;
    wrong.lookup++;
    reject(wrong, true, m.count);
    wrong = key;
    wrong.bones++;
    reject(wrong, true, m.count);
    wrong = key;
    wrong.recenter++;
    reject(wrong, true, m.count);
    reject(key, false, m.count);
    reject(key, true, m.count - 1);
    Lease a = lease, b = lease;
    a.valid = b.valid = true;
    b.key.stack = 9;
    out = modified;
    Check(!Commit(b, key, true, out.data(), m.count) && a.valid,
          "nested unrelated stack cannot consume another lease");
    Check(Commit(a, key, true, out.data(), m.count) > 0, "owner lease survives unrelated nested callback");
    auto corrupt = m;
    corrupt.definition[left].parent = spine;
    Mask sentinel = mask;
    Check(!BodyMask(corrupt, sentinel) && sentinel == mask,
          "unexpected H2 clavicle hierarchy rejects without touching mask");
    corrupt = m;
    std::strcpy(corrupt.definition[spine].name, "wrong");
    // The mask is hierarchy based, so a changed SPINE name alone is safe; the
    // explicit neck/clavicle/hand names remain mandatory.
    Check(BodyMask(corrupt, sentinel), "unrelated bone labels do not change the arm exclusion policy");
}
} // namespace
int main(int argc, char** argv) {
    Check(RifleClip(11, 11, 12, 13) && RifleClip(12, 11, 12, 13) && RifleClip(13, 11, 12, 13),
          "only known native rifle or two-hand AIM clips qualify");
    Check(!RifleClip(0, 0, 0, 0) && !RifleClip(14, 11, 12, 13),
          "null, action and unrelated clips are rejected");
    Check(PistolClip(21, 21, 22, 23) && PistolClip(22, 21, 22, 23) && PistolClip(23, 21, 22, 23),
          "only native pistol AIM clips qualify");
    Check(!PistolClip(0, 0, 0, 0) && !PistolClip(24, 21, 22, 23),
          "null and unrelated pistol clips are rejected");
    H2Skeleton::Metadata metadata;
    if (argc == 2) {
        std::FILE* f = std::fopen(argv[1], "rb");
        if (!f)
            return 2;
        metadata.count = 69;
        const auto n =
            std::fread(metadata.definition.data(), sizeof(metadata.definition[0]), metadata.count, f);
        std::fclose(f);
        Check(n == metadata.count, "captured 69-bone H2 hierarchy loaded");
    } else
        Make(metadata);
    Exercise(metadata);
    std::printf("H2 AIM body channels: %u checks passed.\n", checks);
}
