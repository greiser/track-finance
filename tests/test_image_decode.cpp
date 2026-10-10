// Image previews decode untrusted bytes (attachments from a shared book, linked files): crafted
// files whose headers disagree with themselves must be refused or stay bounded.
#include <catch2/catch_test_macros.hpp>

#include <windows.h>
#include <psapi.h>
#include <wincodec.h>

#include <filesystem>
#include <string>

#include "Attachments.h"
#include "ImageDecode.h"

#pragma comment(lib, "psapi.lib")

using namespace tf;

namespace {

uint32_t crc32(const std::string& s) {
    uint32_t c = 0xFFFFFFFFu;
    for (unsigned char ch : s) {
        c ^= ch;
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}
std::string be32(uint32_t v) { return {char(v >> 24), char(v >> 16), char(v >> 8), char(v)}; }
std::string le16(uint32_t v) { return {char(v), char(v >> 8)}; }
std::string pngChunk(const std::string& type, const std::string& data) { return be32(uint32_t(data.size())) + type + data + be32(crc32(type + data)); }

// A real image of the given size and format, written by WIC's own encoder (frames > 1: TIFF / GIF).
std::string encode(const GUID& container, UINT w, UINT h, int frames = 1) {
    ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IWICImagingFactory* f = nullptr;
    REQUIRE(SUCCEEDED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))));
    IStream* mem = nullptr;
    REQUIRE(SUCCEEDED(::CreateStreamOnHGlobal(nullptr, TRUE, &mem)));
    IWICBitmapEncoder* enc = nullptr;
    REQUIRE(SUCCEEDED(f->CreateEncoder(container, nullptr, &enc)));
    REQUIRE(SUCCEEDED(enc->Initialize(mem, WICBitmapEncoderNoCache)));
    std::vector<BYTE> px(size_t(w) * h * 3);
    for (size_t i = 0; i < px.size(); ++i) px[i] = BYTE(i * 7);
    for (int i = 0; i < frames; ++i) {
        IWICBitmapFrameEncode* fr = nullptr;
        REQUIRE(SUCCEEDED(enc->CreateNewFrame(&fr, nullptr)));
        REQUIRE(SUCCEEDED(fr->Initialize(nullptr)));
        REQUIRE(SUCCEEDED(fr->SetSize(w, h)));
        WICPixelFormatGUID pf = GUID_WICPixelFormat24bppBGR;
        REQUIRE(SUCCEEDED(fr->SetPixelFormat(&pf)));
        IWICBitmap* bmp = nullptr;
        REQUIRE(SUCCEEDED(f->CreateBitmapFromMemory(w, h, GUID_WICPixelFormat24bppBGR, w * 3, UINT(px.size()), px.data(), &bmp)));
        REQUIRE(SUCCEEDED(fr->WriteSource(bmp, nullptr)));
        REQUIRE(SUCCEEDED(fr->Commit()));
        bmp->Release();
        fr->Release();
    }
    REQUIRE(SUCCEEDED(enc->Commit()));
    STATSTG st{};
    mem->Stat(&st, STATFLAG_NONAME);
    LARGE_INTEGER zero{};
    mem->Seek(zero, STREAM_SEEK_SET, nullptr);
    std::string out(size_t(st.cbSize.QuadPart), '\0');
    ULONG got = 0;
    mem->Read(out.data(), ULONG(out.size()), &got);
    enc->Release();
    mem->Release();
    f->Release();
    return out;
}

size_t peakCommit() {
    PROCESS_MEMORY_COUNTERS pmc{};
    pmc.cb = sizeof pmc;
    ::GetProcessMemoryInfo(::GetCurrentProcess(), &pmc, sizeof pmc);
    return pmc.PeakPagefileUsage;
}

// Refused, or decoded within the preview bounds; never more than a small allocation.
void refusedOrBounded(const std::string& bytes, ImageFormat declared, bool mustRefuse = false) {
    size_t before = peakCommit();
    std::string why;
    auto d = decodePreviewImage(bytes, declared, {}, &why);
    INFO(why);
    if (mustRefuse) CHECK_FALSE(d.has_value());
    if (d) {
        CHECK(d->width <= 4096);
        CHECK(d->height <= 4096);
        CHECK(d->srcWidth * d->srcHeight <= 64'000'000);
        CHECK(d->rgba.size() == size_t(d->width) * d->height * 4);
    }
    CHECK(peakCommit() - before < 256u * 1024 * 1024);
}

