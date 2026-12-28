import type { Section, Snapshot, Task, TaskList, ViewGroup } from './api.ts'

export const viewNames = {
  all: '所有', today: '今天', tomorrow: '明天', week: '最近 7 天',
  starred: '已置顶', desktop: '已贴桌面', notes: '笔记', search: '搜索',
  completed: '已完成', abandoned: '已放弃', trash: '回收站',
}
export type Scope = keyof typeof viewNames | `list:${string}` | `folder:${string}` | `day:${string}`

// The desktop application uses Asia/Shanghai, not the browser's time zone.
const chinaTime = new Intl.DateTimeFormat('zh-CN', {
  timeZone: 'Asia/Shanghai', year: 'numeric', month: '2-digit', day: '2-digit',
  hour12: false, hour: '2-digit', minute: '2-digit',
})

export function localTime(ms: number) {
  const parts: Record<string, string> = {}
  for (const part of chinaTime.formatToParts(ms)) parts[part.type] = part.value
  const date = `${parts.year}-${parts.month}-${parts.day}`
  const time = `${parts.hour === '24' ? '00' : parts.hour}:${parts.minute}`
  return { date, time }
}

export function shiftDay(day: string, days: number) {
  return new Date(Date.parse(day) + days * 86400000).toISOString().slice(0, 10)
}

export function shiftMonth(iso: string, amount: number) {
  const day = new Date(iso)
  const last = new Date(Date.UTC(day.getUTCFullYear(), day.getUTCMonth() + amount + 1, 0))
  last.setUTCDate(Math.min(day.getUTCDate(), last.getUTCDate()))
  return last.toISOString().slice(0, 10)
}

export function calendarDays(iso: string) {
  const first = `${iso.slice(0, 7)}-01`
  const offset = (new Date(first).getUTCDay() + 6) % 7
  return Array.from({ length: 42 }, (_, index) => shiftDay(first, index - offset))
}

export function shortDate(day: string) {
  return `${Number(day.slice(5, 7))}月${Number(day.slice(8))}日`
}

export function taskDay(task: Task) {
  if (task.effectiveDate) return task.effectiveDate
  if (task.dueAtUtcMs != null) return localTime(task.dueAtUtcMs).date
  if (task.allDayDate) return task.allDayDate
  return task.startAtUtcMs == null ? '' : localTime(task.startAtUtcMs).date
}

export function dateLabel(task: Task, today: string) {
  const day = taskDay(task)
  if (!day) return ''
  const name = (date: string) => date === today ? '今天' : date === shiftDay(today, 1) ? '明天' : shortDate(date)
  if (task.allDayDate && task.allDayEndDate) return `${name(task.allDayDate)}–${name(task.allDayEndDate)}`
  if (task.startAtUtcMs != null && task.dueAtUtcMs != null) {
    const start = localTime(task.startAtUtcMs)
    const end = localTime(task.dueAtUtcMs)
    return start.date === end.date
      ? `${name(start.date)} ${start.time}–${end.time}`
      : `${name(start.date)} ${start.time}–${name(end.date)} ${end.time}`
  }
  const ms = task.dueAtUtcMs ?? (task.allDayDate ? null : task.startAtUtcMs)
  return ms == null ? name(day) : `${name(day)} ${localTime(ms).time}`
}

export function scopeDate(scope: Scope, today: string) {
  if (scope === 'today' || scope === 'week') return today
  if (scope === 'tomorrow') return shiftDay(today, 1)
  return scope.startsWith('day:') ? scope.slice(4) : ''
}

export interface SearchFilters {
  listId: string
  tag: string
  date: string
  priority: string
  kind: string
  status: string
}

export const emptySearchFilters = (): SearchFilters => ({ listId: '', tag: '', date: '', priority: '', kind: '', status: '' })

function searchText(task: Task) {
  return `${task.title}\n${task.body}\n${task.tags?.join(' ') || ''}\n${task.checklist?.map(item => item.text).join('\n') || ''}`.toLowerCase()
}

export function hasSearchCriteria(query: string, filters: SearchFilters) {
  return !!query.trim() || Object.values(filters).some(Boolean)
}

