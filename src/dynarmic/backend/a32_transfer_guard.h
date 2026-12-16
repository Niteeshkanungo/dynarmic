/* This file is part of the dynarmic project.
 * SPDX-License-Identifier: 0BSD
 */

#pragma once

#include <bit>
#include <cstdint>
#include <optional>

#include <mcl/stdint.hpp>

namespace Dynarmic::Backend {

/// The bytes an A32 load or store word touches, relative to its base
/// register, for the embedder's transfer guard.
struct GuardSpan {
    s32 offset;
    u32 length;
    bool write;
};

inline std::optional<GuardSpan> DecodeGuardSpan(u32 word) {
    const auto major = (word >> 25) & 7;
    const bool pre = (word & (1 << 24)) != 0;
    const bool up = (word & (1 << 23)) != 0;
    const bool data = (word & (1 << 22)) != 0;
    const bool load = (word & (1 << 20)) != 0;
    if (major == 4) {
        const auto length = 4 * std::popcount(word & 0xffffu);
        return GuardSpan{up ? 4 * pre : -length + 4 * !pre, static_cast<u32>(length), !load};
    }
    const bool extra = major <= 1;
    const bool double_word = extra && (word & 0x0e1000d0) == 0x000000d0;
    const auto length = extra ? (double_word ? 8u : (word & 0x60) == 0x40 ? 1u : 2u) : data ? 1u : 4u;
    const bool writes = !load && !(extra && (word & 0x0e1000f0) == 0x000000d0);
    if (!pre) {
        return GuardSpan{0, length, writes};
    }
    if (extra ? !data : (word & (1 << 25)) != 0) {
        return std::nullopt;
    }
    const s32 offset = extra ? ((word >> 4) & 0xf0) | (word & 15) : word & 4095;
    return GuardSpan{up ? offset : -offset, length, writes};
}

}  // namespace Dynarmic::Backend
