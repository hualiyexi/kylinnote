import { baseKeymap, chainCommands, lift, setBlockType, toggleMark, wrapIn } from 'prosemirror-commands'
import { history, redo, undo } from 'prosemirror-history'
import { inputRules, InputRule, textblockTypeInputRule, undoInputRule, wrappingInputRule } from 'prosemirror-inputrules'
import { keymap } from 'prosemirror-keymap'
import { liftListItem, sinkListItem, splitListItem, wrapInList } from 'prosemirror-schema-list'
import { TextSelection } from 'prosemirror-state'
import type { Command, EditorState, Selection, Transaction } from 'prosemirror-state'
import type { MarkType, Node as ProseMirrorNode, ResolvedPos } from 'prosemirror-model'
import { markdownSchema, normalizeHighlightTone, safeMarkdownHref, type HighlightTone } from './schema.ts'

const { marks, nodes } = markdownSchema

function markInputRule(
  match: RegExp,
  mark: MarkType,
  options: {
    attrs?: (groups: RegExpMatchArray) => Record<string, unknown> | null
    rejectAsteriskPrefix?: boolean
  } = {},
) {
  return new InputRule(match, (state, groups, start, end) => {
    if (state.selection.$from.marks().some(item => item.type === marks.code)) return null
    if (options.rejectAsteriskPrefix) {
      const $start = state.doc.resolve(start)
      if ($start.parentOffset > 0 && $start.parent.textBetween($start.parentOffset - 1, $start.parentOffset) === '*') return null
    }
    const text = groups[1]
    if (!text) return null
    const attributes = options.attrs ? options.attrs(groups) : undefined
    if (attributes === null) return null
    const node = state.schema.text(text, [mark.create(attributes)])
    const tr = state.tr.replaceWith(start, end, node)
    // Continue typing outside the just-completed mark.
    tr.setStoredMarks([])
    return tr
  })
}

const checklistInputRule = new InputRule(/^\[([ xX])\]\s$/, (state, match, start, end) => {
  const $start = state.doc.resolve(start)
  for (let depth = $start.depth; depth > 0; --depth) {
    const item = $start.node(depth)
    if (item.type !== nodes.list_item) continue
    const checked = match[1].toLowerCase() === 'x'
    return state.tr.delete(start, end).setNodeMarkup($start.before(depth), null, { ...item.attrs, checked })
  }
  return null
})

interface AncestorInfo {
  node: ProseMirrorNode
  depth: number
  pos: number
}

interface ListItemInfo {
  node: ProseMirrorNode
  pos: number
}

function findAncestor($pos: ResolvedPos, predicate: (node: ProseMirrorNode) => boolean): AncestorInfo | null {
  for (let depth = $pos.depth; depth > 0; depth--) {
    const node = $pos.node(depth)
    if (predicate(node)) return { node, depth, pos: $pos.before(depth) }
  }
  return null
}

function listItemsBetween(doc: ProseMirrorNode, from: number, to: number): ListItemInfo[] {
  const found = new Map<number, ProseMirrorNode>()
  const start = Math.max(0, Math.min(from, doc.content.size))
  const end = Math.max(start, Math.min(to, doc.content.size))
  const $start = doc.resolve(start)
  for (let depth = $start.depth; depth > 0; depth--) {
    const node = $start.node(depth)
    if (node.type === nodes.list_item) {
      found.set($start.before(depth), node)
      break
    }
  }
  if (end > start) {
    doc.nodesBetween(start, end, (node, pos) => {
      if (node.type === nodes.list_item) found.set(pos, node)
    })
  }
  return Array.from(found.entries()).map(([pos, node]) => ({ pos, node }))
}

function selectionListItems(doc: ProseMirrorNode, selection: Selection): ListItemInfo[] {
  return listItemsBetween(doc, selection.from, selection.to)
}

function setItemsChecked(tr: Transaction, items: ListItemInfo[], checked: boolean | null) {
  for (const item of items) {
    if (item.node.attrs.checked === checked) continue
    tr.setNodeMarkup(item.pos, null, { ...item.node.attrs, checked })
  }
}

function clearListChecks(tr: Transaction, list: AncestorInfo) {
  let pos = list.pos + 1
  list.node.forEach(child => {
    if (child.type === nodes.list_item && child.attrs.checked !== null) {
      tr.setNodeMarkup(pos, null, { ...child.attrs, checked: null })
    }
    pos += child.nodeSize
  })
}

