// 极简 JSON 解析：只服务主题文件，不追求通用性（18 §4 未知键即失败）。
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace el::detail {

struct JsonValue {
    enum class Type : uint8_t { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string str;
    std::vector<JsonValue> items;
    std::vector<std::pair<std::string, JsonValue>> members;

    const JsonValue* find(const char* key) const {
        for (const auto& m : members) {
            if (m.first == key) return &m.second;
        }
        return nullptr;
    }

    const JsonValue* field(const char* key) const { return find(key); }
    const std::vector<std::pair<std::string, JsonValue>>* asObject() const {
        return type == Type::Object ? &members : nullptr;
    }
    const std::vector<JsonValue>* asArray() const { return type == Type::Array ? &items : nullptr; }
    const std::string* asString() const { return type == Type::String ? &str : nullptr; }
    double asNumber(double fallback = 0.0) const { return type == Type::Number ? number : fallback; }
    bool asBool(bool fallback = false) const { return type == Type::Bool ? boolean : fallback; }
};

// 解析失败时 error 带"第 N 行"定位信息（07 §8：失败保留旧主题并输出行号）
bool parseJson(const std::string& text, JsonValue* out, std::string* error);

}  // namespace el::detail
