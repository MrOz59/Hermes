# Hermes

**Low-latency game streaming, built for Linux.**

Hermes is an open-source game-streaming host focused on performance, virtual displays, and flexible remote gaming experiences on Linux.

Originally derived from Apollo and Sunshine, Hermes is developed as part of the [Open-Pantheon](https://github.com/Open-Pantheon) ecosystem while maintaining compatibility with Moonlight-based clients.

[Documentation](https://open-pantheon.github.io/Hermes/) · [Download](https://github.com/Open-Pantheon/Hermes/releases/latest) · [Discord](https://discord.gg/M5dYFuhjqP)

## Features

- **Hardware-accelerated streaming** — low-latency video capture and encoding across AMD, Intel, and NVIDIA GPUs.
- **Virtual displays** — stream at your client's resolution and refresh rate without requiring a physical monitor.
- **Zero-copy capture** — GPU-to-encoder DMA-BUF capture through Hermes-KMS on supported configurations.
- **HDR streaming** — HDR10 support on compatible hardware and display configurations.
- **Detached desktops** — run a separate Plasma desktop without replacing your active desktop session.
- **Independent sessions** — experimental application and display isolation through dedicated compositors.
- **Pre-login streaming** — experimental remote access before signing into the host.
- **Adaptive FEC** — dynamically adjust forward error correction based on network conditions.
- **Game library integration** — import installed games from Steam and Lutris.
- **Web management** — configure the host, manage applications, paired devices, permissions, and streaming diagnostics.
- **Extended client API** — additional capabilities for Hestia while maintaining standard GameStream compatibility.

## Installation

The recommended way to install Hermes is through the official interactive installer.

Run the following command as your regular user:

```bash
curl -fsSL https://raw.githubusercontent.com/Open-Pantheon/Hermes/main/scripts/install.sh | bash
```

The installer supports:

| Distribution | Architecture |
|---|---|
| Arch Linux / CachyOS | x86_64 |
| Ubuntu 24.04 / 26.04 | x86_64 |
| Fedora 43 / 44 / 45 | x86_64 |

It can also install compatible virtual display drivers and optional session components.

For manual installation, image-based distributions, or building from source, see the [installation documentation](https://open-pantheon.github.io/Hermes/getting_started).

### Updating

```bash
curl -fsSL https://raw.githubusercontent.com/Open-Pantheon/Hermes/main/scripts/install.sh | bash -s -- --update
```

### Nightly builds

To install the latest development build:

```bash
curl -fsSL https://raw.githubusercontent.com/Open-Pantheon/Hermes/main/scripts/install.sh | bash -s -- --nightly
```

Nightly builds may contain experimental features and regressions.

## Getting started

1. Install Hermes on your Linux host.
2. Open the Web UI at `https://localhost:47990`.
3. Create your administrator credentials.
4. Install a compatible streaming client.
5. Pair your device and start streaming.

We recommend [Hestia](https://github.com/Open-Pantheon/hestia), our native Rust streaming client for Android and Linux.

Moonlight and Artemis are also compatible through the standard streaming protocol.

## Virtual displays

Hermes supports multiple display backends:

| Backend | Description | Status |
|---|---|---|
| **Hermes-KMS** | Native DRM/KMS virtual displays with zero-copy capture on supported GPUs. | Experimental |
| **EVDI** | Virtual displays using the established EVDI driver. | Default |
| **Native compositor** | Compositor-managed headless outputs, such as Hyprland's headless backend. | Compositor-dependent |

Hermes-KMS enables advanced capabilities including virtual-display HDR, multi-output streaming, and experimental independent sessions.

Virtual display drivers are optional when streaming an existing physical display.

## Compatibility

Hermes is primarily developed and continuously tested on CachyOS with KDE Plasma, Wayland, and AMD hardware.

Support varies depending on the GPU, driver, compositor, and selected capture backend.

- AMD and Intel support zero-copy capture through Hermes-KMS on compatible configurations.
- NVIDIA supports hardware encoding, with limitations on zero-copy capture.
- Hyprland uses its native headless output mechanism.
- Independent sessions and pre-login streaming remain experimental.

See the [compatibility documentation](https://open-pantheon.github.io/Hermes/compatibility) for verified configurations and known limitations.

## The ecosystem

Hermes is part of **Open-Pantheon**, an open-source development organization building interconnected software projects.

| Project | Description |
|---|---|
| [Hermes](https://github.com/Open-Pantheon/Hermes) | Linux game-streaming host. |
| [Hestia](https://github.com/Open-Pantheon/hestia) | Native Rust streaming client. |
| [Hermes-KMS](https://github.com/Open-Pantheon/Hermes-KMS) | DRM/KMS virtual display driver. |
| [Hermescope](https://github.com/Open-Pantheon/hermescope) | Gamescope fork tailored for independent streaming sessions. |
| [libvirtualhid](https://github.com/Open-Pantheon/libvirtualhid) | Virtual input device library. |

Each component is maintained independently and can evolve without requiring the entire ecosystem to be installed.

## Documentation

- [Getting started](https://open-pantheon.github.io/Hermes/getting_started)
- [Configuration](https://open-pantheon.github.io/Hermes/configuration)
- [Compatibility](https://open-pantheon.github.io/Hermes/compatibility)
- [Detached and independent sessions](https://open-pantheon.github.io/Hermes/detached-sessions)
- [API reference](https://open-pantheon.github.io/Hermes/api)
- [Troubleshooting](https://open-pantheon.github.io/Hermes/troubleshooting)
- [Changelog](CHANGELOG.md)

## Security

Always use an up-to-date release.

Versions prior to Hermes 0.8.0 are affected by known security vulnerabilities and should be updated.

Please report security vulnerabilities privately through [GitHub Security Advisories](https://github.com/Open-Pantheon/Hermes/security/advisories/new).

## Contributing

Contributions, compatibility reports, bug reports, and feature suggestions are welcome.

- [Report an issue](https://github.com/Open-Pantheon/Hermes/issues/new/choose)
- [Open a pull request](https://github.com/Open-Pantheon/Hermes/pulls)
- [Join the discussion](https://github.com/Open-Pantheon/Hermes/discussions)
- [Contributing guidelines](.github/CONTRIBUTING.md)

## Credits

Hermes builds upon the work of several open-source projects and their contributors, including:

- [Sunshine](https://github.com/LizardByte/Sunshine)
- [Apollo](https://github.com/ClassicOldSong/Apollo)
- [Apollo-CachyOS](https://github.com/Sgtmetalmex/Apollo-CachyOS)
- [hermes-sunshine](https://github.com/SOVLOOKUP/hermes-sunshine)

See [NOTICE](NOTICE) for additional attribution.

## License

Hermes is licensed under the [GNU General Public License v3.0](LICENSE).

---

Developed by [Open-Pantheon](https://github.com/Open-Pantheon) and the open-source community.
