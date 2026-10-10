// Previews of untrusted image bytes (a book's attachment, a linked file, a PDF page render).
//
// The decoder is chosen from the content's signature, and only Windows' own WIC codec for that
// format is created (never a codec found by probing every installed one, never wx's TGA / PCX /
// IFF / XPM / ICO handlers). The bytes must be what the attachment's name declares. Width,
// height and frame count come from that same decoder object, before any pixel is decoded, and are
// capped; only frame 0 is decoded, scaled by the decoder straight to at most maxSide pixels a
// side, so memory stays bounded whatever the headers claim.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace tf {

enum class ImageFormat { Png, Jpeg, Gif, Bmp, Tiff, WebP };

// The format the bytes are, by signature only; nullopt for anything else.
std::optional<ImageFormat> imageFormatOf(const std::string& bytes);
// The format a file name declares by its last extension (png, jpg/jpeg/jpe, gif, bmp, tif/tiff, webp).
std::optional<ImageFormat> imageFormatOfName(const std::string& name);

struct ImageLimits {
    // Callers may only lower these (larger values are clamped to the defaults; the preview to 8192).
    int64_t maxPixels = 64'000'000;   // frame 0 as stored (a 64-megapixel photo; ~256 MB inside WIC)
    int64_t maxSide = 32768;
    uint32_t maxFrames = 4096;        // GIF / TIFF / WebP images in the file
    int maxOutSide = 4096;            // the decoded preview: never larger than this a side
    size_t maxBytes = 200u * 1024 * 1024;
};

struct DecodedImage {
    int width = 0, height = 0;     // the preview (scaled down when the image is larger)
    int64_t srcWidth = 0, srcHeight = 0;
    uint32_t frames = 0;
    std::vector<uint8_t> rgba;     // width * height * 4, straight (not premultiplied) alpha
};

// nullopt (with the reason in *why) when the bytes are not the declared format, are not a format
// that is previewed, exceed a limit, or do not decode.
std::optional<DecodedImage> decodePreviewImage(const std::string& bytes, ImageFormat declared, const ImageLimits& limits = {},
                                               std::string* why = nullptr);

}  // namespace tf
