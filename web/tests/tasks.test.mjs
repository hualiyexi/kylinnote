import assert from 'node:assert/strict'
import { test } from 'node:test'
import { createPinia } from 'pinia'
import { useTasks } from '../src/tasks.ts'
import { createApi } from '../src/api.ts'
import { readLaunch, rememberDraft, takeDraft } from '../src/launch.ts'
import { calendarDays, localTime, matches, shiftDay, shiftMonth, taskDay } from '../src/views.ts'
import { fixture } from './fixture.mjs'

function setup(t) {
  const fake = fixture()
  const store = useTasks(createPinia())
  t.mock.method(globalThis, 'fetch', fake.fetch)
  return { ...fake, store }
}

test('consume the fragment once, do not expose the token, and isolate restored drafts by session', () => {
  const data = new Map()
  const location = { pathname: '/', search: '', hash: '#token=fixture-only&task=abc%2B1&quick=1' }
  const browser = {
    location,
    history: { replaceState(state, title, url) { assert.equal(url, '/'); location.hash = '' } },
    sessionStorage: {
      getItem: key => data.get(key) || null, setItem: (key, value) => data.set(key, value),
      removeItem: key => data.delete(key),
    },
  }
  assert.deepEqual(readLaunch(browser), { token: 'fixture-only', taskId: 'abc+1', quick: true })
  assert.equal(location.hash, '')
  const edit = { id: 't1', revision: '3', title: '修改', body: '草稿' }
  rememberDraft(browser, '新任务', edit)
  assert.equal(readLaunch(browser).token, 'fixture-only')
  assert.deepEqual(takeDraft(browser), { quick: '新任务', edit })
  assert.equal(takeDraft(browser), null)
  rememberDraft(browser, '', edit)
  location.hash = '#token=another-session'
  readLaunch(browser)
  assert.equal(takeDraft(browser), null)
  location.hash = '#token=fresh'
  Object.defineProperty(browser, 'sessionStorage', { get() { throw new Error('disabled') } })
  assert.equal(readLaunch(browser).token, 'fresh')
  assert.equal(location.hash, '')
})

test('checklist writes follow the latest saved revision and operate on a single item', async t => {
  const { store, calls } = setup(t)
  await store.start('fixture-only', 't1')
  store.draft.body = '保留编辑中的正文'
  assert.ok(await store.change(store.current, { checklist: { text: '校对' } }))
  const [{ id }] = store.current.checklist
  assert.ok(await store.change(store.current, { checklist: { id, done: true } }))
  assert.equal(store.current.checklist[0].done, true)
  assert.ok(await store.change(store.current, { checklist: { id } }))
  assert.deepEqual(store.current.checklist, [])
  assert.equal(store.current.body, '保留编辑中的正文')
  assert.deepEqual(calls.slice(-3).map(call => [call.method, call.body]), [
    ['POST', { revision: '2', text: '校对' }], ['PATCH', { revision: '3', done: true }], ['DELETE', { revision: '4' }],
  ])
})

test('sorting within a list preserves the snapshot and keeps undated tasks last', async t => {
  const { store, snapshot } = setup(t)
  snapshot.tasks[1].allDayDate = '2026-12-26'
  await store.start('fixture-only', 't1')
  store.order = 'date'
  assert.equal(store.groups[0][1].tasks[0].id, 't2')
  store.order = 'priority'
  assert.equal(store.groups[0][1].tasks[0].id, 't1')
  assert.equal(store.data.tasks[0].id, 't1')
})

test('same-origin JSON requests, string revisions and separate completion command', async t => {
  const { store, calls, snapshot } = setup(t)
  snapshot.tasks[0].revision = '9007199254740993'
  await store.start('fixture-only', 't1')
  assert.equal(store.scope, 'list:work')
  assert.equal(store.draft.title, '核对本周工作计划')
  store.draft.title = '  核对工作  '
  store.draft.body = '先查阅原始记录'
  assert.equal(await store.change(store.current, { completed: true }), true)
  const writes = calls.filter(call => call.method === 'PATCH')
  assert.equal(writes.length, 2)
  assert.deepEqual(writes[0].body, { title: '核对工作', body: '先查阅原始记录', revision: '9007199254740993' })
  assert.deepEqual(writes[1].body, { completed: true, revision: writes[1].body.revision })
  assert.notEqual(writes[0].body.revision, writes[1].body.revision)
  assert.equal(store.current.completed, true)
  assert.equal(store.dirty, false)
  for (const { path, options, method } of calls) {
    assert.ok(path.startsWith('/api/v1/tasks') && !path.includes('fixture-only'))
    assert.equal(options.headers.get('Authorization'), 'Bearer fixture-only')
    assert.equal(options.mode, 'same-origin')
    assert.equal(options.referrerPolicy, 'same-origin')
    assert.equal(options.redirect, 'error')
    if (method !== 'GET') assert.equal(options.headers.get('Content-Type'), 'application/json')
  }
})

