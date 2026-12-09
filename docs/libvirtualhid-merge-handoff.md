# Resuming: the libvirtualhid migration before the merge

Historical checkpoint from 25/10/2026, Australia/Sydney. On 26/10/2026 the maintainer
added libvirtualhid, PyroWave and Gamescope isolation to the goals of the next release.
The current integration is on `release/october-integration`; see
[the promotion criteria and the remaining acceptance testing](october-release-integration.md).
The results below keep the evidence from the earlier rounds.

## Library promoted; Hermes acceptance testing

With the maintainer's authorization, `master` of `Open-Pantheon/libvirtualhid` moved
from `38904f3f251c6387b4c77de54eb9ce2fc1e67bdf` to
`14ee6c4717d32b678c2983bfa6c54019b944d421` by fast-forward on 25/10/2026.
These are the same four commits already built and tested with GCC 13 and Clang 18,
including the four passing experimental PlayStation tests; the two skips that
depend on xpadneo/hid-playstation are still recorded below. The promotion
triggers CI on `master` again; it does not create a release of the library.

Hermes' pin already points at that SHA and stays fixed. Hermes' main is
still not merged. The maintainer has a DS4 and may be able to borrow a DualSense;
the [acceptance test plan](libvirtualhid-experimental.md#manual-validation-with-a-ds4-and-dualsense)
uses that hardware to validate the PlayStation and Xbox profiles, reconnection, rumble,
two sessions, and installing and reverting the package. The second client can start
with keyboard/mouse. The plan assumes no manual result.

## Continuation: broker startup and liveness

This round keeps the library pin at `14ee6c4` and fixes a failure ahead of
validation with real clients: ENSURE could take longer than the client's 15 s
and block STATUS for other sessions. An RPC failure was read as a
session that had ended, dropping streams while another client was being provisioned
or the broker restarted.

- The daemon accepts connections without blocking and hands requests and reconciliation to
  up to 64 workers, reaped individually. Mutations stay under the same validated
  lock; contention can wait up to two minutes, and an unsafe file fails
  immediately. Each worker closes the listener before running commands.
- The client uses non-blocking I/O and a single deadline for connect/send/receive,
  including a full Unix backlog. Mutations get 180 s; queries stay at 15 s.
  Incomplete responses and partly numeric UIDs are refused.
- `query_active` tells active, inactive and unavailable apart. The stream monitor
  keeps the session when there is no confirmation that it stopped. The daemon asks
  systemd for the current state, without copying a stale cache between workers.
- Periodic reconciliation goes from 500 ms to 2 s; synchronous hotplug through
  udev stays immediate. CI now builds and tests the RPC client and the pool
  separately from the host and exercises the real daemon with a private map/socket,
  without creating accounts or devices, before the systemd tests.

Validation of `6700e5c835c58e091958084de72fcbdd7f4a7b83`:

- [35 standalone tests of RPC, workers, locks and ACLs, no skips; three checks
  of the real daemon and 58 checks with real accounts](https://github.com/Open-Pantheon/Hermes/actions/runs/40157668651/job/121062412179).
- [Full build, 77 Hermes tests and 176 library tests](https://github.com/Open-Pantheon/Hermes/actions/runs/40157668651/job/121062440390).
- [32 kernel tests and four runtime/uinput tests](https://github.com/Open-Pantheon/Hermes/actions/runs/40157668651/job/121065555329).

Later harness adjustments also check STATUS of an active session
while another session's ENSURE waits for the lock, and freeze the broker's whole cgroup
so workers can't help the hotplug test. The artifact policy
has its own tests and also compares the recipe, image and compiler flags;
changes to those fields, or a manual run, require a new build.

Local build with warnings-as-errors, and the process/lock tests passed.
This environment denies AF_UNIX sockets; the IPC tests had to run
in CI, with no skips allowed. Hestia, real games, the production container and the
features that depend on hid-playstation are still pending. The results
that follow keep earlier checkpoints.

## Earlier checkpoint: automatic ACLs and a transactional cache

The current batch implements the ACL task below, which was pending before.
Hermes pins `14ee6c4717d32b678c2983bfa6c54019b944d421` of the feature branch of
our fork. The hashes and results in the following sections are historical.

- START validates and persists client/account/UID/seat before granting access;
  scopes only inherit the seat. No ACL API accepts a remote path or UID.
- The broker discovers only virtual char devices with the right phys and dev_t,
  revalidates after opening with O_NOFOLLOW and applies the ACL through the fd. ACL masks
  cannot widen another user's or group's effective rights.
- The 99-hermes-session-input rule applies the ACL through a root helper before the
  udev event reaches SDL/libinput, using a short lock separate from the slow
  account/systemd operations. A 500 ms loop reconciles hotplug and restarts.
  STOP/PURGE and launch failures end the managed units before revoking; a
  failure keeps the record for a retry and stops the account from being released early.
- libvirtualhid only commits its cache after a successful submit. Active sensors/touchpad
  with non-finite values are rejected before HID conversion;
  later buttons keep working. Axis normalization is kept.
- CI gains a standalone job with the packaged broker, systemd and two
  real accounts, covering event/hidraw, SDL started before the devices,
  hotplug, restart and revocation. SDL is identified by seat in sysfs: its name
  can be normalized by the library and is not an identity key.

Local validation: library and examples built with warnings-as-errors;
136 library tests passed. The pure lease/identity/ACL tests
passed; the test that writes an ACL for a real UID is explicitly skipped
in this namespace, which maps only UID 0. That test ran and passed in CI,
without a skip. The broker builds on its own with -Werror.

Remote validation completed:

- [Full build of sunshine/broker/tests, and 62 Hermes tests + 176 library tests](https://github.com/Open-Pantheon/Hermes/actions/runs/40151792958/job/121044822644),
  sources at `8bef7dd19898dbf2e0cc469a7b7125b73d6d61dd`.
- [58 broker checks with real accounts](https://github.com/Open-Pantheon/Hermes/actions/runs/40153673474/job/121050309949),
  including SDL started before the controllers and hotplug with the daemon paused.
- [32 adapter/kernel tests and four runtime/uinput tests](https://github.com/Open-Pantheon/Hermes/actions/runs/40153673474/job/121050328653).
  All seven profiles passed 1000 batches at 1000 Hz, with no SYN_DROPPED
  and no keys leaking to another seat; Xbox rumble worked under an unprivileged
  UID without hidraw.
- [Library CI with GCC 13 and Clang 18](https://github.com/Open-Pantheon/libvirtualhid/actions/runs/40136434143).
  With GCC, 195/197 tests passed; xpadneo and the discovery of renamed children
  with hid-playstation were explicitly skipped because the drivers were missing.

The kernel job uses a single udev to avoid chmod/chgrp races between
Ubuntu and Arch. The Azure runner does not include hid_nintendo: CI builds it from
the upstream sources against the running kernel's headers, without dropping the
Switch button test. Changes to only the harness/notes reuse the artifacts of
a passing build after comparing every file with the built SHA;
changes to sources, compiled tests, dependencies or CMake always rebuild.

Validation of a desktop streamed to Hestia with real games, of the native
features inside the production container, and of the hid-playstation-specific
children is still pending. The sections below keep the history.

## Continuation of 25/10: input discovery and state

Hermes now pins `923531ab41d440a2b564f596c191b476f226598e` of the feature
branch of our fork. The references to `1831bc0` below describe the earlier
checkpoint and its validation, kept for context.

- The library identifies uinput through the sysfs of its own handle. UHID requires the
  controller's phys and unique ID, including on the shared desktop. This
  avoids mixing up controllers with the same name/seat, accepting incomplete metadata
  or returning nodes of a closed handle.
- The adapter does not reserve touchpad slots for NaN/inf, commits ownership
  changes only after a successful send, allows release/cancel without
  valid coordinates and avoids collisions of the 7-bit IDs after wrapping.
- ENSURE/PURGE/START/STOP now refuse mutations if they cannot get an exclusive,
  safe lock. The broker rejects a symlink, hard link, FIFO or a file
  writable by another user/group, without blocking indefinitely.
- The library's CI now runs on that feature branch, with GCC/Clang and an
  extra build without XTest. Hermes' CI builds the broker and includes
  its lock tests alongside the input tests. The earlier checkpoint failed
  before the kernel tests because the Azure runner lacked the UHID module;
  the workflow now installs the kernel's extra modules and shares the disposable
  guest's /dev so it also sees devices created after
  the container starts. Confirm that setup in the next CI run.

Local validation of this batch: library and examples built with GCC 13,
XTest disabled and warnings-as-errors; 133 library tests passed,
including 62 of the Linux backend; 5 adapter tests using the real sources and a
fake runtime; 5 lock tests passed; broker built with warnings-as-errors.
The adapter's full test file also passed a syntax check.
The tests with `/dev/uinput`, `/dev/uhid`, systemd or
real clients were not run here. The full Hermes build and the kernel tests are left
to CI; the earlier VM results do not prove this new batch.

**Automatic ACLs are still pending.** This batch fixes identity/serialization
prerequisites; it grants access to no device. The next
authorized task is still for the broker to record account/UID/seat and grant,
revalidate and revoke ACLs per device, including after hotplug/restart.

## Repositories and branches

- Hermes: `https://github.com/Open-Pantheon/Hermes.git`, branch
  `experimental/libvirtualhid-input`. This document goes with the checkpoint
  commit holding the work in progress. The earlier base was `2aa2d4a1`.
- libvirtualhid: `https://github.com/Open-Pantheon/libvirtualhid.git`, branch
  `feat/hermes-isolated-device-discovery`, published commit
  `1831bc0d5b43b23ba694d397c8a9d4900186521c`.
- Hermes already pins that revision of the library in
  `cmake/compile_definitions/linux.cmake`; it does not depend on a local override.
- The library's master earlier received `38904f3` with explicit
  authorization. The new change `1831bc0` is **only on the feature branch**.
- The inspected Hermes main was at `71c920fc`; it was an ancestor of the feature,
  with no conflicts. Check the remote heads again before a future review.
- This machine's original checkout, `/home/ozzy/Projects/Apollo-Linux`, holds
  the user's changes on the Bazzite branch. It was kept. The work of this
  migration is in the worktree `/home/ozzy/Projects/Hermes-libvirtualhid` and in the clone
  `/home/ozzy/Projects/libvirtualhid-hermes`.

## Blockers found in the review

1. Native Xbox prefers UHID. Without the game having access to hidraw, SDL recognized the
   controller but lost basic rumble, even though it could open the event node. This
   was reproduced in a VM with an unprivileged UID and matters for the compose, which
   deliberately does not expose hidraw. With uinput, rumble worked.
2. Hermes' earlier CI failed two `LinuxRuntimeTest`s: the build
   container had no `/dev/uinput` or `/dev/uhid`. Hermes built and the
   18 adapter tests passed; it was not a build failure.
3. The accounts the broker creates do not belong to `input`. Seat tests
   as root do not prove the games' access under those UIDs. The broker does not
   yet grant ACLs to the session's devices.

## What was implemented in this checkpoint

### Library: validated and published

`CreateGamepadOptions::prefer_input_events` lets generic/Xbox choose uinput
even when UHID is available. It keeps the controller family and evdev
rumble; the effective profile stops advertising trigger rumble and battery. On Linux,
PlayStation/Switch refuse this request, as they have no such backend. The library's
default is unchanged; backends on other platforms may
ignore the preference, as the API documentation says.

Validation of revision `1831bc0`:

- GCC build with warnings-as-errors, and the `gamepad_adapter` and
  `keyboard_mouse_adapter` examples built. The examples were not run on the host.
- Full suite in a VM: **197 tests, 196 passed, 1 skip** for the missing
  xpadneo. It includes SDL rumble of Xbox One/Series through uinput with UHID available,
  no hidraw, and rejection of incompatible profiles.
- [GCC 13 and Clang 18 CI passed](https://github.com/Open-Pantheon/libvirtualhid/actions/runs/40131803963).

### Hermes: built, new tests not yet run

- New `linux_gamepad_backend = auto | native | uinput`, with UI/documentation.
- `auto`: generic/Xbox use events/uinput; PlayStation/Switch use native HID.
- `native`: lets the library prefer native HID, keeping its fallbacks.
- `uinput`: automatic selection uses Xbox Series; manual selection of
  PlayStation/Switch is refused and the UI warns about the conflict.
- Creating controllers passes `prefer_input_events` to the library.
- New SDL consumer in `tests/consumers/linux_hid_rumble.cpp` and test
  `XboxEventProfiles/VirtualHidEventKernelTest.*`: a separate process, UID 65534,
  supplementary groups cleared, access to its own event node and denial of the other
  seat's, with real rumble reaching the adapter's right queue.
- **That test still grants the ACLs by hand with setfacl inside the VM. Do not
  mistake it for the broker's production implementation.**
- Workflow: unit tests exclude the two kernel-dependent groups; a new `kernel`
  job receives the binaries, loads modules on the disposable runner and runs the
  real tests in privileged Arch/Docker. The smoke tests were not just
  suppressed: they are scheduled in the second job.
- The new job and Hermes' new tests **still need to be run**.
  Check udev/hotplug inside the container and the VM guard in particular.

Before the pause, the local build of `sunshine`, `test_sunshine` and the SDL consumer
finished without errors. The UI built too. There was no time to run the tests
of this new state before the request to stop. The earlier results of
**37 local tests + 25 in a VM** correspond to base `2aa2d4a1` and do not prove
this checkpoint.

## Next task: ACLs in the broker — authorized, NOT implemented

The user answered explicitly: **"Yes, implement per-device, per-session
ACLs"**. The privileged broker may be changed for that purpose, without adding
accounts to the input group or exposing every hidraw. No broker file has been
changed yet. Work stopped while analysing the security design.

Integration points already located:

- `tools/hermes-session-broker.cpp`: a small, serial root service, a socket
  protocol, authorization by SO_PEERCRED + a root-owned allow file. START receives
  the environment; STOP/PURGE end accounts/units. There is a file lock for
  account mutations. New grant/record/revoke mutations need
  serialization and must fail closed if they cannot get the lock.
- `src_assets/linux/misc/hermes-session-broker.service`: ProtectSystem=strict;
  ReadWritePaths=/etc /var/lib/hermes /run/hermes; capabilities limited to
  CHOWN/FOWNER/DAC_OVERRIDE. Do not widen to global groups or devices.
- `src/process.cpp`: the compositor's environment already has `XDG_SEAT` derived from
  `runtime.seat_id`. The initial START goes through session_broker::start; the apps
  use scopes tied to the main unit.
- `src/platform/linux/session_broker.{h,cpp}`: the protocol client.
- `src/stream.cpp`: input::alloc receives only the seat on the isolated path.
- `src/platform/linux/input/virtualhid_gamepad.cpp`: after creating a controller,
  discover its nodes and ask the broker for the specific grant. Also consider
  the input devices created in the context and late children.

Design to finish and test, not to be taken as existing code:

1. Record at START the validated client/account/UID/seat association, without accepting
   arbitrary UIDs or paths from the client. Refuse collisions between seats.
2. Grant ACLs only to virtual char devices whose sysfs proves the exact
   phys/seat. For UHID, walk up to the parent HID and check HID_PHYS; for uinput,
   check phys. Refuse physical hardware, symlinks, paths outside the allowed
   roots, traversal and other seats. One idea was to ask for INPUT by seat and
   let the broker discover the nodes, without receiving paths/UIDs from the requester.
3. Avoid TOCTOU: open with O_NOFOLLOW/CLOEXEC, validate fstat and sysfs identity;
   change the ACL through the validated fd, not by reopening a pathname that may be recycled.
   If an external setfacl with /proc/self/fd is used, keep only that fd in the
   child before exec and keep every other one CLOEXEC. Consider a runtime
   dependency on `acl` in the packages. Do not implement it through a concatenated shell.
4. Revoke on STOP, PURGE, launch failure and seat reuse; handle a
   broker restart. End the processes before revoking: an ACL does not revoke
   descriptors already open. Do not touch another session's or recycled nodes.
5. Tests with malicious input and the wrong account/seat; a real test with two UIDs,
   including rumble, hotplug, teardown and cross denial. Use the new
   SDL consumer, replacing the manual grant with the real integration.

`scripts/session-broker-test.sh` holds an end-to-end test of the broker with real
accounts and systemd. **Run it only in a disposable guest**: it installs units and changes
the guest's account databases. virtme-ng/shadow details are documented in it.

## Resuming on another machine

The commands below record the check on the experimental branch of the time.
In the current Hermes checkout, use the [mcpp build guide](building.md).

```bash
git clone --recursive --branch experimental/libvirtualhid-input https://github.com/Open-Pantheon/Hermes.git
cd Hermes
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTS=ON -DSUNSHINE_ENABLE_CUDA=OFF
cmake --build build --target sunshine test_sunshine hermes-session-broker -j4
cd build/tests
./test_sunshine --gtest_filter='VirtualHidInputTest.*:ConfigConsistencyTest.*:LocaleConsistencyTest.*:DirectDevicePort.*:HestiaCapabilitiesSchema.*'
```

To work on the library too, clone the feature branch named above
recursively, read its AGENTS.md and use `cmake-build-*` directories.

With udev running and root **only inside the disposable VM**:

```bash
scripts/vm-isolated-input-test.sh /absolute/path/Hermes/build/tests/test_sunshine
```

This machine used virtme-ng (`vng`), kernel
`/usr/lib/modules/7.2.9-2-cachyos/vmlinuz`, **1G** of memory, 2 CPUs and udevd started
explicitly. Pick a kernel available on the new machine; do not copy
that path blindly. The basic tests used vng without --systemd. The full broker
test needs systemd and has not been run at this stage.

When resuming, check the CI triggered by the checkpoint push. The goal is still
to make the merge safe; **do not declare the migration done just because the
build or the manual ACL grant passed**. End-to-end Hestia streaming
also remains pending integration validation; there is no physical pen,
so use the synthetic tests.
