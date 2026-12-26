type Kind = 'task' | 'note'

export interface Task {
  id: string
  title: string
  body: string
  completed: boolean
  revision: string
  listId: string
  desktopOpen: boolean
  starred: boolean
  kind?: Kind
  status?: 'active' | 'completed' | 'abandoned'
  deleted?: boolean
  parentId?: string | null
  sectionId?: string | null
  sortOrder?: number
  priority?: number
  allDayDate?: string | null
  effectiveDate?: string | null
  createdAtUtcMs?: number
  updatedAtUtcMs?: number
  completedAtUtcMs?: number | null
  startAtUtcMs?: number | null
  dueAtUtcMs?: number | null
  reminders?: { id: string; triggerAtUtcMs: number; delivered: boolean }[]
  checklist?: { id: string; text: string; done: boolean }[]
  tags?: string[]
  recurrence?: string
}

export interface TaskList {
  id: string
  name: string
  revision?: string
  kind?: Kind
  folderId?: string | null
  icon?: string
  color?: string
  sortOrder?: number
  archived?: boolean
}

export interface Folder {
  id: string
  name: string
  revision: string
  icon?: string
  sortOrder?: number
}

export interface Section {
  id: string
  listId: string
  name: string
  revision: string
  sortOrder?: number
}

export interface Snapshot {
  tasks: Task[]
  lists: TaskList[]
  folders: Folder[]
  sections: Section[]
  inboxId: string
}

export interface AppSettings {
  autostart: boolean
  autostartWritable: boolean
}

// Completion and deletion are independent TaskStore commands, never full-record updates.
export type Edits = Partial<Pick<Task, 'title' | 'body' | 'starred' | 'priority' | 'allDayDate' |
  'startAtUtcMs' | 'dueAtUtcMs' | 'tags' | 'recurrence' | 'sectionId'>>
export type Changes =
  | { completed: boolean; deleted?: never; title?: never; body?: never; starred?: never }
  | { deleted: boolean; completed?: never; title?: never; body?: never; starred?: never }
  | { abandoned: boolean; completed?: never; deleted?: never; title?: never; body?: never; starred?: never }
  | (Edits & { completed?: never; deleted?: never; abandoned?: never })

export class ApiError extends Error {
  status: number

  constructor(status: number, message: string) {
    super(message)
    this.status = status
  }
}

function isRecord(value: unknown): value is Record<string, unknown> {
  return value !== null && typeof value === 'object'
}

function isTask(value: unknown): value is Task {
  return isRecord(value) && typeof value.id === 'string' && !!value.id &&
    typeof value.revision === 'string' && !!value.revision &&
    typeof value.listId === 'string' && typeof value.title === 'string' &&
    typeof value.body === 'string' && typeof value.completed === 'boolean' &&
    typeof value.starred === 'boolean' && typeof value.desktopOpen === 'boolean'
}

function isList(value: unknown): value is TaskList {
  return isRecord(value) && typeof value.id === 'string' && typeof value.name === 'string'
}

function isSettings(value: unknown): value is AppSettings {
  return isRecord(value) && typeof value.autostart === 'boolean' && typeof value.autostartWritable === 'boolean'
}

function isFolder(value: unknown): value is Folder {
  return isRecord(value) && typeof value.id === 'string' && typeof value.name === 'string' &&
    typeof value.revision === 'string'
}

function isSection(value: unknown): value is Section {
  return isRecord(value) && typeof value.id === 'string' && typeof value.listId === 'string' &&
    typeof value.name === 'string' && typeof value.revision === 'string'
}

function invalidResponse() {
  return new ApiError(0, '无法读取本机数据，请从托盘重新打开麒麟清单。')
}

function readSnapshot(result: Record<string, unknown>): Snapshot {
  const { tasks, lists, folders, sections, inboxId } = result
  if (!Array.isArray(tasks) || !tasks.every(isTask) || !Array.isArray(lists) || !lists.every(isList) ||
      !Array.isArray(folders) || !folders.every(isFolder) || !Array.isArray(sections) || !sections.every(isSection) ||
      typeof inboxId !== 'string') throw invalidResponse()
  return { tasks, lists, folders, sections, inboxId }
}

