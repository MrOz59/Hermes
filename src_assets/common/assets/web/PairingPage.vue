<script lang="ts">
import { defineComponent } from 'vue'
import Navbar from './Navbar.vue'
import Checkbox from './Checkbox.vue'
import { hermesDocs } from './links'

interface HostAddress {
  hostAddr: string;
  hostPort: string | number;
}

interface ClientCommand {
  cmd: string;
  elevated: string | boolean;
}

interface SavedClient {
  name: string;
  uuid: string;
  display_mode: string;
  perm: number | string;
  connected: boolean;
  do?: ClientCommand[];
  undo?: ClientCommand[];
  allow_client_commands: boolean;
  always_use_virtual_display: boolean;
  allow_direct_internet?: boolean;
  enable_legacy_ordering: boolean;
}

interface Client extends Omit<SavedClient, 'perm'> {
  perm: number;
  editing: boolean;
  editPerm: number;
  editName: string;
  editDisplayMode: string;
  editAllowClientCommands: boolean;
  editAlwaysUseVirtualDisplay: boolean;
  editAllowDirectInternet: boolean;
  editEnableLegacyOrdering: boolean;
  edit_do: ClientCommand[];
  edit_undo: ClientCommand[];
}

interface RunningSession {
  id: number;
  uuid: string;
  client_name: string;
  app_name: string;
  running: boolean;
  streaming: boolean;
  profile: string;
  compositor: string;
  seat: string;
  account_user?: string;
  account_uid?: number;
  uptime_seconds: number;
}

declare const QRCode: new (container: HTMLElement) => {
  clear(): void;
  makeCode(url: string): void;
};

let resetOTPTimeout: number | undefined;
const qrContainer = document.createElement('div');
qrContainer.className = "mb-2 p-2 bg-white"
const qrCode = new QRCode(qrContainer);

const updateQR = (url: string) => {
  qrCode.clear()
  qrCode.makeCode(url)

  const refContainer = document.querySelector('#qrRef');
  if (refContainer) refContainer.appendChild(qrContainer);
}

function readHostCache(): HostAddress | null {
  const saved = sessionStorage.getItem('hostInfo');
  if (!saved) return null;
  try {
    const parsed: Partial<HostAddress> | null = JSON.parse(saved);
    if (typeof parsed?.hostAddr === 'string' && (typeof parsed.hostPort === 'string' || typeof parsed.hostPort === 'number')) {
      return { hostAddr: parsed.hostAddr, hostPort: parsed.hostPort };
    }
  } catch (error) {
    console.warn('Could not read the saved host address', error);
  }
  return null;
}

let hostInfoCache = readHostCache();
let hostManuallySet = false;

if (hostInfoCache) hostManuallySet = true;

const saveHostCache = ({hostAddr, hostPort}: HostAddress, manual = false) => {
  hostInfoCache = {hostAddr, hostPort}
  if (manual) {
    sessionStorage.setItem('hostInfo', JSON.stringify(hostInfoCache))
    hostManuallySet = true;
  }
}

/**
 * Permissions:
 enum class PERM: uint32_t {
    _reserved        = 1,

    _input           = _reserved << 8,   // Input permission group
    input_controller = _input << 0,      // Allow controller input
    input_touch      = _input << 1,      // Allow touch input
    input_pen        = _input << 2,      // Allow pen input
    input_mouse      = _input << 3,      // Allow mouse input
    input_kbd        = _input << 4,      // Allow keyboard input
    _all_inputs      = input_controller | input_touch | input_pen | input_mouse | input_kbd,

    _operation       = _input << 8,      // Operation permission group
    clipboard_set    = _operation << 0,  // Allow set clipboard from client
    clipboard_read   = _operation << 1,  // Allow read clipboard from host
    file_upload      = _operation << 2,  // Allow upload files to host
    file_dwnload     = _operation << 3,  // Allow download files from host
    server_cmd       = _operation << 4,  // Allow execute server cmd
    _all_opeiations  = clipboard_set | clipboard_read | file_upload | file_dwnload | server_cmd,

    _action          = _operation << 8,  // Action permission group
    list             = _action << 0,     // Allow list apps
    view             = _action << 1,     // Allow view streams
    launch           = _action << 2,     // Allow launch apps
    _allow_view      = view | launch,    // Launch contains view permission
    _all_actions     = list | view | launch,

    _default         = view | list,      // Default permissions for new clients
    _no              = 0,                // No permissions are granted
    _all             = _all_inputs | _all_opeiations | _all_actions, // All current permissions
  };
*/

