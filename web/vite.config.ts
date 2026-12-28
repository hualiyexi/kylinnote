import { defineConfig, type Plugin } from 'vite'
import vue from '@vitejs/plugin-vue'
import nativeIcons from './icon-sprite.mjs'

const POLYFILL_ENTRY = '/scripts/chrome78-entry.mjs'
const APP_ENTRY = '/src/main.ts'

// Redirect only Vite's module entry tag to a polyfill-first module wrapper.
// It stays an ordinary <script type="module" src="..."> tag so Vite bundles one
// ESM graph and strict `script-src 'self'` CSP holds (no inline loader or eval).
// Deliberately NOT using @vitejs/plugin-legacy: legacy mode emits SystemJS/legacy
// chunks plus inline loader scripts (incompatible with strict CSP and the
// single-ESM contract). Chrome 78 parses ES modules natively; syntax downleveling
// is handled by build.target = 'chrome78' (esbuild) and missing built-ins by core-js.
function chrome78Entry(): Plugin {
  return {
    name: 'kylinmemo-chrome78-entry',
    transformIndexHtml: {
      order: 'pre',
      handler(html) {
        const tag = new RegExp(`<script\\b[^>]*\\bsrc=["']${APP_ENTRY.replace('/', '\\/')}["'][^>]*><\\/script>`)
        if (!tag.test(html)) throw new Error(`Chrome 78 entry: expected ${APP_ENTRY} module script in index.html`)
        return html.replace(tag, `<script type="module" src="${POLYFILL_ENTRY}"></script>`)
      },
    },
  }
}

export default defineConfig({
  plugins: [chrome78Entry(), vue(), nativeIcons],
  build: {
    target: 'chrome78',
    cssTarget: 'chrome78',
    outDir: 'dist',
    // Modern ESM only: Chrome 78 supports modulepreload natively; single entry chunk.
    modulePreload: { polyfill: false },
    // Keep assets as same-origin files, including small icons (no data: CSP exception).
    assetsInlineLimit: 0,
  },
})
