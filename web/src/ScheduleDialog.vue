<script setup lang="ts">
import { computed, nextTick, ref } from 'vue'
import { useTasks } from './tasks.ts'
import type { CreateSchedule, Edits, ReminderDraft, Task } from './api.ts'
import { localTime, taskDay } from './views.ts'
import { isSupportedRecurrence } from './recurrence.ts'
import Icon from './Icon.vue'
import DateGrid from './DateGrid.vue'

const emit = defineEmits<{ quick: [schedule: CreateSchedule]; closed: [] }>()
const store = useTasks()
const dialog = ref<HTMLDialogElement>()
const base = ref<Task>()
const task = computed(() => base.value && store.tasks.get(base.value.id))
const page = ref<'日期' | '时间' | '提醒' | '重复'>('日期')
const day = ref('')
const time = ref('')
const period = ref(false)
const periodAllDay = ref(false)
const start = ref('')
const due = ref('')
const startDateText = ref('')
const endDateText = ref('')
const startClockText = ref('')
const endClockText = ref('')
const periodCalendar = ref<'' | 'start' | 'end'>('')
const periodClockMenu = ref<'' | 'start' | 'end'>('')
const recurrence = ref('none')
const continuous = ref(false)
const message = ref('')
let anchor: DOMRect | null = null
let reminderKey = 0

interface ReminderRow {
  key: string
  id?: string
  offsetMinutes: number
  delivered?: boolean
}
const reminderRows = ref<ReminderRow[]>([])
const reminderSnapshot = ref<{ rows: ReminderRow[]; continuous: boolean }>({ rows: [], continuous: false })
const timeSnapshot = ref('')
const repeatSnapshot = ref('none')
const customOpen = ref(false)
const customAmount = ref(30)
const customUnit = ref(1)
const repeatAdvanced = ref(false)
const repeatFrequency = ref<'DAILY' | 'WEEKLY' | 'MONTHLY' | 'YEARLY'>('WEEKLY')
const repeatInterval = ref(1)
const repeatWeekdays = ref<string[]>([])
const skipHolidays = ref(false)

const active = computed(() => task.value && store.isActive(task.value))
const stale = computed(() => task.value?.revision !== base.value?.revision)
const reminderReadonly = computed(() => !!base.value && !active.value)
const reminderControlsDisabled = computed(() => reminderReadonly.value || !!store.writing || stale.value)
const startDate = computed(() => start.value.slice(0, 10))
const endDate = computed(() => due.value.slice(0, 10))
const weekdayOrder = ['MO', 'TU', 'WE', 'TH', 'FR', 'SA', 'SU']
const weekdayNames: Record<string, string> = { MO: '一', TU: '二', WE: '三', TH: '四', FR: '五', SA: '六', SU: '日' }
const repeatNames: Record<string, string> = {
  none: '不重复', daily: '每天', weekly: '每周', monthly: '每月', yearly: '每年',
  workweek: '每周工作日', officialWorkday: '法定工作日', weekend: '每周末',
  officialHoliday: '法定节假日', ebbinghaus: '艾宾浩斯记忆法', custom: '自定义重复',
}
const repeatRules: Record<string, string> = {
  none: 'none', daily: 'daily', weekly: 'weekly', monthly: 'monthly', yearly: 'yearly',
  workweek: 'RRULE:FREQ=WEEKLY;INTERVAL=1;BYDAY=MO,TU,WE,TH,FR',
  officialWorkday: 'RRULE:FREQ=DAILY;INTERVAL=1;TT_SKIP=HOLIDAY,WEEKEND',
  weekend: 'RRULE:FREQ=WEEKLY;INTERVAL=1;BYDAY=SA,SU',
  officialHoliday: 'RRULE:FREQ=DAILY;INTERVAL=1;TT_SKIP=OFFICIAL_WORKDAY',
  ebbinghaus: 'ERULE:NAME=FORGETTINGCURVE;CYCLE=0',
}

function localInput(ms?: number | null) {
  if (ms == null || !Number.isFinite(ms)) return ''
  const { date, time: clock } = localTime(ms)
  return `${date}T${clock}`
}

function validDay(value: string) {
  if (!/^\d{4}-\d{2}-\d{2}$/.test(value)) return false
  const parsed = new Date(`${value}T00:00:00Z`)
  return Number.isFinite(parsed.getTime()) && parsed.toISOString().slice(0, 10) === value
}

