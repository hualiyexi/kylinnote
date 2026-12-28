<script setup lang="ts">
import { nextTick, onMounted, onUnmounted, ref, watch } from 'vue'
import Icon, { type IconName } from './Icon.vue'

// `viewport` opts a menu into the anchored lift: while open, the panel is portaled to <body> and placed as a
// position: fixed element from the trigger's rect (right-aligned like the in-place `right: 0`, 8px viewport
// clamp, max-height + scroll, flips above when that side has more room). Physical Chromium 78 positioning:
// no Popover API, no CSS anchor positioning. Menus without `viewport` are unchanged, including `anchorAbove`.
const props = defineProps<{
  label: string; icon: IconName; size?: number; priority?: number; text?: string; anchorAbove?: boolean
  viewport?: boolean
  /** Extra panel class. Ancestor selectors such as `.board-column-more .popup` cannot reach a portaled panel. */
  panelClass?: string
}>()
const emit = defineEmits<{ toggle: [open: boolean] }>()
const menu = ref<HTMLDetailsElement>()
const trigger = ref<HTMLElement>()
const panel = ref<HTMLElement>()
/** Mirrors details.open for a portaled panel, which <details> no longer hides while closed. */
const lifted = ref(false)

const EDGE = 8 // viewport clamp margin
const GAP = 4 // trigger-to-panel gap, as the in-place `top: 36px` under a 32px trigger

function placeAboveTrigger() {
  // In viewport mode the lift owns placement; a leftover `bottom` would stretch a fixed panel.
  if (props.viewport || !props.anchorAbove || !menu.value?.open || !trigger.value || !panel.value) return
  const { left, top } = trigger.value.getBoundingClientRect()
  const width = panel.value.offsetWidth
  const edge = 8
  panel.value.style.left = `${Math.max(edge, Math.min(left, window.innerWidth - edge - width))}px`
  panel.value.style.bottom = `${window.innerHeight - top + 4}px`
  panel.value.style.maxHeight = `${Math.max(0, top - edge - 4)}px`
}

/** Nodes inside the <details> or inside the panel, which lives under <body> while portaled. */
function owns(node: Node | null | undefined) {
  return !!node && (menu.value?.contains(node) === true || panel.value?.contains(node) === true)
}

function placeViewport() {
  const anchor = trigger.value?.getBoundingClientRect()
  const el = panel.value
  if (!props.viewport || !menu.value?.open || !anchor || !el) return
  const below = window.innerHeight - EDGE - anchor.bottom - GAP
  const above = anchor.top - GAP - EDGE
  // scrollHeight keeps reporting the unclamped height while max-height scrolls, so it never needs a reset.
  const natural = el.scrollHeight
  const flip = natural > below && above > below
  const height = Math.min(natural, Math.max(0, flip ? above : below))
  el.style.maxHeight = `${Math.floor(height)}px`
  const left = Math.max(EDGE, Math.min(anchor.right - el.offsetWidth, window.innerWidth - EDGE - el.offsetWidth))
  el.style.left = `${Math.round(left)}px`
  el.style.top = `${Math.round(flip ? anchor.top - GAP - height : anchor.bottom + GAP)}px`
}

/** The trigger has a box inside the viewport and inside every clipping ancestor (board scroller, column body). */
function anchorVisible() {
  const anchor = trigger.value
  if (!anchor?.isConnected) return false
  const rect = anchor.getBoundingClientRect()
  if ((!rect.width && !rect.height) || getComputedStyle(anchor).visibility === 'hidden') return false
  if (rect.bottom <= 0 || rect.top >= window.innerHeight || rect.right <= 0 || rect.left >= window.innerWidth) return false
  for (let node = anchor.parentElement; node; node = node.parentElement) {
    const style = getComputedStyle(node)
    const clipX = style.overflowX !== 'visible'
    const clipY = style.overflowY !== 'visible'
    if (!clipX && !clipY) continue
    const box = node.getBoundingClientRect()
    if ((clipX && (rect.right <= box.left || rect.left >= box.right)) || (clipY && (rect.bottom <= box.top || rect.top >= box.bottom))) return false
  }
  return true
}

function reposition() {
  if (!props.viewport || !menu.value?.open) return
  if (!anchorVisible()) { close(); return }
  placeViewport()
}

let frame = 0
function viewportChanged(event: Event) {
  if (!menu.value?.open) return
  // Scrolling the clamped panel itself does not move the trigger.
  if (event.target instanceof Node && panel.value?.contains(event.target)) return
  if (frame) return
  frame = requestAnimationFrame(() => { frame = 0; reposition() })
}

