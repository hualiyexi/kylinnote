<script setup lang="ts">
import { computed, nextTick, onBeforeUnmount, onMounted, ref, useId, watch } from 'vue'
import Icon from './Icon.vue'
import { PRESET_COLORS, PRESET_GROUPS, QUICK_COLORS, hexToHsv, hsvToHex, normalizeHex, quickColorName } from './color.ts'

// 清单颜色草稿字段：v-model 为 ''（无颜色）或 '#RRGGBB'。选色只更新模型，由父表单保存。
// 弹层是叠在父 <dialog> 上的第二个模态 <dialog>：Esc / 点击外部关闭且不提交，
// 自定义页 Enter 保存、取消仅返回预设页；未改动 HSV 时提交的仍是精确的十六进制值。
const props = withDefaults(defineProps<{ label?: string; disabled?: boolean }>(), { label: '清单颜色', disabled: false })
const model = defineModel<string>({ default: '' })

const current = computed(() => normalizeHex(model.value))
// 非快捷色（40 色预设或自定义）回填到自定义入口。
const customColor = computed(() => (current.value && !QUICK_COLORS.includes(current.value)) ? current.value : '')
const customLabel = computed(() => (customColor.value ? `自定义颜色 ${customColor.value}` : '自定义颜色'))
const swatches = computed(() => [
  { value: '', label: '无颜色' },
  ...QUICK_COLORS.map(hex => ({ value: hex, label: `${quickColorName(hex)} ${hex}` })),
])
const stopIndex = computed(() => Math.max(0, swatches.value.findIndex(swatch => swatch.value === current.value)))

const field = ref<HTMLElement>()
const trigger = ref<HTMLButtonElement>()

function pick(hex: string) {
  model.value = hex
}

function focusSwatch(index: number) {
  void nextTick(() => field.value?.querySelectorAll<HTMLButtonElement>('.swatch')[index]?.focus())
}

// 表单内一行色块：roving tabindex，方向键 / Home / End 直接选中（与 DateGrid 一致）。
function swatchKey(event: KeyboardEvent, index: number) {
  const steps: Record<string, number> = { ArrowLeft: -1, ArrowUp: -1, ArrowRight: 1, ArrowDown: 1 }
  let next = index
  if (steps[event.key]) next = (index + steps[event.key] + swatches.value.length) % swatches.value.length
  else if (event.key === 'Home') next = 0
  else if (event.key === 'End') next = swatches.value.length - 1
  else return
  event.preventDefault()
  pick(swatches.value[next].value)
  focusSwatch(next)
}

// ---------------------------------------------------------------------------
// 二级弹层：5 组 40 色预设 + 自定义页（饱和度/明度平面、色相条、HEX）。
// ---------------------------------------------------------------------------
const uid = useId()
const dialog = ref<HTMLDialogElement>()
const page = ref<'preset' | 'custom'>('preset')
const isOpen = ref(false)
const presetStop = ref(0)
const plane = ref<HTMLDivElement>()
const hueBar = ref<HTMLDivElement>()
const hexInput = ref<HTMLInputElement>()
const hue = ref(0)
const sat = ref(255)
const val = ref(255)
const hexText = ref('')
const hexError = ref('')
const presetOffsets = PRESET_GROUPS.map((_, index) =>
  PRESET_GROUPS.slice(0, index).reduce((sum, group) => sum + group.colors.length, 0))

const presetIndex = computed(() => PRESET_COLORS.indexOf(current.value))
const satPercent = computed(() => Math.round(sat.value / 255 * 100))
const valPercent = computed(() => Math.round(val.value / 255 * 100))
const huePercent = computed(() => hue.value / 359 * 100)
const hueColor = computed(() => hsvToHex(hue.value, 255, 255))
const previewColor = computed(() => normalizeHex(hexText.value) || hsvToHex(hue.value, sat.value, val.value))

let opener: HTMLElement | null = null
let anchor: DOMRect | null = null
let pressedOutside = false
let drag: 'plane' | 'hue' | null = null

const clamp01 = (value: number) => Math.min(1, Math.max(0, value))

function loadCustom(hex: string) {
  const hsv = hexToHsv(hex)
  if (!hsv) return
  hue.value = hsv.h
  sat.value = hsv.s
  val.value = hsv.v
  hexText.value = normalizeHex(hex).slice(1)
}

// HSV 改动才重算 HEX；这样未被改动的初始色不会被 RGB↔HSV 舍入改写。
function setHsv(h: number, s: number, v: number) {
  hue.value = ((h % 360) + 360) % 360
  sat.value = Math.min(255, Math.max(0, Math.round(s)))
  val.value = Math.min(255, Math.max(0, Math.round(v)))
  hexText.value = hsvToHex(hue.value, sat.value, val.value).slice(1)
  hexError.value = ''
}

