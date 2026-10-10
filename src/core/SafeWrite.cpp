#include "SafeWrite.h"

#include <windows.h>
#include <aclapi.h>
#include <sddl.h>

#include <algorithm>
#include <functional>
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

struct Destination {
    bool exists = false;
    std::string ownerSid;      // "" when there is none or it cannot be read
    std::vector<BYTE> dacl;    // to apply: the whole DACL if protected, else its explicit ACEs (empty: nothing)
    bool daclProtected = false;
    bool daclUnusable = false;  // the explicit ACEs could not be rebuilt into an ACL
    bool encrypted = false;     // FILE_ATTRIBUTE_ENCRYPTED (EFS)
};

// Owner and DACL of an open file, read together through the handle that was checked.
void securityOf(const Handle& h, Destination& out) {
    PSID owner = nullptr;
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (::GetSecurityInfo(h.h, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, nullptr, &dacl, nullptr, &sd) !=
        ERROR_SUCCESS)
        return;
    out.ownerSid = sidString(owner);
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    if (::GetSecurityDescriptorControl(sd, &control, &revision)) out.daclProtected = (control & SE_DACL_PROTECTED) != 0;
    if (dacl && out.daclProtected) {
        // protected: the whole DACL, applied with PROTECTED_DACL_SECURITY_INFORMATION
        auto* p = reinterpret_cast<const BYTE*>(dacl);
        out.dacl.assign(p, p + dacl->AclSize);
    } else if (dacl) {
        // inheriting: only the explicit ACEs (no INHERITED_ACE), applied with
        // UNPROTECTED_DACL_SECURITY_INFORMATION so Windows adds the folder's inherited ACEs again
        // and the file keeps following its folder. None: exactly the folder default, nothing applied.
        std::vector<ACE_HEADER*> explicitAces;
        DWORD size = sizeof(ACL);
        for (DWORD i = 0; i < dacl->AceCount; ++i) {
            void* ace = nullptr;
            if (!::GetAce(dacl, i, &ace)) continue;
            auto* hdr = static_cast<ACE_HEADER*>(ace);
            if (hdr->AceFlags & INHERITED_ACE) continue;
            explicitAces.push_back(hdr);
            size += hdr->AceSize;
        }
        if (!explicitAces.empty()) {
            size = (size + 3) & ~3u;  // DWORD aligned
            std::vector<BYTE> buf(size);
            auto* acl = reinterpret_cast<PACL>(buf.data());
            bool ok = ::InitializeAcl(acl, size, ACL_REVISION_DS) != FALSE;
            for (auto* hdr : explicitAces) ok = ok && ::AddAce(acl, ACL_REVISION_DS, MAXDWORD, hdr, hdr->AceSize);
            if (ok) out.dacl = std::move(buf);
            else out.daclUnusable = true;
        }
    }
    ::LocalFree(sd);
}

// The DACL of an open file in SDDL (protected flag included), for comparing two files.
std::string daclText(HANDLE h) {
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (::GetSecurityInfo(h, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &dacl, nullptr, &sd) != ERROR_SUCCESS) return {};
    LPWSTR w = nullptr;
    std::string s;
    if (::ConvertSecurityDescriptorToStringSecurityDescriptorW(sd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &w, nullptr)) {
        s = narrow(w);
        ::LocalFree(w);
    }
    ::LocalFree(sd);
    return s;
}

