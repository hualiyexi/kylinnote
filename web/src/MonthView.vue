<script setup lang="ts">
import { computed, nextTick, onMounted, onUnmounted, ref, watch } from 'vue'
import { useTasks } from './tasks.ts'
import { localTime, shiftDay, shiftMonth, shortDate } from './views.ts'
import {
  calendarLabel, expandTasksByDay, isoWeek, isoWeekLabel, rescheduleTaskFromDay, type TaskDaySegment,
} from './calendar.ts'
import {
  MULTI_DAY_OPTIONS, MULTI_WEEK_OPTIONS, PRIMARY_CALENDAR_VIEWS,
  filterCalendarTasks, isWeekendDay, multiDayRowLabel, multiWeekRowLabel, multiWeekRows,
  normalizeMultiDays, normalizeMultiWeeks, shortcutViewMode, shiftViewAnchor,
  triggerLabel, viewDays, viewTitle, weekdayLabel, yearMonths,
  type CalendarViewMode, type CalendarViewOptions,
} from './calendar-views.ts'
import type { Task } from './api.ts'
import { hexToRgb } from './color.ts'
import Icon from './Icon.vue'
import Popup from './Popup.vue'
import TaskCheck from './TaskCheck.vue'
import './calendar.css'

const selected = defineModel<string>('selected', { required: true })
const props = defineProps<{ navOpen: boolean }>()
const emit = defineEmits<{ toggleNav: [] }>()
const store = useTasks()
const cursor = ref(selected.value || store.today)
const displayMonth = ref(cursor.value)
const months = ref<string[]>([])
const root = ref<HTMLElement>()
const grid = ref<HTMLElement>()
const rangeScroll = ref<HTMLElement>()
const agendaScroll = ref<HTMLElement>()
const yearScroll = ref<HTMLElement>()
const searchInput = ref<HTMLInputElement>()
const dialog = ref<HTMLDialogElement>()
const opened = ref('')
const title = ref('')
const compactHeight = window.matchMedia('(max-height: 760px)')
const previewCount = ref(compactHeight.matches ? 2 : 3)
const viewMode = ref<CalendarViewMode>('month')
const multiDays = ref(3)
const multiWeeks = ref(normalizeMultiWeeks(store.calendarWeeks))
const hideWeekends = ref(false)
const submenu = ref<'' | 'days' | 'weeks'>('')
const searchOpen = ref(false)
const calendarSearch = ref('')
let scrolling = false

const viewOptions = computed<CalendarViewOptions>(() => ({
  multiDays: multiDays.value,
  multiWeeks: multiWeeks.value,
}))
const displayTasks = computed(() => filterCalendarTasks(store.calendarViewTasks, calendarSearch.value))
const columnsPerWeek = computed(() => hideWeekends.value ? 5 : 7)
const visibleWeekdayLabels = computed(() => hideWeekends.value ? '一二三四五' : '一二三四五六日')
const searchActive = computed(() => !!calendarSearch.value.trim())

const blocks = computed(() => months.value.map(month => ({
  month,
  days: [...expandTasksByDay(displayTasks.value, viewDays('month', `${month}-01`, viewOptions.value, hideWeekends.value))],
})))

const openedTasks = computed(() => {
  if (!opened.value) return []
  return expandTasksByDay(displayTasks.value, [opened.value]).get(opened.value) || []
})

const viewTriggerLabel = computed(() => triggerLabel(viewMode.value, store.calendarWeeks, viewOptions.value))
const titleText = computed(() => viewMode.value === 'month'
  ? monthTitle(displayMonth.value)
  : viewTitle(viewMode.value, cursor.value, viewOptions.value))
const multiDayLabel = computed(() => multiDayRowLabel(viewMode.value, viewOptions.value))
const multiWeekLabel = computed(() => multiWeekRowLabel(viewOptions.value))
function primarySelected(mode: CalendarViewMode) {
  if (mode === 'day') return viewMode.value === 'day' || viewMode.value === 'multi-day'
  if (mode === 'week') return viewMode.value === 'week' || viewMode.value === 'multi-week'
  return viewMode.value === mode
}
const rootWeekClass = computed(() => viewMode.value === 'multi-week'
  ? `weeks-${multiWeeks.value}`
  : `weeks-${store.calendarWeeks}`)
