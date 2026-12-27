import type { Task } from './api.ts'
import { scheduleForDay } from './month.ts'
import { localTime, shiftDay, taskDay } from './views.ts'

// Pure calendar helpers shared by the month view, the mini calendar and the
// tests. Nothing here touches the DOM, the network or the Chinese calendar in
// Intl: every date is a YYYY-MM-DD string and every computation uses integer
// UTC day numbers, so results do not depend on the browser's time zone or DST.

const DAY_MS = 86400000
const DAY_PATTERN = /^(\d{4})-(\d{2})-(\d{2})$/

// Howard Hinnant's days_from_civil / civil_from_days (proleptic Gregorian).
// Day 0 is 1970-01-01.
function daysFromCivil(year: number, month: number, day: number): number {
  const y = month <= 2 ? year - 1 : year
  const era = Math.floor(y / 400)
  const yoe = y - era * 400
  const doy = Math.floor((153 * (month + (month > 2 ? -3 : 9)) + 2) / 5) + day - 1
  const doe = yoe * 365 + Math.floor(yoe / 4) - Math.floor(yoe / 100) + doy
  return era * 146097 + doe - 719468
}

function civilFromDays(days: number): { year: number; month: number; day: number } {
  const z = days + 719468
  const era = Math.floor(z / 146097)
  const doe = z - era * 146097
  const yoe = Math.floor((doe - Math.floor(doe / 1460) + Math.floor(doe / 36524) - Math.floor(doe / 146096)) / 365)
  const year = yoe + era * 400
  const doy = doe - (365 * yoe + Math.floor(yoe / 4) - Math.floor(yoe / 100))
  const mp = Math.floor((5 * doy + 2) / 153)
  const day = doy - Math.floor((153 * mp + 2) / 5) + 1
  const month = mp + (mp < 10 ? 3 : -9)
  return { year: year + (month <= 2 ? 1 : 0), month, day }
}

function dayNumber(day: string): number | null {
  if (typeof day !== 'string') return null
  const match = DAY_PATTERN.exec(day)
  if (!match) return null
  const year = Number(match[1])
  const month = Number(match[2])
  const date = Number(match[3])
  if (year < 1 || year > 9999 || month < 1 || month > 12 || date < 1 || date > 31) return null
  const number = daysFromCivil(year, month, date)
  const back = civilFromDays(number)
  return back.year === year && back.month === month && back.day === date ? number : null
}

function requireDayNumber(day: string): number {
  const number = dayNumber(day)
  if (number == null) throw new RangeError(`Invalid day: ${day}`)
  return number
}

function pad2(value: number): string {
  return String(value).padStart(2, '0')
}

function pad4(value: number): string {
  return String(value).padStart(4, '0')
}

function formatDayNumber(days: number): string {
  const civil = civilFromDays(days)
  if (civil.year < 1 || civil.year > 9999) throw new RangeError('Day out of supported range')
  return `${pad4(civil.year)}-${pad2(civil.month)}-${pad2(civil.day)}`
}

function mod7(value: number): number {
  return ((value % 7) + 7) % 7
}

/** True only for a real Gregorian date in 0001-01-01..9999-12-31. */
export function isValidDay(day: string): boolean {
  return dayNumber(day) !== null
}

// ---------------------------------------------------------------------------
// ISO 8601 week numbering (Monday first, week 1 contains January 4)
// ---------------------------------------------------------------------------

export interface IsoWeek {
  /** ISO week-numbering year (周年), which can differ from the calendar year. */
  readonly weekYear: number
  /** 1..53. */
  readonly week: number
}

/** ISO weekday: Monday = 1 ... Sunday = 7. */
export function isoWeekday(day: string): number {
  return mod7(requireDayNumber(day) + 3) + 1
}

/**
 * ISO 8601 week and week-numbering year. The week containing the date's
 * Thursday owns the date, so Sunday belongs to the week that started the
 * previous Monday, and late December / early January can belong to the
 * adjacent week-year.
 */
export function isoWeek(day: string): IsoWeek {
  const number = requireDayNumber(day)
  const monday = mod7(number + 3)
  const thursday = number + (3 - monday)
  const weekYear = civilFromDays(thursday).year
  const week = Math.floor((thursday - daysFromCivil(weekYear, 1, 1)) / 7) + 1
  return { weekYear, week }
}

/** 52 or 53, using December 28 (always in the year's last ISO week). */
export function isoWeeksInYear(year: number): number {
  if (!Number.isInteger(year) || year < 1 || year > 9999) {
    throw new RangeError(`Invalid ISO week year: ${year}`)
  }
  return isoWeek(`${pad4(year)}-12-28`).week
}

