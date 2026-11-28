#pragma once
#include <cstdint>

namespace pmm {
constexpr bool excluded(unsigned channel, unsigned note) noexcept
{
    if (channel != 9) return false;
    switch (note) {
        case 76: case 77: case 66: case 65: case 83: case 58:
            return true;
        default: return false;
    }
}

// v0.1 deliberately does not transform messages or touch other channels.
// Note On velocity zero has Note Off semantics. All releases pass, so
// changing the filter during a held note cannot suppress its release.
constexpr bool drop(const std::uint8_t* bytes, int size, bool enabled) noexcept
{
    if (!enabled || size != 3 || (bytes[0] & 0xf0u) != 0x90u
        || bytes[2] == 0) return false;
    return excluded((bytes[0] & 0x0fu) + 1u, bytes[1]);
}
}
