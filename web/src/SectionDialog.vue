<script setup lang="ts">
import { nextTick, ref } from 'vue'
import { useTasks } from './tasks.ts'
import type { Section } from './api.ts'

const store = useTasks()
const dialog = ref<HTMLDialogElement>()
const field = ref<HTMLInputElement>()
const current = ref<Section>()
const listId = ref('')
const name = ref('')

async function open(list: string, section?: Section) {
  if (!await store.flush()) return
  store.commandError = ''
  listId.value = list
  current.value = section
  name.value = section?.name || ''
  dialog.value?.showModal()
  await nextTick()
  field.value?.select()
}

async function save() {
  if (!name.value.trim()) return
  if (await store.saveSection(listId.value, name.value.trim(), current.value)) dialog.value?.close()
}

async function remove() {
  if (!current.value || !window.confirm('删除此分区？分区内的任务和笔记会保留并移到未分区。')) return
  if (await store.removeSection(current.value)) dialog.value?.close()
}

defineExpose({ open })
</script>

<template>
  <dialog ref="dialog" aria-labelledby="section-title">
    <form @submit.prevent="save">
      <h2 id="section-title">{{ current ? '编辑分区' : '新建分区' }}</h2>
      <label>分区名称<input ref="field" v-model="name" type="text" maxlength="64" required autofocus></label>
      <p v-if="store.commandError" class="error" role="alert">{{ store.commandError }}</p>
      <footer>
        <button v-if="current" type="button" class="text-action danger-action" :disabled="!!store.writing" @click="remove">删除分区</button>
        <span class="spacer"></span>
        <button type="button" class="plain" @click="dialog?.close()">取消</button>
        <button class="primary" :disabled="!name.trim() || !!store.writing">保存</button>
      </footer>
    </form>
  </dialog>
</template>