function validClock(value: string) {
  return /^(?:[01]\d|2[0-3]):[0-5]\d$/.test(value)
}

function normalizeLocal(value: string) {
  return value.trim().replace(' ', 'T')
}

function validLocal(value: string) {
  const normalized = normalizeLocal(value)
  return validDay(normalized.slice(0, 10)) && normalized[10] === 'T' && validClock(normalized.slice(11))
}

function asUtc(value: string) {
  if (!value.trim()) return null
  const normalized = normalizeLocal(value)
  return validLocal(normalized) ? Date.parse(`${normalized}+08:00`) : NaN
}

function timeValue(index: number) {
  return `${String(Math.floor((index - 1) / 2)).padStart(2, '0')}:${index % 2 ? '00' : '30'}`
}

function syncPeriodInputs() {
  startDateText.value = startDate.value
  endDateText.value = endDate.value
  startClockText.value = start.value.slice(11)
  endClockText.value = due.value.slice(11)
}

function readPeriodInputs() {
  start.value = startDateText.value.trim() ? `${startDateText.value.trim()}T${startClockText.value.trim() || '00:00'}` : ''
  due.value = endDateText.value.trim() ? `${endDateText.value.trim()}T${endClockText.value.trim() || '00:00'}` : ''
}

function place() {
  const popup = dialog.value
  if (!popup || !anchor) return
  const margin = 8
  const height = popup.offsetHeight
  let top = anchor.bottom + 4
  if (top + height > innerHeight - margin && anchor.top - 4 - height >= margin) top = anchor.top - 4 - height
  top = Math.max(margin, Math.min(top, innerHeight - height - margin))
  popup.style.left = `${Math.max(margin, Math.min(anchor.left, innerWidth - popup.offsetWidth - margin))}px`
  popup.style.top = `${top}px`
}

async function focusPage() {
  await nextTick()
  const popup = dialog.value
  if (!popup) return
  place()
  if (page.value === '时间') {
    const selected = popup.querySelector<HTMLButtonElement>('.time-list [aria-pressed="true"]') ||
      popup.querySelector<HTMLButtonElement>('.time-list button')
    selected?.scrollIntoView({ block: 'nearest' })
    selected?.focus()
  } else if (page.value === '提醒') {
    popup.querySelector<HTMLButtonElement>('.reminder-presets [aria-pressed="true"]')?.focus()
  } else if (page.value === '重复') {
    const target = repeatAdvanced.value ? popup.querySelector<HTMLInputElement>('.repeat-interval input') :
      popup.querySelector<HTMLButtonElement>('.repeat-page [aria-pressed="true"]')
    target?.focus()
  } else {
    const selected = popup.querySelector<HTMLButtonElement>('.schedule-main .days [aria-pressed="true"]') ||
      popup.querySelector<HTMLButtonElement>('.schedule-main .date-shortcuts button')
    selected?.focus()
  }
}

function currentAnchor() {
  if (period.value) {
    const date = endDateText.value.trim() || startDateText.value.trim()
    if (!validDay(date)) return null
    if (periodAllDay.value) return Date.parse(`${date}T09:00+08:00`)
    const clock = endClockText.value.trim() || startClockText.value.trim() || '00:00'
    return validClock(clock) ? Date.parse(`${date}T${clock}+08:00`) : null
  }
  if (!validDay(day.value)) return null
  if (!time.value) return Date.parse(`${day.value}T09:00+08:00`)
  return validClock(time.value) ? Date.parse(`${day.value}T${time.value}+08:00`) : null
}

function instant(row: ReminderRow) {
  const baseInstant = currentAnchor()
  return baseInstant == null ? null : baseInstant - row.offsetMinutes * 60000
}

function durationLabel(offset: number) {
  const absolute = Math.abs(offset)
  if (absolute % 10080 === 0) return `${absolute / 10080}周`
  if (absolute % 1440 === 0) return `${absolute / 1440}天`
  if (absolute % 60 === 0) return `${absolute / 60}小时`
  return `${absolute}分钟`
}

function offsetLabel(offset: number) {
  if (!offset) return '准时'
  return offset > 0 ? `提前${durationLabel(offset)}` : `延后${durationLabel(offset)}`
}

