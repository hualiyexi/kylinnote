import MarkdownIt, { type Delimiter, type MarkdownIt as MarkdownItInstance, type StateInline, type Token } from 'markdown-it'
import { Fragment, Node, type Mark } from 'prosemirror-model'
import { defaultMarkdownParser, defaultMarkdownSerializer, MarkdownParser, MarkdownSerializer, MarkdownSerializerState } from 'prosemirror-markdown'
import { HIGHLIGHT_TONES, markdownSchema, normalizeHighlightTone, safeMarkdownHref, type HighlightTone } from './schema.ts'

const PLUS = 43
const EQUALS = 61
const TONE_SUFFIX = new RegExp(`^\\{(${HIGHLIGHT_TONES.join('|')})\\}`)
const NATIVE_HIGHLIGHT_OPEN = /^<mark data-color="(yellow|green|blue|pink|purple)">/
const NATIVE_HIGHLIGHT_OPEN_TEXT = /<mark data-color="(?:yellow|green|blue|pink|purple)">/
const NATIVE_OPEN_ESCAPE = /<u>|<mark data-color="(?:yellow|green|blue|pink|purple)">/g

function customMarkTokenizer(state: StateInline, silent: boolean): boolean {
  if (silent) return false
  const start = state.pos
  const marker = state.src.charCodeAt(start)
  if (marker !== PLUS && marker !== EQUALS) return false
  let end = start + 1
  while (end < state.posMax && state.src.charCodeAt(end) === marker) end++
  const count = end - start
  if (count < 2) return false
  const scanned = state.scanDelims(start, true)
  const markerText = String.fromCharCode(marker)
  let remaining = count
  if (remaining % 2 === 1) {
    const literal = state.push('text', '', 0)
    literal.content = markerText
    remaining--
  }
  for (let offset = 0; offset < remaining; offset += 2) {
    const token = state.push('text', '', 0)
    token.content = markerText + markerText
    state.delimiters.push({
      marker,
      length: 0,
      token: state.tokens.length - 1,
      end: -1,
      open: scanned.can_open,
      close: scanned.can_close,
    })
  }
  state.pos = end
  return true
}

function resolveDelimiters(state: StateInline, delimiters: Delimiter[]) {
  const consumedClosers = new Set<number>()
  for (const opener of delimiters) {
    if (opener.marker !== PLUS && opener.marker !== EQUALS) continue
    if (opener.end < 0) continue
    const closer = delimiters[opener.end]
    if (!closer || closer.marker !== opener.marker) continue
    const openToken = state.tokens[opener.token]
    const closeToken = state.tokens[closer.token]
    if (!openToken || !closeToken || consumedClosers.has(closer.token)) continue
    consumedClosers.add(closer.token)
    if (opener.marker === PLUS) {
      openToken.type = 'underline_open'
      openToken.tag = 'u'
      openToken.nesting = 1
      openToken.markup = '++'
      openToken.content = ''
      closeToken.type = 'underline_close'
      closeToken.tag = 'u'
      closeToken.nesting = -1
      closeToken.markup = '++'
      closeToken.content = ''
      continue
    }
    let tone: HighlightTone = 'yellow'
    const suffixToken = state.tokens[closer.token + 1]
    if (suffixToken && suffixToken.type === 'text' && suffixToken.content) {
      const match = TONE_SUFFIX.exec(suffixToken.content)
      if (match) {
        tone = normalizeHighlightTone(match[1])
        suffixToken.content = suffixToken.content.slice(match[0].length)
      }
    }
    openToken.type = 'highlight_open'
    openToken.tag = 'mark'
    openToken.nesting = 1
    openToken.markup = '=='
    openToken.content = ''
    openToken.meta = { ...(openToken.meta || {}), tone }
    openToken.attrSet('data-color', tone)
    closeToken.type = 'highlight_close'
    closeToken.tag = 'mark'
    closeToken.nesting = -1
    closeToken.markup = tone === 'yellow' ? '==' : `=={${tone}}`
    closeToken.content = ''
  }
}

function customMarksPostProcess(state: StateInline) {
  resolveDelimiters(state, state.delimiters)
  for (const meta of state.tokens_meta) {
    if (meta && meta.delimiters) resolveDelimiters(state, meta.delimiters)
  }
}

function customMarksPlugin(md: MarkdownItInstance) {
  md.inline.ruler.before('emphasis', 'custom_marks', customMarkTokenizer)
  md.inline.ruler2.before('emphasis', 'custom_marks', customMarksPostProcess)
}

type NativeMarkKind = 'underline' | 'highlight'

interface NativeTagMatch {
  kind: NativeMarkKind
  open: boolean
  tone: HighlightTone
  raw: string
  length: number
}

