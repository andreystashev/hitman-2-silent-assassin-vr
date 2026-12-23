#include "render/gl_pixel_transform.hpp"
#include "render/gl_stereo_math.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <vector>

namespace {
unsigned checks = 0;
volatile std::uint64_t witness = 0;
void Check(bool condition, const char* message) {
    ++checks;
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}
std::array<std::uint16_t, 768> Ramp(unsigned phase) {
    std::array<std::uint16_t, 768> result{};
    for (unsigned c = 0; c < 3; ++c)
        for (unsigned i = 0; i < 256; ++i) {
            // Also exercise rounding of 16-bit device ramps to 8-bit output.
            const unsigned v = phase ? (i * (c + 2) * 157 + phase * 109 + c * 37) % 65536 : i * 257;
            result[c * 256 + i] = static_cast<std::uint16_t>(v);
        }
    return result;
}
void Reference(std::uint8_t* destination, std::size_t destinationStride, const std::uint8_t* source,
               std::size_t sourceStride, unsigned width, unsigned height,
               const OpenGLStereoMath::Gamma& gamma) {
    for (unsigned y = 0; y < height; ++y) {
        auto* output = destination + std::size_t(y) * destinationStride;
        std::memcpy(output, source + std::size_t(height - y - 1) * sourceStride, std::size_t(width) * 4);
        gamma.Apply(output, width);
    }
}
void Cases() {
    for (unsigned phase : {0u, 1u, 19u}) {
        const auto ramp = Ramp(phase);
        OpenGLStereoMath::Gamma reference;
        reference.Set(ramp.data());
        OpenGLPixelTransform::Gamma gamma;
        gamma.Set(ramp.data());
        Check(gamma.identity == (phase == 0), "identity ramp cached accurately");
        for (unsigned width : {1u, 2u, 3u, 7u, 31u, 257u})
            for (unsigned height : {1u, 2u, 3u, 11u})
                for (unsigned padding : {0u, 1u, 13u}) {
                    const auto sourceStride = std::size_t(width) * 4 + padding,
                               destinationStride = std::size_t(width) * 4 + padding * 2;
                    std::vector<std::uint8_t> source(sourceStride * height),
                        output(destinationStride * height + 16, 0x6b), expected = output;
                    for (std::size_t i = 0; i < source.size(); ++i)
                        source[i] = static_cast<std::uint8_t>((i * 73 + i / 13 + phase * 17) & 255);
                    const auto original = source;
                    Reference(expected.data() + 3, destinationStride, source.data(), sourceStride, width,
                              height, reference);
                    Check(OpenGLPixelTransform::FlipBGRA(output.data() + 3, output.size() - 3,
                                                         destinationStride, source.data(), source.size(),
                                                         sourceStride, width, height, gamma),
                          "unaligned padded BGRA converts");
                    Check(output == expected,
                          "fused transform bit exact, including alpha, flip, guards and padding");
                    Check(source == original, "source is unchanged");
                }
    }
    const auto ramp = Ramp(7);
    OpenGLStereoMath::Gamma reference;
    reference.Set(ramp.data());
    OpenGLPixelTransform::Gamma custom;
    custom.Set(ramp.data());
    std::vector<std::uint8_t> exhaustive(65536 * 4), actual(exhaustive.size()), expected(exhaustive.size());
    for (unsigned i = 0; i < 65536; ++i) {
        exhaustive[i * 4] = static_cast<std::uint8_t>(i);
        exhaustive[i * 4 + 1] = static_cast<std::uint8_t>(i >> 8);
        exhaustive[i * 4 + 2] = static_cast<std::uint8_t>(i * 37 + i / 256);
        exhaustive[i * 4 + 3] = static_cast<std::uint8_t>(i * 73 + i / 256);
    }
    Reference(expected.data(), 256 * 4, exhaustive.data(), 256 * 4, 256, 256, reference);
    Check(OpenGLPixelTransform::FlipBGRA(actual.data(), actual.size(), 256 * 4, exhaustive.data(),
                                         exhaustive.size(), 256 * 4, 256, 256, custom) &&
              actual == expected,
          "all 65536 blue/green table entries, red values and alpha values are exact");
    OpenGLPixelTransform::Gamma gamma;
    std::array<std::uint8_t, 64> source{}, output{};
    output.fill(0x6b);
    const auto unchanged = output;
    auto convert = [&](std::size_t outSize, std::size_t outStride, std::size_t inSize, std::size_t inStride,
                       unsigned w, unsigned h) {
        return OpenGLPixelTransform::FlipBGRA(output.data(), outSize, outStride, source.data(), inSize,
                                              inStride, w, h, gamma);
    };
    Check(!convert(15, 8, 16, 8, 2, 2) && !convert(16, 8, 15, 8, 2, 2),
          "undersized input and output rejected");
    Check(!convert(16, 7, 16, 8, 2, 2) && !convert(16, 8, 16, 7, 2, 2), "undersized strides rejected");
    Check(!convert(64, 8, 64, 8, 0, 2) && !convert(64, 8, 64, 8, 2, 0), "empty image rejected");
    Check(!convert(64, 8, 64, 8, 8193, 1) && !convert(64, 8, 64, 8, 1, 8193), "oversized image rejected");
    const auto maximum = std::numeric_limits<std::size_t>::max();
    Check(!convert(maximum, maximum, 64, 8, 1, 2) && !convert(64, 8, maximum, maximum, 1, 2),
          "overflowing strides rejected");
    Check(!OpenGLPixelTransform::FlipBGRA(nullptr, 16, 8, source.data(), 16, 8, 2, 2, gamma) &&
              !OpenGLPixelTransform::FlipBGRA(output.data(), 16, 8, nullptr, 16, 8, 2, 2, gamma),
          "null buffers rejected");
    Check(!OpenGLPixelTransform::FlipBGRA(source.data(), 16, 8, source.data(), 16, 8, 2, 2, gamma) &&
              !OpenGLPixelTransform::FlipBGRA(source.data() + 1, 16, 8, source.data(), 16, 8, 2, 2, gamma) &&
              !OpenGLPixelTransform::FlipBGRA(source.data(), 16, 8, source.data() + 1, 16, 8, 2, 2, gamma),
          "overlapping buffers rejected");
    Check(output == unchanged, "invalid layouts do not touch output");
}
template <class F> double Measure(F operation, const std::vector<std::uint8_t>& output) {
    for (unsigned i = 0; i < 4; ++i)
        operation();
    std::array<double, 7> samples{};
    for (auto& sample : samples) {
        const auto start = std::chrono::steady_clock::now();
        for (unsigned i = 0; i < 12; ++i) {
            operation();
            witness += output[i * 7919 % output.size()];
        }
        sample =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / 12;
    }
    std::sort(samples.begin(), samples.end());
    return samples[samples.size() / 2];
}
void Benchmark() {
    for (unsigned width : {1920u, 2560u}) {
        const unsigned height = width == 1920 ? 1080 : 1440;
        const std::size_t stride = std::size_t(width) * 4;
        std::vector<std::uint8_t> source(stride * height), output(source.size()), expected(source.size());
        for (unsigned noise : {0u, 1u}) {
            std::uint32_t random = 0x735f251bu;
            for (std::size_t i = 0; i < source.size(); ++i) {
                random ^= random << 13;
                random ^= random >> 17;
                random ^= random << 5;
                source[i] = noise ? static_cast<std::uint8_t>(random)
                                  : static_cast<std::uint8_t>((i * 73 + i / 13) & 255);
            }
            for (unsigned phase : {0u, 1u}) {
                const auto ramp = Ramp(phase);
                OpenGLStereoMath::Gamma reference;
                reference.Set(ramp.data());
                OpenGLPixelTransform::Gamma gamma;
                gamma.Set(ramp.data());
                auto old = [&]() {
                    OpenGLStereoMath::FlipBGRA(output.data(), source.data(), width, height);
                    reference.Apply(output.data(), std::size_t(width) * height);
                };
                auto fused = [&]() {
                    if (!OpenGLPixelTransform::FlipBGRA(output.data(), output.size(), stride, source.data(),
                                                        source.size(), stride, width, height, gamma))
                        std::abort();
                };
                old();
                expected = output;
                fused();
                Check(output == expected, "benchmark output exactly matches previous implementation");
                const double previous = Measure(old, output), current = Measure(fused, output);
                std::printf("%ux%u %s image %s gamma: previous %.3f ms/eye, fused %.3f ms/eye, pair saved "
                            "%.3f ms (%.2fx)\n",
                            width, height, noise ? "noise" : "coherent", phase ? "custom" : "identity",
                            previous, current, 2 * (previous - current), previous / current);
            }
        }
    }
}
} // namespace
int main(int argc, char** argv) {
    Cases();
    std::printf("GL pixel transform PASS (%u checks)\n", checks);
    if (argc > 1 && std::strcmp(argv[1], "--benchmark") == 0)
        Benchmark();
    return 0;
}