function presetButtons() {
  return Array.from(dialog.value?.querySelectorAll<HTMLButtonElement>('.preset-row .swatch') || [])
}

function focusPreset(index: number) {
  void nextTick(() => presetButtons()[index]?.focus())
}

function place() {
  const el = dialog.value
  if (!el || !anchor) return
  const gap = 6
  const margin = 8
  let top = anchor.bottom + gap
  // 下方放不下且上方放得下时向上弹出，最后把整张卡片夹在视口内。
  if (top + el.offsetHeight > innerHeight - margin && anchor.top - gap - el.offsetHeight >= margin)
    top = anchor.top - gap - el.offsetHeight
  top = Math.max(margin, Math.min(top, innerHeight - el.offsetHeight - margin))
  const left = Math.max(margin, Math.min(anchor.left, innerWidth - el.offsetWidth - margin))
  el.style.left = `${left}px`
  el.style.top = `${top}px`
}

function reposition() {
  if (isOpen.value) place()
}

function openPicker() {
  const el = dialog.value
  const target = trigger.value
  if (!el || !target || el.open || props.disabled) return
  opener = target
  anchor = target.getBoundingClientRect()
  page.value = 'preset'
  hexError.value = ''
  presetStop.value = Math.max(0, presetIndex.value)
  // 无颜色时沿用上次的 HSV 状态；首次打开默认纯红。
  if (current.value) loadCustom(current.value)
  else if (!normalizeHex(hexText.value)) loadCustom(hsvToHex(hue.value, sat.value, val.value))
  el.showModal()
  isOpen.value = true
  place()
  void nextTick(() => focusPreset(presetStop.value))
}

function close() {
  if (dialog.value?.open) dialog.value.close()
}

function closed() {
  isOpen.value = false
  dragEnd()
  const target = opener
  opener = null
  if (target?.isConnected) target.focus()
}

// 预设页方向键只移动焦点（移动即提交会让键盘用户无法浏览）。
function presetKey(event: KeyboardEvent, index: number) {
  let next = index
  switch (event.key) {
    case 'ArrowLeft': next = index - 1; break
    case 'ArrowRight': next = index + 1; break
    case 'ArrowUp': next = index - 8; break
    case 'ArrowDown': next = index + 8; break
    case 'Home': next = 0; break
    case 'End': next = PRESET_COLORS.length - 1; break
    default: return
  }
  event.preventDefault()
  presetStop.value = Math.max(0, Math.min(next, PRESET_COLORS.length - 1))
  focusPreset(presetStop.value)
}

function openCustom() {
  page.value = 'custom'
  hexError.value = ''
  void nextTick(() => {
    place()
    plane.value?.focus()
  })
}

function backToPresets() {
  page.value = 'preset'
  void nextTick(() => {
    place()
    dialog.value?.querySelector<HTMLButtonElement>('.custom-row')?.focus()
  })
}

function planeDown(event: MouseEvent) {
  if (event.button !== 0) return
  event.preventDefault()
  plane.value?.focus()
  drag = 'plane'
  applyPlane(event)
  document.addEventListener('mousemove', dragMove)
  document.addEventListener('mouseup', dragEnd)
}

function applyPlane(event: MouseEvent) {
  const rect = plane.value?.getBoundingClientRect()
  if (!rect || !rect.width || !rect.height) return
  const x = clamp01((event.clientX - rect.left) / rect.width)
  const y = clamp01((event.clientY - rect.top) / rect.height)
  setHsv(hue.value, Math.round(x * 255), 255 - Math.round(y * 255))
}

function hueDown(event: MouseEvent) {
  if (event.button !== 0) return
  event.preventDefault()
  hueBar.value?.focus()
  drag = 'hue'
  applyHue(event)
  document.addEventListener('mousemove', dragMove)
  document.addEventListener('mouseup', dragEnd)
}

function applyHue(event: MouseEvent) {
  const rect = hueBar.value?.getBoundingClientRect()
  if (!rect || !rect.width) return
  setHsv(Math.round(clamp01((event.clientX - rect.left) / rect.width) * 359), sat.value, val.value)
}

function dragMove(event: MouseEvent) {
  if (drag === 'plane') applyPlane(event)
  else if (drag === 'hue') applyHue(event)
}

function dragEnd() {
  drag = null
  document.removeEventListener('mousemove', dragMove)
  document.removeEventListener('mouseup', dragEnd)
}

