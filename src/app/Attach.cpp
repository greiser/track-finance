#include "Attach.h"
#include "Prefs.h"

#include <wx/msw/wrapwin.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>

#include <wx/clipbrd.h>
#include <wx/dataobj.h>
#include <wx/dcbuffer.h>
#include <wx/dnd.h>
#include <wx/filedlg.h>
#include <wx/filename.h>
#include <wx/log.h>
#include <wx/graphics.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/mstream.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/stdpaths.h>
#include <wx/textctrl.h>
#include <wx/utils.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <cmath>
#include <list>
#include <set>
#include <memory>
#include <optional>

#include "Forms.h"
#include "ImageDecode.h"
#include "PdfRender.h"
#include "SafeWrite.h"
#include "Sha256.h"
#include "Theme.h"
#include "Widgets.h"

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")

using theme::colors;
using theme::Font;

namespace attachui {

namespace {
namespace glyph {
constexpr wchar_t Attach = 0xE723, Link = 0xE71B, Globe = 0xE774, Warning = 0xE7BA, Page = 0xE8A5, Upload = 0xE898, ZoomIn = 0xE8A3,
                  ZoomOut = 0xE71F, Back = 0xE76B, Forward = 0xE76C;
}

const wxFont& iconFont(double pt) {
    static std::map<int, wxFont> cache;
    int key = static_cast<int>(pt * 10);
    auto it = cache.find(key);
    if (it == cache.end()) it = cache.emplace(key, theme::fontAt(Font::Icon, pt)).first;
    return it->second;
}

void drawGlyph(wxDC& dc, wchar_t g, double pt, const wxColour& col, int cx, int cy) {
    dc.SetFont(iconFont(pt));
    dc.SetTextForeground(col);
    wxString s(g);
    auto sz = dc.GetTextExtent(s);
    dc.DrawText(s, cx - sz.x / 2, cy - sz.y / 2);
}

wxString withCount(int n, const char* one, const char* many) { return wxString::Format("%d %s", n, n == 1 ? one : many); }

std::string lowerExt(const std::string& name) {
    auto dot = name.find_last_of('.');
    if (dot == std::string::npos) return {};
    std::string e = name.substr(dot + 1);
    for (auto& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e;
}

// ---------------------------------------------------------------- shell / temp files

// Where an embedded attachment is written to be opened by another app (or thumbnailed by the
// shell): %TEMP%\TrackFinance\<hash>\<name>. The name keeps the extension, so Windows picks the
// right app.
wxString tempCopyPath(const tf::Attachment& a, const std::string& contentHash) {
    // the folder is named from the contents themselves (never the book's stored hash, which a
    // crafted book can set to another attachment's), the file from a plain, sanitized name (no
    // separators, no device names; the original's extension kept when the name has none), so a
    // crafted book cannot make the copy land anywhere else or reuse another attachment's copy
    wxString dir = wxStandardPaths::Get().GetTempDir() + "\\TrackFinance\\" + theme::u8(contentHash.substr(0, 16));
    return dir + "\\" + theme::u8(tf::safeTempFileName(a.name, a.origName));
}
wxString tempCopyName(const tf::Attachment& a) { return theme::u8(tf::safeTempFileName(a.name, a.origName)); }

// Mark of the Web: a file that came from a book, which may come from anywhere, is marked as from
// the internet, so Windows applies its usual checks (SmartScreen for programs) and Office opens it
// in Protected View. False when the mark could not be written (a drive without NTFS streams).
bool markFromInternet(const wxString& path) {
    wxString ads = path + ":Zone.Identifier";
    HANDLE h = ::CreateFileW(ads.wc_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    static const char kZone[] = "[ZoneTransfer]\r\nZoneId=3\r\n";
    DWORD written = 0;
    BOOL ok = ::WriteFile(h, kZone, static_cast<DWORD>(sizeof kZone - 1), &written, nullptr);
    ::CloseHandle(h);
    return ok && written == sizeof kZone - 1;
}
bool hasInternetMark(const wxString& path) {
    wxString ads = path + ":Zone.Identifier";
    HANDLE h = ::CreateFileW(ads.wc_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    ::CloseHandle(h);
    return true;
}

// Writes the attachment's contents to its temp path. A copy already there is reused only when it
// holds exactly these bytes. Empty when it cannot.
wxString materialize(AppContext& ctx, const tf::Attachment& a) {
    if (a.linked()) {
        // the decoded, checked path (never the raw link text); local drives only here
        auto t = tf::resolveLink(a.link);
        return t.place == tf::LinkPlace::LocalFile ? theme::u8(t.path) : wxString();
    }
    // streamed in pieces (never the whole contents in memory): once to hash, once to write
    auto hash = tf::streamAttachment(*ctx.ledger, a, [](const char*, size_t) { return true; });
    if (!hash) return {};
    wxString path = tempCopyPath(a, *hash);
    // an Office document is opened only marked, so it opens in Protected View as the prompt says
    const bool mustMark = !tf::decideOpen(a).confirmType.empty();
    if (wxFileExists(path) && tf::fileSha256(theme::s8(path)) == hash) {
        if (!mustMark || hasInternetMark(path)) return path;  // (a read-only copy: marked when written)
    }
    wxFileName::Mkdir(wxFileName(path).GetPath(), wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
    ::SetFileAttributesW(path.wc_str(), FILE_ATTRIBUTE_NORMAL);  // an older read-only copy
    if (tf::saveAttachmentTo(*ctx.ledger, a, theme::s8(path)) != hash) return {};
    // Mark of the Web (best effort for pictures, PDFs and text; required for Office documents)
    if (!markFromInternet(path) && mustMark) {
        ::DeleteFileW(path.wc_str());
        return {};
    }
    ::SetFileAttributesW(path.wc_str(), FILE_ATTRIBUTE_READONLY);
    return path;
}

}  // namespace (reopened below)

void CleanTempCopies() {
    // %TEMP%\TrackFinance\<hash>\<name>: read-only copies made to open or thumbnail attachments
    wxString root = wxStandardPaths::Get().GetTempDir() + "\\TrackFinance";
    std::error_code ec;
    std::filesystem::path p(root.ToStdWstring());
    if (!std::filesystem::is_directory(p, ec)) return;
    for (auto it = std::filesystem::recursive_directory_iterator(p, ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
        if (it->is_regular_file(ec)) ::SetFileAttributesW(it->path().c_str(), FILE_ATTRIBUTE_NORMAL);
    std::filesystem::remove_all(p, ec);  // a copy still open in another app stays; ignored
}

namespace {

// Untrusted bytes (a book's attachment, a linked file, a PDF page render): decoded by the WIC
// codec the content's signature names, only when that is the declared type, with the decoder's
// own size and frame count checked first and frame 0 scaled while decoding (tf::decodePreviewImage).
// wx's image handlers never see these bytes.
wxImage decodeImage(const std::string& bytes, tf::ImageFormat declared) {
    auto d = tf::decodePreviewImage(bytes, declared);
    if (!d) return {};
    wxImage img(d->width, d->height, false);
    if (!img.IsOk()) return {};
    img.SetAlpha();
    unsigned char* rgb = img.GetData();
    unsigned char* alpha = img.GetAlpha();
    const size_t n = static_cast<size_t>(d->width) * d->height;
    bool opaque = true;
    for (size_t i = 0; i < n; ++i) {
        rgb[i * 3] = d->rgba[i * 4];
        rgb[i * 3 + 1] = d->rgba[i * 4 + 1];
        rgb[i * 3 + 2] = d->rgba[i * 4 + 2];
        alpha[i] = d->rgba[i * 4 + 3];
        opaque = opaque && alpha[i] == 255;
    }
    if (opaque) img.ClearAlpha();
    return img;
}

// Embedded contents by their blob row in this open book (rows never change or go away while a
// book is open), never by the book's stored hash: a crafted book can give two different files the
// same sha256 value, and one would be previewed as the other.
std::string cacheKey(const AppContext& ctx, const tf::Attachment& a) {
    return a.linked() ? "L:" + a.link : "B:" + std::to_string(ctx.bookSerial) + ":" + std::to_string(a.blobId);
}

// small LRU caches (contents never change for a hash; links are re-read when the card reopens)
struct RenderCache {
    std::list<std::pair<std::string, Rendered>> items;
    Rendered* find(const std::string& k) {
        for (auto it = items.begin(); it != items.end(); ++it)
            if (it->first == k) {
                items.splice(items.begin(), items, it);
                return &items.front().second;
            }
        return nullptr;
    }
    void put(const std::string& k, Rendered r) {
        items.emplace_front(k, std::move(r));
        while (items.size() > 24) items.pop_back();
    }
};
RenderCache& renders() {
    static RenderCache c;
    return c;
}
std::map<std::string, wxImage>& thumbs() {
    static std::map<std::string, wxImage> c;
    return c;
}

wxImage fitImage(const wxImage& src, wxSize box, bool upscale = false) {
    if (!src.IsOk() || box.x <= 0 || box.y <= 0) return {};
    double s = std::min(static_cast<double>(box.x) / src.GetWidth(), static_cast<double>(box.y) / src.GetHeight());
    if (!upscale) s = std::min(s, 1.0);
    int w = std::max(1, static_cast<int>(std::lround(src.GetWidth() * s)));
    int h = std::max(1, static_cast<int>(std::lround(src.GetHeight() * s)));
    if (w == src.GetWidth() && h == src.GetHeight()) return src;
    return src.Scale(w, h, wxIMAGE_QUALITY_HIGH);
}

wxImage flatten(const wxImage& src, const wxColour& bg) {
    if (!src.IsOk() || !src.HasAlpha()) return src;
    wxImage img = src.Copy();
    unsigned char* d = img.GetData();
    unsigned char* a = img.GetAlpha();
    for (int i = 0, n = img.GetWidth() * img.GetHeight(); i < n; ++i) {
        double t = a[i] / 255.0;
        d[i * 3] = static_cast<unsigned char>(d[i * 3] * t + bg.Red() * (1 - t));
        d[i * 3 + 1] = static_cast<unsigned char>(d[i * 3 + 1] * t + bg.Green() * (1 - t));
        d[i * 3 + 2] = static_cast<unsigned char>(d[i * 3 + 2] * t + bg.Blue() * (1 - t));
    }
    img.ClearAlpha();
    return img;
}

void status(AppContext& ctx, const wxString& s) {
    if (ctx.setStatus) ctx.setStatus(s);
}
}  // namespace

tf::Date Today(const AppContext& ctx) { return ctx.screenshotMode && ctx.today.valid() ? ctx.today : tf::Date::today(); }

// ---------------------------------------------------------------- previews

// PDFs whose pages someone chose to see (opened in the viewer) this session. Only those get list
// and hover thumbnails: a PDF is parsed by Windows inside this process, and one from a book that
// is merely scrolled past or hovered over is not handed to the parser without a click.
std::set<std::string>& viewedPdfs() {
    static std::set<std::string> s;
    return s;
}

Rendered Render(AppContext& ctx, const tf::Attachment& a, int page) {
    std::string key = cacheKey(ctx, a) + "#" + std::to_string(page);
    if (auto* r = renders().find(key)) return *r;
    // rendering can pump messages (shell thumbnails): a repaint arriving meanwhile must not start
    // the same work again, so it sees an empty result until this one is done
    static std::set<std::string> busy;
    if (busy.count(key)) return Rendered{};
    busy.insert(key);
    struct Done {
        std::set<std::string>& b;
        std::string k;
        ~Done() { b.erase(k); }
    } done{busy, key};
    Rendered out;
    // only raster images decoded here and PDFs via Windows.Data.Pdf; nothing from a book ever
    // goes through a shell thumbnail handler; a link only when it is a local-drive file
    const tf::PreviewKind kind = tf::previewKind(a);
    if (kind == tf::PreviewKind::None) {
        renders().put(key, out);  // a generic type icon
        return out;
    }
    std::string bytes;
    if (a.linked()) {
        const auto t = tf::resolveLink(a.link);
        if (t.place != tf::LinkPlace::LocalFile) return out;
        auto b = tf::linkBroken(a) ? std::nullopt : tf::readFileBytes(t.path, tf::kMaxPreviewFileBytes);
        if (!b) return out;  // broken links are not cached: they may come back
        bytes = std::move(*b);
    } else {
        // the real length is capped by the statement that reads the contents
        auto b = tf::attachmentBytesUpTo(*ctx.ledger, a, tf::kMaxPreviewFileBytes);
        if (!b) {
            renders().put(key, out);
            return out;
        }
        bytes = std::move(*b);
    }
    if (kind == tf::PreviewKind::Image) {
        // the declared type: the resolved link's or the stored name's extension (previewKind
        // already required a raster one)
        auto declared = tf::imageFormatOfName(a.linked() ? tf::resolveLink(a.link).path : tf::safeTempFileName(a.name, a.origName));
        if (declared) out.img = decodeImage(bytes, *declared);
    }
    if (kind == tf::PreviewKind::Pdf && bytes.compare(0, 4, "%PDF") == 0) {
        auto p = pdfrender::render(bytes, 1400, page);
        out.pages = p.pageCount;
        if (!p.png.empty()) out.img = decodeImage(p.png, tf::ImageFormat::Png);
    }
    renders().put(key, out);
    return out;
}

wxImage Thumbnail(AppContext& ctx, const tf::Attachment& a, wxSize box) {
    std::string key = cacheKey(ctx, a) + wxString::Format("@%dx%d", box.x, box.y).ToStdString();
    auto it = thumbs().find(key);
    if (it != thumbs().end()) return it->second;
    if (tf::previewKind(a) == tf::PreviewKind::Pdf && !viewedPdfs().count(cacheKey(ctx, a))) return wxImage();  // not cached
    Rendered r = Render(ctx, a, 0);
    wxImage t = r.img.IsOk() ? flatten(fitImage(r.img, box, false), colors().surface) : wxImage();
    if (!a.linked() || t.IsOk()) thumbs()[key] = t;
    return t;
}

wxString ExtLabel(const tf::Attachment& a) {
    if (a.isUrl()) return "LINK";
    std::string e = lowerExt(a.origName.empty() ? a.name : a.origName);
    if (e.empty()) {
        if (a.mime == "image/png") e = "png";
        else if (a.mime == "image/jpeg") e = "jpg";
        else if (a.mime == "application/pdf") e = "pdf";
        else e = "file";
    }
    if (e == "jpeg") e = "jpg";
    if (e.size() > 4) e = e.substr(0, 4);
    return theme::upper(wxString(e));
}

wxString TypeLabel(const tf::Attachment& a) {
    if (a.isUrl()) {
        switch (tf::linkPlace(a.link)) {
            case tf::LinkPlace::WebUrl: return "Web link";
            case tf::LinkPlace::Mail: return "E-mail link";
            default: return "Link (not opened from a book)";
        }
    }
    const auto& m = a.mime;
    if (m == "application/pdf") return "PDF document";
    if (tf::isImageMime(m)) return ExtLabel(a) + " image";
    if (m.rfind("text/", 0) == 0) return ExtLabel(a) + " text";
    if (m.find("spreadsheet") != std::string::npos || m == "application/vnd.ms-excel") return "Spreadsheet";
    if (m.find("word") != std::string::npos || m == "application/msword") return "Word document";
    if (m == "message/rfc822" || m == "application/vnd.ms-outlook") return "Email";
    return ExtLabel(a) + " file";
}

wxColour KindColour(tf::AttachKind k) {
    switch (k) {
        case tf::AttachKind::Receipt: return wxColour(0x1F, 0x8A, 0x4C);
        case tf::AttachKind::Invoice: return wxColour(0x3B, 0x6F, 0xD8);
        case tf::AttachKind::Statement: return wxColour(0x5B, 0x4B, 0xDB);
        case tf::AttachKind::Warranty: return wxColour(0xB4, 0x6B, 0x08);
        case tf::AttachKind::Tax: return wxColour(0xC2, 0x3B, 0x6E);
        case tf::AttachKind::Other: return wxColour(0x5A, 0x67, 0x7D);
    }
    return colors().textMuted;
}

wxString Where(const tf::Attachment& a, bool broken) {
    if (!a.linked()) return "In this book";
    if (tf::linkPlace(a.link) == tf::LinkPlace::WebUrl) return "Web link";
    if (tf::linkUnchecked(a)) return "Network location, not checked";
    return broken ? wxString("Link broken: file not found") : wxString("Linked file");
}

void DrawBadge(wxDC& dc, const wxRect& r, const tf::Attachment& a) {
    auto& c = colors();
    bool broken = a.linked() && !a.isUrl() && tf::linkBroken(a);
    // a page: width : height = 0.78, centred
    int h = std::min(r.height, static_cast<int>(r.width / 0.78));
    int w = static_cast<int>(h * 0.78);
    wxRect p(r.x + (r.width - w) / 2, r.y + (r.height - h) / 2, w, h);
    int fold = std::max(6, w / 4);
    std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::CreateFromUnknownDC(dc));
    wxString ext = ExtLabel(a);
    wxColour col = a.isUrl() ? c.accent
                   : ext == "PDF"                                     ? wxColour(0xD0, 0x3A, 0x3A)
                   : (ext == "PNG" || ext == "JPG" || ext == "GIF" || ext == "BMP" || ext == "HEIC" || ext == "TIF" || ext == "TIFF" || ext == "WEBP")
                       ? wxColour(0x1F, 0x86, 0x9D)
                   : (ext == "XLSX" || ext == "XLS" || ext == "CSV") ? wxColour(0x1F, 0x8A, 0x4C)
                   : (ext == "DOCX" || ext == "DOC")                  ? wxColour(0x3B, 0x6F, 0xD8)
                                                                      : wxColour(0x5A, 0x67, 0x7D);
    if (broken) col = c.negative;
    if (gc) {
        gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
        wxGraphicsPath path = gc->CreatePath();
        path.MoveToPoint(p.x + 0.5, p.y + 0.5);
        path.AddLineToPoint(p.GetRight() - fold + 0.5, p.y + 0.5);
        path.AddLineToPoint(p.GetRight() + 0.5, p.y + fold + 0.5);
        path.AddLineToPoint(p.GetRight() + 0.5, p.GetBottom() + 0.5);
        path.AddLineToPoint(p.x + 0.5, p.GetBottom() + 0.5);
        path.CloseSubpath();
        gc->SetBrush(wxBrush(c.surface));
        gc->SetPen(wxPen(c.borderStrong));
        gc->DrawPath(path);
        wxGraphicsPath f = gc->CreatePath();
        f.MoveToPoint(p.GetRight() - fold + 0.5, p.y + 0.5);
        f.AddLineToPoint(p.GetRight() - fold + 0.5, p.y + fold + 0.5);
        f.AddLineToPoint(p.GetRight() + 0.5, p.y + fold + 0.5);
        f.CloseSubpath();
        gc->SetBrush(wxBrush(c.border));
        gc->DrawPath(f);
        // text lines
        gc->SetPen(*wxTRANSPARENT_PEN);
        gc->SetBrush(wxBrush(theme::blend(c.border, c.surface, 0.2)));
        int lx = p.x + w / 6, lw = w * 2 / 3;
        for (int i = 0; i < 3; ++i) gc->DrawRectangle(lx, p.y + fold + 4 + i * std::max(4, h / 10), lw - (i == 2 ? lw / 3 : 0), std::max(2, h / 28));
    }
    // label band
    dc.SetFont(theme::fontOf(std::max(6, std::min(9, w / 6)), wxFONTWEIGHT_BOLD));
    auto ts = dc.GetTextExtent(ext);
    wxRect band(p.x - std::max(2, w / 10), p.y + h * 58 / 100, std::min(w + 2 * std::max(2, w / 10), ts.x + 10), ts.y + 2);
    band.x = p.x + (w - band.width) / 2;
    theme::fillRoundRect(dc, band, 3, col);
    dc.SetTextForeground(*wxWHITE);
    dc.DrawText(ext, band.x + (band.width - ts.x) / 2, band.y + 1);
    if (a.isUrl()) drawGlyph(dc, glyph::Globe, std::max(7.0, w / 4.0), col, p.x + w / 2, p.y + h * 32 / 100);
    if (broken) drawGlyph(dc, glyph::Warning, std::max(7.0, w / 4.5), col, p.x + w / 2, p.y + h * 82 / 100 + 2);
}

wxString TxnLine(AppContext& ctx, tf::Id txnId) {
    auto t = ctx.ledger->transaction(txnId);
    if (!t) return {};
    wxString dot = wxString(L" \x00B7 ");
    tf::Id acct = tf::kNoId;
    for (auto& s : t->splits)
        if (auto* a = ctx.ledger->account(s.accountId); a && (a->type == tf::AccountType::Asset || a->type == tf::AccountType::Liability)) {
            acct = s.accountId;
            break;
        }
    wxString out = theme::date(t->date);
    if (auto* a = ctx.ledger->account(acct)) out += dot + theme::u8(a->name) + dot + theme::moneySigned(t->amountFor(acct));
    tf::Id other = tf::kNoId;
    int others = 0;
    for (auto& s : t->splits)
        if (s.accountId != acct) {
            other = s.accountId;
            ++others;
        }
    if (others == 1)
        if (auto* a = ctx.ledger->account(other)) {
            wxString full = theme::u8(a->fullName);
            if (a->type == tf::AccountType::Income || a->type == tf::AccountType::Expense) full = full.AfterFirst(':');
            full.Replace(":", wxString(L" \x203A "));
            out += dot + full;
        }
    if (others > 1) out += dot + wxString::Format("Split, %d categories", others);
    return out;
}

// ---------------------------------------------------------------- records from files / clipboard

std::vector<tf::AttachmentRecord> RecordsFromPaths(AppContext& ctx, tf::Id txnId, const wxArrayString& paths, wxString* err) {
    std::vector<tf::AttachmentRecord> out;
    for (auto& p : paths) {
        if (wxDirExists(p)) {
            if (err) *err = "Folders cannot be attached: " + p;
            continue;
        }
        // the size first: a larger file is never read into memory
        if (auto sz = wxFileName::GetSize(p); sz != wxInvalidSize && sz > wxULongLong(static_cast<unsigned long long>(tf::kMaxEmbedBytes))) {
            if (err) *err = wxFileName(p).GetFullName() + " is larger than 200 MB; link to it instead (Link...).";
            continue;
        }
        auto bytes = tf::readFileBytes(theme::s8(p), tf::kMaxEmbedBytes);
        if (!bytes) {
            if (err) *err = "Could not read " + p;
            continue;
        }
        out.push_back(tf::newEmbedded(txnId, theme::s8(wxFileName(p).GetFullName()), std::move(*bytes), Today(ctx)));
    }
    return out;
}

bool ClipboardHasAttachable() {
    if (!wxTheClipboard->Open()) return false;
    bool ok = wxTheClipboard->IsSupported(wxDF_FILENAME) || wxTheClipboard->IsSupported(wxDF_BITMAP) || wxTheClipboard->IsSupported(wxDF_DIB) ||
              wxTheClipboard->IsSupported(wxDataFormat("PNG"));
    wxTheClipboard->Close();
    return ok;
}

std::vector<tf::AttachmentRecord> RecordsFromClipboard(AppContext& ctx, tf::Id txnId, wxString* what) {
    std::vector<tf::AttachmentRecord> out;
    if (!wxTheClipboard->Open()) {
        if (what) *what = "The clipboard is busy; try again.";
        return out;
    }
    wxArrayString files;
    std::string png;
    if (wxTheClipboard->IsSupported(wxDF_FILENAME)) {
        wxFileDataObject fd;
        if (wxTheClipboard->GetData(fd)) files = fd.GetFilenames();
    }
    if (files.empty() && wxTheClipboard->IsSupported(wxDataFormat("PNG"))) {
        // browsers and Snipping Tool put the PNG itself on the clipboard: keep it as it is
        wxCustomDataObject cd(wxDataFormat("PNG"));
        if (wxTheClipboard->GetData(cd) && cd.GetSize() > 8) png.assign(static_cast<const char*>(cd.GetData()), cd.GetSize());
    }
    if (files.empty() && png.empty() && (wxTheClipboard->IsSupported(wxDF_BITMAP) || wxTheClipboard->IsSupported(wxDF_DIB))) {
        wxBitmapDataObject bd;
        if (wxTheClipboard->GetData(bd) && bd.GetBitmap().IsOk()) {
            wxImage img = bd.GetBitmap().ConvertToImage();
            wxMemoryOutputStream os;
            if (img.SaveFile(os, wxBITMAP_TYPE_PNG)) {
                png.resize(os.GetLength());
                os.CopyTo(png.data(), png.size());
            }
        }
    }
    wxTheClipboard->Close();
    if (!files.empty()) {
        wxString err;
        out = RecordsFromPaths(ctx, txnId, files, &err);
        if (what) *what = out.empty() ? err : wxString();
        return out;
    }
    if (!png.empty()) {
        tf::Date d = Today(ctx);
        wxString name = wxString::Format("Pasted image %04d-%02d-%02d.png", d.year(), d.month(), d.day());
        out.push_back(tf::newEmbedded(txnId, theme::s8(name), std::move(png), d, tf::AttachKind::Receipt));
        return out;
    }
    if (what) *what = "Nothing to attach on the clipboard: copy a file in Explorer, or an image (a screenshot, a photo).";
    return out;
}

namespace {
// Where the attach, link and replace choosers open: the folder a file was last picked from, a
// per-user preference (never the book's meta: a shared book must not point the app at a folder).
wxString pickDir(const AppContext&) { return prefs::Folder("attach_dir"); }
void rememberPickDir(AppContext&, const wxString& file) { prefs::RememberFolderOf("attach_dir", file); }
}  // namespace

bool ChooseFiles(wxWindow* parent, AppContext& ctx, wxArrayString& out) {
    wxFileDialog dlg(parent, "Attach receipts, invoices or statements", pickDir(ctx), "",
                     "Receipts and documents (*.png;*.jpg;*.jpeg;*.pdf;*.gif;*.bmp;*.tif;*.tiff;*.heic;*.webp)|*.png;*.jpg;*.jpeg;*.pdf;*.gif;*.bmp;"
                     "*.tif;*.tiff;*.heic;*.webp|Images|*.png;*.jpg;*.jpeg;*.gif;*.bmp;*.tif;*.tiff;*.heic;*.webp|PDF documents (*.pdf)|*.pdf|"
                     "All files (*.*)|*.*",
                     wxFD_OPEN | wxFD_FILE_MUST_EXIST | wxFD_MULTIPLE);
    if (dlg.ShowModal() != wxID_OK) return false;
    dlg.GetPaths(out);
    if (!out.empty()) rememberPickDir(ctx, out[0]);
    return !out.empty();
}

namespace {
std::vector<tf::Id> commitRecords(AppContext& ctx, tf::Id txnId, std::vector<tf::AttachmentRecord> recs, const wxString& how) {
    if (recs.empty()) return {};
    auto ids = std::make_shared<std::vector<tf::Id>>();
    size_t n = recs.size();
    wxString first = theme::u8(recs.front().a.name);
    ctx.run(tf::makeAddAttachments(std::move(recs), ids));
    auto t = ctx.ledger->transaction(txnId);
    wxString to = t ? theme::u8(t->payee) + " " + theme::date(t->date) : wxString("the transaction");
    // a pasted image is already named "Pasted image ...": no "Pasted Pasted image"
    wxString what = n != 1 ? how + wxString::Format(" %d files", static_cast<int>(n))
                    : first.Lower().StartsWith(how.Lower() + " ") ? first + " attached"
                                                                  : how + " " + first;
    status(ctx, what + " to " + to + ".  Ctrl+Z undoes it.");
    return *ids;
}
}  // namespace

std::vector<tf::Id> AddPaths(AppContext& ctx, tf::Id txnId, const wxArrayString& paths) {
    wxString err;
    auto recs = RecordsFromPaths(ctx, txnId, paths, &err);
    if (recs.empty()) {
        if (!err.empty()) status(ctx, err);
        wxBell();
        return {};
    }
    return commitRecords(ctx, txnId, std::move(recs), "Attached");
}

std::vector<tf::Id> AddFiles(wxWindow* parent, AppContext& ctx, tf::Id txnId) {
    wxArrayString paths;
    if (!ChooseFiles(parent, ctx, paths)) return {};
    return AddPaths(ctx, txnId, paths);
}

std::vector<tf::Id> Paste(AppContext& ctx, tf::Id txnId) {
    if (!ctx.ledger->transaction(txnId)) {
        status(ctx, "Select a transaction first, then paste (Ctrl+Shift+V) to attach the clipboard to it.");
        return {};
    }
    wxString what;
    auto recs = RecordsFromClipboard(ctx, txnId, &what);
    if (recs.empty()) {
        status(ctx, what);
        wxBell();
        return {};
    }
    return commitRecords(ctx, txnId, std::move(recs), "Pasted");
}

void Commit(AppContext& ctx, tf::Id txnId, std::vector<tf::AttachmentRecord> recs) {
    for (auto& r : recs) {
        r.a.id = tf::kNoId;
        r.a.txnId = txnId;
        r.a.position = 0;
    }
    commitRecords(ctx, txnId, std::move(recs), "Attached");
}

// ---------------------------------------------------------------- small cards: link, rename

namespace {
class LinkCard : public ModalCard {
public:
    LinkCard(wxWindow* parent, AppContext& ctx, tf::Id txnId)
        : ModalCard(parent, "Link a document", TxnLine(ctx, txnId), 620), ctx_(ctx), txn_(txnId) {
        auto& c = colors();
        auto* B = Body();
        auto* row = new wxBoxSizer(wxHORIZONTAL);
        auto* l = B->AddLabel("&File or web address");
        Content()->Add(l, 0, wxBOTTOM, 2);
        target_ = B->AddText({}, 0, "C:\\Users\\...\\receipt.pdf  or  https://...");
        target_->SetName("File or web address");
        row->Add(target_, 1, wxALIGN_CENTER_VERTICAL | wxALL, FormPanel::kFieldPad);
        auto* browse = new FlatButton(B, L"Browse\x2026", ButtonStyle::Secondary);
        browse->SetAccessibleName("Browse for the file to link");
        browse->onClick = [this] {
            wxFileDialog dlg(this, "Link to a file", pickDir(ctx_), "", "All files (*.*)|*.*", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
            if (dlg.ShowModal() == wxID_OK) {
                target_->SetValue(dlg.GetPath());
                rememberPickDir(ctx_, dlg.GetPath());
            }
        };
        row->Add(browse, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 6);
        Content()->Add(row, 0, wxEXPAND);
        auto* kr = new wxBoxSizer(wxHORIZONTAL);
        kr->Add(B->AddLabel("&Type", true), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12);
        kind_ = new PickerBox(B, "Type");
        std::vector<wxString> kinds;
        for (int i = 0; i < tf::kAttachKindCount; ++i) kinds.push_back(tf::attachKindName(static_cast<tf::AttachKind>(i)));
        kind_->SetItems(kinds, static_cast<int>(tf::AttachKind::Statement));
        kind_->SetMinSize(wxSize(200, 36));
        kr->Add(kind_, 0);
        Content()->Add(kr, 0, wxTOP, 10);
        auto* note = B->AddNote(
            "The file stays where it is and the book keeps only its path (or the web address). If the file is moved or renamed, "
            "the paperclip turns red. To keep a copy inside the book instead, use Add files.",
            c.textMuted);
        note->Wrap(560);
        Content()->Add(note, 0, wxTOP, 12);
        err_ = B->AddNote({}, c.negative);
        Content()->Add(err_, 0, wxTOP, 6);
        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        cancel->onClick = [this] { Cancel(); };
        auto* ok = new FlatButton(B, "Link", ButtonStyle::Primary);
        ok->onClick = [this] { Go(); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(ok, 0, wxLEFT, 8);
        onAccept = [this] { Go(); };
        initialFocus = target_;
        Finish();
    }
    std::vector<tf::Id> created;

private:
    void Go() {
        wxString t = target_->GetValue().Strip(wxString::both);
        if (t.StartsWith("\"") && t.EndsWith("\"") && t.length() > 1) t = t.Mid(1, t.length() - 2);
        if (t.empty()) {
            err_->SetLabel("Type a file path or a web address, or Browse for a file.");
            Refit();
            return;
        }
        bool url = t.Contains("://") && !t.Lower().StartsWith("file://");
        if (!url && t.Lower().StartsWith("www.")) {
            t = "https://" + t;
            url = true;
        }
        auto rec = tf::newLink(txn_, theme::s8(t), Today(ctx_), static_cast<tf::AttachKind>(std::max(0, kind_->Selection())));
        if (!url && tf::linkBroken(rec.a)) {
            err_->SetLabel("There is no file at that path. Check it, or Browse for the file.");
            Refit();
            return;
        }
        auto ids = std::make_shared<std::vector<tf::Id>>();
        ctx_.run(tf::makeAttachmentChange("Link " + rec.a.name, {tf::AttachmentChange{std::nullopt, rec}}, ids));
        created = *ids;
        status(ctx_, "Linked " + theme::u8(rec.a.name) + ".  Ctrl+Z undoes it.");
        Accept();
    }
    AppContext& ctx_;
    tf::Id txn_;
    wxTextCtrl* target_;
    PickerBox* kind_;
    wxStaticText* err_;
};

class RenameCard : public ModalCard {
public:
    RenameCard(wxWindow* parent, AppContext& ctx, const tf::Attachment& a) : ModalCard(parent, "Rename attachment", theme::u8(a.origName), 480), ctx_(ctx), a_(a) {
        auto* B = Body();
        Content()->Add(B->AddLabel("&Name"), 0, wxBOTTOM, 2);
        name_ = B->AddText(theme::u8(a.name));
        name_->SetName("Name");
        Content()->Add(name_, 0, wxEXPAND | wxALL, FormPanel::kFieldPad);
        auto* cancel = new FlatButton(B, "Cancel", ButtonStyle::Secondary);
        cancel->onClick = [this] { Cancel(); };
        auto* ok = new FlatButton(B, "Rename", ButtonStyle::Primary);
        ok->onClick = [this] { Go(); };
        FooterRight()->Add(cancel, 0);
        FooterRight()->Add(ok, 0, wxLEFT, 8);
        onAccept = [this] { Go(); };
        initialFocus = name_;
        Finish();
    }

private:
    void Go() {
        wxString n = name_->GetValue().Strip(wxString::both);
        if (n.empty() || theme::s8(n) == a_.name) {
            Cancel();
            return;
        }
        tf::Attachment after = a_;
        after.name = theme::s8(n);
        ctx_.run(tf::makeUpdateAttachment(*ctx_.ledger, after, "Rename " + a_.name));
        status(ctx_, "Renamed to " + n + ".  Ctrl+Z undoes it.");
        Accept();
    }
    AppContext& ctx_;
    tf::Attachment a_;
    wxTextCtrl* name_;
};
}  // namespace

std::vector<tf::Id> LinkTo(wxWindow* parent, AppContext& ctx, tf::Id txnId) {
    LinkCard card(parent, ctx, txnId);
    card.RunModal();
    return card.created;
}

bool Rename(wxWindow* parent, AppContext& ctx, const tf::Attachment& a) {
    RenameCard card(parent, ctx, a);
    return card.RunModal() == wxID_OK;
}

namespace {
// Asked only for a path the user is opening: says so in the status bar when it is gone.
bool linkedFileMissing(AppContext& ctx, const wxString& path) {
    std::error_code ec;
    bool there = std::filesystem::exists(std::filesystem::path(path.ToStdWstring()), ec);
    if (there) return false;
    status(ctx, "The linked file is missing: " + path + ". Replace or relink it.");
    wxBell();
    return true;
}
// Opens Explorer with the file selected (the user decides what to do with it there).
// No command line is built: the shell gets an item ID list for the path. Only for a resolved
// local-drive path (decideOpen's folderPath) whose folder exists.
void showInFolder(const wxString& path) {
    if (!tf::isLocalDrivePath(theme::s8(path)) || tf::linkPlace(theme::s8(path)) != tf::LinkPlace::LocalFile) return;
    if (!wxDirExists(wxFileName(path).GetPath())) return;
    HRESULT hr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (PIDLIST_ABSOLUTE pidl = ::ILCreateFromPathW(path.wc_str())) {
        ::SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
        ::ILFree(pidl);
    }
    if (SUCCEEDED(hr)) ::CoUninitialize();
}
}  // namespace

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(error : 4061 4062)  // every action / place handled: a new one must not slip through
#endif
namespace {
// The only way to the shell: an ApprovedOpen, which only approveOpen() makes, after showing the
// confirmation whenever tf::needsApproval() says so (an Office document, a network file, a web
// or mail link). A refused decision is never approved.
class ApprovedOpen {
public:
    const tf::OpenDecision& decision() const { return d_; }

private:
    explicit ApprovedOpen(const tf::OpenDecision& d) : d_(d) {}
    tf::OpenDecision d_;
    friend std::optional<ApprovedOpen> approveOpen(wxWindow* parent, const tf::OpenDecision& d);
};

std::optional<ApprovedOpen> approveOpen(wxWindow* parent, const tf::OpenDecision& d) {
    if (d.action == tf::OpenAction::Refuse || d.target.empty()) return std::nullopt;
    if (!tf::needsApproval(d)) return ApprovedOpen(d);
    const wxString target = theme::u8(d.target);
    wxString what;
    bool warn = true;
    if (!d.confirmType.empty()) {
        what = "Open this " + theme::u8(d.confirmType) + "?\n\nOffice documents can carry harmful content; open it only if you trust "
               "where this book came from. It opens in Protected View when it is a copy from the book.";
    } else if (d.action == tf::OpenAction::ConfirmNetworkFile) {
        what = "This link points to a network location. Open it only if you trust where this book came from.";
    } else if (d.action == tf::OpenAction::ConfirmMail) {
        what = "Write an e-mail to " + theme::u8(d.host) + "?";
        warn = false;
    } else {
        // the site on its own line: the host the browser goes to, from the rebuilt URL below
        what = "Open this web address in your browser?\n\nSite: " + theme::u8(d.host);
        warn = false;
    }
    if (!d.confirmType.empty() && d.action == tf::OpenAction::ConfirmNetworkFile) what += "\n\nIt is on a network location.";
    wxMessageDialog dlg(parent, what + "\n\n" + target, "Open attachment", wxYES_NO | (warn ? wxNO_DEFAULT | wxICON_WARNING : wxYES_DEFAULT | wxICON_QUESTION));
    dlg.SetYesNoLabels("&Open", "Cancel");
    if (dlg.ShowModal() != wxID_YES) return std::nullopt;
    return ApprovedOpen(d);
}

// Hands an approved target to the shell. `path` is the approved target itself, or for an
// embedded attachment the temp copy whose file name is the approved target.
void shellOpen(wxWindow* parent, const ApprovedOpen& ok, const wxString& path) {
    const tf::OpenDecision& d = ok.decision();
    const wxString target = theme::u8(d.target);
    bool same = d.action == tf::OpenAction::OpenEmbeddedTemp ? wxFileName(path).GetFullName() == target : path == target;
    if (!same || path.empty()) return;
    if (d.action == tf::OpenAction::ConfirmWebUrl || d.action == tf::OpenAction::ConfirmMail) {
        wxLaunchDefaultBrowser(target);
        return;
    }
    HWND owner = parent ? static_cast<HWND>(parent->GetHWND()) : nullptr;
    HINSTANCE r = ShellExecuteW(owner, L"open", path.wc_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(r) <= 32) ShellExecuteW(nullptr, L"openas", path.wc_str(), nullptr, nullptr, SW_SHOWNORMAL);  // no app: let Windows ask
}
}  // namespace

void Open(wxWindow* parent, AppContext& ctx, const tf::Attachment& a) {
    // Books are shared: what a link points at, and what an embedded file is, are untrusted. The
    // decision is made in core (tf::decideOpen, failing closed); only its `target` ever reaches
    // the shell, never the attachment's raw link text, and only through approveOpen().
    const tf::OpenDecision d = tf::decideOpen(a);
    const wxString target = theme::u8(d.target);
    auto refuse = [&] {
        if (d.reason == tf::RefuseReason::Program || d.reason == tf::RefuseReason::FileType) {
            // one line of why; then only Save as... (a copy) and, for a local file, Show in folder
            wxString why = d.reason == tf::RefuseReason::Program ? "Program files and scripts are never opened from a book."
                                                                  : "Only documents and pictures (PDF, images, text, CSV, Office files) are opened from a book.";
            wxString what = theme::u8(a.linked() ? a.link : a.name).Left(300);
            bool folder = !d.folderPath.empty();
            // a program file: Cancel is the default, and a saved copy is marked as from the internet
            const long def = d.reason == tf::RefuseReason::Program ? (folder ? wxCANCEL_DEFAULT : wxNO_DEFAULT) : 0;
            wxMessageDialog dlg(parent, why + "\n\n" + what, "Open attachment", (folder ? wxYES_NO | wxCANCEL : wxYES_NO) | def | wxICON_WARNING);
            if (folder) dlg.SetYesNoCancelLabels(L"&Save as\x2026", "Show in &folder", "Cancel");
            else dlg.SetYesNoLabels(L"&Save as\x2026", "Cancel");
            int r = dlg.ShowModal();
            if (r == wxID_YES) SaveAs(parent, ctx, a);
            else if (folder && r == wxID_NO) showInFolder(theme::u8(d.folderPath));
            status(ctx, "Not opened: " + theme::u8(a.name) + ". " + why);
            return;
        }
        wxString raw = theme::u8(a.link);
        wxMessageDialog dlg(parent, "This kind of link is not opened from a book:\n\n" + raw.Left(500), "Open link", wxYES_NO | wxNO_DEFAULT | wxICON_WARNING);
        dlg.SetYesNoLabels("&Copy link", "Close");
        if (dlg.ShowModal() == wxID_YES && wxTheClipboard->Open()) {
            wxTheClipboard->SetData(new wxTextDataObject(raw));
            wxTheClipboard->Close();
            status(ctx, "Copied the link.");
        }
    };
    switch (d.action) {
        case tf::OpenAction::Refuse:
            refuse();
            return;
        case tf::OpenAction::ConfirmWebUrl:
        case tf::OpenAction::ConfirmMail: {
            auto ok = approveOpen(parent, d);
            if (!ok) return;
            shellOpen(parent, *ok, target);
            status(ctx, "Opened " + target + ".");
            return;
        }
        case tf::OpenAction::ConfirmNetworkFile: {
            // looked at only now that the user asked, after showing exactly where it goes
            auto ok = approveOpen(parent, d);
            if (!ok || linkedFileMissing(ctx, target)) return;
            shellOpen(parent, *ok, target);
            status(ctx, "Opened " + target + ".");
            return;
        }
        case tf::OpenAction::OpenLocalFile: {
            if (target.empty() || linkedFileMissing(ctx, target)) return;
            auto ok = approveOpen(parent, d);
            if (!ok) return;
            shellOpen(parent, *ok, target);
            status(ctx, "Opened " + theme::u8(a.name) + ".");
            return;
        }
        case tf::OpenAction::OpenEmbeddedTemp: {
            auto ok = approveOpen(parent, d);
            if (!ok) return;
            wxString path = materialize(ctx, a);  // %TEMP%\TrackFinance\<hash>\<target>, read-only, marked as from the internet
            if (path.empty() || wxFileName(path).GetFullName() != target) {
                status(ctx, "Could not write a copy to open.");
                wxBell();
                return;
            }
            shellOpen(parent, *ok, path);
            status(ctx, "Opened a copy of " + theme::u8(a.name) + " (the book keeps the original).");
            return;
        }
    }
    refuse();  // an action this code does not know: fail closed
}
#ifdef _MSC_VER
#pragma warning(pop)
#endif

void SaveAs(wxWindow* parent, AppContext& ctx, const tf::Attachment& a) {
    if (a.isUrl()) {
        status(ctx, "A web link has no file to save; Open shows it in the browser.");
        return;
    }
    std::string linkedPath;  // a linked file: copied, streamed; embedded contents: streamed from the book
    if (a.linked()) {
        // the resolved path only; a network location is read only after the user confirms it
        const auto t = tf::resolveLink(a.link);
        if (t.place != tf::LinkPlace::LocalFile && t.place != tf::LinkPlace::NetworkPath) {
            status(ctx, "This kind of link is not read from a book.");
            wxBell();
            return;
        }
        if (t.place == tf::LinkPlace::NetworkPath) {
            wxMessageDialog dlg(parent, "This link points to a network location:\n\n" + theme::u8(t.path) +
                                            "\n\nRead it only if you trust where this book came from.",
                                "Save attachment", wxYES_NO | wxNO_DEFAULT | wxICON_WARNING);
            dlg.SetYesNoLabels("&Read it", "Cancel");
            if (dlg.ShowModal() != wxID_YES) return;
        }
        std::error_code ec;
        if (!std::filesystem::is_regular_file(std::filesystem::path(theme::u8(t.path).ToStdWstring()), ec)) {
            status(ctx, "The linked file is missing: " + theme::u8(a.link));
            wxBell();
            return;
        }
        linkedPath = t.path;
    }
    wxString name = tempCopyName(a);
    wxString ext = wxFileName(name).GetExt();
    wxString lastDir = prefs::Folder("attach_save_dir");
    wxFileDialog dlg(parent, "Save attachment as", lastDir, name,
                     ext.empty() ? wxString("All files (*.*)|*.*") : ext.Upper() + " files (*." + ext + ")|*." + ext + "|All files (*.*)|*.*",
                     wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
    if (dlg.ShowModal() != wxID_OK) return;
    const std::string out = theme::s8(dlg.GetPath());
    std::string note;  // e.g. a file of another account's replaced: it has the folder's permissions now
    bool ok = a.linked() ? tf::copyFileStreamed(linkedPath, out, tf::bookFiles(ctx.ledger->path()), &note)
                         : tf::saveAttachmentTo(*ctx.ledger, a, out, &note).has_value();
    if (!ok) {
        status(ctx, "Could not write " + dlg.GetPath());
        wxBell();
        return;
    }
    // the copy came from a book: Windows checks it as a download (SmartScreen, Protected View)
    const bool marked = markFromInternet(dlg.GetPath());
    prefs::RememberFolderOf("attach_save_dir", dlg.GetPath());
    std::error_code ec;
    auto written = std::filesystem::file_size(std::filesystem::path(dlg.GetPath().ToStdWstring()), ec);
    status(ctx, wxString::Format("Saved %s (%s, identical to the attached file%s).%s", dlg.GetPath(),
                                 theme::u8(tf::formatSize(ec ? 0 : static_cast<int64_t>(written))),
                                 marked ? ", marked as from the internet" : "", note.empty() ? wxString() : "  " + theme::u8(note)));
}

void Remove(AppContext& ctx, const tf::Attachment& a) {
    if (!ConfirmDelete(nullptr, wxString(L"\x201C") + theme::u8(a.name) + L"\x201D", "The attachment is removed from its transaction.")) return;
    ctx.run(tf::makeRemoveAttachment(*ctx.ledger, a.id));
    status(ctx, "Removed " + theme::u8(a.name) + ".  Ctrl+Z puts it back.");
}

bool Replace(wxWindow* parent, AppContext& ctx, const tf::Attachment& a) {
    wxFileDialog dlg(parent, "Replace " + theme::u8(a.name) + " with", pickDir(ctx), "", "All files (*.*)|*.*", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dlg.ShowModal() != wxID_OK) return false;
    rememberPickDir(ctx, dlg.GetPath());
    if (auto sz = wxFileName::GetSize(dlg.GetPath()); sz != wxInvalidSize && sz > wxULongLong(static_cast<unsigned long long>(tf::kMaxEmbedBytes))) {
        status(ctx, wxFileName(dlg.GetPath()).GetFullName() + " is larger than 200 MB; link to it instead.");
        wxBell();
        return false;
    }
    auto bytes = tf::readFileBytes(theme::s8(dlg.GetPath()), tf::kMaxEmbedBytes);
    if (!bytes) {
        status(ctx, "Could not read " + dlg.GetPath());
        return false;
    }
    ctx.run(tf::makeReplaceAttachment(*ctx.ledger, a.id, theme::s8(wxFileName(dlg.GetPath()).GetFullName()), std::move(*bytes)));
    status(ctx, "Replaced " + theme::u8(a.name) + ".  Ctrl+Z puts the previous file back.");
    return true;
}

void SetKind(AppContext& ctx, const tf::Attachment& a, tf::AttachKind k) {
    if (a.kind == k) return;
    tf::Attachment after = a;
    after.kind = k;
    ctx.run(tf::makeUpdateAttachment(*ctx.ledger, after, std::string("Mark as ") + tf::attachKindName(k)));
    status(ctx, theme::u8(a.name) + " is now a " + wxString(tf::attachKindName(k)).Lower() + ".  Ctrl+Z undoes it.");
}

// ---------------------------------------------------------------- viewer card

namespace {

constexpr int kItemH = 78;

// The transaction's attachments: thumbnail, name, type chip, size, where it is kept.
class AttachList : public wxScrolled<wxWindow> {
public:
    AttachList(wxWindow* parent, AppContext& ctx)
        : wxScrolled<wxWindow>(parent, wxID_ANY, wxDefaultPosition, wxSize(312, 300), wxVSCROLL | wxWANTS_CHARS | wxBORDER_NONE), ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetScrollRate(0, 6);
        Bind(wxEVT_PAINT, &AttachList::OnPaint, this);
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int i = At(e.GetPosition());
            if (i >= 0) Select(i);
            else if (SlotRect().Contains(CalcUnscrolledPosition(e.GetPosition())) && onAddSlot) CallAfter([this] { onAddSlot(); });
        });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& e) {
            int i = At(e.GetPosition());
            if (i >= 0 && onActivate) onActivate(i);
        });
        Bind(wxEVT_RIGHT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            int i = At(e.GetPosition());
            if (i >= 0) Select(i);
            if (onMenu) onMenu(ClientToScreen(e.GetPosition()));
        });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            if (ctx_.screenshotMode) return;
            int i = At(e.GetPosition());
            if (i != hover_) {
                hover_ = i;
                Refresh();
            }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) {
            hover_ = -1;
            Refresh();
        });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
            int n = static_cast<int>(items_.size());
            switch (e.GetKeyCode()) {
                case WXK_UP: if (sel_ > 0) Select(sel_ - 1); return;
                case WXK_DOWN: if (sel_ + 1 < n) Select(sel_ + 1); return;
                case WXK_HOME: if (n) Select(0); return;
                case WXK_END: if (n) Select(n - 1); return;
                case WXK_RETURN:
                case WXK_NUMPAD_ENTER:
                    if (!e.HasAnyModifiers() && sel_ >= 0 && onActivate) { onActivate(sel_); return; }
                    break;
                case WXK_DELETE: if (sel_ >= 0 && onDelete) { onDelete(sel_); return; } break;
                case WXK_F2: if (sel_ >= 0 && onRename) { onRename(sel_); return; } break;
                case WXK_WINDOWS_MENU:
                    if (onMenu && sel_ >= 0) { onMenu(ClientToScreen(wxPoint(40, (sel_ + 1) * kItemH - GetViewStart().y * 6))); return; }
                    break;
                default: break;
            }
            e.Skip();
        });
        auto* acc = new SimpleAccessible(this);
        acc->count = [this] { return static_cast<int>(items_.size()); };
        acc->name = [this](int id) {
            if (id == 0) return wxString("Attachments");
            auto& a = items_[id - 1];
            return theme::u8(a.name) + ", " + tf::attachKindName(a.kind) + ", " + TypeLabel(a) +
                   (a.size > 0 ? ", " + theme::u8(tf::formatSize(a.size)) : wxString()) + ", " + Where(a, broken_[id - 1]);
        };
        acc->role = [](int id) { return id == 0 ? wxROLE_SYSTEM_LIST : wxROLE_SYSTEM_LISTITEM; };
        acc->state = [this](int id) {
            long s = 0;
            if (id >= 1) {
                s |= wxACC_STATE_SYSTEM_SELECTABLE;
                if (id - 1 == sel_) s |= wxACC_STATE_SYSTEM_SELECTED | (HasFocus() ? wxACC_STATE_SYSTEM_FOCUSED : 0);
            }
            return s;
        };
        acc->rect = [this](int id) { return wxRect(0, (id - 1) * kItemH - GetViewStart().y * 6, GetClientSize().x, kItemH); };
        acc->focusedChild = [this] { return sel_ + 1; };
        acc->action = [this](int id) { if (id >= 1) Select(id - 1); };
        SetAccessible(acc);
    }
    void Set(std::vector<tf::Attachment> items, tf::Id selectId) {
        items_ = std::move(items);
        broken_.clear();
        for (auto& a : items_) broken_.push_back(a.linked() && !a.isUrl() && tf::linkBroken(a));
        sel_ = items_.empty() ? -1 : 0;
        for (size_t i = 0; i < items_.size(); ++i)
            if (items_[i].id == selectId) sel_ = static_cast<int>(i);
        SetVirtualSize(-1, SlotRect().GetBottom() + 8);
        Refresh();
    }
    void Select(int i) {
        if (i < 0 || i >= static_cast<int>(items_.size())) return;
        sel_ = i;
        int top = GetViewStart().y * 6, h = GetClientSize().y;
        if (i * kItemH < top) Scroll(0, i * kItemH / 6);
        else if ((i + 1) * kItemH > top + h) Scroll(0, ((i + 1) * kItemH - h + 5) / 6);
        Refresh();
        if (onSelect) onSelect(i);
    }
    int Sel() const { return sel_; }
    const tf::Attachment* Selected() const { return sel_ >= 0 && sel_ < static_cast<int>(items_.size()) ? &items_[sel_] : nullptr; }
    bool Broken(int i) const { return i >= 0 && i < static_cast<int>(broken_.size()) && broken_[i]; }
    std::function<void(int)> onSelect, onActivate, onDelete, onRename;
    std::function<void(const wxPoint&)> onMenu;
    std::function<void()> onAddSlot;  // the dashed "drop or add" slot under the items

private:
    wxRect SlotRect() const {
        int w = GetClientSize().x;
        int top = static_cast<int>(items_.size()) * kItemH + (items_.empty() ? 0 : 8);
        return wxRect(2, top, std::max(40, w - 4), items_.empty() ? 150 : 66);
    }
    int At(const wxPoint& p) const {
        int y = CalcUnscrolledPosition(p).y;
        int i = y / kItemH;
        return y >= 0 && i < static_cast<int>(items_.size()) ? i : -1;
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        if (GetClientSize().x < 8 || GetClientSize().y < 8) return;
        DoPrepareDC(dc);
        auto& c = colors();
        dc.SetBackground(wxBrush(c.surface));
        dc.Clear();
        int w = GetClientSize().x;
        for (int i = 0; i < static_cast<int>(items_.size()); ++i) {
            auto& a = items_[i];
            wxRect r(0, i * kItemH, w, kItemH);
            wxRect card(r.x + 2, r.y + 3, r.width - 4, r.height - 6);
            bool sel = i == sel_;
            if (sel) {
                theme::fillRoundRect(dc, card, theme::kRadius + 1, c.rowSelected, HasFocus() && theme::focusRings() ? c.accent : wxColour());
                theme::fillRoundRect(dc, wxRect(card.x, card.y + 10, 3, card.height - 20), 1, c.accent);
            } else if (i == hover_) {
                theme::fillRoundRect(dc, card, theme::kRadius + 1, c.rowHover);
            }
            // thumbnail
            wxRect tb(card.x + 12, card.y + 6, 50, card.height - 12);
            wxImage t = Thumbnail(ctx_, a, wxSize(tb.width, tb.height));
            if (t.IsOk()) {
                int tx = tb.x + (tb.width - t.GetWidth()) / 2, ty = tb.y + (tb.height - t.GetHeight()) / 2;
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(theme::blend(c.border, c.surface, 0.3)));
                dc.DrawRectangle(tx - 1, ty - 1, t.GetWidth() + 2, t.GetHeight() + 2);
                dc.DrawBitmap(wxBitmap(t), tx, ty);
            } else {
                DrawBadge(dc, tb, a);
            }
            int x = tb.GetRight() + 14, right = card.GetRight() - 10;
            dc.SetFont(theme::font(Font::BodyBold));
            dc.SetTextForeground(c.text);
            theme::drawTextEllipsized(dc, theme::u8(a.name), x, card.y + 9, right - x);
            // type chip + size
            dc.SetFont(theme::font(Font::SmallBold));
            wxString kind = tf::attachKindName(a.kind);
            auto ks = dc.GetTextExtent(kind);
            wxColour kc = KindColour(a.kind);
            wxRect chip(x, card.y + 32, ks.x + 14, ks.y + 2);
            theme::fillRoundRect(dc, chip, chip.height / 2, theme::blend(kc, c.surface, 0.86));
            dc.SetTextForeground(kc);
            dc.DrawText(kind, chip.x + 7, chip.y + 1);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(c.textMuted);
            wxString meta = ExtLabel(a) + (a.size > 0 ? wxString(L" \x00B7 ") + theme::u8(tf::formatSize(a.size)) : wxString());
            dc.DrawText(meta, chip.GetRight() + 8, chip.y + 1);
            // where it is kept
            bool br = broken_[i];
            wxString where = Where(a, br);
            int wy = card.y + 52;
            wchar_t g = a.linked() ? (a.isUrl() ? glyph::Globe : (br ? glyph::Warning : glyph::Link)) : glyph::Attach;
            drawGlyph(dc, g, 7.5, br ? c.negative : c.textFaint, x + 5, wy + 8);
            dc.SetFont(theme::font(Font::Small));
            dc.SetTextForeground(br ? c.negative : c.textFaint);
            theme::drawTextEllipsized(dc, where, x + 15, wy, right - x - 15);
        }
        // where more go: drop, paste or click
        wxRect sl = SlotRect();
        dc.SetPen(wxPen(theme::blend(c.accent, c.surface, 0.55), 1, wxPENSTYLE_SHORT_DASH));
        dc.SetBrush(wxBrush(theme::blend(c.accentSoft, c.surface, 0.55)));
        dc.DrawRoundedRectangle(sl, 8);
        int cy = sl.y + sl.height / 2;
        drawGlyph(dc, glyph::Upload, items_.empty() ? 16 : 12, c.accent, sl.x + 30, cy);
        dc.SetFont(theme::font(Font::BodyBold));
        dc.SetTextForeground(c.text);
        dc.DrawText(items_.empty() ? "Drop a receipt here" : "Drop more files here", sl.x + 56, cy - 19);
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText("or paste a screenshot or copied file (Ctrl+V)", sl.x + 56, cy + 1);
    }
    AppContext& ctx_;
    std::vector<tf::Attachment> items_;
    std::vector<bool> broken_;
    int sel_ = -1, hover_ = -1;
};

