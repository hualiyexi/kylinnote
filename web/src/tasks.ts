import { computed, ref, shallowRef } from 'vue'
import { defineStore } from 'pinia'
import { ApiError, createApi, type AppSettings, type Attachment, type AvatarChoice, type Changes, type CreateSchedule, type DisplayPreferences, type Folder, type Section, type Snapshot, type Task, type TaskList, type DropIntent, type ViewPreference, type ViewMode, type ViewGroup, type ViewOrder } from './api.ts'
import { localTime, matches, matchesSearch, scopeDate, shortDate, taskGroups, viewCounts, viewNames, emptySearchFilters, type Order, type Scope } from './views.ts'
import { builtinSpec, matchesFilter, type FilterSpec, type SavedFilter } from './filters.ts'
import { sameTags } from './tags.ts'
import { useLocalProfile } from './profile.ts'

interface Draft {
  base: Task
  title: string
  body: string
  tags?: string[]
}

interface UndoAction {
  id: string
  message: string
  changes: Changes
}

function reverseStatus(changes: Changes): { message: string; changes: Changes } | null {
  if ('completed' in changes) return changes.completed
    ? { message: '任务已完成', changes: { completed: false } } : null
  if ('abandoned' in changes) return changes.abandoned
    ? { message: '任务已放弃', changes: { abandoned: false } } : null
  if ('deleted' in changes) return changes.deleted
    ? { message: '已移到回收站', changes: { deleted: false } } : null
  return null
}

function sameRevisions<T extends { id: string; revision?: string }>(before: T[], after: T[]) {
  if (before.length !== after.length) return false
  const revisions = new Map(before.map(item => [item.id, item.revision]))
  return after.every(item => revisions.has(item.id) && revisions.get(item.id) === item.revision)
}

