// SPDX-License-Identifier: GPL-3.0-or-later
// Unit tests for ProjectTenshin's Snapdragon CPU topology classifier and
// Freedreno/Turnip Vulkan persistent SPIR-V shader cache.
#include "thread_affinity.h"
#include "vulkan_freedreno.h"

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

static void test_cpulist_parsing() {
    auto a = projecttenshin::host::parse_cpulist("0-7\n");
    assert(a.size() == 8 && a.front() == 0 && a.back() == 7);

    auto b = projecttenshin::host::parse_cpulist("0,3,5-7");
    assert(b.size() == 5);
    assert(b[0] == 0 && b[1] == 3 && b[2] == 5 && b[3] == 6 && b[4] == 7);

    auto c = projecttenshin::host::parse_cpulist("");
    assert(c.empty());
}

static void test_snapdragon_cluster_classification() {
    // Snapdragon 865 (Retroid Pocket 5): 4x A55 @ 1.8GHz, 3x A77 @ 2.42GHz, 1x A77 @ 2.84GHz
    std::vector<projecttenshin::host::CpuCoreInfo> sd865 = {
        {0, 1804800, true}, {1, 1804800, true}, {2, 1804800, true}, {3, 1804800, true},
        {4, 2419200, true}, {5, 2419200, true}, {6, 2419200, true},
        {7, 2841600, true},
    };
    auto t865 = projecttenshin::host::classify_topology(sd865);
    assert(t865.heterogeneous);
    assert(t865.prime_cores.size() == 1 && t865.prime_cores[0] == 7);
    assert(t865.gold_cores.size() == 4); // cores 4, 5, 6, 7
    assert(t865.silver_cores.size() == 4); // cores 0, 1, 2, 3

    // Snapdragon 8 Gen 2 (AYN Odin 2): 3x A510 @ 2.02GHz, 4x Gold @ 2.8GHz, 1x X3 @ 3.19GHz
    std::vector<projecttenshin::host::CpuCoreInfo> sd8g2 = {
        {0, 2016000, true}, {1, 2016000, true}, {2, 2016000, true},
        {3, 2803200, true}, {4, 2803200, true}, {5, 2803200, true}, {6, 2803200, true},
        {7, 3187200, true},
    };
    auto t8g2 = projecttenshin::host::classify_topology(sd8g2);
    assert(t8g2.heterogeneous);
    assert(t8g2.prime_cores.size() == 1 && t8g2.prime_cores[0] == 7);
    assert(t8g2.gold_cores.size() == 5);
    assert(t8g2.silver_cores.size() == 3);

    // MediaTek Dimensity 700 (Samsung Galaxy A14 5G / MT6833):
    // 6x Cortex-A55 @ 2.0 GHz + 2x Cortex-A76 @ 2.2 GHz
    std::vector<projecttenshin::host::CpuCoreInfo> dimensity700 = {
        {0, 2000000, true}, {1, 2000000, true}, {2, 2000000, true},
        {3, 2000000, true}, {4, 2000000, true}, {5, 2000000, true},
        {6, 2200000, true}, {7, 2200000, true},
    };
    auto td700 = projecttenshin::host::classify_topology(dimensity700);
    assert(td700.heterogeneous);
    assert(td700.prime_cores.size() == 2 && td700.prime_cores[0] == 6 && td700.prime_cores[1] == 7);
    assert(td700.gold_cores.size() == 2); // dual-cluster: perf == big/prime (cores 6, 7)
    assert(td700.silver_cores.size() == 6);

    // MediaTek Dimensity 9000 (MT6983): 4x A510 @ 1.8 GHz, 3x A710 @ 2.85 GHz, 1x X2 @ 3.05 GHz
    std::vector<projecttenshin::host::CpuCoreInfo> dimensity9000 = {
        {0, 1800000, true}, {1, 1800000, true}, {2, 1800000, true}, {3, 1800000, true},
        {4, 2850000, true}, {5, 2850000, true}, {6, 2850000, true},
        {7, 3050000, true},
    };
    auto td9000 = projecttenshin::host::classify_topology(dimensity9000);
    assert(td9000.heterogeneous);
    assert(td9000.prime_cores.size() == 1 && td9000.prime_cores[0] == 7);
    assert(td9000.gold_cores.size() == 4); // cores 4, 5, 6, 7
    assert(td9000.silver_cores.size() == 4);

    // Homogeneous 4-core CPU
    std::vector<projecttenshin::host::CpuCoreInfo> uniform = {
        {0, 1512000, true}, {1, 1512000, true}, {2, 1512000, true}, {3, 1512000, true},
    };
    auto tuni = projecttenshin::host::classify_topology(uniform);
    assert(!tuni.heterogeneous);
    assert(tuni.prime_cores.size() == 4);
}

