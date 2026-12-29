// SPDX-License-Identifier: GPL-3.0-or-later
// ProjectTenshin — Android toggleable Xbox / DOA3 touch controller overlay.
#include "touch_pad.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace projecttenshin::android {

namespace {
constexpr float kPi = 3.14159265358979323846f;

bool point_in_rect(float px, float py, float x, float y, float w, float h, float pad = 0.0f) {
    return px >= x - pad && px <= x + w + pad && py >= y - pad && py <= y + h + pad;
}

void draw_filled_circle(SDL_Renderer *ren, float cx, float cy, float r,
                        uint8_t cr, uint8_t cg, uint8_t cb, uint8_t ca) {
    SDL_SetRenderDrawColor(ren, cr, cg, cb, ca);
    const int ir = static_cast<int>(std::ceil(r));
    for (int dy = -ir; dy <= ir; ++dy) {
        const float fy = static_cast<float>(dy);
        const float span = std::sqrt(std::max(0.0f, r * r - fy * fy));
        SDL_FRect row{cx - span, cy + fy, span * 2.0f, 1.0f};
        SDL_RenderFillRect(ren, &row);
    }
}

void draw_circle_ring(SDL_Renderer *ren, float cx, float cy, float r, float thickness,
                      uint8_t cr, uint8_t cg, uint8_t cb, uint8_t ca) {
    SDL_SetRenderDrawColor(ren, cr, cg, cb, ca);
    const float r_in = std::max(0.0f, r - thickness);
    const int ir = static_cast<int>(std::ceil(r));
    for (int dy = -ir; dy <= ir; ++dy) {
        const float fy = static_cast<float>(dy);
        const float outer = std::sqrt(std::max(0.0f, r * r - fy * fy));
        if (std::fabs(fy) >= r_in) {
            SDL_FRect row{cx - outer, cy + fy, outer * 2.0f, 1.0f};
            SDL_RenderFillRect(ren, &row);
        } else {
            const float inner = std::sqrt(std::max(0.0f, r_in * r_in - fy * fy));
            SDL_FRect left{cx - outer, cy + fy, outer - inner, 1.0f};
            SDL_FRect right{cx + inner, cy + fy, outer - inner, 1.0f};
            SDL_RenderFillRect(ren, &left);
            SDL_RenderFillRect(ren, &right);
        }
    }
}

void draw_centered_text(SDL_Renderer *ren, float cx, float cy, const char *label,
                        float scale, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (!label || !label[0]) return;
    const float w = static_cast<float>(std::strlen(label)) * 8.0f * scale;
    const float h = 8.0f * scale;
    SDL_SetRenderScale(ren, scale, scale);
    SDL_SetRenderDrawColor(ren, r, g, b, a);
    SDL_RenderDebugText(ren, (cx - w * 0.5f) / scale, (cy - h * 0.5f) / scale, label);
    SDL_SetRenderScale(ren, 1.0f, 1.0f);
}
} // namespace

TouchPad::~TouchPad() {
    release_texture();
}

void TouchPad::release_texture() {
    if (cache_tex_) {
        SDL_DestroyTexture(cache_tex_);
        cache_tex_ = nullptr;
    }
    cache_w_ = 0;
    cache_h_ = 0;
    cache_bits_ = 0xffffffffu;
}

void TouchPad::clear() {
    fingers_.clear();
    stick_dx_ = 0.0f;
    stick_dy_ = 0.0f;
}

