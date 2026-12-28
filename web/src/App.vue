<script setup lang="ts">
import { computed, nextTick, onMounted, onUnmounted, ref, watch } from 'vue'
import type { ViewMode, WorkspaceWidths } from './api.ts'
import { boardDetailRect } from './boardDetail.ts'
import WorkspaceDivider from './WorkspaceDivider.vue'
import ProfileAvatar from './ProfileAvatar.vue'
import { useUpdateHandoff } from './updateHandoff.ts'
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
import SubtaskDetailDialog from './SubtaskDetailDialog.vue'

const props = defineProps<{ quick: boolean; taskId?: string }>()
const store = useTasks()
const workspace = ref<HTMLElement>()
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
const subtaskEditor = ref<InstanceType<typeof SubtaskDetailDialog>>()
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
const detailPane = ref<InstanceType<typeof DetailPane>>()
const taskPane = ref<InstanceType<typeof TaskPane>>()
const boardMode = computed(() => !monthOpen.value && store.viewMode === 'board')
const boardDetailOpen = ref(!!props.taskId)
const unsavedDetail = computed(() => store.dirty || store.hasInputDraft || store.composing || store.conflict)
const boardSelectedId = computed(() => (boardDetailOpen.value || unsavedDetail.value) && store.draft
  ? subtaskEditor.value?.returnTaskId || store.draft.base.id : '')
const boardDetailShown = computed(() => boardMode.value && !!boardSelectedId.value && !paletteOpen.value)
const boardBox = ref(boardDetailRect(window.innerWidth, window.innerHeight))
const boardDetailStyle = computed(() => ({
  '--board-detail-left': `${boardBox.value.left}px`, '--board-detail-top': `${boardBox.value.top}px`,
  '--board-detail-width': `${boardBox.value.width}px`, '--board-detail-height': `${boardBox.value.height}px`,
}))
const viewportWidth = ref(window.innerWidth)
const widths = ref<WorkspaceWidths>({ sidebar: 0, detail: 0 })
const previewWidths = ref<Partial<WorkspaceWidths>>({})
const blockedDividers = computed(() => monthOpen.value || paletteOpen.value || commandPaletteOpen.value ||
  !!subtaskEditor.value?.returnTaskId || !!detailPane.value?.expandedEditor)
const dockedDetail = computed(() => viewportWidth.value > 1060 && !boardMode.value && !monthOpen.value &&
  !paletteOpen.value && !detailPane.value?.expandedEditor)
const dockedNav = computed(() => viewportWidth.value > 820 && navOpen.value)
const sidebarMin = 180
const detailMin = 326
const centerMin = 300
const columnSpace = computed(() => viewportWidth.value - 50 - centerMin)
const sidebarRoom = computed(() => Math.min(420, columnSpace.value - (dockedDetail.value ? detailMin : 0)))
const sidebarPreferred = computed(() => previewWidths.value.sidebar ?? (widths.value.sidebar || 240))
const sidebarWidth = computed(() => Math.min(sidebarPreferred.value, dockedNav.value ? sidebarRoom.value : 420))
const detailMax = computed(() => Math.min(640, columnSpace.value - (dockedNav.value ? sidebarWidth.value : 0)))
const detailWidth = computed(() => Math.max(detailMin, Math.min(detailMax.value,
  previewWidths.value.detail ?? (widths.value.detail || Math.round(viewportWidth.value * .35 + 1)))))
const workspaceStyle = computed(() => ({ '--nav': `${sidebarWidth.value}px`, '--detail': `${detailWidth.value}px` }))
let widthWrites = Promise.resolve()
let widthChanges = 0

function resizeWorkspace() {
  viewportWidth.value = window.innerWidth
  queueBoardPosition()
}

function findBoardCard(id = boardSelectedId.value) {
  if (!id) return undefined
  return Array.from(workspace.value?.querySelectorAll<HTMLElement>('.board-card') || [])
    .find(card => card.dataset.taskId === id)
}

function visibleCardBox(card?: HTMLElement) {
  if (!card?.isConnected) return undefined
  const box = card.getBoundingClientRect()
  const columns = card.closest('.board-scroll')?.getBoundingClientRect()
  const lane = card.closest('.board-column-body')?.getBoundingClientRect()
  if (!columns || !lane || box.right <= columns.left || box.left >= columns.right ||
      box.bottom <= lane.top || box.top >= lane.bottom) return undefined
  return { left: Math.max(box.left, columns.left), right: Math.min(box.right, columns.right), top: Math.max(box.top, lane.top) }
}

