<script lang="ts">
import { defineComponent } from 'vue'
import Navbar from './Navbar.vue'

interface Metrics {
  encoder?: { name: string; hardware: boolean; codecs: string[] };
  sessions?: { active: number; streaming: boolean };
  pipeline?: {
    fps: number;
    bitrate_kbps: number;
    encode_ms: number;
    capture_to_encode_ms: number;
    frames_dropped: number;
  };
}

export default defineComponent({
  components: {
    Navbar
  },
  data() {
    return {
      clients: [],
      closeAppPressed: false,
      closeAppStatus: null as boolean | null,
      logs: 'Loading...',
      logFilter: null as string | null,
      logInterval: undefined as number | undefined,
      serverRestarting: false,
      serverQuitting: false,
      serverQuit: false,
      platform: "",
      metrics: null as Metrics | null,
      metricsInterval: undefined as number | undefined,
    };
  },
  computed: {
    actualLogs() {
      if (!this.logFilter) return this.logs;
      let lines = this.logs.split("\n");
      const filter = this.logFilter;
      lines = lines.filter((line: string) => line.includes(filter));
      return lines.join("\n");
    }
  },
  created() {
    fetch("/api/config")
      .then((r) => r.json())
      .then((r) => {
        this.platform = r.platform;
      });

    this.logInterval = window.setInterval(() => {
      this.refreshLogs();
    }, 5000);
    this.refreshLogs();

    this.metricsInterval = window.setInterval(() => {
      this.refreshMetrics();
    }, 1000);
    this.refreshMetrics();
  },
  beforeUnmount() {
    clearInterval(this.logInterval);
    clearInterval(this.metricsInterval);
  },
  methods: {
    refreshMetrics() {
      fetch("./api/metrics", { credentials: 'include' })
        .then(r => r.ok ? r.json() : null)
        .then(r => { this.metrics = r; })
        .catch(() => { /* keep last known metrics on transient errors */ });
    },
    refreshLogs() {
      fetch("./api/logs", {
        credentials: 'include'
      })
        .then(response => {
          // Retrieve the Content-Type header
          const contentType = response.headers.get("Content-Type") || "";
          // Attempt to extract charset from the header
          const charsetMatch = contentType.match(/charset=([^;]+)/i);
          const charset = charsetMatch ? charsetMatch[1].trim() : "utf-8";

          // Read response as an ArrayBuffer and decode it with the correct charset
          return response.arrayBuffer().then(buffer => {
            const decoder = new TextDecoder(charset);
            return decoder.decode(buffer);
          });
        })
        .then(text => {
          this.logs = text;
        })
        .catch(error => console.error("Error fetching logs:", error));
    },
    closeApp() {
      this.closeAppPressed = true;
      fetch("./api/apps/close", {
        credentials: 'include',
        method: 'POST',
        headers: {
          'Content-Type': 'application/json'
        }
      })
        .then((r) => r.json())
        .then((r) => {
          this.closeAppPressed = false;
          this.closeAppStatus = r.status;
          setTimeout(() => {
            this.closeAppStatus = null;
          }, 5000);
        });
    },
    copyLogs() {
      navigator.clipboard.writeText(this.actualLogs);
    },
    restart() {
      this.serverRestarting = true;
      setTimeout(() => {
        this.serverRestarting = false;
      }, 5000);
      fetch("./api/restart", {
        credentials: 'include',
        method: 'POST',
        headers: {
          'Content-Type': 'application/json'
        }
      })
      .then((resp) => {
        if (resp.status !== 200) {
          setTimeout(() => {
            location.reload();
          }, 1000);
          return;
        }
      })
      .catch((e) => {
        this.serverRestarting = false
        console.error(e);
        setTimeout(() => {
          location.reload();
        }, 1000);
        return;
      });
    },
    quit() {
      if (window.confirm(this.$t('troubleshooting.quit_hermes_confirm'))) {
        this.serverQuitting = true;
        // Also stop the user service, as the tray's Quit does, so a service
        // that restarts Hermes when it ends does not bring it back.
        fetch("./api/quit", {
          credentials: 'include',
          method: 'POST',
          headers: {
            'Content-Type': 'application/json'
          },
          body: JSON.stringify({ stop_service: true })
        })
        .then(() => {
          this.serverQuitting = false;
          this.serverQuit = false;
          alert("Exit failed!");
        })
        .catch(() => {
          this.serverQuitting = false;
          this.serverQuit = true;
        });
      }
    },
  },
});
</script>

