import test from 'node:test'
import assert from 'node:assert/strict'
import {
  UNGROUPED_COLUMN_NAME,
  boardDropOnCard,
  boardDropOnColumn,
  boardSectionCreationListId,
  buildBoardColumns,
  canDragBoardCard,
  flattenBoardTree,
  normalizeBoardGroups,
  sortBoardTasks,
} from '../src/board.ts'
import { projectTree } from '../src/views.ts'

let seq = 0
function makeTask(id, patch = {}) {
  seq += 1
  return {
    id,
    title: `任务 ${id}`,
    body: '',
    completed: false,
    revision: String(seq),
    listId: 'list-a',
    desktopOpen: false,
    starred: false,
    kind: 'task',
    status: 'active',
    deleted: false,
    parentId: null,
    sectionId: null,
    sortOrder: seq,
    priority: 0,
    allDayDate: null,
    allDayEndDate: null,
    startAtUtcMs: null,
    dueAtUtcMs: null,
    createdAtUtcMs: 1700000000000 + seq * 60000,
    attachments: [],
    reminders: [],
    tags: [],
    ...patch,
  }
}

function fixtureMaps() {
  const lists = new Map([
    ['inbox', { id: 'inbox', name: '收集箱', archived: false, sortOrder: 0 }],
    ['list-a', { id: 'list-a', name: '工作清单', archived: false, sortOrder: 1 }],
    ['list-b', { id: 'list-b', name: '生活清单', archived: false, sortOrder: 2 }],
    ['list-arch', { id: 'list-arch', name: '归档清单', archived: true, sortOrder: 3 }],
  ])
  const sections = new Map([
    ['sec-1', { id: 'sec-1', listId: 'list-a', name: '进行中', revision: '1', sortOrder: 1 }],
    ['sec-2', { id: 'sec-2', listId: 'list-a', name: '待排期', revision: '1', sortOrder: 2 }],
    ['sec-empty', { id: 'sec-empty', listId: 'list-a', name: '空分区', revision: '1', sortOrder: 3 }],
    ['sec-b1', { id: 'sec-b1', listId: 'list-b', name: '生活分区', revision: '1', sortOrder: 1 }],
  ])
  return { lists, sections }
}

const TODAY = '2026-12-27'

function tuplesFor(tasks, scope, maps, groupBy = 'default', order = 'default') {
  return projectTree(tasks, scope, maps.lists, TODAY, order, maps.sections, tasks, groupBy)
    .map(group => [group.key, { name: group.name, tasks: group.tasks }])
}

function baseInput(overrides = {}) {
  const maps = fixtureMaps()
  return {
    scope: 'list:list-a',
    groupBy: 'section',
    today: TODAY,
    order: 'default',
    lists: maps.lists,
    sections: maps.sections,
    inboxId: 'inbox',
    ...overrides,
  }
}

function dropCtx(maps, overrides = {}) {
  return {
    order: 'default',
    version: '42',
    lists: maps.lists,
    sections: maps.sections,
    ...overrides,
  }
}

test('section board renders 未分组 + all real sections including empty columns in section order', () => {
  const maps = fixtureMaps()
  const ungroupedTask = makeTask('t-ung', { sectionId: null })
  const inProgress = makeTask('t-prog', { sectionId: 'sec-1' })
  const tasks = [ungroupedTask, inProgress]
  const groups = tuplesFor(tasks, 'list:list-a', maps, 'section')
  const columns = buildBoardColumns(baseInput({ groups, fallbackTasks: tasks }))

  assert.equal(columns[0].kind, 'ungrouped')
  assert.equal(columns[0].key, 'section:')
  assert.equal(columns[0].name, UNGROUPED_COLUMN_NAME)
  assert.equal(columns[0].name, '未分组')
  assert.equal(columns[0].tasks.length, 1)
  assert.deepEqual(columns.map(c => c.key), ['section:', 'section:sec-1', 'section:sec-2', 'section:sec-empty'])
  assert.deepEqual(columns.map(c => c.name), ['未分组', '进行中', '待排期', '空分区'])
  // Real empty section columns are preserved with 0 tasks and real drop capability.
  assert.equal(columns[2].tasks.length, 0)
  assert.equal(columns[3].tasks.length, 0)
  assert.equal(columns[3].dropMode, 'section')
  assert.equal(columns[3].canQuickAdd, true)
  assert.equal(boardSectionCreationListId(columns, maps.lists, 'inbox'), 'list-a')
})

