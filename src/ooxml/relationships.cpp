// OOXML 部件关系表 (.rels) 解析与相对路径规范化实现。
#include "relationships.h"

#include "xml_cursor.h"

#include <vector>

namespace el::ooxml {
namespace {

int hexDigit(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// 归档内相对路径的 %XX 百分号解码（如 "media/image%201.png" -> "media/image 1.png"）
std::string percentDecodePartTarget(std::string_view s) {
    if (s.find('%') == std::string_view::npos) return std::string(s);
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            const int hi = hexDigit(s[i + 1]);
            const int lo = hexDigit(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

}  // namespace

std::string dirOfPart(std::string_view partPath) {
    const size_t slash = partPath.rfind('/');
    return (slash == std::string_view::npos) ? std::string() : std::string(partPath.substr(0, slash + 1));
}

std::string relsPathForPart(std::string_view partPath) {
    if (partPath.empty()) return "_rels/.rels";
    const size_t slash = partPath.rfind('/');
    if (slash == std::string_view::npos) {
        return "_rels/" + toLowerAscii(partPath) + ".rels";
    }
    const std::string dir = toLowerAscii(partPath.substr(0, slash + 1));
    const std::string file = toLowerAscii(partPath.substr(slash + 1));
    return dir + "_rels/" + file + ".rels";
}

std::string normalizePartPath(std::string_view baseDir, std::string_view relTarget) {
    std::string raw;
    raw.reserve(baseDir.size() + relTarget.size() + 1);
    if (!relTarget.empty() && (relTarget.front() == '/' || relTarget.front() == '\\')) {
        raw.assign(relTarget.substr(1));
    } else {
        raw.assign(baseDir);
        if (!raw.empty() && raw.back() != '/' && raw.back() != '\\') raw.push_back('/');
        raw.append(relTarget);
    }
    for (char& ch : raw) {
        if (ch == '\\') ch = '/';
    }

    std::vector<std::string_view> segs;
    size_t pos = 0;
    while (pos <= raw.size()) {
        const size_t next = raw.find('/', pos);
        const size_t end = (next == std::string::npos) ? raw.size() : next;
        const std::string_view seg = std::string_view(raw).substr(pos, end - pos);
        if (seg == "..") {
            if (!segs.empty()) segs.pop_back();
        } else if (!seg.empty() && seg != ".") {
            segs.push_back(seg);
        }
        if (next == std::string::npos) break;
        pos = next + 1;
    }

    std::string out;
    for (size_t i = 0; i < segs.size(); ++i) {
        if (i > 0) out.push_back('/');
        for (char ch : segs[i]) {
            if (ch >= 'A' && ch <= 'Z') out.push_back(static_cast<char>(ch - 'A' + 'a'));
            else out.push_back(ch);
        }
    }
    return out;
}

RelMap parseRelationships(std::string_view relsXml, std::string_view baseDir) {
    RelMap out;
    XmlCursor cur(relsXml);
    XmlToken tok;
    while (cur.next(&tok)) {
        if ((tok.kind == XmlEventKind::StartTag || tok.kind == XmlEventKind::EmptyTag) &&
            tok.name == "Relationship") {
            Relationship r;
            r.id = getXmlAttr(tok.rawAttrs, "Id");
            r.type = getXmlAttr(tok.rawAttrs, "Type");
            const std::string rawTarget = getXmlAttr(tok.rawAttrs, "Target");
            const std::string mode = getXmlAttr(tok.rawAttrs, "TargetMode");
            r.external = (mode == "External" || mode == "external");
            r.target = r.external ? rawTarget : normalizePartPath(baseDir, percentDecodePartTarget(rawTarget));
            if (!r.id.empty()) {
                out.add(std::move(r));
            }
        }
    }
    return out;
}

std::string findFirstRelTargetByTypeSuffix(const RelMap& rels, std::string_view typeSuffix) {
    for (const auto& rel : rels.items) {
        if (rel.external) continue;
        if (rel.type.size() >= typeSuffix.size() &&
            std::string_view(rel.type).substr(rel.type.size() - typeSuffix.size()) == typeSuffix) {
            return rel.target;
        }
    }
    return {};
}

}  // namespace el::ooxml
