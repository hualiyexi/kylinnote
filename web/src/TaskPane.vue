<script setup lang="ts">
import { computed, nextTick, ref, watch } from 'vue'
import { useTasks } from './tasks.ts'
import type { CreateSchedule, Section, Task } from './api.ts'
import { dateLabel, hasSearchCriteria, localTime, scopeDate, searchReason, shiftDay, shortDate, taskDay, type Scope } from './views.ts'
import ScheduleDialog from './ScheduleDialog.vue'
import SearchFilters from './SearchFilters.vue'
import ContextMenu, { type ContextItem } from './ContextMenu.vue'
import ParentPickerDialog from './ParentPickerDialog.vue'
import ChildTaskDialog from './ChildTaskDialog.vue'
import { copyText } from './clipboard.ts'
import { rescheduleTaskToDay } from './calendar.ts'
import Icon from './Icon.vue'
import TaskCheck from './TaskCheck.vue'
import Popup from './Popup.vue'

const props = defineProps<{ navOpen: boolean }>()
const quickTitle = defineModel<string>('quickTitle', { required: true })
const emit = defineEmits<{ toggleNav: []; navigate: [scope: Scope]; renameList: []; editSection: [listId: string, section?: Section]; editTags: [task: Task] }>()
const store = useTasks()
const orders = [
  ['default', '默认排序', 'defaultOrder'], ['date', '按日期', 'dateOrder'],
  ['priority', '按优先级', 'priorityOrder'], ['created', '按创建时间', 'createdOrder'], ['title', '按标题', 'titleOrder'],
] as const
const listArea = ref<HTMLElement>()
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
  if (listArea.value) listArea.value.scrollTop = 0
})
watch(() => store.draft?.base.id, async () => {
  await nextTick()
  listArea.value?.querySelector('.selected')?.scrollIntoView({ block: 'nearest' })
})

function fold(key: string) {
  if (folded.value.has(key)) folded.value.delete(key)
  else folded.value.add(key)
}