/** Canonical label such as `2026-W53`. */
export function isoWeekLabel(day: string): string {
  const { weekYear, week } = isoWeek(day)
  return `${pad4(weekYear)}-W${pad2(week)}`
}

/** Monday of the ISO week containing `day`. */
export function isoWeekStart(day: string): string {
  const number = requireDayNumber(day)
  return formatDayNumber(number - mod7(number + 3))
}

// ---------------------------------------------------------------------------
// Chinese lunar calendar and festival labels
// ---------------------------------------------------------------------------
//
// Data source: Hong Kong Observatory, Gregorian-Lunar Calendar Conversion
// Tables 1901-2100 (https://www.hko.gov.hk/tc/gts/time/conversion.htm), whose
// day-by-day tables are the reference for the civil calendar used in China.
// The 1900 row matches the classic lunarInfo table and ICU; the length of
// 2100's 腊月 (29 days, ending 2101-01-28) is confirmed by both .NET's
// ChineseLunisolarCalendar and the classic table. The data was generated
// offline; runtime code never fetches anything.
//
// Each row is [leapMonth, bits] for one lunar year:
//   - leapMonth is 0 for no leap month, otherwise the repeated month number
//     (1..12). The leap month follows the normal month with the same number.
//   - bits is 12 characters without a leap month, 13 with one. Characters are
//     in calendar order (正月..腊月, with the leap month immediately after its
//     normal month); '1' = 30 days, '0' = 29 days. For a leap year, the leap
//     month is at bits[leapMonth] (0-based), e.g. 2025 leapMonth=6 and
//     bits[6] is 闰六月.
//
// Display rules in lunarLabel/calendarLabel:
//   1. 除夕 (last day of the lunar year, whether 腊月 has 29 or 30 days) and
//      the fixed lunar festivals below replace the month/day text.
//   2. Otherwise, day 1 of a lunar month shows the month name (正月, 冬月,
//      腊月, or 闰X月); other days show 初一..三十.
//   3. calendarLabel additionally shows fixed Gregorian festivals (元旦,
//      国庆节, ...) when the day has no lunar festival. Solar terms such as
//      清明 and 24 solar terms are not included. A leap month never carries a
//      festival label (闰五月初五 is not 端午节).
//   4. Dates before 1900-01-31 or after 2101-01-28 return null / '' from the
//      lunar functions; LUNAR_RANGE gives the exact supported span.

