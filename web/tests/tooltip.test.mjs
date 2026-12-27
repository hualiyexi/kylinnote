import assert from 'node:assert/strict'
import { test } from 'node:test'
import {
  HOVER_TOLERANCE, TOOLTIP_DELAY, TOOLTIP_ID, TooltipController,
  createTooltipDirective, normalizeTooltip, placeTooltip, tooltipText,
} from '../src/tooltip.ts'

// Minimal fake DOM: only the members the controller touches.
function element({ rect = { left: 0, top: 0, width: 0, height: 0 }, attrs = {} } = {}) {
  const el = {
    nodeType: 1,
    parentElement: null,
    parentNode: null,
    hidden: false,
    textContent: '',
    style: {},
    attrs: { ...attrs },
    children: [],
    rect: { ...rect },
    getAttribute(name) { return Object.hasOwn(this.attrs, name) ? this.attrs[name] : null },
    setAttribute(name, value) { this.attrs[name] = String(value) },
    removeAttribute(name) { delete this.attrs[name] },
    getBoundingClientRect() { return { ...this.rect } },
    contains(node) { return node === this || this.children.includes(node) },
    appendChild(child) {
      if (child.parentNode) child.parentNode.children = child.parentNode.children.filter(item => item !== child)
      child.parentNode = this
      child.parentElement = this
      this.children.push(child)
      return child
    },
  }
  return el
}

function surface() {
  const el = element()
  el.id = TOOLTIP_ID
  // The real element starts with the hidden attribute from Tooltip.vue.
  el.hidden = true
  el.getBoundingClientRect = () => ({
    left: 0, top: 0,
    width: el.textContent ? el.textContent.length * 7 + 16 : 0,
    height: el.textContent ? 18 : 0,
  })
  return el
}

function anchor(rect = { left: 100, top: 100, width: 40, height: 20 }) {
  return element({ rect })
}

function clock() {
  let time = 0
  let seq = 0
  const jobs = new Map()
  return {
    scheduler: {
      set(callback, delay) { const id = ++seq; jobs.set(id, { at: time + delay, callback }); return id },
      clear(id) { jobs.delete(id) },
    },
    advance(ms) {
      const end = time + ms
      for (;;) {
        const due = [...jobs].filter(([, job]) => job.at <= end).sort((a, b) => a[1].at - b[1].at)[0]
        if (!due) break
        time = due[1].at
        jobs.delete(due[0])
        due[1].callback()
      }
      time = end
    },
    pending: () => jobs.size,
  }
}

function setup() {
  const time = clock()
  const body = element()
  const dialog = element()
  const mounts = new Map()
  const surfaceEl = surface()
  const controller = new TooltipController({
    scheduler: time.scheduler,
    viewport: () => ({ width: 800, height: 600 }),
    mountPoint: target => (target && mounts.get(target)) || body,
  })
  controller.setSurface(surfaceEl)
  return { time, body, dialog, mounts, surface: surfaceEl, controller }
}

function hover(state, target, x = 100, y = 100) {
  state.controller.pointerOver({ target, relatedTarget: null, pointerType: 'mouse', clientX: x, clientY: y })
}

function reveal(state, target) {
  hover(state, target)
  state.time.advance(TOOLTIP_DELAY)
}

test('tooltip binding normalises strings, objects and empty values', () => {
  assert.deepEqual(normalizeTooltip('  任务  '), { text: '任务', disabled: false, delay: TOOLTIP_DELAY })
  assert.deepEqual(normalizeTooltip({ text: ' 提示 ', disabled: true, delay: 0 }), {
    text: '提示', disabled: true, delay: 0,
  })
  assert.equal(normalizeTooltip({ text: '提示', delay: -3 }).delay, 0)
  assert.equal(normalizeTooltip(null).text, '')
  assert.equal(normalizeTooltip(42).text, '')
  assert.equal(tooltipText(' x '), 'x')
  assert.equal(tooltipText({ text: '' }), '')
})

test('tooltip prefers the space above and flips below when the anchor is near the top', () => {
  const viewport = { width: 800, height: 600 }
  const tip = { width: 120, height: 24 }
  assert.deepEqual(placeTooltip({ left: 100, top: 100, width: 40, height: 20 }, tip, viewport), {
    left: 60, top: 70, placement: 'top',
  })
  assert.deepEqual(placeTooltip({ left: 100, top: 10, width: 40, height: 20 }, tip, viewport), {
    left: 60, top: 36, placement: 'bottom',
  })
})

