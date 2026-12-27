import type { Task, TaskList } from './api.ts'
import { shiftDay, taskDay } from './views.ts'

export const FILTER_VERSION = 1
export const FILTER_LIMITS = {
  maxNodes: 100,
  maxDepth: 5,
  maxString: 500,
  maxArray: 100,
} as const

export const FILTER_DATE_PRESETS = ['any', 'none', 'today', 'tomorrow', 'week', 'overdue'] as const
export type FilterDatePreset = (typeof FILTER_DATE_PRESETS)[number]

export const FILTER_KINDS = ['task', 'note'] as const
export type FilterKind = (typeof FILTER_KINDS)[number]

export const FILTER_STATUSES = ['any', 'active', 'completed', 'abandoned'] as const
export type FilterStatus = (typeof FILTER_STATUSES)[number]

export type FilterMode = 'normal' | 'advanced'
export type BuiltinFilterId = 'notes' | 'overdue'

export interface NormalFilterSpec {
  version: 1
  mode: 'normal'
  listIds: string[]
  tags: string[]
  date: FilterDatePreset
  startDate: string
  endDate: string
  priorities: number[]
  kinds: FilterKind[]
  status: FilterStatus
  keyword: string
}

export const ADVANCED_FIELDS = ['list', 'tag', 'date', 'priority', 'kind', 'status', 'text'] as const
export type AdvancedField = (typeof ADVANCED_FIELDS)[number]

export const FILTER_OPERATORS = [
  'equals', 'notEquals', 'contains', 'notContains',
  'before', 'after', 'range', 'in', 'notIn',
] as const
export type FilterOperator = (typeof FILTER_OPERATORS)[number]

export interface FilterDateRange {
  start: string
  end: string
}

export type FilterValue = string | number | string[] | number[] | FilterDateRange

export interface FilterCondition {
  id: string
  field: AdvancedField
  operator: FilterOperator
  value: FilterValue
}

export interface FilterGroup {
  id: string
  op: 'and' | 'or'
  children: FilterNode[]
}

export type FilterNode = FilterGroup | FilterCondition

export interface AdvancedFilterSpec {
  version: 1
  mode: 'advanced'
  root: FilterGroup
}

export type FilterSpec = NormalFilterSpec | AdvancedFilterSpec

// Mirrors the fields of the backend ViewDef row that the Web UI needs; revision follows
// the string revision convention used by the other Web API records.
export interface SavedFilter {
  id: string
  name: string
  revision: string
  spec: FilterSpec
  sortOrder: number
}

export interface BuiltinFilterMeta {
  id: BuiltinFilterId
  name: string
  description: string
}

export const BUILTIN_FILTERS: readonly BuiltinFilterMeta[] = [
  { id: 'notes', name: '笔记', description: '仅显示笔记' },
  { id: 'overdue', name: '已过期', description: '有效日期早于今天且未完成、未放弃的任务' },
]

export const FIELD_OPERATORS: Record<AdvancedField, readonly FilterOperator[]> = {
  list: ['equals', 'notEquals', 'in', 'notIn'],
  tag: ['equals', 'notEquals', 'contains', 'notContains', 'in', 'notIn'],
  date: ['equals', 'notEquals', 'before', 'after', 'range'],
  priority: ['equals', 'notEquals', 'in', 'notIn'],
  kind: ['equals', 'notEquals', 'in', 'notIn'],
  status: ['equals', 'notEquals', 'in', 'notIn'],
  text: ['contains', 'notContains'],
}

const CONDITION_STATUSES = ['active', 'completed', 'abandoned'] as const
type ConditionStatus = (typeof CONDITION_STATUSES)[number]

const NORMAL_KEYS = [
  'version', 'mode', 'listIds', 'tags', 'date', 'startDate', 'endDate',
  'priorities', 'kinds', 'status', 'keyword',
] as const
const ADVANCED_KEYS = ['version', 'mode', 'root'] as const
const GROUP_KEYS = ['id', 'op', 'children'] as const
const LEAF_KEYS = ['id', 'field', 'operator', 'value'] as const

