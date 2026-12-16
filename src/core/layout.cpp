// 布局：Row / Column / Stack / Grid / Scroll 与分配、钳制、折行规则（02 + 11）。
#include "layout.h"

#include "el/core/log.h"

#include <algorithm>
#include <cmath>

namespace el::detail {
namespace {

// 钳制优先级：min > max 时以 min 为准并 warn（11 §2.1）；防御 NaN
float clampSize(float v, float lo, float hi) {
    if (!std::isfinite(lo)) lo = 0.f;
    if (!std::isfinite(v)) v = lo;
    if (isFinite(hi) && hi < lo) {
        logMessage(LogLevel::Warn, "core ", "invalid constraints min>max (%f>%f)", lo, hi);
        return lo;
    }
    if (v < lo) return lo;
    if (isFinite(hi) && v > hi) return hi;
    return v;
}

void applyMinMax(const Modifier& mod, float& w, float& h) {
    const bool hasMinW = (mod.set & kModMinWidth) != 0;
    const bool hasMaxW = (mod.set & kModMaxWidth) != 0;
    if (hasMinW && hasMaxW && mod.minWidth > mod.maxWidth) {
        logMessage(LogLevel::Warn, "core ", "invalid modifier minW>maxW (%f>%f)", mod.minWidth, mod.maxWidth);
        w = std::max(w, mod.minWidth);
    } else {
        if (hasMaxW) w = std::min(w, mod.maxWidth);
        if (hasMinW) w = std::max(w, mod.minWidth);
    }
    const bool hasMinH = (mod.set & kModMinHeight) != 0;
    const bool hasMaxH = (mod.set & kModMaxHeight) != 0;
    if (hasMinH && hasMaxH && mod.minHeight > mod.maxHeight) {
        logMessage(LogLevel::Warn, "core ", "invalid modifier minH>maxH (%f>%f)", mod.minHeight, mod.maxHeight);
        h = std::max(h, mod.minHeight);
    } else {
        if (hasMaxH) h = std::min(h, mod.maxHeight);
        if (hasMinH) h = std::max(h, mod.minHeight);
    }
}

// 统一将节点自身 fixed/min/max 合并进子约束（border-box 语义）
Constraints normalizeConstraintsFromMod(const Modifier& mod, const Constraints& parent) {
    Constraints out = parent;
    if (mod.set & kModWidth) {
        const float w = std::max(0.f, mod.width);
        out.maxW = isFinite(out.maxW) ? std::min(out.maxW, w) : w;
    }
    if (mod.set & kModHeight) {
        const float h = std::max(0.f, mod.height);
        out.maxH = isFinite(out.maxH) ? std::min(out.maxH, h) : h;
    }
    if (mod.set & kModMaxWidth) {
        const float w = std::max(0.f, mod.maxWidth);
        out.maxW = isFinite(out.maxW) ? std::min(out.maxW, w) : w;
    }
    if (mod.set & kModMaxHeight) {
        const float h = std::max(0.f, mod.maxHeight);
        out.maxH = isFinite(out.maxH) ? std::min(out.maxH, h) : h;
    }
    if (mod.set & kModMinWidth) out.minW = std::max(out.minW, mod.minWidth);
    if (mod.set & kModMinHeight) out.minH = std::max(out.minH, mod.minHeight);
    return out;
}

Constraints normalizeConstraints(const Node& n, const Constraints& parent) {
    return normalizeConstraintsFromMod(n.mod, parent);
}

float subPad(float bound, float pad) {
    return isFinite(bound) ? std::max(0.f, bound - pad) : kInfinity;
}

bool hasMainSize(const Node& child, bool row) {
    return (child.mod.set & (row ? kModWidth : kModHeight)) != 0;
}
float mainOf(Size s, bool row) { return row ? s.w : s.h; }
float crossOf(Size s, bool row) { return row ? s.h : s.w; }
Size makeSize(float main, float cross, bool row) { return row ? Size{ main, cross } : Size{ cross, main }; }

thread_local uint64_t gCurrentLayoutEpoch = 0;
thread_local FrameWorkStats* gCurrentLayoutStats = nullptr;
thread_local std::vector<LayoutScrollObserve>* gPendingScrollObserves = nullptr;

// 登记本轮布局中因钳制产生偏移变化的滚动观察回调（同节点多趟测量仅保留最终一次偏移）
void recordLayoutScrollObserve(const Node* node, const std::function<void(float)>& cb, float offset) {
    if (!cb || !gPendingScrollObserves) return;
    for (auto& item : *gPendingScrollObserves) {
        if (item.node == node) {
            item.callback = cb;
            item.offset = offset;
            return;
        }
    }
    gPendingScrollObserves->push_back(LayoutScrollObserve{ node, cb, offset });
}

bool sameFloatBound(float a, float b) {
    if (!isFinite(a) && !isFinite(b)) return true;
    if (!isFinite(a) || !isFinite(b)) return false;
    return std::fabs(a - b) <= 1e-3f;
}

bool sameConstraints(const Constraints& a, const Constraints& b) {
    return sameFloatBound(a.minW, b.minW) && sameFloatBound(a.minH, b.minH) &&
           sameFloatBound(a.maxW, b.maxW) && sameFloatBound(a.maxH, b.maxH);
}

// 叶子节点：border-box 语义（显式 width/height 含内边距；自然首选尺寸再加上内边距）
Size measureLeaf(Node& n, const Constraints& parent) {
    return measureLeafPure(n.mod, n.measureFn, n.visual.get(), parent);
}

// 主轴分配（11 §2.2）：固定项永不收缩，gap 不压缩，无界主轴下 grow 无效
void distributeMain(std::vector<float>& mains, const std::vector<float>& grows,
                    const std::vector<float>& mins, const std::vector<bool>& fixed,
                    float available, float gap, size_t count) {
    if (count == 0) return;
    float fixedAndNatural = gap * (float)(count - 1);
    float totalGrow = 0.f;
    for (size_t i = 0; i < count; ++i) {
        if (!fixed[i] && grows[i] > 0.f) {
            totalGrow += grows[i];
        } else {
            fixedAndNatural += mains[i];
        }
    }

    const float remain = available - fixedAndNatural;
    if (totalGrow > 0.f) {
        if (remain > 0.f) {
            // 按 grow 权重分配全部可用空间，余数给最后一个可增长项（11 §2.2）
            float given = 0.f;
            size_t last = SIZE_MAX;
            for (size_t i = 0; i < count; ++i) {
                if (fixed[i] || grows[i] <= 0.f) continue;
                const float share = std::max(mins[i], remain * grows[i] / totalGrow);
                mains[i] = share;
                given += share;
                last = i;
            }
            if (last != SIZE_MAX) mains[last] = std::max(mins[last], mains[last] + (remain - given));
            return;
        }
        // 可用 <= 0：grow 项先落回 minSize（11 §2.2）
        for (size_t i = 0; i < count; ++i) {
            if (!fixed[i] && grows[i] > 0.f) mains[i] = mins[i];
        }
        return;
    }

    // 无 grow 项但超宽：仅收缩非固定项中存在 (mains - mins) 余量者
    if (remain < 0.f) {
        float totalSlack = 0.f;
        for (size_t i = 0; i < count; ++i) {
            if (fixed[i]) continue;
            totalSlack += std::max(0.f, mains[i] - mins[i]);
        }
        if (totalSlack <= 0.f) return;
        const float need = -remain;
        for (size_t i = 0; i < count; ++i) {
            if (fixed[i]) continue;
            const float slack = std::max(0.f, mains[i] - mins[i]);
            if (slack <= 0.f) continue;
            const float cut = std::min(slack, need * slack / totalSlack);
            mains[i] -= cut;
        }
    }
}

Size measureRowColumn(Node& n, const Constraints& parent, bool row) {
    const Constraints c = normalizeConstraints(n, parent);
    const float padMain = row ? n.mod.pad.horizontal() : n.mod.pad.vertical();
    const float padCross = row ? n.mod.pad.vertical() : n.mod.pad.horizontal();
    const float maxMain = subPad(row ? c.maxW : c.maxH, padMain);
    const float maxCross = subPad(row ? c.maxH : c.maxW, padCross);
    const bool unbounded = !isFinite(maxMain);
    const float gap = n.mod.gap;

    // 交叉轴默认：Row 居中，Column 拉伸（11 §2.3）
    Align crossAlign = Align::Stretch;
    if (n.mod.set & kModAlign) crossAlign = n.mod.align;
    else crossAlign = row ? Align::Center : Align::Stretch;

    // fillMaxWidth/fillMaxHeight：主轴方向按增长权重 1 参与分配，交叉轴方向按拉伸处理（02 §3）
    auto fillsMain = [row](const Node& ch) { return (ch.mod.set & (row ? kModFillWidth : kModFillHeight)) != 0; };
    auto fillsCross = [row](const Node& ch) { return (ch.mod.set & (row ? kModFillHeight : kModFillWidth)) != 0; };
    // 有子项要求撑满交叉轴时，容器自身先撑满可用的交叉轴空间，否则"撑满"没有参照物
    bool anyFillCross = false;
    for (const auto& ch : n.children) anyFillCross = anyFillCross || fillsCross(*ch);

    const size_t count = n.children.size();
    std::vector<float> mains(count, 0.f), crosses(count, 0.f), grows(count, 0.f), mins(count, 0.f);
    std::vector<bool> fixed(count, false);

    // 两阶段测量：先量固定/自然尺寸的项，算出剩余空间，再按分配值量增长项（增长项只量一次）。
    // 增长项拿到的是"减掉兄弟之后"的主轴长度，它内部的滚动容器才有正确视口（否则 Scroll 按内容铺开）
    auto constraintsFor = [&](float mainLimit, bool stretchCross) {
        Constraints cc;
        cc.minW = 0.f;
        cc.minH = 0.f;
        if (row) {
            cc.maxW = mainLimit;
            cc.maxH = stretchCross ? maxCross : kInfinity;
        } else {
            cc.maxH = mainLimit;
            cc.maxW = stretchCross ? maxCross : kInfinity;
        }
        return cc;
    };

    float naturalMain = gap * (float)(count > 0 ? count - 1 : 0);
    float totalGrow = 0.f;
    for (size_t i = 0; i < count; ++i) {
        Node& ch = *n.children[i];
        fixed[i] = hasMainSize(ch, row);   // 显式主轴尺寸优先于"撑满"
        grows[i] = fixed[i] ? 0.f
                            : ((ch.mod.set & kModGrow) ? ch.mod.grow : (fillsMain(ch) ? 1.f : 0.f));
        mins[i] = row ? ((ch.mod.set & kModMinWidth) ? ch.mod.minWidth : 0.f)
                      : ((ch.mod.set & kModMinHeight) ? ch.mod.minHeight : 0.f);
        // 折行模式没有"整行剩余空间"可分配：增长项按自然尺寸参与排布（11 L16）
        if (!fixed[i] && grows[i] > 0.f && !unbounded && !n.mod.wrap) {
            totalGrow += grows[i];
            continue;  // 增长项留到阶段二
        }
        const float limit = fixed[i] ? (row ? std::max(0.f, ch.mod.width) : std::max(0.f, ch.mod.height))
                                     : kInfinity;  // 非固定项按自然尺寸
        const Size s = measureNode(ch, constraintsFor(limit, crossAlign == Align::Stretch || fillsCross(ch)));
        // 外边距在容器里占位：主轴与交叉轴都加上 margin，子节点自身尺寸不含它
        const float marX = (ch.mod.set & kModMargin) ? ch.mod.mar.horizontal() : 0.f;
        const float marY = (ch.mod.set & kModMargin) ? ch.mod.mar.vertical() : 0.f;
        mains[i] = mainOf(s, row) + (row ? marX : marY);
        crosses[i] = crossOf(s, row) + (row ? marY : marX);
        naturalMain += mains[i];
    }

    // 阶段二：增长项按剩余空间一次量到位（折行模式按自然尺寸参与排布，否则永远不会折行）
    if (totalGrow > 0.f && !n.mod.wrap) {
        const float remain = std::max(0.f, maxMain - naturalMain);
        for (size_t i = 0; i < count; ++i) {
            if (fixed[i] || grows[i] <= 0.f) continue;
            const float share = std::max(mins[i], remain * grows[i] / totalGrow);
            Node& ch = *n.children[i];
            const float marMain = (ch.mod.set & kModMargin) ? (row ? ch.mod.mar.horizontal() : ch.mod.mar.vertical()) : 0.f;
            const float marCross = (ch.mod.set & kModMargin) ? (row ? ch.mod.mar.vertical() : ch.mod.mar.horizontal()) : 0.f;
            // 增长项分配到的主轴额度即其最终盒长，给出主轴紧约束，确保子容器内部的 justify/align 按真实盒长居中对齐
            float innerShare = std::max(0.f, share - marMain);
            if (row && (ch.mod.set & kModMaxWidth)) innerShare = std::min(innerShare, std::max(0.f, ch.mod.maxWidth));
            if (!row && (ch.mod.set & kModMaxHeight)) innerShare = std::min(innerShare, std::max(0.f, ch.mod.maxHeight));
            Constraints cc = constraintsFor(innerShare, crossAlign == Align::Stretch || fillsCross(ch));
            if (row) cc.minW = innerShare;
            else cc.minH = innerShare;
            const Size s = measureNode(ch, cc);
            mains[i] = share;  // 保留分配值：空盒子会被量成 0，不能把分配吃掉
            crosses[i] = crossOf(s, row) + marCross;
        }
    }

    // 主轴分配
    if (!unbounded && !n.mod.wrap) {
        distributeMain(mains, grows, mins, fixed, maxMain, gap, count);
        // 分配后按新主轴尺寸重新测量，让文本按最终宽度换行、增长子容器按最终尺寸对齐
        for (size_t i = 0; i < count; ++i) {
            Node& ch = *n.children[i];
            if (fixed[i] || mains[i] == mainOf(ch.size, row)) continue;
            const float assigned = mains[i];
            const float marMain = (ch.mod.set & kModMargin) ? (row ? ch.mod.mar.horizontal() : ch.mod.mar.vertical()) : 0.f;
            const float marCross = (ch.mod.set & kModMargin) ? (row ? ch.mod.mar.vertical() : ch.mod.mar.horizontal()) : 0.f;
            float innerAssigned = std::max(0.f, assigned - marMain);
            if (row && (ch.mod.set & kModMaxWidth)) innerAssigned = std::min(innerAssigned, std::max(0.f, ch.mod.maxWidth));
            if (!row && (ch.mod.set & kModMaxHeight)) innerAssigned = std::min(innerAssigned, std::max(0.f, ch.mod.maxHeight));
            Constraints cc;
            cc.minW = (row && grows[i] > 0.f) ? innerAssigned : 0.f;
            cc.minH = (!row && grows[i] > 0.f) ? innerAssigned : 0.f;
            if (row) {
                cc.maxW = innerAssigned;
                cc.maxH = (crossAlign == Align::Stretch) ? maxCross : kInfinity;
            } else {
                cc.maxH = innerAssigned;
                cc.maxW = (crossAlign == Align::Stretch) ? maxCross : kInfinity;
            }
            const Size s = measureNode(ch, cc);
            // 增长项保留分配值：空盒子/无内在尺寸时可增长项测量结果为 0，不能把分配值吃掉
            mains[i] = assigned;
            crosses[i] = crossOf(s, row) + marCross;
        }
    }

    // 折行：按顺序贪心填充，行内间距与行距都是 gap（02 §3.1）
    if (n.mod.wrap && !unbounded) {
        std::vector<std::vector<size_t>> lines;
        std::vector<float> lineWidth;
        lines.emplace_back();
        lineWidth.push_back(0.f);
        for (size_t i = 0; i < count; ++i) {
            const float add = (lines.back().empty() ? 0.f : gap) + mains[i];
            if (!lines.back().empty() && lineWidth.back() + add > maxMain) {
                lines.emplace_back();
                lineWidth.push_back(0.f);
            }
            lines.back().push_back(i);
            lineWidth.back() += (lines.back().size() > 1 ? gap : 0.f) + mains[i];
        }
        // 逐行放置：先算本行最大交叉轴尺寸，再按 crossAlign 做行内对齐（修复折行 Row 图标/文字垂直错位）
        float mainPos = 0.f, crossPos = 0.f;
        for (size_t li = 0; li < lines.size(); ++li) {
            float lineH = 0.f;
            for (size_t k = 0; k < lines[li].size(); ++k) {
                lineH = std::max(lineH, crosses[lines[li][k]]);
            }
            float cur = 0.f;
            for (size_t k = 0; k < lines[li].size(); ++k) {
                const size_t i = lines[li][k];
                Node& ch = *n.children[i];
                const float marX = (ch.mod.set & kModMargin) ? ch.mod.mar.horizontal() : 0.f;
                const float marY = (ch.mod.set & kModMargin) ? ch.mod.mar.vertical() : 0.f;
                const float marL = (ch.mod.set & kModMargin) ? ch.mod.mar.l : 0.f;
                const float marT = (ch.mod.set & kModMargin) ? ch.mod.mar.t : 0.f;
                const float mainExtent = std::max(0.f, mains[i] - (row ? marX : marY));
                const float crossExtent = std::max(0.f, crosses[i] - (row ? marY : marX));
                ch.size = makeSize(mainExtent, crossExtent, row);
                float lineCrossOff = 0.f;
                if (crossAlign == Align::Center) lineCrossOff = (lineH - crosses[i]) * 0.5f;
                else if (crossAlign == Align::End) lineCrossOff = lineH - crosses[i];
                const Point off = row ? Point{ cur + marL, crossPos + lineCrossOff + marT }
                                      : Point{ crossPos + lineCrossOff + marL, cur + marT };
                ch.frame = Rect{ off.x, off.y, 0.f, 0.f };
                cur += mains[i] + gap;
            }
            (void)mainPos;
            crossPos += lineH + gap;
        }
        const float totalMain = 0.f;
        const float totalCross = crossPos - (lines.empty() ? 0.f : gap);
        Size out = makeSize(totalMain + padMain, totalCross + padCross, row);
        // 折行时主轴尺寸取可用宽度（内容已按行断开）
        out = makeSize(isFinite(maxMain) ? maxMain + padMain : totalMain + padMain, totalCross + padCross, row);
        return { clampSize(out.w, c.minW, c.maxW), clampSize(out.h, c.minH, c.maxH) };
    }

    // 单行排布
    float mainTotal = 0.f, crossMax = 0.f;
    for (size_t i = 0; i < count; ++i) {
        mainTotal += mains[i] + (i ? gap : 0.f);
        crossMax = std::max(crossMax, crosses[i]);
    }

    const float minCross = subPad(row ? c.minH : c.minW, padCross);
    const bool selfFillCross = (n.mod.set & (row ? kModFillHeight : kModFillWidth)) != 0;
    float crossSize = crossMax;
    if (n.mod.set & (row ? kModHeight : kModWidth)) {
        crossSize = std::max(0.f, (row ? n.mod.height : n.mod.width) - padCross);
    } else if ((crossAlign == Align::Stretch || anyFillCross || selfFillCross) && isFinite(maxCross)) {
        crossSize = maxCross;
    }
    // 父容器拉伸或 minSize 约束大于内容交叉轴宽度时，先扩到实际盒子宽再做 Center/End 对齐，避免子项偏左/偏上
    if (minCross > crossSize) {
        crossSize = isFinite(maxCross) ? std::min(minCross, maxCross) : minCross;
    }

    // 交叉轴拉伸：必须按容器宽度重新测量，否则文本按自然宽度排版后再拉宽会出现错误换行（11 §2.3）
    if ((crossAlign == Align::Stretch || anyFillCross) && isFinite(crossSize) && crossSize > 0.f) {
        for (size_t i = 0; i < count; ++i) {
            Node& ch = *n.children[i];
            // 只有整容器拉伸或该子项自己声明了 fill 才参与；显式给了交叉轴尺寸的项不参与
            if (crossAlign != Align::Stretch && !fillsCross(ch)) continue;
            if (ch.mod.set & (row ? kModHeight : kModWidth)) continue;
            const float marX = (ch.mod.set & kModMargin) ? ch.mod.mar.horizontal() : 0.f;
            const float marY = (ch.mod.set & kModMargin) ? ch.mod.mar.vertical() : 0.f;
            const float marCross = row ? marY : marX;
            // 尊重子节点自身 maxWidth/maxHeight 上限，避免超限拉伸触发无效二次重测与 min>max 约束冲突
            float innerCross = std::max(0.f, crossSize - marCross);
            if (row && (ch.mod.set & kModMaxHeight)) innerCross = std::min(innerCross, std::max(0.f, ch.mod.maxHeight));
            if (!row && (ch.mod.set & kModMaxWidth)) innerCross = std::min(innerCross, std::max(0.f, ch.mod.maxWidth));
            const float assignedCross = innerCross + marCross;
            if (std::fabs(crosses[i] - assignedCross) <= 0.01f) continue;
            const bool isGrow = !fixed[i] && grows[i] > 0.f;
            const float prevMain = mains[i];
            const float innerMain = std::max(0.f, mains[i] - (row ? marX : marY));
            Constraints cc;
            if (row) {
                cc.minW = innerMain;
                cc.maxW = innerMain;
                cc.minH = innerCross;
                cc.maxH = innerCross;
            } else {
                cc.minW = innerCross;
                cc.maxW = innerCross;
                cc.minH = 0.f;
                cc.maxH = isGrow ? innerMain : kInfinity;
            }
            const Size s2 = measureNode(ch, cc);
            mains[i] = isGrow ? prevMain : mainOf(s2, row);
            crosses[i] = assignedCross;
        }
        // 拉伸重测可能改变文本折行高度，重新汇总 mainTotal
        mainTotal = 0.f;
        for (size_t i = 0; i < count; ++i) mainTotal += mains[i] + (i ? gap : 0.f);
    }

    // 容器主轴先按 fill / grow / 显式尺寸 / minSize 确定最终内容长度，再据此做 justify 偏移，
    // 确保带 minSize 的按钮或受父级拉伸的容器内部子项按真实盒宽居中或对齐
    const float minMain = subPad(row ? c.minW : c.minH, padMain);
    float mainSize = mainTotal;
    bool anyGrow = false;
    for (size_t i = 0; i < count; ++i) anyGrow = anyGrow || grows[i] > 0.f;
    const bool selfFillMain = (n.mod.set & (row ? kModFillWidth : kModFillHeight)) != 0;
    if (!unbounded && (anyGrow || selfFillMain)) mainSize = maxMain;
    if (n.mod.set & (row ? kModWidth : kModHeight)) {
        mainSize = std::max(0.f, (row ? n.mod.width : n.mod.height) - padMain);
        if (isFinite(maxMain)) mainSize = std::min(mainSize, maxMain);
    }
    if (minMain > mainSize) {
        mainSize = isFinite(maxMain) ? std::min(minMain, maxMain) : minMain;
    }

    // 主轴定位（含 justify）
    float start = 0.f;
    float extraGap = 0.f;
    if (mainSize > mainTotal) {
        const float slack = mainSize - mainTotal;
        switch (n.mod.justify) {
            case Justify::Center: start = slack * 0.5f; break;
            case Justify::End: start = slack; break;
            case Justify::SpaceBetween:
                if (count > 1) extraGap = slack / (float)(count - 1);
                break;
            default: break;
        }
    }

    // 分配结果写回子节点尺寸：增长项可能大于其测量值（空盒子为 0），place 必须用它。
    // 尺寸扣掉外边距（margin 属于盒子之外），位置再按 margin 的上/左偏移落定。
    float cur = start;
    for (size_t i = 0; i < count; ++i) {
        Node& ch = *n.children[i];
        if ((crossAlign == Align::Stretch || fillsCross(ch)) && crossSize > 0.f &&
            !(ch.mod.set & (row ? kModHeight : kModWidth))) {
            const float marC = (ch.mod.set & kModMargin) ? (row ? ch.mod.mar.vertical() : ch.mod.mar.horizontal()) : 0.f;
            float cap = crossSize;
            if (row && (ch.mod.set & kModMaxHeight)) cap = std::min(cap, std::max(0.f, ch.mod.maxHeight) + marC);
            if (!row && (ch.mod.set & kModMaxWidth)) cap = std::min(cap, std::max(0.f, ch.mod.maxWidth) + marC);
            crosses[i] = cap;
        }
        const float marX = (ch.mod.set & kModMargin) ? ch.mod.mar.horizontal() : 0.f;
        const float marY = (ch.mod.set & kModMargin) ? ch.mod.mar.vertical() : 0.f;
        const float marL = (ch.mod.set & kModMargin) ? ch.mod.mar.l : 0.f;
        const float marT = (ch.mod.set & kModMargin) ? ch.mod.mar.t : 0.f;
        const float mainExtent = std::max(0.f, mains[i] - (row ? marX : marY));
        const float crossExtent = std::max(0.f, crosses[i] - (row ? marY : marX));
        ch.size = makeSize(mainExtent, crossExtent, row);

        float crossPos = 0.f;
        if (crossAlign == Align::Center) crossPos = (crossSize - crosses[i]) * 0.5f;
        else if (crossAlign == Align::End) crossPos = crossSize - crosses[i];
        else if (crossAlign == Align::Stretch) crossPos = 0.f;
        if (row) ch.frame = Rect{ cur + marL, crossPos + marT, mainExtent, crossExtent };
        else ch.frame = Rect{ crossPos + marL, cur + marT, crossExtent, mainExtent };
        cur += mains[i] + gap + extraGap;
    }

    Size out = makeSize(mainSize + padMain, crossSize + padCross, row);
    return { clampSize(out.w, c.minW, c.maxW), clampSize(out.h, c.minH, c.maxH) };
}

Size measureStack(Node& n, const Constraints& parent) {
    const Constraints c = normalizeConstraints(n, parent);
    float w = 0.f, h = 0.f;
    const float innerMaxW = subPad(c.maxW, n.mod.pad.horizontal());
    const float innerMaxH = subPad(c.maxH, n.mod.pad.vertical());
    for (auto& child : n.children) {
        const float marX = (child->mod.set & kModMargin) ? child->mod.mar.horizontal() : 0.f;
        const float marY = (child->mod.set & kModMargin) ? child->mod.mar.vertical() : 0.f;
        Constraints cc;
        cc.maxW = subPad(innerMaxW, marX);
        cc.maxH = subPad(innerMaxH, marY);
        const Size s = measureNode(*child, cc);
        child->frame.x = 0.f;
        child->frame.y = 0.f;
        // Stack 的偏移不改变容器尺寸（11 L08），但外边距要占位
        w = std::max(w, s.w + marX);
        h = std::max(h, s.h + marY);
    }
    if (n.mod.set & kModWidth) w = std::max(0.f, n.mod.width - n.mod.pad.horizontal());
    else if ((n.mod.set & kModFillWidth) && isFinite(innerMaxW)) w = std::max(w, innerMaxW);
    if (n.mod.set & kModHeight) h = std::max(0.f, n.mod.height - n.mod.pad.vertical());
    else if ((n.mod.set & kModFillHeight) && isFinite(innerMaxH)) h = std::max(h, innerMaxH);
    return { clampSize(w + n.mod.pad.horizontal(), c.minW, c.maxW),
             clampSize(h + n.mod.pad.vertical(), c.minH, c.maxH) };
}

std::vector<float> computeGridTracks(const Node& n, float innerMaxW) {
    const GridExt* ge = n.gridExt();
    const size_t cols = (ge && ge->spec.count) ? ge->spec.count : 1;
    const float gap = ge ? ge->spec.gap : 0.f;
    const GridTrack* tracks = ge ? ge->spec.tracks : nullptr;
    std::vector<float> trackW(cols, 0.f);
    float fixedSum = 0.f, starSum = 0.f;
    for (size_t i = 0; i < cols; ++i) {
        if (tracks && tracks[i].star) {
            if (tracks[i].value > 0.f) starSum += tracks[i].value;
        } else {
            trackW[i] = tracks ? std::max(0.f, tracks[i].value) : 0.f;
            fixedSum += trackW[i];
        }
    }
    const float avail = isFinite(innerMaxW) ? (innerMaxW - fixedSum - gap * (float)(cols - 1)) : 0.f;
    if (starSum > 0.f && avail > 0.f) {
        for (size_t i = 0; i < cols; ++i) {
            if (tracks && tracks[i].star && tracks[i].value > 0.f) {
                trackW[i] = avail * tracks[i].value / starSum;
            }
        }
    }
    return trackW;
}

Size measureGrid(Node& n, const Constraints& parent) {
    const Constraints c = normalizeConstraints(n, parent);
    const float innerMaxW = subPad(c.maxW, n.mod.pad.horizontal());
    const GridExt* ge = n.gridExt();
    const size_t cols = (ge && ge->spec.count) ? ge->spec.count : 1;
    const float gap = ge ? ge->spec.gap : 0.f;

    // 轨道宽度：固定列先扣，剩余按星号权重分（11 L09）
    const std::vector<float> trackW = computeGridTracks(n, innerMaxW);

    const size_t rows = (n.children.size() + cols - 1) / cols;
    std::vector<float> rowH(rows, 0.f);
    for (size_t i = 0; i < n.children.size(); ++i) {
        Node& ch = *n.children[i];
        Constraints cc;
        cc.maxW = trackW[i % cols];
        cc.maxH = kInfinity;
        const Size s = measureNode(ch, cc);
        rowH[i / cols] = std::max(rowH[i / cols], s.h);
    }
    float h = gap * (rows > 0 ? (float)rows - 1.f : 0.f);
    for (float rh : rowH) h += rh;

    float w = 0.f;
    for (float tw : trackW) w += tw;
    w += gap * (float)(cols - 1);

    if (n.mod.set & kModWidth) w = std::max(0.f, n.mod.width - n.mod.pad.horizontal());
    if (n.mod.set & kModHeight) h = std::max(0.f, n.mod.height - n.mod.pad.vertical());
    return { clampSize(w + n.mod.pad.horizontal(), c.minW, c.maxW),
             clampSize(h + n.mod.pad.vertical(), c.minH, c.maxH) };
}

Size measureScroll(Node& n, const Constraints& parent) {
    const Constraints c = normalizeConstraints(n, parent);
    NodeExt& ext = n.ensureExt();
    if (!ext.scroll) ext.scroll = std::make_unique<ScrollExt>();
    ScrollExt& sc = *ext.scroll;
    const bool both = sc.spec.bothAxes;
    const bool vertical = both || sc.spec.axis == Orientation::Vertical;
    const bool row = !vertical;   // 主轴方向的"行"语义：竖向/双轴滚动的容器按列堆叠子节点
    const float padH = n.mod.pad.horizontal();
    const float padV = n.mod.pad.vertical();
    const float borderInset = (n.mod.set & kModBorder) ? std::max(0.f, n.mod.borderWidth) : 0.f;
    const float barGutter = (sc.spec.showBar && sc.spec.gutter != ScrollbarGutter::Overlay)
                                ? (scrollBarGutterSize() + borderInset)
                                : 0.f;
    const bool canReserveV = (both || vertical) && barGutter > 0.f &&
                             (!isFinite(c.maxW) || subPad(c.maxW, padH) > barGutter * 2.f);
    const bool canReserveH = (both || !vertical) && barGutter > 0.f &&
                             (!isFinite(c.maxH) || subPad(c.maxH, padV) > barGutter * 2.f);
    const bool fitMaxW = (n.mod.set & kModMaxWidth) && !(n.mod.set & (kModWidth | kModFillWidth));
    const bool fitMaxH = (n.mod.set & kModMaxHeight) && !(n.mod.set & (kModHeight | kModFillHeight));

    float content = 0.f;
    float crossMax = 0.f;
    float w = 0.f;
    float h = 0.f;
    float resV = 0.f;
    float resH = 0.f;

    auto runPass = [&](bool wantV, bool wantH) {
        resV = (wantV && canReserveV) ? barGutter : 0.f;
        resH = (wantH && canReserveH) ? barGutter : 0.f;
        Constraints cc;
        if (both) {
            cc.minW = isFinite(c.maxW) ? subPad(c.maxW, padH + resV) : 0.f;
            cc.maxW = kInfinity;
            cc.maxH = kInfinity;
        } else if (vertical) {
            cc.maxW = subPad(c.maxW, padH + resV);
            cc.maxH = kInfinity;  // 内容在主轴上不受约束（11 L17）
        } else {
            cc.maxH = subPad(c.maxH, padV + resH);
            cc.maxW = kInfinity;
        }
        content = 0.f;
        crossMax = 0.f;
        for (auto& child : n.children) {
            Constraints childCc = cc;
            if (both && childCc.minW > 0.f) {
                if (child->mod.set & kModWidth) childCc.minW = std::min(childCc.minW, std::max(0.f, child->mod.width));
                if (child->mod.set & kModMaxWidth) childCc.minW = std::min(childCc.minW, std::max(0.f, child->mod.maxWidth));
            }
            const Size s = measureNode(*child, childCc);
            child->frame = vertical ? Rect{ 0.f, content, s.w, s.h } : Rect{ content, 0.f, s.w, s.h };
            content += mainOf(s, row);
            crossMax = std::max(crossMax, crossOf(s, row));
        }
        const float naturalW = (vertical ? crossMax : content) + padH + resV;
        const float naturalH = (vertical ? content : crossMax) + padV + resH;
        // 显式指定 maxWidth/maxHeight 且未指定 fixed/fill 时，按内容自然尺寸贴合上限（CSS max-height + overflow:auto 语义）
        w = (n.mod.set & kModWidth)
                ? n.mod.width
                : ((isFinite(c.maxW) && !fitMaxW) ? c.maxW : naturalW);
        h = (n.mod.set & kModHeight)
                ? n.mod.height
                : ((isFinite(c.maxH) && !fitMaxH) ? c.maxH : naturalH);
        w = clampSize(w, c.minW, c.maxW);
        h = clampSize(h, c.minH, c.maxH);
    };

    const bool boundedW = isFinite(c.maxW);
    const bool boundedH = isFinite(c.maxH);
    bool tryV = false;
    bool tryH = false;
    if (sc.spec.gutter == ScrollbarGutter::Stable) {
        tryV = canReserveV;
        tryH = canReserveH;
    } else if (sc.spec.gutter == ScrollbarGutter::Auto && barGutter > 0.f) {
        // 受控模式（如 VirtualList）内容总长已知，首遍即可精确判定是否需要留槽；非受控复用上帧结果避免重复测量
        if (sc.spec.offset >= 0.f && sc.spec.contentExtent > 0.f) {
            if (vertical && canReserveV && boundedH) {
                const float maxHLimit = (n.mod.set & kModHeight) ? std::min(c.maxH, n.mod.height) : c.maxH;
                tryV = sc.spec.contentExtent > std::max(0.f, maxHLimit - padV) + 0.5f;
            } else if (!vertical && canReserveH && boundedW) {
                const float maxWLimit = (n.mod.set & kModWidth) ? std::min(c.maxW, n.mod.width) : c.maxW;
                tryH = sc.spec.contentExtent > std::max(0.f, maxWLimit - padH) + 0.5f;
            }
            if (both && canReserveH && boundedW && sc.spec.offsetX >= 0.f && sc.spec.contentExtentX > 0.f) {
                const float maxWLimit = (n.mod.set & kModWidth) ? std::min(c.maxW, n.mod.width) : c.maxW;
                tryH = sc.spec.contentExtentX > std::max(0.f, maxWLimit - padH - (tryV ? barGutter : 0.f)) + 0.5f;
            }
        } else {
            tryV = canReserveV && boundedH && sc.reservedGutterV > 0.f;
            tryH = canReserveH && boundedW && sc.reservedGutterH > 0.f;
        }
    }

    runPass(tryV, tryH);

    // Auto 模式下若实际溢出状态与预测不一致，校准槽位（单轴最多补跑 1 遍，双轴联级最多 2 遍，绝不震荡）
    if (sc.spec.gutter == ScrollbarGutter::Auto && barGutter > 0.f) {
        const int maxFixups = both ? 2 : 1;
        for (int pass = 0; pass < maxFixups; ++pass) {
            const float effExtent = (sc.spec.offset >= 0.f && sc.spec.contentExtent > 0.f) ? sc.spec.contentExtent : content;
            const float effExtentX = (both && sc.spec.offsetX >= 0.f && sc.spec.contentExtentX > 0.f)
                                         ? sc.spec.contentExtentX
                                         : crossMax;
            const bool needV = canReserveV && boundedH && (effExtent > std::max(0.f, h - padV - resH) + 0.5f);
            const bool needH = canReserveH && boundedW &&
                               (both ? (effExtentX > std::max(0.f, w - padH - resV) + 0.5f)
                                     : (effExtent > std::max(0.f, w - padH - resV) + 0.5f));
            if (needV == (resV > 0.f) && needH == (resH > 0.f)) {
                // 双轴均留槽时检测去掉双槽后内容是否实际不溢出，打破 V↔H 互相挤压导致的永久死锁
                if (both && resV > 0.f && resH > 0.f &&
                    effExtent <= std::max(0.f, h - padV) + 0.5f &&
                    effExtentX <= std::max(0.f, w - padH) + 0.5f) {
                    runPass(false, false);
                }
                break;
            }
            runPass(needV, needH);
        }
    }

    // 仅在对应主轴有界或非 Auto 模式下回写槽宽缓存，避免 growWeight 首次无界探针清零上帧稳态槽宽
    if (sc.spec.gutter != ScrollbarGutter::Auto || boundedH) sc.reservedGutterV = resV;
    if (sc.spec.gutter != ScrollbarGutter::Auto || boundedW) sc.reservedGutterH = resH;
    if (sc.spec.offset < 0.f || sc.spec.contentExtent <= 0.f) {
        sc.spec.contentExtent = content;
    }
    if (both && (sc.spec.offsetX < 0.f || sc.spec.contentExtentX <= 0.f)) {
        sc.spec.contentExtentX = crossMax;
    }

    // 非受控模式下钳制滚动偏移，避免内容缩小时停留在越界位置。
    // 主轴无界时（如 Column 里 growWeight 的首次测量）"视口"就等于内容高，钳制会把偏移清成 0，
    // 且后续按最终尺寸重测也救不回来，所以只在主轴有界时钳制（11 §5）
    const bool boundedMain = vertical ? boundedH : boundedW;
    if (sc.spec.offset < 0.f && boundedMain) {
        const float viewport = vertical ? std::max(0.f, h - padV - resH) : std::max(0.f, w - padH - resV);
        const float maxOff = std::max(0.f, sc.spec.contentExtent - viewport);
        const float clamped = std::clamp(sc.offset, 0.f, maxOff);
        sc.target = std::clamp(sc.target, 0.f, maxOff);
        if (clamped != sc.offset) {
            sc.offset = clamped;
            if (sc.offset == sc.target) {
                sc.animating = false;
                sc.velocity = 0.f;
            }
            if (sc.spec.onOffsetObserved) {
                recordLayoutScrollObserve(&n, sc.spec.onOffsetObserved, clamped);
            }
        }
    }
    if (both && sc.spec.offsetX < 0.f && boundedW) {
        const float viewportX = std::max(0.f, w - padH - resV);
        const float maxOffX = std::max(0.f, sc.spec.contentExtentX - viewportX);
        const float clampedX = std::clamp(sc.offsetX, 0.f, maxOffX);
        sc.targetX = std::clamp(sc.targetX, 0.f, maxOffX);
        if (clampedX != sc.offsetX) {
            sc.offsetX = clampedX;
            if (sc.offsetX == sc.targetX) {
                sc.animatingX = false;
                sc.velocityX = 0.f;
            }
        }
    }
    return { w, h };
}

}  // namespace

LayoutPassScope::LayoutPassScope(uint64_t epoch, FrameWorkStats* stats)
    : prevEpoch_(gCurrentLayoutEpoch),
      prevStats_(gCurrentLayoutStats),
      prevObserves_(gPendingScrollObserves) {
    gCurrentLayoutEpoch = epoch;
    gCurrentLayoutStats = stats;
    gPendingScrollObserves = &observes_;
}

LayoutPassScope::~LayoutPassScope() {
    gCurrentLayoutEpoch = prevEpoch_;
    gCurrentLayoutStats = prevStats_;
    gPendingScrollObserves = prevObserves_;
}

std::vector<LayoutScrollObserve> LayoutPassScope::takeObserves() {
    std::vector<LayoutScrollObserve> out;
    out.swap(observes_);
    return out;
}

void invalidateLayoutSubtree(Node& n) {
    n.setFlag(kNodeLayoutDirty, true);
    n.setFlag(kNodeSubtreeLayoutDirty, true);
    n.setFlag(kNodeLayoutCacheValid, false);
    for (auto& ch : n.children) {
        if (ch) invalidateLayoutSubtree(*ch);
    }
}

Size measureLeafPure(const Modifier& mod, MeasureFn measureFn, const void* visual, const Constraints& parent) {
    const Constraints c = normalizeConstraintsFromMod(mod, parent);
    const float padH = mod.pad.horizontal();
    const float padV = mod.pad.vertical();
    const float innerMaxW = subPad(c.maxW, padH);
    // 自定义测量只看到内容区约束：内边距由内核加回，与 MeasureFn 的协议一致（02 §2）
    const Constraints inner{ 0.f, 0.f, innerMaxW, subPad(c.maxH, padV) };
    const Size pref = measureFn && visual ? measureFn(visual, inner) : Size{ 0.f, 0.f };

    float w = (mod.set & kModWidth) ? mod.width : (pref.w + padH);
    float h = (mod.set & kModHeight) ? mod.height : (pref.h + padV);
    applyMinMax(mod, w, h);
    w = clampSize(w, c.minW, c.maxW);
    h = clampSize(h, c.minH, c.maxH);
    return { w, h };
}

Size measureWorld(Node& n, const Constraints& parent) {
    const Constraints c = normalizeConstraints(n, parent);
    // 无界世界容器向子项提供双轴 kInfinity 约束，防止被父级视口压扁
    Constraints unbounded{};
    for (auto& child : n.children) {
        measureNode(*child, unbounded);
        child->frame.x = 0.f;
        child->frame.y = 0.f;
    }
    float w = (n.mod.set & kModWidth) ? std::max(0.f, n.mod.width)
                                      : ((n.mod.set & kModFillWidth) && isFinite(c.maxW) ? c.maxW : 0.f);
    float h = (n.mod.set & kModHeight) ? std::max(0.f, n.mod.height)
                                       : ((n.mod.set & kModFillHeight) && isFinite(c.maxH) ? c.maxH : 0.f);
    return { clampSize(w, c.minW, c.maxW), clampSize(h, c.minH, c.maxH) };
}

Size measureNode(Node& n, const Constraints& c) {
    // 增量布局剪枝：未标脏且单趟稳定子树在相同约束下直接复用上次测量结果与子项相对坐标
    if (!n.layoutDirty() && !n.subtreeLayoutDirty() && n.layoutCacheValid() && !n.measureMultiPass() &&
        sameConstraints(n.lastMeasureConstraints, c)) {
        if (gCurrentLayoutStats && !n.uncounted()) ++gCurrentLayoutStats->measureCacheHits;
        n.size = n.lastMeasuredSize;
        return n.size;
    }
    if (gCurrentLayoutStats && !n.uncounted()) ++gCurrentLayoutStats->nodesMeasured;

    Size s;
    switch (n.layout) {
        case LayoutKind::Leaf: s = measureLeaf(n, c); break;
        case LayoutKind::Row: s = measureRowColumn(n, c, true); break;
        case LayoutKind::Column: s = measureRowColumn(n, c, false); break;
        case LayoutKind::Stack: s = measureStack(n, c); break;
        case LayoutKind::Grid: s = measureGrid(n, c); break;
        case LayoutKind::Scroll: s = measureScroll(n, c); break;
        case LayoutKind::World: s = measureWorld(n, c); break;
    }
    n.size = s;
    const uint64_t epoch = gCurrentLayoutEpoch;
    if (epoch != 0) {
        if (n.measureEpoch == epoch) {
            n.setFlag(kNodeMeasureMultiPass, true);
        } else {
            n.measureEpoch = epoch;
            n.setFlag(kNodeMeasureMultiPass, false);
            n.firstMeasureConstraints = c;
            n.firstMeasuredSize = s;
        }
    }
    n.lastMeasureConstraints = c;
    n.lastMeasuredSize = s;
    n.setFlag(kNodeLayoutCacheValid, true);
    n.setFlag(kNodeLayoutDirty, false);
    n.setFlag(kNodeSubtreeLayoutDirty, false);
    return s;
}

void placeNode(Node& n, float x, float y) {
    n.frame.x = x;
    n.frame.y = y;
    n.frame.w = n.size.w;
    n.frame.h = n.size.h;


    if (n.layout == LayoutKind::Stack) {
        const float innerW = std::max(0.f, n.size.w - n.mod.pad.horizontal());
        const float innerH = std::max(0.f, n.size.h - n.mod.pad.vertical());
        for (auto& child : n.children) {
            float cx = 0.f, cy = 0.f;
            const Align a = (child->mod.set & kModAlign) ? child->mod.align : (n.mod.set & kModAlign ? n.mod.align : Align::Start);
            if (a == Align::Center) cx = (innerW - child->size.w) * 0.5f;
            else if (a == Align::End) cx = innerW - child->size.w;
            else if (a == Align::Stretch) cx = 0.f;
            const Justify j = (n.mod.set & kModJustify) ? n.mod.justify : Justify::Start;
            if (j == Justify::Center) cy = (innerH - child->size.h) * 0.5f;
            else if (j == Justify::End) cy = innerH - child->size.h;
            if (child->mod.set & kModMargin) {
                cx += child->mod.mar.l;
                cy += child->mod.mar.t;
            }
            placeNode(*child, cx, cy);
        }
    } else if (n.layout == LayoutKind::Grid) {
        const GridExt* ge = n.gridExt();
        const size_t cols = (ge && ge->spec.count) ? ge->spec.count : 1;
        const float gap = ge ? ge->spec.gap : 0.f;
        // 按与 measureGrid 完全一致的轨道宽度公式排布各列（修复用首行实测宽导致的列错位）
        const float innerW = std::max(0.f, n.size.w - n.mod.pad.horizontal());
        const std::vector<float> trackW = computeGridTracks(n, innerW);
        std::vector<float> trackX(cols, 0.f);
        float acc = 0.f;
        for (size_t i = 0; i < cols; ++i) {
            trackX[i] = acc;
            acc += trackW[i] + gap;
        }
        float curY = 0.f;
        for (size_t i = 0; i < n.children.size(); i += cols) {
            float rowH = 0.f;
            for (size_t k = i; k < std::min(i + cols, n.children.size()); ++k) rowH = std::max(rowH, n.children[k]->size.h);
            for (size_t k = i; k < std::min(i + cols, n.children.size()); ++k) {
                placeNode(*n.children[k], trackX[k - i], curY);
            }
            curY += rowH + gap;
        }
    } else {
        // Row/Column/Scroll/World：子节点相对偏移在测量阶段已写入 frame（World 允许带外边距）。
        for (auto& child : n.children) {
            const float marL = (n.layout == LayoutKind::World && (child->mod.set & kModMargin)) ? child->mod.mar.l : 0.f;
            const float marT = (n.layout == LayoutKind::World && (child->mod.set & kModMargin)) ? child->mod.mar.t : 0.f;
            placeNode(*child, child->frame.x + marL, child->frame.y + marT);
        }
    }
    if (n.onLayout && n.visual) n.onLayout(*n.visual, n.size);
}

}  // namespace el::detail
