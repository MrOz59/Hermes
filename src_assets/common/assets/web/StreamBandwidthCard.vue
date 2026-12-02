<script setup lang="ts">
import { computed, onBeforeUnmount, onMounted, ref, shallowRef, watch } from 'vue'
import { addTrafficSample, isTrafficSample, trafficWindowMs, type BandwidthHistory, type BandwidthPoint } from './streamTraffic'

defineProps<{ selectableSessions?: number[] }>()
const emit = defineEmits<{ selectStream: [id: number] }>()

const storageKey = 'hermes.showVideoBandwidth'
const palette = [
  'var(--hermes-accent-text)',
  'light-dark(#007b71, #5edac7)',
  'light-dark(#7850b6, #c2a2ff)',
  'var(--bs-warning-text-emphasis)',
  'var(--bs-danger-text-emphasis)',
]
const strokePatterns = ['', '6 3', '2 3', '8 3 2 3', '10 3 4 3']
const width = 600
const height = 140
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
let activeRequest: AbortController | null = null
let timer: number | undefined

function linePath(points: BandwidthPoint[]): string {
  const start = (history.value?.time ?? 0) - trafficWindowMs
  const commands: string[] = []
  let penDown = false
  for (const { time, mbps } of points) {
    if (mbps === null) {
      penDown = false
      continue
    }
    const x = (time - start) * width / trafficWindowMs
    const y = 2 + (1 - mbps / maxRate.value) * (height - 4)
    const position = x.toFixed(1) + ' ' + y.toFixed(1)
    // A short round-capped segment makes the first reading visible.
    commands.push(penDown ? 'L' + position : 'M' + position + 'h0')
    penDown = true
  }
  return commands.join(' ')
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
      history.value = addTrafficSample(history.value, sample)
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
  <section class="portal-panel bandwidth-card" aria-labelledby="video-bandwidth-heading">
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
      <p v-else-if="history && !series.length" class="text-body-secondary mb-0" role="status">{{ $t('video_bandwidth.no_streams') }}</p>
      <div v-else-if="hasRates" class="bandwidth-content">
        <ul class="bandwidth-legend list-unstyled mb-0">
          <li v-for="line in series" :key="line.id">
            <component :is="selectableSessions?.includes(line.id) ? 'button' : 'div'" class="bandwidth-readout"
                       :type="selectableSessions?.includes(line.id) ? 'button' : undefined"
                       :aria-controls="selectableSessions?.includes(line.id) ? 'dashboard-client-detail' : undefined"
                       @click="selectableSessions?.includes(line.id) && emit('selectStream', line.id)">
              <svg class="bandwidth-key" width="18" height="8" viewBox="0 0 18 8" aria-hidden="true"
                   :style="{ color: palette[line.color % palette.length] }">
                <path d="M1 4H17" :stroke-dasharray="strokePatterns[line.color % strokePatterns.length]"></path>
              </svg>
              <span class="bandwidth-name">{{ line.name || $t('video_bandwidth.unnamed', { id: line.id }) }}</span>
              <strong class="bandwidth-value">
                {{ line.points.at(-1)?.mbps == null ? '—' : $t('video_bandwidth.rate', { n: number.format(line.points.at(-1)!.mbps!) }) }}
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
          <svg class="bandwidth-plot" :viewBox="'0 0 ' + width + ' ' + height" preserveAspectRatio="none"
               role="img" :aria-label="$t('video_bandwidth.chart_label')">
            <line v-for="y in [2, height / 2, height - 2]" :key="y" x1="0" :y1="y" :x2="width" :y2="y"></line>
            <path v-for="line in series" :key="line.id" :d="linePath(line.points)"
                  :stroke-dasharray="strokePatterns[line.color % strokePatterns.length]"
                  :style="{ color: palette[line.color % palette.length] }"></path>
          </svg>
          <div class="bandwidth-times text-body-secondary">
            <span>{{ $t('video_bandwidth.minute_ago') }}</span>
            <span>{{ $t('video_bandwidth.now') }}</span>
          </div>
        </div>
        <p class="text-body-secondary small mb-0">{{ $t('video_bandwidth.description') }}</p>
      </div>
      <p v-else class="text-body-secondary mb-0" role="status">{{ $t('video_bandwidth.collecting') }}</p>
    </template>
  </section>
</template>

<style scoped>
.bandwidth-card,
.bandwidth-content {
  display: grid;
  gap: .8rem;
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
  padding: .4rem .6rem;
  border: 1px solid var(--hermes-line);
  border-radius: var(--hermes-control-radius);
  background: var(--hermes-tile);
  color: var(--bs-body-color);
  text-align: start;
}

button.bandwidth-readout:hover { border-color: var(--hermes-accent); }
.bandwidth-readout > i { color: var(--hermes-accent-text); font-size: .75rem; }

.bandwidth-key {
  flex: none;
}

.bandwidth-name {
  overflow-wrap: anywhere;
}

.bandwidth-legend strong {
  margin-inline-start: auto;
  white-space: nowrap;
}

.bandwidth-chart {
  display: grid;
  grid-template-columns: auto minmax(0, 1fr);
  gap: .25rem .55rem;
  font-size: .8rem;
  font-variant-numeric: tabular-nums;
}

.bandwidth-ticks {
  display: flex;
  flex-direction: column;
  justify-content: space-between;
  text-align: end;
}

.bandwidth-plot {
  width: 100%;
  height: clamp(7rem, 18vw, 11rem);
  overflow: visible;
  direction: ltr;
}

.bandwidth-plot line {
  stroke: var(--hermes-line);
  vector-effect: non-scaling-stroke;
}

.bandwidth-plot path,
.bandwidth-key path {
  fill: none;
  stroke: currentColor;
  stroke-width: 2;
  stroke-linecap: round;
  stroke-linejoin: round;
  vector-effect: non-scaling-stroke;
}

.bandwidth-times {
  grid-column: 2;
  direction: ltr;
}

.bandwidth-value {
  font-variant-numeric: tabular-nums;
}
</style>
