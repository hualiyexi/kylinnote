<script setup lang="ts">
import { ref } from 'vue'
import Icon, { type IconName } from './Icon.vue'

defineProps<{ label: string; icon: IconName; size?: number }>()
const menu = ref<HTMLDetailsElement>()
const trigger = ref<HTMLElement>()

function close(event?: FocusEvent) {
  if (!menu.value || (event?.relatedTarget instanceof Node && menu.value.contains(event.relatedTarget))) return
  menu.value.open = false
}

function escape() {
  close()
  trigger.value?.focus()
}
</script>

<template>
  <details ref="menu" class="menu" @focusout="close" @keydown.esc.stop="escape">
    <summary ref="trigger" class="icon-button" :aria-label="label" :title="label"><Icon :name="icon" :size="size" /></summary>
    <div class="popup" @click="close()"><slot /></div>
  </details>
</template>
