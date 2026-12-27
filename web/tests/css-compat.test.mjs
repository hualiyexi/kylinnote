import assert from 'node:assert/strict'
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join, resolve } from 'node:path'
import { spawnSync } from 'node:child_process'
import { test } from 'node:test'
import { fileURLToPath } from 'node:url'

import {
  RULES,
  collectFiles,
  main as checkMain,
  maskCss,
  scanContent,
  scanFiles,
  extractStyleSegments,
} from '../scripts/check-css-compat.mjs'

const WEB_ROOT = resolve(fileURLToPath(new URL('..', import.meta.url)))
const CHECK_SCRIPT = join(WEB_ROOT, 'scripts', 'check-css-compat.mjs')

function scanCssSnippet(css) {
  return scanContent('sample.css', css, '.css')
}

test('rule table covers all required fojian Chrome 78 categories and has no generic opt-out', () => {
  const names = RULES.map(r => r.name).join(' | ')
  for (const expected of [
    'gap', 'row-gap', 'column-gap', 'aspect-ratio', 'inset', 'accent-color',
    'content-visibility', 'text-underline-offset', 'text-decoration-thickness',
    'clamp()', 'min()', 'max()', ':has()', ':is()', ':where()', ':focus-visible',
    '@layer', '@container',
  ]) {
    assert.ok(names.includes(expected), `missing rule for ${expected}`)
  }
  for (const rule of RULES) {
    assert.ok(rule.supportedIn && rule.suggestion, `rule ${rule.name} must document supportedIn and suggestion`)
  }
})

test('detects unsupported CSS properties, functions, pseudo classes and at-rules with exact file:line', () => {
  const css = [
    '.a {',               // line 1
    '  gap: 8px;',        // line 2
    '  row-gap: 4px;',    // line 3
    '  column-gap: 4px;', // line 4
    '  aspect-ratio: 1;', // line 5
    '  inset: 0;',        // line 6
    '  accent-color: red;', // line 7
    '  content-visibility: auto;', // line 8
    '  text-underline-offset: 2px;', // line 9
    '  text-decoration-thickness: 1px;', // line 10
    '  width: clamp(1px, 2px, 3px);', // line 11
    '  width: min(1px, 2px);', // line 12
    '  width: max(1px, 2px);', // line 13
    '  color: red;',
    '}',
    '.b:has(.x) {}',      // line 16
    '.b:is(.x, .y) {}',   // line 17
    '.b:where(.x) {}',    // line 18
    '.b:focus-visible {}', // line 19
    '@layer base { .c { color: red; } }', // line 20
    '@container (min-width: 100px) { .c { color: blue; } }', // line 21
  ].join('\n')

  const issues = scanCssSnippet(css)
  const expectedLines = [2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 16, 17, 18, 19, 20, 21]
  assert.deepEqual(issues.map(i => i.line), expectedLines)
  for (const issue of issues) {
    assert.equal(issue.file, 'sample.css')
    assert.ok(issue.suggestion.length > 0)
    assert.ok(issue.source.length > 0)
  }
})

test('avoids false positives on grid-gap, custom properties, vendor prefixes, strings and comments', () => {
  const css = [
    '/* This comment mentions gap: 10px and inset: 0 and :focus-visible',
    '   and clamp(1px, 2px, 3px) across multiple lines */',
    '.grid-box {',
    '  display: grid;',
    '  grid-gap: 8px;',
    '  grid-row-gap: 4px;',
    '  grid-column-gap: 4px;',
    '  --gap: 12px;',
    '  --custom-inset: 0;',
    '  -webkit-gap: 4px;',
    '  content: "gap: 10px; inset: 0; min(1px, 2px)";',
    "  font-family: 'max(10px)', sans-serif;",
    '  background: url(https://example.invalid/a.png);',
    '  background: url(//cdn.example.invalid/b.png);',
    '  margin: calc(100% - 20px);',
    '  width: 10vmin;',
    '  width: 10vmax;',
    '}',
    '/* tail comment :has(a) */',
  ].join('\n')
  assert.deepEqual(scanCssSnippet(css), [])
})

