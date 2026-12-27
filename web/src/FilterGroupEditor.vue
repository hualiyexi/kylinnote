<script setup lang="ts">
import {
  ADVANCED_FIELDS, FIELD_OPERATORS, isFilterGroup,
  type AdvancedField, type FilterCondition, type FilterGroup, type FilterNode, type FilterOperator, type FilterValue,
} from './filters.ts'
import type { TaskList } from './api.ts'
import Icon from './Icon.vue'

const props = withDefaults(defineProps<{ modelValue: FilterGroup; root?: boolean; lists: TaskList[]; tags: string[]; today: string }>(), { root: false })
const emit = defineEmits<{ 'update:modelValue': [group: FilterGroup]; remove: [] }>()
let sequence = 0
const fieldNames: Record<AdvancedField, string> = { list: '清单', tag: '标签', date: '日期', priority: '优先级', kind: '类型', status: '状态', text: '内容' }
const operatorNames: Record<FilterOperator, string> = {
  equals: '等于', notEquals: '不等于', contains: '包含', notContains: '不包含',
  before: '早于', after: '晚于', range: '在范围内', in: '是任一项', notIn: '不是任一项',
}
const priorityNames = ['无优先级', '低优先级', '中优先级', '高优先级']

function id(prefix: string) {
  return `${prefix}-${Date.now().toString(36)}-${++sequence}`
}

function update(changes: Partial<FilterGroup>) {
  emit('update:modelValue', { ...props.modelValue, ...changes })
}

function replaceChild(index: number, value: FilterNode) {
  const children = props.modelValue.children.slice()
  children[index] = value
  update({ children })
}

function removeChild(index: number) {
  update({ children: props.modelValue.children.filter((_, position) => position !== index) })
}

function addCondition() {
  const condition: FilterCondition = { id: id('condition'), field: 'text', operator: 'contains', value: '' }
  update({ children: [...props.modelValue.children, condition] })
}

function addGroup() {
  const group: FilterGroup = { id: id('group'), op: 'and', children: [] }
  update({ children: [...props.modelValue.children, group] })
}

function defaultValue(field: AdvancedField, operator: FilterOperator): FilterValue {
  if (operator === 'range') return { start: props.today, end: props.today }
  if (operator === 'in' || operator === 'notIn') {
    if (field === 'priority') return [0]
    if (field === 'kind') return ['task']
    if (field === 'status') return ['active']
    if (field === 'list') return props.lists.length ? [props.lists[0].id] : []
    if (field === 'tag') return props.tags.length ? [props.tags[0]] : []
  }
  if (field === 'priority') return 0
  if (field === 'kind') return 'task'
  if (field === 'status') return 'active'
  if (field === 'date') return props.today
  if (field === 'list') return props.lists[0]?.id || ''
  if (field === 'tag') return props.tags[0] || ''
  return ''
}

function patchCondition(index: number, changes: Partial<FilterCondition>) {
  const current = props.modelValue.children[index]
  if (!isFilterGroup(current)) replaceChild(index, { ...current, ...changes })
}

function changeField(index: number, field: AdvancedField) {
  const operator = FIELD_OPERATORS[field][0]
  patchCondition(index, { field, operator, value: defaultValue(field, operator) })
}

function changeOperator(index: number, operator: FilterOperator) {
  const condition = props.modelValue.children[index]
  if (isFilterGroup(condition)) return
  patchCondition(index, { operator, value: defaultValue(condition.field, operator) })
}

function selectedValues(event: Event) {
  return Array.from((event.target as HTMLSelectElement).selectedOptions).map(option => option.value)
}

function updateMultiple(index: number, event: Event, numeric = false) {
  const values = selectedValues(event)
  patchCondition(index, { value: numeric ? values.map(Number) : values })
}

function includesValue(value: FilterValue, expected: string | number) {
  return Array.isArray(value) && (value as (string | number)[]).includes(expected)
}

