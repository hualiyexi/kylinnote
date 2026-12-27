import assert from 'node:assert/strict'
import { test } from 'node:test'
import {
  ADVANCED_FIELDS, BUILTIN_FILTERS, FIELD_OPERATORS, FILTER_OPERATORS,
  builtinSpec, emptyFilterSpec, filterTasks, matchesFilter, validateFilterSpec,
} from '../src/filters.ts'

const TODAY = '2024-03-15'
const lists = new Map([
  ['inbox', { id: 'inbox', name: '收集箱' }],
  ['work', { id: 'work', name: '工作安排' }],
  ['home', { id: 'home', name: '个人事务' }],
  ['notes', { id: 'notes', name: '会议笔记' }],
])

function makeTask(overrides = {}) {
  return {
    id: 't1', title: '示例任务', body: '', completed: false, revision: '1',
    listId: 'work', desktopOpen: false, starred: false, kind: 'task', ...overrides,
  }
}

function validate(value) {
  const result = validateFilterSpec(value)
  assert.equal(result.ok, true, result.ok ? '' : result.error)
  return result.spec
}

function normal(partial = {}) {
  return validate({ version: 1, mode: 'normal', ...partial })
}

const leaf = (id, field, operator, value) => ({ id, field, operator, value })
const group = (id, op, children) => ({ id, op, children })
const advanced = (children, op = 'and') => validate({
  version: 1, mode: 'advanced', root: { id: 'root', op, children },
})
const check = (spec, task) => matchesFilter(task, spec, lists, TODAY)

test('empty normal and advanced specs normalize and match every task', () => {
  const normalEmpty = emptyFilterSpec('normal')
  assert.deepEqual(normalEmpty, {
    version: 1, mode: 'normal', listIds: [], tags: [], date: 'any',
    startDate: '', endDate: '', priorities: [], kinds: [], status: 'any', keyword: '',
  })
  assert.deepEqual(validate(normalEmpty), normalEmpty)
  assert.deepEqual(validate({ version: 1, mode: 'normal' }), normalEmpty)

  const advancedEmpty = emptyFilterSpec('advanced')
  assert.deepEqual(advancedEmpty, {
    version: 1, mode: 'advanced', root: { id: 'root', op: 'and', children: [] },
  })
  assert.deepEqual(validate(advancedEmpty), advancedEmpty)

  // Restrictive base visibility (trash, archived lists) is left to the caller.
  for (const spec of [normalEmpty, advancedEmpty]) {
    assert.equal(check(spec, makeTask()), true)
    assert.equal(check(spec, makeTask({ kind: 'note' })), true)
    assert.equal(check(spec, makeTask({ completed: true, deleted: true })), true)
  }
})

test('normal mode combines dimensions with AND and arrays with OR', () => {
  const byList = normal({ listIds: ['work', 'home'] })
  assert.equal(check(byList, makeTask({ listId: 'work' })), true)
  assert.equal(check(byList, makeTask({ listId: 'home' })), true)
  assert.equal(check(byList, makeTask({ listId: 'inbox' })), false)

  const byTag = normal({ tags: ['Urgent', '工作'] })
  assert.equal(check(byTag, makeTask({ tags: ['urgent'] })), true)
  assert.equal(check(byTag, makeTask({ tags: ['其他', '工作'] })), true)
  assert.equal(check(byTag, makeTask({ tags: ['other'] })), false)
  assert.equal(check(byTag, makeTask({})), false)

  const byPriority = normal({ priorities: [1, 3] })
  assert.equal(check(byPriority, makeTask({ priority: 1 })), true)
  assert.equal(check(byPriority, makeTask({ priority: 3 })), true)
  assert.equal(check(byPriority, makeTask({ priority: 2 })), false)
  assert.equal(check(byPriority, makeTask({})), false)
  assert.equal(check(normal({ priorities: [0] }), makeTask({})), true)

  const bothKinds = normal({ kinds: ['task', 'note'] })
  assert.equal(check(bothKinds, makeTask({ kind: 'task' })), true)
  assert.equal(check(bothKinds, makeTask({ kind: 'note' })), true)
  assert.equal(check(normal({ kinds: ['note'] }), makeTask({ kind: 'note' })), true)
  assert.equal(check(normal({ kinds: ['note'] }), makeTask({ kind: 'task' })), false)
  assert.equal(check(normal({ kinds: ['task'] }), makeTask({})), true)

  const combined = normal({
    listIds: ['work', 'home'], tags: ['urgent'], priorities: [2, 3],
    kinds: ['task'], status: 'active', keyword: 'report',
  })
  assert.equal(check(combined, makeTask({
    listId: 'home', tags: ['URGENT'], priority: 3, title: 'Annual REPORT',
  })), true)
  assert.equal(check(combined, makeTask({
    listId: 'work', tags: ['urgent'], priority: 2, title: 'Annual REPORT', completed: true,
  })), false)
  assert.equal(check(combined, makeTask({
    listId: 'inbox', tags: ['urgent'], priority: 3, title: 'Annual REPORT',
  })), false)
})