export type FilterValidationResult =
  | { ok: true; spec: FilterSpec }
  | { ok: false; error: string }

type ParseResult<T> = { ok: true; value: T } | { ok: false; error: string }

function fail<T>(error: string): ParseResult<T> {
  return { ok: false, error }
}

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value)
}

function unknownKey(value: Record<string, unknown>, allowed: readonly string[], label: string): string | null {
  for (const key of Object.keys(value)) {
    if (!allowed.includes(key)) return `${label}包含未知字段「${key}」`
  }
  return null
}

function isValidDate(value: string): boolean {
  const match = /^(\d{4})-(\d{2})-(\d{2})$/.exec(value)
  if (!match) return false
  const year = Number(match[1])
  const month = Number(match[2])
  const day = Number(match[3])
  if (year < 1000 || month < 1 || month > 12 || day < 1) return false
  const leap = (year % 4 === 0 && year % 100 !== 0) || year % 400 === 0
  const daysInMonth = [31, leap ? 29 : 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31]
  return day <= daysInMonth[month - 1]
}

function parseOptionalText(value: unknown, label: string): ParseResult<string> {
  if (typeof value !== 'string') return fail(`${label}必须是字符串`)
  const text = value.trim()
  if (text.length > FILTER_LIMITS.maxString) {
    return fail(`${label}不能超过 ${FILTER_LIMITS.maxString} 个字符`)
  }
  return { ok: true, value: text }
}

function parseNonEmptyString(value: unknown, label: string): ParseResult<string> {
  const parsed = parseOptionalText(value, label)
  if (!parsed.ok) return parsed
  if (!parsed.value) return fail(`${label}不能为空`)
  return parsed
}

function parseChoice<T extends string>(value: unknown, choices: readonly T[], label: string): ParseResult<T> {
  if (typeof value !== 'string' || !(choices as readonly string[]).includes(value)) {
    return fail(`${label}必须是 ${choices.join('、')} 之一`)
  }
  return { ok: true, value: value as T }
}

function parseStringList(value: unknown, label: string, caseInsensitive: boolean, allowEmpty: boolean): ParseResult<string[]> {
  if (!Array.isArray(value)) return fail(`${label}必须是字符串数组`)
  if (value.length > FILTER_LIMITS.maxArray) {
    return fail(`${label}最多包含 ${FILTER_LIMITS.maxArray} 项`)
  }
  if (!allowEmpty && value.length === 0) return fail(`${label}至少需要一项`)
  const result: string[] = []
  const seen = new Set<string>()
  for (const item of value) {
    const parsed = parseNonEmptyString(item, `${label}中的项`)
    if (!parsed.ok) return parsed
    const key = caseInsensitive ? parsed.value.toLowerCase() : parsed.value
    if (seen.has(key)) continue
    seen.add(key)
    result.push(parsed.value)
  }
  return { ok: true, value: result }
}

function parseChoiceList<T extends string>(value: unknown, choices: readonly T[], label: string, allowEmpty: boolean): ParseResult<T[]> {
  if (!Array.isArray(value)) return fail(`${label}必须是数组`)
  if (value.length > FILTER_LIMITS.maxArray) {
    return fail(`${label}最多包含 ${FILTER_LIMITS.maxArray} 项`)
  }
  if (!allowEmpty && value.length === 0) return fail(`${label}至少需要一项`)
  const result: T[] = []
  const seen = new Set<string>()
  for (const item of value) {
    const parsed = parseChoice(item, choices, label)
    if (!parsed.ok) return parsed
    if (seen.has(parsed.value)) continue
    seen.add(parsed.value)
    result.push(parsed.value)
  }
  return { ok: true, value: result }
}

function parsePriority(value: unknown, label: string): ParseResult<number> {
  if (typeof value !== 'number' || !Number.isInteger(value) || value < 0 || value > 3) {
    return fail(`${label}必须是 0 到 3 的整数`)
  }
  return { ok: true, value }
}

