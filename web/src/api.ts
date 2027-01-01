import { validateFilterSpec, type FilterSpec, type SavedFilter } from './filters.ts'

type Kind = 'task' | 'note'

export interface Attachment {
  id: string
  originalName: string
  mime: string
  size: number
  isImage: boolean
  localState: 'available' | 'missing' | 'corrupt'
  createdAtUtcMs: number
  sortOrder: number
}

export interface Task {
  id: string
  title: string
  body: string
  completed: boolean
  revision: string
  listId: string
  desktopOpen: boolean
  starred: boolean
  pinnedOrder?: number
  pinnedAtUtcMs?: number | null
  kind?: Kind
  status?: 'active' | 'completed' | 'abandoned'
  deleted?: boolean
  parentId?: string | null
  sectionId?: string | null
  sortOrder?: number
  priority?: number
  allDayDate?: string | null
  allDayEndDate?: string | null
  effectiveDate?: string | null
  createdAtUtcMs?: number
  updatedAtUtcMs?: number
  completedAtUtcMs?: number | null
  startAtUtcMs?: number | null
  dueAtUtcMs?: number | null
  reminders?: { id: string; triggerAtUtcMs: number; delivered: boolean }[]
  attachments: Attachment[]
  checklist?: { id: string; text: string; done: boolean }[]
  tags?: string[]
  recurrence?: string
  recurrenceCycle?: number
  continuousReminder?: boolean
}

export interface ReminderDraft {
  id?: string
  triggerAtUtcMs: number
}

export interface CreateSchedule {
  allDayDate?: string | null
  allDayEndDate?: string | null
  startAtUtcMs?: number | null
  dueAtUtcMs?: number | null
  recurrence?: string
  reminderAtUtcMs?: number | null
  reminders?: number[]
  continuousReminder?: boolean
}

export interface TaskList {
  id: string
  name: string
  revision?: string
  folderId?: string | null
  icon?: string
  color?: string
  sortOrder?: number
  archived?: boolean
  pinned?: boolean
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
  filters: SavedFilter[]
  inboxId: string
  dropVersion?: string
}

// Only list and board exist. A legacy active `timeline` (or any unknown mode) reads as `list`
// and inherits the list view's own order/group; the stored raw preference is never rewritten by a read.
export type ViewMode = 'list' | 'board'
export type ViewOrder = 'default' | 'date' | 'priority' | 'created' | 'title'
export type ViewGroup = 'default' | 'none' | 'list' | 'section' | 'date' | 'priority'
export interface ViewPreference {
  mode?: ViewMode
  views?: Partial<Record<ViewMode, { order?: ViewOrder; group?: ViewGroup }>>
}
export interface DropIntent {
  targetId?: string
  placement: 'before' | 'after' | 'inside' | 'section'
  mode: 'manual' | 'siblings' | 'pinned'
  listId?: string
  sectionId?: string
  version: string
}

export type AvatarChoice = 'custom' | 'black' | 'white' | 'cinnabar' | 'transparent'

export interface AppSettings {
  autostart: boolean
  autostartWritable: boolean
  showCompleted: boolean
  showDetails: boolean
  sidebarHidden: boolean
  calendarWeeks: number
  avatarChoice: AvatarChoice
}

export type DisplayPreferences = Partial<Pick<AppSettings, 'showCompleted' | 'showDetails' | 'sidebarHidden' | 'calendarWeeks'>>
export type WorkspaceWidths = { sidebar: number; detail: number }
export type UpdateHandoff = {
  phase: 'idle' | 'saving' | 'committing' | 'failed'
  handshakeId: string
  acknowledged: boolean
  message: string
}

// Completion and deletion are independent TaskStore commands, never full-record updates.
export type Edits = Partial<Pick<Task, 'title' | 'body' | 'starred' | 'priority' | 'listId' | 'allDayDate' | 'allDayEndDate' |
  'startAtUtcMs' | 'dueAtUtcMs' | 'tags' | 'recurrence' | 'sectionId' | 'continuousReminder'>> &
  { clearPrimaryReminder?: boolean; reminders?: ReminderDraft[] }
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

