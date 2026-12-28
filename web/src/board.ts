import type { DropIntent, Section, Task, TaskList, ViewGroup } from './api.ts'
import { isNoopTreeDrop, shortDate, shiftDay, taskDay, type Order } from './views.ts'

// Pure kanban column and drag/drop intent helpers for BoardView.
// Nothing here touches Vue, the DOM or network: columns, cards, manual order
// and dropTaskIntent payloads are computed from plain inputs so node:test can
// verify that every offered drop performs a real backend operation and that
// non-movable columns / fixed sorts never expose fake insertion targets.

export const UNGROUPED_COLUMN_NAME = '未分组'
export const UNGROUPED_GROUP_KEY = 'section:'

export type BoardColumnKind =
  | 'ungrouped'
  | 'section'
  | 'list'
  | 'date'
  | 'priority'
  | 'starred'
  | 'done'
  | 'plain'

/**
 * Declarative drop capability of a column:
 * - section: real section / unsectioned container of one list. Supports root
 *   before/after (manual, cross-section within same list), child before/after
 *   (siblings, same real parent) and container placement=section drop.
 * - list: aggregate column for one listId. Cross-list dragging is DISABLED
 *   (cross-list moves stay on the real context-menu command only, never via
 *   drop paths that would bypass captured dropVersion). Only same-domain
 *   siblings before/after inside the same list/section/parent is offered.
 * - siblings: flat/none grouping. Only real same-domain siblings before/after.
 * - pinned: starred group. Only mode=pinned before/after on pinned root closure.
 * - none: non-movable column (date / priority / completed / unresolved target).
 *   Never accepts drops and never shows insertion indicators.
 */
export type BoardDropMode = 'section' | 'list' | 'siblings' | 'pinned' | 'none'

export interface BoardGroupInfo {
  name: string
  tasks: Task[]
  roots?: Task[]
  count?: number
}

export type BoardGroupInput = readonly [string, BoardGroupInfo] | {
  key: string
  name?: string
  tasks?: Task[]
  roots?: Task[]
  count?: number
}

export interface BoardColumn {
  key: string
  name: string
  kind: BoardColumnKind
  /** Projected root cards displayed at top level of the column. */
  tasks: Task[]
  listId: string
  /** Section id for section columns ('' for ungrouped). */
  sectionId: string
  section?: Section
  list?: TaskList
  priority?: number
  day?: string
  canQuickAdd: boolean
  dropMode: BoardDropMode
}

export interface BoardResolveContext {
  scope: string
  groupBy?: ViewGroup | string
  heading?: string
  today: string
  order?: Order | string
  lists: Map<string, TaskList>
  sections: Map<string, Section>
  inboxId?: string
}

export interface BuildBoardColumnsInput extends BoardResolveContext {
  /** groups prop passed by TaskPane (tuple array or projectTree objects). */
  groups?: readonly BoardGroupInput[] | null
  /** store.visible used only when groups prop is not supplied. */
  fallbackTasks?: readonly Task[]
}

export interface BoardDropContext {
  /** Must be captured at dragstart, never re-read at drop time. */
  version: string
  order: Order | string
  scope?: string
  busy?: boolean
  lists: Map<string, TaskList>
  sections: Map<string, Section>
  /** Snapshot tasks enabling exact no-op suppression; omit to skip the check. */
  allTasks?: readonly Task[]
  /** Context-only / orphan task ids from views.lockedProjectionIds: never draggable or drop targets. */
  lockedIds?: ReadonlySet<string>
}

export type BoardDropAction = { type: 'intent'; intent: DropIntent }

export interface BoardTreeNode {
  task: Task
  depth: number
  hasChildren: boolean
  childCount: number
  collapsed: boolean
}

interface NormalizedGroup {
  key: string
  name: string
  roots: Task[]
  kind: BoardColumnKind
  listIdHint: string
}

