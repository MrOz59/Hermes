---
title: Hestia
description: Download, use, and develop the Hestia streaming client for Hermes.
slug: /hestia
---

Hestia is the streaming client. It runs on the device you play on and connects
to [Hermes](/getting_started), the host running on your Linux PC. Hestia RS is
the Rust client. It speaks GameStream and uses Hermes extensions for capabilities,
session preparation, virtual displays, diagnostics, clipboard, and host commands.

## Get connected

Start with [your first Hestia stream](./first-stream.md) for downloads, host
discovery, pairing, and the first video check. The [Hestia-rs README](/companions/hestia-rs)
has the full feature list and platform details.

## Develop the client

- [Frontends](/companions/hestia-rs/frontends) describes the UI boundary and
  how frontends plug into the Rust core.
- [Architecture](/companions/hestia-rs/architecture) follows the client from
  discovery and pairing through stream negotiation and input.
- [Video pipeline](/companions/hestia-rs/video) covers receive, decode, and
  presentation, including the platform-specific paths.

## Roadmap and documentation to expand

The [client roadmap](/companions/hestia-rs/roadmap) tracks implementation and
validation. Future guides can build on it with platform-by-platform setup,
network discovery and pairing recovery, touch and controller controls, and
interpreting the statistics overlay and diagnostic report.