static void test_mediatek_mali_and_ram_detection() {
    using namespace projecttenshin::vulkan;

    // Samsung Galaxy A14 5G (MediaTek Dimensity 700 / MT6833 + Mali-G57 MC2)
    FreedrenoInfo a14{};
    classify_mobile_soc("Mediatek", "MT6833", "mt6833", "mt6833", a14);
    assert(!a14.is_snapdragon);
    assert(a14.is_mediatek);
    assert(a14.is_mali);
    assert(a14.soc_model == "MT6833");

    // MediaTek Helio G99 (MT6789)
    FreedrenoInfo g99{};
    classify_mobile_soc("MTK", "Helio G99", "mt6789", "mt6789", g99);
    assert(!g99.is_snapdragon);
    assert(g99.is_mediatek);
    assert(g99.is_mali);

    // Qualcomm Snapdragon 8 Gen 2
    FreedrenoInfo sd{};
    classify_mobile_soc("Qualcomm", "SM8550", "kalama", "qcom", sd);
    assert(sd.is_snapdragon);
    assert(!sd.is_mediatek);
    assert(!sd.is_mali);

    // GPU name classification
    assert(is_mali_gpu_name("Mali-G57 MC2"));
    assert(is_mali_gpu_name("Immortalis-G715 MC11"));
    assert(is_mali_gpu_name("PowerVR Rogue GE8320"));
    assert(!is_mali_gpu_name("Adreno (TM) 740"));
    assert(is_adreno_gpu_name("Adreno (TM) 740"));
    assert(is_adreno_gpu_name("Adreno (TM) 825"));
    assert(!is_adreno_gpu_name("Mali-G57 MC2"));
    assert(!is_mali_gpu_name(nullptr));

    // /proc/meminfo parsing (4 GB Galaxy A14 reports ~3.7 GB)
    const uint64_t mb_4g = parse_meminfo_total_mb("MemTotal:        3812456 kB\nMemFree:          412000 kB\n");
    assert(mb_4g == 3723ull);
    assert(mb_4g <= 4608ull);

    const uint64_t mb_12g = parse_meminfo_total_mb("MemTotal:       11845632 kB\n");
    assert(mb_12g == 11568ull);
    assert(mb_12g > 4608ull);
    assert(parse_meminfo_total_mb("") == 0ull);
}

static void test_spirv_disk_cache() {
    namespace pv = projecttenshin::vulkan;
    const auto dir = (std::filesystem::temp_directory_path() / "projecttenshin_spv_cache_test").string();
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);

    const std::string glsl = "#version 450\nvoid main() { gl_Position = vec4(0.0); }\n";
    const std::vector<uint32_t> fake_spv = {0x07230203u, 0x00010000u, 0x0008000au, 0x00000005u, 0x00000000u};

    std::vector<uint32_t> loaded;
    assert(!pv::spirv_cache_load_from_dir(dir, glsl, 0u, loaded));
    assert(pv::spirv_cache_save_to_dir(dir, glsl, 0u, fake_spv));
    assert(pv::spirv_cache_load_from_dir(dir, glsl, 0u, loaded));
    assert(loaded == fake_spv);

    // Different stage must not collide
    loaded.clear();
    assert(!pv::spirv_cache_load_from_dir(dir, glsl, 1u, loaded));

    // Reject invalid SPIR-V magic on save
    const std::vector<uint32_t> bad_spv = {0xdeadbeefu, 1u, 2u};
    assert(!pv::spirv_cache_save_to_dir(dir, glsl, 1u, bad_spv));

    // Reject corrupted cache file on load
    const auto key = pv::spirv_cache_key(glsl, 0u);
    const auto path = pv::spirv_cache_file_path(dir, key, 0u);
    {
        std::ofstream corrupt(path, std::ios::binary | std::ios::trunc);
        corrupt << "corrupted-bytes";
    }
    loaded.clear();
    assert(!pv::spirv_cache_load_from_dir(dir, glsl, 0u, loaded));

    std::filesystem::remove_all(dir, ec);
}

static void test_depth_preference() {
    using projecttenshin::vulkan::DepthPreference;
    using projecttenshin::vulkan::parse_depth_preference;
    assert(parse_depth_preference(nullptr) == DepthPreference::Auto);
    assert(parse_depth_preference("") == DepthPreference::Auto);
    assert(parse_depth_preference("d24s8") == DepthPreference::PreferD24S8);
    assert(parse_depth_preference("D24S8") == DepthPreference::PreferD24S8);
    assert(parse_depth_preference("d32s8") == DepthPreference::PreferD32S8);
    assert(parse_depth_preference("unknown") == DepthPreference::Auto);
}

int main() {
    test_cpulist_parsing();
    test_snapdragon_cluster_classification();
    test_mediatek_mali_and_ram_detection();
    test_spirv_disk_cache();
    test_depth_preference();
    std::printf("ProjectTenshin Linux host-layer tests passed.\n");
    return 0;
}
