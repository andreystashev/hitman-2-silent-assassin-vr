#pragma once

#include "shared/frame_copy.hpp"
#include <algorithm>
#include <cstdint>
#include <string_view>

namespace H2MainMenuLayout {
// InventoryMenu shares MenuSetup with pause and options. Its two columns
// use the full framebuffer and are identified by locale-independent names.
enum class Group { Other, Available, Equipped, Navigation, Arrow, Pointer };
inline Group RowGroup(std::string_view name) {
    constexpr std::string_view prefix = "HiddenLn";
    if (name.size() <= prefix.size() || name.substr(0, prefix.size()) != prefix ||
        name[prefix.size()] < '1' || name[prefix.size()] > '5')
        return Group::Other;
    const auto column = name.substr(prefix.size() + 1);
    if (column == "Available")
        return Group::Available;
    if (column == "Equipped")
        return Group::Equipped;
    return Group::Other;
}
inline Group Control(std::string_view name) {
    if (name == "AvailableList" || name == "HiddenLnAvailableUp" || name == "HiddenLnAvailableDown")
        return Group::Available;
    if (name == "EquippedList" || name == "HiddenLnEquippedUp" || name == "HiddenLnEquippedDown")
        return Group::Equipped;
    if (name == "ArrowUp" || name == "ArrowDown")
        return Group::Arrow;
    if (name == "Mouse")
        return Group::Pointer;
    if (name == "1Missions" || name == "2Continue" || name == "3Back")
        return Group::Navigation;
    return RowGroup(name);
}

// Map centered, Y-down game pixels to the VR panel. Keep the two lists
// separate even at 4:3 and preserve the native spacing between the buttons.
struct Placement {
    float scale = 1.f, dx = 0.f, dy = 0.f;
    float X(float x) const { return x * scale + dx; }
    float Y(float y) const { return y * scale + dy; }
    float LocalX(float x) const { return (x - dx) / scale; }
    float LocalY(float y) const { return (y - dy) / scale; }
};
inline Placement Place(Group group, float width, float height, float cursorX = 0, float cursorY = 0) {
    if (group == Group::Other || group == Group::Arrow || width < 640 || height < 480)
        return {};
    const float scale = std::min(width / 896.f, height / 540.f);
    // Scale the pointer about its tip rather than the panel center.
    if (group == Group::Pointer)
        return {scale, (cursorX - width * .5f) * (1.f - scale), (cursorY - height * .5f) * (1.f - scale)};
    // Authored navigation group center is (W-352, H-50), including the border.
    if (group == Group::Navigation)
        return {scale, -(width * .5f - 352.f) * scale, height * .38f - (height * .5f - 50.f) * scale};
    const float side = group == Group::Available ? -1.f : 1.f;
    return {scale, side * (std::min(width * .39f, height * .70f) - width * .5f * scale),
            height * (.5f * scale - .415f)};
}
// Main, pause and options screens share the centered stock menu canvas.
// Magnify the composed region so text, highlights and mouse stay aligned.
struct CropRect {
    std::uint32_t x = 0, y = 0, width = 0, height = 0;
};
inline CropRect Crop(std::uint32_t width, std::uint32_t height) {
    constexpr std::uint32_t panelHeight = 720;
    if (height <= panelHeight)
        return {0, 0, width, height};
    const auto panelWidth = static_cast<std::uint32_t>(std::uint64_t(width) * panelHeight / height);
    if (panelWidth < 640)
        return {0, 0, width, height};
    return {(width - panelWidth) / 2, (height - panelHeight) / 2, panelWidth, panelHeight};
}
template <class Image>
inline void Frame(Image& image, const std::uint8_t*& pixels, std::uint32_t sourceStride) {
    if (!pixels || !FrameCopy::ValidLayout(image.width, image.height, sourceStride))
        return;
    const auto crop = Crop(image.width, image.height);
    pixels += std::size_t(crop.y) * sourceStride + std::size_t(crop.x) * 4;
    image.width = crop.width;
    image.height = crop.height;
    image.stride = crop.width * 4;
}
} // namespace H2MainMenuLayout
