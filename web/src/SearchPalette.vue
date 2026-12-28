<script setup lang="ts">
import { computed, nextTick, onMounted, onUnmounted, ref, watch } from 'vue'
import { useTasks } from './tasks.ts'
import {
  dateLabel, emptySearchFilters, hasSearchCriteria, matchesSearch, searchReason,
  type Scope, type SearchFilters,
} from './views.ts'
import type { Task } from './api.ts'
import { matchesFilter, type SavedFilter } from './filters.ts'
import Icon from './Icon.vue'
import SearchFiltersEditor from './SearchFilters.vue'
import DetailPane from './DetailPane.vue'

const emit = defineEmits<{
  close: []
  full: [query: string, filters: SearchFilters]
  navigate: [scope: Scope]
  editTags: [task: Task]
  newFilter: []
  editFilter: [filter: SavedFilter]
}>()
const store = useTasks()
type Tab = 'tasks' | 'tags' | 'lists' | 'filters'
const tabs: [Tab, string][] = [['tasks', '任务'], ['tags', '标签'], ['lists', '清单'], ['filters', '过滤器']]
const tab = ref<Tab>('tasks')
const query = ref(store.query)
const filters = ref<SearchFilters>({ ...store.searchFilters })
const savedFilter = ref<SavedFilter>()
const active = ref(0)
const detailOpen = ref(false)
const input = ref<HTMLInputElement>()
const dialog = ref<HTMLDialogElement>()
let previous: HTMLElement | null = null
let pressedOutside = false

const hasCriteria = computed(() => !!savedFilter.value || hasSearchCriteria(query.value, filters.value))
const allResults = computed(() => {
  if (savedFilter.value) {
    const spec = savedFilter.value.spec
    return store.data.tasks.filter(task => {
      if (task.deleted || store.lists.get(task.listId)?.archived || !matchesFilter(task, spec, store.lists, store.today)) return false
      return !hasSearchCriteria(query.value, filters.value) || matchesSearch(task, store.lists, store.today, query.value, filters.value)
    })
  }
  return hasSearchCriteria(query.value, filters.value)
    ? store.data.tasks.filter(task => matchesSearch(task, store.lists, store.today, query.value, filters.value)) : []
})
const results = computed(() => allResults.value.slice(0, 50))
const selected = computed(() => results.value[Math.min(active.value, Math.max(0, results.value.length - 1))])
const availableTasks = computed(() => store.data.tasks.filter(task =>
  !task.deleted && !store.lists.get(task.listId)?.archived))
const tags = computed(() => {
  const counts = new Map<string, number>()
  for (const task of availableTasks.value) for (const tag of task.tags || []) counts.set(tag, (counts.get(tag) || 0) + 1)
  const needle = query.value.trim().toLowerCase()
  return [...counts].filter(([name]) => !needle || name.toLowerCase().includes(needle))
    .sort(([a], [b]) => a.localeCompare(b, 'zh-CN'))
})
const lists = computed(() => store.searchListTargets(query.value))
const showTaskResults = computed(() => tab.value === 'tasks' || tab.value === 'filters')

watch(query, () => { active.value = 0 })
watch(() => filters.value, () => { active.value = 0 }, { deep: true })
watch(savedFilter, () => { active.value = 0 })
watch(() => store.data.filters, filters => {
  if (savedFilter.value) savedFilter.value = filters.find(filter => filter.id === savedFilter.value?.id)
})
watch(tab, () => { active.value = 0 })
watch(() => results.value.length, () => { active.value = 0 })

async function scrollActive() {
  await nextTick()
  document.getElementById(`palette-${selected.value?.id}`)?.scrollIntoView({ block: 'nearest' })
}

function navigateResults(key: string) {
  if (!showTaskResults.value || !results.value.length) return
  if (key === 'Home') active.value = 0
  else if (key === 'End') active.value = results.value.length - 1
  else if (key === 'ArrowUp') active.value = (active.value - 1 + results.value.length) % results.value.length
  else active.value = (active.value + 1) % results.value.length
  void scrollActive()
}

function close() {
  if (dialog.value?.open) dialog.value.close()
}

async function openTask(id?: string) {
  const target = id || selected.value?.id
  if (!target || !await store.select(target)) return
  detailOpen.value = true
}

async function backToResults() {
  detailOpen.value = false
  await store.select()
  await nextTick()
  input.value?.focus()
}

function enter(event: KeyboardEvent) {
  if (detailOpen.value || event.isComposing || (event.target instanceof Element && event.target.closest('button'))) return
  if (showTaskResults.value) {
    event.preventDefault()
    void openTask()
  }
}

function keydown(event: KeyboardEvent) {
  if (detailOpen.value || event.target instanceof HTMLInputElement || event.target instanceof HTMLTextAreaElement ||
      event.target instanceof HTMLSelectElement) return
  if (['Home', 'End', 'ArrowUp', 'ArrowDown'].includes(event.key)) {
    event.preventDefault()
    navigateResults(event.key)
  }
}

