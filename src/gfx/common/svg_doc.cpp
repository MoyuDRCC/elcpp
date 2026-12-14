// 静态 SVG 矢量文档零依赖解析与 Canvas 渲染实现。
#include "el/gfx/svg_doc.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unordered_map>

namespace el {
namespace {

constexpr int kMaxDepth = 64;
constexpr size_t kMaxShapes = 16384;
constexpr size_t kMaxSvgFileBytes = 4u * 1024u * 1024u;
constexpr float kPi = 3.14159265358979323846f;

std::string toLowerAscii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) out.push_back(static_cast<char>(std::tolower(ch)));
    return out;
}

std::string_view trimAscii(std::string_view sv) {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) sv.remove_suffix(1);
    return sv;
}

// 区域无关（C locale）快速浮点解析：双精度解析兼容极小次正规数下溢为 0，零临时堆分配
const char* parseFloatSpan(const char* first, const char* last, float& outVal) {
    if (first >= last) return first;
    const char* p = first;
    if (*p == '+') {
        ++p;  // std::from_chars 不接受前导 '+'
        if (p >= last || (*p == '+' || *p == '-')) return first;
    }
    double dv = 0.0;
    const auto res = std::from_chars(p, last, dv);
    if (res.ptr == p) return first;
    if (res.ec == std::errc::result_out_of_range) {
        bool negExp = false;
        for (const char* q = p; q + 1 < res.ptr; ++q) {
            if ((*q == 'e' || *q == 'E') && *(q + 1) == '-') {
                negExp = true;
                break;
            }
        }
        if (!negExp) return first;
        outVal = 0.f;
        return res.ptr;
    }
    if (res.ec != std::errc{} || !std::isfinite(dv) || std::fabs(dv) > 3.4e38) return first;
    outVal = (std::fabs(dv) < 1e-38) ? 0.f : static_cast<float>(dv);
    return res.ptr;
}

float parseFloatStr(std::string_view sv, float fallback = 0.f) {
    sv = trimAscii(sv);
    if (sv.empty()) return fallback;
    float v = fallback;
    const char* next = parseFloatSpan(sv.data(), sv.data() + sv.size(), v);
    return (next != sv.data() && std::isfinite(v)) ? v : fallback;
}

bool parseSvgRootLength(std::string_view sv, float& outPx) {
    sv = trimAscii(sv);
    if (sv.empty() || sv.back() == '%') return false;
    float v = 0.f;
    const char* end = sv.data() + sv.size();
    const char* next = parseFloatSpan(sv.data(), end, v);
    if (next == sv.data() || !std::isfinite(v) || v <= 0.f) return false;
    const std::string unit = toLowerAscii(trimAscii(std::string_view(next, static_cast<size_t>(end - next))));
    if (unit == "pt") v *= (96.f / 72.f);
    else if (unit == "pc") v *= 16.f;
    else if (unit == "in") v *= 96.f;
    else if (unit == "cm") v *= (96.f / 2.54f);
    else if (unit == "mm") v *= (96.f / 25.4f);
    else if (!unit.empty() && unit != "px") return false;
    outPx = v;
    return true;
}

bool isSkippedContainerTag(std::string_view lowName) {
    return lowName == "script" || lowName == "foreignobject" || lowName == "defs" || lowName == "style" ||
           lowName == "metadata" || lowName == "clippath" || lowName == "mask" || lowName == "symbol" ||
           lowName == "marker" || lowName == "pattern" || lowName == "lineargradient" ||
           lowName == "radialgradient" || lowName == "filter";
}

int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

struct ParsedPaint {
    bool set = false;
    bool none = false;
    bool currentColor = false;
    Color color{ 0xFF000000u };
};

