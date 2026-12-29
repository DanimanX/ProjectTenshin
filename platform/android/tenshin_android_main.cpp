// SPDX-License-Identifier: GPL-3.0-or-later
// ProjectTenshin — Native Android (arm64-v8a) SDL3 + Vulkan entry point.
//
// In ROM-free CI/release builds: launches the Horizon-style touchscreen & gamepad
// Android app with live Snapdragon/Adreno Vulkan hardware probing, embedded
// AArch64 runtime self-tests (fiber_switch_arm64.S, portable math, D3D8/DSound),
// interactive DOA3/Xbox touch pad preview, settings persistence, and non-blocking
// Android SAF disc folder importing.
//
// In local BYOD AOT builds (TENSHIN_ANDROID_HAS_AOT=1): configures the persistent
// SPIR-V cache and Snapdragon Prime/Gold core affinity, prompts for the user's
// legal DOA3 disc via Android SAF before creating the Vulkan window if not yet
// imported, and boots Dead or Alive 3++.

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#ifdef __ANDROID__
#include <android/log.h>
#include <jni.h>
#endif

#include "thread_affinity.h"
#include "vulkan_freedreno.h"
#include "touch_pad.h"
#include "xiso_extract.h"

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

#if defined(TENSHIN_ANDROID_HAS_RUNNER) || defined(TENSHIN_ANDROID_HAS_AOT)
#define TENSHIN_ANDROID_BOOT_GAME 1
#include "xbe_parser.h"
extern "C" int recomp_runner_main(int argc, char **argv);
extern "C" void recomp_d3d_presenter_set_android_window(SDL_Window *win);
#else
extern "C" int recomp_runtime_test_entry(int argc, char **argv);
#endif

#ifndef TENSHIN_VERSION
#define TENSHIN_VERSION "1.3.8"
#endif

