#include "Attachments.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <vector>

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
    auto t = resolveLink(link);
    return !t.scheme.empty() && t.scheme != "file";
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

bool isLocalDrivePath(const std::string& p) {
    return p.size() >= 3 && std::isalpha(static_cast<unsigned char>(p[0])) && p[1] == ':' && (p[2] == '\\' || p[2] == '/');
}

namespace {
bool hasControl(const std::string& s) {
    for (unsigned char c : s)
        if (c < 32 || c == 127) return true;
    return false;
}
bool isSlash(char c) { return c == '/' || c == '\\'; }
// %XX decoding; nullopt on a malformed escape or a decoded control character.
std::optional<std::string> percentDecode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '%') {
            out += s[i];
            continue;
        }
        if (i + 2 >= s.size() || !std::isxdigit(static_cast<unsigned char>(s[i + 1])) || !std::isxdigit(static_cast<unsigned char>(s[i + 2])))
            return std::nullopt;
        out += static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16));
        i += 2;
    }
    if (hasControl(out)) return std::nullopt;
    return out;
}
// The resolved path must be what it looks like: no device prefix, no alternate data stream
// ("a.pdf:evil.exe"), no trailing dot or space in the last part (Windows drops them, so
// "x.exe." runs x.exe), no 8.3 short name ("INVOIC~1.PDF": what it stands for is hidden).
bool cleanPath(const std::string& p, bool drive) {
    if (hasControl(p)) return false;
    if (p.size() >= 4 && isSlash(p[0]) && isSlash(p[1]) && (p[2] == '?' || p[2] == '.') && isSlash(p[3])) return false;
    // characters no Windows file name may hold (a quote could also break out of a command line)
    if (p.find_first_of("\"<>|*?") != std::string::npos) return false;
    if (p.find(':', drive ? 2 : 0) != std::string::npos) return false;
    size_t s = p.find_last_of("/\\");
    std::string last = s == std::string::npos ? p : p.substr(s + 1);
    if (last.empty() || last.back() == '.' || last.back() == ' ') return false;
    for (size_t i = 0; i + 1 < last.size(); ++i)
        if (last[i] == '~' && std::isdigit(static_cast<unsigned char>(last[i + 1]))) return false;
    return true;
}

// A path (backslashes or slashes) as local drive or network; Refused otherwise.
LinkTarget classifyPath(std::string p) {
    LinkTarget t;
    if (p.size() >= 2 && std::isalpha(static_cast<unsigned char>(p[0])) && p[1] == '|') p[1] = ':';  // old "c|/x"
    if (!cleanPath(p, p.size() >= 2 && p[1] == ':')) return t;
    if (p.size() >= 2 && isSlash(p[0]) && isSlash(p[1])) {
        for (auto& c : p)
            if (c == '/') c = '\\';
        t.place = LinkPlace::NetworkPath;  // \\host\share, \\?\..., \\.\... : never touched by itself
        t.path = p;
        return t;
    }
    if (p.size() >= 2 && std::isalpha(static_cast<unsigned char>(p[0])) && p[1] == '|') p[1] = ':';  // old "c|/x"
    if (isLocalDrivePath(p)) {
        for (auto& c : p)
            if (c == '/') c = '\\';
        t.place = LinkPlace::LocalFile;
        t.path = p;
        return t;
    }
    t.place = LinkPlace::Refused;  // relative and other odd paths resolve against nothing we trust
    return t;
}
}  // namespace