ParsedPaint parseColorAttr(std::string_view raw) {
    ParsedPaint res;
    raw = trimAscii(raw);
    if (raw.empty()) return res;
    const std::string low = toLowerAscii(raw);
    if (low == "none" || low == "transparent") {
        res.set = true;
        res.none = true;
        return res;
    }
    if (low == "currentcolor") {
        res.set = true;
        res.currentColor = true;
        return res;
    }
    if (low.rfind("url(", 0) == 0) {
        // 暂不展开复杂渐变定义，安全降级为 currentColor 保持可见
        res.set = true;
        res.currentColor = true;
        return res;
    }
    if (low[0] == '#') {
        if (low.size() == 4) {
            const int r = hexVal(low[1]), g = hexVal(low[2]), b = hexVal(low[3]);
            if (r >= 0 && g >= 0 && b >= 0) {
                res.set = true;
                res.color = Color(0xFF000000u | (static_cast<uint32_t>(r * 17) << 16) |
                                  (static_cast<uint32_t>(g * 17) << 8) | static_cast<uint32_t>(b * 17));
                return res;
            }
        } else if (low.size() == 7 || low.size() == 9) {
            auto byteAt = [&](size_t idx) -> int {
                const int hi = hexVal(low[idx]);
                const int lo = hexVal(low[idx + 1]);
                return (hi >= 0 && lo >= 0) ? (hi * 16 + lo) : -1;
            };
            const int r = byteAt(1), g = byteAt(3), b = byteAt(5);
            const int a = (low.size() == 9) ? byteAt(7) : 255;
            if (r >= 0 && g >= 0 && b >= 0 && a >= 0) {
                res.set = true;
                res.color = Color((static_cast<uint32_t>(a) << 24) | (static_cast<uint32_t>(r) << 16) |
                                  (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b));
                return res;
            }
        }
    }
    if (low.rfind("rgb(", 0) == 0 || low.rfind("rgba(", 0) == 0) {
        const size_t open = low.find('(');
        const size_t close = low.rfind(')');
        if (open != std::string::npos && close != std::string::npos && close > open) {
            std::vector<float> nums;
            const char* p = low.c_str() + open + 1;
            const char* e = low.c_str() + close;
            while (p < e) {
                while (p < e && (*p == ' ' || *p == ',' || *p == '\t')) ++p;
                if (p >= e) break;
                float val = 0.f;
                const char* nxt = parseFloatSpan(p, e, val);
                if (nxt == p || !std::isfinite(val)) break;
                if (nxt < e && *nxt == '%') {
                    val = val * 2.55f;
                    ++nxt;
                }
                nums.push_back(val);
                p = nxt;
            }
            if (nums.size() >= 3) {
                const uint32_t r = static_cast<uint32_t>(std::clamp(nums[0], 0.f, 255.f) + 0.5f);
                const uint32_t g = static_cast<uint32_t>(std::clamp(nums[1], 0.f, 255.f) + 0.5f);
                const uint32_t b = static_cast<uint32_t>(std::clamp(nums[2], 0.f, 255.f) + 0.5f);
                const uint32_t a = (nums.size() >= 4)
                                       ? static_cast<uint32_t>(std::clamp(nums[3], 0.f, 1.f) * 255.f + 0.5f)
                                       : 255u;
                res.set = true;
                res.color = Color((a << 24) | (r << 16) | (g << 8) | b);
                return res;
            }
        }
    }
    static const std::unordered_map<std::string, uint32_t> kNamed = {
        { "black", 0xFF000000u },   { "white", 0xFFFFFFFFu },   { "red", 0xFFFF0000u },
        { "green", 0xFF008000u },   { "lime", 0xFF00FF00u },    { "blue", 0xFF0000FFu },
        { "yellow", 0xFFFFFF00u },  { "cyan", 0xFF00FFFFu },    { "aqua", 0xFF00FFFFu },
        { "magenta", 0xFFFF00FFu }, { "purple", 0xFF800080u },  { "orange", 0xFFFFA500u },
        { "pink", 0xFFFFC0CBu },    { "gray", 0xFF808080u },    { "grey", 0xFF808080u },
        { "silver", 0xFFC0C0C0u },  { "navy", 0xFF000080u },    { "teal", 0xFF008080u },
        { "indigo", 0xFF4B0082u },  { "violet", 0xFFEE82EEu },  { "gold", 0xFFFFD700u },
        { "coral", 0xFFFF7F50u },   { "crimson", 0xFFDC143Cu }, { "slategray", 0xFF708090u },
    };
    if (auto it = kNamed.find(low); it != kNamed.end()) {
        res.set = true;
        res.color = Color(it->second);
    }
    return res;
}

std::vector<float> parseNumberList(std::string_view sv) {
    std::vector<float> out;
    const char* p = sv.data();
    const char* end = sv.data() + sv.size();
    while (p < end) {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',')) ++p;
        if (p >= end) break;
        float v = 0.f;
        const char* next = parseFloatSpan(p, end, v);
        if (next == p) {
            ++p;
            continue;
        }
        if (std::isfinite(v)) out.push_back(v);
        p = next;
    }
    return out;
}

