#!/usr/bin/env node
/**
 * Static production-bundle contract check for Chrome 78 and LocalWebServer.cpp.
 *
 * Enforces without launching a browser:
 * - Exactly one external `<script type="module" src="/assets/...js">` entry; no
 *   inline scripts, no inline module/SystemJS loader, no `nomodule` legacy tags.
 * - No `*-legacy*.js` or SystemJS runtime artifacts in dist.
 * - All `<script src>`, `<link href>` and CSS `url(...)` assets resolve to files
 *   that Qt's LocalWebServer actually serves (`/index.html` or `/assets/...`
 *   with allowed characters, extensions, and <= 16 MiB size), and never use
 *   `data:`/`blob:` URLs that strict `default-src 'none'` CSP would block.
 *
 * Usage: node scripts/verify-chrome78-dist.mjs [distDir]
 */
import { existsSync, readFileSync, readdirSync, statSync } from 'node:fs'
import { extname, join, resolve, sep } from 'node:path'
import { fileURLToPath } from 'node:url'

const SCRIPT_DIR = fileURLToPath(new URL('.', import.meta.url))
const DEFAULT_DIST = resolve(SCRIPT_DIR, '../dist')

// Mirror src/localweb/LocalWebServer.cpp.
const MAX_ASSET_BYTES = 16 * 1024 * 1024
const ALLOWED_ASSET_EXTENSIONS = new Set([
  'js', 'css', 'svg', 'png', 'webp', 'jpg', 'jpeg', 'woff2', 'woff', 'ttf',
])
const LOCALWEB_PATH_RE = /^\/[A-Za-z0-9_.\-/]*$/

function checkLocalWebAssetUrl(rawUrl, context, errors) {
  if (/^(?:data|blob|javascript):/i.test(rawUrl)) {
    errors.push(`${context}: forbidden URL scheme under strict CSP: ${rawUrl.slice(0, 60)}`)
    return
  }
  if (/^https?:\/\//i.test(rawUrl) || rawUrl.startsWith('//')) {
    errors.push(`${context}: external/network URL not allowed (local-only app): ${rawUrl}`)
    return
  }
  const url = new URL(rawUrl, 'http://127.0.0.1/')
  if (url.hash) errors.push(`${context}: asset URL must not carry a fragment: ${rawUrl}`)
  // LocalWebServer rejects percent-encoding, "//", "/.", ".." and trailing dots.
  if (rawUrl.includes('%') || !LOCALWEB_PATH_RE.test(url.pathname) || url.pathname.includes('//') ||
      url.pathname.includes('/.') || url.pathname.includes('..') || url.pathname.endsWith('.')) {
    errors.push(`${context}: asset path incompatible with LocalWebServer::validPath(): ${rawUrl}`)
    return
  }
  if (url.pathname !== '/index.html' && !url.pathname.startsWith('/assets/')) {
    errors.push(`${context}: LocalWebServer only serves /index.html and /assets/*, got: ${url.pathname}`)
    return
  }
  if (url.pathname !== '/index.html') {
    const ext = url.pathname.slice(url.pathname.lastIndexOf('.') + 1)
    if (!ALLOWED_ASSET_EXTENSIONS.has(ext)) {
      errors.push(`${context}: extension .${ext} not in LocalWebServer MIME allowlist: ${url.pathname}`)
    }
  }
}

function walkFiles(dir, acc = []) {
  for (const entry of readdirSync(dir, { withFileTypes: true })) {
    const full = join(dir, entry.name)
    if (entry.isDirectory()) walkFiles(full, acc)
    else if (entry.isFile()) acc.push(full)
  }
  return acc
}

