/* This file is part of the dynarmic project.
 * SPDX-License-Identifier: 0BSD
 */

#pragma once

#include <array>
#include <bit>

#include <mcl/stdint.hpp>

#include "dynarmic/ir/basic_block.h"

namespace Dynarmic::Backend {

/// Runs whole groups of a matched restoring division loop. Returns their
/// ticks, or zero without changing state when the loop has to run normally.
/// On success it writes the guest's NZCV flags in ARM format.
inline u64 TryRestoringDivision(std::array<u32, 16>& regs, u32& nzcv, s64 budget, u32 operands) {
    constexpr u32 cost = IR::A32RestoringDivision::instruction_count;
    if (budget < cost) {
        return 0;
    }
    auto& remainder = regs[operands & 15];
    auto& divisor = regs[(operands >> 4) & 15];
    auto& place = regs[(operands >> 8) & 15];
    auto& quotient = regs[operands >> 12];

    // The usual division invariant aligns the scaled divisor with the
    // one-bit place. Other incoming states execute the original block.
    if (!std::has_single_bit(place) || (divisor & (place - 1)) != 0 || divisor == 0) {
        return 0;
    }
    const u32 position = std::countr_zero(place);
    const u32 unit = divisor >> position;
    const u32 digit = remainder / unit;
    if (digit > ((place - 1) << 1 | 1)) {
        return 0;
    }

    u32 rest = remainder - digit * unit;
    const u32 last_bit = rest != 0 ? 0 : digit == 0 ? position : std::countr_zero(digit);
    const u32 groups = (position - last_bit) / 4 + 1;
    const u32 ticks = groups * cost;
    if (budget < ticks) {
        return 0;
    }

    const u32 discarded = (groups - 1) * 4;
    divisor >>= discarded;
    place >>= discarded;
    quotient |= digit;

    if (rest != 0) {
        // In a partial final group the remaining comparisons can reduce
        // the remainder even after the shifted place becomes zero.
        for (u32 shift = position % 4 + 1; shift != 4; ++shift) {
            const u32 part = divisor >> shift;
            if (rest >= part) {
                rest -= part;
            }
        }
    }
    remainder = rest;
    constexpr u32 zero = 1 << 30;
    constexpr u32 carry = 1 << 29;
    nzcv = zero;
    if (rest == 0) {
        nzcv |= carry;
    } else {
        if (place & 8) {
            nzcv |= carry;
        }
        place = 0;
    }
    return ticks;
}

}  // namespace Dynarmic::Backend
