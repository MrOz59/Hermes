<script setup lang="ts">
import { computed, onBeforeUnmount, onMounted, ref, shallowRef, watch } from 'vue'
import { addTrafficSample, isTrafficSample, trafficWindowMs, type BandwidthHistory, type BandwidthPoint } from './streamTraffic'

defineProps<{ selectableSessions?: number[] }>()
const emit = defineEmits<{ selectStream: [id: number] }>()

const storageKey = 'hermes.showVideoBandwidth'
const palette = [
  'var(--bandwidth-blue)',
  'var(--bandwidth-teal)',
  'var(--bandwidth-violet)',
  'var(--bs-warning-text-emphasis)',
  'var(--bs-success-text-emphasis)',
]
const width = 600
const height = 156
const plotTop = 5
const plotBottom = height - 5
const number = new Intl.NumberFormat(undefined, { maximumFractionDigits: 1 })
const enabled = ref(false)
const unavailable = ref(false)
const history = shallowRef<BandwidthHistory | null>(null)
const series = computed(() => history.value?.series ?? [])
const hasRates = computed(() => series.value.some(line => line.points.some(point => point.mbps !== null)))
const maxRate = computed(() => {
  const peak = Math.max(0, ...series.value.flatMap(line => line.points.map(point => point.mbps ?? 0)))
  return Math.max(2, Math.ceil(peak / 2) * 2)
})
const windowStart = computed(() => (history.value?.time ?? 0) - trafficWindowMs)
const plottedSeries = computed(() => series.value.map(line => ({
  ...line,
  ...drawSeries(line.points),
})))
const hasLoss = computed(() => plottedSeries.value.some(line => line.lossMarks))
const gaps = computed(() => history.value?.gaps ?? [])
const windowSeconds = trafficWindowMs / 1000
const cursorSeconds = ref(windowSeconds)
const hovered = ref(false)
const sliderFocused = ref(false)
const inspection = computed(() => {
  const data = history.value
  if (!data || (!hovered.value && !sliderFocused.value)) return null
  const requested = windowStart.value + cursorSeconds.value * 1000
  const gap = data.gaps.some(interval => requested > interval.from && requested <= interval.to)
  let nearest: number | null = null
  let distance = 1500
  if (!gap) {
    for (const line of data.series) {
      for (const point of line.points) {
        const difference = Math.abs(point.time - requested)
        if (difference < distance) {
          nearest = point.time
          distance = difference
        }
      }
    }
  }
  const time = nearest ?? requested
  return {
    x: xAt(time),
    behind: Math.round((data.time - time) / 1000),
    gap,
    readings: data.series.flatMap(line => {
      const point = line.points.find(point => point.time === nearest)
      return point && point.mbps !== null ? [{ id: line.id, name: line.name, mbps: point.mbps, loss: point.lossReported }] : []
    }),
  }
})
let activeRequest: AbortController | null = null
let timer: number | undefined

function moveCursor(event: PointerEvent) {
  if (event.pointerType !== 'mouse' || event.buttons !== 0 || !(event.currentTarget instanceof HTMLInputElement)) return
  const plot = event.currentTarget.getBoundingClientRect()
  if (plot.width === 0) return
  const progress = Math.min(1, Math.max(0, (event.clientX - plot.left) / plot.width))
  cursorSeconds.value = Math.round(progress * windowSeconds)
  hovered.value = true
}

function xAt(time: number): number {
  return Math.max(0, (time - windowStart.value) * width / trafficWindowMs)
}