// The big preview: image fitted (or zoomed and panned), PDF pages, shell thumbnails; an empty
// state that invites dropping or pasting.
class PreviewCanvas : public wxWindow {
public:
    PreviewCanvas(wxWindow* parent, AppContext& ctx)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(740, 520), wxBORDER_NONE | wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE), ctx_(ctx) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(560, 540));
        Bind(wxEVT_PAINT, &PreviewCanvas::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { scaled_ = wxBitmap(); Refresh(); e.Skip(); });
        Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& e) {
            if (e.ControlDown()) {
                Zoom(e.GetWheelRotation() > 0 ? 1.25 : 0.8);
                return;
            }
            if (Scale() * Img().GetHeight() > GetClientSize().y) Pan(0, e.GetWheelRotation() > 0 ? 80 : -80);
            else if (pages_ > 1) Page(e.GetWheelRotation() > 0 ? -1 : 1);
        });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            SetFocus();
            drag_ = e.GetPosition();
            dragging_ = true;
            CaptureMouse();
        });
        Bind(wxEVT_LEFT_UP, [this](wxMouseEvent&) {
            if (dragging_ && HasCapture()) ReleaseMouse();
            dragging_ = false;
        });
        Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) { dragging_ = false; });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            if (!dragging_) return;
            Pan(e.GetX() - drag_.x, e.GetY() - drag_.y);
            drag_ = e.GetPosition();
        });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent&) {
            if (zoom_ == 0) SetZoom(1.0);
            else SetZoom(0);
        });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(); e.Skip(); });
        Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
            switch (e.GetKeyCode()) {
                case '+': case '=': case WXK_ADD: case WXK_NUMPAD_ADD: Zoom(1.25); return;
                case '-': case WXK_SUBTRACT: case WXK_NUMPAD_SUBTRACT: Zoom(0.8); return;
                case '0': case WXK_NUMPAD0: SetZoom(0); return;
                case '1': case WXK_NUMPAD1: SetZoom(1.0); return;
                case WXK_PAGEDOWN: Page(1); return;
                case WXK_PAGEUP: Page(-1); return;
                case WXK_LEFT: Pan(60, 0); return;
                case WXK_RIGHT: Pan(-60, 0); return;
                case WXK_UP: Pan(0, 60); return;
                case WXK_DOWN: Pan(0, -60); return;
                default: e.Skip();
            }
        });
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int) { return a_ ? "Preview of " + theme::u8(a_->name) : wxString("Preview"); };
        acc->role = [](int) { return wxROLE_SYSTEM_GRAPHIC; };
        acc->value = [this](int) { return ZoomText() + (pages_ > 1 ? wxString::Format(", page %d of %d", page_ + 1, pages_) : wxString()); };
        acc->description = [](int) {
            return wxString("+ and - zoom, 0 fits, 1 is actual size, Page Up / Page Down turn pages, arrows move the picture");
        };
        SetAccessible(acc);
    }
    void ShowAttachment(const tf::Attachment* a, bool broken) {
        if (a) a_ = *a;
        else a_.reset();
        broken_ = broken;
        page_ = 0;
        zoom_ = 0;
        off_ = wxPoint();
        Load();
    }
    void SetZoom(double z) {
        zoom_ = z;
        off_ = wxPoint();
        scaled_ = wxBitmap();
        Refresh();
        if (onZoom) onZoom();
    }
    void Zoom(double f) {
        if (!Img().IsOk()) return;
        double z = Scale() * f;
        z = std::clamp(z, 0.1, 8.0);
        zoom_ = z;
        scaled_ = wxBitmap();
        ClampPan();
        Refresh();
        if (onZoom) onZoom();
    }
    void Page(int d) {
        if (pages_ <= 1) return;
        int p = std::clamp(page_ + d, 0, pages_ - 1);
        if (p == page_) return;
        page_ = p;
        off_ = wxPoint();
        Load();
        if (onZoom) onZoom();
    }
    wxString ZoomText() const {
        if (!Img().IsOk()) return {};
        return wxString::Format("%d%%", static_cast<int>(std::lround(Scale() * 100))) + (zoom_ == 0 ? " (fit)" : "");
    }
    int Pages() const { return pages_; }
    int PageNo() const { return page_; }
    const Rendered& Current() const { return r_; }
    std::function<void()> onZoom;
    std::function<void()> onAdd, onPaste, onLink;  // empty-state actions (click on the hints)

