// 主题：token 表解析、覆盖应用、分级失效判定（07）。
#include "el/core/theme.h"

#include "el/core/log.h"
#include "json.h"   // src/support：主题解析与 token 生成共用
#include "runtime.h"
#include "utf.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>

namespace el {
namespace {

using detail::utf8ToWide;

bool parseNumberStrict(const std::string& s, float* out) {
    if (s.empty()) return false;
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || !std::isfinite(v)) return false;
    while (*end == ' ' || *end == '\t') ++end;
    if (*end != '\0') return false;
    *out = static_cast<float>(v);
    return true;
}

// 名称 → 下标：只在首次查询时建表，之后是 O(1)（07 §5）
const std::unordered_map<std::string, uint16_t>& nameIndex() {
    static const std::unordered_map<std::string, uint16_t> map = [] {
        std::unordered_map<std::string, uint16_t> m;
        for (uint16_t i = 0; i < kTokenCount; ++i) m.emplace(kTokenDefs[i].name, i);
        return m;
    }();
    return map;
}

bool isHex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

Color parseColor(const std::string& text, bool* ok) {
    *ok = false;
    if (text.size() != 7 && text.size() != 9) return Color{};
    if (text[0] != '#') return Color{};
    uint32_t value = 0;
    for (size_t i = 1; i < text.size(); ++i) {
        if (!isHex(text[i])) return Color{};
        const char c = text[i];
        const uint32_t digit = (c <= '9') ? (uint32_t)(c - '0') : (uint32_t)((c | 32) - 'a' + 10);
        value = (value << 4) | digit;
    }
    // 6 位 = RRGGBB（不透明），8 位 = RRGGBBAA（后两位是 alpha，与 token 表写法一致）
    if (text.size() == 7) value |= 0xFF000000u;
    else {
        const uint32_t rgb = value >> 8;
        const uint32_t alpha = value & 0xFFu;
        value = (alpha << 24) | rgb;
    }
    *ok = true;
    return Color(value);
}

bool isFontSizeToken(const char* name) {
    const std::string n(name);
    return n.rfind("font.", 0) == 0;
}

// 几何类 token 改值必须重排：间距、圆角、控件高度、内边距（07 §8 分级失效）
bool isLayoutToken(const char* name) {
    const std::string n(name);
    return n.rfind("space.", 0) == 0 || n.rfind("radius.", 0) == 0 ||
           n.rfind("control.", 0) == 0 || n.rfind("icon.", 0) == 0 ||
           n.rfind("border.", 0) == 0 || n.rfind("focus.", 0) == 0 ||
           n.find(".height") != std::string::npos || n.find(".width") != std::string::npos ||
           n.find(".padding") != std::string::npos || n.find(".size") != std::string::npos ||
           n.find(".gap") != std::string::npos;
}

}  // namespace

Theme::Theme() {
    colors_.assign(kTokenCount, Color{});
    numbers_.assign(kTokenCount, 0.f);
    fonts_.assign(kTokenCount, FontSpec{});
    texts_.assign(kTokenCount, std::wstring{});
    loadDefaults(false);
}

Theme& Theme::current() {
    static Theme theme;
    return theme;
}

uint16_t Theme::tokenCount() const {
    return static_cast<uint16_t>(kTokenCount + customDefs_.size());
}

const char* Theme::tokenNameOf(uint16_t index) const {
    if (index < kTokenCount) return kTokenDefs[index].name;
    const size_t ci = static_cast<size_t>(index - kTokenCount);
    return ci < customDefs_.size() ? customDefs_[ci].name.c_str() : "";
}

TokenType Theme::tokenTypeOf(uint16_t index) const {
    if (index < kTokenCount) return kTokenDefs[index].type;
    const size_t ci = static_cast<size_t>(index - kTokenCount);
    return ci < customDefs_.size() ? customDefs_[ci].type : TokenType::Color;
}

