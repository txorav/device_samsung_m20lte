#include "payload_parser.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <vector>

namespace {

void WriteVarint(std::vector<uint8_t>* out, uint64_t v) {
    while (v >= 0x80u) {
        out->push_back(static_cast<uint8_t>((v & 0x7Fu) | 0x80u));
        v >>= 7;
    }
    out->push_back(static_cast<uint8_t>(v));
}

void WriteTag(std::vector<uint8_t>* out, uint32_t field, uint32_t wire) {
    WriteVarint(out, (static_cast<uint64_t>(field) << 3) | wire);
}

void WriteBytesField(std::vector<uint8_t>* out, uint32_t field, const std::vector<uint8_t>& b) {
    WriteTag(out, field, 2);
    WriteVarint(out, b.size());
    out->insert(out->end(), b.begin(), b.end());
}

void WriteStringField(std::vector<uint8_t>* out, uint32_t field, const std::string& s) {
    WriteTag(out, field, 2);
    WriteVarint(out, s.size());
    out->insert(out->end(), s.begin(), s.end());
}

void WriteUint64Field(std::vector<uint8_t>* out, uint32_t field, uint64_t v) {
    WriteTag(out, field, 0);
    WriteVarint(out, v);
}

void WriteBE32(std::vector<uint8_t>* out, uint32_t v) {
    out->push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    out->push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out->push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out->push_back(static_cast<uint8_t>(v & 0xFF));
}

void WriteBE64(std::vector<uint8_t>* out, uint64_t v) {
    WriteBE32(out, static_cast<uint32_t>(v >> 32));
    WriteBE32(out, static_cast<uint32_t>(v & 0xFFFFFFFFu));
}

void TestHeaderAndManifestParsing() {
    // Build synthetic Android 17 DeltaArchiveManifest with REPLACE, ZERO, DISCARD, and REPLACE_ZSTD (14)
    std::vector<uint8_t> ext0;
    WriteUint64Field(&ext0, 1, 0);  // start_block = 0
    WriteUint64Field(&ext0, 2, 1);  // num_blocks = 1

    std::vector<uint8_t> ext1;
    WriteUint64Field(&ext1, 1, 1);
    WriteUint64Field(&ext1, 2, 2);

    std::vector<uint8_t> op_replace;
    WriteUint64Field(&op_replace, 1, static_cast<uint64_t>(a17::OpType::REPLACE));
    WriteUint64Field(&op_replace, 2, 0);     // data_offset
    WriteUint64Field(&op_replace, 3, 4096);  // data_length
    WriteBytesField(&op_replace, 6, ext0);

    std::vector<uint8_t> op_zstd;
    WriteUint64Field(&op_zstd, 1, static_cast<uint64_t>(a17::OpType::REPLACE_ZSTD));
    WriteUint64Field(&op_zstd, 2, 4096);
    WriteUint64Field(&op_zstd, 3, 128);
    WriteBytesField(&op_zstd, 6, ext1);

    std::vector<uint8_t> op_zero;
    WriteUint64Field(&op_zero, 1, static_cast<uint64_t>(a17::OpType::ZERO));
    WriteBytesField(&op_zero, 6, ext0);

    std::vector<uint8_t> pinfo;
    WriteUint64Field(&pinfo, 1, 12288);
    WriteBytesField(&pinfo, 2, std::vector<uint8_t>{0xde, 0xad, 0xbe, 0xef});

    std::vector<uint8_t> pu;
    WriteStringField(&pu, 1, "system");
    WriteBytesField(&pu, 7, pinfo);
    WriteBytesField(&pu, 8, op_replace);
    WriteBytesField(&pu, 8, op_zstd);
    WriteBytesField(&pu, 8, op_zero);

    std::vector<uint8_t> manifest_bytes;
    WriteUint64Field(&manifest_bytes, 3, 4096);  // block_size
    WriteUint64Field(&manifest_bytes, 12, 9);    // minor_version = 9 (A17 ZSTD)
    WriteBytesField(&manifest_bytes, 13, pu);

    // Build CrAU header
    std::vector<uint8_t> hdr = {'C', 'r', 'A', 'U'};
    WriteBE64(&hdr, 2);
    WriteBE64(&hdr, manifest_bytes.size());
    WriteBE32(&hdr, 256);

    a17::PayloadHeader parsed_hdr;
    std::string err;
    assert(a17::ParsePayloadHeader(hdr.data(), hdr.size(), &parsed_hdr, &err));
    assert(parsed_hdr.version == 2);
    assert(parsed_hdr.manifest_size == manifest_bytes.size());
    assert(parsed_hdr.metadata_signature_size == 256);
    assert(parsed_hdr.data_offset_base == 24 + manifest_bytes.size() + 256);

    a17::DeltaArchiveManifest manifest;
    assert(a17::ParseDeltaArchiveManifest(manifest_bytes.data(), manifest_bytes.size(), &manifest, &err));
    assert(manifest.block_size == 4096);
    assert(manifest.minor_version == 9);
    assert(manifest.partitions.size() == 1);
    assert(manifest.partitions[0].partition_name == "system");
    assert(manifest.partitions[0].new_partition_info.size == 12288);
    assert(a17::HexEncode(manifest.partitions[0].new_partition_info.hash) == "deadbeef");
    assert(manifest.partitions[0].operations.size() == 3);
    assert(manifest.partitions[0].operations[0].type == a17::OpType::REPLACE);
    assert(manifest.partitions[0].operations[1].type == a17::OpType::REPLACE_ZSTD);
    assert(manifest.partitions[0].operations[1].data_offset == 4096);
    assert(manifest.partitions[0].operations[1].dst_extents[0].start_block == 1);
    assert(manifest.partitions[0].operations[1].dst_extents[0].num_blocks == 2);
    assert(manifest.partitions[0].operations[2].type == a17::OpType::ZERO);

    // Invalid magic rejected
    hdr[0] = 'X';
    assert(!a17::ParsePayloadHeader(hdr.data(), hdr.size(), &parsed_hdr, &err));
}

void TestPartitionMapping() {
    auto sys = a17::CandidatePartitionPaths("system");
    assert(!sys.empty());
    assert(sys[0] == "/dev/block/platform/13500000.dwmmc0/by-name/SYSTEM");

    auto meta = a17::CandidatePartitionPaths("metadata");
    assert(!meta.empty());
    assert(meta[0] == "/dev/block/platform/13500000.dwmmc0/by-name/OMR");

    auto custom = a17::CandidatePartitionPaths("boot", "/tmp/test_by_name");
    assert(custom.size() == 2);
    assert(custom[0] == "/tmp/test_by_name/BOOT");
    assert(custom[1] == "/tmp/test_by_name/boot");
}

}  // namespace

int main() {
    TestHeaderAndManifestParsing();
    TestPartitionMapping();
    printf("All payload_parser tests passed!\n");
    return 0;
}
