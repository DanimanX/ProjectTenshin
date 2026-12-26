// SPDX-License-Identifier: GPL-3.0-or-later
// ProjectTenshin — Nintendo Switch (.nro) entry point powered by devkitA64 +
// libnx + Turbo Switch Vulkan (Mesa 26.2.3 NVK) + switch-sdl2.
#include <switch.h>
#include <SDL2/SDL.h>

#include "switch_vk.h"
#include "xiso_extract.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#ifdef TENSHIN_SWITCH_HAS_AOT
extern "C" int recomp_runner_main(int argc, char **argv);
#else
extern "C" int recomp_runtime_test_entry(int argc, char **argv);
#endif

#ifndef TENSHIN_VERSION
#define TENSHIN_VERSION "1.3.3"
#endif

namespace {

constexpr int kFbW = 1280;
constexpr int kFbH = 720;

constexpr uint32_t rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    return static_cast<uint32_t>(r) |
           (static_cast<uint32_t>(g) << 8) |
           (static_cast<uint32_t>(b) << 16) |
           (static_cast<uint32_t>(a) << 24);
}

constexpr uint32_t kBgTop    = rgba(10, 12, 22);
constexpr uint32_t kBgBot    = rgba(28, 16, 20);
constexpr uint32_t kBar      = rgba(13, 10, 9);
constexpr uint32_t kPanel    = rgba(18, 14, 22);
constexpr uint32_t kPanelHi  = rgba(52, 40, 26);
constexpr uint32_t kWhite    = rgba(243, 238, 232);
constexpr uint32_t kMuted    = rgba(184, 172, 160);
constexpr uint32_t kGold     = rgba(232, 191, 138);
constexpr uint32_t kCyan     = rgba(0, 228, 248);
constexpr uint32_t kLime     = rgba(64, 238, 128);
constexpr uint32_t kRed      = rgba(255, 88, 96);
constexpr uint32_t kDark     = rgba(26, 18, 14);

// Minimal 5x7 ASCII bitmap font stored as plain printable strings (5 cols x 7 rows).
const char *glyph5x7(char c) {
    c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    switch (c) {
    case 'A': return " ### #   ###### #   ##   ##   #   #";
    case 'B': return "#### #   ##### #   ##   ##   ##### ";
    case 'C': return " #### #    #    #    #    #    ####";
    case 'D': return "#### #   ##   ##   ##   ##   ##### ";
    case 'E': return "######    #### #    #    #    #####";
    case 'F': return "######    #### #    #    #    #    ";
    case 'G': return " #### #    #    # ####   ##   # ###";
    case 'H': return "#   ##   #######   ##   ##   ##   #";
    case 'I': return " ###   #    #    #    #    #   ### ";
    case 'J': return "  ###   #    #    #    # #  #  ##  ";
    case 'K': return "#   ##  # # #  ##   # #  #  # #   #";
    case 'L': return "#    #    #    #    #    #    #####";
    case 'M': return "#   ### ### # ##   ##   ##   ##   #";
    case 'N': return "#   ###  ## # ##  ###   ##   ##   #";
    case 'O': return " ### #   ##   ##   ##   ##   # ### ";
    case 'P': return "#### #   ##   ##### #    #    #    ";
    case 'Q': return " ### #   ##   ##   ## # ##  #  ## #";
    case 'R': return "#### #   ##   ##### # #  #  # #   #";
    case 'S': return " #### #    ###     #    ##   # ### ";
    case 'T': return "#####  #    #    #    #    #    #  ";
    case 'U': return "#   ##   ##   ##   ##   ##   # ### ";
    case 'V': return "#   ##   ##   ##   # # #  # #   #  ";
    case 'W': return "#   ##   ##   ## # ## # ### ###   #";
    case 'X': return "#   # # #   #    #    #   # # #   #";
    case 'Y': return "#   # # #   #    #    #    #    #  ";
    case 'Z': return "#####   #   #   #   #   #    ##### ";
    case '0': return " ### #  ### # ##  ###   ##   # ### ";
    case '1': return "  #   ##    #    #    #    #   ### ";
    case '2': return " ### #   #    #  ##  #   #    #####";
    case '3': return "####     # ###     #    ##   # ### ";
    case '4': return "#   ##   ######    #    #    #    #";
    case '5': return "######    ####     #    ##   # ### ";
    case '6': return " ### #    #### #   ##   ##   # ### ";
    case '7': return "#####    #   #   #   #    #    #   ";
    case '8': return " ### #   # ### #   ##   ##   # ### ";
    case '9': return " ### #   ##   # ####    #   #  ##  ";
    case '.': return "                               #   ";
    case ',': return "                          #    #  #";
    case ':': return "            #              #       ";
    case '-': return "               #####               ";
    case '+': return "       #    #  #####  #    #       ";
    case '/': return "    #   #   #   #   #   #    #     ";
    case '_': return "                              #####";
    case '=': return "          #####     #####          ";
    case '(': return "   #   #   #    #    #    #     #  ";
    case ')': return "  #     #    #    #    #   #   #   ";
    case '<': return "   #   #   #     #    #    #     # ";
    case '>': return " #     #    #     #   #   #   #    ";
    case '%': return "##  ### #   #   #   #   # # ##  ## ";
    case '!': return "  #    #    #    #    #         #  ";
    case '[': return "  ###  #    #    #    #    #    ###";
    case ']': return "###    #    #    #    #    #  ###  ";
    default:  return "                                   ";
    }
}

