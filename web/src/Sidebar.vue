<script setup lang="ts">
import { computed, ref } from 'vue'
import { useTasks } from './tasks.ts'
import { viewNames, type Scope } from './views.ts'
import type { Folder, TaskList } from './api.ts'
import ContextMenu, { type ContextItem } from './ContextMenu.vue'
import MiniCalendar from './MiniCalendar.vue'
import Icon, { type IconName } from './Icon.vue'
import EmojiGlyph from './EmojiGlyph.vue'

const props = defineProps<{ selectedDay: string }>()
const emit = defineEmits<{ navigate: [scope: Scope]; newList: []; newFolder: []; editFolder: [folder: Folder]; editList: [list: TaskList]; duplicateList: [list: TaskList] }>()
const store = useTasks()
const expanded = ref(true)
const archived = ref(false)
const foldedFolders = ref(new Set<string>())
const smart: [keyof typeof viewNames, IconName][] = [
  ['all', 'grid'], ['today', 'calendar'], ['tomorrow', 'tomorrow'], ['week', 'week'],
  ['starred', 'star'], ['desktop', 'desktop'],
]
const history: [keyof typeof viewNames, IconName][] = [
  ['completed', 'done'], ['abandoned', 'abandoned'], ['trash', 'trash'],
]
const available = computed(() => store.data.lists.filter(list => !list.archived && list.id !== store.data.inboxId))
const hidden = computed(() => store.data.lists.filter(list => list.archived))
const top = computed(() => [
  ...available.value.filter(list => !list.folderId).map(data => ({ type: 'list' as const, data })),
  ...store.data.folders.map(data => ({ type: 'folder' as const, data })),
].sort((a, b) => (a.type === 'list' && a.data.pinned ? 0 : 1) - (b.type === 'list' && b.data.pinned ? 0 : 1) ||
  (a.data.sortOrder || 0) - (b.data.sortOrder || 0) || Number(a.type === 'folder') - Number(b.type === 'folder')))
const inbox = computed<Scope>(() => `list:${store.data.inboxId}`)

function folderLists(folderId: string) {
  return available.value.filter(list => list.folderId === folderId)
    .sort((a, b) => Number(!!b.pinned) - Number(!!a.pinned) || (a.sortOrder || 0) - (b.sortOrder || 0))
}

function toggleFolder(id: string) {
  const next = new Set(foldedFolders.value)
  if (next.has(id)) next.delete(id)
  else next.add(id)
  foldedFolders.value = next
}

const contextMenu = ref<InstanceType<typeof ContextMenu>>()
const contextList = ref<TaskList>()
const contextFolder = ref<Folder>()
const contextItems = computed<ContextItem[]>(() => {
  const disabled = !!store.writing || store.expired
  if (contextList.value) return [
    { id: 'editList', label: '编辑清单', icon: 'edit', disabled },
    { id: 'pinList', label: contextList.value.pinned ? '取消置顶' : '置顶清单', icon: contextList.value.pinned ? 'unpin' : 'star', disabled },
    { id: 'duplicateList', label: '复制清单', icon: 'copy', disabled },
    { id: 'archiveList', label: contextList.value.archived ? '取消归档' : '归档清单', icon: contextList.value.archived ? 'unarchive' : 'archive', disabled },
    { id: 'deleteList', label: '删除清单', icon: 'trash', danger: true, disabled },
  ]
  if (contextFolder.value) return [
    { id: 'editFolder', label: '编辑文件夹', icon: 'edit', disabled },
    { id: 'deleteFolder', label: '删除文件夹', icon: 'trash', danger: true, disabled },
  ]
  return []
})

function openList(list: TaskList, event: MouseEvent) {
  contextFolder.value = undefined
  contextList.value = list
  contextMenu.value?.open(event)
}

function openFolder(folder: Folder, event: MouseEvent) {
  contextList.value = undefined
  contextFolder.value = folder
  contextMenu.value?.open(event)
}

async function runContext(id: string) {
  if (id === 'editList' && contextList.value) emit('editList', contextList.value)
  if (id === 'pinList' && contextList.value) await store.setListPinned(contextList.value, !contextList.value.pinned)
  if (id === 'duplicateList' && contextList.value) emit('duplicateList', contextList.value)
  if (id === 'editFolder' && contextFolder.value) emit('editFolder', contextFolder.value)
  if (id === 'archiveList' && contextList.value) {
    const list = contextList.value
    const wasArchived = list.archived
    if (!wasArchived && !window.confirm(`归档「${list.name}」后，它的任务将不再显示在活动清单中，提醒和便签也将暂停。`)) return
    if (await store.saveList({ list, changes: { archived: !wasArchived } }) && !wasArchived) archived.value = true
  }
  if (id === 'deleteList' && contextList.value &&
      window.confirm('删除清单后，其中所有任务和笔记会移入垃圾桶，可在垃圾桶中恢复。是否继续？'))
    await store.removeList(contextList.value)
  if (id === 'deleteFolder' && contextFolder.value &&
      window.confirm('删除此文件夹？其中的清单会移到顶层，任务和笔记不会删除。'))
    await store.removeFolder(contextFolder.value)
}
</script>

