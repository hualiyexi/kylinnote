<script setup lang="ts">
import { computed, nextTick, onUnmounted, ref, watch } from 'vue'
import { useTasks } from './tasks.ts'
import { localTime, taskDay } from './views.ts'
import Popup from './Popup.vue'
import Icon from './Icon.vue'
import TaskCheck from './TaskCheck.vue'
import ScheduleDialog from './ScheduleDialog.vue'

const store = useTasks()
const task = computed(() => store.current || store.draft?.base)
const archived = computed(() => task.value && store.lists.get(task.value.listId)?.archived)
const disabled = computed(() => !!store.writing || store.conflict || store.expired || reloading.value || archived.value)
const readonly = computed(() => store.writing === 'command' || task.value?.deleted || store.expired || reloading.value || archived.value)
const children = computed(() => store.data.tasks.filter(item => !item.deleted && item.parentId === task.value?.id))
const parent = computed(() => task.value?.parentId ? store.tasks.get(task.value.parentId) : undefined)
const sections = computed(() => store.data.sections.filter(section => section.listId === task.value?.listId)
  .sort((a, b) => (a.sortOrder || 0) - (b.sortOrder || 0)))
const schedule = ref<InstanceType<typeof ScheduleDialog>>()
const body = ref<HTMLTextAreaElement>()
const reloading = ref(false)
const subtask = ref('')
const addingChild = ref(false)
const checkText = ref('')
const addingCheck = ref(false)
const checkInput = ref<HTMLInputElement>()

async function startCheck() {
  addingCheck.value = true
  await nextTick()
  checkInput.value?.focus()
}

async function submitCheck() {
  const text = checkText.value.trim()
  if (!task.value || !text || disabled.value) return
  if (await store.change(task.value, { checklist: { text } })) {
    checkText.value = ''
    await startCheck()
  }
}
const tagDialog = ref<HTMLDialogElement>()
const tagText = ref('')
const tagVersion = ref('')
const delayDays = computed(() => {
  const item = task.value
  if (!item || !store.isActive(item) || !taskDay(item)) return 0
  return Math.max(0, (Date.parse(store.today) - Date.parse(taskDay(item))) / 86400000)
})
const dateChip = computed(() => {
  const item = task.value
  if (!item || !taskDay(item)) return '设置日期'
  const ms = item.dueAtUtcMs ?? (item.allDayDate ? null : item.startAtUtcMs)
  const time = ms == null ? '' : ` ${localTime(ms).time}`
  const late = delayDays.value ? `，延期${delayDays.value}天` : ''
  return taskDay(item).replace(/-/g, '/') + time + late
})
const reminderHint = computed(() => task.value?.reminders?.map(item => timestamp(item.triggerAtUtcMs)).join('\n'))
const formatIcons = ['heading', 'bold', 'italic', 'strike', 'bullets', 'numbers', 'quote', 'code'] as const
const formats = [
  ['标题', '## ', ''], ['加粗', '**', '**'], ['斜体', '*', '*'], ['删除线', '~~', '~~'],
  ['无序列表', '- ', ''], ['有序列表', '1. ', ''], ['引用', '> ', ''], ['代码', '`', '`'],
]
let timer = 0

function timestamp(ms: number) {
  const { date, time } = localTime(ms)
  return `${date.replace(/-/g, '/')} ${time}`
}

async function editTags() {
  if (!await store.flush() || !task.value) return
  tagVersion.value = task.value.revision
  tagText.value = task.value.tags?.join(', ') || ''
  tagDialog.value?.showModal()
}