export function matchesSearch(task: Task, lists: Map<string, TaskList>, today: string,
                              query: string, filters: SearchFilters) {
  if (!hasSearchCriteria(query, filters) || task.deleted || lists.get(task.listId)?.archived) return false
  const note = task.kind === 'note'
  const terms = query.trim().toLowerCase().split(/\s+/).filter(Boolean)
  if (!terms.every(term => searchText(task).includes(term))) return false
  if (filters.listId && task.listId !== filters.listId) return false
  if (filters.tag && !task.tags?.some(tag => tag.toLowerCase() === filters.tag.toLowerCase())) return false
  if (filters.kind && (note ? 'note' : 'task') !== filters.kind) return false
  if (filters.priority && String(task.priority || 0) !== filters.priority) return false
  if (filters.status === 'active' && (!note && (task.completed || task.status === 'abandoned'))) return false
  if (filters.status === 'completed' && (note || !task.completed)) return false
  if (filters.status === 'abandoned' && (note || task.status !== 'abandoned')) return false
  if (filters.date) {
    if (note) return false
    const day = taskDay(task)
    if (filters.date === 'none' && day) return false
    if (filters.date === 'overdue' && (!day || day >= today || task.completed || task.status === 'abandoned')) return false
    if (filters.date === 'today' && day !== today) return false
    if (filters.date === 'tomorrow' && day !== shiftDay(today, 1)) return false
    if (filters.date === 'week' && (!day || day > shiftDay(today, 6))) return false
  }
  return true
}

export function searchReason(task: Task, query: string) {
  const terms = query.trim().toLowerCase().split(/\s+/).filter(Boolean)
  if (!terms.length) return ''
  const fields: [string, string][] = [
    ['标题', task.title], ['说明', task.body], ['标签', task.tags?.join(' ') || ''],
    ['检查项', task.checklist?.map(item => item.text).join('\n') || ''],
  ]
  return fields.filter(([, text]) => terms.some(term => text.toLowerCase().includes(term))).map(([label]) => label).join('、')
}

export function matches(task: Task, scope: Scope, lists: Map<string, TaskList>, today: string,
                        showCompleted = false, query = '') {
  if (scope === 'trash') return !!task.deleted
  if (task.deleted) return false
  const note = task.kind === 'note'
  if (scope === 'completed') return !note && task.completed
  if (scope === 'abandoned') return !note && task.status === 'abandoned'
  const listView = scope.startsWith('list:')
  const folderView = scope.startsWith('folder:')
  if (!listView && lists.get(task.listId)?.archived) return false
  if (scope === 'search') {
    if (!query.trim()) return false
    const text = searchText(task)
    return query.trim().toLowerCase().split(/\s+/).every(term => text.includes(term))
  }
  if (!note && (task.status === 'abandoned' || (task.completed && !showCompleted))) return false
  if (listView) return task.listId === scope.slice(5)
  if (folderView) return lists.get(task.listId)?.folderId === scope.slice(7)
  if (scope === 'all') return true
  if (scope === 'notes') return note
  if (scope === 'starred') return task.starred
  if (scope === 'desktop') return task.desktopOpen
  if (note) return false
  const day = taskDay(task)
  if (!day) return false
  if (scope === 'today') return day <= today
  if (scope === 'week') return day <= shiftDay(today, 6)
  return day === scopeDate(scope, today)
}

export function viewCounts(data: Snapshot, lists: Map<string, TaskList>, today: string) {
  const counts = new Map<Scope, number>()
  const increment = (scope: Scope) => counts.set(scope, (counts.get(scope) || 0) + 1)
  for (const task of data.tasks) {
    const list = `list:${task.listId}` as const
    if (matches(task, list, lists, today)) increment(list)
    const folderId = lists.get(task.listId)?.folderId
    if (folderId) {
      const folder = `folder:${folderId}` as const
      if (matches(task, folder, lists, today)) increment(folder)
    }
    for (const key of Object.keys(viewNames) as (keyof typeof viewNames)[]) {
      if (key !== 'search' && matches(task, key, lists, today)) increment(key)
    }
  }
  return counts
}

export type GroupBy = ViewGroup

export interface Group {
  name: string
  tasks: Task[]
}

export interface TreeNode {
  task: Task
  depth: number
  children: TreeNode[]
  hasChildren: boolean
  childCount: number
  // Context-only ancestor supplemented for a filtered match (not itself in visible scope).
  context: boolean
  // Sits at group root level although the snapshot has a real parentId elsewhere.
  orphan: boolean
}

export interface ProjectedGroup {
  key: string
  name: string
  roots: TreeNode[]
  // Top-level projected roots (Task[]), kept plain for board columns and legacy callers.
  tasks: Task[]
  // Number of in-scope matching tasks in this group (context-only ancestors excluded).
  count: number
}