private:
    const wxImage& Img() const { return r_.img; }
    double Scale() const {
        if (!Img().IsOk()) return 1;
        if (zoom_ > 0) return zoom_;
        auto sz = GetClientSize();
        double s = std::min((sz.x - 56.0) / Img().GetWidth(), (sz.y - 56.0) / Img().GetHeight());
        return std::clamp(s, 0.05, Img().GetWidth() < 400 && Img().GetHeight() < 400 ? 2.0 : 1.5);
    }
    void Load() {
        scaled_ = wxBitmap();
        r_ = Rendered{};
        pages_ = 0;
        if (a_ && !(a_->linked() && broken_)) {
            wxBusyCursor busy;
            viewedPdfs().insert(cacheKey(ctx_, *a_));  // asked for: thumbnails of it may render too
            r_ = Render(ctx_, *a_, page_);
            pages_ = r_.pages;
        }
        Refresh();
        if (onZoom) onZoom();
    }
    void Pan(int dx, int dy) {
        off_.x += dx;
        off_.y += dy;
        ClampPan();
        Refresh();
    }
    void ClampPan() {
        if (!Img().IsOk()) return;
        auto sz = GetClientSize();
        int w = static_cast<int>(Img().GetWidth() * Scale()), h = static_cast<int>(Img().GetHeight() * Scale());
        int mx = std::max(0, (w - sz.x) / 2 + 28), my = std::max(0, (h - sz.y) / 2 + 28);
        off_.x = std::clamp(off_.x, -mx, mx);
        off_.y = std::clamp(off_.y, -my, my);
    }
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        if (GetClientSize().x < 8 || GetClientSize().y < 8) return;
        auto& c = colors();
        auto sz = GetClientSize();
        wxColour well = theme::blend(c.appBg, c.border, 0.45);
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        theme::fillRoundRect(dc, wxRect(0, 0, sz.x, sz.y), theme::kRadius + 2, well, HasFocus() && theme::focusRings() ? c.accent : c.border);
        if (!a_) {
            DrawEmpty(dc, sz);
            return;
        }
        if (!Img().IsOk()) {
            // nothing to draw: a big badge and what we know
            wxRect br(sz.x / 2 - 60, sz.y / 2 - 110, 120, 150);
            DrawBadge(dc, br, *a_);
            dc.SetFont(theme::font(Font::BodyBold));
            dc.SetTextForeground(broken_ ? c.negative : c.text);
            wxString t = a_->isUrl() ? wxString("Web link")
                         : tf::linkUnchecked(*a_) ? wxString("Network location, not checked: Open checks it")
                         : broken_ ? wxString("The linked file is missing")
                                   : wxString("No preview for this file type");
            auto ts = dc.GetTextExtent(t);
            dc.DrawText(t, (sz.x - ts.x) / 2, br.GetBottom() + 18);
            dc.SetFont(theme::font(Font::Body));
            dc.SetTextForeground(c.textMuted);
            wxString s = a_->linked() ? theme::u8(a_->link) : wxString("Open shows it in its app.");
            if (broken_) s = theme::u8(a_->link) + "\nMoved or renamed? Replace it, or link it again.";
            if (a_->isUrl()) s = theme::u8(a_->link) + "\nOpen shows it in your browser.";
            int y = br.GetBottom() + 44;
            for (auto& line : wxSplit(s, '\n')) {
                wxString el = wxControl::Ellipsize(line, dc, wxELLIPSIZE_MIDDLE, sz.x - 60);
                auto ls = dc.GetTextExtent(el);
                dc.DrawText(el, (sz.x - ls.x) / 2, y);
                y += ls.y + 4;
            }
            return;
        }
        double s = Scale();
        int w = std::max(1, static_cast<int>(std::lround(Img().GetWidth() * s)));
        int h = std::max(1, static_cast<int>(std::lround(Img().GetHeight() * s)));
        if (!scaled_.IsOk() || scaled_.GetWidth() != w || scaled_.GetHeight() != h)
            scaled_ = wxBitmap(flatten(w == Img().GetWidth() ? Img() : Img().Scale(w, h, wxIMAGE_QUALITY_HIGH), c.surface));
        int x = (sz.x - w) / 2 + off_.x, y = (sz.y - h) / 2 + off_.y;
        dc.SetClippingRegion(1, 1, sz.x - 2, sz.y - 2);
        // soft shadow
        {
            std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::CreateFromUnknownDC(dc));
            if (gc) {
                gc->SetPen(*wxTRANSPARENT_PEN);
                for (int k = 6; k >= 1; --k) {
                    gc->SetBrush(wxBrush(wxColour(20, 24, 40, 7)));
                    gc->DrawRoundedRectangle(x - k, y - k + 3, w + 2 * k, h + 2 * k, k + 1);
                }
            }
        }
        dc.DrawBitmap(scaled_, x, y);
        dc.DestroyClippingRegion();
        // page / source pill
        wxString pill;
        if (pages_ > 1) pill = wxString::Format("Page %d of %d   PgUp / PgDn", page_ + 1, pages_);
        else if (pages_ == 1) pill = "1 page";
        if (r_.fromShell) pill = pill.empty() ? wxString("Windows preview") : pill + wxString(L"  \x00B7  Windows preview");
        if (!pill.empty()) {
            dc.SetFont(theme::font(Font::Small));
            auto ps = dc.GetTextExtent(pill);
            wxRect pr((sz.x - ps.x) / 2 - 12, sz.y - ps.y - 22, ps.x + 24, ps.y + 10);
            theme::fillRoundRect(dc, pr, pr.height / 2, wxColour(0x2A, 0x30, 0x40));
            dc.SetTextForeground(*wxWHITE);
            dc.DrawText(pill, pr.x + 12, pr.y + 5);
        }
    }
    void DrawEmpty(wxDC& dc, wxSize sz) {
        auto& c = colors();
        wxRect box(36, 36, sz.x - 72, sz.y - 72);
        // dashed drop zone
        dc.SetPen(wxPen(theme::blend(c.accent, c.surface, 0.45), 2, wxPENSTYLE_SHORT_DASH));
        dc.SetBrush(wxBrush(theme::blend(c.accentSoft, c.surface, 0.5)));
        dc.DrawRoundedRectangle(box, 12);
        int cy = box.y + box.height / 2;
        theme::fillRoundRect(dc, wxRect(sz.x / 2 - 34, cy - 110, 68, 68), 34, c.surface, theme::blend(c.accent, c.surface, 0.6));
        drawGlyph(dc, glyph::Attach, 20, c.accent, sz.x / 2, cy - 76);
        dc.SetFont(theme::fontOf(14, wxFONTWEIGHT_SEMIBOLD));
        dc.SetTextForeground(c.text);
        wxString t = "No receipt attached yet";
        auto ts = dc.GetTextExtent(t);
        dc.DrawText(t, (sz.x - ts.x) / 2, cy - 22);
        dc.SetFont(theme::font(Font::Body));
        dc.SetTextForeground(c.textMuted);
        for (auto [i, line] : {std::pair<int, const wchar_t*>{0, L"Drop receipts, invoices or statements here,"},
                               {1, L"paste a screenshot or a copied file (Ctrl+V), or use Add files (Insert)."}}) {
            wxString s(line);
            auto ls = dc.GetTextExtent(s);
            dc.DrawText(s, (sz.x - ls.x) / 2, cy + 14 + i * (ls.y + 4));
        }
    }
    AppContext& ctx_;
    std::optional<tf::Attachment> a_;
    bool broken_ = false;
    Rendered r_;
    wxBitmap scaled_;
    double zoom_ = 0;  // 0 = fit
    wxPoint off_, drag_;
    bool dragging_ = false;
    int page_ = 0, pages_ = 0;
};