test('keyword matches title, body, tags and checklist with multi-word AND and case folding', () => {
  const spec = normal({ keyword: '  Q3   BUDGET  ' })
  const source = makeTask({
    title: 'Q3 plan',
    body: 'Prepare BUDGET sheet',
    tags: ['finance'],
    checklist: [{ id: 'c1', text: 'Review BUDGET with Q3 team', done: false }],
  })
  assert.equal(check(spec, source), true)
  assert.equal(check(normal({ keyword: 'q3' }), makeTask({ title: 'Q3' })), true)
  assert.equal(check(normal({ keyword: 'budget' }), makeTask({ body: 'Budget' })), true)
  assert.equal(check(normal({ keyword: 'finance' }), makeTask({ tags: ['FINANCE'] })), true)
  assert.equal(check(normal({ keyword: 'review' }), makeTask({
    checklist: [{ id: 'c', text: 'Review now', done: true }],
  })), true)
  assert.equal(check(normal({ keyword: 'q3 review' }), makeTask({
    title: 'Q3 plan', checklist: [{ id: 'c', text: 'Review', done: false }],
  })), true)
  assert.equal(check(normal({ keyword: 'q3 missing' }), makeTask({ title: 'Q3 plan' })), false)
  // List names and ids are not part of the searchable text.
  assert.equal(check(normal({ keyword: 'work' }), makeTask({ title: 'Other', listId: 'work' })), false)
})

test('status distinguishes active, completed and abandoned and never matches notes as history', () => {
  const activeTask = makeTask({ id: 'active' })
  const completedTask = makeTask({ id: 'done', completed: true })
  const abandonedTask = makeTask({ id: 'abandoned', status: 'abandoned' })
  const completedNote = makeTask({ id: 'note', kind: 'note', completed: true, status: 'abandoned' })

  const any = normal({ status: 'any' })
  for (const task of [activeTask, completedTask, abandonedTask, completedNote]) assert.equal(check(any, task), true)

  const active = normal({ status: 'active' })
  assert.equal(check(active, activeTask), true)
  assert.equal(check(active, completedNote), true)
  assert.equal(check(active, completedTask), false)
  assert.equal(check(active, abandonedTask), false)

  const completed = normal({ status: 'completed' })
  assert.equal(check(completed, completedTask), true)
  assert.equal(check(completed, completedNote), false)
  assert.equal(check(completed, abandonedTask), false)

  const abandoned = normal({ status: 'abandoned' })
  assert.equal(check(abandoned, abandonedTask), true)
  assert.equal(check(abandoned, completedNote), false)
  assert.equal(check(abandoned, completedTask), false)
})

