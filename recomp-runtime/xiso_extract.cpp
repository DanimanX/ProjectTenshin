/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Native on-the-fly Xbox XISO / Redump XDVDFS extractor.
 * Supports both raw XISO images (partition offset 0) and full Redump/retail
 * Xbox DVD images (game partition at 0x18300000 / 387 MiB, plus XGD2 fallback). */
#include "xiso_extract.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

constexpr uint64_t kSectorSize = 2048ull;
constexpr uint64_t kHeaderSector = 32ull;
constexpr char kMagic[20] = {
    'M', 'I', 'C', 'R', 'O', 'S', 'O', 'F', 'T', '*',
    'X', 'B', 'O', 'X', '*', 'M', 'E', 'D', 'I', 'A'
};
constexpr uint8_t kAttrDirectory = 0x10u;

/* Known XDVDFS partition base offsets:
 *   0x00000000 : trimmed XISO (extract-xiso / xdvdfs)
 *   0x18300000 : full Redump / retail Original Xbox DVD (387 MiB video partition)
 *   0x0FD90000 : XGD2 fallback
 *   0x02080000 : XGD3 fallback */
constexpr uint64_t kCandidateOffsets[] = {
    0x00000000ull,
    0x18300000ull,
    0x0FD90000ull,
    0x02080000ull,
};

struct XisoEntry {
    std::string rel_path;
    uint64_t file_offset = 0;
    uint32_t file_size = 0;
    bool is_dir = false;
};

