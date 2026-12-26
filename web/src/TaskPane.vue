<script setup lang="ts">
import { computed, nextTick, ref, watch } from 'vue'
import { useTasks } from './tasks.ts'
import { dateLabel, scopeDate, shortDate, taskDay, type Scope } from './views.ts'
import ScheduleDialog from './ScheduleDialog.vue'
import Icon from './Icon.vue'
import TaskCheck from './TaskCheck.vue'
import Popup from './Popup.vue'

const props = defineProps<{ navOpen: boolean }>()
const quickTitle = defineModel<string>('quickTitle', { required: true })
const emit = defineEmits<{ toggleNav: []; navigate: [scope: Scope]; renameList: [] }>()
const store = useTasks()
const orders = [
  ['default', '默认排序', 'defaultOrder'], ['date', '按日期', 'dateOrder'],
  ['priority', '按优先级', 'priorityOrder'], ['created', '按创建时间', 'createdOrder'], ['title', '按标题', 'titleOrder'],
] as const
const listArea = ref<HTMLElement>()
const quick = ref<HTMLInputElement>()
const schedule = ref<InstanceType<typeof ScheduleDialog>>()
const pickedDay = ref<string>()
const quickDay = computed(() => pickedDay.value ?? scopeDate(store.scope, store.today))

function chooseDay(iso: string) {
  pickedDay.value = iso
  nextTick(() => quick.value?.focus())
}
const folded = ref(new Set<string>())
const target = computed(() => store.list || store.lists.get(store.data.inboxId))
const adding = computed(() => !store.list?.archived &&
  !['search', 'completed', 'abandoned', 'trash', 'notes', 'desktop', 'starred'].includes(store.scope))
const placeholder = computed(() => `添加${target.value?.kind === 'note' ? '笔记' : '任务'}至“${target.value?.name || '收集箱'}”`)
const canEditList = computed(() => store.list?.revision && store.list.id !== store.data.inboxId)

