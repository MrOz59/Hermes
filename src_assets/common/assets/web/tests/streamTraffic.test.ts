import { describe, expect, it } from 'bun:test'
import { addTrafficSample, isTrafficSample, type TrafficSample } from '../streamTraffic'

function sample(time: number, bytes: string, id = 1, lostFrames?: string): TrafficSample {
  return {
    status: true,
    sampled_at_ms: time,
    sessions: [{ id, client_name: 'Handheld', bytes_sent: bytes, reported_lost_frames: lostFrames }],
  }
}

describe('video bandwidth history', () => {
  it('computes measured Mbps from host time and exact byte deltas', () => {
    const first = addTrafficSample(null, sample(1000, '90071992547409999'))
    expect(first.series[0].points.at(-1)?.mbps).toBeNull()
    const next = addTrafficSample(first, sample(2250, '90071992548972499'))
    expect(next.series[0].points.at(-1)?.mbps).toBe(10)
    const idle = addTrafficSample(next, sample(3250, '90071992548972499'))
    expect(idle.series[0].points.at(-1)?.mbps).toBe(0)
  })

  it('tracks sessions separately and keeps the colors of continuing streams', () => {
    const first = addTrafficSample(null, {
      ...sample(1000, '10'),
      sessions: [
        ...sample(1000, '10').sessions,
        ...sample(1000, '10', 2).sessions,
      ],
    })
    expect(first.series.map(line => line.color)).toEqual([0, 1])
    const next = addTrafficSample(first, sample(2000, '2500010', 2))
    expect(next.series.map(line => [line.id, line.color, line.points.at(-1)?.mbps])).toEqual([[2, 1, 20]])
    const reconnect = addTrafficSample(next, sample(3000, '10000', 3))
    expect(reconnect.series[0].points).toEqual([{ time: 3000, mbps: null, lossReported: false }])
  })

  it('leaves a gap across a missed interval and resumes on the next reading', () => {
    const first = addTrafficSample(null, sample(1000, '1'))
    const second = addTrafficSample(first, sample(2000, '1250001'))
    const gap = addTrafficSample(second, sample(6000, '6250001'))
    const recovered = addTrafficSample(gap, sample(7000, '8750001'))
    expect(recovered.series[0].points.map(point => point.mbps)).toEqual([null, 10, null, 20])
    expect(recovered.gaps).toEqual([{ from: 2000, to: 6000 }])
    expect(recovered.series[0].points.some(point => point.lossReported)).toBe(false)
  })

  it('records a failed poll even when the next reading arrives within the normal interval limit', () => {
    const first = addTrafficSample(null, sample(1000, '1', 1, '0'))
    const recovered = addTrafficSample(first, sample(3000, '1250001', 1, '2'), true)
    expect(recovered.gaps).toEqual([{ from: 1000, to: 3000 }])
    expect(recovered.series[0].points.at(-1)).toEqual({ time: 3000, mbps: null, lossReported: true })
    let history = recovered
    for (let time = 4000; time <= 63000; time += 1000) {
      history = addTrafficSample(history, sample(time, String(time * 1250), 1, '2'))
    }
    expect(history.gaps).toEqual([])
  })

  it('highlights only new loss reported for a continuing session', () => {
    const first = addTrafficSample(null, sample(1000, '1', 1, '90071992547409999'))
    const loss = addTrafficSample(first, sample(2000, '1250001', 1, '90071992547410000'))
    const repeated = addTrafficSample(loss, sample(3000, '2500001', 1, '90071992547410000'))
    const reset = addTrafficSample(repeated, sample(4000, '3750001', 1, '0'))
    expect(reset.series[0].points.map(point => point.lossReported)).toEqual([false, true, false, false])
    expect(addTrafficSample(reset, sample(5000, '5000001', 2, '5')).series[0].points.at(-1)?.lossReported).toBe(false)
    const oldHost = addTrafficSample(reset, sample(5000, '5000001'))
    expect(oldHost.series[0].points.at(-1)).toEqual({ time: 5000, mbps: 10, lossReported: false })
  })

  it('starts a new baseline after counters or the host clock reset', () => {
    const first = addTrafficSample(null, sample(1000, '1000000'))
    const second = addTrafficSample(first, sample(2000, '2000000'))
    expect(addTrafficSample(second, sample(3000, '10')).series[0].points).toEqual([{ time: 3000, mbps: null, lossReported: false }])
    expect(addTrafficSample(second, sample(500, '10')).series[0].points).toEqual([{ time: 500, mbps: null, lossReported: false }])
  })

  it('keeps at most a minute of samples', () => {
    let history = addTrafficSample(null, sample(1000, '0'))
    for (let second = 2; second <= 65; second++) {
      history = addTrafficSample(history, sample(second * 1000, String(second * 1000)))
    }
    expect(history.series[0].points).toHaveLength(60)
    expect(history.series[0].points[0].time).toBe(6000)
  })

  it('requires numeric timestamps and decimal string counters', () => {
    expect(isTrafficSample(sample(1000, '123'))).toBe(true)
    expect(isTrafficSample(sample(1000, '123', 1, '10'))).toBe(true)
    expect(isTrafficSample(sample(1000, '123', 1, '-1'))).toBe(false)
    expect(isTrafficSample(sample(1000, '1e3'))).toBe(false)
    expect(isTrafficSample({ ...sample(1000, '123'), sampled_at_ms: '1000' })).toBe(false)
    expect(isTrafficSample({ ...sample(1000, '123'), sessions: [null] })).toBe(false)
  })
})
