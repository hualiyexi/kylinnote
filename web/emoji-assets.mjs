// Generates the offline colour emoji sprite from one pinned Twemoji release.
//
//   node --experimental-strip-types emoji-assets.mjs --archive <twemoji-v14.0.2.tar.gz> --root <extracted-dir>
//
// The archive is untrusted input: pass the path of an already extracted copy, nothing inside it is executed.
// The script only reads assets/svg/*.svg, package.json and LICENSE-GRAPHICS, and writes into src/assets/emoji/:
//   twemoji-sprite.svg  single <symbol> sprite, embedded into the JS bundle via ?raw (no runtime requests)
//   manifest.json       provenance plus per-entry hashes, verified by tests/emoji.test.mjs
//   LICENSE-GRAPHICS    upstream CC-BY-4.0 license text, copied verbatim
//   NOTICE.txt          attribution required by CC-BY-4.0
import { createHash } from 'node:crypto'
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs'
import { basename, dirname, join, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'

// Pinned upstream: twitter/twemoji v14.0.2 (annotated tag -> commit). Do not bump without re-recording the hashes.
const UPSTREAM = {
  project: 'Twemoji',
  version: '14.0.2',
  repository: 'https://github.com/twitter/twemoji',
  tag: 'v14.0.2',
  commit: '7a3dad4a4da30497093dab22eafba135f02308e1',
  tagObject: '3842717316973e82d972597308acfd8b4ddd9a27',
  archiveUrl: 'https://api.github.com/repos/twitter/twemoji/tarball/v14.0.2',
  archiveSha256: '70dd6eb73b11701992752bc73309dd9687d007b53a1ff8ff39735dbc8d151ad6',
  copyright: 'Twitter, Inc and other contributors',
  license: 'CC-BY-4.0',
  licenseFile: 'LICENSE-GRAPHICS',
  licenseUrl: 'https://creativecommons.org/licenses/by/4.0/',
}

const here = dirname(fileURLToPath(import.meta.url))
const outputDir = join(here, 'src', 'assets', 'emoji')
const sha256 = text => createHash('sha256').update(text).digest('hex')

// Only plain vector shapes with presentation attributes make it into the page; anything that could carry
// script, styling, references or external resources is rejected rather than sanitised.
const ALLOWED_TAGS = new Set(['g', 'path', 'circle', 'ellipse', 'rect', 'line', 'polyline', 'polygon'])
const ALLOWED_ATTRIBUTES = new Set(['fill', 'fill-rule', 'clip-rule', 'opacity', 'transform', 'd', 'cx', 'cy', 'r',
  'rx', 'ry', 'x', 'y', 'x1', 'y1', 'x2', 'y2', 'width', 'height', 'points'])
const ATTRIBUTE_VALUES = {
  fill: /^#[0-9A-Fa-f]{3,8}$/,
  'fill-rule': /^(evenodd|nonzero)$/,
  'clip-rule': /^(evenodd|nonzero)$/,
  opacity: /^(0|1|0?\.\d+|\.\d+)$/,
  transform: /^[\d\s.,()+-]*(matrix|translate|scale|rotate|skewX|skewY)[\d\s.,()+-]*$/,
  d: /^[MmLlHhVvCcSsQqTtAaZz0-9.,\s-]+$/,
  points: /^[\d\s.,-]+$/,
}
// Plain decimal numbers (Twemoji writes ".5" as well as "0.5").
const NUMBER = /^-?(?:\d+\.?\d*|\.\d+)$/

function argument(name) {
  const index = process.argv.indexOf(name)
  return index > 0 ? process.argv[index + 1] : undefined
}

async function loadCells() {
  try {
    return await import('./src/emoji.ts')
  } catch (error) {
    throw new Error(`cannot import src/emoji.ts (run with: node --experimental-strip-types emoji-assets.mjs): ${error.message}`)
  }
}

// Returns the inner markup of an upstream file once every element and attribute has been checked.
export function spriteBody(source, name) {
  const match = /^<svg xmlns="http:\/\/www\.w3\.org\/2000\/svg" viewBox="0 0 36 36"(?: xml:space="preserve")?>([\s\S]*)<\/svg>\s*$/.exec(source)
  if (!match) throw new Error(`${name}: unexpected root element`)
  const body = match[1]
  if (/<!--|<\?|<![\[]|&(?:#\d+|#x[0-9a-f]+|[a-z]+);/i.test(body)) {
    throw new Error(`${name}: comments, declarations or entity references are not expected`)
  }
  const tags = body.match(/<(\/?)([a-zA-Z]+)((?:\s+[a-zA-Z:-]+="[^"]*")*)\s*(\/?)>/g) || []
  for (const tag of tags) {
    const [, closing, element, attributes] = /^<(\/?)([a-zA-Z]+)((?:\s+[a-zA-Z:-]+="[^"]*")*)\s*\/?>$/.exec(tag)
    if (!ALLOWED_TAGS.has(element)) throw new Error(`${name}: unsupported element <${element}>`)
    if (closing && attributes.trim()) throw new Error(`${name}: attributes on closing tag ${tag}`)
    for (const [, attribute, value] of attributes.matchAll(/\s([a-zA-Z:-]+)="([^"]*)"/g)) {
      if (!ALLOWED_ATTRIBUTES.has(attribute)) throw new Error(`${name}: unsupported attribute ${attribute} on <${element}>`)
      const pattern = ATTRIBUTE_VALUES[attribute]
      const valid = pattern ? pattern.test(value) : NUMBER.test(value)
      if (!valid) throw new Error(`${name}: suspicious value for ${attribute}="${value}"`)
    }
    // Every attribute must have been consumed by the strict scanner above (catches unquoted or malformed ones).
    const bare = attributes.replace(/\s[a-zA-Z:-]+="[^"]*"/g, '')
    if (bare.trim()) throw new Error(`${name}: malformed attributes on ${tag}`)
  }
  // Nothing but the checked tags may remain: no stray text, ampersands or angle brackets.
  let rest = body
  for (const tag of tags) rest = rest.replace(tag, '')
  if (rest.trim()) throw new Error(`${name}: unexpected content outside elements`)
  return body
}

export async function generate({ archive, root, write = true }) {
  if (!archive || !root) throw new Error('usage: --archive <twemoji-v14.0.2.tar.gz> --root <extracted-dir>')
  const archiveBytes = readFileSync(archive)
  const archiveDigest = createHash('sha256').update(archiveBytes).digest('hex')
  if (archiveDigest !== UPSTREAM.archiveSha256) throw new Error(`archive sha256 ${archiveDigest} does not match the pinned release`)
  if (!basename(root).includes(UPSTREAM.tagObject.slice(0, 7))) throw new Error(`extracted directory ${basename(root)} is not ${UPSTREAM.tag}`)
  const { EMOJI_CELLS, EMOJI_SYMBOL_PREFIX, twemojiId } = await loadCells()
  const svgDir = join(root, 'assets', 'svg')
  const version = JSON.parse(readFileSync(join(root, 'package.json'), 'utf8')).version
  if (version !== UPSTREAM.version) throw new Error(`upstream package.json says ${version}, expected ${UPSTREAM.version}`)
  const license = readFileSync(join(root, UPSTREAM.licenseFile), 'utf8')
  if (!license.includes('Attribution 4.0 International')) throw new Error('LICENSE-GRAPHICS is not the CC-BY-4.0 text')

  const entries = []
  const symbols = []
  const seen = new Set()
  for (const { emoji } of EMOJI_CELLS) {
    const id = twemojiId(emoji)
    const file = `${id}.svg`
    if (seen.has(id)) throw new Error(`duplicate asset id ${id}`)
    seen.add(id)
    const path = join(svgDir, file)
    if (!existsSync(path)) throw new Error(`missing upstream SVG for ${emoji}: ${file}`)
    const source = readFileSync(path, 'utf8')
    const body = spriteBody(source, file)
    entries.push({ emoji, id, file, sourceSha256: sha256(source), bodySha256: sha256(body) })
    symbols.push(`<symbol id="${EMOJI_SYMBOL_PREFIX}${id}" viewBox="0 0 36 36">${body}</symbol>`)
  }
  const sprite = '<svg id="kl-emoji-sprite" class="emoji-sprite" aria-hidden="true" focusable="false" width="0" height="0">\n'
    + `${symbols.join('\n')}\n</svg>\n`
  const manifest = {
    upstream: { ...UPSTREAM, archive: basename(archive) },
    generator: 'web/emoji-assets.mjs',
    modifications: 'Each upstream <svg> root wrapper is replaced by a <symbol id="tw-<file name>"> of the same viewBox; '
      + `the inner markup is unchanged. The ${entries.length} symbols are concatenated into one sprite.`,
    symbolPrefix: EMOJI_SYMBOL_PREFIX,
    count: entries.length,
    sprite: { file: 'twemoji-sprite.svg', sha256: sha256(sprite) },
    entries,
  }
  const notice = `Twemoji ${UPSTREAM.version} colour emoji graphics
==========================================

Upstream:   ${UPSTREAM.repository}
Tag:        ${UPSTREAM.tag} (commit ${UPSTREAM.commit})
Archive:    ${UPSTREAM.archiveUrl}
Archive SHA-256: ${UPSTREAM.archiveSha256}
Copyright:  ${UPSTREAM.copyright}
License:    Creative Commons Attribution 4.0 International (CC-BY-4.0), see LICENSE-GRAPHICS
            ${UPSTREAM.licenseUrl}

Vendored content: ${entries.length} SVG files from assets/svg/ of the release above, embedded as <symbol>
elements in twemoji-sprite.svg. Only the outer <svg xmlns viewBox> wrapper of each file was replaced by
<symbol id="tw-<code points>" viewBox="0 0 36 36">; the artwork itself is unchanged. manifest.json lists every
file with its SHA-256 so tests/emoji.test.mjs can re-verify the sprite.

Generated by web/emoji-assets.mjs. These graphics are rendered offline as same-origin SVG; nothing is fetched at runtime.
`
  if (write) {
    mkdirSync(outputDir, { recursive: true })
    writeFileSync(join(outputDir, 'twemoji-sprite.svg'), sprite)
    writeFileSync(join(outputDir, 'manifest.json'), `${JSON.stringify(manifest, null, 2)}\n`)
    writeFileSync(join(outputDir, 'LICENSE-GRAPHICS'), license)
    writeFileSync(join(outputDir, 'NOTICE.txt'), notice)
  }
  return { sprite, manifest, license, notice }
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  generate({ archive: argument('--archive'), root: argument('--root') })
    .then(result => process.stdout.write(`wrote ${result.manifest.count} symbols (${result.sprite.length} bytes) to ${outputDir}\n`))
    .catch(error => { process.stderr.write(`${error.message}\n`); process.exit(1) })
}
