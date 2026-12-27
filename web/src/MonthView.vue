<script setup lang="ts">
import { computed, nextTick, onMounted, onUnmounted, ref, watch } from 'vue'
import { useTasks } from './tasks.ts'
import { calendarDays, localTime, shiftDay, shiftMonth, shortDate } from './views.ts'
import {
  calendarLabel, expandTasksByDay, isoWeek, isoWeekLabel, rescheduleTaskFromDay, type TaskDaySegment,
} from './calendar.ts'
import type { Task } from './api.ts'
import { hexToRgb } from './color.ts'
import Icon from './Icon.vue'
import Popup from './Popup.vue'
import TaskCheck from './TaskCheck.vue'

const selected = defineModel<string>('selected', { required: true })
const props = defineProps<{ navOpen: boolean }>()
const emit = defineEmits<{ toggleNav: [] }>()
const store = useTasks()
const cursor = ref(selected.value || store.today)
const displayMonth = ref(cursor.value)
const months = ref<string[]>([])
const grid = ref<HTMLElement>()
const dialog = ref<HTMLDialogElement>()
const opened = ref('')
const title = ref('')
const compactHeight = window.matchMedia('(max-height: 760px)')
const previewCount = ref(compactHeight.matches ? 2 : 3)
let scrolling = false

const blocks = computed(() => months.value.map(month => ({
  month,
  days: [...expandTasksByDay(store.calendarViewTasks, calendarDays(month))],
})))
const days = computed(() => {
  const result = new Map<string, TaskDaySegment[]>()
  for (const block of blocks.value) for (const [day, tasks] of block.days) result.set(day, tasks)
  return result
})

function monthTitle(month: string) {
  return `${month.slice(0, 4)}年${Number(month.slice(5, 7))}月`
}

function resetMonths(day: string) {
  const target = day.slice(0, 7)
  if (months.value.includes(target)) return
  months.value = [shiftMonth(`${target}-01`, -1).slice(0, 7), target, shiftMonth(`${target}-01`, 1).slice(0, 7)]
}

async function show(date: string, keyboard = false) {
  if (!/^\d{4}-\d{2}-\d{2}$/.test(date)) return
  cursor.value = date
  displayMonth.value = date
  selected.value = date
  resetMonths(date)
  await nextTick()
  const target = grid.value?.querySelector<HTMLButtonElement>(`.day-open[data-day="${date}"][data-owner="${displayMonth.value.slice(0, 7)}"]`)
  target?.scrollIntoView({ block: keyboard ? 'nearest' : 'start' })
  if (keyboard) target?.focus()
}

function step(event: KeyboardEvent, day: string) {
  const offsets: Record<string, number> = { ArrowLeft: -1, ArrowRight: 1, ArrowUp: -7, ArrowDown: 7 }
  if (!offsets[event.key] || event.altKey || event.ctrlKey || event.metaKey) return
  event.preventDefault()
  void show(shiftDay(day, offsets[event.key]), true)
}

async function onScroll() {
  const scroller = grid.value
  if (!scroller || scrolling) return
  const top = scroller.getBoundingClientRect().top + 40
  // 标题跟随视口顶部实际所在的月份；下个月即使已靠近视口底部，也不能提前抢走标题。
  let current = months.value[0] || ''
  for (const section of scroller.querySelectorAll<HTMLElement>('.month-block')) {
    if (section.getBoundingClientRect().top > top) break
    current = section.dataset.month || current
  }
  if (current) displayMonth.value = `${current}-01`
  const first = months.value[0]
  const last = months.value[months.value.length - 1]
  if (scroller.scrollTop < 160 && first) {
    scrolling = true
    const before = scroller.scrollHeight
    months.value.unshift(shiftMonth(first, -1).slice(0, 7))
    await nextTick()
    scroller.scrollTop += scroller.scrollHeight - before
    scrolling = false
  } else if (scroller.scrollHeight - scroller.scrollTop - scroller.clientHeight < 220 && last) {
    scrolling = true
    months.value.push(shiftMonth(last, 1).slice(0, 7))
    await nextTick()
    scrolling = false
  }
}

async function open(day: string) {
  if (!await store.flush()) return
  opened.value = day
  cursor.value = day
  displayMonth.value = day
  selected.value = day
  resetMonths(day)
  title.value = ''
  store.commandError = ''
  await nextTick()
  dialog.value?.showModal()
}

async function add() {
  if (!store.creationList || store.creationList.archived) return
  if (await store.add(title.value, store.creationList.id, undefined, opened.value)) dialog.value?.close()
}

async function select(id: string) {
  if (await store.select(id)) dialog.value?.close()
}

