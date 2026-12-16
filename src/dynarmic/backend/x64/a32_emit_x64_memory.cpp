/* This file is part of the dynarmic project.
 * Copyright (c) 2022 MerryMage
 * SPDX-License-Identifier: 0BSD
 */

#include <algorithm>
#include <array>
#include <initializer_list>
#include <tuple>
#include <utility>

#include <fmt/format.h>
#include <fmt/ostream.h>
#include <mcl/type_traits/integer_of_size.hpp>
#include <xbyak/xbyak.h>

#include "dynarmic/backend/x64/a32_emit_x64.h"
#include "dynarmic/backend/x64/abi.h"
#include "dynarmic/backend/x64/devirtualize.h"
#include "dynarmic/backend/x64/emit_x64_memory.h"
#include "dynarmic/backend/x64/exclusive_monitor_friend.h"
#include "dynarmic/backend/x64/perf_map.h"
#include "dynarmic/backend/x64/stack_layout.h"
#include "dynarmic/common/x64_disassemble.h"
#include "dynarmic/interface/exclusive_monitor.h"

namespace Dynarmic::Backend::X64 {

using namespace Xbyak::util;

void A32EmitX64::GenFastmemFallbacks() {
    const std::initializer_list<int> idxes{0, 1, 2, 3, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14};
    const std::array<std::pair<size_t, ArgCallback>, 4> read_callbacks{{
        {8, Devirtualize<&A32::UserCallbacks::MemoryRead8>(conf.callbacks)},
        {16, Devirtualize<&A32::UserCallbacks::MemoryRead16>(conf.callbacks)},
        {32, Devirtualize<&A32::UserCallbacks::MemoryRead32>(conf.callbacks)},
        {64, Devirtualize<&A32::UserCallbacks::MemoryRead64>(conf.callbacks)},
    }};
    const std::array<std::pair<size_t, ArgCallback>, 4> write_callbacks{{
        {8, Devirtualize<&A32::UserCallbacks::MemoryWrite8>(conf.callbacks)},
        {16, Devirtualize<&A32::UserCallbacks::MemoryWrite16>(conf.callbacks)},
        {32, Devirtualize<&A32::UserCallbacks::MemoryWrite32>(conf.callbacks)},
        {64, Devirtualize<&A32::UserCallbacks::MemoryWrite64>(conf.callbacks)},
    }};
    const std::array<std::pair<size_t, ArgCallback>, 4> exclusive_write_callbacks{{
        {8, Devirtualize<&A32::UserCallbacks::MemoryWriteExclusive8>(conf.callbacks)},
        {16, Devirtualize<&A32::UserCallbacks::MemoryWriteExclusive16>(conf.callbacks)},
        {32, Devirtualize<&A32::UserCallbacks::MemoryWriteExclusive32>(conf.callbacks)},
        {64, Devirtualize<&A32::UserCallbacks::MemoryWriteExclusive64>(conf.callbacks)},
    }};

    for (bool ordered : {false, true}) {
        for (int vaddr_idx : idxes) {
            for (int value_idx : idxes) {
                for (bool scalar : {false, true}) {
                    if (ordered && scalar) {
                        continue;
                    }
                    for (const auto& [bitsize, callback] : read_callbacks) {
                        code.align();
                        (scalar ? scalar_read_fallbacks : read_fallbacks)[std::make_tuple(ordered, bitsize, vaddr_idx, value_idx)] = code.getCurr<void (*)()>();
                        ABI_PushCallerSaveRegistersAndAdjustStackExcept(code, HostLocRegIdx(value_idx), scalar);
                        if (vaddr_idx != code.ABI_PARAM2.getIdx()) {
                            code.mov(code.ABI_PARAM2, Xbyak::Reg64{vaddr_idx});
                        }
                        if (ordered) {
                            code.mfence();
                        }
                        callback.EmitCall(code);
                        if (value_idx != code.ABI_RETURN.getIdx()) {
                            code.mov(Xbyak::Reg64{value_idx}, code.ABI_RETURN);
                        }
                        ABI_PopCallerSaveRegistersAndAdjustStackExcept(code, HostLocRegIdx(value_idx), scalar);
                        code.ZeroExtendFrom(bitsize, Xbyak::Reg64{value_idx});
                        code.ret();
                        PerfMapRegister((scalar ? scalar_read_fallbacks : read_fallbacks)[std::make_tuple(ordered, bitsize, vaddr_idx, value_idx)], code.getCurr(), fmt::format("a32_read_fallback_{}", bitsize));
                    }

                    for (const auto& [bitsize, callback] : write_callbacks) {
                        code.align();
                        (scalar ? scalar_write_fallbacks : write_fallbacks)[std::make_tuple(ordered, bitsize, vaddr_idx, value_idx)] = code.getCurr<void (*)()>();
                        ABI_PushCallerSaveRegistersAndAdjustStackExcept(code, HostLoc::RSP, scalar);
                        if (vaddr_idx == code.ABI_PARAM3.getIdx() && value_idx == code.ABI_PARAM2.getIdx()) {
                            code.xchg(code.ABI_PARAM2, code.ABI_PARAM3);
                        } else if (vaddr_idx == code.ABI_PARAM3.getIdx()) {
                            code.mov(code.ABI_PARAM2, Xbyak::Reg64{vaddr_idx});
                            if (value_idx != code.ABI_PARAM3.getIdx()) {
                                code.mov(code.ABI_PARAM3, Xbyak::Reg64{value_idx});
                            }
                        } else {
                            if (value_idx != code.ABI_PARAM3.getIdx()) {
                                code.mov(code.ABI_PARAM3, Xbyak::Reg64{value_idx});
                            }
                            if (vaddr_idx != code.ABI_PARAM2.getIdx()) {
                                code.mov(code.ABI_PARAM2, Xbyak::Reg64{vaddr_idx});
                            }
                        }
                        code.ZeroExtendFrom(bitsize, code.ABI_PARAM3);
                        callback.EmitCall(code);
                        if (ordered) {
                            code.mfence();
                        }
                        ABI_PopCallerSaveRegistersAndAdjustStackExcept(code, HostLoc::RSP, scalar);
                        code.ret();
                        PerfMapRegister((scalar ? scalar_write_fallbacks : write_fallbacks)[std::make_tuple(ordered, bitsize, vaddr_idx, value_idx)], code.getCurr(), fmt::format("a32_write_fallback_{}", bitsize));
                    }
                }

                for (const auto& [bitsize, callback] : exclusive_write_callbacks) {
                    code.align();
                    exclusive_write_fallbacks[std::make_tuple(ordered, bitsize, vaddr_idx, value_idx)] = code.getCurr<void (*)()>();
                    ABI_PushCallerSaveRegistersAndAdjustStackExcept(code, HostLoc::RAX);
                    if (vaddr_idx == code.ABI_PARAM3.getIdx() && value_idx == code.ABI_PARAM2.getIdx()) {
                        code.xchg(code.ABI_PARAM2, code.ABI_PARAM3);
                    } else if (vaddr_idx == code.ABI_PARAM3.getIdx()) {
                        code.mov(code.ABI_PARAM2, Xbyak::Reg64{vaddr_idx});
                        if (value_idx != code.ABI_PARAM3.getIdx()) {
                            code.mov(code.ABI_PARAM3, Xbyak::Reg64{value_idx});
                        }
                    } else {
                        if (value_idx != code.ABI_PARAM3.getIdx()) {
                            code.mov(code.ABI_PARAM3, Xbyak::Reg64{value_idx});
                        }
                        if (vaddr_idx != code.ABI_PARAM2.getIdx()) {
                            code.mov(code.ABI_PARAM2, Xbyak::Reg64{vaddr_idx});
                        }
                    }
                    code.ZeroExtendFrom(bitsize, code.ABI_PARAM3);
                    code.mov(code.ABI_PARAM4, rax);
                    code.ZeroExtendFrom(bitsize, code.ABI_PARAM4);
                    callback.EmitCall(code);
                    ABI_PopCallerSaveRegistersAndAdjustStackExcept(code, HostLoc::RAX);
                    code.ret();
                    PerfMapRegister(exclusive_write_fallbacks[std::make_tuple(ordered, bitsize, vaddr_idx, value_idx)], code.getCurr(), fmt::format("a32_exclusive_write_fallback_{}", bitsize));
                }
            }
        }
    }

    if (conf.enable_cycle_counting) {
        for (bool ordered : {false, true}) {
            for (int vaddr_idx : idxes) {
                for (int value_idx : idxes) {
                    if (vaddr_idx != value_idx) {
                        GenTimedRead32Fallback(false, ordered, vaddr_idx, value_idx);
                        if (!ordered) {
                            GenTimedRead32Fallback(true, ordered, vaddr_idx, value_idx);
                        }
                    }
                }
            }
        }
    }
}

// The caller passes the access's remaining ticks in the value register.
void A32EmitX64::GenTimedRead32Fallback(bool scalar, bool ordered, int vaddr_idx, int value_idx) {
    const Xbyak::Reg64 vaddr{vaddr_idx};
    const Xbyak::Reg64 ticks{value_idx};
    code.align();
    const auto fn = code.getCurr<void (*)()>();
    (scalar ? scalar_timed_read32_fallbacks : timed_read32_fallbacks)[std::make_tuple(ordered, vaddr_idx, value_idx)] = fn;
    if (ordered) {
        code.mfence();
    }

    if (conf.timed_read32_cache) {
        using Cache = A32::TimedRead32Cache;
        Xbyak::Label miss, divided, unadjusted, hit;
        const std::array<Xbyak::Reg64, 4> saved{rax, rcx, rdx, r11};
        for (const auto& reg : saved) {
            code.push(reg);
        }
        // Parallel move through the stack: rcx = address, r11 = ticks.
        code.push(vaddr);
        code.push(ticks);
        code.pop(r11);
        code.pop(rcx);
        code.mov(rax, mcl::bit_cast<u64>(conf.timed_read32_cache));
        code.cmp(ecx, dword[rax + offsetof(Cache, address)]);
        code.jne(miss, code.T_NEAR);
        code.cmp(r11, qword[rax + offsetof(Cache, remaining_floor)]);
        code.jbe(miss, code.T_NEAR);
        code.mov(rdx, qword[rax + offsetof(Cache, first_descriptor)]);
        code.mov(edx, dword[rdx]);
        code.mov(rcx, qword[rax + offsetof(Cache, second_descriptor)]);
        code.mov(ecx, dword[rcx]);
        code.shl(rcx, 32);
        code.or_(rdx, rcx);
        code.cmp(rdx, qword[rax + offsetof(Cache, expected)]);
        code.jne(miss, code.T_NEAR);

        code.add(qword[rax + offsetof(Cache, count)], 1);
        code.mov(rcx, rax);
        code.mov(rax, qword[rcx + offsetof(Cache, denominator)]);
        code.test(rax, rax);
        code.jz(unadjusted);
        // value - (scaled_origin - ticks * denominator) / numerator, modulo 2^64
        // before the division and 2^32 after it. A zero numerator divides to zero.
        code.imul(rax, r11);
        code.mov(r11, qword[rcx + offsetof(Cache, scaled_origin)]);
        code.sub(r11, rax);
        code.xor_(eax, eax);
        code.mov(rdx, qword[rcx + offsetof(Cache, numerator)]);
        code.test(rdx, rdx);
        code.jz(divided);
        code.mov(rax, r11);
        code.mov(r11, rdx);
        code.xor_(edx, edx);
        code.div(r11);
        code.L(divided);
        code.mov(rdx, qword[rcx + offsetof(Cache, value)]);
        code.sub(edx, eax);
        code.jmp(hit);
        code.L(unadjusted);
        code.mov(edx, dword[rcx + offsetof(Cache, value)]);
        code.L(hit);
        // A saved value register gets the result in its stack slot.
        const auto slot = std::find_if(saved.begin(), saved.end(), [&](const auto& reg) { return reg.getIdx() == value_idx; });
        if (slot != saved.end()) {
            code.mov(qword[rsp + 8 * (saved.end() - 1 - slot)], rdx);
        } else {
            code.mov(ticks, rdx);
        }
        for (auto reg = saved.rbegin(); reg != saved.rend(); ++reg) {
            code.pop(*reg);
        }
        code.ret();

        code.L(miss);
        for (auto reg = saved.rbegin(); reg != saved.rend(); ++reg) {
            code.pop(*reg);
        }
    }

    ABI_PushCallerSaveRegistersAndAdjustStackExcept(code, HostLocRegIdx(value_idx), scalar);
    if (vaddr_idx == code.ABI_PARAM3.getIdx() && value_idx == code.ABI_PARAM2.getIdx()) {
        code.xchg(code.ABI_PARAM2, code.ABI_PARAM3);
    } else if (vaddr_idx == code.ABI_PARAM3.getIdx()) {
        code.mov(code.ABI_PARAM2, vaddr);
        code.mov(code.ABI_PARAM3, ticks);
    } else {
        if (value_idx != code.ABI_PARAM3.getIdx()) {
            code.mov(code.ABI_PARAM3, ticks);
        }
        if (vaddr_idx != code.ABI_PARAM2.getIdx()) {
            code.mov(code.ABI_PARAM2, vaddr);
        }
    }
    Devirtualize<&A32::UserCallbacks::MemoryRead32Timed>(conf.callbacks).EmitCall(code);
    if (value_idx != code.ABI_RETURN.getIdx()) {
        code.mov(ticks, code.ABI_RETURN);
    }
    ABI_PopCallerSaveRegistersAndAdjustStackExcept(code, HostLocRegIdx(value_idx), scalar);
    code.ZeroExtendFrom(32, ticks);
    code.ret();
    PerfMapRegister(fn, code.getCurr(), "a32_timed_read32_fallback");
}

static std::optional<u32> A32AccessPrefix(const A32EmitContext& ctx, const IR::Inst* inst) {
    const A32::LocationDescriptor start{ctx.Location()};
    const A32::LocationDescriptor here{IR::LocationDescriptor{inst->GetArg(0).GetU64()}};
    if (start.SingleStepping()) {
        return std::nullopt;
    }
    if (!start.TFlag()) {
        return (here.PC() - start.PC()) / 4;
    }
    if (here.PC() == start.PC()) {
        return 0;
    }
    if (const auto prefix = ctx.block.ThumbAccessPrefix()) {
        return static_cast<u32>(*prefix);
    }
    return std::nullopt;
}

void A32EmitX64::EmitRecordAccessPosition(A32EmitContext& ctx, IR::Inst* inst) {
    if (!conf.record_access_position || !conf.enable_cycle_counting) {
        return;
    }
    const A32::LocationDescriptor here{IR::LocationDescriptor{inst->GetArg(0).GetU64()}};
    const auto prefix = A32AccessPrefix(ctx, inst);
    code.push(rax);
    if (!prefix) {
        code.mov(rax, ~u64(0));
    } else {
        code.mov(rax, qword[rsp + 8 + ABI_SHADOW_SPACE + offsetof(StackLayout, cycles_remaining)]);
        if (*prefix != 0) {
            code.sub(rax, *prefix);
        }
    }
    code.mov(qword[r15 + offsetof(A32JitState, access_ticks_remaining)], rax);
    code.pop(rax);
    code.mov(dword[r15 + offsetof(A32JitState, Reg) + sizeof(u32) * 15], here.PC());
}

bool A32EmitX64::EmitTimedReadCall(A32EmitContext& ctx, IR::Inst* inst, size_t bitsize, bool ordered, int vaddr_idx, int value_idx, bool scalar) {
    if (bitsize != 32 || !conf.enable_cycle_counting) {
        return false;
    }
    ASSERT(vaddr_idx != value_idx);
    // Cycles are added at block end. Pass the ticks remaining at this access,
    // as EmitCheckMemoryAbort charges them.
    const auto prefix = A32AccessPrefix(ctx, inst);
    if (!prefix && !A32::LocationDescriptor{ctx.Location()}.SingleStepping()) {
        return false;
    }
    const u32 elapsed = prefix.value_or(0);
    const Xbyak::Reg64 ticks{value_idx};
    code.mov(ticks, qword[rsp + ABI_SHADOW_SPACE + offsetof(StackLayout, cycles_remaining)]);
    if (elapsed != 0) {
        code.sub(ticks, elapsed);
    }
    code.call((scalar ? scalar_timed_read32_fallbacks : timed_read32_fallbacks).at(std::make_tuple(ordered, vaddr_idx, value_idx)));
    return true;
}

#define Axx A32
#define A32_SCALAR_CALLBACKS
#include "dynarmic/backend/x64/emit_x64_memory.cpp.inc"
#undef A32_SCALAR_CALLBACKS
#undef Axx

void A32EmitX64::EmitA32ReadMemory8(A32EmitContext& ctx, IR::Inst* inst) {
    EmitMemoryRead<8, &A32::UserCallbacks::MemoryRead8>(ctx, inst);
}

void A32EmitX64::EmitA32ReadMemory16(A32EmitContext& ctx, IR::Inst* inst) {
    EmitMemoryRead<16, &A32::UserCallbacks::MemoryRead16>(ctx, inst);
}

void A32EmitX64::EmitA32ReadMemory32(A32EmitContext& ctx, IR::Inst* inst) {
    EmitMemoryRead<32, &A32::UserCallbacks::MemoryRead32>(ctx, inst);
}

void A32EmitX64::EmitA32ReadMemory64(A32EmitContext& ctx, IR::Inst* inst) {
    EmitMemoryRead<64, &A32::UserCallbacks::MemoryRead64>(ctx, inst);
}

void A32EmitX64::EmitA32WriteMemory8(A32EmitContext& ctx, IR::Inst* inst) {
    EmitMemoryWrite<8, &A32::UserCallbacks::MemoryWrite8>(ctx, inst);
}

void A32EmitX64::EmitA32WriteMemory16(A32EmitContext& ctx, IR::Inst* inst) {
    EmitMemoryWrite<16, &A32::UserCallbacks::MemoryWrite16>(ctx, inst);
}

void A32EmitX64::EmitA32WriteMemory32(A32EmitContext& ctx, IR::Inst* inst) {
    EmitMemoryWrite<32, &A32::UserCallbacks::MemoryWrite32>(ctx, inst);
}

void A32EmitX64::EmitA32WriteMemory64(A32EmitContext& ctx, IR::Inst* inst) {
    EmitMemoryWrite<64, &A32::UserCallbacks::MemoryWrite64>(ctx, inst);
}

void A32EmitX64::EmitA32ClearExclusive(A32EmitContext&, IR::Inst*) {
    code.mov(code.byte[r15 + offsetof(A32JitState, exclusive_state)], u8(0));
}

void A32EmitX64::EmitA32ExclusiveReadMemory8(A32EmitContext& ctx, IR::Inst* inst) {
    if (conf.fastmem_exclusive_access) {
        EmitExclusiveReadMemoryInline<8, &A32::UserCallbacks::MemoryRead8>(ctx, inst);
    } else {
        EmitExclusiveReadMemory<8, &A32::UserCallbacks::MemoryRead8>(ctx, inst);
    }
}

void A32EmitX64::EmitA32ExclusiveReadMemory16(A32EmitContext& ctx, IR::Inst* inst) {
    if (conf.fastmem_exclusive_access) {
        EmitExclusiveReadMemoryInline<16, &A32::UserCallbacks::MemoryRead16>(ctx, inst);
    } else {
        EmitExclusiveReadMemory<16, &A32::UserCallbacks::MemoryRead16>(ctx, inst);
    }
}

void A32EmitX64::EmitA32ExclusiveReadMemory32(A32EmitContext& ctx, IR::Inst* inst) {
    if (conf.fastmem_exclusive_access) {
        EmitExclusiveReadMemoryInline<32, &A32::UserCallbacks::MemoryRead32>(ctx, inst);
    } else {
        EmitExclusiveReadMemory<32, &A32::UserCallbacks::MemoryRead32>(ctx, inst);
    }
}

void A32EmitX64::EmitA32ExclusiveReadMemory64(A32EmitContext& ctx, IR::Inst* inst) {
    if (conf.fastmem_exclusive_access) {
        EmitExclusiveReadMemoryInline<64, &A32::UserCallbacks::MemoryRead64>(ctx, inst);
    } else {
        EmitExclusiveReadMemory<64, &A32::UserCallbacks::MemoryRead64>(ctx, inst);
    }
}

void A32EmitX64::EmitA32ExclusiveWriteMemory8(A32EmitContext& ctx, IR::Inst* inst) {
    if (conf.fastmem_exclusive_access) {
        EmitExclusiveWriteMemoryInline<8, &A32::UserCallbacks::MemoryWriteExclusive8>(ctx, inst);
    } else {
        EmitExclusiveWriteMemory<8, &A32::UserCallbacks::MemoryWriteExclusive8>(ctx, inst);
    }
}

void A32EmitX64::EmitA32ExclusiveWriteMemory16(A32EmitContext& ctx, IR::Inst* inst) {
    if (conf.fastmem_exclusive_access) {
        EmitExclusiveWriteMemoryInline<16, &A32::UserCallbacks::MemoryWriteExclusive16>(ctx, inst);
    } else {
        EmitExclusiveWriteMemory<16, &A32::UserCallbacks::MemoryWriteExclusive16>(ctx, inst);
    }
}

void A32EmitX64::EmitA32ExclusiveWriteMemory32(A32EmitContext& ctx, IR::Inst* inst) {
    if (conf.fastmem_exclusive_access) {
        EmitExclusiveWriteMemoryInline<32, &A32::UserCallbacks::MemoryWriteExclusive32>(ctx, inst);
    } else {
        EmitExclusiveWriteMemory<32, &A32::UserCallbacks::MemoryWriteExclusive32>(ctx, inst);
    }
}

void A32EmitX64::EmitA32ExclusiveWriteMemory64(A32EmitContext& ctx, IR::Inst* inst) {
    if (conf.fastmem_exclusive_access) {
        EmitExclusiveWriteMemoryInline<64, &A32::UserCallbacks::MemoryWriteExclusive64>(ctx, inst);
    } else {
        EmitExclusiveWriteMemory<64, &A32::UserCallbacks::MemoryWriteExclusive64>(ctx, inst);
    }
}

// After a direct store, reread the store guard and, on a guarded page, the
// stored words' watch bits. A peer raises the guard before it rereads backing
// bytes for a newly watched page, and sets a word's bit before rereading that
// word; a store that raced either is reported so its watcher sees it. x86 may
// order a store after a later load, so a locked operation fences the store
// before the reads.
void A32EmitX64::EmitObserveDirectStore(A32EmitContext& ctx, Xbyak::Reg64 vaddr, size_t bitsize, const SharedLabel& end) {
    if (!conf.recheck_store_guard || !conf.guard_native_writes) {
        return;
    }
    // The callback path also reaches end, so this allocates no registers:
    // a spill here would be skipped on that path. pop leaves the flags.
    code.lock();
    code.or_(code.dword[rsp], 0);
    code.push(rax);
    code.push(rcx);
    code.push(rdx);
    code.push(r11);
    code.mov(edx, vaddr.cvt32());
    code.mov(rax, code.qword[r15 + offsetof(A32JitState, store_guard)]);
    code.movzx(eax, code.byte[rax]);
    if (conf.code_watch_pages && bitsize <= 64) {
        Xbyak::Label checked;
        code.mov(ecx, edx);
        code.shr(ecx, static_cast<int>(page_bits));
        code.mov(r11, code.qword[r14 + rcx * sizeof(void*)]);
        code.test(r11.cvt8(), 2);
        code.jz(checked);
        code.mov(r11, mcl::bit_cast<u64>(conf.code_watch_pages));
        code.mov(r11, code.qword[r11 + rcx * sizeof(void*)]);
        code.test(r11, r11);
        code.jz(checked);
        code.mov(ecx, edx);
        code.shr(ecx, 8);
        code.and_(ecx, 15);
        code.mov(r11, code.qword[r11 + rcx * sizeof(u64)]);
        code.mov(ecx, edx);
        code.shr(ecx, 2);
        code.and_(ecx, 63);
        code.shr(r11, cl);
        code.and_(r11d, bitsize == 64 ? 3 : 1);
        code.or_(eax, r11d);
        code.L(checked);
    }
    code.test(eax, eax);
    code.pop(r11);
    code.pop(rdx);
    code.pop(rcx);
    code.pop(rax);
    const SharedLabel observed = GenSharedLabel();
    code.jne(*observed, code.T_NEAR);
    ctx.deferred_emits.emplace_back([=, this] {
        code.L(*observed);
        // The push helper expects a function entry's alignment, as after a call.
        code.sub(rsp, 8);
        ABI_PushCallerSaveRegistersAndAdjustStack(code);
        code.mov(eax, vaddr.cvt32());
        Devirtualize<&A32::UserCallbacks::MemoryWriteObserved>(conf.callbacks).EmitCall(code, [&](RegList param) {
            code.mov(param[0].cvt32(), eax);
            code.mov(param[1].cvt32(), static_cast<u32>(bitsize / 8));
        });
        ABI_PopCallerSaveRegistersAndAdjustStack(code);
        code.add(rsp, 8);
        code.jmp(*end, code.T_NEAR);
    });
}

void A32EmitX64::EmitCheckMemoryAbort(A32EmitContext& ctx, IR::Inst* inst, Xbyak::Label* end) {
    if (!conf.check_halt_on_memory_access) {
        return;
    }

    Xbyak::Label skip;

    const A32::LocationDescriptor current_location{IR::LocationDescriptor{inst->GetArg(0).GetU64()}};

    code.test(dword[r15 + offsetof(A32JitState, halt_reason)], static_cast<u32>(HaltReason::MemoryAbort));
    if (end) {
        code.jz(*end, code.T_NEAR);
    } else {
        code.jz(skip, code.T_NEAR);
    }
    EmitSetUpperLocationDescriptor(current_location, ctx.Location());
    // Cycles are added at block end. Charge the instructions retired before
    // this access.
    if (const auto prefix = A32AccessPrefix(ctx, inst).value_or(0); conf.enable_cycle_counting && prefix != 0) {
        code.sub(qword[rsp + ABI_SHADOW_SPACE + offsetof(StackLayout, cycles_remaining)], prefix);
    }
    code.mov(dword[r15 + offsetof(A32JitState, Reg) + sizeof(u32) * 15], current_location.PC());
    code.ForceReturnFromRunCode();
    code.L(skip);
}

}  // namespace Dynarmic::Backend::X64
