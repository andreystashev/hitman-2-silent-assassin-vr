#pragma once
#include <windows.h>
#include <d3d8.h>
#include <array>
#include <cstring>
#include <cwchar>
#include "h2_weapon_hud_data.hpp"
#include "h2_ui_data.hpp"
#include "game/player/h2_camera_math.hpp"
#include "h2_stock_hud_art.hpp"
#include "h2_wrist_hud.hpp"

namespace H2WeaponHud {
using H2WristHud::FullActionLayout;
using H2WristHud::Rect;
using H2WristHud::WeaponCard;
inline constexpr unsigned width = 512, height = 128;
struct Card {
    Caption caption;
    std::uintptr_t hud = 0;
    float left = 0, right = 0, top = 0, bottom = 0, rightUv = 0;
    int titleWidth = 0;
    bool active = false, buttonOnly = false;
};
struct ActionPanel {
    H2UIData::ActionList list;
    H2StockHudArt::Font font;
    FullActionLayout layout;
    Rect screen;
    float depth = 0.f;
    bool active = false;
};
struct Overlay {
    static constexpr unsigned Wheel = 2, ActionButton = 3, Pickup = 4;
    std::array<Card, 6> cards;
    std::uint64_t pair = 0;
    unsigned eye = 2;
    struct Image {
        Caption painted;
        std::uintptr_t hud = 0;
        IDirect3DTexture8* texture = nullptr;
    };
    std::array<Image, 6> images;
    ActionPanel actions;
    struct ActionImage {
        std::uint32_t serial = 0, selected = 0;
        std::uintptr_t glyphs = 0;
        unsigned columns = 0, width = 0, height = 0;
        IDirect3DTexture8* texture = nullptr;
    } actionImage;
    IDirect3DDevice8* device = nullptr;
    DWORD savedState = 0;