test('normal date presets and inclusive ranges follow views.ts taskDay and overdue semantics', () => {
  const day = (date, extra = {}) => makeTask({ allDayDate: date, ...extra })

  assert.equal(check(normal({ date: 'today' }), day('2024-03-15')), true)
  assert.equal(check(normal({ date: 'today' }), day('2024-03-14')), false)
  assert.equal(check(normal({ date: 'tomorrow' }), day('2024-03-16')), true)
  assert.equal(check(normal({ date: 'tomorrow' }), day('2024-03-15')), false)

  // week covers overdue through today + 6, matching views.ts.
  for (const date of ['2024-03-01', '2024-03-15', '2024-03-21']) {
    assert.equal(check(normal({ date: 'week' }), day(date)), true, date)
  }
  assert.equal(check(normal({ date: 'week' }), day('2024-03-22')), false)
  assert.equal(check(normal({ date: 'week' }), makeTask({})), false)

  assert.equal(check(normal({ date: 'overdue' }), day('2024-03-14')), true)
  assert.equal(check(normal({ date: 'overdue' }), day('2024-03-15')), false)
  assert.equal(check(normal({ date: 'overdue' }), day('2024-03-14', { completed: true })), false)
  assert.equal(check(normal({ date: 'overdue' }), day('2024-03-14', { status: 'abandoned' })), false)
  assert.equal(check(normal({ date: 'overdue' }), makeTask({})), false)

  assert.equal(check(normal({ date: 'none' }), makeTask({})), true)
  assert.equal(check(normal({ date: 'none' }), day('2024-03-15')), false)
  // Saved filters support mixed task/note lists: notes can be undated or scheduled.
  assert.equal(check(normal({ date: 'none' }), makeTask({ kind: 'note' })), true)
  assert.equal(check(normal({ date: 'today' }), day('2024-03-15', { kind: 'note' })), true)
  assert.equal(check(normal({ date: 'overdue' }), day('2024-03-14', { kind: 'note' })), false)

  const range = normal({ startDate: '2024-03-10', endDate: '2024-03-20' })
  assert.equal(check(range, day('2024-03-10')), true)
  assert.equal(check(range, day('2024-03-20')), true)
  assert.equal(check(range, day('2024-03-09')), false)
  assert.equal(check(range, day('2024-03-21')), false)
  assert.equal(check(range, makeTask({})), false)
  assert.equal(check(range, day('2024-03-15', { kind: 'note' })), true)
  assert.equal(check(normal({ startDate: '2024-03-10' }), day('2024-03-10')), true)
  assert.equal(check(normal({ endDate: '2024-03-20' }), day('2024-03-21')), false)
  // Preset and range combine with AND.
  assert.equal(check(normal({ date: 'today', startDate: '2024-03-16' }), day('2024-03-15')), false)

  // Timed due dates use Asia/Shanghai, not the host timezone.
  const timed = makeTask({ dueAtUtcMs: Date.parse('2024-03-14T16:30:00Z') })
  assert.equal(check(normal({ date: 'today' }), timed), true)
  assert.equal(check(normal({ date: 'overdue' }), timed), false)

  // The caller decides whether deleted or archived-list tasks are visible.
  assert.equal(check(normal({ listIds: ['work'] }), makeTask({ deleted: true, listId: 'work' })), true)
})

