import assert from 'node:assert/strict'
import { test } from 'node:test'
import {
  canDragTreeTask, comparePinned, dropZone, flattenTree, isNoopTreeDrop, isPinnedRoot,
  lockedProjectionIds, manualLess, projectTree, sectionDropIntent, sectionIdForGroupKey, supportedGroups,
  taskGroups, treeDropIntent, withDropVersion,
} from '../src/views.ts'

const TODAY = '2026-12-27'

function makeTask(id, options = {}) {
  return {
    id,
    title: options.title || id,
    body: '',
    completed: false,
    revision: '1',
    listId: 'work',
    desktopOpen: false,
    starred: false,
    kind: 'task',
    status: 'active',
    deleted: false,
    parentId: null,
    sectionId: null,
    sortOrder: 0,
    priority: 0,
    createdAtUtcMs: 1000,
    attachments: [],
    ...options,
  }
}

function setupLists(lists = [{ id: 'work', name: '工作' }, { id: 'home', name: '生活' }, { id: 'arch', name: '归档', archived: true }]) {
  return new Map(lists.map(list => [list.id, list]))
}

function groupByKey(groups, key) {
  const found = groups.find(group => group.key === key)
  assert.ok(found, `expected group ${key} in [${groups.map(g => g.key).join(', ')}]`)
  return found
}

test('visible-scope tree builds on real visible ancestors with transparent pass-through outside context scopes', () => {
  const grand = makeTask('grand', { sortOrder: 0, allDayDate: TODAY })
  const mid = makeTask('mid', { parentId: 'grand', sortOrder: 0, allDayDate: '2026-12-28' })
  const leaf = makeTask('leaf', { parentId: 'mid', sortOrder: 1, allDayDate: TODAY })
  const direct = makeTask('direct', { parentId: 'grand', sortOrder: 2, allDayDate: TODAY })
  const all = [grand, mid, leaf, direct]
  const lists = setupLists()

  // In list scope (not a search/date partial filter), hidden intermediate mid is passed through transparently.
  const through = projectTree([grand, leaf, direct], 'list:work', lists, TODAY, 'default', new Map(), all, 'none')
  const gRoot = through[0].roots[0]
  assert.equal(gRoot.task.id, 'grand')
  assert.equal(gRoot.hasChildren, true)
  assert.equal(gRoot.childCount, 2)
  assert.deepEqual(gRoot.children.map(n => n.task.id), ['leaf', 'direct'])
  assert.equal(gRoot.children[0].depth, 1)
  assert.equal(gRoot.children[0].orphan, false)
  assert.equal(gRoot.children[0].context, false)
  // Original Task records are never reparented or mutated by projection.
  assert.equal(leaf.parentId, 'mid')
  assert.equal(direct.parentId, 'grand')
  assert.equal(leaf.allDayDate, TODAY)

  // In list scope with neither grand nor mid visible, leaf becomes a promoted orphan root (locked).
  const orphanGroups = projectTree([leaf, direct], 'list:work', lists, TODAY, 'default', new Map(), all, 'none')
  const orphanRows = flattenTree(orphanGroups[0].roots)
  assert.deepEqual(orphanRows.map(r => [r.task.id, r.depth, r.orphan]), [['leaf', 0, true], ['direct', 0, true]])
  assert.deepEqual(lockedProjectionIds(orphanGroups).sort(), ['direct', 'leaf'])
})

test('root key is inherited by whole branch: pinned root + non-pinned child stay in starred together', () => {
  const lists = setupLists()
  const pin = makeTask('pin', { starred: true, pinnedAtUtcMs: 5000, pinnedOrder: 1, sortOrder: 0, sectionId: 'sA' })
  const plainChild = makeTask('plainChild', { parentId: 'pin', starred: false, sortOrder: 0, allDayDate: '2026-12-30', sectionId: 'sA' })
  const pinnedChild = makeTask('pinnedChild', { parentId: 'pin', starred: true, pinnedAtUtcMs: 9000, sortOrder: 1, sectionId: 'sA' })
  const doneVisibleChild = makeTask('doneChild', { parentId: 'pin', completed: true, status: 'completed', sortOrder: 2, sectionId: 'sA' })
  const otherRoot = makeTask('otherRoot', { sortOrder: 3, sectionId: 'sA' })
  const sA = { id: 'sA', listId: 'work', name: '阶段A', revision: '1', sortOrder: 1 }
  const sections = new Map([['sA', sA]])
  const all = [pin, plainChild, pinnedChild, doneVisibleChild, otherRoot]

  // showCompleted=true so doneVisibleChild is in visible; non-pinned child must follow pinned root into starred.
  const visible = [pin, plainChild, pinnedChild, doneVisibleChild, otherRoot]
  const groups = projectTree(visible, 'list:work', lists, TODAY, 'default', sections, all)
  assert.equal(groups[0].key, 'starred')
  assert.equal(groups[0].name, '已置顶')
  assert.deepEqual(groups[0].tasks.map(t => t.id), ['pin'])
  const pinRoot = groups[0].roots[0]
  assert.deepEqual(pinRoot.children.map(n => n.task.id), ['plainChild', 'pinnedChild', 'doneChild'])
  assert.equal(groups[0].count, 4, 'all 4 matching visible tasks counted in starred group')
  const sGroup = groupByKey(groups, 'section:sA')
  assert.deepEqual(sGroup.tasks.map(t => t.id), ['otherRoot'])
  assert.ok(!sGroup.tasks.some(t => t.id === 'plainChild'))
  assert.ok(!sGroup.tasks.some(t => t.id === 'doneChild'), 'completed visible child stays under active parent, not separate done group')

  // Unpinned root with a starred child keeps the child in the root's group, not in starred.
  const starredChildOnly = makeTask('scOnly', { parentId: 'otherRoot', starred: true, pinnedAtUtcMs: 8000, sortOrder: 0 })
  const g2 = projectTree([otherRoot, starredChildOnly], 'list:work', lists, TODAY, 'default', sections, [otherRoot, starredChildOnly, pin])
  assert.ok(!g2.some(g => g.key === 'starred'))
  assert.deepEqual(groupByKey(g2, 'section:sA').roots[0].children.map(n => n.task.id), ['scOnly'])
})

