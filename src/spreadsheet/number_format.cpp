// Excel 数字与日期时间格式化引擎实现：预编译格式计划、快速 ASCII 宽串转换、条件段/条件色与 1900/1904 亚秒日期。
#include "number_format.h"

#include "utf.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>

namespace el::spreadsheet::detail {
namespace {

constexpr uint32_t kNamedColorRed = 0xFFC00000u;
constexpr uint32_t kNamedColorGreen = 0xFF008000u;
constexpr uint32_t kNamedColorBlue = 0xFF0000FFu;
constexpr uint32_t kNamedColorCyan = 0xFF008B8Bu;
constexpr uint32_t kNamedColorMagenta = 0xFF8B008Bu;
constexpr uint32_t kNamedColorYellow = 0xFFB8860Bu;
constexpr uint32_t kNamedColorBlack = 0xFF000000u;
constexpr uint32_t kNamedColorWhite = 0xFFFFFFFFu;
constexpr double kMaxValidExcelDateSerial = 2958466.0;

// ASCII 快速通道转 std::wstring（数值与日期 95%+ 为纯 ASCII，避免每次走两次系统 MultiByteToWideChar）
std::wstring fastUtf8ToWide(std::string_view s) {
    bool allAscii = true;
    for (unsigned char c : s) {
        if (c >= 0x80u) { allAscii = false; break; }
    }
    if (!allAscii) return el::detail::utf8ToWide(s);
    std::wstring w(s.size(), L'\0');
    for (size_t i = 0; i < s.size(); ++i) w[i] = static_cast<wchar_t>(static_cast<unsigned char>(s[i]));
    return w;
}

bool iequalsAscii(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

std::vector<std::string_view> splitFormatSections(std::string_view code) {
    std::vector<std::string_view> parts;
    bool inQuote = false;
    size_t start = 0;
    for (size_t i = 0; i < code.size(); ++i) {
        const char c = code[i];
        if (c == '\\' && !inQuote) { ++i; continue; }
        if (c == '"') {
            inQuote = !inQuote;
        } else if (c == ';' && !inQuote) {
            parts.push_back(code.substr(start, i - start));
            start = i + 1;
        }
    }
    parts.push_back(code.substr(start));
    return parts;
}

uint32_t parseBracketColor(std::string_view tag) noexcept {
    if (iequalsAscii(tag, "Red")) return kNamedColorRed;
    if (iequalsAscii(tag, "Green")) return kNamedColorGreen;
    if (iequalsAscii(tag, "Blue")) return kNamedColorBlue;
    if (iequalsAscii(tag, "Cyan")) return kNamedColorCyan;
    if (iequalsAscii(tag, "Magenta")) return kNamedColorMagenta;
    if (iequalsAscii(tag, "Yellow")) return kNamedColorYellow;
    if (iequalsAscii(tag, "Black")) return kNamedColorBlack;
    if (iequalsAscii(tag, "White")) return kNamedColorWhite;
    return 0;
}

bool parseBracketCondition(std::string_view tag, CompiledNumFormat::CondOp* op, double* val) noexcept {
    using CondOp = CompiledNumFormat::CondOp;
    size_t skip = 0;
    CondOp parsed = CondOp::None;
    if (tag.starts_with("<=")) { parsed = CondOp::Le; skip = 2; }
    else if (tag.starts_with(">=")) { parsed = CondOp::Ge; skip = 2; }
    else if (tag.starts_with("<>")) { parsed = CondOp::Ne; skip = 2; }
    else if (tag.starts_with("<")) { parsed = CondOp::Lt; skip = 1; }
    else if (tag.starts_with(">")) { parsed = CondOp::Gt; skip = 1; }
    else if (tag.starts_with("=")) { parsed = CondOp::Eq; skip = 1; }
    else return false;

    const std::string_view num = tag.substr(skip);
    double v = 0.0;
    const auto [ptr, ec] = std::from_chars(num.data(), num.data() + num.size(), v);
    if (ec != std::errc{} || ptr != num.data() + num.size()) return false;
    *op = parsed;
    *val = v;
    return true;
}

struct RawCleaned {
    std::string body;
    uint32_t colorArgb = 0;
    CompiledNumFormat::CondOp condOp = CompiledNumFormat::CondOp::None;
    double condVal = 0.0;
    bool elapsedHour = false;
    bool elapsedMin = false;
    bool elapsedSec = false;
};

RawCleaned cleanRawSection(std::string_view sec) {
    RawCleaned out;
    out.body.reserve(sec.size());
    bool inQuote = false;
    for (size_t i = 0; i < sec.size(); ++i) {
        const char c = sec[i];
        if (c == '\\' && !inQuote) {
            out.body.push_back(c);
            if (i + 1 < sec.size()) out.body.push_back(sec[++i]);
            continue;
        }
        if (c == '"') { inQuote = !inQuote; out.body.push_back(c); continue; }
        if (!inQuote && c == '[') {
            const size_t close = sec.find(']', i + 1);
            if (close != std::string_view::npos) {
                const std::string_view tag = sec.substr(i + 1, close - i - 1);
                if (!tag.empty() && tag[0] == '$') {
                    const size_t dash = tag.find('-', 1);
                    const std::string_view sym =
                        (dash == std::string_view::npos) ? tag.substr(1) : tag.substr(1, dash - 1);
                    if (!sym.empty()) {
                        out.body.push_back('"');
                        out.body.append(sym);
                        out.body.push_back('"');
                    }
                } else if (iequalsAscii(tag, "h") || iequalsAscii(tag, "hh")) {
                    out.elapsedHour = true;
                    out.body.append(tag);
                } else if (iequalsAscii(tag, "m") || iequalsAscii(tag, "mm")) {
                    out.elapsedMin = true;
                    out.body.append(tag);
                } else if (iequalsAscii(tag, "s") || iequalsAscii(tag, "ss")) {
                    out.elapsedSec = true;
                    out.body.append(tag);
                } else if (const uint32_t col = parseBracketColor(tag); col != 0) {
                    out.colorArgb = col;
                } else {
                    parseBracketCondition(tag, &out.condOp, &out.condVal);
                }
                i = close;
                continue;
            }
        }
        out.body.push_back(c);
    }
    return out;
}

bool sectionLooksLikeDate(std::string_view body) noexcept {
    bool inQuote = false;
    bool hasDateTok = false;
    bool hasNumPlaceholder = false;
    bool afterSecDot = false;
    for (size_t i = 0; i < body.size(); ++i) {
        const char c = body[i];
        if (c == '\\' && !inQuote) { ++i; continue; }
        if (c == '"') { inQuote = !inQuote; continue; }
        if (inQuote) continue;
        if (c == '_' || c == '*') { ++i; continue; }
        const char lc = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (lc == 's') {
            hasDateTok = true;
            afterSecDot = false;
            if (i + 1 < body.size() && body[i + 1] == '.') { afterSecDot = true; ++i; }
            continue;
        }
        if (afterSecDot && c == '0') continue;
        afterSecDot = false;
        if (lc == 'y' || lc == 'm' || lc == 'd' || lc == 'h') hasDateTok = true;
        else if (c == '#' || c == '0') hasNumPlaceholder = true;
    }
    return hasDateTok && !hasNumPlaceholder;
}

char peekNextDateToken(std::string_view fmt, size_t from) noexcept {
    bool inQuote = false;
    for (size_t i = from; i < fmt.size(); ++i) {
        const char c = fmt[i];
        if (c == '\\' && !inQuote) { ++i; continue; }
        if (c == '"') { inQuote = !inQuote; continue; }
        if (inQuote) continue;
        if (c == '_' || c == '*') { ++i; continue; }
        const char lc = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (lc == 'y' || lc == 'm' || lc == 'd' || lc == 'h' || lc == 's') return lc;
    }
    return 0;
}

struct CivilDate {
    int year = 1900;
    int month = 1;
    int day = 1;
    int weekday = 0;
};

CivilDate civilFromDays(int64_t z) noexcept {
    const int64_t z0 = z + 719468;
    const int64_t era = (z0 >= 0 ? z0 : z0 - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z0 - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int y = static_cast<int>(yoe) + static_cast<int>(era) * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp + (mp < 10 ? 3 : -9);
    y += (m <= 2);
    const int wd = static_cast<int>((z >= -4 ? (z + 4) % 7 : (z + 5) % 7 + 6));
    return CivilDate{ y, static_cast<int>(m), static_cast<int>(d), wd };
}

void appendIntFast(std::string& dst, int64_t v, int minWidth) {
    char tmp[32];
    const auto [ptr, ec] = std::to_chars(tmp, tmp + sizeof(tmp), v);
    const int len = (ec == std::errc{}) ? static_cast<int>(ptr - tmp) : 0;
    if (len < minWidth) dst.append(static_cast<size_t>(minWidth - len), '0');
    dst.append(tmp, static_cast<size_t>(len));
}

std::string formatGeneralNumber(double value) {
    if (!std::isfinite(value)) return "";
    if (std::fabs(value) < 1e-15) value = 0.0;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.12g", value);
    return std::string(buf);
}

void compileDateSection(const RawCleaned& raw, CompiledNumFormat::CompiledSection& sec) {
    using DK = CompiledNumFormat::DateTokKind;
    using DT = CompiledNumFormat::DateToken;
    sec.isDate = true;

    const std::string_view fmt = raw.body;
    bool inQuote = false;
    bool prevWasHour = false;
    auto pushLit = [&](char ch) {
        if (!sec.dateTokens.empty() && sec.dateTokens.back().kind == DK::Literal) {
            sec.dateTokens.back().literal.push_back(ch);
        } else {
            DT t;
            t.kind = DK::Literal;
            t.literal.push_back(ch);
            sec.dateTokens.push_back(std::move(t));
        }
    };

    for (size_t i = 0; i < fmt.size();) {
        const char c = fmt[i];
        if (c == '\\' && !inQuote) {
            if (i + 1 < fmt.size()) pushLit(fmt[i + 1]);
            i += 2;
            continue;
        }
        if (c == '"') { inQuote = !inQuote; ++i; continue; }
        if (inQuote) { pushLit(c); ++i; continue; }
        if (c == '_' || c == '*') { i += 2; continue; }

        if (i + 4 < fmt.size() && iequalsAscii(fmt.substr(i, 5), "am/pm")) {
            sec.use12h = true;
            sec.dateTokens.push_back(DT{ DK::AmPm, {}, 0 });
            i += 5;
            prevWasHour = false;
            continue;
        }
        if (i + 2 < fmt.size() && iequalsAscii(fmt.substr(i, 3), "a/p")) {
            sec.use12h = true;
            sec.dateTokens.push_back(DT{ DK::AP, {}, 0 });
            i += 3;
            prevWasHour = false;
            continue;
        }

        const char lc = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (lc == 'y' || lc == 'm' || lc == 'd' || lc == 'h' || lc == 's') {
            size_t j = i;
            while (j < fmt.size() &&
                   static_cast<char>(std::tolower(static_cast<unsigned char>(fmt[j]))) == lc) {
                ++j;
            }
            const int cnt = static_cast<int>(j - i);
            if (lc == 'y') {
                sec.dateTokens.push_back(DT{ cnt <= 2 ? DK::Year2 : DK::Year4, {}, 0 });
                prevWasHour = false;
            } else if (lc == 'd') {
                const DK dk = (cnt == 1) ? DK::DayNum : (cnt == 2 ? DK::DayPad2 : (cnt == 3 ? DK::WeekShort : DK::WeekFull));
                sec.dateTokens.push_back(DT{ dk, {}, 0 });
                prevWasHour = false;
            } else if (lc == 'h') {
                if (raw.elapsedHour) sec.dateTokens.push_back(DT{ DK::ElapsedHour, {}, cnt >= 2 ? 2 : 1 });
                else sec.dateTokens.push_back(DT{ cnt >= 2 ? DK::HourPad2 : DK::HourNum, {}, 0 });
                prevWasHour = true;
            } else if (lc == 's') {
                if (raw.elapsedSec) sec.dateTokens.push_back(DT{ DK::ElapsedSec, {}, cnt >= 2 ? 2 : 1 });
                else sec.dateTokens.push_back(DT{ cnt >= 2 ? DK::SecPad2 : DK::SecNum, {}, 0 });
                if (j < fmt.size() && fmt[j] == '.') {
                    size_t z = j + 1;
                    while (z < fmt.size() && fmt[z] == '0') ++z;
                    const int digits = std::min(static_cast<int>(z - (j + 1)), 3);
                    if (digits > 0) {
                        sec.subSecDigits = std::max(sec.subSecDigits, digits);
                        sec.dateTokens.push_back(DT{ DK::SubSec, {}, digits });
                        j = z;
                    }
                }
                prevWasHour = false;
            } else if (lc == 'm') {
                const bool isMinute = prevWasHour || raw.elapsedMin || (peekNextDateToken(fmt, j) == 's');
                if (isMinute) {
                    if (raw.elapsedMin) sec.dateTokens.push_back(DT{ DK::ElapsedMin, {}, cnt >= 2 ? 2 : 1 });
                    else sec.dateTokens.push_back(DT{ cnt >= 2 ? DK::MinPad2 : DK::MinNum, {}, 0 });
                } else {
                    const DK dk = (cnt == 1) ? DK::MonthNum
                                             : (cnt == 2 ? DK::MonthPad2 : (cnt == 3 ? DK::MonthShort : DK::MonthFull));
                    sec.dateTokens.push_back(DT{ dk, {}, 0 });
                }
                prevWasHour = false;
            }
            i = j;
            continue;
        }
        pushLit(c);
        ++i;
    }
}

void compileNumericSection(std::string_view fmt, CompiledNumFormat::CompiledSection& sec) {
    if (iequalsAscii(fmt, "General") || fmt.empty() || fmt == "@") {
        sec.isGeneral = true;
        return;
    }
    bool inDot = false;
    bool inExp = false;
    bool inQuote = false;
    int percentCount = 0;
    int scaleCommas = 0;

    for (size_t i = 0; i < fmt.size(); ++i) {
        const char c = fmt[i];
        if (c == '\\' && !inQuote) {
            if (i + 1 < fmt.size()) (sec.hasNum ? sec.suffix : sec.prefix).push_back(fmt[++i]);
            continue;
        }
        if (c == '"') { inQuote = !inQuote; continue; }
        if (inQuote) { (sec.hasNum ? sec.suffix : sec.prefix).push_back(c); continue; }
        if (c == '_' || c == '*') { ++i; continue; }
        if (c == '@') { sec.isAtText = true; continue; }
        if (c == '0' || c == '#' || c == '?') {
            sec.hasNum = true;
            if (!inExp) {
                if (inDot) {
                    if (c == '0') ++sec.reqFracDigits;
                    else ++sec.optFracDigits;
                } else if (c == '0') {
                    ++sec.minIntDigits;
                }
            }
            continue;
        }
        if (c == '.' && !inDot && !inExp) { sec.hasNum = true; inDot = true; continue; }
        if (c == ',' && sec.hasNum && !inDot && !inExp) {
            bool moreDigits = false;
            for (size_t k = i + 1; k < fmt.size(); ++k) {
                if (fmt[k] == '0' || fmt[k] == '#' || fmt[k] == '?') { moreDigits = true; break; }
                if (fmt[k] != ',') break;
            }
            if (moreDigits) sec.hasGrouping = true;
            else ++scaleCommas;
            continue;
        }
        if ((c == 'E' || c == 'e') && sec.hasNum && !inExp && i + 1 < fmt.size() &&
            (fmt[i + 1] == '+' || fmt[i + 1] == '-')) {
            sec.hasSci = true;
            inExp = true;
            ++i;
            continue;
        }
        if (c == '%') {
            ++percentCount;
            (sec.hasNum ? sec.suffix : sec.prefix).push_back('%');
            continue;
        }
        if (!inExp) (sec.hasNum ? sec.suffix : sec.prefix).push_back(c);
    }

    double f = 1.0;
    for (int i = 0; i < percentCount; ++i) f *= 100.0;
    for (int i = 0; i < scaleCommas; ++i) f /= 1000.0;
    sec.multFactor = f;
}

bool executeDateSection(double serial, const CompiledNumFormat::CompiledSection& sec,
                        bool date1904, std::string* outText) {
    using DK = CompiledNumFormat::DateTokKind;
    if (!std::isfinite(serial) || serial < 0.0 || serial >= kMaxValidExcelDateSerial) {
        *outText = formatGeneralNumber(serial);
        return false;
    }

    const int64_t subScale =
        (sec.subSecDigits == 0) ? 1 : (sec.subSecDigits == 1 ? 10 : (sec.subSecDigits == 2 ? 100 : 1000));
    const int64_t totalTicks = static_cast<int64_t>(std::llround(serial * 86400.0 * static_cast<double>(subScale)));
    const int64_t totalSecs = totalTicks / subScale;
    const int64_t subSecVal = totalTicks % subScale;
    const int64_t wholeDays = totalSecs / 86400;
    const int64_t daySec = totalSecs % 86400;
    const int hour24 = static_cast<int>(daySec / 3600);
    const int minute = static_cast<int>((daySec % 3600) / 60);
    const int second = static_cast<int>(daySec % 60);

    CivilDate cd;
    if (date1904) {
        cd = civilFromDays(daysFromCivil(1904, 1, 1) + wholeDays);
    } else if (wholeDays == 60) {
        cd = CivilDate{ 1900, 2, 29, 3 };
    } else {
        const int64_t adj = (wholeDays > 60) ? (wholeDays - 1) : wholeDays;
        cd = civilFromDays(daysFromCivil(1899, 12, 31) + adj);
    }

    static constexpr const char* kMonthShort[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    static constexpr const char* kMonthFull[12] = {
        "January", "February", "March", "April", "May", "June",
        "July", "August", "September", "October", "November", "December"
    };
    static constexpr const char* kWeekShort[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    static constexpr const char* kWeekFull[7] = {
        "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"
    };

    outText->clear();
    outText->reserve(32);
    for (const auto& t : sec.dateTokens) {
        switch (t.kind) {
            case DK::Literal: outText->append(t.literal); break;
            case DK::Year2: appendIntFast(*outText, cd.year % 100, 2); break;
            case DK::Year4: appendIntFast(*outText, cd.year, 4); break;
            case DK::MonthNum: appendIntFast(*outText, cd.month, 1); break;
            case DK::MonthPad2: appendIntFast(*outText, cd.month, 2); break;
            case DK::MonthShort: outText->append(kMonthShort[std::clamp(cd.month - 1, 0, 11)]); break;
            case DK::MonthFull: outText->append(kMonthFull[std::clamp(cd.month - 1, 0, 11)]); break;
            case DK::DayNum: appendIntFast(*outText, cd.day, 1); break;
            case DK::DayPad2: appendIntFast(*outText, cd.day, 2); break;
            case DK::WeekShort: outText->append(kWeekShort[std::clamp(cd.weekday, 0, 6)]); break;
            case DK::WeekFull: outText->append(kWeekFull[std::clamp(cd.weekday, 0, 6)]); break;
            case DK::HourNum:
            case DK::HourPad2: {
                int h = hour24;
                if (sec.use12h) { h = hour24 % 12; if (h == 0) h = 12; }
                appendIntFast(*outText, h, t.kind == DK::HourPad2 ? 2 : 1);
                break;
            }
            case DK::ElapsedHour: appendIntFast(*outText, totalSecs / 3600, t.arg); break;
            case DK::MinNum: appendIntFast(*outText, minute, 1); break;
            case DK::MinPad2: appendIntFast(*outText, minute, 2); break;
            case DK::ElapsedMin: appendIntFast(*outText, totalSecs / 60, t.arg); break;
            case DK::SecNum: appendIntFast(*outText, second, 1); break;
            case DK::SecPad2: appendIntFast(*outText, second, 2); break;
            case DK::ElapsedSec: appendIntFast(*outText, totalSecs, t.arg); break;
            case DK::SubSec: {
                int64_t scaled = subSecVal;
                for (int k = sec.subSecDigits; k > t.arg; --k) scaled /= 10;
                outText->push_back('.');
                appendIntFast(*outText, scaled, t.arg);
                break;
            }
            case DK::AmPm: outText->append(hour24 >= 12 ? "PM" : "AM"); break;
            case DK::AP: outText->push_back(hour24 >= 12 ? 'P' : 'A'); break;
        }
    }
    return true;
}

std::string executeNumericSection(double value, const CompiledNumFormat::CompiledSection& sec, bool negNeedsSign) {
    if (!std::isfinite(value)) return "";
    if (sec.isGeneral) return formatGeneralNumber(negNeedsSign ? -value : value);
    if (!sec.hasNum) {
        if (sec.isAtText) return sec.prefix + formatGeneralNumber(negNeedsSign ? -value : value) + sec.suffix;
        return sec.prefix + sec.suffix;
    }

    const double v = std::fabs(value) * sec.multFactor;
    char numBuf[128];
    const char* intBeg = numBuf;
    const char* intEnd = numBuf;
    const char* fracBeg = numBuf;
    const char* fracEnd = numBuf;
    bool isSciOut = false;
    int sciLen = 0;

    if (sec.hasSci || v >= 1e15) {
        const int prec = std::clamp(sec.reqFracDigits + sec.optFracDigits, 0, 12);
        sciLen = std::snprintf(numBuf, sizeof(numBuf), "%.*E", prec, v);
        isSciOut = true;
    } else {
        const int maxFrac = std::clamp(sec.reqFracDigits + sec.optFracDigits, 0, 12);
        const auto [ptr, ec] = std::to_chars(numBuf, numBuf + sizeof(numBuf), v, std::chars_format::fixed, maxFrac);
        const char* end = (ec == std::errc{}) ? ptr : numBuf;
        const char* dot = numBuf;
        while (dot < end && *dot != '.') ++dot;
        intBeg = numBuf;
        intEnd = dot;
        if (dot < end) {
            fracBeg = dot + 1;
            fracEnd = end;
            while (static_cast<int>(fracEnd - fracBeg) > sec.reqFracDigits && fracEnd > fracBeg && fracEnd[-1] == '0') {
                --fracEnd;
            }
        }
    }

    bool roundedIsZero = false;
    if (isSciOut) {
        roundedIsZero = (v == 0.0);
    } else {
        roundedIsZero = true;
        for (const char* p = intBeg; p < intEnd; ++p) {
            if (*p != '0') { roundedIsZero = false; break; }
        }
        if (roundedIsZero) {
            for (const char* p = fracBeg; p < fracEnd; ++p) {
                if (*p != '0') { roundedIsZero = false; break; }
            }
        }
    }

    std::string out;
    out.reserve(sec.prefix.size() + sec.suffix.size() + 32u);
    if (negNeedsSign && !roundedIsZero) out.push_back('-');
    out.append(sec.prefix);
    if (isSciOut) {
        out.append(numBuf, static_cast<size_t>(std::max(0, sciLen)));
    } else {
        const int intLen = static_cast<int>(intEnd - intBeg);
        const bool suppressZeroInt = (sec.minIntDigits == 0 && intLen == 1 && intBeg[0] == '0');
        if (!suppressZeroInt) {
            const int padZeros = std::max(0, sec.minIntDigits - intLen);
            const int totalInt = padZeros + intLen;
            if (sec.hasGrouping && totalInt > 3) {
                const int rem = totalInt % 3;
                for (int idx = 0; idx < totalInt; ++idx) {
                    if (idx > 0 && idx >= rem && ((idx - rem) % 3 == 0)) out.push_back(',');
                    out.push_back(idx < padZeros ? '0' : intBeg[idx - padZeros]);
                }
            } else {
                if (padZeros > 0) out.append(static_cast<size_t>(padZeros), '0');
                out.append(intBeg, static_cast<size_t>(intLen));
            }
        }
        if (fracEnd > fracBeg) {
            out.push_back('.');
            out.append(fracBeg, static_cast<size_t>(fracEnd - fracBeg));
        }
    }
    out.append(sec.suffix);
    return out;
}

}  // namespace

int64_t daysFromCivil(int y, unsigned m, unsigned d) noexcept {
    y -= (m <= 2);
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return static_cast<int64_t>(era) * 146097 + static_cast<int64_t>(doe) - 719468;
}

bool CompiledNumFormat::CompiledSection::matchesCond(double v) const noexcept {
    switch (condOp) {
        case CondOp::Lt: return v < condVal;
        case CondOp::Le: return v <= condVal;
        case CondOp::Gt: return v > condVal;
        case CondOp::Ge: return v >= condVal;
        case CondOp::Eq: return std::fabs(v - condVal) < 1e-12;
        case CondOp::Ne: return std::fabs(v - condVal) >= 1e-12;
        case CondOp::None: return true;
    }
    return true;
}

std::string_view builtinNumberFormat(int numFmtId) noexcept {
    switch (numFmtId) {
        case 0: return "General";
        case 1: return "0";
        case 2: return "0.00";
        case 3: return "#,##0";
        case 4: return "#,##0.00";
        case 9: return "0%";
        case 10: return "0.00%";
        case 11: return "0.00E+00";
        case 14: return "yyyy-mm-dd";
        case 15: return "d-mmm-yy";
        case 16: return "d-mmm";
        case 17: return "mmm-yy";
        case 18: return "h:mm AM/PM";
        case 19: return "h:mm:ss AM/PM";
        case 20: return "h:mm";
        case 21: return "h:mm:ss";
        case 22: return "yyyy-mm-dd h:mm";
        case 27: case 36: case 50: case 57: return "yyyy\"年\"m\"月\"";
        case 28: case 29: case 31: case 51: case 54: case 58: return "yyyy\"年\"m\"月\"d\"日\"";
        case 30: case 52: case 53: return "yyyy/m/d";
        case 32: case 55: return "h\"时\"mm\"分\"";
        case 33: case 56: return "h\"时\"mm\"分\"ss\"秒\"";
        case 37: return "#,##0;(#,##0)";
        case 38: return "#,##0;[Red](#,##0)";
        case 39: return "#,##0.00;(#,##0.00)";
        case 40: return "#,##0.00;[Red](#,##0.00)";
        case 45: return "mm:ss";
        case 46: return "[h]:mm:ss";
        case 47: return "mm:ss.0";
        case 48: return "##0.0E+0";
        case 49: return "@";
        default: return {};
    }
}

CompiledNumFormat compileNumberFormat(int numFmtId, std::string_view customCode) {
    CompiledNumFormat plan;
    std::string_view code = customCode.empty() ? builtinNumberFormat(numFmtId) : customCode;
    if (code.empty() || iequalsAscii(code, "General")) {
        plan.isGeneral = true;
        return plan;
    }

    const auto parts = splitFormatSections(code);
    if (parts.empty()) {
        plan.isGeneral = true;
        return plan;
    }

    plan.isGeneral = false;
    plan.sections.reserve(parts.size());
    for (std::string_view p : parts) {
        const RawCleaned raw = cleanRawSection(p);
        CompiledNumFormat::CompiledSection sec;
        sec.colorArgb = raw.colorArgb;
        sec.condOp = raw.condOp;
        sec.condVal = raw.condVal;
        if (sec.condOp != CompiledNumFormat::CondOp::None) plan.anyCond = true;
        if (sectionLooksLikeDate(raw.body)) compileDateSection(raw, sec);
        else compileNumericSection(raw.body, sec);
        plan.sections.push_back(std::move(sec));
    }
    return plan;
}

FormattedNumber applyCompiledNumberFormat(double value, const CompiledNumFormat& plan, bool date1904) {
    FormattedNumber res;
    if (plan.isGeneral || plan.sections.empty()) {
        res.text = fastUtf8ToWide(formatGeneralNumber(value));
        return res;
    }

    const CompiledNumFormat::CompiledSection* chosen = &plan.sections[0];
    bool negNeedsSign = (value < 0.0);
    if (plan.anyCond) {
        chosen = nullptr;
        for (const auto& sec : plan.sections) {
            if (sec.condOp != CompiledNumFormat::CondOp::None) {
                if (sec.matchesCond(value)) {
                    chosen = &sec;
                    // 显式匹配 [<0] 等条件负数段若含括号或自定义前缀不额外重复加 '-'，普通数字模板仍保留负号
                    const bool hasExplicitNegMarker =
                        (sec.prefix.find('(') != std::string::npos || sec.prefix.find('-') != std::string::npos);
                    negNeedsSign = (value < 0.0 && !hasExplicitNegMarker);
                    break;
                }
            } else if (!chosen) {
                chosen = &sec;
            }
        }
        if (!chosen) chosen = &plan.sections.back();
    } else {
        if (value < 0.0 && plan.sections.size() >= 2u) {
            chosen = &plan.sections[1];
            negNeedsSign = false;
        } else if (std::fabs(value) < 1e-15 && plan.sections.size() >= 3u) {
            chosen = &plan.sections[2];
            negNeedsSign = false;
        }
    }

    res.overrideFgArgb = chosen->colorArgb;
    if (chosen->isDate) {
        std::string formatted;
        res.isDate = executeDateSection(value, *chosen, date1904, &formatted);
        res.text = fastUtf8ToWide(formatted);
        return res;
    }
    res.text = fastUtf8ToWide(executeNumericSection(value, *chosen, negNeedsSign));
    return res;
}

FormattedNumber formatExcelNumber(double value,
                                  int numFmtId,
                                  std::string_view customCode,
                                  bool date1904) {
    const CompiledNumFormat plan = compileNumberFormat(numFmtId, customCode);
    return applyCompiledNumberFormat(value, plan, date1904);
}

const CompiledNumFormat& NumberFormatCache::get(int numFmtId, std::string_view customCode) {
    auto [it, inserted] = cache_.try_emplace(numFmtId);
    if (inserted) it->second = compileNumberFormat(numFmtId, customCode);
    return it->second;
}

}  // namespace el::spreadsheet::detail