function matchNativeTag(src: string, pos: number, max: number): NativeTagMatch | null {
  if (src.charCodeAt(pos) !== 60) return null
  if (pos + 3 <= max && src.startsWith('<u>', pos)) {
    return { kind: 'underline', open: true, tone: 'yellow', raw: '<u>', length: 3 }
  }
  if (pos + 4 <= max && src.startsWith('</u>', pos)) {
    return { kind: 'underline', open: false, tone: 'yellow', raw: '</u>', length: 4 }
  }
  if (pos + 7 <= max && src.startsWith('</mark>', pos)) {
    return { kind: 'highlight', open: false, tone: 'yellow', raw: '</mark>', length: 7 }
  }
  const opening = NATIVE_HIGHLIGHT_OPEN.exec(src.slice(pos, Math.min(max, pos + 64)))
  if (!opening) return null
  return {
    kind: 'highlight',
    open: true,
    tone: normalizeHighlightTone(opening[1]),
    raw: opening[0],
    length: opening[0].length,
  }
}

function nativeMarkTokenizer(state: StateInline, silent: boolean): boolean {
  const match = matchNativeTag(state.src, state.pos, state.posMax)
  if (!match) return false
  if (!silent) {
    const token = state.push('native_tag', '', 0)
    token.content = match.raw
    token.meta = { kind: match.kind, open: match.open, tone: match.tone }
  }
  state.pos += match.length
  return true
}

function styleNativeOpening(token: Token, kind: NativeMarkKind, tone: HighlightTone) {
  token.content = ''
  token.meta = kind === 'highlight' ? { tone } : null
  token.attrs = null
  if (kind === 'underline') {
    token.type = 'underline_open'
    token.tag = 'u'
    token.nesting = 1
    token.markup = '<u>'
  } else {
    token.type = 'highlight_open'
    token.tag = 'mark'
    token.nesting = 1
    token.markup = `<mark data-color="${tone}">`
    token.attrSet('data-color', tone)
  }
}

function styleNativeClosing(token: Token, kind: NativeMarkKind) {
  token.content = ''
  token.meta = null
  token.attrs = null
  if (kind === 'underline') {
    token.type = 'underline_close'
    token.tag = 'u'
    token.nesting = -1
    token.markup = '</u>'
  } else {
    token.type = 'highlight_close'
    token.tag = 'mark'
    token.nesting = -1
    token.markup = '</mark>'
  }
}

function restoreNativeLiteral(token: Token) {
  token.type = 'text'
  token.tag = ''
  token.nesting = 0
  token.markup = ''
  token.meta = null
  token.attrs = null
}

function resolveNativeTags(state: StateInline) {
  const stack: Array<{ token: Token; kind: NativeMarkKind; tone: HighlightTone }> = []
  for (const token of state.tokens) {
    if (token.type !== 'native_tag') continue
    const meta = token.meta as { kind?: unknown; open?: unknown; tone?: unknown } | null
    const kind = meta && (meta.kind === 'underline' || meta.kind === 'highlight') ? meta.kind : null
    if (!kind) {
      restoreNativeLiteral(token)
      continue
    }
    const open = meta!.open === true
    const tone = normalizeHighlightTone(meta!.tone)
    if (open) {
      stack.push({ token, kind, tone })
      continue
    }
    const top = stack[stack.length - 1]
    if (!top || top.kind !== kind) continue
    stack.pop()
    styleNativeOpening(top.token, top.kind, top.tone)
    styleNativeClosing(token, kind)
  }
  for (const token of state.tokens) {
    if (token.type === 'native_tag') restoreNativeLiteral(token)
  }
}

function nativeTagsPlugin(md: MarkdownItInstance) {
  md.inline.ruler.before('emphasis', 'native_marks', nativeMarkTokenizer)
  md.inline.ruler2.before('emphasis', 'native_marks', resolveNativeTags)
}

const tokenizer = new MarkdownIt('default', { html: false, linkify: true })
  .disable('table')
  .use(customMarksPlugin)
  .use(nativeTagsPlugin)

const tokens = {
  ...defaultMarkdownParser.tokens,
  image: { ignore: true, noCloseToken: true },
  s: { mark: 'strike' },
  underline: { mark: 'underline' },
  highlight: {
    mark: 'highlight',
    getAttrs(token: Token) {
      const meta = token.meta as { tone?: unknown } | null
      return { tone: normalizeHighlightTone(meta && meta.tone) }
    },
  },
}
const parser = new MarkdownParser(markdownSchema, tokenizer, tokens)

const defaultBulletList = defaultMarkdownSerializer.nodes.bullet_list
type SerializerNodes = ConstructorParameters<typeof MarkdownSerializer>[0]
type SerializerMarks = ConstructorParameters<typeof MarkdownSerializer>[1]
type SerializerOptions = NonNullable<ConstructorParameters<typeof MarkdownSerializer>[2]>
interface MarkdownSerializerStateConstructor {
  new (nodes: SerializerNodes, marks: SerializerMarks, options: SerializerOptions): MarkdownSerializerState
}
const BaseSerializerState = MarkdownSerializerState as unknown as MarkdownSerializerStateConstructor

