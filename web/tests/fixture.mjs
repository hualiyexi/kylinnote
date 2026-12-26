// In-memory fixture for Node tests. Never imported by the app.
export function fixture() {
  const lists = [
    { id: 'inbox', name: '收集箱' }, { id: 'work', name: '工作安排' },
    { id: 'home', name: '个人事务' }, { id: 'notes', name: '会议笔记', kind: 'note' },
  ].map(list => ({ revision: '1', kind: 'task', archived: false, ...list }))
  const tasks = []
  let serial = 0
  function add(title, listId, options = {}) {
    const task = {
      id: `t${++serial}`, listId, title, body: '', revision: '1', completed: false, starred: false,
      desktopOpen: false, kind: lists.find(list => list.id === listId)?.kind, reminders: [], ...options,
    }
    tasks.push(task)
    return task
  }
  add('核对本周工作计划', 'work', { body: '核对各部门反馈，整理会议材料。', priority: 2 })
  add('整理会议纪要', 'work', { desktopOpen: true, tags: ['例会'] })
  add('确认设备借用时间', 'inbox', { starred: true })
  add('取回维修的自行车', 'home')
  add('走访记录', 'notes', { body: '请把纸质记录按日期归档。' })
  add('上周归档', 'work', { completed: true })
  const snapshot = { lists, tasks, folders: [], sections: [], inboxId: 'inbox' }
  const settings = { autostart: false, autostartWritable: true }
  const calls = []
  const respond = (value, status = 200) => new Response(JSON.stringify(value), {
    status, headers: { 'Content-Type': 'application/json' },
  })
  async function fetch(path, options) {
    const { method, headers } = options
    const body = options.body ? JSON.parse(options.body) : null
    calls.push({ path, method, body, options })
    if (headers.get('Authorization') !== 'Bearer fixture-only') return respond({ error: '会话失效' }, 401)
    const [type, id, operation, subId] = path.slice('/api/v1/'.length).split('/').map(decodeURIComponent)
    if (method === 'GET' && path === '/api/v1/tasks') return respond(snapshot)
    if (path === '/api/v1/settings') {
      if (method === 'GET') return respond({ settings: { ...settings } })
      if (method === 'PUT') {
        settings.autostart = body.autostart
        return respond({ settings: { ...settings } })
      }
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
        return respond(snapshot)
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
        return respond(snapshot)
      }
      Object.assign(section, body, { revision: String(Number(section.revision) + 1) })
      return respond({ section })
    }
    if (type === 'lists') {
      if (method === 'POST') {
        const list = { ...body, id: `l${++serial}`, revision: '1', archived: false }
        lists.push(list)
        return respond({ list }, 201)
      }
      const list = lists.find(item => item.id === id)
      if (!list || list.revision !== body.revision) return respond({ error: '清单已改变' }, 409)
      Object.assign(list, body, { revision: String(Number(list.revision) + 1) })
      return respond({ list })
    }
    if (method === 'POST' && !id) {
      const parent = tasks.find(item => item.id === body.parentId)
      const task = add(body.title, parent?.listId || body.listId || 'inbox', body)
      return respond({ task }, 201)
    }
    const task = tasks.find(item => item.id === id)
    if (!task) return respond({ error: '任务不存在' }, 404)
    if (operation === 'drop') {
      for (const [index, id] of body.orderedIds.entries()) {
        const item = tasks.find(row => row.id === id)
        item.sortOrder = index
        item.revision = String(BigInt(item.revision) + 1n)
      }
      return respond(snapshot)
    }
    if (operation === 'checklist') {
      if (body.revision !== task.revision) return respond({ error: '任务已被修改' }, 409)
      task.checklist ??= []
      if (method === 'POST') task.checklist.push({ id: `c${++serial}`, text: body.text, done: false })
      if (method === 'PATCH') task.checklist.find(item => item.id === subId).done = body.done
      if (method === 'DELETE') task.checklist = task.checklist.filter(item => item.id !== subId)
    } else if (method === 'PATCH') {
      if (body.revision !== task.revision) return respond({ error: '任务已被修改' }, 409)
      if ('completed' in body && Object.keys(body).length !== 2) return respond({ error: '请单独完成任务' }, 400)
      Object.assign(task, body)
    } else if (operation === 'desktop-note' && method === 'PUT') {
      task.desktopOpen = body.open
      return respond({ task })
    } else if (operation === 'reminders' && method === 'POST') {
      task.reminders.push({ id: `r${++serial}`, delivered: false, ...body })
    } else if (operation === 'reminders' && method === 'DELETE') {
      task.reminders = task.reminders.filter(item => item.id !== subId)
    } else return respond({ error: '未知操作' }, 400)
    task.revision = String(BigInt(task.revision) + 1n)
    return respond({ task })
  }
  return { fetch, calls, snapshot, respond }
}
