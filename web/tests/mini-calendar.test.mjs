import assert from 'node:assert/strict'
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { createRequire } from 'node:module'
import { tmpdir } from 'node:os'
import { basename, join } from 'node:path'
import { fileURLToPath, pathToFileURL } from 'node:url'
import { after, test } from 'node:test'
import { compileScript, parse } from 'vue/compiler-sfc'
import { createSSRApp, h } from 'vue'
import { renderToString } from 'vue/server-renderer'
import { scanFiles } from '../scripts/check-css-compat.mjs'
import { vTooltip } from '../src/tooltip.ts'

// The calendar components are real SFCs, so they are compiled here the way Vite
// does (script setup with the template inlined) into TypeScript modules Node can
// import, then server-rendered: markup, dots, badges and labels are checked without
// a DOM, a build or a browser.
const SRC = fileURLToPath(new URL('../src/', import.meta.url))
const source = name => readFileSync(new URL(`../src/${name}`, import.meta.url), 'utf8')
const require = createRequire(import.meta.url)
const TEMP = mkdtempSync(join(tmpdir(), 'kl-mini-calendar-'))
after(() => rmSync(TEMP, { recursive: true, force: true }))

const EMPTY = join(TEMP, 'empty.ts')
writeFileSync(EMPTY, 'export {}\n')

