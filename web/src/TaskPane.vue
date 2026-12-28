<script setup lang="ts">
import { computed, nextTick, ref, watch } from 'vue'
import { useTasks } from './tasks.ts'
import type { CreateSchedule, Section, Task, ViewMode } from './api.ts'
import {
  canDragTreeTask, dateLabel, dropZone, flattenTree, groupLabels, hasSearchCriteria, localTime,
  lockedProjectionIds, projectTree, scopeDate, searchReason, sectionDropIntent, sectionIdForGroupKey, shiftDay, shortDate,
  supportedGroups, taskDay, treeDropIntent, withDropVersion,
  type DropPlacement, type Scope, type TreeDropPlan, type TreeNode,
} from './views.ts'
import ScheduleDialog from './ScheduleDialog.vue'
import SearchFilters from './SearchFilters.vue'
import ContextMenu, { type ContextItem } from './ContextMenu.vue'
import ParentPickerDialog from './ParentPickerDialog.vue'
import ChildTaskDialog from './ChildTaskDialog.vue'
import { copyText } from './clipboard.ts'
import { rescheduleTaskToDay } from './calendar.ts'
import Icon from './Icon.vue'
import TaskCheck from './TaskCheck.vue'
import RowTags from './RowTags.vue'
import Popup from './Popup.vue'
import BoardView from './BoardView.vue'

const props = defineProps<{ navOpen: boolean; backgroundTaskId?: string; boardDetailId?: string }>()
const selectedId = computed(() => props.backgroundTaskId || store.draft?.base.id)
const quickTitle = defineModel<string>('quickTitle', { required: true })
const emit = defineEmits<{
  toggleNav: []; navigate: [scope: Scope]; renameList: []; editSection: [listId: string, section?: Section]; editTags: [task: Task]
  openBoardTask: [id: string, card: HTMLElement]; switchView: [mode: ViewMode]
}>()
const store = useTasks()
const orders = [
  ['default', '默认排序', 'defaultOrder'], ['date', '按日期', 'dateOrder'],
  ['priority', '按优先级', 'priorityOrder'], ['created', '按创建时间', 'createdOrder'], ['title', '按标题', 'titleOrder'],
] as const
const viewModes = [
  { mode: 'list', label: '列表', title: '列表视图', icon: 'viewList' },
  { mode: 'board', label: '看板', title: '看板视图', icon: 'viewBoard' },
] as const
const groupOptions = computed(() => supportedGroups(store.scope).map(key => [key, groupLabels[key]] as const))

function switchView(mode: ViewMode) {
  if (mode === store.viewMode) return
  resetDrag()
  emit('switchView', mode)
}
const listArea = ref<HTMLElement>()
const boardView = ref<InstanceType<typeof BoardView>>()
const hasBoardQuickDraft = computed(() => boardView.value?.hasQuickDraft ?? false)
defineExpose({ hasBoardQuickDraft })
const quick = ref<HTMLInputElement>()
const schedule = ref<InstanceType<typeof ScheduleDialog>>()
const pickedSchedule = ref<CreateSchedule>()
const pickedSection = ref('')
const quickScheduleOpen = ref(false)
const quickDay = computed(() => {
  const draft = pickedSchedule.value
  if (!draft) return scopeDate(store.scope, store.today)
  const timed = draft.dueAtUtcMs ?? draft.startAtUtcMs
  if (timed != null) return localTime(timed).date
  return draft.allDayDate || ''
})
const quickLabel = computed(() => {
  const draft = pickedSchedule.value
  if (!draft) return quickDay.value ? shortDate(quickDay.value) : ''
  const startMs = draft.startAtUtcMs
  const endMs = draft.dueAtUtcMs
  if (startMs != null && endMs != null) {
    const start = localTime(startMs)
    const end = localTime(endMs)
    return start.date === end.date
      ? `${shortDate(start.date)} ${start.time}–${end.time}`
      : `${shortDate(start.date)} ${start.time}–${shortDate(end.date)} ${end.time}`
  }
  const timed = endMs ?? startMs
  if (timed != null) {
    const value = localTime(timed)
    return `${shortDate(value.date)} ${value.time}`
  }
  if (draft.allDayDate && draft.allDayEndDate)
    return `${shortDate(draft.allDayDate)}–${shortDate(draft.allDayEndDate)}`
  return draft.allDayDate ? shortDate(draft.allDayDate) : ''
})

