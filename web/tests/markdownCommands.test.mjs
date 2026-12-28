import test from 'node:test'
import assert from 'node:assert/strict'
import { EditorState, TextSelection } from 'prosemirror-state'
import { markdownCommands, markdownActiveState, markdownPlugins } from '../src/markdown/commands.ts'
import { parseMarkdown, serializeMarkdown } from '../src/markdown/convert.ts'

function cursorState(source, pos) {
  const doc = parseMarkdown(source)
  return EditorState.create({ doc, selection: TextSelection.create(doc, pos) })
}

function selectTextState(source, startText, endText = startText) {
  const doc = parseMarkdown(source)
  let text = ''
  const positions = []
  doc.descendants((node, pos) => {
    if (!node.isText) return
    for (let index = 0; index < node.text.length; index++) {
      positions.push(pos + index)
      text += node.text[index]
    }
  })
  const start = text.indexOf(startText)
  assert.notEqual(start, -1, `missing selection start: ${startText}`)
  const endStart = text.indexOf(endText, start)
  assert.notEqual(endStart, -1, `missing selection end: ${endText}`)
  const end = endStart + endText.length - 1
  return EditorState.create({
    doc,
    selection: TextSelection.create(doc, positions[start], positions[end] + 1),
  })
}

function runCommand(state, name) {
  let next = state
  const handled = markdownCommands[name]()(next, tr => { next = next.apply(tr) })
  return { handled, state: next }
}

function markNamesAtSelection(state) {
  const names = new Set()
  state.doc.nodesBetween(state.selection.from, state.selection.to, node => {
    if (node.isText) for (const mark of node.marks) names.add(mark.type.name)
  })
  return names
}

test('paragraph and heading1..heading6 commands switch blocks and report active state', () => {
  for (let level = 1; level <= 6; level++) {
    const applied = runCommand(cursorState('标题', 2), `heading${level}`)
    assert.equal(applied.handled, true)
    assert.equal(applied.state.doc.firstChild.type.name, 'heading')
    assert.equal(applied.state.doc.firstChild.attrs.level, level)
    assert.equal(serializeMarkdown(applied.state.doc), `${'#'.repeat(level)} 标题`)
    const active = markdownActiveState(applied.state)
    assert.equal(active[`heading${level}`], true)
    assert.equal(active.headingLevel, level)
    assert.equal(active.heading, level === 2)
    assert.equal(active.paragraph, false)
    for (let other = 1; other <= 6; other++) {
      if (other !== level) assert.equal(active[`heading${other}`], false)
    }
  }

  const legacy = runCommand(cursorState('标题', 2), 'heading')
  assert.equal(legacy.handled, true)
  assert.equal(serializeMarkdown(legacy.state.doc), '## 标题')
  assert.equal(markdownActiveState(legacy.state).heading, true)
  assert.equal(markdownActiveState(legacy.state).heading2, true)

  const paragraph = runCommand(legacy.state, 'paragraph')
  assert.equal(paragraph.handled, true)
  assert.equal(paragraph.state.doc.firstChild.type.name, 'paragraph')
  assert.equal(serializeMarkdown(paragraph.state.doc), '标题')
  const active = markdownActiveState(paragraph.state)
  assert.equal(active.paragraph, true)
  assert.equal(active.headingLevel, null)
  assert.equal(active.heading, false)
  assert.equal(runCommand(cursorState('标题', 2), 'paragraph').handled, false)
})

test('bold, italic, strike, underline and inlineCode toggle structured marks', () => {
  const cases = [
    ['bold', 'strong', '**文本**'],
    ['italic', 'em', '*文本*'],
    ['strike', 'strike', '~~文本~~'],
    ['underline', 'underline', '<u>文本</u>'],
    ['inlineCode', 'code', '`文本`'],
  ]
  for (const [action, markName, markup] of cases) {
    const applied = runCommand(selectTextState('文本', '文本'), action)
    assert.equal(applied.handled, true)
    assert.equal(serializeMarkdown(applied.state.doc), markup)
    assert.ok(markNamesAtSelection(applied.state).has(markName), `${action} should add ${markName}`)
    assert.equal(markdownActiveState(applied.state)[action], true)
    const removed = runCommand(applied.state, action)
    assert.equal(removed.handled, true)
    assert.equal(serializeMarkdown(removed.state.doc), '文本')
    assert.equal(markdownActiveState(removed.state)[action], false)
  }
})