const char* Theme::defaultValueOf(uint16_t index, bool dark) const {
    if (index < kTokenCount) return dark ? kTokenDefaultsDark[index] : kTokenDefaultsLight[index];
    const size_t ci = static_cast<size_t>(index - kTokenCount);
    if (ci >= customDefs_.size()) return "";
    return dark ? customDefs_[ci].darkDefault.c_str() : customDefs_[ci].lightDefault.c_str();
}

TokenId Theme::find(const char* name) const {
    if (!name || !*name) return kInvalidToken;
    const auto& map = nameIndex();
    const auto it = map.find(name);
    if (it != map.end()) return it->second;
    for (size_t i = 0; i < customDefs_.size(); ++i) {
        if (customDefs_[i].name == name) return static_cast<TokenId>(kTokenCount + i);
    }
    return kInvalidToken;
}

TokenId Theme::registerCustomToken(const char* name, TokenType type, const char* lightDefault,
                                   const char* darkDefault) {
    if (!name || !*name || !lightDefault || !darkDefault) return kInvalidToken;
    const TokenId existing = find(name);
    if (existing != kInvalidToken) {
        if (existing < kTokenCount || tokenTypeOf(existing) != type) return kInvalidToken;
        CustomTokenDef& def = customDefs_[static_cast<size_t>(existing - kTokenCount)];
        const bool sameDefaults = (def.lightDefault == lightDefault && def.darkDefault == darkDefault);
        def.lightDefault = lightDefault;
        def.darkDefault = darkDefault;
        if (!sameDefaults) {
            const uint16_t total = tokenCount();
            std::vector<bool> overridden(total, false);
            for (const auto& kv : overrides_) {
                if (kv.first < total) overridden[kv.first] = true;
            }
            Change local{};
            if (!overridden[existing]) {
                applyValue(existing, dark_ ? def.darkDefault : def.lightDefault, &local);
            }
            for (uint16_t i = 0; i < total; ++i) {
                if (overridden[i]) continue;
                const char* defStr = defaultValueOf(i, dark_);
                if (std::strchr(defStr, '@') != nullptr) applyValue(i, defStr, &local);
            }
            if (this == &Theme::current() && (local.paint || local.layout || local.text)) {
                detail::bumpThemeEpoch(local);
            }
        }
        return existing;
    }
    const uint16_t total = tokenCount();
    if (total >= kInvalidToken) return kInvalidToken;
    customDefs_.push_back(CustomTokenDef{ name, type, lightDefault, darkDefault });
    colors_.push_back(Color{});
    numbers_.push_back(0.f);
    fonts_.push_back(FontSpec{});
    texts_.push_back(std::wstring{});
    Change local{};
    if (!applyValue(total, dark_ ? darkDefault : lightDefault, &local)) {
        customDefs_.pop_back();
        colors_.pop_back();
        numbers_.pop_back();
        fonts_.pop_back();
        texts_.pop_back();
        return kInvalidToken;
    }
    if (this == &Theme::current() && (local.paint || local.layout || local.text)) {
        detail::bumpThemeEpoch(local);
    }
    return total;
}

TokenId Theme::registerColorToken(const char* name, const char* lightDefault, const char* darkDefault) {
    return registerCustomToken(name, TokenType::Color, lightDefault, darkDefault);
}

TokenId Theme::registerNumberToken(const char* name, const char* lightDefault, const char* darkDefault) {
    return registerCustomToken(name, TokenType::Number, lightDefault, darkDefault);
}

TokenId Theme::registerTextToken(const char* name, const char* lightDefault, const char* darkDefault) {
    return registerCustomToken(name, TokenType::Text, lightDefault, darkDefault);
}

const wchar_t* Theme::internFamily(const std::wstring& name) {
    for (const auto& existing : *familyPool_) {
        if (existing == name) return existing.c_str();
    }
    familyPool_->push_back(name);
    return familyPool_->back().c_str();
}

void Theme::loadDefaults(bool dark) {
    dark_ = dark;
    Change change;
    const uint16_t total = tokenCount();
    for (uint16_t i = 0; i < total; ++i) {
        applyValue(i, defaultValueOf(i, dark), &change);
    }
    grayscale_ = (texts_[Tk::kTextAntialias] == L"grayscale");
}