function isAttachment(value: unknown): value is Attachment {
  return isRecord(value) && typeof value.id === 'string' && !!value.id &&
    typeof value.originalName === 'string' && !!value.originalName && typeof value.mime === 'string' &&
    typeof value.size === 'number' && Number.isSafeInteger(value.size) && value.size > 0 && value.size <= 2 * 1024 * 1024 &&
    typeof value.isImage === 'boolean' && ['available', 'missing', 'corrupt'].includes(String(value.localState)) &&
    typeof value.createdAtUtcMs === 'number' && Number.isSafeInteger(value.createdAtUtcMs) && value.createdAtUtcMs >= 0 &&
    typeof value.sortOrder === 'number' && Number.isInteger(value.sortOrder) && value.sortOrder >= 0
}

function isTask(value: unknown): value is Task {
  return isRecord(value) && typeof value.id === 'string' && !!value.id &&
    typeof value.revision === 'string' && !!value.revision &&
    typeof value.listId === 'string' && typeof value.title === 'string' &&
    typeof value.body === 'string' && typeof value.completed === 'boolean' &&
    typeof value.starred === 'boolean' && typeof value.desktopOpen === 'boolean' &&
    Array.isArray(value.attachments) && value.attachments.every(isAttachment)
}

function isList(value: unknown): value is TaskList {
  return isRecord(value) && typeof value.id === 'string' && typeof value.name === 'string'
}

function isSettings(value: unknown): value is AppSettings {
  return isRecord(value) && typeof value.autostart === 'boolean' && typeof value.autostartWritable === 'boolean' &&
    typeof value.showCompleted === 'boolean' && typeof value.showDetails === 'boolean' && typeof value.sidebarHidden === 'boolean' &&
    typeof value.calendarWeeks === 'number' && Number.isInteger(value.calendarWeeks) && value.calendarWeeks >= 4 && value.calendarWeeks <= 6 &&
    ['custom', 'black', 'white', 'cinnabar', 'transparent'].includes(String(value.avatarChoice))
}

function isFolder(value: unknown): value is Folder {
  return isRecord(value) && typeof value.id === 'string' && typeof value.name === 'string' &&
    typeof value.revision === 'string'
}

function isSection(value: unknown): value is Section {
  return isRecord(value) && typeof value.id === 'string' && typeof value.listId === 'string' &&
    typeof value.name === 'string' && typeof value.revision === 'string'
}

function readFilter(value: unknown): SavedFilter | null {
  if (!isRecord(value) || typeof value.id !== 'string' || !value.id || typeof value.name !== 'string' ||
      typeof value.revision !== 'string' || !value.revision || typeof value.sortOrder !== 'number' ||
      !Number.isInteger(value.sortOrder) || value.sortOrder < 0)
    return null
  const parsed = validateFilterSpec(value.spec)
  return parsed.ok ? { id: value.id, name: value.name, revision: value.revision, sortOrder: value.sortOrder, spec: parsed.spec } : null
}

// Read-time fallback for preferences written before the timeline view was removed: a `timeline`
// or unknown active mode reads as `list`, and only the surviving list/board option sets are kept.
function readViewPreference(value: unknown): ViewPreference {
  const record = isRecord(value) ? value : {}
  const raw = isRecord(record.views) ? record.views : {}
  const views: NonNullable<ViewPreference['views']> = {}
  for (const view of ['list', 'board'] as const)
    if (isRecord(raw[view])) views[view] = raw[view] as { order?: ViewOrder; group?: ViewGroup }
  return { mode: record.mode === 'board' ? 'board' : 'list', ...(Object.keys(views).length ? { views } : {}) }
}

function invalidResponse() {
  return new ApiError(0, '无法读取本机数据，请从托盘重新打开应用。')
}

