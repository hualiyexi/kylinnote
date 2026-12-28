<script setup lang="ts">
import { computed, onUnmounted, ref, useId, watch } from 'vue'
import {
  TAG_DELIMITERS, TAG_DELIMITER_RE, TRAILING_TAG_DELIMITER_RE,
  addTags, normalizeTags, removeTagAt, sameTags, splitTags, suggestTags, tagTone,
} from './tags.ts'

const props = withDefaults(defineProps<{
  tags: string[]
  suggestions?: string[]
  disabled?: boolean
  readonly?: boolean
  placeholder?: string
  inputId?: string
  ariaLabel?: string
}>(), {
  suggestions: () => [],
  disabled: false,
  readonly: false,
  placeholder: '添加标签',
})

const emit = defineEmits<{
  change: [tags: string[]]
  input: [value: string]
}>()

const field = ref<HTMLInputElement>()
const localTags = ref<string[]>(normalizeTags(props.tags || []))
const query = ref('')
const focused = ref(false)
const composing = ref(false)
const activeIndex = ref(-1)
const visibleSuggestions = ref<string[]>([])
const suggestionsOpen = ref(false)
let hideTimer: number | undefined

const uid = useId()
const listId = computed(() => `${uid}-suggestions`)
const accessibleLabel = computed(() => props.ariaLabel || props.placeholder || '标签')
const editable = computed(() => !props.disabled && !props.readonly)

function optionId(index: number) {
  return `${uid}-option-${index}`
}

function cancelHideTimer() {
  if (hideTimer === undefined) return
  window.clearTimeout(hideTimer)
  hideTimer = undefined
}

function closeSuggestions() {
  cancelHideTimer()
  suggestionsOpen.value = false
  visibleSuggestions.value = []
  activeIndex.value = -1
}

function refreshSuggestions() {
  const next = query.value.trim()
    ? suggestTags(props.suggestions || [], localTags.value, query.value)
    : []
  visibleSuggestions.value = next
  suggestionsOpen.value = next.length > 0
  if (!suggestionsOpen.value) activeIndex.value = -1
  else if (activeIndex.value >= next.length) activeIndex.value = -1
}

function hideSuggestionsSoon() {
  if (!suggestionsOpen.value) return
  cancelHideTimer()
  // Keep the list in place briefly so clicking a dialog button after blur does
  // not move the button down before mouseup/click finishes.
  hideTimer = window.setTimeout(() => {
    hideTimer = undefined
    if (!focused.value) closeSuggestions()
  }, 180)
}

function setQuery(value: string) {
  if (query.value === value) return
  query.value = value
  activeIndex.value = -1
  emit('input', value)
}

function clearInput() {
  const changed = query.value !== ''
  query.value = ''
  activeIndex.value = -1
  if (field.value) field.value.value = ''
  if (changed) emit('input', '')
}

function addToState(candidates: readonly string[]) {
  const next = addTags(localTags.value, candidates)
  if (sameTags(next, localTags.value)) return
  localTags.value = next
  emit('change', next.slice())
}

function commitValue(value: string) {
  const additions = splitTags(value)
  if (additions.length) addToState(additions)
  clearInput()
}

function removeAt(index: number) {
  if (!editable.value) return
  const next = removeTagAt(localTags.value, index)
  if (sameTags(next, localTags.value)) return
  localTags.value = next
  emit('change', next.slice())
}

function chooseSuggestion(tag: string) {
  if (!editable.value) return
  addToState([tag])
  clearInput()
  closeSuggestions()
  focus()
}

function focus() {
  field.value?.focus()
}

/** Flush any pending text and return the normalized tags. */
function commit(): string[] {
  if (editable.value && query.value !== '') commitValue(query.value)
  return localTags.value.slice()
}

function onFieldMouseDown(event: MouseEvent) {
  if (props.disabled) return
  const target = event.target
  if (target === field.value) return
  if (target instanceof Element && target.closest('button')) return
  event.preventDefault()
  focus()
}

function onFieldClick() {
  if (props.disabled) return
  if (document.activeElement !== field.value) focus()
}

function onFocus() {
  focused.value = true
  cancelHideTimer()
  refreshSuggestions()
}

function onBlur() {
  focused.value = false
  activeIndex.value = -1
  if (editable.value) commitValue(query.value)
  else clearInput()
  if (suggestionsOpen.value) hideSuggestionsSoon()
}

function moveHighlight(step: number) {
  const count = visibleSuggestions.value.length
  if (!count) return
  if (activeIndex.value < 0) activeIndex.value = step > 0 ? 0 : count - 1
  else activeIndex.value = (activeIndex.value + step + count) % count
  const option = document.getElementById(optionId(activeIndex.value))
  if (option) option.scrollIntoView({ block: 'nearest' })
}

function onKeydown(event: KeyboardEvent) {
  if (event.isComposing || composing.value || event.keyCode === 229) return
  if (!editable.value) return
  const key = event.key
  if (key === 'ArrowDown' || key === 'ArrowUp') {
    if (!suggestionsOpen.value || !visibleSuggestions.value.length) return
    event.preventDefault()
    moveHighlight(key === 'ArrowDown' ? 1 : -1)
    return
  }
  if (key === 'Enter') {
    event.preventDefault()
    if (suggestionsOpen.value && activeIndex.value >= 0 && visibleSuggestions.value[activeIndex.value]) {
      chooseSuggestion(visibleSuggestions.value[activeIndex.value])
    } else {
      commitValue(query.value)
    }
    return
  }
  if (key.length === 1 && TAG_DELIMITERS.includes(key)) {
    event.preventDefault()
    commitValue(query.value)
    return
  }
  if (key === 'Backspace' && query.value === '' && localTags.value.length) {
    event.preventDefault()
    removeAt(localTags.value.length - 1)
  }
}