const LUNAR_YEARS: readonly (readonly [number, string])[] = [
  // 1900-1909
  [8, '0100101101101'], // 1900 闰8月 1900-01-31
  [0, '010010101110'], // 1901 1901-02-19
  [0, '101001010111'], // 1902 1902-02-08
  [5, '0101001001101'], // 1903 闰5月 1903-01-29
  [0, '110100100110'], // 1904 1904-02-16
  [0, '110110010101'], // 1905 1905-02-04
  [4, '0110101010101'], // 1906 闰4月 1906-01-25
  [0, '010101101010'], // 1907 1907-02-13
  [0, '100110101101'], // 1908 1908-02-02
  [2, '0100101011101'], // 1909 闰2月 1909-01-22
  // 1910-1919
  [0, '010010101110'], // 1910 1910-02-10
  [6, '1010010011011'], // 1911 闰6月 1911-01-30
  [0, '101001001101'], // 1912 1912-02-18
  [0, '110100100101'], // 1913 1913-02-06
  [5, '1101010100101'], // 1914 闰5月 1914-01-26
  [0, '101101010100'], // 1915 1915-02-14
  [0, '110101101010'], // 1916 1916-02-03
  [2, '1001011011010'], // 1917 闰2月 1917-01-23
  [0, '100101011011'], // 1918 1918-02-11
  [7, '0100100110111'], // 1919 闰7月 1919-02-01
  // 1920-1929
  [0, '010010010111'], // 1920 1920-02-20
  [0, '101001001011'], // 1921 1921-02-08
  [5, '1011001001011'], // 1922 闰5月 1922-01-28
  [0, '011010100101'], // 1923 1923-02-16
  [0, '011011010100'], // 1924 1924-02-05
  [4, '1010110110101'], // 1925 闰4月 1925-01-24
  [0, '001010110110'], // 1926 1926-02-13
  [0, '100101010111'], // 1927 1927-02-02
  [2, '0100100101111'], // 1928 闰2月 1928-01-23
  [0, '010010010111'], // 1929 1929-02-10
  // 1930-1939
  [6, '0110010010110'], // 1930 闰6月 1930-01-30
  [0, '110101001010'], // 1931 1931-02-17
  [0, '111010100101'], // 1932 1932-02-06
  [5, '0110110101001'], // 1933 闰5月 1933-01-26
  [0, '010110101101'], // 1934 1934-02-14
  [0, '001010110110'], // 1935 1935-02-04
  [3, '1001001101110'], // 1936 闰3月 1936-01-24
  [0, '100100101110'], // 1937 1937-02-11
  [7, '1100100101101'], // 1938 闰7月 1938-01-31
  [0, '110010010101'], // 1939 1939-02-19
  // 1940-1949
  [0, '110101001010'], // 1940 1940-02-08
  [6, '1101101001010'], // 1941 闰6月 1941-01-27
  [0, '101101010101'], // 1942 1942-02-15
  [0, '010101101010'], // 1943 1943-02-05
  [4, '1010101011011'], // 1944 闰4月 1944-01-25
  [0, '001001011101'], // 1945 1945-02-13
  [0, '100100101101'], // 1946 1946-02-02
  [2, '1100100101011'], // 1947 闰2月 1947-01-22
  [0, '101010010101'], // 1948 1948-02-10
  [7, '1011010010101'], // 1949 闰7月 1949-01-29
  // 1950-1959
  [0, '011011001010'], // 1950 1950-02-17
  [0, '101101010101'], // 1951 1951-02-06
  [5, '0101010110101'], // 1952 闰5月 1952-01-27
  [0, '010011011010'], // 1953 1953-02-14
  [0, '101001011011'], // 1954 1954-02-03
  [3, '0101001010111'], // 1955 闰3月 1955-01-24
  [0, '010100101011'], // 1956 1956-02-12
  [8, '1010100101010'], // 1957 闰8月 1957-01-31
  [0, '111010010101'], // 1958 1958-02-18
  [0, '011010101010'], // 1959 1959-02-08
  // 1960-1969
  [6, '1010110101010'], // 1960 闰6月 1960-01-28
  [0, '101010110101'], // 1961 1961-02-15
  [0, '010010110110'], // 1962 1962-02-05
  [4, '1010010101110'], // 1963 闰4月 1963-01-25
  [0, '101001010111'], // 1964 1964-02-13
  [0, '010100100110'], // 1965 1965-02-02
  [3, '1110100100110'], // 1966 闰3月 1966-01-21
  [0, '110110010101'], // 1967 1967-02-09
  [7, '0101101010101'], // 1968 闰7月 1968-01-30
  [0, '010101101010'], // 1969 1969-02-17
  // 1970-1979
  [0, '100101101101'], // 1970 1970-02-06
  [5, '0100101011101'], // 1971 闰5月 1971-01-27
  [0, '010010101101'], // 1972 1972-02-15
  [0, '101001001101'], // 1973 1973-02-03
  [4, '1101001001101'], // 1974 闰4月 1974-01-23
  [0, '110100100101'], // 1975 1975-02-11
  [8, '1101010100101'], // 1976 闰8月 1976-01-31
  [0, '101101010100'], // 1977 1977-02-18
  [0, '101101101010'], // 1978 1978-02-07
  [6, '1001011011010'], // 1979 闰6月 1979-01-28
  // 1980-1989
  [0, '100101011011'], // 1980 1980-02-16
  [0, '010010011011'], // 1981 1981-02-05
  [4, '1010010010111'], // 1982 闰4月 1982-01-25
  [0, '101001001011'], // 1983 1983-02-13
  [10, '1011001001011'], // 1984 闰10月 1984-02-02
  [0, '011010100101'], // 1985 1985-02-20
  [0, '011011010100'], // 1986 1986-02-09
  [6, '1010110110100'], // 1987 闰6月 1987-01-29
  [0, '101010110110'], // 1988 1988-02-17
  [0, '100101010111'], // 1989 1989-02-06
  // 1990-1999
  [5, '0100100101111'], // 1990 闰5月 1990-01-27
  [0, '010010010111'], // 1991 1991-02-15
  [0, '011001001011'], // 1992 1992-02-04
  [3, '0110101001010'], // 1993 闰3月 1993-01-23
  [0, '111010100101'], // 1994 1994-02-10
  [8, '0110101100101'], // 1995 闰8月 1995-01-31
  [0, '010110101100'], // 1996 1996-02-19
  [0, '101010110110'], // 1997 1997-02-07
  [5, '1001001101101'], // 1998 闰5月 1998-01-28
  [0, '100100101110'], // 1999 1999-02-16
  // 2000-2009
  [0, '110010010110'], // 2000 2000-02-05
  [4, '1101010010101'], // 2001 闰4月 2001-01-24
  [0, '110101001010'], // 2002 2002-02-12
  [0, '110110100101'], // 2003 2003-02-01
  [2, '0101101010101'], // 2004 闰2月 2004-01-22
  [0, '010101101010'], // 2005 2005-02-09
  [7, '1010101011011'], // 2006 闰7月 2006-01-29
  [0, '001001011101'], // 2007 2007-02-18
  [0, '100100101101'], // 2008 2008-02-07
  [5, '1100100101011'], // 2009 闰5月 2009-01-26
  // 2010-2019
  [0, '101010010101'], // 2010 2010-02-14
  [0, '101101001010'], // 2011 2011-02-03
  [4, '1011010101010'], // 2012 闰4月 2012-01-23
  [0, '101011010101'], // 2013 2013-02-10
  [9, '0101010110101'], // 2014 闰9月 2014-01-31
  [0, '010010111010'], // 2015 2015-02-19
  [0, '101001011011'], // 2016 2016-02-08
  [6, '0101001010111'], // 2017 闰6月 2017-01-28
  [0, '010100101011'], // 2018 2018-02-16
  [0, '101010010011'], // 2019 2019-02-05
  // 2020-2029
  [4, '0111010010101'], // 2020 闰4月 2020-01-25
  [0, '011010101010'], // 2021 2021-02-12
  [0, '101011010101'], // 2022 2022-02-01
  [2, '0100110110101'], // 2023 闰2月 2023-01-22
  [0, '010010110110'], // 2024 2024-02-10
  [6, '1010010101110'], // 2025 闰6月 2025-01-29
  [0, '101001001110'], // 2026 2026-02-17
  [0, '110100100110'], // 2027 2027-02-06
  [5, '1110100100110'], // 2028 闰5月 2028-01-26
  [0, '110101010011'], // 2029 2029-02-13
  // 2030-2039
  [0, '010110101010'], // 2030 2030-02-03
  [3, '0110101101010'], // 2031 闰3月 2031-01-23
  [0, '100101101101'], // 2032 2032-02-11
  [11, '0100101011101'], // 2033 闰11月 2033-01-31
  [0, '010010101101'], // 2034 2034-02-19
  [0, '101001001101'], // 2035 2035-02-08
  [6, '1101001001011'], // 2036 闰6月 2036-01-28
  [0, '110100100101'], // 2037 2037-02-15
  [0, '110101010010'], // 2038 2038-02-04
  [5, '1101101010100'], // 2039 闰5月 2039-01-24
  // 2040-2049
  [0, '101101011010'], // 2040 2040-02-12
  [0, '010101101101'], // 2041 2041-02-01
  [2, '0100101011011'], // 2042 闰2月 2042-01-22
  [0, '010010011011'], // 2043 2043-02-10
  [7, '1010010010111'], // 2044 闰7月 2044-01-30
  [0, '101001001011'], // 2045 2045-02-17
  [0, '101010100101'], // 2046 2046-02-06
  [5, '1011010100101'], // 2047 闰5月 2047-01-26
  [0, '011011010010'], // 2048 2048-02-14
  [0, '101011011010'], // 2049 2049-02-02
  // 2050-2059
  [3, '0101010110110'], // 2050 闰3月 2050-01-23
  [0, '100100110111'], // 2051 2051-02-11
  [8, '0100100101111'], // 2052 闰8月 2052-02-01
  [0, '010010010111'], // 2053 2053-02-19
  [0, '011001001011'], // 2054 2054-02-08
  [6, '0110101001010'], // 2055 闰6月 2055-01-28
  [0, '111010100101'], // 2056 2056-02-15
  [0, '011010101010'], // 2057 2057-02-04
  [4, '1010101101100'], // 2058 闰4月 2058-01-24
  [0, '101010101110'], // 2059 2059-02-12
  // 2060-2069
  [0, '100100101110'], // 2060 2060-02-02
  [3, '1100100101110'], // 2061 闰3月 2061-01-21
  [0, '110010010110'], // 2062 2062-02-09
  [7, '1101010010101'], // 2063 闰7月 2063-01-29
  [0, '110101001010'], // 2064 2064-02-17
  [0, '110110100101'], // 2065 2065-02-05
  [5, '0101101010101'], // 2066 闰5月 2066-01-26
  [0, '010101101010'], // 2067 2067-02-14
  [0, '101001101101'], // 2068 2068-02-03
  [4, '0101001011101'], // 2069 闰4月 2069-01-23
  // 2070-2079
  [0, '010100101101'], // 2070 2070-02-11
  [8, '1010100101011'], // 2071 闰8月 2071-01-31
  [0, '101010010101'], // 2072 2072-02-19
  [0, '101101001010'], // 2073 2073-02-07
  [6, '1011010101010'], // 2074 闰6月 2074-01-27
  [0, '101011010101'], // 2075 2075-02-15
  [0, '010101011010'], // 2076 2076-02-05
  [4, '1010010111010'], // 2077 闰4月 2077-01-24
  [0, '101001011011'], // 2078 2078-02-12
  [0, '010100101011'], // 2079 2079-02-02
  // 2080-2089
  [3, '1010100100111'], // 2080 闰3月 2080-01-22
  [0, '011010010011'], // 2081 2081-02-09
  [7, '0111001010011'], // 2082 闰7月 2082-01-29
  [0, '011010101010'], // 2083 2083-02-17
  [0, '101011010101'], // 2084 2084-02-06
  [5, '0100110110101'], // 2085 闰5月 2085-01-26
  [0, '010010110110'], // 2086 2086-02-14
  [0, '101001010111'], // 2087 2087-02-03
  [4, '0101001001110'], // 2088 闰4月 2088-01-24
  [0, '110100010110'], // 2089 2089-02-10
  // 2090-2099
  [8, '1110100100110'], // 2090 闰8月 2090-01-30
  [0, '110101010010'], // 2091 2091-02-18
  [0, '110110101010'], // 2092 2092-02-07
  [6, '0110101101010'], // 2093 闰6月 2093-01-27
  [0, '010101101101'], // 2094 2094-02-15
  [0, '010010101110'], // 2095 2095-02-05
  [4, '1010010011101'], // 2096 闰4月 2096-01-25
  [0, '101000101101'], // 2097 2097-02-12
  [0, '110100010101'], // 2098 2098-02-01
  [2, '1101100100101'], // 2099 闰2月 2099-01-21
  // 2100-2100
  [0, '110101010010'], // 2100 2100-02-09
]

