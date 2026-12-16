/* This file is part of the dynarmic project.
 * Copyright (c) 2016 MerryMage
 * SPDX-License-Identifier: 0BSD
 */

#include "dynarmic/ir/opcodes.h"

#include <array>
#include <stdexcept>

#include "dynarmic/ir/microinstruction.h"
#include "dynarmic/ir/type.h"

namespace Dynarmic::IR {

// Opcode information

namespace OpcodeInfo {

struct Meta {
    template<typename... Args>
    constexpr Meta(const char* name, Type type, Args... args)
            : name(name), type(type), arg_types{args...}, arg_count(sizeof...(args)) {}

    const char* name;
    Type type;
    std::array<Type, max_arg_count> arg_types;
    size_t arg_count;
};

constexpr Type Void = Type::Void;
constexpr Type A32Reg = Type::A32Reg;
constexpr Type A32ExtReg = Type::A32ExtReg;
constexpr Type A64Reg = Type::A64Reg;
constexpr Type A64Vec = Type::A64Vec;
constexpr Type Opaque = Type::Opaque;
constexpr Type U1 = Type::U1;
constexpr Type U8 = Type::U8;
constexpr Type U16 = Type::U16;
constexpr Type U32 = Type::U32;
constexpr Type U64 = Type::U64;
constexpr Type U128 = Type::U128;
constexpr Type CoprocInfo = Type::CoprocInfo;
constexpr Type NZCV = Type::NZCVFlags;
constexpr Type Cond = Type::Cond;
constexpr Type Table = Type::Table;
constexpr Type AccType = Type::AccType;

static constexpr std::array opcode_info{
#define OPCODE(name, type, ...) Meta{#name, type __VA_OPT__(, ) __VA_ARGS__},
#define A32OPC(name, type, ...) Meta{#name, type __VA_OPT__(, ) __VA_ARGS__},
#define A64OPC(name, type, ...) Meta{#name, type __VA_OPT__(, ) __VA_ARGS__},
#include "./opcodes.inc"
#undef OPCODE
#undef A32OPC
#undef A64OPC
};

}  // namespace OpcodeInfo

Type GetTypeOf(Opcode op) {
    return OpcodeInfo::opcode_info.at(static_cast<size_t>(op)).type;
}

size_t GetNumArgsOf(Opcode op) {
    return OpcodeInfo::opcode_info.at(static_cast<size_t>(op)).arg_count;
}

Type GetArgTypeOf(Opcode op, size_t arg_index) {
    const auto& meta = OpcodeInfo::opcode_info.at(static_cast<size_t>(op));
    if (arg_index >= meta.arg_count) {
        throw std::out_of_range("opcode argument index");
    }
    return meta.arg_types[arg_index];
}

std::string GetNameOf(Opcode op) {
    return OpcodeInfo::opcode_info.at(static_cast<size_t>(op)).name;
}

}  // namespace Dynarmic::IR
