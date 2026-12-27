import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { test } from 'node:test'
import {
  LUNAR_RANGE, calendarLabel, expandTaskDays, expandTasksByDay, isoWeek, isoWeekLabel, isoWeekStart,
  isoWeekday, isoWeeksInYear, isValidDay, lunarDate, lunarFestival, lunarLabel, rescheduleTaskFromDay,
  rescheduleTaskToDay, shiftTaskSchedule, solarFestival, taskIntersectsDay, taskSegmentOnDay, taskSpan,
} from '../src/calendar.ts'
import { calendarDays, localTime, shiftDay } from '../src/views.ts'

const DAY_MS = 86400000

function baseTask(overrides = {}) {
  return {
    id: 't1', title: '示例任务', body: '', completed: false, revision: '1', listId: 'inbox',
    desktopOpen: false, starred: false, kind: 'task', ...overrides,
  }
}

function timedTask(startIso, dueIso, overrides = {}) {
  return baseTask({
    id: 'timed', startAtUtcMs: Date.parse(startIso), dueAtUtcMs: Date.parse(dueIso), ...overrides,
  })
}

test('ISO 8601 weeks use Monday starts, Thursday ownership and week-years', () => {
  const cases = [
    ['2015-12-28', 2015, 53], ['2016-01-03', 2015, 53], ['2016-01-04', 2016, 1],
    ['2019-12-30', 2020, 1], ['2020-12-31', 2020, 53], ['2021-01-01', 2020, 53],
    ['2021-01-03', 2020, 53], ['2021-01-04', 2021, 1], ['2024-02-29', 2024, 9],
    ['2024-12-30', 2025, 1], ['2024-12-31', 2025, 1], ['2025-01-01', 2025, 1],
    ['2026-12-31', 2026, 53], ['2027-01-01', 2026, 53], ['2027-01-03', 2026, 53],
    ['2027-01-04', 2027, 1], ['2000-01-01', 1999, 52], ['2004-12-31', 2004, 53],
    ['2005-01-03', 2005, 1], ['1970-01-01', 1970, 1], ['1900-01-01', 1900, 1],
    ['1900-12-31', 1901, 1],
  ]
  for (const [day, weekYear, week] of cases) {
    assert.deepEqual(isoWeek(day), { weekYear, week }, day)
  }
  assert.equal(isoWeekday('2026-12-31'), 4)
  assert.equal(isoWeekday('2027-01-03'), 7)
  assert.equal(isoWeekday('2027-01-04'), 1)
  assert.equal(isoWeekLabel('2021-01-01'), '2020-W53')
  assert.equal(isoWeekLabel('2026-12-31'), '2026-W53')
  assert.equal(isoWeekStart('2021-01-01'), '2020-12-28')
  assert.equal(isoWeekStart('2026-12-31'), '2026-12-28')
  assert.equal(isoWeekStart('2027-01-03'), '2026-12-28')
  assert.equal(isoWeekStart('2027-01-04'), '2027-01-04')
  assert.equal(isoWeekStart('2024-02-29'), '2024-02-26')
})

test('ISO week labels and Monday starts agree across years and DST transitions', () => {
  // US DST in 2024 starts 2024-03-10 and ends 2024-11-03; the calculation must
  // stay date-only and must not shift a day in any local time zone.
  assert.deepEqual(isoWeek('2024-03-10'), { weekYear: 2024, week: 10 })
  assert.equal(isoWeekStart('2024-03-10'), '2024-03-04')
  assert.deepEqual(isoWeek('2024-11-03'), { weekYear: 2024, week: 44 })
  assert.equal(isoWeekStart('2024-11-03'), '2024-10-28')

  let day = '2015-01-01'
  while (day <= '2027-12-31') {
    const monday = isoWeekStart(day)
    assert.equal(isoWeekday(monday), 1, day)
    assert.ok(monday <= day && day <= shiftDay(monday, 6), day)
    const { weekYear, week } = isoWeek(day)
    // Week 1 is the week containing January 4 by definition.
    const weekOneMonday = isoWeekStart(`${weekYear}-01-04`)
    const expectedWeek = Math.floor((Date.parse(monday) - Date.parse(weekOneMonday)) / (7 * DAY_MS)) + 1
    assert.equal(week, expectedWeek, day)
    if (week === 1) assert.equal(monday, weekOneMonday, day)
    assert.deepEqual(isoWeek(monday), isoWeek(day), day)
    assert.equal(isoWeekLabel(day), isoWeekLabel(monday), day)
    day = shiftDay(day, 1)
  }
})

