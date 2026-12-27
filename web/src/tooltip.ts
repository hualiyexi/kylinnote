/**
 * 全局 Tooltip：一个浮层 + 一个 Vue 指令，替代各处原生 `title`。
 *
 * 集成方式：
 *   app.directive('tooltip', vTooltip)      // 或 installTooltip(app)
 *   <Tooltip />                             // App.vue 中挂载一次，提供唯一浮层
 *   <button v-tooltip="'任务'">…</button>
 *   <button v-tooltip="{ text: hint, disabled: !hint }">…</button>
 *   <button v-tooltip>                      // 裸指令：沿用并移除 title 属性
 *
 * 职责划分：
 *   - 指令只保存 binding 值、移除原生 title，并在绑定变化 / 卸载时通知控制器。
 *   - Tooltip.vue 提供唯一浮层，调用 start()/stop() 挂载全局事件委托。
 *   - 控制器负责：hover 静止 500ms 后出现；离开、按下、滚动、Esc、卸载立即关闭；
 *     键盘 focus 可显示、触摸不触发；视口翻转与夹取；可见时设置 aria-describedby，
 *     隐藏时还原原值。
 *
 * 浮层默认挂在 body；锚点位于打开的 <dialog> 内时会同步移入该 dialog（原生模态
 * 对话框位于 top layer，body 内的固定定位元素会被它和遮罩盖住），隐藏时移回 body。
 *
 * 纯函数 normalizeTooltip / placeTooltip 与可注入 scheduler 的 TooltipController
 * 可直接在 Node 中测试；本文件不在导入时访问 DOM，也不依赖 Vue 运行时。
 */
import type { App, ObjectDirective } from 'vue'

export const TOOLTIP_ID = 'kl-tooltip'
export const TOOLTIP_DELAY = 500
export const TOOLTIP_GAP = 6
export const TOOLTIP_MARGIN = 8
/** 指针抖动不超过这个距离时不重置 500ms 静止计时。 */
export const HOVER_TOLERANCE = 4

export type TooltipPlacement = 'top' | 'bottom'

export interface TooltipRect {
  left: number
  top: number
  width: number
  height: number
}

export interface TooltipSize {
  width: number
  height: number
}

export interface TooltipViewport {
  width: number
  height: number
}

export interface TooltipPosition {
  left: number
  top: number
  placement: TooltipPlacement
}

export interface TooltipOptions {
  text: string
  disabled?: boolean
  /** 覆盖默认的 500ms；0 表示立即显示。 */
  delay?: number
}

export type TooltipBinding = string | TooltipOptions | null | undefined

export interface TooltipEntry {
  text: string
  disabled: boolean
  delay: number
}

export interface TooltipScheduler {
  set(callback: () => void, delay: number): unknown
  clear(handle: unknown): void
}

export interface TooltipControllerOptions {
  /** 全局默认延迟，默认 500ms。 */
  delay?: number
  /** 浮层与锚点的间距，默认 6px。 */
  gap?: number
  /** 浮层与视口边缘的最小间距，默认 8px。 */
  margin?: number
  /** 可注入的定时器，默认使用全局 setTimeout / clearTimeout。 */
  scheduler?: TooltipScheduler
  /** 可注入的视口尺寸，默认 window.innerWidth / innerHeight。 */
  viewport?: () => TooltipViewport
  /** 浮层挂载点；参数为 null 表示隐藏时的默认挂载点（body）。 */
  mountPoint?: (anchor: Element | null) => HTMLElement
}

const defaultScheduler: TooltipScheduler = {
  set: (callback, delay) => setTimeout(callback, delay),
  clear: handle => clearTimeout(handle as ReturnType<typeof setTimeout>),
}

function defaultViewport(): TooltipViewport {
  return { width: window.innerWidth, height: window.innerHeight }
}

function defaultMountPoint(anchor: Element | null): HTMLElement {
  // 原生模态 <dialog> 在 top layer 中，body 内的浮层会被它和 ::backdrop 盖住。
  const dialog = anchor?.closest('dialog[open]') as HTMLElement | null
  return dialog || document.body
}

/** 把 binding 值规范化为 { text, disabled, delay }；非字符串标量视为空。 */
export function normalizeTooltip(value: TooltipBinding, fallbackDelay = TOOLTIP_DELAY): TooltipEntry {
  const raw: TooltipOptions | null = typeof value === 'string'
    ? { text: value }
    : value && typeof value === 'object' ? value : null
  const textValue = raw ? raw.text : ''
  const text = typeof textValue === 'string' ? textValue.trim()
    : typeof textValue === 'number' && Number.isFinite(textValue) ? String(textValue) : ''
  const delay = raw && typeof raw.delay === 'number' && Number.isFinite(raw.delay)
    ? Math.max(0, raw.delay) : fallbackDelay
  return { text, disabled: raw?.disabled === true, delay }
}

