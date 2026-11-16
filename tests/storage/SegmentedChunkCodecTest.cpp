#include "chudnovsky/PrecisionPolicy.hpp"
#include "storage/SegmentedChunkCodec.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

using pi::bigint::GMPInteger;
using pi::checkpoint::BlockLocation;
using pi::checkpoint::ComputationIdentity;
using pi::chudnovsky::PrecisionPolicy;
using pi::storage::Chunk;
using pi::storage::ChunkChecksumAlgorithm;
using pi::storage::ChunkIdentity;
using pi::storage::ChunkMetadata;
using pi::storage::CompressionAlgorithm;
using pi::storage::SegmentedChunkCodec;
using pi::storage::maxChunkPayloadBytes;

namespace
{

GMPInteger importMagnitude(const std::vector<std::uint8_t>& bytes)
{
    GMPInteger value;
    mpz_import(
        *value.raw(),
        bytes.size(),
        1,
        sizeof(std::uint8_t),
        1,
        0,
        bytes.data()
    );
    return value;
}

bool sameValues(const Chunk& left, const Chunk& right)
{
    return left.p.compare(right.p) == 0
        && left.q.compare(right.q) == 0
        && left.t.compare(right.t) == 0;
}

bool rejects(const std::filesystem::path& path)
{
    try
    {
        static_cast<void>(SegmentedChunkCodec::read(path));
    }
    catch (const std::exception&)
    {
        return true;
    }
    return false;
}

bool rejectsAsInvalid(const std::filesystem::path& path)
{
    try
    {
        static_cast<void>(SegmentedChunkCodec::read(path));
    }
    catch (const std::invalid_argument&)
    {
        return true;
    }
    return false;
}

// Header offsets of the 64-bit big-endian total and P magnitude length.
constexpr std::streamoff uncompressedSizeOffset = 84;
constexpr std::streamoff pLengthOffset = 104;

std::uint64_t readU64(std::fstream& file, std::streamoff offset)
{
    file.seekg(offset);
    std::uint64_t value = 0;
    for (int index = 0; index < 8; ++index)
    {
        value = (value << 8) | static_cast<std::uint8_t>(file.get());
    }
    return value;
}

void writeU64(std::fstream& file, std::streamoff offset, std::uint64_t value)
{
    file.seekp(offset);
    for (int shift = 56; shift >= 0; shift -= 8)
    {
        file.put(static_cast<char>(value >> shift));
    }
}

/// Copies `source` and adds `delta` to both the P length and the total, so
/// the header stays self-consistent and only the file bound or CRC rejects it.
std::filesystem::path withLargerPLength(
    const std::filesystem::path& source,
    const std::filesystem::path& target,
    std::uint64_t delta
)
{
    std::filesystem::copy_file(source, target);
    std::fstream file(target, std::ios::binary | std::ios::in | std::ios::out);
    const std::uint64_t pLength = readU64(file, pLengthOffset);
    const std::uint64_t total = readU64(file, uncompressedSizeOffset);
    writeU64(file, pLengthOffset, pLength + delta);
    writeU64(file, uncompressedSizeOffset, total + delta);
    return target;
}

} // namespace

