#include "game/player/h2_body_turn_math.hpp"
#include "game/player/native_camera_body_follow.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
using namespace NativeCameraMath;
namespace {
unsigned checks = 0;
void Check(bool ok, const char* message) {
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}
Basis Heading(float yaw) {
    return {{std::sin(yaw), 0, std::cos(yaw)}, {0, 1, 0}, {std::cos(yaw), 0, -std::sin(yaw)}};
}
Quat PhysicalRight(float yaw) {
    return {0, -std::sin(yaw * .5f), 0, std::cos(yaw * .5f)};
}
struct Trial {
    float first5 = 0, finalError = 0, maxStep = 0;
    bool hit = false, monotonic = true;
};
Trial Run(float targetDeg, unsigned fps, float mouseSpeed, float gameFactor, bool legacy = false) {
    NativeBodyFollow::Engine engine;
    H2BodyTurn::Servo servo;
    NativeBodyFollow::Sample sample;
    sample.player = 123;
    sample.valid = sample.armed = true;
    sample.relativeHead = PhysicalRight(targetDeg * H2BodyTurn::Pi / 180.f);
    const float counts = H2BodyTurn::CountsPerRadian(mouseSpeed), dt = 1000.f / fps;
    float yaw = 0, carry = 0, previousError = 4;
    std::uint32_t sequence = 2;
    Trial result;
    for (unsigned i = 0; i < fps * 3; ++i) {
        const auto tick = 1000u + static_cast<std::uint32_t>(std::lround(i * dt));
        sample.tick = tick;
        sample.native = Heading(yaw);
        const auto follow = engine.Tick(sample);
        const float error = std::fabs(follow.error);
        if (!result.hit && error < 5 * H2BodyTurn::Pi / 180) {
            result.hit = true;
            result.first5 = i * dt;
        }
        if (!result.hit && error > previousError + 1e-4f)
            result.monotonic = false;
        previousError = error;
        result.finalError = error;
        float command = 0;
        if (legacy)
            command = std::clamp(follow.turn * 4.f, -2.f, 2.f) * 14.f * dt / 16.6f;
        else {
            const auto cmd = servo.Step(follow.turn, tick, sequence, tick, dt, counts);
            Check(cmd.fresh && std::isfinite(cmd.mouse), "fresh valid servo command");
            command = cmd.mouse;
        }
        sequence += 2;
        carry += command;
        if (std::fabs(carry) >= 1) {
            const auto pixels = std::lround(carry);
            carry -= static_cast<float>(pixels);
            const float angle =
                static_cast<float>(pixels) * mouseSpeed * (H2BodyTurn::Pi / 180.f) * gameFactor;
            yaw += angle;
            result.maxStep = std::max(result.maxStep, std::fabs(angle));
        }
    }
    return result;
}
} // namespace
int main() {
    for (unsigned fps : {30u, 60u, 90u})
        for (float angle : {90.f, -90.f, 179.f, -179.f, 180.f, -180.f})
            for (float speed : {.1f, .8f, 1.f, 5.f, 70.f})
                for (float factor : {.0375f, .04f}) {
                    const auto t = Run(angle, fps, speed, factor);
                    Check(t.hit && t.first5 < 650.f,
                          "90/179/180 degree follow reaches 5 degrees in <650 ms under ideal native gain");
                    Check(t.monotonic, "error decreases until first 5 degrees without delay");
                    Check(t.finalError < 5 * H2BodyTurn::Pi / 180.f,
                          "quantized closed loop stays inside 5 degrees");
                    Check(t.maxStep < 1.2f, "each native acknowledgement stays below Engine jump rejection");
                }
    const auto previous = Run(90, 60, .8f, .04f, true), current = Run(90, 60, .8f, .04f);
    Check(previous.hit && previous.first5 > 1800.f && current.first5 < 650.f &&
              current.first5 < previous.first5 * .5f,
          "new servo improves the legacy 90 degree follow in the same closed-loop model");
    H2BodyTurn::Servo servo;
    const float scale = H2BodyTurn::CountsPerRadian(.8f);
    float total = 0;
    for (std::uint32_t now = 1000; now <= 1250; now += 5) {
        const auto c = servo.Step(3.0f, 1000, 2, now, 5.f, scale);
        total += std::fabs(c.mouse) / scale;
        Check(c.fresh == (now - 1000 <= H2BodyTurn::MaximumSampleAgeMs), "stalled sample expires after 50ms");
        if (now - 1000 > H2BodyTurn::MaximumSampleAgeMs)
            Check(c.mouse == 0, "stale sample sends no automatic movement");
    }
    Check(total <= .6001f, "one repeated sequence has <=0.6 rad total command budget");
    const auto newer = servo.Step(3.f, 1260, 4, 1260, 16.f, scale);
    Check(newer.fresh && newer.mouse > 0, "fresh sequence resumes following after stale sample");
    const auto bad = servo.Step(std::numeric_limits<float>::infinity(), 1261, 6, 1261, 16.f, scale);
    Check(!bad.fresh && bad.mouse == 0, "nonfinite error fails closed");
    Check(!servo.Step(1, 1262, 7, 1262, 16, scale).fresh, "odd IPC sequence is rejected");
    Check(H2BodyTurn::CountsPerRadian(.001f) == H2BodyTurn::CountsPerRadian(.1f) &&
              H2BodyTurn::CountsPerRadian(999.f) == H2BodyTurn::CountsPerRadian(70.f),
          "native speed is clamped to the engine's bounds");
    std::printf("H2 body yaw servo: %u checks passed; 30/60/90 Hz, 5 native mouse speeds, both camera gains "
                "and stale budget.\n",
                checks);
}
