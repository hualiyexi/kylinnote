<script setup lang="ts">
import { nextTick, onMounted, onUnmounted, ref } from 'vue'
import Icon, { type IconName } from './Icon.vue'

defineProps<{ label: string; icon: IconName; size?: number; priority?: number; text?: string }>()
const emit = defineEmits<{ toggle: [open: boolean] }>()
const menu = ref<HTMLDetailsElement>()

function focusTrigger() {
  menu.value?.querySelector('summary')?.focus()
}

function close(event?: FocusEvent) {
  if (!menu.value || (event?.relatedTarget instanceof Node && menu.value.contains(event.relatedTarget))) return
  // Action-free information popups stay open for text selection; outside/Escape still close them.
  if (event && !menu.value.querySelector('button')) return
  menu.value.open = false
}

function escape() {
  close()
  focusTrigger()
}

function items() {
  return Array.from(menu.value?.querySelectorAll<HTMLButtonElement>('button:not(:disabled)') || [])
    .filter(button => button.getClientRects().length)
}

async function opened() {
  const open = !!menu.value?.open
  emit('toggle', open)
  if (!open) return
  await nextTick()
  const active = document.activeElement
  if (menu.value?.open && (active === menu.value.querySelector('summary') || !menu.value.contains(active))) {
    const input = menu.value.querySelector<HTMLInputElement>('.popup input')
    if (input) input.focus()
    else items()[0]?.focus()
  }
}

function keydown(event: KeyboardEvent) {
  if (event.key === 'Escape') {
    event.preventDefault()
    event.stopPropagation()
    escape()
    return
  }
  if (!menu.value?.open || !['ArrowDown', 'ArrowUp', 'Home', 'End'].includes(event.key)) return
  const buttons = items()
  if (!buttons.length) return
  event.preventDefault()
  const current = buttons.indexOf(document.activeElement as HTMLButtonElement)
  const next = event.key === 'Home' ? 0 : event.key === 'End' ? buttons.length - 1 :
    event.key === 'ArrowUp' ? (current <= 0 ? buttons.length - 1 : current - 1) : (current + 1) % buttons.length
  buttons[next].focus()
}

function activate(event: MouseEvent) {
  if (!(event.target instanceof Element)) return
  const button = event.target.closest('button')
  if (!button) return
  close()
  window.setTimeout(() => {
    if (document.querySelector('dialog[open]')) return
    const active = document.activeElement
    focusTrigger()
    if (active instanceof HTMLInputElement || active instanceof HTMLTextAreaElement || active instanceof HTMLSelectElement)
      active.focus()
  }, 0)
}

function outside(event: MouseEvent) {
  if (menu.value?.open && event.target instanceof Node && !menu.value.contains(event.target)) close()
}

onMounted(() => document.addEventListener('mousedown', outside))
onUnmounted(() => document.removeEventListener('mousedown', outside))
</script>

<template>
  <details ref="menu" class="menu" @focusout="close" @keydown="keydown" @toggle="opened">
    <summary class="icon-button" :aria-label="label" v-tooltip="label" tabindex="0"><Icon :name="icon" :size="size" :priority="priority" /><span v-if="text" class="popup-trigger-text ellipsis">{{ text }}</span></summary>
    <div class="popup" @click="activate"><slot /></div>
  </details>
</template>
