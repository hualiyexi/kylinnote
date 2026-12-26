import assert from 'node:assert/strict'
import { test } from 'node:test'
import { createPinia } from 'pinia'
import { monthTasks } from '../src/month.ts'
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
  const days = monthTasks(day, store.visible)
  assert.equal(days.size, 42)
  assert.equal([...days.keys()][0], '2024-01-29')
  assert.equal([...days.keys()].at(-1), '2024-03-10')
  assert.deepEqual(days.get(day).map(task => task.id), [base.id, 'timed', 'child'])
  assert.deepEqual(days.get('2024-03-01').map(task => task.id), ['adjacent'])
  store.showCompleted = true
  assert.deepEqual(monthTasks(day, store.visible).get(day).map(task => task.id), [base.id, 'timed', 'child', 'done'])
})

test('adding an inbox task on a boundary day keeps the all view and opens the same task', async t => {
  const store = useTasks(createPinia())
  const fake = fixture()
  t.mock.method(globalThis, 'fetch', fake.fetch)
  await store.start('fixture-only')
  const day = '2027-01-01'
  const added = await store.add('确认值班安排', store.data.inboxId, undefined, day)
  assert.deepEqual(fake.calls.at(-1).body, { title: '确认值班安排', listId: 'inbox', allDayDate: day })
  const [entry] = monthTasks('2026-12-01', store.visible).get(day)
  assert.equal(entry.id, added.id)
  await store.select(entry.id)
  assert.equal(store.current.id, added.id)
  assert.equal(store.scope, 'all')
})