interface ReminderPreset { id: string; label: string; offset: number; selected: boolean }
const allDayAnchor = computed(() => period.value ? periodAllDay.value : !time.value)
const reminderPresets = computed<ReminderPreset[]>(() => {
  if (currentAnchor() == null) return []
  const values = allDayAnchor.value ? [0, 1440, 2880, 4320, 10080] : [0, 5, 15, 30, 60, 1440]
  return values.map(offset => ({
    id: `offset-${offset}`, offset, label: offsetLabel(offset),
    selected: reminderRows.value.some(row => row.offsetMinutes === offset),
  }))
})
const reminderSummary = computed(() => {
  if (!reminderRows.value.length) return ''
  const labels = reminderRows.value.map(row => offsetLabel(row.offsetMinutes))
  return labels.length > 2 ? `${labels.slice(0, 2).join('、')} 等 ${labels.length} 项` : labels.join('、')
})
const customPreview = computed(() => {
  const baseInstant = currentAnchor()
  const amount = Number(customAmount.value)
  if (baseInstant == null || !Number.isInteger(amount) || amount < 1) return ''
  return localInput(baseInstant - amount * customUnit.value * 60000).replace('T', ' ')
})

function addRow(offset: number, id?: string, delivered = false) {
  reminderRows.value = [...reminderRows.value, { key: id || `draft-${++reminderKey}`, id, offsetMinutes: offset, delivered }]
}

function togglePreset(preset: ReminderPreset) {
  if (reminderControlsDisabled.value) return
  if (preset.selected) reminderRows.value = reminderRows.value.filter(row => row.offsetMinutes !== preset.offset)
  else addRow(preset.offset)
}

function removeRow(key: string) {
  if (reminderControlsDisabled.value) return
  reminderRows.value = reminderRows.value.filter(row => row.key !== key)
}

function openCustom() {
  if (reminderControlsDisabled.value) return
  customAmount.value = 30
  customUnit.value = 1
  customOpen.value = true
  void nextTick(() => dialog.value?.querySelector<HTMLInputElement>('input[aria-label="自定义提前量"]')?.focus())
}

function addCustomReminder() {
  if (reminderControlsDisabled.value) return false
  const amount = Number(customAmount.value)
  if (currentAnchor() == null) {
    message.value = '请先设置日期或时间，再选择相对提醒。'
    return false
  }
  if (!Number.isInteger(amount) || amount < 1 || amount > 999) {
    message.value = '提前量请输入 1–999 的整数。'
    return false
  }
  const offset = amount * customUnit.value
  if (!reminderRows.value.some(row => row.offsetMinutes === offset)) addRow(offset)
  customOpen.value = false
  message.value = ''
  return true
}

function openReminder() {
  reminderSnapshot.value = { rows: reminderRows.value.map(row => ({ ...row })), continuous: continuous.value }
  customOpen.value = false
  message.value = ''
  page.value = '提醒'
  void focusPage()
}

function cancelReminder() {
  reminderRows.value = reminderSnapshot.value.rows.map(row => ({ ...row }))
  continuous.value = reminderSnapshot.value.continuous
  customOpen.value = false
  page.value = '日期'
  void focusPage()
}

function commitReminder() {
  if (customOpen.value && !addCustomReminder()) return
  if (!reminderRows.value.length && !reminderReadonly.value) continuous.value = false
  page.value = '日期'
  message.value = ''
  void focusPage()
}

function recurrenceKey(rule: string) {
  const normalized = rule.trim()
  for (const [key, value] of Object.entries(repeatRules)) {
    if (value === normalized || value.replace(/^[A-Z]+:/, '') === normalized) return key
  }
  return 'custom'
}

function recurrenceLabel(rule: string) {
  const key = recurrenceKey(rule)
  if (key !== 'custom') return repeatNames[key]
  const interval = Number(/(?:^|;)INTERVAL=(\d{1,3})(?:;|$)/.exec(rule)?.[1] || 1)
  const frequency = /FREQ=(DAILY|WEEKLY|MONTHLY|YEARLY)/.exec(rule)?.[1]
  const unit = frequency === 'DAILY' ? '天' : frequency === 'WEEKLY' ? '周' : frequency === 'MONTHLY' ? '月' : frequency === 'YEARLY' ? '年' : ''
  return unit ? `每 ${interval} ${unit}` : repeatNames.custom
}

