<script lang="ts">
import { computed, defineComponent } from 'vue'
import Navbar from './Navbar.vue'
import General from './configs/tabs/General.vue'
import Inputs from './configs/tabs/Inputs.vue'
import Network from './configs/tabs/Network.vue'
import Files from './configs/tabs/Files.vue'
import Advanced from './configs/tabs/Advanced.vue'
import AudioVideo from './configs/tabs/AudioVideo.vue'
import ContainerEncoders from './configs/tabs/ContainerEncoders.vue'
import {$tp, usePlatformI18n} from './platform-i18n'

import type { ClipboardStatus, Configuration, ConfigurationResponse, EvdiStatus, HermesKmsStatus, PowerInhibitorStatus, PreparationCommand, ServerCommand } from './config-types'

interface ConfigurationTab {
  id: string;
  name: string;
  options: Configuration;
}

const tabIcons: Record<string, string> = {
  general: 'fa-sliders',
  input: 'fa-gamepad hermes-icon-rose',
  av: 'fa-display hermes-icon-violet',
  network: 'fa-network-wired hermes-icon-teal',
  files: 'fa-folder hermes-icon-amber',
  advanced: 'fa-wrench hermes-icon-green',
  nv: 'fa-microchip',
  vaapi: 'fa-microchip',
  sw: 'fa-microchip',
};

let fallbackDisplayModeCache = "";

