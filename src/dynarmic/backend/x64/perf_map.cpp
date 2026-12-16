/* This file is part of the dynarmic project.
 * Copyright (c) 2018 MerryMage
 * SPDX-License-Identifier: 0BSD
 */

#include "dynarmic/backend/x64/perf_map.h"

#include <cstddef>
#include <string>

#ifdef __linux__

#    include <cstdio>
#    include <cstdlib>
#    include <cstring>
#    include <ctime>
#    include <mutex>

#    include <elf.h>
#    include <fcntl.h>
#    include <fmt/format.h>
#    include <mcl/stdint.hpp>
#    include <sys/mman.h>
#    include <sys/syscall.h>
#    include <sys/types.h>
#    include <unistd.h>

namespace Dynarmic::Backend::X64 {

namespace {
std::mutex mutex;
std::FILE* file = nullptr;
bool jitdump_opened = false;
int jitdump = -1;
u64 jitdump_index = 0;

void OpenFile() {
    const char* perf_dir = std::getenv("PERF_BUILDID_DIR");
    if (!perf_dir) {
        file = nullptr;
        return;
    }

    const pid_t pid = getpid();
    const std::string filename = fmt::format("{:s}/perf-{:d}.map", perf_dir, pid);

    file = std::fopen(filename.c_str(), "w");
    if (!file) {
        return;
    }

    std::setvbuf(file, nullptr, _IONBF, 0);
}

// perf's jitdump format (tools/perf/Documentation/jitdump-specification.txt).
// Every load record carries its time, so `perf inject --jit` attributes a
// sample to the block that occupied the address when the sample was taken,
// across code cache clears and across the several JITs of one process.
constexpr u32 jitdump_magic = 0x4A695444;
constexpr u32 jitdump_version = 1;
constexpr u32 jitdump_code_load = 0;

struct JitdumpHeader {
    u32 magic;
    u32 version;
    u32 total_size;
    u32 elf_mach;
    u32 pad1;
    u32 pid;
    u64 timestamp;
    u64 flags;
};

struct JitdumpCodeLoad {
    u32 id;
    u32 total_size;
    u64 timestamp;
    u32 pid;
    u32 tid;
    u64 vma;
    u64 code_addr;
    u64 code_size;
    u64 code_index;
};

static_assert(sizeof(JitdumpHeader) == 40);
static_assert(sizeof(JitdumpCodeLoad) == 56);

u64 MonotonicNanoseconds() {
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<u64>(now.tv_sec) * 1'000'000'000 + static_cast<u64>(now.tv_nsec);
}

bool WriteAll(const void* data, std::size_t size) {
    const char* bytes = static_cast<const char*>(data);
    while (size != 0) {
        const ssize_t written = write(jitdump, bytes, size);
        if (written <= 0) {
            return false;
        }
        bytes += written;
        size -= static_cast<std::size_t>(written);
    }
    return true;
}

void CloseJitdump() {
    close(jitdump);
    jitdump = -1;
}

// FUJIMOD_JITDUMP_DIR enables the dump. The file stays mapped executable for
// the life of the process: perf record finds the dump through that mapping.
void OpenJitdump() {
    jitdump_opened = true;
    const char* directory = std::getenv("FUJIMOD_JITDUMP_DIR");
    if (!directory || !*directory) {
        return;
    }
    const pid_t pid = getpid();
    const std::string filename = fmt::format("{:s}/jit-{:d}.dump", directory, pid);
    jitdump = open(filename.c_str(), O_CREAT | O_TRUNC | O_RDWR | O_CLOEXEC, 0644);
    if (jitdump < 0) {
        return;
    }
    const long page = sysconf(_SC_PAGESIZE);
    if (page <= 0 || mmap(nullptr, static_cast<std::size_t>(page), PROT_READ | PROT_EXEC, MAP_PRIVATE, jitdump, 0) == MAP_FAILED) {
        CloseJitdump();
        return;
    }
    const JitdumpHeader header{
        jitdump_magic,
        jitdump_version,
        sizeof(JitdumpHeader),
        EM_X86_64,
        0,
        static_cast<u32>(pid),
        MonotonicNanoseconds(),
        0,
    };
    if (!WriteAll(&header, sizeof header)) {
        CloseJitdump();
    }
}

void JitdumpRegister(const void* start, const void* end, std::string_view friendly_name) {
    if (!jitdump_opened) {
        OpenJitdump();
    }
    if (jitdump < 0) {
        return;
    }
    const u64 code_size = reinterpret_cast<u64>(end) - reinterpret_cast<u64>(start);
    const u64 address = reinterpret_cast<u64>(start);
    const JitdumpCodeLoad record{
        jitdump_code_load,
        static_cast<u32>(sizeof(JitdumpCodeLoad) + friendly_name.size() + 1 + code_size),
        MonotonicNanoseconds(),
        static_cast<u32>(getpid()),
        static_cast<u32>(syscall(SYS_gettid)),
        address,
        address,
        code_size,
        jitdump_index++,
    };
    const char terminator = '\0';
    if (!WriteAll(&record, sizeof record) || !WriteAll(friendly_name.data(), friendly_name.size())
        || !WriteAll(&terminator, 1) || !WriteAll(start, code_size)) {
        CloseJitdump();
    }
}
}  // anonymous namespace

namespace detail {
void PerfMapRegister(const void* start, const void* end, std::string_view friendly_name) {
    if (start == end) {
        // Nothing to register
        return;
    }

    std::lock_guard guard{mutex};

    JitdumpRegister(start, end, friendly_name);

    if (!file) {
        OpenFile();
        if (!file) {
            return;
        }
    }

    const std::string line = fmt::format("{:016x} {:016x} {:s}\n", reinterpret_cast<u64>(start), reinterpret_cast<u64>(end) - reinterpret_cast<u64>(start), friendly_name);
    std::fwrite(line.data(), sizeof *line.data(), line.size(), file);
}
}  // namespace detail

// One process can hold several JITs, and perf-PID.map is shared by all of
// them, so one JIT clearing its cache must not drop the others' entries. The
// map keeps every entry; an address reused after a clear has more than one
// name there. The jitdump resolves reuse by time.
void PerfMapClear() {}

}  // namespace Dynarmic::Backend::X64

#else

namespace Dynarmic::Backend::X64 {

namespace detail {
void PerfMapRegister(const void*, const void*, std::string_view) {}
}  // namespace detail

void PerfMapClear() {}

}  // namespace Dynarmic::Backend::X64

#endif
