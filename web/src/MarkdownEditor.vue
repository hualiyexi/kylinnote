<script setup lang="ts">
import { computed, getCurrentInstance, nextTick, onBeforeUnmount, onMounted, ref, shallowRef, useId, watch } from 'vue'
import { EditorState, TextSelection } from 'prosemirror-state'
import type { SelectionBookmark } from 'prosemirror-state'
import { EditorView } from 'prosemirror-view'
import Icon from './Icon.vue'
import EditorFormatBar from './EditorFormatBar.vue'
import SeparatorIcon from './markdown/SeparatorIcon.vue'
import { markdownActiveState, markdownCommands, markdownPlugins, type MarkdownCommandName } from './markdown/commands.ts'
import { parseMarkdown, serializeMarkdown } from './markdown/convert.ts'
import { markdownSchema, safeMarkdownHref } from './markdown/schema.ts'
import {
  createLineTarget, lineTargetFromSelection, resolveLineTarget, runLineCommand, type LineTarget,
} from './markdown/lineTools.ts'
import { visibleLineMenuGroups, type LineMenuItem } from './markdown/lineMenu.ts'
import { hasTag, suggestTags, TAG_DELIMITER_RE, tagTone } from './tags.ts'
import { localTime } from './views.ts'

const props = withDefaults(defineProps<{
  modelValue: string
  readonly?: boolean
  placeholder?: string
  overlay?: HTMLElement
  toolbarOpen?: boolean
  tags?: string[]
  tagSuggestions?: string[]
  tagsDisabled?: boolean
  subtaskDisabled?: boolean
}>(), { readonly: false, placeholder: '记录内容…' })
const emit = defineEmits<{
  'update:modelValue': [value: string]
  input: []
  compositionstart: []
  compositionend: []
  navigate: [id: string]
  selectTag: [tag: string]
  attachment: []
  subtask: []
}>()

const instance = getCurrentInstance()
const host = ref<HTMLDivElement>()
const bubbleElement = ref<HTMLDivElement>()
const selectionTools = ref<InstanceType<typeof EditorFormatBar>>()
const tagElement = ref<HTMLDivElement>()
const tagInput = ref<HTMLInputElement>()
const tagAnchor = ref<HTMLElement>()
const tagQuery = ref('')
const linkInput = ref<HTMLInputElement>()
const bubble = ref({ visible: false, left: 0, top: 0, below: false, room: 0, ready: false })
const tagPopup = ref({ left: 0, top: 0, height: 0, ready: false })
const tagTrigger = ref<{ from: number; to: number; query: string }>()
const tagIndex = ref(0)
const tagSearch = computed(() => (tagAnchor.value ? tagQuery.value : tagTrigger.value?.query || '').trim())
const tagActive = computed(() => !!(tagAnchor.value || tagTrigger.value) && !props.tagsDisabled)
const suggestions = computed(() => tagActive.value
  ? suggestTags(props.tagSuggestions || [], props.tags || [], tagSearch.value, 12) : [])
const createTag = computed(() => tagActive.value && !suggestions.value.length &&
  !TAG_DELIMITER_RE.test(tagSearch.value) && !hasTag(props.tags || [], tagSearch.value) ? tagSearch.value : '')
const tagCount = computed(() => suggestions.value.length || (createTag.value ? 1 : 0))
const tagsVisible = computed(() => tagActive.value && (!!tagAnchor.value || tagCount.value > 0))
const tagListId = `tags-${useId()}`
const active = shallowRef<ReturnType<typeof markdownActiveState>>()
const linkOpen = ref(false)
const linkTop = ref(0)
const linkValue = ref('')
const linkError = ref('')
const empty = computed(() => !props.modelValue.trim())
const plusButton = ref<HTMLButtonElement>()
const plusState = ref({ visible: false, left: 0, top: 0, ready: false })
const lineMenuElement = ref<HTMLDivElement>()
const lineMenu = ref({ visible: false, left: 0, top: 0, maxHeight: 0, ready: false })
let view: EditorView | undefined
let composing = false
let linkSelection: SelectionBookmark | undefined
let suppressedSelection = ''
let hoverTarget: LineTarget | undefined
let focusTarget: LineTarget | undefined
let tagTarget: LineTarget | undefined
let plusTarget: LineTarget | undefined
let lineMenuTarget: LineTarget | undefined
let lineMenuAnchor: { left: number; top: number; right: number; bottom: number } | null = null
let lineMenuReturnFocus: HTMLElement | null = null
let lastPointer: { x: number; y: number } | null = null
let pointerFrame = 0
let hoverHideTimer = 0
const PLUS_SIZE = 20
const LINE_MENU_GAP = 6

function hasHostListener(name: 'attachment' | 'subtask' | 'selectTag') {
  const key = `on${name.charAt(0).toUpperCase()}${name.slice(1)}`
  return typeof instance?.vnode.props?.[key] === 'function'
}

const lineMenuGroups = computed(() => visibleLineMenuGroups({
  attachment: hasHostListener('attachment'),
  subtask: !props.subtaskDisabled && hasHostListener('subtask'),
  tag: props.tags !== undefined && !props.tagsDisabled && hasHostListener('selectTag'),
}))

function checklistNodeView(node: import('prosemirror-model').Node, editor: EditorView, getPos: () => number | undefined) {
  if (node.attrs.checked === null) {
    const dom = document.createElement('li')
    return {
      dom,
      contentDOM: dom,
      update(updated: import('prosemirror-model').Node) {
        if (updated.type !== node.type || updated.attrs.checked !== null) return false
        node = updated
        return true
      },
    }
  }
  const dom = document.createElement('li')
  dom.className = 'md-checklist-item'
  const box = document.createElement('span')
  box.className = 'md-check-box'
  box.contentEditable = 'false'
  box.setAttribute('role', 'checkbox')
  box.tabIndex = 0
  const contentDOM = document.createElement('div')
  contentDOM.className = 'md-check-content'
  dom.append(box, contentDOM)
  const sync = () => {
    const checked = node.attrs.checked === true
    dom.setAttribute('data-checked', checked ? 'true' : 'false')
    box.setAttribute('aria-checked', checked ? 'true' : 'false')
    box.textContent = checked ? '✓' : ''
  }
  const toggle = (event: Event) => {
    event.preventDefault()
    event.stopPropagation()
    if (!editor.editable) return
    const pos = getPos()
    if (pos == null) return
    editor.dispatch(editor.state.tr.setNodeMarkup(pos, undefined, { ...node.attrs, checked: !node.attrs.checked }))
  }
  box.addEventListener('mousedown', toggle)
  box.addEventListener('keydown', event => {
    if (event.key === ' ' || event.key === 'Enter') toggle(event)
  })
  sync()
  return {
    dom,
    contentDOM,
    update(updated: import('prosemirror-model').Node) {
      if (updated.type !== node.type) return false
      node = updated
      sync()
      return true
    },
  }
}