function openRepeat() {
  repeatSnapshot.value = recurrence.value
  repeatAdvanced.value = false
  message.value = ''
  page.value = '重复'
  void focusPage()
}

function chooseRepeat(rule: string) {
  recurrence.value = rule
  page.value = '日期'
  message.value = ''
  void focusPage()
}

function openAdvancedRepeat() {
  const rule = recurrence.value
  const frequency = /FREQ=(DAILY|WEEKLY|MONTHLY|YEARLY)/.exec(rule)?.[1]
  repeatFrequency.value = frequency === 'DAILY' || frequency === 'MONTHLY' || frequency === 'YEARLY' ? frequency : 'WEEKLY'
  repeatInterval.value = Number(/(?:^|;)INTERVAL=(\d{1,3})(?:;|$)/.exec(rule)?.[1] || 1)
  const byday = /(?:^|;)BYDAY=([A-Z,]+)/.exec(rule)?.[1]
  repeatWeekdays.value = byday ? byday.split(',').filter(dayName => weekdayOrder.includes(dayName)) : []
  if (repeatFrequency.value === 'WEEKLY' && !repeatWeekdays.value.length) {
    const date = day.value || startDateText.value || store.today
    const index = (new Date(`${date}T00:00:00Z`).getUTCDay() + 6) % 7
    repeatWeekdays.value = [weekdayOrder[index]]
  }
  skipHolidays.value = /(?:^|;)TT_SKIP=(?:HOLIDAY|HOLIDAY,WEEKEND)(?:;|$)/.test(rule)
  repeatAdvanced.value = true
  void focusPage()
}

function toggleWeekday(value: string) {
  repeatWeekdays.value = repeatWeekdays.value.includes(value)
    ? repeatWeekdays.value.filter(dayName => dayName !== value)
    : weekdayOrder.filter(dayName => repeatWeekdays.value.includes(dayName) || dayName === value)
}

function cancelRepeat() {
  recurrence.value = repeatSnapshot.value
  repeatAdvanced.value = false
  page.value = '日期'
  message.value = ''
  void focusPage()
}

function cancelAdvancedRepeat() {
  recurrence.value = repeatSnapshot.value
  repeatAdvanced.value = false
  message.value = ''
  void focusPage()
}

function commitAdvancedRepeat() {
  if (!Number.isInteger(repeatInterval.value) || repeatInterval.value < 1 || repeatInterval.value > 999) {
    message.value = '重复间隔请输入 1–999 的整数。'
    return
  }
  if (repeatFrequency.value === 'WEEKLY' && !repeatWeekdays.value.length) {
    message.value = '每周重复请至少选择一个星期。'
    return
  }
  let rule = `RRULE:FREQ=${repeatFrequency.value};INTERVAL=${repeatInterval.value}`
  if (repeatFrequency.value === 'WEEKLY') rule += `;BYDAY=${repeatWeekdays.value.join(',')}`
  if (skipHolidays.value) rule += ';TT_SKIP=HOLIDAY'
  if (!isSupportedRecurrence(rule)) {
    message.value = '当前重复组合不受支持。'
    return
  }
  recurrence.value = rule
  repeatAdvanced.value = false
  page.value = '日期'
  message.value = ''
  void focusPage()
}

function openTime() {
  timeSnapshot.value = time.value
  message.value = ''
  page.value = '时间'
  void focusPage()
}

function validateTime() {
  if (time.value && !validClock(time.value)) {
    message.value = '请输入 00:00–23:59 时间。'
    return false
  }
  message.value = ''
  return true
}

function cancelTime() {
  time.value = timeSnapshot.value
  page.value = '日期'
  message.value = ''
  void focusPage()
}

function commitTime() {
  if (!validateTime()) return
  page.value = '日期'
  void focusPage()
}

function validateRecurrence() {
  const rule = recurrence.value.trim()
  if (!isSupportedRecurrence(rule)) {
    message.value = '重复规则无效或包含不支持的组合。'
    return false
  }
  recurrence.value = rule || 'none'
  message.value = ''
  return true
}