std::string withPngSize(std::string png, uint32_t w, uint32_t h) {
    // IHDR is the first chunk: data at 16, CRC over type + data at 29
    png.replace(16, 8, be32(w) + be32(h));
    png.replace(29, 4, be32(crc32(png.substr(12, 17))));
    return png;
}

size_t sofOffset(const std::string& j) {
    for (size_t i = 2; i + 3 < j.size();) {
        if (uint8_t(j[i]) != 0xFF) return 0;
        uint8_t m = uint8_t(j[i + 1]);
        if (m >= 0xC0 && m <= 0xC2) return i;
        i += 2 + ((uint8_t(j[i + 2]) << 8) | uint8_t(j[i + 3]));
    }
    return 0;
}

}  // namespace

TEST_CASE("Image decode: real images decode, large ones are scaled while decoding") {
    auto png = encode(GUID_ContainerFormatPng, 64, 48);
    auto d = decodePreviewImage(png, ImageFormat::Png);
    REQUIRE(d);
    CHECK(d->width == 64);
    CHECK(d->height == 48);
    CHECK(d->frames == 1);
    auto wide = encode(GUID_ContainerFormatPng, 6000, 30);
    d = decodePreviewImage(wide, ImageFormat::Png);
    REQUIRE(d);
    CHECK(d->srcWidth == 6000);
    CHECK(d->width == 4096);
    CHECK(d->height == 20);
    for (auto [g, f] : {std::pair{GUID_ContainerFormatJpeg, ImageFormat::Jpeg}, {GUID_ContainerFormatGif, ImageFormat::Gif},
                        {GUID_ContainerFormatBmp, ImageFormat::Bmp}, {GUID_ContainerFormatTiff, ImageFormat::Tiff}}) {
        auto b = encode(g, 40, 30);
        auto x = decodePreviewImage(b, f);
        REQUIRE(x);
        CHECK(x->width == 40);
        CHECK(x->height == 30);
    }
}

TEST_CASE("Image decode: the contents must be the type the name declares") {
    auto jpg = encode(GUID_ContainerFormatJpeg, 20, 20);
    std::string why;
    CHECK_FALSE(decodePreviewImage(jpg, ImageFormat::Png, {}, &why));
    CHECK(why.find("declares") != std::string::npos);
    CHECK(decodePreviewImage(jpg, ImageFormat::Jpeg));
    // formats wx would also try (TGA, PCX, PNM, ICO) are never decoded
    CHECK_FALSE(imageFormatOf("P6\n20000 20000\n255\n"));
    CHECK_FALSE(imageFormatOf(std::string("\0\0\x02\0\0\0\0\0", 8)));
    CHECK_FALSE(imageFormatOf(std::string("\0\0\x01\0\x01\0", 6)));
    CHECK(imageFormatOfName("C:\\x\\Receipt.JPG") == ImageFormat::Jpeg);
    CHECK_FALSE(imageFormatOfName("receipt.pcx"));
    CHECK_FALSE(imageFormatOfName("dir.png\\file"));
}

TEST_CASE("Image decode: a PNG claiming a huge size is refused by the decoder's own size") {
    auto png = encode(GUID_ContainerFormatPng, 16, 16);
    refusedOrBounded(withPngSize(png, 30000, 30000), ImageFormat::Png, true);
    refusedOrBounded(withPngSize(png, 40000, 1), ImageFormat::Png, true);
}

