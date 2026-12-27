import type { Section, Snapshot, Task, TaskList } from './api.ts'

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

interface Group {
  name: string
  tasks: Task[]
}

export type Order = 'default' | 'date' | 'priority' | 'created' | 'title'

export function taskGroups(tasks: Task[], scope: Scope, lists: Map<string, TaskList>, today: string,
                           order: Order = 'default', sections: Map<string, Section> = new Map()) {
  const groups = new Map<string, Group>()
  const history = scope === 'completed' || scope === 'abandoned' || scope === 'trash'
  const folderView = scope.startsWith('folder:')
  const pinned: Task[] = []
  const done: Task[] = []
  for (const task of tasks) {
    if (!history && task.completed && task.kind !== 'note') {
      done.push(task)
      continue
    }
    if (!history && task.starred && scope !== 'starred') {
      pinned.push(task)
      continue
    }
    let key: string = scope
    let name = ''
    if (scope.startsWith('list:') && task.sectionId && sections.has(task.sectionId)) {
      key = `section:${task.sectionId}`
      name = sections.get(task.sectionId)!.name
    } else if (scope === 'all' || folderView) {
      key = `list:${task.listId}`
      name = lists.get(task.listId)?.name || '收集箱'
    } else if (scope === 'week' || scope === 'today') {
      const day = taskDay(task)
      key = day < today ? '0' : day
      name = key === '0' ? '已过期' : day === today ? '今天' : shortDate(day)
    }
    if (!groups.has(key)) groups.set(key, { name, tasks: [] })
    groups.get(key)!.tasks.push(task)
  }
  const result = [...groups]
  if (scope === 'week' || scope === 'today') result.sort(([a], [b]) => a.localeCompare(b))
  if (scope.startsWith('list:')) {
    const rank = (key: string) => key.startsWith('section:')
      ? (sections.get(key.slice(8))?.sortOrder ?? Number.MAX_SAFE_INTEGER) + 1 : 0
    result.sort(([a], [b]) => rank(a) - rank(b))
  }
  if (pinned.length) result.unshift(['starred', { name: '已置顶', tasks: pinned }])
  if (done.length) result.push(['completed', { name: '已完成', tasks: done }])
  if (order !== 'default') {
    for (const [, group] of result) group.tasks.sort((a, b) => {
      if (order === 'priority') return (b.priority || 0) - (a.priority || 0)
      if (order === 'created') return (b.createdAtUtcMs || 0) - (a.createdAtUtcMs || 0)
      if (order === 'title') return a.title.localeCompare(b.title, 'zh-CN')
      const first = taskDay(a), second = taskDay(b)
      if (!first || !second) return Number(!first) - Number(!second)
      return first.localeCompare(second) ||
        (a.dueAtUtcMs ?? a.startAtUtcMs ?? 0) - (b.dueAtUtcMs ?? b.startAtUtcMs ?? 0)
    })
  } else {
    for (const [, group] of result) group.tasks.sort((a, b) => {
      const manual = (a.sortOrder || 0) - (b.sortOrder || 0)
      return manual || (b.createdAtUtcMs || 0) - (a.createdAtUtcMs || 0) || a.id.localeCompare(b.id)
    })
  }
  return result
}