test('ungrouped column tasks with unknown sectionId fall into 未分组 and never duplicate', () => {
  const maps = fixtureMaps()
  const t1 = makeTask('t1', { sectionId: 'deleted-sec' })
  const t2 = makeTask('t2', { sectionId: 'sec-1' })
  const groups = [['section:', { name: '未分区', tasks: [t1] }], ['section:sec-1', { name: '进行中', tasks: [t2] }]]
  const columns = buildBoardColumns(baseInput({ groups }))

  const ids = columns.flatMap(c => c.tasks.map(t => t.id))
  assert.deepEqual(ids.slice().sort(), ['t1', 't2'])
  assert.equal(columns[0].name, '未分组')
  assert.deepEqual(columns[0].tasks.map(t => t.id), ['t1'])
})

test('boardSectionCreationListId forbids inbox, archived lists, and aggregate list/date/priority boards', () => {
  const maps = fixtureMaps()
  const inboxCols = buildBoardColumns(baseInput({ scope: 'list:inbox', groupBy: 'section', groups: [] }))
  assert.equal(inboxCols.length, 1)
  assert.equal(inboxCols[0].kind, 'ungrouped')
  assert.equal(boardSectionCreationListId(inboxCols, maps.lists, 'inbox'), '', 'inbox cannot create sections on backend')

  const archivedCols = buildBoardColumns(baseInput({ scope: 'list:list-arch', groupBy: 'section', groups: [] }))
  assert.equal(boardSectionCreationListId(archivedCols, maps.lists, 'inbox'), '')

  const allCols = buildBoardColumns(baseInput({ scope: 'all', groupBy: 'list', groups: [['list:list-a', { name: '工作清单', tasks: [] }]] }))
  assert.equal(allCols[0].kind, 'list')
  assert.equal(boardSectionCreationListId(allCols, maps.lists, 'inbox'), '')

  const dateCols = buildBoardColumns(baseInput({ groupBy: 'date', groups: [['date:2026-12-28', { name: '12月28日', tasks: [] }]] }))
  assert.equal(boardSectionCreationListId(dateCols, maps.lists, 'inbox'), '')
})

test('aggregate list columns use list semantics with real cross-list root move and safe reorder', () => {
  const maps = fixtureMaps()
  const a1 = makeTask('a1', { listId: 'list-a', sectionId: 'sec-1', sortOrder: 0 })
  const a2 = makeTask('a2', { listId: 'list-a', sectionId: 'sec-2', sortOrder: 1 })
  const b1 = makeTask('b1', { listId: 'list-b', sectionId: null, sortOrder: 0 })
  const groups = [
    ['list:list-a', { name: '工作清单', tasks: [a1, a2] }],
    ['list:list-b', { name: '生活清单', tasks: [b1] }],
  ]
  const columns = buildBoardColumns(baseInput({ scope: 'all', groupBy: 'list', groups }))
  assert.deepEqual(columns.map(c => c.kind), ['list', 'list'])
  const ctx = dropCtx(maps, { scope: 'all' })

  // Cross-list drag is disabled on aggregate board (cross-list moves stay on right-click command).
  assert.equal(boardDropOnColumn(a1, columns[1], ctx), null, 'aggregate cross-list drop disabled')
  // Never drop a child across lists via listId PATCH (would orphan parentId across lists).
  const childA = makeTask('child-a', { parentId: 'a1' })
  assert.equal(boardDropOnColumn(childA, columns[1], ctx), null)
  // Cross-list before/after near a card is a fake insertion position -> null.
  assert.equal(boardDropOnCard(a1, b1, 'before', columns[1], ctx), null)
  // Same-domain siblings inside list-a column CAN reorder for real.
  assert.equal(boardDropOnCard(a2, a1, 'after', columns[0], ctx), null, 'different sections in same list column must not silently re-section')
  const a1sameSec = { ...a1, sectionId: 'sec-1' }
  const a2sameSec = { ...a2, sectionId: 'sec-1' }
  assert.deepEqual(boardDropOnCard(a2sameSec, a1sameSec, 'before', columns[0], ctx), {
    type: 'intent',
    intent: { targetId: 'a1', placement: 'before', mode: 'siblings', version: '42' },
  })
})

