<script setup lang="ts">
import PortalLink from './PortalLink.vue'
import { hermesDocs } from './links'

const resources = [
  { label: 'resource_card.github_docs', icon: 'fa-solid fa-book-open', iconAccent: 'hermes-icon-teal', href: hermesDocs.gettingStarted },
  { label: 'navbar.troubleshoot', icon: 'fa-solid fa-life-ring', iconAccent: 'hermes-icon-amber', href: hermesDocs.troubleshooting },
  { label: 'resource_card.github_discussions', icon: 'fa-brands fa-github', iconAccent: 'hermes-icon-violet', href: 'https://github.com/Open-Pantheon/Hermes/discussions' },
]

const legal = [
  { label: 'resource_card.license', icon: 'fa-solid fa-scale-balanced', iconAccent: 'hermes-icon-neutral', href: 'https://github.com/Open-Pantheon/Hermes/blob/main/LICENSE' },
  { label: 'resource_card.third_party_notice', icon: 'fa-solid fa-file-lines', href: 'https://github.com/Open-Pantheon/Hermes/blob/main/NOTICE' },
]
</script>

<template>
  <section class="portal-panel" aria-labelledby="resources-heading">
    <h2 id="resources-heading" class="portal-heading">
      <i class="fa-solid fa-compass hermes-icon-amber" aria-hidden="true"></i>
      {{ $t('resource_card.resources') }}
    </h2>
    <ul class="portal-grid">
      <li v-for="{ label, icon, iconAccent, href } of resources" :key="label">
        <PortalLink :href="href" :icon="icon" :icon-accent="iconAccent" :label="$t(label)" />
      </li>
    </ul>
    <section class="portal-legal" aria-labelledby="legal-heading">
      <h3 id="legal-heading">{{ $t('resource_card.legal') }}</h3>
      <ul class="portal-grid">
        <li v-for="{ label, icon, iconAccent, href } of legal" :key="label">
          <PortalLink :href="href" :icon="icon" :icon-accent="iconAccent" :label="$t(label)" />
        </li>
      </ul>
    </section>
  </section>
</template>

<style scoped>
.portal-legal {
  margin-top: 1rem;
  padding-top: 1rem;
  border-top: 1px solid var(--hermes-line);
}

.portal-legal h3 {
  margin-bottom: .65rem;
  font-size: .9rem;
  font-weight: 650;
}
</style>