interface LunarMonthInfo {
  readonly month: number
  readonly leap: boolean
  readonly days: number
}

function decodeLunarMonths(leapMonth: number, bits: string): LunarMonthInfo[] {
  const months: LunarMonthInfo[] = []
  let normal = 0
  for (let index = 0; index < bits.length; index += 1) {
    const isLeap = leapMonth > 0 && index === leapMonth
    let month = leapMonth
    if (!isLeap) {
      normal += 1
      month = normal
    }
    months.push({ month, leap: isLeap, days: bits.charAt(index) === '1' ? 30 : 29 })
  }
  return months
}

const LUNAR_START_DAY = daysFromCivil(1900, 1, 31)
const LUNAR_MONTHS: readonly (readonly LunarMonthInfo[])[] =
  LUNAR_YEARS.map(([leapMonth, bits]) => decodeLunarMonths(leapMonth, bits))

function buildLunarLayout() {
  const starts: number[] = []
  let cursor = LUNAR_START_DAY
  for (const months of LUNAR_MONTHS) {
    starts.push(cursor)
    for (const month of months) cursor += month.days
  }
  return { starts, end: cursor - 1 }
}

const LUNAR_LAYOUT = buildLunarLayout()
const LUNAR_YEAR_STARTS = LUNAR_LAYOUT.starts
const LUNAR_END_DAY = LUNAR_LAYOUT.end