function canDrag(task: Task) {
  return store.isActive(task) && !store.writing && !store.conflict && !store.expired
}

function dragStart(segment: TaskDaySegment, event: DragEvent) {
  if (!canDrag(segment.task)) { event.preventDefault(); return }
  if (event.dataTransfer) {
    event.dataTransfer.effectAllowed = 'move'
    event.dataTransfer.setData('text/plain', segment.task.id)
    event.dataTransfer.setData('text/x-kylinlist-day', segment.day)
  }
}

async function drop(day: string, event: DragEvent) {
  const id = event.dataTransfer?.getData('text/plain')
  const task = id && store.tasks.get(id)
  if (!task || !canDrag(task)) return
  event.preventDefault()
  const sourceDay = event.dataTransfer?.getData('text/x-kylinlist-day') || day
  await store.change(task, rescheduleTaskFromDay(task, sourceDay, day))
}

function entryStyle(task: Task) {
  const rgb = hexToRgb(store.lists.get(task.listId)?.color)
  if (!rgb) return {}
  const [r, g, b] = rgb
  const linear = rgb.map(value => {
    const channel = value / 255
    return channel <= 0.03928 ? channel / 12.92 : Math.pow((channel + 0.055) / 1.055, 2.4)
  })
  const luminance = 0.2126 * linear[0] + 0.7152 * linear[1] + 0.0722 * linear[2]
  return {
    '--task-list-bg': `rgba(${r}, ${g}, ${b}, .16)`,
    '--task-list-fg': 'var(--text)',
    '--task-list-border': `rgba(${r}, ${g}, ${b}, .28)`,
    '--task-list-hover-bg': `rgb(${r}, ${g}, ${b})`,
    '--task-list-hover-fg': luminance > 0.42 ? 'var(--text)' : 'var(--surface)',
  }
}

function entryLabel(segment: TaskDaySegment) {
  const task = segment.task
  const instant = segment.isStart ? task.startAtUtcMs ?? task.dueAtUtcMs : segment.isEnd ? task.dueAtUtcMs : null
  return `${instant == null ? '' : `${localTime(instant).time} `}${task.title}`
}

function dayDescription(day: string, count: number) {
  const label = calendarLabel(day)
  return `${day}${label ? `，${label}` : ''}，${count} 项任务，查看或添加`
}

function resizePreview() {
  previewCount.value = compactHeight.matches ? 2 : 3
}

watch(selected, value => { if (value && value !== cursor.value) void show(value) })
watch(() => store.today, today => { if (!selected.value) void show(today) })
onMounted(() => {
  compactHeight.addListener(resizePreview)
  resetMonths(cursor.value)
  void nextTick(() => show(cursor.value))
})
onUnmounted(() => compactHeight.removeListener(resizePreview))
</script>

