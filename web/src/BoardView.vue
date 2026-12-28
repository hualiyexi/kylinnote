<script setup lang="ts">
import { computed, getCurrentInstance, nextTick, onBeforeUnmount, onMounted, ref, watch, type ComponentPublicInstance } from 'vue'
import { useTasks } from './tasks.ts'
import type { Task } from './api.ts'
import { dateLabel, flattenTree, lockedProjectionIds, projectTree, shiftDay, supportedGroups, taskDay, type Scope, type TreeRow } from './views.ts'
import { rescheduleTaskToDay } from './calendar.ts'
import { copyText } from './clipboard.ts'
import { tagTone } from './tags.ts'
import {
  boardDropOnCard, boardDropOnColumn, boardSectionCreationListId, buildBoardColumns,
  canDragBoardCard, flattenBoardTree, type BoardColumn, type BoardDropAction,
  type BoardDropContext, type BoardGroupInput,
} from './board.ts'
import Icon from './Icon.vue'
import TaskCheck from './TaskCheck.vue'
import Popup from './Popup.vue'
import ContextMenu, { type ContextItem } from './ContextMenu.vue'
import ScheduleDialog from './ScheduleDialog.vue'
import SectionDialog from './SectionDialog.vue'
import ChildTaskDialog from './ChildTaskDialog.vue'
import ParentPickerDialog from './ParentPickerDialog.vue'
import TagDialog from './TagDialog.vue'
import './board.css'

// Embedded by TaskPane below the common header and common quick-add.
// groups / collapsed / childrenCollapsed are supplied by TaskPane; all three
// have standalone fallbacks so the component also works mounted directly.
const props = defineProps<{
  groups?: readonly BoardGroupInput[]
  collapsed?: string[]
  childrenCollapsed?: string[]
  selectedTaskId?: string
}>()
const emit = defineEmits<{
  toggle: [key: string]
  toggleSubtree: [id: string]
  open: [id: string, card: HTMLElement]
  navigate: [scope: Scope]
}>()

const store = useTasks()
const vm = getCurrentInstance()

function hasListener(name: string): boolean {
  const vnodeProps = vm?.vnode.props
  return !!(vnodeProps && vnodeProps[name])
}

const localCollapsed = ref<string[]>([])
const localChildrenCollapsed = ref<string[]>([])
const collapsedSet = computed(() => new Set(props.collapsed !== undefined ? props.collapsed : localCollapsed.value))
const childrenCollapsedIds = computed(() => props.childrenCollapsed !== undefined
  ? props.childrenCollapsed : localChildrenCollapsed.value)
const selectedId = computed(() => props.selectedTaskId ?? store.draft?.base.id ?? '')

const effectiveGroup = computed(() => {
  const supported = supportedGroups(store.scope)
  return supported.includes(store.group) ? store.group : 'default'
})

const columns = computed(() => buildBoardColumns({
  groups: props.groups,
  fallbackTasks: store.visible,
  scope: store.scope,
  groupBy: effectiveGroup.value,
  heading: store.heading,
  today: store.today,
  order: store.order,
  lists: store.lists,
  sections: store.sections,
  inboxId: store.data.inboxId,
}))

// Exact same projection arguments as store.groups (TaskPane passes store.groups).
// Official TreeNode forest + flattenTree keeps visible children, context/orphan
// flags and non-context group counts identical to TaskPane's list projection.
const projectedGroups = computed(() => projectTree(store.visible, store.scope, store.lists, store.today,
  store.order, store.sections, store.data.tasks, store.group))
const projectedByKey = computed(() => new Map(projectedGroups.value.map(group => [group.key, group])))
const lockedSet = computed(() => new Set(lockedProjectionIds(projectedGroups.value)))

function fallbackRows(tasks: readonly Task[], collapsedIds: readonly string[]): TreeRow[] {
  return flattenBoardTree(tasks, collapsedIds, store.data.tasks, store.order).map(row => ({
    ...row, context: false, orphan: false,
  }))
}

