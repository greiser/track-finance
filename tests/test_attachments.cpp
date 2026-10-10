#include <catch2/catch_test_macros.hpp>

#include <filesystem>

#include "Attachments.h"
#include "Commands.h"
#include "Find.h"
#include "Fixture.h"
#include "Sha256.h"

using namespace tf;

static const std::string kData = TF_DATA_DIR;

namespace {
std::string tempPath(const std::string& name) {
    auto p = std::filesystem::temp_directory_path() / ("tf_att_" + name);
    std::filesystem::create_directories(p.parent_path());
    return p.string();
}

std::string tempBook(const std::string& name) {
    auto p = tempPath(name + ".tfdb");
    for (auto suffix : {"", "-wal", "-shm"}) {
        std::error_code ec;
        std::filesystem::remove(p + suffix, ec);
    }
    return p;
}

// Bytes that exercise every value, NULs included (a text column would truncate them).
std::string binaryBytes(size_t n, unsigned seed) {
    std::string s(n, '\0');
    unsigned x = seed;
    for (size_t i = 0; i < n; ++i) {
        x = x * 1103515245u + 12345u;
        s[i] = static_cast<char>((x >> 16) & 0xFF);
    }
    if (n > 3) s[1] = '\0';
    return s;
}

Id simpleTxn(Ledger& l, const char* payee, int ymd, int64_t cents) {
    Id chk = l.ensureAccount("Assets:Checking", AccountType::Asset);
    Id cat = l.ensureAccount("Expenses:Shopping", AccountType::Expense);
    Transaction t;
    t.date = Date(ymd);
    t.payee = payee;
    t.splits = {{0, 0, chk, Money(-cents)}, {0, 0, cat, Money(cents)}};
    return l.addTransaction(t);
}

int blobCount(const Ledger& l) {
    auto st = l.db().prepare("SELECT COUNT(*) FROM attachment_blobs");
    st.step();
    return st.i32(0);
}
}  // namespace