function planeKey(event: KeyboardEvent) {
  const step = event.shiftKey ? 1 : 5
  let s = sat.value
  let v = val.value
  switch (event.key) {
    case 'ArrowLeft': s -= step; break
    case 'ArrowRight': s += step; break
    case 'ArrowUp': v += step; break
    case 'ArrowDown': v -= step; break
    case 'Home': s = 255; v = 255; break
    case 'End': s = 0; v = 0; break
    default: return
  }
  event.preventDefault()
  setHsv(hue.value, s, v)
}

function hueKey(event: KeyboardEvent) {
  const step = event.shiftKey ? 1 : 5
  let h = hue.value
  switch (event.key) {
    case 'ArrowLeft': case 'ArrowDown': h -= step; break
    case 'ArrowRight': case 'ArrowUp': h += step; break
    case 'Home': h = 0; break
    case 'End': h = 359; break
    default: return
  }
  event.preventDefault()
  setHsv(h, sat.value, val.value)
}

// HEX 只是高级辅助输入：输入合法的 6 位值时同步 HSV，其余交给保存时校验。
function hexTyped(event: Event) {
  const text = (event.target as HTMLInputElement).value.replace(/^#/, '')
  hexText.value = text
  hexError.value = ''
  const hsv = hexToHsv(text)
  if (hsv) {
    hue.value = hsv.h
    sat.value = hsv.s
    val.value = hsv.v
  }
}

function commitCustom() {
  const hex = normalizeHex(hexText.value)
  if (!hex) {
    hexError.value = '请输入 6 位十六进制颜色值，如 66CCFF'
    void nextTick(() => {
      hexInput.value?.focus()
      hexInput.value?.select()
    })
    return
  }
  pick(hex)
  close()
}

function customKey(event: KeyboardEvent) {
  if (event.key !== 'Enter' || event.isComposing) return
  // 按钮保留原生 Enter 激活（返回 / 取消 / 保存），其余焦点位置 Enter 即保存。
  if (event.target instanceof Element && event.target.closest('button')) return
  event.preventDefault()
  commitCustom()
}

function outside(event: MouseEvent) {
  const box = dialog.value?.getBoundingClientRect()
  if (!box) return false
  return event.clientX < box.left || event.clientX > box.right || event.clientY < box.top || event.clientY > box.bottom
}

function backdropDown(event: MouseEvent) {
  pressedOutside = outside(event)
}

// 只有按下与松开都在卡片外才算外部点击，避免拖动平面后在背景松开误关闭。
function backdropClick(event: MouseEvent) {
  const pressed = pressedOutside
  pressedOutside = false
  if (pressed && outside(event)) close()
}

// 卡片高度随页面切换、HEX 错误提示显隐而变化，变化后重新夹到视口内。
watch([page, hexError], () => { void nextTick(place) })
onMounted(() => window.addEventListener('resize', reposition))
onBeforeUnmount(() => {
  window.removeEventListener('resize', reposition)
  dragEnd()
  close()
})
</script>

<template>
  <div ref="field" class="color-field" role="group" :aria-label="props.label">
    <button v-for="(swatch, index) in swatches" :key="swatch.value || 'none'" type="button" class="swatch"
            :class="{ none: !swatch.value }" :aria-pressed="current === swatch.value" :aria-label="swatch.label" v-tooltip="swatch.label"
            :tabindex="index === stopIndex ? 0 : -1" :disabled="props.disabled"
            @click="pick(swatch.value)" @keydown="swatchKey($event, index)">
      <span class="dot" :style="swatch.value ? { background: swatch.value } : undefined"></span>
    </button>
    <button ref="trigger" type="button" class="swatch custom-entry" :class="{ selected: !!customColor }"
            :aria-label="customLabel" v-tooltip="customLabel" aria-haspopup="dialog"
            :aria-expanded="isOpen ? 'true' : 'false'" :aria-controls="uid" :disabled="props.disabled" @click="openPicker">
      <span class="dot rainbow"><span class="core" :style="customColor ? { background: customColor } : undefined"></span></span>
    </button>
    <Teleport to="body">
      <dialog :id="uid" ref="dialog" class="color-picker" aria-label="选择颜色"
              @cancel.prevent="close" @close="closed" @mousedown.self="backdropDown" @click.self="backdropClick">
        <div v-if="page === 'preset'" class="preset-page">
          <div v-for="(group, groupIndex) in PRESET_GROUPS" :key="group.title" class="preset-group" role="group" :aria-label="group.title">
            <div class="preset-title">{{ group.title }}</div>
            <div class="preset-row">
              <button v-for="(hex, colorIndex) in group.colors" :key="hex" type="button" class="swatch"
                      :aria-pressed="current === hex" :aria-label="`${group.title} ${hex}`" v-tooltip="hex"
                      :tabindex="presetOffsets[groupIndex] + colorIndex === presetStop ? 0 : -1"
                      @click="pick(hex); close()" @keydown="presetKey($event, presetOffsets[groupIndex] + colorIndex)">
                <span class="dot" :style="{ background: hex }"></span>
              </button>
            </div>
          </div>
          <button type="button" class="custom-row" @click="openCustom">
            <span class="dot rainbow"><span class="core"></span></span>自定义颜色
          </button>
        </div>
        <div v-else class="custom-page" @keydown="customKey">
          <div class="custom-head">
            <button type="button" class="icon-button flipped" aria-label="返回预设颜色" v-tooltip="'返回预设颜色'" @click="backToPresets">
              <Icon name="right" :size="16" />
            </button>
            <strong>自定义颜色</strong>
          </div>
          <div ref="plane" class="sv-plane" role="slider" tabindex="0" aria-label="饱和度与明度"
               aria-valuemin="0" aria-valuemax="100" :aria-valuenow="satPercent" :aria-valuetext="`饱和度 ${satPercent}%，明度 ${valPercent}%`"
               :style="{ backgroundColor: hueColor }" @mousedown="planeDown" @keydown="planeKey">
            <span class="sv-thumb" :style="{ left: `${satPercent}%`, top: `${100 - valPercent}%` }"></span>
          </div>
          <div ref="hueBar" class="hue-bar" role="slider" tabindex="0" aria-label="色相"
               aria-valuemin="0" aria-valuemax="359" :aria-valuenow="hue" :aria-valuetext="`色相 ${hue}°`"
               @mousedown="hueDown" @keydown="hueKey">
            <span class="hue-thumb" :style="{ left: `${huePercent}%` }"></span>
          </div>
          <div class="hex-row">
            <span class="preview" :style="{ background: previewColor }" aria-hidden="true"></span>
            <label class="hex-label" :for="`${uid}-hex`">#<input :id="`${uid}-hex`" ref="hexInput" :value="hexText" maxlength="7"
                   placeholder="RRGGBB" autocomplete="off" spellcheck="false" aria-label="十六进制颜色值"
                   :aria-invalid="hexError ? 'true' : 'false'" :aria-describedby="hexError ? `${uid}-error` : undefined"
                   @input="hexTyped"></label>
          </div>
          <p v-if="hexError" :id="`${uid}-error`" class="error" role="alert">{{ hexError }}</p>
          <footer>
            <button type="button" class="plain" @click="backToPresets">取消</button>
            <button type="button" class="primary" @click="commitCustom">保存</button>
          </footer>
        </div>
      </dialog>
    </Teleport>
  </div>
</template>

<style>
/* Chrome 78: no flex gap / :is() / inset / aspect-ratio. Dynamic colours only arrive through
   Vue style bindings (CSSOM), which the strict style-src CSP allows; no inline style attributes. */
.color-field { display: flex; align-items: center; flex-wrap: wrap; margin-top: 4px; }
.color-field .swatch, .color-picker .swatch {
  position: relative;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  flex: none;
  width: 26px;
  height: 26px;
  margin-right: 2px;
  border-radius: 7px;
}
.color-field .swatch:hover:not(:disabled), .color-picker .swatch:hover:not(:disabled) { background: var(--hover); }
.color-field .swatch:focus, .color-picker .swatch:focus { outline-offset: 1px; }
.color-field .dot, .color-picker .dot {
  position: relative;
  display: block;
  flex: none;
  width: 18px;
  height: 18px;
  border-radius: 50%;
  box-shadow: inset 0 0 0 1px var(--line);
}
/* 选中态双层圆环：表面色间隔环 + 强调色外环（对应旧 Qt PresetSwatch 的两圈画笔）。 */
.color-field .swatch[aria-pressed='true'] .dot, .color-field .swatch.selected .dot,
.color-picker .swatch[aria-pressed='true'] .dot {
  box-shadow: 0 0 0 2px var(--surface), 0 0 0 4px var(--accent), inset 0 0 0 1px var(--line);
}
.color-field .swatch.none .dot { background: var(--surface); }
.color-field .swatch.none .dot::after {
  content: '';
  position: absolute;
  top: 50%;
  left: 50%;
  width: 14px;
  height: 1px;
  margin: -0.5px 0 0 -7px;
  background: var(--secondary);
  transform: rotate(-45deg);
}
/* 自定义入口沿用旧 Qt 的彩虹锥形渐变环；选中自定义色时中心回填该颜色。
   18px 彩虹外圈内保持 12px 中心色点，四周留出真实 1px var(--surface) 间隔（外圈余 2px），
   中心点与彩虹环按同一圆心居中（3px 内缩）。 */
.color-field .dot.rainbow, .color-picker .dot.rainbow {
  background: conic-gradient(#ff0000 0%, #ffd300 17%, #00e533 33%, #00d8ff 50%, #355cff 67%, #c72aff 83%, #ff0000 100%);
}
.color-field .dot.rainbow .core, .color-picker .dot.rainbow .core {
  position: absolute;
  top: 3px;
  left: 3px;
  right: 3px;
  bottom: 3px;
  border-radius: 50%;
  background: var(--surface);
  box-shadow: 0 0 0 1px var(--surface);
}
.color-picker { position: fixed; margin: 0; width: 256px; padding: 12px; border: 1px solid var(--line); }
.color-picker::backdrop { background: transparent; }
.color-picker .preset-group + .preset-group { margin-top: 8px; }
.color-picker .preset-title { color: var(--muted); font-size: 12px; line-height: 18px; margin-bottom: 2px; }
.color-picker .preset-row { display: flex; }
.color-picker .custom-row {
  display: flex;
  align-items: center;
  width: 100%;
  height: 36px;
  margin-top: 10px;
  padding: 0 8px;
  border-radius: 8px;
  font-size: 13px;
  text-align: left;
}
.color-picker .custom-row:hover { background: var(--hover); }
.color-picker .custom-row .dot { margin-right: 8px; }
.color-picker .custom-head { display: flex; align-items: center; margin-bottom: 8px; }
.color-picker .custom-head .icon-button { margin-right: 6px; }
.color-picker .custom-head strong { font-size: 15px; line-height: 22px; }
.color-picker .sv-plane {
  position: relative;
  height: 144px;
  border-radius: 6px;
  cursor: crosshair;
  background-image: linear-gradient(to top, #000000, rgba(0, 0, 0, 0)), linear-gradient(to right, #ffffff, rgba(255, 255, 255, 0));
  box-shadow: inset 0 0 0 1px var(--line);
}
.color-picker .sv-plane:focus, .color-picker .hue-bar:focus { outline: 2px solid var(--accent); outline-offset: 1px; }
.color-picker .sv-thumb {
  position: absolute;
  width: 14px;
  height: 14px;
  border-radius: 50%;
  border: 2px solid var(--surface);
  box-shadow: 0 0 0 1px rgba(0, 0, 0, .55), inset 0 0 0 1px rgba(0, 0, 0, .55);
  transform: translate(-50%, -50%);
  pointer-events: none;
}
.color-picker .hue-bar {
  position: relative;
  height: 14px;
  margin-top: 10px;
  border-radius: 7px;
  cursor: pointer;
  background: linear-gradient(to right, #ff0000 0%, #ffff00 16.67%, #00ff00 33.33%, #00ffff 50%, #0000ff 66.67%, #ff00ff 83.33%, #ff0000 100%);
  box-shadow: inset 0 0 0 1px var(--line);
}
.color-picker .hue-thumb {
  position: absolute;
  top: -3px;
  width: 6px;
  height: 20px;
  margin-left: -3px;
  border-radius: 3px;
  background: var(--surface);
  box-shadow: 0 0 0 1px rgba(0, 0, 0, .55);
  pointer-events: none;
}
.color-picker .hex-row { display: flex; align-items: center; margin-top: 12px; }
.color-picker .preview {
  flex: none;
  width: 24px;
  height: 24px;
  margin-right: 8px;
  border-radius: 50%;
  box-shadow: inset 0 0 0 1px var(--line);
}
.color-picker .hex-label {
  display: flex;
  align-items: center;
  flex: 1;
  min-width: 0;
  height: 32px;
  margin: 0;
  padding: 0 8px;
  border: 1px solid var(--line);
  border-radius: 6px;
  color: var(--muted);
  font-size: 13px;
}
.color-picker .hex-label:focus-within { border-color: var(--accent); }
.color-picker .hex-label input {
  display: block;
  flex: 1;
  width: 100%;
  height: 100%;
  min-width: 0;
  margin: 0;
  padding: 0 0 0 3px;
  border: 0;
  border-radius: 0;
  color: var(--text);
  font: inherit;
  font-size: 14px;
  letter-spacing: 1px;
  text-transform: uppercase;
  outline: 0;
  background: transparent;
}
.color-picker .error { margin-top: 8px; font-size: 13px; }
.color-picker footer { margin-top: 12px; }
.color-picker footer button { flex: 1; }
</style>
