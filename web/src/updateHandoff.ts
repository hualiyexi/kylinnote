import { ref } from 'vue'
import { ApiError, type createApi } from './api.ts'

type HandoffApi = Pick<ReturnType<typeof createApi>, 'updateHandoff' | 'leaveUpdateHandoff'>

export function useUpdateHandoff(api: HandoffApi, dirty: () => boolean, canSave: () => string,
                                 save: () => Promise<string>, report: (message: string) => void) {
  const clientId = Array.from(crypto.getRandomValues(new Uint8Array(16)), byte => byte.toString(16).padStart(2, '0')).join('')
  const holding = ref(false)
  const status = ref('')
  let mounted = false
  let running = false
  let again = false
  let timer = 0
  let reported = ''

  async function poll() {
    if (!mounted) return
    if (running) { again = true; return }
    window.clearTimeout(timer)
    running = true
    try {
      const state = await api.updateHandoff('poll', { clientId, dirty: dirty() })
      if (!mounted) return
      if (state.phase === 'idle' || state.phase === 'failed') {
        holding.value = false
        status.value = ''
        if (state.phase === 'failed' && state.handshakeId !== reported) {
          reported = state.handshakeId
          report(state.message || '更新已取消，可以继续编辑。')
        }
        return
      }
      if (state.phase === 'committing' || state.acknowledged) {
        holding.value = true
        status.value = '编辑已保存，正在交接安装。请等待应用重新打开。'
        return
      }
      let reason = canSave()
      if (!reason) {
        holding.value = true
        status.value = '正在保存编辑并准备更新…'
        reason = await save()
        if (!mounted) return
      }
      const reply = await api.updateHandoff('ack', {
        clientId, handshakeId: state.handshakeId, ok: !reason, ...(reason ? { message: reason.slice(0, 200) } : {}),
      })
      if (!mounted) return
      if (reply.phase === 'failed') {
        holding.value = false
        reported = reply.handshakeId
        report(reply.message || reason || '更新已取消，可以继续编辑。')
      } else if (reply.phase === 'idle') {
        holding.value = false
      }
    } catch (error) {
      if (error instanceof ApiError && error.status === 401) {
        mounted = false
        holding.value = false
      } else if (holding.value && error instanceof ApiError && error.status === 0) {
        status.value = '已与应用断开连接。等待新版启动，或在托盘中重新打开应用。'
      }
    } finally {
      running = false
      if (mounted) {
        const delay = again ? 0 : holding.value ? 400 : 2000
        again = false
        timer = window.setTimeout(poll, delay)
      }
    }
  }

  function start() {
    if (mounted) return
    mounted = true
    void poll()
  }

  function pageHide() {
    if (!mounted) return
    stop()
    void api.leaveUpdateHandoff(clientId, dirty()).catch(() => {})
  }

  function stop() {
    mounted = false
    window.clearTimeout(timer)
  }

  return { holding, status, start, stop, pageHide, poll }
}
