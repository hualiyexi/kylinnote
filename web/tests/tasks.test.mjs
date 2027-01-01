import assert from 'node:assert/strict'
import { test } from 'node:test'
import { createPinia } from 'pinia'
import { useTasks } from '../src/tasks.ts'
import { createApi } from '../src/api.ts'
import { readLaunch, rememberDraft, takeDraft } from '../src/launch.ts'
import { calendarDays, emptySearchFilters, localTime, matches, matchesSearch, shiftDay, shiftMonth, taskDay } from '../src/views.ts'
import { fixture } from './fixture.mjs'
import { isSupportedRecurrence } from '../src/recurrence.ts'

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
  const edit = { id: 't1', revision: '3', title: '修改', body: '草稿', tags: ['离线标签'], check: '未提交检查项', child: '未提交子任务', tag: '' }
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

test('hashtag creation and edited body share one revision-checked draft write', async t => {
  const { store, calls } = setup(t)
  await store.start('fixture-only', 't1')
  const revision = store.draft.base.revision
  store.draft.body = '正文中保留的文字'
  store.draft.tags = ['微信采集']
  assert.equal(store.dirty, true)
  assert.ok(await store.flush())
  assert.deepEqual(calls.filter(call => call.method === 'PATCH').map(call => call.body), [
    { revision, body: '正文中保留的文字', tags: ['微信采集'] },
  ])
  assert.deepEqual(store.current.tags, ['微信采集'])
  assert.equal(store.draft.tags, undefined)
  assert.equal(store.dirty, false)
})

test('checklist writes follow the latest saved revision and operate on a single item', async t => {
  const { store, calls } = setup(t)
  await store.start('fixture-only', 't1')
  store.draft.body = '保留编辑中的正文'
  assert.ok(await store.change(store.current, { checklist: { text: '校对' } }))
  const [{ id }] = store.current.checklist
  assert.ok(await store.change(store.current, { checklist: { id, done: true } }))
  assert.equal(store.current.checklist[0].done, true)
  assert.ok(await store.change(store.current, { checklist: { id, text: '复查并更新' } }))
  assert.equal(store.current.checklist[0].text, '复查并更新')
  assert.equal(store.current.checklist[0].id, id)
  assert.equal(store.current.checklist[0].done, true)
  assert.ok(await store.change(store.current, { checklist: { id } }))
  assert.deepEqual(store.current.checklist, [])
  assert.equal(store.current.body, '保留编辑中的正文')
  assert.deepEqual(calls.slice(-4).map(call => [call.method, call.body]), [
    ['POST', { revision: '2', text: '校对' }], ['PATCH', { revision: '3', done: true }],
    ['PATCH', { revision: '4', text: '复查并更新' }], ['DELETE', { revision: '5' }],
  ])
})

test('attachment uploads flush once, advance revisions per file and preserve every local input draft', async t => {
  const { store, calls } = setup(t)
  await store.start('fixture-only', 't1')
  store.draft.body = '先保存这段正文'
  store.detailInputs.check = '尚未提交的检查项'
  store.detailInputs.child = '尚未提交的子任务'
  const excel = new File([new Uint8Array([0x50, 0x4b, 0x03, 0x04, 0, 13, 10])], '季度报表.xlsx')
  const archive = new File([new Uint8Array([0x50, 0x4b, 0x03, 0x04, 1, 2, 3])], '原始压缩包.zip')
  assert.equal(await store.uploadAttachments([excel, archive]), 2)
  assert.deepEqual(store.current.attachments.map(item => [item.originalName, item.mime]), [
    ['季度报表.xlsx', 'application/vnd.openxmlformats-officedocument.spreadsheetml.sheet'],
    ['原始压缩包.zip', 'application/zip'],
  ])
  assert.equal(store.current.revision, '4')
  assert.equal(store.draft.base.revision, '4')
  assert.equal(store.draft.body, '先保存这段正文')
  assert.equal(store.detailInputs.check, '尚未提交的检查项')
  assert.equal(store.detailInputs.child, '尚未提交的子任务')
  assert.equal(store.conflict, false)
  const uploads = calls.filter(call => call.path.endsWith('/attachments'))
  assert.equal(uploads.length, 2)
  assert.deepEqual(uploads.map(call => call.options.headers.get('X-KylinMemo-Revision')), ['2', '3'])
  assert.equal(uploads[0].body, excel)
  assert.equal(Buffer.from(uploads[0].options.headers.get('X-KylinMemo-File-Name'), 'base64').toString('utf8'), '季度报表.xlsx')
  assert.ok(await store.refresh())
  assert.equal(store.conflict, false)
  assert.equal(store.detailInputs.check, '尚未提交的检查项')
  assert.equal(await store.openAttachment(store.current.attachments[0]), true)
  const opening = calls.at(-1)
  assert.equal(opening.path, `/api/v1/tasks/t1/attachments/${store.current.attachments[0].id}/open`)
  assert.deepEqual(opening.body, { revision: '4' })
  assert.equal(store.current.revision, '4')
})