export const LUNAR_RANGE = {
  start: formatDayNumber(LUNAR_START_DAY),
  end: formatDayNumber(LUNAR_END_DAY),
} as const

const LUNAR_MONTH_NAMES: readonly string[] =
  ['', '正月', '二月', '三月', '四月', '五月', '六月', '七月', '八月', '九月', '十月', '冬月', '腊月']

const LUNAR_DAY_NAMES: readonly string[] = [
  '', '初一', '初二', '初三', '初四', '初五', '初六', '初七', '初八', '初九', '初十',
  '十一', '十二', '十三', '十四', '十五', '十六', '十七', '十八', '十九', '二十',
  '廿一', '廿二', '廿三', '廿四', '廿五', '廿六', '廿七', '廿八', '廿九', '三十',
]

// Fixed lunar festivals, keyed by month-day; never applied to a leap month.
const LUNAR_FESTIVALS: Record<string, string> = {
  '1-1': '春节',
  '1-15': '元宵节',
  '5-5': '端午节',
  '7-7': '七夕节',
  '8-15': '中秋节',
  '9-9': '重阳节',
  '12-8': '腊八节',
}

// Fixed Gregorian festivals; 清明 and other solar terms depend on the sun's
// longitude and are intentionally out of scope.
const SOLAR_FESTIVALS: Record<string, string> = {
  '01-01': '元旦',
  '03-08': '妇女节',
  '03-12': '植树节',
  '05-01': '劳动节',
  '05-04': '青年节',
  '06-01': '儿童节',
  '07-01': '建党节',
  '08-01': '建军节',
  '09-10': '教师节',
  '10-01': '国庆节',
}