// Labeled facts under the preview: TYPE  PNG image | SIZE  11.9 KB | ...
class FactsStrip : public wxWindow {
public:
    explicit FactsStrip(wxWindow* parent) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, 44)) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(-1, 44));
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
            wxAutoBufferedPaintDC dc(this);
            auto& c = colors();
            dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
            dc.Clear();
            auto sz = GetClientSize();
            if (sz.x < 8) return;
            int x = 0;
            for (size_t i = 0; i < facts_.size(); ++i) {
                dc.SetFont(theme::font(Font::Small));
                int lw = dc.GetTextExtent(facts_[i].first).x;
                dc.SetFont(theme::font(Font::Body));
                int vw = dc.GetTextExtent(facts_[i].second).x;
                int w = std::max(lw, vw);
                bool last = i + 1 == facts_.size();
                if (last || x + w > sz.x) w = std::max(40, sz.x - x);
                if (i > 0) {
                    dc.SetPen(wxPen(c.border));
                    dc.DrawLine(x - 14, 4, x - 14, sz.y - 4);
                }
                dc.SetFont(theme::font(Font::Small));
                dc.SetTextForeground(c.textMuted);
                dc.DrawText(facts_[i].first, x, 2);
                dc.SetFont(theme::font(Font::Body));
                dc.SetTextForeground(static_cast<int>(i) == red_ ? c.negative : c.text);
                theme::drawTextEllipsized(dc, facts_[i].second, x, 20, w);
                x += w + 28;
                if (x >= sz.x) break;
            }
        });
        auto* acc = new SimpleAccessible(this);
        acc->name = [this](int) {
            wxString s;
            for (auto& f : facts_) s += (s.empty() ? "" : ", ") + f.first + " " + f.second;
            return s;
        };
        acc->role = [](int) { return wxROLE_SYSTEM_STATICTEXT; };
        SetAccessible(acc);
    }
    void Set(std::vector<std::pair<wxString, wxString>> f, int red = -1) {
        facts_ = std::move(f);
        red_ = red;
        Refresh();
    }
    bool AcceptsFocus() const override { return false; }

