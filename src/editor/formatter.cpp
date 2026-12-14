// el_editor 文档格式化注册表与非空白字符光标映射实现。
#include "el/editor/formatter.h"
#include "editor_internal.h"

#include <algorithm>
#include <mutex>
#include <unordered_map>

namespace el::editor {

namespace {

std::string normalizeKey(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) out.push_back(detail::asciiLowerChar(c));
    return out;
}

std::mutex& fmtMutex() {
    static std::mutex m;
    return m;
}

std::unordered_map<std::string, DocumentFormatterFn>& fmtRegistry() {
    static std::unordered_map<std::string, DocumentFormatterFn> reg;
    return reg;
}

bool isWhitespaceByte(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

}  // namespace

void RegisterDocumentFormatter(std::string_view key, DocumentFormatterFn fn) {
    if (key.empty()) return;
    std::lock_guard<std::mutex> lk(fmtMutex());
    if (!fn) {
        fmtRegistry().erase(normalizeKey(key));
    } else {
        fmtRegistry()[normalizeKey(key)] = std::move(fn);
    }
}

bool HasDocumentFormatter(std::string_view key) {
    if (key.empty()) return false;
    std::lock_guard<std::mutex> lk(fmtMutex());
    return fmtRegistry().find(normalizeKey(key)) != fmtRegistry().end();
}

DocumentFormatResult FormatDocumentText(const DocumentFormatRequest& req) {
    DocumentFormatterFn fn;
    {
        std::lock_guard<std::mutex> lk(fmtMutex());
        auto& reg = fmtRegistry();
        if (!req.profile.empty()) {
            auto it = reg.find(normalizeKey(req.profile));
            if (it != reg.end()) fn = it->second;
        }
        if (!fn && !req.language.empty()) {
            auto it = reg.find(normalizeKey(req.language));
            if (it != reg.end()) fn = it->second;
        }
    }
    if (!fn) {
        return { false, {}, "No formatter registered for language/profile" };
    }
    return fn(req);
}

size_t mapCursorByNonWhitespace(std::string_view beforeUtf8, size_t beforeByteOffset, std::string_view afterUtf8) {
    const size_t limit = std::min(beforeByteOffset, beforeUtf8.size());
    size_t nonWsCount = 0;
    for (size_t i = 0; i < limit;) {
        const unsigned char b = static_cast<unsigned char>(beforeUtf8[i]);
        const size_t len = detail::utf8CharLen(b);
        const size_t step = std::min(len, limit - i);
        if (step == 1 && isWhitespaceByte(b)) {
            i += 1;
            continue;
        }
        ++nonWsCount;
        i += std::max<size_t>(1, len);
    }

    if (nonWsCount == 0) {
        // 光标原本位于首非空字符前，落点到格式化文本的第一个非空白处
        size_t pos = 0;
        while (pos < afterUtf8.size() && isWhitespaceByte(static_cast<unsigned char>(afterUtf8[pos]))) ++pos;
        return pos;
    }

    size_t seen = 0;
    size_t i = 0;
    while (i < afterUtf8.size()) {
        const unsigned char b = static_cast<unsigned char>(afterUtf8[i]);
        const size_t len = detail::utf8CharLen(b);
        if (len == 1 && isWhitespaceByte(b)) {
            i += 1;
            continue;
        }
        ++seen;
        i += std::min<size_t>(std::max<size_t>(1, len), afterUtf8.size() - i);
        if (seen >= nonWsCount) {
            // 仅当原光标紧贴在非空白字符前时跳过格式器插入的对齐空格；若原本在空白/行尾/EOF，保持停留以防跨行跃迁
            if (limit < beforeUtf8.size() && !isWhitespaceByte(static_cast<unsigned char>(beforeUtf8[limit]))) {
                while (i < afterUtf8.size() && isWhitespaceByte(static_cast<unsigned char>(afterUtf8[i]))) ++i;
            }
            return i;
        }
    }
    return afterUtf8.size();
}

}  // namespace el::editor
