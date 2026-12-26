// SPDX-License-Identifier: GPL-3.0-or-later
// ProjectTenshin — Native Android (arm64-v8a) SDL3 + Vulkan entry point.
//
// In ROM-free CI/release builds: launches the Horizon-style touchscreen & gamepad
// Android app with live Snapdragon/Adreno Vulkan hardware probing, embedded
// AArch64 runtime self-tests (fiber_switch_arm64.S, portable math, D3D8/DSound),
// interactive DOA3/Xbox touch pad preview, settings persistence, and native SAF
// disc folder importing.
//
// In local BYOD AOT builds (TENSHIN_ANDROID_HAS_AOT=1): configures the persistent
// SPIR-V cache and Snapdragon Prime/Gold core affinity, prompts for the user's
// legal DOA3 disc via Android SAF if not yet imported, and boots Dead or Alive 3++.

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#ifdef __ANDROID__
#include <android/log.h>
#include <jni.h>
#endif

#include "thread_affinity.h"
#include "vulkan_freedreno.h"
#include "touch_pad.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#ifdef TENSHIN_ANDROID_HAS_AOT
extern "C" int recomp_runner_main(int argc, char **argv);
#else
extern "C" int recomp_runtime_test_entry(int argc, char **argv);
#endif

#ifndef TENSHIN_VERSION
#define TENSHIN_VERSION "1.2.0"
#endif

namespace {

constexpr int kCanvasW = 640;
constexpr int kCanvasH = 360;

struct Color {
    uint8_t r, g, b;
};

constexpr Color kBar{13, 10, 9};
constexpr Color kPanel{17, 13, 16};
constexpr Color kWhite{243, 238, 232};
constexpr Color kMuted{188, 176, 164};
constexpr Color kGold{232, 191, 138};
constexpr Color kCyan{0, 224, 240};
constexpr Color kLime{70, 235, 130};
constexpr Color kRed{255, 92, 92};
constexpr Color kDark{32, 22, 16};

struct AndroidSettings {
    int scale = 2;             // 1..4
    int msaa = 1;              // 1, 2, 4
    int volume = 100;          // 0, 25, 50, 75, 100
    std::string screen = "16:9";
    std::string depth = "auto"; // auto, d24s8, d32s8
    bool simple_water = false;
    bool touch_pad = true;
    bool pin_perf = true;
};

std::string getExternalRoot() {
#ifdef __ANDROID__
    if (const char *ext = SDL_GetAndroidExternalStoragePath()) {
        if (ext[0] != '\0') return std::string(ext);
    }
    if (const char *intl = SDL_GetAndroidInternalStoragePath()) {
        if (intl[0] != '\0') return std::string(intl);
    }
#endif
    return ".";
}

std::string getCacheRoot() {
#ifdef __ANDROID__
    if (const char *cache = SDL_GetAndroidCachePath()) {
        if (cache[0] != '\0') return std::string(cache);
    }
    if (const char *intl = SDL_GetAndroidInternalStoragePath()) {
        if (intl[0] != '\0') return std::string(intl) + "/cache";
    }
#endif
    return "./cache";
}

std::string callPickDiscFolderJni() {
#ifdef __ANDROID__
    JNIEnv *env = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
    jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!env || !activity) return {};
    jclass cls = env->GetObjectClass(activity);
    jmethodID mid = cls ? env->GetMethodID(cls, "pickAndCopyDiscFolder", "()Ljava/lang/String;") : nullptr;
    std::string result;
    if (mid) {
        jstring jres = static_cast<jstring>(env->CallObjectMethod(activity, mid));
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
        } else if (jres) {
            const char *utf = env->GetStringUTFChars(jres, nullptr);
            if (utf) {
                result = utf;
                env->ReleaseStringUTFChars(jres, utf);
            }
            env->DeleteLocalRef(jres);
        }
    }
    if (cls) env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
    return result;
#else
    return {};
#endif
}

