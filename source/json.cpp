// GullDW - PS4 Multi-Thread Downloader
// json.cpp
#include "json.hpp"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace mini {

namespace {

struct Parser {
    const char* p;
    const char* end;
    bool ok = true;

    void skip_ws() {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    }

    bool eat(char c) {
        skip_ws();
        if (p < end && *p == c) { p++; return true; }
        return false;
    }

    bool peek(char c) {
        skip_ws();
        return p < end && *p == c;
    }

    void fail() { ok = false; }

    std::string parse_string() {
        std::string out;
        if (!eat('"')) { fail(); return out; }
        while (p < end) {
            char c = *p++;
            if (c == '"') return out;
            if (c == '\\') {
                if (p >= end) break;
                char e = *p++;
                switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    if (end - p < 4) { fail(); return out; }
                    unsigned code = 0;
                    for (int i = 0; i < 4; i++) {
                        char h = *p++;
                        code <<= 4;
                        if (h >= '0' && h <= '9') code |= (unsigned)(h - '0');
                        else if (h >= 'a' && h <= 'f') code |= (unsigned)(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') code |= (unsigned)(h - 'A' + 10);
                        else { fail(); return out; }
                    }
                    // UTF-16 -> UTF-8 (with surrogate pair support)
                    if (code >= 0xD800 && code <= 0xDBFF && end - p >= 6 && p[0] == '\\' &&
                        p[1] == 'u') {
                        p += 2;
                        unsigned lo = 0;
                        for (int i = 0; i < 4; i++) {
                            char h = *p++;
                            lo <<= 4;
                            if (h >= '0' && h <= '9') lo |= (unsigned)(h - '0');
                            else if (h >= 'a' && h <= 'f') lo |= (unsigned)(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') lo |= (unsigned)(h - 'A' + 10);
                            else { fail(); return out; }
                        }
                        code = 0x10000 + ((code - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    if (code < 0x80) out.push_back((char)code);
                    else if (code < 0x800) {
                        out.push_back((char)(0xC0 | (code >> 6)));
                        out.push_back((char)(0x80 | (code & 0x3F)));
                    } else if (code < 0x10000) {
                        out.push_back((char)(0xE0 | (code >> 12)));
                        out.push_back((char)(0x80 | ((code >> 6) & 0x3F)));
                        out.push_back((char)(0x80 | (code & 0x3F)));
                    } else {
                        out.push_back((char)(0xF0 | (code >> 18)));
                        out.push_back((char)(0x80 | ((code >> 12) & 0x3F)));
                        out.push_back((char)(0x80 | ((code >> 6) & 0x3F)));
                        out.push_back((char)(0x80 | (code & 0x3F)));
                    }
                    break;
                }
                default: fail(); return out;
                }
            } else {
                out.push_back(c);
            }
        }
        fail();
        return out;
    }

    Json parse_value() {
        Json v;
        skip_ws();
        if (p >= end) { fail(); return v; }
        char c = *p;
        if (c == '{') {
            v.type = Json::Type::Obj;
            p++;
            if (eat('}')) return v;
            while (ok) {
                std::string key = parse_string();
                if (!ok) return v;
                if (!eat(':')) { fail(); return v; }
                v.obj[key] = parse_value();
                if (!ok) return v;
                if (eat(',')) continue;
                if (eat('}')) return v;
                fail();
                return v;
            }
        } else if (c == '[') {
            v.type = Json::Type::Arr;
            p++;
            if (eat(']')) return v;
            while (ok) {
                v.arr.push_back(parse_value());
                if (!ok) return v;
                if (eat(',')) continue;
                if (eat(']')) return v;
                fail();
                return v;
            }
        } else if (c == '"') {
            v.type = Json::Type::Str;
            v.str = parse_string();
        } else if (c == 't') {
            if (end - p >= 4 && 0 == strncmp(p, "true", 4)) {
                v.type = Json::Type::Bool; v.b = true; p += 4;
            } else fail();
        } else if (c == 'f') {
            if (end - p >= 5 && 0 == strncmp(p, "false", 5)) {
                v.type = Json::Type::Bool; v.b = false; p += 5;
            } else fail();
        } else if (c == 'n') {
            if (end - p >= 4 && 0 == strncmp(p, "null", 4)) {
                v.type = Json::Type::Null; p += 4;
            } else fail();
        } else {
            // number
            char* endp = nullptr;
            double d = strtod(p, &endp);
            if (endp == p || !std::isfinite(d)) { fail(); return v; }
            v.type = Json::Type::Num;
            v.num = d;
            p = endp;
        }
        return v;
    }
};

void dump_str(const std::string& s, std::string& out) {
    out.push_back('"');
    for (size_t i = 0; i < s.size(); i++) {
        unsigned char c = (unsigned char)s[i];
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
                snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            } else {
                out.push_back((char)c);
            }
        }
    }
    out.push_back('"');
}

void dump_value(const Json& v, std::string& out) {
    switch (v.type) {
    case Json::Type::Null: out += "null"; break;
    case Json::Type::Bool: out += v.b ? "true" : "false"; break;
    case Json::Type::Num: {
        if (v.num == (double)(long long)v.num && std::fabs(v.num) < 9.0e15)
            out += std::to_string((long long)v.num);
        else {
            char buf[40];
            snprintf(buf, sizeof(buf), "%.2f", v.num);
            out += buf;
        }
        break;
    }
    case Json::Type::Str: dump_str(v.str, out); break;
    case Json::Type::Arr: {
        out.push_back('[');
        bool first = true;
        for (const auto& e : v.arr) {
            if (!first) out.push_back(',');
            first = false;
            dump_value(e, out);
        }
        out.push_back(']');
        break;
    }
    case Json::Type::Obj: {
        out.push_back('{');
        bool first = true;
        for (const auto& kv : v.obj) {
            if (!first) out.push_back(',');
            first = false;
            dump_str(kv.first, out);
            out.push_back(':');
            dump_value(kv.second, out);
        }
        out.push_back('}');
        break;
    }
    }
}

} // namespace

Json Json::parse(const std::string& text, bool* ok) {
    Parser ps;
    ps.p = text.c_str();
    ps.end = text.c_str() + text.size();
    Json v = ps.parse_value();
    if (ps.ok) ps.skip_ws();
    if (ps.ok && ps.p != ps.end) ps.ok = false;
    if (ok) *ok = ps.ok;
    return v;
}

Json Json::str_val(const std::string& v) {
    Json j;
    j.type = Type::Str;
    j.str = v;
    return j;
}

Json Json::num_val(double v) {
    Json j;
    j.type = Type::Num;
    j.num = v;
    return j;
}

Json Json::bool_val(bool v) {
    Json j;
    j.type = Type::Bool;
    j.b = v;
    return j;
}

std::string Json::dump() const {
    std::string out;
    dump_value(*this, out);
    return out;
}

bool Json::has(const char* key) const {
    return obj.find(key) != obj.end();
}

const Json& Json::at(const char* key) const {
    auto it = obj.find(key);
    static Json null_v;
    return it != obj.end() ? it->second : null_v;
}

std::string Json::get_str(const char* key, const std::string& def) const {
    auto it = obj.find(key);
    if (it != obj.end() && it->second.type == Type::Str) return it->second.str;
    return def;
}

double Json::get_num(const char* key, double def) const {
    auto it = obj.find(key);
    if (it != obj.end() && it->second.type == Type::Num) return it->second.num;
    return def;
}

bool Json::get_bool(const char* key, bool def) const {
    auto it = obj.find(key);
    if (it != obj.end() && it->second.type == Type::Bool) return it->second.b;
    return def;
}

} // namespace mini