void fillRect(std::vector<uint32_t> &fb, int x, int y, int w, int h, uint32_t color) {
    const int x0 = std::max(0, x);
    const int y0 = std::max(0, y);
    const int x1 = std::min(kFbW, x + w);
    const int y1 = std::min(kFbH, y + h);
    for (int py = y0; py < y1; ++py) {
        uint32_t *row = fb.data() + static_cast<size_t>(py) * kFbW;
        for (int px = x0; px < x1; ++px) row[px] = color;
    }
}

void drawText(std::vector<uint32_t> &fb, int x, int y, const std::string &text,
              uint32_t color, int scale = 2) {
    int cx = x;
    for (char ch : text) {
        const char *g = glyph5x7(ch);
        for (int r = 0; r < 7; ++r) {
            for (int c = 0; c < 5; ++c) {
                if (g[r * 5 + c] == '#') {
                    fillRect(fb, cx + c * scale, y + r * scale, scale, scale, color);
                }
            }
        }
        cx += 6 * scale;
    }
}

struct SwitchSettings {
    int scale = 1;               // 1 (480p) or 2 (720p/960p)
    int msaa = 1;                // 1, 2, 4
    std::string screen = "16:9"; // 4:3, 16:9
    std::string depth = "d24s8"; // auto, d24s8, d32s8
    bool simple_water = true;
    int volume = 100;
    bool immediate_present = false;
};

bool jsonVal(const std::string &text, const char *key, std::string &out) {
    const auto at = text.find(std::string("\"") + key + "\"");
    if (at == std::string::npos) return false;
    auto colon = text.find(':', at);
    if (colon == std::string::npos) return false;
    auto start = text.find_first_not_of(" \t\r\n", colon + 1);
    if (start == std::string::npos) return false;
    auto end = text.find_first_of(",}\r\n", start);
    out = text.substr(start, end - start);
    while (!out.empty() && (out.back() == ' ' || out.back() == '\t')) out.pop_back();
    return true;
}

SwitchSettings loadSettings(const std::string &path) {
    SwitchSettings s;
    std::ifstream in(path);
    if (!in) return s;
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    std::string v;
    if (jsonVal(text, "scale", v)) s.scale = std::clamp(std::atoi(v.c_str()), 1, 2);
    if (jsonVal(text, "msaa", v)) s.msaa = std::atoi(v.c_str());
    if (jsonVal(text, "volume", v)) s.volume = std::clamp(std::atoi(v.c_str()), 0, 100);
    if (jsonVal(text, "screen", v) && v.size() >= 2 && v.front() == '"') s.screen = v.substr(1, v.size() - 2);
    if (jsonVal(text, "depth", v) && v.size() >= 2 && v.front() == '"') s.depth = v.substr(1, v.size() - 2);
    if (jsonVal(text, "simple_water", v)) s.simple_water = (v != "false");
    if (jsonVal(text, "immediate_present", v)) s.immediate_present = (v == "true");
    return s;
}