test('invalid or unattached file drops stay local and explain the required target', async t => {
  const { store, calls } = setup(t)
  await store.start('fixture-only')
  assert.equal(await store.uploadAttachments([new File(['x'], 'x.txt')]), 0)
  assert.match(store.commandError, /先选择任务/)
  await store.select('t1')
  const before = calls.length
  assert.equal(await store.uploadAttachments([new File([], 'empty.txt')]), 0)
  assert.match(store.commandError, /1 字节到 2 MiB/)
  assert.equal(calls.length, before)
  assert.equal(store.current.attachments.length, 0)
})

test('sorting within a list preserves the snapshot and keeps undated tasks last', async t => {
  const { store, snapshot } = setup(t)
  snapshot.tasks[1].allDayDate = '2026-12-26'
  await store.start('fixture-only', 't1')
  assert.ok(await store.setOrder('date'))
  assert.equal(store.groups[0][1].tasks[0].id, 't2')
  assert.ok(await store.setOrder('priority'))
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
    assert.ok(path.startsWith('/api/v1/') && !path.includes('fixture-only'))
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
  assert.deepEqual(calls.find(call => call.path === '/api/v1/tasks' && call.method === 'POST').body, { listId: 'inbox', title: '确认安排', allDayDate: store.today })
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
  store.tasks.get('t4').checklist = [{ id: 'c1', text: '归还转接头', done: false }]
  store.query = '转接头'
  assert.deepEqual(store.visible.map(item => item.id), ['t4'])
  await store.navigate('list:work')
  assert.equal(store.query, '')
  assert.equal(store.counts.get('list:work'), 2)
  assert.equal(store.visible.length, 2)
  store.showCompleted = true
  assert.equal(store.visible.length, 3)
})

test('a rejected native desktop command leaves the task and selection unchanged', async t => {
  const fake = fixture()
  const store = useTasks(createPinia())
  t.mock.method(globalThis, 'fetch', (path, options) => path === '/api/v1/tasks/t1/desktop-note'
    ? Promise.resolve(new Response(JSON.stringify({ error: '便签暂时无法打开' }), { status: 409 }))
    : fake.fetch(path, options))
  await store.start('fixture-only')
  const task = store.tasks.get('t1')
  assert.equal(await store.change(task, { desktopOpen: true }), false)
  assert.equal(store.tasks.get(task.id).desktopOpen, task.desktopOpen)
  assert.equal(store.tasks.get(task.id).starred, task.starred)
  assert.equal(store.draft, null)
  assert.match(store.commandError, /便签暂时无法打开/)
})

test('search stays empty without criteria and combines keyword, list, tag, kind and status filters', async t => {
  const { store } = setup(t)
  await store.start('fixture-only')
  await store.navigate('search')
  assert.equal(store.visible.length, 0)
  store.query = '核对'
  assert.deepEqual(store.visible.map(item => item.id), ['t1'])
  store.searchFilters = { ...emptySearchFilters(), listId: 'home' }
  assert.equal(store.visible.length, 0)
  store.searchFilters = { ...emptySearchFilters(), priority: '2' }
  assert.deepEqual(store.visible.map(item => item.id), ['t1'])
  store.query = ''
  store.searchFilters = { ...emptySearchFilters(), tag: '例会' }
  assert.deepEqual(store.visible.map(item => item.id), ['t2'])
  store.searchFilters = { ...emptySearchFilters(), kind: 'note', status: 'active' }
  assert.deepEqual(store.visible.map(item => item.id), ['t5'])
  store.searchFilters = { ...emptySearchFilters(), kind: 'task', status: 'completed' }
  assert.deepEqual(store.visible.map(item => item.id), ['t6'])
  assert.equal(matchesSearch(store.tasks.get('t1'), store.lists, store.today, '', emptySearchFilters()), false)
})

test('statistics sends live text and checklist without saving the task', async t => {
  const { store, calls } = setup(t)
  await store.start('fixture-only', 't1')
  store.draft.title = 'Two words'
  store.draft.body = '**bold** draft'
  const stats = await store.measureText(store.draft.title, store.draft.body, ['check item'])
  assert.deepEqual(stats, { words: 7, characters: 35 })
  const request = calls.at(-1)
  assert.equal(request.path, '/api/v1/statistics')
  assert.equal(request.method, 'POST')
  assert.deepEqual(request.body, { title: 'Two words', body: '**bold** draft', checklist: ['check item'] })
  assert.equal(store.current.title, '核对本周工作计划')
  assert.equal(store.current.revision, '1')
})

test('detail input drafts are tracked and reset only when the selected task changes', async t => {
  const { store } = setup(t)
  await store.start('fixture-only', 't1')
  assert.equal(store.hasInputDraft, false)
  store.detailInputs.check = '  '
  assert.equal(store.hasInputDraft, false)
  store.detailInputs.check = '未提交检查项'
  store.detailInputs.child = '未提交子任务'
  store.detailInputs.tag = ''
  assert.equal(store.hasInputDraft, true)
  assert.ok(await store.select('t2'))
  assert.deepEqual(store.detailInputs, { check: '', child: '', tag: null })
  assert.equal(store.hasInputDraft, false)
  store.detailInputs.tag = ''
  assert.equal(store.hasInputDraft, true)
  store.detailInputs.tag = null
  store.detailInputs.child = '另一项'
  assert.ok(await store.select('t2'))
  assert.equal(store.detailInputs.child, '另一项')
  assert.ok(await store.select())
  assert.equal(store.hasInputDraft, false)
})