test('normal validation rejects malformed values and normalizes duplicates and whitespace', () => {
  const normalized = validate({
    version: 1, mode: 'normal',
    listIds: [' work ', 'work', 'home'],
    tags: ['Urgent', 'urgent', ' 工作 '],
    date: 'today', startDate: ' 2024-03-01 ', endDate: '2024-03-31',
    priorities: [3, 1, 3], kinds: ['note', 'task', 'note'], status: 'active',
    keyword: '  会议  纪要  ',
  })
  assert.deepEqual(normalized, {
    version: 1, mode: 'normal',
    listIds: ['work', 'home'], tags: ['Urgent', '工作'],
    date: 'today', startDate: '2024-03-01', endDate: '2024-03-31',
    priorities: [3, 1], kinds: ['note', 'task'], status: 'active', keyword: '会议  纪要',
  })
  const input = { version: 1, mode: 'normal', tags: [' A ', 'a'] }
  validate(input)
  assert.deepEqual(input.tags, [' A ', 'a'])

  for (const bad of [
    null, 1, 'x', [],
    { version: 2, mode: 'normal' },
    { version: 1, mode: 'other' },
    { version: 1, mode: 'normal', extra: true },
    { version: 1, mode: 'normal', listIds: 'work' },
    { version: 1, mode: 'normal', listIds: ['work', ''] },
    { version: 1, mode: 'normal', tags: ['x'.repeat(501)] },
    { version: 1, mode: 'normal', date: 'yesterday' },
    { version: 1, mode: 'normal', startDate: '2024-02-30' },
    { version: 1, mode: 'normal', endDate: '2024-13-01' },
    { version: 1, mode: 'normal', startDate: '2024-03-10', endDate: '2024-03-09' },
    { version: 1, mode: 'normal', priorities: [4] },
    { version: 1, mode: 'normal', priorities: [1.5] },
    { version: 1, mode: 'normal', priorities: ['2'] },
    { version: 1, mode: 'normal', kinds: ['event'] },
    { version: 1, mode: 'normal', status: 'deleted' },
    { version: 1, mode: 'normal', keyword: 'k'.repeat(501) },
    { version: 1, mode: 'normal', listIds: Array.from({ length: 101 }, (_, i) => `l${i}`) },
  ]) {
    const result = validateFilterSpec(bad)
    assert.equal(result.ok, false, JSON.stringify(bad))
    assert.equal(typeof result.error, 'string')
    assert.ok(result.error.length > 0)
  }
  assert.equal(validateFilterSpec({ version: 1, mode: 'normal', keyword: 'a'.repeat(500) }).ok, true)
  assert.equal(validateFilterSpec({
    version: 1, mode: 'normal', listIds: Array.from({ length: 100 }, (_, i) => `l${i}`),
  }).ok, true)
})

test('advanced field metadata covers the whitelisted fields and every required operator', () => {
  assert.deepEqual([...ADVANCED_FIELDS].sort(), ['date', 'kind', 'list', 'priority', 'status', 'tag', 'text'])
  assert.deepEqual(Object.keys(FIELD_OPERATORS).sort(), [...ADVANCED_FIELDS].sort())
  const all = new Set(Object.values(FIELD_OPERATORS).flat())
  for (const operator of ['equals', 'notEquals', 'contains', 'notContains', 'before', 'after', 'range', 'in', 'notIn']) {
    assert.ok(FILTER_OPERATORS.includes(operator), operator)
    assert.ok(all.has(operator), operator)
  }
  for (const [field, operators] of Object.entries(FIELD_OPERATORS)) {
    for (const operator of operators) assert.ok(FILTER_OPERATORS.includes(operator), `${field}:${operator}`)
  }
  assert.ok(!FIELD_OPERATORS.text.includes('equals'))
  assert.ok(!FIELD_OPERATORS.list.includes('contains'))
})