namespace {

constexpr int kCanvasW = 640;
constexpr int kCanvasH = 360;

constexpr int kPickIdle = 0;
constexpr int kPickBusy = 1;
constexpr int kPickDone = 2;
constexpr int kPickCancelled = 3;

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
    bool simple_water = true;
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

#ifdef TENSHIN_ANDROID_BOOT_GAME
// Invoked BEFORE SDL_CreateWindow so Android SAF picker never disrupts the Vulkan surface.
std::string callPickDiscFolderBlockingJni() {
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

std::string callShowDiscMismatchAndRepickJni(const std::string &title, const std::string &message) {
#ifdef __ANDROID__
    JNIEnv *env = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
    jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!env || !activity) return {};
    jclass cls = env->GetObjectClass(activity);
    jmethodID mid = cls
        ? env->GetMethodID(cls, "showDiscMismatchAndRepick",
                           "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;")
        : nullptr;
    std::string result;
    if (mid) {
        jstring jtitle = env->NewStringUTF(title.c_str());
        jstring jmsg = env->NewStringUTF(message.c_str());
        jstring jres = static_cast<jstring>(env->CallObjectMethod(activity, mid, jtitle, jmsg));
        if (jtitle) env->DeleteLocalRef(jtitle);
        if (jmsg) env->DeleteLocalRef(jmsg);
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
    (void)title;
    (void)message;
    return {};
#endif
}

std::string describeKnownDoa3Hash(const std::string &sha256, const doaxbv::XbeCertificate &cert) {
    if (sha256 == "e523dd15d0765899a43a1824c023e0219d129e9a8b41e8213e4e645755d2bfa3") {
        return "Dead or Alive 3 (USA 3.0)";
    }
    if (sha256 == "469cb086048020d04fbc45b05fd5c470b479f06013d77d736c0ea11df5de85df") {
        return "Dead or Alive 3 (Japan 3.1)";
    }
    if (sha256 == "2d1b63b072fdefcd97174afeb28a111ce9443633f3f2a12122a8dea3fca037ab") {
        return "Dead or Alive 3 (Europe 3.2)";
    }
    char buf[160];
    std::snprintf(buf, sizeof(buf), "%s (region %X, ver %u)",
                  cert.title.empty() ? "Unknown Xbox XBE" : cert.title.c_str(),
                  cert.gameRegion, cert.version);
    return std::string(buf);
}

bool validateDiscMatchesAotBuild(const std::string &xbe_path,
                                 std::string &out_title,
                                 std::string &out_message) {
#if defined(RECOMP_DOA3_EUR_BINDINGS)
    constexpr const char *kExpectedSha =
        "2d1b63b072fdefcd97174afeb28a111ce9443633f3f2a12122a8dea3fca037ab";
    constexpr const char *kExpectedName = "Dead or Alive 3 (Europe 3.2)";
#elif defined(RECOMP_DOA3_JP_BINDINGS)
    constexpr const char *kExpectedSha =
        "469cb086048020d04fbc45b05fd5c470b479f06013d77d736c0ea11df5de85df";
    constexpr const char *kExpectedName = "Dead or Alive 3 (Japan 3.1)";
#else
    constexpr const char *kExpectedSha =
        "e523dd15d0765899a43a1824c023e0219d129e9a8b41e8213e4e645755d2bfa3";
    constexpr const char *kExpectedName = "Dead or Alive 3 (USA 3.0)";
#endif
    doaxbv::XbeParser parser;
    doaxbv::XbeParseResult parsed = parser.parse(xbe_path.c_str());
    if (!parsed.ok()) {
        out_title = "Invalid Dead or Alive 3 Disc";
        out_message = "The imported default.xbe could not be parsed:\n"
                    + (parsed.errors.empty() ? std::string("corrupt or unreadable XBE") : parsed.errors.front())
                    + "\n\nSelect a valid " + kExpectedName + " ISO or extracted disc folder.";
        return false;
    }
    if (parsed.metadata.fileSha256 == kExpectedSha) {
        return true;
    }
    const std::string got_name = describeKnownDoa3Hash(
        parsed.metadata.fileSha256, parsed.metadata.certificate);
    const std::string short_sha = parsed.metadata.fileSha256.substr(0, 12);
    out_title = "Wrong DOA3 Disc Region";
    out_message = std::string("This APK was built for:\n  ") + kExpectedName
                + "\n\nYour imported disc is:\n  " + got_name + " (sha256 " + short_sha + ")"
                + "\n\nStatic recompilation APKs require the matching disc region. "
                  "Tap 'Choose Matching ISO' to import " + kExpectedName
                + ", or rebuild the APK using your own disc.";
    return false;
}
#else
// Non-blocking SAF picker helpers so SDLThread keeps pumping Android lifecycle events
// (WILL_ENTER_BACKGROUND / DID_ENTER_FOREGROUND / surface recreation) cleanly.
void startPickDiscFolderAsyncJni() {
#ifdef __ANDROID__
    JNIEnv *env = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
    jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!env || !activity) return;
    jclass cls = env->GetObjectClass(activity);
    jmethodID mid = cls ? env->GetMethodID(cls, "startPickDiscFolder", "()V") : nullptr;
    if (mid) {
        env->CallVoidMethod(activity, mid);
        if (env->ExceptionCheck()) env->ExceptionClear();
    }
    if (cls) env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
#endif
}

int getPickDiscStateJni() {
#ifdef __ANDROID__
    JNIEnv *env = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
    jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!env || !activity) return kPickIdle;
    jclass cls = env->GetObjectClass(activity);
    jmethodID mid = cls ? env->GetMethodID(cls, "getPickDiscState", "()I") : nullptr;
    int st = kPickIdle;
    if (mid) {
        st = static_cast<int>(env->CallIntMethod(activity, mid));
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            st = kPickIdle;
        }
    }
    if (cls) env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
    return st;
#else
    return kPickIdle;
#endif
}

std::string callStringMethodJni(const char *method_name) {
#ifdef __ANDROID__
    JNIEnv *env = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
    jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!env || !activity) return {};
    jclass cls = env->GetObjectClass(activity);
    jmethodID mid = cls ? env->GetMethodID(cls, method_name, "()Ljava/lang/String;") : nullptr;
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
    (void)method_name;
    return {};
#endif
}
#endif