function drawSeries(points: BandwidthPoint[]) {
  const trace: string[] = []
  const fill: string[] = []
  const loss: string[] = []
  const lossMarks: string[] = []
  let firstX = 0
  let previous: { x: number; y: number; position: string } | null = null

  for (const { time, mbps, lossReported } of points) {
    const x = xAt(time)
    if (mbps === null) {
      if (previous) fill.push(`V${plotBottom}H${firstX}Z`)
      previous = null
      // Place a report received across a gap at the edge of the plot.
      // It has a time, but there is no Mbps coordinate for it.
      if (lossReported) lossMarks.push(`M${x.toFixed(1)} 1v8`)
      continue
    }
    const y = plotTop + (1 - mbps / maxRate.value) * (plotBottom - plotTop)
    const position = `${x.toFixed(1)} ${y.toFixed(1)}`
    if (previous) {
      // Controls stay between the measured endpoints so the curve cannot
      // overshoot either rate. A missing sample ends the curve above.
      const mid = ((previous.x + x) / 2).toFixed(1)
      const curve = `C${mid} ${previous.y.toFixed(1)} ${mid} ${y.toFixed(1)} ${position}`
      trace.push(curve)
      fill.push(curve)
      if (lossReported) loss.push(`M${previous.position}${curve}`)
    } else {
      // Show a round point even before the second reading is available.
      firstX = Number(x.toFixed(1))
      trace.push(`M${position}h0`)
      fill.push(`M${firstX} ${plotBottom}L${position}`)
    }
    if (lossReported) lossMarks.push(`M${position}h0`)
    previous = { x, y, position }
  }
  if (previous) fill.push(`V${plotBottom}H${firstX}Z`)
  return {
    trace: trace.join(' '),
    fill: fill.join(' '),
    loss: loss.join(' '),
    lossMarks: lossMarks.join(' '),
  }
}

async function poll() {
  const request = new AbortController()
  activeRequest = request
  const timeout = window.setTimeout(() => request.abort(), 5000)
  try {
    const response = await fetch('./api/sessions/video-traffic', { cache: 'no-store', signal: request.signal })
    if (!response.ok) throw new Error('Unable to read video traffic')
    const sample: unknown = await response.json()
    if (!isTrafficSample(sample)) throw new Error('Invalid video traffic sample')
    if (activeRequest === request) {
      history.value = addTrafficSample(history.value, sample, unavailable.value)
      unavailable.value = false
    }
  } catch {
    if (activeRequest === request) unavailable.value = true
  } finally {
    window.clearTimeout(timeout)
    if (activeRequest === request) {
      activeRequest = null
      timer = window.setTimeout(poll, 1000)
    }
  }
}

function stopPolling() {
  window.clearTimeout(timer)
  activeRequest?.abort()
  activeRequest = null
}

function updatePolling() {
  stopPolling()
  if (enabled.value && !document.hidden) void poll()
}

watch(enabled, value => {
  try {
    localStorage.setItem(storageKey, value ? '1' : '0')
  } catch {
    // The switch also works with browser storage disabled.
  }
  if (!value) {
    history.value = null
    unavailable.value = false
    hovered.value = false
    sliderFocused.value = false
    cursorSeconds.value = windowSeconds
  }
  updatePolling()
})

onMounted(() => {
  try {
    enabled.value = localStorage.getItem(storageKey) === '1'
  } catch {
    // Leave the graph off when browser storage is unavailable.
  }
  document.addEventListener('visibilitychange', updatePolling)
})

onBeforeUnmount(() => {
  stopPolling()
  document.removeEventListener('visibilitychange', updatePolling)
})
</script>

