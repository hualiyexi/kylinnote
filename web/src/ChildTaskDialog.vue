<script setup lang="ts">
import { nextTick, ref } from 'vue'
import { useTasks } from './tasks.ts'
import type { Task } from './api.ts'

const store = useTasks()
const dialog = ref<HTMLDialogElement>()
const field = ref<HTMLInputElement>()
const parent = ref<Task>()
const title = ref('')

async function open(task: Task) {
  if (!await store.flush()) return false
  const latest = store.tasks.get(task.id)
  if (!latest || !store.isActive(latest)) return false
  parent.value = latest
  title.value = ''
  store.commandError = ''
  await nextTick()
  dialog.value?.showModal()
  field.value?.focus()
  return true
}

async function submit() {
  const task = parent.value
  const value = title.value.trim()
  if (!task || !value || !!store.writing || store.expired) return
  if (await store.add(value, undefined, task.id)) dialog.value?.close()
}

defineExpose({ open })
</script>

<template>
  <dialog ref="dialog" aria-labelledby="child-dialog-title" @close="parent = undefined">
    <form @submit.prevent="submit">
      <h2 id="child-dialog-title">添加子任务</h2>
      <p v-if="parent" class="parent-title">所属任务：{{ parent.title }}</p>
      <label>子任务标题<input ref="field" v-model="title" aria-label="子任务标题" maxlength="500" required autocomplete="off"
                               :readonly="!!store.writing"></label>
      <p v-if="store.commandError" class="error" role="alert">{{ store.commandError }}</p>
      <footer>
        <button class="plain" type="button" @click="dialog?.close()">取消</button>
        <button class="primary" :disabled="!title.trim() || !!store.writing || store.expired">添加</button>
      </footer>
    </form>
  </dialog>
</template>

<style scoped>
.parent-title { color: var(--muted); font-size: 13px; word-break: break-word; }
</style>
