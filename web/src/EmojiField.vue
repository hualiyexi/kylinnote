<script setup lang="ts">
import { computed, nextTick, onBeforeUnmount, onMounted, ref, useId, watch } from 'vue'
import EmojiGlyph from './EmojiGlyph.vue'
import Icon, { type IconName } from './Icon.vue'
import { EMOJI_CELLS, EMOJI_GROUP_CELLS, EMOJI_GROUPS, accessibleName, filterEmoji, findEmoji, firstEmojiIn, type EmojiCell } from './emoji.ts'
import './emoji.css'

// 清单图标字段：v-model 为 ''（默认图标）或 emoji 字符串，API 与 ColorField 一致，只更新模型，由父表单保存。
// 弹层是叠在父 <dialog> 上的第二个模态 <dialog>：Esc / 点击外部关闭且不提交，关闭后焦点回到触发按钮。
// 数据与搜索规则移植自 src/ui/EmojiPickerPopup.cpp。与 Qt 的唯一差异：直接输入库外 emoji 回车不选中，
// 因为 Web 端不用系统 emoji 字体渲染，库外值只会显示默认图标。
const props = withDefaults(defineProps<{ label?: string; disabled?: boolean; fallback?: IconName }>(), {
  label: '清单图标', disabled: false, fallback: 'list',
})
const model = defineModel<string>({ default: '' })

const GRID_COLUMNS = 9

const selected = computed(() => findEmoji(model.value))
const selectedEmoji = computed(() => selected.value?.emoji ?? '')
const triggerLabel = computed(() => {
  if (model.value === '') return '默认图标'
  return selected.value ? accessibleName(selected.value) : '其他图标（显示为默认）'
})

const trigger = ref<HTMLButtonElement>()
const uid = useId()
const dialog = ref<HTMLDialogElement>()
const search = ref<HTMLInputElement>()
const query = ref('')
const isOpen = ref(false)
// 网格 roving tabindex 的停留位置。
const stop = ref(0)

interface Section { title: string; cells: readonly EmojiCell[] }

// 无关键词时按分类分节（与 Qt 相同）；有关键词时平铺匹配结果，不显示分类标题。
const sections = computed<Section[]>(() => (query.value === ''
  ? EMOJI_GROUP_CELLS.map((cells, index) => ({ title: EMOJI_GROUPS[index].title, cells }))
  : [{ title: '', cells: filterEmoji(EMOJI_CELLS, query.value) }]))
const visible = computed(() => sections.value.flatMap(section => section.cells))
const indexByEmoji = computed(() => new Map(visible.value.map((cell, index) => [cell.emoji, index])))
const emptyHint = computed(() => {
  const typed = firstEmojiIn(query.value)
  return typed && !findEmoji(typed) ? '该 emoji 不在内置图标库' : '没有匹配的 emoji'
})

let opener: HTMLElement | null = null
let anchor: DOMRect | null = null
let pressedOutside = false

function indexOf(cell: EmojiCell) {
  return indexByEmoji.value.get(cell.emoji) ?? -1
}

function cellButtons() {
  return Array.from(dialog.value?.querySelectorAll<HTMLButtonElement>('.emoji-cell') || [])
}

function focusCell(index: number) {
  stop.value = Math.max(0, Math.min(index, visible.value.length - 1))
  void nextTick(() => {
    const button = cellButtons()[stop.value]
    if (!button) return
    button.focus()
    button.scrollIntoView({ block: 'nearest', inline: 'nearest' })
  })
}

// 方向键 / Home / End 只移动焦点，Enter / 空格由按钮原生触发选择（移动即选中会让键盘用户无法浏览）。
function cellKey(event: KeyboardEvent, index: number) {
  let next = index
  switch (event.key) {
    case 'ArrowLeft': next = index - 1; break
    case 'ArrowRight': next = index + 1; break
    case 'ArrowUp': next = index - GRID_COLUMNS; break
    case 'ArrowDown': next = index + GRID_COLUMNS; break
    case 'Home': next = 0; break
    case 'End': next = visible.value.length - 1; break
    default: return
  }
  event.preventDefault()
  focusCell(next)
}

function searchKey(event: KeyboardEvent) {
  if (event.key === 'ArrowDown') {
    event.preventDefault()
    focusCell(stop.value)
  } else if (event.key === 'Enter' && !event.isComposing) {
    event.preventDefault()
    confirmFromSearch()
  }
}

// 输入了一个内置 emoji：回车即选中它；普通过滤词：结果唯一时回车选中，否则不动作（避免误选）。
function confirmFromSearch() {
  const typed = firstEmojiIn(query.value)
  if (typed && findEmoji(typed)) {
    choose(typed)
    return
  }
  if (visible.value.length === 1) choose(visible.value[0].emoji)
}

function choose(emoji: string) {
  model.value = emoji
  close()
}

function reset() {
  model.value = ''
  close()
}

function pickRandom() {
  const cells = visible.value
  if (!cells.length) return
  choose(cells[Math.floor(Math.random() * cells.length)].emoji)
}

