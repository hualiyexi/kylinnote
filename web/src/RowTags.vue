<script setup lang="ts">
import { computed, onBeforeUnmount, onMounted, ref, watch } from 'vue'
import { tagTone } from './tags.ts'

const props = defineProps<{ tags: readonly string[] }>()
const root = ref<HTMLSpanElement>()
const candidates = computed(() => Array.from({ length: Math.min(2, props.tags.length) + 1 }, (_, index) =>
  Math.min(2, props.tags.length) - index))
const shown = ref(0)
let observer: ResizeObserver | undefined

function fit() {
  if (!root.value?.parentElement) return
  // Measure against the row's width cap, not the width of the chips currently
  // on screen: a +N-only strip must be able to grow when the row gets wider.
  const room = root.value.parentElement.clientWidth * parseFloat(getComputedStyle(root.value).maxWidth) / 100
  const match = Array.from(root.value.querySelectorAll<HTMLElement>('[data-tag-fit]'))
    .find(item => item.getBoundingClientRect().width <= room)
  shown.value = Number(match?.dataset.tagFit || 0)
}

function measure() {
  if (!root.value?.parentElement) return
  observer?.disconnect()
  observer?.observe(root.value.parentElement)
  root.value.querySelectorAll('[data-tag-fit]').forEach(item => observer?.observe(item))
  fit()
}

onMounted(() => {
  observer = new ResizeObserver(fit)
  measure()
})
watch(() => props.tags, measure, { flush: 'post' })
onBeforeUnmount(() => observer?.disconnect())
</script>

<template>
  <span ref="root" class="row-tags" v-tooltip="tags.join('、')" :aria-label="`标签：${tags.join('、')}`">
    <span v-for="count in candidates" :key="count" class="row-tag-line"
          :class="count === shown ? 'row-tag-visible' : 'row-tag-measure'" :data-tag-fit="count" aria-hidden="true">
      <span v-for="tag in tags.slice(0, count)" :key="tag" class="tag-chip" :data-tone="tagTone(tag)">
        <span class="tag-chip-text">{{ tag }}</span>
      </span>
      <span v-if="tags.length > count" class="row-tag-more">+{{ tags.length - count }}</span>
    </span>
  </span>
</template>

<style scoped>
.row-tags { position: relative; display: block; flex: 0 1 auto; min-width: 0; max-width: 30%; margin-left: 8px; overflow: hidden; }
@media (max-width: 560px) { .row-tags { max-width: 24%; margin-left: 5px; } }
.row-tag-line { display: flex; align-items: center; width: max-content; height: 18px; white-space: nowrap; }
.row-tag-measure { position: absolute; top: 0; left: 0; visibility: hidden; }
.row-tag-line > * + * { margin-left: 4px; }
.row-tag-line .tag-chip { max-width: 78px; height: 18px; padding: 0 5px; font-size: 11px; }
.row-tag-more { flex: none; padding: 0 1px; color: var(--link); font-size: 11px; line-height: 18px; }
</style>