test('advanced validation normalizes ids and values and rejects unknown fields and operators', () => {
  const spec = validate({
    version: 1, mode: 'advanced',
    root: {
      op: 'or',
      children: [
        { field: 'tag', operator: 'in', value: [' Urgent ', 'urgent', 'Home'] },
        { id: ' r ', field: 'date', operator: 'range', value: { start: '2024-03-01', end: '2024-03-31' } },
      ],
    },
  })
  assert.equal(spec.mode, 'advanced')
  assert.equal(spec.root.id, 'group-1')
  assert.equal(spec.root.op, 'or')
  assert.deepEqual(spec.root.children[0], {
    id: 'condition-2', field: 'tag', operator: 'in', value: ['Urgent', 'Home'],
  })
  assert.deepEqual(spec.root.children[1], {
    id: 'r', field: 'date', operator: 'range', value: { start: '2024-03-01', end: '2024-03-31' },
  })

  const wrap = children => ({ version: 1, mode: 'advanced', root: { id: 'root', op: 'and', children } })
  const condition = (field, operator, value) => ({ id: 'c', field, operator, value })
  for (const [label, value] of [
    ['root leaf', { version: 1, mode: 'advanced', root: condition('text', 'contains', 'x') }],
    ['missing root', { version: 1, mode: 'advanced' }],
    ['unknown field', wrap([condition('folder', 'equals', 'x')])],
    ['unknown operator', wrap([condition('text', 'matches', 'x')])],
    ['eval operator', wrap([condition('text', 'eval', 'x')])],
    ['wrong operator for field', wrap([condition('date', 'in', ['2024-01-01'])])],
    ['text equals not allowed', wrap([condition('text', 'equals', 'x')])],
    ['missing value', wrap([{ id: 'c', field: 'text', operator: 'contains' }])],
    ['empty text', wrap([condition('text', 'contains', '   ')])],
    ['overlong text', wrap([condition('text', 'contains', 'x'.repeat(501))])],
    ['bad date day', wrap([condition('date', 'before', '2024-02-30')])],
    ['bad date format', wrap([condition('date', 'after', '03/15/2024')])],
    ['reversed range', wrap([condition('date', 'range', { start: '2024-03-20', end: '2024-03-10' })])],
    ['bad range keys', wrap([condition('date', 'range', { start: '2024-03-01', end: '2024-03-20', extra: 1 })])],
    ['bad priority', wrap([condition('priority', 'equals', 4)])],
    ['bad priority type', wrap([condition('priority', 'in', ['1'])])],
    ['empty array', wrap([condition('list', 'in', [])])],
    ['bad status', wrap([condition('status', 'equals', 'any')])],
    ['bad kind', wrap([condition('kind', 'in', ['task', 'event'])])],
    ['unknown leaf key', wrap([{ id: 'c', field: 'text', operator: 'contains', value: 'x', extra: true }])],
    ['unknown group key', {
      version: 1, mode: 'advanced',
      root: { id: 'root', op: 'and', children: [], extra: true },
    }],
    ['invalid group op', {
      version: 1, mode: 'advanced',
      root: { id: 'root', op: 'xor', children: [] },
    }],
    ['children not array', {
      version: 1, mode: 'advanced',
      root: { id: 'root', op: 'and', children: 'x' },
    }],
    ['too many array values', wrap([condition('list', 'in', Array.from({ length: 101 }, (_, i) => `l${i}`))])],
  ]) {
    const result = validateFilterSpec(value)
    assert.equal(result.ok, false, label)
    assert.equal(typeof result.error, 'string')
    assert.ok(result.error.length > 0)
  }
  assert.equal(validateFilterSpec(wrap([condition('list', 'in', Array.from({ length: 100 }, (_, i) => `l${i}`))])).ok, true)
  assert.equal(validateFilterSpec(wrap([condition('text', 'contains', 'x'.repeat(500))])).ok, true)
})