test('date and priority groups bucket by tree root and keep differing children under their parent', () => {
  const lists = setupLists()
  const p = makeTask('p', { sortOrder: 0, allDayDate: TODAY, effectiveDate: TODAY, priority: 3 })
  const cLate = makeTask('cLate', { parentId: 'p', sortOrder: 1, allDayDate: '2026-12-30', effectiveDate: '2026-12-30', priority: 0 })
  const cNone = makeTask('cNone', { parentId: 'p', sortOrder: 2, allDayDate: null, effectiveDate: null, priority: 1 })
  const otherDay = makeTask('otherDay', { sortOrder: 3, allDayDate: '2026-12-29', effectiveDate: '2026-12-29', priority: 0 })
  const all = [p, cLate, cNone, otherDay]
  const listsMap = lists

  const byDate = projectTree(all, 'list:work', listsMap, TODAY, 'default', new Map(), all, 'date')
  assert.deepEqual(byDate.map(g => g.key), [`date:${TODAY}`, 'date:2026-12-29'])
  assert.deepEqual(byDate[0].roots[0].task.id, 'p')
  assert.deepEqual(byDate[0].roots[0].children.map(n => n.task.id), ['cLate', 'cNone'])
  assert.equal(byDate[0].count, 3)

  const byPriority = projectTree(all, 'list:work', listsMap, TODAY, 'default', new Map(), all, 'priority')
  assert.deepEqual(byPriority.map(g => g.key), ['priority:3', 'priority:0'])
  assert.deepEqual(byPriority[0].roots[0].children.map(n => n.task.id), ['cLate', 'cNone'])
  assert.equal(byPriority[0].count, 3)

  // Even default today date grouping keeps an overdue child under its today parent.
  const overdueChild = makeTask('ovChild', { parentId: 'p', allDayDate: '2026-12-20', effectiveDate: '2026-12-20' })
  const todayGroups = projectTree([p, overdueChild], 'today', listsMap, TODAY, 'default', new Map(), [p, overdueChild])
  assert.deepEqual(todayGroups.map(g => g.key), [`date:${TODAY}`])
  assert.deepEqual(todayGroups[0].roots[0].children.map(n => n.task.id), ['ovChild'])
})

