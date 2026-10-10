// Files written to a path the user chose: never truncated first, never the file being read or
// the open book (SafeWrite.h).
#include <catch2/catch_test_macros.hpp>

#include <windows.h>
#include <aclapi.h>
#include <sddl.h>

#include <filesystem>
#include <string>
#include <vector>

#include "Attachments.h"
#include "Export.h"
#include "Ledger.h"
#include "SafeWrite.h"
#include "Sha256.h"

using namespace tf;
namespace fs = std::filesystem;

namespace {
std::string dirFor(const std::string& name) {
    auto d = fs::temp_directory_path() / ("tf_safewrite_" + name);
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d);
    return d.string();
}
std::string slurp(const std::string& p) { return readFileBytes(p).value_or("<missing>"); }
int partials(const std::string& dir) {
    int n = 0;
    for (auto& e : fs::directory_iterator(dir))
        if (e.path().filename().string().find(".tf-partial-") != std::string::npos) ++n;
    return n;
}
}  // namespace

TEST_CASE("Safe write: replaces in one step, a failure leaves the destination as it was") {
    auto dir = dirFor("basic");
    auto dst = dir + "\\out.csv";
    writeFileSafely(dst, std::string("first"));
    CHECK(slurp(dst) == "first");
    writeFileSafely(dst, std::string("second, longer"));
    CHECK(slurp(dst) == "second, longer");
    // the producer fails part way: nothing replaced, no partial file left
    CHECK_THROWS_AS(writeFileSafely(dst, [](const WriteSink& sink) { return sink("half", 4) && false; }), SafeWriteError);
    CHECK(slurp(dst) == "second, longer");
    CHECK(partials(dir) == 0);
    // a read-only destination: refused by the replace, original intact
    ::SetFileAttributesW(fs::path(dst).wstring().c_str(), FILE_ATTRIBUTE_READONLY);
    CHECK_THROWS_AS(writeFileSafely(dst, std::string("third")), SafeWriteError);
    ::SetFileAttributesW(fs::path(dst).wstring().c_str(), FILE_ATTRIBUTE_NORMAL);
    CHECK(slurp(dst) == "second, longer");
    CHECK(partials(dir) == 0);
}

TEST_CASE("Safe write: the source is never the destination, in any spelling") {
    auto dir = dirFor("same");
    auto src = dir + "\\Receipt.pdf";
    writeFileSafely(src, std::string("%PDF-1.4 original"));
    // different case, forward slashes, a dot segment
    std::string spelled = dir + "/sub/../RECEIPT.PDF";
    fs::create_directories(dir + "\\sub");
    CHECK(sameFile(src, spelled));
    CHECK_FALSE(copyFileStreamed(src, spelled));
    CHECK(slurp(src) == "%PDF-1.4 original");
    // a hard link to the source
    auto link = dir + "\\hardlink.pdf";
    REQUIRE(::CreateHardLinkW(fs::path(link).wstring().c_str(), fs::path(src).wstring().c_str(), nullptr));
    CHECK(sameFile(src, link));
    CHECK_FALSE(copyFileStreamed(src, link));
    CHECK(slurp(src) == "%PDF-1.4 original");
    // a different file is fine
    CHECK(copyFileStreamed(src, dir + "\\copy.pdf"));
    CHECK(slurp(dir + "\\copy.pdf") == "%PDF-1.4 original");
    CHECK(partials(dir) == 0);
}

TEST_CASE("Safe write: never over the open book or its -wal / -shm") {
    auto dir = dirFor("book");
    auto bookPath = dir + "\\Family.tfdb";
    Ledger l(bookPath);
    Id chk = l.ensureAccount("Assets:Checking", AccountType::Asset);
    Id cat = l.ensureAccount("Expenses:Food", AccountType::Expense);
    Transaction t;
    t.date = Date(20260105);
    t.payee = "Grocer";
    t.splits = {{0, 0, chk, Money(-500)}, {0, 0, cat, Money(500)}};
    Id txn = l.addTransaction(t);
    auto rec = newEmbedded(txn, "r.png", std::string("\x89PNG\r\n\x1a\nbytes", 13), Date(20260105));
    Id id = writeAttachment(l, rec);
    auto a = attachment(l, id);
    REQUIRE(a);
    auto before = fs::file_size(bookPath);
    // Save as over the book itself, through another spelling, and over its -wal
    CHECK_FALSE(saveAttachmentTo(l, *a, bookPath).has_value());
    CHECK_FALSE(saveAttachmentTo(l, *a, dir + "/FAMILY.TFDB").has_value());
    if (fs::exists(bookPath + "-wal")) CHECK_FALSE(saveAttachmentTo(l, *a, bookPath + "-wal").has_value());
    CHECK_THROWS_AS(writeFile(bookPath, "a,b\n", bookFiles(l.path())), SafeWriteError);
    CHECK(fs::file_size(bookPath) == before);
    CHECK(l.transactionCount() == 1);
    CHECK(attachmentBytes(l, *a) == rec.bytes);
    // elsewhere it works
    CHECK(saveAttachmentTo(l, *a, dir + "\\r.png") == sha256Hex(rec.bytes));
    CHECK(partials(dir) == 0);
}