export const useTasks = defineStore('tasks', () => {
  // Keep the credential out of Pinia state, devtools and error messages.
  let api = createApi('')
  const profile = useLocalProfile(() => api)
  let launchId = ''
  let generation = 0
  const data = shallowRef<Snapshot>({ tasks: [], lists: [], folders: [], sections: [], filters: [], inboxId: '' })
  let fullSnapshot: Snapshot | undefined
  function applySnapshot(snapshot: Snapshot) {
    fullSnapshot = snapshot
    data.value = snapshot
  }
  const ready = ref(false)
  const loading = ref(false)
  const expired = ref(false)
  const loadError = ref('')
  const commandError = ref('')
  const saveError = ref('')
  const writing = ref<'' | 'edit' | 'command'>('')
  const today = ref(localTime(Date.now()).date)
  const scope = ref<Scope>('all')
  const query = ref('')
  const searchFilters = ref(emptySearchFilters())
  const showCompleted = ref(false)
  const calendarWeeks = ref(5)
  const calendarListIds = ref<string[]>([])
  const calendarTags = ref<string[]>([])
  const calendarFilterId = ref('')
  const showBody = ref(false)
  const draft = ref<Draft | null>(null)
  const detailInputs = ref<{ check: string; child: string; tag: string | null }>({ check: '', child: '', tag: null })
  const conflict = ref(false)
  const composing = ref(false)
  const settings = ref<AppSettings | null>(null)
  const undo = ref<UndoAction | null>(null)
  const notice = ref('')
  const lists = computed(() => new Map(data.value.lists.map(list => [list.id, list])))
  const folders = computed(() => new Map(data.value.folders.map(folder => [folder.id, folder])))
  const sections = computed(() => new Map(data.value.sections.map(section => [section.id, section])))
  const tasks = computed(() => new Map(data.value.tasks.map(task => [task.id, task])))
  function searchListTargets(query: string) {
    const needle = query.trim().toLowerCase()
    return data.value.lists.filter(list => {
      if (list.archived) return false
      const folder = list.folderId ? folders.value.get(list.folderId)?.name || '' : ''
      return `${list.name}\n${folder}`.toLowerCase().includes(needle)
    }).sort((a, b) => a.name.localeCompare(b.name, 'zh-CN'))
  }
  const list = computed(() => scope.value.startsWith('list:') ? lists.value.get(scope.value.slice(5)) : undefined)
  const folder = computed(() => scope.value.startsWith('folder:') ? folders.value.get(scope.value.slice(7)) : undefined)
  const creationList = computed(() => {
    if (folder.value) {
      return data.value.lists.filter(item => !item.archived && item.folderId === folder.value?.id)
        .sort((a, b) => (a.sortOrder || 0) - (b.sortOrder || 0) || a.name.localeCompare(b.name, 'zh-CN'))[0]
    }
    return list.value || lists.value.get(data.value.inboxId)
  })
  const heading = computed(() => {
    if (scope.value.startsWith('day:')) return shortDate(scope.value.slice(4))
    return list.value?.name || folder.value?.name || viewNames[scope.value as keyof typeof viewNames] || '清单'
  })
  const counts = computed(() => viewCounts(data.value, lists.value, today.value))
  const visible = computed(() => data.value.tasks.filter(task => scope.value === 'search'
    ? matchesSearch(task, lists.value, today.value, query.value, searchFilters.value)
    : matches(task, scope.value, lists.value, today.value, showCompleted.value, query.value,
  )))
  const calendarTasks = computed(() => data.value.tasks.filter(task =>
    matches(task, 'all', lists.value, today.value, showCompleted.value)))
  const selectedCalendarSpec = computed<FilterSpec | null>(() => {
    if (calendarFilterId.value === 'builtin:notes') return builtinSpec('notes')
    if (calendarFilterId.value === 'builtin:overdue') return builtinSpec('overdue')
    return data.value.filters.find(filter => filter.id === calendarFilterId.value)?.spec || null
  })
  const calendarViewTasks = computed(() => {
    let result = calendarTasks.value
    if (calendarListIds.value.length) result = result.filter(task => calendarListIds.value.includes(task.listId))
    if (calendarTags.value.length) {
      const wanted = calendarTags.value.map(tag => tag.toLowerCase())
      result = result.filter(task => (task.tags || []).some(tag => wanted.includes(tag.toLowerCase())))
    }
    const spec = selectedCalendarSpec.value
    if (spec) result = result.filter(task => matchesFilter(task, spec, lists.value, today.value))
    return result
  })
  const calendarFilterCounts = computed(() => {
    const counts = new Map<string, number>()
    for (const [id, spec] of [['builtin:notes', builtinSpec('notes')], ['builtin:overdue', builtinSpec('overdue')]] as const)
      counts.set(id, calendarTasks.value.filter(task => matchesFilter(task, spec, lists.value, today.value)).length)
    for (const filter of data.value.filters)
      counts.set(filter.id, calendarTasks.value.filter(task => matchesFilter(task, filter.spec, lists.value, today.value)).length)
    return counts
  })
  const calendarTagCounts = computed(() => {
    const counts = new Map<string, number>()
    for (const task of calendarTasks.value) for (const tag of task.tags || []) counts.set(tag, (counts.get(tag) || 0) + 1)
    return counts
  })
  const viewPreferences = shallowRef<Record<string, ViewPreference>>({})
  const searchOptions = ref<{ order?: ViewOrder; group?: ViewGroup }>({})
  const viewScope = computed(() => scope.value.startsWith('day:') ? 'day' : scope.value)
  // Only list/board exist. A legacy `timeline` or unknown stored mode reads as list and takes the
  // list view's own order/group below; nothing here writes the stored preference back.
  const viewMode = computed<ViewMode>(() => scope.value === 'search' || viewPreferences.value[viewScope.value]?.mode !== 'board' ? 'list' : 'board')
  const viewOptions = computed(() => scope.value === 'search' ? searchOptions.value : viewPreferences.value[viewScope.value]?.views?.[viewMode.value])
  const order = computed<Order>(() => viewOptions.value?.order || 'default')
  const group = computed<ViewGroup>(() => viewOptions.value?.group || 'default')
  const dropVersion = computed(() => data.value.dropVersion || '')
  const groups = computed(() => taskGroups(visible.value, scope.value, lists.value, today.value, order.value,
    sections.value, data.value.tasks, group.value))
  const current = computed(() => draft.value ? tasks.value.get(draft.value.base.id) : undefined)
  const dirty = computed(() => !!draft.value && (draft.value.title !== draft.value.base.title ||
    draft.value.body !== draft.value.base.body ||
    !!draft.value.tags && !sameTags(draft.value.tags, draft.value.base.tags || [])))
  const hasInputDraft = computed(() => !!(detailInputs.value.check.trim() || detailInputs.value.child.trim()) ||
    detailInputs.value.tag !== null)

  function isActive(task: Task) {
    return task.kind !== 'note' && !task.deleted && !task.completed && task.status !== 'abandoned' &&
      !lists.value.get(task.listId)?.archived
  }

  function begin(task?: Task) {
    if (draft.value?.base.id !== task?.id) detailInputs.value = { check: '', child: '', tag: null }
    draft.value = task ? { base: task, title: task.title, body: task.body } : null
    saveError.value = ''
    conflict.value = false
    composing.value = false
  }

  function reconcile() {
    if (!draft.value) return
    const last = current.value
    if (last && last.revision === draft.value.base.revision &&
        last.title === draft.value.base.title && last.body === draft.value.base.body) return
    if (dirty.value || composing.value || conflict.value || hasInputDraft.value) conflict.value = true
    else begin(last)
  }

  function failure(error: unknown) {
    if (error instanceof ApiError) {
      if (error.status === 401 || error.status === 403) {
        expired.value = true
        return '连接已失效，请从托盘重新打开应用。'
      }
      return error.message
    }
    return '未能完成操作，请重试。'
  }

  async function refresh(force = false) {
    if (expired.value || writing.value || (loading.value && !force)) return false
    const ticket = ++generation
    loading.value = true
    try {
      const snapshot = await api.snapshot()
      if (ticket !== generation) return false
      applySnapshot(snapshot)
      const validLists = new Set(snapshot.lists.map(list => list.id))
      calendarListIds.value = calendarListIds.value.filter(id => validLists.has(id))
      if (calendarFilterId.value && !calendarFilterId.value.startsWith('builtin:') && !snapshot.filters.some(filter => filter.id === calendarFilterId.value)) calendarFilterId.value = ''
      today.value = localTime(Date.now()).date
      ready.value = true
      loadError.value = ''
      reconcile()
      if (scope.value.startsWith('list:') && !list.value && !dirty.value) scope.value = 'all'
      if (scope.value.startsWith('folder:') && !folder.value && !dirty.value) scope.value = 'all'
      if (launchId) {
        const task = tasks.value.get(launchId)
        launchId = ''
        if (task) {
          scope.value = task.deleted ? 'trash' : task.completed ? 'completed' :
            task.status === 'abandoned' ? 'abandoned' :
            lists.value.has(task.listId) ? `list:${task.listId}` : 'all'
          begin(task)
        } else commandError.value = '找不到要打开的任务，可能已被删除。'
      }
      return true
    } catch (error) {
      if (ticket === generation) loadError.value = failure(error)
      return false
    } finally {
      if (ticket === generation) loading.value = false
    }
  }

  async function start(token: string, taskId = '') {
    const client = api = createApi(token)
    launchId = taskId
    const initial = refresh()
    const preferences = client.viewPreferences().then(saved => {
      if (api === client) viewPreferences.value = saved
    }).catch(error => {
      if (api === client && !(error instanceof ApiError && error.status === 404)) commandError.value = failure(error)
    })
    const [result] = await Promise.all([initial, preferences])
    return result
  }

  let preferenceWrite = Promise.resolve(true)
  function saveViewPreference(changes: { mode?: ViewMode; order?: ViewOrder; group?: ViewGroup }) {
    const client = api
    const key = viewScope.value
    const view = viewMode.value
    if (expired.value) return Promise.resolve(false)
    if (key === 'search') {
      if (changes.mode) return Promise.resolve(false)
      searchOptions.value = { ...searchOptions.value, ...changes }
      return Promise.resolve(true)
    }
    preferenceWrite = preferenceWrite.then(async () => {
      if (api !== client) return false
      try {
        await client.saveViewPreference(key, view, changes)
        if (api !== client) return false
        const preference = viewPreferences.value[key]
        viewPreferences.value = { ...viewPreferences.value, [key]: {
          mode: changes.mode || preference?.mode,
          views: { ...preference?.views, [view]: {
            ...preference?.views?.[view],
            ...(changes.order ? { order: changes.order } : {}),
            ...(changes.group ? { group: changes.group } : {}),
          } },
        } }
        return true
      } catch (error) {
        commandError.value = failure(error)
        return false
      }
    })
    return preferenceWrite
  }
  const setViewMode = (mode: ViewMode) => saveViewPreference({ mode })
  const setOrder = (order: ViewOrder) => saveViewPreference({ order })
  const setGroup = (group: ViewGroup) => saveViewPreference({ group })

  async function write<T>(kind: 'edit' | 'command', action: () => Promise<T>) {
    if (writing.value || expired.value) return
    // A GET already in flight must not roll a newer successful write back.
    ++generation
    loading.value = false
    writing.value = kind
    const message = kind === 'edit' ? saveError : commandError
    message.value = ''
    let stale = false
    try {
      return await action()
    } catch (error) {
      message.value = failure(error)
      stale = error instanceof ApiError && (error.status === 409 || error.status === 404)
      if (stale && kind === 'edit') conflict.value = true
    } finally {
      writing.value = ''
      if (stale) void refresh()
    }
  }

  function upsert(task: Task) {
    const next = tasks.value.has(task.id)
      ? data.value.tasks.map(item => item.id === task.id ? task : item)
      : [task, ...data.value.tasks]
    data.value = { ...data.value, tasks: next }
  }

  async function flush() {
    if (writing.value || composing.value || conflict.value) return false
    const edit = draft.value
    if (!edit || !dirty.value) return true
    const { title, body, tags, base } = edit
    if (lists.value.get(base.listId)?.archived) {
      saveError.value = '清单已归档。请先复制草稿，再重新加载。'
      return false
    }
    if (!title.trim() || /[\r\n]/.test(title)) {
      saveError.value = '请输入非空的单行标题后再保存。'
      return false
    }
    const changes: Changes = {}
    if (title !== base.title) changes.title = title.trim()
    if (body !== base.body) changes.body = body
    if (tags && !sameTags(tags, base.tags || [])) changes.tags = tags
    const task = await write('edit', () => api.patch(base, changes))
    if (!task) return false
    upsert(task)
    // Keep any keystrokes made during the request on top of the returned revision.
    edit.base = task
    if (edit.title === title) edit.title = task.title
    if (edit.body === body) edit.body = task.body
    if (edit.tags === tags) edit.tags = undefined
    return !dirty.value && !composing.value
  }

  async function reloadDraft() {
    if (await refresh(true)) begin(current.value)
  }

  async function select(id?: string) {
    if (id && id === draft.value?.base.id) return true
    if (!await flush()) return false
    begin(id ? tasks.value.get(id) : undefined)
    return true
  }

  async function navigate(next: Scope) {
    if (!await select()) return false
    scope.value = next
    if (next !== 'search') {
      query.value = ''
      searchFilters.value = emptySearchFilters()
    }
    return true
  }

  function toggleCalendarList(id: string) {
    calendarListIds.value = calendarListIds.value.includes(id)
      ? calendarListIds.value.filter(item => item !== id) : [...calendarListIds.value, id]
  }

  function toggleCalendarTag(tag: string) {
    calendarTags.value = calendarTags.value.includes(tag)
      ? calendarTags.value.filter(item => item !== tag) : [...calendarTags.value, tag]
  }

  function selectCalendarFilter(id: string) {
    calendarFilterId.value = calendarFilterId.value === id ? '' : id
  }

  async function add(title: string, listId?: string, parentId?: string, date?: string, sectionId?: string,
                     schedule?: CreateSchedule, kind: 'task' | 'note' = 'task') {
    if (!title.trim() || !await flush()) return
    const day = kind === 'note' ? undefined : ((date ?? scopeDate(scope.value, today.value)) || undefined)
    const task = await write('command', () => api.create(title.trim(), listId, parentId, day,
      sectionId, kind === 'note' ? undefined : schedule, kind))
    if (!task) return
    upsert(task)
    if (parentId) {
      // The submitted inline child draft is no longer an unsaved edit. Clear it
      // before refreshing the parent's revision, while preserving any newer text.
      if (draft.value?.base.id === parentId && detailInputs.value.child.trim() === title.trim())
        detailInputs.value.child = ''
      await refresh()
    }
    if (!parentId && !visible.value.some(item => item.id === task.id)) {
      scope.value = `list:${task.listId}`
      begin()
    }
    return task
  }

  async function uploadAttachments(files: File[]) {
    if (!files.length) return 0
    if (!current.value) {
      commandError.value = '请先选择任务，再拖入或添加附件。'
      return 0
    }
    if (!await flush()) return 0
    const selected = current.value
    if (!selected || selected.deleted || lists.value.get(selected.listId)?.archived) {
      commandError.value = '回收站或已归档清单中的项目不能添加附件。'
      return 0
    }
    if (files.some(file => !file.name || file.size < 1 || file.size > 2 * 1024 * 1024)) {
      commandError.value = '每个附件必须有文件名，大小为 1 字节到 2 MiB。'
      return 0
    }
    let completed = 0
    for (const file of files) {
      const latest = tasks.value.get(selected.id)
      if (!latest) break
      const edit = draft.value?.base.id === latest.id ? draft.value : null
      const previousBase = edit?.base
      const saved = await write('command', () => api.uploadAttachment(latest, file))
      if (!saved) break
      upsert(saved)
      // Attachment imports advance the task revision. Keep every kind of local
      // input draft, while moving its base to the revision returned by Qt.
      if (edit && previousBase && draft.value === edit) {
        edit.base = saved
        if (edit.title === previousBase.title) edit.title = saved.title
        if (edit.body === previousBase.body) edit.body = saved.body
      }
      ++completed
    }
    if (completed) notice.value = `已添加 ${completed} 个附件`
    return completed
  }

  async function openAttachment(attachment: Attachment) {
    const latest = current.value
    if (!latest || !latest.attachments?.some(item => item.id === attachment.id)) {
      commandError.value = '附件所属任务已变化，请刷新后重试。'
      return false
    }
    const opened = await write('command', () => api.openAttachment(latest, attachment.id))
    if (!opened) return false
    notice.value = '已请求系统默认程序打开附件'
    return true
  }

  async function change(task: Task, changes: Changes | { desktopOpen: boolean } |
                        { addReminder: number } | { removeReminder: string } |
                        { checklist: { text: string } | { id: string; done?: boolean; text?: string } }, offerUndo = true) {
    if (!await flush()) return false
    const latest = tasks.value.get(task.id)
    if (!latest) return false
    const updated = await write('command', () => {
      if ('checklist' in changes) return api.checklist(latest, changes.checklist)
      if ('desktopOpen' in changes) return api.setDesktop(task.id, changes.desktopOpen)
      if ('addReminder' in changes) return api.addReminder(task.id, changes.addReminder)
      if ('removeReminder' in changes) return api.removeReminder(task.id, changes.removeReminder)
      return api.patch(latest, changes)
    })
    if (!updated) return false
    upsert(updated)
    if (offerUndo && ('completed' in changes || 'abandoned' in changes || 'deleted' in changes)) {
      const reverse = reverseStatus(changes)
      undo.value = reverse ? { id: latest.id, ...reverse } : null
      notice.value = ''
    }
    if (draft.value?.base.id === task.id) begin('deleted' in changes ? undefined : updated)
    // Completing a repeating task or deleting a parent may update other rows too.
    if ('completed' in changes || 'deleted' in changes) void refresh()
    return true
  }

  async function undoLast() {
    const pending = undo.value
    if (!pending) return false
    const task = tasks.value.get(pending.id)
    if (!task) {
      undo.value = null
      return false
    }
    const saved = await change(task, pending.changes, false)
    if (saved && undo.value === pending) undo.value = null
    return saved
  }

  async function dropTaskIntent(id: string, intent: DropIntent) {
    const stale = () => {
      commandError.value = '任务顺序或分组已变化，请重新拖动。'
      return false
    }
    if (!intent.version || intent.version !== dropVersion.value) return stale()
    if (!await flush()) return false
    if (intent.version !== dropVersion.value) return stale()
    if (data.value !== fullSnapshot) {
      // Single-record writes (including our own autosave) don't carry a complete
      // snapshot. Only renew the drag token if the server confirms the exact
      // revisions already presented by this browser; never rebase a stale drag.
      const shown = data.value
      if (!await refresh(true)) return false
      const latest = data.value
      if (!sameRevisions(shown.tasks, latest.tasks) || !sameRevisions(shown.lists, latest.lists) ||
          !sameRevisions(shown.sections, latest.sections)) return stale()
      intent = { ...intent, version: dropVersion.value }
    }
    const saved = await write('command', () => api.dropTaskIntent(id, intent))
    if (!saved) return false
    applySnapshot(saved)
    reconcile()
    return true
  }

  async function duplicateTask(task: Task) {
    if (!await flush()) return
    const latest = tasks.value.get(task.id)
    if (!latest) return
    const saved = await write('command', () => api.duplicate(latest))
    if (!saved) return
    upsert(saved)
    if (!visible.value.some(item => item.id === saved.id)) scope.value = `list:${saved.listId}`
    begin(saved)
    notice.value = '已创建副本'
    return saved
  }

  async function convertTask(task: Task, kind: 'task' | 'note') {
    if (!await flush()) return false
    const latest = tasks.value.get(task.id)
    if (!latest || latest.kind === kind) return false
    const saved = await write('command', () => api.convert(latest, kind))
    if (!saved) return false
    upsert(saved)
    if (!visible.value.some(item => item.id === saved.id)) scope.value = `list:${saved.listId}`
    if (draft.value?.base.id === saved.id) begin(saved)
    notice.value = '已转换'
    return true
  }

  async function setParent(task: Task, parentId: string) {
    if (!await flush() || !await refresh(true)) return false
    const latest = tasks.value.get(task.id)
    if (!latest || latest.parentId === parentId || !dropVersion.value) return false
    if (!await dropTaskIntent(latest.id, { mode: 'manual', placement: 'inside', targetId: parentId, version: dropVersion.value })) return false
    notice.value = '已关联主任务'
    return true
  }

  async function postpone(ids: string[]) {
    if (!ids.length || !await flush()) return false
    const saved = await write('command', () => api.postpone(ids))
    if (!saved) return false
    applySnapshot(saved)
    reconcile()
    undo.value = null
    notice.value = '已顺延'
    return true
  }

  async function removePermanently(task: Task) {
    if (!await flush()) return false
    const saved = await write('command', () => api.deletePermanently(task))
    if (!saved) return false
    applySnapshot(saved)
    begin()
    scope.value = 'trash'
    undo.value = null
    notice.value = '已永久删除'
    return true
  }

  async function measureText(title: string, body: string, checklist: string[]) {
    try {
      return await api.statistics(title, body, checklist)
    } catch (error) {
      commandError.value = failure(error)
      return undefined
    }
  }

  async function saveList(request: { name: string; folderId?: string; icon?: string; color?: string } |
                          { list: TaskList; changes: { name?: string; icon?: string; color?: string; folderId?: string } |
                                                { archived: boolean } }) {
    if (!await flush()) return false
    const saved = await write('command', () => 'list' in request
      ? api.updateList(request.list, request.changes)
      : api.createList(request.name, request))
    if (!saved) return false
    const next = lists.value.has(saved.id)
      ? data.value.lists.map(item => item.id === saved.id ? saved : item)
      : [...data.value.lists, saved]
    data.value = { ...data.value, lists: next }
    const previousScope = scope.value
    begin()
    const keepFolder = previousScope.startsWith('folder:') && !saved.archived && saved.folderId === previousScope.slice(7)
    scope.value = saved.archived ? 'all' : keepFolder ? previousScope : `list:${saved.id}`
    return true
  }

  async function setListPinned(list: TaskList, pinned: boolean) {
    if (!await flush()) return false
    const saved = await write('command', () => api.updateList(list, { pinned }))
    if (!saved) return false
    data.value = { ...data.value, lists: data.value.lists.map(item => item.id === saved.id ? saved : item) }
    notice.value = pinned ? '清单已置顶' : '已取消置顶'
    return true
  }

  async function duplicateList(list: TaskList, mode: 'active' | 'all-preserve' | 'all-reset') {
    if (!await flush()) return false
    const saved = await write('command', () => api.duplicateList(list, mode))
    if (!saved) return false
    applySnapshot(saved.snapshot)
    begin()
    scope.value = `list:${saved.list.id}`
    notice.value = '清单已复制'
    return true
  }

  async function saveFilter(request: { name: string; spec: FilterSpec; filter?: SavedFilter }) {
    if (!await flush()) return false
    const saved = await write('command', () => request.filter
      ? api.updateFilter(request.filter, { name: request.name, spec: request.spec })
      : api.createFilter(request.name, request.spec))
    if (!saved) return false
    const filters = data.value.filters.some(filter => filter.id === saved.id)
      ? data.value.filters.map(filter => filter.id === saved.id ? saved : filter)
      : [...data.value.filters, saved]
    data.value = { ...data.value, filters }
    notice.value = '过滤器已保存'
    return saved
  }

  async function removeFilter(filter: SavedFilter) {
    if (!await flush()) return false
    const saved = await write('command', () => api.deleteFilter(filter))
    if (!saved) return false
    applySnapshot(saved)
    if (calendarFilterId.value === filter.id) calendarFilterId.value = ''
    notice.value = '过滤器已删除'
    return true
  }

  async function removeList(list: TaskList) {
    if (!await flush()) return false
    const saved = await write('command', () => api.deleteList(list))
    if (!saved) return false
    applySnapshot(saved)
    begin()
    scope.value = 'all'
    undo.value = null
    notice.value = '清单已删除'
    return true
  }

  async function saveFolder(request: { name: string; icon: string } | { folder: Folder; changes: { name?: string; icon?: string } }) {
    if (!await flush()) return false
    const saved = await write('command', () => 'folder' in request
      ? api.updateFolder(request.folder, request.changes) : api.createFolder(request.name, request.icon))
    if (!saved) return false
    data.value = { ...data.value, folders: folders.value.has(saved.id)
      ? data.value.folders.map(item => item.id === saved.id ? saved : item) : [...data.value.folders, saved] }
    return true
  }

  async function removeFolder(folder: Folder) {
    if (!await flush()) return false
    const saved = await write('command', () => api.deleteFolder(folder))
    if (!saved) return false
    applySnapshot(saved)
    if (scope.value === `folder:${folder.id}`) scope.value = 'all'
    reconcile()
    return true
  }

  async function saveSection(listId: string, name: string, section?: Section) {
    if (!await flush()) return false
    const saved = await write('command', () => section ? api.updateSection(section, name) : api.createSection(listId, name))
    if (!saved) return false
    data.value = { ...data.value, sections: sections.value.has(saved.id)
      ? data.value.sections.map(item => item.id === saved.id ? saved : item) : [...data.value.sections, saved] }
    return true
  }

  async function removeSection(section: Section) {
    if (!await flush()) return false
    const saved = await write('command', () => api.deleteSection(section))
    if (!saved) return false
    applySnapshot(saved)
    reconcile()
    return true
  }

  function applySettings(saved: AppSettings) {
    settings.value = saved
    showCompleted.value = saved.showCompleted
    showBody.value = saved.showDetails
    calendarWeeks.value = saved.calendarWeeks
    profile.applyAvatarChoice(saved.avatarChoice)
  }

  function workspaceWidths(changes?: Parameters<typeof api.workspaceWidths>[0]) {
    return api.workspaceWidths(changes)
  }

  function updateHandoff(...args: Parameters<typeof api.updateHandoff>) {
    return api.updateHandoff(...args)
  }

  function leaveUpdateHandoff(...args: Parameters<typeof api.leaveUpdateHandoff>) {
    return api.leaveUpdateHandoff(...args)
  }

  async function loadSettings() {
    const saved = await write('command', () => api.settings())
    if (!saved) return false
    applySettings(saved)
    return true
  }

  async function changeAutostart(enabled: boolean) {
    const saved = await write('command', () => api.setAutostart(enabled))
    if (!saved) return false
    applySettings(saved)
    return true
  }

  async function changeDisplayPreferences(changes: DisplayPreferences) {
    const saved = await write('command', () => api.setDisplayPreferences(changes))
    if (!saved) return false
    applySettings(saved)
    return true
  }

  async function changeAvatarChoice(choice: AvatarChoice) {
    const saved = await profile.selectAvatarChoice(choice)
    if (!saved) return false
    applySettings(saved)
    return true
  }

  async function changeAvatar(file: File | null) {
    const ok = await profile.changeAvatar(file)
    if (ok && settings.value) settings.value = { ...settings.value, avatarChoice: 'custom' }
    return ok
  }

  return { ...profile, changeAvatar, changeAvatarChoice, data, ready, loading, expired, loadError, commandError, saveError, writing, today,
    scope, query, searchFilters, showCompleted, calendarWeeks, calendarListIds, calendarTags, calendarFilterId, showBody, draft, detailInputs, conflict, composing, settings, undo, notice, lists, folders, sections, tasks, list, folder, creationList, heading,
    counts, visible, calendarTasks, calendarViewTasks, calendarFilterCounts, calendarTagCounts, selectedCalendarSpec, groups, order, group, viewMode, setViewMode, setOrder, setGroup, dropVersion, current, dirty, hasInputDraft, isActive, searchListTargets, start, refresh, flush, reloadDraft, select, navigate,
    toggleCalendarList, toggleCalendarTag, selectCalendarFilter,
    add, uploadAttachments, openAttachment, change, undoLast, dropTaskIntent, duplicateTask, convertTask, setParent, postpone, measureText, removePermanently, saveList, setListPinned, duplicateList, removeList, saveFilter, removeFilter, saveFolder, removeFolder, saveSection, removeSection,
    loadSettings, changeAutostart, changeDisplayPreferences, workspaceWidths, updateHandoff, leaveUpdateHandoff }
})