Mat3x2 parseTransformAttr(std::string_view sv) {
    Mat3x2 acc{};
    size_t i = 0;
    while (i < sv.size()) {
        while (i < sv.size() && (std::isspace(static_cast<unsigned char>(sv[i])) || sv[i] == ',')) ++i;
        const size_t nameStart = i;
        while (i < sv.size() && std::isalpha(static_cast<unsigned char>(sv[i]))) ++i;
        const std::string fn = toLowerAscii(sv.substr(nameStart, i - nameStart));
        while (i < sv.size() && std::isspace(static_cast<unsigned char>(sv[i]))) ++i;
        if (i >= sv.size() || sv[i] != '(') break;
        const size_t argStart = ++i;
        while (i < sv.size() && sv[i] != ')') ++i;
        const std::vector<float> args = parseNumberList(sv.substr(argStart, i - argStart));
        if (i < sv.size() && sv[i] == ')') ++i;

        Mat3x2 step{};
        if (fn == "translate" && !args.empty()) {
            step = Mat3x2::translate(args[0], args.size() >= 2 ? args[1] : 0.f);
        } else if (fn == "scale" && !args.empty()) {
            step.m11 = args[0];
            step.m22 = args.size() >= 2 ? args[1] : args[0];
        } else if (fn == "rotate" && !args.empty()) {
            const Point pivot = args.size() >= 3 ? Point{ args[1], args[2] } : Point{ 0.f, 0.f };
            step = Mat3x2::rotateAbout(args[0], pivot);
        } else if (fn == "matrix" && args.size() >= 6) {
            step.m11 = args[0];
            step.m12 = args[1];
            step.m21 = args[2];
            step.m22 = args[3];
            step.dx = args[4];
            step.dy = args[5];
        }
        // SVG 复合变换从左到右应用到点：step 在父坐标内先执行 → acc = step * acc
        acc = step * acc;
    }
    return acc;
}

// SVG 椭圆弧 (A/a) 转多段三次贝塞尔（遵循 SVG 1.1 F.6.5/F.6.6 规范）
void appendSvgArc(Path& path, float x1, float y1, float rxIn, float ryIn, float phiDeg, bool largeArc, bool sweep,
                  float x2, float y2) {
    if (std::fabs(x1 - x2) < 1e-5f && std::fabs(y1 - y2) < 1e-5f) return;
    float rx = std::fabs(rxIn);
    float ry = std::fabs(ryIn);
    if (rx < 1e-5f || ry < 1e-5f) {
        path.lineTo(x2, y2);
        return;
    }
    const float phi = phiDeg * kPi / 180.f;
    const float cosP = std::cos(phi);
    const float sinP = std::sin(phi);

    const float dx2 = (x1 - x2) * 0.5f;
    const float dy2 = (y1 - y2) * 0.5f;
    const float x1p = cosP * dx2 + sinP * dy2;
    const float y1p = -sinP * dx2 + cosP * dy2;

    float rxSq = rx * rx;
    float rySq = ry * ry;
    const float x1pSq = x1p * x1p;
    const float y1pSq = y1p * y1p;

    const float lambda = x1pSq / rxSq + y1pSq / rySq;
    if (lambda > 1.f) {
        const float s = std::sqrt(lambda);
        rx *= s;
        ry *= s;
        rxSq = rx * rx;
        rySq = ry * ry;
    }

    const float num = std::max(0.f, rxSq * rySq - rxSq * y1pSq - rySq * x1pSq);
    const float den = rxSq * y1pSq + rySq * x1pSq;
    float factor = (den > 1e-9f) ? std::sqrt(num / den) : 0.f;
    if (largeArc == sweep) factor = -factor;
    const float cxp = factor * (rx * y1p / ry);
    const float cyp = factor * (-ry * x1p / rx);

    const float cx = cosP * cxp - sinP * cyp + (x1 + x2) * 0.5f;
    const float cy = sinP * cxp + cosP * cyp + (y1 + y2) * 0.5f;

    auto vecAngle = [](float ux, float uy, float vx, float vy) -> float {
        const float dot = ux * vx + uy * vy;
        const float len = std::sqrt((ux * ux + uy * uy) * (vx * vx + vy * vy));
        if (len < 1e-9f) return 0.f;
        float ang = std::acos(std::clamp(dot / len, -1.f, 1.f));
        if (ux * vy - uy * vx < 0.f) ang = -ang;
        return ang;
    };

    const float vx1 = (x1p - cxp) / rx;
    const float vy1 = (y1p - cyp) / ry;
    const float vx2 = (-x1p - cxp) / rx;
    const float vy2 = (-y1p - cyp) / ry;

    const float theta1 = vecAngle(1.f, 0.f, vx1, vy1);
    float dTheta = vecAngle(vx1, vy1, vx2, vy2);
    if (!sweep && dTheta > 0.f) dTheta -= 2.f * kPi;
    else if (sweep && dTheta < 0.f) dTheta += 2.f * kPi;

    const int segs = std::max(1, static_cast<int>(std::ceil(std::fabs(dTheta) / (kPi * 0.5f))));
    const float delta = dTheta / static_cast<float>(segs);
    const float t = (8.f / 3.f) * std::sin(delta * 0.25f) * std::sin(delta * 0.25f) / std::sin(delta * 0.5f);

    float a0 = theta1;
    for (int s = 0; s < segs; ++s) {
        const float a1 = a0 + delta;
        const float ca0 = std::cos(a0), sa0 = std::sin(a0);
        const float ca1 = std::cos(a1), sa1 = std::sin(a1);

        const float q1x = ca0 - sa0 * t;
        const float q1y = sa0 + ca0 * t;
        const float q2x = ca1 + sa1 * t;
        const float q2y = sa1 - ca1 * t;

        auto mapPt = [&](float ux, float uy) -> Point {
            const float ex = ux * rx;
            const float ey = uy * ry;
            return { cx + cosP * ex - sinP * ey, cy + sinP * ex + cosP * ey };
        };
        const Point c1 = mapPt(q1x, q1y);
        const Point c2 = mapPt(q2x, q2y);
        const Point p2 = (s + 1 == segs) ? Point{ x2, y2 } : mapPt(ca1, sa1);
        path.cubicTo(c1.x, c1.y, c2.x, c2.y, p2.x, p2.y);
        a0 = a1;
    }
}

