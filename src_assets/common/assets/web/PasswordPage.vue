<script lang="ts">
import { defineComponent } from 'vue'
import { apiFetch, logPageContext } from './diagnostics'
import Navbar from './Navbar.vue'

logPageContext('change password')

export default defineComponent({
  components: {
    Navbar
  },
  data() {
    return {
      error: null as string | null,
      success: false,
      passwordData: {
        currentUsername: "",
        currentPassword: "",
        newUsername: "",
        newPassword: "",
        confirmNewPassword: "",
      },
    };
  },
  methods: {
    save() {
      if (this.passwordData.newPassword !== this.passwordData.confirmNewPassword) {
        this.error = "Password mismatch";
        return;
      };
      this.error = null;
      apiFetch("./api/password", {
        credentials: 'include',
        headers: {
          'Content-Type': 'application/json'
        },
        method: 'POST',
        body: JSON.stringify(this.passwordData),
      }, "change password").then((r) => {
        if (r.status === 200) {
          r.json().then((rj: { status: boolean; error?: string }) => {
            this.success = rj.status;
            if (this.success === true) {
              setTimeout(() => {
                document.location.reload();
              }, 5000);
            } else {
              this.error = rj.error ?? null;
            }
          });
        } else {
          this.error = `Server returned ${r.status}`;
        }
      }).catch((e) => {
        // A request that never reaches the server otherwise leaves this form
        // silent: no success, no error, nothing in the host log to go on.
        this.error = `Could not reach Hermes: ${e.message}`;
      });
    },
  },
});
</script>

<template>
  <Navbar />
  <main class="container py-4 py-lg-5" aria-labelledby="password-title">
    <div class="password-content mx-auto">
      <h1 id="password-title" class="mb-4">{{ $t('password.password_change') }}</h1>
      <form class="password-panel" @submit.prevent="save">
        <div class="password-fields">
          <fieldset>
            <legend class="fs-5 fw-semibold mb-3">
              <i class="fa-solid fa-lock me-2 text-primary-emphasis" aria-hidden="true"></i>
              {{ $t('password.current_creds') }}
            </legend>
            <div class="mb-3">
              <label for="currentUsername" class="form-label">{{ $t('_common.username') }}</label>
              <input required autocomplete="username" type="text" class="form-control" id="currentUsername"
                v-model="passwordData.currentUsername" />
            </div>
            <div>
              <label for="currentPassword" class="form-label">{{ $t('_common.password') }}</label>
              <input autocomplete="current-password" type="password" class="form-control" id="currentPassword"
                v-model="passwordData.currentPassword" />
            </div>
          </fieldset>
          <fieldset>
            <legend class="fs-5 fw-semibold mb-3">
              <i class="fa-solid fa-key me-2 text-primary-emphasis" aria-hidden="true"></i>
              {{ $t('password.new_creds') }}
            </legend>
            <div class="mb-3">
              <label for="newUsername" class="form-label">{{ $t('_common.username') }}</label>
              <input type="text" class="form-control" id="newUsername" aria-describedby="newUsernameHelp"
                v-model="passwordData.newUsername" />
              <div id="newUsernameHelp" class="form-text">{{ $t('password.new_username_desc') }}</div>
            </div>
            <div class="mb-3">
              <label for="newPassword" class="form-label">{{ $t('_common.password') }}</label>
              <input autocomplete="new-password" required type="password" class="form-control" id="newPassword"
                v-model="passwordData.newPassword" />
            </div>
            <div>
              <label for="confirmNewPassword" class="form-label">{{ $t('password.confirm_password') }}</label>
              <input autocomplete="new-password" required type="password" class="form-control" id="confirmNewPassword"
                v-model="passwordData.confirmNewPassword" />
            </div>
          </fieldset>
        </div>
        <div class="password-actions">
          <div v-if="error" class="alert alert-danger" role="alert">
            <strong>{{ $t('_common.error') }}</strong> {{ error }}
          </div>
          <div v-if="success" class="alert alert-success" role="status">
            <strong>{{ $t('_common.success') }}</strong> {{ $t('password.success_msg') }}
          </div>
          <div class="d-flex justify-content-end">
            <button type="submit" class="btn btn-primary">{{ $t('_common.save') }}</button>
          </div>
        </div>
      </form>
    </div>
  </main>
</template>

<style scoped>
.password-content {
  max-width: 53rem;
}

.password-panel {
  border: 1px solid var(--hermes-outline);
  border-radius: var(--hermes-panel-radius);
  background: var(--bs-body-bg);
}

.password-fields {
  display: grid;
}

.password-fields fieldset,
.password-actions {
  min-width: 0;
  padding: clamp(1rem, 3vw, 1.6rem);
}

.password-fields fieldset + fieldset,
.password-actions {
  border-top: 1px solid var(--bs-border-color);
}

@media (min-width: 768px) {
  .password-fields {
    grid-template-columns: repeat(2, minmax(0, 1fr));
  }

  .password-fields fieldset + fieldset {
    border-top: 0;
    border-inline-start: 1px solid var(--bs-border-color);
  }
}
</style>
