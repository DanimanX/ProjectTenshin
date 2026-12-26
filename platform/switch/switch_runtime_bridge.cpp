// SPDX-License-Identifier: GPL-3.0-or-later
// ProjectTenshin — Nintendo Switch native AOT host bridge.
// Connects the lifted DOA3 AOT runtime (recomp_program_objects) to:
//   - Turbo Switch Vulkan (Mesa 26.2.3 NVK) via switch_vk.h
//   - switch-sdl2 48 kHz stereo PCM audio output
//   - libnx Joy-Con / Pro Controller input (Xbox 4-port gamepad mapping)
//   - Switch-safe perf overlay & UPnP no-ops
#include "audio_output.h"
#include "d3d_presenter.h"
#include "input_host_win32.h"
#include "input_pulse_source.h"
#include "perf_overlay.h"
#include "switch_vk.h"

#include <SDL2/SDL.h>
#include <switch.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

struct RecompD3dPresenter {
    uint32_t width = 1280u;
    uint32_t height = 720u;
    uint32_t swap_count = 0u;
    bool vk_active = false;
#if defined(TENSHIN_SWITCH_VULKAN)
    projecttenshin::nintendo_switch::SwitchVkPresenter vk;
#endif
    std::vector<uint32_t> fb;
};

namespace {

constexpr uint16_t kXboxDpadUp    = 0x0001u;
constexpr uint16_t kXboxDpadDown  = 0x0002u;
constexpr uint16_t kXboxDpadLeft  = 0x0004u;
constexpr uint16_t kXboxDpadRight = 0x0008u;
constexpr uint16_t kXboxStart     = 0x0010u;
constexpr uint16_t kXboxBack      = 0x0020u;
constexpr uint16_t kXboxLThumb    = 0x0040u;
constexpr uint16_t kXboxRThumb    = 0x0080u;

SDL_AudioDeviceID g_audio_dev = 0;
bool g_audio_ready = false;
PadState g_pads[RECOMP_INPUT_PORT_COUNT];
bool g_pads_inited = false;
RecompInputComboHook g_combo_hook = nullptr;
RecompInputCaptureHook g_capture_hook = nullptr;

void ensure_pads_inited()
{
    if (g_pads_inited) return;
    padConfigureInput(RECOMP_INPUT_PORT_COUNT, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&g_pads[0]);
    for (uint32_t i = 1u; i < RECOMP_INPUT_PORT_COUNT; ++i) {
        padInitialize(&g_pads[i], static_cast<HidNpadIdType>(HidNpadIdType_No1 + i));
    }
    g_pads_inited = true;
}

} // namespace

