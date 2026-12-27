<script setup lang="ts">
import { nextTick, onMounted, onUnmounted, ref, watch } from 'vue'
import { useTasks } from './tasks.ts'
import { rememberDraft, takeDraft } from './launch.ts'
import { emptySearchFilters, type Scope } from './views.ts'
import Icon from './Icon.vue'
import Sidebar from './Sidebar.vue'
import CalendarSidebar from './CalendarSidebar.vue'
import TaskPane from './TaskPane.vue'
import MonthView from './MonthView.vue'
import SearchPalette from './SearchPalette.vue'
import CommandPalette from './CommandPalette.vue'
import DetailPane from './DetailPane.vue'
import ListDialog from './ListDialog.vue'
import ListDuplicateDialog from './ListDuplicateDialog.vue'
import FilterDialog from './FilterDialog.vue'
import SettingsDialog from './SettingsDialog.vue'
import FolderDialog from './FolderDialog.vue'
import SectionDialog from './SectionDialog.vue'
import UndoToast from './UndoToast.vue'
import Tooltip from './Tooltip.vue'
import TagDialog from './TagDialog.vue'

const props = defineProps<{ quick: boolean }>()
const store = useTasks()
const small = window.matchMedia('(max-width: 820px)')
const overlay = window.matchMedia('(max-width: 1060px)')
const navOpen = ref(!small.matches)
const listEditor = ref<InstanceType<typeof ListDialog>>()
const duplicateEditor = ref<InstanceType<typeof ListDuplicateDialog>>()
const filterEditor = ref<InstanceType<typeof FilterDialog>>()
const settingsEditor = ref<InstanceType<typeof SettingsDialog>>()
const folderEditor = ref<InstanceType<typeof FolderDialog>>()
const sectionEditor = ref<InstanceType<typeof SectionDialog>>()
const tagEditor = ref<InstanceType<typeof TagDialog>>()
const quickTitle = ref('')
const fileDragActive = ref(false)
let fileDragDepth = 0
let timer = 0

function compact() {
  navOpen.value = !small.matches && !store.settings?.sidebarHidden
}

async function toggleNav() {
  const next = !navOpen.value
  if (small.matches) {
    navOpen.value = next
    return
  }
  if (await store.changeDisplayPreferences({ sidebarHidden: !next })) navOpen.value = next
}

async function focusInput(id: string) {
  await nextTick()
  const input = document.getElementById(id)
  input?.focus()
  if (input instanceof HTMLInputElement) input.select()
}

const monthOpen = ref(false)
const calendarMounted = ref(false)
const paletteOpen = ref(false)
const commandPaletteOpen = ref(false)
const calendarDate = ref(store.today)

async function navigate(scope: Scope, month = false) {
  paletteOpen.value = false
  commandPaletteOpen.value = false
  if (!await store.navigate(scope)) return false
  if (scope.startsWith('day:')) calendarDate.value = scope.slice(4)
  monthOpen.value = month
  if (month) calendarMounted.value = true
  if (small.matches) navOpen.value = false
  if (scope === 'search') await focusInput('search')
  return true
}

async function openFullSearch(query: string, filters = store.searchFilters) {
  if (!await navigate('search')) return
  store.query = query
  store.searchFilters = { ...filters }
}

async function sidebarNavigate(scope: Scope) {
  const keepMonth = monthOpen.value && (scope.startsWith('list:') || scope.startsWith('folder:') || scope.startsWith('day:'))
  return navigate(scope, keepMonth)
}

async function quickAdd() {
  commandPaletteOpen.value = false
  if (!document.getElementById('quick-add') && !await store.navigate('all')) return
  monthOpen.value = false
  if (overlay.matches && !await store.select()) return
  if (small.matches) navOpen.value = false
  await focusInput('quick-add')
}

async function runCommand(id: string) {
  if (id === 'new-task') return quickAdd()
  if (id === 'settings') {
    commandPaletteOpen.value = false
    settingsEditor.value?.open()
    return
  }
  if (id === 'calendar') return navigate('all', true)
  if (id === 'today' || id === 'all') return navigate(id)
}

function hasFiles(event: DragEvent) {
  return Array.from(event.dataTransfer?.types || []).includes('Files')
}