const DATE_KEY = /^\d{4}-\d{2}-\d{2}$/
const VERSION_PATTERN = /^[1-9][0-9]*$/
const NO_QUICK_ADD_SCOPES = ['search', 'completed', 'abandoned', 'trash', 'desktop', 'starred']
const PRIORITY_NAMES = ['无优先级', '低优先级', '中优先级', '高优先级']

export function isValidDropVersion(version: unknown): version is string {
  return typeof version === 'string' && VERSION_PATTERN.test(version)
}

export function compareSections(a: Section, b: Section): number {
  return (a.sortOrder || 0) - (b.sortOrder || 0) ||
    a.name.localeCompare(b.name, 'zh-CN') || a.id.localeCompare(b.id)
}

/** Mirrors taskGroups manual / fixed ordering comparators within one group. */
export function compareBoardTasks(order: Order | string = 'default'): (a: Task, b: Task) => number {
  if (order === 'priority') {
    return (a, b) => (b.priority || 0) - (a.priority || 0)
  }
  if (order === 'created') {
    return (a, b) => (b.createdAtUtcMs || 0) - (a.createdAtUtcMs || 0)
  }
  if (order === 'title') {
    return (a, b) => a.title.localeCompare(b.title, 'zh-CN')
  }
  if (order === 'date') {
    return (a, b) => {
      const first = taskDay(a)
      const second = taskDay(b)
      if (!first || !second) return Number(!first) - Number(!second)
      return first.localeCompare(second) ||
        ((a.dueAtUtcMs ?? a.startAtUtcMs ?? 0) - (b.dueAtUtcMs ?? b.startAtUtcMs ?? 0))
    }
  }
  return (a, b) => (a.sortOrder || 0) - (b.sortOrder || 0) ||
    (b.createdAtUtcMs || 0) - (a.createdAtUtcMs || 0) || a.id.localeCompare(b.id)
}

export function sortBoardTasks(tasks: readonly Task[], order: Order | string = 'default'): Task[] {
  return tasks.slice().sort(compareBoardTasks(order))
}

export function sectionTaskListId(task: Task, sections: Map<string, Section>): string {
  const sectionId = task.sectionId || ''
  if (!sectionId) return ''
  const section = sections.get(sectionId)
  return section && section.listId === task.listId ? sectionId : ''
}

/** Matches TaskStore sameDomain: same parent, same list, roots share sectionId. */
export function sameSiblingDomain(a: Task, b: Task): boolean {
  const parentA = a.parentId || ''
  const parentB = b.parentId || ''
  if (parentA !== parentB || a.listId !== b.listId) return false
  return parentA !== '' || (a.sectionId || '') === (b.sectionId || '')
}

/** Matches TaskStore::moveEntityForTreeDrop mode='pinned' closure. */
export function isPinnedSortable(task: Task, lists: Map<string, TaskList>): boolean {
  return !!task.starred && !task.parentId && !task.deleted && !task.completed &&
    task.status !== 'abandoned' && !lists.get(task.listId)?.archived
}

/** Matches backend source eligibility: active (not completed/abandoned), not deleted, non-archived list. */
export function isBoardTaskMovable(task: Task, lists: Map<string, TaskList>): boolean {
  if (task.deleted || task.status === 'abandoned' || task.completed) return false
  const list = lists.get(task.listId)
  return !!list && !list.archived
}

export function classifyGroupKey(
  key: string,
  groupBy: string | undefined,
  scope: string,
): BoardColumnKind {
  if (key === 'starred') return 'starred'
  if (key === 'completed') return 'done'
  if (key.startsWith('section:')) {
    return key.slice('section:'.length) ? 'section' : 'ungrouped'
  }
  if (key.startsWith('list:')) {
    if (groupBy === 'section' && key === scope) return 'ungrouped'
    return 'list'
  }
  if (key.startsWith('date:') || DATE_KEY.test(key) || (key === '0' && groupBy === 'date')) return 'date'
  if (key.startsWith('priority:')) return 'priority'
  return 'plain'
}