    static std::uintptr_t Pointer(std::uintptr_t owner, unsigned offset) {
        std::uintptr_t value = 0;
        if (owner)
            H2StockHudArt::Read(reinterpret_cast<const void*>(owner + offset), &value, sizeof value);
        return value;
    }
    static void Wide(const char* label, wchar_t (&title)[128]) {
        if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, label, -1, title, 128))
            MultiByteToWideChar(CP_ACP, 0, label, -1, title, 128);
    }
    void Begin(std::uint64_t pairId, unsigned eyeId) {
        if (pair == pairId && eye == eyeId)
            return;
        cards = {};
        actions.active = false;
        pair = pairId;
        eye = eyeId;
    }
    bool QueueActions(std::uint64_t pairId, unsigned eyeId, std::uintptr_t display,
                      const H2UIData::ActionList& list, NativeCameraMath::Vec3 anchor, const float* fov,
                      bool expanded) {
        if (!pairId || eyeId > 1)
            return false;
        FullActionLayout layout;
        H2StockHudArt::Font font;
        if (!font.Load(Pointer(display, 0x7e)) ||
            !layout.Configure(anchor, fov, expanded ? list.state.count : 1))
            return false;
        const auto bounds = layout.bounds;
        const float tl[]{bounds.left, bounds.top, anchor.z}, br[]{bounds.right, bounds.bottom, anchor.z};
        float a[2]{}, b[2]{};
        if (!H2CameraMath::ProjectPoint(fov, tl, a) || !H2CameraMath::ProjectPoint(fov, br, b))
            return false;
        Begin(pairId, eyeId);
        auto shown = list;
        if (!expanded) {
            shown.state.selected = 128;
            shown.state.count = 1;
        }
        actions = {shown,    font, layout, {a[0] + .5f, b[0] + .5f, b[1] + .5f, a[1] + .5f, true},
                   anchor.z, true};
        return true;
    }
    bool Queue(std::uint64_t pairId, unsigned eyeId, unsigned slot, NativeCameraMath::Vec3 anchor,
               const float* fov, const Caption& caption, std::uintptr_t hud) {
        if (!pairId || eyeId > 1 || slot >= cards.size() || !caption.name[0] || !hud)
            return false;
        Begin(pairId, eyeId);
        const bool buttonOnly = slot == ActionButton;
        const int title = buttonOnly ? WeaponCard::PlateHeight : WeaponCard::TitleWidth;
        H2WristHud::WeaponCard layout;
        if (!layout.Configure(anchor, fov, H2WristHud::ActionRowHeight, title, caption.HasAmmo()))
            return false;
        if (slot == 0 && actions.active) {
            const float menuLeft = actions.layout.bounds.left / actions.depth;
            layout.PlaceBefore((menuLeft - .014f) * anchor.z, -.94f * fov[0] * anchor.z);
        }
        Rect bounds = layout.name;
        bounds.Include(layout.total);
        const float unit = layout.name.Height() / WeaponCard::PlateHeight;
        const float rasterWidth = bounds.Width() / unit + 2.f * WeaponCard::SidePadding;
        bounds.left -= WeaponCard::SidePadding * unit;
        bounds.right += WeaponCard::SidePadding * unit;
        bounds.top += WeaponCard::TopPadding * unit;
        bounds.bottom = bounds.top - height * unit;
        const float tl[]{bounds.left, bounds.top, anchor.z}, br[]{bounds.right, bounds.bottom, anchor.z};
        float a[2]{}, b[2]{};
        if (!H2CameraMath::ProjectPoint(fov, tl, a) || !H2CameraMath::ProjectPoint(fov, br, b))
            return false;
        cards[slot] = {caption, hud,  a[0] + .5f, b[0] + .5f, a[1] + .5f, b[1] + .5f, rasterWidth / width,
                       title,   true, buttonOnly};
        return true;
    }
    void LoseDevice() {
        for (auto& image : images) {
            if (image.texture)
                image.texture->Release();
            image = {};
        }
        if (actionImage.texture)
            actionImage.texture->Release();
        actionImage = {};
        if (device && savedState)
            device->DeleteStateBlock(savedState);
        device = nullptr;
        savedState = 0;
    }
    static bool Raster(const Card& entry, IDirect3DTexture8* texture) {
        const auto& card = entry.caption;
        const auto display = Pointer(entry.hud, 0x621); // original WeaponDisplay
        H2StockHudArt::Font titleFont, reserveFont, loadedFont;
        const bool ammo = card.HasAmmo();
        if (!titleFont.Load(Pointer(display, 0xfa)) || (ammo && (!reserveFont.Load(Pointer(display, 0xfe)) ||
                                                                 !loadedFont.Load(Pointer(display, 0x102)))))
            return false;
        std::array<H2StockHudArt::Pixel, width * height> canvas{};
        auto* pixels = canvas.data();
        wchar_t title[128]{}, loaded[24]{}, reserve[16]{};
        Wide(card.name.data(), title);
        const int titleWidth = entry.titleWidth;
        constexpr int inset = WeaponCard::SidePadding, y = WeaponCard::TopPadding,
                      h = WeaponCard::PlateHeight;
        const int x = inset;
        const int counter = x + titleWidth + WeaponCard::ColumnGap;
        constexpr int counterWidth = WeaponCard::CounterWidth, lower = y + WeaponCard::SecondRow;
        H2StockHudArt::Plate(pixels, width, x, y, titleWidth, h);
        if (!titleFont.Text(pixels, width, x, y, titleWidth, h, 23, title,
                            entry.buttonOnly ? H2StockHudArt::Font::Align::Center
                                             : H2StockHudArt::Font::Align::Right))
            return false;
        if (ammo) {
            std::swprintf(loaded, 24, L"%d", card.loaded);
            std::swprintf(reserve, 16, L"%d", card.reserve);
            H2StockHudArt::Plate(pixels, width, counter, y, counterWidth, h);
            H2StockHudArt::Plate(pixels, width, counter, lower, counterWidth, h);
            H2StockHudArt::Cartridge(pixels, width, counter + counterWidth - 5, WeaponCard::CartridgeTop,
                                     WeaponCard::CartridgeHeight, card.cartridge);
            if (!reserveFont.Text(pixels, width, counter, y, counterWidth, h, 25, reserve) ||
                !loadedFont.Text(pixels, width, counter, lower, counterWidth, h, 25, loaded))
                return false;
        }
        D3DLOCKED_RECT lock{};
        if (FAILED(texture->LockRect(0, &lock, nullptr, 0)))
            return false;
        for (unsigned row = 0; row < height; ++row)
            std::memcpy(static_cast<unsigned char*>(lock.pBits) + row * lock.Pitch, pixels + row * width,
                        width * sizeof(*pixels));
        texture->UnlockRect(0);
        return true;
    }
    bool PrepareActions(IDirect3DDevice8* target) {
        if (!actions.active)
            return false;
        auto& cached = actionImage;
        const auto& layout = actions.layout;
        const auto& state = actions.list.state;
        if (cached.texture && cached.serial == actions.list.serial && cached.selected == state.selected &&
            cached.columns == layout.columns && cached.glyphs == actions.font.glyphs)
            return true;
        const auto powerOfTwo = [](unsigned size) {
            unsigned result = 1;
            while (result < size)
                result *= 2;
            return result;
        };
        const auto w = powerOfTwo(layout.width), h = powerOfTwo(layout.height);
        if (!cached.texture || cached.width != w || cached.height != h) {
            if (cached.texture)
                cached.texture->Release();
            cached = {};
            if (FAILED(target->CreateTexture(w, h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &cached.texture)))
                return false;
            cached.width = w;
            cached.height = h;
        }
        std::vector<H2StockHudArt::Pixel> canvas(w * h);
        const auto& font = actions.font;
        using Align = H2StockHudArt::Font::Align;
        constexpr int row = FullActionLayout::rowHeight, badge = FullActionLayout::badgeWidth,
                      column = FullActionLayout::columnWidth;
        if (!H2StockHudArt::Plate(canvas.data(), w, 0, 0, badge, row) ||
            !font.Text(canvas.data(), w, 0, 0, badge, row, 23, L"Y", Align::Center))
            return false;
        for (unsigned i = 0; i < state.count; ++i) {
            const int x = layout.X(i), y = layout.Y(i);
            const bool selected = i == state.selected;
            if (!H2StockHudArt::Plate(canvas.data(), w, x, y, column, row))
                return false;
            if (selected)
                for (int dy = 3; dy < row - 3; ++dy)
                    for (int dx = 3; dx < column - 3; ++dx) {
                        auto& pixel = canvas[(y + dy) * w + x + dx];
                        pixel = H2StockHudArt::Blend(pixel, 0xBC202832u);
                    }
            wchar_t title[128]{};
            Wide(actions.list.entries[i].caption, title);
            if (!font.Text(canvas.data(), w, x, y, column, row, 23, title, Align::Left,
                           selected ? 0xffffffu : 0u))
                return false;
        }
        D3DLOCKED_RECT lock{};
        if (FAILED(cached.texture->LockRect(0, &lock, nullptr, 0)))
            return false;
        for (unsigned row = 0; row < h; ++row)
            std::memcpy(static_cast<unsigned char*>(lock.pBits) + row * lock.Pitch, canvas.data() + row * w,
                        w * sizeof(canvas[0]));
        cached.texture->UnlockRect(0);
        cached.serial = actions.list.serial;
        cached.selected = state.selected;
        cached.columns = layout.columns;
        cached.glyphs = font.glyphs;
        return true;
    }
    void Draw(IDirect3DDevice8* target, std::uint64_t finishedPair, unsigned finishedEye) {
        if (!target || finishedPair != pair || finishedEye != eye)
            return;
        if (target != device) {
            LoseDevice();
            device = target;
        }
        const auto pending = cards;
        cards = {};
        const bool drawActions = PrepareActions(target);
        actions.active = false;
        bool any = drawActions;
        for (unsigned slot = 0; slot < pending.size(); ++slot) {
            if (!pending[slot].active)
                continue;
            auto& image = images[slot];
            const auto& caption = pending[slot].caption;
            if (!image.texture && FAILED(target->CreateTexture(width, height, 1, 0, D3DFMT_A8R8G8B8,
                                                               D3DPOOL_MANAGED, &image.texture)))
                continue;
            if (image.hud != pending[slot].hud || image.painted.name != caption.name ||
                image.painted.loaded != caption.loaded || image.painted.reserve != caption.reserve ||
                image.painted.cartridge != caption.cartridge) {
                if (!Raster(pending[slot], image.texture))
                    continue;
                image.painted = caption;
                image.hud = pending[slot].hud;
            }
            any = true;
        }
        if (!any)
            return;
        D3DVIEWPORT8 viewport{};
        if (FAILED(target->GetViewport(&viewport)) || !viewport.Width || !viewport.Height)
            return;
        const auto state = savedState ? target->CaptureStateBlock(savedState)
                                      : target->CreateStateBlock(D3DSBT_ALL, &savedState);
        if (FAILED(state))
            return;
        const bool scene = SUCCEEDED(target->BeginScene());
        target->SetRenderState(D3DRS_ZENABLE, FALSE);
        target->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        target->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        target->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        target->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        target->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        target->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        target->SetRenderState(D3DRS_FOGENABLE, FALSE);
        target->SetRenderState(D3DRS_COLORWRITEENABLE, 15);
        target->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        target->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        target->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        target->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        target->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
        target->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
        target->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        target->SetPixelShader(0);
        target->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_TEX1);
        struct Vertex {
            float x, y, z, rhw, u, v;
        };
        const auto draw = [&](IDirect3DTexture8* texture, float left, float right, float top, float bottom,
                              float u, float v) {
            const float l = viewport.X + viewport.Width * left - .5f,
                        r = viewport.X + viewport.Width * right - .5f;
            const float t = viewport.Y + viewport.Height * top - .5f,
                        b = viewport.Y + viewport.Height * bottom - .5f;
            const Vertex quad[] = {
                {l, t, 0, 1, 0, 0}, {r, t, 0, 1, u, 0}, {l, b, 0, 1, 0, v}, {r, b, 0, 1, u, v}};
            target->SetTexture(0, texture);
            target->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex));
        };
        for (unsigned slot = 0; slot < pending.size(); ++slot) {
            const auto& card = pending[slot];
            const auto& image = images[slot];
            if (!card.active || !image.texture || image.hud != card.hud ||
                image.painted.name != card.caption.name || image.painted.loaded != card.caption.loaded ||
                image.painted.reserve != card.caption.reserve ||
                image.painted.cartridge != card.caption.cartridge)
                continue;
            draw(image.texture, card.left, card.right, card.top, card.bottom, card.rightUv, 1.f);
        }
        if (drawActions)
            draw(actionImage.texture, actions.screen.left, actions.screen.right, actions.screen.top,
                 actions.screen.bottom, static_cast<float>(actions.layout.width) / actionImage.width,
                 static_cast<float>(actions.layout.height) / actionImage.height);
        if (scene)
            target->EndScene();
        target->ApplyStateBlock(savedState);
    }
};
} // namespace H2WeaponHud