let boardFrame = 0
function queueBoardPosition() {
  if (!boardDetailShown.value || boardFrame) return
  boardFrame = window.requestAnimationFrame(() => {
    boardFrame = 0
    if (!boardDetailShown.value) return
    const anchor = visibleCardBox(findBoardCard())
    if (anchor) boardBox.value = boardDetailRect(window.innerWidth, window.innerHeight, anchor)
    else {
      // Keep the editor reachable if the card scrolls out of sight or moves to a different group.
      const previous = boardBox.value
      const next = boardDetailRect(window.innerWidth, window.innerHeight)
      if (previous.narrow !== next.narrow || next.narrow) boardBox.value = next
      else boardBox.value = { ...next,
        left: Math.max(12, Math.min(previous.left, window.innerWidth - 12 - next.width)),
        top: Math.max(12, Math.min(previous.top, window.innerHeight - 12 - next.height)),
      }
    }
  })
}

function followBoardScroll(event: Event) {
  if (event.target instanceof Element && event.target.matches('.board-scroll, .board-column-body')) queueBoardPosition()
}

function canLeaveDetail() {
  if (!store.hasInputDraft && !workspace.value?.querySelector('.check-edit')) return true
  store.saveError = '请先完成或取消详情中尚未提交的编辑。'
  return false
}

let boardSelecting = false
async function openBoardTask(id: string, card?: HTMLElement) {
  if (!boardMode.value || boardSelecting || (store.draft?.base.id !== id && !canLeaveDetail())) return
  boardSelecting = true
  try {
    if (!await store.select(id) || store.draft?.base.id !== id || !boardMode.value) return
    boardBox.value = boardDetailRect(window.innerWidth, window.innerHeight, visibleCardBox(card || findBoardCard(id)))
    boardDetailOpen.value = true
    await nextTick()
    detailPane.value?.focusClose()
  } finally {
    boardSelecting = false
  }
}

async function closeBoardDetail(restoreFocus = true) {
  const cardId = boardSelectedId.value
  if (!canLeaveDetail() || !await store.select()) return false
  boardDetailOpen.value = false
  if (restoreFocus) {
    await nextTick()
    const card = findBoardCard(cardId)
    const focus = visibleCardBox(card) ? card?.querySelector<HTMLElement>('.board-card-open') :
      workspace.value?.querySelector<HTMLElement>('.board-scroll')
    focus?.focus({ preventScroll: true })
  }
  return true
}

function navigateDetail(id: string) {
  if (boardDetailShown.value) void openBoardTask(id)
  else void store.select(id)
}

function hasBoardQuickDraft() {
  return !!taskPane.value?.hasBoardQuickDraft
}

function canLeaveBoard() {
  if (!boardMode.value || !hasBoardQuickDraft()) return true
  store.commandError = '请先提交或清空看板中的任务或分组草稿。'
  return false
}

async function switchTaskView(mode: ViewMode) {
  if (boardSelecting || !canLeaveBoard() || !canLeaveDetail() || !await store.flush()) return
  if (await store.setViewMode(mode)) boardDetailOpen.value = unsavedDetail.value
}

watch(() => [boardDetailShown.value, boardSelectedId.value, navOpen.value, store.group, store.order], queueBoardPosition, { flush: 'post' })
watch(() => store.draft?.base.id, id => { if (!id) boardDetailOpen.value = false })

function previewWidth(column: keyof WorkspaceWidths, width: number | null) {
  if (width === null) delete previewWidths.value[column]
  else previewWidths.value[column] = width
}

function commitWidth(column: keyof WorkspaceWidths, width: number) {
  ++widthChanges
  widths.value[column] = width
  widthWrites = widthWrites.then(async () => {
    try {
      await store.workspaceWidths({ [column]: width })
    } catch {
      store.commandError = '未能记住列宽；可拖动分隔线重试。'
    }
  })
}

async function loadWidths() {
  const revision = widthChanges
  try {
    const saved = await store.workspaceWidths()
    if (widthChanges === revision) widths.value = saved
  } catch {
    // Default geometry is still usable when preferences cannot be read.
  }
}

async function navigate(scope: Scope, month = false) {
  if (boardSelecting || !canLeaveBoard() || (boardDetailShown.value && !canLeaveDetail())) return false
  paletteOpen.value = false
  commandPaletteOpen.value = false
  if (!await store.navigate(scope)) return false
  boardDetailOpen.value = false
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
  if (boardDetailShown.value) {
    if (!await closeBoardDetail(false)) return
  } else if (overlay.matches && !await store.select()) return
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
    (!boardMode.value || boardDetailShown.value) &&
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
    } else if (boardDetailShown.value) {
      event.preventDefault()
      void closeBoardDetail()
    } else if (navOpen.value && small.matches) navOpen.value = false
    else if (store.draft) void store.select()
    else if (store.scope === 'search') void navigate('all')
  }
}