function groupLabelForDate(key: string, today: string): string {
  const raw = key.startsWith('date:') ? key.slice(5) : key
  if (raw === 'overdue' || raw === '0') return '已过期'
  if (raw === 'none' || !raw) return '无日期'
  if (DATE_KEY.test(raw)) {
    if (raw === today) return '今天'
    if (raw === shiftDay(today, 1)) return '明天'
    return shortDate(raw)
  }
  return '日期'
}

function priorityLabel(priority: number): string {
  return PRIORITY_NAMES[priority] || PRIORITY_NAMES[0]
}

function scopeAllowsQuickAdd(scope: string): boolean {
  return NO_QUICK_ADD_SCOPES.indexOf(scope) === -1
}

function effectiveListIdForScope(scope: string): string {
  return scope.startsWith('list:') ? scope.slice(5) : ''
}

function columnFlags(
  kind: BoardColumnKind,
  listId: string,
  section: Section | undefined,
  scope: string,
  lists: Map<string, TaskList>,
  sections: Map<string, Section>,
): { canQuickAdd: boolean; dropMode: BoardDropMode } {
  if (kind === 'starred') return { canQuickAdd: false, dropMode: 'pinned' }
  if (kind === 'plain') return { canQuickAdd: false, dropMode: 'siblings' }
  if (kind === 'date' || kind === 'priority' || kind === 'done') {
    return { canQuickAdd: false, dropMode: 'none' }
  }
  const list = listId ? lists.get(listId) : undefined
  if (!list || list.archived) return { canQuickAdd: false, dropMode: 'none' }
  const quickScope = scopeAllowsQuickAdd(scope)
  if (kind === 'ungrouped') return { canQuickAdd: quickScope, dropMode: 'section' }
  if (kind === 'section') {
    const validSection = !!section && section.listId === listId && sections.has(section.id)
    return { canQuickAdd: quickScope && validSection, dropMode: validSection ? 'section' : 'none' }
  }
  // list column
  return { canQuickAdd: quickScope, dropMode: 'list' }
}

function makeColumn(
  key: string,
  name: string,
  kind: BoardColumnKind,
  tasks: Task[],
  listId: string,
  sectionId: string,
  ctx: BoardResolveContext,
  extras: { section?: Section; list?: TaskList; priority?: number; day?: string } = {},
): BoardColumn {
  const section = extras.section || (sectionId ? ctx.sections.get(sectionId) : undefined)
  const list = extras.list || (listId ? ctx.lists.get(listId) : undefined)
  const { canQuickAdd, dropMode } = columnFlags(kind, listId, section, ctx.scope, ctx.lists, ctx.sections)
  return {
    key,
    name,
    kind,
    tasks,
    listId,
    sectionId,
    section: kind === 'section' ? section : undefined,
    list,
    priority: extras.priority,
    day: extras.day,
    canQuickAdd,
    dropMode,
  }
}

function firstTaskListId(tasks: readonly Task[]): string {
  return tasks.length ? tasks[0].listId : ''
}