TEST_CASE("Image decode: a PNG with a second IHDR or APNG frames stays bounded") {
    auto png = encode(GUID_ContainerFormatPng, 16, 16);
    // a second IHDR right after the first, claiming 30000 x 30000
    std::string ihdr2 = pngChunk("IHDR", be32(30000) + be32(30000) + std::string("\x08\x02\0\0\0", 5));
    std::string two = png.substr(0, 33) + ihdr2 + png.substr(33);
    refusedOrBounded(two, ImageFormat::Png);
    // APNG: an animation control chunk and a frame control chunk for a 30000 x 30000 frame
    std::string actl = pngChunk("acTL", be32(2) + be32(0));
    std::string fctl = pngChunk("fcTL", be32(0) + be32(30000) + be32(30000) + be32(0) + be32(0) + std::string("\0\x01\0\x01\0\0", 6));
    std::string apng = png.substr(0, 33) + actl + fctl + png.substr(33);
    refusedOrBounded(apng, ImageFormat::Png);
}

TEST_CASE("Image decode: JPEG frame headers that disagree stay bounded") {
    auto jpg = encode(GUID_ContainerFormatJpeg, 32, 32);
    size_t sof = sofOffset(jpg);
    REQUIRE(sof > 0);
    // the real frame header claims 30000 x 30000, after a 60 KB APP segment holding a fake small one
    std::string huge = jpg;
    huge.replace(sof + 5, 4, std::string("\x75\x30\x75\x30", 4));
    std::string fakeSof = std::string("\xFF\xC0\x00\x11\x08\x00\x10\x00\x10\x03", 10);
    std::string app = std::string("\xFF\xE1\xEA\x62", 4) + fakeSof + std::string(60000 - fakeSof.size(), 'A');
    std::string afterApp = huge.substr(0, 2) + app + huge.substr(2);
    refusedOrBounded(afterApp, ImageFormat::Jpeg, true);
    // two frame headers: the second claims 30000 x 30000
    std::string sof2 = jpg.substr(sof, 19);
    sof2.replace(5, 4, std::string("\x75\x30\x75\x30", 4));
    std::string twoSof = jpg.substr(0, sof + 19) + sof2 + jpg.substr(sof + 19);
    refusedOrBounded(twoSof, ImageFormat::Jpeg);
}

TEST_CASE("Image decode: a GIF frame larger than its logical screen stays bounded") {
    // screen 10 x 10, frame 0 of 30000 x 30000 with a tiny LZW stream
    std::string g = "GIF89a" + le16(10) + le16(10) + std::string("\x80\0\0", 3) + std::string(6, '\0');
    g += "\x2C" + le16(0) + le16(0) + le16(30000) + le16(30000) + std::string("\0", 1);
    g += std::string("\x02\x02\x44\x01\x00", 5) + ";";
    refusedOrBounded(g, ImageFormat::Gif, true);
    // many frames: only frame 0 is decoded, and the frame count is capped
    auto real = encode(GUID_ContainerFormatGif, 8, 8);
    size_t trailer = real.rfind(';');
    REQUIRE(trailer != std::string::npos);
    size_t desc = real.find('\x2C', 13);
    REQUIRE(desc != std::string::npos);
    std::string frame = real.substr(desc, trailer - desc);
    std::string many = real.substr(0, trailer);
    for (int i = 0; i < 5000; ++i) many += frame;
    many += ";";
    refusedOrBounded(many, ImageFormat::Gif, true);
}

TEST_CASE("Image decode: a multi-image TIFF decodes only its first image") {
    auto tif = encode(GUID_ContainerFormatTiff, 24, 12, 3);
    auto d = decodePreviewImage(tif, ImageFormat::Tiff);
    REQUIRE(d);
    CHECK(d->frames == 3);
    CHECK(d->width == 24);
    // the first image's width tag claims 100000
    std::string huge = tif;
    size_t ifd = uint8_t(huge[4]) | (uint8_t(huge[5]) << 8) | (uint8_t(huge[6]) << 16) | (size_t(uint8_t(huge[7])) << 24);
    size_t n = uint8_t(huge[ifd]) | (uint8_t(huge[ifd + 1]) << 8);
    for (size_t k = 0; k < n; ++k) {
        size_t e = ifd + 2 + k * 12;
        if (uint8_t(huge[e]) == 0 && uint8_t(huge[e + 1]) == 1) {  // tag 256: ImageWidth
            huge.replace(e + 2, 10, le16(4) + std::string("\x01\0\0\0", 4) + std::string("\xA0\x86\x01\x00", 4));
        }
    }
    refusedOrBounded(huge, ImageFormat::Tiff, true);
}

