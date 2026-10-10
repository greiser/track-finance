#include "SafeWrite.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <optional>
#include <random>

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

std::optional<FileId> fileId(const std::wstring& path) {
    HANDLE h = ::CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                             FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return std::nullopt;
    BY_HANDLE_FILE_INFORMATION info{};
    bool ok = ::GetFileInformationByHandle(h, &info) != 0;
    ::CloseHandle(h);
    if (!ok) return std::nullopt;
    return FileId{info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow};
}

std::wstring randomSuffix() {
    std::random_device rd;
    wchar_t buf[32];
    std::swprintf(buf, 32, L"%08x%08x", rd(), rd());
    return buf;
}

}  // namespace

bool sameFile(const std::string& a, const std::string& b) {
    auto x = fileId(wide(a)), y = fileId(wide(b));
    return x && y && *x == *y;
}

std::vector<std::string> bookFiles(const std::string& bookPath) {
    if (bookPath.empty() || bookPath == ":memory:") return {};
    return {bookPath, bookPath + "-wal", bookPath + "-shm", bookPath + "-journal"};
}

void writeFileSafely(const std::string& utf8Path, const WriteProducer& produce, const std::vector<std::string>& protect) {
    const std::wstring dst = wide(utf8Path);
    if (dst.empty()) throw SafeWriteError("No file name to write to.");
    // never the file being read, nor the open book
    if (auto d = fileId(dst)) {
        for (auto& p : protect)
            if (auto q = fileId(wide(p)); q && *q == *d)
                throw SafeWriteError("Cannot write " + utf8Path + ": it is the file being read or the open book. Choose another file.");
    }
    const std::wstring tmp = dst + L".tf-partial-" + randomSuffix();
    HANDLE h = ::CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) throw SafeWriteError("Cannot write " + utf8Path);
    bool ok = produce([&](const char* data, size_t size) {
        while (size > 0) {
            DWORD n = static_cast<DWORD>(std::min<size_t>(size, 1u << 20)), done = 0;
            if (!::WriteFile(h, data, n, &done, nullptr) || done != n) return false;
            data += n;
            size -= n;
        }
        return true;
    });
    ok = ok && ::FlushFileBuffers(h);
    ::CloseHandle(h);
    if (ok) ok = ::MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    if (!ok) {
        ::DeleteFileW(tmp.c_str());
        throw SafeWriteError("Cannot write " + utf8Path);
    }
}

void writeFileSafely(const std::string& utf8Path, const std::string& bytes, const std::vector<std::string>& protect) {
    writeFileSafely(utf8Path, [&](const WriteSink& sink) { return sink(bytes.data(), bytes.size()); }, protect);
}

}  // namespace tf