extern "C" {

/* ---------------- D3D Presenter (Turbo Switch Vulkan NVK) ---------------- */

RecompD3dPresenterError recomp_d3d_presenter_create(
    const RecompD3dPresenterConfig *config,
    RecompD3dPresenter **presenter)
{
    if (!config || !presenter || *presenter != nullptr) {
        return RECOMP_D3D_PRESENTER_INVALID_ARGUMENT;
    }
    auto *p = new RecompD3dPresenter();
    p->width = 1280u;
    p->height = 720u;
    p->fb.assign(static_cast<size_t>(p->width) * p->height, 0xFF0A0C16u);
#if defined(TENSHIN_SWITCH_VULKAN)
    p->vk_active = p->vk.init(false);
#endif
    *presenter = p;
    return RECOMP_D3D_PRESENTER_OK;
}

RecompD3dPresenterError recomp_d3d_presenter_submit(
    RecompD3dPresenter *presenter,
    const RecompD3dPresenterCommand *command)
{
    if (!presenter || !command) return RECOMP_D3D_PRESENTER_INVALID_ARGUMENT;
    if (!appletMainLoop()) return RECOMP_D3D_PRESENTER_CLOSED;

    switch (command->type) {
    case RECOMP_D3D_PRESENTER_COMMAND_CLEAR:
        if (command->data.clear.clear_color && !command->data.clear.target.offscreen) {
            const uint32_t argb = command->data.clear.color;
            const uint8_t r = static_cast<uint8_t>((argb >> 16) & 0xFFu);
            const uint8_t g = static_cast<uint8_t>((argb >> 8) & 0xFFu);
            const uint8_t b = static_cast<uint8_t>(argb & 0xFFu);
            const uint32_t rgba = static_cast<uint32_t>(r) |
                                  (static_cast<uint32_t>(g) << 8) |
                                  (static_cast<uint32_t>(b) << 16) |
                                  0xFF000000u;
            std::fill(presenter->fb.begin(), presenter->fb.end(), rgba);
        }
        break;
    case RECOMP_D3D_PRESENTER_COMMAND_PRESENT:
        ++presenter->swap_count;
#if defined(TENSHIN_SWITCH_VULKAN)
        if (presenter->vk_active) {
            presenter->vk.present(
                presenter->fb.data(),
                static_cast<int>(presenter->width),
                static_cast<int>(presenter->height),
                true);
        }
#endif
        break;
    case RECOMP_D3D_PRESENTER_COMMAND_DRAW:
    case RECOMP_D3D_PRESENTER_COMMAND_GAMMA:
    case RECOMP_D3D_PRESENTER_COMMAND_SHAPE:
        break;
    default:
        return RECOMP_D3D_PRESENTER_UNSUPPORTED_COMMAND;
    }
    return RECOMP_D3D_PRESENTER_OK;
}

RecompD3dPresenterError recomp_d3d_presenter_destroy(RecompD3dPresenter **presenter)
{
    if (!presenter || !*presenter) return RECOMP_D3D_PRESENTER_INVALID_ARGUMENT;
#if defined(TENSHIN_SWITCH_VULKAN)
    if ((*presenter)->vk_active) {
        (*presenter)->vk.shutdown();
    }
#endif
    delete *presenter;
    *presenter = nullptr;
    return RECOMP_D3D_PRESENTER_OK;
}

RecompD3dPresenterError recomp_d3d_presenter_release_memory(
    RecompD3dPresenter *, uint32_t, uint32_t)
{
    return RECOMP_D3D_PRESENTER_OK;
}

void recomp_d3d_presenter_set_immediate_present(bool) {}
void recomp_d3d_presenter_report_draw_textures(void) {}

/* ---------------- Audio Output (switch-sdl2 48 kHz Stereo) --------------- */

void recomp_audio_output_initialize(void)
{
    if (g_audio_ready) return;
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) return;
    SDL_AudioSpec want{};
    want.freq = 48000;
    want.format = AUDIO_S16LSB;
    want.channels = 2;
    want.samples = 1024;
    g_audio_dev = SDL_OpenAudioDevice(nullptr, 0, &want, nullptr, 0);
    if (g_audio_dev != 0) {
        SDL_PauseAudioDevice(g_audio_dev, 0);
        g_audio_ready = true;
    }
}

void recomp_audio_output_shutdown(void)
{
    if (g_audio_dev != 0) {
        SDL_CloseAudioDevice(g_audio_dev);
        g_audio_dev = 0;
    }
    g_audio_ready = false;
}

void recomp_audio_output_reset_voice(uint32_t) {}

int recomp_audio_output_enabled(void)
{
    return g_audio_ready ? 1 : 0;
}

void recomp_audio_output_submit(
    uint32_t, const uint8_t *pcm, uint32_t bytes,
    uint32_t sample_rate, uint32_t channels, uint32_t bits_per_sample,
    int32_t volume_hundredth_db)
{
    if (!g_audio_ready || !pcm || bytes == 0u || sample_rate == 0u) return;
    if (SDL_GetQueuedAudioSize(g_audio_dev) > 48000u * 4u) return;
    const float gain = volume_hundredth_db <= -10000
        ? 0.0f
        : std::pow(10.0f, static_cast<float>(volume_hundredth_db) / 2000.0f);
    if (bits_per_sample == 16u && channels == 2u && sample_rate == 48000u) {
        if (gain >= 0.99f) {
            SDL_QueueAudio(g_audio_dev, pcm, bytes);
        } else {
            const size_t n = bytes / 2u;
            std::vector<int16_t> tmp(n);
            const auto *in = reinterpret_cast<const int16_t *>(pcm);
            for (size_t i = 0; i < n; ++i) {
                tmp[i] = static_cast<int16_t>(static_cast<float>(in[i]) * gain);
            }
            SDL_QueueAudio(g_audio_dev, tmp.data(), bytes);
        }
    }
}

/* ---------------- Input Host (libnx Joy-Con / Pro Controller) ------------ */