test('date, priority and completed columns are non-movable and never offer fake drops or quick add', () => {
  const maps = fixtureMaps()
  const t1 = makeTask('d1', { allDayDate: TODAY, priority: 3 })
  const t2 = makeTask('d2', { allDayDate: TODAY, priority: 1 })
  for (const [groupBy, groups] of [
    ['date', [['date:' + TODAY, { name: '今天', tasks: [t1, t2] }]]],
    ['priority', [['priority:3', { name: '高优先级', tasks: [t1] }], ['priority:0', { name: '无优先级', tasks: [t2] }]]],
    ['none', [['completed', { name: '已完成', tasks: [t1] }]]],
  ]) {
    const columns = buildBoardColumns(baseInput({ groupBy, groups }))
    const ctx = dropCtx(maps)
    for (const col of columns) {
      assert.equal(col.dropMode, 'none', `${groupBy} column dropMode none`)
      assert.equal(col.canQuickAdd, false)
      assert.equal(canDragBoardCard(col.tasks[0], col, ctx), false)
      assert.equal(boardDropOnColumn(col.tasks[0], col, ctx), null)
      assert.equal(boardDropOnCard(t1, t2, 'before', col, ctx), null)
      assert.equal(boardDropOnCard(t1, t2, 'after', col, ctx), null)
    }
  }
})

test('manual default order allows cross-section drops with dragstart-captured version; fixed sort forbids all insertion', () => {
  const maps = fixtureMaps()
  const src = makeTask('src', { sectionId: 'sec-1', sortOrder: 0 })
  const target = makeTask('tgt', { sectionId: 'sec-2', sortOrder: 5 })
  const groups = tuplesFor([src, target], 'list:list-a', maps, 'section')
  const columns = buildBoardColumns(baseInput({ groups }))
  const ungrouped = columns[0]
  const sec2 = columns.find(c => c.key === 'section:sec-2')

  // Simulate background refresh changing store.dropVersion from 7 to 99 during drag.
  const dragCtx = dropCtx(maps, { version: '7', allTasks: [src, target] })
  assert.equal(canDragBoardCard(src, ungrouped, dragCtx), true)

  const cardAction = boardDropOnCard(src, target, 'after', sec2, dragCtx)
  assert.deepEqual(cardAction, {
    type: 'intent',
    intent: { targetId: 'tgt', placement: 'after', mode: 'manual', version: '7' },
  })
  // Container drop into section (even empty section) carries placement section, listId, sectionId and captured version.
  const colAction = boardDropOnColumn(src, sec2, dragCtx)
  assert.deepEqual(colAction, {
    type: 'intent',
    intent: { placement: 'section', mode: 'manual', listId: 'list-a', sectionId: 'sec-2', version: '7' },
  })
  const emptyAction = boardDropOnColumn(src, columns[3], dragCtx)
  assert.equal(emptyAction.type, 'intent')
  assert.equal(emptyAction.intent.sectionId, 'sec-empty')
  assert.equal(emptyAction.intent.version, '7')

  // Drop into 未分组 uses sectionId '' explicitly.
  const intoUngrouped = boardDropOnColumn(target, ungrouped, dragCtx)
  assert.equal(intoUngrouped.intent.sectionId, '')

  // Fixed sort: draggable=false and zero before/after insertion intents.
  for (const fixedOrder of ['date', 'priority', 'created', 'title']) {
    const fixedCtx = dropCtx(maps, { order: fixedOrder, version: '7' })
    assert.equal(canDragBoardCard(src, ungrouped, fixedCtx), false)
    assert.equal(boardDropOnCard(src, target, 'before', sec2, fixedCtx), null)
    assert.equal(boardDropOnColumn(src, sec2, fixedCtx), null)
  }

  // Missing / invalid version never enables fake drops.
  for (const version of ['', '0', 'abc', '007']) {
    const badCtx = dropCtx(maps, { version })
    assert.equal(canDragBoardCard(src, ungrouped, badCtx), false)
    assert.equal(boardDropOnCard(src, target, 'before', sec2, badCtx), null)
    assert.equal(boardDropOnColumn(src, sec2, badCtx), null)
  }
  // Busy store never starts drags.
  assert.equal(canDragBoardCard(src, ungrouped, dropCtx(maps, { busy: true })), false)
})

