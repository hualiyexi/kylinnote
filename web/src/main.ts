import { createApp } from 'vue'
import { createPinia } from 'pinia'
import App from './App.vue'
import { readLaunch } from './launch.ts'
import { useTasks } from './tasks.ts'
import { installTooltip } from './tooltip.ts'
import './style.css'
import './workspace.css'
import './detail.css'
import './tags.css'

const { token, taskId, quick } = readLaunch(window)
const pinia = createPinia()
const app = createApp(App, { quick, taskId }).use(pinia)
installTooltip(app)
// Tab and the navigation keys enter keyboard mode; any pointer press leaves it, so a
// mouse click never shows the focus ring (Chrome 78 has no :focus-visible).
const navKeys = new Set(['Tab', 'ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown', 'Home', 'End'])
window.addEventListener('keydown', event => {
  if (navKeys.has(event.key)) document.documentElement.classList.add('keyboard-nav')
}, true)
window.addEventListener('pointerdown', () => document.documentElement.classList.remove('keyboard-nav'), true)
void useTasks(pinia).start(token, taskId)
app.mount('#app')