test('tooltip clamps to the viewport margins and keeps top placement when it fits', () => {
  const viewport = { width: 800, height: 600 }
  const tip = { width: 120, height: 24 }
  assert.deepEqual(placeTooltip({ left: 0, top: 100, width: 10, height: 20 }, tip, viewport), {
    left: 8, top: 70, placement: 'top',
  })
  assert.deepEqual(placeTooltip({ left: 790, top: 100, width: 10, height: 20 }, tip, viewport), {
    left: 672, top: 70, placement: 'top',
  })
  // A tip taller than the viewport is clamped to the top margin instead of going negative.
  assert.deepEqual(
    placeTooltip({ left: 10, top: 10, width: 10, height: 10 }, { width: 50, height: 100 }, { width: 100, height: 40 }),
    { left: 8, top: 8, placement: 'bottom' },
  )
  // A tip wider than the viewport is clamped to the left margin.
  assert.deepEqual(
    placeTooltip({ left: 40, top: 100, width: 20, height: 20 }, { width: 300, height: 20 }, { width: 100, height: 200 }),
    { left: 8, top: 74, placement: 'top' },
  )
})

test('v-tooltip stores the binding, removes the native title and shows after 500ms', () => {
  const state = setup()
  const directive = createTooltipDirective(state.controller)
  const button = anchor()
  button.setAttribute('title', '旧提示')
  directive.mounted(button, { value: '任务' })
  assert.equal(button.getAttribute('title'), null)

  hover(state, button)
  state.time.advance(499)
  assert.equal(state.surface.hidden, true)
  state.time.advance(1)
  assert.equal(state.surface.hidden, false)
  assert.equal(state.surface.textContent, '任务')
  assert.equal(state.surface.style.left, '105px')
  assert.equal(state.surface.style.top, '76px')
  assert.equal(button.getAttribute('aria-describedby'), TOOLTIP_ID)

  // A title patched back by a later render is removed again on update.
  button.setAttribute('title', '又被加回来了')
  directive.updated(button, { value: '任务' })
  assert.equal(button.getAttribute('title'), null)
})

test('bare v-tooltip falls back to the title attribute and keeps re-reading it', () => {
  const state = setup()
  const directive = createTooltipDirective(state.controller)
  const button = anchor()
  button.setAttribute('title', '原生提示')
  directive.mounted(button, { value: undefined })
  assert.equal(button.getAttribute('title'), null)
  reveal(state, button)
  assert.equal(state.surface.textContent, '原生提示')

  button.setAttribute('title', '新的原生提示')
  directive.updated(button, { value: undefined })
  assert.equal(button.getAttribute('title'), null)
  assert.equal(state.surface.textContent, '新的原生提示')
})

test('dynamic text updates the open tooltip while empty or disabled bindings close it', () => {
  const state = setup()
  const directive = createTooltipDirective(state.controller)
  const button = anchor()
  directive.mounted(button, { value: '任务' })
  reveal(state, button)
  assert.equal(state.surface.textContent, '任务')

  directive.updated(button, { value: '新的提示' })
  assert.equal(state.surface.hidden, false)
  assert.equal(state.surface.textContent, '新的提示')

  directive.updated(button, { value: { text: '任务', disabled: true } })
  assert.equal(state.surface.hidden, true)
  state.time.advance(1000)
  assert.equal(state.surface.hidden, true)

  // A disabled entry never shows even after the full delay.
  directive.updated(button, { value: { text: '禁用', disabled: true } })
  hover(state, button)
  state.time.advance(TOOLTIP_DELAY)
  assert.equal(state.surface.hidden, true)
})

test('unmounting the directive closes the tooltip and restores aria', () => {
  const state = setup()
  const directive = createTooltipDirective(state.controller)
  const button = anchor()
  directive.mounted(button, { value: '任务' })
  reveal(state, button)
  assert.equal(state.surface.hidden, false)
  directive.beforeUnmount(button)
  assert.equal(state.surface.hidden, true)
  assert.equal(button.getAttribute('aria-describedby'), null)
  assert.equal(state.surface.textContent, '')
})

