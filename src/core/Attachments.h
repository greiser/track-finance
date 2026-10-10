// Receipts & document attachments.
//
// Any number of files or links per transaction. A file is EMBEDDED in the book by default: its
// bytes live in `attachment_blobs`, keyed by SHA-256, so the book stays a single file and an
// identical file attached twice (or to two transactions) is stored once. A LINK keeps only an
// external path or URL (GnuCash style); a file link whose target is gone shows as broken.
//
//   attachments       one row per attachment: transaction, blob (0 for a link), display name,
//                     original file name, type label, link target, mime type, size, SHA-256,
//                     date added, position in the transaction's list
//   attachment_blobs  unique contents: sha256 (unique), size, mime, data
//
// Older books gain both tables when opened; nothing else changes. Every change goes through
// makeAttachmentChange (one undoable command, possibly many attachments). Deleting a
// transaction removes its attachment rows, and makeDeleteTransaction puts them back on undo
// (Commands.cpp). Blob rows are never deleted while a book is open, so undo / redo can always
// find them again; contents no attachment uses any more are dropped the next time the book is
// opened (pruneUnusedBlobs).
#pragma once
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "Commands.h"
#include "Ledger.h"

namespace tf {

enum class AttachKind : int { Receipt = 0, Invoice, Statement, Warranty, Tax, Other };
constexpr int kAttachKindCount = 6;
const char* attachKindName(AttachKind k);  // "Receipt", "Invoice", ...
std::optional<AttachKind> attachKindFromName(const std::string& s);

struct Attachment {
    Id id = kNoId;
    Id txnId = kNoId;
    Id blobId = kNoId;       // kNoId: a link
    std::string name;        // shown name (renamable)
    std::string origName;    // the file name it was attached from
    AttachKind kind = AttachKind::Receipt;
    std::string link;        // a link's target: a file path or a URL
    std::string mime;
    int64_t size = 0;        // bytes (a file link: at the time it was linked)
    std::string sha256;      // embedded contents (a file link: at the time it was linked)
    int added = 0;           // yyyymmdd
    int position = 0;
    bool linked() const { return blobId == kNoId; }
    bool isUrl() const;      // a link to a web address rather than a file
};

// An attachment with its contents, as commands keep it for undo / redo.
struct AttachmentRecord {
    Attachment a;
    std::string bytes;  // embedded contents; empty for a link
};

// ---- helpers ----
// Mime type from the file name's extension, else from the leading bytes (PNG, JPEG, GIF, BMP,
// TIFF, WebP, PDF), else application/octet-stream.
std::string mimeFor(const std::string& fileName, const std::string& bytes = {});
bool isImageMime(const std::string& mime);
// The type a file most likely is from its name ("invoice_123.pdf" -> Invoice, "statement" ->
// Statement, "warranty" -> Warranty, "1099" / "w-2" / "tax" -> Tax), else Receipt.
AttachKind guessKind(const std::string& fileName);
// "12.4 KB", "1.2 MB", "820 bytes"
std::string formatSize(int64_t bytes);
// A file link whose file no longer exists (URLs are never reported broken).
bool linkBroken(const Attachment& a);
// The file-name part of a path or URL.
std::string baseName(const std::string& path);
// Reads a whole file (UTF-8 path). nullopt when it cannot be read.
std::optional<std::string> readFileBytes(const std::string& path);
bool writeFileBytes(const std::string& path, const std::string& bytes);

// ---- reading ----
std::vector<Attachment> attachmentsFor(const Ledger& l, Id txnId);  // in position order
std::optional<Attachment> attachment(const Ledger& l, Id id);
std::string attachmentBytes(const Ledger& l, const Attachment& a);    // embedded contents ("" for a link)
AttachmentRecord captureAttachment(const Ledger& l, Id id);
std::vector<AttachmentRecord> captureAttachmentsFor(const Ledger& l, Id txnId);
// Count per transaction (only transactions that have attachments).
std::map<Id, int> attachmentCounts(const Ledger& l);
// Per transaction: how many, and whether any file link is broken (for register indicators).
struct AttachSummary {
    int count = 0;
    int broken = 0;
    int images = 0;
};
std::map<Id, AttachSummary> attachmentSummaries(const Ledger& l);

// Every attachment in the book with its transaction, for the Attachments list.
struct AttachmentListRow {
    Attachment a;
    Date date;
    std::string payee;
    std::string memo;
    Id accountId = kNoId;        // the register account (first asset / liability side)
    std::string accountName;     // its leaf name
    Money amount;                // that account's side (money out negative)
    bool broken = false;
};
std::vector<AttachmentListRow> listAllAttachments(const Ledger& l);  // newest transaction first

struct AttachmentStats {
    int attachments = 0;          // rows
    int files = 0;                // embedded rows
    int links = 0;
    int broken = 0;
    int transactions = 0;         // transactions with at least one
    int64_t storedBytes = 0;      // unique contents kept in the book (what the book really holds)
    int64_t attachedBytes = 0;    // sum of every embedded attachment's size (before dedupe)
};
AttachmentStats attachmentStats(const Ledger& l);

// ---- storage (commands below wrap these) ----
// Stores contents once (dedupe by SHA-256); returns the blob id.
Id storeBlob(Ledger& l, const std::string& bytes, const std::string& mime);
// Writes the record (same id when set, else a new one; embedded contents stored via storeBlob,
// which fills a.blobId, a.sha256, a.size). Returns the attachment id.
Id writeAttachment(Ledger& l, AttachmentRecord& r);
void eraseAttachment(Ledger& l, Id id);
// Drops contents no attachment uses (run when a book is opened). Returns how many.
int pruneUnusedBlobs(Ledger& l);

// A new embedded attachment from bytes (name, mime, kind guessed; added = today).
AttachmentRecord newEmbedded(Id txnId, const std::string& fileName, std::string bytes, Date today,
                             std::optional<AttachKind> kind = std::nullopt);
// A new link to a file path or URL (size and hash read from the file when it exists).
AttachmentRecord newLink(Id txnId, const std::string& target, Date today, std::optional<AttachKind> kind = std::nullopt);

// ---- undoable changes ----
// One command for any set of changes: before == nullopt adds `after`; after == nullopt removes
// `before`; both: replaces (rename, retype, replace contents, relink). Label is what Undo says.
struct AttachmentChange {
    std::optional<AttachmentRecord> before, after;
};
std::unique_ptr<Command> makeAttachmentChange(std::string label, std::vector<AttachmentChange> changes,
                                              std::shared_ptr<std::vector<Id>> createdIds = nullptr);
// Convenience wrappers.
std::unique_ptr<Command> makeAddAttachments(std::vector<AttachmentRecord> recs, std::shared_ptr<std::vector<Id>> createdIds = nullptr);
std::unique_ptr<Command> makeRemoveAttachment(const Ledger& l, Id id);
std::unique_ptr<Command> makeUpdateAttachment(const Ledger& l, const Attachment& after, std::string label);
std::unique_ptr<Command> makeReplaceAttachment(const Ledger& l, Id id, const std::string& fileName, std::string bytes);

}  // namespace tf
