<script setup lang="ts">
import { nextTick, ref } from 'vue'
import { useTasks } from './tasks.ts'
import type { TaskList } from './api.ts'

const store = useTasks()
const dialog = ref<HTMLDialogElement>()
const field = ref<HTMLInputElement>()
const current = ref<TaskList>()
const name = ref('')
const kind = ref<'task' | 'note'>('task')

async function open(list?: TaskList) {
  if (!await store.flush()) return
  store.commandError = ''
  current.value = list
  kind.value = list?.kind || 'task'
  name.value = list?.name || ''
  dialog.value?.showModal()
  await nextTick()
  field.value?.select()
}

async function save() {
  const value = name.value.trim()
  if (!value) return
  const saved = await store.saveList(current.value
    ? { list: current.value, changes: { name: value } }
    : { name: value, kind: kind.value })
  if (saved) dialog.value?.close()
}

defineExpose({ open })
</script>

<template>
  <dialog ref="dialog" aria-labelledby="list-title">
    <form @submit.prevent="save">
      <h2 id="list-title">{{ current ? '重命名清单' : '新建清单' }}</h2>
      <label>清单名称<input ref="field" v-model="name" type="text" maxlength="64" required autofocus></label>
      <label v-if="!current">清单类型
        <select v-model="kind"><option value="task">任务</option><option value="note">笔记</option></select>
      </label>
      <p v-if="store.commandError" class="error" role="alert">{{ store.commandError }}</p>
      <footer>
        <button type="button" class="plain" @click="dialog?.close()">取消</button>
        <button class="primary" :disabled="!name.trim() || !!store.writing">{{ current ? '保存' : '新建' }}</button>
      </footer>
    </form>
  </dialog>
</template>
