// SPDX-License-Identifier: GPL-3.0-or-later
// ProjectTenshin — Android toggleable Xbox / DOA3 touch controller overlay.
#pragma once

#include <SDL3/SDL.h>
#include <cstdint>
#include <vector>

namespace projecttenshin::android {

enum XboxTouchBit : uint32_t {
    XT_UP       = 1u << 0,
    XT_DOWN     = 1u << 1,
    XT_LEFT     = 1u << 2,
    XT_RIGHT    = 1u << 3,
    XT_START    = 1u << 4,
    XT_BACK     = 1u << 5,
    XT_A        = 1u << 6,  // Throw (F+P)
    XT_B        = 1u << 7,  // Kick (K)
    XT_X        = 1u << 8,  // Free / Hold (F)
    XT_Y        = 1u << 9,  // Punch (P)
    XT_LB       = 1u << 10, // Throw / Guard macro
    XT_RB       = 1u << 11, // Tag / P+K macro
    XT_LT       = 1u << 12, // Left trigger macro
    XT_RT       = 1u << 13, // Right trigger macro
};

struct TouchPadEvents {
    bool open_menu = false;
};

class TouchPad {
public:
    TouchPad() = default;
    ~TouchPad();

    TouchPad(const TouchPad &) = delete;
    TouchPad &operator=(const TouchPad &) = delete;

    void clear();
    TouchPadEvents handle_event(const SDL_Event &e, int ow, int oh, bool visible, bool menu_open);
    uint32_t active_mask(int ow, int oh, bool visible) const;
    float stick_x() const { return stick_dx_; }
    float stick_y() const { return stick_dy_; }

    void render(SDL_Renderer *ren, int ow, int oh, uint32_t active_bits, bool visible);
    void release_texture();

    struct CircleBtn {
        uint32_t bit;
        const char *label;
        float cx, cy, r;
        uint8_t cr, cg, cb;
    };

    struct RectBtn {
        uint32_t bit;
        const char *label;
        float x, y, w, h;
        uint8_t cr, cg, cb;
    };

    struct Layout {
        float ow = 1.0f, oh = 1.0f;
        float dpad_cx = 0.0f, dpad_cy = 0.0f, dpad_r = 0.0f;
        CircleBtn face[4]{};   // A, B, X, Y
        RectBtn pills[7]{};    // LT, LB, RT, RB, BACK, START, MENU
    };

    static Layout compute_layout(int ow, int oh);

private:
    struct Finger {
        int64_t id = 0;
        float x = 0.0f;
        float y = 0.0f;
        bool is_dpad = false;
    };

    std::vector<Finger> fingers_;
    mutable float stick_dx_ = 0.0f;
    mutable float stick_dy_ = 0.0f;

    SDL_Texture *cache_tex_ = nullptr;
    int cache_w_ = 0;
    int cache_h_ = 0;
    uint32_t cache_bits_ = 0xffffffffu;
    int cache_stick_qx_ = 999;
    int cache_stick_qy_ = 999;
};

} // namespace projecttenshin::android