const rowsByColumn = computed(() => {
  const map = new Map<string, TreeRow[]>()
  for (const column of columns.value) {
    const group = projectedByKey.value.get(column.key)
    map.set(column.key, group
      ? flattenTree(group.roots, childrenCollapsedIds.value)
      : fallbackRows(column.tasks, childrenCollapsedIds.value))
  }
  return map
})

function cardStacksFor(columnKey: string) {
  const stacks: TreeRow[][] = []
  for (const row of rowsByColumn.value.get(columnKey) || []) {
    if (!row.depth || !stacks.length) stacks.push([row])
    else stacks[stacks.length - 1].push(row)
  }
  return stacks
}

function countFor(columnKey: string) {
  const group = projectedByKey.value.get(columnKey)
  if (group) return group.count
  return columns.value.find(column => column.key === columnKey)?.tasks.length ?? 0
}

const createGroupListId = computed(() => boardSectionCreationListId(columns.value, store.lists, store.data.inboxId))

const orders = [
  ['default', '默认排序', 'defaultOrder'], ['date', '按日期', 'dateOrder'],
  ['priority', '按优先级', 'priorityOrder'], ['created', '按创建时间', 'createdOrder'], ['title', '按标题', 'titleOrder'],
] as const

function isGroupCollapsed(key: string) {
  return collapsedSet.value.has(key)
}

function toggleGroup(key: string) {
  if (hasListener('onToggle')) {
    emit('toggle', key)
    return
  }
  const next = new Set(localCollapsed.value)
  if (next.has(key)) next.delete(key)
  else next.add(key)
  localCollapsed.value = Array.from(next)
}

function toggleSubtree(id: string) {
  if (hasListener('onToggleSubtree')) {
    emit('toggleSubtree', id)
    return
  }
  const next = new Set(localChildrenCollapsed.value)
  if (next.has(id)) next.delete(id)
  else next.add(id)
  localChildrenCollapsed.value = Array.from(next)
}

function openCard(id: string, event: MouseEvent) {
  const target = event.target
  const card = event.currentTarget
  if (!(target instanceof Element) || !(card instanceof HTMLElement) || event.defaultPrevented) return
  if (target.closest('button, a, input, select, textarea') && !target.closest('.board-card-open')) return
  if (hasListener('onOpen')) emit('open', id, card)
  else void store.select(id)
}

async function openList(listId: string) {
  const scope = `list:${listId}` as const
  if (hasListener('onNavigate')) emit('navigate', scope)
  else await store.navigate(scope)
}

// ---------------------------------------------------------------------------
// Inline quick add per column (real store.add into section / list container)
// ---------------------------------------------------------------------------
const quickDrafts = ref<Record<string, string>>({})
const quickInputs = new Map<string, HTMLInputElement>()

function setQuickInput(key: string, el: Element | ComponentPublicInstance | null) {
  if (el instanceof HTMLInputElement) quickInputs.set(key, el)
  else quickInputs.delete(key)
}

async function focusQuickAdd(column: BoardColumn) {
  if (column.canQuickAdd && isGroupCollapsed(column.key)) {
    toggleGroup(column.key)
    await nextTick()
  }
  const input = quickInputs.get(column.key)
  if (input) {
    input.focus()
    input.scrollIntoView({ block: 'nearest' })
    return
  }
  // No column quick add (non-movable grouping): open task creation via existing list target.
  if (!store.list && column.listId) return void openList(column.listId)
}

async function submitQuick(column: BoardColumn) {
  const title = (quickDrafts.value[column.key] || '').trim()
  if (!title || store.writing || store.expired) return
  const sectionId = column.kind === 'section' ? column.sectionId : undefined
  const kind = store.scope === 'notes' ? 'note' : 'task'
  const added = await store.add(title, column.listId || undefined, undefined, undefined, sectionId || undefined,
    undefined, kind)
  if (!added) return
  quickDrafts.value[column.key] = ''
  // If this column was locally collapsed (standalone mode), unfold so new card shows.
  if (props.collapsed === undefined && localCollapsed.value.includes(column.key)) {
    localCollapsed.value = localCollapsed.value.filter(key => key !== column.key)
  }
  await nextTick()
  quickInputs.get(column.key)?.focus()
}

