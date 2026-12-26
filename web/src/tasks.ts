import { computed, ref, shallowRef } from 'vue'
import { defineStore } from 'pinia'
import { ApiError, createApi, type AppSettings, type Changes, type Folder, type Section, type Snapshot, type Task, type TaskList } from './api.ts'
import { localTime, matches, scopeDate, shortDate, taskGroups, viewCounts, viewNames, type Order, type Scope } from './views.ts'

interface Draft {
  base: Task
  title: string
  body: string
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

export const useTasks = defineStore('tasks', () => {
  // Keep the credential out of Pinia state, devtools and error messages.
  let api = createApi('')
  let launchId = ''
  let generation = 0
  const data = shallowRef<Snapshot>({ tasks: [], lists: [], folders: [], sections: [], inboxId: '' })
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
  const showCompleted = ref(false)
  const showBody = ref(false)
  const draft = ref<Draft | null>(null)
  const conflict = ref(false)
  const composing = ref(false)
  const settings = ref<AppSettings | null>(null)
  const undo = ref<UndoAction | null>(null)
  const lists = computed(() => new Map(data.value.lists.map(list => [list.id, list])))
  const folders = computed(() => new Map(data.value.folders.map(folder => [folder.id, folder])))
  const sections = computed(() => new Map(data.value.sections.map(section => [section.id, section])))
  const tasks = computed(() => new Map(data.value.tasks.map(task => [task.id, task])))
  const list = computed(() => scope.value.startsWith('list:') ? lists.value.get(scope.value.slice(5)) : undefined)
  const heading = computed(() => {
    if (scope.value.startsWith('day:')) return shortDate(scope.value.slice(4))
    return list.value?.name || viewNames[scope.value as keyof typeof viewNames] || '清单'
  })
  const counts = computed(() => viewCounts(data.value, lists.value, today.value))
  const visible = computed(() => data.value.tasks.filter(task => matches(
    task, scope.value, lists.value, today.value, showCompleted.value, query.value,
  )))
  const order = ref<Order>('default')
  const groups = computed(() => taskGroups(visible.value, scope.value, lists.value, today.value, order.value, sections.value))
  const current = computed(() => draft.value ? tasks.value.get(draft.value.base.id) : undefined)
  const dirty = computed(() => !!draft.value && (draft.value.title !== draft.value.base.title ||
    draft.value.body !== draft.value.base.body))

  function isActive(task: Task) {
    return task.kind !== 'note' && !task.deleted && !task.completed && task.status !== 'abandoned' &&
      !lists.value.get(task.listId)?.archived
  }

  function begin(task?: Task) {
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
    if (dirty.value || composing.value || conflict.value) conflict.value = true
    else begin(last)
  }

  function failure(error: unknown) {
    if (error instanceof ApiError) {
      if (error.status === 401 || error.status === 403) {
        expired.value = true
        return '连接已失效，请从托盘重新打开麒麟清单。'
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
      data.value = snapshot
      today.value = localTime(Date.now()).date
      ready.value = true
      loadError.value = ''
      reconcile()
      if (scope.value.startsWith('list:') && !list.value && !dirty.value) scope.value = 'all'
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

  function start(token: string, taskId = '') {
    api = createApi(token)
    launchId = taskId
    return refresh()
  }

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
    const { title, body, base } = edit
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
    const task = await write('edit', () => api.patch(base, changes))
    if (!task) return false
    upsert(task)
    // Keep any keystrokes made during the request on top of the returned revision.
    edit.base = task
    if (edit.title === title) edit.title = task.title
    if (edit.body === body) edit.body = task.body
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
    if (next !== 'search') query.value = ''
    return true
  }

  async function add(title: string, listId?: string, parentId?: string, date?: string, sectionId?: string) {
    if (!title.trim() || !await flush()) return
    const day = (date ?? scopeDate(scope.value, today.value)) || undefined
    const task = await write('command', () => api.create(title.trim(), listId, parentId, day, sectionId))
    if (!task) return
    upsert(task)
    if (!parentId && !visible.value.some(item => item.id === task.id)) {
      scope.value = `list:${task.listId}`
      begin()
    }
    return task
  }

  async function change(task: Task, changes: Changes | { desktopOpen: boolean } |
                        { addReminder: number } | { removeReminder: string } |
                        { checklist: { text: string } | { id: string; done?: boolean } }, offerUndo = true) {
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

  async function moveTask(id: string, orderedIds: string[], targetSection: string) {
    if (!await flush()) return false
    const saved = await write('command', () => api.drop(id, orderedIds, targetSection))
    if (!saved) return false
    data.value = saved
    reconcile()
    return true
  }

  async function saveList(request: { name: string; kind: 'task' | 'note'; folderId?: string; icon?: string; color?: string } |
                          { list: TaskList; changes: { name?: string; icon?: string; color?: string; folderId?: string } |
                                                { archived: boolean } }) {
    if (!await flush()) return false
    const saved = await write('command', () => 'list' in request
      ? api.updateList(request.list, request.changes)
      : api.createList(request.name, request.kind, request))
    if (!saved) return false
    const next = lists.value.has(saved.id)
      ? data.value.lists.map(item => item.id === saved.id ? saved : item)
      : [...data.value.lists, saved]
    data.value = { ...data.value, lists: next }
    begin()
    scope.value = saved.archived ? 'all' : `list:${saved.id}`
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
    data.value = saved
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
    data.value = saved
    reconcile()
    return true
  }

  async function loadSettings() {
    const saved = await write('command', () => api.settings())
    if (!saved) return false
    settings.value = saved
    return true
  }

  async function changeAutostart(enabled: boolean) {
    const saved = await write('command', () => api.setAutostart(enabled))
    if (!saved) return false
    settings.value = saved
    return true
  }

  return { data, ready, loading, expired, loadError, commandError, saveError, writing, today,
    scope, query, showCompleted, showBody, draft, conflict, composing, settings, undo, lists, folders, sections, tasks, list, heading,
    counts, visible, groups, order, current, dirty, isActive, start, refresh, flush, reloadDraft, select, navigate,
    add, change, undoLast, moveTask, saveList, saveFolder, removeFolder, saveSection, removeSection,
    loadSettings, changeAutostart }
})