function updateBlocker() {
  if (store.composing || composingInput) return '仍在使用输入法，请结束输入后再安装。'
  if (store.conflict) return '任务有编辑冲突，已保留草稿。请先处理冲突。'
  if (quickTitle.value || document.querySelector('.quick-schedule.accent')) return '还有未提交的快添任务，请先添加或清空。'
  if (store.hasInputDraft || document.querySelector('.check-edit')) return '有未提交的检查项、标签或子任务，请先完成编辑。'
  if (hasBoardQuickDraft()) return '看板还有未提交的任务或分组，请先完成编辑。'
  if (document.querySelector('dialog[open]')) return '有对话框尚未关闭，请完成或取消其中的操作。'
  if (Object.keys(previewWidths.value).length) return '正在调整列宽，请完成后重试。'
  return ''
}

let composingInput = false
const pendingUpdateDraft = () => !!(store.dirty || store.writing || store.avatarBusy || updateBlocker())
const update = useUpdateHandoff(store, pendingUpdateDraft, updateBlocker, async () => {
  await widthWrites
  const until = Date.now() + 3500
  while ((store.writing || store.avatarBusy) && Date.now() < until)
    await new Promise(resolve => window.setTimeout(resolve, 60))
  if (store.writing || store.avatarBusy) return '还有操作未完成，请稍后重试。'
  const beforeSave = updateBlocker()
  if (beforeSave) return beforeSave
  if (!await store.flush()) return store.saveError || '未能保存当前任务，应用未退出。'
  return updateBlocker()
}, message => { store.commandError = message })
const { holding: updateHolding, status: updateStatus } = update
const pendingInputEvents = ['input', 'change', 'compositionstart', 'compositionend'] as const
const heldEvents = ['keydown', 'keyup', 'beforeinput', 'paste', 'cut', 'drop', 'submit', 'click'] as const

let lastInputDraft = false
function registerDraftInput(event: Event) {
  if (event.type === 'compositionstart') composingInput = true
  if (event.type === 'compositionend') composingInput = false
  void nextTick(() => {
    const dirtyNow = pendingUpdateDraft()
    if (lastInputDraft !== dirtyNow) {
      lastInputDraft = dirtyNow
      void update.poll()
    }
  })
}

function blockHeldInput(event: Event) {
  if (!updateHolding.value) return
  event.preventDefault()
  event.stopImmediatePropagation()
}

function resumePage() {
  if (store.ready && !store.expired) update.start()
}

watch(() => [store.dirty, store.hasInputDraft, store.conflict, store.composing, !!quickTitle.value], () => {
  if (store.ready) void update.poll()
})

function poll() {
  if (!updateHolding.value && !document.hidden) void store.refresh()
}

function beforeUnload(event: BeforeUnloadEvent) {
  if (!store.dirty && !store.writing && !store.composing && !store.hasInputDraft && !quickTitle.value) return
  event.preventDefault()
  event.returnValue = ''
}