test('aria-describedby is appended when the anchor already has one and restored exactly', () => {
  const state = setup()
  const directive = createTooltipDirective(state.controller)
  const button = anchor()
  button.setAttribute('aria-describedby', 'other-hint')
  directive.mounted(button, { value: '任务' })
  reveal(state, button)
  assert.equal(button.getAttribute('aria-describedby'), `other-hint ${TOOLTIP_ID}`)
  state.controller.hide()
  assert.equal(button.getAttribute('aria-describedby'), 'other-hint')

  const plain = anchor()
  directive.mounted(plain, { value: '任务' })
  reveal(state, plain)
  assert.equal(plain.getAttribute('aria-describedby'), TOOLTIP_ID)
  state.controller.hide()
  assert.equal(plain.getAttribute('aria-describedby'), null)
})

test('hover restarts the delay after movement beyond the tolerance', () => {
  const state = setup()
  const button = anchor()
  createTooltipDirective(state.controller).mounted(button, { value: '任务' })

  state.controller.pointerOver({ target: button, relatedTarget: null, pointerType: 'mouse', clientX: 0, clientY: 0 })
  state.time.advance(400)
  state.controller.pointerMove({
    target: button, pointerType: 'mouse', clientX: HOVER_TOLERANCE + 5, clientY: 0,
  })
  state.time.advance(499)
  assert.equal(state.surface.hidden, true)
  state.time.advance(1)
  assert.equal(state.surface.hidden, false)

  // Jitter within the tolerance does not restart the timer.
  state.controller.hide()
  state.controller.pointerOver({ target: button, relatedTarget: null, pointerType: 'mouse', clientX: 0, clientY: 0 })
  state.time.advance(400)
  state.controller.pointerMove({
    target: button, pointerType: 'mouse', clientX: HOVER_TOLERANCE, clientY: 0,
  })
  state.time.advance(100)
  assert.equal(state.surface.hidden, false)
})

test('moving into a child of the pending anchor keeps the original timer', () => {
  const state = setup()
  const button = anchor()
  const child = element()
  button.appendChild(child)
  createTooltipDirective(state.controller).mounted(button, { value: '任务' })

  state.controller.pointerOver({ target: button, relatedTarget: null, pointerType: 'mouse', clientX: 0, clientY: 0 })
  state.time.advance(400)
  state.controller.pointerOver({ target: child, relatedTarget: button, pointerType: 'mouse', clientX: 0, clientY: 0 })
  state.time.advance(100)
  assert.equal(state.surface.hidden, false)
})

test('leaving, pressing, scrolling, resizing, blurring and any key close immediately', () => {
  const state = setup()
  const button = anchor()
  createTooltipDirective(state.controller).mounted(button, { value: '任务' })

  // Leaving before the delay cancels the pending timer.
  hover(state, button)
  state.time.advance(100)
  state.controller.pointerOut({ target: button, relatedTarget: null, pointerType: 'mouse' })
  state.time.advance(1000)
  assert.equal(state.surface.hidden, true)
  assert.equal(state.time.pending(), 0)

  for (const close of [
    () => state.controller.pointerDown(),
    () => state.controller.scroll(),
    () => state.controller.resize(),
    () => state.controller.windowBlur(),
    () => state.controller.keyDown({ key: 'Escape' }),
    () => state.controller.keyDown({ key: 'a' }),
    () => state.controller.dialogClose(),
  ]) {
    reveal(state, button)
    assert.equal(state.surface.hidden, false)
    close()
    assert.equal(state.surface.hidden, true)
  }
})

test('touch pointers never trigger the tooltip', () => {
  const state = setup()
  const button = anchor()
  createTooltipDirective(state.controller).mounted(button, { value: '任务' })
  state.controller.pointerOver({ target: button, relatedTarget: null, pointerType: 'touch', clientX: 1, clientY: 1 })
  state.time.advance(1000)
  assert.equal(state.surface.hidden, true)

  // A touch pointerout does not close a mouse tooltip either.
  reveal(state, button)
  state.controller.pointerOut({ target: button, relatedTarget: null, pointerType: 'touch' })
  assert.equal(state.surface.hidden, false)
})

