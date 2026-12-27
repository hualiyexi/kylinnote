#!/usr/bin/env node
/**
 * Chrome 78 CSS compatibility gate for KylinList WebUI.
 *
 * Ported from fojian-ai/scripts/check-css-compat.mjs with parser hardening:
 * - Scans .css/.scss/.sass/.less/.styl files and <style> blocks in .vue SFCs,
 *   reporting exact file:line of the original source file.
 * - Strips block comments (multi-line aware, position preserving) and string
 *   literals before matching so `content: "gap: 1px"` or commented-out CSS never
 *   triggers false positives, while SCSS `//` comments are only stripped for
 *   preprocessor syntaxes (never corrupting `https://` or `url(...)`).
 * - Property rules match CSS declarations only (followed by `:`), excluding
 *   hyphenated custom/vendor/longhand names (`grid-gap`, `--gap`, `-webkit-gap`).
 * - Structural rule (flex containing block + abspos with inset child) uses the
 *   subject compound selector classes and tracks containing-block ancestors.
 *
 * Exemptions: none for unsupported CSS syntax rules. Only the structural
 * heuristic accepts an explicit `css-compat-ignore` comment inside the matched
 * CSS rule body (same contract as the reference repo).
 *
 * Usage:
 *   node scripts/check-css-compat.mjs [file-or-dir ...]   # default: src/
 *   node scripts/check-css-compat.mjs --json [paths ...]  # machine-readable
 *
 * Exit codes: 0 = clean, 1 = Chrome 78 incompatible CSS found, 2 = invalid target.
 */
import { readdirSync, readFileSync, statSync } from 'node:fs'
import { extname, join, relative, resolve, sep } from 'node:path'
import { fileURLToPath } from 'node:url'

const SCRIPT_DIR = fileURLToPath(new URL('.', import.meta.url))
export const WEB_ROOT = resolve(SCRIPT_DIR, '..')
export const DEFAULT_TARGET = join(WEB_ROOT, 'src')

/** @typedef {'property'|'function'|'pseudo'|'at-rule'|'structure'} FeatureKind */
/**
 * @typedef {Object} Rule
 * @property {string} name
 * @property {FeatureKind} kind
 * @property {RegExp} pattern
 * @property {string} supportedIn
 * @property {string} suggestion
 */

