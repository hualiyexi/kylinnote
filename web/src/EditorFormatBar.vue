<script setup lang="ts">
import { ref } from 'vue'
import Icon, { type IconName } from './Icon.vue'
import type { MarkdownCommandName, markdownActiveState } from './markdown/commands.ts'

const props = defineProps<{
  selection?: boolean
  opensDown?: boolean
  expanded?: boolean
  disabled?: boolean
  active?: ReturnType<typeof markdownActiveState>
}>()
const emit = defineEmits<{
  command: [name: MarkdownCommandName]
  link: []
  date: [kind: 'date' | 'time' | 'datetime']
  attachment: []
  expand: []
}>()
const menu = ref<'heading' | 'highlight' | 'date' | ''>('')
const root = ref<HTMLDivElement>()
const marks = [
  ['bold', 'bold', '加粗'], ['italic', 'italic', '斜体'],
  ['strike', 'strike', '删除线'], ['underline', 'underline', '下划线'],
] as const satisfies ReadonlyArray<readonly [MarkdownCommandName, IconName, string]>
const paragraphs = [
  ['paragraph', 'format', '正文'], ['heading1', 'heading1', '一级标题'],
  ['heading2', 'heading2', '二级标题'], ['heading3', 'heading3', '三级标题'],
  ['heading4', 'heading4', '四级标题'], ['heading5', 'heading5', '五级标题'],
  ['heading6', 'heading6', '六级标题'],
] as const
const lists = [
  ['checklist', 'editorChecklist', '检查项'], ['bullets', 'bullets', '无序列表'], ['numbers', 'numbers', '有序列表'],
] as const
const tones = [
  ['yellow', 'highlightYellow', '黄色'], ['green', 'highlightGreen', '绿色'], ['blue', 'highlightBlue', '蓝色'],
  ['pink', 'highlightPink', '粉色'], ['purple', 'highlightPurple', '紫色'],
] as const

function closeMenu() { menu.value = '' }
function toggleMenu(next: typeof menu.value) { menu.value = menu.value === next ? '' : next }
function run(name: MarkdownCommandName) {
  closeMenu()
  emit('command', name)
}
function action(name: 'link' | 'expand' | 'attachment') {
  closeMenu()
  if (name === 'link') emit('link')
  else if (name === 'expand') emit('expand')
  else emit('attachment')
}
function date(kind: 'date' | 'time' | 'datetime') {
  closeMenu()
  emit('date', kind)
}
function handleEscape(event: KeyboardEvent) {
  if (!menu.value) return
  const trigger = root.value?.querySelector<HTMLButtonElement>('[aria-expanded="true"]')
  event.preventDefault()
  event.stopPropagation()
  closeMenu()
  if (root.value?.contains(document.activeElement)) trigger?.focus()
}
defineExpose({ closeMenu, handleEscape })
</script>