function columnFromGroup(group: NormalizedGroup, ctx: BoardResolveContext, tasks: Task[]): BoardColumn {
  const kind = group.kind
  const scopeListId = effectiveListIdForScope(ctx.scope)
  if (kind === 'ungrouped') {
    const listId = scopeListId || group.listIdHint || firstTaskListId(tasks)
    return makeColumn(UNGROUPED_GROUP_KEY, UNGROUPED_COLUMN_NAME, 'ungrouped', tasks, listId, '', ctx)
  }
  if (kind === 'section') {
    const sectionId = group.key.slice('section:'.length)
    const section = ctx.sections.get(sectionId)
    const listId = section?.listId || group.listIdHint || firstTaskListId(tasks) || scopeListId
    return makeColumn(group.key, group.name || section?.name || '分区', 'section', tasks, listId, sectionId, ctx, { section })
  }
  if (kind === 'list') {
    const listId = group.key.slice('list:'.length)
    const list = ctx.lists.get(listId)
    return makeColumn(group.key, group.name || list?.name || '清单', 'list', tasks, listId, '', ctx, { list })
  }
  if (kind === 'date') {
    const raw = group.key.startsWith('date:') ? group.key.slice(5) : group.key
    const day = DATE_KEY.test(raw) ? raw : ''
    return makeColumn(group.key, group.name || groupLabelForDate(group.key, ctx.today), 'date', tasks, '', '', ctx, { day })
  }
  if (kind === 'priority') {
    const parsed = Number(group.key.slice('priority:'.length))
    const priority = Number.isInteger(parsed) && parsed >= 0 && parsed <= 3
      ? parsed : (tasks[0]?.priority || 0)
    return makeColumn(group.key, group.name || priorityLabel(priority), 'priority', tasks, '', '', ctx, { priority })
  }
  if (kind === 'starred') {
    return makeColumn('starred', group.name || '已置顶', 'starred', tasks, '', '', ctx)
  }
  if (kind === 'done') {
    return makeColumn('completed', group.name || '已完成', 'done', tasks, '', '', ctx)
  }
  const base = makeColumn(group.key || ctx.scope || 'none', group.name || '', 'plain', tasks, scopeListId || group.listIdHint, '', ctx)
  // A flat 'none' column in a single list may still accept quick add into that list.
  if (scopeListId && scopeAllowsQuickAdd(ctx.scope)) {
    const list = ctx.lists.get(scopeListId)
    base.canQuickAdd = !!list && !list.archived
  }
  return base
}

function dedupeTasks(tasks: readonly Task[]): Task[] {
  const seen = new Set<string>()
  const out: Task[] = []
  for (const task of tasks) {
    if (!task || typeof task.id !== 'string' || seen.has(task.id)) continue
    seen.add(task.id)
    out.push(task)
  }
  return out
}

export function normalizeBoardGroups(
  groups: readonly BoardGroupInput[] | null | undefined,
  ctx: Pick<BoardResolveContext, 'scope' | 'groupBy'>,
): NormalizedGroup[] {
  const result: NormalizedGroup[] = []
  const byKey = new Map<string, NormalizedGroup>()
  if (!Array.isArray(groups)) return result
  for (const entry of groups) {
    let key = ''
    let info: BoardGroupInfo | { key?: string; name?: string; tasks?: Task[]; roots?: Task[]; count?: number } = { name: '', tasks: [] }
    if (Array.isArray(entry)) {
      key = String(entry[0])
      info = entry[1] || { name: '', tasks: [] }
    } else if (entry && typeof entry === 'object') {
      const obj = entry as { key?: string; name?: string; tasks?: Task[]; roots?: Task[]; count?: number }
      key = String(obj.key ?? '')
      info = obj
    }
    const maybeRoots = (info as { roots?: Task[] }).roots
    const rawRoots = Array.isArray(maybeRoots) ? maybeRoots : Array.isArray(info.tasks) ? info.tasks : []
    const roots = dedupeTasks(rawRoots)
    const name = typeof info.name === 'string' ? info.name : ''
    const kind = classifyGroupKey(key, ctx.groupBy, ctx.scope)
    const existing = byKey.get(key)
    if (existing) {
      existing.roots = dedupeTasks([...existing.roots, ...roots])
      if (!existing.name && name) existing.name = name
      continue
    }
    const listIdHint = key.startsWith('list:') ? key.slice(5) : ''
    const normalized: NormalizedGroup = { key: key || 'none', name, roots, kind, listIdHint }
    byKey.set(normalized.key, normalized)
    result.push(normalized)
  }
  return result
}

function resolveBoardMode(groups: readonly NormalizedGroup[], ctx: BoardResolveContext): string {
  const groupBy = ctx.groupBy || 'default'
  if (groupBy !== 'default') return groupBy
  if (groups.some(group => group.kind === 'ungrouped' || group.kind === 'section')) return 'section'
  if (groups.some(group => group.kind === 'list')) return 'list'
  if (groups.some(group => group.kind === 'date')) return 'date'
  if (groups.some(group => group.kind === 'priority')) return 'priority'
  const scopeListId = effectiveListIdForScope(ctx.scope)
  if (scopeListId && scopeAllowsQuickAdd(ctx.scope)) return 'section'
  return 'none'
}