void parseSvgPathD(std::string_view d, Path& out) {
    const char* p = d.data();
    const char* end = d.data() + d.size();
    auto skipSep = [&] {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',')) ++p;
    };
    auto hasNum = [&]() -> bool {
        skipSep();
        return p < end && ((*p >= '0' && *p <= '9') || *p == '+' || *p == '-' || *p == '.');
    };
    auto readNum = [&](float& val) -> bool {
        skipSep();
        if (p >= end) return false;
        const char* next = parseFloatSpan(p, end, val);
        if (next == p) return false;
        p = next;
        return std::isfinite(val);
    };
    auto readFlag = [&](bool& val) -> bool {
        skipSep();
        if (p >= end || (*p != '0' && *p != '1')) return false;
        val = (*p == '1');
        ++p;
        return true;
    };

    float cx = 0.f, cy = 0.f;
    float sx = 0.f, sy = 0.f;
    float lastC2x = 0.f, lastC2y = 0.f;
    float lastQx = 0.f, lastQy = 0.f;
    char prevCmd = 0;
    char cmd = 0;

    while (p < end) {
        skipSep();
        if (p >= end) break;
        if (std::isalpha(static_cast<unsigned char>(*p))) {
            cmd = *p++;
        } else if (cmd == 0) {
            break;
        }
        const bool rel = (cmd >= 'a' && cmd <= 'z');
        const char up = static_cast<char>(std::toupper(static_cast<unsigned char>(cmd)));

        if (up == 'Z') {
            out.close();
            cx = sx;
            cy = sy;
            prevCmd = 'Z';
            cmd = 0;
            continue;
        }
        if (up == 'M') {
            float x = 0.f, y = 0.f;
            if (!readNum(x) || !readNum(y)) break;
            if (rel) { x += cx; y += cy; }
            out.moveTo(x, y);
            cx = sx = x;
            cy = sy = y;
            prevCmd = 'M';
            cmd = rel ? 'l' : 'L';
            continue;
        }
        if (up == 'L') {
            float x = 0.f, y = 0.f;
            if (!readNum(x) || !readNum(y)) break;
            if (rel) { x += cx; y += cy; }
            out.lineTo(x, y);
            cx = x;
            cy = y;
            prevCmd = 'L';
            continue;
        }
        if (up == 'H') {
            float x = 0.f;
            if (!readNum(x)) break;
            if (rel) x += cx;
            out.lineTo(x, cy);
            cx = x;
            prevCmd = 'H';
            continue;
        }
        if (up == 'V') {
            float y = 0.f;
            if (!readNum(y)) break;
            if (rel) y += cy;
            out.lineTo(cx, y);
            cy = y;
            prevCmd = 'V';
            continue;
        }
        if (up == 'C') {
            float x1, y1, x2, y2, x, y;
            if (!readNum(x1) || !readNum(y1) || !readNum(x2) || !readNum(y2) || !readNum(x) || !readNum(y)) break;
            if (rel) { x1 += cx; y1 += cy; x2 += cx; y2 += cy; x += cx; y += cy; }
            out.cubicTo(x1, y1, x2, y2, x, y);
            lastC2x = x2;
            lastC2y = y2;
            cx = x;
            cy = y;
            prevCmd = 'C';
            continue;
        }
        if (up == 'S') {
            float x2, y2, x, y;
            if (!readNum(x2) || !readNum(y2) || !readNum(x) || !readNum(y)) break;
            if (rel) { x2 += cx; y2 += cy; x += cx; y += cy; }
            const float x1 = (prevCmd == 'C' || prevCmd == 'S') ? (2.f * cx - lastC2x) : cx;
            const float y1 = (prevCmd == 'C' || prevCmd == 'S') ? (2.f * cy - lastC2y) : cy;
            out.cubicTo(x1, y1, x2, y2, x, y);
            lastC2x = x2;
            lastC2y = y2;
            cx = x;
            cy = y;
            prevCmd = 'S';
            continue;
        }
        if (up == 'Q') {
            float qx, qy, x, y;
            if (!readNum(qx) || !readNum(qy) || !readNum(x) || !readNum(y)) break;
            if (rel) { qx += cx; qy += cy; x += cx; y += cy; }
            const float c1x = cx + (2.f / 3.f) * (qx - cx);
            const float c1y = cy + (2.f / 3.f) * (qy - cy);
            const float c2x = x + (2.f / 3.f) * (qx - x);
            const float c2y = y + (2.f / 3.f) * (qy - y);
            out.cubicTo(c1x, c1y, c2x, c2y, x, y);
            lastQx = qx;
            lastQy = qy;
            cx = x;
            cy = y;
            prevCmd = 'Q';
            continue;
        }
        if (up == 'T') {
            float x, y;
            if (!readNum(x) || !readNum(y)) break;
            if (rel) { x += cx; y += cy; }
            const float qx = (prevCmd == 'Q' || prevCmd == 'T') ? (2.f * cx - lastQx) : cx;
            const float qy = (prevCmd == 'Q' || prevCmd == 'T') ? (2.f * cy - lastQy) : cy;
            const float c1x = cx + (2.f / 3.f) * (qx - cx);
            const float c1y = cy + (2.f / 3.f) * (qy - cy);
            const float c2x = x + (2.f / 3.f) * (qx - x);
            const float c2y = y + (2.f / 3.f) * (qy - y);
            out.cubicTo(c1x, c1y, c2x, c2y, x, y);
            lastQx = qx;
            lastQy = qy;
            cx = x;
            cy = y;
            prevCmd = 'T';
            continue;
        }
        if (up == 'A') {
            float rx, ry, rot, x, y;
            bool largeArc = false, sweep = false;
            if (!readNum(rx) || !readNum(ry) || !readNum(rot) || !readFlag(largeArc) || !readFlag(sweep) ||
                !readNum(x) || !readNum(y)) {
                break;
            }
            if (rel) { x += cx; y += cy; }
            appendSvgArc(out, cx, cy, rx, ry, rot, largeArc, sweep, x, y);
            cx = x;
            cy = y;
            prevCmd = 'A';
            continue;
        }
        if (!hasNum()) break;
        ++p;
    }
}