std::string findImportedXbe(const std::string &disc_dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(disc_dir, ec)) return {};
    for (const auto &entry : fs::directory_iterator(disc_dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        std::string name = entry.path().filename().string();
        std::string lower = name;
        for (char &c : lower) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        if (lower == "default.xbe") {
            return entry.path().string();
        }
    }
    return {};
}

bool jsonReadValue(const std::string &text, const char *key, std::string &out) {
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

AndroidSettings loadSettings(const std::string &path) {
    AndroidSettings s;
    std::ifstream in(path);
    if (!in) return s;
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    std::string v;
    if (jsonReadValue(text, "scale", v)) s.scale = std::clamp(std::atoi(v.c_str()), 1, 4);
    if (jsonReadValue(text, "msaa", v)) s.msaa = std::atoi(v.c_str());
    if (jsonReadValue(text, "volume", v)) s.volume = std::clamp(std::atoi(v.c_str()), 0, 100);
    if (jsonReadValue(text, "screen", v) && v.size() >= 2 && v.front() == '"') s.screen = v.substr(1, v.size() - 2);
    if (jsonReadValue(text, "depth", v) && v.size() >= 2 && v.front() == '"') s.depth = v.substr(1, v.size() - 2);
    if (jsonReadValue(text, "simple_water", v)) s.simple_water = (v == "true");
    if (jsonReadValue(text, "touch_pad", v)) s.touch_pad = (v != "false");
    if (jsonReadValue(text, "pin_perf", v)) s.pin_perf = (v != "false");
    return s;
}

void saveSettings(const std::string &path, const AndroidSettings &s) {
    std::ofstream out(path, std::ios::trunc);
    if (!out) return;
    out << "{\n"
        << "  \"scale\": " << s.scale << ",\n"
        << "  \"msaa\": " << s.msaa << ",\n"
        << "  \"volume\": " << s.volume << ",\n"
        << "  \"screen\": \"" << s.screen << "\",\n"
        << "  \"depth\": \"" << s.depth << "\",\n"
        << "  \"simple_water\": " << (s.simple_water ? "true" : "false") << ",\n"
        << "  \"touch_pad\": " << (s.touch_pad ? "true" : "false") << ",\n"
        << "  \"pin_perf\": " << (s.pin_perf ? "true" : "false") << "\n"
        << "}\n";
}

void applyRuntimeEnv(const AndroidSettings &s, const std::string &spirv_dir) {
    setenv("PROJECTTENSHIN_SHADER_CACHE", spirv_dir.c_str(), 1);
    setenv("RECOMP_FULLSCREEN", "1", 1);
    setenv("RECOMP_D3D_SCALE", std::to_string(s.scale).c_str(), 1);
    setenv("RECOMP_D3D_MSAA", std::to_string(s.msaa).c_str(), 1);
    setenv("RECOMP_D3D_WIDESCREEN", s.screen.c_str(), 1);
    setenv("RECOMP_VK_DEPTH_FORMAT", s.depth.c_str(), 1);
    setenv("RECOMP_VK_SIMPLE_WATER", s.simple_water ? "1" : "0", 1);
    setenv("RECOMP_AUDIO_VOLUME", std::to_string(s.volume).c_str(), 1);
    setenv("PROJECTTENSHIN_PIN_PERF", s.pin_perf ? "1" : "0", 1);
}

#ifndef TENSHIN_ANDROID_HAS_AOT

struct VulkanProbeReport {
    bool gpu_ok = false;
    std::string driver = "unavailable";
    bool spirv = false;
    bool bgra8 = false;
    bool bc1 = false;
    bool bc2 = false;
    bool bc3 = false;
    bool a8 = false;
    bool d24s8 = false;
    bool d32s8 = false;
    bool d32f = false;
    bool msaa2 = false;
    bool msaa4 = false;
    bool shaderc_ok = false;
    std::string shaderc_lib = "not bundled";
};

VulkanProbeReport runVulkanProbe() {
    VulkanProbeReport rep;
    SDL_GPUDevice *device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, false, "vulkan");
    if (!device) {
        device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, false, nullptr);
    }
    if (device) {
        rep.gpu_ok = true;
        const char *drv = SDL_GetGPUDeviceDriver(device);
        rep.driver = drv ? drv : "unknown";
        rep.spirv = (SDL_GetGPUShaderFormats(device) & SDL_GPU_SHADERFORMAT_SPIRV) != 0;
        rep.bgra8 = SDL_GPUTextureSupportsFormat(device, SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM,
            SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
        rep.bc1 = SDL_GPUTextureSupportsFormat(device, SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM,
            SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_SAMPLER);
        rep.bc2 = SDL_GPUTextureSupportsFormat(device, SDL_GPU_TEXTUREFORMAT_BC2_RGBA_UNORM,
            SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_SAMPLER);
        rep.bc3 = SDL_GPUTextureSupportsFormat(device, SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM,
            SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_SAMPLER);
        rep.a8 = SDL_GPUTextureSupportsFormat(device, SDL_GPU_TEXTUREFORMAT_A8_UNORM,
            SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_SAMPLER);
        rep.d24s8 = SDL_GPUTextureSupportsFormat(device, SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT,
            SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET);
        rep.d32s8 = SDL_GPUTextureSupportsFormat(device, SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT,
            SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET);
        rep.d32f = SDL_GPUTextureSupportsFormat(device, SDL_GPU_TEXTUREFORMAT_D32_FLOAT,
            SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
        rep.msaa2 = SDL_GPUTextureSupportsSampleCount(device, SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM, SDL_GPU_SAMPLECOUNT_2);
        rep.msaa4 = SDL_GPUTextureSupportsSampleCount(device, SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM, SDL_GPU_SAMPLECOUNT_4);
        SDL_DestroyGPUDevice(device);
    }

    const char *libs[] = {"libshaderc_shared.so", "libshaderc.so", "libshaderc_shared.so.1"};
    for (const char *lib : libs) {
        if (SDL_SharedObject *h = SDL_LoadObject(lib)) {
            bool ok = SDL_LoadFunction(h, "shaderc_compile_into_spv") != nullptr;
            SDL_UnloadObject(h);
            if (ok) {
                rep.shaderc_ok = true;
                rep.shaderc_lib = lib;
                break;
            }
        }
    }
    return rep;
}

void fillRect(SDL_Renderer *ren, SDL_FRect r, Color c, uint8_t a = 255) {
    SDL_SetRenderDrawColor(ren, c.r, c.g, c.b, a);
    SDL_RenderFillRect(ren, &r);
}

void drawText(SDL_Renderer *ren, float x, float y, const std::string &text, Color c, float scale = 1.0f) {
    SDL_SetRenderScale(ren, scale, scale);
    SDL_SetRenderDrawColor(ren, c.r, c.g, c.b, 255);
    SDL_RenderDebugText(ren, x / scale, y / scale, text.c_str());
    SDL_SetRenderScale(ren, 1.0f, 1.0f);
}

#endif

} // namespace

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    const std::string ext_root = getExternalRoot();
    const std::string disc_dir = ext_root + "/disc";
    const std::string settings_path = ext_root + "/launcher.json";
    const std::string spirv_dir = getCacheRoot() + "/spirv-cache";

    std::error_code ec;
    std::filesystem::create_directories(disc_dir, ec);
    std::filesystem::create_directories(spirv_dir, ec);

    AndroidSettings settings = loadSettings(settings_path);
    applyRuntimeEnv(settings, spirv_dir);

