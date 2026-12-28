import test from 'node:test'
import assert from 'node:assert/strict'
import { EditorState, TextSelection } from 'prosemirror-state'
import { redo, undo } from 'prosemirror-history'
import { markdownPlugins, splitMarkdownListItem } from '../src/markdown/commands.ts'
import { markdownSchema } from '../src/markdown/schema.ts'
import { parseMarkdown, serializeMarkdown } from '../src/markdown/convert.ts'

function editorWithText(source = '') {
  const doc = source ? parseSource(source) : markdownSchema.nodes.doc.createAndFill()
  const state = EditorState.create({ doc, plugins: markdownPlugins() })
  const view = {
    state,
    composing: false,
    dispatch(tr) { this.state = this.state.apply(tr) },
  }
  return view
}

function parseSource(source) {
  const paragraph = markdownSchema.nodes.paragraph.create(null, source ? markdownSchema.text(source) : undefined)
  return markdownSchema.nodes.doc.create(null, paragraph)
}

function type(view, text) {
  const plugin = view.state.plugins.find(item => item.spec.isInputRules)
  for (const ch of text) {
    const from = view.state.selection.from
    const to = view.state.selection.to
    const handled = plugin.props.handleTextInput(view, from, to, ch)
    if (!handled) view.dispatch(view.state.tr.insertText(ch, from, to))
  }
}

test('typing bold delimiters never lets italic consume an intermediate asterisk', () => {
  const view = editorWithText()
  type(view, '**粗体**')
  const output = serializeMarkdown(view.state.doc)
  assert.equal(output, '**粗体**')
  let strong = 0
  let emphasis = 0
  view.state.doc.descendants(node => {
    for (const mark of node.marks) {
      if (mark.type.name === 'strong') ++strong
      if (mark.type.name === 'em') ++emphasis
    }
  })
  assert.equal(strong, 1)
  assert.equal(emphasis, 0)
})

test('typing dash then checkbox marker turns the current list item into a checklist', () => {
  const view = editorWithText()
  type(view, '- [ ] 检查项')
  const list = view.state.doc.firstChild
  assert.equal(list.type.name, 'bullet_list')
  assert.equal(list.firstChild.attrs.checked, false)
  assert.equal(list.firstChild.textContent, '检查项')
  assert.equal(serializeMarkdown(view.state.doc), '- [ ] 检查项')
})

test('history undo and redo restore the structured inline mark', () => {
  const view = editorWithText()
  type(view, '**撤销**')
  const strong = () => {
    let found = false
    view.state.doc.descendants(node => {
      if (node.marks.some(mark => mark.type.name === 'strong')) found = true
    })
    return found
  }
  assert.equal(strong(), true)
  assert.equal(undo(view.state, tr => view.dispatch(tr)), true)
  assert.equal(strong(), false)
  assert.equal(redo(view.state, tr => view.dispatch(tr)), true)
  assert.equal(strong(), true)
})

test('splitting a checked item keeps the old state and starts the next item unchecked', () => {
  const doc = parseMarkdown('- [x] 已完成')
  const paragraph = doc.firstChild.firstChild.firstChild
  const state = EditorState.create({
    doc,
    selection: TextSelection.atEnd(doc),
    plugins: markdownPlugins(),
  })
  const view = { state, dispatch(tr) { this.state = this.state.apply(tr) } }
  assert.equal(paragraph.textContent, '已完成')
  assert.equal(splitMarkdownListItem(view.state, tr => view.dispatch(tr)), true)
  const list = view.state.doc.firstChild
  assert.equal(list.childCount, 2)
  assert.equal(list.firstChild.attrs.checked, true)
  assert.equal(list.lastChild.attrs.checked, false)
  assert.equal(serializeMarkdown(view.state.doc), '- [x] 已完成\n- [ ]')
})

test('typing underline and highlight delimiters creates structured marks saved as native tags', () => {
  const underline = editorWithText()
  type(underline, '++下划++')
  assert.equal(serializeMarkdown(underline.state.doc), '<u>下划</u>')
  let underlineMarks = 0
  underline.state.doc.descendants(node => {
    if (node.marks.some(mark => mark.type.name === 'underline')) underlineMarks++
  })
  assert.equal(underlineMarks, 1)

  const highlight = editorWithText()
  type(highlight, '==高亮==')
  assert.equal(serializeMarkdown(highlight.state.doc), '<mark data-color="yellow">高亮</mark>')
  let highlightMarks = 0
  highlight.state.doc.descendants(node => {
    if (node.marks.some(mark => mark.type.name === 'highlight' && mark.attrs.tone === 'yellow')) highlightMarks++
  })
  assert.equal(highlightMarks, 1)
})