<template>
  <div ref="root" class="editor-format-bar" :class="{ 'editor-tools-down': props.opensDown }" role="toolbar"
       :aria-label="props.selection ? '选中文字格式' : '正文格式工具栏'" @mousedown.prevent @keydown.esc="handleEscape">
    <fieldset :disabled="props.disabled" class="editor-format-field">
      <div class="editor-format-controls">
      <button v-if="!props.selection" type="button" :aria-label="props.expanded ? '退出专注编辑' : '专注编辑'"
              v-tooltip="props.expanded ? '退出专注编辑' : '专注编辑'" :aria-pressed="!!props.expanded" @click="action('expand')">
        <Icon :name="props.expanded ? 'shrinkEditor' : 'expandEditor'" :size="16" />
      </button>
      <span v-if="!props.selection" class="editor-format-divider" aria-hidden="true"></span>
      <div class="editor-format-group">
        <button type="button" class="editor-tool-split" aria-label="段落样式" v-tooltip="'段落样式'"
                :aria-expanded="menu === 'heading'" :class="{ selected: (props.active?.headingLevel || 0) > 0 }" @click="toggleMenu('heading')">
          <Icon :name="props.selection ? 'format' : 'heading'" :size="16" /><Icon name="down" :size="9" />
        </button>
        <div v-if="menu === 'heading'" class="editor-tools-menu editor-tools-heading" aria-label="段落样式选项">
          <button v-for="([name, icon, label], level) in paragraphs" :key="name" type="button"
                  :aria-pressed="(props.active?.headingLevel || 0) === level" @click="run(name)">
            <Icon :name="icon" :size="16" /><span>{{ label }}</span>
            <Icon v-if="(props.active?.headingLevel || 0) === level" name="check" :size="14" />
          </button>
        </div>
      </div>
      <span v-if="props.selection" class="editor-format-divider" aria-hidden="true"></span>
      <button v-for="[name, icon, label] in marks" :key="name" type="button" :aria-label="label" v-tooltip="label"
              :aria-pressed="!!props.active?.[name]" @click="run(name)"><Icon :name="icon" :size="16" /></button>
      <div class="editor-format-group editor-highlight-group">
        <button type="button" class="editor-highlight-tool" aria-label="高亮" v-tooltip="'高亮'" :aria-pressed="!!props.active?.highlight" @click="run('highlight')">
          <Icon name="highlight" :size="16" /><span class="editor-color-line" :data-tone="props.active?.highlightTone || 'yellow'"></span>
        </button>
        <button type="button" class="editor-highlight-arrow" aria-label="高亮颜色" v-tooltip="'高亮颜色'" :aria-expanded="menu === 'highlight'"
                @click="toggleMenu('highlight')"><Icon name="down" :size="9" /></button>
        <div v-if="menu === 'highlight'" class="editor-tools-menu editor-tools-colors" aria-label="高亮颜色选项">
          <button v-for="[tone, name, label] in tones" :key="tone" type="button" :aria-label="label" v-tooltip="label"
                  :aria-pressed="props.active?.highlightTone === tone" @click="run(name)"><span class="editor-swatch" :data-tone="tone"></span></button>
        </div>
      </div>
      <template v-if="!props.selection">
        <span class="editor-format-divider" aria-hidden="true"></span>
        <button v-for="[name, icon, label] in lists" :key="name" type="button" :aria-label="label" v-tooltip="label"
                :aria-pressed="!!props.active?.[name]" @click="run(name)"><Icon :name="icon" :size="16" /></button>
        <div class="editor-format-group">
          <button type="button" aria-label="插入日期或时间" v-tooltip="'插入日期或时间'" :aria-expanded="menu === 'date'" @click="toggleMenu('date')">
            <Icon name="insertDate" :size="16" />
          </button>
          <div v-if="menu === 'date'" class="editor-tools-menu editor-tools-date" aria-label="插入日期或时间选项">
            <button type="button" @click="date('date')"><Icon name="calendar" :size="16" />今天的日期</button>
            <button type="button" @click="date('time')"><Icon name="clock" :size="16" />当前时间</button>
            <button type="button" @click="date('datetime')"><Icon name="insertDate" :size="16" />日期和时间</button>
          </div>
        </div>
        <span class="editor-format-divider" aria-hidden="true"></span>
      </template>
      <button v-if="!props.selection" type="button" aria-label="链接" v-tooltip="'链接'" @click="action('link')"><Icon name="link" :size="16" /></button>
      <button type="button" aria-label="行内代码" v-tooltip="'行内代码'" :aria-pressed="!!props.active?.inlineCode" @click="run('inlineCode')"><Icon name="code" :size="16" /></button>
      <button v-if="props.selection" type="button" aria-label="链接" v-tooltip="'链接'" @click="action('link')"><Icon name="link" :size="16" /></button>
      <template v-else>
        <button type="button" aria-label="引用" v-tooltip="'引用'" :aria-pressed="!!props.active?.quote" @click="run('quote')"><Icon name="quote" :size="16" /></button>
        <button type="button" aria-label="添加附件" v-tooltip="'添加附件'" @click="action('attachment')"><Icon name="editorAttachment" :size="16" /></button>
      </template>
      </div>
    </fieldset>
  </div>
</template>

<style>
.editor-format-bar { color: var(--text); background: var(--surface); border: 1px solid var(--hairline); border-radius: 10px; box-shadow: var(--shadow); }
.editor-format-field { min-width: 0; margin: 0; padding: 0; border: 0; }
.editor-format-controls { display: flex; flex-wrap: wrap; align-items: center; padding: 3px; }
.editor-format-controls > * { margin: 1px; }
.editor-format-bar button { display: inline-flex; flex: none; align-items: center; justify-content: center; width: 26px; height: 28px; padding: 0; border-radius: 5px; }
.editor-format-bar button:hover, .editor-format-bar button[aria-expanded='true'], .editor-format-bar button[aria-pressed='true'], .editor-format-bar button.selected { background: var(--hover); }
.editor-format-divider { flex: none; width: 1px; height: 17px; margin: 0 3px; background: var(--hairline); }
.editor-format-group { position: relative; flex: none; display: inline-block; height: 28px; font-size: 0; white-space: nowrap; }
.editor-format-group > button { vertical-align: top; }
.editor-format-bar .editor-tool-split { width: 35px; justify-content: space-evenly; }
.editor-format-bar .editor-highlight-tool { position: relative; border-radius: 5px 0 0 5px; }
.editor-format-bar .editor-highlight-arrow { width: 15px; border-radius: 0 5px 5px 0; }
.editor-color-line { position: absolute; left: 5px; right: 5px; bottom: 3px; height: 2px; border-radius: 2px; background: var(--md-highlight-tone); }
.editor-tools-menu { position: absolute; z-index: 2; left: 0; bottom: calc(100% + 9px); min-width: 138px; max-height: var(--editor-tools-room, 236px); overflow-y: auto; padding: 4px; background: var(--surface); border: 1px solid var(--hairline); border-radius: 9px; box-shadow: var(--shadow); }
.editor-tools-down .editor-tools-menu { top: calc(100% + 9px); bottom: auto; }
.editor-tools-menu button { width: 100%; justify-content: flex-start; padding: 0 7px; font-size: 13px; white-space: nowrap; }
.editor-tools-menu button > .icon { margin-right: 7px; }
.editor-tools-heading button > span { flex: 1; text-align: left; }
.editor-tools-heading button > .icon:last-child { margin-right: 0; }
.editor-tools-colors { display: flex; left: auto; right: 0; min-width: 0; }
.editor-tools-colors button { width: 25px; justify-content: center; padding: 0; }
.editor-tools-date { left: auto; right: 0; }
.editor-swatch { width: 15px; height: 15px; border: 1px solid var(--line); border-radius: 4px; background: var(--md-highlight-tone); }
</style>