Theme::Change Theme::switchMode(bool dark) {
    Theme staging = *this;
    staging.dark_ = dark;
    Change dummy{};
    staging.loadDefaults(dark);
    const uint16_t total = staging.tokenCount();
    std::vector<bool> overridden(total, false);
    for (const auto& kv : staging.overrides_) {
        if (kv.first < total && staging.applyValue(kv.first, kv.second, &dummy)) {
            overridden[kv.first] = true;
        }
    }
    for (uint16_t i = 0; i < total; ++i) {
        if (overridden[i]) continue;
        const char* defStr = staging.defaultValueOf(i, staging.dark_);
        if (std::strchr(defStr, '@') != nullptr) staging.applyValue(i, defStr, &dummy);
    }
    staging.grayscale_ = (staging.texts_[Tk::kTextAntialias] == L"grayscale");

    Change diff{};
    for (uint16_t i = 0; i < total; ++i) {
        if (!(colors_[i] == staging.colors_[i])) diff.paint = true;
        if (numbers_[i] != staging.numbers_[i]) {
            const char* name = tokenNameOf(i);
            if (isFontSizeToken(name)) diff.text = true;
            else if (isLayoutToken(name)) diff.layout = true;
            else diff.paint = true;
        }
        if (!(fonts_[i] == staging.fonts_[i])) { diff.text = true; diff.layout = true; }
        if (texts_[i] != staging.texts_[i]) diff.paint = true;
    }
    if (grayscale_ != staging.grayscale_) diff.paint = true;
    *this = std::move(staging);
    return diff;
}

bool Theme::applyValue(uint16_t index, const std::string& rawValue, Change* change) {
    const char* defName = tokenNameOf(index);
    const TokenType defType = tokenTypeOf(index);
    std::string value = rawValue;

    // 一层间接：值可以是另一个 token 的引用（07 §4）
    // 组合字体 token（a|b|c|d）由 Font 分支逐段解析，不能当整体引用
    if (defType != TokenType::Font && !value.empty() && value[0] == '@') {
        const TokenId ref = find(value.c_str() + 1);
        if (ref == kInvalidToken || tokenTypeOf(ref) != defType) {
            lastError_ = std::string("bad reference ") + value + " for " + defName;
            logMessage(LogLevel::Error, "theme", "%s", lastError_.c_str());
            return false;
        }
        if (defType == TokenType::Color) {
            if (!(colors_[index] == colors_[ref])) change->paint = true;
            colors_[index] = colors_[ref];
            return true;
        }
        if (defType == TokenType::Text) {
            if (texts_[index] != texts_[ref]) change->paint = true;
            texts_[index] = texts_[ref];
            return true;
        }
        char buf[32];
        snprintf(buf, sizeof(buf), "%g", numbers_[ref]);
        value = buf;
    }

    switch (defType) {
        case TokenType::Color: {
            bool ok = false;
            const Color c = parseColor(value, &ok);
            if (!ok) {
                lastError_ = std::string("bad color ") + value + " for " + defName;
                logMessage(LogLevel::Error, "theme", "%s", lastError_.c_str());
                return false;
            }
            if (!(colors_[index] == c)) change->paint = true;
            colors_[index] = c;
            return true;
        }
        case TokenType::Number: {
            float v = 0.f;
            if (!parseNumberStrict(value, &v)) {
                lastError_ = std::string("bad number ") + value + " for " + defName;
                logMessage(LogLevel::Error, "theme", "%s", lastError_.c_str());
                return false;
            }
            if (numbers_[index] != v) {
                if (isFontSizeToken(defName)) change->text = true;
                else if (isLayoutToken(defName)) change->layout = true;
                else change->paint = true;
            }
            numbers_[index] = v;
            return true;
        }
        case TokenType::Font: {
            // 组合 token：family|size|weight|lineHeight；family 段可以是 @引用
            std::vector<std::string> parts;
            std::string cur;
            for (char c : value) {
                if (c == '|') { parts.push_back(cur); cur.clear(); }
                else cur += c;
            }
            parts.push_back(cur);

            auto resolveNumber = [&](const std::string& seg, float* out) -> bool {
                if (!seg.empty() && seg[0] == '@') {
                    const TokenId id = find(seg.c_str() + 1);
                    if (id == kInvalidToken || tokenTypeOf(id) != TokenType::Number) return false;
                    *out = numbers_[id];
                    return true;
                }
                return parseNumberStrict(seg, out);
            };

            FontSpec spec = fonts_[index];
            if (!parts.empty() && !parts[0].empty()) {
                const std::string& fam = parts[0];
                if (fam[0] == '@') {
                    const TokenId id = find(fam.c_str() + 1);
                    if (id == kInvalidToken || tokenTypeOf(id) != TokenType::Text) return false;
                    spec.family = internFamily(texts_[id]);
                } else {
                    spec.family = internFamily(utf8ToWide(fam));
                }
            }
            if (parts.size() > 1 && !resolveNumber(parts[1], &spec.size)) return false;
            if (spec.size <= 0.f) spec.size = 14.f;
            if (parts.size() > 2) {
                float w = 400.f;
                if (!resolveNumber(parts[2], &w)) return false;
                spec.weight = static_cast<int>(w);
            }
            if (parts.size() > 3 && !resolveNumber(parts[3], &spec.lineHeight)) return false;

            if (!(fonts_[index] == spec)) {
                change->text = true;
                change->layout = true;
            }
            fonts_[index] = spec;
            return true;
        }
        case TokenType::Text: {
            std::wstring w = utf8ToWide(value);
            if (texts_[index] != w) change->paint = true;
            texts_[index] = std::move(w);
            return true;
        }
    }
    return false;
}