function toggleList(kind: 'bullet_list' | 'ordered_list'): Command {
  const listType = nodes[kind]
  return (state, dispatch) => {
    const list = findAncestor(state.selection.$from, node => node.type === nodes.bullet_list || node.type === nodes.ordered_list)
    if (!list) return wrapInList(listType)(state, dispatch)
    const currentIsBullet = list.node.type === nodes.bullet_list
    const targetIsBullet = kind === 'bullet_list'
    if (currentIsBullet && targetIsBullet) {
      const items = selectionListItems(state.doc, state.selection)
      if (items.some(item => item.node.attrs.checked !== null)) {
        if (dispatch) {
          const tr = state.tr
          setItemsChecked(tr, items, null)
          dispatch(tr.scrollIntoView())
        }
        return true
      }
      return liftListItem(nodes.list_item)(state, dispatch)
    }
    if (!currentIsBullet && !targetIsBullet) {
      return liftListItem(nodes.list_item)(state, dispatch)
    }
    if (dispatch) {
      const tr = state.tr
      if (targetIsBullet) {
        tr.setNodeMarkup(list.pos, nodes.bullet_list, { tight: list.node.attrs.tight })
      } else {
        tr.setNodeMarkup(list.pos, nodes.ordered_list, { order: 1, tight: list.node.attrs.tight })
      }
      clearListChecks(tr, list)
      dispatch(tr.scrollIntoView())
    }
    return true
  }
}

const toggleChecklist: Command = (state, dispatch) => {
  const list = findAncestor(state.selection.$from, node => node.type === nodes.bullet_list || node.type === nodes.ordered_list)
  if (!list) {
    return wrapInList(nodes.bullet_list)(state, dispatch && (tr => {
      const from = tr.mapping.map(state.selection.from)
      const to = tr.mapping.map(state.selection.to)
      setItemsChecked(tr, listItemsBetween(tr.doc, from, to), false)
      dispatch(tr.scrollIntoView())
    }))
  }
  if (dispatch) {
    const items = selectionListItems(state.doc, state.selection)
    const allChecklist = items.length > 0 && items.every(item => item.node.attrs.checked !== null)
    const tr = state.tr
    if (list.node.type === nodes.ordered_list) {
      tr.setNodeMarkup(list.pos, nodes.bullet_list, { tight: list.node.attrs.tight })
    }
    setItemsChecked(tr, items, allChecklist ? null : false)
    dispatch(tr.scrollIntoView())
  }
  return true
}

const toggleQuote: Command = (state, dispatch) => {
  const quote = findAncestor(state.selection.$from, node => node.type === nodes.blockquote)
  if (quote) return lift(state, dispatch)
  return wrapIn(nodes.blockquote)(state, dispatch)
}

function headingCommand(level: number): Command {
  return setBlockType(nodes.heading, { level })
}

const toggleCodeBlock: Command = (state, dispatch) => {
  if (state.selection.$from.parent.type === nodes.code_block) {
    return setBlockType(nodes.paragraph)(state, dispatch)
  }
  return setBlockType(nodes.code_block)(state, dispatch)
}

export const insertDivider: Command = (state, dispatch) => {
  const $from = state.selection.$from
  let textblockDepth = 0
  for (let depth = $from.depth; depth > 0; depth--) {
    if ($from.node(depth).isTextblock) {
      textblockDepth = depth
      break
    }
  }
  if (!textblockDepth) return false
  let topDepth = textblockDepth
  while (topDepth > 1) topDepth--
  if (topDepth < 1) return false
  const topNode = $from.node(topDepth)
  const topBefore = $from.before(topDepth)
  const topAfter = $from.after(topDepth)
  const emptyTopParagraph = topDepth === textblockDepth && topNode.type === nodes.paragraph && topNode.content.size === 0
  if (!dispatch) return true

  const rule = nodes.horizontal_rule.create()
  const tr = state.tr
  let rulePos: number
  if (emptyTopParagraph) {
    tr.replaceWith(topBefore, topAfter, rule)
    rulePos = topBefore
  } else {
    rulePos = topAfter
    tr.insert(rulePos, rule)
  }
  const afterRule = rulePos + rule.nodeSize
  let nextTextPos = -1
  tr.doc.descendants((node, pos) => {
    if (nextTextPos >= 0) return false
    if (node.isTextblock && pos >= afterRule) {
      nextTextPos = pos + 1
      return false
    }
    return true
  })
  if (nextTextPos < 0) {
    tr.insert(afterRule, nodes.paragraph.create())
    nextTextPos = afterRule + 1
  }
  tr.setSelection(TextSelection.create(tr.doc, nextTextPos))
  dispatch(tr.scrollIntoView())
  return true
}

function markApplies(state: EditorState, type: MarkType): boolean {
  for (const range of state.selection.ranges) {
    let allowed = false
    state.doc.nodesBetween(range.$from.pos, range.$to.pos, node => {
      if (!allowed && node.inlineContent && node.type.allowsMarkType(type)) allowed = true
    })
    if (!allowed) {
      for (let depth = range.$from.depth; depth > 0; depth--) {
        const node = range.$from.node(depth)
        if (node.inlineContent) {
          allowed = node.type.allowsMarkType(type)
          break
        }
      }
    }
    if (!allowed) return false
  }
  return true
}