// What the destination is: a plain file, or nothing yet. Run first and again right before the move.
Destination checkDestination(const std::string& utf8Path, const std::wstring& dst, const std::vector<std::string>& protect) {
    // no device path (\\?\, \\.\), no alternate data stream ("a.csv:hidden"), no wildcard
    if (dst.size() >= 4 && (dst[0] == L'\\' || dst[0] == L'/') && (dst[1] == L'\\' || dst[1] == L'/') && (dst[2] == L'?' || dst[2] == L'.'))
        refuse(utf8Path, "that is a device path.");
    if (dst.find(L':', dst.size() >= 2 && dst[1] == L':' ? 2 : 0) != std::wstring::npos) refuse(utf8Path, "that names a part of a file, not a file.");
    if (dst.find_first_of(L"*?\"<>|") != std::wstring::npos) refuse(utf8Path, "that is not a file name.");
    // the destination itself, never what a symlink or junction points to; READ_CONTROL for its
    // owner and DACL when allowed (without it the owner is unknown and treated as someone else's).
    // Kind, identity, owner and DACL all come from this one handle.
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
        out.encrypted = (info->dwFileAttributes & FILE_ATTRIBUTE_ENCRYPTED) != 0;
        if (canReadOwner) securityOf(h, out);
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

std::function<void(const std::string&)> safeWriteAfterMoveHook;

std::string writeFileSafely(const std::string& utf8Path, const WriteProducer& produce, const std::vector<std::string>& protect) {
    const std::wstring dst = wide(utf8Path);
    if (dst.empty()) throw SafeWriteError("No file name to write to.");
    // 1-2. The destination, opened once (not following links): its kind, identity, attributes,
    // owner and DACL. My own file: the output gets its DACL (a protected DACL whole; an inheriting
    // one as its explicit ACEs, so the folder's inherited ACEs are added again) and, if it was
    // encrypted (EFS), is encrypted too. Anyone else's, an unreadable owner, or a new file: the
    // folder default (nothing applied; an encrypted folder encrypts new files by itself). A swap
    // after this point only means someone else's file is replaced by ours carrying my own DACL.
    // Other attributes (hidden, ...) are not carried over; read-only is refused.
    const Destination before = checkDestination(utf8Path, dst, protect);
    const AclDecision decision = decideOutputAcl(before.exists, before.ownerSid, currentUserSid());
    const bool mine = decision.acl == OutputAcl::KeepDestination;
    if (mine && before.daclUnusable) refuse(utf8Path, "its permissions could not be copied to the new contents, so nothing was written.");
    const bool applyDacl = mine && !before.dacl.empty();
    const bool encrypt = mine && before.encrypted;
    // 3. The temporary file next to it; encryption from creation, and the DACL set through its
    // handle, before any data is written.
    const std::wstring tmp = dst + L".tf-partial-" + randomSuffix();
    bool ok;
    FileId written{};
    std::string intendedDacl;
    {
        Handle h(::CreateFileW(tmp.c_str(), GENERIC_WRITE | READ_CONTROL | WRITE_DAC, 0, nullptr, CREATE_NEW,
                               FILE_ATTRIBUTE_TEMPORARY | (encrypt ? FILE_ATTRIBUTE_ENCRYPTED : 0), nullptr));
        if (!h.ok()) {
            if (encrypt) refuse(utf8Path, "it is encrypted and the new contents could not be encrypted, so nothing was written.");
            refuse(utf8Path, "the folder cannot be written to.");
        }
        auto info = infoOf(h);
        if (encrypt && (!info || !(info->dwFileAttributes & FILE_ATTRIBUTE_ENCRYPTED))) {
            ::CloseHandle(h.h);
            h.h = INVALID_HANDLE_VALUE;
            ::DeleteFileW(tmp.c_str());
            refuse(utf8Path, "it is encrypted and the new contents could not be encrypted, so nothing was written.");
        }
        ok = info.has_value();
        if (info) written = FileId{info->dwVolumeSerialNumber, info->nFileIndexHigh, info->nFileIndexLow};
        if (ok && applyDacl) {
            std::vector<BYTE> acl = before.dacl;  // SetSecurityInfo takes a non-const ACL
            SECURITY_INFORMATION si = DACL_SECURITY_INFORMATION |
                                      (before.daclProtected ? PROTECTED_DACL_SECURITY_INFORMATION : UNPROTECTED_DACL_SECURITY_INFORMATION);
            ok = ::SetSecurityInfo(h.h, SE_FILE_OBJECT, si, nullptr, nullptr, reinterpret_cast<PACL>(acl.data()), nullptr) == ERROR_SUCCESS;
        }
        if (ok) intendedDacl = daclText(h.h);
        ok = ok && !intendedDacl.empty() && produce([&](const char* data, size_t size) {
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
    // 4. The destination may have appeared or changed while the contents were produced: every
    // check (kind, read-only, the source and the open book) runs again immediately before the move,
    // and once more before a single retry.
    for (int attempt = 0;; ++attempt) {
        try {
            checkDestination(utf8Path, dst, protect);
        } catch (...) {
            ::DeleteFileW(tmp.c_str());
            throw;
        }
        if (::MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) break;
        if (attempt == 1) {
            ::DeleteFileW(tmp.c_str());
            throw SafeWriteError("Cannot write " + utf8Path);
        }
    }
    if (safeWriteAfterMoveHook) safeWriteAfterMoveHook(utf8Path);
    // 5. What is at the destination now must be the file just written, with the DACL intended.
    {
        Handle h(::CreateFileW(dst.c_str(), FILE_READ_ATTRIBUTES | READ_CONTROL, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                               OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        auto info = infoOf(h);
        if (!info || !(FileId{info->dwVolumeSerialNumber, info->nFileIndexHigh, info->nFileIndexLow} == written))
            throw SafeWriteError("Cannot write " + utf8Path + ": the file was replaced by something else while it was saved. Check it, and save again.");
        if (daclText(h.h) != intendedDacl)
            throw SafeWriteError("Cannot write " + utf8Path + ": its permissions were changed while it was saved. Check them, and save again.");
    }
    ::SetFileAttributesW(dst.c_str(), FILE_ATTRIBUTE_NORMAL);  // not a temporary file any more
    return decision.note;
}

std::string writeFileSafely(const std::string& utf8Path, const std::string& bytes, const std::vector<std::string>& protect) {
    return writeFileSafely(utf8Path, [&](const WriteSink& sink) { return sink(bytes.data(), bytes.size()); }, protect);
}

}  // namespace tf