export interface TreeRow {
  task: Task
  depth: number
  hasChildren: boolean
  childCount: number
  collapsed: boolean
  context: boolean
  orphan: boolean
}

export type Order = 'default' | 'date' | 'priority' | 'created' | 'title'

export const groupLabels: Record<GroupBy, string> = {
  default: '默认分组',
  none: '不分组',
  list: '按清单',
  section: '按分区',
  date: '按日期',
  priority: '按优先级',
}

const priorityLabels = ['无优先级', '低优先级', '中优先级', '高优先级']

// Only groupings whose bucket semantics are meaningful for the scope are offered;
// taskGroups also falls back to 'default' when an unsupported value is supplied.
export function supportedGroups(scope: Scope): GroupBy[] {
  if (scope === 'trash' || scope === 'completed' || scope === 'abandoned') return ['default']
  if (scope === 'notes' || scope === 'search') return ['default', 'none', 'list']
  if (scope.startsWith('list:')) return ['default', 'none', 'section', 'date', 'priority']
  if (scope === 'today' || scope === 'week' || scope === 'tomorrow' ||
      scope === 'starred' || scope.startsWith('day:')) return ['default', 'none', 'list', 'priority']
  return ['default', 'none', 'list', 'date', 'priority']
}

function compareIds(a: string, b: string) {
  return a < b ? -1 : a > b ? 1 : 0
}

// Matches TaskStore's domainLess: sortOrder asc, createdAt desc, id asc.
export function manualLess(a: Task, b: Task): number {
  return ((a.sortOrder || 0) - (b.sortOrder || 0)) ||
    ((b.createdAtUtcMs || 0) - (a.createdAtUtcMs || 0)) || compareIds(a.id, b.id)
}

// Matches TaskStore's pinnedLess: pinnedOrder==0 bucket (pinnedAt desc, id asc)
// first, then pinnedOrder>0 bucket (pinnedOrder asc, pinnedAt desc, id asc).
export function comparePinned(a: Task, b: Task): number {
  const ao = a.pinnedOrder || 0, bo = b.pinnedOrder || 0
  const ag = ao === 0 ? 0 : 1, bg = bo === 0 ? 0 : 1
  if (ag !== bg) return ag - bg
  if (ag === 1 && ao !== bo) return ao - bo
  const ap = a.pinnedAtUtcMs || 0, bp = b.pinnedAtUtcMs || 0
  if (ap !== bp) return bp - ap
  return compareIds(a.id, b.id)
}

function rootOrderLess(a: Task, b: Task, order: Order): number {
  if (order === 'priority') return (b.priority || 0) - (a.priority || 0) || manualLess(a, b)
  if (order === 'created') return (b.createdAtUtcMs || 0) - (a.createdAtUtcMs || 0) || manualLess(a, b)
  if (order === 'title') return a.title.localeCompare(b.title, 'zh-CN') || manualLess(a, b)
  if (order === 'date') {
    const first = taskDay(a), second = taskDay(b)
    if (!first || !second) return (Number(!first) - Number(!second)) || manualLess(a, b)
    return first.localeCompare(second) ||
      ((a.dueAtUtcMs ?? a.startAtUtcMs ?? 0) - (b.dueAtUtcMs ?? b.startAtUtcMs ?? 0)) || manualLess(a, b)
  }
  return manualLess(a, b)
}

// The backend 'pinned' mode only accepts active, unarchived, non-deleted pinned roots.
export function isPinnedRoot(task: Task, lists?: Map<string, TaskList>): boolean {
  return !!task.starred && !task.parentId && !task.deleted &&
    !task.completed && task.status !== 'abandoned' &&
    (!lists || !lists.get(task.listId)?.archived)
}

function dateBucket(day: string, today: string): [string, string] {
  if (!day) return ['date:none', '无日期']
  if (day < today) return ['date:overdue', '已过期']
  return [`date:${day}`, day === today ? '今天' : shortDate(day)]
}

interface Bucket {
  key: string
  name: string
}

// Partial query/date scopes supplement compatible ancestor records along matching chains only.
function supplementsContext(scope: Scope) {
  return scope === 'search' || scope === 'today' || scope === 'tomorrow' ||
    scope === 'week' || scope.startsWith('day:')
}

