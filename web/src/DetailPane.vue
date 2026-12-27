<script setup lang="ts">
import { computed, nextTick, onUnmounted, ref, watch } from 'vue'
import { useTasks } from './tasks.ts'
import type { Attachment, Task } from './api.ts'
import { localTime, taskDay } from './views.ts'
import Popup from './Popup.vue'
import Icon from './Icon.vue'
import TaskCheck from './TaskCheck.vue'
import ScheduleDialog from './ScheduleDialog.vue'

const store = useTasks()
const props = withDefaults(defineProps<{ embedded?: boolean }>(), { embedded: false })
const emit = defineEmits<{ editTags: [task: Task]; back: [] }>()
const task = computed(() => store.current || store.draft?.base)
const archived = computed(() => task.value && store.lists.get(task.value.listId)?.archived)
const disabled = computed(() => !!store.writing || store.conflict || store.expired || reloading.value || archived.value)
const readonly = computed(() => store.writing === 'command' || task.value?.deleted || store.expired || reloading.value || archived.value)
const children = computed(() => store.data.tasks.filter(item => !item.deleted && item.parentId === task.value?.id))
const parent = computed(() => task.value?.parentId ? store.tasks.get(task.value.parentId) : undefined)
const sections = computed(() => store.data.sections.filter(section => section.listId === task.value?.listId)
  .sort((a, b) => (a.sortOrder || 0) - (b.sortOrder || 0)))
const listQuery = ref('')
function folderName(folderId?: string | null) {
  return folderId ? store.folders.get(folderId)?.name || '' : ''
}
const listTargets = computed(() => store.searchListTargets(listQuery.value))
const schedule = ref<InstanceType<typeof ScheduleDialog>>()
const body = ref<HTMLTextAreaElement>()
const reloading = ref(false)
const addingChild = ref(!!store.detailInputs.child)
const addingCheck = ref(!!store.detailInputs.check)
const checkInput = ref<HTMLInputElement>()
const editingCheck = ref('')
const checkEdit = ref('')
const checkEditError = ref('')
type Check = NonNullable<Task['checklist']>[number]
const fileInput = ref<HTMLInputElement>()

function chooseAttachments() {
  if (!disabled.value && !task.value?.deleted) fileInput.value?.click()
}

async function addAttachments() {
  const input = fileInput.value
  if (!input) return
  const files = Array.from(input.files || [])
  input.value = ''
  await store.uploadAttachments(files)
}

function attachmentSize(bytes: number) {
  if (bytes < 1024) return `${bytes} B`
  if (bytes < 1024 * 1024) return `${Math.ceil(bytes / 1024)} KB`
  return `${(bytes / (1024 * 1024)).toFixed(1)} MB`
}

function attachmentState(item: Attachment) {
  return item.localState === 'missing' ? '文件缺失' : item.localState === 'corrupt' ? '文件校验失败' : ''
}

async function startCheck() {
  addingCheck.value = true
  await nextTick()
  checkInput.value?.focus()
}

async function submitCheck() {
  const text = store.detailInputs.check.trim()
  if (!task.value || disabled.value) return
  if (!text) {
    cancelCheck()
    return
  }
  if (await store.change(task.value, { checklist: { text } })) {
    store.detailInputs.check = ''
    await startCheck()
  }
}

function cancelCheck() {
  addingCheck.value = false
  store.detailInputs.check = ''
  body.value?.focus()
}

async function editCheck(item: Check) {
  if (disabled.value || task.value?.deleted) return
  editingCheck.value = item.id
  checkEdit.value = item.text
  checkEditError.value = ''
  await nextTick()
  const input = document.querySelector<HTMLInputElement>('.check-edit')
  input?.focus()
  input?.select()
}

function cancelCheckEdit() {
  editingCheck.value = ''
  checkEdit.value = ''
  checkEditError.value = ''
}

