import { TextSelection } from 'prosemirror-state'
import type { Command, EditorState, SelectionBookmark, Transaction } from 'prosemirror-state'
import type { Node as ProseMirrorNode } from 'prosemirror-model'

export interface LineBlock {
  node: ProseMirrorNode
  /** Position directly before the textblock node. */
  pos: number
  contentStart: number
  contentEnd: number
}

export interface LineTarget {
  /** Bookmark at the start of the editable line block, used for commands. */
  blockBookmark: SelectionBookmark
  /** Bookmark at the hovered/caret position, used to align the plus on soft-wrapped lines. */
  lineBookmark: SelectionBookmark
}

export interface ResolvedLineTarget {
  block: LineBlock
  linePos: number
}

export interface LineCommandRun {
  handled: boolean
  transaction?: Transaction
  targetPos?: number
}

function blockInfo(node: ProseMirrorNode, pos: number): LineBlock {
  return { node, pos, contentStart: pos + 1, contentEnd: pos + 1 + node.content.size }
}

function findFirstTextblock(node: ProseMirrorNode, nodePos: number): LineBlock | null {
  if (node.isTextblock) return blockInfo(node, nodePos)
  let found: LineBlock | null = null
  node.forEach((child, offset) => {
    if (found) return
    found = findFirstTextblock(child, nodePos + 1 + offset)
  })
  return found
}

function findLastTextblock(node: ProseMirrorNode, nodePos: number): LineBlock | null {
  if (node.isTextblock) return blockInfo(node, nodePos)
  let found: LineBlock | null = null
  node.forEach((child, offset) => {
    const next = findLastTextblock(child, nodePos + 1 + offset)
    if (next) found = next
  })
  return found
}

/**
 * Resolve any document position to the editable textblock containing or nearest
 * to it. Handles empty paragraphs, positions between blocks, list items,
 * blockquotes and code blocks.
 */
export function lineBlockAt(doc: ProseMirrorNode, pos: number): LineBlock | null {
  const clamped = Math.max(0, Math.min(doc.content.size, pos))
  const $pos = doc.resolve(clamped)
  for (let depth = $pos.depth; depth > 0; depth--) {
    const node = $pos.node(depth)
    if (node.isTextblock) return blockInfo(node, $pos.before(depth))
  }
  if ($pos.nodeAfter) {
    const after = findFirstTextblock($pos.nodeAfter, clamped)
    if (after) return after
  }
  if ($pos.nodeBefore) {
    const before = findLastTextblock($pos.nodeBefore, clamped - $pos.nodeBefore.nodeSize)
    if (before) return before
  }
  return findFirstTextblock(doc, -1)
}

export function createLineTarget(doc: ProseMirrorNode, pos: number): LineTarget | null {
  const block = lineBlockAt(doc, pos)
  if (!block) return null
  const linePos = Math.max(block.contentStart, Math.min(block.contentEnd, pos))
  try {
    return {
      blockBookmark: TextSelection.create(doc, block.contentStart).getBookmark(),
      lineBookmark: TextSelection.create(doc, linePos).getBookmark(),
    }
  } catch (_error) {
    return null
  }
}

export function lineTargetFromSelection(state: EditorState): LineTarget | null {
  return createLineTarget(state.doc, state.selection.from)
}

export function resolveLineTarget(doc: ProseMirrorNode, target: LineTarget): ResolvedLineTarget | null {
  try {
    const blockSelection = target.blockBookmark.resolve(doc)
    const block = lineBlockAt(doc, blockSelection.from)
    if (!block) return null
    let linePos = blockSelection.from
    try {
      const lineSelection = target.lineBookmark.resolve(doc)
      linePos = Math.max(block.contentStart, Math.min(block.contentEnd, lineSelection.from))
    } catch (_error) {
      linePos = block.contentStart
    }
    return { block, linePos }
  } catch (_error) {
    return null
  }
}

/**
 * Run a ProseMirror command against the target line. When the target is not the
 * line containing the current selection, the command gets a target selection
 * without changing the document; its transaction is returned for dispatch so
 * selection, undo history and normal update handling stay in one transaction.
 */
export function runLineCommand(state: EditorState, target: LineTarget, command: Command): LineCommandRun {
  const resolved = resolveLineTarget(state.doc, target)
  if (!resolved) return { handled: false }
  const current = lineBlockAt(state.doc, state.selection.from)
  let commandState = state
  if (!current || current.pos !== resolved.block.pos) {
    try {
      commandState = state.apply(state.tr.setSelection(TextSelection.create(state.doc, resolved.block.contentStart)))
    } catch (_error) {
      return { handled: false }
    }
  }
  let transaction: Transaction | undefined
  const handled = command(commandState, tr => { transaction = tr })
  if (!handled || !transaction) return { handled: false }
  return { handled: true, transaction, targetPos: resolved.block.pos }
}