TouchPad::Layout TouchPad::compute_layout(int ow_i, int oh_i) {
    Layout L{};
    const float ow = static_cast<float>(std::max(1, ow_i));
    const float oh = static_cast<float>(std::max(1, oh_i));
    L.ow = ow;
    L.oh = oh;

    const float unit = std::min(oh, ow * 0.5625f);
    const float margin_x = unit * 0.055f;
    const float margin_y = unit * 0.080f;

    // Left: circular 8-way rolling D-pad / analog stick
    L.dpad_r = unit * 0.195f;
    L.dpad_cx = margin_x + L.dpad_r;
    L.dpad_cy = oh - margin_y - L.dpad_r;

    // Right: Xbox / DOA3 diamond 4-face buttons (A=Throw, B=Kick, X=Free/Hold, Y=Punch)
    const float r_btn = unit * 0.088f;
    const float spread = r_btn * 1.95f;
    const float dcx = ow - margin_x - r_btn - spread;
    const float dcy = oh - margin_y - r_btn - spread;

    L.face[0] = {XT_A, "A/T", dcx,          dcy + spread, r_btn,  50, 225, 115}; // Green (Throw)
    L.face[1] = {XT_B, "B/K", dcx + spread, dcy,          r_btn, 255,  72,  86}; // Red (Kick)
    L.face[2] = {XT_X, "X/F", dcx - spread, dcy,          r_btn,  65, 175, 255}; // Blue (Free/Hold)
    L.face[3] = {XT_Y, "Y/P", dcx,          dcy - spread, r_btn, 255, 200,  55}; // Amber (Punch)

    // Top shoulder & trigger pills + BACK / START / MENU
    const float sh_w = unit * 0.19f;
    const float sh_h = unit * 0.082f;
    const float sh_y = unit * 0.045f;
    const float sh_gap = unit * 0.025f;

    L.pills[0] = {XT_LT, "LT", margin_x,                         sh_y, sh_w, sh_h, 115, 200, 255};
    L.pills[1] = {XT_LB, "LB", margin_x + sh_w + sh_gap,         sh_y, sh_w, sh_h,  85, 165, 235};
    L.pills[2] = {XT_RT, "RT", ow - margin_x - sh_w,             sh_y, sh_w, sh_h, 255, 170,  95};
    L.pills[3] = {XT_RB, "RB", ow - margin_x - sh_w * 2 - sh_gap, sh_y, sh_w, sh_h, 235, 145,  80};

    const float pill_w = unit * 0.145f;
    const float pill_h = unit * 0.068f;
    const float pill_gap = unit * 0.024f;
    const float cx = ow * 0.5f;
    L.pills[4] = {XT_BACK,  "BACK",  cx - pill_w * 1.5f - pill_gap, sh_y, pill_w, pill_h, 190, 180, 170};
    L.pills[5] = {XT_START, "START", cx - pill_w * 0.5f,            sh_y, pill_w, pill_h, 241, 197, 143};
    L.pills[6] = {0u,       "MENU",  cx + pill_w * 0.5f + pill_gap, sh_y, pill_w, pill_h,  80, 215, 255};

    return L;
}

TouchPadEvents TouchPad::handle_event(const SDL_Event &e, int ow, int oh, bool visible, bool menu_open) {
    TouchPadEvents ev{};
    const bool is_down = (e.type == SDL_EVENT_FINGER_DOWN);
    const bool is_motion = (e.type == SDL_EVENT_FINGER_MOTION);
    const bool is_up = (e.type == SDL_EVENT_FINGER_UP || e.type == SDL_EVENT_FINGER_CANCELED);
    if (!is_down && !is_motion && !is_up) return ev;

    const int64_t fid = static_cast<int64_t>(e.tfinger.fingerID);
    const float nx = e.tfinger.x;
    const float ny = e.tfinger.y;
    const Layout L = compute_layout(ow, oh);
    const float px = nx * L.ow;
    const float py = ny * L.oh;

    if (is_down) {
        if (!visible && !menu_open) {
            fingers_.push_back({fid, nx, ny, false});
            if (fingers_.size() >= 2) {
                ev.open_menu = true;
                clear();
            }
            return ev;
        }
        if (visible && !menu_open) {
            const RectBtn &m = L.pills[6];
            if (point_in_rect(px, py, m.x, m.y, m.w, m.h, m.h * 0.25f)) {
                ev.open_menu = true;
                clear();
                return ev;
            }
        }
        const float dx = px - L.dpad_cx;
        const float dy = py - L.dpad_cy;
        const bool on_dpad = (dx * dx + dy * dy) <= (L.dpad_r * 1.45f) * (L.dpad_r * 1.45f);
        auto it = std::find_if(fingers_.begin(), fingers_.end(), [&](const Finger &f) { return f.id == fid; });
        if (it != fingers_.end()) {
            it->x = nx;
            it->y = ny;
            it->is_dpad = on_dpad;
        } else {
            fingers_.push_back({fid, nx, ny, on_dpad});
        }
    } else if (is_motion) {
        for (Finger &f : fingers_) {
            if (f.id == fid) {
                f.x = nx;
                f.y = ny;
                break;
            }
        }
    } else if (is_up) {
        fingers_.erase(std::remove_if(fingers_.begin(), fingers_.end(),
                                      [&](const Finger &f) { return f.id == fid; }),
                       fingers_.end());
    }
    return ev;
}