<template>
  <section class="tasks month-view" :class="`weeks-${store.calendarWeeks}`" aria-labelledby="calendar-view-name">
    <header class="task-header">
      <button class="icon-button" :aria-expanded="props.navOpen" aria-controls="sidebar"
              :aria-label="props.navOpen ? '收起清单' : '展开清单'" v-tooltip="props.navOpen ? '收起清单' : '展开清单'"
              @click="emit('toggleNav')"><Icon :name="props.navOpen ? 'panel' : 'expandPanel'" /></button>
      <h1 id="calendar-view-name" class="ellipsis" aria-live="polite">{{ monthTitle(displayMonth) }}</h1>
      <span class="spacer"></span>
      <button class="icon-button calendar-add" aria-label="添加任务" v-tooltip="'添加任务'" @click="open(selected || store.today)"><Icon name="plus" :size="18" /></button>
      <Popup class="week-menu" icon="down" :size="12" label="日历显示周数" :text="`${store.calendarWeeks}周`">
        <div class="calendar-view-caption">多周视图</div>
        <button v-for="weeks in [4, 5, 6]" :key="weeks" :aria-pressed="store.calendarWeeks === weeks"
                @click="store.changeDisplayPreferences({ calendarWeeks: weeks })"><span>多周 · {{ weeks }}周</span><Icon v-if="store.calendarWeeks === weeks" name="check" :size="15" /></button>
      </Popup>
      <div class="calendar-navigation">
        <button class="icon-button flipped" aria-label="上一月" v-tooltip="'上一月'" @click="show(shiftMonth(displayMonth, -1))"><Icon name="right" :size="12" /></button>
        <button class="icon-button today-button" aria-label="回到今天" v-tooltip="'回到今天'" @click="show(store.today)"><span class="month-dot"></span></button>
        <button class="icon-button" aria-label="下一月" v-tooltip="'下一月'" @click="show(shiftMonth(displayMonth, 1))"><Icon name="right" :size="12" /></button>
      </div>
      <Popup icon="titleMore" label="日历选项">
        <button :aria-pressed="store.showCompleted" @click="store.changeDisplayPreferences({ showCompleted: !store.showCompleted })">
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
    <div v-if="store.ready" ref="grid" class="month-scroll" @scroll.passive="onScroll">
      <div class="month-weekdays"><small class="week-heading">周</small><small v-for="label in '一二三四五六日'" :key="label">周{{ label }}</small></div>
      <section v-for="block in blocks" :key="block.month" class="month-block" :data-month="block.month">
        <h2>{{ monthTitle(block.month) }}</h2>
        <div class="month-grid">
          <template v-for="([day, tasks], index) in block.days" :key="`${block.month}:${day}`">
            <small v-if="index % 7 === 0" class="week-number" v-tooltip="isoWeekLabel(day)">第{{ isoWeek(day).week }}周</small>
            <div class="day-cell" @focusin="cursor = day" @keydown="step($event, day)" @dragover.prevent @drop="drop(day, $event)">
              <button class="day-open" :class="{ outside: day.slice(0, 7) !== block.month }"
                      :aria-current="day === store.today ? 'date' : undefined" :tabindex="cursor === day ? 0 : -1"
                      :data-day="day" :data-owner="block.month" :aria-label="dayDescription(day, tasks.length)"
                      aria-haspopup="dialog" v-tooltip="'查看当天或添加任务'" @click="open(day)">
                <time :datetime="day">{{ Number(day.slice(8)) }}</time>
                <small class="lunar ellipsis">{{ calendarLabel(day) }}</small>
                <small class="count ellipsis">{{ tasks.length ? `${tasks.length}项` : '' }}</small>
              </button>
              <button v-for="segment in tasks.slice(0, previewCount)" :key="`${segment.task.id}:${day}`"
                      class="entry ellipsis" :class="{ done: segment.task.completed, 'continues-before': segment.continuesBefore, 'continues-after': segment.continuesAfter }"
                      :aria-current="store.draft?.base.id === segment.task.id" :tabindex="cursor === day ? 0 : -1" :style="entryStyle(segment.task)"
                      :draggable="canDrag(segment.task)" @dragstart="dragStart(segment, $event)"
                      @click="store.select(segment.task.id)" v-tooltip="entryLabel(segment)">{{ entryLabel(segment) }}</button>
              <button v-if="tasks.length > previewCount" class="more" :tabindex="cursor === day ? 0 : -1"
                      aria-haspopup="dialog" @click="open(day)">另 {{ tasks.length - previewCount }} 项</button>
            </div>
          </template>
        </div>
      </section>
    </div>

    <dialog ref="dialog" aria-labelledby="day-heading" @close="opened = ''">
      <template v-if="opened">
        <h2 id="day-heading">{{ opened.slice(0, 4) }}年{{ shortDate(opened) }}
          <button class="icon-button" aria-label="关闭" @click="dialog?.close()"><Icon name="close" :size="18" /></button>
        </h2>
        <form @submit.prevent="add">
          <input v-model="title" aria-label="任务标题" :placeholder="`添加任务至“${store.creationList?.name || '收集箱'}”`" maxlength="500" autocomplete="off"
                 autofocus required :readonly="!!store.writing" :disabled="store.expired || !store.creationList || store.creationList.archived">
          <button class="primary" :disabled="!title.trim() || !!store.writing || store.expired || !store.creationList || store.creationList.archived">添加</button>
        </form>
        <p v-if="store.commandError || store.loadError" role="alert" class="error">{{ store.commandError || store.loadError }}</p>
        <ul>
          <li v-for="segment in days.get(opened)" :key="`${segment.task.id}:${segment.day}`">
            <TaskCheck :task="segment.task" />
            <button class="day-task" :class="{ done: segment.task.completed }" :style="entryStyle(segment.task)" @click="select(segment.task.id)">{{ entryLabel(segment) }}</button>
          </li>
        </ul>
      </template>
    </dialog>
  </section>
</template>

