import { createApp } from 'vue'
import { createPinia } from 'pinia'
import App from './App.vue'
import { readLaunch } from './launch.ts'
import { useTasks } from './tasks.ts'
import './style.css'
import './workspace.css'
import './detail.css'

const { token, taskId, quick } = readLaunch(window)
const pinia = createPinia()
const app = createApp(App, { quick }).use(pinia)
void useTasks(pinia).start(token, taskId)
app.mount('#app')