uint32_t TouchPad::active_mask(int ow, int oh, bool visible) const {
    stick_dx_ = 0.0f;
    stick_dy_ = 0.0f;
    if (!visible || fingers_.empty()) return 0u;

    const Layout L = compute_layout(ow, oh);
    uint32_t on = 0u;

    for (const Finger &f : fingers_) {
        const float px = f.x * L.ow;
        const float py = f.y * L.oh;

        if (f.is_dpad) {
            const float dx = px - L.dpad_cx;
            const float dy = py - L.dpad_cy;
            const float dist = std::sqrt(dx * dx + dy * dy);
            const float norm = std::min(1.0f, dist / std::max(1.0f, L.dpad_r));
            if (dist > 1e-3f) {
                stick_dx_ = (dx / dist) * norm;
                stick_dy_ = (dy / dist) * norm;
            }
            if (dist >= L.dpad_r * 0.18f) {
                const float deg = std::atan2(dy, dx) * (180.0f / kPi);
                if (deg > -67.5f && deg < 67.5f) on |= XT_RIGHT;
                if (deg > 112.5f || deg < -112.5f) on |= XT_LEFT;
                if (deg > 22.5f && deg < 157.5f) on |= XT_DOWN;
                if (deg < -22.5f && deg > -157.5f) on |= XT_UP;
            }
            continue;
        }

        bool hit_pill = false;
        for (int i = 0; i < 6; ++i) {
            const RectBtn &p = L.pills[i];
            if (point_in_rect(px, py, p.x, p.y, p.w, p.h, p.h * 0.22f)) {
                on |= p.bit;
                hit_pill = true;
            }
        }
        if (hit_pill) continue;

        for (int i = 0; i < 4; ++i) {
            const CircleBtn &b = L.face[i];
            const float dx = px - b.cx;
            const float dy = py - b.cy;
            const float hr = b.r * 1.24f;
            if (dx * dx + dy * dy <= hr * hr) {
                on |= b.bit;
            }
        }
    }
    return on;
}

void TouchPad::render(SDL_Renderer *ren, int ow, int oh, uint32_t active_bits, bool visible) {
    if (!ren || !visible || ow <= 0 || oh <= 0) return;

    const int qx = static_cast<int>(std::round(stick_dx_ * 8.0f));
    const int qy = static_cast<int>(std::round(stick_dy_ * 8.0f));
    const bool needs_rebuild = !cache_tex_ || cache_w_ != ow || cache_h_ != oh ||
                               cache_bits_ != active_bits || cache_stick_qx_ != qx || cache_stick_qy_ != qy;

    if (needs_rebuild) {
        if (!cache_tex_ || cache_w_ != ow || cache_h_ != oh) {
            release_texture();
            cache_tex_ = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, ow, oh);
            if (!cache_tex_) return;
            SDL_SetTextureBlendMode(cache_tex_, SDL_BLENDMODE_BLEND);
            cache_w_ = ow;
            cache_h_ = oh;
        }

        SDL_Texture *prev_target = SDL_GetRenderTarget(ren);
        SDL_SetRenderTarget(ren, cache_tex_);
        SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 0);
        SDL_RenderClear(ren);

        const Layout L = compute_layout(ow, oh);
        const float text_scale = std::max(1.0f, std::floor(std::min(L.ow, L.oh) / 360.0f));

        // Left rolling D-pad / thumbstick
        draw_filled_circle(ren, L.dpad_cx, L.dpad_cy, L.dpad_r, 14, 14, 22, 115);
        draw_circle_ring(ren, L.dpad_cx, L.dpad_cy, L.dpad_r, std::max(2.0f, L.dpad_r * 0.045f), 232, 191, 138, 175);
        // Crosshair ticks
        SDL_SetRenderDrawColor(ren, 232, 191, 138, 120);
        SDL_FRect hbar{L.dpad_cx - L.dpad_r * 0.55f, L.dpad_cy - 2.0f, L.dpad_r * 1.10f, 4.0f};
        SDL_FRect vbar{L.dpad_cx - 2.0f, L.dpad_cy - L.dpad_r * 0.55f, 4.0f, L.dpad_r * 1.10f};
        SDL_RenderFillRect(ren, &hbar);
        SDL_RenderFillRect(ren, &vbar);
        // Thumb nub
        const float nub_x = L.dpad_cx + stick_dx_ * L.dpad_r * 0.45f;
        const float nub_y = L.dpad_cy + stick_dy_ * L.dpad_r * 0.45f;
        const bool dpad_active = (active_bits & (XT_UP | XT_DOWN | XT_LEFT | XT_RIGHT)) != 0u;
        draw_filled_circle(ren, nub_x, nub_y, L.dpad_r * 0.34f,
                           dpad_active ? 241 : 195, dpad_active ? 197 : 185, dpad_active ? 143 : 175,
                           dpad_active ? 210 : 155);

        // Right 4 face buttons (Xbox / DOA3 diamond)
        for (const CircleBtn &b : L.face) {
            const bool pressed = (active_bits & b.bit) != 0u;
            draw_filled_circle(ren, b.cx, b.cy, b.r,
                               b.cr, b.cg, b.cb, pressed ? 205 : 72);
            draw_circle_ring(ren, b.cx, b.cy, b.r, std::max(2.0f, b.r * 0.075f),
                             b.cr, b.cg, b.cb, pressed ? 255 : 210);
            draw_centered_text(ren, b.cx, b.cy, b.label, text_scale,
                               255, 255, 255, pressed ? 255 : 235);
        }

        // Shoulder, trigger, BACK, START, MENU pills
        for (const RectBtn &p : L.pills) {
            const bool pressed = (p.bit != 0u) && ((active_bits & p.bit) != 0u);
            SDL_FRect r{p.x, p.y, p.w, p.h};
            SDL_SetRenderDrawColor(ren, p.cr, p.cg, p.cb, pressed ? 200 : 62);
            SDL_RenderFillRect(ren, &r);
            SDL_SetRenderDrawColor(ren, p.cr, p.cg, p.cb, pressed ? 255 : 200);
            SDL_RenderRect(ren, &r);
            draw_centered_text(ren, p.x + p.w * 0.5f, p.y + p.h * 0.5f, p.label,
                               text_scale, 255, 255, 255, pressed ? 255 : 230);
        }

        SDL_SetRenderTarget(ren, prev_target);
        cache_bits_ = active_bits;
        cache_stick_qx_ = qx;
        cache_stick_qy_ = qy;
    }

    if (cache_tex_) {
        SDL_RenderTexture(ren, cache_tex_, nullptr, nullptr);
    }
}

} // namespace projecttenshin::android