<style scoped>
.month-view .task-header { position: relative; z-index: 4; height: 56px; padding: 0 20px; }
.month-view .task-header h1 { margin-left: 0; }
.calendar-add { margin-right: 4px; }
.calendar-navigation { display: flex; align-items: center; }
.calendar-navigation .icon-button { color: var(--secondary); }
.today-button { width: 32px; min-width: 32px; height: 28px; padding: 0; border-left: 1px solid var(--line); border-right: 1px solid var(--line); text-align: center; }
.today-button .month-dot { display: block; flex: none; }
.month-scroll { flex: 1; overflow: auto; }
.month-weekdays, .month-grid { display: grid; grid-template-columns: 48px repeat(7, minmax(0, 1fr)); }
.month-weekdays { position: sticky; top: 0; z-index: 3; height: 32px; background: var(--surface); }
.month-weekdays small { color: var(--secondary); text-align: center; line-height: 32px; }
.month-block > h2 { padding: 8px 6px; margin: 0; font-size: 13px; line-height: 20px; font-weight: 600; }
.month-grid { grid-template-rows: repeat(6, minmax(124px, 1fr)); }
.month-view.weeks-4 .month-grid { grid-template-rows: repeat(6, calc((100vh - 88px) / 4)); }
.month-view.weeks-5 .month-grid { grid-template-rows: repeat(6, calc((100vh - 88px) / 5)); }
.month-view.weeks-6 .month-grid { grid-template-rows: repeat(6, calc((100vh - 88px) / 6)); }
.week-number { padding-top: 44px; border-top: 1px solid var(--line); color: var(--secondary); font-size: 10px; text-align: center; }
.day-cell { position: relative; min-width: 0; padding: 44px 3px 3px; border-top: 1px solid var(--line); border-left: 1px solid var(--line); }
.day-open { position: absolute; top: 0; left: 0; width: 100%; height: 100%; display: flex; flex-direction: column; align-items: center; padding-top: 3px; scroll-margin-top: 32px; }
.day-open:hover, .day-task:hover, .more:hover { background: var(--hover); }
.day-open time { width: 24px; line-height: 24px; text-align: center; font-size: 14px; font-weight: 500; border-radius: 50%; }
.day-open.outside { color: var(--secondary); }
.day-open[aria-current='date'] time { color: var(--surface); background: var(--accent); }
.lunar { display: block; width: 100%; color: var(--secondary); font-size: 10px; line-height: 14px; text-align: center; }
.count { display: none; color: var(--link); }
.entry, .more { position: relative; z-index: 1; width: 100%; padding: 0 4px; font-size: 12px; border-radius: 4px; }
.entry { margin-bottom: 2px; color: var(--task-list-fg, var(--link)); background: var(--task-list-bg, var(--tint)); box-shadow: inset 0 0 0 1px var(--task-list-border, transparent); }
.entry[draggable='true'] { cursor: grab; }
.entry.continues-before { border-top-left-radius: 0; border-bottom-left-radius: 0; }
.entry.continues-after { border-top-right-radius: 0; border-bottom-right-radius: 0; }
.more { color: var(--muted); }
.done { color: var(--muted); text-decoration: line-through; }
.entry.done { background: var(--quick); }
.entry:hover, .entry[aria-current='true'] { color: var(--task-list-hover-fg, var(--surface)); background: var(--task-list-hover-bg, var(--link)); }
h2, form, li { display: flex; align-items: center; }
dialog h2 { justify-content: space-between; margin-bottom: 12px; }
dialog form input { flex: 1; margin: 0 8px 0 0; }
form button { flex: none; height: 36px; }
ul:not(:empty) { margin-top: 12px; }
li { border-bottom: 1px solid var(--hairline); }
.day-task { flex: 1; padding: 8px 4px; border-radius: 5px; word-break: break-word; color: var(--task-list-fg, var(--text)); background: var(--task-list-bg, transparent); }
.day-task:hover { color: var(--task-list-hover-fg, var(--text)); background: var(--task-list-hover-bg, var(--hover)); }
@media (max-width: 560px) {
  .month-weekdays, .month-grid { grid-template-columns: 32px repeat(7, minmax(0, 1fr)); }
  .month-view.weeks-4 .month-grid, .month-view.weeks-5 .month-grid, .month-view.weeks-6 .month-grid {
    grid-template-rows: repeat(6, minmax(56px, 1fr));
  }
  .week-number { padding-top: 32px; font-size: 9px; }
  .day-cell { padding-top: 32px; }
  .lunar { display: none; }
  .entry, .more { display: none; }
  .day-open { justify-content: center; padding: 0; }
  .count { display: block; height: 18px; max-width: 100%; }
  .month-view .task-header { padding: 0 8px; }
  .month-view .today-button { min-width: 32px; width: 32px; padding: 0; }
  .month-view .calendar-add { margin-right: 0; }
}
@media (max-width: 360px) {
  .task-header h1 { font-size: 16px; }
  .task-header .icon-button { width: 26px; }
}
</style>