function compile(name) {
  const file = join(SRC, name)
  const { descriptor, errors } = parse(readFileSync(file, 'utf8'), { filename: file })
  assert.deepEqual(errors, [])
  const { content } = compileScript(descriptor, { id: name, inlineTemplate: true })
  const target = specifier => {
    if (!specifier.startsWith('.')) return require.resolve(specifier)
    const path = fileURLToPath(new URL(specifier, pathToFileURL(file)))
    return path.endsWith('.css') ? EMPTY : path.endsWith('.vue') ? join(TEMP, `${basename(path)}.ts`) : path
  }
  const code = content
    .replace(/\bfrom\s*(['"])([^'"]+)\1/g, (match, quote, specifier) => `from ${quote}${pathToFileURL(target(specifier)).href}${quote}`)
    .replace(/^import\s*(['"])([^'"]+)\1/gm, (match, quote, specifier) => `import ${quote}${pathToFileURL(target(specifier)).href}${quote}`)
  writeFileSync(join(TEMP, `${name}.ts`), code)
}

for (const name of ['Icon.vue', 'MonthNavigator.vue', 'MiniCalendar.vue']) compile(name)
const { default: MonthNavigator } = await import(pathToFileURL(join(TEMP, 'MonthNavigator.vue.ts')).href)
const { default: MiniCalendar } = await import(pathToFileURL(join(TEMP, 'MiniCalendar.vue.ts')).href)

async function render(component, props = {}, slots = {}) {
  const warnings = []
  const app = createSSRApp({ render: () => h(component, props, slots) })
  app.directive('tooltip', vTooltip)
  app.config.warnHandler = message => warnings.push(message)
  const html = await renderToString(app)
  assert.deepEqual(warnings, [])
  return html
}

const decode = text => text.replace(/&quot;/g, '"').replace(/&#39;/g, "'").replace(/&lt;/g, '<').replace(/&gt;/g, '>').replace(/&amp;/g, '&')
const classes = attrs => (attrs.match(/\bclass="([^"]*)"/) || ['', ''])[1].split(/\s+/).filter(Boolean)

// Every <tag> that carries `className` in the SSR output, as { attrs, classes, html };
// html runs to the closing tag, which is all these flat buttons and icons need.
function elements(html, tag, className) {
  const found = []
  const open = new RegExp(`<${tag}\\b([^>]*)>`, 'g')
  for (let match = open.exec(html); match; match = open.exec(html)) {
    const names = classes(match[1])
    if (!names.includes(className)) continue
    const attrs = {}
    for (const [, name, value] of match[1].matchAll(/([\w:-]+)="([^"]*)"/g)) attrs[name] = decode(value)
    if (/(^|\s)hidden(?=\s|$)/.test(match[1])) attrs.hidden = ''
    const end = html.indexOf(`</${tag}>`, match.index)
    found.push({ attrs, classes: names, html: html.slice(match.index, end + tag.length + 3) })
  }
  return found
}

const text = html => html.replace(/<[^>]+>/g, '')

const task = overrides => ({
  id: 'task', title: '示例任务', body: '', completed: false, revision: '1', listId: 'inbox',
  desktopOpen: false, starred: false, kind: 'task', ...overrides,
})

function week(html) {
  const days = elements(html, 'button', 'mini-day')
  return days.map(cell => ({
    day: cell.attrs['data-day'],
    classes: cell.classes,
    label: cell.attrs['aria-label'],
    tabindex: cell.attrs.tabindex,
    current: cell.attrs['aria-current'],
    badge: (cell.html.match(/#kl-(calendar-[\w-]+)/) || [])[1] || '',
    tasks: Number((cell.attrs['aria-label'].match(/(\d+) 项任务/) || [])[1] || 0),
    dotted: cell.html.includes('class="mini-dot has-tasks"'),
  }))
}

test('the collapsed strip shows the anchor week as seven cells with no month header', async () => {
  const html = await render(MiniCalendar, { today: '2026-12-27', selected: '', tasks: [] })
  const days = week(html)
  assert.deepEqual(days.map(cell => cell.day), ['2026-12-21', '2026-12-22', '2026-12-23', '2026-12-24', '2026-12-25', '2026-12-26', '2026-12-27'])
  assert.deepEqual(elements(html, 'small', 'mini-label').map(label => text(label.html)), ['一', '二', '三', '四', '五', '六', '日'])
  assert.deepEqual(days.map(cell => cell.tabindex), ['-1', '-1', '-1', '-1', '-1', '-1', '0'])
  assert.deepEqual(days[6].classes, ['mini-day', 'is-today'])
  assert.equal(days[6].current, 'date')
  assert.equal(days[6].label, '2026年12月27日，星期日，今天')
  assert.ok(days.slice(0, 6).every(cell => cell.current === undefined && !cell.classes.includes('is-outside')))

  // The navigator wraps the strip in its compact, headerless form.
  const [nav] = elements(html, 'div', 'month-nav')
  assert.ok(nav.classes.includes('is-compact') && nav.classes.includes('is-headerless'))
  assert.equal(nav.attrs['aria-label'], '月份导航')
  assert.equal(elements(html, 'div', 'month-nav-header').length, 0)
  assert.equal(elements(html, 'div', 'mini-weekdays').length, 0)
  assert.equal(elements(html, 'div', 'mini-days')[0].attrs['aria-label'], '本周')
  assert.ok(elements(html, 'div', 'mini-days')[0].classes.includes('is-week'))

  const [handle] = elements(html, 'button', 'mini-handle')
  assert.equal(handle.attrs['aria-expanded'], 'false')
  assert.equal(handle.attrs['aria-label'], '展开日历')
  assert.ok(html.includes(`<div id="${handle.attrs['aria-controls']}" class="mini-body">`))
})

test('the selected day anchors the strip and reads as today and selected at once', async () => {
  const selected = week(await render(MiniCalendar, { today: '2026-12-27', selected: '2026-12-01', tasks: [] }))
  assert.deepEqual(selected.map(cell => cell.day), ['2026-11-30', '2026-12-01', '2026-12-02', '2026-12-03', '2026-12-04', '2026-12-05', '2026-12-06'])
  assert.deepEqual(selected[0].classes, ['mini-day', 'is-outside'])
  assert.deepEqual(selected[1].classes, ['mini-day', 'is-selected'])
  assert.equal(selected[1].current, 'true')
  assert.equal(selected[1].label, '2026年12月1日，星期二，已选中')
  assert.deepEqual(selected.map(cell => cell.tabindex), ['-1', '0', '-1', '-1', '-1', '-1', '-1'])

  const both = week(await render(MiniCalendar, { today: '2026-12-27', selected: '2026-12-27', tasks: [] }))
  assert.deepEqual(both[6].classes, ['mini-day', 'is-today', 'is-selected'])
  assert.equal(both[6].label, '2026年12月27日，星期日，今天，已选中')
  assert.equal(both[6].tabindex, '0')

  // Unknown props fall back to the epoch instead of throwing.
  const fallback = week(await render(MiniCalendar, { today: 'soon', selected: 'none', tasks: [] }))
  assert.deepEqual([fallback[0].day, fallback[6].day], ['1969-12-29', '1970-01-04'])
})

test('dots follow every day of a task span and always agree with the tooltip count', async () => {
  const tasks = [
    task({ id: 'timed', startAtUtcMs: Date.parse('2026-12-22T09:00:00+08:00'), dueAtUtcMs: Date.parse('2026-12-24T10:00:00+08:00') }),
    task({ id: 'all-day', allDayDate: '2026-12-23' }),
    task({ id: 'done', allDayDate: '2026-12-24', completed: true }),
    task({ id: 'note', kind: 'note', allDayDate: '2026-12-22' }),
    task({ id: 'deleted', allDayDate: '2026-12-22', deleted: true }),
    task({ id: 'abandoned', allDayDate: '2026-12-22', status: 'abandoned' }),
    task({ id: 'undated' }),
  ]
  const days = week(await render(MiniCalendar, { today: '2026-12-27', selected: '', tasks }))
  assert.deepEqual(days.map(cell => cell.tasks), [0, 1, 2, 2, 0, 0, 0])
  assert.deepEqual(days.map(cell => cell.dotted), [false, true, true, true, false, false, false])
  assert.equal(days[2].label, '2026年12月23日，星期三，2 项任务')
  // Notes, trash and abandoned items on the 22nd leave only the timed span.
  assert.ok(!days[1].label.includes('项任务') || days[1].label.endsWith('1 项任务'))
  for (const cell of days) assert.equal(cell.dotted, cell.tasks > 0, cell.day)
})

test('statutory holidays and make-up workdays carry the native badge, on outside days too', async () => {
  // Cells hold the day number only: no lunar label, no count, with or without a badge.
  const numbers = html => elements(html, 'span', 'mini-num').map(cell => text(cell.html))

  // New Year 2026: Jan 1-3 off, Sunday Jan 4 worked in exchange.
  const newYear = await render(MiniCalendar, { today: '2026-01-01', selected: '', tasks: [] })
  const january = week(newYear)
  assert.deepEqual(january.map(cell => cell.day), ['2025-12-29', '2025-12-30', '2025-12-31', '2026-01-01', '2026-01-02', '2026-01-03', '2026-01-04'])
  assert.deepEqual(january.map(cell => cell.badge), ['', '', '', 'calendar-holiday', 'calendar-holiday', 'calendar-holiday', 'calendar-workday'])
  assert.ok(january.slice(0, 3).every(cell => cell.classes.includes('is-outside')))
  assert.equal(january[3].label, '2026年1月1日，星期四，今天，法定节假日')
  assert.equal(january[6].label, '2026年1月4日，星期日，调休上班')
  assert.deepEqual(numbers(newYear), ['29', '30', '31', '1', '2', '3', '4'])

  // National Day spills into the next month: those cells are outside and still badged.
  const october = week(await render(MiniCalendar, { today: '2026-09-28', selected: '', tasks: [] }))
  assert.deepEqual(october.map(cell => [cell.classes.includes('is-outside'), cell.badge]), [
    [false, ''], [false, ''], [false, ''], [true, 'calendar-holiday'], [true, 'calendar-holiday'],
    [true, 'calendar-holiday'], [true, 'calendar-holiday'],
  ])

  // An ordinary week has no badge at all, and the holiday name never reaches the cell text.
  const plain = await render(MiniCalendar, { today: '2026-03-09', selected: '', tasks: [] })
  assert.doesNotMatch(plain, /kl-calendar-/)
  assert.doesNotMatch(plain, /法定节假日|调休上班/)
  assert.deepEqual(numbers(plain), ['9', '10', '11', '12', '13', '14', '15'])
})

test('the navigator shows a YYYY-MM-DD month, keeps the slot grid and hides its panel', async () => {
  const html = await render(MonthNavigator, { month: '2026-12-27', today: '2026-11-15' },
    { default: ({ month, panel }) => h('div', { class: 'grid' }, `${month}:${panel}`) })
  const [root] = elements(html, 'div', 'month-nav')
  assert.deepEqual(root.classes, ['month-nav'])

  const [title] = elements(html, 'button', 'month-nav-title')
  assert.equal(text(title.html), '2026年12月')
  assert.equal(title.attrs['aria-expanded'], 'false')
  const [prev, today, next] = elements(html, 'button', 'month-nav-btn')
  assert.deepEqual([prev.classes, today.classes, next.classes], [['month-nav-btn', 'is-prev'], ['month-nav-btn', 'month-nav-today'], ['month-nav-btn', 'is-next']])
  assert.deepEqual([prev.attrs['aria-label'], today.attrs['aria-label'], next.attrs['aria-label']], ['上一月', '回到今天', '下一月'])
  assert.match(prev.html, /<use href="#kl-kalendae-chevron-left"><\/use>/)
  assert.match(next.html, /<use href="#kl-kalendae-chevron-right"><\/use>/)
  assert.doesNotMatch(html, /kl-(last|next)-month/)

  // Slot scope is the live month; the grid is visible and the panel exists but is hidden.
  assert.ok(html.includes('<div class="grid">2026-12-27:false</div>'))
  const [grid] = elements(html, 'div', 'month-nav-grid')
  assert.deepEqual(grid.classes, ['month-nav-grid'])
  assert.equal(grid.attrs['aria-hidden'], undefined)
  const [panel] = elements(html, 'div', 'month-nav-panel')
  assert.equal(panel.attrs.hidden, '')
  assert.equal(panel.attrs.role, 'group')
  assert.equal(panel.attrs['aria-label'], '2026年')
  assert.equal(title.attrs['aria-controls'], panel.attrs.id)

  const months = elements(html, 'button', 'month-nav-month')
  assert.deepEqual(months.map(button => [text(button.html), button.attrs['data-month']]),
    Array.from({ length: 12 }, (_, index) => [`${index + 1}月`, `2026-${String(index + 1).padStart(2, '0')}`]))
  // The shown month is the highlight and the roving tab stop; today's month only gets its dot.
  assert.deepEqual(months.filter(button => button.attrs['aria-pressed'] === 'true').map(button => button.classes), [['month-nav-month', 'is-current']])
  assert.deepEqual(months.filter(button => button.attrs['aria-pressed'] === 'true').map(button => button.attrs['data-month']), ['2026-12'])
  assert.deepEqual(months.filter(button => button.classes.includes('is-today')).map(button => button.attrs['data-month']), ['2026-11'])
  assert.deepEqual(months.map(button => button.attrs.tabindex), ['-1', '-1', '-1', '-1', '-1', '-1', '-1', '-1', '-1', '-1', '-1', '0'])
  assert.equal(text(elements(html, 'span', 'month-nav-status')[0].html), '2026年12月')

  // An unknown month falls back to today's.
  const fallback = await render(MonthNavigator, { month: 'soon', today: '2026-03-09' }, { default: () => h('div') })
  assert.equal(text(elements(fallback, 'button', 'month-nav-title')[0].html), '2026年3月')
})

test('the open panel swaps the slot for twelve months and pages by year', async () => {
  const html = await render(MonthNavigator, { month: '2026-12-27', panel: true, today: '2026-11-15', compact: true },
    { default: ({ month, panel }) => h('div', { class: 'grid' }, `${month}:${panel}`) })
  const [root] = elements(html, 'div', 'month-nav')
  assert.ok(root.classes.includes('is-panel') && root.classes.includes('is-compact'))

  const [title] = elements(html, 'button', 'month-nav-title')
  assert.equal(text(title.html), '2026年')
  assert.equal(title.attrs['aria-expanded'], 'true')
  const [prev, today, next] = elements(html, 'button', 'month-nav-btn')
  assert.deepEqual([prev.attrs['aria-label'], today.attrs['aria-label'], next.attrs['aria-label']], ['上一年', '回到今天', '下一年'])

  // The grid stays mounted and keeps its box; it is only hidden.
  assert.ok(html.includes('<div class="grid">2026-12-27:true</div>'))
  const [grid] = elements(html, 'div', 'month-nav-grid')
  assert.deepEqual(grid.classes, ['month-nav-grid', 'is-hidden'])
  assert.equal(grid.attrs['aria-hidden'], 'true')

  const [panel] = elements(html, 'div', 'month-nav-panel')
  assert.equal(panel.attrs.hidden, undefined)
  assert.equal(panel.attrs['aria-label'], '2026年')
  const months = elements(html, 'button', 'month-nav-month')
  assert.equal(months.length, 12)
  assert.deepEqual(months.map(button => button.attrs['aria-pressed']), Array.from({ length: 12 }, (_, index) => index === 11 ? 'true' : 'false'))
  // The shown month is both the highlight and the roving tab stop; today's month only gets its dot.
  assert.deepEqual(months[11].classes, ['month-nav-month', 'is-current'])
  assert.deepEqual(months[10].classes, ['month-nav-month', 'is-today'])
  assert.deepEqual(months.map(button => button.attrs.tabindex), ['-1', '-1', '-1', '-1', '-1', '-1', '-1', '-1', '-1', '-1', '-1', '0'])
  assert.equal(text(elements(html, 'span', 'month-nav-status')[0].html), '2026年')

  // Without a header there is nothing to open the panel with.
  const headerless = await render(MonthNavigator, { month: '2026-12-27', panel: true, header: false, label: '周条' },
    { default: () => h('div', { class: 'grid' }, 'GRID') })
  assert.equal(elements(headerless, 'div', 'month-nav-header').length, 0)
  assert.ok(headerless.includes('<div class="grid">GRID</div>'))
  assert.deepEqual(elements(headerless, 'div', 'month-nav-grid')[0].classes, ['month-nav-grid'])
  assert.equal(elements(headerless, 'div', 'month-nav-panel')[0].attrs.hidden, '')
  assert.deepEqual(elements(headerless, 'div', 'month-nav')[0].classes, ['month-nav', 'is-headerless'])
  assert.equal(elements(headerless, 'div', 'month-nav')[0].attrs['aria-label'], '周条')
})

test('sources keep the 78px/238px budget, the keyboard contract, the arrows and the dot contrast', () => {
  const mini = source('MiniCalendar.vue')
  const nav = source('MonthNavigator.vue')
  const css = source('mini-calendar.css')
  const main = source('main.ts')

  // Dots come from the span expansion with the note/trash/abandoned filter.
  assert.match(mini, /expandTasksByDay\(props\.tasks\.filter\(task =>\s*!task\.deleted && task\.kind !== 'note' && task\.status !== 'abandoned'\), days\.value\)/)
  assert.doesNotMatch(mini, /\btaskDay\(/)
  assert.doesNotMatch(mini, /lunarLabel|calendarLabel|lunarDate|lunarFestival/)

  // Heights: 78px strip; 238px = 12px handle + 26px header + 18px weekdays + 182px grid.
  assert.match(css, /\.mini-calendar\s*\{[^}]*\bheight: 78px;/)
  assert.match(css, /\.mini-calendar\.is-expanded \{ height: 238px; \}/)
  assert.match(css, /\.mini-weekdays \{[^}]*height: 18px;/)
  assert.match(nav, /\.month-nav\.is-compact \.month-nav-header \{ height: 26px;/)
  // The panel overlays the slot inside a grid (not flex) containing block, so it adds no height.
  assert.match(nav, /\.month-nav-slot \{ position: relative; display: grid;/)
  assert.match(nav, /\.month-nav-panel \{\s*position: absolute;\s*top: 0;\s*right: 0;\s*bottom: 0;\s*left: 0;/)
  // Task dots opt back into visibility, so the hidden grid has to hide every descendant.
  assert.match(nav, /\.month-nav-grid\.is-hidden,\s*\.month-nav \.month-nav-grid\.is-hidden \* \{ visibility: hidden; \}/)

  // Keys: arrows, Home, End and Escape in the panel; Escape stops at the navigator.
  for (const key of ['ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown', 'Home', 'End', 'Escape']) {
    assert.ok(nav.includes(`case '${key}':`) || nav.includes(`event.key === '${key}'`), key)
  }
  assert.match(nav, /event\.stopPropagation\(\)/)
  // Focus returns to the title when closing dropped it on the document or on a now hidden month.
  assert.match(nav, /watch\(panel,/)
  assert.match(nav, /active === document\.body \|\| panelEl\.value\?\.contains\(active\)\) title\.value\?\.focus\(\)/)

  // Arrows are the kalendae pair, the badge is the native holiday icon.
  assert.match(nav, /<Icon name="chevronLeft" :size="12" \/>/)
  assert.match(nav, /<Icon name="chevronRight" :size="12" \/>/)
  assert.doesNotMatch(nav, /lastMonth|nextMonth|last-month|next-month/)
  assert.match(mini, /:name="cell\.holiday === 'holiday' \? 'calendarHoliday' : 'calendarWorkday'"/)
  assert.match(mini, /v-model:month="visibleMonth" v-model:panel="monthPanel" compact :header="expanded"/)

  // The shared return-to-today control is an 8px hollow ring, while task dots stay blue.
  assert.match(nav, /\.month-nav-today \.month-dot \{[^}]*width: 8px; height: 8px; border: 1px solid var\(--secondary\);[^}]*background: transparent;/)
  assert.match(source('style.css'), /\.month-dot \{[^}]*width: 8px; height: 8px; border: 1px solid var\(--secondary\);[^}]*background: transparent;/)
  assert.match(css, /\.mini-day\.is-selected \.mini-dot \{ background: var\(--accent\); \}/)
  assert.doesNotMatch(css, /\.mini-dot[^{]*\{[^}]*background: var\(--surface\)/)

  // Keyboard mode also follows the navigation keys; a pointer press still clears it.
  assert.match(main, /new Set\(\['Tab', 'ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown', 'Home', 'End'\]\)/)
  assert.match(main, /addEventListener\('pointerdown', \(\) => document\.documentElement\.classList\.remove\('keyboard-nav'\), true\)/)
  assert.doesNotMatch(`${css}${nav}${source('style.css')}`, /:focus-visible/)

  // The Chrome 78 gate, restricted to the files this module owns.
  const files = ['MonthNavigator.vue', 'MiniCalendar.vue', 'mini-calendar.css'].map(name => join(SRC, name))
  assert.deepEqual(scanFiles(files), [])
})