test('search/date partial filters supplement only compatible ancestor chains and mark context rows non-sortable', () => {
  const lists = setupLists()
  const p = makeTask('p', { title: '父项目', sortOrder: 0, allDayDate: '2026-12-30' })
  const mid = makeTask('mid', { parentId: 'p', sortOrder: 0, allDayDate: '2026-12-29' })
  const hit = makeTask('hit', { parentId: 'mid', sortOrder: 1, allDayDate: TODAY })
  const sibling = makeTask('sibling', { parentId: 'mid', sortOrder: 0, allDayDate: '2026-12-30' })
  const unrelated = makeTask('unrelated', { parentId: 'p', sortOrder: 5, allDayDate: '2026-12-30' })
  const all = [p, mid, hit, sibling, unrelated]

  // Only 'hit' matched the query/date filter; context ancestors p and mid are supplemented.
  const groups = projectTree([hit], 'search', lists, TODAY, 'default', new Map(), all)
  assert.equal(groups.length, 1)
  const flat = flattenTree(groups[0].roots)
  assert.deepEqual(flat.map(r => [r.task.id, r.depth, r.context]), [
    ['p', 0, true], ['mid', 1, true], ['hit', 2, false],
  ])
  assert.equal(groups[0].count, 1, 'count reflects matching tasks only, not context ancestors')
  assert.deepEqual(lockedProjectionIds(groups), ['p', 'mid'])

  // Context records must not be dragged or used as row drop targets.
  const ctx = {
    allTasks: all, lists, order: 'default', group: 'default', groupKey: 'search', scope: 'search',
    lockedIds: lockedProjectionIds(groups),
  }
  assert.equal(treeDropIntent(p, mid, 'inside', ctx), null, 'context source cannot nest')
  assert.equal(treeDropIntent(hit, p, 'before', ctx), null, 'context target cannot anchor before/after')
  assert.equal(treeDropIntent(hit, mid, 'inside', ctx), null, 'context target cannot be drop container')
  // Scoped search itself disallows manual sort even for matching hits.
  assert.equal(canDragTreeTask(hit, lists, 'search', 'search'), false)

  // Lifecycle / list boundary: a deleted parent is never supplemented; the child stays an orphan root and locked.
  const deadParent = makeTask('dead', { parentId: null, deleted: true })
  const orphanChild = makeTask('oc', { parentId: 'dead', allDayDate: TODAY })
  const oGroups = projectTree([orphanChild], 'today', lists, TODAY, 'default', new Map(), [deadParent, orphanChild])
  const oFlat = flattenTree(oGroups[0].roots)
  assert.deepEqual(oFlat.map(r => r.task.id), ['oc'], 'deleted context ancestor is never supplemented')
  assert.equal(oFlat[0].orphan, true)
  assert.deepEqual(lockedProjectionIds(oGroups), ['oc'])
  assert.equal(sectionDropIntent(orphanChild, 'work', '', {
    lists, sections: new Map(), allTasks: [deadParent, orphanChild], scope: 'today', lockedIds: ['oc'],
  }), null, 'orphan cannot be section-sorted from filtered view')

  // Completed/abandoned ancestor is not supplemented into an active matching descendant chain.
  const closedParent = makeTask('cp', { completed: true, status: 'completed' })
  const activeChild = makeTask('ac', { parentId: 'cp', allDayDate: TODAY })
  const boundary = projectTree([activeChild], 'today', lists, TODAY, 'default', new Map(), [closedParent, activeChild])
  assert.deepEqual(flattenTree(boundary[0].roots).map(r => r.task.id), ['ac'])
  assert.equal(flattenTree(boundary[0].roots)[0].orphan, true)
})

test('completed and trash history scopes keep context boundary and disable manual sorting', () => {
  const lists = setupLists()
  const parentDone = makeTask('pd', { completed: true, status: 'completed', sortOrder: 0 })
  const childDone = makeTask('cd', { parentId: 'pd', completed: true, status: 'completed', sortOrder: 0 })
  const childActiveHidden = makeTask('ca', { parentId: 'pd', completed: false })
  const groups = projectTree([parentDone, childDone], 'completed', lists, TODAY, 'default', new Map(),
    [parentDone, childDone, childActiveHidden])
  assert.equal(groups.length, 1)
  assert.equal(groups[0].key, 'completed')
  assert.deepEqual(groups[0].tasks.map(t => t.id), ['pd'])
  assert.deepEqual(groups[0].roots[0].children.map(n => n.task.id), ['cd'])
  assert.deepEqual(lockedProjectionIds(groups), [], 'no context supplementation in history pages')
  assert.equal(canDragTreeTask(parentDone, lists, 'completed', 'completed'), false)
  assert.equal(treeDropIntent(childDone, parentDone, 'before', {
    allTasks: [parentDone, childDone], lists, order: 'default', group: 'default', groupKey: 'completed', scope: 'completed',
  }), null)
})

test('children always sort by real sibling domain order and ignore store.order', () => {
  const parent = makeTask('p', { sortOrder: 0, allDayDate: TODAY })
  const hidden = makeTask('hidden', { parentId: 'p', sortOrder: 1, allDayDate: '2026-12-30' })
  const a = makeTask('a', { parentId: 'p', sortOrder: 2, priority: 0, createdAtUtcMs: 100 })
  const b = makeTask('b', { parentId: 'p', sortOrder: 3, priority: 3, createdAtUtcMs: 200 })
  const c = makeTask('c', { parentId: 'p', sortOrder: 4, priority: 1, createdAtUtcMs: 300 })
  const lists = setupLists()
  const topRoot = makeTask('topRoot', { sortOrder: 9, priority: 3 })
  const visible = [a, b, c, parent]
  const all = [...visible, hidden, topRoot]

  for (const order of ['default', 'priority', 'date', 'title', 'created']) {
    const groups = projectTree(visible, 'list:work', lists, TODAY, order, new Map(), all, 'none')
    const pNode = groups[0].roots.find(n => n.task.id === 'p')
    assert.ok(pNode)
    assert.deepEqual(pNode.children.map(n => n.task.id), ['a', 'b', 'c'], `children order for ${order}`)
    assert.equal(pNode.childCount, 3)
  }
  const withTop = projectTree([...visible, topRoot], 'list:work', lists, TODAY, 'priority', new Map(), all, 'none')
  assert.equal(withTop[0].roots[0].task.id, 'topRoot', 'non-pinned top-level roots follow order=priority')
  assert.deepEqual(withTop[0].roots.find(n => n.task.id === 'p').children.map(n => n.task.id), ['a', 'b', 'c'])
  assert.deepEqual([...visible.map(t => t.id)], ['a', 'b', 'c', 'p'], 'input visible array is not mutated')
})