export default defineComponent({
  components: {
    Navbar,
    General,
    Inputs,
    Network,
    Files,
    Advanced,
    // They will be accessible via audio-video, container-encoders only.
    AudioVideo,
    ContainerEncoders,
  },
  data() {
    return {
      platform: "",
      saved: false,
      restarted: false,
      config: null as Configuration | null,
      currentTab: "general",
      tabIcons,
      evdiSetupRequired: false,
      evdiDiagnostic: "",
      evdiInfo: null as EvdiStatus | null,
      hermesKmsDiagnostic: "",
      hermesKmsInfo: null as HermesKmsStatus | null,
      clipboardInfo: null as ClipboardStatus | null,
      powerInhibitors: null as PowerInhibitorStatus | null,
      global_prep_cmd: [] as PreparationCommand[],
      global_state_cmd: [] as PreparationCommand[],
      server_cmd: [] as ServerCommand[],
      tabs: [ // TODO: Move the options to each Component instead, encapsulate.
        {
          id: "general",
          name: "General",
          options: {
            "locale": "en",
            "sunshine_name": "",
            "min_log_level": 2,
            "global_prep_cmd": [],
            "global_state_cmd": [],
            "server_cmd": [],
            "notify_pre_releases": "disabled",
            "announcements": "enabled",
            "system_tray": "enabled",
            "keep_running": "disabled",
            "hide_tray_controls": "disabled",
            "enable_pairing": "enabled",
            "enable_discovery": "enabled",
            "inhibit_screen_lock": "disabled",
            "inhibit_sleep_idle": "disabled",
            "inhibit_shutdown": "disabled",
          },
        },
        {
          id: "input",
          name: "Input",
          options: {
            "controller": "enabled",
            "gamepad": "auto",
            "linux_gamepad_backend": "auto",
            "ds4_back_as_touchpad_click": "enabled",
            "motion_as_ds4": "enabled",
            "touchpad_as_ds4": "enabled",
            "virtualhid_randomize_mac": "enabled",
            "virtualhid_stable_mac": "enabled",
            "back_button_timeout": -1,
            "keyboard": "enabled",
            "key_repeat_delay": 500,
            "key_repeat_frequency": 24.9,
            "key_rightalt_to_key_win": "disabled",
            "mouse": "enabled",
            "high_resolution_scrolling": "enabled",
            "native_pen_touch": "enabled",
            "isolated_ignore_mouse_wiggle": "enabled",
            "isolated_hide_hid_gamepads": "disabled",
            "enable_input_only_mode": "disabled",
            "forward_rumble": "enabled",
            "keybindings": "[0x10,0xA0,0x11,0xA2,0x12,0xA4]",  // todo: add this to UI
          },
        },
        {
          id: "av",
          name: "Audio/Video",
          options: {
            "audio_sink": "",
            "stream_audio": "enabled",
            "stream_mic": "disabled",
            "keep_sink_default": "enabled",
            "auto_capture_sink": "enabled",
            "adapter_name": "",
            "output_name": "",
            "virtual_display_backend": "evdi",
            "hermes_kms_multi_output": "disabled",
            "hermes_kms_isolated_sessions": "disabled",
            "gamescope_backend": "auto",
            "hermes_kms_session_compositor": "plasma",
            "hermes_kms_detached_drm": "disabled",
            "hermes_kms_detached_drm_preload": "/usr/lib/hermes-kms/libhermes-kms-gpu-pair.so",
            "hermes_kms_detached_drm_launcher": "/usr/lib/hermes-kms/hermes-kms-kwin",
            "hermes_kms_plasma_gpu_pairing": "disabled",
            "isolation_method": "gamescope",
            "fallback_mode": "",
            "default_scale_factor": 100,
            "dd_configuration_option": "disabled",
            "dd_resolution_option": "auto",
            "dd_manual_resolution": "",
            "dd_refresh_rate_option": "auto",
            "dd_manual_refresh_rate": "",
            "dd_hdr_option": "auto",
            "dd_wa_hdr_toggle_delay": 0,
            "dd_config_revert_delay": 3000,
            "dd_config_revert_on_disconnect": "disabled",
            "dd_mode_remapping": {"mixed": [], "resolution_only": [], "refresh_rate_only": []},
            "dd_wa_hdr_toggle": "disabled",
            "headless_mode": "disabled",
            "double_refreshrate": "disabled",
            "max_bitrate": 0,
            "minimum_fps_target": 0,
            "isolated_virtual_display_option": "disabled",
          },
        },
        {
          id: "network",
          name: "Network",
          options: {
            "upnp": "disabled",
            // Must match the server default in config.cpp. The save handler
            // drops any value equal to the default here, so a mismatch makes
            // the option unreachable: picking the server's real default
            // writes nothing, and the page shows a setting the host is not
            // using.
            "address_family": "both",
            "port": 47989,
            "origin_web_ui_allowed": "lan",
            "external_ip": "",
            "lan_encryption_mode": 0,
            "wan_encryption_mode": 1,
            "ping_timeout": 10000,
          },
        },
        {
          id: "files",
          name: "Config Files",
          options: {
            "file_apps": "",
            "credentials_file": "",
            "log_path": "",
            "pkey": "",
            "cert": "",
            "file_state": "",
          },
        },
        {
          id: "advanced",
          name: "Advanced",
          options: {
            "fec_percentage": 20,
            "adaptive_fec": "enabled",
            "adaptive_fec_max_percentage": 50,
            "qp": 28,
            "min_threads": 2,
            "limit_framerate": "enabled",
            "envvar_compatibility_mode": "disabled",
            "legacy_ordering": "disabled",
            "ignore_encoder_probe_failure": "disabled",
            "pyrowave": "disabled",
            "hevc_mode": 0,
            "hevc_hdr10plus": "disabled",
            "hevc_dolby_vision": "disabled",
            "av1_mode": 0,
            "capture": "",
            "encoder": "",
          },
        },
        {
          id: "nv",
          name: "NVIDIA NVENC Encoder",
          options: {
            "nvenc_preset": 1,
            "nvenc_twopass": "quarter_res",
            "nvenc_spatial_aq": "disabled",
            "nvenc_vbv_increase": 0,
            "nvenc_h264_cavlc": "disabled",
            "nvenc_intra_refresh": "disabled"
          },
        },
        {
          id: "vaapi",
          name: "VA-API Encoder",
          options: {
            "vaapi_strict_rc_buffer": "disabled",
            "vaapi_quality": -1,
            "vaapi_intra_refresh": "enabled",
          },
        },
        {
          id: "sw",
          name: "Software Encoder",
          options: {
            "sw_preset": "superfast",
            "sw_tune": "zerolatency",
          },
        },
      ] satisfies ConfigurationTab[],
    };
  },
  provide() {
     return {
       platform: computed(() => this.platform)
     }
  },
  created() {
    fetch("./api/config", {
      credentials: 'include'
    })
      .then((r) => r.json())
      .then((r: ConfigurationResponse) => {
        const { platform, evdiSetupRequired, evdiDiagnostic, evdiInfo, hermesKmsDiagnostic, hermesKmsInfo, clipboardInfo, powerInhibitors, ...editable } = r;
        this.platform = platform;
        this.evdiSetupRequired = evdiSetupRequired ?? false;
        this.evdiDiagnostic = evdiDiagnostic ?? "";
        this.evdiInfo = evdiInfo ?? null;
        this.hermesKmsDiagnostic = hermesKmsDiagnostic ?? "";
        this.hermesKmsInfo = hermesKmsInfo ?? null;
        this.clipboardInfo = clipboardInfo ?? null;
        this.powerInhibitors = powerInhibitors ?? null;

        // These fields are computed by the server and must not be saved.
        for (const field of ['status', 'version', 'version_commit', 'vdisplayStatus', 'preloginInfo']) {
          delete editable[field];
        }
        this.config = editable;

        fallbackDisplayModeCache = editable.fallback_mode || "";

        // TODO: let each tab's Component handle it's own data instead of doing it here

        // Parse the special options before population if available
        const specialOptions = ["dd_mode_remapping", "global_prep_cmd", "global_state_cmd", "server_cmd"]
        for (const optionKey of specialOptions) {
          if (typeof editable[optionKey] === "string") {
            editable[optionKey] = JSON.parse(editable[optionKey]);
          } else {
            editable[optionKey] = null;
          }
        }

        editable.dd_mode_remapping ??= {mixed: [], resolution_only: [], refresh_rate_only: []};
        editable.global_prep_cmd ??= [];
        editable.global_state_cmd ??= [];
        editable.server_cmd ??= [];

        // Populate default values from tabs options
        this.tabs.forEach((tab: ConfigurationTab) => {
          Object.keys(tab.options).forEach(optionKey => {
            if (editable[optionKey] === undefined) {
              // Make sure to copy by value
              editable[optionKey] = JSON.parse(JSON.stringify(tab.options[optionKey]));
            }
          });
        });

        this.global_prep_cmd = editable.global_prep_cmd as PreparationCommand[];
        this.global_state_cmd = editable.global_state_cmd as PreparationCommand[];
        this.server_cmd = editable.server_cmd as ServerCommand[];

      });
  },
  methods: {
    async selectTab(id: string) {
      if (id === this.currentTab) return;
      const navigation = this.$refs.configurationNavigation as HTMLElement | undefined;
      const motion = window.matchMedia('(prefers-reduced-motion: no-preference)').matches;
      const previous = motion ? navigation?.querySelector('.configuration-indicator')?.getBoundingClientRect() : undefined;
      this.currentTab = id;
      window.history.replaceState(window.history.state, '', '#' + id);
      if (!previous) return;

      await this.$nextTick();
      if (this.currentTab !== id) return;
      const indicator = navigation?.querySelector('.configuration-indicator');
      if (!indicator?.animate) return;
      const active = indicator.getBoundingClientRect();
      if (!active.width || !active.height) return;
      // Animate the new indicator from the old one's visible position. Its
      // resting position stays tied to the active link even on a scrolled bar.
      indicator.animate([
        { transform: `translate(${previous.left - active.left}px, ${previous.top - active.top}px) scale(${previous.width / active.width}, ${previous.height / active.height})` },
        { transform: 'none' },
      ], { duration: 180, easing: 'ease-out' });
    },
    forceUpdate() {
      this.$forceUpdate()
    },
    serialize(): Configuration | null {
      if (!this.config) return null;
      // Validate fallback mode
      if (this.config.fallback_mode && !this.config.fallback_mode.match(/^\d+x\d+x\d+$/)) {
        this.config.fallback_mode = fallbackDisplayModeCache;
      } else {
        fallbackDisplayModeCache = this.config.fallback_mode ?? "";
      }
      const config: Configuration = JSON.parse(JSON.stringify(this.config));
      config.global_prep_cmd = this.global_prep_cmd.filter((cmd: PreparationCommand) => (cmd.do && cmd.do.trim()) || (cmd.undo && cmd.undo.trim()));
      config.global_state_cmd = this.global_state_cmd.filter((cmd: PreparationCommand) => (cmd.do && cmd.do.trim()) || (cmd.undo && cmd.undo.trim()));
      config.server_cmd = this.server_cmd.filter((cmd: ServerCommand) => (cmd.name && cmd.cmd && cmd.name.trim() && cmd.cmd.trim()));
      return config;
    },
    save(): Promise<boolean> {
      this.saved = false;
      this.restarted = false;

      // create a temp copy of this.config to use for the post request
      const config = this.serialize();
      if (!config) return Promise.resolve(false);

      // delete default values from this.config
      this.tabs.forEach((tab: ConfigurationTab) => {
        Object.keys(tab.options).forEach(optionKey => {
          let delete_value = false

          // todo: add proper type checking
          if (JSON.stringify(config[optionKey]) === JSON.stringify(tab.options[optionKey])) {
            delete_value = true
          }

          if (delete_value) {
            delete config[optionKey]
          }
        });
      });

      return fetch("./api/config", {
        credentials: 'include',
        headers: {
          'Content-Type': 'application/json'
        },
        method: 'POST',
        body: JSON.stringify(config),
      }).then((r) => {
        if (r.status === 200) {
          this.saved = true
          return this.saved
        }
        else {
          return false
        }
      });
    },
    apply() {
      this.saved = this.restarted = false;
      let saved = this.save();

      saved.then((result: boolean) => {
        if (result === true) {
          this.restarted = true;
          setTimeout(() => {
            this.saved = this.restarted = false;
          }, 5000);
          fetch("./api/restart", {
            method: 'POST',
            headers: {
              'Content-Type': 'application/json'
            }
          })
          .then((resp) => {
            if (resp.status !== 200) {
              location.reload();
              return
            }
          })
          .catch((e) => {
            console.error(e);
            setTimeout(() => {
              location.reload();
            }, 1000);
            return;
          });
        }
      });
    },
  },
  mounted() {
    // Handle hashchange events
    const handleHash = () => {
      let hash = window.location.hash;
      if (hash) {
        // remove the # from the hash
        let stripped_hash = hash.substring(1);

        this.tabs.forEach((tab: ConfigurationTab) => {
          Object.keys(tab.options).forEach(key => {
            if (tab.id === stripped_hash || key === stripped_hash) {
              this.currentTab = tab.id;
            }
            if (key === stripped_hash) {
              // sleep for 2 seconds to allow the page to load
              setTimeout(() => {
                let element = document.getElementById(stripped_hash);
                if (element) {
                  window.location.hash = hash;
                }
              }, 2000);
            }

            if (this.currentTab === tab.id) {
              // stop looping
              return true;
            }
          });
        });
      }
    };

    // Call handleHash for the initial load
    handleHash();

    // Add hashchange event listener
    window.addEventListener("hashchange", handleHash);
  },
});
</script>