function rangeValue(value: FilterValue, key: 'start' | 'end') {
  return value && typeof value === 'object' && !Array.isArray(value) ? value[key] : ''
}

function updateRange(index: number, key: 'start' | 'end', event: Event) {
  const condition = props.modelValue.children[index]
  if (isFilterGroup(condition) || typeof condition.value !== 'object' || Array.isArray(condition.value)) return
  patchCondition(index, { value: { ...condition.value, [key]: (event.target as HTMLInputElement).value } })
}
</script>

<template>
  <div class="filter-group" :class="{ nested: !root }">
    <div class="filter-group-head">
      <select :value="modelValue.op" aria-label="条件组合" @change="update({ op: ($event.target as HTMLSelectElement).value as 'and' | 'or' })">
        <option value="and">且（满足全部）</option><option value="or">或（满足任一）</option>
      </select>
      <span class="spacer"></span>
      <button type="button" class="text-action" @click="addCondition">+ 条件</button>
      <button type="button" class="text-action" @click="addGroup">+ 子组</button>
      <button v-if="!root" type="button" class="icon-button" aria-label="删除条件组" @click="emit('remove')"><Icon name="close" :size="14" /></button>
    </div>
    <div v-if="!modelValue.children.length" class="filter-group-empty">空条件组匹配全部，可添加条件或子组。</div>
    <template v-for="(child, index) in modelValue.children" :key="child.id">
      <FilterGroupEditor v-if="isFilterGroup(child)" :model-value="child" :lists="lists" :tags="tags" :today="today"
                         @update:model-value="replaceChild(index, $event)" @remove="removeChild(index)" />
      <div v-else class="filter-condition">
        <select :value="child.field" aria-label="条件字段" @change="changeField(index, ($event.target as HTMLSelectElement).value as AdvancedField)">
          <option v-for="field in ADVANCED_FIELDS" :key="field" :value="field">{{ fieldNames[field] }}</option>
        </select>
        <select :value="child.operator" aria-label="条件操作符" @change="changeOperator(index, ($event.target as HTMLSelectElement).value as FilterOperator)">
          <option v-for="operator in FIELD_OPERATORS[child.field]" :key="operator" :value="operator">{{ operatorNames[operator] }}</option>
        </select>
        <span class="filter-value">
          <template v-if="child.field === 'list'">
            <select v-if="child.operator === 'in' || child.operator === 'notIn'" multiple :value="child.value" aria-label="清单条件值" @change="updateMultiple(index, $event)">
              <option v-for="list in lists" :key="list.id" :value="list.id" :selected="includesValue(child.value, list.id)">{{ list.name }}</option>
            </select>
            <select v-else :value="child.value" aria-label="清单条件值" @change="patchCondition(index, { value: ($event.target as HTMLSelectElement).value })">
              <option v-for="list in lists" :key="list.id" :value="list.id" :selected="includesValue(child.value, list.id)">{{ list.name }}</option>
            </select>
          </template>
          <template v-else-if="child.field === 'tag'">
            <select v-if="child.operator === 'in' || child.operator === 'notIn'" multiple :value="child.value" aria-label="标签条件值" @change="updateMultiple(index, $event)">
              <option v-for="tag in tags" :key="tag" :value="tag" :selected="includesValue(child.value, tag)">#{{ tag }}</option>
            </select>
            <select v-else-if="child.operator === 'equals' || child.operator === 'notEquals'" :value="child.value" aria-label="标签条件值" @change="patchCondition(index, { value: ($event.target as HTMLSelectElement).value })">
              <option v-for="tag in tags" :key="tag" :value="tag" :selected="includesValue(child.value, tag)">#{{ tag }}</option>
            </select>
            <input v-else :value="child.value" aria-label="标签包含文本" @input="patchCondition(index, { value: ($event.target as HTMLInputElement).value })">
          </template>
          <template v-else-if="child.field === 'date'">
            <span v-if="child.operator === 'range'" class="filter-date-range">
              <input :value="rangeValue(child.value, 'start')" aria-label="条件开始日期" placeholder="YYYY-MM-DD" @input="updateRange(index, 'start', $event)">
              <input :value="rangeValue(child.value, 'end')" aria-label="条件结束日期" placeholder="YYYY-MM-DD" @input="updateRange(index, 'end', $event)">
            </span>
            <input v-else :value="child.value" aria-label="条件日期" placeholder="YYYY-MM-DD" @input="patchCondition(index, { value: ($event.target as HTMLInputElement).value })">
          </template>
          <template v-else-if="child.field === 'priority'">
            <select v-if="child.operator === 'in' || child.operator === 'notIn'" multiple :value="child.value" aria-label="优先级条件值" @change="updateMultiple(index, $event, true)">
              <option v-for="(name, priority) in priorityNames" :key="priority" :value="priority" :selected="includesValue(child.value, priority)">{{ name }}</option>
            </select>
            <select v-else :value="child.value" aria-label="优先级条件值" @change="patchCondition(index, { value: Number(($event.target as HTMLSelectElement).value) })">
              <option v-for="(name, priority) in priorityNames" :key="priority" :value="priority" :selected="includesValue(child.value, priority)">{{ name }}</option>
            </select>
          </template>
          <template v-else-if="child.field === 'kind'">
            <select v-if="child.operator === 'in' || child.operator === 'notIn'" multiple :value="child.value" aria-label="类型条件值" @change="updateMultiple(index, $event)">
              <option value="task" :selected="includesValue(child.value, 'task')">任务</option><option value="note" :selected="includesValue(child.value, 'note')">笔记</option>
            </select>
            <select v-else :value="child.value" aria-label="类型条件值" @change="patchCondition(index, { value: ($event.target as HTMLSelectElement).value })">
              <option value="task">任务</option><option value="note">笔记</option>
            </select>
          </template>
          <template v-else-if="child.field === 'status'">
            <select v-if="child.operator === 'in' || child.operator === 'notIn'" multiple :value="child.value" aria-label="状态条件值" @change="updateMultiple(index, $event)">
              <option value="active" :selected="includesValue(child.value, 'active')">进行中</option><option value="completed" :selected="includesValue(child.value, 'completed')">已完成</option><option value="abandoned" :selected="includesValue(child.value, 'abandoned')">已放弃</option>
            </select>
            <select v-else :value="child.value" aria-label="状态条件值" @change="patchCondition(index, { value: ($event.target as HTMLSelectElement).value })">
              <option value="active">进行中</option><option value="completed">已完成</option><option value="abandoned">已放弃</option>
            </select>
          </template>
          <input v-else :value="child.value" aria-label="内容关键词" @input="patchCondition(index, { value: ($event.target as HTMLInputElement).value })">
        </span>
        <button type="button" class="icon-button" aria-label="删除条件" @click="removeChild(index)"><Icon name="close" :size="14" /></button>
      </div>
    </template>
  </div>
</template>

<style scoped>
.filter-group.nested { margin: 6px 0 6px 12px; padding: 6px; border-left: 2px solid var(--line); background: var(--quick); }
.filter-group-head { display: flex; align-items: center; margin: 6px 0; }
.filter-group-head select { width: 150px; margin: 0; }
.filter-group-head .text-action { margin-left: 8px; font-size: 12px; }
.filter-group-empty { padding: 8px; color: var(--muted); font-size: 12px; }
.filter-condition { display: flex; align-items: flex-start; margin: 5px 0; }
.filter-condition > select { flex: none; width: 92px; margin: 0 4px 0 0; }
.filter-condition > select + select { width: 112px; }
.filter-value { flex: 1; min-width: 0; }
.filter-value input, .filter-value select { width: 100%; margin: 0; }
.filter-value select[multiple] { height: 62px; }
.filter-condition > .icon-button { width: 26px; height: 26px; margin-left: 4px; }
.filter-date-range { display: flex; }
.filter-date-range input + input { margin-left: 4px; }
</style>