async function saveCheckEdit() {
  const id = editingCheck.value
  const item = task.value?.checklist?.find(entry => entry.id === id)
  if (!item || !task.value) return
  const text = checkEdit.value.trim()
  if (!text) {
    checkEditError.value = '请输入非空的单行检查项。'
    return
  }
  if (text === item.text || await store.change(task.value, { checklist: { id, text } })) cancelCheckEdit()
}

function removeCheck(item: Check) {
  if (!task.value || disabled.value || task.value.deleted) return
  if (editingCheck.value === item.id) cancelCheckEdit()
  void store.change(task.value, { checklist: { id: item.id } })
}
const infoStats = ref<{ words: number; characters: number }>()
const infoFailed = ref(false)
const delayDays = computed(() => {
  const item = task.value
  if (!item || !store.isActive(item) || !taskDay(item)) return 0
  return Math.max(0, (Date.parse(store.today) - Date.parse(taskDay(item))) / 86400000)
})
const dateChip = computed(() => {
  const item = task.value
  if (!item || !taskDay(item)) return '设置日期'
  const late = delayDays.value ? `，延期${delayDays.value}天` : ''
  if (item.allDayDate && item.allDayEndDate)
    return `${item.allDayDate.replace(/-/g, '/')}–${item.allDayEndDate.replace(/-/g, '/')}${late}`
  if (item.startAtUtcMs != null && item.dueAtUtcMs != null) {
    const start = localTime(item.startAtUtcMs)
    const end = localTime(item.dueAtUtcMs)
    return start.date === end.date
      ? `${start.date.replace(/-/g, '/')} ${start.time}–${end.time}${late}`
      : `${start.date.replace(/-/g, '/')} ${start.time}–${end.date.replace(/-/g, '/')} ${end.time}${late}`
  }
  const ms = item.dueAtUtcMs ?? (item.allDayDate ? null : item.startAtUtcMs)
  const time = ms == null ? '' : ` ${localTime(ms).time}`
  return taskDay(item).replace(/-/g, '/') + time + late
})
const reminderHint = computed(() => task.value?.reminders?.map(item => {
  const { date, time } = localTime(item.triggerAtUtcMs)
  return `${date} ${time}`
}).join('\n'))
const formatIcons = ['heading', 'bold', 'italic', 'strike', 'bullets', 'numbers', 'quote', 'code'] as const
const formats = [
  ['标题', '## ', ''], ['加粗', '**', '**'], ['斜体', '*', '*'], ['删除线', '~~', '~~'],
  ['无序列表', '- ', ''], ['有序列表', '1. ', ''], ['引用', '> ', ''], ['代码', '`', '`'],
]
let timer = 0
let infoTicket = 0

function timestamp(ms: number) {
  const { date } = localTime(ms)
  const time = new Intl.DateTimeFormat('zh-CN', {
    timeZone: 'Asia/Shanghai', hour: '2-digit', minute: '2-digit', second: '2-digit', hour12: false,
  }).format(ms)
  return `${date} ${time.replace(/^24:/, '00:')}`
}

function displayDate(ms?: number | null) {
  if (ms == null) return '—'
  const [year, month, day] = localTime(ms).date.split('-').map(Number)
  return `${year}年${month}月${day}日`
}

async function infoToggled(open: boolean) {
  const ticket = ++infoTicket
  infoStats.value = undefined
  infoFailed.value = false
  const edit = store.draft
  const current = task.value
  if (!open || !edit || !current) return
  const stats = await store.measureText(edit.title, edit.body, (current.checklist || []).map(item => item.text))
  if (ticket !== infoTicket) return
  if (stats) infoStats.value = stats
  else infoFailed.value = true
}

async function editTags() {
  if (task.value) emit('editTags', task.value)
}

function format(index: number) {
  const field = body.value
  const edit = store.draft
  if (!field || !edit || readonly.value || store.composing) return
  const [, before, after] = formats[index]
  const { selectionStart, selectionEnd } = field
  const text = field.value.slice(selectionStart, selectionEnd)
  const value = after ? before + text + after : text.split('\n').map(line => before + line).join('\n')
  field.setRangeText(value, selectionStart, selectionEnd, 'end')
  edit.body = field.value
  field.focus()
  field.setSelectionRange(selectionStart + before.length, selectionStart + value.length - after.length)
  input()
}

