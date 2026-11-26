// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Denormal numbers (tiny values near zero, below 1e-38 for float) make the CPU up to a hundred times slower on many processors. Filters, echoes and
// reverbs feed their own output back, so their tails decay straight into denormals, and that is exactly when the audio thread must not stall.
// While a DenormalGuard exists, the current thread flushes them to zero (FTZ) and treats them as zero when reading (DAZ); the old state is restored
// afterwards, so the user interface thread keeps IEEE behaviour when the engine is called from it (offline bounce).
#include <cstdint>
#ifdef MINIDAW_NO_FTZ   // for comparing with and without the guard (tests/bench.cpp tail)
#elif defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
#include <xmmintrin.h>
#define MINIDAW_FTZ_X86 1
#elif defined(__aarch64__) && (defined(__GNUC__) || defined(__clang__))
#define MINIDAW_FTZ_ARM64 1
#endif

namespace core {

class DenormalGuard {
public:
    DenormalGuard() {
#if defined(MINIDAW_FTZ_X86)
        m_old = _mm_getcsr();
        _mm_setcsr(m_old | 0x8040u);   // bit 15: flush to zero, bit 6: denormals are zero
#elif defined(MINIDAW_FTZ_ARM64)
        std::uint64_t v;
        asm volatile("mrs %0, fpcr" : "=r"(v));
        m_old = v;
        asm volatile("msr fpcr, %0" : : "r"(v | (1ull << 24)));   // FZ
#endif
    }
    ~DenormalGuard() {
#if defined(MINIDAW_FTZ_X86)
        _mm_setcsr(m_old);
#elif defined(MINIDAW_FTZ_ARM64)
        asm volatile("msr fpcr, %0" : : "r"(m_old));
#endif
    }
    DenormalGuard(const DenormalGuard&) = delete;
    DenormalGuard& operator=(const DenormalGuard&) = delete;

    /// Whether this platform can flush denormals at all (the tests skip their check when not).
    static constexpr bool supported() {
#if defined(MINIDAW_FTZ_X86) || defined(MINIDAW_FTZ_ARM64)
        return true;
#else
        return false;
#endif
    }

private:
    std::uint64_t m_old = 0;
};

}  // namespace core
