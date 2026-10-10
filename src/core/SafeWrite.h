// Every file the app writes to a path the user chose (exports, check and print PDFs, attachment
// Save as, temp copies) goes through writeFileSafely:
//  - the contents go to a temporary file next to the destination (<name>.tf-partial-<random>,
//    CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, no security descriptor of its own), flushed to disk,
//    then it replaces the destination in one step (see permissions below). The destination is
//    never truncated first: a failure part way leaves it exactly as it was, and the temporary file
//    is removed.
//  - permissions (decideOutputAcl): an existing destination owned by the current user (owner SID
//    equal to the token's user SID) is replaced with ReplaceFileW, which keeps its DACL,
//    attributes and encryption. A destination owned by anyone else (it may have been planted with
//    a permissive ACL), or one whose owner cannot be read, is replaced with
//    MoveFileExW(MOVEFILE_REPLACE_EXISTING) and gets the folder's default inherited ACL, like a new
//    file; the returned note says so, for the status message. A new file gets the folder default.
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

// How the output's permissions are chosen when it lands on the destination.
enum class OutputAcl {
    KeepDestination,  // ReplaceFileW: the existing file's DACL, attributes and encryption stay
    FolderDefault,    // MoveFileExW(REPLACE_EXISTING): the folder's default inherited ACL
};
struct AclDecision {
    OutputAcl acl = OutputAcl::FolderDefault;
    std::string note;  // for the status message; empty when nothing worth saying
};
// destinationExists: a file is there now. ownerSid: its owner as a string SID ("S-1-5-21-...";
// empty when it cannot be read). userSid: the current token's user SID. Pure: no system calls.
AclDecision decideOutputAcl(bool destinationExists, const std::string& ownerSid, const std::string& userSid);

// Throws SafeWriteError (the message says why) and leaves the destination untouched on failure.
// Returns a note for the status message (empty when there is nothing to say), e.g. that a file
// owned by another account now has the folder's default permissions.
std::string writeFileSafely(const std::string& utf8Path, const WriteProducer& produce, const std::vector<std::string>& protect = {});
std::string writeFileSafely(const std::string& utf8Path, const std::string& bytes, const std::vector<std::string>& protect = {});

// Whether two paths name the same existing file (volume serial number and file index).
bool sameFile(const std::string& a, const std::string& b);
// A book's files: the book and its -wal, -shm and -journal ("" / ":memory:": none).
std::vector<std::string> bookFiles(const std::string& bookPath);

}  // namespace tf