private:
    std::vector<std::pair<wxString, wxString>> facts_;
    int red_ = -1;
};

// Keyboard reminders under the list, as small key caps.
class KeyHints : public wxWindow {
public:
    explicit KeyHints(wxWindow* parent) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxSize(312, 104)) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(312, 104));
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
            wxAutoBufferedPaintDC dc(this);
            auto& c = colors();
            dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
            dc.Clear();
            if (GetClientSize().x < 8) return;
            dc.SetFont(theme::font(Font::SmallBold));
            dc.SetTextForeground(c.textMuted);
            dc.DrawText("KEYBOARD", 2, 0);
            static const wchar_t* keys[][2] = {{L"Ctrl+V", L"paste"},  {L"Insert", L"add files"}, {L"Enter", L"open"},
                                               {L"F2", L"rename"},     {L"Del", L"remove"},       {L"Ctrl+Z", L"undo"},
                                               {L"+ / \x2212", L"zoom"}, {L"PgDn", L"next page"},  {L"Ctrl+S", L"save as"}};
            const int colW = 104;
            for (int i = 0; i < 9; ++i) {
                int x = 2 + (i % 3) * colW, y = 22 + (i / 3) * 27;
                dc.SetFont(theme::font(Font::Small));
                wxString k(keys[i][0]);
                auto ks = dc.GetTextExtent(k);
                wxRect cap(x, y, ks.x + 10, ks.y + 4);
                theme::fillRoundRect(dc, cap, 4, c.surfaceAlt, c.border);
                dc.SetTextForeground(c.text);
                dc.DrawText(k, cap.x + 5, cap.y + 2);
                dc.SetTextForeground(c.textMuted);
                dc.DrawText(wxString(keys[i][1]), cap.GetRight() + 6, cap.y + 2);
            }
        });
    }
    bool AcceptsFocus() const override { return false; }
};

