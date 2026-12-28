import { Schema, type MarkSpec, type NodeSpec } from 'prosemirror-model'
import { schema as commonmarkSchema } from 'prosemirror-markdown'

// Keep links local and inert unless they use a protocol the application can
// deliberately open. Existing kl:<task-uuid> links remain application links.
export function safeMarkdownHref(value: unknown): string {
  if (typeof value !== 'string') return ''
  const href = value.trim()
  if (!href || /[\u0000-\u0020]/.test(href)) return ''
  if (/^https?:\/\//i.test(href) || /^mailto:/i.test(href)) return href
  if (/^kl:[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/i.test(href)) return href
  return ''
}

export const HIGHLIGHT_TONES = ['yellow', 'green', 'blue', 'pink', 'purple'] as const
export type HighlightTone = (typeof HIGHLIGHT_TONES)[number]
export const DEFAULT_HIGHLIGHT_TONE: HighlightTone = 'yellow'

export function normalizeHighlightTone(value: unknown): HighlightTone {
  if (typeof value === 'string') {
    const tone = value.trim().toLowerCase()
    if ((HIGHLIGHT_TONES as readonly string[]).indexOf(tone) !== -1) return tone as HighlightTone
  }
  return DEFAULT_HIGHLIGHT_TONE
}

const listItem: NodeSpec = {
  ...commonmarkSchema.spec.nodes.get('list_item'),
  attrs: { checked: { default: null } },
  toDOM(node) {
    if (node.attrs.checked === null) return ['li', 0]
    const checked = node.attrs.checked === true
    return ['li', { class: 'md-checklist-item', 'data-checked': checked ? 'true' : 'false' },
      ['span', { class: 'md-check-box', contenteditable: 'false', role: 'checkbox', 'aria-checked': checked ? 'true' : 'false' }, checked ? '✓' : ''],
      ['div', { class: 'md-check-content' }, 0]]
  },
}

const link: MarkSpec = {
  ...commonmarkSchema.spec.marks.get('link'),
  toDOM(node) {
    const href = safeMarkdownHref(node.attrs.href)
    if (!href) return ['span', 0]
    const attrs: Record<string, string> = { href }
    if (node.attrs.title) attrs.title = node.attrs.title
    if (/^https?:\/\//i.test(href)) {
      attrs.target = '_blank'
      attrs.rel = 'noopener noreferrer'
    }
    return ['a', attrs, 0]
  },
}

const strike: MarkSpec = {
  parseDOM: [{ tag: 's' }, { tag: 'del' }, { tag: 'strike' }],
  toDOM: () => ['s', 0],
}

const underline: MarkSpec = {
  parseDOM: [{ tag: 'u' }, { tag: 'ins' }],
  toDOM: () => ['u', 0],
}

const highlight: MarkSpec = {
  attrs: { tone: { default: DEFAULT_HIGHLIGHT_TONE } },
  parseDOM: [{
    tag: 'mark',
    getAttrs(node) {
      const element = node as HTMLElement
      return { tone: normalizeHighlightTone(element.getAttribute('data-highlight')) }
    },
  }],
  toDOM(node) {
    const tone = normalizeHighlightTone(node.attrs.tone)
    return ['mark', {
      'data-highlight': tone,
      class: `md-highlight md-highlight-${tone}`,
    }, 0]
  },
}

// Images never create a network-backed <img>. The schema keeps the inline
// content expressions compatible, while the parser drops image tokens and any
// programmatically supplied image is rendered as its plain alt text.
const inertImage: NodeSpec = {
  ...commonmarkSchema.spec.nodes.get('image'),
  parseDOM: [],
  toDOM: node => ['span', { class: 'md-image-placeholder' }, node.attrs.alt || '图片'],
}

// Keep the code mark last so it stays innermost in serialized output. That
// lets the inline-code serializer skip escaping while surrounding custom marks
// (underline/highlight) still use their delimiters.
const marks = commonmarkSchema.spec.marks
  .update('link', link)
  .addToEnd('strike', strike)
  .addToEnd('underline', underline)
  .addToEnd('highlight', highlight)
  .addToEnd('code', commonmarkSchema.spec.marks.get('code')!)

export const markdownSchema = new Schema({
  nodes: commonmarkSchema.spec.nodes.update('image', inertImage).update('list_item', listItem),
  marks,
})
