#include "PdfRender.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <thread>

#include <winrt/base.h>
#include <winrt/Windows.Data.Pdf.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.Streams.h>

#pragma comment(lib, "windowsapp")

namespace pdfrender {

namespace {
thread_local const char* g_stage = "";
Page renderNow(const std::string& bytes, int widthPx, int index) {
    using namespace winrt;
    using namespace winrt::Windows::Data::Pdf;
    using namespace winrt::Windows::Storage::Streams;
    Page out;
    g_stage = "write";
    InMemoryRandomAccessStream in;
    {
        DataWriter w(in);
        w.WriteBytes(array_view<const uint8_t>(reinterpret_cast<const uint8_t*>(bytes.data()),
                                               reinterpret_cast<const uint8_t*>(bytes.data()) + bytes.size()));
        w.StoreAsync().get();
        w.FlushAsync().get();
        w.DetachStream();
    }
    g_stage = "load";
    in.Seek(0);
    PdfDocument doc = PdfDocument::LoadFromStreamAsync(in).get();
    g_stage = "pages";
    // the page count comes from the file too: a preview never pages through more than this
    constexpr uint32_t kMaxPages = 10000;
    if (doc.PageCount() > kMaxPages) {
        out.error = "too many pages";
        return out;
    }
    out.pageCount = static_cast<int>(doc.PageCount());
    if (out.pageCount == 0) return out;
    if (index < 0 || index >= out.pageCount) index = 0;
    PdfPage page = doc.GetPage(static_cast<uint32_t>(index));
    auto size = page.Size();  // DIPs (1/96 inch)
    out.widthPt = size.Width * 72.0 / 96.0;
    out.heightPt = size.Height * 72.0 / 96.0;
    g_stage = "render";
    InMemoryRandomAccessStream png;
    PdfPageRenderOptions opts;
    // The page box comes from the file: a 1 x 14400 pt page would ask for a bitmap millions of
    // pixels tall (and an out-of-range float -> uint32 cast). Keep the aspect, cap the long side.
    constexpr double kMaxSide = 8192;
    double w = widthPx, h = widthPx;
    if (size.Width > 0 && size.Height > 0 && std::isfinite(size.Width) && std::isfinite(size.Height)) h = widthPx * size.Height / size.Width;
    if (h > kMaxSide) {
        w = std::max(1.0, w * kMaxSide / h);
        h = kMaxSide;
    }
    opts.DestinationWidth(static_cast<uint32_t>(w + 0.5));
    opts.DestinationHeight(static_cast<uint32_t>(std::max(1.0, h + 0.5)));
    page.RenderToStreamAsync(png, opts).get();
    g_stage = "read";
    if (png.Size() > 256u * 1024 * 1024) throw std::runtime_error("render too large");
    auto n = static_cast<uint32_t>(png.Size());
    png.Seek(0);
    DataReader r(png);
    r.LoadAsync(n).get();
    out.png.resize(n);
    r.ReadBytes(array_view<uint8_t>(reinterpret_cast<uint8_t*>(out.png.data()), reinterpret_cast<uint8_t*>(out.png.data()) + n));
    return out;
}
}  // namespace

Page render(const std::string& bytes, int widthPx, int index) {
    Page result;
    if (bytes.size() < 5 || bytes.compare(0, 4, "%PDF") != 0) return result;
    // bounds before any work: the file's size (it is copied into a WinRT stream) and the
    // requested width (the height follows from the page box and is capped in renderNow)
    if (bytes.size() > 200u * 1024 * 1024) {
        result.error = "too large";
        return result;
    }
    widthPx = std::clamp(widthPx, 1, 8192);
    std::thread t([&] {
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            result = renderNow(bytes, widthPx, index);
        } catch (const winrt::hresult_error& e) {
            result = Page{};
            result.error = std::string(g_stage) + ": " + winrt::to_string(e.message()) + " (" + std::to_string(static_cast<int32_t>(e.code())) + ")";
        } catch (const std::exception& e) {
            result = Page{};
            result.error = e.what();
        } catch (...) {
            result = Page{};
            result.error = "unknown";
        }
        winrt::uninit_apartment();
    });
    t.join();
    return result;
}

}  // namespace pdfrender
