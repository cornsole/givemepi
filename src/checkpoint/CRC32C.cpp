#include "checkpoint/CRC32C.hpp"

#include <array>
#include <cstddef>
#include <cstring>

#if (defined(__x86_64__) || defined(__i386__)) \
    && (defined(__GNUC__) || defined(__clang__))
#include <nmmintrin.h>
#define PI_CRC32C_HAS_SSE42 1
#endif

// Little-endian AArch64 only: the 64/32/16-bit CRC instructions consume
// memcpy-loaded words in memory byte order.
#if defined(__aarch64__) && !defined(__AARCH64EB__) \
    && (defined(__GNUC__) || defined(__clang__))
#include <arm_acle.h>
#if !defined(__ARM_FEATURE_CRC32) && defined(__linux__)
#include <sys/auxv.h>
#ifndef HWCAP_CRC32
#define HWCAP_CRC32 (1UL << 7)
#endif
#endif
#define PI_CRC32C_HAS_ARM_CRC 1
#if defined(__clang__)
#define PI_CRC32C_ARM_CRC_TARGET __attribute__((target("crc")))
#else
#define PI_CRC32C_ARM_CRC_TARGET __attribute__((target("+crc")))
#endif
#endif


namespace pi::checkpoint
{

namespace
{

constexpr std::uint32_t reflectedCastagnoliPolynomial = 0x82F63B78U;


constexpr std::array<std::uint32_t, 256> createTable() noexcept
{
    std::array<std::uint32_t, 256> table{};

    for (std::size_t index = 0; index < table.size(); ++index)
    {
        std::uint32_t remainder = static_cast<std::uint32_t>(index);

        for (int bit = 0; bit < 8; ++bit)
        {
            remainder = (remainder >> 1)
                ^ ((remainder & 1U) != 0
                    ? reflectedCastagnoliPolynomial
                    : 0U);
        }

        table[index] = remainder;
    }

    return table;
}


constexpr auto crcTable = createTable();

#if defined(PI_CRC32C_HAS_SSE42)
__attribute__((target("sse4.2")))
std::uint32_t calculateSse42(
    std::span<const std::uint8_t> bytes,
    std::uint32_t previous
) noexcept
{
    std::uint32_t checksum = previous ^ 0xFFFFFFFFU;
    std::size_t offset = 0;

#if defined(__x86_64__)
    while (bytes.size() - offset >= sizeof(std::uint64_t))
    {
        std::uint64_t word = 0;
        std::memcpy(&word, bytes.data() + offset, sizeof(word));
        checksum = static_cast<std::uint32_t>(
            _mm_crc32_u64(checksum, word));
        offset += sizeof(word);
    }
#endif
    while (bytes.size() - offset >= sizeof(std::uint32_t))
    {
        std::uint32_t word = 0;
        std::memcpy(&word, bytes.data() + offset, sizeof(word));
        checksum = _mm_crc32_u32(checksum, word);
        offset += sizeof(word);
    }
    while (bytes.size() - offset >= sizeof(std::uint16_t))
    {
        std::uint16_t word = 0;
        std::memcpy(&word, bytes.data() + offset, sizeof(word));
        checksum = _mm_crc32_u16(checksum, word);
        offset += sizeof(word);
    }
    while (offset < bytes.size())
        checksum = _mm_crc32_u8(checksum, bytes[offset++]);

    return checksum ^ 0xFFFFFFFFU;
}

bool hasSse42() noexcept
{
    static const bool available = __builtin_cpu_supports("sse4.2") != 0;
    return available;
}
#endif

#if defined(PI_CRC32C_HAS_ARM_CRC)
PI_CRC32C_ARM_CRC_TARGET
std::uint32_t calculateArmCrc(
    std::span<const std::uint8_t> bytes,
    std::uint32_t previous
) noexcept
{
    std::uint32_t checksum = previous ^ 0xFFFFFFFFU;
    std::size_t offset = 0;

    while (bytes.size() - offset >= sizeof(std::uint64_t))
    {
        std::uint64_t word = 0;
        std::memcpy(&word, bytes.data() + offset, sizeof(word));
        checksum = __crc32cd(checksum, word);
        offset += sizeof(word);
    }
    if (bytes.size() - offset >= sizeof(std::uint32_t))
    {
        std::uint32_t word = 0;
        std::memcpy(&word, bytes.data() + offset, sizeof(word));
        checksum = __crc32cw(checksum, word);
        offset += sizeof(word);
    }
    if (bytes.size() - offset >= sizeof(std::uint16_t))
    {
        std::uint16_t word = 0;
        std::memcpy(&word, bytes.data() + offset, sizeof(word));
        checksum = __crc32ch(checksum, word);
        offset += sizeof(word);
    }
    if (offset < bytes.size())
        checksum = __crc32cb(checksum, bytes[offset]);

    return checksum ^ 0xFFFFFFFFU;
}

bool hasArmCrc() noexcept
{
#if defined(__ARM_FEATURE_CRC32)
    return true;
#elif defined(__linux__)
    static const bool available = (::getauxval(AT_HWCAP) & HWCAP_CRC32) != 0;
    return available;
#else
    return false;
#endif
}
#endif

} // namespace


std::uint32_t CRC32C::calculate(
    std::span<const std::uint8_t> bytes,
    std::uint32_t previous
) noexcept
{
#if defined(PI_CRC32C_HAS_SSE42)
    if (hasSse42()) return calculateSse42(bytes, previous);
#endif
#if defined(PI_CRC32C_HAS_ARM_CRC)
    if (hasArmCrc()) return calculateArmCrc(bytes, previous);
#endif

    std::uint32_t checksum = previous ^ 0xFFFFFFFFU;

    for (const std::uint8_t byte : bytes)
    {
        const std::uint8_t index = static_cast<std::uint8_t>(checksum ^ byte);
        checksum = crcTable[index] ^ (checksum >> 8);
    }

    return checksum ^ 0xFFFFFFFFU;
}

} // namespace pi::checkpoint
