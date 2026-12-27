import { test } from 'node:test'
import assert from 'node:assert/strict'
import { iconIds, icons } from '../src/icons.ts'
import { iconSprite } from '../icon-sprite.mjs'

const pick = (object, keys) => keys.map(key => object[key])

test('native symbols preserve view boxes, date variants and priority colors without inline styles', () => {
  const sprite = iconSprite()
  const symbols = [...sprite.matchAll(/<symbol id="kl-([\w-]+)"/g)].map(match => match[1])
  assert.equal(symbols.length, iconIds.size)
  assert.deepEqual(new Set(symbols), iconIds)
  assert.equal(icons.tasks, 'list-sidebar')
  assert.equal(icons.nextMonth, 'next-month')
  assert.match(sprite, /id="kl-next-month" viewBox="0 0 24 24"/)
  assert.match(sprite, /id="kl-list-sidebar" viewBox="0 0 28 28" fill="currentColor"/)
  assert.match(sprite, /id="kl-md-tl-text" viewBox="0 0 16 16"/)
  assert.match(sprite, /id="kl-priority-3"[^]*?fill="#D52B25"/)
  assert.doesNotMatch(sprite, /<style|<script|<foreignObject|\shref=/i)
  for (let i = 1; i <= 31; i++) assert.ok(iconIds.has(`today-icon-${i}`))
})

test('month navigator arrows are the original kalendae chevrons, never the month glyphs', () => {
  const sprite = iconSprite()
  assert.deepEqual([icons.chevronLeft, icons.chevronRight], ['kalendae-chevron-left', 'kalendae-chevron-right'])
  assert.match(sprite, /id="kl-kalendae-chevron-left" viewBox="0 0 12 12" fill="currentColor"/)
  assert.match(sprite, /id="kl-kalendae-chevron-right" viewBox="0 0 12 12" fill="currentColor"/)
  // The date picker keeps its own month glyphs.
  assert.deepEqual([icons.lastMonth, icons.nextMonth], ['last-month', 'next-month'])
})

test('quick dates, holiday badges and context-menu actions map onto native originals', () => {
  const sprite = iconSprite()
  const quick = {
    quickToday: 'quick-today', quickTomorrow: 'quick-tomorrow', quickNextWeek: 'quick-nextweek',
    quickNextMonth: 'quick-nextmonth', quickClear: 'quick-clear',
  }
  assert.deepEqual(pick(icons, Object.keys(quick)), Object.values(quick))
  for (const id of Object.values(quick)) {
    assert.match(sprite, new RegExp(`id="kl-${id}" viewBox="0 0 24 24" fill="currentColor"`), id)
  }

  // 休 / 班 keep the fixed colours of the native table instead of inheriting the text colour.
  const badge = { calendarHoliday: 'calendar-holiday', calendarWorkday: 'calendar-workday' }
  assert.deepEqual(pick(icons, Object.keys(badge)), Object.values(badge))
  assert.match(sprite, /id="kl-calendar-holiday" viewBox="0 0 14 14" >[^]*?fill="#03ce90"/)
  assert.match(sprite, /id="kl-calendar-workday" viewBox="0 0 14 14" >[^]*?fill="#f57a82"/)

  const menu = {
    addSubtask: 'subtask-bold', linkParent: 'bind-parent', moveTo: 'move-list', copy: 'copy',
    link: 'md-tl-link', convertTask: 'convert-task', convertNote: 'convert_note',
  }
  assert.deepEqual(pick(icons, Object.keys(menu)), Object.values(menu))
  for (const id of Object.values(menu)) assert.ok(sprite.includes(`<symbol id="kl-${id}"`), `missing ${id}`)

  // Nothing already mapped moved.
  assert.deepEqual(pick(icons, ['subtask', 'tag', 'star', 'unpin', 'abandoned', 'list', 'trash', 'close']), [
    'subtask-bold', 'tag', 'pin-task', 'unpin-task', 'wont-do', 'normal-list', 'delete', 'close',
  ])
})

test('unarchive maps to the original native archive icon', () => {
  const sprite = iconSprite()
  assert.equal(icons.unarchive, 'unarchive')
  assert.equal(icons.attachment, 'attachment')
  assert.match(sprite, /id="kl-attachment"/)
  assert.match(sprite, /id="kl-unarchive" viewBox="0 0 24 24" fill="currentColor"/)
})
