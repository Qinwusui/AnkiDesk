#pragma once
#include "clipboard_bitmap.hpp"
#include <wincodec.h>
#include <wrl/client.h>

namespace ad::exchange::bitmap {
using Microsoft::WRL::ComPtr;
inline void check(HRESULT hr) { require(SUCCEEDED(hr)); }
inline ComPtr<IWICImagingFactory> factory() {
    ComPtr<IWICImagingFactory> result;
    check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&result)));
    return result;
}
inline Bytes encode(Image image) {
    require(png::bounded(image.width, image.height) && image.pixels.size() == size_t(image.width)*image.height*4);
    // Fixed-capacity stream, rather than compressing a large image into an
    // unbounded buffer and only then checking the wire limit.
    Bytes out(png::maxBytes);
    auto wic = factory();
    ComPtr<IWICStream> stream;
    check(wic->CreateStream(&stream));
    check(stream->InitializeFromMemory(out.data(), UINT(out.size())));
    ComPtr<IWICBitmapEncoder> encoder;
    check(CoCreateInstance(CLSID_WICPngEncoder, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&encoder)));
    check(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache));
    ComPtr<IWICBitmapFrameEncode> frame;
    check(encoder->CreateNewFrame(&frame, nullptr));
    check(frame->Initialize(nullptr));
    check(frame->SetSize(image.width, image.height));
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    check(frame->SetPixelFormat(&format));
    require(format == GUID_WICPixelFormat32bppBGRA);
    check(frame->WritePixels(image.height, image.width*4, UINT(image.pixels.size()), image.pixels.data()));
    check(frame->Commit());
    check(encoder->Commit());
    const auto result = png::inspect(out);
    require(result.width == image.width && result.height == image.height);
    return Bytes(out.begin(), out.begin()+result.bytes);
}
inline Bytes decodeToDib(View data) {
    const auto image = png::inspect(data);
    require(image.bytes == data.size());
    auto wic = factory();
    ComPtr<IWICStream> stream;
    check(wic->CreateStream(&stream));
    check(stream->InitializeFromMemory(const_cast<BYTE *>(data.data()), UINT(data.size())));
    ComPtr<IWICBitmapDecoder> decoder;
    check(CoCreateInstance(CLSID_WICPngDecoder, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&decoder)));
    check(decoder->Initialize(stream.Get(), WICDecodeMetadataCacheOnDemand));
    UINT count, width, height;
    check(decoder->GetFrameCount(&count));
    require(count == 1);
    ComPtr<IWICBitmapFrameDecode> frame;
    check(decoder->GetFrame(0, &frame));
    check(frame->GetSize(&width, &height));
    require(width == image.width && height == image.height);
    ComPtr<IWICFormatConverter> converter;
    check(wic->CreateFormatConverter(&converter));
    check(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                               nullptr, 0.0, WICBitmapPaletteTypeCustom));
    Bytes dib = dibV5(width, height);
    check(converter->CopyPixels(nullptr, width*4, UINT(dib.size()-124), dib.data()+124));
    return dib;
}
} // namespace ad::exchange::bitmap