test('ISO years report 52 or 53 weeks and invalid days are rejected', () => {
  for (const year of [2015, 2020, 2026, 2032, 2037, 2043, 2048]) {
    assert.equal(isoWeeksInYear(year), 53, String(year))
  }
  for (const year of [1900, 2000, 2016, 2019, 2021, 2024, 2025, 2027]) {
    assert.equal(isoWeeksInYear(year), 52, String(year))
  }
  assert.equal(isoWeeksInYear(2004), 53)
  for (const bad of ['2021-02-29', '2021-13-01', '2021-00-01', '2021-1-1', '20210101', '2021-01-32', '', null, undefined, 20210101]) {
    assert.equal(isValidDay(bad), false, String(bad))
    assert.throws(() => isoWeek(bad), RangeError, String(bad))
  }
  assert.equal(isValidDay('2024-02-29'), true)
  assert.equal(isValidDay('2023-02-29'), false)
  assert.equal(isValidDay('1900-02-29'), false)
  assert.equal(isValidDay('2000-02-29'), true)
  for (const bad of [0, 10000, 2020.5, NaN, '2020']) {
    assert.throws(() => isoWeeksInYear(bad), RangeError, String(bad))
  }
})

function expectLunar(day, expected) {
  const info = lunarDate(day)
  assert.ok(info, `lunarDate(${day}) should be supported`)
  assert.deepEqual({
    year: info.year, month: info.month, day: info.day, leap: info.leap, monthDays: info.monthDays,
    monthLabel: info.monthLabel, dayLabel: info.dayLabel, festival: info.festival, label: info.label,
  }, expected, day)
  assert.equal(lunarLabel(day), expected.label, day)
  assert.equal(lunarFestival(day), expected.festival, day)
}

test('lunar golden cases cover new year, the day before it, and 29/30-day months', () => {
  // Anchored to the Hong Kong Observatory conversion tables. 2024 腊月 is a
  // 29-day month (no 大年三十 on 2025-01-28); 2023 腊月 has 30 days.
  expectLunar('2024-02-09', {
    year: 2023, month: 12, day: 30, leap: false, monthDays: 30,
    monthLabel: '腊月', dayLabel: '三十', festival: '除夕', label: '除夕',
  })
  expectLunar('2024-02-10', {
    year: 2024, month: 1, day: 1, leap: false, monthDays: 29,
    monthLabel: '正月', dayLabel: '初一', festival: '春节', label: '春节',
  })
  expectLunar('2024-02-24', {
    year: 2024, month: 1, day: 15, leap: false, monthDays: 29,
    monthLabel: '正月', dayLabel: '十五', festival: '元宵节', label: '元宵节',
  })
  expectLunar('2025-01-28', {
    year: 2024, month: 12, day: 29, leap: false, monthDays: 29,
    monthLabel: '腊月', dayLabel: '廿九', festival: '除夕', label: '除夕',
  })
  expectLunar('2025-01-29', {
    year: 2025, month: 1, day: 1, leap: false, monthDays: 30,
    monthLabel: '正月', dayLabel: '初一', festival: '春节', label: '春节',
  })
  expectLunar('2025-05-31', {
    year: 2025, month: 5, day: 5, leap: false, monthDays: 29,
    monthLabel: '五月', dayLabel: '初五', festival: '端午节', label: '端午节',
  })
  expectLunar('2025-07-24', {
    year: 2025, month: 6, day: 30, leap: false, monthDays: 30,
    monthLabel: '六月', dayLabel: '三十', festival: '', label: '三十',
  })
  expectLunar('2025-08-23', {
    year: 2025, month: 7, day: 1, leap: false, monthDays: 30,
    monthLabel: '七月', dayLabel: '初一', festival: '', label: '七月',
  })
  expectLunar('2025-08-29', {
    year: 2025, month: 7, day: 7, leap: false, monthDays: 30,
    monthLabel: '七月', dayLabel: '初七', festival: '七夕节', label: '七夕节',
  })
  expectLunar('2025-10-06', {
    year: 2025, month: 8, day: 15, leap: false, monthDays: 29,
    monthLabel: '八月', dayLabel: '十五', festival: '中秋节', label: '中秋节',
  })
  expectLunar('2025-10-29', {
    year: 2025, month: 9, day: 9, leap: false, monthDays: 30,
    monthLabel: '九月', dayLabel: '初九', festival: '重阳节', label: '重阳节',
  })
  expectLunar('2025-12-31', {
    year: 2025, month: 11, day: 12, leap: false, monthDays: 30,
    monthLabel: '冬月', dayLabel: '十二', festival: '', label: '十二',
  })
  expectLunar('2026-01-01', {
    year: 2025, month: 11, day: 13, leap: false, monthDays: 30,
    monthLabel: '冬月', dayLabel: '十三', festival: '', label: '十三',
  })
  expectLunar('2026-02-16', {
    year: 2025, month: 12, day: 29, leap: false, monthDays: 29,
    monthLabel: '腊月', dayLabel: '廿九', festival: '除夕', label: '除夕',
  })
  expectLunar('2026-02-17', {
    year: 2026, month: 1, day: 1, leap: false, monthDays: 30,
    monthLabel: '正月', dayLabel: '初一', festival: '春节', label: '春节',
  })
  expectLunar('2027-02-05', {
    year: 2026, month: 12, day: 29, leap: false, monthDays: 29,
    monthLabel: '腊月', dayLabel: '廿九', festival: '除夕', label: '除夕',
  })
  expectLunar('2027-02-06', {
    year: 2027, month: 1, day: 1, leap: false, monthDays: 30,
    monthLabel: '正月', dayLabel: '初一', festival: '春节', label: '春节',
  })
  expectLunar('2029-02-12', {
    year: 2028, month: 12, day: 29, leap: false, monthDays: 29,
    monthLabel: '腊月', dayLabel: '廿九', festival: '除夕', label: '除夕',
  })
  expectLunar('2029-02-13', {
    year: 2029, month: 1, day: 1, leap: false, monthDays: 30,
    monthLabel: '正月', dayLabel: '初一', festival: '春节', label: '春节',
  })
  expectLunar('2030-02-02', {
    year: 2029, month: 12, day: 30, leap: false, monthDays: 30,
    monthLabel: '腊月', dayLabel: '三十', festival: '除夕', label: '除夕',
  })
  expectLunar('2030-02-03', {
    year: 2030, month: 1, day: 1, leap: false, monthDays: 29,
    monthLabel: '正月', dayLabel: '初一', festival: '春节', label: '春节',
  })
  expectLunar('2033-01-30', {
    year: 2032, month: 12, day: 30, leap: false, monthDays: 30,
    monthLabel: '腊月', dayLabel: '三十', festival: '除夕', label: '除夕',
  })
  expectLunar('2033-01-31', {
    year: 2033, month: 1, day: 1, leap: false, monthDays: 29,
    monthLabel: '正月', dayLabel: '初一', festival: '春节', label: '春节',
  })
  expectLunar('2034-02-19', {
    year: 2034, month: 1, day: 1, leap: false, monthDays: 29,
    monthLabel: '正月', dayLabel: '初一', festival: '春节', label: '春节',
  })
})

