<script setup lang="ts">
import { computed } from 'vue'
import type { Task } from './api.ts'
import { useTasks } from './tasks.ts'
import Icon from './Icon.vue'

const props = defineProps<{ task: Task }>()
const store = useTasks()
const label = computed(() => props.task.completed ? '标为未完成' : '标为已完成')
</script>

<template>
  <span v-if="task.kind === 'note'" class="check-button"><Icon name="note" :size="18" /></span>
  <button v-else class="check-button" role="checkbox" :aria-checked="task.completed" :aria-label="`${label}：${task.title}`"
          v-tooltip="label" :class="`priority-${task.priority || 0}`"
          :disabled="!!store.writing || task.deleted || task.status === 'abandoned' || store.expired || store.conflict || store.lists.get(task.listId)?.archived"
          @click="store.change(task, { completed: !task.completed })">
    <Icon v-if="task.completed" name="completed" :size="17" />
    <Icon v-else-if="task.status === 'abandoned'" name="abandoned" :size="17" />
    <template v-else>
      <Icon class="normal-check" name="checkbox" :size="17" />
      <Icon class="hover-check" name="hoverCheck" :size="17" />
    </template>
  </button>
</template>
