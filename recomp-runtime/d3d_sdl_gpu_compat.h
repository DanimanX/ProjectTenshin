// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RECOMP_D3D_SDL_GPU_COMPAT_H
#define RECOMP_D3D_SDL_GPU_COMPAT_H

#include "d3d_draw_model.h"
#include "d3d_texture_model.h"

#include <SDL3/SDL.h>
#ifdef __ANDROID__
#include <android/log.h>
#include <dlfcn.h>
#endif

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

inline SDL_GPUBlendFactor hostBlendFactor(RecompD3dBlendFactor factor, bool alpha_channel)
{
    switch (factor) {
    case RECOMP_D3D_BLEND_ZERO: return SDL_GPU_BLENDFACTOR_ZERO;
    case RECOMP_D3D_BLEND_ONE: return SDL_GPU_BLENDFACTOR_ONE;
    case RECOMP_D3D_BLEND_SRC_COLOR:
        return alpha_channel ? SDL_GPU_BLENDFACTOR_SRC_ALPHA : SDL_GPU_BLENDFACTOR_SRC_COLOR;
    case RECOMP_D3D_BLEND_INV_SRC_COLOR:
        return alpha_channel ? SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA : SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_COLOR;
    case RECOMP_D3D_BLEND_SRC_ALPHA: return SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    case RECOMP_D3D_BLEND_INV_SRC_ALPHA: return SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    case RECOMP_D3D_BLEND_DST_ALPHA: return SDL_GPU_BLENDFACTOR_DST_ALPHA;
    case RECOMP_D3D_BLEND_INV_DST_ALPHA: return SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA;
    case RECOMP_D3D_BLEND_DST_COLOR:
        return alpha_channel ? SDL_GPU_BLENDFACTOR_DST_ALPHA : SDL_GPU_BLENDFACTOR_DST_COLOR;
    case RECOMP_D3D_BLEND_INV_DST_COLOR:
        return alpha_channel ? SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA : SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_COLOR;
    case RECOMP_D3D_BLEND_SRC_ALPHA_SATURATE: return SDL_GPU_BLENDFACTOR_SRC_ALPHA_SATURATE;
    case RECOMP_D3D_BLEND_CONSTANT_COLOR:
    case RECOMP_D3D_BLEND_CONSTANT_ALPHA: return SDL_GPU_BLENDFACTOR_CONSTANT_COLOR;
    case RECOMP_D3D_BLEND_INV_CONSTANT_COLOR:
    case RECOMP_D3D_BLEND_INV_CONSTANT_ALPHA: return SDL_GPU_BLENDFACTOR_ONE_MINUS_CONSTANT_COLOR;
    default: return SDL_GPU_BLENDFACTOR_ONE;
    }
}

inline SDL_GPUBlendOp hostBlendOp(RecompD3dBlendOp op)
{
    switch (op) {
    case RECOMP_D3D_BLEND_OP_MIN: return SDL_GPU_BLENDOP_MIN;
    case RECOMP_D3D_BLEND_OP_MAX: return SDL_GPU_BLENDOP_MAX;
    case RECOMP_D3D_BLEND_OP_SUBTRACT: return SDL_GPU_BLENDOP_SUBTRACT;
    case RECOMP_D3D_BLEND_OP_REVERSE_SUBTRACT: return SDL_GPU_BLENDOP_REVERSE_SUBTRACT;
    case RECOMP_D3D_BLEND_OP_ADD:
    default: return SDL_GPU_BLENDOP_ADD;
    }
}

inline SDL_GPUCompareOp hostCompareOp(RecompD3dCompareFunc func)
{
    switch (func) {
    case RECOMP_D3D_COMPARE_NEVER: return SDL_GPU_COMPAREOP_NEVER;
    case RECOMP_D3D_COMPARE_LESS: return SDL_GPU_COMPAREOP_LESS;
    case RECOMP_D3D_COMPARE_EQUAL: return SDL_GPU_COMPAREOP_EQUAL;
    case RECOMP_D3D_COMPARE_LESS_EQUAL: return SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    case RECOMP_D3D_COMPARE_GREATER: return SDL_GPU_COMPAREOP_GREATER;
    case RECOMP_D3D_COMPARE_NOT_EQUAL: return SDL_GPU_COMPAREOP_NOT_EQUAL;
    case RECOMP_D3D_COMPARE_GREATER_EQUAL: return SDL_GPU_COMPAREOP_GREATER_OR_EQUAL;
    case RECOMP_D3D_COMPARE_ALWAYS: return SDL_GPU_COMPAREOP_ALWAYS;
    default: return SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    }
}