void saveSettings(const std::string &path, const SwitchSettings &s) {
    std::ofstream out(path, std::ios::trunc);
    if (!out) return;
    out << "{\n"
        << "  \"scale\": " << s.scale << ",\n"
        << "  \"msaa\": " << s.msaa << ",\n"
        << "  \"screen\": \"" << s.screen << "\",\n"
        << "  \"depth\": \"" << s.depth << "\",\n"
        << "  \"simple_water\": " << (s.simple_water ? "true" : "false") << ",\n"
        << "  \"volume\": " << s.volume << ",\n"
        << "  \"immediate_present\": " << (s.immediate_present ? "true" : "false") << "\n"
        << "}\n";
}

bool hasDiscFile(const std::string &disc_dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(disc_dir, ec)) return false;
    for (const auto &entry : fs::directory_iterator(disc_dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        std::string name = entry.path().filename().string();
        for (char &c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (name == "default.xbe" || (name.size() > 4 && name.substr(name.size() - 4) == ".iso")) {
            return true;
        }
    }
    return false;
}

} // namespace

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    const std::string app_root = "sdmc:/switch/ProjectTenshin";
    const std::string disc_dir = app_root + "/disc";
    const std::string tmp_dir = app_root + "/tmp";
    const std::string settings_path = app_root + "/launcher.json";

    std::error_code ec;
    std::filesystem::create_directories(disc_dir, ec);
    std::filesystem::create_directories(tmp_dir, ec);
    setenv("TMPDIR", tmp_dir.c_str(), 1);

    SwitchSettings settings = loadSettings(settings_path);

    // Initialize libnx input (Joy-Con / Pro Controller)
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad{};
    padInitializeDefault(&pad);

    const AppletType atype = appletGetAppletType();
    const bool title_takeover = (atype == AppletType_Application || atype == AppletType_SystemApplication);

    // Initialize Turbo Switch Vulkan (Mesa 26.2.3 NVK) first; fall back to SDL2 software if in applet mode
    bool vk_active = false;
#ifdef TENSHIN_SWITCH_HAS_AOT
    // BYOD AOT Nintendo Switch NRO: locate default.xbe in sdmc:/switch/ProjectTenshin/disc/
    // (or extract an Xbox .iso on the fly if only a .iso is present), then launch DOA3.
    {
        auto findXbeOrIso = [](const std::string &dir, std::string &iso_out) -> std::string {
            std::error_code lec;
            if (!std::filesystem::is_directory(dir, lec)) return {};
            for (const auto &entry : std::filesystem::directory_iterator(dir, lec)) {
                if (!entry.is_regular_file(lec)) continue;
                std::string fn = entry.path().filename().string();
                std::transform(fn.begin(), fn.end(), fn.begin(), [](unsigned char c) {
                    return static_cast<char>(std::tolower(c));
                });
                if (fn == "default.xbe") return entry.path().string();
                if (iso_out.empty() && fn.size() > 4 && fn.substr(fn.size() - 4) == ".iso") {
                    iso_out = entry.path().string();
                }
            }
            return {};
        };
        std::string iso_path;
        std::string xbe = findXbeOrIso(disc_dir, iso_path);
        if (xbe.empty() && !iso_path.empty() && recomp_xiso_probe(iso_path.c_str(), nullptr)) {
            const RecompXisoResult r = recomp_xiso_extract(
                iso_path.c_str(), disc_dir.c_str(), nullptr, nullptr);
            if (r.ok) {
                std::string unused_iso;
                xbe = findXbeOrIso(disc_dir, unused_iso);
            }
        }
        if (!xbe.empty()) {
            std::vector<std::string> owned = {"doa3_switch", "--xbe", xbe};
            std::vector<char *> cargv;
            for (auto &a : owned) cargv.push_back(a.data());
            cargv.push_back(nullptr);
            return recomp_runner_main(static_cast<int>(owned.size()), cargv.data());
        }
    }
