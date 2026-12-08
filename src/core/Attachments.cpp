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

#include <sqlite3.h>

#include "SafeWrite.h"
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
// ASCII and C1 control characters, and the invisible Unicode characters that make text read
// differently from what it is (bidi overrides and isolates, zero-width characters, BOM, line and
// paragraph separators): "receipt<U+202E>fdp.exe" shows as "receiptexe.pdf", and a confirmation
// could show a different address than the one opened.
bool hasControl(const std::string& s) {
    const auto* u = reinterpret_cast<const unsigned char*>(s.data());
    const size_t n = s.size();
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = u[i];
        if (c < 32 || c == 127) return true;
        if (c == 0xC2 && i + 1 < n && u[i + 1] >= 0x80 && u[i + 1] <= 0x9F) return true;  // U+0080..U+009F
        if (c == 0xD8 && i + 1 < n && u[i + 1] == 0x9C) return true;                     // U+061C
        if (c == 0xE2 && i + 2 < n && u[i + 1] == 0x80 &&
            ((u[i + 2] >= 0x8B && u[i + 2] <= 0x8F) || (u[i + 2] >= 0xA8 && u[i + 2] <= 0xAE)))  // U+200B..F, U+2028..E
            return true;
        if (c == 0xE2 && i + 2 < n && u[i + 1] == 0x81 && u[i + 2] >= 0xA0 && u[i + 2] <= 0xAF) return true;  // U+2060..U+206F
        if (c == 0xEF && i + 2 < n && u[i + 1] == 0xBB && u[i + 2] == 0xBF) return true;                   // U+FEFF
    }
    return false;
}

// A DOS device name as Windows reads one: CON, PRN, AUX, NUL, COM0-9, LPT0-9 (also with the
// superscript digits 1-3), CONIN$, CONOUT$, CLOCK$, with any extension and trailing spaces or dots.
bool isDeviceName(const std::string& component) {
    std::string stem = component.substr(0, component.find('.'));
    while (!stem.empty() && (stem.back() == ' ' || stem.back() == '.')) stem.pop_back();
    for (auto& c : stem) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    static const std::set<std::string> fixed = {"con", "prn", "aux", "nul", "conin$", "conout$", "clock$"};
    if (fixed.count(stem)) return true;
    if (stem.size() >= 4 && (stem.compare(0, 3, "com") == 0 || stem.compare(0, 3, "lpt") == 0)) {
        std::string d = stem.substr(3);
        if (d.size() == 1 && std::isdigit(static_cast<unsigned char>(d[0]))) return true;
        if (d == "\xC2\xB9" || d == "\xC2\xB2" || d == "\xC2\xB3") return true;
    }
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
    // no part may be a device name ("C:/x/COM1.png" is the serial port on older Windows)
    for (size_t b = 0; b < p.size();) {
        size_t e = p.find_first_of("/\\", b);
        if (e == std::string::npos) e = p.size();
        if (e > b && isDeviceName(p.substr(b, e - b))) return false;
        b = e + 1;
    }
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

namespace {
// A DNS host name: ASCII letters, digits and '-', dot-separated labels of 1-63 characters (no '-'
// at either end), at most 253 characters, at least two labels, and a top-level label that is not
// all digits (so no IPv4 literal in any spelling: 1.2.3.4, 0x7f.1, 2130706433). An IDN must be
// written in its punycode (xn--) form to be accepted.
bool dnsName(const std::string& h) {
    if (h.empty() || h.size() > 253) return false;
    size_t labels = 0;
    std::string last;
    for (size_t b = 0; b <= h.size();) {
        size_t e = h.find('.', b);
        if (e == std::string::npos) e = h.size();
        std::string l = h.substr(b, e - b);
        if (l.empty() || l.size() > 63 || l.front() == '-' || l.back() == '-') return false;
        for (char c : l)
            if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-') || static_cast<unsigned char>(c) >= 0x80) return false;
        ++labels;
        last = l;
        b = e + 1;
    }
    if (labels < 2) return false;
    bool digits = true;
    for (char c : last) digits = digits && std::isdigit(static_cast<unsigned char>(c));
    return !digits;
}

// Percent-encodes everything outside RFC 3986's unreserved and sub-delims sets, keeping the
// characters that structure the part (':' '@' '/' and, after the path, '?') and valid %XX escapes.
std::string encodeUrlPart(const std::string& s, const char* keep) {
    static const char* hex = "0123456789ABCDEF";
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        bool unreserved = std::isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~';
        bool subDelim = c < 0x80 && std::strchr("!$&'()*+,;=", c) && c != 0;
        bool structural = c < 0x80 && c != 0 && std::strchr(keep, c);
        bool escape = c == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) &&
                      std::isxdigit(static_cast<unsigned char>(s[i + 2]));
        if (unreserved || subDelim || structural || escape) {
            o += static_cast<char>(c);
        } else {
            o += '%';
            o += hex[c >> 4];
            o += hex[c & 15];
        }
    }
    return o;
}

