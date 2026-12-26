<script setup lang="ts">
import { computed, nextTick, ref } from 'vue'
import { useTasks } from './tasks.ts'
import type { Edits, Task } from './api.ts'
import { localTime, shiftDay, taskDay } from './views.ts'
import Icon from './Icon.vue'
import DateGrid from './DateGrid.vue'

const emit = defineEmits<{ quick: [date: string] }>()
const store = useTasks()
const dialog = ref<HTMLDialogElement>()
const base = ref<Task>()
const task = computed(() => base.value && store.tasks.get(base.value.id))
const page = ref<'日期' | '时间' | '提醒' | '重复'>('日期')
const day = ref('')
const time = ref('')
const period = ref(false)
const start = ref('')
const due = ref('')
const recurrence = ref('none')
const reminder = ref('')
const message = ref('')
const repeats: Record<string, string> = {
  none: '不重复', daily: '每天', weekly: '每周', monthly: '每月',
  'RRULE:FREQ=YEARLY': '每年', 'RRULE:FREQ=WEEKLY;BYDAY=MO,TU,WE,TH,FR': '工作日',
}
const active = computed(() => task.value && store.isActive(task.value))
const stale = computed(() => task.value?.revision !== base.value?.revision)

function localInput(ms?: number | null) {
  if (ms == null) return ''
  const { date, time } = localTime(ms)
  return `${date}T${time}`
}

function asUtc(value: string) {
  return value ? Date.parse(`${value}+08:00`) : null
}

async function open(item?: Task, quickDay = '', initial: '日期' | '提醒' = '日期') {
  const anchor = document.activeElement?.getBoundingClientRect()
  if (item && !await store.flush()) return
  const latest = item && store.tasks.get(item.id)
  if (item && !latest) return
  base.value = latest
  page.value = initial
  day.value = latest ? taskDay(latest) : quickDay
  period.value = latest?.startAtUtcMs != null
  start.value = localInput(latest?.startAtUtcMs)
  due.value = localInput(latest?.dueAtUtcMs)
  time.value = due.value.slice(11)
  recurrence.value = latest?.recurrence || 'none'
  reminder.value = ''
  message.value = ''
  store.commandError = ''
  await nextTick()
  const popup = dialog.value!
  popup.showModal()
  if (anchor) {
    popup.style.left = `${Math.max(8, Math.min(anchor.left, innerWidth - popup.offsetWidth - 8))}px`
    popup.style.top = `${Math.max(8, Math.min(anchor.bottom + 4, innerHeight - popup.offsetHeight - 8))}px`
  }
}

function togglePeriod(next: boolean) {
  if (next && !due.value && !start.value) due.value = `${day.value || store.today}T${time.value || '09:00'}`
  if (!next && !day.value) day.value = (due.value || start.value).slice(0, 10)
  period.value = next
}

async function save(clear = false) {
  const item = base.value
  if (!item) {
    emit('quick', clear ? '' : day.value)
    dialog.value?.close()
    return
  }
  if (stale.value) return
  const changes: Edits = {}
  const date = clear || period.value || time.value ? null : day.value || null
  const from = !clear && period.value ? start.value : ''
  const to = clear ? '' : period.value ? due.value : time.value ? `${day.value || store.today}T${time.value}` : ''
  const repeat = clear ? 'none' : recurrence.value
  if (from && to && from > to) {
    message.value = '开始时间不能晚于截止时间。'
    return
  }
  if (!date && !from && !to && repeat !== 'none') {
    message.value = '请先为重复任务指定日期。'
    return
  }
  if (date !== (item.allDayDate || null)) changes.allDayDate = date
  if (from !== localInput(item.startAtUtcMs)) changes.startAtUtcMs = asUtc(from)
  if (to !== localInput(item.dueAtUtcMs)) changes.dueAtUtcMs = asUtc(to)
  if (repeat !== (item.recurrence || 'none')) changes.recurrence = repeat
  message.value = ''
  if (!Object.keys(changes).length || await store.change(item, changes)) dialog.value?.close()
}

async function updateReminder(removeId?: string) {
  const item = task.value
  if (!item || stale.value) return
  const instant = asUtc(reminder.value)
  if (!removeId && !instant) return
  message.value = ''
  const success = await store.change(item, removeId ? { removeReminder: removeId } : { addReminder: instant! })
  if (success) {
    base.value = store.tasks.get(item.id)
    if (!removeId) reminder.value = ''
  }
}

