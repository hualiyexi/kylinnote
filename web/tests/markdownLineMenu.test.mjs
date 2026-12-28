import test from 'node:test'
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { EditorState, TextSelection } from 'prosemirror-state'
import { redo, undo } from 'prosemirror-history'
import { icons } from '../src/icons.ts'
import {
  markdownActiveState, markdownCommands, markdownPlugins,
} from '../src/markdown/commands.ts'
import { parseMarkdown, serializeMarkdown } from '../src/markdown/convert.ts'
import {
  createLineTarget, lineBlockAt, lineTargetFromSelection, resolveLineTarget, runLineCommand,
} from '../src/markdown/lineTools.ts'
import { LINE_MENU_GROUPS, visibleLineMenuGroups } from '../src/markdown/lineMenu.ts'

function stateAt(source, pos) {
  const doc = parseMarkdown(source)
  const state = EditorState.create({
    doc,
    selection: TextSelection.create(doc, pos),
    plugins: markdownPlugins(),
  })
  return { doc, state }
}

function lineContaining(doc, text) {
  let found = null
  doc.descendants((node, pos) => {
    if (found) return false
    if (node.isTextblock && node.textContent === text) {
      found = { node, pos, contentStart: pos + 1, contentEnd: pos + 1 + node.content.size }
      return false
    }
    return true
  })
  assert.ok(found, `missing textblock: ${text}`)
  return found
}

function runLine(state, source, pos, commandName) {
  const doc = state ? state.doc : parseMarkdown(source)
  const target = createLineTarget(doc, pos)
  assert.ok(target, `missing line target at ${pos}`)
  const result = runLineCommand(state, target, markdownCommands[commandName]())
  return { target, result, next: result.transaction ? state.apply(result.transaction) : state }
}

function applyHistory(state, runner) {
  let next = state
  const handled = runner(next, tr => { next = next.apply(tr) })
  return { handled, state: next }
}

test('line targets cover empty first line, paragraphs, lists, quotes, code and boundaries', () => {
  const empty = parseMarkdown('')
  assert.equal(lineBlockAt(empty, 0)?.node.type.name, 'paragraph')
  assert.equal(lineBlockAt(empty, 1)?.contentStart, 1)
  const emptyTarget = createLineTarget(empty, 1)
  assert.ok(emptyTarget)
  const resolvedEmpty = resolveLineTarget(empty, emptyTarget)
  assert.equal(resolvedEmpty?.block.pos, 0)
  assert.equal(resolvedEmpty?.linePos, 1)
  assert.equal(lineTargetFromSelection(EditorState.create({ doc: empty }))?.blockBookmark.resolve(empty).from, 1)

  const source = '第一段开头很长很长\n\n- 列表一\n- 列表二\n\n> 引用\n\n```\ncode line\n```'
  const doc = parseMarkdown(source)
  const texts = ['第一段开头很长很长', '列表一', '列表二', '引用', 'code line']
  for (const text of texts) {
    const block = lineContaining(doc, text)
    assert.equal(lineBlockAt(doc, block.contentStart)?.pos, block.pos, text)
    assert.equal(lineBlockAt(doc, block.contentEnd)?.pos, block.pos, text)
    for (const pos of [block.contentStart, Math.floor((block.contentStart + block.contentEnd) / 2), block.contentEnd]) {
      const target = createLineTarget(doc, pos)
      assert.ok(target, `${text}@${pos}`)
      const resolved = resolveLineTarget(doc, target)
      assert.equal(resolved?.block.pos, block.pos, `${text}@${pos}`)
      assert.equal(resolved?.linePos, Math.max(block.contentStart, Math.min(block.contentEnd, pos)))
    }
  }
  for (const pos of [0, 1, doc.content.size - 1, doc.content.size]) {
    assert.ok(lineBlockAt(doc, pos), `boundary ${pos}`)
    assert.ok(createLineTarget(doc, pos), `bookmark ${pos}`)
  }
})

test('stored line bookmark stays independent from the current selection', () => {
  const doc = parseMarkdown('第一行\n\n第二行')
  const second = lineContaining(doc, '第二行')
  const target = createLineTarget(doc, second.contentStart)
  assert.ok(target)
  const state = EditorState.create({ doc, selection: TextSelection.create(doc, 1) })
  const resolved = resolveLineTarget(state.doc, target)
  assert.equal(resolved?.block.pos, second.pos)
  assert.equal(resolved?.linePos, second.contentStart)
  assert.equal(resolved?.block.node.textContent, '第二行')
  const fromSelection = lineTargetFromSelection(state)
  assert.equal(fromSelection?.blockBookmark.resolve(doc).from, lineContaining(doc, '第一行').contentStart)
})

