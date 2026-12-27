// Pure colour helpers for the list colour draft field. Nothing here touches the
// DOM so node:test can import the file directly. Values follow QColor's ranges:
// hue 0..359, saturation and value 0..255. Colours are opaque '#RRGGBB' only.

export interface Hsv {
  readonly h: number
  readonly s: number
  readonly v: number
}

// 表单内直接展示的 7 个快捷色（空串单独表示“无颜色”）。
export const QUICK_COLORS: readonly string[] = ['#FF6161', '#FFAC38', '#FFD324', '#E6EA49', '#35D870', '#4CA1FF', '#6E75F4']
const QUICK_NAMES: readonly string[] = ['红色', '橙色', '黄色', '黄绿色', '绿色', '蓝色', '紫色']

// 自定义弹层的五组预设色，移植自 src/ui/ColorPickerPopup.cpp 的 kPresetGroups。
// 这是用户可选的数据，不是主题色，因此允许固定字面量。
export const PRESET_GROUPS: readonly { readonly title: string; readonly colors: readonly string[] }[] = [
  { title: '马卡龙', colors: ['#F68F8A', '#F8C3B2', '#FCDEAA', '#C2DED0', '#63C5D2', '#6FAAF3', '#C09EEB', '#F678AC'] },
  { title: '莫兰迪', colors: ['#D27762', '#F7C989', '#DCDE6B', '#A7C9B9', '#7BCAD3', '#86A9DE', '#AD94C7', '#C77B9B'] },
  { title: '洛可可', colors: ['#BE7471', '#DD882E', '#E3CE7B', '#76A692', '#5DAF9C', '#4682B4', '#838BB0', '#CB8A90'] },
  { title: '经典', colors: ['#EC6666', '#F2B04B', '#FFD966', '#DDE358', '#5DD1A8', '#4AA6EF', '#CF66F7', '#ED70A5'] },
  { title: '孟菲斯', colors: ['#EF2D24', '#FF7D5D', '#FFD457', '#02DBB2', '#34BAC5', '#8C5EFA', '#CE89FE', '#F964C2'] },
]
export const PRESET_COLORS: readonly string[] = PRESET_GROUPS.flatMap(group => group.colors)

const HEX = /^[0-9A-Fa-f]{6}$/

/** Returns '' unless the text is a 6 digit hex colour with an optional leading '#'. */
export function normalizeHex(value: unknown): string {
  if (typeof value !== 'string') return ''
  const text = value.trim()
  const body = text.startsWith('#') ? text.slice(1) : text
  return HEX.test(body) ? `#${body.toUpperCase()}` : ''
}

export function hexToRgb(value: unknown): [number, number, number] | null {
  const hex = normalizeHex(value)
  if (!hex) return null
  return [parseInt(hex.slice(1, 3), 16), parseInt(hex.slice(3, 5), 16), parseInt(hex.slice(5, 7), 16)]
}

export function quickColorName(value: unknown): string {
  const index = QUICK_COLORS.indexOf(normalizeHex(value))
  return index < 0 ? '' : QUICK_NAMES[index]
}

function clamp(value: number, min: number, max: number) {
  return Math.min(max, Math.max(min, value))
}

function wrapHue(hue: number) {
  return ((Math.round(hue) % 360) + 360) % 360
}

/** HSV (h 0..359, s/v 0..255, rounded like QColor::fromHsv) to '#RRGGBB'. */
export function hsvToHex(hue: number, saturation: number, value: number): string {
  const h = wrapHue(hue)
  const s = clamp(Math.round(saturation), 0, 255) / 255
  const v = clamp(Math.round(value), 0, 255) / 255
  const sector = Math.floor(h / 60) % 6
  const f = h / 60 - Math.floor(h / 60)
  const p = v * (1 - s)
  const q = v * (1 - f * s)
  const t = v * (1 - (1 - f) * s)
  const [r, g, b] = [[v, t, p], [q, v, p], [p, v, t], [p, q, v], [t, p, v], [v, p, q]][sector]
  const channel = (part: number) => Math.round(clamp(part, 0, 1) * 255).toString(16).padStart(2, '0').toUpperCase()
  return `#${channel(r)}${channel(g)}${channel(b)}`
}

/** '#RRGGBB' to HSV; achromatic colours report hue 0 (QColor's -1 is mapped like the Qt picker). */
export function hexToHsv(value: unknown): Hsv | null {
  const rgb = hexToRgb(value)
  if (!rgb) return null
  const [r, g, b] = rgb
  const max = Math.max(r, g, b)
  const min = Math.min(r, g, b)
  const delta = max - min
  let hue = 0
  if (delta > 0) {
    if (max === r) hue = 60 * (((g - b) / delta) % 6)
    else if (max === g) hue = 60 * ((b - r) / delta + 2)
    else hue = 60 * ((r - g) / delta + 4)
  }
  return { h: wrapHue(hue), s: max ? Math.round(delta / max * 255) : 0, v: max }
}
