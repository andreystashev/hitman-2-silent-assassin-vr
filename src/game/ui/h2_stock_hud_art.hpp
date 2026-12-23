#pragma once
#include <windows.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>
#include "MinHook.h"

namespace H2StockHudArt {
// The game gives RenderD3D the original HUD textures while loading the scene.
// Keep the named plates, ammunition images and font atlases from that input, without
// shipping a parallel set of game assets or changing the texture loader.
inline constexpr std::uint32_t paletted = 0x50414c4e, abgr = 0x52474241;
using Pixel = std::uint32_t;
struct Art {
    std::array<std::array<Pixel, 16>, 9> background{}, border{};
    std::array<std::array<Pixel, 1024>, 22> ammo{};
    unsigned backs = 0, borders = 0, rounds = 0;
};
inline Art art;
inline constexpr int fontSide = 128;
using FontAtlas = std::array<unsigned char, fontSide * fontSide>;
inline std::unordered_map<unsigned, FontAtlas> fontAtlases;
inline SRWLOCK artLock = SRWLOCK_INIT;
using ReadTexture = const unsigned char*(__thiscall*)(void*, const unsigned char*);
inline ReadTexture original = nullptr;

inline bool Read(const void* from, void* to, std::size_t count) {
    SIZE_T read = 0;
    return from && ReadProcessMemory(GetCurrentProcess(), from, to, count, &read) && read == count;
}
inline unsigned Int(const unsigned char* bytes) {
    unsigned result = 0;
    std::memcpy(&result, bytes, sizeof result);
    return result;
}
inline Pixel Rgba(const unsigned char* rgba) {
    return Pixel(rgba[3]) << 24 | Pixel(rgba[0]) << 16 | Pixel(rgba[1]) << 8 | Pixel(rgba[2]);
}
template <std::size_t N, class Decode>
bool Palette(const unsigned char* body, std::array<unsigned char, N>& indices, Decode decode) {
    unsigned size = 0, entries = 0;
    unsigned char palette[1024];
    if (!Read(body, &size, 4) || size != N || !Read(body + 4, indices.data(), N) ||
        !Read(body + 4 + N, &entries, 4) || !entries || entries > 256 ||
        !Read(body + 8 + N, palette, entries * 4))
        return false;
    for (unsigned i = 0; i < N; ++i) {
        if (indices[i] >= entries)
            return false;
        decode(i, palette + indices[i] * 4);
    }
    return true;
}
inline bool Texture(const unsigned char* data) {
    unsigned char header[32]{};
    if (!Read(data, header, sizeof header))
        return false;
    const unsigned type = Int(header), size = Int(header + 8);
    const bool font = type == paletted && size == 0x00800080u;
    if (!font && (type != paletted || size != 0x00040004u) && (type != abgr || size != 0x00400010u))
        return false;
    char name[64]{};
    if (!Read(data + 28, name, sizeof name) || !std::memchr(name, 0, sizeof name))
        return false;
    const auto* body = data + 28 + std::strlen(name) + 1;
    if (font) {
        if (std::strncmp(name, "Fonts\\", 6))
            return false;
        FontAtlas indices, alpha;
        if (!Palette(body, indices, [&](unsigned i, const unsigned char* rgba) { alpha[i] = rgba[3]; }))
            return false;
        AcquireSRWLockExclusive(&artLock);
        fontAtlases[Int(header + 4) & 0x7ffu] = alpha;
        ReleaseSRWLockExclusive(&artLock);
        return true;
    }
    if (type == paletted) {
        const bool fill = !std::strncmp(name, "BackLight_", 10), edge = !std::strncmp(name, "Border_", 7);
        if (!fill && !edge)
            return false;
        const auto* suffix = name + (fill ? 10 : 7);
        if (suffix[0] < '1' || suffix[0] > '9' || std::strcmp(suffix + 1, "#0"))
            return false;
        const unsigned slot = suffix[0] - '1';
        std::array<unsigned char, 16> indices;
        std::array<Pixel, 16> decoded{};
        if (!Palette(body, indices, [&](unsigned i, const unsigned char* rgba) { decoded[i] = Rgba(rgba); }))
            return false;
        AcquireSRWLockExclusive(&artLock);
        if (fill) {
            art.background[slot] = decoded;
            art.backs |= 1u << slot;
        } else {
            art.border[slot] = decoded;
            art.borders |= 1u << slot;
        }
        ReleaseSRWLockExclusive(&artLock);
        return true;
    }
    if (std::strlen(name) != 13 || std::strncmp(name, "Ammo_01a_00", 11) || name[11] < '0' ||
        name[11] > '2' || name[12] < '0' || name[12] > '9')
        return false;
    const unsigned slot = (name[11] - '0') * 10 + name[12] - '0';
    unsigned char bytes[4100];
    if (slot >= 22 || !Read(body, bytes, sizeof bytes) || Int(bytes) != 4096)
        return false;
    AcquireSRWLockExclusive(&artLock);
    for (unsigned i = 0; i < art.ammo[slot].size(); ++i) {
        const Pixel pixel = Rgba(bytes + 4 + 4 * i);
        // The coloured underlay has a black key. The second texture carries
        // the translucent dark outline and remains valid with a black RGB.
        art.ammo[slot][i] = !(slot & 1u) && !(pixel & 0xffffffu) ? 0 : pixel;
    }
    art.rounds |= 1u << slot;
    ReleaseSRWLockExclusive(&artLock);
    return true;
}
inline const unsigned char* __fastcall ReadTextureHook(void* self, void*, const unsigned char* data) {
    Texture(data);
    return original(self, data);
}
inline bool Install(HMODULE renderer) {
    if (!renderer || original)
        return original != nullptr;
    const auto base = reinterpret_cast<std::uintptr_t>(renderer);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(renderer);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || dos->e_lfanew > 0x100000)
        return false;
    const auto* pe = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
    if (pe->Signature != IMAGE_NT_SIGNATURE || pe->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC)
        return false;
    const auto* section = IMAGE_FIRST_SECTION(pe);
    constexpr unsigned char expected[] = {0x51, 0x53, 0x8b, 0x5c, 0x24, 0x0c, 0x8b, 0x03,
                                          0x55, 0x56, 0x8b, 0xf1, 0x8b, 0x4e, 0x04, 0x83,
                                          0xc3, 0x04, 0x3b, 0xc1, 0x57, 0x74, 0x10};
    void* found = nullptr;
    for (unsigned i = 0; i < pe->FileHeader.NumberOfSections; ++i) {
        const auto& entry = section[i];
        if (!(entry.Characteristics & IMAGE_SCN_MEM_EXECUTE) || entry.Misc.VirtualSize < sizeof expected ||
            entry.VirtualAddress >= pe->OptionalHeader.SizeOfImage ||
            entry.Misc.VirtualSize > pe->OptionalHeader.SizeOfImage - entry.VirtualAddress)
            continue;
        auto* bytes = reinterpret_cast<unsigned char*>(base + entry.VirtualAddress);
        for (unsigned j = 0; j <= entry.Misc.VirtualSize - sizeof expected; ++j) {
            if (bytes[j] != expected[0] || std::memcmp(bytes + j, expected, sizeof expected))
                continue;
            if (found)
                return false;
            found = bytes + j;
        }
    }
    if (!found || MH_CreateHook(found, reinterpret_cast<void*>(&ReadTextureHook),
                                reinterpret_cast<void**>(&original)) != MH_OK)
        return false;
    if (MH_EnableHook(found) == MH_OK)
        return true;
    MH_RemoveHook(found);
    original = nullptr;
    return false;
}

