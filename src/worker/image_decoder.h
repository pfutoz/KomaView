#pragma once

#include "common/vfs_types.h"

#include <cstdint>
#include <vector>

namespace koma {

// Fast image decoder using Windows Imaging Component (WIC) with stb_image fallback.
// Supports optional downscaling (max_dim > 0) for fast thumbnail generation.
class ImageDecoder {
public:
    ImageDecoder();
    ~ImageDecoder();

    // Decode compressed image bytes into RGBA8.
    // If max_dim > 0, preserves aspect ratio and scales down so max(w, h) <= max_dim.
    DecodedImage Decode(const uint8_t* data, size_t size, uint32_t max_dim = 0);

private:
    bool DecodeWithWic(const uint8_t* data, size_t size, uint32_t max_dim, DecodedImage& out);
    bool DecodeWithStb(const uint8_t* data, size_t size, uint32_t max_dim, DecodedImage& out);
};

} // namespace koma
