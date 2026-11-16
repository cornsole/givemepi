#pragma once

#include "storage/ChunkCodec.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>

namespace pi::storage
{

/// Streams runtime P/Q/T values as independently checksummed bounded segments.
class SegmentedChunkCodec
{
public:
    static constexpr std::uint16_t formatVersion = 2;
    static constexpr std::uint16_t headerSize = 132;
    static constexpr std::uint16_t recordHeaderSize = 20;
    static constexpr std::size_t maxSegmentBytes = 64ULL * 1024 * 1024;

    /// Builds format-2 metadata without serializing or compressing the values.
    /// The stored size and checksum remain zero until write() completes.
    /// Time complexity: O(1). Memory complexity: O(1).
    [[nodiscard]] static ChunkMetadata metadataFor(
        const ChunkIdentity& identity,
        const bigint::GMPInteger& p,
        const bigint::GMPInteger& q,
        const bigint::GMPInteger& t,
        CompressionAlgorithm compression
    );

    /// Writes one complete format-2 file to `path` and returns committed
    /// metadata. The caller owns fsync and atomic publication of the file.
    /// `segmentBytes` is injectable for deterministic boundary tests.
    /// Time complexity: O(N). Auxiliary memory: O(segmentBytes).
    [[nodiscard]] static ChunkMetadata write(
        const std::filesystem::path& path,
        const Chunk& chunk,
        StorageTiming* timing = nullptr,
        std::size_t segmentBytes = maxSegmentBytes
    );

    /// Reads, validates, and reconstructs one complete format-2 file.
    /// Before any value-sized GMP allocation, the header magnitude total is
    /// bounded by the file size and the whole-file CRC32C is verified in one
    /// streaming pass; each segment CRC is verified before its bytes enter
    /// the GMP destination. Throws std::invalid_argument for malformed input.
    /// Time complexity: O(N). Auxiliary memory: O(maxSegmentBytes).
    [[nodiscard]] static Chunk read(
        const std::filesystem::path& path,
        StorageTiming* timing = nullptr
    );
};

} // namespace pi::storage
