// 递归下降 JSON：主题文件只需要对象 / 数组 / 字符串 / 数字 / 布尔。
#include "json.h"

#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>

namespace el::detail {
namespace {

struct Parser {
    static constexpr int kMaxDepth = 64;
    const std::string& s;
    size_t i = 0;
    int line = 1;
    int depth = 0;
    std::string error;

    explicit Parser(const std::string& text) : s(text) {
        // 跳过 UTF-8 BOM
        if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB &&
            (unsigned char)s[2] == 0xBF) {
            i = 3;
        }
    }

    void skipWs() {
        while (i < s.size()) {
            const char c = s[i];
            if (c == '\n') { ++line; ++i; }
            else if (c == ' ' || c == '\t' || c == '\r') ++i;
            else break;
        }
    }

    bool fail(const char* msg) {
        if (error.empty()) error = std::string(msg) + " at line " + std::to_string(line);
        return false;
    }

    bool parseString(std::string& out) {
        if (i >= s.size() || s[i] != '"') return fail("expected string");
        ++i;
        while (i < s.size() && s[i] != '"') {
            if (s[i] == '\n' || s[i] == '\r') return fail("unescaped newline in string");
            if (s[i] == '\\') {
                ++i;
                if (i >= s.size()) return fail("unterminated escape");
                switch (s[i]) {
                    case '"': out += '"'; break;
                    case '\\': out += '\\'; break;
                    case '/': out += '/'; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case 'n': out += '\n'; break;
                    case 'r': out += '\r'; break;
                    case 't': out += '\t'; break;
                    case 'u': {
                        if (i + 4 >= s.size()) return fail("invalid unicode escape");
                        uint32_t cp = 0;
                        for (int k = 1; k <= 4; ++k) {
                            const char hc = s[i + k];
                            uint32_t d = 0;
                            if (hc >= '0' && hc <= '9') d = (uint32_t)(hc - '0');
                            else if (hc >= 'a' && hc <= 'f') d = (uint32_t)(hc - 'a' + 10);
                            else if (hc >= 'A' && hc <= 'F') d = (uint32_t)(hc - 'A' + 10);
                            else return fail("invalid hex in unicode escape");
                            cp = (cp << 4) | d;
                        }
                        i += 4;
                        if (cp <= 0x7F) {
                            out += (char)cp;
                        } else if (cp <= 0x7FF) {
                            out += (char)(0xC0 | (cp >> 6));
                            out += (char)(0x80 | (cp & 0x3F));
                        } else {
                            out += (char)(0xE0 | (cp >> 12));
                            out += (char)(0x80 | ((cp >> 6) & 0x3F));
                            out += (char)(0x80 | (cp & 0x3F));
                        }
                        break;
                    }
                    default: return fail("invalid escape");
                }
                ++i;
            } else {
                out += s[i++];
            }
        }
        if (i >= s.size()) return fail("unterminated string");
        ++i;
        return true;
    }

    bool matchLiteral(const char* lit, size_t len) {
        if (s.size() - i < len) return false;
        return s.compare(i, len, lit) == 0;
    }

    bool parseValue(JsonValue& v) {
        skipWs();
        if (i >= s.size()) return fail("unexpected end");
        const char c = s[i];
        if (c == '{') return parseObject(v);
        if (c == '[') return parseArray(v);
        if (c == '"') {
            v.type = JsonValue::Type::String;
            return parseString(v.str);
        }
        if (c == 't') {
            if (!matchLiteral("true", 4)) return fail("invalid literal");
            v.type = JsonValue::Type::Bool;
            v.boolean = true;
            i += 4;
            return true;
        }
        if (c == 'f') {
            if (!matchLiteral("false", 5)) return fail("invalid literal");
            v.type = JsonValue::Type::Bool;
            v.boolean = false;
            i += 5;
            return true;
        }
        if (c == 'n') {
            if (!matchLiteral("null", 4)) return fail("invalid literal");
            v.type = JsonValue::Type::Null;
            i += 4;
            return true;
        }
        // RFC 8259 数字语法限制：只允许 '-' 或数字开头，拒绝 NaN/Inf/0x/+
        if (c != '-' && !(c >= '0' && c <= '9')) return fail("invalid number");
        char* end = nullptr;
        const double num = std::strtod(s.c_str() + i, &end);
        if (end == s.c_str() + i || !std::isfinite(num)) return fail("invalid number");
        i = (size_t)(end - s.c_str());
        v.type = JsonValue::Type::Number;
        v.number = num;
        return true;
    }

    bool parseObject(JsonValue& v) {
        if (++depth > kMaxDepth) return fail("max nesting depth exceeded");
        v.type = JsonValue::Type::Object;
        ++i;
        skipWs();
        if (i < s.size() && s[i] == '}') { ++i; --depth; return true; }
        for (;;) {
            skipWs();
            std::string key;
            if (!parseString(key)) return false;
            skipWs();
            if (i >= s.size() || s[i] != ':') return fail("expected ':'");
            ++i;
            JsonValue child;
            if (!parseValue(child)) return false;
            v.members.emplace_back(std::move(key), std::move(child));
            skipWs();
            if (i < s.size() && s[i] == ',') { ++i; continue; }
            if (i < s.size() && s[i] == '}') { ++i; --depth; return true; }
            return fail("expected ',' or '}'");
        }
    }

    bool parseArray(JsonValue& v) {
        if (++depth > kMaxDepth) return fail("max nesting depth exceeded");
        v.type = JsonValue::Type::Array;
        ++i;
        skipWs();
        if (i < s.size() && s[i] == ']') { ++i; --depth; return true; }
        for (;;) {
            JsonValue child;
            if (!parseValue(child)) return false;
            v.items.push_back(std::move(child));
            skipWs();
            if (i < s.size() && s[i] == ',') { ++i; continue; }
            if (i < s.size() && s[i] == ']') { ++i; --depth; return true; }
            return fail("expected ',' or ']'");
        }
    }
};

}  // namespace

bool parseJson(const std::string& text, JsonValue* out, std::string* error) {
    if (!out) return false;
    *out = JsonValue{};
    Parser p(text);
    if (!p.parseValue(*out)) {
        if (error) *error = p.error;
        return false;
    }
    p.skipWs();
    if (p.i != text.size()) {
        if (error) *error = "trailing characters at line " + std::to_string(p.line);
        return false;
    }
    return true;
}

}  // namespace el::detail
