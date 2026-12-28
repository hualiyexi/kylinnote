<script setup lang="ts">
import { useTasks } from './tasks.ts'
import logo from './logo.svg'

const store = useTasks()
defineProps<{ size: number; decorative?: boolean }>()
</script>

<template>
  <img class="profile-avatar" :class="store.avatarClasses" :src="store.avatarUrl || logo"
       :width="size" :height="size" :alt="decorative ? '' : store.avatarAlt"
       draggable="false">
</template>