watch(() => store.scope, () => {
  pickedDay.value = undefined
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
  const added = await store.add(title, target.value?.id, undefined, quickDay.value)
  if (added) {
    pickedDay.value = undefined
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

function step(event: KeyboardEvent) {
  if (!listArea.value || !(event.target instanceof HTMLElement)) return
  const rows = Array.from(listArea.value.querySelectorAll<HTMLButtonElement>('.task-title'))
  const index = rows.indexOf(event.target as HTMLButtonElement)
  if (index < 0) return
  const next = rows[index + (event.key === 'ArrowDown' ? 1 : -1)]
  if (next) {
    event.preventDefault()
    next.focus()
    next.click()
  }
}
</script>

<template>
  <section class="tasks" aria-labelledby="view-name">
    <header class="task-header">
      <button class="icon-button" :aria-expanded="props.navOpen" aria-controls="sidebar"
              :aria-label="props.navOpen ? '收起清单' : '展开清单'" :title="props.navOpen ? '收起清单' : '展开清单'"
              @click="emit('toggleNav')"><Icon :name="props.navOpen ? 'panel' : 'expandPanel'" /></button>
      <h1 id="view-name" class="ellipsis" :title="store.heading">{{ store.heading }}</h1>
      <Popup icon="sort" label="任务排序">
        <button v-for="[key, label, icon] in orders" :key="key" :aria-pressed="store.order === key" @click="store.order = key">
          <Icon :name="icon" :size="18" />{{ label }}<span class="spacer"></span>
          <Icon v-if="store.order === key" name="check" :size="16" class="accent" />
        </button>
      </Popup>
      <Popup icon="titleMore" label="清单选项">
          <button v-if="canEditList" @click="emit('renameList')"><Icon name="edit" :size="18" />重命名清单</button>
          <button v-if="canEditList" @click="archive"><Icon name="archive" :size="18" />{{ store.list?.archived ? '取消归档' : '归档清单' }}</button>
          <button v-if="adding || ['desktop', 'starred'].includes(store.scope)" :aria-pressed="store.showCompleted"
                  @click="store.showCompleted = !store.showCompleted"><Icon :name="store.showCompleted ? 'hideDone' : 'done'" :size="18" />{{ store.showCompleted ? '隐藏已完成' : '显示已完成' }}</button>
          <button :aria-pressed="store.showBody" @click="store.showBody = !store.showBody"><Icon :name="store.showBody ? 'hideDetails' : 'text'" :size="18" />{{ store.showBody ? '隐藏说明' : '显示说明' }}</button>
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
        <input id="search" v-model="store.query" type="search" aria-label="搜索任务" placeholder="搜索标题、说明和标签" autocomplete="off">
        <button class="icon-button" title="退出搜索" aria-label="退出搜索" @click="emit('navigate', 'all')"><Icon name="close" :size="16" /></button>
      </div>
      <form v-else-if="adding" class="quick-field" @submit.prevent="add" @click="quick?.focus()">
        <Icon name="quickAdd" :size="24" />
        <input id="quick-add" ref="quick" v-model="quickTitle" :aria-label="placeholder" :placeholder="placeholder" maxlength="500"
               autocomplete="off" aria-keyshortcuts="Alt+N" :disabled="store.expired" :readonly="store.writing === 'command'">
        <button v-if="target?.kind !== 'note'" type="button" class="text-icon quick-schedule" :class="{ accent: quickDay }"
                title="设置日期" aria-label="设置日期" @click.stop="schedule?.open(undefined, quickDay)">
          <Icon name="calendar" :size="17" />{{ quickDay ? shortDate(quickDay) : '' }}
        </button>
        <button v-if="quickTitle.trim()" class="icon-button" :disabled="!!store.writing" title="添加 (Enter)" aria-label="添加"><Icon name="enter" :size="18" /></button>
      </form>

      <div ref="listArea" class="task-scroll" @keydown.up="step" @keydown.down="step">
        <div v-if="!store.visible.length" class="empty" role="status">
          <template v-if="store.scope === 'search'">{{ store.query ? '没有找到匹配的任务' : '输入关键词搜索任务' }}</template>
          <template v-else-if="store.scope === 'trash'">回收站为空</template>
          <template v-else-if="store.scope === 'notes' || store.list?.kind === 'note'">暂无笔记</template>
          <template v-else>暂无任务</template>
        </div>
        <section v-for="[key, group] in store.groups" :key="key" class="task-group">
          <button v-if="group.name" class="group-title" :aria-expanded="!folded.has(key)" @click="fold(key)">
            <Icon name="down" :class="{ collapsed: folded.has(key) }" :size="12" />
            <Icon v-if="key === 'starred'" name="pinned" :size="16" />
            <span class="ellipsis">{{ group.name }}</span><small>{{ group.tasks.length }}</small>
          </button>
          <ul v-if="!folded.has(key)">
            <li v-for="task in group.tasks" :key="task.id" class="task-row" :class="{
                selected: store.draft?.base.id === task.id, completed: task.completed, child: task.parentId,
                'has-body': store.showBody && task.body,
              }">
              <TaskCheck :task="task" />
              <button class="task-title" :aria-current="store.draft?.base.id === task.id" @click="store.select(task.id)">
                <span class="task-copy">
                  <span class="ellipsis" :title="task.title">{{ task.title }}</span>
                  <small v-if="store.showBody && task.body" class="ellipsis">{{ task.body }}</small>
                </span>
                <Icon v-if="task.body && !store.showBody" name="text" :size="14" />
                <Icon v-if="task.recurrence && task.recurrence !== 'none'" name="repeat" :size="14" />
                <Icon v-if="task.reminders?.some(item => !item.delivered)" name="bell" :size="14" />
                <Icon v-if="task.desktopOpen" name="desktop" :size="15" class="accent" />
              </button>
              <button v-if="!store.list && !task.deleted && store.lists.has(task.listId)" class="row-list"
                      :title="store.lists.get(task.listId)?.name" @click="emit('navigate', `list:${task.listId}`)">
                <Icon :name="store.data.inboxId === task.listId ? 'inbox' : task.kind === 'note' ? 'note' : 'list'" :size="15" />
                <span class="ellipsis">{{ store.lists.get(task.listId)?.name }}</span>
              </button>
              <button v-if="taskDay(task) && !task.deleted" class="row-date" :class="{ overdue: store.isActive(task) && taskDay(task) < store.today }"
                      :disabled="store.lists.get(task.listId)?.archived || store.conflict || store.expired" @click="schedule?.open(task)">
                {{ dateLabel(task, store.today) }}
              </button>
              <button v-if="!task.deleted && !store.lists.get(task.listId)?.archived" class="star icon-button" :aria-pressed="task.starred" :disabled="!!store.writing || store.expired || store.conflict"
                      :aria-label="task.starred ? '取消置顶' : '置顶'" :title="task.starred ? '取消置顶' : '置顶'"
                      @click="store.change(task, { starred: !task.starred })"><Icon name="star" :size="17" :filled="task.starred" /></button>
            </li>
          </ul>
        </section>
      </div>
      <ScheduleDialog ref="schedule" @quick="chooseDay" />
    </template>
  </section>
</template>
