<script lang="ts">
import { defineComponent } from 'vue'
import Navbar from './Navbar.vue'
import ClientCard from './ClientCard.vue'
import ResourceCard from './ResourceCard.vue'
import StreamBandwidthCard from './StreamBandwidthCard.vue'
import DashboardClients from './DashboardClients.vue'
import HostResources from './HostResources.vue'
import { formatDuration, useDashboard } from './dashboard'
import AnnouncementFeed from './AnnouncementFeed.vue'
import HermesVersion, { type GithubRelease } from './hermes_version'
import type { ConfigurationResponse } from './config-types'
import { hostWarnings as computeHostWarnings } from './hostWarnings'
import { hermesWebsite } from './links'
const hermesApi = "https://api.github.com/repos/MrOz59/Hermes";
async function fetchJson<T>(url: string): Promise<T> {
  const response = await fetch(url, {
    headers: {
      "Accept": "application/vnd.github+json",
    },
  });
  if (!response.ok) {
    throw new Error(`GitHub API request failed (${response.status})`);
  }
  return response.json();
}

export default defineComponent({
  components: {
    Navbar,
    ClientCard,
    ResourceCard,
    StreamBandwidthCard,
    DashboardClients,
    HostResources,
    AnnouncementFeed
  },
  setup() {
    return { ...useDashboard(), formatDuration }
  },
  data() {
    return {
      hermesWebsite,
      config: null as ConfigurationResponse | null,
      version: null as HermesVersion | null,
      stableVersion: null as HermesVersion | null,
      nightlyVersion: null as HermesVersion | null,
      nightlyCommit: null as string | null,
      loading: true,
      readinessFailed: false,
      readinessFeedback: null as 'ready' | 'warning' | 'error' | null,
      updateLoading: true,
      updateError: false,
      logs: null as string | null,
      selectedClientId: null as string | null,
    }
  },
  async created() {
    await this.refresh();
  },
  methods: {
    async selectStream(id: number) {
      const client = this.dashboard?.clients.find(client => client.live.some(stream => stream.id === id))
      if (client) {
        this.selectedClientId = client.id
        await this.$nextTick()
        document.getElementById('dashboard-client-detail')?.scrollIntoView({ block: 'nearest' })
      }
    },
    async refresh(showFeedback = false) {
      this.readinessFeedback = null;
      await this.loadStatus();
      if (showFeedback) this.readinessFeedback = this.readinessResult;
      await this.loadUpdates();
    },
    async loadStatus() {
      this.loading = true;
      this.updateLoading = true;
      this.readinessFailed = false;
      try {
        const response = await fetch("./api/config");
        if (!response.ok) throw new Error(`Configuration request failed (${response.status})`);
        const config: ConfigurationResponse | null = await response.json();
        if (!config || typeof config.platform !== 'string') {
          throw new Error('Invalid configuration response');
        }
        this.config = config;
      } catch (e) {
        this.readinessFailed = true;
        console.error(e);
      }
      try {
        const response = await fetch("./api/logs");
        if (!response.ok) throw new Error(`Logs request failed (${response.status})`);
        this.logs = await response.text();
      } catch (e) {
        this.logs = null;
        this.readinessFailed = true;
        console.error(e);
      }
      this.loading = false;
    },
    async loadUpdates() {
      this.updateLoading = true;
      this.updateError = false;
      this.stableVersion = null;
      this.nightlyVersion = null;
      this.nightlyCommit = null;
      this.version = this.config?.version ? new HermesVersion(null, this.config.version) : null;

      if (!this.version) {
        this.updateError = true;
        this.updateLoading = false;
        return;
      }

      try {
        const stableRelease = await fetchJson<GithubRelease>(`${hermesApi}/releases/latest`);
        this.stableVersion = new HermesVersion(stableRelease, null);
      } catch (e) {
        console.error("Stable update check failed", e);
        this.updateError = true;
      }

      if (this.notifyNightlyUpdates) {
        try {
          const [nightlyRelease, nightlyCommit] = await Promise.all([
            fetchJson<GithubRelease>(`${hermesApi}/releases/tags/nightly`),
            fetchJson<{ sha: string }>(`${hermesApi}/commits/nightly`),
          ]);
          this.nightlyVersion = new HermesVersion(nightlyRelease, null);
          this.nightlyCommit = nightlyCommit.sha;
        } catch (e) {
          console.error("Nightly update check failed", e);
          this.updateError = true;
        }
      }

      this.updateLoading = false;
    },
  },
  computed: {
    announcementsEnabled() {
      const value = this.config?.announcements;
      if (value === undefined || value === null || value === "") {
        // Absent from the config file: on by default. This is how the
        // maintainers reach users about a known issue, so it has to be opt
        // *out*, not opt in.
        return true;
      }
      return !["false", "0", "disabled", "disable", "no", "off"].includes(`${value}`.toLowerCase().trim());
    },
    notifyNightlyUpdates() {
      const value = this.config?.notify_pre_releases;
      if (value === true || value === 1) {
        return true;
      }
      return ["true", "1", "enabled", "enable", "yes", "on"].includes(`${value ?? ""}`.toLowerCase().trim());
    },
    installedVersionNotStable() {
      return !!this.version && !!this.stableVersion && this.version.isGreater(this.stableVersion);
    },
    stableBuildAvailable() {
      return !!this.version && !!this.stableVersion && this.stableVersion.isGreater(this.version);
    },
    nightlyBuildAvailable() {
      if (!this.notifyNightlyUpdates || !this.version || !this.nightlyVersion || !this.nightlyCommit || this.buildVersionIsDirty) {
        return false;
      }
      if (this.nightlyVersion.isGreater(this.version)) {
        return true;
      }
      if (!this.nightlyVersion.isSame(this.version)) {
        return false;
      }

      const installedCommit = this.config?.version_commit ?? "";
      if (!/^[0-9a-f]{7,40}$/i.test(installedCommit)) {
        // Older Hermes packages did not expose their build commit. Offer the
        // current nightly once; builds produced after this change can compare
        // exact commits and will not repeat the notification.
        return true;
      }
      return !this.nightlyCommit.startsWith(installedCommit) && !installedCommit.startsWith(this.nightlyCommit);
    },
    buildVersionIsDirty() {
      return this.config?.version?.includes("dirty") ?? false;
    },
    hostWarnings() {
      // The body lives in ./hostWarnings so it can be tested without a
      // browser: it feeds the root render, and a value it could not cope
      // with used to blank the whole page rather than drop one banner.
      return computeHostWarnings(this.config);
    },
    readinessResult(): 'ready' | 'warning' | 'error' {
      if (this.readinessFailed || this.hasStartupErrors || this.hostWarnings.some(warning => warning.level === 'danger')) {
        return 'error';
      }
      return this.hostWarnings.length > 0 ? 'warning' : 'ready';
    },
    hasStartupErrors() {
      return this.fancyLogs.some(log => log.level === 'Fatal');
    },
    /** Parse the text errors, calculating the text, the timestamp and the level */
    fancyLogs() {
      if (!this.logs) return [];
      let regex = /(\[\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}\.\d{3}]):\s/g;
      let rawLogLines = (this.logs.split(regex)).splice(1);
      let logLines = []
      for (let i = 0; i < rawLogLines.length; i += 2) {
        logLines.push({ timestamp: rawLogLines[i], level: rawLogLines[i + 1].split(":")[0], value: rawLogLines[i + 1] });
      }
      return logLines;
    }
  }
});
</script>

