// json_min.hpp — tiny recursive-descent JSON parser + writer (internal).
#ifndef MEMBRANE_JSON_MIN_HPP
#define MEMBRANE_JSON_MIN_HPP

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace membrane::json {

struct Value {
    enum Type { NUL, BOOL, NUM, STR, ARR, OBJ } type = NUL;
    bool boolean = false;
    double number = 0.0;
    std::string string;
    std::vector<Value> array;
    std::vector<std::pair<std::string, Value>> object;

    Value() = default;
    Value(Type t) : type(t) {}
    Value(std::nullptr_t) : type(NUL) {}
    Value(bool b) : type(BOOL), boolean(b) {}
    Value(int v) : type(NUM), number(static_cast<double>(v)) {}
    Value(long v) : type(NUM), number(static_cast<double>(v)) {}
    Value(double v) : type(NUM), number(v) {}
    Value(const char* s) : type(STR), string(s) {}
    Value(std::string s) : type(STR), string(std::move(s)) {}

    const Value* find(const std::string& key) const {
        if (type != OBJ) return nullptr;
        for (const auto& kv : object)
            if (kv.first == key) return &kv.second;
        return nullptr;
    }
    Value* find(const std::string& key) {
        return const_cast<Value*>(static_cast<const Value*>(this)->find(key));
    }
    double asNumber(double fallback = 0.0) const {
        return type == NUM ? number : fallback;
    }
    std::string asString(const std::string& fallback = "") const {
        return type == STR ? string : fallback;
    }
    bool asBool(bool fallback = false) const {
        return type == BOOL ? boolean : fallback;
    }
};

class Parser {
public:
    explicit Parser(const std::string& s) : s_(s) {}

    bool parse(Value& out, std::string& err) {
        skipWs();
        if (!parseValue(out)) {
            err = "JSON parse error at offset " + std::to_string(pos_) + ": " + err_;
            return false;
        }
        skipWs();
        if (pos_ != s_.size()) {
            err = "JSON trailing data at offset " + std::to_string(pos_);
            return false;
        }
        return true;
    }

private:
    const std::string& s_;
    size_t pos_ = 0;
    std::string err_;

    [[noreturn]] void fail(const std::string& m) {
        err_ = m;
        throw ParseError();
    }
    struct ParseError {};

    char peek() const { return pos_ < s_.size() ? s_[pos_] : '\0'; }
    char get() { return pos_ < s_.size() ? s_[pos_++] : '\0'; }
    void skipWs() {
        while (pos_ < s_.size()) {
            char c = s_[pos_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') ++pos_;
            else break;
        }
    }
    bool consume(char c) {
        if (peek() == c) { ++pos_; return true; }
        return false;
    }

    bool parseValue(Value& v) {
        skipWs();
        char c = peek();
        try {
            if (c == '{') return parseObject(v);
            if (c == '[') return parseArray(v);
            if (c == '"') { v.type = Value::STR; v.string = parseString(); return true; }
            if (c == 't') { parseLiteral("true"); v = Value(true); return true; }
            if (c == 'f') { parseLiteral("false"); v = Value(false); return true; }
            if (c == 'n') { parseLiteral("null"); v = Value(nullptr); return true; }
            if (c == '-' || (c >= '0' && c <= '9')) { v.type = Value::NUM; v.number = parseNumber(); return true; }
            fail("unexpected character '" + std::string(1, c) + "'");
        } catch (const ParseError&) {
            return false;
        }
        return false;
    }

    void parseLiteral(const char* lit) {
        size_t len = std::string(lit).size();
        if (s_.compare(pos_, len, lit) != 0) fail("invalid literal");
        pos_ += len;
    }

    double parseNumber() {
        size_t start = pos_;
        if (peek() == '-') ++pos_;
        while (pos_ < s_.size() && (std::isdigit(static_cast<unsigned char>(peek())))) ++pos_;
        if (peek() == '.') {
            ++pos_;
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(peek()))) ++pos_;
        }
        if (peek() == 'e' || peek() == 'E') {
            ++pos_;
            if (peek() == '+' || peek() == '-') ++pos_;
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(peek()))) ++pos_;
        }
        std::string tok = s_.substr(start, pos_ - start);
        char* end = nullptr;
        double d = std::strtod(tok.c_str(), &end);
        if (end == tok.c_str()) fail("bad number '" + tok + "'");
        return d;
    }

    std::string parseString() {
        if (get() != '"') fail("expected string");
        std::string out;
        while (true) {
            char c = get();
            if (c == '\0') fail("unterminated string");
            if (c == '"') break;
            if (c == '\\') {
                char e = get();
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
                        unsigned code = 0;
                        for (int k = 0; k < 4; ++k) {
                            char h = get();
                            code <<= 4;
                            if (h >= '0' && h <= '9') code |= static_cast<unsigned>(h - '0');
                            else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned>(h - 'A' + 10);
                            else fail("bad unicode escape");
                        }
                        if (code < 0x80) out.push_back(static_cast<char>(code));
                        else if (code < 0x800) {
                            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
                            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                        } else {
                            out.push_back(static_cast<char>(0xE0 | (code >> 12)));
                            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                        }
                        break;
                    }
                    default: fail("bad escape");
                }
            } else {
                out.push_back(c);
            }
        }
        return out;
    }

    bool parseObject(Value& v) {
        v.type = Value::OBJ;
        ++pos_;  // '{'
        skipWs();
        if (consume('}')) return true;
        while (true) {
            skipWs();
            if (peek() != '"') fail("expected object key string");
            std::string key = parseString();
            skipWs();
            if (!consume(':')) fail("expected ':' after key");
            Value val;
            if (!parseValue(val)) return false;
            v.object.emplace_back(std::move(key), std::move(val));
            skipWs();
            char c = get();
            if (c == '}') return true;
            if (c != ',') fail("expected ',' or '}' in object");
        }
    }

    bool parseArray(Value& v) {
        v.type = Value::ARR;
        ++pos_;  // '['
        skipWs();
        if (consume(']')) return true;
        while (true) {
            Value val;
            if (!parseValue(val)) return false;
            v.array.push_back(std::move(val));
            skipWs();
            char c = get();
            if (c == ']') return true;
            if (c != ',') fail("expected ',' or ']' in array");
        }
    }
};

