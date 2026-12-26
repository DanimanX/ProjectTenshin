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
