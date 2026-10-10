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
    CHECK(d.target == "http://example.com/x");  // rebuilt, scheme lower case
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


TEST_CASE("Links: device names, invisible characters, user-info hosts and mail attachments are refused") {
    // a device in any part of a path (older Windows maps "COM1.png" to the serial port)
    for (const char* l : {"C:/x/COM1.png", R"(C:\x\nul.pdf)", R"(C:\CON\a.pdf)", "C:/x/lpt\xC2\xB9.txt", R"(\host\share\aux.pdf)",
                          "file:///C:/x/CONOUT$.txt", "C:/x/prn .pdf"})
        checkRefused(l, RefuseReason::LinkKind);
    CHECK(openLink("C:/x/console.pdf").action == OpenAction::OpenLocalFile);  // only the exact names
    CHECK(openLink("C:/x/com10.pdf").action == OpenAction::OpenLocalFile);
    // bidi overrides, zero-width characters and C1 controls: text that reads as something else
    checkRefused("C:/x/receipt\xE2\x80\xAE" "fdp.txt", RefuseReason::LinkKind);
    checkRefused("https://bank.example\xE2\x80\x8B.evil.example/", RefuseReason::LinkKind);
    checkRefused("C:/x/a\xC2\x85.pdf", RefuseReason::LinkKind);
    checkRefused("https://ex\xE2\x81\xA6" "ample.com/", RefuseReason::LinkKind);
    CHECK(openLink("C:/Receipts/caf\xC3\xA9.pdf").action == OpenAction::OpenLocalFile);  // ordinary accents are fine
    // the host shown is the host opened: no user-info, no look-alike (non-ASCII) host
    checkRefused("https://mybank.com@evil.example/login", RefuseReason::LinkKind);
    checkRefused("https://user:pw@example.com/", RefuseReason::LinkKind);
    checkRefused("https://xn--e1a.com\xD0\xB0/", RefuseReason::LinkKind);
    checkRefused("https:///path", RefuseReason::LinkKind);
    CHECK(openLink("https://example.com/r?x=a@b").action == OpenAction::ConfirmWebUrl);  // '@' after the host is fine
    CHECK(openLink("https://example.com/caf\xC3\xA9").action == OpenAction::ConfirmWebUrl);
}

TEST_CASE("Temp copy names: checked after shortening, invisible characters replaced") {
    // the 120-character cut used to happen after the device check: the tail began "NUL."
    std::string name = std::string(10, 'x') + "NUL." + std::string(112, 'a') + ".txt";
    auto n = safeTempFileName(name, "");
    CHECK(n.size() <= 121);
    CHECK(n.rfind("NUL.", 0) != 0);
    CHECK(n.substr(n.size() - 4) == ".txt");
    // a cut that starts with a space or dot is trimmed
    std::string spaced = std::string(5, 'x') + " " + std::string(115, 'b') + ".pdf";
    auto m = safeTempFileName(spaced, "");
    CHECK(m.front() != ' ');
    // bidi override in the stored name: replaced, and the real extension decides
    auto r = safeTempFileName("invoice\xE2\x80\xAE" "fdp.exe", "");
    CHECK(r.find("\xE2\x80\xAE") == std::string::npos);
    CHECK(openEmbedded("invoice\xE2\x80\xAE" "fdp.exe").action == OpenAction::Refuse);
    CHECK(safeTempFileName("COM\xC2\xB2.png", "") == "_COM\xC2\xB2.png");
    CHECK(safeTempFileName("clock$.pdf", "") == "_clock$.pdf");
}

namespace {
std::string launched(const std::string& link) {
    auto d = openLink(link);
    return d.action == OpenAction::ConfirmWebUrl || d.action == OpenAction::ConfirmMail ? d.target : std::string("REFUSED");
}
std::string shownHost(const std::string& link) { return openLink(link).host; }
}  // namespace