function chooseDay(schedule: CreateSchedule) {
  pickedSchedule.value = schedule
  nextTick(() => quick.value?.focus())
}

async function openQuickSchedule() {
  quickScheduleOpen.value = true
  await schedule.value?.open(undefined, quickDay.value, '日期', pickedSchedule.value)
}
const folded = ref(new Set<string>())
const childrenCollapsed = ref(new Set<string>())
const target = computed(() => store.creationList)
const adding = computed(() => !store.creationList?.archived && (!store.folder || !!store.creationList) &&
  !['search', 'completed', 'abandoned', 'trash', 'desktop', 'starred'].includes(store.scope))
const placeholder = computed(() => `添加任务至“${target.value?.name || '收集箱'}”`)
const canEditList = computed(() => store.list?.revision && store.list.id !== store.data.inboxId)
const canAddSection = computed(() => canEditList.value && !store.list?.archived)
const searchActive = computed(() => hasSearchCriteria(store.query, store.searchFilters))
const searchLists = computed(() => store.data.lists.filter(list => !list.archived))
const listSections = computed(() => store.data.sections.filter(section => section.listId === store.list?.id)
  .sort((a, b) => (a.sortOrder || 0) - (b.sortOrder || 0)))

function editSection(key: string) {
  if (!store.list) return
  emit('editSection', store.list.id, store.sections.get(key.slice(8)))
}

watch(() => store.scope, () => {
  pickedSchedule.value = undefined
  pickedSection.value = ''
  folded.value.clear()
  childrenCollapsed.value.clear()
  // Keep an in-flight drag session (and its captured dropVersion) alive across scope/view re-renders.
  if (listArea.value) listArea.value.scrollTop = 0
})
watch(selectedId, async () => {
  await nextTick()
  listArea.value?.querySelector('.selected')?.scrollIntoView({ block: 'nearest' })
})

function fold(key: string) {
  if (folded.value.has(key)) folded.value.delete(key)
  else folded.value.add(key)
}

function toggleSubtree(id: string) {
  if (childrenCollapsed.value.has(id)) childrenCollapsed.value.delete(id)
  else childrenCollapsed.value.add(id)
}

function openBoardTask(id: string, card: HTMLElement) {
  emit('openBoardTask', id, card)
}

function collectTasks(roots: TreeNode[]): Task[] {
  return flattenTree(roots).filter(row => !row.context).map(row => row.task)
}

// Tree projection & shared fold state -------------------------------------------------
const collapsedKeys = computed(() => Array.from(folded.value))
const childrenCollapsedIds = computed(() => Array.from(childrenCollapsed.value))
const viewGroups = computed(() => projectTree(store.visible, store.scope, store.lists, store.today,
  store.order, store.sections, store.data.tasks, store.group).map(group => ({
    ...group,
    rows: flattenTree(group.roots, childrenCollapsed.value),
  })))
const lockedSet = computed(() => new Set(lockedProjectionIds(viewGroups.value)))
const lockedIds = computed(() => Array.from(lockedSet.value))

async function add() {
  const title = quickTitle.value
  if (!title.trim()) return
  const added = await store.add(title, target.value?.id, undefined, quickDay.value, pickedSection.value || undefined,
    pickedSchedule.value)
  if (added) {
    pickedSchedule.value = undefined
    if (quickTitle.value === title) quickTitle.value = ''
    folded.value.delete(`list:${added.listId}`)
    folded.value.delete('section:')
    if (added.sectionId) folded.value.delete(`section:${added.sectionId}`)
    await nextTick()
    quick.value?.focus()
  }
}

async function archive() {
  const list = store.list
  if (!list) return
  if (!list.archived && !window.confirm(`归档「${list.name}」后，它的任务将不再显示在活动清单中，提醒和便签也将暂停。`)) return
  await store.saveList({ list, changes: { archived: !list.archived } })
}

async function postpone(tasks: Task[]) {
  if (!tasks.length || !window.confirm('当前清单中所有已过期任务将被顺延至今天。')) return
  await store.postpone(tasks.map(task => task.id))
}

function step(event: KeyboardEvent) {
  if (!listArea.value || !(event.target instanceof HTMLElement) || event.defaultPrevented ||
      event.isComposing || event.keyCode === 229 || event.ctrlKey || event.metaKey || event.altKey) return
  const rows = Array.from(listArea.value.querySelectorAll<HTMLElement>('.task-row'))
  const current = (event.target as HTMLElement).closest('.task-row')
  const index = rows.indexOf(current as HTMLElement)
  if (index < 0) return
  const next = rows[index + (event.key === 'ArrowDown' ? 1 : -1)]?.querySelector<HTMLButtonElement>('.task-title')
  if (next) {
    event.preventDefault()
    next.focus()
    next.click()
  }
}