#ifdef RECOMP_ANDROID_TOUCH_OVERLAY
#include "imgui.h"
#include "input_host_win32.h"
#include "input_pulse_source.h"
#include "stop_report.h"

#include <cfloat>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#ifdef __ANDROID__
#include <android/log.h>
#endif

namespace {

projecttenshin::android::TouchPad g_live_touch_pad;
// 0 = AUTO (hide automatically when physical gamepad connected), 1 = ON, 2 = OFF
int g_touch_mode = 0;
bool g_in_game_menu_open = false;
uint32_t g_live_touch_mask = 0u;
float g_live_stick_x = 0.0f;
float g_live_stick_y = 0.0f;
int g_menu_pressed_idx = -1;

struct MenuRect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    bool contains(float px, float py) const {
        return px >= x && px <= x + w && py >= y && py <= y + h;
    }
};

constexpr int kMenuItemCount = 7;

struct MenuLayout {
    MenuRect panel;
    MenuRect header;
    MenuRect items[kMenuItemCount];
    float font_title = 28.0f;
    float font_item = 22.0f;
    float radius = 12.0f;
};

MenuLayout compute_menu_layout(float width, float height)
{
    MenuLayout M{};
    const float unit = std::min(height, width * 0.65f);
    const float mw = std::clamp(width * 0.72f, std::min(width * 0.92f, 420.0f), width * 0.86f);
    const float mh = std::clamp(height * 0.84f, std::min(height * 0.92f, 360.0f), height * 0.90f);
    M.panel = {(width - mw) * 0.5f, (height - mh) * 0.5f, mw, mh};
    M.radius = std::max(8.0f, unit * 0.014f);

    const float pad_x = mw * 0.055f;
    const float pad_y = mh * 0.045f;
    const float header_h = mh * 0.115f;
    M.header = {M.panel.x + pad_x, M.panel.y + pad_y, mw - pad_x * 2.0f, header_h};

    const float list_top = M.header.y + M.header.h + mh * 0.025f;
    const float list_bottom = M.panel.y + M.panel.h - pad_y;
    const float avail_h = std::max(100.0f, list_bottom - list_top);
    const float gap = avail_h * 0.024f;
    const float item_h = (avail_h - gap * static_cast<float>(kMenuItemCount - 1)) /
                         static_cast<float>(kMenuItemCount);

    for (int i = 0; i < kMenuItemCount; ++i) {
        M.items[i] = {
            M.panel.x + pad_x,
            list_top + static_cast<float>(i) * (item_h + gap),
            mw - pad_x * 2.0f,
            item_h
        };
    }

    M.font_title = std::clamp(header_h * 0.48f, 18.0f, 64.0f);
    M.font_item  = std::clamp(item_h * 0.42f, 15.0f, 52.0f);
    return M;
}

struct InGameSettings {
    bool loaded = false;
    int scale = 2;
    int msaa = 1;
    std::string screen = "16:9";
    bool simple_water = true;
    int volume = 100;
};
InGameSettings g_menu_cfg;

std::string settings_file_path()
{
#ifdef __ANDROID__
    if (const char *ext = SDL_GetAndroidExternalStoragePath()) {
        if (ext[0] != '\0') return std::string(ext) + "/launcher.json";
    }
    if (const char *intl = SDL_GetAndroidInternalStoragePath()) {
        if (intl[0] != '\0') return std::string(intl) + "/launcher.json";
    }
#endif
    return "./launcher.json";
}