function fallbackGroupsFromTasks(tasks: readonly Task[], ctx: BoardResolveContext, mode: string): NormalizedGroup[] {
  const allIds = new Set(tasks.map(task => task.id))
  const roots = tasks.filter(task => !task.parentId || !allIds.has(task.parentId))
  const buckets = new Map<string, NormalizedGroup>()
  const push = (key: string, name: string, task: Task) => {
    let group = buckets.get(key)
    if (!group) {
      group = {
        key, name, roots: [],
        kind: classifyGroupKey(key, mode, ctx.scope),
        listIdHint: key.startsWith('list:') ? key.slice(5) : '',
      }
      buckets.set(key, group)
    }
    group.roots.push(task)
  }
  for (const task of roots) {
    if (mode === 'section') {
      const sid = sectionTaskListId(task, ctx.sections)
      const section = sid ? ctx.sections.get(sid) : undefined
      push(sid ? `section:${sid}` : UNGROUPED_GROUP_KEY, section?.name || UNGROUPED_COLUMN_NAME, task)
    } else if (mode === 'list') {
      const list = ctx.lists.get(task.listId)
      push(`list:${task.listId}`, list?.name || '清单', task)
    } else if (mode === 'date') {
      const day = taskDay(task)
      push(day ? `date:${day}` : 'date:none', day ? groupLabelForDate(`date:${day}`, ctx.today) : '无日期', task)
    } else if (mode === 'priority') {
      const priority = task.priority || 0
      push(`priority:${priority}`, priorityLabel(priority), task)
    } else {
      push(ctx.scope || 'none', '', task)
    }
  }
  if (mode === 'section') {
    const ungrouped = buckets.get(UNGROUPED_GROUP_KEY)
    const rest = Array.from(buckets.values()).filter(group => group.key !== UNGROUPED_GROUP_KEY)
    rest.sort((a, b) => {
      const sa = ctx.sections.get(a.key.slice(8))?.sortOrder || 0
      const sb = ctx.sections.get(b.key.slice(8))?.sortOrder || 0
      return sa - sb || a.key.localeCompare(b.key)
    })
    return [...(ungrouped ? [ungrouped] : []), ...rest]
  }
  if (mode === 'priority') {
    return Array.from(buckets.values()).sort((a, b) => Number(b.key.slice(9)) - Number(a.key.slice(9)))
  }
  if (mode === 'date') {
    return Array.from(buckets.values()).sort((a, b) => a.key.localeCompare(b.key))
  }
  return Array.from(buckets.values())
}

/**
 * Build unique board columns from TaskPane's projected groups (or local
 * fallbackTasks when groups prop is omitted).
 *
 * Section boards always enumerate 未分组 + every real section of the list so
 * empty real sections render as real empty columns and ungrouped always exists.
 */
