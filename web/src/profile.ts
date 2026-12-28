import { computed, ref } from 'vue'
import { ApiError, type createApi } from './api.ts'

export const defaultProductName = '麒麟备忘录'
const avatarTypes = ['image/png', 'image/jpeg', 'image/webp']
const avatarLimit = 4 * 1024 * 1024

export function useLocalProfile(api: () => ReturnType<typeof createApi>) {
  const productName = ref(defaultProductName)
  const productLogo = ref('')
  const customAvatar = ref('')
  const avatarError = ref('')
  const avatarBusy = ref(false)
  const avatarUrl = computed(() => customAvatar.value || productLogo.value)
  let readId = 0
  let active = true

  function replace(target: typeof customAvatar, image: Blob | null) {
    const old = target.value
    target.value = image ? URL.createObjectURL(image) : ''
    if (old) URL.revokeObjectURL(old)
  }

  async function loadBrand() {
    try {
      const { displayName, logoPng } = await api().brandProfile()
      if (!active) return
      productName.value = displayName
      document.title = displayName
      if (!logoPng) return
      const bytes = Uint8Array.from(atob(logoPng), char => char.charCodeAt(0))
      if (bytes[0] !== 137 || bytes[1] !== 80 || bytes[2] !== 78 || bytes[3] !== 71) return
      replace(productLogo, new Blob([bytes], { type: 'image/png' }))
      const favicon = document.querySelector<HTMLLinkElement>('link[rel="icon"]')
      if (favicon) favicon.href = productLogo.value
    } catch {
      // The packaged product identity remains usable offline.
    }
  }

  async function refreshAvatar(reportError = false) {
    if (!active || (avatarBusy.value && !reportError)) return
    const id = ++readId
    try {
      const image = await api().avatar()
      if (active && id === readId) replace(customAvatar, image)
    } catch {
      if (active && id === readId && reportError) avatarError.value = '未能读取本机头像，请稍后重试。'
    }
  }

  async function changeAvatar(file: File | null) {
    if (avatarBusy.value || !active) return
    avatarError.value = ''
    if (file && !avatarTypes.includes(file.type)) {
      avatarError.value = '请选择 PNG、JPEG 或 WebP 图片。'
      return
    }
    if (file && (!file.size || file.size > avatarLimit)) {
      avatarError.value = '头像图片不能为空，且不能超过 4 MiB。'
      return
    }
    avatarBusy.value = true
    ++readId // Ignore an earlier read racing this upload or reset.
    try {
      await api().setAvatar(file)
      if (!active) return
      if (file) await refreshAvatar(true)
      else replace(customAvatar, null)
    } catch (error) {
      avatarError.value = error instanceof ApiError ? error.message : '未能修改头像，原头像已保留。'
    } finally {
      avatarBusy.value = false
    }
  }

  function disposeProfile() {
    active = false
    replace(customAvatar, null)
    replace(productLogo, null)
  }

  return { productName, avatarUrl, customAvatar, avatarError, avatarBusy, loadBrand, refreshAvatar, changeAvatar, disposeProfile }
}
