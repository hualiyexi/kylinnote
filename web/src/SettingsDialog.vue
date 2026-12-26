<script setup lang="ts">
import { ref } from 'vue'
import { useTasks } from './tasks.ts'

const store = useTasks()
const dialog = ref<HTMLDialogElement>()

async function open() {
  if (!await store.flush()) return
  store.commandError = ''
  dialog.value?.showModal()
  await store.loadSettings()
}

async function toggle(event: Event) {
  const enabled = (event.target as HTMLInputElement).checked
  await store.changeAutostart(enabled)
}

defineExpose({ open })
</script>

<template>
  <dialog ref="dialog" class="app-settings" aria-labelledby="settings-title">
    <h2 id="settings-title">设置</h2>
    <section aria-labelledby="general-settings">
      <h3 id="general-settings">通用</h3>
      <label class="setting-toggle">
        <input type="checkbox" :checked="store.settings?.autostart"
               :disabled="!store.settings?.autostartWritable || !!store.writing" @change="toggle">
        <span>登录后自动启动麒麟清单<small>在后台启动，不自动打开网页。关闭浏览器不影响原生提醒和便签。</small></span>
      </label>
      <small v-if="store.settings && !store.settings.autostartWritable" class="settings-note">
        隔离预览不会读取或修改真实自启动项；请在正式安装版中设置。
      </small>
    </section>
    <p v-if="store.commandError" class="error" role="alert">{{ store.commandError }}</p>
    <footer><button type="button" class="primary" @click="dialog?.close()">完成</button></footer>
  </dialog>
</template>