let listening = false
/** True while Teleport moves an open panel between <details> and <body>; that move fires a focusout with no relatedTarget. */
let moving = false
function syncViewportListeners(on: boolean) {
  if (on === listening) return
  listening = on
  if (on) {
    // scroll does not bubble: capture reaches the horizontal board scroller and nested column scrollers.
    window.addEventListener('scroll', viewportChanged, { capture: true, passive: true })
    window.addEventListener('resize', viewportChanged, { passive: true })
  } else {
    window.removeEventListener('scroll', viewportChanged, true)
    window.removeEventListener('resize', viewportChanged)
    if (frame) { cancelAnimationFrame(frame); frame = 0 }
    // Back under <details>: drop the fixed placement so the stylesheet positions the panel again.
    if (panel.value) { panel.value.style.left = ''; panel.value.style.top = ''; panel.value.style.maxHeight = '' }
  }
}

watch(() => props.viewport, async on => {
  const active = document.activeElement
  const focused = panel.value?.contains(active) ? active as HTMLElement : null
  const open = !!menu.value?.open
  // toggle is asynchronous: follow the native state before Teleport moves the panel under <body>.
  if (on) lifted.value = open
  moving = open
  syncViewportListeners(!!on)
  try {
    await nextTick()
    if (on) placeViewport()
    focused?.focus()
  } finally {
    moving = false
  }
})

function focusTrigger() {
  menu.value?.querySelector('summary')?.focus()
}

function close(event?: FocusEvent) {
  // A focusout caused by Teleport moving the panel is not the user leaving the menu.
  if (event && moving) return
  if (!menu.value || (event?.relatedTarget instanceof Node && owns(event.relatedTarget))) return
  // Action-free information popups stay open for text selection; outside/Escape still close them.
  if (event && !panel.value?.querySelector('button')) return
  menu.value.open = false
  // Programmatic closes drop a portaled panel in this flush instead of waiting for the toggle event.
  lifted.value = false
}

function escape() {
  close()
  focusTrigger()
}

function items() {
  return Array.from(panel.value?.querySelectorAll<HTMLButtonElement>('button:not(:disabled)') || [])
    .filter(button => button.getClientRects().length)
}

async function opened() {
  const open = !!menu.value?.open
  emit('toggle', open)
  lifted.value = open
  if (!open) return
  await nextTick()
  placeAboveTrigger()
  placeViewport()
  const active = document.activeElement
  if (menu.value?.open && (active === menu.value.querySelector('summary') || !owns(active))) {
    const input = panel.value?.querySelector<HTMLInputElement>('input')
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

// A portaled panel is outside the <details> subtree, so its keydown and focusout no longer reach the menu handlers.
function panelKeydown(event: KeyboardEvent) {
  if (!props.viewport) return
  if (event.key === 'Tab') {
    // Continue from the trigger, as without the menu, instead of from the end of <body>.
    close()
    focusTrigger()
    return
  }
  keydown(event)
}

function panelFocusout(event: FocusEvent) {
  if (props.viewport) close(event)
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

function outside(event: Event) {
  if (menu.value?.open && event.target instanceof Node && !owns(event.target)) close()
}

onMounted(() => {
  if (props.anchorAbove) {
    document.addEventListener('pointerdown', outside, true)
    window.addEventListener('resize', placeAboveTrigger)
  } else document.addEventListener('mousedown', outside)
  syncViewportListeners(!!props.viewport)
})
onUnmounted(() => {
  document.removeEventListener('mousedown', outside)
  document.removeEventListener('pointerdown', outside, true)
  window.removeEventListener('resize', placeAboveTrigger)
  syncViewportListeners(false)
})
</script>

<template>
  <details ref="menu" class="menu" @focusout="close" @keydown="keydown" @toggle="opened">
    <summary ref="trigger" class="icon-button" :aria-label="label" v-tooltip="label" tabindex="0"><Icon :name="icon" :size="size" :priority="priority" /><span v-if="text" class="popup-trigger-text ellipsis">{{ text }}</span></summary>
    <!-- Teleport is disabled unless `viewport` is set; `lifted` keeps a portaled panel out of <body> while closed. -->
    <Teleport to="body" :disabled="!props.viewport">
      <div v-if="!props.viewport || lifted" ref="panel" class="popup" :class="[panelClass, { 'popup-viewport': props.viewport }]"
           @click="activate" @keydown="panelKeydown" @focusout="panelFocusout"><slot /></div>
    </Teleport>
  </details>
</template>

<style scoped>
/* Opt-in viewport mode: the panel sits directly under <body> and script sets left/top/max-height via CSSOM
   (allowed by the strict CSP). Above board details (20/21) and app menus (40/41); a native modal <dialog>
   in the top layer still wins over any z-index. */
.popup.popup-viewport {
  position: fixed;
  top: 0;
  right: auto;
  bottom: auto;
  left: 0;
  z-index: 45;
  max-width: calc(100vw - 16px);
  overflow-y: auto;
}
</style>
