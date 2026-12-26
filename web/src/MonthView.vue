<script setup lang="ts">
import { computed, nextTick, ref } from 'vue'
import { useTasks } from './tasks.ts'
import { shiftDay, shiftMonth, shortDate } from './views.ts'
import { monthTasks } from './month.ts'
import Icon from './Icon.vue'
import Popup from './Popup.vue'
import TaskCheck from './TaskCheck.vue'

defineProps<{ navOpen: boolean }>()
const emit = defineEmits<{ toggleNav: [] }>()
const store = useTasks()
const month = ref(store.today)
const cursor = ref(store.today)
const days = computed(() => monthTasks(month.value, store.visible))
const grid = ref<HTMLElement>()
const dialog = ref<HTMLDialogElement>()
const opened = ref('')
const title = ref('')
const previewCount = 2

async function show(date: string, keyboard = false) {
  if (!keyboard || !days.value.has(date)) month.value = date
  cursor.value = date
  await nextTick()
  const target = grid.value?.querySelector<HTMLButtonElement>('.day-open[tabindex="0"]')
  if (keyboard) target?.focus()
  target?.scrollIntoView({ block: 'nearest' })
}

function step(event: KeyboardEvent, day: string) {
  const offsets: Record<string, number> = { ArrowLeft: -1, ArrowRight: 1, ArrowUp: -7, ArrowDown: 7 }
  if (!offsets[event.key] || event.altKey || event.ctrlKey || event.metaKey) return
  event.preventDefault()
  void show(shiftDay(day, offsets[event.key]), true)
}

async function open(day: string) {
  if (!await store.flush()) return
  opened.value = day
  title.value = ''
  store.commandError = ''
  await nextTick()
  dialog.value?.showModal()
}

async function add() {
  if (await store.add(title.value, store.data.inboxId, undefined, opened.value)) dialog.value?.close()
}

async function select(id: string) {
  if (await store.select(id)) dialog.value?.close()
}
</script>

<template>
  <section class="tasks month-view" aria-labelledby="view-name">
    <header class="task-header">
      <button class="icon-button" :aria-expanded="navOpen" aria-controls="sidebar"
              :aria-label="navOpen ? '收起清单' : '展开清单'" :title="navOpen ? '收起清单' : '展开清单'"
              @click="emit('toggleNav')"><Icon :name="navOpen ? 'panel' : 'expandPanel'" /></button>
      <h1 id="view-name" class="ellipsis" aria-live="polite">{{ month.slice(0, 4) }}年{{ Number(month.slice(5, 7)) }}月</h1>
      <button class="icon-button flipped" aria-label="上一月" title="上一月" @click="show(shiftMonth(month, -1))"><Icon name="right" :size="16" /></button>
      <button class="text-action" title="回到今天" @click="show(store.today)">今天</button>
      <button class="icon-button" aria-label="下一月" title="下一月" @click="show(shiftMonth(month, 1))"><Icon name="right" :size="16" /></button>
      <Popup icon="titleMore" label="日历选项">
        <button :aria-pressed="store.showCompleted" @click="store.showCompleted = !store.showCompleted">
          <Icon name="done" :size="18" />{{ store.showCompleted ? '隐藏已完成' : '显示已完成' }}
        </button>
        <button :disabled="store.loading || store.expired" @click="store.refresh()"><Icon name="refresh" :size="18" />刷新</button>
      </Popup>
    </header>

    <div v-if="store.loadError || store.commandError" class="notice error" role="alert">
      <span>{{ store.loadError || store.commandError }}</span>
      <button v-if="store.loadError && !store.expired" class="text-action" :disabled="store.loading" @click="store.refresh()">重试</button>
      <button v-else-if="!store.loadError" class="icon-button" aria-label="关闭提示" @click="store.commandError = ''"><Icon name="close" :size="16" /></button>
    </div>
    <div v-if="!store.ready && store.loading" class="empty" role="status">正在读取清单…</div>
    <div v-if="store.ready" ref="grid" class="month-grid">
      <small v-for="label in '一二三四五六日'" :key="label" class="weekday">周{{ label }}</small>
      <div v-for="[day, tasks] in days" :key="day" class="day-cell" @focusin="cursor = day" @keydown="step($event, day)">
        <button class="day-open" :class="{ outside: day.slice(0, 7) !== month.slice(0, 7) }"
                :aria-current="day === store.today ? 'date' : undefined" :tabindex="cursor === day ? 0 : -1"
                :aria-label="`${day}，${tasks.length} 项任务，查看或添加`" aria-haspopup="dialog" title="查看当天或添加任务" @click="open(day)">
          <time :datetime="day">{{ Number(day.slice(8)) }}</time>
          <small class="count ellipsis">{{ tasks.length ? `${tasks.length}项` : '' }}</small>
        </button>
        <button v-for="task in tasks.slice(0, previewCount)" :key="task.id" class="entry ellipsis" :class="{ done: task.completed }"
                :aria-current="store.draft?.base.id === task.id" :tabindex="cursor === day ? 0 : -1" :title="task.title"
                @click="store.select(task.id)">{{ task.title }}</button>
        <button v-if="tasks.length > previewCount" class="more" :tabindex="cursor === day ? 0 : -1"
                aria-haspopup="dialog" @click="open(day)">另 {{ tasks.length - previewCount }} 项</button>
      </div>
    </div>

    <dialog ref="dialog" aria-labelledby="day-heading" @close="opened = ''">
      <template v-if="opened">
        <h2 id="day-heading">{{ opened.slice(0, 4) }}年{{ shortDate(opened) }}
          <button class="icon-button" aria-label="关闭" @click="dialog?.close()"><Icon name="close" :size="18" /></button>
        </h2>
        <form @submit.prevent="add">
          <input v-model="title" aria-label="任务标题" placeholder="添加任务至“收集箱”" maxlength="500" autocomplete="off"
                 autofocus required :readonly="!!store.writing" :disabled="store.expired">
          <button class="primary" :disabled="!title.trim() || !!store.writing || store.expired">添加</button>
        </form>
        <p v-if="store.commandError || store.loadError" role="alert" class="error">{{ store.commandError || store.loadError }}</p>
        <ul>
          <li v-for="task in days.get(opened)" :key="task.id">
            <TaskCheck :task="task" />
            <button class="day-task" :class="{ done: task.completed }" @click="select(task.id)">{{ task.title }}</button>
          </li>
        </ul>
      </template>
    </dialog>
  </section>