test('advanced validation enforces depth, node, array and cycle limits', () => {
  const wrap = children => ({ version: 1, mode: 'advanced', root: { id: 'root', op: 'and', children } })
  const condition = index => ({ id: `c${index}`, field: 'text', operator: 'contains', value: 'x' })
  const leaves = count => Array.from({ length: count }, (_, index) => condition(index))

  // root node count 1 + 99 leaves = 100 allowed; 100 leaves = 101 rejected.
  assert.equal(validateFilterSpec(wrap(leaves(99))).ok, true)
  const tooMany = validateFilterSpec(wrap(leaves(100)))
  assert.equal(tooMany.ok, false)
  assert.match(tooMany.error, /100/)

  // Root depth 1 through fifth nested group depth 5 is allowed; depth 6 is rejected.
  let nested = { id: 'g5', op: 'and', children: [condition(0)] }
  for (let depth = 4; depth >= 2; --depth) {
    nested = { id: `g${depth}`, op: 'and', children: [nested] }
  }
  assert.equal(validateFilterSpec({
    version: 1, mode: 'advanced', root: { id: 'root', op: 'and', children: [nested] },
  }).ok, true)

  const tooDeep = {
    id: 'root', op: 'and', children: [{
      id: 'g2', op: 'and', children: [{
        id: 'g3', op: 'and', children: [{
          id: 'g4', op: 'and', children: [{
            id: 'g5', op: 'and', children: [{ id: 'g6', op: 'and', children: [] }],
          }],
        }],
      }],
    }],
  }
  const deepResult = validateFilterSpec({ version: 1, mode: 'advanced', root: tooDeep })
  assert.equal(deepResult.ok, false)
  assert.match(deepResult.error, /5/)

  const children = Array.from({ length: 101 }, () => ({ id: 'c', field: 'text', operator: 'contains', value: 'x' }))
  const wide = validateFilterSpec(wrap(children))
  assert.equal(wide.ok, false)
  assert.match(wide.error, /100/)

  const cyclicRoot = { id: 'root', op: 'and', children: [] }
  cyclicRoot.children.push(cyclicRoot)
  const cyclic = validateFilterSpec({ version: 1, mode: 'advanced', root: cyclicRoot })
  assert.equal(cyclic.ok, false)
  assert.match(cyclic.error, /循环/)
})

test('advanced trees evaluate nested AND/OR recursively and treat empty groups as true', () => {
  assert.equal(check(advanced([]), makeTask({})), true)
  assert.equal(check(advanced([], 'or'), makeTask({})), true)

  const strict = advanced([
    group('g1', 'or', [
      leaf('c1', 'list', 'equals', 'work'),
      leaf('c2', 'list', 'equals', 'home'),
    ]),
    group('g2', 'and', [
      leaf('c3', 'tag', 'equals', 'urgent'),
      group('g3', 'or', [
        leaf('c4', 'priority', 'equals', 3),
        leaf('c5', 'status', 'equals', 'completed'),
      ]),
    ]),
  ])
  assert.equal(check(strict, makeTask({ listId: 'home', tags: ['URGENT'], priority: 3 })), true)
  assert.equal(check(strict, makeTask({ listId: 'home', tags: ['URGENT'], completed: true })), true)
  assert.equal(check(strict, makeTask({ listId: 'inbox', tags: ['urgent'], priority: 3 })), false)
  assert.equal(check(strict, makeTask({ listId: 'work', tags: ['other'], priority: 3 })), false)
  assert.equal(check(strict, makeTask({ listId: 'work', tags: ['urgent'], priority: 1 })), false)

  const withEmpty = advanced([
    group('g1', 'and', [
      leaf('c1', 'list', 'equals', 'work'),
      group('emptyOr', 'or', []),
    ]),
  ])
  assert.equal(check(withEmpty, makeTask({ listId: 'work' })), true)
  assert.equal(check(withEmpty, makeTask({ listId: 'home' })), false)

  const emptyInsideOr = advanced([
    group('g1', 'or', [
      leaf('c1', 'list', 'equals', 'home'),
      group('empty', 'and', []),
    ]),
  ])
  assert.equal(check(emptyInsideOr, makeTask({ listId: 'work' })), true)
})

