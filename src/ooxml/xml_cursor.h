// 共享零拷贝轻量 XML 拉模式游标：支持注释/CDATA/命名空间剥离/实体与 OOXML _xHHHH_ 代理对解码。
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace el::ooxml {

enum class XmlEventKind : uint8_t {
    Eof = 0,
    StartTag,
    EmptyTag,
    EndTag,
    Text,
};

struct XmlToken {
    XmlEventKind kind = XmlEventKind::Eof;
    std::string_view name;       // 已剥离命名空间前缀的本地标签名
    std::string_view rawAttrs;   // 标签内部属性原文（不含标签名与末尾 '/'）
    std::string_view text;       // Text 节点原始切片
    bool isCdata = false;        // CDATA 内容不做实体转义解码
};

std::string_view stripXmlNamespace(std::string_view qname) noexcept;
std::string decodeXmlText(std::string_view raw, bool decodeOoxmlEscape = true);
bool readXmlAttrRaw(std::string_view rawAttrs, std::string_view localName, std::string_view* outRaw) noexcept;
bool readXmlAttr(std::string_view rawAttrs, std::string_view localName, std::string* outValue);
std::string getXmlAttr(std::string_view rawAttrs, std::string_view localName);
// 读取带命名空间前缀的关系 ID 属性（如 r:id / r:embed / o:relid），避免与无前缀数值 id 冲突
std::string getXmlRelIdAttr(std::string_view rawAttrs, std::string_view localName = "id");

// 便捷解析属性整型/浮点/布尔值（单次扫描，零分配）
std::optional<int64_t> tryGetXmlAttrInt(std::string_view rawAttrs, std::string_view localName) noexcept;
int64_t getXmlAttrInt(std::string_view rawAttrs, std::string_view localName, int64_t fallback = 0) noexcept;
double getXmlAttrDouble(std::string_view rawAttrs, std::string_view localName, double fallback = 0.0) noexcept;
bool getXmlAttrBool(std::string_view rawAttrs, std::string_view localName, bool defaultWhenMissing = false,
                    bool defaultWhenEmpty = true) noexcept;

class XmlCursor {
public:
    explicit XmlCursor(std::string_view xml) noexcept : xml_(xml) {}

    bool next(XmlToken* out);
    std::string readElementText(std::string_view localTagName, bool decodeOoxmlEscape = true);
    void skipElement(std::string_view localTagName);

private:
    std::string_view xml_;
    size_t pos_ = 0;
};

}  // namespace el::ooxml
