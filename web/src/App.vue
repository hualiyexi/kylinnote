<script setup lang="ts">
import { nextTick, onMounted, onUnmounted, ref, watch } from 'vue'
import { useTasks } from './tasks.ts'
import { rememberDraft, takeDraft } from './launch.ts'
import type { Scope } from './views.ts'
import Icon from './Icon.vue'
import Sidebar from './Sidebar.vue'
import TaskPane from './TaskPane.vue'
import MonthView from './MonthView.vue'
import DetailPane from './DetailPane.vue'
import ListDialog from './ListDialog.vue'
import SettingsDialog from './SettingsDialog.vue'
import FolderDialog from './FolderDialog.vue'
import SectionDialog from './SectionDialog.vue'
import UndoToast from './UndoToast.vue'

const props = defineProps<{ quick: boolean }>()
const store = useTasks()
const small = window.matchMedia('(max-width: 820px)')
const overlay = window.matchMedia('(max-width: 1060px)')
const navOpen = ref(!small.matches)
const listEditor = ref<InstanceType<typeof ListDialog>>()
const settingsEditor = ref<InstanceType<typeof SettingsDialog>>()
const folderEditor = ref<InstanceType<typeof FolderDialog>>()
const sectionEditor = ref<InstanceType<typeof SectionDialog>>()
const quickTitle = ref('')
let timer = 0

function compact() {
  navOpen.value = !small.matches
}

async function focusInput(id: string) {
  await nextTick()
  document.getElementById(id)?.focus()
}

const monthOpen = ref(false)

async function navigate(scope: Scope, month = false) {
  if (!await store.navigate(scope)) return
  monthOpen.value = month
  if (small.matches) navOpen.value = false
  if (scope === 'search') await focusInput('search')
}

async function quickAdd() {
  if (!document.getElementById('quick-add') && !await store.navigate('all')) return
  monthOpen.value = false
  if (overlay.matches && !await store.select()) return
  if (small.matches) navOpen.value = false
  await focusInput('quick-add')
}

function keydown(event: KeyboardEvent) {
  if (event.defaultPrevented || event.isComposing || event.keyCode === 229 || document.querySelector('dialog[open]')) return
  const key = event.key.toLowerCase()
  if (event.ctrlKey || event.metaKey) {
    if (key === 's' && store.draft) {
      event.preventDefault()
      void store.flush()
    } else if (key === 'k' || key === 'f') {
      event.preventDefault()
      void navigate('search')
    }
  } else if (event.altKey && key === 'n') {
    event.preventDefault()
    void quickAdd()
  } else if (key === 'escape') {
    if (navOpen.value && small.matches) navOpen.value = false
    else if (store.draft) void store.select()
    else if (store.scope === 'search') void navigate('all')
  }
}

function poll() {
  if (!document.hidden) void store.refresh()
}

function beforeUnload(event: BeforeUnloadEvent) {
  if (!store.dirty && !store.writing && !store.composing && !quickTitle.value) return
  event.preventDefault()
  event.returnValue = ''
}

function pageHide() {
  if (!store.ready) return
  const edit = store.dirty ? store.draft : null
  rememberDraft(window, quickTitle.value, edit && {
    id: edit.base.id, revision: edit.base.revision, title: edit.title, body: edit.body,
  })
}

watch(() => store.scope, scope => { if (scope !== 'all') monthOpen.value = false })

watch(() => store.ready, async ready => {
  if (!ready) return
  const saved = takeDraft(window)
  if (saved) {
    quickTitle.value = saved.quick
    const edit = saved.edit
    if (edit && await store.select(edit.id) && store.draft) {
      store.draft.title = edit.title
      store.draft.body = edit.body
      store.conflict = store.draft.base.revision !== edit.revision
      if (store.dirty) store.saveError = '已恢复未保存的草稿，请核对后保存。'
    } else if (edit) {
      store.commandError = `原任务已不存在，请复制草稿：${edit.title}\n${edit.body}`
    }
  }
  if (props.quick && !store.dirty) await quickAdd()
})

onMounted(() => {
  timer = window.setInterval(poll, 5000)
  small.addListener(compact)
  window.addEventListener('focus', poll)
  window.addEventListener('keydown', keydown)
  window.addEventListener('beforeunload', beforeUnload)
  window.addEventListener('pagehide', pageHide)
  document.addEventListener('visibilitychange', poll)
})

onUnmounted(() => {
  window.clearInterval(timer)
  small.removeListener(compact)
  window.removeEventListener('focus', poll)
  window.removeEventListener('keydown', keydown)
  window.removeEventListener('beforeunload', beforeUnload)
  window.removeEventListener('pagehide', pageHide)
  document.removeEventListener('visibilitychange', poll)
})
</script>

<template>
  <main class="workspace" :class="{ 'nav-open': navOpen, 'has-detail': store.draft }">
    <nav class="rail" aria-label="功能栏">
      <img class="logo" src="./logo.svg" alt="麒麟清单" width="32" height="32">
      <button title="任务" aria-label="任务" :class="{ active: !monthOpen && !['notes', 'search'].includes(store.scope) }"
              @click="navigate('all')"><Icon name="tasks" :size="28" /></button>
      <button title="日历" aria-label="日历" :class="{ active: monthOpen }" :aria-pressed="monthOpen"
              @click="navigate('all', true)"><Icon name="month" :size="28" /></button>
      <button title="搜索 (Ctrl+K)" aria-label="搜索" aria-keyshortcuts="Control+K" :class="{ active: store.scope === 'search' }"
              @click="navigate('search')"><Icon name="railSearch" :size="28" /></button>
      <button title="笔记" aria-label="笔记" :class="{ active: store.scope === 'notes' }"
              @click="navigate('notes')"><Icon name="note" :size="28" /></button>
      <button class="settings-button" title="设置" aria-label="设置" @click="settingsEditor?.open()">
        <Icon name="settings" :size="28" />
      </button>
    </nav>
    <div v-if="navOpen" class="scrim" @click="navOpen = false"></div>
    <Sidebar v-show="navOpen" @navigate="navigate" @new-list="listEditor?.open()"
             @new-folder="folderEditor?.open()" @edit-folder="folderEditor?.open" />
    <MonthView v-if="monthOpen" :nav-open="navOpen" @toggle-nav="navOpen = !navOpen" />
    <TaskPane v-else v-model:quick-title="quickTitle" :nav-open="navOpen" @toggle-nav="navOpen = !navOpen"
              @rename-list="listEditor?.open(store.list)" @navigate="navigate" @edit-section="sectionEditor?.open" />
    <DetailPane :key="store.draft?.base.id" />
    <ListDialog ref="listEditor" />
    <SettingsDialog ref="settingsEditor" />
    <FolderDialog ref="folderEditor" />
    <SectionDialog ref="sectionEditor" />
    <UndoToast />
  </main>
</template>