test('collapse controls flattenTree output and handles deep trees and corrupt cycles safely', () => {
  const r1 = makeTask('r1', { sortOrder: 0 })
  const c1 = makeTask('c1', { parentId: 'r1', sortOrder: 0 })
  const g1 = makeTask('g1', { parentId: 'c1', sortOrder: 0 })
  const c2 = makeTask('c2', { parentId: 'r1', sortOrder: 1 })
  const r2 = makeTask('r2', { sortOrder: 1 })
  const lists = setupLists()
  const groups = projectTree([r1, c1, g1, c2, r2], 'list:work', lists, TODAY, 'default', new Map(), [r1, c1, g1, c2, r2], 'none')
  const roots = groups[0].roots

  const expanded = flattenTree(roots)
  assert.deepEqual(expanded.map(row => row.task.id), ['r1', 'c1', 'g1', 'c2', 'r2'])
  assert.deepEqual(expanded.map(row => row.depth), [0, 1, 2, 1, 0])
  assert.deepEqual(expanded.map(row => row.hasChildren), [true, true, false, false, false])

  const folded = flattenTree(roots, new Set(['r1']))
  assert.deepEqual(folded.map(row => row.task.id), ['r1', 'r2'])
  assert.equal(folded[0].collapsed, true)
  assert.equal(folded[0].hasChildren, true)

  const innerFolded = flattenTree(roots, ['c1'])
  assert.deepEqual(innerFolded.map(row => row.task.id), ['r1', 'c1', 'c2', 'r2'])
  assert.deepEqual(innerFolded.map(row => row.depth), [0, 1, 1, 0])

  const deep = []
  for (let i = 0; i < 2500; i++) {
    deep.push(makeTask(`d${i}`, { parentId: i === 0 ? null : `d${i - 1}`, sortOrder: i }))
  }
  const deepGroups = projectTree(deep, 'list:work', lists, TODAY, 'default', new Map(), deep, 'none')
  assert.equal(flattenTree(deepGroups[0].roots).length, 2500)
  assert.equal(flattenTree(deepGroups[0].roots, ['d0']).length, 1)

  const ca = makeTask('ca', { parentId: 'cb' })
  const cb = makeTask('cb', { parentId: 'ca' })
  const orphanChild = makeTask('oc', { parentId: 'missing-id' })
  const cycGroups = projectTree([ca, cb, orphanChild], 'list:work', lists, TODAY, 'default', new Map(), [ca, cb, orphanChild], 'none')
  assert.deepEqual(flattenTree(cycGroups[0].roots).map(r => r.task.id).sort(), ['ca', 'cb', 'oc'])
})

test('pinned root ordering and legacy taskGroups shape', () => {
  const lists = setupLists()
  const p0Older = makeTask('p0Older', { starred: true, pinnedAtUtcMs: 1000, pinnedOrder: 0 })
  const p0Newer = makeTask('p0Newer', { starred: true, pinnedAtUtcMs: 2000, pinnedOrder: 0 })
  const p1 = makeTask('p1', { starred: true, pinnedAtUtcMs: 9000, pinnedOrder: 1, listId: 'home' })
  const p2 = makeTask('p2', { starred: true, pinnedAtUtcMs: 500, pinnedOrder: 2 })
  const tieA = makeTask('tieA', { starred: true, pinnedAtUtcMs: 1000, pinnedOrder: 0 })
  const completedStar = makeTask('completedStar', { starred: true, completed: true, status: 'completed' })
  const abandonedStar = makeTask('abandonedStar', { starred: true, status: 'abandoned' })
  const archivedStar = makeTask('archivedStar', { starred: true, listId: 'arch' })
  const deletedStar = makeTask('deletedStar', { starred: true, deleted: true })
  const doneRoot = makeTask('doneRoot', { completed: true, status: 'completed' })

  const all = [p0Older, p0Newer, tieA, p1, p2, completedStar, abandonedStar, archivedStar, deletedStar, doneRoot]
  const visible = all.filter(t => !t.deleted && t.listId !== 'arch' && t.status !== 'abandoned' || (t.listId !== 'arch' && !t.deleted && !t.starred))
  const groups = projectTree(visible, 'all', lists, TODAY, 'default', new Map(), all)
  const keys = groups.map(g => g.key)
  assert.equal(keys[0], 'starred')
  assert.deepEqual(groups[0].tasks.map(t => t.id), ['p0Newer', 'p0Older', 'tieA', 'p1', 'p2'])
  assert.equal(keys[keys.length - 1], 'completed')
  assert.ok(!groups[0].tasks.some(t => t.id === 'completedStar' || t.id === 'abandonedStar'))

  const legacy = taskGroups(visible, 'all', lists, TODAY, 'default', new Map(), all)
  assert.deepEqual(legacy.map(([key]) => key), keys)
  assert.deepEqual(Object.keys(legacy[0][1]).sort(), ['name', 'tasks'])
  assert.deepEqual(legacy[0][1].tasks.map(t => t.id), groups[0].tasks.map(t => t.id))
  assert.ok(comparePinned(p1, p2) < 0)
  assert.ok(isPinnedRoot(p1, lists) && !isPinnedRoot(completedStar, lists))
  assert.ok(manualLess(makeTask('x', { sortOrder: 1, createdAtUtcMs: 5 }), makeTask('y', { sortOrder: 2, createdAtUtcMs: 99 })) < 0)
})