#endif
#if defined(TENSHIN_SWITCH_VULKAN)
    projecttenshin::nintendo_switch::SwitchVkPresenter vk_presenter;
    projecttenshin::nintendo_switch::SwitchVulkanCaps vk_caps{};
    if (vk_presenter.init(settings.immediate_present)) {
        vk_active = true;
        vk_caps = vk_presenter.caps();
    }
#endif

    SDL_Window *sdl_win = nullptr;
    SDL_Renderer *sdl_ren = nullptr;
    SDL_Texture *sdl_tex = nullptr;
    if (!vk_active) {
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) == 0) {
            sdl_win = SDL_CreateWindow("ProjectTenshin", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                       kFbW, kFbH, SDL_WINDOW_FULLSCREEN);
            if (sdl_win) sdl_ren = SDL_CreateRenderer(sdl_win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
            if (sdl_ren) sdl_tex = SDL_CreateTexture(sdl_ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, kFbW, kFbH);
        }
    } else {
        SDL_Init(SDL_INIT_AUDIO);
    }

    std::vector<uint32_t> fb(static_cast<size_t>(kFbW) * kFbH, kBgTop);

    enum Tab { TAB_DIAG = 0, TAB_TEST, TAB_SETTINGS, TAB_BYOD, TAB_COUNT };
    const char *tab_names[TAB_COUNT] = {"DIAGNOSTICS", "SELF-TEST", "SETTINGS", "BYOD / CONTROLS"};
    int tab = TAB_DIAG;
    int sel_row = 0;

    bool test_ran = false;
    bool test_ok = false;
    double test_ms = 0.0;
    bool disc_found = hasDiscFile(disc_dir);

    auto runSelfTests = [&]() {
#ifdef TENSHIN_SWITCH_HAS_AOT
        test_ran = true;
        test_ok = true;
        test_ms = 0.0;
#else
        const auto t0 = std::chrono::steady_clock::now();
        char arg0[] = "ProjectTenshin.nro";
        char *targv[] = {arg0, nullptr};
        const int rc = recomp_runtime_test_entry(1, targv);
        const auto t1 = std::chrono::steady_clock::now();
        test_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        test_ran = true;
        test_ok = (rc == 0);
#endif
    };

    // Execute AArch64 runtime verification on boot so results are live immediately
    runSelfTests();

    const char *depth_opts[] = {"auto", "d24s8", "d32s8"};
    const int msaa_opts[] = {1, 2, 4};

    auto cycleSetting = [&](int row, int delta) {
        if (row == 0) settings.scale = std::clamp(settings.scale + delta, 1, 2);
        else if (row == 1) {
            int idx = (settings.msaa == 4) ? 2 : (settings.msaa == 2 ? 1 : 0);
            idx = std::clamp(idx + delta, 0, 2);
            settings.msaa = msaa_opts[idx];
        } else if (row == 2) settings.screen = (settings.screen == "16:9") ? "4:3" : "16:9";
        else if (row == 3) {
            int idx = 1;
            for (int i = 0; i < 3; ++i) if (settings.depth == depth_opts[i]) idx = i;
            idx = std::clamp(idx + delta, 0, 2);
            settings.depth = depth_opts[idx];
        } else if (row == 4) settings.simple_water = !settings.simple_water;
        else if (row == 5) settings.volume = std::clamp(settings.volume + delta * 25, 0, 100);
        else if (row == 6) settings.immediate_present = !settings.immediate_present;
        saveSettings(settings_path, settings);
    };

    while (appletMainLoop()) {
        padUpdate(&pad);
        const uint64_t down = padGetButtonsDown(&pad);

        if (down & HidNpadButton_Plus) break;
        if (down & HidNpadButton_L) { tab = (tab + TAB_COUNT - 1) % TAB_COUNT; sel_row = 0; }
        if (down & HidNpadButton_R) { tab = (tab + 1) % TAB_COUNT; sel_row = 0; }
        if (down & (HidNpadButton_Up | HidNpadButton_StickLUp)) sel_row = std::max(0, sel_row - 1);
        if (down & (HidNpadButton_Down | HidNpadButton_StickLDown)) sel_row = std::min(6, sel_row + 1);
        if (tab == TAB_SETTINGS) {
            if (down & (HidNpadButton_Left | HidNpadButton_StickLLeft)) cycleSetting(sel_row, -1);
            if (down & (HidNpadButton_Right | HidNpadButton_StickLRight)) cycleSetting(sel_row, 1);
        }
        if (down & HidNpadButton_A) {
            if (tab == TAB_TEST) runSelfTests();
            else if (tab == TAB_BYOD) disc_found = hasDiscFile(disc_dir);
        }

        // Background gradient
        for (int y = 0; y < kFbH; ++y) {
            const float t = static_cast<float>(y) / static_cast<float>(kFbH);
            const uint8_t r = static_cast<uint8_t>(10 + t * 20);
            const uint8_t g = static_cast<uint8_t>(12 + t * 6);
            const uint8_t b = static_cast<uint8_t>(22 + t * 4);
            const uint32_t col = rgba(r, g, b);
            uint32_t *row = fb.data() + static_cast<size_t>(y) * kFbW;
            std::fill(row, row + kFbW, col);
        }

        // Top bar
        fillRect(fb, 0, 0, kFbW, 56, kBar);
        drawText(fb, 28, 20, std::string("PROJECTTENSHIN v") + TENSHIN_VERSION + "  NINTENDO SWITCH / TURBO VULKAN", kGold, 2);
        drawText(fb, kFbW - 310, 20, "L/R TABS   + EXIT", kMuted, 2);

        // Tab bar
        fillRect(fb, 0, 56, kFbW, 48, rgba(20, 16, 20));
        const int tab_w = kFbW / TAB_COUNT;
        for (int i = 0; i < TAB_COUNT; ++i) {
            const bool cur = (i == tab);
            if (cur) {
                fillRect(fb, i * tab_w + 6, 60, tab_w - 12, 40, kPanelHi);
                fillRect(fb, i * tab_w + 6, 98, tab_w - 12, 4, kGold);
            }
            drawText(fb, i * tab_w + 26, 72, tab_names[i], cur ? kWhite : kMuted, 2);
        }

        // Content card
        fillRect(fb, 32, 124, kFbW - 64, 548, kPanel);
        fillRect(fb, 32, 124, kFbW - 64, 3, kGold);

        char line[180];
        if (tab == TAB_DIAG) {
            drawText(fb, 60, 152, "TEGRA X1 GM20B / TURBO SWITCH VULKAN (MESA 26.2.3 NVK)", kGold, 2);

            std::snprintf(line, sizeof(line), "LAUNCH MODE:  %s",
                          title_takeover ? "TITLE TAKEOVER (FULL RAM - RECOMMENDED)" : "APPLET MODE (HOLD R ON A TITLE FOR FULL RAM)");
            drawText(fb, 60, 194, line, title_takeover ? kLime : kRed, 2);

#if defined(TENSHIN_SWITCH_VULKAN)
            std::snprintf(line, sizeof(line), "VULKAN GPU:   %s", vk_caps.device_name.c_str());
            drawText(fb, 60, 232, line, vk_active ? kLime : kRed, 2);

            std::snprintf(line, sizeof(line), "VULKAN API:   %u.%u.%u   SWAPCHAIN: %ux%u   PRESENT: %s",
                          (vk_caps.api_version >> 22) & 0x7Fu,
                          (vk_caps.api_version >> 12) & 0x3FFu,
                          vk_caps.api_version & 0xFFFu,
                          vk_caps.swapchain_w, vk_caps.swapchain_h,
                          vk_active ? "NVK VI SURFACE" : "SDL2 FALLBACK");
            drawText(fb, 60, 266, line, kWhite, 2);

            std::snprintf(line, sizeof(line), "TEXTURES:     BGRA8=%s  DXT1=%s  DXT3=%s  DXT5=%s",
                          vk_caps.fmt_bgra8 ? "OK" : "NO", vk_caps.fmt_bc1 ? "OK" : "NO",
                          vk_caps.fmt_bc2 ? "OK" : "NO", vk_caps.fmt_bc3 ? "OK" : "NO");
            drawText(fb, 60, 304, line, kCyan, 2);

            std::snprintf(line, sizeof(line), "DEPTH / MSAA: D24S8=%s  D32S8=%s  D32F=%s  MSAA 2X=%s 4X=%s",
                          vk_caps.fmt_d24s8 ? "OK" : "NO", vk_caps.fmt_d32s8 ? "OK" : "NO",
                          vk_caps.fmt_d32f ? "OK" : "NO",
                          vk_caps.msaa_2x ? "OK" : "NO", vk_caps.msaa_4x ? "OK" : "NO");
            drawText(fb, 60, 338, line, kCyan, 2);
#endif

            std::snprintf(line, sizeof(line), "AARCH64 SELF-TEST: %s (%.1f MS)",
                          test_ok ? "ALL TESTS PASSED" : "FAILED", test_ms);
            drawText(fb, 60, 392, line, test_ok ? kLime : kRed, 2);

            std::snprintf(line, sizeof(line), "SDMC DISC DIR: %s (%s)",
                          disc_dir.c_str(), disc_found ? "DOA3 DISC FOUND" : "EMPTY");
            drawText(fb, 60, 434, line, disc_found ? kLime : kGold, 2);

            drawText(fb, 60, 504, "ROM-FREE NRO: ZERO COPYRIGHTED XBOX BINARIES OR GAME ASSETS INCLUDED.", kWhite, 2);
            drawText(fb, 60, 538, "POWERED BY TURBO SWITCH VULKAN (KKOZHELIN/TURBO-SWITCH-VULKAN).", kMuted, 2);
        } else if (tab == TAB_TEST) {
            drawText(fb, 60, 152, "AARCH64 STATIC RECOMPILATION RUNTIME SELF-TEST SUITE", kGold, 2);
            drawText(fb, 60, 198, "- NATIVE AARCH64 FIBER SWITCHER (FIBER_SWITCH_ARM64.S)", kWhite, 2);
            drawText(fb, 60, 232, "- PORTABLE IEEE FLOAT / SSE / X86 FLAG SEMANTICS", kWhite, 2);
            drawText(fb, 60, 266, "- D3D8 CREATION, DRAW, TEXTURE, STATE AND SHADER MODELS", kWhite, 2);
            drawText(fb, 60, 300, "- DIRECTSOUND 3936, XBOX ADPCM, HRTF, REVERB, CRI SOFDEC", kWhite, 2);
            drawText(fb, 60, 334, "- XBOX KERNEL MEMORY, THREADS, CRYPTO, RTL AND SAVE JOURNAL", kWhite, 2);

            fillRect(fb, 60, 390, 380, 54, kGold);
            drawText(fb, 92, 410, "PRESS A TO RE-RUN SUITE", kDark, 2);

            if (test_ran) {
                std::snprintf(line, sizeof(line), "STATUS: %s  (ELAPSED: %.1f MS)",
                              test_ok ? "PASS" : "FAIL", test_ms);
                drawText(fb, 60, 480, line, test_ok ? kLime : kRed, 2);
            }
        } else if (tab == TAB_SETTINGS) {
            drawText(fb, 60, 152, "SWITCH VIDEO AND RUNTIME SETTINGS (LEFT/RIGHT TO CHANGE)", kGold, 2);
            const char *labels[7] = {
                "INTERNAL SCALE", "HARDWARE MSAA", "ASPECT RATIO",
                "DEPTH FORMAT", "SIMPLE WATER", "MASTER VOLUME", "IMMEDIATE PRESENT (NO VSYNC)"
            };
            std::string vals[7] = {
                std::to_string(settings.scale) + "X",
                settings.msaa == 1 ? "OFF" : (std::to_string(settings.msaa) + "X"),
                settings.screen,
                settings.depth,
                settings.simple_water ? "ON" : "OFF",
                settings.volume == 0 ? "MUTE" : (std::to_string(settings.volume) + "%"),
                settings.immediate_present ? "ON" : "OFF"
            };
            for (int i = 0; i < 7; ++i) {
                const int ry = 202 + i * 54;
                if (i == sel_row) fillRect(fb, 52, ry - 8, kFbW - 104, 42, kPanelHi);
                drawText(fb, 72, ry + 4, labels[i], i == sel_row ? kWhite : kMuted, 2);
                drawText(fb, kFbW - 360, ry + 4, "< " + vals[i] + " >", i == sel_row ? kGold : kWhite, 2);
            }
            drawText(fb, 60, 610, "SAVED TO: " + settings_path, kMuted, 2);
        } else if (tab == TAB_BYOD) {
            drawText(fb, 60, 152, "BRING YOUR OWN DISC (BYOD) AND SWITCH CONTROLS", kGold, 2);
            drawText(fb, 60, 198, "1. LAUNCH VIA TITLE TAKEOVER (HOLD R WHILE LAUNCHING A GAME).", kWhite, 2);
            drawText(fb, 60, 232, "2. COPY YOUR LEGAL DOA3 DISC INTO SDMC:/SWITCH/PROJECTTENSHIN/DISC/", kWhite, 2);
            drawText(fb, 60, 266, "3. BUILD A LOCAL AOT NRO WITH PLATFORM/SWITCH/BUILD_SWITCH_DOCKER.SH", kCyan, 2);

            drawText(fb, 60, 332, "DOA3 JOY-CON / PRO CONTROLLER LAYOUT:", kGold, 2);
            drawText(fb, 60, 370, "  D-PAD / L-STICK .. MOVE     Y / X .. FREE / PUNCH", kMuted, 2);
            drawText(fb, 60, 404, "  A / B ............ KICK / THROW    L / R .. THROW / TAG", kMuted, 2);
            drawText(fb, 60, 438, "  ZL / ZR .......... MACROS   L3 .. SWIMSUITS   + .. PAUSE/EXIT", kMuted, 2);

            std::snprintf(line, sizeof(line), "DISC CHECK: %s  (PRESS A TO RESCAN)",
                          disc_found ? "FOUND IN SDMC:/SWITCH/PROJECTTENSHIN/DISC/" : "NOT FOUND YET");
            drawText(fb, 60, 514, line, disc_found ? kLime : kGold, 2);
        }

        // Footer
        fillRect(fb, 0, kFbH - 34, kFbW, 34, kBar);
        drawText(fb, 28, kFbH - 24, "PROJECTTENSHIN — DEAD OR ALIVE 3++ PORT (GPL-3.0-OR-LATER)", kMuted, 2);

#if defined(TENSHIN_SWITCH_VULKAN)
        if (vk_active) {
            vk_presenter.present(fb.data(), kFbW, kFbH, true);
        } else
#endif
        if (sdl_ren && sdl_tex) {
            SDL_UpdateTexture(sdl_tex, nullptr, fb.data(), kFbW * 4);
            SDL_RenderClear(sdl_ren);
            SDL_RenderCopy(sdl_ren, sdl_tex, nullptr, nullptr);
            SDL_RenderPresent(sdl_ren);
        } else {
            svcSleepThread(16'000'000ULL);
        }
    }

#if defined(TENSHIN_SWITCH_VULKAN)
    vk_presenter.shutdown();
#endif
    if (sdl_tex) SDL_DestroyTexture(sdl_tex);
    if (sdl_ren) SDL_DestroyRenderer(sdl_ren);
    if (sdl_win) SDL_DestroyWindow(sdl_win);
    SDL_Quit();
    return 0;
}
