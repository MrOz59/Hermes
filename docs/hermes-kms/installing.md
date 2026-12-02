---
title: Set up Hermes-KMS
description: Choose how to install the virtual display driver and verify it on your Linux host.
---

## Choose a path

- **Installing the Hermes host as well:** start with the
  [Hermes installer](/getting_started#install-with-the-script) and opt in to
  Hermes-KMS when offered. The script's driver choice is separate from
  installing the host application.
- **Adding the driver to an existing host:** follow
  [the native package instructions](/companions/hermes-kms#install) for
  your distribution. Check the
  [image-based host instructions](/companions/hermes-kms#image-based-systems-bazzite-and-compatible-bootcostree-images)
  for bootc and other supported image-based systems. Choose one ownership path
  for the module so package updates and DKMS manage the same source.
- **Building or packaging the driver:** see the
  [driver build instructions](/companions/hermes-kms#build) and
  [installer contract](/companions/hermes-kms/installer-contract).
  A source build and choosing the driver as the active Hermes backend are
  separate steps.

## Verify the running kernel

On a DKMS-based install, compare the kernel shown by `uname -r` with the
Hermes-KMS entry in `dkms status`. Use `modinfo hermes_kms` to inspect the
module installed for that kernel, and `lsmod` to see whether it is already
loaded. Secure Boot requires a module signed by a key the system trusts;
follow the documented path for your distribution if the module is refused.

Once the module is available, choose the Hermes-KMS virtual display backend
and check the host's Web UI for readiness. Start with a plain SDR test before
trying [HDR](/hermes_kms_hdr) or independent sessions. If a newer module is
installed while an older one is loaded, plan a reboot rather than unloading a
display driver while it is in use.

## Private displays and before-login access

The optional driver broker manages private DRM seats and display devices.
It serves a different purpose from the Hermes session broker, which can
launch eligible sessions with separate Unix accounts. Read the
[driver's private-session section](/companions/hermes-kms#private-session-brokers)
and the [detached session guide](/detached-sessions) before enabling either.

Starting the Hermes service at boot is one part of
[streaming before desktop login](/getting_started#before-anyone-logs-in-experimental).
A supported greeter, a compatible driver and display path, and appropriate
device access are also required. Verify with an already paired client while
the host is at the greeter.