test('advanced list, tag, priority, kind and status operators', () => {
  const source = makeTask({
    listId: 'home', tags: ['Work-Urgent', 'Home'], priority: 2, kind: 'note',
  })
  const run = (field, operator, value) => check(advanced([leaf('c', field, operator, value)]), source)

  assert.equal(run('list', 'equals', 'home'), true)
  assert.equal(run('list', 'equals', 'work'), false)
  assert.equal(run('list', 'notEquals', 'work'), true)
  assert.equal(run('list', 'notEquals', 'home'), false)
  assert.equal(run('list', 'in', ['work', 'home']), true)
  assert.equal(run('list', 'in', ['work']), false)
  assert.equal(run('list', 'notIn', ['work']), true)
  assert.equal(run('list', 'notIn', ['home']), false)

  assert.equal(run('tag', 'equals', 'WORK-URGENT'), true)
  assert.equal(run('tag', 'equals', 'urgent'), false)
  assert.equal(run('tag', 'notEquals', 'urgent'), true)
  assert.equal(run('tag', 'contains', 'urgent'), true)
  assert.equal(run('tag', 'contains', 'home'), true)
  assert.equal(run('tag', 'notContains', 'urgent'), false)
  assert.equal(run('tag', 'notContains', 'missing'), true)
  assert.equal(run('tag', 'in', ['home', 'other']), true)
  assert.equal(run('tag', 'in', ['urgent']), false)
  assert.equal(run('tag', 'in', ['urg']), false)
  assert.equal(run('tag', 'notIn', ['urg']), true)
  assert.equal(check(advanced([leaf('c', 'tag', 'equals', 'x')]), makeTask({})), false)
  assert.equal(check(advanced([leaf('c', 'tag', 'notEquals', 'x')]), makeTask({})), true)

  assert.equal(run('priority', 'equals', 2), true)
  assert.equal(run('priority', 'notEquals', 0), true)
  assert.equal(run('priority', 'in', [0, 2]), true)
  assert.equal(run('priority', 'notIn', [0, 1]), true)
  assert.equal(check(advanced([leaf('c', 'priority', 'equals', 0)]), makeTask({})), true)

  assert.equal(run('kind', 'equals', 'note'), true)
  assert.equal(run('kind', 'notEquals', 'task'), true)
  assert.equal(run('kind', 'in', ['note', 'task']), true)
  assert.equal(run('kind', 'notIn', ['task']), true)
  assert.equal(check(advanced([leaf('c', 'kind', 'equals', 'task')]), makeTask({})), true)

  assert.equal(run('status', 'equals', 'active'), true)
  assert.equal(check(advanced([leaf('c', 'status', 'equals', 'active')]), makeTask({ completed: true })), false)
  assert.equal(check(advanced([leaf('c', 'status', 'equals', 'completed')]), makeTask({ completed: true })), true)
  assert.equal(check(advanced([leaf('c', 'status', 'notEquals', 'abandoned')]), makeTask({})), true)
  assert.equal(check(advanced([leaf('c', 'status', 'in', ['completed', 'abandoned'])]),
    makeTask({ status: 'abandoned' })), true)
  assert.equal(check(advanced([leaf('c', 'status', 'notIn', ['active'])]),
    makeTask({ completed: true })), true)
})