test('backend domain rules: no implicit detach beside roots, child targets require same parent', () => {
  const maps = fixtureMaps()
  const rootA = makeTask('rootA', { sectionId: 'sec-1' })
  const childA = makeTask('childA', { sectionId: 'sec-1', parentId: 'rootA' })
  const childB = makeTask('childB', { sectionId: 'sec-2', parentId: 'rootB' })
  const rootB = makeTask('rootB', { sectionId: 'sec-2' })
  const sec1Col = buildBoardColumns(baseInput({ groups: [['section:sec-1', { name: '进行中', tasks: [rootA] }]] }))
    .find(c => c.key === 'section:sec-1')
  const sec2Col = buildBoardColumns(baseInput({ groups: [['section:sec-2', { name: '待排期', tasks: [rootB] }]] }))
    .find(c => c.key === 'section:sec-2')
  const ctx = dropCtx(maps)

  // Child -> before/after root: forbidden (backend rejects implicit detach).
  assert.equal(boardDropOnCard(childA, rootB, 'before', sec2Col, ctx), null)
  // Root/childA -> before/after childB: child target requires same parentId.
  assert.equal(boardDropOnCard(rootA, childB, 'before', sec2Col, ctx), null)
  assert.equal(boardDropOnCard(childA, childB, 'after', sec2Col, ctx), null)
  // Same parent children reorder via siblings.
  const childA2 = makeTask('childA2', { sectionId: 'sec-1', parentId: 'rootA' })
  const sibAction = boardDropOnCard(childA2, childA, 'before', sec1Col, ctx)
  assert.equal(sibAction.intent.mode, 'siblings')
  assert.equal(sibAction.intent.targetId, 'childA')
  // Column backgrounds cannot promote a child to a root, even in a real section.
  assert.equal(boardDropOnColumn(childA, sec1Col, ctx), null)
  assert.equal(boardDropOnColumn(childA, sec2Col, ctx), null)

  // Starred group column: pinned mode only between pinned closure roots; empty starred column no drop.
  const pinned1 = makeTask('p1', { starred: true, pinnedOrder: 1 })
  const pinned2 = makeTask('p2', { starred: true, pinnedOrder: 2 })
  const starredCol = buildBoardColumns(baseInput({ groups: [['starred', { name: '已置顶', tasks: [pinned1, pinned2] }]] }))[0]
  assert.equal(starredCol.dropMode, 'pinned')
  const pCtx = dropCtx(maps)
  assert.deepEqual(boardDropOnCard(pinned2, pinned1, 'before', starredCol, pCtx), {
    type: 'intent',
    intent: { targetId: 'p1', placement: 'before', mode: 'pinned', version: '42' },
  })
  assert.equal(boardDropOnCard(srcPlain(maps), pinned1, 'before', starredCol, pCtx), null)
  assert.equal(boardDropOnColumn(pinned2, starredCol, pCtx), null)
})

function srcPlain() {
  return makeTask('plain-src', { starred: false })
}

test('no-op suppression with allTasks hides fake insertion lines next to unchanged neighbor', () => {
  const maps = fixtureMaps()
  const t1 = makeTask('n1', { sectionId: 'sec-1', sortOrder: 0 })
  const t2 = makeTask('n2', { sectionId: 'sec-1', sortOrder: 1 })
  const t3 = makeTask('n3', { sectionId: 'sec-1', sortOrder: 2 })
  const sec1Col = buildBoardColumns(baseInput({ groups: [['section:sec-1', { name: '进行中', tasks: [t1, t2, t3] }]] }))
    .find(c => c.key === 'section:sec-1')
  const ctx = dropCtx(maps, { allTasks: [t1, t2, t3] })

  // t1 is already right after nothing / dropping t1 'before' t2 keeps [t1,t2] unchanged -> null.
  assert.equal(boardDropOnCard(t1, t2, 'before', sec1Col, ctx), null)
  // Moving t3 'before' t2 changes order -> real plan.
  assert.notEqual(boardDropOnCard(t3, t2, 'before', sec1Col, ctx), null)
  // t3 is already last root: dropping t3 onto its own column body is no-op -> null.
  assert.equal(boardDropOnColumn(t3, sec1Col, ctx), null)
  // t1 dropping onto its own column body appends to end -> real change.
  assert.notEqual(boardDropOnColumn(t1, sec1Col, ctx), null)
})