namespace {
// The file's DACL in SDDL (what GetSecurityInfo reports), for comparing two files' permissions.
std::string daclOf(const std::string& path) {
    PSECURITY_DESCRIPTOR sd = nullptr;
    PACL dacl = nullptr;
    if (::GetNamedSecurityInfoW(fs::path(path).wstring().c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &dacl, nullptr,
                                &sd) != ERROR_SUCCESS)
        return "<error>";
    LPWSTR s = nullptr;
    std::string out = "<error>";
    if (::ConvertSecurityDescriptorToStringSecurityDescriptorW(sd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &s, nullptr)) {
        out = fs::path(s).string();
        ::LocalFree(s);
    }
    ::LocalFree(sd);
    return out;
}
// A protected DACL: full control for the current user only (nothing inherited from the folder).
void restrictToMe(const std::string& path) {
    HANDLE tok = nullptr;
    REQUIRE(::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &tok));
    DWORD n = 0;
    ::GetTokenInformation(tok, TokenUser, nullptr, 0, &n);
    std::vector<char> buf(n);
    REQUIRE(::GetTokenInformation(tok, TokenUser, buf.data(), n, &n));
    ::CloseHandle(tok);
    LPWSTR sid = nullptr;
    REQUIRE(::ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buf.data())->User.Sid, &sid));
    std::wstring sddl = L"D:P(A;;FA;;;" + std::wstring(sid) + L")";
    ::LocalFree(sid);
    PSECURITY_DESCRIPTOR sd = nullptr;
    REQUIRE(::ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr));
    BOOL present = FALSE, defaulted = FALSE;
    PACL dacl = nullptr;
    ::GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted);
    REQUIRE(::SetNamedSecurityInfoW(const_cast<LPWSTR>(fs::path(path).wstring().c_str()), SE_FILE_OBJECT,
                                    DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, dacl, nullptr) == ERROR_SUCCESS);
    ::LocalFree(sd);
}
}  // namespace

TEST_CASE("Safe write: an overwritten file keeps its permissions; the temporary file is never more open") {
    auto dir = dirFor("acl");
    auto dst = dir + "\\private.csv";
    writeFileSafely(dst, std::string("old"));
    auto folderDefault = daclOf(dst);
    restrictToMe(dst);
    auto restricted = daclOf(dst);
    REQUIRE(restricted != folderDefault);
    REQUIRE(restricted.rfind("D:P", 0) == 0);
    // while the contents are being written, the temporary file already has the destination's DACL
    std::string tmpDacl;
    writeFileSafely(dst, [&](const WriteSink& sink) {
        for (auto& e : fs::directory_iterator(dir))
            if (e.path().filename().string().find(".tf-partial-") != std::string::npos) tmpDacl = daclOf(e.path().string());
        return sink("new", 3);
    });
    // the same entries (SDDL marks the replaced file auto-inherited: "D:PAI", same access)
    auto aces = [](std::string d) { return d.substr(d.find('(')); };
    CHECK(aces(tmpDacl) == aces(restricted));
    CHECK(tmpDacl.rfind("D:P", 0) == 0);
    CHECK(slurp(dst) == "new");
    CHECK(daclOf(dst) == restricted);  // not the folder's default
    CHECK((::GetFileAttributesW(fs::path(dst).wstring().c_str()) & FILE_ATTRIBUTE_TEMPORARY) == 0);
    // a new file gets the folder's default, as any new file would, and is not left 'temporary'
    auto fresh = dir + "\\fresh.csv";
    writeFileSafely(fresh, std::string("x"));
    CHECK(daclOf(fresh) == folderDefault);
    CHECK((::GetFileAttributesW(fs::path(fresh).wstring().c_str()) & FILE_ATTRIBUTE_TEMPORARY) == 0);
    CHECK(partials(dir) == 0);
}

TEST_CASE("Safe write: a read-only destination is refused with a reason, not made writable") {
    auto dir = dirFor("readonly");
    auto dst = dir + "\\locked.pdf";
    writeFileSafely(dst, std::string("keep"));
    ::SetFileAttributesW(fs::path(dst).wstring().c_str(), FILE_ATTRIBUTE_READONLY);
    try {
        writeFileSafely(dst, std::string("new"));
        FAIL("written");
    } catch (const SafeWriteError& e) {
        CHECK(std::string(e.what()).find("read-only") != std::string::npos);
    }
    CHECK((::GetFileAttributesW(fs::path(dst).wstring().c_str()) & FILE_ATTRIBUTE_READONLY) != 0);
    ::SetFileAttributesW(fs::path(dst).wstring().c_str(), FILE_ATTRIBUTE_NORMAL);
    CHECK(slurp(dst) == "keep");
    CHECK(partials(dir) == 0);
}
