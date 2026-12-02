<script setup lang="ts">
import PortalLink from './PortalLink.vue'
import { hestiaProject } from './links'

const clients = [
  { platform: 'Linux', name: 'Hestia', icon: 'fa-brands fa-linux', href: hestiaProject },
  { platform: 'Windows', name: 'Hestia', icon: 'fa-brands fa-windows', href: hestiaProject },
  { platform: 'macOS', name: 'Hestia', icon: 'fa-brands fa-apple', href: hestiaProject },
  { platform: 'Android', name: 'Hestia', icon: 'fa-brands fa-android', href: hestiaProject },
  { platform: 'Android', name: 'Artemis', icon: 'fa-solid fa-mobile-screen-button', href: 'https://github.com/ClassicOldSong/moonlight-android' },
  { platform: 'iOS / tvOS', name: 'Moonlight', icon: 'fa-solid fa-moon', href: 'https://apps.apple.com/us/app/moonlight-game-streaming/id1000551566' },
]
</script>

<template>
  <section class="portal-panel" aria-labelledby="clients-heading">
    <h2 id="clients-heading" class="portal-heading">
      <i class="fa-solid fa-gamepad" aria-hidden="true"></i>
      {{ $t('dashboard.client_downloads') }}
    </h2>
    <ul class="portal-grid client-grid">
      <li v-for="{ platform, icon, name, href } of clients" :key="`${name}-${platform}`">
        <PortalLink :href="href" :icon="icon" :label="name" :detail="platform" />
      </li>
    </ul>
    <div class="client-more">
      <a href="https://moonlight-stream.org/" target="_blank" rel="noopener noreferrer">
        {{ $t('client_card.more_moonlight_clients') }}
        <i class="fa-solid fa-arrow-up-right-from-square" aria-hidden="true"></i>
      </a>
    </div>
  </section>
</template>

<style scoped>
.client-grid {
  grid-template-columns: repeat(auto-fit, minmax(min(100%, 12.5rem), 1fr));
}

.client-more {
  display: flex;
  justify-content: flex-end;
  align-items: baseline;
  flex-wrap: wrap;
  gap: .4rem 1rem;
  margin-top: 1rem;
  color: var(--bs-secondary-color);
  font-size: .875rem;
}

.client-more a {
  display: inline-flex;
  align-items: center;
  gap: .45rem;
  font-weight: 600;
  text-underline-offset: .18em;
}

.client-more i {
  font-size: .7rem;
}
</style>
