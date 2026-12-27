// Statutory holidays of China: the days off and the weekend days worked in
// exchange, exactly as the State Council notices schedule them. The table is
// checked in and never fetched at runtime; a new year needs a new notice and a
// new row here.
//
//   2026  国办发明电〔2025〕7号  https://www.gov.cn/zhengce/zhengceku/202511/content_7047091.htm
//   2027  国办发明电〔2026〕10号  https://www.gov.cn/zhengce/content/202611/content_7085101.htm
//
// Only what a notice says counts: lunar festivals without a notice (元宵, 七夕,
// 重阳), ordinary weekends and every day outside the listed years are not
// holidays. A covered year's remaining days are ordinary; a year without a
// notice is unknown rather than ordinary.

export type HolidayKind = 'holiday' | 'workday' | ''
export type HolidayCoverage = 'holiday' | 'workday' | 'ordinary' | 'unknown'

// Closed YYYY-MM-DD ranges, one per festival.
export const HOLIDAY_RANGES: readonly (readonly [string, string])[] = [
  ['2026-01-01', '2026-01-03'], // 元旦
  ['2026-02-15', '2026-02-23'], // 春节
  ['2026-04-04', '2026-04-06'], // 清明
  ['2026-05-01', '2026-05-05'], // 劳动节
  ['2026-06-19', '2026-06-21'], // 端午
  ['2026-09-25', '2026-09-27'], // 中秋
  ['2026-10-01', '2026-10-07'], // 国庆
  ['2027-01-01', '2027-01-03'], // 元旦
  ['2027-02-05', '2027-02-13'], // 春节
  ['2027-04-03', '2027-04-05'], // 清明
  ['2027-05-01', '2027-05-05'], // 劳动节
  ['2027-06-09', '2027-06-09'], // 端午
  ['2027-09-15', '2027-09-15'], // 中秋
  ['2027-10-01', '2027-10-07'], // 国庆
]

// Weekend days that are worked to pay for the longer breaks (调休上班).
export const WORKDAYS: readonly string[] = [
  '2026-01-04', '2026-02-14', '2026-02-28', '2026-05-09', '2026-09-20', '2026-10-10',
  '2027-01-31', '2027-02-14', '2027-05-08', '2027-09-26', '2027-10-09',
]

export const COVERED_YEARS: readonly number[] = [2026, 2027]

const DAY_MS = 86400000
const DAY_PATTERN = /^\d{4}-\d{2}-\d{2}$/

function isRealDay(day: unknown): day is string {
  if (typeof day !== 'string' || !DAY_PATTERN.test(day)) return false
  const ms = Date.parse(day)
  return !Number.isNaN(ms) && new Date(ms).toISOString().slice(0, 10) === day
}

function buildKinds(): Map<string, Exclude<HolidayKind, ''>> {
  const kinds = new Map<string, Exclude<HolidayKind, ''>>()
  for (const [start, end] of HOLIDAY_RANGES) {
    for (let ms = Date.parse(start); ms <= Date.parse(end); ms += DAY_MS) {
      kinds.set(new Date(ms).toISOString().slice(0, 10), 'holiday')
    }
  }
  for (const day of WORKDAYS) kinds.set(day, 'workday')
  return kinds
}

const KINDS = buildKinds()

/**
 * 'holiday' on a notice day off, 'workday' on a make-up working day,
 * 'ordinary' on any other day of a year covered by a notice, and 'unknown'
 * outside the checked-in years or for malformed input.
 */
export function holidayCoverage(day: string): HolidayCoverage {
  if (!isRealDay(day)) return 'unknown'
  const year = Number(day.slice(0, 4))
  if (!COVERED_YEARS.includes(year)) return 'unknown'
  return KINDS.get(day) || 'ordinary'
}

/** 'holiday' on a notice day off, 'workday' on a make-up working day, '' everywhere else. */
export function holidayKind(day: string): HolidayKind {
  const coverage = holidayCoverage(day)
  return coverage === 'holiday' || coverage === 'workday' ? coverage : ''
}
