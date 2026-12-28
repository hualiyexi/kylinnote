<script setup lang="ts">
import { useTasks } from './tasks.ts'
import logo from './logo.svg'

const store = useTasks()
defineProps<{ size: number; decorative?: boolean }>()
</script>

<template>
  <img class="profile-avatar" :class="{ 'custom-avatar': store.customAvatar }" :src="store.avatarUrl || logo"
       :width="size" :height="size" :alt="decorative ? '' : store.customAvatar ? '自定义头像' : store.productName"
       draggable="false">
</template>
