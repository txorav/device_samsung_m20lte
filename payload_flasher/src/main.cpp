#include "payload_parser.h"

#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#ifdef HAVE_ZSTD
#include <zstd.h>
#endif

#ifdef HAVE_BZ2
#include <bzlib.h>
#endif

#ifdef HAVE_XZ_EMBEDDED
#include <xz.h>
#endif

#ifdef HAVE_OPENSSL
#include <openssl/sha.h>
#endif

namespace {

FILE* g_status_fp = nullptr;

void StatusPrint(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    fprintf(stderr, "[a17-payload] %s\n", buf);
    if (g_status_fp) {
        fprintf(g_status_fp, "ui_print %s\n", buf);
        fflush(g_status_fp);
    }
}

void StatusProgress(double fraction) {
    if (fraction < 0.0) fraction = 0.0;
    if (fraction > 1.0) fraction = 1.0;
    if (g_status_fp) {
        fprintf(g_status_fp, "set_progress %.3f\n", fraction);
        fflush(g_status_fp);
    }
}

bool PreadAll(int fd, uint8_t* dst, size_t len, uint64_t offset) {
    size_t done = 0;
    while (done < len) {
        ssize_t n = pread(fd, dst + done, len - done, static_cast<off_t>(offset + done));
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        done += static_cast<size_t>(n);
    }
    return true;
}

bool PwriteAll(int fd, const uint8_t* src, size_t len, uint64_t offset) {
    size_t done = 0;
    while (done < len) {
        ssize_t n = pwrite(fd, src + done, len - done, static_cast<off_t>(offset + done));
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        done += static_cast<size_t>(n);
    }
    return true;
}

// Generic subprocess decompressor fallback when a codec library isn't linked statically.
bool DecompressViaCommand(const char* cmd, const char* arg1,
                          const std::vector<uint8_t>& in,
                          std::vector<uint8_t>* out,
                          size_t expected_size,
                          std::string* err) {
    int in_pipe[2] = {-1, -1};
    int out_pipe[2] = {-1, -1};
    if (pipe(in_pipe) != 0 || pipe(out_pipe) != 0) {
        if (err) *err = "pipe() failed for external decompressor";
        return false;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(in_pipe[0]); close(in_pipe[1]);
        close(out_pipe[0]); close(out_pipe[1]);
        if (err) *err = "fork() failed for external decompressor";
        return false;
    }

    if (pid == 0) {
        dup2(in_pipe[0], STDIN_FILENO);
        dup2(out_pipe[1], STDOUT_FILENO);
        close(in_pipe[0]); close(in_pipe[1]);
        close(out_pipe[0]); close(out_pipe[1]);
        execlp(cmd, cmd, arg1, static_cast<char*>(nullptr));
        _exit(127);
    }

    close(in_pipe[0]);
    close(out_pipe[1]);

    // Write compressed payload in a forked feeder to avoid pipe deadlock on large chunks
    pid_t writer_pid = fork();
    if (writer_pid == 0) {
        close(out_pipe[0]);
        size_t written = 0;
        while (written < in.size()) {
            ssize_t n = write(in_pipe[1], in.data() + written, in.size() - written);
            if (n <= 0) {
                if (n < 0 && errno == EINTR) continue;
                _exit(1);
            }
            written += static_cast<size_t>(n);
        }
        close(in_pipe[1]);
        _exit(0);
    }
    close(in_pipe[1]);

    out->clear();
    out->reserve(expected_size);
    uint8_t buf[65536];
    while (true) {
        ssize_t n = read(out_pipe[0], buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        out->insert(out->end(), buf, buf + n);
        if (out->size() > expected_size + 1024 * 1024) {
            break;
        }
    }
    close(out_pipe[0]);

    int wstatus = 0;
    waitpid(writer_pid, &wstatus, 0);
    int cstatus = 0;
    waitpid(pid, &cstatus, 0);
    if (!WIFEXITED(cstatus) || WEXITSTATUS(cstatus) != 0) {
        if (err) *err = std::string(cmd) + " decompression failed";
        return false;
    }
    return true;
}

bool DecompressZstd(const std::vector<uint8_t>& in, std::vector<uint8_t>* out,
                    size_t expected_size, std::string* err) {
#ifdef HAVE_ZSTD
    std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)> dctx(ZSTD_createDCtx(), &ZSTD_freeDCtx);
    if (!dctx) {
        if (err) *err = "ZSTD_createDCtx failed";
        return false;
    }
    out->resize(expected_size);
    ZSTD_inBuffer zin{in.data(), in.size(), 0};
    ZSTD_outBuffer zout{out->data(), out->size(), 0};
    while (zin.pos < zin.size) {
        size_t ret = ZSTD_decompressStream(dctx.get(), &zout, &zin);
        if (ZSTD_isError(ret)) {
            if (err) *err = std::string("ZSTD error: ") + ZSTD_getErrorName(ret);
            return false;
        }
        if (ret == 0) break;
        if (zout.pos == zout.size && zin.pos < zin.size) {
            if (err) *err = "ZSTD output exceeded extent size";
            return false;
        }
    }
    out->resize(zout.pos);
    return true;
#else
    return DecompressViaCommand("zstd", "-dc", in, out, expected_size, err);
#endif
}

bool DecompressBz2(const std::vector<uint8_t>& in, std::vector<uint8_t>* out,
                   size_t expected_size, std::string* err) {
#ifdef HAVE_BZ2
    out->resize(expected_size);
    unsigned int dest_len = static_cast<unsigned int>(expected_size);
    int ret = BZ2_bzBuffToBuffDecompress(reinterpret_cast<char*>(out->data()), &dest_len,
                                         reinterpret_cast<char*>(const_cast<uint8_t*>(in.data())),
                                         static_cast<unsigned int>(in.size()), 0, 0);
    if (ret != BZ_OK) {
        if (err) *err = "BZ2 decompression failed with code " + std::to_string(ret);
        return false;
    }
    out->resize(dest_len);
    return true;
#else
    return DecompressViaCommand("bzip2", "-dc", in, out, expected_size, err);
#endif
}

bool DecompressXz(const std::vector<uint8_t>& in, std::vector<uint8_t>* out,
                  size_t expected_size, std::string* err) {
#ifdef HAVE_XZ_EMBEDDED
    static bool crc_init = false;
    if (!crc_init) {
        xz_crc32_init();
        crc_init = true;
    }
    xz_dec* dec = xz_dec_init(XZ_DYNALLOC, 64 * 1024 * 1024);
    if (!dec) {
        if (err) *err = "xz_dec_init failed";
        return false;
    }
    out->resize(expected_size);
    xz_buf b{};
    b.in = in.data();
    b.in_pos = 0;
    b.in_size = in.size();
    b.out = out->data();
    b.out_pos = 0;
    b.out_size = out->size();
    xz_ret ret = xz_dec_run(dec, &b);
    xz_dec_end(dec);
    if (ret != XZ_STREAM_END && ret != XZ_OK) {
        if (err) *err = "XZ decompression failed with code " + std::to_string(ret);
        return false;
    }
    out->resize(b.out_pos);
    return true;
#else
    return DecompressViaCommand("xz", "-dc", in, out, expected_size, err);
#endif
}

bool WriteToExtents(int dst_fd, const std::vector<a17::Extent>& extents,
                    uint32_t block_size, const uint8_t* data, size_t data_len,
                    std::string* err) {
    size_t consumed = 0;
    std::vector<uint8_t> zero_pad(block_size, 0);
    for (const auto& ext : extents) {
        uint64_t byte_off = ext.start_block * block_size;
        uint64_t ext_bytes = ext.num_blocks * block_size;
        uint64_t written_ext = 0;
        if (consumed < data_len) {
            size_t to_write = static_cast<size_t>(std::min<uint64_t>(ext_bytes, data_len - consumed));
            if (!PwriteAll(dst_fd, data + consumed, to_write, byte_off)) {
                if (err) *err = "pwrite failed: " + std::string(strerror(errno));
                return false;
            }
            consumed += to_write;
            written_ext += to_write;
        }
        // Zero-pad remainder of extent to block boundary
        while (written_ext < ext_bytes) {
            size_t chunk = static_cast<size_t>(std::min<uint64_t>(zero_pad.size(), ext_bytes - written_ext));
            if (!PwriteAll(dst_fd, zero_pad.data(), chunk, byte_off + written_ext)) {
                if (err) *err = "pwrite zero-pad failed: " + std::string(strerror(errno));
                return false;
            }
            written_ext += chunk;
        }
    }
    return true;
}

bool ZeroOrDiscardExtents(int dst_fd, const std::vector<a17::Extent>& extents,
                          uint32_t block_size, bool discard, bool is_block_dev,
                          std::string* err) {
    std::vector<uint8_t> zeros(std::max<size_t>(block_size, 256 * 1024), 0);
    for (const auto& ext : extents) {
        uint64_t byte_off = ext.start_block * block_size;
        uint64_t ext_bytes = ext.num_blocks * block_size;
        if (discard && is_block_dev) {
            uint64_t range[2] = {byte_off, ext_bytes};
            if (ioctl(dst_fd, BLKDISCARD, &range) == 0) {
                continue;
            }
        }
        uint64_t done = 0;
        while (done < ext_bytes) {
            size_t chunk = static_cast<size_t>(std::min<uint64_t>(zeros.size(), ext_bytes - done));
            if (!PwriteAll(dst_fd, zeros.data(), chunk, byte_off + done)) {
                if (err) *err = "pwrite zero failed: " + std::string(strerror(errno));
                return false;
            }
            done += chunk;
        }
    }
    return true;
}

void TryUnmountPartition(const std::string& partition_name) {
    std::string mnt = "/" + partition_name;
    umount2(mnt.c_str(), MNT_DETACH);
    if (partition_name == "system") {
        umount2("/system_root", MNT_DETACH);
    }
}

std::string FindBlockDevice(const std::string& partition_name, const std::string& custom_dir) {
    auto candidates = a17::CandidatePartitionPaths(partition_name, custom_dir);
    for (const auto& path : candidates) {
        struct stat st{};
        if (stat(path.c_str(), &st) == 0) {
            return path;
        }
    }
    return "";
}

uint64_t GetTargetCapacity(int fd, bool* is_block_dev) {
    struct stat st{};
    if (fstat(fd, &st) != 0) return 0;
    if (S_ISBLK(st.st_mode)) {
        *is_block_dev = true;
        uint64_t size = 0;
        if (ioctl(fd, BLKGETSIZE64, &size) == 0) return size;
        return 0;
    }
    *is_block_dev = false;
    return static_cast<uint64_t>(st.st_size);
}

#ifdef HAVE_OPENSSL
bool VerifyPartitionHash(int fd, uint64_t size, const std::vector<uint8_t>& expected_hash) {
    if (expected_hash.size() != SHA256_DIGEST_LENGTH || size == 0) return true;
    SHA256_CTX ctx;
    SHA256_Init(&ctx);
    std::vector<uint8_t> buf(256 * 1024);
    uint64_t off = 0;
    while (off < size) {
        size_t chunk = static_cast<size_t>(std::min<uint64_t>(buf.size(), size - off));
        if (!PreadAll(fd, buf.data(), chunk, off)) return false;
        SHA256_Update(&ctx, buf.data(), chunk);
        off += chunk;
    }
    uint8_t digest[SHA256_DIGEST_LENGTH];
    SHA256_Final(digest, &ctx);
    return std::memcmp(digest, expected_hash.data(), SHA256_DIGEST_LENGTH) == 0;
}
#endif

}  // namespace