<template>
  <nav id="sidebar" class="sidebar" aria-label="清单导航">
    <div class="nav-scroll">
      <button v-for="[scope, icon] in smart" :key="scope" class="nav-item" :aria-current="store.scope === scope"
              @click="emit('navigate', scope)">
        <Icon :name="icon" :day="scope === 'today' ? Number(store.today.slice(8)) : undefined"
              :weekday="scope === 'week' ? new Date(store.today).getUTCDay() : undefined" />
        <span>{{ viewNames[scope] }}</span><small>{{ store.counts.get(scope) }}</small>
      </button>
      <button v-if="store.data.inboxId" class="nav-item" :aria-current="store.scope === inbox" @click="emit('navigate', inbox)">
        <Icon name="inbox" /><span>{{ store.lists.get(store.data.inboxId)?.name || '收集箱' }}</span>
        <small>{{ store.counts.get(inbox) }}</small>
      </button>
      <hr>
      <div class="nav-heading">
        <button class="nav-label" :aria-expanded="expanded" @click="expanded = !expanded">
          <Icon name="down" :class="{ collapsed: !expanded }" :size="12" />清单
        </button>
        <button class="icon-button new-list" aria-label="新建文件夹" v-tooltip="'新建文件夹'" :disabled="!store.ready || store.expired"
                @click="emit('newFolder')"><Icon name="folder" :size="16" /></button>
        <button class="icon-button new-list" aria-label="新建清单" v-tooltip="'新建清单'" :disabled="!store.ready || store.expired"
                @click="emit('newList')"><Icon name="plus" :size="16" /></button>
      </div>
      <div v-show="expanded">
        <template v-for="item in top" :key="`${item.type}:${item.data.id}`">
          <button v-if="item.type === 'list'" class="nav-item" :aria-current="item.data.id === store.list?.id"
                  @click="emit('navigate', `list:${item.data.id}`)" @contextmenu="openList(item.data, $event)">
            <EmojiGlyph v-if="item.data.icon" class="list-emoji" :value="item.data.icon" />
            <Icon v-else name="list" />
            <span class="ellipsis" v-tooltip="item.data.name">{{ item.data.name }}</span>
            <svg v-if="item.data.color" class="list-color" viewBox="0 0 8 8" aria-hidden="true"><circle cx="4" cy="4" r="3" :fill="item.data.color" /></svg>
            <Icon v-if="item.data.pinned" name="star" :size="12" class="list-pinned" />
            <small>{{ store.counts.get(`list:${item.data.id}`) }}</small>
          </button>
          <div v-else class="nav-item folder-item" :aria-current="store.scope === `folder:${item.data.id}`" @contextmenu="openFolder(item.data, $event)">
            <button class="folder-disclosure" :aria-label="`${foldedFolders.has(item.data.id) ? '展开' : '折叠'}文件夹：${item.data.name}`"
                    :aria-expanded="!foldedFolders.has(item.data.id)" @click.stop="toggleFolder(item.data.id)">
              <Icon name="down" :class="{ collapsed: foldedFolders.has(item.data.id) }" :size="12" />
            </button>
            <button class="folder-open" @click="emit('navigate', `folder:${item.data.id}`)">
              <EmojiGlyph v-if="item.data.icon" class="list-emoji" :value="item.data.icon" fallback="folder" /><Icon v-else name="folder" />
              <span class="ellipsis" v-tooltip="item.data.name">{{ item.data.name }}</span>
              <small>{{ store.counts.get(`folder:${item.data.id}`) }}</small>
            </button>
            <button class="icon-button folder-edit" :aria-label="`编辑文件夹：${item.data.name}`" v-tooltip="'编辑文件夹'"
                    @click="emit('editFolder', item.data)"><Icon name="edit" :size="14" /></button>
          </div>
          <div v-if="item.type === 'folder'" v-show="!foldedFolders.has(item.data.id)">
            <button v-for="list in folderLists(item.data.id)" :key="list.id" class="nav-item folder-list"
                    :aria-current="list.id === store.list?.id" @click="emit('navigate', `list:${list.id}`)" @contextmenu="openList(list, $event)">
              <EmojiGlyph v-if="list.icon" class="list-emoji" :value="list.icon" />
              <Icon v-else name="list" />
              <span class="ellipsis" v-tooltip="list.name">{{ list.name }}</span>
              <svg v-if="list.color" class="list-color" viewBox="0 0 8 8" aria-hidden="true"><circle cx="4" cy="4" r="3" :fill="list.color" /></svg>
              <Icon v-if="list.pinned" name="star" :size="12" class="list-pinned" />
              <small>{{ store.counts.get(`list:${list.id}`) }}</small>
            </button>
          </div>
        </template>
        <button v-if="hidden.length" class="nav-item" :aria-expanded="archived" @click="archived = !archived">
          <Icon name="archived" /><span>已归档</span><Icon :name="archived ? 'down' : 'right'" :size="14" />
        </button>
        <div v-show="archived">
            <button v-for="list in hidden" :key="list.id" class="nav-item archived" :aria-current="store.scope === `list:${list.id}`"
                    @click="emit('navigate', `list:${list.id}`)" @contextmenu="openList(list, $event)">
              <EmojiGlyph v-if="list.icon" class="list-emoji" :value="list.icon" />
              <Icon v-else name="list" /><span class="ellipsis" v-tooltip="list.name">{{ list.name }}</span>
              <svg v-if="list.color" class="list-color" viewBox="0 0 8 8" aria-hidden="true"><circle cx="4" cy="4" r="3" :fill="list.color" /></svg>
              <Icon v-if="list.pinned" name="star" :size="12" class="list-pinned" />
            </button>
        </div>
      </div>
      <hr>
      <button v-for="[scope, icon] in history" :key="scope" class="nav-item" :aria-current="store.scope === scope"
              @click="emit('navigate', scope)">
        <Icon :name="icon" /><span>{{ viewNames[scope] }}</span><small>{{ store.counts.get(scope) }}</small>
      </button>
    </div>
    <MiniCalendar class="list-mini-calendar" :today="store.today" :selected="props.selectedDay" :tasks="store.calendarTasks"
                  @select="day => emit('navigate', `day:${day}`)" />
    <ContextMenu ref="contextMenu" label="清单导航操作" :items="contextItems" @select="runContext" />
  </nav>
</template>