TEST_CASE("Image decode: a WebP canvas claiming a huge size is refused or not decoded") {
    // VP8X: canvas 16384 x 16384 with animation, then ANMF frames
    std::string vp8x = "VP8X" + std::string("\x0A\0\0\0", 4) + std::string("\x02\0\0\0", 4) + std::string("\xFF\x3F\x00\xFF\x3F\x00", 6);
    std::string anmf = "ANMF" + std::string("\x10\0\0\0", 4) + std::string(16, '\0');
    std::string body = "WEBP" + vp8x;
    for (int i = 0; i < 50; ++i) body += anmf;
    std::string w = "RIFF" + std::string{char(body.size()), char(body.size() >> 8), 0, 0} + body;
    refusedOrBounded(w, ImageFormat::WebP, true);
}

TEST_CASE("Image decode: BMP and truncated files") {
    std::string bmp = "BM" + std::string(12, '\0') + std::string("\x28\0\0\0", 4) + std::string("\x30\x75\0\0", 4) + std::string("\x30\x75\0\0", 4) +
                      std::string("\x01\0\x18\0", 4) + std::string(24, '\0');
    refusedOrBounded(bmp, ImageFormat::Bmp, true);
    auto png = encode(GUID_ContainerFormatPng, 32, 32);
    for (size_t cut : {size_t(8), size_t(20), size_t(40), png.size() / 2})
        refusedOrBounded(png.substr(0, cut), ImageFormat::Png);
    refusedOrBounded("", ImageFormat::Png, true);
}

TEST_CASE("Image decode: the sample receipts still decode") {
    int n = 0;
    for (auto& e : std::filesystem::directory_iterator(std::string(TF_DATA_DIR) + "/receipts")) {
        auto declared = imageFormatOfName(e.path().filename().string());
        if (!declared) continue;
        auto b = readFileBytes(e.path().string());
        REQUIRE(b);
        INFO(e.path().string());
        auto d = decodePreviewImage(*b, *declared);
        REQUIRE(d);
        CHECK(d->width == d->srcWidth);
        ++n;
    }
    CHECK(n > 0);
}

TEST_CASE("Image decode: every bound is applied before work that scales with the file") {
    // a caller cannot raise the limits: an absurd preview size is clamped, so the buffer stays small
    auto wide = encode(GUID_ContainerFormatPng, 9000, 10);
    ImageLimits big;
    big.maxOutSide = 1 << 30;
    big.maxPixels = INT64_MAX;
    big.maxSide = INT64_MAX;
    big.maxFrames = UINT32_MAX;
    big.maxBytes = SIZE_MAX;
    auto d = decodePreviewImage(wide, ImageFormat::Png, big);
    REQUIRE(d);
    CHECK(d->width == 8192);
    CHECK(d->rgba.size() == size_t(8192) * d->height * 4);
    // the decoder's own size counts against the (clamped) pixel cap
    std::string why;
    CHECK_FALSE(decodePreviewImage(withPngSize(encode(GUID_ContainerFormatPng, 16, 16), 20000, 20000), ImageFormat::Png, big, &why));
    CHECK(why == "too large");
    // the byte count is checked before any stream is made over the bytes
    ImageLimits few;
    few.maxBytes = 100;
    CHECK_FALSE(decodePreviewImage(encode(GUID_ContainerFormatPng, 64, 64), ImageFormat::Png, few, &why));
    CHECK(why == "size");
    // lowering works
    ImageLimits tiny;
    tiny.maxPixels = 100;
    CHECK_FALSE(decodePreviewImage(encode(GUID_ContainerFormatPng, 11, 10), ImageFormat::Png, tiny, &why));
    tiny.maxOutSide = 3;
    tiny.maxPixels = 1000;
    d = decodePreviewImage(encode(GUID_ContainerFormatPng, 30, 15), ImageFormat::Png, tiny);
    REQUIRE(d);
    CHECK(d->width == 3);
    CHECK(d->rgba.size() == size_t(3) * d->height * 4);
}