struct StyleState {
    Mat3x2 transform{};
    bool hasFill = true;
    bool fillCurrentColor = false;
    Color fillColor{ 0xFF000000u };
    float fillOpacity = 1.f;
    FillRule fillRule = FillRule::Winding;
    bool hasStroke = false;
    bool strokeCurrentColor = false;
    Color strokeColor{ 0u };
    float strokeWidth = 1.f;
    float strokeOpacity = 1.f;
    float opacity = 1.f;
};

using AttrMap = std::unordered_map<std::string, std::string>;

void applyStyleAttrs(StyleState& st, const AttrMap& attrs) {
    auto applyKv = [&](const std::string& k, std::string_view v) {
        if (k == "fill") {
            const ParsedPaint p = parseColorAttr(v);
            if (p.set) {
                st.hasFill = !p.none;
                st.fillCurrentColor = p.currentColor;
                st.fillColor = p.color;
            }
        } else if (k == "stroke") {
            const ParsedPaint p = parseColorAttr(v);
            if (p.set) {
                st.hasStroke = !p.none;
                st.strokeCurrentColor = p.currentColor;
                st.strokeColor = p.color;
            }
        } else if (k == "stroke-width") {
            st.strokeWidth = std::max(0.f, parseFloatStr(v, st.strokeWidth));
        } else if (k == "opacity") {
            st.opacity *= std::clamp(parseFloatStr(v, 1.f), 0.f, 1.f);
        } else if (k == "fill-opacity") {
            st.fillOpacity = std::clamp(parseFloatStr(v, 1.f), 0.f, 1.f);
        } else if (k == "fill-rule") {
            // 解析 fill-rule（含内联 style 覆盖）并随 <g> 属性栈向下继承
            const std::string low = toLowerAscii(trimAscii(v));
            if (low == "evenodd") st.fillRule = FillRule::EvenOdd;
            else if (low == "nonzero") st.fillRule = FillRule::Winding;
        } else if (k == "stroke-opacity") {
            st.strokeOpacity = std::clamp(parseFloatStr(v, 1.f), 0.f, 1.f);
        } else if (k == "transform") {
            st.transform = parseTransformAttr(v) * st.transform;
        }
    };

    for (const auto& kv : attrs) {
        if (kv.first != "style") applyKv(kv.first, kv.second);
    }
    if (auto it = attrs.find("style"); it != attrs.end()) {
        std::string_view sv(it->second);
        while (!sv.empty()) {
            const size_t semi = sv.find(';');
            const std::string_view decl = (semi == std::string_view::npos) ? sv : sv.substr(0, semi);
            const size_t colon = decl.find(':');
            if (colon != std::string_view::npos) {
                const std::string k = toLowerAscii(trimAscii(decl.substr(0, colon)));
                const std::string_view v = trimAscii(decl.substr(colon + 1));
                applyKv(k, v);
            }
            if (semi == std::string_view::npos) break;
            sv.remove_prefix(semi + 1);
        }
    }
}

