import assert from 'node:assert/strict'
import { execFileSync } from 'node:child_process'
import { readFileSync } from 'node:fs'
import { test } from 'node:test'
import { fileURLToPath } from 'node:url'
import { holidayCoverage, holidayKind } from '../src/holidays.ts'

// Notices: 2026 国办发明电〔2025〕7号, 2027 国办发明电〔2026〕10号 (see holidays.ts).
const HOLIDAYS = {
  2026: [
    ['2026-01-01', '2026-01-03'], ['2026-02-15', '2026-02-23'], ['2026-04-04', '2026-04-06'],
    ['2026-05-01', '2026-05-05'], ['2026-06-19', '2026-06-21'], ['2026-09-25', '2026-09-27'],
    ['2026-10-01', '2026-10-07'],
  ],
  2027: [
    ['2027-01-01', '2027-01-03'], ['2027-02-05', '2027-02-13'], ['2027-04-03', '2027-04-05'],
    ['2027-05-01', '2027-05-05'], ['2027-06-09', '2027-06-09'], ['2027-09-15', '2027-09-15'],
    ['2027-10-01', '2027-10-07'],
  ],
}
const WORKDAYS = {
  2026: ['2026-01-04', '2026-02-14', '2026-02-28', '2026-05-09', '2026-09-20', '2026-10-10'],
  2027: ['2027-01-31', '2027-02-14', '2027-05-08', '2027-09-26', '2027-10-09'],
}

const DAY_MS = 86400000
const day = ms => new Date(ms).toISOString().slice(0, 10)
const inside = (date, [start, end]) => date >= start && date <= end
const weekend = date => [0, 6].includes(new Date(date).getUTCDay())

test('every notice range is a contiguous block of days off, bordered by non-holidays', () => {
  for (const ranges of Object.values(HOLIDAYS)) {
    for (const range of ranges) {
      for (let ms = Date.parse(range[0]); ms <= Date.parse(range[1]); ms += DAY_MS) {
        assert.equal(holidayKind(day(ms)), 'holiday', day(ms))
      }
      assert.notEqual(holidayKind(day(Date.parse(range[0]) - DAY_MS)), 'holiday', `day before ${range[0]}`)
      assert.notEqual(holidayKind(day(Date.parse(range[1]) + DAY_MS)), 'holiday', `day after ${range[1]}`)
    }
  }
  // Seven festivals per year, 3+9+3+5+3+3+7 and 3+9+3+5+1+1+7 days.
  assert.equal([...HOLIDAYS[2026], ...HOLIDAYS[2027]].length, 14)
  let total = 0
  for (const year of [2026, 2027]) {
    for (let ms = Date.parse(`${year}-01-01`); ms <= Date.parse(`${year}-12-31`); ms += DAY_MS) {
      if (holidayKind(day(ms)) === 'holiday') total += 1
    }
  }
  assert.equal(total, 62)
})

test('make-up workdays are exactly the weekend days the notices name and never overlap a day off', () => {
  const days = [...WORKDAYS[2026], ...WORKDAYS[2027]]
  for (const date of days) {
    assert.equal(holidayKind(date), 'workday', date)
    assert.ok(weekend(date), `${date} must fall on a weekend`)
    assert.ok(![...HOLIDAYS[2026], ...HOLIDAYS[2027]].some(range => inside(date, range)), `${date} is inside a holiday`)
  }
  assert.equal(days.length, 11)
  // Ordinary weekdays and weekends are neither.
  for (const date of ['2026-03-02', '2026-03-07', '2026-03-08', '2027-07-05', '2027-12-25']) {
    assert.equal(holidayKind(date), '', date)
  }
})

test('2028 and the days before 2026 are out of range, as are uncovered days inside a listed year', () => {
  for (const date of ['2028-01-01', '2028-01-02', '2028-01-03', '2028-02-17', '2028-10-01', '2029-05-01',
    '2025-12-31', '2025-10-01', '2024-02-10', '2100-01-01', '1900-01-01']) {
    assert.equal(holidayKind(date), '', date)
  }
  // Being inside a listed year is not enough: the 2028 New Year break belongs to the 2028 notice.
  for (const date of ['2026-12-31', '2027-12-31', '2026-07-01', '2027-06-01', '2026-01-05', '2027-01-04']) {
    assert.equal(holidayKind(date), '', date)
  }
})

test('lunar and civic festivals that no notice lists are not statutory holidays', () => {
  // 元宵, 七夕, 重阳 and 腊八 of the lunar year 2026; the civic festivals of calendar.ts.
  for (const date of ['2026-03-03', '2026-08-19', '2026-10-18', '2027-01-14', '2026-03-08', '2026-03-12', '2026-06-01',
    '2026-07-01', '2026-08-01', '2026-09-10', '2027-03-08', '2027-06-01']) {
    assert.equal(holidayKind(date), '', date)
  }
})

test('invalid, malformed and non-string dates return an empty kind', () => {
  for (const value of ['', '2026', '2026-1', '2026-1-1', '20260101', '2026/01/01', '2026-01-01T00:00', '2026-01-01 ',
    ' 2026-01-01', '2026-01-01Z', '2026-02-30', '2026-02-29', '2027-02-29', '2026-04-31', '2026-13-01',
    '2026-00-10', '2026-01-00', '2026-01-32', '2026-01-0a', 'x026-01-01', 'not-a-day', '2026-01-01-01']) {
    assert.equal(holidayKind(value), '', String(value))
  }
  for (const value of [null, undefined, 123, NaN, {}, [], new Date('2026-01-01'), true]) {
    assert.equal(holidayKind(value), '', String(value))
  }
})

test('coverage distinguishes holiday, workday, ordinary and unknown years', () => {
  assert.equal(holidayCoverage('2026-01-01'), 'holiday')
  assert.equal(holidayCoverage('2026-02-14'), 'workday')
  assert.equal(holidayCoverage('2026-01-05'), 'ordinary')
  assert.equal(holidayCoverage('2026-12-31'), 'ordinary')
  assert.equal(holidayCoverage('2027-02-14'), 'workday')
  assert.equal(holidayCoverage('2028-01-01'), 'unknown')
  assert.equal(holidayCoverage('2025-10-01'), 'unknown')
  assert.equal(holidayCoverage('not-a-day'), 'unknown')
  assert.equal(holidayKind('2028-01-01'), '')
})

test('generated C++ holiday table matches holidays.ts', () => {
  const script = fileURLToPath(new URL('../scripts/generate-holiday-cpp.mjs', import.meta.url))
  execFileSync(process.execPath, [...process.execArgv, script, '--check'], {
    cwd: fileURLToPath(new URL('..', import.meta.url)),
    stdio: 'pipe',
  })
})

test('the holiday table is offline and free of Intl or DOM APIs', () => {
  const source = readFileSync(new URL('../src/holidays.ts', import.meta.url), 'utf8')
  assert.doesNotMatch(source, /\bfetch\s*\(|XMLHttpRequest|WebSocket|\bIntl\.|\bdocument\b|\bwindow\b|sendBeacon/)
  assert.doesNotMatch(source, /from\s+['"]node:/)
})