function rangeAllHighlightTone(doc: ProseMirrorNode, from: number, to: number, tone: HighlightTone): boolean {
  let found = false
  let mismatch = false
  doc.nodesBetween(from, to, (node, pos) => {
    if (mismatch || !node.isText) return
    const start = Math.max(0, from - pos)
    const end = Math.min(node.nodeSize, to - pos)
    const selected = (node.text || '').slice(start, end)
    if (!selected.trim()) return
    const mark = marks.highlight.isInSet(node.marks)
    if (!mark || normalizeHighlightTone(mark.attrs.tone) !== tone) {
      mismatch = true
      return false
    }
    found = true
  })
  return found && !mismatch
}

function toggleHighlight(tone: HighlightTone): Command {
  const type = marks.highlight
  return (state, dispatch) => {
    if (!markApplies(state, type)) return false
    if (dispatch) {
      if (state.selection.empty) {
        const current = type.isInSet(state.storedMarks || state.selection.$from.marks())
        if (current && normalizeHighlightTone(current.attrs.tone) === tone) {
          dispatch(state.tr.removeStoredMark(type))
        } else {
          dispatch(state.tr.addStoredMark(type.create({ tone })))
        }
      } else {
        const ranges = state.selection.ranges
        const remove = ranges.every(range => rangeAllHighlightTone(state.doc, range.$from.pos, range.$to.pos, tone))
        const tr = state.tr
        for (const range of ranges) {
          const fromPos = range.$from.pos
          const toPos = range.$to.pos
          if (remove) {
            tr.removeMark(fromPos, toPos, type)
          } else {
            let from = fromPos
            let to = toPos
            const startNode = range.$from.nodeAfter
            const endNode = range.$to.nodeBefore
            const lead = startNode && startNode.isText && startNode.text ? /^\s*/.exec(startNode.text) : null
            const trail = endNode && endNode.isText && endNode.text ? /\s*$/.exec(endNode.text) : null
            from += lead ? lead[0].length : 0
            to -= trail ? trail[0].length : 0
            if (from < to) tr.addMark(from, to, type.create({ tone }))
          }
        }
        dispatch(tr.scrollIntoView())
      }
    }
    return true
  }
}

const splitList = splitListItem(nodes.list_item)

export const splitMarkdownListItem: Command = (state, dispatch) => {
  const $from = state.selection.$from
  const checked = $from.depth >= 2 && $from.node(-1).type === nodes.list_item
    ? $from.node(-1).attrs.checked as boolean | null
    : null
  return splitList(state, dispatch && (tr => {
    if (checked !== null) {
      const $after = tr.selection.$from
      for (let depth = $after.depth; depth > 0; --depth) {
        const item = $after.node(depth)
        if (item.type !== nodes.list_item) continue
        tr.setNodeMarkup($after.before(depth), null, { ...item.attrs, checked: false })
        break
      }
    }
    dispatch(tr)
  }))
}