<template>
  <Navbar />
  <main class="container py-4 py-lg-5" aria-labelledby="configuration-title">
    <header class="mb-4">
      <h1 id="configuration-title" class="mb-0">{{ $t('config.configuration') }}</h1>
    </header>

    <div v-if="config" class="configuration-layout">
      <nav ref="configurationNavigation" class="configuration-navigation" :aria-label="$t('config.configuration')">
        <a v-for="tab in tabs" :key="tab.id" class="configuration-link"
          :href="'#' + tab.id" :aria-current="tab.id === currentTab ? 'true' : undefined"
          @click.prevent="selectTab(tab.id)">
          <i class="fa-solid fa-fw" :class="tabIcons[tab.id]" aria-hidden="true"></i>
          <span>{{ tab.name }}</span>
          <span v-if="tab.id === currentTab" class="configuration-indicator" aria-hidden="true"></span>
        </a>
      </nav>

      <div class="configuration-panel">
        <!-- General Tab -->
        <general
          v-if="currentTab === 'general'"
          :power-inhibitors="powerInhibitors"
          :config="config"
          :global-prep-cmd="global_prep_cmd"
          :global-state-cmd="global_state_cmd"
          :server-cmd="server_cmd"
          :platform="platform">
        </general>

        <!-- Input Tab -->
        <inputs
          v-if="currentTab === 'input'"
          :config="config"
          :platform="platform">
        </inputs>

        <!-- Audio/Video Tab -->
        <audio-video
          v-if="currentTab === 'av'"
          :config="config"
          :platform="platform"
          :evdi-setup-required="evdiSetupRequired"
          :evdi-diagnostic="evdiDiagnostic"
          :evdi-info="evdiInfo"
          :hermes-kms-diagnostic="hermesKmsDiagnostic"
          :hermes-kms-info="hermesKmsInfo"
        >
        </audio-video>

        <!-- Network Tab -->
        <network
          v-if="currentTab === 'network'"
          :config="config"
          :platform="platform">
        </network>

        <!-- Files Tab -->
        <files
          v-if="currentTab === 'files'"
          :config="config"
          :platform="platform">
        </files>

        <!-- Advanced Tab -->
        <advanced
          v-if="currentTab === 'advanced'"
          :config="config"
          :platform="platform">
        </advanced>

        <container-encoders
          :current-tab="currentTab"
          :config="config"
          :platform="platform">
        </container-encoders>
        <footer class="configuration-actions">
          <div class="configuration-status text-success-emphasis" role="status">
            <span v-if="saved && !restarted">{{ $t('config.apply_note') }}</span>
            <span v-else-if="restarted">{{ $t('config.restart_note') }}</span>
          </div>
          <div class="d-flex flex-wrap justify-content-end gap-2">
            <button type="button" class="btn btn-primary" @click="save">{{ $t('_common.save') }}</button>
            <button v-if="saved && !restarted" type="button" class="btn btn-outline-primary" @click="apply">{{ $t('_common.apply') }}</button>
          </div>
        </footer>
      </div>
    </div>
  </main>