test('nested inline marks compose and toggle independently', () => {
  let state = selectTextState('文本', '文本')
  for (const action of ['bold', 'underline', 'highlight', 'inlineCode']) {
    state = runCommand(state, action).state
  }
  assert.equal(serializeMarkdown(state.doc), '**<u><mark data-color="yellow">`文本`</mark></u>**')
  let active = markdownActiveState(state)
  for (const action of ['bold', 'underline', 'highlight', 'inlineCode']) assert.equal(active[action], true)
  state = runCommand(state, 'underline').state
  state = runCommand(state, 'highlight').state
  assert.equal(serializeMarkdown(state.doc), '**`文本`**')
  active = markdownActiveState(state)
  assert.equal(active.bold, true)
  assert.equal(active.inlineCode, true)
  assert.equal(active.underline, false)
  assert.equal(active.highlight, false)
})

test('highlight color commands set validated tones, switch and toggle off', () => {
  const toneActions = [
    ['highlightYellow', 'yellow'],
    ['highlightGreen', 'green'],
    ['highlightBlue', 'blue'],
    ['highlightPink', 'pink'],
    ['highlightPurple', 'purple'],
  ]
  const tones = [
    ['highlight', 'yellow', '<mark data-color="yellow">高亮</mark>'],
    ['highlightYellow', 'yellow', '<mark data-color="yellow">高亮</mark>'],
    ['highlightGreen', 'green', '<mark data-color="green">高亮</mark>'],
    ['highlightBlue', 'blue', '<mark data-color="blue">高亮</mark>'],
    ['highlightPink', 'pink', '<mark data-color="pink">高亮</mark>'],
    ['highlightPurple', 'purple', '<mark data-color="purple">高亮</mark>'],
  ]
  for (const [action, tone, markup] of tones) {
    const applied = runCommand(selectTextState('高亮', '高亮'), action)
    assert.equal(applied.handled, true)
    assert.equal(serializeMarkdown(applied.state.doc), markup)
    const foundTones = []
    applied.state.doc.descendants(node => {
      for (const mark of node.marks) if (mark.type.name === 'highlight') foundTones.push(mark.attrs.tone)
    })
    assert.deepEqual(foundTones, [tone])
    const active = markdownActiveState(applied.state)
    assert.equal(active.highlight, true)
    assert.equal(active.highlightTone, tone)
    for (const [otherAction, otherTone] of toneActions) assert.equal(active[otherAction], otherTone === tone)
    const removed = runCommand(applied.state, action)
    assert.equal(removed.handled, true)
    assert.equal(serializeMarkdown(removed.state.doc), '高亮')
    assert.equal(markdownActiveState(removed.state).highlight, false)
    assert.equal(markdownActiveState(removed.state).highlightTone, null)
  }

  let state = runCommand(selectTextState('高亮', '高亮'), 'highlightGreen').state
  state = runCommand(state, 'highlightBlue').state
  assert.equal(serializeMarkdown(state.doc), '<mark data-color="blue">高亮</mark>')
  let highlightCount = 0
  state.doc.descendants(node => {
    for (const mark of node.marks) if (mark.type.name === 'highlight') highlightCount++
  })
  assert.equal(highlightCount, 1)
  assert.equal(markdownActiveState(state).highlightTone, 'blue')

  let spaced = runCommand(selectTextState('a 高亮 b', ' 高亮 '), 'highlightGreen').state
  assert.equal(serializeMarkdown(spaced.doc), 'a <mark data-color="green">高亮</mark> b')

  let mixed = selectTextState('==甲=={green} ==乙=={blue}', '甲', '乙')
  let mixedActive = markdownActiveState(mixed)
  assert.equal(mixedActive.highlight, true)
  assert.equal(mixedActive.highlightTone, null)
  assert.equal(mixedActive.highlightGreen, false)
  assert.equal(mixedActive.highlightBlue, false)
  mixed = runCommand(mixed, 'highlightGreen').state
  assert.equal(serializeMarkdown(mixed.doc), '<mark data-color="green">甲 乙</mark>')

  let empty = EditorState.create({ doc: parseMarkdown(''), plugins: markdownPlugins() })
  empty = runCommand(empty, 'highlightPurple').state
  assert.equal(markdownActiveState(empty).highlightPurple, true)
  assert.equal(markdownActiveState(empty).highlightTone, 'purple')
  empty = runCommand(empty, 'highlightPurple').state
  assert.equal(markdownActiveState(empty).highlight, false)
  assert.equal(markdownActiveState(empty).highlightTone, null)
})

