<script setup lang="ts">
import { computed, nextTick, ref } from 'vue'
import { useTasks } from './tasks.ts'
import type { Task } from './api.ts'

const store = useTasks()
const dialog = ref<HTMLDialogElement>()
const current = ref<Task>()
const version = ref('')

const latestRevision = computed(() => current.value ? store.tasks.get(current.value.id)?.revision : '')
const disabled = computed(() => !!store.writing || store.conflict || store.expired || !!current.value?.deleted ||
  !!store.lists.get(current.value?.listId || '')?.archived)

async function open(task: Task, restore = false) {
  if (!await store.flush()) return false
  const latest = store.tasks.get(task.id)
  if (!latest) return false
  current.value = latest
  version.value = latest.revision
  const pending = store.detailInputs.tag
  store.detailInputs.tag = restore && pending !== null ? pending : latest.tags?.join(', ') || ''
  await nextTick()
  if (!dialog.value?.open) dialog.value?.showModal()
  return true
}

async function save() {
  const task = current.value
  if (!task || latestRevision.value !== version.value || disabled.value) return
  const tags = Array.from(new Set((store.detailInputs.tag || '').split(/[,，;；]/).map(tag => tag.trim()).filter(Boolean)))
  if (await store.change(task, { tags })) dialog.value?.close()
}

function closed() {
  store.detailInputs.tag = null
  version.value = ''
  current.value = undefined
}

defineExpose({ open })
</script>

<template>
  <dialog ref="dialog" aria-labelledby="tags-title" @close="closed">
    <form v-if="current" @submit.prevent="save">
      <h2 id="tags-title">编辑标签</h2>
      <label>标签，用逗号分隔<input v-model="store.detailInputs.tag" type="text" placeholder="工作，本周" autofocus></label>
      <p v-if="latestRevision !== version" role="alert" class="error">任务已在别处更改，请重新打开标签编辑器。</p>
      <p v-else-if="store.commandError" role="alert" class="error">{{ store.commandError }}</p>
      <footer>
        <button class="plain" type="button" @click="dialog?.close()">取消</button>
        <button class="primary" :disabled="disabled || latestRevision !== version">保存</button>
      </footer>
    </form>
  </dialog>
</template>