<template>
  <Navbar />
  <main class="container py-4 py-lg-5" aria-labelledby="troubleshooting-title">
    <h1 id="troubleshooting-title" class="mb-4">{{ $t('troubleshooting.troubleshooting') }}</h1>

    <div class="diagnostics-layout">
      <section class="diagnostics-panel" aria-labelledby="status">
        <h2 id="status" class="h5 mb-3">
          <i class="fa-solid fa-wave-square fa-fw me-1 hermes-icon-teal" aria-hidden="true"></i>
          Server status
        </h2>
        <template v-if="metrics">
          <dl class="diagnostics-summary row g-3 mb-0">
            <div class="col-12 col-sm-6">
              <dt class="text-body-secondary">Encoder</dt>
              <dd v-if="metrics.encoder && metrics.encoder.name" class="mb-0">
                {{ metrics.encoder.name }}
                <span class="badge ms-1" :class="metrics.encoder.hardware ? 'text-bg-success' : 'text-bg-warning'">
                  {{ metrics.encoder.hardware ? 'hardware' : 'software' }}
                </span>
                <div v-if="metrics.encoder.codecs && metrics.encoder.codecs.length" class="text-body-secondary small">
                  {{ metrics.encoder.codecs.join(', ') }}
                </div>
              </dd>
              <dd v-else class="mb-0">Not probed yet</dd>
            </div>
            <div class="col-12 col-sm-6">
              <dt class="text-body-secondary">Clients</dt>
              <dd class="mb-0">
                {{ metrics.sessions ? metrics.sessions.active : 0 }} connected
                <span v-if="metrics.sessions?.streaming" class="badge text-bg-primary ms-1">streaming</span>
              </dd>
            </div>
          </dl>
          <dl v-if="metrics.pipeline" class="diagnostics-metrics mb-0">
            <div>
              <dt>Stream FPS</dt>
              <dd>{{ metrics.pipeline.fps.toFixed(1) }}</dd>
            </div>
            <div>
              <dt>Bitrate</dt>
              <dd>{{ (metrics.pipeline.bitrate_kbps / 1000).toFixed(1) }} Mbps</dd>
            </div>
            <div>
              <dt>Encode time</dt>
              <dd>{{ metrics.pipeline.encode_ms.toFixed(2) }} ms</dd>
            </div>
            <div>
              <dt>Capture to encode</dt>
              <dd>{{ metrics.pipeline.capture_to_encode_ms.toFixed(2) }} ms</dd>
            </div>
            <div>
              <dt>Frames dropped</dt>
              <dd :class="metrics.pipeline.frames_dropped > 0 ? 'text-danger-emphasis' : ''">
                {{ metrics.pipeline.frames_dropped }}
              </dd>
            </div>
          </dl>
          <p v-else class="text-body-secondary mt-3 mb-0">No active stream. Pipeline metrics appear while streaming.</p>
        </template>
        <p v-else class="text-body-secondary mb-0">Loading status…</p>
      </section>

      <section class="diagnostics-panel diagnostics-action" aria-labelledby="report">
        <h2 id="report" class="h5">
          <i class="fa-solid fa-file-arrow-down fa-fw me-1 hermes-icon-violet" aria-hidden="true"></i>
          {{ $t('troubleshooting.report') }}
        </h2>
        <p class="text-body-secondary">{{ $t('troubleshooting.report_desc') }}</p>
        <a class="btn btn-primary mt-auto align-self-start" href="./api/diagnostics/report" download>
          {{ $t('troubleshooting.report_download') }}
        </a>
      </section>

      <section class="diagnostics-panel diagnostics-action" aria-labelledby="close_apps">
        <h2 id="close_apps" class="h5">{{ $t('troubleshooting.force_close') }}</h2>
        <p class="text-body-secondary">{{ $t('troubleshooting.force_close_desc') }}</p>
        <div v-if="closeAppStatus === true" class="alert alert-success" role="status">
          {{ $t('troubleshooting.force_close_success') }}
        </div>
        <div v-if="closeAppStatus === false" class="alert alert-danger" role="alert">
          {{ $t('troubleshooting.force_close_error') }}
        </div>
        <button type="button" class="btn btn-outline-secondary mt-auto align-self-start" :disabled="closeAppPressed"
          @click="closeApp">
          {{ $t('troubleshooting.force_close') }}
        </button>
      </section>

      <section class="diagnostics-panel diagnostics-action" aria-labelledby="restart">
        <h2 id="restart" class="h5">{{ $t('troubleshooting.restart_hermes') }}</h2>
        <p class="text-body-secondary">{{ $t('troubleshooting.restart_hermes_desc') }}</p>
        <div v-if="serverRestarting" class="alert alert-success" role="status">
          {{ $t('troubleshooting.restart_hermes_success') }}
        </div>
        <button type="button" class="btn btn-outline-secondary mt-auto align-self-start"
          :disabled="serverQuitting || serverRestarting" @click="restart">
          {{ $t('troubleshooting.restart_hermes') }}
        </button>
      </section>

      <section class="diagnostics-panel diagnostics-action" aria-labelledby="quit">
        <h2 id="quit" class="h5">{{ $t('troubleshooting.quit_hermes') }}</h2>
        <p class="text-body-secondary">{{ $t('troubleshooting.quit_hermes_desc') }}</p>
        <div v-if="serverQuit" class="alert alert-success" role="status">
          {{ $t('troubleshooting.quit_hermes_success') }}
        </div>
        <div v-if="serverQuitting" class="alert alert-success" role="status">
          {{ $t('troubleshooting.quit_hermes_success_ongoing') }}
        </div>
        <button type="button" class="btn btn-outline-danger mt-auto align-self-start"
          :disabled="serverQuitting || serverRestarting" @click="quit">
          {{ $t('troubleshooting.quit_hermes') }}
        </button>
      </section>

      <section class="diagnostics-panel diagnostics-logs" aria-labelledby="logs">
        <h2 id="logs" class="h5">
          <i class="fa-solid fa-terminal fa-fw me-1 hermes-icon-amber" aria-hidden="true"></i>
          {{ $t('troubleshooting.logs') }}
        </h2>
        <p class="text-body-secondary">{{ $t('troubleshooting.logs_desc') }}</p>
        <div class="logs-toolbar mb-2">
          <input type="search" class="form-control" v-model="logFilter"
            :placeholder="$t('troubleshooting.logs_find')" :aria-label="$t('troubleshooting.logs_find')" />
          <button type="button" class="btn btn-outline-secondary" @click="copyLogs">
            <i class="fa-solid fa-copy me-1" aria-hidden="true"></i> Copy logs
          </button>
        </div>
        <pre class="logs-output mb-0" tabindex="0" aria-labelledby="logs">{{ actualLogs }}</pre>
      </section>
    </div>
  </main>
