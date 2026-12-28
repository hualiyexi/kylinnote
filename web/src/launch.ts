const key = 'kylinmemo.session'

const draftKey = 'kylinmemo.pending'
interface PendingEdit {
  id: string
  revision: string
  title: string
  body: string
  check?: string
  child?: string
  tag?: string | null
  tags?: string[]
}
interface Pending {
  quick: string
  edit: PendingEdit | null
}

// Only unsubmitted edits, only on pagehide, only for the lifetime of this tab.
export function rememberDraft(browser: Window, quick: string, edit: Pending['edit']) {
  try {
    if (quick || edit) browser.sessionStorage.setItem(draftKey, JSON.stringify({ quick, edit }))
    else browser.sessionStorage.removeItem(draftKey)
  } catch { /* beforeunload still guards storage-disabled browsers */ }
}

export function takeDraft(browser: Window): Pending | null {
  try {
    const pending = JSON.parse(browser.sessionStorage.getItem(draftKey) || 'null')
    browser.sessionStorage.removeItem(draftKey)
    if (!pending || typeof pending.quick !== 'string') return null
    const edit = pending.edit
    if (edit && [edit.id, edit.revision, edit.title, edit.body].some(value => typeof value !== 'string')) return null
    if (edit && [edit.check, edit.child].some(value => value !== undefined && typeof value !== 'string')) return null
    if (edit && edit.tag !== undefined && edit.tag !== null && typeof edit.tag !== 'string') return null
    if (edit?.tags !== undefined && (!Array.isArray(edit.tags) || edit.tags.some((tag: unknown) => typeof tag !== 'string'))) return null
    return pending
  } catch {
    return null
  }
}

// Read the fragment once, before mounting Vue.
export function readLaunch(browser: Window) {
  const { location, history } = browser
  const params = new URLSearchParams(location.hash.slice(1))
  let token = params.get('token')
  try {
    if (token !== null) {
      if (token !== browser.sessionStorage.getItem(key)) browser.sessionStorage.removeItem(draftKey)
      browser.sessionStorage.setItem(key, token)
    } else token = browser.sessionStorage.getItem(key)
  } catch {
    // Storage can be disabled. A fresh launch still works for this page's lifetime.
  } finally {
    if (location.hash) history.replaceState(null, '', location.pathname + location.search)
  }
  return { token: token || '', taskId: params.get('task') || '', quick: params.get('quick') === '1' }
}
