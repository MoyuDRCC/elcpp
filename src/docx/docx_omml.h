// Office Math Markup Language (OMML <m:oMath>) 转写标准 LaTeX 引擎接口。
#pragma once

#include "xml_cursor.h"

#include <string>
#include <string_view>

namespace el::docx {

// 解析处于 <m:oMath> StartTag 之后的 XmlCursor 直至匹配 endTag，线性转写为标准 LaTeX 字符串
std::wstring parseOmmlToLatex(ooxml::XmlCursor& cur, std::string_view endTag = "oMath");

}  // namespace el::docx
