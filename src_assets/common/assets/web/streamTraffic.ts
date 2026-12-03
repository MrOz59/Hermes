export const trafficWindowMs = 60_000
const maximumSampleIntervalMs = 2_500

export type TrafficSample = {
  status: true
  sampled_at_ms: number
  sessions: { id: number; client_name: string; bytes_sent: string; reported_lost_frames?: string }[]
}

export type BandwidthPoint = { time: number; mbps: number | null; lossReported: boolean }
export type BandwidthHistory = {
  time: number
  gaps: { from: number; to: number }[]
  series: {
    id: number
    name: string
    bytes: bigint
    lostFrames: bigint | undefined
    color: number
    points: BandwidthPoint[]
  }[]
}

function isCounter(value: unknown): value is string {
  return typeof value === 'string' && /^\d{1,20}$/.test(value)
}

export function isTrafficSample(value: unknown): value is TrafficSample {
  if (!value || typeof value !== 'object') return false
  const sample = value as Record<string, unknown>
  return sample.status === true &&
    Number.isSafeInteger(sample.sampled_at_ms) &&
    Array.isArray(sample.sessions) &&
    sample.sessions.every(session =>
      session && Number.isSafeInteger(session.id) && typeof session.client_name === 'string' &&
      isCounter(session.bytes_sent) &&
      (session.reported_lost_frames === undefined || isCounter(session.reported_lost_frames)),
    )
}

export function addTrafficSample(previous: BandwidthHistory | null, sample: TrafficSample, pollFailed = false): BandwidthHistory {
  const time = sample.sampled_at_ms
  const elapsed = previous ? time - previous.time : 0
  const windowStart = time - trafficWindowMs
  const missed = elapsed > maximumSampleIntervalMs || pollFailed
  const gaps = elapsed > 0 && previous ? previous.gaps.filter(gap => gap.to > windowStart) : []
  if (previous && elapsed > 0 && missed) gaps.push({ from: previous.time, to: time })

  const prior = new Map(elapsed > 0 ? previous?.series.map(series => [series.id, series]) : [])
  const usedColors = new Set(sample.sessions.flatMap(({ id }) => prior.has(id) ? [prior.get(id)!.color] : []))

  return {
    time,
    gaps,
    series: sample.sessions.map(session => {
      const before = prior.get(session.id)
      const bytes = BigInt(session.bytes_sent)
      const lostFrames = session.reported_lost_frames === undefined ? undefined : BigInt(session.reported_lost_frames)
      const continuous = before && bytes >= before.bytes
      // Keep each plotted rate local to a continuous sampling interval.
      const mbps = continuous && !missed
        ? Number(bytes - before.bytes) * 8 / (elapsed * 1000)
        : null
      const beforeLoss = continuous ? before.lostFrames : undefined
      const lossReported = beforeLoss !== undefined && lostFrames !== undefined && lostFrames > beforeLoss
      const points = continuous ? before.points.filter(point => point.time > windowStart) : []
      points.push({ time, mbps, lossReported })

      let color = before?.color ?? 0
      if (!before) {
        while (usedColors.has(color)) color++
        usedColors.add(color)
      }

      return { id: session.id, name: session.client_name, bytes, lostFrames, color, points }
    }),
  }
}