function titleKey(task: Task, event: KeyboardEvent) {
  if (event.key !== ' ' || event.repeat || event.isComposing || event.keyCode === 229 ||
      task.kind === 'note' || task.deleted || task.status === 'abandoned' || store.writing || store.expired ||
      store.conflict || store.lists.get(task.listId)?.archived) return
  event.preventDefault()
  event.stopPropagation()
  void store.change(task, { completed: !task.completed })
}

const contextMenu = ref<InstanceType<typeof ContextMenu>>()
const parentPicker = ref<InstanceType<typeof ParentPickerDialog>>()
const childDialog = ref<InstanceType<typeof ChildTaskDialog>>()
const contextTaskId = ref('')
const contextTask = computed(() => store.tasks.get(contextTaskId.value))
const contextBusy = computed(() => {
  const task = contextTask.value
  return !task || !!store.writing || store.expired || store.conflict || !!store.lists.get(task.listId)?.archived
})
const contextItems = computed<ContextItem[]>(() => {
  const task = contextTask.value
  if (!task) return []
  const disabled = !!store.writing || store.expired || store.conflict ||
    (!task.deleted && !!store.lists.get(task.listId)?.archived)
  if (task.deleted) return [
    { id: 'restore', label: '恢复', icon: 'restore', disabled },
    { id: 'permanent', label: '永久删除', icon: 'trash', danger: true, disabled },
  ]
  const result: ContextItem[] = []
  if (store.isActive(task)) result.push(
    { id: 'subtask', label: '添加子任务', icon: 'addSubtask', disabled },
    { id: 'parent', label: '关联主任务', icon: 'linkParent', disabled },
    { id: 'desktop', label: task.desktopOpen ? '从桌面移除便签' : '贴到桌面', icon: 'desktop', disabled },
  )
  result.push({ id: 'star', label: task.starred ? '取消置顶' : '置顶', icon: task.starred ? 'unpin' : 'star', disabled })
  if (task.kind !== 'note' && !task.completed) result.push({
    id: 'abandon', label: task.status === 'abandoned' ? '恢复为待办' : '放弃', icon: task.status === 'abandoned' ? 'restore' : 'abandoned', disabled,
  })
  result.push({
    id: 'move', label: '移动到', icon: 'moveTo', disabled,
    children: store.searchListTargets('').map(list => ({
      id: `move:${list.id}`, label: list.name, icon: list.id === store.data.inboxId ? 'inbox' : 'list',
      hint: list.folderId ? store.folders.get(list.folderId)?.name : undefined,
      disabled: disabled || list.id === task.listId,
    })),
  })
  const hasChildren = store.data.tasks.some(item => item.parentId === task.id)
  result.push(
    { id: 'tags', label: '标签', icon: 'tag', disabled },
    { id: 'duplicate', label: '创建副本', icon: 'copy', disabled },
    { id: 'copyLink', label: '复制链接', icon: 'link', disabled },
    { id: 'convert', label: task.kind === 'note' ? '转换为任务' : '转换为笔记', icon: task.kind === 'note' ? 'convertNote' : 'convertTask',
      disabled: disabled || hasChildren || !!task.parentId },
    { id: 'delete', label: '删除', icon: 'trash', danger: true, disabled },
  )
  return result
})

function openContext(task: Task, event: MouseEvent | KeyboardEvent) {
  contextTaskId.value = task.id
  contextMenu.value?.open(event)
}

