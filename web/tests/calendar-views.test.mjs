import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { test } from 'node:test'
import {
  AGENDA_DAYS, MULTI_DAY_OPTIONS, MULTI_WEEK_OPTIONS, PRIMARY_CALENDAR_VIEWS,
  filterCalendarTasks, isWeekendDay, multiDayRowLabel, multiWeekRowLabel, multiWeekRows,
  normalizeCalendarWeeks, normalizeMultiDays, normalizeMultiWeeks, rawViewDays,
  shiftViewAnchor, shortcutViewMode, triggerLabel, viewDays, viewTitle, weekdayLabel, yearMonths,
} from '../src/calendar-views.ts'

const OPTIONS = { multiDays: 3, multiWeeks: 5 }

test('primary views and range option families expose the expected complete menu choices', () => {
  assert.deepEqual(PRIMARY_CALENDAR_VIEWS.map(view => [view.mode, view.label, view.hint]), [
    ['day', '日', 'D/1'],
    ['week', '周', 'W/2'],
    ['month', '月', 'M/3'],
    ['year', '年', 'Y/4'],
    ['agenda', '日程', 'A/5'],
  ])
  assert.deepEqual(MULTI_DAY_OPTIONS, [2, 3, 4, 5, 6, 7])
  assert.deepEqual(MULTI_WEEK_OPTIONS, [2, 3, 4, 5, 6])
  assert.equal(AGENDA_DAYS, 30)
  for (const view of PRIMARY_CALENDAR_VIEWS) {
    assert.equal(shortcutViewMode(view.keys[0]), view.mode)
    assert.equal(shortcutViewMode(view.keys[1]), view.mode)
    assert.equal(shortcutViewMode(view.keys[0].toUpperCase()), view.mode)
  }
  assert.equal(shortcutViewMode('o'), '')
})

test('range values are normalized to real multi-day and multi-week families', () => {
  for (const days of MULTI_DAY_OPTIONS) assert.equal(normalizeMultiDays(days), days)
  assert.equal(normalizeMultiDays(1), 3)
  assert.equal(normalizeMultiDays(8), 3)
  assert.equal(normalizeMultiDays('4'), 4)
  assert.equal(normalizeMultiDays(null), 3)
  for (const weeks of MULTI_WEEK_OPTIONS) assert.equal(normalizeMultiWeeks(weeks), weeks)
  assert.equal(normalizeMultiWeeks(1), 5)
  assert.equal(normalizeMultiWeeks(7), 5)
  assert.equal(normalizeMultiWeeks('2'), 2)
  assert.equal(normalizeMultiWeeks(undefined), 5)
  assert.equal(normalizeCalendarWeeks(4), 4)
  assert.equal(normalizeCalendarWeeks(6), 6)
  assert.equal(normalizeCalendarWeeks(9), 5)
})

test('view days cover one day, multi-day, Monday-first week, multi-week, month, year and agenda', () => {
  assert.deepEqual(rawViewDays('day', '2026-12-27', OPTIONS), ['2026-12-27'])
  assert.deepEqual(rawViewDays('multi-day', '2026-12-30', { multiDays: 4, multiWeeks: 5 }), [
    '2026-12-30', '2026-12-31', '2027-01-01', '2027-01-02',
  ])
  const week = rawViewDays('week', '2026-12-27', OPTIONS)
  assert.equal(week.length, 7)
  assert.equal(week[0], '2026-12-21')
  assert.equal(week[6], '2026-12-27')

  const twoWeeks = rawViewDays('multi-week', '2026-12-31', { multiDays: 3, multiWeeks: 2 })
  assert.equal(twoWeeks.length, 14)
  assert.equal(twoWeeks[0], '2026-12-28')
  assert.equal(twoWeeks[13], '2027-01-10')

  const month = rawViewDays('month', '2026-12-01', OPTIONS)
  assert.equal(month.length, 42)
  assert.equal(month[0], '2026-11-30')
  assert.equal(month[41], '2027-01-10')

  const year2024 = rawViewDays('year', '2024-06-15', OPTIONS)
  assert.equal(year2024.length, 366)
  assert.equal(year2024[0], '2024-01-01')
  assert.equal(year2024[year2024.length - 1], '2024-12-31')
  assert.equal(rawViewDays('year', '2026-06-15', OPTIONS).length, 365)

  const agenda = rawViewDays('agenda', '2026-12-27', OPTIONS)
  assert.equal(agenda.length, 30)
  assert.equal(agenda[0], '2026-12-27')
  assert.equal(agenda[29], '2027-01-25')
  assert.deepEqual(rawViewDays('day', 'bad', OPTIONS), [])
})