function parsePriorityList(value: unknown, label: string, allowEmpty: boolean): ParseResult<number[]> {
  if (!Array.isArray(value)) return fail(`${label}必须是数字数组`)
  if (value.length > FILTER_LIMITS.maxArray) {
    return fail(`${label}最多包含 ${FILTER_LIMITS.maxArray} 项`)
  }
  if (!allowEmpty && value.length === 0) return fail(`${label}至少需要一项`)
  const result: number[] = []
  const seen = new Set<number>()
  for (const item of value) {
    const parsed = parsePriority(item, label)
    if (!parsed.ok) return parsed
    if (seen.has(parsed.value)) continue
    seen.add(parsed.value)
    result.push(parsed.value)
  }
  return { ok: true, value: result }
}

function parseOptionalDate(value: unknown, label: string): ParseResult<string> {
  if (typeof value !== 'string') return fail(`${label}必须是 YYYY-MM-DD 字符串`)
  const text = value.trim()
  if (!text) return { ok: true, value: '' }
  if (!isValidDate(text)) return fail(`${label}格式无效，应为 YYYY-MM-DD`)
  return { ok: true, value: text }
}

function parseDate(value: unknown, label: string): ParseResult<string> {
  if (typeof value !== 'string') return fail(`${label}必须是 YYYY-MM-DD 字符串`)
  const text = value.trim()
  if (!text || !isValidDate(text)) return fail(`${label}格式无效，应为 YYYY-MM-DD`)
  return { ok: true, value: text }
}

function parseDateRange(value: unknown): ParseResult<FilterDateRange> {
  if (!isRecord(value)) return fail('日期范围必须是包含 start 和 end 的对象')
  const unknown = unknownKey(value, ['start', 'end'], '日期范围')
  if (unknown) return fail(unknown)
  const start = parseDate(value.start, '开始日期')
  if (!start.ok) return start
  const end = parseDate(value.end, '结束日期')
  if (!end.ok) return end
  if (start.value > end.value) return fail('开始日期不能晚于结束日期')
  return { ok: true, value: { start: start.value, end: end.value } }
}

function parseConditionValue(field: AdvancedField, operator: FilterOperator, value: unknown): ParseResult<FilterValue> {
  if (field === 'list') {
    if (operator === 'equals' || operator === 'notEquals') return parseNonEmptyString(value, '清单 ID')
    return parseStringList(value, '清单列表', false, false)
  }
  if (field === 'tag') {
    if (operator === 'in' || operator === 'notIn') return parseStringList(value, '标签列表', true, false)
    return parseNonEmptyString(value, '标签')
  }
  if (field === 'date') {
    if (operator === 'range') return parseDateRange(value)
    return parseDate(value, '日期')
  }
  if (field === 'priority') {
    if (operator === 'in' || operator === 'notIn') return parsePriorityList(value, '优先级列表', false)
    return parsePriority(value, '优先级')
  }
  if (field === 'kind') {
    if (operator === 'in' || operator === 'notIn') return parseChoiceList(value, FILTER_KINDS, '类型列表', false)
    return parseChoice(value, FILTER_KINDS, '类型')
  }
  if (field === 'status') {
    if (operator === 'in' || operator === 'notIn') return parseChoiceList(value, CONDITION_STATUSES, '状态列表', false)
    return parseChoice(value, CONDITION_STATUSES, '状态')
  }
  return parseNonEmptyString(value, '文本')
}

