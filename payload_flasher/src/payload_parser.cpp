#include "payload_parser.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <unistd.h>

namespace a17 {

namespace {

uint32_t ReadBE32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

uint64_t ReadBE64(const uint8_t* p) {
    return (static_cast<uint64_t>(ReadBE32(p)) << 32) | ReadBE32(p + 4);
}

uint16_t ReadLE16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t ReadLE32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

class ProtoReader {
   public:
    ProtoReader(const uint8_t* data, size_t len) : data_(data), len_(len), pos_(0) {}

    bool Eof() const { return pos_ >= len_; }

    bool ReadVarint(uint64_t* out) {
        uint64_t result = 0;
        unsigned shift = 0;
        while (pos_ < len_) {
            uint8_t b = data_[pos_++];
            if (shift >= 64) return false;
            result |= static_cast<uint64_t>(b & 0x7Fu) << shift;
            if ((b & 0x80u) == 0) {
                *out = result;
                return true;
            }
            shift += 7;
        }
        return false;
    }

    bool ReadBytes(const uint8_t** ptr, size_t* out_len) {
        uint64_t n = 0;
        if (!ReadVarint(&n)) return false;
        if (n > len_ - pos_) return false;
        *ptr = data_ + pos_;
        *out_len = static_cast<size_t>(n);
        pos_ += static_cast<size_t>(n);
        return true;
    }

    bool SkipField(uint32_t wire_type) {
        switch (wire_type) {
            case 0: {
                uint64_t dummy = 0;
                return ReadVarint(&dummy);
            }
            case 1:
                if (len_ - pos_ < 8) return false;
                pos_ += 8;
                return true;
            case 2: {
                const uint8_t* p = nullptr;
                size_t n = 0;
                return ReadBytes(&p, &n);
            }
            case 5:
                if (len_ - pos_ < 4) return false;
                pos_ += 4;
                return true;
            default:
                return false;
        }
    }