function canDropFiles() {
  const task = store.current
  return !!task && !task.deleted && !store.lists.get(task.listId)?.archived &&
    !paletteOpen.value && !commandPaletteOpen.value && !document.querySelector('dialog[open]')
}

function fileDragEnter(event: DragEvent) {
  if (!hasFiles(event)) return
  event.preventDefault()
  if (!canDropFiles()) return
  ++fileDragDepth
  fileDragActive.value = true
}

function fileDragOver(event: DragEvent) {
  if (!hasFiles(event)) return
  event.preventDefault()
  if (event.dataTransfer) event.dataTransfer.dropEffect = canDropFiles() ? 'copy' : 'none'
}

function fileDragLeave() {
  if (!fileDragDepth) return
  fileDragDepth = Math.max(0, fileDragDepth - 1)
  if (!fileDragDepth) fileDragActive.value = false
}

async function fileDrop(event: DragEvent) {
  if (!hasFiles(event)) return
  event.preventDefault()
  fileDragDepth = 0
  fileDragActive.value = false
  if (!canDropFiles()) {
    if (!store.current) store.commandError = '请先选择任务，再拖入附件。'
    return
  }
  await store.uploadAttachments(Array.from(event.dataTransfer?.files || []))
}

function keydown(event: KeyboardEvent) {
  if (event.defaultPrevented || event.isComposing || event.keyCode === 229 || document.querySelector('dialog[open]') || paletteOpen.value || commandPaletteOpen.value) return
  const key = event.key.toLowerCase()
  if (event.ctrlKey || event.metaKey) {
    if (key === 's' && store.draft) {
      event.preventDefault()
      void store.flush()
    } else if (key === 'k') {
      event.preventDefault()
      commandPaletteOpen.value = true
    } else if (key === 'f') {
      event.preventDefault()
      paletteOpen.value = true
    }
  } else if (event.altKey && key === 'n') {
    event.preventDefault()
    void quickAdd()
  } else if (key === 'escape') {
    const menu = document.querySelector<HTMLDetailsElement>('details.menu[open]')
    if (menu) {
      event.preventDefault()
      menu.open = false
      menu.querySelector('summary')?.focus()
    } else if (store.scope === 'search' && document.activeElement?.id === 'search' &&
               (store.query || Object.values(store.searchFilters).some(Boolean))) {
      if (store.query) store.query = ''
      else store.searchFilters = emptySearchFilters()
    } else if (navOpen.value && small.matches) navOpen.value = false
    else if (store.draft) void store.select()
    else if (store.scope === 'search') void navigate('all')
  }
}

function poll() {
  if (!document.hidden) void store.refresh()
}

function beforeUnload(event: BeforeUnloadEvent) {
  if (!store.dirty && !store.writing && !store.composing && !store.hasInputDraft && !quickTitle.value) return
  event.preventDefault()
  event.returnValue = ''
}

function pageHide() {
  if (!store.ready) return
  const edit = store.dirty || store.hasInputDraft ? store.draft : null
  rememberDraft(window, quickTitle.value, edit && {
    id: edit.base.id, revision: edit.base.revision, title: edit.title, body: edit.body,
    check: store.detailInputs.check, child: store.detailInputs.child, tag: store.detailInputs.tag,
  })
}

watch(() => store.scope, scope => {
  if (monthOpen.value && scope !== 'all' && !scope.startsWith('list:') && !scope.startsWith('folder:') && !scope.startsWith('day:'))
    monthOpen.value = false
})
watch(() => store.settings?.sidebarHidden, hidden => {
  if (hidden !== undefined && !small.matches) navOpen.value = !hidden
})