class DropFiles : public wxFileDropTarget {
public:
    explicit DropFiles(std::function<void(const wxArrayString&)> f) : f_(std::move(f)) {}
    bool OnDropFiles(wxCoord, wxCoord, const wxArrayString& files) override {
        if (f_) f_(files);
        return true;
    }

private:
    std::function<void(const wxArrayString&)> f_;
};

class ViewerCard : public ModalCard {
public:
    ViewerCard(wxWindow* parent, AppContext& ctx, tf::Id txnId, tf::Id select)
        : ModalCard(parent, "Attachments", {}, 1200), ctx_(ctx), txn_(txnId) {
        auto& c = colors();
        auto* B = Body();
        auto t = ctx_.ledger->transaction(txnId);
        SetHeading(t ? theme::u8(t->payee.empty() ? std::string("Transaction") : t->payee) : wxString("Attachments"), TxnLine(ctx_, txnId));
        auto* row = new wxBoxSizer(wxHORIZONTAL);

        // left: the list, then how to add more
        auto* left = new wxBoxSizer(wxVERTICAL);
        listHead_ = B->AddLabel({}, true);
        listHead_->SetFont(theme::font(Font::SmallBold));
        left->Add(listHead_, 0, wxBOTTOM, 6);
        list_ = new AttachList(B, ctx_);
        list_->SetMinSize(wxSize(312, 330));
        left->Add(list_, 1, wxEXPAND);
        left->Add(new KeyHints(B), 0, wxEXPAND | wxTOP, 12);
        auto* addRow = new wxBoxSizer(wxHORIZONTAL);
        auto* add = new FlatButton(B, L"Add files\x2026", ButtonStyle::Secondary);
        add->SetAccessibleName("Add files (Insert or Ctrl+O)");
        add->SetToolTip("Choose receipts, invoices or statements to keep in the book (Insert)");
        add->onClick = [this] { DoAdd(); };
        auto* paste = new FlatButton(B, "Paste", ButtonStyle::Ghost);
        paste->SetAccessibleName("Paste from the clipboard (Ctrl+V)");
        paste->SetToolTip("Attach a copied file or image (Ctrl+V)");
        paste->onClick = [this] { DoPaste(); };
        auto* link = new FlatButton(B, L"Link\x2026", ButtonStyle::Ghost);
        link->SetAccessibleName("Link to a file or web address (Ctrl+L)");
        link->SetToolTip("Keep only a path or web address instead of a copy (Ctrl+L)");
        link->onClick = [this] { DoLink(); };
        addRow->Add(add, 0);
        addRow->Add(paste, 0, wxLEFT, 6);
        addRow->Add(link, 0, wxLEFT, 2);
        left->Add(addRow, 0, wxTOP, 10);
        row->Add(left, 0, wxEXPAND);

        // right: name + type + zoom, the preview, actions, details
        auto* right = new wxBoxSizer(wxVERTICAL);
        auto* top = new wxBoxSizer(wxHORIZONTAL);
        name_ = B->AddLabel({});
        name_->SetFont(theme::fontOf(12, wxFONTWEIGHT_SEMIBOLD));
        top->Add(name_, 1, wxALIGN_CENTER_VERTICAL);
        typeL_ = B->AddLabel("&Type", true);
        top->Add(typeL_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
        kind_ = new PickerBox(B, "Type");
        std::vector<wxString> kinds;
        for (int i = 0; i < tf::kAttachKindCount; ++i) kinds.push_back(tf::attachKindName(static_cast<tf::AttachKind>(i)));
        kind_->SetItems(kinds, 0);
        kind_->SetMinSize(wxSize(150, 34));
        kind_->onChange = [this](int i) {
            if (auto* a = list_->Selected()) SetKind(ctx_, *a, static_cast<tf::AttachKind>(i));
        };
        top->Add(kind_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 16);
        zoomOut_ = new FlatButton(B, wxString(L"\x2212"), ButtonStyle::Secondary);
        zoomOut_->SetAccessibleName("Zoom out (-)");
        zoomOut_->onClick = [this] { canvas_->Zoom(0.8); };
        zoomTxt_ = B->AddLabel("100%", true);
        zoomTxt_->SetMinSize(wxSize(78, -1));
        zoomTxt_->SetWindowStyle(wxALIGN_CENTER_HORIZONTAL | wxST_NO_AUTORESIZE);
        zoomIn_ = new FlatButton(B, "+", ButtonStyle::Secondary);
        zoomIn_->SetAccessibleName("Zoom in (+)");
        zoomIn_->onClick = [this] { canvas_->Zoom(1.25); };
        fit_ = new FlatButton(B, "Fit", ButtonStyle::Ghost);
        fit_->SetAccessibleName("Fit to the window (0)");
        fit_->onClick = [this] { canvas_->SetZoom(0); };
        actual_ = new FlatButton(B, "100%", ButtonStyle::Ghost);
        actual_->SetAccessibleName("Actual size (1)");
        actual_->onClick = [this] { canvas_->SetZoom(1.0); };
        top->Add(zoomOut_, 0, wxALIGN_CENTER_VERTICAL);
        top->Add(zoomTxt_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, 4);
        top->Add(zoomIn_, 0, wxALIGN_CENTER_VERTICAL);
        top->Add(fit_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 6);
        top->Add(actual_, 0, wxALIGN_CENTER_VERTICAL);
        right->Add(top, 0, wxEXPAND | wxBOTTOM, 10);
        canvas_ = new PreviewCanvas(B, ctx_);
        canvas_->onZoom = [this] { SyncZoom(); };
        right->Add(canvas_, 1, wxEXPAND);
        auto* acts = new wxBoxSizer(wxHORIZONTAL);
        open_ = new FlatButton(B, "Open", ButtonStyle::Secondary);
        open_->SetAccessibleName("Open in its app (Enter)");
        open_->SetToolTip("Open in the default app (Enter). An attached file opens as a copy.");
        open_->onClick = [this] { if (auto* a = list_->Selected()) Open(this, ctx_, *a); };
        save_ = new FlatButton(B, L"Save as\x2026", ButtonStyle::Secondary);
        save_->SetAccessibleName("Save a copy as (Ctrl+S)");
        save_->onClick = [this] { if (auto* a = list_->Selected()) SaveAs(this, ctx_, *a); };
        replace_ = new FlatButton(B, L"Replace\x2026", ButtonStyle::Ghost);
        replace_->SetAccessibleName("Replace with another file");
        replace_->onClick = [this] { DoReplace(); };
        rename_ = new FlatButton(B, L"Rename\x2026", ButtonStyle::Ghost);
        rename_->SetAccessibleName("Rename (F2)");
        rename_->onClick = [this] { DoRename(); };
        remove_ = new FlatButton(B, "Remove", ButtonStyle::Danger);
        remove_->SetAccessibleName("Remove the attachment (Delete); Ctrl+Z puts it back");
        remove_->onClick = [this] { DoRemove(); };
        acts->Add(open_, 0);
        acts->Add(save_, 0, wxLEFT, 8);
        acts->Add(replace_, 0, wxLEFT, 8);
        acts->Add(rename_, 0, wxLEFT, 2);
        acts->AddStretchSpacer(1);
        acts->Add(remove_, 0);
        right->Add(acts, 0, wxEXPAND | wxTOP, 12);
        facts_ = new FactsStrip(B);
        right->Add(facts_, 0, wxEXPAND | wxTOP, 14);
        row->Add(right, 1, wxEXPAND | wxLEFT, 24);
        Content()->Add(row, 1, wxEXPAND);

        total_ = B->AddNote({}, c.textMuted);
        total_->SetFont(theme::font(Font::Body));
        FooterLeft()->Add(total_, 0, wxALIGN_CENTER_VERTICAL);
        auto* done = new FlatButton(B, "Done", ButtonStyle::Primary);
        done->onClick = [this] { Accept(); };
        FooterRight()->Add(done, 0);
        onAccept = [this] { Accept(); };

        list_->onSelect = [this](int) { ShowSelected(); };
        list_->onActivate = [this](int) { if (auto* a = list_->Selected()) Open(this, ctx_, *a); };
        list_->onDelete = [this](int) { DoRemove(); };
        list_->onRename = [this](int) { DoRename(); };
        list_->onMenu = [this](const wxPoint& p) { Menu(p); };
        list_->onAddSlot = [this] { DoAdd(); };
        auto drop = [this](const wxArrayString& files) {
            CallAfter([this, files] {
                auto ids = AddPaths(ctx_, txn_, files);
                Reload(ids.empty() ? tf::kNoId : ids.front());
            });
        };
        for (wxWindow* w : std::initializer_list<wxWindow*>{B, list_, canvas_}) w->SetDropTarget(new DropFiles(drop));
        Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
            int k = e.GetKeyCode();
            bool ctrl = e.GetModifiers() == wxMOD_CONTROL, ctrlShift = e.GetModifiers() == (wxMOD_CONTROL | wxMOD_SHIFT);
            bool inText = dynamic_cast<wxTextCtrl*>(FindFocus()) != nullptr;
            if (!inText) {
                if ((ctrl || ctrlShift) && k == 'V') { DoPaste(); return; }
                if ((ctrl && k == 'O') || (k == WXK_INSERT && !e.HasAnyModifiers())) { DoAdd(); return; }
                if (ctrl && k == 'L') { DoLink(); return; }
                if (ctrl && k == 'S') { if (auto* a = list_->Selected()) SaveAs(this, ctx_, *a); return; }
                if (ctrl && k == 'Z') { Undo(); return; }
                if ((ctrl && k == 'Y') || (ctrlShift && k == 'Z')) { Redo(); return; }
                if (k == WXK_F2 && !e.HasAnyModifiers()) { DoRename(); return; }
            }
            e.Skip();
        });
        Reload(select);
        initialFocus = list_;
        Finish();
    }

    // screenshots: a fixed zoom-to-fit and no focus ring on the list
    void ForShot() { canvas_->SetZoom(0); }

