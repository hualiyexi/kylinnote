#!/usr/bin/env node
/**
 * Chrome 78 runtime gate for the production web/dist build.
 *
 * Never uses Playwright/Selenium to drive Chrome 78 (modern Playwright requires
 * newer CDP domains). Uses a minimal Node-built-in WebSocket client speaking raw
 * Chrome DevTools Protocol directly against C:\Chrome78\chrome.exe (or $CHROME78),
 * plus in-page DOM probes driven through Runtime.evaluate and real Input events.
 *
 * Properties guaranteed by this harness:
 * - Requires a real Chrome 78 binary (UA major version must equal 78). Missing
 *   browser or non-78 UA exits non-zero immediately.
 * - Fresh temporary --user-data-dir per run, removed on cleanup.
 * - Serves the built dist over http://127.0.0.1:<ephemeral>/ with the exact strict
 *   Content-Security-Policy header from src/localweb/LocalWebServer.cpp.
 * - Synthetic loopback JSON + bounded binary-upload API only (in-memory data,
 *   fixed fake bearer token, never touches real user files, real LocalWebServer or external network).
 * - Asserts:
 *   1. UA contains Chrome/78 (not UA spoofing: full version + Chrome 78 CSS/JS probes).
 *   2. Root #app mounts and loads snapshot from authenticated synthetic API.
 *   3. Zero Runtime.exceptionThrown, zero console.error / console.warn, zero
 *      window.onerror / unhandledrejection, zero CSP violation events, zero
 *      resource HTTP >= 400 (404 etc.), zero blocked requests.
 *   4. Navigation, tooltips, lists/folders and emoji:
 *      - Main nav icons rgb(25,25,25), 6px icon-to-text gap, no "笔记" rail button,
 *        zero native [title] attributes.
 *      - Real mouse hover on settings button: still hidden around 400ms, shown at
 *        >=500ms with dark background and white text, closes on leave; hovering
 *        .emoji-trigger inside a dialog moves #kl-tooltip into the current
 *        dialog[open] (top layer).
 *      - FolderDialog + EmojiField ("文件盒（常用）" 🗂 / #tw-1f5c2) and ListDialog
 *        with built-in emoji/color/folder saved via POST /folders and POST /lists;
 *        server state, sidebar <use href> and non-empty getBBox verified; all 306
 *        twemoji sprite symbols render non-empty getBBox through a temporary
 *        <svg><use> and 文件盒 has multiple SVG fills (no system emoji font).
 *      - Work list color set to #4CA1FF through UI gives real .task-row::before
 *        3px / rgb(76, 161, 255).
 *      - Quick add has no "新建类型" selector; an entirely blank local draft can be
 *        left without a write, and real input into #quick-add creates a task whose
 *        default kind is 'task'.
 *      - Current-task attachment drop preserves two synthetic binary files and
 *        Unicode names, distinguishes XLSX from ZIP, advances revision per upload,
 *        keeps detail state and calls the controlled native-open API.
 *      - Lists: sidebar smart scope ("今天"), custom list navigation, list dialog
 *        ("新建清单" / "编辑清单") ColorField swatches under strict CSP.
 *      - Search (search palette overlay first, then full search): rail 搜索 opens
 *        SearchPalette overlay -> query result opens detail pane -> reopen
 *        SearchPalette and click 完整搜索 -> inline input#search + SearchFilters
 *        selects -> Ctrl+K opens SearchPalette again.
 *      - Calendar: mini calendar expand + day select -> day task view; month view
 *        ("日历" rail button) -> 8-column header (week-number column + Mon..Sun),
 *        第N周 ISO week labels, non-empty lunar/festival labels, 4周 preference
 *        persisted via UI PUT and applied as weeks-4, multi-day timed task spans
 *        Asia/Shanghai day cells with correct times and continuation classes,
 *        segment drag from today+1 to today+4 PATCHes only schedule fields and
 *        shifts +3 days while keeping body/recurrence/reminders intact, restore
 *        5周, then today cell and day dialog open/close cleanly.
 *      - ScheduleDialog (quick add + existing row .row-date): 日期/时间段 tabs,
 *        timed cross-day draft summary without POST before Enter, title Enter POST
 *        with allDayDate:null/allDayEndDate:null + exact startAtUtcMs/dueAtUtcMs,
 *        all-day range POST, single-day allDayEndDate:null normalization, draft
 *        and existing-task 清除, minimal revision PATCH, start>end rejection.
 *      - Task context menu: date shortcuts, 4 priority levels (state + command),
 *        subtask, parent, pin/unpin, abandon/restore, move submenu, TagDialog,
 *        duplicate (cloneTask semantics), copyLink (kl:<id> no token), convert
 *        task<->note (with schedule/reminder suspension & restore), delete;
 *        Shift+F10, ArrowRight/ArrowLeft, layered Esc, focus restore, fixed
 *        menus/submenus inside viewport.
 *      - MiniCalendar: exact 7 vs 42 cells, 12-month panel & year/month paging,
 *        month pick to day grid, cross-day span dots, selected .mini-dot computed
 *        contrast, keyboard focus + .keyboard-nav + roving tabindex, holiday/workday
 *        badges and aria labels in 2026/2027, none outside table (2028).
 *      - Assertions accumulate and any failed assertion exits non-zero.
 *
 * Usage:
 *   node scripts/test-chrome78.mjs [--dist <dir>] [--evidence-dir <dir>] [--self-test-missing-browser]
 *
 * Env:
 *   CHROME78          path to Chrome 78 executable (default C:\Chrome78\chrome.exe)
 *   CHROME78_SKIP=1   NOT supported: skipping the gate is a hard failure.
 */
import assert from 'node:assert/strict'
import { spawn } from 'node:child_process'
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, statSync, writeFileSync } from 'node:fs'
import { createServer } from 'node:http'
import { tmpdir } from 'node:os'
import { basename, extname, isAbsolute, join, resolve, sep } from 'node:path'
import { fileURLToPath } from 'node:url'
import { applyDropIntent, applyViewPreference, makeDropClock } from '../tests/task-view-fixture.mjs'

const SCRIPT_DIR = fileURLToPath(new URL('.', import.meta.url))
export const DEFAULT_CHROME78 = process.platform === 'win32' ? 'C:\\Chrome78\\chrome.exe' : '/opt/chrome78/chrome'
export const DEFAULT_DIST = resolve(SCRIPT_DIR, '../dist')
const FIXED_TOKEN = 'fixture-only-chrome78-gate'

// Exact mirror of src/localweb/LocalWebServer.cpp reply().
export const STRICT_CSP = "default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self' blob:; font-src 'self'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'"

const MIME = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.mjs': 'text/javascript; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.svg': 'image/svg+xml',
  '.png': 'image/png',
  '.webp': 'image/webp',
  '.jpg': 'image/jpeg',
  '.jpeg': 'image/jpeg',
  '.woff2': 'font/woff2',
  '.woff': 'font/woff',
  '.ttf': 'font/ttf',
}

export function resolveChrome78Binary(env = process.env) {
  const candidate = env.CHROME78 || DEFAULT_CHROME78
  if (!candidate || !isAbsolute(candidate)) {
    throw new Error(`CHROME78 must be an absolute path to a Chrome 78 executable, got: ${JSON.stringify(candidate)}`)
  }
  if (!existsSync(candidate) || !statSync(candidate).isFile()) {
    throw new Error(`Chrome 78 binary not found at ${candidate}. Set CHROME78 to a Chrome 78 chrome.exe (default ${DEFAULT_CHROME78}).`)
  }
  return candidate
}

const DAY_MS = 86_400_000
const shiftIsoDay = (day, days) => new Date(Date.parse(`${day}T00:00:00Z`) + days * DAY_MS).toISOString().slice(0, 10)
const shanghaiMs = (day, hm) => Date.parse(`${day}T${hm}:00+08:00`)

const shanghaiDateOf = ms => {
  const parts = {}
  for (const part of new Intl.DateTimeFormat('en-CA', {
    timeZone: 'Asia/Shanghai', year: 'numeric', month: '2-digit', day: '2-digit', hour12: false,
  }).formatToParts(new Date(ms))) parts[part.type] = part.value
  return `${parts.year}-${parts.month}-${parts.day}`
}

/** Keep server task rows consistent with the fields WebTaskApi / TaskStore emit. */
function normalizeSyntheticTask(task) {
  task.body = task.body || ''
  task.kind = task.kind || 'task'
  task.status = task.status || (task.completed ? 'completed' : 'active')
  task.completed = task.status === 'completed' ? true : (task.status === 'active' ? false : !!task.completed)
  task.deleted = !!task.deleted
  task.parentId = task.parentId || null
  task.sectionId = task.sectionId || null
  task.sortOrder = task.sortOrder || 0
  task.priority = task.priority || 0
  task.allDayDate = task.allDayDate || null
  task.allDayEndDate = task.allDayEndDate || null
  task.startAtUtcMs = task.startAtUtcMs ?? null
  task.dueAtUtcMs = task.dueAtUtcMs ?? null
  task.completedAtUtcMs = task.status === 'completed' ? (task.completedAtUtcMs || task.updatedAtUtcMs || task.createdAtUtcMs || Date.now()) : null
  task.updatedAtUtcMs = task.updatedAtUtcMs || task.createdAtUtcMs || Date.now()
  task.recurrence = task.recurrence || 'none'
  task.tags = Array.isArray(task.tags) ? task.tags : []
  task.checklist = Array.isArray(task.checklist) ? task.checklist : []
  task.reminders = Array.isArray(task.reminders) ? task.reminders : []
  task.attachments = Array.isArray(task.attachments) ? task.attachments : []
  task.continuousReminder = !!task.continuousReminder
  task.recurrenceCycle = Number.isInteger(task.recurrenceCycle) ? task.recurrenceCycle : 0
  task.abandoned = task.status === 'abandoned'
  const timed = task.kind !== 'note' && (task.startAtUtcMs != null || task.dueAtUtcMs != null)
  task.effectiveDate = task.dueAtUtcMs != null ? shanghaiDateOf(task.dueAtUtcMs)
    : task.allDayDate || (task.startAtUtcMs != null ? shanghaiDateOf(task.startAtUtcMs) : null)
  if (task.kind === 'note') {
    task.desktopOpen = false
  } else {
    task.desktopOpen = !!(task.desktopOpen && !task.deleted && task.status === 'active')
  }
  void timed
  return task
}

/** Build an isolated in-memory synthetic dataset (no real user data). */
export function createSyntheticState(todayIso) {
  const lists = [
    { id: 'inbox', name: '收集箱', revision: '1', archived: false, pinned: false, icon: '', color: '' },
    { id: 'work', name: '门禁工作清单', revision: '1', archived: false, pinned: false, icon: '', color: '' },
    { id: 'life', name: '门禁生活清单', revision: '1', archived: false, pinned: false, icon: '', color: '#FF6161' },
  ]
  const tasks = [
    {
      id: 'gate-t1', listId: 'work', title: '门禁-alpha-计划', body: '用于 Chrome 78 门禁的合成任务说明',
      revision: '1', completed: false, starred: true, desktopOpen: false, kind: 'task', status: 'active',
      reminders: [], tags: ['门禁甲', '微信采集'], allDayDate: todayIso, priority: 1, createdAtUtcMs: Date.parse(todayIso + 'T00:00:00Z'),
    },
    {
      id: 'gate-t2', listId: 'work', title: '门禁-beta-纪要', body: '第二条合成数据',
      revision: '1', completed: false, starred: false, desktopOpen: false, kind: 'task', status: 'active',
      reminders: [], tags: ['门禁乙'], allDayDate: todayIso, priority: 2, createdAtUtcMs: Date.parse(todayIso + 'T01:00:00Z'),
    },
    {
      id: 'gate-t3', listId: 'life', title: '门禁-gamma-采购', body: '第三条合成数据',
      revision: '1', completed: false, starred: false, desktopOpen: false, kind: 'task', status: 'active',
      reminders: [], tags: [], allDayDate: '', priority: 0, createdAtUtcMs: Date.parse(todayIso + 'T02:00:00Z'),
    },
    // Multi-day timed task: today 22:00 Asia/Shanghai -> today+2 02:00 Asia/Shanghai.
    // Kept in `life` so work's 2-row navigation assertion stays exact.
    {
      id: 'gate-span-t1', listId: 'life', title: '门禁-跨日定时任务', body: '跨日拖动门禁说明：正文、重复与提醒必须保持不变',
      revision: '1', completed: false, starred: false, desktopOpen: false, kind: 'task', status: 'active',
      reminders: [{ id: 'gate-rem-span-1', triggerAtUtcMs: shanghaiMs(todayIso, '21:30'), delivered: false }],
      tags: ['门禁跨日'], allDayDate: null,
      startAtUtcMs: shanghaiMs(todayIso, '22:00'),
      dueAtUtcMs: shanghaiMs(shiftIsoDay(todayIso, 2), '02:00'),
      recurrence: 'weekly',
      priority: 2, createdAtUtcMs: Date.parse(todayIso + 'T03:00:00Z'),
    },
    // Non-pinned tasks used by context-menu / cross-day dot / holiday checks (all active, undated
    // or dated far enough away not to collide with earlier exact row-count assertions).
    ...[
      { id: 'ctx-a1', title: '门禁-右键甲' },
      { id: 'ctx-a2', title: '门禁-右键乙' },
      { id: 'ctx-a3', title: '门禁-右键丙' },
      { id: 'ctx-a4', title: '门禁-右键丁' },
      { id: '00000000-0000-4000-8000-000000000005', title: '门禁-右键戊' },
      { id: 'ctx-a6', title: '门禁-右键己' },
      { id: 'ctx-a7', title: '门禁-右键庚' },
      { id: 'ctx-a8', title: '门禁-右键辛' },
      { id: 'ctx-a9', title: '门禁-右键壬' },
      { id: 'ctx-a10', title: '门禁-右键癸' },
      { id: 'ctx-a11', title: '门禁-右键子' },
      { id: 'ctx-a12', title: '门禁-右键丑' },
      { id: 'ctx-del', title: '门禁-右键待删' },
    ].map((row, i) => {
      const extra = row.id === 'ctx-a2' || row.id === 'ctx-a3' ? { allDayDate: shiftIsoDay(todayIso, 1) } : row.id === 'ctx-a10' ? {
        allDayDate: shiftIsoDay(todayIso, 20), allDayEndDate: shiftIsoDay(todayIso, 22),
        recurrence: 'weekly', tags: ['副本源标签', '邮件实验组', '微信采集'],
        body: '- 正文项目\n  - 嵌套项目\n\n1. 有序项目\n\n- [x] 检查项',
        checklist: [{ id: 'chk-a10-1', text: '核对副本清单项', done: true }],
        reminders: [{ id: 'rem-a10-1', triggerAtUtcMs: shanghaiMs(shiftIsoDay(todayIso, 20), '08:30'), delivered: false }],
      } : row.id === 'ctx-a12' ? {
        allDayDate: shiftIsoDay(todayIso, 4),
        reminders: [{ id: 'rem-a12-keep', triggerAtUtcMs: shanghaiMs(shiftIsoDay(todayIso, 4), '10:00'), delivered: false }],
      } : {}
      return {
        ...row, listId: 'inbox', body: `右键门禁正文-${row.id}`, revision: '1', completed: false, starred: false,
        desktopOpen: false, kind: 'task', status: 'active', reminders: [], tags: [], allDayDate: null,
        allDayEndDate: null, startAtUtcMs: null, dueAtUtcMs: null, priority: 0, sortOrder: i,
        createdAtUtcMs: Date.parse(todayIso + 'T04:00:00Z') + i * 60_000,
        ...extra,
      }
    }),
  ]
  for (const task of tasks) normalizeSyntheticTask(task)
  const settings = {
    autostart: false, autostartWritable: true, showCompleted: false,
    showDetails: false, sidebarHidden: false, calendarWeeks: 5, avatarChoice: 'custom',
  }
  return { lists, tasks, folders: [], sections: [], filters: [], inboxId: 'inbox', settings, nextSerial: 1000,
    dropVersion: makeDropClock(),
    viewPreferences: { all: { mode: 'timeline', views: { list: { order: 'default' }, timeline: { group: 'none' } } } },
    workspaceWidths: { sidebar: 0, detail: 0 },
    brand: { displayName: '麒麟备忘录', logoPng: '' }, avatar: null,
    handoff: { phase: 'idle', handshakeId: '', acknowledged: false, message: '' }, handoffEvents: [] }
}

function makeSnapshot(state) {
  const clone = value => JSON.parse(JSON.stringify(value))
  // Match WebTaskApi taskJson: notes keep scheduled dates/effectiveDate in snapshots
  // so calendar list/date filters still see them, but hide reminders/recurrence/continuous.
  const tasks = state.tasks.map(item => {
    const task = clone(item)
    if (task.kind === 'note') {
      task.reminders = []
      task.recurrence = 'none'
      task.recurrenceCycle = 0
      task.continuousReminder = false
    }
    return task
  })
  return {
    lists: clone(state.lists),
    tasks,
    folders: clone(state.folders),
    sections: clone(state.sections),
    filters: clone(state.filters || []),
    inboxId: state.inboxId,
    dropVersion: state.dropVersion(state),
  }
}

/** Start loopback-only static + synthetic API server with strict CSP on all responses. */
export function startGateServer(distDir) {
  const root = resolve(distDir)
  if (!existsSync(join(root, 'index.html'))) {
    throw new Error(`Missing ${join(root, 'index.html')}; run 'npm run build' before test:chrome78.`)
  }
  const today = new Date(Date.now() + 8 * 3600_000).toISOString().slice(0, 10)
  const state = createSyntheticState(today)
  const apiLog = []

  const sendJson = (res, status, payload) => {
    const body = JSON.stringify(payload)
    res.writeHead(status, { 'Content-Type': 'application/json; charset=utf-8' })
    res.end(body)
  }

  const server = createServer(async (req, res) => {
    res.setHeader('Content-Security-Policy', STRICT_CSP)
    res.setHeader('Cache-Control', 'no-store')
    res.setHeader('X-Content-Type-Options', 'nosniff')
    res.setHeader('X-Frame-Options', 'DENY')
    res.setHeader('Referrer-Policy', 'no-referrer')
    res.setHeader('Cross-Origin-Resource-Policy', 'same-origin')

    const u = new URL(req.url || '/', 'http://127.0.0.1')
    const p = u.pathname

    if (p.startsWith('/api/')) {
      const auth = req.headers.authorization || ''
      if (auth !== `Bearer ${FIXED_TOKEN}`) {
        sendJson(res, 401, { error: '会话失效（门禁合成服务要求 Bearer）' })
        return
      }
      const avatarUpload = req.method === 'PUT' && p === '/api/v1/profile/avatar'
      const binary = avatarUpload || (req.method === 'POST' && /^\/api\/v1\/tasks\/[^/]+\/attachments$/.test(p) &&
        req.headers['content-type'] === 'application/octet-stream')
      const chunks = []
      let rawLength = 0
      const maximum = avatarUpload ? 4 * 1024 * 1024 : binary ? 2 * 1024 * 1024 : 1024 * 1024
      for await (const chunk of req) {
        const bytes = Buffer.from(chunk)
        chunks.push(bytes)
        rawLength += bytes.length
        if (rawLength > maximum) { req.destroy(); return }
      }
      const rawBody = Buffer.concat(chunks, rawLength)
      let body = {}
      if (binary) body = rawBody
      else {
        try { body = rawBody.length ? JSON.parse(rawBody.toString('utf8')) : {} } catch { sendJson(res, 400, { error: 'bad json' }); return }
      }
      if (p.startsWith('/api/v1/update/handshake/') && req.method === 'POST') {
        if (p.endsWith('/ack')) {
          state.handoffEvents.push({ ...body, titleAtAck: state.tasks.find(task => task.id === 'gate-t1')?.title })
          state.handoff.acknowledged = body.ok === true
          if (!body.ok) Object.assign(state.handoff, { phase: 'failed', message: body.message })
        }
        sendJson(res, 200, state.handoff)
        return
      }
      // Record parsed JSON or synthetic binary evidence, never authorization/session headers.
      apiLog.push({ method: req.method, path: p, body: binary ? { binaryHex: rawBody.toString('hex') } : body,
        ...(binary ? { uploadName: Buffer.from(String(req.headers['x-kylinmemo-file-name'] || ''), 'base64').toString('utf8'),
          uploadRevision: String(req.headers['x-kylinmemo-revision'] || '') } : {}) })

      if (p === '/api/v1/profile/brand' && req.method === 'GET') {
        sendJson(res, 200, state.brand)
        return
      }
      if (p === '/api/v1/profile/avatar') {
        if (req.method === 'GET') {
          if (!state.avatar) { res.writeHead(204); res.end(); return }
          res.writeHead(200, { 'Content-Type': 'image/png' })
          res.end(state.avatar)
          return
        }
        if (req.method === 'PUT' && req.headers['content-type'] === 'image/png' && rawBody[0] === 137) {
          state.avatar = rawBody
          state.settings.avatarChoice = 'custom'
        } else if (req.method === 'DELETE') {
          state.avatar = null
          state.settings.avatarChoice = 'custom'
        } else { sendJson(res, 415, { error: '门禁仅接受 PNG 图像夹具。' }); return }
        sendJson(res, 200, { ok: true })
        return
      }
      if (p === '/api/v1/workspace-widths' && ['GET', 'PUT'].includes(req.method)) {
        if (req.method === 'PUT') Object.assign(state.workspaceWidths, body)
        sendJson(res, 200, state.workspaceWidths)
        return
      }
      if (req.method === 'GET' && p === '/api/v1/tasks') {
        sendJson(res, 200, makeSnapshot(state))
        return
      }
      const isNonEmptyString = v => typeof v === 'string' && v.trim().length > 0
      const isIsoDay = v => v === null || (typeof v === 'string' && /^\d{4}-\d{2}-\d{2}$/.test(v) && !Number.isNaN(Date.parse(`${v}T00:00:00Z`)))
      const isUtcMsOrNull = v => v === null || (typeof v === 'number' && Number.isSafeInteger(v))
      const checkRev = (currentRev) => {
        if (typeof body.revision !== 'string' || !/^[1-9]\d*$/.test(body.revision)) {
          sendJson(res, 400, { error: '请提供十进制字符串格式的版本号。' })
          return false
        }
        if (body.revision !== currentRev) {
          sendJson(res, 409, { error: '内容已被修改，请保留草稿并重新加载。' })
          return false
        }
        return true
      }
      const bump = row => { row.revision = String(Number(row.revision) + 1); row.updatedAtUtcMs = Date.now() }
      const taskJsonOne = item => {
        const snap = makeSnapshot({ ...state, tasks: [item] })
        return snap.tasks[0]
      }
      const listArchived = listId => !!state.lists.find(l => l.id === listId)?.archived
      const isTaskActive = item => item.kind === 'task' && item.status === 'active' && !item.completed && !item.deleted && !listArchived(item.listId)
      const WEEKDAYS = ['MO', 'TU', 'WE', 'TH', 'FR', 'SA', 'SU']
      const validRecurrence = value => {
        const text = String(value || '').trim()
        if (!text || text === 'none') return true
        if (['daily', 'weekly', 'monthly', 'yearly'].includes(text)) return true
        if (/^(?:ERULE:)?NAME=/i.test(text)) {
          const body = text.replace(/^ERULE:/i, '')
          const parts = body.split(';')
          if (parts.some(part => !part)) return false
          const seen = new Set()
          let name = ''
          let cycle = null
          for (const part of parts) {
            const eq = part.indexOf('=')
            if (eq <= 0) return false
            const key = part.slice(0, eq).toUpperCase()
            const val = part.slice(eq + 1).toUpperCase()
            if (seen.has(key)) return false
            seen.add(key)
            if (key === 'NAME' && val === 'FORGETTINGCURVE') name = val
            else if (key === 'CYCLE' && /^(?:0|[1-9]\d{0,8})$/.test(val) && Number(val) <= 999999999) cycle = Number(val)
            else return false
          }
          return name === 'FORGETTINGCURVE' && cycle != null
        }
        const body = /^RRULE:/i.test(text) ? text.slice(6) : (/^FREQ=/i.test(text) ? text : '')
        if (!body) return false
        const parts = body.split(';')
        if (parts.some(part => !part)) return false
        const seen = new Set()
        let freq = ''
        let interval = 1
        let byDay = null
        let skip = null
        for (const part of parts) {
          const eq = part.indexOf('=')
          if (eq <= 0 || eq === part.length - 1) return false
          const key = part.slice(0, eq).toUpperCase()
          const val = part.slice(eq + 1).toUpperCase()
          if (seen.has(key)) return false
          seen.add(key)
          if (key === 'FREQ') {
            if (!['DAILY', 'WEEKLY', 'MONTHLY', 'YEARLY'].includes(val)) return false
            freq = val
          } else if (key === 'INTERVAL') {
            if (!/^[1-9]\d{0,2}$/.test(val) || Number(val) > 999) return false
            interval = Number(val)
          } else if (key === 'BYDAY') {
            const days = val.split(',')
            if (days.some(day => !WEEKDAYS.includes(day)) || new Set(days).size !== days.length) return false
            byDay = days
          } else if (key === 'TT_SKIP') {
            if (!['HOLIDAY', 'OFFICIAL_WORKDAY', 'HOLIDAY,WEEKEND'].includes(val)) return false
            skip = val
          } else return false
        }
        if (!freq) return false
        if (byDay && freq !== 'WEEKLY') return false
        void interval; void skip
        return true
      }
      const canonicalRecurrence = value => {
        const text = String(value || '').trim()
        if (!text || text === 'none') return 'none'
        return text
      }
      const canonicalFilterSpec = value => JSON.parse(JSON.stringify(value))
      // applySchedule + EntityCodec validation; `draft` is a plain task object.
      const applyScheduleBody = (bodyObj, draft) => {
        if ('allDayDate' in bodyObj) draft.allDayDate = bodyObj.allDayDate
        if ('allDayEndDate' in bodyObj) draft.allDayEndDate = bodyObj.allDayEndDate
        if ('startAtUtcMs' in bodyObj) draft.startAtUtcMs = bodyObj.startAtUtcMs
        if ('dueAtUtcMs' in bodyObj) draft.dueAtUtcMs = bodyObj.dueAtUtcMs
        if ('recurrence' in bodyObj) draft.recurrence = canonicalRecurrence(bodyObj.recurrence)
        for (const k of ['allDayDate', 'allDayEndDate']) {
          if (!isIsoDay(draft[k])) return '请使用有效的全天日期、UTC 毫秒时间或 null。'
        }
        for (const k of ['startAtUtcMs', 'dueAtUtcMs']) {
          if (!isUtcMsOrNull(draft[k])) return '请使用有效的全天日期、UTC 毫秒时间或 null。'
        }
        if (!draft.allDayDate && draft.allDayEndDate) return '全天结束日期必须与开始日期一起设置。'
        if (draft.allDayDate && draft.allDayEndDate && draft.allDayEndDate < draft.allDayDate)
          return '全天结束日期不能早于开始日期。'
        const hasTimed = draft.startAtUtcMs != null || draft.dueAtUtcMs != null
        if (draft.allDayDate && hasTimed) return '全天日期与具体时刻不能同时设置，请显式清空另一项。'
        if (draft.allDayEndDate && hasTimed) return '全天范围不能与具体时刻同时设置。'
        if (draft.startAtUtcMs != null && draft.dueAtUtcMs != null && draft.startAtUtcMs > draft.dueAtUtcMs)
          return '开始时间不能晚于截止时间。'
        if (draft.recurrence !== 'none' && !validRecurrence(draft.recurrence)) return '重复规则无效。'
        if (!draft.allDayDate && !hasTimed && draft.recurrence !== 'none') return '重复任务必须指定日期或时间。'
        return null
      }
      const primaryReminderIndex = item => {
        const list = item.reminders || []
        let best = -1
        for (const pass of [0, 1]) {
          for (let i = 0; i < list.length; i++) {
            if (!list[i].delivered || pass === 1) {
              if (pass === 0 && list[i].delivered) continue
              if (best < 0 || list[i].triggerAtUtcMs < list[best].triggerAtUtcMs) best = i
            }
          }
          if (best >= 0) break
        }
        return best
      }

      if (p === '/api/v1/view-preferences' && req.method === 'GET') {
        sendJson(res, 200, { preferences: state.viewPreferences }); return
      }
      if (p === '/api/v1/view-preferences' && req.method === 'PUT') {
        sendJson(res, 200, { preference: applyViewPreference(state.viewPreferences, body) }); return
      }
      if (p === '/api/v1/settings') {
        if (req.method === 'GET') { sendJson(res, 200, { settings: { ...state.settings } }); return }
        if (req.method === 'PUT') {
          const allowed = ['autostart', 'showCompleted', 'showDetails', 'sidebarHidden', 'calendarWeeks', 'avatarChoice']
          for (const k of Object.keys(body)) {
            if (!allowed.includes(k)) { sendJson(res, 400, { error: '设置包含不支持的字段。' }); return }
          }
          for (const [k, v] of Object.entries(body)) {
            if (k === 'avatarChoice') {
              if (!['custom', 'black', 'white', 'cinnabar', 'transparent'].includes(v)) { sendJson(res, 400, { error: '头像选项无效。' }); return }
            } else if (k === 'calendarWeeks') {
              if (!Number.isInteger(v) || ![4, 5, 6].includes(v)) { sendJson(res, 400, { error: '日历显示周数必须为 4、5 或 6。' }); return }
            } else if (typeof v !== 'boolean') {
              sendJson(res, 400, { error: `字段 ${k} 类型错误` })
              return
            }
          }
          Object.assign(state.settings, body)
          sendJson(res, 200, { settings: { ...state.settings } })
          return
        }
      }
      if (req.method === 'POST' && p === '/api/v1/statistics') {
        const title = String(body.title || '')
        const bodyText = String(body.body || '')
        const checklist = Array.isArray(body.checklist) ? body.checklist : []
        const words = (title + ' ' + bodyText).replace(/[#*`~\-\s]/g, ' ').split(/\s+/).filter(Boolean).length + checklist.length
        const characters = title.length + bodyText.length + checklist.join('').length
        sendJson(res, 200, { words, characters })
        return
      }
      if (req.method === 'POST' && p === '/api/v1/postpone') {
        if (!Array.isArray(body.ids) || !body.ids.length) { sendJson(res, 400, { error: '请提供要顺延的任务编号。' }); return }
        for (const tid of body.ids) {
          const item = state.tasks.find(t => t.id === tid)
          if (!item) { sendJson(res, 400, { error: '任务不存在' }); return }
          if (!isTaskActive(item)) continue
          const eff = item.dueAtUtcMs != null ? shanghaiDateOf(item.dueAtUtcMs)
            : item.allDayDate || (item.startAtUtcMs != null ? shanghaiDateOf(item.startAtUtcMs) : null)
          if (!eff || eff >= today) continue
          const days = Math.round((Date.parse(today) - Date.parse(eff)) / DAY_MS)
          if (item.allDayDate) {
            item.allDayDate = shiftIsoDay(item.allDayDate, days)
            if (item.allDayEndDate) item.allDayEndDate = shiftIsoDay(item.allDayEndDate, days)
          }
          if (item.dueAtUtcMs != null) item.dueAtUtcMs += days * DAY_MS
          if (item.startAtUtcMs != null) item.startAtUtcMs += days * DAY_MS
          bump(item)
          normalizeSyntheticTask(item)
        }
        sendJson(res, 200, makeSnapshot(state))
        return
      }

      const parts = p.slice('/api/v1/'.length).split('/').map(decodeURIComponent)
      const [type, id, op, subId, action] = parts
      if (type === 'folders') {
        if (req.method === 'POST' && !id) {
          const name = String(body.name || '').trim()
          if (!name) { sendJson(res, 400, { error: '文件夹名称不能为空' }); return }
          const folder = {
            id: `synthetic-folder-${++state.nextSerial}`, name, revision: '1',
            icon: typeof body.icon === 'string' ? body.icon : '', sortOrder: state.folders.length,
          }
          state.folders.push(folder)
          sendJson(res, 201, { folder: { ...folder } })
          return
        }
        const folder = state.folders.find(f => f.id === id)
        if (folder && (req.method === 'PATCH' || req.method === 'DELETE')) {
          if (!checkRev(folder.revision)) return
          if (req.method === 'DELETE') {
            state.folders = state.folders.filter(f => f.id !== id)
            for (const list of state.lists) if (list.folderId === id) list.folderId = null
            sendJson(res, 200, makeSnapshot(state))
            return
          }
          if (body.name !== undefined) folder.name = String(body.name).trim()
          if (body.icon !== undefined) folder.icon = String(body.icon)
          bump(folder)
          sendJson(res, 200, { folder: { ...folder } })
          return
        }
      }
      if (type === 'sections') {
        if (req.method === 'POST' && !id) {
          const name = String(body.name || '').trim()
          const list = state.lists.find(l => l.id === body.listId)
          if (!name || !list) { sendJson(res, 400, { error: '分区清单或名称无效' }); return }
          const section = { id: `synthetic-section-${++state.nextSerial}`, listId: list.id, name, revision: '1', sortOrder: state.sections.length }
          state.sections.push(section)
          sendJson(res, 201, { section: { ...section } })
          return
        }
        const section = state.sections.find(s => s.id === id)
        if (section && (req.method === 'PATCH' || req.method === 'DELETE')) {
          if (!checkRev(section.revision)) return
          if (req.method === 'DELETE') {
            state.sections = state.sections.filter(s => s.id !== id)
            for (const t of state.tasks) if (t.sectionId === id) { t.sectionId = null; bump(t) }
            sendJson(res, 200, makeSnapshot(state))
            return
          }
          section.name = String(body.name || '').trim()
          if (!section.name) { sendJson(res, 400, { error: '分区名称不能为空' }); return }
          bump(section)
          sendJson(res, 200, { section: { ...section } })
          return
        }
      }
      if (type === 'filters') {
        if (req.method === 'POST' && !id) {
          const name = String(body.name || '').trim()
          if (!name || !body.spec || typeof body.spec !== 'object') { sendJson(res, 400, { error: '过滤器名称或定义无效' }); return }
          const filter = {
            id: `synthetic-filter-${++state.nextSerial}`, name, revision: '1',
            spec: canonicalFilterSpec(body.spec), sortOrder: state.filters.length,
          }
          state.filters.push(filter)
          sendJson(res, 201, { filter: JSON.parse(JSON.stringify(filter)) })
          return
        }
        const filter = state.filters.find(f => f.id === id)
        if (filter && (req.method === 'PATCH' || req.method === 'DELETE')) {
          if (!checkRev(filter.revision)) return
          if (req.method === 'DELETE') {
            state.filters = state.filters.filter(f => f.id !== id)
            sendJson(res, 200, makeSnapshot(state))
            return
          }
          if (body.name !== undefined) filter.name = String(body.name).trim()
          if (body.spec !== undefined) filter.spec = canonicalFilterSpec(body.spec)
          bump(filter)
          sendJson(res, 200, { filter: JSON.parse(JSON.stringify(filter)) })
          return
        }
      }
      if (type === 'lists') {
        if (req.method === 'POST' && !id) {
          const name = String(body.name || '').trim()
          if (!name) { sendJson(res, 400, { error: '清单名称不能为空' }); return }
          const list = {
            id: `synthetic-list-${++state.nextSerial}`, revision: '1', archived: false, pinned: false,
            name, icon: typeof body.icon === 'string' ? body.icon : '',
            color: typeof body.color === 'string' ? body.color : '',
            folderId: body.folderId || null, sortOrder: state.lists.length,
          }
          state.lists.push(list)
          sendJson(res, 201, { list: { ...list } })
          return
        }
        const list = state.lists.find(l => l.id === id)
        if (list && req.method === 'POST' && op === 'duplicate') {
          if (!checkRev(list.revision)) return
          const mode = body.mode
          if (!['active', 'all-preserve', 'all-reset'].includes(mode)) { sendJson(res, 400, { error: '复制模式无效' }); return }
          const copy = {
            ...JSON.parse(JSON.stringify(list)),
            id: `synthetic-list-${++state.nextSerial}`, name: `${list.name} 副本`, revision: '1', pinned: false, archived: false,
          }
          state.lists.push(copy)
          const sectionMap = new Map()
          for (const section of state.sections.filter(s => s.listId === list.id)) {
            const nextId = `synthetic-section-${++state.nextSerial}`
            sectionMap.set(section.id, nextId)
            state.sections.push({ ...JSON.parse(JSON.stringify(section)), id: nextId, listId: copy.id, revision: '1' })
          }
          let selected = state.tasks.filter(row => row.listId === list.id && !row.deleted &&
            (row.kind === 'note' || mode !== 'active' || !row.completed))
          const included = new Set(selected.map(row => row.id))
          selected = selected.filter(row => !row.parentId || included.has(row.parentId))
          const planned = selected.map(row => ({ row, id: `synthetic-task-${++state.nextSerial}` }))
          const entityMap = new Map(planned.map(({ row, id: nextId }) => [row.id, nextId]))
          for (const { row, id: nextId } of planned) {
            const reset = mode === 'all-reset' && row.completed
            const copyTask = JSON.parse(JSON.stringify(row))
            Object.assign(copyTask, {
              id: nextId, listId: copy.id, revision: '1',
              completed: reset ? false : row.completed, status: reset ? 'active' : row.status,
              completedAtUtcMs: mode === 'all-reset' ? null : row.completedAtUtcMs,
              sectionId: row.sectionId ? (sectionMap.get(row.sectionId) || null) : null,
              parentId: row.parentId ? (entityMap.get(row.parentId) || null) : null,
              recurrenceCycle: 0,
              reminders: (row.reminders || []).map(rem => ({ ...rem, id: `synthetic-rem-${++state.nextSerial}`, delivered: false })),
              checklist: (row.checklist || []).map(item => ({ ...item, id: `synthetic-check-${++state.nextSerial}` })),
            })
            normalizeSyntheticTask(copyTask)
            state.tasks.push(copyTask)
          }
          sendJson(res, 201, { list: JSON.parse(JSON.stringify(copy)), snapshot: makeSnapshot(state) })
          return
        }
        if (list && (req.method === 'PATCH' || req.method === 'DELETE')) {
          if (!checkRev(list.revision)) return
          if (req.method === 'DELETE') {
            if (list.id === state.inboxId) { sendJson(res, 400, { error: '收集箱不可删除。' }); return }
            state.lists = state.lists.filter(l => l.id !== id)
            for (const t of state.tasks) if (t.listId === id && !t.deleted) { t.deleted = true; bump(t); normalizeSyntheticTask(t) }
            sendJson(res, 200, makeSnapshot(state))
            return
          }
          if ('pinned' in body && typeof body.pinned !== 'boolean') { sendJson(res, 400, { error: '清单置顶状态必须为布尔值。' }); return }
          for (const k of ['name', 'icon', 'color', 'folderId', 'archived', 'pinned']) {
            if (Object.prototype.hasOwnProperty.call(body, k)) list[k] = body[k]
          }
          bump(list)
          sendJson(res, 200, { list: { ...list } })
          return
        }
      }
      if (type === 'tasks') {
        if (req.method === 'POST' && !id) {
          const title = String(body.title || '').trim()
          if (!title || title.length > 500 || /[\r\n]/.test(title)) { sendJson(res, 400, { error: '请输入 1 到 500 个字符的单行标题。' }); return }
          const allowedCreate = body.parentId
            ? ['title', 'parentId']
            : ['title', 'kind', 'listId', 'allDayDate', 'allDayEndDate', 'sectionId', 'startAtUtcMs', 'dueAtUtcMs', 'recurrence', 'reminderAtUtcMs', 'reminders', 'continuousReminder']
          for (const k of Object.keys(body)) {
            if (!allowedCreate.includes(k)) { sendJson(res, 400, { error: '新建内容包含不支持的字段。' }); return }
          }
          let parent = null
          if (body.parentId) {
            parent = state.tasks.find(t => t.id === body.parentId)
            if (!parent) { sendJson(res, 404, { error: '父任务不存在。' }); return }
            if (!isTaskActive(parent)) { sendJson(res, 409, { error: '只能在未归档的进行中任务下添加子任务。' }); return }
          }
          const kind = body.kind === 'note' ? 'note' : 'task'
          const listId = parent ? parent.listId : (body.listId || state.inboxId)
          const list = state.lists.find(l => l.id === listId)
          if (!list) { sendJson(res, 404, { error: '清单不存在。' }); return }
          if (list.archived) { sendJson(res, 409, { error: '请先取消清单归档。' }); return }
          const now = Date.now()
          const task = {
            id: `synthetic-task-${++state.nextSerial}`, title, body: '',
            revision: '1', completed: false, starred: false, desktopOpen: false, kind, status: 'active', deleted: false,
            parentId: parent ? parent.id : null, sectionId: parent ? (parent.sectionId || null) : (body.sectionId || null),
            listId, sortOrder: state.tasks.filter(t => (t.parentId || null) === (parent ? parent.id : null)).length,
            priority: 0, allDayDate: null, allDayEndDate: null, startAtUtcMs: null, dueAtUtcMs: null,
            reminders: [], attachments: [], checklist: [], tags: [], recurrence: 'none',
            createdAtUtcMs: now, updatedAtUtcMs: now, completedAtUtcMs: null,
          }
          if (parent) {
            // createSubtask copies date fields only (not star/reminders/recurrence).
            task.allDayDate = parent.allDayDate
            task.allDayEndDate = parent.allDayEndDate
            task.startAtUtcMs = parent.startAtUtcMs
            task.dueAtUtcMs = parent.dueAtUtcMs
          } else {
            const err = applyScheduleBody(body, task)
            if (err) { sendJson(res, 400, { error: err }); return }
            if ('continuousReminder' in body) {
              if (typeof body.continuousReminder !== 'boolean' || kind !== 'task') {
                sendJson(res, 400, { error: '只能为任务指定持续提醒。' }); return
              }
              task.continuousReminder = body.continuousReminder
            }
            if (body.reminders !== undefined) {
              if (kind !== 'task' || body.reminderAtUtcMs !== undefined || !Array.isArray(body.reminders) ||
                  body.reminders.some(value => typeof value !== 'number' || !Number.isSafeInteger(value))) {
                sendJson(res, 400, { error: '提醒数组包含无效时间。' }); return
              }
              for (const triggerAtUtcMs of body.reminders) task.reminders.push({ id: `synthetic-rem-${++state.nextSerial}`, triggerAtUtcMs, delivered: false })
            }
            if (body.reminderAtUtcMs != null) {
              if (kind !== 'task' || !isUtcMsOrNull(body.reminderAtUtcMs)) { sendJson(res, 400, { error: '只能为任务指定有效的提醒时间。' }); return }
              task.reminders.push({ id: `synthetic-rem-${++state.nextSerial}`, triggerAtUtcMs: body.reminderAtUtcMs, delivered: false })
            }
          }
          normalizeSyntheticTask(task)
          state.tasks.push(task)
          sendJson(res, 201, { task: taskJsonOne(task) })
          return
        }
        const task = state.tasks.find(t => t.id === id)
        if (!task) { sendJson(res, 404, { error: '任务不存在。' }); return }

        if (op === 'attachments' && !subId && req.method === 'POST') {
          if (!Buffer.isBuffer(body) || body.length < 1 || body.length > 2 * 1024 * 1024) { sendJson(res, 400, { error: '附件内容或大小无效。' }); return }
          if (String(req.headers['x-kylinmemo-revision'] || '') !== task.revision) { sendJson(res, 409, { error: '任务已被修改。' }); return }
          if (task.deleted || listArchived(task.listId)) { sendJson(res, 409, { error: '当前项目不能添加附件。' }); return }
          const originalName = Buffer.from(String(req.headers['x-kylinmemo-file-name'] || ''), 'base64').toString('utf8')
          if (!originalName) { sendJson(res, 400, { error: '附件文件名无效。' }); return }
          const extension = originalName.includes('.') ? originalName.split('.').pop().toLowerCase() : ''
          const mime = extension === 'xlsx' ? 'application/vnd.openxmlformats-officedocument.spreadsheetml.sheet'
            : extension === 'zip' ? 'application/zip' : 'application/octet-stream'
          task.attachments.push({
            id: `synthetic-attachment-${++state.nextSerial}`, originalName, mime, size: body.length,
            isImage: false, localState: 'available', createdAtUtcMs: Date.now(), sortOrder: task.attachments.length,
          })
          bump(task)
          normalizeSyntheticTask(task)
          sendJson(res, 201, { task: taskJsonOne(task) })
          return
        }
        if (op === 'attachments' && subId && action === 'open' && req.method === 'POST') {
          if (!checkRev(task.revision)) return
          if (!task.attachments.some(item => item.id === subId)) { sendJson(res, 404, { error: '附件不存在。' }); return }
          sendJson(res, 200, { ok: true })
          return
        }

        if (!op && req.method === 'PATCH') {
          if (!checkRev(task.revision)) return
          if (!task.deleted && listArchived(task.listId)) { sendJson(res, 409, { error: '请先取消清单归档。' }); return }
          if ('deleted' in body) {
            if (Object.keys(body).length !== 2 || typeof body.deleted !== 'boolean') { sendJson(res, 400, { error: '请单独提交布尔值形式的回收站状态。' }); return }
            task.deleted = body.deleted
            bump(task)
            normalizeSyntheticTask(task)
            sendJson(res, 200, { task: taskJsonOne(task) })
            return
          }
          if (task.deleted) { sendJson(res, 409, { error: '请先恢复任务。' }); return }
          if ('completed' in body) {
            if (Object.keys(body).length !== 2 || typeof body.completed !== 'boolean' || task.kind !== 'task') { sendJson(res, 400, { error: '请单独提交布尔值形式的任务完成状态。' }); return }
            task.completed = body.completed
            task.status = body.completed ? 'completed' : 'active'
            task.completedAtUtcMs = body.completed ? Date.now() : null
            bump(task)
            normalizeSyntheticTask(task)
            sendJson(res, 200, { task: taskJsonOne(task) })
            return
          }
          if ('abandoned' in body) {
            if (Object.keys(body).length !== 2 || typeof body.abandoned !== 'boolean' || task.kind !== 'task') { sendJson(res, 400, { error: '请单独提交布尔值形式的任务放弃状态。' }); return }
            if (task.status === 'completed') { sendJson(res, 409, { error: '请先撤销完成，再更改放弃状态。' }); return }
            task.status = body.abandoned ? 'abandoned' : 'active'
            task.completed = false
            bump(task)
            normalizeSyntheticTask(task)
            sendJson(res, 200, { task: taskJsonOne(task) })
            return
          }
          const allowedEdit = ['revision', 'title', 'body', 'starred', 'priority', 'listId', 'tags', 'sectionId',
            'allDayDate', 'allDayEndDate', 'startAtUtcMs', 'dueAtUtcMs', 'recurrence', 'reminders', 'continuousReminder', 'clearPrimaryReminder']
          if (Object.keys(body).length < 2 || Object.keys(body).some(k => !allowedEdit.includes(k))) {
            sendJson(res, 400, { error: '缺少修改内容或包含不支持的字段。' })
            return
          }
          if ('reminders' in body && 'clearPrimaryReminder' in body) {
            sendJson(res, 400, { error: '提醒数组不能与清除主提醒同时提交。' }); return
          }
          const next = JSON.parse(JSON.stringify(task))
          if ('title' in body) {
            const title = String(body.title || '').trim()
            if (!title || title.length > 500 || /[\r\n]/.test(title)) { sendJson(res, 400, { error: '请输入 1 到 500 个字符的单行标题。' }); return }
            next.title = title
          }
          if ('body' in body) {
            if (typeof body.body !== 'string') { sendJson(res, 400, { error: '正文必须为字符串。' }); return }
            next.body = body.body
          }
          if ('starred' in body) {
            if (typeof body.starred !== 'boolean') { sendJson(res, 400, { error: '置顶状态必须为布尔值。' }); return }
            next.starred = body.starred
          }
          if ('priority' in body) {
            if (!Number.isInteger(body.priority) || body.priority < 0 || body.priority > 3) { sendJson(res, 400, { error: '优先级必须为 0 到 3 的整数。' }); return }
            next.priority = body.priority
          }
          if ('tags' in body) {
            if (!Array.isArray(body.tags) || body.tags.some(tag => !isNonEmptyString(tag))) { sendJson(res, 400, { error: '标签必须为非空字符串。' }); return }
            next.tags = body.tags.map(tag => tag.trim())
          }
          if ('listId' in body) {
            const target = state.lists.find(l => l.id === body.listId)
            if ('sectionId' in body || !target || target.archived) { sendJson(res, 400, { error: '目标清单不存在或归档。' }); return }
            next.listId = target.id
            next.sectionId = null
          }
          if ('sectionId' in body && !('listId' in body)) {
            if (body.sectionId !== null && (typeof body.sectionId !== 'string' || !state.sections.some(s => s.id === body.sectionId && s.listId === next.listId))) {
              sendJson(res, 400, { error: '分区不属于任务所在清单。' }); return
            }
            next.sectionId = body.sectionId
          }
          const scheduleError = applyScheduleBody(body, next)
          if (scheduleError) { sendJson(res, 400, { error: scheduleError }); return }
          if ('reminders' in body) {
            if (next.kind !== 'task') { sendJson(res, 400, { error: '笔记不支持提醒。' }); return }
            if (!Array.isArray(body.reminders)) { sendJson(res, 400, { error: '提醒必须为对象数组。' }); return }
            const existing = new Map((task.reminders || []).map(row => [row.id, row]))
            const seen = new Set()
            const parsedReminders = []
            for (const row of body.reminders) {
              if (!row || typeof row !== 'object' || Array.isArray(row)) { sendJson(res, 400, { error: '提醒必须为对象数组。' }); return }
              const rowKeys = Object.keys(row)
              if (rowKeys.some(k => k !== 'id' && k !== 'triggerAtUtcMs') || !('triggerAtUtcMs' in row)) {
                sendJson(res, 400, { error: '提醒项包含不支持的字段。' }); return
              }
              let reminderId = ''
              if ('id' in row) {
                if (typeof row.id !== 'string' || !existing.has(row.id) || seen.has(row.id)) {
                  sendJson(res, 400, { error: '提醒编号无效或不属于当前任务。' }); return
                }
                reminderId = row.id
                seen.add(reminderId)
              }
              const triggerAtUtcMs = row.triggerAtUtcMs
              if (typeof triggerAtUtcMs !== 'number' || !Number.isSafeInteger(triggerAtUtcMs)) {
                sendJson(res, 400, { error: '提醒时间必须为有效的 UTC 毫秒整数。' }); return
              }
              const previous = reminderId ? existing.get(reminderId) : null
              parsedReminders.push({
                id: reminderId || `synthetic-rem-${++state.nextSerial}`,
                triggerAtUtcMs,
                delivered: !!(previous && previous.triggerAtUtcMs === triggerAtUtcMs && previous.delivered),
              })
            }
            next.reminders = parsedReminders
          }
          if ('continuousReminder' in body) {
            if (typeof body.continuousReminder !== 'boolean') { sendJson(res, 400, { error: '持续提醒必须为布尔值。' }); return }
            if (next.kind !== 'task') { sendJson(res, 400, { error: '笔记不支持持续提醒。' }); return }
            next.continuousReminder = body.continuousReminder
          }
          if ('clearPrimaryReminder' in body) {
            if (typeof body.clearPrimaryReminder !== 'boolean') { sendJson(res, 400, { error: '清除主提醒必须为布尔值。' }); return }
            if (body.clearPrimaryReminder && next.kind !== 'task') { sendJson(res, 400, { error: '笔记不支持提醒。' }); return }
          }
          if (body.clearPrimaryReminder === true && task.reminders.length) {
            const idx = primaryReminderIndex(task)
            if (idx >= 0) next.reminders = task.reminders.filter((_, i) => i !== idx)
          }
          Object.assign(task, next)
          bump(task)
          normalizeSyntheticTask(task)
          sendJson(res, 200, { task: taskJsonOne(task) })
          return
        }

        if (!op && req.method === 'DELETE') {
          if (!checkRev(task.revision)) return
          if (!task.deleted) { sendJson(res, 409, { error: '请先把任务移到回收站。' }); return }
          const removed = new Set([task.id])
          let grew = true
          while (grew) {
            grew = false
            for (const row of state.tasks) if (!removed.has(row.id) && row.parentId && removed.has(row.parentId)) { removed.add(row.id); grew = true }
          }
          state.tasks = state.tasks.filter(row => !removed.has(row.id))
          sendJson(res, 200, makeSnapshot(state))
          return
        }

        if (op === 'duplicate' && req.method === 'POST') {
          if (Object.keys(body).length !== 1 || !checkRev(task.revision)) return
          if (task.deleted || listArchived(task.listId)) { sendJson(res, 409, { error: '请先恢复任务或取消清单归档。' }); return }
          const now = Date.now()
          // Mirrors TaskStore::cloneTask: fresh id, no parent/reminders/recurrence, reset status,
          // keeps body/list/dates/priority/tags and checklist (with new ids, done preserved).
          const copy = JSON.parse(JSON.stringify(task))
          Object.assign(copy, {
            id: `synthetic-task-${++state.nextSerial}`, revision: '1', parentId: null, sortOrder: 0,
            status: 'active', completed: false, deleted: false, starred: false, desktopOpen: false,
            reminders: [], recurrence: 'none', recurrenceCycle: 0, continuousReminder: false,
            createdAtUtcMs: now, updatedAtUtcMs: now, completedAtUtcMs: null,
            checklist: (task.checklist || []).map(item => ({ ...item, id: `synthetic-check-${++state.nextSerial}` })),
          })
          normalizeSyntheticTask(copy)
          state.tasks.push(copy)
          sendJson(res, 201, { task: taskJsonOne(copy) })
          return
        }

        if (op === 'convert' && req.method === 'POST') {
          if (Object.keys(body).length !== 2 || !('kind' in body) || !checkRev(task.revision)) return
          if (body.kind !== 'task' && body.kind !== 'note') { sendJson(res, 400, { error: '目标类型无效。' }); return }
          if (task.kind === body.kind) { sendJson(res, 400, { error: '内容已经是该类型。' }); return }
          if (task.deleted || listArchived(task.listId)) { sendJson(res, 409, { error: '请先恢复任务或取消清单归档。' }); return }
          if (body.kind === 'note' && (task.parentId || state.tasks.some(t => !t.deleted && t.parentId === task.id))) {
            sendJson(res, 409, { error: '子任务或含有子任务的内容不能转为笔记。' })
            return
          }
          task.kind = body.kind
          bump(task)
          normalizeSyntheticTask(task)
          sendJson(res, 200, { task: taskJsonOne(task) })
          return
        }

        if (op === 'drop' && req.method === 'POST') {
          const applied = applyDropIntent(state, task, body, state.dropVersion(state), item => { bump(item); normalizeSyntheticTask(item) })
          if (!applied) sendJson(res, 409, { error: '拖放目标已变化或不符合排序规则，请刷新后重试。' })
          else sendJson(res, 200, makeSnapshot(state))
          return
        }


        if (op === 'checklist') {
          if (!checkRev(task.revision)) return
          if (task.deleted || listArchived(task.listId)) { sendJson(res, 409, { error: '请先恢复内容或取消清单归档，再修改检查项。' }); return }
          task.checklist = task.checklist || []
          if (!subId) {
            if (req.method !== 'POST') { sendJson(res, 405, { error: '不支持此请求方法。' }); return }
            const text = String(body.text || '').trim()
            if (!text || body.size === 0) { sendJson(res, 400, { error: '请输入非空的单行检查项。' }); return }
            task.checklist.push({ id: `synthetic-check-${++state.nextSerial}`, text, done: false })
            bump(task)
            sendJson(res, 201, { task: taskJsonOne(task) })
            return
          }
          const item = task.checklist.find(c => c.id === subId)
          if (!item) { sendJson(res, 404, { error: '找不到此检查项。' }); return }
          if (req.method === 'PATCH') {
            if ('done' in body) item.done = !!body.done
            if ('text' in body) item.text = String(body.text || '').trim()
            bump(task)
            sendJson(res, 200, { task: taskJsonOne(task) })
            return
          }
          if (req.method === 'DELETE') {
            task.checklist = task.checklist.filter(c => c.id !== subId)
            bump(task)
            sendJson(res, 200, { task: taskJsonOne(task) })
            return
          }
          sendJson(res, 405, { error: '不支持此请求方法。' })
          return
        }

        if (op === 'reminders') {
          if (!isTaskActive(task)) { sendJson(res, 409, { error: '只能修改未归档的进行中任务的提醒。' }); return }
          if (!subId && req.method === 'POST') {
            if (!isUtcMsOrNull(body.triggerAtUtcMs) || body.triggerAtUtcMs == null) { sendJson(res, 400, { error: '请提供有效的 UTC 毫秒提醒时间。' }); return }
            task.reminders.push({ id: `synthetic-rem-${++state.nextSerial}`, triggerAtUtcMs: body.triggerAtUtcMs, delivered: false })
            bump(task)
            sendJson(res, 201, { task: taskJsonOne(task) })
            return
          }
          if (subId && req.method === 'DELETE') {
            task.reminders = task.reminders.filter(r => r.id !== subId)
            bump(task)
            sendJson(res, 200, { task: taskJsonOne(task) })
            return
          }
          sendJson(res, 400, { error: '提醒操作无效。' })
          return
        }

        if (op === 'desktop-note' && req.method === 'PUT') {
          task.desktopOpen = !!body.open && isTaskActive(task)
          sendJson(res, 200, { task: taskJsonOne(task) })
          return
        }
      }
      sendJson(res, 404, { error: `未实现的合成接口 ${req.method} ${p}` })
      return
    }

    // Static assets: mirror LocalWebServer rules (/ and /index.html, /assets/*).
    const rel = p === '/' ? 'index.html' : decodeURIComponent(p).replace(/^\/+/, '')
    const file = resolve(root, rel)
    if ((p !== '/' && !p.startsWith('/assets/')) || !file.startsWith(root + sep) || !existsSync(file) || !statSync(file).isFile()) {
      res.writeHead(404, { 'Content-Type': 'text/plain; charset=utf-8' })
      res.end('Not Found')
      return
    }
    const mime = MIME[extname(file).toLowerCase()]
    if (!mime) {
      res.writeHead(404, { 'Content-Type': 'application/json' })
      res.end('{"error":"Not Found"}')
      return
    }
    res.writeHead(200, { 'Content-Type': mime })
    res.end(readFileSync(file))
  })

  return new Promise(resolveListen => {
    server.listen(0, '127.0.0.1', () => {
      const { port } = server.address()
      resolveListen({
        origin: `http://127.0.0.1:${port}`,
        today,
        state,
        apiLog,
        async close() {
          server.closeAllConnections?.()
          await new Promise(r => server.close(() => r()))
        },
      })
    })
  })
}

/** Minimal CDP client over Node 22's built-in WebSocket (no external driver libs). */
class CdpClient {
  constructor(wsUrl) {
    this.ws = new WebSocket(wsUrl)
    this.nextId = 0
    this.pending = new Map()
    this.listeners = new Map()
    this.closed = false
  }

  open() {
    return new Promise((resolveOpen, rejectOpen) => {
      const timer = setTimeout(() => rejectOpen(new Error('Timeout connecting to Chrome 78 DevTools WebSocket')), 15000)
      this.ws.addEventListener('open', () => { clearTimeout(timer); resolveOpen() }, { once: true })
      this.ws.addEventListener('error', () => { clearTimeout(timer); rejectOpen(new Error('WebSocket error connecting to Chrome 78')) }, { once: true })
      this.ws.addEventListener('message', ev => {
        let data
        try { data = JSON.parse(typeof ev.data === 'string' ? ev.data : String(ev.data)) } catch { return }
        if (data.id && this.pending.has(data.id)) {
          const { resolve: res, reject: rej } = this.pending.get(data.id)
          this.pending.delete(data.id)
          if (data.error) rej(new Error(`CDP ${data.error.message}`))
          else res(data.result)
          return
        }
        if (data.method) {
          for (const fn of this.listeners.get(data.method) || []) fn(data.params)
        }
      })
      this.ws.addEventListener('close', () => {
        this.closed = true
        for (const { reject: rej } of this.pending.values()) rej(new Error('Chrome 78 DevTools socket closed unexpectedly'))
        this.pending.clear()
      })
    })
  }

  on(method, fn) {
    if (!this.listeners.has(method)) this.listeners.set(method, [])
    this.listeners.get(method).push(fn)
  }

  send(method, params = {}) {
    if (this.closed) return Promise.reject(new Error(`CDP socket already closed; cannot send ${method}`))
    const id = ++this.nextId
    return new Promise((resolveSend, rejectSend) => {
      this.pending.set(id, { resolve: resolveSend, reject: rejectSend })
      this.ws.send(JSON.stringify({ id, method, params }))
    })
  }

  close() {
    try { this.ws.close() } catch { /* already closed */ }
  }
}

const delay = ms => new Promise(r => setTimeout(r, ms))

/**
 * In-page probe injected via Page.addScriptToEvaluateOnNewDocument.
 * Runs before any page script on every navigation, recording:
 * - console.error / console.warn calls (with full stringified arguments)
 * - window 'error' and 'unhandledrejection' events
 * - 'securitypolicyviolation' events (CSP blocks are otherwise only console noise)
 * - a timestamp marker proving pre-app execution
 */
export function buildPageProbeSource() {
  return `(() => {
  if (window.__KL78_PROBE_INSTALLED__) return;
  window.__KL78_PROBE_INSTALLED__ = true;
  window.__KL78_PROBE__ = { consoleErrors: [], warnings: [], pageErrors: [], rejections: [], cspViolations: [], probes: {} };
  function describe(arg) {
    if (arg instanceof Error) return arg.name + ': ' + arg.message + (arg.stack ? '\\n' + String(arg.stack).slice(0, 400) : '');
    if (typeof arg === 'string') return arg;
    try { return JSON.stringify(arg); } catch (e) { return String(arg); }
  }
  var origError = console.error.bind(console);
  var origWarn = console.warn.bind(console);
  console.error = function() {
    try { window.__KL78_PROBE__.consoleErrors.push(Array.prototype.map.call(arguments, describe).join(' ')); } catch (e) {}
    return origError.apply(null, arguments);
  };
  console.warn = function() {
    try { window.__KL78_PROBE__.warnings.push(Array.prototype.map.call(arguments, describe).join(' ')); } catch (e) {}
    return origWarn.apply(null, arguments);
  };
  window.addEventListener('error', function(ev) {
    var detail = ev.error && ev.error.stack ? String(ev.error.stack) : (ev.message || 'error event');
    if (ev.filename) detail += ' @ ' + ev.filename + ':' + ev.lineno;
    window.__KL78_PROBE__.pageErrors.push(detail);
  });
  window.addEventListener('unhandledrejection', function(ev) {
    window.__KL78_PROBE__.rejections.push(describe(ev.reason));
  });
  window.addEventListener('securitypolicyviolation', function(ev) {
    window.__KL78_PROBE__.cspViolations.push((ev.effectiveDirective || ev.violatedDirective) + ' blocked ' + (ev.blockedURI || '(inline)'));
  });
})();`
}

export async function runChrome78Gate(options = {}) {
  const chromePath = options.chromePath || resolveChrome78Binary(options.env || process.env)
  const distDir = resolve(options.distDir || DEFAULT_DIST)
  const evidenceDir = options.evidenceDir ? resolve(options.evidenceDir) : null
  if (evidenceDir) mkdirSync(evidenceDir, { recursive: true })

  const checks = []
  const record = (ok, label, detail = '') => {
    checks.push({ ok: !!ok, label, detail })
    console.log(`${ok ? 'ok' : 'FAIL'} - ${label}${detail ? ' (' + detail + ')' : ''}`)
    // Do NOT throw on the first failed assertion: a single app bug must not hide later
    // regressions in unrelated sections. runChrome78Gate exits non-zero at the end.
  }

  const server = await startGateServer(distDir)
  const profile = mkdtempSync(join(tmpdir(), 'kylinmemo-c78-profile-'))
  // Chrome 78's headless mode does not expose the forced dark preference.
  const headless = options.headless ?? !options.dark
  const args = [
    ...(headless ? ['--headless'] : []),
    '--disable-gpu',
    ...(options.dark ? ['--force-dark-mode'] : []),
    '--no-sandbox',
    '--no-first-run',
    '--no-default-browser-check',
    '--disable-extensions',
    '--disable-background-networking',
    '--disable-component-update',
    '--disable-sync',
    '--disable-default-apps',
    '--metrics-recording-only',
    '--mute-audio',
    '--window-size=1440,960',
    '--remote-debugging-port=0',
    '--remote-debugging-address=127.0.0.1',
    `--user-data-dir=${profile}`,
    'about:blank',
  ]

  const browser = spawn(chromePath, args, { stdio: ['ignore', 'pipe', 'pipe'], windowsHide: true })
  let stderrTail = ''
  browser.stderr.setEncoding('utf8')
  browser.stderr.on('data', chunk => { stderrTail = (stderrTail + chunk).slice(-8000) })
  browser.stdout.resume()

  let cdp = null
  const cleanup = async () => {
    if (browser.exitCode === null && browser.signalCode === null) {
      const closed = new Promise(r => browser.once('close', r))
      try {
        if (cdp && !cdp.closed) {
          await Promise.race([cdp.send('Browser.close'), delay(2000)])
        }
      } catch { /* process may already be gone */ }
      await Promise.race([closed, delay(3000)])
      if (browser.exitCode === null && browser.signalCode === null) {
        try { browser.kill('SIGKILL') } catch { /* ignore */ }
        await Promise.race([closed, delay(2000)])
      }
    }
    if (cdp) cdp.close()
    await server.close()
    for (let attempt = 0; attempt < 5; attempt++) {
      try { rmSync(profile, { recursive: true, force: true }); break } catch { await delay(200) }
    }
  }

  try {
    let port = null
    const startDeadline = Date.now() + 20000
    while (Date.now() < startDeadline && !port) {
      if (browser.exitCode !== null) throw new Error(`Chrome 78 exited early (code ${browser.exitCode}): ${stderrTail.slice(-600)}`)
      const m = /DevTools listening on ws:\/\/127\.0\.0\.1:(\d+)\//.exec(stderrTail)
      if (m) { port = Number(m[1]); break }
      await delay(50)
    }
    if (!port) throw new Error(`Timed out waiting for Chrome 78 DevTools endpoint. stderr: ${stderrTail.slice(-600)}`)

    let target = null
    for (let i = 0; i < 100 && !target; i++) {
      try {
        const list = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()
        target = list.find(p => p.type === 'page' && p.webSocketDebuggerUrl)
      } catch { /* retry */ }
      if (!target) await delay(100)
    }
    if (!target) throw new Error('Chrome 78 did not expose a page target over /json/list')

    cdp = new CdpClient(target.webSocketDebuggerUrl)
    await cdp.open()

    const httpErrors = []
    const failedRequests = []
    const cdpExceptions = []
    const cdpConsoleErrors = []
    const consoleUrls = new Map()
    cdp.on('Network.responseReceived', ({ response }) => {
      if (response.status >= 400) httpErrors.push(`${response.status} ${response.url}`)
    })
    cdp.on('Network.loadingFailed', params => {
      if (!params.canceled) failedRequests.push(`${params.errorText || 'loadingFailed'} ${params.type || ''}`.trim())
    })
    cdp.on('Runtime.exceptionThrown', ({ exceptionDetails }) => {
      const desc = exceptionDetails.exception?.description || exceptionDetails.text || 'unknown exception'
      cdpExceptions.push(desc)
    })
    cdp.on('Runtime.consoleAPICalled', ({ type, args: callArgs }) => {
      if (type === 'error' || type === 'assert') {
        cdpConsoleErrors.push(callArgs.map(a => a.value !== undefined ? String(a.value) : a.description || a.type).join(' '))
      }
    })
    cdp.on('Security.certificateError', () => failedRequests.push('certificate error'))

    await cdp.send('Runtime.enable')
    await cdp.send('Page.enable')
    await cdp.send('Network.enable')
    await cdp.send('Log.enable').catch(() => {})
    await cdp.send('Security.enable').catch(() => {})
    await cdp.send('Emulation.setDeviceMetricsOverride', { width: 1440, height: 960, deviceScaleFactor: 1, mobile: false })
    await cdp.send('Page.addScriptToEvaluateOnNewDocument', { source: buildPageProbeSource() })

    const evaluate = async expression => {
      const r = await cdp.send('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true })
      if (r.exceptionDetails) {
        throw new Error(`Runtime.evaluate threw: ${r.exceptionDetails.exception?.description || r.exceptionDetails.text} [expr: ${String(expression).slice(0, 800).replace(/\s+/g, ' ')}]`)
      }
      return r.result?.value
    }

    const until = async (label, expression, timeoutMs = 12000) => {
      const deadline = Date.now() + timeoutMs
      let lastError = null
      while (Date.now() < deadline) {
        try {
          if (await evaluate(expression)) return true
        } catch (e) { lastError = e }
        await delay(80)
      }
      let snapshotText = ''
      try { snapshotText = String(await evaluate('document.getElementById("app") && document.getElementById("app").innerText.slice(0, 300)')) } catch { /* ignore */ }
      record(false, label, `Timeout${lastError ? ' (' + lastError.message + ')' : ''}; visible text: ${snapshotText.replace(/\s+/g, ' ').slice(0, 180)}`)
      return false
    }

    const pollNode = async (predicate, timeoutMs = 8000, intervalMs = 60) => {
      const deadline = Date.now() + timeoutMs
      let last = null
      while (Date.now() < deadline) {
        last = predicate()
        if (last) return last
        await delay(intervalMs)
      }
      return last
    }

    const clickSelector = async (selector, label) => {
      const clicked = await evaluate(`(() => {
        const el = document.querySelector(${JSON.stringify(selector)});
        if (!el) return 'missing:' + ${JSON.stringify(selector)};
        if (el.disabled) return 'disabled:' + ${JSON.stringify(selector)};
        el.scrollIntoView({ block: 'nearest' });
        el.click();
        return true;
      })()`)
      record(clicked === true, label, typeof clicked === 'string' ? clicked : '')
    }

    const clickByText = async (selector, text, label) => {
      const clicked = await evaluate(`(() => {
        const els = Array.from(document.querySelectorAll(${JSON.stringify(selector)}));
        const el = els.find(e => (e.textContent || '').indexOf(${JSON.stringify(text)}) !== -1);
        if (!el) return 'missing text: ' + ${JSON.stringify(text)} + ' in ' + els.map(e => (e.textContent || '').trim()).join('|');
        if (el.disabled) return 'disabled';
        el.click();
        return true;
      })()`)
      record(clicked === true, label, typeof clicked === 'string' ? clicked : '')
    }

    const setInputValue = async (selector, value, label) => {
      const ok = await evaluate(`(() => {
        const el = document.querySelector(${JSON.stringify(selector)});
        if (!el) return false;
        el.focus();
        el.value = ${JSON.stringify(value)};
        el.dispatchEvent(new Event('input', { bubbles: true }));
        el.dispatchEvent(new Event('change', { bubbles: true }));
        return el.value === ${JSON.stringify(value)};
      })()`)
      record(ok, label)
    }

    const selectByValue = async (selector, value, label) => {
      const ok = await evaluate(`(() => {
        const el = document.querySelector(${JSON.stringify(selector)});
        if (!el) return false;
        el.value = ${JSON.stringify(value)};
        el.dispatchEvent(new Event('change', { bubbles: true }));
        return el.value === ${JSON.stringify(value)};
      })()`)
      record(ok, label)
    }

    const dispatchKey = async (key, code, windowsVirtualKeyCode, modifiers = 0) => {
      await cdp.send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key, code, windowsVirtualKeyCode, modifiers })
      await cdp.send('Input.dispatchKeyEvent', { type: 'keyUp', key, code, windowsVirtualKeyCode, modifiers })
    }

    // Real mouse click via CDP Input events (also proves the target is not covered
    // by an overlay via document.elementFromPoint hit testing).
    const realClick = async (expr, label) => {
      const trimmed = expr.trim()
      const targetExpr = trimmed.startsWith('document.') || trimmed.startsWith('Array.') || trimmed.startsWith('(') || trimmed.startsWith('[')
        ? trimmed
        : `document.querySelector(${JSON.stringify(trimmed)})`
      const info = await evaluate(`(() => {
        const el = ${targetExpr};
        if (!el) return { ok: false, why: 'element missing' };
        if (el.disabled) return { ok: false, why: 'element disabled' };
        el.scrollIntoView({ block: 'center', inline: 'center' });
        const r = el.getBoundingClientRect();
        const x = Math.round(r.left + r.width / 2);
        const y = Math.round(r.top + r.height / 2);
        const hit = document.elementFromPoint(x, y);
        return {
          ok: !!hit && (el === hit || el.contains(hit)), x, y, w: r.width, h: r.height,
          why: hit ? ('hit target is ' + hit.tagName + '.' + String(hit.className || '') + ' at ' + x + ',' + y) : ('no hit target at ' + x + ',' + y),
        };
      })()`)
      if (!info || !info.ok) {
        record(false, label, (info && info.why) || 'no geometry')
        return
      }
      await cdp.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: info.x, y: info.y })
      await delay(20)
      await cdp.send('Input.dispatchMouseEvent', { type: 'mousePressed', x: info.x, y: info.y, button: 'left', clickCount: 1 })
      await delay(15)
      await cdp.send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: info.x, y: info.y, button: 'left', clickCount: 1 })
      await delay(50)
      record(true, label, `real mouse click at ${info.x},${info.y}`)
    }

    // Focus via real click and insert text through the browser input pipeline
    // (Input.insertText fires trusted input events, no direct .value assignment).
    const typeRealText = async (expr, text, label) => {
      await realClick(expr, `${label}: focus`)
      await cdp.send('Input.insertText', { text })
      const val = await evaluate(`(${expr}) && (${expr}).value`)
      record(val === text, label, val === text ? `value length=${String(val).length}` : `got ${JSON.stringify(val)}`)
    }

    const pressEnterReal = async () => {
      await cdp.send('Input.dispatchKeyEvent', {
        type: 'keyDown', key: 'Enter', code: 'Enter', windowsVirtualKeyCode: 13,
        nativeVirtualKeyCode: 13, text: '\r', unmodifiedText: '\r',
      })
      await cdp.send('Input.dispatchKeyEvent', {
        type: 'keyUp', key: 'Enter', code: 'Enter', windowsVirtualKeyCode: 13, nativeVirtualKeyCode: 13,
      })
    }

    const moveMouseToLogo = async () => {
      const pt = await evaluate(`(() => {
        const logo = document.querySelector('nav.rail .profile-avatar');
        const r = logo.getBoundingClientRect();
        return { x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2) };
      })()`)
      await cdp.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: pt.x, y: pt.y })
    }

    // Real pointer hover timing check: still hidden at ~400ms, shown after the
    // 500ms delay, dark background + white text, hides on mouse leave, and mounts
    // inside expectedDialogExpr (an open dialog in top layer) when provided.
    const checkHoverTooltip = async ({ anchorExpr, expectedText, inDialogExpr = null, label }) => {
      await moveMouseToLogo()
      await until(`${label}: tooltip hidden before hover`, `document.getElementById('kl-tooltip').hidden`, 4000)
      await delay(80)
      await evaluate(`(() => {
        const anchor = ${anchorExpr};
        const tip = document.getElementById('kl-tooltip');
        window.__KL78_TIP_TIMING__ = { overAt: 0, shownAt: 0, at400Hidden: null };
        const onOver = function (ev) {
          if (!anchor || !ev.target || (ev.target !== anchor && !anchor.contains(ev.target))) return;
          window.removeEventListener('pointerover', onOver, true);
          window.__KL78_TIP_TIMING__.overAt = performance.now();
          setTimeout(function () {
            window.__KL78_TIP_TIMING__.at400Hidden = tip.hidden || !tip.textContent.trim();
          }, 400);
        };
        // Window capture runs before document-capture controller handler so t0 precedes the 500ms timer start.
        window.addEventListener('pointerover', onOver, true);
        const mo = new MutationObserver(function () {
          const t = window.__KL78_TIP_TIMING__;
          if (t.overAt && !t.shownAt && !tip.hidden && tip.textContent.trim()) {
            t.shownAt = performance.now();
            mo.disconnect();
          }
        });
        mo.observe(tip, { attributes: true, childList: true, characterData: true, subtree: true });
        window.__KL78_TIP_MO__ = mo;
        return true;
      })()`)
      const center = await evaluate(`(() => {
        const el = ${anchorExpr};
        el.scrollIntoView({ block: 'center', inline: 'center' });
        const r = el.getBoundingClientRect();
        return { x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2) };
      })()`)
      const startedMs = Date.now()
      await cdp.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: center.x, y: center.y })
      const deadline = Date.now() + 2500
      while (Date.now() < deadline) {
        const t = await evaluate('window.__KL78_TIP_TIMING__')
        if (t && t.shownAt > 0 && Date.now() - startedMs > 650) break
        await delay(50)
      }
      const snap = await evaluate(`(() => {
        const t = window.__KL78_TIP_TIMING__;
        const tip = document.getElementById('kl-tooltip');
        const dlg = ${inDialogExpr || 'null'};
        const cs = getComputedStyle(tip);
        return {
          overAt: t.overAt, shownAt: t.shownAt, at400Hidden: t.at400Hidden,
          dt: t.shownAt ? t.shownAt - t.overAt : -1,
          hidden: tip.hidden, text: tip.textContent, bg: cs.backgroundColor, color: cs.color,
          parentIsDialog: dlg ? tip.parentElement === dlg : tip.parentElement === document.body,
          closestDialogOk: dlg ? tip.closest('dialog[open]') === dlg : tip.closest('dialog[open]') === null,
          dialogOpen: dlg ? !!dlg.open : true,
        };
      })()`)
      const bgParts = (String(snap.bg).match(/[\d.]+/g) || []).map(Number)
      const darkBg = bgParts.length >= 3 && bgParts[0] <= 40 && bgParts[1] <= 40 && bgParts[2] <= 40 && (bgParts.length < 4 || bgParts[3] >= 0.7)
      record(
        snap.overAt > 0 && snap.at400Hidden === true && snap.dt >= 499 && snap.dt < 2000,
        `${label}: still hidden at ~400ms, appears at >=500ms`,
        `at400Hidden=${snap.at400Hidden}, delay=${snap.dt.toFixed(1)}ms`,
      )
      record(
        !snap.hidden && snap.text === expectedText && darkBg && snap.color === 'rgb(255, 255, 255)' &&
          snap.parentIsDialog && snap.closestDialogOk && snap.dialogOpen,
        `${label}: tooltip style and mount point${inDialogExpr ? ' inside current dialog[open]' : ' in body'} correct`,
        JSON.stringify({ text: snap.text, bg: snap.bg, color: snap.color, parentIsDialog: snap.parentIsDialog, closestDialogOk: snap.closestDialogOk }),
      )
      await moveMouseToLogo()
      await until(`${label}: tooltip hidden after pointer leave`, `document.getElementById('kl-tooltip').hidden`, 3000)
      record(true, `${label}: tooltip closes on pointer leave`)
    }

    const screenshot = async (name, clip = null) => {
      if (!evidenceDir) return
      try {
        const params = { format: 'png' }
        if (clip && clip.width > 0 && clip.height > 0) {
          params.clip = {
            x: Math.max(0, Math.round(clip.x)),
            y: Math.max(0, Math.round(clip.y)),
            width: Math.min(Math.round(clip.width), 1440 - Math.max(0, Math.round(clip.x))),
            height: Math.min(Math.round(clip.height), 960 - Math.max(0, Math.round(clip.y))),
            scale: clip.scale || 2,
          }
        }
        const shot = await cdp.send('Page.captureScreenshot', params)
        const file = join(evidenceDir, name + '.png')
        writeFileSync(file, Buffer.from(shot.data, 'base64'))
        console.log(`screenshot - ${file}`)
      } catch (e) {
        console.log(`screenshot failed (non-fatal): ${e.message}`)
      }
    }

    const screenshotRegion = async (expr, name, pad = 12) => {
      if (!evidenceDir) return
      const trimmed = expr.trim()
      const targetExpr = trimmed.startsWith('document.') || trimmed.startsWith('Array.') || trimmed.startsWith('(') || trimmed.startsWith('[')
        ? trimmed
        : `document.querySelector(${JSON.stringify(trimmed)})`
      const rect = await evaluate(`(() => {
        const el = ${targetExpr};
        if (!el) return null;
        const r = el.getBoundingClientRect();
        return { x: r.left - ${pad}, y: r.top - ${pad}, width: r.width + ${pad * 2}, height: r.height + ${pad * 2} };
      })()`)
      await screenshot(name, rect || undefined)
    }
    // Capture the calendar sidebar together with the month view (the month view
    // alone excludes the left CalendarSidebar in the screenshot).
    const screenshotCalendarWithSidebar = async (name, pad = 8) => {
      if (!evidenceDir) return
      const rect = await evaluate(`(() => {
        const sidebar = document.querySelector('#sidebar.calendar-sidebar');
        const month = document.querySelector('.month-view');
        if (!sidebar || !month) return null;
        const a = sidebar.getBoundingClientRect();
        const b = month.getBoundingClientRect();
        const left = Math.min(a.left, b.left);
        const top = Math.min(a.top, b.top);
        const right = Math.max(a.right, b.right);
        const bottom = Math.max(a.bottom, b.bottom);
        return { x: left - ${pad}, y: top - ${pad}, width: right - left + ${pad * 2}, height: bottom - top + ${pad * 2},
          sidebarLeft: a.left, sidebarRight: a.right, monthLeft: b.left };
      })()`)
      record(!!rect && rect.sidebarRight <= rect.monthLeft + 1,
        `${name}: screenshot region contains left CalendarSidebar and month view`,
        rect ? JSON.stringify({ x: Math.round(rect.x), y: Math.round(rect.y), width: Math.round(rect.width), height: Math.round(rect.height), sidebarRight: Math.round(rect.sidebarRight), monthLeft: Math.round(rect.monthLeft) }) : 'missing sidebar/month')
      await screenshot(name, rect || undefined)
    }

    const navigate = async url => {
      await cdp.send('Page.navigate', { url })
    }

    // ------------------------------------------------------------------
    // 1. Launch with token fragment (same format as LocalWebServer::launchUrl).
    // ------------------------------------------------------------------
    await navigate(`${server.origin}/#token=${FIXED_TOKEN}`)
    await until('root #app mounted with task list rows', `!!document.querySelector('.workspace') && !!document.querySelector('#view-name') && document.querySelectorAll('.task-row').length >= 1`)
    await pollNode(() => server.apiLog.some(entry => entry.path === '/api/v1/view-preferences' && entry.method === 'GET'))
    record(server.state.viewPreferences.all.mode === 'timeline' &&
      !server.apiLog.some(entry => entry.path === '/api/v1/view-preferences' && entry.method === 'PUT'),
    'A legacy timeline preference opens list without rewriting the stored mode')

    const ua = await evaluate('navigator.userAgent')
    const uaMajor = Number(/Chrome\/(\d+)/.exec(ua)?.[1] || 0)
    record(uaMajor === 78, `navigator.userAgent reports Chrome 78`, ua)

    // Confirm genuine engine capabilities of Chrome 78 (not UA spoofing).
    const engineProbes = await evaluate(`({
      flexGapWorks: (function() {
        var d = document.createElement('div');
        d.style.cssText = 'display:flex;gap:20px;position:absolute;visibility:hidden';
        var a = document.createElement('span'); a.textContent = 'a';
        var b = document.createElement('span'); b.textContent = 'b';
        d.appendChild(a); d.appendChild(b); document.body.appendChild(d);
        var dx = b.getBoundingClientRect().left - a.getBoundingClientRect().right;
        d.parentNode.removeChild(d);
        return dx >= 10;
      })(),
      supportsObjectHasOwn: typeof Object.hasOwn === 'function',
      supportsReplaceAll: typeof ''.replaceAll === 'function',
      supportsArrayAt: typeof [].at === 'function',
      supportsPromiseAny: typeof Promise.any === 'function',
      supportsObjectFromEntries: typeof Object.fromEntries === 'function',
    })`)
    record(engineProbes.flexGapWorks === false, 'Engine genuinely Chrome 78: flex `gap` has no effect (modern Chrome would space items)')
    const polyfillBehavior = await evaluate(`(async () => {
      return {
        at: [10, 20, 30].at(-1) === 30,
        replaceAll: 'ab12ab'.replaceAll('ab', 'X') === 'X12X',
        hasOwn: Object.hasOwn({ a: 1 }, 'a') === true && Object.hasOwn({ a: 1 }, 'toString') === false,
        fromEntries: Object.fromEntries([['k', 7]]).k === 7,
        promiseAny: (await Promise.any([Promise.reject(new Error('x')), Promise.resolve('ok')])) === 'ok',
      };
    })()`)
    record(
      polyfillBehavior.at && polyfillBehavior.replaceAll && polyfillBehavior.hasOwn && polyfillBehavior.fromEntries && polyfillBehavior.promiseAny,
      'core-js polyfills behaviorally correct in Chrome 78 (Array.at, replaceAll, Object.hasOwn, Object.fromEntries, Promise.any)',
    )

    // URL fragment stripped after readLaunch (token hygiene).
    record(await evaluate('location.hash === ""'), 'token fragment removed from address bar by readLaunch')

    // ------------------------------------------------------------------
    // 2. Rail / sidebar navigation icons, tooltip timing & top-layer mount.
    // ------------------------------------------------------------------
    const navIconCheck = await evaluate(`(() => {
      const nav = document.querySelector('#sidebar .nav-scroll');
      const items = Array.from(nav.querySelectorAll('button.nav-item')).filter(function (el) {
        return !!el.querySelector('svg.icon') && !!el.querySelector('span');
      });
      const rows = items.map(function (el) {
        const icon = el.querySelector('svg.icon');
        const span = el.querySelector('span');
        const use = icon.querySelector('use');
        const iconRect = icon.getBoundingClientRect();
        const useRect = use ? use.getBoundingClientRect() : null;
        return {
          label: (span.textContent || '').trim(),
          color: getComputedStyle(icon).color,
          gap: span.getBoundingClientRect().left - iconRect.right,
          labelLeft: span.getBoundingClientRect().left,
          iconWidth: iconRect.width,
          glyphWidth: useRect ? useRect.width : 0,
          glyphTransform: use ? (use.getAttribute('transform') || '') : '',
          marginRight: parseFloat(getComputedStyle(icon).marginRight || '0'),
        };
      });
      const railLabels = Array.from(document.querySelectorAll('nav.rail button')).map(function (b) { return b.getAttribute('aria-label') || ''; });
      const titleCount = document.querySelectorAll('[title]').length;
      return {
        count: rows.length, rows, railLabels, titleCount,
        sidebarEmoji: document.querySelectorAll('#sidebar .emoji-glyph').length,
      };
    })()`)
    record(
      navIconCheck.railLabels.length >= 4 && !navIconCheck.railLabels.includes('笔记') &&
        !(await evaluate(`Array.from(document.querySelectorAll('nav.rail button')).map(b => b.textContent || '').join('|').indexOf('笔记') !== -1`)),
      'Main rail has no 笔记 button',
      `rail labels=${navIconCheck.railLabels.join(',')}`,
    )
    record(navIconCheck.titleCount === 0, 'Zero native [title] attributes in the document', `count=${navIconCheck.titleCount}`)
    const badNavIcons = navIconCheck.rows.filter(r => r.color !== 'rgb(25, 25, 25)')
    record(
      navIconCheck.count >= 8 && badNavIcons.length === 0,
      'Sidebar navigation icons are rgb(25, 25, 25)',
      `checked=${navIconCheck.count}` + (badNavIcons.length ? ` mismatches=${JSON.stringify(badNavIcons)}` : ''),
    )
    const badNavGaps = navIconCheck.rows.filter(r => Math.abs(r.gap - 6) > 0.5 || Math.abs(r.marginRight - 6) > 0.5)
    record(
      badNavGaps.length === 0,
      'Sidebar navigation icon-to-text spacing is 6px',
      `checked=${navIconCheck.rows.length}` + (badNavGaps.length ? ` mismatches=${JSON.stringify(badNavGaps)}` : ''),
    )
    const desktopNav = navIconCheck.rows.find(r => r.label === '已贴桌面')
    const smartRef = navIconCheck.rows.find(r => r.label === '已置顶')
    record(
      !!desktopNav && !!smartRef && desktopNav.iconWidth === 20 &&
        Math.abs(desktopNav.glyphWidth - smartRef.glyphWidth) < 0.5 &&
        desktopNav.glyphTransform === 'translate(1 1) scale(0.9)' &&
        Math.abs(desktopNav.labelLeft - smartRef.labelLeft) < 0.5 &&
        navIconCheck.rows.filter(r => r.label !== '已贴桌面').every(r => !r.glyphTransform),
      '已贴桌面 glyph is optically scaled inside the shared 20px box without shifting labels',
      JSON.stringify({ desktop: desktopNav, reference: smartRef }),
    )

    // Settings button hover via real mouse (CDP Input.dispatchMouseEvent).
    await checkHoverTooltip({
      anchorExpr: `document.querySelector('nav.rail .settings-button')`,
      expectedText: '设置',
      label: 'Rail 设置 button',
    })

    // Lists navigation (custom list + smart scope).
    await clickByText('#sidebar .nav-item', '门禁工作清单', 'Sidebar custom list click')
    await until('work list heading and rows', `document.querySelector('#view-name') && document.querySelector('#view-name').textContent === '门禁工作清单' && document.querySelectorAll('.task-row').length === 2`)
    record(true, 'List scope filters tasks to 2 rows in 门禁工作清单')

    await clickByText('#sidebar .nav-item', '今天', 'Sidebar smart scope 今天 click')
    await until('today view heading', `document.querySelector('#view-name') && document.querySelector('#view-name').textContent === '今天'`)
    record(true, 'Smart scope 今天 renders')

    // Existing ListDialog open / ColorField custom picker / close flow.
    await realClick(`document.querySelector('button[aria-label="新建清单"]')`, 'Open 新建清单 dialog button')
    await until('new list dialog visible with #list-title', `!!document.querySelector('dialog[open] #list-title') && document.querySelector('dialog[open] #list-title').textContent.trim() === '新建清单'`)
    record(true, 'ListDialog modal opens and mounts EmojiField + ColorField controls')
    await realClick(`document.querySelector('dialog[open] .color-field button.swatch.custom-entry')`, 'Open ColorField custom color picker dialog')
    await delay(250)
    record(await evaluate(`!!document.querySelector('dialog.color-picker[open]')`), 'ColorField custom color picker dialog opens')
    const styledSwatchCount = await evaluate(`Array.from(document.querySelectorAll('dialog.color-picker[open] .dot')).filter(function (el) { return !!el.getAttribute('style'); }).length`)
    record(styledSwatchCount > 0, 'ColorField dynamic CSSOM :style bindings apply under strict style-src CSP', `styled dots=${styledSwatchCount}`)
    await dispatchKey('Escape', 'Escape', 27)
    await delay(200)
    await until('ColorField picker closed after Escape', `!document.querySelector('dialog.color-picker[open]')`)
    await realClick(`Array.from(document.querySelectorAll('dialog[open] footer button')).find(b => (b.textContent || '').trim() === '取消')`, 'Close ListDialog via 取消 button')
    await until('new list dialog closed', `!document.querySelector('dialog[open]')`)

    // ------------------------------------------------------------------
    // 2b. FolderDialog + ListDialog colored emoji via EmojiField.
    // ------------------------------------------------------------------
    const folderName = '门禁彩色文件夹'
    const listName = '门禁彩色清单'

    await realClick(`document.querySelector('button[aria-label="新建文件夹"]')`, 'Open 新建文件夹 dialog via real click')
    await until('FolderDialog visible with #folder-title', `!!document.querySelector('dialog[open] #folder-title') && document.querySelector('dialog[open] #folder-title').textContent.trim() === '新建文件夹'`)
    const folderDlgExpr = `document.getElementById('folder-title').closest('dialog')`
    const folderInputExpr = `${folderDlgExpr}.querySelector('input[type="text"]')`
    await typeRealText(folderInputExpr, folderName, 'Type synthetic folder name into FolderDialog')

    // Hover .emoji-trigger inside FolderDialog: #kl-tooltip must move into FolderDialog (top layer).
    await checkHoverTooltip({
      anchorExpr: `${folderDlgExpr}.querySelector('.emoji-trigger')`,
      expectedText: '文件夹图标',
      inDialogExpr: folderDlgExpr,
      label: 'FolderDialog .emoji-trigger',
    })

    await realClick(`${folderDlgExpr}.querySelector('.emoji-trigger')`, 'Open EmojiField picker from FolderDialog')
    await until('EmojiField picker dialog visible on top', `!!document.querySelector('dialog.emoji-picker[open]')`)
    const pickerDlgExpr = `document.querySelector('dialog.emoji-picker[open]')`
    record(
      await evaluate(`(() => {
        const d = ${pickerDlgExpr};
        return d.parentElement === document.body && d.open && !!${folderDlgExpr}.open;
      })()`),
      'EmojiField picker opens as modal dialog[open] above FolderDialog',
    )
    const cellExpr = `${pickerDlgExpr}.querySelector('.emoji-cell[aria-label="文件盒（常用）"]')`
    record(
      await evaluate(`!!(${cellExpr}) && (${cellExpr}).querySelector('use') && (${cellExpr}).querySelector('use').getAttribute('href') === '#tw-1f5c2'`),
      'EmojiField 常用 group renders 文件盒（常用） backed by SVG symbol #tw-1f5c2',
    )
    await checkHoverTooltip({
      anchorExpr: cellExpr,
      expectedText: '文件盒（常用）',
      inDialogExpr: pickerDlgExpr,
      label: 'EmojiField 文件盒 cell',
    })
    await realClick(cellExpr, 'Pick 文件盒（常用） emoji cell')
    await until('EmojiField picker closed and folder trigger shows 文件盒', `!document.querySelector('dialog.emoji-picker[open]') && ${folderDlgExpr}.querySelector('.emoji-trigger .emoji-trigger-text').textContent.trim() === '文件盒（常用）'`)
    record(
      await evaluate(`(() => {
        const use = ${folderDlgExpr}.querySelector('.emoji-trigger svg.emoji-glyph use');
        const href = use && use.getAttribute('href');
        return href === '#tw-1f5c2';
      })()`),
      'FolderDialog EmojiField trigger shows colored #tw-1f5c2 SVG glyph (not system emoji text)',
    )
    await realClick(`${folderDlgExpr}.querySelector('footer button.primary')`, 'Save FolderDialog via 保存 button')
    await until('FolderDialog closed after save', `!${folderDlgExpr}.open`)
    const savedFolder = server.state.folders.find(f => f.name === folderName)
    record(
      !!savedFolder && savedFolder.icon === '🗂' && server.apiLog.some(e => e.method === 'POST' && e.path === '/api/v1/folders' && e.body && e.body.name === folderName && e.body.icon === '🗂'),
      'Synthetic service received POST /folders and persisted folder icon 🗂',
      savedFolder ? `id=${savedFolder.id}, icon=${savedFolder.icon}` : 'folder not found',
    )
    const folderSidebarIcon = await evaluate(`(() => {
      const el = Array.from(document.querySelectorAll('#sidebar .folder-open')).find(f => (f.textContent || '').indexOf(${JSON.stringify(folderName)}) !== -1);
      if (!el) return null;
      const svg = el.querySelector('svg.emoji-glyph');
      const use = svg && svg.querySelector('use');
      const box = svg ? svg.getBBox() : null;
      return { href: use && use.getAttribute('href'), text: svg ? (svg.textContent || '').trim() : '', w: box ? box.width : 0, h: box ? box.height : 0 };
    })()`)
    record(
      !!folderSidebarIcon && folderSidebarIcon.href === '#tw-1f5c2' && folderSidebarIcon.w > 0 && folderSidebarIcon.h > 0 && folderSidebarIcon.text === '',
      'Sidebar folder item renders #tw-1f5c2 with non-empty getBBox and no emoji-font text',
      JSON.stringify(folderSidebarIcon),
    )

    // Create a new list with built-in emoji, color, and folder selection.
    await realClick(`document.querySelector('button[aria-label="新建清单"]')`, 'Open 新建清单 dialog for emoji list')
    await until('New ListDialog reopened', `!!document.querySelector('dialog[open] #list-title') && document.querySelector('dialog[open] #list-title').textContent.trim() === '新建清单'`)
    const listDlgExpr = `document.getElementById('list-title').closest('dialog')`
    await typeRealText(`${listDlgExpr}.querySelector('form input[type="text"]')`, listName, 'Type synthetic list name into ListDialog')
    const selectedFolderInDialog = await evaluate(`(() => {
      const sel = ${listDlgExpr}.querySelector('form select');
      sel.value = ${JSON.stringify(savedFolder.id)};
      sel.dispatchEvent(new Event('change', { bubbles: true }));
      return sel.value;
    })()`)
    record(selectedFolderInDialog === savedFolder.id, 'ListDialog folder <select> targets newly created folder')
    await realClick(`${listDlgExpr}.querySelector('.emoji-trigger')`, 'Open EmojiField picker from ListDialog')
    await until('ListDialog EmojiField picker open', `!!document.querySelector('dialog.emoji-picker[open]')`)
    const listEmojiCell = `document.querySelector('dialog.emoji-picker[open] .emoji-cell[aria-label="文件夹（常用）"]')`
    record(
      await evaluate(`!!(${listEmojiCell}) && (${listEmojiCell}).querySelector('use').getAttribute('href') === '#tw-1f4c1'`),
      'ListDialog EmojiField offers built-in 文件夹（常用） (#tw-1f4c1)',
    )
    await realClick(listEmojiCell, 'Pick 文件夹（常用） emoji for new list')
    await until('ListDialog emoji picker closed', `!document.querySelector('dialog.emoji-picker[open]')`)
    await realClick(`${listDlgExpr}.querySelector('.color-field .swatch[aria-label="红色 #FF6161"]')`, 'Pick 红色 #FF6161 for new list')
    await realClick(`${listDlgExpr}.querySelector('footer button.primary')`, 'Submit new list via 新建 button')
    await until('New ListDialog closed after save', `!${listDlgExpr}.open`)
    const savedList = server.state.lists.find(l => l.name === listName)
    record(
      !!savedList && savedList.icon === '📁' && savedList.color === '#FF6161' && savedList.folderId === savedFolder.id &&
        server.apiLog.some(e => e.method === 'POST' && e.path === '/api/v1/lists' && e.body && e.body.name === listName && e.body.icon === '📁' && e.body.color === '#FF6161' && e.body.folderId === savedFolder.id),
      'POST /lists persisted icon, color and folderId from ListDialog',
      savedList ? `icon=${savedList.icon}, color=${savedList.color}, folderId=${savedList.folderId}` : 'list missing',
    )
    const listSidebarIcon = await evaluate(`(() => {
      const el = Array.from(document.querySelectorAll('#sidebar button.nav-item')).find(b => (b.textContent || '').indexOf(${JSON.stringify(listName)}) !== -1);
      if (!el) return null;
      const svg = el.querySelector('svg.emoji-glyph');
      const use = svg && svg.querySelector('use');
      const box = svg ? svg.getBBox() : null;
      const dot = el.querySelector('svg.list-color circle');
      return { href: use && use.getAttribute('href'), text: svg ? (svg.textContent || '').trim() : '', w: box ? box.width : 0, h: box ? box.height : 0, dotFill: dot ? dot.getAttribute('fill') : null };
    })()`)
    record(
      !!listSidebarIcon && listSidebarIcon.href === '#tw-1f4c1' && listSidebarIcon.w > 0 && listSidebarIcon.h > 0 &&
        listSidebarIcon.text === '' && listSidebarIcon.dotFill === '#FF6161',
      'Sidebar list item renders emoji <use href="#tw-1f4c1"> with non-empty getBBox and color dot',
      JSON.stringify(listSidebarIcon),
    )

    const folderRowExpr = `Array.from(document.querySelectorAll('#sidebar .folder-item')).find(e => (e.textContent || '').indexOf(${JSON.stringify(folderName)}) !== -1)`
    await realClick(`${folderRowExpr}.querySelector('.folder-disclosure')`, 'Folder disclosure independently collapses member lists')
    await until('Folder disclosure hides member lists without changing scope', `Array.from(document.querySelectorAll('#sidebar .folder-list')).filter(e => (e.textContent || '').indexOf(${JSON.stringify(listName)}) !== -1).every(e => e.offsetParent === null) && document.querySelector('#view-name').textContent.trim() === ${JSON.stringify(listName)}`)
    record(true, 'Folder disclosure only folds children and does not navigate')
    await realClick(`${folderRowExpr}.querySelector('.folder-open')`, 'Folder name opens aggregate scope')
    await until('Folder aggregate heading and selection render', `document.querySelector('#view-name') && document.querySelector('#view-name').textContent.trim() === ${JSON.stringify(folderName)} && ${folderRowExpr}.getAttribute('aria-current') === 'true'`)
    record(true, 'Folder name opens the aggregate folder scope with selected state')
    record(await evaluate(`document.querySelector('#quick-add') === null || document.querySelector('#quick-add').placeholder.indexOf(${JSON.stringify(listName)}) >= 0`),
      'Folder aggregate quick-add uses a member list rather than silently targeting inbox')
    await realClick(`${folderRowExpr}.querySelector('.folder-disclosure')`, 'Restore folder member expansion after aggregate check')

    // All 306 twemoji sprite symbols must produce non-empty geometry through a
    // fresh <svg><use> (proves rendering never depends on system emoji fonts).
    const spriteCheck = await evaluate(`(() => {
      const sprite = document.getElementById('kl-emoji-sprite');
      if (!sprite) return { symbols: 0, bad: ['missing #kl-emoji-sprite'] };
      const symbols = Array.from(sprite.querySelectorAll('symbol'));
      const svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
      svg.setAttribute('width', '36');
      svg.setAttribute('height', '36');
      svg.style.cssText = 'position:absolute;left:-9999px;top:0;width:36px;height:36px';
      document.body.appendChild(svg);
      const use = document.createElementNS('http://www.w3.org/2000/svg', 'use');
      svg.appendChild(use);
      const bad = [];
      for (const sym of symbols) {
        use.setAttribute('href', '#' + sym.id);
        const b = use.getBBox();
        if (!(b.width > 0 && b.height > 0)) bad.push(sym.id + '=' + b.width + 'x' + b.height);
      }
      document.body.removeChild(svg);
      const targetSym = document.getElementById('tw-1f5c2');
      const fills = targetSym ? Array.from(new Set(Array.from(targetSym.querySelectorAll('[fill]')).map(el => (el.getAttribute('fill') || '').toLowerCase()).filter(f => f && f !== 'none'))) : [];
      const renderedColors = (function () {
        if (!targetSym) return [];
        const probeSvg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
        probeSvg.setAttribute('width', '36'); probeSvg.setAttribute('height', '36');
        probeSvg.style.cssText = 'position:absolute;left:-9999px;top:0';
        probeSvg.appendChild(targetSym.cloneNode(true));
        document.body.appendChild(probeSvg);
        const cs = Array.from(probeSvg.querySelectorAll('[fill]')).map(el => getComputedStyle(el).fill).filter(Boolean);
        document.body.removeChild(probeSvg);
        return Array.from(new Set(cs));
      })();
      return { symbols: symbols.length, bad, fills, renderedColors };
    })()`)
    record(
      spriteCheck.symbols === 306 && spriteCheck.bad.length === 0,
      'All 306 emoji sprite symbols render non-empty getBBox via temporary <svg><use>',
      `symbols=${spriteCheck.symbols}, bad=${spriteCheck.bad.slice(0, 5).join(',')}`,
    )
    record(
      spriteCheck.fills.length >= 3 && new Set(spriteCheck.renderedColors).size >= 3,
      'File-box symbol #tw-1f5c2 has multiple distinct SVG fills (vector sprite, not font glyph)',
      `fills=${spriteCheck.fills.join(',')}`,
    )

    // ------------------------------------------------------------------
    // 2c. Work list color #4CA1FF -> real .task-row::before 3px rgb(76,161,255).
    // ------------------------------------------------------------------
    await realClick(`Array.from(document.querySelectorAll('#sidebar button.nav-item')).find(e => (e.textContent || '').indexOf('门禁工作清单') !== -1)`, 'Navigate to 门禁工作清单 for color check')
    await until('work list visible for color check', `document.querySelector('#view-name') && document.querySelector('#view-name').textContent === '门禁工作清单'`)
    await realClick(`document.querySelector('.task-header summary[aria-label="清单选项"]')`, 'Open 清单选项 menu')
    await delay(150)
    await realClick(`Array.from(document.querySelectorAll('.task-header details.menu[open] .popup button')).find(b => (b.textContent || '').indexOf('编辑清单') !== -1)`, 'Click 编辑清单 in 清单选项')
    await until('Edit ListDialog open for work', `!!document.querySelector('dialog[open] #list-title') && document.querySelector('dialog[open] #list-title').textContent.trim() === '编辑清单'`)
    const editListDlgExpr = `document.getElementById('list-title').closest('dialog')`
    record(await evaluate(`!!document.querySelector('.list-preview[aria-label="清单预览"] .list-preview-name') && document.querySelector('.list-preview-name').textContent.trim() === '门禁工作清单'`),
      'Edit ListDialog shows live icon+title preview')
    const listPatchBeforePreview = server.apiLog.filter(e => e.method === 'PATCH' && e.path === '/api/v1/lists/work').length
    const setPreviewListName = value => evaluate(`(() => {
      const el = ${editListDlgExpr}.querySelector('form input[type="text"]');
      el.focus(); el.value = ${JSON.stringify(value)};
      el.dispatchEvent(new Event('input', { bubbles: true }));
      el.dispatchEvent(new Event('change', { bubbles: true }));
      return el.value;
    })()`)
    await setPreviewListName('门禁工作清单-预览')
    record(await evaluate(`document.querySelector('.list-preview-name').textContent.trim() === '门禁工作清单-预览'`) &&
      server.apiLog.filter(e => e.method === 'PATCH' && e.path === '/api/v1/lists/work').length === listPatchBeforePreview,
      'List preview updates from draft without saving early')
    await setPreviewListName('门禁工作清单')
    await realClick(`${editListDlgExpr}.querySelector('.color-field .swatch[aria-label="蓝色 #4CA1FF"]')`, 'Choose work list color 蓝色 #4CA1FF')
    await realClick(`${editListDlgExpr}.querySelector('footer button.primary')`, 'Save work list color')
    await until('Edit ListDialog closed after color save', `!${editListDlgExpr}.open`)
    await until('work task rows updated with #4CA1FF CSS var', `Array.from(document.querySelectorAll('.task-row')).length >= 2 && Array.from(document.querySelectorAll('.task-row')).every(r => r.style.getPropertyValue('--task-list-color') === '#4CA1FF')`)
    const rowBefore = await evaluate(`Array.from(document.querySelectorAll('.task-row')).map(function (r) { const cs = getComputedStyle(r, '::before'); return { width: cs.width, bg: cs.backgroundColor }; })`)
    record(
      server.state.lists.find(l => l.id === 'work').color === '#4CA1FF' &&
        rowBefore.length >= 2 && rowBefore.every(b => b.width === '3px' && b.bg === 'rgb(76, 161, 255)'),
      'Work list #4CA1FF yields real task row ::before 3px / rgb(76, 161, 255)',
      JSON.stringify(rowBefore),
    )

    // ------------------------------------------------------------------
    // 2d. Quick add: no "新建类型" selector, real typing creates kind='task'.
    // ------------------------------------------------------------------
    await clickByText('#sidebar .nav-item', '所有', 'Navigate to 所有 before quick add')
    await until('所有 view active for quick add', `document.querySelector('#view-name') && document.querySelector('#view-name').textContent === '所有'`)
    const kindSelectors = await evaluate(`(() => {
      const form = document.getElementById('quick-add').closest('form');
      const allSelects = Array.from(document.querySelectorAll('.tasks select')).map(s => s.getAttribute('aria-label') || s.className || s.id);
      return {
        formSelects: form ? form.querySelectorAll('select').length : -1,
        formHtmlHasKindLabel: form ? (form.innerHTML.indexOf('新建类型') !== -1 || form.textContent.indexOf('新建类型') !== -1) : true,
        kindSelectPresent: !!document.querySelector('.tasks select[aria-label*="类型"], .tasks select[aria-label*="类型选择"], .tasks select[name="kind"]'),
        allSelects,
      };
    })()`)
    record(
      kindSelectors.formSelects === 0 && !kindSelectors.formHtmlHasKindLabel && !kindSelectors.kindSelectPresent,
      'Quick-add area has no "新建类型" kind selector',
      JSON.stringify(kindSelectors),
    )
    const blankQuickWrites = server.apiLog.filter(e => e.method !== 'GET').length
    const blankQuickTasks = server.state.tasks.length
    await realClick(`document.getElementById('quick-add')`, 'Focus an entirely blank quick-add draft')
    await clickByText('#sidebar .nav-item', '今天', 'Leave an entirely blank quick-add draft')
    await until('Blank quick-add allows 今天 navigation', `document.querySelector('#view-name') && document.querySelector('#view-name').textContent.trim() === '今天'`)
    await clickByText('#sidebar .nav-item', '所有', 'Return to 所有 after blank quick-add navigation')
    await until('所有 restored after blank quick-add navigation', `document.querySelector('#view-name') && document.querySelector('#view-name').textContent === '所有'`)
    record(server.state.tasks.length === blankQuickTasks && server.apiLog.filter(e => e.method !== 'GET').length === blankQuickWrites &&
      !(await evaluate(`!!document.querySelector('.draft-alert')`)),
      'Entirely blank quick-add is discarded locally without blocking navigation or writing a task')

    const quickTitle = '门禁快添默认任务'
    await realClick(`document.getElementById('quick-add')`, 'Focus #quick-add via real mouse click')
    await until('#quick-add focused', `document.activeElement && document.activeElement.id === 'quick-add'`)
    await cdp.send('Input.insertText', { text: quickTitle })
    record(await evaluate(`document.getElementById('quick-add').value`) === quickTitle, 'Real Input.insertText types into #quick-add')
    const preQuickPostCount = server.apiLog.filter(e => e.method === 'POST' && e.path === '/api/v1/tasks').length
    await pressEnterReal()
    await until('quick-add POST completes and input clears', `document.getElementById('quick-add').value === ''`)
    const newTaskPosts = server.apiLog.slice().filter(e => e.method === 'POST' && e.path === '/api/v1/tasks')
    const quickCreated = server.state.tasks.find(t => t.title === quickTitle)
    record(
      newTaskPosts.length === preQuickPostCount + 1 && !!quickCreated && quickCreated.kind === 'task' && quickCreated.title === quickTitle,
      'Quick-add Enter creates task with default kind="task"',
      quickCreated ? `id=${quickCreated.id}, kind=${quickCreated.kind}, bodyKeys=${JSON.stringify(Object.keys(newTaskPosts[newTaskPosts.length - 1].body || {}))}` : 'not created',
    )

    const attachmentTargetId = quickCreated.id
    const attachmentBaseRevision = quickCreated.revision
    await realClick(`Array.from(document.querySelectorAll('.task-row .task-title')).find(b => (b.textContent || '').trim() === ${JSON.stringify(quickTitle)})`, 'Open the new task for attachment drag and drop')
    await until('Attachment target detail opens', `document.querySelector('.detail .title-input') && document.querySelector('.detail .title-input').value === ${JSON.stringify(quickTitle)}`)
    record(await evaluate(`!!document.querySelector('.attachments input[type="file"][multiple]')`),
      'Detail exposes a multiple-file attachment picker as an accessible alternative to drag and drop')
    const dragReady = await evaluate(`(() => {
      var transfer = new DataTransfer();
      transfer.items.add(new File([new Uint8Array([0x50, 0x4b, 0x03, 0x04, 0, 13, 10])], '季度报表.xlsx'));
      transfer.items.add(new File([new Uint8Array([0x50, 0x4b, 0x03, 0x04, 1, 2, 3])], '原始压缩包.zip'));
      window.__gateAttachmentTransfer = transfer;
      var init = { bubbles: true, cancelable: true, dataTransfer: transfer };
      var workspace = document.querySelector('.workspace');
      workspace.dispatchEvent(new DragEvent('dragenter', init));
      workspace.dispatchEvent(new DragEvent('dragover', init));
      return { files: transfer.files.length, hint: !!document.querySelector('.file-drop-hint') };
    })()`)
    await until('File drop hint renders after the Vue update', `!!document.querySelector('.file-drop-hint')`)
    record(dragReady.files === 2 && await evaluate(`!!document.querySelector('.file-drop-hint')`),
      'Two operating-system-style File objects activate the current-task drop target in Chrome 78', JSON.stringify(dragReady))
    await screenshotRegion('.file-drop-hint', 'attachment-drop-target', 12)
    await evaluate(`(() => {
      var workspace = document.querySelector('.workspace');
      workspace.dispatchEvent(new DragEvent('drop', { bubbles: true, cancelable: true, dataTransfer: window.__gateAttachmentTransfer }));
      window.__gateAttachmentTransfer = null;
      return true;
    })()`)
    await until('Two dropped files render in the detail attachment list', `document.querySelectorAll('.detail .attachment-open').length === 2`)
    const attachmentUploads = server.apiLog.filter(e => e.method === 'POST' && e.path === `/api/v1/tasks/${attachmentTargetId}/attachments`)
    const attachmentState = server.state.tasks.find(t => t.id === attachmentTargetId)
    record(attachmentUploads.length === 2 && attachmentUploads[0].uploadName === '季度报表.xlsx' &&
      attachmentUploads[0].body.binaryHex === '504b0304000d0a' && attachmentUploads[1].uploadName === '原始压缩包.zip' &&
      attachmentUploads[0].uploadRevision === attachmentBaseRevision &&
      attachmentUploads[1].uploadRevision === String(Number(attachmentBaseRevision) + 1) &&
      attachmentState.attachments.length === 2 &&
      attachmentState.attachments[0].mime === 'application/vnd.openxmlformats-officedocument.spreadsheetml.sheet' &&
      attachmentState.attachments[1].mime === 'application/zip' && attachmentState.revision === String(Number(attachmentBaseRevision) + 2),
      'File drop preserves binary bytes and Unicode names, keeps OOXML distinct from ZIP and advances revision per upload',
      JSON.stringify({ uploads: attachmentUploads, attachments: attachmentState.attachments }))
    record(await evaluate(`document.querySelector('.detail .title-input').value === ${JSON.stringify(quickTitle)} && !document.querySelector('.draft-alert')`),
      'Attachment responses do not clear the open detail or create a false draft conflict')
    await screenshotRegion('.detail .attachments', 'attachments-detail', 10)
    const attachmentIconHrefs = await evaluate(`Array.from(document.querySelectorAll('.detail .attachment-open svg.icon use')).map(use => use.getAttribute('href'))`)
    record(attachmentIconHrefs.includes('#kl-document') && attachmentIconHrefs.includes('#kl-zip'),
      'Attachment rows use native type-specific document and archive icons instead of one generic paperclip',
      JSON.stringify(attachmentIconHrefs))
    const firstAttachmentId = attachmentState.attachments[0].id
    await realClick(`document.querySelector('.detail .attachment-open[aria-label="打开附件：季度报表.xlsx"]')`, 'Open XLSX through the controlled native-open API')
    await pollNode(() => server.apiLog.some(e => e.method === 'POST' && e.path === `/api/v1/tasks/${attachmentTargetId}/attachments/${firstAttachmentId}/open`), 5000)
    const attachmentOpen = server.apiLog.slice().reverse().find(e => e.path === `/api/v1/tasks/${attachmentTargetId}/attachments/${firstAttachmentId}/open`)
    record(!!attachmentOpen && attachmentOpen.body.revision === String(Number(attachmentBaseRevision) + 2) &&
      server.state.tasks.find(t => t.id === attachmentTargetId).revision === String(Number(attachmentBaseRevision) + 2),
      'System-open request carries attachment ownership and current revision without rewriting the task')
    await dispatchKey('Escape', 'Escape', 27)
    await until('Attachment detail closes cleanly', `!document.querySelector('.detail .title-input')`)

    const multiReminderTitle = '门禁-快添多提醒'
    await realClick(`document.getElementById('quick-add')`, 'Focus quick-add for multi-reminder schedule')
    await screenshotRegion('form.quick-field', 'quick-add-date', 8)
    await realClick(`document.querySelector('form .quick-schedule')`, 'Open quick schedule for multi-reminder selection')
    await until('Multi-reminder schedule opens', `!!document.querySelector('dialog.schedule-dialog[open]')`)
    await realClick(`document.querySelector('dialog.schedule-dialog[open] .date-shortcuts button[aria-label="今天"]')`, 'Choose today for multi-reminder schedule')
    await realClick(`Array.from(document.querySelectorAll('dialog.schedule-dialog[open] .date-entries > button')).find(b => (b.textContent || '').trim().startsWith('提醒'))`, 'Open multi-reminder subpage')
    await until('Multi-reminder presets render', `document.querySelectorAll('dialog.schedule-dialog[open] .reminder-presets button').length >= 2`)
    const presetExpr = `document.querySelectorAll('dialog.schedule-dialog[open] .reminder-presets button')`
    await realClick(`${presetExpr}[0]`, 'Select first reminder preset')
    await realClick(`${presetExpr}[1]`, 'Select second reminder preset')
    record(await evaluate(`Array.from(document.querySelectorAll('dialog.schedule-dialog[open] .reminder-presets button')).filter(b => b.getAttribute('aria-pressed') === 'true').length === 2`),
      'Reminder presets support multiple selected values')
    await screenshotRegion('dialog.schedule-dialog[open]', 'schedule-reminders', 10)
    await realClick(`document.querySelector('dialog.schedule-dialog[open] footer button.primary')`, 'Return from reminder subpage')
    await realClick(`document.querySelector('dialog.schedule-dialog[open] footer button.primary')`, 'Confirm quick schedule with two reminders')
    await until('Multi-reminder schedule closed', `!document.querySelector('dialog.schedule-dialog[open]')`)
    await realClick(`document.getElementById('quick-add')`, 'Focus quick-add title for two reminders')
    await cdp.send('Input.insertText', { text: multiReminderTitle })
    await pressEnterReal()
    const multiReminderTask = await pollNode(() => server.state.tasks.find(t => t.title === multiReminderTitle), 8000)
    const multiReminderPost = server.apiLog.slice().reverse().find(e => e.method === 'POST' && e.path === '/api/v1/tasks' && e.body && e.body.title === multiReminderTitle)
    record(!!multiReminderTask && multiReminderTask.reminders.length === 2 && !!multiReminderPost &&
      Array.isArray(multiReminderPost.body.reminders) && multiReminderPost.body.reminders.length === 2 &&
      multiReminderPost.body.reminderAtUtcMs === undefined,
      'Quick add creates two reminders in one POST with reminders array and no singular fallback',
      JSON.stringify(multiReminderPost && multiReminderPost.body))

    // Recurrence subpage exposes the expanded preset family; no 北京时间 label in the dialog.
    await realClick(`document.getElementById('quick-add')`, 'Focus quick-add for recurrence contract')
    await realClick(`document.querySelector('form .quick-schedule')`, 'Open quick schedule for recurrence contract')
    await until('Recurrence contract schedule opens', `!!document.querySelector('dialog.schedule-dialog[open]')`)
    await realClick(`Array.from(document.querySelectorAll('dialog.schedule-dialog[open] .date-entries > button')).find(b => (b.textContent || '').trim().startsWith('重复'))`, 'Open recurrence subpage')
    const repeatInfo = await evaluate(`(() => {
      const dlg = document.querySelector('dialog.schedule-dialog[open]');
      const labels = Array.from(dlg.querySelectorAll('.repeat-page > button'))
        .filter(b => b.offsetParent !== null).map(b => (b.textContent || '').trim());
      return { labels, hasBeijing: (dlg.textContent || '').includes('北京时间') };
    })()`)
    record(
      ['不重复', '每天', '每周', '每月', '每年', '每周工作日', '法定工作日', '法定节假日', '自定义'].every(l => repeatInfo.labels.includes(l)) &&
        repeatInfo.labels.some(l => l.includes('记忆法')) && !repeatInfo.hasBeijing,
      'Recurrence subpage exposes 每年/工作日/法定节假日/记忆法/自定义 and no 北京时间',
      JSON.stringify(repeatInfo),
    )
    await dispatchKey('Escape', 'Escape', 27)
    await until('Recurrence contract schedule closes', `!document.querySelector('dialog.schedule-dialog[open]')`)

    // ------------------------------------------------------------------
    // 3. Search flow: SearchPalette overlay first, then 完整搜索 full search.
    // ------------------------------------------------------------------
    await clickSelector('nav.rail button[aria-label="搜索"]', 'Rail 搜索 button click')
    await until('SearchPalette opens and focuses input', `!!document.querySelector('.search-palette input') && document.activeElement === document.querySelector('.search-palette input')`)
    record(
      await evaluate(`(() => { const d = document.querySelector('dialog.search-palette'); return !!d && d.open; })()`),
      'SearchPalette opens as modal overlay from rail and focuses combobox input',
    )

    const coverRect = await evaluate(`(() => {
      const root = document.querySelector('dialog.search-palette') || document.querySelector('.search-palette');
      const r = root.getBoundingClientRect();
      return { width: r.width, height: r.height };
    })()`)
    record(coverRect.width > 200 && coverRect.height > 100, 'SearchPalette box has non-zero layout size in Chrome 78', JSON.stringify(coverRect))

    const searchTabLabels = await evaluate(`Array.from(document.querySelectorAll('.search-palette .search-tabs [role="tab"]')).map(b => (b.textContent || '').trim())`)
    record(JSON.stringify(searchTabLabels) === JSON.stringify(['任务', '标签', '清单', '过滤器']),
      'SearchPalette exposes 任务/标签/清单/过滤器 tabs', JSON.stringify(searchTabLabels))
    record(await evaluate(`!!document.querySelector('.search-palette .palette-empty')`),
      'SearchPalette has an explicit empty state before typing')
    await clickByText('.search-palette .search-tabs [role="tab"]', '标签', 'Open SearchPalette 标签 tab')
    await until('SearchPalette tag choices render', `!!document.querySelector('.search-palette .palette-choice-list')`)
    record(true, 'SearchPalette 标签 tab renders real tag choices')
    await clickByText('.search-palette .search-tabs [role="tab"]', '清单', 'Open SearchPalette 清单 tab')
    await until('SearchPalette list choices render', `!!document.querySelector('.search-palette .palette-choice-list')`)
    record(true, 'SearchPalette 清单 tab renders real list choices')
    await clickByText('.search-palette .search-tabs [role="tab"]', '任务', 'Return SearchPalette 任务 tab')

    await setInputValue('.search-palette input', 'gamma', 'Type gamma in SearchPalette')
    await until('SearchPalette shows gamma result', `Array.from(document.querySelectorAll('#palette-results [role="option"]')).some(o => (o.textContent || '').indexOf('门禁-gamma-采购') !== -1)`)
    await screenshot('search-palette')

    await clickByText('#palette-results [role="option"] button', '门禁-gamma-采购', 'Click gamma result in SearchPalette')
    await until('palette enters embedded detail for gamma task', `!!document.querySelector('.search-palette.has-detail .detail.embedded input.title-input') && document.querySelector('.search-palette.has-detail .detail.embedded input.title-input').value === '门禁-gamma-采购'`)
    record(true, 'Palette result click opens selected task in embedded detail pane')
    await screenshotRegion('.search-palette.has-detail .detail.embedded', 'search-result-detail', 8)

    await evaluate(`document.activeElement && document.activeElement.blur()`)
    await dispatchKey('Escape', 'Escape', 27)
    await delay(200)
    await evaluate(`(() => { const b = document.querySelector('.detail .close-detail, .detail [aria-label="关闭详情"]'); if (b) b.click(); return true })()`)
    await delay(100)

    // Reopen SearchPalette and explicitly verify 完整搜索 leads to inline search.
    await clickSelector('nav.rail button[aria-label="搜索"]', 'Reopen SearchPalette for 完整搜索')
    await until('SearchPalette reopened', `!!document.querySelector('.search-palette input')`)
    const clickedFull = await evaluate(`(() => {
      const b = Array.from(document.querySelectorAll('.search-palette button')).find(x => (x.textContent || '').trim() === '完整搜索');
      if (!b) return false;
      b.click();
      return true;
    })()`)
    record(clickedFull, 'SearchPalette exposes 完整搜索 action button')
    await until('inline full-search input#search visible after 完整搜索', `!document.querySelector('.search-palette') && document.querySelector('#view-name').textContent.trim() === '搜索' && !!document.querySelector('input#search[type="search"]')`)
    record(true, '完整搜索 switches from palette overlay to inline full search (#view-name=搜索)')

    await setInputValue('input#search', '门禁-alpha', 'Type query into inline search')
    await until('inline search narrows results to alpha', `document.querySelectorAll('.task-row').length === 1 && (((document.querySelector('.task-row') || {}).textContent) || '').indexOf('门禁-alpha') !== -1`)
    record(true, 'Inline search returns 1 matching task row')

    const filterSelectCount = await evaluate(`document.querySelectorAll('.search-filters select').length`)
    record(filterSelectCount >= 4, 'SearchFilters renders filter <select> controls (Chrome 78 layout)', `count=${filterSelectCount}`)
    await selectByValue('.search-filters select[aria-label="按类型筛选"]', 'note', 'Select 按类型筛选 = 笔记')
    await until('filter by note yields 0 rows without crashing', `document.querySelectorAll('.task-row').length === 0`)
    await selectByValue('.search-filters select[aria-label="按类型筛选"]', 'task', 'Select 按类型筛选 = 任务')
    await until('filter back to task yields 1 row', `document.querySelectorAll('.task-row').length === 1`)

    await evaluate(`(() => { const i = document.querySelector('input#search'); if (i) i.blur(); return true })()`)
    await dispatchKey('k', 'KeyK', 75, 2) // modifier 2 = Ctrl
    await until('Ctrl+K opens CommandPalette', `!!document.querySelector('.command-palette input')`)
    record(true, 'Ctrl+K shortcut opens executable CommandPalette')
    await dispatchKey('Escape', 'Escape', 27)
    await until('Ctrl+K command palette closes on Escape', `!document.querySelector('.command-palette')`)
    await dispatchKey('f', 'KeyF', 70, 2)
    await until('Ctrl+F opens SearchPalette', `!!document.querySelector('.search-palette input')`)
    record(true, 'Ctrl+F opens the tabbed SearchPalette')
    await dispatchKey('Escape', 'Escape', 27)
    await until('Ctrl+F search palette closes on Escape', `!document.querySelector('.search-palette')`)

    // ------------------------------------------------------------------
    // 4. Calendar flow (mini calendar, month header/weeks, multi-day drag, day dialog).
    // ------------------------------------------------------------------
    await clickByText('#sidebar .nav-item', '所有', 'Sidebar 所有 scope click')
    await until('所有 view active', `document.querySelector('#view-name') && document.querySelector('#view-name').textContent === '所有'`)

    const miniExpandedInitially = await evaluate(`(document.querySelector('.mini-handle') ? document.querySelector('.mini-handle').getAttribute('aria-expanded') : null)`)
    if (miniExpandedInitially !== 'true') {
      await clickSelector('.mini-calendar .mini-handle', 'Expand mini calendar button')
      await until('mini calendar expanded', `document.querySelector('.mini-calendar.is-expanded') && (document.querySelector('.mini-handle') && document.querySelector('.mini-handle').getAttribute('aria-expanded')) === 'true'`)
    }
    const miniDayCount = await evaluate(`document.querySelectorAll('.mini-calendar .mini-day').length`)
    record(miniDayCount >= 28, 'Expanded mini calendar renders month grid days', `count=${miniDayCount}`)

    const targetDay = await evaluate(`(() => {
      const days = Array.from(document.querySelectorAll('.mini-day[data-day]')).filter(b => !b.classList.contains('is-outside'));
      if (!days.length) return '';
      const todayBtn = days.find(b => b.classList.contains('is-today')) || days[Math.floor(days.length / 2)];
      todayBtn.click();
      return todayBtn.getAttribute('data-day');
    })()`)
    record(!!targetDay, 'Click a day in mini calendar', `day=${targetDay}`)
    await until('day scope view opens after mini calendar click', `!!document.querySelector('#view-name') && /^\\d+月\\d+日$/.test(document.querySelector('#view-name').textContent.trim())`)
    const miniSelectedDay = await evaluate(`((document.querySelector('.mini-day.is-selected') && document.querySelector('.mini-day.is-selected').getAttribute('data-day')) || '')`)
    record(miniSelectedDay === targetDay, 'Mini calendar marks clicked day as selected', `${miniSelectedDay} === ${targetDay}`)

    // Month view from rail button: 8-column header (week index + 7 weekdays).
    await realClick(`document.querySelector('nav.rail button[aria-label="日历"]')`, 'Rail 日历 (month view) button click')
    await until('month view grid renders 8-column header and day cells', `!!document.querySelector('.month-view') && document.querySelectorAll('.month-weekdays small').length === 8 && document.querySelectorAll('.month-view .day-cell').length >= 28`)
    const monthTaskColors = await evaluate(`(() => {
      const read = title => { const el = Array.from(document.querySelectorAll('.month-view .entry')).find(e => (e.textContent || '').indexOf(title) !== -1); return el ? { bg: getComputedStyle(el).backgroundColor, custom: el.style.getPropertyValue('--task-list-bg') } : null; };
      return { work: read('门禁-alpha-计划'), life: read('门禁-跨日定时任务') };
    })()`)
    record(!!monthTaskColors.work && !!monthTaskColors.life && monthTaskColors.work.bg !== monthTaskColors.life.bg &&
      monthTaskColors.work.custom.indexOf('76, 161, 255') >= 0 && monthTaskColors.life.custom.indexOf('255, 97, 97') >= 0,
      'Month task segments use their own list colors with readable fallbacks', JSON.stringify(monthTaskColors))
    record(await evaluate(`!!document.querySelector('.month-view .calendar-add') && document.querySelector('.month-view .week-menu summary .popup-trigger-text').textContent.trim() === '5周'`),
      'Calendar header exposes new-task action and a clear multi-week trigger')
    const weekTriggerMetrics = await evaluate(`(() => { const s = document.querySelector('.month-view .week-menu summary'); const text = s.querySelector('.popup-trigger-text'); const icon = s.querySelector('.icon'); const tr = text.getBoundingClientRect(); const ir = icon.getBoundingClientRect(); return { client: text.clientWidth, scroll: text.scrollWidth, textLeft: tr.left, textRight: tr.right, iconLeft: ir.left, summaryWidth: s.getBoundingClientRect().width, summaryDisplay: getComputedStyle(s).display, textOrder: getComputedStyle(text).order, iconOrder: getComputedStyle(icon).order }; })()`)
    record(weekTriggerMetrics.client >= weekTriggerMetrics.scroll && weekTriggerMetrics.iconLeft >= weekTriggerMetrics.textRight - 1,
      'Calendar week trigger keeps full text and places the chevron after it', JSON.stringify(weekTriggerMetrics))
    await realClick(`document.querySelector('.month-view .calendar-add')`, 'Open calendar new-task day dialog from header')
    await until('Calendar header new-task dialog opens', `!!document.querySelector('#day-heading')`)
    record(true, 'Calendar header plus opens the real day/add-task dialog')
    await dispatchKey('Escape', 'Escape', 27)
    await until('Calendar header new-task dialog closes', `!document.querySelector('#day-heading')`)
    if (!(await evaluate(`!!document.querySelector('.calendar-sidebar .mini-calendar .month-nav-today .month-dot')`))) {
      await realClick(`document.querySelector('.calendar-sidebar .mini-calendar .mini-handle')`, 'Expand calendar sidebar mini calendar for today geometry')
      await until('Calendar sidebar mini calendar exposes month navigation', `!!document.querySelector('.calendar-sidebar .mini-calendar .month-nav-today .month-dot')`)
    }
    const todayGeometry = await evaluate(`(() => {
      const readDot = sel => {
        const el = document.querySelector(sel);
        if (!el) return null;
        const cs = getComputedStyle(el);
        const r = el.getBoundingClientRect();
        return { width: cs.width, height: cs.height, w: r.width, h: r.height, borderTopWidth: cs.borderTopWidth, borderTopStyle: cs.borderTopStyle,
          borderTopColor: cs.borderTopColor, borderRadius: cs.borderRadius, background: cs.backgroundColor };
      };
      const arrowSizes = sel => Array.from(document.querySelectorAll(sel)).map(el => {
        const r = el.getBoundingClientRect();
        return { attrW: el.getAttribute('width'), attrH: el.getAttribute('height'), w: r.width, h: r.height };
      });
      const dot = document.querySelector('.mini-calendar .mini-dot.has-tasks') || document.querySelector('.mini-calendar .mini-day.is-today .mini-dot');
      return {
        fullDot: readDot('.month-view .today-button .month-dot'),
        miniDotToday: readDot('.calendar-sidebar .mini-calendar .month-nav-today .month-dot'),
        fullArrows: arrowSizes('.month-view .calendar-navigation .icon'),
        miniArrows: arrowSizes('.calendar-sidebar .mini-calendar .month-nav-btn .icon'),
        taskDotBg: dot ? getComputedStyle(dot).backgroundColor : null,
      };
    })()`)
    const hollowDotOk = d => !!d && d.width === '8px' && d.height === '8px' && d.w === 8 && d.h === 8 &&
      d.borderTopWidth === '1px' && d.borderTopStyle === 'solid' && d.borderTopColor === 'rgba(25, 25, 25, 0.4)' &&
      d.borderRadius === '50%' && (d.background === 'rgba(0, 0, 0, 0)' || d.background === 'transparent')
    const arrowsOk = list => Array.isArray(list) && list.length >= 2 &&
      list.every(a => a.attrW === '12' && a.attrH === '12' && a.w === 12 && a.h === 12)
    record(
      hollowDotOk(todayGeometry.fullDot) && hollowDotOk(todayGeometry.miniDotToday) &&
        arrowsOk(todayGeometry.fullArrows) && arrowsOk(todayGeometry.miniArrows) &&
        todayGeometry.taskDotBg === 'rgb(71, 114, 250)',
      'Today controls are 8x8 hollow 1px --secondary circles, arrows are 12px, mini-dot stays blue',
      JSON.stringify(todayGeometry),
    )
    await realClick(`document.querySelector('.month-view .task-header > button[aria-controls="sidebar"]')`, 'Collapse calendar sidebar')
    await until('Calendar sidebar closes independently', `document.querySelector('#sidebar') && getComputedStyle(document.querySelector('#sidebar')).display === 'none'`)
    await realClick(`document.querySelector('.month-view .task-header > button[aria-controls="sidebar"]')`, 'Reopen calendar sidebar')
    await until('Calendar sidebar reopens independently', `document.querySelector('#sidebar') && getComputedStyle(document.querySelector('#sidebar')).display !== 'none'`)
    record(true, 'Calendar sidebar can be closed and reopened from the month header')
    await screenshotCalendarWithSidebar('calendar-sidebar-open', 8)
    const headerInfo = await evaluate(`(() => {
      const hdr = document.querySelector('.month-view .month-weekdays');
      const cs = getComputedStyle(hdr);
      const smalls = Array.from(hdr.querySelectorAll('small'));
      return {
        count: smalls.length,
        texts: smalls.map(s => (s.textContent || '').trim()),
        cols: cs.gridTemplateColumns.split(/\\s+/).filter(Boolean).length,
      };
    })()`)
    record(
      headerInfo.count === 8 && headerInfo.cols === 8 && headerInfo.texts[0].indexOf('周') !== -1 &&
        JSON.stringify(headerInfo.texts.slice(1)) === JSON.stringify(['周一', '周二', '周三', '周四', '周五', '周六', '周日']),
      'Month header has 8 columns (week-index column + 7 weekdays)',
      JSON.stringify(headerInfo),
    )
    const monthGridStyle = await evaluate(`(() => { const g = document.querySelector('.month-view .month-grid'); return getComputedStyle(g).display })()`)
    record(monthGridStyle === 'grid', 'Month calendar uses CSS grid supported by Chrome 78', `display=${monthGridStyle}`)

    // Navigate to next month and back to today (real clicks via CDP pointer).
    await realClick(`document.querySelector('.month-view button[aria-label="下一月"]')`, 'Month view 下一月 click')
    await delay(250)
    await realClick(`.month-view .today-button`, 'Month view 回到今天 click')
    await until('today cell present in month grid with data-owner', `!!document.querySelector('.month-view .day-open[aria-current="date"]')`)
    await delay(200)

    // Heading ownership: scroll so today's month block still owns the viewport top (below the
    // sticky header) while the NEXT month's heading and day cells are also visible further down.
    // A naive "nearest month header to viewport top" heuristic would jump to next month early.
    const headingOwner = await evaluate(`(async () => {
      const todayBtn = document.querySelector('.month-view .day-open[aria-current="date"]');
      if (!todayBtn) return { ok: false, why: 'no today cell' };
      const scroller = document.querySelector('.month-view .month-scroll');
      const owner = todayBtn.getAttribute('data-owner');
      const d = new Date(owner + '-01T00:00:00Z');
      d.setUTCMonth(d.getUTCMonth() + 1);
      const nextMonth = d.toISOString().slice(0, 7);
      // Ensure next month block is rendered in the continuous grid.
      for (let i = 0; i < 20; i++) {
        if (scroller.querySelector('.month-block[data-month="' + nextMonth + '"]')) break;
        scroller.scrollTop = scroller.scrollHeight;
        scroller.dispatchEvent(new Event('scroll'));
        await new Promise(r => setTimeout(r, 80));
      }
      const curBlock = scroller.querySelector('.month-block[data-month="' + owner + '"]');
      const nextBlock = scroller.querySelector('.month-block[data-month="' + nextMonth + '"]');
      if (!curBlock || !nextBlock) return { ok: false, why: 'month blocks missing' };
      // Position next month block header around 62% of the scroller viewport height so its <h2>
      // and first .day-open row are both visible below, while the today month block still owns
      // the viewport top. Choose an absolute scrollTop away from top(<160)/bottom(<220) pagination
      // thresholds so onScroll does not prepend/append months during measurement.
      const readOffsetTop = el => el.getBoundingClientRect().top - scroller.getBoundingClientRect().top + scroller.scrollTop
      const maxScroll = scroller.scrollHeight - scroller.clientHeight
      const wanted = readOffsetTop(nextBlock) - scroller.clientHeight * 0.62
      const lo = Math.max(200, 0)
      const hi = Math.min(maxScroll - 400, maxScroll)
      scroller.scrollTop = Math.max(lo, Math.min(Math.max(lo, hi), wanted))
      scroller.dispatchEvent(new Event('scroll'))
      await new Promise(r => setTimeout(r, 120));
      return { ok: true, owner, nextMonth, year: Number(owner.slice(0, 4)), month: Number(owner.slice(5, 7)), scrollTop: scroller.scrollTop };
    })()`)
    await delay(200)
    const headingState = await evaluate(`(() => {
      const scroller = document.querySelector('.month-view .month-scroll');
      const sRect = scroller.getBoundingClientRect();
      const blocks = Array.from(scroller.querySelectorAll('.month-block')).map(b => ({
        month: b.dataset.month, top: b.getBoundingClientRect().top - sRect.top, bottom: b.getBoundingClientRect().bottom - sRect.top,
      }));
      const nextBlock = scroller.querySelector('.month-block[data-month="' + ${JSON.stringify(headingOwner.nextMonth || '')} + '"]');
      const nextH2 = nextBlock && nextBlock.querySelector('h2');
      const nextDay = nextBlock && nextBlock.querySelector('.day-open[data-day]');
      const vis = el => {
        if (!el) return false;
        const r = el.getBoundingClientRect();
        return r.top >= sRect.top && r.bottom <= sRect.bottom;
      };
      return {
        title: document.getElementById('calendar-view-name').textContent.trim(),
        blocks, scrollerHeight: sRect.height,
        nextH2Visible: vis(nextH2), nextDayVisible: vis(nextDay),
        nextTopOffset: nextBlock ? Math.round(nextBlock.getBoundingClientRect().top - sRect.top) : -1,
      };
    })()`)
    const expectedHeading = headingOwner.ok ? `${headingOwner.year}年${headingOwner.month}月` : ''
    const currentBlockInView = headingState.blocks.find(b => b.month === (headingOwner.owner || ''))
    record(
      headingOwner.ok && headingState.title === expectedHeading &&
        headingState.nextH2Visible && headingState.nextDayVisible &&
        !!currentBlockInView && currentBlockInView.top <= 40 && currentBlockInView.bottom > 40,
      'Calendar heading #calendar-view-name keeps today month even when next month title/day cells are visible below',
      `title=${headingState.title}, expected=${expectedHeading}, nextH2Visible=${headingState.nextH2Visible}, nextDayVisible=${headingState.nextDayVisible}, nextTop=${headingState.nextTopOffset}, blocks=${JSON.stringify(headingState.blocks.map(b => b.month + '@' + Math.round(b.top)))}`,
    )

    // Week numbers 第N周 (1..53) and non-empty lunar/festival labels across rendered cells.
    const lunarWeekInfo = await evaluate(`(() => {
      const weekNums = Array.from(document.querySelectorAll('.month-view .week-number')).map(el => (el.textContent || '').trim());
      const cells = Array.from(document.querySelectorAll('.month-view .day-open[data-day]'));
      const lunars = cells.map(b => (b.querySelector('.lunar') && b.querySelector('.lunar').textContent || '').trim());
      return {
        weekCount: weekNums.length,
        badWeeks: weekNums.filter(t => !/^第([1-9]|[1-4][0-9]|5[0-3])周$/.test(t)),
        weekSample: weekNums.slice(0, 4),
        cellCount: cells.length,
        emptyLunar: lunars.filter(t => !t).length,
        lunarSample: lunars.slice(0, 8),
        weeksClass: document.querySelector('.month-view').className,
      };
    })()`)
    record(
      lunarWeekInfo.weekCount >= 12 && lunarWeekInfo.badWeeks.length === 0,
      'Month week-number column labels all match 第N周',
      `count=${lunarWeekInfo.weekCount}, sample=${lunarWeekInfo.weekSample.join(',')}, bad=${lunarWeekInfo.badWeeks.join(',')}`,
    )
    record(
      lunarWeekInfo.cellCount > 0 && lunarWeekInfo.emptyLunar === 0,
      'Lunar / festival labels are non-empty for all rendered day cells',
      `cells=${lunarWeekInfo.cellCount}, sample=${lunarWeekInfo.lunarSample.join(',')}`,
    )

    // 4周 preference persisted through UI PUT and applied as weeks-4.
    const putCountBefore = server.apiLog.filter(e => e.method === 'PUT' && e.path === '/api/v1/settings').length
    const viewMenu = '.month-view .calendar-view-menu'
    const openViewMenu = async () => {
      await realClick(`${viewMenu} summary`, 'Open calendar view and range menu')
      await until('Calendar view menu is open', `!!document.querySelector('${viewMenu}[open]')`)
    }
    const chooseCalendarView = async label => {
      await openViewMenu()
      await realClick(`Array.from(document.querySelectorAll('${viewMenu} .popup > button')).find(b => b.firstElementChild.textContent === ${JSON.stringify(label)})`, `Choose calendar view ${label}`)
    }
    await openViewMenu()
    record(await evaluate(`(() => {
      const rows = Array.from(document.querySelectorAll('${viewMenu} .popup > button'));
      return rows.map(b => b.firstElementChild.textContent + ' ' + b.children[1].textContent).join('|') === '日 D/1|周 W/2|月 M/3|年 Y/4|日程 A/5' &&
        rows[2].getAttribute('aria-pressed') === 'true' && !!rows[2].querySelector('.calendar-menu-check');
    })()`), 'Calendar menu shows five view families, shortcut pairs and a selected check')
    await screenshotRegion(`${viewMenu} .popup`, 'calendar-view-menu', 16)
    await realClick(`Array.from(document.querySelectorAll('${viewMenu} .calendar-submenu-trigger')).find(b => b.textContent.includes('多周'))`, 'Open the multi-week submenu')
    await until('Multi-week submenu is visible', `!!document.querySelector('${viewMenu} .calendar-submenu[aria-label="多周视图"]').getClientRects().length`)
    await screenshotRegion(`${viewMenu} .calendar-submenu[aria-label="多周视图"]`, 'calendar-multi-week-menu', 16)
    await realClick(`Array.from(document.querySelectorAll('${viewMenu} .calendar-submenu[aria-label="多周视图"] button')).find(b => b.textContent.trim().endsWith('4周'))`, 'Choose a four-week range')
    await until('4周 persisted and weeks-4 applied', `!!document.querySelector('.month-view.view-multi-week.weeks-4')`)
    record(await evaluate(`document.querySelectorAll('.view-multi-week .day-cell').length === 28`), 'Four-week view renders four real seven-day rows')
    const putLogs = server.apiLog.filter(e => e.method === 'PUT' && e.path === '/api/v1/settings')
    record(
      server.state.settings.calendarWeeks === 4 && putLogs.length > putCountBefore &&
        putLogs.some(e => e.body && e.body.calendarWeeks === 4) &&
        await evaluate(`document.querySelector('.month-view .week-menu .popup-trigger-text').textContent.trim() === '4周'`),
      '4周 setting is persisted by PUT /settings and applied as weeks-4',
      `server=${server.state.settings.calendarWeeks}, label=4周`,
    )

    // Multi-day timed task: start=today 22:00 Asia/Shanghai, due=today+2 02:00 Asia/Shanghai.
    await chooseCalendarView('月')
    await until('Continuous month view restored for segment checks', `!!document.querySelector('.month-view.view-month .month-scroll')`)
    const shiftDayIso = (day, n) => new Date(Date.parse(`${day}T00:00:00Z`) + n * 86_400_000).toISOString().slice(0, 10)
    const shanghaiParts = ms => {
      const parts = {}
      for (const part of new Intl.DateTimeFormat('en-CA', { timeZone: 'Asia/Shanghai', year: 'numeric', month: '2-digit', day: '2-digit', hour12: false, hour: '2-digit', minute: '2-digit' }).formatToParts(new Date(ms))) parts[part.type] = part.value
      return { date: `${parts.year}-${parts.month}-${parts.day}`, time: `${parts.hour === '24' ? '00' : parts.hour}:${parts.minute}` }
    }
    const spanId = 'gate-span-t1'
    const spanBefore = JSON.parse(JSON.stringify(server.state.tasks.find(t => t.id === spanId)))
    const spanDays = [server.today, shiftDayIso(server.today, 1), shiftDayIso(server.today, 2)]
    const spanOwners = [...new Set(spanDays.map(d => d.slice(0, 7)))]
    // Ensure every owner month block is rendered (prev/current/next month blocks render 42 cells each).
    await evaluate(`(() => {
      const scroller = document.querySelector('.month-view .month-scroll');
      const needed = ${JSON.stringify(spanOwners)};
      let safety = 0;
      return (async function ensureMonths() {
        while (safety++ < 20) {
          await new Promise(r => setTimeout(r, 60));
          const missing = needed.filter(m => !scroller.querySelector('.month-block[data-month="' + m + '"] .day-open[data-day="${server.today}"][data-owner="' + m + '"]'));
          if (!missing.length) return true;
          // Nudge scroll to trigger continuous month loading if needed.
          const first = scroller.querySelector('.month-block');
          const last = Array.from(scroller.querySelectorAll('.month-block')).pop();
          if (missing.some(m => m < first.dataset.month)) { scroller.scrollTop = 0; scroller.dispatchEvent(new Event('scroll')); }
          if (missing.some(m => m > last.dataset.month)) { scroller.scrollTop = scroller.scrollHeight; scroller.dispatchEvent(new Event('scroll')); }
        }
        return false;
      })();
    })()`)
    const spanRender = await evaluate(`(() => {
      const specs = [
        { day: ${JSON.stringify(spanDays[0])}, expectText: '22:00', before: false, after: true, label: 'start day' },
        { day: ${JSON.stringify(spanDays[1])}, expectText: null, before: true, after: true, label: 'middle day' },
        { day: ${JSON.stringify(spanDays[2])}, expectText: '02:00', before: true, after: false, label: 'end day' },
      ];
      return specs.map(s => {
        const owner = s.day.slice(0, 7);
        const btn = document.querySelector('.month-view .day-open[data-day="' + s.day + '"][data-owner="' + owner + '"]') ||
          document.querySelector('.month-view .day-open[data-day="' + s.day + '"]');
        const cell = btn && btn.closest('.day-cell');
        if (!cell) return { label: s.label, day: s.day, missingCell: true };
        const entry = Array.from(cell.querySelectorAll('button.entry')).find(b => (b.textContent || '').indexOf('门禁-跨日定时任务') !== -1);
        return {
          label: s.label, day: s.day,
          found: !!entry,
          text: entry ? entry.textContent.trim() : '',
          draggable: entry ? entry.getAttribute('draggable') : null,
          hasBefore: entry ? entry.classList.contains('continues-before') : null,
          hasAfter: entry ? entry.classList.contains('continues-after') : null,
          expectBefore: s.before, expectAfter: s.after, expectText: s.expectText,
        };
      });
    })()`)
    record(
      spanRender.every((r, i) => r.found && r.hasBefore === r.expectBefore && r.hasAfter === r.expectAfter &&
        (i === 0 ? r.text.indexOf('22:00') !== -1 : i === 2 ? r.text.indexOf('02:00') !== -1 : true)),
      'Cross-day timed task appears in Asia/Shanghai day cells today/today+1/today+2 with times and continuation classes',
      JSON.stringify(spanRender),
    )

    // Drag from middle day (today+1) to today+4 (+3 day overall shift from the grabbed segment day).
    const fromDay = spanDays[1]
    const toDay = shiftDayIso(server.today, 4)
    const prePatchLogLen = server.apiLog.length
    await evaluate(`(() => {
      const findCell = function (day) {
        const owner = day.slice(0, 7);
        const btn = document.querySelector('.month-view .day-open[data-day="' + day + '"][data-owner="' + owner + '"]') ||
          document.querySelector('.month-view .day-open[data-day="' + day + '"]');
        return btn && btn.closest('.day-cell');
      };
      const srcCell = findCell(${JSON.stringify(fromDay)});
      const dstCell = findCell(${JSON.stringify(toDay)});
      if (!srcCell || !dstCell) throw new Error('source/target day cell missing for ' + ${JSON.stringify(fromDay)} + ' -> ' + ${JSON.stringify(toDay)});
      const srcEntry = Array.from(srcCell.querySelectorAll('button.entry')).find(b => (b.textContent || '').indexOf('门禁-跨日定时任务') !== -1);
      if (!srcEntry) throw new Error('source entry missing in ' + ${JSON.stringify(fromDay)});
      srcCell.scrollIntoView({ block: 'center' });
      dstCell.scrollIntoView({ block: 'center' });
      const dt = new DataTransfer();
      srcEntry.dispatchEvent(new DragEvent('dragstart', { bubbles: true, cancelable: true, dataTransfer: dt }));
      const types = Array.from(dt.types || []);
      if (types.indexOf('text/plain') === -1 || types.indexOf('text/x-kylinmemo-day') === -1)
        throw new Error('dragstart did not populate expected dataTransfer types: ' + types.join(','));
      dstCell.dispatchEvent(new DragEvent('dragover', { bubbles: true, cancelable: true, dataTransfer: dt }));
      dstCell.dispatchEvent(new DragEvent('drop', { bubbles: true, cancelable: true, dataTransfer: dt }));
      srcEntry.dispatchEvent(new DragEvent('dragend', { bubbles: true, cancelable: true, dataTransfer: dt }));
      return true;
    })()`)

    // PATCH lands asynchronously; poll the Node-side apiLog/state (never a stale baked literal).
    const patchDeadline = Date.now() + 8000
    while (Date.now() < patchDeadline) {
      const t = server.state.tasks.find(x => x.id === spanId)
      const hasPatch = server.apiLog.slice(prePatchLogLen).some(e => e.method === 'PATCH' && e.path === `/api/v1/tasks/${spanId}`)
      if (hasPatch && t && t.startAtUtcMs === spanBefore.startAtUtcMs + 3 * DAY_MS) break
      await delay(50)
    }

    const patchEntries = server.apiLog.slice(prePatchLogLen).filter(e => e.method === 'PATCH')
    const spanPatch = patchEntries.find(e => e.path === `/api/v1/tasks/${spanId}`)
    const spanAfter = JSON.parse(JSON.stringify(server.state.tasks.find(t => t.id === spanId)))
    record(!!spanPatch && patchEntries.length === 1, 'Segment drag issued exactly one PATCH for the dragged task', `patchCount=${patchEntries.length}`)

    const patchKeys = spanPatch ? Object.keys(spanPatch.body || {}).sort() : []
    // Real backend WebTaskApi always serializes allDayEndDate (null when unset), so a schedule-only
    // PATCH also carries allDayEndDate: null alongside allDayDate/startAtUtcMs/dueAtUtcMs — and never
    // body/recurrence/reminders/title/tags.
    record(
      JSON.stringify(patchKeys) === JSON.stringify(['allDayDate', 'allDayEndDate', 'dueAtUtcMs', 'revision', 'startAtUtcMs']) &&
        spanPatch && spanPatch.body.allDayEndDate === null,
      'Drag PATCH body contains only schedule fields allDayDate/allDayEndDate/startAtUtcMs/dueAtUtcMs + revision (no body/recurrence/reminders)',
      `keys=${JSON.stringify(patchKeys)}`,
    )
    const offsetDays = spanAfter.startAtUtcMs != null && spanBefore.startAtUtcMs != null
      ? (spanAfter.startAtUtcMs - spanBefore.startAtUtcMs) / DAY_MS : NaN
    const durationBefore = spanBefore.dueAtUtcMs - spanBefore.startAtUtcMs
    const durationAfter = spanAfter.dueAtUtcMs != null && spanAfter.startAtUtcMs != null ? spanAfter.dueAtUtcMs - spanAfter.startAtUtcMs : NaN
    // Grabbed segment is today+1, dropped onto today+4 -> whole span shifts by +3 days:
    // start moves today 22:00 -> today+3 22:00; due moves today+2 02:00 -> today+5 02:00.
    const expectedStartDay = shiftDayIso(server.today, 3)
    const expectedDueDay = shiftDayIso(server.today, 5)
    record(
      offsetDays === 3 && (spanAfter.dueAtUtcMs - spanBefore.dueAtUtcMs) === 3 * DAY_MS &&
        durationAfter === durationBefore && spanAfter.allDayDate === null &&
        shanghaiParts(spanAfter.startAtUtcMs).date === expectedStartDay && shanghaiParts(spanAfter.startAtUtcMs).time === '22:00' &&
        shanghaiParts(spanAfter.dueAtUtcMs).date === expectedDueDay && shanghaiParts(spanAfter.dueAtUtcMs).time === '02:00',
      'Segment drag shifts whole span +3 days (start today+3 22:00, due today+5 02:00 Asia/Shanghai) keeping times and duration',
      `offsetDays=${offsetDays}, newStart=${JSON.stringify(shanghaiParts(spanAfter.startAtUtcMs))}, newEnd=${JSON.stringify(shanghaiParts(spanAfter.dueAtUtcMs))}, expectedStartDay=${expectedStartDay}, expectedDueDay=${expectedDueDay}`,
    )
    record(
      spanAfter.body === spanBefore.body && spanAfter.recurrence === spanBefore.recurrence &&
        JSON.stringify(spanAfter.reminders) === JSON.stringify(spanBefore.reminders) &&
        spanAfter.title === spanBefore.title && spanAfter.listId === spanBefore.listId,
      'Drag leaves body, recurrence, reminders, title and listId untouched',
      `bodyEqual=${spanAfter.body === spanBefore.body}, recurrence=${spanAfter.recurrence}, remindersEqual=${JSON.stringify(spanAfter.reminders) === JSON.stringify(spanBefore.reminders)}`,
    )

    // Restore 5周 (so 5-week layout and later today cell checks are stable regardless of month boundary).
    await openViewMenu()
    await realClick(`Array.from(document.querySelectorAll('${viewMenu} .calendar-submenu-trigger')).find(b => b.textContent.includes('多周'))`, 'Reopen multi-week ranges')
    await realClick(`Array.from(document.querySelectorAll('${viewMenu} .calendar-submenu[aria-label="多周视图"] button')).find(b => b.textContent.trim().endsWith('5周'))`, 'Restore five-week range')
    await until('5周 persisted and weeks-5 applied', `!!document.querySelector('.month-view.view-multi-week.weeks-5')`)
    record(server.state.settings.calendarWeeks === 5, 'Restored 5周 setting persisted on server')
    await realClick('.month-view .today-button', 'Anchor calendar at today before mode checks')
    await dispatchKey('d', 'KeyD', 68)
    await until('D shortcut opens day view', `!!document.querySelector('.view-day .calendar-range-grid.range-days-1')`)
    await dispatchKey('2', 'Digit2', 50)
    await until('2 shortcut opens week view', `document.querySelectorAll('.view-week .day-cell').length === 7`)
    await chooseCalendarView('年')
    await until('Year view renders all twelve months', `document.querySelectorAll('.view-year .year-month').length === 12`)
    await chooseCalendarView('日程')
    await until('Agenda renders dated task groups', `!!document.querySelector('.view-agenda .agenda-day .agenda-entry')`)
    record(true, 'Calendar shortcuts and menu actions switch actual day, week, year and agenda content')
    await chooseCalendarView('月')
    await realClick('.month-view .calendar-more summary', 'Open calendar options')
    await screenshotRegion('.month-view .calendar-more .popup', 'calendar-more-menu', 16)
    await realClick(`Array.from(document.querySelectorAll('.calendar-more .popup button')).find(b => b.textContent.includes('隐藏周末'))`, 'Hide weekends via calendar options')
    record(await evaluate(`document.querySelectorAll('.view-month .month-weekdays small').length === 6`), 'Calendar options can hide both weekend columns')
    await realClick('.month-view .calendar-more summary', 'Reopen calendar options')
    await realClick(`Array.from(document.querySelectorAll('.calendar-more .popup button')).find(b => b.textContent.includes('显示周末'))`, 'Restore weekends')

    // 回到今天 + today cell + day dialog.
    await realClick(`.month-view .today-button`, 'Month view 回到今天 click after drag')
    await until('today cell present in month grid after drag', `!!document.querySelector('.month-view .day-open[aria-current="date"]')`)
    await delay(200)
    await clickSelector('.month-view .day-open[aria-current="date"]', 'Click today cell in month grid')
    await until('day dialog opens modally', `Array.from(document.querySelectorAll('dialog[open]')).some(d => !!d.querySelector('#day-heading'))`)
    const dayDialogCheck = await evaluate(`(() => {
      const dlg = Array.from(document.querySelectorAll('dialog[open]')).find(d => !!d.querySelector('#day-heading'));
      if (!dlg) return { ok: false };
      const h = dlg.querySelector('#day-heading').textContent || '';
      return { ok: true, heading: h, openAttr: dlg.open, hasAddForm: !!dlg.querySelector('form input') };
    })()`)
    record(
      dayDialogCheck.ok && dayDialogCheck.openAttr && dayDialogCheck.hasAddForm && dayDialogCheck.heading.includes('年'),
      'Month day dialog opens with #day-heading and add-task form',
      JSON.stringify(dayDialogCheck),
    )
    await screenshot('calendar-day-dialog')
    await dispatchKey('Escape', 'Escape', 27)
    await until('day dialog closed after Escape', `!Array.from(document.querySelectorAll('dialog[open]')).some(d => !!d.querySelector('#day-heading'))`)
    record(true, 'Month day dialog closes cleanly on Escape')

    // ------------------------------------------------------------------
    // 5. ScheduleDialog: quick-add draft period / all-day range / clear, and
    //    existing task period revision-minimal PATCH + validation rejection.
    // ------------------------------------------------------------------
    const schedDlgExpr = `document.querySelector('dialog.schedule-dialog[open]')`
    const postTaskCount = () => server.apiLog.filter(e => e.method === 'POST' && e.path === '/api/v1/tasks').length
    const patchCountFor = id => server.apiLog.filter(e => e.method === 'PATCH' && e.path === `/api/v1/tasks/${id}`).length
    const setDateTimeInput = async (selector, value) => evaluate(`(() => {
      const el = document.querySelector(${JSON.stringify(selector)});
      if (!el) return 'missing';
      el.focus();
      el.value = ${JSON.stringify(value)};
      el.dispatchEvent(new Event('input', { bubbles: true }));
      el.dispatchEvent(new Event('change', { bubbles: true }));
      return el.value;
    })()`)
    const openQuickScheduleDialog = async (label) => {
      // .quick-schedule is visibility:hidden until #quick-add is focused (or a draft exists).
      await realClick(`document.getElementById('quick-add')`, `${label}: focus #quick-add to reveal date button`)
      await delay(60)
      await realClick(`document.querySelector('form .quick-schedule')`, label)
      await until(`${label}: ScheduleDialog opens`, `!!${schedDlgExpr}`)
    }
    const pickPeriodDate = async (which, iso, label) => {
      await realClick(`${schedDlgExpr} && ${schedDlgExpr}.querySelector('button[aria-label="${which}日期"]')`, `${label}: open inline date grid`)
      await until(`${label}: inline calendar opens`, `!!(${schedDlgExpr} && ${schedDlgExpr}.querySelector('.period-inline-calendar'))`)
      const targetYear = Number(iso.slice(0, 4))
      const targetMonth = Number(iso.slice(5, 7))
      for (let i = 0; i < 24; i++) {
        const title = await evaluate(`(() => { const cal = ${schedDlgExpr} && ${schedDlgExpr}.querySelector('.period-inline-calendar .month-nav-title'); return cal ? cal.textContent.trim() : ''; })()`)
        const parsed = /^(\d+)年(\d+)月$/.exec(title || '')
        if (parsed && Number(parsed[1]) === targetYear && Number(parsed[2]) === targetMonth) break
        const dir = !parsed || Number(parsed[1]) * 12 + Number(parsed[2]) < targetYear * 12 + targetMonth ? 'is-next' : 'is-prev'
        await evaluate(`(() => { const btn = ${schedDlgExpr} && ${schedDlgExpr}.querySelector('.period-inline-calendar .month-nav-btn.${dir}'); if (btn) btn.click(); return !!btn; })()`)
        await delay(60)
      }
      const prefix = `${targetYear}年${targetMonth}月${Number(iso.slice(8))}日`
      await realClick(`Array.from((${schedDlgExpr}.querySelectorAll('.period-inline-calendar .days button'))).find(b => (b.getAttribute('aria-label') || '').startsWith(${JSON.stringify(prefix)}))`, `${label}: pick ${iso}`)
      await until(`${label}: inline calendar closes and button shows date`, `!!(${schedDlgExpr} && ${schedDlgExpr}.querySelector('button[aria-label="${which}日期"]')) && ${schedDlgExpr}.querySelector('button[aria-label="${which}日期"]').textContent.trim() === ${JSON.stringify(iso)}`)
      await delay(60)
    }

    await realClick(`document.querySelector('nav.rail button[aria-label="任务"]')`, 'Section 5 return from month view to task view')
    await until('Section 5 task view restored with quick add', `!!document.getElementById('quick-add') && !document.querySelector('#sidebar.calendar-sidebar')`)
    await clickByText('#sidebar .nav-item', '所有', 'Section 5 navigate to 所有')
    await until('Section 5 所有 scope active with quick add', `document.querySelector('#view-name') && document.querySelector('#view-name').textContent === '所有' && !!document.getElementById('quick-add')`)
    await delay(150)

    // 5a. Timed cross-day period draft.
    const baseToday = server.today
    const pStartDay = shiftDayIso(baseToday, 5)
    const pEndDay = shiftDayIso(baseToday, 6)
    const preTimedDraftPosts = postTaskCount()
    await openQuickScheduleDialog('Quick add: click date button to open ScheduleDialog')
    const tabsInfo = await evaluate(`(() => {
      const tabs = Array.from(document.querySelectorAll('dialog.schedule-dialog[open] .date-tabs button'));
      return tabs.map(b => ({ text: (b.textContent || '').trim(), pressed: b.getAttribute('aria-pressed') }));
    })()`)
    record(tabsInfo.length === 2 && tabsInfo[0].text === '日期' && tabsInfo[1].text === '时间段',
      'Quick ScheduleDialog shows 日期 / 时间段 tabs', JSON.stringify(tabsInfo))

    await realClick(`Array.from(document.querySelectorAll('dialog.schedule-dialog[open] .date-tabs button')).find(b => (b.textContent || '').trim() === '时间段')`, 'Switch quick ScheduleDialog to 时间段')
    await until('时间段 range date buttons visible', `!!(${schedDlgExpr} && ${schedDlgExpr}.querySelector('button[aria-label="开始日期"]') && ${schedDlgExpr}.querySelector('button[aria-label="结束日期"]')) && !${schedDlgExpr}.querySelector('input[aria-label="开始日期"]')`)
    await pickPeriodDate('开始', pStartDay, 'Timed period start date')
    await pickPeriodDate('结束', pEndDay, 'Timed period end date')
    await setDateTimeInput('dialog.schedule-dialog[open] input[aria-label="开始时间"]', '09:15')
    await realClick(`${schedDlgExpr}.querySelector('button[aria-label="选择开始时间"]')`, 'Close start-time menu after typing start time')
    await until('Start-time menu closes', `!${schedDlgExpr}.querySelector('.period-time-menu')`)
    await realClick(`${schedDlgExpr}.querySelector('button[aria-label="选择结束时间"]')`, 'Open 48-item end-time dropdown')
    const timeMenuInfo = await evaluate(`(() => { const dlg = ${schedDlgExpr}; const menu = dlg && dlg.querySelector('.period-time-menu'); const start = dlg && dlg.querySelector('input[aria-label="开始时间"]'); const end = dlg && dlg.querySelector('input[aria-label="结束时间"]'); return { count: menu ? menu.querySelectorAll('button').length : 0, startType: start ? start.type : '', endType: end ? end.type : '' }; })()`)
    record(timeMenuInfo.count === 48 && timeMenuInfo.startType === 'text' && timeMenuInfo.endType === 'text',
      'Period clock fields are text inputs and the dropdown exposes 48 time choices', JSON.stringify(timeMenuInfo))
    await realClick(`Array.from(${schedDlgExpr}.querySelectorAll('.period-time-menu button')).find(b => (b.textContent || '').trim() === '17:30')`, 'Choose 17:30 from end-time dropdown')
    record(await evaluate(`(${schedDlgExpr}.querySelector('input[aria-label="结束时间"]')).value === '17:30'`),
      'End-time dropdown selection writes 17:30 into the text input')
    await delay(100)
    const postsBeforeTimedConfirm = postTaskCount()
    await screenshotRegion(schedDlgExpr, 'schedule-period-draft', 10)
    record(postsBeforeTimedConfirm === preTimedDraftPosts, 'Setting period fields alone (before 确定) issues zero POST /tasks')
    await realClick(`${schedDlgExpr}.querySelector('footer button.primary')`, 'Confirm timed period draft (确定)')
    await until('Quick ScheduleDialog closed after 确定', `!${schedDlgExpr}`)
    await delay(200)
    const timedDraftLabel = await evaluate(`(() => { const b = document.querySelector('form .quick-schedule'); return b ? b.textContent.trim() : ''; })()`)
    const expectedShort = iso => `${Number(iso.slice(5, 7))}月${Number(iso.slice(8))}日`
    const expectedTimedSummary = `${expectedShort(pStartDay)} 09:15–${expectedShort(pEndDay)} 17:30`
    record(timedDraftLabel === expectedTimedSummary && postTaskCount() === preTimedDraftPosts,
      'Timed period draft shows correct summary and POSTs zero /tasks before title Enter',
      `summary=${JSON.stringify(timedDraftLabel)}, posts=${postTaskCount() - preTimedDraftPosts}`)

    const timedQuickTitle = '门禁-快添跨日时间段'
    const preTimedCreatePosts = postTaskCount()
    await realClick(`document.getElementById('quick-add')`, 'Focus quick-add input for timed draft')
    await cdp.send('Input.insertText', { text: timedQuickTitle })
    await delay(80)
    await pressEnterReal()
    const createdTimedTask = await pollNode(() => server.state.tasks.find(t => t.title === timedQuickTitle), 8000)
    await delay(200)
    const timedPost = server.apiLog.slice().reverse().find(e => e.method === 'POST' && e.path === '/api/v1/tasks' && e.body && e.body.title === timedQuickTitle)
    const expectedStartMs = shanghaiMs(pStartDay, '09:15')
    const expectedDueMs = shanghaiMs(pEndDay, '17:30')
    record(
      postTaskCount() === preTimedCreatePosts + 1 && !!timedPost && !!createdTimedTask &&
        timedPost.body.allDayDate === null && timedPost.body.allDayEndDate === null &&
        timedPost.body.startAtUtcMs === expectedStartMs && timedPost.body.dueAtUtcMs === expectedDueMs &&
        createdTimedTask.startAtUtcMs === expectedStartMs && createdTimedTask.dueAtUtcMs === expectedDueMs,
      'Title Enter creates timed task with allDayDate:null, allDayEndDate:null, exact startAtUtcMs/dueAtUtcMs',
      `post=${JSON.stringify(timedPost && timedPost.body)}, countDelta=${postTaskCount() - preTimedCreatePosts}`,
    )
    record(
      await evaluate(`document.getElementById('quick-add').value === '' && document.querySelector('form .quick-schedule').textContent.trim() === ''`),
      'Quick-add draft and label reset after task creation',
    )

    // 5b. All-day multi-day range draft, plus 单日结束规范化 (end == start -> allDayEndDate: null).
    const aStartDay = shiftDayIso(baseToday, 10)
    const aEndDay = shiftDayIso(baseToday, 12)
    const preAllDayPosts = postTaskCount()
    await openQuickScheduleDialog('Quick add: reopen date button for all-day range')
    await realClick(`Array.from(document.querySelectorAll('dialog.schedule-dialog[open] .date-tabs button')).find(b => (b.textContent || '').trim() === '时间段')`, 'Switch all-day draft to 时间段')
    await until('All-day range inputs visible', `!!(${schedDlgExpr} && ${schedDlgExpr}.querySelector('.period-all-day input[type="checkbox"]'))`)
    const cbExpr = `${schedDlgExpr}.querySelector('.period-all-day input[type="checkbox"]')`
    const alreadyAllDay = await evaluate(`(${cbExpr}).checked`)
    if (!alreadyAllDay) await realClick(cbExpr, 'Check 全天 checkbox for all-day range')
    await delay(80)
    const timeDisabled = await evaluate(`(${schedDlgExpr}.querySelector('input[aria-label="开始时间"]')).disabled`)
    await pickPeriodDate('开始', aStartDay, 'All-day range start date')
    await pickPeriodDate('结束', aEndDay, 'All-day range end date')
    record(postTaskCount() === preAllDayPosts, 'All-day range draft before 确定 issues zero POST /tasks')
    await realClick(`${schedDlgExpr}.querySelector('footer button.primary')`, 'Confirm all-day range draft (确定)')
    await until('All-day range ScheduleDialog closed', `!${schedDlgExpr}`)
    await delay(120)
    const allDayLabel = await evaluate(`document.querySelector('form .quick-schedule').textContent.trim()`)
    const expectedAllDaySummary = `${expectedShort(aStartDay)}–${expectedShort(aEndDay)}`
    record(timeDisabled && allDayLabel === expectedAllDaySummary && postTaskCount() === preAllDayPosts,
      'All-day range draft disables clock inputs, shows range summary, and sends no POST before Enter',
      `timeDisabled=${timeDisabled}, summary=${allDayLabel}`)

    const allDayQuickTitle = '门禁-快添全天多日'
    await realClick(`document.getElementById('quick-add')`, 'Focus quick-add for all-day range task')
    await cdp.send('Input.insertText', { text: allDayQuickTitle })
    await pressEnterReal()
    await pollNode(() => server.state.tasks.find(t => t.title === allDayQuickTitle), 8000)
    const allDayPost = server.apiLog.slice().reverse().find(e => e.method === 'POST' && e.path === '/api/v1/tasks' && e.body && e.body.title === allDayQuickTitle)
    const allDayCreated = server.state.tasks.find(t => t.title === allDayQuickTitle)
    record(
      !!allDayPost && allDayPost.body.allDayDate === aStartDay && allDayPost.body.allDayEndDate === aEndDay &&
        allDayPost.body.startAtUtcMs === null && allDayPost.body.dueAtUtcMs === null &&
        !!allDayCreated && allDayCreated.allDayDate === aStartDay && allDayCreated.allDayEndDate === aEndDay,
      'All-day range task POST sends allDayDate / allDayEndDate and null timestamps',
      `post=${JSON.stringify(allDayPost && allDayPost.body)}`,
    )

    // Single-day normalization: start == end in 时间段+全天 emits allDayEndDate === null.
    const singleDay = shiftDayIso(baseToday, 14)
    await openQuickScheduleDialog('Quick add: reopen date button for single-day normalization')
    await realClick(`Array.from(document.querySelectorAll('dialog.schedule-dialog[open] .date-tabs button')).find(b => (b.textContent || '').trim() === '时间段')`, 'Switch single-day draft to 时间段')
    await until('Single-day period inputs visible', `!!(${schedDlgExpr} && ${schedDlgExpr}.querySelector('.period-all-day input'))`)
    const singleCb = `${schedDlgExpr}.querySelector('.period-all-day input')`
    if (!(await evaluate(`(${singleCb}).checked`))) await realClick(singleCb, 'Enable 全天 for single-day period')
    await delay(80)
    await pickPeriodDate('开始', singleDay, 'Single-day period start date')
    await pickPeriodDate('结束', singleDay, 'Single-day period end date')
    await realClick(`${schedDlgExpr}.querySelector('footer button.primary')`, 'Confirm single-day range draft')
    await until('Single-day ScheduleDialog closed', `!${schedDlgExpr}`)
    await delay(120)
    const singleSummary = await evaluate(`document.querySelector('form .quick-schedule').textContent.trim()`)
    const singleTitle = '门禁-快添单日全天规范化'
    await realClick(`document.getElementById('quick-add')`, 'Focus quick-add for single-day normalization')
    await cdp.send('Input.insertText', { text: singleTitle })
    await pressEnterReal()
    await pollNode(() => server.state.tasks.find(t => t.title === singleTitle), 8000)
    const singlePost = server.apiLog.slice().reverse().find(e => e.method === 'POST' && e.path === '/api/v1/tasks' && e.body && e.body.title === singleTitle)
    record(
      !!singlePost && singlePost.body.allDayDate === singleDay && singlePost.body.allDayEndDate === null && singleSummary === expectedShort(singleDay),
      'Single-day period draft normalizes allDayEndDate to null',
      `summary=${singleSummary}, post=${JSON.stringify(singlePost && singlePost.body)}`,
    )

    // 5c. Existing task row .row-date: minimal PATCH, end<start rejection, 清除.
    // Quick draft 清除: setting a draft then clicking 清除 resets draft and summary with zero POST /tasks.
    const preQuickClearPosts = postTaskCount()
    await openQuickScheduleDialog('Quick add: open date dialog to test draft 清除')
    await realClick(`${schedDlgExpr}.querySelector('.date-shortcuts button[aria-label="明天"]')`, 'Pick 明天 in quick DateGrid')
    await realClick(`${schedDlgExpr}.querySelector('footer button.primary')`, 'Confirm 明天 draft via 确定')
    await until('Quick 明天 draft ScheduleDialog closes', `!${schedDlgExpr}`)
    await delay(100)
    const tomorrowDraftLabel = await evaluate(`document.querySelector('form .quick-schedule').textContent.trim()`)
    await openQuickScheduleDialog('Reopen quick date dialog to click 清除')
    await realClick(`${schedDlgExpr}.querySelector('button.schedule-clear')`, 'Click 清除 on quick draft')
    await until('Quick draft ScheduleDialog closes on 清除', `!${schedDlgExpr}`)
    await delay(120)
    const afterQuickClearLabel = await evaluate(`document.querySelector('form .quick-schedule').textContent.trim()`)
    record(
      tomorrowDraftLabel.length > 0 && afterQuickClearLabel === '' && postTaskCount() === preQuickClearPosts,
      'Quick draft 清除 resets summary to unset and emits zero POST /tasks',
      `before=${tomorrowDraftLabel}, after=${afterQuickClearLabel}`,
    )

    const ensureRowVisible = async (title) => {
      // Search scope is the deterministic way to surface any task regardless of list/date/starred groups.
      await clickByText('#sidebar .nav-item', '所有', `Navigate to 所有 before selecting ${title}`)
      await until('所有 view active for row lookup', `document.querySelector('#view-name') && document.querySelector('#view-name').textContent === '所有'`)
      await delay(120)
      const found = await evaluate(`Array.from(document.querySelectorAll('.task-row')).some(r => (r.textContent || '').indexOf(${JSON.stringify(title)}) !== -1)`)
      if (found) return
      await clickSelector('nav.rail button[aria-label="搜索"]', `Open SearchPalette to locate ${title}`)
      await until('SearchPalette open', `!!document.querySelector('.search-palette input')`)
      await setInputValue('.search-palette input', title, `Type ${title} in SearchPalette`)
      await until(`Palette option for ${title}`, `Array.from(document.querySelectorAll('#palette-results [role="option"]')).some(o => (o.textContent || '').indexOf(${JSON.stringify(title)}) !== -1)`)
      await clickByText('#palette-results [role="option"] button', title, `Select ${title} from SearchPalette`)
      await until(`Detail opened for ${title}`, `!!document.querySelector('.detail input.title-input') && document.querySelector('.detail input.title-input').value === ${JSON.stringify(title)}`)
      await realClick(`document.querySelector('.detail .close-detail')`, `Close detail pane after ${title}`)
      await delay(150)
    }
    // Add a persistent date to ctx-a2 (same inbox list, visible in 所有) and use its .row-date button.
    await ensureRowVisible('门禁-右键乙')
    const rowDateSel = `Array.from(document.querySelectorAll('.task-row')).find(r => (r.textContent || '').indexOf('门禁-右键乙') !== -1).querySelector('button.row-date')`
    await realClick(rowDateSel, 'Open ScheduleDialog from existing task .row-date')
    await until('Existing task ScheduleDialog opens', `!!${schedDlgExpr}`)

    // Initially all-day tomorrow -> switch to 时间段, uncheck 全天, and set a valid timed range, then save via 确定.
    await realClick(`Array.from(document.querySelectorAll('dialog.schedule-dialog[open] .date-tabs button')).find(b => (b.textContent || '').trim() === '时间段')`, 'Existing task: switch to 时间段')
    await until('Existing task period date buttons visible', `!!(${schedDlgExpr} && ${schedDlgExpr}.querySelector('button[aria-label="开始日期"]') && ${schedDlgExpr}.querySelector('button[aria-label="结束日期"]'))`)
    const ctxAllDayCb = `${schedDlgExpr}.querySelector('.period-all-day input')`
    if (await evaluate(`(${ctxAllDayCb}).checked`)) await realClick(ctxAllDayCb, 'Uncheck 全天 to edit timed period on existing task')
    await delay(80)
    const ctxA2 = server.state.tasks.find(t => t.id === 'ctx-a2')
    const ctxA2Before = JSON.parse(JSON.stringify(ctxA2))
    const ctxStart = shiftDayIso(baseToday, 2)
    const ctxEnd = shiftDayIso(baseToday, 3)
    await pickPeriodDate('开始', ctxStart, 'Existing period start date')
    await pickPeriodDate('结束', ctxEnd, 'Existing period end date')
    await setDateTimeInput('dialog.schedule-dialog[open] input[aria-label="开始时间"]', '08:30')
    await setDateTimeInput('dialog.schedule-dialog[open] input[aria-label="结束时间"]', '10:00')
    const preCtxA2Patches = patchCountFor('ctx-a2')
    await realClick(`${schedDlgExpr}.querySelector('footer button.primary')`, 'Save existing task period via 确定')
    await until('Existing task ScheduleDialog closes after save', `!${schedDlgExpr}`)
    await pollNode(() => patchCountFor('ctx-a2') === preCtxA2Patches + 1, 5000)
    const ctxPatch = server.apiLog.slice().reverse().find(e => e.method === 'PATCH' && e.path === '/api/v1/tasks/ctx-a2')
    const ctxAfter = server.state.tasks.find(t => t.id === 'ctx-a2')
    record(
      !!ctxPatch && JSON.stringify(Object.keys(ctxPatch.body).sort()) === JSON.stringify(['allDayDate', 'dueAtUtcMs', 'revision', 'startAtUtcMs']) &&
        ctxPatch.body.revision === ctxA2Before.revision &&
        ctxPatch.body.allDayDate === null &&
        ctxPatch.body.startAtUtcMs === shanghaiMs(ctxStart, '08:30') && ctxPatch.body.dueAtUtcMs === shanghaiMs(ctxEnd, '10:00') &&
        ctxAfter.startAtUtcMs === shanghaiMs(ctxStart, '08:30') && ctxAfter.dueAtUtcMs === shanghaiMs(ctxEnd, '10:00'),
      'Existing task period save sends revision-minimal schedule PATCH (allDayDate:null + startAt/dueAt + revision only)',
      `patch=${JSON.stringify(ctxPatch && ctxPatch.body)}`,
    )

    // 5d. Reminder subpage: cancel reverts with zero writes; first 确定 keeps draft, main 确定 saves one PATCH.
    const openReminderPage = async label => {
      await realClick(`Array.from(document.querySelectorAll('dialog.schedule-dialog[open] .date-entries > button')).find(b => (b.textContent || '').trim().startsWith('提醒'))`, label)
      await until(`${label}: reminder page opens`, `document.querySelectorAll('dialog.schedule-dialog[open] .reminder-presets button').length >= 6`)
    }
    await realClick(rowDateSel, 'Reopen existing task for reminder cancel test')
    await until('ScheduleDialog open for reminder cancel test', `!!${schedDlgExpr}`)
    const writeRequestCount = () => server.apiLog.filter(e => e.method !== 'GET').length
    const preReminderCancelLog = writeRequestCount()
    const preReminderCancelPatches = patchCountFor('ctx-a2')
    await openReminderPage('Open reminder subpage on existing task')
    const reminderPresetInfo = await evaluate(`(() => {
      const dlg = document.querySelector('dialog.schedule-dialog[open]');
      const labels = Array.from(dlg.querySelectorAll('.reminder-presets button')).filter(b => b.offsetParent !== null).map(b => (b.textContent || '').trim());
      const toggle = dlg.querySelector('.continuous-toggle input');
      return { labels, toggleDisabled: toggle ? toggle.disabled : null, hasBeijing: (dlg.textContent || '').includes('北京时间') };
    })()`)
    record(
      ['准时', '提前5分钟', '提前15分钟', '提前30分钟', '提前1小时', '提前1天'].every(l => reminderPresetInfo.labels.includes(l)) &&
        reminderPresetInfo.toggleDisabled === true && !reminderPresetInfo.hasBeijing,
      'Timed reminder presets cover 准时/5/15/30分钟/1小时/1天, 持续提醒 disabled with no reminders, no 北京时间',
      JSON.stringify(reminderPresetInfo),
    )
    await realClick(`Array.from(document.querySelectorAll('dialog.schedule-dialog[open] .reminder-presets button')).find(b => (b.textContent || '').trim() === '提前15分钟')`, 'Select 提前15分钟 in reminder subpage')
    await delay(60)
    await realClick(`${schedDlgExpr}.querySelector('.continuous-toggle input')`, 'Toggle 持续提醒 before cancelling reminder subpage')
    await delay(60)
    await realClick(`${schedDlgExpr}.querySelector('footer button.plain')`, 'Cancel reminder subpage')
    await until('Reminder subpage cancels back to date page', `!!(${schedDlgExpr} && ${schedDlgExpr}.querySelector('.date-tabs'))`)
    record(
      writeRequestCount() === preReminderCancelLog && patchCountFor('ctx-a2') === preReminderCancelPatches,
      'Cancelling reminder edits sends zero write requests',
      `writeDelta=${writeRequestCount() - preReminderCancelLog}, patchDelta=${patchCountFor('ctx-a2') - preReminderCancelPatches}`,
    )
    await openReminderPage('Reopen reminder subpage after cancel')
    const afterCancelState = await evaluate(`(() => {
      const dlg = document.querySelector('dialog.schedule-dialog[open]');
      const toggle = dlg.querySelector('.continuous-toggle input');
      return {
        pressed: Array.from(dlg.querySelectorAll('.reminder-presets button')).filter(b => b.getAttribute('aria-pressed') === 'true').map(b => (b.textContent || '').trim()),
        rows: dlg.querySelectorAll('.reminders li').length,
        toggleChecked: toggle ? toggle.checked : null,
      };
    })()`)
    record(
      afterCancelState.pressed.length === 0 && afterCancelState.rows === 0 && afterCancelState.toggleChecked === false,
      'Cancelled reminder selection and continuous flag restore to prior state',
      JSON.stringify(afterCancelState),
    )
    await realClick(`${schedDlgExpr}.querySelector('footer button.plain')`, 'Cancel reminder subpage again to return to date page')
    await until('Date page visible for no-op confirm', `!!(${schedDlgExpr} && ${schedDlgExpr}.querySelector('.date-tabs'))`)
    await realClick(`${schedDlgExpr}.querySelector('footer button.primary')`, 'Confirm existing task with unchanged reminder draft')
    await until('Unchanged ScheduleDialog closes without PATCH', `!${schedDlgExpr}`)
    record(patchCountFor('ctx-a2') === preReminderCancelPatches,
      'Main 确定 after cancelled reminder draft issues zero PATCH')

    await realClick(rowDateSel, 'Reopen existing task for reminder save test')
    await until('ScheduleDialog open for reminder save test', `!!${schedDlgExpr}`)
    const preReminderSavePatches = patchCountFor('ctx-a2')
    const preReminderSaveLog = writeRequestCount()
    await openReminderPage('Open reminder subpage for save test')
    await realClick(`Array.from(document.querySelectorAll('dialog.schedule-dialog[open] .reminder-presets button')).find(b => (b.textContent || '').trim() === '提前15分钟')`, 'Select 提前15分钟 for save')
    await realClick(`Array.from(document.querySelectorAll('dialog.schedule-dialog[open] .reminder-presets button')).find(b => (b.textContent || '').trim() === '提前1小时')`, 'Select 提前1小时 for save')
    await delay(60)
    const continuousEnabledAfterSelect = await evaluate(`!!(${schedDlgExpr} && ${schedDlgExpr}.querySelector('.continuous-toggle input')) && !${schedDlgExpr}.querySelector('.continuous-toggle input').disabled`)
    await realClick(`${schedDlgExpr}.querySelector('.continuous-toggle input')`, 'Toggle 持续提醒 on for save')
    const continuousChecked = await evaluate(`(${schedDlgExpr}.querySelector('.continuous-toggle input')).checked`)
    await realClick(`${schedDlgExpr}.querySelector('footer button.primary')`, 'First reminder 确定 keeps draft and returns to date page')
    await until('Reminder subpage confirm returns to date page', `!!(${schedDlgExpr} && ${schedDlgExpr}.querySelector('.date-tabs'))`)
    const afterFirstConfirmPatches = patchCountFor('ctx-a2')
    const afterFirstConfirmLog = writeRequestCount()
    const mainReminderSummary = await evaluate(`(() => {
      const btn = Array.from(document.querySelectorAll('dialog.schedule-dialog[open] .date-entries > button')).find(b => (b.textContent || '').trim().startsWith('提醒'));
      return btn ? (btn.querySelector('small') ? btn.querySelector('small').textContent.trim() : btn.textContent.trim()) : '';
    })()`)
    record(
      continuousEnabledAfterSelect && continuousChecked && afterFirstConfirmPatches === preReminderSavePatches &&
        afterFirstConfirmLog === preReminderSaveLog && mainReminderSummary === '提前15分钟、提前1小时',
      'First reminder 确定 keeps draft in main card with zero write requests',
      JSON.stringify({ continuousEnabledAfterSelect, continuousChecked, mainReminderSummary, logDelta: afterFirstConfirmLog - preReminderSaveLog }),
    )
    await openReminderPage('Reopen reminder subpage to verify retained draft')
    const retainedReminderState = await evaluate(`(() => {
      const dlg = document.querySelector('dialog.schedule-dialog[open]');
      const toggle = dlg.querySelector('.continuous-toggle input');
      return {
        pressed: Array.from(dlg.querySelectorAll('.reminder-presets button')).filter(b => b.getAttribute('aria-pressed') === 'true').map(b => (b.textContent || '').trim()),
        rows: dlg.querySelectorAll('.reminders li').length,
        toggleChecked: toggle ? toggle.checked : null,
      };
    })()`)
    record(
      JSON.stringify(retainedReminderState.pressed.slice().sort()) === JSON.stringify(['提前15分钟', '提前1小时'].sort()) &&
        retainedReminderState.rows === 2 && retainedReminderState.toggleChecked === true,
      'Confirmed reminder selections and 持续提醒 remain in reminder draft on reopen',
      JSON.stringify(retainedReminderState),
    )
    await realClick(`${schedDlgExpr}.querySelector('footer button.primary')`, 'Second reminder 确定 returns to main card')
    await until('Second reminder confirm returns to date page', `!!(${schedDlgExpr} && ${schedDlgExpr}.querySelector('.date-tabs'))`)
    await realClick(`${schedDlgExpr}.querySelector('footer button.primary')`, 'Main 确定 saves reminders and continuous flag')
    await until('ScheduleDialog closes after reminder save', `!${schedDlgExpr}`)
    await pollNode(() => patchCountFor('ctx-a2') === preReminderSavePatches + 1, 5000)
    await delay(150)
    const reminderPatch = server.apiLog.slice().reverse().find(e => e.method === 'PATCH' && e.path === '/api/v1/tasks/ctx-a2')
    const expectedReminder15 = shanghaiMs(ctxEnd, '10:00') - 15 * 60000
    const expectedReminder60 = shanghaiMs(ctxEnd, '10:00') - 60 * 60000
    const ctxReminderAfter = server.state.tasks.find(t => t.id === 'ctx-a2')
    record(
      patchCountFor('ctx-a2') === preReminderSavePatches + 1 && !!reminderPatch &&
        JSON.stringify(Object.keys(reminderPatch.body).sort()) === JSON.stringify(['continuousReminder', 'reminders', 'revision']) &&
        reminderPatch.body.continuousReminder === true && Array.isArray(reminderPatch.body.reminders) &&
        reminderPatch.body.reminders.length === 2 &&
        reminderPatch.body.reminders.every(row => Object.keys(row).length === 1 && typeof row.triggerAtUtcMs === 'number') &&
        reminderPatch.body.reminders.some(row => row.triggerAtUtcMs === expectedReminder15) &&
        reminderPatch.body.reminders.some(row => row.triggerAtUtcMs === expectedReminder60) &&
        ctxReminderAfter.continuousReminder === true && ctxReminderAfter.reminders.length === 2,
      'Main 确定 sends exactly one complete reminders+continuousReminder PATCH',
      `patch=${JSON.stringify(reminderPatch && reminderPatch.body)}`,
    )

    // 5e. Advanced recurrence builds a real RRULE and saves it in one PATCH.
    await realClick(rowDateSel, 'Reopen existing task for advanced recurrence test')
    await until('ScheduleDialog open for advanced recurrence test', `!!${schedDlgExpr}`)
    const preAdvancedPatches = patchCountFor('ctx-a2')
    await realClick(`Array.from(document.querySelectorAll('dialog.schedule-dialog[open] .date-entries > button')).find(b => (b.textContent || '').trim().startsWith('重复'))`, 'Open recurrence subpage for advanced rule')
    await until('Recurrence subpage open for advanced rule', `!!(${schedDlgExpr} && ${schedDlgExpr}.querySelector('.repeat-page'))`)
    await realClick(`Array.from(document.querySelectorAll('dialog.schedule-dialog[open] .repeat-page > button')).find(b => (b.textContent || '').trim() === '自定义')`, 'Open advanced recurrence editor')
    await until('Advanced recurrence editor visible', `!!(${schedDlgExpr} && ${schedDlgExpr}.querySelector('.repeat-advanced input[aria-label="重复间隔"]'))`)
    await setDateTimeInput('dialog.schedule-dialog[open] input[aria-label="重复间隔"]', '2')
    await selectByValue('dialog.schedule-dialog[open] select[aria-label="重复单位"]', 'WEEKLY', 'Select 周 unit for advanced recurrence')
    const wantedWeekdays = ['周一', '周三', '周五']
    await evaluate(`(() => {
      const dlg = document.querySelector('dialog.schedule-dialog[open]');
      for (const btn of dlg.querySelectorAll('.repeat-weekdays button')) {
        const text = (btn.textContent || '').trim();
        const want = ${JSON.stringify(wantedWeekdays)}.includes(text);
        if (want !== (btn.getAttribute('aria-pressed') === 'true')) btn.click();
      }
      return true;
    })()`)
    await until('Advanced recurrence weekdays selected', `(() => { const btns = Array.from(document.querySelectorAll('dialog.schedule-dialog[open] .repeat-weekdays button')); const wanted = ${JSON.stringify(wantedWeekdays)}; return btns.length === 7 && btns.every(b => (b.getAttribute('aria-pressed') === 'true') === wanted.includes((b.textContent || '').trim())); })()`)
    const skipHolidayCb = `${schedDlgExpr}.querySelector('.repeat-advanced input[type="checkbox"]')`
    if (!(await evaluate(`(${skipHolidayCb}).checked`))) await realClick(skipHolidayCb, 'Check 跳过法定节假日')
    await realClick(`${schedDlgExpr}.querySelector('footer button.primary')`, 'Confirm advanced recurrence rule')
    await until('Advanced recurrence returns to date page', `!!(${schedDlgExpr} && ${schedDlgExpr}.querySelector('.date-tabs'))`)
    const repeatSummaryText = await evaluate(`(() => {
      const btn = Array.from(document.querySelectorAll('dialog.schedule-dialog[open] .date-entries > button')).find(b => (b.textContent || '').trim().startsWith('重复'));
      return btn ? (btn.querySelector('small') ? btn.querySelector('small').textContent.trim() : btn.textContent.trim()) : '';
    })()`)
    record(patchCountFor('ctx-a2') === preAdvancedPatches && repeatSummaryText.includes('每 2 周'),
      'Advanced recurrence 确定 keeps generated rule in main draft with zero PATCH',
      `summary=${JSON.stringify(repeatSummaryText)}`)
    const expectedAdvancedRule = 'RRULE:FREQ=WEEKLY;INTERVAL=2;BYDAY=MO,WE,FR;TT_SKIP=HOLIDAY'
    await realClick(`${schedDlgExpr}.querySelector('footer button.primary')`, 'Main 确定 saves advanced recurrence')
    await until('ScheduleDialog closes after advanced recurrence save', `!${schedDlgExpr}`)
    await pollNode(() => patchCountFor('ctx-a2') === preAdvancedPatches + 1, 5000)
    await delay(150)
    const advancedPatch = server.apiLog.slice().reverse().find(e => e.method === 'PATCH' && e.path === '/api/v1/tasks/ctx-a2')
    record(
      !!advancedPatch && JSON.stringify(Object.keys(advancedPatch.body).sort()) === JSON.stringify(['recurrence', 'revision']) &&
        advancedPatch.body.recurrence === expectedAdvancedRule &&
        server.state.tasks.find(t => t.id === 'ctx-a2').recurrence === expectedAdvancedRule,
      'Advanced recurrence PATCH sends exact generated RRULE',
      `patch=${JSON.stringify(advancedPatch && advancedPatch.body)}`,
    )

    // 开始晚于结束 -> reject with message, dialog stays open, zero new PATCH.
    await realClick(rowDateSel, 'Reopen existing task ScheduleDialog for invalid-range check')
    await until('ScheduleDialog reopened for invalid range', `!!${schedDlgExpr}`)
    await until('Invalid-range period date buttons visible', `!!(${schedDlgExpr} && ${schedDlgExpr}.querySelector('button[aria-label="开始日期"]') && ${schedDlgExpr}.querySelector('button[aria-label="结束日期"]'))`)
    if (await evaluate(`(${ctxAllDayCb}).checked`)) await realClick(ctxAllDayCb, 'Ensure 全天 unchecked for invalid time-range check')
    await pickPeriodDate('开始', shiftDayIso(baseToday, 9), 'Invalid-range start date')
    await pickPeriodDate('结束', shiftDayIso(baseToday, 8), 'Invalid-range end date')
    await setDateTimeInput('dialog.schedule-dialog[open] input[aria-label="开始时间"]', '15:00')
    await setDateTimeInput('dialog.schedule-dialog[open] input[aria-label="结束时间"]', '09:00')
    const preRejectPatches = patchCountFor('ctx-a2')
    const revBeforeReject = server.state.tasks.find(t => t.id === 'ctx-a2').revision
    await realClick(`${schedDlgExpr}.querySelector('footer button.primary')`, 'Click 确定 on start-later-than-end')
    await delay(400)
    const rejectInfo = await evaluate(`(() => ({
      open: !!document.querySelector('dialog.schedule-dialog[open]'),
      alert: Array.from(document.querySelectorAll('dialog.schedule-dialog[open] [role="alert"]')).map(e => e.textContent.trim()).join('|'),
    }))()`)
    record(
      rejectInfo.open && rejectInfo.alert.includes('开始时间不能晚于截止时间') &&
        patchCountFor('ctx-a2') === preRejectPatches && server.state.tasks.find(t => t.id === 'ctx-a2').revision === revBeforeReject,
      'Start later than end is rejected client-side (alert shown, dialog stays open, zero PATCH)',
      JSON.stringify(rejectInfo),
    )

    // 清除: clears date/period fields, recurrence, reminders and continuous flag in a single PATCH and closes dialog.
    await realClick(`${schedDlgExpr}.querySelector('button.schedule-clear')`, 'Click 清除 in existing task ScheduleDialog')
    await until('ScheduleDialog closes after 清除', `!${schedDlgExpr}`)
    await pollNode(() => patchCountFor('ctx-a2') > preRejectPatches, 5000)
    const clearPatch = server.apiLog.slice().reverse().find(e => e.method === 'PATCH' && e.path === '/api/v1/tasks/ctx-a2')
    const ctxCleared = server.state.tasks.find(t => t.id === 'ctx-a2')
    record(
      !!clearPatch && JSON.stringify(Object.keys(clearPatch.body).sort()) === JSON.stringify(['continuousReminder', 'dueAtUtcMs', 'recurrence', 'reminders', 'revision', 'startAtUtcMs']) &&
        clearPatch.body.startAtUtcMs === null && clearPatch.body.dueAtUtcMs === null &&
        clearPatch.body.recurrence === 'none' && clearPatch.body.continuousReminder === false &&
        Array.isArray(clearPatch.body.reminders) && clearPatch.body.reminders.length === 0 &&
        ctxCleared.allDayDate === null && ctxCleared.allDayEndDate === null && ctxCleared.startAtUtcMs === null && ctxCleared.dueAtUtcMs === null &&
        ctxCleared.recurrence === 'none' && ctxCleared.reminders.length === 0 && ctxCleared.continuousReminder === false &&
        !(await evaluate(`Array.from(document.querySelectorAll('.task-row')).some(r => (r.textContent || '').indexOf('门禁-右键乙') !== -1 && r.querySelector('.row-date'))`)),
      '清除 sends single reset PATCH clearing schedule/recurrence/reminders and removes row date button',
      `patch=${JSON.stringify(clearPatch && clearPatch.body)}`,
    )

    // Existing all-day-range task clear (ctx-a10 has allDayDate/allDayEndDate/recurrence/reminder):
    // verify minimal diff clears those fields plus complete reminders array.
    await ensureRowVisible('门禁-右键癸')
    const a10RowDateSel = `Array.from(document.querySelectorAll('.task-row')).find(r => (r.textContent || '').indexOf('门禁-右键癸') !== -1).querySelector('button.row-date')`
    await realClick(a10RowDateSel, 'Open ScheduleDialog from all-day-range task .row-date')
    await until('All-day-range existing ScheduleDialog opens', `!!${schedDlgExpr}`)
    await realClick(`${schedDlgExpr}.querySelector('button.schedule-clear')`, 'Click 清除 on all-day-range task')
    await until('All-day-range ScheduleDialog closes after 清除', `!${schedDlgExpr}`)
    await pollNode(() => server.state.tasks.find(t => t.id === 'ctx-a10').allDayDate === null, 5000)
    const a10ClearPatch = server.apiLog.slice().reverse().find(e => e.method === 'PATCH' && e.path === '/api/v1/tasks/ctx-a10')
    const a10Cleared = server.state.tasks.find(t => t.id === 'ctx-a10')
    record(
      !!a10ClearPatch && JSON.stringify(Object.keys(a10ClearPatch.body).sort()) === JSON.stringify(['allDayDate', 'allDayEndDate', 'recurrence', 'reminders', 'revision']) &&
        a10ClearPatch.body.allDayDate === null && a10ClearPatch.body.allDayEndDate === null &&
        a10ClearPatch.body.recurrence === 'none' && Array.isArray(a10ClearPatch.body.reminders) && a10ClearPatch.body.reminders.length === 0 &&
        a10Cleared.allDayDate === null && a10Cleared.allDayEndDate === null && a10Cleared.recurrence === 'none' &&
        a10Cleared.reminders.length === 0 && a10Cleared.continuousReminder === false,
      'All-day range 清除 PATCH clears allDayDate/allDayEndDate/recurrence and reminders',
      `patch=${JSON.stringify(a10ClearPatch && a10ClearPatch.body)}`,
    )
    // Restore ctx-a10 range + reminder so 创建副本 tests clone with range/checklist/tags.
    const restoreResponse = await fetch(server.origin + '/api/v1/tasks/ctx-a10', {
      method: 'PATCH',
      headers: { Authorization: 'Bearer ' + FIXED_TOKEN, 'Content-Type': 'application/json' },
      body: JSON.stringify({
        revision: a10Cleared.revision,
        allDayDate: shiftDayIso(baseToday, 20), allDayEndDate: shiftDayIso(baseToday, 22), recurrence: 'weekly',
        reminders: [{ triggerAtUtcMs: shanghaiMs(shiftDayIso(baseToday, 20), '08:30') }],
      }),
    }).then(r => r.json())
    const a10Restored = server.state.tasks.find(t => t.id === 'ctx-a10')
    record(
      !!restoreResponse && !!restoreResponse.task && a10Restored.allDayDate === shiftDayIso(baseToday, 20) &&
        a10Restored.recurrence === 'weekly' && a10Restored.reminders.length === 1 &&
        a10Restored.reminders[0].triggerAtUtcMs === shanghaiMs(shiftDayIso(baseToday, 20), '08:30'),
      'Synthetic restore of ctx-a10 range and reminder persisted',
      JSON.stringify(restoreResponse && restoreResponse.task && { allDayDate: restoreResponse.task.allDayDate, reminders: restoreResponse.task.reminders }),
    )
    const getBeforeRefresh = server.apiLog.filter(e => e.method === 'GET' && e.path === '/api/v1/tasks').length
    await realClick(`document.querySelector('.task-header summary[aria-label="清单选项"]')`, 'Open list options to refresh UI store after restore')
    await delay(120)
    await clickByText('.task-header details.menu[open] .popup button', '刷新', 'Refresh UI snapshot after direct restore')
    await pollNode(() => server.apiLog.filter(e => e.method === 'GET' && e.path === '/api/v1/tasks').length > getBeforeRefresh, 5000)
    await delay(150)
    await ensureRowVisible('门禁-右键癸')

    // ------------------------------------------------------------------
    // 6. Task context menu: real right-click / Shift+F10, date shortcuts,
    //    4 priority levels (state + command), subtask, parent, pin/unpin,
    //    abandon/restore, move submenu, tags dialog, duplicate, copyLink,
    //    task<->note convert, delete; Esc layered close + focus restore +
    //    fixed submenu inside viewport.
    // ------------------------------------------------------------------
    const rootMenuExpr = `.tasks .context-surface[role="menu"]:not(.context-submenu)`
    const subMenuExpr = `${rootMenuExpr} .context-submenu`

    const closeDetailViaEsc = async () => {
      await evaluate(`(() => { if (document.activeElement && document.activeElement.blur) document.activeElement.blur(); return true })()`)
      await dispatchKey('Escape', 'Escape', 27)
      await delay(120)
    }
    await closeDetailViaEsc()
    await clickByText('#sidebar .nav-item', '所有', 'Context menu setup: navigate to 所有')
    await until('Context menu setup: 所有 scope active', `document.querySelector('#view-name') && document.querySelector('#view-name').textContent === '所有'`)
    await delay(150)
    await evaluate(`(() => {
      window.__KL78_ORIG_CONFIRM__ = window.confirm;
      window.__KL78_CONFIRMS__ = [];
      window.confirm = function (msg) { window.__KL78_CONFIRMS__.push(String(msg)); return true; };
      return true;
    })()`)

    const archiveListRow = `Array.from(document.querySelectorAll('#sidebar button.nav-item')).find(e => (e.textContent || '').indexOf(${JSON.stringify(listName)}) !== -1)`
    await evaluate(`(() => { const row = ${archiveListRow}; if (row) row.dispatchEvent(new MouseEvent('contextmenu', { bubbles: true, cancelable: true, clientX: 240, clientY: 400, button: 2 })); return !!row })()`)
    await until('List context menu exposes archive', `Array.from(document.querySelectorAll('.context-surface [role="menuitem"]')).some(b => (b.textContent || '').trim() === '归档清单')`)
    await clickByText('.context-surface [role="menuitem"]', '归档清单', 'Archive list from sidebar context menu')
    await pollNode(() => server.state.lists.find(l => l.id === savedList.id)?.archived === true, 5000)
    record(server.apiLog.some(e => e.method === 'PATCH' && e.path === `/api/v1/lists/${savedList.id}` && e.body && e.body.archived === true),
      'Sidebar archive sends the existing archived-list command')
    await until('Archived list group contains archived list', `Array.from(document.querySelectorAll('#sidebar .archived')).some(e => (e.textContent || '').indexOf(${JSON.stringify(listName)}) !== -1)`)
    const archivedRow = `Array.from(document.querySelectorAll('#sidebar .archived')).find(e => (e.textContent || '').indexOf(${JSON.stringify(listName)}) !== -1)`
    await evaluate(`(() => { const row = ${archivedRow}; if (row) row.dispatchEvent(new MouseEvent('contextmenu', { bubbles: true, cancelable: true, clientX: 240, clientY: 400, button: 2 })); return !!row })()`)
    await until('Archived list context menu exposes unarchive', `Array.from(document.querySelectorAll('.context-surface [role="menuitem"]')).some(b => (b.textContent || '').trim() === '取消归档')`)
    await clickByText('.context-surface [role="menuitem"]', '取消归档', 'Unarchive list from sidebar context menu')
    await pollNode(() => server.state.lists.find(l => l.id === savedList.id)?.archived === false, 5000)
    record(server.apiLog.some(e => e.method === 'PATCH' && e.path === `/api/v1/lists/${savedList.id}` && e.body && e.body.archived === false),
      'Sidebar unarchive sends archived:false without a delete or task rewrite')

    const rowSelectorFor = id => `document.querySelector('.task-row[data-task-id=${JSON.stringify(id)}]') || Array.from(document.querySelectorAll('.task-row')).find(r => { const b = r.querySelector('.task-title'); return b && (b.textContent || '').trim() === (window.__KL78_TITLES__ && window.__KL78_TITLES__[${JSON.stringify(id)}] || ''); })`
    // Keep a title map in page context so row lookup works by exact title text.
    const syncTitleMap = () => evaluate(`window.__KL78_TITLES__ = ${JSON.stringify(Object.fromEntries(server.state.tasks.map(t => [t.id, t.title])))}, true`)
    await syncTitleMap()

    const rowByIdExpr = id => `(window.__KL78_TITLES__ && window.__KL78_TITLES__[${JSON.stringify(id)}] ? Array.from(document.querySelectorAll('.task-row')).find(r => { const b = r.querySelector('.task-title'); return b && (b.textContent || '').trim() === window.__KL78_TITLES__[${JSON.stringify(id)}]; }) : null)`

    const rightClickContext = async (point, label) => {
      await cdp.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: point.x, y: point.y })
      await cdp.send('Input.dispatchMouseEvent', { type: 'mousePressed', x: point.x, y: point.y, button: 'right', clickCount: 1 })
      await cdp.send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: point.x, y: point.y, button: 'right', clickCount: 1 })
      await until(`${label}: context menu opens`, `!!document.querySelector(${JSON.stringify(rootMenuExpr)})`, 5000)
      await delay(80)
      record(await evaluate(`!!document.querySelector(${JSON.stringify(rootMenuExpr)})`), label)
    }
    const rightClickRow = async (id, label, coords = null) => {
      await ensureRowVisibleForContext(id)
      await syncTitleMap()
      const point = await evaluate(`(() => {
        const row = ${rowByIdExpr(id)};
        if (!row) return null;
        row.scrollIntoView({ block: 'center' });
        const r = row.getBoundingClientRect();
        return { x: Math.round(${coords ? 'r.left + ' + coords.dx : 'r.left + 40'}), y: Math.round(${coords ? 'r.top + ' + coords.dy : 'r.top + r.height / 2'}) };
      })()`)
      if (!point) { record(false, label, `row ${id} not rendered in current scope`); return }
      await rightClickContext(point, label)
    }

    const ensureRowVisibleForContext = async (id) => {
      await evaluate(`document.activeElement && document.activeElement.blur()`)
      const visibleNow = await evaluate(`Array.from(document.querySelectorAll('.task-row .task-title')).some(b => (b.textContent || '').trim() === ${JSON.stringify('__never__')} || false)`)
      void visibleNow
      const currentTitles = await evaluate(`Array.from(document.querySelectorAll('.task-row .task-title')).map(b => (b.textContent || '').trim())`)
      const title = server.state.tasks.find(t => t.id === id)?.title || ''
      if (currentTitles.includes(title)) return
      await clickByText('#sidebar .nav-item', '所有', `Context: switch to 所有 to see task ${id}`)
      await until('Context: 所有 view active', `document.querySelector('#view-name') && document.querySelector('#view-name').textContent === '所有'`)
      await delay(120)
      const inAll = await evaluate(`Array.from(document.querySelectorAll('.task-row .task-title')).some(b => (b.textContent || '').trim() === ${JSON.stringify(title)})`)
      if (!inAll) {
        await clickByText('#sidebar .nav-item', '收集箱', `Context: switch to 收集箱 to see task ${id}`)
        await until('Context: 收集箱 view active', `document.querySelector('#view-name') && document.querySelector('#view-name').textContent === '收集箱'`)
        await delay(120)
      }
    }

    const contextLabels = () => evaluate(`Array.from(document.querySelectorAll(${JSON.stringify(rootMenuExpr + ' > .context-entry > button')})).map(b => (b.textContent || '').trim())`)
    const clickContextItem = async (text, label) => {
      await clickByText(`${rootMenuExpr} > .context-entry > button`, text, label)
      await delay(120)
    }
    const clickQuickItem = async (ariaLabel, label) => {
      await realClick(`${rootMenuExpr} .context-quick-row button[aria-label="${ariaLabel}"]`, label)
      await delay(150)
    }

    // 6a. Open on ctx-a1 (undated inbox task): check header quick items + fixed positioning + Shift+F10.
    await closeDetailViaEsc()
    await rightClickRow('ctx-a1', 'Right-click task row opens context menu')
    const initialLabels = await contextLabels()
    record(
      ['添加子任务', '关联主任务', '置顶', '放弃', '移动到', '标签', '创建副本', '复制链接', '转换为笔记', '删除'].every(l => initialLabels.includes(l)),
      'Context menu lists expected action entries for an active task', initialLabels.join(', '),
    )
    const menuPositionInfo = await evaluate(`(() => {
      const m = document.querySelector(${JSON.stringify(rootMenuExpr)});
      const cs = getComputedStyle(m);
      const r = m.getBoundingClientRect();
      const activeLabel = document.activeElement && (document.activeElement.getAttribute('aria-label') || document.activeElement.textContent || '').trim();
      return { position: cs.position, left: r.left, top: r.top, right: r.right, bottom: r.bottom, vw: innerWidth, vh: innerHeight, activeLabel };
    })()`)
    record(
      menuPositionInfo.position === 'fixed' && menuPositionInfo.left >= 0 && menuPositionInfo.top >= 0 &&
        menuPositionInfo.right <= menuPositionInfo.vw && menuPositionInfo.bottom <= menuPositionInfo.vh &&
        menuPositionInfo.activeLabel === '今天',
      'Context menu is position:fixed inside viewport and focuses first menu item',
      JSON.stringify(menuPositionInfo),
    )

    // Close via Esc, then re-open via real Shift+F10 key event on focused row.
    await dispatchKey('Escape', 'Escape', 27)
    await until('Context menu closes on first Escape (no submenu)', `!document.querySelector(${JSON.stringify(rootMenuExpr)})`, 4000)
    const focusRowAndShiftF10 = async (id, label) => {
      await ensureRowVisibleForContext(id)
      await syncTitleMap()
      await realClick(`(${rowByIdExpr(id)}) && (${rowByIdExpr(id)}).querySelector('.task-title')`, `${label}: click task-title to focus`)
      // Close detail pane without losing row focus anchor: Escape on window closes detail; then focus .task-row's title button via JS + Shift+F10 dispatch.
      await evaluate(`(() => {
        const row = ${rowByIdExpr(id)};
        const btn = row.querySelector('.task-title');
        btn.focus();
        row.dispatchEvent(new KeyboardEvent('keydown', { key: 'F10', code: 'F10', keyCode: 121, which: 121, shiftKey: true, bubbles: true, cancelable: true }));
        return true;
      })()`)
      await until(`${label}: menu opens via Shift+F10`, `!!document.querySelector(${JSON.stringify(rootMenuExpr)})`, 5000)
      await delay(80)
    }

    // Also test genuine CDP Shift+F10 to see what Chrome 78 delivers to Vue's @keydown.shift.f10 handler.
    await ensureRowVisibleForContext('ctx-a1')
    await closeDetailViaEsc()
    await syncTitleMap()
    await evaluate(`(${rowByIdExpr('ctx-a1')}).querySelector('.task-title').focus()`)
    await cdp.send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: 'F10', code: 'F10', windowsVirtualKeyCode: 121, nativeVirtualKeyCode: 121, modifiers: 8 })
    await cdp.send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'F10', code: 'F10', windowsVirtualKeyCode: 121, nativeVirtualKeyCode: 121, modifiers: 8 })
    await delay(300)
    const realCdpShiftF10Opened = await evaluate(`!!document.querySelector(${JSON.stringify(rootMenuExpr)})`)
    record(realCdpShiftF10Opened, 'Real CDP Shift+F10 opens context menu (Vue @keydown.shift.f10)')
    if (realCdpShiftF10Opened) {
      await dispatchKey('Escape', 'Escape', 27)
      await delay(100)
    }

    const moveParentSelector = `${rootMenuExpr} > .context-entry > button[data-context-parent="move"]`

    // 6b. Four priority levels: check initial state for each and execute representative commands.
    for (const [prio, label] of [[3, '高优先级'], [2, '中优先级'], [1, '低优先级'], [0, '无优先级']]) {
      await rightClickRow('ctx-a2', `Open context menu on ctx-a2 for priority ${prio}`)
      const pressedBefore = await evaluate(`(() => {
        const b = document.querySelector(${JSON.stringify(rootMenuExpr + ` .context-quick-row button[aria-label="${label}"]`)});
        return b ? b.getAttribute('aria-pressed') : null;
      })()`)
      record(pressedBefore === (server.state.tasks.find(t => t.id === 'ctx-a2').priority === prio ? 'true' : 'false'),
        `Priority ${prio} (${label}) aria-pressed reflects task state`, `aria-pressed=${pressedBefore}`)
      await clickQuickItem(label, `Click ${label} quick button`)
      await pollNode(() => server.state.tasks.find(t => t.id === 'ctx-a2').priority === prio, 5000)
      const patch = server.apiLog.slice().reverse().find(e => e.method === 'PATCH' && e.path === '/api/v1/tasks/ctx-a2')
      record(
        server.state.tasks.find(t => t.id === 'ctx-a2').priority === prio &&
          !!patch && patch.body.priority === prio &&
          Object.keys(patch.body).sort().join(',') === 'priority,revision',
        `Executing ${label} issues {priority:${prio}, revision} PATCH and updates state`,
      )
      // Reopen to verify newly selected priority is now aria-pressed=true and others false.
      await rightClickRow('ctx-a2', `Reopen context menu to verify ${label} selected`)
      const states = await evaluate(`Array.from(document.querySelectorAll(${JSON.stringify(rootMenuExpr + ' .context-quick-row button[aria-label$="优先级"]')})).map(b => b.getAttribute('aria-label') + ':' + b.getAttribute('aria-pressed'))`)
      record(
        states.length === 4 && states.find(s => s.startsWith(label + ':')) === `${label}:true` &&
          states.filter(s => s.endsWith(':true')).length === 1,
        `Context menu marks exactly one priority active after setting ${label}`, states.join(', '),
      )
      await dispatchKey('Escape', 'Escape', 27)
      await delay(100)
    }

    // 6c. Date shortcuts: 明天 then 无日期.
    await rightClickRow('ctx-a2', 'Open context menu on ctx-a2 for 明天 date shortcut')
    await clickQuickItem('明天', 'Execute 明天 date shortcut')
    await pollNode(() => server.state.tasks.find(t => t.id === 'ctx-a2').allDayDate === shiftDayIso(baseToday, 1), 5000)
    record(
      server.state.tasks.find(t => t.id === 'ctx-a2').allDayDate === shiftDayIso(baseToday, 1),
      'Context 明天 shortcut sets allDayDate to tomorrow',
    )
    await rightClickRow('ctx-a2', 'Open context menu on ctx-a2 for 无日期 shortcut')
    await clickQuickItem('无日期', 'Execute 无日期 date shortcut')
    await pollNode(() => server.state.tasks.find(t => t.id === 'ctx-a2').allDayDate === null, 5000)
    record(server.state.tasks.find(t => t.id === 'ctx-a2').allDayDate === null, 'Context 无日期 shortcut clears schedule')

    await rightClickRow('ctx-a4', 'Open context menu on ctx-a4 for 7天后 and 今天 shortcuts')
    await clickQuickItem('7天后', 'Execute 7天后 date shortcut')
    await pollNode(() => server.state.tasks.find(t => t.id === 'ctx-a4').allDayDate === shiftDayIso(baseToday, 7), 5000)
    record(server.state.tasks.find(t => t.id === 'ctx-a4').allDayDate === shiftDayIso(baseToday, 7), 'Context 7天后 shortcut sets allDayDate to today+7')
    await rightClickRow('ctx-a4', 'Reopen context menu on ctx-a4 for 今天 shortcut')
    await clickQuickItem('今天', 'Execute 今天 date shortcut')
    await pollNode(() => server.state.tasks.find(t => t.id === 'ctx-a4').allDayDate === baseToday, 5000)
    record(server.state.tasks.find(t => t.id === 'ctx-a4').allDayDate === baseToday, 'Context 今天 shortcut sets allDayDate to today')

    // Right-edge clamping: right-click at x near innerWidth so submenu opens to the left and stays in viewport.
    await ensureRowVisibleForContext('ctx-a4')
    await evaluate(`(${rowByIdExpr('ctx-a4')}).scrollIntoView({ block: 'center' })`)
    const rightPt = await evaluate(`(() => {
      const row = ${rowByIdExpr('ctx-a4')};
      const r = row.getBoundingClientRect();
      const x = Math.min(innerWidth - 12, Math.round(r.right - 10));
      return { x, y: Math.round(r.top + r.height / 2) };
    })()`)
    await cdp.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: rightPt.x, y: rightPt.y })
    await cdp.send('Input.dispatchMouseEvent', { type: 'mousePressed', x: rightPt.x, y: rightPt.y, button: 'right', clickCount: 1 })
    await cdp.send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: rightPt.x, y: rightPt.y, button: 'right', clickCount: 1 })
    await until('Right-edge context menu opens', `!!document.querySelector(${JSON.stringify(rootMenuExpr)})`)
    await delay(80)
    await evaluate(`document.querySelector(${JSON.stringify(moveParentSelector)}).focus()`)
    await dispatchKey('ArrowRight', 'ArrowRight', 39)
    await until('Right-edge submenu opens', `!!document.querySelector(${JSON.stringify(subMenuExpr)})`)
    const rightEdgeBox = await evaluate(`(() => {
      const m = document.querySelector(${JSON.stringify(rootMenuExpr)}).getBoundingClientRect();
      const s = document.querySelector(${JSON.stringify(subMenuExpr)}).getBoundingClientRect();
      return { menuLeft: m.left, menuRight: m.right, subLeft: s.left, subRight: s.right, vw: innerWidth };
    })()`)
    record(
      rightEdgeBox.menuLeft >= 0 && rightEdgeBox.menuRight <= rightEdgeBox.vw &&
        rightEdgeBox.subLeft >= 0 && rightEdgeBox.subRight <= rightEdgeBox.vw,
      'Near right viewport edge, root menu and fixed submenu both clamp inside viewport', JSON.stringify(rightEdgeBox),
    )
    await dispatchKey('Escape', 'Escape', 27)
    await delay(80)
    await dispatchKey('Escape', 'Escape', 27)
    await delay(80)

    // 6d. Shift+F10 synthetic keydown on .task-row and focus restoration on Esc.
    await focusRowAndShiftF10('ctx-a1', 'Shift+F10 on .task-row')
    record(true, 'Shift+F10 keyboard event on .task-row opens context menu')
    // Focus restoration when closing menu with Esc (no submenu).
    await evaluate(`(() => { window.__KL78_MENU_ANCHOR_ID__ = ${JSON.stringify('ctx-a1')}; return true })()`)
    await dispatchKey('Escape', 'Escape', 27)
    await delay(150)
    const restoredFocusTitle = await evaluate(`document.activeElement && document.activeElement.className`)
    record(
      !(await evaluate(`!!document.querySelector(${JSON.stringify(rootMenuExpr)})`)) && String(restoredFocusTitle).includes('task-title'),
      'Esc on root context menu closes it and restores focus to the row .task-title anchor',
      `activeElement.className=${restoredFocusTitle}`,
    )

    // 6e. Submenu ArrowRight / ArrowLeft / layered Esc + fixed positioning inside viewport (also near right/bottom edge).
    await rightClickRow('ctx-a3', 'Open context menu on ctx-a3 for 移动到 submenu')
    await evaluate(`document.querySelector(${JSON.stringify(moveParentSelector)}).focus()`)
    await dispatchKey('ArrowRight', 'ArrowRight', 39)
    await until('Submenu opens on ArrowRight', `!!document.querySelector(${JSON.stringify(subMenuExpr)})`, 4000)
    await delay(100)
    const subInfo = await evaluate(`(() => {
      const sub = document.querySelector(${JSON.stringify(subMenuExpr)});
      const r = sub.getBoundingClientRect();
      const cs = getComputedStyle(sub);
      return {
        position: cs.position, left: r.left, top: r.top, right: r.right, bottom: r.bottom,
        vw: innerWidth, vh: innerHeight,
        expanded: document.querySelector(${JSON.stringify(moveParentSelector)}).getAttribute('aria-expanded'),
        activeInSubmenu: sub.contains(document.activeElement),
        childCount: sub.querySelectorAll('button[data-submenu-nav]').length,
      };
    })()`)
    record(
      subInfo.position === 'fixed' && subInfo.left >= 0 && subInfo.top >= 0 && subInfo.right <= subInfo.vw && subInfo.bottom <= subInfo.vh &&
        subInfo.expanded === 'true' && subInfo.activeInSubmenu && subInfo.childCount >= 3,
      '移动到 submenu is position:fixed, stays fully inside viewport, and ArrowRight focuses first child',
      JSON.stringify(subInfo),
    )
    // Esc #1 closes submenu only and restores focus to 移动到 parent.
    await dispatchKey('Escape', 'Escape', 27)
    await delay(120)
    const afterEsc1 = await evaluate(`(() => {
      const parentBtn = document.querySelector(${JSON.stringify(moveParentSelector)});
      return {
        subOpen: !!document.querySelector(${JSON.stringify(subMenuExpr)}),
        rootOpen: !!document.querySelector(${JSON.stringify(rootMenuExpr)}),
        focusedMove: document.activeElement === parentBtn,
      };
    })()`)
    record(afterEsc1.rootOpen && !afterEsc1.subOpen && afterEsc1.focusedMove,
      'First Esc closes submenu only and restores focus to 移动到 parent', JSON.stringify(afterEsc1))
    // Reopen via click, then ArrowLeft inside submenu closes submenu & restores focus to parent.
    await realClick(moveParentSelector, 'Click 移动到 parent to reopen submenu')
    await until('Submenu reopened by click', `!!document.querySelector(${JSON.stringify(subMenuExpr)})`, 4000)
    await evaluate(`(() => { const b = document.querySelector(${JSON.stringify(subMenuExpr + ' button[data-submenu-nav]:not(:disabled)')}); if (b) b.focus(); return !!b })()`)
    await dispatchKey('ArrowLeft', 'ArrowLeft', 37)
    await delay(120)
    record(
      !(await evaluate(`!!document.querySelector(${JSON.stringify(subMenuExpr)})`)) &&
        await evaluate(`document.activeElement === document.querySelector(${JSON.stringify(moveParentSelector)})`),
      'ArrowLeft inside submenu closes it and focuses 移动到 parent',
    )
    // Reopen and execute 移动到:life via ArrowRight -> submenu click.
    await evaluate(`document.querySelector(${JSON.stringify(moveParentSelector)}).focus()`)
    await dispatchKey('ArrowRight', 'ArrowRight', 39)
    await until('Submenu open before moving ctx-a3', `!!document.querySelector(${JSON.stringify(subMenuExpr)})`)
    const preMoveLifePatches = patchCountFor('ctx-a3')
    await clickByText(`${subMenuExpr} button[data-submenu-nav]`, '门禁生活清单', 'Choose 门禁生活清单 in 移动到 submenu')
    await pollNode(() => patchCountFor('ctx-a3') > preMoveLifePatches && server.state.tasks.find(t => t.id === 'ctx-a3').listId === 'life', 5000)
    record(
      server.state.tasks.find(t => t.id === 'ctx-a3').listId === 'life' &&
        !(await evaluate(`!!document.querySelector(${JSON.stringify(rootMenuExpr)})`)),
      '移动到 submenu command moves task listId to life and closes menu',
    )
    // Second Esc now closes the remaining root menu (layered close verification on a fresh open).
    await rightClickRow('ctx-a3', 'Open menu to verify layered Esc root close')
    await dispatchKey('Escape', 'Escape', 27)
    await delay(150)
    record(!(await evaluate(`!!document.querySelector(${JSON.stringify(rootMenuExpr)})`)), 'Second Esc closes root context menu')

    // Near bottom-right viewport position: fixed menu + submenu clamp inside viewport.
    await evaluate(`(() => {
      const row = Array.from(document.querySelectorAll('.task-row')).find(r => (r.textContent || '').indexOf('门禁-右键丁') !== -1);
      if (row) row.scrollIntoView({ block: 'end' });
      return true;
    })()`)
    await delay(100)
    await rightClickRow('ctx-a4', 'Right-click near bottom edge for viewport clamping', { dx: 120, dy: 24 })
    await evaluate(`document.querySelector(${JSON.stringify(moveParentSelector)}).focus()`)
    await dispatchKey('ArrowRight', 'ArrowRight', 39)
    await until('Submenu open near bottom edge', `!!document.querySelector(${JSON.stringify(subMenuExpr)})`)
    const edgeSub = await evaluate(`(() => {
      const m = document.querySelector(${JSON.stringify(rootMenuExpr)}).getBoundingClientRect();
      const s = document.querySelector(${JSON.stringify(subMenuExpr)}).getBoundingClientRect();
      return { menuBottom: m.bottom, subBottom: s.bottom, subLeft: s.left, subRight: s.right, vh: innerHeight, vw: innerWidth };
    })()`)
    record(
      edgeSub.menuBottom <= edgeSub.vh && edgeSub.subBottom <= edgeSub.vh && edgeSub.subLeft >= 0 && edgeSub.subRight <= edgeSub.vw,
      'Context menu and fixed submenu remain inside viewport near bottom edge', JSON.stringify(edgeSub),
    )
    await screenshotRegion(`${rootMenuExpr}`, 'context-menu-subview', 8)
    await dispatchKey('Escape', 'Escape', 27)
    await delay(80)
    await dispatchKey('Escape', 'Escape', 27)
    await delay(80)

    // Dispatch a real bubbling contextmenu MouseEvent at the far bottom-right corner so
    // ContextMenu.open() innerWidth/innerHeight clamping is genuinely exercised.
    await evaluate(`(() => {
      const row = ${rowByIdExpr('ctx-a4')};
      row.dispatchEvent(new MouseEvent('contextmenu', { bubbles: true, cancelable: true, clientX: innerWidth - 16, clientY: innerHeight - 16, button: 2 }));
      return true;
    })()`)
    await until('Corner contextmenu opens root menu', `!!document.querySelector(${JSON.stringify(rootMenuExpr)})`)
    await delay(80)
    await evaluate(`document.querySelector(${JSON.stringify(moveParentSelector)}).focus()`)
    await dispatchKey('ArrowRight', 'ArrowRight', 39)
    await until('Corner submenu opens', `!!document.querySelector(${JSON.stringify(subMenuExpr)})`)
    const cornerBoxes = await evaluate(`(() => {
      const m = document.querySelector(${JSON.stringify(rootMenuExpr)}).getBoundingClientRect();
      const s = document.querySelector(${JSON.stringify(subMenuExpr)}).getBoundingClientRect();
      return { mLeft: m.left, mRight: m.right, mBottom: m.bottom, sLeft: s.left, sRight: s.right, sBottom: s.bottom, vw: innerWidth, vh: innerHeight };
    })()`)
    record(
      cornerBoxes.mLeft >= 0 && cornerBoxes.mRight <= cornerBoxes.vw - 4 && cornerBoxes.mBottom <= cornerBoxes.vh - 4 &&
        cornerBoxes.sLeft >= 0 && cornerBoxes.sRight <= cornerBoxes.vw - 4 && cornerBoxes.sBottom <= cornerBoxes.vh - 4,
      'Bottom-right corner context menu and fixed submenu clamp inside viewport with margin',
      JSON.stringify(cornerBoxes),
    )
    await screenshotRegion(`${rootMenuExpr}`, 'context-menu-corner-clamped', 8)
    await dispatchKey('Escape', 'Escape', 27)
    await delay(80)
    await dispatchKey('Escape', 'Escape', 27)
    await delay(80)

    // 6f. 添加子任务: opens ChildTaskDialog, type title via real input, submit -> POST {title, parentId}.
    await rightClickRow('00000000-0000-4000-8000-000000000005', 'Open context menu on ctx-a5 for 添加子任务')
    await clickContextItem('添加子任务', 'Click 添加子任务')
    await until('ChildTaskDialog modal opens', `Array.from(document.querySelectorAll('dialog[open]')).some(d => !!d.querySelector('#child-dialog-title'))`)
    const childDlgExpr = `Array.from(document.querySelectorAll('dialog[open]')).find(d => !!d.querySelector('#child-dialog-title'))`
    const childTitleText = '门禁-子任务真实创建'
    await typeRealText(`${childDlgExpr}.querySelector('input[aria-label="子任务标题"]')`, childTitleText, 'Type child task title')
    const preChildPostCount = postTaskCount()
    await realClick(`${childDlgExpr}.querySelector('footer button.primary')`, 'Submit ChildTaskDialog via 添加')
    await until('ChildTaskDialog closes after add', `!(${childDlgExpr}) || !(${childDlgExpr}).open`)
    const childCreated = await pollNode(() => server.state.tasks.find(t => t.title === childTitleText), 8000)
    await delay(250)
    const childPost = server.apiLog.filter(e => e.method === 'POST' && e.path === '/api/v1/tasks').slice(-1)[0]
    record(
      !!childCreated && childCreated.parentId === '00000000-0000-4000-8000-000000000005' && postTaskCount() === preChildPostCount + 1 &&
        !!childPost && childPost.path === '/api/v1/tasks' &&
        JSON.stringify(Object.keys(childPost.body).sort()) === JSON.stringify(['parentId', 'title']),
      '添加子任务 dialog submits POST {title, parentId} and creates child linked to ctx-a5',
      `body=${JSON.stringify(childPost && childPost.body)}, parentId=${childCreated && childCreated.parentId}`,
    )
    const childStripe = await evaluate(`(() => {
      const rows = Array.from(document.querySelectorAll('.task-row'));
      const parent = rows.find(r => (r.textContent || '').indexOf('门禁-右键戊') !== -1);
      const child = rows.find(r => (r.textContent || '').indexOf(${JSON.stringify('门禁-子任务真实创建')}) !== -1);
      if (!parent || !child) return { found: false };
      const pcs = getComputedStyle(parent, '::before');
      const ccs = getComputedStyle(child, '::before');
      const stripeLeft = function (row, cs) { return row.getBoundingClientRect().left + parseFloat(cs.left); };
      return {
        found: true, child: child.classList.contains('child'),
        parentX: stripeLeft(parent, pcs), childX: stripeLeft(child, ccs),
        parentLeft: parseFloat(pcs.left), childLeft: parseFloat(ccs.left),
        parentWidth: pcs.width, childWidth: ccs.width,
        parentBg: pcs.backgroundColor, childBg: ccs.backgroundColor,
      };
    })()`)
    record(
      childStripe.found && childStripe.child &&
        Math.abs(childStripe.parentX - childStripe.childX) < 0.5 &&
        childStripe.parentWidth === '3px' && childStripe.childWidth === '3px' &&
        childStripe.childLeft === -28 && childStripe.parentBg === childStripe.childBg,
      'Subtasks indent the row content but keep the 3px list stripe at the far-left sibling x',
      JSON.stringify(childStripe),
    )

    const rowMetaAlignment = await evaluate(`(() => {
      const row = Array.from(document.querySelectorAll('.task-row')).find(r => (r.textContent || '').indexOf('门禁-右键癸') !== -1);
      if (!row) return { found: false };
      const center = row.getBoundingClientRect().top + row.getBoundingClientRect().height / 2;
      const boxes = [];
      row.querySelectorAll('.task-title > svg.icon, .row-list > svg.icon, .row-list > span, .row-date').forEach(el => {
        const r = el.getBoundingClientRect();
        boxes.push({ name: el.tagName + '.' + String(el.getAttribute('class') || ''), delta: r.top + r.height / 2 - center });
      });
      return { found: true, boxes };
    })()`)
    record(rowMetaAlignment.found && rowMetaAlignment.boxes.length >= 5 &&
      rowMetaAlignment.boxes.every(box => Math.abs(box.delta) <= 1),
      'Task row body/repeat/bell/list/date metadata share one vertical center line within 1px',
      JSON.stringify(rowMetaAlignment))

    const taggedRow = rowByIdExpr('ctx-a10')
    const darkTags = await evaluate(`matchMedia('(prefers-color-scheme: dark)').matches`)
    if (options.dark) record(darkTags, 'Chrome 78 exposes the dark preference when launched in dark mode')
    await ensureRowVisibleForContext('ctx-a10')
    await until('Wide task row fits two tags and an overflow count', `(${taggedRow}) && (${taggedRow}).querySelectorAll('.row-tag-visible .tag-chip').length === 2`)
    const rowTagLook = `(() => {
      const row = ${taggedRow};
      const tags = row.querySelector('.row-tags');
      const rect = tags.getBoundingClientRect();
      const date = row.querySelector('.row-date').getBoundingClientRect();
      const chips = Array.from(tags.querySelectorAll('.row-tag-visible .tag-chip'));
      const count = tags.querySelector('.row-tag-visible .row-tag-more');
      const label = row.querySelector('.task-copy > .ellipsis').getBoundingClientRect();
      return { colors: chips.map(c => getComputedStyle(c).backgroundColor), count: count && count.textContent,
        names: tags.getAttribute('aria-label'), titleWidth: label.width,
        dateClear: date.left >= rect.right - 1 && date.width > 0,
        centered: Math.abs((rect.top + rect.height / 2) - (date.top + date.height / 2)) <= 1 };
    })()`
    const wideRowTags = await evaluate(rowTagLook)
    record(wideRowTags.colors.length === 2 && new Set(wideRowTags.colors).size === 2 &&
      wideRowTags.colors.every(color => color !== 'rgba(0, 0, 0, 0)') && wideRowTags.count === '+1' &&
      wideRowTags.names.includes('微信采集') && wideRowTags.dateClear && wideRowTags.centered,
      'Wide task row shows distinct colored tags and complete overflow names without shifting dates', JSON.stringify(wideRowTags))
    await screenshotRegion(taggedRow, 'task-row-tag-chips', 5)
    await realClick(`(${taggedRow}).querySelector('.task-title')`, 'Open the same tags in the detail pane')
    await until('Colored tags appear in detail', `document.querySelectorAll('.detail-tags .tag-chip').length === 3`)
    const detailTags = await evaluate(`(() => {
      const block = document.querySelector('.detail-tags');
      return { colors: Array.from(block.querySelectorAll('.tag-chip')).map(chip => getComputedStyle(chip).backgroundColor),
        textColors: Array.from(block.querySelectorAll('.tag-chip')).map(chip => getComputedStyle(chip).color),
        placed: block.previousElementSibling.classList.contains('editor') && block.nextElementSibling.matches('.attachments') && !!block.querySelector('.tag-add') };
    })()`)
    record(detailTags.placed && detailTags.colors.slice(0, 2).join() === wideRowTags.colors.join(),
      'Detail tag chips appear below the editor and reuse the exact row colors', JSON.stringify(detailTags))
    const rgb = color => color.match(/\d+/g)?.map(Number) || []
    record(detailTags.colors.every(color => rgb(color).length === 3 && Math.min(...rgb(color)) > 210) &&
      detailTags.textColors.every(color => rgb(color).length === 3 && Math.max(...rgb(color)) < 55),
      'Tag chips stay pale with near-black text in either browser color preference', JSON.stringify({ darkTags, ...detailTags }))
    await screenshotRegion(`document.querySelector('.detail-tags')`, `detail-tag-chips-${darkTags ? 'dark' : 'light'}`, 10)
    const listEditor = `document.querySelector('.detail .md-prosemirror')`
    record(await evaluate(`(() => {
      const editor = ${listEditor};
      const bullet = getComputedStyle(editor.querySelector('ul > li'));
      const nested = getComputedStyle(editor.querySelector('ul ul > li'));
      const ordinal = getComputedStyle(editor.querySelector('ol > li'));
      const check = getComputedStyle(editor.querySelector('.md-checklist-item'));
      return bullet.listStyleType === 'disc' && bullet.display === 'list-item' && nested.listStyleType === 'circle' &&
        ordinal.listStyleType === 'decimal' && check.listStyleType === 'none' && !!editor.querySelector('.md-check-box');
    })()`), 'Reopened Markdown shows bullets, nested circles and numbering with no extra checklist bullet')
    await screenshotRegion(listEditor, 'detail-markdown-list-markers', 8)

    // Child titles open a complete detail popup, including structured Markdown,
    // selection formatting, tags and parent restoration instead of navigation.
    await realClick(`${rowByIdExpr('00000000-0000-4000-8000-000000000005')}.querySelector('.task-title')`, 'Open parent detail for subtask popup')
    await until('Parent detail opens before child popup', `document.querySelector('.detail .title-input') && document.querySelector('.detail .title-input').value === '门禁-右键戊'`)
    await realClick(`Array.from(document.querySelectorAll('.detail .children button.ellipsis')).find(b => (b.textContent || '').trim() === ${JSON.stringify(childTitleText)})`, 'Open child title in detail popup')
    await until('Subtask detail popup opens', `!!document.querySelector('dialog.subtask-detail-dialog[open]')`)
    const subDialog = `document.querySelector('dialog.subtask-detail-dialog[open]')`
    record(await evaluate(`${subDialog} && ${subDialog}.querySelector('.detail .title-input').value === ${JSON.stringify(childTitleText)}`),
      'Subtask popup embeds the full child detail instead of replacing the parent page')
    record(await evaluate(`getComputedStyle(${subDialog}.querySelector('.attachment-input')).display === 'none'`),
      'Native file picker input stays hidden inside the subtask dialog')
    const emptyChildLayout = await evaluate(`(() => {
      const popup = ${subDialog};
      const r = popup.getBoundingClientRect();
      const layout = pane => {
        const title = pane.querySelector('.title-input');
        const body = pane.querySelector('.md-prosemirror');
        const header = pane.querySelector('.detail-header');
        const footer = pane.querySelector('.detail-footer');
        return { titleBorder: getComputedStyle(title).borderTopWidth, titlePad: getComputedStyle(title).paddingLeft,
          titleHeight: title.offsetHeight, bodyLine: getComputedStyle(body).lineHeight,
          headerHeight: header.offsetHeight, footerHeight: footer.offsetHeight, footerMargin: getComputedStyle(footer).marginTop };
      };
      return { w: r.width, h: r.height, top: r.top, center: r.left + r.width / 2,
        modal: layout(popup), docked: layout(document.querySelector('.workspace > .detail')),
        parent: document.querySelector('.workspace > .detail .title-input').value,
        parentSelected: ${rowByIdExpr('00000000-0000-4000-8000-000000000005')}.classList.contains('selected'),
        emptyAttachmentsHidden: popup.querySelector('.attachments').getClientRects().length === 0,
        focusIsClose: document.activeElement === popup.querySelector('.modal-close') };
    })()`)
    record(emptyChildLayout.w === 610 && emptyChildLayout.h === 500 && emptyChildLayout.top === 96 && emptyChildLayout.center === 720,
      'Subtask popup uses the 610×500 task-detail surface with a 10% top offset', JSON.stringify(emptyChildLayout))
    record(JSON.stringify(emptyChildLayout.modal) === JSON.stringify(emptyChildLayout.docked) &&
      emptyChildLayout.modal.titleBorder === '0px' && emptyChildLayout.modal.footerMargin === '0px' && emptyChildLayout.emptyAttachmentsHidden,
      'Docked and modal detail share the title, body and toolbar layout without form chrome or empty attachments', JSON.stringify(emptyChildLayout))
    record(emptyChildLayout.parent === '门禁-右键戊' && emptyChildLayout.parentSelected && emptyChildLayout.focusIsClose,
      'Opening a child keeps the parent visible and selected behind the modal without placing an editing caret', JSON.stringify(emptyChildLayout))
    await realClick(`${subDialog}.querySelector('.detail-writing-space')`, 'Click the blank space below the empty body')
    record(await evaluate(`(() => {
      const editor = ${subDialog}.querySelector('.md-prosemirror');
      const p = editor.firstElementChild;
      const title = ${subDialog}.querySelector('.title-input').getBoundingClientRect();
      return document.activeElement === editor && p.contains(getSelection().anchorNode) && getSelection().isCollapsed &&
        p.offsetHeight === 21 && Math.abs(p.getBoundingClientRect().top - title.bottom - 8) <= 1;
    })()`), 'A click in the lower blank area places the caret in the first body line just below the title')
    await screenshotRegion(`${subDialog}`, 'subtask-empty-first-line', 8)
    const plusButton = `${subDialog}.querySelector('button.md-line-plus')`
    const lineMenu = `${subDialog}.querySelector('.md-line-menu')`
    const emptyBodyBeforeLine = await evaluate(`${subDialog}.querySelector('.md-prosemirror').innerHTML`)
    await until('Empty first line has one scoped gutter button', `!!(${plusButton}) && getComputedStyle(${plusButton}).visibility === 'visible'`)
    await realClick(plusButton, 'Open empty line format menu inside the subtask dialog')
    await until('Row format menu opens in the top-layer detail', `!!(${lineMenu}) && getComputedStyle(${lineMenu}).visibility === 'visible'`)
    const lineItems = await evaluate(`Array.from((${lineMenu}).querySelectorAll('[role="menuitem"]')).map(item => item.getAttribute('aria-label'))`)
    record(['正文', '一级标题', '二级标题', '三级标题', '无序列表', '有序列表', '检查项', '引用', '分割线', '附件', '子任务', '标签']
      .every(label => lineItems.includes(label)), 'Row format menu offers supported block and host actions', JSON.stringify(lineItems))
    await screenshotRegion(lineMenu, 'detail-line-plus-menu', 8)
    await dispatchKey('Escape', 'Escape', 27)
    record(await evaluate(`!(${lineMenu}) && ${subDialog}.querySelector('.md-prosemirror').innerHTML === ${JSON.stringify(emptyBodyBeforeLine)}`),
      'Closing the line action menu leaves the editable document unchanged')
    const addTagButton = `${subDialog}.querySelector('.tag-add')`
    const tagSearchInput = `${subDialog}.querySelector('.md-tag-search')`
    const emptyBodyBeforeTag = await evaluate(`${subDialog}.querySelector('.md-prosemirror').innerHTML`)
    await realClick(addTagButton, 'Open candidate tags from the round plus button')
    await until('Tag picker opens with focus in its transient search field', `${tagSearchInput} && document.activeElement === ${tagSearchInput}`)
    await cdp.send('Input.insertText', { text: 'fuben' })
    await until('Plus tag picker shares pinyin suggestions', `${subDialog}.querySelector('.md-tag-picker [role="option"]').textContent.trim() === '副本源标签'`)
    await screenshotRegion(`${subDialog}.querySelector('.md-tag-picker')`, 'detail-tag-picker', 6)
    await dispatchKey('Escape', 'Escape', 27)
    record(await evaluate(`${subDialog} && !${tagSearchInput} && document.activeElement === ${addTagButton} &&
      ${subDialog}.querySelector('.md-prosemirror').innerHTML === ${JSON.stringify(emptyBodyBeforeTag)}`),
      'Escaping the tag plus closes only the picker, restores focus and inserts no body text')
    await realClick(addTagButton, 'Reopen tag choices and select an existing item')
    await until('Reopened tag search is focused', `${tagSearchInput} && document.activeElement === ${tagSearchInput}`)
    await cdp.send('Input.insertText', { text: 'fuben' })
    await dispatchKey('Enter', 'Enter', 13)
    await pollNode(() => server.state.tasks.find(t => t.id === childCreated.id).tags?.includes('副本源标签'), 5000)
    await realClick(`${subDialog}.querySelector('button[aria-label="移除标签：副本源标签"]')`, 'Remove the chosen tag from the chip')
    await pollNode(() => !server.state.tasks.find(t => t.id === childCreated.id).tags?.includes('副本源标签'), 5000)
    record(await evaluate(`${subDialog}.querySelector('.md-prosemirror').innerHTML === ${JSON.stringify(emptyBodyBeforeTag)}`),
      'Adding and removing a tag through the chip strip silently saves metadata without touching Markdown')
    await realClick(`${subDialog}.querySelector('.format-menu > button')`, 'Open the shared detail format strip')
    record(await evaluate(`(() => {
      const panel = ${subDialog}.querySelector('.detail-format-layer');
      if (!panel) return false;
      const buttons = Array.from(panel.querySelectorAll('button'));
      const top = buttons[0].getBoundingClientRect().top;
      return buttons.length >= 14 && buttons.every(b => Math.abs(b.getBoundingClientRect().top - top) <= 1 && b.hasAttribute('aria-label')) &&
        panel.querySelectorAll('.editor-format-divider').length === 3;
    })()`), 'Detail footer opens a single grouped row of fourteen or more labeled tools')
    await screenshotRegion(`${subDialog}`, 'subtask-format-strip', 8)
    await realClick(`${subDialog}.querySelector('.detail-format-layer [aria-label="段落样式"]')`, 'Open footer paragraph styles')
    record(await evaluate(`${subDialog}.querySelectorAll('.editor-tools-heading button').length === 7`), 'Footer paragraph styles offer body text and six heading levels')
    await dispatchKey('Escape', 'Escape', 27)
    await until('Escape closes the heading submenu only', `!${subDialog}.querySelector('.editor-tools-heading') && !!${subDialog}.querySelector('.detail-format-layer')`)
    await dispatchKey('Escape', 'Escape', 27)
    await realClick(`${subDialog}.querySelector('.md-prosemirror > p')`, 'Return to the first line after closing the formatting strip')
    for (const ch of '## ') await cdp.send('Input.insertText', { text: ch })
    await until('Markdown heading converts immediately', `!!${subDialog}.querySelector('.md-prosemirror h2')`)
    await cdp.send('Input.insertText', { text: '即时标题' })
    record(await evaluate(`${subDialog}.querySelector('.md-prosemirror h2') && ${subDialog}.querySelector('.md-prosemirror h2').textContent === '即时标题'`),
      'Heading input rule creates a persistent structured heading node')
    await dispatchKey('Enter', 'Enter', 13)
    for (const ch of '**粗体**') await cdp.send('Input.insertText', { text: ch })
    await until('Inline bold Markdown renders immediately', `Array.from(${subDialog}.querySelectorAll('.md-prosemirror strong')).some(e => e.textContent === '粗体')`)
    record(await evaluate(`Array.from(${subDialog}.querySelectorAll('.md-prosemirror strong')).some(e => e.textContent === '粗体')`),
      'Inline bold input rule creates a strong mark without a preview toggle')
    await dispatchKey('z', 'KeyZ', 90, 2)
    await until('Ctrl+Z restores Markdown source instead of the strong mark', `!Array.from(${subDialog}.querySelectorAll('.md-prosemirror strong')).some(e => e.textContent === '粗体') && ${subDialog}.querySelector('.md-prosemirror').textContent.includes('**粗体**')`)
    record(await evaluate(`!Array.from(${subDialog}.querySelectorAll('.md-prosemirror strong')).some(e => e.textContent === '粗体') && ${subDialog}.querySelector('.md-prosemirror').textContent.includes('**粗体**')`),
      'Markdown editor Ctrl+Z undoes the input rule back to Markdown source')
    await dispatchKey('Backspace', 'Backspace', 8)
    await cdp.send('Input.insertText', { text: '*' })
    await until('Retyping the closing delimiter restores the strong mark', `Array.from(${subDialog}.querySelectorAll('.md-prosemirror strong')).some(e => e.textContent === '粗体')`)
    await dispatchKey('Enter', 'Enter', 13)
    await cdp.send('Input.insertText', { text: '浮工具' })
    await dispatchKey('z', 'KeyZ', 90, 2)
    await until('Ctrl+Z removes ordinary typed text', `!${subDialog}.querySelector('.md-prosemirror').textContent.includes('浮工具')`)
    record(await evaluate(`!${subDialog}.querySelector('.md-prosemirror').textContent.includes('浮工具')`),
      'Markdown editor Ctrl+Z undoes ordinary text input')
    await dispatchKey('y', 'KeyY', 89, 2)
    await until('Ctrl+Y restores ordinary typed text', `${subDialog}.querySelector('.md-prosemirror').textContent.includes('浮工具')`)
    record(await evaluate(`${subDialog}.querySelector('.md-prosemirror').textContent.includes('浮工具')`),
      'Markdown editor Ctrl+Y redoes ordinary text input')
    const bubbleSelection = await evaluate(`(() => {
      const p = Array.from(${subDialog}.querySelectorAll('.md-prosemirror p')).find(e => e.textContent === '浮工具');
      if (!p) return null;
      const r = p.getBoundingClientRect();
      return { x1: Math.round(r.left + 2), x2: Math.round(r.right - 2), y: Math.round(r.top + r.height / 2) };
    })()`)
    record(!!bubbleSelection, 'Locate plain text for a real mouse selection', JSON.stringify(bubbleSelection))
    if (bubbleSelection) {
      await cdp.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: bubbleSelection.x1, y: bubbleSelection.y })
      await cdp.send('Input.dispatchMouseEvent', { type: 'mousePressed', x: bubbleSelection.x1, y: bubbleSelection.y, button: 'left', buttons: 1, clickCount: 1 })
      await cdp.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: bubbleSelection.x2, y: bubbleSelection.y, button: 'left', buttons: 1 })
      await cdp.send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: bubbleSelection.x2, y: bubbleSelection.y, button: 'left', buttons: 0, clickCount: 1 })
    }
    await until('Selection floating toolbar appears above the text', `(() => {
      const bubble = ${subDialog}.querySelector('.md-selection-bubble');
      const range = getSelection();
      return bubble && getComputedStyle(bubble).visibility === 'visible' && range.rangeCount &&
        range.getRangeAt(0).getBoundingClientRect().top - bubble.getBoundingClientRect().bottom >= 5;
    })()`)
    record(await evaluate(`(() => {
      const bubble = ${subDialog}.querySelector('.md-selection-bubble');
      return ['段落样式','加粗','斜体','删除线','下划线','高亮','高亮颜色','行内代码','链接']
        .every(label => !!bubble.querySelector('[aria-label="' + label + '"]'));
    })()`), 'Selection toolbar clears the text and exposes the complete set of inline actions')
    await screenshotRegion(`${subDialog}`, 'subtask-markdown-selection-bubble', 8)
    await realClick(`${subDialog}.querySelector('.md-selection-bubble button[aria-label="加粗"]')`, 'Apply bold from the selection floating toolbar')
    await until('Selection toolbar applies strong mark', `Array.from(${subDialog}.querySelectorAll('.md-prosemirror strong')).some(e => e.textContent === '浮工具')`)
    record(await evaluate(`Array.from(${subDialog}.querySelectorAll('.md-prosemirror strong')).some(e => e.textContent === '浮工具')`),
      'Floating toolbar preserves selection and applies the requested inline format')
    await realClick(`${subDialog}.querySelector('.md-selection-bubble button[aria-label="下划线"]')`, 'Underline the selected text')
    await until('Underline applies to the current selection', `Array.from(${subDialog}.querySelectorAll('.md-prosemirror u')).some(u => u.textContent === '浮工具')`)
    await realClick(`${subDialog}.querySelector('.md-selection-bubble button[aria-label="高亮颜色"]')`, 'Open selection highlight colors')
    await until('Five color swatches are visible', `${subDialog}.querySelectorAll('.editor-tools-colors .editor-swatch').length === 5`)
    await screenshotRegion(`${subDialog}`, 'subtask-selection-highlight-colors', 8)
    await realClick(`${subDialog}.querySelector('.editor-tools-colors button[aria-label="绿色"]')`, 'Apply green highlight')
    await until('Green highlighter marks the selected text', `Array.from(${subDialog}.querySelectorAll('.md-prosemirror mark[data-highlight="green"]')).some(mark => mark.textContent === '浮工具')`)
    record(await evaluate(`${subDialog}.querySelector('.md-selection-bubble [aria-label="高亮"]').getAttribute('aria-pressed') === 'true'`),
      'Selection tools apply underline and green highlight and reflect the active formatting')
    await dispatchKey('Escape', 'Escape', 27)
    await until('Escape hides only the selection toolbar', `!${subDialog}.querySelector('.md-selection-bubble') && !!document.querySelector('dialog.subtask-detail-dialog[open]')`)
    record(await evaluate(`!${subDialog}.querySelector('.md-selection-bubble') && !!document.querySelector('dialog.subtask-detail-dialog[open]')`),
      'Escape dismisses the floating toolbar without closing the subtask dialog')
    await dispatchKey('ArrowRight', 'ArrowRight', 39)
    await dispatchKey('Enter', 'Enter', 13)
    await cdp.send('Input.insertText', { text: '键盘选择' })
    await dispatchKey('Home', 'Home', 36, 8)
    await until('Keyboard selection opens the floating toolbar', `!!${subDialog}.querySelector('.md-selection-bubble')`)
    record(await evaluate(`!!${subDialog}.querySelector('.md-selection-bubble')`),
      'Shift+Home keyboard selection opens the same floating toolbar')
    await realClick(`${subDialog}.querySelector('.md-selection-bubble button[aria-label="链接"]')`, 'Open the selection link editor')
    await realClick(`${subDialog}.querySelector('.md-link-input')`, 'Focus the scoped link input')
    await cdp.send('Input.insertText', { text: 'javascript:alert(1)' })
    await realClick(`${subDialog}.querySelector('.md-link-editor button[type="submit"]')`, 'Submit an unsafe link')
    await until('Unsafe link remains in the editor with a visible error', `!!${subDialog}.querySelector('.md-link-editor [role="alert"]')`)
    record(await evaluate(`!!${subDialog}.querySelector('.md-link-editor [role="alert"]') && !${subDialog}.querySelector('.md-prosemirror a[href^="javascript:"]')`),
      'Link editor rejects javascript URLs without creating an anchor')
    await realClick(`${subDialog}.querySelector('.md-link-input')`, 'Refocus link input for a safe URL')
    await dispatchKey('a', 'KeyA', 65, 2)
    await cdp.send('Input.insertText', { text: 'https://example.com' })
    await realClick(`${subDialog}.querySelector('.md-link-editor button[type="submit"]')`, 'Save a safe HTTPS link')
    await until('Safe link renders as an isolated external anchor', `(() => { const a = Array.from(${subDialog}.querySelectorAll('.md-prosemirror a')).find(e => e.textContent === '键盘选择'); return a && a.href === 'https://example.com/' && a.target === '_blank' && a.rel === 'noopener noreferrer'; })()`)
    record(await evaluate(`(() => { const a = Array.from(${subDialog}.querySelectorAll('.md-prosemirror a')).find(e => e.textContent === '键盘选择'); return !!(a && a.href === 'https://example.com/' && a.target === '_blank' && a.rel === 'noopener noreferrer'); })()`),
      'Safe HTTPS links render with a new-tab noopener/noreferrer contract')
    await dispatchKey('ArrowRight', 'ArrowRight', 39)
    await dispatchKey('Enter', 'Enter', 13)
    await delay(1000)
    const imePatchMark = server.apiLog.filter(e => e.method === 'PATCH' && e.path === '/api/v1/tasks/' + childCreated.id).length
    await evaluate(`${subDialog}.querySelector('.md-prosemirror').dispatchEvent(new CompositionEvent('compositionstart', { bubbles: true, data: '' }))`)
    await cdp.send('Input.insertText', { text: '中文' })
    await until('Composition text reaches ProseMirror in Chrome 78', `${subDialog}.querySelector('.md-prosemirror').textContent.includes('中文')`)
    await delay(950)
    const imePatches = server.apiLog.slice(imePatchMark).filter(e => e.method === 'PATCH' && e.path === '/api/v1/tasks/' + childCreated.id)
    record(!imePatches.some(e => e.body && String(e.body.body || '').includes('中文')),
      'Synthetic composition events defer autosave before compositionend in Chrome 78')
    record(await evaluate(`!${subDialog}.querySelector('.detail-footer > [role="status"], .detail-footer > .text-action')`),
      'Unsaved body changes do not add a save action or status to the detail footer')
    await evaluate(`${subDialog}.querySelector('.md-prosemirror').dispatchEvent(new CompositionEvent('compositionend', { bubbles: true, data: '中文' }))`)
    await delay(1000)
    record((server.state.tasks.find(t => t.id === childCreated.id).body || '').includes('中文'),
      'Committed Chinese composition text autosaves after compositionend')
    await evaluate(`(() => {
      const editor = ${subDialog}.querySelector('.md-prosemirror');
      const data = new DataTransfer();
      data.setData('text/html', '<img src="https://invalid.example/x.png" onerror="alert(1)"><b>不保留 HTML</b>');
      data.setData('text/plain', Array.from({ length: 36 }, (_, i) => '粘贴行' + (i + 1)).join('\\n') + '\\n定位行');
      editor.dispatchEvent(new ClipboardEvent('paste', { bubbles: true, cancelable: true, clipboardData: data }));
    })()`)
    await until('Rich paste is reduced to multiline plain text', `${subDialog}.querySelector('.md-prosemirror').textContent.includes('定位行') && !${subDialog}.querySelector('.md-prosemirror img, .md-prosemirror b')`)
    record(await evaluate(`${subDialog}.querySelector('.md-prosemirror').textContent.includes('粘贴行1') && ${subDialog}.querySelector('.md-prosemirror').textContent.includes('定位行') && !${subDialog}.querySelector('.md-prosemirror img, .md-prosemirror b')`),
      'Synthetic rich HTML paste preserves multiline text without HTML or external images')
    await evaluate(`${subDialog}.querySelector('.detail-scroll').scrollTop = ${subDialog}.querySelector('.detail-scroll').scrollHeight`)
    await delay(120)
    await dispatchKey('Home', 'Home', 36, 8)
    await until('Long document selection reopens the visible toolbar', `!!${subDialog}.querySelector('.md-selection-bubble')`)
    const longBubble = await evaluate(`(() => {
      const bubble = ${subDialog}.querySelector('.md-selection-bubble');
      const scroll = ${subDialog}.querySelector('.detail-scroll');
      if (!bubble) return null;
      const b = bubble.getBoundingClientRect(), s = scroll.getBoundingClientRect();
      return { top: b.top, right: b.right, bottom: b.bottom, left: b.left, scrollTop: s.top, scrollRight: s.right, scrollBottom: s.bottom, scrollLeft: s.left };
    })()`)
    record(!!longBubble && longBubble.top >= longBubble.scrollTop - 1 && longBubble.right <= longBubble.scrollRight + 1 &&
      longBubble.bottom <= longBubble.scrollBottom + 1 && longBubble.left >= longBubble.scrollLeft - 1,
      'Long-document selection toolbar stays inside the visible detail scroll area', JSON.stringify(longBubble))
    await screenshotRegion(`${subDialog}`, 'subtask-long-document-selection', 8)
    await dispatchKey('z', 'KeyZ', 90, 2)
    await until('Undo removes the multiline paste as one history entry', `!${subDialog}.querySelector('.md-prosemirror').textContent.includes('定位行')`)
    record(await evaluate(`!${subDialog}.querySelector('.md-prosemirror').textContent.includes('定位行')`),
      'Multiline paste can be undone without rebuilding the editor')
    await dispatchKey('Enter', 'Enter', 13)
    for (const ch of '- [ ] ') await cdp.send('Input.insertText', { text: ch })
    await until('Checklist Markdown creates a structured item', `!!${subDialog}.querySelector('.md-checklist-item')`)
    record(await evaluate(`(() => { const box = ${subDialog}.querySelector('.md-check-box'); const cs = getComputedStyle(box); const r = box.getBoundingClientRect(); return cs.borderTopStyle === 'solid' && cs.borderTopWidth === '1px' && r.width === 17 && r.height === 17; })()`),
      'Structured checklist renders a visible 17px bordered checkbox')
    await cdp.send('Input.insertText', { text: '检查项' })
    await dispatchKey('Enter', 'Enter', 13)
    await until('List Enter creates a second checklist item', `${subDialog}.querySelectorAll('.md-checklist-item').length === 2`)
    await cdp.send('Input.insertText', { text: '后续项' })
    record(await evaluate(`${subDialog}.querySelectorAll('.md-checklist-item').length === 2 && ${subDialog}.querySelectorAll('.md-checklist-item')[1].getAttribute('data-checked') === 'false'`),
      'Checklist Enter creates a new unchecked item instead of plain text')
    await realClick(`${subDialog}.querySelector('.md-check-box')`, 'Toggle the first structured checklist item')
    await until('Checklist toggles checked state', `${subDialog}.querySelector('.md-checklist-item').getAttribute('data-checked') === 'true'`)
    record(await evaluate(`${subDialog}.querySelector('.md-checklist-item').getAttribute('data-checked') === 'true' && ${subDialog}.querySelectorAll('.md-checklist-item')[1].getAttribute('data-checked') === 'false'`),
      'Checklist pointer handling toggles only the intended item')
    await dispatchKey('Enter', 'Enter', 13)
    await dispatchKey('Enter', 'Enter', 13)
    await cdp.send('Input.insertText', { text: '父级链接' })
    await dispatchKey('Home', 'Home', 36, 8)
    await until('Internal link text selection toolbar appears', `!!${subDialog}.querySelector('.md-selection-bubble')`)
    await realClick(`${subDialog}.querySelector('.md-selection-bubble button[aria-label="链接"]')`, 'Open internal task link editor')
    await realClick(`${subDialog}.querySelector('.md-link-input')`, 'Focus internal task link input')
    await cdp.send('Input.insertText', { text: 'kl:00000000-0000-4000-8000-000000000005' })
    await realClick(`${subDialog}.querySelector('.md-link-editor button[type="submit"]')`, 'Save internal task link')
    await until('Internal kl link renders', `Array.from(${subDialog}.querySelectorAll('.md-prosemirror a')).some(a => a.textContent === '父级链接' && a.getAttribute('href') === 'kl:00000000-0000-4000-8000-000000000005')`)
    await realClick(`Array.from(${subDialog}.querySelectorAll('.md-prosemirror a')).find(a => a.textContent === '父级链接')`, 'Follow internal kl task link')
    await until('Internal link navigates inside the child dialog stack', `${subDialog}.querySelector('.detail .title-input').value === '门禁-右键戊'`)
    record(await evaluate(`${subDialog}.querySelector('.detail .title-input').value === '门禁-右键戊'`),
      'Internal kl links use application navigation instead of external protocol navigation')
    await realClick(`${subDialog}.querySelector('button[aria-label="返回上一项"]')`, 'Return from linked parent to child in the dialog stack')
    await until('Dialog back returns to the child editor', `${subDialog}.querySelector('.detail .title-input').value === ${JSON.stringify(childTitleText)}`)
    record(await evaluate(`${subDialog}.querySelector('.detail .title-input').value === ${JSON.stringify(childTitleText)}`),
      'Subtask dialog back preserves the nested navigation stack')
    await realClick(`${subDialog}.querySelector('.md-prosemirror > p')`, 'Focus the task description for hashtag input')
    await dispatchKey('End', 'End', 35, 2)
    await dispatchKey('Enter', 'Enter', 13)
    await cdp.send('Input.insertText', { text: '#' })
    const tagPicker = `${subDialog}.querySelector('.md-tag-picker')`
    await until('Hash alone shows existing tags', `${tagPicker} && ${tagPicker}.querySelectorAll('[role="option"]').length > 1`)
    await cdp.send('Input.insertText', { text: 'cai' })
    await until('Pinyin narrows suggestions to 微信采集', `${tagPicker} && ${tagPicker}.textContent.trim() === '微信采集'`)
    record(await evaluate(`(() => {
      const picker = ${tagPicker};
      const caret = getSelection().getRangeAt(0).getBoundingClientRect();
      const r = picker.getBoundingClientRect();
      return !${subDialog}.querySelector('.detail-tags .tag-input') && getComputedStyle(picker).visibility === 'visible' && r.top >= caret.bottom + 4;
    })()`), 'Description hashtag uses a caret-anchored popup without a separate tag field')
    await screenshotRegion(`${subDialog}`, 'subtask-hashtag-pinyin', 8)
    await dispatchKey('Enter', 'Enter', 13)
    await cdp.send('Input.insertText', { text: '#ce' })
    await until('No results offer to create exactly the typed label', `${tagPicker} && ${tagPicker}.textContent.includes('创建标签 “ce”')`)
    await screenshotRegion(`${subDialog}`, 'subtask-hashtag-create', 8)
    await realClick(`${tagPicker}.querySelector('button')`, 'Create the exact hashtag from the suggestion row')
    await pollNode(() => (server.state.tasks.find(t => t.id === childCreated.id).tags || []).includes('ce'), 5000)
    const taggedChild = server.state.tasks.find(t => t.id === childCreated.id)
    record(taggedChild.tags.includes('微信采集') && taggedChild.tags.includes('ce') && !/#(?:cai|ce)/.test(taggedChild.body),
      'Choosing and creating hashtags persists task metadata without leaving query tokens in the Markdown body')
    await until('The child detail accepts attachments after saving the tag', `Array.from(${subDialog}.querySelectorAll('button')).some(button => button.textContent.trim() === '添加附件' && !button.disabled)`)
    await evaluate(`(() => {
      const data = new DataTransfer();
      data.items.add(new File(['synthetic attachment'], '弹窗附件.txt', { type: 'text/plain' }));
      ${subDialog}.querySelector('.detail-scroll').dispatchEvent(new DragEvent('drop', { bubbles: true, cancelable: true, dataTransfer: data }));
    })()`)
    await until('Dropping a file on the modal adds its attachment row', `!!${subDialog}.querySelector('.attachment-open[aria-label="打开附件：弹窗附件.txt"]')`)
    record(server.state.tasks.find(t => t.id === childCreated.id).attachments.some(item => item.originalName === '弹窗附件.txt'),
      'An attachment dropped on the child detail is uploaded to the child, not the visible parent')
    await screenshotRegion(`${subDialog}`, 'subtask-markdown-tags-attachments', 8)
    await cdp.send('Emulation.setDeviceMetricsOverride', { width: 390, height: 810, deviceScaleFactor: 1, mobile: false })
    await delay(150)
    const narrowDialog = await evaluate(`(() => { const r = ${subDialog}.getBoundingClientRect(); return { left: r.left, top: r.top, right: r.right, bottom: r.bottom, width: innerWidth, height: innerHeight }; })()`)
    record(narrowDialog.left >= 0 && narrowDialog.top >= 0 && narrowDialog.right <= narrowDialog.width && narrowDialog.bottom <= narrowDialog.height,
      'Subtask detail dialog stays inside a 390x810 viewport', JSON.stringify(narrowDialog))
    await cdp.send('Emulation.setDeviceMetricsOverride', { width: 1440, height: 960, deviceScaleFactor: 1, mobile: false })
    await delay(150)
    await dispatchKey('Escape', 'Escape', 27)
    await until('Subtask popup closes after flush', `!document.querySelector('dialog.subtask-detail-dialog[open]')`)
    await delay(1000)
    const childAfterPopup = server.state.tasks.find(t => t.id === childCreated.id)
    record(!!childAfterPopup && childAfterPopup.body.includes('## 即时标题') && childAfterPopup.body.includes('**粗体**') &&
      /<u>[^\n]*浮工具[^\n]*<\/u>/.test(childAfterPopup.body) && /<mark data-color="green">[^\n]*浮工具[^\n]*<\/mark>/.test(childAfterPopup.body) &&
      childAfterPopup.body.includes('[键盘选择](https://example.com)') &&
      childAfterPopup.body.includes('中文') && childAfterPopup.body.includes('- [x] 检查项') &&
      childAfterPopup.body.includes('- [ ] 后续项') && childAfterPopup.body.includes('[父级链接](kl:00000000-0000-4000-8000-000000000005)'),
      'Structured Markdown edits serialize and persist through the existing task body contract',
      childAfterPopup && childAfterPopup.body)
    record(await evaluate(`document.querySelector('.detail .title-input') && document.querySelector('.detail .title-input').value === '门禁-右键戊'`),
      'Closing the child popup restores the original parent detail')
    await dispatchKey('Escape', 'Escape', 27)
    await until('Parent detail closes before narrow row inspection', `!document.querySelector('.detail .title-input')`)
    await cdp.send('Emulation.setDeviceMetricsOverride', { width: 390, height: 810, deviceScaleFactor: 1, mobile: false })
    await delay(150)
    const narrowMetaAlignment = await evaluate(`(() => {
      const row = Array.from(document.querySelectorAll('.task-row')).find(r => (r.textContent || '').indexOf('门禁-右键癸') !== -1);
      if (!row) return { found: false };
      const center = row.getBoundingClientRect().top + row.getBoundingClientRect().height / 2;
      const boxes = [];
      row.querySelectorAll('.task-title > svg.icon, .row-list > svg.icon, .row-list > span, .row-date').forEach(el => {
        const r = el.getBoundingClientRect();
        if (r.width && r.height) boxes.push({ name: el.tagName + '.' + String(el.getAttribute('class') || ''), delta: r.top + r.height / 2 - center });
      });
      return { found: true, boxes };
    })()`)
    record(narrowMetaAlignment.found && narrowMetaAlignment.boxes.length >= 4 && narrowMetaAlignment.boxes.every(box => Math.abs(box.delta) <= 1),
      'Visible task row metadata remains vertically centered at 390px width', JSON.stringify(narrowMetaAlignment))
    const narrowRowTags = await evaluate(rowTagLook)
    record(narrowRowTags.colors.length < 2 && ['+2', '+3'].includes(narrowRowTags.count) && narrowRowTags.dateClear &&
      narrowRowTags.titleWidth >= 42 && narrowRowTags.names === wideRowTags.names,
      'Narrow task row collapses excess tags into +N while leaving usable space for the title and date', JSON.stringify(narrowRowTags))
    await screenshotRegion(taggedRow, 'task-row-tag-chips-narrow', 5)
    await cdp.send('Emulation.setDeviceMetricsOverride', { width: 1440, height: 960, deviceScaleFactor: 1, mobile: false })
    await until('Expanding the same row restores both visible tag chips', `(${taggedRow}).querySelectorAll('.row-tag-visible .tag-chip').length === 2`)

    // 6g. 关联主任务: opens ParentPickerDialog, select candidate -> POST drop with targetParentId & parent in orderedIds.
    await rightClickRow('ctx-a6', 'Open context menu on ctx-a6 for 关联主任务')
    await clickContextItem('关联主任务', 'Click 关联主任务')
    await until('ParentPickerDialog modal opens', `Array.from(document.querySelectorAll('dialog[open]')).some(d => !!d.querySelector('#parent-picker-title'))`)
    const parentDlgExpr = `Array.from(document.querySelectorAll('dialog[open]')).find(d => !!d.querySelector('#parent-picker-title'))`
    await until('Parent candidates include ctx-a1', `Array.from(${parentDlgExpr}.querySelectorAll('.parent-candidate')).some(b => (b.textContent || '').trim() === '门禁-右键甲')`)
    const preDropCount = server.apiLog.filter(e => e.method === 'POST' && e.path === '/api/v1/tasks/ctx-a6/drop').length
    const preDropRanks = Object.fromEntries(server.state.tasks.filter(task => task.id !== 'ctx-a6').map(task => [task.id, task.sortOrder]))
    await realClick(`Array.from(${parentDlgExpr}.querySelectorAll('.parent-candidate')).find(b => (b.textContent || '').trim() === '门禁-右键甲')`, 'Choose 门禁-右键甲 as parent candidate')
    await until('ParentPickerDialog closes after selection', `!(${parentDlgExpr}) || !(${parentDlgExpr}).open`)
    const dropLogged = await pollNode(() => server.apiLog.filter(e => e.method === 'POST' && e.path === '/api/v1/tasks/ctx-a6/drop').length > preDropCount, 5000)
    await delay(200)
    const dropReq = server.apiLog.slice().reverse().find(e => e.method === 'POST' && e.path === '/api/v1/tasks/ctx-a6/drop')
    const ctxA6After = server.state.tasks.find(t => t.id === 'ctx-a6')
    record(
      dropLogged && !!dropReq && dropReq.body.targetId === 'ctx-a1' &&
        dropReq.body.mode === 'manual' && dropReq.body.placement === 'inside' &&
        /^[1-9][0-9]*$/.test(dropReq.body.version) && !('orderedIds' in dropReq.body) &&
        ctxA6After.parentId === 'ctx-a1' &&
        server.state.tasks.filter(task => task.id !== 'ctx-a6').every(task => task.sortOrder === preDropRanks[task.id]),
      '关联主任务 sends the versioned inside intent without rewriting unrelated sibling ranks',
      `dropBody=${JSON.stringify(dropReq && dropReq.body)}, parentId=${ctxA6After && ctxA6After.parentId}, cmdError=${await evaluate(`Array.from(document.querySelectorAll('.tasks .notice[role="alert"], dialog[open] [role="alert"]')).map(e => e.textContent.trim()).join('|')`)}`,
    )

    // 6h. 置顶 / 取消置顶 on an unpinned task (ctx-a7).
    await rightClickRow('ctx-a7', 'Open context menu on unpinned ctx-a7')
    await clickContextItem('置顶', 'Execute 置顶 from context menu')
    await pollNode(() => server.state.tasks.find(t => t.id === 'ctx-a7').starred === true, 5000)
    record(server.state.tasks.find(t => t.id === 'ctx-a7').starred === true, 'Context 置顶 sets starred=true (pinned)')
    await rightClickRow('ctx-a7', 'Reopen context menu on now-pinned ctx-a7')
    const hasUnpinItem = (await contextLabels()).includes('取消置顶')
    await clickContextItem('取消置顶', 'Execute 取消置顶 from context menu')
    await pollNode(() => server.state.tasks.find(t => t.id === 'ctx-a7').starred === false, 5000)
    record(hasUnpinItem && server.state.tasks.find(t => t.id === 'ctx-a7').starred === false, 'Pinned task shows 取消置顶 and executing it sets starred=false')

    const desktopContextButton = label => `Array.from(document.querySelectorAll(${JSON.stringify(rootMenuExpr + ' > .context-entry > button')})).find(b => b.textContent.trim() === ${JSON.stringify(label)})`
    const desktopContextRoundTrip = async (id, openMenu, scene, verifyDetail) => {
      const start = server.apiLog.length
      const baseline = server.state.tasks.map(task => [task.id, !!task.desktopOpen, !!task.starred])
      const target = () => server.state.tasks.find(task => task.id === id)
      await openMenu(`${scene}: open task context menu`)
      await screenshotRegion(rootMenuExpr, scene === 'List row' ? 'desktop-task-list-menu' : 'desktop-task-board-menu', 8)
      await realClick(desktopContextButton('贴到桌面'), `${scene}: pin only this task to the desktop`)
      record(await pollNode(() => target().desktopOpen === true), `${scene}: task is attached to the desktop`)
      record(await evaluate(`!document.querySelector('.detail .title-input')`), `${scene}: desktop action does not open task detail`)
      if (verifyDetail) await verifyDetail()
      await openMenu(`${scene}: reopen the same task context menu`)
      await realClick(desktopContextButton('从桌面移除便签'), `${scene}: remove only this desktop note`)
      record(await pollNode(() => target().desktopOpen === false), `${scene}: desktop note is removed`)
      const writes = server.apiLog.slice(start).filter(entry => entry.method !== 'GET')
      record(writes.length === 2 && writes.every((entry, index) => entry.method === 'PUT' &&
        entry.path === `/api/v1/tasks/${encodeURIComponent(id)}/desktop-note` && entry.body.open === (index === 0)) &&
        JSON.stringify(baseline) === JSON.stringify(server.state.tasks.map(task => [task.id, !!task.desktopOpen, !!task.starred])),
      `${scene}: desktop actions never change another task or its task-list pin`, JSON.stringify(writes))
    }
    await closeDetailViaEsc()
    await desktopContextRoundTrip('ctx-a7', label => rightClickRow('ctx-a7', label), 'List row', async () => {
      await realClick(`(${rowByIdExpr('ctx-a7')}).querySelector('.task-title')`, 'Open the same task in detail')
      await realClick('.detail summary[aria-label="详情更多操作"]', 'Open detail menu after pinning via the task row')
      record(await evaluate(`Array.from(document.querySelectorAll('.detail .popup button')).some(b =>
        b.textContent.trim() === '从桌面移除便签' && b.getAttribute('aria-pressed') === 'true')`),
      'The existing detail menu reflects the desktop state set by the task row')
      await dispatchKey('Escape', 'Escape', 27)
      await closeDetailViaEsc()
    })

    // 6i. 放弃 / 恢复为待办 on ctx-a8.
    await rightClickRow('ctx-a8', 'Open context menu on ctx-a8 for 放弃')
    await clickContextItem('放弃', 'Execute 放弃 from context menu')
    await pollNode(() => server.state.tasks.find(t => t.id === 'ctx-a8').status === 'abandoned', 5000)
    record(
      server.state.tasks.find(t => t.id === 'ctx-a8').status === 'abandoned' &&
        !(await evaluate(`Array.from(document.querySelectorAll('.task-row .task-title')).some(b => (b.textContent || '').trim() === '门禁-右键辛')`)),
      'Context 放弃 sets status=abandoned and hides task from 所有 view',
    )
    await clickByText('#sidebar .nav-item', '已放弃', 'Navigate to 已放弃 scope to restore ctx-a8')
    await until('已放弃 scope shows ctx-a8', `Array.from(document.querySelectorAll('.task-row .task-title')).some(b => (b.textContent || '').trim() === '门禁-右键辛')`)
    await rightClickRow('ctx-a8', 'Open context menu in 已放弃 on ctx-a8')
    await clickContextItem('恢复为待办', 'Execute 恢复为待办 from context menu')
    await pollNode(() => server.state.tasks.find(t => t.id === 'ctx-a8').status === 'active', 5000)
    record(server.state.tasks.find(t => t.id === 'ctx-a8').status === 'active' && server.state.tasks.find(t => t.id === 'ctx-a8').completed === false,
      'Context 恢复为待办 restores abandoned task to active')

    // 6j. 标签 shared TagDialog: edit tags, save -> PATCH tags array.
    await rightClickRow('ctx-a9', 'Open context menu on ctx-a9 for 标签')
    await clickContextItem('标签', 'Click 标签 in context menu')
    await until('TagDialog shared modal opens with #tags-title', `Array.from(document.querySelectorAll('dialog[open]')).some(d => !!d.querySelector('#tags-title') && d.querySelector('#tags-title').textContent.trim() === '编辑标签')`)
    const tagDlgExpr = `Array.from(document.querySelectorAll('dialog[open]')).find(d => d.querySelector('#tags-title'))`
    const tagInputExpr = `${tagDlgExpr}.querySelector('input[type="text"]')`
    await evaluate(`(() => { const el = ${tagInputExpr}; el.value = ''; el.dispatchEvent(new Event('input', { bubbles: true })); return true })()`)
    await typeRealText(tagInputExpr, '门禁标签一, 门禁标签二', 'Type tags into shared TagDialog')
    await realClick(`${tagDlgExpr}.querySelector('footer button.primary')`, 'Save TagDialog via 保存')
    await until('TagDialog closes after save', `!(${tagDlgExpr}) || !(${tagDlgExpr}).open`)
    await pollNode(() => (server.state.tasks.find(t => t.id === 'ctx-a9').tags || []).length === 2, 5000)
    record(
      JSON.stringify(server.state.tasks.find(t => t.id === 'ctx-a9').tags) === JSON.stringify(['门禁标签一', '门禁标签二']),
      '标签 shared dialog saves tags via PATCH and updates task tags',
      JSON.stringify(server.state.tasks.find(t => t.id === 'ctx-a9').tags),
    )

    // 6k. 创建副本: duplicate ctx-a10 which has tags/dates/checklist/recurrence/reminders.
    const preDupTaskIds = new Set(server.state.tasks.map(t => t.id))
    const preDupCount = postTaskCount()
    await rightClickRow('ctx-a10', 'Open context menu on ctx-a10 for 创建副本')
    await clickContextItem('创建副本', 'Execute 创建副本 from context menu')
    const dupTask = await pollNode(() => server.state.tasks.find(t => !preDupTaskIds.has(t.id)), 8000)
    await delay(200)
    const dupPost = server.apiLog.slice().reverse().find(e => e.method === 'POST' && e.path === '/api/v1/tasks/ctx-a10/duplicate')
    record(
      postTaskCount() === preDupCount && !!dupPost && Object.keys(dupPost.body).join(',') === 'revision' && !!dupTask,
      '创建副本 calls POST /tasks/{id}/duplicate with {revision} and inserts a new task',
    )
    if (dupTask) {
      const srcA10 = server.state.tasks.find(t => t.id === 'ctx-a10')
      record(
        dupTask.title === srcA10.title && dupTask.allDayDate === srcA10.allDayDate && dupTask.allDayEndDate === srcA10.allDayEndDate &&
          dupTask.parentId === null && dupTask.reminders.length === 0 && dupTask.recurrence === 'none' &&
          JSON.stringify(dupTask.tags) === JSON.stringify(srcA10.tags) &&
          dupTask.checklist.length === srcA10.checklist.length && dupTask.checklist[0].done === true && dupTask.checklist[0].id !== srcA10.checklist[0].id,
        'Duplicate matches TaskStore::cloneTask semantics (keeps range/tags/checklist with fresh id, resets reminders/recurrence/parent)',
        `copyId=${dupTask.id}`,
      )
    }

    // 6l. 复制链接: must copy kl:<id> and never leak token.
    await evaluate(`(() => {
      window.__KL78_COPIED__ = [];
      if (navigator.clipboard && navigator.clipboard.writeText) {
        const orig = navigator.clipboard.writeText.bind(navigator.clipboard);
        navigator.clipboard.writeText = function (text) {
          window.__KL78_COPIED__.push(String(text));
          return orig(text).catch(function () { return undefined; });
        };
      }
      const origExec = document.execCommand.bind(document);
      document.execCommand = function (cmd) {
        if (cmd === 'copy') {
          const ta = document.querySelector('textarea[readonly]');
          if (ta) window.__KL78_COPIED__.push(ta.value);
        }
        return origExec(cmd);
      };
      return true;
    })()`)
    await rightClickRow('ctx-a11', 'Open context menu on ctx-a11 for 复制链接')
    await clickContextItem('复制链接', 'Execute 复制链接 from context menu')
    await until('链接已复制 notice appears', `(document.querySelector('.undo-toast') || { textContent: '' }).textContent.indexOf('链接已复制') !== -1`, 5000)
    const copiedLinks = await evaluate(`window.__KL78_COPIED__ || []`)
    record(
      copiedLinks.some(text => text === 'kl:ctx-a11') && copiedLinks.every(text => !text.includes(FIXED_TOKEN) && !text.includes('token')),
      '复制链接 copies exact kl:<id> link with zero token leakage',
      JSON.stringify(copiedLinks),
    )

    await delay(150)
    const focusAfterLink = await evaluate(`document.activeElement && document.activeElement.className`)
    record(String(focusAfterLink).includes('task-title'), 'Focus returns to row .task-title after context command closes menu', String(focusAfterLink))

    // 6m. 转换为笔记 then 转换为任务 on ctx-a12 (undated leaf task).
    await rightClickRow('ctx-a12', 'Open context menu on ctx-a12 for 转换为笔记')
    await clickContextItem('转换为笔记', 'Execute 转换为笔记')
    await pollNode(() => server.state.tasks.find(t => t.id === 'ctx-a12').kind === 'note', 5000)
    const noteConvPost = server.apiLog.slice().reverse().find(e => e.method === 'POST' && e.path === '/api/v1/tasks/ctx-a12/convert')
    record(
      !!noteConvPost && noteConvPost.body.kind === 'note' && server.state.tasks.find(t => t.id === 'ctx-a12').kind === 'note',
      '任务转笔记 POSTs kind:"note" and updates task kind in UI store',
    )
    // Task converted to note is now in 所有 (notes match all). Open context menu on it again.
    await rightClickRow('ctx-a12', 'Open context menu on converted note ctx-a12')
    const noteMenuLabels = await contextLabels()
    record(
      noteMenuLabels.includes('转换为任务') && !noteMenuLabels.includes('添加子任务') && !noteMenuLabels.includes('放弃'),
      'Note context menu offers 转换为任务 and hides task-only commands', noteMenuLabels.join(', '),
    )
    await clickContextItem('转换为任务', 'Execute 转换为任务 to convert back')
    await pollNode(() => server.state.tasks.find(t => t.id === 'ctx-a12').kind === 'task', 5000)
    record(server.state.tasks.find(t => t.id === 'ctx-a12').kind === 'task', '转换回任务 POSTs kind:"task" and restores kind to task')

    // Verify note hiding contract on fresh server responses (note -> hidden fields; back to task -> original restored).
    await rightClickRow('ctx-a12', 'Open context menu on ctx-a12 again to verify note field suspension contract')
    await clickContextItem('转换为笔记', 'Convert ctx-a12 to note a second time for contract check')
    await pollNode(() => server.state.tasks.find(t => t.id === 'ctx-a12').kind === 'note', 5000)
    const fetchSnapFromServer = async () => {
      const r = await fetch(server.origin + '/api/v1/tasks', { headers: { Authorization: 'Bearer ' + FIXED_TOKEN } })
      return r.json()
    }
    const snapWhileNote = await fetchSnapFromServer()
    const noteInSnap = snapWhileNote.tasks.find(t => t.id === 'ctx-a12')
    const underlyingA12 = server.state.tasks.find(t => t.id === 'ctx-a12')
    record(
      !!noteInSnap && noteInSnap.allDayDate === shiftDayIso(baseToday, 4) && noteInSnap.allDayEndDate === null &&
        noteInSnap.effectiveDate === shiftDayIso(baseToday, 4) &&
        noteInSnap.startAtUtcMs === null && noteInSnap.dueAtUtcMs === null && noteInSnap.recurrence === 'none' &&
        noteInSnap.continuousReminder === false && Array.isArray(noteInSnap.reminders) && noteInSnap.reminders.length === 0 &&
        underlyingA12.allDayDate === shiftDayIso(baseToday, 4) && underlyingA12.reminders.some(r => r.id === 'rem-a12-keep'),
      'Note snapshot keeps allDayDate/effectiveDate but hides reminders/recurrence/continuous while underlying store preserves them',
      JSON.stringify(noteInSnap && { allDayDate: noteInSnap.allDayDate, effectiveDate: noteInSnap.effectiveDate, rec: noteInSnap.recurrence, rem: noteInSnap.reminders.length, continuous: noteInSnap.continuousReminder }),
    )
    await rightClickRow('ctx-a12', 'Open note context menu to restore task fields')
    await clickContextItem('转换为任务', 'Convert note ctx-a12 back to task for field restoration check')
    await pollNode(() => server.state.tasks.find(t => t.id === 'ctx-a12').kind === 'task', 5000)
    const snapRestored = await fetchSnapFromServer()
    const restoredA12 = snapRestored.tasks.find(t => t.id === 'ctx-a12')
    record(
      !!restoredA12 && restoredA12.kind === 'task' && restoredA12.allDayDate === shiftDayIso(baseToday, 4),
      'Converting note back to task restores original allDayDate', JSON.stringify(restoredA12 && restoredA12.allDayDate),
    )
    record(
      !!restoredA12 && Array.isArray(restoredA12.reminders) && restoredA12.reminders.some(r => r.id === 'rem-a12-keep'),
      'Converting note back to task restores original reminder id rem-a12-keep',
    )

    // 6n. 删除: window.confirm auto-accepted, PATCH deleted:true and row leaves 所有.
    const preConfirmCount = await evaluate(`window.__KL78_CONFIRMS__.length`)
    await rightClickRow('ctx-del', 'Open context menu on ctx-del for 删除')
    await clickContextItem('删除', 'Execute 删除 from context menu')
    await pollNode(() => server.state.tasks.find(t => t.id === 'ctx-del')?.deleted === true, 5000)
    await delay(250)
    const deletePatch = server.apiLog.slice().reverse().find(e => e.method === 'PATCH' && e.path === '/api/v1/tasks/ctx-del')
    const confirmsAfter = await evaluate(`window.__KL78_CONFIRMS__.slice(${preConfirmCount})`)
    record(
      !!deletePatch && deletePatch.body.deleted === true && Object.keys(deletePatch.body).sort().join(',') === 'deleted,revision' &&
        server.state.tasks.find(t => t.id === 'ctx-del').deleted === true && confirmsAfter.length >= 1 &&
        !(await evaluate(`Array.from(document.querySelectorAll('.task-row .task-title')).some(b => (b.textContent || '').trim() === '门禁-右键待删')`)),
      '删除 asks confirm, PATCHes {deleted:true, revision}, and removes row from active view',
      `confirms=${JSON.stringify(confirmsAfter)}`,
    )

    await evaluate(`if (window.__KL78_ORIG_CONFIRM__) window.confirm = window.__KL78_ORIG_CONFIRM__`)

    // ------------------------------------------------------------------
    // 7. MiniCalendar: collapse(7)/expand(42), 12-month panel, month/year
    //    paging, cross-day task dots, selected-dot contrast, keyboard
    //    navigation + .keyboard-nav, statutory holiday badges & bounds.
    // ------------------------------------------------------------------
    await evaluate(`(() => { if (document.activeElement && document.activeElement.blur) document.activeElement.blur(); return true })()`)
    await dispatchKey('Escape', 'Escape', 27)
    await delay(100)
    await realClick('nav.rail button[aria-label="任务"]', 'MiniCalendar: click rail 任务 to return to task list and show sidebar')
    await until('MiniCalendar: sidebar visible and task pane active', `(() => {
      const sb = document.getElementById('sidebar');
      return sb && sb.offsetParent !== null && !!document.getElementById('quick-add');
    })()`)
    await delay(150)

    const miniClick = (rel, label) => realClick('.mini-calendar ' + rel, label)
    const miniUntil = (relExpr, label) => until(label, '(() => { const root = document.querySelector(\'.mini-calendar\'); return !!root && (' + relExpr + '); })()')

    await clickByText('#sidebar .nav-item', '今天', 'MiniCalendar: reset scope to 今天')
    await until('MiniCalendar: 今天 scope active', "document.querySelector('#view-name') && document.querySelector('#view-name').textContent === '今天'")
    await delay(150)
    const miniInitExpanded = await evaluate("document.querySelector('.mini-calendar .mini-handle').getAttribute('aria-expanded')")
    if (miniInitExpanded === 'true') {
      await miniClick('.mini-handle', 'Collapse mini calendar via handle before exact-count checks')
      await delay(120)
    }
    const miniCollapsedInfo = await evaluate(`(() => {
      const root = document.querySelector('.mini-calendar');
      return {
        expandedAttr: root.querySelector('.mini-handle').getAttribute('aria-expanded'),
        expandedClass: root.classList.contains('is-expanded'),
        days: root.querySelectorAll('.mini-day').length,
        weekLabels: root.querySelectorAll('.mini-day .mini-label').length,
        ariaLabel: root.querySelector('.mini-days').getAttribute('aria-label'),
        monthHeaderPresent: !!root.querySelector('.month-nav-header'),
      };
    })()`)
    record(
      miniCollapsedInfo.days === 7 && miniCollapsedInfo.expandedAttr === 'false' && !miniCollapsedInfo.expandedClass &&
        miniCollapsedInfo.weekLabels === 7 && miniCollapsedInfo.ariaLabel === '本周' && !miniCollapsedInfo.monthHeaderPresent,
      'Collapsed mini calendar renders exactly 7 day cells with weekday labels and no month header',
      JSON.stringify(miniCollapsedInfo),
    )

    const listMiniHandle = `document.querySelector('.list-mini-calendar .mini-handle')`
    const readMiniHandle = `(() => {
      const button = ${listMiniHandle};
      const box = button.getBoundingClientRect(), style = getComputedStyle(button);
      const icon = getComputedStyle(button.querySelector('.icon'));
      return { opacity: style.opacity, width: box.width, height: box.height,
        inset: box.top - button.parentElement.getBoundingClientRect().top,
        radius: style.borderRadius, bg: style.backgroundColor, icon: icon.color, transform: icon.transform };
    })()`
    await cdp.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: 550, y: 300 })
    await evaluate(`document.activeElement.blur()`)
    await until('Mini handle is hidden outside the calendar', `getComputedStyle(${listMiniHandle}).opacity === '0'`)
    record((await evaluate(readMiniHandle)).opacity === '0', 'List mini calendar hides the handle with no hover or focus')
    await screenshotRegion('.list-mini-calendar', 'list-mini-calendar-idle')
    const miniHover = await evaluate(`(() => {
      const r = document.querySelector('.list-mini-calendar .mini-day').getBoundingClientRect();
      return { x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2) };
    })()`)
    await cdp.send('Input.dispatchMouseEvent', { type: 'mouseMoved', ...miniHover })
    await until('Mini calendar hover reveals the expand control', `getComputedStyle(${listMiniHandle}).opacity === '1'`)
    const collapsedHandle = await evaluate(readMiniHandle)
    record(collapsedHandle.opacity === '1' && collapsedHandle.width === 36 && collapsedHandle.height === 12 && collapsedHandle.inset === 1 &&
      collapsedHandle.radius === '0px 0px 4px 4px' && collapsedHandle.bg === 'rgba(25, 25, 25, 0.2)' &&
      collapsedHandle.icon === 'rgb(255, 255, 255)' && /^matrix\(-1, [^,]+, [^,]+, -1,/.test(collapsedHandle.transform),
      'Hover shows a gray tab with a white upward expand triangle at the separator', JSON.stringify(collapsedHandle))
    await screenshotRegion('.list-mini-calendar', 'list-mini-calendar-hover-collapsed')
    await cdp.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: 550, y: 300 })
    await evaluate(`${listMiniHandle}.focus()`)
    await until('Keyboard focus reveals the mini calendar handle', `getComputedStyle(${listMiniHandle}).opacity === '1'`)
    record((await evaluate(readMiniHandle)).opacity === '1', 'Mini calendar arrow remains available to keyboard users without hover')

    await miniClick('.mini-handle', 'Expand mini calendar via handle')
    await delay(120)
    const expandedInfo = await evaluate(`(() => {
      const root = document.querySelector('.mini-calendar');
      const title = root.querySelector('.month-nav-title');
      return {
        days: root.querySelectorAll('.mini-day').length,
        weekdays: root.querySelectorAll('.mini-weekdays small').length,
        expandedAttr: root.querySelector('.mini-handle').getAttribute('aria-expanded'),
        expandedClass: root.classList.contains('is-expanded'),
        ariaLabel: root.querySelector('.mini-days').getAttribute('aria-label'),
        titleText: title && title.textContent.trim(),
        handleLabel: root.querySelector('.mini-handle').getAttribute('aria-label'),
      };
    })()`)
    record(
      expandedInfo.days === 42 && expandedInfo.weekdays === 7 && expandedInfo.expandedAttr === 'true' &&
        expandedInfo.expandedClass && expandedInfo.titleText && expandedInfo.handleLabel === '收起日历',
      'Expanded mini calendar renders exactly 42 day cells and 7 weekday headers',
      JSON.stringify(expandedInfo),
    )
    await until('Expand animation finishes with a down arrow', `getComputedStyle(${listMiniHandle}.querySelector('.icon')).transform === 'none'`)
    const expandedHandle = await evaluate(readMiniHandle)
    record(expandedHandle.opacity === '1' && expandedHandle.transform === 'none', 'Expanded list mini calendar shows the white downward collapse triangle', JSON.stringify(expandedHandle))
    await screenshotRegion('.mini-calendar', 'mini-calendar-expanded')

    // 12-month panel via title button, prev/next year, pick month.
    await miniClick('.month-nav-title', 'Click mini calendar month title to open 12-month panel')
    await miniUntil("!root.querySelector('.month-nav-panel').hidden", 'Mini calendar 12-month panel opens')
    await delay(100)
    const panelOpenInfo = await evaluate(`(() => {
      const root = document.querySelector('.mini-calendar');
      const months = Array.from(root.querySelectorAll('.month-nav-month'));
      const r = root.querySelector('.month-nav-panel').getBoundingClientRect();
      const active = document.activeElement;
      return {
        isPanel: root.querySelector('.month-nav').classList.contains('is-panel'),
        count: months.length,
        labels: months.map(b => b.textContent.trim()),
        title: root.querySelector('.month-nav-title').textContent.trim(),
        prevLabel: root.querySelector('.month-nav-btn.is-prev').getAttribute('aria-label'),
        nextLabel: root.querySelector('.month-nav-btn.is-next').getAttribute('aria-label'),
        gridVisibility: getComputedStyle(root.querySelector('.month-nav-grid')).visibility,
        panelWidth: r.width, panelHeight: r.height,
        activeMonth: active && active.classList.contains('month-nav-month') ? active.getAttribute('data-month') : null,
      };
    })()`)
    record(
      panelOpenInfo.isPanel && panelOpenInfo.count === 12 &&
        panelOpenInfo.labels.join(',') === ['1月','2月','3月','4月','5月','6月','7月','8月','9月','10月','11月','12月'].join(',') &&
        panelOpenInfo.prevLabel === '上一年' && panelOpenInfo.nextLabel === '下一年' &&
        panelOpenInfo.gridVisibility === 'hidden' && panelOpenInfo.panelWidth > 100 && panelOpenInfo.panelHeight > 100 &&
        !!panelOpenInfo.activeMonth,
      'Month title opens 12-month panel with 上一年/下一年 buttons and hidden day grid',
      JSON.stringify(panelOpenInfo),
    )
    const panelYear0 = Number(panelOpenInfo.title.replace('年', ''))
    await miniClick('.month-nav-btn.is-next', 'Panel 下一年 click (+1 year)')
    await delay(80)
    await miniClick('.month-nav-btn.is-next', 'Panel 下一年 click again (+1 year)')
    await delay(80)
    const yearAfterTwoNext = await evaluate("Number(document.querySelector('.mini-calendar .month-nav-title').textContent.trim().replace('年', ''))")
    await miniClick('.month-nav-btn.is-prev', 'Panel 上一年 click (-1 year)')
    await delay(80)
    const yearAfterOnePrev = await evaluate("Number(document.querySelector('.mini-calendar .month-nav-title').textContent.trim().replace('年', ''))")
    record(yearAfterTwoNext === panelYear0 + 2 && yearAfterOnePrev === panelYear0 + 1,
      'Panel 下一年/上一年 buttons page by exact calendar years', 'start=' + panelYear0 + ', afterNext2=' + yearAfterTwoNext + ', afterPrev1=' + yearAfterOnePrev)

    // Pick March in current panel year -> panel closes, returns to day cells of that month.
    const pickYear = yearAfterOnePrev
    const pickMonthValue = pickYear + '-03'
    await miniClick('.month-nav-month[data-month="' + pickMonthValue + '"]', 'Pick ' + pickMonthValue + ' in 12-month panel')
    await delay(150)
    const afterPick = await evaluate(`(() => {
      const root = document.querySelector('.mini-calendar');
      const days = Array.from(root.querySelectorAll('.mini-day'));
      return {
        panelHidden: root.querySelector('.month-nav-panel').hidden,
        isPanel: root.querySelector('.month-nav').classList.contains('is-panel'),
        title: root.querySelector('.month-nav-title').textContent.trim(),
        daysCount: days.length,
        nonOutsideCount: days.filter(d => !d.classList.contains('is-outside')).length,
        firstDay: days[0].getAttribute('data-day'),
        activeClass: document.activeElement ? document.activeElement.className : '',
      };
    })()`)
    const marchDaysExpected = new Date(Date.UTC(pickYear, 3, 0)).getUTCDate()
    record(
      afterPick.panelHidden && !afterPick.isPanel && afterPick.title === pickYear + '年3月' &&
        afterPick.daysCount === 42 && afterPick.nonOutsideCount === marchDaysExpected,
      "Picking a month from panel returns to that month's day grid and closes panel",
      JSON.stringify(afterPick),
    )

    // Ordinary prev/next month paging.
    await miniClick('.month-nav-btn.is-prev', 'Mini 上一月 click')
    await delay(120)
    const prevMonthInfo = await evaluate(`(() => {
      const root = document.querySelector('.mini-calendar');
      return {
        title: root.querySelector('.month-nav-title').textContent.trim(),
        prevLabel: root.querySelector('.month-nav-btn.is-prev').getAttribute('aria-label'),
        days: root.querySelectorAll('.mini-day').length,
      };
    })()`)
    await miniClick('.month-nav-btn.is-next', 'Mini 下一月 click back to March')
    await delay(120)
    const nextMonthInfo = await evaluate(`(() => {
      const root = document.querySelector('.mini-calendar');
      return {
        title: root.querySelector('.month-nav-title').textContent.trim(),
        prevLabel: root.querySelector('.month-nav-btn.is-prev').getAttribute('aria-label'),
      };
    })()`)
    record(prevMonthInfo.title === pickYear + '年2月' && prevMonthInfo.prevLabel === '上一月' && prevMonthInfo.days === 42 &&
      nextMonthInfo.title === pickYear + '年3月' && nextMonthInfo.prevLabel === '上一月',
      'Normal 上一月 / 下一月 page between adjacent months and restore aria-labels', JSON.stringify({ prevMonthInfo, nextMonthInfo }))

    // Helper to navigate mini calendar to (year, month) via panel paging + month pick.
    const navigateMiniMonth = async (year, month, label) => {
      const openNow = await evaluate("!document.querySelector('.mini-calendar .month-nav-panel').hidden")
      if (!openNow) {
        await miniClick('.month-nav-title', label + ': open month panel')
        await miniUntil("!root.querySelector('.month-nav-panel').hidden", label + ': panel open')
      }
      await delay(60)
      for (let i = 0; i < 30; i++) {
        const curY = await evaluate("Number(document.querySelector('.mini-calendar .month-nav-title').textContent.trim().slice(0, 4))")
        if (curY === year) break
        await miniClick('.month-nav-btn.' + (curY < year ? 'is-next' : 'is-prev'), label + ': page year toward ' + year)
        await delay(50)
      }
      const ym = String(year) + '-' + String(month).padStart(2, '0')
      await miniClick('.month-nav-month[data-month="' + ym + '"]', label + ': pick ' + ym)
      await miniUntil("root.querySelector('.month-nav-title').textContent.trim() === '" + year + '年' + month + "月'", label + ': month shown')
      await delay(120)
    }

    // gate-span-t1 was shifted +3 days by Section 4; read its current live span from server state.
    const liveSpanTask = server.state.tasks.find(t => t.id === 'gate-span-t1')
    const liveSpanStartDay = shanghaiDateOf(liveSpanTask.startAtUtcMs)
    const liveSpanEndDay = shanghaiDateOf(liveSpanTask.dueAtUtcMs)
    await navigateMiniMonth(Number(liveSpanStartDay.slice(0, 4)), Number(liveSpanStartDay.slice(5, 7)), 'Navigate to live cross-day span start month')
    const spanDotDays = [liveSpanStartDay, shiftDayIso(liveSpanStartDay, 1), liveSpanEndDay]
    const spanDots = await evaluate(`(() => {
      const root = document.querySelector('.mini-calendar');
      const days = ${JSON.stringify(spanDotDays)};
      return days.map(day => {
        const btn = root.querySelector('.mini-day[data-day="' + day + '"]');
        if (!btn) return { day, missing: true };
        const dot = btn.querySelector('.mini-dot');
        const cs = getComputedStyle(dot);
        return {
          day,
          hasClass: dot.classList.contains('has-tasks'),
          visibility: cs.visibility,
          bg: cs.backgroundColor,
          aria: btn.getAttribute('aria-label'),
        };
      });
    })()`)
    record(
      spanDots.length === 3 && spanDots.every(d => !d.missing && d.hasClass && d.visibility === 'visible' && (d.aria || '').includes('项任务')),
      'Cross-day timed task shows visible task dot on start, middle, and end days in mini calendar',
      JSON.stringify(spanDots),
    )

    // Select start day (has tasks): dot vs effective background contrast via computed style.
    await miniClick('.mini-day[data-day="' + liveSpanStartDay + '"]', 'Select cross-day start day with tasks in mini calendar')
    await until('Day scope active for selected span start day', "document.querySelector('#view-name') && /^\\d+月\\d+日$/.test(document.querySelector('#view-name').textContent.trim())")
    await delay(120)
    const contrastInfo = await evaluate(`(() => {
      const btn = document.querySelector('.mini-calendar .mini-day[data-day="${liveSpanStartDay}"]');
      const dot = btn && btn.querySelector('.mini-dot');
      if (!btn || !dot) return { missing: true };
      let bgEl = dot.parentElement;
      let bg = 'rgba(0, 0, 0, 0)';
      while (bgEl) {
        const c = getComputedStyle(bgEl).backgroundColor;
        const m = /rgba?\\(([^)]+)\\)/.exec(c);
        const alpha = m && m[1].split(',').length === 4 ? Number(m[1].split(',')[3]) : (c === 'transparent' ? 0 : 1);
        if (alpha > 0) { bg = c; break; }
        bgEl = bgEl.parentElement;
      }
      const dotBg = getComputedStyle(dot).backgroundColor;
      const toRgb = str => (str.match(/[\\d.]+/g) || [0, 0, 0]).slice(0, 3).map(Number);
      const lum = rgb => {
        const s = rgb.map(v => { const x = v / 255; return x <= 0.03928 ? x / 12.92 : Math.pow((x + 0.055) / 1.055, 2.4); });
        return 0.2126 * s[0] + 0.7152 * s[1] + 0.0722 * s[2];
      };
      const l1 = lum(toRgb(dotBg)), l2 = lum(toRgb(bg));
      const ratio = (Math.max(l1, l2) + 0.05) / (Math.min(l1, l2) + 0.05);
      return {
        selected: btn.classList.contains('is-selected'), ariaCurrent: btn.getAttribute('aria-current'),
        dotVisibility: getComputedStyle(dot).visibility,
        dotBg, bg, ratio, w: dot.getBoundingClientRect().width, h: dot.getBoundingClientRect().height,
      };
    })()`)
    record(
      !contrastInfo.missing && contrastInfo.selected && contrastInfo.dotVisibility === 'visible' &&
        contrastInfo.dotBg !== contrastInfo.bg && contrastInfo.ratio > 1.5 &&
        contrastInfo.w >= 3 && contrastInfo.h >= 3,
      'Selected day with tasks has visible .mini-dot with distinct computed color/contrast vs background',
      JSON.stringify(contrastInfo),
    )
    await screenshotRegion('.mini-calendar', 'mini-calendar-selected-with-dot')

    // Keyboard navigation: real CDP ArrowRight moves real focus and sets document.documentElement.keyboard-nav.
    await evaluate("document.querySelector('.mini-calendar .mini-day[data-day=\"" + liveSpanStartDay + "\"]').focus()")
    const focusBeforeKey = await evaluate("document.activeElement.getAttribute('data-day')")
    await cdp.send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: 'ArrowRight', code: 'ArrowRight', windowsVirtualKeyCode: 39, nativeVirtualKeyCode: 39 })
    await cdp.send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'ArrowRight', code: 'ArrowRight', windowsVirtualKeyCode: 39, nativeVirtualKeyCode: 39 })
    await delay(180)
    const afterArrow = await evaluate(`(() => {
      const root = document.querySelector('.mini-calendar');
      const active = document.activeElement;
      const tabZero = Array.from(root.querySelectorAll('.mini-day')).filter(b => b.getAttribute('tabindex') === '0');
      const cs = getComputedStyle(active);
      return {
        activeDay: active.getAttribute('data-day'),
        inMini: root.contains(active),
        keyboardNavClass: document.documentElement.classList.contains('keyboard-nav'),
        tabZeroCount: tabZero.length,
        tabZeroDay: tabZero[0] ? tabZero[0].getAttribute('data-day') : null,
        outlineStyle: cs.outlineStyle,
        outlineWidth: cs.outlineWidth,
      };
    })()`)
    record(
      afterArrow.inMini && afterArrow.activeDay === shiftDayIso(focusBeforeKey, 1) &&
        afterArrow.keyboardNavClass && afterArrow.tabZeroCount === 1 && afterArrow.tabZeroDay === afterArrow.activeDay &&
        afterArrow.outlineStyle === 'solid' && parseFloat(afterArrow.outlineWidth) >= 2,
      'ArrowRight on mini day moves real focus to next day, updates roving tabindex, adds .keyboard-nav and focus outline',
      JSON.stringify(afterArrow),
    )
    await dispatchKey('End', 'End', 35)
    await delay(120)
    const afterEnd = await evaluate("document.activeElement.getAttribute('data-day')")
    await dispatchKey('Home', 'Home', 36)
    await delay(120)
    const afterHome = await evaluate("document.activeElement.getAttribute('data-day')")
    const endWeekday = new Date(afterEnd + 'T00:00:00Z').getUTCDay()
    const homeWeekday = new Date(afterHome + 'T00:00:00Z').getUTCDay()
    record(endWeekday === 0 && homeWeekday === 1, 'Home/End keyboard navigation moves to Monday and Sunday of the week', 'home=' + afterHome + '(dow=' + homeWeekday + '), end=' + afterEnd + '(dow=' + endWeekday + ')')

    // Keyboard handle toggle moves focus into the grid's anchor day.
    const pressButtonKey = async (key, code, vk, text) => {
      await cdp.send('Input.dispatchKeyEvent', { type: 'keyDown', key, code, windowsVirtualKeyCode: vk, nativeVirtualKeyCode: vk, text, unmodifiedText: text })
      await cdp.send('Input.dispatchKeyEvent', { type: 'keyUp', key, code, windowsVirtualKeyCode: vk, nativeVirtualKeyCode: vk })
    }
    await evaluate("document.querySelector('.mini-calendar .mini-handle').focus()")
    await pressButtonKey(' ', 'Space', 32, ' ')
    await delay(150)
    const kbToggleState = await evaluate(`(() => {
      const root = document.querySelector('.mini-calendar');
      return {
        expanded: root.querySelector('.mini-handle').getAttribute('aria-expanded'),
        days: root.querySelectorAll('.mini-day').length,
        focusInGrid: root.querySelector('.mini-days').contains(document.activeElement),
        keyboardNav: document.documentElement.classList.contains('keyboard-nav'),
      };
    })()`)
    record(
      kbToggleState.expanded === 'false' && kbToggleState.days === 7 && kbToggleState.focusInGrid && kbToggleState.keyboardNav,
      'Keyboard activation on mini handle collapses to 7 days and moves focus to anchor day',
      JSON.stringify(kbToggleState),
    )
    await evaluate("document.querySelector('.mini-calendar .mini-handle').focus()")
    await pressButtonKey('Enter', 'Enter', 13, String.fromCharCode(13))
    await delay(150)
    record(await evaluate("(() => { const r = document.querySelector('.mini-calendar'); const a = document.activeElement; return r.querySelectorAll('.mini-day').length === 42 && r.contains(a) && a.classList.contains('mini-day'); })()"),
      'Keyboard Enter on mini handle re-expands to 42 days with focus inside day grid')

    // Pointer click removes .keyboard-nav (mouse mode).
    await miniClick('.mini-day[data-day="' + baseToday + '"]', 'Mouse click mini day to exit keyboard mode')
    await delay(100)
    record(!(await evaluate("document.documentElement.classList.contains('keyboard-nav')")), 'Pointer interaction removes .keyboard-nav class from <html>')

    // Statutory holidays: navigate via panel to 2026-10 (National Day 10/1..10/7, workday 10/10).
    await navigateMiniMonth(2026, 10, 'Holiday Oct 2026')
    const octInfo = await evaluate(`(() => {
      const root = document.querySelector('.mini-calendar');
      const read = day => {
        const btn = root.querySelector('.mini-day[data-day="' + day + '"]');
        if (!btn) return null;
        const icon = btn.querySelector('svg.mini-holiday use');
        return { day, href: icon ? icon.getAttribute('href') : null, aria: btn.getAttribute('aria-label') };
      };
      return ['2026-10-01', '2026-10-07', '2026-10-08', '2026-10-10', '2026-10-11'].map(read);
    })()`)
    record(
      octInfo[0] && octInfo[0].href === '#kl-calendar-holiday' && octInfo[0].aria.includes('法定节假日') &&
        octInfo[1] && octInfo[1].href === '#kl-calendar-holiday' && octInfo[1].aria.includes('法定节假日') &&
        octInfo[2] && octInfo[2].href === null && !octInfo[2].aria.includes('法定节假日') && !octInfo[2].aria.includes('调休上班') &&
        octInfo[3] && octInfo[3].href === '#kl-calendar-workday' && octInfo[3].aria.includes('调休上班') &&
        octInfo[4] && octInfo[4].href === null,
      '2026 National Day holiday (10/1, 10/7), make-up workday (10/10 班) and ordinary days render correct badges and aria-labels',
      JSON.stringify(octInfo),
    )
    await screenshotRegion('.mini-calendar', 'mini-calendar-oct2026-holidays')

    // 2027 Spring Festival + make-up workday via panel navigation.
    await navigateMiniMonth(2027, 2, 'Holiday Feb 2027')
    const feb2027 = await evaluate(`(() => {
      const root = document.querySelector('.mini-calendar');
      const read = day => {
        const btn = root.querySelector('.mini-day[data-day="' + day + '"]');
        if (!btn) return null;
        const icon = btn.querySelector('svg.mini-holiday use');
        return { day, href: icon ? icon.getAttribute('href') : null, aria: btn.getAttribute('aria-label') };
      };
      return [read('2027-02-05'), read('2027-02-14')];
    })()`)
    record(
      feb2027[0] && feb2027[0].href === '#kl-calendar-holiday' && feb2027[0].aria.includes('法定节假日') &&
        feb2027[1] && feb2027[1].href === '#kl-calendar-workday' && feb2027[1].aria.includes('调休上班'),
      '2027 official Spring Festival (02-05 休) and make-up workday (02-14 班) show correct badges',
      JSON.stringify(feb2027),
    )

    // Out-of-table year (2028) must render zero holiday/workday badges on its own month days.
    await navigateMiniMonth(2028, 1, 'Out-of-table Jan 2028')
    const outInfo = await evaluate(`(() => {
      const root = document.querySelector('.mini-calendar');
      const inMonth = Array.from(root.querySelectorAll('.mini-day:not(.is-outside)'));
      return {
        badges: root.querySelectorAll('.mini-day:not(.is-outside) .mini-holiday').length,
        ariaBadges: inMonth.filter(b => (b.getAttribute('aria-label') || '').includes('法定节假日') || (b.getAttribute('aria-label') || '').includes('调休上班')).length,
        days: inMonth.length,
      };
    })()`)
    record(outInfo.badges === 0 && outInfo.ariaBadges === 0 && outInfo.days === 31,
      'Months outside official holiday table (2028-01) render no holiday badges or holiday aria labels',
      JSON.stringify(outInfo),
    )

    // Escape in open month panel closes panel and restores focus to title.
    await miniClick('.month-nav-title', 'Open mini panel to test Escape close')
    await miniUntil("!root.querySelector('.month-nav-panel').hidden", 'Mini panel open for Escape test')
    await delay(100)
    await dispatchKey('Escape', 'Escape', 27)
    await delay(150)
    record(
      await evaluate("(() => { const r = document.querySelector('.mini-calendar'); return r.querySelector('.month-nav-panel').hidden && document.activeElement === r.querySelector('.month-nav-title'); })()"),
      'Escape on 12-month panel closes it and restores focus to month title button',
    )

    // Collapse back to 7-cell week strip and leave UI in clean default state.
    await miniClick('.mini-handle', 'Collapse mini calendar back to week strip at end')
    await delay(100)
    record(await evaluate("(() => { const r = document.querySelector('.mini-calendar'); return r.querySelectorAll('.mini-day').length === 7 && r.querySelector('.mini-handle').getAttribute('aria-expanded') === 'false'; })()"),
      'Mini calendar collapses back to exactly 7 day cells after holiday checks')
    await clickByText('#sidebar .nav-item', '所有', 'Final cleanup: navigate to 所有 before aggregate checks')
    await until('Final cleanup: 所有 view active', "document.querySelector('#view-name') && document.querySelector('#view-name').textContent === '所有'")
    await delay(200)

    // ------------------------------------------------------------------
    // 8. CalendarSidebar filters, FilterDialog normal/advanced persistence,
    //    SearchPalette saved filters, sidebar pin and list duplicate modes.
    // ------------------------------------------------------------------
    const apiRequest = async (method, path, body) => {
      const res = await fetch(server.origin + '/api/v1/' + path, {
        method,
        headers: { Authorization: 'Bearer ' + FIXED_TOKEN, ...(body !== undefined ? { 'Content-Type': 'application/json' } : {}) },
        body: body !== undefined ? JSON.stringify(body) : undefined,
      })
      return res.json()
    }
    const overdueSeedTitle = '门禁-过期样本'
    const noteSeedTitle = '门禁-笔记样本'
    const overdueSeedDay = shiftDayIso(baseToday, -2)
    const overdueSeed = await apiRequest('POST', 'tasks', { title: overdueSeedTitle, listId: 'inbox', allDayDate: overdueSeedDay })
    const noteSeed = await apiRequest('POST', 'tasks', { title: noteSeedTitle, listId: 'life', allDayDate: baseToday })
    const noteSeedId = noteSeed.task && noteSeed.task.id
    const noteConverted = noteSeedId
      ? await apiRequest('POST', `tasks/${encodeURIComponent(noteSeedId)}/convert`, { revision: noteSeed.task.revision, kind: 'note' })
      : {}
    record(
      !!overdueSeed.task && overdueSeed.task.allDayDate === overdueSeedDay &&
        !!noteConverted.task && noteConverted.task.kind === 'note' &&
        noteConverted.task.allDayDate === baseToday && noteConverted.task.effectiveDate === baseToday &&
        noteConverted.task.recurrence === 'none' && Array.isArray(noteConverted.task.reminders) && noteConverted.task.reminders.length === 0,
      'Synthetic seed creates overdue task and dated note for calendar filters',
      JSON.stringify({ overdue: overdueSeed.task && overdueSeed.task.id, note: noteConverted.task && { kind: noteConverted.task.kind, date: noteConverted.task.allDayDate, effective: noteConverted.task.effectiveDate } }),
    )
    const getBeforeSeedRefresh = server.apiLog.filter(e => e.method === 'GET' && e.path === '/api/v1/tasks').length
    await realClick(`document.querySelector('.task-header summary[aria-label="清单选项"]')`, 'Open list options to refresh seeded filter data')
    await until('Seed refresh control finishes any in-flight snapshot load', `Array.from(document.querySelectorAll('.task-header details.menu[open] .popup button')).some(b => (b.textContent || '').includes('刷新') && !b.disabled)`)
    await clickByText('.task-header details.menu[open] .popup button', '刷新', 'Refresh snapshot after filter seed tasks')
    await pollNode(() => server.apiLog.filter(e => e.method === 'GET' && e.path === '/api/v1/tasks').length > getBeforeSeedRefresh, 5000)
    await until('Seeded overdue task appears after snapshot refresh', `Array.from(document.querySelectorAll('.task-row')).some(r => (r.textContent || '').indexOf(${JSON.stringify(overdueSeedTitle)}) !== -1)`)
    await delay(120)

    await realClick(`document.querySelector('nav.rail button[aria-label="日历"]')`, 'Section 8 open month view with CalendarSidebar')
    await until('Month view renders CalendarSidebar with mini calendar', `!!document.querySelector('.month-view') && !!document.querySelector('#sidebar.calendar-sidebar') && !!document.querySelector('.calendar-sidebar .mini-calendar') && document.querySelectorAll('.calendar-sidebar .mini-calendar .mini-day').length >= 7`)
    if ((await evaluate(`document.querySelector('.calendar-sidebar .mini-calendar .mini-handle').getAttribute('aria-expanded')`)) !== 'true') {
      await realClick(`document.querySelector('.calendar-sidebar .mini-calendar .mini-handle')`, 'Expand CalendarSidebar mini calendar for filter screenshots')
      await until('CalendarSidebar mini calendar expanded with month grid', `document.querySelector('.calendar-sidebar .mini-calendar.is-expanded') && document.querySelectorAll('.calendar-sidebar .mini-calendar .mini-day').length === 42`)
    }
    const visibleCalendarTasks = () => server.state.tasks.filter(task => {
      const list = server.state.lists.find(l => l.id === task.listId)
      if (!list || list.archived || task.deleted) return false
      if (task.kind === 'note') return true
      return task.status !== 'abandoned' && !task.completed
    })
    const expectedListCounts = {}
    for (const list of server.state.lists.filter(l => !l.archived)) {
      expectedListCounts[list.name] = visibleCalendarTasks().filter(task => task.listId === list.id).length
    }
    const expectedTagCounts = {}
    for (const task of visibleCalendarTasks()) for (const tag of task.tags || []) expectedTagCounts[tag] = (expectedTagCounts[tag] || 0) + 1
    const calendarSidebarInfo = await evaluate(`(() => {
      const sb = document.querySelector('#sidebar.calendar-sidebar');
      if (!sb) return null;
      const listSection = sb.querySelector('section[aria-labelledby="calendar-lists-heading"]');
      const tagSection = sb.querySelector('section[aria-labelledby="calendar-tags-heading"]');
      const filterSection = sb.querySelector('section[aria-labelledby="calendar-filters-heading"]');
      const readChoices = section => Array.from(section.querySelectorAll('label.calendar-choice')).map(label => ({
        name: ((label.querySelector('span') || {}).textContent || '').trim(),
        count: Number(((label.querySelector('small') || {}).textContent || '').trim()),
        checked: !!(label.querySelector('input') || {}).checked,
      }));
      return {
        headings: Array.from(sb.querySelectorAll('.calendar-filter-section h2')).map(h => (h.textContent || '').trim()),
        listRows: readChoices(listSection),
        tagRows: readChoices(tagSection),
        filterRows: Array.from(filterSection.querySelectorAll('button.calendar-filter-row')).map(button => ({
          name: ((button.querySelector('span') || {}).textContent || '').trim(),
          count: Number(((button.querySelector('small') || {}).textContent || '').trim()),
          pressed: button.getAttribute('aria-pressed'),
        })),
        hasNewFilter: !!filterSection.querySelector('button[aria-label="新建过滤器"]'),
        hasMiniHandle: !!sb.querySelector('.mini-calendar .mini-handle'),
        miniDays: sb.querySelectorAll('.mini-calendar .mini-day').length,
      };
    })()`)
    const expectedListCountsJson = JSON.stringify(expectedListCounts)
    void expectedListCountsJson
    const listCountsOk = calendarSidebarInfo && calendarSidebarInfo.listRows.every(row =>
      Object.prototype.hasOwnProperty.call(expectedListCounts, row.name) && row.count === expectedListCounts[row.name])
    const tagCountCheckOk = calendarSidebarInfo && ('门禁甲' in expectedTagCounts) && ('门禁跨日' in expectedTagCounts) &&
      calendarSidebarInfo.tagRows.some(row => row.name === '#门禁甲' && row.count === expectedTagCounts['门禁甲']) &&
      calendarSidebarInfo.tagRows.some(row => row.name === '#门禁跨日' && row.count === expectedTagCounts['门禁跨日'])
    const builtinRows = calendarSidebarInfo ? calendarSidebarInfo.filterRows : []
    record(
      !!calendarSidebarInfo && calendarSidebarInfo.hasNewFilter && calendarSidebarInfo.hasMiniHandle && calendarSidebarInfo.miniDays >= 7 &&
        JSON.stringify(calendarSidebarInfo.headings) === JSON.stringify(['清单', '标签', '过滤器']) &&
        listCountsOk && tagCountCheckOk &&
        ['全部', '所有笔记', '已过期'].every(name => builtinRows.some(row => row.name === name)) &&
        builtinRows.find(row => row.name === '所有笔记').count === 1 &&
        builtinRows.find(row => row.name === '已过期').count === 1 &&
        builtinRows.find(row => row.name === '全部').count === visibleCalendarTasks().length,
      'CalendarSidebar renders mini calendar, list/tag multi-select counts and builtin filter counts',
      JSON.stringify({ ...calendarSidebarInfo, expectedListCountsJson }),
    )

    const calendarListCheckbox = name => `Array.from(document.querySelectorAll('#sidebar.calendar-sidebar section[aria-labelledby="calendar-lists-heading"] label.calendar-choice')).find(l => ((l.querySelector('span') || {}).textContent || '').trim() === ${JSON.stringify(name)}).querySelector('input')`
    const calendarTagCheckbox = name => `Array.from(document.querySelectorAll('#sidebar.calendar-sidebar section[aria-labelledby="calendar-tags-heading"] label.calendar-choice')).find(l => ((l.querySelector('span') || {}).textContent || '').trim() === ${JSON.stringify(name)}).querySelector('input')`
    const calendarFilterRowExpr = name => `Array.from(document.querySelectorAll('#sidebar.calendar-sidebar section[aria-labelledby="calendar-filters-heading"] button.calendar-filter-row')).find(b => ((b.querySelector('span') || {}).textContent || '').trim() === ${JSON.stringify(name)})`
    const monthEntryTitles = () => evaluate(`Array.from(document.querySelectorAll('.month-view .entry')).map(e => (e.textContent || '').trim())`)
    const titlesForList = id => server.state.tasks.filter(task => task.listId === id && !task.deleted).map(task => task.title)
    const lifeTitles = titlesForList('life')
    const workTitles = titlesForList('work')
    await realClick(calendarListCheckbox('门禁生活清单'), 'Select 门禁生活清单 in calendar sidebar')
    await until('Calendar list filter narrows month entries to life list', `(() => {
      const titles = Array.from(document.querySelectorAll('.month-view .entry')).map(e => e.textContent || '');
      const allowed = ${JSON.stringify(lifeTitles)};
      return titles.length > 0 && titles.some(t => t.indexOf('门禁-跨日定时任务') !== -1) &&
        titles.every(t => allowed.some(title => t.indexOf(title) !== -1));
    })()`)
    const lifeFilterTitles = await monthEntryTitles()
    record(lifeFilterTitles.length > 0 && lifeFilterTitles.some(t => t.includes('门禁-跨日定时任务')) &&
      lifeFilterTitles.every(t => lifeTitles.some(title => t.includes(title))),
      'Calendar list checkbox filters month entries to that list', JSON.stringify(lifeFilterTitles))
    await realClick(calendarListCheckbox('门禁工作清单'), 'Multi-select 门禁工作清单 in calendar sidebar')
    await until('Calendar list multi-select combines life and work entries', `(() => {
      const titles = Array.from(document.querySelectorAll('.month-view .entry')).map(e => e.textContent || '');
      const allowed = ${JSON.stringify([...lifeTitles, ...workTitles])};
      return titles.some(t => t.indexOf('门禁-alpha-计划') !== -1) && titles.some(t => t.indexOf('门禁-beta-纪要') !== -1) &&
        titles.some(t => t.indexOf('门禁-跨日定时任务') !== -1) &&
        titles.every(t => allowed.some(title => t.indexOf(title) !== -1));
    })()`)
    const multiListChecked = await evaluate(`(() => ({
      life: ${calendarListCheckbox('门禁生活清单')}.checked,
      work: ${calendarListCheckbox('门禁工作清单')}.checked,
    }))()`)
    record(multiListChecked.life && multiListChecked.work, 'Calendar list filter supports multi-select checkboxes', JSON.stringify(multiListChecked))
    await realClick(`document.querySelector('#sidebar.calendar-sidebar section[aria-labelledby="calendar-lists-heading"] .text-action')`, 'Clear calendar list filters via 全部')
    await until('Calendar list filters clear and all entries return', `(() => {
      const titles = Array.from(document.querySelectorAll('.month-view .entry')).map(e => e.textContent || '');
      return titles.some(t => t.indexOf('门禁-alpha-计划') !== -1) && titles.some(t => t.indexOf('门禁-过期样本') !== -1) &&
        !${calendarListCheckbox('门禁生活清单')}.checked && !${calendarListCheckbox('门禁工作清单')}.checked;
    })()`)
    record(true, 'Calendar list filter 全部 clears selections')

    await realClick(calendarTagCheckbox('#门禁甲'), 'Select #门禁甲 in calendar sidebar')
    await until('Calendar tag filter narrows month entries to tagged task', `(() => {
      const titles = Array.from(document.querySelectorAll('.month-view .entry')).map(e => e.textContent || '');
      return titles.length > 0 && titles.every(t => t.indexOf('门禁-alpha-计划') !== -1);
    })()`)
    await realClick(calendarTagCheckbox('#门禁跨日'), 'Multi-select #门禁跨日 in calendar sidebar')
    await until('Calendar tag multi-select combines both tagged tasks', `(() => {
      const titles = Array.from(document.querySelectorAll('.month-view .entry')).map(e => e.textContent || '');
      return titles.some(t => t.indexOf('门禁-alpha-计划') !== -1) && titles.some(t => t.indexOf('门禁-跨日定时任务') !== -1) &&
        titles.every(t => t.indexOf('门禁-alpha-计划') !== -1 || t.indexOf('门禁-跨日定时任务') !== -1);
    })()`)
    const multiTagChecked = await evaluate(`(() => ({
      first: ${calendarTagCheckbox('#门禁甲')}.checked,
      second: ${calendarTagCheckbox('#门禁跨日')}.checked,
    }))()`)
    record(multiTagChecked.first && multiTagChecked.second, 'Calendar tag filter supports multi-select checkboxes', JSON.stringify(multiTagChecked))
    await realClick(`document.querySelector('#sidebar.calendar-sidebar section[aria-labelledby="calendar-tags-heading"] .text-action')`, 'Clear calendar tag filters via 全部')
    await until('Calendar tag filters clear and all entries return', `(() => {
      const titles = Array.from(document.querySelectorAll('.month-view .entry')).map(e => e.textContent || '');
      return titles.some(t => t.indexOf('门禁-alpha-计划') !== -1) && titles.some(t => t.indexOf('门禁-过期样本') !== -1) &&
        !${calendarTagCheckbox('#门禁甲')}.checked && !${calendarTagCheckbox('#门禁跨日')}.checked;
    })()`)
    record(true, 'Calendar tag filter 全部 clears selections')

    await realClick(calendarFilterRowExpr('所有笔记'), 'Apply builtin 所有笔记 calendar filter')
    await until('Builtin 所有笔记 shows only dated note entry', `(() => {
      const titles = Array.from(document.querySelectorAll('.month-view .entry')).map(e => e.textContent || '');
      return titles.length > 0 && titles.every(t => t.indexOf('门禁-笔记样本') !== -1) &&
        ${calendarFilterRowExpr('所有笔记')}.getAttribute('aria-pressed') === 'true';
    })()`)
    const noteFilterInfo = await evaluate(`(() => ({
      titles: Array.from(document.querySelectorAll('.month-view .entry')).map(e => (e.textContent || '').trim()),
      pressed: ${calendarFilterRowExpr('所有笔记')}.getAttribute('aria-pressed'),
      count: ((${calendarFilterRowExpr('所有笔记')}.querySelector('small') || {}).textContent || '').trim(),
    }))()`)
    record(noteFilterInfo.titles.some(t => t.includes('门禁-笔记样本')) && noteFilterInfo.pressed === 'true' && noteFilterInfo.count === '1',
      'Builtin 所有笔记 filter shows the dated note and count', JSON.stringify(noteFilterInfo))
    await realClick(calendarFilterRowExpr('已过期'), 'Apply builtin 已过期 calendar filter')
    await until('Builtin 已过期 shows only overdue task entry', `(() => {
      const titles = Array.from(document.querySelectorAll('.month-view .entry')).map(e => e.textContent || '');
      return titles.length > 0 && titles.every(t => t.indexOf('门禁-过期样本') !== -1) &&
        ${calendarFilterRowExpr('已过期')}.getAttribute('aria-pressed') === 'true' &&
        ${calendarFilterRowExpr('所有笔记')}.getAttribute('aria-pressed') === 'false';
    })()`)
    const overdueFilterInfo = await evaluate(`(() => ({
      titles: Array.from(document.querySelectorAll('.month-view .entry')).map(e => (e.textContent || '').trim()),
      pressed: ${calendarFilterRowExpr('已过期')}.getAttribute('aria-pressed'),
      count: ((${calendarFilterRowExpr('已过期')}.querySelector('small') || {}).textContent || '').trim(),
    }))()`)
    record(overdueFilterInfo.titles.some(t => t.includes('门禁-过期样本')) && overdueFilterInfo.pressed === 'true' && overdueFilterInfo.count === '1',
      'Builtin 已过期 filter shows due-past task and count', JSON.stringify(overdueFilterInfo))
    await realClick(calendarFilterRowExpr('全部'), 'Clear builtin calendar filter via 全部')
    await until('Calendar filter 全部 restores full entries', `(() => {
      const titles = Array.from(document.querySelectorAll('.month-view .entry')).map(e => e.textContent || '');
      return titles.some(t => t.indexOf('门禁-alpha-计划') !== -1) && titles.some(t => t.indexOf('门禁-过期样本') !== -1) &&
        ${calendarFilterRowExpr('全部')}.getAttribute('aria-pressed') === 'true';
    })()`)
    record(true, 'Calendar builtin filter 全部 clears selection')
    await screenshotCalendarWithSidebar('calendar-sidebar-filters', 8)

    // Normal saved filter via FilterDialog.
    await realClick(`document.querySelector('#sidebar.calendar-sidebar button[aria-label="新建过滤器"]')`, 'Open FilterDialog for normal filter')
    await until('FilterDialog opens for normal filter', `!!document.querySelector('dialog.filter-dialog[open]') && document.querySelector('dialog.filter-dialog[open] #filter-dialog-title').textContent.trim() === '新建过滤器'`)
    await typeRealText(`document.querySelector('dialog.filter-dialog[open] input[aria-label="过滤器名称"]')`, '门禁-普通工作过滤', 'Type normal filter name')
    const setFilterMulti = async (ariaLabel, values, label) => {
      const result = await evaluate(`(() => {
        const el = document.querySelector('dialog.filter-dialog[open] select[aria-label=${JSON.stringify(ariaLabel)}]');
        if (!el) return 'missing';
        for (const option of Array.from(el.options)) option.selected = ${JSON.stringify(values)}.includes(option.value);
        el.dispatchEvent(new Event('change', { bubbles: true }));
        return Array.from(el.selectedOptions).map(option => option.value);
      })()`)
      record(JSON.stringify(result) === JSON.stringify(values), label, JSON.stringify(result))
    }
    await setFilterMulti('过滤器清单', ['work'], 'Select 门禁工作清单 in normal FilterDialog')
    await until('Normal filter preview shows 2 work tasks', `(() => {
      const dlg = document.querySelector('dialog.filter-dialog[open]');
      const heading = dlg && dlg.querySelector('.filter-preview h3 small');
      const rows = Array.from((dlg && dlg.querySelectorAll('.filter-preview li')) || []).map(li => li.textContent || '');
      return !!heading && heading.textContent.trim() === '2 项' &&
        rows.some(r => r.indexOf('门禁-alpha-计划') !== -1) && rows.some(r => r.indexOf('门禁-beta-纪要') !== -1);
    })()`)
    record(true, 'Normal FilterDialog live preview shows 2 matching work tasks')
    await screenshotRegion('dialog.filter-dialog[open]', 'filter-dialog-normal', 10)
    await realClick(`document.querySelector('dialog.filter-dialog[open] footer button.primary')`, 'Save normal filter')
    await until('Normal FilterDialog closes after save', `!document.querySelector('dialog.filter-dialog[open]')`)
    const normalFilter = await pollNode(() => server.state.filters.find(filter => filter.name === '门禁-普通工作过滤'), 5000)
    await delay(150)
    const normalFilterPost = server.apiLog.slice().reverse().find(e => e.method === 'POST' && e.path === '/api/v1/filters' && e.body && e.body.name === '门禁-普通工作过滤')
    const normalSpec = normalFilter ? normalFilter.spec : null
    record(
      !!normalFilter && !!normalFilterPost && normalSpec && normalSpec.mode === 'normal' &&
        JSON.stringify(normalSpec.listIds) === JSON.stringify(['work']) &&
        normalFilterPost.body.spec && normalFilterPost.body.spec.mode === 'normal' &&
        JSON.stringify(normalFilterPost.body.spec.listIds) === JSON.stringify(['work']),
      'Saving normal filter POSTs validated normal spec',
      JSON.stringify(normalFilterPost && normalFilterPost.body),
    )
    await until('Normal saved filter row appears in CalendarSidebar with count 2', `(() => {
      const row = ${calendarFilterRowExpr('门禁-普通工作过滤')};
      return !!row && ((row.querySelector('small') || {}).textContent || '').trim() === '2';
    })()`)
    await realClick(calendarFilterRowExpr('门禁-普通工作过滤'), 'Apply saved normal calendar filter')
    await until('Saved normal filter restricts month entries to work list', `(() => {
      const titles = Array.from(document.querySelectorAll('.month-view .entry')).map(e => e.textContent || '');
      return titles.length > 0 && titles.every(t => t.indexOf('门禁-alpha-计划') !== -1 || t.indexOf('门禁-beta-纪要') !== -1) &&
        titles.some(t => t.indexOf('门禁-alpha-计划') !== -1) && titles.some(t => t.indexOf('门禁-beta-纪要') !== -1) &&
        ${calendarFilterRowExpr('门禁-普通工作过滤')}.getAttribute('aria-pressed') === 'true';
    })()`)
    record(true, 'Saved normal filter applies to month view with active state')
    await realClick(`document.querySelector('#sidebar.calendar-sidebar button[aria-label="编辑过滤器：门禁-普通工作过滤"]')`, 'Reopen saved normal filter for editing')
    await until('Edit normal FilterDialog opens with persisted values', `(() => {
      const dlg = document.querySelector('dialog.filter-dialog[open]');
      if (!dlg || dlg.querySelector('#filter-dialog-title').textContent.trim() !== '编辑过滤器') return false;
      const name = dlg.querySelector('input[aria-label="过滤器名称"]');
      const list = dlg.querySelector('select[aria-label="过滤器清单"]');
      const tab = Array.from(dlg.querySelectorAll('.filter-mode-tabs button')).find(b => b.textContent.trim() === '普通过滤器');
      return !!name && name.value === '门禁-普通工作过滤' && !!list &&
        JSON.stringify(Array.from(list.selectedOptions).map(o => o.value)) === JSON.stringify(['work']) &&
        !!tab && tab.getAttribute('aria-selected') === 'true';
    })()`)
    record(true, 'Normal filter reopens with persisted name/list selection')
    await realClick(`document.querySelector('dialog.filter-dialog[open] footer button.plain')`, 'Close normal filter edit dialog')
    await until('Normal filter edit dialog closes', `!document.querySelector('dialog.filter-dialog[open]')`)

    // Advanced AND/OR saved filter via FilterDialog.
    await realClick(`document.querySelector('#sidebar.calendar-sidebar button[aria-label="新建过滤器"]')`, 'Open FilterDialog for advanced filter')
    await until('FilterDialog opens for advanced filter', `!!document.querySelector('dialog.filter-dialog[open]') && document.querySelector('dialog.filter-dialog[open] #filter-dialog-title').textContent.trim() === '新建过滤器'`)
    await typeRealText(`document.querySelector('dialog.filter-dialog[open] input[aria-label="过滤器名称"]')`, '门禁-高级组合过滤', 'Type advanced filter name')
    await realClick(`Array.from(document.querySelectorAll('dialog.filter-dialog[open] .filter-mode-tabs button')).find(b => (b.textContent || '').trim() === '高级过滤器')`, 'Switch FilterDialog to 高级过滤器')
    await until('Advanced FilterDialog root group renders', `!!document.querySelector('dialog.filter-dialog[open] .filter-group:not(.nested)')`)
    const filterCondSelector = (scope, index) => `Array.from(document.querySelectorAll('dialog.filter-dialog[open] ${scope} .filter-condition'))[${index}]`
    const changeConditionField = async (scope, index, field, label) => {
      const value = await evaluate(`(() => {
        const cond = ${filterCondSelector(scope, index)};
        if (!cond) return 'missing';
        const select = cond.querySelector('select[aria-label="条件字段"]');
        if (!select) return 'no-select';
        select.value = ${JSON.stringify(field)};
        select.dispatchEvent(new Event('change', { bubbles: true }));
        return select.value;
      })()`)
      await delay(100)
      record(value === field, label, String(value))
    }
    const setConditionValueControl = async (scope, index, ariaLabel, value, label) => {
      const result = await evaluate(`(() => {
        const cond = ${filterCondSelector(scope, index)};
        if (!cond) return 'missing';
        const control = Array.from(cond.querySelectorAll('select,input')).find(el => el.getAttribute('aria-label') === ${JSON.stringify(ariaLabel)});
        if (!control) return 'missing-control';
        control.value = ${JSON.stringify(value)};
        control.dispatchEvent(new Event(control.tagName === 'SELECT' ? 'change' : 'input', { bubbles: true }));
        return control.value;
      })()`)
      await delay(100)
      record(result === value, label, String(result))
    }
    await realClick(`Array.from(document.querySelectorAll('dialog.filter-dialog[open] .filter-group:not(.nested) > .filter-group-head button')).find(b => (b.textContent || '').trim() === '+ 条件')`, 'Add root advanced condition')
    await until('Root advanced condition renders', `document.querySelectorAll('dialog.filter-dialog[open] .filter-group:not(.nested) > .filter-condition').length === 1`)
    await changeConditionField('.filter-group:not(.nested)', 0, 'kind', 'Root condition field = 类型')
    await until('Root condition value is task kind', `(() => { const cond = ${filterCondSelector('.filter-group:not(.nested)', 0)}; const el = cond && Array.from(cond.querySelectorAll('select')).find(x => x.getAttribute('aria-label') === '类型条件值'); return !!el && el.value === 'task'; })()`)
    await realClick(`Array.from(document.querySelectorAll('dialog.filter-dialog[open] .filter-group:not(.nested) > .filter-group-head button')).find(b => (b.textContent || '').trim() === '+ 子组')`, 'Add nested advanced condition group')
    await until('Nested advanced group renders', `!!document.querySelector('dialog.filter-dialog[open] .filter-group.nested')`)
    await selectByValue('dialog.filter-dialog[open] .filter-group.nested > .filter-group-head select[aria-label="条件组合"]', 'or', 'Set nested group operator to OR')
    await realClick(`Array.from(document.querySelectorAll('dialog.filter-dialog[open] .filter-group.nested > .filter-group-head button')).find(b => (b.textContent || '').trim() === '+ 条件')`, 'Add first nested OR condition')
    await until('Nested first condition renders', `document.querySelectorAll('dialog.filter-dialog[open] .filter-group.nested .filter-condition').length === 1`)
    await changeConditionField('.filter-group.nested', 0, 'list', 'Nested condition 1 field = 清单')
    await until('Nested list condition value control appears', `!!(${filterCondSelector('.filter-group.nested', 0)} && ${filterCondSelector('.filter-group.nested', 0)}.querySelector('select[aria-label="清单条件值"]'))`)
    await setConditionValueControl('.filter-group.nested', 0, '清单条件值', 'work', 'Nested condition 1 list = 门禁工作清单')
    await realClick(`Array.from(document.querySelectorAll('dialog.filter-dialog[open] .filter-group.nested > .filter-group-head button')).find(b => (b.textContent || '').trim() === '+ 条件')`, 'Add second nested OR condition')
    await until('Nested second condition renders', `document.querySelectorAll('dialog.filter-dialog[open] .filter-group.nested .filter-condition').length === 2`)
    await changeConditionField('.filter-group.nested', 1, 'tag', 'Nested condition 2 field = 标签')
    await until('Nested tag condition value control appears', `!!(${filterCondSelector('.filter-group.nested', 1)} && ${filterCondSelector('.filter-group.nested', 1)}.querySelector('select[aria-label="标签条件值"]'))`)
    await setConditionValueControl('.filter-group.nested', 1, '标签条件值', '门禁跨日', 'Nested condition 2 tag = 门禁跨日')
    await until('Advanced filter preview shows 3 tasks', `(() => {
      const dlg = document.querySelector('dialog.filter-dialog[open]');
      const heading = dlg && dlg.querySelector('.filter-preview h3 small');
      const rows = Array.from((dlg && dlg.querySelectorAll('.filter-preview li')) || []).map(li => li.textContent || '');
      return !!heading && heading.textContent.trim() === '3 项' &&
        rows.some(r => r.indexOf('门禁-alpha-计划') !== -1) && rows.some(r => r.indexOf('门禁-beta-纪要') !== -1) &&
        rows.some(r => r.indexOf('门禁-跨日定时任务') !== -1);
    })()`)
    record(true, 'Advanced AND/OR FilterDialog live preview shows 3 matching tasks')
    await screenshotRegion('dialog.filter-dialog[open]', 'filter-dialog-advanced', 10)
    await realClick(`document.querySelector('dialog.filter-dialog[open] footer button.primary')`, 'Save advanced filter')
    await until('Advanced FilterDialog closes after save', `!document.querySelector('dialog.filter-dialog[open]')`)
    const advancedFilter = await pollNode(() => server.state.filters.find(filter => filter.name === '门禁-高级组合过滤'), 5000)
    await delay(150)
    const advancedFilterPost = server.apiLog.slice().reverse().find(e => e.method === 'POST' && e.path === '/api/v1/filters' && e.body && e.body.name === '门禁-高级组合过滤')
    const advancedSpec = advancedFilter && advancedFilter.spec
    const nestedGroup = advancedSpec && advancedSpec.root && advancedSpec.root.children && advancedSpec.root.children.find(child => child && child.op)
    const rootKindCondition = advancedSpec && advancedSpec.root && advancedSpec.root.children && advancedSpec.root.children.find(child => child && child.field === 'kind')
    const nestedListCondition = nestedGroup && nestedGroup.children.find(child => child && child.field === 'list')
    const nestedTagCondition = nestedGroup && nestedGroup.children.find(child => child && child.field === 'tag')
    record(
      !!advancedFilter && !!advancedFilterPost && !!advancedSpec && advancedSpec.mode === 'advanced' &&
        advancedSpec.root.op === 'and' && advancedSpec.root.children.length === 2 &&
        !!rootKindCondition && rootKindCondition.operator === 'equals' && rootKindCondition.value === 'task' &&
        !!nestedGroup && nestedGroup.op === 'or' && nestedGroup.children.length === 2 &&
        !!nestedListCondition && nestedListCondition.operator === 'equals' && nestedListCondition.value === 'work' &&
        !!nestedTagCondition && nestedTagCondition.operator === 'equals' && nestedTagCondition.value === '门禁跨日' &&
        !!advancedFilterPost.body.spec && advancedFilterPost.body.spec.mode === 'advanced' &&
        advancedFilterPost.body.spec.root.op === 'and',
      'Saving advanced filter POSTs nested AND/OR spec',
      JSON.stringify(advancedFilterPost && advancedFilterPost.body),
    )
    await until('Advanced saved filter row appears in CalendarSidebar with count 3', `(() => {
      const row = ${calendarFilterRowExpr('门禁-高级组合过滤')};
      return !!row && ((row.querySelector('small') || {}).textContent || '').trim() === '3';
    })()`)
    await realClick(calendarFilterRowExpr('门禁-高级组合过滤'), 'Apply saved advanced calendar filter')
    await until('Saved advanced filter restricts month entries to matching tasks', `(() => {
      const titles = Array.from(document.querySelectorAll('.month-view .entry')).map(e => e.textContent || '');
      const allowed = ['门禁-alpha-计划', '门禁-beta-纪要', '门禁-跨日定时任务'];
      return titles.length > 0 && titles.every(t => allowed.some(title => t.indexOf(title) !== -1)) &&
        allowed.every(title => titles.some(t => t.indexOf(title) !== -1)) &&
        ${calendarFilterRowExpr('门禁-高级组合过滤')}.getAttribute('aria-pressed') === 'true';
    })()`)
    record(true, 'Saved advanced filter applies to month view with active state')
    await screenshotCalendarWithSidebar('calendar-sidebar-saved-filters', 8)

    const getBeforeCalendarRefresh = server.apiLog.filter(e => e.method === 'GET' && e.path === '/api/v1/tasks').length
    await realClick(`document.querySelector('.month-view .task-header summary[aria-label="日历选项"]')`, 'Open calendar options for snapshot refresh')
    await delay(150)
    await clickByText('.month-view .task-header details.menu[open] .popup button', '刷新', 'Refresh calendar snapshot from server')
    await pollNode(() => server.apiLog.filter(e => e.method === 'GET' && e.path === '/api/v1/tasks').length > getBeforeCalendarRefresh, 5000)
    await until('Refreshed snapshot still lists both saved filters with counts', `(() => {
      const normal = ${calendarFilterRowExpr('门禁-普通工作过滤')};
      const advanced = ${calendarFilterRowExpr('门禁-高级组合过滤')};
      return !!normal && !!advanced &&
        ((normal.querySelector('small') || {}).textContent || '').trim() === '2' &&
        ((advanced.querySelector('small') || {}).textContent || '').trim() === '3';
    })()`)
    record(server.state.filters.length === 2, 'Server snapshot refresh preserves both saved filters', `filters=${server.state.filters.map(f => f.name).join(',')}`)
    await realClick(`document.querySelector('#sidebar.calendar-sidebar button[aria-label="编辑过滤器：门禁-普通工作过滤"]')`, 'Reopen normal filter after server refresh')
    await until('Normal filter persists after server refresh', `(() => {
      const dlg = document.querySelector('dialog.filter-dialog[open]');
      if (!dlg) return false;
      const name = dlg.querySelector('input[aria-label="过滤器名称"]');
      const list = dlg.querySelector('select[aria-label="过滤器清单"]');
      return !!name && name.value === '门禁-普通工作过滤' && !!list &&
        JSON.stringify(Array.from(list.selectedOptions).map(o => o.value)) === JSON.stringify(['work']);
    })()`)
    record(true, 'Normal saved filter persists after server snapshot refresh')
    await realClick(`document.querySelector('dialog.filter-dialog[open] footer button.plain')`, 'Close normal filter after refresh check')
    await until('Normal filter edit closes after refresh check', `!document.querySelector('dialog.filter-dialog[open]')`)
    await realClick(`document.querySelector('#sidebar.calendar-sidebar button[aria-label="编辑过滤器：门禁-高级组合过滤"]')`, 'Reopen advanced filter after server refresh')
    await until('Advanced filter persists after server refresh', `(() => {
      const dlg = document.querySelector('dialog.filter-dialog[open]');
      if (!dlg) return false;
      const name = dlg.querySelector('input[aria-label="过滤器名称"]');
      const tab = Array.from(dlg.querySelectorAll('.filter-mode-tabs button')).find(b => b.textContent.trim() === '高级过滤器');
      const root = dlg.querySelector('.filter-group:not(.nested)');
      const nested = dlg.querySelector('.filter-group.nested');
      return !!name && name.value === '门禁-高级组合过滤' && !!tab && tab.getAttribute('aria-selected') === 'true' &&
        !!root && root.querySelector('select[aria-label="条件组合"]').value === 'and' &&
        !!nested && nested.querySelector('select[aria-label="条件组合"]').value === 'or' &&
        !!nested.querySelector('select[aria-label="清单条件值"]') && nested.querySelector('select[aria-label="清单条件值"]').value === 'work' &&
        !!nested.querySelector('select[aria-label="标签条件值"]') && nested.querySelector('select[aria-label="标签条件值"]').value === '门禁跨日';
    })()`)
    record(true, 'Advanced saved filter persists values after server snapshot refresh')
    await realClick(`document.querySelector('dialog.filter-dialog[open] footer button.plain')`, 'Close advanced filter after refresh check')
    await until('Advanced filter edit closes after refresh check', `!document.querySelector('dialog.filter-dialog[open]')`)

    // SearchPalette applies saved filters.
    await clickSelector('nav.rail button[aria-label="搜索"]', 'Open SearchPalette to apply saved filters')
    await until('SearchPalette open for saved filter tab', `!!document.querySelector('.search-palette input')`)
    await clickByText('.search-palette .search-tabs [role="tab"]', '过滤器', 'Open SearchPalette 过滤器 tab')
    await until('SearchPalette lists both saved filters', `document.querySelectorAll('.search-palette .saved-filter-item').length === 2`)
    const savedPaletteInfo = await evaluate(`Array.from(document.querySelectorAll('.search-palette .saved-filter-item')).map(item => ({
      name: ((item.querySelector('button span') || {}).textContent || '').trim(),
      mode: ((item.querySelector('small') || {}).textContent || '').trim(),
    }))`)
    record(savedPaletteInfo.some(row => row.name === '门禁-普通工作过滤' && row.mode === '普通') &&
      savedPaletteInfo.some(row => row.name === '门禁-高级组合过滤' && row.mode === '高级'),
      'SearchPalette 过滤器 tab lists saved normal and advanced filters', JSON.stringify(savedPaletteInfo))
    await realClick(`Array.from(document.querySelectorAll('.search-palette .saved-filter-item > button:first-child')).find(b => (b.textContent || '').indexOf('门禁-普通工作过滤') !== -1)`, 'Apply normal saved filter from SearchPalette')
    await until('SearchPalette normal filter shows 2 results', `(() => {
      const rows = Array.from(document.querySelectorAll('#palette-results [role="option"]')).map(o => o.textContent || '');
      return rows.length === 2 && rows.some(r => r.indexOf('门禁-alpha-计划') !== -1) && rows.some(r => r.indexOf('门禁-beta-纪要') !== -1);
    })()`)
    record(true, 'SearchPalette applies saved normal filter')
    await realClick(`Array.from(document.querySelectorAll('.search-palette .saved-filter-item > button:first-child')).find(b => (b.textContent || '').indexOf('门禁-高级组合过滤') !== -1)`, 'Apply advanced saved filter from SearchPalette')
    await until('SearchPalette advanced filter shows 3 results', `(() => {
      const rows = Array.from(document.querySelectorAll('#palette-results [role="option"]')).map(o => o.textContent || '');
      return rows.length === 3 && rows.some(r => r.indexOf('门禁-alpha-计划') !== -1) &&
        rows.some(r => r.indexOf('门禁-beta-纪要') !== -1) && rows.some(r => r.indexOf('门禁-跨日定时任务') !== -1);
    })()`)
    record(true, 'SearchPalette applies saved advanced filter')
    await dispatchKey('Escape', 'Escape', 27)
    await until('SearchPalette closes after saved filter checks', `!document.querySelector('.search-palette')`)

    // Sidebar list pin/unpin via context menu.
    await realClick(`document.querySelector('nav.rail button[aria-label="任务"]')`, 'Return to task view from calendar')
    await until('Task view with normal Sidebar restored', `!!document.getElementById('quick-add') && !document.querySelector('#sidebar.calendar-sidebar') && document.querySelector('#view-name').textContent.trim() === '所有'`)
    await delay(150)
    const listRowExpr = name => `Array.from(document.querySelectorAll('#sidebar button.nav-item')).find(b => ((b.querySelector('span') || {}).textContent || '').trim() === ${JSON.stringify(name)})`
    const listOrderTwo = () => evaluate(`Array.from(document.querySelectorAll('#sidebar button.nav-item')).map(b => ((b.querySelector('span') || {}).textContent || '').trim()).filter(name => ['门禁工作清单', '门禁生活清单'].includes(name))`)
    const orderBeforePin = await listOrderTwo()
    record(JSON.stringify(orderBeforePin) === JSON.stringify(['门禁工作清单', '门禁生活清单']),
      'Sidebar initial list order starts with work then life', JSON.stringify(orderBeforePin))
    const openSidebarListMenu = async (name, label) => {
      const dispatched = await evaluate(`(() => {
        const el = ${listRowExpr(name)};
        if (!el) return false;
        const r = el.getBoundingClientRect();
        el.dispatchEvent(new MouseEvent('contextmenu', { bubbles: true, cancelable: true, clientX: Math.round(r.left + 40), clientY: Math.round(r.top + r.height / 2), button: 2 }));
        return true;
      })()`)
      if (!dispatched) { record(false, label, 'sidebar row missing'); return }
      await until(`${label}: menu opens`, `!!document.querySelector('.context-surface[role="menu"]:not(.context-submenu)')`, 5000)
      await delay(100)
    }
    const prePinLifePatches = server.apiLog.filter(e => e.method === 'PATCH' && e.path === '/api/v1/lists/life').length
    await openSidebarListMenu('门禁生活清单', 'Open life list context menu')
    const pinMenuLabels = await evaluate(`Array.from(document.querySelectorAll('.context-surface[role="menu"]:not(.context-submenu) > .context-entry > button')).map(b => (b.textContent || '').trim())`)
    record(['编辑清单', '置顶清单', '复制清单', '归档清单', '删除清单'].every(label => pinMenuLabels.includes(label)),
      'Sidebar list context menu exposes pin and duplicate entries', JSON.stringify(pinMenuLabels))
    await clickByText('.context-surface[role="menu"]:not(.context-submenu) > .context-entry > button', '置顶清单', 'Pin life list from sidebar menu')
    await pollNode(() => server.state.lists.find(l => l.id === 'life').pinned === true, 5000)
    await delay(200)
    const lifePinPatch = server.apiLog.slice().reverse().find(e => e.method === 'PATCH' && e.path === '/api/v1/lists/life')
    const orderAfterPin = await listOrderTwo()
    record(
      server.apiLog.filter(e => e.method === 'PATCH' && e.path === '/api/v1/lists/life').length === prePinLifePatches + 1 &&
        !!lifePinPatch && JSON.stringify(Object.keys(lifePinPatch.body).sort()) === JSON.stringify(['pinned', 'revision']) &&
        lifePinPatch.body.pinned === true && server.state.lists.find(l => l.id === 'life').pinned === true &&
        JSON.stringify(orderAfterPin) === JSON.stringify(['门禁生活清单', '门禁工作清单']),
      'Sidebar 置顶清单 PATCHes pinned:true and moves list to top',
      JSON.stringify({ orderAfterPin, body: lifePinPatch && lifePinPatch.body }),
    )
    await openSidebarListMenu('门禁生活清单', 'Open pinned life list context menu')
    const unpinMenuHas = await evaluate(`Array.from(document.querySelectorAll('.context-surface[role="menu"]:not(.context-submenu) > .context-entry > button')).some(b => (b.textContent || '').trim() === '取消置顶')`)
    await clickByText('.context-surface[role="menu"]:not(.context-submenu) > .context-entry > button', '取消置顶', 'Unpin life list from sidebar menu')
    await pollNode(() => server.state.lists.find(l => l.id === 'life').pinned === false, 5000)
    await delay(200)
    const lifeUnpinPatch = server.apiLog.slice().reverse().find(e => e.method === 'PATCH' && e.path === '/api/v1/lists/life')
    const orderAfterUnpin = await listOrderTwo()
    record(
      unpinMenuHas && !!lifeUnpinPatch && lifeUnpinPatch.body.pinned === false &&
        server.state.lists.find(l => l.id === 'life').pinned === false &&
        JSON.stringify(orderAfterUnpin) === JSON.stringify(['门禁工作清单', '门禁生活清单']),
      'Sidebar 取消置顶 PATCHes pinned:false and restores list order',
      JSON.stringify({ orderAfterUnpin, body: lifeUnpinPatch && lifeUnpinPatch.body }),
    )

    // Create a dedicated source list with active/completed/note tasks for duplicate modes.
    await realClick(`document.querySelector('#sidebar button[aria-label="新建清单"]')`, 'Open 新建清单 for duplicate source')
    await until('New list dialog open for duplicate source', `!!document.querySelector('dialog[open] #list-title') && document.querySelector('dialog[open] #list-title').textContent.trim() === '新建清单'`)
    const sourceListDlg = `document.getElementById('list-title').closest('dialog')`
    await typeRealText(`${sourceListDlg}.querySelector('form input[type="text"]')`, '门禁复制源清单', 'Type duplicate source list name')
    await realClick(`${sourceListDlg}.querySelector('footer button.primary')`, 'Save duplicate source list')
    await until('Duplicate source list created and selected', `document.querySelector('#view-name') && document.querySelector('#view-name').textContent.trim() === '门禁复制源清单' && !${sourceListDlg}.open`)
    const sourceList = await pollNode(() => server.state.lists.find(list => list.name === '门禁复制源清单'), 5000)
    record(!!sourceList, 'Duplicate source list created via ListDialog', sourceList ? `id=${sourceList.id}` : 'missing')
    const quickAddSourceTask = async (title, label) => {
      await realClick(`document.getElementById('quick-add')`, `${label}: focus quick add`)
      await cdp.send('Input.insertText', { text: title })
      await pressEnterReal()
      const created = await pollNode(() => server.state.tasks.find(task => task.title === title), 8000)
      await delay(150)
      return created
    }
    const sourceActive = await quickAddSourceTask('门禁复制-未完成任务', 'Add active source task')
    const sourceCompleted = await quickAddSourceTask('门禁复制-完成任务', 'Add completed source task')
    await realClick(`document.querySelector('.task-row .check-button[aria-label="标为已完成：门禁复制-完成任务"]')`, 'Complete source task via checkbox')
    await pollNode(() => server.state.tasks.find(task => task.id === sourceCompleted.id).completed === true, 5000)
    const sourceNoteTask = await quickAddSourceTask('门禁复制-笔记任务', 'Add note-convert source task')
    await rightClickRow(sourceNoteTask.id, 'Open context menu on note source task')
    await clickContextItem('转换为笔记', 'Convert source task to note')
    await pollNode(() => server.state.tasks.find(task => task.id === sourceNoteTask.id).kind === 'note', 5000)
    await delay(180)
    const sourceTasksSnapshot = server.state.tasks.filter(task => task.listId === sourceList.id)
    record(
      !!sourceActive && !!sourceCompleted && sourceCompleted.completed === true &&
        !!sourceNoteTask && sourceNoteTask.kind === 'note' && sourceTasksSnapshot.length === 3,
      'Duplicate source list has active, completed and note tasks',
      JSON.stringify(sourceTasksSnapshot.map(task => ({ title: task.title, completed: task.completed, kind: task.kind }))),
    )
    const openDuplicateDialog = async (label) => {
      await openSidebarListMenu('门禁复制源清单', label)
      await clickByText('.context-surface[role="menu"]:not(.context-submenu) > .context-entry > button', '复制清单', `${label}: click 复制清单`)
      await until(`${label}: ListDuplicateDialog opens`, `!!document.querySelector('dialog.list-duplicate-dialog[open]')`)
    }
    await openDuplicateDialog('Open duplicate dialog for source')
    const duplicateDialogInfo = await evaluate(`(() => {
      const dlg = document.querySelector('dialog.list-duplicate-dialog[open]');
      if (!dlg) return null;
      return {
        title: ((dlg.querySelector('#duplicate-list-title') || {}).textContent || '').trim(),
        radios: Array.from(dlg.querySelectorAll('input[type="radio"]')).map(r => ({ value: r.value, checked: r.checked })),
        labels: Array.from(dlg.querySelectorAll('.duplicate-option > span')).map(span => (span.textContent || '').trim()),
      };
    })()`)
    record(
      !!duplicateDialogInfo && duplicateDialogInfo.title === '复制清单' &&
        JSON.stringify(duplicateDialogInfo.radios) === JSON.stringify([
          { value: 'active', checked: true }, { value: 'all-preserve', checked: false }, { value: 'all-reset', checked: false },
        ]) && duplicateDialogInfo.labels.length === 3 &&
        duplicateDialogInfo.labels.some(label => label.includes('只复制未完成任务')) &&
        duplicateDialogInfo.labels.some(label => label.includes('保留已完成状态')) &&
        duplicateDialogInfo.labels.some(label => label.includes('不保留已完成状态')),
      'ListDuplicateDialog exposes three radio modes with active default',
      JSON.stringify(duplicateDialogInfo),
    )
    const duplicateDialogGeometry = await evaluate(`(() => {
      const dlg = document.querySelector('dialog.list-duplicate-dialog[open]');
      if (!dlg) return null;
      const dr = dlg.getBoundingClientRect();
      const options = Array.from(dlg.querySelectorAll('.duplicate-option')).map(label => {
        const lr = label.getBoundingClientRect();
        const radio = label.querySelector('input[type="radio"]');
        const rr = radio.getBoundingClientRect();
        const span = label.querySelector('span');
        const sr = span.getBoundingClientRect();
        const csRadio = getComputedStyle(radio);
        const csSpan = getComputedStyle(span);
        return {
          optionWidth: lr.width, optionHeight: lr.height,
          radioWidth: rr.width, radioHeight: rr.height,
          radioCssWidth: csRadio.width, radioCssHeight: csRadio.height,
          radioLeft: rr.left, optionLeft: lr.left,
          spanWidth: sr.width, spanHeight: sr.height,
          spanWritingMode: csSpan.writingMode, spanDisplay: csSpan.display,
        };
      });
      return { dialogWidth: dr.width, dialogHeight: dr.height, dialogScrollHeight: dlg.scrollHeight,
        dialogClientHeight: dlg.clientHeight, viewportHeight: innerHeight, options };
    })()`)
    const duplicateRadioOk = duplicateDialogGeometry && duplicateDialogGeometry.options.length === 3 &&
      duplicateDialogGeometry.options.every(o =>
        o.radioWidth >= 12 && o.radioWidth <= 20 && o.radioHeight >= 12 && o.radioHeight <= 20 &&
        o.radioWidth < 24 && o.radioWidth < o.optionWidth * 0.15 &&
        o.radioLeft >= o.optionLeft - 1 && o.radioLeft < o.optionLeft + 30 &&
        o.spanWidth > 220 && o.spanHeight >= 30 && o.spanHeight <= 70 &&
        (o.spanWritingMode === 'horizontal-tb' || !o.spanWritingMode) &&
        o.optionHeight >= 36 && o.optionHeight <= 100)
    const duplicateDialogHeightOk = duplicateDialogGeometry &&
      duplicateDialogGeometry.dialogWidth >= 400 && duplicateDialogGeometry.dialogWidth <= 480 &&
      duplicateDialogGeometry.dialogHeight >= 180 &&
      duplicateDialogGeometry.dialogHeight <= Math.min(520, duplicateDialogGeometry.viewportHeight - 40) &&
      duplicateDialogGeometry.dialogScrollHeight <= duplicateDialogGeometry.dialogClientHeight + 2
    record(duplicateRadioOk && duplicateDialogHeightOk,
      'ListDuplicateDialog radios are compact (~16px, not full width), text is horizontal, cards and dialog fit height',
      JSON.stringify(duplicateDialogGeometry))
    await screenshotRegion('dialog.list-duplicate-dialog[open]', 'list-duplicate-dialog', 10)
    const duplicateSourceWithMode = async (mode, label) => {
      const isOpen = await evaluate(`!!document.querySelector('dialog.list-duplicate-dialog[open]')`)
      if (!isOpen) await openDuplicateDialog(label)
      const selected = await evaluate(`(() => { const radio = document.querySelector('dialog.list-duplicate-dialog[open] input[type="radio"][value=${JSON.stringify(mode)}]'); return radio ? radio.checked : null; })()`)
      if (selected !== true) {
        await realClick(`Array.from(document.querySelectorAll('dialog.list-duplicate-dialog[open] .duplicate-option')).find(label => label.querySelector('input[value=${JSON.stringify(mode)}]'))`, `${label}: select ${mode} radio`)
        await until(`${label}: ${mode} radio checked`, `document.querySelector('dialog.list-duplicate-dialog[open] input[type="radio"][value=${JSON.stringify(mode)}]').checked === true`)
      }
      const beforeIds = new Set(server.state.lists.map(list => list.id))
      const beforeLog = server.apiLog.length
      await realClick(`document.querySelector('dialog.list-duplicate-dialog[open] footer button.primary')`, `${label}: confirm duplicate`)
      await until(`${label}: duplicate dialog closes`, `!document.querySelector('dialog.list-duplicate-dialog[open]')`)
      const created = await pollNode(() => server.state.lists.find(list => !beforeIds.has(list.id)), 8000)
      await until(`${label}: UI navigates to duplicated list`, `document.querySelector('#view-name') && document.querySelector('#view-name').textContent.trim() === '门禁复制源清单 副本'`)
      await delay(180)
      const post = server.apiLog.slice(beforeLog).find(e => e.method === 'POST' && e.path === `/api/v1/lists/${sourceList.id}/duplicate`)
      return { created, post }
    }
    const activeCopy = await duplicateSourceWithMode('active', 'Duplicate active mode')
    const activeCopyTasks = activeCopy.created ? server.state.tasks.filter(task => task.listId === activeCopy.created.id) : []
    const activeCopyUiTitles = await evaluate(`Array.from(document.querySelectorAll('.task-row .task-title')).map(b => (b.textContent || '').trim())`)
    record(
      !!activeCopy.created && activeCopy.created.name === '门禁复制源清单 副本' && activeCopy.created.pinned === false && activeCopy.created.archived === false &&
        !!activeCopy.post && JSON.stringify(Object.keys(activeCopy.post.body).sort()) === JSON.stringify(['mode', 'revision']) &&
        activeCopy.post.body.mode === 'active' && activeCopy.post.body.revision === sourceList.revision &&
        activeCopyTasks.length === 2 &&
        JSON.stringify(activeCopyTasks.map(task => task.title).sort()) === JSON.stringify(['门禁复制-未完成任务', '门禁复制-笔记任务'].sort()) &&
        activeCopyTasks.every(task => task.completed === false) && activeCopyTasks.some(task => task.kind === 'note') &&
        activeCopyTasks.every(task => !sourceTasksSnapshot.some(sourceTask => sourceTask.id === task.id)) &&
        activeCopyUiTitles.includes('门禁复制-未完成任务') && activeCopyUiTitles.includes('门禁复制-笔记任务') && !activeCopyUiTitles.includes('门禁复制-完成任务'),
      'List duplicate active mode skips completed task, keeps note, and opens copy scope',
      JSON.stringify({ post: activeCopy.post && activeCopy.post.body, tasks: activeCopyTasks.map(task => ({ title: task.title, completed: task.completed, kind: task.kind })), ui: activeCopyUiTitles }),
    )
    const preserveCopy = await duplicateSourceWithMode('all-preserve', 'Duplicate all-preserve mode')
    const preserveTasks = preserveCopy.created ? server.state.tasks.filter(task => task.listId === preserveCopy.created.id) : []
    const preserveCompleted = preserveTasks.filter(task => task.completed)
    record(
      !!preserveCopy.created && !!preserveCopy.post && preserveCopy.post.body.mode === 'all-preserve' &&
        preserveTasks.length === 3 && preserveCompleted.length === 1 &&
        preserveCompleted[0].title === '门禁复制-完成任务' && preserveTasks.some(task => task.kind === 'note') &&
        preserveTasks.some(task => task.title === '门禁复制-未完成任务'),
      'List duplicate all-preserve keeps all three tasks including completed state',
      JSON.stringify({ post: preserveCopy.post && preserveCopy.post.body, tasks: preserveTasks.map(task => ({ title: task.title, completed: task.completed, kind: task.kind })) }),
    )
    const resetCopy = await duplicateSourceWithMode('all-reset', 'Duplicate all-reset mode')
    const resetTasks = resetCopy.created ? server.state.tasks.filter(task => task.listId === resetCopy.created.id) : []
    const resetUiTitles = await evaluate(`Array.from(document.querySelectorAll('.task-row .task-title')).map(b => (b.textContent || '').trim())`)
    record(
      !!resetCopy.created && !!resetCopy.post && resetCopy.post.body.mode === 'all-reset' &&
        resetTasks.length === 3 && resetTasks.every(task => task.completed === false) &&
        resetTasks.filter(task => task.title === '门禁复制-完成任务').every(task => task.status === 'active' && !task.completedAtUtcMs) &&
        resetTasks.some(task => task.kind === 'note') &&
        resetUiTitles.includes('门禁复制-完成任务') && resetUiTitles.includes('门禁复制-未完成任务') && resetUiTitles.includes('门禁复制-笔记任务'),
      'List duplicate all-reset restores completed task to active in copy',
      JSON.stringify({ post: resetCopy.post && resetCopy.post.body, tasks: resetTasks.map(task => ({ title: task.title, completed: task.completed, status: task.status, kind: task.kind })) }),
    )

    const boardSections = Array.from({ length: 6 }, (_, i) => ({
      id: `gate-board-section-${i}`, listId: resetCopy.created.id,
      name: `门禁分组 ${i + 1}`, revision: '1', sortOrder: 100 + i,
    }))
    server.state.sections.push(...boardSections)
    const boardParent = resetTasks.find(task => task.title === '门禁复制-未完成任务')
    const boardLast = resetTasks.find(task => task.title === '门禁复制-完成任务')
    boardParent.sectionId = boardSections[0].id
    resetTasks.find(task => task.kind === 'note').sectionId = boardSections[0].id
    boardLast.sectionId = boardSections[5].id
    const boardChild = { ...boardParent, id: 'gate-board-child', parentId: boardParent.id,
      title: '随父任务显示的子任务，长标题会换行，不能把元信息挤到下一列' }
    server.state.tasks.push(boardChild, ...['整理长标题和日期信息', '核对桌面启动', '检查离线安装包', '补齐不同清单的待办'].map((title, index) => ({
      ...boardParent, id: `gate-board-preview-${index}`, sectionId: boardSections[index + 1].id, title,
    })))
    await until('Background refresh loads the synthetic groups', `Array.from(document.querySelectorAll('.group-title')).some(b => b.textContent.includes('门禁分组 6'))`)
    const taskOptions = 'summary[aria-label="清单选项"]'
    const openTaskOptions = async label => {
      if (!await evaluate(`document.querySelector('.task-header ${taskOptions}').parentElement.open`))
        await realClick(`.task-header ${taskOptions}`, label)
      await until(`${label}: options are visible`, `Array.from(document.querySelectorAll('.view-quick-row button')).some(b => b.getClientRects().length > 0)`)
    }
    const viewLogStart = server.apiLog.length
    const switchListView = async (label, selector) => {
      await openTaskOptions(`Open list options for ${label}`)
      record(await evaluate(`document.querySelectorAll('.view-quick-row button').length === 2 &&
        !document.querySelector('button[aria-label="时间线视图"]')`), 'View picker shows only list and board')
      await realClick(`document.querySelector('.view-quick-row button[aria-label=${JSON.stringify(label)}]')`, `Choose ${label}`)
      await until(`${label} renders its own content`, `!!document.querySelector(${JSON.stringify(selector)})`)
    }
    await switchListView('看板视图', '.board-view .board-column')
    const parentCard = `.board-card[data-task-id="${boardParent.id}"]`
    const lastCard = `.board-card[data-task-id="${boardLast.id}"]`
    const boardDesktopPath = `/api/v1/tasks/${encodeURIComponent(boardParent.id)}/desktop-note`
    const openBoardTaskMenu = async label => {
      const point = await evaluate(`(() => {
        const r = document.querySelector(${JSON.stringify(parentCard + ' .board-card-open')}).getBoundingClientRect();
        return { x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2) };
      })()`)
      await rightClickContext(point, label)
    }
    const lastColumn = `.board-column[data-column-key="section:${boardSections[5].id}"]`
    const boardWidth = await evaluate(`document.querySelector('.board-scroll').clientWidth`)
    const boardSpace = await evaluate(`({
      hasDock: !!document.querySelector('#workspace-detail, .detail-divider'),
      right: document.querySelector('.board-view').closest('.tasks').getBoundingClientRect().right,
      viewport: innerWidth, groups: document.querySelectorAll('.board-column').length,
    })`)
    record(!boardSpace.hasDock && Math.abs(boardSpace.right - boardSpace.viewport) <= 1 && boardSpace.groups >= 6,
      'Board uses the whole task workspace without a detail column', JSON.stringify(boardSpace))
    record(await evaluate(`(() => {
      const p = document.querySelector(${JSON.stringify(parentCard)});
      const child = document.querySelector('[data-task-id="gate-board-child"]');
      const column = p.closest('.board-column');
      const r = column.getBoundingClientRect();
      const next = column.nextElementSibling.getBoundingClientRect();
      const stack = p.closest('.board-card-stack');
      const nextStack = Array.from(stack.parentElement.children).filter(el => el.classList.contains('board-card-stack'));
      const between = nextStack[1].getBoundingClientRect().top - nextStack[0].getBoundingClientRect().bottom;
      return p.parentElement === child.parentElement && child.getBoundingClientRect().top >= p.getBoundingClientRect().bottom &&
        next.left - r.right >= 20 && between >= 7 && between <= 12;
    })()`), 'Board has separated groups and evenly spaced cards, with child tasks within the parent card')
    await screenshotRegion('.board-view', 'group-board-layout', 4)

    const sortTrigger = '.task-header summary[aria-label="排序与分组"]'
    await realClick(sortTrigger, 'Open sort and grouping menu over the board')
    const menuOnTop = selector => `(() => {
      const menu = document.querySelector(${JSON.stringify(selector)});
      if (!menu) return false;
      const r = menu.getBoundingClientRect();
      return r.left >= 7 && r.right <= innerWidth - 7 && r.top >= 7 && r.bottom <= innerHeight - 7 &&
        menu.contains(document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2)) &&
        Array.from(menu.querySelectorAll('button')).filter(b => { const rect = b.getBoundingClientRect(); return !b.disabled && rect.top >= r.top && rect.bottom <= r.bottom; })
          .every(b => { const rect = b.getBoundingClientRect(); return b.contains(document.elementFromPoint(rect.left + rect.width / 2, rect.top + rect.height / 2)); });
    })()`;
    record(await evaluate(menuOnTop('.popup.popup-viewport')), 'Sorting menu is above the board and stays inside the viewport')
    await screenshotRegion('.tasks[aria-labelledby="view-name"]', 'group-board-sort-menu', 4)
    await dispatchKey('ArrowDown', 'ArrowDown', 40)
    record(await evaluate(`!!document.activeElement.closest('.popup-viewport button')`), 'Arrow keys stay in the floating sort menu')
    await dispatchKey('Escape', 'Escape', 27)
    await until('Escape returns focus to the sort trigger', `document.activeElement.matches(${JSON.stringify(sortTrigger)}) && !document.querySelector('.popup-viewport')`)

    await realClick(`${parentCard} .board-card-arrow`, 'Collapse a card subtree without opening detail')
    record(await evaluate(`!document.querySelector('.board-detail, [data-task-id="gate-board-child"]')`), 'Card folding is separate from opening detail')
    await realClick(`${parentCard} .board-card-arrow`, 'Expand the card subtree again')
    await realClick(`${parentCard} .board-card-open`, 'Open a card in the floating editor')
    await until('The existing editor opens as a floating board detail', `!!document.querySelector('.board-detail[role="dialog"] .title-input')`)
    record(await evaluate(`(() => {
      const a = document.querySelector(${JSON.stringify(parentCard)}).getBoundingClientRect();
      const d = document.querySelector('.board-detail').getBoundingClientRect();
      return d.left > a.right && d.height < innerHeight - 60 && document.querySelector('.board-scroll').clientWidth === ${boardWidth};
    })()`), 'Detail opens to the right of the clicked card without shrinking the board')
    await screenshotRegion('.tasks[aria-labelledby="view-name"]', 'group-board-floating-detail', 4)
    await setInputValue('.board-detail .title-input', '', 'Enter an invalid title in the board detail')
    await realClick('.board-detail .close-detail', 'Attempt to close the invalid board draft')
    await until('An invalid draft remains visible with its save error', `!!document.querySelector('.board-detail .draft-alert')`)
    const beforeRejectedDesktopAction = server.apiLog.length
    await openBoardTaskMenu('Open card context menu while its draft cannot save')
    await realClick(desktopContextButton('贴到桌面'), 'Try to pin a task with an invalid draft to the desktop')
    await until('The failed desktop action keeps the draft and closes the context menu',
      `!!document.querySelector('.board-detail .draft-alert') && !document.querySelector(${JSON.stringify(rootMenuExpr)})`)
    await openBoardTaskMenu('Reopen context menu after the failed desktop action')
    record((await contextLabels()).includes('贴到桌面') && !boardParent.desktopOpen &&
      !server.apiLog.slice(beforeRejectedDesktopAction).some(entry => entry.path === boardDesktopPath),
    'A failed save leaves the desktop action unpinned and makes no desktop request')
    await dispatchKey('Escape', 'Escape', 27)
    await openTaskOptions('Open view menu while the board draft cannot save')
    await realClick('.view-quick-row button[aria-label="列表视图"]', 'Attempt to switch away from the invalid draft')
    record(await evaluate(`!!document.querySelector('.board-detail .draft-alert') && !!document.querySelector('.board-scroll')`),
      'Switching views cannot hide an invalid board draft')
    await setInputValue('.board-detail .title-input', boardParent.title, 'Restore the valid title')
    await dispatchKey('Escape', 'Escape', 27)
    await until('Closing detail restores card focus and board width', `!document.querySelector('.board-detail') &&
      document.activeElement.matches(${JSON.stringify(parentCard + ' .board-card-open')}) && document.querySelector('.board-scroll').clientWidth === ${boardWidth}`)
    await desktopContextRoundTrip(boardParent.id, openBoardTaskMenu, 'Board card')

    await evaluate(`(() => { const b = document.querySelector('.board-scroll'); b.scrollLeft = b.scrollWidth; })()`)
    record(await evaluate(`(() => {
      const b = document.querySelector('.board-scroll');
      const c = document.querySelector(${JSON.stringify(lastColumn)}).getBoundingClientRect();
      return b.scrollLeft > 0 && c.left >= b.getBoundingClientRect().left && c.right <= b.getBoundingClientRect().right - 10;
    })()`), 'The last group and right-hand breathing room are reachable by scrolling')
    await realClick(`${lastColumn} summary`, 'Open the last group menu near the right edge')
    record(await evaluate(menuOnTop('.board-column-popup')), 'Rightmost group menu is not clipped by the horizontal scroller')
    await screenshotRegion('.tasks[aria-labelledby="view-name"]', 'group-board-last-menu', 4)
    await dispatchKey('Escape', 'Escape', 27)
    await realClick(`${lastCard} .board-card-open`, 'Open the card at the right edge')
    record(await evaluate(`document.querySelector('.board-detail').getBoundingClientRect().right <
      document.querySelector(${JSON.stringify(lastCard)}).getBoundingClientRect().left`), 'Rightmost card detail flips to the left')
    await dispatchKey('Escape', 'Escape', 27)
    await cdp.send('Emulation.setDeviceMetricsOverride', { width: 390, height: 810, deviceScaleFactor: 1, mobile: false })
    await until('Narrow board is sized to the test viewport', `innerWidth === 390 && !!document.querySelector('.board-scroll')`)
    await realClick(`${lastCard} .board-card-open`, 'Open a task from the narrow board')
    record(await evaluate(`(() => {
      const r = document.querySelector('.board-detail').getBoundingClientRect();
      return r.left >= 10 && r.right <= innerWidth - 10 && r.top >= 10 && r.bottom <= innerHeight - 10 &&
        !!document.querySelector('.board-detail-scrim') && !document.querySelector('.detail-divider');
    })()`), 'Narrow board detail remains a fully visible, usable pop-up')
    await screenshotRegion('.board-detail', 'group-board-narrow-detail', 10)
    await dispatchKey('Escape', 'Escape', 27)
    await cdp.send('Emulation.setDeviceMetricsOverride', { width: 1440, height: 960, deviceScaleFactor: 1, mobile: false })

    await switchListView('列表视图', '.task-row')
    const viewWrites = server.apiLog.slice(viewLogStart).filter(entry => entry.method !== 'GET' && entry.path !== boardDesktopPath)
    record(
      viewWrites.length === 2 && viewWrites.every((entry, index) => entry.method === 'PUT' &&
        entry.path === '/api/v1/view-preferences' && entry.body.scope === `list:${resetCopy.created.id}` &&
        entry.body.mode === ['board', 'list'][index]),
      'Switching list and board writes only the current list preference',
      JSON.stringify(viewWrites.map(entry => ({ method: entry.method, path: entry.path, body: entry.body }))),
    )

    // Docked columns are resized by real pointer capture and keyboard input.
    const rectWidth = selector => evaluate(`Math.round(document.querySelector(${JSON.stringify(selector)}).getBoundingClientRect().width)`)
    const dragDivider = async (selector, column, distance) => {
      const width = await rectWidth(column)
      const point = await evaluate(`(() => { const r = document.querySelector(${JSON.stringify(selector)}).getBoundingClientRect();
        return { x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2) }; })()`)
      const prior = server.apiLog.filter(e => e.path === '/api/v1/workspace-widths' && e.method === 'PUT').length
      await cdp.send('Input.dispatchMouseEvent', { type: 'mouseMoved', ...point })
      await cdp.send('Input.dispatchMouseEvent', { type: 'mousePressed', ...point, button: 'left', buttons: 1, clickCount: 1 })
      const moved = { x: point.x + distance, y: point.y }
      await cdp.send('Input.dispatchMouseEvent', { type: 'mouseMoved', ...moved, button: 'left', buttons: 1 })
      const expected = width + (selector === '.detail-divider' ? -distance : distance)
      await until(`${selector}: width follows the held pointer`, `Math.round(document.querySelector(${JSON.stringify(column)}).getBoundingClientRect().width) === ${expected}`)
      record(server.apiLog.filter(e => e.path === '/api/v1/workspace-widths' && e.method === 'PUT').length === prior,
        `${selector}: pointer preview does not save`)
      await cdp.send('Input.dispatchMouseEvent', { type: 'mouseReleased', ...moved, button: 'left', clickCount: 1 })
      const saved = await pollNode(() => server.apiLog.filter(e => e.path === '/api/v1/workspace-widths' && e.method === 'PUT').length === prior + 1)
      record(saved, `${selector}: releasing saves exactly once`)
      return expected
    }
    const savedNav = await dragDivider('.nav-divider', '#sidebar', 38)
    const savedDetail = await dragDivider('.detail-divider', '#workspace-detail', -45)
    await dispatchKey('ArrowRight', 'ArrowRight', 39)
    record(await pollNode(() => server.state.workspaceWidths.detail === savedDetail - 8), 'Focused right divider moves right with ArrowRight')
    for (const [width, count] of [[1000, 1], [800, 0], [390, 0]]) {
      await cdp.send('Emulation.setDeviceMetricsOverride', { width, height: 810, deviceScaleFactor: 1, mobile: false })
      await until(`Only docked dividers are rendered at width ${width}`, `innerWidth === ${width} && document.querySelectorAll('.workspace-divider').length === ${count}`)
    }
    await cdp.send('Emulation.setDeviceMetricsOverride', { width: 1440, height: 960, deviceScaleFactor: 1, mobile: false })

    const avatarFile = resolve(SCRIPT_DIR, '../src/favicon.png')
    await until('Default avatar loads the bundled logo and Chrome 78 receives a PNG favicon', `(() => {
      const image = document.querySelector('nav.rail .profile-avatar');
      const icon = document.querySelector('link[rel=icon]');
      return image.naturalWidth > 0 && !image.src.startsWith('blob:') && image.classList.contains('default-avatar') &&
        getComputedStyle(image).backgroundColor === 'rgba(0, 0, 0, 0)' && /\\.png$/.test(icon.href) && document.title === '麒麟备忘录';
    })()`)
    await realClick('.avatar-trigger', 'Open avatar settings from the rail')
    await until('The avatar settings dialog takes focus', `document.activeElement.textContent === '更换头像'`)
    record(await evaluate(`!document.querySelector('.avatar-settings input[type=file]').getClientRects().length`),
      'Avatar settings show only the app button, not the native Choose File input')
    await until('Built-in avatar swatches load their local SVGs', `(() => {
      const buttons = Array.from(document.querySelectorAll('.avatar-choices .avatar-choice'));
      return buttons.length === 4 && buttons.every(b => {
        const img = b.querySelector('.avatar-choice-swatch img');
        return img && img.naturalWidth > 0 && img.src.includes('/assets/qilin-memo-');
      });
    })()`)
    const swatches = await evaluate(`(() => {
      const result = {};
      for (const button of document.querySelectorAll('.avatar-choices .avatar-choice')) {
        const choice = button.getAttribute('data-choice');
        const swatch = button.querySelector('.avatar-choice-swatch');
        const img = swatch && swatch.querySelector('img');
        result[choice] = { background: swatch ? getComputedStyle(swatch).backgroundColor : '',
          naturalWidth: img ? img.naturalWidth : 0, src: img ? img.getAttribute('src') : '',
          pressed: button.getAttribute('aria-pressed'), label: button.textContent.trim() };
      }
      return result;
    })()`)
    record(swatches.black && swatches.white && swatches.cinnabar && swatches.transparent && !swatches.custom &&
      swatches.black.background === 'rgb(233, 236, 240)' &&
      swatches.white.background === 'rgb(52, 55, 60)' &&
      swatches.cinnabar.background === 'rgb(233, 236, 240)' &&
      swatches.transparent.background === 'rgba(0, 0, 0, 0)' &&
      swatches.black.label === '黑色' && swatches.white.label === '白色' && swatches.cinnabar.label === '朱砂红' &&
      swatches.transparent.label === '无背景' &&
      [swatches.black, swatches.white, swatches.cinnabar, swatches.transparent].every(s => s.naturalWidth > 0 && s.pressed === 'false'),
      'Built-in avatar choices load local SVGs with light/dark swatches plus a background-free transparent choice', JSON.stringify(swatches))

    const settingsPuts = () => server.apiLog.filter(e => e.method === 'PUT' && e.path === '/api/v1/settings')
    let putsBefore = settingsPuts().length
    await realClick('.avatar-choice[data-choice="black"]', 'Select the black built-in avatar')
    await until('The black built-in avatar displays in both locations', `(() => {
      const images = Array.from(document.querySelectorAll('.profile-avatar'));
      const button = document.querySelector('.avatar-choice[data-choice="black"]');
      return images.length === 2 && images.every(i => i.src.includes('qilin-memo-black') && i.naturalWidth > 0) &&
        button && button.getAttribute('aria-pressed') === 'true' && button.classList.contains('selected');
    })()`)
    record(server.state.settings.avatarChoice === 'black' && settingsPuts().length === putsBefore + 1 &&
      settingsPuts().at(-1).body && settingsPuts().at(-1).body.avatarChoice === 'black',
      'Selecting a built-in avatar persists one avatarChoice setting', JSON.stringify(settingsPuts().at(-1).body))
    await screenshotRegion('.avatar-settings', 'avatar-variant-black')

    await realClick('.avatar-choice[data-choice="white"]', 'Select the white built-in avatar')
    await until('The white built-in avatar displays in both locations', `(() => {
      const images = Array.from(document.querySelectorAll('.profile-avatar'));
      const button = document.querySelector('.avatar-choice[data-choice="white"]');
      return images.length === 2 && images.every(i => i.src.includes('qilin-memo-white') && i.naturalWidth > 0) &&
        button && button.getAttribute('aria-pressed') === 'true' && button.classList.contains('selected');
    })()`)
    record(server.state.settings.avatarChoice === 'white', 'Selecting white updates the stored avatar choice')
    await screenshotRegion('.avatar-settings', 'avatar-variant-white')

    await realClick('.app-settings footer .primary', 'Close the avatar settings')
    const previousDocument = await evaluate('performance.timeOrigin')
    await cdp.send('Page.reload')
    await until('Reload restores both column widths and the white built-in avatar', `(() => {
      if (performance.timeOrigin === ${previousDocument}) return false;
      const nav = document.querySelector('#sidebar'); const detail = document.querySelector('#workspace-detail');
      const avatar = document.querySelector('nav.rail .profile-avatar');
      return nav && detail && avatar && Math.round(nav.getBoundingClientRect().width) === ${savedNav} &&
        Math.round(detail.getBoundingClientRect().width) === ${savedDetail - 8} &&
        avatar.src.includes('qilin-memo-white') && avatar.naturalWidth > 0 && !avatar.src.startsWith('blob:');
    })()`)
    record(server.state.settings.avatarChoice === 'white', 'Built-in avatar choice persists across reload')
    await realClick('.avatar-trigger', 'Reopen avatar settings after reload')
    await until('The avatar settings dialog takes focus after reload', `document.activeElement.textContent === '更换头像'`)
    await until('The white swatch stays selected after reload', `document.querySelector('.avatar-choice[data-choice="white"]').getAttribute('aria-pressed') === 'true'`)
    record(await evaluate(`!document.querySelector('.avatar-choice[data-choice="custom"]')`),
      'Uploaded avatar choice is hidden until a custom avatar exists')

    await realClick('.avatar-choice[data-choice="transparent"]', 'Select the background-free transparent avatar')
    await until('Transparent avatar renders without a swatch background in both locations', `(() => {
      const images = Array.from(document.querySelectorAll('.profile-avatar'));
      const button = document.querySelector('.avatar-choice[data-choice="transparent"]');
      return images.length === 2 && images.every(i => i.src.includes('qilin-memo-transparent') && i.naturalWidth > 0 &&
          getComputedStyle(i).backgroundColor === 'rgba(0, 0, 0, 0)') &&
        button && button.getAttribute('aria-pressed') === 'true' && button.classList.contains('selected');
    })()`)
    record(server.state.settings.avatarChoice === 'transparent',
      'Selecting the transparent option persists avatarChoice=transparent')
    await screenshotRegion('.avatar-settings', 'avatar-variant-transparent')

    const avatarDeletes = () => server.apiLog.filter(e => e.method === 'DELETE' && e.path === '/api/v1/profile/avatar')
    const deletesBefore = avatarDeletes().length
    await realClick('.avatar-setting-actions .text-action', 'Restore the product logo from a built-in choice')
    await until('Reset from a built-in choice shows the product logo again', `(() => {
      const image = document.querySelector('nav.rail .profile-avatar');
      return image && image.naturalWidth > 0 && !image.src.startsWith('blob:') && !image.src.includes('qilin-memo-') &&
        image.classList.contains('default-avatar') && getComputedStyle(image).backgroundColor === 'rgba(0, 0, 0, 0)';
    })()`)
    record(server.state.settings.avatarChoice === 'custom' && server.state.avatar === null &&
      avatarDeletes().length === deletesBefore + 1 && !(await evaluate(`!!document.querySelector('.avatar-choice[data-choice="custom"]')`)),
      'Reset clears a built-in choice with one DELETE request')

    await realClick('.avatar-choice[data-choice="white"]', 'Select the white avatar before uploading')
    await until('White is active again before upload', `(() => {
      const image = document.querySelector('nav.rail .profile-avatar');
      return image && image.src.includes('qilin-memo-white') && image.naturalWidth > 0;
    })()`)
    const tree = await cdp.send('DOM.getDocument')
    const input = await cdp.send('DOM.querySelector', { nodeId: tree.root.nodeId, selector: '.avatar-settings input[type=file]' })
    await cdp.send('DOM.setFileInputFiles', { nodeId: input.nodeId, files: [avatarFile] })
    await until('Avatar upload loads a protected PNG through a blob URL and resets the choice to custom', `(() => {
      const images = Array.from(document.querySelectorAll('.profile-avatar'));
      const custom = document.querySelector('.avatar-choice[data-choice="custom"]');
      const white = document.querySelector('.avatar-choice[data-choice="white"]');
      return images.length === 2 && images.every(i => i.src.startsWith('blob:') && i.naturalWidth > 0) &&
        custom && custom.getAttribute('aria-pressed') === 'true' && custom.classList.contains('selected') &&
        white && white.getAttribute('aria-pressed') === 'false';
    })()`)
    record(server.state.settings.avatarChoice === 'custom' && server.state.avatar !== null,
      'Custom upload resets the stored avatar choice to custom')
    await screenshotRegion('.avatar-settings', 'custom-avatar')

    await realClick('.avatar-choice[data-choice="black"]', 'Select black while a custom upload is preserved')
    await until('The black variant displays while the upload stays stored', `(() => {
      const image = document.querySelector('nav.rail .profile-avatar');
      const custom = document.querySelector('.avatar-choice[data-choice="custom"]');
      return image && image.src.includes('qilin-memo-black') && image.naturalWidth > 0 &&
        custom && custom.getAttribute('aria-pressed') === 'false' &&
        document.querySelector('.avatar-choice[data-choice="black"]').getAttribute('aria-pressed') === 'true';
    })()`)
    record(server.state.avatar !== null && server.state.settings.avatarChoice === 'black',
      'Choosing a built-in variant keeps the uploaded avatar file')
    await screenshotRegion('.avatar-settings', 'avatar-variant-black-with-upload')
    await realClick('.avatar-choice[data-choice="custom"]', 'Return to the uploaded avatar')
    await until('The uploaded avatar returns through its own choice', `(() => {
      const images = Array.from(document.querySelectorAll('.profile-avatar'));
      const custom = document.querySelector('.avatar-choice[data-choice="custom"]');
      return images.length === 2 && images.every(i => i.src.startsWith('blob:') && i.naturalWidth > 0) &&
        custom && custom.getAttribute('aria-pressed') === 'true' &&
        document.querySelector('.avatar-choice[data-choice="black"]').getAttribute('aria-pressed') === 'false';
    })()`)
    record(server.state.settings.avatarChoice === 'custom' && server.state.avatar !== null,
      '已上传 choice restores the preserved upload without deleting it')
    await screenshotRegion('.avatar-settings', 'avatar-uploaded-restored')

    await realClick('.app-settings footer .primary', 'Close the avatar settings')
    const previousDocumentAfterUpload = await evaluate('performance.timeOrigin')
    await cdp.send('Page.reload')
    await until('Reload restores both column widths and the avatar', `(() => {
      if (performance.timeOrigin === ${previousDocumentAfterUpload}) return false;
      const nav = document.querySelector('#sidebar'); const detail = document.querySelector('#workspace-detail');
      const avatar = document.querySelector('nav.rail .profile-avatar');
      return nav && detail && avatar && Math.round(nav.getBoundingClientRect().width) === ${savedNav} &&
        Math.round(detail.getBoundingClientRect().width) === ${savedDetail - 8} && avatar.src.startsWith('blob:') && avatar.naturalWidth > 0;
    })()`)
    await realClick('.avatar-trigger', 'Reopen avatar settings after reload')
    await until('The uploaded avatar choice is selected after reload', `(() => {
      const custom = document.querySelector('.avatar-choice[data-choice="custom"]');
      return custom && custom.getAttribute('aria-pressed') === 'true' &&
        !document.querySelector('.avatar-setting-actions .text-action').disabled;
    })()`)
    await realClick('.avatar-setting-actions .text-action', 'Restore the product logo')
    await until('Reset shows the product logo again', `(() => {
      const image = document.querySelector('nav.rail .profile-avatar');
      return image && image.naturalWidth > 0 && !image.src.startsWith('blob:') && !image.src.includes('qilin-memo-') &&
        image.classList.contains('default-avatar');
    })()`)
    record(server.state.avatar === null && server.state.settings.avatarChoice === 'custom',
      'Reset clears both the uploaded avatar and its stored preference')
    await realClick('.app-settings footer .primary', 'Close settings after reset')

    await realClick('.task-row .task-title', 'Open a task to verify the detail footer')
    await realClick('.detail-footer summary[aria-label="移动到清单"]', 'Open the list picker from the aligned footer')
    await until('The list picker focuses its search field', `document.activeElement.getAttribute('aria-label') === '搜索目标清单'`)
    const picker = await evaluate(`(() => {
      const menu = document.querySelector('.detail-footer .list-name');
      const trigger = menu.querySelector('summary').getBoundingClientRect();
      const card = menu.querySelector('.popup').getBoundingClientRect();
      const center = el => { const r = el.getBoundingClientRect(); return r.top + r.height / 2; };
      return { dx: card.left - trigger.left, gap: trigger.top - card.bottom, right: innerWidth - card.right,
        triggerAlignment: Math.abs(center(menu.querySelector('summary .icon')) - center(menu.querySelector('summary span'))),
        optionAlignment: Math.abs(center(menu.querySelector('.popup button .icon')) - center(menu.querySelector('.popup button span'))) };
    })()`)
    record(Math.abs(picker.dx) <= 1 && picker.gap >= 3 && picker.gap <= 5 && picker.right >= 8 &&
      picker.triggerAlignment <= 1 && picker.optionAlignment <= 1, 'Picker is left-aligned, 4 px above trigger, and centers icons with text', JSON.stringify(picker))
    await screenshotRegion('.detail-footer .list-name .popup', 'list-picker-alignment')
    await dispatchKey('ArrowDown', 'ArrowDown', 40)
    record(await evaluate(`!!document.activeElement.closest('.list-name .popup button')`), 'ArrowDown moves focus into the list options')
    await dispatchKey('Escape', 'Escape', 27)
    record(await evaluate(`document.activeElement.getAttribute('aria-label') === '移动到清单'`), 'Escape closes only the list picker and restores trigger focus')

    await realClick(`Array.from(document.querySelectorAll('#sidebar button.nav-item')).find(b => b.textContent.includes('门禁工作清单'))`, 'Open the work list for right-drag nesting')
    const rowOf = title => `Array.from(document.querySelectorAll('.task-row')).find(r => r.querySelector('.task-copy > span').textContent === ${JSON.stringify(title)})`
    const parentRow = rowOf('门禁-alpha-计划')
    const childRow = rowOf('门禁-beta-纪要')
    await until('Pinned parent and unpinned source are visible', `!!(${parentRow}) && !!(${childRow}) && !!(${parentRow}).closest('.task-group').querySelector('.group-title')`)
    record(await evaluate(`!(${parentRow}).querySelector('[aria-label="取消置顶"]') && !(${childRow}).querySelector('[aria-label="置顶"]')`),
      'Neither pinned nor unpinned task has an inline pin control')
    // Chrome 78 DevTools mouse input starts the platform drag but does not drive its drop loop.
    // Exercise the browser's hit testing and real DragEvent/DataTransfer handlers separately.
    const dragTask = async (source, target) => evaluate(`(async () => {
      const fromRow = ${source}; const toRow = ${target};
      const from = fromRow.querySelector('.task-copy').getBoundingClientRect();
      const row = toRow.getBoundingClientRect();
      const title = toRow.querySelector('.task-copy').getBoundingClientRect();
      const sx = from.left + 15, sy = from.top + from.height / 2;
      const x = title.left + 30, y = row.top + row.height * .75;
      const origin = document.elementFromPoint(sx, sy), destination = document.elementFromPoint(x, y);
      if (!origin || !destination || origin.closest('.task-row') !== fromRow || destination.closest('.task-row') !== toRow) {
        throw new Error('Drag points do not hit the two task rows');
      }
      const dataTransfer = new DataTransfer();
      const emit = (node, type, clientX, clientY) => node.dispatchEvent(new DragEvent(type, {
        bubbles: true, cancelable: true, dataTransfer, clientX, clientY
      }));
      emit(origin, 'dragstart', sx, sy);
      if (!dataTransfer.getData('text/plain')) throw new Error('Task drag was not started');
      const accepts = !emit(destination, 'dragover', x, y);
      await Promise.resolve();
      const inside = toRow.classList.contains('drop-inside');
      if (accepts) emit(destination, 'drop', x, y);
      emit(origin, 'dragend', x, y);
      return { inside, accepts, beforeMidpoint: x < row.left + row.width / 2 };
    })()`)
    const nestedPreview = await dragTask(childRow, parentRow)
    record(nestedPreview.inside && nestedPreview.accepts && nestedPreview.beforeMidpoint,
      'Right-lower hit near pinned title accepts nesting before the old row midpoint', JSON.stringify(nestedPreview))
    record(await pollNode(() => server.state.tasks.find(task => task.id === 'gate-t2').parentId === 'gate-t1'),
      'Browser drop handler places an unpinned task under its pinned same-list parent')
    await until('Nest shows the new child', `!!(${childRow}) && (${childRow}).classList.contains('child')`)
    const dropCount = server.apiLog.filter(e => e.path.endsWith('/drop')).length
    const cyclePreview = await dragTask(parentRow, childRow)
    record(!cyclePreview.inside && !cyclePreview.accepts, 'Dragging onto a descendant shows no nesting preview')
    record(server.apiLog.filter(e => e.path.endsWith('/drop')).length === dropCount, 'Cycle drop issues no write')

    // These endpoints model the native coordinator in the browser gate; actual process exit is covered separately.
    await typeRealText('document.querySelector("#quick-add")', '不应自动提交的快添草稿', 'Enter an unsubmitted quick add')
    Object.assign(server.state.handoff, { phase: 'saving', handshakeId: '1'.repeat(32), acknowledged: false })
    const denied = await pollNode(() => server.state.handoffEvents.find(e => e.handshakeId === '1'.repeat(32)))
    record(denied && denied.ok === false && denied.message.includes('快添'), 'Unsubmitted quick add blocks native update acknowledgement')
    record(await evaluate(`document.querySelector('#quick-add').value === '不应自动提交的快添草稿'`), 'The rejected update does not wipe the quick-add draft')
    Object.assign(server.state.handoff, { phase: 'idle', handshakeId: '', acknowledged: false, message: '' })
    await setInputValue('#quick-add', '', 'Clear the synthetic quick-add draft')
    await realClick(`(${parentRow}).querySelector('.task-title')`, 'Select a task for the save-before-exit handshake')
    await realClick('#workspace-detail .title-input', 'Focus the task title before update')
    await dispatchKey('a', 'KeyA', 65, 2)
    await cdp.send('Input.insertText', { text: '门禁-退出前自动保存' })
    Object.assign(server.state.handoff, { phase: 'saving', handshakeId: '2'.repeat(32), acknowledged: false })
    const acknowledged = await pollNode(() => server.state.handoffEvents.find(e => e.handshakeId === '2'.repeat(32)))
    record(acknowledged && acknowledged.ok === true && acknowledged.titleAtAck === '门禁-退出前自动保存',
      'The task draft is stored before acknowledging a safe exit')
    await until('An acknowledged page shows the update curtain', `!!document.querySelector('.update-curtain')`)
    Object.assign(server.state.handoff, { phase: 'failed', message: '合成安装失败；应用仍在运行。' })
    await until('A coordinator failure removes the curtain and restores edits', `!document.querySelector('.update-curtain')`)
    Object.assign(server.state.handoff, { phase: 'idle', handshakeId: '', acknowledged: false, message: '' })
    record(!(await evaluate(`document.body.innerText.includes('北京时间')`)), 'Application UI contains no 北京时间 text')

    const probe = await evaluate('window.__KL78_PROBE__')
    const allConsoleErrors = [...new Set([...(probe?.consoleErrors || []), ...cdpConsoleErrors])]
    const allPageErrors = [...new Set([...(probe?.pageErrors || []), ...cdpExceptions])]
    const allRejections = probe?.rejections || []
    const cspViolations = probe?.cspViolations || []
    const warnings = probe?.warnings || []

    record(cspViolations.length === 0, 'Zero Content Security Policy violations (strict CSP)', cspViolations.join(' | '))
    record(allPageErrors.length === 0, 'Zero uncaught page errors (window.error + Runtime.exceptionThrown)', allPageErrors.join(' | '))
    record(allRejections.length === 0, 'Zero unhandled promise rejections', allRejections.join(' | '))
    record(allConsoleErrors.length === 0, 'Zero console.error calls', allConsoleErrors.join(' | '))
    record(warnings.length === 0, 'Zero console.warn calls', warnings.join(' | '))
    record(httpErrors.length === 0, 'Zero HTTP >= 400 responses (including 404s)', httpErrors.join(' | '))
    record(failedRequests.length === 0, 'Zero failed/blocked network requests', failedRequests.join(' | '))

    const failedChecks = checks.filter(c => !c.ok)
    const summary = {
      ok: failedChecks.length === 0,
      ua,
      origin: server.origin,
      checksPassed: checks.filter(c => c.ok).length,
      checksFailed: failedChecks.length,
      failedChecks: failedChecks.map(c => c.label + (c.detail ? ' — ' + c.detail : '')),
      apiRequests: server.apiLog.length,
      warnings: warnings.length,
    }
    if (failedChecks.length) {
      const failureError = new Error('Chrome 78 gate FAILED: ' + failedChecks.length + ' assertion(s) failed: ' + summary.failedChecks.join(' | '))
      if (evidenceDir) {
        writeFileSync(join(evidenceDir, 'failure-summary.txt'), JSON.stringify(summary, null, 2) + '\n')
      }
      process.exitCode = 1
      throw failureError
    }
    console.log('Chrome 78 gate PASSED:', JSON.stringify(summary))
    return summary
  } catch (error) {
    console.error(`Chrome 78 gate FAILED: ${error.message}`)
    if (evidenceDir) {
      writeFileSync(join(evidenceDir, 'failure-summary.txt'), `Chrome 78 gate failure\n${error.stack || error.message}\nChrome stderr tail:\n${stderrTail.slice(-2000)}\n`)
    }
    process.exitCode = 1
    throw error
  } finally {
    await cleanup()
  }
}

export function parseArgs(argv) {
  const opts = {}
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i]
    if (a === '--dist') opts.distDir = argv[++i]
    else if (a === '--evidence-dir') opts.evidenceDir = argv[++i]
    else if (a === '--dark') opts.dark = true
    else if (a === '--self-test-missing-browser') opts.selfTestMissingBrowser = true
    else if (a === '--help' || a === '-h') opts.help = true
    else throw new Error(`Unknown argument: ${a}`)
  }
  return opts
}

async function main(argv = process.argv.slice(2)) {
  let opts
  try {
    opts = parseArgs(argv)
  } catch (e) {
    console.error(`test-chrome78: ${e.message}`)
    process.exit(2)
    return
  }
  if (opts.help) {
    console.log('Usage: node scripts/test-chrome78.mjs [--dist <dir>] [--evidence-dir <dir>] [--dark] [--self-test-missing-browser]')
    return
  }
  try {
    if (opts.selfTestMissingBrowser) {
      // Negative self-test: point CHROME78 at a guaranteed nonexistent binary and assert non-zero exit.
      const childEnv = { ...process.env, CHROME78: join(tmpdir(), `definitely-missing-chrome78-${process.pid}.exe`) }
      const child = spawn(process.execPath, [fileURLToPath(import.meta.url)], { env: childEnv, stdio: ['ignore', 'pipe', 'pipe'] })
      let out = ''
      child.stdout.on('data', c => { out += c })
      child.stderr.on('data', c => { out += c })
      const code = await new Promise(r => child.on('close', r))
      if (code === 0) throw new Error('Self-test failed: gate exited 0 with a missing CHROME78 binary')
      console.log(`Self-test OK: missing CHROME78 binary caused non-zero exit (${code}).`)
      return
    }
    await runChrome78Gate(opts)
  } catch (e) {
    // Never dump environment variables or tokens.
    console.error(`test-chrome78: ${e.message}`)
    process.exitCode = 1
  }
}

const invokedAs = process.argv[1] ? resolve(process.argv[1]) : ''
if (invokedAs && fileURLToPath(import.meta.url) === invokedAs) {
  main()
}
