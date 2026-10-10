#include "SafeWrite.h"

#include <windows.h>
#include <aclapi.h>
#include <sddl.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace tf {

namespace {

std::wstring wide(const std::string& s) {
    if (s.empty()) return {};
    int n = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

struct FileId {
    DWORD volume = 0, high = 0, low = 0;
    bool operator==(const FileId& o) const { return volume == o.volume && high == o.high && low == o.low; }
};

// An open handle, closed on scope exit.
struct Handle {
    HANDLE h = INVALID_HANDLE_VALUE;
    Handle() = default;
    explicit Handle(HANDLE x) : h(x) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() {
        if (h != INVALID_HANDLE_VALUE) ::CloseHandle(h);
    }
    bool ok() const { return h != INVALID_HANDLE_VALUE; }
};

std::optional<BY_HANDLE_FILE_INFORMATION> infoOf(const Handle& h) {
    BY_HANDLE_FILE_INFORMATION info{};
    if (!h.ok() || !::GetFileInformationByHandle(h.h, &info)) return std::nullopt;
    return info;
}

std::optional<FileId> fileId(const std::wstring& path) {
    // following links here: a protected file reached through a link is still that file
    Handle h(::CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    auto info = infoOf(h);
    if (!info) return std::nullopt;
    return FileId{info->dwVolumeSerialNumber, info->nFileIndexHigh, info->nFileIndexLow};
}

std::wstring randomSuffix() {
    std::random_device rd;
    wchar_t buf[32];
    std::swprintf(buf, 32, L"%08x%08x", rd(), rd());
    return buf;
}

[[noreturn]] void refuse(const std::string& path, const std::string& why) { throw SafeWriteError("Cannot write " + path + ": " + why); }

std::string narrow(const wchar_t* w) {
    int n = ::WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string s(static_cast<size_t>(n - 1), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

std::string sidString(PSID sid) {
    LPWSTR w = nullptr;
    if (!sid || !::ConvertSidToStringSidW(sid, &w)) return {};
    std::string s = narrow(w);
    ::LocalFree(w);
    return s;
}

// The current token's user SID ("" if it cannot be read).
std::string currentUserSid() {
    HANDLE tok = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &tok)) return {};
    DWORD n = 0;
    ::GetTokenInformation(tok, TokenUser, nullptr, 0, &n);
    std::vector<char> buf(n);
    std::string s;
    if (n && ::GetTokenInformation(tok, TokenUser, buf.data(), n, &n)) s = sidString(reinterpret_cast<TOKEN_USER*>(buf.data())->User.Sid);
    ::CloseHandle(tok);
    return s;
}

// The owner of an open file as a string SID ("" if it cannot be read).
std::string ownerOf(const Handle& h) {
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (::GetSecurityInfo(h.h, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr, nullptr, &sd) != ERROR_SUCCESS) return {};
    std::string s = sidString(owner);
    ::LocalFree(sd);
    return s;
}

struct Destination {
    bool exists = false;
    std::string ownerSid;  // "" when there is none or it cannot be read
};

// What the destination is: a plain file, or nothing yet. Run first and again right before the move.
Destination checkDestination(const std::string& utf8Path, const std::wstring& dst, const std::vector<std::string>& protect) {
    // no device path (\\?\, \\.\), no alternate data stream ("a.csv:hidden"), no wildcard
    if (dst.size() >= 4 && (dst[0] == L'\\' || dst[0] == L'/') && (dst[1] == L'\\' || dst[1] == L'/') && (dst[2] == L'?' || dst[2] == L'.'))
        refuse(utf8Path, "that is a device path.");
    if (dst.find(L':', dst.size() >= 2 && dst[1] == L':' ? 2 : 0) != std::wstring::npos) refuse(utf8Path, "that names a part of a file, not a file.");
    if (dst.find_first_of(L"*?\"<>|") != std::wstring::npos) refuse(utf8Path, "that is not a file name.");
    // the destination itself, never what a symlink or junction points to; READ_CONTROL for its
    // owner when allowed (without it the owner is unknown and treated as someone else's)
    Destination out;
    const DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, flags = FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT;
    Handle h(::CreateFileW(dst.c_str(), FILE_READ_ATTRIBUTES | READ_CONTROL, share, nullptr, OPEN_EXISTING, flags, nullptr));
    bool canReadOwner = h.ok();
    DWORD err = h.ok() ? ERROR_SUCCESS : ::GetLastError();
    if (!h.ok() && err == ERROR_ACCESS_DENIED) {
        h.h = ::CreateFileW(dst.c_str(), FILE_READ_ATTRIBUTES, share, nullptr, OPEN_EXISTING, flags, nullptr);
        err = h.ok() ? ERROR_SUCCESS : ::GetLastError();
    }
    // something is there that could not be opened at all: it exists, owner unknown
    out.exists = h.ok() || (err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND);
    if (auto info = infoOf(h)) {
        if (info->dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) refuse(utf8Path, "it is a link to somewhere else. Choose the file itself.");
        if (info->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) refuse(utf8Path, "it is a folder.");
        if (info->dwFileAttributes & FILE_ATTRIBUTE_DEVICE) refuse(utf8Path, "that is a device.");
        if (info->dwFileAttributes & FILE_ATTRIBUTE_READONLY)
            refuse(utf8Path, "the file is read-only. Choose another file, or clear its read-only setting first.");
        // never the file being read, nor the open book (any spelling, hard link, 8.3 name)
        FileId d{info->dwVolumeSerialNumber, info->nFileIndexHigh, info->nFileIndexLow};
        for (auto& p : protect)
            if (auto q = fileId(wide(p)); q && *q == d) refuse(utf8Path, "it is the file being read or the open book. Choose another file.");
        if (canReadOwner) out.ownerSid = ownerOf(h);
    }
    return out;
}

bool sameSid(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
    return true;
}

}  // namespace

AclDecision decideOutputAcl(bool destinationExists, const std::string& ownerSid, const std::string& userSid) {
    if (!destinationExists) return {OutputAcl::FolderDefault, {}};  // a new file: like any other there
    if (!ownerSid.empty() && !userSid.empty() && sameSid(ownerSid, userSid)) return {OutputAcl::KeepDestination, {}};
    // someone else's file (or one whose owner cannot be read): its ACL may have been chosen by
    // whoever planted it, so it is not passed on
    return {OutputAcl::FolderDefault,
            ownerSid.empty() ? "The file it replaced had an owner that could not be read, so it now has the folder's default permissions."
                             : "The file it replaced belonged to another account, so it now has the folder's default permissions."};
}

bool sameFile(const std::string& a, const std::string& b) {
    auto x = fileId(wide(a)), y = fileId(wide(b));
    return x && y && *x == *y;
}

std::vector<std::string> bookFiles(const std::string& bookPath) {
    if (bookPath.empty() || bookPath == ":memory:") return {};
    return {bookPath, bookPath + "-wal", bookPath + "-shm", bookPath + "-journal"};
}

std::string writeFileSafely(const std::string& utf8Path, const WriteProducer& produce, const std::vector<std::string>& protect) {
    const std::wstring dst = wide(utf8Path);
    if (dst.empty()) throw SafeWriteError("No file name to write to.");
    checkDestination(utf8Path, dst, protect);
    // Permissions (decideOutputAcl): the temporary file is created with no security descriptor of
    // its own (the folder default). Right before it lands, an existing destination owned by the
    // current user is replaced with ReplaceFileW (its DACL, attributes and encryption are kept);
    // anything else is replaced by a move, so the output keeps the folder default.
    const std::wstring tmp = dst + L".tf-partial-" + randomSuffix();
    bool ok;
    {
        Handle h(::CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, nullptr));
        if (!h.ok()) refuse(utf8Path, "the folder cannot be written to.");
        ok = produce([&](const char* data, size_t size) {
            while (size > 0) {
                DWORD n = static_cast<DWORD>(std::min<size_t>(size, 1u << 20)), done = 0;
                if (!::WriteFile(h.h, data, n, &done, nullptr) || done != n) return false;
                data += n;
                size -= n;
            }
            return true;
        });
        ok = ok && ::FlushFileBuffers(h.h);
    }
    if (!ok) {
        ::DeleteFileW(tmp.c_str());
        throw SafeWriteError("Cannot write " + utf8Path);
    }
    // The destination may have appeared or changed while the contents were produced: it is
    // checked again immediately before the move, and once more before a single retry.
    // The ownership decision is made from this same final check. If ReplaceFileW fails part way
    // and the destination is gone, the retry sees a new file and moves into place.
    const std::string me = currentUserSid();
    AclDecision decision;
    for (int attempt = 0;; ++attempt) {
        Destination d;
        try {
            d = checkDestination(utf8Path, dst, protect);
        } catch (...) {
            ::DeleteFileW(tmp.c_str());
            throw;
        }
        decision = decideOutputAcl(d.exists, d.ownerSid, me);
        bool done = decision.acl == OutputAcl::KeepDestination
                        ? ::ReplaceFileW(dst.c_str(), tmp.c_str(), nullptr, 0, nullptr, nullptr) != FALSE
                        : ::MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
        if (done) break;
        if (attempt == 1) {
            ::DeleteFileW(tmp.c_str());
            throw SafeWriteError("Cannot write " + utf8Path);
        }
    }
    // a moved file is not a temporary file any more; a replaced one already has the old attributes
    if (decision.acl == OutputAcl::FolderDefault) ::SetFileAttributesW(dst.c_str(), FILE_ATTRIBUTE_NORMAL);
    return decision.note;
}

std::string writeFileSafely(const std::string& utf8Path, const std::string& bytes, const std::vector<std::string>& protect) {
    return writeFileSafely(utf8Path, [&](const WriteSink& sink) { return sink(bytes.data(), bytes.size()); }, protect);
}

}  // namespace tf