void parseTagAttrs(std::string_view body, AttrMap& out) {
    size_t i = 0;
    while (i < body.size()) {
        while (i < body.size() && std::isspace(static_cast<unsigned char>(body[i]))) ++i;
        if (i >= body.size() || body[i] == '/') break;
        const size_t kStart = i;
        while (i < body.size() && !std::isspace(static_cast<unsigned char>(body[i])) && body[i] != '=' &&
               body[i] != '/') {
            ++i;
        }
        const std::string key = toLowerAscii(body.substr(kStart, i - kStart));
        while (i < body.size() && std::isspace(static_cast<unsigned char>(body[i]))) ++i;
        if (i >= body.size() || body[i] != '=') continue;
        ++i;
        while (i < body.size() && std::isspace(static_cast<unsigned char>(body[i]))) ++i;
        if (i >= body.size()) break;
        std::string val;
        if (body[i] == '"' || body[i] == '\'') {
            const char q = body[i++];
            const size_t vStart = i;
            while (i < body.size() && body[i] != q) ++i;
            val.assign(body.substr(vStart, i - vStart));
            if (i < body.size()) ++i;
        } else {
            const size_t vStart = i;
            while (i < body.size() && !std::isspace(static_cast<unsigned char>(body[i]))) ++i;
            val.assign(body.substr(vStart, i - vStart));
        }
        if (!key.empty()) out[key] = std::move(val);
    }
}

void addEllipseToPath(Path& p, float cx, float cy, float rx, float ry) {
    if (rx <= 0.f || ry <= 0.f) return;
    constexpr float kKappa = 0.5522847498307936f;
    const float ox = rx * kKappa;
    const float oy = ry * kKappa;
    p.moveTo(cx + rx, cy);
    p.cubicTo(cx + rx, cy + oy, cx + ox, cy + ry, cx, cy + ry);
    p.cubicTo(cx - ox, cy + ry, cx - rx, cy + oy, cx - rx, cy);
    p.cubicTo(cx - rx, cy - oy, cx - ox, cy - ry, cx, cy - ry);
    p.cubicTo(cx + ox, cy - ry, cx + rx, cy - oy, cx + rx, cy);
    p.close();
}

}  // namespace