const permissionMapping = {
  // Input permission group
  input_controller: 0x00000100,
  input_touch: 0x00000200,
  input_pen: 0x00000400,
  input_mouse: 0x00000800,
  input_kbd: 0x00001000,
  _all_inputs: 0x00001F00,

  // Operation permission group
  clipboard_set: 0x00010000,
  clipboard_read: 0x00020000,
  file_upload: 0x00040000,
  file_dwnload: 0x00080000,
  server_cmd: 0x00100000,
  _all_operations: 0x001F0000,

  // Action permission group
  list: 0x01000000,
  view: 0x02000000,
  launch: 0x04000000,
  _allow_view: 0x06000000,
  _all_actions: 0x07000000,

  // Special permissions
  _default: 0x03000000,
  _no: 0x00000000,
  _all: 0x071F1F00
};

type Permission = keyof typeof permissionMapping;

const permissionGroups = [
  { name: 'Action', permissions: [
    {
      name: 'list',
      suppressed_by: ['view', 'launch']
    }, {
      name: 'view',
      suppressed_by: ['launch']
    }, {
      name: 'launch',
      suppressed_by: []
    }
  ] },
  { name: 'Operation', permissions: [
    {
      name: 'clipboard_set',
      suppressed_by: []
    },
    {
      name: 'clipboard_read',
      suppressed_by: []
    },
    {
      name: 'server_cmd',
      suppressed_by: []
    }
  ] },
  { name: 'Input', permissions: [
    {
      name: 'input_controller',
      suppressed_by: []
    }, {
      name: 'input_touch',
      suppressed_by: []
    }, {
      name: 'input_pen',
      suppressed_by: []
    }, {
      name: 'input_mouse',
      suppressed_by: []
    }, {
      name: 'input_kbd',
      suppressed_by: []
    }
  ] },
] satisfies { name: string; permissions: { name: Permission; suppressed_by: Permission[] }[] }[];

let currentEditingClient: Client | null = null;

/** A pairing request waiting for a PIN, from /api/pin/pending. */
interface PendingPair {
  id: string;
  name: string;
  address: string;
}

let pendingPairsTimer: number | undefined;

const data = () => {
  return {
    hermesDocs,
    platform: '',
    editingHost: false,
    currentTab: location.hash || '#OTP',
    pin: '',
    pinName: '',
    pendingPairs: [] as PendingPair[],
    pendingPairId: '',
    // Off once the chosen request disappears, until a PIN is sent: a request
    // taking its place may be anyone's on the network, so it is never chosen
    // for the user.
    pendingPairAutoPick: true,
    pairStatus: null as 'pending' | 'failure' | null,
    otp: '',
    passphrase: '',
    otpMessage: '',
    otpStatus: 'warning',
    deviceName: '',
    hostAddr: '',
    hostPort: '' as HostAddress['hostPort'],
    hostName: '',
    permissionGroups,
    clientCommandGroups: ['do', 'undo'] as const,
    clients: [] as Client[],
    sessions: [] as RunningSession[],
    sessionsSupported: false,
    endingSession: null as string | null,
    sessionTimer: undefined as number | undefined,
    showApplyMessage: false,
    unpairAllPressed: false,
    unpairAllStatus: null as boolean | null
  }
}

const cmdTpl: ClientCommand = {
  cmd: '',
  elevated: 'false'
}

