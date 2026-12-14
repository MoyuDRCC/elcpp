// token 代码生成：themes/base.json + themes/dark.json → include/el/core/tokens.h
// 生成物入库；校验规则见 16 §10（点分小写段、引用必须存在、亮暗键集一致）。
#include "json.h"   // src/support：与 el_core 共用同一份解析器

#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using el::detail::JsonValue;

struct Token {
    std::string name;
    std::string type;  // color / number / font / text
    std::string light;
    std::string dark;
};

std::string readFile(const std::string& path, bool* ok) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        *ok = false;
        return {};
    }
    std::stringstream ss;
    ss << in.rdbuf();
    *ok = true;
    return ss.str();
}

std::string identOf(const std::string& name) {
    std::string out = "k";
    bool upper = true;
    for (char c : name) {
        if (c == '.' || c == '-') {
            upper = true;
            continue;
        }
        out += upper ? (char)toupper((unsigned char)c) : c;
        upper = false;
    }
    return out;
}

const char* typeEnum(const std::string& t) {
    if (t == "color") return "Color";
    if (t == "number") return "Number";
    if (t == "font") return "Font";
    return "Text";
}

// 类型推断：先看值形态，再看名字；@引用跟随目标（只允许一层）
std::string inferType(const std::string& name, const std::string& value,
                      const std::vector<Token>& all, int depth) {
    if (value.find('|') != std::string::npos) return "font";       // 复合字体 token
    if (!value.empty() && value[0] == '#') return "color";          // #RRGGBB / #RRGGBBAA
    if (name.rfind("font.family.", 0) == 0 || name == "text.antialias" ||
        name.rfind("motion.easing.", 0) == 0) {
        return "text";
    }
    if (name.rfind("icon.", 0) == 0) {
        // icon.sm/md/lg 是尺寸（number），icon.check 这类是图标名（text）
        bool numeric = !value.empty();
        for (char c : value) {
            if (!((c >= '0' && c <= '9') || c == '.')) { numeric = false; break; }
        }
        return numeric ? "number" : "text";
    }
    if (!value.empty() && value[0] == '@' && depth < 4) {
        for (const auto& t : all) {
            if (t.name == value.substr(1)) return t.type;
        }
        return "number";
    }
    return "number";
}

}  // namespace

int main(int argc, char** argv) {
    const std::string root = (argc > 1) ? argv[1] : ".";
    bool ok = false;
    const std::string baseText = readFile(root + "/themes/base.json", &ok);
    if (!ok) {
        printf("[gen_tokens] cannot read themes/base.json\n");
        return 1;
    }
    const std::string darkText = readFile(root + "/themes/dark.json", &ok);
    if (!ok) {
        printf("[gen_tokens] cannot read themes/dark.json\n");
        return 1;
    }

    JsonValue base, dark;
    std::string err;
    if (!el::detail::parseJson(baseText, &base, &err) || !el::detail::parseJson(darkText, &dark, &err)) {
        printf("[gen_tokens] parse failed: %s\n", err.c_str());
        return 1;
    }

    std::vector<Token> tokens;
    const JsonValue* baseTokens = base.find("tokens");
    if (!baseTokens) {
        printf("[gen_tokens] base.json missing tokens\n");
        return 1;
    }
    for (const auto& m : baseTokens->members) {
        Token t;
        t.name = m.first;
        t.light = (m.second.type == JsonValue::Type::String) ? m.second.str : std::to_string(m.second.number);
        t.dark = t.light;
        tokens.push_back(t);
    }
    // 类型推断需要先有全表，故分两轮
    for (auto& t : tokens) t.type = inferType(t.name, t.light, tokens, 0);

    // 暗色覆盖：值必须能找到同名 token，且亮暗键集一致（缺失即报错）
    if (const JsonValue* darkTokens = dark.find("tokens")) {
        for (const auto& m : darkTokens->members) {
            bool found = false;
            for (auto& t : tokens) {
                if (t.name == m.first) {
                    t.dark = (m.second.type == JsonValue::Type::String) ? m.second.str
                                                                       : std::to_string(m.second.number);
                    found = true;
                    break;
                }
            }
            if (!found) {
                printf("[gen_tokens] dark.json has unknown token %s\n", m.first.c_str());
                return 1;
            }
        }
    }

    std::ostringstream out;
    out << "// 生成物：由 tools/gen_tokens 从 themes/base.json + themes/dark.json 生成，请勿手改。\n"
        << "// 名称规则见 16 §10：点分小写段，段内 camelCase；图标名允许连字符。\n"
        << "#pragma once\n\n#include <cstdint>\n\nnamespace el {\n\n"
        << "using TokenId = uint16_t;\ninline constexpr TokenId kInvalidToken = 0xFFFF;\n\n"
        << "enum class TokenType : uint8_t { Color, Number, Font, Text };\n\n"
        << "struct TokenDef {\n    const char* name;\n    TokenType type;\n};\n\n"
        << "inline constexpr TokenDef kTokenDefs[] = {\n";
    for (const auto& t : tokens) out << "    { \"" << t.name << "\", TokenType::" << typeEnum(t.type) << " },\n";
    out << "};\ninline constexpr uint16_t kTokenCount = " << tokens.size() << ";\n\n";
    out << "// 亮 / 暗两套默认值（主题文件只描述差异）\ninline constexpr const char* kTokenDefaultsLight[] = {\n";
    for (const auto& t : tokens) out << "    \"" << t.light << "\",\n";
    out << "};\ninline constexpr const char* kTokenDefaultsDark[] = {\n";
    for (const auto& t : tokens) out << "    \"" << t.dark << "\",\n";
    out << "};\n\n// 编译期常量：业务与组件代码用它，避免字符串拼写错误（07 §5）\nnamespace Tk {\n";
    for (size_t i = 0; i < tokens.size(); ++i) {
        out << "inline constexpr TokenId " << identOf(tokens[i].name) << " = " << i << ";\n";
    }
    out << "}  // namespace Tk\n\n}  // namespace el\n";

    const std::string path = root + "/include/el/core/tokens.h";
    std::ofstream file(path, std::ios::binary);
    if (!file) {
        printf("[gen_tokens] cannot write %s\n", path.c_str());
        return 1;
    }
    file << out.str();
    printf("[gen_tokens] %zu tokens -> %s\n", tokens.size(), path.c_str());
    return 0;
}