test('groupBy semantics, group keys and unsupported scope fallback', () => {
  const lists = setupLists()
  const sB = { id: 'sb', listId: 'work', name: '第二阶段', revision: '1', sortOrder: 20 }
  const sA = { id: 'sa', listId: 'work', name: '第一阶段', revision: '1', sortOrder: 10 }
  const sections = new Map([[sA.id, sA], [sB.id, sB]])
  const un1 = makeTask('un1', { sortOrder: 0, priority: 1 })
  const un2 = makeTask('un2', { sortOrder: 1, priority: 2, sectionId: null })
  const inA = makeTask('inA', { sectionId: 'sa', sortOrder: 0, priority: 3 })
  const inB = makeTask('inB', { sectionId: 'sb', sortOrder: 0, priority: 0 })
  const tasks = [inB, un2, inA, un1]

  const def = projectTree(tasks, 'list:work', lists, TODAY, 'default', sections, tasks, 'default')
  assert.deepEqual(def.map(g => g.key), ['section:', 'section:sa', 'section:sb'])
  assert.equal(def[0].name, '')
  assert.deepEqual(def[0].tasks.map(t => t.id), ['un1', 'un2'])

  const explicitSection = projectTree(tasks, 'list:work', lists, TODAY, 'default', sections, tasks, 'section')
  assert.equal(explicitSection[0].key, 'section:')
  assert.equal(explicitSection[0].name, '未分区')

  assert.ok(!supportedGroups('list:work').includes('list'))
  assert.ok(supportedGroups('list:work').includes('section'))
  const fallback = projectTree(tasks, 'list:work', lists, TODAY, 'default', sections, tasks, 'list')
  assert.deepEqual(fallback.map(g => g.key), def.map(g => g.key))

  const byDate = projectTree([
    makeTask('dNone', { allDayDate: null, effectiveDate: null }),
    makeTask('d3', { allDayDate: '2026-12-29', effectiveDate: '2026-12-29' }),
    makeTask('dOver', { allDayDate: '2026-12-25', effectiveDate: '2026-12-25' }),
    makeTask('d1', { allDayDate: TODAY, effectiveDate: TODAY }),
  ], 'list:work', lists, TODAY, 'default', sections, undefined, 'date')
  assert.deepEqual(byDate.map(g => g.key), ['date:overdue', `date:${TODAY}`, 'date:2026-12-29', 'date:none'])
  assert.deepEqual(byDate.map(g => g.name), ['已过期', '今天', '12月29日', '无日期'])

  const byPriority = projectTree(tasks, 'list:work', lists, TODAY, 'default', sections, tasks, 'priority')
  assert.deepEqual(byPriority.map(g => g.key), ['priority:3', 'priority:2', 'priority:1', 'priority:0'])
  assert.deepEqual(byPriority.map(g => g.name), ['高优先级', '中优先级', '低优先级', '无优先级'])

  const byNone = projectTree(tasks, 'list:work', lists, TODAY, 'default', sections, tasks, 'none')
  assert.deepEqual(byNone.map(g => g.key), ['none'])

  assert.deepEqual(supportedGroups('trash'), ['default'])
  const trashFallback = projectTree(tasks, 'trash', lists, TODAY, 'default', sections, tasks, 'priority')
  assert.deepEqual(trashFallback.map(g => g.key), ['trash'])
})