class MarkdownSaveState extends BaseSerializerState {
  private activeTextMarks: readonly Mark[] = []

  constructor(nodes: SerializerNodes, marks: SerializerMarks, options: SerializerOptions) {
    super(nodes, marks, options)
  }

  render(node: Node, parent: Node, index: number) {
    this.activeTextMarks = node.isText ? node.marks : []
    super.render(node, parent, index)
  }

  esc(str: string, startOfLine = false): string {
    let escaped = super.esc(str, startOfLine)
    const active = new Set(this.activeTextMarks.map(mark => mark.type.name))
    const hasUnderlineOpen = escaped.includes('<u>')
    const hasHighlightOpen = NATIVE_HIGHLIGHT_OPEN_TEXT.test(escaped)
    escaped = escaped.replace(NATIVE_OPEN_ESCAPE, '\\$&')
    if (active.has('underline') || hasUnderlineOpen) escaped = escaped.replace(/<\/u>/g, '\\</u>')
    if (active.has('highlight') || hasHighlightOpen) escaped = escaped.replace(/<\/mark>/g, '\\</mark>')
    // Keep literal shorthand delimiters inert while still accepting them as input.
    escaped = escaped.replace(/[+=]{2,}/g, run => run.replace(/[+=]/g, '\\$&'))
    return escaped
  }

  output(): string {
    return (this as unknown as { out: string }).out
  }
}

class MarkdownSaveSerializer extends MarkdownSerializer {
  serialize(content: Node, options: { tightLists?: boolean } = {}): string {
    const state = new MarkdownSaveState(this.nodes, this.marks, { ...this.options, ...options })
    state.renderContent(content)
    return state.output()
  }
}

const serializer = new MarkdownSaveSerializer({
  ...defaultMarkdownSerializer.nodes,
  bullet_list(state, node, parent, index) {
    let hasChecklist = false
    node.forEach(item => { if (item.attrs.checked !== null) hasChecklist = true })
    if (!hasChecklist) {
      defaultBulletList(state, node, parent, index)
      return
    }
    state.renderList(node, state.repeat(' ', 6), itemIndex => {
      const item = node.child(itemIndex)
      return item.attrs.checked === null ? '- ' : `- [${item.attrs.checked ? 'x' : ' '}] `
    })
  },
}, {
  ...defaultMarkdownSerializer.marks,
  strike: { open: '~~', close: '~~', mixable: true, expelEnclosingWhitespace: true },
  underline: { open: '<u>', close: '</u>', mixable: true },
  highlight: {
    open(_state, mark) {
      return `<mark data-color="${normalizeHighlightTone(mark.attrs.tone)}">`
    },
    close: '</mark>',
    mixable: true,
  },
})

function stripInlinePrefix(paragraph: Node, length: number): Fragment {
  const children: Node[] = []
  let remaining = length
  paragraph.content.forEach(child => {
    if (!remaining) {
      children.push(child)
      return
    }
    if (child.isText) {
      const text = child.text || ''
      if (text.length <= remaining) {
        remaining -= text.length
      } else {
        children.push(child.cut(remaining))
        remaining = 0
      }
    } else {
      children.push(child)
    }
  })
  return Fragment.fromArray(children)
}

function asChecklistItem(node: Node): Node | null {
  if (node.type.name !== 'list_item' || node.childCount !== 1) return null
  const paragraph = node.firstChild
  if (!paragraph || paragraph.type.name !== 'paragraph') return null
  const match = /^\[([ xX])\]\s+/.exec(paragraph.textContent)
  if (!match) return null
  const content = paragraph.type.create(paragraph.attrs, stripInlinePrefix(paragraph, match[0].length), paragraph.marks)
  return node.type.create({ ...node.attrs, checked: match[1].toLowerCase() === 'x' }, content, node.marks)
}

function normalized(node: Node): Node[] {
  if (node.isText) {
    const marks = node.marks.filter(mark => mark.type.name !== 'link' || safeMarkdownHref(mark.attrs.href))
    return [marks.length === node.marks.length ? node : node.mark(marks)]
  }
  if (node.isLeaf) return [node]
  if (node.type.name === 'list_item') {
    const checklist = asChecklistItem(node)
    if (checklist) return normalized(checklist)
  }
  const children: Node[] = []
  node.content.forEach(child => children.push(...normalized(child)))
  return [node.type.create(node.attrs, Fragment.fromArray(children), node.marks)]
}

export function parseMarkdown(markdown: string): Node {
  return normalized(parser.parse(markdown || ''))[0]
}

export function serializeMarkdown(document: Node): string {
  // Dropped inline nodes (for example an image) must not leave an unstable
  // trailing space that changes again on the next parse/serialize round trip.
  return serializer.serialize(document, { tightLists: true }).replace(/[ \t]+$/, '')
}
