#include "storage/SegmentedChunkCodec.hpp"

#include "checkpoint/CRC32C.hpp"
#include "checkpoint/GMPSerialization.hpp"
#include "storage/StorageTiming.hpp"

#include <lz4.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace pi::storage
{
namespace
{

constexpr std::array<std::uint8_t, 8> chunkMagic{
    'G', 'M', 'P', 'I', 'C', 'H', 'N', 'K'
};
constexpr std::uint32_t segmentedFlag = 1;
constexpr std::size_t checksumOffset = 128;
constexpr std::size_t checksumSize = 4;
constexpr std::size_t limbBytes = GMP_NUMB_BITS / 8;
static_assert(GMP_NAIL_BITS == 0);
static_assert(GMP_NUMB_BITS % 8 == 0);

void appendU16(std::vector<std::uint8_t>& output, std::uint16_t value)
{
    output.push_back(static_cast<std::uint8_t>(value >> 8));
    output.push_back(static_cast<std::uint8_t>(value));
}

void appendU32(std::vector<std::uint8_t>& output, std::uint32_t value)
{
    for (int shift = 24; shift >= 0; shift -= 8)
    {
        output.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

void appendU64(std::vector<std::uint8_t>& output, std::uint64_t value)
{
    for (int shift = 56; shift >= 0; shift -= 8)
    {
        output.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

std::uint16_t readU16(std::span<const std::uint8_t> bytes, std::size_t& offset)
{
    if (offset > bytes.size() || bytes.size() - offset < 2)
    {
        throw std::invalid_argument("Truncated segmented chunk header");
    }
    const auto value = static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(bytes[offset]) << 8
        | static_cast<std::uint16_t>(bytes[offset + 1])
    );
    offset += 2;
    return value;
}

std::uint32_t readU32(std::span<const std::uint8_t> bytes, std::size_t& offset)
{
    if (offset > bytes.size() || bytes.size() - offset < 4)
    {
        throw std::invalid_argument("Truncated segmented chunk header");
    }
    std::uint32_t value = 0;
    for (int index = 0; index < 4; ++index)
    {
        value = static_cast<std::uint32_t>(value << 8) | bytes[offset++];
    }
    return value;
}

std::uint64_t readU64(std::span<const std::uint8_t> bytes, std::size_t& offset)
{
    if (offset > bytes.size() || bytes.size() - offset < 8)
    {
        throw std::invalid_argument("Truncated segmented chunk header");
    }
    std::uint64_t value = 0;
    for (int index = 0; index < 8; ++index)
    {
        value = (value << 8) | bytes[offset++];
    }
    return value;
}

void storeU32(std::span<std::uint8_t> bytes, std::size_t offset, std::uint32_t value)
{
    if (offset > bytes.size() || bytes.size() - offset < 4)
    {
        throw std::invalid_argument("Segmented chunk checksum offset is invalid");
    }
    for (int shift = 24; shift >= 0; shift -= 8)
    {
        bytes[offset++] = static_cast<std::uint8_t>(value >> shift);
    }
}

std::uint64_t checkedAdd(std::uint64_t left, std::uint64_t right)
{
    if (right > std::numeric_limits<std::uint64_t>::max() - left)
    {
        throw std::overflow_error("Segmented chunk size overflow");
    }
    return left + right;
}

std::uint64_t magnitudeBytes(
    const bigint::GMPInteger& p,
    const bigint::GMPInteger& q,
    const bigint::GMPInteger& t
)
{
    std::uint64_t result = checkpoint::GMPSerialization::magnitudeSize(p);
    result = checkedAdd(
        result,
        checkpoint::GMPSerialization::magnitudeSize(q)
    );
    return checkedAdd(
        result,
        checkpoint::GMPSerialization::magnitudeSize(t)
    );
}

void writeBytes(std::ostream& output, std::span<const std::uint8_t> bytes)
{
    if (bytes.size() > static_cast<std::size_t>(
            std::numeric_limits<std::streamsize>::max()))
    {
        throw std::length_error("Segmented chunk write is too large");
    }
    output.write(
        reinterpret_cast<const char*>(bytes.data()),
        static_cast<std::streamsize>(bytes.size())
    );
    if (!output)
    {
        throw std::runtime_error("Cannot write segmented chunk");
    }
}

void readBytes(std::istream& input, std::span<std::uint8_t> bytes)
{
    if (bytes.size() > static_cast<std::size_t>(
            std::numeric_limits<std::streamsize>::max()))
    {
        throw std::length_error("Segmented chunk read is too large");
    }
    input.read(
        reinterpret_cast<char*>(bytes.data()),
        static_cast<std::streamsize>(bytes.size())
    );
    if (input.gcount() != static_cast<std::streamsize>(bytes.size()))
    {
        throw std::invalid_argument("Truncated segmented chunk");
    }
}

class MagnitudeSource
{
public:
    explicit MagnitudeSource(const bigint::GMPInteger& value)
        : limbs_(mpz_limbs_read(*value.raw())),
          total_(checkpoint::GMPSerialization::magnitudeSize(value))
    {
    }

    [[nodiscard]] std::uint64_t remaining() const noexcept
    {
        return total_ - position_;
    }

    std::size_t read(std::span<std::uint8_t> destination) noexcept
    {
        const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(
            destination.size(),
            remaining()
        ));
        for (std::size_t index = 0; index < count; ++index)
        {
            const std::uint64_t fromLeast = total_ - 1 - position_++;
            const std::size_t limbIndex = static_cast<std::size_t>(
                fromLeast / limbBytes
            );
            const unsigned int shift = static_cast<unsigned int>(
                (fromLeast % limbBytes) * 8
            );
            destination[index] = static_cast<std::uint8_t>(
                limbs_[limbIndex] >> shift
            );
        }
        return count;
    }

private:
    const mp_limb_t* limbs_;
    std::uint64_t total_;
    std::uint64_t position_ = 0;
};

class CanonicalSource
{
public:
    CanonicalSource(
        const bigint::GMPInteger& p,
        const bigint::GMPInteger& q,
        const bigint::GMPInteger& t
    )
        : values_{MagnitudeSource(p), MagnitudeSource(q), MagnitudeSource(t)}
    {
    }

    std::size_t read(std::span<std::uint8_t> destination) noexcept
    {
        std::size_t written = 0;
        while (written < destination.size() && current_ < values_.size())
        {
            const std::size_t count = values_[current_].read(
                destination.subspan(written)
            );
            written += count;
            if (values_[current_].remaining() == 0)
            {
                ++current_;
            }
        }
        return written;
    }

private:
    std::array<MagnitudeSource, 3> values_;
    std::size_t current_ = 0;
};

class MagnitudeBuilder
{
public:
    MagnitudeBuilder(checkpoint::IntegerSign sign, std::uint64_t bytes)
        : sign_(sign), total_(bytes)
    {
        if (total_ == 0)
        {
            if (sign_ != checkpoint::IntegerSign::zero)
            {
                throw std::invalid_argument(
                    "Non-canonical zero segmented magnitude"
                );
            }
            return;
        }
        if (sign_ != checkpoint::IntegerSign::positive
            && sign_ != checkpoint::IntegerSign::negative)
        {
            throw std::invalid_argument("Invalid segmented magnitude sign");
        }
        const std::uint64_t limbs = 1 + (total_ - 1) / limbBytes;
        if (limbs > static_cast<std::uint64_t>(
                std::numeric_limits<mp_size_t>::max()))
        {
            throw std::length_error("Segmented GMP magnitude is too large");
        }
        limbCount_ = static_cast<mp_size_t>(limbs);
        limbs_ = mpz_limbs_write(*value_.raw(), limbCount_);
        std::fill_n(limbs_, static_cast<std::size_t>(limbCount_), 0);
        writable_ = true;
    }

    MagnitudeBuilder(const MagnitudeBuilder&) = delete;
    MagnitudeBuilder& operator=(const MagnitudeBuilder&) = delete;

    ~MagnitudeBuilder()
    {
        if (writable_)
        {
            mpz_limbs_finish(*value_.raw(), 0);
        }
    }

    [[nodiscard]] std::uint64_t remaining() const noexcept
    {
        return total_ - written_;
    }

    std::size_t consume(std::span<const std::uint8_t> bytes)
    {
        const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(
            bytes.size(),
            remaining()
        ));
        if (written_ == 0 && count != 0 && bytes.front() == 0)
        {
            throw std::invalid_argument(
                "Segmented GMP magnitude has a leading zero"
            );
        }
        for (std::size_t index = 0; index < count; ++index)
        {
            const std::uint64_t fromLeast = total_ - 1 - written_++;
            const std::size_t limbIndex = static_cast<std::size_t>(
                fromLeast / limbBytes
            );
            const unsigned int shift = static_cast<unsigned int>(
                (fromLeast % limbBytes) * 8
            );
            limbs_[limbIndex] |= static_cast<mp_limb_t>(bytes[index]) << shift;
        }
        return count;
    }

    bigint::GMPInteger finish()
    {
        if (written_ != total_)
        {
            throw std::invalid_argument("Incomplete segmented GMP magnitude");
        }
        if (writable_)
        {
            mpz_limbs_finish(*value_.raw(), limbCount_);
            writable_ = false;
            if (sign_ == checkpoint::IntegerSign::negative)
            {
                value_.negate();
            }
        }
        return std::move(value_);
    }

private:
    checkpoint::IntegerSign sign_;
    std::uint64_t total_;
    std::uint64_t written_ = 0;
    mp_size_t limbCount_ = 0;
    mp_limb_t* limbs_ = nullptr;
    bool writable_ = false;
    bigint::GMPInteger value_;
};

class CanonicalBuilder
{
public:
    CanonicalBuilder(
        const std::array<checkpoint::IntegerSign, 3>& signs,
        const std::array<std::uint64_t, 3>& lengths
    )
        : p_(signs[0], lengths[0]),
          q_(signs[1], lengths[1]),
          t_(signs[2], lengths[2]),
          values_{&p_, &q_, &t_}
    {
        advanceEmpty();
    }

    void consume(std::span<const std::uint8_t> bytes)
    {
        std::size_t consumed = 0;
        while (consumed < bytes.size() && current_ < values_.size())
        {
            consumed += values_[current_]->consume(bytes.subspan(consumed));
            advanceEmpty();
        }
        if (consumed != bytes.size())
        {
            throw std::invalid_argument("Segmented payload exceeds magnitudes");
        }
    }

    Chunk finish(ChunkMetadata metadata)
    {
        if (current_ != values_.size())
        {
            throw std::invalid_argument("Segmented payload ended early");
        }
        return Chunk{
            std::move(metadata),
            p_.finish(),
            q_.finish(),
            t_.finish()
        };
    }

private:
    void advanceEmpty() noexcept
    {
        while (current_ < values_.size()
            && values_[current_]->remaining() == 0)
        {
            ++current_;
        }
    }

    MagnitudeBuilder p_;
    MagnitudeBuilder q_;
    MagnitudeBuilder t_;
    std::array<MagnitudeBuilder*, 3> values_;
    std::size_t current_ = 0;
};


std::vector<std::uint8_t> makeHeader(
    const Chunk& chunk,
    const std::array<std::uint64_t, 3>& lengths
)
{
    std::vector<std::uint8_t> header;
    header.reserve(SegmentedChunkCodec::headerSize);
    header.insert(header.end(), chunkMagic.begin(), chunkMagic.end());
    appendU16(header, SegmentedChunkCodec::formatVersion);
    appendU16(header, SegmentedChunkCodec::headerSize);
    appendU32(header, segmentedFlag);
    appendU16(
        header,
        static_cast<std::uint16_t>(chunk.metadata.identity.computation.algorithm)
    );
    appendU16(header, chunk.metadata.identity.computation.arithmeticVersion);
    appendU16(header, chunk.metadata.identity.computation.formulaVersion);
    appendU16(header, 0);
    appendU64(header, chunk.metadata.identity.computation.requestedDigits);
    appendU32(header, chunk.metadata.identity.computation.guardDigits);
    appendU32(header, 0);
    appendU64(header, chunk.metadata.identity.computation.workingDigits);
    appendU64(header, chunk.metadata.identity.computation.termCount);
    appendU64(header, chunk.metadata.identity.location.start);
    appendU64(header, chunk.metadata.identity.location.end);
    appendU32(header, chunk.metadata.identity.location.treeLevel);
    appendU16(header, static_cast<std::uint16_t>(chunk.metadata.compression));
    appendU16(
        header,
        static_cast<std::uint16_t>(ChunkChecksumAlgorithm::crc32c)
    );
    appendU16(header, checksumSize);
    appendU16(header, 0);
    appendU64(header, chunk.metadata.uncompressedSize);
    appendU64(header, 0); // v2 stored bytes are derived from segment records.
    header.push_back(static_cast<std::uint8_t>(
        checkpoint::GMPSerialization::sign(chunk.p)
    ));
    header.push_back(static_cast<std::uint8_t>(
        checkpoint::GMPSerialization::sign(chunk.q)
    ));
    header.push_back(static_cast<std::uint8_t>(
        checkpoint::GMPSerialization::sign(chunk.t)
    ));
    header.push_back(0);
    appendU64(header, lengths[0]);
    appendU64(header, lengths[1]);
    appendU64(header, lengths[2]);
    appendU32(header, 0);
    if (header.size() != SegmentedChunkCodec::headerSize)
    {
        throw std::logic_error("Segmented chunk header size invariant failed");
    }
    return header;
}

struct ParsedHeader
{
    ChunkIdentity identity;
    CompressionAlgorithm compression;
    std::uint64_t uncompressedSize;
    std::array<checkpoint::IntegerSign, 3> signs;
    std::array<std::uint64_t, 3> lengths;
    std::uint32_t checksum;
};

ParsedHeader parseHeader(std::span<const std::uint8_t> header)
{
    if (header.size() != SegmentedChunkCodec::headerSize
        || !std::equal(chunkMagic.begin(), chunkMagic.end(), header.begin()))
    {
        throw std::invalid_argument("Invalid segmented chunk magic");
    }
    std::size_t offset = chunkMagic.size();
    if (readU16(header, offset) != SegmentedChunkCodec::formatVersion
        || readU16(header, offset) != SegmentedChunkCodec::headerSize
        || readU32(header, offset) != segmentedFlag)
    {
        throw std::invalid_argument("Unsupported segmented chunk header");
    }
    const auto algorithm = static_cast<checkpoint::AlgorithmId>(
        readU16(header, offset)
    );
    const std::uint16_t arithmeticVersion = readU16(header, offset);
    const std::uint16_t formulaVersion = readU16(header, offset);
    if (readU16(header, offset) != 0)
    {
        throw std::invalid_argument("Invalid segmented chunk reserved field");
    }
    const std::uint64_t requestedDigits = readU64(header, offset);
    const std::uint32_t guardDigits = readU32(header, offset);
    if (readU32(header, offset) != 0)
    {
        throw std::invalid_argument("Invalid segmented chunk reserved field");
    }
    const std::uint64_t workingDigits = readU64(header, offset);
    const std::uint64_t termCount = readU64(header, offset);
    const std::uint64_t start = readU64(header, offset);
    const std::uint64_t end = readU64(header, offset);
    const std::uint32_t treeLevel = readU32(header, offset);
    const auto compression = static_cast<CompressionAlgorithm>(
        readU16(header, offset)
    );
    const auto checksumAlgorithm = static_cast<ChunkChecksumAlgorithm>(
        readU16(header, offset)
    );
    if (readU16(header, offset) != checksumSize
        || readU16(header, offset) != 0
        || checksumAlgorithm != ChunkChecksumAlgorithm::crc32c)
    {
        throw std::invalid_argument("Invalid segmented chunk checksum header");
    }
    const std::uint64_t uncompressedSize = readU64(header, offset);
    if (readU64(header, offset) != 0)
    {
        throw std::invalid_argument("Invalid segmented stored-size placeholder");
    }
    std::array<checkpoint::IntegerSign, 3> signs{
        static_cast<checkpoint::IntegerSign>(header[offset]),
        static_cast<checkpoint::IntegerSign>(header[offset + 1]),
        static_cast<checkpoint::IntegerSign>(header[offset + 2])
    };
    offset += 3;
    if (header[offset++] != 0)
    {
        throw std::invalid_argument("Invalid segmented chunk reserved field");
    }
    std::array<std::uint64_t, 3> lengths{
        readU64(header, offset),
        readU64(header, offset),
        readU64(header, offset)
    };
    const std::uint32_t checksum = readU32(header, offset);
    if (offset != header.size())
    {
        throw std::logic_error("Segmented chunk header parse invariant failed");
    }
    std::uint64_t expectedSize = checkedAdd(lengths[0], lengths[1]);
    expectedSize = checkedAdd(expectedSize, lengths[2]);
    if (expectedSize != uncompressedSize)
    {
        throw std::invalid_argument("Segmented magnitude lengths do not match");
    }
    if (compression != CompressionAlgorithm::none
        && compression != CompressionAlgorithm::lz4)
    {
        throw std::invalid_argument("Unsupported segmented compression");
    }
    const checkpoint::ComputationIdentity computation{
        algorithm,
        arithmeticVersion,
        formulaVersion,
        requestedDigits,
        guardDigits,
        workingDigits,
        termCount
    };
    const checkpoint::BlockLocation location{start, end, treeLevel};
    return {
        ChunkIdentity::create(computation, location),
        compression,
        uncompressedSize,
        signs,
        lengths,
        checksum
    };
}

std::vector<std::uint8_t> makeRecordHeader(
    std::uint32_t sequence,
    std::uint32_t uncompressedSize,
    std::uint32_t storedSize,
    CompressionAlgorithm encoding,
    std::uint32_t checksum
)
{
    std::vector<std::uint8_t> header;
    header.reserve(SegmentedChunkCodec::recordHeaderSize);
    appendU32(header, sequence);
    appendU32(header, uncompressedSize);
    appendU32(header, storedSize);
    appendU16(header, static_cast<std::uint16_t>(encoding));
    appendU16(header, 0);
    appendU32(header, checksum);
    return header;
}

struct ParsedRecord
{
    std::uint32_t sequence;
    std::uint32_t uncompressedSize;
    std::uint32_t storedSize;
    CompressionAlgorithm encoding;
    std::uint32_t checksum;
};

ParsedRecord parseRecord(std::span<const std::uint8_t> header)
{
    if (header.size() != SegmentedChunkCodec::recordHeaderSize)
    {
        throw std::invalid_argument("Invalid segmented record header size");
    }
    std::size_t offset = 0;
    const std::uint32_t sequence = readU32(header, offset);
    const std::uint32_t uncompressedSize = readU32(header, offset);
    const std::uint32_t storedSize = readU32(header, offset);
    const auto encoding = static_cast<CompressionAlgorithm>(
        readU16(header, offset)
    );
    if (readU16(header, offset) != 0)
    {
        throw std::invalid_argument("Invalid segmented record reserved field");
    }
    const std::uint32_t checksum = readU32(header, offset);
    return {sequence, uncompressedSize, storedSize, encoding, checksum};
}

constexpr std::size_t checksumPassBytes = 1024 * 1024;

/// Smallest stored size of one record holding `raw` bytes. LZ4 cannot exceed
/// a 255:1 ratio, so `ceil(raw / 256)` is a strict lower bound.
std::uint64_t minimumStoredBytes(
    std::uint64_t raw,
    CompressionAlgorithm compression
) noexcept
{
    return compression == CompressionAlgorithm::lz4 ? (raw + 255) / 256 : raw;
}

/// Lower bound of a valid file size for `uncompressed` magnitude bytes.
/// Uses the largest record size, which minimizes the record count.
/// Time and memory complexity: O(1).
std::uint64_t minimumFileBytes(
    std::uint64_t uncompressed,
    CompressionAlgorithm compression
)
{
    std::uint64_t minimum = SegmentedChunkCodec::headerSize;
    if (uncompressed == 0)
    {
        return minimum;
    }
    const std::uint64_t segment = SegmentedChunkCodec::maxSegmentBytes;
    const std::uint64_t records = (uncompressed - 1) / segment + 1;
    const std::uint64_t lastRaw = uncompressed - (records - 1) * segment;
    minimum = checkedAdd(
        minimum,
        records * SegmentedChunkCodec::recordHeaderSize
    );
    minimum = checkedAdd(
        minimum,
        (records - 1) * minimumStoredBytes(segment, compression)
    );
    return checkedAdd(minimum, minimumStoredBytes(lastRaw, compression));
}

} // namespace

ChunkMetadata SegmentedChunkCodec::metadataFor(
    const ChunkIdentity& identity,
    const bigint::GMPInteger& p,
    const bigint::GMPInteger& q,
    const bigint::GMPInteger& t,
    CompressionAlgorithm compression
)
{
    return ChunkMetadata::create(
        identity,
        magnitudeBytes(p, q, t),
        0,
        ChunkChecksumAlgorithm::crc32c,
        0,
        compression,
        formatVersion
    );
}

ChunkMetadata SegmentedChunkCodec::write(
    const std::filesystem::path& path,
    const Chunk& chunk,
    StorageTiming* timing,
    std::size_t segmentBytes
)
{
    if (segmentBytes == 0 || segmentBytes > maxSegmentBytes)
    {
        throw std::invalid_argument("Invalid segmented chunk size");
    }
    chunk.metadata.validate();
    if (chunk.metadata.formatVersion != formatVersion
        || chunk.metadata.storedSize != 0
        || chunk.metadata.checksumValue != 0)
    {
        throw std::invalid_argument("Invalid segmented chunk write metadata");
    }
    const auto expected = metadataFor(
        chunk.metadata.identity,
        chunk.p,
        chunk.q,
        chunk.t,
        chunk.metadata.compression
    );
    if (chunk.metadata.uncompressedSize != expected.uncompressedSize)
    {
        throw std::invalid_argument(
            "Segmented chunk metadata does not match P/Q/T"
        );
    }

    const std::array<std::uint64_t, 3> lengths{
        checkpoint::GMPSerialization::magnitudeSize(chunk.p),
        checkpoint::GMPSerialization::magnitudeSize(chunk.q),
        checkpoint::GMPSerialization::magnitudeSize(chunk.t)
    };
    auto header = makeHeader(chunk, lengths);
    std::fstream output(
        path,
        std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc
    );
    if (!output)
    {
        throw std::runtime_error("Cannot create segmented chunk file");
    }
    writeBytes(output, header);
    std::uint32_t fileChecksum = checkpoint::CRC32C::calculate(header);

    CanonicalSource source(chunk.p, chunk.q, chunk.t);
    std::vector<std::uint8_t> raw(segmentBytes);
    std::vector<std::uint8_t> compressed;
    if (chunk.metadata.compression == CompressionAlgorithm::lz4)
    {
        const int bound = LZ4_compressBound(static_cast<int>(segmentBytes));
        if (bound <= 0)
        {
            throw std::length_error("Invalid LZ4 segment bound");
        }
        compressed.resize(static_cast<std::size_t>(bound));
    }

    std::uint64_t remaining = chunk.metadata.uncompressedSize;
    std::uint64_t storedPayload = 0;
    std::uint32_t sequence = 0;
    while (remaining != 0)
    {
        const auto encodeStarted = std::chrono::steady_clock::now();
        const std::size_t requested = static_cast<std::size_t>(
            std::min<std::uint64_t>(remaining, segmentBytes)
        );
        const std::size_t count = source.read(
            std::span<std::uint8_t>(raw).first(requested)
        );
        if (count != requested)
        {
            throw std::logic_error("Segmented GMP source ended early");
        }
        if (timing != nullptr)
        {
            StorageTiming::add(
                timing->storeGmpEncodeNs,
                std::chrono::steady_clock::now() - encodeStarted
            );
        }

        CompressionAlgorithm encoding = CompressionAlgorithm::none;
        std::span<const std::uint8_t> stored =
            std::span<const std::uint8_t>(raw).first(count);
        if (chunk.metadata.compression == CompressionAlgorithm::lz4)
        {
            const auto compressionStarted = std::chrono::steady_clock::now();
            const int written = LZ4_compress_default(
                reinterpret_cast<const char*>(raw.data()),
                reinterpret_cast<char*>(compressed.data()),
                static_cast<int>(count),
                static_cast<int>(compressed.size())
            );
            if (timing != nullptr)
            {
                StorageTiming::add(
                    timing->storeCompressionNs,
                    std::chrono::steady_clock::now() - compressionStarted
                );
            }
            if (written > 0 && static_cast<std::size_t>(written) < count)
            {
                encoding = CompressionAlgorithm::lz4;
                stored = std::span<const std::uint8_t>(compressed).first(
                    static_cast<std::size_t>(written)
                );
            }
        }

        const std::uint32_t segmentChecksum = checkpoint::CRC32C::calculate(
            std::span<const std::uint8_t>(raw).first(count)
        );
        const auto record = makeRecordHeader(
            sequence,
            static_cast<std::uint32_t>(count),
            static_cast<std::uint32_t>(stored.size()),
            encoding,
            segmentChecksum
        );
        const auto fileWriteStarted = std::chrono::steady_clock::now();
        writeBytes(output, record);
        writeBytes(output, stored);
        if (timing != nullptr)
        {
            StorageTiming::add(
                timing->storeFileWriteNs,
                std::chrono::steady_clock::now() - fileWriteStarted
            );
        }
        fileChecksum = checkpoint::CRC32C::calculate(record, fileChecksum);
        fileChecksum = checkpoint::CRC32C::calculate(stored, fileChecksum);
        storedPayload = checkedAdd(storedPayload, stored.size());
        remaining -= count;
        ++sequence;
    }

    std::array<std::uint8_t, checksumSize> checksumBytes{};
    storeU32(checksumBytes, 0, fileChecksum);
    const auto finalizeStarted = std::chrono::steady_clock::now();
    output.seekp(static_cast<std::streamoff>(checksumOffset));
    writeBytes(output, checksumBytes);
    output.flush();
    output.close();
    if (!output)
    {
        throw std::runtime_error("Cannot finalize segmented chunk file");
    }
    if (timing != nullptr)
    {
        StorageTiming::add(
            timing->storeFileWriteNs,
            std::chrono::steady_clock::now() - finalizeStarted
        );
    }

    return ChunkMetadata::create(
        chunk.metadata.identity,
        chunk.metadata.uncompressedSize,
        storedPayload,
        ChunkChecksumAlgorithm::crc32c,
        fileChecksum,
        chunk.metadata.compression,
        formatVersion
    );
}

Chunk SegmentedChunkCodec::read(
    const std::filesystem::path& path,
    StorageTiming* timing
)
{
    const auto fileReadStarted = std::chrono::steady_clock::now();
    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        throw std::runtime_error("Cannot open segmented chunk file");
    }
    std::array<std::uint8_t, headerSize> header{};
    readBytes(input, header);
    const ParsedHeader parsed = parseHeader(header);

    const std::uintmax_t fileSize = std::filesystem::file_size(path);
    if (fileSize < minimumFileBytes(parsed.uncompressedSize, parsed.compression))
    {
        throw std::invalid_argument(
            "Segmented chunk magnitudes exceed the file size"
        );
    }

    // Verify the whole-file checksum before any value-sized GMP allocation,
    // so a corrupted header cannot trigger an oversized allocation.
    auto checksumHeader = header;
    std::fill(
        checksumHeader.begin() + static_cast<std::ptrdiff_t>(checksumOffset),
        checksumHeader.begin()
            + static_cast<std::ptrdiff_t>(checksumOffset + checksumSize),
        0
    );
    const auto fileCrcStarted = std::chrono::steady_clock::now();
    std::uint32_t fileChecksum = checkpoint::CRC32C::calculate(checksumHeader);
    {
        std::vector<std::uint8_t> buffer(checksumPassBytes);
        while (input)
        {
            input.read(
                reinterpret_cast<char*>(buffer.data()),
                static_cast<std::streamsize>(buffer.size())
            );
            const auto count = static_cast<std::size_t>(input.gcount());
            fileChecksum = checkpoint::CRC32C::calculate(
                std::span<const std::uint8_t>(buffer).first(count),
                fileChecksum
            );
        }
    }
    if (timing != nullptr)
    {
        StorageTiming::add(
            timing->loadCrcNs,
            std::chrono::steady_clock::now() - fileCrcStarted
        );
    }
    if (fileChecksum != parsed.checksum)
    {
        throw std::invalid_argument("Segmented chunk file checksum mismatch");
    }
    input.clear();
    input.seekg(static_cast<std::streamoff>(headerSize));
    if (!input)
    {
        throw std::runtime_error("Cannot rewind segmented chunk file");
    }

    CanonicalBuilder builder(parsed.signs, parsed.lengths);
    std::vector<std::uint8_t> record(recordHeaderSize);
    std::vector<std::uint8_t> stored;
    std::vector<std::uint8_t> raw;
    std::uint64_t decodedBytes = 0;
    std::uint64_t storedPayload = 0;
    std::uint32_t expectedSequence = 0;
    while (decodedBytes != parsed.uncompressedSize)
    {
        readBytes(input, record);
        const ParsedRecord current = parseRecord(record);
        if (current.sequence != expectedSequence++)
        {
            throw std::invalid_argument("Segmented chunk record order mismatch");
        }
        if (current.uncompressedSize == 0
            || current.uncompressedSize > maxSegmentBytes
            || current.uncompressedSize
                > parsed.uncompressedSize - decodedBytes
            || current.storedSize == 0)
        {
            throw std::invalid_argument("Invalid segmented chunk record size");
        }
        if (current.encoding == CompressionAlgorithm::none)
        {
            if (current.storedSize != current.uncompressedSize)
            {
                throw std::invalid_argument("Invalid raw segment size");
            }
        }
        else if (current.encoding != CompressionAlgorithm::lz4
            || parsed.compression != CompressionAlgorithm::lz4)
        {
            throw std::invalid_argument("Invalid segmented record compression");
        }
        const int compressionBound = LZ4_compressBound(
            static_cast<int>(current.uncompressedSize)
        );
        if (compressionBound <= 0
            || current.storedSize > static_cast<std::uint32_t>(compressionBound))
        {
            throw std::invalid_argument("Segmented stored size exceeds bound");
        }

        stored.resize(current.storedSize);
        readBytes(input, stored);

        std::span<const std::uint8_t> decoded;
        if (current.encoding == CompressionAlgorithm::none)
        {
            decoded = stored;
        }
        else
        {
            raw.resize(current.uncompressedSize);
            const auto decompressionStarted = std::chrono::steady_clock::now();
            const int result = LZ4_decompress_safe(
                reinterpret_cast<const char*>(stored.data()),
                reinterpret_cast<char*>(raw.data()),
                static_cast<int>(stored.size()),
                static_cast<int>(raw.size())
            );
            if (timing != nullptr)
            {
                StorageTiming::add(
                    timing->loadDecompressionNs,
                    std::chrono::steady_clock::now() - decompressionStarted
                );
            }
            if (result != static_cast<int>(raw.size()))
            {
                throw std::invalid_argument("LZ4 segmented decode failed");
            }
            decoded = raw;
        }
        const auto segmentCrcStarted = std::chrono::steady_clock::now();
        const std::uint32_t segmentChecksum =
            checkpoint::CRC32C::calculate(decoded);
        if (timing != nullptr)
        {
            StorageTiming::add(
                timing->loadCrcNs,
                std::chrono::steady_clock::now() - segmentCrcStarted
            );
        }
        if (segmentChecksum != current.checksum)
        {
            throw std::invalid_argument("Segmented chunk CRC32C mismatch");
        }

        const auto decodeStarted = std::chrono::steady_clock::now();
        builder.consume(decoded);
        if (timing != nullptr)
        {
            StorageTiming::add(
                timing->loadGmpDecodeNs,
                std::chrono::steady_clock::now() - decodeStarted
            );
        }
        decodedBytes += decoded.size();
        storedPayload = checkedAdd(storedPayload, stored.size());
    }
    if (input.peek() != std::char_traits<char>::eof())
    {
        throw std::invalid_argument("Trailing segmented chunk bytes");
    }
    if (timing != nullptr)
    {
        StorageTiming::add(
            timing->loadFileReadNs,
            std::chrono::steady_clock::now() - fileReadStarted
        );
    }

    auto metadata = ChunkMetadata::create(
        parsed.identity,
        parsed.uncompressedSize,
        storedPayload,
        ChunkChecksumAlgorithm::crc32c,
        parsed.checksum,
        parsed.compression,
        formatVersion
    );
    return builder.finish(std::move(metadata));
}

} // namespace pi::storage
