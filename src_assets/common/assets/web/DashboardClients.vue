<script setup lang="ts">
import { computed, nextTick } from 'vue'
import { clientIcon, formatDuration, type DashboardClient } from './dashboard'

const props = defineProps<{ clients: DashboardClient[]; selectedId: string | null }>()
const emit = defineEmits<{ select: [id: string] }>()
const date = new Intl.DateTimeFormat(undefined, { dateStyle: 'medium', timeStyle: 'short' })
const number = new Intl.NumberFormat(undefined, { maximumFractionDigits: 2 })
const devices = computed(() => props.clients.map(client => ({
  ...client,
  lastConnected: Math.max(0, ...client.live.map(stream => stream.connected_at_ms),
    ...(client.history?.recent ?? []).map(stream => stream.connected_at_ms)),
  lastEnded: client.history?.recent[0]?.ended_at_ms,
})).sort((a, b) => Number(b.live.length > 0) - Number(a.live.length > 0) || a.name.localeCompare(b.name)))
const selected = computed(() => devices.value.find(client => client.id === props.selectedId) ?? devices.value[0])

async function selectDevice(id: string, event: MouseEvent) {
  emit('select', id)
  if (event.detail && window.matchMedia('(max-width: 680px)').matches) {
    await nextTick()
    document.getElementById('dashboard-client-detail')?.scrollIntoView({ block: 'nearest' })
  }
}
</script>

<template>
  <section class="portal-panel" aria-labelledby="paired-devices-heading">
    <h2 id="paired-devices-heading" class="portal-heading">
      <i class="fa-solid fa-network-wired hermes-icon-rose" aria-hidden="true"></i> {{ $t('dashboard.paired_devices') }}
    </h2>
    <p v-if="!devices.length" class="text-body-secondary mb-0">
      {{ $t('dashboard.no_devices') }} <a href="./pin">{{ $t('dashboard.pair_device') }}</a>
    </p>
    <div v-else-if="selected" class="device-workspace">
      <ul class="device-list list-unstyled mb-0">
        <li v-for="device in devices" :key="device.id">
          <button type="button" class="device-row" :aria-pressed="device.id === selected.id"
                  aria-controls="dashboard-client-detail" @click="selectDevice(device.id, $event)">
            <span class="device-icon" aria-hidden="true"><i :class="clientIcon(device.name)"></i></span>
            <span class="device-label">
              <strong>{{ device.name || $t('dashboard.unnamed_device') }}</strong>
              <small v-if="device.lastConnected">{{ $t('dashboard.last_connected', { at: date.format(device.lastConnected) }) }}</small>
              <small v-if="device.lastEnded">{{ $t('dashboard.last_ended', { at: date.format(device.lastEnded) }) }}</small>
            </span>
            <span class="device-state" :class="{ 'device-streaming': device.live.length }">
              <span class="device-dot" aria-hidden="true"></span>{{ $t(device.live.length ? 'dashboard.streaming' : 'dashboard.idle') }}
            </span>
          </button>
        </li>
      </ul>
      <section id="dashboard-client-detail" class="device-detail" aria-labelledby="dashboard-device-name">
        <div class="device-heading">
          <h3 id="dashboard-device-name">{{ selected.name || $t('dashboard.unnamed_device') }}</h3>
          <small v-if="selected.history" class="text-body-secondary">
            {{ $t('dashboard.total_streamed', { time: formatDuration(selected.history.total_seconds) }) }}
          </small>
        </div>
        <div v-for="stream in selected.live" :key="stream.id" class="live-stream">
          <div class="device-heading">
            <strong>{{ $t('dashboard.stream_format', { width: stream.width, height: stream.height, fps: stream.fps }) }}</strong>
            <span class="device-state health-status" :class="{ 'text-warning-emphasis': stream.recent_loss }"
                  :title="$t('dashboard.health_help')">
              <span class="device-dot" aria-hidden="true"></span>
              {{ $t(stream.recent_loss ? 'dashboard.loss_reported' : stream.reported_frame_loss_percent !== null ? 'dashboard.no_recent_loss' : 'dashboard.limited_feedback') }}
            </span>
          </div>
          <dl class="live-values">
            <div><dt>{{ $t('dashboard.codec') }}</dt><dd>{{ stream.codec || '—' }}</dd></div>
            <div><dt>{{ $t('dashboard.round_trip') }}</dt><dd>{{ stream.rtt_ms === null ? '—' : $t('dashboard.millis', { value: stream.rtt_ms }) }}</dd></div>
            <div>
              <dt :title="$t('dashboard.jitter_help')">{{ $t('dashboard.jitter') }}</dt>
              <dd>{{ stream.rtt_variation_ms === null ? '—' : $t('dashboard.millis', { value: stream.rtt_variation_ms }) }}</dd>
            </div>
            <div>
              <dt :title="$t('dashboard.loss_help')">{{ $t('dashboard.frame_loss') }}</dt>
              <dd>{{ stream.reported_frame_loss_percent === null ? '—' : $t('dashboard.percent', { value: number.format(stream.reported_frame_loss_percent) }) }}</dd>
            </div>
          </dl>
        </div>
        <p v-if="!selected.live.length && !selected.history" class="small text-body-secondary mb-0">
          {{ $t('dashboard.no_history') }}
        </p>
        <details v-if="selected.history?.recent.length" :key="selected.id" class="device-history">
          <summary>{{ $t('dashboard.recent_streams') }}</summary>
          <ol class="list-unstyled mb-0 history-list">
            <li v-for="(entry, index) in selected.history.recent" :key="index">
              <dl>
                <div><dt>{{ $t('dashboard.connected') }}</dt><dd><time :datetime="new Date(entry.connected_at_ms).toISOString()">{{ date.format(entry.connected_at_ms) }}</time></dd></div>
                <div><dt>{{ $t('dashboard.ended') }}</dt><dd><time :datetime="new Date(entry.ended_at_ms).toISOString()">{{ date.format(entry.ended_at_ms) }}</time></dd></div>
                <div><dt>{{ $t('dashboard.duration') }}</dt><dd>{{ formatDuration(entry.duration_seconds) }}</dd></div>
              </dl>
            </li>
          </ol>
        </details>
      </section>
    </div>
  </section>