test('line commands apply to a non-current clicked line, stay single-step undoable and keep other lines', () => {
  const { doc, state } = stateAt('第一行\n\n第二行\n\n- 列表一\n- 列表二', 1)
  const second = lineContaining(doc, '第二行')
  const heading = runLine(state, '第一行\n\n第二行\n\n- 列表一\n- 列表二', second.contentStart, 'heading2')
  assert.equal(heading.result.handled, true)
  assert.equal(heading.result.transaction?.docChanged, true)
  const headingMarkdown = serializeMarkdown(heading.next.doc)
  assert.match(headingMarkdown, /^第一行\n\n## 第二行/)
  assert.equal(heading.next.selection.$from.parent.type.name, 'heading')
  assert.equal(heading.next.selection.$from.node().attrs.level, 2)
  assert.equal(heading.result.transaction?.selectionSet, false)

  const undone = applyHistory(heading.next, undo)
  assert.equal(undone.handled, true)
  assert.equal(serializeMarkdown(undone.state.doc), serializeMarkdown(doc))
  assert.equal(undone.state.selection.from, 1)
  const redone = applyHistory(undone.state, redo)
  assert.equal(redone.handled, true)
  assert.equal(serializeMarkdown(redone.state.doc), headingMarkdown)
})

test('targeted list commands change only the clicked list item', () => {
  const source = '- 列表一\n- 列表二'
  const { doc, state } = stateAt(source, lineContaining(parseMarkdown(source), '列表二').contentStart)
  const first = lineContaining(doc, '列表一')
  const checklist = runLine(state, source, first.contentStart, 'checklist')
  assert.equal(checklist.result.handled, true)
  const checklistDoc = checklist.next.doc
  assert.equal(checklistDoc.firstChild.type.name, 'bullet_list')
  assert.equal(checklistDoc.firstChild.child(0).attrs.checked, false)
  assert.equal(checklistDoc.firstChild.child(1).attrs.checked, null)
  assert.equal(serializeMarkdown(checklistDoc), '- [ ] 列表一\n- 列表二')

  const quote = runLine(state, source, first.contentStart, 'quote')
  assert.equal(serializeMarkdown(quote.next.doc), '* > 列表一\n* 列表二')
  const numbers = runLine(state, source, first.contentStart, 'numbers')
  assert.equal(numbers.result.handled, true)
  assert.equal(numbers.next.doc.firstChild.type.name, 'ordered_list')
  assert.equal(numbers.next.doc.firstChild.child(1).attrs.checked, null)
})

test('plain paragraph command is a no-op when already a paragraph and empty first line accepts block formats', () => {
  const { doc, state } = stateAt('文本', 1)
  const noop = runLine(state, '文本', 1, 'paragraph')
  assert.equal(noop.result.handled, false)
  assert.equal(noop.result.transaction, undefined)

  const { doc: emptyDoc, state: emptyState } = stateAt('', 1)
  for (const [command, expectedType] of [
    ['heading2', 'heading'], ['bullets', 'bullet_list'], ['checklist', 'bullet_list'], ['quote', 'blockquote'],
  ]) {
    const applied = runLine(emptyState, '', 1, command)
    assert.equal(applied.result.handled, true, command)
    assert.equal(applied.next.doc.childCount, 1)
    assert.equal(applied.next.doc.firstChild.type.name, expectedType, command)
  }
  assert.equal(serializeMarkdown(runLine(emptyState, '', 1, 'heading2').next.doc), '##')
  assert.equal(serializeMarkdown(runLine(emptyState, '', 1, 'checklist').next.doc), '- [ ]')
  assert.equal(emptyDoc.childCount, 1)
  assert.equal(serializeMarkdown(emptyDoc), '')
})

test('divider inserts a real horizontal rule at the target block and keeps trailing editing line', () => {
  const { state: emptyState } = stateAt('', 1)
  const emptyRun = runLine(emptyState, '', 1, 'divider')
  assert.equal(emptyRun.result.handled, true)
  assert.deepEqual(Array.from({ length: emptyRun.next.doc.childCount }, (_, i) => emptyRun.next.doc.child(i).type.name),
    ['horizontal_rule', 'paragraph'])
  assert.equal(serializeMarkdown(emptyRun.next.doc), '---')
  assert.equal(emptyRun.next.selection.$from.parent.type.name, 'paragraph')

  const { doc: midDoc, state: midState } = stateAt('第一行\n\n第二行', lineContaining(parseMarkdown('第一行\n\n第二行'), '第二行').contentStart)
  const midRun = runLine(midState, '第一行\n\n第二行', lineContaining(midDoc, '第二行').contentStart, 'divider')
  assert.equal(midRun.result.handled, true)
  assert.deepEqual(Array.from({ length: midRun.next.doc.childCount }, (_, i) => midRun.next.doc.child(i).type.name),
    ['paragraph', 'paragraph', 'horizontal_rule', 'paragraph'])
  assert.equal(serializeMarkdown(midRun.next.doc), '第一行\n\n第二行\n\n---')
  assert.equal(midRun.next.selection.$from.parent.type.name, 'paragraph')

  const listSource = '- 一\n- 二'
  const listDoc = parseMarkdown(listSource)
  const listState = EditorState.create({
    doc: listDoc,
    selection: TextSelection.create(listDoc, lineContaining(listDoc, '一').contentStart),
    plugins: markdownPlugins(),
  })
  const listRun = runLine(listState, listSource, lineContaining(listDoc, '一').contentStart, 'divider')
  assert.deepEqual(Array.from({ length: listRun.next.doc.childCount }, (_, i) => listRun.next.doc.child(i).type.name),
    ['bullet_list', 'horizontal_rule', 'paragraph'])
  assert.equal(serializeMarkdown(listRun.next.doc), '* 一\n* 二\n\n---')

  const quoteSource = '> 引用'
  const quoteDoc = parseMarkdown(quoteSource)
  const quoteState = EditorState.create({
    doc: quoteDoc,
    selection: TextSelection.create(quoteDoc, lineContaining(quoteDoc, '引用').contentStart),
    plugins: markdownPlugins(),
  })
  const quoteRun = runLine(quoteState, quoteSource, lineContaining(quoteDoc, '引用').contentStart, 'divider')
  assert.deepEqual(Array.from({ length: quoteRun.next.doc.childCount }, (_, i) => quoteRun.next.doc.child(i).type.name),
    ['blockquote', 'horizontal_rule', 'paragraph'])
  assert.equal(serializeMarkdown(quoteRun.next.doc), '> 引用\n\n---')

  const undone = applyHistory(midRun.next, undo)
  assert.equal(undone.handled, true)
  assert.equal(serializeMarkdown(undone.state.doc), '第一行\n\n第二行')
})

test('line menu reuses real commands and project icons, and hides actions the host cannot handle', () => {
  const labels = LINE_MENU_GROUPS.flatMap(group => group.items.map(item => item.label))
  assert.deepEqual(labels, [
    '正文', '一级标题', '二级标题', '三级标题',
    '无序列表', '有序列表', '检查项',
    '引用', '分割线',
    '附件', '子任务', '标签',
  ])
  const commands = []
  for (const item of LINE_MENU_GROUPS.flatMap(group => group.items)) {
    if (item.command) {
      assert.ok(Object.prototype.hasOwnProperty.call(markdownCommands, item.command), item.id)
      commands.push(item.command)
    }
    if (item.icon !== 'separator') assert.ok(Object.prototype.hasOwnProperty.call(icons, item.icon), item.id)
  }
  assert.deepEqual(commands, [
    'paragraph', 'heading1', 'heading2', 'heading3',
    'bullets', 'numbers', 'checklist', 'quote', 'divider',
  ])
  const active = markdownActiveState(stateAt('', 1).state)
  assert.equal(active.divider, false)
  for (const command of Object.keys(markdownCommands)) assert.equal(typeof active[command], 'boolean', command)

  assert.deepEqual(visibleLineMenuGroups().flatMap(group => group.items.map(item => item.label)), [
    '正文', '一级标题', '二级标题', '三级标题',
    '无序列表', '有序列表', '检查项',
    '引用', '分割线',
  ])
  assert.deepEqual(visibleLineMenuGroups({ attachment: true }).flatMap(group => group.items.map(item => item.label)), [
    '正文', '一级标题', '二级标题', '三级标题',
    '无序列表', '有序列表', '检查项',
    '引用', '分割线', '附件',
  ])
  assert.deepEqual(visibleLineMenuGroups({ subtask: true, tag: true })
    .flatMap(group => group.items.map(item => item.label))
    .slice(-2), ['子任务', '标签'])
})

test('divider menu icon keeps the pristine project glyph geometry', () => {
  const source = readFileSync(new URL('../../src/ui/icons/IconData.gen.cpp', import.meta.url), 'utf8')
  const component = readFileSync(new URL('../src/markdown/SeparatorIcon.vue', import.meta.url), 'utf8')
  const match = source.match(/\{"md-tl-separator-line"[^\n]*?icon\((.*?)\)icon/)
  assert.ok(match)
  const expected = match[1].match(/<path d="([^"]+)"/)?.[1]
  const actual = component.match(/<path d="([^"]+)"/)?.[1]
  assert.equal(actual, expected)
})