private:
    void Reload(tf::Id select) {
        if (!ctx_.ledger->transaction(txn_)) {
            Cancel();  // the transaction is gone (undo of its creation)
            return;
        }
        auto items = tf::attachmentsFor(*ctx_.ledger, txn_);
        if (select == tf::kNoId)
            if (auto* a = list_->Selected()) select = a->id;
        int n = static_cast<int>(items.size());
        list_->Set(std::move(items), select);
        listHead_->SetLabel(n == 0 ? wxString("NO ATTACHMENTS") : wxString::Format("%d %s", n, n == 1 ? "ATTACHMENT" : "ATTACHMENTS"));
        // footer: this transaction, and what the whole book holds
        auto st = tf::attachmentStats(*ctx_.ledger);
        int64_t here = 0;
        for (auto& a : tf::attachmentsFor(*ctx_.ledger, txn_))
            if (!a.linked()) here += a.size;
        wxString dot = wxString(L"  \x00B7  ");
        total_->SetLabel((n ? withCount(n, "attachment", "attachments") + (here ? ", " + theme::u8(tf::formatSize(here)) + " in this book" : wxString())
                            : wxString("Nothing attached yet")) +
                         dot + "The book holds " + theme::u8(tf::formatSize(st.storedBytes)) + " of attachments in all");
        ShowSelected();
        Body()->Layout();
    }
    void ShowSelected() {
        const tf::Attachment* a = list_->Selected();
        bool broken = a && list_->Broken(list_->Sel());
        canvas_->ShowAttachment(a, broken);
        bool has = a != nullptr;
        for (auto* b : {open_, save_, replace_, rename_, remove_}) b->SetEnabledLook(has);
        for (auto* b : {zoomOut_, zoomIn_, fit_, actual_}) b->SetEnabledLook(has && canvas_->Current().img.IsOk());
        kind_->Show(has);
        typeL_->Show(has);
        if (a) {
            kind_->SetSelection(static_cast<int>(a->kind));
            name_->SetLabel(wxControl::EscapeMnemonics(theme::u8(a->name)));
            std::vector<std::pair<wxString, wxString>> f;
            int red = -1;
            f.push_back({"TYPE", TypeLabel(*a)});
            const auto& cur = canvas_->Current();
            if (cur.img.IsOk() && !cur.fromShell && tf::isImageMime(a->mime))
                f.push_back({"DIMENSIONS", wxString::Format(L"%d \x00D7 %d", cur.img.GetWidth(), cur.img.GetHeight())});
            if (canvas_->Pages() > 0) f.push_back({"PAGES", wxString::Format("%d", canvas_->Pages())});
            if (a->size > 0) f.push_back({"SIZE", theme::u8(tf::formatSize(a->size))});
            if (!a->linked()) {
                f.push_back({"KEPT", "In this book"});
            } else {
                f.push_back({"KEPT", a->isUrl() ? wxString("Web link") : tf::linkUnchecked(*a) ? wxString("Network location, not checked") : broken ? wxString("Missing file") : wxString("Linked file")});
                if (broken) red = static_cast<int>(f.size()) - 1;
            }
            if (a->added) f.push_back({"ADDED", theme::date(tf::Date(a->added))});
            if (a->linked()) f.push_back({broken ? "WAS AT" : "LINK", theme::u8(a->link)});
            else if (!a->sha256.empty()) f.push_back({"SHA-256", theme::u8(a->sha256.substr(0, 16)) + wxString(L"\x2026")});
            facts_->Set(std::move(f), red);
            open_->SetLabelText(a->isUrl() ? "Open in browser" : "Open");
        } else {
            name_->SetLabel("Add a receipt");
            facts_->Set({{"KEEPS", "Images, PDFs, any file"}, {"WHERE", "Inside the book: one file to back up, identical files stored once"}});
        }
        SyncZoom();
        Body()->Layout();
        Refresh();
    }
    void SyncZoom() {
        zoomTxt_->SetLabel(canvas_->ZoomText().BeforeFirst(' '));
        bool img = canvas_->Current().img.IsOk() && list_->Selected();
        for (auto* b : {zoomOut_, zoomIn_, fit_, actual_}) b->SetEnabledLook(img);
        zoomTxt_->Show(img);
    }
    void Menu(const wxPoint& screen) {
        auto* a = list_->Selected();
        if (!a) return;
        tf::Attachment cur = *a;
        enum { kOpen = 1, kSave, kRename, kReplace, kRemove, kKind0 };
        wxMenu m;
        m.Append(kOpen, cur.isUrl() ? "&Open in browser\tEnter" : "&Open\tEnter");
        m.Append(kSave, L"&Save as\x2026\tCtrl+S");
        m.Append(kRename, L"Re&name\x2026\tF2");
        m.Append(kReplace, L"Re&place\x2026");
        auto* kinds = new wxMenu;
        for (int i = 0; i < tf::kAttachKindCount; ++i) {
            kinds->AppendRadioItem(kKind0 + i, tf::attachKindName(static_cast<tf::AttachKind>(i)));
            if (i == static_cast<int>(cur.kind)) kinds->Check(kKind0 + i, true);
        }
        m.AppendSubMenu(kinds, "&Type");
        m.AppendSeparator();
        m.Append(kRemove, "&Remove\tDel");
        int ch = GetPopupMenuSelectionFromUser(m, ScreenToClient(screen));
        if (ch == kOpen) Open(this, ctx_, cur);
        else if (ch == kSave) SaveAs(this, ctx_, cur);
        else if (ch == kRename) DoRename();
        else if (ch == kReplace) DoReplace();
        else if (ch == kRemove) DoRemove();
        else if (ch >= kKind0 && ch < kKind0 + tf::kAttachKindCount) {
            SetKind(ctx_, cur, static_cast<tf::AttachKind>(ch - kKind0));
            Reload(cur.id);
        }
    }
    void DoAdd() {
        auto ids = AddFiles(this, ctx_, txn_);
        Reload(ids.empty() ? tf::kNoId : ids.front());
    }
    void DoPaste() {
        auto ids = Paste(ctx_, txn_);
        Reload(ids.empty() ? tf::kNoId : ids.front());
    }
    void DoLink() {
        auto ids = LinkTo(this, ctx_, txn_);
        Reload(ids.empty() ? tf::kNoId : ids.front());
    }
    void DoRename() {
        if (auto* a = list_->Selected()) {
            tf::Attachment cur = *a;
            Rename(this, ctx_, cur);
            Reload(cur.id);
        }
    }
    void DoReplace() {
        if (auto* a = list_->Selected()) {
            tf::Attachment cur = *a;
            Replace(this, ctx_, cur);
            Reload(cur.id);
        }
    }
    void DoRemove() {
        auto* a = list_->Selected();
        if (!a) return;
        tf::Attachment cur = *a;
        int i = list_->Sel();
        Remove(ctx_, cur);
        auto items = tf::attachmentsFor(*ctx_.ledger, txn_);
        tf::Id next = items.empty() ? tf::kNoId : items[std::min<size_t>(static_cast<size_t>(i), items.size() - 1)].id;
        Reload(next);
        list_->SetFocus();
    }
    void Undo() {
        if (!ctx_.cmds->canUndo()) return;
        wxString lbl = theme::u8(ctx_.cmds->undoLabel());
        ctx_.cmds->undo();
        status(ctx_, wxString::Format(L"Undid \x201C%s\x201D.  Ctrl+Y redoes it.", lbl));
        Reload(tf::kNoId);
    }
    void Redo() {
        if (!ctx_.cmds->canRedo()) return;
        wxString lbl = theme::u8(ctx_.cmds->redoLabel());
        ctx_.cmds->redo();
        status(ctx_, wxString::Format(L"Redid \x201C%s\x201D.  Ctrl+Z undoes it.", lbl));
        Reload(tf::kNoId);
    }

    AppContext& ctx_;
    tf::Id txn_;
    wxStaticText* listHead_;
    AttachList* list_;
    wxStaticText* name_;
    wxStaticText* typeL_;
    PickerBox* kind_;
    FlatButton *zoomOut_, *zoomIn_, *fit_, *actual_;
    wxStaticText* zoomTxt_;
    PreviewCanvas* canvas_;
    FlatButton *open_, *save_, *replace_, *rename_, *remove_;
    FactsStrip* facts_;
    wxStaticText* total_;
};
}  // namespace

