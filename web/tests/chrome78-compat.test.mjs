import assert from 'node:assert/strict'
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join, resolve } from 'node:path'
import { spawnSync } from 'node:child_process'
import { test } from 'node:test'
import { fileURLToPath } from 'node:url'
import { resolveConfig } from 'vite'

import { verifyChrome78Dist } from '../scripts/verify-chrome78-dist.mjs'
import { STRICT_CSP, resolveChrome78Binary } from '../scripts/test-chrome78.mjs'

const WEB_ROOT = resolve(fileURLToPath(new URL('..', import.meta.url)))
const pkg = JSON.parse(readFileSync(join(WEB_ROOT, 'package.json'), 'utf8'))

test('package.json pins Chrome 78 scripts, safe build chain and targeted core-js', () => {
  assert.equal(pkg.scripts['check:css'], 'node scripts/check-css-compat.mjs')
  assert.equal(pkg.scripts['check:dist'], 'node scripts/verify-chrome78-dist.mjs')
  assert.match(pkg.scripts.build, /check:css/, 'build must run CSS compatibility gate')
  assert.match(pkg.scripts.build, /typecheck/, 'build must keep typecheck')
  assert.match(pkg.scripts.build, /vite build/, 'build must run vite build')
  assert.match(pkg.scripts.build, /check:dist/, 'build must verify production dist contract')
  assert.equal(pkg.scripts['test:chrome78'], 'npm run build && node scripts/test-chrome78.mjs')
  assert.match(pkg.scripts.test, /tests\/\*\.test\.mjs/, 'default npm test must include *compat*.test.mjs tests')

  // Single-ESM native Chrome 78 path uses targeted core-js, not dual-bundle legacy plugin.
  assert.ok(pkg.dependencies['core-js'], 'core-js must be a runtime dependency')
  assert.match(pkg.dependencies['core-js'], /^\d+\.\d+\.\d+$/, 'core-js version must be pinned exactly')
  assert.ok(!pkg.dependencies['@vitejs/plugin-legacy'] && !pkg.devDependencies['@vitejs/plugin-legacy'],
    '@vitejs/plugin-legacy must not be used for single-ESM strict-CSP mode')
})