test('cross-list aggregate scopes never nest a task under a parent from another list', () => {
  const lists = setupLists()
  const parentInWork = makeTask('pw', { listId: 'work', sortOrder: 0 })
  const childInHome = makeTask('ch', { listId: 'home', parentId: 'pw', sortOrder: 0 })
  const normalInHome = makeTask('nh', { listId: 'home', sortOrder: 1 })
  const groups = projectTree([parentInWork, childInHome, normalInHome], 'all', lists, TODAY, 'default', new Map(),
    [parentInWork, childInHome, normalInHome])
  const gWork = groupByKey(groups, 'list:work')
  const gHome = groupByKey(groups, 'list:home')
  assert.deepEqual(gWork.tasks.map(t => t.id), ['pw'])
  assert.deepEqual(gHome.tasks.map(t => t.id), ['ch', 'nh'])
  assert.equal(gHome.roots.find(n => n.task.id === 'ch').children.length, 0)
})

test('dropZone nests only below the midpoint and beyond the target title indent', () => {
  assert.equal(dropZone(100, 5, 80, 40), 'before')
  assert.equal(dropZone(79, 30, 80, 40), 'after')
  assert.equal(dropZone(80, 30, 80, 40), 'inside')
  assert.equal(dropZone(80, 30, 104, 40), 'after', 'a deeper target shifts the nesting boundary')
})

function ctxOf(allTasks, lists, extra = {}) {
  return {
    allTasks, lists, order: 'default', group: 'default', groupKey: 'none', ...extra,
  }
}

test('treeDropIntent matches backend contracts for pinned, siblings and manual inside', () => {
  const lists = setupLists()
  const p1 = makeTask('p1', { starred: true, pinnedOrder: 1, listId: 'work' })
  const p2 = makeTask('p2', { starred: true, pinnedOrder: 2, listId: 'home' })
  const p3 = makeTask('p3', { starred: true, pinnedOrder: 3, listId: 'work' })

  const pinPlan = treeDropIntent(p1, p2, 'after', ctxOf([p1, p2, p3], lists, { groupKey: 'starred' }))
  assert.deepEqual(pinPlan, { targetId: 'p2', placement: 'after', mode: 'pinned' })
  assert.equal(treeDropIntent(p1, p2, 'inside', ctxOf([p1, p2, p3], lists, { groupKey: 'starred' })), null)
  assert.deepEqual(treeDropIntent(p1, p3, 'inside', ctxOf([p1, p2, p3], lists, { groupKey: 'starred' })),
    { targetId: 'p3', placement: 'inside', mode: 'manual' })
  assert.equal(treeDropIntent(p1, p2, 'before', ctxOf([p1, p2, p3], lists, { groupKey: 'starred', order: 'date' })), null)

  const r1 = makeTask('r1', { sortOrder: 0 })
  const r2 = makeTask('r2', { sortOrder: 1 })
  const r3 = makeTask('r3', { sortOrder: 2 })
  assert.deepEqual(treeDropIntent(r1, r3, 'after', ctxOf([r1, r2, r3], lists)), { targetId: 'r3', placement: 'after', mode: 'siblings' })
  assert.equal(treeDropIntent(r1, r3, 'after', ctxOf([r1, r2, r3], lists, { order: 'date' })), null)
  assert.equal(treeDropIntent(r1, r3, 'before', ctxOf([r1, r2, r3], lists, { group: 'date', groupKey: 'date:overdue' })), null)
  assert.equal(treeDropIntent(r1, r3, 'before', ctxOf([r1, r2, r3], lists, { group: 'priority', groupKey: 'priority:0' })), null)
  assert.equal(treeDropIntent(r1, r3, 'before', ctxOf([r1, r2, r3], lists, { group: 'date', groupKey: 'date:overdue', sourceGroupKey: 'date:2026-12-28' })), null)

  const childA = makeTask('childA', { parentId: 'r1', sortOrder: 0 })
  const childB = makeTask('childB', { parentId: 'r1', sortOrder: 1 })
  const otherChild = makeTask('otherChild', { parentId: 'r2', sortOrder: 0 })
  const nestedAll = [r1, r2, r3, childA, childB, otherChild]
  assert.equal(treeDropIntent(childA, r2, 'after', ctxOf(nestedAll, lists)), null)
  assert.equal(treeDropIntent(r1, childB, 'after', ctxOf(nestedAll, lists)), null)
  assert.equal(treeDropIntent(childA, otherChild, 'before', ctxOf(nestedAll, lists)), null)

  assert.deepEqual(treeDropIntent(childA, childB, 'after', ctxOf(nestedAll, lists)), {
    targetId: 'childB', placement: 'after', mode: 'siblings',
  })
  assert.equal(treeDropIntent(r1, r3, 'after', ctxOf([r1, r2, r3], lists, { sourceGroupKey: 'list:work', groupKey: 'list:home' })), null)
  assert.deepEqual(treeDropIntent(r2, r1, 'inside', ctxOf([r1, r2, r3], lists, { sourceGroupKey: 'list:home', groupKey: 'list:work', order: 'priority' })), {
    targetId: 'r1', placement: 'inside', mode: 'manual',
  })
})

