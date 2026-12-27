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
  store.notice = ''
}

function arm() {
  clear()
  if ((!store.undo && !store.notice) || remaining <= 0) return expire()
  started = Date.now()
  timer = window.setTimeout(expire, remaining)
}

function pause() {
  if (!timer) return
  clear()
  remaining = Math.max(0, remaining - (Date.now() - started))
}

watch(() => [store.undo, store.notice], () => {
  clear()
  remaining = duration
  if (store.undo || store.notice) arm()
})

onUnmounted(clear)
</script>

<template>
  <div v-if="store.undo || store.notice" class="undo-toast" role="status" @mouseenter="pause" @mouseleave="arm">
    <span>{{ store.undo?.message || store.notice }}</span>
    <button v-if="store.undo" class="undo-action" :disabled="!!store.writing || store.expired" @click="store.undoLast()">
      <Icon name="undo" :size="18" />撤销
    </button>
    <button class="undo-dismiss" aria-label="关闭提示" v-tooltip="'关闭'" @click="expire"><Icon name="close" :size="16" /></button>
  </div>
</template>
