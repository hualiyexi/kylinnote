<script setup lang="ts">
import { computed, ref } from 'vue'
import { useTasks } from './tasks.ts'
import { shiftDay, viewNames, type Scope } from './views.ts'
import Icon, { type IconName } from './Icon.vue'

const emit = defineEmits<{ navigate: [scope: Scope]; newList: [] }>()
const store = useTasks()
const expanded = ref(true)
const archived = ref(false)
const smart: [keyof typeof viewNames, IconName][] = [
  ['all', 'grid'], ['today', 'calendar'], ['tomorrow', 'tomorrow'], ['week', 'week'],
  ['starred', 'star'], ['desktop', 'desktop'],
]
const history: [keyof typeof viewNames, IconName][] = [
  ['completed', 'done'], ['abandoned', 'abandoned'], ['trash', 'trash'],
]
const available = computed(() => store.data.lists.filter(list => !list.archived && list.id !== store.data.inboxId))
const hidden = computed(() => store.data.lists.filter(list => list.archived))
const inbox = computed<Scope>(() => `list:${store.data.inboxId}`)
const week = computed(() => {
  const weekday = (new Date(store.today).getUTCDay() + 6) % 7
  return Array.from('一二三四五六日', (label, index) => {
    const day = shiftDay(store.today, index - weekday)
    return { label, day, date: Number(day.slice(8)) }
  })
})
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
        <button class="icon-button new-list" aria-label="新建清单" title="新建清单" :disabled="!store.ready || store.expired"
                @click="emit('newList')"><Icon name="plus" :size="16" /></button>
      </div>
      <div v-show="expanded">
        <button v-for="list in available" :key="list.id" class="nav-item" :aria-current="list.id === store.list?.id"
                @click="emit('navigate', `list:${list.id}`)">
          <Icon :name="list.kind === 'note' ? 'noteList' : 'list'" />
          <span class="ellipsis" :title="list.name">{{ list.name }}</span><small>{{ store.counts.get(`list:${list.id}`) }}</small>
        </button>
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
