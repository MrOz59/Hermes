---
title: Your first Hestia stream
description: Find a Hestia build, pair it with a Hermes host, and start a game.
---

## 1. Get the host ready

[Install Hermes](/getting_started#install) on your Linux host, finish the Web
UI setup, and add an application or use the Desktop entry. Start with both
devices on the same network so you can verify the stream before introducing
remote routing or VPNs.

## 2. Get Hestia on your device

[Hestia RS releases](https://github.com/Open-Pantheon/hestia/releases) lists the
client downloads. The [project README](/companions/hestia-rs#download) explains
the nightly files, checksums, and how to start each build.

- **Linux desktop:** use the Linux build in a Wayland session. The AppImage
  is convenient when available. Keep the whole extracted folder together
  if you use the tarball, since the runtime ships alongside the binaries.
- **Android:** the universal APK covers supported phones, tablets, and Android TV.
  The upstream README explains the smaller APKs for individual CPU architectures.
  Check the release notes and checksum before sideloading an APK.
- **Other devices:** check the release list and
  [platform roadmap](/companions/hestia-rs/roadmap) for current availability.
  For another compatible client, see [Hermes client compatibility](/branding).

## 3. Add the host and pair

Open Hestia and select the discovered host. If it does not appear, add the host
by name or local IP address. For classic PIN pairing, the client shows a PIN
and you enter it in the Hermes Web UI. With Hermes OTP pairing, the host
provides the PIN and passphrase; enter both on the client. The two flows put
the codes on different devices.

## 4. Test a stream

Choose Desktop or a small application. Check that video, audio, and input
work before increasing resolution or frame rate. If you want an independent
desktop, choose the host's Detached desktop entry and check its
[requirements and isolation limits](/detached-sessions) first.

If pairing or playback fails, use [Hermes troubleshooting](/troubleshooting).
Keep the host and client build identifiers and the relevant stream report when
asking for help. Avoid posting pairing codes or credentials.
