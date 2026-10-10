// Every file the app writes to a path the user chose (exports, check and print PDFs, attachment
// Save as, temp copies) goes through writeFileSafely:
//  - the contents go to a temporary file next to the destination (<name>.tf-partial-<random>,
//    CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, no security descriptor of its own), flushed to disk,
//    then MoveFileExW(MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH). The destination is
//    never truncated first: a failure part way leaves it exactly as it was, and the temporary file
//    is removed.
//  - permissions: the output always gets the destination folder's default (inherited) ACL, like
//    any new file there; nothing is copied from an existing destination (it may have been planted
//    with a permissive ACL), so a restricted ACL on a file being overwritten is not kept.
//  - the destination must be a plain file or nothing: a folder, a symlink or junction (checked
//    without following it), a device path, an alternate data stream or a read-only file is
//    refused with a reason.
//  - a destination that is the same file as one being read, or as the open book (the book, its
//    -wal, -shm and -journal), is refused. Identity is the file's volume serial number and file
//    index (GetFileInformationByHandle), so another spelling, an 8.3 name, a different case, a
//    junction or a hard link to the same file is caught. All destination checks run again
//    immediately before the move, so a destination that appears or changes meanwhile is caught.
#pragma once
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace tf {

struct SafeWriteError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Receives the contents piece by piece; returns false when it cannot write.
using WriteSink = std::function<bool(const char* data, size_t size)>;
// Produces the contents into the sink; returns false on failure (nothing is replaced then).
using WriteProducer = std::function<bool(const WriteSink&)>;

// Throws SafeWriteError (the message says why) and leaves the destination untouched on failure.
void writeFileSafely(const std::string& utf8Path, const WriteProducer& produce, const std::vector<std::string>& protect = {});
void writeFileSafely(const std::string& utf8Path, const std::string& bytes, const std::vector<std::string>& protect = {});

// Whether two paths name the same existing file (volume serial number and file index).
bool sameFile(const std::string& a, const std::string& b);
// A book's files: the book and its -wal, -shm and -journal ("" / ":memory:": none).
std::vector<std::string> bookFiles(const std::string& bookPath);

}  // namespace tf
