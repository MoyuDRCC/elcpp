// 主题：绘制期解析的命名常量表（07）。token 名与默认值来自生成文件 tokens.h。
#pragma once

#include "el/base.h"
#include "el/gfx/text_shaper.h"
#include "el/core/tokens.h"

#include <deque>
#include <memory>
#include <string>
#include <vector>

namespace el {

class Theme {
public:
    // 分级失效结果：颜色只重绘，几何类要重排，字体类要清文本缓存（07 §8）
    struct Change {
        bool paint = false;
        bool layout = false;
        bool text = false;
        bool any() const { return paint || layout || text; }
    };

    static Theme& current();

    // 载入亮/暗基础值（tokens.h 内嵌默认），失败返回 false 并保留旧值
    void loadDefaults(bool dark);
    // 切换亮/暗模式并保留已加载的用户覆盖项，返回分级失效信息（07 §8）
    Change switchMode(bool dark);
    // 应用一个 JSON 主题文件（只描述差异）；未知键即失败（07 §4）
    bool loadFile(const std::string& path, Change* change, std::string* error);
    // 直接设置单值（测试与 DevTools 用）
    bool setOverride(const char* key, const char* value, Change* change, std::string* error);
    // 清空已累积的覆写表（切换不同主题预设时避免上一主题残留键污染）
    void clearOverrides() { overrides_.clear(); }

    // ---- 动态扩展 Token（业务语义色/尺寸/文案，自动参与亮暗瞬切、JSON 主题覆盖与 @引用级联） ----
    // 重复注册同名且同类型返回已有 TokenId 并更新亮暗默认值；与内建 145 个 Token 冲突或类型不匹配返回 kInvalidToken。
    TokenId registerColorToken(const char* name, const char* lightDefault, const char* darkDefault);
    TokenId registerNumberToken(const char* name, const char* lightDefault, const char* darkDefault);
    TokenId registerTextToken(const char* name, const char* lightDefault, const char* darkDefault);
    uint16_t tokenCount() const;

    Color color(TokenId id) const;
    float number(TokenId id) const;
    const FontSpec& font(TokenId id) const;
    const std::wstring& text(TokenId id) const;

    TokenId find(const char* name) const;  // 未知返回 kInvalidToken
    bool dark() const { return dark_; }
    // 亮色 ClearType / 暗色默认灰度（03 §8）
    bool grayscaleText() const { return grayscale_; }
    const std::string& lastError() const { return lastError_; }
    const wchar_t* internFamily(const std::wstring& name);

private:
    struct CustomTokenDef {
        std::string name;
        TokenType type = TokenType::Color;
        std::string lightDefault;
        std::string darkDefault;
    };
    Theme();
    TokenId registerCustomToken(const char* name, TokenType type, const char* lightDefault, const char* darkDefault);
    const char* tokenNameOf(uint16_t index) const;
    TokenType tokenTypeOf(uint16_t index) const;
    const char* defaultValueOf(uint16_t index, bool dark) const;
    bool applyValue(uint16_t index, const std::string& value, Change* change);
    // 字体族名必须长期有效：解析期 intern 到 deque（引用在 push_back 后依然稳定）
    bool dark_ = false;
    bool grayscale_ = false;
    std::string lastError_;
    std::vector<Color> colors_;
    std::vector<float> numbers_;
    std::vector<FontSpec> fonts_;
    std::vector<std::wstring> texts_;
    std::vector<CustomTokenDef> customDefs_;
    // 共享池：主题拷贝/移动（setOverride 的 staging 模式）后 FontSpec.family 依然有效
    std::shared_ptr<std::deque<std::wstring>> familyPool_ = std::make_shared<std::deque<std::wstring>>();
    std::vector<std::pair<uint16_t, std::string>> overrides_;  // 保留最近成功覆盖，用于 @ref 级联重算
};

namespace Tok {
inline Color color(TokenId id) { return Theme::current().color(id); }
inline float number(TokenId id) { return Theme::current().number(id); }
inline const FontSpec& font(TokenId id) { return Theme::current().font(id); }
inline const std::wstring& text(TokenId id) { return Theme::current().text(id); }
}  // namespace Tok

}  // namespace el