void ensure_menu_settings_loaded()
{
    if (g_menu_cfg.loaded) return;
    g_menu_cfg.loaded = true;
    if (const char *v = std::getenv("RECOMP_D3D_SCALE")) g_menu_cfg.scale = std::clamp(std::atoi(v), 1, 2);
    if (const char *v = std::getenv("RECOMP_D3D_MSAA")) g_menu_cfg.msaa = std::atoi(v) >= 2 ? 2 : 1;
    if (const char *v = std::getenv("RECOMP_D3D_WIDESCREEN")) g_menu_cfg.screen = v;
    if (const char *v = std::getenv("RECOMP_VK_SIMPLE_WATER")) g_menu_cfg.simple_water = std::strcmp(v, "1") == 0;
    if (const char *v = std::getenv("RECOMP_AUDIO_VOLUME")) g_menu_cfg.volume = std::clamp(std::atoi(v), 0, 100);
}

void save_menu_settings()
{
    std::ofstream out(settings_file_path(), std::ios::trunc);
    if (!out) return;
    out << "{\n"
        << "  \"scale\": " << g_menu_cfg.scale << ",\n"
        << "  \"msaa\": " << g_menu_cfg.msaa << ",\n"
        << "  \"screen\": \"" << g_menu_cfg.screen << "\",\n"
        << "  \"depth\": \"auto\",\n"
        << "  \"simple_water\": " << (g_menu_cfg.simple_water ? "true" : "false") << ",\n"
        << "  \"volume\": " << g_menu_cfg.volume << ",\n"
        << "  \"pin_perf\": true,\n"
        << "  \"touch_overlay\": " << (g_touch_mode != 2 ? "true" : "false") << "\n"
        << "}\n";
}

bool physical_gamepad_connected()
{
    const bool connected = recomp_input_host_has_physical_gamepad() || SDL_HasGamepad();
#ifdef __ANDROID__
    static int last_state = -1;
    if (last_state != (connected ? 1 : 0)) {
        last_state = connected ? 1 : 0;
        __android_log_print(ANDROID_LOG_INFO, "ProjectTenshin",
                            "Physical gamepad state changed: connected=%d (touch_mode=%d)",
                            last_state, g_touch_mode);
    }
#endif
    return connected;
}

bool effective_touch_visible()
{
    if (g_touch_mode == 1) return true;
    if (g_touch_mode == 2) return false;
    // AUTO: hide 100% of touch controls whenever a physical Bluetooth/USB gamepad is connected.
    return !physical_gamepad_connected();
}

void publish_touch_to_input_host(uint32_t mask, float sx, float sy)
{
    using namespace projecttenshin::android;
    uint16_t buttons = 0u;
    if (mask & XT_UP)    buttons |= 0x0001u;
    if (mask & XT_DOWN)  buttons |= 0x0002u;
    if (mask & XT_LEFT)  buttons |= 0x0004u;
    if (mask & XT_RIGHT) buttons |= 0x0008u;
    if (mask & XT_START) buttons |= 0x0010u;
    if (mask & XT_BACK)  buttons |= 0x0020u;

    uint8_t analog[RECOMP_INPUT_ANALOG_BUTTON_COUNT]{};
    if (mask & XT_A)  analog[RECOMP_INPUT_ANALOG_A] = 0xffu;
    if (mask & XT_B)  analog[RECOMP_INPUT_ANALOG_B] = 0xffu;
    if (mask & XT_X)  analog[RECOMP_INPUT_ANALOG_X] = 0xffu;
    if (mask & XT_Y)  analog[RECOMP_INPUT_ANALOG_Y] = 0xffu;
    if (mask & XT_LB) analog[RECOMP_INPUT_ANALOG_WHITE] = 0xffu;
    if (mask & XT_RB) analog[RECOMP_INPUT_ANALOG_BLACK] = 0xffu;
    if (mask & XT_LT) analog[RECOMP_INPUT_ANALOG_LTRIG] = 0xffu;
    if (mask & XT_RT) analog[RECOMP_INPUT_ANALOG_RTRIG] = 0xffu;

    const auto clamp_axis = [](float v) -> int16_t {
        if (v < -1.0f) v = -1.0f;
        if (v > 1.0f) v = 1.0f;
        return static_cast<int16_t>(v * 32767.0f);
    };
    recomp_input_host_set_touch_state(buttons, analog, clamp_axis(sx), clamp_axis(-sy));
}