function currentMarkdown() {
  return view ? serializeMarkdown(view.state.doc) : ''
}

function overlayBounds() {
  if (!props.overlay) return
  const rect = props.overlay.getBoundingClientRect()
  const left = rect.left + props.overlay.clientLeft
  const top = rect.top + props.overlay.clientTop
  return { x: left, y: top, left: Math.max(4, left + 4), top: Math.max(4, top + 4),
    right: Math.min(window.innerWidth - 4, rect.right - 4), bottom: Math.min(window.innerHeight - 4, rect.bottom - 4) }
}

function updateFocusTarget() {
  if (!view) {
    focusTarget = undefined
    return
  }
  focusTarget = lineTargetFromSelection(view.state) || undefined
}

function nearestLinePos(clientY: number): number | null {
  if (!view) return null
  let bestPos: number | null = null
  let bestDistance = Infinity
  view.state.doc.descendants((node, pos) => {
    if (!node.isTextblock) return true
    let top = 0
    let bottom = 0
    let measured = false
    const dom = view?.nodeDOM(pos)
    if (dom instanceof Element) {
      const rect = dom.getBoundingClientRect()
      if (rect.height > 0 || rect.width > 0) {
        top = rect.top
        bottom = rect.bottom
        measured = true
      }
    }
    if (!measured) {
      try {
        const coords = view?.coordsAtPos(pos + 1, 1)
        if (!coords) return false
        top = coords.top
        bottom = coords.bottom
      } catch (_error) {
        return false
      }
    }
    let distance = 0
    if (clientY < top) distance = top - clientY
    else if (clientY > bottom) distance = clientY - bottom
    if (distance < bestDistance) {
      bestDistance = distance
      bestPos = pos + 1
    }
    return false
  })
  return bestPos != null && bestDistance <= 32 ? bestPos : null
}

function lineTargetAtPoint(clientX: number, clientY: number): LineTarget | null {
  if (!view) return null
  const rect = view.dom.getBoundingClientRect()
  if (rect.width <= 0 && rect.height <= 0) return null
  if (clientY < rect.top - 2 || clientY > rect.bottom + 2) return null
  const minX = rect.left + 1
  const maxX = Math.max(minX, rect.right - 1)
  const x = Math.max(minX, Math.min(maxX, clientX))
  let pos: number | null = null
  try {
    const hit = view.posAtCoords({ left: x, top: clientY })
    if (hit) pos = hit.pos
  } catch (_error) {
    pos = null
  }
  if (pos == null) pos = nearestLinePos(clientY)
  if (pos == null) return null
  return createLineTarget(view.state.doc, pos)
}

function measureLineTarget(target: LineTarget): { left: number; top: number; centerY: number } | null {
  if (!view || !props.overlay) return null
  const bounds = overlayBounds()
  const scroll = host.value?.closest('.detail-scroll')?.getBoundingClientRect()
  if (!bounds || !scroll) return null
  const resolved = resolveLineTarget(view.state.doc, target)
  if (!resolved) return null
  let coords: { top: number; bottom: number; left: number; right: number } | null = null
  try {
    coords = view.coordsAtPos(resolved.linePos, 1)
  } catch (_error) {
    coords = null
  }
  let lineTop = 0
  let lineBottom = 0
  if (coords && coords.bottom > coords.top) {
    lineTop = coords.top
    lineBottom = coords.bottom
  } else {
    const dom = view.nodeDOM(resolved.block.pos)
    if (!(dom instanceof Element)) return null
    const rect = dom.getBoundingClientRect()
    const computed = window.getComputedStyle(dom)
    const lineHeight = parseFloat(computed.lineHeight) || parseFloat(window.getComputedStyle(view.dom).lineHeight) || 21
    const height = rect.height > 0 ? Math.min(rect.height, lineHeight) : lineHeight
    lineTop = rect.top
    lineBottom = rect.top + height
  }
  if (lineBottom <= scroll.top + 1 || lineTop >= scroll.bottom - 1) return null
  const centerY = (lineTop + lineBottom) / 2
  if (centerY < scroll.top || centerY > scroll.bottom) return null
  const editorRect = view.dom.getBoundingClientRect()
  let left = editorRect.left - bounds.x - PLUS_SIZE - 2
  if (left < 2) left = 2
  const maxLeft = bounds.right - bounds.x - PLUS_SIZE - 2
  if (left > maxLeft) left = Math.max(2, maxLeft)
  let top = centerY - bounds.y - PLUS_SIZE / 2
  const maxTop = bounds.bottom - bounds.y - PLUS_SIZE - 2
  if (top < 2) top = 2
  if (top > maxTop) top = Math.max(2, maxTop)
  return { left, top, centerY }
}

function setPlusState(visible: boolean, left = 0, top = 0) {
  const current = plusState.value
  if (current.visible === visible && current.left === left && current.top === top) return
  plusState.value = { visible, left, top, ready: visible }
}