function contextCompatible(ancestor: Task, match: Task, lists: Map<string, TaskList>) {
  if (ancestor.id === match.id || ancestor.listId !== match.listId) return false
  if (ancestor.deleted || lists.get(ancestor.listId)?.archived) return false
  if (ancestor.kind === 'note') return false
  if ((ancestor.completed || ancestor.status === 'abandoned') &&
      !(match.completed || match.status === 'abandoned')) return false
  return true
}

// Build the projected forest for one group from pre-sorted child id lists.
function buildGroupRoots(sortedRootIds: string[], kids: Map<string, string[]>,
                         local: Map<string, Task>, visibleIds: Set<string>) {
  // Members reachable from this group's own roots only (never pull items from other groups).
  const memberIds: string[] = []
  const memberSet = new Set<string>()
  const memberQueue = sortedRootIds.slice()
  for (let i = 0; i < memberQueue.length; i++) {
    const id = memberQueue[i]
    if (memberSet.has(id) || !local.has(id)) continue
    memberSet.add(id)
    memberIds.push(id)
    for (const childId of kids.get(id) || []) memberQueue.push(childId)
  }

  const roots: TreeNode[] = []
  const visited = new Set<string>()
  const consume = (ids: string[]) => {
    const stack: { ids: string[]; depth: number; out: TreeNode[] }[] = [{ ids, depth: 0, out: roots }]
    while (stack.length) {
      const frame = stack.pop()!
      const pending: { ids: string[]; depth: number; out: TreeNode[] }[] = []
      for (const id of frame.ids) {
        if (visited.has(id) || !local.has(id)) continue
        visited.add(id)
        const node: TreeNode = {
          task: local.get(id)!, depth: frame.depth, children: [], hasChildren: false,
          childCount: 0, context: !visibleIds.has(id), orphan: false,
        }
        frame.out.push(node)
        const childIds = kids.get(id)
        if (childIds && childIds.length) {
          pending.push({ ids: childIds, depth: frame.depth + 1, out: node.children })
        }
      }
      for (let i = pending.length - 1; i >= 0; i--) stack.push(pending[i])
    }
  }
  consume(sortedRootIds)
  // Corrupt cyclic parentId data must neither loop forever nor drop tasks.
  const remaining = memberIds.filter(id => !visited.has(id))
  if (remaining.length) consume(remaining)

  const depths = new Map<TreeNode, number>()
  const queue: TreeNode[] = []
  for (const root of roots) { depths.set(root, 0); queue.push(root) }
  let count = 0
  for (let i = 0; i < queue.length; i++) {
    const node = queue[i]
    node.depth = depths.get(node) || 0
    node.childCount = node.children.length
    node.hasChildren = node.children.length > 0
    node.orphan = !node.context && node.depth === 0 && !!node.task.parentId
    if (!node.context) count++
    for (const child of node.children) {
      if (!depths.has(child)) {
        depths.set(child, node.depth + 1)
        queue.push(child)
      }
    }
  }
  return { roots, count }
}