test('lunar leap months use 闰 labels, support 29/30 days and suppress festivals', () => {
  expectLunar('1900-01-31', {
    year: 1900, month: 1, day: 1, leap: false, monthDays: 29,
    monthLabel: '正月', dayLabel: '初一', festival: '春节', label: '春节',
  })
  expectLunar('1900-09-24', {
    year: 1900, month: 8, day: 1, leap: true, monthDays: 29,
    monthLabel: '闰八月', dayLabel: '初一', festival: '', label: '闰八月',
  })
  expectLunar('2014-10-24', {
    year: 2014, month: 9, day: 1, leap: true, monthDays: 29,
    monthLabel: '闰九月', dayLabel: '初一', festival: '', label: '闰九月',
  })
  expectLunar('2014-11-21', {
    year: 2014, month: 9, day: 29, leap: true, monthDays: 29,
    monthLabel: '闰九月', dayLabel: '廿九', festival: '', label: '廿九',
  })
  expectLunar('2014-11-22', {
    year: 2014, month: 10, day: 1, leap: false, monthDays: 30,
    monthLabel: '十月', dayLabel: '初一', festival: '', label: '十月',
  })
  // 2017 闰六月 is a 30-day leap month; the following month starts after day 30.
  expectLunar('2017-07-23', {
    year: 2017, month: 6, day: 1, leap: true, monthDays: 30,
    monthLabel: '闰六月', dayLabel: '初一', festival: '', label: '闰六月',
  })
  expectLunar('2017-08-21', {
    year: 2017, month: 6, day: 30, leap: true, monthDays: 30,
    monthLabel: '闰六月', dayLabel: '三十', festival: '', label: '三十',
  })
  expectLunar('2017-08-22', {
    year: 2017, month: 7, day: 1, leap: false, monthDays: 29,
    monthLabel: '七月', dayLabel: '初一', festival: '', label: '七月',
  })
  expectLunar('2020-05-23', {
    year: 2020, month: 4, day: 1, leap: true, monthDays: 29,
    monthLabel: '闰四月', dayLabel: '初一', festival: '', label: '闰四月',
  })
  expectLunar('2020-06-20', {
    year: 2020, month: 4, day: 29, leap: true, monthDays: 29,
    monthLabel: '闰四月', dayLabel: '廿九', festival: '', label: '廿九',
  })
  expectLunar('2020-06-21', {
    year: 2020, month: 5, day: 1, leap: false, monthDays: 30,
    monthLabel: '五月', dayLabel: '初一', festival: '', label: '五月',
  })
  expectLunar('2023-03-22', {
    year: 2023, month: 2, day: 1, leap: true, monthDays: 29,
    monthLabel: '闰二月', dayLabel: '初一', festival: '', label: '闰二月',
  })
  expectLunar('2023-04-19', {
    year: 2023, month: 2, day: 29, leap: true, monthDays: 29,
    monthLabel: '闰二月', dayLabel: '廿九', festival: '', label: '廿九',
  })
  expectLunar('2023-04-20', {
    year: 2023, month: 3, day: 1, leap: false, monthDays: 29,
    monthLabel: '三月', dayLabel: '初一', festival: '', label: '三月',
  })
  expectLunar('2025-07-25', {
    year: 2025, month: 6, day: 1, leap: true, monthDays: 29,
    monthLabel: '闰六月', dayLabel: '初一', festival: '', label: '闰六月',
  })
  expectLunar('2025-08-22', {
    year: 2025, month: 6, day: 29, leap: true, monthDays: 29,
    monthLabel: '闰六月', dayLabel: '廿九', festival: '', label: '廿九',
  })
  // 2028 has 闰五月: 端午 is only on the normal 五月初五.
  expectLunar('2028-05-28', {
    year: 2028, month: 5, day: 5, leap: false, monthDays: 30,
    monthLabel: '五月', dayLabel: '初五', festival: '端午节', label: '端午节',
  })
  expectLunar('2028-06-23', {
    year: 2028, month: 5, day: 1, leap: true, monthDays: 29,
    monthLabel: '闰五月', dayLabel: '初一', festival: '', label: '闰五月',
  })
  expectLunar('2028-06-27', {
    year: 2028, month: 5, day: 5, leap: true, monthDays: 29,
    monthLabel: '闰五月', dayLabel: '初五', festival: '', label: '初五',
  })
  // 2033 has an unusual 闰冬月 and its lunar year crosses into 2034.
  expectLunar('2033-12-22', {
    year: 2033, month: 11, day: 1, leap: true, monthDays: 29,
    monthLabel: '闰冬月', dayLabel: '初一', festival: '', label: '闰冬月',
  })
  expectLunar('2034-01-20', {
    year: 2033, month: 12, day: 1, leap: false, monthDays: 30,
    monthLabel: '腊月', dayLabel: '初一', festival: '', label: '腊月',
  })
  expectLunar('2034-02-18', {
    year: 2033, month: 12, day: 30, leap: false, monthDays: 30,
    monthLabel: '腊月', dayLabel: '三十', festival: '除夕', label: '除夕',
  })
})

