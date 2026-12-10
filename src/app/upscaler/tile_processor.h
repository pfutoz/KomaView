#pragma once

#include <cstdint>
#include <vector>

namespace koma {

struct TileRect {
    // Non-overlapping logical region in source image
    uint32_t src_x = 0;
    uint32_t src_y = 0;
    uint32_t src_w = 0;
    uint32_t src_h = 0;

    // Padded region fed into the neural network (clamped to source image bounds)
    uint32_t pad_x = 0;
    uint32_t pad_y = 0;
    uint32_t pad_w = 0;
    uint32_t pad_h = 0;

    // Offset inside the padded output tile where the valid region starts (in source-pixel units; multiply by scale)
    uint32_t valid_offset_x = 0;
    uint32_t valid_offset_y = 0;
};

class TileProcessor {
public:
    static std::vector<TileRect> ComputeTiles(uint32_t img_w, uint32_t img_h,
                                              uint32_t tile_size, uint32_t tile_pad);

    // Extracts padded tile from RGBA8 image into RGB NCHW float32 [0..1] tensor.
    static void ExtractTileToNCHW(const uint8_t* src_rgba, uint32_t img_w, uint32_t img_h,
                                  const TileRect& tile, std::vector<float>& out_nchw);

    // Writes the valid (unpadded) region of an upscaled RGB NCHW float32 [0..1] tile into dst RGBA8.
    static void WriteTileFromNCHW(const float* tile_nchw, uint32_t scale, const TileRect& tile,
                                  uint8_t* dst_rgba, uint32_t dst_w, uint32_t dst_h);

    // IEEE 754 float32 <-> float16 helpers for FP16 ONNX models
    static uint16_t FloatToHalf(float f);
    static float HalfToFloat(uint16_t h);
};

} // namespace koma