/** Verified against Chrome 78 (78.0.3904.108) runtime behavior. */
/** @type {Rule[]} */
export const RULES = [
  // ---- Properties ----
  {
    name: 'gap (flexbox)',
    kind: 'property',
    // grid `gap` works in Chrome 66, flex `gap` only in Chrome 84. Without full
    // cascade resolution a `gap` declaration cannot be proven grid-only here.
    pattern: /(?<![A-Za-z0-9_-])gap\s*:/g,
    supportedIn: 'Chrome 66（grid gap）/ Chrome 84（flex gap；Chrome 78 flex 下实测间距为 0）',
    suggestion: 'flex 容器改用 margin 间距（如 .x > * + * { margin-left: 12px }，首项去边距）。',
  },
  {
    name: 'row-gap',
    kind: 'property',
    pattern: /(?<![A-Za-z0-9_-])row-gap\s*:/g,
    supportedIn: 'Chrome 66（grid row-gap）/ Chrome 84（flex row-gap）',
    suggestion: 'flex 布局改用 margin-bottom / margin-top 间距；纯 grid 若确需行列间距可写 grid-row-gap。',
  },
  {
    name: 'column-gap',
    kind: 'property',
    pattern: /(?<![A-Za-z0-9_-])column-gap\s*:/g,
    supportedIn: 'Chrome 1（多列布局）/ Chrome 66（grid）/ Chrome 84（flex）',
    suggestion: 'flex 横向间距改用子项 margin-left / margin-right（不要依赖 flex column-gap）。',
  },
  {
    name: 'aspect-ratio',
    kind: 'property',
    pattern: /(?<![A-Za-z0-9_-])aspect-ratio\s*:/g,
    supportedIn: 'Chrome 88',
    suggestion: '用 padding-top/padding-bottom 百分比技巧维持宽高比，或显式宽高。',
  },
  {
    name: 'inset',
    kind: 'property',
    pattern: /(?<![A-Za-z0-9_-])inset\s*:/g,
    supportedIn: 'Chrome 87',
    suggestion: '拆分为 top / right / bottom / left 四个属性。',
  },
  {
    name: 'accent-color',
    kind: 'property',
    pattern: /(?<![A-Za-z0-9_-])accent-color\s*:/g,
    supportedIn: 'Chrome 93',
    suggestion: '使用默认控件颜色或自定义外观（appearance 需写 -webkit-appearance 前缀）。',
  },
  {
    name: 'content-visibility',
    kind: 'property',
    pattern: /(?<![A-Za-z0-9_-])content-visibility\s*:/g,
    supportedIn: 'Chrome 85',
    suggestion: '移除该渲染优化属性。',
  },
  {
    name: 'text-underline-offset',
    kind: 'property',
    pattern: /(?<![A-Za-z0-9_-])text-underline-offset\s*:/g,
    supportedIn: 'Chrome 87',
    suggestion: '移除或使用基础 text-decoration。',
  },
  {
    name: 'text-decoration-thickness',
    kind: 'property',
    pattern: /(?<![A-Za-z0-9_-])text-decoration-thickness\s*:/g,
    supportedIn: 'Chrome 87',
    suggestion: '移除或使用基础 text-decoration。',
  },
  {
    name: 'overflow-wrap: anywhere',
    kind: 'property',
    pattern: /(?:overflow-wrap|word-wrap)\s*:\s*anywhere\b/g,
    supportedIn: 'Chrome 80（Chrome 78 实测该声明被直接丢弃，回退为 normal 导致长文本不折行）',
    suggestion: '改用 overflow-wrap: break-word（Chrome 1+）或 word-break: break-word。',
  },
  {
    name: 'overflow: clip',
    kind: 'property',
    pattern: /(?<![A-Za-z0-9_-])overflow(?:-[xy])?\s*:\s*clip\b/g,
    supportedIn: 'Chrome 90（Chrome 78 实测解析失败）',
    suggestion: '改用 overflow: hidden。',
  },
  {
    name: 'appearance（缺 -webkit- 前缀）',
    kind: 'property',
    pattern: /(?<![A-Za-z0-9_-])appearance\s*:/g,
    supportedIn: 'Chrome 84（Chrome 78 仅识别 -webkit-appearance）',
    suggestion: '写成 -webkit-appearance: ... 与 appearance: ... 两行（前缀行在前）。',
  },
  {
    name: '逻辑方向盒模型简写（margin/padding/inset-block|inline）',
    kind: 'property',
    pattern: /(?<![A-Za-z0-9_-])(?:margin|padding|inset)-(?:block|inline)(?:-start|-end)?\s*:/g,
    supportedIn: 'Chrome 87（Chrome 78 实测解析失败）',
    suggestion: '拆成物理方向 top / right / bottom / left 属性（中文界面为横向书写模式）。',
  },
  {
    name: '逻辑边框圆角简写（border-start/end-*-radius）',
    kind: 'property',
    pattern: /(?<![A-Za-z0-9_-])border-(?:start|end)-(?:start|end)-radius\s*:/g,
    supportedIn: 'Chrome 89（Chrome 78 实测解析失败）',
    suggestion: '改用 border-top-left-radius / border-top-right-radius 等物理圆角属性。',
  },
  {
    name: 'scrollbar-width',
    kind: 'property',
    pattern: /(?<![A-Za-z0-9_-])scrollbar-width\s*:/g,
    supportedIn: 'Chrome 121（Chrome 78 实测解析失败）',
    suggestion: 'Chromium 78 下请用 ::-webkit-scrollbar 伪元素自定义滚动条（或移除该声明）。',
  },

  // ---- Functions ----
  {
    name: 'clamp()',
    kind: 'function',
    pattern: /(?<![A-Za-z0-9_-])clamp\s*\(/gi,
    supportedIn: 'Chrome 79',
    suggestion: '改用固定值 / calc() 或媒体查询断点切换。',
  },
  {
    name: 'min()（CSS 数学函数）',
    kind: 'function',
    pattern: /(?<![A-Za-z0-9_-])min\s*\(/gi,
    supportedIn: 'Chrome 79',
    suggestion: '改用固定值、百分比或 calc()（注意 JS 的 Math.min 不在 CSS 扫描范围）。',
  },
  {
    name: 'max()（CSS 数学函数）',
    kind: 'function',
    pattern: /(?<![A-Za-z0-9_-])max\s*\(/gi,
    supportedIn: 'Chrome 79',
    suggestion: '改用固定值、百分比或 calc()。',
  },

  // ---- Pseudo classes ----
  {
    name: ':has()',
    kind: 'pseudo',
    pattern: /:has\s*\(/g,
    supportedIn: 'Chrome 105',
    suggestion: '用 JavaScript 运行时状态类替代。',
  },
  {
    name: ':is()',
    kind: 'pseudo',
    pattern: /:is\s*\(/g,
    supportedIn: 'Chrome 88',
    suggestion: '展开为逗号分隔的完整选择器。',
  },
  {
    name: ':where()',
    kind: 'pseudo',
    pattern: /:where\s*\(/g,
    supportedIn: 'Chrome 88',
    suggestion: '展开为逗号选择器，并手动核对展开后的特异性差异。',
  },
  {
    name: ':focus-visible',
    kind: 'pseudo',
    pattern: /:focus-visible\b/g,
    supportedIn: 'Chrome 86',
    suggestion: '改用 :focus（鼠标点击的焦点描边风险用专用 class 或容器逻辑处理，不要依赖 Chrome 78 不识别的 :not(:focus-visible) 嵌套）。',
  },

  // ---- At-rules ----
  {
    name: '@layer',
    kind: 'at-rule',
    pattern: /@layer\b/g,
    supportedIn: 'Chrome 99',
    suggestion: '通过选择器优先级和加载顺序控制层叠。',
  },
  {
    name: '@container',
    kind: 'at-rule',
    pattern: /@container\b/g,
    supportedIn: 'Chrome 105',
    suggestion: '改用媒体查询 @media。',
  },
]

const STYLE_EXTENSIONS = new Set(['.css', '.scss', '.sass', '.less', '.styl'])
const PREPROCESSOR_EXTENSIONS = new Set(['.scss', '.sass', '.less', '.styl'])
const VUE_EXTENSION = '.vue'
const PREPROCESSOR_LANGS = new Set(['scss', 'sass', 'less', 'styl'])
const VOID_TAGS = new Set([
  'area', 'base', 'br', 'col', 'embed', 'hr', 'img', 'input', 'link',
  'meta', 'param', 'source', 'track', 'wbr',
])

/**
 * Recursively collect style and Vue files, sorted for deterministic reports.
 * @param {string} dir
 * @param {string[]} [acc]
 */
export function collectFiles(dir, acc = []) {
  const entries = readdirSync(dir, { withFileTypes: true })
  for (const entry of entries) {
    const full = join(dir, entry.name)
    if (entry.isDirectory()) {
      if (entry.name === 'node_modules' || entry.name === 'dist' || entry.name === '.git') continue
      collectFiles(full, acc)
    } else if (entry.isFile()) {
      const ext = extname(entry.name).toLowerCase()
      if (STYLE_EXTENSIONS.has(ext) || ext === VUE_EXTENSION) acc.push(full)
    }
  }
  return acc.sort((a, b) => a.localeCompare(b, 'en'))
}

/**
 * Extract <style> blocks from Vue SFCs with exact 0-based line offset of body start
 * (number of '\n' characters before the first character inside `m[1]`).
 * For plain style files returns a single segment with lineOffset 0.
 * @param {string} content
 * @param {string} ext
 * @returns {{ code: string, lineOffset: number, isPreprocessor: boolean }[]}
 */
export function extractStyleSegments(content, ext) {
  if (ext !== VUE_EXTENSION) {
    return [{ code: content, lineOffset: 0, isPreprocessor: PREPROCESSOR_EXTENSIONS.has(ext) }]
  }
  const segments = []
  const re = /<style\b([^>]*)>([\s\S]*?)<\/style\s*>/gi
  let m
  while ((m = re.exec(content)) !== null) {
    const attrs = m[1] || ''
    const code = m[2]
    const bodyStart = m.index + m[0].indexOf(code, attrs.length)
    const lineOffset = countNewlines(content, bodyStart)
    const langMatch = /\blang\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s>]+))/i.exec(attrs)
    const lang = langMatch ? (langMatch[1] ?? langMatch[2] ?? langMatch[3] ?? '').toLowerCase() : ''
    segments.push({ code, lineOffset, isPreprocessor: PREPROCESSOR_LANGS.has(lang) })
  }
  return segments
}

function countNewlines(text, end) {
  let count = 0
  for (let i = 0; i < end && i < text.length; i++) if (text.charCodeAt(i) === 10) count++
  return count
}

/**
 * Remove comments and string literal contents while preserving exact string length
 * and line breaks (replaced with spaces / quotes retained). This guarantees:
 * - Line numbers and brace offsets never drift.
 * - `content: "gap: 1px"` or `/* inset: 0 *\/` never produce false positives.
 * - `//` comments are stripped only for SCSS/Less/Sass/Stylus and only when outside
 *   strings and not part of `://` (e.g. https:// URLs are still inside strings or
 *   url(...) tokens, but guard `:` anyway).
 */
export function maskCss(source, isPreprocessor = false) {
  let out = ''
  let i = 0
  let quote = ''
  while (i < source.length) {
    const ch = source[i]
    const next = source[i + 1]
    if (quote) {
      if (ch === '\\' && i + 1 < source.length) {
        out += ch === '\n' ? '\n' : ' '
        out += next === '\n' ? '\n' : ' '
        i += 2
        continue
      }
      if (ch === quote) {
        quote = ''
        out += ch
      } else {
        out += ch === '\n' ? '\n' : ' '
      }
      i++
      continue
    }
    if (ch === '"' || ch === "'") {
      quote = ch
      out += ch
      i++
      continue
    }
    if (ch === '/' && next === '*') {
      out += '  '
      i += 2
      while (i < source.length && !(source[i] === '*' && source[i + 1] === '/')) {
        out += source[i] === '\n' ? '\n' : ' '
        i++
      }
      if (i < source.length) {
        out += '  '
        i += 2
      }
      continue
    }
    if (isPreprocessor && ch === '/' && next === '/' && (i === 0 || source[i - 1] !== ':')) {
      while (i < source.length && source[i] !== '\n') {
        out += ' '
        i++
      }
      continue
    }
    out += ch
    i++
  }
  return out
}

/** Parse declarations in a rule body (semicolons inside parens/quotes respected). */
function parseDeclarations(body) {
  /** @type {Map<string, string>} */
  const props = new Map()
  let depth = 0
  let start = 0
  const chunks = []
  for (let i = 0; i <= body.length; i++) {
    const ch = body[i]
    if (ch === '(') depth++
    else if (ch === ')') depth = Math.max(0, depth - 1)
    if ((ch === ';' && depth === 0) || i === body.length) {
      chunks.push({ text: body.slice(start, i), offset: start })
      start = i + 1
    }
  }
  for (const { text } of chunks) {
    const colon = text.indexOf(':')
    if (colon === -1) continue
    const prop = text.slice(0, colon).trim().toLowerCase()
    const value = text.slice(colon + 1).trim().toLowerCase()
    if (prop && !prop.startsWith('@')) props.set(prop, value)
  }
  return props
}

/**
 * Parse leaf CSS rules (unwrapping @media/@supports/@keyframes etc.).
 * Line numbers are exact file lines (baseLine + newlines before selector token).
 * `hostClasses` are the subject classes owning a pseudo-element when
 * `pseudoElement` is set (for `::before`/`::after` rules, the pseudo-element's
 * containing block is its originating element, not the outer flex container).
 * @typedef {{ line: number, selector: string, classes: string[], hostClasses: string[], pseudoElement: string, props: Map<string,string>, rawBody: string }} CssRule
 */
export function parseLeafRules(rawCss, baseLine, isPreprocessor = false) {
  const css = maskCss(rawCss, isPreprocessor)
  /** @type {CssRule[]} */
  const rules = []

  const lineOf = absoluteIndex => baseLine + countNewlines(css, absoluteIndex) + 1

  const walk = (from, to) => {
    let i = from
    while (i < to) {
      // Skip whitespace/semicolons between rules
      while (i < to && /[\s;]/.test(css[i])) i++
      if (i >= to) return
      const open = css.indexOf('{', i)
      if (open === -1 || open >= to) return
      // Ignore stray top-level closing braces
      const closeBraceBefore = css.lastIndexOf('}', open)
      const nextSemi = css.lastIndexOf(';', open)
      const segmentStart = Math.max(closeBraceBefore, nextSemi, i - 1) + 1
      const selStart = skipWhitespaceForward(css, segmentStart, open)
      const selector = css.slice(selStart, open).replace(/\s+/g, ' ').trim()
      let depth = 1
      let j = open + 1
      while (j < to && depth > 0) {
        if (css[j] === '{') depth++
        else if (css[j] === '}') depth--
        j++
      }
      const bodyEnd = depth === 0 ? j - 1 : to
      if (selector.startsWith('@')) {
        // Only recurse into block grouping at-rules (@media, @supports, @layer,
        // @container, @scope, @keyframes steps); keyframe selectors like `from`/`50%`
        // have no classes anyway so recursion is harmless.
        if (!selector.startsWith('@font-face') && !selector.startsWith('@page')) {
          walk(open + 1, bodyEnd)
        }
      } else if (selector) {
        const props = parseDeclarations(css.slice(open + 1, bodyEnd))
        const peMatch = /(::[a-zA-Z-]+|:(?:before|after|first-line|first-letter))\s*$/i.exec(selector)
        const pseudoElement = peMatch ? peMatch[1].toLowerCase() : ''
        const hostSelector = pseudoElement ? selector.slice(0, peMatch.index).trim() : selector
        const hostClasses = extractSubjectClasses(hostSelector)
        rules.push({
          line: lineOf(selStart),
          selector,
          classes: hostClasses,
          hostClasses,
          pseudoElement,
          props,
          rawBody: rawCss.slice(open + 1, bodyEnd),
        })
      }
      i = j
    }
  }
  walk(0, css.length)
  return rules
}

function skipWhitespaceForward(text, from, to) {
  let i = from
  while (i < to && /\s/.test(text[i])) i++
  return i
}

/**
 * Extract class names from the subject (rightmost) compound selector only, so
 * `.parent .child { display: flex }` marks `.child` (not `.parent`) as a flex box.
 * @param {string} selector
 * @returns {string[]}
 */
export function extractSubjectClasses(selector) {
  // Strip pseudo classes/functions like :hover, :not(...), ::before so attribute
  // strings or functional pseudo arguments cannot leak fake combinators/classes.
  let cleaned = selector.replace(/\(\s*["'][^"']*["']\s*\)/g, '()')
  const parts = cleaned.split(/\s*(?:[>+~]|\s)\s*/)
  const subject = parts[parts.length - 1] || ''
  const classes = []
  const clsRe = /\.([A-Za-z_][\w-]*)/g
  let cm
  while ((cm = clsRe.exec(subject)) !== null) classes.push(cm[1])
  return Array.from(new Set(classes))
}

/** Extract static and literal :class tokens from a template element attribute string. */
export function extractClassTokens(attrsText) {
  const tokens = new Set()
  const attrRe = /([\w@:.-]+)\s*=\s*(?:"([^"]*)"|'([^']*)')/g
  let am
  while ((am = attrRe.exec(attrsText)) !== null) {
    const name = am[1]
    const value = am[2] !== undefined ? am[2] : am[3]
    if (name === 'class') {
      for (const t of value.split(/\s+/)) if (t) tokens.add(t)
    } else if (name === ':class' || name === 'v-bind:class') {
      const itemRe = /['"]([A-Za-z_][\w-]*)['"]|[{,]\s*'?([A-Za-z_][\w-]*)'?\s*:/g
      let im
      while ((im = itemRe.exec(value)) !== null) tokens.add(im[1] || im[2])
    }
  }
  return Array.from(tokens)
}

const displayIsFlex = display => display === 'flex' || display === 'inline-flex'
const isPositionedValue = pos => pos === 'relative' || pos === 'absolute' || pos === 'fixed' || pos === 'sticky'

/**
 * Scan one in-memory source file and return issues.
 * @param {string} relFile - slash-separated relative path for reporting
 * @param {string} content
 * @param {string} ext - lowercase extension including dot
 */
export function scanContent(relFile, content, ext) {
  /** @type {Object[]} */
  const issues = []
  const segments = extractStyleSegments(content, ext)
  const file = relFile.replace(/\\/g, '/')

  for (const seg of segments) {
    const masked = maskCss(seg.code, seg.isPreprocessor)
    const lines = masked.split('\n')
    const rawLines = seg.code.split('\n')
    for (let i = 0; i < lines.length; i++) {
      const line = lines[i].replace(/<!--.*?-->/g, '')
      for (const rule of RULES) {
        const re = new RegExp(rule.pattern.source, rule.pattern.flags)
        let m
        while ((m = re.exec(line)) !== null) {
          issues.push({
            file,
            line: seg.lineOffset + i + 1,
            feature: rule.name,
            kind: rule.kind,
            supportedIn: rule.supportedIn,
            suggestion: rule.suggestion,
            source: (rawLines[i] || '').trim(),
          })
          if (m.index === re.lastIndex) re.lastIndex++
        }
      }
    }
  }

  if (ext === VUE_EXTENSION) structuralScan(file, content, segments, issues)
  issues.sort((a, b) => a.file.localeCompare(b.file, 'en') || a.line - b.line || a.feature.localeCompare(b.feature, 'en'))
  return issues
}

function structuralScan(file, content, styleSegments, issues) {
  const tplMatch = /<template[^>]*>([\s\S]*)<\/template>/i.exec(content)
  if (!tplMatch || styleSegments.length === 0) return

  /** @type {CssRule[]} */
  const allRules = []
  for (const seg of styleSegments) {
    allRules.push(...parseLeafRules(seg.code, seg.lineOffset, seg.isPreprocessor))
  }

  // Merge matching rules in source order (simple cascade approximation; later
  // rules override earlier ones per property), plus inline style declarations.
  const mergedProps = (classes, inlineStyle) => {
    /** @type {Map<string, string>} */
    const props = new Map()
    const set = new Set(classes)
    for (const r of allRules) {
      if (r.pseudoElement) continue
      if (r.classes.some(c => set.has(c))) {
        for (const [k, v] of r.props) props.set(k, v)
      }
    }
    if (inlineStyle) {
      for (const [k, v] of parseDeclarations(inlineStyle)) props.set(k, v)
    }
    return props
  }
  const isFlexContainer = props => displayIsFlex(props.get('display'))
  const isPositioned = props => isPositionedValue(props.get('position'))
  const isAbsposInset = props => {
    if (props.get('position') !== 'absolute' && props.get('position') !== 'fixed') return false
    if (props.get('display') === 'none') return false
    return ['top', 'right', 'bottom', 'left'].some(p => props.has(p) && props.get(p) !== 'auto')
  }

  // Strip HTML comments in template so commented-out markup is not analyzed.
  const template = tplMatch[1].replace(/<!--[\s\S]*?-->/g, match => match.replace(/[^\n]/g, ' '))
  const openOrCloseTagRe = /<(\/?)([a-zA-Z][a-zA-Z0-9-]*)((?:"[^"]*"|'[^']*'|[^"'>])*)>/g
  /** @type {{ classes: string[], inlineStyle: string, tag: string, props: Map<string,string> }[]} */
  const stack = []
  const reported = new Set()
  let m
  while ((m = openOrCloseTagRe.exec(template)) !== null) {
    const closing = m[1] === '/'
    const tagName = m[2].toLowerCase()
    const selfClosed = /\/\s*$/.test(m[3])
    if (closing) {
      if (!VOID_TAGS.has(tagName)) {
        for (let k = stack.length - 1; k >= 0; k--) {
          if (stack[k].tag === tagName) {
            stack.length = k
            break
          }
        }
      }
      continue
    }
    const classes = extractClassTokens(m[3])
    const inlineMatch = /(?:^|\s)style\s*=\s*(?:"([^"]*)"|'([^']*)')/.exec(m[3])
    const inlineStyle = inlineMatch ? (inlineMatch[1] ?? inlineMatch[2] ?? '') : ''
    const props = mergedProps(classes, inlineStyle)
    const ownFlex = isFlexContainer(props)
    const selfPositioned = isPositioned(props)

    for (const r of allRules) {
      if (!r.classes.some(c => classes.includes(c))) continue
      if (!isAbsposInset(r.props)) continue
      if (/css-compat-ignore/.test(r.rawBody)) continue
      let isFlexContainingBlock = false
      if (r.pseudoElement) {
        if (selfPositioned) isFlexContainingBlock = ownFlex
        else {
          for (let k = stack.length - 1; k >= 0; k--) {
            const frame = stack[k]
            if (isPositioned(frame.props)) {
              isFlexContainingBlock = isFlexContainer(frame.props)
              break
            }
          }
        }
      } else {
        // Nearest positioned ancestor is the containing block for absolute/fixed.
        for (let k = stack.length - 1; k >= 0; k--) {
          const frame = stack[k]
          if (isPositioned(frame.props)) {
            isFlexContainingBlock = isFlexContainer(frame.props)
            break
          }
        }
      }
      if (!isFlexContainingBlock) continue
      const key = `${r.line}`
      if (reported.has(key)) continue
      reported.add(key)
      const insets = ['top', 'right', 'bottom', 'left'].filter(p => r.props.has(p))
      issues.push({
        file,
        line: r.line,
        feature: 'flex 容器内的 abspos+inset 定位子元素',
        kind: 'structure',
        supportedIn: 'Chrome 78 名义支持，但老旧双核/早期内核存在 flex 包含块下 abspos inset 吞失/静态位置漂移（参照仓实机踩坑规则）',
        suggestion: '改流内堆叠（容器 flex-direction:column，间距走 padding/margin，margin-top:auto 压底）；确需保留须人工核对并在规则体内加 css-compat-ignore',
        source: `${r.selector} { position: ${r.props.get('position')}; ${insets.join('/')} }`,
      })
    }
    if (!VOID_TAGS.has(tagName) && !selfClosed) {
      stack.push({ classes, inlineStyle, tag: tagName, props })
    }
  }
}

/**
 * Scan a list of absolute file paths.
 * @param {string[]} files
 */
export function scanFiles(files, root = WEB_ROOT) {
  const issues = []
  for (const file of files) {
    const ext = extname(file).toLowerCase()
    const content = readFileSync(file, 'utf8')
    const rel = relative(root, file).split(sep).join('/')
    issues.push(...scanContent(rel.startsWith('..') ? file : rel, content, ext))
  }
  return issues
}

const KIND_LABELS = {
  property: '属性',
  function: '函数',
  pseudo: '伪类',
  'at-rule': '@规则',
  structure: '结构',
}

export function formatReport(issues, filesCount) {
  const lines = []
  lines.push(`Chrome 78 CSS compatibility check (${filesCount} files)`)
  if (issues.length === 0) {
    lines.push('OK: no Chrome 78 incompatible CSS features found.')
    return lines.join('\n')
  }
  const byFile = new Map()
  for (const iss of issues) {
    if (!byFile.has(iss.file)) byFile.set(iss.file, [])
    byFile.get(iss.file).push(iss)
  }
  lines.push(`FAIL: ${issues.length} issue(s) in ${byFile.size} file(s):`)
  for (const [file, fileIssues] of byFile) {
    lines.push('')
    lines.push(file)
    for (const iss of fileIssues) {
      lines.push(`  ${file}:${iss.line} [${KIND_LABELS[iss.kind] || iss.kind}] ${iss.feature} (${iss.supportedIn})`)
      lines.push(`    源码: ${iss.source}`)
      lines.push(`    建议: ${iss.suggestion}`)
    }
  }
  lines.push('')
  lines.push('注意：CSS 现代特性不会被构建工具自动降级，必须在源码层面改为 Chrome 78 可用写法。')
  return lines.join('\n')
}

export function main(argv = process.argv.slice(2)) {
  const args = argv.filter(a => a !== '--json')
  const asJson = argv.includes('--json')
  const targets = args.length ? args.map(p => resolve(p)) : [DEFAULT_TARGET]

  const files = []
  try {
    for (const target of targets) {
      const st = statSync(target)
      if (st.isDirectory()) {
        files.push(...collectFiles(target))
      } else if (st.isFile()) {
        files.push(target)
      } else {
        throw new Error(`not a regular file or directory: ${target}`)
      }
    }
  } catch (error) {
    console.error(`check-css-compat: 扫描目标不存在或不可读 - ${error.message}`)
    process.exitCode = 2
    return
  }

  const issues = scanFiles(files)
  if (asJson) {
    console.log(JSON.stringify({ files: files.length, issues }, null, 2))
  } else {
    console.log(formatReport(issues, files.length))
  }
  process.exitCode = issues.length === 0 ? 0 : 1
}

const invokedAs = process.argv[1] ? resolve(process.argv[1]) : ''
if (invokedAs && fileURLToPath(import.meta.url) === invokedAs) {
  main()
}