test('lunar conversion crosses Gregorian years and stops at the documented range', () => {
  expectLunar('2023-01-22', {
    year: 2023, month: 1, day: 1, leap: false, monthDays: 29,
    monthLabel: '正月', dayLabel: '初一', festival: '春节', label: '春节',
  })
  expectLunar('2024-12-31', {
    year: 2024, month: 12, day: 1, leap: false, monthDays: 29,
    monthLabel: '腊月', dayLabel: '初一', festival: '', label: '腊月',
  })
  expectLunar('2025-01-01', {
    year: 2024, month: 12, day: 2, leap: false, monthDays: 29,
    monthLabel: '腊月', dayLabel: '初二', festival: '', label: '初二',
  })
  expectLunar('2025-01-07', {
    year: 2024, month: 12, day: 8, leap: false, monthDays: 29,
    monthLabel: '腊月', dayLabel: '初八', festival: '腊八节', label: '腊八节',
  })
  expectLunar('2100-12-31', {
    year: 2100, month: 12, day: 1, leap: false, monthDays: 29,
    monthLabel: '腊月', dayLabel: '初一', festival: '', label: '腊月',
  })
  expectLunar('2101-01-28', {
    year: 2100, month: 12, day: 29, leap: false, monthDays: 29,
    monthLabel: '腊月', dayLabel: '廿九', festival: '除夕', label: '除夕',
  })

  assert.deepEqual(LUNAR_RANGE, { start: '1900-01-31', end: '2101-01-28' })
  for (const outside of ['1900-01-30', '1899-12-31', '2101-01-29', '2101-02-01', '2025-02-29', '2025-13-01', 'not-a-day', '', null, undefined]) {
    assert.equal(lunarDate(outside), null, String(outside))
    assert.equal(lunarLabel(outside), '', String(outside))
    assert.equal(lunarFestival(outside), '', String(outside))
    assert.equal(calendarLabel(outside), '', String(outside))
  }
})

