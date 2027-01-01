import { computed, ref } from 'vue'
import { ApiError, type AppSettings, type AvatarChoice, type createApi } from './api.ts'

export const defaultProductName = '麒麟备忘录'
const avatarTypes = ['image/png', 'image/jpeg', 'image/webp']
const avatarLimit = 4 * 1024 * 1024

export type BuiltInAvatarChoice = Exclude<AvatarChoice, 'custom'>

export interface AvatarVariant {
  id: BuiltInAvatarChoice
  label: string
  tone: 'light' | 'dark' | 'none'
  src: string
}

// Bundled local artwork only; Vite emits same-origin /assets/*.svg files so the
// strict offline CSP (img-src 'self' blob:) and Chrome 78 both keep working.
export const avatarVariants: readonly AvatarVariant[] = [
  { id: 'black', label: '黑色', tone: 'light', src: new URL('./assets/avatars/qilin-memo-black.svg', import.meta.url).href },
  { id: 'white', label: '白色', tone: 'dark', src: new URL('./assets/avatars/qilin-memo-white.svg', import.meta.url).href },
  { id: 'cinnabar', label: '朱砂红', tone: 'light', src: new URL('./assets/avatars/qilin-memo-cinnabar.svg', import.meta.url).href },
  { id: 'transparent', label: '无背景', tone: 'none', src: new URL('./assets/avatars/qilin-memo-transparent.svg', import.meta.url).href },
]

const avatarChoices: readonly AvatarChoice[] = ['custom', 'black', 'white', 'cinnabar', 'transparent']

export function readAvatarChoice(value: unknown): AvatarChoice {
  return avatarChoices.includes(value as AvatarChoice) ? value as AvatarChoice : 'custom'
}

export function useLocalProfile(api: () => ReturnType<typeof createApi>) {
  const productName = ref(defaultProductName)
  const productLogo = ref('')
  const customAvatar = ref('')
  const avatarChoice = ref<AvatarChoice>('custom')
  const avatarError = ref('')
  const avatarBusy = ref(false)
  const activeVariant = computed(() => avatarVariants.find(variant => variant.id === avatarChoice.value) || null)
  const avatarUrl = computed(() => {
    const variant = activeVariant.value
    if (variant) return variant.src
    return customAvatar.value || productLogo.value
  })
  const avatarIsCustom = computed(() => avatarChoice.value === 'custom' && !!customAvatar.value)
  const avatarIsDefault = computed(() => avatarChoice.value === 'custom' && !customAvatar.value)
  const canResetAvatar = computed(() => avatarChoice.value !== 'custom' || !!customAvatar.value)
  const avatarClasses = computed(() => {
    const variant = activeVariant.value
    return {
      'custom-avatar': avatarIsCustom.value,
      'default-avatar': avatarIsDefault.value,
      'builtin-avatar': !!variant,
      'swatch-light': !!variant && variant.tone === 'light',
      'swatch-dark': !!variant && variant.tone === 'dark',
    }
  })
  const avatarAlt = computed(() => {
    if (avatarIsCustom.value) return '自定义头像'
    const variant = activeVariant.value
    return variant ? `${variant.label}头像` : productName.value
  })
  let readId = 0
  let active = true

  function replace(target: typeof customAvatar, image: Blob | null) {
    const old = target.value
    target.value = image ? URL.createObjectURL(image) : ''
    if (old) URL.revokeObjectURL(old)
  }

  function applyAvatarChoice(choice: AvatarChoice) {
    avatarChoice.value = readAvatarChoice(choice)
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
    if (avatarBusy.value || !active) return false
    avatarError.value = ''
    if (file && !avatarTypes.includes(file.type)) {
      avatarError.value = '请选择 PNG、JPEG 或 WebP 图片。'
      return false
    }
    if (file && (!file.size || file.size > avatarLimit)) {
      avatarError.value = '头像图片不能为空，且不能超过 4 MiB。'
      return false
    }
    avatarBusy.value = true
    ++readId // Ignore an earlier read racing this upload or reset.
    try {
      await api().setAvatar(file)
      if (!active) return false
      // The native side resets the stored preference on upload/reset; mirror it
      // immediately so the effective avatar never waits for another request.
      avatarChoice.value = 'custom'
      if (file) await refreshAvatar(true)
      else replace(customAvatar, null)
      return true
    } catch (error) {
      avatarError.value = error instanceof ApiError ? error.message : '未能修改头像，原头像已保留。'
      return false
    } finally {
      avatarBusy.value = false
    }
  }

  async function selectAvatarChoice(choice: AvatarChoice): Promise<AppSettings | null> {
    if (avatarBusy.value || !active || avatarChoice.value === choice) return null
    avatarError.value = ''
    avatarBusy.value = true
    const id = ++readId
    try {
      const saved = await api().setAvatarChoice(choice)
      if (!active || id !== readId) return null
      avatarChoice.value = readAvatarChoice(saved.avatarChoice)
      return saved
    } catch (error) {
      if (active && id === readId)
        avatarError.value = error instanceof ApiError ? error.message : '未能修改头像，原头像已保留。'
      return null
    } finally {
      avatarBusy.value = false
    }
  }

  function disposeProfile() {
    active = false
    avatarChoice.value = 'custom'
    replace(customAvatar, null)
    replace(productLogo, null)
  }

  return { productName, productLogo, avatarUrl, customAvatar, avatarChoice, avatarVariants, avatarIsCustom,
    avatarIsDefault, canResetAvatar, avatarClasses, avatarAlt, avatarError, avatarBusy, loadBrand, refreshAvatar,
    changeAvatar, selectAvatarChoice, applyAvatarChoice, disposeProfile }
}
