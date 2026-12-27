// Generated from web/src/holidays.ts by web/scripts/generate-holiday-cpp.mjs.
// Do not edit by hand; run the generator and its --check test after changing notices.

#ifndef KYLINLIST_CHINESE_HOLIDAYS_GENERATED_H
#define KYLINLIST_CHINESE_HOLIDAYS_GENERATED_H

#include <QDate>

namespace kl {

enum class HolidayCoverage { Holiday, Workday, Ordinary, Unknown };

namespace chineseholidays {

struct Range {
    int startYear;
    int startMonth;
    int startDay;
    int endYear;
    int endMonth;
    int endDay;
};

struct Day {
    int year;
    int month;
    int day;
};

static const int kCoveredYears[] = {2026, 2027};
static const int kCoveredYearCount = 2;

static const Range kHolidayRanges[] = {
    {2026, 1, 1, 2026, 1, 3},
    {2026, 2, 15, 2026, 2, 23},
    {2026, 4, 4, 2026, 4, 6},
    {2026, 5, 1, 2026, 5, 5},
    {2026, 6, 19, 2026, 6, 21},
    {2026, 9, 25, 2026, 9, 27},
    {2026, 10, 1, 2026, 10, 7},
    {2027, 1, 1, 2027, 1, 3},
    {2027, 2, 5, 2027, 2, 13},
    {2027, 4, 3, 2027, 4, 5},
    {2027, 5, 1, 2027, 5, 5},
    {2027, 6, 9, 2027, 6, 9},
    {2027, 9, 15, 2027, 9, 15},
    {2027, 10, 1, 2027, 10, 7}
};
static const int kHolidayRangeCount = 14;

static const Day kWorkdays[] = {
    {2026, 1, 4},
    {2026, 2, 14},
    {2026, 2, 28},
    {2026, 5, 9},
    {2026, 9, 20},
    {2026, 10, 10},
    {2027, 1, 31},
    {2027, 2, 14},
    {2027, 5, 8},
    {2027, 9, 26},
    {2027, 10, 9}
};
static const int kWorkdayCount = 11;

}  // namespace chineseholidays

inline bool chineseHolidayCoveredYear(int year)
{
    for (int i = 0; i < chineseholidays::kCoveredYearCount; ++i)
        if (chineseholidays::kCoveredYears[i] == year) return true;
    return false;
}

// 'holiday' on a notice day off, 'workday' on a make-up working day (including
// a weekend day), 'ordinary' on any other day of a covered year, and 'unknown'
// outside the checked-in notices. Unknown must not be treated as ordinary.
inline HolidayCoverage chineseHolidayCoverage(const QDate &date)
{
    if (!date.isValid() || !chineseHolidayCoveredYear(date.year()))
        return HolidayCoverage::Unknown;
    for (int i = 0; i < chineseholidays::kHolidayRangeCount; ++i) {
        const chineseholidays::Range &range = chineseholidays::kHolidayRanges[i];
        const QDate start(range.startYear, range.startMonth, range.startDay);
        const QDate end(range.endYear, range.endMonth, range.endDay);
        if (date >= start && date <= end) return HolidayCoverage::Holiday;
    }
    for (int i = 0; i < chineseholidays::kWorkdayCount; ++i) {
        const chineseholidays::Day &day = chineseholidays::kWorkdays[i];
        if (date == QDate(day.year, day.month, day.day)) return HolidayCoverage::Workday;
    }
    return HolidayCoverage::Ordinary;
}

}  // namespace kl

#endif  // KYLINLIST_CHINESE_HOLIDAYS_GENERATED_H