const navLabels = computed(() => {
  switch (viewMode.value) {
    case 'day': return { prev: '上一天', next: '下一天' }
    case 'multi-day': return { prev: '上一时段', next: '下一时段' }
    case 'week': return { prev: '上一周', next: '下一周' }
    case 'multi-week': return { prev: '上一组', next: '下一组' }
    case 'year': return { prev: '上一年', next: '下一年' }
    case 'agenda': return { prev: '上一页', next: '下一页' }
    default: return { prev: '上一月', next: '下一月' }
  }
})

const rangeInfo = computed(() => {
  if (viewMode.value === 'month' || viewMode.value === 'year' || viewMode.value === 'agenda') return null
  const days = viewDays(viewMode.value, cursor.value, viewOptions.value, hideWeekends.value)
  let weeks: string[][] = []
  let header = days
  const showWeekNumbers = viewMode.value === 'multi-week'
  if (showWeekNumbers) {
    weeks = multiWeekRows(cursor.value, multiWeeks.value, hideWeekends.value)
    header = weeks[0] || []
  }
  return { days, weeks, header, showWeekNumbers, columns: header.length || 1 }
})
const rangeDayTasks = computed(() => expandTasksByDay(displayTasks.value, rangeInfo.value?.days || []))
function rangeTasks(day: string): TaskDaySegment[] {
  return rangeDayTasks.value.get(day) || []
}

const agendaInfo = computed(() => {
  if (viewMode.value !== 'agenda') return null
  const days = viewDays('agenda', cursor.value, viewOptions.value, hideWeekends.value)
  const map = expandTasksByDay(displayTasks.value, days)
  const groups = days.map(day => ({ day, tasks: map.get(day) || [] })).filter(group => group.tasks.length > 0)
  return { days, groups }
})

const yearInfo = computed(() => {
  if (viewMode.value !== 'year') return []
  return yearMonths(cursor.value).map(month => {
    const days = viewDays('month', `${month}-01`, viewOptions.value, hideWeekends.value)
    const map = expandTasksByDay(displayTasks.value, days)
    return {
      month,
      label: `${Number(month.slice(5, 7))}月`,
      days: days.map(day => ({
        day,
        date: Number(day.slice(8)),
        outside: day.slice(0, 7) !== month,
        today: day === store.today,
        selected: day === cursor.value,
        count: (map.get(day) || []).length,
      })),
    }
  })
})
const yearGridStyle = computed(() => ({
  gridTemplateColumns: `repeat(${hideWeekends.value ? 5 : 7}, minmax(0, 1fr))`,
}))

function monthTitle(month: string) {
  return `${month.slice(0, 4)}年${Number(month.slice(5, 7))}月`
}

function rangeGridStyle(columns: number, withWeekNumber: boolean) {
  return { gridTemplateColumns: `${withWeekNumber ? '48px ' : ''}repeat(${Math.max(columns, 1)}, minmax(0, 1fr))` }
}

function resetMonths(day: string) {
  const target = day.slice(0, 7)
  if (months.value.includes(target)) return
  months.value = [shiftMonth(`${target}-01`, -1).slice(0, 7), target, shiftMonth(`${target}-01`, 1).slice(0, 7)]
}

async function focusDate(date: string, keyboard: boolean, align: 'start' | 'nearest') {
  await nextTick()
  let target: HTMLElement | null = null
  if (viewMode.value === 'month') {
    target = grid.value?.querySelector<HTMLElement>(`.day-open[data-day="${date}"][data-owner="${displayMonth.value.slice(0, 7)}"]`) || null
    if (!target) {
      const block = grid.value?.querySelector<HTMLElement>(`.month-block[data-month="${date.slice(0, 7)}"]`)
      block?.scrollIntoView({ block: align })
      if (keyboard) block?.querySelector<HTMLElement>('.day-open')?.focus()
      return
    }
  } else if (viewMode.value === 'year') {
    target = yearScroll.value?.querySelector<HTMLElement>(`.year-day[data-day="${date}"]`) || null
  } else if (viewMode.value === 'agenda') {
    target = agendaScroll.value?.querySelector<HTMLElement>(`.agenda-day[data-day="${date}"]`) || null
  } else {
    target = rangeScroll.value?.querySelector<HTMLElement>(`.day-open[data-day="${date}"]`) || null
  }
  target?.scrollIntoView({ block: align })
  if (keyboard && target) target.focus()
}