async function saveTags() {
  if (!task.value || task.value.revision !== tagVersion.value) return
  const tags = Array.from(new Set(tagText.value.split(/[,，]/).map(tag => tag.trim()).filter(Boolean)))
  if (await store.change(task.value, { tags })) tagDialog.value?.close()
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
  if (!task.value || !subtask.value.trim()) return
  if (await store.add(subtask.value, undefined, task.value.id)) {
    subtask.value = ''
    addingChild.value = false
  }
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

function changeSection(event: Event) {
  if (!task.value) return
  const sectionId = (event.target as HTMLSelectElement).value
  void store.change(task.value, { sectionId: sectionId || null })
}
</script>

<template>
  <aside class="detail" aria-label="任务详情">
    <template v-if="store.draft && task">
      <header class="detail-header">
        <button class="icon-button close-detail" aria-label="关闭详情" title="关闭详情 (Esc)" @click="store.select()"><Icon name="close" /></button>
        <TaskCheck :task="task" />
        <button v-if="task.kind !== 'note' && !task.deleted" class="text-icon schedule" title="设置日期、时间与提醒" aria-label="日期与提醒"
                :class="{ overdue: delayDays || (store.isActive(task) && task.dueAtUtcMs && task.dueAtUtcMs < Date.now()) }"
                :disabled="disabled" @click="schedule?.open(task)">
          <Icon name="calendar" :size="16" /><span class="ellipsis">{{ dateChip }}</span>
        </button>
        <button v-if="task.reminders?.length" class="icon-button detail-bell" :title="reminderHint" aria-label="查看提醒"
                :disabled="disabled || task.deleted" @click="schedule?.open(task, '', '提醒')"><Icon name="bell" :size="14" /></button>
        <span class="spacer"></span>
        <Popup icon="info" label="信息" :size="16">
          <dl class="task-info">
            <dt>所属清单</dt><dd>{{ store.lists.get(task.listId)?.name || '收集箱' }}</dd>
            <template v-if="task.createdAtUtcMs"><dt>创建时间</dt><dd>{{ timestamp(task.createdAtUtcMs) }}</dd></template>
            <template v-if="task.updatedAtUtcMs"><dt>修改时间</dt><dd>{{ timestamp(task.updatedAtUtcMs) }}</dd></template>
            <template v-if="task.completedAtUtcMs"><dt>完成时间</dt><dd>{{ timestamp(task.completedAtUtcMs) }}</dd></template>
            <dt>字数</dt><dd>{{ (store.draft.title + store.draft.body).replace(/\s/g, '').length }}</dd>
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
        <ul v-if="task.checklist?.length" class="children checks" aria-label="检查项">
          <li v-for="item in task.checklist" :key="item.id">
            <button class="check-button" role="checkbox" :aria-checked="item.done" :aria-label="item.text"
                    :disabled="disabled || task.deleted" @click="store.change(task, { checklist: { id: item.id, done: !item.done } })">
              <Icon :name="item.done ? 'completed' : 'checkbox'" :size="17" />
            </button>
            <span>{{ item.text }}</span>
            <button v-if="!task.deleted && !archived" class="icon-button" title="删除检查项" :aria-label="`删除检查项：${item.text}`"
                    :disabled="disabled" @click="store.change(task, { checklist: { id: item.id } })"><Icon name="close" :size="15" /></button>
          </li>
        </ul>
        <form v-if="addingCheck && !task.deleted && !archived" class="child-input" @submit.prevent="submitCheck">
          <input ref="checkInput" v-model="checkText" aria-label="检查项内容" placeholder="添加检查项，回车继续" :readonly="readonly"
                 autocomplete="off" @keydown.esc.stop="addingCheck = false">
          <button class="text-action" :disabled="disabled || !checkText.trim()">添加</button>
        </form>
        <div v-if="task.tags?.length" class="tags"><span v-for="tag in task.tags" :key="tag">#{{ tag }}</span></div>
        <ul v-if="task.reminders?.length" class="reminders">
          <li v-for="reminder in task.reminders" :key="reminder.id">
            <Icon name="bell" :size="16" />{{ localTime(reminder.triggerAtUtcMs).date }} {{ localTime(reminder.triggerAtUtcMs).time }}
            <small v-if="reminder.delivered">已提醒</small>
            <button v-if="store.isActive(task)" class="icon-button" title="删除此提醒" aria-label="删除此提醒" :disabled="disabled"
                    @click="store.change(task, { removeReminder: reminder.id })"><Icon name="close" :size="15" /></button>
          </li>
        </ul>
        <ul v-if="children.length" class="children">
          <li v-for="child in children" :key="child.id">
            <TaskCheck :task="child" /><button class="ellipsis" @click="store.select(child.id)">{{ child.title }}</button>
          </li>
        </ul>
        <form v-if="addingChild" class="child-input" @submit.prevent="submitChild">
          <input id="child-title" v-model="subtask" aria-label="子任务标题" placeholder="子任务标题" autocomplete="off">
          <button class="text-action" :disabled="disabled || !subtask.trim()">添加</button>
        </form>
        <p v-if="store.commandError" class="error overlay-error" role="alert">{{ store.commandError }}</p>
      </div>
      <footer class="detail-footer">
        <select v-if="sections.length" class="section-assignment" :value="task.sectionId || ''" aria-label="所属分区"
                :disabled="disabled || task.deleted" @change="changeSection">
          <option value="">未分区</option>
          <option v-for="section in sections" :key="section.id" :value="section.id">{{ section.name }}</option>
        </select>
        <span class="text-icon list-name"><Icon :name="task.listId === store.data.inboxId ? 'inbox' : task.kind === 'note' ? 'noteList' : 'list'" :size="16" /><span class="ellipsis">{{ store.lists.get(task.listId)?.name || '收集箱' }}</span></span>
        <span class="spacer"></span>
        <small v-if="store.writing === 'edit'" role="status">正在保存…</small>
        <button v-else-if="store.dirty && !store.conflict" class="text-action" :disabled="disabled" title="保存 (Ctrl+S)" @click="store.flush()">保存</button>
        <Popup v-if="!task.deleted && !archived" icon="format" label="文本格式" :size="16">
          <button v-for="([label], index) in formats" :key="label" :disabled="readonly" @click="format(index)">
            <Icon :name="formatIcons[index]" :size="16" />{{ label }}
          </button>
        </Popup>
        <Popup icon="more" label="详情更多操作" :size="18">
          <template v-if="!task.deleted && !archived">
            <div v-if="task.kind !== 'note'" class="priorities">
              <small>优先级</small>
              <button v-for="(label, value) in ['无', '低', '中', '高']" :key="label" :disabled="disabled"
                      :class="`priority-${value}`" :aria-pressed="(task.priority || 0) === value"
                      :title="`${label}优先级`" :aria-label="`${label}优先级`" @click="store.change(task, { priority: value })">
                <Icon name="flag" :size="18" :priority="value" />
              </button>
            </div>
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
        </Popup>
      </footer>
      <dialog ref="tagDialog" aria-labelledby="tags-title">
        <form @submit.prevent="saveTags">
          <h2 id="tags-title">编辑标签</h2>
          <label>标签，用逗号分隔<input v-model="tagText" type="text" placeholder="工作，本周" autofocus></label>
          <p v-if="tagVersion !== task.revision" role="alert" class="error">任务已在别处更改，请重新打开标签编辑器。</p>
          <p v-else-if="store.commandError" role="alert" class="error">{{ store.commandError }}</p>
          <footer>
            <button class="plain" type="button" @click="tagDialog?.close()">取消</button>
            <button class="primary" :disabled="disabled || tagVersion !== task.revision">保存</button>
          </footer>
        </form>
      </dialog>
      <ScheduleDialog ref="schedule" />
    </template>
  </aside>
</template>