<template>
  <Navbar></Navbar>
  <main id="content" class="container portal-home">
    <header class="portal-page-header">
      <div class="portal-page-title">
        <h1>{{ $t('index.welcome') }}</h1>
        <p v-if="dashboard" class="portal-active" :class="{ 'portal-active-live': dashboard.active_streams > 0 }">
          <span class="portal-active-dot" aria-hidden="true"></span>
          {{ $t('dashboard.active_streams', { count: dashboard.active_streams }) }}
        </p>
      </div>
      <a class="portal-website" :href="hermesWebsite" target="_blank" rel="noopener noreferrer" :aria-label="$t('resource_card.website')">
        <i class="fa-solid fa-globe" aria-hidden="true"></i>
        <span class="d-none d-sm-inline">{{ $t('resource_card.website') }}</span>
      </a>
    </header>
    <div class="alert alert-danger" v-if="hasStartupErrors">
      <div style="line-height: 32px;">
        <i class="fas fa-circle-exclamation" style="font-size: 32px;margin-right: 0.25em;"></i>
        <p v-html="$t('index.startup_errors')"></p>
        <br>
      </div>
      <ul>
        <li v-for="v in fancyLogs.filter(x => x.level === 'Fatal')">{{v.value}}</li>
      </ul>
      <a class="btn btn-danger" href="./troubleshooting#logs">View Logs</a>
    </div>
    <!-- Announcements from the Hermes maintainers -->
    <Announcement-Feed v-if="config && announcementsEnabled" :version="config.version"></Announcement-Feed>
    <div class="portal-status">
      <section v-if="config" class="portal-panel" aria-labelledby="version-heading">
        <div class="portal-status-heading">
          <h2 id="version-heading" class="portal-heading mb-0">
            <i class="fa-solid fa-circle-arrow-up hermes-icon-green" aria-hidden="true"></i>
            Hermes {{ config.version }}
          </h2>
        </div>
        <div v-if="updateLoading" class="text-body-secondary">
          {{ $t('index.loading_latest') }}
        </div>
        <div class="alert alert-success" v-if="buildVersionIsDirty">
          {{ $t('index.version_dirty') }} 🌇
        </div>
        <div class="alert alert-warning" v-if="updateError">
          {{ $t('index.update_check_failed') }}
        </div>
        <div class="alert alert-info" v-if="installedVersionNotStable">
          {{ $t('index.installed_version_not_stable') }}
        </div>
        <div class="alert alert-success"
             v-if="!updateLoading && !updateError && !stableBuildAvailable && !nightlyBuildAvailable && !buildVersionIsDirty">
          {{ $t('index.version_latest') }}
        </div>
        <div class="alert alert-warning" v-if="nightlyBuildAvailable && nightlyVersion?.release">
          <div class="d-flex justify-content-between align-items-center gap-3">
            <div>
              <p class="mb-1">{{ $t('index.new_nightly') }}</p>
              <strong>{{ nightlyVersion.release.name }}</strong>
            </div>
            <a class="btn btn-success m-1"
               :href="nightlyVersion.release.html_url"
               target="_blank"
               rel="noopener noreferrer">{{ $t('index.download') }}</a>
          </div>
          <pre class="text-wrap mt-2 mb-0">{{ nightlyVersion.release.body }}</pre>
        </div>
        <div class="alert alert-warning" v-if="stableBuildAvailable && !nightlyBuildAvailable && stableVersion?.release">
          <div class="d-flex justify-content-between align-items-center gap-3">
            <div>
              <p class="mb-1">{{ $t('index.new_stable') }}</p>
              <strong>{{ stableVersion.release.name }}</strong>
            </div>
            <a class="btn btn-success m-1"
               :href="stableVersion.release.html_url"
               target="_blank"
               rel="noopener noreferrer">{{ $t('index.download') }}</a>
          </div>
          <pre class="text-wrap mt-2 mb-0">{{ stableVersion.release.body }}</pre>
        </div>
      </section>
      <section class="portal-panel" aria-labelledby="readiness-heading">
        <div class="portal-status-heading">
          <h2 id="readiness-heading" class="portal-heading mb-0">
            <i class="fa-solid fa-gauge-high hermes-icon-teal" aria-hidden="true"></i>
            {{ $t('index.host_readiness') }}
          </h2>
          <button type="button" class="btn btn-outline-primary btn-sm portal-refresh" :aria-label="$t('index.refresh_status')"
                  :disabled="loading || updateLoading" @click="refresh(true)">
            <i class="fa-solid fa-arrows-rotate" :class="{'fa-spin': loading || updateLoading}" aria-hidden="true"></i>
          </button>
        </div>
        <div class="readiness-result d-grid gap-2" :class="readinessFeedback && ['readiness-refreshed', 'readiness-' + readinessFeedback]"
             role="status" :aria-busy="loading">
          <div v-if="loading" class="text-body-secondary">{{ $t('index.checking_local_status') }}</div>
          <div v-else-if="readinessFailed" class="alert alert-danger mb-0">
            <i class="fa-solid fa-circle-exclamation me-1" aria-hidden="true"></i>
            {{ $t('index.host_check_failed') }}
          </div>
          <template v-else>
            <div v-if="hasStartupErrors" class="alert alert-danger mb-0">
              <i class="fa-solid fa-circle-exclamation me-1" aria-hidden="true"></i>
              {{ $t('index.host_startup_error') }}
            </div>
            <div v-else-if="hostWarnings.length === 0" class="alert alert-success mb-0">
              <i class="fa-solid fa-check me-1" aria-hidden="true"></i>
              {{ $t('index.host_ready') }}
            </div>
            <div v-for="warning in hostWarnings" :key="warning.id" class="alert mb-0" :class="warning.level === 'danger' ? 'alert-danger' : 'alert-warning'">
              <div class="fw-semibold">
                <i class="fa-solid fa-triangle-exclamation me-1" aria-hidden="true"></i>
                {{ warning.title }}
              </div>
              <div>{{ warning.message }}</div>
              <a v-if="warning.href" class="btn btn-sm btn-outline-primary mt-2" :href="warning.href">{{ warning.action }}</a>
            </div>
          </template>
        </div>
      </section>
    </div>
    <div class="portal-monitoring">
      <StreamBandwidthCard
        :selectable-sessions="dashboard?.clients.flatMap(client => client.live.map(stream => stream.id))"
        @select-stream="selectStream"
      />
      <HostResources v-if="dashboard" :hardware="dashboard.hardware" />
    </div>
    <DashboardClients v-if="dashboard" :clients="dashboard.clients" :selected-id="selectedClientId"
                      @select="selectedClientId = $event" />
    <p v-else-if="dashboardUnavailable" class="text-body-secondary small mb-0" role="status">{{ $t('dashboard.unavailable') }}</p>
    <div class="portal-directory">
      <ClientCard />
      <ResourceCard />
    </div>
    <footer v-if="dashboard" class="portal-uptime">
      {{ $t('dashboard.uptime', { duration: formatDuration(dashboard.uptime_seconds) }) }}
    </footer>
  </main>