// ---------------------------------------------------------------------------
// +新分组 (real section creation via store.saveSection)
// ---------------------------------------------------------------------------
const creatingGroup = ref(false)
const newGroupName = ref('')
const newGroupInput = ref<HTMLInputElement>()
const newGroupWrap = ref<HTMLElement>()
const hasQuickDraft = computed(() => !!newGroupName.value || Object.values(quickDrafts.value).some(Boolean))
defineExpose({ hasQuickDraft })

async function startNewGroup() {
  if (!createGroupListId.value) return
  creatingGroup.value = true
  await nextTick()
  newGroupWrap.value?.scrollIntoView({ block: 'nearest', inline: 'nearest' })
  newGroupInput.value?.focus()
}

function cancelNewGroup() {
  creatingGroup.value = false
  newGroupName.value = ''
}

async function submitNewGroup() {
  const name = newGroupName.value.trim()
  if (!name || !createGroupListId.value || store.writing) return
  if (await store.saveSection(createGroupListId.value, name)) {
    cancelNewGroup()
  }
}

// ---------------------------------------------------------------------------
// Section & schedule dialogs, column actions
// ---------------------------------------------------------------------------
const sectionDialog = ref<InstanceType<typeof SectionDialog>>()
const schedule = ref<InstanceType<typeof ScheduleDialog>>()

function editSection(column: BoardColumn) {
  if (!column.listId) return
  void sectionDialog.value?.open(column.listId, column.section)
}

async function removeSection(column: BoardColumn) {
  if (!column.section) return
  if (!window.confirm(`删除分区「${column.section.name}」？分区内的任务和笔记会保留并移到未分组。`)) return
  await store.removeSection(column.section)
}

function postponeOverdue(column: BoardColumn) {
  const tasks = column.tasks.filter(task => taskDay(task) && taskDay(task) < store.today)
  if (!tasks.length) return
  void store.postpone(tasks.map(task => task.id))
}

// ---------------------------------------------------------------------------
// Card / column drag & drop using dropTaskIntent + captured dragstart version
// ---------------------------------------------------------------------------
const draggedId = ref('')
const draggedColumnKey = ref('')
// Captured at dragstart: background snapshot changes must make stale intents 409
// rather than applying old intent onto a new sibling domain.
const dragVersion = ref('')
const dropHint = ref<
  { type: 'card'; id: string; side: 'before' | 'after' } | { type: 'column'; key: string } | null
>(null)

function dropContext(version: string): BoardDropContext {
  return {
    version,
    order: store.order,
    scope: store.scope,
    busy: !!store.writing || store.conflict || store.expired,
    lists: store.lists,
    sections: store.sections,
    allTasks: store.data.tasks,
    lockedIds: lockedSet.value,
  }
}

function canDrag(task: Task, column: BoardColumn) {
  return canDragBoardCard(task, column, dropContext(store.dropVersion || ''))
}

function resetDrag() {
  draggedId.value = ''
  draggedColumnKey.value = ''
  dragVersion.value = ''
  dropHint.value = null
}

function dragStart(column: BoardColumn, task: Task, event: DragEvent) {
  if (!canDrag(task, column)) {
    event.preventDefault()
    return
  }
  draggedId.value = task.id
  draggedColumnKey.value = column.key
  dragVersion.value = store.dropVersion || ''
  dropHint.value = null
  if (event.dataTransfer) {
    event.dataTransfer.effectAllowed = 'move'
    event.dataTransfer.setData('text/plain', task.id)
  }
}

function sideForEvent(event: DragEvent): 'before' | 'after' {
  const rect = (event.currentTarget as HTMLElement).getBoundingClientRect()
  return event.clientY < rect.top + rect.height / 2 ? 'before' : 'after'
}

