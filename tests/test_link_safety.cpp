// Links stored in a book are untrusted (books are shared): what "Open" may do with them.
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>

#include "Attachments.h"
#include "Quotes.h"

using namespace tf;

namespace {
OpenDecision openLink(const std::string& link) {
    Attachment a;
    a.blobId = kNoId;
    a.link = link;
    a.name = baseName(link);
    return decideOpen(a);
}
OpenDecision openEmbedded(const std::string& name, const std::string& orig = "") {
    Attachment a;
    a.blobId = 7;
    a.name = name;
    a.origName = orig;
    return decideOpen(a);
}
void checkRefused(const std::string& link, RefuseReason why) {
    INFO(link);
    auto d = openLink(link);
    CHECK(d.action == OpenAction::Refuse);
    CHECK(d.reason == why);
    CHECK(d.target.empty());
}
}  // namespace

TEST_CASE("decideOpen: local, network, web, mail and embedded targets") {
    auto d = openLink("file:///C:/Receipts/a%20b.pdf");
    CHECK(d.action == OpenAction::OpenLocalFile);
    CHECK(d.target == R"(C:\Receipts\a b.pdf)");
    d = openLink("C:/Receipts/a.pdf");
    CHECK(d.action == OpenAction::OpenLocalFile);
    CHECK(d.target == R"(C:\Receipts\a.pdf)");
    d = openLink("file://localhost/C:/a.pdf");
    CHECK(d.action == OpenAction::OpenLocalFile);
    CHECK(d.target == R"(C:\a.pdf)");

    d = openLink("file://host/share/a.pdf");
    CHECK(d.action == OpenAction::ConfirmNetworkFile);
    CHECK(d.target == R"(\\host\share\a.pdf)");
    d = openLink("//host/share/a.pdf");
    CHECK(d.action == OpenAction::ConfirmNetworkFile);
    CHECK(d.target == R"(\\host\share\a.pdf)");
    d = openLink(R"(\\host\share\a.pdf)");
    CHECK(d.action == OpenAction::ConfirmNetworkFile);
    CHECK(d.target == R"(\\host\share\a.pdf)");
    d = openLink(R"(file:\\host\share\a.pdf)");
    CHECK(d.action == OpenAction::ConfirmNetworkFile);
    CHECK(d.target == R"(\\host\share\a.pdf)");

    d = openLink("  https://example.com/r.pdf \t");
    CHECK(d.action == OpenAction::ConfirmWebUrl);
    CHECK(d.target == "https://example.com/r.pdf");
    d = openLink("HTTP://example.com/x");
    CHECK(d.action == OpenAction::ConfirmWebUrl);
    CHECK(d.target == "HTTP://example.com/x");
    d = openLink("mailto:billing@example.com");
    CHECK(d.action == OpenAction::ConfirmMail);
    CHECK(d.target == "mailto:billing@example.com");

    d = openEmbedded("receipt", "scan.PDF");
    CHECK(d.action == OpenAction::OpenEmbeddedTemp);
    CHECK(d.target == "receipt.PDF");
    d = openEmbedded(R"(..\..\Startup\x.pdf)");
    CHECK(d.action == OpenAction::OpenEmbeddedTemp);
    CHECK(d.target == "x.pdf");
    d = openEmbedded("CON.pdf");
    CHECK(d.action == OpenAction::OpenEmbeddedTemp);
    CHECK(d.target == "_CON.pdf");
}

TEST_CASE("decideOpen: programs and scripts are never opened") {
    auto d = openLink("FILE:/C:/x.exe");
    CHECK(d.action == OpenAction::Refuse);
    CHECK(d.reason == RefuseReason::Program);
    CHECK(d.target.empty());
    CHECK(d.folderPath == R"(C:\x.exe)");  // offered in its folder, nothing else
    for (const char* l : {"file:///c|/x.exe", "file:///C:/x%2Eexe", "file:///C:/x.ex%65", R"(C:\a\run.bat)", R"(file:\\host\share\x.exe)",
                          R"(\\host\share\x.cmd)", R"(C:\a\noextension)", "file:///C:/a/b.ps1", R"(C:\a\link.lnk)", R"(C:\a\x.url)",
                          R"(C:\a\x.hta)", R"(C:\a\x.msi)", R"(C:\a\x.js)"})
        checkRefused(l, RefuseReason::Program);
    // a network program: not even offered in its folder
    CHECK(openLink(R"(\\host\share\x.exe)").folderPath.empty());

    d = openEmbedded("invoice.pdf.exe");
    CHECK(d.action == OpenAction::Refuse);
    CHECK(d.reason == RefuseReason::Program);
    CHECK(d.target.empty());
    CHECK(openEmbedded("shortcut.lnk").action == OpenAction::Refuse);
    CHECK(openEmbedded("x", "y.scr").action == OpenAction::Refuse);
    CHECK(openEmbedded("noext").action == OpenAction::Refuse);
}

