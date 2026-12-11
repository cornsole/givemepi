#pragma once

#include <cstdint>
#include <span>


namespace pi::checkpoint
{

class CRC32C
{
public:

    /**
     * Calculates CRC32C (Castagnoli, reflected polynomial 0x82F63B78).
     *
     * Purpose: integrity checksum for checkpoint and runtime storage files.
     * Input: `bytes`, any length and alignment; `previous`, a checksum
     * returned by an earlier call (0 to start). Chaining lets discontiguous
     * segments be processed without concatenation.
     * Output: the checksum of all bytes processed so far.
     * Hardware: SSE4.2 `crc32` on x86 when the CPU reports it; on
     * little-endian AArch64 the ARMv8 CRC32C instructions when built with
     * `__ARM_FEATURE_CRC32` or, on Linux, when `AT_HWCAP` reports CRC32.
     * Every other case uses a 256-entry table. All paths return identical
     * values.
     * Time complexity: O(n). Memory complexity: O(1).
     */
    [[nodiscard]]
    static std::uint32_t calculate(
        std::span<const std::uint8_t> bytes,
        std::uint32_t previous = 0
    ) noexcept;
};

} // namespace pi::checkpoint
