<script setup lang="ts">
import { computed, nextTick, onMounted, onUnmounted, ref, useSlots } from 'vue'
import Icon, { type IconName } from './Icon.vue'

export interface ContextItem {
  id: string
  label: string
  icon: IconName
  disabled?: boolean
  danger?: boolean
  hint?: string
  children?: ContextItem[]
}

const props = withDefaults(defineProps<{ items: ContextItem[]; label?: string; showHeader?: boolean }>(), { label: '任务操作', showHeader: true })
const emit = defineEmits<{ select: [id: string] }>()
const slots = useSlots()
const visible = ref(false)
const menu = ref<HTMLElement>()
const childMenu = ref<HTMLElement>()
const submenuId = ref('')
const activeSubmenu = computed(() => props.items.find(item => item.id === submenuId.value))
const submenuStyle = ref({ left: '0px', top: '0px' })
let anchor: HTMLElement | null = null
let x = 0
let y = 0

function rootButtons() {
  return Array.from(menu.value?.querySelectorAll<HTMLButtonElement>('button[data-context-nav]:not(:disabled)') || [])
}

function childButtons() {
  return Array.from(childMenu.value?.querySelectorAll<HTMLButtonElement>('button[data-submenu-nav]:not(:disabled)') || [])
}

function close(restore = false) {
  visible.value = false
  submenuId.value = ''
  const target = anchor
  if (restore && target) void nextTick(() => {
    if (!visible.value && target.isConnected && !document.querySelector('dialog[open]')) {
      target.focus({ preventScroll: true })
    }
  })
}

function closeSubmenu(restore = false) {
  const id = submenuId.value
  submenuId.value = ''
  if (restore && id) menu.value?.querySelector<HTMLButtonElement>(`[data-context-parent="${id}"]`)?.focus()
}

async function open(event: MouseEvent | KeyboardEvent) {
  event.preventDefault()
  event.stopPropagation()
  const target = event.currentTarget as HTMLElement
  anchor = target.querySelector<HTMLElement>('.task-title, .board-card-open') || target
  const rect = target.getBoundingClientRect()
  x = event instanceof MouseEvent ? event.clientX : rect.left + 24
  y = event instanceof MouseEvent ? event.clientY : rect.bottom
  visible.value = true
  submenuId.value = ''
  await nextTick()
  if (!props.items.length && !(slots.header && props.showHeader)) {
    visible.value = false
    return
  }
  if (!menu.value) return
  menu.value.style.left = `${Math.max(8, Math.min(x, innerWidth - menu.value.offsetWidth - 8))}px`
  menu.value.style.top = `${Math.max(8, Math.min(y, innerHeight - menu.value.offsetHeight - 8))}px`
  rootButtons()[0]?.focus()
}

async function openSubmenu(item: ContextItem, focus = false) {
  if (!item.children?.length || item.disabled) return
  submenuId.value = item.id
  await nextTick()
  const parent = menu.value?.querySelector<HTMLButtonElement>(`[data-context-parent="${item.id}"]`)
  const submenu = childMenu.value
  if (!parent || !submenu) return
  const rect = parent.getBoundingClientRect()
  const left = rect.right + submenu.offsetWidth - 4 > innerWidth - 8
    ? rect.left - submenu.offsetWidth + 4
    : rect.right - 4
  submenuStyle.value = {
    left: `${Math.max(8, Math.min(left, innerWidth - submenu.offsetWidth - 8))}px`,
    top: `${Math.max(8, Math.min(rect.top - 4, innerHeight - submenu.offsetHeight - 8))}px`,
  }
  if (focus) childButtons()[0]?.focus()
}

function choose(item: ContextItem) {
  if (item.children?.length) return void openSubmenu(item, true)
  emit('select', item.id)
  close(true)
}

function navigate(event: KeyboardEvent, buttons: HTMLButtonElement[]) {
  if (!['ArrowDown', 'ArrowUp', 'Home', 'End'].includes(event.key)) return false
  if (!buttons.length) return true
  event.preventDefault()
  const current = buttons.indexOf(document.activeElement as HTMLButtonElement)
  const next = event.key === 'Home' ? 0 : event.key === 'End' ? buttons.length - 1 :
    event.key === 'ArrowUp' ? (current <= 0 ? buttons.length - 1 : current - 1) : (current + 1) % buttons.length
  buttons[next].focus()
  return true
}

function keydown(event: KeyboardEvent) {
  if (event.key === 'Escape') {
    event.preventDefault()
    event.stopPropagation()
    if (submenuId.value) closeSubmenu(true)
    else close(true)
    return
  }
  if (submenuId.value && childMenu.value?.contains(event.target as Node)) {
    if (event.key === 'ArrowLeft') {
      event.preventDefault()
      closeSubmenu(true)
      return
    }
    if (navigate(event, childButtons())) return
  }
  if (event.key === 'ArrowRight') {
    const parent = (event.target as HTMLElement).closest<HTMLButtonElement>('button[data-context-parent]')
    if (parent) {
      event.preventDefault()
      const item = props.items.find(entry => entry.id === parent.dataset.contextParent)
      if (item) void openSubmenu(item, true)
      return
    }
  }
  navigate(event, rootButtons())
}

function outside(event: MouseEvent) {
  if (visible.value && event.target instanceof Node && !menu.value?.contains(event.target)) close()
}

onMounted(() => document.addEventListener('mousedown', outside))
onUnmounted(() => document.removeEventListener('mousedown', outside))
defineExpose({ open, close })
</script>

<template>
  <div v-if="visible" ref="menu" class="context-surface" role="menu" :aria-label="props.label" @keydown="keydown">
    <div v-if="slots.header && props.showHeader" class="context-header">
      <slot name="header" />
      <div class="context-separator"></div>
    </div>
    <div v-for="item in props.items" :key="item.id" class="context-entry" @mouseenter="item.children ? openSubmenu(item) : closeSubmenu()">
      <button role="menuitem" :disabled="item.disabled" :class="{ 'danger-action': item.danger }"
              :data-context-nav="true" :data-context-parent="item.children?.length ? item.id : undefined"
              :aria-haspopup="item.children?.length ? 'menu' : undefined" :aria-expanded="item.children?.length ? submenuId === item.id : undefined"
              @click="choose(item)">
        <Icon :name="item.icon" :size="17" /><span class="ellipsis">{{ item.label }}</span>
        <small v-if="item.hint" class="list-folder">{{ item.hint }}</small>
        <Icon v-if="item.children?.length" name="right" :size="13" class="context-chevron" />
      </button>
    </div>
    <div v-if="activeSubmenu" ref="childMenu" class="context-surface context-submenu" role="menu"
         :aria-label="activeSubmenu.label" :style="submenuStyle">
      <button v-for="child in activeSubmenu.children" :key="child.id" role="menuitem" :disabled="child.disabled"
              :class="{ 'danger-action': child.danger }" :data-submenu-nav="true"
              @click="emit('select', child.id); close(true)">
        <Icon :name="child.icon" :size="17" /><span class="ellipsis">{{ child.label }}</span>
        <small v-if="child.hint" class="list-folder">{{ child.hint }}</small>
      </button>
    </div>
  </div>
</template>