watch(() => store.ready, async ready => {
  if (!ready) return
  const saved = takeDraft(window)
  if (saved) {
    quickTitle.value = saved.quick
    const edit = saved.edit
    if (edit && await store.select(edit.id) && store.draft) {
      store.draft.title = edit.title
      store.draft.body = edit.body
      store.detailInputs.check = edit.check || ''
      store.detailInputs.child = edit.child || ''
      store.detailInputs.tag = edit.tag ?? null
      store.conflict = store.draft.base.revision !== edit.revision
      if (store.dirty) store.saveError = '已恢复未保存的草稿，请核对后保存。'
      const restoredTask = store.current
      if (edit.tag != null && restoredTask) {
        await nextTick()
        await tagEditor.value?.open(restoredTask, true)
      }
    } else if (edit) {
      store.commandError = `原任务已不存在，请复制草稿：${edit.title}\n${edit.body}`
    }
  }
  if (props.quick && !store.dirty) await quickAdd()
  void store.loadSettings()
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
  <main class="workspace" :class="{ 'nav-open': navOpen, 'has-detail': store.draft, 'month-open': monthOpen }"
        @dragenter="fileDragEnter" @dragover="fileDragOver" @dragleave="fileDragLeave" @drop="fileDrop">
    <nav class="rail" aria-label="功能栏">
      <img class="logo" src="./logo.svg" alt="麒麟清单" width="32" height="32">
      <button v-tooltip="'任务'" aria-label="任务" :class="{ active: !monthOpen && !['notes', 'search'].includes(store.scope) }"
              @click="navigate('all')"><Icon name="tasks" :size="28" /></button>
      <button v-tooltip="'搜索 (Ctrl+F)'" aria-label="搜索" aria-keyshortcuts="Control+F" aria-haspopup="dialog"
              :class="{ active: paletteOpen || store.scope === 'search' }" :aria-expanded="paletteOpen"
              @click="paletteOpen = true"><Icon name="railSearch" :size="28" /></button>
      <button v-tooltip="'日历'" aria-label="日历" :class="{ active: monthOpen }" :aria-pressed="monthOpen"
              @click="navigate('all', true)"><Icon name="month" :size="28" /></button>
      <button class="settings-button" v-tooltip="'设置'" aria-label="设置" @click="settingsEditor?.open()">
        <Icon name="settings" :size="28" />
      </button>
    </nav>
    <div v-if="navOpen" class="scrim" @click="navOpen = false"></div>
    <CalendarSidebar v-if="monthOpen" v-show="navOpen" :selected-day="calendarDate" @select-day="calendarDate = $event"
                     @new-filter="filterEditor?.open()" @edit-filter="filterEditor?.open" />
    <Sidebar v-else v-show="navOpen" :selected-day="calendarDate" @navigate="sidebarNavigate" @new-list="listEditor?.open()"
             @new-folder="folderEditor?.open()" @edit-folder="folderEditor?.open" @edit-list="listEditor?.open" @duplicate-list="duplicateEditor?.open" />
    <MonthView v-if="calendarMounted" v-show="monthOpen" v-model:selected="calendarDate" :nav-open="navOpen" @toggle-nav="toggleNav" />
    <TaskPane v-if="!monthOpen" v-model:quick-title="quickTitle" :nav-open="navOpen" @toggle-nav="toggleNav"
              @rename-list="listEditor?.open(store.list)" @navigate="navigate" @edit-section="sectionEditor?.open" @edit-tags="tagEditor?.open" />
    <DetailPane v-if="!paletteOpen" v-show="!monthOpen || !!store.draft" :key="store.draft?.base.id" @edit-tags="tagEditor?.open" />
    <ListDialog ref="listEditor" />
    <ListDuplicateDialog ref="duplicateEditor" />
    <FilterDialog ref="filterEditor" />
    <SettingsDialog ref="settingsEditor" />
    <FolderDialog ref="folderEditor" />
    <SectionDialog ref="sectionEditor" />
    <TagDialog ref="tagEditor" />
    <SearchPalette v-if="paletteOpen" @close="paletteOpen = false" @full="openFullSearch" @navigate="navigate" @edit-tags="tagEditor?.open"
                   @new-filter="filterEditor?.open()" @edit-filter="filterEditor?.open" />
    <CommandPalette v-if="commandPaletteOpen" @close="commandPaletteOpen = false" @command="runCommand" />
    <UndoToast />
    <div v-if="fileDragActive" class="file-drop-hint" role="status">
      <Icon name="attachment" :size="22" /><span>松开以添加到“{{ store.current?.title }}”</span>
    </div>
    <Tooltip />
  </main>
</template>