async function runContext(id: string) {
  const task = contextTask.value
  if (!task) return
  contextMenu.value?.close(true)
  if (id === 'restore') return void await store.change(task, { deleted: false })
  if (id === 'permanent') {
    if (window.confirm('永久删除后无法恢复，其子任务也会一并删除。是否继续？')) await store.removePermanently(task)
    return
  }
  if (id === 'delete') {
    if (window.confirm('将此项移到回收站？')) await store.change(task, { deleted: true })
    return
  }
  if (id === 'star') return void await store.change(task, { starred: !task.starred })
  if (id === 'desktop') {
    if (!contextBusy.value && store.isActive(task)) await store.change(task, { desktopOpen: !task.desktopOpen })
    return
  }
  if (id === 'abandon') return void await store.change(task, { abandoned: task.status !== 'abandoned' })
  if (id === 'subtask') return void await childDialog.value?.open(task)
  if (id === 'parent') return void await parentPicker.value?.open(task)
  if (id === 'tags') return emit('editTags', task)
  if (id === 'duplicate') return void await store.duplicateTask(task)
  if (id === 'convert') return void await store.convertTask(task, task.kind === 'note' ? 'task' : 'note')
  if (id === 'copyLink') {
    const copied = await copyText(`kl:${task.id}`)
    if (copied) {
      store.commandError = ''
      store.notice = '链接已复制'
    } else store.commandError = '复制链接失败，请允许浏览器使用剪贴板后重试。'
    return
  }
  if (id.startsWith('move:')) return void await store.change(task, { listId: id.slice(5) })
  if (id.startsWith('priority-')) return void await store.change(task, { priority: Number(id.slice(-1)) })
  const dates: Record<string, string> = {
    today: store.today, tomorrow: shiftDay(store.today, 1), nextWeek: shiftDay(store.today, 7), noDate: '',
  }
  if (!(id in dates)) return
  if (id === 'noDate') await store.change(task, {
    allDayDate: null, allDayEndDate: null, startAtUtcMs: null, dueAtUtcMs: null, recurrence: 'none',
  })
  else await store.change(task, rescheduleTaskToDay(task, dates[id]))
}

const dragged = ref('')
const draggedGroupKey = ref('')
const draggedVersion = ref('')
const dropHint = ref<{ id: string; placement: DropPlacement } | null>(null)
const sectionHint = ref('')

// Whole-branch highlight while dragging so it is clear the subtree moves together.
const draggedBranch = computed(() => {
  const branch = new Set<string>()
  const rootId = dragged.value
  if (!rootId) return branch
  branch.add(rootId)
  const childrenOf = new Map<string, string[]>()
  for (const item of store.data.tasks) {
    if (!item.parentId || item.deleted) continue
    const list = childrenOf.get(item.parentId)
    if (list) list.push(item.id)
    else childrenOf.set(item.parentId, [item.id])
  }
  const queue = [rootId]
  for (let i = 0; i < queue.length; i++) {
    for (const childId of childrenOf.get(queue[i]) || []) {
      if (!branch.has(childId)) { branch.add(childId); queue.push(childId) }
    }
  }
  return branch
})

function resetDrag() {
  dragged.value = ''
  draggedGroupKey.value = ''
  draggedVersion.value = ''
  dropHint.value = null
  sectionHint.value = ''
}

function canDrag(task: Task, groupKey: string) {
  return !store.writing && !store.conflict && !store.expired && !lockedSet.value.has(task.id) &&
    canDragTreeTask(task, store.lists, groupKey, store.scope)
}

function rowZone(event: DragEvent) {
  const row = event.currentTarget as HTMLElement
  const rect = row.getBoundingClientRect()
  const titleX = row.querySelector('.task-copy')?.getBoundingClientRect().left ?? rect.left
  const indent = parseFloat(getComputedStyle(row).getPropertyValue('--nest-step'))
  // Preserve a reachable nesting area even in a narrow, deeply indented row.
  const insideX = Math.min(titleX + indent, rect.right - 12)
  return dropZone(event.clientX, event.clientY - rect.top, insideX, rect.height)
}

function planForRow(targetTask: Task, groupKey: string, event: DragEvent): TreeDropPlan | null {
  const source = store.tasks.get(dragged.value)
  if (!source) return null
  const zone = rowZone(event)
  return treeDropIntent(source, targetTask, zone, {
    allTasks: store.data.tasks, lists: store.lists, order: store.order, group: store.group,
    groupKey, sourceGroupKey: draggedGroupKey.value || undefined, scope: store.scope, lockedIds: lockedIds.value,
  })
}

function dragStart(task: Task, groupKey: string, event: DragEvent) {
  if (!canDrag(task, groupKey) || !store.dropVersion) return event.preventDefault()
  resetDrag()
  dragged.value = task.id
  draggedGroupKey.value = groupKey
  // Pin CAS version at dragstart: never silently apply a late drop to a newer snapshot.
  draggedVersion.value = store.dropVersion
  if (event.dataTransfer) {
    event.dataTransfer.effectAllowed = 'move'
    event.dataTransfer.setData('text/plain', task.id)
  }
}

