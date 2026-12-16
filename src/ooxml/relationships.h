// OOXML 部件关系表 (.rels) 解析与归档内路径规范化（供 Excel / Word / PowerPoint 共用）。
#pragma once

#include "ooxml_text_util.h"

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace el::ooxml {

struct Relationship {
    std::string id;        // rId1, rId2...
    std::string type;      // 关系类型 URI（常用于区分 worksheet/styles/theme/notesSlide/image 等）
    std::string target;    // 规范化后的归档内小写路径，或 external == true 时的原始 URL
    bool external = false; // TargetMode="External"
};

// 保序关系表：遍历遵循 XML 原始声明顺序（消除哈希桶不确定性），按 rId 查找零分配 O(1)
struct RelMap {
    std::vector<Relationship> items;
    std::unordered_map<std::string, size_t, TransparentStringHash, TransparentStringEq> byId;

    bool empty() const noexcept { return items.empty(); }
    size_t size() const noexcept { return items.size(); }

    const Relationship* findRel(std::string_view id) const noexcept {
        const auto it = byId.find(id);
        return (it != byId.end() && it->second < items.size()) ? &items[it->second] : nullptr;
    }

    void add(Relationship rel) {
        if (rel.id.empty()) return;
        const size_t idx = items.size();
        const auto [it, inserted] = byId.emplace(rel.id, idx);
        if (inserted) {
            items.push_back(std::move(rel));
        } else {
            items[it->second] = std::move(rel);
        }
    }
};

// 规范化归档内路径：反斜杠转正斜杠、展开 ".." 与 "."、去除前导 '/' 并统一小写
std::string normalizePartPath(std::string_view baseDir, std::string_view relTarget);

// 根据部件路径推算其对应的 .rels 路径（如 "word/document.xml" -> "word/_rels/document.xml.rels"）
std::string relsPathForPart(std::string_view partPath);

// 提取部件路径所在目录（含末尾 '/'，根目录返回空串）
std::string dirOfPart(std::string_view partPath);

// 解析 .rels XML 内容为 rId -> Relationship 映射表
RelMap parseRelationships(std::string_view relsXml, std::string_view baseDir);

// 按关系类型后缀查找首个匹配目标（如 "/styles" 或 "/theme"）
std::string findFirstRelTargetByTypeSuffix(const RelMap& rels, std::string_view typeSuffix);

}  // namespace el::ooxml