export default defineComponent({
  components: {
    Navbar,
    Checkbox
  },
  data,
  computed: {
    deepLink() {
      return encodeURI(`art://${this.hostAddr}:${this.hostPort}?pin=${this.otp}&passphrase=${this.passphrase}&name=${this.hostName}`);
    },
    canSaveHost() {
      return !!(this.hostAddr && this.hostPort);
    }
  },
  created() {
    this.refreshClients();
    this.refreshSessions();
  },
  mounted() {
    // A session's state and its uptime both move without anybody touching
    // this page, so the list refreshes itself rather than going stale behind
    // a reload the reader has no reason to think they need.
    this.sessionTimer = window.setInterval(() => this.refreshSessions(), 5000);
    // A request appears when the device starts pairing; the PIN is sent for
    // the one the user picks, so the list has to be current.
    this.refreshPendingPairs();
    pendingPairsTimer = window.setInterval(() => this.refreshPendingPairs(), 2000);
  },
  beforeUnmount() {
    clearInterval(this.sessionTimer);
    clearInterval(pendingPairsTimer);
  },
  methods: {
    switchTab(currentTab: string) {
      location.hash = currentTab;
      const clients = this.clients;
      Object.assign(this, data(), { clients });
      hostInfoCache = null;
      clearTimeout(resetOTPTimeout);
    },
    editHost() {
      this.editingHost = !this.editingHost;
      Object.assign(this, hostInfoCache);
    },
    saveHost() {
      if (!this.canSaveHost) return;
      updateQR(this.deepLink);
      this.editingHost = false;
      saveHostCache(this, true);
    },
    async refreshPendingPairs(): Promise<void> {
      let requests: PendingPair[];
      try {
        const response = await fetch("./api/pin/pending", { credentials: 'include' });
        if (!response.ok) {
          return;
        }
        const result: { requests?: PendingPair[] } = await response.json();
        requests = result.requests ?? [];
      } catch {
        // A failed poll is not the request going away; the next one decides.
        return;
      }
      this.pendingPairs = requests;
      if (!requests.some(request => request.id === this.pendingPairId)) {
        if (this.pendingPairId) {
          this.pendingPairAutoPick = false;
        }
        // Choose for the user only when there is nothing to choose between.
        this.pendingPairId = this.pendingPairAutoPick && requests.length === 1 ? requests[0].id : '';
      }
    },
    async registerDevice(): Promise<void> {
      this.pairStatus = null;
      if (!this.pendingPairId) {
        this.pairStatus = 'failure';
        return;
      }
      try {
        const response = await fetch("./api/pin", {
          credentials: 'include',
          headers: { 'Content-Type': 'application/json' },
          method: 'POST',
          body: JSON.stringify({ pin: this.pin, name: this.pinName, request_id: this.pendingPairId }),
        });
        const result: { status?: boolean } = await response.json();
        if (result.status !== true) {
          this.pairStatus = 'failure';
          return;
        }
        // Status is delivery to the paired handshake, not confirmation that
        // the client completed its cryptographic challenge.
        this.pairStatus = 'pending';
        this.pin = '';
        this.pinName = '';
        // That request is done; the next device to pair may be chosen for the user again.
        this.pendingPairId = '';
        this.pendingPairAutoPick = true;
        window.setTimeout(() => this.refreshClients(), 1000);
      } catch {
        this.pairStatus = 'failure';
      }
    },
    requestOTP() {
      if (this.editingHost) return;

      fetch("./api/otp", {
        credentials: 'include',
        headers: {
          'Content-Type': 'application/json'
        },
        method: 'POST',
        body: JSON.stringify({ passphrase: this.passphrase, deviceName: this.deviceName })
      })
      .then(resp => resp.json())
      .then(resp => {
        if (!resp.status) {
          this.otpMessage = resp.message
          this.otpStatus = 'danger'
          return
        }

        this.otp = resp.otp
        this.hostName = resp.name
        this.otpStatus = 'success'
        this.otpMessage = this.$t('pin.otp_success')

        const isLocalHost = ['localhost', '127.0.0.1', '[::1]'].indexOf(location.hostname) >= 0

        if (hostManuallySet) {
          Object.assign(this, hostInfoCache);
        } else {
          this.hostAddr = resp.ip
          this.hostPort = parseInt(location.port, 10) - 1

          if (!isLocalHost) {
            this.hostAddr = location.hostname
          }

          saveHostCache(this);
        }

        if (this.hostAddr) {
          updateQR(this.deepLink);

          clearTimeout(resetOTPTimeout)
          resetOTPTimeout = window.setTimeout(() => {
            Object.assign(this, data(), {
              otp: this.$t('pin.otp_expired'),
              otpMessage: this.$t('pin.otp_expired_msg')
            })
            resetOTPTimeout = undefined
          }, 3 * 60 * 1000)

          if (!isLocalHost) {
            setTimeout(() => {
              if (window.confirm(this.$t('pin.otp_pair_now'))) {
                window.open(this.deepLink);
              }
            }, 0)
          }
        }
      })
    },
    clickedApplyBanner() {
      this.showApplyMessage = false;
    },
    addCmd(arr: ClientCommand[], idx: number) {
      const newCmd = Object.assign({}, cmdTpl);
      if (idx < 0) {
        arr.push(newCmd);
      } else {
        arr.splice(idx + 1, 0, newCmd);
      }
    },
    removeCmd(arr: ClientCommand[], idx: number) {
      arr.splice(idx, 1);
    },
    editClient(client: Client) {
      if (currentEditingClient) {
        this.cancelEdit(currentEditingClient);
      }
      client.editing = true;
      client.editPerm = client.perm;
      client.editName = client.name;
      client.editAllowClientCommands = client.allow_client_commands;
      client.editEnableLegacyOrdering = client.enable_legacy_ordering;
      client.editAlwaysUseVirtualDisplay = client.always_use_virtual_display;
      client.editAllowDirectInternet = client.allow_direct_internet ?? false;
      client.editDisplayMode = client.display_mode;
      client.edit_do = JSON.parse(JSON.stringify(client.do || []));
      client.edit_undo = JSON.parse(JSON.stringify(client.undo || []));
      currentEditingClient = client;

      console.log(client.do, client.undo)
    },
    cancelEdit(client: Client) {
      currentEditingClient = null;
      client.editing = false;
      client.editPerm = client.perm;
      client.editName = client.name;
      client.editDisplayMode = client.display_mode;
      client.editAllowClientCommands = client.allow_client_commands;
      client.editEnableLegacyOrdering = client.enable_legacy_ordering;
      client.editAlwaysUseVirtualDisplay = client.always_use_virtual_display;
      client.editAllowDirectInternet = client.allow_direct_internet ?? false;
    },
    saveClient(client: Client) {
      client.editing = false;
      currentEditingClient = null;
      const editedClient = {
        uuid: client.uuid,
        name: client.editName,
        display_mode: client.editDisplayMode.trim(),
        allow_client_commands: client.editAllowClientCommands,
        enable_legacy_ordering: client.editEnableLegacyOrdering,
        always_use_virtual_display: client.editAlwaysUseVirtualDisplay,
        allow_direct_internet: client.editAllowDirectInternet,
        perm: client.editPerm & permissionMapping._all,
        do: client.edit_do.reduce<ClientCommand[]>((filtered, {cmd: _cmd, elevated}) => {
          const cmd = _cmd.trim()
          if (cmd) {
            filtered.push({
              cmd,
              elevated
            })
          }
          return filtered
        }, []),
        undo: client.edit_undo.reduce<ClientCommand[]>((filtered, {cmd: _cmd, elevated}) => {
          const cmd = _cmd.trim()
          if (cmd) {
            filtered.push({
              cmd,
              elevated
            })
          }
          return filtered
        }, [])
      }
      fetch("./api/clients/update", {
        credentials: 'include',
        headers: {
          'Content-Type': 'application/json'
        },
        method: 'POST',
        body: JSON.stringify(editedClient)
      })
      .then(resp => resp.json())
      .then(resp => {
        if (resp.status) {
          this.refreshClients();
        } else {
          throw new Error(resp.message);
        }
      })
      .catch(err => {
        alert(this.$t('pin.save_client_error') + err);
      })
      .finally(() => {
        setTimeout(() => {
          this.refreshClients();
        }, 1000);
      });
    },
    permToStr(perm: number) {
      const permSegments = [];
      permSegments.push((perm >> 24) & 0xFF);
      permSegments.push((perm >> 16) & 0xFF);
      permSegments.push((perm >> 8) & 0xFF);
      return permSegments.map(seg => seg.toString(16).toUpperCase().padStart(2, '0')).join(' ');
    },
    checkPermission(perm: number, permission: Permission) {
      return (perm & permissionMapping[permission]) !== 0;
    },
    isSuppressed(perm: number, _permission: Permission, suppressed_by: Permission[]) {
      for (const suppressed of suppressed_by) {
        if (this.checkPermission(perm, suppressed)) {
          return true;
        }
      }
      return false;
    },
    togglePermission(client: Client, permission: Permission) {
      client.editPerm ^= permissionMapping[permission];
    },
    validateModeOverride(event: Event) {
      const input = event.target;
      if (!(input instanceof HTMLInputElement)) return;
      const value = input.value.trim();
      if (value && !value.match(/^\d+x\d+x\d+(\.\d+)?$/)) {
        input.setCustomValidity(this.$t('pin.display_mode_override_error'));
      } else {
        input.setCustomValidity('');
      }

      input.reportValidity();
    },
    disconnectClient(uuid: string) {
      fetch("./api/clients/disconnect", {
        credentials: 'include',
        headers: {
          'Content-Type': 'application/json'
        },
        method: 'POST',
        body: JSON.stringify({ uuid })
      }).finally(() => {
        setTimeout(() => {
          this.refreshClients();
        }, 1000);
      });
    },
    unpairAll() {
      this.unpairAllPressed = true;
      fetch("./api/clients/unpair-all", {
        credentials: 'include',
        method: 'POST',
        headers: {
          'Content-Type': 'application/json'
        },
      })
        .then((r) => r.json())
        .then((r) => {
          this.unpairAllPressed = false;
          this.unpairAllStatus = r.status;
          setTimeout(() => {
            this.unpairAllStatus = null;
          }, 5000);
          this.refreshClients();
        });
    },
    unpairSingle(uuid: string) {
      fetch("./api/clients/unpair", {
        credentials: 'include',
        headers: {
          'Content-Type': 'application/json'
        },
        method: 'POST',
        body: JSON.stringify({ uuid })
      }).then(() => {
        this.showApplyMessage = true;
        this.refreshClients();
      });
    },
    formatUptime(seconds: number) {
      const total = Math.max(0, Math.floor(seconds || 0));
      const hours = Math.floor(total / 3600);
      const minutes = Math.floor((total % 3600) / 60);
      if (hours > 0) return `${hours}h ${minutes}m`;
      if (minutes > 0) return `${minutes}m`;
      return `${total}s`;
    },
    refreshSessions() {
      fetch("./api/sessions/list", { credentials: 'include' })
        .then((response) => response.json())
        .then((response) => {
          this.sessionsSupported = !!response.supported;
          this.sessions = response.sessions || [];
        })
        .catch((e) => {
          console.error(e);
        });
    },
    endSession(session: RunningSession) {
      const name = session.client_name || this.$t('pin.unpair_single_unknown');
      // Confirmed because this is not recoverable from the client's side: it
      // ends somebody's desktop, and anything unsaved in it goes with it.
      if (!confirm(this.$t('pin.sessions_end_confirm', { name }))) {
        return;
      }
      this.endingSession = session.uuid;
      fetch("./api/sessions/terminate", {
        credentials: 'include',
        headers: {
          'Content-Type': 'application/json'
        },
        method: 'POST',
        body: JSON.stringify({ uuid: session.uuid })
      })
        .then((r) => r.json())
        .then((r) => {
          if (!r.status) {
            alert(this.$t('pin.sessions_end_error') + (r.error || ''));
          }
        })
        .catch((e) => {
          alert(this.$t('pin.sessions_end_error') + e);
        })
        .finally(() => {
          this.endingSession = null;
          setTimeout(() => {
            this.refreshSessions();
            this.refreshClients();
          }, 1000);
        });
    },
    refreshClients() {
      if (currentEditingClient) {
        this.cancelEdit(currentEditingClient);
      }
      fetch("./api/clients/list", { credentials: 'include' })
        .then((response) => response.json())
        .then((response: { status: boolean; named_certs?: SavedClient[]; platform: string }) => {
          if (response.status && response.named_certs && response.named_certs.length) {
            this.platform = response.platform
            this.clients = response.named_certs.map(({
              name,
              uuid,
              display_mode,
              perm,
              connected,
              do: _do,
              undo,
              allow_client_commands,
              always_use_virtual_display,
              allow_direct_internet = false,
              enable_legacy_ordering
            }) => {
              const permInt = Number.parseInt(String(perm), 10);
              return {
                name,
                uuid,
                display_mode,
                perm: permInt,
                connected,
                editing: false,
                editPerm: permInt,
                editName: name,
                editDisplayMode: display_mode,
                editAllowClientCommands: allow_client_commands,
                editAlwaysUseVirtualDisplay: always_use_virtual_display,
                editAllowDirectInternet: allow_direct_internet,
                editEnableLegacyOrdering: enable_legacy_ordering,
                edit_do: [],
                edit_undo: [],
                do: _do,
                undo,
                allow_client_commands,
                enable_legacy_ordering,
                always_use_virtual_display,
                allow_direct_internet
              }
            })
            currentEditingClient = null;
          } else {
            this.clients = [];
          }
        })
        .catch(e => {
          console.error(e)
          location.reload();
        });
    },
  }
});
</script>

