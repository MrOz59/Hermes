import {useState} from 'react'
import Link from '@docusaurus/Link'
import useBaseUrl from '@docusaurus/useBaseUrl'
import Layout from '@theme/Layout'

import styles from './index.module.css'

const installSource = 'https://raw.githubusercontent.com/MrOz59/Hermes/main/scripts/install.sh'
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
        <Link href="https://github.com/MrOz59/Hermes/blob/main/scripts/install.sh">View script source</Link>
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

function StackGraphic() {
  const logo = useBaseUrl('/hermes.svg')

  return (
    <figure className={styles.graphic}>
      <div className={styles.diagram} aria-hidden="true">
        <div className={styles.orbit} />
        <div className={styles.hostNode}>
          <div className={styles.hostScreen}><img src={logo} width="66" height="66" alt="" /></div>
          <strong>Hermes</strong>
          <span>Linux host</span>
        </div>
        <div className={styles.kmsNode}>
          <span className={styles.chip} />
          <div><strong>Hermes-KMS</strong><span>Optional display driver</span></div>
        </div>
        <div className={styles.clientNode}>
          <div className={styles.clientScreen}><span /><span /><span /></div>
          <strong>Hestia</strong>
          <span>Streaming client</span>
        </div>
        <div className={styles.streamLine}><span /><span /></div>
      </div>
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
            <h1 id="hero-title">Game streaming<br />on <em>Linux.</em></h1>
            <p className={styles.intro}>Set up Hermes on your Linux PC and stream your games to Hestia or another compatible client.</p>
            <div className={styles.actions}>
              <Link className={styles.primaryAction} to="/getting_started/">
                Get started <span aria-hidden="true">→</span>
              </Link>
              <Link className={styles.secondaryAction} to="/compatibility/">Check compatibility</Link>
            </div>
            <QuickInstall />
          </div>
          <StackGraphic />
          <a className={styles.explore} href="#the-stack">Explore the stack <span aria-hidden="true">↓</span></a>
        </section>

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
              <dt>Designed around Linux</dt>
              <dd>Hermes runs as a user service and integrates with the Linux graphics and input stack. Supported paths depend on your compositor, GPU, and encoder. <Link to="/compatibility/">Find your setup</Link>.</dd>
            </div>
            <div>
              <dt>Zero-copy where the hardware path supports it</dt>
              <dd>Hermes-KMS can share a virtual display’s frames directly with a compatible hardware encoding pipeline. HDR10 also depends on the compositor, encoder, and client. <Link to="/hermes-kms/">Explore the driver and capture paths</Link>.</dd>
            </div>
            <div>
              <dt>A stream apart from the physical desktop</dt>
              <dd>Experiment with a separate Plasma desktop or a Gamescope application session. Requirements differ between the two. <Link to="/detached-sessions/">Compare detached session modes</Link>.</dd>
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
