<script setup lang="ts">
import { nextTick, ref } from 'vue'
import { useTasks } from './tasks.ts'
import type { Folder } from './api.ts'
import EmojiField from './EmojiField.vue'

const store = useTasks()
const dialog = ref<HTMLDialogElement>()
const field = ref<HTMLInputElement>()
const current = ref<Folder>()
const name = ref('')
const icon = ref('')

async function open(folder?: Folder) {
  if (!await store.flush()) return
  store.commandError = ''
  current.value = folder
  name.value = folder?.name || ''
  icon.value = folder?.icon || ''
  dialog.value?.showModal()
  await nextTick()
  field.value?.select()
}

async function save() {
  if (!name.value.trim()) return
  const saved = await store.saveFolder(current.value
    ? { folder: current.value, changes: { name: name.value.trim(), icon: icon.value.trim() } }
    : { name: name.value.trim(), icon: icon.value.trim() })
  if (saved) dialog.value?.close()
}

async function remove() {
  if (!current.value || !window.confirm('删除此文件夹？其中的清单会移到顶层，任务和笔记不会删除。')) return
  if (await store.removeFolder(current.value)) dialog.value?.close()
}

defineExpose({ open })
</script>

<template>
  <dialog ref="dialog" aria-labelledby="folder-title">
    <form @submit.prevent="save">
      <h2 id="folder-title">{{ current ? '编辑文件夹' : '新建文件夹' }}</h2>
      <label>文件夹名称<input ref="field" v-model="name" type="text" maxlength="64" required autofocus></label>
      <label>文件夹图标</label>
      <EmojiField v-model="icon" label="文件夹图标" fallback="folder" :disabled="!!store.writing" />
      <p v-if="store.commandError" class="error" role="alert">{{ store.commandError }}</p>
      <footer>
        <button v-if="current" type="button" class="text-action danger-action" :disabled="!!store.writing" @click="remove">删除文件夹</button>
        <span class="spacer"></span>
        <button type="button" class="plain" @click="dialog?.close()">取消</button>
        <button class="primary" :disabled="!name.trim() || !!store.writing">保存</button>
      </footer>
    </form>
  </dialog>
</template>
