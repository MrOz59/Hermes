export const trafficWindowMs = 60_000

export type TrafficSample = {
  status: true
  sampled_at_ms: number
  sessions: { id: number; client_name: string; bytes_sent: string }[]
}

export type BandwidthPoint = { time: number; mbps: number | null }
export type BandwidthHistory = {
  time: number
  series: {
    id: number
    name: string
    bytes: bigint
    color: number
    points: BandwidthPoint[]
  }[]
}

export function isTrafficSample(value: unknown): value is TrafficSample {
  if (!value || typeof value !== 'object') return false
  const sample = value as Record<string, unknown>
  return sample.status === true &&
    Number.isSafeInteger(sample.sampled_at_ms) &&
    Array.isArray(sample.sessions) &&
    sample.sessions.every(session =>
      session && Number.isSafeInteger(session.id) && typeof session.client_name === 'string' &&
      typeof session.bytes_sent === 'string' && /^\d{1,20}$/.test(session.bytes_sent),
    )
}

export function addTrafficSample(previous: BandwidthHistory | null, sample: TrafficSample): BandwidthHistory {
  const time = sample.sampled_at_ms
  const elapsed = previous ? time - previous.time : 0
  const prior = new Map(elapsed > 0 ? previous?.series.map(series => [series.id, series]) : [])
  const usedColors = new Set(sample.sessions.flatMap(({ id }) => prior.has(id) ? [prior.get(id)!.color] : []))

  return {
    time,
    series: sample.sessions.map(session => {
      const before = prior.get(session.id)
      const bytes = BigInt(session.bytes_sent)
      const continuous = before && bytes >= before.bytes
      // Leave a gap after a missed sampling interval or a fresh counter.
      const mbps = continuous && elapsed <= 2500
        ? Number(bytes - before.bytes) * 8 / (elapsed * 1000)
        : null
      const points = continuous ? before.points.filter(point => point.time > time - trafficWindowMs) : []
      points.push({ time, mbps })

      let color = before?.color ?? 0
      if (!before) {
        while (usedColors.has(color)) color++
        usedColors.add(color)
      }

      return { id: session.id, name: session.client_name, bytes, color, points }
    }),
  }
}
