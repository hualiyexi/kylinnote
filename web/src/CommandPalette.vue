<script setup lang="ts">
import { computed, nextTick, onMounted, onUnmounted, ref } from 'vue'
import Icon, { type IconName } from './Icon.vue'

const emit = defineEmits<{ close: []; command: [id: string] }>()
const commands: { id: string; label: string; hint: string; icon: IconName }[] = [
  { id: 'new-task', label: '新建任务', hint: 'Alt+N', icon: 'plus' },
  { id: 'all', label: '打开所有任务', hint: '', icon: 'grid' },
  { id: 'today', label: '打开今天', hint: '', icon: 'calendar' },
  { id: 'calendar', label: '打开日历', hint: '', icon: 'month' },
  { id: 'settings', label: '打开设置', hint: '', icon: 'settings' },
]
const query = ref('')
const active = ref(0)
const input = ref<HTMLInputElement>()
const dialog = ref<HTMLDialogElement>()
let previous: HTMLElement | null = null
const filtered = computed(() => {
  const needle = query.value.trim().toLowerCase()
  return commands.filter(command => !needle || command.label.toLowerCase().includes(needle))
})

function close() {
  if (dialog.value?.open) dialog.value.close()
}

function choose(id: string) {
  emit('command', id)
  close()
}

function keydown(event: KeyboardEvent) {
  if (event.isComposing) return
  if (event.key === 'ArrowDown' || event.key === 'ArrowUp') {
    event.preventDefault()
    if (filtered.value.length) active.value = (active.value + (event.key === 'ArrowDown' ? 1 : -1) + filtered.value.length) % filtered.value.length
  } else if (event.key === 'Enter') {
    event.preventDefault()
    const command = filtered.value[Math.min(active.value, Math.max(0, filtered.value.length - 1))]
    if (command) choose(command.id)
  }
}

onMounted(async () => {
  previous = document.activeElement instanceof HTMLElement ? document.activeElement : null
  await nextTick()
  dialog.value?.showModal()
  input.value?.focus()
})
onUnmounted(() => {
  if (dialog.value?.open) dialog.value.close()
  void nextTick(() => previous?.isConnected && previous.focus())
})
</script>

<template>
  <Teleport to="body">
    <dialog ref="dialog" class="command-palette" aria-label="命令面板" @cancel.prevent="close" @close="emit('close')" @keydown="keydown">
      <input ref="input" v-model="query" aria-label="搜索命令" placeholder="输入命令" autocomplete="off" @input="active = 0">
      <div v-if="!filtered.length" class="command-empty" role="status">没有匹配的命令</div>
      <ul v-else aria-label="可用命令">
        <li v-for="(command, index) in filtered" :key="command.id">
          <button :class="{ active: index === active }" @mouseenter="active = index" @click="choose(command.id)">
            <Icon :name="command.icon" :size="18" /><span>{{ command.label }}</span><small>{{ command.hint }}</small>
          </button>
        </li>
      </ul>
      <footer><small>↑↓ 选择 · Enter 执行 · Esc 关闭</small></footer>
    </dialog>
  </Teleport>
</template>

<style scoped>
.command-palette { position: fixed; top: 160px; left: 50%; width: 440px; max-width: calc(100vw - 32px); margin: 0; padding: 8px; transform: translateX(-50%); }
.command-palette[open] { display: flex; flex-direction: column; }
.command-palette::backdrop { background: var(--dim); }
input { flex: none; height: 42px; padding: 0 10px; border-bottom: 1px solid var(--line); outline: 0; }
ul { max-height: 320px; overflow-y: auto; padding-top: 6px; }
li button { display: flex; align-items: center; width: 100%; height: 40px; padding: 0 10px; border-radius: 7px; }
li button.active, li button:hover { background: var(--selected); }
li button .icon { margin-right: 10px; color: var(--muted); }
li button span { flex: 1; }
li button small { color: var(--muted); }
.command-empty { padding: 32px 10px; color: var(--muted); text-align: center; }
footer { padding: 8px 4px 2px; color: var(--muted); }
</style>
