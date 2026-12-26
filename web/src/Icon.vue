<script lang="ts">
export type { IconName } from './icons.ts'
</script>

<script setup lang="ts">
import { computed } from 'vue'
import { icons, weekdays, type IconName } from './icons.ts'

const props = withDefaults(defineProps<{
  name: IconName; size?: number; filled?: boolean; day?: number; weekday?: number; priority?: number
}>(), { size: 20 })
const id = computed(() => {
  if (props.name === 'calendar' && props.day) return `today-icon-${props.day}`
  if (props.name === 'week' && props.weekday !== undefined) return `today-icon-${weekdays[props.weekday]}`
  if (props.name === 'flag' && props.priority) return `priority-${props.priority}`
  if (props.name === 'star' && props.filled) return icons.pinned
  return icons[props.name]
})
</script>

<template>
  <svg :width="size" :height="size" class="icon" aria-hidden="true" focusable="false">
    <use :href="`#kl-${id}`" />
  </svg>
</template>