test('a blank quick title creates nothing and never blocks navigation', async t => {
  const { store, calls, snapshot } = setup(t)
  await store.start('fixture-only')
  const before = snapshot.tasks.map(task => ({ ...task }))
  assert.equal(await store.add('   '), undefined)
  assert.equal(await store.navigate('today'), true)
  assert.equal(store.scope, 'today')
  assert.equal(store.saveError, '')
  assert.deepEqual(snapshot.tasks, before)
  assert.ok(calls.every(call => call.method === 'GET'))
})

test('an existing task with a cleared title stays intact and blocks leaving the draft', async t => {
  const { store, calls, snapshot } = setup(t)
  await store.start('fixture-only', 't1')
  const original = { ...snapshot.tasks[0] }
  store.draft.title = ''
  store.draft.body = ''
  assert.equal(await store.navigate('all'), false)
  assert.equal(await store.select('t2'), false)
  assert.equal(store.draft.base.id, 't1')
  assert.equal(store.saveError, '请输入非空的单行标题后再保存。')
  assert.deepEqual(snapshot.tasks[0], original)
  assert.equal(store.tasks.get('t1').title, original.title)
  assert.ok(calls.every(call => call.method === 'GET'))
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
  assert.deepEqual(calls.find(call => call.path.endsWith('/reminders') && call.method === 'POST').body, { triggerAtUtcMs: ms })
  await store.change(store.current, { removeReminder: a.id })
  assert.equal(calls.at(-1).method, 'DELETE')
  assert.equal(calls.at(-1).path, `/api/v1/tasks/t1/reminders/${a.id}`)
  assert.deepEqual(store.current.reminders, [b])
  await store.change(store.current, { addReminder: ms - 3600000 })
  assert.equal(store.current.reminders.length, 2)
  assert.ok(await store.change(store.current, {
    allDayDate: null, startAtUtcMs: null, dueAtUtcMs: null, recurrence: 'none', clearPrimaryReminder: true,
  }))
  assert.deepEqual(calls.at(-1).body, {
    revision: calls.at(-1).body.revision, allDayDate: null, startAtUtcMs: null, dueAtUtcMs: null,
    recurrence: 'none', clearPrimaryReminder: true,
  })
  assert.deepEqual(store.current.reminders, [b])
})

test('overdue postponement updates only the requested tasks and shows a non-undo notice', async t => {
  const { store, calls, snapshot } = setup(t)
  snapshot.tasks[0].allDayDate = '2000-01-01'
  snapshot.tasks[1].allDayDate = '2999-01-01'
  await store.start('fixture-only')
  const future = snapshot.tasks[1].allDayDate
  assert.ok(await store.postpone(['t1']))
  assert.deepEqual(calls.at(-1).body, { ids: ['t1'] })
  assert.equal(store.tasks.get('t1').allDayDate, store.today)
  assert.equal(store.tasks.get('t2').allDayDate, future)
  assert.equal(store.notice, '已顺延')
  assert.equal(store.undo, null)
})

test('settings entry reads and saves autostart without rewriting tasks', async t => {
  const { store, calls, snapshot } = setup(t)
  await store.start('fixture-only')
  const revision = snapshot.tasks[0].revision
  assert.ok(await store.loadSettings())
  assert.deepEqual(store.settings, {
    autostart: false, autostartWritable: true, showCompleted: false, showDetails: false, sidebarHidden: false, calendarWeeks: 5, avatarChoice: 'custom',
  })
  assert.ok(await store.changeAutostart(true))
  assert.equal(store.settings.autostart, true)
  assert.deepEqual(calls.slice(-2).map(call => [call.method, call.path, call.body]), [
    ['GET', '/api/v1/settings', null],
    ['PUT', '/api/v1/settings', { autostart: true }],
  ])
  assert.ok(await store.changeDisplayPreferences({ showCompleted: true, showDetails: true, sidebarHidden: true, calendarWeeks: 6 }))
  assert.equal(store.showCompleted, true)
  assert.equal(store.showBody, true)
  assert.equal(store.calendarWeeks, 6)
  assert.deepEqual(calls.at(-1).body, { showCompleted: true, showDetails: true, sidebarHidden: true, calendarWeeks: 6 })
  store.showCompleted = false
  store.showBody = false
  assert.ok(await store.loadSettings())
  assert.equal(store.showCompleted, true)
  assert.equal(store.showBody, true)
  assert.equal(store.calendarWeeks, 6)
  assert.equal(snapshot.tasks[0].revision, revision)
})