void execute_menu_action(int idx)
{
    ensure_menu_settings_loaded();
    switch (idx) {
    case 0: // Resume Game
        g_in_game_menu_open = false;
        g_menu_pressed_idx = -1;
        break;
    case 1: // Touch Controls mode
        g_touch_mode = (g_touch_mode + 1) % 3;
        save_menu_settings();
        break;
    case 2: // Resolution Scale
        g_menu_cfg.scale = (g_menu_cfg.scale == 1) ? 2 : 1;
        save_menu_settings();
        break;
    case 3: // Aspect Ratio
        g_menu_cfg.screen = (g_menu_cfg.screen == "16:9") ? "4:3" : "16:9";
        save_menu_settings();
        break;
    case 4: // Adreno Simple Water
        g_menu_cfg.simple_water = !g_menu_cfg.simple_water;
        save_menu_settings();
        break;
    case 5: // Audio Volume
        g_menu_cfg.volume = (g_menu_cfg.volume + 25) % 125;
        save_menu_settings();
        break;
    case 6: // Quit Game
        g_in_game_menu_open = false;
        g_menu_pressed_idx = -1;
        recomp_stop(0, "android-menu-quit");
        break;
    default:
        break;
    }
}

int hit_test_menu_item(const MenuLayout &M, float px, float py)
{
    for (int i = 0; i < kMenuItemCount; ++i) {
        if (M.items[i].contains(px, py)) return i;
    }
    return -1;
}

} // namespace

extern "C" void recomp_android_touch_handle_event(const SDL_Event *event, int width, int height)
{
    if (!event || width <= 0 || height <= 0) return;

    const float px = event->tfinger.x * static_cast<float>(width);
    const float py = event->tfinger.y * static_cast<float>(height);

    if (g_in_game_menu_open) {
        const MenuLayout M = compute_menu_layout(static_cast<float>(width), static_cast<float>(height));
        if (event->type == SDL_EVENT_FINGER_DOWN) {
            if (!M.panel.contains(px, py)) {
                // Tapping outside the modal closes the menu cleanly.
                g_in_game_menu_open = false;
                g_menu_pressed_idx = -1;
            } else {
                g_menu_pressed_idx = hit_test_menu_item(M, px, py);
            }
        } else if (event->type == SDL_EVENT_FINGER_MOTION) {
            if (g_menu_pressed_idx >= 0) {
                g_menu_pressed_idx = hit_test_menu_item(M, px, py);
            }
        } else if (event->type == SDL_EVENT_FINGER_UP) {
            const int hit = hit_test_menu_item(M, px, py);
            const int target = (hit >= 0) ? hit : g_menu_pressed_idx;
            g_menu_pressed_idx = -1;
            if (target >= 0 && hit == target) {
                execute_menu_action(target);
            }
        } else if (event->type == SDL_EVENT_FINGER_CANCELED) {
            g_menu_pressed_idx = -1;
        }
        g_live_touch_pad.clear();
        g_live_touch_mask = 0u;
        g_live_stick_x = 0.0f;
        g_live_stick_y = 0.0f;
        publish_touch_to_input_host(0u, 0.0f, 0.0f);
        return;
    }

    const bool vis = effective_touch_visible();
    if (!vis) {
        // When touch controls are auto-hidden (gamepad connected) or OFF,
        // tapping the top-center zone OR a 2-finger tap anywhere opens the In-Game Menu.
        if (event->type == SDL_EVENT_FINGER_DOWN) {
            const auto L = projecttenshin::android::TouchPad::compute_layout(width, height);
            const auto &m = L.pills[6];
            if (px >= m.x - m.h * 0.6f && px <= m.x + m.w + m.h * 0.6f &&
                py >= 0.0f && py <= m.y + m.h + m.h * 0.8f) {
                g_in_game_menu_open = true;
                g_menu_pressed_idx = -1;
                g_live_touch_pad.clear();
            }
        }
        if (!g_in_game_menu_open) {
            auto ev = g_live_touch_pad.handle_event(*event, width, height, false, false);
            if (ev.open_menu) {
                g_in_game_menu_open = true;
                g_menu_pressed_idx = -1;
            }
        }
        g_live_touch_mask = 0u;
        publish_touch_to_input_host(0u, 0.0f, 0.0f);
        return;
    }

    auto ev = g_live_touch_pad.handle_event(*event, width, height, true, false);
    if (ev.open_menu) {
        g_in_game_menu_open = true;
        g_menu_pressed_idx = -1;
        g_live_touch_pad.clear();
        g_live_touch_mask = 0u;
        publish_touch_to_input_host(0u, 0.0f, 0.0f);
        return;
    }
    g_live_touch_mask = g_live_touch_pad.active_mask(width, height, true);
    g_live_stick_x = g_live_touch_pad.stick_x();
    g_live_stick_y = g_live_touch_pad.stick_y();
    publish_touch_to_input_host(g_live_touch_mask, g_live_stick_x, g_live_stick_y);
}

