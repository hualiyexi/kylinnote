<script setup lang="ts">
import { nextTick, ref } from 'vue'
import { useTasks } from './tasks.ts'
import type { TaskList } from './api.ts'

const store = useTasks()
const dialog = ref<HTMLDialogElement>()
const source = ref<TaskList>()
const mode = ref<'active' | 'all-preserve' | 'all-reset'>('active')
const options: { id: typeof mode.value; label: string; description: string }[] = [
  { id: 'active', label: '只复制未完成任务', description: '保留所有笔记，跳过已完成任务及其子任务。' },
  { id: 'all-preserve', label: '复制全部任务，保留已完成状态', description: '任务和笔记全部复制，完成状态保持不变。' },
  { id: 'all-reset', label: '复制全部任务，不保留已完成状态', description: '任务和笔记全部复制，已完成任务恢复为未完成。' },
]

async function open(list: TaskList) {
  source.value = list
  mode.value = 'active'
  store.commandError = ''
  await nextTick()
  dialog.value?.showModal()
}

async function duplicate() {
  if (!source.value) return
  if (await store.duplicateList(source.value, mode.value)) dialog.value?.close()
}

defineExpose({ open })
</script>

<template>
  <dialog ref="dialog" class="list-duplicate-dialog" aria-labelledby="duplicate-list-title" @close="source = undefined">
    <template v-if="source">
      <h2 id="duplicate-list-title">复制清单</h2>
      <p>复制「{{ source.name }}」的外观、分区和内容。</p>
      <label v-for="option in options" :key="option.id" class="duplicate-option" :class="{ selected: mode === option.id }">
        <input v-model="mode" type="radio" name="duplicate-list-mode" :value="option.id">
        <span>{{ option.label }}<small>{{ option.description }}</small></span>
      </label>
      <p v-if="store.commandError" class="error" role="alert">{{ store.commandError }}</p>
      <footer><button class="plain" :disabled="!!store.writing" @click="dialog?.close()">取消</button>
        <button class="primary" :disabled="!!store.writing || store.expired" @click="duplicate">复制清单</button></footer>
    </template>
  </dialog>
</template>

<style scoped>
.list-duplicate-dialog { width: 440px; }
.list-duplicate-dialog > p { color: var(--muted); }
.duplicate-option { display: flex; align-items: flex-start; padding: 10px; border: 1px solid var(--line); border-radius: 8px; color: var(--text); cursor: pointer; }
.duplicate-option + .duplicate-option { margin-top: 8px; }
.duplicate-option.selected { border-color: var(--accent); background: var(--tint); }
.duplicate-option input { flex: none; margin: 3px 10px 0 0; }
.duplicate-option span { flex: 1; }
.duplicate-option small { display: block; margin-top: 3px; }
</style>