function cardDragOver(column: BoardColumn, rowTask: Task, event: DragEvent) {
  // Never bubble card hovers into column body section drops or App.vue's file drop.
  event.stopPropagation()
  const source = store.tasks.get(draggedId.value)
  if (!source || source.id === rowTask.id || !dragVersion.value) {
    if (dropHint.value) dropHint.value = null
    return
  }
  const side = sideForEvent(event)
  const action = boardDropOnCard(source, rowTask, side, column, dropContext(dragVersion.value))
  if (!action) {
    if (dropHint.value) dropHint.value = null
    if (event.dataTransfer) event.dataTransfer.dropEffect = 'none'
    return
  }
  event.preventDefault()
  if (event.dataTransfer) event.dataTransfer.dropEffect = 'move'
  if (dropHint.value?.type !== 'card' || dropHint.value.id !== rowTask.id || dropHint.value.side !== side) {
    dropHint.value = { type: 'card', id: rowTask.id, side }
  }
}

async function runDropAction(source: Task, action: BoardDropAction) {
  // Drop paths only ever emit versioned dropTaskIntent payloads; cross-list
  // moves live exclusively on the context-menu command (store.change by revision).
  if (!action.intent.version) return
  await store.dropTaskIntent(source.id, action.intent)
}

async function cardDrop(column: BoardColumn, rowTask: Task, event: DragEvent) {
  event.preventDefault()
  event.stopPropagation()
  const sourceId = draggedId.value
  const version = dragVersion.value
  const source = store.tasks.get(sourceId)
  const side = sideForEvent(event)
  const action = source && version
    ? boardDropOnCard(source, rowTask, side, column, dropContext(version)) : null
  resetDrag()
  if (source && action) await runDropAction(source, action)
}

function columnDragOver(column: BoardColumn, event: DragEvent) {
  // Card handlers stopPropagation, so reaching column means pointer is over non-card area.
  const source = store.tasks.get(draggedId.value)
  if (!source || !dragVersion.value) return
  const action = boardDropOnColumn(source, column, dropContext(dragVersion.value))
  if (!action) {
    if (dropHint.value && (dropHint.value.type !== 'column' || dropHint.value.key === column.key)) dropHint.value = null
    if (event.dataTransfer) event.dataTransfer.dropEffect = 'none'
    return
  }
  event.preventDefault()
  if (event.dataTransfer) event.dataTransfer.dropEffect = 'move'
  if (dropHint.value?.type !== 'column' || dropHint.value.key !== column.key) {
    dropHint.value = { type: 'column', key: column.key }
  }
}

function columnDragLeave(column: BoardColumn, event: DragEvent) {
  const current = event.currentTarget as HTMLElement
  if (event.relatedTarget instanceof Node && current.contains(event.relatedTarget)) return
  if (dropHint.value?.type === 'column' && dropHint.value.key === column.key) dropHint.value = null
}

async function columnDrop(column: BoardColumn, event: DragEvent) {
  if (event.defaultPrevented) return
  event.preventDefault()
  event.stopPropagation()
  const source = store.tasks.get(draggedId.value)
  const version = dragVersion.value
  const action = source && version ? boardDropOnColumn(source, column, dropContext(version)) : null
  resetDrag()
  if (source && action) await runDropAction(source, action)
}

watch(() => [store.scope, store.viewMode], resetDrag)

onMounted(() => window.addEventListener('blur', resetDrag))
onBeforeUnmount(() => window.removeEventListener('blur', resetDrag))

// ---------------------------------------------------------------------------
// Context menu & real task actions (reuses store commands and dialogs)
// ---------------------------------------------------------------------------
const contextMenu = ref<InstanceType<typeof ContextMenu>>()
const parentPicker = ref<InstanceType<typeof ParentPickerDialog>>()
const childDialog = ref<InstanceType<typeof ChildTaskDialog>>()
const tagDialog = ref<InstanceType<typeof TagDialog>>()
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
    id: 'abandon', label: task.status === 'abandoned' ? '恢复为待办' : '放弃',
    icon: task.status === 'abandoned' ? 'restore' : 'abandoned', disabled,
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
    { id: 'convert', label: task.kind === 'note' ? '转换为任务' : '转换为笔记',
      icon: task.kind === 'note' ? 'convertNote' : 'convertTask', disabled: disabled || hasChildren || !!task.parentId },
    { id: 'delete', label: '删除', icon: 'trash', danger: true, disabled },
  )
  return result
})