function pageHide() {
  if (!store.ready) return
  update.pageHide()
  const edit = store.dirty || store.hasInputDraft ? store.draft : null
  rememberDraft(window, quickTitle.value, edit && {
    id: edit.base.id, revision: edit.base.revision, title: edit.title, body: edit.body, tags: edit.tags,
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
      boardDetailOpen.value = true
      store.draft.title = edit.title
      store.draft.body = edit.body
      store.draft.tags = edit.tags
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
  void loadWidths()
  void store.loadBrand()
  void store.refreshAvatar()
  resumePage()
})

function refreshVisibleAvatar() {
  if (store.ready && !store.expired && !document.hidden) void store.refreshAvatar()
}

onMounted(() => {
  window.addEventListener('resize', resizeWorkspace)
  window.addEventListener('scroll', followBoardScroll, true)
  timer = window.setInterval(poll, 5000)
  small.addListener(compact)
  window.addEventListener('focus', poll)
  window.addEventListener('focus', refreshVisibleAvatar)
  window.addEventListener('keydown', keydown)
  window.addEventListener('beforeunload', beforeUnload)
  window.addEventListener('pagehide', pageHide)
  window.addEventListener('pageshow', resumePage)
  for (const event of pendingInputEvents) window.addEventListener(event, registerDraftInput, true)
  for (const event of heldEvents) window.addEventListener(event, blockHeldInput, true)
  document.addEventListener('visibilitychange', poll)
})

onUnmounted(() => {
  window.removeEventListener('resize', resizeWorkspace)
  window.removeEventListener('scroll', followBoardScroll, true)
  window.cancelAnimationFrame(boardFrame)
  window.clearInterval(timer)
  small.removeListener(compact)
  window.removeEventListener('focus', poll)
  window.removeEventListener('focus', refreshVisibleAvatar)
  store.disposeProfile()
  window.removeEventListener('keydown', keydown)
  window.removeEventListener('beforeunload', beforeUnload)
  window.removeEventListener('pagehide', pageHide)
  window.removeEventListener('pageshow', resumePage)
  for (const event of pendingInputEvents) window.removeEventListener(event, registerDraftInput, true)
  for (const event of heldEvents) window.removeEventListener(event, blockHeldInput, true)
  update.stop()
  document.removeEventListener('visibilitychange', poll)
})
</script>

<template>
  <main ref="workspace" class="workspace" :style="workspaceStyle" :aria-busy="updateHolding"
        :class="{ 'nav-open': navOpen, 'has-detail': boardMode ? boardDetailShown : !!store.draft, 'month-open': monthOpen,
                  'resizing-columns': Object.keys(previewWidths).length, 'update-holding': updateHolding }"
        @dragenter="fileDragEnter" @dragover="fileDragOver" @dragleave="fileDragLeave" @drop="fileDrop">
    <nav class="rail" aria-label="功能栏">
      <button class="avatar-trigger" type="button" v-tooltip="'设置头像'" aria-label="设置头像" aria-haspopup="dialog"
              @click="settingsEditor?.open(true)"><ProfileAvatar :size="32" decorative /></button>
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
    <TaskPane v-if="!monthOpen" ref="taskPane" v-model:quick-title="quickTitle" :nav-open="navOpen" :background-task-id="subtaskEditor?.returnTaskId"
              :board-detail-id="boardSelectedId" @open-board-task="openBoardTask" @switch-view="switchTaskView"
              @toggle-nav="toggleNav" @rename-list="listEditor?.open(store.list)" @navigate="navigate" @edit-section="sectionEditor?.open" @edit-tags="tagEditor?.open" />
    <WorkspaceDivider v-if="dockedNav && !blockedDividers" class="nav-divider" label="调整清单列宽" controls="sidebar"
                      :value="sidebarWidth" :min="sidebarMin" :max="sidebarRoom"
                      @preview="previewWidth('sidebar', $event)" @commit="commitWidth('sidebar', $event)" />
    <WorkspaceDivider v-if="dockedDetail && !blockedDividers" class="detail-divider" label="调整详情列宽" controls="workspace-detail"
                      :value="detailWidth" :min="detailMin" :max="detailMax" reverse
                      @preview="previewWidth('detail', $event)" @commit="commitWidth('detail', $event)" />
    <div v-if="boardDetailShown && boardBox.narrow" class="board-detail-scrim" aria-hidden="true" @click="closeBoardDetail()"></div>
    <DetailPane v-if="!paletteOpen && (!boardMode || boardDetailShown)" v-show="!monthOpen || !!store.draft"
                id="workspace-detail" ref="detailPane" :class="{ 'board-detail': boardMode }"
                :floating="boardMode" :style="boardMode ? boardDetailStyle : undefined"
                :key="subtaskEditor?.returnTaskId || store.draft?.base.id" :background-task-id="subtaskEditor?.returnTaskId"
                @close="closeBoardDetail()" @navigate="navigateDetail" @open-subtask="subtaskEditor?.open" @edit-tags="tagEditor?.open" />
    <ListDialog ref="listEditor" />
    <ListDuplicateDialog ref="duplicateEditor" />
    <FilterDialog ref="filterEditor" />
    <SettingsDialog ref="settingsEditor" />
    <FolderDialog ref="folderEditor" />
    <SectionDialog ref="sectionEditor" />
    <TagDialog ref="tagEditor" />
    <SubtaskDetailDialog ref="subtaskEditor" @edit-tags="tagEditor?.open" />
    <SearchPalette v-if="paletteOpen" @close="paletteOpen = false" @full="openFullSearch" @navigate="navigate" @edit-tags="tagEditor?.open"
                   @new-filter="filterEditor?.open()" @edit-filter="filterEditor?.open" />
    <CommandPalette v-if="commandPaletteOpen" @close="commandPaletteOpen = false" @command="runCommand" />
    <UndoToast />
    <div v-if="fileDragActive" class="file-drop-hint" role="status">
      <Icon name="attachment" :size="22" /><span>松开以添加到“{{ store.current?.title }}”</span>
    </div>
    <Tooltip />
  </main>
  <div v-if="updateHolding" class="update-curtain">
    <p role="status">{{ updateStatus }}</p>
  </div>
</template>