test('inlineCode stays separate from the fenced code block command', () => {
  let state = runCommand(selectTextState('代码', '代码'), 'inlineCode').state
  assert.equal(serializeMarkdown(state.doc), '`代码`')
  assert.equal(state.doc.firstChild.type.name, 'paragraph')
  let active = markdownActiveState(state)
  assert.equal(active.inlineCode, true)
  assert.equal(active.code, false)
  state = runCommand(state, 'inlineCode').state
  assert.equal(serializeMarkdown(state.doc), '代码')

  const literal = parseMarkdown(String.raw`\+\+x\+\+`)
  let blockState = EditorState.create({ doc: literal, selection: TextSelection.create(literal, 2) })
  blockState = runCommand(blockState, 'code').state
  assert.equal(blockState.doc.firstChild.type.name, 'code_block')
  assert.equal(serializeMarkdown(blockState.doc), '```\n++x++\n```')
  active = markdownActiveState(blockState)
  assert.equal(active.code, true)
  assert.equal(active.inlineCode, false)
  assert.equal(active.paragraph, false)

  const reparsed = parseMarkdown(serializeMarkdown(blockState.doc))
  assert.equal(reparsed.firstChild.type.name, 'code_block')
  assert.equal(reparsed.textContent, '++x++')
  let reparsedMarks = 0
  reparsed.descendants(node => { reparsedMarks += node.marks.length })
  assert.equal(reparsedMarks, 0)

  blockState = runCommand(blockState, 'code').state
  assert.equal(blockState.doc.firstChild.type.name, 'paragraph')
  assert.equal(serializeMarkdown(blockState.doc), String.raw`\+\+x\+\+`)
  assert.equal(parseMarkdown(serializeMarkdown(blockState.doc)).textContent, '++x++')
})