TEST_CASE("decideOpen: dangerous schemes, odd spellings and tricks are refused") {
    for (const char* l : {"ms-msdt:/id PCWDiagnostic /skip force", "Ms-MsDt:/id x", "search-ms:query=x&crumb=location:\\\\evil\\share",
                          "search:query=x", "ms-officecmd:{}", "shell:startup", "SHELL:Startup", "javascript:alert(1)", "vbscript:x",
                          "ms-appinstaller:?source=https://evil/x.appx", "ms-settings:privacy", "ftp://h/x.pdf", "data:text/html,x",
                          "hcp://x", "mk:@MSITStore:x.chm"})
        checkRefused(l, RefuseReason::LinkKind);
    for (const char* l : {"%66ile:///C:/x.pdf", "%6a%61vascript:alert(1)", "http:example.com", "http:///example.com", "file:relative.pdf",
                          "file:", "file://", "receipts/a.pdf", ""})
        checkRefused(l, RefuseReason::LinkKind);
    checkRefused("https://" + std::string(5000, 'a') + ".com", RefuseReason::LinkKind);
    checkRefused(std::string("https://exa") + char(1) + "mple.com", RefuseReason::LinkKind);
}

TEST_CASE("Path validation: encodings, ADS, trailing dots, short names, reserved characters") {
    // double encoding, encoded separators and colons, control characters after decoding
    for (const char* l : {"file:///C:/x%252Epdf", "file:///C:/d%2Fx.pdf", "file:///C:/d%5Cx.pdf", "file:///C:/a.pdf%3Aevil.exe",
                          "file:///C:/x%00.pdf", "file:///C:/x.pdf%0d", "file:///C:/x%zz.pdf"})
        checkRefused(l, RefuseReason::LinkKind);
    // trailing dots or spaces, alternate data streams, 8.3 short names, device paths
    // (outer whitespace is trimmed as a whole, so "C:\x.pdf " is C:\x.pdf; an encoded one stays)
    for (const char* l : {R"(C:\x.pdf.)", R"(C:\x.pdf. )", "file:///C:/x.exe%20", "file:///C:/x.pdf%20%20", R"(C:\r\a.pdf:evil.exe)", R"(\\host\share\a.pdf:x)",
                          R"(C:\r\INVOIC~1.PDF)", R"(\\?\C:\x.pdf)", R"(\\.\C:\x.pdf)", R"(\\?\UNC\host\share\x.pdf)"})
        checkRefused(l, RefuseReason::LinkKind);
    // characters no Windows file name may hold (a quote could break out of a command line)
    for (const char* l : {R"(C:\a\x".pdf)", R"(C:\a\x" /root,C:\Windows.pdf)", R"(C:\a\<x>.pdf)", R"(C:\a\x|y.pdf)", R"(C:\a\x*.pdf)",
                          R"(C:\a\x?.pdf)", "file:///C:/a/x%22.pdf", R"(\\host\share\x".pdf)"})
        checkRefused(l, RefuseReason::LinkKind);
    // a short-name folder is fine: only the last part could hide an extension
    CHECK(openLink(R"(C:\PROGRA~1\a.pdf)").action == OpenAction::OpenLocalFile);
    CHECK(isLocalDrivePath(R"(C:\x)"));
    CHECK_FALSE(isLocalDrivePath(R"(\\host\share)"));
    CHECK_FALSE(isLocalDrivePath(R"(\\?\UNC\host\share)"));
    CHECK_FALSE(isLocalDrivePath("//host/share"));
    CHECK_FALSE(isLocalDrivePath("https://example.com/x"));
}

TEST_CASE("decideOpen: an allowlist of file types, Office documents confirmed by name") {
    for (const char* ext : {"pdf", "png", "jpg", "jpeg", "gif", "bmp", "tif", "tiff", "webp", "heic", "txt", "PDF", "Jpg"}) {
        INFO(ext);
        auto d = openLink(std::string(R"(C:\r\a.)") + ext);
        CHECK(d.action == OpenAction::OpenLocalFile);
        CHECK(d.target == std::string(R"(C:\r\a.)") + ext);
        CHECK(d.confirmType.empty());
        auto e = openEmbedded(std::string("a.") + ext);
        CHECK(e.action == OpenAction::OpenEmbeddedTemp);
        CHECK(e.target == std::string("a.") + ext);
    }
    auto d = openLink(R"(C:\r\letter.docx)");
    CHECK(d.action == OpenAction::OpenLocalFile);
    CHECK(d.confirmType == "Word document");
    CHECK(openEmbedded("book.XLSX").confirmType == "Excel workbook");
    CHECK(openLink(R"(C:\r\a.pptx)").confirmType == "PowerPoint presentation");
    CHECK(openLink(R"(C:\r\a.odt)").confirmType == "OpenDocument text");
    // a CSV opens in a spreadsheet app (formula / DDE injection): confirmed like Office files
    auto csv = openLink(R"(C:\r\statement.CSV)");
    CHECK(csv.action == OpenAction::OpenLocalFile);
    CHECK(csv.target == R"(C:\r\statement.CSV)");
    CHECK(csv.confirmType == "CSV file (it opens in your spreadsheet app)");
    CHECK(needsApproval(csv));
    CHECK(needsApproval(openEmbedded("export.csv")));
    CHECK(openLink(R"(\\host\s\a.ods)").action == OpenAction::ConfirmNetworkFile);
    CHECK(openLink(R"(\\host\s\a.ods)").confirmType == "OpenDocument spreadsheet");

    // not on the list: refused, local ones shown in their folder
    for (const char* n : {"x.exe", "x.pyz", "x.rdp", "x.theme", "x.mht", "x.docm", "x.xlsm", "x.pptm", "x.msu", "x.appinstaller",
                          "invoice.pdf.exe", "noext", "x.html", "x.svg", "x.zip"}) {
        INFO(n);
        auto r = openLink(std::string(R"(C:\r\)") + n);
        CHECK(r.action == OpenAction::Refuse);
        CHECK(r.target.empty());
        CHECK(r.folderPath == std::string(R"(C:\r\)") + n);
        CHECK((r.reason == RefuseReason::Program || r.reason == RefuseReason::FileType));
        auto e = openEmbedded(n);
        CHECK(e.action == OpenAction::Refuse);
        CHECK(e.target.empty());
    }
    CHECK(openLink(R"(C:\r\x.pyz)").reason == RefuseReason::FileType);
    CHECK(openLink(R"(C:\r\x.exe)").reason == RefuseReason::Program);
    // a trailing dot does not make "x.PDF." a PDF
    CHECK(openLink(R"(C:\r\x.PDF.)").action == OpenAction::Refuse);
    CHECK(openEmbedded("x.PDF.").action == OpenAction::Refuse);
    CHECK(openEmbedded("x.pdf ").action == OpenAction::Refuse);
    CHECK(openableType("a.PDF") == FileTypeClass::Viewable);
    CHECK(openableType("a.docm") == FileTypeClass::Blocked);
    CHECK(openableType("a.pdf.exe") == FileTypeClass::Blocked);
}

TEST_CASE("decideOpen: what needs the user's approval before the shell") {
    // every non-Refuse decision with a confirmType needs approval, as do network, web and mail
    for (const char* l : {R"(C:\r\a.docx)", R"(C:\r\a.XLSX)", R"(C:\r\a.pptx)", R"(C:\r\a.odt)", R"(C:\r\a.ods)", R"(\\h\s\a.pdf)",
                          "https://example.com/x", "mailto:a@example.com", R"(\\h\s\a.docx)"}) {
        INFO(l);
        auto d = openLink(l);
        REQUIRE(d.action != OpenAction::Refuse);
        CHECK(needsApproval(d));
    }
    for (const char* n : {"a.docx", "a.xlsx", "a.pptx", "a.odt", "a.ods"}) {
        auto d = openEmbedded(n);
        REQUIRE(d.action == OpenAction::OpenEmbeddedTemp);
        CHECK_FALSE(d.confirmType.empty());
        CHECK(needsApproval(d));
    }
    // plain local documents and pictures open directly
    CHECK_FALSE(needsApproval(openLink(R"(C:\r\a.pdf)")));
    CHECK_FALSE(needsApproval(openEmbedded("a.png")));
    // whatever the action, a set confirmType always asks
    OpenDecision forged;
    forged.action = OpenAction::OpenLocalFile;
    forged.target = R"(C:\r\a.docx)";
    forged.confirmType = "Word document";
    CHECK(needsApproval(forged));
}

TEST_CASE("Previews: raster images and PDFs only, links only on local drives") {
    for (const char* n : {"a.png", "a.JPG", "a.jpeg", "a.gif", "a.bmp", "a.tif", "a.tiff", "a.webp"}) {
        INFO(n);
        CHECK(previewKind([&] { Attachment a; a.blobId = 1; a.name = n; return a; }()) == PreviewKind::Image);
        CHECK(previewKind([&] { Attachment a; a.link = std::string(R"(C:\r\)") + n; a.name = n; return a; }()) == PreviewKind::Image);
    }
    auto embedded = [](const char* n, const char* orig = "") {
        Attachment a;
        a.blobId = 1;
        a.name = n;
        a.origName = orig;
        return previewKind(a);
    };
    auto linked = [](const std::string& l) {
        Attachment a;
        a.link = l;
        a.name = baseName(l);
        return previewKind(a);
    };
    CHECK(embedded("statement.pdf") == PreviewKind::Pdf);
    CHECK(embedded("receipt", "scan.PNG") == PreviewKind::Image);
    CHECK(linked("file:///C:/r/a.pdf") == PreviewKind::Pdf);
    // anything a shell thumbnail handler would have parsed: no preview, a type icon
    for (const char* n : {"a.svg", "a.xps", "a.mht", "a.ttf", "a.otf", "a.heic", "a.docx", "a.txt", "a.csv", "a.exe", "a.lnk", "a.url",
                          "noext", "a.png.", "a.html", "a.ico", "a.emf"})
        CHECK(embedded(n) == PreviewKind::None);
    // links: never a network or refused location, even for a picture
    CHECK(linked(R"(\\host\share\a.png)") == PreviewKind::None);
    CHECK(linked("file://host/share/a.pdf") == PreviewKind::None);
    CHECK(linked("https://example.com/a.png") == PreviewKind::None);
    CHECK(linked("ms-msdt:a.png") == PreviewKind::None);
    CHECK(linked(R"(C:\r\a.svg)") == PreviewKind::None);
}

TEST_CASE("Quotes: a book cannot choose the host a quote request goes to") {
    // the hosts are built in (overridable only by environment variables for tests); a symbol from
    // the book is percent-encoded into the path, so it cannot add a host, a port or a query
    QuoteEndpoints ep;
    CHECK(ep.yahoo == "https://query1.finance.yahoo.com");
    CHECK(ep.nasdaq == "https://api.nasdaq.com");
    std::string e = urlEncode("x@evil.example:443/../?a=b#c\\d");
    CHECK(e.find_first_of("@:/?#\\") == std::string::npos);
    // the provider override stored per security is one of the built-in providers or nothing
    CHECK_FALSE(quoteSourceFromKey("https://evil.example").has_value());
}

namespace {
std::string be32s(uint32_t v) { return {char(v >> 24), char(v >> 16), char(v >> 8), char(v)}; }
std::string le16s(uint32_t v) { return {char(v), char(v >> 8)}; }
std::string pngHeader(uint32_t w, uint32_t h) {
    return std::string("\x89PNG\r\n\x1a\n", 8) + be32s(13) + "IHDR" + be32s(w) + be32s(h) + std::string("\x08\x02\0\0\0", 5) + be32s(0);
}
std::string gifFrames(uint16_t sw, uint16_t sh, int frames, uint16_t fw, uint16_t fh) {
    std::string g = "GIF89a" + le16s(sw) + le16s(sh) + std::string("\0\0\0", 3);
    for (int i = 0; i < frames; ++i) g += "\x2C" + le16s(0) + le16s(0) + le16s(fw) + le16s(fh) + std::string("\0\x02\x01\x00\x00", 5);
    return g + ";";
}
}  // namespace

TEST_CASE("Image previews: format by signature, pixel count from the headers") {
    auto p = probeImage(pngHeader(640, 480));
    REQUIRE(p);
    CHECK(p->format == ImageFormat::Png);
    CHECK(p->pixels == 640 * 480);
    CHECK(previewDecodeAllowed(*p));
    // a PNG bomb: 1 MB on disk, 20000 x 20000 claimed
    p = probeImage(pngHeader(20000, 20000));
    REQUIRE(p);
    CHECK_FALSE(previewDecodeAllowed(*p));
    CHECK_FALSE(previewDecodeAllowed(*probeImage(pngHeader(40000, 10))));  // side too long
    CHECK_FALSE(previewDecodeAllowed(*probeImage(pngHeader(0, 10))));
    // every GIF frame counts: 2000 frames of 300 x 300 is 180 megapixels
    p = probeImage(gifFrames(300, 300, 2000, 300, 300));
    REQUIRE(p);
    CHECK(p->pixels == 2000LL * 300 * 300);
    CHECK_FALSE(previewDecodeAllowed(*p));
    CHECK(previewDecodeAllowed(*probeImage(gifFrames(300, 300, 3, 10, 10))));
    // JPEG: the frame header after other segments
    std::string jpg = std::string("\xFF\xD8\xFF\xE0\x00\x04\x00\x00\xFF\xC0\x00\x11\x08", 13) + std::string("\x9C\x40\x9C\x40", 4) + "\x03";
    p = probeImage(jpg);
    REQUIRE(p);
    CHECK(p->width == 40000);
    CHECK_FALSE(previewDecodeAllowed(*p));
    // BMP (top-down: negative height)
    std::string bmp = "BM" + std::string(12, '\0') + std::string("\x28\0\0\0", 4) + std::string("\x10\0\0\0", 4) + std::string("\xF0\xFF\xFF\xFF", 4);
    p = probeImage(bmp);
    REQUIRE(p);
    CHECK(p->width == 16);
    CHECK(p->height == 16);
    // TIFF: width / height tags of the first directory
    std::string tif = std::string("II*\0\x08\0\0\0", 8) + le16s(2) + le16s(256) + le16s(4) + std::string("\x01\0\0\0", 4) + std::string("\x00\x00\x01\x00", 4) +
                      le16s(257) + le16s(3) + std::string("\x01\0\0\0", 4) + le16s(100) + le16s(0);
    p = probeImage(tif);
    REQUIRE(p);
    CHECK(p->width == 65536);
    CHECK(p->height == 100);
    CHECK_FALSE(previewDecodeAllowed(*p));
    // anything else (TGA, PCX, IFF, ICO, XPM, truncated headers) is never handed to a decoder
    CHECK_FALSE(probeImage("P6\n20000 20000\n255\n"));
    CHECK_FALSE(probeImage(std::string("\0\0\x02\0\0\0\0\0", 8)));
    CHECK_FALSE(probeImage("\x89PNG\r\n\x1a\n"));
    CHECK_FALSE(probeImage("GIF89a"));
    CHECK_FALSE(probeImage(std::string("\xFF\xD8\xFF\xDA", 4)));
    CHECK_FALSE(probeImage(std::string("II*\0\xFF\xFF\xFF\xFF", 8)));
    CHECK_FALSE(probeImage("RIFF\0\0\0\0WEBPVP8 "));
}

TEST_CASE("Image previews: the sample receipts still decode") {
    int n = 0;
    for (auto& e : std::filesystem::directory_iterator(std::string(TF_DATA_DIR) + "/receipts")) {
        auto ext = e.path().extension().string();
        if (ext != ".png" && ext != ".jpg" && ext != ".jpeg") continue;
        auto b = readFileBytes(e.path().string());
        REQUIRE(b);
        auto p = probeImage(*b);
        INFO(e.path().string());
        REQUIRE(p);
        CHECK(previewDecodeAllowed(*p));
        ++n;
    }
    CHECK(n > 0);
}
