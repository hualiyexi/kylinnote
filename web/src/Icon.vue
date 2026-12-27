<script lang="ts">
export type { IconName } from './icons.ts'
</script>

<script setup lang="ts">
import { computed } from 'vue'
import { icons, weekdays, type IconName } from './icons.ts'

const props = withDefaults(defineProps<{
  name: IconName; size?: number; filled?: boolean; day?: number; weekday?: number; priority?: number
}>(), { size: 20 })
// Optical normalization: the desktop glyph nearly fills its viewBox and has
// heavier ink than its smart-list neighbours; keep the 20px layout box for
// text alignment but draw the glyph slightly smaller inside it.
const opticalScale: Partial<Record<IconName, number>> = { desktop: 0.9 }
const id = computed(() => {
  if (props.name === 'calendar' && props.day) return `today-icon-${props.day}`
  if (props.name === 'week' && props.weekday !== undefined) return `today-icon-${weekdays[props.weekday]}`
  if (props.name === 'flag' && props.priority) return `priority-${props.priority}`
  if (props.name === 'star' && props.filled) return icons.pinned
  return icons[props.name]
})
const glyphTransform = computed(() => {
  const scale = opticalScale[props.name]
  if (!scale) return undefined
  const offset = Number((props.size * (1 - scale) / 2).toFixed(3))
  return `translate(${offset} ${offset}) scale(${scale})`
})
</script>

<template>
  <svg :width="size" :height="size" class="icon" aria-hidden="true" focusable="false">
    <use :href="`#kl-${id}`" :transform="glyphTransform" />
  </svg>
</template>