bool SvgDocument::parse(std::string_view xml, SvgDocument* out) {
    if (!out) return false;
    *out = SvgDocument{};
    if (xml.empty() || xml.size() > kMaxSvgFileBytes) return false;

    std::vector<StyleState> stack;
    stack.push_back(StyleState{});
    int skipDepth = 0;
    int overflowDepth = 0;
    bool hasViewBox = false;
    bool hasExplicitW = false;
    bool hasExplicitH = false;

    size_t i = 0;
    while (i < xml.size()) {
        const size_t lt = xml.find('<', i);
        if (lt == std::string_view::npos) break;
        i = lt + 1;
        if (i >= xml.size()) break;

        // 跳过注释 / CDATA / DOCTYPE / XML 声明
        if (xml.substr(lt, 4) == "<!--") {
            const size_t endC = xml.find("-->", lt + 4);
            i = (endC == std::string_view::npos) ? xml.size() : endC + 3;
            continue;
        }
        if (xml.substr(lt, 9) == "<![CDATA[") {
            const size_t endCdata = xml.find("]]>", lt + 9);
            i = (endCdata == std::string_view::npos) ? xml.size() : endCdata + 3;
            continue;
        }
        if (xml[i] == '?' || xml[i] == '!') {
            const size_t gt = xml.find('>', i);
            i = (gt == std::string_view::npos) ? xml.size() : gt + 1;
            continue;
        }

        // 查找标签结束符（忽略引号内的 '>'）
        size_t gt = i;
        char quote = 0;
        while (gt < xml.size()) {
            const char ch = xml[gt];
            if (quote) {
                if (ch == quote) quote = 0;
            } else if (ch == '"' || ch == '\'') {
                quote = ch;
            } else if (ch == '>') {
                break;
            }
            ++gt;
        }
        if (gt >= xml.size()) break;

        std::string_view tagView = trimAscii(xml.substr(i, gt - i));
        i = gt + 1;
        if (tagView.empty()) continue;

        if (tagView.front() == '/') {
            const std::string closeName = toLowerAscii(trimAscii(tagView.substr(1)));
            if (skipDepth > 0) {
                if (isSkippedContainerTag(closeName)) {
                    --skipDepth;
                }
            } else if (overflowDepth > 0) {
                --overflowDepth;
            } else if (stack.size() > 1) {
                stack.pop_back();
            }
            continue;
        }

        bool selfClosing = false;
        if (!tagView.empty() && tagView.back() == '/') {
            selfClosing = true;
            tagView.remove_suffix(1);
        }

        size_t nameEnd = 0;
        while (nameEnd < tagView.size() && !std::isspace(static_cast<unsigned char>(tagView[nameEnd]))) ++nameEnd;
        const std::string tagName = toLowerAscii(tagView.substr(0, nameEnd));
        const std::string_view attrText = tagView.substr(nameEnd);

        // 安全与非直接渲染容器过滤：跳过 <script>/<foreignObject>/<defs>/<clipPath>/<mask>/<linearGradient> 等
        if (isSkippedContainerTag(tagName)) {
            if (!selfClosing) ++skipDepth;
            continue;
        }
        if (skipDepth > 0) continue;

        AttrMap attrs;
        parseTagAttrs(attrText, attrs);

        StyleState cur = stack.back();
        applyStyleAttrs(cur, attrs);

        if (tagName == "svg") {
            if (stack.size() == 1) {
                // 仅根 <svg> 决定文档视口尺寸与 viewBox，避免嵌套 <svg> 覆盖根尺寸
                if (auto it = attrs.find("viewbox"); it != attrs.end()) {
                    const auto nums = parseNumberList(it->second);
                    if (nums.size() >= 4 && nums[2] > 0.f && nums[3] > 0.f) {
                        out->viewBox = Rect{ nums[0], nums[1], nums[2], nums[3] };
                        hasViewBox = true;
                    }
                }
                if (auto it = attrs.find("width"); it != attrs.end()) {
                    float w = 0.f;
                    if (parseSvgRootLength(it->second, w)) {
                        out->width = w;
                        hasExplicitW = true;
                    }
                }
                if (auto it = attrs.find("height"); it != attrs.end()) {
                    float h = 0.f;
                    if (parseSvgRootLength(it->second, h)) {
                        out->height = h;
                        hasExplicitH = true;
                    }
                }
                if (hasViewBox) {
                    if (!hasExplicitW) out->width = out->viewBox.w;
                    if (!hasExplicitH) out->height = out->viewBox.h;
                } else if (hasExplicitW && hasExplicitH) {
                    out->viewBox = Rect{ 0.f, 0.f, out->width, out->height };
                }
            } else {
                const float sx = attrs.count("x") ? parseFloatStr(attrs["x"], 0.f) : 0.f;
                const float sy = attrs.count("y") ? parseFloatStr(attrs["y"], 0.f) : 0.f;
                if (sx != 0.f || sy != 0.f) {
                    cur.transform = Mat3x2::translate(sx, sy) * cur.transform;
                }
            }
        } else if (out->shapes.size() < kMaxShapes) {
            Path p;
            auto attrFloat = [&](const char* k, float def = 0.f) -> float {
                auto it = attrs.find(k);
                return it != attrs.end() ? parseFloatStr(it->second, def) : def;
            };
            if (tagName == "path") {
                if (auto it = attrs.find("d"); it != attrs.end()) parseSvgPathD(it->second, p);
            } else if (tagName == "rect") {
                const float x = attrFloat("x");
                const float y = attrFloat("y");
                const float w = attrFloat("width");
                const float h = attrFloat("height");
                float rx = attrFloat("rx", -1.f);
                float ry = attrFloat("ry", -1.f);
                if (rx < 0.f && ry >= 0.f) rx = ry;
                if (ry < 0.f && rx >= 0.f) ry = rx;
                const float r = std::clamp(std::max(rx, 0.f), 0.f, std::min(w, h) * 0.5f);
                if (w > 0.f && h > 0.f) p.addRoundRect(Rect{ x, y, w, h }, Corners(r));
            } else if (tagName == "circle") {
                const float cx = attrFloat("cx");
                const float cy = attrFloat("cy");
                const float r = attrFloat("r");
                if (r > 0.f) addEllipseToPath(p, cx, cy, r, r);
            } else if (tagName == "ellipse") {
                const float cx = attrFloat("cx");
                const float cy = attrFloat("cy");
                const float rx = attrFloat("rx");
                const float ry = attrFloat("ry");
                if (rx > 0.f && ry > 0.f) addEllipseToPath(p, cx, cy, rx, ry);
            } else if (tagName == "line") {
                p.moveTo(attrFloat("x1"), attrFloat("y1"));
                p.lineTo(attrFloat("x2"), attrFloat("y2"));
                if (attrs.find("fill") == attrs.end()) cur.hasFill = false;
            } else if (tagName == "polyline" || tagName == "polygon") {
                if (auto it = attrs.find("points"); it != attrs.end()) {
                    const auto nums = parseNumberList(it->second);
                    if (nums.size() >= 4) {
                        p.moveTo(nums[0], nums[1]);
                        for (size_t k = 2; k + 1 < nums.size(); k += 2) p.lineTo(nums[k], nums[k + 1]);
                        if (tagName == "polygon") p.close();
                    }
                }
            }

            if (!p.empty() && (cur.hasFill || (cur.hasStroke && cur.strokeWidth > 0.f))) {
                p.setFillRule(cur.fillRule);
                SvgShape shape;
                shape.path = std::move(p);
                shape.transform = cur.transform;
                shape.hasFill = cur.hasFill;
                shape.fillCurrentColor = cur.fillCurrentColor;
                shape.fillColor = cur.fillColor;
                shape.fillOpacity = cur.fillOpacity;
                shape.fillRule = cur.fillRule;
                shape.hasStroke = cur.hasStroke;
                shape.strokeCurrentColor = cur.strokeCurrentColor;
                shape.strokeColor = cur.strokeColor;
                shape.strokeWidth = cur.strokeWidth;
                shape.strokeOpacity = cur.strokeOpacity;
                shape.opacity = cur.opacity;
                out->shapes.push_back(std::move(shape));
            }
        }

        if (!selfClosing) {
            if (static_cast<int>(stack.size()) < kMaxDepth) {
                stack.push_back(cur);
            } else {
                ++overflowDepth;
            }
        }
    }

    return out->valid();
}