export function markdownPlugins() {
  return [
    inputRules({ rules: [
      markInputRule(/\*\*([^*\n]+)\*\*$/, marks.strong),
      markInputRule(/~~([^~\n]+)~~$/, marks.strike),
      markInputRule(/\+\+([^+\n]+)\+\+$/, marks.underline),
      markInputRule(/==([^=\n]+)==$/, marks.highlight),
      markInputRule(/`([^`\n]+)`$/, marks.code),
      markInputRule(/\*([^*\n]+)\*$/, marks.em, { rejectAsteriskPrefix: true }),
      markInputRule(/\[([^\]]+)\]\(([^)\s]+)\)$/, marks.link, {
        attrs: groups => {
          const href = safeMarkdownHref(groups[2])
          return href ? { href } : null
        },
      }),
      textblockTypeInputRule(/^(#{1,6})\s$/, nodes.heading, match => ({ level: match[1].length })),
      wrappingInputRule(/^\s*>\s$/, nodes.blockquote),
      wrappingInputRule(/^\s*[-+*]\s$/, nodes.bullet_list),
      wrappingInputRule(/^(\d+)\.\s$/, nodes.ordered_list, match => ({ order: Number(match[1]) })),
      checklistInputRule,
    ] }),
    keymap({
      Enter: splitMarkdownListItem,
      Tab: sinkListItem(nodes.list_item),
      'Shift-Tab': liftListItem(nodes.list_item),
      'Mod-[': liftListItem(nodes.list_item),
      'Mod-]': sinkListItem(nodes.list_item),
      'Mod-b': toggleMark(marks.strong),
      'Mod-i': toggleMark(marks.em),
      'Mod-u': toggleMark(marks.underline),
      'Mod-e': toggleMark(marks.code),
      'Mod-Shift-x': toggleMark(marks.strike),
      'Mod-Shift-h': toggleHighlight('yellow'),
      'Mod-z': chainCommands(undoInputRule, undo),
      'Mod-y': redo,
      'Shift-Mod-z': redo,
    }),
    keymap(baseKeymap),
    history(),
  ]
}

export const markdownCommands = {
  bold: () => toggleMark(marks.strong),
  italic: () => toggleMark(marks.em),
  strike: () => toggleMark(marks.strike),
  underline: () => toggleMark(marks.underline),
  highlight: () => toggleHighlight('yellow'),
  highlightYellow: () => toggleHighlight('yellow'),
  highlightGreen: () => toggleHighlight('green'),
  highlightBlue: () => toggleHighlight('blue'),
  highlightPink: () => toggleHighlight('pink'),
  highlightPurple: () => toggleHighlight('purple'),
  inlineCode: () => toggleMark(marks.code),
  code: () => toggleCodeBlock,
  heading: () => headingCommand(2),
  paragraph: () => setBlockType(nodes.paragraph),
  heading1: () => headingCommand(1),
  heading2: () => headingCommand(2),
  heading3: () => headingCommand(3),
  heading4: () => headingCommand(4),
  heading5: () => headingCommand(5),
  heading6: () => headingCommand(6),
  bullets: () => toggleList('bullet_list'),
  numbers: () => toggleList('ordered_list'),
  quote: () => toggleQuote,
  checklist: () => toggleChecklist,
  divider: () => insertDivider,
} satisfies Record<string, () => Command>

export type MarkdownCommandName = keyof typeof markdownCommands

export type MarkdownActiveState = Record<MarkdownCommandName, boolean> & {
  headingLevel: number | null
  highlightTone: HighlightTone | null
}

function activeHighlightInfo(state: EditorState): { has: boolean; tone: HighlightTone | null } {
  const type = marks.highlight
  if (state.selection.empty) {
    const mark = type.isInSet(state.storedMarks || state.selection.$from.marks())
    return { has: !!mark, tone: mark ? normalizeHighlightTone(mark.attrs.tone) : null }
  }
  const tones = new Set<HighlightTone>()
  state.doc.nodesBetween(state.selection.from, state.selection.to, node => {
    if (!node.isText) return
    const mark = type.isInSet(node.marks)
    if (mark) tones.add(normalizeHighlightTone(mark.attrs.tone))
  })
  if (!tones.size) return { has: false, tone: null }
  if (tones.size > 1) return { has: true, tone: null }
  return { has: true, tone: Array.from(tones)[0] }
}

export function markdownActiveState(state: EditorState): MarkdownActiveState {
  const { $from } = state.selection
  const headingLevel = $from.parent.type === nodes.heading ? Number($from.parent.attrs.level) : null
  const list = findAncestor($from, node => node.type === nodes.bullet_list || node.type === nodes.ordered_list)
  const inBullet = !!list && list.node.type === nodes.bullet_list
  const inOrdered = !!list && list.node.type === nodes.ordered_list
  const inChecklist = findAncestor($from, node => node.type === nodes.list_item && node.attrs.checked !== null) !== null
  const inQuote = findAncestor($from, node => node.type === nodes.blockquote) !== null
  const highlightInfo = activeHighlightInfo(state)
  const markActive = (type: MarkType): boolean => {
    if (state.selection.empty) return !!type.isInSet(state.storedMarks || $from.marks())
    return state.doc.rangeHasMark(state.selection.from, state.selection.to, type)
  }
  const active: Record<MarkdownCommandName, boolean> = {
    bold: markActive(marks.strong),
    italic: markActive(marks.em),
    strike: markActive(marks.strike),
    underline: markActive(marks.underline),
    highlight: highlightInfo.has,
    highlightYellow: highlightInfo.tone === 'yellow',
    highlightGreen: highlightInfo.tone === 'green',
    highlightBlue: highlightInfo.tone === 'blue',
    highlightPink: highlightInfo.tone === 'pink',
    highlightPurple: highlightInfo.tone === 'purple',
    inlineCode: markActive(marks.code),
    code: $from.parent.type === nodes.code_block,
    heading: headingLevel === 2,
    paragraph: $from.parent.type === nodes.paragraph,
    heading1: headingLevel === 1,
    heading2: headingLevel === 2,
    heading3: headingLevel === 3,
    heading4: headingLevel === 4,
    heading5: headingLevel === 5,
    heading6: headingLevel === 6,
    bullets: inBullet && !inChecklist,
    numbers: inOrdered && !inChecklist,
    quote: inQuote,
    checklist: inChecklist,
    divider: false,
  }
  return { ...active, headingLevel, highlightTone: highlightInfo.tone }
}
