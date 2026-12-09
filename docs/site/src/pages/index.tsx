import {useState} from 'react'
import Link from '@docusaurus/Link'
import Layout from '@theme/Layout'

import gamingImage from '../assets/gaming-living-room.webp'
import gamingImageSmall from '../assets/gaming-living-room-small.webp'
import styles from './index.module.css'

const installSource = 'https://raw.githubusercontent.com/Open-Pantheon/Hermes/main/scripts/install.sh'
const installCommand = `curl -fsSL ${installSource} | bash`
const installGuide = '/getting_started/#install-with-the-script'

const projects = [
  {
    title: 'Hermes',
    role: 'Host your games',
    description: 'Run the streaming host on your Linux PC. Manage apps, pair devices, and see how your stream is configured from the Web UI.',
    to: '/getting_started/',
    color: 'hermes',
  },
  {
    title: 'Hestia',
    role: 'Play from another device',
    description: 'Connect from the Rust client on Linux Wayland or Android. Pair with Hermes, choose a game, and use host diagnostics from the client.',
    to: '/hestia/',
    color: 'hestia',
  },
  {
    title: 'Hermes-KMS',
    role: 'Add a virtual display',
    description: 'Use the optional Linux display driver for streams with their own output, supported HDR10 setups, or experimental independent sessions.',
    to: '/hermes-kms/',
    color: 'kms',
  },
]

const guides = [
  {
    title: 'Configure Hermes',
    description: 'Adjust video, audio, input, and virtual displays for your setup.',
    to: '/configuration',
  },
  {
    title: 'Troubleshoot streaming',
    description: 'Diagnose pairing, capture, display, and encoder problems.',
    to: '/troubleshooting',
  },
  {
    title: 'Build from source',
    description: 'Set up the Linux toolchain, build Hermes, and run its tests.',
    to: '/building',
  },
]

function QuickInstall() {
  const [copyState, setCopyState] = useState<'ready' | 'copied' | 'unavailable'>('ready')

  async function copyCommand() {
    try {
      await navigator.clipboard.writeText(installCommand)
      setCopyState('copied')
    } catch {
      setCopyState('unavailable')
    }
  }

  return (
    <div className={styles.install}>
      <div className={styles.installHeading}>
        <h2>Install Hermes</h2>
        <p>Run this as your normal user on a supported Linux host.</p>
      </div>
      <div className={styles.terminal}>
        <span className={styles.prompt} aria-hidden="true">$</span>
        <code>{installCommand}</code>
        <button type="button" onClick={copyCommand} aria-label="Copy install command">
          {copyState === 'copied' ? 'Copied' : 'Copy'}
        </button>
      </div>
      <div className={styles.installLinks}>
        <Link to={installGuide}>Installer walkthrough</Link>
        <Link href="https://github.com/Open-Pantheon/Hermes/blob/main/scripts/install.sh">View script source</Link>
      </div>
      <span className={styles.srOnly} role="status">
        {copyState === 'copied' && 'Install command copied.'}
      </span>
      {copyState === 'unavailable' && (
        <p className={styles.copyError} role="status">Clipboard unavailable. Select and copy the command manually.</p>
      )}
    </div>
  )
}

function GamingArtwork() {
  return (
    <figure className={styles.gamingArtwork}>
      <img
        src={gamingImage}
        srcSet={`${gamingImageSmall} 768w, ${gamingImage} 1536w`}
        sizes="(max-width: 820px) calc(100vw - 1.5rem), min(93vw, 82rem)"
        width="1536"
        height="864"
        loading="lazy"
        decoding="async"
        alt="Two game controllers rest on a wooden table beneath a television showing a neon-lit racing game."
      />
      <figcaption>Hermes streams to Hestia. Hermes-KMS can add a virtual display on the host.</figcaption>
    </figure>
  )
}

export default function Home() {
  return (
    <Layout description="Install, configure, troubleshoot, and develop Hermes, the self-hosted game-streaming host for Linux. Explore Hestia and Hermes-KMS.">
      <main className={styles.home}>
        <section className={styles.hero} aria-labelledby="hero-title">
          <div className={styles.heroContent}>
            <h1 id="hero-title">Game streaming on <em>Linux.</em></h1>
            <p className={styles.intro}>Set up Hermes on your Linux PC and stream your games to Hestia or another compatible client.</p>
            <div className={styles.actions}>
              <Link className={styles.primaryAction} to="/getting_started/">
                Get started <span aria-hidden="true">→</span>
              </Link>
              <Link className={styles.secondaryAction} to="/compatibility/">Check compatibility</Link>
            </div>
            <QuickInstall />
          </div>
          <a className={styles.explore} href="#the-stack">Explore the stack <span aria-hidden="true">↓</span></a>
        </section>

        <GamingArtwork />

        <section className={styles.stackSection} aria-labelledby="the-stack">
          <div className={styles.sectionHeading}>
            <h2 id="the-stack">Meet the stack</h2>
            <p>Start with the host and client. Add a virtual display when your setup needs one.</p>
          </div>
          <ul className={styles.projects}>
            {projects.map(({title, role, description, to, color}) => (
              <li key={to} className={styles[color]}>
                <Link className={styles.project} to={to}>
                  <span className={styles.role}>{role}</span>
                  <h3>{title}</h3>
                  <p>{description}</p>
                  <span className={styles.projectArrow} aria-hidden="true">↗</span>
                </Link>
              </li>
            ))}
          </ul>
        </section>

        <section className={styles.features} aria-labelledby="streaming-paths">
          <div className={styles.featureIntro}>
            <h2 id="streaming-paths">From your desktop to your own virtual display</h2>
            <p>Use the existing desktop for a shared stream, or give a compatible setup a display of its own.</p>
          </div>
          <dl className={styles.featureList}>
            <div>
              <dt>Built for Linux</dt>
              <dd>Stream from the Linux PC you already play on. Set up your game library, pair devices, and tune video and input from the Hermes Web UI. <Link to="/compatibility/">Find your setup</Link>.</dd>
            </div>
            <div>
              <dt>Zero copy. Less lag.</dt>
              <dd>Hermes has its own Linux virtual display driver, Hermes-KMS. Its zero-copy path shares frames with the hardware encoder directly, skipping a copy through system RAM. That cuts capture overhead to help keep play responsive. <Link to="/hermes-kms/">Explore the driver and capture paths</Link>.</dd>
            </div>
            <div>
              <dt>Play without taking over the host</dt>
              <dd>Open your own desktop from the client and play there. The physical desktop stays available for someone at the host to keep using. <Link to="/detached-sessions/">Explore detached sessions</Link>.</dd>
            </div>
          </dl>
        </section>

        <section className={styles.guideSection} aria-labelledby="guides-title">
          <div className={styles.sectionHeading}>
            <h2 id="guides-title">Guides and reference</h2>
            <Link to="/api">HTTP API <span aria-hidden="true">→</span></Link>
          </div>
          <ul className={styles.guides}>
            {guides.map(({title, description, to}) => (
              <li key={to}>
                <Link className={styles.guide} to={to}>
                  <h3>{title}</h3>
                  <p>{description}</p>
                  <span className={styles.guideArrow} aria-hidden="true">→</span>
                </Link>
              </li>
            ))}
          </ul>
        </section>
      </main>
    </Layout>
  )
}
