// JopXP - minimal JSON parser / serializer.
#include "json.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

struct Parser {
    const std::string& s;
    size_t p = 0;
    std::string err;

    explicit Parser(const std::string& text) : s(text) {}

    void ws() {
        while (p < s.size() && (s[p] == ' ' || s[p] == '\t' || s[p] == '\n' || s[p] == '\r')) ++p;
    }

    static void appendUtf8(std::string& out, unsigned cp) {
        if (cp <= 0x7F) out += (char)cp;
        else if (cp <= 0x7FF) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
        else if (cp <= 0xFFFF) {
            if (cp >= 0xD800 && cp <= 0xDFFF) cp = 0xFFFD; // lone surrogate
            out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F));
        } else {
            out += (char)(0xF0 | (cp >> 18)); out += (char)(0x80 | ((cp >> 12) & 0x3F));
            out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F));
        }
    }

    bool parseString(std::string& out) {
        if (p >= s.size() || s[p] != '"') { err = "expected string"; return false; }
        ++p;
        out.clear();
        while (p < s.size()) {
            unsigned char c = (unsigned char)s[p++];
            if (c == '"') return true;
            if (c == '\\') {
                if (p >= s.size()) { err = "bad escape"; return false; }
                char e = s[p++];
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
                        if (p + 4 > s.size()) { err = "bad unicode escape"; return false; }
                        unsigned cp = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = s[p++];
                            int d = (h >= '0' && h <= '9') ? h - '0' : (h >= 'a' && h <= 'f') ? h - 'a' + 10 : (h >= 'A' && h <= 'F') ? h - 'A' + 10 : -1;
                            if (d < 0) { err = "bad unicode escape"; return false; }
                            cp = (cp << 4) | (unsigned)d;
                        }
                        if (cp >= 0xD800 && cp <= 0xDBFF && p + 6 <= s.size() && s[p] == '\\' && s[p + 1] == 'u') {
                            unsigned lo = 0; bool ok = true;
                            for (int i = 0; i < 4; ++i) {
                                char h = s[p + 2 + i];
                                int d = (h >= '0' && h <= '9') ? h - '0' : (h >= 'a' && h <= 'f') ? h - 'a' + 10 : (h >= 'A' && h <= 'F') ? h - 'A' + 10 : -1;
                                if (d < 0) { ok = false; break; }
                                lo = (lo << 4) | (unsigned)d;
                            }
                            if (ok && lo >= 0xDC00 && lo <= 0xDFFF) {
                                p += 6;
                                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            }
                        }
                        appendUtf8(out, cp);
                        break;
                    }
                    default: err = "bad escape"; return false;
                }
            } else {
                if (c < 0x20) { err = "control character in string"; return false; }
                out += (char)c;
            }
        }
        err = "unterminated string";
        return false;
    }

    bool parseValue(JsonValue& out, int depth) {
        if (depth > 200) { err = "too deep"; return false; }
        ws();
        if (p >= s.size()) { err = "unexpected end"; return false; }
        char c = s[p];
        if (c == '{') {
            ++p;
            out = JsonValue::object();
            ws();
            if (p < s.size() && s[p] == '}') { ++p; return true; }
            for (;;) {
                ws();
                std::string key;
                if (!parseString(key)) return false;
                ws();
                if (p >= s.size() || s[p] != ':') { err = "expected colon"; return false; }
                ++p;
                JsonValue v;
                if (!parseValue(v, depth + 1)) return false;
                out.set(key, v);
                ws();
                if (p < s.size() && s[p] == ',') { ++p; continue; }
                if (p < s.size() && s[p] == '}') { ++p; return true; }
                err = "expected comma or brace";
                return false;
            }
        }
        if (c == '[') {
            ++p;
            out = JsonValue::array();
            ws();
            if (p < s.size() && s[p] == ']') { ++p; return true; }
            for (;;) {
                JsonValue v;
                if (!parseValue(v, depth + 1)) return false;
                out.arr.push_back(v);
                ws();
                if (p < s.size() && s[p] == ',') { ++p; continue; }
                if (p < s.size() && s[p] == ']') { ++p; return true; }
                err = "expected comma or bracket";
                return false;
            }
        }
        if (c == '"') {
            out = JsonValue::string("");
            if (!parseString(out.str)) return false;
            return true;
        }
        if (s.compare(p, 4, "true") == 0) { p += 4; out = JsonValue::boolean(true); return true; }
        if (s.compare(p, 5, "false") == 0) { p += 5; out = JsonValue::boolean(false); return true; }
        if (s.compare(p, 4, "null") == 0) { p += 4; out = JsonValue::null(); return true; }
        // number
        size_t start = p;
        if (s[p] == '-') ++p;
        while (p < s.size() && ((s[p] >= '0' && s[p] <= '9') || s[p] == '.' || s[p] == 'e' || s[p] == 'E' || s[p] == '+' || s[p] == '-')) ++p;
        if (p == start) { err = "unexpected character"; return false; }
        std::string numText = s.substr(start, p - start);
        char* endp = nullptr;
        double d = std::strtod(numText.c_str(), &endp);
        if (!endp || *endp) { err = "bad number"; return false; }
        out = JsonValue::number(d);
        return true;
    }
};

