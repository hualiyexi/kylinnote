// In-memory fixture for Node tests. Never imported by the app.
import { applyDropIntent, applyViewPreference, makeDropClock } from './task-view-fixture.mjs'
export function fixture() {
  const lists = [
    { id: 'inbox', name: '收集箱' }, { id: 'work', name: '工作安排' },
    { id: 'home', name: '个人事务' }, { id: 'notes', name: '会议笔记' },
  ].map(list => ({ revision: '1', archived: false, pinned: false, ...list }))
  const tasks = []
  let serial = 0
  function add(title, listId, options = {}) {
    const task = {
      id: `t${++serial}`, listId, title, body: '', revision: '1', completed: false, starred: false,
      desktopOpen: false, kind: 'task', reminders: [], attachments: [], ...options,
    }
    tasks.push(task)
    return task
  }
  add('核对本周工作计划', 'work', { body: '核对各部门反馈，整理会议材料。', priority: 2 })
  add('整理会议纪要', 'work', { desktopOpen: true, tags: ['例会'] })
  add('确认设备借用时间', 'inbox', { starred: true })
  add('取回维修的自行车', 'home')
  add('走访记录', 'notes', { kind: 'note', body: '请把纸质记录按日期归档。' })
  add('上周归档', 'work', { completed: true })
  const snapshot = { lists, tasks, folders: [], sections: [], filters: [], inboxId: 'inbox' }
  const presentTask = task => task.kind === 'note' ? {
    ...task, recurrence: 'none', recurrenceCycle: 0, continuousReminder: false, reminders: [],
  } : task
  const dropVersion = makeDropClock()
  const preferences = Object.create(null)
  const presentSnapshot = () => ({ ...snapshot, tasks: tasks.map(presentTask), dropVersion: dropVersion(snapshot) })
  const settings = { autostart: false, autostartWritable: true, showCompleted: false, showDetails: false, sidebarHidden: false, calendarWeeks: 5, avatarChoice: 'custom' }
  const avatarChoices = ['custom', 'black', 'white', 'cinnabar', 'transparent']
  let avatar = null
  const calls = []
  const respond = (value, status = 200) => new Response(JSON.stringify(value), {
    status, headers: { 'Content-Type': 'application/json' },
  })
  async function fetch(path, options) {
    const { method, headers } = options
    const avatarUpload = method === 'PUT' && path === '/api/v1/profile/avatar'
    const binary = avatarUpload || headers.get('Content-Type') === 'application/octet-stream'
    const body = binary ? options.body : options.body ? JSON.parse(options.body) : null
    calls.push({ path, method, body, options })
    if (headers.get('Authorization') !== 'Bearer fixture-only') return respond({ error: '会话失效' }, 401)
    if (path === '/api/v1/profile/avatar') {
      if (method === 'GET') {
        if (!avatar) return new Response(null, { status: 204 })
        return new Response(avatar, { status: 200, headers: { 'Content-Type': 'image/png' } })
      }
      if (method === 'PUT') {
        if (headers.get('Content-Type') !== 'image/png') return respond({ error: '仅接受 PNG' }, 415)
        avatar = body
        settings.avatarChoice = 'custom'
        return respond({ ok: true })
      }
      if (method === 'DELETE') {
        avatar = null
        settings.avatarChoice = 'custom'
        return respond({ ok: true })
      }
    }
    const [type, id, operation, subId, action] = path.slice('/api/v1/'.length).split('/').map(decodeURIComponent)
    if (method === 'GET' && path === '/api/v1/tasks') return respond(presentSnapshot())
    if (type === 'view-preferences' && method === 'GET') return respond({ preferences })
    if (type === 'view-preferences' && method === 'PUT') return respond({ preference: applyViewPreference(preferences, body) })
    if (path === '/api/v1/settings') {
      if (method === 'GET') return respond({ settings: { ...settings } })
      if (method === 'PUT') {
        if ('avatarChoice' in body && !avatarChoices.includes(body.avatarChoice)) return respond({ error: '头像选项无效。' }, 400)
        Object.assign(settings, body)
        return respond({ settings: { ...settings } })
      }
    }
    if (type === 'statistics' && method === 'POST') return respond({ words: 7, characters: 35 })
    if (type === 'postpone' && method === 'POST') {
      const today = new Date(Date.now() + 8 * 3600000).toISOString().slice(0, 10)
      for (const id of body.ids) {
        const task = tasks.find(item => item.id === id)
        if (task?.allDayDate && task.allDayDate < today) {
          task.allDayDate = today
          task.effectiveDate = today
        }
      }
      return respond(presentSnapshot())
    }
    if (type === 'folders') {
      if (method === 'POST') {
        const folder = { id: `f${++serial}`, revision: '1', name: body.name, icon: body.icon, sortOrder: 0 }
        snapshot.folders.push(folder)
        return respond({ folder }, 201)
      }
      const folder = snapshot.folders.find(item => item.id === id)
      if (!folder || folder.revision !== body.revision) return respond({ error: '文件夹已改变' }, 409)
      if (method === 'DELETE') {
        snapshot.folders = snapshot.folders.filter(item => item.id !== id)
        for (const list of lists) if (list.folderId === id) list.folderId = null
        return respond(presentSnapshot())
      }
      Object.assign(folder, body, { revision: String(Number(folder.revision) + 1) })
      return respond({ folder })
    }
    if (type === 'sections') {
      if (method === 'POST') {
        const section = { id: `s${++serial}`, revision: '1', listId: body.listId, name: body.name, sortOrder: 0 }
        snapshot.sections.push(section)
        return respond({ section }, 201)
      }
      const section = snapshot.sections.find(item => item.id === id)
      if (!section || section.revision !== body.revision) return respond({ error: '分区已改变' }, 409)
      if (method === 'DELETE') {
        snapshot.sections = snapshot.sections.filter(item => item.id !== id)
        for (const task of tasks) if (task.sectionId === id) task.sectionId = null
        return respond(presentSnapshot())
      }
      Object.assign(section, body, { revision: String(Number(section.revision) + 1) })
      return respond({ section })
    }
    if (type === 'filters') {
      if (method === 'POST') {
        const filter = { id: `vf${++serial}`, revision: '1', name: body.name, spec: body.spec, sortOrder: snapshot.filters.length }
        snapshot.filters.push(filter)
        return respond({ filter }, 201)
      }
      const filter = snapshot.filters.find(item => item.id === id)
      if (!filter || filter.revision !== body.revision) return respond({ error: '过滤器已改变' }, 409)
      if (method === 'DELETE') {
        snapshot.filters = snapshot.filters.filter(item => item.id !== id)
        return respond(presentSnapshot())
      }
      Object.assign(filter, body, { revision: String(Number(filter.revision) + 1) })
      return respond({ filter })
    }
    if (type === 'lists') {
      if (method === 'POST' && !id) {
        const list = { ...body, id: `l${++serial}`, revision: '1', archived: false }
        lists.push(list)
        return respond({ list }, 201)
      }
      const list = lists.find(item => item.id === id)
      if (!list || list.revision !== body.revision) return respond({ error: '清单已改变' }, 409)
      if (operation === 'duplicate' && method === 'POST') {
        if (!['active', 'all-preserve', 'all-reset'].includes(body.mode)) return respond({ error: '复制模式无效' }, 400)
        const copy = { ...list, id: `l${++serial}`, name: `${list.name} 副本`, revision: '1', pinned: false, archived: false }
        lists.push(copy)
        const sections = new Map()
        for (const section of snapshot.sections.filter(item => item.listId === id)) {
          const next = { ...section, id: `s${++serial}`, listId: copy.id, revision: '1' }
          sections.set(section.id, next.id)
          snapshot.sections.push(next)
        }
        let selected = tasks.filter(task => task.listId === id && !task.deleted &&
          (task.kind === 'note' || body.mode !== 'active' || !task.completed))
        const included = new Set(selected.map(task => task.id))
        selected = selected.filter(task => !task.parentId || included.has(task.parentId))
        const entities = new Map()
        for (const task of selected) {
          const completed = body.mode === 'all-reset' && task.completed ? false : task.completed
          const next = {
            ...task, id: `t${++serial}`, listId: copy.id, revision: '1', completed,
            status: body.mode === 'all-reset' && task.completed ? 'active' : task.status,
            completedAt: body.mode === 'all-reset' ? null : task.completedAt,
            sectionId: task.sectionId ? sections.get(task.sectionId) : null,
            parentId: task.parentId ? entities.get(task.parentId) : null,
            recurrenceCycle: 0,
            reminders: (task.reminders || []).map(reminder => ({ ...reminder, id: `r${++serial}`, delivered: false })),
            attachments: (task.attachments || []).map(item => ({ ...item, id: `a${++serial}` })),
            checklist: (task.checklist || []).map(item => ({ ...item, id: `c${++serial}` })),
          }
          entities.set(task.id, next.id)
          tasks.push(next)
        }
        return respond({ list: copy, snapshot: presentSnapshot() }, 201)
      }
      if (method === 'DELETE') {
        lists.splice(lists.indexOf(list), 1)
        for (const task of tasks) if (task.listId === id) {
          task.deleted = true
          task.revision = String(BigInt(task.revision) + 1n)
        }
        return respond(presentSnapshot())
      }
      Object.assign(list, body, { revision: String(Number(list.revision) + 1) })
      return respond({ list })
    }
    if (method === 'POST' && !id) {
      const parent = tasks.find(item => item.id === body.parentId)
      const task = add(body.title, parent?.listId || body.listId || 'inbox', { ...body, reminders: [] })
      if (Array.isArray(body.reminders)) for (const triggerAtUtcMs of body.reminders)
        task.reminders.push({ id: `r${++serial}`, triggerAtUtcMs, delivered: false })
      if (body.reminderAtUtcMs != null) task.reminders.push({ id: `r${++serial}`, triggerAtUtcMs: body.reminderAtUtcMs, delivered: false })
      return respond({ task: presentTask(task) }, 201)
    }
    const task = tasks.find(item => item.id === id)
    if (!task) return respond({ error: '任务不存在' }, 404)
    if (type === 'tasks' && operation === 'attachments' && !subId && method === 'POST') {
      if (!(body instanceof Blob) || body.size < 1 || body.size > 2 * 1024 * 1024) return respond({ error: '附件大小无效' }, 400)
      if (headers.get('X-KylinMemo-Revision') !== task.revision) return respond({ error: '任务已被修改' }, 409)
      if (task.deleted || lists.find(list => list.id === task.listId)?.archived) return respond({ error: '当前项目不可编辑' }, 409)
      const originalName = Buffer.from(headers.get('X-KylinMemo-File-Name') || '', 'base64').toString('utf8')
      if (!originalName) return respond({ error: '附件文件名无效' }, 400)
      const extension = originalName.includes('.') ? originalName.split('.').pop().toLowerCase() : ''
      const mime = extension === 'xlsx' ? 'application/vnd.openxmlformats-officedocument.spreadsheetml.sheet'
        : extension === 'zip' ? 'application/zip' : 'application/octet-stream'
      const attachment = {
        id: `a${++serial}`, originalName, mime, size: body.size, isImage: false,
        localState: 'available', createdAtUtcMs: Date.now(), sortOrder: task.attachments.length,
      }
      task.attachments.push(attachment)
      task.revision = String(BigInt(task.revision) + 1n)
      return respond({ task: presentTask(task) }, 201)
    }
    if (type === 'tasks' && operation === 'attachments' && subId && action === 'open' && method === 'POST') {
      if (body.revision !== task.revision) return respond({ error: '任务已被修改' }, 409)
      if (!task.attachments.some(item => item.id === subId)) return respond({ error: '附件不存在' }, 404)
      return respond({ ok: true })
    }
    if (type === 'tasks' && !operation && method === 'DELETE') {
      if (body.revision !== task.revision) return respond({ error: '任务已被修改' }, 409)
      if (!task.deleted) return respond({ error: '请先移到回收站' }, 409)
      const removed = new Set([id])
      let grew = true
      while (grew) {
        grew = false
        for (const item of tasks) if (!removed.has(item.id) && removed.has(item.parentId)) { removed.add(item.id); grew = true }
      }
      for (let index = tasks.length - 1; index >= 0; --index) if (removed.has(tasks[index].id)) tasks.splice(index, 1)
      return respond(presentSnapshot())
    }
    if (operation === 'duplicate' && method === 'POST') {
      if (body.revision !== task.revision) return respond({ error: '任务已被修改' }, 409)
      const copy = {
        ...task, id: `t${++serial}`, revision: '1', completed: false, status: 'active',
        parentId: null, reminders: [], reminderAtUtcMs: null, recurrence: 'none',
        checklist: (task.checklist || []).map(item => ({ ...item, id: `c${++serial}` })),
      }
      tasks.push(copy)
      return respond({ task: presentTask(copy) }, 201)
    }
    if (operation === 'convert' && method === 'POST') {
      if (body.revision !== task.revision) return respond({ error: '任务已被修改' }, 409)
      if (!['task', 'note'].includes(body.kind) || body.kind === task.kind) return respond({ error: '转换类型无效' }, 400)
      if (body.kind === 'note' && (task.parentId || tasks.some(item => item.parentId === task.id)))
        return respond({ error: '有父子关系的任务不能转为笔记' }, 409)
      task.kind = body.kind
      task.revision = String(BigInt(task.revision) + 1n)
      return respond({ task: presentTask(task) })
    }
    if (operation === 'drop') {
      const changed = applyDropIntent(snapshot, task, body, dropVersion(snapshot), item => {
        item.revision = String(BigInt(item.revision) + 1n)
      })
      return changed ? respond(presentSnapshot()) : respond({ error: '拖放目标已变化。' }, 409)
    }
    if (operation === 'checklist') {
      if (body.revision !== task.revision) return respond({ error: '任务已被修改' }, 409)
      task.checklist ??= []
      if (method === 'POST') task.checklist.push({ id: `c${++serial}`, text: body.text, done: false })
      if (method === 'PATCH') {
        const item = task.checklist.find(item => item.id === subId)
        if ('text' in body) item.text = body.text
        else item.done = body.done
      }
      if (method === 'DELETE') task.checklist = task.checklist.filter(item => item.id !== subId)
    } else if (method === 'PATCH') {
      if (body.revision !== task.revision) return respond({ error: '任务已被修改' }, 409)
      if ('completed' in body && Object.keys(body).length !== 2) return respond({ error: '请单独完成任务' }, 400)
      const { clearPrimaryReminder, reminders, ...changes } = body
      if (clearPrimaryReminder) task.reminders = task.reminders.slice().sort((a, b) => a.triggerAtUtcMs - b.triggerAtUtcMs).slice(1)
      if (Array.isArray(reminders)) {
        const previous = new Map((task.reminders || []).map(reminder => [reminder.id, reminder]))
        task.reminders = reminders.map(reminder => ({
          id: reminder.id || `r${++serial}`, triggerAtUtcMs: reminder.triggerAtUtcMs,
          delivered: !!(reminder.id && previous.get(reminder.id)?.triggerAtUtcMs === reminder.triggerAtUtcMs && previous.get(reminder.id)?.delivered),
        }))
      }
      if ('listId' in changes) task.sectionId = null
      Object.assign(task, changes)
    } else if (operation === 'desktop-note' && method === 'PUT') {
      task.desktopOpen = body.open
      return respond({ task: presentTask(task) })
    } else if (operation === 'reminders' && method === 'POST') {
      task.reminders.push({ id: `r${++serial}`, delivered: false, ...body })
    } else if (operation === 'reminders' && method === 'DELETE') {
      task.reminders = task.reminders.filter(item => item.id !== subId)
    } else return respond({ error: '未知操作' }, 400)
    task.revision = String(BigInt(task.revision) + 1n)
    return respond({ task: presentTask(task) })
  }
  return { fetch, calls, snapshot, respond }
}