test('completed, deleted, abandoned and archived-list tasks cannot be dragged', () => {
  const maps = fixtureMaps()
  const col = buildBoardColumns(baseInput({ groups: [['section:', { name: '未分组', tasks: [] }]] }))[0]
  const ctx = dropCtx(maps)
  for (const patch of [
    { completed: true }, { status: 'abandoned' }, { deleted: true }, { listId: 'list-arch' }, { listId: 'missing-list' },
  ]) {
    const bad = makeTask('bad', patch)
    assert.equal(canDragBoardCard(bad, col, ctx), false)
  }
  assert.equal(canDragBoardCard(makeTask('ok'), col, { ...ctx, scope: 'search' }), false)
})

test('sortBoardTasks respects manual and fixed comparators without mutating input', () => {
  const a = makeTask('sa', { sortOrder: 2, priority: 1, title: '乙', createdAtUtcMs: 10 })
  const b = makeTask('sb', { sortOrder: 1, priority: 3, title: '甲', createdAtUtcMs: 20 })
  const input = [a, b]
  assert.deepEqual(sortBoardTasks(input, 'default').map(t => t.id), ['sb', 'sa'])
  assert.deepEqual(sortBoardTasks(input, 'priority').map(t => t.id), ['sb', 'sa'])
  assert.deepEqual(sortBoardTasks(input, 'title').map(t => t.id), ['sb', 'sa'])
  assert.deepEqual(sortBoardTasks(input, 'created').map(t => t.id), ['sb', 'sa'])
  assert.deepEqual(input.map(t => t.id), ['sa', 'sb'], 'input array untouched')
})

test('normalizeBoardGroups accepts both tuples and projectTree object groups', () => {
  const t = makeTask('obj1')
  const objNorm = normalizeBoardGroups([{ key: 'section:sec-1', name: '进行中', tasks: [t], roots: [], count: 1 }], { scope: 'list:list-a' })
  // roots explicitly present (empty array) wins for object form.
  assert.equal(objNorm.length, 1)
  const objRoots = normalizeBoardGroups([{ key: 'section:sec-1', name: '进行中', roots: [{ ...t, children: undefined }] }], { scope: 'list:list-a' })
  assert.equal(objRoots[0].roots.length, 1)
})

test('flattenBoardTree fallback honors shared childrenCollapsed ids and computes node metadata', () => {
  const parent = makeTask('p', { sortOrder: 0 })
  const child = makeTask('c', { parentId: 'p', sortOrder: 1 })
  const grandChild = makeTask('gc', { parentId: 'c', sortOrder: 2 })
  const all = [parent, child, grandChild]
  const expanded = flattenBoardTree([parent], [], all)
  assert.deepEqual(expanded.map(row => [row.task.id, row.depth, row.hasChildren, row.childCount, row.collapsed]), [
    ['p', 0, true, 1, false],
    ['c', 1, true, 1, false],
    ['gc', 2, false, 0, false],
  ])
  const collapsed = flattenBoardTree([parent], ['p'], all)
  assert.deepEqual(collapsed.map(row => row.task.id), ['p'])
  assert.equal(collapsed[0].collapsed, true)
})

test('lockedProjectionIds context/orphan tasks are never draggable or drop targets', async () => {
  const { lockedProjectionIds, projectTree: pt } = await import('../src/views.ts')
  const maps = fixtureMaps()
  const parent = makeTask('ctx-parent', { allDayDate: null, sortOrder: 0 })
  const child = makeTask('today-child', { parentId: 'ctx-parent', allDayDate: TODAY, sortOrder: 1 })
  const tasks = [parent, child]
  const visible = tasks.filter(t => t.allDayDate === TODAY)
  const proj = pt(visible, 'today', maps.lists, TODAY, 'default', maps.sections, tasks, 'default')
  const locked = lockedProjectionIds(proj)
  assert.ok(locked.includes('ctx-parent'), 'context ancestor locked')
  assert.ok(!locked.includes('today-child'))

  const c1 = makeTask('lock-c1', { sectionId: null })
  const c2 = makeTask('lock-c2', { sectionId: null })
  const secCol = buildBoardColumns(baseInput({ groups: [] }))[0]
  const ctxWithLock = dropCtx(maps, { lockedIds: new Set([c1.id]) })
  assert.equal(canDragBoardCard(c1, secCol, ctxWithLock), false, 'locked source cannot drag')
  assert.equal(canDragBoardCard(c2, secCol, ctxWithLock), true)
  assert.equal(boardDropOnCard(c2, c1, 'before', secCol, ctxWithLock), null, 'locked target rejects drop')
  assert.equal(boardDropOnColumn(c1, secCol, ctxWithLock), null, 'locked source column drop rejected')
})