export interface LunarDate {
  /** Lunar year (e.g. 2024 for 甲辰). */
  readonly year: number
  /** 1..12; for a leap month this is the repeated month number. */
  readonly month: number
  /** 1..30. */
  readonly day: number
  /** True when `month` is a leap month (闰月). */
  readonly leap: boolean
  /** 29 or 30, the number of days in this lunar month. */
  readonly monthDays: number
  /** 正月..腊月, or 闰X月 for a leap month. */
  readonly monthLabel: string
  /** 初一..三十. */
  readonly dayLabel: string
  /** 春节, 除夕, 元宵节... or '' (never on a leap month except 除夕 for a leap 腊月). */
  readonly festival: string
  /** Display label: festival first, then month name on day 1, else day name. */
  readonly label: string
}

function findLunarYearIndex(day: number): number {
  let low = 0
  let high = LUNAR_YEAR_STARTS.length - 1
  while (low < high) {
    const middle = Math.floor((low + high + 1) / 2)
    if (LUNAR_YEAR_STARTS[middle] <= day) low = middle
    else high = middle - 1
  }
  return low
}

function lunarFestivalFor(month: LunarMonthInfo, day: number, lastMonth: boolean, lastDay: boolean): string {
  if (lastMonth && lastDay) return '除夕'
  if (month.leap) return ''
  return LUNAR_FESTIVALS[`${month.month}-${day}`] || ''
}

/** Lunar date and display labels for a day; null outside LUNAR_RANGE or for an invalid day. */
export function lunarDate(day: string): LunarDate | null {
  const number = dayNumber(day)
  if (number == null || number < LUNAR_START_DAY || number > LUNAR_END_DAY) return null
  const yearIndex = findLunarYearIndex(number)
  const months = LUNAR_MONTHS[yearIndex]
  let remaining = number - LUNAR_YEAR_STARTS[yearIndex]
  let monthIndex = 0
  while (monthIndex < months.length - 1 && remaining >= months[monthIndex].days) {
    remaining -= months[monthIndex].days
    monthIndex += 1
  }
  const month = months[monthIndex]
  const dayOfMonth = remaining + 1
  const lastMonth = monthIndex === months.length - 1
  const festival = lunarFestivalFor(month, dayOfMonth, lastMonth, dayOfMonth === month.days)
  const monthLabel = `${month.leap ? '闰' : ''}${LUNAR_MONTH_NAMES[month.month]}`
  const dayLabel = LUNAR_DAY_NAMES[dayOfMonth]
  return {
    year: 1900 + yearIndex,
    month: month.month,
    day: dayOfMonth,
    leap: month.leap,
    monthDays: month.days,
    monthLabel,
    dayLabel,
    festival,
    label: festival || (dayOfMonth === 1 ? monthLabel : dayLabel),
  }
}

/** Lunar or lunar-festival display label; '' outside LUNAR_RANGE. */
export function lunarLabel(day: string): string {
  const info = lunarDate(day)
  return info ? info.label : ''
}

/** Lunar festival name (including 除夕) or ''; leap months have no fixed festival. */
export function lunarFestival(day: string): string {
  const info = lunarDate(day)
  return info ? info.festival : ''
}

/** Fixed Gregorian festival name or ''; independent of LUNAR_RANGE. */
export function solarFestival(day: string): string {
  if (!isValidDay(day)) return ''
  return SOLAR_FESTIVALS[day.slice(5)] || ''
}

/**
 * One label for a calendar cell: lunar festival first, then Gregorian festival,
 * then the ordinary lunar month/day label. Outside LUNAR_RANGE only a
 * Gregorian festival can produce a label.
 */