<template>
  <section class="portal-panel bandwidth-card" :class="{ 'bandwidth-card--plotted': enabled && hasRates }"
           aria-labelledby="video-bandwidth-heading">
    <div class="bandwidth-heading">
      <h2 id="video-bandwidth-heading" class="portal-heading mb-0">
        <i class="fa-solid fa-chart-line" aria-hidden="true"></i>
        {{ $t('video_bandwidth.title') }}
      </h2>
      <label class="form-check form-switch mb-0">
        <input v-model="enabled" class="form-check-input" type="checkbox" role="switch">
        <span class="form-check-label">{{ $t('video_bandwidth.show_graph') }}</span>
      </label>
    </div>
    <template v-if="enabled">
      <p v-if="unavailable" class="text-body-secondary mb-0" role="status">{{ $t('video_bandwidth.unavailable') }}</p>
      <div v-if="hasRates" class="bandwidth-content">
        <ul class="bandwidth-legend list-unstyled mb-0">
          <li v-for="line in series" :key="line.id">
            <component :is="selectableSessions?.includes(line.id) ? 'button' : 'div'" class="bandwidth-readout"
                       :style="{ '--bandwidth-series': palette[line.color % palette.length] }"
                       :type="selectableSessions?.includes(line.id) ? 'button' : undefined"
                       :aria-controls="selectableSessions?.includes(line.id) ? 'dashboard-client-detail' : undefined"
                       @click="selectableSessions?.includes(line.id) && emit('selectStream', line.id)">
              <svg class="bandwidth-key" width="18" height="8" viewBox="0 0 18 8" aria-hidden="true">
                <path d="M2 4H16"></path>
              </svg>
              <span class="bandwidth-name">{{ line.name || $t('video_bandwidth.unnamed', { id: line.id }) }}</span>
              <strong class="bandwidth-value">
                {{ unavailable || line.points.at(-1)?.mbps == null ? '—' : $t('video_bandwidth.rate', { n: number.format(line.points.at(-1)!.mbps!) }) }}
              </strong>
              <i v-if="selectableSessions?.includes(line.id)" class="fa-solid fa-angle-right" aria-hidden="true"></i>
            </component>
          </li>
        </ul>
        <div class="bandwidth-chart">
          <div class="bandwidth-ticks text-body-secondary" aria-hidden="true">
            <span v-for="tick in [maxRate, maxRate / 2, 0]" :key="tick">
              {{ tick === maxRate ? $t('video_bandwidth.rate', { n: number.format(tick) }) : number.format(tick) }}
            </span>
          </div>
          <div class="bandwidth-graph">
            <svg class="bandwidth-plot" :viewBox="'0 0 ' + width + ' ' + height" preserveAspectRatio="none"
                 role="img" :aria-label="$t('video_bandwidth.chart_label')"
                 :aria-describedby="hasLoss || gaps.length ? 'bandwidth-events' : undefined">
              <defs>
                <linearGradient v-for="line in plottedSeries" :key="line.id" :id="'bandwidth-fill-' + line.id"
                                x1="0" x2="0" y1="0" y2="100%">
                  <stop offset="0%" :style="{ stopColor: palette[line.color % palette.length] }" stop-opacity=".36"></stop>
                  <stop offset="52%" :style="{ stopColor: palette[line.color % palette.length] }" stop-opacity=".12"></stop>
                  <stop offset="100%" :style="{ stopColor: palette[line.color % palette.length] }" stop-opacity="0"></stop>
                </linearGradient>
              </defs>
              <rect v-for="gap in gaps" :key="gap.to" class="bandwidth-gap"
                    :x="xAt(gap.from)" :width="xAt(gap.to) - xAt(gap.from)" :y="plotTop" :height="plotBottom - plotTop"></rect>
              <line v-for="y in [plotTop, height / 2, plotBottom]" :key="y" x1="0" :y1="y" :x2="width" :y2="y"></line>
              <path v-for="line in plottedSeries" :key="line.id" :d="line.fill"
                    :fill="'url(#bandwidth-fill-' + line.id + ')'"></path>
              <path v-for="line in plottedSeries" :key="line.id" class="bandwidth-ridge" :d="line.trace"
                    :style="{ color: palette[line.color % palette.length] }"></path>
              <path v-for="line in plottedSeries" :key="line.id" class="bandwidth-trace" :d="line.trace"
                    :style="{ color: palette[line.color % palette.length] }"></path>
              <template v-for="line in plottedSeries" :key="line.id">
                <path v-if="line.loss" class="bandwidth-loss" :d="line.loss"></path>
                <path v-if="line.lossMarks" class="bandwidth-loss-mark" :d="line.lossMarks"></path>
              </template>
              <line v-if="inspection" class="bandwidth-cursor" :x1="inspection.x" :x2="inspection.x" :y1="plotTop" :y2="plotBottom"></line>
            </svg>
            <input v-model.number="cursorSeconds" class="bandwidth-inspect" type="range" min="0" :max="windowSeconds"
                   :aria-label="$t('video_bandwidth.inspect')"
                   :aria-valuetext="$t('video_bandwidth.seconds_ago', { count: windowSeconds - cursorSeconds })"
                   :aria-describedby="inspection ? 'bandwidth-sample' : undefined"
                   @pointermove="moveCursor" @pointerleave="hovered = false" @focus="sliderFocused = true" @blur="sliderFocused = false">
            <div v-if="inspection" id="bandwidth-sample" class="bandwidth-sample"
                 :style="{ '--sample-x': inspection.x / width * 100 + '%' }" :aria-live="sliderFocused ? 'polite' : 'off'">
              <strong>{{ inspection.behind ? $t('video_bandwidth.seconds_ago', { count: inspection.behind }) : $t('video_bandwidth.now') }}</strong>
              <ul v-if="inspection.readings.length" class="list-unstyled mb-0">
                <li v-for="reading in inspection.readings" :key="reading.id">
                  <span>
                    <i v-if="reading.loss" class="fa-solid fa-circle-exclamation bandwidth-loss-key" :aria-label="$t('video_bandwidth.loss_reported')"></i>
                    {{ reading.name || $t('video_bandwidth.unnamed', { id: reading.id }) }}
                  </span>
                  <b>{{ $t('video_bandwidth.rate', { n: number.format(reading.mbps) }) }}</b>
                </li>
              </ul>
              <div v-else>{{ $t(inspection.gap ? 'video_bandwidth.sample_gap' : 'video_bandwidth.no_sample') }}</div>
            </div>
          </div>
          <div class="bandwidth-times text-body-secondary">
            <span>{{ $t('video_bandwidth.minute_ago') }}</span>
            <span>{{ $t(unavailable ? 'video_bandwidth.last_sample' : 'video_bandwidth.now') }}</span>
          </div>
        </div>
        <div v-if="hasLoss || gaps.length" id="bandwidth-events" class="bandwidth-events text-body-secondary small">
          <span v-if="hasLoss">
            <i class="fa-solid fa-circle-exclamation bandwidth-loss-key" aria-hidden="true"></i>
            {{ $t('video_bandwidth.loss_reported') }}
          </span>
          <span v-if="gaps.length">
            <i class="fa-solid fa-square" aria-hidden="true"></i>
            {{ $t('video_bandwidth.sample_gap') }}
          </span>
        </div>
        <p class="text-body-secondary small mb-0">{{ $t('video_bandwidth.description') }}</p>
      </div>
      <p v-else-if="!unavailable" class="text-body-secondary mb-0" role="status">
        {{ $t(history && !series.length ? 'video_bandwidth.no_streams' : 'video_bandwidth.collecting') }}
      </p>
    </template>
  </section>