// http(s): "//" host [":" port] [path] ["?" query] ["#" fragment], rebuilt. nullopt when the
// authority holds user-info, a '%', a bracketed (IP) literal or anything but a DNS name.
std::optional<std::pair<std::string, std::string>> canonicalWebUrl(const std::string& scheme, const std::string& rest) {
    if (rest.size() < 3 || rest[0] != '/' || rest[1] != '/') return std::nullopt;
    for (unsigned char c : rest)
        if (c == '\\' || c <= 32 || c == 127 || c == '"' || c == '<' || c == '>') return std::nullopt;
    size_t end = rest.find_first_of("/?#", 2);
    std::string authority = rest.substr(2, end == std::string::npos ? std::string::npos : end - 2);
    if (authority.empty() || authority.find_first_of("@%[]") != std::string::npos) return std::nullopt;
    std::string host = authority, port;
    if (auto c = authority.find(':'); c != std::string::npos) {
        host = authority.substr(0, c);
        port = authority.substr(c + 1);
        if (port.empty() || port.size() > 5) return std::nullopt;
        for (char d : port)
            if (!std::isdigit(static_cast<unsigned char>(d))) return std::nullopt;
        int n = std::stoi(port);
        if (n < 1 || n > 65535) return std::nullopt;
        port = std::to_string(n);
    }
    host = lower(host);
    if (!dnsName(host)) return std::nullopt;
    std::string tail = end == std::string::npos ? std::string() : rest.substr(end);
    std::string path = tail.substr(0, tail.find_first_of("?#"));
    // An escape kept in the rebuilt URL must not mean something else to the browser than what
    // the dialog shows: no escaped controls (%00, %0A, %0D, %7F), separators or dots (%2F, %5C,
    // %2E: "/%2e%2e/" is a dot segment to the browser) or double escapes (%25).
    for (size_t i = 0; i < tail.size(); ++i) {
        if (tail[i] != '%' || i + 2 >= tail.size() || !std::isxdigit(static_cast<unsigned char>(tail[i + 1])) ||
            !std::isxdigit(static_cast<unsigned char>(tail[i + 2])))
            continue;
        int v = std::stoi(tail.substr(i + 1, 2), nullptr, 16);
        if (v < 0x20 || v == 0x7F || v == '/' || v == '\\' || v == '.' || v == '%') return std::nullopt;
    }
    // and no dot segments: the browser resolves them, so the path shown would not be the one fetched
    for (size_t b = 0; b <= path.size();) {
        size_t e = path.find('/', b);
        if (e == std::string::npos) e = path.size();
        std::string seg = path.substr(b, e - b);
        if (seg == "." || seg == "..") return std::nullopt;
        b = e + 1;
    }
    size_t hash = tail.find('#');
    size_t q = tail.find('?');
    bool hasQuery = q != std::string::npos && q < hash;
    bool hasFragment = hash != std::string::npos;
    std::string query = hasQuery ? tail.substr(q + 1, hash == std::string::npos ? std::string::npos : hash - q - 1) : std::string();
    std::string fragment = hasFragment ? tail.substr(hash + 1) : std::string();
    std::string url = scheme + "://" + host + (port.empty() ? "" : ":" + port) + (path.empty() ? "/" : encodeUrlPart(path, ":@/"));
    if (hasQuery) url += "?" + encodeUrlPart(query, ":@/?");
    if (hasFragment) url += "#" + encodeUrlPart(fragment, ":@/?");
    return std::make_pair(url, host);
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
        // Never the stored text: parsed strictly and rebuilt from checked parts, so the browser
        // gets exactly the URL (and host) the confirmation shows.
        auto web = canonicalWebUrl(t.scheme, rest);
        if (!web) return t;
        t.place = LinkPlace::WebUrl;
        t.url = web->first;
        t.host = web->second;
        return t;
    }
    if (t.scheme == "mailto") {
        // one plain address; any query (?attach=, ?bcc=, ?body=) or fragment is dropped
        std::string addr = rest.substr(0, rest.find_first_of("?#"));
        auto at = addr.find('@');
        if (at == std::string::npos || at == 0 || addr.find('@', at + 1) != std::string::npos) return t;
        // no '%': mail programs percent-decode the address (RFC 6068), so "x%3Fattach%3D..." would
        // bring a query back; no leading, trailing or doubled dot
        std::string local = addr.substr(0, at);
        for (char c : local)
            if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '_' || c == '+' || c == '-')) return t;
        if (local.front() == '.' || local.back() == '.' || local.find("..") != std::string::npos) return t;
        std::string domain = lower(addr.substr(at + 1));
        if (!dnsName(domain)) return t;
        t.place = LinkPlace::Mail;
        t.url = "mailto:" + addr.substr(0, at) + "@" + domain;
        t.host = addr.substr(0, at) + "@" + domain;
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
            d.host = t.host;
            return d;
        case LinkPlace::Mail:
            d.action = OpenAction::ConfirmMail;
            d.target = t.url;
            d.host = t.host;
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
    // shortened first (keeping the end, where the extension is), so the checks below see exactly
    // the name that is written (a cut could otherwise start a name with "NUL." or a space)
    if (o.size() > 120) o = o.substr(o.size() - 120);
    while (!o.empty() && (o.back() == '.' || o.back() == ' ')) o.pop_back();
    while (!o.empty() && (o.front() == '.' || o.front() == ' ')) o.erase(o.begin());
    // device names are reserved with any extension: "CON.txt", "nul.pdf", "COM1.png"
    if (isDeviceName(o)) o = "_" + o;
    // and invisible or direction-changing characters never reach a file name
    if (hasControl(o)) {
        std::string clean;
        for (size_t i = 0; i < o.size(); ++i) {
            size_t len = (static_cast<unsigned char>(o[i]) & 0xE0) == 0xC0 ? 2 : (static_cast<unsigned char>(o[i]) & 0xF0) == 0xE0 ? 3 : 1;
            std::string ch = o.substr(i, len);
            clean += hasControl(ch) ? std::string("_") : ch;
            i += ch.size() - 1;
        }
        o = clean;
    }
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

