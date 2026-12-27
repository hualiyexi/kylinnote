#!/usr/bin/env node
// Generate src/domain/ChineseHolidaysGenerated.h from web/src/holidays.ts.
// Usage:
//   node web/scripts/generate-holiday-cpp.mjs           # write the header
//   node web/scripts/generate-holiday-cpp.mjs --check   # fail if out of date
import { readFileSync, writeFileSync } from 'node:fs'
import { dirname, resolve } from 'node:path'
import { fileURLToPath, pathToFileURL } from 'node:url'

const scriptDir = dirname(fileURLToPath(import.meta.url))
const repoRoot = resolve(scriptDir, '..', '..')
const sourceUrl = pathToFileURL(resolve(scriptDir, '..', 'src', 'holidays.ts')).href
const target = resolve(repoRoot, 'src', 'domain', 'ChineseHolidaysGenerated.h')

const { HOLIDAY_RANGES, WORKDAYS, COVERED_YEARS } = await import(sourceUrl)

function parts(day) {
  const [year, month, date] = day.split('-').map(Number)
  return { year, month, date }
}

function render() {
  const years = [...COVERED_YEARS].map(String).join(', ')
  const ranges = HOLIDAY_RANGES.map(([start, end]) => {
    const a = parts(start)
    const b = parts(end)
    return `    {${a.year}, ${a.month}, ${a.date}, ${b.year}, ${b.month}, ${b.date}}`
  }).join(',\n')
  const workdays = WORKDAYS.map(day => {
    const d = parts(day)
    return `    {${d.year}, ${d.month}, ${d.date}}`
  }).join(',\n')
  return `// Generated from web/src/holidays.ts by web/scripts/generate-holiday-cpp.mjs.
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

static const int kCoveredYears[] = {${years}};
static const int kCoveredYearCount = ${COVERED_YEARS.length};

static const Range kHolidayRanges[] = {
${ranges}
};
static const int kHolidayRangeCount = ${HOLIDAY_RANGES.length};

static const Day kWorkdays[] = {
${workdays}
};
static const int kWorkdayCount = ${WORKDAYS.length};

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
`
}

const output = render()
if (process.argv.includes('--check')) {
  let current = ''
  try {
    current = readFileSync(target, 'utf8')
  } catch {
    console.error(`Missing ${target}; run node web/scripts/generate-holiday-cpp.mjs`)
    process.exit(1)
  }
  if (current.replace(/\r\n/g, '\n') !== output) {
    console.error('src/domain/ChineseHolidaysGenerated.h is out of date; run node web/scripts/generate-holiday-cpp.mjs')
    process.exit(1)
  }
} else {
  writeFileSync(target, output, 'utf8')
  console.log(`Wrote ${target}`)
}
