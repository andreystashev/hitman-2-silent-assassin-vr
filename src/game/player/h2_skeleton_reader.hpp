#pragma once
#include <windows.h>
#include "h2_skeleton.hpp"

namespace H2Skeleton {
// Read the authored table in one transfer. The generic skeleton loader
// falls back to individual definitions if the full range cannot be read.
struct ProcessReader {
    template <class T> bool operator()(std::uintptr_t at, T& value) const {
        SIZE_T got = 0;
        return at &&
               ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(at), &value,
                                 sizeof(value), &got) &&
               got == sizeof(value);
    }
    bool ReadDefinitions(std::uintptr_t at, Definition* definitions, unsigned count) const {
        if (!at || count < 2 || count > MaximumBones)
            return false;
        const SIZE_T size = count * sizeof(*definitions);
        SIZE_T got = 0;
        return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(at), definitions, size,
                                 &got) &&
               got == size;
    }
};
} // namespace H2Skeleton