function readSnapshot(result: Record<string, unknown>): Snapshot {
  const { tasks, lists, folders, sections, inboxId, dropVersion } = result
  const filters = Array.isArray(result.filters) ? result.filters.map(readFilter) : null
  if (!Array.isArray(tasks) || !tasks.every(isTask) || !Array.isArray(lists) || !lists.every(isList) ||
      !Array.isArray(folders) || !folders.every(isFolder) || !Array.isArray(sections) || !sections.every(isSection) ||
      !filters || filters.some(filter => !filter) || typeof inboxId !== 'string') throw invalidResponse()
  if (dropVersion !== undefined && (typeof dropVersion !== 'string' || !/^[1-9][0-9]*$/.test(dropVersion))) throw invalidResponse()
  return { tasks, lists, folders, sections, filters: filters as SavedFilter[], inboxId, dropVersion }
}

function encodedFileName(name: string) {
  const bytes = new TextEncoder().encode(name)
  let binary = ''
  for (let index = 0; index < bytes.length; ++index) binary += String.fromCharCode(bytes[index])
  return btoa(binary)
}

export function createApi(token: string) {
  async function send<T>(method: string, path: string, decode: (response: Response) => Promise<T>, data?: object | Blob,
                         options: { binary?: boolean; keepalive?: boolean; headers?: Record<string, string> } = {}) {
    if (!token) throw new ApiError(401, '请从托盘打开麒麟备忘录。')
    const controller = new AbortController()
    const timer = setTimeout(() => controller.abort(), 12000)
    try {
      const headers = new Headers({ Authorization: `Bearer ${token}`, Accept: 'application/json', ...options.headers })
      if (data && !headers.has('Content-Type')) headers.set('Content-Type', options.binary ? 'application/octet-stream' : 'application/json')
      const response = await fetch(`/api/v1/${path}`, {
        method, headers, body: data ? (options.binary ? data as Blob : JSON.stringify(data)) : undefined,
        mode: 'same-origin', credentials: 'omit', redirect: 'error', cache: 'no-store',
        referrerPolicy: 'same-origin', signal: controller.signal, keepalive: options.keepalive,
      })
      if (!response.ok) {
        const result: unknown = await response.json().catch(() => null)
        const message = isRecord(result) && typeof result.error === 'string' && result.error
        throw new ApiError(response.status, message || '本机程序未能完成操作，请重试。')
      }
      return await decode(response)
    } catch (error) {
      if (error instanceof ApiError) throw error
      throw new ApiError(0, '连接失败，请确认麒麟备忘录仍在运行。')
    } finally {
      clearTimeout(timer)
    }
  }

  function request(method: string, path: string, data?: object | Blob,
                   options?: { binary?: boolean; keepalive?: boolean; headers?: Record<string, string> }) {
    return send(method, path, async response => {
      const result: unknown = await response.json().catch(() => null)
      if (!isRecord(result)) throw invalidResponse()
      return result
    }, data, options)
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
    create(title: string, listId?: string, parentId?: string, allDayDate?: string, sectionId?: string,
           schedule?: CreateSchedule, kind: Kind = 'task') {
      const { reminders, reminderAtUtcMs, ...fields } = schedule || {}
      return write('POST', 'tasks', parentId ? { title, parentId } : {
        title, listId, sectionId,
        ...(kind === 'note' ? { kind } : {
          ...fields,
          ...(reminders !== undefined ? { reminders } : reminderAtUtcMs !== undefined ? { reminderAtUtcMs } : {}),
          allDayDate: schedule?.allDayDate === undefined ? allDayDate : schedule.allDayDate,
        }),
      })
    },
    patch(task: Task, changes: Changes) {
      return write('PATCH', `tasks/${encodeURIComponent(task.id)}`, {
        revision: task.revision, ...changes,
      }, task.id)
    },
    duplicate(task: Task) {
      return write('POST', `tasks/${encodeURIComponent(task.id)}/duplicate`, { revision: task.revision })
    },
    convert(task: Task, kind: Kind) {
      return write('POST', `tasks/${encodeURIComponent(task.id)}/convert`, { revision: task.revision, kind }, task.id)
    },
    checklist({ id, revision }: Task, action: { text: string } | { id: string; done?: boolean; text?: string }) {
      const path = `tasks/${encodeURIComponent(id)}/checklist`
      if (!('id' in action)) return write('POST', path, { revision, text: action.text }, id)
      const item = `${path}/${encodeURIComponent(action.id)}`
      if (action.text !== undefined) return write('PATCH', item, { revision, text: action.text }, id)
      return action.done === undefined ? write('DELETE', item, { revision }, id)
        : write('PATCH', item, { revision, done: action.done }, id)
    },
    async uploadAttachment(current: Task, file: File) {
      const { task } = await request('POST', `tasks/${encodeURIComponent(current.id)}/attachments`, file, {
        binary: true,
        headers: { 'X-KylinMemo-File-Name': encodedFileName(file.name), 'X-KylinMemo-Revision': current.revision },
      })
      if (!isTask(task) || task.id !== current.id || !Array.isArray(task.attachments)) throw invalidResponse()
      return task
    },
    async openAttachment(current: Task, attachmentId: string) {
      const { ok } = await request('POST', `tasks/${encodeURIComponent(current.id)}/attachments/${encodeURIComponent(attachmentId)}/open`, {
        revision: current.revision,
      })
      if (ok !== true) throw invalidResponse()
      return true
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
    async setDisplayPreferences(changes: DisplayPreferences): Promise<AppSettings> {
      const { settings } = await request('PUT', 'settings', changes)
      if (!isSettings(settings)) throw invalidResponse()
      return settings
    },
    async setAvatarChoice(avatarChoice: AvatarChoice): Promise<AppSettings> {
      const { settings } = await request('PUT', 'settings', { avatarChoice })
      if (!isSettings(settings)) throw invalidResponse()
      return settings
    },
    async updateHandoff(action: 'poll' | 'ack', body: { clientId: string; dirty?: boolean; handshakeId?: string; ok?: boolean; message?: string }): Promise<UpdateHandoff> {
      const { phase, handshakeId, acknowledged, message } = await request('POST', `update/handshake/${action}`, body)
      if ((phase !== 'idle' && phase !== 'saving' && phase !== 'committing' && phase !== 'failed') ||
          typeof handshakeId !== 'string' || (handshakeId && !/^[a-f0-9]{32}$/.test(handshakeId)) ||
          (phase !== 'idle' && !handshakeId) || typeof acknowledged !== 'boolean' || typeof message !== 'string') throw invalidResponse()
      return { phase, handshakeId, acknowledged, message }
    },
    leaveUpdateHandoff(clientId: string, dirty: boolean) {
      // A dirty page never unregisters itself, even if the last periodic poll was clean.
      return request('POST', `update/handshake/${dirty ? 'poll' : 'leave'}`, { clientId, dirty }, { keepalive: true })
    },
    async brandProfile() {
      const { displayName, logoPng } = await request('GET', 'profile/brand')
      if (typeof displayName !== 'string' || !displayName.trim() || displayName.length > 80 ||
          typeof logoPng !== 'string' || logoPng.length > 30000) throw invalidResponse()
      return { displayName, logoPng }
    },
    avatar() {
      return send('GET', 'profile/avatar', async response => {
        if (response.status === 204) return null
        if (response.headers.get('Content-Type') !== 'image/png') throw invalidResponse()
        const image = await response.blob()
        if (!image.size || image.size > 512 * 1024) throw invalidResponse()
        return image
      }, undefined, { headers: { Accept: 'image/png' } })
    },
    async setAvatar(file: File | null) {
      const { ok } = file
        ? await request('PUT', 'profile/avatar', file, { binary: true, headers: { 'Content-Type': file.type } })
        : await request('DELETE', 'profile/avatar')
      if (ok !== true) throw invalidResponse()
    },
    async workspaceWidths(changes?: Partial<WorkspaceWidths>): Promise<WorkspaceWidths> {
      const { sidebar, detail } = await request(changes ? 'PUT' : 'GET', 'workspace-widths', changes)
      if (typeof sidebar !== 'number' || !Number.isInteger(sidebar) || (sidebar !== 0 && (sidebar < 180 || sidebar > 420)) ||
          typeof detail !== 'number' || !Number.isInteger(detail) || (detail !== 0 && (detail < 326 || detail > 640))) throw invalidResponse()
      return { sidebar, detail }
    },
    async viewPreferences(): Promise<Record<string, ViewPreference>> {
      const { preferences } = await request('GET', 'view-preferences')
      if (!isRecord(preferences)) throw invalidResponse()
      const result: Record<string, ViewPreference> = {}
      for (const [scope, value] of Object.entries(preferences)) result[scope] = readViewPreference(value)
      return result
    },
    async saveViewPreference(scope: string, view: ViewMode, changes: { mode?: ViewMode; order?: ViewOrder; group?: ViewGroup }) {
      await request('PUT', 'view-preferences', { scope, view, ...changes })
    },
    async dropTaskIntent(id: string, intent: DropIntent): Promise<Snapshot> {
      return readSnapshot(await request('POST', `tasks/${encodeURIComponent(id)}/drop`, intent))
    },
    async postpone(ids: string[]): Promise<Snapshot> {
      return readSnapshot(await request('POST', 'postpone', { ids }))
    },
    async statistics(title: string, body: string, checklist: string[]) {
      const { words, characters } = await request('POST', 'statistics', { title, body, checklist })
      if (typeof words !== 'number' || !Number.isSafeInteger(words) || words < 0 ||
          typeof characters !== 'number' || !Number.isSafeInteger(characters) || characters < 0)
        throw invalidResponse()
      return { words, characters }
    },
    async deletePermanently(current: Task): Promise<Snapshot> {
      return readSnapshot(await request('DELETE', `tasks/${encodeURIComponent(current.id)}`, { revision: current.revision }))
    },
    async createList(name: string, appearance: { folderId?: string; icon?: string; color?: string } = {}) {
      const { list } = await request('POST', 'lists', { name, ...appearance })
      if (!isList(list)) throw invalidResponse()
      return list
    },
    async updateList(current: TaskList, changes: { name?: string; icon?: string; color?: string; folderId?: string } |
                                                { archived: boolean } | { pinned: boolean }) {
      const { list } = await request('PATCH', `lists/${encodeURIComponent(current.id)}`, {
        revision: current.revision, ...changes,
      })
      if (!isList(list) || list.id !== current.id) throw invalidResponse()
      return list
    },
    async duplicateList(current: TaskList, mode: 'active' | 'all-preserve' | 'all-reset') {
      const { list, snapshot } = await request('POST', `lists/${encodeURIComponent(current.id)}/duplicate`, {
        revision: current.revision, mode,
      })
      if (!isList(list) || !isRecord(snapshot)) throw invalidResponse()
      return { list, snapshot: readSnapshot(snapshot) }
    },
    async deleteList(current: TaskList): Promise<Snapshot> {
      return readSnapshot(await request('DELETE', `lists/${encodeURIComponent(current.id)}`, { revision: current.revision }))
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
    async createFilter(name: string, spec: FilterSpec) {
      const { filter } = await request('POST', 'filters', { name, spec })
      const saved = readFilter(filter)
      if (!saved) throw invalidResponse()
      return saved
    },
    async updateFilter(current: SavedFilter, changes: { name?: string; spec?: FilterSpec }) {
      const { filter } = await request('PATCH', `filters/${encodeURIComponent(current.id)}`, { revision: current.revision, ...changes })
      const saved = readFilter(filter)
      if (!saved || saved.id !== current.id) throw invalidResponse()
      return saved
    },
    async deleteFilter(current: SavedFilter): Promise<Snapshot> {
      return readSnapshot(await request('DELETE', `filters/${encodeURIComponent(current.id)}`, { revision: current.revision }))
    },
  }
}
