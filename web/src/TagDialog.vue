<script setup lang="ts">
import { computed, nextTick, ref } from 'vue'
import { useTasks } from './tasks.ts'
import type { Task } from './api.ts'
import TagEditor from './TagEditor.vue'
import { formatTags, normalizeTags, parseTags, splitTags } from './tags.ts'

const store = useTasks()
const dialog = ref<HTMLDialogElement>()
const tagEditor = ref<InstanceType<typeof TagEditor>>()
const current = ref<Task>()
const version = ref('')
const draftTags = ref<string[]>([])
const pendingQuery = ref('')

const latestRevision = computed(() => current.value ? store.tasks.get(current.value.id)?.revision : '')
const disabled = computed(() => !!store.writing || store.conflict || store.expired || !!current.value?.deleted ||
  !!store.lists.get(current.value?.listId || '')?.archived)
const tagSuggestions = computed(() => {
  const found: string[] = []
  for (const task of store.data.tasks) {
    if (task.deleted || store.lists.get(task.listId)?.archived) continue
    for (const tag of task.tags || []) found.push(tag)
  }
  return normalizeTags(found).sort((a, b) => a.localeCompare(b, 'zh-CN'))
})

function syncDraft() {
  store.detailInputs.tag = formatTags([...draftTags.value, ...splitTags(pendingQuery.value)])
}

async function open(task: Task, restore = false) {
  if (!await store.flush()) return false
  const latest = store.tasks.get(task.id)
  if (!latest) return false
  current.value = latest
  version.value = latest.revision
  const pending = store.detailInputs.tag
  draftTags.value = restore && pending !== null ? parseTags(pending) : normalizeTags(latest.tags || [])
  pendingQuery.value = ''
  store.detailInputs.tag = formatTags(draftTags.value)
  await nextTick()
  if (!dialog.value?.open) dialog.value?.showModal()
  await nextTick()
  tagEditor.value?.focus()
  return true
}

function changeTags(tags: string[]) {
  draftTags.value = normalizeTags(tags)
  syncDraft()
}

function changeQuery(value: string) {
  pendingQuery.value = value
  syncDraft()
}

async function save() {
  const task = current.value
  if (!task || latestRevision.value !== version.value || disabled.value) return
  const tags = normalizeTags(tagEditor.value ? tagEditor.value.commit() : draftTags.value)
  draftTags.value = tags
  pendingQuery.value = ''
  store.detailInputs.tag = formatTags(tags)
  if (await store.change(task, { tags: tags.slice() })) dialog.value?.close()
}

function closed() {
  store.detailInputs.tag = null
  draftTags.value = []
  pendingQuery.value = ''
  version.value = ''
  current.value = undefined
}

defineExpose({ open })
</script>

<template>
  <dialog ref="dialog" aria-labelledby="tags-title" @close="closed">
    <form v-if="current" @submit.prevent="save">
      <h2 id="tags-title">编辑标签</h2>
      <label for="tag-editor-input">标签</label>
      <TagEditor ref="tagEditor" input-id="tag-editor-input" :tags="draftTags" :suggestions="tagSuggestions"
                 :disabled="disabled" placeholder="输入标签，回车或逗号确认"
                 @change="changeTags" @input="changeQuery" />
      <p v-if="latestRevision !== version" role="alert" class="error">任务已在别处更改，请重新打开标签编辑器。</p>
      <p v-else-if="store.commandError" role="alert" class="error">{{ store.commandError }}</p>
      <footer>
        <button class="plain" type="button" @click="dialog?.close()">取消</button>
        <button class="primary" :disabled="disabled || latestRevision !== version">保存</button>
      </footer>
    </form>
  </dialog>
</template>