</template>

<style scoped>
.configuration-layout {
  display: grid;
  grid-template-columns: minmax(0, 1fr);
  gap: 1rem;
}

.configuration-navigation {
  display: flex;
  gap: .3rem;
  min-width: 0;
  padding: .35rem;
  overflow-x: auto;
  border: 1px solid var(--bs-border-color);
  border-radius: var(--hermes-panel-radius);
  background: var(--bs-body-bg);
}

.configuration-link {
  position: relative;
  display: flex;
  flex: 0 0 auto;
  align-items: center;
  gap: .55rem;
  min-height: 2.75rem;
  padding: .52rem .7rem;
  color: var(--bs-secondary-color);
  border-radius: var(--hermes-control-radius);
  font-weight: 600;
  text-decoration: none;
}

.configuration-link:hover {
  color: var(--bs-emphasis-color);
  background: var(--bs-tertiary-bg);
}

.configuration-link[aria-current='true'] {
  color: var(--bs-primary-text-emphasis);
  background: var(--bs-primary-bg-subtle);
}

.configuration-indicator {
  position: absolute;
  inset-inline: .4rem;
  inset-block-end: 0;
  height: 2px;
  background: var(--hermes-accent-text);
  transform-origin: top left;
  pointer-events: none;
}

.configuration-panel {
  min-width: 0;
  border: 1px solid var(--hermes-outline);
  border-radius: var(--hermes-panel-radius);
  background: var(--hermes-panel);
}