export function calendarLabel(day: string): string {
  const info = lunarDate(day)
  if (info && info.festival) return info.festival
  const solar = solarFestival(day)
  if (solar) return solar
  return info ? info.label : ''
}

// ---------------------------------------------------------------------------
// Multi-day task spans, expansion and drag helpers
// ---------------------------------------------------------------------------

export interface TaskSpan {
  /** First calendar day (Asia/Shanghai) the task occupies. */
  readonly startDay: string
  /** Last calendar day (Asia/Shanghai) the task occupies. */
  readonly endDay: string
  /** True for all-day tasks; false for tasks with startAt/dueAt times. */
  readonly allDay: boolean
  /** taskDay(task): the task's effective day (due day for multi-day timed tasks). */
  readonly effectiveDay: string
  /** Inclusive number of calendar days in the span. */
  readonly spanDays: number
}

export interface TaskDaySegment extends TaskSpan {
  readonly task: Task
  readonly day: string
  readonly isStart: boolean
  readonly isEnd: boolean
  readonly continuesBefore: boolean
  readonly continuesAfter: boolean
}

export interface SchedulePatch {
  readonly allDayDate: string | null
  readonly allDayEndDate?: string | null
  readonly startAtUtcMs: number | null
  readonly dueAtUtcMs: number | null
}

/**
 * The calendar span of a task. An all-day task occupies allDayDate through
 * allDayEndDate (or one day when the optional end is absent). A timed task
 * with both startAt and dueAt occupies every Asia/Shanghai date from the start
 * date to the due date inclusive; tasks with only one timestamp occupy that
 * timestamp's effective day. Undated tasks return null. `effectiveDate`/taskDay
 * remains authoritative for the effective day, matching existing views and
 * monthTasks.
 */
export function taskSpan(task: Task): TaskSpan | null {
  const effectiveDay = taskDay(task)
  if (!isValidDay(effectiveDay)) return null
  const startAt = task.startAtUtcMs
  const dueAt = task.dueAtUtcMs
  if (startAt == null && dueAt == null) {
    const recordedStart = task.allDayDate || effectiveDay
    const recordedEnd = task.allDayEndDate || recordedStart
    if (isValidDay(recordedStart) && isValidDay(recordedEnd) && recordedStart <= recordedEnd) {
      // effectiveDate is authoritative for occurrence views. Keep the range
      // length if it differs from the recorded start instead of dropping the end.
      const offset = requireDayNumber(effectiveDay) - requireDayNumber(recordedStart)
      const startDay = formatDayNumber(requireDayNumber(recordedStart) + offset)
      const endDay = formatDayNumber(requireDayNumber(recordedEnd) + offset)
      const spanDays = requireDayNumber(endDay) - requireDayNumber(startDay) + 1
      return { startDay, endDay, allDay: true, effectiveDay, spanDays }
    }
    return { startDay: effectiveDay, endDay: effectiveDay, allDay: true, effectiveDay, spanDays: 1 }
  }
  if (startAt != null && dueAt != null) {
    const startDay = localTime(startAt).date
    const dueDay = localTime(dueAt).date
    if (isValidDay(startDay) && isValidDay(dueDay) && startDay <= dueDay) {
      const spanDays = requireDayNumber(dueDay) - requireDayNumber(startDay) + 1
      return { startDay, endDay: dueDay, allDay: false, effectiveDay, spanDays }
    }
  }
  return { startDay: effectiveDay, endDay: effectiveDay, allDay: false, effectiveDay, spanDays: 1 }
}

/** True when the task occupies `day` (inclusive span endpoints). */
export function taskIntersectsDay(task: Task, day: string): boolean {
  if (!isValidDay(day)) return false
  const span = taskSpan(task)
  return span !== null && day >= span.startDay && day <= span.endDay
}

function segmentFromSpan(span: TaskSpan, task: Task, day: string): TaskDaySegment {
  const isStart = day === span.startDay
  const isEnd = day === span.endDay
  return {
    ...span,
    task,
    day,
    isStart,
    isEnd,
    continuesBefore: !isStart,
    continuesAfter: !isEnd,
  }
}

/** Segment metadata when the task occupies `day`, otherwise null. */
export function taskSegmentOnDay(task: Task, day: string): TaskDaySegment | null {
  if (!isValidDay(day)) return null
  const span = taskSpan(task)
  if (!span || day < span.startDay || day > span.endDay) return null
  return segmentFromSpan(span, task, day)
}

/**
 * Expand one task onto the supplied days (typically calendarDays(month)),
 * preserving input order and removing duplicate days. Days outside the task's
 * span are omitted.
 */
