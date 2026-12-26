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
const folderId = ref('')
const icon = ref('')
const color = ref('')
const colors = ['#EC6666', '#F2B04B', '#FFD966', '#DDE358', '#5DD1A8', '#4AA6EF', '#CF66F7', '#ED70A5']

async function open(list?: TaskList) {
  if (!await store.flush()) return
  store.commandError = ''
  current.value = list
  kind.value = list?.kind || 'task'
  name.value = list?.name || ''
  folderId.value = list?.folderId || ''
  icon.value = list?.icon || ''
  color.value = list?.color || ''
  dialog.value?.showModal()
  await nextTick()
  field.value?.select()
}

async function save() {
  const value = name.value.trim()
  if (!value) return
  const appearance = { folderId: folderId.value, icon: icon.value.trim(), color: color.value }
  const saved = await store.saveList(current.value
    ? { list: current.value, changes: { name: value, ...appearance } }
    : { name: value, kind: kind.value, ...appearance })
  if (saved) dialog.value?.close()
}

defineExpose({ open })
</script>

<template>
  <dialog ref="dialog" aria-labelledby="list-title">
    <form @submit.prevent="save">
      <h2 id="list-title">{{ current ? '编辑清单' : '新建清单' }}</h2>
      <label>清单名称<input ref="field" v-model="name" type="text" maxlength="64" required autofocus></label>
      <label v-if="!current">清单类型
        <select v-model="kind"><option value="task">任务</option><option value="note">笔记</option></select>
      </label>
      <label>所在文件夹
        <select v-model="folderId">
          <option value="">无文件夹</option>
          <option v-for="folder in store.data.folders" :key="folder.id" :value="folder.id">{{ folder.name }}</option>
        </select>
      </label>
      <label>自定义 emoji（留空使用默认图标）<input v-model="icon" type="text" maxlength="16" placeholder="例如 📁"></label>
      <label>清单颜色
        <select v-model="color">
          <option value="">默认颜色</option>
          <option v-for="hex in colors" :key="hex" :value="hex">{{ hex }}</option>
        </select>
      </label>
      <p v-if="store.commandError" class="error" role="alert">{{ store.commandError }}</p>
      <footer>
        <button type="button" class="plain" @click="dialog?.close()">取消</button>
        <button class="primary" :disabled="!name.trim() || !!store.writing">{{ current ? '保存' : '新建' }}</button>
      </footer>
    </form>
  </dialog>
</template>