test('weekend filtering keeps complete five-day weeks for ranges and agenda', () => {
  assert.equal(isWeekendDay('2026-12-25'), false)
  assert.equal(isWeekendDay('2026-12-26'), true)
  assert.equal(isWeekendDay('2026-12-27'), true)
  assert.equal(weekdayLabel('2026-12-21'), '周一')
  assert.equal(weekdayLabel('2026-12-27'), '周日')
  assert.equal(weekdayLabel('bad'), '')

  const weekdays = viewDays('week', '2026-12-27', OPTIONS, true)
  assert.deepEqual(weekdays, ['2026-12-21', '2026-12-22', '2026-12-23', '2026-12-24', '2026-12-25'])

  const rows = multiWeekRows('2026-12-31', 2, true)
  assert.deepEqual(rows, [
    ['2026-12-28', '2026-12-29', '2026-12-30', '2026-12-31', '2027-01-01'],
    ['2027-01-04', '2027-01-05', '2027-01-06', '2027-01-07', '2027-01-08'],
  ])
  assert.equal(multiWeekRows('2026-12-31', 2, false).length, 2)
  assert.equal(multiWeekRows('2026-12-31', 2, false)[1][0], '2027-01-04')
  assert.deepEqual(multiWeekRows('bad', 2, false), [])

  const agenda = viewDays('agenda', '2026-12-24', OPTIONS, true)
  assert.equal(agenda.length, 22)
  assert.ok(agenda.every(day => !isWeekendDay(day)))
})

test('navigation shifts by the active view range without changing clock or date semantics', () => {
  assert.equal(shiftViewAnchor('day', '2026-12-27', 1, OPTIONS), '2026-12-28')
  assert.equal(shiftViewAnchor('day', '2026-12-27', -1, OPTIONS), '2026-12-26')
  assert.equal(shiftViewAnchor('multi-day', '2026-12-27', 1, { multiDays: 4, multiWeeks: 5 }), '2026-12-31')
  assert.equal(shiftViewAnchor('multi-day', '2026-12-27', -1, { multiDays: 4, multiWeeks: 5 }), '2026-12-23')
  assert.equal(shiftViewAnchor('week', '2026-12-27', 1, OPTIONS), '2027-01-03')
  assert.equal(shiftViewAnchor('week', '2026-12-27', -1, OPTIONS), '2026-12-20')
  assert.equal(shiftViewAnchor('multi-week', '2026-12-31', 1, { multiDays: 3, multiWeeks: 2 }), '2027-01-14')
  assert.equal(shiftViewAnchor('month', '2026-01-31', 1, OPTIONS), '2026-02-28')
  assert.equal(shiftViewAnchor('month', '2024-01-31', 1, OPTIONS), '2024-02-29')
  assert.equal(shiftViewAnchor('year', '2024-02-29', 1, OPTIONS), '2025-02-28')
  assert.equal(shiftViewAnchor('year', '2024-02-29', -1, OPTIONS), '2023-02-28')
  assert.equal(shiftViewAnchor('agenda', '2026-12-01', 1, OPTIONS), '2026-12-31')
  assert.equal(shiftViewAnchor('agenda', '2026-12-01', -1, OPTIONS), '2026-11-01')
})

test('titles summarize ranges concisely and preserve the existing month heading', () => {
  assert.equal(viewTitle('month', '2026-12-27', OPTIONS), '2026年12月')
  assert.equal(viewTitle('year', '2026-12-27', OPTIONS), '2026年')
  assert.equal(viewTitle('day', '2026-12-27', OPTIONS), '2026年12月27日 周日')
  assert.equal(viewTitle('multi-day', '2026-12-27', { multiDays: 2, multiWeeks: 5 }), '2026年12月27日 – 28日')
  assert.equal(viewTitle('multi-day', '2026-12-30', { multiDays: 3, multiWeeks: 5 }), '2026年12月30日 – 2027年1月1日')
  assert.equal(viewTitle('week', '2026-12-21', OPTIONS), '2026年12月21日 – 27日')
  assert.equal(viewTitle('multi-week', '2026-12-21', { multiDays: 3, multiWeeks: 2 }), '2026年12月21日 – 2027年1月3日')
  assert.equal(viewTitle('agenda', '2026-12-27', OPTIONS), '2026年12月27日 – 2027年1月25日')
})

