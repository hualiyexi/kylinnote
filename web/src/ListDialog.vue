<script setup lang="ts">
import { computed, nextTick, ref } from 'vue'
import { useTasks } from './tasks.ts'
import type { TaskList } from './api.ts'
import ColorField from './ColorField.vue'
import EmojiField from './EmojiField.vue'
import EmojiGlyph from './EmojiGlyph.vue'

const store = useTasks()
const dialog = ref<HTMLDialogElement>()
const field = ref<HTMLInputElement>()
const current = ref<TaskList>()
const name = ref('')
const folderId = ref('')
const icon = ref('')
const color = ref('')
// 标题栏右侧预览直接读取草稿，只随输入更新，不触发任何请求。
const previewName = computed(() => name.value.trim())

async function open(list?: TaskList) {
  if (!await store.flush()) return
  store.commandError = ''
  current.value = list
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
    : { name: value, ...appearance })
  if (saved) dialog.value?.close()
}

async function remove() {
  const list = current.value
  if (!list || !window.confirm('删除清单后，其中所有任务和笔记会移入垃圾桶，可在垃圾桶中恢复。是否继续？')) return
  if (await store.removeList(list)) dialog.value?.close()
}

defineExpose({ open })
</script>

<template>
  <dialog ref="dialog" aria-labelledby="list-title">
    <form @submit.prevent="save">
      <div class="list-dialog-head">
        <h2 id="list-title">{{ current ? '编辑清单' : '新建清单' }}</h2>
        <div v-if="current" class="list-preview" role="group" aria-label="清单预览">
          <span class="list-preview-icon"><EmojiGlyph :value="icon" :size="20" fallback="list" /></span>
          <span class="list-preview-name ellipsis" :class="{ unset: !previewName }">{{ previewName || '未命名清单' }}</span>
        </div>
      </div>
      <label>清单名称<input ref="field" v-model="name" type="text" maxlength="64" required autofocus></label>
      <label>所在文件夹
        <select v-model="folderId">
          <option value="">无文件夹</option>
          <option v-for="folder in store.data.folders" :key="folder.id" :value="folder.id">{{ folder.name }}</option>
        </select>
      </label>
      <label>清单图标</label>
      <EmojiField v-model="icon" :disabled="!!store.writing" />
      <label>清单颜色</label>
      <ColorField v-model="color" :disabled="!!store.writing" />
      <p v-if="store.commandError" class="error" role="alert">{{ store.commandError }}</p>
      <footer>
        <button v-if="current" type="button" class="plain danger-action" :disabled="!!store.writing" @click="remove">删除清单</button>
        <span class="spacer"></span>
        <button type="button" class="plain" @click="dialog?.close()">取消</button>
        <button class="primary" :disabled="!name.trim() || !!store.writing">{{ current ? '保存' : '新建' }}</button>
      </footer>
    </form>
  </dialog>
</template>

<style scoped>
.list-dialog-head { display: flex; align-items: center; justify-content: space-between; margin-bottom: 18px; }
.list-dialog-head h2 { flex: none; margin-bottom: 0; }
.list-preview {
  display: flex;
  align-items: center;
  flex: 0 1 auto;
  min-width: 0;
  max-width: 60%;
  height: 28px;
  margin-left: 12px;
  padding: 0 8px;
  border-radius: 7px;
  background: var(--quick);
  color: var(--text);
  font-size: 13px;
  line-height: 20px;
}
.list-preview-icon { display: flex; align-items: center; flex: none; margin-right: 6px; }
.list-preview-name { flex: 0 1 auto; min-width: 0; }
.list-preview-name.unset { color: var(--muted); }
</style>