#ifdef TENSHIN_ANDROID_HAS_AOT
    // Local BYOD AOT APK: ensure the user's legal DOA3 disc is imported, then boot DOA3++.
    std::string xbe = findImportedXbe(disc_dir);
    if (xbe.empty()) {
        std::string picked = callPickDiscFolderJni();
        if (!picked.empty()) {
            xbe = findImportedXbe(disc_dir);
            if (xbe.empty()) xbe = picked;
        }
    }
    if (xbe.empty()) {
        return 1;
    }
    projecttenshin::host::pin_guest_thread_performance_cluster();
    std::vector<std::string> owned = {"doa3_android", xbe};
    std::vector<char *> cargv;
    for (auto &a : owned) cargv.push_back(a.data());
    cargv.push_back(nullptr);
    return recomp_runner_main(static_cast<int>(owned.size()), cargv.data());
#else
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        return 1;
    }

    const auto topo = projecttenshin::host::detect_topology();
    const auto fd = projecttenshin::vulkan::probe_freedreno_environment();
    const VulkanProbeReport vk = runVulkanProbe();

    SDL_Window *window = SDL_CreateWindow(
        "ProjectTenshin Android", 1280, 720,
        SDL_WINDOW_FULLSCREEN | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!window) {
        SDL_Quit();
        return 1;
    }
    SDL_Renderer *ren = SDL_CreateRenderer(window, nullptr);
    if (!ren) {
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);

    // Optional backdrop loaded from APK assets (launcher-background.png)
    SDL_Texture *bg_tex = nullptr;
    if (SDL_Surface *surf = SDL_LoadPNG("launcher-background.png")) {
        bg_tex = SDL_CreateTextureFromSurface(ren, surf);
        SDL_DestroySurface(surf);
    }

    // Open any connected gamepads
    int pad_count = 0;
    if (SDL_JoystickID *ids = SDL_GetGamepads(&pad_count)) {
        for (int i = 0; i < pad_count; ++i) SDL_OpenGamepad(ids[i]);
        SDL_free(ids);
    }

    enum Tab { TAB_DIAG = 0, TAB_TEST, TAB_SETTINGS, TAB_TOUCH, TAB_DISC, TAB_COUNT };
    const char *tab_names[TAB_COUNT] = {"DIAG", "SELF-TEST", "SETTINGS", "TOUCH PAD", "DISC / BYOD"};
    int tab = TAB_DIAG;
    int sel_row = 0;

    bool test_ran = false;
    bool test_ok = false;
    double test_ms = 0.0;
    std::string test_note = "Press A or tap RUN to execute the AArch64 runtime suite.";

    std::string imported_xbe = findImportedXbe(disc_dir);
    std::string disc_status = imported_xbe.empty()
        ? "No DOA3 disc imported yet."
        : ("Imported: " + imported_xbe);

    projecttenshin::android::TouchPad touch_pad;

    auto runEmbeddedSelfTests = [&]() {
        const auto t0 = std::chrono::steady_clock::now();
        char arg0[] = "tenshin_android";
        char *targv[] = {arg0, nullptr};
        const int rc = recomp_runtime_test_entry(1, targv);
        const auto t1 = std::chrono::steady_clock::now();
        test_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        test_ran = true;
        test_ok = (rc == 0);
        test_note = test_ok
            ? "PASS: AArch64 fibers, portable math, D3D8, DSound, ADPCM, Kernel OK"
            : "FAIL: runtime self-test returned non-zero exit code";
    };

    // Run self-tests automatically once at startup so diagnostics are immediately live.
    runEmbeddedSelfTests();

    const char *screen_opts[] = {"4:3", "16:9", "16:10", "ULTRAWIDE"};
    const char *depth_opts[] = {"auto", "d24s8", "d32s8"};
    const int msaa_opts[] = {1, 2, 4};

    auto cycleSetting = [&](int row, int delta) {
        if (row == 0) settings.scale = std::clamp(settings.scale + delta, 1, 4);
        else if (row == 1) {
            int idx = (settings.msaa == 4) ? 2 : (settings.msaa == 2 ? 1 : 0);
            idx = std::clamp(idx + delta, 0, 2);
            settings.msaa = msaa_opts[idx];
        } else if (row == 2) {
            int idx = 1;
            for (int i = 0; i < 4; ++i) if (settings.screen == screen_opts[i]) idx = i;
            idx = std::clamp(idx + delta, 0, 3);
            settings.screen = screen_opts[idx];
        } else if (row == 3) {
            int idx = 0;
            for (int i = 0; i < 3; ++i) if (settings.depth == depth_opts[i]) idx = i;
            idx = std::clamp(idx + delta, 0, 2);
            settings.depth = depth_opts[idx];
        } else if (row == 4) settings.simple_water = !settings.simple_water;
        else if (row == 5) settings.volume = std::clamp(settings.volume + delta * 25, 0, 100);
        else if (row == 6) settings.touch_pad = !settings.touch_pad;
        else if (row == 7) settings.pin_perf = !settings.pin_perf;
        saveSettings(settings_path, settings);
        applyRuntimeEnv(settings, spirv_dir);
    };

    bool running = true;
    while (running) {
        int win_w = 1280, win_h = 720;
        SDL_GetRenderOutputSize(ren, &win_w, &win_h);

        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) {
                running = false;
            } else if (e.type == SDL_EVENT_GAMEPAD_ADDED) {
                SDL_OpenGamepad(e.gdevice.which);
            } else if (tab == TAB_TOUCH &&
                       (e.type == SDL_EVENT_FINGER_DOWN || e.type == SDL_EVENT_FINGER_MOTION ||
                        e.type == SDL_EVENT_FINGER_UP || e.type == SDL_EVENT_FINGER_CANCELED)) {
                auto pev = touch_pad.handle_event(e, win_w, win_h, true, false);
                if (pev.open_menu) {
                    tab = TAB_DIAG;
                    touch_pad.clear();
                }
            } else if (e.type == SDL_EVENT_FINGER_DOWN) {
                const float cx = e.tfinger.x * kCanvasW;
                const float cy = e.tfinger.y * kCanvasH;
                if (cy >= 28.0f && cy <= 58.0f) {
                    int hit = static_cast<int>(cx / (static_cast<float>(kCanvasW) / TAB_COUNT));
                    tab = std::clamp(hit, 0, TAB_COUNT - 1);
                    sel_row = 0;
                } else if (tab == TAB_TEST && cy >= 220.0f && cy <= 275.0f) {
                    runEmbeddedSelfTests();
                } else if (tab == TAB_DISC && cy >= 200.0f && cy <= 255.0f) {
                    std::string picked = callPickDiscFolderJni();
                    imported_xbe = findImportedXbe(disc_dir);
                    if (!imported_xbe.empty()) disc_status = "Imported: " + imported_xbe;
                    else if (!picked.empty()) disc_status = "Selected: " + picked;
                    else disc_status = "Import cancelled or no default.xbe found.";
                } else if (tab == TAB_SETTINGS && cy >= 76.0f && cy < 76.0f + 8 * 28.0f) {
                    int row = static_cast<int>((cy - 76.0f) / 28.0f);
                    sel_row = std::clamp(row, 0, 7);
                    cycleSetting(sel_row, cx >= kCanvasW * 0.62f ? 1 : -1);
                }
            } else if (e.type == SDL_EVENT_KEY_DOWN) {
                const SDL_Keycode k = e.key.key;
                if (k == SDLK_ESCAPE || k == SDLK_AC_BACK) {
                    if (tab == TAB_TOUCH) { tab = TAB_DIAG; touch_pad.clear(); }
                    else running = false;
                } else if (k == SDLK_Q) { tab = (tab + TAB_COUNT - 1) % TAB_COUNT; sel_row = 0; }
                else if (k == SDLK_E) { tab = (tab + 1) % TAB_COUNT; sel_row = 0; }
                else if (k == SDLK_UP) sel_row = std::max(0, sel_row - 1);
                else if (k == SDLK_DOWN) sel_row = std::min(7, sel_row + 1);
                else if (k == SDLK_LEFT && tab == TAB_SETTINGS) cycleSetting(sel_row, -1);
                else if (k == SDLK_RIGHT && tab == TAB_SETTINGS) cycleSetting(sel_row, 1);
                else if (k == SDLK_RETURN) {
                    if (tab == TAB_TEST) runEmbeddedSelfTests();
                    else if (tab == TAB_DISC) {
                        callPickDiscFolderJni();
                        imported_xbe = findImportedXbe(disc_dir);
                        disc_status = imported_xbe.empty() ? "No default.xbe found in disc/." : ("Imported: " + imported_xbe);
                    }
                }
            } else if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
                const auto b = e.gbutton.button;
                if (b == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) { tab = (tab + TAB_COUNT - 1) % TAB_COUNT; sel_row = 0; }
                else if (b == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) { tab = (tab + 1) % TAB_COUNT; sel_row = 0; }
                else if (b == SDL_GAMEPAD_BUTTON_DPAD_UP) sel_row = std::max(0, sel_row - 1);
                else if (b == SDL_GAMEPAD_BUTTON_DPAD_DOWN) sel_row = std::min(7, sel_row + 1);
                else if (b == SDL_GAMEPAD_BUTTON_DPAD_LEFT && tab == TAB_SETTINGS) cycleSetting(sel_row, -1);
                else if (b == SDL_GAMEPAD_BUTTON_DPAD_RIGHT && tab == TAB_SETTINGS) cycleSetting(sel_row, 1);
                else if (b == SDL_GAMEPAD_BUTTON_SOUTH) {
                    if (tab == TAB_TEST) runEmbeddedSelfTests();
                    else if (tab == TAB_DISC) {
                        callPickDiscFolderJni();
                        imported_xbe = findImportedXbe(disc_dir);
                        disc_status = imported_xbe.empty() ? "No default.xbe found in disc/." : ("Imported: " + imported_xbe);
                    }
                } else if (b == SDL_GAMEPAD_BUTTON_EAST && tab == TAB_TOUCH) {
                    tab = TAB_DIAG;
                    touch_pad.clear();
                }
            }
        }

        // Render UI on logical 640x360 canvas
        SDL_SetRenderLogicalPresentation(ren, kCanvasW, kCanvasH, SDL_LOGICAL_PRESENTATION_LETTERBOX);
        SDL_SetRenderDrawColor(ren, 12, 10, 14, 255);
        SDL_RenderClear(ren);
        if (bg_tex) {
            SDL_RenderTexture(ren, bg_tex, nullptr, nullptr);
            fillRect(ren, {0, 0, kCanvasW, kCanvasH}, kBar, 175);
        } else {
            fillRect(ren, {0, 0, kCanvasW, kCanvasH}, kPanel, 255);
        }

        // Top bar
        fillRect(ren, {0, 0, kCanvasW, 28}, kBar, 240);
        drawText(ren, 12, 10, std::string("PROJECTTENSHIN v") + TENSHIN_VERSION + "  ANDROID ARM64 / VULKAN", kGold);
        drawText(ren, kCanvasW - 148, 10, "LB/RB OR TAP TABS", kMuted);

        // Tab strip
        const float tw = static_cast<float>(kCanvasW) / TAB_COUNT;
        fillRect(ren, {0, 28, kCanvasW, 28}, kBar, 210);
        for (int i = 0; i < TAB_COUNT; ++i) {
            const bool cur = (i == tab);
            if (cur) fillRect(ren, {i * tw + 2, 30, tw - 4, 24}, kGold, 55);
            drawText(ren, i * tw + 12, 38, tab_names[i], cur ? kWhite : kMuted);
            if (cur) fillRect(ren, {i * tw + 4, 54, tw - 8, 2}, kGold, 255);
        }

        if (tab == TAB_DIAG) {
            fillRect(ren, {16, 68, kCanvasW - 32, 268}, kBar, 215);
            drawText(ren, 28, 80, "ANDROID SNAPDRAGON / VULKAN HARDWARE PROBE", kGold);

            char line[160];
            std::snprintf(line, sizeof(line), "SoC: %s  (Snapdragon=%s)",
                          fd.soc_model.empty() ? "unknown" : fd.soc_model.c_str(),
                          fd.is_snapdragon ? "YES" : "NO");
            drawText(ren, 28, 102, line, kWhite);

            std::snprintf(line, sizeof(line), "CPU Cores: %zu online  heterogeneous=%s  (prime=%zu perf=%zu silver=%zu)",
                          topo.cores.size(), topo.heterogeneous ? "YES" : "NO",
                          topo.prime_cores.size(), topo.gold_cores.size(), topo.silver_cores.size());
            drawText(ren, 28, 118, line, kWhite);

            std::snprintf(line, sizeof(line), "SDL3 GPU: %s  driver=%s  SPIR-V=%s",
                          vk.gpu_ok ? "READY" : "FAILED", vk.driver.c_str(), vk.spirv ? "YES" : "NO");
            drawText(ren, 28, 138, line, vk.gpu_ok ? kLime : kRed);

            std::snprintf(line, sizeof(line), "Textures: BGRA8=%s  DXT1/BC1=%s  DXT3/BC2=%s  DXT5/BC3=%s  A8=%s",
                          vk.bgra8 ? "OK" : "NO", vk.bc1 ? "OK" : "NO",
                          vk.bc2 ? "OK" : "NO", vk.bc3 ? "OK" : "NO", vk.a8 ? "OK" : "NO");
            drawText(ren, 28, 158, line, kCyan);

            std::snprintf(line, sizeof(line), "Depth:    D24S8(Adreno UBWC)=%s  D32S8=%s  D32F=%s",
                          vk.d24s8 ? "OK" : "NO", vk.d32s8 ? "OK" : "NO", vk.d32f ? "OK" : "NO");
            drawText(ren, 28, 174, line, kCyan);

            std::snprintf(line, sizeof(line), "MSAA:     2x=%s  4x=%s   shaderc=%s (%s)",
                          vk.msaa2 ? "OK" : "NO", vk.msaa4 ? "OK" : "NO",
                          vk.shaderc_ok ? "OK" : "MISSING", vk.shaderc_lib.c_str());
            drawText(ren, 28, 190, line, kWhite);

            drawText(ren, 28, 214, "SPIR-V Cache: " + spirv_dir.substr(0, 62), kMuted);
            drawText(ren, 28, 230, "Disc Dir:     " + disc_dir.substr(0, 62), kMuted);

            std::snprintf(line, sizeof(line), "Runtime Self-Test: %s (%.1f ms)",
                          test_ok ? "PASS" : "FAIL", test_ms);
            drawText(ren, 28, 258, line, test_ok ? kLime : kRed);
            drawText(ren, 28, 278, "ROM-free APK: zero copyrighted game code or assets included.", kGold);
            drawText(ren, 28, 294, "Build local AOT APK: TENSHIN_DISC=/path/to/doa3.iso platform/android/build_apk.sh", kMuted);
        } else if (tab == TAB_TEST) {
            fillRect(ren, {16, 68, kCanvasW - 32, 268}, kBar, 215);
            drawText(ren, 28, 84, "AARCH64 STATIC RECOMPILATION RUNTIME SELF-TEST", kGold);
            drawText(ren, 28, 108, "Verifies on this Android device:", kWhite);
            drawText(ren, 36, 126, "- Native AArch64 cooperative fibers (fiber_switch_arm64.S)", kMuted);
            drawText(ren, 36, 142, "- Portable IEEE float / SSE / x86 flag semantics", kMuted);
            drawText(ren, 36, 158, "- D3D8 creation, draw, texture, render-state & shader models", kMuted);
            drawText(ren, 36, 174, "- DirectSound 3936, Xbox ADPCM, HRTF, reverb & CRI Sofdec", kMuted);
            drawText(ren, 36, 190, "- Xbox kernel memory, threads, crypto, RTL & save journal", kMuted);

            fillRect(ren, {28, 224, 210, 34}, kGold, 220);
            drawText(ren, 52, 237, "RUN SELF-TEST SUITE", kDark);

            if (test_ran) {
                char res[128];
                std::snprintf(res, sizeof(res), "Result: %s in %.1f ms", test_ok ? "ALL TESTS PASSED" : "FAILED", test_ms);
                drawText(ren, 28, 276, res, test_ok ? kLime : kRed);
                drawText(ren, 28, 296, test_note, kWhite);
            }
        } else if (tab == TAB_SETTINGS) {
            fillRect(ren, {16, 68, kCanvasW - 32, 268}, kBar, 215);
            const char *labels[8] = {
                "INTERNAL SCALE", "HARDWARE MSAA", "ASPECT RATIO", "ADRENO DEPTH FORMAT",
                "SIMPLE WATER (ADRENO 6XX)", "MASTER VOLUME", "ON-SCREEN TOUCH PAD", "PIN PRIME/GOLD CORES"
            };
            std::string vals[8] = {
                std::to_string(settings.scale) + "X (" + std::to_string(settings.scale * 480) + "P)",
                settings.msaa == 1 ? "OFF" : (std::to_string(settings.msaa) + "X"),
                settings.screen,
                settings.depth,
                settings.simple_water ? "ON" : "OFF",
                settings.volume == 0 ? "MUTE" : (std::to_string(settings.volume) + "%"),
                settings.touch_pad ? "ON" : "OFF",
                settings.pin_perf ? "ON" : "OFF"
            };
            for (int i = 0; i < 8; ++i) {
                const float y = 76.0f + i * 28.0f;
                if (i == sel_row) fillRect(ren, {24, y, kCanvasW - 48, 24}, kGold, 55);
                drawText(ren, 34, y + 8, labels[i], i == sel_row ? kWhite : kMuted);
                drawText(ren, kCanvasW - 210, y + 8, "< " + vals[i] + " >", i == sel_row ? kGold : kWhite);
            }
            drawText(ren, 28, 312, "Saved to: " + settings_path.substr(0, 66), kMuted);
        } else if (tab == TAB_TOUCH) {
            // Render live touch pad in native screen pixel coordinates
            SDL_SetRenderLogicalPresentation(ren, win_w, win_h, SDL_LOGICAL_PRESENTATION_DISABLED);
            const uint32_t mask = touch_pad.active_mask(win_w, win_h, true);
            touch_pad.render(ren, win_w, win_h, mask, true);
            SDL_SetRenderLogicalPresentation(ren, kCanvasW, kCanvasH, SDL_LOGICAL_PRESENTATION_LETTERBOX);
            fillRect(ren, {150, 120, 340, 74}, kBar, 185);
            drawText(ren, 170, 134, "DOA3 / XBOX TOUCH CONTROLLER PREVIEW", kGold);
            char st[96];
            std::snprintf(st, sizeof(st), "Mask: 0x%04X   Stick: (%.2f, %.2f)",
                          mask, touch_pad.stick_x(), touch_pad.stick_y());
            drawText(ren, 170, 154, st, kCyan);
            drawText(ren, 170, 172, "Tap MENU pill or press B/Back to return", kMuted);
        } else if (tab == TAB_DISC) {
            fillRect(ren, {16, 68, kCanvasW - 32, 268}, kBar, 215);
            drawText(ren, 28, 84, "BRING YOUR OWN DISC (BYOD) — DEAD OR ALIVE 3", kGold);
            drawText(ren, 28, 108, "Zero copyrighted Xbox binaries or game files are shipped in this APK.", kWhite);
            drawText(ren, 28, 126, "1. Tap IMPORT DISC FOLDER to copy your extracted DOA3 disc (default.xbe", kMuted);
            drawText(ren, 28, 142, "   and data folders) into Android app storage via Android SAF.", kMuted);
            drawText(ren, 28, 160, "2. Build your personal AOT APK locally from your DOA3 ISO:", kMuted);
            drawText(ren, 28, 176, "   TENSHIN_DISC=/path/to/doa3.iso platform/android/build_apk.sh", kCyan);

            fillRect(ren, {28, 206, 230, 36}, kGold, 220);
            drawText(ren, 48, 220, "IMPORT DOA3 DISC FOLDER", kDark);

            drawText(ren, 28, 264, disc_status.substr(0, 72), imported_xbe.empty() ? kGold : kLime);
            drawText(ren, 28, 286, "Storage: " + disc_dir.substr(0, 66), kMuted);
        }

        SDL_RenderPresent(ren);
        SDL_Delay(16);
    }

    touch_pad.release_texture();
    if (bg_tex) SDL_DestroyTexture(bg_tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
#endif
}
