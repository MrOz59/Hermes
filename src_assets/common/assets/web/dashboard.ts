import { onBeforeUnmount, onMounted, shallowRef } from 'vue'

export type DeviceReading = {
  name: string
  usage: number | null
  temperature_c: number | null
}

export type Hardware = {
  cpu: DeviceReading
  gpu: DeviceReading
  ram: { total_mib: number | null; used_mib: number | null }
}

export type LiveStream = {
  id: number
  connected_at_ms: number
  codec: string
  width: number
  height: number
  fps: number
  rtt_ms: number | null
  rtt_variation_ms: number | null
  reported_frame_loss_percent: number | null
  recent_loss: boolean
}

type CompletedStream = {
  connected_at_ms: number
  ended_at_ms: number
  duration_seconds: number
}

export type DashboardClient = {
  id: string
  name: string
  live: LiveStream[]
  history: { total_seconds: number; recent: CompletedStream[] } | null
}

type DashboardSnapshot = {
  status: true
  uptime_seconds: number
  active_streams: number
  hardware: Hardware
  clients: DashboardClient[]
}

export function useDashboard() {
  const dashboard = shallowRef<DashboardSnapshot | null>(null)
  const dashboardUnavailable = shallowRef(false)
  let timer: number | undefined
  let active: AbortController | null = null

  async function poll() {
    const request = new AbortController()
    active = request
    const timeout = window.setTimeout(() => request.abort(), 5000)
    try {
      const response = await fetch('./api/dashboard', { cache: 'no-store', signal: request.signal })
      if (!response.ok) throw new Error('Dashboard request failed')
      const data = await response.json() as DashboardSnapshot
      if (data?.status !== true || !data.hardware?.cpu || !data.hardware.gpu || !data.hardware.ram ||
          !Number.isSafeInteger(data.uptime_seconds) || !Number.isSafeInteger(data.active_streams) ||
          !Array.isArray(data.clients) || data.clients.some(client => !client || !Array.isArray(client.live))) {
        throw new Error('Invalid dashboard response')
      }
      if (active === request) {
        dashboard.value = data
        dashboardUnavailable.value = false
      }
    } catch {
      if (active === request) {
        dashboard.value = null
        dashboardUnavailable.value = true
      }
    } finally {
      window.clearTimeout(timeout)
      if (active === request) {
        active = null
        timer = window.setTimeout(poll, 5000)
      }
    }
  }

  function stop() {
    window.clearTimeout(timer)
    active?.abort()
    active = null
  }

  function checkVisibility() {
    stop()
    if (!document.hidden) void poll()
  }

  onMounted(() => {
    document.addEventListener('visibilitychange', checkVisibility)
    checkVisibility()
  })
  onBeforeUnmount(() => {
    stop()
    document.removeEventListener('visibilitychange', checkVisibility)
  })
  return { dashboard, dashboardUnavailable }
}

export function formatDuration(seconds: number): string {
  const duration = Math.max(0, Math.floor(seconds))
  const days = Math.floor(duration / 86400)
  const hours = Math.floor(duration / 3600) % 24
  const minutes = Math.floor(duration / 60) % 60
  const units = { day: days, hour: hours, minute: minutes, second: duration % 60 }
  const parts = Object.entries(units).filter(([, value]) => value > 0).slice(0, 2)
  return (parts.length ? parts : [['second', 0] as const]).map(([unit, value]) =>
    new Intl.NumberFormat(undefined, { style: 'unit', unit, unitDisplay: 'narrow' }).format(value),
  ).join(' ')
}

export function clientIcon(name: string): string[] {
  if (/\bxbox\b/i.test(name)) return ['fa-brands', 'fa-xbox']
  if (/\b(playstation|ps[45])\b/i.test(name)) return ['fa-brands', 'fa-playstation']
  if (/\b(steam deck|rog ally|legion go|handheld)\b/i.test(name)) return ['fa-solid', 'fa-gamepad']
  if (/\b(tv|television|shield|chromecast|tvos)\b/i.test(name)) return ['fa-solid', 'fa-tv']
  if (/\b(ipad|tablet)\b/i.test(name)) return ['fa-solid', 'fa-tablet-screen-button', 'fa-rotate-90']
  if (/\b(iphone|pixel|android|phone|galaxy)\b/i.test(name)) return ['fa-solid', 'fa-mobile-screen-button']
  return ['fa-solid', 'fa-desktop']
}
