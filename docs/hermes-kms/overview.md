---
title: Hermes-KMS
description: Install and operate the Linux virtual display driver, or read its design and kernel interfaces.
slug: /hermes-kms
---

Hermes-KMS is a Linux DRM/KMS virtual display driver. It provides virtual
monitors to a compositor and exports scanout frames as DMA-BUFs. The driver
avoids its own CPU readback. Whether the entire capture-to-encoder path avoids
copies depends on the compositor, format, GPU, and encoder in use.

Hermes can use the driver as an experimental opt-in virtual display backend.
[Hermes compatibility](/compatibility#virtual-display-backends) describes the
available backends and what has been tested. Hestia runs on the client device
and does not install the kernel driver.

## Install and operate

- [Set up Hermes-KMS](./installing.md) describes the host setup choices,
  kernel checks, and when the broker matters.
- The [driver README](/companions/hermes-kms) has supported package paths,
  module options, and local validation procedures.
- The [installer contract](/companions/hermes-kms/installer-contract) covers
  what the installer can expect from packaging and setup tools.

## Displays and capture

- [Configfs](/companions/hermes-kms/configfs) describes runtime cards and
  their attributes.
- [The HDR capture contract](/companions/hermes-kms/hdr-capture) explains
  what the driver reports with captured frames.
- [HDR in Hermes](/hermes_kms_hdr) covers host configuration.
  [Detached Plasma and isolated sessions](/detached-sessions) describes how
  the display and desktop routes behave.

## Driver development and releases

Read the [driver design](/companions/hermes-kms/driver-design) and
[references](/companions/hermes-kms/references) for internal detail, then
check [release notes](/companions/hermes-kms/releases/v0.4.1),
[the changelog](/companions/hermes-kms/changelog), and
[the driver roadmap](/companions/hermes-kms/roadmap) before relying on a
particular feature or release.

Future operator guides can expand Secure Boot and kernel-update recovery,
add a validated compositor and encoder matrix, and explain how to diagnose
card, broker, or capture failures independently.
