// 零拷贝轻量 XML 拉模式游标：支持注释/CDATA/命名空间剥离/实体与 OOXML _xHHHH_ 解码。
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace el::spreadsheet::detail {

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

// 剥离 XML 命名空间前缀（如 "r:id" -> "id"）
std::string_view stripXmlNamespace(std::string_view qname) noexcept;

// 解码 XML 标准实体（&amp;/&lt;/&gt;/&quot;/&apos;/&#DDD;/&#xHHH;）及 OOXML _xHHHH_ 转义
std::string decodeXmlText(std::string_view raw, bool decodeOoxmlEscape = true);

// 零分配读取属性原始切片（不解码实体，适用于数字/A1/类型等高频热路径属性）
bool readXmlAttrRaw(std::string_view rawAttrs, std::string_view localName, std::string_view* outRaw) noexcept;

// 从属性原文中按本地名提取属性值（已解码 XML 实体）
bool readXmlAttr(std::string_view rawAttrs, std::string_view localName, std::string* outValue);

// 便捷返回属性字符串（缺失返回空串）
std::string getXmlAttr(std::string_view rawAttrs, std::string_view localName);

class XmlCursor {
public:
    explicit XmlCursor(std::string_view xml) noexcept : xml_(xml) {}

    bool next(XmlToken* out);

    // 读取当前 StartTag 内部的拼接文本直至匹配 EndTag（适用于 <t>/<v>/<f> 等简单叶子节点）
    std::string readElementText(std::string_view localTagName, bool decodeOoxmlEscape = true);

    // 跳过当前 StartTag 的整棵子树直至匹配 EndTag
    void skipElement(std::string_view localTagName);

private:
    std::string_view xml_;
    size_t pos_ = 0;
};

}  // namespace el::spreadsheet::detail