inline bool parse(const std::string& text, Value& out, std::string& err) {
    Parser p(text);
    return p.parse(out, err);
}

// ---- writer ---------------------------------------------------------------

inline void appendNumber(std::string& out, double v) {
    if (std::isnan(v)) { out += "null"; return; }
    if (std::isinf(v)) { out += (v < 0 ? "-1e999" : "1e999"); return; }
    char buf[32];
    int len = std::snprintf(buf, sizeof(buf), "%.12g", v);
    if (len > 0) out.append(buf, static_cast<size_t>(len));
    else out += "0";
}

inline void appendString(std::string& out, const std::string& s) {
    out.push_back('"');
    for (unsigned char c : s) {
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
                    char hex[8];
                    std::snprintf(hex, sizeof(hex), "\\u%04x", c);
                    out += hex;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    out.push_back('"');
}

inline void dumpTo(std::string& out, const Value& v) {
    switch (v.type) {
        case Value::NUL: out += "null"; break;
        case Value::BOOL: out += v.boolean ? "true" : "false"; break;
        case Value::NUM: appendNumber(out, v.number); break;
        case Value::STR: appendString(out, v.string); break;
        case Value::ARR: {
            out.push_back('[');
            for (size_t i = 0; i < v.array.size(); ++i) {
                if (i) out.push_back(',');
                dumpTo(out, v.array[i]);
            }
            out.push_back(']');
            break;
        }
        case Value::OBJ: {
            out.push_back('{');
            for (size_t i = 0; i < v.object.size(); ++i) {
                if (i) out.push_back(',');
                appendString(out, v.object[i].first);
                out.push_back(':');
                dumpTo(out, v.object[i].second);
            }
            out.push_back('}');
            break;
        }
    }
}

inline std::string dump(const Value& v) {
    std::string out;
    out.reserve(4096);
    dumpTo(out, v);
    return out;
}

}  // namespace membrane::json

#endif  // MEMBRANE_JSON_MIN_HPP