int main()
{
    const auto directory = std::filesystem::temp_directory_path()
        / "givemepi-segmented-chunk-codec-test";
    std::error_code error;
    std::filesystem::remove_all(directory, error);
    std::filesystem::create_directories(directory);

    const ComputationIdentity computation =
        ComputationIdentity::fromPrecisionPlan(PrecisionPolicy::create(1000));
    const ChunkIdentity identity = ChunkIdentity::create(
        computation,
        BlockLocation::create(0, 10, 3, computation)
    );

    std::vector<std::uint8_t> bytes(257);
    std::uint32_t state = 0x9e3779b9U;
    for (auto& byte : bytes)
    {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        byte = static_cast<std::uint8_t>(state);
    }
    bytes.front() |= 1;

    GMPInteger p = importMagnitude(bytes);
    GMPInteger q;
    GMPInteger t(1);
    mpz_mul_2exp(*t.raw(), *t.raw(), 520);
    t.negate();
    const auto metadata = SegmentedChunkCodec::metadataFor(
        identity,
        p,
        q,
        t,
        CompressionAlgorithm::lz4
    );
    const Chunk chunk{metadata, p, q, t};
    const auto path = directory / "round-trip.chunk";
    const auto committed = SegmentedChunkCodec::write(path, chunk, nullptr, 64);
    const Chunk loaded = SegmentedChunkCodec::read(path);

    if (committed.formatVersion != SegmentedChunkCodec::formatVersion
        || committed.storedSize == 0
        || committed.checksumValue == 0
        || loaded.metadata != committed
        || !sameValues(chunk, loaded))
    {
        std::cerr << "Segmented chunk round trip failed\n";
        return 1;
    }

    std::ifstream wire(path, std::ios::binary);
    wire.seekg(static_cast<std::streamoff>(SegmentedChunkCodec::headerSize + 12));
    char encoding[2]{};
    wire.read(encoding, 2);
    if (wire.gcount() != 2 || encoding[0] != 0 || encoding[1] != 0)
    {
        std::cerr << "Incompressible segment did not use raw fallback\n";
        return 1;
    }

    const auto badOrder = directory / "bad-order.chunk";
    std::filesystem::copy_file(path, badOrder);
    {
        std::fstream file(badOrder, std::ios::binary | std::ios::in | std::ios::out);
        file.seekp(static_cast<std::streamoff>(SegmentedChunkCodec::headerSize + 3));
        file.put('\x01');
    }
    const auto truncated = directory / "truncated.chunk";
    std::filesystem::copy_file(path, truncated);
    std::filesystem::resize_file(
        truncated,
        std::filesystem::file_size(truncated) - 1
    );
    const auto trailing = directory / "trailing.chunk";
    std::filesystem::copy_file(path, trailing);
    {
        std::ofstream file(trailing, std::ios::binary | std::ios::app);
        file.put('\0');
    }
    if (!rejects(badOrder) || !rejects(truncated) || !rejects(trailing))
    {
        std::cerr << "Malformed segmented chunk was accepted\n";
        return 1;
    }

    // A corrupted length must be rejected before any value-sized GMP
    // allocation: a huge length by the file-size bound, a small change by
    // the whole-file CRC pre-pass.
    if (!rejectsAsInvalid(withLargerPLength(
            path,
            directory / "huge-length.chunk",
            std::uint64_t{1} << 62))
        || !rejectsAsInvalid(withLargerPLength(
            path,
            directory / "small-length.chunk",
            1)))
    {
        std::cerr << "Corrupted segmented length was not rejected\n";
        return 1;
    }

    const auto zeroMetadata = SegmentedChunkCodec::metadataFor(
        identity,
        GMPInteger{},
        GMPInteger{},
        GMPInteger{},
        CompressionAlgorithm::none
    );
    const Chunk zeroChunk{
        zeroMetadata,
        GMPInteger{},
        GMPInteger{},
        GMPInteger{}
    };
    const auto zeroPath = directory / "zero.chunk";
    const auto zeroCommitted = SegmentedChunkCodec::write(
        zeroPath,
        zeroChunk,
        nullptr,
        16
    );
    const auto zeroLoaded = SegmentedChunkCodec::read(zeroPath);
    if (zeroLoaded.metadata != zeroCommitted
        || !sameValues(zeroChunk, zeroLoaded))
    {
        std::cerr << "Zero segmented chunk round trip failed\n";
        return 1;
    }

    const auto largeMetadata = ChunkMetadata::create(
        identity,
        maxChunkPayloadBytes + 1,
        maxChunkPayloadBytes + 1,
        ChunkChecksumAlgorithm::crc32c,
        1,
        CompressionAlgorithm::lz4,
        SegmentedChunkCodec::formatVersion
    );
    if (largeMetadata.uncompressedSize <= maxChunkPayloadBytes)
    {
        std::cerr << "Format-2 large metadata was rejected\n";
        return 1;
    }

    std::filesystem::remove_all(directory, error);
    std::cout << "SegmentedChunkCodec OK\n";
    return 0;
}