function onInput(event: Event) {
  const value = (event.target as HTMLInputElement).value
  if (!composing.value && editable.value && TRAILING_TAG_DELIMITER_RE.test(value)) {
    commitValue(value)
    return
  }
  setQuery(value)
}

function onCompositionStart() {
  composing.value = true
}

function onCompositionEnd(event: CompositionEvent) {
  composing.value = false
  const value = (event.target as HTMLInputElement).value
  if (editable.value && TRAILING_TAG_DELIMITER_RE.test(value)) commitValue(value)
  else setQuery(value)
}

function onPaste(event: ClipboardEvent) {
  if (!editable.value) return
  const clipboard = event.clipboardData
  const text = clipboard ? clipboard.getData('text/plain') || clipboard.getData('text') : ''
  if (!TAG_DELIMITER_RE.test(text)) return
  event.preventDefault()
  const additions = normalizeTags([...splitTags(query.value), ...splitTags(text)])
  if (additions.length) addToState(additions)
  clearInput()
  closeSuggestions()
}

watch(() => props.tags, value => {
  const next = normalizeTags(value || [])
  if (!sameTags(next, localTags.value)) localTags.value = next
}, { deep: true })

watch([query, localTags, () => props.suggestions, editable], () => {
  if (!editable.value) {
    closeSuggestions()
    return
  }
  if (!focused.value) return
  cancelHideTimer()
  refreshSuggestions()
}, { deep: true, flush: 'sync' })

onUnmounted(cancelHideTimer)

defineExpose({ commit, focus })
</script>

<template>
  <div class="tag-field">
    <div class="tag-editor" :class="{ focused: focused && editable, disabled: props.disabled, readonly: props.readonly }"
         @mousedown="onFieldMouseDown" @click="onFieldClick">
      <span v-for="(tag, index) in localTags" :key="tag" class="tag-chip" :data-tone="tagTone(tag)">
        <span class="tag-chip-text">{{ tag }}</span>
        <button v-if="editable" type="button" class="tag-chip-remove" :disabled="props.disabled"
                :aria-label="`移除标签：${tag}`" @mousedown.prevent @click="removeAt(index)">×</button>
      </span>
      <input ref="field" class="tag-input" :id="props.inputId" :value="query" type="text"
             :disabled="props.disabled" :readonly="props.readonly" :placeholder="props.placeholder"
             role="combobox" aria-autocomplete="list" autocomplete="off" spellcheck="false"
             :aria-label="accessibleLabel" :aria-expanded="suggestionsOpen ? 'true' : 'false'"
             :aria-controls="suggestionsOpen ? listId : undefined"
             :aria-activedescendant="suggestionsOpen && activeIndex >= 0 ? optionId(activeIndex) : undefined"
             @input="onInput" @keydown="onKeydown" @focus="onFocus" @blur="onBlur"
             @compositionstart="onCompositionStart" @compositionend="onCompositionEnd" @paste="onPaste">
    </div>
    <div v-if="suggestionsOpen" :id="listId" class="tag-suggestions" role="listbox" aria-label="标签建议"
         @mousedown.prevent>
      <button v-for="(item, index) in visibleSuggestions" :id="optionId(index)" :key="item" type="button"
              class="tag-suggestion" :class="{ active: index === activeIndex }"
              role="option" :aria-selected="index === activeIndex ? 'true' : 'false'" tabindex="-1"
              @mouseenter="activeIndex = index" @click="chooseSuggestion(item)">
        <span class="tag-suggestion-hash">#</span><span class="tag-suggestion-text">{{ item }}</span>
      </button>
    </div>
  </div>
</template>

<style scoped>
.tag-field { position: relative; width: 100%; }
.tag-editor {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  width: 100%;
  min-height: 36px;
  margin-top: 4px;
  padding: 4px 6px 2px;
  border: 1px solid var(--line);
  border-radius: 6px;
  background: var(--surface);
  cursor: text;
}
.tag-editor.focused { border-color: var(--accent); }
.tag-editor.disabled { opacity: .6; background: var(--quick); cursor: default; }
.tag-editor.readonly { cursor: default; }
.tag-editor .tag-chip { margin: 0 6px 4px 0; }
.tag-editor .tag-chip-remove { margin-right: -4px; }
.tag-editor .tag-input {
  display: block;
  flex: 1 1 70px;
  width: auto;
  min-width: 70px;
  height: 24px;
  margin: 0 0 4px;
  padding: 0 4px;
  border: 0;
  border-radius: 0;
  outline: none;
  background: transparent;
  color: var(--text);
  font-size: 13px;
  line-height: 24px;
}
.tag-editor.disabled .tag-input { color: var(--muted); cursor: default; }
.tag-suggestions {
  max-height: 168px;
  margin-top: 4px;
  padding: 4px;
  overflow-y: auto;
  border: 1px solid var(--line);
  border-radius: 8px;
  background: var(--surface);
  box-shadow: var(--shadow);
}
.tag-suggestion {
  display: flex;
  align-items: center;
  width: 100%;
  min-height: 30px;
  padding: 4px 8px;
  border-radius: 6px;
  color: var(--text);
  font-size: 13px;
  text-align: left;
}
.tag-suggestion + .tag-suggestion { margin-top: 2px; }
.tag-suggestion.active, .tag-suggestion:hover { background: var(--tint); color: var(--link); }
.tag-suggestion-hash { flex: none; margin-right: 4px; color: var(--muted); }
.tag-suggestion.active .tag-suggestion-hash, .tag-suggestion:hover .tag-suggestion-hash { color: var(--link); }
.tag-suggestion-text { overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
</style>