test('Gregorian festivals complement lunar labels without overriding lunar festivals', () => {
  assert.equal(solarFestival('2025-01-01'), '元旦')
  assert.equal(solarFestival('2025-03-08'), '妇女节')
  assert.equal(solarFestival('2025-10-01'), '国庆节')
  assert.equal(solarFestival('2101-01-01'), '元旦')
  assert.equal(solarFestival('2025-01-29'), '')
  assert.equal(solarFestival('2025-02-29'), '')

  // 2025-01-01 is 2024 腊月初二; 国庆节 is shown on 2025-10-01 (八月初十).
  assert.equal(lunarLabel('2025-01-01'), '初二')
  assert.equal(calendarLabel('2025-01-01'), '元旦')
  assert.equal(lunarLabel('2025-10-01'), '初十')
  assert.equal(calendarLabel('2025-10-01'), '国庆节')
  // Lunar festivals win over ordinary lunar text; the 24 solar terms are out of scope.
  assert.equal(calendarLabel('2025-01-29'), '春节')
  assert.equal(calendarLabel('2025-10-06'), '中秋节')
  assert.equal(calendarLabel('2027-02-05'), '除夕')
  // Outside LUNAR_RANGE only a Gregorian festival remains.
  assert.equal(calendarLabel('2101-01-01'), '元旦')
  assert.equal(calendarLabel('2101-01-29'), '')
  assert.equal(calendarLabel('1900-01-01'), '元旦')
})

test('the entire lunar table is internally consistent from 1900 to 2100', () => {
  const festivalCounts = new Map()
  const knownFestivals = new Set(['春节', '元宵节', '端午节', '七夕节', '中秋节', '重阳节', '腊八节', '除夕'])
  const years = []
  let leapMonths = 0
  let previous = null
  let previousDay = ''
  let day = LUNAR_RANGE.start
  let totalDays = 0
  while (day <= LUNAR_RANGE.end) {
    const info = lunarDate(day)
    assert.ok(info, day)
    assert.ok(info.month >= 1 && info.month <= 12, day)
    assert.ok(info.monthDays === 29 || info.monthDays === 30, day)
    assert.ok(info.day >= 1 && info.day <= info.monthDays, day)
    assert.equal(lunarLabel(day), info.label, day)
    assert.equal(lunarFestival(day), info.festival, day)
    assert.ok(knownFestivals.has(info.festival) || info.festival === '', day)
    if (info.leap) assert.equal(info.festival, '', day)
    if (info.festival) festivalCounts.set(info.festival, (festivalCounts.get(info.festival) || 0) + 1)
    if (info.day === 1 && info.leap) leapMonths += 1
    if (info.day === 1) {
      assert.equal(info.dayLabel, '初一', day)
      if (info.month === 1 && !info.leap) {
        assert.equal(info.festival, '春节', day)
        assert.equal(info.label, '春节', day)
        years.push(info.year)
      } else {
        assert.equal(info.label, info.monthLabel, day)
      }
    }
    if (previous) {
      if (info.year === previous.year && info.month === previous.month && info.leap === previous.leap) {
        assert.equal(info.day, previous.day + 1, day)
      } else if (info.year === previous.year) {
        assert.equal(info.day, 1, day)
        assert.equal(previous.day, previous.monthDays, day)
      } else {
        assert.equal(info.year, previous.year + 1, day)
        assert.equal(info.month, 1, day)
        assert.equal(info.leap, false, day)
        assert.equal(info.day, 1, day)
        assert.equal(previous.month, 12, day)
        assert.equal(previous.day, previous.monthDays, day)
        assert.equal(previous.festival, '除夕', day)
      }
    }
    previous = info
    previousDay = day
    day = shiftDay(day, 1)
    totalDays += 1
  }
  assert.equal(previousDay, LUNAR_RANGE.end)
  assert.equal(previous.year, 2100)
  assert.equal(previous.month, 12)
  assert.equal(previous.day, previous.monthDays)
  assert.equal(previous.festival, '除夕')
  assert.equal(years.length, 201)
  assert.equal(years[0], 1900)
  assert.equal(years[years.length - 1], 2100)
  assert.equal(leapMonths, 74)
  assert.ok(totalDays > 73000)
  for (const festival of knownFestivals) {
    assert.equal(festivalCounts.get(festival), 201, festival)
  }
})