function openContext(task: Task, event: MouseEvent | KeyboardEvent) {
  contextTaskId.value = task.id
  void contextMenu.value?.open(event)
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
  if (id === 'tags') return void await tagDialog.value?.open(task)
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

function canEditTaskDate(task: Task) {
  return !task.deleted && !store.lists.get(task.listId)?.archived && !store.conflict && !store.expired
}

function cardIndent(depth: number) {
  return { paddingLeft: `${4 + Math.min(depth, 5) * 14}px` }
}

function hasCardMeta(task: Task) {
  return !!(dateLabel(task, store.today) || (!store.list && store.lists.has(task.listId)) || task.tags?.length)
}

function taskListName(task: Task) {
  return store.lists.get(task.listId)?.name || ''
}
</script>

<template>
  <section class="board-view" aria-label="看板视图">
    <div v-if="store.order !== 'default'" class="board-fixed-sort-bar" role="note">
      <Icon name="sort" :size="14" />
      <span class="board-fixed-sort-text">当前为「{{ orders.find(o => o[0] === store.order)?.[1] || '固定排序' }}」，手动拖拽插入已停用</span>
      <button type="button" class="text-action" @click="store.setOrder('default')">切回默认排序</button>
    </div>

    <div v-if="!columns.length" class="empty" role="status">暂无任务</div>

    <div v-else class="board-scroll" role="region" aria-label="任务分组" tabindex="0" @dragend="resetDrag">
      <section v-for="column in columns" :key="column.key" class="board-column"
               :class="{ 'board-column-collapsed': isGroupCollapsed(column.key), 'section-drop': dropHint?.type === 'column' && dropHint.key === column.key }"
               :data-column-key="column.key" :data-column-kind="column.kind"
               @dragover="columnDragOver(column, $event)" @dragleave="columnDragLeave(column, $event)"
               @drop="columnDrop(column, $event)">
        <header class="board-column-header">
          <button type="button" class="board-column-toggle" :aria-expanded="!isGroupCollapsed(column.key)"
                  :aria-label="`${column.name} ${countFor(column.key)}，${isGroupCollapsed(column.key) ? '展开' : '折叠'}分组`"
                  @click="toggleGroup(column.key)">
            <Icon name="down" :size="12" :class="{ collapsed: isGroupCollapsed(column.key) }" />
            <Icon v-if="column.kind === 'starred'" name="pinned" :size="14" class="board-column-kind-icon" />
            <span class="board-column-name ellipsis" v-tooltip="column.name">{{ column.name }}</span>
            <small class="board-column-count">{{ countFor(column.key) }}</small>
          </button>
          <button v-if="column.key === 'date:overdue' && column.tasks.length" type="button" class="text-action board-postpone"
                  :disabled="!!store.writing || store.expired" v-tooltip="'将已过期任务顺延至今天'" @click="postponeOverdue(column)">顺延</button>
          <button v-if="column.canQuickAdd" type="button" class="icon-button board-column-add"
                  :aria-label="`在${column.name}中添加任务`" v-tooltip="'添加任务'" @click="focusQuickAdd(column)">
            <Icon name="plus" :size="16" />
          </button>
          <Popup viewport panel-class="board-column-popup" icon="titleMore" :size="16" class="board-column-more" :label="`${column.name}分组选项`">
            <button v-if="column.canQuickAdd" type="button" class="board-menu-item" @click="focusQuickAdd(column)">
              <Icon name="plus" :size="16" /><span>添加任务</span>
            </button>
            <button v-if="column.kind === 'section' && column.section" type="button" class="board-menu-item" @click="editSection(column)">
              <Icon name="edit" :size="16" /><span>重命名分区</span>
            </button>
            <button v-if="createGroupListId" type="button" class="board-menu-item" @click="startNewGroup">
              <Icon name="plus" :size="16" /><span>新建分组</span>
            </button>
            <button v-if="column.kind === 'list' && column.listId" type="button" class="board-menu-item" @click="openList(column.listId)">
              <Icon name="list" :size="16" /><span>打开清单</span>
            </button>
            <button type="button" class="board-menu-item" :aria-pressed="store.order === 'default'" @click="store.setOrder('default')">
              <Icon name="defaultOrder" :size="16" /><span>默认排序</span>
              <Icon v-if="store.order === 'default'" name="check" :size="14" class="accent board-menu-check" />
            </button>
            <button v-for="[key, label, icon] in orders.slice(1)" :key="key" type="button" class="board-menu-item"
                    :aria-pressed="store.order === key" @click="store.setOrder(key)">
              <Icon :name="icon" :size="16" /><span>{{ label }}</span>
              <Icon v-if="store.order === key" name="check" :size="14" class="accent board-menu-check" />
            </button>
            <div v-if="column.kind === 'section' && column.section" class="context-separator" role="separator"></div>
            <button v-if="column.kind === 'section' && column.section" type="button" class="board-menu-item danger-action" @click="removeSection(column)">
              <Icon name="trash" :size="16" /><span>删除分区</span>
            </button>
          </Popup>
        </header>

        <div v-if="!isGroupCollapsed(column.key)" class="board-column-body">
          <div v-if="!cardStacksFor(column.key).length" class="board-column-empty">
            {{ column.kind === 'date' || column.kind === 'priority' ? '暂无任务' : '拖拽任务到此或点击下方添加' }}
          </div>
          <div v-for="stack in cardStacksFor(column.key)" :key="stack[0].task.id" class="board-card-stack"
               :class="{ 'context-stack': stack[0].context }">
          <article v-for="node in stack" :key="node.task.id" class="board-card"
                   :class="{
                     selected: selectedId === node.task.id,
                     completed: node.task.completed,
                     dragging: draggedId === node.task.id,
                     'is-child': node.depth > 0,
                     'is-context': node.context, 'is-orphan': node.orphan,
                     'drop-before': dropHint?.type === 'card' && dropHint.id === node.task.id && dropHint.side === 'before',
                     'drop-after': dropHint?.type === 'card' && dropHint.id === node.task.id && dropHint.side === 'after',
                   }"
                   :style="cardIndent(node.depth)" :data-task-id="node.task.id" :draggable="canDrag(node.task, column)"
                   @dragstart="dragStart(column, node.task, $event)"
                   @dragover="cardDragOver(column, node.task, $event)" @drop="cardDrop(column, node.task, $event)"
                   @click="openCard(node.task.id, $event)"
                   @contextmenu="openContext(node.task, $event)" @keydown.shift.f10="openContext(node.task, $event)">
            <span v-if="dropHint?.type === 'card' && dropHint.id === node.task.id" class="board-drop-line" :class="dropHint.side" aria-hidden="true"></span>
            <div class="board-card-main">
              <button v-if="node.hasChildren" type="button" class="board-card-arrow"
                      :aria-expanded="!node.collapsed" :aria-label="`${node.collapsed ? '展开' : '折叠'}子任务：${node.task.title}`"
                      v-tooltip="`${node.childCount} 个子任务 · ${node.collapsed ? '展开' : '折叠'}`"
                      @click.stop="toggleSubtree(node.task.id)">
                <Icon name="down" :size="12" :class="{ collapsed: node.collapsed }" />
              </button>
              <span v-else class="board-card-arrow-slot" aria-hidden="true"></span>
              <TaskCheck :task="node.task" />
              <button type="button" class="board-card-open" aria-haspopup="dialog"
                      :aria-current="selectedId === node.task.id ? 'true' : undefined">
                <span class="board-card-title" v-tooltip="node.task.title">{{ node.task.title }}</span>
              </button>
              <span class="board-card-icons">
                <Icon v-if="node.task.body && !store.showBody" name="text" :size="13" />
                <Icon v-if="node.task.recurrence && node.task.recurrence !== 'none'" name="repeat" :size="13" />
                <Icon v-if="node.task.reminders?.some(item => !item.delivered)" name="bell" :size="13" />
              </span>
            </div>
            <div v-if="hasCardMeta(node.task)" class="board-card-meta">
              <button v-if="dateLabel(node.task, store.today) && !node.task.deleted" type="button" class="board-card-date"
                      :class="{ overdue: store.isActive(node.task) && taskDay(node.task) < store.today }"
                      :disabled="!canEditTaskDate(node.task)" :aria-label="`设置日期：${dateLabel(node.task, store.today)}`"
                      v-tooltip="'设置日期'" @click.stop="schedule?.open(node.task)">
                <Icon name="calendar" :size="12" /><span class="ellipsis">{{ dateLabel(node.task, store.today) }}</span>
              </button>
              <span v-if="!store.list && store.lists.has(node.task.listId)" class="board-card-list"
                    v-tooltip="taskListName(node.task)">
                <span v-if="store.lists.get(node.task.listId)?.color" class="board-card-list-dot"
                      :style="{ backgroundColor: store.lists.get(node.task.listId)?.color || '' }"></span>
                <span class="ellipsis">{{ taskListName(node.task) }}</span>
              </span>
              <span v-if="node.task.tags?.length" class="board-card-tags">
                <span v-for="tag in node.task.tags.slice(0, 2)" :key="tag" class="tag-chip board-card-tag" :data-tone="tagTone(tag)">
                  <span class="tag-chip-text">{{ tag }}</span>
                </span>
              </span>
            </div>
          </article>
          </div>

          <form v-if="column.canQuickAdd" class="board-column-quick"
                @submit.prevent="submitQuick(column)" @click="quickInputs.get(column.key)?.focus()">
            <Icon name="plus" :size="14" />
            <input :ref="el => setQuickInput(column.key, el)" v-model="quickDrafts[column.key]" type="text"
                   :aria-label="`快速添加到${column.name}`" placeholder="添加任务" maxlength="500" autocomplete="off"
                   :disabled="store.expired" :readonly="store.writing === 'command'">
            <button v-if="quickDrafts[column.key]?.trim()" type="submit" class="icon-button board-quick-submit"
                    :disabled="!!store.writing" aria-label="确认添加任务" v-tooltip="'添加 (Enter)'">
              <Icon name="enter" :size="15" />
            </button>
          </form>
        </div>
      </section>

      <div v-if="createGroupListId" ref="newGroupWrap" class="board-new-group">
        <form v-if="creatingGroup" class="board-new-group-form" @submit.prevent="submitNewGroup">
          <input ref="newGroupInput" v-model="newGroupName" type="text" aria-label="新分组名称" placeholder="分组名称"
                 maxlength="64" autocomplete="off" :disabled="!!store.writing" @keydown.esc.stop.prevent="cancelNewGroup">
          <div class="board-new-group-actions">
            <button type="submit" class="primary" :disabled="!newGroupName.trim() || !!store.writing">添加</button>
            <button type="button" class="plain" @click="cancelNewGroup">取消</button>
          </div>
        </form>
        <button v-else type="button" class="board-new-group-trigger" aria-label="+新分组" @click="startNewGroup">
          <Icon name="plus" :size="16" /><span>新分组</span>
        </button>
      </div>
    </div>

    <ScheduleDialog ref="schedule" />
    <SectionDialog ref="sectionDialog" />
    <ChildTaskDialog ref="childDialog" />
    <ParentPickerDialog ref="parentPicker" />
    <TagDialog ref="tagDialog" />
    <ContextMenu ref="contextMenu" :items="contextItems" :show-header="!!contextTask && !contextTask.deleted && contextTask.kind !== 'note'"
                 label="任务操作" @select="runContext">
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
  </section>
</template>