async function add() {
  const title = quickTitle.value
  if (!title.trim()) return
  const added = await store.add(title, target.value?.id, undefined, quickDay.value, pickedSection.value || undefined,
    pickedSchedule.value)
  if (added) {
    pickedSchedule.value = undefined
    if (quickTitle.value === title) quickTitle.value = ''
    folded.value.delete(`list:${added.listId}`)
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
const contextTask = ref<Task>()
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
  contextTask.value = task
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
const sortable = computed(() => store.order === 'default' && (store.scope === 'all' || store.scope.startsWith('list:')))

function canDrag(task: Task) {
  return sortable.value && !store.writing && !store.conflict && !store.expired && !task.deleted && !task.completed &&
    task.status !== 'abandoned' && !store.lists.get(task.listId)?.archived
}

function dragStart(task: Task, event: DragEvent) {
  if (!canDrag(task)) return event.preventDefault()
  dragged.value = task.id
  if (event.dataTransfer) {
    event.dataTransfer.effectAllowed = 'move'
    event.dataTransfer.setData('text/plain', task.id)
  }
}

function dragOver(task: Task, event: DragEvent) {
  const source = store.tasks.get(dragged.value)
  if (!source || source.listId !== task.listId || !canDrag(task)) return
  event.preventDefault()
  if (event.dataTransfer) event.dataTransfer.dropEffect = 'move'
}

async function drop(target: Task, group: Task[], event: DragEvent) {
  const source = store.tasks.get(dragged.value)
  dragged.value = ''
  if (!source || source.listId !== target.listId) return
  event.preventDefault()
  if (source.id === target.id) return
  const ordered = group.map(task => task.id).filter(id => id !== source.id)
  let index = ordered.indexOf(target.id)
  const row = event.currentTarget as HTMLElement
  if (event.clientY > row.getBoundingClientRect().top + row.offsetHeight / 2) ++index
  ordered.splice(index, 0, source.id)
  if (ordered.every((id, position) => id === group[position]?.id)) return
  await store.moveTask(source.id, ordered, `list:${source.listId}`)
}
</script>

<template>
  <section class="tasks" aria-labelledby="view-name">
    <header class="task-header">
      <button class="icon-button" :aria-expanded="props.navOpen" aria-controls="sidebar"
              :aria-label="props.navOpen ? '收起清单' : '展开清单'" v-tooltip="props.navOpen ? '收起清单' : '展开清单'"
              @click="emit('toggleNav')"><Icon :name="props.navOpen ? 'panel' : 'expandPanel'" /></button>
      <h1 id="view-name" class="ellipsis" v-tooltip="store.heading">{{ store.heading }}</h1>
      <Popup icon="sort" label="任务排序">
        <button v-for="[key, label, icon] in orders" :key="key" :aria-pressed="store.order === key" @click="store.order = key">
          <Icon :name="icon" :size="18" />{{ label }}<span class="spacer"></span>
          <Icon v-if="store.order === key" name="check" :size="16" class="accent" />
        </button>
      </Popup>
      <Popup icon="titleMore" label="清单选项">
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

      <div ref="listArea" class="task-scroll" @keydown.up="step" @keydown.down="step">
        <div v-if="!store.visible.length" class="empty" role="status">
          <template v-if="store.scope === 'search'">{{ searchActive ? '没有找到匹配的任务或笔记' : '输入关键词或选择筛选条件' }}</template>
          <template v-else-if="store.scope === 'trash'">回收站为空</template>
          <template v-else-if="store.scope === 'notes'">暂无笔记</template>
          <template v-else-if="store.list">暂无任务或笔记</template>
          <template v-else>暂无任务</template>
        </div>
        <section v-for="[key, group] in store.groups" :key="key" class="task-group">
          <button v-if="group.name" class="group-title" :aria-expanded="!folded.has(key)" @click="fold(key)">
            <Icon name="down" :class="{ collapsed: folded.has(key) }" :size="12" />
            <Icon v-if="key === 'starred'" name="pinned" :size="16" />
            <span class="ellipsis">{{ group.name }}</span><small>{{ group.tasks.length }}</small>
          </button>
          <button v-if="key === '0'" class="text-action postpone" :disabled="!!store.writing || store.expired"
                  @click="postpone(group.tasks)">顺延</button>
          <button v-if="key.startsWith('section:')" class="icon-button section-edit" v-tooltip="'编辑分区'" aria-label="编辑分区"
                  @click="editSection(key)"><Icon name="edit" :size="14" /></button>
          <ul v-if="!folded.has(key)">
            <li v-for="task in group.tasks" :key="task.id" class="task-row" :class="{
                selected: store.draft?.base.id === task.id, completed: task.completed, child: task.parentId,
                'has-body': store.showBody && task.body, dragging: dragged === task.id,
              }" :draggable="canDrag(task)" :style="{ '--task-list-color': store.lists.get(task.listId)?.color || 'transparent' }"
                 @dragstart="dragStart(task, $event)" @dragend="dragged = ''"
                 @contextmenu="openContext(task, $event)" @keydown.shift.f10="openContext(task, $event)"
                 @dragover="dragOver(task, $event)" @drop="drop(task, group.tasks, $event)">
              <TaskCheck :task="task" />
              <button class="task-title" :aria-current="store.draft?.base.id === task.id" @click="store.select(task.id)" @keydown="titleKey(task, $event)">
                <span class="task-copy">
                  <span class="ellipsis" v-tooltip="task.title">{{ task.title }}</span>
                  <small v-if="store.scope === 'search' && (!store.showBody || !task.body) && searchReason(task, store.query)" class="search-reason">命中：{{ searchReason(task, store.query) }}</small>
                  <small v-if="store.showBody && task.body" class="ellipsis">{{ task.body }}</small>
                </span>
                <Icon v-if="task.body && !store.showBody" name="text" :size="14" />
                <Icon v-if="task.recurrence && task.recurrence !== 'none'" name="repeat" :size="14" />
                <Icon v-if="task.reminders?.some(item => !item.delivered)" name="bell" :size="14" />
                <Icon v-if="task.desktopOpen" name="desktop" :size="15" class="accent" />
              </button>
              <button v-if="!store.list && !task.deleted && store.lists.has(task.listId)" class="row-list"
                      v-tooltip="store.lists.get(task.listId)?.name" @click="emit('navigate', `list:${task.listId}`)">
                <Icon :name="store.data.inboxId === task.listId ? 'inbox' : task.kind === 'note' ? 'note' : 'list'" :size="15" />
                <span class="ellipsis">{{ store.lists.get(task.listId)?.name }}</span>
              </button>
              <button v-if="taskDay(task) && !task.deleted" class="row-date" :class="{ overdue: store.isActive(task) && taskDay(task) < store.today }"
                      :disabled="store.lists.get(task.listId)?.archived || store.conflict || store.expired" @click="schedule?.open(task)">
                {{ dateLabel(task, store.today) }}
              </button>
              <button v-if="!task.deleted && !store.lists.get(task.listId)?.archived" class="star icon-button" :aria-pressed="task.starred" :disabled="!!store.writing || store.expired || store.conflict"
                      :aria-label="task.starred ? '取消置顶' : '置顶'" v-tooltip="task.starred ? '取消置顶' : '置顶'"
                      @click="store.change(task, { starred: !task.starred })"><Icon name="star" :size="17" :filled="task.starred" /></button>
            </li>
          </ul>
        </section>
      </div>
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