function scheduleSave() {
  window.clearTimeout(timer)
  if (store.composing || store.conflict || store.expired) return
  timer = window.setTimeout(() => void store.flush(), 800)
}

function input() {
  store.saveError = ''
  scheduleSave()
}

function endComposition() {
  store.composing = false
  scheduleSave()
}

function titleEnter(event: KeyboardEvent) {
  if (event.isComposing || event.keyCode === 229) return
  event.preventDefault()
  body.value?.focus()
}

watch(() => store.detailInputs.check, value => { if (value) addingCheck.value = true })
watch(() => store.detailInputs.child, value => { if (value) addingChild.value = true })
watch(() => store.writing, async (now, previous) => {
  if (!now && previous === 'edit') {
    await nextTick()
    if (store.dirty && !store.saveError) scheduleSave()
  }
})
onUnmounted(() => window.clearTimeout(timer))

async function reload() {
  if (!window.confirm('重新加载将放弃此处未保存的修改。要继续吗？')) return
  window.clearTimeout(timer)
  reloading.value = true
  await store.reloadDraft()
  reloading.value = false
}

async function submitChild() {
  const title = store.detailInputs.child.trim()
  if (!task.value || !title) return
  if (await store.add(title, undefined, task.value.id)) {
    store.detailInputs.child = ''
    addingChild.value = false
  }
}

function cancelChild() {
  addingChild.value = false
  store.detailInputs.child = ''
  body.value?.focus()
}

function toggleChild() {
  addingChild.value = !addingChild.value
  if (addingChild.value) nextTick(() => document.getElementById('child-title')?.focus())
}

function toggleDeleted() {
  const item = task.value
  if (!item || (!item.deleted && !window.confirm('将此项移到回收站？'))) return
  void store.change(item, { deleted: !item.deleted })
}

async function deleteForever() {
  const item = task.value
  if (!item?.deleted || !window.confirm('永久删除后无法恢复，其子任务也会一并删除。是否继续？')) return
  await store.removePermanently(item)
}

function changeSection(event: Event) {
  if (!task.value) return
  const sectionId = (event.target as HTMLSelectElement).value
  void store.change(task.value, { sectionId: sectionId || null })
}

async function moveList(listId: string) {
  if (!task.value || disabled.value || task.value.listId === listId) return
  if (await store.change(task.value, { listId })) listQuery.value = ''
}

function moveFirst() {
  const target = listTargets.value.find(list => list.id !== task.value?.listId)
  if (target) void moveList(target.id)
}
</script>