async function open(item?: Task, quickDay = '', initial: '日期' | '提醒' = '日期', draft?: CreateSchedule) {
  anchor = document.activeElement?.getBoundingClientRect() || null
  if (item && !await store.flush()) return
  const latest = item && store.tasks.get(item.id)
  if (item && !latest) return
  base.value = latest
  page.value = '日期'
  day.value = latest ? taskDay(latest) : quickDay
  const source = latest || draft
  const rangeAllDay = !!source?.allDayDate && !!source?.allDayEndDate
  period.value = source?.startAtUtcMs != null || rangeAllDay
  periodAllDay.value = period.value && !!source?.allDayDate
  start.value = period.value && source?.allDayDate ? `${source.allDayDate}T00:00` : localInput(source?.startAtUtcMs)
  due.value = period.value && source?.allDayDate ? `${source.allDayEndDate || source.allDayDate}T00:00` : localInput(source?.dueAtUtcMs)
  time.value = due.value.slice(11)
  recurrence.value = latest?.recurrence || draft?.recurrence || 'none'
  continuous.value = !!source?.continuousReminder
  reminderRows.value = []
  reminderKey = 0
  syncPeriodInputs()
  const initialAnchor = latest
    ? latest.dueAtUtcMs ?? latest.startAtUtcMs ?? (latest.allDayEndDate || latest.allDayDate
      ? Date.parse(`${latest.allDayEndDate || latest.allDayDate}T09:00+08:00`) : null)
    : currentAnchor()
  if (latest) {
    for (const entry of latest.reminders || []) {
      addRow(initialAnchor == null ? 0 : Math.round((initialAnchor - entry.triggerAtUtcMs) / 60000), entry.id, entry.delivered)
    }
  } else {
    const values = draft?.reminders || (draft?.reminderAtUtcMs != null ? [draft.reminderAtUtcMs] : [])
    for (const value of values) addRow(initialAnchor == null ? 0 : Math.round((initialAnchor - value) / 60000))
  }
  periodCalendar.value = ''
  periodClockMenu.value = ''
  customOpen.value = false
  repeatAdvanced.value = false
  message.value = ''
  store.commandError = ''
  await nextTick()
  const popup = dialog.value!
  popup.showModal()
  place()
  if (initial === '提醒') openReminder()
  else await focusPage()
}

function togglePeriod(next: boolean) {
  readPeriodInputs()
  if (next) {
    if (!start.value && !due.value && day.value) periodAllDay.value = true
    const date = day.value || store.today
    if (!start.value) start.value = `${date}T00:00`
    if (!due.value) due.value = `${date}T${periodAllDay.value ? '00:00' : '01:00'}`
  } else {
    if (!day.value) day.value = (due.value || start.value).slice(0, 10)
    time.value = periodAllDay.value ? '' : due.value.slice(11)
  }
  period.value = next
  periodCalendar.value = ''
  periodClockMenu.value = ''
  syncPeriodInputs()
  void focusPage()
}

function toggleAllDay() {
  readPeriodInputs()
  const from = startDate.value || endDate.value || day.value || store.today
  const to = endDate.value || from
  start.value = `${from}T00:00`
  due.value = `${to}T${periodAllDay.value ? '00:00' : '01:00'}`
  periodCalendar.value = ''
  periodClockMenu.value = ''
  syncPeriodInputs()
}

function togglePeriodCalendar(target: 'start' | 'end') {
  periodClockMenu.value = ''
  periodCalendar.value = periodCalendar.value === target ? '' : target
}

function togglePeriodClock(target: 'start' | 'end') {
  periodCalendar.value = ''
  periodClockMenu.value = periodClockMenu.value === target ? '' : target
}

function choosePeriodClock(target: 'start' | 'end', value: string) {
  if (target === 'start') startClockText.value = value
  else endClockText.value = value
  periodClockMenu.value = ''
}

function sameReminders(item: Task, drafts: ReminderDraft[]) {
  const current = item.reminders || []
  return current.length === drafts.length && current.every((entry, index) =>
    drafts[index].id === entry.id && drafts[index].triggerAtUtcMs === entry.triggerAtUtcMs)
}

