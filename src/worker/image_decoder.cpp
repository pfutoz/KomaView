#include "worker/image_decoder.h"

#include <algorithm>
#include <cmath>
#include <wincodec.h>
#include <wrl/client.h>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

using Microsoft::WRL::ComPtr;

namespace koma {

namespace {
constexpr uint32_t kMaxImageDim = 16384; // Safety cap against decompression bombs
}

ImageDecoder::ImageDecoder() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
}

ImageDecoder::~ImageDecoder() {
    CoUninitialize();
}

DecodedImage ImageDecoder::Decode(const uint8_t* data, size_t size, uint32_t max_dim) {
    DecodedImage img;
    if (!data || size == 0) {
        img.error = "Empty image data";
        return img;
    }

    if (DecodeWithWic(data, size, max_dim, img) && img.Valid()) {
        return img;
    }

    img = DecodedImage{};
    if (DecodeWithStb(data, size, max_dim, img) && img.Valid()) {
        return img;
    }

    if (img.error.empty()) {
        img.error = "Failed to decode image with WIC and stb_image";
    }
    return img;
}

bool ImageDecoder::DecodeWithWic(const uint8_t* data, size_t size, uint32_t max_dim, DecodedImage& out) {
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) {
        return false;
    }

    ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(&stream))) return false;
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(data), static_cast<DWORD>(size)))) return false;

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder))) {
        return false;
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) return false;

    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0 || w > kMaxImageDim || h > kMaxImageDim) {
        out.error = "Image dimensions out of safe bounds";
        return false;
    }

    ComPtr<IWICBitmapSource> source = frame;

    if (max_dim > 0 && (w > max_dim || h > max_dim)) {
        double scale = static_cast<double>(max_dim) / static_cast<double>((std::max)(w, h));
        UINT dst_w = (std::max)(1u, static_cast<UINT>(std::round(w * scale)));
        UINT dst_h = (std::max)(1u, static_cast<UINT>(std::round(h * scale)));

        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(factory->CreateBitmapScaler(&scaler)) &&
            SUCCEEDED(scaler->Initialize(source.Get(), dst_w, dst_h, WICBitmapInterpolationModeFant))) {
            source = scaler;
            w = dst_w;
            h = dst_h;
        }
    }

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter))) return false;
    if (FAILED(converter->Initialize(source.Get(), GUID_WICPixelFormat32bppRGBA,
                                     WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }

    out.width = w;
    out.height = h;
    out.rgba.resize(static_cast<size_t>(w) * h * 4);
    UINT stride = w * 4;
    if (FAILED(converter->CopyPixels(nullptr, stride, static_cast<UINT>(out.rgba.size()), out.rgba.data()))) {
        out.rgba.clear();
        return false;
    }
    return true;
}

bool ImageDecoder::DecodeWithStb(const uint8_t* data, size_t size, uint32_t max_dim, DecodedImage& out) {
    int w = 0, h = 0, comp = 0;
    stbi_uc* pixels = stbi_load_from_memory(data, static_cast<int>(size), &w, &h, &comp, 4);
    if (!pixels || w <= 0 || h <= 0 || static_cast<uint32_t>(w) > kMaxImageDim || static_cast<uint32_t>(h) > kMaxImageDim) {
        if (pixels) stbi_image_free(pixels);
        return false;
    }

    if (max_dim > 0 && (static_cast<uint32_t>(w) > max_dim || static_cast<uint32_t>(h) > max_dim)) {
        // Simple box/bilinear downsample for fallback thumbnail
        double scale = static_cast<double>(max_dim) / static_cast<double>((std::max)(w, h));
        uint32_t dst_w = (std::max)(1u, static_cast<uint32_t>(std::round(w * scale)));
        uint32_t dst_h = (std::max)(1u, static_cast<uint32_t>(std::round(h * scale)));
        out.width = dst_w;
        out.height = dst_h;
        out.rgba.resize(static_cast<size_t>(dst_w) * dst_h * 4);
        for (uint32_t y = 0; y < dst_h; ++y) {
            uint32_t sy = (std::min)(static_cast<uint32_t>(h - 1), static_cast<uint32_t>(y / scale));
            for (uint32_t x = 0; x < dst_w; ++x) {
                uint32_t sx = (std::min)(static_cast<uint32_t>(w - 1), static_cast<uint32_t>(x / scale));
                const uint8_t* src = pixels + (static_cast<size_t>(sy) * w + sx) * 4;
                uint8_t* dst = out.rgba.data() + (static_cast<size_t>(y) * dst_w + x) * 4;
                dst[0] = src[0]; dst[1] = src[1]; dst[2] = src[2]; dst[3] = src[3];
            }
        }
    } else {
        out.width = static_cast<uint32_t>(w);
        out.height = static_cast<uint32_t>(h);
        out.rgba.assign(pixels, pixels + static_cast<size_t>(w) * h * 4);
    }

    stbi_image_free(pixels);
    return true;
}

} // namespace koma
