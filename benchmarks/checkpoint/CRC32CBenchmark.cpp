// CRC32C throughput benchmark.
//
// Usage: crc32c-benchmark [size_mib=64] [iterations=5]
//
// Compares the production `CRC32C::calculate` (hardware path when available)
// against a local byte-wise table baseline equal to the portable fallback,
// over the same pseudo-random buffer. Reports the best of `iterations` runs
// and exits 1 when the two checksums differ.

#include "checkpoint/CRC32C.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{

constexpr std::array<std::uint32_t, 256> createTable() noexcept
{
    std::array<std::uint32_t, 256> table{};
    for (std::size_t index = 0; index < table.size(); ++index)
    {
        auto remainder = static_cast<std::uint32_t>(index);
        for (int bit = 0; bit < 8; ++bit)
            remainder = (remainder >> 1) ^ ((remainder & 1U) != 0 ? 0x82F63B78U : 0U);
        table[index] = remainder;
    }
    return table;
}

constexpr auto table = createTable();

std::uint32_t tableCrc(std::span<const std::uint8_t> bytes) noexcept
{
    std::uint32_t checksum = 0xFFFFFFFFU;
    for (const std::uint8_t byte : bytes)
        checksum = table[static_cast<std::uint8_t>(checksum ^ byte)] ^ (checksum >> 8);
    return checksum ^ 0xFFFFFFFFU;
}

std::uint64_t parsePositive(int argc, char* argv[], int index, std::uint64_t fallback)
{
    if (argc <= index) return fallback;
    const auto value = std::stoull(argv[index]);
    if (value == 0) throw std::invalid_argument("arguments must be > 0");
    return value;
}

template <typename Function>
double bestMilliseconds(std::uint64_t iterations, std::uint32_t& checksum, Function function)
{
    double best = 0.0;
    for (std::uint64_t run = 0; run < iterations; ++run)
    {
        const auto started = std::chrono::steady_clock::now();
        checksum = function();
        const double elapsed = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - started).count();
        best = run == 0 ? elapsed : std::min(best, elapsed);
    }
    return best;
}

} // namespace

int main(int argc, char* argv[])
{
    try
    {
        const std::uint64_t sizeMiB = parsePositive(argc, argv, 1, 64);
        const std::uint64_t iterations = parsePositive(argc, argv, 2, 5);

        std::vector<std::uint8_t> buffer(static_cast<std::size_t>(sizeMiB) << 20);
        std::uint64_t state = 0x9E3779B97F4A7C15ULL;
        for (auto& byte : buffer)
        {
            state = state * 6364136223846793005ULL + 1442695040888963407ULL;
            byte = static_cast<std::uint8_t>(state >> 56);
        }
        const std::span<const std::uint8_t> bytes(buffer);

        std::uint32_t productionChecksum = 0;
        std::uint32_t tableChecksum = 0;
        const double productionMs = bestMilliseconds(iterations, productionChecksum,
            [&] { return pi::checkpoint::CRC32C::calculate(bytes); });
        const double tableMs = bestMilliseconds(iterations, tableChecksum,
            [&] { return tableCrc(bytes); });

        const auto mib = static_cast<double>(sizeMiB);
        std::cout << std::fixed << std::setprecision(2)
                  << "size_mib=" << sizeMiB
                  << " iterations=" << iterations
                  << " crc32c_ms=" << productionMs
                  << " crc32c_mib_per_second=" << mib * 1000.0 / productionMs
                  << " table_ms=" << tableMs
                  << " table_mib_per_second=" << mib * 1000.0 / tableMs
                  << " speedup=" << tableMs / productionMs
                  << " checksum=0x" << std::hex << std::setw(8) << std::setfill('0')
                  << productionChecksum << '\n';

        if (productionChecksum != tableChecksum)
        {
            std::cerr << "checksum mismatch between CRC32C and table baseline\n";
            return 1;
        }
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "crc32c-benchmark: " << error.what() << '\n';
        return 2;
    }
}
