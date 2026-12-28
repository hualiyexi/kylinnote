<script setup lang="ts">
import { nextTick, onBeforeUnmount, ref, watch } from 'vue'
import type { Task } from './api.ts'
import { useTasks } from './tasks.ts'
import DetailPane from './DetailPane.vue'

const emit = defineEmits<{ editTags: [task: Task]; closed: [] }>()
const store = useTasks()
const dialog = ref<HTMLDialogElement>()
const stack = ref<string[]>([])
const returnTaskId = ref('')
let opening = false
let pressedOutside = false

async function open(id: string) {
  if (opening || stack.value.length || !dialog.value || !store.tasks.has(id)) return false
  opening = true
  try {
    if (!await store.flush()) return false
    returnTaskId.value = store.draft?.base.id || ''
    if (!await store.select(id)) {
      returnTaskId.value = ''
      return false
    }
    stack.value = [id]
    await nextTick()
    dialog.value?.showModal()
    return true
  } finally {
    opening = false
  }
}

async function navigate(id: string) {
  if (!store.tasks.has(id) || stack.value[stack.value.length - 1] === id) return
  if (await store.select(id)) stack.value.push(id)
}

async function back() {
  if (stack.value.length <= 1) return
  const previous = stack.value[stack.value.length - 2]
  if (!await store.select(previous)) return
  stack.value.pop()
}

async function requestClose() {
  // A conflict or invalid draft must stay visible instead of silently losing
  // the child editor and restoring the parent.
  if (!await store.flush()) return
  dialog.value?.close()
}

function outside(event: MouseEvent) {
  const box = dialog.value?.getBoundingClientRect()
  return !!box && (event.clientX < box.left || event.clientX > box.right || event.clientY < box.top || event.clientY > box.bottom)
}

function backdropClick(event: MouseEvent) {
  const pressed = pressedOutside
  pressedOutside = false
  if (pressed && outside(event)) void requestClose()
}

async function closed() {
  const restore = returnTaskId.value
  await store.select(restore && store.tasks.has(restore) ? restore : undefined)
  stack.value = []
  returnTaskId.value = ''
  emit('closed')
}

watch(() => {
  const id = stack.value[stack.value.length - 1]
  return id ? store.tasks.has(id) : true
}, exists => {
  // Permanent deletion removes the entity from the snapshot. Do not leave a
  // stale child editor on screen; the normal close path restores its parent.
  if (!exists && dialog.value?.open) dialog.value.close()
})

onBeforeUnmount(() => {
  if (dialog.value?.open) dialog.value.close()
})

defineExpose({ open, returnTaskId })
</script>

<template>
  <Teleport to="body">
    <dialog ref="dialog" class="subtask-detail-dialog detail-host" aria-label="子任务详情"
            @cancel.prevent="requestClose" @close="closed" @mousedown.self="pressedOutside = outside($event)" @click.self="backdropClick">
      <DetailPane v-if="stack.length" :key="store.draft?.base.id" embedded modal :can-go-back="stack.length > 1"
                  @back="back" @close="requestClose" @navigate="navigate" @open-subtask="navigate" @edit-tags="task => emit('editTags', task)" />
    </dialog>
  </Teleport>
</template>

<style>
.subtask-detail-dialog {
  position: fixed;
  top: 10vh;
  right: auto;
  bottom: auto;
  left: 50%;
  width: 610px;
  max-width: calc(100vw - 24px);
  height: 500px;
  max-height: calc(90vh - 12px);
  margin: 0;
  padding: 0;
  overflow: hidden;
  border-radius: var(--radius);
  transform: translateX(-50%);
}
</style>