function refreshPlus() {
  if (!view || !props.overlay) {
    plusTarget = undefined
    setPlusState(false)
    return
  }
  const selection = view.state.selection
  const tagFromLine = !!tagAnchor.value && tagAnchor.value === plusButton.value && !!tagTarget
  const blocked = props.readonly || composing || view.composing || linkOpen.value || props.toolbarOpen ||
    !selection.empty || ((!!tagAnchor.value || !!tagTrigger.value) && !tagFromLine)
  if (blocked) {
    if (lineMenu.value.visible) closeLineMenu(false, false)
    plusTarget = undefined
    setPlusState(false)
    return
  }
  let target: LineTarget | undefined
  if (lineMenu.value.visible && lineMenuTarget) target = lineMenuTarget
  else if (tagFromLine) target = tagTarget
  else if (hoverTarget) target = hoverTarget
  else if (view.hasFocus() && focusTarget) target = focusTarget
  else if (document.activeElement === plusButton.value && plusTarget) target = plusTarget
  if (!target && view.hasFocus()) target = lineTargetFromSelection(view.state) || undefined
  if (!target) {
    plusTarget = undefined
    setPlusState(false)
    return
  }
  const measured = measureLineTarget(target)
  if (!measured) {
    plusTarget = undefined
    setPlusState(false)
    return
  }
  plusTarget = target
  setPlusState(true, measured.left, measured.top)
}

function cancelHoverHide() {
  if (!hoverHideTimer) return
  window.clearTimeout(hoverHideTimer)
  hoverHideTimer = 0
}

function scheduleHoverHide() {
  cancelHoverHide()
  hoverHideTimer = window.setTimeout(() => {
    hoverHideTimer = 0
    if (lineMenu.value.visible) return
    hoverTarget = undefined
    lastPointer = null
    refreshPlus()
  }, 140)
}

function processPointerMove() {
  pointerFrame = 0
  if (!view || props.readonly || composing || view.composing || linkOpen.value || props.toolbarOpen) {
    hoverTarget = undefined
    refreshPlus()
    return
  }
  if (lineMenu.value.visible || !lastPointer) return
  hoverTarget = lineTargetAtPoint(lastPointer.x, lastPointer.y) || undefined
  refreshPlus()
}

function schedulePointerUpdate() {
  if (pointerFrame) return
  pointerFrame = window.requestAnimationFrame(processPointerMove)
}

function onHostPointerMove(event: PointerEvent) {
  if (event.pointerType === 'touch') return
  lastPointer = { x: event.clientX, y: event.clientY }
  cancelHoverHide()
  if (lineMenu.value.visible) return
  schedulePointerUpdate()
}

function onHostPointerEnter(event: PointerEvent) {
  cancelHoverHide()
  onHostPointerMove(event)
}

function onHostPointerLeave() {
  scheduleHoverHide()
}

function onPlusPointerEnter() {
  cancelHoverHide()
}

function onPlusPointerLeave() {
  scheduleHoverHide()
}

function onPlusFocus() {
  refreshPlus()
}

function onPlusBlur() {
  void nextTick(refreshPlus)
}

function menuItemButtons(): HTMLButtonElement[] {
  if (!lineMenuElement.value) return []
  return Array.from(lineMenuElement.value.querySelectorAll<HTMLButtonElement>('button[role="menuitem"]:not(:disabled)'))
}

function focusMenuItem(index: number) {
  const buttons = menuItemButtons()
  if (!buttons.length) return
  const button = buttons[(index + buttons.length) % buttons.length]
  button.focus()
  button.scrollIntoView({ block: 'nearest' })
}

function positionLineMenu() {
  const element = lineMenuElement.value
  const anchor = lineMenuAnchor
  const bounds = overlayBounds()
  const scroll = host.value?.closest('.detail-scroll')?.getBoundingClientRect()
  if (!element || !anchor || !bounds || !scroll) {
    closeLineMenu(false)
    return
  }
  if (anchor.bottom <= scroll.top || anchor.top >= scroll.bottom) {
    closeLineMenu(false)
    return
  }
  const width = element.offsetWidth || 176
  const desired = element.offsetHeight || element.scrollHeight + 2
  const below = bounds.bottom - anchor.bottom - LINE_MENU_GAP
  const above = anchor.top - bounds.top - LINE_MENU_GAP
  const flip = below < Math.min(desired, 90) && above > below
  const room = Math.max(0, flip ? above : below)
  if (room < 32) {
    closeLineMenu(false)
    return
  }
  const height = Math.min(desired, room)
  let left = anchor.right + 4 - bounds.x
  left = Math.max(bounds.left - bounds.x, Math.min(bounds.right - bounds.x - width, left))
  let top = (flip ? anchor.top - LINE_MENU_GAP - height : anchor.bottom + LINE_MENU_GAP) - bounds.y
  top = Math.max(bounds.top - bounds.y, Math.min(bounds.bottom - bounds.y - height, top))
  lineMenu.value = { visible: true, left, top, maxHeight: height, ready: true }
}

function openLineMenu() {
  if (!view || !props.overlay || props.readonly || composing || view.composing || linkOpen.value || props.toolbarOpen) return
  if (!plusTarget || !plusButton.value || !view.state.selection.empty) return
  if (!resolveLineTarget(view.state.doc, plusTarget)) return
  const anchorRect = plusButton.value.getBoundingClientRect()
  lineMenuReturnFocus = document.activeElement instanceof HTMLElement ? document.activeElement : null
  lineMenuTarget = plusTarget
  lineMenuAnchor = { left: anchorRect.left, top: anchorRect.top, right: anchorRect.right, bottom: anchorRect.bottom }
  lineMenu.value = { visible: true, left: 0, top: 0, maxHeight: 0, ready: false }
  hoverTarget = undefined
  cancelHoverHide()
  hideBubble()
  closeTags()
  refreshPlus()
  void nextTick(() => {
    if (!lineMenu.value.visible) return
    positionLineMenu()
    if (!lineMenu.value.visible) return
    void nextTick(() => {
      if (lineMenu.value.visible) focusMenuItem(0)
    })
  })
}

function closeLineMenu(restoreFocus = false, refresh = true) {
  const wasOpen = lineMenu.value.visible || !!lineMenuTarget
  const previous = lineMenuReturnFocus
  lineMenu.value = { visible: false, left: 0, top: 0, maxHeight: 0, ready: false }
  lineMenuTarget = undefined
  lineMenuAnchor = null
  lineMenuReturnFocus = null
  if (!wasOpen) return false
  if (restoreFocus) {
    if (previous && previous.isConnected && previous !== document.body) previous.focus({ preventScroll: true })
    else view?.focus()
  }
  if (refresh) refreshPlus()
  return true
}

function toggleLineMenu() {
  if (lineMenu.value.visible) {
    closeLineMenu(true)
    return
  }
  openLineMenu()
}

