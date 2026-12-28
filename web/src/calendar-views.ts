import type { Task } from './api.ts'
import { isoWeekStart, isoWeekday, isValidDay } from './calendar.ts'
import { calendarDays, shiftDay, shiftMonth } from './views.ts'

// Pure view-mode and range helpers for the calendar toolbar. All dates are
// YYYY-MM-DD strings and all arithmetic is UTC day arithmetic, matching
// calendar.ts, so Node tests do not need a browser or a time zone.

export type CalendarViewMode =
  | 'day'
  | 'multi-day'
  | 'week'
  | 'month'
  | 'multi-week'
  | 'year'
  | 'agenda'

export interface CalendarViewOptions {
  readonly multiDays: number
  readonly multiWeeks: number
}

export interface PrimaryCalendarView {
  readonly mode: Exclude<CalendarViewMode, 'multi-day' | 'multi-week'>
  readonly label: string
  readonly hint: string
  readonly keys: readonly string[]
}

export const PRIMARY_CALENDAR_VIEWS: readonly PrimaryCalendarView[] = [
  { mode: 'day', label: '日', hint: 'D/1', keys: ['d', '1'] },
  { mode: 'week', label: '周', hint: 'W/2', keys: ['w', '2'] },
  { mode: 'month', label: '月', hint: 'M/3', keys: ['m', '3'] },
  { mode: 'year', label: '年', hint: 'Y/4', keys: ['y', '4'] },
  { mode: 'agenda', label: '日程', hint: 'A/5', keys: ['a', '5'] },
]

/** Multi-day ranges intentionally stop before a full week; week view starts on Monday. */
export const MULTI_DAY_OPTIONS: readonly number[] = [2, 3, 4, 5, 6, 7]
/** Multi-week ranges include the existing 4/5/6-week preference plus shorter ranges. */
export const MULTI_WEEK_OPTIONS: readonly number[] = [2, 3, 4, 5, 6]
export const AGENDA_DAYS = 30

export const MIN_MULTI_DAY = 2
export const MAX_MULTI_DAY = 7
export const MIN_MULTI_WEEK = 2
export const MAX_MULTI_WEEK = 6

export function normalizeMultiDays(value: unknown): number {
  const number = typeof value === 'number' ? value : Number(value)
  return Number.isInteger(number) && number >= MIN_MULTI_DAY && number <= MAX_MULTI_DAY
    ? number : 3
}

export function normalizeMultiWeeks(value: unknown): number {
  const number = typeof value === 'number' ? value : Number(value)
  return Number.isInteger(number) && number >= MIN_MULTI_WEEK && number <= MAX_MULTI_WEEK
    ? number : 5
}

export function normalizeCalendarWeeks(value: unknown): number {
  const number = typeof value === 'number' ? value : Number(value)
  return Number.isInteger(number) && number >= MIN_MULTI_WEEK && number <= MAX_MULTI_WEEK
    ? number : 5
}

export function isWeekendDay(day: string): boolean {
  if (!isValidDay(day)) return false
  const weekday = isoWeekday(day)
  return weekday === 6 || weekday === 7
}

const WEEKDAY_LABELS = ['', '周一', '周二', '周三', '周四', '周五', '周六', '周日']

export function weekdayLabel(day: string): string {
  return isValidDay(day) ? WEEKDAY_LABELS[isoWeekday(day)] : ''
}

function filterWeekends(days: readonly string[], hideWeekends: boolean): string[] {
  return hideWeekends ? days.filter(day => !isWeekendDay(day)) : days.slice()
}

/** Raw date list for a view. Month is the 42-cell Monday-first grid; year is Jan 1..Dec 31. */
export function rawViewDays(mode: CalendarViewMode, anchor: string, options: CalendarViewOptions): string[] {
  if (!isValidDay(anchor)) return []
  switch (mode) {
    case 'day':
      return [anchor]
    case 'multi-day': {
      const count = normalizeMultiDays(options.multiDays)
      return Array.from({ length: count }, (_, index) => shiftDay(anchor, index))
    }
    case 'week': {
      const start = isoWeekStart(anchor)
      return Array.from({ length: 7 }, (_, index) => shiftDay(start, index))
    }
    case 'month':
      return calendarDays(anchor)
    case 'multi-week': {
      const weeks = normalizeMultiWeeks(options.multiWeeks)
      const start = isoWeekStart(anchor)
      return Array.from({ length: weeks * 7 }, (_, index) => shiftDay(start, index))
    }
    case 'year': {
      const year = Number(anchor.slice(0, 4))
      const start = `${anchor.slice(0, 4)}-01-01`
      const end = Date.UTC(year, 11, 31)
      const begin = Date.UTC(year, 0, 1)
      const count = Math.round((end - begin) / 86400000) + 1
      return Array.from({ length: count }, (_, index) => shiftDay(start, index))
    }
    case 'agenda':
      return Array.from({ length: AGENDA_DAYS }, (_, index) => shiftDay(anchor, index))
  }
}

/** Date list for a view with optional weekend filtering. */
export function viewDays(
  mode: CalendarViewMode,
  anchor: string,
  options: CalendarViewOptions,
  hideWeekends = false,
): string[] {
  return filterWeekends(rawViewDays(mode, anchor, options), hideWeekends)
}