static uint16_t read_u16_le(const uint8_t *p)
{
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

static uint32_t read_u32_le(const uint8_t *p)
{
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

static bool seek_file(FILE *f, uint64_t offset)
{
#ifdef _WIN32
    return _fseeki64(f, static_cast<__int64>(offset), SEEK_SET) == 0;
#else
    return fseeko(f, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
}

static uint64_t file_length(FILE *f)
{
#ifdef _WIN32
    if (_fseeki64(f, 0, SEEK_END) != 0) return 0;
    const __int64 len = _ftelli64(f);
    return len > 0 ? static_cast<uint64_t>(len) : 0;
#else
    if (fseeko(f, 0, SEEK_END) != 0) return 0;
    const off_t len = ftello(f);
    return len > 0 ? static_cast<uint64_t>(len) : 0;
#endif
}

static bool is_safe_component(const std::string &name)
{
    if (name.empty() || name == "." || name == "..") return false;
    for (unsigned char c : name) {
        if (c < 0x20u || c == '/' || c == '\\' || c == ':' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            return false;
        }
    }
    return true;
}

static bool find_partition(
    FILE *f,
    uint64_t iso_size,
    uint64_t &out_offset,
    uint32_t &out_root_sector,
    uint32_t &out_root_size)
{
    uint8_t header[kSectorSize];
    for (uint64_t base : kCandidateOffsets) {
        const uint64_t hdr_off = base + kHeaderSector * kSectorSize;
        if (hdr_off + kSectorSize > iso_size) continue;
        if (!seek_file(f, hdr_off)) continue;
        if (std::fread(header, 1, kSectorSize, f) != kSectorSize) continue;
        if (std::memcmp(header, kMagic, sizeof(kMagic)) == 0 &&
            std::memcmp(header + 0x7ECu, kMagic, sizeof(kMagic)) == 0) {
            out_offset = base;
            out_root_sector = read_u32_le(header + 20u);
            out_root_size = read_u32_le(header + 24u);
            return true;
        }
    }
    return false;
}

static bool walk_directory(
    FILE *f,
    uint64_t iso_size,
    uint64_t part_offset,
    uint32_t dir_sector,
    uint32_t dir_size,
    const std::string &prefix,
    int depth,
    std::vector<XisoEntry> &entries,
    std::string &error)
{
    if (depth > 32) {
        error = "XISO directory nesting exceeds limit";
        return false;
    }
    if (dir_size == 0u) return true;
    if (dir_size > 16u * 1024u * 1024u) {
        error = "XISO directory table exceeds 16 MiB";
        return false;
    }
    const uint64_t table_off = part_offset + static_cast<uint64_t>(dir_sector) * kSectorSize;
    if (table_off + dir_size > iso_size) {
        error = "XISO directory table extends past end of image";
        return false;
    }

    std::vector<uint8_t> table(dir_size);
    if (!seek_file(f, table_off) || std::fread(table.data(), 1, dir_size, f) != dir_size) {
        error = "Failed to read XISO directory table";
        return false;
    }

    std::vector<uint32_t> stack;
    std::unordered_set<uint32_t> visited;
    stack.push_back(0u);

    while (!stack.empty()) {
        const uint32_t node_off = stack.back();
        stack.pop_back();
        if (node_off == 0xFFFFu * 4u || node_off + 14u > dir_size) continue;
        if (!visited.insert(node_off).second) continue;

        const uint8_t *p = table.data() + node_off;
        const uint16_t left = read_u16_le(p + 0u);
        const uint16_t right = read_u16_le(p + 2u);
        const uint32_t sector = read_u32_le(p + 4u);
        const uint32_t size = read_u32_le(p + 8u);
        const uint8_t attr = p[12u];
        const uint8_t name_len = p[13u];

        if (left != 0u && left != 0xFFFFu) {
            stack.push_back(static_cast<uint32_t>(left) * 4u);
        }
        if (right != 0u && right != 0xFFFFu) {
            stack.push_back(static_cast<uint32_t>(right) * 4u);
        }

        if (name_len == 0u || node_off + 14u + name_len > dir_size) continue;
        std::string name(reinterpret_cast<const char *>(p + 14u), name_len);
        if (!is_safe_component(name)) {
            error = "Unsafe path component in XISO: " + name;
            return false;
        }

        const std::string rel = prefix.empty() ? name : (prefix + "/" + name);
        if ((attr & kAttrDirectory) != 0u) {
            entries.push_back(XisoEntry{rel, 0u, 0u, true});
            if (!walk_directory(f, iso_size, part_offset, sector, size, rel, depth + 1, entries, error)) {
                return false;
            }
        } else {
            const uint64_t foff = part_offset + static_cast<uint64_t>(sector) * kSectorSize;
            if (size > 0u && foff + size > iso_size) {
                error = "File extends past end of XISO: " + rel;
                return false;
            }
            entries.push_back(XisoEntry{rel, foff, size, false});
        }
    }
    return true;
}

static void set_error(RecompXisoResult &res, const std::string &msg)
{
    res.ok = false;
    std::snprintf(res.error, sizeof(res.error), "%s", msg.c_str());
}

} // namespace

extern "C" {

bool recomp_xiso_probe(const char *iso_path, uint64_t *out_partition_offset)
{
    if (!iso_path || iso_path[0] == '\0') return false;
    FILE *f = std::fopen(iso_path, "rb");
    if (!f) return false;
    const uint64_t iso_size = file_length(f);
    uint64_t part_off = 0;
    uint32_t root_sec = 0, root_sz = 0;
    const bool found = find_partition(f, iso_size, part_off, root_sec, root_sz);
    std::fclose(f);
    if (found && out_partition_offset) {
        *out_partition_offset = part_off;
    }
    return found;
}

RecompXisoResult recomp_xiso_extract(
    const char *iso_path,
    const char *dest_dir,
    RecompXisoProgressFn progress_cb,
    void *user_data)
{
    RecompXisoResult res{};
    if (!iso_path || !dest_dir || iso_path[0] == '\0' || dest_dir[0] == '\0') {
        set_error(res, "Invalid ISO or destination path");
        return res;
    }

    FILE *in = std::fopen(iso_path, "rb");
    if (!in) {
        set_error(res, std::string("Cannot open ISO: ") + iso_path);
        return res;
    }

    const uint64_t iso_size = file_length(in);
    uint64_t part_off = 0;
    uint32_t root_sec = 0, root_sz = 0;
    if (!find_partition(in, iso_size, part_off, root_sec, root_sz)) {
        std::fclose(in);
        set_error(res, "Not a valid Xbox XISO / XDVDFS image (MICROSOFT*XBOX*MEDIA header missing)");
        return res;
    }
    res.partition_offset = part_off;

    std::vector<XisoEntry> entries;
    std::string walk_err;
    if (!walk_directory(in, iso_size, part_off, root_sec, root_sz, "", 0, entries, walk_err)) {
        std::fclose(in);
        set_error(res, walk_err);
        return res;
    }

    size_t total_files = 0;
    uint64_t total_bytes = 0;
    for (const auto &e : entries) {
        if (!e.is_dir) {
            ++total_files;
            total_bytes += e.file_size;
        }
    }

    std::error_code ec;
    const std::filesystem::path root_out(dest_dir);
    std::filesystem::create_directories(root_out, ec);
    if (ec) {
        std::fclose(in);
        set_error(res, "Cannot create output directory: " + ec.message());
        return res;
    }

    std::vector<uint8_t> buf(1024u * 1024u);
    size_t files_done = 0;
    uint64_t bytes_done = 0;

    for (const auto &e : entries) {
        const std::filesystem::path target = root_out / std::filesystem::path(e.rel_path);
        if (e.is_dir) {
            std::filesystem::create_directories(target, ec);
            if (ec) {
                std::fclose(in);
                set_error(res, "Failed to create directory: " + e.rel_path);
                return res;
            }
            continue;
        }
        std::filesystem::create_directories(target.parent_path(), ec);
        FILE *out = std::fopen(target.string().c_str(), "wb");
        if (!out) {
            std::fclose(in);
            set_error(res, "Failed to create output file: " + e.rel_path);
            return res;
        }

        if (e.file_size > 0u) {
            if (!seek_file(in, e.file_offset)) {
                std::fclose(out);
                std::fclose(in);
                set_error(res, "Seek failed while reading: " + e.rel_path);
                return res;
            }
            uint32_t remaining = e.file_size;
            while (remaining > 0u) {
                const size_t chunk = std::min<size_t>(remaining, buf.size());
                if (std::fread(buf.data(), 1, chunk, in) != chunk ||
                    std::fwrite(buf.data(), 1, chunk, out) != chunk) {
                    std::fclose(out);
                    std::fclose(in);
                    set_error(res, "I/O error while extracting: " + e.rel_path);
                    return res;
                }
                remaining -= static_cast<uint32_t>(chunk);
                bytes_done += chunk;
                if (progress_cb) {
                    progress_cb(files_done, total_files, bytes_done, total_bytes, e.rel_path.c_str(), user_data);
                }
            }
        }
        std::fclose(out);
        ++files_done;
        if (progress_cb) {
            progress_cb(files_done, total_files, bytes_done, total_bytes, e.rel_path.c_str(), user_data);
        }
    }

    std::fclose(in);
    res.ok = true;
    res.files_extracted = files_done;
    res.bytes_extracted = bytes_done;
    return res;
}

} /* extern "C" */