test('adding, searching, list navigation and native desktop changes share one snapshot', async t => {
  const { store, calls, snapshot } = setup(t)
  await store.start('fixture-only')
  await store.navigate('today')
  const task = await store.add('  确认安排  ', 'inbox')
  assert.deepEqual(calls[1].body, { listId: 'inbox', title: '确认安排', allDayDate: store.today })
  assert.equal(store.visible[0].id, task.id)
  await store.change(task, { starred: true })
  await store.change(store.tasks.get(task.id), { desktopOpen: true })
  assert.deepEqual(calls.at(-1).body, { open: true })
  assert.equal(calls.at(-1).method, 'PUT')
  await store.navigate('desktop')
  assert.equal(store.visible.some(item => item.id === task.id), true)
  snapshot.tasks.find(item => item.id === task.id).desktopOpen = false
  await store.refresh()
  assert.equal(store.visible.some(item => item.id === task.id), false)
  await store.navigate('search')
  store.query = '核对   会议材料'
  assert.deepEqual(store.visible.map(item => item.id), ['t1'])
  store.query = '例会'
  assert.deepEqual(store.visible.map(item => item.id), ['t2'])
  await store.navigate('list:work')
  assert.equal(store.query, '')
  assert.equal(store.counts.get('list:work'), 2)
  assert.equal(store.visible.length, 2)
  store.showCompleted = true
  assert.equal(store.visible.length, 3)
})

test('polling never replaces a dirty draft, and a stale write cannot navigate away', async t => {
  const { store, calls, snapshot } = setup(t)
  await store.start('fixture-only', 't1')
  store.draft.body = '我的编辑'
  Object.assign(snapshot.tasks[0], { revision: '2', body: '桌面便签编辑' })
  await store.refresh()
  assert.equal(store.current.body, '桌面便签编辑')
  assert.equal(store.draft.body, '我的编辑')
  assert.equal(store.conflict, true)
  assert.equal(await store.navigate('all'), false)
  assert.equal(await store.flush(), false)
  assert.ok(calls.every(call => call.method === 'GET'))
  await store.reloadDraft()
  assert.equal(store.conflict, false)
  assert.equal(store.draft.body, '桌面便签编辑')
  store.draft.title = '另一个草稿'
  snapshot.tasks[0].revision = '3'
  assert.equal(await store.select('t2'), false)
  assert.equal(store.draft.title, '另一个草稿')
  assert.equal(store.conflict, true)
  assert.equal(store.saveError, '任务已被修改')
})

test('late GET cannot undo a write and typing during save is retained against the new revision', async t => {
  const { store, fetch } = setup(t)
  await store.start('fixture-only', 't1')
  const delayed = Promise.withResolvers()
  const delayedEdit = Promise.withResolvers()
  globalThis.fetch.mock.mockImplementation(async (...args) => {
    const result = await fetch(...args)
    if (args[1].method === 'GET') await delayed.promise
    else await delayedEdit.promise
    return result
  })
  const poll = store.refresh()
  store.draft.body = '一'
  const saving = store.flush()
  store.draft.body = '一二'
  delayedEdit.resolve()
  assert.equal(await saving, false)
  assert.equal(store.draft.base.body, '一')
  assert.equal(store.draft.body, '一二')
  assert.equal(store.dirty, true)
  assert.equal(await store.flush(), true)
  delayed.resolve()
  assert.equal(await poll, false)
  assert.equal(store.current.body, '一二')
  assert.equal(store.current.revision, '3')
})