test('taskSpan reads all-day, single-day timed and multi-day timed tasks from Task', () => {
  const allDay = baseTask({ id: 'all-day', allDayDate: '2024-02-29' })
  assert.deepEqual(taskSpan(allDay), {
    startDay: '2024-02-29', endDay: '2024-02-29', allDay: true,
    effectiveDay: '2024-02-29', spanDays: 1,
  })
  assert.equal(taskIntersectsDay(allDay, '2024-02-28'), false)
  assert.equal(taskIntersectsDay(allDay, '2024-02-29'), true)
  assert.equal(taskIntersectsDay(allDay, '2024-03-01'), false)
  assert.equal(taskIntersectsDay(allDay, 'not-a-day'), false)

  // Asia/Shanghai date boundaries: 15:59Z is 23:59 in Shanghai, 16:00Z is next day 00:00.
  const dueBeforeMidnight = baseTask({ id: 'due-pm', dueAtUtcMs: Date.parse('2024-02-28T15:59:00Z') })
  const dueAfterMidnight = baseTask({ id: 'due-am', dueAtUtcMs: Date.parse('2024-02-28T16:00:00Z') })
  assert.deepEqual(taskSpan(dueBeforeMidnight), {
    startDay: '2024-02-28', endDay: '2024-02-28', allDay: false,
    effectiveDay: '2024-02-28', spanDays: 1,
  })
  assert.deepEqual(taskSpan(dueAfterMidnight), {
    startDay: '2024-02-29', endDay: '2024-02-29', allDay: false,
    effectiveDay: '2024-02-29', spanDays: 1,
  })

  const startOnly = baseTask({ id: 'start-only', startAtUtcMs: Date.parse('2024-02-28T23:30:00+08:00') })
  assert.equal(taskSpan(startOnly).startDay, '2024-02-28')
  assert.equal(taskSpan(startOnly).allDay, false)

  const multiDay = timedTask('2024-12-31T23:00:00+08:00', '2025-01-02T01:30:00+08:00')
  assert.deepEqual(taskSpan(multiDay), {
    startDay: '2024-12-31', endDay: '2025-01-02', allDay: false,
    effectiveDay: '2025-01-02', spanDays: 3,
  })
  assert.equal(taskIntersectsDay(multiDay, '2024-12-30'), false)
  assert.equal(taskIntersectsDay(multiDay, '2024-12-31'), true)
  assert.equal(taskIntersectsDay(multiDay, '2025-01-01'), true)
  assert.equal(taskIntersectsDay(multiDay, '2025-01-02'), true)
  assert.equal(taskIntersectsDay(multiDay, '2025-01-03'), false)

  // effectiveDate stays authoritative for the effective day, as in taskDay().
  const overridden = baseTask({ id: 'overridden', allDayDate: '2024-02-29', effectiveDate: '2024-03-01' })
  assert.deepEqual(taskSpan(overridden), {
    startDay: '2024-03-01', endDay: '2024-03-01', allDay: true,
    effectiveDay: '2024-03-01', spanDays: 1,
  })
  assert.equal(taskIntersectsDay(overridden, '2024-03-01'), true)
  assert.equal(taskIntersectsDay(overridden, '2024-02-29'), false)

  // A recurring occurrence's effectiveDate agrees with its shifted due date.
  const withEffective = { ...multiDay, effectiveDate: '2025-01-02' }
  assert.deepEqual(taskSpan(withEffective), taskSpan(multiDay))

  // Invalid start > due falls back to the effective day instead of throwing.
  const reversed = baseTask({
    id: 'reversed',
    startAtUtcMs: Date.parse('2024-03-02T00:00:00Z'),
    dueAtUtcMs: Date.parse('2024-03-01T00:00:00Z'),
  })
  assert.deepEqual(taskSpan(reversed), {
    startDay: '2024-03-01', endDay: '2024-03-01', allDay: false,
    effectiveDay: '2024-03-01', spanDays: 1,
  })

  const undated = baseTask({ id: 'undated' })
  assert.equal(taskSpan(undated), null)
  assert.equal(taskIntersectsDay(undated, '2024-02-29'), false)
  assert.equal(taskSegmentOnDay(undated, '2024-02-29'), null)
  assert.deepEqual(expandTaskDays(undated, ['2024-02-29']), [])
})

