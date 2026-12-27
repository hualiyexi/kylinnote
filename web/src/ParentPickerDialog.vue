<script setup lang="ts">
import { computed, nextTick, ref } from 'vue'
import { useTasks } from './tasks.ts'
import type { Task } from './api.ts'

const store = useTasks()
const dialog = ref<HTMLDialogElement>()
const search = ref<HTMLInputElement>()
const current = ref<Task>()
const query = ref('')

function isDescendant(task: Task, root: Task) {
  const visited = new Set<string>()
  let parentId = task.parentId
  while (parentId && !visited.has(parentId)) {
    if (parentId === root.id) return true
    visited.add(parentId)
    parentId = store.tasks.get(parentId)?.parentId
  }
  return false
}

const candidates = computed(() => {
  const root = current.value
  if (!root) return []
  const needle = query.value.trim().toLowerCase()
  return store.data.tasks.filter(task => task.id !== root.id && task.id !== root.parentId &&
    task.kind !== 'note' && task.listId === root.listId && store.isActive(task) &&
    !isDescendant(task, root) && task.title.toLowerCase().includes(needle))
    .sort((a, b) => a.title.localeCompare(b.title, 'zh-CN'))
})

async function open(task: Task) {
  if (!await store.flush()) return false
  const latest = store.tasks.get(task.id)
  if (!latest || latest.kind === 'note' || latest.deleted || store.lists.get(latest.listId)?.archived) return false
  current.value = latest
  query.value = ''
  store.commandError = ''
  await nextTick()
  dialog.value?.showModal()
  search.value?.focus()
  return true
}

async function choose(task: Task) {
  if (!current.value || !!store.writing || store.expired) return
  if (await store.setParent(current.value, task.id)) dialog.value?.close()
}

function chooseFirst() {
  const target = candidates.value[0]
  if (target) void choose(target)
}

function step(event: KeyboardEvent) {
  if (!['ArrowDown', 'ArrowUp', 'Home', 'End'].includes(event.key)) return
  const buttons = Array.from(dialog.value?.querySelectorAll<HTMLButtonElement>('.parent-candidate:not(:disabled)') || [])
  if (!buttons.length) return
  event.preventDefault()
  const currentIndex = buttons.indexOf(document.activeElement as HTMLButtonElement)
  const next = event.key === 'Home' ? 0 : event.key === 'End' ? buttons.length - 1 :
    event.key === 'ArrowUp' ? Math.max(0, currentIndex - 1) : Math.min(buttons.length - 1, currentIndex + 1)
  buttons[next].focus()
}

defineExpose({ open })
</script>

<template>
  <dialog ref="dialog" aria-labelledby="parent-picker-title" @close="current = undefined" @keydown="step">
    <h2 id="parent-picker-title">关联主任务</h2>
    <label>搜索主任务<input ref="search" v-model="query" type="search" aria-label="搜索主任务" autocomplete="off"
                              @keydown.enter.prevent="chooseFirst"></label>
    <div class="parent-candidates" role="listbox" aria-label="可选主任务">
      <button v-for="task in candidates" :key="task.id" class="parent-candidate" role="option"
              :disabled="!!store.writing || store.expired" @click="choose(task)">{{ task.title }}</button>
      <p v-if="!candidates.length">没有可关联的任务</p>
    </div>
    <p v-if="store.commandError" class="error" role="alert">{{ store.commandError }}</p>
    <footer><button class="plain" @click="dialog?.close()">取消</button></footer>
  </dialog>
</template>

<style scoped>
.parent-candidates { max-height: 320px; margin-top: 12px; overflow-y: auto; }
.parent-candidate { display: block; width: 100%; padding: 8px; border-radius: 6px; text-align: left; }
.parent-candidate:hover { background: var(--hover); }
</style>
