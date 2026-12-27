<script setup lang="ts">
import { computed, ref, watch } from 'vue'
import { useTasks } from './tasks.ts'
import { calendarDays, shiftDay, shiftMonth } from './views.ts'
import Icon, { type IconName } from './Icon.vue'
import MonthNavigator from './MonthNavigator.vue'

const store = useTasks()
const root = ref<HTMLElement>()
const day = defineModel<string>({ required: true })
const month = ref(day.value || store.today)
watch(() => day.value, value => { if (value) month.value = value })
const days = computed(() => calendarDays(month.value))
const shortcuts = computed<[string, string, IconName][]>(() => [
  ['今天', store.today, 'quickToday'], ['明天', shiftDay(store.today, 1), 'tomorrow'],
  ['7天后', shiftDay(store.today, 7), 'quickNextWeek'], ['下个月同日', shiftMonth(store.today, 1), 'quickNextMonth'],
])

function choose(date: string) {
  day.value = date
  month.value = date
}

function dateName(iso: string) {
  const weekday = ['日', '一', '二', '三', '四', '五', '六'][new Date(iso).getUTCDay()]
  return `${Number(iso.slice(0, 4))}年${Number(iso.slice(5, 7))}月${Number(iso.slice(8))}日，星期${weekday}`
}

function step(event: KeyboardEvent, date: string) {
  if (event.altKey || event.ctrlKey || event.metaKey) return
  const offsets: Record<string, number> = { ArrowUp: -7, ArrowDown: 7, ArrowLeft: -1, ArrowRight: 1 }
  let target = ''
  if (offsets[event.key]) target = shiftDay(date, offsets[event.key])
  else if (event.key === 'Home') target = shiftDay(date, -((new Date(date).getUTCDay() + 6) % 7))
  else if (event.key === 'End') target = shiftDay(date, 6 - ((new Date(date).getUTCDay() + 6) % 7))
  else if (event.key === 'PageUp' || event.key === 'PageDown') target = shiftMonth(date, event.key === 'PageUp' ? -1 : 1)
  else return
  event.preventDefault()
  choose(target)
  requestAnimationFrame(() => root.value?.querySelector<HTMLButtonElement>('.days [aria-pressed="true"]')?.focus())
}
</script>

<template>
  <div ref="root" class="date-grid">
    <div class="date-shortcuts">
      <button v-for="[label, iso, icon] in shortcuts" :key="label" type="button" class="icon-button" v-tooltip="label" :aria-label="label" @click="choose(iso)">
        <Icon :name="icon" :size="26" />
      </button>
    </div>
    <MonthNavigator v-model:month="month" :today="store.today" @today="choose">
      <div class="days">
        <small v-for="label in '一二三四五六日'" :key="label">{{ label }}</small>
        <button v-for="iso in days" :key="iso" type="button" :aria-label="dateName(iso)" :aria-pressed="day === iso"
                :class="{ today: store.today === iso, outside: iso.slice(0, 7) !== month.slice(0, 7) }"
                :tabindex="iso === (days.includes(day) ? day : month) ? 0 : -1" @keydown="step($event, iso)" @click="choose(iso)">{{ Number(iso.slice(8)) }}</button>
      </div>
    </MonthNavigator>
  </div>
</template>