</template>

<style scoped>
.bandwidth-card,
.bandwidth-content {
  display: flex;
  flex-direction: column;
  gap: .8rem;
}

.bandwidth-content,
.bandwidth-chart { flex: 1; }

.bandwidth-card {
  --bandwidth-blue: #2158ba;
  --bandwidth-teal: #007263;
  --bandwidth-violet: #7135ab;
  --bandwidth-loss-color: #ba243b;
}

[data-bs-theme="dark"] .bandwidth-card {
  --bandwidth-blue: #8abaff;
  --bandwidth-teal: #5ce5cd;
  --bandwidth-violet: #d2a9ff;
  --bandwidth-loss-color: #ff8999;
}

.bandwidth-card--plotted {
  border-color: color-mix(in srgb, var(--hermes-accent) 40%, var(--hermes-outline));
}

.bandwidth-heading,
.bandwidth-times {
  display: flex;
  align-items: center;
  justify-content: space-between;
  flex-wrap: wrap;
  gap: .5rem 1rem;
}

.bandwidth-legend {
  display: grid;
  grid-template-columns: repeat(auto-fit, minmax(min(100%, 13rem), 1fr));
  gap: .5rem;
}

.bandwidth-readout {
  display: flex;
  align-items: center;
  gap: .5rem;
  width: 100%;
  height: 100%;
  padding: .4rem .6rem;
  border: 1px solid color-mix(in srgb, var(--bandwidth-series) 25%, var(--hermes-line));
  border-radius: var(--hermes-control-radius);
  background: color-mix(in srgb, var(--bandwidth-series) 9%, var(--hermes-tile));
  color: var(--bs-body-color);
  text-align: start;
}

