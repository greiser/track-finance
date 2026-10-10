#include "Json.h"

#include <cstdlib>

namespace tf::json {

namespace {
const Value& nullValue() {
    static const Value v;
    return v;
}

struct Parser {
    std::string_view s;
    size_t i = 0;
    int depth = 0;
    std::string err;

    void ws() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i;
    }
    bool fail(const char* why) {
        if (err.empty()) err = std::string(why) + " at offset " + std::to_string(i);
        return false;
    }
    static void utf8(std::string& out, unsigned cp) {
        if (cp < 0x80) out += static_cast<char>(cp);
        else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    bool hex4(unsigned& out) {
        if (i + 4 > s.size()) return fail("short \\u escape");
        out = 0;
        for (int k = 0; k < 4; ++k) {
            char c = s[i++];
            out <<= 4;
            if (c >= '0' && c <= '9') out |= static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') out |= static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') out |= static_cast<unsigned>(c - 'A' + 10);
            else return fail("bad \\u escape");
        }
        return true;
    }
    bool string(std::string& out) {
        ++i;  // opening quote
        while (i < s.size()) {
            char c = s[i++];
            if (c == '"') return true;
            if (c != '\\') { out += c; continue; }
            if (i >= s.size()) break;
            char e = s[i++];
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    unsigned cp = 0;
                    if (!hex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 <= s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                        i += 2;
                        unsigned lo = 0;
                        if (!hex4(lo)) return false;
                        if (lo >= 0xDC00 && lo <= 0xDFFF) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    utf8(out, cp);
                    break;
                }
                default: return fail("bad escape");
            }
        }
        return fail("unterminated string");
    }
    bool value(Value& out) {
        if (++depth > 200) return fail("too deeply nested");
        ws();
        if (i >= s.size()) return fail("unexpected end");
        char c = s[i];
        bool ok = true;
        if (c == '{') {
            out = Value::makeObject();
            ++i;
            ws();
            if (i < s.size() && s[i] == '}') { ++i; --depth; return true; }
            while (ok) {
                ws();
                if (i >= s.size() || s[i] != '"') return fail("expected a member name");
                std::string key;
                if (!string(key)) return false;
                ws();
                if (i >= s.size() || s[i] != ':') return fail("expected ':'");
                ++i;
                Value v;
                if (!value(v)) return false;
                out.members()[key] = std::move(v);
                ws();
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                if (i < s.size() && s[i] == '}') { ++i; break; }
                return fail("expected ',' or '}'");
            }
        } else if (c == '[') {
            out = Value::makeArray();
            ++i;
            ws();
            if (i < s.size() && s[i] == ']') { ++i; --depth; return true; }
            while (ok) {
                Value v;
                if (!value(v)) return false;
                out.items().push_back(std::move(v));
                ws();
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                if (i < s.size() && s[i] == ']') { ++i; break; }
                return fail("expected ',' or ']'");
            }
        } else if (c == '"') {
            std::string t;
            if (!string(t)) return false;
            out = Value::makeString(std::move(t));
        } else if (s.substr(i, 4) == "true") {
            i += 4;
            out = Value::makeBool(true);
        } else if (s.substr(i, 5) == "false") {
            i += 5;
            out = Value::makeBool(false);
        } else if (s.substr(i, 4) == "null") {
            i += 4;
            out = Value::makeNull();
        } else if (c == '-' || (c >= '0' && c <= '9')) {
            size_t st = i;
            if (s[i] == '-') ++i;
            while (i < s.size() && ((s[i] >= '0' && s[i] <= '9') || s[i] == '.' || s[i] == 'e' || s[i] == 'E' || s[i] == '+' || s[i] == '-')) ++i;
            out = Value::makeNumber(std::string(s.substr(st, i - st)));
        } else {
            return fail("unexpected character");
        }
        --depth;
        return true;
    }
};
}  // namespace

const Value& Value::operator[](const std::string& key) const {
    if (type_ != Type::Object) return nullValue();
    auto it = members_.find(key);
    return it == members_.end() ? nullValue() : it->second;
}

const Value& Value::operator[](size_t i) const {
    if (type_ != Type::Array || i >= items_.size()) return nullValue();
    return items_[i];
}

std::optional<double> Value::number() const {
    if (type_ != Type::Number && type_ != Type::String) return std::nullopt;
    if (text_.empty()) return std::nullopt;
    const char* b = text_.c_str();
    char* e = nullptr;
    double d = std::strtod(b, &e);
    if (e == b || *e != '\0') return std::nullopt;
    return d;
}

Document parse(std::string_view text) {
    Document d;
    Parser p{text};
    // a UTF-8 byte order mark is allowed before the value
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF)
        p.i = 3;
    if (!p.value(d.root)) {
        d.error = p.err;
        d.root = Value();
        return d;
    }
    p.ws();
    if (p.i != text.size()) {
        d.error = "trailing characters at offset " + std::to_string(p.i);
        d.root = Value();
        return d;
    }
    d.ok = true;
    return d;
}

}  // namespace tf::json