function rowDragOver(rowId: string, groupKey: string, event: DragEvent) {
  // Never let row drags bubble into group-section drop zones or App.vue's file drop.
  event.stopPropagation()
  if (!dragged.value || dragged.value === rowId) { dropHint.value = null; return }
  const targetTask = store.tasks.get(rowId)
  const plan = targetTask ? planForRow(targetTask, groupKey, event) : null
  sectionHint.value = ''
  if (!plan) {
    dropHint.value = null
    if (event.dataTransfer) event.dataTransfer.dropEffect = 'none'
    return
  }
  event.preventDefault()
  if (event.dataTransfer) event.dataTransfer.dropEffect = 'move'
  if (dropHint.value?.id !== rowId || dropHint.value.placement !== plan.placement) {
    dropHint.value = { id: rowId, placement: plan.placement }
  }
}

async function rowDrop(rowId: string, groupKey: string, event: DragEvent) {
  event.preventDefault()
  event.stopPropagation()
  if (!dragged.value || dragged.value === rowId) { resetDrag(); return }
  const sourceId = dragged.value
  const sourceGroup = draggedGroupKey.value
  const version = draggedVersion.value
  const source = store.tasks.get(sourceId)
  const targetTask = store.tasks.get(rowId)
  const zone = rowZone(event)
  resetDrag()
  if (!source || !targetTask || !canDrag(source, sourceGroup || groupKey)) return
  const plan = treeDropIntent(source, targetTask, zone, {
    allTasks: store.data.tasks, lists: store.lists, order: store.order, group: store.group,
    groupKey, sourceGroupKey: sourceGroup || groupKey, scope: store.scope, lockedIds: lockedIds.value,
  })
  if (!plan || !version) return
  const saved = await store.dropTaskIntent(sourceId, withDropVersion(plan, version))
  if (saved && plan.placement === 'inside' && plan.targetId) childrenCollapsed.value.delete(plan.targetId)
}

function planForSection(groupKey: string): TreeDropPlan | null {
  const sectionId = sectionIdForGroupKey(store.scope, groupKey)
  if (sectionId === null || !dragged.value || store.order !== 'default') return null
  const source = store.tasks.get(dragged.value)
  if (source?.parentId) return null
  return sectionDropIntent(source, store.scope.slice(5), sectionId, {
    lists: store.lists, sections: store.sections, allTasks: store.data.tasks, scope: store.scope,
    lockedIds: lockedIds.value,
  })
}

function groupDragOver(groupKey: string, event: DragEvent) {
  // Row handlers stopPropagation, so reaching here means the group header or blank area.
  if (!dragged.value) return
  const plan = planForSection(groupKey)
  if (!plan) {
    if (sectionHint.value === groupKey) sectionHint.value = ''
    return
  }
  event.preventDefault()
  dropHint.value = null
  if (event.dataTransfer) event.dataTransfer.dropEffect = 'move'
  sectionHint.value = groupKey
}

function groupDragLeave(groupKey: string, event: DragEvent) {
  const current = event.currentTarget as HTMLElement
  if (event.relatedTarget instanceof Node && current.contains(event.relatedTarget)) return
  if (sectionHint.value === groupKey) sectionHint.value = ''
}

async function groupDrop(groupKey: string, event: DragEvent) {
  if (event.defaultPrevented) return
  event.preventDefault()
  event.stopPropagation()
  const sourceId = dragged.value
  const version = draggedVersion.value
  const plan = planForSection(groupKey)
  resetDrag()
  if (!sourceId || !plan || !version) return
  folded.value.delete(groupKey)
  await store.dropTaskIntent(sourceId, withDropVersion(plan, version))
}
</script>