<template>
  <aside class="detail" :class="{ embedded: props.embedded }" aria-label="任务详情">
    <template v-if="store.draft && task">
      <header class="detail-header">
        <button class="icon-button close-detail" aria-label="关闭详情" v-tooltip="'关闭详情 (Esc)'" @click="props.embedded ? emit('back') : store.select()"><Icon name="close" /></button>
        <TaskCheck :task="task" />
        <button v-if="task.kind !== 'note' && !task.deleted" class="text-icon schedule" v-tooltip="'设置日期、时间与提醒'" :aria-label="`日期与提醒：${dateChip}`"
                :class="{ overdue: delayDays || (store.isActive(task) && task.dueAtUtcMs && task.dueAtUtcMs < Date.now()) }"
                :disabled="disabled" @click="schedule?.open(task)">
          <Icon name="calendar" :size="16" /><span class="ellipsis">{{ dateChip }}</span>
        </button>
        <button v-if="task.reminders?.length" class="icon-button detail-bell" v-tooltip="reminderHint" aria-label="查看提醒"
                :disabled="disabled || task.deleted" @click="schedule?.open(task, '', '提醒')"><Icon name="bell" :size="14" /></button>
        <span class="spacer"></span>
        <Popup v-if="task.kind !== 'note' && !task.deleted && !archived" class="priority-menu" :class="`priority-${task.priority || 0}`"
               icon="flag" label="优先级" :size="16" :priority="task.priority || 0">
          <button v-for="(label, value) in ['无', '低', '中', '高']" :key="label" :disabled="disabled"
                  :class="`priority-${value}`" :aria-pressed="(task.priority || 0) === value"
                  @click="store.change(task, { priority: value })">
            <Icon name="flag" :size="18" :priority="value" />{{ label }}优先级<span class="spacer"></span>
            <Icon v-if="(task.priority || 0) === value" name="check" :size="16" class="accent" />
          </button>
        </Popup>
        <Popup icon="info" label="信息" :size="16" @toggle="infoToggled">
          <dl class="task-info">
            <dt>所属清单</dt><dd>{{ store.lists.get(task.listId)?.name || '收集箱' }}</dd>
            <dt>字数</dt><dd v-tooltip="'标题、正文与检查项中的中文字符及英文单词，不计格式标记与标点'">{{ infoStats?.words ?? (infoFailed ? '—' : '…') }}</dd>
            <dt>字符数</dt><dd v-tooltip="'标题、正文与检查项中的字符，含空格和标点，不含换行与格式标记'">{{ infoStats?.characters ?? (infoFailed ? '—' : '…') }}</dd>
            <dt>创建于</dt><dd v-tooltip="task.createdAtUtcMs ? timestamp(task.createdAtUtcMs) : undefined">{{ displayDate(task.createdAtUtcMs) }}</dd>
            <dt>修改于</dt><dd v-tooltip="task.updatedAtUtcMs ? timestamp(task.updatedAtUtcMs) : undefined">{{ displayDate(task.updatedAtUtcMs) }}</dd>
            <template v-if="task.completedAtUtcMs"><dt>完成时间</dt><dd>{{ timestamp(task.completedAtUtcMs) }}</dd></template>
          </dl>
        </Popup>
      </header>
      <div v-if="store.conflict || store.saveError || (store.dirty && store.loadError)" class="draft-alert" role="alert">
        <p v-if="store.conflict">此任务已在别处更改，草稿仍在下方。请先复制要保留的内容，再重新加载。</p>
        <p v-else>{{ store.saveError || store.loadError }}</p>
        <details v-if="store.conflict && store.current">
          <summary>查看最新内容</summary>
          <strong>{{ store.current.title }}</strong><p class="preserve">{{ store.current.body }}</p>
        </details>
        <button class="text-action" :disabled="!!store.writing || reloading || store.expired" @click="reload">放弃草稿并重新加载</button>
      </div>
      <div class="detail-scroll">
        <button v-if="parent" class="text-icon parent" @click="store.select(parent.id)"><span class="ellipsis">{{ parent.title }}</span><Icon name="right" :size="14" /></button>
        <div class="editor" @compositionstart="store.composing = true" @compositionend="endComposition" @input="input">
          <input v-model="store.draft.title" class="title-input" type="text" aria-label="标题" placeholder="标题" maxlength="500"
                 autocomplete="off" :readonly="readonly" @keydown.enter="titleEnter">
          <label class="growing body-input">
            <span aria-hidden="true">{{ store.draft.body }} </span>
            <textarea ref="body" v-model="store.draft.body" rows="3" aria-label="说明" placeholder="记录内容…" :readonly="readonly"
                      @keydown.ctrl.b.prevent="format(1)" @keydown.ctrl.i.prevent="format(2)" @keydown.ctrl.shift.x.prevent="format(3)"></textarea>
          </label>
        </div>
        <section class="attachments" aria-label="附件">
          <div class="attachment-heading">
            <Icon name="attachment" :size="16" /><span>附件</span><small v-if="task.attachments?.length">{{ task.attachments.length }}</small>
            <span class="spacer"></span>
            <button v-if="!task.deleted && !archived" class="text-action" :disabled="disabled" @click="chooseAttachments">添加附件</button>
            <input ref="fileInput" class="attachment-input" type="file" multiple tabindex="-1" aria-hidden="true" @change="addAttachments">
          </div>
          <p v-if="!task.attachments?.length" class="attachment-empty">可将操作系统中的文件拖到当前任务，单文件不超过 2 MiB。</p>
          <ul v-else class="attachment-list">
            <li v-for="item in task.attachments" :key="item.id">
              <button class="attachment-open" :disabled="!!store.writing || store.expired"
                      v-tooltip="'使用系统默认程序打开'" :aria-label="`打开附件：${item.originalName}`"
                      @click="store.openAttachment(item)">
                <Icon name="attachment" :size="17" />
                <span class="ellipsis">{{ item.originalName }}</span>
                <small>{{ attachmentSize(item.size) }}</small>
              </button>
              <small v-if="attachmentState(item)" class="attachment-state" role="status">{{ attachmentState(item) }}</small>
            </li>
          </ul>
        </section>
        <ul v-if="task.checklist?.length" class="children checks" aria-label="检查项">
          <li v-for="item in task.checklist" :key="item.id">
            <button class="check-button" role="checkbox" :aria-checked="item.done" :aria-label="item.text"
                    :disabled="disabled || task.deleted" @click="store.change(task, { checklist: { id: item.id, done: !item.done } })">
              <Icon :name="item.done ? 'completed' : 'checkbox'" :size="17" />
            </button>
            <input v-if="editingCheck === item.id" v-model="checkEdit" class="check-edit" aria-label="编辑检查项"
                   maxlength="32767" @keydown.enter.prevent="saveCheckEdit" @keydown.esc.stop="cancelCheckEdit" @blur="saveCheckEdit">
            <span v-else class="check-text" tabindex="0" v-tooltip="'双击或按 F2 编辑；Delete 删除'"
                  @dblclick="editCheck(item)" @keydown.f2.prevent="editCheck(item)" @keydown.delete.prevent="removeCheck(item)">{{ item.text }}</span>
            <button v-if="!task.deleted && !archived" class="icon-button" v-tooltip="'删除检查项'" :aria-label="`删除检查项：${item.text}`"
                    :disabled="disabled" @click="removeCheck(item)"><Icon name="close" :size="15" /></button>
          </li>
        </ul>
        <p v-if="checkEditError" class="error check-edit-error" role="alert">{{ checkEditError }}</p>
        <form v-if="addingCheck && !task.deleted && !archived" class="child-input" @submit.prevent="submitCheck">
          <input ref="checkInput" v-model="store.detailInputs.check" aria-label="检查项内容" placeholder="添加检查项，回车继续" :readonly="readonly"
                 autocomplete="off" @keydown.esc.stop="cancelCheck">
          <button class="text-action" :disabled="disabled">添加</button>
        </form>
        <div v-if="task.tags?.length" class="tags"><span v-for="tag in task.tags" :key="tag">#{{ tag }}</span></div>
        <ul v-if="children.length" class="children">
          <li v-for="child in children" :key="child.id">
            <TaskCheck :task="child" /><button class="ellipsis" @click="store.select(child.id)">{{ child.title }}</button>
          </li>
        </ul>
        <form v-if="addingChild" class="child-input" @submit.prevent="submitChild">
          <input id="child-title" v-model="store.detailInputs.child" aria-label="子任务标题" placeholder="子任务标题" autocomplete="off"
                 @keydown.esc.stop="cancelChild">
          <button class="text-action" :disabled="disabled || !store.detailInputs.child.trim()">添加</button>
        </form>
        <p v-if="store.commandError" class="error overlay-error" role="alert">{{ store.commandError }}</p>
      </div>
      <footer class="detail-footer">
        <select v-if="sections.length" class="section-assignment" :value="task.sectionId || ''" aria-label="所属分区"
                :disabled="disabled || task.deleted" @change="changeSection">
          <option value="">未分区</option>
          <option v-for="section in sections" :key="section.id" :value="section.id">{{ section.name }}</option>
        </select>
        <Popup v-if="!task.deleted && !archived" class="text-icon list-name" label="移动到清单"
               :icon="task.listId === store.data.inboxId ? 'inbox' : task.kind === 'note' ? 'noteList' : 'list'" :size="16"
               :text="store.lists.get(task.listId)?.name || '收集箱'">
          <input v-model="listQuery" aria-label="搜索目标清单" placeholder="搜索清单" @keydown.enter.prevent="moveFirst">
          <button v-for="list in listTargets" :key="list.id" :disabled="list.id === task.listId" @click="moveList(list.id)">
            <Icon :name="list.id === store.data.inboxId ? 'inbox' : 'list'" :size="16" />
            <span class="ellipsis">{{ list.name }}</span>
            <small v-if="folderName(list.folderId)" class="list-folder">{{ folderName(list.folderId) }}</small>
          </button>
          <small v-if="!listTargets.length">没有匹配的清单</small>
        </Popup>
        <span v-else class="text-icon list-name"><Icon :name="task.listId === store.data.inboxId ? 'inbox' : task.kind === 'note' ? 'noteList' : 'list'" :size="16" /><span class="ellipsis">{{ store.lists.get(task.listId)?.name || '收集箱' }}</span></span>
        <span class="spacer"></span>
        <small v-if="store.writing === 'edit'" role="status">正在保存…</small>
        <button v-else-if="store.dirty && !store.conflict" class="text-action" :disabled="disabled" v-tooltip="'保存 (Ctrl+S)'" @click="store.flush()">保存</button>
        <Popup v-if="!task.deleted && !archived" icon="format" label="文本格式" :size="16">
          <button v-for="([label], index) in formats" :key="label" :disabled="readonly" @click="format(index)">
            <Icon :name="formatIcons[index]" :size="16" />{{ label }}
          </button>
        </Popup>
        <Popup icon="more" label="详情更多操作" :size="18">
          <template v-if="!task.deleted && !archived">
            <button v-if="store.isActive(task)" :aria-expanded="addingChild" :disabled="disabled" @click="toggleChild"><Icon name="subtask" :size="18" />添加子任务</button>
            <button :disabled="disabled" @click="startCheck"><Icon name="checklist" :size="18" />添加检查项</button>
            <button v-if="task.kind !== 'note' && !task.completed" :disabled="disabled"
                    @click="store.change(task, { abandoned: task.status !== 'abandoned' })">
              <Icon :name="task.status === 'abandoned' ? 'restore' : 'abandoned'" :size="18" />{{ task.status === 'abandoned' ? '恢复为待办' : '放弃任务' }}
            </button>
            <button :disabled="disabled" @click="editTags"><Icon name="tag" :size="18" />编辑标签</button>
            <button :aria-pressed="task.starred" :disabled="disabled" @click="store.change(task, { starred: !task.starred })">
              <Icon :name="task.starred ? 'unpin' : 'star'" :size="18" />{{ task.starred ? '取消置顶' : '置顶' }}
            </button>
            <button v-if="store.isActive(task)" :aria-pressed="task.desktopOpen" :disabled="disabled" @click="store.change(task, { desktopOpen: !task.desktopOpen })">
              <Icon name="desktop" :size="18" />{{ task.desktopOpen ? '从桌面移除便签' : '贴到桌面' }}
            </button>
          </template>
          <button :disabled="!!store.writing || store.conflict || store.expired" @click="toggleDeleted">
            <Icon :name="task.deleted ? 'restore' : 'trash'" :size="18" />{{ task.deleted ? '恢复' : '移到回收站' }}
          </button>
          <button v-if="task.deleted" class="danger-action" :disabled="!!store.writing || store.expired" @click="deleteForever">
            <Icon name="trash" :size="18" />永久删除
          </button>
        </Popup>
      </footer>
      <ScheduleDialog ref="schedule" />
    </template>
  </aside>
</template>