export function projectTree(tasks: Task[], scope: Scope, lists: Map<string, TaskList>, today: string,
                            order: Order = 'default', sections: Map<string, Section> = new Map(),
                            allTasks: Task[] = tasks, groupBy: GroupBy = 'default'): ProjectedGroup[] {
  const effective: GroupBy = supportedGroups(scope).includes(groupBy) ? groupBy : 'default'
  const history = scope === 'completed' || scope === 'abandoned' || scope === 'trash'
  const listScope = scope.startsWith('list:')
  const byId = new Map<string, Task>()
  for (const item of allTasks) byId.set(item.id, item)
  for (const item of tasks) if (!byId.has(item.id)) byId.set(item.id, item)
  const visibleIds = new Set(tasks.map(item => item.id))

  // Step 1: item set = visible matches plus (in search/date scopes) their compatible
  // ancestor records. Only ancestor chains are followed, never unrelated siblings.
  const contextIds = new Set<string>()
  if (!history && supplementsContext(scope)) {
    for (const match of tasks) {
      let pid = match.parentId || ''
      const seen = new Set<string>([match.id])
      while (pid) {
        if (seen.has(pid)) break
        seen.add(pid)
        const ancestor = byId.get(pid)
        if (!ancestor || !contextCompatible(ancestor, match, lists)) break
        if (!visibleIds.has(ancestor.id)) contextIds.add(ancestor.id)
        pid = ancestor.parentId || ''
      }
    }
  }
  const itemIds: string[] = []
  const local = new Map<string, Task>()
  for (const item of tasks) { itemIds.push(item.id); local.set(item.id, item) }
  for (const id of contextIds) {
    if (local.has(id)) continue
    const ancestor = byId.get(id)
    if (ancestor) { itemIds.push(id); local.set(id, ancestor) }
  }

  // Step 2: build forest in the current scope via nearest item-set real ancestor.
  const itemSet = new Set(itemIds)
  const parentOf = new Map<string, string | null>()
  for (const item of local.values()) {
    let pid = item.parentId || ''
    const seen = new Set<string>([item.id])
    let found: string | null = null
    while (pid) {
      if (seen.has(pid)) break
      seen.add(pid)
      if (itemSet.has(pid)) {
        const candidate = byId.get(pid)
        if (candidate && candidate.listId === item.listId) found = pid
        break
      }
      const parent = byId.get(pid)
      pid = parent && parent.parentId ? parent.parentId : ''
    }
    parentOf.set(item.id, found)
  }
  // Break corrupt parentOf cycles so every node belongs to a reachable tree under a group root.
  const walkState = new Map<string, number>()
  for (const startId of itemIds) {
    if (walkState.has(startId)) continue
    const path: string[] = []
    let cursor: string | null | undefined = startId
    while (cursor && !walkState.has(cursor)) {
      walkState.set(cursor, 1)
      path.push(cursor)
      cursor = parentOf.get(cursor)
    }
    if (cursor && walkState.get(cursor) === 1) parentOf.set(cursor, null)
    for (const id of path) walkState.set(id, 2)
  }

  const kids = new Map<string, string[]>()
  const forestRootIds: string[] = []
  for (const id of itemIds) {
    const pid = parentOf.get(id)
    if (pid && local.has(pid)) {
      let list = kids.get(pid)
      if (!list) { list = []; kids.set(pid, list) }
      list.push(id)
    } else forestRootIds.push(id)
  }
  // Children always sort by real sibling domain order, never store.order or group key.
  for (const list of kids.values()) list.sort((a, b) => manualLess(local.get(a)!, local.get(b)!))

  const sectionBucket = (task: Task, explicit: boolean): Bucket => {
    const section = task.sectionId ? sections.get(task.sectionId) : undefined
    if (section && section.listId === task.listId) {
      return { key: `section:${section.id}`, name: section.name }
    }
    return { key: 'section:', name: explicit ? '未分区' : '' }
  }

  // Bucket computed once per forest root; the whole branch inherits it.
  const rootBucket = (task: Task): Bucket => {
    if (!history && scope !== 'starred' && isPinnedRoot(task, lists)) {
      return { key: 'starred', name: '已置顶' }
    }
    if (!history && task.completed && task.kind !== 'note') {
      return { key: 'completed', name: '已完成' }
    }
    if (effective === 'none') return { key: 'none', name: '' }
    if (effective === 'list') {
      return { key: `list:${task.listId}`, name: lists.get(task.listId)?.name || '收集箱' }
    }
    if (effective === 'priority') {
      const value = Math.max(0, Math.min(3, task.priority || 0))
      return { key: `priority:${value}`, name: priorityLabels[value] }
    }
    if (effective === 'section' && listScope) return sectionBucket(task, true)
    if (effective === 'date') {
      const [key, name] = dateBucket(taskDay(task), today)
      return { key, name }
    }
    if (listScope) return sectionBucket(task, false)
    if (scope === 'all' || scope.startsWith('folder:')) {
      return { key: `list:${task.listId}`, name: lists.get(task.listId)?.name || '收集箱' }
    }
    if (scope === 'week' || scope === 'today') {
      const [key, name] = dateBucket(taskDay(task), today)
      return { key, name }
    }
    if (scope === 'starred') return { key: 'starred', name: '' }
    return { key: scope, name: '' }
  }

  const groups = new Map<string, { name: string; rootIds: string[] }>()
  const pinnedRootIds: string[] = []
  const doneRootIds: string[] = []
  for (const rootId of forestRootIds) {
    const bucket = rootBucket(local.get(rootId)!)
    if (bucket.key === 'starred' && bucket.name === '已置顶') { pinnedRootIds.push(rootId); continue }
    if (bucket.key === 'completed' && bucket.name === '已完成' && !history) { doneRootIds.push(rootId); continue }
    let entry = groups.get(bucket.key)
    if (!entry) { entry = { name: bucket.name, rootIds: [] }; groups.set(bucket.key, entry) }
    entry.rootIds.push(rootId)
  }

  const orderedKeys = [...groups.keys()]
  const isSectionKeys = orderedKeys.some(key => key.startsWith('section:'))
  const isDateKeys = orderedKeys.some(key => key.startsWith('date:'))
  const isPriorityKeys = orderedKeys.some(key => key.startsWith('priority:'))
  if (isSectionKeys) {
    orderedKeys.sort((a, b) => {
      if (a === 'section:') return b === 'section:' ? 0 : -1
      if (b === 'section:') return 1
      const sa = sections.get(a.slice(8))?.sortOrder ?? Number.MAX_SAFE_INTEGER
      const sb = sections.get(b.slice(8))?.sortOrder ?? Number.MAX_SAFE_INTEGER
      return sa - sb
    })
  } else if (isDateKeys) {
    const rank = (key: string) => key === 'date:overdue' ? 0 : key === 'date:none' ? 2 : 1
    orderedKeys.sort((a, b) => rank(a) - rank(b) || a.localeCompare(b))
  } else if (isPriorityKeys) {
    orderedKeys.sort((a, b) => Number(b.slice(9)) - Number(a.slice(9)))
  }

  const assemble = (key: string, name: string, rootIds: string[]): ProjectedGroup => {
    const sorted = rootIds.slice()
    if (key === 'starred' && order === 'default') sorted.sort((a, b) => comparePinned(local.get(a)!, local.get(b)!))
    else if (order !== 'default') sorted.sort((a, b) => rootOrderLess(local.get(a)!, local.get(b)!, order))
    else sorted.sort((a, b) => manualLess(local.get(a)!, local.get(b)!))
    const { roots, count } = buildGroupRoots(sorted, kids, local, visibleIds)
    return { key, name, roots, tasks: roots.map(node => node.task), count }
  }

  const result: ProjectedGroup[] = []
  if (pinnedRootIds.length) result.push(assemble('starred', '已置顶', pinnedRootIds))
  for (const key of orderedKeys) {
    const entry = groups.get(key)!
    result.push(assemble(key, entry.name, entry.rootIds))
  }
  if (doneRootIds.length) result.push(assemble('completed', '已完成', doneRootIds))
  return result
}