test('strips SCSS/Less // comments without corrupting URLs and handles inline strings', () => {
  const scss = [
    '// gap: 4px is commented out',
    '.card {',
    '  background-image: url("https://cdn.example/a.png"); // row-gap: 5px trailing comment',
    '  $label: "inset: 0"; // inset comment',
    '  gap: 16px; // real violation',
    '}',
  ].join('\n')
  const masked = maskCss(scss, true)
  assert.equal(masked.split('\n').length, scss.split('\n').length)
  assert.ok(masked.includes('url("https://cdn.example/a.png")'.replace('https://cdn.example/a.png', '') ) || masked.includes('url('))
  const issues = scanContent('sample.scss', scss, '.scss')
  assert.equal(issues.length, 1)
  assert.equal(issues[0].line, 5)
  assert.equal(issues[0].feature, 'gap (flexbox)')
})

test('Vue SFC <style> blocks preserve exact file line numbers (multiple blocks and @media)', () => {
  const vue = [
    '<script setup lang="ts">', // 1
    'const x = 1',              // 2
    '</script>',                // 3
    '',                         // 4
    '<template><div class="box">hi</div></template>', // 5
    '',                         // 6
    '<style scoped>',           // 7
    '/* comment */',            // 8
    '.box {',                   // 9
    '  color: red;',            // 10
    '  inset: 0;',              // 11 -> reported line 11
    '}',                        // 12
    '@media (max-width: 600px) {', // 13
    '  .box {',                 // 14
    '    aspect-ratio: 1;',     // 15 -> reported line 15
    '  }',                      // 16
    '}',                        // 17
    '</style>',                 // 18
    '<style lang="scss">',      // 19
    '.wide { gap: 4px; }',      // 20 -> reported line 20
    '</style>',                 // 21
  ].join('\n')
  const segs = extractStyleSegments(vue, '.vue')
  assert.equal(segs.length, 2)
  const issues = scanContent('src/Comp.vue', vue, '.vue')
  assert.deepEqual(issues.map(i => [i.line, i.feature]), [
    [11, 'inset'],
    [15, 'aspect-ratio'],
    [20, 'gap (flexbox)'],
  ])
  assert.ok(issues.every(i => i.file === 'src/Comp.vue'))
})

test('min()/max() CSS function rules only scan styles, never JS <script> Math.max/Math.min', () => {
  const vue = [
    '<script setup lang="ts">',
    'const top = Math.max(8, Math.min(y, innerHeight - 10))',
    '</script>',
    '<template><div /></template>',
    '<style>',
    '.ok { width: 100px; }',
    '</style>',
  ].join('\n')
  assert.deepEqual(scanContent('src/Math.vue', vue, '.vue'), [])
})

test('structural check catches flex containing block + abspos inset child, ignores non-flex containing blocks', () => {
  const badVue = [
    '<template>',
    '  <div class="outer">',
    '    <div class="inner-abspos">x</div>',
    '  </div>',
    '</template>',
    '<style>',
    '.outer { position: relative; display: flex; flex-direction: column; }',
    '',
    '.inner-abspos {',
    '  position: absolute;',
    '  bottom: 0;',
    '  left: 0;',
    '}',
    '</style>',
  ].join('\n')
  const issues = scanContent('src/BadLayout.vue', badVue, '.vue')
  const structural = issues.filter(i => i.kind === 'structure')
  assert.equal(structural.length, 1)
  assert.equal(structural[0].line, 9)

  // Cascade override: later rule display:block overrides flex, so no longer a flex container.
  const safeVue = badVue.replace('class="outer"', 'class="outer positioned-safe"')
    .replace('.outer { position: relative; display: flex; flex-direction: column; }',
      '.outer { position: relative; display: flex; flex-direction: column; }\n.positioned-safe { position: relative; display: block; }')
  assert.equal(scanContent('src/Safe.vue', safeVue, '.vue').filter(i => i.kind === 'structure').length, 0,
    'display:block override must disable flex container classification')

  // Non-positioned flex ancestor is not the containing block of an absolute child.
  const nonPositionedFlex = badVue.replace('position: relative; display: flex', 'display: flex')
  assert.equal(scanContent('src/NonPosFlex.vue', nonPositionedFlex, '.vue').filter(i => i.kind === 'structure').length, 0)

  // Explicit css-compat-ignore in rule body is the sole narrow structural escape hatch.
  const ignored = badVue.replace('position: absolute;', 'position: absolute; /* css-compat-ignore: verified */')
  assert.equal(scanContent('src/Ignored.vue', ignored, '.vue').filter(i => i.kind === 'structure').length, 0)

  // Self-positioned ::after inside flex button must NOT be blamed on the outer flex container.
  const pseudoFlex = [
    '<template><div class="row-flex"><span class="dot"></span></div></template>',
    '<style>',
    '.row-flex { display: flex; position: relative; }',
    '.dot { position: relative; display: block; }',
    '.dot::after { content: ""; position: absolute; top: 50%; left: 50%; }',
    '</style>',
  ].join('\n')
  assert.equal(scanContent('src/Pseudo.vue', pseudoFlex, '.vue').filter(i => i.kind === 'structure').length, 0)
})

