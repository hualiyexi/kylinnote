<script setup lang="ts">
import { computed, nextTick, ref } from 'vue'
import { useTasks } from './tasks.ts'
import {
  emptyFilterSpec, matchesFilter, validateFilterSpec,
  type AdvancedFilterSpec, type FilterMode, type FilterSpec, type NormalFilterSpec, type SavedFilter,
} from './filters.ts'
import FilterGroupEditor from './FilterGroupEditor.vue'
import Icon from './Icon.vue'

const emit = defineEmits<{ saved: [filter: SavedFilter]; closed: [] }>()
const store = useTasks()
const dialog = ref<HTMLDialogElement>()
const source = ref<SavedFilter>()
const name = ref('')
const mode = ref<FilterMode>('normal')
const normal = ref<NormalFilterSpec>(emptyFilterSpec('normal') as NormalFilterSpec)
const advanced = ref<AdvancedFilterSpec>(emptyFilterSpec('advanced') as AdvancedFilterSpec)
const message = ref('')
const availableLists = computed(() => store.data.lists.filter(list => !list.archived))
const baseTasks = computed(() => store.data.tasks.filter(task => !task.deleted && !store.lists.get(task.listId)?.archived))
const tags = computed(() => Array.from(new Set(baseTasks.value.flatMap(task => task.tags || []))).sort((a, b) => a.localeCompare(b, 'zh-CN')))
const currentSpec = computed<FilterSpec>(() => mode.value === 'normal' ? normal.value : advanced.value)
const validation = computed(() => validateFilterSpec(currentSpec.value))
const preview = computed(() => {
  const parsed = validateFilterSpec(currentSpec.value)
  return parsed.ok ? baseTasks.value.filter(task => matchesFilter(task, parsed.spec, store.lists, store.today)) : []
})
const priorityNames = ['无优先级', '低优先级', '中优先级', '高优先级']

function copySpec(spec: FilterSpec): FilterSpec {
  return JSON.parse(JSON.stringify(spec)) as FilterSpec
}

async function open(filter?: SavedFilter) {
  source.value = filter
  name.value = filter?.name || ''
  mode.value = filter?.spec.mode || 'normal'
  normal.value = filter?.spec.mode === 'normal' ? copySpec(filter.spec) as NormalFilterSpec : emptyFilterSpec('normal') as NormalFilterSpec
  advanced.value = filter?.spec.mode === 'advanced' ? copySpec(filter.spec) as AdvancedFilterSpec : emptyFilterSpec('advanced') as AdvancedFilterSpec
  message.value = ''
  store.commandError = ''
  await nextTick()
  dialog.value?.showModal()
}

async function save() {
  const trimmed = name.value.trim()
  if (!trimmed) {
    message.value = '请输入过滤器名称。'
    return
  }
  const parsed = validateFilterSpec(currentSpec.value)
  if (!parsed.ok) {
    message.value = parsed.error
    return
  }
  const saved = await store.saveFilter({ name: trimmed, spec: parsed.spec, filter: source.value })
  if (!saved) return
  dialog.value?.close()
  emit('saved', saved)
}

defineExpose({ open })
</script>