LinkTarget resolveLink(const std::string& link) {
    LinkTarget t;
    t.place = LinkPlace::Refused;
    if (link.size() > 4096) return t;
    std::string s = link;
    auto ws = [](unsigned char c) { return std::isspace(c) || c < 32; };
    while (!s.empty() && ws(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && ws(static_cast<unsigned char>(s.back()))) s.pop_back();
    if (s.empty() || hasControl(s)) return t;
    // scheme: letters, then letters, digits, + - . up to the first ':' (one letter is a drive)
    size_t colon = s.find(':');
    bool schemeShape = colon != std::string::npos && colon >= 2 && std::isalpha(static_cast<unsigned char>(s[0]));
    for (size_t i = 0; schemeShape && i < colon; ++i) {
        char c = s[i];
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '+' || c == '-' || c == '.')) schemeShape = false;
    }
    if (!schemeShape) {
        // "%66ile:" and the like: an encoded scheme is a trick, not a path
        if (colon != std::string::npos && s.substr(0, colon).find('%') != std::string::npos) return t;
        return classifyPath(s);
    }
    t.scheme = lower(s.substr(0, colon));
    std::string rest = s.substr(colon + 1);
    if (t.scheme == "http" || t.scheme == "https") {
        // "http:" must be followed by // and a host
        if (rest.size() < 3 || rest[0] != '/' || rest[1] != '/' || isSlash(rest[2])) return t;
        for (char c : rest)
            if (c == '\\' || c == ' ' || c == '"') return t;
        t.place = LinkPlace::WebUrl;
        t.url = s;
        return t;
    }
    if (t.scheme == "mailto") {
        if (rest.empty() || rest.find('"') != std::string::npos) return t;
        t.place = LinkPlace::Mail;
        t.url = s;
        return t;
    }
    if (t.scheme != "file") return t;  // ms-msdt:, search-ms:, shell:, javascript:, ... never opened
    // file: in any spelling: file:///C:/x, file:/C:/x, file:C:/x, file://localhost/C:/x,
    // file://host/share/x, file:\\host\share\x, file:////host/share/x, file:///c|/x
    // double encoding and encoded separators are tricks, not paths
    {
        std::string lr = lower(rest);
        for (const char* bad : {"%25", "%2f", "%5c", "%3a", "%7c"})
            if (lr.find(bad) != std::string::npos) return t;
    }
    auto dec = percentDecode(rest);
    if (!dec) return t;
    std::string p = *dec;
    size_t n = 0;
    while (n < p.size() && isSlash(p[n])) ++n;
    std::string after = p.substr(n);
    auto drive = [](const std::string& x) {
        return x.size() >= 3 && std::isalpha(static_cast<unsigned char>(x[0])) && (x[1] == ':' || x[1] == '|') && isSlash(x[2]);
    };
    if (drive(after) && n != 2) return classifyPath(after);  // file:C:/, file:/C:/, file:///C:/
    if (n == 2) {
        // file://host/... : localhost means this computer
        size_t slash = after.find_first_of("/\\");
        std::string host = lower(after.substr(0, slash));
        if (host.empty()) return t;
        if (host == "localhost") {
            std::string local = slash == std::string::npos ? std::string() : after.substr(slash + 1);
            return drive(local) ? classifyPath(local) : t;
        }
        if (slash == std::string::npos) return t;
        return classifyPath("\\\\" + after);
    }
    if (n >= 4 && !after.empty()) return classifyPath("\\\\" + after);  // file:////host/share
    return t;  // anything else is not resolved cleanly: refused
}

