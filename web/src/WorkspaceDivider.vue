<script setup lang="ts">
import { ref, onBeforeUnmount } from 'vue'

const props = defineProps<{ label: string; controls: string; value: number; min: number; max: number; reverse?: boolean }>()
const emit = defineEmits<{ preview: [width: number | null]; commit: [width: number] }>()
const active = ref(false)
let pointerId: number | null = null
let startX = 0
let startWidth = 0

function clamp(width: number) {
  return Math.min(props.max, Math.max(props.min, Math.round(width)))
}

function widthAt(event: PointerEvent) {
  return clamp(startWidth + (event.clientX - startX) * (props.reverse ? -1 : 1))
}

function start(event: PointerEvent) {
  if (pointerId !== null || !event.isPrimary || event.button !== 0) return
  const handle = event.currentTarget as HTMLElement
  event.preventDefault()
  handle.focus()
  handle.setPointerCapture(event.pointerId)
  pointerId = event.pointerId
  startX = event.clientX
  startWidth = props.value
  active.value = true
}

function move(event: PointerEvent) {
  if (event.pointerId === pointerId) emit('preview', widthAt(event))
}

function cancel() {
  if (pointerId === null) return
  pointerId = null
  active.value = false
  emit('preview', null)
}

function finish(event: PointerEvent) {
  if (event.pointerId !== pointerId) return
  const width = widthAt(event)
  if (width !== startWidth) emit('commit', width)
  cancel()
}

function keydown(event: KeyboardEvent) {
  if (pointerId !== null) {
    if (event.key === 'Escape') {
      event.preventDefault()
      event.stopPropagation()
      const handle = event.currentTarget as HTMLElement
      handle.releasePointerCapture(pointerId)
      cancel()
    }
    return
  }
  const step = (event.shiftKey ? 32 : 8) * (props.reverse ? -1 : 1)
  const width = event.key === 'ArrowLeft' ? props.value - step : event.key === 'ArrowRight' ? props.value + step :
    event.key === 'Home' ? props.min : event.key === 'End' ? props.max : null
  if (width === null) return
  event.preventDefault()
  event.stopPropagation()
  const next = clamp(width)
  if (next !== props.value) emit('commit', next)
}

onBeforeUnmount(cancel)
</script>

<template>
  <div class="workspace-divider" :class="{ resizing: active }" role="separator" aria-orientation="vertical"
       :aria-label="label" :aria-controls="controls" :aria-valuemin="min" :aria-valuemax="max" :aria-valuenow="value"
       tabindex="0" @pointerdown.stop="start" @pointermove="move" @pointerup="finish" @pointercancel="cancel"
       @lostpointercapture="cancel" @keydown="keydown" @dragstart.prevent.stop></div>
</template>