/** 便捷取值：返回规范化后的提示文本。 */
export function tooltipText(value: TooltipBinding): string {
  return normalizeTooltip(value).text
}

/** 裸指令（v-tooltip 无表达式）沿用元素当前的 title，其余情况以 binding 为准。 */
function resolveEntry(element: Element, value: TooltipBinding, fallbackDelay: number): TooltipEntry {
  const entry = normalizeTooltip(value, fallbackDelay)
  if (entry.text || value !== undefined) return entry
  const title = element.getAttribute('title')
  return title ? { ...entry, text: title.trim() } : entry
}

function stripTitle(element: Element): void {
  if (element.getAttribute('title') !== null) element.removeAttribute('title')
}

function isElement(value: unknown): value is Element {
  return !!value && typeof value === 'object' && typeof (value as Element).getBoundingClientRect === 'function'
}

function isNode(value: unknown): value is Node {
  return !!value && typeof value === 'object' && typeof (value as Node).nodeType === 'number'
}

/**
 * 纯定位计算：优先放在锚点上方并水平居中；上方放不下且下方更宽裕时翻到下方；
 * 最后把浮层夹取在视口内（留 margin 边距）。坐标使用视口坐标（getBoundingClientRect）。
 */
export function placeTooltip(
  anchor: TooltipRect,
  tip: TooltipSize,
  viewport: TooltipViewport,
  gap = TOOLTIP_GAP,
  margin = TOOLTIP_MARGIN,
): TooltipPosition {
  const above = anchor.top - margin
  const below = viewport.height - anchor.top - anchor.height - margin
  const fitsAbove = tip.height + gap <= above
  const placement: TooltipPlacement = fitsAbove || below <= above ? 'top' : 'bottom'
  const wanted = placement === 'top'
    ? anchor.top - tip.height - gap
    : anchor.top + anchor.height + gap
  const maxLeft = Math.max(margin, viewport.width - margin - tip.width)
  const maxTop = Math.max(margin, viewport.height - margin - tip.height)
  return {
    left: Math.round(Math.min(Math.max(margin, anchor.left + (anchor.width - tip.width) / 2), maxLeft)),
    top: Math.round(Math.min(Math.max(margin, wanted), maxTop)),
    placement,
  }
}

/**
 * Tooltip 控制器。全局只应有一个实例（见文件末尾的 tooltipController）。
 * 事件处理方法都是公开的箭头函数，Tooltip.vue 既可以调用 start() 交给控制器委托，
 * 也可以自己注册监听后转发。
 */
export class TooltipController {
  private readonly entries = new WeakMap<Element, TooltipEntry>()
  private readonly describedBy = new WeakMap<Element, string | null>()
  private readonly fallbackDelay: number
  private readonly gap: number
  private readonly margin: number
  private readonly scheduler: TooltipScheduler
  private readonly viewport: () => TooltipViewport
  private readonly mountPoint: (anchor: Element | null) => HTMLElement

  private surface: HTMLElement | null = null
  private active: Element | null = null
  private pending: Element | null = null
  private timer: unknown
  private keyboard = false
  private pointerX = 0
  private pointerY = 0
  private doc: Document | null = null
  private win: Window | null = null
  private listening = false

  constructor(options: TooltipControllerOptions = {}) {
    this.fallbackDelay = options.delay ?? TOOLTIP_DELAY
    this.gap = options.gap ?? TOOLTIP_GAP
    this.margin = options.margin ?? TOOLTIP_MARGIN
    this.scheduler = options.scheduler ?? defaultScheduler
    this.viewport = options.viewport ?? defaultViewport
    this.mountPoint = options.mountPoint ?? defaultMountPoint
  }

  /** 注册唯一浮层；替换或清空时先隐藏。 */
  setSurface(element: HTMLElement | null): void {
    if (this.surface === element) return
    this.hide()
    this.surface = element
  }

  /** 挂载全局事件委托；重复调用不会重复注册。 */
  start(doc: Document = document, win: Window = window): void {
    if (this.listening) return
    this.doc = doc
    this.win = win
    doc.addEventListener('pointerover', this.pointerOver, true)
    doc.addEventListener('pointerout', this.pointerOut, true)
    doc.addEventListener('pointermove', this.pointerMove, { capture: true, passive: true })
    doc.addEventListener('pointerdown', this.pointerDown, true)
    doc.addEventListener('focusin', this.focusIn, true)
    doc.addEventListener('focusout', this.focusOut, true)
    doc.addEventListener('keydown', this.keyDown, true)
    doc.addEventListener('visibilitychange', this.visibilityChange)
    doc.addEventListener('close', this.dialogClose, true)
    win.addEventListener('scroll', this.scroll, { capture: true, passive: true })
    win.addEventListener('resize', this.resize, { passive: true })
    win.addEventListener('blur', this.windowBlur)
    this.listening = true
  }