function outside(event: MouseEvent) {
  const box = dialog.value!.getBoundingClientRect()
  if (event.clientX < box.left || event.clientX > box.right || event.clientY < box.top || event.clientY > box.bottom) dialog.value?.close()
}

defineExpose({ open })
</script>

<template>
  <dialog ref="dialog" class="schedule-dialog" :class="{ 'quick-date': !base }" aria-label="日期与提醒" @click.self="outside">
    <template v-if="page === '日期'">
      <div v-if="base" class="date-tabs">
        <button :aria-pressed="!period" @click="togglePeriod(false)">日期</button>
        <button :aria-pressed="period" @click="togglePeriod(true)">时间段</button>
      </div>
      <template v-if="period">
        <label>开始（北京时间）<input v-model="start" type="datetime-local"></label>
        <label>截止（北京时间）<input v-model="due" type="datetime-local"></label>
      </template>
      <DateGrid v-else v-model="day" />
      <div v-if="base" class="date-entries">
        <button v-if="!period" @click="page = '时间'"><Icon name="clock" />时间<small>{{ time }}</small></button>
        <button v-if="active || task?.reminders?.length" @click="page = '提醒'"><Icon name="bell" />提醒<small>{{ task?.reminders?.length || '' }}</small></button>
        <button @click="page = '重复'"><Icon name="repeat" />重复<small>{{ repeats[recurrence] || '自定义' }}</small></button>
      </div>
    </template>
    <template v-else>
      <div class="subpage-head">
        <button class="icon-button flipped" aria-label="返回日期" @click="page = '日期'"><Icon name="right" :size="16" /></button>
        <strong>{{ page }}</strong><small>北京时间</small>
      </div>
      <template v-if="page === '时间'">
        <label>设置时间<input v-model="time" type="time"></label>
        <button class="text-action" @click="time = ''; page = '日期'">不指定时间</button>
        <div class="time-list">
          <button v-for="i in 48" :key="i" @click="time = `${String(Math.floor((i - 1) / 2)).padStart(2, '0')}:${i % 2 ? '00' : '30'}`; page = '日期'">
            {{ String(Math.floor((i - 1) / 2)).padStart(2, '0') }}:{{ i % 2 ? '00' : '30' }}
          </button>
        </div>
      </template>
      <div v-if="page === '重复'" class="date-entries">
        <button v-for="(label, rule) in repeats" :key="rule" @click="recurrence = rule; page = '日期'">
          {{ label }}<Icon v-if="recurrence === rule" name="check" :size="16" />
        </button>
        <label>自定义重复规则<input v-model="recurrence" type="text" placeholder="RRULE:FREQ=WEEKLY"></label>
      </div>
      <template v-if="page === '提醒'">
        <small>添加和删除立即生效</small>
        <ul class="reminders">
          <li v-for="entry in task?.reminders" :key="entry.id">
            {{ localInput(entry.triggerAtUtcMs).replace('T', ' ') }}
            <small v-if="entry.delivered">已提醒</small>
            <button v-if="active" class="icon-button" aria-label="删除提醒" :disabled="!!store.writing || stale" @click="updateReminder(entry.id)"><Icon name="close" :size="16" /></button>
          </li>
        </ul>
        <form v-if="active" @submit.prevent="updateReminder()">
          <div class="date-entries">
            <button v-for="offset in [0, 1, 2, 3, 7]" :key="offset" type="button"
                    @click="reminder = `${shiftDay(day || store.today, -offset)}T09:00`">{{ offset ? `提前 ${offset} 天` : '当天' }}（09:00）</button>
          </div>
          <label>自定义提醒时间<input v-model="reminder" type="datetime-local" aria-label="提醒时间" required></label>
          <button class="text-action" :disabled="!!store.writing || stale || !reminder">添加提醒</button>
        </form>
      </template>
    </template>
    <p v-if="stale" class="error" role="alert">任务已在别处更改，请重新打开日期设置。</p>
    <p v-else-if="message || store.commandError" class="error" role="alert">{{ message || store.commandError }}</p>
    <footer v-if="page === '日期'">
      <button class="plain" :disabled="!!store.writing || stale" @click="save(true)">清除</button>
      <button class="primary" :disabled="!!store.writing || stale" @click="save()">确定</button>
    </footer>
    <footer v-else><button class="primary" @click="page = '日期'">返回日期</button></footer>
  </dialog>
</template>
