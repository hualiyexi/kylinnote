<script setup lang="ts">
import { computed } from 'vue'
import Icon, { type IconName } from './Icon.vue'
import { EMOJI_SYMBOL_PREFIX, emojiAssetId, firstEmojiIn } from './emoji.ts'
import sprite from './assets/emoji/twemoji-sprite.svg?raw'
import './emoji.css'

// 彩色 emoji 字形：只显示内置的 Twemoji SVG（Twemoji 14.0.2，CC-BY-4.0），同一个 <symbol> 精灵随 JS 打包，
// 注入文档一次后用 <use> 引用，没有运行时网络请求；不声明字体、不引用本机字体，不用系统 emoji 字体或文本后备。
// 库外历史值保留存储字符串，这里显示现有的默认 SVG 图标（与原生 NavigationListWidget 的回退一致）。
const props = withDefaults(defineProps<{
  /** 存储的图标字符串，取其中第一个 emoji（与 Qt 的 firstEmojiIn 相同）。 */
  value?: string
  size?: number
  /** 值为空或库外时显示的默认图标，来自现有图标精灵。 */
  fallback?: IconName
  /** 提供时作为 role="img" 的无障碍名称；省略则对辅助技术隐藏（由外层按钮命名）。 */
  label?: string
}>(), { value: '', size: 20, fallback: 'list', label: '' })

const SPRITE_ID = 'kl-emoji-sprite'

// 精灵只注入一次：首个字形创建时插到 <body> 开头，与图标精灵并列（无 style 属性，CSP style-src 'self' 可过）。
function ensureSprite() {
  if (typeof document === 'undefined' || document.getElementById(SPRITE_ID)) return
  document.body.insertAdjacentHTML('afterbegin', sprite)
}
ensureSprite()

const assetId = computed(() => emojiAssetId(firstEmojiIn(props.value)))
</script>

<template>
  <svg v-if="assetId" class="emoji-glyph" :width="props.size" :height="props.size" viewBox="0 0 36 36"
       :role="props.label ? 'img' : undefined" :aria-label="props.label || undefined"
       :aria-hidden="props.label ? undefined : 'true'" focusable="false">
    <use :href="`#${EMOJI_SYMBOL_PREFIX}${assetId}`" />
  </svg>
  <Icon v-else :name="props.fallback" :size="props.size" />
</template>