test('trigger and submenu labels show the active range and keep the month trigger in N周 form', () => {
  assert.equal(triggerLabel('day', 5, OPTIONS), '1日')
  assert.equal(triggerLabel('multi-day', 5, { multiDays: 4, multiWeeks: 5 }), '4日')
  assert.equal(triggerLabel('week', 5, OPTIONS), '1周')
  assert.equal(triggerLabel('month', 5, OPTIONS), '5周')
  assert.equal(triggerLabel('month', 4, OPTIONS), '4周')
  assert.equal(triggerLabel('month', 6, OPTIONS), '6周')
  assert.equal(triggerLabel('multi-week', 5, { multiDays: 3, multiWeeks: 2 }), '2周')
  assert.equal(triggerLabel('year', 5, OPTIONS), '年')
  assert.equal(triggerLabel('agenda', 5, OPTIONS), '日程')
  assert.equal(multiDayRowLabel('multi-day', { multiDays: 6, multiWeeks: 5 }), '6日')
  assert.equal(multiDayRowLabel('month', { multiDays: 6, multiWeeks: 5 }), '1日')
  assert.equal(multiWeekRowLabel({ multiDays: 3, multiWeeks: 3 }), '3周')
  assert.deepEqual(yearMonths('2026-12-27').map(month => month.slice(5)), [
    '01', '02', '03', '04', '05', '06', '07', '08', '09', '10', '11', '12',
  ])
})

test('calendar search filters title, body, tags and checklist with all terms required', () => {
  const base = { id: 't', body: '', completed: false, revision: '1', listId: 'inbox', desktopOpen: false, starred: false, kind: 'task', attachments: [] }
  const tasks = [
    { ...base, id: 'a', title: '准备周会材料', body: '整理项目进度', tags: ['工作'], checklist: [{ id: 'c1', text: '打印名单', done: false }] },
    { ...base, id: 'b', title: '购买牛奶', body: '超市', tags: ['生活'] },
    { ...base, id: 'c', title: '整理会议纪要', body: '周会', tags: [] },
  ]
  assert.deepEqual(filterCalendarTasks(tasks, '').map(task => task.id), ['a', 'b', 'c'])
  assert.deepEqual(filterCalendarTasks(tasks, '周会').map(task => task.id), ['a', 'c'])
  assert.deepEqual(filterCalendarTasks(tasks, '项目 打印').map(task => task.id), ['a'])
  assert.deepEqual(filterCalendarTasks(tasks, '生活 牛奶').map(task => task.id), ['b'])
  assert.deepEqual(filterCalendarTasks(tasks, '不存在'), [])
  const copy = filterCalendarTasks(tasks, '')
  copy.pop()
  assert.equal(tasks.length, 3)
})

test('MonthView wires the complete menu, range submenus and more actions to existing calendar data', () => {
  const source = readFileSync(new URL('../src/MonthView.vue', import.meta.url), 'utf8')
  const css = readFileSync(new URL('../src/calendar.css', import.meta.url), 'utf8')
  for (const token of [
    'PRIMARY_CALENDAR_VIEWS', 'MULTI_DAY_OPTIONS', 'MULTI_WEEK_OPTIONS',
    '多日视图', '多周视图', '搜索任务', '隐藏周末', '显示周末', '显示已完成', '隐藏已完成', '刷新',
    'calendar-view-menu', 'calendar-more', 'calendar-submenu', 'calendar-search-bar',
    'calendar-range-grid', 'calendar-agenda-scroll', 'calendar-year-scroll',
    'expandTasksByDay', 'rescheduleTaskFromDay', 'entryStyle', 'store.calendarViewTasks',
  ]) {
    assert.ok(source.includes(token), `MonthView must wire ${token}`)
  }
  assert.ok(source.includes('ref="root"') && source.includes('class="icon-button today-button"') && source.includes('class="month-dot"'))
  assert.ok(!/\bplaceholder\b/i.test(source.replace(/placeholder="[^"]*"/g, '')), 'no placeholder mode branches')
  assert.match(css, /\.month-view \.week-menu\.calendar-view-menu \.popup\s*\{[^}]*width:\s*192px/)
  assert.match(css, /border-radius:\s*12px/)
  assert.match(css, /\.calendar-submenu\s*\{[^}]*display:\s*none/)
  assert.match(source, /@mouseenter="submenu = 'weeks'" @focus="submenu = 'weeks'"/)
  assert.match(css, /\.calendar-submenu-wrap\.is-open > \.calendar-submenu\s*\{[^}]*display:\s*block/)
})
