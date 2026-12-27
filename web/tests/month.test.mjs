import assert from 'node:assert/strict'
import { test } from 'node:test'
import { createPinia } from 'pinia'
import { monthTasks, scheduleForDay } from '../src/month.ts'
import { useTasks } from '../src/tasks.ts'
import { fixture } from './fixture.mjs'

test('month covers Monday to Sunday and groups all visible tasks by effective date', () => {
  const store = useTasks(createPinia())
  const { snapshot } = fixture()
  const day = '2024-02-29'
  const base = { ...snapshot.tasks[0], allDayDate: day }
  snapshot.lists.find(list => list.id === 'home').archived = true
  snapshot.tasks = [
    base,
    { ...base, id: 'timed', dueAtUtcMs: Date.parse('2024-02-28T16:05Z'), allDayDate: null },
    { ...base, id: 'child', parentId: base.id },
    { ...base, id: 'adjacent', effectiveDate: '2024-03-01' },
    { ...base, id: 'undated', allDayDate: null },
    { ...base, id: 'past', allDayDate: '2024-01-28' },
    { ...base, id: 'note', listId: 'notes', kind: 'note' },
    { ...base, id: 'archived', listId: 'home' },
    { ...base, id: 'deleted', deleted: true },
    { ...base, id: 'abandoned', status: 'abandoned' },
    { ...base, id: 'done', completed: true },
  ]
  store.data = snapshot
  const days = monthTasks(day, store.calendarTasks)
  assert.equal(days.size, 42)
  assert.equal([...days.keys()][0], '2024-01-29')
  assert.equal([...days.keys()].at(-1), '2024-03-10')
  assert.deepEqual(days.get(day).map(task => task.id), [base.id, 'timed', 'child'])
  assert.deepEqual(days.get('2024-03-01').map(task => task.id), ['adjacent'])
  store.showCompleted = true
  assert.deepEqual(monthTasks(day, store.calendarTasks).get(day).map(task => task.id), [base.id, 'timed', 'child', 'done'])
})

test('calendar drops preserve timed hours and assign all-day dates without mixing modes', () => {
  const timed = {
    id: 'timed', kind: 'task', effectiveDate: '2024-02-28',
    startAtUtcMs: Date.parse('2024-02-28T01:00:00Z'), dueAtUtcMs: Date.parse('2024-02-28T03:30:00Z'),
  }
  assert.deepEqual(scheduleForDay(timed, '2024-03-05'), {
    allDayDate: null,
    startAtUtcMs: timed.startAtUtcMs + 6 * 86400000,
    dueAtUtcMs: timed.dueAtUtcMs + 6 * 86400000,
  })
  assert.deepEqual(scheduleForDay({ id: 'day', kind: 'task', allDayDate: '2024-02-28' }, '2024-03-01'), {
    allDayDate: '2024-03-01', startAtUtcMs: null, dueAtUtcMs: null,
  })
})

test('adding an inbox task on a boundary day keeps the all view and opens the same task', async t => {
  const store = useTasks(createPinia())
  const fake = fixture()
  t.mock.method(globalThis, 'fetch', fake.fetch)
  await store.start('fixture-only')
  const day = '2027-01-01'
  const added = await store.add('确认值班安排', store.data.inboxId, undefined, day)
  assert.deepEqual(fake.calls.at(-1).body, { title: '确认值班安排', listId: 'inbox', allDayDate: day })
  const [entry] = monthTasks('2026-12-01', store.calendarTasks).get(day)
  assert.equal(entry.id, added.id)
  await store.select(entry.id)
  assert.equal(store.current.id, added.id)
  assert.equal(store.scope, 'all')
})

test('scheduled notes survive the API snapshot and participate in calendar filters without becoming tasks', async t => {
  const store = useTasks(createPinia())
  const fake = fixture()
  fake.snapshot.tasks.find(task => task.kind === 'note').allDayDate = '2026-12-27'
  t.mock.method(globalThis, 'fetch', fake.fetch)
  await store.start('fixture-only')
  const note = store.data.tasks.find(task => task.kind === 'note')
  assert.equal(note.allDayDate, '2026-12-27')
  assert.equal(store.isActive(note), false)
  store.selectCalendarFilter('builtin:notes')
  assert.deepEqual(store.calendarViewTasks.map(task => task.id), [note.id])
  assert.deepEqual(store.calendarViewTasks.map(task => task.allDayDate), ['2026-12-27'])
})
