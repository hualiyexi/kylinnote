<script setup lang="ts">
import { onUnmounted, watch } from 'vue'
import { useTasks } from './tasks.ts'
import Icon from './Icon.vue'

const store = useTasks()
const duration = 6000
let remaining = duration
let started = 0
let timer = 0

function clear() {
  window.clearTimeout(timer)
  timer = 0
}

function expire() {
  clear()
  store.undo = null
}

function arm() {
  clear()
  if (!store.undo || remaining <= 0) return expire()
  started = Date.now()
  timer = window.setTimeout(expire, remaining)
}

function pause() {
  if (!timer) return
  clear()
  remaining = Math.max(0, remaining - (Date.now() - started))
}

watch(() => store.undo, current => {
  clear()
  remaining = duration
  if (current) arm()
})

onUnmounted(clear)
</script>

<template>
  <div v-if="store.undo" class="undo-toast" role="status" @mouseenter="pause" @mouseleave="arm">
    <span>{{ store.undo.message }}</span>
    <button class="undo-action" :disabled="!!store.writing || store.expired" @click="store.undoLast()">
      <Icon name="undo" :size="18" />撤销
    </button>
    <button class="undo-dismiss" aria-label="关闭撤销提示" title="关闭" @click="store.undo = null"><Icon name="close" :size="16" /></button>
  </div>
</template>
