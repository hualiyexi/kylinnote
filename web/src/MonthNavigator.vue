<script setup lang="ts">
import { computed, nextTick, ref, useId, watch } from 'vue'
import { shiftMonth } from './views.ts'
import Icon from './Icon.vue'

// Month navigation only. The day grid lives in the default slot and keeps its own
// keys, cursor and selection; the title swaps that grid for a twelve-month panel
// without unmounting it, so nothing is laid out again when the grid returns.
// `month` is a YYYY-MM-DD day inside the shown month: only YYYY-MM is displayed,
// paging clamps the day to the end of the target month, and a value is always
// written back in the same format.
const month = defineModel<string>('month', { required: true })
const panel = defineModel<boolean>('panel', { default: false })
const props = withDefaults(defineProps<{
  /** YYYY-MM-DD; marks that month with a small dot in the panel. */
  today?: string
  /** Mini style: 26px header, 24px controls, fills the parent's remaining height. */
  compact?: boolean
  /** Set false while the host shows only a week strip; the panel stays closed then. */
  header?: boolean
  /** Accessible name of the group. */
  label?: string
}>(), { today: '', compact: false, header: true, label: '月份导航' })
const emit = defineEmits<{ select: [month: string]; today: [day: string] }>()
defineSlots<{ default?: (scope: { month: string; panel: boolean }) => unknown }>()

const isDay = (value: string) => /^\d{4}-\d{2}-\d{2}$/.test(value)
const pad = (value: number) => String(value).padStart(2, '0')
const labels = Array.from({ length: 12 }, (_, position) => `${position + 1}月`)
const panelId = useId()
const title = ref<HTMLButtonElement>()
const panelEl = ref<HTMLElement>()

// An unknown month shows today's month; only a page or a pick writes a day back.
const current = computed(() => isDay(month.value) ? month.value : isDay(props.today) ? props.today : '1970-01-01')
const year = computed(() => current.value.slice(0, 4))
const currentMonth = computed(() => Number(current.value.slice(5, 7)) - 1)
const open = computed(() => panel.value && props.header)
const titleText = computed(() => open.value ? `${year.value}年` : `${year.value}年${currentMonth.value + 1}月`)
const prevLabel = computed(() => open.value ? '上一年' : '上一月')
const nextLabel = computed(() => open.value ? '下一年' : '下一月')
const todayIndex = computed(() => isDay(props.today) && props.today.slice(0, 4) === year.value
  ? Number(props.today.slice(5, 7)) - 1 : -1)

// Roving tab stop of the panel: the month that last had focus, the shown month to begin with.
const cursor = ref(currentMonth.value)

function page(amount: number) {
  const next = shiftMonth(current.value, open.value ? amount * 12 : amount)
  if (isDay(next)) month.value = next
}

function goToday() {
  if (!isDay(props.today)) return
  month.value = props.today
  panel.value = false
  emit('today', props.today)
}

function pick(target: number) {
  const next = shiftMonth(current.value, target - currentMonth.value)
  month.value = next
  emit('select', next)
  panel.value = false
}

function focusMonth(target: number) {
  panelEl.value?.querySelectorAll<HTMLButtonElement>('.month-nav-month')[target]?.focus()
}

async function openPanel() {
  cursor.value = currentMonth.value
  panel.value = true
  await nextTick()
  focusMonth(cursor.value)
}

function toggle() {
  if (panel.value) panel.value = false
  else void openPanel()
}

// Closing hands focus back to the title. Chrome only fixes up focus on a hidden
// element at the next frame, so the panel's own buttons still count as dropped focus;
// a host that moved focus anywhere else is left alone.
watch(panel, async (value, was) => {
  if (value || !was) return
  await nextTick()
  const active = document.activeElement
  if (active === document.body || panelEl.value?.contains(active)) title.value?.focus()
})

// Escape only answers while the panel is open, and stops there so the host's own
// Escape handling (deselecting a task) does not run as well.
function close(event: KeyboardEvent) {
  event.preventDefault()
  event.stopPropagation()
  panel.value = false
}

function headerKey(event: KeyboardEvent) {
  if (event.key === 'Escape' && open.value) {
    close(event)
  } else if (!event.altKey && !event.ctrlKey && !event.metaKey &&
             (event.key === 'ArrowLeft' || event.key === 'ArrowRight')) {
    event.preventDefault()
    page(event.key === 'ArrowLeft' ? -1 : 1)
  }
}

// Arrows stay inside the shown year; the header buttons are what change the year.
function panelKey(event: KeyboardEvent) {
  if (event.key === 'Escape') {
    close(event)
    return
  }
  if (event.altKey || event.ctrlKey || event.metaKey) return
  let target = cursor.value
  switch (event.key) {
    case 'ArrowLeft': target -= 1; break
    case 'ArrowRight': target += 1; break
    case 'ArrowUp': target -= 3; break
    case 'ArrowDown': target += 3; break
    case 'Home': target = 0; break
    case 'End': target = 11; break
    default: return
  }
  event.preventDefault()
  cursor.value = target = Math.min(11, Math.max(0, target))
  focusMonth(target)
}
</script>

