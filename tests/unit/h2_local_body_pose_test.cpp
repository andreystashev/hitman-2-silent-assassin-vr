#include "game/player/h2_local_body_pose.hpp"
#include <cstdio>
#include <cstdlib>
#include <limits>
using namespace H2LocalBodyPose;
namespace {
unsigned checks = 0;
void Check(bool okay, const char* text) {
    ++checks;
    if (!okay) {
        std::fprintf(stderr, "FAIL: %s\n", text);
        std::exit(1);
    }
}
H2Skeleton::Metadata Model() {
    H2Skeleton::Metadata m;
    m.count = 16;
    const char* names[] = {"GROUND",      "PELVIS",         "SPINE",           "SPINE_1",       "NECK",
                           "HEAD",        "LEFT_CLAVICLE",  "LEFT_UPPER_ARM",  "LEFT_FOREARM",  "LEFT_HAND",
                           "LEFT_FINGER", "RIGHT_CLAVICLE", "RIGHT_UPPER_ARM", "RIGHT_FOREARM", "RIGHT_HAND",
                           "RIGHT_FINGER"};
    const unsigned parents[] = {0, 0, 1, 2, 3, 4, 4, 6, 7, 8, 9, 4, 11, 12, 13, 14};
    for (unsigned i = 0; i < m.count; ++i) {
        std::strcpy(m.definition[i].name, names[i]);
        m.definition[i].parent = parents[i];
    }
    return m;
}
} // namespace
int main() {
    const auto m = Model();
    Ticket ticket;
    ticket.valid = true;
    ticket.tick = 100;
    ticket.pair = 7;
    ticket.key = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, m.count, 12, 13, 14};
    Check(BodyMask(m, ticket.body), "same validated body/clavicle mask as descriptor restore");
    std::array<Record, Max> native{}, evaluated{}, after{};
    for (unsigned i = 0; i < m.count; ++i) {
        native[i].rotation = {0, 0, std::sin(i * .01f), std::cos(i * .01f)};
        native[i].position = {float(i), float(i * 2 + 10), float(i) * 3.f - 5.f};
        std::memset(native[i].unused, int(i + 1), sizeof native[i].unused);
    }
    evaluated = native;
    Saved saved;
    Check(Capture(ticket, ticket.key, 101, 7, native.data(), saved),
          "fresh evaluated quaternion records accepted");
    for (unsigned i = 0; i < m.count; ++i) {
        native[i].rotation = {.3f, 0, 0, .9539392f};
        native[i].position.z += 11;
        native[i].unused[3] = 243;
    }
    after = native;
    Check(Restore(saved, ticket.key, true, native.data(), m.count) > 0 && !saved.valid,
          "local correction consumes saved ownership once");
    for (unsigned i = 0; i < m.count; ++i)
        Check(!std::memcmp(&native[i], ticket.body[i] ? &evaluated[i] : &after[i], sizeof(Record)),
              "fresh body pose restored and native upper arm/elbow/wrist/fingers byte-identical");
    Check(!Restore(saved, ticket.key, true, native.data(), m.count), "saved correction cannot be replayed");
    const auto left = m.Find("LEFT_CLAVICLE"), right = m.Find("RIGHT_CLAVICLE");
    Check(std::fabs(Distance(evaluated[left].position, after[left].position) - 11.f) < 1e-5f &&
              std::fabs(Distance(evaluated[right].position, after[right].position) - 11.f) < 1e-5f,
          "local clavicle witness locates a translation in stage3");
    // Evaluated crouch and gait translation must survive: never substitute bind pose.
    evaluated[1].position.y = -41;
    evaluated[3].rotation = {.2f, 0, 0, .9797959f};
    Check(Capture(ticket, ticket.key, 110, 7, evaluated.data(), saved), "fresh crouch body records captured");
    native = after;
    Check(Restore(saved, ticket.key, true, native.data(), m.count) && native[1].position.y == -41 &&
              !std::memcmp(&native[3].rotation, &evaluated[3].rotation, sizeof(NativeCameraMath::Quat)),
          "native crouch height and preconstraint spine pitch retained");
    auto reject = [&](Ticket t, Key key, unsigned now, std::uint64_t pair) {
        Saved sentinel;
        sentinel.key.player = 99;
        Check(!Capture(t, key, now, pair, evaluated.data(), sentinel) && sentinel.key.player == 99 &&
                  !sentinel.valid,
              "mismatched ownership/freshness fails atomically");
    };
    auto key = ticket.key;
    key.player++;
    reject(ticket, key, 101, 7);
    key = ticket.key;
    key.modifier++;
    reject(ticket, key, 101, 7);
    key = ticket.key;
    key.bones++;
    reject(ticket, key, 101, 7);
    key = ticket.key;
    key.primitive++;
    reject(ticket, key, 101, 7);
    key = ticket.key;
    key.resources++;
    reject(ticket, key, 101, 7);
    key = ticket.key;
    key.definitions++;
    reject(ticket, key, 101, 7);
    key = ticket.key;
    key.source++;
    reject(ticket, key, 101, 7);
    key = ticket.key;
    key.recenter++;
    reject(ticket, key, 101, 7);
    key = ticket.key;
    key.itemRef++;
    reject(ticket, key, 101, 7);
    key = ticket.key;
    key.otherItemRef++;
    reject(ticket, key, 101, 7);
    reject(ticket, ticket.key, 151, 7);
    reject(ticket, ticket.key, 99, 7);
    reject(ticket, ticket.key, 101, 8);
    auto absent = ticket;
    absent.valid = false;
    reject(absent, ticket.key, 101, 7);
    evaluated[left].rotation.x = std::numeric_limits<float>::quiet_NaN();
    reject(ticket, ticket.key, 101, 7);
    evaluated[left] = native[left];
    evaluated[left].rotation = {0, 0, 0, 0};
    reject(ticket, ticket.key, 101, 7);
    evaluated[left] = native[left];
    Check(Capture(ticket, ticket.key, 101, 7, evaluated.data(), saved),
          "valid source remains usable after refused input");
    native = after;
    Check(!Restore(saved, ticket.key, false, native.data(), m.count) && !saved.valid &&
              !std::memcmp(native.data(), after.data(), sizeof native),
          "operation/tracking revocation after native call preserves entire native output");
    Check(Capture(ticket, ticket.key, 101, 7, evaluated.data(), saved),
          "capture again for identity revocation");
    key = ticket.key;
    key.recenter++;
    Check(!Restore(saved, key, true, native.data(), m.count) && !saved.valid &&
              !std::memcmp(native.data(), after.data(), sizeof native),
          "recenter during native call revokes commit");
    std::printf("H2 evaluated local body pose: %u checks PASS\n", checks);
}
