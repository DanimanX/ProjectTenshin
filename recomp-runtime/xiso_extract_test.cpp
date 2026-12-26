/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "xiso_extract.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

constexpr size_t kSector = 2048u;

void put_u16(std::vector<uint8_t> &v, size_t off, uint16_t val)
{
    v[off] = static_cast<uint8_t>(val & 0xFFu);
    v[off + 1] = static_cast<uint8_t>((val >> 8) & 0xFFu);
}

void put_u32(std::vector<uint8_t> &v, size_t off, uint32_t val)
{
    v[off] = static_cast<uint8_t>(val & 0xFFu);
    v[off + 1] = static_cast<uint8_t>((val >> 8) & 0xFFu);
    v[off + 2] = static_cast<uint8_t>((val >> 16) & 0xFFu);
    v[off + 3] = static_cast<uint8_t>((val >> 24) & 0xFFu);
}

void write_dir_entry(
    std::vector<uint8_t> &v,
    size_t table_base,
    size_t rel_off,
    uint16_t left_dw,
    uint16_t right_dw,
    uint32_t sector,
    uint32_t size,
    uint8_t attr,
    const std::string &name)
{
    const size_t o = table_base + rel_off;
    put_u16(v, o + 0, left_dw);
    put_u16(v, o + 2, right_dw);
    put_u32(v, o + 4, sector);
    put_u32(v, o + 8, size);
    v[o + 12] = attr;
    v[o + 13] = static_cast<uint8_t>(name.size());
    std::memcpy(v.data() + o + 14, name.data(), name.size());
}

} // namespace

int main()
{
    // Build a synthetic 36-sector XISO image in temp directory:
    //   sector 32: XDVDFS header pointing to root dir at sector 33
    //   sector 33: root dir with "default.xbe" (sector 34) and dir "sub" (sector 35)
    //   sector 34: payload "XBEH_SYNTHETIC_TEST"
    //   sector 35: sub dir with "data.bin" (sector 36)
    //   sector 36: payload "SUBDIR_OK"
    std::vector<uint8_t> img(37u * kSector, 0u);
    const char magic[20] = {
        'M','I','C','R','O','S','O','F','T','*',
        'X','B','O','X','*','M','E','D','I','A'
    };
    const size_t hdr = 32u * kSector;
    std::memcpy(img.data() + hdr, magic, 20u);
    put_u32(img, hdr + 20u, 33u);          // root sector
    put_u32(img, hdr + 24u, 64u);          // root size
    std::memcpy(img.data() + hdr + 0x7ECu, magic, 20u);

    const std::string xbe_payload = "XBEH_SYNTHETIC_TEST";
    const std::string sub_payload = "SUBDIR_OK";
    write_dir_entry(img, 33u * kSector, 0u, 0u, 7u, 34u,
                    static_cast<uint32_t>(xbe_payload.size()), 0x20u, "default.xbe");
    write_dir_entry(img, 33u * kSector, 28u, 0u, 0u, 35u, 32u, 0x10u, "sub");
    std::memcpy(img.data() + 34u * kSector, xbe_payload.data(), xbe_payload.size());
    write_dir_entry(img, 35u * kSector, 0u, 0u, 0u, 36u,
                    static_cast<uint32_t>(sub_payload.size()), 0x20u, "data.bin");
    std::memcpy(img.data() + 36u * kSector, sub_payload.data(), sub_payload.size());

    const auto tmp = std::filesystem::temp_directory_path() / "recomp_xiso_test";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp, ec);
    const auto iso_path = tmp / "synthetic.iso";
    const auto out_dir = tmp / "out";

    {
        std::ofstream f(iso_path, std::ios::binary);
        f.write(reinterpret_cast<const char *>(img.data()), static_cast<std::streamsize>(img.size()));
    }

    uint64_t part_off = 999u;
    if (!recomp_xiso_probe(iso_path.string().c_str(), &part_off) || part_off != 0u) {
        std::fprintf(stderr, "xiso_extract_test: probe failed\n");
        return 1;
    }

    const RecompXisoResult r = recomp_xiso_extract(
        iso_path.string().c_str(), out_dir.string().c_str(), nullptr, nullptr);
    if (!r.ok || r.files_extracted != 2u ||
        r.bytes_extracted != xbe_payload.size() + sub_payload.size()) {
        std::fprintf(stderr, "xiso_extract_test: extract failed: %s\n", r.error);
        return 1;
    }

    auto read_all = [](const std::filesystem::path &p) {
        std::ifstream f(p, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    };
    if (read_all(out_dir / "default.xbe") != xbe_payload ||
        read_all(out_dir / "sub" / "data.bin") != sub_payload) {
        std::fprintf(stderr, "xiso_extract_test: payload mismatch\n");
        return 1;
    }

    std::filesystem::remove_all(tmp, ec);
    return 0;
}