function validateNormal(raw: Record<string, unknown>): FilterValidationResult {
  const unknown = unknownKey(raw, NORMAL_KEYS, '普通过滤器')
  if (unknown) return { ok: false, error: unknown }

  let listIds: string[] = []
  if (raw.listIds !== undefined) {
    const parsed = parseStringList(raw.listIds, '清单筛选', false, true)
    if (!parsed.ok) return { ok: false, error: parsed.error }
    listIds = parsed.value
  }

  let tags: string[] = []
  if (raw.tags !== undefined) {
    const parsed = parseStringList(raw.tags, '标签筛选', true, true)
    if (!parsed.ok) return { ok: false, error: parsed.error }
    tags = parsed.value
  }

  let date: FilterDatePreset = 'any'
  if (raw.date !== undefined) {
    const parsed = parseChoice(raw.date, FILTER_DATE_PRESETS, '日期预设')
    if (!parsed.ok) return { ok: false, error: parsed.error }
    date = parsed.value
  }

  let startDate = ''
  if (raw.startDate !== undefined) {
    const parsed = parseOptionalDate(raw.startDate, '开始日期')
    if (!parsed.ok) return { ok: false, error: parsed.error }
    startDate = parsed.value
  }

  let endDate = ''
  if (raw.endDate !== undefined) {
    const parsed = parseOptionalDate(raw.endDate, '结束日期')
    if (!parsed.ok) return { ok: false, error: parsed.error }
    endDate = parsed.value
  }
  if (startDate && endDate && startDate > endDate) return { ok: false, error: '开始日期不能晚于结束日期' }

  let priorities: number[] = []
  if (raw.priorities !== undefined) {
    const parsed = parsePriorityList(raw.priorities, '优先级筛选', true)
    if (!parsed.ok) return { ok: false, error: parsed.error }
    priorities = parsed.value
  }

  let kinds: FilterKind[] = []
  if (raw.kinds !== undefined) {
    const parsed = parseChoiceList(raw.kinds, FILTER_KINDS, '类型筛选', true)
    if (!parsed.ok) return { ok: false, error: parsed.error }
    kinds = parsed.value
  }

  let status: FilterStatus = 'any'
  if (raw.status !== undefined) {
    const parsed = parseChoice(raw.status, FILTER_STATUSES, '状态筛选')
    if (!parsed.ok) return { ok: false, error: parsed.error }
    status = parsed.value
  }

  let keyword = ''
  if (raw.keyword !== undefined) {
    const parsed = parseOptionalText(raw.keyword, '关键词')
    if (!parsed.ok) return { ok: false, error: parsed.error }
    keyword = parsed.value
  }

  return {
    ok: true,
    spec: {
      version: FILTER_VERSION,
      mode: 'normal',
      listIds,
      tags,
      date,
      startDate,
      endDate,
      priorities,
      kinds,
      status,
      keyword,
    },
  }
}

interface NodeValidationState {
  nodes: number
  activeGroups: WeakSet<object>
}

function parseNodeId(value: unknown, state: NodeValidationState, prefix: string): ParseResult<string> {
  if (value === undefined) return { ok: true, value: `${prefix}-${state.nodes}` }
  if (typeof value !== 'string') return fail('条件 id 必须是字符串')
  const id = value.trim()
  if (!id) return { ok: true, value: `${prefix}-${state.nodes}` }
  if (id.length > FILTER_LIMITS.maxString) {
    return fail(`条件 id 不能超过 ${FILTER_LIMITS.maxString} 个字符`)
  }
  return { ok: true, value: id }
}

