<script setup lang="ts">
import { computed } from 'vue'
import type { Task, TaskList } from './api.ts'
import { emptySearchFilters, type SearchFilters } from './views.ts'

const props = defineProps<{ lists: TaskList[]; tasks: Task[] }>()
const filters = defineModel<SearchFilters>({ required: true })
const tags = computed(() => Array.from(new Set(props.tasks.filter(task => {
  const list = props.lists.find(item => item.id === task.listId)
  return !task.deleted && !list?.archived
}).flatMap(task => task.tags || [])))
  .sort((a, b) => a.localeCompare(b, 'zh-CN')))
const active = computed(() => Object.values(filters.value).some(Boolean))

function update(key: keyof SearchFilters, event: Event) {
  filters.value = { ...filters.value, [key]: (event.target as HTMLSelectElement).value }
}
</script>

<template>
  <div class="search-filters" aria-label="搜索筛选条件">
    <select :value="filters.listId" aria-label="按清单筛选" @change="update('listId', $event)">
      <option value="">全部清单</option>
      <option v-for="list in props.lists" :key="list.id" :value="list.id">{{ list.name }}</option>
    </select>
    <select :value="filters.tag" aria-label="按标签筛选" @change="update('tag', $event)">
      <option value="">全部标签</option><option v-for="tag in tags" :key="tag" :value="tag">{{ tag }}</option>
    </select>
    <select :value="filters.date" aria-label="按日期筛选" @change="update('date', $event)">
      <option value="">全部日期</option><option value="today">今天</option><option value="tomorrow">明天</option>
      <option value="week">最近 7 天</option><option value="overdue">已过期</option><option value="none">无日期</option>
    </select>
    <select :value="filters.priority" aria-label="按优先级筛选" @change="update('priority', $event)">
      <option value="">全部优先级</option><option value="0">无优先级</option><option value="1">低优先级</option>
      <option value="2">中优先级</option><option value="3">高优先级</option>
    </select>
    <select :value="filters.kind" aria-label="按类型筛选" @change="update('kind', $event)">
      <option value="">全部类型</option><option value="task">任务</option><option value="note">笔记</option>
    </select>
    <select :value="filters.status" aria-label="按状态筛选" @change="update('status', $event)">
      <option value="">全部状态</option><option value="active">进行中</option><option value="completed">已完成</option>
      <option value="abandoned">已放弃</option>
    </select>
    <button v-if="active" class="text-action reset" @click="filters = emptySearchFilters()">清除筛选</button>
  </div>
</template>

<style scoped>
.search-filters { display: flex; flex: none; align-items: center; margin: 0 var(--gutter) 10px; overflow-x: auto; }
.search-filters > * + * { margin-left: 8px; }
select { flex: none; min-width: 58px; max-width: 140px; height: 24px; padding: 0 8px; border: 1px solid var(--line); border-radius: 5px; font-size: 12px; }
select:hover, select:focus { border-color: var(--accent); }
.reset { flex: none; margin-left: auto; font-size: 12px; }
@media (max-width: 560px) {
  .search-filters { padding-bottom: 4px; }
  .reset { margin-left: 0; }
}
</style>