test('inside right-nesting remains available under fixed sort but enforces backend guards', () => {
  const lists = setupLists()
  const p = makeTask('p', { allDayDate: '2026-12-30' })
  const p2 = makeTask('p2', { sortOrder: 5, allDayDate: '2026-12-29' })
  const c = makeTask('c', { parentId: 'p', sortOrder: 0 })
  const gc = makeTask('gc', { parentId: 'c', sortOrder: 0 })
  const note = makeTask('note', { kind: 'note' })
  const note2 = makeTask('note2', { kind: 'note' })
  const done = makeTask('done', { completed: true, status: 'completed' })
  const abandoned = makeTask('abandoned', { status: 'abandoned' })
  const cross = makeTask('cross', { listId: 'home' })
  const archived = makeTask('archived', { listId: 'arch' })
  const all = [p, p2, c, gc, note, note2, done, abandoned, cross, archived]

  assert.deepEqual(treeDropIntent(p2, p, 'inside', ctxOf(all, lists, { order: 'date', group: 'date' })), {
    targetId: 'p', placement: 'inside', mode: 'manual',
  })

  assert.equal(treeDropIntent(note, p2, 'inside', ctxOf(all, lists)), null)
  assert.equal(treeDropIntent(p2, note2, 'inside', ctxOf(all, lists)), null)
  assert.equal(treeDropIntent(done, p, 'inside', ctxOf(all, lists)), null)
  assert.equal(treeDropIntent(p2, done, 'inside', ctxOf(all, lists)), null)
  assert.equal(treeDropIntent(abandoned, p, 'inside', ctxOf(all, lists)), null)
  assert.equal(treeDropIntent(cross, p, 'inside', ctxOf(all, lists)), null)
  assert.equal(treeDropIntent(archived, p, 'inside', ctxOf(all, lists)), null)
  assert.equal(treeDropIntent(p, gc, 'inside', ctxOf(all, lists)), null)
  assert.equal(treeDropIntent(p, c, 'inside', ctxOf(all, lists)), null)
  assert.equal(treeDropIntent(p, p, 'inside', ctxOf(all, lists)), null)
})

test('noop detection skips redundant before/after, inside and section calls', () => {
  const lists = setupLists()
  const sections = new Map([['s1', { id: 's1', listId: 'work', name: 'S1', revision: '1', sortOrder: 1 }]])
  const a = makeTask('a', { sortOrder: 0 })
  const b = makeTask('b', { sortOrder: 1 })
  const c = makeTask('c', { sortOrder: 2 })
  const all = [a, b, c]

  assert.equal(treeDropIntent(b, c, 'before', ctxOf(all, lists)), null)
  assert.equal(treeDropIntent(b, a, 'after', ctxOf(all, lists)), null)
  assert.notEqual(treeDropIntent(a, c, 'before', ctxOf(all, lists)), null)
  assert.equal(isNoopTreeDrop('a', { targetId: 'c', placement: 'before', mode: 'siblings' }, all, lists), false)
  assert.equal(isNoopTreeDrop('c', { targetId: 'b', placement: 'after', mode: 'siblings' }, all, lists), true)

  const parent = makeTask('parent', { sortOrder: 0 })
  const k1 = makeTask('k1', { parentId: 'parent', sortOrder: 0 })
  const k2 = makeTask('k2', { parentId: 'parent', sortOrder: 1 })
  assert.equal(treeDropIntent(k2, parent, 'inside', ctxOf([parent, k1, k2], lists)), null)
  assert.notEqual(treeDropIntent(k1, parent, 'inside', ctxOf([parent, k1, k2], lists)), null)

  const inS1 = makeTask('inS1', { sectionId: 's1', sortOrder: 0 })
  const inS1b = makeTask('inS1b', { sectionId: 's1', sortOrder: 1 })
  const secCtx = { lists, sections, allTasks: [inS1, inS1b] }
  assert.equal(sectionDropIntent(inS1b, 'work', 's1', secCtx), null)
  assert.deepEqual(sectionDropIntent(inS1, 'work', 's1', secCtx), {
    placement: 'section', mode: 'manual', listId: 'work', sectionId: 's1',
  })
  assert.deepEqual(sectionDropIntent(inS1, 'work', '', secCtx), {
    placement: 'section', mode: 'manual', listId: 'work', sectionId: '',
  })
  assert.equal(sectionDropIntent(inS1, 'home', 's1', secCtx), null)
  assert.equal(sectionDropIntent(inS1, 'work', 'missing-section', secCtx), null)
})