export function taskGroups(tasks: Task[], scope: Scope, lists: Map<string, TaskList>, today: string,
                           order: Order = 'default', sections: Map<string, Section> = new Map(),
                           allTasks: Task[] = tasks, groupBy: GroupBy = 'default'): [string, Group][] {
  return projectTree(tasks, scope, lists, today, order, sections, allTasks, groupBy)
    .map(group => [group.key, { name: group.name, tasks: group.tasks }] as [string, Group])
}

// Flatten the tree in DFS order, hiding descendants of collapsed parent task ids.
export function flattenTree(roots: TreeNode[], collapsed: ReadonlySet<string> | readonly string[] = []): TreeRow[] {
  const source = collapsed as ReadonlySet<string>
  const set = typeof source.has === 'function'
    ? new Set<string>(Array.from(source))
    : new Set<string>(collapsed as readonly string[])
  const rows: TreeRow[] = []
  const stack: TreeNode[] = []
  for (let i = roots.length - 1; i >= 0; i--) stack.push(roots[i])
  while (stack.length) {
    const node = stack.pop()!
    const isCollapsed = set.has(node.task.id)
    rows.push({
      task: node.task, depth: node.depth, hasChildren: node.hasChildren,
      childCount: node.childCount, collapsed: isCollapsed, context: node.context, orphan: node.orphan,
    })
    if (!isCollapsed) {
      for (let i = node.children.length - 1; i >= 0; i--) stack.push(node.children[i])
    }
  }
  return rows
}

// Task ids (supplemented context records and promoted orphans) that are not real
// hand-sortable roots in the current filtered projection.
export function lockedProjectionIds(groups: readonly ProjectedGroup[]): string[] {
  const ids: string[] = []
  for (const group of groups) {
    for (const row of flattenTree(group.roots)) {
      if (row.context || row.orphan) ids.push(row.task.id)
    }
  }
  return ids
}

export type DropPlacement = 'before' | 'after' | 'inside' | 'section'
export type DropMode = 'manual' | 'siblings' | 'pinned'