test('advanced text and date operators handle case folding and no-date values', () => {
  const source = makeTask({
    title: '季度 Report',
    body: 'Budget details',
    tags: ['Finance'],
    checklist: [{ id: 'c', text: 'Review steps', done: false }],
  })
  const textSpec = (operator, value) => advanced([leaf('c', 'text', operator, value)])
  assert.equal(check(textSpec('contains', '季度'), source), true)
  assert.equal(check(textSpec('contains', 'BUDGET'), source), true)
  assert.equal(check(textSpec('contains', 'finance'), source), true)
  assert.equal(check(textSpec('contains', 'review steps'), source), true)
  assert.equal(check(textSpec('notContains', 'missing'), source), true)
  assert.equal(check(textSpec('notContains', 'budget'), source), false)

  const dateSpec = (operator, value) => advanced([leaf('c', 'date', operator, value)])
  const dated = makeTask({ allDayDate: '2024-03-15' })
  assert.equal(check(dateSpec('equals', '2024-03-15'), dated), true)
  assert.equal(check(dateSpec('equals', '2024-03-16'), dated), false)
  assert.equal(check(dateSpec('notEquals', '2024-03-15'), dated), false)
  assert.equal(check(dateSpec('notEquals', '2024-03-16'), dated), true)
  assert.equal(check(dateSpec('before', '2024-03-16'), dated), true)
  assert.equal(check(dateSpec('before', '2024-03-15'), dated), false)
  assert.equal(check(dateSpec('after', '2024-03-14'), dated), true)
  assert.equal(check(dateSpec('after', '2024-03-15'), dated), false)
  const range = { start: '2024-03-15', end: '2024-03-20' }
  assert.equal(check(dateSpec('range', range), dated), true)
  assert.equal(check(dateSpec('range', { start: '2024-03-01', end: '2024-03-15' }), dated), true)
  assert.equal(check(dateSpec('range', { start: '2024-03-16', end: '2024-03-20' }), dated), false)

  // An absent date matches only notEquals (the negation of equals).
  const undated = makeTask({})
  assert.equal(check(dateSpec('equals', '2024-03-15'), undated), false)
  assert.equal(check(dateSpec('before', '2024-03-15'), undated), false)
  assert.equal(check(dateSpec('after', '2024-03-15'), undated), false)
  assert.equal(check(dateSpec('range', range), undated), false)
  assert.equal(check(dateSpec('notEquals', '2024-03-15'), undated), true)

  assert.equal(check(
    dateSpec('equals', '2024-03-16'),
    makeTask({ effectiveDate: '2024-03-16', allDayDate: '2024-03-15' }),
  ), true)
  assert.equal(check(
    dateSpec('equals', '2024-03-15'),
    makeTask({ dueAtUtcMs: Date.parse('2024-03-14T16:30:00Z') }),
  ), true)
})

test('filterTasks filters in order without mutating input', () => {
  const spec = normal({ tags: ['urgent'] })
  const tasks = [
    makeTask({ id: 'a', tags: ['urgent'] }),
    makeTask({ id: 'b' }),
    makeTask({ id: 'c', tags: ['URGENT'], completed: true }),
  ]
  assert.deepEqual(filterTasks(tasks, spec, lists, TODAY).map(task => task.id), ['a', 'c'])
  assert.deepEqual(tasks.map(task => task.id), ['a', 'b', 'c'])
})

test('builtin notes and overdue filters expose metadata and match reference semantics', () => {
  assert.deepEqual(BUILTIN_FILTERS.map(item => item.id), ['notes', 'overdue'])
  assert.deepEqual(BUILTIN_FILTERS.map(item => item.name), ['笔记', '已过期'])
  assert.ok(BUILTIN_FILTERS.every(item => item.description.length > 0))

  const notes = builtinSpec('notes')
  const overdue = builtinSpec('overdue')
  assert.equal(validateFilterSpec(notes).ok, true)
  assert.equal(validateFilterSpec(overdue).ok, true)

  assert.equal(check(notes, makeTask({ kind: 'note' })), true)
  assert.equal(check(notes, makeTask({ kind: 'note', completed: true })), true)
  assert.equal(check(notes, makeTask({ kind: 'note', deleted: true })), true)
  assert.equal(check(notes, makeTask({})), false)

  assert.equal(check(overdue, makeTask({ allDayDate: '2024-03-14' })), true)
  assert.equal(check(overdue, makeTask({ allDayDate: '2024-03-14', completed: true })), false)
  assert.equal(check(overdue, makeTask({ allDayDate: '2024-03-14', status: 'abandoned' })), false)
  assert.equal(check(overdue, makeTask({ allDayDate: '2024-03-15' })), false)
  assert.equal(check(overdue, makeTask({})), false)
  assert.equal(check(overdue, makeTask({ kind: 'note', allDayDate: '2024-03-14' })), false)

  assert.notEqual(builtinSpec('notes'), builtinSpec('notes'))
  assert.notEqual(emptyFilterSpec('normal'), emptyFilterSpec('normal'))
  assert.notEqual(emptyFilterSpec('advanced'), emptyFilterSpec('advanced'))
  assert.notEqual(emptyFilterSpec('advanced').root, emptyFilterSpec('advanced').root)
})