bool Theme::loadFile(const std::string& path, Change* change, std::string* error) {
    std::ifstream in(detail::pathFromUtf8(path));
    if (!in) {
        if (error) *error = "cannot open " + path;
        return false;
    }
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string text = ss.str();

    detail::JsonValue root;
    std::string parseError;
    if (!detail::parseJson(text, &root, &parseError)) {
        if (error) *error = path + ": " + parseError;
        return false;
    }
    if (root.type != detail::JsonValue::Type::Object) {
        if (error) *error = path + ": root must be an object";
        return false;
    }

    // 事务式在临时副本上重算（defaults + 新覆盖），全部校验通过再原子提交，失败保留旧主题（07 §8）
    Theme staging = *this;
    staging.overrides_.clear();

    auto collectEntry = [&](uint16_t id, const detail::JsonValue& val) -> bool {
        std::string str;
        if (val.type == detail::JsonValue::Type::String) {
            str = val.str;
        } else if (val.type == detail::JsonValue::Type::Number) {
            char buf[64];
            snprintf(buf, sizeof(buf), "%g", val.number);
            str = buf;
        } else {
            if (error) *error = path + ": invalid value type for " + tokenNameOf(id);
            return false;
        }
        staging.overrides_.emplace_back(id, std::move(str));
        return true;
    };

    // tokens：键必须是已知 token（未知键即错误）
    if (const detail::JsonValue* tokens = root.find("tokens")) {
        if (tokens->type != detail::JsonValue::Type::Object) {
            if (error) *error = path + ": tokens must be an object";
            return false;
        }
        for (const auto& member : tokens->members) {
            const TokenId id = find(member.first.c_str());
            if (id == kInvalidToken) {
                if (error) *error = path + ": unknown token " + member.first;
                return false;
            }
            if (!collectEntry(id, member.second)) return false;
        }
    }

    // components：键统一加小写前缀，合并进同一张表（07 §4、评审 R13）
    if (const detail::JsonValue* comps = root.find("components")) {
        if (comps->type != detail::JsonValue::Type::Object) {
            if (error) *error = path + ": components must be an object";
            return false;
        }
        for (const auto& comp : comps->members) {
            if (comp.second.type != detail::JsonValue::Type::Object) {
                if (error) *error = path + ": component section must be an object";
                return false;
            }
            std::string prefix;
            for (char c : comp.first) prefix += (char)tolower((unsigned char)c);
            for (const auto& member : comp.second.members) {
                const std::string full = prefix + "." + member.first;
                const TokenId id = find(full.c_str());
                if (id == kInvalidToken) {
                    if (error) *error = path + ": unknown token " + full;
                    return false;
                }
                if (!collectEntry(id, member.second)) return false;
            }
        }
    }

    // 两遍应用：先重算默认表 + 覆盖项，再重放一次 @引用 以让 base token 覆盖级联到衍生 token
    Change dummy;
    staging.loadDefaults(staging.dark_);
    for (const auto& kv : staging.overrides_) {
        if (!staging.applyValue(kv.first, kv.second, &dummy)) {
            if (error) *error = staging.lastError_;
            return false;
        }
    }
    // 仅重放依赖其他 token（@引用）的默认项（跳过被用户显式覆盖的键）
    const uint16_t total = staging.tokenCount();
    std::vector<bool> overridden(total, false);
    for (const auto& kv : staging.overrides_) {
        if (kv.first < total) overridden[kv.first] = true;
    }
    for (uint16_t i = 0; i < total; ++i) {
        if (overridden[i]) continue;
        const char* defStr = staging.defaultValueOf(i, staging.dark_);
        if (std::strchr(defStr, '@') != nullptr) staging.applyValue(i, defStr, &dummy);
    }
    staging.grayscale_ = (staging.texts_[Tk::kTextAntialias] == L"grayscale");

    Change diff{};
    for (uint16_t i = 0; i < total; ++i) {
        if (!(colors_[i] == staging.colors_[i])) diff.paint = true;
        if (numbers_[i] != staging.numbers_[i]) {
            const char* name = tokenNameOf(i);
            if (isFontSizeToken(name)) diff.text = true;
            else if (isLayoutToken(name)) diff.layout = true;
            else diff.paint = true;
        }
        if (!(fonts_[i] == staging.fonts_[i])) { diff.text = true; diff.layout = true; }
        if (texts_[i] != staging.texts_[i]) diff.paint = true;
    }

    *this = std::move(staging);
    if (change) *change = diff;
    return true;
}