<template>
  <div class="month-nav" :class="{ 'is-panel': open, 'is-compact': compact, 'is-headerless': !header }"
       role="group" :aria-label="label">
    <div v-if="header" class="month-nav-header" @keydown="headerKey">
      <button ref="title" type="button" class="month-nav-title" :aria-expanded="open" :aria-controls="panelId"
              @click="toggle">{{ titleText }}</button>
      <button type="button" class="month-nav-btn is-prev" :aria-label="prevLabel" v-tooltip="prevLabel" @click="page(-1)">
        <Icon name="chevronLeft" :size="12" />
      </button>
      <button v-if="isDay(props.today)" type="button" class="month-nav-btn month-nav-today" aria-label="回到今天" v-tooltip="'回到今天'" @click="goToday">
        <span class="month-dot"></span>
      </button>
      <button type="button" class="month-nav-btn is-next" :aria-label="nextLabel" v-tooltip="nextLabel" @click="page(1)">
        <Icon name="chevronRight" :size="12" />
      </button>
    </div>
    <div class="month-nav-body">
      <div class="month-nav-slot">
        <div class="month-nav-grid" :class="{ 'is-hidden': open }" :aria-hidden="open ? 'true' : undefined">
          <slot :month="current" :panel="open"></slot>
        </div>
        <div :id="panelId" ref="panelEl" class="month-nav-panel" role="group" :aria-label="`${year}年`"
             :hidden="!open" @keydown="panelKey">
          <button v-for="(label, position) in labels" :key="label" type="button" class="month-nav-month"
                  :class="{ 'is-current': position === currentMonth, 'is-today': position === todayIndex }"
                  :data-month="`${year}-${pad(position + 1)}`" :aria-pressed="position === currentMonth"
                  :tabindex="cursor === position ? 0 : -1" @focusin="cursor = position" @click="pick(position)">{{ label }}</button>
        </div>
      </div>
    </div>
    <span class="month-nav-status" aria-live="polite">{{ titleText }}</span>
  </div>
</template>

<style>
/* The slot grid stays in flow and keeps the height; the month panel overlays it,
   so opening the panel never resizes a popup. Chrome 78: no gap/inset shorthand,
   and the panel's containing block (.month-nav-slot) is a grid, not a flex box. */
.month-nav { display: flex; flex-direction: column; min-width: 0; }
.month-nav.is-compact { flex: 1; min-height: 0; }

.month-nav-header { display: flex; align-items: center; flex: none; height: 34px; padding: 0 4px; }
.month-nav-title {
  flex: 1;
  min-width: 0;
  height: 28px;
  padding: 0 6px;
  border-radius: 6px;
  font-size: 14px;
  line-height: 28px;
  font-weight: 600;
  white-space: nowrap;
}
.month-nav-btn {
  display: flex;
  align-items: center;
  justify-content: center;
  flex: none;
  width: 28px;
  height: 28px;
  border-radius: 6px;
  color: var(--secondary);
}
.month-nav-btn + .month-nav-btn { margin-left: 2px; }
.month-nav-today .month-dot { display: block; width: 8px; height: 8px; border: 1px solid var(--secondary); border-radius: 50%; background: transparent; }
.month-nav-title:hover, .month-nav-btn:hover { color: var(--text); background: var(--hover); }
.month-nav-title[aria-expanded='true'] { color: var(--accent); background: var(--selected); }
.month-nav.is-compact .month-nav-header { height: 26px; padding: 0 2px; }
.month-nav.is-compact .month-nav-title { height: 24px; padding: 0 4px; font-size: 13px; line-height: 24px; }
.month-nav.is-compact .month-nav-btn { width: 24px; height: 24px; }

.month-nav-body { display: flex; flex-direction: column; flex: 1; min-height: 0; }
.month-nav-slot { position: relative; display: grid; grid-template-rows: 1fr; flex: 1; min-height: 0; }
.month-nav-grid { display: block; min-width: 0; }
.month-nav.is-compact .month-nav-grid { display: flex; flex-direction: column; min-height: 0; }
/* Descendants may opt back into visibility (task dots do), so the hidden grid hides all of them. */
.month-nav-grid.is-hidden,
.month-nav .month-nav-grid.is-hidden * { visibility: hidden; }
.month-nav-panel {
  position: absolute;
  top: 0;
  right: 0;
  bottom: 0;
  left: 0;
  display: grid;
  grid-template-columns: repeat(3, minmax(0, 1fr));
  grid-template-rows: repeat(4, 1fr);
}
.month-nav-panel[hidden] { display: none; }
.month-nav-month {
  display: flex;
  align-items: center;
  justify-content: center;
  min-width: 0;
  min-height: 0;
  margin: 2px 6px;
  border-radius: 6px;
  font-size: 13px;
  line-height: 18px;
  color: var(--text);
}
.month-nav-month:hover { background: var(--hover); }
.month-nav-month.is-current { color: var(--accent); background: var(--tint); font-weight: 600; }
.month-nav-month.is-today::after {
  content: '';
  flex: none;
  width: 4px;
  height: 4px;
  margin-left: 4px;
  border-radius: 50%;
  background: var(--secondary);
}

/* Screen-reader announcement of paging; the title itself is a button. */
.month-nav-status {
  position: absolute;
  width: 1px;
  height: 1px;
  margin: -1px;
  padding: 0;
  overflow: hidden;
  border: 0;
  clip: rect(0 0 0 0);
  white-space: nowrap;
}
</style>