  /** 移除全部全局监听、取消计时并隐藏；卸载 Tooltip.vue 时调用。 */
  stop(): void {
    const doc = this.doc
    const win = this.win
    if (this.listening && doc && win) {
      doc.removeEventListener('pointerover', this.pointerOver, true)
      doc.removeEventListener('pointerout', this.pointerOut, true)
      doc.removeEventListener('pointermove', this.pointerMove, true)
      doc.removeEventListener('pointerdown', this.pointerDown, true)
      doc.removeEventListener('focusin', this.focusIn, true)
      doc.removeEventListener('focusout', this.focusOut, true)
      doc.removeEventListener('keydown', this.keyDown, true)
      doc.removeEventListener('visibilitychange', this.visibilityChange)
      doc.removeEventListener('close', this.dialogClose, true)
      win.removeEventListener('scroll', this.scroll, true)
      win.removeEventListener('resize', this.resize)
      win.removeEventListener('blur', this.windowBlur)
    }
    this.doc = null
    this.win = null
    this.listening = false
    this.hide()
  }

  /** 指令 mounted / updated：保存 binding 值并移除原生 title。 */
  attach(element: Element, value: TooltipBinding): void {
    const entry = resolveEntry(element, value, this.fallbackDelay)
    this.entries.set(element, entry)
    stripTitle(element)
    if (this.active === element) {
      if (entry.disabled || !entry.text) this.hide()
      else this.render(entry.text)
      return
    }
    if (this.pending === element && (entry.disabled || !entry.text)) this.cancel()
  }

  /** 指令 beforeUnmount / unmounted：清掉绑定、计时和 aria，并立即隐藏。 */
  detach(element: Element): void {
    this.entries.delete(element)
    if (this.active === element || this.pending === element) this.hide()
    this.describedBy.delete(element)
  }

  /** 立即隐藏并还原 aria-describedby。 */
  hide(): void {
    this.cancel()
    const previous = this.active
    this.active = null
    if (previous) this.restoreDescribedBy(previous)
    const surface = this.surface
    if (!surface) return
    surface.hidden = true
    surface.textContent = ''
    const mount = this.mountPoint(null)
    if (surface.parentNode !== mount) mount.appendChild(surface)
  }

  /** 指针进入元素：开始 500ms 静止计时。 */
  readonly pointerOver = (event: PointerEvent): void => {
    if (event.pointerType === 'touch') return
    const element = this.find(event.target)
    if (!element) return
    this.pointerX = event.clientX
    this.pointerY = event.clientY
    // 在同一元素的子节点之间移动不重置计时。
    if (this.active === element || this.pending === element) return
    this.hide()
    this.schedule(element)
  }

  /** 指针离开元素：取消未显示的计时，已显示的立即隐藏。 */
  readonly pointerOut = (event: PointerEvent): void => {
    if (event.pointerType === 'touch') return
    const related = isNode(event.relatedTarget) ? event.relatedTarget : null
    if (this.pending && !this.pending.contains(related)) this.cancel()
    if (this.active && !this.active.contains(related)) this.hide()
  }

  /** 指针在等待期间移动超过容差时重新计时，保证“静止 500ms”。 */
  readonly pointerMove = (event: PointerEvent): void => {
    if (event.pointerType === 'touch' || !this.pending) return
    const element = this.find(event.target)
    if (!element || element !== this.pending) return
    const dx = event.clientX - this.pointerX
    const dy = event.clientY - this.pointerY
    if (dx * dx + dy * dy <= HOVER_TOLERANCE * HOVER_TOLERANCE) return
    this.pointerX = event.clientX
    this.pointerY = event.clientY
    this.schedule(element, true)
  }

  /** 任意指针按下立即关闭；同时把输入模态切回指针，避免 focus 再触发。 */
  readonly pointerDown = (): void => {
    this.keyboard = false
    this.hide()
  }

  /** 键盘 focus 可显示：复用 500ms 延迟，避免快速 Tab 时频繁闪烁。 */
  readonly focusIn = (event: FocusEvent): void => {
    if (!this.keyboard) return
    const element = this.find(event.target)
    if (!element || this.active === element || this.pending === element) return
    this.hide()
    this.schedule(element)
  }