bool Theme::setOverride(const char* key, const char* value, Change* change, std::string* error) {
    const TokenId id = find(key);
    if (id == kInvalidToken) {
        if (error) *error = std::string("unknown token ") + key;
        return false;
    }
    Theme staging = *this;
    Change local;
    if (!staging.applyValue(id, value, &local)) {
        if (error) *error = staging.lastError_;
        return false;
    }
    // 记录到 overrides_，保证后续切明暗模式或二次 setOverride 级联时不丢失用户覆盖
    bool updated = false;
    for (auto& kv : staging.overrides_) {
        if (kv.first == id) {
            kv.second = value;
            updated = true;
            break;
        }
    }
    if (!updated) staging.overrides_.emplace_back(id, value);
    const uint16_t total = staging.tokenCount();
    std::vector<bool> overridden(total, false);
    for (const auto& kv : staging.overrides_) {
        if (kv.first < total) overridden[kv.first] = true;
    }
    // 级联刷新未显式覆盖的 @引用
    for (uint16_t i = 0; i < total; ++i) {
        if (overridden[i]) continue;
        const char* defStr = staging.defaultValueOf(i, staging.dark_);
        if (std::strchr(defStr, '@') != nullptr) staging.applyValue(i, defStr, &local);
    }
    staging.grayscale_ = (staging.texts_[Tk::kTextAntialias] == L"grayscale");
    *this = std::move(staging);
    if (change) *change = local;
    return true;
}

Color Theme::color(TokenId id) const {
    return id < colors_.size() ? colors_[id] : Color{};
}
float Theme::number(TokenId id) const {
    return id < numbers_.size() ? numbers_[id] : 0.f;
}
const FontSpec& Theme::font(TokenId id) const {
    static const FontSpec kEmpty{};
    return id < fonts_.size() ? fonts_[id] : kEmpty;
}
const std::wstring& Theme::text(TokenId id) const {
    static const std::wstring kEmpty;
    return id < texts_.size() ? texts_[id] : kEmpty;
}

}  // namespace el