export function buildBoardColumns(input: BuildBoardColumnsInput): BoardColumn[] {
  const order = input.order || 'default'
  const scopeListId = effectiveListIdForScope(input.scope)
  const supplied = input.groups !== undefined && input.groups !== null
  const initial = normalizeBoardGroups(supplied ? input.groups : null, input)
  const prelimMode = resolveBoardMode(initial, input)
  const normalized = supplied
    ? initial
    : fallbackGroupsFromTasks(input.fallbackTasks || [], input, prelimMode)
  const mode = resolveBoardMode(normalized, input)

  if (mode === 'section') {
    const listId = scopeListId || sectionModeListId(normalized, input)
    if (listId && (input.lists.has(listId) || scopeListId)) {
      return buildSectionColumns(normalized, listId, input, order)
    }
  }

  const columns: BoardColumn[] = []
  const seen = new Set<string>()
  const placedIds = new Set<string>()
  if (mode === 'list') {
    // Bucket by canonical task.listId so a task never leaks into or duplicates another list's column.
    const listGroups = normalized.filter(group => group.kind === 'list')
    const listIds: string[] = []
    for (const group of listGroups) {
      const id = group.key.slice('list:'.length)
      if (id && listIds.indexOf(id) === -1) listIds.push(id)
    }
    for (const listId of listIds) {
      const template = listGroups.find(group => group.key.slice('list:'.length) === listId)!
      const tasks: Task[] = []
      for (const group of normalized) {
        if (group.kind !== 'list') continue
        for (const task of group.roots) {
          if (task.listId === listId && placedIds.has(task.id)) continue
          if (task.listId === listId) tasks.push(task)
        }
      }
      const unique = dedupeTasks(tasks)
      for (const task of unique) placedIds.add(task.id)
      const column = columnFromGroup(template, input, sortBoardTasks(unique, order))
      let key = column.key
      while (seen.has(key)) key = `${column.key}#${columns.length}`
      column.key = key
      seen.add(key)
      columns.push(column)
    }
  }
  for (const group of normalized) {
    if (mode === 'list' && group.kind === 'list') continue
    const tasks = sortBoardTasks(dedupeTasks(group.roots).filter(task => !placedIds.has(task.id)), order)
    if (!tasks.length && (group.kind === 'starred' || group.kind === 'done') && mode !== 'list') continue
    for (const task of tasks) placedIds.add(task.id)
    let key = group.key
    while (seen.has(key)) key = `${group.key}#${columns.length}`
    seen.add(key)
    const column = columnFromGroup(group, input, tasks)
    column.key = key
    columns.push(column)
  }
  return columns
}

function sectionModeListId(groups: readonly NormalizedGroup[], ctx: BoardResolveContext): string {
  for (const group of groups) {
    if (group.kind === 'section') {
      const section = ctx.sections.get(group.key.slice(8))
      if (section) return section.listId
    }
  }
  return ''
}

function buildSectionColumns(
  normalized: NormalizedGroup[],
  listId: string,
  ctx: BoardResolveContext,
  order: Order | string,
): BoardColumn[] {
  const list = ctx.lists.get(listId)
  const buckets = new Map<string, Task[]>()
  buckets.set('', [])
  const sections = Array.from(ctx.sections.values())
    .filter(section => section.listId === listId)
    .sort(compareSections)
  for (const section of sections) buckets.set(section.id, [])
  const sectionIds = new Set(sections.map(section => section.id))

  const starredExtra: NormalizedGroup[] = []
  const tailExtra: NormalizedGroup[] = []
  for (const group of normalized) {
    if (group.kind === 'ungrouped' || group.kind === 'section') {
      for (const task of group.roots) {
        // Ignore cross-list strays when a concrete list board is displayed.
        if (task.listId !== listId) continue
        const sid = sectionTaskListId(task, ctx.sections)
        const validSid = sid && sectionIds.has(sid) ? sid : ''
        buckets.get(validSid)!.push(task)
      }
      continue
    }
    if (group.kind === 'starred') starredExtra.push(group)
    else tailExtra.push(group)
  }

  const columns: BoardColumn[] = []
  const seenKeys = new Set<string>()
  const pushUnique = (column: BoardColumn) => {
    let key = column.key
    while (seenKeys.has(key)) key = `${column.key}#${columns.length}`
    column.key = key
    seenKeys.add(key)
    columns.push(column)
  }

  for (const extra of starredExtra) {
    pushUnique(columnFromGroup(extra, ctx, sortBoardTasks(dedupeTasks(extra.roots), order)))
  }

  // Ungrouped first, then every real section in sortOrder — empty columns included.
  pushUnique(makeColumn(
    UNGROUPED_GROUP_KEY, UNGROUPED_COLUMN_NAME, 'ungrouped', sortBoardTasks(dedupeTasks(buckets.get('') || []), order),
    listId, '', ctx, { list },
  ))
  for (const section of sections) {
    pushUnique(makeColumn(
      `section:${section.id}`, section.name, 'section', sortBoardTasks(dedupeTasks(buckets.get(section.id) || []), order),
      listId, section.id, ctx, { section, list },
    ))
  }

  // Preserve any section groups referencing sections outside current list metadata.
  for (const group of normalized) {
    if (group.kind !== 'section') continue
    const sectionId = group.key.slice('section:'.length)
    if (sectionIds.has(sectionId)) continue
    const tasks = dedupeTasks(group.roots).filter(task => task.listId === listId)
    pushUnique(makeColumn(group.key, group.name || '分区', 'section', sortBoardTasks(tasks, order), listId, sectionId, ctx))
  }
  for (const extra of tailExtra) {
    const column = columnFromGroup(extra, ctx, sortBoardTasks(dedupeTasks(extra.roots), order))
    if (extra.kind === 'plain') {
      column.key = extra.key
      if (!listId) column.canQuickAdd = false
    }
    pushUnique(column)
  }
  return columns
}