test('list, quote and checklist commands toggle without nesting duplicates', () => {
  let state = runCommand(selectTextState('项目', '项目'), 'bullets')
  assert.equal(state.handled, true)
  assert.equal(serializeMarkdown(state.state.doc), '* 项目')
  let active = markdownActiveState(state.state)
  assert.equal(active.bullets, true)
  assert.equal(active.numbers, false)
  assert.equal(active.checklist, false)
  let toggled = runCommand(state.state, 'bullets')
  assert.equal(serializeMarkdown(toggled.state.doc), '项目')
  assert.equal(markdownActiveState(toggled.state).bullets, false)

  state = runCommand(selectTextState('项目', '项目'), 'numbers')
  assert.equal(state.handled, true)
  assert.equal(serializeMarkdown(state.state.doc), '1. 项目')
  assert.equal(markdownActiveState(state.state).numbers, true)
  assert.equal(serializeMarkdown(runCommand(state.state, 'numbers').state.doc), '项目')

  const bullets = runCommand(selectTextState('项目', '项目'), 'bullets').state
  toggled = runCommand(bullets, 'numbers')
  assert.equal(toggled.handled, true)
  assert.equal(serializeMarkdown(toggled.state.doc), '1. 项目')
  assert.equal(markdownActiveState(toggled.state).numbers, true)
  const numbers = runCommand(selectTextState('项目', '项目'), 'numbers').state
  toggled = runCommand(numbers, 'bullets')
  assert.equal(toggled.handled, true)
  assert.equal(serializeMarkdown(toggled.state.doc), '* 项目')
  assert.equal(markdownActiveState(toggled.state).bullets, true)

  const quoted = runCommand(selectTextState('引用', '引用'), 'quote')
  assert.equal(quoted.handled, true)
  assert.equal(serializeMarkdown(quoted.state.doc), '> 引用')
  assert.equal(markdownActiveState(quoted.state).quote, true)
  const lifted = runCommand(quoted.state, 'quote')
  assert.equal(lifted.handled, true)
  assert.equal(serializeMarkdown(lifted.state.doc), '引用')
  assert.equal(markdownActiveState(lifted.state).quote, false)

  const checklist = runCommand(selectTextState('项目', '项目'), 'checklist')
  assert.equal(checklist.handled, true)
  assert.equal(serializeMarkdown(checklist.state.doc), '- [ ] 项目')
  assert.equal(checklist.state.doc.firstChild.firstChild.attrs.checked, false)
  active = markdownActiveState(checklist.state)
  assert.equal(active.checklist, true)
  assert.equal(active.bullets, false)
  const uncheckedList = runCommand(checklist.state, 'checklist')
  assert.equal(uncheckedList.handled, true)
  assert.equal(serializeMarkdown(uncheckedList.state.doc), '* 项目')
  assert.equal(uncheckedList.state.doc.firstChild.firstChild.attrs.checked, null)
  assert.equal(markdownActiveState(uncheckedList.state).bullets, true)
  assert.equal(markdownActiveState(uncheckedList.state).checklist, false)

  const ordered = runCommand(selectTextState('项目', '项目'), 'numbers').state
  const orderedChecklist = runCommand(ordered, 'checklist')
  assert.equal(orderedChecklist.handled, true)
  assert.equal(serializeMarkdown(orderedChecklist.state.doc), '- [ ] 项目')
  assert.equal(orderedChecklist.state.doc.firstChild.type.name, 'bullet_list')
  assert.equal(orderedChecklist.state.doc.firstChild.firstChild.attrs.checked, false)

  assert.equal(serializeMarkdown(runCommand(checklist.state, 'bullets').state.doc), '* 项目')
  assert.equal(serializeMarkdown(runCommand(checklist.state, 'numbers').state.doc), '1. 项目')

  const multiDoc = parseMarkdown('one\n\ntwo')
  const multi = EditorState.create({ doc: multiDoc, selection: TextSelection.create(multiDoc, 1, 9) })
  const multiChecklist = runCommand(multi, 'checklist')
  assert.equal(multiChecklist.handled, true)
  assert.equal(multiChecklist.state.doc.firstChild.type.name, 'bullet_list')
  assert.equal(multiChecklist.state.doc.firstChild.childCount, 2)
  assert.equal(multiChecklist.state.doc.firstChild.child(0).attrs.checked, false)
  assert.equal(multiChecklist.state.doc.firstChild.child(1).attrs.checked, false)
  assert.equal(serializeMarkdown(multiChecklist.state.doc), '- [ ] one\n\n- [ ] two')
})

test('active state helper covers every command name and empty cursor marks', () => {
  const state = selectTextState('文本', '文本')
  const active = markdownActiveState(state)
  for (const name of Object.keys(markdownCommands)) assert.equal(typeof active[name], 'boolean', name)
  assert.equal(active.headingLevel, null)
  assert.equal(active.highlightTone, null)
  assert.equal(active.paragraph, true)
  assert.equal(active.bold, false)

  const boldCursor = cursorState('**粗体**', 1)
  assert.equal(markdownActiveState(boldCursor).bold, true)
  const greenCursor = cursorState('==绿=={green}', 1)
  const greenActive = markdownActiveState(greenCursor)
  assert.equal(greenActive.highlight, true)
  assert.equal(greenActive.highlightGreen, true)
  assert.equal(greenActive.highlightTone, 'green')
})