<template>
  <dialog ref="dialog" class="filter-dialog" aria-labelledby="filter-dialog-title" @close="emit('closed')">
    <h2 id="filter-dialog-title">{{ source ? '编辑过滤器' : '新建过滤器' }}</h2>
    <label>名称<input v-model="name" maxlength="64" required aria-label="过滤器名称" placeholder="例如：本周重点工作"></label>
    <div class="filter-mode-tabs" role="tablist" aria-label="过滤器模式">
      <button type="button" role="tab" :aria-selected="mode === 'normal'" @click="mode = 'normal'">普通过滤器</button>
      <button type="button" role="tab" :aria-selected="mode === 'advanced'" @click="mode = 'advanced'">高级过滤器</button>
    </div>
    <div class="filter-editor-body">
      <div v-if="mode === 'normal'" class="normal-filter-fields">
        <label>清单<select v-model="normal.listIds" multiple aria-label="过滤器清单">
          <option v-for="list in availableLists" :key="list.id" :value="list.id">{{ list.name }}</option>
        </select><small>不选择表示全部清单</small></label>
        <label>标签<select v-model="normal.tags" multiple aria-label="过滤器标签">
          <option v-for="tag in tags" :key="tag" :value="tag">#{{ tag }}</option>
        </select><small>选择多个标签时匹配任意一个</small></label>
        <label>日期<select v-model="normal.date" aria-label="过滤器日期">
          <option value="any">全部日期</option><option value="none">无日期</option><option value="today">今天</option>
          <option value="tomorrow">明天</option><option value="week">最近 7 天</option><option value="overdue">已过期</option>
        </select></label>
        <div class="filter-date-fields">
          <label>开始日期<input v-model="normal.startDate" placeholder="YYYY-MM-DD" aria-label="过滤开始日期"></label>
          <label>结束日期<input v-model="normal.endDate" placeholder="YYYY-MM-DD" aria-label="过滤结束日期"></label>
        </div>
        <label>优先级<select v-model="normal.priorities" multiple aria-label="过滤器优先级">
          <option v-for="(label, priority) in priorityNames" :key="priority" :value="priority">{{ label }}</option>
        </select></label>
        <label>类型<select v-model="normal.kinds" multiple aria-label="过滤器类型">
          <option value="task">任务</option><option value="note">笔记</option>
        </select></label>
        <label>状态<select v-model="normal.status" aria-label="过滤器状态">
          <option value="any">全部状态</option><option value="active">进行中</option><option value="completed">已完成</option><option value="abandoned">已放弃</option>
        </select></label>
        <label class="filter-keyword">内容关键词<input v-model="normal.keyword" maxlength="500" aria-label="过滤内容关键词" placeholder="搜索标题、正文、标签和检查项"></label>
      </div>
      <FilterGroupEditor v-else v-model="advanced.root" root :lists="availableLists" :tags="tags" :today="store.today" />
    </div>
    <section class="filter-preview" aria-label="过滤器预览">
      <h3>预览 <small>{{ validation.ok ? `${preview.length} 项` : '条件尚未完整' }}</small></h3>
      <p v-if="!validation.ok" class="error" role="alert">{{ validation.error }}</p>
      <p v-else-if="!preview.length" class="empty-preview">没有匹配的任务或笔记</p>
      <ul v-else>
        <li v-for="task in preview.slice(0, 5)" :key="task.id"><Icon :name="task.kind === 'note' ? 'note' : 'checkbox'" :size="15" />
          <span class="ellipsis">{{ task.title }}</span><small>{{ store.lists.get(task.listId)?.name || '收集箱' }}</small></li>
      </ul>
    </section>
    <p v-if="message || store.commandError" class="error" role="alert">{{ message || store.commandError }}</p>
    <footer><button class="plain" :disabled="!!store.writing" @click="dialog?.close()">取消</button>
      <button class="primary" :disabled="!!store.writing || store.expired || !validation.ok" @click="save">保存过滤器</button></footer>
  </dialog>
</template>

<style scoped>
.filter-dialog { width: 720px; }
.filter-mode-tabs { display: flex; margin-top: 16px; border-bottom: 1px solid var(--line); }
.filter-mode-tabs button { flex: 1; height: 36px; text-align: center; color: var(--muted); }
.filter-mode-tabs button[aria-selected='true'] { color: var(--accent); box-shadow: inset 0 -2px 0 var(--accent); }
.filter-editor-body { max-height: 330px; margin-top: 12px; overflow-y: auto; }
.normal-filter-fields { display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); }
.normal-filter-fields > label, .normal-filter-fields > div { margin-right: 10px; }
.normal-filter-fields select[multiple] { height: 66px; }
.normal-filter-fields small { display: block; }
.filter-date-fields { display: flex; }
.filter-date-fields label { flex: 1; }
.filter-date-fields label + label { margin-left: 8px; }
.filter-keyword { grid-column: 1 / 3; }
.filter-preview { margin-top: 14px; padding: 10px; border-radius: 8px; background: var(--quick); }
.filter-preview h3 { display: flex; justify-content: space-between; margin: 0; font-size: 13px; }
.filter-preview li { display: flex; align-items: center; min-height: 28px; }
.filter-preview li > .icon { margin-right: 6px; color: var(--muted); }
.filter-preview li > span { flex: 1; min-width: 0; }
.filter-preview li > small { margin-left: 8px; }
.empty-preview { padding: 8px 0; color: var(--muted); }
@media (max-width: 620px) {
  .normal-filter-fields { display: block; }
  .filter-keyword { grid-column: auto; }
}
</style>
