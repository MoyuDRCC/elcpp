// Sequence 泳道时间轴布局与 Gantt 日期时间轴布局（纯数值，零平台依赖）。
#include "mermaid_ir.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace el::mermaid::detail {

void layoutSequenceDiagram(SequenceIR& seq, const CompileOptions& opt, size_t* outFormulas) {
    FontSpec baseFont = opt.uiFont;
    if (!baseFont.family) baseFont.family = L"Microsoft YaHei UI";
    baseFont.size = opt.baseFontSize > 0.f ? opt.baseFontSize : 13.f;
    FontSpec msgFont = baseFont;
    msgFont.size = std::max(11.f, baseFont.size * 0.92f);

    size_t formulas = 0;
    const size_t pCount = seq.participants.size();
    if (pCount == 0) return;

    // 1. 测量每个参与者框尺寸
    float maxBoxH = 38.f;
    for (auto& p : seq.participants) {
        p.label = buildRichLabel(p.labelText, baseFont, 160.f, opt.shaper);
        formulas += p.label.formulaCount;
        p.boxW = std::max(96.f, p.label.width + 28.f);
        p.boxH = p.isActor ? (46.f + p.label.height + 8.f) : std::max(38.f, p.label.height + 16.f);
        maxBoxH = std::max(maxBoxH, p.boxH);
    }

    // 2. 测量所有消息与 Note 标签，并据此计算相邻泳道最小间距（避免消息标签被挤压重叠）
    std::vector<float> minGap(pCount > 1 ? pCount - 1 : 0, 140.f);
    for (size_t i = 0; i + 1 < pCount; ++i) {
        minGap[i] = std::max(minGap[i], (seq.participants[i].boxW + seq.participants[i + 1].boxW) * 0.5f + 36.f);
    }

    float extraLeftMargin = 20.f;
    float extraRightMargin = 20.f;

    for (auto& ev : seq.events) {
        if (ev.kind == SeqEventKind::Message && ev.activateDelta != 2 && ev.activateDelta != -2) {
            std::wstring displayText = ev.text;
            if (ev.msgNumber > 0) {
                displayText = L"**" + std::to_wstring(ev.msgNumber) + L".** " + displayText;
            }
            ev.label = buildRichLabel(displayText, msgFont, 260.f, opt.shaper);
            formulas += ev.label.formulaCount;

            if (ev.fromIdx >= 0 && ev.toIdx >= 0 && ev.fromIdx != ev.toIdx) {
                const int lo = std::min(ev.fromIdx, ev.toIdx);
                const int hi = std::max(ev.fromIdx, ev.toIdx);
                const float needTotal = ev.label.width + 44.f;
                const int spans = hi - lo;
                if (spans > 0) {
                    const float perGap = needTotal / static_cast<float>(spans);
                    for (int g = lo; g < hi; ++g) {
                        minGap[g] = std::max(minGap[g], perGap);
                    }
                }
            } else if (ev.fromIdx == ev.toIdx && ev.fromIdx == static_cast<int>(pCount) - 1) {
                extraRightMargin = std::max(extraRightMargin, ev.label.width + 64.f);
            }
        } else if (ev.kind == SeqEventKind::Note) {
            ev.label = buildRichLabel(ev.text, msgFont, 200.f, opt.shaper);
            formulas += ev.label.formulaCount;
            const float nw = std::max(84.f, ev.label.width + 22.f);
            if (ev.notePos == SeqNotePos::LeftOf && ev.fromIdx == 0) {
                extraLeftMargin = std::max(extraLeftMargin, nw + 26.f);
            } else if (ev.notePos == SeqNotePos::RightOf && ev.fromIdx == static_cast<int>(pCount) - 1) {
                extraRightMargin = std::max(extraRightMargin, nw + 26.f);
            } else if (ev.notePos == SeqNotePos::LeftOf && ev.fromIdx > 0) {
                minGap[ev.fromIdx - 1] = std::max(minGap[ev.fromIdx - 1], nw + 32.f);
            } else if (ev.notePos == SeqNotePos::RightOf && ev.fromIdx + 1 < static_cast<int>(pCount)) {
                minGap[ev.fromIdx] = std::max(minGap[ev.fromIdx], nw + 32.f);
            }
        }
    }

    // 3. 确定各参与者生命线 X 坐标
    float curX = extraLeftMargin + seq.participants[0].boxW * 0.5f;
    seq.participants[0].x = curX;
    for (size_t i = 1; i < pCount; ++i) {
        curX += minGap[i - 1];
        seq.participants[i].x = curX;
    }
    const float totalW = seq.participants.back().x + seq.participants.back().boxW * 0.5f + extraRightMargin;

    // 4. 自上而下编排时间轴 Y 坐标、激活条与嵌套控制块
    constexpr float kTopMargin = 16.f;
    seq.headerBottomY = kTopMargin + maxBoxH;
    float curY = seq.headerBottomY + 24.f;

    struct OpenAct {
        int participantIdx;
        int depth;
        float yStart;
    };
    std::vector<OpenAct> openActs;
    auto activeDepthOf = [&](int pIdx) -> int {
        int d = 0;
        for (const auto& oa : openActs) {
            if (oa.participantIdx == pIdx) ++d;
        }
        return d;
    };

    struct OpenBlock {
        int blockIdx;
        int depth;
    };
    std::vector<OpenBlock> blockStack;

    seq.activations.clear();
    seq.blocks.clear();

    for (auto& ev : seq.events) {
        if (ev.kind == SeqEventKind::Message) {
            if (ev.activateDelta == 2) {
                openActs.push_back({ ev.fromIdx, activeDepthOf(ev.fromIdx), curY - 6.f });
                continue;
            }
            if (ev.activateDelta == -2) {
                for (int k = static_cast<int>(openActs.size()) - 1; k >= 0; --k) {
                    if (openActs[k].participantIdx == ev.fromIdx) {
                        seq.activations.push_back({ ev.fromIdx, openActs[k].depth, openActs[k].yStart, curY - 4.f });
                        openActs.erase(openActs.begin() + k);
                        break;
                    }
                }
                continue;
            }

            const float lh = std::max(18.f, ev.label.height);
            if (ev.fromIdx == ev.toIdx) {
                ev.y = curY + lh + 6.f;
                ev.rowH = lh + 40.f;
                curY += ev.rowH;
            } else {
                ev.y = curY + lh + 10.f;
                ev.rowH = lh + 28.f;
                curY += ev.rowH;
            }

            if (ev.activateDelta == 1 && ev.toIdx >= 0) {
                openActs.push_back({ ev.toIdx, activeDepthOf(ev.toIdx), ev.y });
            } else if (ev.activateDelta == -1 && ev.fromIdx >= 0) {
                for (int k = static_cast<int>(openActs.size()) - 1; k >= 0; --k) {
                    if (openActs[k].participantIdx == ev.fromIdx) {
                        seq.activations.push_back({ ev.fromIdx, openActs[k].depth, openActs[k].yStart, ev.y });
                        openActs.erase(openActs.begin() + k);
                        break;
                    }
                }
            }
        } else if (ev.kind == SeqEventKind::Note) {
            const float nw = std::max(88.f, ev.label.width + 22.f);
            const float nh = std::max(28.f, ev.label.height + 14.f);
            float nx = 0.f;
            float finalW = nw;
            if (ev.notePos == SeqNotePos::LeftOf) {
                nx = seq.participants[ev.fromIdx].x - 14.f - nw;
            } else if (ev.notePos == SeqNotePos::RightOf) {
                nx = seq.participants[ev.fromIdx].x + 14.f;
            } else {
                const float x1 = std::min(seq.participants[ev.fromIdx].x, seq.participants[ev.toIdx].x);
                const float x2 = std::max(seq.participants[ev.fromIdx].x, seq.participants[ev.toIdx].x);
                finalW = std::max(nw, (x2 - x1) + 72.f);
                nx = (x1 + x2) * 0.5f - finalW * 0.5f;
            }
            ev.box = Rect{ nx, curY, finalW, nh };
            ev.y = curY + nh * 0.5f;
            ev.rowH = nh + 14.f;
            curY += ev.rowH;
        } else if (ev.kind == SeqEventKind::BlockStart || ev.kind == SeqEventKind::RectStart) {
            const int depth = static_cast<int>(blockStack.size());
            const float pad = 12.f + static_cast<float>(depth) * 8.f;
            const float lx = std::max(8.f, seq.participants.front().x - seq.participants.front().boxW * 0.5f - 10.f + pad * 0.5f);
            const float rx = std::min(totalW - 8.f, seq.participants.back().x + seq.participants.back().boxW * 0.5f + 10.f - pad * 0.5f);
            SeqBlockBox bb;
            bb.keyword = ev.keyword;
            bb.title = ev.text;
            bb.isRectHighlight = (ev.kind == SeqEventKind::RectStart);
            bb.fillColor = ev.rectColor;
            bb.rect = Rect{ lx, curY, std::max(80.f, rx - lx), 0.f };
            const int bi = static_cast<int>(seq.blocks.size());
            seq.blocks.push_back(std::move(bb));
            blockStack.push_back({ bi, depth });
            curY += bb.isRectHighlight ? 12.f : 30.f;
        } else if (ev.kind == SeqEventKind::BlockSection) {
            if (!blockStack.empty()) {
                auto& bb = seq.blocks[static_cast<size_t>(blockStack.back().blockIdx)];
                bb.dividers.emplace_back(curY, ev.text.empty() ? ev.keyword : (ev.keyword + L" " + ev.text));
                curY += 24.f;
            }
        } else if (ev.kind == SeqEventKind::BlockEnd || ev.kind == SeqEventKind::RectEnd) {
            if (!blockStack.empty()) {
                auto& bb = seq.blocks[static_cast<size_t>(blockStack.back().blockIdx)];
                curY += 10.f;
                bb.rect.h = std::max(28.f, curY - bb.rect.y);
                blockStack.pop_back();
                curY += 10.f;
            }
        }
    }

    // 收尾未显式关闭的块与激活条
    for (const auto& oa : openActs) {
        seq.activations.push_back({ oa.participantIdx, oa.depth, oa.yStart, curY });
    }
    while (!blockStack.empty()) {
        auto& bb = seq.blocks[static_cast<size_t>(blockStack.back().blockIdx)];
        bb.rect.h = std::max(28.f, curY - bb.rect.y);
        blockStack.pop_back();
    }

    seq.lifelineBottomY = curY + 14.f;
    seq.width = totalW;
    seq.height = seq.lifelineBottomY + maxBoxH + 18.f;
    if (outFormulas) *outFormulas = formulas;
}