async function save(clear = false) {
  readPeriodInputs()
  if (!clear && !period.value && !validateTime()) return
  if (!clear && !validateRecurrence()) return
  if (!clear && period.value) {
    if (!validDay(startDateText.value) || !validDay(endDateText.value)) {
      message.value = '请选择完整的开始和结束日期。'
      return
    }
    if (!periodAllDay.value && (!validClock(startClockText.value) || !validClock(endClockText.value))) {
      message.value = '请输入 HH:mm 时间。'
      return
    }
  }
  const item = base.value
  if (item && stale.value) return
  const periodStartDate = startDate.value || endDate.value
  const periodEndDate = endDate.value || periodStartDate
  const date = clear ? null : period.value ? periodAllDay.value ? periodStartDate || null : null : time.value ? null : day.value || null
  const rangeEnd = !clear && period.value && periodAllDay.value ? periodEndDate || null : null
  const end = rangeEnd && rangeEnd !== date ? rangeEnd : null
  const from = !clear && period.value && !periodAllDay.value ? start.value : ''
  const to = clear ? '' : period.value ? periodAllDay.value ? '' : due.value : time.value ? `${day.value || store.today}T${time.value}` : ''
  const repeat = clear ? 'none' : recurrence.value
  const nextContinuous = !clear && continuous.value
  if (from && to && from > to) {
    message.value = '开始时间不能晚于截止时间。'
    return
  }
  if (date && rangeEnd && rangeEnd < date) {
    message.value = '开始日期不能晚于结束日期。'
    return
  }
  if (!date && !from && !to && repeat !== 'none') {
    message.value = '请先为重复任务指定日期。'
    return
  }
  const drafts: ReminderDraft[] = []
  if (!clear) {
    for (const row of reminderRows.value) {
      const triggerAtUtcMs = instant(row)
      if (triggerAtUtcMs == null || !Number.isSafeInteger(triggerAtUtcMs)) {
        message.value = '提醒需要有效的日期和时间。'
        return
      }
      drafts.push({ ...(row.id ? { id: row.id } : {}), triggerAtUtcMs })
    }
  }
  if (!item) {
    emit('quick', {
      allDayDate: date, allDayEndDate: end, startAtUtcMs: asUtc(from), dueAtUtcMs: asUtc(to), recurrence: repeat,
      reminders: drafts.map(entry => entry.triggerAtUtcMs), continuousReminder: nextContinuous,
    })
    dialog.value?.close()
    return
  }
  const changes: Edits = {}
  if (date !== (item.allDayDate || null)) changes.allDayDate = date
  if (end !== (item.allDayEndDate || null)) changes.allDayEndDate = end
  if (from !== localInput(item.startAtUtcMs)) changes.startAtUtcMs = asUtc(from)
  if (to !== localInput(item.dueAtUtcMs)) changes.dueAtUtcMs = asUtc(to)
  if (repeat !== (item.recurrence || 'none')) changes.recurrence = repeat
  if (nextContinuous !== !!item.continuousReminder) changes.continuousReminder = nextContinuous
  if (clear || !sameReminders(item, drafts)) changes.reminders = drafts
  message.value = ''
  if (!Object.keys(changes).length || await store.change(item, changes)) dialog.value?.close()
}

function outside(event: MouseEvent) {
  const box = dialog.value!.getBoundingClientRect()
  if (event.clientX < box.left || event.clientX > box.right || event.clientY < box.top || event.clientY > box.bottom) dialog.value?.close()
}

defineExpose({ open })
</script>