/** One Monday-first row per week for the multi-week view. */
export function multiWeekRows(anchor: string, weeks: number, hideWeekends = false): string[][] {
  if (!isValidDay(anchor)) return []
  const count = normalizeMultiWeeks(weeks)
  const start = isoWeekStart(anchor)
  return Array.from({ length: count }, (_, week) => {
    const row = Array.from({ length: 7 }, (_, day) => shiftDay(start, week * 7 + day))
    return filterWeekends(row, hideWeekends)
  })
}

/** The 12 YYYY-MM keys for the year containing anchor. */
export function yearMonths(anchor: string): string[] {
  if (!isValidDay(anchor)) return []
  const year = anchor.slice(0, 4)
  return Array.from({ length: 12 }, (_, index) => `${year}-${String(index + 1).padStart(2, '0')}`)
}

export function shiftViewAnchor(
  mode: CalendarViewMode,
  anchor: string,
  direction: number,
  options: CalendarViewOptions,
): string {
  if (!isValidDay(anchor)) return anchor
  const step = direction < 0 ? -1 : 1
  switch (mode) {
    case 'day':
      return shiftDay(anchor, step)
    case 'multi-day':
      return shiftDay(anchor, step * normalizeMultiDays(options.multiDays))
    case 'week':
      return shiftDay(anchor, step * 7)
    case 'month':
      return shiftMonth(anchor, step)
    case 'multi-week':
      return shiftDay(anchor, step * 7 * normalizeMultiWeeks(options.multiWeeks))
    case 'year':
      return shiftMonth(anchor, step * 12)
    case 'agenda':
      return shiftDay(anchor, step * AGENDA_DAYS)
  }
}

function fullDate(day: string): string {
  return `${day.slice(0, 4)}年${Number(day.slice(5, 7))}月${Number(day.slice(8))}日`
}

function dateRangeTitle(start: string, end: string): string {
  if (start === end) return fullDate(start)
  const sameYear = start.slice(0, 4) === end.slice(0, 4)
  const sameMonth = sameYear && start.slice(5, 7) === end.slice(5, 7)
  if (sameMonth) return `${fullDate(start)} – ${Number(end.slice(8))}日`
  if (sameYear) {
    return `${fullDate(start)} – ${Number(end.slice(5, 7))}月${Number(end.slice(8))}日`
  }
  return `${fullDate(start)} – ${fullDate(end)}`
}

export function viewTitle(mode: CalendarViewMode, anchor: string, options: CalendarViewOptions): string {
  if (!isValidDay(anchor)) return ''
  if (mode === 'month') return `${anchor.slice(0, 4)}年${Number(anchor.slice(5, 7))}月`
  if (mode === 'year') return `${anchor.slice(0, 4)}年`
  if (mode === 'day') return `${fullDate(anchor)} ${weekdayLabel(anchor)}`
  if (mode === 'week') {
    const days = rawViewDays('week', anchor, options)
    return dateRangeTitle(days[0], days[days.length - 1])
  }
  const days = rawViewDays(mode, anchor, options)
  if (!days.length) return ''
  return dateRangeTitle(days[0], days[days.length - 1])
}

/** Compact label shown on the toolbar trigger. Month keeps the persisted N周 label. */
export function triggerLabel(mode: CalendarViewMode, calendarWeeks: number, options: CalendarViewOptions): string {
  switch (mode) {
    case 'day':
      return '1日'
    case 'multi-day':
      return `${normalizeMultiDays(options.multiDays)}日`
    case 'week':
      return '1周'
    case 'month':
      return `${normalizeCalendarWeeks(calendarWeeks)}周`
    case 'multi-week':
      return `${normalizeMultiWeeks(options.multiWeeks)}周`
    case 'year':
      return '年'
    case 'agenda':
      return '日程'
  }
}

export function multiDayRowLabel(mode: CalendarViewMode, options: CalendarViewOptions): string {
  return mode === 'multi-day' ? `${normalizeMultiDays(options.multiDays)}日` : '1日'
}

export function multiWeekRowLabel(options: CalendarViewOptions): string {
  return `${normalizeMultiWeeks(options.multiWeeks)}周`
}

export function shortcutViewMode(key: string): CalendarViewMode | '' {
  const normalized = key.toLowerCase()
  for (const view of PRIMARY_CALENDAR_VIEWS) {
    if (view.keys.indexOf(normalized) !== -1) return view.mode
  }
  return ''
}

/** Local calendar search: every whitespace-separated term must match some task text. */
export function filterCalendarTasks(tasks: readonly Task[], query: string): Task[] {
  const terms = query.trim().toLowerCase().split(/\s+/).filter(Boolean)
  if (!terms.length) return tasks.slice()
  return tasks.filter(task => {
    const checklist = (task.checklist || []).map(item => item.text).join(' ')
    const text = [task.title, task.body || '', (task.tags || []).join(' '), checklist].join('\n').toLowerCase()
    return terms.every(term => text.indexOf(term) !== -1)
  })
}