export interface TreeDropPlan {
  targetId?: string
  placement: DropPlacement
  mode: DropMode
  listId?: string
  sectionId?: string
}

export interface TreeDropContext {
  allTasks: Task[]
  lists: Map<string, TaskList>
  order: Order
  group: GroupBy
  groupKey: string
  sourceGroupKey?: string
  scope?: Scope
  // Context-only or orphan rows excluded from manual ordering/nesting in this view.
  lockedIds?: ReadonlySet<string> | readonly string[]
}

function hasLockedId(collection: ReadonlySet<string> | readonly string[] | undefined, id: string) {
  if (!collection) return false
  const asSet = collection as ReadonlySet<string>
  if (typeof asSet.has === 'function') return asSet.has(id)
  return (collection as readonly string[]).indexOf(id) >= 0
}

// Below the midpoint, a full indent past the target title changes insertion into nesting.
export function dropZone(x: number, offsetY: number, insideX: number, height: number): 'before' | 'after' | 'inside' {
  if (offsetY < height / 2) return 'before'
  return x >= insideX ? 'inside' : 'after'
}

function sameSiblingDomain(a: Task, b: Task) {
  if ((a.parentId || '') !== (b.parentId || '') || a.listId !== b.listId) return false
  return (a.parentId || '') !== '' || (a.sectionId || '') === (b.sectionId || '')
}

function isTaskKind(task: Task) {
  return (task.kind || 'task') === 'task'
}

function isActiveTask(task: Task) {
  return !task.deleted && !task.completed && (!task.status || task.status === 'active')
}

function usableList(task: Task, lists: Map<string, TaskList>) {
  const list = lists.get(task.listId)
  return !!list && !list.archived
}

// True when the drop would not change sortOrder/pinnedOrder/parentId/sectionId.
export function isNoopTreeDrop(sourceId: string, plan: TreeDropPlan, allTasks: Task[],
                               lists: Map<string, TaskList> = new Map()): boolean {
  const byId = new Map(allTasks.map(task => [task.id, task]))
  const source = byId.get(sourceId)
  if (!source) return false
  const placeRelative = (ids: string[], src: string, tgt: string, after: boolean) => {
    const next = ids.filter(id => id !== src)
    const at = next.indexOf(tgt)
    if (at < 0) return null
    next.splice(after ? at + 1 : at, 0, src)
    return next
  }
  const sameIds = (a: string[], b: string[]) => a.length === b.length && a.every((id, i) => id === b[i])

  if (plan.placement === 'before' || plan.placement === 'after') {
    const target = byId.get(plan.targetId || '')
    if (!target || target.id === sourceId) return false
    const after = plan.placement === 'after'
    if (plan.mode === 'pinned') {
      const ids = allTasks.filter(task => isPinnedRoot(task, lists)).sort(comparePinned).map(task => task.id)
      const next = placeRelative(ids, sourceId, target.id, after)
      return !!next && sameIds(ids, next)
    }
    const ids = allTasks.filter(task => !task.deleted && sameSiblingDomain(task, target)).sort(manualLess).map(task => task.id)
    const next = placeRelative(ids, sourceId, target.id, after)
    return !!next && sameIds(ids, next)
  }
  if (plan.placement === 'inside') {
    const target = byId.get(plan.targetId || '')
    if (!target || source.parentId !== target.id) return false
    if ((source.sectionId || '') !== (target.sectionId || '')) return false
    const ids = allTasks.filter(task => !task.deleted && task.listId === target.listId &&
      (task.parentId || '') === target.id).sort(manualLess).map(task => task.id)
    const next = ids.filter(id => id !== sourceId)
    next.push(sourceId)
    return sameIds(ids, next)
  }
  // placement === 'section': detaches to root appended at end of (listId, sectionId).
  const listId = plan.listId || ''
  const sectionId = plan.sectionId || ''
  if (source.parentId || (source.sectionId || '') !== sectionId) return false
  const ids = allTasks.filter(task => !task.deleted && task.listId === listId &&
    (task.parentId || '') === '' && (task.sectionId || '') === sectionId)
    .sort(manualLess).map(task => task.id)
  const next = ids.filter(id => id !== sourceId)
  next.push(sourceId)
  return sameIds(ids, next)
}

// Attach the CAS version captured at dragstart, never a newer snapshot version.
export function withDropVersion(plan: TreeDropPlan, version: string): TreeDropPlan & { version: string } {
  return { ...plan, version }
}