function place() {
  const el = dialog.value
  if (!el || !anchor) return
  const gap = 6
  const margin = 8
  let top = anchor.bottom + gap
  // 下方放不下且上方放得下时向上弹出，最后把整张卡片夹在视口内。
  if (top + el.offsetHeight > innerHeight - margin && anchor.top - gap - el.offsetHeight >= margin)
    top = anchor.top - gap - el.offsetHeight
  top = Math.max(margin, Math.min(top, innerHeight - el.offsetHeight - margin))
  const left = Math.max(margin, Math.min(anchor.left, innerWidth - el.offsetWidth - margin))
  el.style.left = `${left}px`
  el.style.top = `${top}px`
}

function reposition() {
  if (isOpen.value) place()
}

function open() {
  const el = dialog.value
  const target = trigger.value
  if (!el || !target || el.open || props.disabled) return
  opener = target
  anchor = target.getBoundingClientRect()
  query.value = ''
  stop.value = Math.max(0, visible.value.findIndex(cell => cell.emoji === selectedEmoji.value))
  el.showModal()
  isOpen.value = true
  place()
  void nextTick(() => {
    search.value?.focus()
    search.value?.select()
  })
}

function close() {
  if (dialog.value?.open) dialog.value.close()
}

function closed() {
  isOpen.value = false
  const target = opener
  opener = null
  if (target?.isConnected) target.focus()
}

function outside(event: MouseEvent) {
  const box = dialog.value?.getBoundingClientRect()
  if (!box) return false
  return event.clientX < box.left || event.clientX > box.right || event.clientY < box.top || event.clientY > box.bottom
}

function backdropDown(event: MouseEvent) {
  pressedOutside = outside(event)
}

// 只有按下与松开都在卡片外才算外部点击。
function backdropClick(event: MouseEvent) {
  const pressed = pressedOutside
  pressedOutside = false
  if (pressed && outside(event)) close()
}

// 过滤后可见集合变化：停留位置回到当前选中的格子（没有则第一格），焦点留在搜索框。
watch(query, () => {
  stop.value = Math.max(0, visible.value.findIndex(cell => cell.emoji === selectedEmoji.value))
})
watch(() => props.disabled, (disabled) => { if (disabled) close() })
onMounted(() => window.addEventListener('resize', reposition))
onBeforeUnmount(() => {
  window.removeEventListener('resize', reposition)
  close()
})
</script>

<template>
  <div class="emoji-field" role="group" :aria-label="props.label">
    <button ref="trigger" type="button" class="emoji-trigger" aria-haspopup="dialog" :aria-expanded="isOpen ? 'true' : 'false'"
            :aria-controls="uid" v-tooltip="props.label" :disabled="props.disabled" @click="open">
      <EmojiGlyph :value="model" :size="20" :fallback="props.fallback" />
      <span class="emoji-trigger-text ellipsis">{{ triggerLabel }}</span>
      <Icon name="down" :size="12" class="emoji-trigger-caret" />
    </button>
    <button v-if="model !== ''" type="button" class="emoji-reset" :disabled="props.disabled" @click="model = ''">恢复默认</button>
    <Teleport to="body">
      <dialog :id="uid" ref="dialog" class="emoji-picker" aria-label="选择图标" @cancel.prevent="close" @close="closed"
              @mousedown.self="backdropDown" @click.self="backdropClick">
        <div class="emoji-picker-head">
          <span class="emoji-picker-search-wrap">
            <Icon name="search" :size="14" />
            <input ref="search" v-model="query" type="text" class="emoji-picker-search" placeholder="搜索或输入 emoji 回车"
                   autocomplete="off" spellcheck="false" aria-label="搜索 emoji" @keydown="searchKey">
          </span>
          <button type="button" class="emoji-picker-button" v-tooltip="'从当前结果中随机选一个图标'" :disabled="!visible.length" @click="pickRandom">随机</button>
          <button type="button" class="emoji-picker-button" v-tooltip="'清除图标，恢复默认样式'" @click="reset">恢复默认</button>
        </div>
        <div class="emoji-picker-scroll">
          <section v-for="section in sections" :key="section.title || 'results'" class="emoji-category"
                   :aria-label="section.title || '搜索结果'">
            <div v-if="section.title" class="emoji-category-title">{{ section.title }}</div>
            <div class="emoji-picker-grid">
              <button v-for="cell in section.cells" :key="cell.emoji" type="button" class="emoji-cell"
                      :aria-pressed="selectedEmoji === cell.emoji ? 'true' : 'false'" :aria-label="accessibleName(cell)" v-tooltip="accessibleName(cell)"
                      :tabindex="indexOf(cell) === stop ? 0 : -1" @click="choose(cell.emoji)" @keydown="cellKey($event, indexOf(cell))">
                <EmojiGlyph :value="cell.emoji" :size="20" />
              </button>
            </div>
          </section>
          <p v-if="!visible.length" class="emoji-empty">{{ emptyHint }}</p>
        </div>
      </dialog>
    </Teleport>
  </div>
</template>