test('note tasks may drag to reorder/section but never use inside nesting; canDrag guards', () => {
  const lists = setupLists()
  const n1 = makeTask('n1', { kind: 'note', sortOrder: 0 })
  const n2 = makeTask('n2', { kind: 'note', sortOrder: 1 })
  const t1 = makeTask('t1', { sortOrder: 2 })
  assert.equal(canDragTreeTask(n1, lists, 'section:', 'list:work'), true)
  assert.deepEqual(treeDropIntent(n1, n2, 'after', ctxOf([n1, n2, t1], lists)), {
    targetId: 'n2', placement: 'after', mode: 'siblings',
  })
  assert.equal(treeDropIntent(n1, t1, 'inside', ctxOf([n1, n2, t1], lists)), null)
  assert.equal(treeDropIntent(t1, n1, 'inside', ctxOf([n1, n2, t1], lists)), null)

  const pinnedRoot = makeTask('pr', { starred: true })
  const pinnedChild = makeTask('pc', { starred: false, parentId: 'pr' })
  const done = makeTask('d', { completed: true })
  assert.equal(canDragTreeTask(pinnedRoot, lists, 'starred', 'all'), true)
  assert.equal(canDragTreeTask(pinnedChild, lists, 'starred', 'all'), false)
  assert.equal(canDragTreeTask(pinnedChild, lists, 'none', 'all'), true, 'same child draggable in normal group where not locked')
  assert.equal(canDragTreeTask(done, lists, 'completed', 'list:work'), false)
  assert.equal(canDragTreeTask(pinnedRoot, lists, 'starred', 'search'), false)

  assert.equal(sectionIdForGroupKey('list:work', 'section:s1'), 's1')
  assert.equal(sectionIdForGroupKey('list:work', 'section:'), '')
  assert.equal(sectionIdForGroupKey('list:work', 'date:overdue'), null)
  assert.equal(sectionIdForGroupKey('all', 'section:s1'), null)
})

test('aggregate starred group with whole branches only sorts active pinned roots within group', () => {
  const lists = setupLists()
  const p1 = makeTask('p1', { starred: true, pinnedOrder: 1, pinnedAtUtcMs: 1000, sortOrder: 0 })
  const p1c1 = makeTask('p1c1', { parentId: 'p1', starred: false, sortOrder: 0 })
  const p1c2 = makeTask('p1c2', { parentId: 'p1', starred: false, sortOrder: 1 })
  const p2 = makeTask('p2', { starred: true, pinnedOrder: 2, pinnedAtUtcMs: 900, sortOrder: 1, listId: 'home' })
  const all = [p1, p1c1, p1c2, p2]
  const groups = projectTree(all, 'all', lists, TODAY, 'default', new Map(), all)
  const pinGroup = groupByKey(groups, 'starred')
  assert.deepEqual(flattenTree(pinGroup.roots).map(r => [r.task.id, r.depth]), [
    ['p1', 0], ['p1c1', 1], ['p1c2', 1], ['p2', 0],
  ])
  // Branch children in the aggregate pinned group are not context/orphan, so lock comes from pinned-group rule itself.
  assert.deepEqual(lockedProjectionIds(groups), [])
  const ctx = ctxOf(all, lists, { groupKey: 'starred', sourceGroupKey: 'starred' })
  assert.equal(canDragTreeTask(p1c1, lists, 'starred', 'all'), false)
  assert.equal(treeDropIntent(p1c1, p1c2, 'after', ctx), null, 'non-pinned branch children cannot reorder inside pinned group')
  assert.equal(treeDropIntent(p1, p1c1, 'before', ctx), null, 'pinned root cannot anchor relative to branch child')
  assert.equal(treeDropIntent(p1c1, p1, 'inside', ctx), null, 'existing pinned branch children are not drag sources')
  const notPinned = makeTask('other')
  const fromList = ctxOf([...all, notPinned], lists, { groupKey: 'starred', sourceGroupKey: 'list:work' })
  assert.deepEqual(treeDropIntent(notPinned, p1, 'inside', fromList), { targetId: 'p1', placement: 'inside', mode: 'manual' })
  assert.equal(treeDropIntent(notPinned, p2, 'inside', fromList), null, 'cannot nest under a pin from another list')
  assert.equal(treeDropIntent(notPinned, p1, 'after', fromList), null, 'inserting beside a pin cannot pin the source')
  assert.deepEqual(treeDropIntent(p2, p1, 'before', ctx), { targetId: 'p1', placement: 'before', mode: 'pinned' }, 'cross-list pinned roots still sort via pinned mode')
  assert.equal(treeDropIntent(p2, p1, 'before', ctxOf(all, lists, { groupKey: 'starred', sourceGroupKey: 'list:home' })), null, 'pinned reorder must come from same pinned group')
})

test('withDropVersion pins the version captured at dragstart without mutating plan', () => {
  const plan = { targetId: 't2', placement: 'after', mode: 'siblings' }
  const sent = withDropVersion(plan, '42')
  assert.deepEqual(sent, { targetId: 't2', placement: 'after', mode: 'siblings', version: '42' })
  assert.equal('version' in plan, false, 'pure plan is not mutated')
  assert.equal(withDropVersion(plan, '7').version, '7', 'caller passes captured dragstart version, never a newer one')
})