export function verifyChrome78Dist(distDir = DEFAULT_DIST) {
  const root = resolve(distDir)
  const errors = []
  const indexPath = join(root, 'index.html')
  if (!existsSync(indexPath) || !statSync(indexPath).isFile()) {
    return { ok: false, errors: [`Missing production build: ${indexPath}. Run npm run build first.`] }
  }

  const html = readFileSync(indexPath, 'utf8')

  // 1. Script tags: exactly one external module script, zero inline JS.
  const scriptRe = /<script\b([^>]*)>([\s\S]*?)<\/script\s*>/gi
  const scripts = []
  let sm
  while ((sm = scriptRe.exec(html)) !== null) scripts.push({ attrs: sm[1], body: sm[2] })
  // Catch unclosed or non-standard script tags too.
  const openScriptCount = (html.match(/<script\b/gi) || []).length
  if (openScriptCount !== scripts.length) errors.push(`index.html: malformed/unclosed <script> tags (${openScriptCount} open vs ${scripts.length} closed)`)
  if (scripts.length !== 1) {
    errors.push(`index.html: expected exactly 1 external ESM <script>, found ${scripts.length} (single-ESM contract)`)
  }
  for (const s of scripts) {
    const srcMatch = /\bsrc\s*=\s*(?:"([^"]+)"|'([^']+)')/i.exec(s.attrs)
    const typeMatch = /\btype\s*=\s*(?:"([^"]+)"|'([^']+)')/i.exec(s.attrs)
    const src = srcMatch ? (srcMatch[1] || srcMatch[2]) : ''
    const type = typeMatch ? (typeMatch[1] || typeMatch[2]) : ''
    if (s.body.trim() !== '') errors.push('index.html: inline script content is forbidden (CSP script-src \'self\' and no inline loader)')
    if (type !== 'module') errors.push(`index.html: script must be type="module", got "${type}"`)
    if (!src) errors.push('index.html: script must have external src')
    else checkLocalWebAssetUrl(src, 'script src', errors)
    if (/\bnomodule\b/i.test(s.attrs)) errors.push('index.html: nomodule attribute indicates legacy dual-bundle mode')
    if (/\basync\b/i.test(s.attrs)) errors.push('index.html: entry module script must not be async')
  }

  // 2. Stylesheets, icons and modulepreload links: all external same-origin /assets/.
  const linkRe = /<link\b[^>]*>/gi
  const links = html.match(linkRe) || []
  for (const tag of links) {
    const hrefMatch = /\bhref\s*=\s*(?:"([^"]+)"|'([^']+)')/i.exec(tag)
    if (!hrefMatch) {
      errors.push(`index.html: <link> without href: ${tag}`)
      continue
    }
    checkLocalWebAssetUrl(hrefMatch[1] || hrefMatch[2], '<link href>', errors)
  }
  if (/<link\b[^>]*\brel\s*=\s*["']modulepreload["']/i.test(html)) {
    // Not a failure by itself (preload of same single chunk is fine), just informational.
  }

  // 3. No inline <style> blocks, inline event handlers, or srcset data: URLs.
  if (/<style\b/i.test(html)) errors.push('index.html: inline <style> block forbidden under style-src \'self\'')
  const onAttr = /<[a-zA-Z][^>]*\s(on[a-zA-Z]+)\s*=/g
  let om
  while ((om = onAttr.exec(html)) !== null) {
    // `<svg>` attributes like `on...` are not present in icon-sprite, but avoid matching benign names.
    errors.push(`index.html: inline event handler attribute ${om[1]}= forbidden by CSP`)
  }

  // 4. Files in dist/assets: no legacy/SystemJS chunks, every file servable, CSS URLs valid.
  const assetsDir = join(root, 'assets')
  if (!existsSync(assetsDir)) {
    errors.push('Missing dist/assets directory')
  } else {
    const files = walkFiles(assetsDir)
    for (const file of files) {
      const name = file.slice(assetsDir.length + 1).split(sep).join('/')
      if (/legacy/i.test(name)) errors.push(`legacy-named chunk present in dist (single-ESM violated): assets/${name}`)
      const ext = extname(file).toLowerCase().replace(/^\./, '')
      if (!ALLOWED_ASSET_EXTENSIONS.has(ext)) {
        errors.push(`File extension .${ext} cannot be served by LocalWebServer: assets/${name}`)
      }
      if (statSync(file).size > MAX_ASSET_BYTES) {
        errors.push(`Asset exceeds LocalWebServer MaxAssetBytes (16 MiB): assets/${name}`)
      }
      if (ext === 'js') {
        const code = readFileSync(file, 'utf8')
        if (/\bSystem\.(?:import|register)\s*\(/.test(code)) {
          errors.push(`SystemJS loader code found in ESM bundle: assets/${name}`)
        }
      } else if (ext === 'css') {
        const css = readFileSync(file, 'utf8')
        const urlRe = /\burl\(\s*([^)]+?)\s*\)/gi
        let um
        while ((um = urlRe.exec(css)) !== null) {
          const raw = um[1].replace(/^['"]|['"]$/g, '')
          if (!raw || raw.startsWith('#')) continue
          // CSS url() inside /assets/x.css resolves relative to /assets/ unless root-relative.
          const absolute = raw.startsWith('/') ? raw : '/assets/' + raw
          checkLocalWebAssetUrl(absolute, `CSS url(${raw}) in assets/${name}`, errors)
        }
      }
    }
  }

  return { ok: errors.length === 0, errors, scriptCount: scripts.length }
}

export function main(argv = process.argv.slice(2)) {
  const result = verifyChrome78Dist(argv[0] || DEFAULT_DIST)
  if (!result.ok) {
    console.error('Production dist Chrome 78 contract check FAILED:')
    for (const e of result.errors) console.error('  - ' + e)
    process.exitCode = 1
    return
  }
  console.log(`Production dist Chrome 78 contract check OK (single external ESM, no inline loader, LocalWebServer-compatible assets)`)
}

const invokedAs = process.argv[1] ? resolve(process.argv[1]) : ''
if (invokedAs && fileURLToPath(import.meta.url) === invokedAs) {
  main()
}