test('avatar built-in choices persist, preview local art, and custom upload or reset clears the choice', async t => {
  const { store, calls } = setup(t)
  await store.start('fixture-only')
  assert.ok(await store.loadSettings())
  assert.equal(store.avatarChoice, 'custom')
  assert.equal(store.avatarIsDefault, true)
  assert.equal(store.canResetAvatar, false)
  assert.equal(store.avatarClasses['default-avatar'], true)
  assert.equal(store.avatarClasses['swatch-light'], false)
  assert.equal(store.avatarVariants.length, 4)
  assert.deepEqual(store.avatarVariants.map(variant => variant.id), ['black', 'white', 'cinnabar', 'transparent'])
  assert.ok(store.avatarVariants.every(variant => variant.src.endsWith(`qilin-memo-${variant.id}.svg`)))

  assert.ok(await store.changeAvatarChoice('white'))
  assert.equal(store.avatarChoice, 'white')
  assert.equal(store.avatarIsDefault, false)
  assert.equal(store.avatarIsCustom, false)
  assert.equal(store.canResetAvatar, true)
  assert.ok(store.avatarUrl.endsWith('qilin-memo-white.svg'))
  assert.equal(store.avatarClasses['builtin-avatar'], true)
  assert.equal(store.avatarClasses['swatch-dark'], true)
  assert.equal(store.avatarAlt, '白色头像')
  assert.deepEqual(calls.at(-1).body, { avatarChoice: 'white' })
  assert.equal(calls.at(-1).path, '/api/v1/settings')
  assert.equal(calls.filter(call => call.path === '/api/v1/settings' && call.method === 'PUT').length, 1)

  // A fresh read (for example after reload) restores the stored built-in choice.
  store.avatarChoice = 'custom'
  assert.ok(await store.loadSettings())
  assert.equal(store.avatarChoice, 'white')

  const png = new File([new Uint8Array([137, 80, 78, 71, 13, 10, 26, 10, 1, 2, 3])], 'avatar.png', { type: 'image/png' })
  assert.equal(await store.changeAvatar(png), true)
  assert.equal(store.avatarChoice, 'custom')
  assert.equal(store.avatarIsCustom, true)
  assert.ok(store.customAvatar.startsWith('blob:'))
  assert.ok(store.avatarUrl.startsWith('blob:'))
  assert.equal(store.settings.avatarChoice, 'custom')
  assert.deepEqual(calls.at(-2).path, '/api/v1/profile/avatar')
  assert.equal(calls.at(-2).method, 'PUT')
  const uploadedUrl = store.customAvatar

  assert.ok(await store.changeAvatarChoice('black'))
  assert.equal(store.avatarChoice, 'black')
  assert.ok(store.avatarUrl.endsWith('qilin-memo-black.svg'))
  assert.equal(store.customAvatar, uploadedUrl)
  assert.ok(await store.changeAvatarChoice('custom'))
  assert.equal(store.avatarChoice, 'custom')
  assert.equal(store.avatarIsCustom, true)
  assert.equal(store.avatarUrl, uploadedUrl)
  assert.deepEqual(calls.at(-1).body, { avatarChoice: 'custom' })

  assert.equal(await store.changeAvatar(null), true)
  assert.equal(store.avatarChoice, 'custom')
  assert.equal(store.customAvatar, '')
  assert.equal(store.avatarIsDefault, true)
  assert.equal(store.canResetAvatar, false)
  assert.equal(calls.at(-1).path, '/api/v1/profile/avatar')
  assert.equal(calls.at(-1).method, 'DELETE')

  assert.ok(await store.changeAvatarChoice('transparent'))
  assert.equal(store.avatarChoice, 'transparent')
  assert.equal(store.avatarIsDefault, false)
  assert.ok(store.avatarUrl.endsWith('qilin-memo-transparent.svg'))
  assert.equal(store.avatarClasses['builtin-avatar'], true)
  assert.equal(store.avatarClasses['swatch-light'], false)
  assert.equal(store.avatarClasses['swatch-dark'], false)
  assert.equal(store.avatarAlt, '无背景头像')
  assert.deepEqual(calls.at(-1).body, { avatarChoice: 'transparent' })
  assert.equal(calls.at(-1).path, '/api/v1/settings')
})

test('avatar choice rejects an invalid server response without dropping the current avatar', async t => {
  const { store, calls } = setup(t)
  await store.start('fixture-only')
  assert.ok(await store.loadSettings())
  assert.ok(await store.changeAvatarChoice('black'))
  const before = store.avatarUrl
  calls.length = 0
  const realFetch = globalThis.fetch
  t.mock.method(globalThis, 'fetch', async (path, options) => {
    if (path === '/api/v1/settings' && options.method === 'PUT')
      return new Response(JSON.stringify({ settings: { ...store.settings, avatarChoice: 'bogus' } }), { status: 200, headers: { 'Content-Type': 'application/json' } })
    return realFetch(path, options)
  })
  assert.equal(await store.changeAvatarChoice('cinnabar'), false)
  assert.equal(store.avatarChoice, 'black')
  assert.equal(store.avatarUrl, before)
  assert.equal(store.avatarError, '无法读取本机数据，请从托盘重新打开应用。')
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
  const version = store.dropVersion
  assert.ok(await store.dropTaskIntent('t1', { targetId: 't2', placement: 'after', mode: 'siblings', version }))
  assert.deepEqual(calls.at(-1).body, { targetId: 't2', placement: 'after', mode: 'siblings', version })
  assert.deepEqual(store.groups[0][1].tasks.map(task => task.id), ['t2', 't1'])
  assert.equal(snapshot.tasks[0].allDayDate, before)
  assert.ok(snapshot.tasks[0].sortOrder > snapshot.tasks[1].sortOrder)
})

