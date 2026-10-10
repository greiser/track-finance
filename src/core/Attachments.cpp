#include "Attachments.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

#include "Sha256.h"

namespace tf {

namespace {
std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::filesystem::path u8path(const std::string& s) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

const char* kSelect = "SELECT id,txn_id,blob_id,name,orig_name,kind,link,mime,size,sha256,added,position FROM attachments";

Attachment fromRow(Stmt& st) {
    Attachment a;
    a.id = st.i64(0);
    a.txnId = st.i64(1);
    a.blobId = st.i64(2);
    a.name = st.str(3);
    a.origName = st.str(4);
    int k = st.i32(5);
    a.kind = k >= 0 && k < kAttachKindCount ? static_cast<AttachKind>(k) : AttachKind::Other;
    a.link = st.str(6);
    a.mime = st.str(7);
    a.size = st.i64(8);
    a.sha256 = st.str(9);
    a.added = st.i32(10);
    a.position = st.i32(11);
    return a;
}
}  // namespace

const char* attachKindName(AttachKind k) {
    switch (k) {
        case AttachKind::Receipt: return "Receipt";
        case AttachKind::Invoice: return "Invoice";
        case AttachKind::Statement: return "Statement";
        case AttachKind::Warranty: return "Warranty";
        case AttachKind::Tax: return "Tax";
        case AttachKind::Other: return "Other";
    }
    return "Other";
}

std::optional<AttachKind> attachKindFromName(const std::string& s) {
    auto l = lower(s);
    for (int i = 0; i < kAttachKindCount; ++i)
        if (lower(attachKindName(static_cast<AttachKind>(i))) == l) return static_cast<AttachKind>(i);
    return std::nullopt;
}

bool Attachment::isUrl() const {
    if (!linked()) return false;
    auto p = link.find("://");
    if (p == std::string::npos || p < 2) return false;
    return lower(link.substr(0, p)) != "file";
}

std::string mimeFor(const std::string& fileName, const std::string& bytes) {
    auto dot = fileName.find_last_of('.');
    std::string ext = dot == std::string::npos ? std::string() : lower(fileName.substr(dot + 1));
    static const std::map<std::string, std::string> byExt = {
        {"png", "image/png"},        {"jpg", "image/jpeg"},       {"jpeg", "image/jpeg"},     {"jpe", "image/jpeg"},
        {"gif", "image/gif"},        {"bmp", "image/bmp"},        {"tif", "image/tiff"},      {"tiff", "image/tiff"},
        {"webp", "image/webp"},      {"heic", "image/heic"},      {"ico", "image/x-icon"},    {"pdf", "application/pdf"},
        {"txt", "text/plain"},       {"csv", "text/csv"},         {"htm", "text/html"},       {"html", "text/html"},
        {"xml", "application/xml"},  {"json", "application/json"}, {"eml", "message/rfc822"}, {"msg", "application/vnd.ms-outlook"},
        {"zip", "application/zip"},  {"doc", "application/msword"}, {"rtf", "application/rtf"},
        {"docx", "application/vnd.openxmlformats-officedocument.wordprocessingml.document"},
        {"xls", "application/vnd.ms-excel"},
        {"xlsx", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet"},
        {"ofx", "application/x-ofx"}, {"qfx", "application/x-ofx"}, {"qif", "application/qif"}};
    if (auto it = byExt.find(ext); it != byExt.end()) return it->second;
    auto starts = [&](const char* sig, size_t n) { return bytes.size() >= n && bytes.compare(0, n, sig, n) == 0; };
    if (starts("\x89PNG\r\n\x1a\n", 8)) return "image/png";
    if (starts("\xFF\xD8\xFF", 3)) return "image/jpeg";
    if (starts("GIF8", 4)) return "image/gif";
    if (starts("BM", 2)) return "image/bmp";
    if (starts("II*\0", 4) || starts("MM\0*", 4)) return "image/tiff";
    if (starts("RIFF", 4) && bytes.size() >= 12 && bytes.compare(8, 4, "WEBP") == 0) return "image/webp";
    if (starts("%PDF", 4)) return "application/pdf";
    return "application/octet-stream";
}

bool isImageMime(const std::string& mime) { return mime.rfind("image/", 0) == 0; }

AttachKind guessKind(const std::string& fileName) {
    auto n = lower(baseName(fileName));
    auto has = [&](const char* w) { return n.find(w) != std::string::npos; };
    if (has("invoice") || has("inv_") || has("quote")) return AttachKind::Invoice;
    if (has("statement") || has("stmt") || has("bill")) return AttachKind::Statement;
    if (has("warranty") || has("guarantee") || has("manual")) return AttachKind::Warranty;
    if (has("1099") || has("w-2") || has("w2_") || has("tax") || has("1098") || has("rx_summary")) return AttachKind::Tax;
    return AttachKind::Receipt;
}

std::string formatSize(int64_t b) {
    char buf[64];
    if (b < 1024) std::snprintf(buf, sizeof buf, "%lld bytes", static_cast<long long>(b));
    else if (b < 1024 * 1024) std::snprintf(buf, sizeof buf, "%.1f KB", static_cast<double>(b) / 1024.0);
    else if (b < 1024LL * 1024 * 1024) std::snprintf(buf, sizeof buf, "%.1f MB", static_cast<double>(b) / (1024.0 * 1024.0));
    else std::snprintf(buf, sizeof buf, "%.2f GB", static_cast<double>(b) / (1024.0 * 1024.0 * 1024.0));
    return buf;
}

std::string baseName(const std::string& path) {
    std::string p = path;
    while (!p.empty() && (p.back() == '/' || p.back() == '\\')) p.pop_back();
    auto q = p.find_first_of("?#");
    if (p.find("://") != std::string::npos && q != std::string::npos) p = p.substr(0, q);
    auto s = p.find_last_of("/\\");
    return s == std::string::npos ? p : p.substr(s + 1);
}

namespace {
// A file link's path: plain path, or a file:// URI.
std::string linkPath(const std::string& link) {
    std::string p = link;
    if (lower(p.substr(0, 7)) == "file://") {
        p = p.substr(7);
        if (p.size() >= 3 && p[0] == '/' && p[2] == ':') p = p.substr(1);  // file:///C:/...
        std::string out;
        for (size_t i = 0; i < p.size(); ++i) {
            if (p[i] == '%' && i + 2 < p.size() && std::isxdigit(static_cast<unsigned char>(p[i + 1])) &&
                std::isxdigit(static_cast<unsigned char>(p[i + 2]))) {
                out += static_cast<char>(std::stoi(p.substr(i + 1, 2), nullptr, 16));
                i += 2;
            } else {
                out += p[i];
            }
        }
        p = out;
    }
    return p;
}
}  // namespace

bool linkBroken(const Attachment& a) {
    if (!a.linked() || a.isUrl()) return false;
    std::error_code ec;
    return !std::filesystem::exists(u8path(linkPath(a.link)), ec);
}

std::optional<std::string> readFileBytes(const std::string& path) {
    std::ifstream f(u8path(linkPath(path)), std::ios::binary);
    if (!f) return std::nullopt;
    std::ostringstream ss;
    ss << f.rdbuf();
    if (f.bad()) return std::nullopt;
    return ss.str();
}

bool writeFileBytes(const std::string& path, const std::string& bytes) {
    std::ofstream f(u8path(path), std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    f.close();
    return !f.fail();
}

// ---------------------------------------------------------------- reading

std::vector<Attachment> attachmentsFor(const Ledger& l, Id txnId) {
    std::vector<Attachment> out;
    auto st = l.db().prepare(std::string(kSelect) + " WHERE txn_id=? ORDER BY position,id");
    st.bind(1, txnId);
    while (st.step()) out.push_back(fromRow(st));
    return out;
}

std::optional<Attachment> attachment(const Ledger& l, Id id) {
    auto st = l.db().prepare(std::string(kSelect) + " WHERE id=?");
    st.bind(1, id);
    if (!st.step()) return std::nullopt;
    return fromRow(st);
}

std::string attachmentBytes(const Ledger& l, const Attachment& a) {
    if (a.linked()) return {};
    auto st = l.db().prepare("SELECT data FROM attachment_blobs WHERE id=?");
    st.bind(1, a.blobId);
    return st.step() ? st.blob(0) : std::string();
}

AttachmentRecord captureAttachment(const Ledger& l, Id id) {
    AttachmentRecord r;
    if (auto a = attachment(l, id)) {
        r.a = *a;
        r.bytes = attachmentBytes(l, *a);
    }
    return r;
}

std::vector<AttachmentRecord> captureAttachmentsFor(const Ledger& l, Id txnId) {
    std::vector<AttachmentRecord> out;
    for (auto& a : attachmentsFor(l, txnId)) out.push_back(AttachmentRecord{a, attachmentBytes(l, a)});
    return out;
}

std::map<Id, int> attachmentCounts(const Ledger& l) {
    std::map<Id, int> out;
    auto st = l.db().prepare("SELECT txn_id,COUNT(*) FROM attachments GROUP BY txn_id");
    while (st.step()) out[st.i64(0)] = st.i32(1);
    return out;
}

std::map<Id, AttachSummary> attachmentSummaries(const Ledger& l) {
    std::map<Id, AttachSummary> out;
    auto st = l.db().prepare(kSelect);
    while (st.step()) {
        auto a = fromRow(st);
        auto& s = out[a.txnId];
        s.count++;
        if (linkBroken(a)) s.broken++;
        if (isImageMime(a.mime)) s.images++;
    }
    return out;
}

std::vector<AttachmentListRow> listAllAttachments(const Ledger& l) {
    std::vector<AttachmentListRow> out;
    std::map<Id, std::vector<Attachment>> byTxn;
    {
        auto st = l.db().prepare(std::string(kSelect) + " ORDER BY txn_id,position,id");
        while (st.step()) {
            auto a = fromRow(st);
            byTxn[a.txnId].push_back(a);
        }
    }
    for (auto& [txnId, list] : byTxn) {
        auto t = l.transaction(txnId);
        if (!t) continue;  // (never: deleting a transaction removes its rows)
        Id acct = kNoId;
        for (auto& s : t->splits) {
            auto* a = l.account(s.accountId);
            if (a && (a->type == AccountType::Asset || a->type == AccountType::Liability)) {
                acct = s.accountId;
                break;
            }
        }
        if (acct == kNoId && !t->splits.empty()) acct = t->splits.front().accountId;
        for (auto& a : list) {
            AttachmentListRow r;
            r.a = a;
            r.date = t->date;
            r.payee = t->payee;
            r.memo = t->memo;
            r.accountId = acct;
            if (auto* ac = l.account(acct)) r.accountName = ac->name;
            r.amount = t->amountFor(acct);
            r.broken = linkBroken(a);
            out.push_back(std::move(r));
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const AttachmentListRow& x, const AttachmentListRow& y) {
        if (x.date != y.date) return x.date > y.date;
        if (x.a.txnId != y.a.txnId) return x.a.txnId > y.a.txnId;
        return x.a.position < y.a.position;
    });
    return out;
}

AttachmentStats attachmentStats(const Ledger& l) {
    AttachmentStats s;
    std::set<Id> txns;
    auto st = l.db().prepare(kSelect);
    while (st.step()) {
        auto a = fromRow(st);
        s.attachments++;
        txns.insert(a.txnId);
        if (a.linked()) {
            s.links++;
            if (linkBroken(a)) s.broken++;
        } else {
            s.files++;
            s.attachedBytes += a.size;
        }
    }
    s.transactions = static_cast<int>(txns.size());
    auto b = l.db().prepare(
        "SELECT COALESCE(SUM(size),0) FROM attachment_blobs WHERE id IN (SELECT blob_id FROM attachments WHERE blob_id<>0)");
    if (b.step()) s.storedBytes = b.i64(0);
    return s;
}

// ---------------------------------------------------------------- storage

Id storeBlob(Ledger& l, const std::string& bytes, const std::string& mime) {
    std::string hash = sha256Hex(bytes);
    {
        auto st = l.db().prepare("SELECT id FROM attachment_blobs WHERE sha256=?");
        st.bind(1, hash);
        if (st.step()) return st.i64(0);
    }
    auto ins = l.db().prepare("INSERT INTO attachment_blobs(sha256,size,mime,data) VALUES(?,?,?,?)");
    ins.bind(1, hash).bind(2, static_cast<int64_t>(bytes.size())).bind(3, mime).bindBlob(4, bytes);
    ins.run();
    return l.db().lastInsertId();
}

Id writeAttachment(Ledger& l, AttachmentRecord& r) {
    DbTxn tx(l.db());
    auto& a = r.a;
    if (!a.link.empty() && r.bytes.empty()) {
        a.blobId = kNoId;
    } else {
        a.link.clear();
        a.blobId = storeBlob(l, r.bytes, a.mime);
        a.size = static_cast<int64_t>(r.bytes.size());
        a.sha256 = sha256Hex(r.bytes);
    }
    if (a.position == 0) {
        auto st = l.db().prepare("SELECT COALESCE(MAX(position),0)+1 FROM attachments WHERE txn_id=?");
        st.bind(1, a.txnId);
        if (st.step()) a.position = st.i32(0);
    }
    auto st = l.db().prepare(
        "INSERT OR REPLACE INTO attachments(id,txn_id,blob_id,name,orig_name,kind,link,mime,size,sha256,added,position) "
        "VALUES(?,?,?,?,?,?,?,?,?,?,?,?)");
    if (a.id == kNoId) st.bindNull(1); else st.bind(1, a.id);
    st.bind(2, a.txnId).bind(3, a.blobId).bind(4, a.name).bind(5, a.origName).bind(6, static_cast<int>(a.kind)).bind(7, a.link)
        .bind(8, a.mime).bind(9, a.size).bind(10, a.sha256).bind(11, a.added).bind(12, a.position);
    st.run();
    if (a.id == kNoId) a.id = l.db().lastInsertId();
    tx.commit();
    l.touch();
    return a.id;
}

void eraseAttachment(Ledger& l, Id id) {
    auto st = l.db().prepare("DELETE FROM attachments WHERE id=?");
    st.bind(1, id);
    st.run();
    l.touch();
}

int pruneUnusedBlobs(Ledger& l) {
    auto st = l.db().prepare("DELETE FROM attachment_blobs WHERE id NOT IN (SELECT blob_id FROM attachments)");
    st.run();
    return l.db().changes();
}

AttachmentRecord newEmbedded(Id txnId, const std::string& fileName, std::string bytes, Date today, std::optional<AttachKind> kind) {
    AttachmentRecord r;
    r.a.txnId = txnId;
    r.a.origName = baseName(fileName);
    r.a.name = r.a.origName;
    r.a.mime = mimeFor(r.a.origName, bytes);
    r.a.kind = kind ? *kind : guessKind(r.a.origName);
    r.a.size = static_cast<int64_t>(bytes.size());
    r.a.added = today.ymd;
    r.bytes = std::move(bytes);
    return r;
}

AttachmentRecord newLink(Id txnId, const std::string& target, Date today, std::optional<AttachKind> kind) {
    AttachmentRecord r;
    r.a.txnId = txnId;
    r.a.link = target;
    r.a.origName = baseName(target);
    if (r.a.origName.empty()) r.a.origName = target;
    r.a.name = r.a.origName;
    r.a.kind = kind ? *kind : guessKind(r.a.origName);
    r.a.added = today.ymd;
    if (r.a.isUrl()) {
        r.a.mime = "text/uri-list";
    } else if (auto b = readFileBytes(target)) {
        r.a.size = static_cast<int64_t>(b->size());
        r.a.sha256 = sha256Hex(*b);
        r.a.mime = mimeFor(r.a.origName, *b);
    } else {
        r.a.mime = mimeFor(r.a.origName);
    }
    return r;
}

// ---------------------------------------------------------------- commands

namespace {
class AttachCmd : public Command {
public:
    AttachCmd(std::string label, std::vector<AttachmentChange> ch, std::shared_ptr<std::vector<Id>> ids)
        : label_(std::move(label)), ch_(std::move(ch)), ids_(std::move(ids)) {}
    std::string label() const override { return label_; }
    void apply(Ledger& l) override {
        DbTxn tx(l.db());
        if (ids_) ids_->clear();
        for (auto& c : ch_) {
            if (c.after) {
                writeAttachment(l, *c.after);  // keeps the id it got the first time (redo)
                if (ids_) ids_->push_back(c.after->a.id);
            } else if (c.before) {
                eraseAttachment(l, c.before->a.id);
            }
        }
        tx.commit();
        l.touch();
    }
    void revert(Ledger& l) override {
        DbTxn tx(l.db());
        for (auto it = ch_.rbegin(); it != ch_.rend(); ++it) {
            if (it->before) {
                AttachmentRecord r = *it->before;
                writeAttachment(l, r);
            } else if (it->after) {
                eraseAttachment(l, it->after->a.id);
            }
        }
        tx.commit();
        l.touch();
    }

private:
    std::string label_;
    std::vector<AttachmentChange> ch_;
    std::shared_ptr<std::vector<Id>> ids_;
};
}  // namespace

std::unique_ptr<Command> makeAttachmentChange(std::string label, std::vector<AttachmentChange> changes,
                                              std::shared_ptr<std::vector<Id>> createdIds) {
    return std::make_unique<AttachCmd>(std::move(label), std::move(changes), std::move(createdIds));
}

std::unique_ptr<Command> makeAddAttachments(std::vector<AttachmentRecord> recs, std::shared_ptr<std::vector<Id>> createdIds) {
    std::string label = recs.size() == 1 ? "Attach " + recs.front().a.name : "Attach " + std::to_string(recs.size()) + " files";
    std::vector<AttachmentChange> ch;
    for (auto& r : recs) ch.push_back(AttachmentChange{std::nullopt, std::move(r)});
    return makeAttachmentChange(label, std::move(ch), std::move(createdIds));
}

std::unique_ptr<Command> makeRemoveAttachment(const Ledger& l, Id id) {
    auto rec = captureAttachment(l, id);
    std::string label = "Remove " + rec.a.name;
    return makeAttachmentChange(label, {AttachmentChange{rec, std::nullopt}});
}

std::unique_ptr<Command> makeUpdateAttachment(const Ledger& l, const Attachment& after, std::string label) {
    auto before = captureAttachment(l, after.id);
    AttachmentRecord a{after, before.bytes};
    return makeAttachmentChange(std::move(label), {AttachmentChange{before, a}});
}

std::unique_ptr<Command> makeReplaceAttachment(const Ledger& l, Id id, const std::string& fileName, std::string bytes) {
    auto before = captureAttachment(l, id);
    AttachmentRecord after = before;
    after.a.link.clear();
    after.a.origName = baseName(fileName);
    after.a.mime = mimeFor(after.a.origName, bytes);
    // keep a name the user chose; otherwise follow the new file
    if (before.a.name == before.a.origName) after.a.name = after.a.origName;
    after.bytes = std::move(bytes);
    after.a.size = static_cast<int64_t>(after.bytes.size());
    return makeAttachmentChange("Replace " + before.a.name, {AttachmentChange{before, after}});
}

}  // namespace tf