   private:
    const uint8_t* data_;
    size_t len_;
    size_t pos_;
};

bool ParseExtent(const uint8_t* data, size_t len, Extent* out) {
    ProtoReader r(data, len);
    while (!r.Eof()) {
        uint64_t tag = 0;
        if (!r.ReadVarint(&tag)) return false;
        uint32_t field = static_cast<uint32_t>(tag >> 3);
        uint32_t wire = static_cast<uint32_t>(tag & 0x7u);
        if (field == 1 && wire == 0) {
            if (!r.ReadVarint(&out->start_block)) return false;
        } else if (field == 2 && wire == 0) {
            if (!r.ReadVarint(&out->num_blocks)) return false;
        } else {
            if (!r.SkipField(wire)) return false;
        }
    }
    return true;
}

bool ParsePartitionInfo(const uint8_t* data, size_t len, PartitionInfo* out) {
    ProtoReader r(data, len);
    while (!r.Eof()) {
        uint64_t tag = 0;
        if (!r.ReadVarint(&tag)) return false;
        uint32_t field = static_cast<uint32_t>(tag >> 3);
        uint32_t wire = static_cast<uint32_t>(tag & 0x7u);
        if (field == 1 && wire == 0) {
            if (!r.ReadVarint(&out->size)) return false;
        } else if (field == 2 && wire == 2) {
            const uint8_t* p = nullptr;
            size_t n = 0;
            if (!r.ReadBytes(&p, &n)) return false;
            out->hash.assign(p, p + n);
        } else {
            if (!r.SkipField(wire)) return false;
        }
    }
    return true;
}

bool ParseInstallOperation(const uint8_t* data, size_t len, InstallOperation* out) {
    ProtoReader r(data, len);
    while (!r.Eof()) {
        uint64_t tag = 0;
        if (!r.ReadVarint(&tag)) return false;
        uint32_t field = static_cast<uint32_t>(tag >> 3);
        uint32_t wire = static_cast<uint32_t>(tag & 0x7u);
        if (field == 1 && wire == 0) {
            uint64_t v = 0;
            if (!r.ReadVarint(&v)) return false;
            out->type = static_cast<OpType>(v);
        } else if (field == 2 && wire == 0) {
            if (!r.ReadVarint(&out->data_offset)) return false;
        } else if (field == 3 && wire == 0) {
            if (!r.ReadVarint(&out->data_length)) return false;
        } else if (field == 6 && wire == 2) {
            const uint8_t* p = nullptr;
            size_t n = 0;
            if (!r.ReadBytes(&p, &n)) return false;
            Extent ext;
            if (!ParseExtent(p, n, &ext)) return false;
            out->dst_extents.push_back(ext);
        } else if (field == 8 && wire == 2) {
            const uint8_t* p = nullptr;
            size_t n = 0;
            if (!r.ReadBytes(&p, &n)) return false;
            out->data_sha256_hash.assign(p, p + n);
        } else {
            if (!r.SkipField(wire)) return false;
        }
    }
    return true;
}

bool ParsePartitionUpdate(const uint8_t* data, size_t len, PartitionUpdate* out) {
    ProtoReader r(data, len);
    while (!r.Eof()) {
        uint64_t tag = 0;
        if (!r.ReadVarint(&tag)) return false;
        uint32_t field = static_cast<uint32_t>(tag >> 3);
        uint32_t wire = static_cast<uint32_t>(tag & 0x7u);
        if (field == 1 && wire == 2) {
            const uint8_t* p = nullptr;
            size_t n = 0;
            if (!r.ReadBytes(&p, &n)) return false;
            out->partition_name.assign(reinterpret_cast<const char*>(p), n);
        } else if (field == 7 && wire == 2) {
            const uint8_t* p = nullptr;
            size_t n = 0;
            if (!r.ReadBytes(&p, &n)) return false;
            if (!ParsePartitionInfo(p, n, &out->new_partition_info)) return false;
        } else if (field == 8 && wire == 2) {
            const uint8_t* p = nullptr;
            size_t n = 0;
            if (!r.ReadBytes(&p, &n)) return false;
            InstallOperation op;
            if (!ParseInstallOperation(p, n, &op)) return false;
            out->operations.push_back(std::move(op));
        } else {
            if (!r.SkipField(wire)) return false;
        }
    }
    return !out->partition_name.empty();
}

std::string ToUpper(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string ToLower(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

}  // namespace

bool ParsePayloadHeader(const uint8_t* buf, size_t len, PayloadHeader* out, std::string* err) {
    if (!buf || !out || len < 24) {
        if (err) *err = "Payload header truncated (< 24 bytes)";
        return false;
    }
    if (std::memcmp(buf, "CrAU", 4) != 0) {
        if (err) *err = "Invalid payload magic (expected 'CrAU')";
        return false;
    }
    uint64_t version = ReadBE64(buf + 4);
    if (version != 2) {
        if (err) *err = "Unsupported payload major version: " + std::to_string(version) + " (expected 2)";
        return false;
    }
    uint64_t manifest_size = ReadBE64(buf + 12);
    uint32_t metadata_sig_size = ReadBE32(buf + 20);
    if (manifest_size == 0 || manifest_size > 256ULL * 1024ULL * 1024ULL) {
        if (err) *err = "Invalid manifest_size: " + std::to_string(manifest_size);
        return false;
    }
    out->version = version;
    out->manifest_size = manifest_size;
    out->metadata_signature_size = metadata_sig_size;
    out->data_offset_base = 24ULL + manifest_size + static_cast<uint64_t>(metadata_sig_size);
    return true;
}

bool ParseDeltaArchiveManifest(const uint8_t* data, size_t len, DeltaArchiveManifest* out, std::string* err) {
    if (!data || !out) {
        if (err) *err = "Null manifest buffer";
        return false;
    }
    ProtoReader r(data, len);
    while (!r.Eof()) {
        uint64_t tag = 0;
        if (!r.ReadVarint(&tag)) {
            if (err) *err = "Malformed protobuf tag in DeltaArchiveManifest";
            return false;
        }
        uint32_t field = static_cast<uint32_t>(tag >> 3);
        uint32_t wire = static_cast<uint32_t>(tag & 0x7u);
        if (field == 3 && wire == 0) {
            uint64_t v = 0;
            if (!r.ReadVarint(&v) || v == 0) {
                if (err) *err = "Invalid block_size in manifest";
                return false;
            }
            out->block_size = static_cast<uint32_t>(v);
        } else if (field == 4 && wire == 0) {
            if (!r.ReadVarint(&out->signatures_offset)) return false;
        } else if (field == 5 && wire == 0) {
            if (!r.ReadVarint(&out->signatures_size)) return false;
        } else if (field == 12 && wire == 0) {
            uint64_t v = 0;
            if (!r.ReadVarint(&v)) return false;
            out->minor_version = static_cast<uint32_t>(v);
        } else if (field == 13 && wire == 2) {
            const uint8_t* p = nullptr;
            size_t n = 0;
            if (!r.ReadBytes(&p, &n)) {
                if (err) *err = "Truncated PartitionUpdate entry";
                return false;
            }
            PartitionUpdate pu;
            if (!ParsePartitionUpdate(p, n, &pu)) {
                if (err) *err = "Malformed PartitionUpdate entry";
                return false;
            }
            out->partitions.push_back(std::move(pu));
        } else {
            if (!r.SkipField(wire)) {
                if (err) *err = "Failed skipping unknown field in DeltaArchiveManifest";
                return false;
            }
        }
    }
    return true;
}

bool FindPayloadInZipFile(int fd, uint64_t* payload_offset, uint64_t* payload_size, std::string* err) {
    off_t file_size = lseek(fd, 0, SEEK_END);
    if (file_size < 22) {
        if (err) *err = "File too small to be a ZIP archive";
        return false;
    }

    // Search backwards up to 64 KiB + 22 bytes for End of Central Directory (0x06054b50)
    const size_t search_len = static_cast<size_t>(std::min<off_t>(file_size, 65557));
    std::vector<uint8_t> tail(search_len);
    if (pread(fd, tail.data(), search_len, file_size - static_cast<off_t>(search_len)) !=
        static_cast<ssize_t>(search_len)) {
        if (err) *err = "Failed reading ZIP tail";
        return false;
    }

    ssize_t eocd_pos = -1;
    for (ssize_t i = static_cast<ssize_t>(search_len) - 22; i >= 0; --i) {
        if (ReadLE32(tail.data() + i) == 0x06054b50u) {
            eocd_pos = i;
            break;
        }
    }
    if (eocd_pos < 0) {
        if (err) *err = "ZIP EOCD signature not found";
        return false;
    }

    uint32_t cd_size = ReadLE32(tail.data() + eocd_pos + 12);
    uint32_t cd_offset = ReadLE32(tail.data() + eocd_pos + 16);
    if (cd_size == 0 || static_cast<uint64_t>(cd_offset) + cd_size > static_cast<uint64_t>(file_size)) {
        // Fallback: scan local file headers sequentially from offset 0 (handles ZIP64 simple archives)
        uint64_t off = 0;
        while (off + 30 <= static_cast<uint64_t>(file_size)) {
            uint8_t lfh[30];
            if (pread(fd, lfh, 30, static_cast<off_t>(off)) != 30) break;
            if (ReadLE32(lfh) != 0x04034b50u) break;
            uint16_t method = ReadLE16(lfh + 8);
            uint32_t comp_size = ReadLE32(lfh + 18);
            uint16_t name_len = ReadLE16(lfh + 26);
            uint16_t extra_len = ReadLE16(lfh + 28);
            std::string name(name_len, '\0');
            if (pread(fd, name.data(), name_len, static_cast<off_t>(off + 30)) != name_len) break;
            uint64_t data_off = off + 30 + name_len + extra_len;
            if (name == "payload.bin") {
                if (method != 0) {
                    if (err) *err = "payload.bin in ZIP is compressed (must be stored uncompressed)";
                    return false;
                }
                *payload_offset = data_off;
                if (payload_size) *payload_size = comp_size;
                return true;
            }
            if (comp_size == 0xFFFFFFFFu) break;
            off = data_off + comp_size;
        }
        if (err) *err = "payload.bin not found in ZIP";
        return false;
    }

    std::vector<uint8_t> cd(cd_size);
    if (pread(fd, cd.data(), cd_size, static_cast<off_t>(cd_offset)) != static_cast<ssize_t>(cd_size)) {
        if (err) *err = "Failed reading ZIP central directory";
        return false;
    }

    size_t pos = 0;
    while (pos + 46 <= cd.size()) {
        if (ReadLE32(cd.data() + pos) != 0x02014b50u) break;
        uint16_t method = ReadLE16(cd.data() + pos + 10);
        uint32_t comp_size = ReadLE32(cd.data() + pos + 20);
        uint16_t name_len = ReadLE16(cd.data() + pos + 28);
        uint16_t extra_len = ReadLE16(cd.data() + pos + 30);
        uint16_t comment_len = ReadLE16(cd.data() + pos + 32);
        uint32_t lfh_offset = ReadLE32(cd.data() + pos + 42);
        if (pos + 46 + name_len > cd.size()) break;
        std::string name(reinterpret_cast<const char*>(cd.data() + pos + 46), name_len);
        if (name == "payload.bin") {
            if (method != 0) {
                if (err) *err = "payload.bin in ZIP must be stored uncompressed (method 0)";
                return false;
            }
            uint8_t lfh[30];
            if (pread(fd, lfh, 30, static_cast<off_t>(lfh_offset)) != 30 ||
                ReadLE32(lfh) != 0x04034b50u) {
                if (err) *err = "Invalid local file header for payload.bin";
                return false;
            }
            uint16_t lfh_name_len = ReadLE16(lfh + 26);
            uint16_t lfh_extra_len = ReadLE16(lfh + 28);
            *payload_offset = static_cast<uint64_t>(lfh_offset) + 30 + lfh_name_len + lfh_extra_len;
            if (payload_size) *payload_size = comp_size;
            return true;
        }
        pos += 46 + name_len + extra_len + comment_len;
    }

    if (err) *err = "payload.bin entry not found in ZIP archive";
    return false;
}

std::vector<std::string> CandidatePartitionPaths(const std::string& partition_name,
                                                 const std::string& custom_by_name_dir) {
    std::string lower = ToLower(partition_name);
    std::string upper = ToUpper(partition_name);

    // Samsung Galaxy M20 (m20lte / exynos7904) physical partition aliases
    std::vector<std::string> names;
    auto push_unique = [&](const std::string& n) {
        if (std::find(names.begin(), names.end(), n) == names.end()) {
            names.push_back(n);
        }
    };

    if (lower == "metadata") {
        push_unique("OMR");
        push_unique("METADATA");
        push_unique("metadata");
    } else if (lower == "modem" || lower == "radio") {
        push_unique("RADIO");
        push_unique("radio");
        push_unique("modem");
    } else if (lower == "data" || lower == "userdata") {
        push_unique("USERDATA");
        push_unique("userdata");
    } else {
        push_unique(upper);
        push_unique(lower);
        push_unique(partition_name);
    }

    std::vector<std::string> dirs;
    if (!custom_by_name_dir.empty()) {
        dirs.push_back(custom_by_name_dir);
    } else {
        dirs.push_back("/dev/block/platform/13500000.dwmmc0/by-name");
        dirs.push_back("/dev/block/bootdevice/by-name");
        dirs.push_back("/dev/block/by-name");
    }

    std::vector<std::string> candidates;
    for (const auto& dir : dirs) {
        for (const auto& n : names) {
            candidates.push_back(dir + "/" + n);
        }
    }
    return candidates;
}

const char* OpTypeName(OpType type) {
    switch (type) {
        case OpType::REPLACE: return "REPLACE";
        case OpType::REPLACE_BZ: return "REPLACE_BZ";
        case OpType::MOVE: return "MOVE";
        case OpType::BSDIFF: return "BSDIFF";
        case OpType::SOURCE_COPY: return "SOURCE_COPY";
        case OpType::SOURCE_BSDIFF: return "SOURCE_BSDIFF";
        case OpType::ZERO: return "ZERO";
        case OpType::DISCARD: return "DISCARD";
        case OpType::REPLACE_XZ: return "REPLACE_XZ";
        case OpType::PUFFDIFF: return "PUFFDIFF";
        case OpType::BROTLI_BSDIFF: return "BROTLI_BSDIFF";
        case OpType::ZUCCHINI: return "ZUCCHINI";
        case OpType::LZ4DIFF_BSDIFF: return "LZ4DIFF_BSDIFF";
        case OpType::LZ4DIFF_PUFFDIFF: return "LZ4DIFF_PUFFDIFF";
        case OpType::REPLACE_ZSTD: return "REPLACE_ZSTD";
        default: return "UNKNOWN";
    }
}

std::string HexEncode(const std::vector<uint8_t>& bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (uint8_t b : bytes) {
        out.push_back(kHex[(b >> 4) & 0x0Fu]);
        out.push_back(kHex[b & 0x0Fu]);
    }
    return out;
}

}  // namespace a17