int main(int argc, char** argv) {
    std::string payload_arg;
    uint64_t payload_offset = 0;
    bool has_offset = false;
    int status_fd = -1;
    bool list_only = false;
    bool dry_run = false;
    bool skip_verify = false;
    std::string only_partition;
    std::string custom_by_name_dir;

    for (int i = 1; i < argc; ++i) {
        std::string arg(argv[i]);
        if (arg.rfind("--payload=", 0) == 0) {
            payload_arg = arg.substr(10);
        } else if (arg.rfind("--offset=", 0) == 0) {
            payload_offset = std::strtoull(arg.substr(9).c_str(), nullptr, 10);
            has_offset = true;
        } else if (arg.rfind("--status_fd=", 0) == 0) {
            status_fd = std::atoi(arg.substr(12).c_str());
        } else if (arg.rfind("--headers=", 0) == 0) {
            // Accepted for update_engine_sideload CLI compatibility
        } else if (arg == "--list") {
            list_only = true;
        } else if (arg == "--dry-run") {
            dry_run = true;
        } else if (arg == "--skip-verify") {
            skip_verify = true;
        } else if (arg.rfind("--partition=", 0) == 0) {
            only_partition = arg.substr(12);
        } else if (arg.rfind("--by-name-dir=", 0) == 0) {
            custom_by_name_dir = arg.substr(14);
        } else if (arg == "--help" || arg == "-h") {
            fprintf(stderr,
                    "Usage: %s --payload=file://<zip_or_payload.bin> [--offset=N] [--status_fd=FD]\n"
                    "          [--list] [--dry-run] [--partition=NAME] [--by-name-dir=DIR] [--skip-verify]\n",
                    argv[0]);
            return 0;
        } else if (payload_arg.empty() && !arg.empty() && arg[0] != '-') {
            payload_arg = arg;
        }
    }

    if (status_fd >= 0) {
        g_status_fp = fdopen(status_fd, "w");
    }

    if (payload_arg.empty()) {
        StatusPrint("Error: --payload argument is required");
        return 1;
    }

    // Strip file:// URI prefix if provided by twrpinstall / skyward
    std::string payload_path = payload_arg;
    if (payload_path.rfind("file://", 0) == 0) {
        payload_path = payload_path.substr(7);
    }

    int src_fd = open(payload_path.c_str(), O_RDONLY);
    if (src_fd < 0) {
        StatusPrint("Error: cannot open payload '%s': %s", payload_path.c_str(), strerror(errno));
        return 1;
    }

    // Auto-detect ZIP archive if --offset was not provided
    uint8_t magic[4] = {};
    if (!has_offset && PreadAll(src_fd, magic, 4, 0) && magic[0] == 'P' && magic[1] == 'K') {
        std::string zerr;
        if (!a17::FindPayloadInZipFile(src_fd, &payload_offset, nullptr, &zerr)) {
            StatusPrint("Error: %s", zerr.c_str());
            close(src_fd);
            return 1;
        }
    }

    uint8_t hdr_buf[24];
    if (!PreadAll(src_fd, hdr_buf, sizeof(hdr_buf), payload_offset)) {
        StatusPrint("Error: failed reading CrAU header at offset %llu",
                    static_cast<unsigned long long>(payload_offset));
        close(src_fd);
        return 1;
    }

    a17::PayloadHeader header;
    std::string err;
    if (!a17::ParsePayloadHeader(hdr_buf, sizeof(hdr_buf), &header, &err)) {
        StatusPrint("Error: %s", err.c_str());
        close(src_fd);
        return 1;
    }

    std::vector<uint8_t> manifest_buf(static_cast<size_t>(header.manifest_size));
    if (!PreadAll(src_fd, manifest_buf.data(), manifest_buf.size(), payload_offset + 24)) {
        StatusPrint("Error: failed reading payload manifest (%llu bytes)",
                    static_cast<unsigned long long>(header.manifest_size));
        close(src_fd);
        return 1;
    }

    a17::DeltaArchiveManifest manifest;
    if (!a17::ParseDeltaArchiveManifest(manifest_buf.data(), manifest_buf.size(), &manifest, &err)) {
        StatusPrint("Error: %s", err.c_str());
        close(src_fd);
        return 1;
    }

    StatusPrint("Android 17 Non-A/B Payload Flasher (m20lte)");
    StatusPrint("Payload v%llu | block_size=%u | partitions=%zu",
                static_cast<unsigned long long>(header.version),
                manifest.block_size,
                manifest.partitions.size());

    if (list_only) {
        for (const auto& p : manifest.partitions) {
            StatusPrint("  - %s: %llu bytes (%zu ops)",
                        p.partition_name.c_str(),
                        static_cast<unsigned long long>(p.new_partition_info.size),
                        p.operations.size());
        }
        close(src_fd);
        return 0;
    }

    // Compute total operations across selected partitions for smooth UI progress
    size_t total_ops = 0;
    for (const auto& p : manifest.partitions) {
        if (!only_partition.empty() && p.partition_name != only_partition) continue;
        total_ops += p.operations.size();
    }
    if (total_ops == 0) {
        StatusPrint("Error: no matching partitions found in payload");
        close(src_fd);
        return 1;
    }

    if (g_status_fp) {
        fprintf(g_status_fp, "progress 1.0 0\n");
        fflush(g_status_fp);
    }

    const uint64_t data_base = payload_offset + header.data_offset_base;
    size_t completed_ops = 0;
    size_t flashed_count = 0;

    for (const auto& part : manifest.partitions) {
        if (!only_partition.empty() && part.partition_name != only_partition) continue;

        std::string dev_path = FindBlockDevice(part.partition_name, custom_by_name_dir);
        if (dev_path.empty()) {
            StatusPrint("Skipping '%s' (no matching physical partition on m20lte)",
                        part.partition_name.c_str());
            completed_ops += part.operations.size();
            StatusProgress(static_cast<double>(completed_ops) / static_cast<double>(total_ops));
            continue;
        }

        StatusPrint("Flashing %s -> %s (%llu MiB)...",
                    part.partition_name.c_str(),
                    dev_path.c_str(),
                    static_cast<unsigned long long>(part.new_partition_info.size / (1024ULL * 1024ULL)));

        if (dry_run) {
            completed_ops += part.operations.size();
            StatusProgress(static_cast<double>(completed_ops) / static_cast<double>(total_ops));
            ++flashed_count;
            continue;
        }

        if (custom_by_name_dir.empty()) {
            TryUnmountPartition(part.partition_name);
        }

        int dst_fd = open(dev_path.c_str(), O_RDWR);
        if (dst_fd < 0) {
            StatusPrint("Error: cannot open target '%s': %s", dev_path.c_str(), strerror(errno));
            close(src_fd);
            return 1;
        }

        bool is_block_dev = false;
        uint64_t capacity = GetTargetCapacity(dst_fd, &is_block_dev);
        if (is_block_dev && capacity > 0 && part.new_partition_info.size > capacity) {
            StatusPrint("Error: '%s' payload (%llu bytes) exceeds physical partition (%llu bytes)",
                        part.partition_name.c_str(),
                        static_cast<unsigned long long>(part.new_partition_info.size),
                        static_cast<unsigned long long>(capacity));
            close(dst_fd);
            close(src_fd);
            return 1;
        }

        std::vector<uint8_t> raw_in;
        std::vector<uint8_t> decoded;

        for (const auto& op : part.operations) {
            uint64_t dst_blocks = 0;
            for (const auto& ext : op.dst_extents) dst_blocks += ext.num_blocks;
            const size_t expected_out = static_cast<size_t>(dst_blocks * manifest.block_size);

            bool ok = false;
            switch (op.type) {
                case a17::OpType::ZERO:
                    ok = ZeroOrDiscardExtents(dst_fd, op.dst_extents, manifest.block_size, false, is_block_dev, &err);
                    break;
                case a17::OpType::DISCARD:
                    ok = ZeroOrDiscardExtents(dst_fd, op.dst_extents, manifest.block_size, true, is_block_dev, &err);
                    break;
                case a17::OpType::REPLACE:
                    raw_in.resize(static_cast<size_t>(op.data_length));
                    if (!PreadAll(src_fd, raw_in.data(), raw_in.size(), data_base + op.data_offset)) {
                        err = "Failed reading REPLACE data";
                        ok = false;
                    } else {
                        ok = WriteToExtents(dst_fd, op.dst_extents, manifest.block_size,
                                            raw_in.data(), raw_in.size(), &err);
                    }
                    break;
                case a17::OpType::REPLACE_ZSTD:
                    raw_in.resize(static_cast<size_t>(op.data_length));
                    if (!PreadAll(src_fd, raw_in.data(), raw_in.size(), data_base + op.data_offset)) {
                        err = "Failed reading REPLACE_ZSTD data";
                        ok = false;
                    } else if (!DecompressZstd(raw_in, &decoded, expected_out, &err)) {
                        ok = false;
                    } else {
                        ok = WriteToExtents(dst_fd, op.dst_extents, manifest.block_size,
                                            decoded.data(), decoded.size(), &err);
                    }
                    break;
                case a17::OpType::REPLACE_XZ:
                    raw_in.resize(static_cast<size_t>(op.data_length));
                    if (!PreadAll(src_fd, raw_in.data(), raw_in.size(), data_base + op.data_offset)) {
                        err = "Failed reading REPLACE_XZ data";
                        ok = false;
                    } else if (!DecompressXz(raw_in, &decoded, expected_out, &err)) {
                        ok = false;
                    } else {
                        ok = WriteToExtents(dst_fd, op.dst_extents, manifest.block_size,
                                            decoded.data(), decoded.size(), &err);
                    }
                    break;
                case a17::OpType::REPLACE_BZ:
                    raw_in.resize(static_cast<size_t>(op.data_length));
                    if (!PreadAll(src_fd, raw_in.data(), raw_in.size(), data_base + op.data_offset)) {
                        err = "Failed reading REPLACE_BZ data";
                        ok = false;
                    } else if (!DecompressBz2(raw_in, &decoded, expected_out, &err)) {
                        ok = false;
                    } else {
                        ok = WriteToExtents(dst_fd, op.dst_extents, manifest.block_size,
                                            decoded.data(), decoded.size(), &err);
                    }
                    break;
                default:
                    err = std::string("Unsupported incremental/delta op ") + a17::OpTypeName(op.type) +
                          " (full OTA payload required for non-A/B flashing)";
                    ok = false;
                    break;
            }

            if (!ok) {
                StatusPrint("Error applying %s on %s: %s",
                            a17::OpTypeName(op.type), part.partition_name.c_str(), err.c_str());
                close(dst_fd);
                close(src_fd);
                return 1;
            }

            ++completed_ops;
            if ((completed_ops % 8 == 0) || completed_ops == total_ops) {
                StatusProgress(static_cast<double>(completed_ops) / static_cast<double>(total_ops));
            }
        }

        fsync(dst_fd);

#ifdef HAVE_OPENSSL
        if (!skip_verify && !part.new_partition_info.hash.empty()) {
            StatusPrint("Verifying SHA-256 of %s...", part.partition_name.c_str());
            if (!VerifyPartitionHash(dst_fd, part.new_partition_info.size, part.new_partition_info.hash)) {
                StatusPrint("Error: SHA-256 verification mismatch on %s!", part.partition_name.c_str());
                close(dst_fd);
                close(src_fd);
                return 1;
            }
        }
#else
        (void)skip_verify;
#endif

        close(dst_fd);
        ++flashed_count;
    }

    close(src_fd);
    if (flashed_count == 0) {
        StatusPrint("Error: no payload partitions matched any physical m20lte partition");
        return 1;
    }

    StatusProgress(1.0);
    StatusPrint("Successfully flashed %zu partition(s) from Android 17 payload!", flashed_count);
    if (g_status_fp) {
        fclose(g_status_fp);
    }
    return 0;
}
