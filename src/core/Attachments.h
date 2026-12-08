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
#include <functional>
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
// Where a link points. Books are shared, so a link is untrusted: only a LocalFile is ever touched
// without the user asking (exists checks, thumbnails); a network path (\\host\share, //host,
// file://host/...) or anything else is "not checked" until the user opens it.
// Only http, https and mailto are ever handed to the shell (after the user confirms); every
// other scheme (ms-msdt:, search-ms:, shell:, javascript:, ...) and anything that does not
// resolve cleanly is Refused. A file: URL in any spelling and a bare path resolve to a
// filesystem path, classified as a local drive or a network path.
enum class LinkPlace { LocalFile, NetworkPath, WebUrl, Mail, Refused };
struct LinkTarget {
    LinkPlace place = LinkPlace::Refused;
    std::string path;    // LocalFile / NetworkPath: the filesystem path (backslashes)
    std::string url;     // WebUrl / Mail: the cleaned link
    std::string scheme;  // lower case, "" for a bare path
    std::string host;    // WebUrl: the host the URL goes to; Mail: the address (shown in the confirmation)
};
LinkTarget resolveLink(const std::string& link);

// What "Open" may do with an attachment, decided in one place and failing closed. `target` is the
// only string the UI may hand to the shell: a decoded local or UNC path from resolveLink, a
// cleaned http / https / mailto URL, or (OpenEmbeddedTemp) the sanitized temp file name.
enum class OpenAction { Refuse, OpenLocalFile, ConfirmNetworkFile, ConfirmWebUrl, ConfirmMail, OpenEmbeddedTemp };
enum class RefuseReason { None, LinkKind, Program, FileType };
struct OpenDecision {
    OpenAction action = OpenAction::Refuse;
    std::string target;
    RefuseReason reason = RefuseReason::None;
    std::string folderPath;  // Refuse of a file type on a local link: the file, for "Show in folder"
    std::string confirmType; // an Office document: confirm first, naming this type ("Word document")
    std::string host;        // ConfirmWebUrl: the site; ConfirmMail: the address (shown on its own)
};
// Which files the app hands to the shell: an allowlist (the denylist in isRiskyFileName can never
// be complete). Viewable: pdf, png, jpg, jpeg, gif, bmp, tif, tiff, webp, heic, txt. Office: docx,
// xlsx, pptx, odt, ods, and csv (a spreadsheet app opens it), only after a confirmation naming the type. Everything else,
// including no extension, a name ending in a dot or space, and macro-enabled Office files, is
// Blocked. Case-insensitive, on the last extension of the resolved path.
enum class FileTypeClass { Viewable, Office, Blocked };
FileTypeClass openableType(const std::string& path, std::string* label = nullptr);
OpenDecision decideOpen(const Attachment& a);
// How an attachment may be previewed. Only raster images decoded in the app and PDFs rendered by
// Windows.Data.Pdf; never a shell thumbnail handler over book-supplied bytes. A link is previewed
// only when it resolves to a local-drive file. Decided on the (resolved) name's last extension.
enum class PreviewKind { None, Image, Pdf };
PreviewKind previewKind(const Attachment& a);
// Whether the user must confirm before the shell gets the target: a network file, a web or mail
// link, or an Office document (confirmType). A Refuse is never approved at all.
bool needsApproval(const OpenDecision& d);
LinkPlace linkPlace(const std::string& link);
// "C:\..." or "C:/..." (a drive letter, not a device path such as \\?\ or \\.\).
bool isLocalDrivePath(const std::string& path);
// A file the shell would run rather than show: an executable or script extension (.exe, .bat,
// .cmd, .ps1, .vbs, .js, .hta, .msi, .lnk, .url, .scr, .cpl, .reg, .jar, ...), or no extension.
bool isRiskyFileName(const std::string& name);
// A plain file name for a temp copy: no path separators or reserved characters, no device name
// (CON, NUL, COM1, ...), no trailing dots or spaces; the original's extension kept when the
// display name has none. Never empty.
std::string safeTempFileName(const std::string& name, const std::string& origName);
// A file link whose file no longer exists. Only local-drive links are checked: URLs and network
// or unknown locations are never reported broken (they are not looked at automatically).
bool linkBroken(const Attachment& a);
// A file link the app does not check by itself (network or unknown location).
bool linkUnchecked(const Attachment& a);
// The file-name part of a path or URL.
std::string baseName(const std::string& path);
// Reads a whole file (UTF-8 path). nullopt when it cannot be read, or (maxBytes > 0) when it
// is larger than maxBytes (checked before anything is read).
std::optional<std::string> readFileBytes(const std::string& path, int64_t maxBytes = 0);

// Largest file read to preview it (a linked file; an embedded one is already in memory).
// (Decoding image previews: ImageDecode.h.)
constexpr int64_t kMaxPreviewFileBytes = 200LL * 1024 * 1024;
// Largest file embedded in a book (a larger one is linked instead). Checked before it is read.
constexpr int64_t kMaxEmbedBytes = 200LL * 1024 * 1024;
bool writeFileBytes(const std::string& path, const std::string& bytes);

// ---- reading ----
std::vector<Attachment> attachmentsFor(const Ledger& l, Id txnId);  // in position order
std::optional<Attachment> attachment(const Ledger& l, Id id);
std::string attachmentBytes(const Ledger& l, const Attachment& a);    // embedded contents ("" for a link)
// How many bytes the embedded contents really are (the stored blob, not the size column): checked
// before the contents are read to preview them.
int64_t attachmentBlobSize(const Ledger& l, const Attachment& a);
// The embedded contents when they are at most maxBytes long (by the real length, in the same
// statement that reads them); nullopt when larger or missing.
std::optional<std::string> attachmentBytesUpTo(const Ledger& l, const Attachment& a, int64_t maxBytes);
// Streams the embedded contents in 1 MB pieces (never whole in memory) to sink; returns the
// SHA-256 of exactly what was streamed, or nullopt (missing, unreadable, or sink returned false).
std::optional<std::string> streamAttachment(const Ledger& l, const Attachment& a,
                                            const std::function<bool(const char*, size_t)>& sink);
// Writes the embedded contents to path, streamed; the SHA-256 of what was written, or nullopt.
// note (optional) receives writeFileSafely's note for the status message (SafeWrite.h).
std::optional<std::string> saveAttachmentTo(const Ledger& l, const Attachment& a, const std::string& path, std::string* note = nullptr);
// Copies a file to path, streamed (a linked attachment's Save as), never over the source or the
// protected files (the open book). False on any error; the destination is then untouched.
bool copyFileStreamed(const std::string& from, const std::string& to, std::vector<std::string> protect = {}, std::string* note = nullptr);
// SHA-256 of a file, streamed; nullopt when it cannot be read.
std::optional<std::string> fileSha256(const std::string& path);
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
