<script setup lang="ts">
import { computed } from 'vue'
import type { Hardware } from './dashboard'

const props = defineProps<{ hardware: Hardware }>()
const number = new Intl.NumberFormat(undefined, { maximumFractionDigits: 1 })
const ramUsage = computed<number | null>(() => {
  const { total_mib, used_mib } = props.hardware.ram
  return total_mib && used_mib !== null ? 100 * used_mib / total_mib : null
})
const resources = computed(() => [
  { id: 'cpu', icon: 'fa-microchip', ...props.hardware.cpu },
  { id: 'gpu', icon: 'fa-display', ...props.hardware.gpu },
  { id: 'ram', icon: 'fa-memory', name: '', usage: ramUsage.value, temperature_c: null },
])

function bounded(value: number, ceiling: number) {
  return Math.min(ceiling, Math.max(0, value))
}
</script>

<template>
  <section class="portal-panel" aria-labelledby="host-resources-heading">
    <h2 id="host-resources-heading" class="portal-heading">
      <i class="fa-solid fa-server hermes-icon-violet" aria-hidden="true"></i> {{ $t('dashboard.host_resources') }}
    </h2>
    <div class="resource-grid">
      <article v-for="resource in resources" :key="resource.id" class="resource-card" :class="'resource-' + resource.id"
               :aria-labelledby="'resource-' + resource.id">
        <h3 :id="'resource-' + resource.id">
          <i class="fa-solid" :class="resource.icon" aria-hidden="true"></i> {{ $t('dashboard.' + resource.id) }}
        </h3>
        <p v-if="resource.name" class="resource-model">{{ resource.name }}</p>
        <p v-else-if="resource.id === 'ram' && hardware.ram.total_mib !== null && hardware.ram.used_mib !== null" class="resource-model">
          {{ $t('dashboard.ram_capacity', { used: number.format(hardware.ram.used_mib / 1024), total: number.format(hardware.ram.total_mib / 1024) }) }}
        </p>
        <div v-if="resource.usage !== null" class="resource-reading">
          <span>{{ $t('dashboard.usage') }}</span>
          <strong>{{ $t('dashboard.percent', { value: number.format(bounded(resource.usage, 100)) }) }}</strong>
          <div class="resource-track" role="meter" :aria-label="$t('dashboard.usage')" aria-valuemin="0" aria-valuemax="100"
               :aria-valuenow="bounded(resource.usage, 100)">
            <span :style="{ width: bounded(resource.usage, 100) + '%' }"></span>
          </div>
        </div>
        <div v-if="resource.temperature_c !== null" class="resource-reading">
          <span>{{ $t('dashboard.temperature') }}</span>
          <strong>{{ $t('dashboard.celsius', { value: number.format(resource.temperature_c) }) }}</strong>
          <div class="resource-track" role="meter" :aria-label="$t('dashboard.temperature')"
               aria-valuemin="0" :aria-valuemax="Math.max(120, resource.temperature_c)" :aria-valuenow="resource.temperature_c"
               :aria-valuetext="$t('dashboard.celsius', { value: number.format(resource.temperature_c) })">
            <span :style="{ width: bounded(resource.temperature_c * 100 / 120, 100) + '%' }"></span>
          </div>
        </div>
        <p v-if="resource.usage === null && resource.temperature_c === null" class="text-body-secondary small mb-0">
          {{ $t('dashboard.no_reading') }}
        </p>
      </article>
    </div>
  </section>
</template>

<style scoped>
.resource-grid {
  display: grid;
  grid-template-columns: repeat(auto-fit, minmax(min(100%, 14rem), 1fr));
  gap: .65rem;
}

.resource-card {
  --resource-color: var(--hermes-accent-text);
  --resource-end: #2856b7;
  display: grid;
  align-content: start;
  gap: .48rem;
  padding: .7rem .8rem;
  border: 1px solid var(--hermes-line);
  border-inline-start: 3px solid var(--resource-color);
  border-radius: var(--hermes-control-radius);
  background: linear-gradient(140deg, color-mix(in srgb, var(--resource-color) 13%, var(--hermes-tile)), var(--hermes-tile) 85%);
}

.resource-gpu {
  --resource-color: var(--hermes-violet);
  --resource-end: #773693;
}

.resource-ram {
  --resource-color: var(--hermes-teal);
  --resource-end: #0d6f57;
}

[data-bs-theme="dark"] .resource-cpu { --resource-end: #61cafa; }
[data-bs-theme="dark"] .resource-gpu { --resource-end: #eda0e4; }
[data-bs-theme="dark"] .resource-ram { --resource-end: #65e4aa; }

.resource-card h3 {
  margin: 0;
  display: flex;
  gap: .45rem;
  align-items: center;
  font-size: .95rem;
  font-weight: 700;
}

.resource-card h3 i { color: var(--resource-color); }
.resource-model { margin: 0; font-size: .84rem; overflow-wrap: anywhere; }

.resource-reading {
  display: grid;
  grid-template-columns: 1fr auto;
  gap: .22rem .5rem;
  align-items: baseline;
  font-size: .8rem;
  color: var(--bs-secondary-color);
}

.resource-reading strong {
  color: var(--bs-body-color);
  font-size: .9rem;
  font-variant-numeric: lining-nums tabular-nums;
}

.resource-track {
  grid-column: 1 / -1;
  height: .47rem;
  overflow: hidden;
  border-radius: 1rem;
  background: color-mix(in srgb, var(--resource-color) 10%, var(--bs-secondary-bg));
}

.resource-track span {
  display: block;
  height: 100%;
  border-radius: inherit;
  background: linear-gradient(90deg, var(--resource-color), var(--resource-end));
}
</style>