test('multi-day tasks expand across calendar days with start/end segment flags', () => {
  const timed = timedTask('2024-02-28T23:00:00+08:00', '2024-03-01T01:30:00+08:00')
  const allDay = baseTask({ id: 'all-day', allDayDate: '2024-02-29' })
  const grid = calendarDays('2024-02-01')
  assert.equal(grid.length, 42)
  assert.equal(grid[0], '2024-01-29')
  assert.equal(grid[grid.length - 1], '2024-03-10')

  const segments = expandTaskDays(timed, grid)
  assert.deepEqual(segments.map(segment => segment.day), ['2024-02-28', '2024-02-29', '2024-03-01'])
  assert.deepEqual(segments.map(segment => ({
    isStart: segment.isStart, isEnd: segment.isEnd,
    continuesBefore: segment.continuesBefore, continuesAfter: segment.continuesAfter,
    spanDays: segment.spanDays, allDay: segment.allDay,
  })), [
    { isStart: true, isEnd: false, continuesBefore: false, continuesAfter: true, spanDays: 3, allDay: false },
    { isStart: false, isEnd: false, continuesBefore: true, continuesAfter: true, spanDays: 3, allDay: false },
    { isStart: false, isEnd: true, continuesBefore: true, continuesAfter: false, spanDays: 3, allDay: false },
  ])
  for (const segment of segments) assert.equal(segment.task, timed)

  const middle = taskSegmentOnDay(timed, '2024-02-29')
  assert.ok(middle)
  assert.equal(middle.day, '2024-02-29')
  assert.equal(middle.isStart, false)
  assert.equal(middle.isEnd, false)
  assert.equal(middle.continuesBefore, true)
  assert.equal(middle.continuesAfter, true)
  assert.equal(taskSegmentOnDay(timed, '2024-03-02'), null)
  assert.equal(taskSegmentOnDay(timed, 'bad'), null)

  // Input order wins, duplicates collapse and invalid/outside days disappear.
  const unordered = expandTaskDays(timed, [
    '2024-03-01', '2024-02-28', '2024-02-28', '2024-02-29', '2024-04-01', 'bad',
  ])
  assert.deepEqual(unordered.map(segment => segment.day), ['2024-03-01', '2024-02-28', '2024-02-29'])

  const byDay = expandTasksByDay([allDay, timed, baseTask({ id: 'undated' })], grid)
  assert.equal(byDay.size, 42)
  assert.deepEqual([...byDay.keys()][0], '2024-01-29')
  assert.deepEqual([...byDay.keys()][41], '2024-03-10')
  assert.deepEqual(byDay.get('2024-02-27'), [])
  assert.deepEqual(byDay.get('2024-02-28').map(segment => segment.task.id), ['timed'])
  assert.deepEqual(byDay.get('2024-02-29').map(segment => segment.task.id), ['all-day', 'timed'])
  assert.deepEqual(byDay.get('2024-03-01').map(segment => segment.task.id), ['timed'])
  assert.deepEqual(byDay.get('2024-03-02'), [])
  assert.equal(byDay.get('2024-02-29')[1].continuesBefore, true)

  const filtered = expandTasksByDay([timed], ['bad', '2024-02-29', '2024-02-29'])
  assert.deepEqual([...filtered.keys()], ['2024-02-29'])
  assert.equal(filtered.get('2024-02-29').length, 1)
})

test('dragging a task to a day keeps local clock times and multi-day duration', () => {
  const allDay = baseTask({ id: 'all-day', allDayDate: '2024-02-29' })
  const undated = baseTask({ id: 'undated' })
  const timed = timedTask('2024-12-31T23:00:00+08:00', '2025-01-02T01:30:00+08:00')

  assert.deepEqual(rescheduleTaskToDay(allDay, '2024-03-05'), {
    allDayDate: '2024-03-05', startAtUtcMs: null, dueAtUtcMs: null,
  })
  assert.deepEqual(rescheduleTaskToDay(undated, '2024-03-05'), {
    allDayDate: '2024-03-05', startAtUtcMs: null, dueAtUtcMs: null,
  })

  // Target 2025-01-05 aligns the effective/due day (2025-01-02) and shifts both times by 3 days.
  const moved = rescheduleTaskToDay(timed, '2025-01-05')
  assert.deepEqual(Object.keys(moved).sort(), ['allDayDate', 'dueAtUtcMs', 'startAtUtcMs'])
  assert.deepEqual(moved, {
    allDayDate: null,
    startAtUtcMs: timed.startAtUtcMs + 3 * DAY_MS,
    dueAtUtcMs: timed.dueAtUtcMs + 3 * DAY_MS,
  })
  assert.deepEqual(localTime(moved.startAtUtcMs), { date: '2025-01-03', time: '23:00' })
  assert.deepEqual(localTime(moved.dueAtUtcMs), { date: '2025-01-05', time: '01:30' })
  assert.equal(moved.dueAtUtcMs - moved.startAtUtcMs, timed.dueAtUtcMs - timed.startAtUtcMs)
  assert.deepEqual(taskSpan({ ...timed, ...moved }), {
    startDay: '2025-01-03', endDay: '2025-01-05', allDay: false,
    effectiveDay: '2025-01-05', spanDays: 3,
  })

  // Grabbing the start segment moves that day to 2025-01-05 (shift by 5 days).
  const fromStart = rescheduleTaskFromDay(timed, '2024-12-31', '2025-01-05')
  assert.deepEqual(localTime(fromStart.startAtUtcMs), { date: '2025-01-05', time: '23:00' })
  assert.deepEqual(localTime(fromStart.dueAtUtcMs), { date: '2025-01-07', time: '01:30' })
  assert.equal(fromStart.dueAtUtcMs - fromStart.startAtUtcMs, timed.dueAtUtcMs - timed.startAtUtcMs)
  assert.deepEqual(taskSpan({ ...timed, ...fromStart }), {
    startDay: '2025-01-05', endDay: '2025-01-07', allDay: false,
    effectiveDay: '2025-01-07', spanDays: 3,
  })

  // Grabbing the middle day (2025-01-01) keeps the grab offset: new span starts 2025-01-04.
  const fromMiddle = rescheduleTaskFromDay(timed, '2025-01-01', '2025-01-05')
  assert.deepEqual(localTime(fromMiddle.startAtUtcMs), { date: '2025-01-04', time: '23:00' })
  assert.deepEqual(localTime(fromMiddle.dueAtUtcMs), { date: '2025-01-06', time: '01:30' })

  // A day outside the task falls back to aligning the effective day.
  assert.deepEqual(rescheduleTaskFromDay(timed, '2024-12-30', '2025-01-05'), moved)
  assert.deepEqual(rescheduleTaskFromDay(allDay, '2024-02-29', '2024-03-08'), {
    allDayDate: '2024-03-08', startAtUtcMs: null, dueAtUtcMs: null,
  })
  assert.deepEqual(rescheduleTaskFromDay(allDay, '2024-02-29', '2024-02-29'), {
    allDayDate: '2024-02-29', startAtUtcMs: null, dueAtUtcMs: null,
  })

  assert.deepEqual(shiftTaskSchedule(timed, 0), {
    allDayDate: null, startAtUtcMs: timed.startAtUtcMs, dueAtUtcMs: timed.dueAtUtcMs,
  })
  assert.deepEqual(shiftTaskSchedule(timed, -1), {
    allDayDate: null,
    startAtUtcMs: timed.startAtUtcMs - DAY_MS,
    dueAtUtcMs: timed.dueAtUtcMs - DAY_MS,
  })
  assert.deepEqual(shiftTaskSchedule(allDay, -1), {
    allDayDate: '2024-02-28', startAtUtcMs: null, dueAtUtcMs: null,
  })
  assert.deepEqual(shiftTaskSchedule(undated, 3), {
    allDayDate: null, startAtUtcMs: null, dueAtUtcMs: null,
  })

  assert.throws(() => rescheduleTaskToDay(timed, '2025-02-29'), RangeError)
  assert.throws(() => rescheduleTaskFromDay(timed, 'bad', '2025-01-05'), RangeError)
  assert.throws(() => rescheduleTaskFromDay(timed, '2025-01-05', 'bad'), RangeError)
  assert.throws(() => shiftTaskSchedule(timed, 1.5), RangeError)
  assert.throws(() => shiftTaskSchedule(timed, NaN), RangeError)
})

