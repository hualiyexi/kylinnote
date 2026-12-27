<script setup lang="ts">
import { computed, nextTick, ref, useId, watch } from 'vue'
import type { Task } from './api.ts'
import { expandTasksByDay } from './calendar.ts'
import { calendarDays, shiftDay } from './views.ts'
import { holidayKind, type HolidayKind } from './holidays.ts'
import Icon from './Icon.vue'
import MonthNavigator from './MonthNavigator.vue'
import './mini-calendar.css'

// Props in, events out: the calendar never reads the store, so it renders with fixture data too.
const props = defineProps<{ today: string; selected: string; tasks: Task[] }>()
const emit = defineEmits<{ select: [day: string] }>()

const isDay = (value: string) => /^\d{4}-\d{2}-\d{2}$/.test(value)
const weekdayLabels = ['一', '二', '三', '四', '五', '六', '日']
const weekdayNames = ['日', '一', '二', '三', '四', '五', '六']

const root = ref<HTMLElement>()
const bodyId = useId()
const expanded = ref(false)
const monthPanel = ref(false)

// The anchor drives the collapsed week: the selected day, otherwise today.
const anchor = computed(() => isDay(props.selected) ? props.selected : isDay(props.today) ? props.today : '1970-01-01')
const visibleMonth = ref(anchor.value)
// Roving tab stop: the day that last had focus, falling back to the anchor.
const cursor = ref(anchor.value)

const week = computed(() => {
  const grid = calendarDays(anchor.value)
  const start = grid.indexOf(anchor.value)
  return grid.slice(start - start % 7, start - start % 7 + 7)
})
const days = computed(() => expanded.value ? calendarDays(visibleMonth.value) : week.value)
const reference = computed(() => (expanded.value ? visibleMonth.value : anchor.value).slice(0, 7))
const monthTitle = computed(() => `${visibleMonth.value.slice(0, 4)}年${Number(visibleMonth.value.slice(5, 7))}月`)

// Dots mark every day a dated task occupies, so a multi-day task dots each of its
// days and the count always equals the tooltip's. Trash, notes and abandoned items
// never mark a day; completed tasks still do unless the parent passes a filtered list.
const dots = computed(() => expandTasksByDay(props.tasks.filter(task =>
  !task.deleted && task.kind !== 'note' && task.status !== 'abandoned'), days.value))

interface Cell {
  day: string
  date: number
  outside: boolean
  today: boolean
  selected: boolean
  count: number
  holiday: HolidayKind
}

const cells = computed<Cell[]>(() => days.value.map(day => ({
  day,
  date: Number(day.slice(8)),
  outside: day.slice(0, 7) !== reference.value,
  today: day === props.today,
  selected: day === props.selected,
  count: dots.value.get(day)?.length || 0,
  holiday: holidayKind(day),
})))

const tabStop = computed(() => {
  const list = days.value
  if (list.includes(cursor.value)) return cursor.value
  if (list.includes(anchor.value)) return anchor.value
  const first = `${reference.value}-01`
  return list.includes(first) ? first : list[0]
})

function dayLabel(cell: Cell) {
  const weekday = weekdayNames[new Date(cell.day).getUTCDay()]
  const parts = [`${cell.day.slice(0, 4)}年${Number(cell.day.slice(5, 7))}月${cell.date}日，星期${weekday}`]
  if (cell.today) parts.push('今天')
  if (cell.selected) parts.push('已选中')
  if (cell.holiday) parts.push(cell.holiday === 'holiday' ? '法定节假日' : '调休上班')
  if (cell.count) parts.push(`${cell.count} 项任务`)
  return parts.join('，')
}

function current(cell: Cell) {
  return cell.selected ? 'true' : cell.today ? 'date' : undefined
}

async function focusDay(day: string) {
  await nextTick()
  root.value?.querySelector<HTMLButtonElement>(`.mini-day[data-day="${day}"]`)?.focus()
}

// Moving outside the visible cells expands the strip, or pages the month once expanded.
async function move(target: string) {
  cursor.value = target
  if (!days.value.includes(target)) {
    visibleMonth.value = target
    expanded.value = true
  }
  await focusDay(target)
}

function step(event: KeyboardEvent, day: string) {
  if (event.altKey || event.ctrlKey || event.metaKey) return
  const weekday = (new Date(day).getUTCDay() + 6) % 7
  let target = ''
  switch (event.key) {
    case 'ArrowLeft': target = shiftDay(day, -1); break
    case 'ArrowRight': target = shiftDay(day, 1); break
    case 'ArrowUp': target = shiftDay(day, -7); break
    case 'ArrowDown': target = shiftDay(day, 7); break
    case 'Home': target = shiftDay(day, -weekday); break
    case 'End': target = shiftDay(day, 6 - weekday); break
    default: return
  }
  event.preventDefault()
  void move(target)
}

function choose(day: string) {
  cursor.value = day
  visibleMonth.value = day
  emit('select', day)
}

// Keyboard toggles (detail === 0) move focus to the anchor day of the new layout;
// mouse toggles leave focus on the handle, which stays in place.
async function toggle(event: MouseEvent) {
  const keyboard = event.detail === 0
  expanded.value = !expanded.value
  if (!expanded.value) {
    visibleMonth.value = anchor.value
    // The header that owns the panel disappears with the month grid.
    monthPanel.value = false
  }
  cursor.value = tabStop.value
  if (keyboard) await focusDay(tabStop.value)
}

// A new selection (or a new today while nothing is selected) brings the month back in view.
watch(anchor, value => {
  visibleMonth.value = value
  cursor.value = value
})
</script>

<template>
  <div ref="root" class="mini-calendar" :class="{ 'is-expanded': expanded }" role="group" aria-label="小日历">
    <button type="button" class="mini-handle" :aria-expanded="expanded" :aria-controls="bodyId"
            :aria-label="expanded ? '收起日历' : '展开日历'" v-tooltip="expanded ? '收起日历' : '展开日历'"
            @click="toggle">
      <Icon name="down" :size="12" :class="{ 'is-open': expanded }" />
    </button>
    <div :id="bodyId" class="mini-body">
      <MonthNavigator v-model:month="visibleMonth" v-model:panel="monthPanel" compact :header="expanded" :today="today" @today="choose">
        <div v-if="expanded" class="mini-weekdays" aria-hidden="true">
          <small v-for="label in weekdayLabels" :key="label">{{ label }}</small>
        </div>
        <div class="mini-days" :class="{ 'is-week': !expanded }" role="group" :aria-label="expanded ? monthTitle : '本周'">
          <button v-for="(cell, index) in cells" :key="cell.day" type="button" class="mini-day"
                  :class="{ 'is-today': cell.today, 'is-selected': cell.selected, 'is-outside': cell.outside }"
                  :data-day="cell.day" :aria-label="dayLabel(cell)" :aria-current="current(cell)" v-tooltip="dayLabel(cell)"
                  :tabindex="tabStop === cell.day ? 0 : -1"
                  @focusin="cursor = cell.day" @keydown="step($event, cell.day)" @click="choose(cell.day)">
            <small v-if="!expanded" class="mini-label">{{ weekdayLabels[index] }}</small>
            <span class="mini-num">{{ cell.date }}<Icon v-if="cell.holiday" class="mini-holiday" :size="12"
                  :name="cell.holiday === 'holiday' ? 'calendarHoliday' : 'calendarWorkday'" /></span>
            <span class="mini-dot" :class="{ 'has-tasks': cell.count > 0 }"></span>
          </button>
        </div>
      </MonthNavigator>
    </div>
  </div>
</template>