test('keyboard focus shows after the delay while pointer focus does not', () => {
  const state = setup()
  const button = anchor()
  const child = element()
  button.appendChild(child)
  createTooltipDirective(state.controller).mounted(button, { value: '任务' })

  state.controller.keyDown({ key: 'Tab' })
  state.controller.focusIn({ target: button, relatedTarget: null })
  state.time.advance(500)
  assert.equal(state.surface.hidden, false)
  assert.equal(state.surface.textContent, '任务')

  // Focus moving into a child keeps the tooltip; leaving the subtree closes it.
  state.controller.focusOut({ target: button, relatedTarget: child })
  assert.equal(state.surface.hidden, false)
  state.controller.focusOut({ target: child, relatedTarget: null })
  assert.equal(state.surface.hidden, true)

  // Focus caused by a pointer press must not show.
  state.controller.pointerDown()
  state.controller.focusIn({ target: button, relatedTarget: null })
  state.time.advance(1000)
  assert.equal(state.surface.hidden, true)
})

test('only one floating layer exists and switching anchors replaces the text', () => {
  const state = setup()
  const directive = createTooltipDirective(state.controller)
  const first = anchor()
  const second = anchor({ left: 300, top: 100, width: 40, height: 20 })
  directive.mounted(first, { value: '第一个' })
  directive.mounted(second, { value: '第二个' })

  reveal(state, first)
  assert.equal(state.surface.textContent, '第一个')
  assert.equal(first.getAttribute('aria-describedby'), TOOLTIP_ID)

  hover(state, second)
  assert.equal(state.surface.hidden, true)
  assert.equal(first.getAttribute('aria-describedby'), null)
  state.time.advance(TOOLTIP_DELAY)
  assert.equal(state.surface.hidden, false)
  assert.equal(state.surface.textContent, '第二个')
  assert.equal(second.getAttribute('aria-describedby'), TOOLTIP_ID)
})

test('the surface mounts inside an open dialog and returns to body when hidden', () => {
  const state = setup()
  const button = anchor()
  createTooltipDirective(state.controller).mounted(button, { value: '任务' })
  state.mounts.set(button, state.dialog)

  reveal(state, button)
  assert.equal(state.surface.parentNode, state.dialog)
  assert.equal(state.surface.hidden, false)

  state.controller.hide()
  assert.equal(state.surface.parentNode, state.body)
  assert.equal(state.surface.hidden, true)
})

test('start registers every global listener once and stop removes exactly those', () => {
  const added = []
  const removed = []
  const target = {
    addEventListener(type, handler, options) { added.push([type, handler, options]) },
    removeEventListener(type, handler, options) { removed.push([type, handler, options]) },
  }
  const time = clock()
  const controller = new TooltipController({
    scheduler: time.scheduler,
    viewport: () => ({ width: 800, height: 600 }),
    mountPoint: () => element(),
  })
  controller.start(target, target)
  controller.start(target, target)
  assert.equal(added.length, 12)
  assert.deepEqual(removed, [])

  controller.stop()
  assert.equal(removed.length, 12)
  assert.deepEqual(removed.map(([type, handler]) => [type, handler]), added.map(([type, handler]) => [type, handler]))
  controller.stop()
  assert.equal(removed.length, 12)
})

test('hidden or missing surfaces and zero-size anchors never leave a stale tooltip', () => {
  const state = setup()
  const time = clock()
  const controller = new TooltipController({
    scheduler: time.scheduler,
    viewport: () => ({ width: 800, height: 600 }),
    mountPoint: () => element(),
  })
  const button = anchor()
  createTooltipDirective(state.controller).mounted(button, { value: '任务' })

  const orphan = anchor()
  createTooltipDirective(controller).mounted(orphan, { value: '任务' })
  controller.pointerOver({ target: orphan, relatedTarget: null, pointerType: 'mouse', clientX: 1, clientY: 1 })
  time.advance(1000)
  assert.equal(time.pending(), 0)

  const zero = anchor({ left: 0, top: 0, width: 0, height: 0 })
  createTooltipDirective(state.controller).mounted(zero, { value: '任务' })
  reveal(state, zero)
  assert.equal(state.surface.hidden, true)

  const unregistered = anchor()
  hover(state, unregistered)
  state.time.advance(1000)
  assert.equal(state.surface.hidden, true)

  reveal(state, button)
  assert.equal(state.surface.hidden, false)
  state.controller.setSurface(null)
  assert.equal(state.surface.hidden, true)
  assert.equal(state.surface.textContent, '')
})