test('all-day ranges expand and move as a whole without losing their duration', () => {
  const range = baseTask({ id: 'all-day-range', allDayDate: '2024-02-28', allDayEndDate: '2024-03-01' })
  assert.deepEqual(taskSpan(range), {
    startDay: '2024-02-28', endDay: '2024-03-01', allDay: true,
    effectiveDay: '2024-02-28', spanDays: 3,
  })
  const segments = expandTaskDays(range, ['2024-02-27', '2024-02-28', '2024-02-29', '2024-03-01', '2024-03-02'])
  assert.deepEqual(segments.map(segment => segment.day), ['2024-02-28', '2024-02-29', '2024-03-01'])
  assert.deepEqual(segments.map(segment => [segment.isStart, segment.isEnd, segment.allDay]), [
    [true, false, true], [false, false, true], [false, true, true],
  ])
  assert.deepEqual(rescheduleTaskToDay(range, '2024-03-05'), {
    allDayDate: '2024-03-05', allDayEndDate: '2024-03-07', startAtUtcMs: null, dueAtUtcMs: null,
  })
  assert.deepEqual(rescheduleTaskFromDay(range, '2024-02-29', '2024-03-04'), {
    allDayDate: '2024-03-03', allDayEndDate: '2024-03-05', startAtUtcMs: null, dueAtUtcMs: null,
  })
  assert.deepEqual(shiftTaskSchedule(range, 0), {
    allDayDate: '2024-02-28', allDayEndDate: '2024-03-01', startAtUtcMs: null, dueAtUtcMs: null,
  })
  assert.deepEqual(taskSpan({ ...range, allDayEndDate: '2024-02-01' }), {
    startDay: '2024-02-28', endDay: '2024-02-28', allDay: true,
    effectiveDay: '2024-02-28', spanDays: 1,
  })
})

test('calendar module stays offline and avoids Intl calendar APIs', () => {
  const source = readFileSync(new URL('../src/calendar.ts', import.meta.url), 'utf8')
  assert.equal(/\bIntl\./.test(source), false)
  assert.equal(/Segmenter|XMLHttpRequest|fetch\s*\(/.test(source), false)
  assert.equal(/from\s+['"]node:/.test(source), false)
})