button.bandwidth-readout:hover { border-color: var(--hermes-accent); }
.bandwidth-readout > i { color: var(--hermes-accent-text); font-size: .75rem; }

.bandwidth-key { flex: none; color: var(--bandwidth-series); }

.bandwidth-name {
  overflow-wrap: anywhere;
}

.bandwidth-legend strong {
  margin-inline-start: auto;
  white-space: nowrap;
  color: var(--bandwidth-series);
  font-size: 1.04rem;
}

.bandwidth-chart {
  display: grid;
  grid-template-columns: auto minmax(0, 1fr);
  grid-template-rows: minmax(clamp(8.5rem, 18vw, 11.5rem), 1fr) auto;
  gap: .25rem .55rem;
  font-size: .8rem;
  font-variant-numeric: tabular-nums;
  padding: .55rem .65rem .4rem;
  border: 1px solid var(--hermes-line);
  border-radius: var(--hermes-control-radius);
  background: var(--hermes-plot-surface);
}

.bandwidth-ticks {
  display: flex;
  flex-direction: column;
  justify-content: space-between;
  text-align: end;
}

.bandwidth-graph {
  position: relative;
  min-width: 0;
  direction: ltr;
}

.bandwidth-graph:focus-within {
  outline: 2px solid var(--hermes-accent-text);
  outline-offset: 3px;
}

.bandwidth-inspect {
  position: absolute;
  inset: 0;
  width: 100%;
  height: 100%;
  opacity: 0;
  cursor: crosshair;
  touch-action: pan-y;
}

.bandwidth-sample {
  position: absolute;
  top: .4rem;
  left: clamp(.2rem, calc(var(--sample-x) + .4rem), calc(100% - 12rem));
  width: min(calc(100% - .4rem), 11.8rem);
  padding: .45rem .6rem;
  border: 1px solid var(--hermes-accent);
  border-radius: var(--hermes-control-radius);
  background: var(--hermes-panel);
  box-shadow: var(--hermes-panel-shadow);
  pointer-events: none;
  color: var(--bs-body-color);
}

.bandwidth-sample li {
  display: flex;
  justify-content: space-between;
  gap: .5rem;
  margin-top: .25rem;
}

.bandwidth-sample li span { overflow-wrap: anywhere; }
.bandwidth-sample li b { white-space: nowrap; }

.bandwidth-plot {
  display: block;
  width: 100%;
  height: 100%;
  overflow: visible;
  direction: ltr;
}

.bandwidth-plot line {
  stroke: var(--hermes-line);
  vector-effect: non-scaling-stroke;
}

.bandwidth-plot .bandwidth-cursor {
  stroke: var(--hermes-accent-text);
  stroke-dasharray: 3 3;
  stroke-width: 1.25;
}

.bandwidth-gap {
  fill: var(--bs-secondary-color);
  fill-opacity: .16;
}

:is(.bandwidth-trace, .bandwidth-ridge, .bandwidth-loss, .bandwidth-loss-mark),
.bandwidth-key path {
  fill: none;
  stroke: currentColor;
  stroke-width: 2.8;
  stroke-linecap: round;
  stroke-linejoin: round;
  vector-effect: non-scaling-stroke;
}

.bandwidth-plot .bandwidth-ridge {
  stroke-width: 7.5;
  stroke-opacity: .17;
}

.bandwidth-plot :is(.bandwidth-loss, .bandwidth-loss-mark) {
  stroke: var(--bandwidth-loss-color);
  stroke-width: 3.6;
}

.bandwidth-plot .bandwidth-loss-mark {
  stroke-width: 5;
}

.bandwidth-events {
  display: flex;
  flex-wrap: wrap;
  gap: .35rem 1rem;
}

.bandwidth-events i {
  margin-inline-end: .2rem;
}

.bandwidth-loss-key { color: var(--bandwidth-loss-color); }

.bandwidth-times {
  grid-column: 2;
  direction: ltr;
}

.bandwidth-value {
  font-variant-numeric: tabular-nums;
}
</style>
