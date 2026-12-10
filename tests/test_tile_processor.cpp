#include <gtest/gtest.h>
#include "app/upscaler/tile_processor.h"

#include <cmath>
#include <vector>

TEST(TileProcessorTest, ExactIdentityRoundtripOddDimensions) {
    // Odd non-multiple dimensions to stress boundary clamping and overlap cropping
    constexpr uint32_t W = 531;
    constexpr uint32_t H = 377;
    std::vector<uint8_t> src(W * H * 4);
    for (uint32_t y = 0; y < H; ++y) {
        for (uint32_t x = 0; x < W; ++x) {
            size_t i = (static_cast<size_t>(y) * W + x) * 4;
            src[i + 0] = static_cast<uint8_t>((x * 7 + y * 3) & 0xFF);
            src[i + 1] = static_cast<uint8_t>((x * 11 + y * 5) & 0xFF);
            src[i + 2] = static_cast<uint8_t>((x * 13 + y * 17) & 0xFF);
            src[i + 3] = 255;
        }
    }

    auto tiles = koma::TileProcessor::ComputeTiles(W, H, 128, 16);
    ASSERT_GT(tiles.size(), 1u);

    std::vector<uint8_t> dst(W * H * 4, 0);
    std::vector<float> nchw;
    for (const auto& t : tiles) {
        koma::TileProcessor::ExtractTileToNCHW(src.data(), W, H, t, nchw);
        koma::TileProcessor::WriteTileFromNCHW(nchw.data(), 1, t, dst.data(), W, H);
    }

    EXPECT_EQ(src, dst);
}

TEST(TileProcessorTest, Scale2xCoversFullOutputWithoutSeams) {
    constexpr uint32_t W = 135;
    constexpr uint32_t H = 99;
    constexpr uint32_t SCALE = 2;
    std::vector<uint8_t> src(W * H * 4, 180);

    auto tiles = koma::TileProcessor::ComputeTiles(W, H, 64, 8);
    std::vector<uint8_t> dst((W * SCALE) * (H * SCALE) * 4, 0);

    for (const auto& t : tiles) {
        std::vector<float> in_nchw;
        koma::TileProcessor::ExtractTileToNCHW(src.data(), W, H, t, in_nchw);
        // Nearest-neighbor 2x mock model output
        uint32_t ow = t.pad_w * SCALE;
        uint32_t oh = t.pad_h * SCALE;
        std::vector<float> out_nchw(static_cast<size_t>(ow) * oh * 3, 180.0f / 255.0f);
        koma::TileProcessor::WriteTileFromNCHW(out_nchw.data(), SCALE, t, dst.data(), W * SCALE, H * SCALE);
    }

    for (size_t i = 0; i < dst.size(); i += 4) {
        ASSERT_EQ(dst[i + 0], 180);
        ASSERT_EQ(dst[i + 1], 180);
        ASSERT_EQ(dst[i + 2], 180);
        ASSERT_EQ(dst[i + 3], 255);
    }
}

TEST(TileProcessorTest, Float16Roundtrip) {
    for (float v : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}) {
        uint16_t h = koma::TileProcessor::FloatToHalf(v);
        float back = koma::TileProcessor::HalfToFloat(h);
        EXPECT_NEAR(v, back, 1e-3f);
    }
}