</template>

<style scoped>
.month-grid {
  display: grid;
  flex: 1;
  overflow: auto;
  grid-template-columns: repeat(7, minmax(0, 1fr));
  grid-template-rows: 32px repeat(6, minmax(104px, 1fr));
}
.weekday {
  position: sticky; top: 0; z-index: 1;
  color: var(--muted); background: var(--surface); text-align: center; line-height: 32px;
}
.day-cell { position: relative; padding: 32px 3px 0; border-top: 1px solid var(--line); }
.day-cell:not(:nth-child(7n + 1)) { border-left: 1px solid var(--line); }
.day-open {
  position: absolute; top: 0; left: 0; width: 100%; height: 100%;
  display: flex; flex-direction: column; align-items: center; padding-top: 3px; scroll-margin-top: 32px;
}
.day-open:hover, .day-task:hover, .more:hover { background: var(--hover); }
.day-open time { width: 24px; line-height: 24px; text-align: center; font-size: 13px; border-radius: 50%; }
.day-open.outside { color: var(--secondary); }
.day-open[aria-current='date'] time { color: var(--surface); background: var(--accent); font-weight: 600; }
.count { display: none; color: var(--link); }
.entry, .more { position: relative; width: 100%; padding: 0 4px; font-size: 12px; border-radius: 4px; }
.entry { margin-bottom: 2px; color: var(--link); background: var(--tint); }
.more { color: var(--muted); }
.done { color: var(--muted); text-decoration: line-through; }
.entry.done { background: var(--quick); }
.entry:hover, .entry[aria-current='true'] { color: var(--surface); background: var(--link); }
h2, form, li { display: flex; align-items: center; }
h2 { justify-content: space-between; margin-bottom: 12px; }
dialog form input { flex: 1; margin: 0 8px 0 0; }
form button { flex: none; height: 36px; }
ul:not(:empty) { margin-top: 12px; }
li { border-bottom: 1px solid var(--hairline); }
.day-task { flex: 1; padding: 8px 4px; border-radius: 5px; word-break: break-word; }
@media (max-width: 560px) {
  .month-grid { grid-template-rows: 32px repeat(6, minmax(56px, 1fr)); }
  .entry, .more { display: none; }
  .day-open { justify-content: center; padding: 0; }
  .count { display: block; height: 18px; max-width: 100%; }
}
@media (max-width: 360px) {
  .task-header h1 { font-size: 16px; margin-left: 2px; }
  .task-header .icon-button { width: 26px; }
}
</style>