std::string findImportedXbe(const std::string &disc_dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(disc_dir, ec)) return {};
    std::string iso_candidate;
    for (const auto &entry : fs::recursive_directory_iterator(disc_dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        std::string name = entry.path().filename().string();
        for (char &c : name) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        if (name == "default.xbe") {
            return entry.path().string();
        }
        if (iso_candidate.empty() && name.size() > 4 &&
            name.substr(name.size() - 4) == ".iso") {
            iso_candidate = entry.path().string();
        }
    }
    // On-the-fly XISO extraction if the user dropped a raw .iso into disc/
    if (!iso_candidate.empty() && recomp_xiso_probe(iso_candidate.c_str(), nullptr)) {
        const RecompXisoResult r = recomp_xiso_extract(
            iso_candidate.c_str(), disc_dir.c_str(), nullptr, nullptr);
        if (r.ok) {
            for (const auto &entry : fs::recursive_directory_iterator(disc_dir, ec)) {
                if (!entry.is_regular_file(ec)) continue;
                std::string name = entry.path().filename().string();
                for (char &c : name) {
                    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
                }
                if (name == "default.xbe") {
                    return entry.path().string();
                }
            }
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

AndroidSettings loadSettings(const std::string &path,
                             const projecttenshin::vulkan::FreedrenoInfo &hw) {
    AndroidSettings s;
    // Budget/mid-range MediaTek/Mali GPUs (e.g. Mali-G57 MC2) and <=4 GB RAM
    // devices default to 1x (480p native) for 4x lower fillrate/VRAM pressure;
    // users can still switch to 2x in Settings or the In-Game Menu.
    if (hw.is_mali || hw.is_mediatek || hw.is_low_ram) {
        s.scale = 1;
        s.msaa = 1;
        s.simple_water = true;
    }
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

void applyRuntimeEnv(const AndroidSettings &s, const std::string &spirv_dir, const std::string &tmp_dir) {
    setenv("TMPDIR", tmp_dir.c_str(), 1);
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

#ifndef TENSHIN_ANDROID_BOOT_GAME

struct VulkanProbeReport {
    bool gpu_ok = false;
    std::string driver = "unavailable";
    std::string gpu_name = "unknown";
    bool spirv = false;
    bool depth_clamp = true;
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
    auto create_probe_dev = [](bool require_depth_clamp, const char *name) -> SDL_GPUDevice * {
        SDL_PropertiesID props = SDL_CreateProperties();
        if (!props) return nullptr;
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_ANISOTROPY_BOOLEAN, false);
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN, false);
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN, false);
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN, require_depth_clamp);
        if (name) SDL_SetStringProperty(props, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, name);
        SDL_GPUDevice *dev = SDL_CreateGPUDeviceWithProperties(props);
        SDL_DestroyProperties(props);
        return dev;
    };
    SDL_GPUDevice *device = create_probe_dev(true, "vulkan");
    if (!device) {
        rep.depth_clamp = false;
        device = create_probe_dev(false, "vulkan");
    }
    if (!device) {
        device = create_probe_dev(false, nullptr);
    }
    if (device) {
        rep.gpu_ok = true;
        const char *drv = SDL_GetGPUDeviceDriver(device);
        rep.driver = drv ? drv : "unknown";
        if (SDL_PropertiesID dp = SDL_GetGPUDeviceProperties(device)) {
            const char *gn = SDL_GetStringProperty(dp, SDL_PROP_GPU_DEVICE_NAME_STRING, "unknown");
            rep.gpu_name = gn ? gn : "unknown";
        }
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

// Convert normalized touch coordinates (0..1) into letterboxed 640x360 canvas coordinates.
void touchToCanvas(float nx, float ny, int out_w, int out_h, float &cx, float &cy) {
    const float ow = static_cast<float>(std::max(1, out_w));
    const float oh = static_cast<float>(std::max(1, out_h));
    const float sx = ow / static_cast<float>(kCanvasW);
    const float sy = oh / static_cast<float>(kCanvasH);
    const float scale = std::min(sx, sy);
    const float vw = static_cast<float>(kCanvasW) * scale;
    const float vh = static_cast<float>(kCanvasH) * scale;
    const float ox = (ow - vw) * 0.5f;
    const float oy = (oh - vh) * 0.5f;
    cx = (nx * ow - ox) / scale;
    cy = (ny * oh - oy) / scale;
}

bool inRect(float x, float y, SDL_FRect r) {
    return x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h;
}

SDL_Texture *loadBackdropTexture(SDL_Renderer *ren) {
    if (!ren) return nullptr;
    SDL_Surface *surf = SDL_LoadPNG("launcher-background.png");
    if (!surf) return nullptr;
    SDL_Texture *tex = SDL_CreateTextureFromSurface(ren, surf);
    SDL_DestroySurface(surf);
    return tex;
}

#endif

} // namespace

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    const std::string ext_root = getExternalRoot();
    const std::string disc_dir = ext_root + "/disc";
    const std::string settings_path = ext_root + "/launcher.json";
    const std::string cache_root = getCacheRoot();
    const std::string spirv_dir = cache_root + "/spirv-cache";
    const std::string tmp_dir = cache_root + "/tmp";

    std::error_code ec;
    std::filesystem::create_directories(disc_dir, ec);
    std::filesystem::create_directories(spirv_dir, ec);
    std::filesystem::create_directories(tmp_dir, ec);

#ifdef __ANDROID__
    // Never pop up the Android soft keyboard over DOA3 gameplay.
    SDL_SetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD, "0");
    // Use 64 KB full buffering on last_run.log to avoid FUSE write stalls.
    const std::string log_path = ext_root + "/last_run.log";
    if (FILE *lf = std::freopen(log_path.c_str(), "w", stderr)) {
        std::setvbuf(lf, nullptr, _IOFBF, 65536u);
    }
    __android_log_print(ANDROID_LOG_INFO, "ProjectTenshin",
                        "Starting v%s disc_dir=%s log=%s", TENSHIN_VERSION,
                        disc_dir.c_str(), log_path.c_str());
#endif

    const auto hw = projecttenshin::vulkan::probe_freedreno_environment();
    AndroidSettings settings = loadSettings(settings_path, hw);
    applyRuntimeEnv(settings, spirv_dir, tmp_dir);
    std::fprintf(stderr,
                 "[ProjectTenshin] Android SoC=%s snapdragon=%d mediatek=%d mali=%d ram=%lluMB low_ram=%d scale=%dx simple_water=%d\n",
                 hw.soc_model.empty() ? "unknown" : hw.soc_model.c_str(),
                 hw.is_snapdragon ? 1 : 0, hw.is_mediatek ? 1 : 0, hw.is_mali ? 1 : 0,
                 static_cast<unsigned long long>(hw.total_ram_mb), hw.is_low_ram ? 1 : 0,
                 settings.scale, settings.simple_water ? 1 : 0);

#ifdef TENSHIN_ANDROID_BOOT_GAME
    // Ensure the user's legal DOA3 disc folder is imported AND matches this AOT
    // build's region BEFORE creating the Vulkan swapchain, then boot Dead or Alive 3++.
    std::string xbe = findImportedXbe(disc_dir);
    if (xbe.empty()) {
        std::string picked = callPickDiscFolderBlockingJni();
        if (!picked.empty()) {
            xbe = findImportedXbe(disc_dir);
            if (xbe.empty()) xbe = picked;
        }
    }
    while (!xbe.empty()) {
        std::string mismatch_title, mismatch_msg;
        if (validateDiscMatchesAotBuild(xbe, mismatch_title, mismatch_msg)) {
            break;
        }
        std::fprintf(stderr, "[ProjectTenshin] %s: %s\n", mismatch_title.c_str(), mismatch_msg.c_str());
        std::fflush(stderr);
#ifdef __ANDROID__
        __android_log_print(ANDROID_LOG_ERROR, "ProjectTenshin", "%s: %s",
                            mismatch_title.c_str(), mismatch_msg.c_str());
#endif
        std::string picked = callShowDiscMismatchAndRepickJni(mismatch_title, mismatch_msg);
        if (picked.empty()) {
            return 0;
        }
        xbe = findImportedXbe(disc_dir);
        if (xbe.empty()) xbe = picked;
    }
    if (xbe.empty()) {
#ifdef __ANDROID__
        __android_log_print(ANDROID_LOG_ERROR, "ProjectTenshin", "No default.xbe found in %s", disc_dir.c_str());
#endif
        return 1;
    }
#ifdef __ANDROID__
    __android_log_print(ANDROID_LOG_INFO, "ProjectTenshin", "Launching runner with xbe=%s", xbe.c_str());
    // Pre-create the Vulkan SDL_Window right here on the real SDLThread OS stack
    // (before any fiber_switch_arm64.S stack switch) so Android JNI GetNativeWindow never fails.
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        SDL_Window *pre_win = nullptr;
        for (int i = 0; i < 100 && !pre_win; ++i) {
            SDL_PumpEvents();
            pre_win = SDL_CreateWindow("ProjectTenshin — Dead or Alive 3++", 1280, 720,
                                       SDL_WINDOW_VULKAN | SDL_WINDOW_FULLSCREEN);
            if (!pre_win) SDL_Delay(20);
        }
        if (pre_win) {
            recomp_d3d_presenter_set_android_window(pre_win);
            __android_log_print(ANDROID_LOG_INFO, "ProjectTenshin", "Pre-created Vulkan SDL_Window=%p", (void *)pre_win);
        } else {
            __android_log_print(ANDROID_LOG_ERROR, "ProjectTenshin", "Pre-create SDL_Window failed: %s", SDL_GetError());
        }
    }
