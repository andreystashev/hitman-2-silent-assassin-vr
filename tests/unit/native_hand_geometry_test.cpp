#include "game/player/native_hand_geometry.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
using namespace NativeHandGeometry;
namespace {
unsigned checks = 0;
void Check(bool okay, const char* text) {
    ++checks;
    if (!okay) {
        std::fprintf(stderr, "FAIL: %s\n", text);
        std::exit(1);
    }
}
bool Near(Vec3 a, Vec3 b, float tolerance = .00002f) {
    return Length(Subtract(a, b)) < tolerance;
}
Vec3 World(const CameraPose& wrist, Vec3 local, float units) {
    return Add(wrist.position,
               Scale(Add(Add(Scale(wrist.basis.right, local.x), Scale(wrist.basis.up, local.y)),
                         Scale(wrist.basis.forward, local.z)),
                     units));
}
Vec3 Direction(const CameraPose& wrist, Vec3 local) {
    return Add(Add(Scale(wrist.basis.right, local.x), Scale(wrist.basis.up, local.y)),
               Scale(wrist.basis.forward, local.z));
}
void MakeWorld(const Shape& local, const CameraPose& wrist, float units, CameraPose (&fingers)[5][3]) {
    const Quat turn{0, .382683432f, 0, .923879533f};
    for (unsigned f = 0; f < 5; ++f)
        for (unsigned j = 0; j < 3; ++j) {
            auto& out = fingers[f][j];
            out.position = World(wrist, local.finger[f].joint[j], units);
            out.basis = {Direction(wrist, Rotate(turn, {0, 0, 1})), Direction(wrist, Rotate(turn, {0, 1, 0})),
                         Direction(wrist, Rotate(turn, {1, 0, 0}))};
        }
}
void NativeSnapshots() {
    const Quat turn{.18257418f, .36514836f, -.18257418f, .89442719f};
    const CameraPose wrist{{Rotate(turn, {0, 0, 1}), Rotate(turn, {0, 1, 0}), Rotate(turn, {1, 0, 0})},
                           {6500, 40, -8000}};
    for (unsigned side = 0; side < 2; ++side) {
        Shape reference, out;
        Check(Fallback(side, 0, 0, reference), "native-sized bind fixture");
        // Captured Hardballer-held middle MCP/PIP/DIP, in wrist-local metres.
        const float s = side ? -1.f : 1.f;
        reference.finger[2].joint[0] = {.1045226f, -.0055901f * s, -.000845f};
        reference.finger[2].joint[1] = {.1318887f, -.0042688f * s, .0396002f};
        reference.finger[2].joint[2] = {.1014155f, -.0052091f * s, .0461411f};
        for (float units : {1.f, 100.f, 1000.f}) {
            CameraPose fingers[5][3];
            MakeWorld(reference, wrist, units, fingers);
            Check(FromNative(side, wrist, fingers, units, out),
                  "world native finger snapshot accepted through rotated wrist and game scale");
            for (unsigned f = 0; f < 5; ++f)
                for (unsigned j = 0; j < 3; ++j)
                    Check(Near(out.finger[f].joint[j], reference.finger[f].joint[j],
                               units == 1 ? .0015f : .00002f),
                          "rendered finger joint follows the exact native bone");
            const Vec3 tip = Subtract(out.finger[2].joint[3], out.finger[2].joint[2]);
            Check(Near(Scale(tip, 1.f / Length(tip)), Rotate({0, .382683432f, 0, .923879533f}, {1, 0, 0}),
                       units == 1 ? .002f : .00002f),
                  "terminal tip uses native distal orientation, not previous segment direction");
            Check(out.palmFront.x > .095f && out.palmFront.x < .105f,
                  "palm reaches native ten-centimetre knuckles instead of ending at five");
        }
        CameraPose fingers[5][3];
        MakeWorld(reference, wrist, 100, fingers);
        const Shape sentinel = out;
        fingers[4][2].position.x = std::numeric_limits<float>::quiet_NaN();
        Check(!FromNative(side, wrist, fingers, 100, out) && !std::memcmp(&sentinel, &out, sizeof(out)),
              "corrupt final finger rejects the entire snapshot without partial geometry");
        MakeWorld(reference, wrist, 100, fingers);
        fingers[3][2].position = fingers[3][1].position;
        Check(!FromNative(side, wrist, fingers, 100, out), "degenerate native phalanx rejected");
        MakeWorld(reference, wrist, 100, fingers);
        Check(!FromNative(1 - side, wrist, fingers, 100, out),
              "wrong-side native anatomy cannot mirror the thumb accidentally");
        Check(!FromNative(side, wrist, fingers, 0, out), "zero game scale rejected");
    }
}
void FallbackAnatomy() {
    Shape bind;
    Check(Fallback(0, 0, 0, bind), "open fallback anatomy available");
    Check(Near(bind.finger[1].joint[0], {.1010844f, -.0298941f, -.0031973f}),
          "fallback index base matches measured native bind anatomy");
    for (unsigned sample = 0; sample <= 20; ++sample) {
        const float grip = sample / 20.f, trigger = 1.f - grip;
        Shape left, right;
        Check(Fallback(0, grip, trigger, left) && Fallback(1, grip, trigger, right),
              "free-hand analog poses preserve a valid full-size glove");
        for (unsigned f = 0; f < 5; ++f)
            for (unsigned j = 0; j < 4; ++j) {
                Vec3 mirrored = left.finger[f].joint[j];
                mirrored.y = -mirrored.y;
                Check(Near(mirrored, right.finger[f].joint[j]),
                      "thumb and every finger mirror by side in wrist coordinates");
                if (j < 3)
                    Check(std::fabs(Length(Subtract(left.finger[f].joint[j + 1], left.finger[f].joint[j])) -
                                    Length(Subtract(bind.finger[f].joint[j + 1], bind.finger[f].joint[j]))) <
                              .00001f,
                          "grip and trigger curl preserve native segment lengths");
            }
        for (unsigned f = 0; f < 5; ++f)
            Check(Near(left.finger[f].joint[0], bind.finger[f].joint[0]),
                  "analog curl never moves knuckles back toward the wrist");
        Check(left.finger[0].joint[0].y < 0 && right.finger[0].joint[0].y > 0,
              "thumb remains on the native radial side");
        for (unsigned ring = 0; ring < PalmRings; ++ring)
            for (unsigned i = 0; i < RingSides; ++i)
                Check(Finite(left.palm[ring][i]) && Finite(right.palm[ring][i]),
                      "palm loft remains finite across all analog poses");
    }
    Shape invalid;
    Check(!Fallback(2, 0, 0, invalid) && !Fallback(0, std::numeric_limits<float>::quiet_NaN(), 0, invalid),
          "invalid side or analog data cannot generate mesh coordinates");
}
} // namespace
int main() {
    NativeSnapshots();
    FallbackAnatomy();
    std::printf("Native hand anatomy: %u checks passed.\n", checks);
}