test('a drag after a local edit renews its version only when the shown revisions still match', async t => {
  const { store, calls, snapshot } = setup(t)
  snapshot.tasks[1].sortOrder = 1
  await store.start('fixture-only', 't1')
  store.draft.body = '尚未写出的正文'
  const version = store.dropVersion
  const intent = { targetId: 't2', placement: 'after', mode: 'siblings', version }
  assert.ok(await store.dropTaskIntent('t1', intent))
  assert.notEqual(calls.at(-1).body.version, version)
  assert.equal(store.current.body, '尚未写出的正文')

  const sourceOrder = store.current.sortOrder
  const beforeAnotherDrag = store.dropVersion
  store.draft.body = '第二次草稿'
  snapshot.tasks[1].revision = '42'
  const drops = calls.filter(call => call.path.endsWith('/drop')).length
  assert.equal(await store.dropTaskIntent('t1', { ...intent, placement: 'before', version: beforeAnotherDrag }), false)
  assert.equal(calls.filter(call => call.path.endsWith('/drop')).length, drops)
  assert.equal(store.current.sortOrder, sourceOrder)
  assert.equal(store.current.body, '第二次草稿')
})

test('scope and view preferences persist independently without flushing a task draft', async t => {
  const { store, calls } = setup(t)
  await store.start('fixture-only', 't1')
  store.draft.body = '预览中的正文草稿'
  const version = store.dropVersion
  assert.ok(await store.setOrder('title'))
  assert.ok(await store.setViewMode('board'))
  assert.equal(store.order, 'default')
  assert.ok(await store.setGroup('section'))
  assert.equal(store.group, 'section')
  assert.equal(store.dropVersion, version)
  assert.equal(store.dirty, true)
  assert.equal(store.draft.body, '预览中的正文草稿')
  assert.equal(calls.some(call => call.method === 'PATCH'), false)

  const reopened = useTasks(createPinia())
  await reopened.start('fixture-only', 't1')
  assert.equal(reopened.viewMode, 'board')
  assert.equal(reopened.group, 'section')
  assert.ok(await reopened.setViewMode('list'))
  assert.equal(reopened.order, 'title')
  await reopened.navigate('list:home')
  assert.equal(reopened.order, 'default')
})

test('legacy timeline or unknown view modes read as list with the list view order/group and are never rewritten', async t => {
  const { store, fetch, calls } = setup(t)
  const headers = new Headers({ 'Content-Type': 'application/json', Authorization: 'Bearer fixture-only' })
  const seed = (scope, view, body) =>
    fetch('/api/v1/view-preferences', { method: 'PUT', headers, body: JSON.stringify({ scope, view, ...body }) })
  // Preferences written by an older build: the list view keeps its own order/group while the active
  // mode points at the removed timeline view, which had its own option set; another scope has an unknown mode.
  await seed('list:work', 'list', { order: 'date', group: 'section' })
  await seed('list:work', 'timeline', { mode: 'timeline', order: 'priority', group: 'list' })
  await seed('list:home', 'list', { mode: 'calendar', order: 'title' })
  const seeded = calls.length
  const preferenceCalls = () => calls.slice(seeded).filter(call => call.path === '/api/v1/view-preferences')
  const stored = async () => (await (await fetch('/api/v1/view-preferences', { method: 'GET', headers })).json()).preferences

  await store.start('fixture-only', 't1')
  assert.equal(store.scope, 'list:work')
  assert.equal(store.viewMode, 'list')
  assert.equal(store.order, 'date')
  assert.equal(store.group, 'section')
  assert.ok(await store.navigate('list:home'))
  assert.equal(store.viewMode, 'list')
  assert.equal(store.order, 'title')
  assert.equal(store.group, 'default')
  assert.deepEqual(preferenceCalls().map(call => call.method), ['GET'], 'reading preferences is write-free')

  // Changing only list options leaves the raw legacy mode and the removed view's options untouched.
  assert.ok(await store.navigate('list:work'))
  assert.ok(await store.setOrder('title'))
  assert.equal(store.viewMode, 'list')
  assert.equal(store.order, 'title')
  assert.equal(store.group, 'section')
  assert.equal((await stored())['list:work'].mode, 'timeline')
  assert.deepEqual((await stored())['list:work'].views.list, { order: 'title', group: 'section' })
  assert.deepEqual((await stored())['list:work'].views.timeline, { order: 'priority', group: 'list' })
  assert.deepEqual(preferenceCalls().filter(call => call.method === 'PUT').map(call => call.body), [
    { scope: 'list:work', view: 'list', order: 'title' },
  ])

  // An explicit choice only ever writes list or board; board has its own option set and the list
  // options survive the round trip.
  assert.ok(await store.setViewMode('board'))
  assert.equal(store.viewMode, 'board')
  assert.equal(store.order, 'default')
  const reopened = useTasks(createPinia())
  await reopened.start('fixture-only', 't1')
  assert.equal(reopened.viewMode, 'board')
  assert.ok(await reopened.setViewMode('list'))
  assert.equal(reopened.viewMode, 'list')
  assert.equal(reopened.order, 'title')
  assert.equal(reopened.group, 'section')
  assert.deepEqual(preferenceCalls().filter(call => call.method === 'PUT').map(call => call.body), [
    { scope: 'list:work', view: 'list', order: 'title' },
    { scope: 'list:work', view: 'list', mode: 'board' },
    { scope: 'list:work', view: 'board', mode: 'list' },
  ])
  assert.deepEqual((await stored())['list:work'].views.timeline, { order: 'priority', group: 'list' })
})