bool writeFileBytes(const std::string& path, const std::string& bytes) {
    try {
        writeFileSafely(path, bytes);  // a temporary file, then replaced in one step (SafeWrite.h)
        return true;
    } catch (const std::exception&) {
        return false;
    }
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

std::optional<std::string> streamAttachment(const Ledger& l, const Attachment& a,
                                            const std::function<bool(const char*, size_t)>& sink) {
    if (a.linked()) return std::nullopt;
    sqlite3_blob* blob = nullptr;
    if (sqlite3_blob_open(l.db().handle(), "main", "attachment_blobs", "data", a.blobId, 0, &blob) != SQLITE_OK) {
        sqlite3_blob_close(blob);
        return std::nullopt;
    }
    const int n = sqlite3_blob_bytes(blob);  // the real length; reads below stay inside it
    Sha256 h;
    std::vector<char> buf(1024 * 1024);
    bool ok = true;
    for (int off = 0; ok && off < n;) {
        int k = std::min(n - off, static_cast<int>(buf.size()));
        ok = sqlite3_blob_read(blob, buf.data(), k, off) == SQLITE_OK && sink(buf.data(), static_cast<size_t>(k));
        if (ok) h.update(buf.data(), static_cast<size_t>(k));
        off += k;
    }
    sqlite3_blob_close(blob);
    if (!ok) return std::nullopt;
    return h.hex();
}

std::optional<std::string> saveAttachmentTo(const Ledger& l, const Attachment& a, const std::string& path, std::string* note) {
    // never over the book the contents are streamed out of (or its -wal / -shm)
    std::optional<std::string> hash;
    try {
        auto n = writeFileSafely(path, [&](const WriteSink& sink) {
            hash = streamAttachment(l, a, sink);
            return hash.has_value();
        }, bookFiles(l.path()));
        if (note) *note = n;
    } catch (const std::exception&) {
        return std::nullopt;
    }
    return hash;
}

bool copyFileStreamed(const std::string& from, const std::string& to, std::vector<std::string> protect, std::string* note) {
    const std::string src = linkPath(from);
    std::ifstream in(u8path(src), std::ios::binary);
    if (!in) return false;
    protect.push_back(src);  // never over the file being copied (another spelling, a hard link)
    try {
        auto n = writeFileSafely(to, [&](const WriteSink& sink) {
            std::vector<char> buf(1024 * 1024);
            while (in.read(buf.data(), static_cast<std::streamsize>(buf.size())) || in.gcount() > 0)
                if (!sink(buf.data(), static_cast<size_t>(in.gcount()))) return false;
            return !in.bad();
        }, protect);
        if (note) *note = n;
    } catch (const std::exception&) {
        return false;
    }
    return true;
}

std::optional<std::string> fileSha256(const std::string& path) {
    std::ifstream in(u8path(path), std::ios::binary);
    if (!in) return std::nullopt;
    Sha256 h;
    std::vector<char> buf(1024 * 1024);
    while (in.read(buf.data(), static_cast<std::streamsize>(buf.size())) || in.gcount() > 0) h.update(buf.data(), static_cast<size_t>(in.gcount()));
    if (in.bad()) return std::nullopt;
    return h.hex();
}

std::optional<std::string> attachmentBytesUpTo(const Ledger& l, const Attachment& a, int64_t maxBytes) {
    if (a.linked()) return std::nullopt;
    // the cap is applied by the same statement that reads, on the real length
    auto st = l.db().prepare("SELECT data FROM attachment_blobs WHERE id=? AND length(data) <= ?");
    st.bind(1, a.blobId).bind(2, maxBytes);
    if (!st.step()) return std::nullopt;
    return st.blob(0);
}

int64_t attachmentBlobSize(const Ledger& l, const Attachment& a) {
    if (a.linked()) return 0;
    auto st = l.db().prepare("SELECT length(data) FROM attachment_blobs WHERE id=?");
    st.bind(1, a.blobId);
    return st.step() ? st.i64(0) : 0;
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
        "SELECT COALESCE(SUM(length(data)),0) FROM attachment_blobs WHERE id IN (SELECT blob_id FROM attachments WHERE blob_id<>0)");
    if (b.step()) s.storedBytes = b.i64(0);
    return s;
}

