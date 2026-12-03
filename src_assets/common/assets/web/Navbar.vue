<template>
  <nav class="navbar navbar-expand-xl navbar-background header" @click.left.exact="keepCurrentPage">
    <div class="container">
      <a class="navbar-brand" href="./" title="Hermes">
        <span class="header-mark"><img src="/assets/images/logo-hermes.svg" width="23" height="23" alt=""></span>
        <span>Hermes</span>
      </a>
      <button ref="menuToggle" class="navbar-toggler" type="button" data-bs-toggle="collapse" data-bs-target="#navbarSupportedContent"
              aria-controls="navbarSupportedContent" aria-expanded="false" :aria-label="$t('navbar.toggle_navigation')">
        <span class="navbar-toggler-icon"></span>
      </button>
      <div ref="menu" class="collapse navbar-collapse" id="navbarSupportedContent">
        <ul class="navbar-nav me-auto mb-2 mb-lg-0">
          <li class="nav-item">
            <a class="nav-link" href="./"><i class="fa-solid fa-fw fa-house" aria-hidden="true"></i> {{ $t('navbar.home') }}</a>
          </li>
          <li class="nav-item">
            <a class="nav-link" href="./pin"><i class="fa-solid fa-fw fa-laptop hermes-icon-teal" aria-hidden="true"></i> {{ $t('pin.device_management') }}</a>
          </li>
          <li class="nav-item">
            <a class="nav-link" href="./apps"><i class="fa-solid fa-fw fa-grip hermes-icon-violet" aria-hidden="true"></i> {{ $t('navbar.applications') }}</a>
          </li>
          <li class="nav-item">
            <a class="nav-link" href="./config"><i class="fa-solid fa-fw fa-sliders hermes-icon-green" aria-hidden="true"></i> {{ $t('navbar.configuration') }}</a>
          </li>
          <li class="nav-item">
            <a class="nav-link" href="./password"><i class="fa-solid fa-fw fa-shield-halved hermes-icon-rose" aria-hidden="true"></i> {{ $t('navbar.password') }}</a>
          </li>
          <li class="nav-item">
            <a class="nav-link" href="./troubleshooting"><i class="fa-solid fa-fw fa-life-ring hermes-icon-amber" aria-hidden="true"></i> {{ $t('navbar.troubleshoot') }}</a>
          </li>
        </ul>
      </div>
      <ThemeToggle />
    </div>
  </nav>
</template>

<script setup lang="ts">
import { Collapse } from 'bootstrap'
import { onMounted, ref } from 'vue'
import ThemeToggle from './ThemeToggle.vue'

const menu = ref<HTMLDivElement | null>(null)
const menuToggle = ref<HTMLButtonElement | null>(null)

function keepCurrentPage(event: MouseEvent) {
  if (event.defaultPrevented || !(event.target instanceof Element)) return
  const link = event.target.closest<HTMLAnchorElement>('a.nav-link, a.navbar-brand')
  if (link?.href !== window.location.href) return
  event.preventDefault()

  const openMenu = menu.value
  const toggle = menuToggle.value
  if (openMenu?.classList.contains('show') && toggle?.getClientRects().length) {
    Collapse.getInstance(openMenu)?.hide()
    if (openMenu.contains(document.activeElement)) toggle.focus({ preventScroll: true })
  }
}

onMounted(() => {
  const activeLink = [...document.querySelectorAll<HTMLAnchorElement>('.header .nav-link[href]')]
    .find(link => link.pathname === document.location.pathname)
  activeLink?.classList.add('active')
  activeLink?.setAttribute('aria-current', 'page')
})
</script>

<style>
.navbar-background {
  --bs-navbar-color: #ede9ff;
  --bs-navbar-hover-color: #fff;
  --bs-navbar-active-color: #fff;
  --bs-navbar-toggler-border-color: #ede9ff55;
  --hermes-accent-text: #c8e3ff;
  --hermes-violet: #e5caff;
  --hermes-teal: #91f0da;
  --hermes-amber: #ffd595;
  --hermes-rose: #ffb8d9;
  --hermes-green: #bdebb0;
  padding-block: .55rem;
  border-bottom: 1px solid #b2b8ff70;
  background: var(--hermes-header-bg);
  box-shadow: 0 5px 16px -10px #141d58b3;
}

.header .navbar-brand {
  display: inline-flex;
  align-items: center;
  gap: .55rem;
  margin-inline-end: clamp(1rem, 3vw, 2rem);
  color: #fbf7ff;
  font-weight: 700;
  letter-spacing: -.025em;
}

.header-mark {
  display: grid;
  place-items: center;
  flex: none;
  width: 2rem;
  height: 2rem;
  border-radius: var(--hermes-control-radius);
  border: 1px solid #f3e3ff69;
  background: linear-gradient(145deg, #9155ad, #3573a6);
}

.header .navbar-nav {
  gap: .15rem;
}

.header .nav-link {
  display: flex;
  align-items: center;
  gap: .35rem;
  min-height: 2.4rem;
  padding-inline: .65rem;
  border: 1px solid transparent;
  border-radius: var(--hermes-control-radius);
  font-size: .875rem;
  line-height: 1.15;
  text-align: start;
}

.header .nav-link.active {
  background: #e6ddff2e;
  border-color: #ede9ff70;
  font-weight: 650;
}

.header .nav-link:hover {
  background: #e6ddff25;
}

.header #bd-theme { color: var(--bs-navbar-color); }
.header #bd-theme:is(:hover, :focus-visible) { color: var(--bs-navbar-hover-color); }
.header .navbar-toggler-icon { filter: brightness(0) invert(1); }

.header .navbar-brand img {
  opacity: .92;
}

.header :focus-visible {
  outline: 2px solid var(--hermes-accent-text);
  outline-offset: 2px;
}

@media (max-width: 1199.98px) {
  .header > .container { column-gap: .35rem; }
  .header .navbar-brand { margin-inline-end: auto; }
  .header .navbar-toggler { min-width: 2.75rem; min-height: 2.75rem; }
  .header .bd-mode-toggle .nav-link { min-width: 2.75rem; min-height: 2.75rem; display: grid; place-content: center; }
  .header .bd-mode-toggle #bd-theme::after { display: none; }
  .header .bd-mode-toggle #bd-theme-text { display: none; }
  .header .navbar-collapse {
    order: 1;
    margin-top: .65rem;
  }
}

.form-control::placeholder {
  opacity: .5;
}
</style>
