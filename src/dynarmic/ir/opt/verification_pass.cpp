/* This file is part of the dynarmic project.
 * Copyright (c) 2016 MerryMage
 * SPDX-License-Identifier: 0BSD
 */

#include <cstdio>

#include <mcl/assert.hpp>
#include <mcl/stdint.hpp>
#include <tsl/robin_map.h>

#include "dynarmic/ir/basic_block.h"
#include "dynarmic/ir/microinstruction.h"
#include "dynarmic/ir/opcodes.h"
#include "dynarmic/ir/opt/passes.h"
#include "dynarmic/ir/type.h"

namespace Dynarmic::Optimization {

void VerificationPass(const IR::Block& block) {
    tsl::robin_map<const IR::Inst*, size_t> actual_uses;
    actual_uses.reserve(block.size());
    for (const auto& inst : block) {
        const auto count = inst.NumArgs();
        for (size_t i = 0; i < count; ++i) {
            const auto arg = inst.GetArg(i);
            const IR::Type t1 = arg.GetType();
            const IR::Type t2 = IR::GetArgTypeOf(inst.GetOpcode(), i);
            if (!IR::AreTypesCompatible(t1, t2)) {
                std::puts(IR::DumpBlock(block).c_str());
                ASSERT_FALSE("above block failed validation");
            }
            if (!arg.IsImmediate()) {
                actual_uses[arg.GetInst()]++;
            }
        }
    }

    for (const auto& pair : actual_uses) {
        ASSERT(pair.first->UseCount() == pair.second);
    }
}

}  // namespace Dynarmic::Optimization