function validateNode(raw: unknown, depth: number, state: NodeValidationState): ParseResult<FilterNode> {
  if (!isRecord(raw)) return fail('条件节点必须是对象')
  state.nodes += 1
  if (state.nodes > FILTER_LIMITS.maxNodes) {
    return fail(`筛选条件最多包含 ${FILTER_LIMITS.maxNodes} 个节点`)
  }

  const looksLikeGroup = 'children' in raw || 'op' in raw
  const id = parseNodeId(raw.id, state, looksLikeGroup ? 'group' : 'condition')
  if (!id.ok) return id

  if (looksLikeGroup) {
    if (depth > FILTER_LIMITS.maxDepth) {
      return fail(`条件组嵌套不能超过 ${FILTER_LIMITS.maxDepth} 层`)
    }
    if (state.activeGroups.has(raw)) return fail('筛选条件中存在循环引用')
    const unknown = unknownKey(raw, GROUP_KEYS, '条件组')
    if (unknown) return fail(unknown)
    if (raw.op !== 'and' && raw.op !== 'or') return fail('条件组操作必须是 and 或 or')
    if (!Array.isArray(raw.children)) return fail('条件组的 children 必须是数组')
    if (raw.children.length > FILTER_LIMITS.maxArray) {
      return fail(`条件组最多包含 ${FILTER_LIMITS.maxArray} 个子节点`)
    }
    state.activeGroups.add(raw)
    const children: FilterNode[] = []
    for (const child of raw.children) {
      const parsed = validateNode(child, depth + 1, state)
      if (!parsed.ok) return parsed
      children.push(parsed.value)
    }
    state.activeGroups.delete(raw)
    return { ok: true, value: { id: id.value, op: raw.op, children } }
  }

  const unknown = unknownKey(raw, LEAF_KEYS, '条件')
  if (unknown) return fail(unknown)
  if (typeof raw.field !== 'string' || !(ADVANCED_FIELDS as readonly string[]).includes(raw.field)) {
    return fail(typeof raw.field === 'string' ? `未知的筛选字段「${raw.field}」` : '条件字段必须是字符串')
  }
  const field = raw.field as AdvancedField
  if (typeof raw.operator !== 'string' || !(FILTER_OPERATORS as readonly string[]).includes(raw.operator)) {
    return fail(typeof raw.operator === 'string' ? `未知的操作符「${raw.operator}」` : '条件操作符必须是字符串')
  }
  const operator = raw.operator as FilterOperator
  if (!FIELD_OPERATORS[field].includes(operator)) {
    return fail(`字段「${field}」不支持操作符「${operator}」`)
  }
  if (!('value' in raw)) return fail('条件缺少值')
  const parsedValue = parseConditionValue(field, operator, raw.value)
  if (!parsedValue.ok) return parsedValue
  return { ok: true, value: { id: id.value, field, operator, value: parsedValue.value } }
}

function validateAdvanced(raw: Record<string, unknown>): FilterValidationResult {
  const unknown = unknownKey(raw, ADVANCED_KEYS, '高级过滤器')
  if (unknown) return { ok: false, error: unknown }
  const rootRaw = raw.root
  if (!isRecord(rootRaw)) return { ok: false, error: '高级过滤器缺少条件组 root' }
  if (!('children' in rootRaw) && !('op' in rootRaw)) {
    return { ok: false, error: '高级过滤器的根节点必须是条件组' }
  }
  const state: NodeValidationState = { nodes: 0, activeGroups: new WeakSet<object>() }
  const parsed = validateNode(rootRaw, 1, state)
  if (!parsed.ok) return { ok: false, error: parsed.error }
  if (!isFilterGroup(parsed.value)) return { ok: false, error: '高级过滤器的根节点必须是条件组' }
  return {
    ok: true,
    spec: { version: FILTER_VERSION, mode: 'advanced', root: parsed.value },
  }
}

export function validateFilterSpec(value: unknown): FilterValidationResult {
  if (!isRecord(value)) return { ok: false, error: '过滤器定义必须是对象' }
  if (value.version !== FILTER_VERSION) {
    return { ok: false, error: `不支持的过滤器版本，仅支持版本 ${FILTER_VERSION}` }
  }
  if (value.mode === 'normal') return validateNormal(value)
  if (value.mode === 'advanced') return validateAdvanced(value)
  return { ok: false, error: '未知的过滤器模式，仅支持 normal 或 advanced' }
}

export function emptyFilterSpec(mode: FilterMode): FilterSpec {
  if (mode === 'advanced') {
    return {
      version: FILTER_VERSION,
      mode: 'advanced',
      root: { id: 'root', op: 'and', children: [] },
    }
  }
  return {
    version: FILTER_VERSION,
    mode: 'normal',
    listIds: [],
    tags: [],
    date: 'any',
    startDate: '',
    endDate: '',
    priorities: [],
    kinds: [],
    status: 'any',
    keyword: '',
  }
}