TEST_CASE("SHA-256 matches the FIPS 180-4 test vectors") {
    CHECK(sha256Hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha256Hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(sha256Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    std::string million(1000000, 'a');
    CHECK(sha256Hex(million) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    // incremental updates give the same digest as one update
    Sha256 h;
    std::string s = binaryBytes(1000, 7);
    for (size_t i = 0; i < s.size(); i += 37) h.update(s.data() + i, std::min<size_t>(37, s.size() - i));
    CHECK(h.hex() == sha256Hex(s));
}

TEST_CASE("Attachments: stored and loaded byte-identical, hash recorded") {
    Ledger l(":memory:");
    Id t = simpleTxn(l, "Walgreens", 20260908, 3045);
    std::string bytes = binaryBytes(70000, 3);
    auto rec = newEmbedded(t, "C:\\scans\\receipt.png", bytes, Date(20260930));
    CHECK(rec.a.name == "receipt.png");
    CHECK(rec.a.mime == "image/png");
    CHECK(rec.a.kind == AttachKind::Receipt);
    Id id = writeAttachment(l, rec);
    auto a = attachment(l, id);
    REQUIRE(a);
    CHECK(a->txnId == t);
    CHECK(!a->linked());
    CHECK(a->size == 70000);
    CHECK(a->sha256 == sha256Hex(bytes));
    CHECK(a->origName == "receipt.png");
    CHECK(a->added == 20260930);
    std::string back = attachmentBytes(l, *a);
    CHECK(back.size() == bytes.size());
    CHECK(back == bytes);
    CHECK(sha256Hex(back) == a->sha256);
    // the blob table's hash is the hash of the stored data
    auto st = l.db().prepare("SELECT sha256,size,data FROM attachment_blobs WHERE id=?");
    st.bind(1, a->blobId);
    REQUIRE(st.step());
    CHECK(st.str(0) == sha256Hex(bytes));
    CHECK(st.i64(1) == 70000);
    CHECK(st.blob(2) == bytes);

    // a file on disk round-trips through read / write
    auto src = tempPath("src.bin");
    REQUIRE(writeFileBytes(src, bytes));
    auto fromDisk = readFileBytes(src);
    REQUIRE(fromDisk);
    CHECK(*fromDisk == bytes);
    auto saved = tempPath("saved.bin");
    REQUIRE(writeFileBytes(saved, attachmentBytes(l, *a)));
    CHECK(sha256Hex(*readFileBytes(saved)) == sha256Hex(bytes));
}

TEST_CASE("Attachments: identical files are stored once") {
    Ledger l(":memory:");
    Id t1 = simpleTxn(l, "Costco", 20260901, 10000);
    Id t2 = simpleTxn(l, "Costco", 20260902, 10000);
    std::string bytes = binaryBytes(5000, 11);
    auto r1 = newEmbedded(t1, "a.pdf", bytes, Date(20260930));
    auto r2 = newEmbedded(t2, "copy of a.pdf", bytes, Date(20260930));
    auto r3 = newEmbedded(t1, "other.pdf", binaryBytes(5000, 12), Date(20260930));
    CommandStack cs(l);
    cs.run(makeAddAttachments({r1, r2, r3}));
    CHECK(attachmentsFor(l, t1).size() == 2);
    CHECK(attachmentsFor(l, t2).size() == 1);
    CHECK(blobCount(l) == 2);
    auto st = attachmentStats(l);
    CHECK(st.attachments == 3);
    CHECK(st.files == 3);
    CHECK(st.transactions == 2);
    CHECK(st.attachedBytes == 15000);
    CHECK(st.storedBytes == 10000);
    CHECK(attachmentsFor(l, t1)[0].blobId == attachmentsFor(l, t2)[0].blobId);
    CHECK(attachmentsFor(l, t1)[0].position == 1);
    CHECK(attachmentsFor(l, t1)[1].position == 2);
    // removing one copy keeps the other's contents
    cs.run(makeRemoveAttachment(l, attachmentsFor(l, t2)[0].id));
    CHECK(attachmentBytes(l, attachmentsFor(l, t1)[0]) == bytes);
}

TEST_CASE("Attachments: remove, rename, retype and replace are undoable") {
    Ledger l(":memory:");
    CommandStack cs(l);
    Id t = simpleTxn(l, "Best Buy", 20260915, 49999);
    std::string bytes = binaryBytes(1234, 5);
    auto ids = std::make_shared<std::vector<Id>>();
    cs.run(makeAddAttachments({newEmbedded(t, "tv.jpg", bytes, Date(20260930))}, ids));
    REQUIRE(ids->size() == 1);
    Id id = ids->front();
    CHECK(attachment(l, id)->mime == "image/jpeg");

    cs.run(makeRemoveAttachment(l, id));
    CHECK(attachmentsFor(l, t).empty());
    cs.undo();
    REQUIRE(attachment(l, id));
    CHECK(attachmentBytes(l, *attachment(l, id)) == bytes);
    cs.redo();
    CHECK(!attachment(l, id));
    cs.undo();

    auto a = *attachment(l, id);
    a.name = "TV receipt";
    a.kind = AttachKind::Warranty;
    cs.run(makeUpdateAttachment(l, a, "Rename"));
    CHECK(attachment(l, id)->name == "TV receipt");
    CHECK(attachment(l, id)->kind == AttachKind::Warranty);
    cs.undo();
    CHECK(attachment(l, id)->name == "tv.jpg");
    CHECK(attachment(l, id)->kind == AttachKind::Receipt);

    std::string other = binaryBytes(999, 6);
    cs.run(makeReplaceAttachment(l, id, "tv_scan.pdf", other));
    CHECK(attachment(l, id)->name == "tv_scan.pdf");
    CHECK(attachment(l, id)->mime == "application/pdf");
    CHECK(attachmentBytes(l, *attachment(l, id)) == other);
    cs.undo();
    CHECK(attachmentBytes(l, *attachment(l, id)) == bytes);
    CHECK(attachment(l, id)->name == "tv.jpg");

    // undo of the add removes it; redo brings it back with the same id and contents
    cs.undo();
    CHECK(attachmentsFor(l, t).empty());
    cs.redo();
    REQUIRE(attachment(l, id));
    CHECK(attachmentBytes(l, *attachment(l, id)) == bytes);
}

TEST_CASE("Attachments: deleting the transaction keeps them recoverable by undo") {
    Ledger l(":memory:");
    CommandStack cs(l);
    Id t = simpleTxn(l, "Walgreens", 20260908, 3045);
    std::string png = binaryBytes(4000, 21), pdf = "%PDF-1.4 " + binaryBytes(3000, 22);
    cs.run(makeAddAttachments({newEmbedded(t, "receipt.png", png, Date(20260930)), newEmbedded(t, "rx.pdf", pdf, Date(20260930)),
                               newLink(t, "https://example.com/bill/9", Date(20260930))}));
    REQUIRE(attachmentsFor(l, t).size() == 3);
    auto before = attachmentsFor(l, t);
    cs.run(makeDeleteTransaction(*l.transaction(t)));
    CHECK(!l.transaction(t));
    CHECK(attachmentsFor(l, t).empty());
    CHECK(listAllAttachments(l).empty());
    cs.undo();
    REQUIRE(l.transaction(t));
    auto after = attachmentsFor(l, t);
    REQUIRE(after.size() == 3);
    for (size_t i = 0; i < 3; ++i) {
        CHECK(after[i].id == before[i].id);
        CHECK(after[i].name == before[i].name);
        CHECK(after[i].sha256 == before[i].sha256);
        CHECK(after[i].link == before[i].link);
    }
    CHECK(attachmentBytes(l, after[0]) == png);
    CHECK(attachmentBytes(l, after[1]) == pdf);
    CHECK(after[2].isUrl());
    cs.redo();
    CHECK(attachmentsFor(l, t).empty());

    // a bulk delete (snapshot) brings them back as well
    cs.undo();
    std::vector<RowRef> rows{{t, l.findAccount("Assets:Checking")->id}};
    cs.run(makeSnapshot("Delete", [rows](Ledger& L) { deleteRows(L, rows); }));
    CHECK(attachmentsFor(l, t).empty());
    cs.undo();
    CHECK(attachmentsFor(l, t).size() == 3);
}

TEST_CASE("Attachments: links, broken links and kinds") {
    Ledger l(":memory:");
    Id t = simpleTxn(l, "Geico", 20260903, 14250);
    auto file = tempPath("policy.pdf");
    REQUIRE(writeFileBytes(file, "%PDF-1.7 policy"));
    auto link = newLink(t, file, Date(20260930));
    CHECK(link.a.linked());
    CHECK(link.a.size == 15);
    CHECK(link.a.mime == "application/pdf");
    CHECK(link.a.sha256 == sha256Hex("%PDF-1.7 policy"));
    Id id = writeAttachment(l, link);
    CHECK(!linkBroken(*attachment(l, id)));
    CHECK(blobCount(l) == 0);  // a link keeps no contents in the book
    std::filesystem::rename(file, file + ".moved");
    CHECK(linkBroken(*attachment(l, id)));
    CHECK(attachmentSummaries(l)[t].broken == 1);
    CHECK(attachmentStats(l).broken == 1);
    std::filesystem::rename(file + ".moved", file);
    CHECK(!linkBroken(*attachment(l, id)));
    // file:// URIs are file links too
    std::string uri = "file:///" + file;
    for (auto& ch : uri)
        if (ch == '\\') ch = '/';
    auto u = newLink(t, uri, Date(20260930));
    CHECK(!u.a.isUrl());
    CHECK(!linkBroken(u.a));
    // web links are never "broken"
    auto web = newLink(t, "https://www.xfinity.com/billing/statements/2026-09", Date(20260930));
    CHECK(web.a.isUrl());
    CHECK(!linkBroken(web.a));
    CHECK(web.a.name == "2026-09");

    CHECK(guessKind("Invoice_2291.pdf") == AttachKind::Invoice);
    CHECK(guessKind("pge_statement_sep.pdf") == AttachKind::Statement);
    CHECK(guessKind("drill warranty.pdf") == AttachKind::Warranty);
    CHECK(guessKind("1099-INT 2026.pdf") == AttachKind::Tax);
    CHECK(guessKind("IMG_2231.jpg") == AttachKind::Receipt);
    CHECK(mimeFor("noext", "%PDF-1.4") == "application/pdf");
    CHECK(mimeFor("clip", std::string("\x89PNG\r\n\x1a\n", 8)) == "image/png");
    CHECK(formatSize(820) == "820 bytes");
    CHECK(formatSize(12698) == "12.4 KB");
    CHECK(attachKindFromName("warranty") == AttachKind::Warranty);
}

TEST_CASE("Attachments: an older book gains the tables, nothing else changes") {
    auto path = tempBook("old");
    buildFixture(path, kData);
    int64_t balBefore = 0;
    int txBefore = 0;
    {
        Ledger l(path);
        l.db().exec("DROP TABLE attachments");  // as a book made before attachments existed
        l.db().exec("DROP TABLE attachment_blobs");
        balBefore = l.balance(l.findAccount("Assets:Checking")->id).cents;
        txBefore = l.transactionCount();
    }
    {
        Db raw(path);
        auto st = raw.prepare("SELECT COUNT(*) FROM sqlite_master WHERE name IN ('attachments','attachment_blobs')");
        st.step();
        CHECK(st.i32(0) == 0);
    }
    Ledger l(path);
    CHECK(l.transactionCount() == txBefore);
    CHECK(l.balance(l.findAccount("Assets:Checking")->id).cents == balBefore);
    CHECK(listAllAttachments(l).empty());
    CHECK(attachmentCounts(l).empty());
    // Find works on the migrated book, and attachments can be added
    FindSpec s;
    s.current().attachments = 1;
    CHECK(runFind(l, s, Date(20260930)).hits.empty());
    Id t = l.transactions(Date(20260908), Date(20260908)).front().id;
    auto r = newEmbedded(t, "r.png", "\x89PNG\r\n\x1a\nxyz", Date(20260930));
    writeAttachment(l, r);
    CHECK(attachmentsFor(l, t).size() == 1);
}

TEST_CASE("Attachments: the fixture's receipts, Find and persistence") {
    auto path = tempBook("fixture");
    buildFixture(path, kData);
    {
        Ledger l(path);
        auto all = listAllAttachments(l);
        REQUIRE(all.size() == 10);
        auto st = attachmentStats(l);
        CHECK(st.files == 8);
        CHECK(st.links == 2);
        CHECK(st.broken == 1);  // the Geico policy link points at a folder that no longer exists
        CHECK(st.transactions == 9);
        // every embedded file is byte-identical to its source in data/receipts
        for (auto& r : all) {
            if (r.a.linked()) continue;
            auto src = readFileBytes(kData + "/receipts/" + r.a.origName);
            REQUIRE(src);
            CHECK(sha256Hex(*src) == r.a.sha256);
            CHECK(attachmentBytes(l, r.a) == *src);
        }
        // newest first; Walgreens has the receipt image and the Rx summary
        CHECK(all.front().payee == "Verizon Wireless");
        int walgreens = 0;
        for (auto& r : all)
            if (r.payee == "Walgreens") {
                ++walgreens;
                CHECK(r.amount == Money(-3045));
                CHECK(r.accountName == "Checking");
            }
        CHECK(walgreens == 2);
        // Find: has attachment / has none
        FindSpec has;
        has.current().attachments = 1;
        auto res = runFind(l, has, Date(20260930));
        CHECK(res.hits.size() == 9);
        FindSpec none;
        none.current().attachments = 2;
        none.current().text = "walgreens";
        for (auto& h : runFind(l, none, Date(20260930)).hits) CHECK(h.attachments == 0);
        auto spec = parseSpec(serializeSpec(has));
        REQUIRE(spec);
        CHECK(spec->current().attachments == 1);
        // the fixture's balances are untouched
        CHECK(l.balance(l.findAccount("Assets:Checking")->id) == Money(1467128));
    }
    // persists across closing and reopening
    Ledger again(path);
    CHECK(listAllAttachments(again).size() == 10);
}

TEST_CASE("Attachments: contents nothing uses are dropped when the book is reopened") {
    auto path = tempBook("prune");
    Id t;
    {
        Ledger l(path);
        t = simpleTxn(l, "Shop", 20260901, 500);
        CommandStack cs(l);
        cs.run(makeAddAttachments({newEmbedded(t, "x.png", binaryBytes(300, 1), Date(20260930))}));
        cs.run(makeRemoveAttachment(l, attachmentsFor(l, t)[0].id));
        CHECK(blobCount(l) == 1);  // kept while the book is open: undo may need it
        cs.undo();
        CHECK(attachmentsFor(l, t).size() == 1);
        cs.redo();
    }
    Ledger l(path);
    CHECK(blobCount(l) == 0);
}

TEST_CASE("Link places: only local-drive files are touched without asking") {
    CHECK(linkPlace(R"(C:\Receipts\a.pdf)") == LinkPlace::LocalFile);
    CHECK(linkPlace("d:/scans/b.png") == LinkPlace::LocalFile);
    CHECK(linkPlace("file:///C:/Receipts/a%20b.pdf") == LinkPlace::LocalFile);
    CHECK(linkPlace(R"(\\evil.example\share\x.pdf)") == LinkPlace::NetworkPath);
    CHECK(linkPlace(R"(\\?\UNC\evil.example\share\x.pdf)") == LinkPlace::Refused);  // device paths are tricks
    CHECK(linkPlace("//evil.example/share/x.pdf") == LinkPlace::NetworkPath);
    CHECK(linkPlace("file://evil.example/share/x.pdf") == LinkPlace::NetworkPath);
    CHECK(linkPlace(R"(\\?\C:\x.pdf)") == LinkPlace::Refused);
    CHECK(linkPlace(R"(\\.\C:\x.pdf)") == LinkPlace::Refused);
    CHECK(linkPlace("https://example.com/r.pdf") == LinkPlace::WebUrl);
    CHECK(linkPlace("HTTP://example.com") == LinkPlace::WebUrl);
    CHECK(linkPlace("mailto:billing@example.com") == LinkPlace::Mail);
    CHECK(linkPlace("receipts/a.pdf") == LinkPlace::Refused);
    CHECK(linkPlace("") == LinkPlace::Refused);

    // every scheme but http, https, mailto and file is refused, in any case
    for (const char* l : {"ftp://example.com/x", "javascript://alert(1)", "javascript:alert(1)", "vbscript:msgbox", "ms-settings:privacy",
                          "ms-msdt:/id PCWDiagnostic", "search-ms:query=x&crumb=location:\\\\evil\\share", "search:query=x",
                          "ms-officecmd:{}", "shell:startup", "SHELL:Startup", "ms-appinstaller:?source=https://evil/x.appx",
                          "Ms-MsDt:/id x", "data:text/html,<script>", "hcp://x", "its:x.chm::/a.htm", "mk:@MSITStore:x.chm"})
        CHECK(linkPlace(l) == LinkPlace::Refused);

    // file: links in any spelling resolve to a path, then the path rules apply
    auto rl = resolveLink("FILE:/C:/x.exe");
    CHECK(rl.place == LinkPlace::LocalFile);
    CHECK(rl.path == R"(C:\x.exe)");
    CHECK(isRiskyFileName(rl.path));
    CHECK(resolveLink("file:///c|/x.exe").path == R"(c:\x.exe)");
    CHECK(resolveLink("file:C:/a.pdf").place == LinkPlace::LocalFile);
    CHECK(resolveLink("file://localhost/C:/a.pdf").path == R"(C:\a.pdf)");
    auto unc = resolveLink(R"(file:\\host\share\x.exe)");
    CHECK(unc.place == LinkPlace::NetworkPath);
    CHECK(unc.path == R"(\\host\share\x.exe)");
    CHECK(resolveLink("file:////host/share/x.pdf").place == LinkPlace::NetworkPath);
    CHECK(resolveLink("file://evil.example/share/x.pdf").path == R"(\\evil.example\share\x.pdf)");
    CHECK(resolveLink("file:///C:/a%20b.pdf").path == R"(C:\a b.pdf)");
    CHECK(linkPlace("file:relative.pdf") == LinkPlace::Refused);  // cannot be resolved cleanly
    CHECK(linkPlace("file:") == LinkPlace::Refused);
    CHECK(linkPlace("file://") == LinkPlace::Refused);
    CHECK(linkPlace("file:///C:/a%0a.pdf") == LinkPlace::Refused);  // encoded control character
    CHECK(linkPlace("file:///C:/a%zz.pdf") == LinkPlace::Refused);  // malformed escape

    // tricks
    CHECK(linkPlace("  https://example.com/r.pdf \t") == LinkPlace::WebUrl);  // outer whitespace trimmed
    CHECK(linkPlace("https://exa\x01mple.com") == LinkPlace::Refused);         // inner control character
    CHECK(linkPlace("%66ile:///C:/x.exe") == LinkPlace::Refused);             // encoded scheme
    CHECK(linkPlace("%6a%61vascript:alert(1)") == LinkPlace::Refused);
    CHECK(linkPlace("http:example.com") == LinkPlace::Refused);               // no slashes
    CHECK(linkPlace("http:///example.com") == LinkPlace::Refused);
    CHECK(linkPlace("https://" + std::string(5000, 'a') + ".com") == LinkPlace::Refused);  // very long
    CHECK(linkPlace(" ms-msdt:/id x") == LinkPlace::Refused);

    // decoded once in core; the checks run on what the shell would get
    auto enc = resolveLink("file:///C:/x%2Eexe");
    REQUIRE(enc.place == LinkPlace::LocalFile);
    CHECK(enc.path == R"(C:\x.exe)");
    CHECK(isRiskyFileName(enc.path));
    CHECK(isRiskyFileName(resolveLink("file:///C:/x.ex%65").path));
    CHECK(linkPlace("file:///C:/x%252Eexe") == LinkPlace::Refused);  // double encoding
    CHECK(linkPlace("file:///C:/dir%2Fx.pdf") == LinkPlace::Refused);  // encoded separators
    CHECK(linkPlace("file:///C:/dir%5Cx.pdf") == LinkPlace::Refused);
    CHECK(linkPlace("file:///C:/x%00.pdf") == LinkPlace::Refused);    // NUL after decoding
    CHECK(linkPlace("file:///C:/x.pdf%0d") == LinkPlace::Refused);
    CHECK(linkPlace(R"(C:\x.exe.)") == LinkPlace::Refused);           // trailing dot
    CHECK(linkPlace("file:///C:/x.exe%20") == LinkPlace::Refused);    // trailing space
    CHECK(linkPlace(R"(C:\r\a.pdf:evil.exe)") == LinkPlace::Refused); // alternate data stream
    CHECK(linkPlace("file:///C:/a.pdf%3Aevil.exe") == LinkPlace::Refused);
    CHECK(linkPlace(R"(\\host\share\a.pdf:x)") == LinkPlace::Refused);
    CHECK(linkPlace(R"(C:\r\INVOIC~1.PDF)") == LinkPlace::Refused);   // 8.3 short name
    CHECK(linkPlace(R"(C:\PROGRA~1\a.pdf)") == LinkPlace::LocalFile);  // only the last part matters
    CHECK(isLocalDrivePath(R"(C:\x)"));
    CHECK_FALSE(isLocalDrivePath(R"(\\host\share)"));
    CHECK_FALSE(isLocalDrivePath(R"(\\?\UNC\host\share)"));
    CHECK_FALSE(isLocalDrivePath("//host/share"));
    CHECK_FALSE(isLocalDrivePath("https://example.com/x"));
    CHECK_FALSE(isLocalDrivePath("C:x"));

    // a network link is never stat'ed automatically, so it is never "broken", only unchecked
    Attachment net;
    net.link = R"(\\evil.example\share\missing.pdf)";
    CHECK_FALSE(linkBroken(net));
    CHECK(linkUnchecked(net));
    Attachment local;
    local.link = R"(C:\definitely\not\here\x.pdf)";
    CHECK(linkBroken(local));
    CHECK_FALSE(linkUnchecked(local));
    Attachment web;
    web.link = "https://example.com/r.pdf";
    CHECK_FALSE(linkBroken(web));
    CHECK_FALSE(linkUnchecked(web));
}

TEST_CASE("Risky file names and safe temp names") {
    for (const char* n : {"run.exe", "a.BAT", "x.cmd", "s.ps1", "v.vbs", "j.js", "w.wsf", "h.hta", "i.msi", "l.lnk", "u.url",
                          "s.scr", "c.cpl", "r.reg", "j.jar", "noext", "trailing.exe.", R"(C:\dir\evil.com)", "dir/x.jse"})
        CHECK(isRiskyFileName(n));
    for (const char* n : {"receipt.pdf", "photo.JPG", "scan.png", "statement.csv", "notes.txt", R"(C:\a.b\invoice.pdf)"})
        CHECK_FALSE(isRiskyFileName(n));

    CHECK(safeTempFileName("receipt.pdf", "") == "receipt.pdf");
    CHECK(safeTempFileName("Receipt", "scan.png") == "Receipt.png");
    CHECK(safeTempFileName(R"(..\..\Startup\x.pdf)", "") == "x.pdf");
    CHECK(safeTempFileName("a:b*c?.pdf", "") == "a_b_c_.pdf");
    CHECK(safeTempFileName("CON.pdf", "") == "_CON.pdf");
    CHECK(safeTempFileName("nul", "") == "_nul");
    CHECK(safeTempFileName("x.pdf. . ", "") == "x.pdf");
    CHECK(safeTempFileName("", "") == "attachment");
    CHECK(safeTempFileName("...", "") == "attachment");
}

TEST_CASE("Attachments: the real stored size is known before the contents are read") {
    Ledger l(":memory:");
    Id t = simpleTxn(l, "Shop", 20260105, 1000);
    auto r = newEmbedded(t, "big.png", std::string(5000, 'x'), Date(20260105));
    Id id = writeAttachment(l, r);
    // a crafted book's size column says 10 bytes; the blob is what counts
    l.db().exec("UPDATE attachments SET size=10");
    auto a = attachment(l, id);
    REQUIRE(a);
    CHECK(a->size == 10);
    CHECK(attachmentBlobSize(l, *a) == 5000);
}

TEST_CASE("Attachments: what the book declares is never trusted over the real contents") {
    Ledger l(":memory:");
    Id t = simpleTxn(l, "Shop", 20260105, 1000);
    std::string x = "\x89PNG\r\n\x1a\n receipt X", y = "%PDF-1.4 something else entirely";
    // a crafted blob row claims X's hash over Y's bytes
    {
        auto st = l.db().prepare("INSERT INTO attachment_blobs(sha256,size,mime,data) VALUES(?,?,?,?)");
        st.bind(1, sha256Hex(x)).bind(2, int64_t(1)).bind(3, std::string("image/png")).bindBlob(4, y);
        st.run();
    }
    // the user attaches X: it must be stored as X, not linked to the lying row
    auto r = newEmbedded(t, "x.png", x, Date(20260105));
    Id id = writeAttachment(l, r);
    auto a = attachment(l, id);
    REQUIRE(a);
    CHECK(attachmentBytes(l, *a) == x);
    CHECK(a->sha256 == sha256Hex(x));
    // a second attach of X reuses the real row
    auto r2 = newEmbedded(t, "x2.png", x, Date(20260105));
    Id id2 = writeAttachment(l, r2);
    CHECK(attachment(l, id2)->blobId == a->blobId);
    // the preview read caps the real length in the reading statement, whatever the size column says
    l.db().exec("UPDATE attachments SET size=1");
    a = attachment(l, id);
    CHECK(attachmentBytesUpTo(l, *a, 1000) == x);
    CHECK_FALSE(attachmentBytesUpTo(l, *a, int64_t(x.size()) - 1).has_value());
    // totals count real bytes
    l.db().exec("UPDATE attachment_blobs SET size=999999999");
    auto s = attachmentStats(l);
    CHECK(s.storedBytes == int64_t(x.size()));
}

TEST_CASE("Attachments: contents are streamed in pieces to files, hashed as they go") {
    Ledger l(":memory:");
    Id t = simpleTxn(l, "Shop", 20260105, 1000);
    std::string big = binaryBytes(3 * 1024 * 1024 + 17, 5);
    auto r = newEmbedded(t, "scan.pdf", big, Date(20260105));
    Id id = writeAttachment(l, r);
    auto a = attachment(l, id);
    REQUIRE(a);
    size_t pieces = 0, largest = 0, total = 0;
    auto h = streamAttachment(l, *a, [&](const char*, size_t n) {
        ++pieces;
        largest = std::max(largest, n);
        total += n;
        return true;
    });
    REQUIRE(h);
    CHECK(*h == sha256Hex(big));
    CHECK(pieces == 4);
    CHECK(largest == 1024 * 1024);
    CHECK(total == big.size());
    // a sink that stops: nothing is claimed
    CHECK_FALSE(streamAttachment(l, *a, [](const char*, size_t) { return false; }));
    auto out = tempPath("streamed.pdf");
    CHECK(saveAttachmentTo(l, *a, out) == sha256Hex(big));
    CHECK(readFileBytes(out) == big);
    CHECK(fileSha256(out) == sha256Hex(big));
    auto copy = tempPath("streamed_copy.pdf");
    CHECK(copyFileStreamed(out, copy));
    CHECK(fileSha256(copy) == sha256Hex(big));
    // the book's columns do not matter: the real blob is streamed
    l.db().exec("UPDATE attachments SET size=1, sha256='00'");
    a = attachment(l, id);
    CHECK(streamAttachment(l, *a, [](const char*, size_t) { return true; }) == sha256Hex(big));
    // a link has no embedded contents
    Attachment link;
    link.link = "C:/x.pdf";
    CHECK_FALSE(streamAttachment(l, link, [](const char*, size_t) { return true; }));
}

TEST_CASE("Attachments: dedupe compares bytes only for a row of the same real length") {
    Ledger l(":memory:");
    Id t = simpleTxn(l, "Shop", 20260105, 1000);
    std::string x = "contents of the new receipt";
    // a crafted row: X's hash, other bytes of another length
    {
        auto st = l.db().prepare("INSERT INTO attachment_blobs(sha256,size,mime,data) VALUES(?,?,?,?)");
        st.bind(1, sha256Hex(x)).bind(2, int64_t(x.size())).bind(3, std::string("text/plain")).bindBlob(4, std::string(100000, 'z'));
        st.run();
    }
    auto r = newEmbedded(t, "x.txt", x, Date(20260105));
    Id id = writeAttachment(l, r);
    CHECK(attachmentBytes(l, *attachment(l, id)) == x);
}