TEST_CASE("Web links: parsed strictly, rebuilt, and the rebuilt string is what the browser gets") {
    // spoofed hosts: user-info in any spelling, backslashes, encoded separators, whitespace
    for (const char* l : {"https://bank.com\\@evil.com", "https://bank.com@evil.com", "https://bank.com%2F@evil.com",
                          "https://bank.com%2f.evil.com/", "https://ba\tnk.com/", "https://bank.com\n.evil.com/", "https://bank .com/",
                          "https://b\xD0\xB0nk.com/",  // Cyrillic a
                          "https://127.0.0.1/", "https://0x7f.0.0.1/", "https://2130706433/", "https://[::1]/", "https://localhost/",
                          "https://-bank.com/", "https://bank..com/", "https://bank.com:0/", "https://bank.com:65536/", "https://bank.com:/",
                          "https://bank.com:80x/", "ftp://bank.com/", "javascript://bank.com/%0aalert(1)", "https:bank.com",
                          "https:///bank.com"}) {
        INFO(l);
        CHECK(launched(l) == "REFUSED");
    }
    // a '#' or '@' after the host does not move the host
    CHECK(launched("https://evil.com#@bank.com") == "https://evil.com/#@bank.com");
    CHECK(shownHost("https://evil.com#@bank.com") == "evil.com");
    CHECK(launched("https://evil.com/@bank.com") == "https://evil.com/@bank.com");
    // rebuilt: host lower-cased, port normalized, path / query / fragment encoded
    CHECK(launched("HTTPS://Example.COM:0443/a b") == "REFUSED");  // a space is never part of a link
    CHECK(launched("https://Example.COM:0443/r.pdf?x=1&y=caf\xC3\xA9#p{2}") == "https://example.com:443/r.pdf?x=1&y=caf%C3%A9#p%7B2%7D");
    CHECK(shownHost("https://Example.COM:0443/r.pdf") == "example.com");
    CHECK(launched("https://example.com") == "https://example.com/");
    CHECK(launched("http://example.com/a%20b/%zz") == "http://example.com/a%20b/%25zz");
    CHECK(launched("https://xn--bnk-sna.com/") == "https://xn--bnk-sna.com/");  // an IDN only in punycode, shown so
    CHECK(launched("https://example.com/a|b^c`d") == "https://example.com/a%7Cb%5Ec%60d");
    CHECK(launched("  https://example.com/r.pdf \t") == "https://example.com/r.pdf");
}

TEST_CASE("Mail links: one plain address, rebuilt, every query and fragment dropped") {
    CHECK(launched("mailto:billing@Example.com") == "mailto:billing@example.com");
    CHECK(shownHost("mailto:billing@Example.com") == "billing@example.com");
    CHECK(launched("mailto:a@example.com?attach=C:/Users/me/secret.pdf") == "mailto:a@example.com");
    CHECK(launched("mailto:a@example.com?subject=x&attachment=%5C%5Chost%5Cshare%5Cx") == "mailto:a@example.com");
    CHECK(launched("mailto:a@example.com?bcc=spy@evil.com&body=hi") == "mailto:a@example.com");
    CHECK(launched("mailto:a@example.com#frag") == "mailto:a@example.com");
    CHECK(launched("mailto:first.last+tag@mail.example.org") == "mailto:first.last+tag@mail.example.org");
    for (const char* l : {"mailto:a@example.com,b@example.com", "mailto:a b@example.com", "mailto:\"a\"@example.com", "mailto:@example.com",
                          "mailto:a@b@example.com", "mailto:a@127.0.0.1", "mailto:a@localhost", "mailto:a@exa_mple.com",
                          "mailto:a@ex\xC3\xA4mple.com", "mailto:-a@example.com --x", "mailto:a@example.com\" /attach x", "mailto:"}) {
        INFO(l);
        CHECK(launched(l) == "REFUSED");
    }
}

TEST_CASE("Links: escapes and addresses that decode into something else") {
    // mail programs percent-decode the address: no '%', no stray dots
    for (const char* l : {"mailto:x%3Fattach%3DC:%5Cf@d.com", "mailto:x%40evil.com@d.com", "mailto:.a@example.com", "mailto:a.@example.com",
                          "mailto:a..b@example.com", "mailto:a@exa%6dple.com"}) {
        INFO(l);
        CHECK(launched(l) == "REFUSED");
    }
    CHECK(launched("mailto:a.b@example.com") == "mailto:a.b@example.com");
    // escaped controls, separators, dots and double escapes change meaning in the browser
    for (const char* l : {"https://example.com/a%00b", "https://example.com/a%0Ab", "https://example.com/a%0db", "https://example.com/%7f",
                          "https://example.com/a%2Fb", "https://example.com/a%5cb", "https://example.com/%2e%2e/admin",
                          "https://example.com/%2E/x", "https://example.com/a%252Fb", "https://example.com/x?q=%0d%0aSet-Cookie",
                          "https://example.com/x#%00", "https://example.com/a/../b", "https://example.com/./b"}) {
        INFO(l);
        CHECK(launched(l) == "REFUSED");
    }
    CHECK(launched("https://example.com/a%20b?q=a%26b#f%3D") == "https://example.com/a%20b?q=a%26b#f%3D");
    CHECK(launched("https://example.com/a..b/c.") == "https://example.com/a..b/c.");
}