// ---------------------------------------------------------------- storage

Id storeBlob(Ledger& l, const std::string& bytes, const std::string& mime) {
    std::string hash = sha256Hex(bytes);
    {
        // the stored hash is the book's claim: a row is reused only when its bytes are these bytes
        // (a crafted row claiming this hash over other contents would otherwise stand in for the
        // file just attached); such a row's claim is withdrawn so the real contents can be stored
        // Lengths first: the bytes are compared only for a row of the same real length.
        std::vector<Id> lying;
        auto st = l.db().prepare(
            "SELECT id, CASE WHEN length(data) = ? THEN data = ? ELSE 0 END FROM attachment_blobs WHERE sha256=?");
        st.bind(1, static_cast<int64_t>(bytes.size())).bindBlob(2, bytes).bind(3, hash);
        while (st.step()) {
            if (st.i64(1) == 1) return st.i64(0);
            lying.push_back(st.i64(0));
        }
        for (Id id : lying) {
            auto fix = l.db().prepare("UPDATE attachment_blobs SET sha256='mismatch:' || id WHERE id=?");
            fix.bind(1, id);
            fix.run();
        }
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
    } else if (auto h = fileSha256(target)) {
        // a linked file can be any size: hashed in pieces, typed from its first bytes, never read whole
        std::error_code ec;
        auto n = std::filesystem::file_size(u8path(linkPath(target)), ec);
        r.a.size = ec ? 0 : static_cast<int64_t>(n);
        r.a.sha256 = *h;
        std::string head(4096, '\0');
        std::ifstream f(u8path(linkPath(target)), std::ios::binary);
        f.read(head.data(), static_cast<std::streamsize>(head.size()));
        head.resize(static_cast<size_t>(f.gcount()));
        r.a.mime = mimeFor(r.a.origName, head);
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