export function createApi(token: string) {
  async function request(method: string, path: string, data?: object) {
    if (!token) throw new ApiError(401, '请从托盘打开麒麟清单。')
    const controller = new AbortController()
    const timer = setTimeout(() => controller.abort(), 12000)
    try {
      const headers = new Headers({ Authorization: `Bearer ${token}`, Accept: 'application/json' })
      if (data) headers.set('Content-Type', 'application/json')
      const response = await fetch(`/api/v1/${path}`, {
        method, headers, body: data ? JSON.stringify(data) : undefined,
        mode: 'same-origin', credentials: 'omit', redirect: 'error', cache: 'no-store',
        referrerPolicy: 'same-origin', signal: controller.signal,
      })
      const result: unknown = await response.json().catch(() => null)
      if (!response.ok) {
        const message = isRecord(result) && typeof result.error === 'string' && result.error
        throw new ApiError(response.status, message || '本机程序未能完成操作，请重试。')
      }
      if (!isRecord(result)) throw invalidResponse()
      return result
    } catch (error) {
      if (error instanceof ApiError) throw error
      throw new ApiError(0, '连接失败，请确认麒麟清单仍在运行。')
    } finally {
      clearTimeout(timer)
    }
  }

  async function write(method: string, path: string, data: object, expectedId?: string) {
    const { task } = await request(method, path, data)
    if (!isTask(task) || (expectedId && task.id !== expectedId)) throw invalidResponse()
    return task
  }

  return {
    async snapshot(): Promise<Snapshot> {
      return readSnapshot(await request('GET', 'tasks'))
    },
    create(title: string, listId?: string, parentId?: string, allDayDate?: string, sectionId?: string) {
      return write('POST', 'tasks', parentId ? { title, parentId } : { title, listId, allDayDate, sectionId })
    },
    patch(task: Task, changes: Changes) {
      return write('PATCH', `tasks/${encodeURIComponent(task.id)}`, {
        revision: task.revision, ...changes,
      }, task.id)
    },
    checklist({ id, revision }: Task, action: { text: string } | { id: string; done?: boolean }) {
      const path = `tasks/${encodeURIComponent(id)}/checklist`
      if ('text' in action) return write('POST', path, { revision, text: action.text }, id)
      const item = `${path}/${encodeURIComponent(action.id)}`
      return action.done === undefined ? write('DELETE', item, { revision }, id)
        : write('PATCH', item, { revision, done: action.done }, id)
    },
    addReminder(id: string, triggerAtUtcMs: number) {
      return write('POST', `tasks/${encodeURIComponent(id)}/reminders`, { triggerAtUtcMs }, id)
    },
    removeReminder(id: string, reminderId: string) {
      return write('DELETE', `tasks/${encodeURIComponent(id)}/reminders/${encodeURIComponent(reminderId)}`, {}, id)
    },
    setDesktop(id: string, open: boolean) {
      return write('PUT', `tasks/${encodeURIComponent(id)}/desktop-note`, { open }, id)
    },
    async settings(): Promise<AppSettings> {
      const { settings } = await request('GET', 'settings')
      if (!isSettings(settings)) throw invalidResponse()
      return settings
    },
    async setAutostart(autostart: boolean): Promise<AppSettings> {
      const { settings } = await request('PUT', 'settings', { autostart })
      if (!isSettings(settings)) throw invalidResponse()
      return settings
    },
    async drop(id: string, orderedIds: string[], targetSection: string): Promise<Snapshot> {
      return readSnapshot(await request('POST', `tasks/${encodeURIComponent(id)}/drop`, {
        orderedIds, targetSection, adjustDate: false, adjustPinned: false,
      }))
    },
    async createList(name: string, kind: Kind, appearance: { folderId?: string; icon?: string; color?: string } = {}) {
      const { list } = await request('POST', 'lists', { name, kind, ...appearance })
      if (!isList(list)) throw invalidResponse()
      return list
    },
    async updateList(current: TaskList, changes: { name?: string; icon?: string; color?: string; folderId?: string } |
                                                { archived: boolean }) {
      const { list } = await request('PATCH', `lists/${encodeURIComponent(current.id)}`, {
        revision: current.revision, ...changes,
      })
      if (!isList(list) || list.id !== current.id) throw invalidResponse()
      return list
    },
    async createFolder(name: string, icon: string) {
      const { folder } = await request('POST', 'folders', { name, icon })
      if (!isFolder(folder)) throw invalidResponse()
      return folder
    },
    async updateFolder(current: Folder, changes: { name?: string; icon?: string }) {
      const { folder } = await request('PATCH', `folders/${encodeURIComponent(current.id)}`, {
        revision: current.revision, ...changes,
      })
      if (!isFolder(folder) || folder.id !== current.id) throw invalidResponse()
      return folder
    },
    async deleteFolder(current: Folder): Promise<Snapshot> {
      return readSnapshot(await request('DELETE', `folders/${encodeURIComponent(current.id)}`, { revision: current.revision }))
    },
    async createSection(listId: string, name: string) {
      const { section } = await request('POST', 'sections', { listId, name })
      if (!isSection(section)) throw invalidResponse()
      return section
    },
    async updateSection(current: Section, name: string) {
      const { section } = await request('PATCH', `sections/${encodeURIComponent(current.id)}`, {
        revision: current.revision, name,
      })
      if (!isSection(section) || section.id !== current.id) throw invalidResponse()
      return section
    },
    async deleteSection(current: Section): Promise<Snapshot> {
      return readSnapshot(await request('DELETE', `sections/${encodeURIComponent(current.id)}`, { revision: current.revision }))
    },
  }
}
