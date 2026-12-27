<script setup lang="ts">
import { computed } from 'vue'
import { useTasks } from './tasks.ts'
import { BUILTIN_FILTERS, type SavedFilter } from './filters.ts'
import MiniCalendar from './MiniCalendar.vue'
import EmojiGlyph from './EmojiGlyph.vue'
import Icon from './Icon.vue'

const props = defineProps<{ selectedDay: string }>()
const emit = defineEmits<{ selectDay: [day: string]; newFilter: []; editFilter: [filter: SavedFilter] }>()
const store = useTasks()
const availableLists = computed(() => store.data.lists.filter(list => !list.archived))
const tags = computed(() => Array.from(store.calendarTagCounts.keys()).sort((a, b) => a.localeCompare(b, 'zh-CN')))
const filters = computed(() => store.data.filters.slice().sort((a, b) => a.sortOrder - b.sortOrder || a.name.localeCompare(b.name, 'zh-CN')))

function listCount(id: string) {
  return store.calendarTasks.filter(task => task.listId === id).length
}

async function remove(filter: SavedFilter) {
  if (window.confirm(`删除过滤器「${filter.name}」？任务和笔记不会被删除。`)) await store.removeFilter(filter)
}
</script>

<template>
  <nav id="sidebar" class="sidebar calendar-sidebar" aria-label="日历筛选">
    <div class="nav-scroll">
      <MiniCalendar :today="store.today" :selected="props.selectedDay" :tasks="store.calendarViewTasks"
                    @select="day => emit('selectDay', day)" />

      <section class="calendar-filter-section" aria-labelledby="calendar-lists-heading">
        <div class="calendar-section-head"><h2 id="calendar-lists-heading">清单</h2>
          <button class="text-action" :disabled="!store.calendarListIds.length" @click="store.calendarListIds = []">全部</button></div>
        <label v-for="list in availableLists" :key="list.id" class="calendar-choice">
          <input type="checkbox" :checked="store.calendarListIds.includes(list.id)" @change="store.toggleCalendarList(list.id)">
          <EmojiGlyph v-if="list.icon" class="list-emoji" :value="list.icon" /><Icon v-else name="list" :size="16" />
          <span class="ellipsis">{{ list.name }}</span><small>{{ listCount(list.id) }}</small>
        </label>
      </section>

      <section class="calendar-filter-section" aria-labelledby="calendar-tags-heading">
        <div class="calendar-section-head"><h2 id="calendar-tags-heading">标签</h2>
          <button class="text-action" :disabled="!store.calendarTags.length" @click="store.calendarTags = []">全部</button></div>
        <p v-if="!tags.length" class="calendar-empty">暂无标签</p>
        <label v-for="tag in tags" :key="tag" class="calendar-choice">
          <input type="checkbox" :checked="store.calendarTags.includes(tag)" @change="store.toggleCalendarTag(tag)">
          <Icon name="tag" :size="16" /><span class="ellipsis">#{{ tag }}</span><small>{{ store.calendarTagCounts.get(tag) }}</small>
        </label>
      </section>

      <section class="calendar-filter-section" aria-labelledby="calendar-filters-heading">
        <div class="calendar-section-head"><h2 id="calendar-filters-heading">过滤器</h2>
          <button class="icon-button" aria-label="新建过滤器" v-tooltip="'新建过滤器'" @click="emit('newFilter')"><Icon name="plus" :size="16" /></button></div>
        <button class="calendar-filter-row" :aria-pressed="!store.calendarFilterId" @click="store.calendarFilterId = ''">
          <Icon name="grid" :size="16" /><span>全部</span><small>{{ store.calendarTasks.length }}</small>
        </button>
        <button v-for="filter in BUILTIN_FILTERS" :key="filter.id" class="calendar-filter-row"
                :aria-pressed="store.calendarFilterId === `builtin:${filter.id}`" @click="store.selectCalendarFilter(`builtin:${filter.id}`)">
          <Icon :name="filter.id === 'notes' ? 'note' : 'clock'" :size="16" /><span>{{ filter.id === 'notes' ? '所有笔记' : filter.name }}</span>
          <small>{{ store.calendarFilterCounts.get(`builtin:${filter.id}`) || 0 }}</small>
        </button>
        <div v-for="filter in filters" :key="filter.id" class="calendar-custom-filter">
          <button class="calendar-filter-row" :aria-pressed="store.calendarFilterId === filter.id" @click="store.selectCalendarFilter(filter.id)">
            <Icon name="search" :size="16" /><span class="ellipsis" v-tooltip="filter.name">{{ filter.name }}</span>
            <small>{{ store.calendarFilterCounts.get(filter.id) || 0 }}</small>
          </button>
          <div class="calendar-filter-actions">
            <button class="icon-button" :aria-label="`编辑过滤器：${filter.name}`" @click="emit('editFilter', filter)"><Icon name="edit" :size="13" /></button>
            <button class="icon-button" :aria-label="`删除过滤器：${filter.name}`" @click="remove(filter)"><Icon name="trash" :size="13" /></button>
          </div>
        </div>
      </section>
    </div>
  </nav>
</template>

<style scoped>
.calendar-sidebar .mini-calendar { flex: none; margin-bottom: 12px; }
.calendar-filter-section { margin-top: 16px; }
.calendar-section-head { display: flex; align-items: center; min-height: 28px; padding: 0 4px; }
.calendar-section-head h2 { flex: 1; margin: 0; font-size: 12px; line-height: 20px; font-weight: 700; color: var(--muted); }
.calendar-section-head .text-action { font-size: 12px; }
.calendar-section-head .icon-button { width: 26px; height: 26px; }
.calendar-choice, .calendar-filter-row { display: flex; align-items: center; width: 100%; min-height: 32px; padding: 3px 6px; border-radius: 6px; color: var(--text); font-size: 13px; }
.calendar-choice:hover, .calendar-filter-row:hover { background: var(--hover); }
.calendar-choice input { flex: none; margin: 0 7px 0 0; }
.calendar-choice > .icon, .calendar-filter-row > .icon { flex: none; margin-right: 7px; color: var(--muted); }
.calendar-choice > span, .calendar-filter-row > span { flex: 1; min-width: 0; }
.calendar-choice > small, .calendar-filter-row > small { margin-left: 6px; font-variant-numeric: tabular-nums; }
.calendar-filter-row[aria-pressed='true'] { background: var(--selected); }
.calendar-custom-filter { position: relative; }
.calendar-custom-filter .calendar-filter-row { padding-right: 54px; }
.calendar-filter-actions { position: absolute; top: 3px; right: 4px; display: flex; }
.calendar-filter-actions .icon-button { width: 24px; height: 26px; }
.calendar-empty { padding: 4px 8px; color: var(--muted); font-size: 12px; }
@media (hover: hover) {
  .calendar-custom-filter:not(:hover):not(:focus-within) .calendar-filter-actions { opacity: 0; }
}
</style>
