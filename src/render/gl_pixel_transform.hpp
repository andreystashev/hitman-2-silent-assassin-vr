#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

namespace OpenGLPixelTransform {
// Cache the already rounded display ramp, including the common identity case.
// A 128 KiB blue/green table cuts custom-gamma pixels to two table reads and
// one BGRA store. Red occupies its output byte; source alpha is preserved.
struct Gamma {
    std::uint32_t blue[256]{}, green[256]{}, red[256]{};
    std::uint32_t rgba[256]{};
    std::uint16_t blueGreen[65536]{};
    bool identity = true;
    Gamma() {
        for (unsigned i = 0; i < 256; ++i) {
            blue[i] = i;
            green[i] = i << 8;
            red[i] = i << 16;
            rgba[i] = 0xff000000u | i | (i << 8) | (i << 16);
        }
        for (unsigned i = 0; i < 65536; ++i)
            blueGreen[i] = static_cast<std::uint16_t>(i);
    }
    void Set(const std::uint16_t* ramp) {
        identity = true;
        for (unsigned i = 0; i < 256; ++i) {
            const auto r = (static_cast<unsigned>(ramp[i]) + 128) / 257;
            const auto g = (static_cast<unsigned>(ramp[256 + i]) + 128) / 257;
            const auto b = (static_cast<unsigned>(ramp[512 + i]) + 128) / 257;
            red[i] = r << 16;
            green[i] = g << 8;
            blue[i] = b;
            rgba[i] = 0xff000000u | r | (g << 8) | (b << 16);
            identity = identity && r == i && g == i && b == i;
        }
        for (unsigned i = 0; i < 65536; ++i)
            blueGreen[i] = static_cast<std::uint16_t>(blue[i & 255] | green[i >> 8]);
    }
};

inline bool Layout(unsigned width, unsigned height, std::size_t stride, std::size_t size,
                   std::size_t& required) {
    if (!width || !height || width > 8192 || height > 8192)
        return false;
    const std::size_t row = std::size_t(width) * 4;
    if (stride < row ||
        (height > 1 && stride > (std::numeric_limits<std::size_t>::max() - row) / (height - 1)))
        return false;
    required = std::size_t(height - 1) * stride + row;
    return required <= size;
}

// GL readback is bottom-up BGRA8. Flip and apply the display ramp together,
// preserving source alpha and padding. The input is borrowed and unchanged.
inline bool FlipBGRA(std::uint8_t* destination, std::size_t destinationSize, std::size_t destinationStride,
                     const std::uint8_t* source, std::size_t sourceSize, std::size_t sourceStride,
                     unsigned width, unsigned height, const Gamma& gamma) {
    std::size_t sourceBytes = 0, destinationBytes = 0;
    if (!destination || !source || !Layout(width, height, sourceStride, sourceSize, sourceBytes) ||
        !Layout(width, height, destinationStride, destinationSize, destinationBytes))
        return false;
    const auto from = reinterpret_cast<std::uintptr_t>(source),
               to = reinterpret_cast<std::uintptr_t>(destination);
    if (to < from ? from - to < destinationBytes : to - from < sourceBytes)
        return false;
    const std::size_t row = std::size_t(width) * 4;
    for (unsigned y = 0; y < height; ++y) {
        auto* output = destination + std::size_t(y) * destinationStride;
        const auto* input = source + std::size_t(height - y - 1) * sourceStride;
        if (gamma.identity) {
            std::memcpy(output, input, row);
            continue;
        }
        for (unsigned x = 0; x < width; ++x) {
            const std::size_t offset = std::size_t(x) * 4;
#if defined(_WIN32) || (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
            std::uint32_t pixel;
            std::memcpy(&pixel, input + offset, 4);
            const std::uint32_t value =
                gamma.blueGreen[pixel & 65535] | gamma.red[(pixel >> 16) & 255] | (pixel & 0xff000000u);
            std::memcpy(output + offset, &value, 4);
#else
            const std::uint32_t value = gamma.blue[input[offset]] | gamma.green[input[offset + 1]] |
                                        gamma.red[input[offset + 2]] |
                                        (std::uint32_t(input[offset + 3]) << 24);
            output[offset] = static_cast<std::uint8_t>(value);
            output[offset + 1] = static_cast<std::uint8_t>(value >> 8);
            output[offset + 2] = static_cast<std::uint8_t>(value >> 16);
            output[offset + 3] = input[offset + 3];
#endif
        }
    }
    return true;
}
} // namespace OpenGLPixelTransform