function lineMenuKeydown(event: KeyboardEvent) {
  if (!lineMenu.value.visible || event.isComposing || event.keyCode === 229) return
  const buttons = menuItemButtons()
  if (event.key === 'ArrowDown' || event.key === 'ArrowUp') {
    event.preventDefault()
    event.stopPropagation()
    if (!buttons.length) return
    const current = buttons.indexOf(document.activeElement as HTMLButtonElement)
    const step = event.key === 'ArrowDown' ? 1 : -1
    const next = current < 0 ? (step > 0 ? 0 : buttons.length - 1) : (current + step + buttons.length) % buttons.length
    focusMenuItem(next)
    return
  }
  if (event.key === 'Home' || event.key === 'End') {
    event.preventDefault()
    event.stopPropagation()
    if (!buttons.length) return
    focusMenuItem(event.key === 'Home' ? 0 : buttons.length - 1)
    return
  }
  if (event.key === 'Escape' || event.key === 'Esc') {
    event.preventDefault()
    event.stopPropagation()
    closeLineMenu(true)
    return
  }
  if (event.key === 'Tab') {
    event.preventDefault()
    event.stopPropagation()
    closeLineMenu(false)
    view?.focus()
  }
}

function runLineMenuItem(item: LineMenuItem) {
  if (!view || !lineMenuTarget) return
  const target = lineMenuTarget
  if (item.command) {
    if (props.readonly || composing || view.composing) {
      closeLineMenu(true)
      return
    }
    closeLineMenu(false, false)
    hoverTarget = undefined
    const result = runLineCommand(view.state, target, markdownCommands[item.command]())
    if (result.handled && result.transaction && result.transaction.docChanged) view.dispatch(result.transaction)
    view.focus()
    active.value = markdownActiveState(view.state)
    updateFocusTarget()
    updateBubble()
    refreshPlus()
    return
  }
  if (item.action === 'attachment') {
    closeLineMenu(false)
    hoverTarget = undefined
    refreshPlus()
    emit('attachment')
    view.focus()
    return
  }
  if (item.action === 'subtask') {
    closeLineMenu(false)
    hoverTarget = undefined
    refreshPlus()
    emit('subtask')
    return
  }
  if (item.action === 'tag') {
    const anchor = plusButton.value
    if (!anchor || props.readonly || composing || view.composing || props.tagsDisabled) {
      closeLineMenu(true)
      return
    }
    tagTarget = target
    closeLineMenu(false, false)
    hoverTarget = undefined
    startTag(anchor)
    if (tagAnchor.value === anchor) refreshPlus()
    else {
      tagTarget = undefined
      refreshPlus()
    }
    return
  }
  closeLineMenu(false)
}

function closeLineOutside(event: Event) {
  if (!lineMenu.value.visible || !(event.target instanceof Node)) return
  if (lineMenuElement.value?.contains(event.target) || plusButton.value?.contains(event.target)) return
  closeLineMenu(false)
}

function hideBubble() {
  bubble.value.visible = false
  bubble.value.ready = false
}

function updateBubble() {
  if (!view || props.readonly || props.toolbarOpen || tagAnchor.value || lineMenu.value.visible || composing || view.composing || linkOpen.value ||
      view.state.selection.empty || !(view.hasFocus() || bubbleElement.value?.contains(document.activeElement))) {
    hideBubble()
    return
  }
  const { from, to } = view.state.selection
  if (suppressedSelection === `${from}:${to}`) return
  bubble.value.visible = true
  void nextTick(() => {
    if (!view || !bubble.value.visible || !bubbleElement.value) return
    const bounds = overlayBounds()
    const scroll = host.value?.closest('.detail-scroll')?.getBoundingClientRect()
    if (!bounds || !scroll) return hideBubble()
    const selection = view.state.selection
    const start = view.coordsAtPos(selection.from, 1)
    const end = view.coordsAtPos(selection.to, -1)
    const top = Math.min(start.top, end.top)
    const bottom = Math.max(start.bottom, end.bottom)
    if (bottom <= scroll.top || top >= scroll.bottom) return hideBubble()
    const { offsetWidth: width, offsetHeight: height } = bubbleElement.value
    const above = top - height - 8
    const below = bottom + 8
    const y = above >= bounds.top ? above : below + height <= bounds.bottom ? below : null
    if (y === null) return hideBubble()
    const center = (start.left + end.right) / 2
    const x = Math.max(bounds.left, Math.min(bounds.right - width, center - width / 2))
    const opensDown = y === below
    bubble.value = { visible: true, ready: true, left: x - bounds.x, top: y - bounds.y, below: opensDown,
      room: Math.max(0, (opensDown ? bounds.bottom - y - height : y - bounds.top) - 10) }
  })
}

function closeTags(returnFocus = false, refresh = true) {
  const anchor = tagAnchor.value
  const wasLineAnchor = !!anchor && anchor === plusButton.value
  tagAnchor.value = undefined
  tagQuery.value = ''
  tagTrigger.value = undefined
  tagPopup.value.ready = false
  if (wasLineAnchor) tagTarget = undefined
  if (returnFocus) {
    if (wasLineAnchor) view?.focus()
    else anchor?.focus({ preventScroll: true })
  }
  if (refresh) refreshPlus()
}

function closeTagOutside(event: Event) {
  if (!tagAnchor.value || !(event.target instanceof Node)) return
  if (!tagAnchor.value.contains(event.target) && !tagElement.value?.contains(event.target)) closeTags()
}

function positionTags() {
  void nextTick(() => {
    if (!view || !tagElement.value) return
    const bounds = overlayBounds()
    const scroll = host.value?.closest('.detail-scroll')?.getBoundingClientRect()
    if (!bounds || !scroll) return closeTags()
    const anchor = tagAnchor.value?.getBoundingClientRect() || (tagTrigger.value && view.coordsAtPos(tagTrigger.value.from, 1))
    if (!anchor || anchor.bottom <= scroll.top || anchor.top >= scroll.bottom) return closeTags()
    const width = tagElement.value.offsetWidth
    const desired = Math.min(tagElement.value.scrollHeight + 2, 232)
    const below = Math.max(0, bounds.bottom - anchor.bottom - 6)
    const above = Math.max(0, anchor.top - bounds.top - 6)
    const flip = below < Math.min(desired, 68) && above > below
    const height = Math.min(desired, flip ? above : below)
    if (height < 30) return closeTags()
    const x = Math.max(bounds.left, Math.min(bounds.right - width, anchor.left))
    tagPopup.value = { left: x - bounds.x, top: (flip ? anchor.top - 6 - height : anchor.bottom + 6) - bounds.y,
      height, ready: true }
  })
}

