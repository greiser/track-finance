// Every file the app writes to a path the user chose (exports, check and print PDFs, attachment
// Save as, temp copies) goes through writeFileSafely:
//  - the contents go to a temporary file next to the destination (<name>.tf-partial-<random>,
//    CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY), flushed to disk, then
//    MoveFileExW(MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH). The destination is never
//    truncated first: a failure part way leaves it exactly as it was, and the temporary file is
//    removed.
//  - permissions (decideOutputAcl): the destination is opened once (not following links) and its
//    kind, identity, attributes, owner and DACL are read through that one handle. If the owner SID
//    equals the current token's user SID, its DACL is set on the temporary file through its handle
//    before any data is written: a protected DACL whole (PROTECTED_DACL_SECURITY_INFORMATION), an
//    inheriting one as its explicit ACEs only (UNPROTECTED_DACL_SECURITY_INFORMATION, so Windows
//    adds the folder's inherited ACEs again and the file keeps following its folder). If that file
//    was encrypted (EFS), the temporary file is created encrypted and checked; if it cannot be, the
//    save fails rather than write plaintext. Otherwise (another owner, an owner that cannot be
//    read) or for a new file, the output keeps the folder's default inherited ACL (an encrypted
//    folder encrypts it by itself); for another owner the returned note says so, for the status
//    message. A swap after the capture only means someone else's file is replaced by ours carrying
//    the user's own DACL. Attributes other than read-only (refused) and encryption are not carried over.
//  - after the move the destination is opened again: it must be the very file written (volume
//    serial and file index) with the DACL intended, or SafeWriteError says what changed.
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
    KeepDestination,  // the user's own file: its captured DACL is applied to the output
    FolderDefault,    // nothing applied: the folder's default inherited ACL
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

// Tests only: called right after the move, before the result is verified (to simulate a swap or
// a permission change at that moment). Empty in the app.
extern std::function<void(const std::string& utf8Path)> safeWriteAfterMoveHook;

// Whether two paths name the same existing file (volume serial number and file index).
bool sameFile(const std::string& a, const std::string& b);
// A book's files: the book and its -wal, -shm and -journal ("" / ":memory:": none).
std::vector<std::string> bookFiles(const std::string& bookPath);

}  // namespace tf
