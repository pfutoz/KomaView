#include "app/upscaler/tile_processor.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace koma {

std::vector<TileRect> TileProcessor::ComputeTiles(uint32_t img_w, uint32_t img_h,
                                                  uint32_t tile_size, uint32_t tile_pad) {
    std::vector<TileRect> tiles;
    if (img_w == 0 || img_h == 0) return tiles;
    tile_size = (std::max)(32u, tile_size);

    for (uint32_t y = 0; y < img_h; y += tile_size) {
        uint32_t h = (std::min)(tile_size, img_h - y);
        for (uint32_t x = 0; x < img_w; x += tile_size) {
            uint32_t w = (std::min)(tile_size, img_w - x);

            uint32_t px0 = (x > tile_pad) ? (x - tile_pad) : 0;
            uint32_t py0 = (y > tile_pad) ? (y - tile_pad) : 0;
            uint32_t px1 = (std::min)(img_w, x + w + tile_pad);
            uint32_t py1 = (std::min)(img_h, y + h + tile_pad);

            TileRect tr;
            tr.src_x = x;
            tr.src_y = y;
            tr.src_w = w;
            tr.src_h = h;
            tr.pad_x = px0;
            tr.pad_y = py0;
            tr.pad_w = px1 - px0;
            tr.pad_h = py1 - py0;
            tr.valid_offset_x = x - px0;
            tr.valid_offset_y = y - py0;
            tiles.push_back(tr);
        }
    }
    return tiles;
}

void TileProcessor::ExtractTileToNCHW(const uint8_t* src_rgba, uint32_t img_w, uint32_t img_h,
                                      const TileRect& tile, std::vector<float>& out_nchw) {
    const size_t plane = static_cast<size_t>(tile.pad_w) * tile.pad_h;
    out_nchw.resize(plane * 3);
    float* r_plane = out_nchw.data();
    float* g_plane = out_nchw.data() + plane;
    float* b_plane = out_nchw.data() + plane * 2;

    constexpr float kInv255 = 1.0f / 255.0f;
    for (uint32_t ty = 0; ty < tile.pad_h; ++ty) {
        uint32_t sy = (std::min)(img_h - 1, tile.pad_y + ty);
        const uint8_t* row = src_rgba + static_cast<size_t>(sy) * img_w * 4;
        size_t dst_row = static_cast<size_t>(ty) * tile.pad_w;
        for (uint32_t tx = 0; tx < tile.pad_w; ++tx) {
            uint32_t sx = (std::min)(img_w - 1, tile.pad_x + tx);
            const uint8_t* px = row + static_cast<size_t>(sx) * 4;
            size_t idx = dst_row + tx;
            r_plane[idx] = static_cast<float>(px[0]) * kInv255;
            g_plane[idx] = static_cast<float>(px[1]) * kInv255;
            b_plane[idx] = static_cast<float>(px[2]) * kInv255;
        }
    }
}

void TileProcessor::WriteTileFromNCHW(const float* tile_nchw, uint32_t scale, const TileRect& tile,
                                      uint8_t* dst_rgba, uint32_t dst_w, uint32_t dst_h) {
    const uint32_t out_pad_w = tile.pad_w * scale;
    const uint32_t out_pad_h = tile.pad_h * scale;
    const size_t plane = static_cast<size_t>(out_pad_w) * out_pad_h;

    const float* r_plane = tile_nchw;
    const float* g_plane = tile_nchw + plane;
    const float* b_plane = tile_nchw + plane * 2;

    const uint32_t off_x = tile.valid_offset_x * scale;
    const uint32_t off_y = tile.valid_offset_y * scale;
    const uint32_t valid_w = tile.src_w * scale;
    const uint32_t valid_h = tile.src_h * scale;
    const uint32_t dst_x0 = tile.src_x * scale;
    const uint32_t dst_y0 = tile.src_y * scale;

    auto to_u8 = [](float v) -> uint8_t {
        float c = std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f;
        return static_cast<uint8_t>(std::clamp(static_cast<int>(c), 0, 255));
    };

    for (uint32_t y = 0; y < valid_h; ++y) {
        uint32_t dy = dst_y0 + y;
        if (dy >= dst_h) break;
        uint8_t* dst_row = dst_rgba + static_cast<size_t>(dy) * dst_w * 4;
        size_t src_row = static_cast<size_t>(off_y + y) * out_pad_w + off_x;
        for (uint32_t x = 0; x < valid_w; ++x) {
            uint32_t dx = dst_x0 + x;
            if (dx >= dst_w) break;
            size_t si = src_row + x;
            uint8_t* px = dst_row + static_cast<size_t>(dx) * 4;
            px[0] = to_u8(r_plane[si]);
            px[1] = to_u8(g_plane[si]);
            px[2] = to_u8(b_plane[si]);
            px[3] = 255;
        }
    }
}

uint16_t TileProcessor::FloatToHalf(float f) {
    uint32_t x = 0;
    std::memcpy(&x, &f, sizeof(x));
    uint32_t sign = (x >> 16) & 0x8000u;
    int32_t exp = static_cast<int32_t>((x >> 23) & 0xFFu) - 127 + 15;
    uint32_t mant = x & 0x007FFFFFu;
    if (exp <= 0) {
        if (exp < -10) return static_cast<uint16_t>(sign);
        mant |= 0x00800000u;
        uint32_t shift = static_cast<uint32_t>(14 - exp);
        return static_cast<uint16_t>(sign | (mant >> shift));
    }
    if (exp >= 31) {
        return static_cast<uint16_t>(sign | 0x7C00u);
    }
    return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exp) << 10) | (mant >> 13));
}

float TileProcessor::HalfToFloat(uint16_t h) {
    uint32_t sign = (static_cast<uint32_t>(h & 0x8000u)) << 16;
    uint32_t exp = (h >> 10) & 0x1Fu;
    uint32_t mant = h & 0x03FFu;
    uint32_t f_bits = 0;
    if (exp == 0) {
        if (mant == 0) {
            f_bits = sign;
        } else {
            exp = 127 - 14;
            while ((mant & 0x0400u) == 0) {
                mant <<= 1;
                --exp;
            }
            mant &= 0x03FFu;
            f_bits = sign | (exp << 23) | (mant << 13);
        }
    } else if (exp == 31) {
        f_bits = sign | 0x7F800000u | (mant << 13);
    } else {
        f_bits = sign | ((exp + (127 - 15)) << 23) | (mant << 13);
    }
    float out = 0.0f;
    std::memcpy(&out, &f_bits, sizeof(out));
    return out;
}

} // namespace koma
