// Gantt Diagram (gantt) 解析器：支持 title、dateFormat、section、日期/时长/after 依赖与状态标签。
#include "mermaid_ir.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace el::mermaid::detail {
namespace {

// 将公历 YYYY-MM-DD 转为连续儒略日数（纯整数算法，零平台/时区依赖）
double civilToDays(int y, int m, int d) {
    y -= (m <= 2) ? 1 : 0;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153u * static_cast<unsigned>(m > 2 ? m - 3 : m + 9) + 2u) / 5u + static_cast<unsigned>(d) - 1u;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return static_cast<double>(era * 146097 + static_cast<int>(doe) - 719468);
}

bool parseDateToken(std::wstring_view s, double* outDay) {
    std::wstring t = trimWs(s);
    if (t.size() < 8) return false;
    wchar_t sep = 0;
    if (t.find(L'-') != std::wstring::npos) sep = L'-';
    else if (t.find(L'/') != std::wstring::npos) sep = L'/';
    if (sep == 0) return false;

    size_t p1 = t.find(sep);
    size_t p2 = t.find(sep, p1 + 1);
    if (p1 == std::wstring::npos || p2 == std::wstring::npos) return false;
    try {
        int y = std::stoi(t.substr(0, p1));
        int m = std::stoi(t.substr(p1 + 1, p2 - p1 - 1));
        int d = std::stoi(t.substr(p2 + 1));
        if (y < 1900 || y > 2200 || m < 1 || m > 12 || d < 1 || d > 31) return false;
        *outDay = civilToDays(y, m, d);
        return true;
    } catch (...) {
        return false;
    }
}

bool parseDurationToken(std::wstring_view s, double* outDays) {
    std::wstring t = toLowerAscii(trimWs(s));
    if (t.size() < 2) return false;
    wchar_t unit = t.back();
    if (unit != L'd' && unit != L'w' && unit != L'h' && unit != L'm') return false;
    try {
        double val = std::stod(t.substr(0, t.size() - 1));
        if (!std::isfinite(val) || val < 0.0) return false;
        if (unit == L'd') *outDays = val;
        else if (unit == L'w') *outDays = val * 7.0;
        else if (unit == L'h') *outDays = val / 24.0;
        else if (unit == L'm') *outDays = val / (24.0 * 60.0);
        return true;
    } catch (...) {
        return false;
    }
}

}  // namespace