test('retry initial loading, reject invalid snapshots, keep drafts when the native service stops', async t => {
  const { store, respond } = setup(t)
  globalThis.fetch.mock.mockImplementationOnce(async () => { throw new Error('offline') })
  await store.start('fixture-only', 't1')
  assert.equal(store.ready, false)
  assert.match(store.loadError, /连接失败/)
  assert.equal(await store.refresh(), true)
  assert.equal(store.draft.base.id, 't1')
  globalThis.fetch.mock.mockImplementationOnce(async () => respond({ tasks: [{ revision: 1 }], lists: [], inboxId: 'x' }))
  assert.equal(await store.refresh(), false)
  assert.equal(store.draft.base.id, 't1')
  store.draft.title = '不能丢'
  globalThis.fetch.mock.mockImplementationOnce(async () => respond({ error: '认证已失效' }, 401))
  assert.equal(await store.flush(), false)
  assert.equal(store.expired, true)
  assert.equal(store.draft.title, '不能丢')
  assert.equal(store.dirty, true)
  await assert.rejects(createApi('').snapshot(), { status: 401 })
})

test('incremental reminder commands preserve sibling reminders and never send an entire task', async t => {
  const { store, calls } = setup(t)
  await store.start('fixture-only', 't1')
  const ms = Date.parse('2026-04-30T16:15:00Z')
  assert.deepEqual(localTime(ms), { date: '2026-05-01', time: '00:15' })
  await store.change(store.current, { addReminder: ms })
  await store.change(store.current, { addReminder: ms + 3600000 })
  const [a, b] = store.current.reminders
  assert.deepEqual(calls[1].body, { triggerAtUtcMs: ms })
  await store.change(store.current, { removeReminder: a.id })
  assert.equal(calls.at(-1).method, 'DELETE')
  assert.equal(calls.at(-1).path, `/api/v1/tasks/t1/reminders/${a.id}`)
  assert.deepEqual(store.current.reminders, [b])
})

test('settings entry reads and saves autostart without rewriting tasks', async t => {
  const { store, calls, snapshot } = setup(t)
  await store.start('fixture-only')
  const revision = snapshot.tasks[0].revision
  assert.ok(await store.loadSettings())
  assert.deepEqual(store.settings, { autostart: false, autostartWritable: true })
  assert.ok(await store.changeAutostart(true))
  assert.equal(store.settings.autostart, true)
  assert.deepEqual(calls.slice(-2).map(call => [call.method, call.path, call.body]), [
    ['GET', '/api/v1/settings', null],
    ['PUT', '/api/v1/settings', { autostart: true }],
  ])
  assert.equal(snapshot.tasks[0].revision, revision)
})

test('undo reverses completion, abandonment and trash with the latest revision', async t => {
  const { store, calls } = setup(t)
  await store.start('fixture-only', 't1')
  assert.ok(await store.change(store.current, { completed: true }))
  assert.deepEqual(store.undo, { id: 't1', message: '任务已完成', changes: { completed: false } })
  await store.change(store.current, { starred: true })
  const latest = store.current.revision
  assert.ok(await store.undoLast())
  assert.equal(store.current.completed, false)
  assert.equal(store.current.starred, true)
  assert.deepEqual(calls.filter(call => call.method === 'PATCH').at(-1).body, { completed: false, revision: latest })
  assert.equal(store.undo, null)
  assert.ok(await store.change(store.current, { abandoned: true }))
  assert.equal(store.undo.message, '任务已放弃')
  assert.ok(await store.undoLast())
  assert.equal(store.current.abandoned, false)
  assert.ok(await store.change(store.current, { deleted: true }))
  assert.equal(store.draft, null)
  assert.equal(store.undo.message, '已移到回收站')
  assert.ok(await store.undoLast())
  assert.equal(store.tasks.get('t1').deleted, false)
  assert.equal(store.undo, null)
})

test('manual list drop persists the requested order without changing schedule fields', async t => {
  const { store, calls, snapshot } = setup(t)
  snapshot.tasks[0].sortOrder = 0
  snapshot.tasks[1].sortOrder = 1
  const before = snapshot.tasks[0].allDayDate
  await store.start('fixture-only')
  await store.navigate('list:work')
  assert.ok(await store.moveTask('t1', ['t2', 't1'], 'list:work'))
  assert.deepEqual(calls.at(-1).body, {
    orderedIds: ['t2', 't1'], targetSection: 'list:work', adjustDate: false, adjustPinned: false,
  })
  assert.deepEqual(store.groups[0][1].tasks.map(task => task.id), ['t2', 't1'])
  assert.equal(snapshot.tasks[0].allDayDate, before)
  assert.equal(snapshot.tasks[0].sortOrder, 1)
})