export function builtinSpec(id: BuiltinFilterId): FilterSpec {
  if (id === 'notes') {
    return {
      version: FILTER_VERSION,
      mode: 'normal',
      listIds: [],
      tags: [],
      date: 'any',
      startDate: '',
      endDate: '',
      priorities: [],
      kinds: ['note'],
      status: 'any',
      keyword: '',
    }
  }
  if (id === 'overdue') {
    return {
      version: FILTER_VERSION,
      mode: 'normal',
      listIds: [],
      tags: [],
      date: 'overdue',
      startDate: '',
      endDate: '',
      priorities: [],
      kinds: [],
      status: 'any',
      keyword: '',
    }
  }
  throw new Error('未知的内置过滤器')
}

export function isFilterGroup(node: FilterNode): node is FilterGroup {
  return 'children' in node
}

export function isFilterCondition(node: FilterNode): node is FilterCondition {
  return !isFilterGroup(node)
}

function isStringArray(value: FilterValue): value is string[] {
  return Array.isArray(value) && value.every(item => typeof item === 'string')
}

function isNumberArray(value: FilterValue): value is number[] {
  return Array.isArray(value) && value.every(item => typeof item === 'number')
}

function taskKind(task: Task): FilterKind {
  return task.kind === 'note' ? 'note' : 'task'
}

function taskPriority(task: Task): number {
  return task.priority || 0
}

function taskStatus(task: Task): ConditionStatus {
  if (task.kind === 'note') return 'active'
  if (task.status === 'abandoned') return 'abandoned'
  if (task.completed) return 'completed'
  return 'active'
}

function searchableText(task: Task): string {
  const title = task.title || ''
  const body = task.body || ''
  const tags = task.tags ? task.tags.join(' ') : ''
  const checklist = task.checklist ? task.checklist.map(item => item.text).join('\n') : ''
  return `${title}\n${body}\n${tags}\n${checklist}`.toLowerCase()
}

function matchesNormal(task: Task, spec: NormalFilterSpec, today: string): boolean {
  if (spec.listIds.length && !spec.listIds.includes(task.listId)) return false

  if (spec.tags.length) {
    const tags = (task.tags || []).map(tag => tag.toLowerCase())
    const wanted = spec.tags.map(tag => tag.toLowerCase())
    if (!tags.some(tag => wanted.includes(tag))) return false
  }

  if (spec.priorities.length && !spec.priorities.includes(taskPriority(task))) return false
  if (spec.kinds.length && !spec.kinds.includes(taskKind(task))) return false
  if (spec.status !== 'any' && taskStatus(task) !== spec.status) return false

  const dateActive = spec.date !== 'any' || spec.startDate !== '' || spec.endDate !== ''
  if (dateActive) {
    const day = taskDay(task)
    if (spec.date === 'none') {
      if (day) return false
    } else if (spec.date !== 'any') {
      if (!day) return false
      if (spec.date === 'overdue' && task.kind === 'note') return false
      if (spec.date === 'today' && day !== today) return false
      if (spec.date === 'tomorrow' && day !== shiftDay(today, 1)) return false
      if (spec.date === 'week' && day > shiftDay(today, 6)) return false
      if (spec.date === 'overdue' && (day >= today || task.completed || task.status === 'abandoned')) return false
    }
    if (spec.startDate || spec.endDate) {
      if (!day) return false
      if (spec.startDate && day < spec.startDate) return false
      if (spec.endDate && day > spec.endDate) return false
    }
  }

  if (spec.keyword) {
    const terms = spec.keyword.toLowerCase().split(/\s+/).filter(Boolean)
    const text = searchableText(task)
    if (terms.length && !terms.every(term => text.includes(term))) return false
  }

  return true
}

