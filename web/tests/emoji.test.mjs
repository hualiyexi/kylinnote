import assert from 'node:assert/strict'
import { createHash } from 'node:crypto'
import { readFileSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import { test } from 'node:test'
import {
  EMOJI_CELLS, EMOJI_GROUP_CELLS, EMOJI_GROUPS, EMOJI_SYMBOL_PREFIX, accessibleName, codepointAt, emojiAssetId,
  filterEmoji, findEmoji, firstEmojiIn, isEmojiCodepoint, matchesEmoji, twemojiId,
} from '../src/emoji.ts'
import { generate, spriteBody } from '../emoji-assets.mjs'

const read = path => readFileSync(new URL(path, import.meta.url), 'utf8')
const sha256 = text => createHash('sha256').update(text).digest('hex')
const ROOT = '../../src/ui/EmojiPickerPopup.cpp'

// Independent transcription of the Qt tables, used to compare every field of the TypeScript port.
function nativeTables() {
  const source = read(ROOT)
  const arrays = new Map()
  for (const [, name, body] of source.matchAll(/const EmojiDef k(\w+)Emoji\[\] = \{\n([\s\S]*?)\n\};/g)) {
    arrays.set(name, [...body.matchAll(/^\s*\{ "([^"]*)", "([^"]*)" \},?$/gm)].map(([, emoji, aliases]) => ({ emoji, aliases })))
  }
  const groups = [...source.matchAll(/\{ "([^"]*)", "([^"]*)", k(\w+)Emoji, sizeof\(k\w+Emoji\) \/ sizeof\(k\w+Emoji\[0\]\) \}/g)]
    .map(([, title, keywords, name]) => ({ title, keywords, items: arrays.get(name) }))
  return groups
}

// The Web-only 常用 group sits first; everything after it is the verbatim Qt port.
const QT_CELLS = EMOJI_CELLS.filter(cell => cell.title !== '常用')

test('the seven Qt groups and 302 items mirror EmojiPickerPopup.cpp field by field', () => {
  const native = nativeTables()
  assert.equal(native.length, 7)
  assert.equal(EMOJI_GROUPS.length, 8)
  const groups = EMOJI_GROUPS.slice(1)
  assert.deepEqual(EMOJI_GROUPS.map(group => group.id), ['common', 'people', 'nature', 'food', 'activity', 'travel', 'object', 'symbol'])
  assert.deepEqual(groups.map(group => group.title), native.map(group => group.title))
  assert.deepEqual(groups.map(group => group.keywords), native.map(group => group.keywords))
  native.forEach((group, index) => {
    assert.equal(groups[index].items.length, group.items.length, group.title)
    group.items.forEach((item, itemIndex) => {
      const ported = groups[index].items[itemIndex]
      assert.equal(ported.emoji, item.emoji, `${group.title}[${itemIndex}] emoji`)
      assert.equal(ported.aliases, item.aliases, `${group.title}[${itemIndex}] aliases`)
    })
  })
  assert.equal(native.reduce((sum, group) => sum + group.items.length, 0), 302)
  assert.equal(QT_CELLS.length, 302)
  // Flattened cells carry their group's title and keywords exactly like Qt's EmojiPickerPopup::Cell.
  const nativeCells = native.flatMap(group => group.items.map(item => ({ ...item, title: group.title, keywords: group.keywords })))
  assert.deepEqual([...QT_CELLS], nativeCells)
  assert.deepEqual(EMOJI_GROUP_CELLS.slice(1).map(cells => cells.length), native.map(group => group.items.length))
})

test('the Web-only 常用 group adds the folder defaults 📁 📂 🗂 🗄 without touching the Qt tables', () => {
  const nativeEmoji = nativeTables().flatMap(group => group.items.map(item => item.emoji))
  const common = EMOJI_GROUPS[0]
  assert.equal(common.id, 'common')
  assert.equal(common.title, '常用')
  assert.equal(common.keywords, '文件夹 文件 清单 默认')
  // Code points spelled explicitly: U+1F4C1 U+1F4C2 U+1F5C2 U+1F5C4.
  assert.deepEqual(common.items.map(item => item.emoji), ['\u{1F4C1}', '\u{1F4C2}', '\u{1F5C2}', '\u{1F5C4}'])
  assert.deepEqual(common.items.map(item => emojiAssetId(item.emoji)), ['1f4c1', '1f4c2', '1f5c2', '1f5c4'])
  assert.deepEqual(EMOJI_GROUP_CELLS[0].map(cell => accessibleName(cell)), ['文件夹（常用）', '打开文件夹（常用）', '文件盒（常用）', '文件柜（常用）'])
  for (const item of common.items) {
    assert.ok(!nativeEmoji.includes(item.emoji), `${item.emoji} must not duplicate a Qt entry`)
    assert.ok(item.aliases.split(' ').length >= 2 && /^[一-龥 ]+$/.test(item.aliases), item.aliases)
  }
  assert.equal(EMOJI_CELLS.length, 306)
  assert.equal(EMOJI_CELLS[0].emoji, '\u{1F4C1}')
  assert.equal(new Set(EMOJI_CELLS.map(cell => cell.emoji)).size, 306)
  // The group keyword "文件夹" matches every cell of the group (Qt semantics); aliases match individually.
  assert.deepEqual(filterEmoji(EMOJI_CELLS, '文件夹').map(cell => cell.emoji), ['\u{1F4C1}', '\u{1F4C2}', '\u{1F5C2}', '\u{1F5C4}'])
  assert.deepEqual(filterEmoji(EMOJI_CELLS, '资料').map(cell => cell.emoji), ['\u{1F4C1}'])
  assert.deepEqual(filterEmoji(EMOJI_CELLS, '索引').map(cell => cell.emoji), ['\u{1F5C2}'])
  assert.deepEqual(filterEmoji(EMOJI_CELLS, '档案').map(cell => cell.emoji), ['\u{1F5C4}'])
  assert.deepEqual(filterEmoji(EMOJI_CELLS, '常用').map(cell => cell.emoji).length, 4)
  assert.equal(findEmoji('工作 \u{1F4C1}')?.emoji, '\u{1F4C1}')
  assert.equal(findEmoji('\u{1F5C2}')?.title, '常用')
})

test('Qt search semantics: category, keywords, aliases or the emoji itself, case-insensitive substring', () => {
  const native = nativeTables().flatMap(group => group.items.map(item => ({ ...item, title: group.title, keywords: group.keywords })))
  const matchesQt = (cell, query) => query === '' || [cell.title, cell.keywords, cell.aliases, cell.emoji]
    .some(haystack => haystack.toLowerCase().includes(query.toLowerCase()))
  for (const query of ['', '笑', '开心', 'OK', 'ok', '建筑', '子', '😀', '❤️', 'zzz', '生日 蛋糕', ' ']) {
    assert.deepEqual(filterEmoji(QT_CELLS, query), native.filter(cell => matchesQt(cell, query)), JSON.stringify(query))
  }
  const grinning = EMOJI_CELLS[4]
  assert.equal(matchesEmoji(grinning, ''), true)
  assert.equal(matchesEmoji(grinning, '开心'), true)
  assert.equal(matchesEmoji(grinning, '人物'), true)
  assert.equal(matchesEmoji(grinning, '表情'), true)
  assert.equal(matchesEmoji(grinning, '😀'), true)
  assert.equal(matchesEmoji(grinning, '😭'), false)
  assert.equal(filterEmoji(EMOJI_CELLS, 'ok').length, 1)
  assert.equal(filterEmoji(EMOJI_CELLS, '建筑').length, 47)
  assert.equal(filterEmoji(EMOJI_CELLS, '不存在的别名').length, 0)
})

test('accessible names follow the Qt rule: first alias plus category, or "<category> emoji"', () => {
  assert.equal(accessibleName(EMOJI_CELLS[4]), '开心（人物）')
  assert.equal(accessibleName(EMOJI_CELLS[45]), '狗（动物与自然）')
  assert.equal(accessibleName({ emoji: 'x', aliases: '', title: '符号', keywords: '' }), '符号 emoji')
  for (const cell of EMOJI_CELLS) assert.equal(accessibleName(cell), `${cell.aliases.split(' ')[0]}（${cell.title}）`)
})

test('firstEmojiIn and code point helpers port the Qt picker logic', () => {
  assert.equal(isEmojiCodepoint(0x1f600), true)
  assert.equal(isEmojiCodepoint(0x1f000), true)
  assert.equal(isEmojiCodepoint(0x1faff), true)
  assert.equal(isEmojiCodepoint(0x1fb00), false)
  assert.equal(isEmojiCodepoint(0x2600), true)
  assert.equal(isEmojiCodepoint(0x27bf), true)
  assert.equal(isEmojiCodepoint(0x27c0), false)
  assert.equal(isEmojiCodepoint(0x2b50), true)
  assert.equal(isEmojiCodepoint(0x3030), true)
  assert.equal(isEmojiCodepoint(0x3299), true)
  assert.equal(isEmojiCodepoint(0x41), false)
  // Deliberate addition to Qt's ranges: ⌚ ⌨️ ⏰ ⏳ (U+231A/2328/23F0/23F3) are library emoji in Miscellaneous Technical.
  for (const { emoji } of EMOJI_CELLS) assert.equal(isEmojiCodepoint(emoji.codePointAt(0)), true, emoji)
  assert.equal(isEmojiCodepoint(0x231a), true)
  assert.equal(isEmojiCodepoint(0x22ff), false)
  assert.equal(isEmojiCodepoint(0x2400), false)
  assert.deepEqual(codepointAt('😀', 0), { codepoint: 0x1f600, length: 2 })
  assert.deepEqual(codepointAt('a', 0), { codepoint: 0x61, length: 1 })
  // Lone surrogates are returned as-is and are therefore skipped, like QChar::unicode().
  assert.deepEqual(codepointAt('\ud83d', 0), { codepoint: 0xd83d, length: 1 })
  assert.equal(firstEmojiIn(''), '')
  assert.equal(firstEmojiIn('abc 123'), '')
  assert.equal(firstEmojiIn('工作 📁 清单'), '📁')
  assert.equal(firstEmojiIn('❤️'), '❤️')
  assert.equal(firstEmojiIn('❤'), '❤')
  assert.equal(firstEmojiIn('\ufe0f📁'), '📁')
  assert.equal(firstEmojiIn('👨\u200d👩\u200d👧x'), '👨\u200d👩\u200d👧')
  assert.equal(firstEmojiIn('🏳️\u200d🌈!'), '🏳️\u200d🌈')
  assert.equal(firstEmojiIn('😀abc😭'), '😀')
  assert.equal(firstEmojiIn('👨\u200dabc'), '👨')
  assert.equal(firstEmojiIn('x ⌚ y'), '⌚')
  assert.equal(firstEmojiIn('x ⏳ y'), '⏳')
  // Every library emoji is found in itself and survives a round trip through stored text.
  for (const { emoji } of EMOJI_CELLS) assert.equal(firstEmojiIn(`x ${emoji} y`), emoji)
})

test('Twemoji asset ids follow upstream file naming and only library emoji resolve', () => {
  assert.equal(twemojiId('😀'), '1f600')
  assert.equal(twemojiId('❤️'), '2764')
  assert.equal(twemojiId('✌️'), '270c')
  assert.equal(twemojiId('☀️'), '2600')
  assert.equal(twemojiId('🏳️\u200d🌈'), '1f3f3-fe0f-200d-1f308')
  assert.equal(twemojiId('👨\u200d👩\u200d👧'), '1f468-200d-1f469-200d-1f467')
  assert.equal(twemojiId(''), '')
  assert.equal(EMOJI_SYMBOL_PREFIX, 'tw-')
  for (const { emoji } of EMOJI_CELLS) assert.equal(emojiAssetId(emoji), twemojiId(emoji))
  // Out-of-library values (newer emoji, ZWJ compounds, skin tones, plain text) have no asset.
  for (const value of ['🦄', '📄', '🧑\u200d🚀', '👍🏽', '🏳️\u200d🌈', 'abc', '', '😀 ']) {
    assert.equal(emojiAssetId(value), '', JSON.stringify(value))
  }
  assert.equal(emojiAssetId('😀'), '1f600')
  assert.equal(findEmoji('😀')?.emoji, '😀')
  assert.equal(findEmoji('A 📖 B')?.emoji, '📖')
  assert.equal(findEmoji('工作 📄'), undefined)
  assert.equal(findEmoji(''), undefined)
})

test('the sprite is the pinned Twemoji 14.0.2 release with one symbol per library emoji', () => {
  const manifest = JSON.parse(read('../src/assets/emoji/manifest.json'))
  assert.equal(manifest.upstream.project, 'Twemoji')
  assert.equal(manifest.upstream.version, '14.0.2')
  assert.equal(manifest.upstream.tag, 'v14.0.2')
  assert.equal(manifest.upstream.repository, 'https://github.com/twitter/twemoji')
  assert.match(manifest.upstream.commit, /^[0-9a-f]{40}$/)
  assert.equal(manifest.upstream.archiveSha256, '70dd6eb73b11701992752bc73309dd9687d007b53a1ff8ff39735dbc8d151ad6')
  assert.equal(manifest.upstream.license, 'CC-BY-4.0')
  assert.equal(manifest.symbolPrefix, 'tw-')
  assert.equal(manifest.count, 306)
  assert.equal(manifest.entries.length, 306)
  assert.deepEqual(manifest.entries.map(entry => entry.emoji), EMOJI_CELLS.map(cell => cell.emoji))

  const sprite = read('../src/assets/emoji/twemoji-sprite.svg')
  assert.equal(sha256(sprite), manifest.sprite.sha256)
  assert.match(sprite, /^<svg id="kl-emoji-sprite" class="emoji-sprite" aria-hidden="true" focusable="false" width="0" height="0">\n/)
  assert.match(sprite, /\n<\/svg>\n$/)
  const symbols = [...sprite.matchAll(/<symbol id="tw-([0-9a-f-]+)" viewBox="0 0 36 36">([^\n]*)<\/symbol>/g)]
  assert.equal(symbols.length, 306)
  assert.deepEqual(symbols.map(([, id]) => id), manifest.entries.map(entry => entry.id))
  assert.deepEqual(new Set(symbols.map(([, id]) => id)), new Set(EMOJI_CELLS.map(cell => twemojiId(cell.emoji))))
  symbols.forEach(([, id, body], index) => {
    const entry = manifest.entries[index]
    assert.equal(entry.id, id)
    assert.equal(entry.file, `${id}.svg`)
    assert.equal(entry.bodySha256, sha256(body), `${id} body hash`)
    assert.match(entry.sourceSha256, /^[0-9a-f]{64}$/)
  })
  // License texts shipped beside the artwork.
  const license = read('../src/assets/emoji/LICENSE-GRAPHICS')
  assert.match(license, /^Attribution 4\.0 International/)
  assert.match(license, /Section 3 -- License Conditions/)
  const notice = read('../src/assets/emoji/NOTICE.txt')
  assert.match(notice, /Twemoji 14\.0\.2/)
  assert.match(notice, /CC-BY-4\.0/)
  assert.ok(notice.includes(manifest.upstream.archiveSha256))
})

test('the sprite contains only inert vector shapes: no script, style, references or external resources', () => {
  const sprite = read('../src/assets/emoji/twemoji-sprite.svg')
  for (const pattern of [/<script|<style|<foreignObject|<image|<iframe|<a\b|<use|<animate|<set\b|<font|<mask|<pattern|<filter|<linearGradient|<radialGradient|<clipPath/i,
    /xlink|\shref=|\son\w+\s*=|\sstyle\s*=|\sclass\s*=\s*"(?!emoji-sprite")|\sid\s*=\s*"(?!kl-emoji-sprite"|tw-[0-9a-f-]+")|url\(|javascript:|https?:|data:|@import|expression\(|<\?|<!|&(?:#\d+|#x[0-9a-f]+|[a-z]+);/i]) {
    assert.doesNotMatch(sprite, pattern, String(pattern))
  }
  const tags = new Set([...sprite.matchAll(/<([a-zA-Z]+)[\s>]/g)].map(match => match[1]))
  assert.deepEqual([...tags].sort(), ['circle', 'ellipse', 'g', 'path', 'svg', 'symbol'])
  const attributes = new Set([...sprite.matchAll(/\s([a-zA-Z:-]+)="/g)].map(match => match[1]))
  assert.deepEqual([...attributes].sort(), ['aria-hidden', 'class', 'cx', 'cy', 'd', 'fill', 'focusable', 'height', 'id', 'opacity', 'r', 'rx', 'ry', 'transform', 'viewBox', 'width'])
  // Every symbol body passes the strict generator validator again once wrapped as an upstream file.
  for (const [, body] of sprite.matchAll(/<symbol [^>]*>([^\n]*)<\/symbol>/g)) {
    assert.equal(spriteBody(`<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 36 36">${body}</svg>`, 'check'), body)
  }
})

test('the asset validator rejects anything that is not a plain Twemoji shape', () => {
  const wrap = body => `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 36 36">${body}</svg>`
  const nested = '<g fill="#FFF"><path d="M0 0L1 1z"/><circle cx=".5" cy="1" r=".5"/></g>'
  assert.equal(spriteBody(wrap(nested), 'ok'), nested)
  assert.equal(spriteBody('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 36 36" xml:space="preserve"><path d="M0 0"/></svg>', 'space'), '<path d="M0 0"/>')
  const rejected = {
    script: '<script>alert(1)</script>',
    style: '<style>a{fill:red}</style>',
    foreign: '<foreignObject/>',
    image: '<image href="x.png"/>',
    use: '<use href="#a"/>',
    handler: '<path d="M0 0" onclick="x"/>',
    styleAttribute: '<path d="M0 0" style="fill:red"/>',
    urlFill: '<path d="M0 0" fill="url(#a)"/>',
    namedFill: '<path d="M0 0" fill="red"/>',
    id: '<path id="a" d="M0 0"/>',
    class: '<path class="a" d="M0 0"/>',
    comment: '<!-- x --><path d="M0 0"/>',
    entity: '<path d="M0 0">&amp;</path>',
    text: '<path d="M0 0"/> stray',
    spaced: '<path d = "M0 0"/>',
    unknownTag: '<rect><animate/></rect>',
    transform: '<path d="M0 0" transform="url(#x)"/>',
  }
  for (const [name, body] of Object.entries(rejected)) assert.throws(() => spriteBody(wrap(body), name), undefined, name)
  assert.throws(() => spriteBody('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 36 36" onload="x"><path d="M0 0"/></svg>', 'root'), /unexpected root/)
  assert.throws(() => spriteBody('<svg viewBox="0 0 36 36"><path d="M0 0"/></svg>', 'xmlns'), /unexpected root/)
})

test('generation refuses an archive whose digest differs from the pinned release', async () => {
  const bogus = join(tmpdir(), `twemoji-bogus-${process.pid}.tar.gz`)
  writeFileSync(bogus, 'not the pinned archive')
  await assert.rejects(generate({ archive: bogus, root: tmpdir(), write: false }), /does not match the pinned release/)
  await assert.rejects(generate({ root: tmpdir(), write: false }), /usage/)
})

test('stylesheet stays inside the Chrome 78 baseline and only uses semantic colour tokens', () => {
  const css = read('../src/emoji.css').replace(/\/\*[\s\S]*?\*\//g, '')
  for (const pattern of [/\bgap\s*:/, /(^|[^a-z-])inset\s*:/, /:is\(|:where\(|:has\(|:focus-visible|aspect-ratio\s*:/, /\bclamp\(/, /\bmin\(/, /\bmax\(/, /backdrop-filter|url\(|@import|expression\(/, /#[0-9a-fA-F]{3,8}\b|rgba?\(|hsla?\(/]) {
    assert.doesNotMatch(css, pattern, String(pattern))
  }
  const tokens = new Set(['text', 'muted', 'secondary', 'line', 'hover', 'selected', 'surface', 'accent', 'tint', 'link', 'shadow'])
  for (const [, token] of css.matchAll(/var\((--[a-z-]+)\)/g)) assert.ok(tokens.has(token.slice(2)), `unexpected token ${token}`)
  // Rules the component relies on.
  for (const rule of ['.emoji-sprite', '.emoji-picker[open]', '.emoji-picker-grid', '.emoji-picker-scroll', '.emoji-cell[aria-pressed=\'true\']', '.emoji-picker::backdrop']) {
    assert.ok(css.includes(rule), rule)
  }
})

test('components keep every button type=button, avoid inline styles, font fallbacks and runtime fetches', () => {
  for (const file of ['../src/EmojiField.vue', '../src/EmojiGlyph.vue']) {
    const source = read(file)
    const buttons = [...source.matchAll(/<button\b[^>]*>/g)]
    // trigger, inline reset, random, reset, grid cell
    if (file.endsWith('EmojiField.vue')) assert.equal(buttons.length, 5, file)
    for (const [tag] of buttons) assert.match(tag, /type="button"/, tag)
    for (const pattern of [/<style\b/, /\s:?(style)=/, /v-html|innerHTML|outerHTML|document\.write/, /local\(|font-family|@font-face|Twemoji Mozilla|Segoe UI Emoji|Noto Color Emoji/,
      /https?:|fetch\(|XMLHttpRequest|new Image|WebSocket|import\(|\?url\b|url\(/]) {
      assert.doesNotMatch(source, pattern, `${file}: ${pattern}`)
    }
  }
  // The only markup ever parsed from a string is the bundled sprite itself.
  const glyph = read('../src/EmojiGlyph.vue')
  assert.match(glyph, /import sprite from '\.\/assets\/emoji\/twemoji-sprite\.svg\?raw'/)
  assert.match(glyph, /insertAdjacentHTML\('afterbegin', sprite\)/)
  assert.doesNotMatch(glyph, /insertAdjacentHTML\((?!'afterbegin', sprite\))/)
  assert.match(glyph, /<use :href="`#\$\{EMOJI_SYMBOL_PREFIX\}\$\{assetId\}`" \/>/)
  assert.match(glyph, /<Icon v-else :name="props\.fallback" :size="props\.size" \/>/)
  const field = read('../src/EmojiField.vue')
  assert.match(field, /const model = defineModel<string>\(\{ default: '' \}\)/)
  assert.match(field, /label\?: string; disabled\?: boolean; fallback\?: IconName/)
  assert.match(field, /@cancel\.prevent="close"/)
  assert.match(field, /@mousedown\.self="backdropDown" @click\.self="backdropClick"/)
})