  /** focus 离开元素：取消计时并隐藏。 */
  readonly focusOut = (event: FocusEvent): void => {
    const element = this.find(event.target)
    if (!element) return
    const related = isNode(event.relatedTarget) ? event.relatedTarget : null
    if (element.contains(related)) return
    if (this.pending === element) this.cancel()
    if (this.active === element) this.hide()
  }

  /** 原生 <dialog> 关闭时浮层还在它里面，先收起并移回 body。 */
  readonly dialogClose = (): void => this.hide()

  /** 任意按键关闭（Esc 在内）；不阻止冒泡，不影响菜单/对话框自己的 Esc 处理。 */
  readonly keyDown = (): void => {
    this.keyboard = true
    this.hide()
  }

  /** 捕获阶段监听所有滚动容器，立即关闭。 */
  readonly scroll = (): void => this.hide()

  readonly resize = (): void => this.hide()

  readonly windowBlur = (): void => this.hide()

  readonly visibilityChange = (): void => {
    if (this.doc?.hidden) this.hide()
  }

  private find(target: EventTarget | null): Element | null {
    let node: Element | null = isElement(target) ? target : null
    while (node) {
      if (this.entries.has(node)) return node
      node = node.parentElement
    }
    return null
  }

  private cancel(): void {
    if (this.timer !== undefined) {
      this.scheduler.clear(this.timer)
      this.timer = undefined
    }
    this.pending = null
  }

  private schedule(element: Element, restart = false): void {
    const entry = this.entries.get(element)
    if (!entry || entry.disabled || !entry.text || this.active === element) return
    if (!restart && this.pending === element) return
    this.cancel()
    this.pending = element
    if (entry.delay <= 0) {
      this.show(element)
      return
    }
    this.timer = this.scheduler.set(() => {
      this.timer = undefined
      if (this.pending === element) this.show(element)
    }, entry.delay)
  }

  private show(element: Element): void {
    const entry = this.entries.get(element)
    const surface = this.surface
    if (!entry || entry.disabled || !entry.text || !surface) {
      this.cancel()
      return
    }
    this.cancel()
    this.active = element
    this.render(entry.text)
    if (this.active === element) this.describe(element, surface)
  }

  private render(text: string): void {
    const surface = this.surface
    const anchor = this.active
    if (!surface || !anchor) return
    const mount = this.mountPoint(anchor)
    if (surface.parentNode !== mount) mount.appendChild(surface)
    surface.textContent = text
    surface.hidden = false
    surface.style.visibility = 'hidden'
    const tip = surface.getBoundingClientRect()
    const rect = anchor.getBoundingClientRect()
    // 锚点或浮层没有布局盒（例如 display:none 的祖先）时不显示。
    if ((!rect.width && !rect.height) || (!tip.width && !tip.height)) {
      this.hide()
      return
    }
    const position = placeTooltip(rect, { width: tip.width, height: tip.height }, this.viewport(), this.gap, this.margin)
    surface.style.left = `${position.left}px`
    surface.style.top = `${position.top}px`
    surface.style.visibility = ''
  }

  private describe(element: Element, surface: HTMLElement): void {
    const id = surface.id
    if (!id) return
    if (!this.describedBy.has(element)) this.describedBy.set(element, element.getAttribute('aria-describedby'))
    const ids = (element.getAttribute('aria-describedby') || '').split(/\s+/).filter(Boolean)
    if (!ids.includes(id)) element.setAttribute('aria-describedby', ids.concat(id).join(' '))
  }

  private restoreDescribedBy(element: Element): void {
    if (!this.describedBy.has(element)) return
    const saved = this.describedBy.get(element) ?? null
    this.describedBy.delete(element)
    if (saved) element.setAttribute('aria-describedby', saved)
    else element.removeAttribute('aria-describedby')
  }
}

/** 用给定控制器创建 Vue 指令；单例版本见下方 vTooltip。 */
export function createTooltipDirective(controller: TooltipController): ObjectDirective<Element, TooltipBinding> {
  return {
    mounted(element, binding) { controller.attach(element, binding.value) },
    updated(element, binding) { controller.attach(element, binding.value) },
    beforeUnmount(element) { controller.detach(element) },
    unmounted(element) { controller.detach(element) },
  }
}

/** 全应用唯一的控制器实例。 */
export const tooltipController = new TooltipController()

/** v-tooltip 指令，绑定 tooltipController。 */
export const vTooltip = createTooltipDirective(tooltipController)

/** 可选的注册助手：app.use 风格之外的 app.directive('tooltip', vTooltip) 等价写法。 */
export function installTooltip(app: App): void {
  app.directive('tooltip', vTooltip)
}
