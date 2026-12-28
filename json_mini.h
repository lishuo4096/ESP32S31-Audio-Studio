#pragma once
/*
 * Minimal Header-Only UTF-8 JSON Parser & Builder for ESP32-S31 Audio Studio
 * Zero external dependencies, clean C++20.
 */
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <string>
#include <vector>
#include <map>

namespace jmini {

struct Value {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool b = false;
    double n = 0.0;
    std::string s;
    std::vector<Value> arr;
    std::map<std::string, Value> obj;

    bool is_null()   const { return type == Null; }
    bool is_bool()   const { return type == Bool; }
    bool is_number() const { return type == Number; }
    bool is_string() const { return type == String; }
    bool is_array()  const { return type == Array; }
    bool is_object() const { return type == Object; }

    bool has(const std::string &k) const {
        return type == Object && obj.find(k) != obj.end();
    }
    const Value &get(const std::string &k) const {
        static const Value kNull;
        if (type != Object) return kNull;
        auto it = obj.find(k);
        return (it != obj.end()) ? it->second : kNull;
    }
    std::string str(const std::string &k, const std::string &def = "") const {
        const auto &v = get(k);
        return v.is_string() ? v.s : def;
    }
    double num(const std::string &k, double def = 0.0) const {
        const auto &v = get(k);
        return v.is_number() ? v.n : (v.is_bool() ? (v.b ? 1.0 : 0.0) : def);
    }
    int64_t i64(const std::string &k, int64_t def = 0) const {
        const auto &v = get(k);
        return v.is_number() ? (int64_t)std::llround(v.n) : (v.is_bool() ? (v.b ? 1 : 0) : def);
    }
    bool boolean(const std::string &k, bool def = false) const {
        const auto &v = get(k);
        if (v.is_bool()) return v.b;
        if (v.is_number()) return v.n != 0.0;
        return def;
    }
};

class Parser {
public:
    explicit Parser(const std::string &src) : s_(src), p_(0) {}
    bool parse(Value &out) {
        skip_ws();
        if (!parse_val(out)) return false;
        skip_ws();
        return p_ == s_.size();
    }
private:
    const std::string &s_;
    size_t p_;

    void skip_ws() {
        while (p_ < s_.size() && (s_[p_] == ' ' || s_[p_] == '\t' || s_[p_] == '\r' || s_[p_] == '\n')) p_++;
    }
    bool parse_val(Value &out) {
        skip_ws();
        if (p_ >= s_.size()) return false;
        char c = s_[p_];
        if (c == '{') return parse_obj(out);
        if (c == '[') return parse_arr(out);
        if (c == '"') { out.type = Value::String; return parse_str(out.s); }
        if (c == 't' && s_.compare(p_, 4, "true") == 0)  { p_ += 4; out.type = Value::Bool; out.b = true; return true; }
        if (c == 'f' && s_.compare(p_, 5, "false") == 0) { p_ += 5; out.type = Value::Bool; out.b = false; return true; }
        if (c == 'n' && s_.compare(p_, 4, "null") == 0)  { p_ += 4; out.type = Value::Null; return true; }
        if (c == '-' || (c >= '0' && c <= '9')) return parse_num(out);
        return false;
    }
    static void append_utf8(std::string &out, uint32_t cp) {
        if (cp < 0x80) out.push_back((char)cp);
        else if (cp < 0x800) {
            out.push_back((char)(0xC0 | (cp >> 6)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back((char)(0xE0 | (cp >> 12)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else {
            out.push_back((char)(0xF0 | (cp >> 18)));
            out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        }
    }
    bool parse_hex4(uint32_t &out) {
        if (p_ + 4 > s_.size()) return false;
        uint32_t v = 0;
        for (int i = 0; i < 4; i++) {
            char c = s_[p_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (uint32_t)(c - '0');
            else if (c >= 'a' && c <= 'f') v |= (uint32_t)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= (uint32_t)(c - 'A' + 10);
            else return false;
        }
        out = v;
        return true;
    }
    bool parse_str(std::string &out) {
        out.clear();
        if (p_ >= s_.size() || s_[p_] != '"') return false;
        p_++;
        while (p_ < s_.size()) {
            char c = s_[p_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (p_ >= s_.size()) return false;
                char e = s_[p_++];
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
                        uint32_t cp = 0;
                        if (!parse_hex4(cp)) return false;
                        if (cp >= 0xD800 && cp <= 0xDBFF && p_ + 6 <= s_.size() &&
                            s_[p_] == '\\' && s_[p_ + 1] == 'u') {
                            p_ += 2;
                            uint32_t lo = 0;
                            if (!parse_hex4(lo)) return false;
                            cp = 0x10000 + (((cp - 0xD800) << 10) | (lo - 0xDC00));
                        }
                        append_utf8(out, cp);
                        break;
                    }
                    default: return false;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }
    bool parse_num(Value &out) {
        const char *start = s_.c_str() + p_;
        char *end = nullptr;
        double v = std::strtod(start, &end);
        if (end == start) return false;
        p_ = (size_t)(end - s_.c_str());
        out.type = Value::Number;
        out.n = v;
        return true;
    }
    bool parse_arr(Value &out) {
        out.type = Value::Array;
        out.arr.clear();
        p_++; // '['
        skip_ws();
        if (p_ < s_.size() && s_[p_] == ']') { p_++; return true; }
        while (p_ < s_.size()) {
            Value elem;
            if (!parse_val(elem)) return false;
            out.arr.push_back(std::move(elem));
            skip_ws();
            if (p_ < s_.size() && s_[p_] == ',') { p_++; continue; }
            if (p_ < s_.size() && s_[p_] == ']') { p_++; return true; }
            return false;
        }
        return false;
    }
    bool parse_obj(Value &out) {
        out.type = Value::Object;
        out.obj.clear();
        p_++; // '{'
        skip_ws();
        if (p_ < s_.size() && s_[p_] == '}') { p_++; return true; }
        while (p_ < s_.size()) {
            skip_ws();
            std::string k;
            if (!parse_str(k)) return false;
            skip_ws();
            if (p_ >= s_.size() || s_[p_] != ':') return false;
            p_++;
            Value v;
            if (!parse_val(v)) return false;
            out.obj[std::move(k)] = std::move(v);
            skip_ws();
            if (p_ < s_.size() && s_[p_] == ',') { p_++; continue; }
            if (p_ < s_.size() && s_[p_] == '}') { p_++; return true; }
            return false;
        }
        return false;
    }
};

inline bool parse(const std::string &src, Value &out) {
    Parser p(src);
    return p.parse(out);
}

inline std::string esc(const std::string &s) {
    std::string r;
    r.reserve(s.size() + 8);
    r.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"':  r += "\\\""; break;
            case '\\': r += "\\\\"; break;
            case '\b': r += "\\b"; break;
            case '\f': r += "\\f"; break;
            case '\n': r += "\\n"; break;
            case '\r': r += "\\r"; break;
            case '\t': r += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    r += buf;
                } else {
                    r.push_back((char)c);
                }
        }
    }
    r.push_back('"');
    return r;
}

inline std::string num_str(double v) {
    if (!std::isfinite(v)) return "0";
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.6g", v);
    return buf;
}

inline std::string f_str(float v) {
    if (!std::isfinite(v)) return "0";
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.4f", (double)v);
    /* Trim trailing zeros */
    std::string s(buf);
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return s;
}

} // namespace jmini
