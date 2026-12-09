---
title: Detached Plasma and isolated sessions
description: Choose the right session route and understand which files, devices, and settings it shares with the host.
---

Hermes can stream the desktop already running on the host, launch an
application on a separate compositor, or start a full Detached Plasma
desktop. Choose based on what the person connecting should see and which
account the applications should run under.

| Route | What the client sees | Account and files |
| --- | --- | --- |
| **Host Desktop or a shared display layout** | The host's compositor. An `exclusive` virtual display layout can temporarily turn off physical outputs. | Applications use the logged-in desktop and its settings. |
| **Detached Plasma desktop** | A separate KWin desktop with its own Wayland socket, runtime directory, D-Bus session, and private PipeWire server. | It runs as the host user and shares that user's home, application data, and configuration. |
| **Isolated application or alternate compositor** | A separate compositor and private display path. Gamescope runs an application on its assigned virtual display. | With the optional Hermes session broker, eligible launches use a separate Unix account and persistent private home. Without it, apps run as the Hermes user and keep that account's file access. |

See [isolated session configuration](/configuration#hermes_kms_isolated_sessions)
and [session method selection](/configuration#isolation_method). Enable
independent sessions and choose the route per application. Explicit shared
layouts such as `extend`, `mirror`, or `exclusive` on the default route
continue to use the host compositor. The experimental
[Detached DRM option](/configuration#hermes_kms_detached_drm) lets the
private KWin desktop use an assigned Hermes-KMS card. If the DRM startup
or scanout check fails, Hermes falls back to the virtual KWin SDR desktop.

## What can change on the host

- **KWin output settings:** Hermes gives Detached KWin a private output
  configuration, so that compositor's display changes stay in its own
  runtime directory. The Plasma shell and apps use the normal account's
  config and data paths. Changing an app preference, browser profile, or
  wallet from the Detached desktop can carry over to your normal login.
- **Shared display routes:** A shared layout can temporarily reconfigure the
  active physical and virtual outputs. Supported restore paths try to put
  the saved physical layout back and retain recovery state if restoration
  needs another attempt. Check [compositor compatibility](/compatibility#compositors)
  before relying on that behavior.
- **Installer changes:** Boot startup, driver loading, Secure Boot signing,
  and pre-login device access are host setup choices. See
  [what the installer does](/getting_started#what-the-installer-does).
  Starting a stream is a different action from choosing those setup steps.

## Audio, input, and device visibility

Detached Plasma uses its private PipeWire server. If that server cannot
start, the launch fails instead of sharing the host's audio server. Hermes
sends the remote keyboard and pointer to the private KWin input connection.
Gamepads and raw-device visibility also depend on the private device
namespace. With that namespace, host sound and input devices are hidden.
Without it, the virtual KWin fallback can see the host's devices subject to
normal account permissions. The Detached DRM route requires the namespace
to start.

Other isolated routes have their own audio and device behavior. In
particular, a dedicated sink on the host's audio server provides routing,
while a separate PipeWire server provides a separate audio context. Neither
a private compositor nor a private D-Bus session restricts files the same
Unix account can already read.

## KDE Wallet behavior

In Hermes 0.8.0, the private D-Bus session could start a second KDE Wallet
daemon on the same files. The host's login unlock did not reach that daemon,
so an app could trigger an additional password prompt. Builds that include
[the detached wallet bridge](https://github.com/Open-Pantheon/Hermes/pull/197)
forward KDE Wallet requests to the host wallet daemon when it is available.
If there is no host daemon, the detached bus can still start one when the
system provides it. The bridge keeps the same wallet and does not change its
password or repair prior wallet data.

If a normal login begins prompting after a wallet change, distinguish that
prompt from one in the Detached desktop. A normal-login unlock failure can
have different causes. Use the [KDE Wallet documentation](https://docs.kde.org/stable_kf6/en/kwalletmanager/kwalletmanager/index.html)
and inspect messages from the login session without sharing credentials.

## Report a session problem

Record the selected route, host and client versions, compositor, and whether
you enabled the driver broker or the separate-account session broker. Note
whether video, input, audio, or app preferences were affected and whether the
issue occurred on launch, disconnect, or quit. Collect the relevant part of
the Hermes log through [Troubleshooting](/troubleshooting). Remove personal
paths, IP addresses, and secrets before posting it.