</template>

<style scoped>
:global(body:has(.portal-home)) {
  background-image: var(--hermes-dashboard-bg);
}

.portal-home {
  display: grid;
  gap: 1rem;
  max-width: 75rem;
  padding-block: clamp(1.4rem, 3vw, 2.5rem);
}

.portal-page-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  flex-wrap: wrap;
  gap: .8rem 1.2rem;
  padding: clamp(.75rem, 1.5vw, 1.2rem);
  border: 1px solid var(--hermes-outline);
  border-radius: var(--hermes-panel-radius);
  background: var(--hermes-title-surface);
  box-shadow: var(--hermes-panel-shadow);
}

.portal-page-header h1 {
  margin: 0;
  -webkit-text-stroke: .22px currentColor;
}

.portal-page-title {
  min-width: 0;
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: .65rem 1.2rem;
}

.portal-website {
  display: inline-flex;
  align-items: center;
  gap: .5rem;
  min-height: 2.5rem;
  padding: .45rem .75rem;
  border: 1px solid var(--hermes-line);
  border-radius: var(--hermes-control-radius);
  background: color-mix(in srgb, var(--hermes-panel) 78%, transparent);
  color: var(--hermes-accent-text);
  text-decoration: none;
  font-size: .88rem;
  font-weight: 650;
}

