#pragma once

#include <string>

namespace koma {

// Non-blocking cinematic DX12/ImGui startup splash overlay.
// Plays a smooth 1.25s manga-panel ("Koma") + AI scanline reveal animation without delaying load.
class SplashOverlay {
public:
    void Start(const std::string& gpu_name, bool enabled);
    void Skip();
    bool IsActive() const { return active_; }

    // Draws fullscreen overlay on ImGui foreground draw list.
    void Draw(float delta_sec);

private:
    bool active_ = false;
    float elapsed_ = 0.0f;
    static constexpr float kDuration = 1.30f;
    std::string gpu_label_;
};

} // namespace koma