bool SvgDocument::loadFile(const std::wstring& path, SvgDocument* out) {
    if (!out || path.empty()) return false;
    std::error_code ec;
    const std::filesystem::path fp(path);
    const auto sz = std::filesystem::file_size(fp, ec);
    if (ec || sz == 0 || sz > kMaxSvgFileBytes) return false;
    std::ifstream in(fp, std::ios::binary);
    if (!in) return false;
    std::string bytes(static_cast<size_t>(sz), '\0');
    in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!in && in.gcount() <= 0) return false;
    bytes.resize(static_cast<size_t>(in.gcount()));
    return parse(bytes, out);
}

void SvgDocument::paint(Canvas& canvas, const Rect& dst, Color currentColor, bool preserveAspect) const {
    if (!valid() || dst.empty() || viewBox.w <= 0.f || viewBox.h <= 0.f) return;

    float sx = dst.w / viewBox.w;
    float sy = dst.h / viewBox.h;
    float ox = dst.x;
    float oy = dst.y;
    if (preserveAspect) {
        const float k = std::min(sx, sy);
        sx = sy = k;
        ox = dst.x + (dst.w - viewBox.w * k) * 0.5f;
        oy = dst.y + (dst.h - viewBox.h * k) * 0.5f;
    }

    Mat3x2 vbMat{};
    vbMat.m11 = sx;
    vbMat.m22 = sy;
    vbMat.dx = ox - viewBox.x * sx;
    vbMat.dy = oy - viewBox.y * sy;

    canvas.pushClip(dst);
    canvas.pushTransform(vbMat);
    for (const SvgShape& sh : shapes) {
        const bool hasLocalMat = (sh.transform.m11 != 1.f || sh.transform.m12 != 0.f || sh.transform.m21 != 0.f ||
                                  sh.transform.m22 != 1.f || sh.transform.dx != 0.f || sh.transform.dy != 0.f);
        if (hasLocalMat) canvas.pushTransform(sh.transform);

        if (sh.hasFill) {
            const Color base = sh.fillCurrentColor ? currentColor : sh.fillColor;
            const float a = (static_cast<float>(base.a()) / 255.f) * sh.fillOpacity * sh.opacity;
            if (a > 0.004f) {
                if (sh.path.fillRule() == sh.fillRule) {
                    canvas.fillPath(sh.path, base.withAlpha(a));
                } else {
                    Path fillCopy = sh.path;
                    fillCopy.setFillRule(sh.fillRule);
                    canvas.fillPath(fillCopy, base.withAlpha(a));
                }
            }
        }
        if (sh.hasStroke && sh.strokeWidth > 0.f) {
            const Color base = sh.strokeCurrentColor ? currentColor : sh.strokeColor;
            const float a = (static_cast<float>(base.a()) / 255.f) * sh.strokeOpacity * sh.opacity;
            if (a > 0.004f) canvas.strokePath(sh.path, base.withAlpha(a), sh.strokeWidth);
        }

        if (hasLocalMat) canvas.popTransform();
    }
    canvas.popTransform();
    canvas.popClip();
}

}  // namespace el