.portal-website:is(:hover, :focus-visible) {
  border-color: var(--hermes-accent);
  background: var(--hermes-highlight);
  color: var(--hermes-accent-text);
}

.portal-status,
.portal-monitoring,
.portal-directory {
  display: grid;
  gap: 1rem;
}

.portal-status {
  grid-template-columns: repeat(auto-fit, minmax(min(100%, 24rem), 1fr));
}

.portal-status .portal-panel {
  --status-color: var(--hermes-teal);
  border-block-start: 2px solid color-mix(in srgb, var(--status-color) 42%, var(--hermes-outline));
}

.portal-status .portal-panel[aria-labelledby="version-heading"] { --status-color: var(--hermes-green); }

.portal-directory {
  grid-template-columns: minmax(0, 1.8fr) minmax(0, 1fr);
  align-items: start;
}

.portal-status-heading {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: .5rem;
  min-block-size: 2.5rem;
  margin-block-end: .85rem;
}

.portal-refresh {
  flex: none;
  width: 2.5rem;
  min-height: 2.5rem;
}

.readiness-result {
  position: relative;
}

.readiness-ready {
  --readiness-color: var(--bs-success-text-emphasis);
}

.readiness-warning {
  --readiness-color: var(--bs-warning-text-emphasis);
}

.readiness-error {
  --readiness-color: var(--bs-danger-text-emphasis);
}

