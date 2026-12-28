import { readFileSync } from 'node:fs'
import { fileURLToPath } from 'node:url'
import { iconIds } from './src/icons.ts'

const source = fileURLToPath(new URL('../src/ui/icons/IconData.gen.cpp', import.meta.url))

// Only the checked-in IconEntry table is input, never task content or network data.
// Keep graphics in a single SVG sprite so repeated rows share the same definitions.
export function iconSprite() {
  const missing = new Set(iconIds)
  const symbols = []
  const record = /^    \{"([\w-]+)", "([\d. -]+)", ("(?:\\.|[^"\\])*"), R"icon\((.*)\)icon", (true|false)\},$/gm
  for (const [, id, box, attrs, svg, mono] of readFileSync(source, 'utf8').matchAll(record)) {
    if (!missing.delete(id)) continue
    // The native 'more' entry carries a CSS rule. Use SVG presentation attributes
    // instead of weakening the page's CSP for an inline stylesheet.
    const body = svg.replace('<style>#more .st0{fill-rule:evenodd;clip-rule:evenodd}</style>', '')
      .replace('class="st0"', 'fill-rule="evenodd" clip-rule="evenodd"')
      // A few native file-type glyphs carry a no-op blend declaration. Drop the
      // attribute instead of allowing arbitrary inline styles through the CSP gate.
      .replace(/\sstyle="mix-blend-mode:passthrough"/g, '')
    const root = mono === 'true' ? 'fill="currentColor"' : JSON.parse(attrs)
    if (/<(script|style|foreignObject)|\s(on\w+|style|href)=/i.test(body + root)) throw Error(`Unsupported icon: ${id}`)
    symbols.push(`<symbol id="kl-${id}" viewBox="${box}" ${root}>${body}</symbol>`)
  }
  if (missing.size) throw Error(`Missing native icons: ${[...missing].join(', ')}`)
  return `<svg class="icon-sprite" aria-hidden="true" width="0" height="0">${symbols.join('')}</svg>`
}

export default {
  name: 'native-icon-sprite',
  buildStart() { this.addWatchFile(source) },
  transformIndexHtml(html) { return html.replace('<body>', () => '<body>' + iconSprite()) },
}