bool recomp_input_host_sample(uint32_t port, RecompInputGamepad *gamepad)
{
    if (!gamepad || port >= RECOMP_INPUT_PORT_COUNT) return false;
    ensure_pads_inited();
    std::memset(gamepad, 0, sizeof *gamepad);
    padUpdate(&g_pads[port]);
    const u64 k = padGetButtons(&g_pads[port]);

    uint16_t buttons = 0u;
    if (k & HidNpadButton_Up)     buttons |= kXboxDpadUp;
    if (k & HidNpadButton_Down)   buttons |= kXboxDpadDown;
    if (k & HidNpadButton_Left)   buttons |= kXboxDpadLeft;
    if (k & HidNpadButton_Right)  buttons |= kXboxDpadRight;
    if (k & HidNpadButton_Plus)   buttons |= kXboxStart;
    if (k & HidNpadButton_Minus)  buttons |= kXboxBack;
    if (k & HidNpadButton_StickL) buttons |= kXboxLThumb;
    if (k & HidNpadButton_StickR) buttons |= kXboxRThumb;
    gamepad->buttons = buttons;

    /* Nintendo B/A/Y/X -> Xbox A/B/X/Y physical diamond positions */
    if (k & HidNpadButton_B)  gamepad->analog_buttons[RECOMP_INPUT_ANALOG_A] = 0xFFu;
    if (k & HidNpadButton_A)  gamepad->analog_buttons[RECOMP_INPUT_ANALOG_B] = 0xFFu;
    if (k & HidNpadButton_Y)  gamepad->analog_buttons[RECOMP_INPUT_ANALOG_X] = 0xFFu;
    if (k & HidNpadButton_X)  gamepad->analog_buttons[RECOMP_INPUT_ANALOG_Y] = 0xFFu;
    if (k & HidNpadButton_L)  gamepad->analog_buttons[RECOMP_INPUT_ANALOG_WHITE] = 0xFFu;
    if (k & HidNpadButton_R)  gamepad->analog_buttons[RECOMP_INPUT_ANALOG_BLACK] = 0xFFu;
    if (k & HidNpadButton_ZL) gamepad->analog_buttons[RECOMP_INPUT_ANALOG_LTRIG] = 0xFFu;
    if (k & HidNpadButton_ZR) gamepad->analog_buttons[RECOMP_INPUT_ANALOG_RTRIG] = 0xFFu;

    const HidAnalogStickState ls = padGetStickPos(&g_pads[port], 0);
    const HidAnalogStickState rs = padGetStickPos(&g_pads[port], 1);
    gamepad->thumb_lx = static_cast<int16_t>(ls.x);
    gamepad->thumb_ly = static_cast<int16_t>(ls.y);
    gamepad->thumb_rx = static_cast<int16_t>(rs.x);
    gamepad->thumb_ry = static_cast<int16_t>(rs.y);

    const uint16_t stick_clicks = buttons & (kXboxLThumb | kXboxRThumb);
    if (g_combo_hook != nullptr && g_combo_hook(port, gamepad)) {
        std::memset(gamepad, 0, sizeof *gamepad);
    }
    if (g_capture_hook != nullptr) {
        g_capture_hook(port, gamepad, stick_clicks);
    }
    return port == 0u || padIsConnected(&g_pads[port]);
}

void recomp_input_host_set_vibration(uint32_t, uint16_t, uint16_t) {}
void recomp_input_host_stop_vibration(void) {}
void recomp_input_host_set_combo_hook(RecompInputComboHook hook) { g_combo_hook = hook; }
void recomp_input_host_set_capture_hook(RecompInputCaptureHook hook) { g_capture_hook = hook; }
void recomp_input_host_keyboard_buttons(RecompInputGamepad *p) { if (p) std::memset(p, 0, sizeof *p); }
void recomp_input_host_typing_buttons(RecompInputGamepad *p) { if (p) std::memset(p, 0, sizeof *p); }
bool recomp_input_host_key(RecompInputHostKey) { return false; }
bool recomp_input_host_mouse_drag(float *dx, float *dy) { if (dx) *dx = 0.0f; if (dy) *dy = 0.0f; return false; }
void recomp_input_host_set_touch_state(uint16_t, const uint8_t[RECOMP_INPUT_ANALOG_BUTTON_COUNT], int16_t, int16_t) {}

/* ---------------- Perf Overlay & Netplay UPnP stubs ---------------------- */

const char *recomp_perf_meter_frame(RecompPerfMeter *, double, bool) { return nullptr; }
void recomp_perf_overlay(const RecompD3dPresenterTarget *) {}
bool recomp_netplay_open_router_port(uint16_t, char *address, size_t size)
{
    if (address && size > 0u) address[0] = '\0';
    return false;
}
void recomp_netplay_close_router_port(void) {}

} /* extern "C" */