<template>
  <Navbar></Navbar>
  <main id="content" class="container workspace-page">
    <header class="workspace-heading">
      <h1>{{ $t('pin.pair_devices') }}</h1>
    </header>
    <div class="pairing-setup">
      <div class="portal-panel pairing-method">
        <ul class="nav nav-pills pin-tab-bar">
          <li class="nav-item">
            <a class="nav-link" :class="{active: currentTab !== '#PIN'}" :aria-current="currentTab !== '#PIN' ? 'true' : undefined" href="#OTP" @click.prevent="switchTab('OTP')">{{ $t('pin.otp_pairing') }}</a>
          </li>
          <li class="nav-item">
            <a class="nav-link" :class="{active: currentTab === '#PIN'}" :aria-current="currentTab === '#PIN' ? 'true' : undefined" href="#PIN" @click.prevent="switchTab('PIN')">{{ $t('pin.pin_pairing') }}</a>
          </li>
        </ul>
        <form v-if="currentTab === '#PIN'" class="pairing-form" id="form" @submit.prevent="registerDevice">
          <div class="pairing-fields">
            <div v-if="pendingPairs.length === 0" class="text-secondary" role="status">{{ $t('pin.pending_none') }}</div>
            <fieldset v-else>
              <legend class="fs-6">{{ $t('pin.pending_choose') }}</legend>
              <div v-for="request in pendingPairs" :key="request.id" class="form-check">
                <input class="form-check-input" type="radio" name="pending-pair" :id="`pending-${request.id}`" :value="request.id" v-model="pendingPairId" />
                <label class="form-check-label" :for="`pending-${request.id}`">{{ request.name || $t('pin.unpair_single_unknown') }} <span class="text-secondary">({{ request.address }})</span></label>
              </div>
              <div v-if="!pendingPairAutoPick && !pendingPairId" class="form-text text-warning" role="status">{{ $t('pin.pending_replaced') }}</div>
            </fieldset>
            <div>
              <label for="pin-input" class="form-label">{{ $t('navbar.pin') }}</label>
              <input type="text" pattern="\d*" inputmode="numeric" autocomplete="one-time-code"
                     id="pin-input" v-model="pin" class="form-control" required />
            </div>
            <div>
              <label for="name-input" class="form-label">{{ $t('pin.device_name') }}</label>
              <input type="text" id="name-input" v-model="pinName" class="form-control" />
            </div>
            <button class="btn btn-primary" :disabled="!pendingPairId">{{ $t('pin.send') }}</button>
          </div>
          <div id="status">
            <div v-if="pairStatus === 'pending'" class="alert alert-info" role="status">{{ $t('pin.pair_pending') }}</div>
            <div v-else-if="pairStatus === 'failure'" class="alert alert-danger" role="alert">{{ $t('pin.pair_failure') }}</div>
          </div>
        </form>
        <form v-else class="pairing-form" @submit.prevent="requestOTP">
          <div class="pairing-fields">
            <div v-show="editingHost || (otp && hostAddr)" id="qrRef"></div>
            <div v-if="editingHost || (otp && hostAddr)" class="pairing-address">
              <a :href="deepLink">art://{{ hostAddr }}:{{ hostPort }}</a>
              <button type="button" class="btn btn-sm btn-outline-primary" :aria-label="$t('pin.edit_host')" @click="editHost">
                <i class="fa-solid fa-pen-to-square" aria-hidden="true"></i>
              </button>
            </div>
            <output v-if="otp" class="pairing-code" :aria-label="$t('navbar.pin')" aria-live="polite">{{ otp }}</output>
            <template v-if="editingHost">
              <div>
                <label for="host-address" class="form-label">{{ $t('pin.host_address') }}</label>
                <input type="text" id="host-address" v-model="hostAddr" autofocus class="form-control" />
              </div>
              <div>
                <label for="host-port" class="form-label">{{ $t('config.port') }}</label>
                <input type="text" id="host-port" v-model="hostPort" class="form-control" />
              </div>
              <button type="button" class="btn btn-primary" :disabled="!canSaveHost" @click="saveHost">{{ $t('_common.save') }}</button>
            </template>
            <template v-else>
              <div>
                <label for="otp-passphrase" class="form-label">{{ $t('pin.otp_passphrase') }}</label>
                <input type="text" id="otp-passphrase" pattern="[0-9a-zA-Z]{4,}" v-model="passphrase" required class="form-control" />
              </div>
              <div>
                <label for="otp-device-name" class="form-label">{{ $t('pin.device_name') }}</label>
                <input type="text" id="otp-device-name" v-model="deviceName" class="form-control" />
              </div>
              <button class="btn btn-primary">{{ $t('pin.generate_pin') }}</button>
            </template>
          </div>
          <div v-if="otpMessage" class="alert" :class="['alert-' + otpStatus]">{{ otpMessage }}</div>
        </form>
      </div>
      <aside class="pairing-notes">
        <div v-if="currentTab !== '#PIN'" class="alert alert-info mb-0">{{ $t('pin.otp_msg') }}</div>
        <div class="alert alert-warning mb-0">
          <i class="fa-solid fa-triangle-exclamation" aria-hidden="true"></i>
          <b>{{ $t('_common.warning') }}</b> {{ $t('pin.warning_msg') }}
        </div>
      </aside>
    </div>
    <!-- Manage Clients -->
    <section class="card pairing-section" aria-labelledby="unpair">
      <div class="card-body">
        <div class="p-2">
          <div class="workspace-toolbar pairing-section-header">
            <h2 id="unpair" class="portal-heading"><i class="fa-solid fa-laptop hermes-icon-violet" aria-hidden="true"></i> {{ $t('pin.device_management') }}</h2>
            <button class="btn btn-danger" :disabled="unpairAllPressed" @click="unpairAll">
              {{ $t('pin.unpair_all') }}
            </button>
          </div>
          <p class="mt-3 mb-0">{{ $t('pin.device_management_desc') }}</p>
          <p class="mb-0">{{ $t('pin.device_management_warning') }} <a :href="hermesDocs.clientPermissions" target="_blank" rel="noopener noreferrer">{{ $t('_common.learn_more') }}</a></p>
          <div id="apply-alert" class="alert alert-success d-flex align-items-center mt-3" :style="{ 'display': (showApplyMessage ? 'flex !important': 'none !important') }">
            <div class="me-2"><b>{{ $t('_common.success') }}</b> {{ $t('pin.unpair_single_success') }}</div>
            <button class="btn btn-success ms-auto apply" @click="clickedApplyBanner">{{ $t('_common.dismiss') }}</button>
          </div>
          <div class="alert alert-success mt-3" v-if="unpairAllStatus === true">
            {{ $t('pin.unpair_all_success') }}
          </div>
          <div class="alert alert-danger mt-3" v-if="unpairAllStatus === false">
            {{ $t('pin.unpair_all_error') }}
          </div>
        </div>
      </div>
      <ul id="client-list" class="list-group list-group-flush" v-if="clients && clients.length > 0">
        <template v-for="client in clients" :key="client.uuid">
          <div v-if="client.editing" class="list-group-item d-flex align-items-stretch flex-column">
            <div class="d-flex align-items-center">
              <div class="p-2 flex-grow-1 d-flex align-items-center">
                <span class="badge" :class="client.editPerm >= 0x04000000 ? 'bg-danger' : 'bg-primary'">
                  [ {{permToStr(client.editPerm)}} ]
                </span>
                &nbsp;
                <input v-model="client.editName" @keyup.enter="saveClient(client)" class="form-control flex-grow-1" type="text" :placeholder="$t('pin.device_name')">
              </div>
              <div class="me-2 btn btn-success" @click="saveClient(client)"><i class="fas fa-check"></i></div>
              <div class="me-2 btn btn-secondary" @click="cancelEdit(client)"><i class="fas fa-times"></i></div>
            </div>
            <div class="align-items-top d-flex flex-row justify-content-center">
              <div v-for="group in permissionGroups" class="d-flex flex-column mx-2">
                <div class="mx-2">{{ group.name }}:</div>
                <button v-for="perm in group.permissions" class="my-1 btn btn-sm" :disabled="isSuppressed(client.editPerm, perm.name, perm.suppressed_by)" :class="(isSuppressed(client.editPerm, perm.name, perm.suppressed_by) || checkPermission(client.editPerm, perm.name)) ? 'btn-success' : 'btn-outline-secondary'" @click="togglePermission(client, perm.name)">
                  {{ $t(`permissions.${perm.name}`) }}
                </button>
                <button v-if="group.name === 'Action'"
                        type="button"
                        class="my-1 btn btn-sm"
                        :class="client.editAllowDirectInternet ? 'btn-success' : 'btn-outline-secondary'"
                        :aria-pressed="client.editAllowDirectInternet"
                        :aria-describedby="`direct-internet-help-${client.uuid}`"
                        @click="client.editAllowDirectInternet = !client.editAllowDirectInternet">
                  {{ $t('permissions.allow_direct_internet') }}
                </button>
              </div>
            </div>
            <p :id="`direct-internet-help-${client.uuid}`" class="small text-secondary mt-2">
              {{ $t('pin.allow_direct_internet_desc') }}
            </p>

            <!-- Enable legacy ordering -->
            <Checkbox class="mb-3"
                      id="enable_legacy_ordering"
                      label="pin.enable_legacy_ordering"
                      desc="pin.enable_legacy_ordering_desc"
                      v-model="client.editEnableLegacyOrdering"
                      default="true"
            ></Checkbox>

            <!-- Display Mode Override -->
            <div class="mb-3 mt-2">
              <label for="display_mode_override" class="form-label">{{ $t('pin.display_mode_override') }}</label>
              <input
                type="text"
                class="form-control"
                id="display_mode_override"
                v-model="client.editDisplayMode"
                placeholder="1920x1080x59.94"
                @input="validateModeOverride"
              />
              <div class="form-text">{{ $t('pin.display_mode_override_desc') }} <a :href="hermesDocs.displayMode" target="_blank" rel="noopener noreferrer">{{ $t('_common.learn_more') }}</a></div>
            </div>

            <!-- Allow client commands -->
            <Checkbox class="mb-3"
                      id="allow_client_commands"
                      label="pin.allow_client_commands"
                      desc="pin.allow_client_commands_desc"
                      v-model="client.editAllowClientCommands"
                      default="true"
            ></Checkbox>

            <!-- connect/disconnect commands -->
            <div class="mb-3 mt-2 d-flex flex-column" v-for="cmdType in clientCommandGroups" :key="cmdType" v-if="client.editAllowClientCommands">
              <label class="mb-0 orm-label">{{ $t(`pin.client_${cmdType}_cmd`) }}</label>
              <div class="form-text">{{ $t(`pin.client_${cmdType}_cmd_desc`) }} <a :href="hermesDocs.preparationCommands" target="_blank" rel="noopener noreferrer">{{ $t('_common.learn_more') }}</a></div>
              <table class="mt-2 table" v-if="client[`edit_${cmdType}`].length > 0">
                <thead>
                  <tr>
                    <th style="width: 80%"><i class="fas fa-terminal"></i> {{ $t('_common.cmd_val') }}</th>
                    <th style="min-width: 110px;"></th>
                  </tr>
                </thead>
                <tbody>
                <tr v-for="(c, i) in client[`edit_${cmdType}`]">
                  <td>
                    <input type="text" class="form-control monospace" v-model="c.cmd" />
                  </td>
                  <td>
                    <button class="btn btn-danger me-2" @click="removeCmd(client[`edit_${cmdType}`], i)">
                      <i class="fas fa-trash"></i>
                    </button>
                    <button class="btn btn-success" @click="addCmd(client[`edit_${cmdType}`], i)">
                      <i class="fas fa-plus"></i>
                    </button>
                  </td>
                </tr>
                </tbody>
              </table>
              <button class="ms-0 mt-2 btn btn-success" style="margin: 0 auto" @click="addCmd(client[`edit_${cmdType}`], -1)">
                &plus; {{ $t('config.add') }}
              </button>
            </div>
          </div>
          <div v-else class="list-group-item d-flex align-items-center">
            <div class="p-2 flex-grow-1 d-flex align-items-center">
              <span class="badge" :class="client.perm >= 0x04000000 ? 'bg-danger' : 'bg-primary'">
                [ {{permToStr(client.perm)}} ]
              </span>
              &nbsp;
              <span class="me-2">{{client.name != "" ? client.name : $t('pin.unpair_single_unknown')}}</span>
            </div>
            <div v-if="client.connected" class="me-2 btn btn-warning" @click="disconnectClient(client.uuid)"><i class="fas fa-link-slash"></i></div>
            <div class="me-2 btn btn-primary" @click="editClient(client)"><i class="fas fa-edit"></i></div>
            <div class="me-2 btn btn-danger" @click="unpairSingle(client.uuid)"><i class="fas fa-trash"></i></div>
          </div>
        </template>
      </ul>
      <ul v-else class="list-group list-group-flush">
        <div class="list-group-item p-3 text-center"><em>{{ $t('pin.unpair_single_no_devices') }}</em></div>
      </ul>
    </section>
    <!-- Isolated sessions -->
    <section class="card pairing-section" aria-labelledby="sessions" v-if="sessionsSupported">
      <div class="card-body">
        <div class="p-2">
          <div class="workspace-toolbar pairing-section-header">
            <h2 id="sessions" class="portal-heading"><i class="fa-solid fa-layer-group hermes-icon-teal" aria-hidden="true"></i> {{ $t('pin.sessions') }}</h2>
            <button class="btn btn-outline-primary" :aria-label="$t('pin.refresh_sessions')" @click="refreshSessions">
              <i class="fa-solid fa-arrows-rotate" aria-hidden="true"></i>
            </button>
          </div>
          <p class="mt-3 mb-0">{{ $t('pin.sessions_desc') }}</p>
        </div>
      </div>
      <ul class="list-group list-group-flush" v-if="sessions.length > 0">
        <div v-for="session in sessions" :key="session.id" class="list-group-item d-flex align-items-center flex-wrap">
          <div class="p-2 flex-grow-1">
            <div class="d-flex align-items-center flex-wrap">
              <span class="badge me-2" :class="session.running ? 'bg-success' : 'bg-secondary'">
                {{ session.running ? $t('pin.sessions_running') : $t('pin.sessions_stopped') }}
              </span>
              <span class="badge me-2" :class="session.streaming ? 'bg-primary' : 'bg-warning text-dark'">
                {{ session.streaming ? $t('pin.sessions_attached') : $t('pin.sessions_detached') }}
              </span>
              <b class="me-2">{{ session.client_name || $t('pin.unpair_single_unknown') }}</b>
              <span class="text-body-secondary">{{ session.app_name }}</span>
            </div>
            <small class="text-body-secondary">
              {{ session.account_user
                   ? $t('pin.sessions_as_user', { user: session.account_user, uid: session.account_uid })
                   : $t('pin.sessions_as_host') }}
              &middot; {{ session.profile }}<template v-if="session.compositor"> / {{ session.compositor }}</template>
              <template v-if="session.seat"> &middot; {{ session.seat }}</template>
              &middot; {{ formatUptime(session.uptime_seconds) }}
            </small>
          </div>
          <button class="me-2 btn btn-danger" :disabled="endingSession === session.uuid" @click="endSession(session)">
            <i class="fas fa-power-off"></i>
          </button>
        </div>
      </ul>
      <ul v-else class="list-group list-group-flush">
        <div class="list-group-item p-3 text-center"><em>{{ $t('pin.sessions_none') }}</em></div>
      </ul>
    </section>
  </main>