void appendEscaped(std::string& out, const std::string& v) {
    out += '"';
    for (unsigned char c : v) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", (unsigned)c);
                    out += buf;
                } else {
                    out += (char)c;
                }
        }
    }
    out += '"';
}

void dumpValue(const JsonValue& v, std::string& out) {
    switch (v.type) {
        case JsonValue::Null: out += "null"; break;
        case JsonValue::Bool: out += v.b ? "true" : "false"; break;
        case JsonValue::Number: {
            // JSON has no NaN/Infinity; write null instead of an invalid token.
            if (!std::isfinite(v.num)) { out += "null"; break; }
            char buf[64];
            if (v.num == std::floor(v.num) && std::fabs(v.num) < 1e15) {
                std::snprintf(buf, sizeof(buf), "%.0f", v.num);
            } else {
                std::snprintf(buf, sizeof(buf), "%.17g", v.num);
            }
            out += buf;
            break;
        }
        case JsonValue::String: appendEscaped(out, v.str); break;
        case JsonValue::Array:
            out += '[';
            for (size_t i = 0; i < v.arr.size(); ++i) {
                if (i) out += ',';
                dumpValue(v.arr[i], out);
            }
            out += ']';
            break;
        case JsonValue::Object:
            out += '{';
            for (size_t i = 0; i < v.obj.size(); ++i) {
                if (i) out += ',';
                appendEscaped(out, v.obj[i].first);
                out += ':';
                dumpValue(v.obj[i].second, out);
            }
            out += '}';
            break;
    }
}

} // namespace

JsonValue JsonValue::parse(const std::string& text, std::string* err) {
    Parser parser(text);
    JsonValue out;
    if (!parser.parseValue(out, 0)) {
        if (err) *err = parser.err.empty() ? "invalid JSON" : parser.err;
        return JsonValue::null();
    }
    parser.ws();
    if (parser.p != text.size()) {
        if (err) *err = "trailing characters after JSON";
        return JsonValue::null();
    }
    if (err) err->clear();
    return out;
}

std::string JsonValue::dump() const {
    std::string out;
    dumpValue(*this, out);
    return out;
}

JsonValue* JsonValue::find(const std::string& key) {
    if (type != Object) return nullptr;
    for (auto& kv : obj) if (kv.first == key) return &kv.second;
    return nullptr;
}

const JsonValue* JsonValue::find(const std::string& key) const {
    if (type != Object) return nullptr;
    for (const auto& kv : obj) if (kv.first == key) return &kv.second;
    return nullptr;
}

void JsonValue::set(const std::string& key, const JsonValue& value) {
    if (type != Object) { type = Object; obj.clear(); }
    for (auto& kv : obj) {
        if (kv.first == key) { kv.second = value; return; }
    }
    obj.push_back({ key, value });
}

std::string JsonValue::getString(const std::string& key, const std::string& def) const {
    const JsonValue* v = find(key);
    return (v && v->type == String) ? v->str : def;
}

double JsonValue::getNumber(const std::string& key, double def) const {
    const JsonValue* v = find(key);
    return (v && v->type == Number) ? v->num : def;
}

bool JsonValue::getBool(const std::string& key, bool def) const {
    const JsonValue* v = find(key);
    return (v && v->type == Bool) ? v->b : def;
}