LinkPlace linkPlace(const std::string& link) { return resolveLink(link).place; }

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(error : 4061 4062)  // every action / place handled: a new one must not slip through
#endif
FileTypeClass openableType(const std::string& path, std::string* label) {
    std::string b = baseName(path);
    if (b.empty() || b.back() == '.' || b.back() == ' ') return FileTypeClass::Blocked;
    auto dot = b.find_last_of('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 >= b.size()) return FileTypeClass::Blocked;
    std::string ext = lower(b.substr(dot + 1));
    static const std::set<std::string> viewable = {"pdf", "png", "jpg", "jpeg", "gif", "bmp", "tif", "tiff", "webp", "heic", "txt"};
    if (viewable.count(ext)) return FileTypeClass::Viewable;
    static const std::map<std::string, std::string> office = {{"docx", "Word document"},          {"xlsx", "Excel workbook"},
                                                              {"pptx", "PowerPoint presentation"}, {"odt", "OpenDocument text"},
                                                              {"ods", "OpenDocument spreadsheet"},
                                                              // a spreadsheet app opens it: formulas and DDE in the cells
                                                              {"csv", "CSV file (it opens in your spreadsheet app)"}};
    auto it = office.find(ext);
    if (it != office.end()) {
        if (label) *label = it->second;
        return FileTypeClass::Office;
    }
    return FileTypeClass::Blocked;
}

OpenDecision decideOpen(const Attachment& a) {
    OpenDecision d;  // Refuse unless proven otherwise
    // the type check: an allowlist on the resolved name; the denylist only names the reason
    auto typeCheck = [&d](const std::string& name) {
        std::string label;
        switch (openableType(name, &label)) {
            case FileTypeClass::Viewable: return true;
            case FileTypeClass::Office: d.confirmType = label; return true;
            case FileTypeClass::Blocked: break;
        }
        d.reason = isRiskyFileName(name) ? RefuseReason::Program : RefuseReason::FileType;
        return false;
    };
    if (!a.linked()) {
        // the stored name decides (a trailing dot or space is not stripped into an allowed type)
        std::string name = safeTempFileName(a.name, a.origName);
        std::string stored = baseName(a.name);
        bool trailing = !stored.empty() && (stored.back() == '.' || stored.back() == ' ');
        if (trailing || !typeCheck(name)) {
            if (trailing) d.reason = RefuseReason::FileType;
            d.action = OpenAction::Refuse;
            d.confirmType.clear();
            return d;
        }
        d.action = OpenAction::OpenEmbeddedTemp;
        d.target = name;
        return d;
    }
    LinkTarget t = resolveLink(a.link);
    switch (t.place) {
        case LinkPlace::WebUrl:
            d.action = OpenAction::ConfirmWebUrl;
            d.target = t.url;
            return d;
        case LinkPlace::Mail:
            d.action = OpenAction::ConfirmMail;
            d.target = t.url;
            return d;
        case LinkPlace::LocalFile:
        case LinkPlace::NetworkPath:
            if (t.path.empty()) break;
            if (!typeCheck(t.path)) {
                d.action = OpenAction::Refuse;
                d.confirmType.clear();
                if (t.place == LinkPlace::LocalFile) d.folderPath = t.path;
                return d;
            }
            d.action = t.place == LinkPlace::LocalFile ? OpenAction::OpenLocalFile : OpenAction::ConfirmNetworkFile;
            d.target = t.path;
            return d;
        case LinkPlace::Refused:
            break;
    }
    d.action = OpenAction::Refuse;
    d.reason = RefuseReason::LinkKind;
    d.target.clear();
    return d;
}
#ifdef _MSC_VER
#pragma warning(pop)
#endif

PreviewKind previewKind(const Attachment& a) {
    std::string name;
    if (a.linked()) {
        LinkTarget t = resolveLink(a.link);
        if (t.place != LinkPlace::LocalFile) return PreviewKind::None;
        name = t.path;
    } else {
        std::string stored = baseName(a.name);
        if (!stored.empty() && (stored.back() == '.' || stored.back() == ' ')) return PreviewKind::None;
        name = safeTempFileName(a.name, a.origName);
    }
    std::string b = baseName(name);
    if (b.empty() || b.back() == '.' || b.back() == ' ') return PreviewKind::None;
    auto dot = b.find_last_of('.');
    if (dot == std::string::npos || dot == 0) return PreviewKind::None;
    std::string ext = lower(b.substr(dot + 1));
    static const std::set<std::string> raster = {"png", "jpg", "jpeg", "gif", "bmp", "tif", "tiff", "webp"};
    if (raster.count(ext)) return PreviewKind::Image;
    if (ext == "pdf") return PreviewKind::Pdf;
    return PreviewKind::None;
}

bool needsApproval(const OpenDecision& d) {
    if (!d.confirmType.empty()) return true;
    switch (d.action) {
        case OpenAction::ConfirmNetworkFile:
        case OpenAction::ConfirmWebUrl:
        case OpenAction::ConfirmMail:
        case OpenAction::Refuse:  // never opened; asking is the caller's refusal path
            return true;
        case OpenAction::OpenLocalFile:
        case OpenAction::OpenEmbeddedTemp:
            return false;
    }
    return true;
}

bool isRiskyFileName(const std::string& name) {
    std::string b = lower(baseName(name));
    while (!b.empty() && (b.back() == '.' || b.back() == ' ')) b.pop_back();  // "x.exe." runs as x.exe
    auto dot = b.find_last_of('.');
    if (dot == std::string::npos || dot + 1 >= b.size()) return true;
    static const std::set<std::string> risky = {
        "exe", "com", "bat", "cmd", "ps1", "psm1", "psd1", "vbs", "vbe", "js", "jse", "wsf", "wsh", "hta", "msi", "msp", "mst",
        "lnk", "url", "scr", "cpl", "reg", "jar", "pif", "application", "appref-ms", "gadget", "msc", "inf", "chm", "dll",
        "sys", "ocx", "sct", "shs", "scf", "website", "library-ms", "searchconnector-ms", "settingcontent-ms", "diagcab",
        "xll", "xbap", "appx", "appxbundle", "msix", "msixbundle", "iso", "img", "vhd", "vhdx", "py", "pyw", "pl", "rb", "sh",
        "lnk", "ws", "mshxml", "ins", "isp", "job", "crt", "hlp"};
    return risky.count(b.substr(dot + 1)) > 0;
}

std::string safeTempFileName(const std::string& name, const std::string& origName) {
    std::string n = baseName(name);
    auto ext = [](const std::string& s) {
        auto d = s.find_last_of('.');
        return d == std::string::npos || d == 0 ? std::string() : s.substr(d + 1);
    };
    std::string oe = ext(baseName(origName));
    if (ext(n).empty() && !oe.empty()) n += "." + oe;
    std::string o;
    for (char ch : n) {
        unsigned char u = static_cast<unsigned char>(ch);
        if (u < 32 || std::strchr("<>:\"/\\|?*", ch)) o += '_';
        else o += ch;
    }
    while (!o.empty() && (o.back() == '.' || o.back() == ' ')) o.pop_back();
    while (!o.empty() && (o.front() == '.' || o.front() == ' ')) o.erase(o.begin());
    // device names are reserved with any extension: "CON.txt", "nul.pdf", "COM1.png"
    std::string stem = lower(o.substr(0, o.find('.')));
    while (!stem.empty() && stem.back() == ' ') stem.pop_back();
    static const std::set<std::string> devices = {"con", "prn", "aux", "nul", "com1", "com2", "com3", "com4", "com5", "com6", "com7",
                                                  "com8", "com9", "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9",
                                                  "conin$", "conout$"};
    if (devices.count(stem)) o = "_" + o;
    if (o.size() > 120) o = o.substr(o.size() - 120);
    return o.empty() ? "attachment" : o;
}

bool linkBroken(const Attachment& a) {
    if (!a.linked() || a.isUrl()) return false;
    auto t = resolveLink(a.link);
    if (t.place != LinkPlace::LocalFile) return false;  // never touched automatically
    std::error_code ec;
    return !std::filesystem::exists(u8path(t.path), ec);
}

bool linkUnchecked(const Attachment& a) {
    if (!a.linked()) return false;
    auto p = linkPlace(a.link);
    return p == LinkPlace::NetworkPath || (p == LinkPlace::Refused && !a.isUrl());
}

std::optional<std::string> readFileBytes(const std::string& path, int64_t maxBytes) {
    auto p = u8path(linkPath(path));
    if (maxBytes > 0) {
        std::error_code ec;
        auto n = std::filesystem::file_size(p, ec);
        if (ec || n > static_cast<uintmax_t>(maxBytes)) return std::nullopt;
    }
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    if (maxBytes <= 0) {
        std::ostringstream ss;
        ss << f.rdbuf();
        if (f.bad()) return std::nullopt;
        return ss.str();
    }
    // bounded even if the file grows after its size was checked
    std::string out;
    std::vector<char> buf(64 * 1024);
    while (f.read(buf.data(), static_cast<std::streamsize>(buf.size())) || f.gcount() > 0) {
        out.append(buf.data(), static_cast<size_t>(f.gcount()));
        if (static_cast<int64_t>(out.size()) > maxBytes) return std::nullopt;
    }
    if (f.bad()) return std::nullopt;
    return out;
}

// ---------------------------------------------------------------- image headers

namespace {
uint32_t be16(const std::string& b, size_t i) { return (uint32_t(uint8_t(b[i])) << 8) | uint8_t(b[i + 1]); }
uint32_t le16(const std::string& b, size_t i) { return (uint32_t(uint8_t(b[i + 1])) << 8) | uint8_t(b[i]); }
uint32_t be32(const std::string& b, size_t i) { return (be16(b, i) << 16) | be16(b, i + 2); }
uint32_t le32(const std::string& b, size_t i) { return (le16(b, i + 2) << 16) | le16(b, i); }
uint32_t le24(const std::string& b, size_t i) {
    return uint32_t(uint8_t(b[i])) | (uint32_t(uint8_t(b[i + 1])) << 8) | (uint32_t(uint8_t(b[i + 2])) << 16);
}

std::optional<ImageProbe> probePng(const std::string& b) {
    // signature, then IHDR first: length 13, "IHDR", width, height (big endian)
    if (b.size() < 24 || b.compare(12, 4, "IHDR") != 0) return std::nullopt;
    int64_t w = be32(b, 16), h = be32(b, 20);
    return ImageProbe{ImageFormat::Png, w, h, w * h};
}

std::optional<ImageProbe> probeJpeg(const std::string& b) {
    size_t i = 2;
    while (i + 1 < b.size()) {
        if (uint8_t(b[i]) != 0xFF) return std::nullopt;
        while (i < b.size() && uint8_t(b[i]) == 0xFF) ++i;  // fill bytes
        if (i >= b.size()) return std::nullopt;
        uint8_t m = uint8_t(b[i++]);
        if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) continue;  // markers without a length
        if (m == 0xD9 || m == 0xDA) return std::nullopt;                   // image data before any frame header
        if (i + 2 > b.size()) return std::nullopt;
        uint32_t len = be16(b, i);
        if (len < 2) return std::nullopt;
        bool sof = m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC;
        if (sof) {
            if (i + 7 > b.size()) return std::nullopt;
            int64_t h = be16(b, i + 3), w = be16(b, i + 5);
            return ImageProbe{ImageFormat::Jpeg, w, h, w * h};
        }
        i += len;
    }
    return std::nullopt;
}

std::optional<ImageProbe> probeGif(const std::string& b) {
    if (b.size() < 13) return std::nullopt;
    ImageProbe p{ImageFormat::Gif, le16(b, 6), le16(b, 8), 0};
    size_t i = 13;
    if (uint8_t(b[10]) & 0x80) i += size_t(3) << ((uint8_t(b[10]) & 7) + 1);  // global colour table
    auto skipBlocks = [&]() {
        while (i < b.size()) {
            size_t n = uint8_t(b[i++]);
            if (n == 0) return true;
            i += n;
        }
        return false;
    };
    int frames = 0;
    while (i < b.size()) {
        uint8_t k = uint8_t(b[i++]);
        if (k == 0x3B) break;  // trailer
        if (k == 0x21) {       // extension: a label, then data sub-blocks
            if (++i > b.size() || !skipBlocks()) break;
        } else if (k == 0x2C) {  // image descriptor
            if (i + 9 > b.size()) break;
            int64_t w = le16(b, i + 4), h = le16(b, i + 6);
            uint8_t flags = uint8_t(b[i + 8]);
            i += 9;
            if (flags & 0x80) i += size_t(3) << ((flags & 7) + 1);  // local colour table
            ++i;                                                   // LZW minimum code size
            // a decoder allocates every frame, and at least the logical screen for each
            p.pixels += std::max(w * h, p.width * p.height);
            ++frames;
            if (!skipBlocks()) break;
        } else {
            break;  // not GIF structure: decoders stop here as well
        }
    }
    if (frames == 0) return std::nullopt;
    return p;
}

std::optional<ImageProbe> probeBmp(const std::string& b) {
    if (b.size() < 26) return std::nullopt;
    uint32_t hdr = le32(b, 14);
    int64_t w, h;
    if (hdr == 12) {  // OS/2 core header
        w = le16(b, 18);
        h = le16(b, 20);
    } else {
        w = static_cast<int32_t>(le32(b, 18));
        h = static_cast<int32_t>(le32(b, 22));
        if (w < 0) w = -w;
        if (h < 0) h = -h;  // top-down rows
    }
    return ImageProbe{ImageFormat::Bmp, w, h, w * h};
}

std::optional<ImageProbe> probeTiff(const std::string& b) {
    if (b.size() < 8) return std::nullopt;
    bool le = b[0] == 'I';
    auto u16 = [&](size_t i) { return le ? le16(b, i) : be16(b, i); };
    auto u32 = [&](size_t i) { return le ? le32(b, i) : be32(b, i); };
    if (u16(2) != 42) return std::nullopt;  // BigTIFF (43) and anything else: not previewed
    size_t ifd = u32(4);
    if (ifd > b.size() || b.size() - ifd < 2) return std::nullopt;
    size_t n = u16(ifd);
    int64_t w = -1, h = -1;
    for (size_t k = 0; k < n; ++k) {
        size_t e = ifd + 2 + k * 12;
        if (e + 12 > b.size()) return std::nullopt;
        uint32_t tag = u16(e), type = u16(e + 2);
        int64_t v = type == 3 ? int64_t(u16(e + 8)) : type == 4 ? int64_t(u32(e + 8)) : -1;  // SHORT or LONG
        if (tag == 256) w = v;
        if (tag == 257) h = v;
    }
    if (w < 0 || h < 0) return std::nullopt;
    return ImageProbe{ImageFormat::Tiff, w, h, w * h};
}

std::optional<ImageProbe> probeWebp(const std::string& b) {
    if (b.size() < 30) return std::nullopt;
    ImageProbe p{ImageFormat::WebP, 0, 0, 0};
    const size_t d = 20;  // the first chunk's data
    if (b.compare(12, 4, "VP8 ") == 0) {
        if (b.compare(d + 3, 3, "\x9D\x01\x2A") != 0) return std::nullopt;
        p.width = le16(b, d + 6) & 0x3FFF;
        p.height = le16(b, d + 8) & 0x3FFF;
    } else if (b.compare(12, 4, "VP8L") == 0) {
        if (uint8_t(b[d]) != 0x2F) return std::nullopt;
        uint32_t bits = le32(b, d + 1);
        p.width = int64_t(bits & 0x3FFF) + 1;
        p.height = int64_t((bits >> 14) & 0x3FFF) + 1;
    } else if (b.compare(12, 4, "VP8X") == 0) {
        p.width = int64_t(le24(b, d + 4)) + 1;
        p.height = int64_t(le24(b, d + 7)) + 1;
    } else {
        return std::nullopt;
    }
    // every animation frame is decoded at the canvas size
    int64_t frames = 0;
    for (size_t i = 12; i + 8 <= b.size();) {
        uint32_t len = le32(b, i + 4);
        if (b.compare(i, 4, "ANMF") == 0) ++frames;
        i += 8 + size_t(len) + (len & 1);
    }
    p.pixels = p.width * p.height * std::max<int64_t>(1, frames);
    return p;
}
}  // namespace

std::optional<ImageProbe> probeImage(const std::string& b) {
    auto starts = [&](const char* sig, size_t n) { return b.size() >= n && b.compare(0, n, sig, n) == 0; };
    if (starts("\x89PNG\r\n\x1a\n", 8)) return probePng(b);
    if (starts("\xFF\xD8\xFF", 3)) return probeJpeg(b);
    if (starts("GIF87a", 6) || starts("GIF89a", 6)) return probeGif(b);
    if (starts("BM", 2)) return probeBmp(b);
    if (starts("II*\0", 4) || starts("MM\0*", 4)) return probeTiff(b);
    if (starts("RIFF", 4) && b.size() >= 16 && b.compare(8, 4, "WEBP") == 0) return probeWebp(b);
    return std::nullopt;
}

bool previewDecodeAllowed(const ImageProbe& p) {
    return p.width > 0 && p.height > 0 && p.width <= kMaxPreviewSide && p.height <= kMaxPreviewSide && p.pixels > 0 &&
           p.pixels <= kMaxPreviewPixels;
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