</template>

<style scoped>
.device-workspace {
  display: grid;
  grid-template-columns: minmax(0, 1fr) minmax(0, 1.3fr);
  gap: .75rem;
  align-items: start;
}

.device-list { display: grid; gap: .4rem; }

.device-row {
  display: grid;
  grid-template-columns: auto minmax(0, 1fr) auto;
  align-items: center;
  gap: .5rem;
  padding: .55rem .6rem;
  min-height: 3rem;
  width: 100%;
  border: 1px solid var(--hermes-line);
  border-radius: var(--hermes-control-radius);
  background: var(--hermes-tile);
  color: var(--bs-body-color);
  text-align: start;
}

.device-row:hover {
  border-color: var(--hermes-accent);
  background: var(--hermes-highlight);
}

.device-row[aria-pressed="true"] {
  border-color: var(--hermes-accent);
  background: linear-gradient(120deg, var(--hermes-highlight), color-mix(in srgb, var(--hermes-teal) 12%, var(--hermes-tile)));
  box-shadow: inset 3px 0 var(--hermes-accent);
}

.device-icon {
  display: grid;
  place-items: center;
  width: 2rem;
  height: 2rem;
  border: 1px solid color-mix(in srgb, currentColor 30%, transparent);
  border-radius: var(--hermes-control-radius);
  color: var(--bs-secondary-color);
  background: linear-gradient(148deg, color-mix(in srgb, currentColor 23%, transparent), color-mix(in srgb, currentColor 11%, transparent));
  font-size: 1rem;
}

.device-icon:has(.fa-mobile-screen-button) { color: #036c78; }
.device-icon:has(.fa-tablet-screen-button) { color: #6842a8; }
.device-icon:has(.fa-tv) { color: #795311; }
.device-icon:has(.fa-gamepad) { color: #9e345f; }
.device-icon:has(.fa-xbox) { color: #286427; }
.device-icon:has(.fa-playstation) { color: var(--hermes-accent-text); }

[data-bs-theme="dark"] .device-icon:has(.fa-mobile-screen-button) { color: #69d8e6; }
[data-bs-theme="dark"] .device-icon:has(.fa-tablet-screen-button) { color: #c5a7ff; }
[data-bs-theme="dark"] .device-icon:has(.fa-tv) { color: #f0c375; }
[data-bs-theme="dark"] .device-icon:has(.fa-gamepad) { color: #ffa3c5; }
[data-bs-theme="dark"] .device-icon:has(.fa-xbox) { color: #9bdd86; }

.device-label { min-width: 0; font-size: .87rem; overflow-wrap: anywhere; }
.device-label small { display: block; color: var(--bs-secondary-color); margin-top: .12rem; }

.device-state {
  display: inline-flex;
  align-items: center;
  gap: .35rem;
  color: var(--bs-secondary-color);
  font-size: .75rem;
}

.device-list .device-state {
  padding: .2rem .45rem;
  border: 1px solid color-mix(in srgb, currentColor 25%, transparent);
  border-radius: 2rem;
  background: color-mix(in srgb, currentColor 10%, transparent);
  font-weight: 650;
}

.device-streaming { color: var(--hermes-teal); }
.device-dot { width: .42rem; height: .42rem; flex: none; border-radius: 50%; background: currentColor; }

.device-detail {
  display: grid;
  gap: .55rem;
  min-width: 0;
  padding: .75rem;
  border: 1px solid var(--hermes-outline);
  border-radius: var(--hermes-panel-radius);
  background: color-mix(in srgb, var(--hermes-panel), var(--hermes-highlight) 22%);
}

.device-heading {
  display: flex;
  flex-wrap: wrap;
  align-items: baseline;
  justify-content: space-between;
  gap: .3rem .6rem;
}

.device-heading h3 { margin: 0; font-weight: 700; font-size: 1rem; overflow-wrap: anywhere; }
.live-stream {
  display: grid;
  gap: .6rem;
  padding: .65rem;
  border: 1px solid var(--hermes-line);
  border-radius: var(--hermes-control-radius);
  background: var(--hermes-tile);
}
.live-stream strong { font-size: .87rem; }
.live-values, .history-list dl { display: grid; gap: .35rem .6rem; margin: 0; }
.live-values { grid-template-columns: repeat(2, minmax(0, 1fr)); }
.live-values dt, .history-list dt { color: var(--bs-secondary-color); font-size: .75rem; font-weight: 400; }
.live-values dd, .history-list dd { margin: 0; font-variant-numeric: lining-nums tabular-nums; font-size: .84rem; }
.live-values dd { color: var(--hermes-accent-text); font-weight: 650; }
.device-history summary { color: var(--hermes-accent-text); padding-block: .35rem; font-size: .85rem; }
.history-list li { border-top: 1px solid var(--hermes-line); padding-block: .45rem; }
.history-list dl { grid-template-columns: repeat(auto-fit, minmax(min(100%, 7rem), 1fr)); }

@media (max-width: 680px) {
  .device-workspace { grid-template-columns: minmax(0, 1fr); }
}
</style>