extern "C" bool recomp_android_touch_visible(void)
{
    if (!effective_touch_visible() && g_live_touch_mask != 0u) {
        g_live_touch_pad.clear();
        g_live_touch_mask = 0u;
        publish_touch_to_input_host(0u, 0.0f, 0.0f);
    }
    // Hide 100% of touch UI (including MENU pill) when a physical gamepad is connected
    // or Touch Controls are set to OFF, unless the In-Game Menu itself is open.
    return effective_touch_visible() || g_in_game_menu_open;
}

extern "C" void recomp_android_touch_draw_imgui(float width, float height)
{
    if (width <= 0.0f || height <= 0.0f) return;
    using namespace projecttenshin::android;

    ImDrawList *dl = ImGui::GetForegroundDrawList();
    if (!dl) return;
    ImFont *font = ImGui::GetFont();
    const bool vis = effective_touch_visible();
    const TouchPad::Layout L = TouchPad::compute_layout(
        static_cast<int>(width), static_cast<int>(height));

    if (!g_in_game_menu_open) {
        if (vis) {
            // Left circular rolling D-pad / analog stick
            dl->AddCircleFilled(ImVec2(L.dpad_cx, L.dpad_cy), L.dpad_r,
                                IM_COL32(14, 14, 22, 105), 36);
            dl->AddCircle(ImVec2(L.dpad_cx, L.dpad_cy), L.dpad_r,
                          IM_COL32(232, 191, 138, 175), 36, 2.5f);
            const float nub_x = L.dpad_cx + g_live_stick_x * L.dpad_r * 0.45f;
            const float nub_y = L.dpad_cy + g_live_stick_y * L.dpad_r * 0.45f;
            const bool dpad_on = (g_live_touch_mask & (XT_UP | XT_DOWN | XT_LEFT | XT_RIGHT)) != 0u;
            dl->AddCircleFilled(ImVec2(nub_x, nub_y), L.dpad_r * 0.34f,
                                dpad_on ? IM_COL32(241, 197, 143, 210)
                                        : IM_COL32(195, 185, 175, 150), 28);

            // Right Xbox / DOA3 4-face diamond
            const float face_font_sz = std::clamp(L.face[0].r * 0.56f, 16.0f, 52.0f);
            for (const auto &b : L.face) {
                const bool on = (g_live_touch_mask & b.bit) != 0u;
                const ImU32 fill = IM_COL32(b.cr, b.cg, b.cb, on ? 210 : 78);
                const ImU32 ring = IM_COL32(b.cr, b.cg, b.cb, on ? 255 : 220);
                dl->AddCircleFilled(ImVec2(b.cx, b.cy), b.r, fill, 28);
                dl->AddCircle(ImVec2(b.cx, b.cy), b.r, ring, 28, 2.5f);
                const ImVec2 ts = font->CalcTextSizeA(face_font_sz, FLT_MAX, 0.0f, b.label);
                dl->AddText(font, face_font_sz,
                            ImVec2(b.cx - ts.x * 0.5f, b.cy - ts.y * 0.5f),
                            IM_COL32(255, 255, 255, 245), b.label);
            }

            // Top shoulders, triggers, BACK, START, MENU (exact hitboxes from L.pills)
            const float pill_font_sz = std::clamp(L.pills[4].h * 0.48f, 14.0f, 44.0f);
            for (const auto &p : L.pills) {
                const bool on = p.bit != 0u && (g_live_touch_mask & p.bit) != 0u;
                const ImU32 fill = IM_COL32(p.cr, p.cg, p.cb, on ? 205 : 68);
                const ImU32 ring = IM_COL32(p.cr, p.cg, p.cb, on ? 255 : 205);
                dl->AddRectFilled(ImVec2(p.x, p.y), ImVec2(p.x + p.w, p.y + p.h), fill, 10.0f);
                dl->AddRect(ImVec2(p.x, p.y), ImVec2(p.x + p.w, p.y + p.h), ring, 10.0f, 0, 2.0f);
                const ImVec2 ts = font->CalcTextSizeA(pill_font_sz, FLT_MAX, 0.0f, p.label);
                dl->AddText(font, pill_font_sz,
                            ImVec2(p.x + (p.w - ts.x) * 0.5f, p.y + (p.h - ts.y) * 0.5f),
                            IM_COL32(255, 255, 255, 240), p.label);
            }
        }
        return;
    }

    // Full-screen responsive touch In-Game Menu (same MenuLayout as hit_test_menu_item!)
    ensure_menu_settings_loaded();
    const MenuLayout M = compute_menu_layout(width, height);

    // Dim backdrop
    dl->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(width, height), IM_COL32(5, 6, 12, 175));

    // Modal card
    dl->AddRectFilled(ImVec2(M.panel.x, M.panel.y),
                      ImVec2(M.panel.x + M.panel.w, M.panel.y + M.panel.h),
                      IM_COL32(14, 18, 30, 242), M.radius * 1.3f);
    dl->AddRect(ImVec2(M.panel.x, M.panel.y),
                ImVec2(M.panel.x + M.panel.w, M.panel.y + M.panel.h),
                IM_COL32(0, 220, 255, 185), M.radius * 1.3f, 0, 3.0f);

    // Header
    const char *title = "PROJECT TENSHIN — DOA3++ MENU";
    const ImVec2 title_sz = font->CalcTextSizeA(M.font_title, FLT_MAX, 0.0f, title);
    dl->AddText(font, M.font_title,
                ImVec2(M.header.x + (M.header.w - title_sz.x) * 0.5f,
                       M.header.y + (M.header.h - title_sz.y) * 0.5f),
                IM_COL32(0, 245, 255, 255), title);
    dl->AddLine(ImVec2(M.header.x, M.header.y + M.header.h),
                ImVec2(M.header.x + M.header.w, M.header.y + M.header.h),
                IM_COL32(0, 220, 255, 110), 2.0f);

    const char *touch_val[3] = {
        physical_gamepad_connected() ? "AUTO (Gamepad)" : "AUTO (Touch)",
        "ALWAYS ON",
        "OFF"
    };
    char scale_val[24];
    std::snprintf(scale_val, sizeof(scale_val), "%dx (reboot)", g_menu_cfg.scale);
    char screen_val[32];
    std::snprintf(screen_val, sizeof(screen_val), "%s (reboot)", g_menu_cfg.screen.c_str());
    char water_val[32];
    std::snprintf(water_val, sizeof(water_val), "%s (reboot)", g_menu_cfg.simple_water ? "ON" : "OFF");
    char vol_val[32];
    std::snprintf(vol_val, sizeof(vol_val), "%d%% (reboot)", g_menu_cfg.volume);

    const char *labels[kMenuItemCount] = {
        "Resume Game",
        "Touch Controls",
        "Resolution Scale",
        "Aspect Ratio",
        "Simple Water (Mobile)",
        "Audio Volume",
        "Quit Game"
    };
    const char *values[kMenuItemCount] = {
        "",
        touch_val[g_touch_mode],
        scale_val,
        screen_val,
        water_val,
        vol_val,
        ""
    };

    for (int i = 0; i < kMenuItemCount; ++i) {
        const MenuRect &r = M.items[i];
        const bool pressed = (g_menu_pressed_idx == i);
        ImU32 bg = pressed ? IM_COL32(0, 175, 215, 230) : IM_COL32(28, 36, 56, 225);
        ImU32 border = pressed ? IM_COL32(0, 245, 255, 255) : IM_COL32(85, 130, 175, 170);
        if (i == 0) {
            bg = pressed ? IM_COL32(36, 195, 115, 240) : IM_COL32(22, 120, 72, 225);
            border = IM_COL32(75, 245, 155, 220);
        } else if (i == 6) {
            bg = pressed ? IM_COL32(215, 45, 75, 240) : IM_COL32(130, 28, 48, 225);
            border = IM_COL32(255, 95, 120, 220);
        }

        dl->AddRectFilled(ImVec2(r.x, r.y), ImVec2(r.x + r.w, r.y + r.h), bg, M.radius);
        dl->AddRect(ImVec2(r.x, r.y), ImVec2(r.x + r.w, r.y + r.h), border, M.radius, 0, 2.5f);

        const float pad = r.h * 0.35f;
        const ImVec2 lsz = font->CalcTextSizeA(M.font_item, FLT_MAX, 0.0f, labels[i]);
        if (values[i][0] == '\0') {
            dl->AddText(font, M.font_item,
                        ImVec2(r.x + (r.w - lsz.x) * 0.5f, r.y + (r.h - lsz.y) * 0.5f),
                        IM_COL32(255, 255, 255, 255), labels[i]);
        } else {
            dl->AddText(font, M.font_item,
                        ImVec2(r.x + pad, r.y + (r.h - lsz.y) * 0.5f),
                        IM_COL32(240, 246, 255, 255), labels[i]);
            const ImVec2 vsz = font->CalcTextSizeA(M.font_item, FLT_MAX, 0.0f, values[i]);
            dl->AddText(font, M.font_item,
                        ImVec2(r.x + r.w - pad - vsz.x, r.y + (r.h - vsz.y) * 0.5f),
                        IM_COL32(255, 210, 90, 255), values[i]);
        }
    }
}
#endif