.configuration-panel :deep(.config-page) {
  padding: clamp(1rem, 3vw, 1.65rem);
}

@media (prefers-reduced-motion: no-preference) {
  @keyframes configuration-pane-enter {
    from { opacity: 0; transform: translateY(3px); }
  }

  .configuration-panel :deep(.config-page) {
    animation: configuration-pane-enter 180ms ease-out;
  }
}

.configuration-panel :deep(.pre-wrap) {
  white-space: pre-wrap;
}

.configuration-actions {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  justify-content: flex-end;
  gap: .65rem;
  padding: 1rem clamp(1rem, 3vw, 1.65rem);
  border-top: 1px solid var(--bs-border-color);
  border-radius: 0 0 var(--hermes-panel-radius) var(--hermes-panel-radius);
  background: var(--bs-body-bg);
}

.configuration-status:not(:empty) {
  flex: 1 1 18rem;
}

@media (min-width: 992px) {
  .configuration-layout {
    grid-template-columns: minmax(12rem, 14rem) minmax(0, 1fr);
    align-items: start;
  }

  .configuration-navigation {
    position: sticky;
    top: 1rem;
    flex-direction: column;
  }

  .configuration-actions {
    position: sticky;
    z-index: 2;
    bottom: 0;
  }

  .configuration-link {
    flex: 0 1 auto;
  }

  .configuration-indicator {
    inset-inline: 0 auto;
    inset-block: .35rem;
    width: 2px;
    height: auto;
  }
}
</style>
