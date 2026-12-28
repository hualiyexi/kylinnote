// Shared by the Node and Chrome 78 in-memory fixtures, never bundled with the app.
export function applyViewPreference(preferences, { scope, view, mode, group, order }) {
  const preference = preferences[scope] ||= { views: {} }
  if (mode) preference.mode = mode
  const options = preference.views[view] ||= {}
  if (group) options.group = group
  if (order) options.order = order
  return preference
}

export function makeDropClock() {
  let image = '', version = 0
  return state => {
    const next = JSON.stringify([state.tasks, state.lists, state.folders, state.sections, state.filters])
    if (next !== image) { image = next; ++version }
    return String(version)
  }
}

export function applyDropIntent(state, source, intent, version, bump) {
  if (intent.version !== version) return false
  const { tasks, lists, sections } = state
  const { targetId, placement, mode } = intent
  const parent = task => task.parentId || ''
  const section = task => task.sectionId || ''
  const active = task => task && !task.deleted && !task.completed && task.status !== 'abandoned' &&
    lists.some(list => list.id === task.listId && !list.archived)
  const pinned = task => active(task) && task.starred && !parent(task)
  if (!active(source)) return false
  const target = tasks.find(task => task.id === targetId)
  const ranked = (a, b) => (a.sortOrder || 0) - (b.sortOrder || 0) ||
    (b.createdAtUtcMs || 0) - (a.createdAtUtcMs || 0) || a.id.localeCompare(b.id)
  let parentId = parent(source), sectionId = section(source)
  let field = 'sortOrder', peers, append = false
  const beforeAfter = placement === 'before' || placement === 'after'
  if (mode === 'pinned') {
    if (!beforeAfter || !pinned(source) || !pinned(target) || source === target) return false
    field = 'pinnedOrder'
    peers = tasks.filter(pinned).sort((a, b) => (a.pinnedOrder || 0) - (b.pinnedOrder || 0) ||
      (b.pinnedAtUtcMs || 0) - (a.pinnedAtUtcMs || 0) || a.id.localeCompare(b.id))
  } else {
    if (placement === 'section') {
      sectionId = intent.sectionId || ''
      if (mode !== 'manual' || source.listId !== intent.listId ||
          (sectionId && !sections.some(item => item.id === sectionId && item.listId === source.listId))) return false
      parentId = ''
      append = true
    } else {
      if (!active(target) || target === source || target.listId !== source.listId) return false
      if (placement === 'inside' && mode === 'manual') {
        if (target.kind === 'note' || source.kind === 'note') return false
        parentId = target.id
        sectionId = section(target)
        append = true
      } else if (beforeAfter && parent(target) === parentId) {
        if (!parentId && mode !== 'manual' && section(target) !== sectionId) return false
        sectionId = section(target)
      } else return false
    }
    const visited = new Set([source.id])
    for (let id = parentId; id;) {
      if (visited.has(id)) return false
      visited.add(id)
      id = tasks.find(item => item.id === id)?.parentId
    }
    peers = tasks.filter(task => !task.deleted && task.listId === source.listId &&
      parent(task) === parentId && (parentId || section(task) === sectionId)).sort(ranked)
  }
  const sequence = peers.filter(item => item !== source)
  const i = append ? sequence.length : sequence.indexOf(target)
  if (i < 0) return false
  sequence.splice(i + (placement === 'after' ? 1 : 0), 0, source)
  const changed = new Set()
  sequence.forEach((task, index) => {
    const value = index + Number(field === 'pinnedOrder')
    if ((task[field] || 0) !== value) { task[field] = value; changed.add(task) }
  })
  if (field === 'sortOrder') {
    if (parent(source) !== parentId) { source.parentId = parentId || null; changed.add(source) }
    if (section(source) !== sectionId) {
      const branch = new Set([source.id])
      for (let size = 0; size !== branch.size;) {
        size = branch.size
        for (const task of tasks) if (branch.has(parent(task))) branch.add(task.id)
      }
      for (const task of tasks) if (branch.has(task.id) && section(task) !== sectionId) {
        task.sectionId = sectionId || null
        changed.add(task)
      }
    }
  }
  for (const task of changed) bump(task)
  return true
}