inline bool Ready() {
    AcquireSRWLockShared(&artLock);
    const bool ready =
        art.backs == 0x1ff && art.borders == 0x1ff && art.rounds == 0x3fffff && !fontAtlases.empty();
    ReleaseSRWLockShared(&artLock);
    return ready;
}
inline Pixel Blend(Pixel base, Pixel over) {
    const unsigned alpha = over >> 24;
    if (!alpha)
        return base;
    if (alpha == 255 || !(base >> 24))
        return over;
    const unsigned under = (base >> 24) * (255 - alpha) / 255, total = alpha + under;
    Pixel result = total << 24;
    for (unsigned shift : {0u, 8u, 16u})
        result |= ((alpha * ((over >> shift) & 255) + under * ((base >> shift) & 255)) / total) << shift;
    return result;
}
struct Glyph {
    std::uint32_t code, material;
    unsigned char left, top, right, bottom, width, height;
    std::int8_t bearingX, bearingY, advance, lineHeight;
    unsigned char padding[2];
};
static_assert(sizeof(Glyph) == 20);
struct Font {
    enum class Align { Right, Center, Left };
    std::uintptr_t glyphs = 0;
    unsigned count = 0;

    bool Load(std::uintptr_t widget) {
        const auto field = [](std::uintptr_t object, unsigned offset, auto& value) {
            return object && Read(reinterpret_cast<const void*>(object + offset), &value, sizeof value);
        };
        std::uintptr_t font = 0, metrics = 0;
        // ZText's ZTTFont contains the sorted glyph metrics and atlas material handles.
        return field(widget, 0x120, font) && field(font, 0x9c, metrics) && field(font, 0xa0, glyphs) &&
               field(metrics, 8, count) && glyphs && count > 0 && count <= 4096;
    }
    struct Placed {
        Glyph glyph;
        int left;
    };
    struct Line {
        std::array<Placed, 128> placed{};
        int left = 0, right = 0, top = 0, bottom = 0;
        unsigned used = 0;
        int Width() const { return right - left; }
        int Height() const { return bottom - top; }
    };
    Line Layout(const wchar_t* label) const {
        Line line;
        std::vector<Glyph> table(count);
        if (!Read(reinterpret_cast<const void*>(glyphs), table.data(), table.size() * sizeof(Glyph)))
            return line;
        const auto find = [&](std::uint32_t code) {
            const auto glyph = std::lower_bound(table.begin(), table.end(), code,
                                                [](const Glyph& g, std::uint32_t c) { return g.code < c; });
            return glyph != table.end() && glyph->code == code ? &*glyph : nullptr;
        };
        int pen = 0;
        for (; *label && line.used < line.placed.size(); ++label) {
            auto* glyph = find(*label);
            if (!glyph)
                glyph = find(L'?');
            if (!glyph)
                continue;
            if (glyph->width && glyph->height) {
                const int gx = pen + glyph->bearingX, gy = glyph->bearingY;
                if (!line.used) {
                    line.left = gx;
                    line.right = gx;
                    line.top = gy;
                    line.bottom = gy;
                }
                line.left = std::min(line.left, gx);
                line.right = std::max(line.right, gx + glyph->width);
                line.top = std::min(line.top, gy);
                line.bottom = std::max(line.bottom, gy + glyph->height);
                line.placed[line.used++] = {*glyph, gx};
            }
            pen += glyph->advance;
        }
        return line;
    }
    bool Text(Pixel* canvas, unsigned stride, int x, int y, int w, int h, int inkHeight, const wchar_t* label,
              Align align = Align::Right, Pixel rgb = 0) const {
        const auto line = Layout(label);
        if (!line.used || w < 17 || h < inkHeight)
            return false;
        const float scale = std::min(float(w - 16) / line.Width(), float(inkHeight) / line.Height());
        float rightMargin = 8.f;
        if (align == Align::Center)
            rightMargin = (w - line.Width() * scale) * .5f;
        else if (align == Align::Left)
            rightMargin = w - line.Width() * scale - 8.f;
        const float originX = x + w - rightMargin - line.right * scale,
                    originY = y + (h - line.Height() * scale) * .5f - line.top * scale;
        bool painted = false;
        AcquireSRWLockShared(&artLock);
        for (unsigned i = 0; i < line.used; ++i) {
            const auto& g = line.placed[i].glyph;
            const auto atlas = fontAtlases.find(g.material & 0x7ffu);
            // The texture coordinates in the original font are signed bytes biased by 128.
            const int u = g.left ^ 0x80, v = g.top ^ 0x80;
            if (atlas == fontAtlases.end() || u + g.width > fontSide || v + g.height > fontSide)
                continue;
            const float l = originX + line.placed[i].left * scale, t = originY + g.bearingY * scale;
            const int x0 = std::max(x, int(std::floor(l))),
                      x1 = std::min(x + w, int(std::ceil(l + g.width * scale)));
            const int y0 = std::max(y, int(std::floor(t))),
                      y1 = std::min(y + h, int(std::ceil(t + g.height * scale)));
            const auto sample = [&](int col, int row) {
                return col >= 0 && row >= 0 && col < g.width && row < g.height
                           ? atlas->second[(v + row) * fontSide + u + col]
                           : 0;
            };
            for (int row = y0; row < y1; ++row)
                for (int col = x0; col < x1; ++col) {
                    const float sx = (col + .5f - l) / scale - .5f, sy = (row + .5f - t) / scale - .5f;
                    const int ix = int(std::floor(sx)), iy = int(std::floor(sy));
                    const float fx = sx - ix, fy = sy - iy;
                    const float a = sample(ix, iy) * (1 - fx) + sample(ix + 1, iy) * fx;
                    const float b = sample(ix, iy + 1) * (1 - fx) + sample(ix + 1, iy + 1) * fx;
                    auto& pixel = canvas[row * stride + col];
                    pixel = Blend(pixel, (Pixel(a * (1 - fy) + b * fy + .5f) << 24) | (rgb & 0xffffffu));
                }
            painted = true;
        }
        ReleaseSRWLockShared(&artLock);
        return painted;
    }
};
inline bool Plate(Pixel* canvas, unsigned stride, int x, int y, int w, int h) {
    if (w < 8 || h < 8)
        return false;
    AcquireSRWLockShared(&artLock);
    if (art.backs != 0x1ff || art.borders != 0x1ff) {
        ReleaseSRWLockShared(&artLock);
        return false;
    }
    // H2 numbers tiles clockwise around the edge before the centre tile.
    constexpr unsigned order[3][3] = {{1, 6, 2}, {5, 8, 7}, {0, 4, 3}};
    const int side = std::max(4, h / 5);
    const auto cell = [side](int p, int length, int& sample) {
        if (p < side) {
            sample = p * 4 / side;
            return 0;
        }
        if (p >= length - side) {
            sample = (p - length + side) * 4 / side;
            return 2;
        }
        sample = (p - side) * 4 / (length - 2 * side);
        return 1;
    };
    for (int row = 0; row < h; ++row)
        for (int col = 0; col < w; ++col) {
            int a = 0, b = 0;
            const unsigned iy = cell(row, h, b), ix = cell(col, w, a);
            const unsigned tile = order[iy][ix], point = b * 4 + a;
            canvas[(y + row) * stride + x + col] =
                Blend(art.background[tile][point], art.border[tile][point]);
        }
    ReleaseSRWLockShared(&artLock);
    return true;
}
inline bool Cartridge(Pixel* canvas, unsigned stride, int right, int top, int h, unsigned slot) {
    if (slot >= 22 || (slot & 1u) || h < 1)
        return false;
    AcquireSRWLockShared(&artLock);
    if ((art.rounds & (3u << slot)) != (3u << slot)) {
        ReleaseSRWLockShared(&artLock);
        return false;
    }
    int begin = 64, end = 0, minY = 16, maxY = 0;
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 64; ++x)
            if ((art.ammo[slot][y * 64 + x] | art.ammo[slot + 1][y * 64 + x]) >> 24) {
                begin = std::min(begin, x);
                end = std::max(end, x + 1);
                minY = std::min(minY, y);
                maxY = std::max(maxY, y + 1);
            }
    if (end <= begin || maxY <= minY) {
        ReleaseSRWLockShared(&artLock);
        return false;
    }
    const int w = std::min(93, std::max(1, h * (end - begin) / (maxY - minY)));
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const unsigned source = (minY + y * (maxY - minY) / h) * 64 + begin + x * (end - begin) / w;
            auto& pixel = canvas[(top + y) * stride + right - w + x];
            pixel = Blend(pixel, Blend(art.ammo[slot][source], art.ammo[slot + 1][source]));
        }
    ReleaseSRWLockShared(&artLock);
    return true;
}
} // namespace H2StockHudArt