export function treeDropIntent(source: Task | undefined, target: Task | undefined,
                               placement: 'before' | 'after' | 'inside',
                               ctx: TreeDropContext): TreeDropPlan | null {
  if (!source || !target || source.id === target.id) return null
  if (!usableList(source, ctx.lists) || !usableList(target, ctx.lists)) return null
  if (hasLockedId(ctx.lockedIds, source.id) || hasLockedId(ctx.lockedIds, target.id)) return null
  if (!canDragTreeTask(source, ctx.lists, ctx.sourceGroupKey || '', ctx.scope || 'all')) return null

  if (ctx.groupKey === 'starred' && placement !== 'inside') {
    if (!isPinnedRoot(source, ctx.lists) || !isPinnedRoot(target, ctx.lists)) return null
    if (ctx.order !== 'default') return null
    if (ctx.sourceGroupKey !== undefined && ctx.sourceGroupKey !== 'starred') return null
    const plan: TreeDropPlan = { targetId: target.id, placement, mode: 'pinned' }
    return isNoopTreeDrop(source.id, plan, ctx.allTasks, ctx.lists) ? null : plan
  }

  if (placement === 'inside') {
    // Nesting is hierarchy-only: available under fixed sorts too, whenever the backend allows it.
    if (source.listId !== target.listId) return null
    if (!isTaskKind(source) || !isTaskKind(target)) return null
    if (!isActiveTask(source) || !isActiveTask(target)) return null
    const byId = new Map(ctx.allTasks.map(task => [task.id, task]))
    byId.set(source.id, source)
    byId.set(target.id, target)
    const seen = new Set<string>()
    let cursor = target.id
    while (cursor) {
      if (cursor === source.id || seen.has(cursor)) return null
      seen.add(cursor)
      const row = byId.get(cursor)
      cursor = row && row.parentId ? row.parentId : ''
    }
    const plan: TreeDropPlan = { targetId: target.id, placement: 'inside', mode: 'manual' }
    return isNoopTreeDrop(source.id, plan, ctx.allTasks, ctx.lists) ? null : plan
  }

  // Fixed orders and date/priority buckets do not offer manual insertion points.
  if (ctx.order !== 'default' || ctx.groupKey.startsWith('date:') || ctx.groupKey.startsWith('priority:')) return null
  if (ctx.sourceGroupKey !== undefined && ctx.sourceGroupKey !== ctx.groupKey) return null
  if (!sameSiblingDomain(source, target)) return null
  const plan: TreeDropPlan = { targetId: target.id, placement, mode: 'siblings' }
  return isNoopTreeDrop(source.id, plan, ctx.allTasks, ctx.lists) ? null : plan
}

export function sectionDropIntent(source: Task | undefined, listId: string, sectionId: string | null,
                                  ctx: { lists: Map<string, TaskList>; sections: Map<string, Section>;
                                         allTasks: Task[]; scope?: Scope;
                                         lockedIds?: ReadonlySet<string> | readonly string[] }): TreeDropPlan | null {
  if (!source || source.deleted || !usableList(source, ctx.lists)) return null
  if (hasLockedId(ctx.lockedIds, source.id)) return null
  if (!canDragTreeTask(source, ctx.lists, '', ctx.scope || 'all')) return null
  if (!listId || listId !== source.listId) return null
  const sid = sectionId || ''
  if (sid && ctx.sections.get(sid)?.listId !== listId) return null
  const plan: TreeDropPlan = { placement: 'section', mode: 'manual', listId, sectionId: sid }
  return isNoopTreeDrop(source.id, plan, ctx.allTasks, ctx.lists) ? null : plan
}

export function canDragTreeTask(task: Task, lists: Map<string, TaskList>, groupKey: string, scope: Scope): boolean {
  if (scope === 'trash' || scope === 'completed' || scope === 'abandoned' || scope === 'search') return false
  if (!usableList(task, lists) || task.deleted) return false
  if (groupKey === 'starred') return isPinnedRoot(task, lists)
  return !task.completed && task.status !== 'abandoned'
}

// Which group keys represent real section containers that accept section drops.
export function sectionIdForGroupKey(scope: Scope, groupKey: string): string | null {
  if (!scope.startsWith('list:')) return null
  if (groupKey === 'section:') return ''
  if (groupKey.startsWith('section:')) return groupKey.slice(8)
  return null
}