void layoutGanttDiagram(GanttIR& gantt, const CompileOptions& opt) {
    if (gantt.tasks.empty()) return;

    FontSpec baseFont = opt.uiFont;
    if (!baseFont.family) baseFont.family = L"Microsoft YaHei UI";
    baseFont.size = opt.baseFontSize > 0.f ? opt.baseFontSize : 13.f;

    double minD = 1e18, maxD = -1e18;
    float maxSectionW = 90.f;
    for (const auto& s : gantt.sections) {
        RichLabel rl = buildRichLabel(s.name, baseFont, 180.f, opt.shaper);
        maxSectionW = std::max(maxSectionW, rl.width + 24.f);
    }
    for (const auto& tk : gantt.tasks) {
        minD = std::min(minD, tk.startDay);
        maxD = std::max(maxD, tk.startDay + std::max(tk.durationDays, 0.5));
    }
    if (maxD <= minD) maxD = minD + 7.0;

    gantt.minDay = minD;
    gantt.maxDay = maxD;
    gantt.labelColW = std::clamp(maxSectionW, 96.f, 180.f);
    gantt.headerH = gantt.title.empty() ? 42.f : 68.f;
    gantt.rowH = 30.f;
    gantt.chartLeft = gantt.labelColW + 16.f;

    const double spanDays = maxD - minD;
    const float pxPerDay = std::clamp(520.f / static_cast<float>(spanDays), 14.f, 44.f);
    gantt.chartWidth = std::max(460.f, static_cast<float>(spanDays) * pxPerDay);

    float curY = gantt.headerH + 8.f;
    for (size_t i = 0; i < gantt.tasks.size(); ++i) {
        auto& tk = gantt.tasks[i];
        tk.rowY = curY;
        const float x0 = gantt.chartLeft + static_cast<float>((tk.startDay - minD) / spanDays) * gantt.chartWidth;
        const float w = (tk.status == GanttTaskStatus::Milestone)
                            ? 16.f
                            : std::max(18.f, static_cast<float>(tk.durationDays / spanDays) * gantt.chartWidth);
        tk.barRect = Rect{ x0, curY + 4.f, w, gantt.rowH - 8.f };
        curY += gantt.rowH;
    }

    gantt.width = gantt.chartLeft + gantt.chartWidth + 32.f;
    gantt.height = curY + 24.f;
}

}  // namespace el::mermaid::detail