test('search sorting stays local and does not switch the search result layout', async t => {
  const { store, calls } = setup(t)
  await store.start('fixture-only')
  await store.navigate('search')
  assert.ok(await store.setOrder('title'))
  assert.equal(await store.setViewMode('board'), false)
  assert.equal(store.viewMode, 'list')
  assert.equal(store.order, 'title')
  assert.equal(calls.some(call => call.method === 'PUT'), false)
  await store.navigate('all')
  assert.equal(store.order, 'default')
})

test('folders, list appearance and sections share the backend snapshot through deletion', async t => {
  const { store, calls } = setup(t)
  await store.start('fixture-only')
  assert.ok(await store.saveFolder({ name: '项目', icon: '📁' }))
  const folder = store.data.folders[0]
  assert.ok(await store.saveList({ name: '新清单', folderId: folder.id, icon: '🗂', color: '#EC6666' }))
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

test('moving lists clears sections, deleting lists trashes tasks and permanent deletion removes them', async t => {
  const { store, snapshot } = setup(t)
  snapshot.tasks[0].sectionId = 's1'
  await store.start('fixture-only', 't1')
  assert.ok(await store.change(store.current, { listId: 'home' }))
  assert.equal(store.current.listId, 'home')
  assert.equal(store.current.sectionId, null)
  const home = store.lists.get('home')
  assert.ok(await store.removeList(home))
  assert.equal(store.lists.has('home'), false)
  assert.equal(store.tasks.get('t1').deleted, true)
  assert.ok(await store.removePermanently(store.tasks.get('t1')))
  assert.equal(store.tasks.has('t1'), false)
  assert.equal(store.scope, 'trash')
  assert.equal(store.notice, '已永久删除')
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
  await store.select(parent.id)
  store.detailInputs.child = '准备材料'
  await store.add('准备材料', undefined, parent.id)
  assert.equal(store.detailInputs.child, '')
  assert.equal(store.conflict, false)
  assert.deepEqual(calls.filter(call => call.method === 'POST' && call.path === '/api/v1/tasks').at(-1).body, {
    title: '准备材料', parentId: parent.id,
  })
  const dueAtUtcMs = Date.parse('2031-04-02T18:30:00+08:00')
  const reminderAtUtcMs = Date.parse('2031-04-02T18:00:00+08:00')
  const timed = await store.add('定时任务', 'work', undefined, undefined, undefined, {
    allDayDate: null, startAtUtcMs: null, dueAtUtcMs, recurrence: 'weekly', reminderAtUtcMs,
  })
  assert.deepEqual(calls.at(-1).body, {
    title: '定时任务', listId: 'work', allDayDate: null, startAtUtcMs: null,
    dueAtUtcMs, recurrence: 'weekly', reminderAtUtcMs,
  })
  assert.equal(timed.dueAtUtcMs, dueAtUtcMs)
  assert.equal(timed.reminders.length, 1)
  await store.navigate('tomorrow')
  const next = await store.add('连续添加', 'work')
  assert.equal(next.allDayDate, shiftDay(store.today, 1))
  assert.equal(next.dueAtUtcMs, undefined)
  assert.equal(next.reminders.length, 0)
})

test('one list holds tasks and notes while schedules belong only to tasks', async t => {
  const { store, calls } = setup(t)
  await store.start('fixture-only')
  const task = await store.add('混合任务', 'work', undefined, '2026-12-31')
  const note = await store.add('混合笔记', 'work', undefined, '2026-12-31', undefined, undefined, 'note')
  assert.equal(task.kind, 'task')
  assert.equal(note.kind, 'note')
  assert.equal(note.listId, task.listId)
  assert.equal(calls.at(-1).body.kind, 'note')
  assert.equal('allDayDate' in calls.at(-1).body, false)
  await store.navigate('list:work')
  assert.ok(store.visible.some(item => item.id === task.id))
  assert.ok(store.visible.some(item => item.id === note.id))
})

test('duplicate, conversion and parent linking use the latest revision and returned task state', async t => {
  const { store, calls, snapshot } = setup(t)
  await store.start('fixture-only', 't1')
  const original = store.current
  assert.ok(await store.change(original, {
    allDayDate: '2027-01-02', allDayEndDate: '2027-01-04', startAtUtcMs: null, dueAtUtcMs: null,
    recurrence: 'weekly', tags: ['计划'],
  }))
  assert.ok(await store.change(store.current, { checklist: { text: '检查材料' } }))
  assert.ok(await store.change(store.current, { addReminder: Date.parse('2027-01-02T09:00:00+08:00') }))
  const source = store.current
  const copy = await store.duplicateTask(source)
  assert.ok(copy)
  assert.notEqual(copy.id, source.id)
  assert.notEqual(copy.checklist[0].id, source.checklist[0].id)
  assert.equal(copy.reminders.length, 0)
  assert.equal(copy.recurrence, 'none')
  assert.equal(source.reminders.length, 1)
  assert.equal(source.recurrence, 'weekly')
  assert.equal(copy.allDayEndDate, '2027-01-04')
  assert.deepEqual(calls.at(-1).body, { revision: source.revision })
  assert.equal(store.current.id, copy.id)
  assert.equal(store.notice, '已创建副本')

  await store.select(original.id)
  const conversionRevision = store.current.revision
  assert.ok(await store.convertTask(store.current, 'note'))
  assert.equal(calls.at(-1).body.kind, 'note')
  assert.equal(calls.at(-1).body.revision, conversionRevision)
  assert.equal(store.current.kind, 'note')
  assert.equal(store.current.allDayDate, '2027-01-02')
  assert.equal(store.current.allDayEndDate, '2027-01-04')
  assert.equal(store.current.recurrence, 'none')
  assert.deepEqual(store.current.reminders, [])
  const suspended = snapshot.tasks.find(item => item.id === original.id)
  assert.equal(suspended.allDayEndDate, '2027-01-04')
  assert.equal(suspended.recurrence, 'weekly')
  assert.equal(suspended.reminders.length, 1)
  assert.equal(store.notice, '已转换')
  assert.ok(await store.convertTask(store.current, 'task'))
  assert.equal(store.current.kind, 'task')
  assert.equal(store.current.allDayEndDate, '2027-01-04')
  assert.equal(store.current.recurrence, 'weekly')
  assert.equal(store.current.reminders.length, 1)
  const descendant = await store.add('随主任务移动的后代', undefined, original.id)
  assert.ok(descendant)

  const parent = snapshot.tasks.find(item => item.id === 't2')
  parent.sortOrder = 2
  store.tasks.get(parent.id).sortOrder = 2
  const originalChildRank = snapshot.tasks.find(item => item.id === descendant.id).sortOrder
  assert.ok(await store.setParent(store.current, parent.id))
  const { version, ...dropFields } = calls.at(-1).body
  assert.match(version, /^[1-9][0-9]*$/)
  assert.deepEqual(dropFields, { mode: 'manual', placement: 'inside', targetId: parent.id })
  assert.equal(store.current.parentId, parent.id)
  assert.equal(store.tasks.get(descendant.id).parentId, original.id)
  assert.equal(store.tasks.get(descendant.id).sortOrder, originalChildRank)
  assert.equal(parent.sortOrder, 2)
  assert.equal(store.notice, '已关联主任务')
  assert.ok(snapshot.tasks.some(item => item.id === copy.id))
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
  await store.saveList({ name: '资料' })
  const note = await store.add('待整理', store.list.id, undefined, undefined, undefined, undefined, 'note')
  assert.equal(note.kind, 'note')
  assert.equal(store.isActive(note), false)
  await store.change(note, { deleted: true })
  await store.navigate('trash')
  assert.deepEqual(store.visible.map(item => item.title), ['待整理'])
})

test('folder scopes aggregate mixed lists, counts and the valid quick-add target', async t => {
  const { store, snapshot, calls } = setup(t)
  snapshot.folders.push({ id: 'folder-a', name: '聚合文件夹', revision: '1', icon: '', sortOrder: 0 })
  snapshot.lists.find(list => list.id === 'work').folderId = 'folder-a'
  snapshot.lists.find(list => list.id === 'home').folderId = 'folder-a'
  snapshot.lists.find(list => list.id === 'work').sortOrder = 1
  snapshot.lists.find(list => list.id === 'home').sortOrder = 2
  await store.start('fixture-only')
  await store.navigate('folder:folder-a')
  assert.equal(store.heading, '聚合文件夹')
  assert.equal(store.creationList.id, 'work')
  assert.equal(store.counts.get('folder:folder-a'), 3)
  assert.deepEqual(store.visible.map(item => item.id).sort(), ['t1', 't2', 't4'].sort())
  assert.deepEqual(store.groups.map(([, group]) => group.name), ['工作安排', '个人事务'])
  const created = await store.add('聚合清单新任务', store.creationList.id, undefined, undefined, undefined, {
    allDayDate: store.today, reminders: [Date.parse(`${store.today}T09:00+08:00`), Date.parse(`${store.today}T10:00+08:00`)],
  })
  assert.ok(created)
  assert.equal(store.scope, 'folder:folder-a')
  assert.equal(created.reminders.length, 2)
  const post = calls.filter(call => call.method === 'POST' && call.path === '/api/v1/tasks').at(-1)
  assert.deepEqual(post.body.reminders, created.reminders.map(item => item.triggerAtUtcMs))
  assert.equal(Object.prototype.hasOwnProperty.call(post.body, 'reminderAtUtcMs'), false)
  snapshot.folders = []
  await store.refresh(true)
  assert.equal(store.scope, 'all')
})

test('folder aggregates exclude archived members and search week includes overdue tasks', async t => {
  const { store, snapshot } = setup(t)
  snapshot.folders.push({ id: 'folder-a', name: '聚合文件夹', revision: '1', icon: '', sortOrder: 0 })
  snapshot.lists.find(list => list.id === 'work').folderId = 'folder-a'
  snapshot.lists.find(list => list.id === 'home').folderId = 'folder-a'
  snapshot.lists.find(list => list.id === 'work').archived = true
  const overdue = snapshot.tasks[0]
  overdue.allDayDate = '2026-12-20'
  const lists = new Map(snapshot.lists.map(list => [list.id, list]))
  assert.equal(matches(overdue, 'folder:folder-a', lists, '2026-12-27'), false)
  assert.equal(matchesSearch(overdue, lists, '2026-12-27', '', { ...emptySearchFilters(), date: 'week' }), false)
  const active = snapshot.tasks.find(item => item.id === 't4')
  active.allDayDate = '2026-12-20'
  assert.equal(matches(active, 'folder:folder-a', lists, '2026-12-27'), true)
  assert.equal(matchesSearch(active, lists, '2026-12-27', '', { ...emptySearchFilters(), date: 'week' }), true)
})

test('the recurrence editor accepts only the backend-supported rule family', () => {
  for (const rule of ['none', 'daily', 'weekly', 'monthly', 'yearly', 'RRULE:FREQ=DAILY;INTERVAL=2', 'FREQ=WEEKLY;INTERVAL=999',
    'RRULE:FREQ=YEARLY', 'RRULE:FREQ=WEEKLY;BYDAY=MO,TU,WE,TH,FR', 'RRULE:FREQ=DAILY;TT_SKIP=HOLIDAY',
    'RRULE:FREQ=DAILY;TT_SKIP=OFFICIAL_WORKDAY', 'ERULE:NAME=FORGETTINGCURVE;CYCLE=0']) {
    assert.equal(isSupportedRecurrence(rule), true, rule)
  }
  for (const rule of ['RRULE:FREQ=DAILY;COUNT=3', 'RRULE:FREQ=DAILY;UNTIL=20270101T000000Z',
    'RRULE:FREQ=DAILY;INTERVAL=0', 'RRULE:FREQ=DAILY;INTERVAL=1000', 'RRULE:FREQ=DAILY;BYDAY=MO',
    'ERULE:NAME=FORGETTINGCURVE']) {
    assert.equal(isSupportedRecurrence(rule), false, rule)
  }
})

test('date edits submit the complete reminder draft and continuous flag in one revision-checked patch', async t => {
  const { store, snapshot, calls } = setup(t)
  const trigger = Date.parse('2027-01-01T09:00+08:00')
  snapshot.tasks[0].reminders = [{ id: 'r-existing', triggerAtUtcMs: trigger, delivered: true }]
  await store.start('fixture-only', 't1')
  const next = Date.parse('2027-01-02T09:00+08:00')
  assert.ok(await store.change(store.current, {
    allDayDate: '2027-01-02', continuousReminder: true,
    reminders: [{ id: 'r-existing', triggerAtUtcMs: next }, { triggerAtUtcMs: next + 3600000 }],
  }))
  const patch = calls.filter(call => call.method === 'PATCH').at(-1)
  assert.equal(patch.path, '/api/v1/tasks/t1')
  assert.deepEqual(patch.body.reminders, [{ id: 'r-existing', triggerAtUtcMs: next }, { triggerAtUtcMs: next + 3600000 }])
  assert.equal(patch.body.continuousReminder, true)
  assert.equal(calls.some(call => call.path.includes('/reminders')), false)
  assert.equal(store.current.reminders.length, 2)
  assert.equal(store.current.reminders[0].id, 'r-existing')
  assert.equal(store.current.reminders.every(reminder => !reminder.delivered), true)
})

test('list pinning preserves the current view and duplication honors all three completion modes', async t => {
  const { store } = setup(t)
  await store.start('fixture-only')
  assert.ok(await store.setListPinned(store.lists.get('work'), true))
  assert.equal(store.scope, 'all')
  assert.equal(store.lists.get('work').pinned, true)
  const source = store.lists.get('work')
  assert.ok(await store.duplicateList(source, 'active'), store.commandError)
  const active = store.list
  assert.equal(active.pinned, false)
  assert.equal(store.data.tasks.filter(task => task.listId === active.id).length, 2)
  assert.ok(await store.duplicateList(source, 'all-preserve'))
  const preserved = store.list
  assert.equal(store.data.tasks.filter(task => task.listId === preserved.id).length, 3)
  assert.equal(store.data.tasks.filter(task => task.listId === preserved.id && task.completed).length, 1)
  assert.ok(await store.duplicateList(source, 'all-reset'))
  const reset = store.list
  assert.equal(store.data.tasks.filter(task => task.listId === reset.id).length, 3)
  assert.equal(store.data.tasks.filter(task => task.listId === reset.id && task.completed).length, 0)
})

test('saved filters drive CRUD, calendar intersections, builtin notes and deletion fallback', async t => {
  const { store } = setup(t)
  await store.start('fixture-only')
  const spec = {
    version: 1, mode: 'normal', listIds: ['work'], tags: [], date: 'any', startDate: '', endDate: '',
    priorities: [], kinds: [], status: 'any', keyword: '',
  }
  const saved = await store.saveFilter({ name: '工作过滤', spec })
  assert.ok(saved)
  assert.equal(store.data.filters.length, 1)
  store.selectCalendarFilter(saved.id)
  assert.deepEqual(store.calendarViewTasks.map(task => task.listId), ['work', 'work'])
  store.toggleCalendarList('home')
  assert.deepEqual(store.calendarViewTasks, [])
  store.toggleCalendarList('home')
  store.toggleCalendarTag('例会')
  assert.deepEqual(store.calendarViewTasks.map(task => task.id), ['t2'])
  store.toggleCalendarTag('例会')
  store.selectCalendarFilter('builtin:notes')
  assert.deepEqual(store.calendarViewTasks.map(task => task.kind), ['note'])
  assert.equal(store.calendarFilterCounts.get('builtin:notes'), 1)
  store.selectCalendarFilter(saved.id)
  assert.ok(await store.removeFilter(saved))
  assert.equal(store.calendarFilterId, '')
  assert.equal(store.data.filters.length, 0)
})