test('vite.config.ts enforces chrome78 target, single ESM, no inline assets and polyfill-first module entry', async () => {
  const config = await resolveConfig({ configFile: join(WEB_ROOT, 'vite.config.ts') }, 'build')
  assert.equal(config.build.target, 'chrome78')
  assert.equal(config.build.cssTarget, 'chrome78')
  assert.equal(config.build.assetsInlineLimit, 0)
  assert.equal(config.build.modulePreload?.polyfill, false)
  assert.ok(!config.build.rollupOptions?.input || Object.keys(config.build.rollupOptions.input).length === 1,
    'must not define a multi-page input set')
  assert.notEqual(config.build.rollupOptions?.output?.format, 'system')

  const pluginNames = config.plugins.map(p => p.name)
  assert.ok(pluginNames.includes('kylinlist-chrome78-entry'), 'chrome78 entry plugin must be registered')
  assert.ok(!pluginNames.some(name => /legacy/i.test(name)), 'no legacy/SystemJS plugin allowed')

  // Simulate transformIndexHtml pre-hook on the repository index.html.
  const entryPlugin = config.plugins.find(p => p.name === 'kylinlist-chrome78-entry')
  const hook = typeof entryPlugin.transformIndexHtml === 'function'
    ? entryPlugin.transformIndexHtml
    : entryPlugin.transformIndexHtml.handler
  const sourceHtml = readFileSync(join(WEB_ROOT, 'index.html'), 'utf8')
  const transformed = hook(sourceHtml, { filename: join(WEB_ROOT, 'index.html') })
  assert.match(transformed, /<script type="module" src="\/scripts\/chrome78-entry\.mjs"><\/script>/)
  assert.ok(!/<script\b[^>]*>\s*[^<\s]/.test(transformed), 'no inline script bodies allowed after transform')

  // Polyfills wrapper imports core-js first and app entry second; no inline/eval code.
  const entryCode = readFileSync(join(WEB_ROOT, 'scripts', 'chrome78-entry.mjs'), 'utf8')
  assert.match(entryCode, /import '\.\/chrome78-polyfills\.mjs'[\s\S]*import '\.\.\/src\/main\.ts'/)
  assert.ok(!/\beval\s*\(|new Function\b/.test(entryCode))

  const polyfillCode = readFileSync(join(WEB_ROOT, 'scripts', 'chrome78-polyfills.mjs'), 'utf8')
  const imports = [...polyfillCode.matchAll(/^import\s+'([^']+)'/gm)].map(m => m[1])
  assert.ok(imports.length >= 10, 'expected explicit targeted core-js imports')
  for (const spec of imports) {
    assert.match(spec, /^core-js\/modules\/[a-z0-9.-]+\.js$/)
    assert.ok(existsSync(join(WEB_ROOT, 'node_modules', spec)), `polyfill module must exist: ${spec}`)
  }
  assert.ok(!imports.includes('core-js') && !imports.includes('core-js/index.js'),
    'must not import all of core-js')
})

test('strict CSP in gate mirrors LocalWebServer.cpp verbatim', () => {
  assert.equal(
    STRICT_CSP,
    "default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self' blob:; font-src 'self'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'",
  )
  assert.ok(!STRICT_CSP.includes('unsafe-inline') && !STRICT_CSP.includes('unsafe-eval'))
  assert.ok(!STRICT_CSP.includes('data:'))
})

test('Chrome 78 gate fails non-zero when browser binary is missing (never skips)', () => {
  const missing = join(tmpdir(), `missing-chrome78-for-test-${process.pid}-${Date.now()}.exe`)
  assert.throws(() => resolveChrome78Binary({ CHROME78: missing }), /Chrome 78 binary not found/)
  assert.throws(() => resolveChrome78Binary({ CHROME78: 'relative\\chrome.exe' }), /absolute path/)

  const run = spawnSync(process.execPath, [join(WEB_ROOT, 'scripts', 'test-chrome78.mjs')], {
    env: { ...process.env, CHROME78: missing },
    encoding: 'utf8',
    timeout: 30000,
  })
  assert.notEqual(run.status, 0, 'missing Chrome 78 binary must produce a non-zero exit code')
  assert.match(run.stderr + run.stdout, /Chrome 78 binary not found/)
  assert.ok(!/SKIP|skipped/i.test(run.stdout), 'gate must never report itself skipped when browser is absent')
})

test('verifyChrome78Dist rejects inline scripts, legacy chunks, data: URLs and LocalWebServer-incompatible paths', () => {
  const dir = mkdtempSync(join(tmpdir(), 'kl-dist-contract-test-'))
  try {
    const writeDist = (html, assets = {}) => {
      rmSync(dir, { recursive: true, force: true })
      mkdirSync(join(dir, 'assets'), { recursive: true })
      writeFileSync(join(dir, 'index.html'), html)
      for (const [name, content] of Object.entries(assets)) {
        writeFileSync(join(dir, 'assets', name), content)
      }
    }

    // Valid single-ESM layout.
    writeDist(
      '<!doctype html><html><head><link rel="stylesheet" crossorigin href="/assets/app.css"></head>' +
      '<body><script type="module" crossorigin src="/assets/app.js"></script></body></html>',
      { 'app.js': 'export const a = 1;', 'app.css': '.a { color: red; }' },
    )
    assert.equal(verifyChrome78Dist(dir).ok, true)

    // Inline script body.
    writeDist('<html><head><script type="module">console.log(1)</script><script type="module" src="/assets/app.js"></script></head></html>',
      { 'app.js': 'export const a = 1;' })
    assert.equal(verifyChrome78Dist(dir).ok, false, 'inline script body must fail')

    // Second module script (e.g. modulepreload/polyfill loader).
    writeDist('<html><head><script type="module" src="/assets/p.js"></script><script type="module" src="/assets/app.js"></script></head></html>',
      { 'app.js': '', 'p.js': '' })
    assert.equal(verifyChrome78Dist(dir).ok, false, 'multiple module scripts must fail single-ESM contract')

    // Legacy/SystemJS chunk.
    writeDist('<html><head><script type="module" src="/assets/app.js"></script></head></html>',
      { 'app.js': 'System.import("x")', 'app-legacy-abc.js': 'System.register([])' })
    assert.equal(verifyChrome78Dist(dir).ok, false, 'legacy/SystemJS chunks must fail')

    // data: URL asset reference.
    writeDist('<html><head><link rel="icon" href="data:image/svg+xml,<svg/>"><script type="module" src="/assets/app.js"></script></head></html>',
      { 'app.js': '' })
    assert.equal(verifyChrome78Dist(dir).ok, false, 'data: URLs must fail strict default-src')

    // Path outside /assets/ that LocalWebServer cannot serve.
    writeDist('<html><head><link rel="icon" href="/favicon.ico"><script type="module" src="/assets/app.js"></script></head></html>',
      { 'app.js': '' })
    assert.equal(verifyChrome78Dist(dir).ok, false, 'non-/assets path must fail LocalWebServer compatibility')

    // Percent-encoded / unsafe characters rejected by LocalWebServer::validPath.
    writeDist('<html><head><script type="module" src="/assets/my%20app.js"></script></head></html>',
      { 'app.js': '' })
    assert.equal(verifyChrome78Dist(dir).ok, false, 'percent-encoded path must fail')

    // Missing dist must fail, not skip.
    rmSync(dir, { recursive: true, force: true })
    const missingResult = verifyChrome78Dist(dir)
    assert.equal(missingResult.ok, false)
    assert.match(missingResult.errors[0], /Missing production build/)
  } finally {
    rmSync(dir, { recursive: true, force: true })
  }
})

test('real production dist satisfies the Chrome 78 static contract when built', () => {
  const dist = join(WEB_ROOT, 'dist')
  if (!existsSync(join(dist, 'index.html'))) return // CI runs check:dist immediately after build.
  const result = verifyChrome78Dist(dist)
  assert.equal(result.ok, true, result.errors.join('\n'))
})
