#include "checkpoint/CRC32C.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string_view>
#include <vector>


using pi::checkpoint::CRC32C;


namespace
{

// Independent bitwise CRC32C (reflected Castagnoli) used as the oracle for
// every hardware and table path.
std::uint32_t reference(std::span<const std::uint8_t> bytes, std::uint32_t previous)
{
    std::uint32_t crc = previous ^ 0xFFFFFFFFU;
    for (const std::uint8_t byte : bytes)
    {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0x82F63B78U & (0U - (crc & 1U)));
    }
    return crc ^ 0xFFFFFFFFU;
}

std::vector<std::uint8_t> pseudoRandomBytes(std::size_t count)
{
    std::vector<std::uint8_t> bytes(count);
    std::uint64_t state = 0x9E3779B97F4A7C15ULL;
    for (auto& byte : bytes)
    {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        byte = static_cast<std::uint8_t>(state >> 56);
    }
    return bytes;
}

// Covers every word/tail combination at every alignment, seeded chaining,
// and arbitrary split points.
bool matchesReference()
{
    constexpr std::size_t maxLength = 1100;
    constexpr std::size_t maxOffset = 8;
    const auto buffer = pseudoRandomBytes(maxLength + maxOffset);
    const std::span<const std::uint8_t> all(buffer);

    for (std::size_t offset = 0; offset < maxOffset; ++offset)
    {
        for (std::size_t length = 0; length <= maxLength; ++length)
        {
            const auto bytes = all.subspan(offset, length);
            const std::uint32_t seed = static_cast<std::uint32_t>(length * 2654435761U);
            if (CRC32C::calculate(bytes) != reference(bytes, 0)
                || CRC32C::calculate(bytes, seed) != reference(bytes, seed))
            {
                std::cerr << "CRC32C reference mismatch at offset " << offset
                          << " length " << length << '\n';
                return false;
            }
        }
    }

    const auto whole = all.first(maxLength);
    const std::uint32_t expected = reference(whole, 0);
    for (std::size_t split = 0; split <= whole.size(); ++split)
    {
        const std::uint32_t chained = CRC32C::calculate(
            whole.subspan(split),
            CRC32C::calculate(whole.first(split))
        );
        if (chained != expected)
        {
            std::cerr << "CRC32C split mismatch at " << split << '\n';
            return false;
        }
    }
    return true;
}

} // namespace

int main()
{
    constexpr std::string_view fixture = "123456789";
    const auto bytes = std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(fixture.data()),
        fixture.size()
    );

    if (CRC32C::calculate({}) != 0
        || CRC32C::calculate(bytes) != 0xE3069283U)
    {
        std::cerr << "CRC32C fixed fixture mismatch\n";
        return 1;
    }

    const auto first = bytes.first(4);
    const auto second = bytes.subspan(4);
    const std::uint32_t segmented = CRC32C::calculate(
        second,
        CRC32C::calculate(first)
    );

    if (segmented != CRC32C::calculate(bytes))
    {
        std::cerr << "CRC32C segmented calculation mismatch\n";
        return 1;
    }

    if (!matchesReference()) return 1;

    std::cout << "CRC32C OK\n";
    return 0;
}
