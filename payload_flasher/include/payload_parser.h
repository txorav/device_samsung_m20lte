#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace a17 {

// Exact InstallOperation::Type values from AOSP/AERA update_metadata.proto
enum class OpType : uint32_t {
    REPLACE = 0,
    REPLACE_BZ = 1,
    MOVE = 2,
    BSDIFF = 3,
    SOURCE_COPY = 4,
    SOURCE_BSDIFF = 5,
    ZERO = 6,
    DISCARD = 7,
    REPLACE_XZ = 8,
    PUFFDIFF = 9,
    BROTLI_BSDIFF = 10,
    ZUCCHINI = 11,
    LZ4DIFF_BSDIFF = 12,
    LZ4DIFF_PUFFDIFF = 13,
    REPLACE_ZSTD = 14,  // Android 16/17 bounded Zstandard replace operation
    UNKNOWN = 0xFFFFFFFFu,
};

struct Extent {
    uint64_t start_block = 0;
    uint64_t num_blocks = 0;
};

struct InstallOperation {
    OpType type = OpType::UNKNOWN;
    uint64_t data_offset = 0;
    uint64_t data_length = 0;
    std::vector<Extent> dst_extents;
    std::vector<uint8_t> data_sha256_hash;
};

struct PartitionInfo {
    uint64_t size = 0;
    std::vector<uint8_t> hash;
};

struct PartitionUpdate {
    std::string partition_name;
    PartitionInfo new_partition_info;
    std::vector<InstallOperation> operations;
};

struct DeltaArchiveManifest {
    uint32_t block_size = 4096;
    uint64_t signatures_offset = 0;
    uint64_t signatures_size = 0;
    uint32_t minor_version = 0;
    std::vector<PartitionUpdate> partitions;
};

struct PayloadHeader {
    uint64_t version = 0;
    uint64_t manifest_size = 0;
    uint32_t metadata_signature_size = 0;
    uint64_t data_offset_base = 0;  // Byte offset of blob data relative to payload start
};

// Parse CrAU payload header from a buffer of at least 24 bytes.
bool ParsePayloadHeader(const uint8_t* buf, size_t len, PayloadHeader* out, std::string* err);

// Parse protobuf-encoded DeltaArchiveManifest.
bool ParseDeltaArchiveManifest(const uint8_t* data, size_t len, DeltaArchiveManifest* out, std::string* err);

// Locate uncompressed (STORE) payload.bin offset inside an OTA zip file.
// Returns true and sets *payload_offset if found; false otherwise.
bool FindPayloadInZipFile(int fd, uint64_t* payload_offset, uint64_t* payload_size, std::string* err);

// Resolve a logical payload partition name (e.g. "system", "vendor", "boot", "metadata")
// into candidate physical block paths for Samsung Galaxy M20 (m20lte / exynos7904).
std::vector<std::string> CandidatePartitionPaths(const std::string& partition_name,
                                                 const std::string& custom_by_name_dir = "");

// Return human-readable operation name.
const char* OpTypeName(OpType type);

// Format raw bytes as lowercase hex string.
std::string HexEncode(const std::vector<uint8_t>& bytes);

}  // namespace a17
