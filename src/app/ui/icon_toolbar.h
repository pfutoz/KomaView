#pragma once

#include "app/app_controller.h"

#include <windows.h>

namespace koma {

struct ToolbarLayoutMargins {
    float left = 0.0f;
    float right = 0.0f;
    float top = 0.0f;
    float bottom = 0.0f;
};

class IconToolbar {
public:
    // Draws the sleek vector-icon shortcut bar at the user-configured edge
    // (Top / Bottom / Left / Right / Hidden). Returns reserved margins if docked/visible.
    ToolbarLayoutMargins Draw(AppController& app, HWND hwnd, bool is_fullscreen,
                              float menu_top_h, float sidebar_left_w, bool filmstrip_visible,
                              bool& out_toggle_fullscreen);

private:
    float hover_hold_timer_ = 0.0f;
};

} // namespace koma