@media (prefers-reduced-motion: no-preference) {
  .readiness-refreshed::after {
    position: absolute;
    inset: auto .3rem 0;
    height: 2px;
    background: var(--readiness-color);
    pointer-events: none;
    transform-origin: center;
    animation: readiness-sweep 320ms ease-out both;
    content: '';
  }

  @keyframes readiness-sweep {
    from { opacity: .95; transform: scaleX(.05); }
    70% { opacity: .7; }
    to { opacity: 0; transform: scaleX(1); }
  }
}

.portal-status section > .alert:last-child {
  margin-bottom: 0;
}

.portal-active {
  display: inline-flex;
  align-items: center;
  gap: .45rem;
  margin: 0;
  padding: .3rem .65rem;
  border: 1px solid var(--hermes-line);
  border-radius: 2rem;
  background: var(--hermes-panel);
  color: var(--bs-secondary-color);
  font-size: .82rem;
  font-weight: 650;
  font-variant-numeric: lining-nums tabular-nums;
}

.portal-active-live {
  background: color-mix(in srgb, var(--hermes-teal) 17%, var(--hermes-panel));
  border-color: color-mix(in srgb, var(--hermes-teal) 42%, var(--hermes-line));
  color: var(--hermes-teal);
}

.portal-active-dot {
  flex: none;
  width: .45rem;
  height: .45rem;
  border-radius: 50%;
  background: currentColor;
}

.portal-uptime {
  padding-block-start: .6rem;
  border-top: 1px solid var(--hermes-line);
  color: var(--bs-secondary-color);
  font-size: .8rem;
}

@media (max-width: 575.98px) {
  .portal-home { gap: .7rem; padding-block: .85rem; }
  .portal-page-header { display: grid; grid-template-columns: minmax(0, 1fr) auto; align-items: start; gap: .5rem; }
  .portal-page-header h1 { font-size: clamp(1.9rem, 8vw, 2.5rem); }
  .portal-page-title { flex-direction: column; align-items: flex-start; }
  .portal-website { justify-content: center; width: 2.75rem; height: 2.75rem; padding: 0; }
  .portal-status, .portal-monitoring { gap: .7rem; }
  .portal-status .alert { padding: .45rem .55rem; font-size: .86rem; }
  .portal-status .portal-heading { margin-bottom: .45rem; }
}

@media (min-width: 62rem) {
  .portal-monitoring:has(> .bandwidth-card--plotted + section) {
    grid-template-columns: minmax(0, 1.85fr) minmax(0, 1fr);
  }
}

@media (max-width: 800px) {
  .portal-directory {
    grid-template-columns: 1fr;
  }
}

@media (prefers-reduced-motion: reduce) {
  .portal-refresh .fa-spin {
    animation: none;
  }
}
</style>