/** listId in which "+新分组" creates a real section, or '' when not allowed. */
export function boardSectionCreationListId(
  columns: readonly BoardColumn[],
  lists: Map<string, TaskList>,
  inboxId: string,
): string {
  let listId = ''
  let sawSection = false
  for (const column of columns) {
    if (column.kind !== 'section' && column.kind !== 'ungrouped') {
      // Starred / completed side columns do not turn a list board into an aggregate board.
      if (column.kind === 'starred' || column.kind === 'done') continue
      return ''
    }
    if (!sawSection) listId = column.listId
    sawSection = true
    if (column.listId !== listId) return ''
  }
  if (!listId || listId === inboxId) return ''
  const list = lists.get(listId)
  if (!list || list.archived) return ''
  return listId
}

const NO_DRAG_SCOPES = ['search', 'trash', 'completed', 'abandoned']

function sourceDragAllowed(source: Task, ctx: BoardDropContext): boolean {
  return ctx.order === 'default' && !ctx.busy && isValidDropVersion(ctx.version) &&
    (!ctx.scope || NO_DRAG_SCOPES.indexOf(ctx.scope) === -1) &&
    (!ctx.lockedIds || !ctx.lockedIds.has(source.id)) &&
    isBoardTaskMovable(source, ctx.lists)
}

function isNoopPlan(sourceId: string, intent: DropIntent, ctx: BoardDropContext): boolean {
  if (!ctx.allTasks) return false
  return isNoopTreeDrop(sourceId, intent, ctx.allTasks as Task[], ctx.lists)
}

/** Whether a card in `column` may start an HTML5 drag (no fake draggability). */
export function canDragBoardCard(task: Task, column: BoardColumn, ctx: BoardDropContext): boolean {
  if (!sourceDragAllowed(task, ctx)) return false
  if (column.dropMode === 'section') return task.listId === column.listId
  if (column.dropMode === 'list') return task.listId === column.listId
  if (column.dropMode === 'siblings') return true
  if (column.dropMode === 'pinned') return isPinnedSortable(task, ctx.lists)
  return false
}

/**
 * before/after insertion intent next to a card, or null when no real insertion
 * exists (fixed sort, non-movable target column, cross-list fake position,
 * cross-domain reorder, or implicit detach next to a root task).
 */