ParseResult parseGanttDiagram(const PreprocessedCode& pre, const CompileOptions& opt, GanttIR& out) {
    size_t pos = 0;
    bool headerDone = false;
    int curSectionIdx = -1;
    std::wstring curSectionName;

    while (pos <= pre.cleaned.size()) {
        size_t nl = pre.cleaned.find(L'\n', pos);
        std::wstring rawLine = (nl == std::wstring::npos) ? pre.cleaned.substr(pos) : pre.cleaned.substr(pos, nl - pos);
        std::wstring t = trimWs(rawLine);

        if (!t.empty()) {
            if (!headerDone) {
                headerDone = true;
            } else if (startsWithNoCase(t, L"title ")) {
                out.title = trimWs(t.substr(6));
            } else if (startsWithNoCase(t, L"dateformat ")) {
                out.dateFormat = trimWs(t.substr(11));
            } else if (startsWithNoCase(t, L"axisformat ") || startsWithNoCase(t, L"excludes ") ||
                       startsWithNoCase(t, L"todaymarker ") || startsWithNoCase(t, L"tickinterval ")) {
                // 静默忽略可选格式声明
            } else if (startsWithNoCase(t, L"section ")) {
                curSectionName = trimWs(t.substr(8));
                curSectionIdx = static_cast<int>(out.sections.size());
                out.sections.push_back(GanttSection{ .name = curSectionName,
                                                     .firstRow = static_cast<int>(out.tasks.size()),
                                                     .rowCount = 0 });
            } else {
                size_t col = t.find(L':');
                if (col != std::wstring::npos && out.tasks.size() < opt.maxNodes) {
                    if (curSectionIdx < 0) {
                        curSectionIdx = 0;
                        out.sections.push_back(GanttSection{ .name = L"", .firstRow = 0, .rowCount = 0 });
                    }
                    GanttTask task;
                    task.name = trimWs(t.substr(0, col));
                    task.section = curSectionName;
                    task.sectionIdx = curSectionIdx;

                    // 拆分逗号后的属性字段
                    std::wstring meta = t.substr(col + 1);
                    std::vector<std::wstring> tokens;
                    size_t p = 0;
                    while (p <= meta.size()) {
                        size_t cm = meta.find(L',', p);
                        std::wstring tk = trimWs(cm == std::wstring::npos ? meta.substr(p) : meta.substr(p, cm - p));
                        if (!tk.empty()) tokens.push_back(std::move(tk));
                        if (cm == std::wstring::npos) break;
                        p = cm + 1;
                    }

                    bool firstDateSeen = false;
                    for (const auto& tk : tokens) {
                        std::wstring low = toLowerAscii(tk);
                        if (low == L"done")           { task.status = GanttTaskStatus::Done; continue; }
                        if (low == L"active")         { task.status = GanttTaskStatus::Active; continue; }
                        if (low == L"crit")           { task.isCrit = true; if (task.status == GanttTaskStatus::Normal) task.status = GanttTaskStatus::Crit; continue; }
                        if (low == L"milestone")      { task.status = GanttTaskStatus::Milestone; task.durationDays = 0.0; continue; }
                        if (startsWithNoCase(tk, L"after ")) {
                            task.afterId = trimWs(tk.substr(6));
                            continue;
                        }
                        double dval = 0.0;
                        if (parseDateToken(tk, &dval)) {
                            if (!firstDateSeen) {
                                task.hasStart = true;
                                task.startDay = dval;
                                firstDateSeen = true;
                            } else {
                                task.hasEndDate = true;
                                task.endDay = dval;
                            }
                            continue;
                        }
                        double dur = 0.0;
                        if (parseDurationToken(tk, &dur)) {
                            task.durationDays = dur;
                            continue;
                        }
                        if (task.id.empty()) {
                            task.id = tk;
                        }
                    }

                    out.tasks.push_back(std::move(task));
                    out.sections[static_cast<size_t>(curSectionIdx)].rowCount++;
                }
            }
        }

        if (nl == std::wstring::npos) break;
        pos = nl + 1;
    }

    if (out.tasks.empty()) {
        return { false, 1, 1, L"甘特图未定义任何任务" };
    }

    // 解析 after 依赖与顺序衔接
    std::unordered_map<std::wstring, size_t> idMap;
    for (size_t i = 0; i < out.tasks.size(); ++i) {
        if (!out.tasks[i].id.empty()) idMap[out.tasks[i].id] = i;
    }

    double baseDay = 0.0;
    bool foundAnyStart = false;
    for (const auto& tk : out.tasks) {
        if (tk.hasStart) {
            baseDay = tk.startDay;
            foundAnyStart = true;
            break;
        }
    }
    if (!foundAnyStart) baseDay = civilToDays(2026, 1, 1);

    double cursorDay = baseDay;
    for (auto& tk : out.tasks) {
        if (!tk.hasStart) {
            if (!tk.afterId.empty()) {
                auto it = idMap.find(tk.afterId);
                if (it != idMap.end()) {
                    const auto& dep = out.tasks[it->second];
                    tk.startDay = dep.startDay + dep.durationDays;
                } else {
                    tk.startDay = cursorDay;
                }
            } else {
                tk.startDay = cursorDay;
            }
            tk.hasStart = true;
        }
        if (tk.hasEndDate && tk.endDay > tk.startDay) {
            tk.durationDays = tk.endDay - tk.startDay;
        }
        if (tk.status != GanttTaskStatus::Milestone && tk.durationDays <= 0.0) {
            tk.durationDays = 1.0;
        }
        cursorDay = tk.startDay + tk.durationDays;
    }

    return {};
}

}  // namespace el::mermaid::detail
