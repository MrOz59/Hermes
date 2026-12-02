<script setup lang="ts">
defineProps<{
  href: string
  icon: string
  label: string
  detail?: string
}>()
</script>

<template>
  <a class="portal-link" :href="href" target="_blank" rel="noopener noreferrer">
    <span class="portal-link-icon">
      <i :class="icon" aria-hidden="true"></i>
    </span>
    <span class="portal-link-copy">
      <span class="portal-link-label">{{ label }}</span>
      <span v-if="detail" class="portal-link-detail">{{ detail }}</span>
    </span>
    <i class="fa-solid fa-arrow-up-right-from-square portal-link-arrow" aria-hidden="true"></i>
  </a>
</template>

<style scoped>
.portal-link {
  position: relative;
  display: grid;
  grid-template-columns: auto minmax(0, 1fr) auto;
  align-items: center;
  gap: .75rem;
  min-height: 3.4rem;
  padding: .55rem .65rem;
  border: 1px solid var(--hermes-line);
  border-radius: var(--hermes-control-radius);
  background: var(--hermes-panel);
  color: var(--bs-body-color);
  text-decoration: none;
}

.portal-link:is(:hover, :focus-visible) {
  color: var(--bs-body-color);
  border-color: var(--hermes-accent);
  background: var(--hermes-highlight);
}

/* The two corner strokes share the tile's focus and hover state. */
.portal-link::before,
.portal-link::after {
  position: absolute;
  width: .75rem;
  height: .75rem;
  border: solid var(--hermes-accent-text);
  opacity: 0;
  pointer-events: none;
  content: '';
}

.portal-link::before {
  top: .2rem;
  left: .2rem;
  border-width: 1px 0 0 1px;
  transform-origin: top left;
}

.portal-link::after {
  right: .2rem;
  bottom: .2rem;
  border-width: 0 1px 1px 0;
  transform-origin: bottom right;
}

.portal-link:is(:hover, :focus-visible)::before,
.portal-link:is(:hover, :focus-visible)::after {
  opacity: 1;
}

@media (prefers-reduced-motion: no-preference) {
  .portal-link::before,
  .portal-link::after {
    transform: scale(.25);
    transition: opacity 160ms ease-out, transform 190ms ease-out;
  }

  .portal-link:is(:hover, :focus-visible)::before,
  .portal-link:is(:hover, :focus-visible)::after {
    transform: scale(1);
  }
}

.portal-link-icon {
  display: grid;
  place-items: center;
  width: 2rem;
  height: 2rem;
  border-radius: var(--hermes-control-radius);
  background: var(--hermes-highlight);
  color: var(--hermes-accent-text);
  font-size: .95rem;
}

.portal-link-copy {
  display: grid;
  gap: .15rem;
  overflow-wrap: anywhere;
}

.portal-link-label {
  font-weight: 650;
  line-height: 1.25;
}

.portal-link-detail {
  color: var(--bs-secondary-color);
  font-size: .8rem;
  line-height: 1.25;
}

.portal-link-arrow {
  color: var(--bs-secondary-color);
  font-size: .7rem;
}

.portal-link:is(:hover, :focus-visible) .portal-link-arrow {
  color: var(--hermes-accent-text);
}

</style>