#endif
    // Note: runner.cpp initializes audio across all online cores first, then pins
    // the guest thread to the perf/big cluster when PROJECTTENSHIN_PIN_PERF=1.
    std::vector<std::string> owned = {"doa3_android", "--xbe", xbe};
    std::vector<char *> cargv;
    for (auto &a : owned) cargv.push_back(a.data());
    cargv.push_back(nullptr);
    return recomp_runner_main(static_cast<int>(owned.size()), cargv.data());
#else
    // Use OpenGL ES for the launcher 2D UI so the standalone Vulkan probe and Android
    // background/foreground surface transitions remain completely isolated and rock-solid.
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "opengles2");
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
    SDL_Texture *bg_tex = loadBackdropTexture(ren);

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
        ? "No extracted DOA3 disc (default.xbe) imported yet."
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
        applyRuntimeEnv(settings, spirv_dir, tmp_dir);
    };

    const SDL_FRect run_test_btn{28.0f, 224.0f, 210.0f, 34.0f};
    const SDL_FRect import_btn{28.0f, 206.0f, 236.0f, 36.0f};

    bool running = true;
    bool app_paused = false;
    bool needs_surface_refresh = false;

    while (running) {
        // Poll async SAF picker state without ever blocking SDLThread
        const int pst = getPickDiscStateJni();
        if (pst == kPickDone || pst == kPickCancelled) {
            const std::string picked = callStringMethodJni("consumePickDiscResult");
            const std::string msg = callStringMethodJni("getPickDiscMessage");
            imported_xbe = findImportedXbe(disc_dir);
            if (!imported_xbe.empty()) {
                disc_status = "Imported: " + imported_xbe;
            } else if (!msg.empty()) {
                disc_status = msg;
            } else if (!picked.empty()) {
                disc_status = "Selected: " + picked;
            } else {
                disc_status = "No default.xbe imported.";
            }
            needs_surface_refresh = true;
        }

        int win_w = 1280, win_h = 720;
        SDL_GetRenderOutputSize(ren, &win_w, &win_h);

        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) {
                running = false;
            } else if (e.type == SDL_EVENT_WILL_ENTER_BACKGROUND || e.type == SDL_EVENT_DID_ENTER_BACKGROUND) {
                app_paused = true;
                touch_pad.clear();
            } else if (e.type == SDL_EVENT_WILL_ENTER_FOREGROUND || e.type == SDL_EVENT_DID_ENTER_FOREGROUND) {
                app_paused = false;
                needs_surface_refresh = true;
            } else if (e.type == SDL_EVENT_RENDER_TARGETS_RESET || e.type == SDL_EVENT_RENDER_DEVICE_RESET) {
                needs_surface_refresh = true;
            } else if (e.type == SDL_EVENT_GAMEPAD_ADDED) {
                SDL_OpenGamepad(e.gdevice.which);
            } else if (tab == TAB_TOUCH && !app_paused &&
                       (e.type == SDL_EVENT_FINGER_DOWN || e.type == SDL_EVENT_FINGER_MOTION ||
                        e.type == SDL_EVENT_FINGER_UP || e.type == SDL_EVENT_FINGER_CANCELED)) {
                auto pev = touch_pad.handle_event(e, win_w, win_h, true, false);
                if (pev.open_menu) {
                    tab = TAB_DIAG;
                    touch_pad.clear();
                }
            } else if (e.type == SDL_EVENT_FINGER_DOWN && !app_paused && pst != kPickBusy) {
                float cx = 0.0f, cy = 0.0f;
                touchToCanvas(e.tfinger.x, e.tfinger.y, win_w, win_h, cx, cy);
                if (cy >= 28.0f && cy <= 58.0f && cx >= 0.0f && cx <= kCanvasW) {
                    int hit = static_cast<int>(cx / (static_cast<float>(kCanvasW) / TAB_COUNT));
                    tab = std::clamp(hit, 0, TAB_COUNT - 1);
                    sel_row = 0;
                } else if (tab == TAB_TEST && inRect(cx, cy, run_test_btn)) {
                    runEmbeddedSelfTests();
                } else if (tab == TAB_DISC && inRect(cx, cy, import_btn)) {
                    disc_status = "Opening Android folder picker...";
                    startPickDiscFolderAsyncJni();
                } else if (tab == TAB_SETTINGS && cx >= 24.0f && cx <= kCanvasW - 24.0f &&
                           cy >= 76.0f && cy < 76.0f + 8 * 28.0f) {
                    int row = static_cast<int>((cy - 76.0f) / 28.0f);
                    sel_row = std::clamp(row, 0, 7);
                    cycleSetting(sel_row, cx >= kCanvasW * 0.62f ? 1 : -1);
                }
            } else if (e.type == SDL_EVENT_KEY_DOWN && !app_paused) {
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
                    else if (tab == TAB_DISC && pst != kPickBusy) {
                        disc_status = "Opening Android folder picker...";
                        startPickDiscFolderAsyncJni();
                    }
                }
            } else if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && !app_paused) {
                const auto b = e.gbutton.button;
                if (b == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) { tab = (tab + TAB_COUNT - 1) % TAB_COUNT; sel_row = 0; }
                else if (b == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) { tab = (tab + 1) % TAB_COUNT; sel_row = 0; }
                else if (b == SDL_GAMEPAD_BUTTON_DPAD_UP) sel_row = std::max(0, sel_row - 1);
                else if (b == SDL_GAMEPAD_BUTTON_DPAD_DOWN) sel_row = std::min(7, sel_row + 1);
                else if (b == SDL_GAMEPAD_BUTTON_DPAD_LEFT && tab == TAB_SETTINGS) cycleSetting(sel_row, -1);
                else if (b == SDL_GAMEPAD_BUTTON_DPAD_RIGHT && tab == TAB_SETTINGS) cycleSetting(sel_row, 1);
                else if (b == SDL_GAMEPAD_BUTTON_SOUTH) {
                    if (tab == TAB_TEST) runEmbeddedSelfTests();
                    else if (tab == TAB_DISC && pst != kPickBusy) {
                        disc_status = "Opening Android folder picker...";
                        startPickDiscFolderAsyncJni();
                    }
                } else if (b == SDL_GAMEPAD_BUTTON_EAST && tab == TAB_TOUCH) {
                    tab = TAB_DIAG;
                    touch_pad.clear();
                }
            }
        }

        if (app_paused) {
            SDL_Delay(50);
            continue;
        }

        if (needs_surface_refresh) {
            needs_surface_refresh = false;
            touch_pad.release_texture();
            if (bg_tex) {
                SDL_DestroyTexture(bg_tex);
                bg_tex = nullptr;
            }
            SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
            bg_tex = loadBackdropTexture(ren);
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
            drawText(ren, 28, 80, "ANDROID MOBILE VULKAN HARDWARE PROBE (SNAPDRAGON / MEDIATEK / MALI)", kGold);

            char line[160];
            std::snprintf(line, sizeof(line), "SoC: %s  (Snapdragon=%s  MediaTek=%s  Mali=%s  RAM=%lluMB)",
                          fd.soc_model.empty() ? "unknown" : fd.soc_model.c_str(),
                          fd.is_snapdragon ? "YES" : "NO",
                          fd.is_mediatek ? "YES" : "NO",
                          (fd.is_mali || projecttenshin::vulkan::is_mali_gpu_name(vk.gpu_name.c_str())) ? "YES" : "NO",
                          static_cast<unsigned long long>(fd.total_ram_mb));
            drawText(ren, 28, 102, line, kWhite);

            std::snprintf(line, sizeof(line), "CPU Cores: %zu online  heterogeneous=%s  (prime=%zu perf=%zu silver=%zu)",
                          topo.cores.size(), topo.heterogeneous ? "YES" : "NO",
                          topo.prime_cores.size(), topo.gold_cores.size(), topo.silver_cores.size());
            drawText(ren, 28, 118, line, kWhite);

            std::snprintf(line, sizeof(line), "GPU: %s  driver=%s  SPIR-V=%s  depthClamp=%s",
                          vk.gpu_name.c_str(), vk.driver.c_str(),
                          vk.spirv ? "YES" : "NO", vk.depth_clamp ? "YES" : "SW-CLIP");
            drawText(ren, 28, 138, line, vk.gpu_ok ? kLime : kRed);

            std::snprintf(line, sizeof(line), "Textures: BGRA8=%s  BC1/2/3=%s/%s/%s (%s)  A8=%s",
                          vk.bgra8 ? "OK" : "NO",
                          vk.bc1 ? "HW" : "SW", vk.bc2 ? "HW" : "SW", vk.bc3 ? "HW" : "SW",
                          (vk.bc1 && vk.bc2 && vk.bc3) ? "HW" : "SW-DXT",
                          vk.a8 ? "OK" : "EXP");
            drawText(ren, 28, 158, line, kCyan);

            std::snprintf(line, sizeof(line), "Depth:    D24S8(Mobile)=%s  D32S8=%s  D32F=%s",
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

            fillRect(ren, run_test_btn, kGold, 220);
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
                "INTERNAL SCALE", "HARDWARE MSAA", "ASPECT RATIO", "MOBILE DEPTH FORMAT",
                "SIMPLE WATER (MOBILE GPU)", "MASTER VOLUME", "ON-SCREEN TOUCH PAD", "PIN BIG/PRIME CORES"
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
            drawText(ren, 28, 106, "ROM-FREE RELEASE APK: no lifted x86 game code is shipped (no x86 interpreter).", kWhite);
            drawText(ren, 28, 124, "1. Tap IMPORT to copy your extracted DOA3 folder (default.xbe + .afs) into app storage.", kMuted);
            drawText(ren, 28, 142, "2. To boot and play DOA3 on Android, build your personal AOT APK locally on PC/Mac:", kMuted);
            drawText(ren, 28, 160, "   TENSHIN_DISC=/path/to/doa3.iso platform/android/build_apk.sh", kCyan);
            drawText(ren, 28, 178, "   (Raw .iso files cannot boot directly without AOT lifting via xboxrecomp.)", kGold);

            fillRect(ren, import_btn, pst == kPickBusy ? kMuted : kGold, 220);
            drawText(ren, 44, 220, pst == kPickBusy ? "IMPORTING DISC..." : "IMPORT DOA3 DISC FOLDER", kDark);

            drawText(ren, 28, 258, disc_status.substr(0, 72), imported_xbe.empty() ? kGold : kLime);
            if (disc_status.size() > 72) {
                drawText(ren, 28, 274, disc_status.substr(72, 72), imported_xbe.empty() ? kGold : kLime);
            }
            drawText(ren, 28, 298, "Storage: " + disc_dir.substr(0, 66), kMuted);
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