inline SDL_GPUStencilOp hostStencilOp(RecompD3dStencilOp op)
{
    switch (op) {
    case RECOMP_D3D_STENCIL_KEEP: return SDL_GPU_STENCILOP_KEEP;
    case RECOMP_D3D_STENCIL_ZERO: return SDL_GPU_STENCILOP_ZERO;
    case RECOMP_D3D_STENCIL_REPLACE: return SDL_GPU_STENCILOP_REPLACE;
    case RECOMP_D3D_STENCIL_INCRSAT: return SDL_GPU_STENCILOP_INCREMENT_AND_CLAMP;
    case RECOMP_D3D_STENCIL_DECRSAT: return SDL_GPU_STENCILOP_DECREMENT_AND_CLAMP;
    case RECOMP_D3D_STENCIL_INVERT: return SDL_GPU_STENCILOP_INVERT;
    case RECOMP_D3D_STENCIL_INCRWRAP: return SDL_GPU_STENCILOP_INCREMENT_AND_WRAP;
    case RECOMP_D3D_STENCIL_DECRWRAP: return SDL_GPU_STENCILOP_DECREMENT_AND_WRAP;
    default: return SDL_GPU_STENCILOP_KEEP;
    }
}

inline SDL_GPUSamplerAddressMode hostAddressMode(uint32_t mode)
{
    switch (mode) {
    case 1: return SDL_GPU_SAMPLERADDRESSMODE_REPEAT;          // WRAP
    case 2: return SDL_GPU_SAMPLERADDRESSMODE_MIRRORED_REPEAT; // MIRROR
    case 3: return SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;    // CLAMP
    case 4: return SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;    // BORDER: SDL_GPU has no border color
    case 5: return SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;    // CLAMPTOEDGE
    default: return SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    }
}

inline uint64_t textureFingerprint(const void *bytes, uint32_t count)
{
    const auto *data = static_cast<const uint8_t *>(bytes);
    uint64_t hash = 0xcbf29ce484222325ull ^ count;
    if (count < 8u) {
        for (uint32_t i = 0u; i < count; ++i) hash = (hash ^ data[i]) * 0x100000001b3ull;
        return hash;
    }
#ifdef __ANDROID__
    constexpr uint32_t kSamples = 32u;
#else
    constexpr uint32_t kSamples = 128u;
#endif
    for (uint32_t i = 0u; i < kSamples; ++i) {
        uint64_t word;
        std::memcpy(&word, data + static_cast<uint64_t>(count - 8u) * i / (kSamples - 1u), 8u);
        hash = (hash ^ word) * 0x100000001b3ull;
    }
    return hash;
}

// Vertex programs key shaders and pipelines, so every token counts; the
// sampled texture fingerprint would let two programs share one shader.
inline uint64_t programHash(const uint32_t (*tokens)[4], uint32_t count)
{
    uint64_t hash = 0xcbf29ce484222325ull ^ count;
    const auto *words = reinterpret_cast<const uint64_t *>(tokens);
    const uint32_t word_count = count * 2u;
    for (uint32_t i = 0u; i < word_count; ++i) {
        hash = (hash ^ words[i]) * 0x100000001b3ull;
    }
    return hash;
}

inline SDL_GPUTextureFormat hostTextureFormat(uint32_t format_byte)
{
    switch (format_byte) {
    case RECOMP_D3D_TEXTURE_FORMAT_DXT1: return SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM;
    case RECOMP_D3D_TEXTURE_FORMAT_DXT3: return SDL_GPU_TEXTUREFORMAT_BC2_RGBA_UNORM;
    case RECOMP_D3D_TEXTURE_FORMAT_DXT5: return SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM;
    case RECOMP_D3D_TEXTURE_FORMAT_A8R8G8B8:
    case RECOMP_D3D_TEXTURE_FORMAT_P8: return SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
    case RECOMP_D3D_TEXTURE_FORMAT_A8: return SDL_GPU_TEXTUREFORMAT_A8_UNORM;
    default: return SDL_GPU_TEXTUREFORMAT_INVALID;
    }
}

inline bool isSwizzledTextureFormat(uint32_t format_byte)
{
    return format_byte == RECOMP_D3D_TEXTURE_FORMAT_A8R8G8B8 ||
           format_byte == RECOMP_D3D_TEXTURE_FORMAT_A8;
}

