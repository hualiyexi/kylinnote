<script setup lang="ts">
import { computed, ref } from 'vue'
import { useTasks } from './tasks.ts'
import { shiftDay, viewNames, type Scope } from './views.ts'
import type { Folder } from './api.ts'
import Icon, { type IconName } from './Icon.vue'

const emit = defineEmits<{ navigate: [scope: Scope]; newList: []; newFolder: []; editFolder: [folder: Folder] }>()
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
].sort((a, b) => (a.data.sortOrder || 0) - (b.data.sortOrder || 0)))
const inbox = computed<Scope>(() => `list:${store.data.inboxId}`)
const week = computed(() => {
  const weekday = (new Date(store.today).getUTCDay() + 6) % 7
  return Array.from('一二三四五六日', (label, index) => {
    const day = shiftDay(store.today, index - weekday)
    return { label, day, date: Number(day.slice(8)) }
  })
})

function folderLists(folderId: string) {
  return available.value.filter(list => list.folderId === folderId)
    .sort((a, b) => (a.sortOrder || 0) - (b.sortOrder || 0))
}

function toggleFolder(id: string) {
  const next = new Set(foldedFolders.value)
  if (next.has(id)) next.delete(id)
  else next.add(id)
  foldedFolders.value = next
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
        <button class="icon-button new-list" aria-label="新建文件夹" title="新建文件夹" :disabled="!store.ready || store.expired"
                @click="emit('newFolder')"><Icon name="folder" :size="16" /></button>
        <button class="icon-button new-list" aria-label="新建清单" title="新建清单" :disabled="!store.ready || store.expired"
                @click="emit('newList')"><Icon name="plus" :size="16" /></button>
      </div>
      <div v-show="expanded">
        <template v-for="item in top" :key="`${item.type}:${item.data.id}`">
          <button v-if="item.type === 'list'" class="nav-item" :aria-current="item.data.id === store.list?.id"
                  @click="emit('navigate', `list:${item.data.id}`)">
            <span v-if="item.data.icon" class="list-emoji">{{ item.data.icon }}</span>
            <Icon v-else :name="item.data.kind === 'note' ? 'noteList' : 'list'" />
            <span class="ellipsis" :title="item.data.name">{{ item.data.name }}</span>
            <svg v-if="item.data.color" class="list-color" viewBox="0 0 8 8" aria-hidden="true"><circle cx="4" cy="4" r="3" :fill="item.data.color" /></svg>
            <small>{{ store.counts.get(`list:${item.data.id}`) }}</small>
          </button>
          <div v-else class="nav-item folder-item">
            <button class="folder-disclosure" :aria-expanded="!foldedFolders.has(item.data.id)" @click="toggleFolder(item.data.id)">
              <Icon name="down" :class="{ collapsed: foldedFolders.has(item.data.id) }" :size="12" />
              <span v-if="item.data.icon" class="list-emoji">{{ item.data.icon }}</span><Icon v-else name="folder" />
              <span class="ellipsis" :title="item.data.name">{{ item.data.name }}</span>
            </button>
            <button class="icon-button folder-edit" :aria-label="`编辑文件夹：${item.data.name}`" title="编辑文件夹"
                    @click="emit('editFolder', item.data)"><Icon name="edit" :size="14" /></button>
          </div>
          <div v-if="item.type === 'folder'" v-show="!foldedFolders.has(item.data.id)">
            <button v-for="list in folderLists(item.data.id)" :key="list.id" class="nav-item folder-list"
                    :aria-current="list.id === store.list?.id" @click="emit('navigate', `list:${list.id}`)">
              <span v-if="list.icon" class="list-emoji">{{ list.icon }}</span>
              <Icon v-else :name="list.kind === 'note' ? 'noteList' : 'list'" />
              <span class="ellipsis" :title="list.name">{{ list.name }}</span>
              <svg v-if="list.color" class="list-color" viewBox="0 0 8 8" aria-hidden="true"><circle cx="4" cy="4" r="3" :fill="list.color" /></svg>
              <small>{{ store.counts.get(`list:${list.id}`) }}</small>
            </button>
          </div>
        </template>
        <button v-if="hidden.length" class="nav-item" :aria-expanded="archived" @click="archived = !archived">
          <Icon name="archived" /><span>已归档</span><Icon :name="archived ? 'down' : 'right'" :size="14" />
        </button>
        <div v-show="archived">
          <button v-for="list in hidden" :key="list.id" class="nav-item archived" :aria-current="list.id === store.list?.id"
                  @click="emit('navigate', `list:${list.id}`)">
            <Icon name="list" /><span class="ellipsis">{{ list.name }}</span>
          </button>
        </div>
      </div>
      <hr>
      <button v-for="[scope, icon] in history" :key="scope" class="nav-item" :aria-current="store.scope === scope"
              @click="emit('navigate', scope)">
        <Icon :name="icon" /><span>{{ viewNames[scope] }}</span><small>{{ store.counts.get(scope) }}</small>
      </button>
    </div>
    <div class="week-strip" aria-label="本周">
      <button v-for="{ day, date, label } in week" :key="day" :title="day" :aria-label="day"
              :class="{ today: day === store.today }" :aria-current="store.scope === `day:${day}`"
              @click="emit('navigate', `day:${day}`)"><small>{{ label }}</small><span>{{ date }}</span></button>
    </div>
  </nav>
</template>
