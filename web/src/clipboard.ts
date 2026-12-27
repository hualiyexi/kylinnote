/** Copy user-visible text without ever including the local launch credential. */
export async function copyText(text: string): Promise<boolean> {
  if (navigator.clipboard?.writeText) {
    try {
      await navigator.clipboard.writeText(text)
      return true
    } catch {
      // Older Chromium or a denied permission can still use the synchronous fallback.
    }
  }
  const field = document.createElement('textarea')
  field.value = text
  field.setAttribute('readonly', '')
  field.style.position = 'fixed'
  field.style.left = '-1000px'
  field.style.opacity = '0'
  document.body.appendChild(field)
  field.select()
  field.setSelectionRange(0, text.length)
  let copied = false
  try { copied = document.execCommand('copy') } catch { /* unsupported fallback */ }
  field.remove()
  return copied
}