void ShowViewer(wxWindow* parent, AppContext& ctx, tf::Id txnId, tf::Id select) {
    if (!ctx.ledger->transaction(txnId)) return;
    ViewerCard card(parent, ctx, txnId, select);
    card.RunModal();
}

void Attachments(wxWindow* parent, AppContext& ctx, tf::Id txnId) {
    if (!ctx.ledger->transaction(txnId)) {
        status(ctx, "Select a transaction first (its paperclip, or Ctrl+Shift+A, shows or adds attachments).");
        return;
    }
    if (tf::attachmentsFor(*ctx.ledger, txnId).empty()) {
        AddFiles(parent, ctx, txnId);
        return;
    }
    ShowViewer(parent, ctx, txnId);
}

// ---------------------------------------------------------------- hover card

namespace {
HoverCard* g_shownHover = nullptr;
constexpr int kHoverW = 300;
}

HoverCard::HoverCard(wxWindow* parent, AppContext& ctx) : wxPopupWindow(parent, wxBORDER_NONE), ctx_(ctx) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, &HoverCard::OnPaint, this);
    Bind(wxEVT_SHOW, [this](wxShowEvent& e) {
        if (e.IsShown()) g_shownHover = this;
        else if (g_shownHover == this) g_shownHover = nullptr;
        e.Skip();
    });
}

wxWindow* HoverCard::Shown() { return g_shownHover && g_shownHover->IsShown() ? g_shownHover : nullptr; }

void HoverCard::ShowFor(tf::Id txnId, const wxRect& anchor) {
    txn_ = txnId;
    list_ = tf::attachmentsFor(*ctx_.ledger, txnId);
    broken_.clear();
    for (auto& a : list_) broken_.push_back(a.linked() && !a.isUrl() && tf::linkBroken(a));
    if (list_.empty()) {
        Hide();
        return;
    }
    thumb_ = wxImage();
    for (auto& a : list_) {
        thumb_ = Thumbnail(ctx_, a, wxSize(kHoverW - 32, 300));
        if (thumb_.IsOk()) break;
    }
    if (auto t = ctx_.ledger->transaction(txnId)) {
        line_ = theme::u8(t->payee) + wxString(L"  \x00B7  ") + theme::date(t->date);
        for (auto& sp : t->splits)
            if (auto* a = ctx_.ledger->account(sp.accountId); a && (a->type == tf::AccountType::Asset || a->type == tf::AccountType::Liability)) {
                line_ += wxString(L"  \x00B7  ") + theme::money(t->amountFor(sp.accountId));
                break;
            }
    }
    int rows = static_cast<int>(std::min<size_t>(list_.size(), 4));
    int h = 16 + 22 + (thumb_.IsOk() ? thumb_.GetHeight() + 14 : 0) + rows * 26 + (list_.size() > 4 ? 22 : 0) + 34;
    SetSize(kHoverW, h);
    // to the left of the paperclip, top aligned with the row; flipped when there is no room
    int x = anchor.x - kHoverW - 8;
    if (x < 0) x = anchor.GetRight() + 8;
    int y = anchor.y - 8;
    wxRect screen = wxGetClientDisplayRect();
    if (y + h > screen.GetBottom()) y = std::max(screen.y, anchor.GetBottom() - h + 8);
    Move(x, y);
    Refresh();
    Show();
}

void HoverCard::OnPaint(wxPaintEvent&) {
    wxAutoBufferedPaintDC dc(this);
    if (GetClientSize().x < 8 || GetClientSize().y < 8) return;
    auto& c = colors();
    auto sz = GetClientSize();
    dc.SetBackground(wxBrush(c.surface));
    dc.Clear();
    dc.SetPen(wxPen(c.borderStrong));
    dc.SetBrush(*wxTRANSPARENT_BRUSH);
    dc.DrawRectangle(0, 0, sz.x, sz.y);
    int y = 14;
    dc.SetFont(theme::font(Font::SmallBold));
    dc.SetTextForeground(c.textMuted);
    theme::drawTextEllipsized(dc, line_, 16, y, sz.x - 32);
    y += 24;
    if (thumb_.IsOk()) {
        int x = (sz.x - thumb_.GetWidth()) / 2;
        dc.SetPen(wxPen(c.border));
        dc.SetBrush(*wxTRANSPARENT_BRUSH);
        dc.DrawRectangle(x - 1, y - 1, thumb_.GetWidth() + 2, thumb_.GetHeight() + 2);
        dc.DrawBitmap(wxBitmap(thumb_), x, y);
        y += thumb_.GetHeight() + 14;
    }
    for (size_t i = 0; i < list_.size() && i < 4; ++i) {
        auto& a = list_[i];
        DrawBadge(dc, wxRect(16, y + 1, 16, 20), a);
        dc.SetFont(theme::font(Font::Body));
        dc.SetTextForeground(broken_[i] ? c.negative : c.text);
        wxString right = broken_[i] ? wxString("missing") : a.size > 0 ? theme::u8(tf::formatSize(a.size)) : wxString(tf::attachKindName(a.kind));
        dc.SetFont(theme::font(Font::Small));
        int rw = dc.GetTextExtent(right).x;
        dc.SetTextForeground(broken_[i] ? c.negative : c.textMuted);
        dc.DrawText(right, sz.x - 16 - rw, y + 3);
        dc.SetFont(theme::font(Font::Body));
        dc.SetTextForeground(broken_[i] ? c.negative : c.text);
        theme::drawTextEllipsized(dc, theme::u8(a.name), 40, y + 1, sz.x - 40 - 16 - rw - 8);
        y += 26;
    }
    if (list_.size() > 4) {
        dc.SetFont(theme::font(Font::Small));
        dc.SetTextForeground(c.textMuted);
        dc.DrawText(wxString::Format("and %d more", static_cast<int>(list_.size() - 4)), 40, y);
        y += 22;
    }
    dc.SetPen(wxPen(c.border));
    dc.DrawLine(1, sz.y - 32, sz.x - 1, sz.y - 32);
    dc.SetFont(theme::font(Font::Small));
    dc.SetTextForeground(c.textFaint);
    dc.DrawText(wxString(L"Click to open  \x00B7  drop files to add more"), 16, sz.y - 24);
}

// ---------------------------------------------------------------- screenshots

wxWindow* ShowForShot(wxWindow* frame, AppContext& ctx, const std::string& which) {
    (void)which;
    auto st = ctx.ledger->db().prepare(
        "SELECT t.id FROM transactions t JOIN payees p ON p.id=t.payee_id WHERE p.name='Walgreens' AND t.date=20260908");
    if (!st.step()) return nullptr;
    tf::Id txn = st.i64(0);
    auto* card = new ViewerCard(frame, ctx, txn, tf::kNoId);
    card->ForShot();
    card->ShowStatic();
    return card;
}

}  // namespace attachui
