<script setup lang="ts">
import { computed, ref } from 'vue'
import { useTasks } from './tasks.ts'
import { calendarDays, shiftDay, shiftMonth } from './views.ts'
import Icon, { type IconName } from './Icon.vue'

const store = useTasks()
const day = defineModel<string>({ required: true })
const month = ref(day.value || store.today)
const days = computed(() => calendarDays(month.value))
const shortcuts = computed<[string, string, IconName][]>(() => [
  ['今天', store.today, 'calendar'], ['明天', shiftDay(store.today, 1), 'tomorrow'],
  ['7天后', shiftDay(store.today, 7), 'week'], ['下个月同日', shiftMonth(store.today, 1), 'grid'],
])

function choose(date: string) {
  day.value = date
  month.value = date
}

function step(event: KeyboardEvent, date: string) {
  const offsets: Record<string, number> = { ArrowUp: -7, ArrowDown: 7, ArrowLeft: -1, ArrowRight: 1 }
  if (!offsets[event.key]) return
  event.preventDefault()
  choose(shiftDay(date, offsets[event.key]))
  requestAnimationFrame(() => document.querySelector<HTMLButtonElement>('dialog[open] .days [aria-pressed="true"]')?.focus())
}
</script>

<template>
  <div class="date-grid">
    <div class="date-shortcuts">
      <button v-for="[label, iso, icon] in shortcuts" :key="label" type="button" class="icon-button" :title="label" :aria-label="label" @click="choose(iso)">
        <Icon :name="icon" :day="label === '今天' ? Number(iso.slice(8)) : undefined" />
      </button>
    </div>
    <div class="month-header">
      <strong aria-live="polite">{{ month.slice(0, 4) }}年{{ Number(month.slice(5, 7)) }}月</strong>
      <span class="spacer"></span>
      <button type="button" class="icon-button flipped" aria-label="上一月" @click="month = shiftMonth(month, -1)"><Icon name="right" :size="14" /></button>
      <button type="button" class="icon-button" title="回到本月" aria-label="回到本月" @click="month = store.today"><span class="month-dot"></span></button>
      <button type="button" class="icon-button" aria-label="下一月" @click="month = shiftMonth(month, 1)"><Icon name="right" :size="14" /></button>
    </div>
    <div class="days">
      <small v-for="label in '一二三四五六日'" :key="label">{{ label }}</small>
      <button v-for="iso in days" :key="iso" type="button" :aria-label="iso" :aria-pressed="day === iso"
              :class="{ today: store.today === iso, outside: iso.slice(0, 7) !== month.slice(0, 7) }"
              :tabindex="iso === (days.includes(day) ? day : month) ? 0 : -1" @keydown="step($event, iso)" @click="choose(iso)">{{ Number(iso.slice(8)) }}</button>
    </div>
  </div>
</template>