<template>
  <section class="tasks" aria-labelledby="view-name">
    <header class="task-header">
      <button class="icon-button" :aria-expanded="props.navOpen" aria-controls="sidebar"
              :aria-label="props.navOpen ? '收起清单' : '展开清单'" v-tooltip="props.navOpen ? '收起清单' : '展开清单'"
              @click="emit('toggleNav')"><Icon :name="props.navOpen ? 'panel' : 'expandPanel'" /></button>
      <h1 id="view-name" class="ellipsis" v-tooltip="store.heading">{{ store.heading }}</h1>
      <Popup icon="sort" label="排序与分组" :viewport="store.viewMode === 'board'">
        <button v-for="[key, label, icon] in orders" :key="key" :aria-pressed="store.order === key" @click="store.setOrder(key)">
          <Icon :name="icon" :size="18" />{{ label }}<span class="spacer"></span>
          <Icon v-if="store.order === key" name="check" :size="16" class="accent" />
        </button>
        <template v-if="groupOptions.length > 1">
          <div class="context-separator" role="separator"></div>
          <div class="context-section-label">分组方式</div>
          <button v-for="[key, label] in groupOptions" :key="key" :aria-pressed="store.group === key" @click="store.setGroup(key)">
            <span class="group-menu-label">{{ label }}</span><span class="spacer"></span>
            <Icon v-if="store.group === key" name="check" :size="16" class="accent" />
          </button>
        </template>
      </Popup>
      <Popup icon="titleMore" label="清单选项" :viewport="store.viewMode === 'board'">
          <template v-if="store.scope !== 'search'">
            <div class="context-section-label">视图</div>
            <div class="context-quick-row view-quick-row" role="group" aria-label="视图">
              <button v-for="item in viewModes" :key="item.mode" type="button"
                      :aria-pressed="store.viewMode === item.mode" :aria-label="item.title"
                      v-tooltip="item.title" @click="switchView(item.mode)">
                <Icon :name="item.icon" :size="20" />
              </button>
            </div>
            <div class="context-separator" role="separator"></div>
          </template>
          <button v-if="canEditList" @click="emit('renameList')"><Icon name="edit" :size="18" />编辑清单</button>
          <button v-if="canAddSection" @click="emit('editSection', store.list!.id)"><Icon name="plus" :size="18" />新建分区</button>
          <button v-if="canEditList" @click="archive"><Icon name="archive" :size="18" />{{ store.list?.archived ? '取消归档' : '归档清单' }}</button>
          <button v-if="adding || ['desktop', 'starred'].includes(store.scope)" :aria-pressed="store.showCompleted"
                  @click="store.changeDisplayPreferences({ showCompleted: !store.showCompleted })"><Icon :name="store.showCompleted ? 'hideDone' : 'done'" :size="18" />{{ store.showCompleted ? '隐藏已完成' : '显示已完成' }}</button>
          <button :aria-pressed="store.showBody" @click="store.changeDisplayPreferences({ showDetails: !store.showBody })"><Icon :name="store.showBody ? 'hideDetails' : 'text'" :size="18" />{{ store.showBody ? '隐藏说明' : '显示说明' }}</button>
          <button :disabled="store.loading || store.expired" @click="store.refresh()"><Icon name="refresh" :size="18" />刷新</button>
      </Popup>
    </header>

    <div v-if="store.loadError || store.commandError" class="notice error" role="alert">
      <span>{{ store.loadError || store.commandError }}</span>
      <button v-if="store.loadError && !store.expired" class="text-action" :disabled="store.loading" @click="store.refresh()">重试</button>
      <button v-else-if="!store.loadError" class="icon-button" aria-label="关闭提示" @click="store.commandError = ''"><Icon name="close" :size="16" /></button>
    </div>
    <div v-if="!store.ready && store.loading" class="empty" role="status">正在读取清单…</div>
    <template v-if="store.ready">
      <div v-if="store.scope === 'search'" class="quick-field" role="search">
        <Icon name="search" :size="18" />
        <input id="search" v-model="store.query" type="search" aria-label="搜索任务" placeholder="搜索标题、说明、标签和检查项" autocomplete="off">
        <button class="icon-button" v-tooltip="'退出搜索'" aria-label="退出搜索" @click="emit('navigate', 'all')"><Icon name="close" :size="16" /></button>
      </div>
      <SearchFilters v-if="store.scope === 'search'" v-model="store.searchFilters" :lists="searchLists" :tasks="store.data.tasks" />
      <div v-if="store.scope === 'search' && searchActive" class="search-summary" role="status">{{ store.visible.length }} 项结果</div>
      <form v-else-if="adding" class="quick-field" @submit.prevent="add" @click="quick?.focus()">
        <Icon name="quickAdd" :size="24" />
        <input id="quick-add" ref="quick" v-model="quickTitle" :aria-label="placeholder" :placeholder="placeholder" maxlength="500"
               autocomplete="off" aria-keyshortcuts="Alt+N" :disabled="store.expired" :readonly="store.writing === 'command'">
        <button type="button" class="text-icon quick-schedule"
                :class="{ accent: quickDay, 'date-open': quickScheduleOpen }"
                v-tooltip="'设置日期'" :aria-label="quickDay ? `新任务日期：${quickLabel}` : '新任务日期：未设置'" @click.stop="openQuickSchedule">
          <Icon name="calendar" :size="17" />{{ quickLabel }}
        </button>
        <button v-if="quickTitle.trim()" class="icon-button" :disabled="!!store.writing" v-tooltip="'添加 (Enter)'" aria-label="添加"><Icon name="enter" :size="18" /></button>
        <select v-if="listSections.length" v-model="pickedSection" class="quick-section" aria-label="新建到分区" @click.stop>
          <option value="">未分区</option>
          <option v-for="section in listSections" :key="section.id" :value="section.id">{{ section.name }}</option>
        </select>
      </form>

      <div v-if="store.viewMode === 'list'" ref="listArea" class="task-scroll" @keydown.up="step" @keydown.down="step">
        <div v-if="!store.visible.length" class="empty" role="status">
          <template v-if="store.scope === 'search'">{{ searchActive ? '没有找到匹配的任务或笔记' : '输入关键词或选择筛选条件' }}</template>
          <template v-else-if="store.scope === 'trash'">回收站为空</template>
          <template v-else-if="store.scope === 'notes'">暂无笔记</template>
          <template v-else-if="store.list">暂无任务或笔记</template>
          <template v-else>暂无任务</template>
        </div>
        <section v-for="group in viewGroups" :key="group.key" class="task-group"
                 :class="{ 'section-drop': sectionHint === group.key }"
                 @dragover="groupDragOver(group.key, $event)" @drop="groupDrop(group.key, $event)"
                 @dragleave="groupDragLeave(group.key, $event)">
          <button v-if="group.name" class="group-title" :aria-expanded="!folded.has(group.key)" @click="fold(group.key)">
            <Icon name="down" :class="{ collapsed: folded.has(group.key) }" :size="12" />
            <Icon v-if="group.key === 'starred'" name="pinned" :size="16" />
            <span class="ellipsis">{{ group.name }}</span><small>{{ group.count }}</small>
          </button>
          <button v-if="group.key === 'date:overdue'" class="text-action postpone" :disabled="!!store.writing || store.expired"
                  @click="postpone(collectTasks(group.roots))">顺延</button>
          <button v-if="group.key.startsWith('section:') && group.key !== 'section:'" class="icon-button section-edit" v-tooltip="'编辑分区'" aria-label="编辑分区"
                  @click="editSection(group.key)"><Icon name="edit" :size="14" /></button>
          <ul v-if="!folded.has(group.key)">
            <li v-for="row in group.rows" :key="row.task.id" class="task-row" :class="{
                selected: selectedId === row.task.id, completed: row.task.completed, child: !!row.task.parentId,
                'has-body': store.showBody && row.task.body, dragging: dragged === row.task.id,
                'branch-dragging': dragged && dragged !== row.task.id && draggedBranch.has(row.task.id),
                'drop-inside': dropHint?.id === row.task.id && dropHint.placement === 'inside',
                'context-row': row.context,
              }" :draggable="canDrag(row.task, group.key)"
                 :style="{ '--depth': String(row.depth), '--task-list-color': store.lists.get(row.task.listId)?.color || 'transparent' }"
                 @dragstart="dragStart(row.task, group.key, $event)" @dragend="resetDrag"
                 @contextmenu="openContext(row.task, $event)" @keydown.shift.f10="openContext(row.task, $event)"
                 @dragover="rowDragOver(row.task.id, group.key, $event)" @drop="rowDrop(row.task.id, group.key, $event)">
              <span v-if="dropHint?.id === row.task.id && (dropHint.placement === 'before' || dropHint.placement === 'after')"
                    class="drop-line" :class="dropHint.placement" aria-hidden="true"></span>
              <button v-if="row.hasChildren" type="button" class="tree-toggle"
                      :aria-expanded="!row.collapsed" :aria-label="`${row.collapsed ? '展开' : '折叠'}子任务：${row.task.title}`"
                      v-tooltip="`${row.childCount} 个子任务 · ${row.collapsed ? '展开' : '折叠'}`"
                      @click.stop="toggleSubtree(row.task.id)">
                <Icon name="down" :class="{ collapsed: row.collapsed }" :size="12" />
              </button>
              <span v-else class="tree-toggle-slot" aria-hidden="true"></span>
              <TaskCheck :task="row.task" />
              <button class="task-title" :aria-current="selectedId === row.task.id" @click="store.select(row.task.id)" @keydown="titleKey(row.task, $event)">
                <span class="task-copy">
                  <span class="ellipsis" v-tooltip="row.task.title">{{ row.task.title }}</span>
                  <small v-if="store.scope === 'search' && (!store.showBody || !row.task.body) && searchReason(row.task, store.query)" class="search-reason">命中：{{ searchReason(row.task, store.query) }}</small>
                  <small v-if="store.showBody && row.task.body" class="ellipsis">{{ row.task.body }}</small>
                </span>
                <Icon v-if="row.task.body && !store.showBody" name="text" :size="14" />
                <Icon v-if="row.task.recurrence && row.task.recurrence !== 'none'" name="repeat" :size="14" />
                <Icon v-if="row.task.reminders?.some(item => !item.delivered)" name="bell" :size="14" />
                <Icon v-if="row.task.desktopOpen" name="desktop" :size="14" class="accent" />
              </button>
              <RowTags v-if="row.task.tags?.length" :tags="row.task.tags" />
              <button v-if="!store.list && !row.task.deleted && store.lists.has(row.task.listId)" class="row-list"
                      v-tooltip="store.lists.get(row.task.listId)?.name" @click="emit('navigate', `list:${row.task.listId}`)">
                <Icon :name="store.data.inboxId === row.task.listId ? 'inbox' : row.task.kind === 'note' ? 'note' : 'list'" :size="14" />
                <span class="ellipsis">{{ store.lists.get(row.task.listId)?.name }}</span>
              </button>
              <button v-if="taskDay(row.task) && !row.task.deleted" class="row-date" :class="{ overdue: store.isActive(row.task) && taskDay(row.task) < store.today }"
                      :disabled="store.lists.get(row.task.listId)?.archived || store.conflict || store.expired" @click="schedule?.open(row.task)">
                {{ dateLabel(row.task, store.today) }}
              </button>
            </li>
          </ul>
        </section>
      </div>
      <BoardView v-else-if="store.viewMode === 'board'" ref="boardView" :groups="store.groups" :collapsed="collapsedKeys"
                 :children-collapsed="childrenCollapsedIds" :selected-task-id="props.boardDetailId || ''"
                 @toggle="fold" @toggle-subtree="toggleSubtree" @open="openBoardTask" @navigate="emit('navigate', $event)" />
      <ContextMenu ref="contextMenu" :items="contextItems" :show-header="!!contextTask && !contextTask.deleted && contextTask.kind !== 'note'" @select="runContext">
        <template #header>
          <div class="context-section-label">日期</div>
          <div class="context-quick-row">
            <button type="button" role="menuitem" data-context-nav="true" aria-label="今天" v-tooltip="'今天'" :disabled="contextBusy" @click="runContext('today')"><Icon name="quickToday" :size="22" /></button>
            <button type="button" role="menuitem" data-context-nav="true" aria-label="明天" v-tooltip="'明天'" :disabled="contextBusy" @click="runContext('tomorrow')"><Icon name="tomorrow" :size="22" /></button>
            <button type="button" role="menuitem" data-context-nav="true" aria-label="7天后" v-tooltip="'7天后'" :disabled="contextBusy" @click="runContext('nextWeek')"><Icon name="quickNextWeek" :size="22" /></button>
            <button type="button" role="menuitem" data-context-nav="true" aria-label="无日期" v-tooltip="'无日期'" :disabled="contextBusy" @click="runContext('noDate')"><Icon name="close" :size="18" /></button>
          </div>
          <div class="context-section-label">优先级</div>
          <div class="context-quick-row">
            <button v-for="value in [3, 2, 1, 0]" :key="value" type="button" role="menuitem" data-context-nav="true"
                    :aria-label="['无优先级', '低优先级', '中优先级', '高优先级'][value]"
                    v-tooltip="['无优先级', '低优先级', '中优先级', '高优先级'][value]"
                    :aria-pressed="(contextTask?.priority || 0) === value" :disabled="contextBusy" @click="runContext(`priority-${value}`)">
              <Icon name="flag" :size="20" :priority="value" />
            </button>
          </div>
        </template>
      </ContextMenu>
      <ParentPickerDialog ref="parentPicker" />
      <ChildTaskDialog ref="childDialog" />
      <ScheduleDialog ref="schedule" @quick="chooseDay" @closed="quickScheduleOpen = false" />
    </template>
  </section>
</template>