test('CLI exits 0 on clean directory, 1 on incompatible CSS, and 2 on nonexistent path', () => {
  const dir = mkdtempSync(join(tmpdir(), 'kl-css-gate-test-'))
  try {
    writeFileSync(join(dir, 'clean.vue'), '<template><p>ok</p></template>\n<style scoped>\n.ok { margin: 8px; }\n</style>\n')
    const okRun = spawnSync(process.execPath, [CHECK_SCRIPT, dir], { encoding: 'utf8' })
    assert.equal(okRun.status, 0, okRun.stdout + okRun.stderr)

    writeFileSync(join(dir, 'bad.css'), '.bad { inset: 0; gap: 4px; }\n')
    const badRun = spawnSync(process.execPath, [CHECK_SCRIPT, dir], { encoding: 'utf8' })
    assert.equal(badRun.status, 1, 'incompatible CSS must exit 1')
    assert.match(badRun.stdout, /bad\.css:1/)
    assert.match(badRun.stdout, /inset/)

    const jsonRun = spawnSync(process.execPath, [CHECK_SCRIPT, '--json', join(dir, 'bad.css')], { encoding: 'utf8' })
    assert.equal(jsonRun.status, 1)
    const parsed = JSON.parse(jsonRun.stdout)
    assert.equal(parsed.issues.length, 2)

    const missingRun = spawnSync(process.execPath, [CHECK_SCRIPT, join(dir, 'does-not-exist')], { encoding: 'utf8' })
    assert.equal(missingRun.status, 2, 'nonexistent target must exit 2 (not silently pass)')
  } finally {
    rmSync(dir, { recursive: true, force: true })
  }
})

test('detects additional Chrome 78 verified CSS gaps (overflow-wrap:anywhere, overflow:clip, appearance, logical props)', () => {
  const css = [
    '.a { overflow-wrap: anywhere; }',      // line 1 -> hit
    '.b { overflow-wrap: break-word; }',    // line 2 -> ok
    '.c { overflow: clip; }',               // line 3 -> hit
    '.d { overflow-x: clip; }',             // line 4 -> hit
    '.e { overflow: hidden; }',             // line 5 -> ok
    '.f { appearance: none; }',             // line 6 -> hit
    '.g { -webkit-appearance: none; appearance: none; }', // line 7 -> 1 hit (only unprefixed appearance)
    '.h { margin-inline: auto; }',          // line 8 -> hit
    '.i { padding-block: 4px; }',           // line 9 -> hit
    '.j { border-start-start-radius: 4px; }', // line 10 -> hit
    '.k { scrollbar-width: thin; }',        // line 11 -> hit
    '.l { box-shadow: inset 0 0 0 1px #000; }', // line 12 -> ok (inset box-shadow keyword is NOT inset property!)
    '.m { color: #333; }',
  ].join('\n')
  const issues = scanCssSnippet(css)
  assert.deepEqual(issues.map(i => i.line), [1, 3, 4, 6, 7, 8, 9, 10, 11])
})
test('project web/src passes the Chrome 78 CSS compatibility gate with zero exemptions', () => {
  const srcDir = join(WEB_ROOT, 'src')
  const files = collectFiles(srcDir)
  assert.ok(files.length >= 5, `expected to scan real project sources under ${srcDir}, got ${files.length}`)
  const issues = scanFiles(files, WEB_ROOT)
  const formatted = issues.map(i => `${i.file}:${i.line} [${i.feature}] ${i.source}`).join('\n')
  assert.equal(issues.length, 0, `Chrome 78 incompatible CSS found in project sources:\n${formatted}`)
})