export function boardDropOnCard(
  source: Task,
  target: Task,
  side: 'before' | 'after',
  targetColumn: BoardColumn,
  ctx: BoardDropContext,
): BoardDropAction | null {
  if (!sourceDragAllowed(source, ctx)) return null
  if (source.id === target.id) return null
  if (ctx.lockedIds && ctx.lockedIds.has(target.id)) return null
  if (targetColumn.dropMode === 'none') return null

  if (targetColumn.dropMode === 'pinned') {
    if (!isPinnedSortable(source, ctx.lists) || !isPinnedSortable(target, ctx.lists)) return null
    const intent: DropIntent = { targetId: target.id, placement: side, mode: 'pinned', version: ctx.version }
    return isNoopPlan(source.id, intent, ctx) ? null : { type: 'intent', intent }
  }

  if (targetColumn.dropMode === 'section') {
    if (target.listId !== targetColumn.listId || source.listId !== targetColumn.listId) return null
    const targetList = ctx.lists.get(target.listId)
    if (!targetList || targetList.archived || target.deleted) return null
    if (target.parentId) {
      if (!sameSiblingDomain(source, target)) return null
      const intent: DropIntent = { targetId: target.id, placement: side, mode: 'siblings', version: ctx.version }
      return isNoopPlan(source.id, intent, ctx) ? null : { type: 'intent', intent }
    }
    if (source.parentId) return null // child -> root before/after is forbidden by backend
    const intent: DropIntent = { targetId: target.id, placement: side, mode: 'manual', version: ctx.version }
    return isNoopPlan(source.id, intent, ctx) ? null : { type: 'intent', intent }
  }

  // list / siblings columns: only true sibling-domain reorder (never rewrites sectionId).
  if (!sameSiblingDomain(source, target)) return null
  const targetList = ctx.lists.get(target.listId)
  if (!targetList || targetList.archived || target.deleted) return null
  const intent: DropIntent = { targetId: target.id, placement: side, mode: 'siblings', version: ctx.version }
  return isNoopPlan(source.id, intent, ctx) ? null : { type: 'intent', intent }
}

/**
 * Drop onto a column's body / empty area (not between two specific cards).
 * Appends a root branch to a real section; never promotes a child to a root
 * just because it was dropped on a column background.
 */
export function boardDropOnColumn(
  source: Task,
  targetColumn: BoardColumn,
  ctx: BoardDropContext,
): BoardDropAction | null {
  if (!sourceDragAllowed(source, ctx)) return null

  if (targetColumn.dropMode === 'section') {
    const listId = targetColumn.listId
    if (source.parentId || !listId || source.listId !== listId) return null
    const targetList = ctx.lists.get(listId)
    if (!targetList || targetList.archived) return null
    const sectionId = targetColumn.sectionId || ''
    if (sectionId) {
      const section = ctx.sections.get(sectionId)
      if (!section || section.listId !== listId) return null
    }
    const intent: DropIntent = {
      placement: 'section',
      mode: 'manual',
      listId,
      sectionId,
      version: ctx.version,
    }
    if (isNoopPlan(source.id, intent, ctx)) return null
    if (!ctx.allTasks && !source.parentId && sectionTaskListId(source, ctx.sections) === sectionId) {
      const allRoots = targetColumn.tasks.filter(task => !task.parentId)
      if (allRoots.length && allRoots[allRoots.length - 1].id === source.id) return null
    }
    return { type: 'intent', intent }
  }

  // Aggregate list columns and flat/pinned columns never accept body drops:
  // cross-list drag is disabled (cross-list moves stay on context-menu command).
  return null
}

/**
 * Local fallback subtree projection matching views.flattenTree node shape.
 * childrenCollapsed holds parent task ids whose children are hidden.
 */
export function flattenBoardTree(
  roots: readonly Task[],
  childrenCollapsed: readonly string[],
  allTasks: readonly Task[],
  order: Order | string = 'default',
): BoardTreeNode[] {
  const collapsedIds = new Set(childrenCollapsed)
  const byParent = new Map<string, Task[]>()
  for (const task of allTasks) {
    if (!task.parentId || task.deleted) continue
    const list = byParent.get(task.parentId) || []
    list.push(task)
    byParent.set(task.parentId, list)
  }
  for (const list of byParent.values()) list.sort(compareBoardTasks(order))

  const result: BoardTreeNode[] = []
  const visited = new Set<string>()
  const visit = (task: Task, depth: number) => {
    if (visited.has(task.id)) return
    visited.add(task.id)
    const kids = byParent.get(task.id) || []
    const collapsed = collapsedIds.has(task.id)
    result.push({
      task,
      depth,
      hasChildren: kids.length > 0,
      childCount: kids.length,
      collapsed,
    })
    if (!collapsed) {
      for (const child of kids) visit(child, depth + 1)
    }
  }
  for (const root of roots) visit(root, 0)
  return result
}
