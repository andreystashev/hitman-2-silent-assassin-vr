#pragma once
#include <array>
#include "game/player/native_camera_math.hpp"

namespace H2WristHud {
using namespace NativeCameraMath;

enum class Panel { Health, Ammunition, Weapon, Actions, Stress };
inline constexpr float ActionRowHeight = .027f;
inline constexpr float ButtonOffset = .023f;
using Matrix = std::array<Vec3, 3>;
static_assert(sizeof(Matrix) == 36, "H2 native sprite matrix");

inline unsigned Hand(Panel panel) {
    return panel == Panel::Ammunition || panel == Panel::Weapon ? 1 : 0;
}

inline bool Anchor(Panel panel, const CameraPose& eye, const CameraPose& wrist, const float* fov, float units,
                   Vec3& output) {
    if (!ValidatePose(eye, .05f) || !ValidatePose(wrist, .05f) || !ValidFov(fov) || !std::isfinite(units) ||
        units <= 0.f)
        return false;
    constexpr float height[] = {.158f, .145f, .215f, .158f, .158f};
    constexpr float lateral[] = {-.045f, 0.f, 0.f, -.045f, -.045f};
    const auto index = static_cast<unsigned>(panel);
    const bool left = Hand(panel) == 0;
    const auto offset = Subtract(wrist.position, eye.position);
    // A common camera-plane origin keeps the health and alert bars parallel
    // and prevents a wrist roll or downward gaze from tilting the layout.
    const Vec3 heightAxis = left ? eye.basis.up : Vec3{0, 1, 0};
    const auto at = Add(offset, Scale(heightAxis, height[index] * units));
    Vec3 view{Dot(at, eye.basis.right) + lateral[index] * units, Dot(at, eye.basis.up),
              Dot(at, eye.basis.forward)};
    if (panel == Panel::Actions)
        view.x += .215f * view.z;
    if (view.z < .26f * units || view.z > 1.3f * units || view.x < -.91f * view.z * fov[0] ||
        view.x > .91f * view.z * fov[1] || view.y < -.92f * view.z * fov[3] ||
        view.y > .92f * view.z * fov[2])
        return false;
    output = view;
    return true;
}

struct Rect {
    float left = 0, right = 0, bottom = 0, top = 0;
    bool valid = false;
    float Width() const { return right - left; }
    float Height() const { return top - bottom; }
    float MidX() const { return (left + right) * .5f; }
    float MidY() const { return (bottom + top) * .5f; }
    bool Size() const { return valid && Width() > .0001f && Height() > .0001f; }
    void Include(const Rect& other) {
        if (!other.Size())
            return;
        if (!valid) {
            *this = other;
            return;
        }
        left = std::min(left, other.left);
        right = std::max(right, other.right);
        bottom = std::min(bottom, other.bottom);
        top = std::max(top, other.top);
    }
    static Rect Centered(float x, float y, float width, float height) {
        return {x - width * .5f, x + width * .5f, y - height * .5f, y + height * .5f, true};
    }
};

// Native text widgets submit one eight-byte sprite descriptor per page.
inline bool OwnsPageSprite(std::uintptr_t list, unsigned count, std::uintptr_t geometry) {
    if (!list || !count || count > 32 || geometry < list)
        return false;
    const auto offset = geometry - list;
    return offset % 8 == 0 && offset / 8 < count;
}

// Native text already includes language-specific wrapping and font metrics.
// Fit the entire run once, including its shadow and outline layers.
inline Rect ReadingPanel(const Rect& run, float depth, float eyeMetres, bool subtitle, unsigned row) {
    if (!run.Size() || !std::isfinite(depth) || depth <= 0.f || !std::isfinite(eyeMetres) || row >= 4)
        return {};
    const float scale = .46f * std::min((subtitle ? 1.06f : .91f) * depth / run.Width(),
                                        (subtitle ? .097f : .051f) * depth / run.Height());
    const float y = subtitle ? -.295f : .335f - .035f * row;
    return Rect::Centered(-eyeMetres * depth / 1.25f, y * depth, run.Width() * scale, run.Height() * scale);
}

inline Rect Billboard(const Matrix& basis, Vec3 origin, Vec3 center, float width, float height) {
    if (!Finite(origin) || !Finite(center) || !std::isfinite(width) || !std::isfinite(height))
        return {};
    for (const auto& axis : basis)
        if (!Finite(axis))
            return {};
    const auto at = Add(
        origin, Add(Scale(basis[2], center.x), Add(Scale(basis[1], center.y), Scale(basis[0], center.z))));
    const float w = std::fabs(width) * std::sqrt(Dot(basis[2], basis[2]));
    const float h = std::fabs(height) * std::sqrt(Dot(basis[1], basis[1]));
    if (!Finite(at) || at.z <= 0.f || !std::isfinite(w) || !std::isfinite(h))
        return {};
    return Rect::Centered(at.x, at.y, w, h);
}

// GEOMTEX uses a common planar billboard transform for the offsets, in
// addition to the glyph or strip width and height. Move them together.
inline bool FitBillboards(const Matrix& matrix, Vec3 origin, const Rect& source, const Rect& target,
                          float depth, Matrix& outMatrix, Vec3& outPosition) {
    if (!source.Size() || !target.Size() || !Finite(origin) || !std::isfinite(depth) || depth <= 0.f)
        return false;
    const float x = target.Width() / source.Width(), y = target.Height() / source.Height();
    if (!std::isfinite(x) || !std::isfinite(y) || x > 512.f || y > 512.f)
        return false;
    for (unsigned i = 0; i < matrix.size(); ++i)
        outMatrix[i] = {matrix[i].x * x, matrix[i].y * y, matrix[i].z};
    outPosition = {target.MidX() + (origin.x - source.MidX()) * x,
                   target.MidY() + (origin.y - source.MidY()) * y, depth};
    return Finite(outPosition);
}

struct ActionLayout {
    float width = 0, height = 0, scale = 0, padding = 0;
    bool Configure(Vec3 edge, const float* fov, float tallest, float longest) {
        if (!Finite(edge) || edge.z <= 0.f || !ValidFov(fov) || tallest <= .0001f || longest <= .0001f)
            return false;
        const float available = .94f * fov[1] * edge.z - edge.x;
        padding = .008f * edge.z;
        if (available <= 2.f * padding)
            return false;
        scale = std::min(.019f * edge.z / tallest, (available - 2.f * padding) / longest);
        height = ActionRowHeight * edge.z;
        width = longest * scale + 2.f * padding;
        return std::isfinite(scale) && scale > 0.f && scale <= 512.f && std::isfinite(width) &&
               std::isfinite(height);
    }
    Rect Strip(Vec3 edge, unsigned index) const {
        return Rect::Centered(edge.x + width * .5f, edge.y - height * static_cast<float>(index), width,
                              height);
    }
    Rect Caption(const Rect& strip, const Rect& source) const {
        const float width = source.Width() * scale;
        return Rect::Centered(strip.left + padding + width * .5f, strip.MidY(), width,
                              source.Height() * scale);
    }
};

inline unsigned VisibleActionIndex(unsigned start, unsigned selection, unsigned count) {
    return count && count <= 128 && start < count && selection < count ? (selection + count - start) % count
                                                                       : 128;
}

struct FullActionLayout {
    static constexpr int rowHeight = 38, columnWidth = 344, columnGap = 15, badgeWidth = 38, badgeGap = 10;
    unsigned rows = 0, columns = 0;
    int width = 0, height = 0;
    Rect bounds;
    bool Configure(Vec3 edge, const float* fov, unsigned count) {
        if (!count || count > 128 || !Finite(edge) || edge.z <= 0.f || !ValidFov(fov))
            return false;
        const float left = -.94f * fov[0] * edge.z, right = .94f * fov[1] * edge.z;
        const float bottom = -.94f * fov[3] * edge.z, top = .94f * fov[2] * edge.z;
        const float preferred = ActionRowHeight * edge.z / rowHeight;
        float best = 0.f;
        for (unsigned cols = 1; cols <= 8 && cols <= count; ++cols) {
            const unsigned perColumn = (count + cols - 1) / cols;
            const int w = cols * columnWidth + (cols - 1) * columnGap + badgeWidth + badgeGap;
            const int h = perColumn * rowHeight;
            const float scale = std::min({preferred, (right - left) / w, (top - bottom) / h});
            if (scale <= best)
                continue;
            rows = perColumn;
            columns = cols;
            width = w;
            height = h;
            best = scale;
            if (best == preferred)
                break;
        }
        if (best <= 0.f)
            return false;
        const float x =
            std::clamp(edge.x - (badgeWidth + badgeGap) * best, left, std::max(left, right - width * best));
        const float y =
            std::clamp(edge.y + rowHeight * .5f * best, std::min(top, bottom + height * best), top);
        bounds = {x, x + width * best, y - height * best, y, true};
        return bounds.Size();
    }
    int X(unsigned index) const { return badgeWidth + badgeGap + (index / rows) * (columnWidth + columnGap); }
    int Y(unsigned index) const { return (index % rows) * rowHeight; }
};

inline Rect VitalsStrip(Vec3 anchor, const Rect& artwork, unsigned row) {
    if (!artwork.Size() || !Finite(anchor) || anchor.z <= 0.f)
        return {};
    const float rowHeight = ActionRowHeight * anchor.z;
    const float scale = std::min(rowHeight / artwork.Height(), .17f * anchor.z / artwork.Width());
    const float width = artwork.Width() * scale;
    return Rect::Centered(anchor.x + width * .5f, anchor.y - row * rowHeight * 1.22f, width,
                          artwork.Height() * scale);
}

inline bool WeaponAnchor(const CameraPose& eye, const CameraPose& wrist, const float* fov, float units,
                         unsigned side, Vec3& output) {
    if (side >= 2 || !ValidatePose(eye, .05f) || !ValidatePose(wrist, .05f) || !ValidFov(fov) ||
        !std::isfinite(units) || units <= 0.f)
        return false;
    const auto offset = Subtract(wrist.position, eye.position);
    const Vec3 at{Dot(offset, eye.basis.right) + (side ? .025f : -.025f) * units,
                  Dot(offset, eye.basis.up) + .115f * units, Dot(offset, eye.basis.forward)};
    if (at.z < .21f * units || at.z > 1.3f * units || at.x < -.98f * fov[0] * at.z ||
        at.x > .98f * fov[1] * at.z || at.y < -.97f * fov[3] * at.z || at.y > .97f * fov[2] * at.z)
        return false;
    output = at;
    return true;
}

inline bool PickupAnchor(const CameraPose& eye, Vec3 item, const float* fov, float units, Vec3& output) {
    if (!ValidatePose(eye, .05f) || !Finite(item) || !ValidFov(fov) || !std::isfinite(units) || units <= 0.f)
        return false;
    const auto offset = Subtract(item, eye.position);
    Vec3 view{Dot(offset, eye.basis.right), Dot(offset, eye.basis.up), Dot(offset, eye.basis.forward)};
    if (!Finite(view) || view.z < .15f * units || view.x < -fov[0] * view.z || view.x > fov[1] * view.z ||
        view.y > fov[2] * view.z)
        return false;
    // Match the gap above the item in Contracts while retaining its stereo depth.
    view.y += .072f * view.z;
    if (view.y < -fov[3] * view.z)
        return false;
    output = view;
    return true;
}

struct WeaponCard {
    static constexpr int PlateHeight = 38, TitleWidth = 264, CounterWidth = 112, ColumnGap = 24,
                         SecondRow = 49;
    static constexpr int SidePadding = 2, TopPadding = 4, CartridgeTop = 102, CartridgeHeight = 18;
    Rect name, total, loaded, icon;
    bool Configure(Vec3 anchor, const float* fov, float angularHeight, int titleWidth, bool ammo) {
        if (!Finite(anchor) || anchor.z <= 0.f || !ValidFov(fov))
            return false;
        const float depth = anchor.z;
        const float row = angularHeight * depth, pixel = row / PlateHeight;
        const float gap = ColumnGap * pixel, count = CounterWidth * pixel;
        const float left = -.94f * fov[0] * depth, right = .94f * fov[1] * depth;
        const float extra = ammo ? count + gap : 0.f;
        const float width = titleWidth * pixel;
        if (right - left < width + extra)
            return false;
        const float x = std::clamp(anchor.x, left + width * .5f, right - width * .5f - extra);
        const float bottom = -.94f * fov[3] * depth + row * (ammo ? 2.6f : .5f);
        const float top = .94f * fov[2] * depth - row * .5f;
        if (top <= bottom)
            return false;
        const float y = std::clamp(anchor.y, bottom, top);
        name = Rect::Centered(x, y, width, row);
        if (!ammo)
            return true;
        const float ammoX = name.right + gap + count * .5f;
        const float ammoY = y - SecondRow * pixel;
        loaded = Rect::Centered(ammoX, ammoY, count, row);
        total = Rect::Centered(ammoX, y, count, row);
        icon = Rect::Centered(
            ammoX, y + (TopPadding + PlateHeight * .5f - CartridgeTop - CartridgeHeight * .5f) * pixel, count,
            CartridgeHeight * pixel);
        return true;
    }
    void PlaceBefore(float limit, float leftEdge) {
        const float first = name.left;
        const float last = total.valid ? total.right : name.right;
        const float shift = std::max(0.f, std::min(last - limit, first - leftEdge));
        for (auto* part : {&name, &total, &loaded, &icon}) {
            if (!part->valid)
                continue;
            part->left -= shift;
            part->right -= shift;
        }
    }
};

class Placement {
  public:
    bool Apply(const Matrix& matrix, Vec3 position, Vec3 anchor, float units, Panel panel, Matrix& outMatrix,
               Vec3& outPosition) {
        if (!Finite(position) || position.z <= .00001f || !Finite(anchor) || !std::isfinite(units) ||
            units <= 0.f)
            return false;
        for (const auto& row : matrix)
            if (!Finite(row))
                return false;
        if (!anchored_) {
            // Keep the distance and font scale independent of the selected
            // eye. Each original panel preserves its own row and icon spacing.
            constexpr float referenceDepth[] = {.72f, .48f, .52f, .68f, .72f};
            const float scale = referenceDepth[static_cast<unsigned>(panel)] * units / position.z;
            if (!std::isfinite(scale) || scale < .0001f || scale > 512.f)
                return false;
            origin_ = position;
            scale_ = scale;
            anchored_ = true;
        }
        const auto next = Add(anchor, Scale(Subtract(position, origin_), scale_));
        if (!Finite(next) || next.z <= .12f * units)
            return false;
        for (unsigned row = 0; row < 3; ++row)
            outMatrix[row] = Scale(matrix[row], scale_);
        outPosition = next;
        return true;
    }

  private:
    Vec3 origin_{};
    float scale_ = 1.f;
    bool anchored_ = false;
};
} // namespace H2WristHud
