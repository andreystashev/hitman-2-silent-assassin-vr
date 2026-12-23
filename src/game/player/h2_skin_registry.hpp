#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

// Tracks only proven player records within the renderer's current palette
// batch. Every actor's allocation invalidates overlapping owned records; an
// unreadable allocation revokes the batch rather than trusting stale data.
namespace H2SkinRegistry {
template <class Record, std::size_t Capacity> struct Registry {
    std::array<Record, Capacity> entries{};
    std::size_t used = 0;
    void Clear() { used = 0; }
    static bool Range(std::uintptr_t begin, std::size_t bytes) {
        return begin && bytes && bytes <= std::numeric_limits<std::uintptr_t>::max() - begin;
    }
    void Observe(unsigned index, std::uintptr_t begin, std::size_t bytes, bool valid) {
        if (index == 0)
            Clear();
        // A known zero-bone record writes no palette bytes and consumes no
        // space. A failed read is still unknown and must revoke the batch.
        if (valid && bytes == 0)
            return;
        if (!valid || !Range(begin, bytes)) {
            Clear();
            return;
        }
        const auto end = begin + bytes;
        std::size_t write = 0;
        for (std::size_t i = 0; i < used; ++i) {
            const auto& entry = entries[i];
            if (!Range(entry.data, entry.bytes))
                continue;
            if (begin < entry.data + entry.bytes && entry.data < end)
                continue;
            if (write != i)
                entries[write] = entry;
            ++write;
        }
        used = write;
    }
    bool Add(const Record& entry) {
        if (!entry.draw || !Range(entry.data, entry.bytes) || used >= Capacity) {
            Clear();
            return false;
        }
        for (std::size_t i = 0; i < used; ++i)
            if (entries[i].draw == entry.draw) {
                Clear();
                return false;
            }
        entries[used++] = entry;
        return true;
    }
    const Record* FindDraw(std::uintptr_t draw) const {
        for (std::size_t i = 0; i < used; ++i)
            if (entries[i].draw == draw)
                return &entries[i];
        return nullptr;
    }
    const Record* FindRange(std::uintptr_t begin, std::size_t bytes) const {
        if (!Range(begin, bytes))
            return nullptr;
        const Record* found = nullptr;
        for (std::size_t i = 0; i < used; ++i) {
            const auto& entry = entries[i];
            if (begin >= entry.data && begin - entry.data < entry.bytes &&
                bytes <= entry.bytes - (begin - entry.data)) {
                if (found)
                    return nullptr;
                found = &entry;
            }
        }
        return found;
    }
};
} // namespace H2SkinRegistry