function matchesCondition(task: Task, condition: FilterCondition): boolean {
  const { field, operator, value } = condition

  if (field === 'list') {
    if (operator === 'equals') return task.listId === value
    if (operator === 'notEquals') return task.listId !== value
    if (operator === 'in') return isStringArray(value) && value.includes(task.listId)
    if (operator === 'notIn') return isStringArray(value) && !value.includes(task.listId)
    return false
  }

  if (field === 'tag') {
    const tags = (task.tags || []).map(tag => tag.toLowerCase())
    if (operator === 'equals' || operator === 'notEquals') {
      if (typeof value !== 'string') return false
      const needle = value.toLowerCase()
      const found = tags.some(tag => tag === needle)
      return operator === 'equals' ? found : !found
    }
    if (operator === 'contains' || operator === 'notContains') {
      if (typeof value !== 'string') return false
      const needle = value.toLowerCase()
      const found = tags.some(tag => tag.includes(needle))
      return operator === 'contains' ? found : !found
    }
    if (operator === 'in' || operator === 'notIn') {
      if (!isStringArray(value)) return false
      const wanted = new Set(value.map(tag => tag.toLowerCase()))
      const found = tags.some(tag => wanted.has(tag))
      return operator === 'in' ? found : !found
    }
    return false
  }

  if (field === 'date') {
    const day = taskDay(task)
    if (operator === 'range') {
      if (!isRecord(value) || typeof value.start !== 'string' || typeof value.end !== 'string') return false
      if (!day) return false
      return day >= value.start && day <= value.end
    }
    if (typeof value !== 'string') return false
    if (operator === 'notEquals') return day !== value
    if (!day) return false
    if (operator === 'equals') return day === value
    if (operator === 'before') return day < value
    if (operator === 'after') return day > value
    return false
  }

  if (field === 'priority') {
    const priority = taskPriority(task)
    if (operator === 'equals') return priority === value
    if (operator === 'notEquals') return priority !== value
    if (operator === 'in') return isNumberArray(value) && value.includes(priority)
    if (operator === 'notIn') return isNumberArray(value) && !value.includes(priority)
    return false
  }

  if (field === 'kind') {
    const kind = taskKind(task)
    if (operator === 'equals') return kind === value
    if (operator === 'notEquals') return kind !== value
    if (operator === 'in') return isStringArray(value) && value.includes(kind)
    if (operator === 'notIn') return isStringArray(value) && !value.includes(kind)
    return false
  }

  if (field === 'status') {
    const status = taskStatus(task)
    if (operator === 'equals') return status === value
    if (operator === 'notEquals') return status !== value
    if (operator === 'in') return isStringArray(value) && value.includes(status)
    if (operator === 'notIn') return isStringArray(value) && !value.includes(status)
    return false
  }

  if (field === 'text') {
    if (typeof value !== 'string') return false
    const text = searchableText(task)
    const needle = value.toLowerCase()
    if (operator === 'contains') return text.includes(needle)
    if (operator === 'notContains') return !text.includes(needle)
    return false
  }

  return false
}

function matchesAdvancedNode(node: FilterNode, task: Task, today: string): boolean {
  if (isFilterGroup(node)) {
    if (node.children.length === 0) return true
    return node.op === 'and'
      ? node.children.every(child => matchesAdvancedNode(child, task, today))
      : node.children.some(child => matchesAdvancedNode(child, task, today))
  }
  return matchesCondition(task, node)
}

export function matchesFilter(task: Task, spec: FilterSpec,
                              lists: ReadonlyMap<string, TaskList>, today: string): boolean {
  // Archived lists, trash and other base visibility rules are applied by the caller.
  void lists
  if (spec.mode === 'normal') return matchesNormal(task, spec, today)
  if (spec.mode === 'advanced') return matchesAdvancedNode(spec.root, task, today)
  return false
}

export function filterTasks(tasks: readonly Task[], spec: FilterSpec,
                            lists: ReadonlyMap<string, TaskList>, today: string): Task[] {
  return tasks.filter(task => matchesFilter(task, spec, lists, today))
}