</template>

<style scoped>
.pairing-setup {
  display: grid;
  grid-template-columns: minmax(0, 1.35fr) minmax(0, 1fr);
  align-items: start;
  gap: 1rem;
}

.pairing-form,
.pairing-fields,
.pairing-notes {
  display: grid;
  gap: .85rem;
}

.pairing-fields > .btn {
  justify-self: start;
}

.pairing-form .alert {
  margin-bottom: 0;
}

.pin-tab-bar {
  gap: .25rem;
  margin-bottom: 1rem;
  padding-bottom: .65rem;
  border-bottom: 1px solid var(--hermes-line);
}

.pin-tab-bar .nav-link {
  color: var(--bs-secondary-color);
  font-weight: 600;
}

.pin-tab-bar .nav-link.active {
  background: var(--hermes-highlight);
  color: var(--hermes-accent-text);
}

.pairing-address {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: .75rem;
  overflow-wrap: anywhere;
}

.pairing-code {
  padding: .65rem 1rem;
  border-radius: var(--hermes-control-radius);
  background: var(--hermes-tile);
  color: var(--hermes-accent-text);
  font: 650 clamp(1.45rem, 6vw, 2.15rem) var(--bs-font-monospace);
  letter-spacing: .12em;
  text-align: center;
}

.pairing-section-header {
  justify-content: space-between;
}

.pairing-section-header h2 {
  margin: 0;
}

.pairing-section .list-group-item {
  background: var(--hermes-panel);
}

.pairing-section .list-group-item .flex-grow-1 {
  min-width: 0;
  overflow-wrap: anywhere;
}

@media (max-width: 767px) {
  .pairing-setup {
    grid-template-columns: minmax(0, 1fr);
  }
}
</style>