test('folders, list appearance and sections share the backend snapshot through deletion', async t => {
  const { store, calls } = setup(t)
  await store.start('fixture-only')
  assert.ok(await store.saveFolder({ name: '项目', icon: '📁' }))
  const folder = store.data.folders[0]
  assert.ok(await store.saveList({ name: '新清单', kind: 'task', folderId: folder.id, icon: '🗂', color: '#EC6666' }))
  assert.equal(store.list.folderId, folder.id)
  assert.equal(store.list.color, '#EC6666')
  assert.ok(await store.saveFolder({ folder, changes: { name: '工作', icon: '' } }))
  assert.equal(store.data.folders[0].name, '工作')
  assert.ok(await store.saveSection(store.list.id, '阶段一'))
  const section = store.data.sections[0]
  const task = await store.add('分区任务', store.list.id, undefined, undefined, section.id)
  assert.equal(task.sectionId, section.id)
  assert.deepEqual(calls.at(-1).body, { title: '分区任务', listId: store.list.id, sectionId: section.id })
  assert.equal(store.groups[0][0], `section:${section.id}`)
  assert.ok(await store.saveSection(store.list.id, '阶段二', section))
  assert.equal(store.data.sections[0].name, '阶段二')
  assert.ok(await store.removeSection(store.data.sections[0]))
  assert.equal(store.data.sections.length, 0)
  assert.equal(store.tasks.get(task.id).sectionId, null)
  assert.ok(await store.removeFolder(store.data.folders[0]))
  assert.equal(store.data.folders.length, 0)
  assert.equal(store.lists.get(task.listId).folderId, null)
  assert.ok(store.tasks.has(task.id))
})

test('default order follows sortOrder then newest creation before and after reload', async t => {
  const { store, snapshot } = setup(t)
  Object.assign(snapshot.tasks[0], { sortOrder: 0, createdAtUtcMs: 1000 })
  Object.assign(snapshot.tasks[1], { sortOrder: 0, createdAtUtcMs: 2000 })
  await store.start('fixture-only')
  await store.navigate('list:work')
  assert.deepEqual(store.groups[0][1].tasks.map(task => task.id), ['t2', 't1'])
})

test('date picker starts on Monday, covers 42 days and clamps month ends', () => {
  assert.equal(shiftMonth('2024-01-31', 1), '2024-02-29')
  assert.equal(shiftMonth('2025-01-31', 1), '2025-02-28')
  assert.equal(shiftMonth('2026-01-01', -1), '2025-12-01')
  const days = calendarDays('2027-01-20')
  assert.equal(days.length, 42)
  assert.equal(days[0], '2026-12-28')
  assert.equal(days[41], '2027-02-07')
  assert.equal(new Set(days).size, days.length)
})

test('quick-date override and subtask creation never mix parent, date and list fields', async t => {
  const { store, calls } = setup(t)
  await store.start('fixture-only')
  await store.navigate('tomorrow')
  const parent = await store.add('约时间', 'work', undefined, '2031-04-02')
  assert.deepEqual(calls.at(-1).body, { title: '约时间', listId: 'work', allDayDate: '2031-04-02' })
  await store.add('准备材料', undefined, parent.id)
  assert.deepEqual(calls.at(-1).body, { title: '准备材料', parentId: parent.id })
})

test('date scopes, archived lists, discarded entries and note lists follow desktop semantics', async t => {
  const { store, snapshot } = setup(t)
  const today = '2026-12-31'
  const task = snapshot.tasks[0]
  task.dueAtUtcMs = Date.parse('2026-12-30T22:00:00+08:00')
  assert.equal(taskDay(task), '2026-12-30')
  assert.equal(shiftDay(today, 1), '2027-01-01')
  assert.ok(matches(task, 'today', new Map(), today))
  assert.ok(matches(task, 'week', new Map(), today))
  assert.ok(!matches(task, 'tomorrow', new Map(), today))
  await store.start('fixture-only')
  await store.saveList({ list: store.lists.get('work'), changes: { archived: true } })
  assert.equal(store.visible.some(item => item.listId === 'work'), false)
  assert.equal(store.isActive(task), false)
  await store.navigate('list:work')
  assert.equal(store.visible.length, 2)
  await store.saveList({ name: '资料', kind: 'note' })
  const note = await store.add('待整理', store.list.id)
  assert.equal(note.kind, 'note')
  assert.equal(store.isActive(note), false)
  await store.change(note, { deleted: true })
  await store.navigate('trash')
  assert.deepEqual(store.visible.map(item => item.title), ['待整理'])
})
