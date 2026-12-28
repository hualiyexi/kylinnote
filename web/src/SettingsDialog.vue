<script setup lang="ts">
import { ref } from 'vue'
import { useTasks } from './tasks.ts'
import ProfileAvatar from './ProfileAvatar.vue'

const store = useTasks()
const dialog = ref<HTMLDialogElement>()
const chooseAvatar = ref<HTMLButtonElement>()
const imageInput = ref<HTMLInputElement>()

async function open(focusAvatar = false) {
  if (!await store.flush()) return
  store.commandError = ''
  store.avatarError = ''
  dialog.value?.showModal()
  if (focusAvatar) chooseAvatar.value?.focus()
  void store.refreshAvatar(true)
  await store.loadSettings()
}

function selectedAvatar(event: Event) {
  const input = event.target as HTMLInputElement
  const file = input.files?.[0]
  input.value = ''
  if (file) void store.changeAvatar(file)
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
        <span>登录后自动启动{{ store.productName }}<small>在后台启动，不自动打开网页。关闭浏览器不影响原生提醒和便签。</small></span>
      </label>
      <small v-if="store.settings && !store.settings.autostartWritable" class="settings-note">
        隔离预览不会读取或修改真实自启动项；请在正式安装版中设置。
      </small>
    </section>
    <section class="avatar-settings" aria-labelledby="avatar-settings-title" :aria-busy="store.avatarBusy">
      <h3 id="avatar-settings-title">头像</h3>
      <div class="avatar-setting-row">
        <ProfileAvatar :size="56" />
        <div class="avatar-setting-actions">
          <input ref="imageInput" type="file" accept="image/png,image/jpeg,image/webp" hidden @change="selectedAvatar">
          <button ref="chooseAvatar" type="button" class="plain" :disabled="store.avatarBusy || store.expired" @click="imageInput?.click()">更换头像</button>
          <button type="button" class="text-action" :disabled="!store.customAvatar || store.avatarBusy || store.expired" @click="store.changeAvatar(null)">恢复默认</button>
          <small>仅保存在本机，最大 4 MiB。</small>
        </div>
      </div>
      <p v-if="store.avatarError" class="error" role="alert">{{ store.avatarError }}</p>
    </section>
    <p v-if="store.commandError" class="error" role="alert">{{ store.commandError }}</p>
    <footer><button type="button" class="primary" @click="dialog?.close()">完成</button></footer>
  </dialog>
</template>
