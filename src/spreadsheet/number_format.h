// Excel 内置 numFmtId 与自定义 formatCode 数字/日期/时间/条件色格式化引擎（支持预编译格式计划缓存）。
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace el::spreadsheet::detail {

struct FormattedNumber {
    std::wstring text;
    uint32_t overrideFgArgb = 0;  // 如 [Red] 产生的条件前景色，0 表示不覆写
    bool isDate = false;
};

// 公历日期转距 1970-01-01 天数（供 number_format 与 ISO 日期解析共用）
int64_t daysFromCivil(int y, unsigned m, unsigned d) noexcept;

// 返回内置 numFmtId 对应的标准格式串（无对应内置定义返回空）
std::string_view builtinNumberFormat(int numFmtId) noexcept;

// 预编译格式计划（按工作簿内 numFmtId 缓存，避免百万格重复拆分与解析格式串）
struct CompiledNumFormat {
    enum class CondOp : uint8_t { None = 0, Lt, Le, Gt, Ge, Eq, Ne };
    enum class DateTokKind : uint8_t {
        Literal = 0, Year2, Year4, MonthNum, MonthPad2, MonthShort, MonthFull,
        DayNum, DayPad2, WeekShort, WeekFull, HourNum, HourPad2, ElapsedHour,
        MinNum, MinPad2, ElapsedMin, SecNum, SecPad2, ElapsedSec, SubSec, AmPm, AP
    };
    struct DateToken {
        DateTokKind kind = DateTokKind::Literal;
        std::string literal;
        int arg = 0;  // SubSec 精度位数或最小宽度
    };
    struct CompiledSection {
        uint32_t colorArgb = 0;
        CondOp condOp = CondOp::None;
        double condVal = 0.0;
        bool isGeneral = false;
        bool isDate = false;
        bool isAtText = false;
        bool hasNum = false;
        // 数值段预编译参数
        std::string prefix;
        std::string suffix;
        bool hasGrouping = false;
        bool hasSci = false;
        double multFactor = 1.0;  // 预先合并 % (×100) 与尾缩放逗号 (÷1000)
        int minIntDigits = 0;
        int reqFracDigits = 0;
        int optFracDigits = 0;
        // 日期段预编译参数
        bool use12h = false;
        int subSecDigits = 0;
        std::vector<DateToken> dateTokens;

        bool matchesCond(double v) const noexcept;
    };

    bool isGeneral = true;
    bool anyCond = false;
    std::vector<CompiledSection> sections;
};

CompiledNumFormat compileNumberFormat(int numFmtId, std::string_view customCode);

FormattedNumber applyCompiledNumberFormat(double value, const CompiledNumFormat& plan, bool date1904);

// 便捷单次调用入口（单元测试与独立格式化使用）
FormattedNumber formatExcelNumber(double value,
                                  int numFmtId,
                                  std::string_view customCode,
                                  bool date1904);

// 工作簿级格式计划缓存
class NumberFormatCache {
public:
    const CompiledNumFormat& get(int numFmtId, std::string_view customCode);

private:
    std::unordered_map<int, CompiledNumFormat> cache_;
};

}  // namespace el::spreadsheet::detail