<template>
  <dialog ref="dialog" class="schedule-dialog" :class="{ 'quick-date': !base, 'period-mode': period, 'subpage-open': page !== '日期' }"
          aria-label="日期与提醒" @click.self="outside" @close="emit('closed')">
    <div v-show="page === '日期'" class="schedule-main">
      <div class="date-tabs">
        <button type="button" :aria-pressed="!period" @click="togglePeriod(false)">日期</button>
        <button type="button" :aria-pressed="period" @click="togglePeriod(true)">时间段</button>
      </div>
      <div v-if="period" class="period-range">
        <div class="period-row">
          <span class="period-label">开始</span>
          <button type="button" class="period-date-preview" aria-label="开始日期" :aria-expanded="periodCalendar === 'start'"
                  @click="togglePeriodCalendar('start')">{{ startDateText || '选择日期' }}</button>
          <span class="period-clock">
            <input v-model="startClockText" type="text" inputmode="numeric" placeholder="HH:mm" aria-label="开始时间"
                   :disabled="periodAllDay" @focus="periodClockMenu = 'start'; periodCalendar = ''">
            <button type="button" class="period-clock-toggle" aria-label="选择开始时间" :disabled="periodAllDay" @click="togglePeriodClock('start')"><Icon name="down" :size="12" /></button>
            <span v-if="periodClockMenu === 'start'" class="period-time-menu time-list">
              <button v-for="i in 48" :key="i" type="button" :aria-pressed="startClockText === timeValue(i)" @click="choosePeriodClock('start', timeValue(i))">{{ timeValue(i) }}</button>
            </span>
          </span>
        </div>
        <DateGrid v-if="periodCalendar === 'start'" v-model="startDateText" class="period-inline-calendar" @update:modelValue="periodCalendar = ''" />
        <div class="period-row">
          <span class="period-label">结束</span>
          <button type="button" class="period-date-preview" aria-label="结束日期" :aria-expanded="periodCalendar === 'end'"
                  @click="togglePeriodCalendar('end')">{{ endDateText || '选择日期' }}</button>
          <span class="period-clock">
            <input v-model="endClockText" type="text" inputmode="numeric" placeholder="HH:mm" aria-label="结束时间"
                   :disabled="periodAllDay" @focus="periodClockMenu = 'end'; periodCalendar = ''">
            <button type="button" class="period-clock-toggle" aria-label="选择结束时间" :disabled="periodAllDay" @click="togglePeriodClock('end')"><Icon name="down" :size="12" /></button>
            <span v-if="periodClockMenu === 'end'" class="period-time-menu time-list">
              <button v-for="i in 48" :key="i" type="button" :aria-pressed="endClockText === timeValue(i)" @click="choosePeriodClock('end', timeValue(i))">{{ timeValue(i) }}</button>
            </span>
          </span>
        </div>
        <DateGrid v-if="periodCalendar === 'end'" v-model="endDateText" class="period-inline-calendar" @update:modelValue="periodCalendar = ''" />
        <label class="period-all-day"><input v-model="periodAllDay" type="checkbox" @change="toggleAllDay">全天</label>
      </div>
      <DateGrid v-else v-model="day" />
      <div class="date-entries">
        <button v-if="!period" @click="openTime"><Icon name="clock" />时间<small>{{ time }}</small><Icon name="right" :size="12" class="entry-chevron" /></button>
        <button v-if="!base || active || reminderRows.length" @click="openReminder"><Icon name="bell" />提醒<small>{{ reminderSummary }}</small><Icon name="right" :size="12" class="entry-chevron" /></button>
        <button @click="openRepeat"><Icon name="repeat" />重复<small>{{ recurrence === 'none' ? '' : recurrenceLabel(recurrence) }}</small><Icon name="right" :size="12" class="entry-chevron" /></button>
      </div>
    </div>

    <div v-if="page !== '日期'" class="schedule-subpage">
      <div class="subpage-head">
        <button class="icon-button flipped" aria-label="返回日期" @click="page === '时间' ? cancelTime() : page === '提醒' ? cancelReminder() : cancelRepeat()"><Icon name="right" :size="16" /></button>
        <strong>{{ page }}</strong>
      </div>

      <template v-if="page === '时间'">
        <label>设置时间<input v-model="time" type="text" inputmode="numeric" placeholder="HH:mm" aria-label="任务时间" @keydown.enter.prevent="commitTime"></label>
        <button class="text-action" @click="time = ''; commitTime()">不指定时间</button>
        <div class="time-list">
          <button v-for="i in 48" :key="i" :aria-pressed="time === timeValue(i)" @click="time = timeValue(i); commitTime()">{{ timeValue(i) }}</button>
        </div>
      </template>

      <template v-if="page === '提醒'">
        <small class="subpage-note">可添加多项，确定后随日期一起保存</small>
        <small class="reminder-draft-summary">当前：{{ reminderSummary || '无提醒' }}</small>
        <div class="date-entries reminder-presets">
          <button v-for="preset in reminderPresets" :key="preset.id" type="button" :aria-pressed="preset.selected" :disabled="reminderControlsDisabled" @click="togglePreset(preset)">
            {{ preset.label }}<Icon v-if="preset.selected" name="check" :size="16" />
          </button>
          <small v-if="!reminderPresets.length">请先设置日期或时间，再选择相对提醒。</small>
          <button type="button" :disabled="reminderControlsDisabled" @click="openCustom"><Icon name="plus" :size="14" />自定义</button>
        </div>
        <form v-if="customOpen" class="reminder-custom" @submit.prevent="addCustomReminder">
          <div class="reminder-custom-fields">
            <label>提前量<input v-model.number="customAmount" type="number" min="1" max="999" step="1" aria-label="自定义提前量" :disabled="reminderControlsDisabled" required></label>
            <label>单位<select v-model.number="customUnit" aria-label="自定义提前单位" :disabled="reminderControlsDisabled">
              <option :value="1">分钟</option><option :value="60">小时</option><option :value="1440">天</option><option :value="10080">周</option>
            </select></label>
          </div>
          <small v-if="customPreview">将在 {{ customPreview }} 提醒</small>
          <div class="inline-actions"><button type="button" class="plain" @click="customOpen = false">取消</button><button class="primary" :disabled="reminderControlsDisabled">确定</button></div>
        </form>
        <ul class="reminders">
          <li v-for="row in reminderRows" :key="row.key">
            <span>{{ offsetLabel(row.offsetMinutes) }}<small v-if="instant(row) != null">{{ localInput(instant(row)).replace('T', ' ') }}</small></span>
            <small v-if="row.delivered">已提醒</small>
            <button class="icon-button" aria-label="删除提醒" :disabled="reminderControlsDisabled" @click="removeRow(row.key)"><Icon name="close" :size="16" /></button>
          </li>
        </ul>
        <label class="continuous-toggle"><input v-model="continuous" type="checkbox" :disabled="!reminderRows.length || reminderControlsDisabled">持续提醒<small>未处理时每 30 秒提醒，持续 30 分钟</small></label>
      </template>

      <div v-if="page === '重复' && !repeatAdvanced" class="date-entries repeat-page">
        <button v-for="(label, key) in repeatNames" v-show="key !== 'custom'" :key="key" :data-rule="key"
                :aria-pressed="recurrenceKey(recurrence) === key" @click="chooseRepeat(repeatRules[key])">
          {{ label }}<Icon v-if="recurrenceKey(recurrence) === key" name="check" :size="16" />
        </button>
        <button :aria-pressed="recurrenceKey(recurrence) === 'custom'" @click="openAdvancedRepeat">
          自定义<Icon v-if="recurrenceKey(recurrence) === 'custom'" name="check" :size="16" />
        </button>
      </div>

      <div v-else-if="page === '重复'" class="repeat-advanced">
        <label class="repeat-interval">每<input v-model.number="repeatInterval" type="number" min="1" max="999" step="1" aria-label="重复间隔">
          <select v-model="repeatFrequency" aria-label="重复单位">
            <option value="DAILY">天</option><option value="WEEKLY">周</option><option value="MONTHLY">月</option><option value="YEARLY">年</option>
          </select>重复
        </label>
        <div v-if="repeatFrequency === 'WEEKLY'" class="repeat-weekdays" aria-label="按星期重复">
          <button v-for="weekday in weekdayOrder" :key="weekday" type="button" :aria-pressed="repeatWeekdays.includes(weekday)" @click="toggleWeekday(weekday)">周{{ weekdayNames[weekday] }}</button>
        </div>
        <label class="continuous-toggle"><input v-model="skipHolidays" type="checkbox">跳过法定节假日</label>
      </div>
    </div>

    <p v-if="stale" class="error" role="alert">任务已在别处更改，请重新打开日期设置。</p>
    <p v-else-if="message || store.commandError" class="error" role="alert">{{ message || store.commandError }}</p>
    <footer v-if="page === '日期'">
      <button class="plain schedule-clear" :disabled="!!store.writing || stale" @click="save(true)">清除</button>
      <button class="primary" :disabled="!!store.writing || stale" @click="save()">确定</button>
    </footer>
    <footer v-else-if="page === '时间'"><button class="plain" @click="cancelTime">取消</button><button class="primary" @click="commitTime">确定</button></footer>
    <footer v-else-if="page === '提醒'"><button class="plain" @click="cancelReminder">取消</button><button class="primary" @click="commitReminder">确定</button></footer>
    <footer v-else-if="!repeatAdvanced"><button class="plain" @click="cancelRepeat">取消</button></footer>
    <footer v-else><button class="plain" @click="cancelAdvancedRepeat">取消</button><button class="primary" @click="commitAdvancedRepeat">确定</button></footer>
  </dialog>
</template>