function updateTags(typed = false) {
  if (tagAnchor.value) return
  if (!view || !view.hasFocus() || !props.tags || !props.overlay || props.readonly || props.tagsDisabled || props.toolbarOpen ||
      lineMenu.value.visible || composing || view.composing || linkOpen.value || !view.state.selection.empty) return closeTags()
  const { $from } = view.state.selection
  if ($from.parent.type.spec.code || markdownSchema.marks.code.isInSet($from.marks())) return closeTags()
  const prefix = $from.parent.textBetween(0, $from.parentOffset, '', '\ufffc')
  const match = /(?:^|[\s\p{Ps}\p{Pi}，。；、：！？])([#＃])([\p{L}\p{N}\p{M}_/.-]{0,64})$/u.exec(prefix)
  if (!match) return closeTags()
  const entry = { from: $from.pos - match[2].length - 1, to: $from.pos, query: match[2] }
  if (!typed && (tagTrigger.value?.from !== entry.from || tagTrigger.value.to !== entry.to)) return closeTags()
  if (tagTrigger.value?.query !== entry.query) tagIndex.value = 0
  tagTrigger.value = entry
  positionTags()
}

function chooseTag(tag: string) {
  if (!view || props.readonly || props.tagsDisabled) return
  if (tagAnchor.value) {
    closeTags(true)
    emit('selectTag', tag)
    return
  }
  if (!tagTrigger.value) return
  const { from, to } = tagTrigger.value
  closeTags()
  view.dispatch(view.state.tr.delete(from, to))
  emit('selectTag', tag)
  view.focus()
}

function tagKeydown(event: KeyboardEvent) {
  if (!tagCount.value || !tagActive.value || event.isComposing || event.keyCode === 229) return false
  if (event.key === 'ArrowDown' || event.key === 'ArrowUp') {
    tagIndex.value = (tagIndex.value + (event.key === 'ArrowDown' ? 1 : tagCount.value - 1)) % tagCount.value
    void nextTick(() => tagElement.value?.querySelector('[aria-selected="true"]')?.scrollIntoView({ block: 'nearest' }))
    return true
  }
  if (event.key !== 'Enter' && (tagAnchor.value || event.key !== 'Tab')) return false
  const selected = suggestions.value[tagIndex.value] || createTag.value
  if (!selected) return false
  chooseTag(selected)
  return true
}

function selectionChanged() {
  if (linkOpen.value) return
  if (view && suppressedSelection !== `${view.state.selection.from}:${view.state.selection.to}`) suppressedSelection = ''
  active.value = view && markdownActiveState(view.state)
  if (lineMenu.value.visible && view && !view.state.selection.empty) closeLineMenu(false, false)
  updateFocusTarget()
  updateTags()
  updateBubble()
  refreshPlus()
}

function format(name: MarkdownCommandName) {
  if (!view || props.readonly || composing || view.composing) return
  closeLineMenu(false, false)
  markdownCommands[name]()(view.state, view.dispatch)
  view.focus()
  updateBubble()
  updateFocusTarget()
  refreshPlus()
}

function insertDate(kind: 'date' | 'time' | 'datetime') {
  if (!view || props.readonly || composing || view.composing) return
  closeLineMenu(false, false)
  const { date, time } = localTime(Date.now())
  view.dispatch(view.state.tr.insertText(kind === 'date' ? date : kind === 'time' ? time : `${date} ${time}`))
  view.focus()
  updateFocusTarget()
  refreshPlus()
}

function openLink() {
  if (!view || props.readonly || composing || view.composing) return
  closeLineMenu(false, false)
  const bounds = overlayBounds()
  if (!bounds) return
  const selection = view.state.selection
  const caret = view.coordsAtPos(selection.to, -1)
  linkTop.value = Math.max(bounds.top, Math.min(caret.bottom + 8, bounds.bottom - 85)) - bounds.y
  linkSelection = selection.getBookmark()
  linkValue.value = ''
  linkError.value = ''
  const marks = selection.$from.marks()
  const existing = markdownSchema.marks.link.isInSet(marks)
  if (existing) linkValue.value = existing.attrs.href || ''
  linkOpen.value = true
  closeTags()
  hideBubble()
  refreshPlus()
  void nextTick(() => {
    linkInput.value?.focus()
    linkInput.value?.select()
  })
}

function closeLink() {
  linkOpen.value = false
  linkSelection = undefined
  linkError.value = ''
  view?.focus()
  updateFocusTarget()
  refreshPlus()
}

function applyLink() {
  if (!view || !linkSelection || props.readonly) return
  const href = safeMarkdownHref(linkValue.value)
  if (linkValue.value.trim() && !href) {
    linkError.value = '仅支持 HTTP、HTTPS、mailto 或内部任务链接。'
    return
  }
  const type = markdownSchema.marks.link
  const { from, to } = linkSelection.resolve(view.state.doc)
  const tr = view.state.tr.setSelection(TextSelection.create(view.state.doc, from, to))
  if (from === to && href) tr.replaceSelectionWith(markdownSchema.text(href, [type.create({ href })]), false)
  else if (href) tr.addMark(from, to, type.create({ href }))
  else tr.removeMark(from, to, type)
  view.dispatch(tr)
  closeLink()
}

function hideOnScroll(event: Event) {
  if (event.target instanceof Node) {
    if (bubbleElement.value?.contains(event.target) || tagElement.value?.contains(event.target) ||
        lineMenuElement.value?.contains(event.target)) return
  }
  if (lineMenu.value.visible) closeLineMenu(false, false)
  if (view) suppressedSelection = `${view.state.selection.from}:${view.state.selection.to}`
  hideBubble()
  closeTags(false, false)
  if (lastPointer && !props.readonly && !composing && view && !view.composing) {
    hoverTarget = lineTargetAtPoint(lastPointer.x, lastPointer.y) || undefined
  } else {
    hoverTarget = undefined
  }
  refreshPlus()
}

function escapeEditor(event: KeyboardEvent) {
  if (event.isComposing || event.keyCode === 229) return
  if (lineMenu.value.visible) {
    event.preventDefault()
    event.stopPropagation()
    closeLineMenu(true)
    return
  }
  selectionTools.value?.handleEscape(event)
  if (event.defaultPrevented || !(linkOpen.value || bubble.value.visible || tagsVisible.value)) return
  event.preventDefault()
  event.stopPropagation()
  if (linkOpen.value) closeLink()
  else if (tagsVisible.value) closeTags(true)
  else {
    if (view) suppressedSelection = `${view.state.selection.from}:${view.state.selection.to}`
    hideBubble()
    view?.focus()
  }
}

function focus() {
  view?.focus()
}

function startTag(anchor: HTMLElement) {
  if (!view || props.readonly || props.tagsDisabled || composing || view.composing) return
  if (lineMenu.value.visible) closeLineMenu(false, false)
  if (anchor !== plusButton.value) tagTarget = undefined
  const wasOpen = tagAnchor.value === anchor
  closeTags()
  if (wasOpen) return
  tagAnchor.value = anchor
  tagIndex.value = 0
  hideBubble()
  positionTags()
  refreshPlus()
}

function startComposition() {
  composing = true
  if (lineMenu.value.visible) closeLineMenu(false, false)
  closeTags()
  hideBubble()
  hoverTarget = undefined
  refreshPlus()
  emit('compositionstart')
}

function endComposition() {
  composing = false
  emit('compositionend')
  requestAnimationFrame(() => {
    updateTags(true)
    updateFocusTarget()
    refreshPlus()
  })
}

onMounted(() => {
  if (!host.value) return
  view = new EditorView(host.value, {
    state: EditorState.create({ doc: parseMarkdown(props.modelValue), plugins: markdownPlugins() }),
    editable: () => !props.readonly,
    attributes: { class: 'md-prosemirror', role: 'textbox', 'aria-label': '说明', 'aria-multiline': 'true', translate: 'no' },
    nodeViews: { list_item: checklistNodeView },
    dispatchTransaction(transaction) {
      if (!view) return
      linkSelection = linkSelection?.map(transaction.mapping)
      view.updateState(view.state.apply(transaction))
      if (transaction.docChanged) {
        if (lineMenu.value.visible) closeLineMenu(false, false)
        hoverTarget = undefined
        emit('update:modelValue', currentMarkdown())
        emit('input')
      }
      active.value = markdownActiveState(view.state)
      if (transaction.selectionSet || transaction.docChanged) {
        if (transaction.docChanged || suppressedSelection !== `${view.state.selection.from}:${view.state.selection.to}`) suppressedSelection = ''
        updateFocusTarget()
        updateTags(transaction.docChanged)
        updateBubble()
        refreshPlus()
      } else if (lineMenu.value.visible) {
        refreshPlus()
      }
    },
    handleKeyDown(_editor, event) {
      return tagKeydown(event)
    },
    handlePaste(editor, event) {
      // Rich HTML from other applications is deliberately reduced to plain text.
      // Ordinary Markdown/plain-text paste still follows ProseMirror's parser.
      if (!event.clipboardData?.getData('text/html')) return false
      const text = event.clipboardData.getData('text/plain')
      if (!text) return true
      editor.dispatch(editor.state.tr.insertText(text))
      return true
    },
    handleDOMEvents: {
      focus() {
        updateFocusTarget()
        refreshPlus()
        return false
      },
      click(_editor, event) {
        const target = event.target
        const anchor = target instanceof Element ? target.closest('a[href]') : null
        const match = anchor && /^kl:([0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12})$/i.exec(anchor.getAttribute('href') || '')
        if (!match) return false
        event.preventDefault()
        event.stopPropagation()
        emit('navigate', match[1])
        return true
      },
      blur(_editor, event) {
        const nextTarget = event.relatedTarget instanceof Node ? event.relatedTarget : null
        if (!(nextTarget && bubbleElement.value?.contains(nextTarget))) hideBubble()
        if (!tagAnchor.value) closeTags(false, false)
        if (!(nextTarget && (plusButton.value?.contains(nextTarget) || lineMenuElement.value?.contains(nextTarget)))) {
          refreshPlus()
        }
        return false
      },
    },
  })
  active.value = markdownActiveState(view.state)
  updateFocusTarget()
  refreshPlus()
  document.addEventListener('selectionchange', selectionChanged)
  document.addEventListener('pointerdown', closeTagOutside, true)
  document.addEventListener('pointerdown', closeLineOutside, true)
  document.addEventListener('focusin', closeTagOutside, true)
  document.addEventListener('focusin', closeLineOutside, true)
  document.addEventListener('scroll', hideOnScroll, true)
  window.addEventListener('resize', hideOnScroll)
})

watch(() => props.modelValue, value => {
  if (!view || value === currentMarkdown()) return
  closeLineMenu(false, false)
  hoverTarget = undefined
  tagTarget = undefined
  view.updateState(EditorState.create({ doc: parseMarkdown(value), plugins: markdownPlugins() }))
  active.value = markdownActiveState(view.state)
  updateFocusTarget()
  closeTags()
  if (linkOpen.value) closeLink()
  updateBubble()
  refreshPlus()
})

watch(() => props.readonly, () => {
  view?.setProps({ editable: () => !props.readonly })
  if (props.readonly) {
    if (lineMenu.value.visible) closeLineMenu(false, false)
    hoverTarget = undefined
    if (linkOpen.value) closeLink()
  }
  updateTags()
  updateBubble()
  updateFocusTarget()
  refreshPlus()
})
watch(() => props.toolbarOpen, () => {
  if (props.toolbarOpen && lineMenu.value.visible) closeLineMenu(false, false)
  closeTags()
  updateBubble()
  refreshPlus()
})
watch(() => props.tagsDisabled, disabled => {
  if (disabled) closeTags()
  refreshPlus()
})
watch(tagSearch, () => { tagIndex.value = 0 })
watch(() => tagPopup.value.ready, ready => {
  if (ready && tagAnchor.value) tagInput.value?.focus({ preventScroll: true })
}, { flush: 'post' })
watch(tagCount, count => {
  if (tagIndex.value >= count) tagIndex.value = 0
  positionTags()
})

onBeforeUnmount(() => {
  if (pointerFrame) window.cancelAnimationFrame(pointerFrame)
  pointerFrame = 0
  cancelHoverHide()
  document.removeEventListener('selectionchange', selectionChanged)
  document.removeEventListener('pointerdown', closeTagOutside, true)
  document.removeEventListener('pointerdown', closeLineOutside, true)
  document.removeEventListener('focusin', closeTagOutside, true)
  document.removeEventListener('focusin', closeLineOutside, true)
  document.removeEventListener('scroll', hideOnScroll, true)
  window.removeEventListener('resize', hideOnScroll)
  view?.destroy()
  view = undefined
})

defineExpose({ focus, format, active, openLink, insertDate, startTag, tagAnchor, escapeEditor })
</script>

<template>
  <div class="md-editor-wrap" :class="{ readonly: props.readonly }">
    <div ref="host" class="md-editor-host" :class="{ 'is-empty': empty }" :data-placeholder="props.placeholder"
         @compositionstart="startComposition" @compositionend="endComposition"
         @pointermove="onHostPointerMove" @pointerenter="onHostPointerEnter"
         @pointerleave="onHostPointerLeave" @pointercancel="onHostPointerLeave"></div>
    <Teleport v-if="props.overlay" :to="props.overlay">
      <button v-if="plusState.visible" ref="plusButton" type="button" class="md-line-plus"
              :style="{ left: `${plusState.left}px`, top: `${plusState.top}px`, visibility: plusState.ready ? 'visible' : 'hidden' }"
              aria-label="添加或转换当前行" aria-haspopup="menu" :aria-expanded="lineMenu.visible"
              @mousedown.prevent @click="toggleLineMenu"
              @pointerenter="onPlusPointerEnter" @pointerleave="onPlusPointerLeave"
              @focus="onPlusFocus" @blur="onPlusBlur">
        <Icon name="plus" :size="14" />
      </button>
      <div v-if="lineMenu.visible" ref="lineMenuElement" class="md-line-menu"
           :style="{ left: `${lineMenu.left}px`, top: `${lineMenu.top}px`, maxHeight: lineMenu.ready ? `${lineMenu.maxHeight}px` : 'none', visibility: lineMenu.ready ? 'visible' : 'hidden' }"
           role="menu" aria-label="当前行操作" @mousedown.prevent @keydown="lineMenuKeydown">
        <template v-for="(group, groupIndex) in lineMenuGroups" :key="group.id">
          <div v-if="groupIndex > 0" class="md-line-menu-divider" role="separator"></div>
          <div class="md-line-menu-group" role="group" :aria-label="group.label">
            <button v-for="item in group.items" :key="item.id" type="button" role="menuitem" tabindex="-1"
                    :aria-label="item.label" @click="runLineMenuItem(item)">
              <SeparatorIcon v-if="item.icon === 'separator'" :size="16" />
              <Icon v-else :name="item.icon" :size="16" />
              <span>{{ item.label }}</span>
            </button>
          </div>
        </template>
      </div>
      <div v-if="bubble.visible" ref="bubbleElement" class="md-selection-bubble"
           :style="{ left: `${bubble.left}px`, top: `${bubble.top}px`, visibility: bubble.ready ? 'visible' : 'hidden', '--editor-tools-room': `${bubble.room}px` }"
           @focusout="selectionChanged">
        <EditorFormatBar ref="selectionTools" selection :active="active" :opens-down="bubble.below" @command="format" @link="openLink" />
      </div>
      <div v-if="tagsVisible" ref="tagElement" class="md-tag-picker"
           :style="{ left: `${tagPopup.left}px`, top: `${tagPopup.top}px`, maxHeight: tagPopup.ready ? `${tagPopup.height}px` : '', visibility: tagPopup.ready ? 'visible' : 'hidden' }">
        <input v-if="tagAnchor" ref="tagInput" v-model="tagQuery" class="md-tag-search" type="text" maxlength="64"
               role="combobox" aria-autocomplete="list" aria-expanded="true" aria-label="搜索或创建标签"
               :aria-controls="tagListId" :aria-activedescendant="tagCount ? `${tagListId}-${tagIndex}` : undefined"
               placeholder="搜索或创建标签" autocomplete="off" spellcheck="false"
               @keydown="event => { if (tagKeydown(event)) event.preventDefault() }">
        <div :id="tagListId" role="listbox" :aria-label="tagAnchor ? '可选标签' : '正文标签建议'" @mousedown.prevent>
          <button v-for="(tag, index) in suggestions" :id="`${tagListId}-${index}`" :key="tag" type="button"
                  role="option" tabindex="-1" :aria-selected="tagIndex === index" @mouseenter="tagIndex = index" @click="chooseTag(tag)">
            <Icon name="tag" :size="16" /><span class="tag-chip" :data-tone="tagTone(tag)"><span class="tag-chip-text">{{ tag }}</span></span>
          </button>
          <button v-if="createTag" :id="`${tagListId}-0`" type="button" role="option" tabindex="-1" aria-selected="true" @click="chooseTag(createTag)">
            <Icon name="plus" :size="16" /><span class="ellipsis">创建标签 “{{ createTag }}”</span>
          </button>
        </div>
        <small v-if="!tagCount" class="md-tag-empty" role="status">{{ tagSearch ? '没有可添加的标签' : '输入名称创建标签' }}</small>
      </div>
      <form v-if="linkOpen" class="md-link-editor" :style="{ top: `${linkTop}px` }" @submit.prevent="applyLink" @mousedown.stop>
        <input ref="linkInput" v-model="linkValue" class="md-link-input" aria-label="链接地址" placeholder="https://example.com" autocomplete="off">
        <button type="submit" class="text-action">保存</button>
        <button type="button" class="text-action" @click="closeLink">取消</button>
        <p v-if="linkError" class="error" role="alert">{{ linkError }}</p>
      </form>
    </Teleport>
  </div>
</template>

<style>
.md-editor-wrap { position: relative; min-width: 0; }
.md-editor-host { position: relative; }
.md-editor-host.is-empty::before {
  content: attr(data-placeholder); position: absolute; top: 0; left: 0; color: var(--secondary); pointer-events: none;
}
.md-prosemirror { outline: none; min-height: 21px; font-size: 14px; line-height: 21px; white-space: pre-wrap; overflow-wrap: break-word; }
.md-prosemirror p { margin: 0 0 8px; }
.md-prosemirror > p:last-child { margin-bottom: 0; }
.md-prosemirror h1, .md-prosemirror h2, .md-prosemirror h3, .md-prosemirror h4, .md-prosemirror h5, .md-prosemirror h6 { margin: 10px 0 8px; font-weight: 600; line-height: 1.5; }
.md-prosemirror h1 { font-size: 22px; }
.md-prosemirror h2 { font-size: 20px; }
.md-prosemirror h3 { font-size: 17px; }
.md-prosemirror blockquote { margin: 8px 0; padding-left: 12px; border-left: 3px solid var(--line); color: var(--secondary); }
.md-prosemirror pre { padding: 10px; overflow-x: auto; background: var(--hover); border-radius: 6px; white-space: pre-wrap; }
.md-prosemirror code { padding: 1px 4px; background: var(--hover); border-radius: 4px; font-family: monospace; }
.md-prosemirror pre code { padding: 0; background: transparent; }
.md-prosemirror ul, .md-prosemirror ol { margin: 4px 0 8px; padding-left: 24px; list-style-position: outside; }
.md-prosemirror ul { list-style-type: disc; }
.md-prosemirror ol { list-style-type: decimal; }
.md-prosemirror ul ul { list-style-type: circle; }
.md-prosemirror a { color: var(--link); text-decoration: underline; }
.md-checklist-item { display: flex; align-items: flex-start; margin: 4px 0; list-style-type: none; }
.md-check-box { display: inline-flex; align-items: center; justify-content: center; flex: none; width: 17px; height: 17px; margin: 3px 8px 0 0; border: 1px solid var(--secondary); border-radius: 4px; color: var(--accent); cursor: pointer; font-size: 13px; line-height: 15px; }
.md-check-box[aria-checked='true'] { border-color: var(--accent); }
.md-check-content { flex: 1; min-width: 0; }
.md-checklist-item[data-checked='true'] .md-check-content { color: var(--secondary); text-decoration: line-through; }
.md-selection-bubble { position: absolute; z-index: 28; max-width: calc(100% - 10px); }
.md-line-plus { position: absolute; z-index: 26; display: inline-flex; align-items: center; justify-content: center; width: 20px; height: 20px; padding: 0; border-radius: 5px; color: var(--muted); background: transparent; }
.md-line-plus:hover, .md-line-plus:focus, .md-line-plus[aria-expanded='true'] { color: var(--text); background: var(--hover); }
.md-line-plus:focus { outline: 2px solid var(--accent); outline-offset: -2px; }
.md-line-menu { position: absolute; z-index: 30; min-width: 176px; max-width: calc(100% - 8px); padding: 4px; overflow-y: auto; background: var(--surface); border: 1px solid var(--hairline); border-radius: 9px; box-shadow: var(--shadow); }
.md-line-menu-group { display: flex; flex-direction: column; }
.md-line-menu button { display: flex; align-items: center; width: 100%; height: 32px; padding: 0 8px; border-radius: 6px; color: var(--text); font-size: 13px; line-height: 18px; text-align: left; white-space: nowrap; }
.md-line-menu button + button { margin-top: 1px; }
.md-line-menu button:hover, .md-line-menu button:focus { background: var(--hover); }
.md-line-menu button > .icon { flex: none; margin-right: 8px; color: var(--muted); }
.md-line-menu button > span { flex: 1; min-width: 0; text-align: left; }
.md-line-menu-divider { height: 1px; margin: 4px 0; background: var(--hairline); }
.md-tag-picker { position: absolute; z-index: 29; width: 218px; max-width: calc(100% - 10px); max-height: 232px; overflow-y: auto; padding: 4px; background: var(--surface); border: 1px solid var(--hairline); border-radius: 9px; box-shadow: var(--shadow); }
.md-tag-picker button { display: flex; align-items: center; width: 100%; height: 32px; padding: 0 8px; border-radius: 6px; text-align: left; }
.md-tag-picker button[aria-selected='true'], .md-tag-picker button:hover { background: var(--hover); }
.md-tag-picker .icon { flex: none; margin-right: 8px; color: var(--muted); }
.md-tag-picker .tag-chip { max-width: calc(100% - 24px); }
.md-tag-search { display: block; width: 100%; height: 32px; padding: 0 8px; margin-bottom: 4px; border-radius: 6px; background: var(--quick); }
.md-tag-empty { display: block; margin: 6px 8px; }
mark[data-highlight], .editor-color-line, .editor-swatch { --md-highlight-tone: #ffdf75; }
mark[data-highlight='green'], .editor-format-bar [data-tone='green'] { --md-highlight-tone: #a9e195; }
mark[data-highlight='blue'], .editor-format-bar [data-tone='blue'] { --md-highlight-tone: #a6d7ff; }
mark[data-highlight='pink'], .editor-format-bar [data-tone='pink'] { --md-highlight-tone: #ffb9d2; }
mark[data-highlight='purple'], .editor-format-bar [data-tone='purple'] { --md-highlight-tone: #d8c4fb; }
.md-prosemirror mark[data-highlight] { background: var(--md-highlight-tone); color: #242424; border-radius: 2px; }
.md-link-editor { position: absolute; z-index: 31; left: 12px; right: 12px; display: flex; flex-wrap: wrap; align-items: center; padding: 8px; background: var(--surface); border: 1px solid var(--line); border-radius: 8px; box-shadow: var(--shadow); }
.md-link-input { flex: 1; min-width: 0; height: 30px; margin-right: 8px; padding: 0 8px; border: 1px solid var(--line); border-radius: 6px; }
.md-link-editor .error { flex-basis: 100%; margin: 6px 0 0; }
.md-editor-wrap.readonly .md-prosemirror { cursor: default; }
</style>