function chooseTag(tag: string) {
  filters.value = { ...emptySearchFilters(), tag }
  tab.value = 'tasks'
  void nextTick(() => input.value?.focus())
}

function chooseList(id: string) {
  emit('navigate', `list:${id}`)
  close()
}

function outside(event: MouseEvent) {
  const box = dialog.value?.getBoundingClientRect()
  return !!box && (event.clientX < box.left || event.clientX > box.right || event.clientY < box.top || event.clientY > box.bottom)
}

function backdropClick(event: MouseEvent) {
  const pressed = pressedOutside
  pressedOutside = false
  if (pressed && outside(event)) close()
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
    <dialog ref="dialog" class="search-palette" :class="{ 'has-detail': detailOpen, 'detail-host': detailOpen }" aria-label="搜索"
            @cancel.prevent="close" @close="emit('close')" @mousedown.self="pressedOutside = outside($event)"
            @click.self="backdropClick" @keydown="keydown" @keydown.enter="enter">
      <DetailPane v-if="detailOpen" embedded @back="backToResults" @navigate="openTask" @open-subtask="openTask" @edit-tags="task => emit('editTags', task)" />
      <template v-else>
        <div class="palette-input-wrap">
          <Icon name="search" :size="19" />
          <input ref="input" v-model="query" role="combobox" aria-label="搜索关键词" placeholder="搜索任务、笔记、标签或清单"
                 aria-autocomplete="list" aria-expanded="true" aria-controls="palette-results"
                 :aria-activedescendant="selected && showTaskResults ? `palette-${selected.id}` : undefined" autocomplete="off">
          <button class="icon-button" aria-label="关闭搜索" @click="close"><Icon name="close" :size="16" /></button>
        </div>
        <div class="search-tabs" role="tablist" aria-label="搜索类别">
          <button v-for="[key, label] in tabs" :key="key" role="tab" :aria-selected="tab === key" :class="{ active: tab === key }"
                  @click="tab = key">{{ label }}</button>
        </div>
        <div v-if="tab === 'filters'" class="saved-filter-presets">
          <div class="saved-filter-heading"><strong>已保存的过滤器</strong><button class="text-action" @click="emit('newFilter')">新建</button></div>
          <div v-if="!store.data.filters.length" class="saved-filter-empty">保存后可在搜索和日历中重复使用</div>
          <div v-for="filter in store.data.filters" :key="filter.id" class="saved-filter-item">
            <button :aria-pressed="savedFilter?.id === filter.id" @click="savedFilter = savedFilter?.id === filter.id ? undefined : filter">
              <Icon name="search" :size="15" /><span class="ellipsis">{{ filter.name }}</span><small>{{ filter.spec.mode === 'advanced' ? '高级' : '普通' }}</small>
            </button>
            <button class="icon-button" :aria-label="`编辑过滤器：${filter.name}`" @click="emit('editFilter', filter)"><Icon name="edit" :size="14" /></button>
          </div>
        </div>
        <SearchFiltersEditor v-if="tab === 'filters'" v-model="filters" :lists="store.data.lists.filter(list => !list.archived)" :tasks="availableTasks" />
        <div v-if="showTaskResults" class="palette-result-area">
          <div v-if="!hasCriteria" class="palette-empty" role="status">输入关键词或选择筛选条件</div>
          <div v-else-if="!results.length" class="palette-empty" role="status">没有找到匹配的任务或笔记</div>
          <ul v-else id="palette-results" role="listbox" aria-label="搜索结果">
            <li v-for="(task, index) in results" :id="`palette-${task.id}`" :key="task.id" role="option" :aria-selected="index === active">
              <button :class="{ active: index === active }" @mouseenter="active = index" @click="openTask(task.id)">
                <Icon :name="task.kind === 'note' ? 'note' : task.completed ? 'completed' : 'checkbox'" :size="17" />
                <span class="palette-result-copy">
                  <span class="ellipsis">{{ task.title }}</span>
                  <small v-if="searchReason(task, query)">命中：{{ searchReason(task, query) }}</small>
                </span>
                <span class="palette-result-meta">
                  <small v-if="dateLabel(task, store.today)">{{ dateLabel(task, store.today) }}</small>
                  <small>{{ store.lists.get(task.listId)?.name || '收集箱' }}</small>
                </span>
              </button>
            </li>
          </ul>
        </div>
        <div v-else-if="tab === 'tags'" class="palette-result-area">
          <div v-if="!tags.length" class="palette-empty" role="status">{{ query.trim() ? '没有找到匹配的标签' : '暂无标签' }}</div>
          <ul v-else class="palette-choice-list" aria-label="标签结果">
            <li v-for="[name, count] in tags" :key="name">
              <button @click="chooseTag(name)"><Icon name="tag" :size="17" /><span class="ellipsis">#{{ name }}</span><small>{{ count }} 项</small><Icon name="right" :size="13" /></button>
            </li>
          </ul>
        </div>
        <div v-else class="palette-result-area">
          <div v-if="!lists.length" class="palette-empty" role="status">{{ query.trim() ? '没有找到匹配的清单' : '暂无清单' }}</div>
          <ul v-else class="palette-choice-list" aria-label="清单结果">
            <li v-for="list in lists" :key="list.id">
              <button @click="chooseList(list.id)"><Icon :name="list.id === store.data.inboxId ? 'inbox' : 'list'" :size="17" />
                <span class="ellipsis">{{ list.name }}</span><small>{{ store.counts.get(`list:${list.id}`) || 0 }} 项</small><Icon name="right" :size="13" /></button>
            </li>
          </ul>
        </div>
        <footer>
          <small v-if="showTaskResults && hasCriteria">显示前 {{ results.length }} 项，共 {{ allResults.length }} 项 · ↑↓ 选择 · Enter 查看详情</small>
          <small v-else>选择页签开始搜索</small>
          <button v-if="!savedFilter" type="button" class="text-action" @click="emit('full', query, filters)">完整搜索</button>
        </footer>
      </template>
    </dialog>
  </Teleport>
</template>

<style scoped>
.search-palette {
  position: fixed;
  top: 120px;
  left: 50%;
  flex-direction: column;
  width: 560px;
  max-width: calc(100vw - 32px);
  max-height: calc(100vh - 150px);
  margin: 0;
  padding: 0;
  overflow: hidden;
  border: 0;
  border-radius: 12px;
  background: var(--surface);
  box-shadow: var(--shadow);
  transform: translateX(-50%);
}
.search-palette[open] { display: flex; }
.search-palette.has-detail { width: 720px; height: 620px; max-height: calc(100vh - 48px); top: 24px; }
.search-palette::backdrop { background: var(--dim); }
.palette-input-wrap { display: flex; flex: none; align-items: center; height: 60px; margin: 0 20px; border-bottom: 1px solid var(--hairline); }
.palette-input-wrap > .icon { flex: none; margin-right: 10px; color: var(--muted); }
.palette-input-wrap input { flex: 1; width: 0; height: 42px; outline: 0; }
.palette-input-wrap .icon-button { flex: none; width: 28px; height: 28px; }
.search-tabs { display: flex; flex: none; align-items: center; height: 44px; margin: 0 20px; border-bottom: 1px solid var(--line); }
.search-tabs button { position: relative; flex: 1; height: 44px; text-align: center; color: var(--muted); }
.search-tabs button.active { color: var(--accent); box-shadow: inset 0 -2px 0 var(--accent); }
.palette-result-area { flex: 1; min-height: 120px; overflow-y: auto; padding: 6px; }
.palette-result-area ul { margin: 0; }
li button { display: flex; align-items: center; width: 100%; min-height: 48px; padding: 6px 10px; border-radius: 7px; }
li button.active, li button:hover { background: var(--selected); }
li button > .icon { flex: none; margin-right: 10px; color: var(--muted); }
.palette-result-copy { flex: 1; min-width: 0; }
.palette-result-copy > span { display: block; }
.palette-result-copy small { display: block; margin-top: 2px; color: var(--muted); }
.palette-result-meta { display: flex; flex: none; flex-direction: column; align-items: flex-end; max-width: 145px; margin-left: 12px; color: var(--muted); }
.palette-result-meta small { max-width: 145px; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.palette-choice-list li button { min-height: 42px; }
.palette-choice-list li button > span { flex: 1; min-width: 0; }
.palette-choice-list li button > small { margin-left: 10px; color: var(--muted); }
.palette-choice-list li button > .icon:last-child { margin-right: 0; margin-left: 8px; }
.palette-empty { padding: 48px 20px; color: var(--muted); text-align: center; }
.saved-filter-presets { flex: none; max-height: 158px; padding: 6px 20px; overflow-y: auto; border-bottom: 1px solid var(--hairline); }
.saved-filter-heading { display: flex; align-items: center; justify-content: space-between; min-height: 28px; }
.saved-filter-heading strong { font-size: 12px; }
.saved-filter-empty { padding: 6px 0; color: var(--muted); font-size: 12px; }
.saved-filter-item { display: flex; align-items: center; }
.saved-filter-item > button:first-child { flex: 1; min-width: 0; min-height: 34px; }
.saved-filter-item > button:first-child > span { flex: 1; min-width: 0; }
.saved-filter-item > button:first-child > small { margin-left: 8px; }
.saved-filter-item > .icon-button { width: 28px; height: 28px; }
.saved-filter-item button[aria-pressed='true'] { background: var(--selected); }
footer { display: flex; flex: none; align-items: center; justify-content: space-between; min-height: 44px; padding: 8px 12px 8px 20px; border-top: 1px solid var(--hairline); }
footer small { color: var(--muted); font-size: 12px; }
footer .text-action { flex: none; margin-left: 12px; }
@media (max-width: 560px) {
  .search-palette { top: 48px; max-height: calc(100vh - 64px); }
  .palette-input-wrap, .search-tabs { margin-right: 10px; margin-left: 10px; }
  .palette-result-meta { display: none; }
  footer > small { display: none; }
  footer { justify-content: flex-end; }
}
</style>