async function show(date: string, keyboard = false) {
  if (!/^\d{4}-\d{2}-\d{2}$/.test(date)) return
  cursor.value = date
  displayMonth.value = date
  selected.value = date
  if (viewMode.value === 'month') resetMonths(date)
  await focusDate(date, keyboard, viewMode.value === 'month' && !keyboard ? 'start' : 'nearest')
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

async function setViewMode(next: CalendarViewMode) {
  if (viewMode.value === 'month' && next !== 'month' && displayMonth.value.slice(0, 7) !== cursor.value.slice(0, 7)) {
    cursor.value = displayMonth.value
    selected.value = displayMonth.value
  }
  viewMode.value = next
  submenu.value = ''
  await nextTick()
  if (next === 'month') {
    displayMonth.value = cursor.value
    resetMonths(cursor.value)
    await nextTick()
  }
  await focusDate(cursor.value, false, next === 'month' ? 'start' : 'nearest')
}

function chooseMode(mode: CalendarViewMode) {
  void setViewMode(mode)
}

function chooseMultiDay(days: number) {
  multiDays.value = normalizeMultiDays(days)
  void setViewMode('multi-day')
}

async function chooseMultiWeek(weeks: number) {
  const value = normalizeMultiWeeks(weeks)
  if (value >= 4 && value <= 6 && store.calendarWeeks !== value) {
    if (!await store.changeDisplayPreferences({ calendarWeeks: value })) return
  }
  multiWeeks.value = value
  await setViewMode('multi-week')
}

function stepView(direction: number) {
  if (viewMode.value === 'month') {
    void show(shiftMonth(displayMonth.value, direction))
    return
  }
  void show(shiftViewAnchor(viewMode.value, cursor.value, direction, viewOptions.value))
}

function onViewMenuToggle(open: boolean) {
  if (!open) submenu.value = ''
}

async function openMonthFromYear(month: string) {
  const anchor = cursor.value.slice(0, 7) === month ? cursor.value : `${month}-01`
  await setViewMode('month')
  await show(anchor)
}

async function openDayFromYear(day: string) {
  await setViewMode('day')
  await show(day)
}

async function toggleCalendarSearch() {
  searchOpen.value = !searchOpen.value
  if (!searchOpen.value) calendarSearch.value = ''
  await nextTick()
  if (searchOpen.value) searchInput.value?.focus()
}

function closeCalendarSearch() {
  searchOpen.value = false
  calendarSearch.value = ''
}

function toggleCompleted() {
  void store.changeDisplayPreferences({ showCompleted: !store.showCompleted })
}

function toggleWeekends() {
  hideWeekends.value = !hideWeekends.value
}

function onShortcutKeydown(event: KeyboardEvent) {
  if (event.defaultPrevented || event.altKey || event.ctrlKey || event.metaKey || event.isComposing) return
  const el = root.value
  if (!el || !el.getClientRects().length) return
  if (document.querySelector('dialog[open]') || document.querySelector('details.menu[open]')) return
  const active = document.activeElement
  if (active instanceof HTMLElement && (active.tagName === 'INPUT' || active.tagName === 'TEXTAREA' ||
      active.tagName === 'SELECT' || active.isContentEditable)) return
  const mode = shortcutViewMode(event.key)
  if (!mode) return
  event.preventDefault()
  void setViewMode(mode)
}

watch(selected, value => { if (value && value !== cursor.value) void show(value) })
watch(() => store.today, today => { if (!selected.value) void show(today) })
watch(() => store.calendarWeeks, value => {
  if (viewMode.value !== 'multi-week') multiWeeks.value = normalizeMultiWeeks(value)
})
onMounted(() => {
  compactHeight.addListener(resizePreview)
  resetMonths(cursor.value)
  window.addEventListener('keydown', onShortcutKeydown)
  void nextTick(() => show(cursor.value))
})
onUnmounted(() => {
  compactHeight.removeListener(resizePreview)
  window.removeEventListener('keydown', onShortcutKeydown)
})
</script>

<template>
  <section ref="root" class="tasks month-view" :class="[`view-${viewMode}`, rootWeekClass, { 'hide-weekends': hideWeekends }]" aria-labelledby="calendar-view-name">
    <header class="task-header">
      <button class="icon-button" :aria-expanded="props.navOpen" aria-controls="sidebar"
              :aria-label="props.navOpen ? '收起清单' : '展开清单'" v-tooltip="props.navOpen ? '收起清单' : '展开清单'"
              @click="emit('toggleNav')"><Icon :name="props.navOpen ? 'panel' : 'expandPanel'" /></button>
      <h1 id="calendar-view-name" class="ellipsis" aria-live="polite">{{ titleText }}</h1>
      <span class="spacer"></span>
      <button class="icon-button calendar-add" aria-label="添加任务" v-tooltip="'添加任务'" @click="open(selected || store.today)"><Icon name="plus" :size="18" /></button>
      <Popup class="week-menu calendar-view-menu" icon="down" :size="12" label="日历视图与范围" :text="viewTriggerLabel" @toggle="onViewMenuToggle">
        <button v-for="view in PRIMARY_CALENDAR_VIEWS" :key="view.mode" type="button" class="calendar-menu-item"
                :aria-pressed="primarySelected(view.mode)" :aria-keyshortcuts="view.keys.join(' ')"
                @mouseenter="submenu = ''" @focus="submenu = ''" @click="chooseMode(view.mode)">
          <span class="calendar-menu-label">{{ view.label }}</span>
          <span class="calendar-menu-key">{{ view.hint }}</span>
          <Icon v-if="primarySelected(view.mode)" class="calendar-menu-check" name="check" :size="15" />
        </button>
        <div class="calendar-menu-divider" role="separator"></div>
        <div class="calendar-submenu-wrap" :class="{ 'is-open': submenu === 'days' }">
          <button type="button" class="calendar-menu-item calendar-submenu-trigger" aria-haspopup="menu"
                  :aria-expanded="submenu === 'days'" @mouseenter="submenu = 'days'" @focus="submenu = 'days'" @click.stop="submenu = 'days'">
            <span class="calendar-menu-label">多日</span>
            <span class="calendar-submenu-current">{{ multiDayLabel }}</span>
            <Icon class="calendar-menu-chevron" name="right" :size="12" />
          </button>
          <div class="calendar-submenu" role="group" aria-label="多日视图">
            <div class="calendar-submenu-caption">多日视图</div>
            <button v-for="days in MULTI_DAY_OPTIONS" :key="days" type="button"
                    :aria-pressed="viewMode === 'multi-day' && multiDays === days" @click="chooseMultiDay(days)">
              <span class="calendar-menu-label">多日 · {{ days }}日</span>
              <Icon v-if="viewMode === 'multi-day' && multiDays === days" class="calendar-menu-check" name="check" :size="15" />
            </button>
          </div>
        </div>
        <div class="calendar-submenu-wrap" :class="{ 'is-open': submenu === 'weeks' }">
          <button type="button" class="calendar-menu-item calendar-submenu-trigger" aria-haspopup="menu"
                  :aria-expanded="submenu === 'weeks'" @mouseenter="submenu = 'weeks'" @focus="submenu = 'weeks'" @click.stop="submenu = 'weeks'">
            <span class="calendar-menu-label">多周</span>
            <span class="calendar-submenu-current">{{ multiWeekLabel }}</span>
            <Icon class="calendar-menu-chevron" name="right" :size="12" />
          </button>
          <div class="calendar-submenu" role="group" aria-label="多周视图">
            <div class="calendar-submenu-caption">多周视图</div>
            <button v-for="weeks in MULTI_WEEK_OPTIONS" :key="weeks" type="button"
                    :aria-pressed="viewMode === 'multi-week' && multiWeeks === weeks" @click="chooseMultiWeek(weeks)">
              <span class="calendar-menu-label">多周 · {{ weeks }}周</span>
              <Icon v-if="viewMode === 'multi-week' && multiWeeks === weeks" class="calendar-menu-check" name="check" :size="15" />
            </button>
          </div>
        </div>
      </Popup>
      <div class="calendar-navigation">
        <button class="icon-button flipped" :aria-label="navLabels.prev" v-tooltip="navLabels.prev" @click="stepView(-1)"><Icon name="right" :size="12" /></button>
        <button class="icon-button today-button" aria-label="回到今天" v-tooltip="'回到今天'" @click="show(store.today)"><span class="month-dot"></span></button>
        <button class="icon-button" :aria-label="navLabels.next" v-tooltip="navLabels.next" @click="stepView(1)"><Icon name="right" :size="12" /></button>
      </div>
      <Popup class="calendar-more" icon="titleMore" label="日历选项">
        <button type="button" class="calendar-menu-item" :aria-pressed="searchOpen" @click="toggleCalendarSearch">
          <Icon name="search" :size="18" /><span class="calendar-menu-label">搜索任务</span>
          <Icon v-if="searchOpen" class="calendar-menu-check" name="check" :size="15" />
        </button>
        <button type="button" class="calendar-menu-item" :aria-pressed="store.showCompleted" @click="toggleCompleted">
          <Icon name="done" :size="18" /><span class="calendar-menu-label">{{ store.showCompleted ? '隐藏已完成' : '显示已完成' }}</span>
        </button>
        <button type="button" class="calendar-menu-item" :aria-pressed="hideWeekends" @click="toggleWeekends">
          <Icon name="calendar" :size="18" /><span class="calendar-menu-label">{{ hideWeekends ? '显示周末' : '隐藏周末' }}</span>
          <Icon v-if="hideWeekends" class="calendar-menu-check" name="check" :size="15" />
        </button>
        <div class="calendar-menu-divider" role="separator"></div>
        <button type="button" class="calendar-menu-item" :disabled="store.loading || store.expired" @click="store.refresh()">
          <Icon name="refresh" :size="18" /><span class="calendar-menu-label">刷新</span>
        </button>
      </Popup>
    </header>

    <div v-if="searchOpen" class="calendar-search-bar">
      <Icon name="search" :size="16" />
      <input ref="searchInput" v-model="calendarSearch" type="text" aria-label="搜索日历任务" placeholder="搜索当前日历中的任务" autocomplete="off"
             @keydown.esc.stop.prevent="closeCalendarSearch">
      <small v-if="searchActive" class="calendar-search-count">{{ displayTasks.length }} 项匹配</small>
      <button v-if="calendarSearch" class="icon-button" aria-label="清空搜索" v-tooltip="'清空搜索'" @click="calendarSearch = ''"><Icon name="close" :size="14" /></button>
      <button type="button" class="text-action" @click="closeCalendarSearch">关闭</button>
    </div>

    <div v-if="store.loadError || store.commandError" class="notice error" role="alert">
      <span>{{ store.loadError || store.commandError }}</span>
      <button v-if="store.loadError && !store.expired" class="text-action" :disabled="store.loading" @click="store.refresh()">重试</button>
      <button v-else-if="!store.loadError" class="icon-button" aria-label="关闭提示" @click="store.commandError = ''"><Icon name="close" :size="16" /></button>
    </div>
    <div v-if="!store.ready && store.loading" class="empty" role="status">正在读取清单…</div>
    <template v-if="store.ready">
      <div v-if="viewMode === 'month'" ref="grid" class="month-scroll" @scroll.passive="onScroll">
        <div class="month-weekdays"><small class="week-heading">周</small><small v-for="label in visibleWeekdayLabels" :key="label">周{{ label }}</small></div>
        <section v-for="block in blocks" :key="block.month" class="month-block" :data-month="block.month">
          <h2>{{ monthTitle(block.month) }}</h2>
          <div class="month-grid">
            <template v-for="([day, tasks], index) in block.days" :key="`${block.month}:${day}`">
              <small v-if="index % columnsPerWeek === 0" class="week-number" v-tooltip="isoWeekLabel(day)">第{{ isoWeek(day).week }}周</small>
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

      <div v-else-if="rangeInfo" ref="rangeScroll" class="calendar-scroll calendar-range-scroll">
        <div v-if="!rangeInfo.days.length" class="empty">周末已隐藏，当前范围没有可显示的日期。</div>
        <template v-else>
          <div class="calendar-range-weekdays" :style="rangeGridStyle(rangeInfo.header.length, rangeInfo.showWeekNumbers)">
            <small v-if="rangeInfo.showWeekNumbers" class="week-heading">周</small>
            <small v-for="day in rangeInfo.header" :key="`range-head-${day}`" :class="{ 'is-today': day === store.today, 'is-weekend': isWeekendDay(day) }">{{ weekdayLabel(day) }}</small>
          </div>
          <div v-if="rangeInfo.showWeekNumbers" class="calendar-range-grid" :class="`range-weeks-${multiWeeks}`" :style="rangeGridStyle(rangeInfo.columns, true)">
            <template v-for="week in rangeInfo.weeks" :key="`range-week-${week[0]}`">
              <small class="week-number calendar-range-week-number" v-tooltip="isoWeekLabel(week[0])">第{{ isoWeek(week[0]).week }}周</small>
              <div v-for="day in week" :key="day" class="day-cell calendar-range-cell"
                   @focusin="cursor = day" @keydown="step($event, day)" @dragover.prevent @drop="drop(day, $event)">
                <button class="day-open" :aria-current="day === store.today ? 'date' : undefined" :tabindex="cursor === day ? 0 : -1"
                        :data-day="day" :aria-label="dayDescription(day, rangeTasks(day).length)"
                        aria-haspopup="dialog" v-tooltip="'查看当天或添加任务'" @click="open(day)">
                  <time :datetime="day">{{ Number(day.slice(8)) }}</time>
                  <small class="lunar ellipsis">{{ calendarLabel(day) }}</small>
                  <small class="count ellipsis">{{ rangeTasks(day).length ? `${rangeTasks(day).length}项` : '' }}</small>
                </button>
                <button v-for="segment in rangeTasks(day)" :key="`${segment.task.id}:${day}`"
                        class="entry ellipsis" :class="{ done: segment.task.completed, 'continues-before': segment.continuesBefore, 'continues-after': segment.continuesAfter }"
                        :aria-current="store.draft?.base.id === segment.task.id" :tabindex="cursor === day ? 0 : -1" :style="entryStyle(segment.task)"
                        :draggable="canDrag(segment.task)" @dragstart="dragStart(segment, $event)"
                        @click="store.select(segment.task.id)" v-tooltip="entryLabel(segment)">{{ entryLabel(segment) }}</button>
              </div>
            </template>
          </div>
          <div v-else class="calendar-range-grid" :class="`range-days-${rangeInfo.days.length}`" :style="rangeGridStyle(rangeInfo.days.length, false)">
            <div v-for="day in rangeInfo.days" :key="day" class="day-cell calendar-range-cell"
                 @focusin="cursor = day" @keydown="step($event, day)" @dragover.prevent @drop="drop(day, $event)">
              <button class="day-open" :aria-current="day === store.today ? 'date' : undefined" :tabindex="cursor === day ? 0 : -1"
                      :data-day="day" :aria-label="dayDescription(day, rangeTasks(day).length)"
                      aria-haspopup="dialog" v-tooltip="'查看当天或添加任务'" @click="open(day)">
                <time :datetime="day">{{ Number(day.slice(8)) }}</time>
                <small class="lunar ellipsis">{{ calendarLabel(day) }}</small>
                <small class="count ellipsis">{{ rangeTasks(day).length ? `${rangeTasks(day).length}项` : '' }}</small>
              </button>
              <button v-for="segment in rangeTasks(day)" :key="`${segment.task.id}:${day}`"
                      class="entry ellipsis" :class="{ done: segment.task.completed, 'continues-before': segment.continuesBefore, 'continues-after': segment.continuesAfter }"
                      :aria-current="store.draft?.base.id === segment.task.id" :tabindex="cursor === day ? 0 : -1" :style="entryStyle(segment.task)"
                      :draggable="canDrag(segment.task)" @dragstart="dragStart(segment, $event)"
                      @click="store.select(segment.task.id)" v-tooltip="entryLabel(segment)">{{ entryLabel(segment) }}</button>
            </div>
          </div>
        </template>
      </div>

      <div v-else-if="viewMode === 'agenda' && agendaInfo" ref="agendaScroll" class="calendar-scroll calendar-agenda-scroll">
        <div v-if="!agendaInfo.groups.length" class="empty">{{ searchActive ? '没有匹配的日程。' : '这段时间暂无日程。' }}</div>
        <section v-for="group in agendaInfo.groups" :key="group.day" class="agenda-day" :data-day="group.day"
                 @dragover.prevent @drop="drop(group.day, $event)">
          <header class="agenda-day-header">
            <button type="button" class="agenda-date" :aria-label="dayDescription(group.day, group.tasks.length)" @click="open(group.day)">
              <strong>{{ Number(group.day.slice(5, 7)) }}月{{ Number(group.day.slice(8)) }}日</strong>
              <span>{{ weekdayLabel(group.day) }}</span>
              <small v-if="calendarLabel(group.day)">{{ calendarLabel(group.day) }}</small>
              <em v-if="group.day === store.today">今天</em>
            </button>
            <small>{{ group.tasks.length }} 项</small>
          </header>
          <ul class="agenda-task-list">
            <li v-for="segment in group.tasks" :key="`${segment.task.id}:${group.day}`" class="agenda-task-row">
              <TaskCheck :task="segment.task" />
              <button class="entry agenda-entry ellipsis" :class="{ done: segment.task.completed }"
                      :aria-current="store.draft?.base.id === segment.task.id ? 'true' : undefined" :style="entryStyle(segment.task)"
                      :draggable="canDrag(segment.task)" @dragstart="dragStart(segment, $event)"
                      @click="store.select(segment.task.id)" v-tooltip="entryLabel(segment)">{{ entryLabel(segment) }}</button>
            </li>
          </ul>
        </section>
      </div>

      <div v-else-if="viewMode === 'year'" ref="yearScroll" class="calendar-scroll calendar-year-scroll">
        <div class="year-grid">
          <section v-for="month in yearInfo" :key="month.month" class="year-month" :data-month="month.month">
            <button type="button" class="year-month-title" v-tooltip="`查看 ${month.label}`" @click="openMonthFromYear(month.month)">{{ month.label }}</button>
            <div class="year-weekdays" :style="yearGridStyle">
              <small v-for="label in visibleWeekdayLabels" :key="label">{{ label }}</small>
            </div>
            <div class="year-days" :style="yearGridStyle">
              <button v-for="cell in month.days" :key="cell.day" type="button" class="year-day"
                      :class="{ outside: cell.outside, today: cell.today, selected: cell.selected, 'has-tasks': cell.count > 0 }"
                      :data-day="cell.day" :aria-current="cell.today ? 'date' : undefined"
                      :aria-label="dayDescription(cell.day, cell.count)" @click="openDayFromYear(cell.day)">
                <span>{{ cell.date }}</span>
                <i v-if="cell.count" class="year-dot" aria-hidden="true"></i>
              </button>
            </div>
          </section>
        </div>
      </div>
    </template>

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
          <li v-for="segment in openedTasks" :key="`${segment.task.id}:${segment.day}`">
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
.month-view.hide-weekends .month-weekdays, .month-view.hide-weekends .month-grid { grid-template-columns: 48px repeat(5, minmax(0, 1fr)); }
@media (max-width: 560px) {
  .month-weekdays, .month-grid { grid-template-columns: 32px repeat(7, minmax(0, 1fr)); }
  .month-view.hide-weekends .month-weekdays, .month-view.hide-weekends .month-grid { grid-template-columns: 32px repeat(5, minmax(0, 1fr)); }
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