// The guest paces itself to 60 Hz. On Linux (gamescope on Steam Deck) and
// Adreno Android, MAILBOX presents without a second wait for the swapchain.
// On ARM Mali / MediaTek Android, default to VSYNC (FIFO) to save swapchain
// memory and avoid Mali MAILBOX driver quirks unless explicitly overridden.
inline bool preferMailbox(bool immediate, bool is_mali)
{
    if (const char *mode_env = std::getenv("RECOMP_VK_PRESENT_MODE")) {
        if (std::strcmp(mode_env, "mailbox") == 0) return true;
        if (std::strcmp(mode_env, "vsync") == 0 || std::strcmp(mode_env, "fifo") == 0) return false;
    }
#ifdef __ANDROID__
    if (is_mali) return false;
#else
    (void)is_mali;
#endif
#ifdef __linux__
    (void)immediate;
    return true;
#else
    return immediate;
#endif
}

// Create an SDL3 GPU device without requiring optional Vulkan 1.0 features
// (anisotropy, clipDistance, drawIndirectFirstInstance, and depthClamp on fallback)
// that ARM Mali-G57/G52 (MediaTek Dimensity/Helio) and PowerVR GPUs often omit.
inline SDL_GPUDevice *createCompatibleGpuDevice(SDL_GPUShaderFormat formats, bool &depth_clamp_supported)
{
    depth_clamp_supported = true;
    auto try_create = [&](bool require_depth_clamp) -> SDL_GPUDevice * {
        SDL_PropertiesID props = SDL_CreateProperties();
        if (!props) return nullptr;
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, false);
        if (formats & SDL_GPU_SHADERFORMAT_SPIRV) {
            SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
        }
        if (formats & SDL_GPU_SHADERFORMAT_MSL) {
            SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_MSL_BOOLEAN, true);
        }
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_ANISOTROPY_BOOLEAN, false);
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN, false);
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN, false);
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN, require_depth_clamp);
        SDL_GPUDevice *dev = SDL_CreateGPUDeviceWithProperties(props);
        SDL_DestroyProperties(props);
        return dev;
    };

    SDL_GPUDevice *dev = try_create(true);
    if (!dev) {
        std::fprintf(stderr, "[presenter] Vulkan device init with depthClamp failed (%s); retrying without depthClamp (Mali/mobile fallback)\n",
                     SDL_GetError());
        dev = try_create(false);
        if (dev) {
            depth_clamp_supported = false;
        }
    }
    return dev;
}

#ifdef __ANDROID__
// Android Dynamic Performance Framework (ADPF) via dlsym so minSdk 26 stays
// compatible while Android 12+ (Snapdragon / MediaTek Dimensity / Exynos)
// boosts CPU & GPU clocks dynamically to maintain locked 60 FPS (16.67 ms target).
struct AndroidAdpfHint {
    void *manager = nullptr;
    void *session = nullptr;
    void (*report_work)(void *, int64_t) = nullptr;
    void (*close_session)(void *) = nullptr;
    std::chrono::steady_clock::time_point frame_start{};
    bool frame_started = false;

    void init(int32_t guest_tid, int32_t render_tid) {
        void *lib = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
        if (!lib) return;
        using GetMgrFn = void *(*)();
        using CreateFn = void *(*)(void *, const int32_t *, size_t, int64_t);
        using ReportFn = void (*)(void *, int64_t);
        using CloseFn = void (*)(void *);
        auto get_mgr = reinterpret_cast<GetMgrFn>(dlsym(lib, "APerformanceHint_getManager"));
        auto create = reinterpret_cast<CreateFn>(dlsym(lib, "APerformanceHint_createSession"));
        report_work = reinterpret_cast<ReportFn>(dlsym(lib, "APerformanceHint_reportActualWorkDuration"));
        close_session = reinterpret_cast<CloseFn>(dlsym(lib, "APerformanceHint_closeSession"));
        if (!get_mgr || !create || !report_work) return;
        manager = get_mgr();
        if (!manager) return;
        int32_t tids[2] = {guest_tid, render_tid};
        const size_t count = (render_tid > 0 && render_tid != guest_tid) ? 2u : 1u;
        session = create(manager, tids, count, 13500000LL);
        if (session) {
            __android_log_print(ANDROID_LOG_INFO, "ProjectTenshinPerf",
                                "ADPF PerformanceHint session active (guest=%d render=%d target=13.5ms)",
                                guest_tid, render_tid);
        }
    }

    void onPresent() {
        const auto now = std::chrono::steady_clock::now();
        if (session && report_work && frame_started) {
            const int64_t ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now - frame_start).count();
            if (ns > 0 && ns < 500000000LL) {
                report_work(session, ns);
            }
        }
        frame_start = now;
        frame_started = true;
    }

    void shutdown() {
        if (session && close_session) {
            close_session(session);
        }
        session = nullptr;
    }
};
#endif

} // namespace

#endif // RECOMP_D3D_SDL_GPU_COMPAT_H
