<script setup lang="ts">
import { onMounted, onUnmounted, ref } from 'vue'
import { TOOLTIP_ID, tooltipController } from './tooltip.ts'

// 全应用唯一的浮层：控制器在显示时把它移入 body，或移入锚点所在的打开 <dialog>。
const surface = ref<HTMLElement>()

onMounted(() => {
  tooltipController.setSurface(surface.value ?? null)
  tooltipController.start()
})

onUnmounted(() => {
  tooltipController.stop()
  tooltipController.setSurface(null)
})
</script>

<template>
  <Teleport to="body">
    <div :id="TOOLTIP_ID" ref="surface" class="kl-tooltip" role="tooltip" hidden></div>
  </Teleport>
</template>

<style scoped>
/* 与原生 AppToolTip 对齐：13px 正文、18px 行高、3px 8px 内边距、6px 圆角、深灰底白字。 */
.kl-tooltip {
  position: fixed;
  z-index: 1000;
  left: 0;
  top: 0;
  box-sizing: border-box;
  width: max-content;
  max-width: 248px;
  padding: 3px 8px;
  border-radius: 6px;
  background: rgba(25, 25, 25, .90);
  color: #fff;
  font: 400 13px/18px var(--font);
  text-align: left;
  white-space: normal;
  overflow-wrap: break-word;
  pointer-events: none;
  user-select: none;
}

.kl-tooltip[hidden] { display: none; }
</style>