</template>

<style scoped>
.diagnostics-layout {
  display: grid;
  grid-template-columns: minmax(0, 1fr);
  gap: 1rem;
}

.diagnostics-panel {
  min-width: 0;
  padding: clamp(1rem, 3vw, 1.45rem);
  border: 1px solid var(--hermes-outline);
  border-radius: var(--hermes-panel-radius);
  background: var(--hermes-panel);
}

.diagnostics-action {
  display: flex;
  flex-direction: column;
}

.diagnostics-summary dt,
.diagnostics-metrics dt {
  margin-bottom: .3rem;
  font-size: .83rem;
  font-weight: 600;
}

.diagnostics-metrics {
  display: grid;
  grid-template-columns: repeat(auto-fit, minmax(min(8rem, 100%), 1fr));
  gap: .55rem;
  margin-top: 1rem;
}

.diagnostics-metrics > div {
  padding: .6rem .75rem;
  border: 1px solid var(--bs-border-color);
  border-radius: var(--hermes-control-radius);
  background: var(--bs-tertiary-bg);
}

.diagnostics-metrics dt {
  color: var(--bs-secondary-color);
}

.diagnostics-metrics dd {
  margin: 0;
  font-variant-numeric: tabular-nums;
  font-weight: 650;
}

.logs-toolbar {
  display: flex;
  flex-wrap: wrap;
  justify-content: flex-end;
  gap: .55rem;
}

.logs-toolbar input {
  flex: 1 1 14rem;
  max-width: 22rem;
}

.logs-output {
  min-height: 16rem;
  max-height: 31rem;
  padding: .85rem;
  overflow: auto;
  border: 1px solid var(--bs-border-color);
  border-radius: var(--hermes-control-radius);
  background: var(--bs-tertiary-bg);
  font-size: .85rem;
  line-height: 1.55;
}

@media (min-width: 992px) {
  .diagnostics-layout {
    grid-template-columns: repeat(3, minmax(0, 1fr));
  }

  .diagnostics-panel:first-child {
    grid-column: span 2;
  }

  .diagnostics-logs {
    grid-column: 1 / -1;
  }
}
</style>
