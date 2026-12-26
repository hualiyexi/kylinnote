import { defineConfig } from 'vite'
import vue from '@vitejs/plugin-vue'
import nativeIcons from './icon-sprite.mjs'

export default defineConfig({
  plugins: [vue(), nativeIcons],
  build: {
    target: 'chrome78',
    cssTarget: 'chrome78',
    outDir: 'dist',
    // Keep assets as same-origin files, including small icons (no data: CSP exception).
    assetsInlineLimit: 0,
  },
})