export function expandTaskDays(task: Task, days: readonly string[]): TaskDaySegment[] {
  const span = taskSpan(task)
  if (!span) return []
  const result: TaskDaySegment[] = []
  const seen = new Set<string>()
  for (const day of days) {
    if (seen.has(day) || !isValidDay(day) || day < span.startDay || day > span.endDay) continue
    seen.add(day)
    result.push(segmentFromSpan(span, task, day))
  }
  return result
}

/**
 * Expand tasks onto a day grid. The returned Map has one key per valid unique
 * input day (in first-seen order); each value lists segments in task order.
 * Tasks are not filtered by kind/status: pass the same visible task list the
 * calendar already uses (monthTasks checks kind === 'note').
 */
export function expandTasksByDay(tasks: readonly Task[], days: readonly string[]): Map<string, TaskDaySegment[]> {
  const result = new Map<string, TaskDaySegment[]>()
  for (const day of days) {
    if (isValidDay(day) && !result.has(day)) result.set(day, [])
  }
  const keys = Array.from(result.keys())
  for (const task of tasks) {
    const span = taskSpan(task)
    if (!span) continue
    for (const day of keys) {
      if (day < span.startDay || day > span.endDay) continue
      const segments = result.get(day)
      if (segments) segments.push(segmentFromSpan(span, task, day))
    }
  }
  return result
}

function currentSchedule(task: Task): SchedulePatch {
  return {
    allDayDate: task.allDayDate ?? null,
    ...(task.allDayEndDate !== undefined ? { allDayEndDate: task.allDayEndDate ?? null } : {}),
    startAtUtcMs: task.startAtUtcMs ?? null,
    dueAtUtcMs: task.dueAtUtcMs ?? null,
  }
}

/**
 * Drag a task onto a day by its effective day: reuses scheduleForDay, which
 * only changes allDayDate for all-day tasks and shifts both timed fields by a
 * whole number of days, preserving Asia/Shanghai clock times and duration.
 */
export function rescheduleTaskToDay(task: Task, day: string): SchedulePatch {
  if (!isValidDay(day)) throw new RangeError(`Invalid day: ${day}`)
  return scheduleForDay(task, day)
}

/**
 * Shift a task's schedule by whole days without changing its mode: all-day
 * tasks move allDayDate (effective day), timed tasks shift startAt/dueAt by
 * days * 86400000 ms (preserving clock times and multi-day span). Undated
 * tasks are unchanged. Returns only schedule fields for PATCH.
 */
export function shiftTaskSchedule(task: Task, days: number): SchedulePatch {
  if (!Number.isInteger(days)) throw new RangeError('days must be an integer')
  if (days === 0) return currentSchedule(task)
  const startAt = task.startAtUtcMs
  const dueAt = task.dueAtUtcMs
  if (startAt != null || dueAt != null) {
    const offset = days * DAY_MS
    return {
      allDayDate: null,
      startAtUtcMs: startAt == null ? null : startAt + offset,
      dueAtUtcMs: dueAt == null ? null : dueAt + offset,
      ...(task.allDayEndDate !== undefined ? { allDayEndDate: null } : {}),
    }
  }
  const source = taskDay(task)
  if (!isValidDay(source)) return currentSchedule(task)
  const target = shiftDay(source, days)
  if (!isValidDay(target)) throw new RangeError('Resulting day out of supported range')
  return {
    allDayDate: target,
    ...(task.allDayEndDate !== undefined
      ? { allDayEndDate: task.allDayEndDate ? shiftDay(task.allDayEndDate, days) : null }
      : {}),
    startAtUtcMs: null,
    dueAtUtcMs: null,
  }
}

/**
 * Segment-aware drag: when the task occupies `fromDay`, shift the whole span
 * so the grabbed day lands on `toDay` (preserving clock times and duration).
 * When `fromDay` is not part of the task, fall back to aligning its effective
 * day with `toDay` via rescheduleTaskToDay.
 */
export function rescheduleTaskFromDay(task: Task, fromDay: string, toDay: string): SchedulePatch {
  if (!isValidDay(fromDay)) throw new RangeError(`Invalid day: ${fromDay}`)
  if (!isValidDay(toDay)) throw new RangeError(`Invalid day: ${toDay}`)
  if (!taskIntersectsDay(task, fromDay)) return rescheduleTaskToDay(task, toDay)
  return shiftTaskSchedule(task, requireDayNumber(toDay) - requireDayNumber(fromDay))
}
