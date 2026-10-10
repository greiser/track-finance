#include "ImageDecode.h"

#include <windows.h>
#include <wincodec.h>

#include <algorithm>
#include <cctype>
#include <cmath>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

namespace tf {

namespace {

template <typename T>
struct Com {
    T* p = nullptr;
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    ~Com() {
        if (p) p->Release();
    }
    T** put() { return &p; }
    T* operator->() const { return p; }
};

struct ComScope {
    bool owns = false;
    ComScope() {
        HRESULT hr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        owns = SUCCEEDED(hr);  // S_FALSE counts; RPC_E_CHANGED_MODE: the thread already has COM
    }
    ~ComScope() {
        if (owns) ::CoUninitialize();
    }
};

bool fail(std::string* why, const char* s) {
    if (why) *why = s;
    return false;
}

}  // namespace

std::optional<ImageFormat> imageFormatOf(const std::string& b) {
    auto starts = [&](const char* sig, size_t n) { return b.size() >= n && b.compare(0, n, sig, n) == 0; };
    if (starts("\x89PNG\r\n\x1a\n", 8)) return ImageFormat::Png;
    if (starts("\xFF\xD8\xFF", 3)) return ImageFormat::Jpeg;
    if (starts("GIF87a", 6) || starts("GIF89a", 6)) return ImageFormat::Gif;
    if (starts("BM", 2)) return ImageFormat::Bmp;
    if (starts("II*\0", 4) || starts("MM\0*", 4)) return ImageFormat::Tiff;
    if (starts("RIFF", 4) && b.size() >= 12 && b.compare(8, 4, "WEBP") == 0) return ImageFormat::WebP;
    return std::nullopt;
}

std::optional<ImageFormat> imageFormatOfName(const std::string& name) {
    auto dot = name.find_last_of('.');
    auto slash = name.find_last_of("/\\");
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return std::nullopt;
    std::string e = name.substr(dot + 1);
    for (auto& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (e == "png") return ImageFormat::Png;
    if (e == "jpg" || e == "jpeg" || e == "jpe") return ImageFormat::Jpeg;
    if (e == "gif") return ImageFormat::Gif;
    if (e == "bmp") return ImageFormat::Bmp;
    if (e == "tif" || e == "tiff") return ImageFormat::Tiff;
    if (e == "webp") return ImageFormat::WebP;
    return std::nullopt;
}

std::optional<DecodedImage> decodePreviewImage(const std::string& bytes, ImageFormat declared, const ImageLimits& lim, std::string* why) {
    DecodedImage out;
    auto bad = [&](const char* s) -> std::optional<DecodedImage> {
        fail(why, s);
        return std::nullopt;
    };
    if (bytes.empty() || bytes.size() > lim.maxBytes || bytes.size() > 0xFFFFFFFFu) return bad("size");
    auto actual = imageFormatOf(bytes);
    if (!actual) return bad("not an image format that is previewed");
    if (*actual != declared) return bad("the contents are not the type the name declares");
    // the one built-in codec for that format, created directly (no probing of installed codecs)
    const CLSID* clsid = nullptr;
    const GUID* container = nullptr;
    switch (*actual) {
        case ImageFormat::Png: clsid = &CLSID_WICPngDecoder; container = &GUID_ContainerFormatPng; break;
        case ImageFormat::Jpeg: clsid = &CLSID_WICJpegDecoder; container = &GUID_ContainerFormatJpeg; break;
        case ImageFormat::Gif: clsid = &CLSID_WICGifDecoder; container = &GUID_ContainerFormatGif; break;
        case ImageFormat::Bmp: clsid = &CLSID_WICBmpDecoder; container = &GUID_ContainerFormatBmp; break;
        case ImageFormat::Tiff: clsid = &CLSID_WICTiffDecoder; container = &GUID_ContainerFormatTiff; break;
        case ImageFormat::WebP: clsid = &CLSID_WICWebpDecoder; container = &GUID_ContainerFormatWebp; break;
    }
    ComScope com;
    Com<IWICImagingFactory> factory;
    if (FAILED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.put())))) return bad("WIC");
    Com<IWICStream> stream;
    if (FAILED(factory->CreateStream(stream.put())) ||
        FAILED(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(const_cast<char*>(bytes.data())), static_cast<DWORD>(bytes.size()))))
        return bad("stream");
    Com<IWICBitmapDecoder> dec;
    if (FAILED(::CoCreateInstance(*clsid, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(dec.put())))) return bad("no decoder for this format");
    if (FAILED(dec->Initialize(stream.p, WICDecodeMetadataCacheOnDemand))) return bad("does not decode");
    GUID got{};
    if (FAILED(dec->GetContainerFormat(&got)) || got != *container) return bad("decoder mismatch");
    UINT frames = 0;
    if (FAILED(dec->GetFrameCount(&frames)) || frames == 0) return bad("no image");
    if (frames > lim.maxFrames) return bad("too many frames");
    Com<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, frame.put()))) return bad("frame");
    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) return bad("size");
    // the decoder's own idea of the size, checked before any pixel is decoded
    if (w > lim.maxSide || h > lim.maxSide || static_cast<int64_t>(w) * h > lim.maxPixels) return bad("too large");
    out.srcWidth = w;
    out.srcHeight = h;
    out.frames = frames;
    double s = std::min(1.0, static_cast<double>(lim.maxOutSide) / std::max(w, h));
    UINT ow = std::max<UINT>(1, static_cast<UINT>(std::lround(w * s)));
    UINT oh = std::max<UINT>(1, static_cast<UINT>(std::lround(h * s)));
    IWICBitmapSource* src = frame.p;
    Com<IWICBitmapScaler> scaler;
    if (ow != w || oh != h) {
        if (FAILED(factory->CreateBitmapScaler(scaler.put())) || FAILED(scaler->Initialize(frame.p, ow, oh, WICBitmapInterpolationModeFant)))
            return bad("scale");
        src = scaler.p;
    }
    Com<IWICFormatConverter> conv;
    if (FAILED(factory->CreateFormatConverter(conv.put())) ||
        FAILED(conv->Initialize(src, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
        return bad("convert");
    out.width = static_cast<int>(ow);
    out.height = static_cast<int>(oh);
    out.rgba.resize(static_cast<size_t>(ow) * oh * 4);
    if (FAILED(conv->CopyPixels(nullptr, ow * 4, static_cast<UINT>(out.rgba.size()), out.rgba.data()))) return bad("decode");
    return out;
}

}  // namespace tf
